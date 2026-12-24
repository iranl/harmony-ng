#!/usr/bin/env python3
"""
If steps in an activity's sequences (docs/API.md 4.6c, docs/ACTIVITY_FSM_DESIGN.md 4.1, roadmap 3.15) on the
running daemon. The machine's cases are in tests/test_orch_if.c; here is what goes around them:

- a save keeps an If step as sent, takes the device list from the steps of both branches (not from a
  condition), and refuses with 400 what the Hub cannot run, naming the step; an import too
- POST /api/activity-test-sequence and a device's power sequence take no If step
- a start: the frames of the If step on the WebSocket, the commands of its branch on the wire, a wait that a
  state report ends
- the dry run lists both branches; Help repeats the branch taken, its list names it and expects the input of
  that branch; after a restart the condition is decided again
- a file with a step the Hub does not know: the activity is listed as stored, its start is refused with 409
  (REST and WebSocket), the others start
- a device that only a condition names cannot be deleted, an input that one names cannot be dropped
"""

import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 9391
PRONTO = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))["devices"][0]["commands"][0]["raw"]
failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)[:900]))
    if not cond:
        failures.append(name)


def cmd(name):
    return {"name": name, "raw": PRONTO, "port": 7}


def step(device, command, delay=100):
    return {"type": "Command", "deviceId": device, "command": command, "delay": delay}


def if_step(when, then, other, unknown="else"):
    return {"type": "If", "when": when, "on_unknown": unknown, "then": then, "else": other}


TV_INPUTS = [{"name": "HDMI 1", "command": "InputHdmi1"}, {"name": "HDMI 2", "command": "InputHdmi2"}]
DEVICES = {"devices": [
    {"id": "1", "name": "TV", "type": "Television", "powerOnDelay": 0, "stateSource": "ha", "inputs": TV_INPUTS,
     "commands": [cmd("PowerOn"), cmd("PowerOff"), cmd("InputHdmi1"), cmd("InputHdmi2")]},
    {"id": "2", "name": "Amp", "type": "AudioReceiver", "isPowerAlwaysOn": True, "stateSource": "ha",
     "commands": [cmd("VolumeUp"), cmd("VolumeDown")]},
    {"id": "3", "name": "Lamp", "type": "Switch", "isPowerAlwaysOn": True, "commands": [cmd("Bright"), cmd("Dark")]},
    {"id": "4", "name": "Blind", "type": "Switch", "isPowerAlwaysOn": True, "stateSource": "ha", "commands": [cmd("Up")]},
]}
AMP_ON = {"deviceId": "2", "is": "on", "at": "start"}
# the input by the amp's state, then the lamp when the TV reports its input
WATCH = [if_step(AMP_ON, [step("1", "InputHdmi1")], [step("1", "InputHdmi2")]),
         if_step({"deviceId": "1", "is": "input", "value": "HDMI 1", "wait_ms": 20000}, [step("3", "Bright")], [step("3", "Dark")])]
ACTS = {"activities": [
    {"id": "30", "name": "Watch", "type": "Custom", "deviceIds": ["1", "3"], "startSequence": WATCH, "stopSequence": []},
    {"id": "31", "name": "Later", "type": "Custom", "deviceIds": ["3"],
     "startSequence": [step("3", "Bright"), {"type": "Loop", "count": 3, "steps": [step("3", "Dark")]}], "stopSequence": []},
    {"id": "32", "name": "Light", "type": "Custom", "deviceIds": ["3"], "startSequence": [step("3", "Bright")], "stopSequence": []},
]}


def wait_quiet(hub, activity, timeout=20.0):
    end = time.time() + timeout
    while time.time() < end:
        st, s = hub.http_get("/api/activity")
        if (st == 200 and str(s.get("activity")) == activity and not s.get("busy") and not s.get("sending")):
            return True
        time.sleep(0.05)
    return False


SEQ = [0]


