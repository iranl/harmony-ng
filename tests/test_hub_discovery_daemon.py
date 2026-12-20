#!/usr/bin/env python3
"""
tools/hub_discovery.py against the real responders of hub_daemon_test (loopback only, see
test_no_lan_responders.py): the mDNS answer to its legacy unicast query is read as a Harmony-NG Hub
with the daemon's name and version, and the SSDP reply of the Logitech shim is taken for the
Harmony Hub's device type. (In the container the A record is not the loopback address the SSDP reply
comes from, so the merge of both answers is checked by test_hub_discovery.py.)
"""

import os
import pathlib
import re
import socket
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import hub_discovery as hd  # noqa: E402
from hub_harness import HubHarness  # noqa: E402
from test_mdns import mfg_blob, UNIT_ID  # noqa: E402
from test_ssdp import settings  # noqa: E402

PORT = 8993
MDNS_PORT = 5356
LEGACY_PORT = 18093
SSDP_PORT = 11903
# the version the daemon advertises (TXT ver)
VERSION = re.search(r'#define HARMONY_VERSION "([^"]+)"', (pathlib.Path(__file__).resolve().parent.parent / "payload"
                                                              / "source" / "harmony_version.h").read_text())[1]
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def discover_ng():
    """The Hubs the responder's answer names, once it answers (probing and announcing take ~2 s)"""
    for _ in range(20):
        found = hd.discover(0.5, mdns_to=("127.0.0.1", MDNS_PORT), ssdp_to=None, sources=[None])
        if found:
            return found
        time.sleep(0.25)
    return []


def ssdp_reply():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(2.0)
    try:
        s.sendto(hd.ssdp_search(), ("127.0.0.1", SSDP_PORT))
        return s.recvfrom(4096)[0]
    except socket.timeout:
        return b""
    finally:
        s.close()


def main():
    import tempfile
    with tempfile.NamedTemporaryFile(prefix="mfg_", suffix=".bin", delete=False) as f:
        f.write(mfg_blob(UNIT_ID))
        mfg_path = f.name
    args = ["--mfg-file", mfg_path, "--mdns-port", str(MDNS_PORT), "--legacy-port", str(LEGACY_PORT),
            "--ssdp-port", str(SSDP_PORT)]
    try:
        print("[-] hub_discovery against the daemon's mDNS and SSDP responders")
        with HubHarness(port=PORT, args=args, extra_config_files={"settings.json": settings(True)}):
            found = discover_ng()
            check(len(found) == 1, "one Hub found", str(found))
            ng = found[0] if found else hd.FoundHub("", "", "")
            check(ng.kind == hd.NG and ng.name == "Test Hub", "a Harmony-NG Hub named by its TXT name", str(ng))
            check(ng.version == VERSION, "its version is the daemon's", f"{ng} {VERSION}")
            check(socket.inet_aton(ng.address) is not None and UNIT_ID not in repr(ng), "an IPv4 address, no unit id")
            check(hd.is_harmony_ssdp(ssdp_reply()), "the shim's SSDP reply is the Harmony Hub's device type")
    finally:
        os.unlink(mfg_path)
    if failed:
        print("[!] %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] hub_discovery against the daemon: all checks passed")


if __name__ == "__main__":
    main()
