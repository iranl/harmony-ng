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
# login: exit 255 and ssh's message), down (the link is down for the first $FAKE_DOWN logins, counted
# in $FAKE_LOG.n: exit 255 as ssh gives a connect that times out)
FAKE_SSH = """#!/bin/sh
for last; do :; done
echo "$last" >> "$FAKE_LOG"
case "$FAKE_MODE" in
  refuse) echo "Host key verification failed." >&2; exit 255 ;;
  down)
    n=$(cat "$FAKE_LOG.n" 2>/dev/null || echo 0); echo $((n + 1)) > "$FAKE_LOG.n"
    if [ "$n" -lt "$FAKE_DOWN" ]; then
      echo "ssh: connect to host 192.168.2.1 port 22: Connection timed out" >&2; exit 255
    fi
    exec sh -c "$last" ;;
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

    # ---- a link that drops (a remote's USB link resetting for a moment, #1114) ----------------
    def test_link_errors_and_refusals(self):
        for msg in ("ssh: connect to host 192.168.2.1 port 22: Connection timed out",
                    "ssh: connect to host 192.168.2.1 port 22: No route to host",
                    "ssh: connect to host 192.168.2.1 port 22: Network is unreachable",
                    "kex_exchange_identification: read: Connection reset by peer",
                    "Connection closed by 192.168.2.1 port 22",
                    "client_loop: send disconnect: Broken pipe",
                    "Timeout, server 192.168.2.1 not responding.",
                    "scp: lost connection"):
            self.assertTrue(ssh_session.link_error(msg), msg)
        for msg in ("root@192.168.2.1: Permission denied (publickey).",
                    "Host key verification failed.",
                    "WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED!\nConnection closed by 192.168.2.1",
                    "", "sh: md5sum: not found"):
            self.assertFalse(ssh_session.link_error(msg), msg)

    def test_silent_exit_255_is_a_link_failure(self):
        """At LogLevel=ERROR ssh prints nothing when its keepalive ends a silent link, or when a
        connection is cut after the connect: exit status 255 alone. Another exit status is not."""
        cp = subprocess.CompletedProcess
        self.assertTrue(ssh_session.link_failure(cp([], 255, "", "")))
        self.assertTrue(ssh_session.link_failure(cp([], 255, b"", b"\n")))
        self.assertFalse(ssh_session.link_failure(cp([], 1, "", "")))
        self.assertFalse(ssh_session.link_failure(cp([], 255, "", "Host key verification failed.")))
        results = iter([cp([], 255, "", ""), cp([], 0, "ok", "")])
        with mock.patch.object(ssh_session, "RETRY_PAUSE", 0.01), mock.patch("sys.stderr", io.StringIO()):
            self.assertEqual(ssh_session.retry_link(lambda: next(results), 30).returncode, 0)

    def test_wait_counted_from_the_first_failure(self):
        """A copy cut after 59 s still gets the whole wait"""
        clock = [1000.0]
        results = iter([(59, 255, "client_loop: send disconnect: Broken pipe"), (5, 0, "")])

        def attempt():
            took, rc, err = next(results)
            clock[0] += took
            return subprocess.CompletedProcess([], rc, "", err)

        with mock.patch.object(ssh_session.time, "monotonic", side_effect=lambda: clock[0]), \
             mock.patch.object(ssh_session.time, "sleep", side_effect=lambda t: clock.__setitem__(0, clock[0] + t)), \
             mock.patch("sys.stderr", io.StringIO()):
            r = ssh_session.retry_link(attempt, 60)
        self.assertEqual(r.returncode, 0)

    def down(self, logins: int) -> None:
        os.environ.update(FAKE_MODE="down", FAKE_DOWN=str(logins))

    def test_login_tried_again_while_the_link_is_down(self):
        self.down(2)
        s = ssh_session.Session(["ssh", "root@target"], login_wait=30)
        err = io.StringIO()
        with mock.patch.object(ssh_session, "RETRY_PAUSE", 0.01), mock.patch("sys.stderr", err):
            r = s.run("echo a")
        s.close()
        self.assertEqual((r.returncode, r.stdout), (0, "a\n"))
        self.assertEqual(self.logins(), ["exec sh"] * 3)
        self.assertIn("no link to the target", err.getvalue())

    def test_no_wait_one_login(self):
        """A Hub (login_wait 0) and reachable(): the failed login comes back at once"""
        self.down(5)
        r = self.session.run("echo a")
        self.assertEqual(r.returncode, 255)
        self.assertIn("Connection timed out", r.stderr)
        self.assertEqual(self.logins(), ["exec sh"])
        s = ssh_session.Session(["ssh", "root@target"], login_wait=30)
        self.assertEqual(s.run("echo a", login_wait=0).returncode, 255)
        self.assertEqual(len(self.logins()), 2)

    def test_link_down_longer_than_the_wait(self):
        self.down(1000)
        s = ssh_session.Session(["ssh", "root@target"], login_wait=0.1)
        with mock.patch.object(ssh_session, "RETRY_PAUSE", 0.02), mock.patch("sys.stderr", io.StringIO()):
            r = s.run("echo a")
        self.assertEqual(r.returncode, 255)
        self.assertGreater(len(self.logins()), 1)
        self.assertLess(len(self.logins()), 10)

    def test_refused_login_not_tried_again(self):
        os.environ["FAKE_MODE"] = "refuse"
        s = ssh_session.Session(["ssh", "root@target"], login_wait=30)
        with mock.patch.object(ssh_session, "RETRY_PAUSE", 0.01):
            r = s.run("echo a")
        self.assertEqual(r.returncode, 255)
        self.assertEqual(self.logins(), ["exec sh"])

    def test_command_cut_by_a_drop_not_run_again(self):
        """The session dropped in the middle of the command: it may have run, so it is not repeated"""
        s = ssh_session.Session(["ssh", "root@target"], login_wait=30)
        marks = pathlib.Path(self.tmp.name) / "ran"
        with mock.patch.object(ssh_session, "RETRY_PAUSE", 0.01):
            r = s.run(f"echo x >> {marks}; kill -9 $PPID")
        s.close()
        self.assertEqual(r.returncode, 255)
        self.assertEqual(marks.read_text(), "x\n")
        self.assertEqual(self.logins(), ["exec sh"])

    def test_retry_link_only_link_failures(self):
        results = iter([subprocess.CompletedProcess([], 1, "", "scp: lost connection"),
                        subprocess.CompletedProcess([], 1, "", "scp: /data/x: No space left on device")])
        with mock.patch.object(ssh_session, "RETRY_PAUSE", 0.01), mock.patch("sys.stderr", io.StringIO()):
            r = ssh_session.retry_link(lambda: next(results), 30, "scp", failed=lambda r: r.returncode != 0)
        self.assertIn("No space", r.stderr)   # tried twice: the second failure is not the link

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
