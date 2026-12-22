#!/usr/bin/env python3
"""
How a sequence step completes and what its failure does (docs/API.md 4.2, docs/ACTIVITY_FSM_DESIGN.md
4 and 6) in hub_daemon_test, with real transports (a web server, a plugin's socket, a fake hub_btstack):

  - saves: "complete" and "on_fail" of activity and power steps are stored and answered back; an
    unknown value, "verified", "acked" on a transport that confirms nothing, and a field on a step
    that sends nothing are refused with 400 and change nothing; "class" of a command: stored,
    removed, refused
  - a config file with "verified" (a later version's) runs it as sent with its delay, and keeps it
  - acked: the next step waits for the web server's, the plugin's or the Bluetooth host's answer
  - retry: a refused command goes out once more, only when its class allows it; no answer is not a
    refusal
"""

import json
import os
import shutil
import socket
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, PLUGIN_RUN_DIR, SAMPLE_CONFIG  # noqa: E402
from test_bt_ack import FakeBtstack  # noqa: E402

PORT = 9750
HTTP_PORT = 9751
PLUGIN = "contract-plug"
BOX = "00:11:22:33:44:01"  # test address, not a real device
IR = "0000 006D 0000 0002 0010 0010 0010 0010"
failed = 0


def check(cond, name, detail=""):
    global failed
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond else ": %s" % (detail,)))
    if not cond:
        failed += 1


def cmd(device, command, **extra):
    return dict({"type": "Command", "deviceId": device, "command": command, "delay": 100}, **extra)


class Web(BaseHTTPRequestHandler):
    """/slow answers after 0.6 s, /bad refuses, /bad1 refuses the first time"""
    seen = []

    def do_GET(self):
        Web.seen.append((self.path, time.monotonic()))
        n = sum(1 for p, _ in Web.seen if p == self.path)
        if self.path == "/slow":
            time.sleep(0.6)
        self.send_response(500 if self.path == "/bad" or (self.path == "/bad1" and n == 1) else 200)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *a):
        pass


class Plugin:
    """The plugin's side of its socket: Good and Bad are answered after 0.4 s, Mute is not"""

    def __init__(self):
        os.makedirs(PLUGIN_RUN_DIR, exist_ok=True)
        self.path = os.path.join(PLUGIN_RUN_DIR, PLUGIN + ".sock")
        self.seen = []
        self.stop = False
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        s = None
        while not self.stop:
            if s is None or not os.path.exists(self.path):
                if s:
                    s.close()
                s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
                s.bind(self.path)
                s.settimeout(0.05)
            try:
                m = json.loads(s.recv(8192).decode())
            except (socket.timeout, ValueError):
                continue
            self.seen.append((m.get("command"), time.monotonic()))
            if m.get("command") in ("Good", "Bad") and m.get("id"):
                time.sleep(0.4)
                r = {"id": m["id"], "ok": m["command"] == "Good"}
                if not r["ok"]:
                    r["reason"] = "tv unreachable"
                s.sendto(json.dumps(r).encode(), os.path.join(PLUGIN_RUN_DIR, "hub.sock"))
        if s:
            s.close()
            os.unlink(self.path)


