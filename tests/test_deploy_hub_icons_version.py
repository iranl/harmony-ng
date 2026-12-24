#!/usr/bin/env python3
"""deploy_hub.py, issue #805: no icon question for a Hub that has its icon archive (a release bundle
has none), and an earlier install's /etc/harmony_version follows /data/harmony/VERSION."""

from __future__ import annotations

import io
import pathlib
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from unittest.mock import patch

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "build"))

import deploy_hub  # noqa: E402

ARCHIVE_MD5 = "0123456789abcdef0123456789abcdef"


class IconArchive(unittest.TestCase):
    def make(self, hub_md5: str | None, dry_run: bool = False) -> deploy_hub.HubDeployer:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent")
        d.dry_run = dry_run
        d.icons_tar = pathlib.Path(tmp.name) / "icons.tar.gz"   # not on the computer
        d.fw_tool = pathlib.Path(tmp.name) / "harmony_firmware.py"
        d.fw_tool.write_text("")
        d.remote_hashes = {} if hub_md5 is None else {"/cache/icons.tar.gz": hub_md5}
        # a Hub whose configuration names icons it has no copy of (deploy_icon_archive)
        d.run_ssh = lambda cmd: subprocess.CompletedProcess(
            cmd, 0, "needed\n" if cmd == deploy_hub.HubDeployer.ICONS_NEEDED_CHECK else "", "")
        return d

    def run_step(self, d: deploy_hub.HubDeployer) -> tuple[str, list]:
        asked: list = []
        out = io.StringIO()
        with patch("builtins.input", side_effect=lambda q: asked.append(q) or "n"), \
                patch.object(deploy_hub.subprocess, "run") as run, redirect_stdout(out):
            d.deploy_icon_archive()
        self.assertFalse(run.called, "nothing is built")
        return out.getvalue(), asked

    def test_hub_with_its_archive_is_not_asked(self):
        for dry in (False, True):
            with self.subTest(dry_run=dry):
                text, asked = self.run_step(self.make(ARCHIVE_MD5, dry))
                self.assertEqual(asked, [])
                self.assertIn("the Hub has its icon archive: left as it is", text)

    def test_hub_without_an_archive_is_asked_as_before(self):
        for md5 in (None, deploy_hub.EMPTY_MD5):
            with self.subTest(md5=md5):
                text, asked = self.run_step(self.make(md5))
                self.assertEqual(len(asked), 1)
                self.assertIn("Build icons.tar.gz now", asked[0])

    def test_dry_run_without_an_archive_says_it_would_ask(self):
        text, asked = self.run_step(self.make(None, dry_run=True))
        self.assertEqual(asked, [])
        self.assertIn("would offer to build it", text)


class VersionSync(unittest.TestCase):
    def run_cmd(self, etc_version: str | None) -> pathlib.Path:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = pathlib.Path(tmp.name)
        (root / "data/harmony").mkdir(parents=True)
        (root / "etc").mkdir()
        (root / "data/harmony/VERSION").write_text("4.0.1\n")
        if etc_version is not None:
            (root / "etc/harmony_version").write_text(etc_version)
        cmd = deploy_hub.HubDeployer.VERSION_SYNC_CMD.replace("/data/", f"{root}/data/").replace(
            "/etc/", f"{root}/etc/")
        subprocess.run(["sh", "-c", cmd], check=True)
        return root

    def test_an_earlier_copy_follows_version(self):
        root = self.run_cmd("4.0.0\n")
        self.assertEqual((root / "etc/harmony_version").read_text(), "4.0.1\n")
        self.assertEqual((root / "data/harmony/remote_ui.version").read_text(), "4.0.1\n")

    def test_no_copy_is_made_when_there_was_none(self):
        root = self.run_cmd(None)
        self.assertFalse((root / "etc/harmony_version").exists())
        self.assertEqual((root / "data/harmony/remote_ui.version").read_text(), "4.0.1\n")


if __name__ == "__main__":
    unittest.main()
