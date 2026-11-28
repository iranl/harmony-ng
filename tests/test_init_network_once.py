#!/usr/bin/env python3
"""init.sh runs the network boot sequence once per boot, not at each "init.sh restart".

"init.sh stop" leaves the network as it is (Wi-Fi, DHCP lease, the network monitor). A deploy
ends with "init.sh restart", and the start used to run "network_manager.sh boot" again on a Hub
that was on the network: it switched the USB port to host mode a second time (start_usb_eth.sh)
and set Wi-Fi up again. The block "# 5.2 Network Manager" of payload/scripts/init.sh runs with
sh in a sandbox (/data, /tmp and /var/run moved into a temporary root, network_manager.sh a stub
that records its argument). Checks:
- first start of the boot (no marker in /tmp): "boot", and the marker is written;
- a later start while the monitor recorded in /var/run/hub_net_monitor.pid runs: nothing;
- a later start with that monitor gone: "start_monitor" only, never "boot".
"""

from __future__ import annotations

import os
import pathlib
import re
import subprocess
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
INIT = REPO_DIR / "payload" / "scripts" / "init.sh"


def block() -> str:
    text = INIT.read_text()
    return text[text.index("# 5.2 Network Manager"):text.index("# 6. Unified Hub Daemon")]


class InitNetworkOnce(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        r = self.root = pathlib.Path(self.tmp.name)
        for d in ("data/harmony", "tmp", "var/run"):
            (r / d).mkdir(parents=True)
        self.calls = r / "calls"
        nm = r / "data" / "harmony" / "network_manager.sh"
        nm.write_text(f"#!/bin/sh\necho \"$1\" >> '{self.calls}'\n")
        nm.chmod(0o755)
        text = re.sub(r"(?<![\w/.-])/(data|tmp|var/run|proc)/", lambda m: f"{r}{m.group(0)}", block())
        self.script = r / "block.sh"
        # the block waits for nothing: "boot" runs in the background, so wait for it here
        self.script.write_text(f"LOG='{r}/init.log'\n{text}\nwait\n")
        (r / "proc").mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def run_block(self) -> list[str]:
        if self.calls.exists():
            self.calls.unlink()
        res = subprocess.run(["sh", str(self.script)], capture_output=True, text=True, timeout=30)
        self.assertEqual(res.returncode, 0, res.stderr)
        return self.calls.read_text().split() if self.calls.exists() else []

    def set_monitor(self, alive: bool):
        (self.root / "var" / "run" / "hub_net_monitor.pid").write_text("4242\n")
        proc = self.root / "proc" / "4242"
        if alive:
            proc.mkdir(exist_ok=True)
        elif proc.exists():
            proc.rmdir()

    def test_first_start_boots_the_network(self):
        self.assertEqual(self.run_block(), ["boot"])
        self.assertTrue((self.root / "tmp" / "harmony_network_booted").exists())

    def test_restart_with_monitor_running_leaves_the_network(self):
        self.run_block()
        self.set_monitor(alive=True)
        self.assertEqual(self.run_block(), [], "a restart set the network up again")
        self.assertIn("monitor running", (self.root / "init.log").read_text())

    def test_restart_without_monitor_starts_only_the_monitor(self):
        self.run_block()
        self.set_monitor(alive=False)
        self.assertEqual(self.run_block(), ["start_monitor"])
        (self.root / "var" / "run" / "hub_net_monitor.pid").unlink()
        self.assertEqual(self.run_block(), ["start_monitor"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