def config_dir():
    d = tempfile.mkdtemp(prefix="step_contract_")
    devices = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))
    web = {"type": "HTTP", "netHost": "127.0.0.1", "netPort": HTTP_PORT, "netTimeoutMs": 3000}
    devices["devices"] += [
        dict(web, id="61", name="Web", isPowerAlwaysOn=True, commands=[
            {"id": "w1", "name": "Slow", "keyCode": "HTTP:", "httpPath": "/slow"},
            {"id": "w2", "name": "Bad", "keyCode": "HTTP:", "httpPath": "/bad"},
            {"id": "w3", "name": "InputHdmi1", "keyCode": "HTTP:", "httpPath": "/bad1"},
            {"id": "w4", "name": "Ok", "keyCode": "HTTP:", "httpPath": "/ok"},
            {"id": "w5", "name": "Scene", "keyCode": "HTTP:", "httpPath": "/bad", "class": "input"}]),
        {"id": "62", "name": "Plug", "type": "plugin:" + PLUGIN, "plugin": PLUGIN, "isPowerAlwaysOn": True,
         "commands": [{"name": n, "keyCode": "PLUGIN:%s:%s" % (PLUGIN, n)} for n in ("Good", "Bad", "Mute")]},
        {"id": "63", "name": "Box", "type": "BT", "bdaddr": BOX, "isPowerAlwaysOn": True,
         "commands": [{"name": "Home", "raw": "HID:0C:0223", "class": "wake"}, {"name": "Select", "raw": "HID:0C:0041"}]},
        {"id": "64", "name": "TV", "type": "Television", "commands": [
            {"id": "t1", "name": "PowerOn", "raw": IR}, {"id": "t2", "name": "PowerOff", "raw": IR},
            {"id": "t3", "name": "Ok", "raw": IR}]},
    ]
    for dev in devices["devices"][-4:]:
        dev["interDeviceDelay"] = 0  # the send's own gap (500 ms) would hide the waits
    acts = json.load(open(os.path.join(SAMPLE_CONFIG, "activities.json")))

    def act(i, start, stop=()):
        acts["activities"].append({"id": i, "name": "A" + i, "type": "Custom", "order": 9,
                                   "deviceIds": sorted({s["deviceId"] for s in start if s.get("deviceId")}),
                                   "startSequence": list(start), "stopSequence": list(stop)})

    act("20", [cmd("61", "Slow", complete="acked"), cmd("61", "Ok")])
    act("21", [cmd("61", "Slow"), cmd("61", "Ok")])
    act("22", [cmd("61", "Bad", complete="acked", on_fail="retry"), cmd("61", "Ok")])
    act("23", [cmd("61", "InputHdmi1", complete="acked", on_fail="retry"), cmd("61", "Ok")])
    act("24", [cmd("61", "Scene", complete="acked", on_fail="retry"), cmd("61", "Ok")])
    act("25", [cmd("62", "Good", complete="acked"), cmd("61", "Ok")])
    act("26", [cmd("62", "Bad", complete="acked"), cmd("61", "Ok")])
    act("27", [cmd("62", "Bad"), cmd("61", "Ok")])
    act("28", [cmd("63", "Home", complete="acked", on_fail="retry"), cmd("61", "Ok")])
    act("30", [cmd("61", "Ok", complete="verified", delay=700, on_fail="ask",
                   verify={"condition": "device.61.power == 'on'", "source": "http", "timeout_ms": 5000}),
               cmd("61", "Slow")])
    json.dump(devices, open(os.path.join(d, "devices.json"), "w"))
    json.dump(acts, open(os.path.join(d, "activities.json"), "w"))
    for name in ("settings.json", "remote_slot1_map.json"):
        if os.path.exists(os.path.join(SAMPLE_CONFIG, name)):
            shutil.copy(os.path.join(SAMPLE_CONFIG, name), d)
    return d


def stored(cfg, kind, i):
    items = json.load(open(os.path.join(cfg, kind + ".json")))[kind]
    return next(x for x in items if str(x.get("id")) == i)


