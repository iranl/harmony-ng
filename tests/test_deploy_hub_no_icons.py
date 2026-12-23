#!/usr/bin/env python3
"""build/deploy_hub.py --no-icons: the deploy does not ask about, nor build, icons.tar.gz.

Without it, a missing icons.tar.gz (on this computer and on the Hub) makes the deploy ask
"Build icons.tar.gz now (...)? [Y/n]", and the end of input (a script, or an ssh that used up the
piped input) counts as yes: the build then takes the icons from a remote backup on this computer,
else from a .hfw2 in firmware/, else it downloads Logitech's remote firmware. With --no-icons none
of these happens, in a real run and in a dry run. An icons.tar.gz that exists is still deployed.

The tests record what the deploy does instead of reading its text: the questions given to input(),
the commands given to subprocess.run and the files uploaded. Nothing runs for real: the archive is
looked up in a temporary folder, so a built build/icons.tar.gz in the checkout changes nothing.
"""

from __future__ import annotations

import contextlib
import io
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "build"))
sys.path.insert(0, str(REPO_DIR / "tests"))

import deploy_hub  # noqa: E402

QUESTION = "Build icons.tar.gz now"


class Recorder:
    """What one deploy_icon_archive() call did"""

    def __init__(self):
        self.questions: list[str] = []
        self.commands: list[list[str]] = []
        self.uploads: list[tuple[str, str]] = []
        self.output = ""

    @property
    def extracted(self) -> bool:
        return any("extract-icons" in c for cmd in self.commands for c in cmd)


class DeployNoIcons(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = pathlib.Path(tmp.name)

    def icons(self, exists: bool) -> pathlib.Path:
        path = self.tmp / "icons.tar.gz"
        if exists:
            payload = self.tmp / "icon.png"
            payload.write_bytes(b"png")
            with tarfile.open(path, "w:gz") as tar:
                tar.add(payload, arcname="icon.png")
        return path

    def run_icons(self, no_icons: bool, dry_run: bool = False, archive: bool = False,
                  reply: str = "n") -> Recorder:
        rec = Recorder()
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", no_backup=True,
                                   no_icons=no_icons, dry_run=dry_run)
        d.icons_tar = self.icons(archive)
        d.fw_tool = self.tmp / "harmony_firmware.py"
        d.fw_tool.write_text("# stands in for the firmware tool\n")
        d.remote_hashes = {}   # the Hub has no icon archive
        d.run_ssh = lambda cmd: subprocess.CompletedProcess(cmd, 0, "", "")

        def upload(src, dst, *args, **kwargs):
            rec.uploads.append((pathlib.Path(src).name, dst))
            return True

        def fake_run(cmd, *args, **kwargs):
            rec.commands.append([str(c) for c in cmd])
            return subprocess.CompletedProcess(cmd, 1, "", "not run in this test")

        def fake_input(prompt=""):
            rec.questions.append(prompt)
            return reply

        d.deploy_file_if_changed = upload
        out = io.StringIO()
        with mock.patch.object(deploy_hub.subprocess, "run", side_effect=fake_run), \
             mock.patch("builtins.input", side_effect=fake_input), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            d.deploy_icon_archive()
        rec.output = out.getvalue()
        return rec

    def test_without_the_option_the_question_is_asked(self):
        rec = self.run_icons(no_icons=False, reply="n")
        self.assertEqual(len(rec.questions), 1, rec.output)
        self.assertIn(QUESTION, rec.questions[0])
        self.assertFalse(rec.extracted, "an answer of no must not build")

    def test_without_the_option_a_yes_builds(self):
        rec = self.run_icons(no_icons=False, reply="y")
        self.assertTrue(rec.extracted, rec.output)

    def test_with_the_option_there_is_no_question_and_no_build(self):
        rec = self.run_icons(no_icons=True)
        self.assertEqual(rec.questions, [], rec.output)
        self.assertFalse(rec.extracted, rec.output)
        self.assertEqual(rec.commands, [])
        self.assertEqual(rec.uploads, [])
        self.assertIn("--no-icons", rec.output)

    def test_with_the_option_an_existing_archive_is_still_deployed(self):
        rec = self.run_icons(no_icons=True, archive=True)
        self.assertEqual(rec.questions, [])
        self.assertFalse(rec.extracted)
        self.assertIn(("icons.tar.gz", "/cache/icons.tar.gz"), rec.uploads, rec.output)

    def test_dry_run_with_the_option_does_not_ask_nor_offer(self):
        rec = self.run_icons(no_icons=True, dry_run=True)
        self.assertEqual(rec.questions, [])
        self.assertEqual(rec.commands, [])
        self.assertIn("[dry-run] --no-icons", rec.output)
        self.assertNotIn("would offer to build it", rec.output)

    def test_dry_run_without_the_option_says_it_would_offer(self):
        rec = self.run_icons(no_icons=False, dry_run=True)
        self.assertIn("would offer to build it", rec.output)
        self.assertEqual(rec.questions, [])

    def run_main(self, *extra: str) -> dict:
        seen: dict = {}

        class FakeDeployer:
            def __init__(self, *args, **kwargs):
                seen.update(kwargs)

            def deploy(self) -> bool:
                return True

        argv = ["deploy_hub.py", "hub.invalid", *extra]
        with mock.patch.object(deploy_hub, "HubDeployer", FakeDeployer), \
             mock.patch.object(sys, "argv", argv), \
             contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit) as caught:
                deploy_hub.main()
        self.assertEqual(caught.exception.code, 0)
        return seen

    def test_the_command_line_option_reaches_the_deployer(self):
        self.assertIs(self.run_main("--no-icons").get("no_icons"), True)

    def test_without_the_command_line_option_the_deployer_gets_false(self):
        self.assertIs(self.run_main().get("no_icons"), False)


if __name__ == "__main__":
    unittest.main()
