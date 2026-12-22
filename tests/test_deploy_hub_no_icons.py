#!/usr/bin/env python3
"""build/deploy_hub.py --no-icons: the deploy does not ask about, nor build, icons.tar.gz.

Without it, a missing icons.tar.gz makes the deploy ask "Download official remote firmware ...
[Y/n]" and treat no answer at all (a script, ssh using up the piped input) as yes: that downloads
Logitech's remote firmware. With --no-icons there is no question and no download, in a real run
and in a dry run. An icons.tar.gz that already exists is still deployed. The deploy runs in-process
with its ssh commands recorded, with the harness of test_deploy_hub_restart.py (no network).
"""

from __future__ import annotations

import pathlib
import subprocess
import sys
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "build"))
sys.path.insert(0, str(REPO_DIR / "tests"))

import deploy_hub  # noqa: E402
import test_deploy_hub_restart as harness  # noqa: E402


class DeployNoIcons(unittest.TestCase):
    def deploy(self, no_icons: bool, dry_run: bool = False) -> str:
        h = harness.DeployHubRestart("run_deploy")
        h.setUp()
        self.addCleanup(h.doCleanups)
        d = h.make(ui="legacy")
        d.www_dir = REPO_DIR / "nonexistent_www"
        d.no_icons = no_icons
        d.dry_run = dry_run
        if d.icons_tar.is_file():
            self.skipTest("an icons.tar.gz is built in this checkout")
        _, out = h.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        return out

    def test_without_the_option_the_question_is_asked(self):
        out = self.deploy(no_icons=False)
        self.assertIn("icons.tar.gz not found on host", out)

    def test_with_the_option_there_is_no_question(self):
        out = self.deploy(no_icons=True)
        self.assertNotIn("not found on host", out)
        self.assertNotIn("Download official remote firmware", out)
        self.assertNotIn("Extracting remote UI icons", out)
        self.assertIn("--no-icons: icons.tar.gz is not built; Hub icons left as-is", out)

    def test_dry_run_says_it_would_not_build_them(self):
        out = self.deploy(no_icons=True, dry_run=True)
        self.assertIn("[dry-run] --no-icons", out)
        self.assertNotIn("would offer to build it", out)

    def test_dry_run_without_the_option_still_says_it_would_offer(self):
        out = self.deploy(no_icons=False, dry_run=True)
        self.assertIn("would offer to build it", out)

    def test_the_option_exists_and_is_passed_on(self):
        res = subprocess.run([sys.executable, str(REPO_DIR / "build" / "deploy_hub.py"), "--help"],
                             capture_output=True, text=True)
        self.assertIn("--no-icons", res.stdout)
        self.assertTrue(deploy_hub.HubDeployer("hub.invalid", ssh_key="/x", no_icons=True).no_icons)
        self.assertFalse(deploy_hub.HubDeployer("hub.invalid", ssh_key="/x").no_icons)


if __name__ == "__main__":
    unittest.main()
