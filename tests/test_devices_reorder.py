#!/usr/bin/env python3
"""POST /api/devices-reorder (docs/API.md 3.2): the devices array is put in the order given,
which is the order the Hub pushes the devices to the remotes.

- a reorder succeeds and GET /api/devices (and devices.json) show the new order, including a
  hidden device, with ids given as strings and as numbers against stored ids of both kinds;
- a missing, non-array or empty "order", a duplicate id, and an id set that is not exactly
  the stored set (extra, missing or unknown id) are refused with 400 and change nothing;
- a "user" account is refused (403), an admin is not.
"""

import json
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 9671
HOST = "127.0.0.2"  # loopback for the kernel, not for http_auth
failed = 0

USERS = {
    "auth_enabled": True,
    "users": [
        {"username": "admin", "password": "secret123", "role": "admin"},
        {"username": "guest", "password": "guestpass", "role": "user"},
    ],
}


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def config_dir():
    d = tempfile.mkdtemp(prefix="devices_reorder_")
    for name in ("activities.json", "settings.json"):
        shutil.copy(os.path.join(SAMPLE_CONFIG, name), os.path.join(d, name))
    # Stored ids as a string, a number and a string again; the third device is hidden, so the
    # reorder must list it too.
    devices = {"devices": [
        {"id": "1", "name": "One", "type": "Television", "controlPort": 7, "commands": []},
        {"id": 2, "name": "Two", "type": "MediaPlayer", "controlPort": 7, "commands": []},
        {"id": "3", "name": "Three", "type": "Television", "controlPort": 7,
         "hideInDevicesTab": True, "hideOnRemote": True, "commands": []},
    ]}
    with open(os.path.join(d, "devices.json"), "w") as f:
        json.dump(devices, f)
    return d


def order_ids(hub, headers):
    st, r = hub.http_get("/api/devices", headers=headers)
    if st != 200 or not isinstance(r, dict):
        return None
    return [str(x.get("id")) for x in r.get("devices", [])]


def stored_order(hub):
    with open(os.path.join(hub.data_dir, "config", "devices.json")) as f:
        return [str(x.get("id")) for x in json.load(f)["devices"]]


def login(hub, user, pw):
    st, r = hub.http_post("/api/auth/token", {"username": user, "password": pw})
    return r.get("access_token") if st == 200 and isinstance(r, dict) else None


def main():
    cfg = config_dir()
    try:
        with HubHarness(port=PORT, host=HOST, config_dir=cfg,
                        extra_config_files={"users.json": USERS}) as hub:
            admin = login(hub, "admin", "secret123")
            guest = login(hub, "guest", "guestpass")
            check(admin and guest, "admin and user accounts log in", "%s %s" % (admin, guest))
            A = {"Authorization": "Bearer %s" % admin}
            G = {"Authorization": "Bearer %s" % guest}

            check(order_ids(hub, A) == ["1", "2", "3"], "initial order", order_ids(hub, A))

            # Move "Three" (hidden) to the front and "One" to the end, mixing number and string ids.
            st, r = hub.http_post("/api/devices-reorder", {"order": ["3", 2, "1"]}, headers=A)
            check(st == 200 and isinstance(r, dict) and r.get("ok") is True,
                  "reorder succeeds", "%s %s" % (st, r))
            check(order_ids(hub, A) == ["3", "2", "1"], "new order in GET /api/devices",
                  order_ids(hub, A))
            check(stored_order(hub) == ["3", "2", "1"], "new order in devices.json",
                  stored_order(hub))
            with open(os.path.join(hub.data_dir, "config", "devices.json")) as f:
                three = next(x for x in json.load(f)["devices"] if str(x.get("id")) == "3")
            check(three.get("hideInDevicesTab") is True and three.get("hideOnRemote") is True,
                  "hidden flags kept on the moved device", three)

            # Each bad body is a 400 with ok false, and nothing moves.
            for body, name in (
                    ({}, "order missing"),
                    ({"order": "3,2,1"}, "order not an array"),
                    ({"order": []}, "order empty"),
                    ({"order": ["3", "2", "1", "99"]}, "extra id"),
                    ({"order": ["3", "2"]}, "missing id"),
                    ({"order": ["3", "2", "2"]}, "duplicate id"),
                    ({"order": ["3", "2", "99"]}, "unknown id"),
                    ({"order": ["3", "2", None]}, "non-id entry")):
                st, r = hub.http_post("/api/devices-reorder", body, headers=A)
                check(st == 400 and isinstance(r, dict) and r.get("ok") is False
                      and isinstance(r.get("error"), str) and r.get("error"),
                      "400 on %s" % name, "%s %s" % (st, r))
            check(order_ids(hub, A) == ["3", "2", "1"], "order unchanged after the 400s",
                  order_ids(hub, A))

            # The user role is refused, as for device-save; the admin is not.
            st, r = hub.http_post("/api/devices-reorder", {"order": ["1", "2", "3"]}, headers=G)
            check(st == 403, "user account refused", "%s %s" % (st, r))
            check(order_ids(hub, A) == ["3", "2", "1"], "order unchanged after the user attempt",
                  order_ids(hub, A))
            st, r = hub.http_post("/api/devices-reorder", {"order": ["1", "2", "3"]}, headers=A)
            check(st == 200 and order_ids(hub, A) == ["1", "2", "3"],
                  "admin reorders back", "%s %s" % (st, order_ids(hub, A)))
    finally:
        shutil.rmtree(cfg, ignore_errors=True)

    if failed:
        print("[-] test_devices_reorder: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] test_devices_reorder: all checks passed")


if __name__ == "__main__":
    main()
