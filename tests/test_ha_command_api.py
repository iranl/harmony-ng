#!/usr/bin/env python3
"""
Sending to Home Assistant devices (docs/API.md 12.4, and "Who may send to these devices" of 12.1)
against hub_daemon_test, with this test as the integration: a fake bridge on port 8089's
WebSocket that sends ha_catalog and answers every ha_command as told (ok, an error, late, never).

Covers: the ha_command frame (requestId, device and command keys, value, origin, slot), a tap on
POST /api/ir-send answered 200 / 502 / 504 / 503, the 5th waiting REST request (503), 33 commands
in flight (the oldest 504 at once), results taken only from the bridge's connection, the bridge
closing while a request waits (503), WebSocket and MQTT send_command answered once the result is
in, origin api / remote (with slot, only from the Hub itself) / mqtt / activity / repair, a held
step key (one in flight, at most every 300 ms, nothing on release, nothing for a command that is
no step), values (400 "value required" / "value out of range"), activity steps without the
bridge ("error": 503, failedSteps, "notSent" in a dry run), the save checks of fixed values
(activity, text form, Test Live, power sequence, key map), port 8088 (403), authentication off
(403) and MQTT without a broker login (403).
"""

import json
import os
import sys
import tempfile
import threading
import time
import uuid

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import SAMPLE_CONFIG, HubHarness, WsClient, _http  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

PORT = 8964
PORT2 = 8965
LEGACY_PORT = 9114
REMOTE_ID = 7654321
HOST = "127.0.0.2"  # not trusted as loopback
USERS = {
    "auth_enabled": True,
    "users": [{"username": "admin", "password": "secret123", "role": "admin"}],
}
INST = "8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f"
BASE = "harmony/hacmd"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def call(method, path, body=None, tok=None, host=HOST, port=PORT, timeout=6.0):
    hdrs = {"Content-Type": "application/json"}
    if tok:
        hdrs["Authorization"] = "Bearer %s" % tok
    data = json.dumps(body).encode("utf-8") if body is not None else None
    return _http(host, port, method, path, data, hdrs, timeout)


def login(user, password, port=PORT):
    st, r = call("POST", "/api/auth/token", {"username": user, "password": password}, port=port)
    tok = r.get("access_token") if isinstance(r, dict) else None
    check(st == 200 and tok, "login %s" % user, "%s %s" % (st, r))
    return tok


def make_pat(session, name, role, port=PORT):
    st, r = call("POST", "/api/auth/tokens", {"name": name, "role": role}, session, port=port)
    return r.get("token") if isinstance(r, dict) else None


def cmd(key, name, kind="button", cls="action", **extra):
    c = {"key": key, "name": name, "label": name, "kind": kind, "class": cls}
    c.update(extra)
    return c


TV_KEY = "5d1c0b9a8f7e4d3c2b1a0f9e8d7c6b5a"
TV = {"key": TV_KEY, "name": "Living TV", "group": "media_player", "area": "Living room", "state": True,
      "commands": [cmd("power_on", "PowerOn", cls="power_on"),
                   cmd("vol_up", "VolumeUp", cls="step"),
                   cmd("mute", "Mute", "switch", "toggle"),
                   cmd("level", "Level", "slider", stateField="volume"),
                   cmd("source", "Source", "select", "input", options=["HDMI 1", "HDMI 2"])]}


class Bridge:
    """The integration: one WebSocket; a catalog answered by an ack; then a thread that answers
    every ha_command as `mode` says: "ok", "error", "silence", or a number (seconds, then ok)."""

    def __init__(self, tok, host=HOST, port=PORT):
        self.ws = WsClient(host, port, "/ws?token=%s" % tok, timeout=5.0)
        self.ws.recv_json(3.0)  # snapshot
        self.lock = threading.Lock()
        self.cmds = []  # (arrival time, frame)
        self.mode = "ok"
        self.error = "Entity unavailable"
        self.thread = None
        self.stop_flag = False
        self.closed = False

    def catalog(self, devices, timeout=10.0):
        self.ws.send_json({"action": "ha_catalog", "msgId": 1, "instance": INST, "name": "Home", "devices": devices})
        deadline = time.time() + timeout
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
            msg = json.loads(data.decode("utf-8", "replace"))
            if msg.get("type") == "ack" and msg.get("msgId") == 1:
                return msg
        return None

    def start(self):
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _answer(self, frame, ok, error=None):
        r = {"action": "ha_command_result", "requestId": frame.get("requestId"), "ok": ok}
        if error:
            r["error"] = error
        try:
            with self.lock:
                self.ws.send_json(r)
        except OSError:
            pass

    def _run(self):
        while not self.stop_flag:
            try:
                fr = self.ws.recv_frame(0.2)
            except (ConnectionError, OSError):
                self.closed = True
                return
            if fr is None:
                continue
            op, data = fr
            if op == 0x9:
                with self.lock:
                    self.ws.send_frame(0xA, data)
                continue
            if op == 0x8:
                self.closed = True
                return
            if op != 0x1:
                continue
            msg = json.loads(data.decode("utf-8", "replace"))
            if msg.get("type") != "ha_command":
                continue
            with self.lock:
                self.cmds.append((time.time(), msg))
                mode, error = self.mode, self.error
            if mode == "ok":
                self._answer(msg, True)
            elif mode == "error":
                self._answer(msg, False, error)
            elif isinstance(mode, (int, float)):
                threading.Timer(mode, self._answer, (msg, True)).start()

    def set_mode(self, mode):
        with self.lock:
            self.mode = mode

    def mark(self):
        with self.lock:
            return len(self.cmds)

    def since(self, mark):
        with self.lock:
            return [m for _, m in self.cmds[mark:]]

    def since_timed(self, mark):
        with self.lock:
            return list(self.cmds[mark:])

    def send(self, obj):
        with self.lock:
            self.ws.send_json(obj)

    def close(self):
        self.stop_flag = True
        if self.thread:
            self.thread.join(2)
        self.ws.close()


