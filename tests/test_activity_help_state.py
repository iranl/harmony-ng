#!/usr/bin/env python3
"""
Help (POST /api/activity/help) and the device state (docs/ACTIVITY_FSM_DESIGN.md 10 and 5.3,
roadmap 3.8): Help asks "is it on?" only for a power toggle whose state is unknown.

- a toggle whose power sequences both name the same command (the stock migration writes a
  toggle-only device this way when its toggle is not called PowerToggle or Power) is a toggle:
  Help leaves it out and asks, it used to send it and switch the device off; also when its sequences
  hold a Delay or another device's PowerOn and PowerOff
- a command that both sequences name beside the device's own PowerOn and PowerOff is no toggle: sent
- a toggle with a state source that says "on": left out, no question
- a toggle with a state source that says "off": sent, no question
- a toggle with a state source and no report (unknown): left out and asked, as before
- a state that says "off" within 45 s after the toggle that the start sent to switch on: it may be the old
  one, so Help asks (design 5.3); one that says "on" agrees with the toggle and counts
- a toggle without a state source: left out and asked, as before
- a discrete PowerOn with a state that says "on": left out; without a state: sent, as before
- the answer lists every device with a power step: its state and what Help did with it
- a real Help sends what the dry run lists, and the answer to a question still toggles

The daemon runs with --dry-run on its own config; sends are read from its log.
"""

import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 9361
# a whole Pronto code (the sample TV's PowerOn), so the dry-run sender takes every IR command
PRONTO = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))["devices"][0]["commands"][0]["raw"]


def cmd(name):
    return {"name": name, "raw": PRONTO, "port": 7}


def seq(dev, name, delay=None):
    s = [{"type": "Command", "deviceId": dev, "command": name}]
    if delay:
        s.append({"type": "Delay", "delay": delay})
    return s


DEVICES = {"devices": [
    {"id": "1", "name": "TV", "type": "Television", "powerOnDelay": 0,
     "commands": [cmd("PowerOn"), cmd("PowerOff"), cmd("InputHdmi1")]},
    # a migrated toggle-only device: its toggle keeps its stock name
    {"id": "2", "name": "Amp", "type": "AudioReceiver", "powerOnDelay": 0,
     "commands": [cmd("PowerOnOff"), cmd("InputCd")],
     "powerOnSequence": seq("2", "PowerOnOff", 700), "powerOffSequence": seq("2", "PowerOnOff")},
    {"id": "3", "name": "Player", "type": "MediaPlayer", "powerOnDelay": 0, "stateSource": "ha",
     "commands": [cmd("PowerToggle")], "powerOnSequence": seq("3", "PowerToggle", 600)},
    {"id": "4", "name": "Projector", "type": "Projector", "powerOnDelay": 0, "stateSource": "ha",
     "commands": [cmd("Power")]},
    {"id": "5", "name": "Fan", "type": "Switch", "powerOnDelay": 0, "stateSource": "ha",
     "commands": [cmd("PowerToggle")]},
    {"id": "6", "name": "Box", "type": "MediaPlayer", "powerOnDelay": 0, "stateSource": "ha",
     "commands": [cmd("PowerOn"), cmd("PowerOff")]},
    # both sequences ask for the state first, then switch with a discrete command
    {"id": "7", "name": "Screen", "type": "Television", "powerOnDelay": 0,
     "commands": [cmd("CheckPower"), cmd("PowerOn"), cmd("PowerOff")],
     "powerOnSequence": seq("7", "CheckPower") + seq("7", "PowerOn"),
     "powerOffSequence": seq("7", "CheckPower") + seq("7", "PowerOff")},
    # a toggle-only device that takes the TV along
    {"id": "8", "name": "Deck", "type": "MediaPlayer", "powerOnDelay": 0, "commands": [cmd("PowerOnOff")],
     "powerOnSequence": seq("8", "PowerOnOff", 100) + seq("1", "PowerOn"),
     "powerOffSequence": seq("8", "PowerOnOff", 100) + seq("1", "PowerOff")},
]}

ACTS = {"activities": [
    {"id": "30", "name": "Watch", "type": "Custom", "order": 1, "deviceIds": ["1", "2", "3", "4", "5", "6"],
     "startSequence": [{"type": "Command", "deviceId": "1", "command": "InputHdmi1"},
                       {"type": "Command", "deviceId": "2", "command": "InputCd"}],
     "stopSequence": []},
    {"id": "31", "name": "Listen", "type": "Custom", "order": 2, "deviceIds": ["7", "8"],
     "startSequence": [], "stopSequence": []},
]}

failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)[:800]))
    if not cond:
        failures.append(name)


