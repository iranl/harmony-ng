#!/usr/bin/env python3
"""
The ha transport (docs/API.md 12.4) against hub_daemon_test, with this test as the integration: a
fake bridge on port 8089's WebSocket that sends a catalog, then answers every ha_command it gets
as each command key asks (ok, an error, no answer, a late answer, two answers).

Covers: the ha_command frame and its fields, ha_command_result (ok, error, none in the time
limit, late, unknown requestId, a second answer, an answer from another connection), what each
sender gets (REST waits; WebSocket and MQTT single taps get a later ack; presses, lists, remote
keys and steps are answered at once), the 4 REST waiters, values (slider, select, wrong ones,
missing), held keys (a step command's ticks only after its result, one in flight), order per
device, a remote key that never blocks the key channel, origin and slot per sender (REST, the
loopback origin field of hub_rf and hub_btstack, WebSocket, MQTT, remote keys, activity steps,
Help), power and toggle steps by class in an activity (dry run and real), the gates (not
exported, authentication off, port 8088, MQTT without a broker login), Combined ha commands,
and the bridge leaving with commands waiting. The table of 32 entries, the eviction and the
time limits without a daemon are covered by tests/test_ha_command.c.
"""

import json
import os
import queue
import shutil
import socket
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import SAMPLE_CONFIG, HubHarness, WsClient, _http  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

PORT = 8962
LEGACY_PORT = 18087
HOST = "127.0.0.2"  # not trusted as loopback
BASE = "harmony/hatest"
TIMEOUT_MS = 1000   # the 2 s limit of 12.4, shortened in the test build (HARMONY_TEST_HA_TIMEOUT_MS)
REMOTE_ID = 7654321
USERS = {
    "auth_enabled": True,
    "users": [{"username": "admin", "password": "secret123", "role": "admin"}],
}
INST = "8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def call(method, path, body=None, tok=None, host=HOST, timeout=6.0):
    hdrs = {"Content-Type": "application/json"}
    if tok:
        hdrs["Authorization"] = "Bearer %s" % tok
    data = json.dumps(body).encode("utf-8") if body is not None else None
    return _http(host, PORT, method, path, data, hdrs, timeout)


def cmd(key, name, kind="button", cls="action", **extra):
    c = {"key": key, "name": name, "label": name, "kind": kind, "class": cls}
    c.update(extra)
    return c


LIGHTS = {"key": "3f2a9c41d0b84e6f8a1b2c3d4e5f6071", "name": "Living lights", "group": "light",
          "area": "Living room", "state": True, "commands": [
              cmd("toggle", "PowerToggle", "switch", "power_toggle"),
              cmd("on", "PowerOn", cls="power_on"),
              cmd("off", "PowerOff", cls="power_off"),
              cmd("up", "BrightUp", cls="step"),
              cmd("down", "BrightDown", cls="step"),
              cmd("slowup", "SlowUp", cls="step"),
              cmd("brightness", "Brightness", "slider", stateField="level"),
              cmd("fail", "Fail"),
              cmd("slow1", "Slow1"), cmd("slow2", "Slow2"), cmd("slow3", "Slow3"),
              cmd("slow4", "Slow4"), cmd("slow5", "Slow5"),
              cmd("late", "Late"),
              cmd("twice", "Twice"),
              cmd("busy", "AfterAWhile"),
              cmd("a", "StepA"), cmd("b", "StepB"), cmd("c", "StepC"),
              cmd("ff", "FastForward", cls="step"), cmd("fav", "Favourite scene"),
              cmd("d1", "Digit one"), cmd("d2", "Digit two")]}
MEDIA = {"key": "media_player.living_tv", "name": "Living TV", "group": "media_player", "area": "Living room", "state": False,
         "commands": [cmd("source", "Source", "select", "input", options=["HDMI 1", "HDMI 2"])]}
# a toggle named Flip and an action named PowerOn: power by class picks Flip, never the name
SWITCH = {"key": "switch.fan", "name": "Fan", "group": "switch", "state": False, "commands": [
    cmd("x", "PowerOn"), cmd("t", "Flip", "switch", "power_toggle")]}

# a discrete power on and a toggle; the second catalog leaves the discrete one out
HEATER = {"key": "switch.heater", "name": "Heater", "group": "switch", "state": False, "commands": [
    cmd("on", "HeatOn", cls="power_on"), cmd("tog", "HeatTog", "switch", "power_toggle")]}
HEATER_NO_ON = dict(HEATER, commands=[cmd("tog", "HeatTog", "switch", "power_toggle")])


