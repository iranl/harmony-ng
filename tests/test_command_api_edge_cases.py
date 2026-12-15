#!/usr/bin/env python3
"""Edge cases of the command save and send routes (hub_daemon_test, dry run):

1. POST /api/command-save without "raw" (a rename) on a Combined device keeps a plugin command
   whose plugin is only in its code (PLUGIN:<id>:..., no "plugin" field) on that plugin, as the
   sender reads it. It was given the device's plugin and then sent there.
"""

import json
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import SAMPLE_CONFIG, HubHarness  # noqa: E402

PORT = 8933
PRONTO = "0000 006D 0000 0002 0001 0001 0001 0001"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def devices():
    with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
        sample = json.load(f)["devices"]
    ir_cmds = [{"id": "c_blank", "name": "Blank", "keyCode": "", "raw": ""}]
    for i, n in enumerate(("Mute", "Info", "Guide", "Exit")):
        ir_cmds.append({"id": "c_%d" % i, "name": n, "keyCode": PRONTO, "raw": PRONTO})
    return sample + [
        {"id": "30", "name": "Empty TV", "type": "Television", "controlPort": 7, "commands": ir_cmds},
        {"id": "31", "name": "Combo", "type": "Combined", "transports": ["plugin", "ir"], "plugin": "alpha",
         "plugins": {"alpha": {}, "beta": {}},
         "commands": [
             # plugin only in the code (an imported or hand-written config)
             {"id": "p1", "name": "Ok", "keyCode": "PLUGIN:beta:ok", "raw": "PLUGIN:beta:ok", "transport": "plugin"},
             {"id": "p2", "name": "Up", "keyCode": "PLUGIN:alpha:up", "raw": "PLUGIN:alpha:up", "transport": "plugin"},
             {"id": "p3", "name": "Back", "keyCode": "PLUGIN:beta:back", "raw": "PLUGIN:beta:back", "transport": "plugin"},
             {"id": "p4", "name": "Menu", "keyCode": "PLUGIN:beta:menu", "raw": "PLUGIN:beta:menu", "transport": "plugin"},
             # a plugin field wins over the code, as before
             {"id": "p5", "name": "Home", "keyCode": "PLUGIN:beta:home", "raw": "PLUGIN:beta:home",
              "transport": "plugin", "plugin": "alpha"}]},
    ]


def main():
    print("[-] Command save and send edge cases")
    log = tempfile.NamedTemporaryFile(prefix="cmd_api_edge_", suffix=".log", delete=False).name
    with HubHarness(port=PORT, log_path=log, extra_config_files={"devices.json": {"devices": devices()}}) as hub:
        def dev(did):
            st, inv = hub.http_get("/api/inventory")
            for d in inv.get("devices", []) if isinstance(inv, dict) else []:
                if str(d.get("id")) == did:
                    return d
            return None

        def cmd(did, cid):
            for c in (dev(did) or {}).get("commands", []):
                if c.get("id") == cid:
                    return c
            return None

        def log_text():
            with open(log, "r", errors="replace") as f:
                return f.read()

        # 1. the stored PLUGIN:<id> code before the device's plugin
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "commandId": "p1", "name": "Select",
                                                    "transport": "plugin"})
        c = cmd("31", "p1") or {}
        check(st == 200 and c.get("name") == "Select" and c.get("plugin") == "beta",
              "rename by commandId keeps the plugin of the code (beta, not the device's alpha)", (st, r, c))
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "oldName": "Menu", "name": "Settings",
                                                    "transport": "plugin"})
        c = cmd("31", "p4") or {}
        check(st == 200 and c.get("name") == "Settings" and c.get("plugin") == "beta",
              "rename by oldName keeps the plugin of the code", (st, r, c))
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "commandId": "p3", "name": "Up",
                                                    "transport": "plugin"})
        c = cmd("31", "p3") or {}
        check(st == 200 and c.get("name") == "Up" and c.get("plugin") == "beta",
              "a beta command renamed onto alpha's Up is not a duplicate", (st, r, c))
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "commandId": "p5", "name": "Start",
                                                    "transport": "plugin"})
        c = cmd("31", "p5") or {}
        check(st == 200 and c.get("plugin") == "alpha", "a stored plugin field still wins over the code", (st, r, c))
        st, r = hub.http_post("/api/ir-send", {"deviceId": "31", "commandId": "p1"})
        time.sleep(0.2)
        check(st == 200 and "plugin=beta dev=31 (Combo) cmd=ok" in log_text(),
              "the renamed command goes to beta", (st, r))

    if failed:
        print("[-] %d check(s) failed; daemon log: %s" % (failed, log))
        sys.exit(1)
    os.unlink(log)
    print("[+] Command save and send edge cases: all passed")


if __name__ == "__main__":
    main()
