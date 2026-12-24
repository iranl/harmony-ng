#!/usr/bin/env python3
"""
How a sequence step completes and what its failure does (docs/API.md 4.2, docs/ACTIVITY_FSM_DESIGN.md
4, 5.3 and 6) in hub_daemon_test, with real transports (a web server, a plugin's socket, a fake hub_btstack):

  - saves: "complete", "verify" and "on_fail" of activity and power steps are stored and answered back;
    an unknown value, "acked" on a transport that confirms nothing, "verified" for something the device's
    state source cannot show, and a field on a step that sends nothing are refused with 400 and change
    nothing; "class" of a command: stored, removed, refused
  - a config file with a "verify" this firmware does not know (a later version's) runs it as sent with
    its delay, and keeps it
  - verified: the next step waits for the device state (13.4); a device that is on already, and on its
    input, gets its discrete commands all the same, and nothing waits
  - acked: the next step waits for the web server's, the plugin's or the Bluetooth host's answer; without
    it a plugin's refusal is counted when it comes, and a plugin that never answers changes nothing
  - retry: a refused command goes out once more, only when its class allows it; no answer is not a
    refusal
  - events (10.8, 10.9, 14.2): each step's frame with its result, the steps after Switched too, with
    the number their device_command event has; the question of "ask" and its answer over REST and
    WebSocket; a failed transition in activity_state, GET /api/activity and get_state, and its step in
    the file hub_rf reads for the remotes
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
STEP_FILE = "/tmp/activity_step"
BOX = "00:11:22:33:44:01"  # test address, not a real device
IR = "0000 006D 0000 0002 0010 0010 0010 0010"
ON = {"condition": "on"}
failed = 0


def check(cond, name, detail=""):
    global failed
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond else ": %s" % (detail,)))
    if not cond:
        failed += 1


def cmd(device, command, **extra):
    return dict({"type": "Command", "deviceId": device, "command": command, "delay": 100}, **extra)


class Web(BaseHTTPRequestHandler):
    """/slow answers after 0.6 s, /bad refuses, /bad1 refuses the first time; then runs after a request"""
    seen = []
    then = {}

    def do_GET(self):
        Web.seen.append((self.path, time.monotonic()))
        n = sum(1 for p, _ in Web.seen if p == self.path)
        if self.path == "/slow":
            time.sleep(0.6)
        self.send_response(500 if self.path == "/bad" or (self.path == "/bad1" and n == 1) else 200)
        self.send_header("Content-Length", "0")
        self.end_headers()
        if self.path in Web.then:
            wait, fn = Web.then[self.path]
            threading.Timer(wait, fn).start()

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
        dict(web, id="65", name="Set", isPowerAlwaysOn=True, stateSource="ha",
             inputs=[{"name": "HDMI 1", "command": "Aux"}, {"name": "Tuner", "command": "Fm"}], commands=[
                 {"id": "s1", "name": "PowerOn", "keyCode": "HTTP:", "httpPath": "/on"},
                 {"id": "s2", "name": "PowerOff", "keyCode": "HTTP:", "httpPath": "/off"},
                 {"id": "s3", "name": "Aux", "keyCode": "HTTP:", "httpPath": "/aux"},
                 {"id": "s4", "name": "Fm", "keyCode": "HTTP:", "httpPath": "/fm"}]),
        {"id": "66", "name": "Link", "type": "BT", "bdaddr": BOX, "isPowerAlwaysOn": True, "stateSource": "bt_link",
         "commands": [{"name": "Home", "raw": "HID:0C:0223", "class": "wake"}]},
    ]
    for dev in devices["devices"][-6:]:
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
    act("35", [cmd("62", "Bad"), cmd("61", "Ok", delay=700)])
    act("36", [cmd("62", "Mute"), cmd("61", "Ok", delay=700)])
    act("28", [cmd("63", "Home", complete="acked", on_fail="retry"), cmd("61", "Ok")])
    act("34", [cmd("61", "Slow", complete="acked"), cmd("61", "Ok")])
    act("31", [cmd("61", "Bad", complete="acked", on_fail="ask"), cmd("61", "Ok")])
    act("32", [cmd("61", "Ok"), cmd("61", "Bad", complete="acked", on_fail="abort"), {"type": "Switched"},
               cmd("61", "Slow")])
    act("33", [cmd("61", "Ok"), {"type": "Switched"}, cmd("61", "Slow", complete="acked"), cmd("61", "Bad")])
    act("40", [cmd("65", "PowerOn", complete="verified", verify=dict(ON, timeout_ms=4000)),
               cmd("65", "Aux", complete="verified", verify={"condition": "input=HDMI 1", "timeout_ms": 4000}),
               cmd("61", "Ok")])
    act("41", [cmd("65", "PowerOn", complete="verified", verify=dict(ON, timeout_ms=2000)), cmd("61", "Ok")])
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
            (cmd("61", "Ok", complete="verified"), "verify must be an object with a condition"),
            (cmd("61", "Ok", verify=ON), 'verify needs "complete": "verified"'),
            (cmd("65", "Ok", complete="acked", verify=ON), 'verify needs "complete": "verified"'),
            (cmd("65", "PowerOn", complete="verified", verify="on"), "verify must be an object"),
            (cmd("65", "PowerOn", complete="verified", verify={"condition": "x"}), "verify.condition must be"),
            (cmd("65", "PowerOn", complete="verified", verify={"condition": "input="}), "verify.condition must be"),
            (cmd("65", "PowerOn", complete="verified", verify=dict(ON, timeout_ms=999)), "1000 to 120000"),
            (cmd("65", "PowerOn", complete="verified", verify=dict(ON, timeout_ms=120001)), "1000 to 120000"),
            (cmd("65", "PowerOn", complete="verified", verify=dict(ON, timeout_ms="5000")), "1000 to 120000"),
            (cmd("61", "Ok", complete="verified", verify=ON), "has no state source"),
            (cmd("65", "PowerOn", complete="verified", verify={"condition": "link_up"}), "bt_link"),
            (cmd("66", "Home", complete="verified", verify={"condition": "input=HDMI 1"}), "reports the input"),
            (cmd("65", "Aux", complete="verified", verify={"condition": "input=hdmi 1"}), "does not have"),
            (cmd("65", "Aux", complete="verified", verify={"condition": "input=Tuner"}), "another input"),
            ({"type": "BTCommand", "command": "HID:0C:0223", "complete": "verified", "verify": ON}, "BTCommand"),
            ({"type": "Delay", "delay": 10, "complete": "verified", "verify": ON}, "Delay"),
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

    good = [cmd("65", "PowerOn", complete="verified", on_fail="retry", verify=dict(ON, timeout_ms=120000)),
            cmd("65", "Aux", complete="verified", verify={"condition": "input=HDMI 1"}),
            cmd("66", "Home", complete="verified", verify={"condition": "link_up", "timeout_ms": 1000}),
            cmd("99", "PowerOn", complete="verified", verify=ON)]
    st, r = save(good, [cmd("65", "PowerOff", complete="verified", verify={"condition": "off"})])
    a = stored(cfg, "activities", "20")
    check(st == 200 and [s.get("verify") for s in a["startSequence"]] == [s["verify"] for s in good] and
          a["stopSequence"][0].get("verify") == {"condition": "off"},
          "verified steps are saved as they are, one of a device that is not there too", (st, r, a))
    st, plan = hub.http_post("/api/activity", {"activity": "20", "dry_run": True})
    first = next((s for s in plan.get("steps", []) if s.get("deviceId") == "65"), {})
    check(first.get("complete") == "verified", "a dry run shows it", first)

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
    seen_off = [cmd("64", "PowerOff", complete="verified", verify={"condition": "off", "timeout_ms": 20000})]
    st, r = hub.http_post("/api/device-save", dict(tv, powerOffSequence=seen_off))
    check(st == 400 and "powerOffSequence[0]" in str(r) and "no state source" in str(r),
          "a verified power step of a device without a state source", (st, r))
    st, r = hub.http_post("/api/device-save", dict(tv, stateSource="ha", powerOffSequence=seen_off))
    d = stored(cfg, "devices", "64")
    check(st == 200 and d["powerOffSequence"] == seen_off, "with one, given in the same save: stored", (st, r, d))
    st, r = hub.http_post("/api/device-save", dict(tv, stateSource="", powerOffSequence=seen_off))
    check(st == 400 and "no state source" in str(r) and stored(cfg, "devices", "64") == d,
          "nor can the source be taken away under it", (st, r))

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
    # its host not connected: left out, which is a failure for a step that must be acknowledged
    fake.answer = lambda req, target, line: "NACK %s no_link" % req
    hub.http_post("/api/activity", {"activity": "28"})
    lines, end = [], time.monotonic() + 5
    while len(lines) < 2 and time.monotonic() < end:
        time.sleep(0.02)
        lines = [line.split("\t")[1:] for line in open(STEP_FILE).read().splitlines()]
    check(lines[1:] == [["28", "1", "3", "failed", "0", "63", "Home", "host not connected"]],
          "no link: the remotes are told that the step failed", lines)
    run("28")  # already runs: waits for its end, and off
    fake.answer = late

    # verified: the device state says what came of the step
    seq = [0]

    def says(power, name):
        """At least 1.1 s apart: the Hub takes one report a second"""
        seq[0] += 1
        return hub.http_post("/api/device-state", {
            "reporter": "ha", "session": 5, "seq": seq[0],
            "states": [{"device": "65", "available": True, "power": power, "input": name}]})

    check(says("off", None)[0] == 200, "a report")
    time.sleep(1.1)
    Web.then = {"/on": (0.3, lambda: says("on", "Tuner")), "/aux": (1.2, lambda: says("on", "HDMI 1"))}
    ws = hub.ws()
    ws.recv_json(5)  # snapshot
    t = run("40")
    check(t is not None and 1.5 <= t < 4 and paths()[:2] == ["/on", "/aux"],
          "verified: each next step waits for the state of the one before", (t, paths()))
    _, frames = ws.wait_for("activity_progress", 5, lambda m: m.get("desc") == "Transition completed")

    def event(frames, name):
        return [(f.get("result"), f.get("reason")) for f in frames
                if f.get("type") == "device_command" and f.get("command") == name]

    got = [(f.get("step"), f.get("result"), f.get("complete")) for f in frames
           if f.get("type") == "activity_progress" and f.get("result")]
    check(got[:5] == [(1, "waiting", "verified"), (1, "verified", "verified"), (2, "waiting", "verified"),
                      (2, "verified", "verified"), (3, "sent", None)] or
          got[:4] == [(1, "waiting", "verified"), (1, "verified", "verified"), (2, "waiting", "verified"),
                      (2, "verified", "verified")], "their frames", got)
    check(event(frames, "PowerOn") == [("verified", None)] and event(frames, "Aux") == [("verified", None)],
          "one event for each command, given when the state is known", frames)
    # Power Off switched nothing: the device is always on, and has not been told anything since
    ws.drain()
    t = run("40")
    check(t is not None and t < 0.6 and paths()[:3] == ["/on", "/aux", "/ok"],
          "on, and on that input: both are sent, without a wait for the state", (t, paths()))
    _, frames = ws.wait_for("activity_progress", 5, lambda m: m.get("desc") == "Transition completed")
    check(event(frames, "PowerOn") == [("verified", None)] and event(frames, "Aux") == [("verified", None)],
          "their events say that the state shows it", frames)
    # a key of a remote switched it off, and the source still shows the old value: it goes out, and fails
    hub.http_post("/api/ir-send", {"deviceId": "65", "command": "PowerOff"})
    time.sleep(1.1)
    says("on", "HDMI 1")
    Web.then = {"/on": (1.2, lambda: says("off", None))}
    ws.drain()
    t = run("41")
    check(t is not None and 2.0 <= t < 4 and paths()[:1] == ["/on"], "after a key switched it off: sent, up to its timeout", (t, paths()))
    m, frames = ws.wait_for("activity_progress", 5, lambda m: m.get("desc") == "Transition completed")
    check(m and m.get("failedSteps") == 1 and event(frames, "PowerOn") == [("failed", "the device state says off")],
          "the state shows another value: failed", (m, frames))
    Web.then = {}
    ws.close()

    # a file of a later version
    before = stored(cfg, "activities", "30")
    st, plan = hub.http_post("/api/activity", {"activity": "30", "dry_run": True})
    s = next((x for x in plan.get("steps", []) if x.get("command") == "Ok"), {})
    check(s.get("complete") == "sent" and s.get("delayMs") == 700, "a condition it does not know: it runs as sent with its delay", s)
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


def events(hub):
    print("[-] events")
    st, s = hub.http_get("/api/status")
    check("fsm" in s.get("capabilities", []), "capability fsm")
    ws = hub.ws()
    ws.recv_json(5)  # snapshot

    def state():
        return hub.http_get("/api/activity")[1]

    def off():
        hub.http_post("/api/poweroff", {})
        ws.wait_for("activity_progress", 5, lambda m: m.get("desc") == "Transition completed")
        end = time.monotonic() + 5
        while time.monotonic() < end and (state().get("sending") or state().get("busy")):
            time.sleep(0.03)
        ws.drain()

    def start(act, last, timeout=8):
        ws.drain()
        hub.http_post("/api/activity", {"activity": act})
        m, frames = ws.wait_for("activity_progress", timeout, last)
        return m, frames

    def steps(frames):
        return [(f.get("step"), f.get("result"), f.get("reason")) for f in frames
                if f.get("type") == "activity_progress" and f.get("elapsedMs") is not None]

    def done(m):
        return m.get("desc") == "Transition completed"

    # a plugin's refusal of a step that does not wait for it
    for act, fails in (("35", 1), ("36", 0)):
        m, frames = start(act, done)
        ev = [f for f in frames if f.get("type") == "device_command" and f.get("device") == "62"]
        first = next((i for i, f in enumerate(frames) if f.get("type") == "device_command" and f.get("device") == "61"), -1)
        check(m and m.get("failedSteps", 0) == fails and [(e.get("result"), e.get("reason")) for e in ev] == [("sent", None)] and
              first > frames.index(ev[0]),
              "a plugin that refuses: counted, and nothing waits" if fails else "a plugin that never answers: sent, nothing counted",
              (m, ev))
        off()

    # acknowledged, then only sent
    m, frames = start("34", done)
    first = [f for f in frames if f.get("type") == "activity_progress" and f.get("step") == 1]
    check(steps(frames)[-2:] == [(1, "acked", None), (2, "sent", None)], "a frame says what came of each step", steps(frames))
    check(first and first[-1].get("complete") == "acked" and first[-1].get("elapsedMs", 0) >= 600 and
          "error" not in first[-1] and "tail" not in first[-1], "its criterion and the time it took", first)
    off()

    # the steps after Switched
    m, frames = start("33", lambda m: m.get("tail") is True and m.get("step") == 4 and m.get("result") != "waiting")
    tail = [f for f in frames if f.get("tail")]
    check(m and m.get("total") == 4 and tail[-2].get("step") == 3 and tail[-2].get("result") == "acked" and
          all(f.get("total") == 2 for f in frames if f.get("type") == "activity_progress" and f.get("step") and not f.get("tail")),
          "the steps after Switched have frames, numbered after the others", frames)
    ev, more = ws.wait_for("device_command", 5, lambda m: m.get("command") == "Bad")
    got = {f.get("command"): (f.get("step"), f.get("result"))
           for f in frames + more + [ev or {}] if f.get("type") == "device_command"}
    check(got == {"Ok": (1, "acked"), "Slow": (3, "acked"), "Bad": (4, "failed")},
          "and their device_command events have the same number", got)
    off()

    # the question
    def asked(m):
        return m.get("askMs")

    m, frames = start("31", asked)
    check(m and m.get("result") == "waiting" and m.get("reason") == "HTTP 500" and m.get("askMs") == 60000,
          "a step that asks: a waiting frame with the reason and the time left", m)
    want = {"activity": "31", "step": 1, "device": "61", "command": "Bad", "reason": "HTTP 500"}
    s = state()
    check(s.get("ask") == want and s.get("state") == 1, "GET /api/activity shows the question", s)
    ws.send_json({"action": "get_state", "msgId": 7})
    r, more = ws.wait_for("activity_state", 3, lambda m: m.get("msgId") == 7)
    check(r and r.get("ask") == want, "so does get_state", r)
    check(any(f.get("type") == "activity_state" and f.get("ask") == want for f in frames + more), "and the event", frames)
    for body, code in (({}, 400), ({"answer": "maybe"}, 400), ({"answer": "skip", "step": "1"}, 400),
                       ({"answer": "skip"}, 400), ({"answer": "skip", "activity": "31"}, 400), ({"answer": "skip", "step": None}, 400),
                       ({"answer": "skip", "step": 2}, 409), ({"answer": "skip", "activity": ["31"]}, 400),
                       ({"answer": "skip", "activity": "32", "step": 1}, 409)):
        st, r = hub.http_post("/api/activity/step-answer", body)
        check(st == code and r.get("ok") is False and r.get("error"), "refused with %d: %s" % (code, body), (st, r))
    st, r = hub.http_post("/api/activity/step-answer", {"answer": "retry", "activity": "31", "step": 1})
    check(st == 200 and r == {"ok": True}, "the answer is taken", (st, r))
    m, frames = ws.wait_for("activity_progress", 5, asked)
    check(m is not None, "sent again, refused again: asked again", frames)
    ws.send_json({"action": "activity_step_answer", "answer": "skip", "activity": 31, "step": 1, "msgId": 8})
    r, frames = ws.wait_for("ack", 3, lambda m: m.get("msgId") == 8)
    check(r and r.get("ok") is True, "answered over the WebSocket", r)
    m = next((f for f in frames if done(f)), None) or ws.wait_for("activity_progress", 5, done)[0]
    check(m and m.get("failedSteps") == 1 and "ask" not in state() and state().get("activity") == "31",
          "the start goes on and reports the step", (m, state()))
    st, r = hub.http_post("/api/activity/step-answer", {"answer": "skip", "step": 1})
    check(st == 409, "nothing waits any more", (st, r))
    off()

    # a failed transition
    m, frames = start("32", lambda m: m.get("desc") == "Transition failed")
    s = state()
    check(m and m.get("failedSteps") == 1 and m.get("activity") == "-1" and m.get("state") == "idle",
          "a step that ends the start: Transition failed", (m, frames))
    check(s.get("failed") == dict(want, activity="32", step=2) and s.get("activity") == "-1" and s.get("state") == 0 and
          s.get("busy") is False, "GET /api/activity says which step", s)
    check(not any(f.get("tail") for f in frames), "the steps after Switched are dropped", frames)
    # what hub_rf reads for the remotes' switch screen (activity_step_file.h)
    lines = [line.split("\t") for line in open(STEP_FILE).read().splitlines()]
    check([x[1:] for x in lines] == [["32", "2", "3", "failed", "0", "61", "Bad", "HTTP 500"]] * 2 and lines[0][0] == lines[1][0],
          STEP_FILE + " has the last step, and the one that failed", lines)
    hub.http_post("/api/activity-cancel", {})
    check("failed" not in state(), "a cancel clears it", state())
    ws.close()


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
            events(hub)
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