def config_dir():
    d = tempfile.mkdtemp(prefix="help_state_")
    json.dump(DEVICES, open(os.path.join(d, "devices.json"), "w"))
    json.dump(ACTS, open(os.path.join(d, "activities.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    return d


def wait_quiet(hub, activity, timeout=15.0):
    end = time.time() + timeout
    while time.time() < end:
        st, s = hub.http_get("/api/activity")
        if (st == 200 and isinstance(s, dict) and str(s.get("activity")) == activity and not s.get("busy")
                and not s.get("sending")):
            return True
        time.sleep(0.05)
    return False


def preview_cmds(r):
    steps = (r.get("preview") or {}).get("steps", []) if isinstance(r, dict) else []
    return [(s.get("deviceId"), s.get("command")) for s in steps if s.get("command")]


def asked(r):
    return sorted(d.get("id") for d in (r.get("toggleDevices") or [])) if isinstance(r, dict) else None


def decisions(r):
    return {d.get("id"): (d.get("power"), d.get("action")) for d in (r.get("devices") or [])} \
        if isinstance(r, dict) else {}


def orch_sends(text):
    """the description of each step the queue ran"""
    return [ln.split(": ", 1)[1].split(" (type=")[0] for ln in text.splitlines() if "Orch step" in ln and ": " in ln]


def main():
    cfg = config_dir()
    log_path = os.path.join(cfg, "hub.log")
    try:
        with HubHarness(port=PORT, config_dir=cfg, log_path=log_path) as hub:
            st, _ = hub.http_post("/api/activity", {"activity": "30"})
            check(st == 200 and wait_quiet(hub, "30"), "activity 30 running")

            print("[-] no state reported yet")
            st, r = hub.http_post("/api/activity/help", {"activity": "30", "dry_run": True})
            cmds = preview_cmds(r)
            check(st == 200 and ("2", "PowerOnOff") not in cmds,
                  "a toggle named PowerOnOff (both power sequences) is not re-sent by Help", cmds)
            check("2" in (asked(r) or []), "Help asks about it instead", r.get("toggleDevices"))
            check(asked(r) == ["2", "3", "4", "5"], "unknown or no state: every toggle is asked about", asked(r))
            check(("1", "PowerOn") in cmds and ("6", "PowerOn") in cmds,
                  "discrete PowerOn without a known state: sent", cmds)
            check(("1", "InputHdmi1") in cmds and ("2", "InputCd") in cmds, "the inputs are sent", cmds)
            d = decisions(r)
            check(d.get("2") == (None, "ask") and d.get("5") == ("unknown", "ask") and d.get("1") == (None, "sent"),
                  "devices: state and action per device", r.get("devices"))

            print("[-] Home Assistant reports right after the start: player off, projector on")
            st, rr = hub.http_post("/api/device-state", {"reporter": "ha", "session": 1, "seq": 1, "states": [
                {"device": "3", "available": True, "power": "off"},
                {"device": "4", "available": True, "power": "on"}]})
            check(st == 200, "first state report accepted", rr)
            st, r = hub.http_post("/api/activity/help", {"activity": "30", "dry_run": True})
            d = decisions(r)
            check(asked(r) == ["2", "3", "5"] and d.get("3") == ("unknown", "ask") and d.get("4") == ("on", "skipped"),
                  "off may be the state from before the start's toggle: still asked about; on is what it led to", r.get("devices"))
            time.sleep(1.1)  # the Hub takes one report per second

            print("[-] Home Assistant reports: player on, projector off, box on; fan not reported")
            st, rr = hub.http_post("/api/device-state", {"reporter": "ha", "session": 1, "seq": 2, "states": [
                {"device": "3", "available": True, "power": "on"},
                {"device": "4", "available": True, "power": "off"},
                {"device": "6", "available": True, "power": "on"}]})
            check(st == 200, "state report accepted", rr)
            st, r = hub.http_post("/api/activity/help", {"activity": "30", "dry_run": True})
            cmds = preview_cmds(r)
            check(st == 200 and asked(r) == ["2", "5"], "only the toggles with an unknown state are asked about",
                  r.get("toggleDevices"))
            check(("3", "PowerToggle") not in cmds, "a toggle reported on: left out, no question", cmds)
            check(("4", "Power") in cmds, "a toggle reported off: sent, no question", cmds)
            check(("6", "PowerOn") in cmds and ("1", "PowerOn") in cmds,
                  "a PowerOn is sent, also to a device reported on: the state can be wrong", cmds)
            d = decisions(r)
            check(d.get("3") == ("on", "skipped") and d.get("4") == ("off", "sent") and
                  d.get("5") == ("unknown", "ask") and d.get("6") == ("on", "sent") and d.get("2") == (None, "ask"),
                  "devices: skipped / sent / ask with the state", r.get("devices"))

            print("[-] a real Help")
            mark = len(open(log_path, errors="replace").read())
            st, r = hub.http_post("/api/activity/help", {"activity": "30"})
            check(st == 200 and asked(r) == ["2", "5"], "Help asks about the amp and the fan", r)
            check(wait_quiet(hub, "30"), "the Help re-send ends")
            sent = orch_sends(open(log_path, errors="replace").read()[mark:])
            check("Power on Projector" in sent and "Power on Amp: PowerOnOff" not in sent and
                  "Power on Player: PowerToggle" not in sent and "Power on Box" in sent and "Power on Fan" not in sent,
                  "of the toggles, the queue sent the projector's only; the box got its PowerOn", sent)
            st, r = hub.http_post("/api/activity/help/answer", {"device": "2", "on": False})
            check(st == 200 and r.get("sent") is True, "'the amp is off': its toggle is sent", r)
            st, r = hub.http_post("/api/activity/help/answer", {"device": "3", "on": False})
            check(st == 404, "no question for the player (its state was known)", r)

            print("[-] a command both power sequences name, beside PowerOn and PowerOff or not")
            st, _ = hub.http_post("/api/activity", {"activity": "31"})
            check(st == 200 and wait_quiet(hub, "31"), "activity 31 running")
            st, r = hub.http_post("/api/activity/help", {"activity": "31", "dry_run": True})
            cmds = preview_cmds(r)
            check(st == 200 and asked(r) == ["8"], "only the toggle-only device is asked about", r)
            check(("7", "CheckPower") in cmds and ("7", "PowerOn") in cmds and ("8", "PowerOnOff") not in cmds,
                  "CheckPower and PowerOn are sent, the toggle is not", cmds)
    finally:
        shutil.rmtree(cfg, ignore_errors=True)

    if failures:
        print("activity help state: %d FAILED" % len(failures))
        return 1
    print("all activity help state checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
