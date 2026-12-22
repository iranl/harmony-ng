#!/usr/bin/env python3
"""
A Bluetooth host's advertised identity through the Hub API: POST /api/device-save stores
btVendorId, btProductId (numbers 0 to 65535, or a string "0x...."/decimal) and btName (1 to 63
printable characters, outer spaces trimmed), refuses a value that cannot be used with 400 and
leaves the stored ones alone, and null or "" removes a field so the default applies again.
The config sanitizer drops an invalid value read from devices.json and keeps the valid ones;
hub_btstack then serves the host's identity from that file (bt_identity.c, its own test).
"""

import copy
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 9277
PORT_LOAD = 9278
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


DEV = {"id": "88", "name": "TV", "type": "BT", "bdaddr": "AA:BB:CC:DD:EE:88",
       "commands": [{"name": "Home", "keyCode": "HID:0C:0223"}]}


def find_dev(hub, dev_id="88"):
    st, r = hub.http_get("/api/devices")
    if not isinstance(r, dict):
        return None
    return next((d for d in r.get("devices", []) if str(d.get("id")) == dev_id), None)


def main():
    global failed
    try:
        with HubHarness(port=PORT) as hub:
            print("[-] saving and reading back")
            st, r = hub.http_post("/api/device-save", dict(DEV, btVendorId="0x000D", btProductId="0x5678",
                                                            btName="  Harmony TV  "))
            d = find_dev(hub)
            check(st == 200 and d and d.get("btVendorId") == 13 and d.get("btProductId") == 0x5678
                  and d.get("btName") == "Harmony TV",
                  "ids as 0x strings and a name with outer spaces: stored normalized", (st, r, d))
            st, r = hub.http_post("/api/device-save", {"id": "88", "btVendorId": 0x046D,
                                                       "btProductId": "4660"})
            d = find_dev(hub) or {}
            check(st == 200 and d.get("btVendorId") == 0x046D and d.get("btProductId") == 4660
                  and d.get("btName") == "Harmony TV",
                  "a number and a decimal string; a left-out field keeps its stored value", (st, r, d))

            print("[-] values that cannot be used: 400, nothing stored")
            bad_cases = [
                ("btVendorId", "0x10000", "above 0xFFFF"),
                ("btVendorId", "abc", "not hex"),
                ("btVendorId", -1, "negative"),
                ("btVendorId", 70000, "number above 65535"),
                ("btVendorId", 1.5, "fraction"),
                ("btVendorId", True, "boolean"),
                ("btProductId", "xyz", "bad product id"),
                ("btProductId", 0x10000, "product id above 0xFFFF"),
                ("btName", "   ", "spaces only"),
                ("btName", "a\nb", "control character"),
                ("btName", "x" * 64, "64 bytes"),
                ("btName", 12, "not a string"),
            ]
            for field, value, why in bad_cases:
                st, r = hub.http_post("/api/device-save", {"id": "88", field: value})
                d = find_dev(hub) or {}
                check(st == 400 and d.get("btVendorId") == 0x046D and d.get("btProductId") == 4660
                      and d.get("btName") == "Harmony TV",
                      "%s=%r (%s): 400 and the old identity kept" % (field, value, why), (st, r))

            print("[-] null or empty removes the field")
            st, r = hub.http_post("/api/device-save", {"id": "88", "btVendorId": None, "btProductId": "",
                                                       "btName": None})
            d = find_dev(hub) or {}
            check(st == 200 and "btVendorId" not in d and "btProductId" not in d and "btName" not in d
                  and d.get("bdaddr") == "AA:BB:CC:DD:EE:88",
                  "all three removed, the host settings kept", (st, r, d))
            st, r = hub.http_post("/api/device-save", {"id": "88", "btName": "x" * 63})
            d = find_dev(hub) or {}
            check(st == 200 and d.get("btName") == "x" * 63, "63 characters accepted", (st, r, d))

        print("[-] devices.json read back by the sanitizer")
        with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
            cfg = copy.deepcopy(json.load(f))
        cfg["devices"] += [
            {"id": "91", "name": "Good", "type": "BT", "bdaddr": "AA:BB:CC:DD:EE:91",
             "btVendorId": "0x000D", "btProductId": 4660, "btName": "  Good TV  ",
             "commands": [{"name": "Home", "keyCode": "HID:0C:0223"}]},
            {"id": "92", "name": "Bad", "type": "BT", "bdaddr": "AA:BB:CC:DD:EE:92",
             "btVendorId": "0x10000", "btProductId": 70000, "btName": "a\nb",
             "commands": [{"name": "Home", "keyCode": "HID:0C:0223"}]},
        ]
        with HubHarness(port=PORT_LOAD, extra_config_files={"devices.json": cfg}) as hub:
            good = find_dev(hub, "91") or {}
            bad = find_dev(hub, "92") or {}
            check(good.get("btVendorId") == 13 and good.get("btProductId") == 4660
                  and good.get("btName") == "Good TV",
                  "valid fields kept, the name trimmed", good)
            check("btVendorId" not in bad and "btProductId" not in bad and "btName" not in bad,
                  "invalid fields left out, so the Hub defaults apply", bad)
    except Exception as e:  # noqa: BLE001
        print("[-] FAIL: test_bt_identity_api: %s: %s" % (type(e).__name__, e))
        failed += 1

    if failed:
        print("[-] test_bt_identity_api: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] test_bt_identity_api: Bluetooth identity fields of devices")


if __name__ == "__main__":
    main()