def report(hub, *states):
    SEQ[0] += 1
    body = {"reporter": "ha", "session": 1, "seq": SEQ[0], "states": [dict({"available": True}, **s) for s in states]}
    end = time.time() + 5
    st, r = hub.http_post("/api/device-state", body)
    while st == 429 and time.time() < end:  # one report in a while
        time.sleep(0.05)
        st, r = hub.http_post("/api/device-state", body)
    if st != 200:
        check(False, "a state report is taken", (st, r))


def activity(hub, aid):
    _, r = hub.http_get("/api/activities")
    return next((a for a in r["activities"] if str(a["id"]) == aid), {})


def save(hub, start):
    return hub.http_post("/api/activity-save", {"id": "40", "name": "New", "startSequence": start, "stopSequence": []})


def frames(ws, want, timeout=30.0):
    """The frames about steps until want(frame) is true, with the commands sent between them"""
    out, end = [], time.time() + timeout
    while time.time() < end:
        m = ws.recv_json(timeout=max(0.1, end - time.time()))
        if not m:
            continue
        if m.get("type") == "activity_progress" and (m.get("result") or m.get("stepDesc") == "Transition completed"):
            out.append(m)
            if want(m):
                return out
    check(False, "the frame came", out)
    return out


def done(m):
    return m.get("stepDesc") == "Transition completed"


def saves(hub):
    print("[-] a save")
    both = [if_step({"any": [AMP_ON, {"not": {"deviceId": "4", "is": "available"}}]}, [step("1", "InputHdmi1")],
                    [step("3", "Dark"), {"type": "Delay", "delay": 300}])]
    st, r = save(hub, both)
    a = activity(hub, "40")
    got = (a.get("startSequence") or [{}])[0]
    check(st == 200 and got.get("when") == both[0]["when"] and got.get("on_unknown") == "else" and
          [s.get("command") for s in got.get("then", [])] == ["InputHdmi1"] and
          [s.get("type") for s in got.get("else", [])] == ["Command", "Delay"], "an If step is stored as sent", (st, r, a))
    check(a.get("deviceIds") == ["1", "3"], "the devices of both branches, not those of the condition", a.get("deviceIds"))
    deep = [dict(step("3", "Dark", 99999999), hold=99999999, plugin="../../etc", junk=1), {"nothing": 1}, 7]
    for _ in range(3):
        deep = [if_step(AMP_ON, deep, [])]
    st, r = save(hub, deep)
    got = activity(hub, "40").get("startSequence", [])
    for _ in range(3):
        got = (got or [{}])[0].get("then", [])
    check(st == 200 and len(got) == 1 and (got[0].get("delay"), got[0].get("hold")) == (120000, 10000) and
          "junk" not in got[0] and "plugin" not in got[0], "the steps of the third If step are cleaned too", (st, r, got))

    for name, seq, want in [
        ("an unknown type", [step("3", "Dark"), {"type": "Loop"}], 'startSequence[1]: unknown step type "Loop"'),
        ("a power command in a branch", [if_step(AMP_ON, [step("1", "PowerOff")], [])],
         "startSequence[0].then[0]: a power command cannot be in a branch"),
        ("an unknown condition", [if_step({"deviceId": "2", "is": "warm"}, [step("3", "Dark")], [])],
         'startSequence[0]: unknown condition "is": "warm"'),
        ("an unknown input", [if_step({"deviceId": "1", "is": "input", "value": "HDMI 9"}, [step("3", "Dark")], [])],
         "startSequence[0]: a condition names an input the device does not have"),
        ("an unknown device", [if_step({"deviceId": "99", "is": "on"}, [step("3", "Dark")], [])],
         "startSequence[0]: a condition names a device that does not exist"),
        ("a branch's step contract", [if_step(AMP_ON, [], [dict(step("3", "Dark"), complete="maybe")])], "startSequence[0].else[0]: "),
    ]:
        st, r = save(hub, seq)
        check(st == 400 and str(r.get("error", "")).startswith(want), "400 for %s names the step" % name, (st, r))

    st, r = hub.http_post("/api/activity-test-sequence", {"steps": both})
    check(st == 400 and "steps[0]: an If step is only for" in str(r), "a test sequence takes none", (st, r))
    for seq in ("powerOnSequence", "powerOffSequence"):
        st, r = hub.http_post("/api/device-save", {"id": "3", "name": "Lamp", seq: both})
        check(st == 400 and "%s[0]: an If step is only for" % seq in str(r), "nor does a device's %s" % seq, (st, r))

    st, full = hub.http_get("/export/bundle")
    check(st == 200 and "If" in json.dumps(full), "an export has the If steps", st)
    bad = json.loads(json.dumps({"version": 1, "activities": ACTS}))
    st, r = hub.http_post("/import", {"target": "bundle", "payload": bad})
    check(st == 400 and 'Later: startSequence[1]: unknown step type "Loop"' in str(r), "an import with an unknown step: 400", (st, r))
    bad["activities"]["activities"].pop(1)
    st, r = hub.http_post("/import", {"target": "bundle", "payload": bad})
    check(st == 200 and activity(hub, "30").get("startSequence", [{}])[0].get("when") == AMP_ON, "without it: imported", (st, r))