def saves(hub, cfg):
    print("[-] saves")

    def save(start, stop=()):
        return hub.http_post("/api/activity-save", {"id": "20", "name": "A20", "deviceIds": ["61", "62", "64"],
                                                    "startSequence": start, "stopSequence": list(stop)})

    good = [cmd("61", "Slow", complete="acked", on_fail="retry"), cmd("64", "Ok", complete="sent", on_fail="ask"),
            cmd("62", "Good", complete="acked", on_fail="abort"), {"type": "Delay", "delay": 300, "complete": "timed"},
            {"type": "Switched"}, cmd("64", "Ok", complete="timed")]
    st, r = save(good, [cmd("64", "Ok", on_fail="abort")])
    check(st == 200, "an activity with contract fields is saved", (st, r))
    a = stored(cfg, "activities", "20")
    want = [("acked", "retry"), ("sent", "ask"), ("acked", "abort"), ("timed", None), (None, None), ("timed", None)]
    check([(s.get("complete"), s.get("on_fail")) for s in a["startSequence"]] == want, "each step keeps its fields", a)
    check(a["stopSequence"][0].get("on_fail") == "abort" and "complete" not in a["stopSequence"][0],
          "and gets none it did not have", a["stopSequence"])
    st, plan = hub.http_post("/api/activity", {"activity": "20", "dry_run": True})
    first = next((s for s in plan.get("steps", []) if s.get("command") == "Slow"), {})
    check(first.get("complete") == "acked" and first.get("on_fail") == "retry", "a dry run shows them", first)

    for step, text in (
            (cmd("61", "Ok", complete="verified"), "not supported by this firmware yet"),
            (cmd("61", "Ok", verify={"condition": "x"}), "not supported by this firmware yet"),
            (cmd("61", "Ok", complete="done"), "complete must be"),
            (cmd("61", "Ok", complete=1), "complete must be"),
            (cmd("61", "Ok", on_fail="again"), "on_fail must be"),
            (cmd("61", "Ok", on_fail="a" * 5000), "on_fail must be"),
            (cmd("64", "Ok", complete="acked"), "confirms nothing"),
            ({"type": "Switched", "complete": "sent"}, "Switched"),
            ({"type": "Delay", "delay": 10, "on_fail": "ask"}, "Delay"),
            ({"type": "BTCommand", "command": "HID:0C:0223", "complete": "acked"}, "BTCommand")):
        st, r = save([cmd("61", "Ok"), step])
        check(st == 400 and text in str(r) and "startSequence[1]" in str(r),
              "refused: %s" % json.dumps(step)[:70], (st, r))
    check(stored(cfg, "activities", "20") == a, "a refused save changes nothing")

    tv = {"id": "64", "name": "TV", "type": "Television",
          "powerOnSequence": [cmd("64", "PowerOn", on_fail="retry")],
          "powerOffSequence": [cmd("64", "PowerOff", complete="timed")]}
    st, r = hub.http_post("/api/device-save", tv)
    d = stored(cfg, "devices", "64")
    check(st == 200 and d["powerOnSequence"][0].get("on_fail") == "retry" and
          d["powerOffSequence"][0].get("complete") == "timed", "a device's power steps keep theirs", (st, r, d))
    st, r = hub.http_post("/api/device-save", dict(tv, powerOffSequence=[cmd("64", "PowerOff", complete="acked")]))
    check(st == 400 and "powerOffSequence[0]" in str(r) and stored(cfg, "devices", "64") == d,
          "and are refused in the same way", (st, r))

    def cls(value):
        st, r = hub.http_post("/api/command-save", {"deviceId": "64", "commandId": "t3", "name": "Ok", "class": value})
        return st, next(c for c in stored(cfg, "devices", "64")["commands"] if c["id"] == "t3").get("class"), r

    check(cls("wake")[:2] == (200, "wake"), "a command's class is stored")
    st, now, r = cls("loud")
    check(st == 400 and now == "wake" and "class must be" in str(r), "an unknown one is refused", (st, now, r))
    st, r = hub.http_post("/api/command-save", {"deviceId": "64", "commandId": "t3", "name": "Ok"})
    c = next(c for c in stored(cfg, "devices", "64")["commands"] if c["id"] == "t3")
    check(st == 200 and c.get("class") == "wake", "a save without it keeps it", (st, r, c))
    check(cls(None)[:2] == (200, None), "null removes it")


