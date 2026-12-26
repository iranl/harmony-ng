#!/usr/bin/env python3
"""build/kernel6/rc.sh: without Harmony-NG (first 6.18 boot, factory reset, emergency boot) a Pro 2400
asks for an address on its Ethernet too (#758).

The branch runs in sh with udhcpc and ip stubbed on PATH, /sys/class/net in a temporary directory.
"""

from __future__ import annotations

import os
import pathlib
import subprocess
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
RC = REPO_DIR / "build" / "kernel6" / "rc.sh"


def no_ng_branch() -> str:
    text = RC.read_text()
    start = text.index("    # no Harmony-NG:")
    # the branch ends at the first fi of the outer if (column 0): its own lines are indented
    end = text.index("\nfi\n", start)
    return text[start:end]


class ProEthernetWithoutHarmonyNG(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.log = self.root / "calls"
        for cmd in ("udhcpc", "ip", "mkdir"):
            stub = self.bin / cmd
            stub.write_text(f'#!/bin/sh\necho "{cmd} $*" >> "{self.log}"\n')
            stub.chmod(0o755)
        (self.root / "net").mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def run_branch(self, skin: str, eth1: bool) -> list[str]:
        if eth1:
            (self.root / "net" / "eth1").mkdir()
        block = no_ng_branch().replace("/sys/class/net/", f"{self.root}/net/")
        script = (
            f"ROOTFS=1\nUSBDATA=0\nWIFI_DRV=\nRESCUE=0\nskin={skin}\nT='{self.root}/t'\n"
            '_dropbear_auth_flags() { echo "-s -g"; }\n'
            f"{block}\ntrue\n"
        )
        env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}")
        out = subprocess.run(["sh", "-c", script], capture_output=True, text=True, timeout=10, env=env)
        # wpa_supplicant and dropbear are not on this machine: their errors are expected
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertNotIn("syntax error", out.stderr)
        return self.log.read_text().splitlines() if self.log.exists() else []

    def test_pro_asks_on_ethernet_and_wifi(self):
        calls = self.run_branch("115", eth1=True)
        self.assertIn("udhcpc -b -i ath0 -p /var/run/udhcpc.ath0.pid -x hostname:HarmonyHub", calls)
        self.assertIn("ip link set eth1 up", calls)
        # the pid file network_manager.sh (start_udhcpc_eth) stops before it takes over eth1
        self.assertIn("udhcpc -b -i eth1 -p /var/run/udhcpc.eth1.pid -x hostname:HarmonyHub", calls)
        self.assertLess(calls.index("ip link set eth1 up"), calls.index(
            "udhcpc -b -i eth1 -p /var/run/udhcpc.eth1.pid -x hostname:HarmonyHub"))

    def test_pro_without_the_bridge_skips_ethernet(self):
        calls = self.run_branch("115", eth1=False)
        self.assertFalse([c for c in calls if "eth1" in c], calls)

    def test_other_hubs_ask_on_wifi_only(self):
        calls = self.run_branch("97", eth1=True)
        self.assertIn("udhcpc -b -i ath0 -p /var/run/udhcpc.ath0.pid -x hostname:HarmonyHub", calls)
        self.assertFalse([c for c in calls if "eth1" in c], calls)


if __name__ == "__main__":
    unittest.main()
