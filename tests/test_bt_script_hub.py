#!/usr/bin/env python3
"""Saved Bluetooth scripts through hub_daemon (hub_daemon_test, dry run: a step is printed instead
of sent), payload/source/bt_script.c, docs/BLUETOOTH_HID_CODES.md "Scripts":

  - POST /api/command-save and /api/commands-batch refuse a script that is too long (it was cut) or
    has a line that is no step, as "script" and as "raw"/"code" with the BT:SCRIPT: prefix
  - POST /api/device-save refuses one in its commands list, unless the device already has it
  - POST /api/ir-send runs a script; a second one on the same host answers 503, also for a retry
    at once, and by WebSocket send_command; a stored script with a bad line answers 409
  - cancel_commands, cancel_activity and the delete of the device stop it
"""

import json
import os
import re
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import SAMPLE_CONFIG, HubHarness  # noqa: E402

PORT = 9453
BUSY = "another Bluetooth script is still running"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def config_dir():
    d = tempfile.mkdtemp(prefix="bt_script_")
    for name in ("activities.json", "settings.json"):
        if os.path.exists(os.path.join(SAMPLE_CONFIG, name)):
            shutil.copy(os.path.join(SAMPLE_CONFIG, name), os.path.join(d, name))
    devices = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))
    devices["devices"].append({
        "id": "70", "name": "Box", "type": "BT", "bdaddr": "00:11:22:33:44:01",  # test address
        "commands": [{"name": "Wait", "keyCode": "BT:SCRIPT:KEY up\nWAIT 10000\nKEY down"},
                     {"name": "Other", "keyCode": "BT:SCRIPT:KEY tab"},
                     {"name": "Bad", "keyCode": "BT:SCRIPT:KEY up\nJUMP 3"}]})
    json.dump(devices, open(os.path.join(d, "devices.json"), "w"))
    return d


