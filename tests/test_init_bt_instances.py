#!/usr/bin/env python3
"""payload/scripts/init.sh: one hub_btstack per Bluetooth adapter (docs/API.md 6.10).

bt_named_tick starts the instance of an adapter other than "default" when it is not running, leaves
a running one alone, and starts one that exited again after its backoff (5 s, doubled up to 80 s,
back to 5 s after a minute of running). bt_default_alive tells the default instance from the
others by its pid file once there are others. The functions run in sh, taken from init.sh, with
/tmp moved to a temporary directory; a script that execs a copy of sleep plays hub_btstack.
"""

from __future__ import annotations

import os
import pathlib
import re
import shutil
import subprocess
import tempfile
import time
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
INIT = REPO_DIR / "payload" / "scripts" / "init.sh"


def functions(root: pathlib.Path) -> str:
    text = INIT.read_text()
    start = text.index("    bt_default_alive() {")
    end = text.index("\n    }\n", text.index("    bt_named_tick() {")) + len("\n    }\n")
    body = text[start:end]
    return re.sub(r"(?<![\w./$-])/tmp/", f"{root}/tmp/", body)


class NamedInstances(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        (self.root / "tmp").mkdir()
        self.real = self.root / "hub_btstack_real"  # its name has hub_btstack: init.sh greps cmdline
        shutil.copy(shutil.which("sleep"), self.real)
        self.bin = self.root / "hub_btstack"
        self.starts = self.root / "starts"
        self.mode = self.root / "mode"  # "run" or "exit"
        self.mode.write_text("run")
        self.bin.write_text(
            "#!/bin/sh\n"
            f'echo "$*" >> "{self.starts}"\n'
            f'[ "$(cat "{self.mode}")" = exit ] && exit 3\n'
            f'echo $$ > "{self.root}/tmp/hub_btstack-$2.pid"\n'
            f'exec "{self.real}" 30\n')
        self.bin.chmod(0o755)
        self.log = self.root / "log"
        self.state = self.root / "state"
        self.pids: list[int] = []

    def tearDown(self):
        for p in self.root.glob("tmp/*.pid"):
            try:
                os.kill(int(p.read_text().strip()), 9)
            except (ValueError, ProcessLookupError):
                pass
        self.tmp.cleanup()

    def tick(self, now: int) -> dict[str, str]:
        """One bt_named_tick usb1 at uptime now, with the state of the last call"""
        script = (
            f'LOG="{self.log}"; _bt_bin="{self.bin}"; _now={now}\n'
            f'[ -f "{self.state}" ] && . "{self.state}"\n'
            + functions(self.root) +
            "bt_named_tick usb1\n"
            f'echo "_pid_bt_usb1=\'$_pid_bt_usb1\'; _started_bt_usb1=$_started_bt_usb1; '
            f'_delay_bt_usb1=$_delay_bt_usb1; _backoff_bt_usb1=$_backoff_bt_usb1" > "{self.state}"\n')
        subprocess.run(["sh", "-c", script], check=True, timeout=10)
        time.sleep(0.3)  # the started script writes its pid file
        st = {}
        for part in self.state.read_text().strip().split("; "):
            k, v = part.split("=", 1)
            st[k] = v.strip("'")
        return st

    def start_count(self) -> int:
        return len(self.starts.read_text().splitlines()) if self.starts.exists() else 0

    def kill_instance(self):
        pid = int((self.root / "tmp" / "hub_btstack-usb1.pid").read_text())
        os.kill(pid, 9)
        time.sleep(0.2)

    def test_start_keep_restart(self):
        st = self.tick(100)
        self.assertEqual(self.start_count(), 1, "not running: started")
        self.assertEqual(self.starts.read_text().strip(), "--instance usb1")
        self.assertTrue(st["_pid_bt_usb1"])
        self.tick(105)
        self.assertEqual(self.start_count(), 1, "running: left alone")
        self.kill_instance()
        st = self.tick(110)
        self.assertEqual(self.start_count(), 1, "it exited: not again before the backoff")
        self.assertEqual(st["_delay_bt_usb1"], "115")
        self.assertEqual(st["_backoff_bt_usb1"], "10", "the backoff doubles")
        self.assertIn("BTstack (usb1) exited, retry in 5s", self.log.read_text())
        self.tick(114)
        self.assertEqual(self.start_count(), 1)
        self.tick(115)
        self.assertEqual(self.start_count(), 2, "started again after the backoff")
        self.tick(200)  # a minute and more of running
        self.kill_instance()
        st = self.tick(201)
        self.assertEqual(st["_delay_bt_usb1"], "206", "after a minute of running the backoff is 5 s again")

    def test_adapter_missing_backoff_grows(self):
        self.mode.write_text("exit")  # the instance exits at once (code 3: adapter not plugged in)
        now = 100
        delays = []
        for _ in range(12):
            st = self.tick(now)
            if st["_delay_bt_usb1"] != "0":
                delays.append(int(st["_delay_bt_usb1"]) - now)
                now = int(st["_delay_bt_usb1"])
            else:
                now += 1
        self.assertEqual(delays[:5], [5, 10, 20, 40, 80], delays)
        self.assertTrue(all(d <= 80 for d in delays), delays)

    def test_default_alive_by_pid_file(self):
        proc = subprocess.Popen([str(self.real), "30"])
        try:
            (self.root / "tmp" / "hub_btstack.pid").write_text(f"{proc.pid}\n")
            base = f'_bt_named="usb1"\n' + functions(self.root)
            r = subprocess.run(["sh", "-c", base + "bt_default_alive"], timeout=10)
            self.assertEqual(r.returncode, 0, "the default's pid file names a hub_btstack: running")
            (self.root / "tmp" / "hub_btstack.pid").write_text("999999\n")
            r = subprocess.run(["sh", "-c", base + "bt_default_alive"], timeout=10)
            self.assertNotEqual(r.returncode, 0, "a stale pid: not running")
        finally:
            proc.kill()
            proc.wait()


class UartHci(unittest.TestCase):
    """bt_uart_hci: the hciN of the Hub's own radio, the one on the UART"""

    def run_in(self, links: dict[str, str] | None) -> str:
        """links None: no /sys/class/bluetooth at all"""
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            cls = root / "sys" / "class" / "bluetooth"
            (root / "sys" / "class").mkdir(parents=True)
            if links is not None:
                cls.mkdir()
            for hci, dev in (links or {}).items():
                (cls / hci).mkdir()
                if dev:
                    target = root / dev.lstrip("/")
                    target.mkdir(parents=True)
                    os.symlink(target, cls / hci / "device")
            text = INIT.read_text()
            start = text.index("    bt_uart_hci() {")
            body = text[start:text.index("\n    }\n", start) + len("\n    }\n")]
            body = re.sub(r"(?<![\w./$-])/sys/", f"{root}/sys/", body)
            return subprocess.run(["sh", "-c", body + "bt_uart_hci\n"], capture_output=True, text=True,
                                  check=True, timeout=10).stdout.strip()

    def test_usb_first(self):
        """A dongle at boot is hci0, the CSR chip on the UART hci1: hci1"""
        self.assertEqual(self.run_in({
            "hci0": "/sys/devices/platform/ahb/1b000000.usb/ci_hdrc.0/usb1/1-1/1-1:1.0",
            "hci1": "/sys/devices/platform/ahb/ahb:apb/18020000.serial/18020000.serial:0/tty/ttyATH0"}), "hci1")

    def test_uart_not_attached(self):
        """Only the dongle: the radio is not attached, hci0 is not taken for it"""
        self.assertEqual(self.run_in({"hci0": "/sys/devices/platform/ahb/1b000000.usb/usb1/1-1/1-1:1.0"}), "hci-none")

    def test_none_yet(self):
        """The class folder without any hciN (hciattach not done): not attached, not hci0"""
        self.assertEqual(self.run_in({}), "hci-none")

    def test_nothing_says(self):
        """No device links (no class folder, or a test's): hci0, as before"""
        self.assertEqual(self.run_in({"hci0": ""}), "hci0")
        self.assertEqual(self.run_in(None), "hci0")


if __name__ == "__main__":
    unittest.main()
