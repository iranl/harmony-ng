#!/usr/bin/env python3
"""
POST /api/rf-mapping-copy (docs/API.md): copy one slot's button mappings, its remote settings, or
both, to another slot.
- copyMappings (default on) copies the map; to a slot without a screen (targetHasScreen false, or a
  version file that names a screenless model) the screen-only parts go: screen_buttons, favourites
  and their switches, the gesture keys, the activity icons and the device pages
- copySettings copies remote_slot<from>_config.json with the target's slot number; a screenless
  target takes no settings: settings alone to it are refused (400), nothing written, no pending push
- nothing selected is a 400
The daemon runs with --dry-run on a private mock root (port 9248).
"""

import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

PORT = 9248
failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + detail))
    if not cond:
        failures.append(name)


MAP = {
    "activities": {
        "10": {
            "VolumeUp": {"type": "command", "action": "device_cmd", "deviceId": "1", "command": "VolumeUp"},
            "Tap": {"type": "command", "action": "device_cmd", "deviceId": "1", "command": "Mute"},
            "screen_buttons": [{"label": "Netflix", "deviceId": "1", "command": "Netflix"}],
            "favorites": [{"label": "Fav", "deviceId": "1", "command": "Play"}],
            "favoritesEnabled": True,
            "numpadDisabled": True,
        }
    },
    "devices": {"1": {"Play": {"type": "command", "action": "device_cmd", "deviceId": "1", "command": "Play"}}},
}
SETTINGS = {"brightness": 4, "fontSize": "large", "numpadEnabled": False, "slot": 1}


def read(hub, name):
    p = os.path.join(hub.data_dir, name)
    if not os.path.exists(p):
        return None
    with open(p) as f:
        return json.load(f)


def reset(hub):
    for n in ("remote_slot2_map.json", "remote_slot2_config.json", "rf_sync_pending.flag",
              "rf_sync_pending_details.json"):
        p = os.path.join(hub.data_dir, n)
        if os.path.exists(p):
            os.remove(p)


def main():
    files = {"remote_slot1_map.json": json.dumps(MAP), "remote_slot1_config.json": json.dumps(SETTINGS)}
    with HubHarness(port=PORT, extra_data_files=files) as hub:
        st, r = hub.http_post("/api/rf-mapping-copy", {"from": 1, "to": 2, "copyMappings": False,
                                                       "copySettings": False})
        check(st == 400, "nothing selected: 400", str((st, r)))

        reset(hub)
        st, r = hub.http_post("/api/rf-mapping-copy", {"from": 1, "to": 2, "copyMappings": True,
                                                       "copySettings": True, "targetHasScreen": True})
        body = json.loads(r) if isinstance(r, (str, bytes)) else r
        m2, c2 = read(hub, "remote_slot2_map.json"), read(hub, "remote_slot2_config.json")
        check(st == 200 and body.get("copiedMappings") and body.get("copiedSettings")
              and not body.get("sanitizedForScreenless"), "both to a screen remote: 200, both copied", str(body))
        check(m2 == MAP, "the map copied whole", str(m2))
        check(c2 is not None and c2.get("slot") == 2 and c2.get("fontSize") == "large"
              and c2.get("numpadEnabled") is False, "the settings copied with slot 2", str(c2))
        check(os.path.exists(os.path.join(hub.data_dir, "rf_sync_pending.flag")), "slot 2 waits for a push")

        reset(hub)
        st, r = hub.http_post("/api/rf-mapping-copy", {"from": 1, "to": 2, "copyMappings": True,
                                                       "copySettings": True, "targetHasScreen": False})
        body = json.loads(r) if isinstance(r, (str, bytes)) else r
        m2, c2 = read(hub, "remote_slot2_map.json"), read(hub, "remote_slot2_config.json")
        a = (m2 or {}).get("activities", {}).get("10", {})
        check(st == 200 and body.get("copiedMappings") and not body.get("copiedSettings")
              and body.get("sanitizedForScreenless"), "both to a screenless remote: the map only", str(body))
        check("VolumeUp" in a and not any(k in a for k in ("screen_buttons", "favorites", "favoritesEnabled", "Tap"))
              and "devices" not in (m2 or {}), "its screen-only parts removed, the hard keys kept", str(m2))
        check(c2 is None, "no settings written for a screenless remote")

        reset(hub)
        st, r = hub.http_post("/api/rf-mapping-copy", {"from": 1, "to": 2, "copyMappings": False,
                                                       "copySettings": True, "targetHasScreen": False})
        check(st == 400, "settings alone to a screenless remote: 400", str((st, r)))
        check(read(hub, "remote_slot2_config.json") is None and read(hub, "remote_slot2_map.json") is None
              and not os.path.exists(os.path.join(hub.data_dir, "rf_sync_pending.flag")),
              "nothing written, no pending push")

    if failures:
        print("[-] test_rf_mapping_copy: %d FAILED" % len(failures))
        sys.exit(1)
    print("[+] test_rf_mapping_copy: all checks passed")


if __name__ == "__main__":
    main()
