#!/usr/bin/env python3
"""
More than one Bluetooth adapter through the Hub API (docs/API.md 6.10):
- GET /api/bt/adapters without bt_adapters.json: one adapter, "default", every role on it
- POST /api/bt/adapters refuses what bt_adapters.json may not hold (400) and saves the rest
  normalized (addresses in upper case, every role named); GET then shows two adapters
- a device's "btAdapter": saved, refused when it is not a configured adapter's id (400), removed
  with null;
  "repair": true when a device with a host moves to another adapter (a link key belongs to one
  adapter's address), not when the adapter stays the same or the device has no host
- POST /api/bt/adapters is admin only (403 for a user account)
"""

import base64
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

PORT = 9291
PORT_AUTH = 9292
HOST = "AA:BB:CC:DD:EE:91"  # test address, not a real device
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


DEV = {"id": "91", "name": "PC", "type": "BT", "bdaddr": HOST,
       "commands": [{"name": "Home", "keyCode": "HID:0C:0223"}]}
DEV_NO_HOST = {"id": "92", "name": "Spare", "type": "BT",
               "commands": [{"name": "Home", "keyCode": "HID:0C:0223"}]}
TWO = {"adapters": [{"id": "default", "hci": "hci0", "label": "Internal"},
                    {"id": "usb1", "addr": "00:1b:dc:00:00:91", "label": "CSR dongle"}],
       "roles": {"hid_host": "usb1", "page": "usb1"}}


def find_dev(hub, dev_id):
    st, r = hub.http_get("/api/devices")
    if not isinstance(r, dict):
        return None
    return next((d for d in r.get("devices", []) if str(d.get("id")) == dev_id), None)


def adapter(r, ad_id):
    return next((a for a in (r.get("adapters") or []) if a.get("id") == ad_id), None) if isinstance(r, dict) else None


