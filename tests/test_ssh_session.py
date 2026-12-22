#!/usr/bin/env python3
"""tools/ssh_session.py: many commands over one login (issue #805 section 8.6).

A fake ssh first in PATH (no network) runs its last argument with the local sh, as dropbear runs
the command it is given: the session's `exec sh` then reads the commands from stdin as the
target's shell would. Each login is written to a log, so the tests count them.
"""

from __future__ import annotations

import io
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))
import ssh_session  # noqa: E402

# FAKE_MODE: shell (the target's sh), exit0 (an old fake: answers nothing, exit 0), refuse (a failed
# login: exit 255 and ssh's message)
FAKE_SSH = """#!/bin/sh
for last; do :; done
echo "$last" >> "$FAKE_LOG"
case "$FAKE_MODE" in
  refuse) echo "Host key verification failed." >&2; exit 255 ;;
  exit0) [ "$last" = "exec sh" ] && exit 0; exec sh -c "$last" ;;
  *) exec sh -c "$last" ;;
esac
"""


class SessionTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        d = pathlib.Path(self.tmp.name)
        (d / "ssh").write_text(FAKE_SSH)
        (d / "ssh").chmod(0o755)
        self.log = d / "log"
        env = {"PATH": f"{d}{os.pathsep}{os.environ['PATH']}", "FAKE_LOG": str(self.log), "FAKE_MODE": "shell",
               "HARMONY_KNOWN_HOSTS": str(d / "known_hosts")}
        self.env = mock.patch.dict(os.environ, env)
        self.env.start()
        os.environ.pop("HNG_SSH_SESSION", None)
        self.session = ssh_session.Session(["ssh", "root@target"])

    def tearDown(self):
        self.session.close()
        self.env.stop()
        self.tmp.cleanup()

    def logins(self) -> list[str]:
        return self.log.read_text().splitlines() if self.log.exists() else []

    def test_many_commands_one_login(self):
        s = self.session
        r = s.run("echo one; echo two")
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, "one\ntwo\n", ""))
        r = s.run("printf 'no newline'; echo oops >&2; exit 3")
        self.assertEqual((r.returncode, r.stdout, r.stderr), (3, "no newline", "oops\n"))
        r = s.run("printf 'a\\n\\n'")
        self.assertEqual(r.stdout, "a\n\n")
        r = s.run("echo \"it's\" '$HOME'\ncat")   # quotes and a second line; stdin is empty
        self.assertEqual((r.returncode, r.stdout), (0, "it's $HOME\n"))
        self.assertEqual(self.logins(), ["exec sh"])
        self.assertEqual(s.logins, 1)

    def test_syntax_error_keeps_the_session(self):
        r = self.session.run("if then")
        self.assertNotEqual(r.returncode, 0)
        self.assertTrue(r.stderr)
        self.assertEqual(self.session.run("echo ok").stdout, "ok\n")
        self.assertEqual(self.session.logins, 1)

    def test_dropped_session_gives_255_then_logs_in_again(self):
        r = self.session.run("echo before; kill -9 $PPID")
        self.assertEqual(r.returncode, 255)
        self.assertEqual(r.stdout, "before\n")
        self.assertEqual(self.session.run("echo again").stdout, "again\n")
        self.assertEqual(self.logins(), ["exec sh", "exec sh"])

    def test_session_that_ended_while_idle_logs_in_again(self):
        """The target restarted between two commands: the next one is not lost"""
        self.assertEqual(self.session.run("echo a").stdout, "a\n")
        self.session.login.proc.kill()
        self.session.login.proc.wait()
        r = self.session.run("echo b")
        self.assertEqual((r.returncode, r.stdout), (0, "b\n"))
        self.assertEqual(self.session.logins, 2)

    def test_timeout_ends_the_session(self):
        with self.assertRaises(subprocess.TimeoutExpired):
            self.session.run("sleep 5", timeout=0.5)
        self.assertIsNone(self.session.login)
        self.assertEqual(self.session.run("echo next").stdout, "next\n")
        self.assertEqual(self.session.logins, 2)

    def test_no_session_gives_one_ssh_per_command(self):
        os.environ["FAKE_MODE"] = "exit0"
        self.assertEqual(self.session.run("echo a").stdout, "a\n")
        self.assertEqual(self.session.run("exit 4").returncode, 4)
        self.assertEqual(self.logins(), ["exec sh", "echo a", "exit 4"])

    def test_no_writable_tmp_gives_one_ssh_per_command(self):
        real_send = ssh_session.Login.send

        def send(login, text):   # a target whose /tmp cannot be written
            return real_send(login, text.replace("F=/tmp/.", "F=/nonexistent/."))

        with mock.patch.object(ssh_session.Login, "send", send):
            self.assertEqual(self.session.run("echo a").stdout, "a\n")
        self.assertTrue(self.session.per_command)
        self.assertEqual(self.logins(), ["exec sh", "echo a"])

    def test_failed_login_is_returned_as_ssh_gives_it(self):
        os.environ["FAKE_MODE"] = "refuse"
        r = self.session.run("echo a")
        self.assertEqual(r.returncode, 255)
        self.assertIn("Host key verification failed", r.stderr)
        self.assertFalse(self.session.per_command)
        self.session.run("echo a")   # logs in again: no session was there to fall back from
        self.assertEqual(self.logins(), ["exec sh", "exec sh"])

    def test_turned_off(self):
        os.environ["HNG_SSH_SESSION"] = "0"
        s = ssh_session.Session(["ssh", "root@target"])
        self.assertEqual(s.run("echo a").stdout, "a\n")
        self.assertEqual(self.logins(), ["echo a"])

    def test_the_tools_share_one_login(self):
        """install_kernel6.Hub (both kernel tools), deploy_hub.run_ssh and the installers' ssh"""
        sys.path.insert(0, str(REPO_DIR / "build"))
        import deploy_hub
        import install_core
        import install_kernel6
        hub = install_kernel6.Hub("192.0.2.1", None)
        self.assertTrue(hub.reachable())
        self.assertEqual((hub.run("echo a"), hub.run("echo b")), ("a\n", "b\n"))
        hub.session.close()
        d = deploy_hub.HubDeployer(hub_host="192.0.2.1", ssh_key="/nonexistent")
        self.assertEqual([d.run_ssh(c).stdout for c in ("echo c", "echo d")], ["c\n", "d\n"])
        d.session.close()

        class Steps(install_core.ToolSteps):
            STEPS = ("one",)

            def ssh_command(self, command):
                return ["ssh", "root@192.0.2.1", command]

            def step_one(self):
                self.said = [self.ssh(c).stdout for c in ("echo e", "echo f")]

        steps = Steps(install_core.Ui(False, out=io.StringIO(), err=io.StringIO()))
        steps.run()
        self.assertEqual(steps.said, ["e\n", "f\n"])
        self.assertIsNone(steps.session.login)   # closed at the end of the run
        self.assertEqual(self.logins(), ["exec sh"] * 3)

    def test_temporary_files_removed_at_the_end(self):
        self.session.run("echo x >&2")
        t = self.session.token
        self.session.close()
        self.assertEqual(list(pathlib.Path("/tmp").glob(f".{t}*")), [])


if __name__ == "__main__":
    unittest.main()
