#!/usr/bin/env python3
"""init.sh runs the network boot sequence once per boot, not at each "init.sh restart".

"init.sh stop" leaves the network as it is (Wi-Fi, DHCP lease, the network monitor). A deploy
ends with "init.sh restart", and the start used to run "network_manager.sh boot" again on a Hub
that was on the network: it switched the USB port to host mode a second time (start_usb_eth.sh)
and set Wi-Fi up again. The block "# 5.2 Network Manager" of payload/scripts/init.sh runs with
sh in a sandbox (/data, /tmp, /var/run and /proc moved into a temporary root, network_manager.sh a
stub that records its argument). Checks:
- first start of the boot (no marker in /tmp): "boot", and the marker holds the PID of that boot;
- a later start: "start_monitor" only, never "boot", also with the old monitor still running
  (it holds the network scripts of before a deploy or an update in memory: start_monitor replaces
  it with one from the installed files);
- a later start while the boot of this boot still runs (its PID alive, a network_manager.sh
  command line): nothing, that boot starts the monitor at its end; a PID reused by another
  process does not count.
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

    def set_boot_pid(self, pid: int, cmdline: str | None):
        """The marker names PID pid; cmdline None: no such process"""
        (self.root / "tmp" / "harmony_network_booted").write_text(f"{pid}\n")
        proc = self.root / "proc" / str(pid)
        if cmdline is None:
            if proc.exists():
                (proc / "cmdline").unlink(missing_ok=True)
                proc.rmdir()
            return
        proc.mkdir(exist_ok=True)
        (proc / "cmdline").write_bytes(cmdline.encode().replace(b" ", b"\0") + b"\0")

    def test_first_start_boots_the_network(self):
        self.assertEqual(self.run_block(), ["boot"])
        marker = (self.root / "tmp" / "harmony_network_booted").read_text().strip()
        self.assertTrue(marker.isdigit(), f"the marker does not hold the boot's PID: {marker!r}")

    def test_restart_with_monitor_running_starts_a_new_monitor(self):
        self.run_block()
        (self.root / "var" / "run" / "hub_net_monitor.pid").write_text("4242\n")
        (self.root / "proc" / "4242").mkdir()
        self.assertEqual(self.run_block(), ["start_monitor"],
                         "the old monitor (old network scripts in memory) was kept, or the network set up again")
        self.assertIn("starting its monitor again", (self.root / "init.log").read_text())

    def test_restart_without_monitor_starts_only_the_monitor(self):
        self.run_block()
        self.assertEqual(self.run_block(), ["start_monitor"])
        # the empty marker of an earlier build of this change
        (self.root / "tmp" / "harmony_network_booted").write_text("")
        self.assertEqual(self.run_block(), ["start_monitor"])

    def test_restart_while_the_boot_runs_leaves_it(self):
        self.run_block()
        self.set_boot_pid(4343, "/bin/sh /data/harmony/network_manager.sh boot")
        self.assertEqual(self.run_block(), [], "a monitor was started next to the running network boot")
        self.assertIn("network boot still running", (self.root / "init.log").read_text())
        # the boot ended, its PID taken by another process
        self.set_boot_pid(4343, "/data/harmony/bin/hub_daemon 8089")
        self.assertEqual(self.run_block(), ["start_monitor"])
        self.set_boot_pid(4343, None)
        self.assertEqual(self.run_block(), ["start_monitor"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
