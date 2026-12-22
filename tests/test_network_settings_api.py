#!/usr/bin/env python3
"""Network settings the Hub cannot use are refused before they are saved.

- POST /api/wifi-save and /api/wifi-test: a pass phrase outside 8 to 63 characters, or an SSID
  with a line break, gets 400 with the reason (wpa_supplicant would refuse the network block,
  or the line break would add lines to its file);
- POST /api/ethernet-save in static mode: an address outside the gateway's subnet, a netmask
  that is not a mask, a network or broadcast address, or a bad DNS entry gets 400 and
  ethernet.conf stays as it was; a working static setting and the dhcp mode are saved as before;
- usb_wifi_setup (Wi-Fi setup over USB): on by default in /api/network-status, stored as
  USB_WIFI_SETUP in ethernet.conf, kept when an Ethernet save leaves it out; the same for the
  USB Wi-Fi adapter switch (usb_wifi_adapter, off by default, USB_WIFI_ADAPTER);
- a new fixed address is tried before it is kept: the save leaves the previous settings in
  ethernet.conf.prev for network_manager.sh (test_network_manager_sh.py), another save during the
  trial gets 409, /api/network-status reports the trial, and a connection to the address is noted.

The daemon runs on a private mock root with --dry-run; nothing on the host is written (the
refused requests stop before any write).
"""

import os
import shutil
import socket
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, build_mock_lib  # noqa: E402

