#!/usr/bin/env python3
"""The device order of a remote and of an activity on it, "deviceOrder" in a slot map
(docs/API.md 7.6), on the daemon's side:

- POST /api/rf-mapping-save stores both lists and GET /api/rf-mapping gives them back as saved;
- a device that only a "deviceOrder" names can still be deleted (3.3), while a key binding of
  the same map still keeps a device (so the slot's map counts in this run);
- POST /api/rf-mapping-copy to a slot with a screen keeps both lists; to one without a screen it
  drops them with the other screen-only keys.

The daemon runs with --dry-run on a private mock root. hub_rf is not running (its status port is
closed), so slot 1 counts through its version file, which names a remote.
"""

import json
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 9673
RF_PORT = 9674  # nothing listens: hub_rf "down"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def config_dir():
    d = tempfile.mkdtemp(prefix="remote_device_order_")
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    devices = {"devices": [
        {"id": "1", "name": "One", "type": "Television", "commands": []},
        {"id": "2", "name": "Two", "type": "MediaPlayer", "commands": []},
        {"id": "3", "name": "Three", "type": "MediaPlayer", "commands": []},
    ]}
    activities = {"activities": [
        {"id": "10", "name": "Watch", "type": "Custom", "order": 1, "deviceIds": ["1", "2"],
         "startSequence": [], "stopSequence": []},
    ]}
    with open(os.path.join(d, "devices.json"), "w") as f:
        json.dump(devices, f)
    with open(os.path.join(d, "activities.json"), "w") as f:
        json.dump(activities, f)
    return d


MAP = {
    "deviceOrder": ["3", "2", 1],
    "activities": {
        "10": {
            "deviceOrder": ["2", "3", "1"],
            "VolumeUp": {"action": "device_cmd", "deviceId": "1", "command": "VolumeUp"},
        },
    },
    "devices": {},
    "layers": {},
}


def get_map(hub, slot):
    st, r = hub.http_get("/api/rf-mapping?slot=%d" % slot)
    return r if st == 200 and isinstance(r, dict) else None


def main():
    cfg = config_dir()
    try:
        with HubHarness(port=PORT, config_dir=cfg, env={"HARMONY_TEST_RF_PORT": str(RF_PORT)},
                        extra_data_files={"remote_slot1_version.json": {
                            "slot": 1, "version": "4.0.1", "remote_id": "20141001120000-000002"}}) as hub:
            st, r = hub.http_post("/api/rf-mapping-save?slot=1", MAP)
            check(st == 200 and isinstance(r, dict) and r.get("ok") is True, "map with deviceOrder saved",
                  "%s %s" % (st, r))
            m = get_map(hub, 1) or {}
            check(m.get("deviceOrder") == ["3", "2", 1], "the remote's deviceOrder read back as saved",
                  m.get("deviceOrder"))
            check(m.get("activities", {}).get("10", {}).get("deviceOrder") == ["2", "3", "1"],
                  "the activity's deviceOrder read back as saved", m.get("activities"))

            # Device 1 has a key binding in the map: still refused, so slot 1's map counts here.
            st, r = hub.http_post("/api/device-delete", {"deviceId": "1"})
            check(st == 409, "a device a key binding names is still refused (the map counts)", "%s %s" % (st, r))
            # Device 3 is named only by both deviceOrder lists: deleted.
            st, r = hub.http_post("/api/device-delete", {"deviceId": "3"})
            check(st == 200 and isinstance(r, dict) and r.get("ok") is True,
                  "a device only a deviceOrder names is deleted", "%s %s" % (st, r))

            st, r = hub.http_post("/api/rf-mapping-copy", {"from": 1, "to": 2, "copyMappings": True,
                                                           "copySettings": False, "targetHasScreen": True})
            m2 = get_map(hub, 2) or {}
            check(st == 200 and m2.get("deviceOrder") == ["3", "2", 1]
                  and m2.get("activities", {}).get("10", {}).get("deviceOrder") == ["2", "3", "1"],
                  "copy to a slot with a screen keeps both lists", "%s %s" % (st, m2))
            st, r = hub.http_post("/api/rf-mapping-copy", {"from": 1, "to": 3, "copyMappings": True,
                                                           "copySettings": False, "targetHasScreen": False})
            m3 = get_map(hub, 3) or {}
            act3 = m3.get("activities", {}).get("10", {})
            check(st == 200 and "deviceOrder" not in m3 and "deviceOrder" not in act3 and "VolumeUp" in act3,
                  "copy to a slot without a screen drops both lists, keeps the keys", "%s %s" % (st, m3))
    finally:
        shutil.rmtree(cfg, ignore_errors=True)

    if failed:
        print("[-] test_remote_map_device_order: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] test_remote_map_device_order: all checks passed")


if __name__ == "__main__":
    main()
