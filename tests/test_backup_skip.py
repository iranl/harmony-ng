#!/usr/bin/env python3
"""Skipping a backup (issue #805 section 8.4): tools/backup_skip.py, the --no-backup of the root tools
(asked before anything is touched), and remote/setup_remote.py's backup stream (a skip while it runs,
a stall, a stop: no partial file is left). No device: the tools stop before USB or the network, and the
stream is a local process."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR))
sys.path.insert(0, str(REPO_DIR / "tools"))
import backup_skip  # noqa: E402


def load(rel: str, name: str):
    spec = importlib.util.spec_from_file_location(name, REPO_DIR / rel)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class Confirmed(unittest.TestCase):
    def ask(self, *answers: str, unattended: bool = False) -> tuple[bool, list[str], str]:
        out, asked = io.StringIO(), []

        def answer(prompt: str) -> str:
            asked.append(prompt)
            if not answers:
                raise EOFError
            return answers[0]

        with mock.patch("builtins.input", answer), contextlib.redirect_stdout(out):
            return backup_skip.confirmed("Nothing replaces it.", unattended), asked, out.getvalue()

    def test_only_a_yes_goes_on(self):
        self.assertTrue(self.ask("y")[0])
        self.assertTrue(self.ask("YES")[0])
        for answers in (("",), ("n",), ("whatever",), ()):   # () is the end of the input
            self.assertFalse(self.ask(*answers)[0], answers)

    def test_what_is_lost_is_on_the_question_s_line(self):
        """The installers' window shows the question's line alone (tool_confirm)"""
        _, asked, _ = self.ask("n")
        self.assertEqual(asked, ["[!] Nothing replaces it. " + backup_skip.QUESTION])

    def test_unattended_says_it_and_does_not_ask(self):
        ok, asked, out = self.ask(unattended=True)
        self.assertTrue(ok)
        self.assertEqual(asked, [])
        self.assertIn("Nothing replaces it.", out)

    def test_refuse_or_skip(self):
        with mock.patch("builtins.input", return_value="n"), self.assertRaises(SystemExit) as cm:
            backup_skip.refuse_or_skip("Lost.", False, False)
        self.assertIn("Nothing was changed", str(cm.exception.code))
        out = io.StringIO()
        with mock.patch("builtins.input", return_value="y"), contextlib.redirect_stdout(out):
            backup_skip.refuse_or_skip("Lost.", False, False)
        self.assertIn(backup_skip.SKIPPED_NONE, out.getvalue().splitlines())
        with mock.patch("builtins.input", return_value="y"), contextlib.redirect_stdout(io.StringIO()), \
                self.assertRaises(SystemExit) as cm:
            backup_skip.refuse_or_skip("Lost.", False, True)   # a run that was only the backup ends there
        self.assertEqual(cm.exception.code, 0)


class Skippable(unittest.TestCase):
    def test_said_only_with_a_skip_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            for path, lines in ((None, []), (pathlib.Path(tmp) / "skip",
                                             [backup_skip.SKIPPABLE, backup_skip.SKIPPABLE_END])):
                out = io.StringIO()
                with contextlib.redirect_stdout(out), self.assertRaises(KeyboardInterrupt), \
                        backup_skip.skippable(backup_skip.SkipRequest(path)):
                    raise KeyboardInterrupt
                self.assertEqual(out.getvalue().splitlines(), lines)


class RootToolsAskFirst(unittest.TestCase):
    """--no-backup of the root tools: the end of the input is a no, before USB or the network"""

    def run_tool(self, *argv: str) -> subprocess.CompletedProcess[str]:
        with tempfile.TemporaryDirectory() as tmp:
            env = {**os.environ, "HARMONY_KNOWN_HOSTS": str(pathlib.Path(tmp) / "known_hosts"),
                   "HNG_BACKUP_DIR": tmp}
            return subprocess.run([sys.executable, *argv], stdin=subprocess.DEVNULL, capture_output=True, text=True,
                                  env=env, timeout=60)

    def test_usb_root(self):
        res = self.run_tool(str(REPO_DIR / "tools" / "root_hub_usb.py"), "--no-backup")
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("Logitech's firmware", res.stdout)
        self.assertIn("Nothing was changed", res.stderr)
        self.assertNotIn("Searching for Harmony Hub", res.stdout)

    def test_lan_root(self):
        res = self.run_tool(str(REPO_DIR / "tools" / "root_hub_lan.py"), "192.0.2.1", "--no-backup")
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("Nothing was changed", res.stderr)

    def test_unattended_goes_on_and_says_so(self):
        res = self.run_tool(str(REPO_DIR / "tools" / "root_hub_usb.py"), "--no-backup", "--no-backup-without-rollback",
                            "--backup-only", "--hub-ip", "192.0.2.1")
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn(backup_skip.SKIPPED_NONE, res.stdout.splitlines())


class SetupRemoteStream(unittest.TestCase):
    """remote/setup_remote.py follow_stream: the tar stream of its backup"""

    def setUp(self):
        self.mod = load("remote/setup_remote.py", "setup_remote_stream_under_test")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.part = pathlib.Path(tmp.name) / "remote_backup.tar.partial"
        self.skip_file = pathlib.Path(tmp.name) / "skip"
        self.mod.BACKUP_SKIP = backup_skip.SkipRequest(self.skip_file)

    def follow(self, code: str):
        with open(self.part, "wb") as f:
            proc = subprocess.Popen([sys.executable, "-c", code], stdout=f)
            try:
                return self.mod.follow_stream(proc, self.part)
            finally:
                self.assertIsNotNone(proc.poll(), "the stream process is never left running")

    def test_exit_status(self):
        self.assertEqual(self.follow("import sys; sys.stdout.write('x'); sys.exit(3)"), 3)

    def test_skip_while_it_runs(self):
        self.skip_file.touch()
        with mock.patch("builtins.input", return_value="y"), contextlib.redirect_stdout(io.StringIO()):
            self.assertIsNone(self.follow("import time; time.sleep(30)"))
        self.assertFalse(self.skip_file.exists())

    def test_skip_refused_lets_it_finish(self):
        self.skip_file.touch()
        with mock.patch("builtins.input", return_value="n"), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(self.follow("import time; time.sleep(1.5)"), 0)

    def test_a_stall_is_an_error(self):
        with mock.patch.object(self.mod, "BACKUP_STALL", 1), self.assertRaises(OSError):
            self.follow("import time; time.sleep(30)")

    def test_a_stopped_backup_leaves_no_file(self):
        """Ctrl+C in the middle: the .partial goes, the stream ends"""
        mod = self.mod
        backups = self.part.parent / "backups"

        def stream(*_a, **_k):
            raise KeyboardInterrupt

        with mock.patch.object(mod, "backup_folder", lambda: backups), \
                mock.patch.object(mod, "remote_ssh_cmd", lambda *a: ["ssh"]), \
                mock.patch.object(mod.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, "", "")), \
                mock.patch.object(mod, "find_remote_tar_busybox", lambda ssh: "/data/busybox"), \
                mock.patch.object(mod.link_speed, "check", lambda *a: None), \
                mock.patch.object(mod, "follow_stream", stream), \
                mock.patch.object(mod.subprocess, "Popen"), \
                contextlib.redirect_stdout(io.StringIO()), self.assertRaises(KeyboardInterrupt):
            mod.backup_remote(pathlib.Path("/k/id"))
        self.assertEqual(list(backups.iterdir()), [])

    def test_a_skipped_backup_leaves_no_file_and_says_so(self):
        mod = self.mod
        backups = self.part.parent / "backups"
        out = io.StringIO()
        with mock.patch.object(mod, "backup_folder", lambda: backups), \
                mock.patch.object(mod, "remote_ssh_cmd", lambda *a: ["ssh"]), \
                mock.patch.object(mod.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, "", "")), \
                mock.patch.object(mod, "find_remote_tar_busybox", lambda ssh: "/data/busybox"), \
                mock.patch.object(mod.link_speed, "check", lambda *a: None), \
                mock.patch.object(mod, "follow_stream", lambda *a: None), \
                mock.patch.object(mod.subprocess, "Popen"), \
                contextlib.redirect_stdout(out):
            self.assertIsNone(mod.backup_remote(pathlib.Path("/k/id")))
        self.assertEqual(list(backups.iterdir()), [])
        self.assertIn(backup_skip.SKIPPED_NONE, out.getvalue().splitlines())


if __name__ == "__main__":
    unittest.main()
