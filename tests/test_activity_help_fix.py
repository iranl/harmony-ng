#!/usr/bin/env python3
"""
Help's list of single fixes and one fix (docs/API.md 4.11, docs/ACTIVITY_FSM_DESIGN.md 10,
roadmap 3.8): GET /api/activity/help and POST /api/activity/help/fix, the actions
activity_help_list and activity_help_fix.

- the list has one entry per device of the activity: the expected power (on) with the kind of
  its power command (discrete, toggle, always_on, none), the expected input (the start
  sequence's step that names one of the device's inputs), what the device state observes and
  whether a fix is needed (null when the state cannot tell)
- a device state report changes observed and needed
- a power fix sends the device's power-on steps as POST /api/device-power does, also when the
  state says the device is on (the user says it is off); a dry run sends nothing
- an input fix sends the input's command alone; the activity stays running
- 400 for a bad fix, 404 for a device outside the activity or without an input, 409 without a
  running activity; the list of another activity is read without running it
- a fix that names an activity is sent only while that one runs (409), before anything goes out
- the user role may read the list and send a fix (REST and WebSocket), as device-power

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

PORT = 9363
PORT_AUTH = 9364
# a whole Pronto code (the sample TV's PowerOn), so the dry-run sender takes every IR command
PRONTO = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))["devices"][0]["commands"][0]["raw"]


def cmd(name):
    return {"name": name, "raw": PRONTO, "port": 7}


DEVICES = {"devices": [
    {"id": "1", "name": "TV", "type": "Television", "powerOnDelay": 0, "stateSource": "ha",
     "commands": [cmd("PowerOn"), cmd("PowerOff"), cmd("InputHdmi1"), cmd("InputTv")],
     "inputs": [{"name": "HDMI 1", "command": "InputHdmi1"}, {"name": "TV", "command": "InputTv"}]},
    {"id": "2", "name": "Amp", "type": "AudioReceiver", "powerOnDelay": 0, "stateSource": "ha",
     "commands": [cmd("PowerToggle"), cmd("InputCd"), cmd("InputGame")],
     "inputs": [{"name": "CD", "command": "InputCd"}, {"name": "Game", "command": "InputGame"}]},
    {"id": "3", "name": "Player", "type": "MediaPlayer", "powerOnDelay": 0, "commands": [cmd("PowerToggle")]},
    {"id": "4", "name": "Soundbar", "type": "AudioReceiver", "isPowerAlwaysOn": True,
     "commands": [cmd("PowerToggle")]},
    {"id": "5", "name": "Lamp", "type": "Switch", "commands": [cmd("PowerToggle")]},
]}

ACTS = {"activities": [
    {"id": "30", "name": "Watch", "type": "Custom", "order": 1, "deviceIds": ["1", "2", "3", "4"],
     "startSequence": [{"type": "Command", "deviceId": "1", "command": "InputTv"},
                       {"type": "Command", "deviceId": "1", "command": "InputHdmi1"},
                       {"type": "Command", "deviceId": "2", "command": "InputGame"}],
     "stopSequence": []},
    {"id": "31", "name": "Music", "type": "Custom", "order": 2, "deviceIds": ["2"],
     "startSequence": [{"type": "Command", "deviceId": "2", "command": "InputCd"}], "stopSequence": []},
]}

USERS = {"auth_enabled": True, "users": [
    {"username": "admin", "password": "secret123", "role": "admin"},
    {"username": "guest", "password": "guestpass", "role": "user"}]}

failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)[:800]))
    if not cond:
        failures.append(name)


def config_dir():
    d = tempfile.mkdtemp(prefix="help_fix_")
    json.dump(DEVICES, open(os.path.join(d, "devices.json"), "w"))
    json.dump(ACTS, open(os.path.join(d, "activities.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    return d


def wait_quiet(hub, activity, timeout=15.0, headers=None):
    end = time.time() + timeout
    while time.time() < end:
        st, s = hub.http_get("/api/activity", headers=headers)
        if (st == 200 and isinstance(s, dict) and str(s.get("activity")) == activity and not s.get("busy")
                and not s.get("sending")):
            return True
        time.sleep(0.05)
    return False


def by_id(r):
    return {d.get("id"): d for d in (r.get("devices") or [])} if isinstance(r, dict) else {}


def ir_sends(log_path):
    return open(log_path, errors="replace").read().count("IR Keycode simulated: ")


def ws_ask(ws, req, timeout=5.0):
    ws.send_json(req)
    end = time.time() + timeout
    while time.time() < end:
        m = ws.recv_json(timeout=max(0.1, end - time.time()))
        if m and m.get("type") == "ack" and m.get("msgId") == req.get("msgId"):
            return m
    return None


def main_checks(cfg):
    log_path = os.path.join(cfg, "hub.log")
    with HubHarness(port=PORT, config_dir=cfg, log_path=log_path) as hub:
        st, s = hub.http_get("/api/status")
        check(st == 200 and "activity_help_fix" in s.get("capabilities", []), "capability activity_help_fix",
              s.get("capabilities"))
        st, r = hub.http_get("/api/activity/help")
        check(st == 409, "no running activity: 409", "%s %s" % (st, r))
        st, r = hub.http_get("/api/activity/help?activity=31")
        d = by_id(r)
        check(st == 200 and r.get("running") is False and list(d) == ["2"] and
              d["2"]["input"]["expected"] == "CD", "the list of another activity, not running", r)
        check(st == 200 and "branches" not in r, "no branches on a Hub without an If step", r)
        st, r = hub.http_post("/api/activity/help/fix", {"device": "2", "fix": "power", "dry_run": True})
        check(st == 409, "a fix without a running activity: 409", "%s %s" % (st, r))

        st, _ = hub.http_post("/api/activity", {"activity": "30"})
        check(st == 200 and wait_quiet(hub, "30"), "activity 30 running")

        print("[-] the list, no state reported")
        st, r = hub.http_get("/api/activity/help")
        d = by_id(r)
        check(st == 200 and r.get("activity") == "30" and r.get("running") is True and list(d) == ["1", "2", "3", "4"],
              "one entry per device of the activity, in its order", r)
        tv, amp, player, bar = d.get("1", {}), d.get("2", {}), d.get("3", {}), d.get("4", {})
        check(tv.get("source") == "ha" and tv.get("power") == {"expected": "on", "observed": "unknown",
                                                                 "kind": "discrete", "needed": None},
              "TV: discrete power, state unknown, needed null", tv)
        check(tv.get("input") == {"expected": "HDMI 1", "command": "InputHdmi1", "observed": None, "needed": None},
              "TV: the last input step of the start sequence is the expected input", tv.get("input"))
        check(amp.get("power", {}).get("kind") == "toggle" and amp.get("input", {}).get("expected") == "Game",
              "Amp: toggle, input Game", amp)
        check(player.get("source") == "assumed" and player.get("power", {}).get("observed") is None and
              player.get("power", {}).get("needed") is None and player.get("input") is None,
              "Player: no state source, no input", player)
        check(bar.get("power", {}).get("kind") == "always_on" and bar.get("power", {}).get("needed") is False,
              "Soundbar: always on, nothing to fix", bar)

        print("[-] the list with a state report")
        st, rr = hub.http_post("/api/device-state", {"reporter": "ha", "session": 1, "seq": 1, "states": [
            {"device": "1", "available": True, "power": "on", "input": "TV"},
            {"device": "2", "available": True, "power": "off", "input": "Game"}]})
        check(st == 200, "state report accepted", rr)
        st, r = hub.http_get("/api/activity/help")
        d = by_id(r)
        tv, amp = d.get("1", {}), d.get("2", {})
        check(tv.get("power", {}).get("observed") == "on" and tv.get("power", {}).get("needed") is False and
              tv.get("input", {}).get("observed") == "TV" and tv.get("input", {}).get("needed") is True,
              "TV on, on the wrong input: power not needed, input needed", tv)
        check(amp.get("power", {}).get("observed") == "off" and amp.get("power", {}).get("needed") is True and
              amp.get("input", {}).get("needed") is False, "Amp off on Game: power needed, input not", amp)

        print("[-] fixes")
        st, r = hub.http_post("/api/activity/help/fix", {"device": "2", "fix": "power", "dry_run": True})
        check(st == 200 and r.get("state") == "dry_run" and r.get("fix") == "power" and r.get("activity") == "30" and
              [x.get("command") for x in r.get("steps", [])] == ["PowerToggle"] and r.get("powerState") == "off",
              "power fix dry run: the amp's toggle", r)
        st, r = hub.http_post("/api/activity/help/fix", {"device": "1", "fix": "power", "dry_run": True})
        check(st == 200 and [x.get("command") for x in r.get("steps", [])] == ["PowerOn"] and r.get("reason") is None,
              "power fix while the state says on: still sent (the user says it is off)", r)
        before = ir_sends(log_path)
        st, r = hub.http_post("/api/activity/help/fix", {"device": "1", "fix": "input"})
        time.sleep(0.3)
        check(st == 200 and r.get("state") == "sent" and r.get("input") == "HDMI 1" and
              [x.get("command") for x in r.get("steps", [])] == ["InputHdmi1"] and ir_sends(log_path) == before + 1,
              "input fix: InputHdmi1 sent alone", "%s %s, sends %d -> %d" % (st, r, before, ir_sends(log_path)))
        before = ir_sends(log_path)
        st, r = hub.http_post("/api/activity/help/fix", {"device": "2", "fix": "power"})
        check(st == 200 and r.get("state") == "started", "power fix: started", r)
        check(wait_quiet(hub, "30"), "the activity stays 30")
        check(ir_sends(log_path) == before + 1, "one command sent (the toggle)", "%d -> %d" % (before, ir_sends(log_path)))

        st, r = hub.http_post("/api/activity/help/fix", {"device": "3", "fix": "input"})
        check(st == 404, "input fix of a device without an input in the activity: 404", "%s %s" % (st, r))
        st, r = hub.http_post("/api/activity/help/fix", {"device": "5", "fix": "power"})
        check(st == 404, "a device outside the activity: 404", "%s %s" % (st, r))
        st, r = hub.http_post("/api/activity/help/fix", {"device": "1", "fix": "volume"})
        check(st == 400, "an unknown fix: 400", "%s %s" % (st, r))
        st, r = hub.http_post("/api/activity/help/fix", {"fix": "power"})
        check(st == 400, "no device: 400", "%s %s" % (st, r))

        print("[-] the activity a fix is for")
        st, r = hub.http_post("/api/activity/help/fix", {"device": "2", "fix": "power", "activity": "30", "dry_run": True})
        check(st == 200 and r.get("state") == "dry_run", "the running activity: as without it", "%s %s" % (st, r))
        before = ir_sends(log_path)
        st, r = hub.http_post("/api/activity/help/fix", {"device": "2", "fix": "power", "activity": "31"})
        check(st == 409 and r.get("error") == "That activity is no longer running" and "busy" not in r,
              "another activity: 409", "%s %s" % (st, r))
        st, r = hub.http_post("/api/activity/help/fix", {"device": "2", "fix": "input", "activity": 31})
        check(st == 409, "its id as a number: 409", "%s %s" % (st, r))
        for bad in ("", None, ["30"], "3" * 40):
            st, r = hub.http_post("/api/activity/help/fix", {"device": "2", "fix": "power", "activity": bad})
            check(st == 400, "activity %r: 400" % (bad,), "%s %s" % (st, r))
        check(wait_quiet(hub, "30") and ir_sends(log_path) == before, "nothing sent")

        print("[-] WebSocket")
        ws = hub.ws()
        ws.recv_json(5)
        m = ws_ask(ws, {"action": "activity_help_list", "msgId": 1})
        check(m and m.get("ok") is True and len(m.get("devices", [])) == 4, "activity_help_list", m)
        m = ws_ask(ws, {"action": "activity_help_fix", "device": "2", "fix": "input", "dry_run": True, "msgId": 2})
        check(m and m.get("ok") is True and m.get("state") == "dry_run" and m.get("input") == "Game",
              "activity_help_fix", m)
        m = ws_ask(ws, {"action": "activity_help_fix", "device": "2", "fix": "input", "activity": "31", "msgId": 5})
        check(m and m.get("ok") is False and m.get("error") == "That activity is no longer running",
              "activity_help_fix for another activity: refused", m)
        ws.close()


def role_checks(cfg):
    print("[-] the user role")
    with HubHarness(port=PORT_AUTH, host="127.0.0.2", config_dir=cfg,
                    extra_config_files={"users.json": USERS}) as hub:
        st, r = hub.http_post("/api/auth/token", {"username": "guest", "password": "guestpass"})
        tok = r.get("access_token") if isinstance(r, dict) else None
        check(st == 200 and tok, "user token", r)
        auth = {"Authorization": "Bearer %s" % tok}
        st, _ = hub.http_post("/api/activity", {"activity": "30"}, headers=auth)
        check(st == 200 and wait_quiet(hub, "30", headers=auth), "a user starts activity 30")
        st, r = hub.http_get("/api/activity/help", headers=auth)
        check(st == 200 and r.get("ok") is True, "a user may read the list", "%s %s" % (st, r))
        st, r = hub.http_post("/api/activity/help/fix", {"device": "1", "fix": "input", "dry_run": True}, headers=auth)
        check(st == 200 and r.get("ok") is True, "a user may send a fix", "%s %s" % (st, r))
        st, r = hub.http_get("/api/activity/help")
        check(st == 401, "without a credential: 401", st)
        ws = hub.ws(headers=auth)
        ws.recv_json(5)
        m = ws_ask(ws, {"action": "activity_help_list", "msgId": 3})
        check(m and m.get("ok") is True, "a user token may send activity_help_list", m)
        m = ws_ask(ws, {"action": "activity_help_fix", "device": "1", "fix": "power", "dry_run": True, "msgId": 4})
        check(m and m.get("ok") is True, "a user token may send activity_help_fix", m)
        ws.close()


def main():
    cfg = config_dir()
    try:
        main_checks(cfg)
        role_checks(cfg)
    finally:
        shutil.rmtree(cfg, ignore_errors=True)
    if failures:
        print("activity help fix: %d FAILED" % len(failures))
        return 1
    print("all activity help fix checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
