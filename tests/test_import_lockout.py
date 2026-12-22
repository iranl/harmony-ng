#!/usr/bin/env python3
"""
POST /import must not lock the owner out of the Hub (docs/API.md 9.2):
- accounts that turn authentication on without an admin who can sign in are refused, nothing
  written; that includes the {"users": []} a Hub without accounts exported before it said that
  authentication is off (what it exports now is imported)
- a bundle's Wi-Fi and Ethernet settings are left out unless the request has restore_network
- a bundle with Bluetooth keys that are not base64 is refused, nothing written
Clients bind to 127.0.0.2 (not trusted as loopback). Port 9205, private mock roots.
"""

import base64
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

PORT = 9205
HOST = "127.0.0.2"
WIFI_CONF = "/etc/wpa_supplicant.conf"  # not redirected by the mock library
failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + detail))
    if not cond:
        failures.append(name)


def basic(user, pw):
    return {"Authorization": "Basic " + base64.b64encode(("%s:%s" % (user, pw)).encode()).decode()}


def read(path):
    if not os.path.exists(path):
        return None
    with open(path, "rb") as f:
        return f.read()


def run_accounts():
    print("[-] accounts nobody could sign in with")
    admin = {"username": "owner", "password": "pw-owner", "role": "admin"}
    with HubHarness(port=PORT, host=HOST) as hub:
        users_json = os.path.join(hub.data_dir, "config", "users.json")
        hub_id = os.path.join(hub.data_dir, "hub_id")
        before = (read(users_json), read(hub_id))
        st, exported = hub.http_get("/export/users")
        check(st == 200, "a Hub without accounts exports its users", str(st))
        for name, users in (
                ("what a Hub without accounts exported before", {"users": []}),
                ("no list of accounts", {}),
                ("accounts that are not a list", {"users": {"owner": admin}}),
                ("only operators", {"auth_enabled": True, "users": [dict(admin, role="user")]}),
                ("an admin without a password", {"users": [{"username": "owner", "role": "admin"}]}),
                ("an admin after the 16 accounts the Hub reads",
                 {"users": [dict(admin, username="op%d" % i, role="user") for i in range(16)] + [admin]})):
            for target, payload in (("users", users), ("bundle", {"hub_id": "changed", "users": users})):
                st, r = hub.http_post("/import", {"target": target, "payload": payload})
                check(st == 400 and "admin account" in str(r), "%s refused (%s)" % (name, target), "%s %s" % (st, r))
        check((read(users_json), read(hub_id)) == before, "the refused imports wrote nothing")
        check(hub.http_get("/api/settings")[0] == 200, "the Hub is still open to its owner")

        st, r = hub.http_post("/import", {"target": "users", "payload": exported})
        check(st == 200 and hub.http_get("/api/settings")[0] == 200, "what a Hub without accounts exports is imported", "%s %s" % (st, r))
        st, r = hub.http_post("/import", {"target": "users", "payload": {"users": [admin]}})
        check(st == 200 and hub.http_get("/api/settings")[0] == 401
              and hub.http_get("/api/settings", headers=basic("owner", "pw-owner"))[0] == 200,
              "an admin with a password is imported and signs in", "%s %s" % (st, r))


def run_bundle():
    print("[-] network settings and Bluetooth keys of a bundle")
    eth = b"ETH_ENABLED=1\n"
    with HubHarness(port=PORT, host=HOST, extra_data_files={"ethernet.conf": eth.decode()}) as hub:
        eth_conf = os.path.join(hub.data_dir, "ethernet.conf")
        hub_id = os.path.join(hub.data_dir, "hub_id")
        keys = os.path.join(hub.data_dir, "btstack_keys.tlv")

        # the Wi-Fi file is a real path of this machine: sent as it is, told apart by its inode
        def wifi_inode():
            return os.stat(WIFI_CONF).st_ino if os.path.exists(WIFI_CONF) else None
        inode = wifi_inode()
        try:
            wifi = (read(WIFI_CONF) or b"").decode()
        except OSError:
            wifi = ""
        bundle = {"network": "ETH_ENABLED=0\n", "wifi": wifi, "hub_id": "restored-1",
                  "btstack_keys": base64.b64encode(b"link keys").decode()}
        for name, extra in (("without restore_network", {}), ("with restore_network false", {"restore_network": False})):
            st, r = hub.http_post("/import", dict(extra, target="bundle", payload=bundle))
            check(st == 200 and read(eth_conf) == eth and wifi_inode() == inode, "%s the network stays" % name, "%s %s" % (st, r))
        check(read(hub_id) == b"restored-1" and read(keys) == b"link keys", "the rest of the bundle is restored")

        st, r = hub.http_post("/import", {"target": "bundle", "restore_network": True,
                                          "payload": {"network": "ETH_ENABLED=0\n"}})
        check(st == 200 and read(eth_conf) == b"ETH_ENABLED=0\n", "restore_network restores the Ethernet settings", "%s %s" % (st, r))

        st, r = hub.http_post("/import", {"target": "bundle", "payload": {"hub_id": "changed", "btstack_keys": "not*base64"}})
        check(st == 400 and "btstack_keys" in str(r), "Bluetooth keys that are not base64 refused", "%s %s" % (st, r))
        check(read(hub_id) == b"restored-1" and read(keys) == b"link keys", "the refused bundle wrote nothing")


def main():
    run_accounts()
    run_bundle()
    if failures:
        print("[!] %d failure(s): %s" % (len(failures), ", ".join(failures)))
        return 1
    print("[+] test_import_lockout: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