def id_ok(rid):
    return isinstance(rid, str) and 8 <= len(rid) <= 16 and all(c.isdigit() or "a" <= c <= "z" for c in rid)


def ir_send(body, tok=None, host=HOST, port=PORT, gap=0.1):
    """gap: a pause first, so two presses of one key are not within the 90 ms duplicate filter"""
    time.sleep(gap)
    t0 = time.time()
    st, r = call("POST", "/api/ir-send", body, tok, host=host, port=port)
    return st, (r if isinstance(r, dict) else {}), time.time() - t0


def wait_cmds(bridge, mark, n, timeout=3.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        got = bridge.since(mark)
        if len(got) >= n:
            return got
        time.sleep(0.02)
    return bridge.since(mark)


def ws_acks(ws, ids, timeout):
    """The acks of the msgIds in ids: {msgId: (arrival time, ack)}"""
    got = {}
    deadline = time.time() + timeout
    while len(got) < len(ids) and time.time() < deadline:
        m = ws.recv_json(max(0.05, deadline - time.time()))
        if isinstance(m, dict) and m.get("type") == "ack" and m.get("msgId") in ids:
            got[m["msgId"]] = (time.time(), m)
    return got


def log_text(path):
    with open(path, "rb") as f:
        return f.read().decode("utf-8", "replace")


def part_sends(hub, session, bridge, tv, log_path):
    print("[-] sends from POST /api/ir-send: codes, frame, values")
    # ---- 200: the frame
    bridge.set_mode("ok")
    mark = bridge.mark()
    st, r, dt = ir_send({"deviceId": tv, "command": "PowerOn"}, session)
    check(st == 200 and r.get("ok") is True, "tap answered 200 once the bridge says ok", "%s %s" % (st, r))
    fr = (bridge.since(mark) or [{}])[0]
    check(fr.get("type") == "ha_command" and id_ok(fr.get("requestId")), "ha_command with a requestId of 8 to 16 [0-9a-z]", str(fr))
    check(fr.get("device") == tv and fr.get("deviceKey") == TV_KEY and fr.get("command") == "PowerOn"
          and fr.get("commandKey") == "power_on", "device, deviceKey, command, commandKey", str(fr))
    check(fr.get("origin") == "api" and "slot" not in fr and "value" not in fr, "origin api, no slot, no value", str(fr))
    check(isinstance(fr.get("ts"), int) and abs(fr["ts"] - time.time()) < 60, "ts: the Hub's clock in seconds", str(fr.get("ts")))

    # ---- 502: the integration's error
    bridge.set_mode("error")
    st, r, dt = ir_send({"deviceId": tv, "command": "PowerOn"}, session)
    check(st == 502 and r.get("ok") is False and r.get("error") == "Entity unavailable",
          "ok false: 502 with the integration's error", "%s %s" % (st, r))

    # ---- late but within 2 s: 200; never: 504 after 2 s
    bridge.set_mode(1.0)
    st, r, dt = ir_send({"deviceId": tv, "command": "Mute"}, session)
    check(st == 200 and 0.9 <= dt < 2.0, "a result after 1 s: 200", "%s %s %.2f" % (st, r, dt))
    bridge.set_mode("silence")
    st, r, dt = ir_send({"deviceId": tv, "command": "PowerOn"}, session)
    check(st == 504 and r.get("error") == "Home Assistant did not answer" and 1.9 <= dt < 3.5,
          "no result: 504 after 2 s", "%s %s %.2f" % (st, r, dt))
    # its late result is ignored (no crash, nothing answered)
    late = bridge.since(bridge.mark() - 1)[-1]
    bridge._answer(late, True)

    # ---- values
    bridge.set_mode("ok")
    mark = bridge.mark()
    st, r, _ = ir_send({"deviceId": tv, "command": "Level", "value": 0.25}, session)
    fr = (bridge.since(mark) or [{}])[0]
    check(st == 200 and fr.get("value") == 0.25 and fr.get("commandKey") == "level", "slider 0.25 sent as its value", "%s %s" % (st, fr))
    mark = bridge.mark()
    st, r, _ = ir_send({"deviceId": tv, "command": "Source", "value": "HDMI 2"}, session)
    fr = (bridge.since(mark) or [{}])[0]
    check(st == 200 and fr.get("value") == "HDMI 2", "select option sent as its value", "%s %s" % (st, fr))
    mark = bridge.mark()
    for value, text in ((None, "value required"), (1.5, "value out of range"), (-0.1, "value out of range"),
                        ("0.5", "value out of range"), ("HDMI 3", None)):
        body = {"deviceId": tv, "command": "Level" if value != "HDMI 3" else "Source"}
        if value is not None:
            body["value"] = value
        st, r, _ = ir_send(body, session)
        check(st == 400 and r.get("error") == (text or "value out of range"),
              "value %r: 400 %s" % (value, text or "value out of range"), "%s %s" % (st, r))
    # an option longer than any option can be (31 bytes): out of range, not missing
    st, r, _ = ir_send({"deviceId": tv, "command": "Source", "value": "H" * 200}, session)
    check(st == 400 and r.get("error") == "value out of range", "a 200-byte value: 400 value out of range", "%s %s" % (st, r))
    time.sleep(0.2)
    check(bridge.since(mark) == [], "a refused value sends nothing", str(bridge.since(mark)))
    mark = bridge.mark()
    st, r, _ = ir_send({"deviceId": tv, "command": "PowerOn", "value": 0.5}, session)
    fr = (bridge.since(mark) or [{}])[0]
    check(st == 200 and "value" not in fr, "a button takes no value: sent without one", "%s %s" % (st, fr))

    # ---- origin follows the sender: remote (with its slot) only from the Hub itself
    mark = bridge.mark()
    st, r, _ = ir_send({"deviceId": tv, "command": "PowerOn", "origin": "remote", "slot": 3}, host="127.0.0.1")
    fr = (wait_cmds(bridge, mark, 1) or [{}])[0]
    check(st == 200 and fr.get("origin") == "remote" and fr.get("slot") == 3,
          "origin remote with slot, from the Hub itself (hub_rf's fallback)", "%s %s %s" % (st, r, fr))
    time.sleep(0.1)
    mark = bridge.mark()
    st, r, _ = ir_send({"deviceId": tv, "command": "Mute", "origin": "bt_remote"}, host="127.0.0.1")
    fr = (wait_cmds(bridge, mark, 1) or [{}])[0]
    check(fr.get("origin") == "bt_remote" and "slot" not in fr, "origin bt_remote (hub_btstack)", str(fr))
    mark = bridge.mark()
    st, r, _ = ir_send({"deviceId": tv, "command": "PowerOn", "origin": "remote", "slot": 3}, session)
    fr = (bridge.since(mark) or [{}])[0]
    check(st == 200 and fr.get("origin") == "api" and "slot" not in fr,
          "another client saying origin remote is api", "%s %s" % (st, fr))
    # a remote's key does not wait for the result
    bridge.set_mode("silence")
    st, r, dt = ir_send({"deviceId": tv, "command": "Mute", "origin": "remote", "slot": 1}, host="127.0.0.1")
    check(st == 200 and dt < 1.0, "a remote's key is handed over, not waited for", "%s %s %.2f" % (st, r, dt))
    st, r, dt = ir_send({"deviceId": tv, "command": "PowerOn", "live": True}, session)
    check(st == 200 and dt < 1.0, "a live press is handed over, not waited for", "%s %s %.2f" % (st, r, dt))
    time.sleep(2.2)


def part_limits(hub, session, bridge, tv, admin_tok, log_path):
    print("[-] limits: 4 waiting REST requests, 32 commands in flight, results from the bridge only")
    bridge.set_mode("silence")
    results = [None] * 5

    def one(i, command):
        results[i] = ir_send({"deviceId": tv, "command": command}, session)

    ths = []
    for i in range(4):
        th = threading.Thread(target=one, args=(i, ("PowerOn", "Mute")[i % 2]))
        th.start()
        ths.append(th)
        time.sleep(0.1)  # not within 90 ms of the same key
    time.sleep(0.3)
    mark = bridge.mark()
    st, r, dt = ir_send({"deviceId": tv, "command": "Level", "value": 0.5}, session)
    check(st == 503 and r.get("error") == "too many waiting Home Assistant commands" and dt < 1.0,
          "the 5th waiting request: 503 at once", "%s %s %.2f" % (st, r, dt))
    time.sleep(0.1)
    check(bridge.since(mark) == [], "the 5th is not sent", str(bridge.since(mark)))
    for th in ths:
        th.join(5)
    check(all(x and x[0] == 504 for x in results[:4]), "the 4 waiting requests: 504", str([x[:2] if x else None for x in results[:4]]))
    st, r, _ = ir_send({"deviceId": tv, "command": "PowerOn"}, session)
    check(st == 504, "the places are given back: a 5th request waits again", "%s %s" % (st, r))

    # ---- 33 in flight over WebSocket: the oldest answered 504 at once
    ws = WsClient(HOST, PORT, "/ws?token=%s" % admin_tok, timeout=5.0)
    ws.recv_json(3.0)
    mark = bridge.mark()
    t0 = time.time()
    for i in range(33):
        ws.send_json({"action": "send_command", "msgId": 1000 + i, "deviceId": tv,
                      "command": ("PowerOn", "Mute")[i % 2]})
    acks = ws_acks(ws, set(range(1000, 1033)), 4.0)
    sent = wait_cmds(bridge, mark, 33)
    first = acks.get(1000)
    check(len(sent) == 33 and len({f.get("requestId") for f in sent}) == 33, "33 commands sent, 33 distinct requestIds",
          "%d sent" % len(sent))
    check(first is not None and first[1].get("code") == 504 and first[0] - t0 < 1.5,
          "the oldest answered 504 at once when a 33rd is sent", str(first and (round(first[0] - t0, 2), first[1])))
    late = [a for k, a in acks.items() if k != 1000]
    check(len(late) == 32 and all(a[1].get("code") == 504 and a[0] - t0 >= 1.8 for a in late),
          "the 32 others: 504 after their 2 s", str(sorted(round(a[0] - t0, 2) for a in late)[:3]))
    check(all(a[1].get("error") == "Home Assistant did not answer" for a in acks.values()), "504 text", "")

    # ---- WebSocket send_command: answered once the result is in, with the integration's error
    for mode, code in (("ok", None), ("error", 502), (0.8, None)):
        bridge.set_mode(mode)
        t0 = time.time()
        ws.send_json({"action": "send_command", "msgId": 2000, "deviceId": tv, "command": "PowerOn"})
        a = ws_acks(ws, {2000}, 4.0).get(2000)
        ack = a[1] if a else {}
        if code is None:
            check(ack.get("ok") is True and (mode != 0.8 or a[0] - t0 >= 0.7), "WebSocket send_command, bridge %s: ok" % mode, str(ack))
        else:
            check(ack.get("ok") is False and ack.get("code") == 502 and ack.get("error") == "Entity unavailable",
                  "WebSocket send_command, bridge error: 502 with its text", str(ack))
        time.sleep(0.15)
    bridge.set_mode("ok")
    ws.send_json({"action": "send_command", "msgId": 2001, "deviceId": tv, "command": "Level"})
    a = ws_acks(ws, {2001}, 2.0).get(2001)
    check(a and a[1].get("code") == 400 and a[1].get("error") == "value required", "WebSocket send_command: value required",
          str(a and a[1]))
    ws.send_json({"action": "send_command", "msgId": 2002, "deviceId": tv, "command": "Source", "value": "\\\"" * 40})
    a = ws_acks(ws, {2002}, 2.0).get(2002)
    check(a and a[1].get("code") == 400 and a[1].get("error") == "value out of range",
          "WebSocket send_command: a value too long for any option, value out of range", str(a and a[1]))
    # a list is queued as a job: handed over, its commands go out with origin api
    time.sleep(0.15)
    mark = bridge.mark()
    ws.send_json({"action": "send_command", "msgId": 2003, "deviceId": tv, "command": ["PowerOn", "Mute"], "delay_secs": 0.2})
    a = ws_acks(ws, {2003}, 2.0).get(2003)
    got = wait_cmds(bridge, mark, 2)
    check(a and a[1].get("ok") is True and [f.get("commandKey") for f in got] == ["power_on", "mute"]
          and all(f.get("origin") == "api" for f in got), "WebSocket send_command list: queued, both sent, origin api",
          "%s %s" % (a and a[1], got))
    ws.send_json({"action": "send_command", "msgId": 2004, "device": "Living TV", "command": ["PowerOn", "Mute"]})
    a = ws_acks(ws, {2004}, 2.0).get(2004)
    check(a and a[1].get("code") == 400 and a[1].get("error") == "address Home Assistant devices by id",
          "WebSocket send_command list by the device's name: 400", str(a and a[1]))
    time.sleep(0.5)

    # ---- results from another connection, or an unknown id, are ignored (one log line per connection)
    bridge.set_mode("silence")
    mark = bridge.mark()
    holder = {}

    def wait_one():
        holder["r"] = ir_send({"deviceId": tv, "command": "PowerOn"}, session)

    th = threading.Thread(target=wait_one)
    th.start()
    got = wait_cmds(bridge, mark, 1)
    rid = got[0].get("requestId") if got else ""
    for _ in range(3):
        ws.send_json({"action": "ha_command_result", "requestId": rid, "ok": True})
    bridge.send({"action": "ha_command_result", "requestId": "zzzzzzzzzzzz", "ok": True})
    th.join(5)
    st = holder.get("r", (0,))[0]
    check(st == 504, "a result from another connection is ignored: the request still gets 504", str(holder.get("r")))
    text = log_text(log_path)
    check(text.count("not from the bridge's connection") == 1, "ignored results logged once per connection",
          "%d lines" % text.count("not from the bridge's connection"))
    check("unknown requestId" in text, "an unknown requestId from the bridge is ignored and logged")
    ws.close()


def part_holds(hub, bridge, tv):
    print("[-] held keys: one in flight, at most every 300 ms, nothing on release")
    bridge.set_mode(0.6)
    body = {"deviceId": tv, "command": "VolumeUp", "origin": "remote", "slot": 2}
    mark = bridge.mark()
    t0 = time.time()
    ir_send(dict(body, action="press"), host="127.0.0.1", gap=0)
    time.sleep(0.4)
    ir_send(dict(body, action="hold"), host="127.0.0.1", gap=0)   # 0.4 s: the press waits for its result
    n_pending = len(bridge.since(mark))
    time.sleep(0.4)
    ir_send(dict(body, action="hold"), host="127.0.0.1", gap=0)   # 0.8 s: answered at 0.6, 300 ms passed
    time.sleep(0.1)
    ir_send(dict(body, action="hold"), host="127.0.0.1", gap=0)   # 0.9 s: its own command waits
    time.sleep(0.1)
    ir_send(dict(body, action="release"), host="127.0.0.1", gap=0)
    time.sleep(0.8)
    got = bridge.since_timed(mark)
    check(n_pending == 1, "a hold while the press waits for its result sends nothing", "%d" % n_pending)
    check(len(got) == 2 and all(f.get("commandKey") == "vol_up" and f.get("origin") == "remote" and f.get("slot") == 2
                                for _, f in got),
          "press and one hold sent, nothing on release", str([f for _, f in got]))
    if len(got) == 2:
        check(got[1][0] - got[0][0] >= 0.3, "at least 300 ms between them", "%.2f" % (got[1][0] - got[0][0]))
    # a hold soon after a quick result: not before 300 ms
    bridge.set_mode("ok")
    mark = bridge.mark()
    ir_send(dict(body, action="press"), host="127.0.0.1", gap=0)
    time.sleep(0.1)
    ir_send(dict(body, action="hold"), host="127.0.0.1", gap=0)
    time.sleep(0.35)
    ir_send(dict(body, action="hold"), host="127.0.0.1", gap=0)
    ir_send(dict(body, action="release"), host="127.0.0.1", gap=0)
    time.sleep(0.2)
    check(len(bridge.since(mark)) == 2, "answered at once: a hold within 300 ms sends nothing, after it sends",
          "%d sent" % len(bridge.since(mark)))
    # a command that is no step: a hold sends nothing
    mark = bridge.mark()
    mute = {"deviceId": tv, "command": "Mute", "origin": "remote", "slot": 2}
    ir_send(dict(mute, action="press"), host="127.0.0.1", gap=0)
    time.sleep(0.5)
    ir_send(dict(mute, action="hold"), host="127.0.0.1", gap=0)
    ir_send(dict(mute, action="release"), host="127.0.0.1", gap=0)
    time.sleep(0.2)
    check(len(bridge.since(mark)) == 1, "a held command that is no step: only the press", "%d sent" % len(bridge.since(mark)))


def wait_idle(activity, timeout=20.0):
    end = time.time() + timeout
    while time.time() < end:
        st, r = call("GET", "/api/activity", host="127.0.0.1")
        if isinstance(r, dict) and not r.get("busy") and not r.get("queued") and r.get("activity") == activity:
            return True
        time.sleep(0.1)
    return False


def progress(ws, seconds):
    out = []
    end = time.time() + seconds
    while time.time() < end:
        m = ws.recv_json(max(0.05, end - time.time()))
        if isinstance(m, dict) and m.get("type") == "activity_progress":
            out.append(m)
    return out


def part_saves(hub, session, tv):
    print("[-] saves: a slider or select needs its fixed value")
    good = [{"type": "Command", "deviceId": tv, "command": "PowerOn", "delay": 100},
            {"type": "Command", "deviceId": tv, "command": "Level", "value": 0.5, "delay": 100},
            {"type": "Command", "deviceId": tv, "command": "Source", "value": "HDMI 1", "delay": 100}]
    base = {"id": "77", "name": "HA Watch", "deviceIds": [], "stopSequence": []}
    for steps, text in (([dict(good[1], value=None)], "value required"),
                        ([{k: v for k, v in good[1].items() if k != "value"}], "value required"),
                        ([dict(good[1], value=2)], "value out of range"),
                        ([dict(good[2], value="HDMI 9")], "value out of range")):
        st, r = call("POST", "/api/activity-save", dict(base, startSequence=steps), session)
        check(st == 400 and (r or {}).get("error") == text, "activity-save: %s (400)" % text, "%s %s" % (st, r))
    for wrong in (True, [], {}):
        st, r = call("POST", "/api/activity-save", dict(base, startSequence=[dict(good[2], value=wrong)]), session)
        check(st == 400 and (r or {}).get("error") == "value out of range",
              "activity-save: a value of the wrong type (%r) is out of range, not missing" % (wrong,), "%s %s" % (st, r))
    st, r = call("POST", "/api/activity-save", dict(base, stopSequence=[dict(good[1], value=-1)], startSequence=good), session)
    check(st == 400 and (r or {}).get("error") == "value out of range", "activity-save: the stop sequence is checked too", "%s %s" % (st, r))
    st, r = call("POST", "/api/activity-save", dict(base, startSequence="Command|%s|Level|100" % tv), session)
    check(st == 400 and (r or {}).get("error") == "value required", "activity-save text form naming a slider: value required",
          "%s %s" % (st, r))
    st, r = call("POST", "/api/activity-save", dict(base, startSequence=good), session)
    check(st == 200, "activity-save with fixed values", "%s %s" % (st, r))
    with open(os.path.join(hub.data_dir, "config", "activities.json")) as f:
        act = next((a for a in json.load(f)["activities"] if a.get("id") == "77"), {})
    vals = [s.get("value") for s in act.get("startSequence", [])]
    check(vals == [None, 0.5, "HDMI 1"], "the values are stored with the steps", str(act.get("startSequence")))

    # Test Live: checked before anything goes out
    st, r = call("POST", "/api/activity-test-sequence", {"steps": [{"type": "Command", "deviceId": tv, "command": "Level"}]}, session)
    check(st == 400 and (r or {}).get("error") == "value required", "Test Live: value required", "%s %s" % (st, r))
    st, r = call("POST", "/api/activity-test-sequence", {"steps": "Command|%s|Source|0" % tv}, session)
    check(st == 400 and (r or {}).get("error") == "value required", "Test Live text form: value required", "%s %s" % (st, r))

    # a power sequence step of the device itself (no deviceId)
    st, r = call("POST", "/api/device-save", {"deviceId": tv, "powerOnSequence": [{"type": "Command", "command": "Level"}]}, session)
    check(st == 400 and (r or {}).get("error") == "value required", "device-save: a power step without its value", "%s %s" % (st, r))
    st, r = call("POST", "/api/device-save", {"deviceId": tv, "powerOnSequence": [{"type": "Command", "command": "Source", "value": "HDMI 3"}]}, session)
    check(st == 400 and (r or {}).get("error") == "value out of range", "device-save: an option the command does not have", "%s %s" % (st, r))

    # key maps: a key, a screen button
    key_map = {"activities": {"77": {"buttons": {"VolumeUp": {"type": "device_cmd", "deviceId": tv, "command": "Level"}}}}}
    st, r = call("POST", "/api/rf-mapping-save?slot=2", key_map, session)
    check(st == 400 and (r or {}).get("error") == "value required", "rf-mapping-save: a key without its value", "%s %s" % (st, r))
    key_map["activities"]["77"]["buttons"]["VolumeUp"]["value"] = 0.3
    key_map["activities"]["77"]["screen_buttons"] = [{"label": "In", "deviceId": tv, "command": "Source", "value": "HDMI 5"}]
    st, r = call("POST", "/api/rf-mapping-save?slot=2", key_map, session)
    check(st == 400 and (r or {}).get("error") == "value out of range", "rf-mapping-save: a screen button's option", "%s %s" % (st, r))
    key_map["activities"]["77"]["screen_buttons"][0]["value"] = "HDMI 2"
    st, r = call("POST", "/api/rf-mapping-save?slot=2", key_map, session)
    check(st == 200, "rf-mapping-save with fixed values", "%s %s" % (st, r))
    st, r = call("POST", "/api/rf-mapping-save?slot=2",
                 {"activities": {"77": {"buttons": {"Mute": {"type": "device_cmd", "targetDevice": tv, "command": "Level"}}}}}, session)
    check(st == 400 and (r or {}).get("error") == "value required", "rf-mapping-save: a key bound with targetDevice is checked too",
          "%s %s" % (st, r))
    st, r = call("POST", "/api/remote-mapping-save", {"activities": {"77": {"OK": {"deviceId": tv, "command": "Level"}}}}, session)
    check(st == 400 and (r or {}).get("error") == "value required", "remote-mapping-save (Bluetooth remote): value required",
          "%s %s" % (st, r))


def part_activity(hub, session, bridge, tv, admin_tok):
    print("[-] activity steps: origin activity / repair, the value; without the bridge 503")
    obs = WsClient(HOST, PORT, "/ws?token=%s" % admin_tok, timeout=5.0)
    obs.recv_json(3.0)
    # with the bridge
    bridge.set_mode("ok")
    mark = bridge.mark()
    st, r = call("POST", "/api/activity", {"activity": "77"}, session)
    check(st == 200, "activity 77 starting", "%s %s" % (st, r))
    check(wait_idle("77"), "activity 77 running")
    got = wait_cmds(bridge, mark, 3)
    check([f.get("commandKey") for f in got] == ["power_on", "level", "source"] and all(f.get("origin") == "activity" for f in got),
          "the steps sent with origin activity", str([(f.get("commandKey"), f.get("origin")) for f in got]))
    check(len(got) == 3 and got[1].get("value") == 0.5 and got[2].get("value") == "HDMI 1", "the steps' fixed values",
          str([f.get("value") for f in got]))
    ev = progress(obs, 0.5)
    # Help: re-sends the steps, origin repair
    mark = bridge.mark()
    st, r = call("POST", "/api/activity/help", {"activity": "77"}, session)
    got = wait_cmds(bridge, mark, 3, timeout=5.0)
    check(st == 200 and len(got) >= 2 and all(f.get("origin") == "repair" for f in got),
          "Help re-sends with origin repair", "%s %s %s" % (st, r, [(f.get("commandKey"), f.get("origin")) for f in got]))
    wait_idle("77")

    # without the bridge: the dry run says why, the run reports 503 per step
    bridge.close()
    time.sleep(0.5)
    st, r = call("POST", "/api/activity", {"activity": "-1"}, session)
    wait_idle("-1")
    st, r = call("POST", "/api/activity", {"activity": "77", "dry_run": True}, session)
    steps = (r or {}).get("steps", []) + (r or {}).get("backgroundSteps", [])
    ha_steps = [s for s in steps if s.get("deviceId") == tv]
    check(st == 200 and len(ha_steps) == 3 and all(s.get("notSent") == "Home Assistant not connected" for s in ha_steps),
          "dry run: notSent \"Home Assistant not connected\"", str(steps)[:400])
    progress(obs, 0.2)
    st, r = call("POST", "/api/activity", {"activity": "77"}, session)
    ev = progress(obs, 3.0)
    errs = [e for e in ev if e.get("error") is not None]
    check(len(errs) == 3 and all(e.get("error") == 503 for e in errs), "each Home Assistant step: \"error\": 503",
          str([(e.get("desc"), e.get("error")) for e in ev])[:400])
    fails = [e.get("failedSteps") for e in ev if e.get("failedSteps") is not None]
    check(fails and fails[-1] == 3, "failedSteps counts them", str(fails))
    st, r, dt = ir_send({"deviceId": tv, "command": "PowerOn"}, session)
    check(st == 503 and r.get("error") == "Home Assistant not connected" and dt < 1.0, "no bridge: 503 at once", "%s %s" % (st, r))
    obs.close()


def part_close_while_waiting(session, admin_tok, tv):
    print("[-] the bridge closes while a request waits: 503")
    b = Bridge(admin_tok)
    ack = b.catalog([TV])
    check(isinstance(ack, dict) and ack.get("ok") is True, "bridge back (unchanged catalog)", str(ack)[:200])
    b.start()
    b.set_mode("silence")
    holder = {}

    def wait_one():
        holder["r"] = ir_send({"deviceId": tv, "command": "PowerOn"}, session)

    th = threading.Thread(target=wait_one)
    th.start()
    wait_cmds(b, 0, 1)
    time.sleep(0.3)
    b.close()
    th.join(5)
    st, r, dt = holder.get("r", (0, {}, 0))
    check(st == 503 and r.get("error") == "Home Assistant not connected" and dt < 1.5,
          "503 as soon as the bridge's connection closes", "%s %s %.2f" % (st, r, dt))
    b = Bridge(admin_tok)
    b.catalog([TV])
    b.start()
    return b


def part_hbus(tv):
    print("[-] port 8088: no Home Assistant device")
    ws = WsClient("127.0.0.1", LEGACY_PORT, path="/?domain=svcs.myharmony.com&hubId=%d" % REMOTE_ID, timeout=5.0)
    end = time.time() + 0.5
    while time.time() < end and ws.recv_json(0.1) is not None:
        pass
    rid = str(uuid.uuid4())
    action = json.dumps({"command": "PowerOn", "type": "IRCommand", "deviceId": tv}).replace(":", "::")
    ws.send_json({"hubId": str(REMOTE_ID), "timeout": 5,
                  "hbus": {"cmd": "vnd.logitech.harmony/vnd.logitech.harmony.engine?holdAction", "id": rid,
                           "params": {"status": "press", "timestamp": 0, "verb": "render", "action": action}}})
    reply = None
    end = time.time() + 3
    while time.time() < end:
        m = ws.recv_json(0.5)
        if isinstance(m, dict) and m.get("id") == rid:
            reply = m
            break
    check(reply and reply.get("code") == 403 and reply.get("msg") == "Home Assistant devices need authentication",
          "holdAction to a Home Assistant device: code 403", str(reply))
    # a command the device does not have: 403 too, not 500
    rid = str(uuid.uuid4())
    action = json.dumps({"command": "NoSuchCommand", "type": "IRCommand", "deviceId": tv}).replace(":", "::")
    ws.send_json({"hubId": str(REMOTE_ID), "timeout": 5,
                  "hbus": {"cmd": "vnd.logitech.harmony/vnd.logitech.harmony.engine?holdAction", "id": rid,
                           "params": {"status": "press", "timestamp": 0, "verb": "render", "action": action}}})
    reply = None
    end = time.time() + 3
    while time.time() < end:
        m = ws.recv_json(0.5)
        if isinstance(m, dict) and m.get("id") == rid:
            reply = m
            break
    check(reply and reply.get("code") == 403, "holdAction of an unknown command of a Home Assistant device: code 403", str(reply))
    ws.close()


def part_mqtt(broker, bridge, tv):
    print("[-] MQTT with a broker login: origin mqtt, answered once the result is in")
    c = MockClient("127.0.0.1", broker.port, "hacmd-commander")
    c.subscribe(BASE + "/cmd/response")
    for _ in range(40):
        c.publish(BASE + "/cmd", json.dumps({"id": "p0", "action": "ping"}), qos=1)
        if c.wait_for(BASE + "/cmd/response", 0.5):
            break
    c.drain()
    for mode, ok in (("ok", True), ("error", False)):
        bridge.set_mode(mode)
        mark = bridge.mark()
        c.publish(BASE + "/cmd", json.dumps({"id": "m-%s" % mode, "action": "send_command", "deviceId": tv, "command": "Mute"}), qos=1)
        resp = c.wait_for(BASE + "/cmd/response", 4.0, where=lambda p: json.loads(p).get("id") == "m-%s" % mode)
        r = json.loads(resp[1]) if resp else {}
        fr = (bridge.since(mark) or [{}])[0]
        if ok:
            check(r.get("ok") is True and fr.get("origin") == "mqtt", "MQTT send_command: ok, origin mqtt", "%s %s" % (r, fr))
        else:
            check(r.get("ok") is False and r.get("code") == 502 and r.get("error") == "Entity unavailable",
                  "MQTT send_command: 502 with the integration's error", str(r))
        time.sleep(0.15)
    c.close()


def main():
    print("[-] Home Assistant commands (12.4)")
    with open(os.path.join(SAMPLE_CONFIG, "settings.json")) as f:
        settings = json.load(f)
    settings["legacy_enabled"] = True
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "username": "hub", "password": "pw",
                "baseTopic": BASE, "clientId": "harmony-hacmd", "haDiscovery": False}
    log_path = tempfile.mktemp(prefix="ha_cmd_", suffix=".log")
    ha_backup = []
    try:
        with HubHarness(port=PORT, host=HOST, env={"HARMONY_MQTT_LIVE": "1"}, log_path=log_path,
                        args=["--legacy-port", str(LEGACY_PORT), "--ssdp-port", "0"],
                        extra_config_files={"users.json": USERS, "settings.json": settings},
                        extra_data_files={"mqtt.json": mqtt_cfg},
                        extra_root_files={"luaworks/provision/preferences": {"remoteId": REMOTE_ID}}) as hub:
            session = login("admin", "secret123")
            admin_tok = make_pat(session, "ha-bridge", "admin")
            # no bridge yet
            bridge = Bridge(admin_tok)
            ack = bridge.catalog([TV])
            check(isinstance(ack, dict) and ack.get("ok") is True, "catalog accepted", str(ack)[:200])
            tv = next((d["deviceId"] for d in (ack or {}).get("devices", []) if d.get("key") == TV_KEY), None)
            bridge.start()
            part_sends(hub, session, bridge, tv, log_path)
            part_limits(hub, session, bridge, tv, admin_tok, log_path)
            part_holds(hub, bridge, tv)
            part_mqtt(broker, bridge, tv)
            part_hbus(tv)
            part_saves(hub, session, tv)
            part_activity(hub, session, bridge, tv, admin_tok)
            bridge = part_close_while_waiting(session, admin_tok, tv)
            with open(os.path.join(hub.data_dir, "config", "devices.json")) as f:
                ha_backup = json.load(f)
            # authentication off: the bridge is closed and nobody may send
            st, r = call("POST", "/api/users", {"username": "admin", "role": "admin", "auth_enabled": False}, session)
            check(st == 200, "authentication turned off", "%s %s" % (st, r))
            time.sleep(0.5)
            for host in ("127.0.0.1", HOST):
                st, r, _ = ir_send({"deviceId": tv, "command": "PowerOn"}, host=host)
                check(st == 403 and r.get("error") == "Home Assistant devices need authentication",
                      "authentication off: 403 (from %s)" % host, "%s %s" % (st, r))
            ws = WsClient(HOST, PORT, "/ws", timeout=5.0)
            for mid, extra in ((3001, {"command": ["PowerOn", "Mute"]}), (3002, {"command": "Mute", "num_repeats": 2}),
                               (3003, {"command": "Mute", "hold_secs": 0.5})):
                ws.send_json(dict({"action": "send_command", "msgId": mid, "deviceId": tv}, **extra))
                a = ws_acks(ws, {mid}, 2.0).get(mid)
                check(a and a[1].get("code") == 403 and a[1].get("error") == "Home Assistant devices need authentication",
                      "authentication off: a queued send_command (%s) is refused with 403, not queued" % sorted(extra), str(a and a[1]))
            ws.close()
            bridge.close()
    finally:
        broker.close()
        try:
            os.unlink(log_path)
        except OSError:
            pass

    print("[-] MQTT without a broker login: 403")
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port,
                "baseTopic": BASE, "clientId": "harmony-hacmd2", "haDiscovery": False}
    try:
        with HubHarness(port=PORT2, host=HOST, env={"HARMONY_MQTT_LIVE": "1"},
                        extra_config_files={"users.json": USERS, "devices.json": ha_backup},
                        extra_data_files={"mqtt.json": mqtt_cfg}):
            tv = next((d["id"] for d in ha_backup.get("devices", []) if d.get("type") == "HomeAssistant"), None)
            c = MockClient("127.0.0.1", broker.port, "hacmd-commander2")
            c.subscribe(BASE + "/cmd/response")
            for _ in range(40):
                c.publish(BASE + "/cmd", json.dumps({"id": "p0", "action": "ping"}), qos=1)
                if c.wait_for(BASE + "/cmd/response", 0.5):
                    break
            c.drain()
            c.publish(BASE + "/cmd", json.dumps({"id": "m1", "action": "send_command", "deviceId": tv, "command": "PowerOn"}), qos=1)
            resp = c.wait_for(BASE + "/cmd/response", 4.0, where=lambda p: json.loads(p).get("id") == "m1")
            r = json.loads(resp[1]) if resp else {}
            check(r.get("ok") is False and r.get("code") == 403 and "user name and password" in r.get("error", ""),
                  "MQTT send_command without a broker login: 403", str(r))
            session = login("admin", "secret123", port=PORT2)
            st, r = call("POST", "/api/ir-send", {"deviceId": tv, "command": "PowerOn"}, session, port=PORT2)
            check(st == 503 and (r or {}).get("error") == "Home Assistant not connected",
                  "REST on the same Hub, no bridge: 503 (only MQTT needs the login)", "%s %s" % (st, r))
            # a second tap within 90 ms after a 503 is not taken for a duplicate (a silent 200)
            time.sleep(0.2)
            codes = []
            for _ in range(2):
                st, r = call("POST", "/api/ir-send", {"deviceId": tv, "command": "Mute"}, session, port=PORT2)
                codes.append(st)
            check(codes == [503, 503], "two quick taps without a bridge: 503 both", str(codes))
            c.publish(BASE + "/cmd", json.dumps({"id": "m2", "action": "send_command", "deviceId": tv,
                                                 "command": ["PowerOn", "Mute"]}), qos=1)
            resp = c.wait_for(BASE + "/cmd/response", 4.0, where=lambda p: json.loads(p).get("id") == "m2")
            r = json.loads(resp[1]) if resp else {}
            check(r.get("ok") is False and r.get("code") == 403, "MQTT send_command list without a broker login: 403, not queued", str(r))
            tok = make_pat(session, "ws2", "admin", port=PORT2)
            ws = WsClient(HOST, PORT2, "/ws?token=%s" % tok, timeout=5.0)
            ws.send_json({"action": "send_command", "msgId": 4001, "deviceId": tv, "command": ["PowerOn", "Mute"]})
            a = ws_acks(ws, {4001}, 2.0).get(4001)
            check(a and a[1].get("code") == 503 and a[1].get("error") == "Home Assistant not connected",
                  "WebSocket send_command list without a bridge: 503, not queued", str(a and a[1]))
            ws.close()
            c.close()
    finally:
        broker.close()

    if failed:
        print("[-] Home Assistant commands: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] Home Assistant commands: all checks passed")


if __name__ == "__main__":
    main()