def main():
    cfg = config_dir()
    fd, log = tempfile.mkstemp(prefix="bt_script_", suffix=".log")
    os.close(fd)

    def steps():
        with open(log, errors="replace") as f:
            return re.findall(r"BT script step simulated \([0-9A-F:]+\): (.*)", f.read())

    def wait_steps(n):
        for _ in range(60):
            if len(steps()) >= n:
                break
            time.sleep(0.05)
        return steps()

    try:
        with HubHarness(port=PORT, config_dir=cfg, log_path=log) as hub:
            def send(name):
                return hub.http_post("/api/ir-send", {"deviceId": "70", "command": name})

            def save(**fields):
                return hub.http_post("/api/command-save", dict({"deviceId": "70", "name": "New"}, **fields))

            def stored(name):
                _, r = hub.http_get("/api/devices")
                box = next((d for d in r["devices"] if d["id"] == "70"), {"commands": []})
                return next((c.get("keyCode") for c in box["commands"] if c["name"] == name), None)

            print("[-] saving")
            long_script = "KEY a\n" + "#" * 1007  # 1013 bytes
            for how in ("script", "raw", "code"):
                pre = "" if how == "script" else "BT:SCRIPT:"
                st, r = save(**{how: pre + long_script + "#"})
                check(st == 400 and "1013 bytes" in str(r), "%s of 1014 bytes: 400" % how, (st, r))
                st, r = save(**{how: pre + "KEY up\nJUMP 3"})
                check(st == 400 and "line 2 " in str(r), "%s with a bad line: 400 with its number" % how, (st, r))
            check(stored("New") is None, "none of them was stored")
            st, r = save(script=long_script)
            check(st == 200 and stored("New") == "BT:SCRIPT:" + long_script, "a script of 1013 bytes is stored whole", (st, r))
            for how in ("raw", "code"):
                st, r = hub.http_post("/api/commands-batch", {"deviceId": "70", "commands": [
                    {"name": "Fine", "raw": "HID:07:0028"}, {"name": "B", how: "BT:SCRIPT:WAIT 10001"}]})
                check(st == 400 and "line 1 " in str(r) and stored("Fine") is None,
                      "commands-batch with a bad script as %s: 400, nothing stored" % how, (st, r))

            def save_device(*cmds):
                return hub.http_post("/api/device-save", {"deviceId": "70", "commands": list(cmds)})

            _, r = hub.http_get("/api/devices")
            had = next(d for d in r["devices"] if d["id"] == "70")["commands"]
            for how in ("raw", "keyCode"):
                for script, why in (("WAIT 10000\n" * 400, "1013 bytes"), ("KEY up\nJUMP 4", "line 2 ")):
                    st, r = save_device(*had, {"name": "Fine", how: "BT:SCRIPT:" + script})
                    check(st == 400 and why in str(r) and 'Command "Fine": ' in r.get("error", "") and stored("Fine") is None,
                          "device-save with a bad script as %s: 400, nothing stored" % how, (st, r))
            st, r = save_device(*had, {"name": "Fine", "raw": "BT:SCRIPT:KEY end"})
            check(st == 200 and stored("Fine") == "BT:SCRIPT:KEY end" and stored("Bad"),
                  "device-save with a good script, and the bad one the device already had: 200", (st, r))

            print("[-] sending")
            st, r = send("Bad")
            check(st == 409 and "no TEXT, KEY or WAIT step" in str(r), "a stored script with a bad line: 409", (st, r))
            check(steps() == [], "and nothing of it went out", steps())
            st, r = send("Wait")
            check(st == 200 and wait_steps(1) == ["KEY up"], "a script runs", (st, r, steps()))
            for attempt in ("the first try", "a retry at once"):
                st, r = send("Other")
                check(st == 503 and BUSY in str(r), "a second script on the host, %s: 503" % attempt, (st, r))
            ws = hub.ws()
            ws.send_json({"type": "command", "action": "send_command", "id": 7, "device": "70", "command": "Other"})
            a, seen = ws.wait_for("ack", 5.0)
            check(a and a.get("ok") is False and BUSY in str(a), "and by WebSocket", seen)

            print("[-] stopping")
            for n, action in enumerate(("cancel_commands", "cancel_activity")):
                ws.send_json({"type": "command", "action": action, "id": 10 + n})
                ws.wait_for("ack", 5.0)
                time.sleep(0.3)
                st, r = send("Other")
                check(st == 200 and wait_steps(2 + 2 * n)[-1] == "KEY tab", "%s stops the script" % action, (st, r, steps()))
                time.sleep(0.3)
                st, r = send("Wait")
                check(st == 200, "the next script starts", (st, r))
                wait_steps(3 + 2 * n)
            ws.close()
            # the host of a deleted device is free for another device's script
            st, r = hub.http_post("/api/device-save", {"id": "71", "name": "Box 2", "type": "BT",
                                                       "bdaddr": "00:11:22:33:44:01",
                                                       "commands": [{"name": "Other", "raw": "BT:SCRIPT:KEY end"}]})
            st, r = hub.http_post("/api/command-save", {"deviceId": "71", "name": "Other", "script": "KEY end"})
            check(st == 200, "a second device on the host", (st, r))
            st, r = hub.http_post("/api/ir-send", {"deviceId": "71", "command": "Other"})
            check(st == 503, "its script waits for the first device's", (st, r))
            st, r = hub.http_post("/api/device-delete", {"id": "70"})
            check(st == 200, "the first device is deleted", (st, r))
            time.sleep(0.3)
            st, r = hub.http_post("/api/ir-send", {"deviceId": "71", "command": "Other"})
            check(st == 200 and wait_steps(6)[-1] == "KEY end", "the delete stopped its script", (st, r, steps()))
            check("KEY down" not in steps(), "no stopped script went on", steps())
    finally:
        shutil.rmtree(cfg, ignore_errors=True)
        os.unlink(log)
    if failed:
        print("[-] test_bt_script_hub: %d check(s) failed" % failed)
        return 1
    print("[+] test_bt_script_hub: passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