def runs(hub, cfg, plugin, fake):
    print("[-] runs")

    def run(act, timeout=12.0):
        """Starts the activity from off; when its Ok reached the web server after the start"""
        del Web.seen[:]
        del plugin.seen[:]
        t0 = time.monotonic()
        st, r = hub.http_post("/api/activity", {"activity": act})
        if st != 200:
            return None
        while time.monotonic() - t0 < timeout:
            st, s = hub.http_get("/api/activity")
            if str(s.get("activity")) == act and s.get("state") == 2 and not s.get("busy") and not s.get("sending"):
                break
            time.sleep(0.03)
        ok = [t - t0 for p, t in Web.seen if p == "/ok"]
        hub.http_post("/api/poweroff", {})
        end = time.monotonic() + 5
        while time.monotonic() < end:
            st, s = hub.http_get("/api/activity")
            if str(s.get("activity")) == "-1" and s.get("state") == 0 and not s.get("busy"):
                break
            time.sleep(0.03)
        return ok[0] if len(ok) == 1 else None

    def paths():
        return [p for p, _ in Web.seen]

    # HTTP: the send itself takes as long as the answer
    check((run("20") or 0) >= 0.6, "HTTP acked: the next step waits for the answer")
    t = run("22")
    check(t is not None and paths() == ["/bad", "/ok"], "HTTP 500 for a command of class action: sent once", paths())
    t = run("23")
    check(t is not None and paths() == ["/bad1", "/bad1", "/ok"], "for an input: once more after a pause", paths())
    check((t or 0) >= 1.0, "the pause", t)
    t = run("24")
    check(t is not None and paths() == ["/bad", "/bad", "/ok"], "a class set by hand decides, twice at most", paths())

    # plugin
    t = run("25")
    check(t is not None and t >= 0.4, "plugin acked: the next step waits for its reply", t)
    t = run("26")
    check(t is not None and 0.4 <= t < 3, "a refusal ends the wait too", t)
    t = run("27")
    check(t is not None and t < 0.4, "without acked nothing waits", t)

    # Bluetooth
    fake.hello(os.getpid(), [(BOX, True, "-", int(time.monotonic() * 1000))])
    time.sleep(0.3)
    answers = []

    def late(req, target, line):
        answers.append(req)
        if len(answers) == 1:
            return "NACK %s link_closed" % req
        threading.Timer(0.5, fake.send, ["ACK %s %s" % (req, BOX)]).start()
        return None

    fake.answer = late
    t = run("28")
    check(t is not None and len(answers) == 2 and t >= 1.5, "Bluetooth: refused, sent again, acknowledged, then the next step",
          (t, answers))

    # a file of a later version
    before = stored(cfg, "activities", "30")
    st, plan = hub.http_post("/api/activity", {"activity": "30", "dry_run": True})
    s = next((x for x in plan.get("steps", []) if x.get("command") == "Ok"), {})
    check(s.get("complete") == "sent" and s.get("delayMs") == 700, "verified runs as sent with its delay", s)
    run("30")
    slow = [t for p, t in Web.seen if p == "/slow"]
    ok = [t for p, t in Web.seen if p == "/ok"]
    check(len(ok) == 1 and len(slow) == 1 and slow[0] - ok[0] >= 0.69, "its delay", (ok, slow))
    st, r = hub.http_post("/api/activity-save", {"id": "20", "name": "A20 again", "deviceIds": ["61"],
                                                 "startSequence": [cmd("61", "Ok")], "stopSequence": []})
    now = stored(cfg, "activities", "30")
    check(st == 200 and now["startSequence"][0].get("complete") == "verified" and
          now["startSequence"][0].get("verify") == before["startSequence"][0]["verify"],
          "the save of another activity keeps its fields", now["startSequence"][0])


def main():
    web = ThreadingHTTPServer(("127.0.0.1", HTTP_PORT), Web)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    cfg = config_dir()
    tmp = tempfile.mkdtemp(prefix="step_contract_s_")
    reply_sock, cmd_sock = os.path.join(tmp, "reply.sock"), os.path.join(tmp, "btstack.sock")
    fake = FakeBtstack(cmd_sock, reply_sock)
    plugin = None
    try:
        env = {"HARMONY_TEST_NET_LOOPBACK_PORTS": str(HTTP_PORT), "HARMONY_TEST_BTSTACK_SOCK": cmd_sock}
        with HubHarness(port=PORT, config_dir=cfg, dry_run=False, env=env, log_path=os.path.join(cfg, "hub.log"),
                        args=["--bt-reply-socket", reply_sock]) as hub:
            fake.attach_pipe(os.path.join(hub.mock_dir, "bthid_input"))
            plugin = Plugin()
            hub.http_post("/api/settings", {"dry_run": False})
            stored_in = os.path.join(hub.data_dir, "config")
            runs(hub, stored_in, plugin, fake)
            saves(hub, stored_in)
    finally:
        fake.close()
        web.shutdown()
        if plugin:
            plugin.stop = True
            time.sleep(0.15)
        shutil.rmtree(tmp, ignore_errors=True)
        shutil.rmtree(cfg, ignore_errors=True)
    print("PASS" if not failed else "FAILED: %d" % failed)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