PORT = 9143


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)))
        if not cond:
            failures.append(name)

    def read(path):
        if not os.path.exists(path):
            return None
        with open(path) as f:
            return f.read()

    build_mock_lib()
    tmp = tempfile.mkdtemp(prefix="network_settings_")
    with HubHarness(port=PORT, env={"HARMONY_TEST_TMP_DIR": tmp}) as hub:
        conf = os.path.join(hub.data_dir, "ethernet.conf")
        prev = conf + ".prev"
        trial = os.path.join(tmp, "harmony_eth_trial")
        contact = os.path.join(tmp, "harmony_eth_contact")

        for path in ("/api/wifi-save", "/api/wifi-test"):
            st, r = hub.http_post(path, {"ssid": "Home", "password": "short"})
            check(st == 400 and "8 to 63" in str(r), path + ": pass phrase of 5 characters refused", (st, r))
            st, r = hub.http_post(path, {"ssid": "Home\nnetwork={", "password": "password123"})
            check(st == 400 and "line break" in str(r), path + ": SSID with a line break refused", (st, r))

        good = {"eth_mode": "static", "eth_ip": "192.168.1.50", "eth_netmask": "255.255.255.0",
                "eth_gateway": "192.168.1.1", "eth_dns": "192.168.1.1, 9.9.9.9"}
        st, r = hub.http_post("/api/ethernet-save", good)
        check(st == 200, "working static setting saved", (st, r))
        saved = open(conf).read() if os.path.exists(conf) else ""
        check('ETH_IP="192.168.1.50"' in saved, "ethernet.conf holds the static address", saved)

        bad_cases = [
            ("address outside the gateway's subnet", {"eth_ip": "192.168.10.50"}),
            ("netmask that is not a mask", {"eth_netmask": "255.0.255.0"}),
            ("broadcast address", {"eth_ip": "192.168.1.255"}),
            ("network address", {"eth_ip": "192.168.1.0"}),
            ("invalid address", {"eth_ip": "192.168.1.500"}),
            ("bad DNS entry", {"eth_dns": "192.168.1.1 dns.example"}),
        ]
        for name, change in bad_cases:
            body = dict(good, **change)
            st, r = hub.http_post("/api/ethernet-save", body)
            check(st == 400, "static " + name + " refused", (st, r))
        after = open(conf).read() if os.path.exists(conf) else ""
        check(after == saved, "ethernet.conf unchanged by the refused requests", after)

        st, r = hub.http_post("/api/ethernet-save", {"eth_mode": "dhcp", "eth_ip": "not-an-ip"})
        check(st == 200 and 'ETH_MODE="dhcp"' in open(conf).read(), "dhcp mode saved as before", (st, r))

        # a new fixed address leaves the previous settings beside it, for the trial
        check(not os.path.exists(prev), "dhcp mode drops the settings kept for an address never tried")
        before = read(conf)
        st, r = hub.http_post("/api/ethernet-save", good)
        check(st == 200 and r.get("trial_seconds") == 120, "a new address is announced as tried", (st, r))
        check(read(prev) == before, "the previous settings are kept", read(prev))
        st, r = hub.http_post("/api/ethernet-save", dict(good, eth_ip="192.168.1.51"))
        check(r.get("trial_seconds") == 120 and read(prev) == before,
              "a second address does not replace them with the first, never tried", read(prev))
        os.unlink(prev)  # what network_manager.sh does once the address is kept
        st, r = hub.http_post("/api/ethernet-save", dict(good, eth_ip="192.168.1.51", eth_dns="9.9.9.9", usb_wifi_setup=True))
        check(st == 200 and "trial_seconds" not in r and not os.path.exists(prev), "the stored address is not tried again", r)

        st, r = hub.http_get("/api/network-status")
        check("eth_trial" not in r, "no trial reported without one", r.get("eth_trial"))
        saved = read(conf)
        for state in ("trying 192.168.1.51 50", "reverting 192.168.1.51 no_answer"):
            with open(trial, "w") as f:
                f.write(state + "\n")
            st, r = hub.http_post("/api/ethernet-save", good)
            check(st == 409 and read(conf) == saved and not os.path.exists(prev), state + ": another save refused", (st, r))
            st, r = hub.http_get("/api/network-status")
            check(r.get("eth_trial") == {"state": "trying", "ip": "192.168.1.51"}, state + ": reported", r.get("eth_trial"))
        check(not os.path.exists(contact), "a connection to another address is no contact")
        with open(trial, "w") as f:
            f.write("trying 127.0.0.1 50\n")
        hub.http_get("/api/network-status")
        check(not os.path.exists(contact), "a connection from the Hub itself is no contact")
        with open(trial, "w") as f:
            f.write("trying 127.0.0.2 50\n")
        socket.create_connection(("127.0.0.2", PORT), timeout=5).close()
        for _ in range(50):
            if os.path.exists(contact):
                break
            time.sleep(0.1)
        check(os.path.exists(contact), "a connection to the address on trial is noted")
        with open(trial, "w") as f:
            f.write("reverted 192.168.1.51 in_use\n")
        st, r = hub.http_get("/api/network-status")
        check(r.get("eth_trial") == {"state": "reverted", "ip": "192.168.1.51", "reason": "in_use"},
              "an address given up is reported with the reason", r.get("eth_trial"))
        st, r = hub.http_post("/api/ethernet-save", {"eth_mode": "dhcp"})
        check(st == 200 and not os.path.exists(trial), "the next save clears it", (st, r))

        # Wi-Fi setup over USB switch: stored in ethernet.conf, kept when a save leaves it out
        st, r = hub.http_get("/api/network-status")
        check(st == 200 and r.get("config", {}).get("usb_wifi_setup") is True, "usb_wifi_setup on by default", r.get("config") if isinstance(r, dict) else r)
        st, r = hub.http_post("/api/ethernet-save", {"eth_mode": "dhcp", "usb_wifi_setup": False})
        check(st == 200 and "USB_WIFI_SETUP=0\n" in open(conf).read(), "usb_wifi_setup false stored", open(conf).read())
        st, r = hub.http_post("/api/ethernet-save", {"eth_mode": "dhcp", "eth_enabled": True})
        check("USB_WIFI_SETUP=0\n" in open(conf).read(), "an Ethernet save without usb_wifi_setup keeps it off", open(conf).read())
        st, r = hub.http_get("/api/network-status")
        check(r.get("config", {}).get("usb_wifi_setup") is False, "network-status reports it off", r.get("config"))
        st, r = hub.http_post("/api/ethernet-save", {"eth_mode": "dhcp", "usb_wifi_setup": True})
        check("USB_WIFI_SETUP=1\n" in open(conf).read(), "usb_wifi_setup back on", open(conf).read())

        # USB Wi-Fi adapter switch (Linux 6.18 system): off by default, can be turned on and off,
        # kept when a save leaves it out
        st, r = hub.http_get("/api/network-status")
        check(r.get("config", {}).get("usb_wifi_adapter") is False and r.get("wifi_usb_adapter") is False,
              "usb_wifi_adapter off by default, no adapter in use", r)
        st, r = hub.http_post("/api/ethernet-save", {"eth_mode": "dhcp", "usb_wifi_adapter": True})
        check(st == 200 and "USB_WIFI_ADAPTER=1\n" in open(conf).read(), "usb_wifi_adapter turned on", open(conf).read())
        st, r = hub.http_post("/api/ethernet-save", {"eth_mode": "dhcp"})
        check("USB_WIFI_ADAPTER=1\n" in open(conf).read(), "a save without usb_wifi_adapter keeps it on", open(conf).read())
        st, r = hub.http_get("/api/network-status")
        check(r.get("config", {}).get("usb_wifi_adapter") is True, "network-status reports it on", r.get("config"))
        st, r = hub.http_post("/api/ethernet-save", {"eth_mode": "dhcp", "usb_wifi_adapter": 0})
        check("USB_WIFI_ADAPTER=1" not in open(conf).read(), "usb_wifi_adapter turned off", open(conf).read())

        for bad_cc in ("us", "USA", "1A", "D\n", "X"):
            st, r = hub.http_post("/api/wifi-country", {"country": bad_cc})
            check(st == 400, "invalid wifi country %r refused" % (bad_cc,), (st, r))
        for path in ("/api/wifi-save", "/api/wifi-test"):
            st, r = hub.http_post(path, {"ssid": "Home", "password": "password123", "country": "bad"})
            check(st == 400, path + ": invalid wifi country refused", (st, r))

    shutil.rmtree(tmp, ignore_errors=True)
    if failures:
        print("network settings API: %d FAILED" % len(failures))
        return 1
    print("all network settings API checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
