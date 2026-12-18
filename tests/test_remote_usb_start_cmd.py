#!/usr/bin/env python3
"""The shell command remote_ui runs when the USB cable is plugged in (start_usbeth_and_dropbear
in payload/source/remote/remote_power.c), taken from the C source and run in a fake root.

On Linux 6.18 (/etc/usb_gadget.sh present) the gadget start runs every time, also when usb0 is
left from before, and system() returns only once it is done. On the stock system usbeth start
runs in the background, and only when usb0 is missing."""

from __future__ import annotations

import os
import pathlib
import re
import stat
import subprocess
import tempfile
import time
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCE = REPO_ROOT / "payload" / "source" / "remote" / "remote_power.c"


def start_command() -> str:
    """The string start_usbeth_and_dropbear() passes to system(), its literals joined"""
    src = SOURCE.read_text()
    body = src[src.index("void start_usbeth_and_dropbear(void) {"):]
    call = body[body.index("system("):body.index(");", body.index("system("))]
    call = re.sub(r"/\*.*?\*/", "", call, flags=re.S)
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', call)
    return "".join(re.sub(r"\\(.)", r"\1", p) for p in parts)


class StartCommandTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = pathlib.Path(tmp.name)
        for d in ("etc", "sys/class/net", "usr/bin", "usr/sbin", "data", "bin"):
            (self.root / d).mkdir(parents=True)
        self.stub("bin/killall", "true")
        self.stub("bin/pidof", "exit 1")  # no dropbear running
        # each start takes a while, then leaves a mark
        self.stub("usr/bin/usbeth", f'sleep 0.4; echo "$*" > "{self.root}/usbeth.done"')
        self.stub("usr/sbin/dropbear", f'echo "$*" > "{self.root}/dropbear.k6"')
        self.stub("data/dropbear", f'echo "$*" > "{self.root}/dropbear.stock"')
        cmd = start_command()
        self.assertIn("/etc/usb_gadget.sh", cmd)
        self.cmd = re.sub(r"(?<![\w/.])(/etc/|/sys/|/usr/|/data/)", rf"{self.root}\1", cmd)

    def stub(self, rel: str, body: str) -> None:
        p = self.root / rel
        p.write_text(f"#!/bin/sh\n{body}\n")
        p.chmod(p.stat().st_mode | stat.S_IXUSR)

    def k6(self) -> None:
        self.stub("etc/usb_gadget.sh", f'sleep 0.4; echo "$*" > "{self.root}/gadget.done"')

    def usb0(self) -> None:
        (self.root / "sys/class/net/usb0").mkdir()

    def run_cmd(self) -> None:
        env = {**os.environ, "PATH": f"{self.root / 'bin'}:{os.environ['PATH']}"}
        subprocess.run(["sh", "-c", self.cmd], env=env, check=True, timeout=10)

    def appears(self, name: str, within: float = 2.0) -> bool:
        end = time.monotonic() + within
        while time.monotonic() < end:
            if (self.root / name).exists():
                return True
            time.sleep(0.05)
        return (self.root / name).exists()

    def test_k6_starts_the_gadget_and_waits_for_it(self):
        self.k6()
        self.run_cmd()
        self.assertEqual((self.root / "gadget.done").read_text().strip(), "start")
        self.assertTrue(self.appears("dropbear.k6"))
        self.assertFalse((self.root / "usbeth.done").exists())

    def test_k6_starts_the_gadget_also_when_usb0_is_left(self):
        self.k6()
        self.usb0()
        self.run_cmd()
        self.assertEqual((self.root / "gadget.done").read_text().strip(), "start")
        self.assertTrue(self.appears("dropbear.k6"))

    def test_stock_starts_usbeth_in_the_background_without_usb0(self):
        self.run_cmd()
        self.assertFalse((self.root / "usbeth.done").exists(), "system() waited for usbeth start")
        self.assertTrue(self.appears("usbeth.done"))
        self.assertEqual((self.root / "usbeth.done").read_text().strip(), "start")
        self.assertTrue(self.appears("dropbear.stock"))

    def test_stock_skips_usbeth_with_usb0(self):
        self.usb0()
        self.run_cmd()
        self.assertTrue(self.appears("dropbear.stock"))
        self.assertFalse(self.appears("usbeth.done", within=0.8))


if __name__ == "__main__":
    unittest.main()