def starts(hub):
    print("[-] a start")
    ws = hub.ws()
    ws.drain()
    report(hub, {"device": "1", "power": "on", "input": "HDMI 2"}, {"device": "2", "power": "on"}, {"device": "4", "power": "on"})
    st, r = hub.http_post("/api/activity", {"activity": "30", "dry_run": True})
    plan = (r.get("steps") or []) if isinstance(r, dict) else []
    ifs = [s for s in plan if s.get("stepType") == "If"]
    check(st == 200 and len(ifs) == 2 and ifs[0].get("takes") == "then" and ifs[0].get("condition") == "true" and
          ifs[1].get("takes") == "else" and ifs[1].get("condition") == "false", "the dry run marks the branches", r)
    check([(s.get("command"), s.get("branch"), s.get("notSent")) for s in plan if s.get("parent")] ==
          [("InputHdmi1", "then", None), ("InputHdmi2", "else", "branch not taken"), ("Bright", "then", "branch not taken"),
           ("Dark", "else", None)], "and lists the steps of both", plan)

    st, r = hub.http_post("/api/activity", {"activity": "30"})
    check(st == 200, "started", (st, r))
    got = frames(ws, lambda m: m.get("result") == "waiting")
    first = next((m for m in got if m.get("result") == "decided"), {})
    left = next((m for m in got if m.get("result") == "not_taken"), {})
    check(first.get("branch") == "then" and first.get("condition") == "true" and
          first.get("read") == [{"deviceId": "2", "from": "state", "at": "start", "available": True, "power": "on", "input": None}],
          "the frame says what it decided and by what", first)
    check(left.get("branch") == "else" and left.get("currentStep") == left.get("lastStep") == first.get("currentStep", 0) + 2,
          "one frame for the branch that does not run", left)
    check(got[-1].get("stepDesc") == "Starting: If" and "read" not in got[-1], "the second one waits for the report", got[-1])
    report(hub, {"device": "1", "power": "on", "input": "HDMI 1"}, {"device": "2", "power": "on"}, {"device": "4", "power": "on"})
    got = frames(ws, done, timeout=10.0)
    check([(m.get("result"), m.get("branch")) for m in got[:3]] == [("decided", "then"), ("not_taken", "else"), ("sent", None)],
          "the report ends the wait at once", got)
    check(wait_quiet(hub, "30"), "Watch runs")

    print("[-] Help")
    report(hub, {"device": "1", "power": "on", "input": "HDMI 1"}, {"device": "2", "power": "off"}, {"device": "4", "power": "on"})
    st, r = hub.http_get("/api/activity/help")
    tv = next((d for d in r.get("devices", []) if d.get("id") == "1"), {})
    check(st == 200 and r.get("branches") == [{"step": 1, "deviceId": "2", "branch": "then", "decided": True},
                                              {"step": 4, "deviceId": "1", "branch": "then", "decided": True}],
          "its list has the branches that were taken", r)
    check((tv.get("input") or {}).get("expected") == "HDMI 1", "and expects the input of the branch taken", tv)
    ws.drain()
    st, r = hub.http_post("/api/activity/help", {"activity": "30"})
    check(st == 200, "Help", (st, r))
    got = frames(ws, done)
    check([m.get("branch") for m in got if m.get("result") == "decided"] == ["then", "then"],
          "it repeats them though the amp is off now", got)
    wait_quiet(hub, "30")
    ws.close()