class FakeBridge:
    """The integration's side: one WebSocket with an admin token; a catalog, then a reader thread
    that answers each ha_command by its commandKey: "fail" ok false, slow* and "slowup" never,
    "late" after the time limit, "busy" after 0.7 s, "twice" twice, anything else ok true at once."""

    def __init__(self, tok):
        self.ws = WsClient(HOST, PORT, "/ws?token=%s" % tok, timeout=5.0)
        self.cmds = []          # (monotonic time, frame) of every ha_command
        self.lock = threading.Lock()
        self.out = queue.Queue()
        self.later = []         # (due, obj)
        self.running = False
        self.thread = None
        self.closed = False
        self.silent = False     # answer nothing at all
        self.msg_id = 0
        first = self.ws.recv_json(3.0)
        self.snapshot = first if isinstance(first, dict) and first.get("type") == "snapshot" else None

    def catalog(self, devices):
        """Sends a catalog while the reader is stopped; the ack"""
        self.msg_id += 1
        self.ws.send_json({"action": "ha_catalog", "msgId": self.msg_id, "instance": INST, "name": "Home",
                           "devices": devices})
        deadline = time.time() + 10
        while time.time() < deadline:
            fr = self.ws.recv_frame(deadline - time.time())
            if fr is None:
                return None
            op, data = fr
            if op == 0x9:
                self.ws.send_frame(0xA, data)
                continue
            if op != 0x1:
                continue
            m = json.loads(data.decode())
            if m.get("type") == "ack" and m.get("msgId") == self.msg_id:
                return m
        return None

    def start(self):
        self.running = True
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def stop(self):
        self.running = False
        if self.thread:
            self.thread.join(3)

    def _answer(self, m):
        key = m.get("commandKey", "")
        rid = m.get("requestId")
        res = {"action": "ha_command_result", "requestId": rid, "ok": True}
        if self.silent or key.startswith("slow"):
            return
        if key == "fail":
            self.out.put({"action": "ha_command_result", "requestId": rid, "ok": False,
                          "error": "Entity light.living is unavailable"})
        elif key == "late":
            self.later.append((time.monotonic() + TIMEOUT_MS / 1000.0 + 0.4, res))
        elif key == "busy":
            self.later.append((time.monotonic() + 0.7, res))
        elif key == "twice":
            self.out.put(res)
            self.out.put(dict(res, ok=False, error="second"))
        else:
            self.out.put(res)

    def _run(self):
        while self.running:
            try:
                fr = self.ws.recv_frame(0.02)
            except (ConnectionError, OSError):
                self.closed = True
                return
            if fr is not None:
                op, data = fr
                if op == 0x9:
                    self.ws.send_frame(0xA, data)
                elif op == 0x8:
                    self.closed = True
                    return
                elif op == 0x1:
                    m = json.loads(data.decode("utf-8", "replace"))
                    if m.get("type") == "ha_command":
                        with self.lock:
                            self.cmds.append((time.monotonic(), m))
                        self._answer(m)
            now = time.monotonic()
            for item in [x for x in self.later if x[0] <= now]:
                self.later.remove(item)
                self.out.put(item[1])
            while not self.out.empty():
                try:
                    self.ws.send_json(self.out.get_nowait())
                except OSError:
                    self.closed = True
                    return

    def mark(self):
        with self.lock:
            return len(self.cmds)

    def since(self, mark):
        with self.lock:
            return [m for _, m in self.cmds[mark:]]

    def timed_since(self, mark):
        with self.lock:
            return list(self.cmds[mark:])

    def wait_cmds(self, mark, n, timeout=2.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            got = self.since(mark)
            if len(got) >= n:
                return got
            time.sleep(0.02)
        return self.since(mark)

    def send_now(self, obj):
        self.out.put(obj)

    def close(self):
        self.stop()
        self.ws.close()


def send(dev, command, tok, host=HOST, **extra):
    body = {"deviceId": dev, "command": command}
    body.update(extra)
    return call("POST", "/api/ir-send", body, tok, host=host)


def in_thread(fn, *args, **kw):
    box = {}

    def run():
        box["r"] = fn(*args, **kw)
    t = threading.Thread(target=run, daemon=True)
    t.start()
    return t, box


class WsCaller:
    """A WebSocket client (admin token) that sends actions and reads their acks"""

    def __init__(self, tok):
        self.ws = WsClient(HOST, PORT, "/ws?token=%s" % tok, timeout=5.0)
        self.ws.recv_json(3.0)  # snapshot
        self.mid = 1000
        self.events = []

    def ask(self, body, timeout=4.0):
        self.mid += 1
        mid = self.mid
        self.ws.send_json(dict(body, msgId=mid))
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                fr = self.ws.recv_frame(deadline - time.time())
            except OSError:
                return None, 0
            if fr is None:
                break
            op, data = fr
            if op == 0x9:
                self.ws.send_frame(0xA, data)
                continue
            if op != 0x1:
                continue
            m = json.loads(data.decode("utf-8", "replace"))
            if m.get("type") == "ack" and m.get("msgId") == mid:
                return m, time.time() - (deadline - timeout)
            self.events.append(m)
        return None, timeout

    def collect(self, seconds, pred=None):
        deadline = time.time() + seconds
        out = []
        while time.time() < deadline:
            try:
                fr = self.ws.recv_frame(deadline - time.time())
            except OSError:
                break
            if fr is None:
                break
            op, data = fr
            if op == 0x9:
                self.ws.send_frame(0xA, data)
                continue
            if op == 0x1:
                m = json.loads(data.decode("utf-8", "replace"))
                if pred is None or pred(m):
                    out.append(m)
        return out

    def close(self):
        self.ws.close()


def log_text(path):
    with open(path, errors="replace") as f:
        return f.read()


def settings_legacy():
    with open(os.path.join(SAMPLE_CONFIG, "settings.json")) as f:
        s = json.load(f)
    s["legacy_enabled"] = True
    return s


def legacy_hold(dev, command, status="press"):
    """holdAction on port 8088; the reply (or None)"""
    act = '{"command":: "%s","type":: "IRCommand","deviceId":: "%s"}' % (command, dev)
    return legacy_cmd("vnd.logitech.harmony/vnd.logitech.harmony.engine?holdAction",
                      {"status": status, "timestamp": "0", "verb": "render", "action": act})


def legacy_cmd(command, params):
    """one hbus command on port 8088; the reply (or None)"""
    ws = WsClient("127.0.0.1", LEGACY_PORT, path="/?domain=svcs.myharmony.com&hubId=%s" % REMOTE_ID, timeout=5.0)
    rid = "cmd-%d" % int(time.time() * 1000)
    ws.send_json({"hubId": str(REMOTE_ID), "timeout": 5, "hbus": {"cmd": command, "id": rid, "params": params}})
    deadline = time.time() + 2.0
    reply = None
    while time.time() < deadline:
        try:
            m = ws.recv_json(timeout=max(0.05, deadline - time.time()))
        except Exception:
            break
        if m is None:
            break
        if m.get("id") == rid:
            reply = m
            break
    ws.close()
    return reply


def main():
    tmp = tempfile.mkdtemp(prefix="ha_transport_")
    sock = os.path.join(tmp, "keys.sock")
    log = os.path.join(tmp, "hub.log")
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "hatest", "haDiscovery": False}
    seq = [0]

    def key(slot, action, dev, command, button="VolumeUp"):
        seq[0] += 1
        d = {"seq": seq[0], "ts": int(time.monotonic() * 1000), "slot": slot, "button": button,
             "action": action, "deviceId": dev, "command": command}
        k = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        k.sendto(json.dumps(d).encode(), sock)
        k.close()

    print("[-] ha transport: frames, results, senders, gates")
    with HubHarness(port=PORT, host=HOST, log_path=log,
                    env={"HARMONY_MQTT_LIVE": "1", "HARMONY_TEST_HA_TIMEOUT_MS": str(TIMEOUT_MS)},
                    args=["--key-socket", sock, "--legacy-port", str(LEGACY_PORT), "--ssdp-port", "0"],
                    extra_config_files={"users.json": USERS, "settings.json": settings_legacy()},
                    extra_data_files={"mqtt.json": mqtt_cfg},
                    extra_root_files={"luaworks/provision/preferences": {"remoteId": REMOTE_ID, "accountId": 42}}) as hub:
        st, r = call("POST", "/api/auth/token", {"username": "admin", "password": "secret123"})
        session = r.get("access_token") if isinstance(r, dict) else None
        st, r = call("POST", "/api/auth/tokens", {"name": "ha-bridge", "role": "admin"}, session)
        admin_tok = r.get("token") if isinstance(r, dict) else None
        check(session and admin_tok, "session and admin token", str(r))

        # ---- before any bridge: nothing stored, a send to device 1 still works as before
        st, r = send("1", "VolumeUp", session, value=1.5)
        check(st == 400 and (r or {}).get("error") == "value must be an integer",
              "a non-integer value to another device: 400 as before", "%s %s" % (st, r))
        st, r = send("nope", "VolumeUp", session, value=1.5)
        st2, r2 = send("1", "Nope", session, value=1.5)
        check(st == 400 and (r or {}).get("error") == "value must be an integer" and st2 == 400
              and (r2 or {}).get("error") == "value must be an integer",
              "a non-integer value to an unknown device or command: 400 as before", "%s %s %s %s" % (st, r, st2, r2))

        br = FakeBridge(admin_tok)
        ack = br.catalog([LIGHTS, MEDIA, SWITCH, HEATER])
        ids = {d["key"]: d["deviceId"] for d in (ack or {}).get("devices") or []}
        lights, media, fan = ids.get(LIGHTS["key"]), ids.get(MEDIA["key"]), ids.get(SWITCH["key"])
        heater = ids.get(HEATER["key"])
        check(ack and ack.get("ok") is True and lights and media and fan, "catalog accepted", str(ack)[:300])
        br.start()

        # ---- REST tap: ok, frame fields
        m0 = br.mark()
        t0 = time.time()
        st, r = send(lights, "PowerOn", session)
        got = br.wait_cmds(m0, 1)
        f = got[0] if got else {}
        check(st == 200 and (r or {}).get("ok") is True, "REST tap answered 200 after the result", "%s %s" % (st, r))
        rid = f.get("requestId", "")
        check(f.get("type") == "ha_command" and 8 <= len(rid) <= 16 and isinstance(f.get("ts"), int)
              and f.get("device") == lights and f.get("deviceKey") == LIGHTS["key"] and f.get("command") == "PowerOn"
              and f.get("commandKey") == "on" and f.get("origin") == "api" and "slot" not in f and "value" not in f
              and "seq" not in f, "ha_command fields (12.4)", json.dumps(f))
        check(time.time() - t0 < 0.8, "the answer came with the result, not at the time limit", str(time.time() - t0))

        # a WebSocket client that is not the bridge never sees an ha_command
        wsc = WsCaller(admin_tok)
        time.sleep(0.15)
        send(lights, "PowerOff", session)
        evs = wsc.collect(0.4)
        check(not any(e.get("type") == "ha_command" for e in evs), "no other client sees an ha_command",
              str([e.get("type") for e in evs]))

        # ---- results: error, none, late, second answer, unknown id, other connection
        st, r = send(lights, "Fail", session)
        check(st == 502 and (r or {}).get("error") == "Entity light.living is unavailable" and (r or {}).get("ok") is False,
              "ok false: 502 with the integration's error", "%s %s" % (st, r))
        # the plugin "wait" field (roadmap 1.4) does not change an ha tap: still the result, no
        # plugin "reply" object, never 202 (past the 90 ms filter of the same command sent twice)
        time.sleep(0.2)
        st, r = send(lights, "Fail", session, wait=True)
        check(st == 502 and "reply" not in (r or {}) and "bt" not in (r or {}), "\"wait\": true: an ha tap still answers the result",
              "%s %s" % (st, r))
        st, r = send(lights, "PowerOn", session, wait=500)
        check(st == 200 and (r or {}).get("ok") is True and "reply" not in (r or {}) and "bt" not in (r or {}),
              "\"wait\": 500: 200 with the result and no plugin reply", "%s %s" % (st, r))
        t0 = time.time()
        st, r = send(lights, "Slow1", session)
        el = time.time() - t0
        check(st == 504 and (r or {}).get("error") == "Home Assistant did not answer"
              and TIMEOUT_MS / 1000.0 - 0.1 <= el < TIMEOUT_MS / 1000.0 + 0.8,
              "no answer: 504 at the time limit", "%s %s %.2f" % (st, r, el))
        lt0 = len(log_text(log))
        st, r = send(lights, "Late", session)
        check(st == 504, "an answer after the time limit: 504", "%s %s" % (st, r))
        time.sleep(0.8)
        st2, r2 = send(lights, "Twice", session)
        check(st2 == 200, "two answers: the first counts (200)", "%s %s" % (st2, r2))
        time.sleep(0.3)
        m1 = br.mark()
        br.send_now({"action": "ha_command_result", "requestId": "0000000000000000", "ok": True})
        time.sleep(1.1)  # past the one-line-a-second limit of the ignored log
        br.send_now({"action": "ha_command_result", "requestId": "ab\n[*] forged line", "ok": True})
        time.sleep(0.3)
        st3, r3 = send(lights, "PowerOn", session)
        check(st3 == 200, "after a late, a second and an unknown answer the next send still works", "%s %s" % (st3, r3))
        delta = log_text(log)[lt0:]
        check("ignored" in delta, "the ignored answers are logged", delta[-400:])
        check(not any(ln.startswith("[*] forged") for ln in delta.splitlines()) and "ab?[*]" in delta,
              "an ignored requestId is logged with printable characters only", delta[-400:])
        check(len(br.since(m1)) == 1, "an ignored answer sends nothing", str(br.since(m1)))

        # an answer from another connection is ignored: the sender still gets 504
        m2 = br.mark()
        th, box = in_thread(send, lights, "Slow2", session)
        got = br.wait_cmds(m2, 1)
        rid2 = got[0].get("requestId") if got else None
        wsc.ws.send_json({"action": "ha_command_result", "requestId": rid2, "ok": True})
        th.join(4)
        st, r = box.get("r", (0, None))
        check(rid2 and st == 504, "a result from a connection that is not the bridge's is ignored (504)", "%s %s" % (st, r))
        ackx, _ = wsc.ask({"action": "ping"}, 1.0)
        check(not any(e.get("action") == "ha_command_result" for e in wsc.events),
              "ha_command_result gets no ack", str(wsc.events[-3:]))

        # ---- the button event of a send still comes (a remote key's event)
        # ---- values
        m3 = br.mark()
        st, r = send(lights, "Brightness", session, value=0.6)
        f = (br.wait_cmds(m3, 1) or [{}])[0]
        check(st == 200 and f.get("value") == 0.6 and f.get("commandKey") == "brightness", "slider value 0.6 sent",
              "%s %s %s" % (st, r, f))
        m3 = br.mark()
        for v, why in ((1.5, "above 1"), (-0.1, "below 0"), ("0.5", "text"), (True, "true")):
            st, r = send(lights, "Brightness", session, value=v)
            check(st == 400 and (r or {}).get("error") == "value out of range", "slider value %s: 400 out of range" % why,
                  "%s %s" % (st, r))
        st, r = send(lights, "Brightness", session)
        check(st == 400 and (r or {}).get("error") == "value required", "slider without a value: 400 value required",
              "%s %s" % (st, r))
        st, r = send(media, "Source", session, value="HDMI 9")
        check(st == 400 and (r or {}).get("error") == "value out of range", "select value not among the options: 400",
              "%s %s" % (st, r))
        st, r = send(media, "Source", session)
        check(st == 400 and (r or {}).get("error") == "value required", "select without a value: 400", "%s %s" % (st, r))
        time.sleep(0.2)
        check(br.since(m3) == [], "a refused value sends nothing", str(br.since(m3)))
        st, r = send(media, "Source", session, value="HDMI 2")
        f = (br.wait_cmds(m3, 1) or [{}])[0]
        check(st == 200 and f.get("value") == "HDMI 2" and f.get("device") == media, "select value sent",
              "%s %s %s" % (st, r, f))
        # two slider values back to back are two requests (no 90 ms duplicate filter)
        m3 = br.mark()
        th1, b1 = in_thread(send, lights, "Brightness", session, value=0.3)
        th2, b2 = in_thread(send, lights, "Brightness", session, value=0.8)
        th1.join(4)
        th2.join(4)
        got = br.wait_cmds(m3, 2)
        check(b1.get("r", (0,))[0] == 200 and b2.get("r", (0,))[0] == 200
              and sorted(x.get("value") for x in got) == [0.3, 0.8],
              "two slider values at once: both sent", "%s %s %s" % (b1, b2, got))
        time.sleep(0.6)
        m3 = br.mark()
        st, r = send(lights, "PowerOn", session, value=3)
        f = (br.wait_cmds(m3, 1) or [{}])[0]
        check(st == 200 and "value" not in f, "a value for a button is ignored", "%s %s %s" % (st, r, f))

        # ---- press answered at once, release sends nothing, live tap answered at once
        time.sleep(0.15)
        m4 = br.mark()
        t0 = time.time()
        st, r = send(lights, "Slow3", session, action="press")
        el = time.time() - t0
        check(st == 200 and el < 0.5, "a press is answered at once (no result needed)", "%s %s %.2f" % (st, r, el))
        st, r = send(lights, "Slow3", session, action="release")
        time.sleep(0.3)
        check(st == 200 and len(br.since(m4)) == 1, "release sends nothing", "%s %s" % (st, br.since(m4)))
        t0 = time.time()
        st, r = send(lights, "Slow4", session, live=True)
        check(st == 200 and time.time() - t0 < 0.5, "a live tap is answered at once", "%s %.2f" % (st, time.time() - t0))

        # ---- origin from hub_rf and hub_btstack over REST: loopback only
        time.sleep(1.1)  # the slow entries above expire
        m5 = br.mark()
        st, r = send(lights, "BrightUp", None, host="127.0.0.1", origin="remote", slot=2)
        time.sleep(0.15)
        st2, r2 = send(lights, "BrightDown", None, host="127.0.0.1", origin="bt_remote")
        time.sleep(0.15)
        st3, r3 = send(lights, "StepA", session, origin="remote", slot=2)
        got = br.wait_cmds(m5, 3)
        o = [(x.get("command"), x.get("origin"), x.get("slot")) for x in got]
        check(st == 200 and st2 == 200 and st3 == 200
              and o == [("BrightUp", "remote", 2), ("BrightDown", "bt_remote", None), ("StepA", "api", None)],
              "origin and slot from loopback (hub_rf, hub_btstack); other clients are api", str(o))

        # a remote's key posted by hub_rf (a tap without "live") never waits for the result
        time.sleep(0.2)
        t0 = time.time()
        st, r = send(lights, "Slow5", None, host="127.0.0.1", origin="remote", slot=1, action="tap")
        el = time.time() - t0
        check(st == 200 and el < 0.5, "a remote key posted by hub_rf is answered at once", "%s %s %.2f" % (st, r, el))
        time.sleep(1.1)  # its entry expires

        # ---- 4 REST waiters, a fifth answered 503 at once
        time.sleep(0.2)
        m6 = br.mark()
        threads = []
        for i, c in enumerate(("Slow1", "Slow2", "Slow3", "Slow4")):
            threads.append(in_thread(send, lights, c, session))
            time.sleep(0.03)
        time.sleep(0.15)
        # The fifth waits for the gaps of the four before it (interKeyDelay, under the send lock), so a
        # retry sent after its answer would come well past 90 ms. The retry goes ~20 ms after the fifth,
        # while the fifth is still handled: its arrival is taken before it waits for the lock.
        def timed_send(*a):
            t = time.time()
            return send(*a) + (time.time() - t,)
        t0 = time.time()
        fifth, fbox = in_thread(timed_send, lights, "Slow5", session)
        time.sleep(0.02)
        t_retry = time.time()
        st2, r2 = send(lights, "Slow5", session)
        fifth.join(4)
        st, r, el = fbox.get("r", (0, None, 0.0))
        too_many = "too many waiting Home Assistant commands"
        check(st == 503 and (r or {}).get("error") == too_many and el < 0.5,
              "a fifth waiting REST request: 503 without waiting for a result", "%s %s %.2f" % (st, r, el))
        # the refused tap did not count for the 90 ms duplicate filter: the same command again within
        # 90 ms is refused too, not answered 200 as if it had been sent
        check(t_retry - t0 < 0.09, "the retry started within 90 ms of the fifth", "%.3f" % (t_retry - t0))
        check(st2 == 503 and (r2 or {}).get("error") == too_many,
              "the same command again within 90 ms: 503 too, not a silent 200", "%s %s" % (st2, r2))
        for t, box in threads:
            t.join(4)
        sts = [box.get("r", (0,))[0] for _, box in threads]
        check(sts == [504] * 4 and len(br.since(m6)) == 4, "the four waiters get 504; the fifth and its retry sent nothing",
              "%s %d" % (sts, len(br.since(m6))))

        # ---- WebSocket send_command: single tap acked with the result; lists answered at once
        time.sleep(0.2)
        a, el = wsc.ask({"action": "send_command", "deviceId": lights, "command": "PowerOn"})
        check(a and a.get("ok") is True and a.get("code", 200) == 200, "WS single tap: ack after the result", str(a))
        a, el = wsc.ask({"action": "send_command", "deviceId": lights, "command": "Fail"})
        check(a and a.get("ok") is False and a.get("code") == 502 and a.get("error") == "Entity light.living is unavailable",
              "WS single tap: 502 with the error", str(a))
        a, el = wsc.ask({"action": "send_command", "deviceId": lights, "command": "Slow1"})
        check(a and a.get("code") == 504 and a.get("error") == "Home Assistant did not answer"
              and el >= TIMEOUT_MS / 1000.0 - 0.1, "WS single tap: 504 at the time limit", "%s %.2f" % (a, el))
        a, el = wsc.ask({"action": "send_command", "deviceId": lights, "command": "Brightness", "value": 0.25})
        check(a and a.get("ok") is True, "WS single slider value", str(a))
        a, el = wsc.ask({"action": "send_command", "deviceId": lights, "command": "Brightness"})
        check(a and a.get("code") == 400 and a.get("error") == "value required", "WS slider without a value: 400", str(a))
        m7 = br.mark()
        a, el = wsc.ask({"action": "send_command", "deviceId": lights, "command": ["StepA", "StepB"], "delay_secs": 0.15})
        got = br.wait_cmds(m7, 2)
        check(a and a.get("ok") is True and a.get("state") == "started" and el < 0.5
              and [x.get("command") for x in got] == ["StepA", "StepB"],
              "WS list: answered at once, both sent in order", "%s %.2f %s" % (a, el, [x.get("command") for x in got]))
        a, el = wsc.ask({"action": "send_command", "deviceId": lights, "command": ["Brightness", "StepA"]})
        check(a and a.get("code") == 400 and a.get("error") == "value required", "WS list naming a slider: 400", str(a))
        a, el = wsc.ask({"action": "send_command", "deviceId": lights, "command": ["StepA", "Nope"]})
        check(a and a.get("code") == 404, "WS list with an unknown command: 404", str(a))
        a, el = wsc.ask({"action": "send_command", "deviceId": "nope", "command": "VolumeUp", "value": 1.5})
        b, el = wsc.ask({"action": "send_command", "deviceId": "1", "command": "Nope", "value": 1.5})
        check(a and a.get("code") == 400 and a.get("error") == "value must be an integer" and b and b.get("code") == 400
              and b.get("error") == "value must be an integer",
              "WS non-integer value to an unknown device or command: 400 as before", "%s %s" % (a, b))
        # a release of a slider while a job runs (so it is queued): no value needed, as at once
        a, el = wsc.ask({"action": "send_command", "deviceId": lights, "command": ["StepA", "StepB"], "delay_secs": 0.6})
        b, el = wsc.ask({"action": "send_command", "deviceId": lights, "command": "Brightness", "cmdAction": "release"})
        check(a and a.get("ok") is True and b and b.get("ok") is True,
              "WS release of a slider behind a running job: 200, no value needed", "%s %s" % (a, b))
        time.sleep(1.0)

        # ---- the main loop busy past the time limit (an activity step's 2 s device gap): the
        # answer came after 0.7 s and waited in the socket, so it counts (200), not 504
        st, r = call("GET", "/api/devices", None, session)
        devs = (r or {}).get("devices") if isinstance(r, dict) else r
        d1 = next((d for d in devs or [] if str(d.get("id")) == "1"), None)
        old_gap = (d1 or {}).get("interDeviceDelay")
        d1 = dict(d1 or {}, interDeviceDelay=2000)
        st, r = call("POST", "/api/device-save", d1, session)
        st2, r2 = call("POST", "/api/activity-save", {"id": "42", "name": "Slow gap", "deviceIds": [],
                                                      "startSequence": [{"type": "Command", "deviceId": "1",
                                                                         "command": "VolumeUp"}],
                                                      "stopSequence": []}, session)
        check(st == 200 and st2 == 200, "device 1 with a 2 s gap, an activity sending to it", "%s %s %s %s" % (st, r, st2, r2))
        time.sleep(1.2)
        lt0 = len(log_text(log))
        t0 = time.time()
        th, box = in_thread(send, lights, "AfterAWhile", session)
        time.sleep(0.05)
        st2, r2 = call("POST", "/api/activity", {"activity": "42"}, session)
        th.join(8)
        el = time.time() - t0
        st, r = box.get("r", (0, None))
        busy = "Orch" in log_text(log)[lt0:]
        check(st == 200 and (r or {}).get("ok") is True and el > TIMEOUT_MS / 1000.0 and busy,
              "an answer in time read after a busy main loop: 200", "%s %s %.2f %s" % (st, r, el, st2))
        call("POST", "/api/poweroff", {}, session)
        time.sleep(2.5)
        d1 = dict(d1)
        if old_gap is None:
            d1.pop("interDeviceDelay", None)
        else:
            d1["interDeviceDelay"] = old_gap
        call("POST", "/api/device-save", d1, session)
        call("POST", "/api/activity-delete", {"id": "42"}, session)

        # ---- MQTT: refused without a broker login, then sent with one
        cmdc = MockClient("127.0.0.1", broker.port, "commander")
        cmdc.subscribe(BASE + "/cmd/response")
        time.sleep(0.3)
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "send_command", "deviceId": lights, "command": "PowerOn",
                                                "id": "m1"}), qos=1)
        mm = cmdc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"m1"' in p)
        resp = json.loads(mm[1]) if mm else {}
        check(resp.get("ok") is False and resp.get("code") == 403 and "user name and a password" in resp.get("error", ""),
              "MQTT without a broker login: 403", str(resp))
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "send_command", "deviceId": lights,
                                                "command": ["StepA", "StepB"], "id": "m1b"}), qos=1)
        mm = cmdc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"m1b"' in p)
        resp = json.loads(mm[1]) if mm else {}
        check(resp.get("ok") is False and resp.get("code") == 403, "MQTT list without a broker login: 403", str(resp))
        m8a = br.mark()
        lt0 = len(log_text(log))
        cmdc.publish(BASE + "/command/%s/StepC" % lights, "", qos=1)
        cmdc.publish(BASE + "/send_command", json.dumps({"device_id": lights, "command": "StepA"}), qos=1)
        time.sleep(1.0)
        delta = log_text(log)[lt0:]
        check(br.since(m8a) == [] and delta.count("Home Assistant devices take commands over MQTT only") >= 2,
              "MQTT topics without a reply and no broker login: nothing sent, logged", "%s %s" % (br.since(m8a), delta[-300:]))
        st, r = call("POST", "/api/mqtt-save", dict(mqtt_cfg, username="hub", password="pw"), session)
        check(st == 200, "MQTT login saved", "%s %s" % (st, r))
        time.sleep(1.5)
        cmdc.close()
        cmdc = MockClient("127.0.0.1", broker.port, "commander2")
        cmdc.subscribe(BASE + "/cmd/response")
        time.sleep(0.3)
        m8 = br.mark()
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "send_command", "deviceId": lights, "command": "PowerOn",
                                                "id": "m2"}), qos=1)
        mm = cmdc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"m2"' in p)
        resp = json.loads(mm[1]) if mm else {}
        got = br.wait_cmds(m8, 1)
        check(resp.get("ok") is True and got and got[0].get("origin") == "mqtt",
              "MQTT with a broker login: sent (origin mqtt), reply after the result", "%s %s" % (resp, got))
        time.sleep(0.6)
        m8b = br.mark()
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "send_command", "deviceId": lights,
                                                "command": ["StepA", "StepB"], "delay_secs": 0.2, "id": "m3"}), qos=1)
        cmdc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"m3"' in p)
        got = br.wait_cmds(m8b, 2, 3.0)
        time.sleep(0.6)
        cmdc.publish(BASE + "/command/%s/StepC" % lights, "", qos=1)
        got = br.wait_cmds(m8b, 3, 3.0)
        check([(x.get("command"), x.get("origin")) for x in got] == [("StepA", "mqtt"), ("StepB", "mqtt"), ("StepC", "mqtt")],
              "MQTT queued job and topic with a broker login: sent, origin mqtt", str([(x.get("command"), x.get("origin")) for x in got]))
        # the broker login is checked again when each step of a queued job runs: removed while
        # the job waits, the steps after it are refused
        time.sleep(0.6)
        m8c = br.mark()
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "send_command", "deviceId": lights,
                                                "command": ["StepA", "StepB", "StepC"], "delay_secs": 1.5,
                                                "id": "m4"}), qos=1)
        first = br.wait_cmds(m8c, 1, 3.0)
        st, r = call("POST", "/api/mqtt-save", dict(mqtt_cfg, username="", password=""), session)
        time.sleep(3.6)
        got = br.since(m8c)
        check(st == 200 and [x.get("command") for x in first[:1]] == ["StepA"] and [x.get("command") for x in got] == ["StepA"],
              "a queued MQTT job whose broker login went: the later steps are refused",
              "%s %s" % (st, [x.get("command") for x in got]))
        st, r = call("POST", "/api/mqtt-save", dict(mqtt_cfg, username="hub", password="pw"), session)
        time.sleep(1.5)
        cmdc.close()

        # ---- remote keys: origin remote + slot, never block the key channel, order per device
        time.sleep(0.3)
        m9 = br.mark()
        key(1, "tap", lights, "Slow1")
        key(1, "tap", lights, "Slow2")
        key(1, "tap", lights, "StepA")
        key(1, "tap", lights, "StepB")
        key(1, "tap", lights, "StepC")
        got = br.timed_since(m9)
        deadline = time.time() + 2
        while len(got) < 5 and time.time() < deadline:
            time.sleep(0.02)
            got = br.timed_since(m9)
        names = [x[1].get("command") for x in got]
        span = got[-1][0] - got[0][0] if len(got) == 5 else 99
        check(names == ["Slow1", "Slow2", "StepA", "StepB", "StepC"] and span < 0.6,
              "remote keys: sent in order, none waits for a result", "%s %.2f" % (names, span))
        check(all(x[1].get("origin") == "remote" and x[1].get("slot") == 1 for x in got), "remote keys: origin remote, slot",
              str([(x[1].get("origin"), x[1].get("slot")) for x in got]))

        # ---- a held step key: one tick per result, at most every 300 ms; none in flight twice
        time.sleep(1.2)
        m10 = br.mark()
        key(1, "press", lights, "BrightUp")
        for _ in range(4):
            time.sleep(0.3)
            key(1, "hold", lights, "BrightUp")
        time.sleep(0.1)
        key(1, "release", lights, "BrightUp")
        time.sleep(0.4)
        got = br.timed_since(m10)
        gaps = [round(got[i + 1][0] - got[i][0], 2) for i in range(len(got) - 1)]
        check(3 <= len(got) <= 5 and all(g >= 0.2 for g in gaps) and all(x[1].get("command") == "BrightUp" for x in got),
              "held step key: press, then ticks no closer than 250 ms (the beat is 300 ms)", "%d %s" % (len(got), gaps))
        m11 = br.mark()
        key(1, "press", lights, "SlowUp")
        for _ in range(3):
            time.sleep(0.3)
            key(1, "hold", lights, "SlowUp")
        key(1, "release", lights, "SlowUp")
        time.sleep(0.3)
        check(len(br.since(m11)) == 1, "a held key whose command is unanswered sends no tick", str(len(br.since(m11))))
        time.sleep(1.2)
        m12 = br.mark()
        key(1, "press", lights, "PowerOn")
        for _ in range(3):
            time.sleep(0.3)
            key(1, "hold", lights, "PowerOn")
        key(1, "release", lights, "PowerOn")
        time.sleep(0.3)
        check(len(br.since(m12)) == 1, "a held key that is not a step command sends no tick", str(len(br.since(m12))))
        # a held key the checks refuse (a slider without a value) is logged once, not per beat
        lt0 = len(log_text(log))
        key(1, "press", lights, "Brightness")
        for _ in range(4):
            time.sleep(0.3)
            key(1, "hold", lights, "Brightness")
        key(1, "release", lights, "Brightness")
        time.sleep(0.4)
        delta = log_text(log)[lt0:]
        check(delta.count("Command 'Brightness' of device 'Living lights' not sent") == 1,
              "a refused held key: one log line for the press, none per beat", delta[-400:])

        # ---- activity: power by class, a held step, dry run and real
        act = {"id": "30", "name": "Fan time", "deviceIds": [fan, lights],
               "startSequence": [{"type": "Command", "deviceId": lights, "command": "BrightUp", "hold": 1000},
                                 {"type": "Command", "deviceId": lights, "command": "FastForward"},
                                 {"type": "Command", "deviceId": lights, "command": "Favourite scene"}],
               "stopSequence": []}
        st, r = call("POST", "/api/activity-save", act, session)
        check(st == 200, "activity with Home Assistant devices saved", "%s %s" % (st, r))
        # a test sequence (4.8): its Home Assistant step is sent at once, origin api
        m13a = br.mark()
        t0 = time.time()
        st, r = call("POST", "/api/activity-test-sequence",
                     {"steps": [{"type": "Command", "deviceId": lights, "command": "Slow2"}]}, session)
        got = br.wait_cmds(m13a, 1)
        check(st == 200 and time.time() - t0 < 0.8 and got and got[0].get("origin") == "api",
              "a test sequence's Home Assistant step: sent, not waited for", "%s %s %.2f %s" % (st, r, time.time() - t0, got))
        time.sleep(1.1)
        st, r = call("POST", "/api/activity", {"activity": "30", "dry_run": True}, session)
        steps = (r or {}).get("steps") or []
        sent = [(s.get("deviceId"), s.get("command")) for s in steps]
        check(st == 200 and (fan, "Flip") in sent and (fan, "PowerOn") not in sent and (lights, "PowerOn") in sent
              and not any(s.get("notSent") for s in steps),
              "dry run: power on by class (the toggle Flip, not an action named PowerOn)", "%s %s" % (st, sent))
        time.sleep(1.2)
        m13 = br.mark()
        st, r = call("POST", "/api/activity", {"activity": "30"}, session)
        deadline = time.time() + 8
        while time.time() < deadline:
            st2, r2 = call("GET", "/api/activity", None, session)
            if (r2 or {}).get("activity") == "30" and not (r2 or {}).get("busy"):
                break
            time.sleep(0.2)
        time.sleep(0.4)
        got = br.since(m13)
        keys = [(x.get("device"), x.get("commandKey")) for x in got]
        check(st == 200 and (fan, "t") in keys and (fan, "x") not in keys and (lights, "on") in keys
              and all(x.get("origin") == "activity" for x in got), "real run: power by class, origin activity", str(keys))
        ups = [x for x in got if x.get("commandKey") == "up"]
        check(2 <= len(ups) <= 5, "a held step's ticks reach the bridge (1 s hold)", str(len(ups)))

        # ---- Help: origin repair; the toggle question answered off sends the toggle
        time.sleep(0.3)
        m14 = br.mark()
        st, r = call("POST", "/api/activity/help", {}, session)
        tdev = [d.get("id") for d in (r or {}).get("toggleDevices") or []]
        check(st == 200 and fan in tdev, "Help asks about the device whose power is a toggle by class", "%s %s" % (st, r))
        st, r = call("POST", "/api/activity/help/answer", {"device": fan, "on": False}, session)
        time.sleep(2.5)  # Help's steps go out with the device gaps
        got = br.since(m14)
        check(st == 200 and any(x.get("device") == fan and x.get("commandKey") == "t" for x in got)
              and got and all(x.get("origin") == "repair" for x in got), "Help sends with origin repair",
              str([(x.get("command"), x.get("origin")) for x in got]))

        # ---- Help over MQTT without a broker login (12.1): Help's own steps run as the activity's,
        # but the answer is one device command chosen by the caller: refused (403), nothing sent,
        # and the question stays open for an answer by another way
        st, r = call("POST", "/api/mqtt-save", dict(mqtt_cfg, username="", password=""), session)
        check(st == 200, "MQTT login removed", "%s %s" % (st, r))
        time.sleep(1.5)
        hc = MockClient("127.0.0.1", broker.port, "helper")
        hc.subscribe(BASE + "/cmd/response")
        time.sleep(0.3)
        m14a = br.mark()
        hc.publish(BASE + "/cmd", json.dumps({"action": "activity_help", "id": "h1"}), qos=1)
        mm = hc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"h1"' in p)
        hresp = json.loads(mm[1]) if mm else {}
        hdev = [d.get("id") for d in hresp.get("toggleDevices") or []]
        time.sleep(2.5)  # Help's own steps (origin repair, the activity's rule)
        rep_steps = br.since(m14a)
        check(any(x.get("origin") == "repair" for x in rep_steps),
              "Help over MQTT without a broker login: the activity's own steps go out (origin repair)",
              str([(x.get("command"), x.get("origin")) for x in rep_steps]))
        m14b = br.mark()
        hc.publish(BASE + "/cmd", json.dumps({"action": "activity_help_answer", "device": fan, "on": False,
                                              "id": "h2"}), qos=1)
        mm = hc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"h2"' in p)
        aresp = json.loads(mm[1]) if mm else {}
        time.sleep(0.5)
        check(hresp.get("ok") is True and fan in hdev and aresp.get("ok") is False and aresp.get("code") == 403
              and "user name and a password" in aresp.get("error", "") and br.since(m14b) == [],
              "Help's answer over MQTT without a broker login: 403, nothing sent",
              "%s %s %s" % (hdev, aresp, br.since(m14b)))
        st, r = call("POST", "/api/activity/help/answer", {"device": fan, "on": False}, session)
        got = br.wait_cmds(m14b, 1)
        check(st == 200 and got and got[0].get("device") == fan and got[0].get("commandKey") == "t"
              and got[0].get("origin") == "repair", "the refused answer stays open: answered over REST, sent (repair)",
              "%s %s %s" % (st, r, got))
        hc.close()

        # ---- a power step in an activity's own sequence, for a device both activities use, is
        # left out by its class on a HomeAssistant device, not by its name: Flip (power_toggle)
        # goes, the action named PowerOn stays
        st, r = call("POST", "/api/activity-save", {"id": "33", "name": "Fan only", "deviceIds": [fan],
                                                    "startSequence": [{"type": "Command", "deviceId": fan, "command": "Flip"},
                                                                      {"type": "Command", "deviceId": fan, "command": "PowerOn"}],
                                                    "stopSequence": []}, session)
        st2, r2 = call("POST", "/api/activity", {"activity": "33", "dry_run": True}, session)
        sent = [(x.get("deviceId"), x.get("command")) for x in (r2 or {}).get("steps") or []]
        check(st == 200 and st2 == 200 and (fan, "PowerOn") in sent and (fan, "Flip") not in sent,
              "shared device: a power step by class left out, an action named PowerOn kept", "%s %s" % (st2, sent))
        call("POST", "/api/activity-delete", {"id": "33"}, session)

        # ---- a Bluetooth device's reconnect trigger on a Home Assistant command fires (12.3
        # counts btTriggerDeviceId as a reference), as on an infrared one
        st, r = call("POST", "/api/device-save", {"name": "BT box", "type": "BT", "bdaddr": "00:11:22:33:44:5A",
                                                  "btAutoReconnect": 1, "btTriggerDeviceId": lights,
                                                  "btTriggerCommandName": "StepA", "btReconnectDelaySec": 2}, session)
        btbox = (r or {}).get("deviceId")
        time.sleep(0.7)
        lt0 = len(log_text(log))
        m16t = br.mark()
        st2, r2 = send(lights, "StepA", session)
        time.sleep(0.5)
        delta = log_text(log)[lt0:]
        check(st == 200 and btbox and st2 == 200 and br.since(m16t)
              and "BT reconnect simulated: 00:11:22:33:44:5A" in delta,
              "a BT reconnect trigger on a Home Assistant command fires", "%s %s %s %s" % (st, r, st2, delta[-300:]))
        call("POST", "/api/device-delete", {"id": btbox}, session)
        # ---- an activity step naming a code for a HomeAssistant device that has no such command:
        # never sent as infrared (12.4)
        code_ha = "0000 006D 0000 0002 0010 0010 0010 0030"
        code_ir = "0000 006D 0000 0002 0020 0020 0020 0060"
        st, r = call("POST", "/api/activity-save", {"id": "35", "name": "Code step", "deviceIds": [],
                                                    "startSequence": [{"type": "Command", "deviceId": heater, "command": code_ha},
                                                                      {"type": "Command", "deviceId": "1", "command": code_ir}],
                                                    "stopSequence": []}, session)
        lt0 = len(log_text(log))
        st2, r2 = call("POST", "/api/activity", {"activity": "35"}, session)
        deadline = time.time() + 10
        while time.time() < deadline:
            st3, r3 = call("GET", "/api/activity", None, session)
            if (r3 or {}).get("activity") == "35" and not (r3 or {}).get("busy"):
                break
            time.sleep(0.2)
        time.sleep(0.3)
        delta = log_text(log)[lt0:]
        check(st == 200 and st2 == 200 and "IR Keycode simulated: " + code_ha not in delta
              and "IR Keycode simulated: " + code_ir in delta,
              "a step naming a code: infrared for device 1, never for a HomeAssistant device without that command",
              "%s %s %s" % (st2, r2, delta[-400:]))
        call("POST", "/api/activity-delete", {"id": "35"}, session)

        # ---- Combined device: an ha command goes through the device it points at
        st, r = call("POST", "/api/device-save", {"name": "Living combo", "type": "Combined", "transports": ["ir", "ha"]},
                     session)
        combo = (r or {}).get("deviceId")
        st2, r2 = call("POST", "/api/command-save", {"deviceId": combo, "name": "LampOn", "transport": "ha",
                                                     "ha": {"device": lights, "key": "on"}}, session)
        time.sleep(0.2)
        m15 = br.mark()
        st3, r3 = send(combo, "LampOn", session)
        f = (br.wait_cmds(m15, 1) or [{}])[0]
        check(combo and st2 == 200 and st3 == 200 and f.get("device") == lights and f.get("commandKey") == "on"
              and f.get("command") == "PowerOn", "Combined ha command: the frame names the device it points at",
              "%s %s %s %s" % (st2, r2, st3, f))
        m15 = br.mark()
        st, r = send(combo, "LampOn", session, value=0.5)
        check(st == 200, "Combined ha command: value ignored for a button", "%s %s" % (st, r))
        for name, k in (("FanAct", "x"), ("1", "d1"), ("2", "d2")):
            dev_ = fan if k == "x" else lights
            st, r = call("POST", "/api/command-save", {"deviceId": combo, "name": name, "transport": "ha",
                                                       "ha": {"device": dev_, "key": k}}, session)
            check(st == 200, "Combined ha command %s saved" % name, "%s %s" % (st, r))

        # ---- port 8088: a Home Assistant command is refused (403)
        time.sleep(0.2)
        m16 = br.mark()
        rep = legacy_hold(lights, "PowerOn")
        rep2 = legacy_hold(combo, "LampOn")
        time.sleep(0.3)
        check(rep is not None and rep.get("code") == 403 and rep2 is not None and rep2.get("code") == 403
              and br.since(m16) == [], "port 8088 holdAction: 403, nothing sent", "%s %s %s" % (rep, rep2, br.since(m16)))
        rep3 = legacy_hold("1", "VolumeUp")
        check(rep3 is None, "port 8088 holdAction of another device: no reply, as before", str(rep3))
        rep4 = legacy_hold("Living lights", "PowerOn")
        check(rep4 is not None and rep4.get("code") == 403, "port 8088 holdAction naming a Home Assistant device: 403",
              str(rep4))
        # channel digits of a Combined device's ha commands, in a running activity: nothing sent
        st, r = call("POST", "/api/activity-save", {"id": "32", "name": "Combo", "deviceIds": [combo],
                                                    "startSequence": [], "stopSequence": []}, session)
        st2, r2 = call("POST", "/api/activity", {"activity": "32"}, session)
        deadline = time.time() + 8
        while time.time() < deadline:
            st3, r3 = call("GET", "/api/activity", None, session)
            if (r3 or {}).get("activity") == "32" and not (r3 or {}).get("busy"):
                break
            time.sleep(0.2)
        time.sleep(0.3)
        m16b = br.mark()
        lt0 = len(log_text(log))
        rep5 = legacy_cmd("harmony.engine?changeChannel", {"timestamp": 0, "channel": "12"})
        time.sleep(1.0)
        delta = log_text(log)[lt0:]
        check(rep5 is not None and rep5.get("code") == 403 and br.since(m16b) == []
              and "changeChannel 12 refused: digit 1" in delta,
              "port 8088 changeChannel to a Combined device's ha digits: 403 at once, nothing sent, logged",
              "%s %s %s" % (rep5, br.since(m16b), delta[-300:]))
        # a Combined device's ha command named PowerToggle is its power toggle by name, in Help as
        # in the activity queue, whatever class the command it points at has (StepA: action)
        st, r = call("POST", "/api/command-save", {"deviceId": combo, "name": "PowerToggle", "transport": "ha",
                                                   "ha": {"device": lights, "key": "a"}}, session)
        time.sleep(0.3)
        m16c = br.mark()
        st2, r2 = call("POST", "/api/activity/help", {}, session)
        time.sleep(1.5)
        tdev = [d.get("id") for d in (r2 or {}).get("toggleDevices") or []]
        check(st == 200 and st2 == 200 and combo in tdev and not any(x.get("commandKey") == "a" for x in br.since(m16c)),
              "Help: a Combined ha PowerToggle is asked about, not sent", "%s %s %s %s" % (st, r2, tdev, br.since(m16c)))

        # ---- not exported: the device leaves the catalog while the activity keeps it: 409
        call("POST", "/api/poweroff", {}, session)
        st, r = call("POST", "/api/activity-save", {"id": "31", "name": "Fan action", "deviceIds": [lights],
                                                    "startSequence": [{"type": "Command", "deviceId": fan, "command": "PowerOn"},
                                                                      {"type": "Command", "deviceId": heater, "command": "HeatOn"}],
                                                    "stopSequence": []}, session)
        check(st == 200, "an activity naming the fan's action PowerOn", "%s %s" % (st, r))
        st, r = call("POST", "/api/activity-save", {"id": "34", "name": "Heat", "deviceIds": [heater],
                                                    "startSequence": [], "stopSequence": []}, session)
        # the power off can be queued behind Help's re-send of activity 32 (its 1.5 s warm-up): off
        # only once it ran. Between the two the Hub is neither busy nor sending, only queued.
        deadline = time.time() + 8
        while time.time() < deadline:
            st2, r2 = call("GET", "/api/activity", None, session)
            a = r2 if isinstance(r2, dict) else {}
            if a.get("activity") == "-1" and not a.get("busy") and not a.get("sending") and not a.get("queued"):
                break
            time.sleep(0.2)
        st2, r2 = call("POST", "/api/activity", {"activity": "34", "dry_run": True}, session)
        sent = [(x.get("deviceId"), x.get("command")) for x in (r2 or {}).get("steps") or []]
        check(st == 200 and (heater, "HeatOn") in sent and (heater, "HeatTog") not in sent,
              "power on by class: the discrete power_on command", "%s %s" % (st2, sent))
        time.sleep(1.0)
        br.stop()
        time.sleep(4.5)  # the 5 s rule between catalogs (12.2)
        ack = br.catalog([LIGHTS, MEDIA, HEATER_NO_ON])
        br.start()
        st2, r2 = call("POST", "/api/activity", {"activity": "34", "dry_run": True}, session)
        sent = [(x.get("deviceId"), x.get("command")) for x in (r2 or {}).get("steps") or []]
        check((heater, "HeatTog") in sent and (heater, "HeatOn") not in sent,
              "power on by class: the toggle while the discrete command is not exported", "%s %s" % (st2, sent))
        st, r = send(fan, "PowerOn", session)
        check(ack and ack.get("ok") is True and st == 409 and (r or {}).get("error") == "not exported by Home Assistant",
              "a command of a device left out of the catalog: 409", "%s %s %s" % (str(ack)[:120], st, r))
        st, r = send(combo, "FanAct", session)
        check(st == 409 and (r or {}).get("error") == "not exported by Home Assistant",
              "a Combined ha command pointing at a command left out of the catalog: 409", "%s %s" % (st, r))
        rep6 = legacy_hold(fan, "PowerOn")
        check(rep6 is not None and rep6.get("code") == 403, "port 8088 holdAction of a device not exported: 403", str(rep6))
        rep7 = legacy_hold(combo, "FanAct")
        check(rep7 is not None and rep7.get("code") == 403,
              "port 8088 holdAction of a Combined ha command pointing at a command not exported: 403", str(rep7))
        # the WebSocket client stayed idle for longer than the Hub's ping and pong time (40 s):
        # a fresh one for the rest
        wsc.close()
        wsc = WsCaller(admin_tok)
        wsc.collect(0.2)
        call("POST", "/api/activity", {"activity": "31"}, session)
        prog = wsc.collect(4.0, lambda m: m.get("type") == "activity_progress")
        errs = [p.get("error") for p in prog if p.get("error")]
        check(409 in errs, "an activity step of a command not exported: error 409 in activity_progress", str(errs))
        call("POST", "/api/poweroff", {}, session)
        time.sleep(1.0)

        # ---- the bridge leaves with a command waiting: 503 at once; later sends 503
        time.sleep(0.2)
        m17 = br.mark()
        th, box = in_thread(send, lights, "Slow1", session)
        br.wait_cmds(m17, 1)
        t0 = time.time()
        br.close()
        th.join(4)
        el = time.time() - t0
        st, r = box.get("r", (0, None))
        check(st == 503 and (r or {}).get("error") == "Home Assistant not connected" and el < TIMEOUT_MS / 1000.0 - 0.2,
              "bridge closed with a command waiting: 503 before the time limit", "%s %s %.2f" % (st, r, el))
        time.sleep(0.3)
        t0 = time.time()
        st, r = send(lights, "PowerOn", session)
        check(st == 503 and (r or {}).get("error") == "Home Assistant not connected" and time.time() - t0 < 0.5,
              "no bridge: 503 at once", "%s %s" % (st, r))
        a, _ = wsc.ask({"action": "send_command", "deviceId": lights, "command": "PowerOn"})
        check(a and a.get("code") == 503, "no bridge: WS 503", str(a))
        st, r = send(lights, "PowerOn", session, action="release")
        check(st == 200, "a release with no bridge: 200 (nothing to send)", "%s %s" % (st, r))
        st, r = send(lights, "Brightness", session)
        check(st == 400, "no bridge: a missing value is still 400", "%s %s" % (st, r))

        # ---- activity without a bridge: dry run notSent, real run 503 in activity_progress
        st, r = call("POST", "/api/activity", {"activity": "30", "dry_run": True}, session)
        ns = [s.get("notSent") for s in (r or {}).get("steps") or [] if s.get("deviceId") in (lights, fan)]
        check(st == 200 and ns and all(x == "Home Assistant not connected" for x in ns),
              "dry run without a bridge: Home Assistant steps notSent", "%s %s" % (st, ns))
        wsc.collect(0.2)
        st, r = call("POST", "/api/activity", {"activity": "30"}, session)
        prog = wsc.collect(6.0, lambda m: m.get("type") == "activity_progress")
        errs = [p.get("error") for p in prog if p.get("error")]
        fails = [p.get("failedSteps") for p in prog if p.get("failedSteps") is not None]
        check(st == 200 and errs and set(errs) == {503} and fails and max(fails) >= 4,
              "real run without a bridge: every Home Assistant step 503 (none tried as infrared), counted in failedSteps",
              "%s %s %s" % (st, errs, fails))
        call("POST", "/api/poweroff", {}, session)
        time.sleep(1.0)
        wsc.close()

        # ---- authentication off: 403 before anything else
        st, r = call("POST", "/api/system-action", {"action": "auth", "authEnabled": False}, session)
        st2, r2 = send(lights, "PowerOn", None)
        check(st == 200 and st2 == 403 and (r2 or {}).get("error") == "Home Assistant devices need authentication",
              "authentication off: 403", "%s %s %s %s" % (st, r, st2, r2))
        st3, r3 = send("1", "VolumeUp", None)
        check(st3 == 200, "authentication off: other devices still send", "%s %s" % (st3, r3))
        lt0 = len(log_text(log))
        key(1, "tap", lights, "PowerOn")
        time.sleep(0.6)
        delta = log_text(log)[lt0:]
        check("need authentication" in delta, "authentication off: a remote key is refused too", delta[-300:])

    broker.close()
    shutil.rmtree(tmp, ignore_errors=True)
    print("[%s] ha transport: %d failed" % ("PASS" if not failed else "FAIL", failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
