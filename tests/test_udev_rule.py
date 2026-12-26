#!/usr/bin/env python3
"""tools/udev/60-harmony.rules: the udev rule of docs/FIRST_INSTALL_HUB.md as a file.

Packagers install it as it is (/usr/lib/udev/rules.d), users copy it to /etc/udev/rules.d, and
both release bundles ship it in tools/udev/. Its rule is the one tools/harmony_hid.py prints and
the docs show; udevadm verify checks it where systemd has that command. No USB device.
"""

from __future__ import annotations

import pathlib
import shutil
import subprocess
import sys
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import harmony_hid  # noqa: E402

RULE_FILE = REPO_DIR / "tools" / "udev" / "60-harmony.rules"


def rule_lines() -> list[str]:
    return [ln.strip() for ln in RULE_FILE.read_text(encoding="utf-8").splitlines()
            if ln.strip() and not ln.lstrip().startswith("#")]


def udevadm_verify() -> str | None:
    """udevadm, when it has the verify command (systemd 254 and newer)"""
    udevadm = shutil.which("udevadm")
    if not udevadm:
        return None
    res = subprocess.run([udevadm, "verify", "--help"], capture_output=True, text=True)
    return udevadm if res.returncode == 0 else None


class UdevRule(unittest.TestCase):
    def test_the_file_holds_the_rule_the_tools_print(self):
        self.assertEqual(rule_lines(), [harmony_hid.LINUX_UDEV_RULE, harmony_hid.LINUX_UDEV_RULE_FASTBOOT])
        self.assertNotIn("GROUP", RULE_FILE.read_text(encoding="utf-8"))  # a missing group drops the line

    def test_the_guide_points_at_the_file(self):
        guide = (REPO_DIR / "docs" / "FIRST_INSTALL_HUB.md").read_text(encoding="utf-8")
        self.assertIn("tools/udev/60-harmony.rules", guide)
        self.assertIn(harmony_hid.LINUX_UDEV_RULE, guide)
        self.assertIn(harmony_hid.LINUX_UDEV_RULE_FASTBOOT, guide)
        self.assertIn(harmony_hid.LINUX_UDEV_RULE_PLUGDEV, guide)   # the alternative without a desktop login

    def test_both_bundles_ship_it(self):
        text = (REPO_DIR / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
        for staging in ("staging_hub", "staging_remote"):
            self.assertTrue(f"cp -f tools/udev/60-harmony.rules {staging}/tools/udev/" in text, staging)

    @unittest.skipUnless(udevadm_verify(), "no udevadm verify (systemd 254 or newer)")
    def test_udevadm_accepts_it(self):
        res = subprocess.run([udevadm_verify(), "verify", str(RULE_FILE)], capture_output=True, text=True)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
