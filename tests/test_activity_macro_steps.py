#!/usr/bin/env python3
"""
A device macro in an activity's sequence (docs/API.md 3.2, 4.3; hub_daemon in --dry-run on its
own mock root, sends read from its log):

- the macro's steps go out in its place, in order: the next step (another device's input) waits
  for the macro's last command, so with one infrared transmitter the two never mix (an Onkyo's
  "FM" is InputTuner, a wait, InputFM; the TV's input comes after it)
- the dry run lists the macro's commands and waits, and counts them in switchedDurationMs
- a macro after the Switched marker becomes background steps, each with its own offset, and the
  steps after it move by what it adds
- Help (4.11) lists and sends the macro's steps the same way, a toggle inside a macro included
  among the toggles it asks about
- a stopOnError step of the macro that cannot be sent ends the macro: the rest of it is not sent,
  the next step of the activity is
Everything is local: no LAN, no device.
"""

import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 9695

# one infrared code per command, so the log shows which went out (placeholders, not real codes)
TUNER = "F9470P0123S0456P0123S0701"
FM = "F9470P0123S0456P0123S0702"
HDMI2 = "F9470P0123S0456P0123S0703"
TOGGLE = "F9470P0123S0456P0123S0704"
LATE = "F9470P0123S0456P0123S0705"
CODES = {TUNER: "InputTuner", FM: "InputFM", HDMI2: "InputHdmi2", TOGGLE: "PowerToggle", LATE: "Late"}

failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)[:600]))
    if not cond:
        failures.append(name)


