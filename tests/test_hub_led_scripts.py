#!/usr/bin/env python3
"""The front light in the Hub's scripts (docs/HUB_LED.md), with a plain file as the light.

- update.sh: led_updating shows 10; led_restore puts back hub_daemon's steady value, else the light
  from before the update (rc.sh's rescue: 3), else the led_mode colour; led_keep renews the busy
  file and shows 10 again, only while an update runs.
- build/kernel6/rc.sh without Harmony-NG: 3, and 15 on the start with the installer's mark.
- payload/scripts/init.sh: 3 on a platform mismatch or an unfinished update, else untouched.
"""

from __future__ import annotations

import os
import pathlib
import subprocess
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SYSFS = "/sys/class/input/input0/led"


def between(path: str, start: str, end: str) -> str:
    text = (REPO_DIR / path).read_text()
    a = text.index(start)
    return text[a:text.index(end, a)]


class LedScripts(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = pathlib.Path(tmp.name)
        self.led = self.root / "led"

    def sh(self, script: str) -> None:
        for old, new in ((SYSFS, "led"), ("/tmp/hub_led_", "hub_led_"),
                         ("/data/harmony/config/settings.json", "settings.json")):
            script = script.replace(old, f"{self.root}/{new}")
        out = subprocess.run(["sh", "-c", script], capture_output=True, text=True, timeout=10)
        self.assertEqual((out.returncode, out.stderr), (0, ""))

    def update(self, body: str) -> str:
        self.sh(between("payload/scripts/update.sh", "HUB_LED_SYSFS=", "# Plugin programs that wait in RAM") + body)
        return self.led.read_text().strip()

    def test_update_restores_the_light(self):
        self.led.write_text("3\n")
        self.assertEqual(self.update("led_updating"), "10")
        self.led.write_text("3\n")
        self.assertEqual(self.update("led_updating; led_restore"), "3", "a failed update in the rescue boot")
        self.assertFalse((self.root / "hub_led_busy").exists())
        (self.root / "hub_led_steady").write_text("0\n")
        self.led.write_text("4\n")
        self.assertEqual(self.update("led_updating; led_restore"), "0", "hub_daemon's choice comes first")
        (self.root / "hub_led_steady").unlink()
        (self.root / "settings.json").write_text('{"led_mode": "amber"}\n')
        self.led.write_text("10\n")
        self.assertEqual(self.update("led_updating; led_restore"), "5", "after a killed update: the setting")

    def test_long_steps_renew_the_busy_file(self):
        self.led.write_text("4\n")
        busy = self.root / "hub_led_busy"
        self.update("led_keep")
        self.assertFalse(busy.exists(), "no update runs")
        self.assertEqual(self.led.read_text().strip(), "4", "no update runs")
        # the night window started while one step took longer than the busy file counts
        after = self.update(f"led_updating; touch -d @1000 '{busy}'; echo 0 > '{self.led}'; led_keep")
        self.assertEqual(after, "10")
        self.assertGreater(os.stat(busy).st_mtime, 1000)
        self.update(f"led_updating; touch -d @1000 '{self.led}'; led_keep")
        self.assertEqual(os.stat(self.led).st_mtime, 1000, "a light that shows 10 is not written: its pattern goes on")

    def test_waiting_for_an_activity_switch_keeps_the_light(self):
        self.led.write_text("4\n")
        wait = between("payload/scripts/update.sh", "wait_activity_switch() {", "\n}\n") + "\n}\n"
        busy, seen = self.root / "hub_led_busy", self.root / "seen"
        stubs = ("now_secs() { echo 0; }; since_secs() { echo 0; }; sleep() { :; }; WGET=idle\n"
                 f"idle() {{ stat -c %Y '{busy}' >> '{seen}'; touch -d @1000 '{busy}'; echo '{{}}'; }}\n")
        self.assertEqual(self.update(f"\n{wait}{stubs}led_updating; echo 0 > '{self.led}'; wait_activity_switch"), "10")
        times = seen.read_text().split()
        self.assertEqual(len(times), 2)
        self.assertNotIn("1000", times, "each try renews the busy file")

    def test_first_start_without_harmony_ng(self):
        block = between("build/kernel6/rc.sh", "    _led=3\n", "    if [ $ROOTFS = 1 ] && [ $USBDATA = 0 ]")
        self.led.write_text("12\n")
        (self.root / "installing").touch()
        for want in ("15", "3"):   # the mark is for one start
            self.sh(f"RESCUE=0; F='{self.root}'\n{block}")
            self.assertEqual(self.led.read_text().strip(), want)
        (self.root / "installing").touch()
        self.sh(f"RESCUE=1; F='{self.root}'\n{block}")
        self.assertEqual(self.led.read_text().strip(), "3", "the USB stick is missing")

    def test_init_shows_no_service_started(self):
        line = between("payload/scripts/init.sh", '[ -n "$PLATFORM_MISMATCH$SWITCH_UNFINISHED" ] && echo 3', "\n")
        for state, want in (("", "12"), ("PLATFORM_MISMATCH=1", "3"), ("SWITCH_UNFINISHED=1", "3")):
            self.led.write_text("12\n")
            self.sh(f"{state}\n{line}\ntrue")
            self.assertEqual(self.led.read_text().strip(), want, state)


if __name__ == "__main__":
    unittest.main()
