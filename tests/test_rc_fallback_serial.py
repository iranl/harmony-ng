#!/usr/bin/env python3
"""build/kernel6/rc.sh: the fallback boot keeps the serial console; a root file system boot removes
a system image copy an update staged and never used.

The fallback boot (no root file system of ours) has a static BusyBox and nothing else that runs:
wpa_supplicant, dropbear, the BlueZ tools and Harmony-NG link the root file system's C library,
and it has no drivers. Its only use is the shell on the serial console, which Bluetooth takes
when SERIAL is 0 (hci_uart, the console moved to /tmp/rc.log). The block of rc.sh that sets
SERIAL runs in sh with /proc/cmdline and the flag folder in a temporary directory: the fallback
boot always keeps the console; the root file system boot only with the flag or harmony.serial=1.
"""

from __future__ import annotations

import pathlib
import subprocess
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
RC = REPO_DIR / "build" / "kernel6" / "rc.sh"


def serial_block() -> str:
    text = RC.read_text()
    start = text.index("SERIAL=0\n")
    end = text.index("# data and cache on a USB stick", start)
    return text[start:end]


class FallbackSerial(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        (self.root / "flags").mkdir()
        (self.root / "cmdline").write_text("console=ttyATH0,115200\n")

    def tearDown(self):
        self.tmp.cleanup()

    def serial(self, rootfs: int) -> str:
        block = serial_block().replace("/proc/cmdline", str(self.root / "cmdline"))
        script = f"ROOTFS={rootfs}\nF='{self.root / 'flags'}'\n{block}\necho \"SERIAL=$SERIAL\"\n"
        out = subprocess.run(["sh", "-c", script], capture_output=True, text=True, timeout=10)
        self.assertEqual(out.returncode, 0, out.stderr)
        return out.stdout.strip().splitlines()[-1]

    def test_fallback_keeps_the_serial_console(self):
        self.assertEqual(self.serial(0), "SERIAL=1")

    def test_root_file_system_boot_gives_the_uart_to_bluetooth(self):
        self.assertEqual(self.serial(1), "SERIAL=0")
        (self.root / "flags" / "serial-console").write_text("")
        self.assertEqual(self.serial(1), "SERIAL=1")
        (self.root / "flags" / "serial-console").unlink()
        (self.root / "cmdline").write_text("console=ttyATH0,115200 harmony.serial=1\n")
        self.assertEqual(self.serial(1), "SERIAL=1")


class StagedCopyAtBoot(unittest.TestCase):
    def test_root_file_system_boot_removes_the_staged_copy(self):
        # a power cut during an update leaves /cache/kernel6/rootfs.sqfs.new (update.sh
        # kernel6_fetch): the block of the root file system boot that sets up /cache removes it
        text = RC.read_text()
        start = text.index("    mkdir -p /cache/bin /cache/kernel6\n")
        end = text.index('    if [ "$(readlink /cache/bin/busybox)"', start)
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            block = text[start:end].replace("/cache/", f"{root}/cache/")
            (root / "cache/kernel6").mkdir(parents=True)
            (root / "cache/kernel6/rootfs.sqfs.new").write_text("R" * 100)
            (root / "cache/kernel6/rootfs.sqfs").write_text("staged")
            out = subprocess.run(["sh", "-c", block], capture_output=True, text=True, timeout=10)
            self.assertEqual(out.returncode, 0, out.stderr)
            self.assertFalse((root / "cache/kernel6/rootfs.sqfs.new").exists())
            self.assertTrue((root / "cache/kernel6/rootfs.sqfs").exists(), "the staged root stays for init")


if __name__ == "__main__":
    unittest.main()
