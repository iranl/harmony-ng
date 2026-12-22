#!/usr/bin/env python3
"""A command's optional "icon" (#741, docs/API.md 3.2, 3.5, 3.6 and 3.10) on the three save routes (hub_daemon_test,
dry run):

- command-save: an invalid name (a slash, a space, a leading '.', "..", 64 characters, not a
  string) is refused with 400 and changes nothing; a valid one is stored; absent keeps it; "" and
  null remove it;
- commands-batch: the same rule per entry (one bad icon refuses the batch);
- device-save: a commands list without "icon" (an older client) keeps the stored icons; "" or
  null removes one; an invalid one is refused with 400;
- a Combined device's Home Assistant command keeps its icon through command-save (set, kept when
  absent, removed) and commands-batch: ha_command_shape() kept only id and name.
"""

import json
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import SAMPLE_CONFIG, HubHarness  # noqa: E402

PORT = 8900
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
    return sample + [
        {"id": "40", "name": "Icon TV", "type": "Television", "controlPort": 7,
         "commands": [{"id": "i1", "name": "Power", "keyCode": PRONTO, "raw": PRONTO, "icon": "power"},
                      {"id": "i2", "name": "Mute", "keyCode": PRONTO, "raw": PRONTO}]},
        # a Home Assistant device (12.3) and a Combined device with an ha command pointing at it
        {"id": "41", "name": "Lights", "type": "HomeAssistant",
         "ha": {"key": "light.salon", "exported": True},
         "commands": [{"id": "h1", "name": "On", "ha": {"key": "on", "exported": True}}]},
        {"id": "42", "name": "Combo", "type": "Combined", "transports": ["ir", "ha"],
         "commands": [{"id": "x1", "name": "Vol", "keyCode": PRONTO, "raw": PRONTO, "transport": "ir"},
                      {"id": "x2", "name": "LampOn", "transport": "ha", "ha": {"device": "41", "key": "on"}}]},
    ]