def main():
    try:
        with HubHarness(port=PORT) as hub:
            print("[-] no bt_adapters.json")
            st, r = hub.http_get("/api/bt/adapters")
            check(st == 200 and r.get("ok") is True and r.get("multi") is False and r.get("configured") is False,
                  "200, one adapter, no file", (st, r))
            d = adapter(r, "default")
            check(d is not None and len(r.get("adapters", [])) == 1 and set(d.get("roles", [])) ==
                  {"ble_remote", "hid_host", "page", "adv"}, "default has every role", r)
            check(r.get("roles") == {"ble_remote": "default", "hid_host": "default", "page": "default", "adv": "default"},
                  "roles: all default", r.get("roles"))
            check(isinstance(r.get("present"), list), "present: the hciN of the kernel (a list)", r.get("present"))

            print("[-] what bt_adapters.json may not hold")
            bad = [
                ({"adapters": [{"id": "usb1", "hci": 1}]}, "no default adapter"),
                ({"adapters": [{"id": "default"}, {"id": "Usb 1", "hci": 1}]}, "an id with a capital and a space"),
                ({"adapters": [{"id": "default"}, {"id": "usb1", "addr": "00:11"}]}, "a short address"),
                ({"adapters": [{"id": "default"}], "roles": {"page": "usb9"}}, "a role on an adapter not listed"),
                ({"adapters": [{"id": "default"}], "roles": {"wake": "default"}}, "a role that does not exist"),
                ({"adapters": [{"id": "default"}, {"id": "default", "hci": 1}]}, "an id twice"),
            ]
            for body, what in bad:
                st, r = hub.http_post("/api/bt/adapters", body)
                check(st == 400 and isinstance(r, dict) and r.get("error"), "%s: 400 with the reason" % what, (st, r))
            st, r = hub.http_post("/api/bt/adapters", None, raw=b"[1, 2]")
            check(st == 400, "not an object: 400", (st, r))
            check(not os.path.exists(os.path.join(hub.data_dir, "config", "bt_adapters.json")), "nothing was written")

            print("[-] a default adapter without addr and hci")
            st, r = hub.http_post("/api/bt/adapters", {"adapters": [{"id": "default"}, {"id": "usb1", "hci": "hci1"}]})
            path = os.path.join(hub.data_dir, "config", "bt_adapters.json")
            saved = json.load(open(path)) if os.path.exists(path) else {}
            check(st == 200 and saved.get("adapters", [{}])[0] == {"id": "default"},
                  "saved without an hci (it takes the UART controller, not hci0)", (st, saved))
            st, r = hub.http_get("/api/bt/adapters")
            check(st == 200 and "hci" not in (adapter(r, "default") or {"hci": 1}), "GET: no hci for it either", r)

            print("[-] two adapters")
            st, r = hub.http_post("/api/bt/adapters", TWO)
            check(st == 200 and r.get("ok") is True, "saved", (st, r))
            path = os.path.join(hub.data_dir, "config", "bt_adapters.json")
            saved = json.load(open(path)) if os.path.exists(path) else {}
            usb = next((a for a in saved.get("adapters", []) if a.get("id") == "usb1"), {})
            check(usb.get("addr") == "00:1B:DC:00:00:91" and usb.get("label") == "CSR dongle",
                  "the file holds the address in upper case and the label", saved)
            check(saved.get("roles") == {"ble_remote": "default", "hid_host": "usb1", "page": "usb1", "adv": "default"},
                  "every role named in the file", saved.get("roles"))
            st, r = hub.http_get("/api/bt/adapters")
            u = adapter(r, "usb1")
            check(st == 200 and r.get("multi") is True and r.get("configured") is True and u is not None,
                  "GET: two adapters", (st, r))
            check(u and set(u.get("roles", [])) == {"hid_host", "page"} and u.get("running") is False,
                  "usb1: hid_host and page, its hub_btstack not running", u)
            check(set(adapter(r, "default").get("roles", [])) == {"ble_remote", "adv"}, "default keeps the others", r)

            print("[-] a device's btAdapter")
            st, r = hub.http_post("/api/device-save", DEV)
            st2, r2 = hub.http_post("/api/device-save", DEV_NO_HOST)
            check(st == 200 and st2 == 200, "two Bluetooth devices saved", (st, r, st2, r2))
            st, r = hub.http_post("/api/device-save", {"id": "91", "btAdapter": "usb1"})
            check(st == 200 and "repair" not in r and (find_dev(hub, "91") or {}).get("btAdapter") == "usb1",
                  "usb1, the adapter of its role already: stored, no repair", (st, r, find_dev(hub, "91")))
            st, r = hub.http_post("/api/device-save", {"id": "91", "btAdapter": "default"})
            check(st == 200 and r.get("repair") is True and (find_dev(hub, "91") or {}).get("btAdapter") == "default",
                  "to default: its host has to pair again (repair)", (st, r))
            st, r = hub.http_post("/api/device-save", {"id": "91", "name": "PC 2"})
            check(st == 200 and "repair" not in r and (find_dev(hub, "91") or {}).get("btAdapter") == "default",
                  "a save without the field keeps it", (st, r, find_dev(hub, "91")))
            for value in ("USB1", "usb 1", "toolongid", 5, "usb2"):
                st, r = hub.http_post("/api/device-save", {"id": "91", "btAdapter": value})
                check(st == 400, "%r: 400" % (value,), (st, r))
            check((find_dev(hub, "91") or {}).get("btAdapter") == "default", "and the stored one stays")
            st, r = hub.http_post("/api/device-save", {"id": "91", "btAdapter": None})
            check(st == 200 and r.get("repair") is True and "btAdapter" not in (find_dev(hub, "91") or {}),
                  "null: back to the role's adapter (usb1), repair", (st, r, find_dev(hub, "91")))
            st, r = hub.http_post("/api/device-save", {"id": "92", "btAdapter": "default"})
            check(st == 200 and "repair" not in r and (find_dev(hub, "92") or {}).get("btAdapter") == "default",
                  "a device without a host: stored, nothing to pair again", (st, r))
    except Exception as e:  # noqa: BLE001
        check(False, "harness", repr(e))

    print("[-] accounts")
    users = {"auth_enabled": True, "users": [{"username": "admin", "password": "adminpw1", "role": "admin"},
                                             {"username": "viewer", "password": "viewerpw", "role": "user"}]}
    try:
        # not 127.0.0.1: a request from there may pass without an account
        with HubHarness(port=PORT_AUTH, host="127.0.0.2", extra_config_files={"users.json": users}) as hub:
            def auth(user, pw):
                return {"Authorization": "Basic " + base64.b64encode(("%s:%s" % (user, pw)).encode()).decode()}
            st, r = hub.http_post("/api/bt/adapters", TWO, headers=auth("viewer", "viewerpw"))
            check(st == 403, "a user account: 403", (st, r))
            st, r = hub.http_post("/api/bt/adapters", TWO, headers=auth("admin", "adminpw1"))
            check(st == 200, "an admin: 200", (st, r))
    except Exception as e:  # noqa: BLE001
        check(False, "harness (accounts)", repr(e))

    if failed:
        print("[!] test_bt_adapters_api: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] test_bt_adapters_api: adapters saved and listed, a device's adapter stored")


if __name__ == "__main__":
    main()