def config_dir():
    d = tempfile.mkdtemp(prefix="orch_macro_")
    devices = {"devices": [
        {"id": "50", "name": "Receiver", "type": "AudioReceiver", "powerOnDelay": 0, "interKeyDelay": 120,
         "isPowerAlwaysOn": True,
         "commands": [
             {"id": "501", "name": "InputTuner", "raw": TUNER, "port": 7},
             {"id": "502", "name": "InputFM", "raw": FM, "port": 7},
             {"id": "503", "name": "NoCode"},
             {"id": "504", "name": "PowerToggle", "raw": TOGGLE, "port": 7},
             {"id": "505", "name": "Input FM", "transport": "macro", "macroSteps": [
                 {"commandId": "501", "command": "InputTuner"},
                 {"type": "delay", "delay": 400},
                 {"commandId": "502", "command": "InputFM"}]},
             {"id": "506", "name": "Broken", "transport": "macro", "macroSteps": [
                 {"commandId": "503", "command": "NoCode", "stopOnError": True},
                 {"commandId": "502", "command": "InputFM"}]},
             {"id": "507", "name": "Wake", "transport": "macro", "macroSteps": [
                 {"commandId": "504", "command": "PowerToggle"},
                 {"type": "delay", "delay": 300},
                 {"commandId": "501", "command": "InputTuner"}]},
         ]},
        {"id": "51", "name": "TV", "type": "Television", "powerOnDelay": 0, "isPowerAlwaysOn": True,
         "commands": [{"id": "511", "name": "InputHdmi2", "raw": HDMI2, "port": 7},
                      {"id": "512", "name": "Late", "raw": LATE, "port": 7}]},
    ]}
    acts = {"activities": [
        {"id": "60", "name": "Radio", "type": "Custom", "order": 1, "deviceIds": ["50", "51"],
         "startSequence": [
             {"type": "Command", "deviceId": "50", "commandId": "505", "command": "Input FM", "delay": 100},
             {"type": "Command", "deviceId": "51", "commandId": "511", "command": "InputHdmi2", "delay": 100}],
         "stopSequence": []},
        {"id": "61", "name": "RadioTail", "type": "Custom", "order": 2, "deviceIds": ["50", "51"],
         "startSequence": [
             {"type": "Switched"},
             {"type": "Command", "deviceId": "50", "commandId": "505", "command": "Input FM", "delay": 100},
             {"type": "Command", "deviceId": "51", "commandId": "512", "command": "Late", "delay": 100}],
         "stopSequence": []},
        {"id": "62", "name": "BrokenMacro", "type": "Custom", "order": 3, "deviceIds": ["50", "51"],
         "startSequence": [
             {"type": "Command", "deviceId": "50", "commandId": "506", "command": "Broken", "delay": 100},
             {"type": "Command", "deviceId": "51", "commandId": "511", "command": "InputHdmi2", "delay": 100}],
         "stopSequence": []},
        {"id": "63", "name": "WakeMacro", "type": "Custom", "order": 4, "deviceIds": ["50"],
         "startSequence": [
             {"type": "Command", "deviceId": "50", "commandId": "507", "command": "Wake", "delay": 100}],
         "stopSequence": []},
    ]}
    json.dump(devices, open(os.path.join(d, "devices.json"), "w"))
    json.dump(acts, open(os.path.join(d, "activities.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    return d


def wait_idle_sent(hub, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        st, s = hub.http_get("/api/activity")
        if isinstance(s, dict) and not s.get("busy") and not s.get("sending"):
            return True
        time.sleep(0.02)
    return False


def log_len(path):
    return len(open(path, errors="replace").read())


def sent_codes(path, mark):
    """The commands that went out since mark, in order, by their code"""
    out = []
    for ln in open(path, errors="replace").read()[mark:].splitlines():
        if "IR Keycode simulated:" in ln:
            code = ln.split("IR Keycode simulated:")[1].split()[0]
            out.append(CODES.get(code, code))
    return out


def plan(r):
    p = r.get("preview", r) if isinstance(r, dict) else {}
    if isinstance(p, str):
        p = json.loads(p)
    return p if isinstance(p, dict) else {}


def descs(steps):
    return [s.get("description") for s in steps]


def main():
    cfg = config_dir()
    log_path = os.path.join(cfg, "hub.log")
    try:
        with HubHarness(port=PORT, config_dir=cfg, log_path=log_path) as hub:
            print("[-] the dry run lists the macro's steps in its place")
            st, r = hub.http_post("/api/activity", {"activity": "60", "dry_run": True})
            p = plan(r)
            want = ["Starting: Input FM: InputTuner", "Starting: Input FM: Delay 400ms",
                    "Starting: Input FM: InputFM", "Starting: InputHdmi2", "Activity switched"]
            check(st == 200 and descs(p.get("steps", [])) == want, "InputTuner, the wait, InputFM, then the TV", p)
            steps = p.get("steps", [])
            check(len(steps) == 5 and [s.get("delayMs") for s in steps[:4]] == [120, 400, 100, 100],
                  "the device's interKeyDelay between the macro's commands, the step's own gap after it",
                  [s.get("delayMs") for s in steps])
            check(p.get("switchedDurationMs") == 720, "switchedDurationMs counts the macro's steps", p)

            print("[-] the macro's commands go out before the next step")
            mark = log_len(log_path)
            st, _ = hub.http_post("/api/activity", {"activity": "60"})
            check(st == 200 and wait_idle_sent(hub), "the switch ends")
            got = sent_codes(log_path, mark)
            check(got == ["InputTuner", "InputFM", "InputHdmi2"],
                  "InputTuner, InputFM, then the TV's InputHdmi2: nothing in between", got)
            time.sleep(0.8)
            check(sent_codes(log_path, mark) == got, "nothing goes out after the switch has ended",
                  sent_codes(log_path, mark))

            print("[-] a macro after the Switched marker")
            st, r = hub.http_post("/api/activity", {"activity": "61", "dry_run": True})
            bg = plan(r).get("backgroundSteps", [])
            check([(s.get("description"), s.get("relativeOffsetMs")) for s in bg] ==
                  [("Start tail: Input FM: InputTuner", 0), ("Start tail: Input FM: Delay 400ms", 120),
                   ("Start tail: Input FM: InputFM", 520), ("Start tail: Late", 620)],
                  "its steps get their own offsets, the step after it moves", bg)
            check(plan(r).get("trueEndMs") == 720, "trueEndMs counts them", plan(r))
            hub.http_post("/api/poweroff", {})
            wait_idle_sent(hub)
            mark = log_len(log_path)
            st, _ = hub.http_post("/api/activity", {"activity": "61"})
            check(st == 200 and wait_idle_sent(hub), "the switch and its tail end")
            got = sent_codes(log_path, mark)
            check(got == ["InputTuner", "InputFM", "Late"], "the tail sends the macro, then the next step", got)

            print("[-] Help sends the macro's steps, and asks about a toggle inside a macro")
            st, r = hub.http_post("/api/activity/help", {"activity": "60", "dry_run": True})
            check(st == 200 and descs(plan(r).get("steps", [])) == want, "Help's plan lists the macro's steps", r)
            st, r = hub.http_post("/api/activity/help", {"activity": "63", "dry_run": True})
            ds = descs(plan(r).get("steps", []))
            check(st == 200 and "Starting: Wake: PowerToggle" not in ds and "Starting: Wake: InputTuner" in ds and
                  [t.get("command") for t in r.get("toggleDevices", [])] == ["PowerToggle"],
                  "the toggle inside the macro is not sent: Help asks about it", r)

            print("[-] a stopOnError step that cannot be sent ends its macro")
            hub.http_post("/api/poweroff", {})
            wait_idle_sent(hub)
            ws = hub.ws()
            ws.wait_for("snapshot", 5)
            mark = log_len(log_path)
            hub.http_post("/api/activity", {"activity": "62"})
            m, frames = ws.wait_for("activity_progress", 10, lambda m: m.get("desc") == "Transition completed")
            wait_idle_sent(hub)
            got = sent_codes(log_path, mark)
            check(got == ["InputHdmi2"], "the macro's InputFM is not sent, the TV's input is", got)
            check(m is not None and m.get("failedSteps") == 1, "one failed step", m)
    finally:
        shutil.rmtree(cfg, ignore_errors=True)

    if failures:
        print("[-] FAIL: %d check(s): %s" % (len(failures), ", ".join(failures)))
        sys.exit(1)
    print("[-] PASS: device macros in activity sequences")


if __name__ == "__main__":
    main()
