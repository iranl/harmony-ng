#!/usr/bin/env python3
"""
A Help answer ("device X is off": send its power toggle) only counts while the Hub is still in
the activity of that Help. After a power off or a switch to another activity the open questions
are void: the answer is refused with 409 and nothing is sent (it used to send the toggle, which
switched the device on while everything else was off). An answer while the Hub is in the Help's
activity still sends the toggle.
A plugin power toggle with a "range" needs a value no Help answer gives: the answer is refused
with 400 "value required (the command has a range)", as POST /api/ir-send answers it, nothing is
sent and the question stays open (it answered 200 "sent": true for a toggle that never went out).
The daemon runs with --dry-run; sends are counted in its log.
"""

import json
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

PORT = 8976
PORT_RANGE = 8981
# a plugin whose power toggle takes a value in a range (5.1)
MAN = {"id": "ranger", "name": "Ranger", "version": "1.0.0", "entrypoint": "bin/drv",
       "device_definition": {"display_name": "Ranger", "config_fields": [{"key": "mac", "type": "string"}],
                             "default_commands": [
                                 {"name": "PowerToggle", "keyCode": "PLUGIN:ranger:PowerToggle", "range": [1, 3]},
                                 {"name": "Home", "keyCode": "PLUGIN:ranger:Home"}]}}


def install_plugin(hub):
    d = os.path.join(hub.data_dir, "plugins", "ranger")
    os.makedirs(os.path.join(d, "bin"), exist_ok=True)
    with open(os.path.join(d, "manifest.json"), "w") as f:
        json.dump(MAN, f)
    with open(os.path.join(d, "bin", "drv"), "w") as f:
        f.write("#!/bin/sh\nexec sleep 300\n")
    os.chmod(os.path.join(d, "bin", "drv"), 0o755)


def state_of(hub):
    st, body = hub.http_get("/api/activity")
    return body if isinstance(body, dict) else {}


def wait_state(hub, activity, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        s = state_of(hub)
        if str(s.get("activity")) == activity and s.get("state") in (0, 2) and not s.get("busy"):
            return True
        time.sleep(0.05)
    return False


def toggles_sent(log_path):
    return open(log_path, errors="replace").read().count("IR Keycode simulated: ") if os.path.exists(log_path) else 0


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + detail))
        if not cond:
            failures.append(name)

    log_fd, log_path = tempfile.mkstemp(prefix="help_answer_", suffix=".log")
    os.close(log_fd)
    try:
        with HubHarness(port=PORT, log_path=log_path) as hub:
            st, _ = hub.http_post("/api/activity", {"activity": "11"})
            check(st == 200 and wait_state(hub, "11"), "activity 11 running")
            time.sleep(0.5)
            st, r = hub.http_post("/api/activity/help", {"activity": "11"})
            ids = [d.get("id") for d in (r.get("toggleDevices") or [])] if isinstance(r, dict) else []
            check(st == 200 and "2" in ids, "Help in 11 asks about device 2 (power toggle)", "%s %s" % (st, r))
            check(wait_state(hub, "11"), "the Help re-send ends")
            time.sleep(0.5)

            st, _ = hub.http_post("/api/poweroff", {})
            check(st == 200 and wait_state(hub, "-1"), "power off")
            time.sleep(0.5)
            before = toggles_sent(log_path)
            st, r = hub.http_post("/api/activity/help/answer", {"device": "2", "on": False})
            time.sleep(0.3)
            check(st == 409 and toggles_sent(log_path) == before,
                  "answer 'device 2 is off' after the power off: 409, nothing sent",
                  "%s %s, sends %d -> %d" % (st, r, before, toggles_sent(log_path)))

            st, _ = hub.http_post("/api/activity", {"activity": "11"})
            check(st == 200 and wait_state(hub, "11"), "activity 11 running again")
            time.sleep(0.5)
            st, r = hub.http_post("/api/activity/help/answer", {"device": "2", "on": False})
            check(st in (404, 409), "the old question stays void after coming back to 11", "%s %s" % (st, r))

            st, r = hub.http_post("/api/activity/help", {"activity": "11"})
            check(st == 200 and wait_state(hub, "11"), "a new Help in 11")
            time.sleep(0.5)
            before = toggles_sent(log_path)
            st, r = hub.http_post("/api/activity/help/answer", {"device": "2", "on": False})
            time.sleep(0.3)
            check(st == 200 and r.get("sent") is True and toggles_sent(log_path) == before + 1,
                  "answer while still in 11: 200, the toggle is sent", "%s %s" % (st, r))

        # a plugin power toggle with a range: refused for its missing value, nothing sent, the
        # question stays open
        with HubHarness(port=PORT_RANGE, log_path=log_path) as hub:
            install_plugin(hub)
            st, r = hub.http_post("/api/device-save", {"type": "plugin:ranger", "plugin": "ranger", "name": "Ranged fan",
                                                       "config": {"mac": ""},
                                                       "commands": MAN["device_definition"]["default_commands"]})
            did = str(r.get("deviceId")) if isinstance(r, dict) and r.get("deviceId") else ""
            check(st == 200 and did, "plugin device with a ranged PowerToggle saved", "%s %s" % (st, r))
            st, r = hub.http_post("/api/activity-save", {"id": "40", "name": "Fan", "deviceIds": [did],
                                                         "startSequence": [], "stopSequence": []})
            check(st == 200, "activity with it saved", "%s %s" % (st, r))
            wsc = hub.ws()
            st, _ = hub.http_post("/api/activity", {"activity": "40"})
            check(st == 200 and wait_state(hub, "40"), "activity 40 running")
            # its power-on step, the ranged toggle, is refused for its missing value: 400 in
            # activity_progress (10.9), as its REST send answers
            prog, seen = wsc.wait_for("activity_progress", 3.0, lambda m: "error" in m)
            check(prog is not None and prog.get("error") == 400,
                  "the ranged toggle's activity step carries error 400 in activity_progress",
                  str([m for m in seen if m.get("type") == "activity_progress"]))
            wsc.close()
            time.sleep(0.5)
            st, r = hub.http_post("/api/activity/help", {"activity": "40"})
            ids = [d.get("id") for d in (r.get("toggleDevices") or [])] if isinstance(r, dict) else []
            check(st == 200 and did in ids, "Help in 40 asks about the plugin device (power toggle)", "%s %s" % (st, r))
            check(wait_state(hub, "40"), "the Help re-send ends")
            time.sleep(0.5)
            mark = open(log_path, errors="replace").read().count("refused: it needs a value")
            st, r = hub.http_post("/api/activity/help/answer", {"device": did, "on": False})
            text = (r or {}).get("error") if isinstance(r, dict) else r
            check(st == 400 and text == "value required (the command has a range)",
                  "answer for a ranged plugin toggle: 400 value required, not 200 sent", "%s %s" % (st, r))
            after = open(log_path, errors="replace").read().count("refused: it needs a value")
            check(after == mark + 1, "the toggle was refused at the send, nothing went out",
                  "%d -> %d" % (mark, after))
            st, r = hub.http_post("/api/activity/help/answer", {"device": did, "on": False})
            check(st == 400, "the refused answer stays open (400 again, not 404)", "%s %s" % (st, r))
    finally:
        os.unlink(log_path)

    if failures:
        print("activity help answer: %d FAILED" % len(failures))
        return 1
    print("all activity help answer checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