def main():
    print("[-] Command icons on command-save, commands-batch and device-save")
    log = tempfile.NamedTemporaryFile(prefix="cmd_icons_", suffix=".log", delete=False).name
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

        check((cmd("40", "i1") or {}).get("icon") == "power", "a stored icon is loaded", cmd("40", "i1"))
        ha_cmd = cmd("42", "x2") or {}
        check(ha_cmd.get("transport") == "ha", "the Combined device keeps its ha command", ha_cmd)

        # command-save
        for bad in ("a/b", "a b", ".hidden", "a..b", "x" * 64, 5):
            st, r = hub.http_post("/api/command-save", {"deviceId": "40", "commandId": "i1", "name": "Power", "icon": bad})
            check(st == 400 and (cmd("40", "i1") or {}).get("icon") == "power",
                  "command-save refuses icon %r with 400, nothing changed" % (bad,), (st, r))
        st, r = hub.http_post("/api/command-save", {"deviceId": "40", "commandId": "i1", "name": "Power", "icon": "mute.png"})
        check(st == 200 and (cmd("40", "i1") or {}).get("icon") == "mute.png", "command-save sets a valid icon", (st, r))
        st, r = hub.http_post("/api/command-save", {"deviceId": "40", "commandId": "i1", "name": "Power On"})
        c = cmd("40", "i1") or {}
        check(st == 200 and c.get("name") == "Power On" and c.get("icon") == "mute.png",
              "command-save without icon keeps it", (st, r, c))
        st, r = hub.http_post("/api/command-save", {"deviceId": "40", "commandId": "i1", "name": "Power On", "icon": ""})
        check(st == 200 and "icon" not in (cmd("40", "i1") or {}), "command-save with \"\" removes it", (st, r))
        hub.http_post("/api/command-save", {"deviceId": "40", "commandId": "i1", "name": "Power On", "icon": "power"})
        st, r = hub.http_post("/api/command-save", {"deviceId": "40", "commandId": "i1", "name": "Power On", "icon": None})
        check(st == 200 and "icon" not in (cmd("40", "i1") or {}), "command-save with null removes it", (st, r))

        # commands-batch
        st, r = hub.http_post("/api/commands-batch", {"deviceId": "40", "commands": [
            {"name": "Mute", "raw": PRONTO, "icon": "mute"}, {"name": "Power On", "raw": PRONTO, "icon": "a b"}]})
        check(st == 400 and "icon" not in (cmd("40", "i2") or {}), "commands-batch with one bad icon: 400, nothing set",
              (st, r))
        st, r = hub.http_post("/api/commands-batch", {"deviceId": "40", "commands": [
            {"name": "Mute", "raw": PRONTO, "icon": "mute"}]})
        check(st == 200 and (cmd("40", "i2") or {}).get("icon") == "mute", "commands-batch sets an icon", (st, r))

        # device-save: an older client's commands without icon keep the stored ones
        d = dev("40") or {}
        legacy = [{k: v for k, v in c.items() if k != "icon"} for c in d.get("commands", [])]
        st, r = hub.http_post("/api/device-save", {"deviceId": "40", "name": "Icon TV", "type": "Television",
                                                   "commands": legacy})
        check(st == 200 and (cmd("40", "i2") or {}).get("icon") == "mute",
              "device-save without icon keeps the stored icon", (st, r, cmd("40", "i2")))
        cleared = [dict(c, icon=None) if c.get("id") == "i2" else c for c in legacy]
        st, r = hub.http_post("/api/device-save", {"deviceId": "40", "name": "Icon TV", "type": "Television",
                                                   "commands": cleared})
        check(st == 200 and "icon" not in (cmd("40", "i2") or {}), "device-save with null removes it", (st, r))
        bad = [dict(c, icon="../x") if c.get("id") == "i2" else c for c in legacy]
        st, r = hub.http_post("/api/device-save", {"deviceId": "40", "name": "Icon TV", "type": "Television",
                                                   "commands": bad})
        check(st == 400, "device-save refuses an invalid icon with 400", (st, r))

        # a Combined device's ha command keeps its icon (ha_command_shape)
        st, r = hub.http_post("/api/command-save", {"deviceId": "42", "commandId": "x2", "name": "LampOn", "transport": "ha",
                                                    "ha": {"device": "41", "key": "on"}, "icon": "bulb"})
        c = cmd("42", "x2") or {}
        check(st == 200 and c.get("icon") == "bulb" and c.get("transport") == "ha",
              "command-save keeps the icon of a Home Assistant command", (st, r, c))
        st, r = hub.http_post("/api/command-save", {"deviceId": "42", "commandId": "x2", "name": "Lamp", "transport": "ha",
                                                    "ha": {"device": "41", "key": "on"}})
        c = cmd("42", "x2") or {}
        check(st == 200 and c.get("name") == "Lamp" and c.get("icon") == "bulb",
              "a later command-save of the ha command without icon keeps it", (st, r, c))
        st, r = hub.http_post("/api/command-save", {"deviceId": "42", "commandId": "x2", "name": "Lamp", "transport": "ha",
                                                    "ha": {"device": "41", "key": "on"}, "icon": None})
        check(st == 200 and "icon" not in (cmd("42", "x2") or {}), "and null removes it", (st, r))
        st, r = hub.http_post("/api/commands-batch", {"deviceId": "42", "commands": [
            {"name": "Lamp", "transport": "ha", "ha": {"device": "41", "key": "on"}, "icon": "bulb"}]})
        c = cmd("42", "x2") or {}
        check(st == 200 and c.get("icon") == "bulb", "commands-batch keeps the icon of a Home Assistant command",
              (st, r, c))

    if failed:
        print("[-] test_command_icons: %d failed (log %s)" % (failed, log))
        sys.exit(1)
    print("[+] test_command_icons passed")


if __name__ == "__main__":
    main()