def after_restart(hub):
    print("[-] after a restart")
    report(hub, {"device": "1", "power": "on", "input": "HDMI 1"}, {"device": "2", "power": "on"}, {"device": "4", "power": "on"})
    st, r = hub.http_get("/api/activity/help")
    tv = next((d for d in r.get("devices", []) if d.get("id") == "1"), {})
    check(st == 200 and [(b.get("branch"), b.get("decided")) for b in r.get("branches", [])] == [("else", False), ("then", False)] and
          (tv.get("input") or {}).get("expected") == "HDMI 2", "a state at the start is unknown: on_unknown", r)


def references(hub):
    print("[-] what a condition names")
    save(hub, [if_step({"deviceId": "4", "is": "on"}, [step("3", "Dark")], [])])
    st, r = hub.http_post("/api/device-delete", {"deviceId": "4"})
    check(st == 409 and "New" in json.dumps(r), "a device that only a condition names is not deleted", (st, r))
    tv = dict(DEVICES["devices"][0])
    st, r = hub.http_post("/api/device-save", dict(tv, inputs=[{"name": "HDMI 1 (box)", "command": "InputHdmi1"}, TV_INPUTS[1]]))
    check(st == 400 and '"HDMI 1" is used by a condition, startSequence[1] of activity "Watch"' in str(r),
          "an input that a condition names is not renamed", (st, r))
    st, r = hub.http_post("/api/device-save", dict(tv, inputs=None))
    check(st == 400, "nor dropped with the whole list", (st, r))
    st, r = hub.http_post("/api/device-save", dict(tv, inputs=[TV_INPUTS[0], {"name": "Box", "command": "InputHdmi2"}]))
    check(st == 200, "another input is", (st, r))


def unknown_step(cfg):
    print("[-] a file with a step the Hub does not know")
    with HubHarness(port=PORT, config_dir=cfg) as hub:
        a = activity(hub, "31")
        check([s.get("type") for s in a.get("startSequence", [])] == ["Command", "Loop"] and a["startSequence"][1].get("count") == 3,
              "the activity is listed as stored", a)
        want = 'startSequence[1]: unknown step type "Loop"'
        for body in ({"activity": "31"}, {"activity": "31", "dry_run": True}):
            st, r = hub.http_post("/api/activity", body)
            check(st == 409 and r.get("error") == want, "its start is refused: %s" % body, (st, r))
        ws = hub.ws()
        ws.send_json({"action": "start_activity", "activity": "31", "msgId": 71})
        r, _ = ws.wait_for("ack", where=lambda m: m.get("msgId") == 71)
        check(r and r.get("code") == 409 and r.get("error") == want, "on the WebSocket too", r)
        ws.close()
        st, r = hub.http_post("/api/activity", {"activity": "32"})
        check(st == 200 and wait_quiet(hub, "32"), "another activity starts", (st, r))


def main():
    cfg = tempfile.mkdtemp(prefix="if_steps_")
    try:
        for name, tree in (("devices", DEVICES), ("activities", ACTS)):
            json.dump(tree, open(os.path.join(cfg, name + ".json"), "w"))
        shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(cfg, "settings.json"))
        unknown_step(cfg)
        with HubHarness(port=PORT, config_dir=cfg) as hub:
            check("step_conditions" in hub.http_get("/api/status")[1].get("capabilities", []), "capability step_conditions")
            saves(hub)
            starts(hub)
            hub.restart()
            after_restart(hub)
            references(hub)
    finally:
        shutil.rmtree(cfg, ignore_errors=True)
    print("[%s] If steps: %d failed" % ("-" if failures else "+", len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
