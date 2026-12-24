#!/usr/bin/env python3
"""remote/deploy_remote.py must not report success or restart the runtime after a failed upload.

The tool runs in-process with its ssh/scp calls replaced by a fake remote (no network):
files are "uploaded" into a dict, md5sum answers from it, and the restart command is
recorded. The ready-to-go check is not under test here and is replaced by True.
"""

from __future__ import annotations

import contextlib
import hashlib
import importlib.util
import io
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
TOOL = REPO_DIR / "remote" / "deploy_remote.py"
SETUP_TOOL = REPO_DIR / "remote" / "setup_remote.py"


def load_tool():
    spec = importlib.util.spec_from_file_location("deploy_remote_under_test", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def load_setup_tool():
    spec = importlib.util.spec_from_file_location("setup_remote_under_test", SETUP_TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class FakeRemote:
    def __init__(self, scp_fails=(), mv_fails=(), release="6.18.65-harmony"):
        self.release = release
        self.files: dict[str, bytes] = {}
        self.scp_fails = set(scp_fails)
        self.mv_fails = set(mv_fails)
        self.commands: list[str] = []

    def run_cmd(self, cmd, retry=True):
        tool = cmd[0]
        if tool == "scp":
            src, dst = cmd[-2], cmd[-1].split(":", 1)[1]
            if pathlib.Path(src).name in self.scp_fails:
                return subprocess.CompletedProcess(cmd, 1, "", "lost connection")
            self.files[dst] = pathlib.Path(src).read_bytes()
            return subprocess.CompletedProcess(cmd, 0, "", "")
        line = cmd[-1]
        self.commands.append(line)
        if line == "uname -a":
            return subprocess.CompletedProcess(cmd, 0, "Linux juniper armv5tejl\n", "")
        if line == "uname -r":
            return subprocess.CompletedProcess(cmd, 0, self.release + "\n", "")
        # the move into place: a .new that is there is moved, one already moved is not looked for again
        m = re.search(r"chmod \S+ (\S+)\.new.*mv -f \S+ ([^\s;]+)", line)
        if m:
            final = m.group(2)
            tmp = final + ".new"
            if tmp in self.files:
                if pathlib.PurePosixPath(final).name in self.mv_fails:
                    return subprocess.CompletedProcess(cmd, 1, "", "mv: No space left on device")
                self.files[final] = self.files.pop(tmp)
            if final not in self.files:
                return subprocess.CompletedProcess(cmd, 1, "", f"md5sum: {final}: No such file or directory")
            out = f"{hashlib.md5(self.files[final]).hexdigest()}  {final}\n" if "md5sum" in line else ""
            return subprocess.CompletedProcess(cmd, 0, out, "")
        if "init.sh stop" in line:
            return subprocess.CompletedProcess(cmd, 0, "RESTARTING\n", "")
        return subprocess.CompletedProcess(cmd, 0, "", "")

    @property
    def restarted(self) -> bool:
        return any("init.sh stop" in c for c in self.commands)


class DeployRemoteFailures(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = pathlib.Path(self.tmp.name)
        self.mod = load_tool()
        files = []
        for name in ("remote_ui", "remote_sync", "init.sh"):
            p = base / name
            p.write_bytes(f"content of {name}\n".encode())
            files.append(p)
        rcs = base / "rcS.local"
        rcs.write_text("#!/bin/sh\n")
        self.mod.DEPLOY_FILES = files
        self.mod.RCS_LOCAL_FILE = rcs
        self.mod.THEMES_DIR = base / "no_themes"
        self.mod.ready_to_go = lambda *a, **k: True

    def test_usb_text_failure_stops_before_runtime(self):
        for name in ("remote_bidi_v1", "remote_fonts_v1.bin"):
            with self.subTest(asset=name):
                src = pathlib.Path(self.tmp.name) / name
                src.write_bytes(b"text support asset")
                original = self.mod.DEPLOY_FILES[:]
                self.mod.DEPLOY_FILES.insert(0, src)
                remote = FakeRemote(scp_fails=(name,))
                code, output = self.deploy(remote)
                self.assertNotEqual(code, 0)
                self.assertNotIn("/data/remote_ui", remote.files)
                self.assertFalse(remote.restarted)
                self.assertIn("stopping before remote_ui", output)
                self.mod.DEPLOY_FILES = original

    def tearDown(self):
        self.tmp.cleanup()

    def deploy(self, remote: FakeRemote) -> tuple[int, str]:
        self.mod.run_cmd = remote.run_cmd
        out = io.StringIO()
        code = 0
        argv = sys.argv
        sys.argv = ["deploy_remote.py", "--no-sync"]
        try:
            with contextlib.redirect_stdout(out):
                self.mod.main()
        except SystemExit as e:
            code = int(e.code or 0)
        finally:
            sys.argv = argv
        return code, out.getvalue()

    def test_all_uploads_fail(self):
        remote = FakeRemote(scp_fails={"remote_ui", "remote_sync", "init.sh", "rcS.local"})
        code, out = self.deploy(remote)
        self.assertNotEqual(code, 0, out)
        self.assertNotIn("Deployment complete", out)
        self.assertFalse(remote.restarted, "the runtime must not be restarted after failed uploads")

    def test_failed_deploy_preserves_migration_hold(self):
        remote = FakeRemote(scp_fails={"remote_ui"})
        code, out = self.deploy(remote)
        self.assertNotEqual(code, 0, out)
        self.assertFalse(any("rm -f /mnt/data/kernel6/ui-upgrade-pending" in c for c in remote.commands))

    def test_failed_finalization_preserves_hold_and_does_not_restart(self):
        remote = FakeRemote()
        original = remote.run_cmd
        def fail_finalize(cmd, retry=True):
            if "chmod 755 /data/remote_*" in cmd[-1]:
                return subprocess.CompletedProcess(cmd, 1, "", "read-only file system")
            return original(cmd)
        remote.run_cmd = fail_finalize
        code, out = self.deploy(remote)
        self.assertNotEqual(code, 0, out)
        self.assertFalse(remote.restarted)
        self.assertFalse(any("rm -f /mnt/data/kernel6/ui-upgrade-pending" in c for c in remote.commands))

    def test_failed_hold_release_does_not_start_ui(self):
        remote = FakeRemote()
        original = remote.run_cmd
        def fail_release(cmd, retry=True):
            if "rm -f /mnt/data/kernel6/ui-upgrade-pending" in cmd[-1]:
                return subprocess.CompletedProcess(cmd, 1, "", "read-only file system")
            return original(cmd)
        remote.run_cmd = fail_release
        code, out = self.deploy(remote)
        self.assertNotEqual(code, 0, out)
        self.assertFalse(remote.restarted)

    def test_link_gone_stops_at_the_first_file(self):
        """A file that still fails on the link after its wait ends the deploy: the others would each
        wait in turn"""
        remote = FakeRemote(scp_fails={"remote_ui", "remote_sync", "init.sh", "rcS.local"})
        mod, original = self.mod, remote.run_cmd
        tried = []

        def gone(cmd, retry=True):
            if cmd[0] == "scp":
                tried.append(cmd)
                mod.link_lost = True
            return original(cmd, retry)
        remote.run_cmd = gone
        code, out = self.deploy(remote)
        self.assertNotEqual(code, 0, out)
        self.assertEqual(len(tried), 1)
        self.assertIn("the link to the remote is gone", out)
        self.assertFalse(remote.restarted)

    def test_install_step_fails(self):
        remote = FakeRemote(mv_fails={"remote_ui"})
        code, out = self.deploy(remote)
        self.assertNotEqual(code, 0, out)
        self.assertIn("remote_ui", out)
        self.assertFalse(remote.restarted)

    def test_good_deploy(self):
        remote = FakeRemote()
        code, out = self.deploy(remote)
        self.assertEqual(code, 0, out)
        self.assertIn("Deployment complete", out)
        self.assertTrue(remote.restarted)
        release = next(i for i, c in enumerate(remote.commands) if "rm -f /mnt/data/kernel6/ui-upgrade-pending" in c)
        restart = next(i for i, c in enumerate(remote.commands) if "init.sh stop" in c)
        self.assertLess(release, restart)
        # the BusyBox feeder rcS starts while the UI is held must go also when init.sh exists, or
        # it holds /dev/watchdog and the deploy reboots instead of hot-restarting remote_ui
        cmd = remote.commands[restart]
        then = cmd[cmd.index("init.sh stop"):cmd.index("else ")]
        self.assertIn("killall -9 watchdog", then)
        self.assertLess(cmd.index("killall -9 watchdog"), cmd.index("WDT_HELD=0"))
        self.assertFalse(any("rm -f /mnt/data/kernel6/no-ui" in c for c in remote.commands))
        self.assertEqual(remote.files["/data/remote_ui"], b"content of remote_ui\n")


    def stock_kernel_files(self, platform: str) -> pathlib.Path:
        """A bin/ with this platform and a busybox_stock"""
        base = pathlib.Path(self.tmp.name)
        (base / "platform").write_text(platform + "\n")
        stock = base / "busybox_stock"
        stock.write_bytes(b"stock busybox\n")
        self.mod.BIN_DIR, self.mod.STOCK_BUSYBOX = base, stock
        return stock

    def test_stock_kernel_gets_no_time64_runtime(self):
        # v4-time64 binaries cannot run on 2.6.37: only the scripts and busybox_stock go there
        self.stock_kernel_files("v4-time64")
        remote = FakeRemote(release="2.6.37-ge384483")
        code, out = self.deploy(remote)
        self.assertEqual(code, 0, out)
        self.assertNotIn("/data/remote_ui", remote.files)
        self.assertNotIn("/data/remote_sync", remote.files)
        self.assertEqual(remote.files["/data/busybox"], b"stock busybox\n")
        self.assertIn("/data/init.sh", remote.files)
        self.assertIn("install_remote_kernel6.py", out)
        self.assertFalse(remote.restarted)
        # a remote in use today keeps its older remote_ui: making the stock UI executable would
        # start it beside remote_ui at the next boot; rcS.local makes it executable when needed
        sent = "\n".join(remote.commands)
        self.assertNotIn("/opt/luadraws/luadraws", sent)
        self.assertNotIn("/data/platform", sent)

    def test_6_18_kernel_gets_the_runtime(self):
        self.stock_kernel_files("v4-time64")
        remote = FakeRemote(release="6.18.65-harmony")
        code, out = self.deploy(remote)
        self.assertEqual(code, 0, out)
        self.assertIn("/data/remote_ui", remote.files)

    def test_v4_build_on_stock_kernel_gets_the_runtime(self):
        self.stock_kernel_files("v4")
        remote = FakeRemote(release="2.6.37-ge384483")
        code, out = self.deploy(remote)
        self.assertEqual(code, 0, out)
        self.assertIn("/data/remote_ui", remote.files)

    def test_kernel_too_old(self):
        self.assertTrue(self.mod.kernel_too_old("2.6.37-ge384483", "v4-time64"))
        self.assertTrue(self.mod.kernel_too_old("2.6.37-ge384483", ""))
        self.assertFalse(self.mod.kernel_too_old("2.6.37-ge384483", "v4"))
        self.assertFalse(self.mod.kernel_too_old("6.18.65-harmony", "v4-time64"))
        self.assertTrue(self.mod.kernel_too_old("", "v4-time64"))
        self.assertFalse(self.mod.kernel_too_old("", "v4"))


class LinkDrops(unittest.TestCase):
    """run_cmd: an ssh or scp that the remote's USB link broke runs again (#1114)"""

    def setUp(self):
        self.mod = load_tool()

    def run_with(self, cmd, results, **kw):
        calls = []

        def fake_run(c, **_):
            calls.append(c)
            return results.pop(0)

        with mock.patch.object(self.mod.subprocess, "run", side_effect=fake_run), \
             mock.patch.object(self.mod.ssh_session, "RETRY_PAUSE", 0.01), \
             contextlib.redirect_stderr(io.StringIO()):
            return self.mod.run_cmd(cmd, **kw), calls

    def test_ssh_login_on_a_dropped_link_runs_again(self):
        timed_out = subprocess.CompletedProcess([], 255, "", "ssh: connect to host 192.168.2.1 port 22: Connection timed out")
        res, calls = self.run_with(["ssh", "root@192.168.2.1", "uname -a"],
                                   [timed_out, subprocess.CompletedProcess([], 0, "Linux\n", "")])
        self.assertEqual((res.returncode, len(calls)), (0, 2))

    def test_scp_lost_connection_runs_again(self):
        lost = subprocess.CompletedProcess([], 1, "", "scp: lost connection")
        res, calls = self.run_with(["scp", "a", "root@192.168.2.1:/data/a.new"],
                                   [lost, subprocess.CompletedProcess([], 0, "", "")])
        self.assertEqual((res.returncode, len(calls)), (0, 2))

    def test_other_failures_once(self):
        for cmd, failure in ((["ssh", "t", "md5sum x"], subprocess.CompletedProcess([], 1, "", "Connection refused")),
                             (["ssh", "t", "x"], subprocess.CompletedProcess([], 255, "", "Permission denied (publickey).")),
                             (["scp", "a", "t:b"], subprocess.CompletedProcess([], 1, "", "No space left on device"))):
            with self.subTest(cmd=cmd):
                res, calls = self.run_with(cmd, [failure])
                self.assertEqual(len(calls), 1)

    def test_restart_once(self):
        timed_out = subprocess.CompletedProcess([], 255, "", "Connection timed out")
        res, calls = self.run_with(["ssh", "t", "init.sh stop"], [timed_out], retry=False)
        self.assertEqual((res.returncode, len(calls)), (255, 1))

    def test_restart_tried_again_only_when_it_never_connected(self):
        never = subprocess.CompletedProcess([], 255, "", "ssh: connect to host 192.168.2.1 port 22: Connection timed out")
        res, calls = self.run_with(["ssh", "t", "init.sh stop"],
                                   [never, subprocess.CompletedProcess([], 0, "RESTARTING\n", "")], retry="connect")
        self.assertEqual((res.returncode, len(calls)), (0, 2))
        for cut in ("client_loop: send disconnect: Broken pipe", ""):
            with self.subTest(stderr=cut):
                res, calls = self.run_with(["ssh", "t", "init.sh stop"],
                                           [subprocess.CompletedProcess([], 255, "", cut)], retry="connect")
                self.assertEqual((res.returncode, len(calls)), (255, 1))

    def test_silent_drop_runs_again(self):
        """At LogLevel=ERROR ssh says nothing when its keepalive ends a silent link: exit 255 alone"""
        res, calls = self.run_with(["ssh", "t", "md5sum x"], [subprocess.CompletedProcess([], 255, "", ""),
                                                             subprocess.CompletedProcess([], 0, "x\n", "")])
        self.assertEqual((res.returncode, len(calls)), (0, 2))

    def test_link_gone_later_steps_do_not_wait(self):
        self.mod.LINK_WAIT = 0.05
        silent = subprocess.CompletedProcess([], 255, "", "")
        res, calls = self.run_with(["ssh", "t", "x"], [silent] * 50)
        self.assertGreater(len(calls), 1)
        self.assertTrue(self.mod.link_lost)
        res, calls = self.run_with(["scp", "a", "t:b"], [subprocess.CompletedProcess([], 1, "", "lost connection")])
        self.assertEqual(len(calls), 1)

    def test_link_back_waits_again(self):
        """A step that may fail used up its wait, then the link came back: later drops wait again"""
        self.mod.LINK_WAIT = 0.05
        silent = subprocess.CompletedProcess([], 255, "", "")
        self.run_with(["ssh", "t", "md5sum x"], [silent] * 50)
        self.assertTrue(self.mod.link_lost)
        res, calls = self.run_with(["ssh", "t", "x"], [subprocess.CompletedProcess([], 0, "", "")])
        self.assertFalse(self.mod.link_lost)
        self.mod.LINK_WAIT = 30
        res, calls = self.run_with(["scp", "a", "t:b"], [subprocess.CompletedProcess([], 1, "", "lost connection"),
                                                         subprocess.CompletedProcess([], 0, "", "")])
        self.assertEqual((res.returncode, len(calls)), (0, 2))
        # a failure that is not the link also shows the link works
        self.mod.LINK_WAIT = 0.05
        self.run_with(["ssh", "t", "x"], [silent] * 50)
        self.run_with(["scp", "a", "t:b"], [subprocess.CompletedProcess([], 1, "", "No space left on device")])
        self.assertFalse(self.mod.link_lost)

    def test_first_probe_short_wait(self):
        self.assertLess(self.mod.FIRST_LINK_WAIT, self.mod.LINK_WAIT)

    def test_move_into_place_safe_to_repeat(self):
        """The link drops after the move ran, and run_cmd runs it again: the real command, with the local
        sh in a folder standing in for /data, must still find the file in place"""
        d = pathlib.Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, d)
        src = d / "remote_ui"
        src.write_bytes(b"ui")
        final = d / "data_remote_ui"
        runs = []
        real_run = subprocess.run   # the patch below replaces it in the one subprocess module

        def remote(cmd, **_):
            if cmd[0] == "scp":
                shutil.copy(cmd[-2], cmd[-1].split(":", 1)[1])
                return subprocess.CompletedProcess(cmd, 0, "", "")
            res = real_run(["sh", "-c", cmd[-1]], capture_output=True, text=True)
            runs.append(res.returncode)
            if len(runs) == 1:   # it ran, then the link dropped
                return subprocess.CompletedProcess(cmd, 255, "", "client_loop: send disconnect: Broken pipe")
            return res

        with mock.patch.object(self.mod.subprocess, "run", side_effect=remote), \
             mock.patch.object(self.mod.ssh_session, "RETRY_PAUSE", 0.01), \
             contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            got = self.mod.deploy_file_if_changed(src, str(final), "t", [], [], {})
        self.assertEqual(got, self.mod.INSTALLED)
        self.assertEqual(runs, [0, 0])
        self.assertEqual(final.read_bytes(), b"ui")
        self.assertFalse(pathlib.Path(f"{final}.new").exists())


class ReadyToGoTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = pathlib.Path(self.tmp.name)
        self.mod = load_tool()
        self.bin_dir = base / "bin"
        self.bin_dir.mkdir()
        self.bb_bytes = b"fake-arm-busybox"
        (self.bin_dir / "busybox").write_bytes(self.bb_bytes)
        (self.bin_dir / "remote_ui").write_bytes(b"ui")
        (self.bin_dir / "remote_sync").write_bytes(b"sync")
        themes = self.bin_dir / "themes" / "dark"
        themes.mkdir(parents=True)
        (themes / "theme.json").write_text('{"name": "dark"}\n')
        self.mod.BIN_DIR = self.bin_dir
        self.mod.THEMES_DIR = self.bin_dir / "themes"
        self.mod.DEPLOY_FILES = [self.bin_dir / n for n in ("busybox", "remote_ui", "remote_sync")]
        self.mod.REQUIRED_FILES = [self.bin_dir / n for n in ("remote_ui", "remote_sync", "busybox")]

    def tearDown(self):
        self.tmp.cleanup()

    def _df_output(self) -> bytes:
        return (
            b"arch=armv5tejl\n"
            b"tar=ok\n"
            b"df=\n"
            b"Filesystem 1K-blocks Used Available Use% Mounted on\n"
            b"ubi0:data 30000 5000 25000 17% /data\n"
        )

    def test_staging_uses_input_bytes_and_long_timeout(self):
        run_with_input_calls = []
        run_calls = []

        def fake_run_with_input(cmd, data, timeout=120):
            run_with_input_calls.append((cmd, data, timeout))
            return subprocess.CompletedProcess(cmd, 0, b"", b"")

        def fake_run(cmd, **kwargs):
            run_calls.append((cmd, kwargs))
            return subprocess.CompletedProcess(cmd, 0, self._df_output(), b"")

        out = io.StringIO()
        with mock.patch.object(self.mod.ssh_hostkeys, "run_with_input", side_effect=fake_run_with_input), \
             mock.patch.object(self.mod.subprocess, "run", side_effect=fake_run), \
             contextlib.redirect_stdout(out):
            ok = self.mod.ready_to_go("root@192.168.2.1", [], [], {})

        self.assertTrue(ok, out.getvalue())
        stage_cmd, stage_data, stage_timeout = run_with_input_calls[0]
        self.assertIn("cat > /tmp/busybox", stage_cmd[-1])
        self.assertEqual(stage_data, self.bb_bytes)
        self.assertGreaterEqual(stage_timeout, 120)
        # the check only reads; the /tmp copy goes in its own step after the answer
        self.assertEqual(len(run_calls), 2)
        self.assertNotIn("rm -f", run_calls[0][0][-1])
        self.assertEqual(run_calls[1][0][-1], "rm -f /tmp/busybox")

    def test_check_cut_after_it_ran_is_repeated_with_the_copy_still_there(self):
        """The link drops after the check ran, before its answer: the second run still finds /tmp/busybox"""
        run_calls = []

        def fake_run(cmd, **kwargs):
            run_calls.append(cmd[-1])
            if len(run_calls) == 1:
                return subprocess.CompletedProcess(cmd, 255, b"", b"")
            return subprocess.CompletedProcess(cmd, 0, self._df_output(), b"")

        out = io.StringIO()
        with mock.patch.object(self.mod.ssh_hostkeys, "run_with_input",
                               return_value=subprocess.CompletedProcess([], 0, b"", b"")), \
             mock.patch.object(self.mod.subprocess, "run", side_effect=fake_run), \
             mock.patch.object(self.mod.ssh_session, "RETRY_PAUSE", 0.01), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
            ok = self.mod.ready_to_go("root@192.168.2.1", [], [], {})
        self.assertTrue(ok, out.getvalue())
        self.assertEqual(run_calls[0], run_calls[1])
        self.assertNotIn("rm -f", run_calls[0])
        self.assertEqual(run_calls[2:], ["rm -f /tmp/busybox"])

    def test_failed_cleanup_after_the_check_does_not_stop_the_deploy(self):
        """The rm of /tmp/busybox gets no answer, or the link is down: one try, still ready to go"""
        for fails in ("timeout", "link down"):
            run_calls = []

            def fake_run(cmd, **kwargs):
                run_calls.append(cmd[-1])
                if cmd[-1] == "rm -f /tmp/busybox":
                    if fails == "timeout":
                        raise subprocess.TimeoutExpired(cmd, kwargs.get("timeout"))
                    return subprocess.CompletedProcess(cmd, 255, b"", b"")
                return subprocess.CompletedProcess(cmd, 0, self._df_output(), b"")

            out = io.StringIO()
            with self.subTest(fails), \
                 mock.patch.object(self.mod.ssh_hostkeys, "run_with_input",
                                   return_value=subprocess.CompletedProcess([], 0, b"", b"")), \
                 mock.patch.object(self.mod.subprocess, "run", side_effect=fake_run), \
                 contextlib.redirect_stdout(out):
                self.assertTrue(self.mod.ready_to_go("root@192.168.2.1", [], [], {}), out.getvalue())
                self.assertEqual(run_calls[1:], ["rm -f /tmp/busybox"])

    def test_staging_timeout_fresh_remote_no_bogus_errors(self):
        run_calls = []

        def fake_run_with_input(cmd, data, timeout=120):
            raise subprocess.TimeoutExpired(cmd, timeout)

        def fake_run(cmd, **kwargs):
            run_calls.append((cmd, kwargs))
            if "rm -f /tmp/busybox" == cmd[-1]:
                return subprocess.CompletedProcess(cmd, 0, b"", b"")
            return subprocess.CompletedProcess(cmd, 0, b"arch=armv5tejl\ndf=\n", b"")

        out = io.StringIO()
        with mock.patch.object(self.mod.ssh_hostkeys, "run_with_input", side_effect=fake_run_with_input), \
             mock.patch.object(self.mod.subprocess, "run", side_effect=fake_run), \
             contextlib.redirect_stdout(out):
            ok = self.mod.ready_to_go("root@192.168.2.1", [], [], {})

        text = out.getvalue()
        self.assertFalse(ok, text)
        self.assertIn("Copying busybox to the remote's /tmp failed", text)
        self.assertNotIn("has no working tar applet", text)
        self.assertNotIn("stock BusyBox lacks df", text)
        self.assertNotIn("unpacked with the new", text)
        self.assertEqual(run_calls[0][0][-1], "rm -f /tmp/busybox")
        probe_cmd = run_calls[1][0][-1]
        self.assertNotIn("/tmp/busybox tar", probe_cmd)
        self.assertEqual(run_calls[2][0][-1], "rm -f /tmp/busybox")   # after the check's answer

    def test_staging_failure_with_existing_data_busybox(self):
        run_calls = []

        def fake_run_with_input(cmd, data, timeout=120):
            return subprocess.CompletedProcess(cmd, 1, b"", b"write error")

        def fake_run(cmd, **kwargs):
            run_calls.append((cmd, kwargs))
            if cmd[-1] == "rm -f /tmp/busybox":
                return subprocess.CompletedProcess(cmd, 0, b"", b"")
            return subprocess.CompletedProcess(
                cmd, 0,
                b"arch=armv5tejl\ndf=\nFilesystem 1K-blocks Used Available Use% Mounted on\nubi0:data 30000 5000 25000 17% /data\n",
                b"",
            )

        out = io.StringIO()
        with mock.patch.object(self.mod.ssh_hostkeys, "run_with_input", side_effect=fake_run_with_input), \
             mock.patch.object(self.mod.subprocess, "run", side_effect=fake_run), \
             contextlib.redirect_stdout(out):
            ok = self.mod.ready_to_go("root@192.168.2.1", [], [], {"/data/busybox": "oldmd5"})

        text = out.getvalue()
        self.assertFalse(ok, text)
        self.assertIn("Copying busybox to the remote's /tmp failed", text)
        self.assertIn("/data 25000 KB free", text)
        self.assertNotIn("has no working tar applet", text)
        self.assertNotIn("stock BusyBox lacks df", text)
        self.assertEqual(run_calls[0][0][-1], "rm -f /tmp/busybox")
        probe_cmd = run_calls[1][0][-1]
        self.assertIn("/data/busybox df -k /data", probe_cmd)
        self.assertEqual(run_calls[2][0][-1], "rm -f /tmp/busybox")   # after the check's answer

    def test_setup_remote_stage_busybox_cleans_up_on_timeout(self):
        setup_mod = load_setup_tool()
        run_with_input_calls = []
        run_calls = []

        def fake_run_with_input(cmd, data, timeout=120):
            run_with_input_calls.append((cmd, data, timeout))
            raise subprocess.TimeoutExpired(cmd, timeout)

        def fake_run(cmd, **kwargs):
            run_calls.append((cmd, kwargs))
            return subprocess.CompletedProcess(cmd, 0, "", "")

        out = io.StringIO()
        with mock.patch.object(setup_mod.ssh_hostkeys, "run_with_input", side_effect=fake_run_with_input), \
             mock.patch.object(setup_mod.subprocess, "run", side_effect=fake_run), \
             contextlib.redirect_stdout(out):
            staged = setup_mod.stage_busybox(["ssh", "root@192.168.2.1"], self.bin_dir / "busybox")

        self.assertEqual(staged, "")
        self.assertEqual(run_with_input_calls[0][1], self.bb_bytes)
        self.assertGreaterEqual(run_with_input_calls[0][2], 120)
        self.assertEqual(run_calls[0][0][-1], "rm -f /tmp/busybox")

    def test_setup_remote_stage_busybox_skips_duplicate_rm_on_copy_error(self):
        setup_mod = load_setup_tool()
        run_calls = []

        def fake_run(cmd, **kwargs):
            run_calls.append((cmd, kwargs))
            return subprocess.CompletedProcess(cmd, 0, "", "")

        out = io.StringIO()
        with mock.patch.object(setup_mod.ssh_hostkeys, "run_with_input", return_value=subprocess.CompletedProcess(["ssh"], 1, b"", b"No space left on device")), \
             mock.patch.object(setup_mod.subprocess, "run", side_effect=fake_run), \
             contextlib.redirect_stdout(out):
            staged = setup_mod.stage_busybox(["ssh", "root@192.168.2.1"], self.bin_dir / "busybox")

        self.assertEqual(staged, "")
        self.assertIn("No space left on device", out.getvalue())
        self.assertEqual([c[0][-1] for c in run_calls], ["rm -f /tmp/busybox"])


class HubBusyboxStagingTests(unittest.TestCase):
    """deploy_hub, backup_hub, and restore_stock stage /tmp/busybox via ssh_hostkeys and clean up on failure."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.tmp.name)
        self.bb = self.base / "busybox"
        self.bb.write_bytes(b"fake-mips-busybox")
        self.kh = self.base / "known_hosts"
        self.env_patch = mock.patch.dict(os.environ, {"HARMONY_KNOWN_HOSTS": str(self.kh)})
        self.env_patch.start()

    def tearDown(self):
        self.env_patch.stop()
        self.tmp.cleanup()

    def _load(self, rel: str, name: str):
        spec = importlib.util.spec_from_file_location(name, REPO_DIR / rel)
        mod = importlib.util.module_from_spec(spec)
        sys.modules[name] = mod
        spec.loader.exec_module(mod)
        return mod

    def test_deploy_hub_staging_failure_cleans_tmp_busybox(self):
        mod = self._load("build/deploy_hub.py", "deploy_hub_stage_test")
        bin_dir = self.base / "hub_bin"
        bin_dir.mkdir()
        (bin_dir / "busybox").write_bytes(self.bb.read_bytes())
        d = mod.HubDeployer(hub_host="hub.invalid", no_backup=True, webui_only=True, skip_kernel_check=True)
        d.bin_dir = bin_dir

        def fake_ssh(cmd):
            if cmd == "uname -m":
                return subprocess.CompletedProcess(cmd, 0, "mips\n", "")
            if cmd == "uname -r":
                return subprocess.CompletedProcess(cmd, 0, "6.18.65-harmony\n", "")
            if "df -k" in cmd:
                return subprocess.CompletedProcess(cmd, 1, "", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.run_ssh = fake_ssh
        run_calls = []

        def fake_run(cmd, **kwargs):
            run_calls.append(cmd)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        with mock.patch.object(mod.ssh_hostkeys, "run_with_input", side_effect=subprocess.TimeoutExpired(["ssh"], 120)), \
             mock.patch.object(mod.subprocess, "run", side_effect=fake_run), \
             mock.patch.object(d, "build_web", return_value=True), \
             mock.patch.object(d, "deploy_webui_files", return_value=True), \
             contextlib.redirect_stdout(io.StringIO()), \
             contextlib.redirect_stderr(io.StringIO()):
            d.deploy()

        self.assertFalse(d.staged_ram_bb)
        self.assertTrue(any(c[-1] == "rm -f /tmp/busybox" for c in run_calls))

    def test_backup_hub_staging_failure_cleans_tmp_busybox(self):
        mod = self._load("tools/backup_hub.py", "backup_hub_stage_test")
        fake_repo = self.base / "repo"
        (fake_repo / "payload" / "bin").mkdir(parents=True)
        (fake_repo / "payload" / "bin" / "busybox_stock").write_bytes(self.bb.read_bytes())
        run_calls = []

        def fake_run(cmd, **kwargs):
            run_calls.append(cmd)
            if cmd[-1] == "uname -m":
                return subprocess.CompletedProcess(cmd, 0, "mips\n", "")
            if "test -x /cache/bin/busybox" in cmd[-1] or "test -x /data/harmony/bin/busybox" in cmd[-1]:
                return subprocess.CompletedProcess(cmd, 1, "", "")
            if "tar -cf - /etc/passwd" in cmd[-1]:   # the check that tar reads a file
                return subprocess.CompletedProcess(cmd, 1, "", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        with mock.patch.object(mod, "hub_tag", return_value="001122334455"), \
             mock.patch.object(mod.ssh_hostkeys, "run_with_input", side_effect=subprocess.TimeoutExpired(["ssh"], 120)), \
             mock.patch.object(mod.subprocess, "run", side_effect=fake_run), \
             contextlib.redirect_stdout(io.StringIO()):
            ok = mod.backup_hub(hub_host="hub.invalid", backup_dir=self.base / "bk", repo_root=fake_repo)

        self.assertFalse(ok)
        self.assertTrue(any(c[-1] == "rm -f /tmp/busybox" for c in run_calls))

    def test_restore_stock_staging_failure_cleans_tmp_busybox(self):
        mod = self._load("tools/restore_stock.py", "restore_stock_stage_test")
        run_calls = []

        def fake_run(cmd, **kwargs):
            run_calls.append(cmd)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        def fake_ssh(target, cmd, opts, timeout=30):
            if cmd == "uname -m":
                return subprocess.CompletedProcess(cmd, 0, "mips\n", "")
            if cmd == "uname -r":
                return subprocess.CompletedProcess(cmd, 0, "2.6.31-stock\n", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        out = io.StringIO()
        # restore_stock stages through root_hub_usb.stage_stock_busybox, which looks up the local copy
        with mock.patch.object(mod, "run_ssh_cmd", side_effect=fake_ssh), \
             mock.patch.object(mod, "stock_resources_to_add", return_value=None), \
             mock.patch.object(sys.modules["tools.root_hub_usb"], "find_busybox_binary", return_value=self.bb), \
             mock.patch.object(mod.ssh_hostkeys, "run_with_input", return_value=subprocess.CompletedProcess(["ssh"], 1, b"", b"No space left on device")), \
             mock.patch.object(mod.subprocess, "run", side_effect=fake_run), \
             mock.patch.object(mod.time, "sleep"), \
             contextlib.redirect_stdout(out), \
             self.assertRaises(RuntimeError) as ctx:
            mod.restore_stock_configuration("hub.invalid", None, self.base / "bk.tar", False, ["cache/x"])

        self.assertIn("nothing was restored", str(ctx.exception))
        self.assertIn("No space left on device", out.getvalue())
        self.assertTrue(any(c[-1] == "rm -f /tmp/busybox" for c in run_calls))

    def test_root_hub_usb_staging_failure_cleans_and_reports_stderr(self):
        mod = self._load("tools/root_hub_usb.py", "root_hub_usb_stage_test")
        run_calls = []

        def fake_run(cmd, **kwargs):
            run_calls.append(cmd)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        out = io.StringIO()
        with mock.patch.object(mod, "REPO_DIR", self.base), \
             mock.patch.object(mod, "find_busybox_binary", return_value=self.bb), \
             mock.patch.object(mod.ssh_hostkeys, "run_with_input", return_value=subprocess.CompletedProcess(["ssh"], 1, b"", b"disk full")), \
             mock.patch.object(mod.subprocess, "run", side_effect=fake_run), \
             contextlib.redirect_stdout(out):
            res = mod.backup_stock_partitions("hub.invalid", self.base / "missing_key")

        self.assertIsNone(res)
        self.assertIn("disk full", out.getvalue())
        self.assertTrue(any(c[-1] == "rm -f /tmp/busybox" for c in run_calls))

    def test_root_hub_lan_staging_failure_cleans_and_reports_stderr(self):
        mod = self._load("tools/root_hub_lan.py", "root_hub_lan_stage_test")
        run_calls = []

        def fake_run(cmd, **kwargs):
            run_calls.append(cmd)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        out = io.StringIO()
        with mock.patch.object(mod, "REPO_DIR", self.base), \
             mock.patch.object(mod, "find_busybox_binary", return_value=self.bb), \
             mock.patch.object(mod.ssh_hostkeys, "run_with_input", return_value=subprocess.CompletedProcess(["ssh"], 1, b"", b"disk full")), \
             mock.patch.object(mod.subprocess, "run", side_effect=fake_run), \
             contextlib.redirect_stdout(out):
            res = mod.backup_stock_partitions("hub.invalid", self.base / "missing_key")

        self.assertIsNone(res)
        self.assertIn("disk full", out.getvalue())
        self.assertTrue(any(c[-1] == "rm -f /tmp/busybox" for c in run_calls))

    def test_install_kernel6_push_uses_run_with_input(self):
        mod = self._load("tools/install_kernel6.py", "install_kernel6_push_test")
        hub = mod.Hub("hub.invalid", None)
        calls = []

        def fake_run_with_input(cmd, data, timeout=120, sent=None):
            calls.append((cmd, data, timeout))
            sent(len(data))   # the upload's count (tools/progress.py)
            return subprocess.CompletedProcess(cmd, 0, b"", b"")

        payload = b"kernel-image-bytes"
        expected_md5 = hashlib.md5(payload).hexdigest()
        with mock.patch.object(mod.ssh_hostkeys, "run_with_input", side_effect=fake_run_with_input), \
             mock.patch.object(hub, "run", return_value=f"{expected_md5}  /cache/img\n"):
            hub.push(payload, "/cache/img")

        self.assertEqual(len(calls), 1)
        self.assertIn("cat > '/cache/img'", calls[0][0][-1])
        self.assertEqual(calls[0][1], payload)
        self.assertEqual(calls[0][2], 900)

    def test_deploy_remote_themes_use_run_with_input(self):
        mod = load_tool()
        theme = self.base / "themes" / "dark"
        theme.mkdir(parents=True)
        (theme / "theme.json").write_text('{"name": "dark"}\n')
        mod.THEMES_DIR = self.base / "themes"
        mod.DEPLOY_FILES = []
        mod.RCS_LOCAL_FILE = self.base / "no_rcS"
        mod.ready_to_go = lambda *a, **k: True
        # a v4 runtime: a v4-time64 one is refused on this stock-kernel remote (kernel_too_old)
        (self.base / "platform").write_text("v4\n")
        mod.BIN_DIR = self.base
        calls = []

        def fake_run_cmd(cmd, retry=True):
            line = cmd[-1]
            if line == "uname -a":
                return subprocess.CompletedProcess(cmd, 0, "Linux juniper armv5tejl\n", "")
            if "init.sh stop" in line:
                return subprocess.CompletedProcess(cmd, 0, "RESTARTING\n", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        def fake_run_with_input(cmd, data, timeout=120):
            calls.append((cmd, data, timeout))
            return subprocess.CompletedProcess(cmd, 0, b"", b"")

        out = io.StringIO()
        with mock.patch.object(mod, "run_cmd", side_effect=fake_run_cmd), \
             mock.patch.object(mod.subprocess, "run", side_effect=AssertionError("unexpected subprocess call")), \
             mock.patch.object(mod.ssh_hostkeys, "run_with_input", side_effect=fake_run_with_input), \
             mock.patch.object(sys, "argv", ["deploy_remote.py", "--no-sync"]), \
             contextlib.redirect_stdout(out):
            mod.main()

        self.assertEqual(len(calls), 1)
        self.assertIn("/data/busybox tar -xf -", calls[0][0][-1])
        self.assertEqual(calls[0][2], 300)

    def test_deploy_remote_theme_timeout_does_not_restart(self):
        mod = load_tool()
        theme = self.base / "themes" / "dark"
        theme.mkdir(parents=True)
        (theme / "theme.json").write_text('{"name": "dark"}\n')
        mod.THEMES_DIR = self.base / "themes"
        mod.DEPLOY_FILES = []
        mod.RCS_LOCAL_FILE = self.base / "no_rcS"
        mod.ready_to_go = lambda *a, **k: True
        # a v4 runtime: a v4-time64 one is refused on this stock-kernel remote (kernel_too_old)
        (self.base / "platform").write_text("v4\n")
        mod.BIN_DIR = self.base
        commands = []

        def fake_run_cmd(cmd, retry=True):
            commands.append(cmd[-1])
            if cmd[-1] == "uname -a":
                return subprocess.CompletedProcess(cmd, 0, "Linux juniper armv5tejl\n", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        out = io.StringIO()
        with mock.patch.object(mod, "run_cmd", side_effect=fake_run_cmd), \
             mock.patch.object(mod.subprocess, "run", side_effect=AssertionError("unexpected subprocess call")), \
             mock.patch.object(mod.ssh_hostkeys, "run_with_input", side_effect=subprocess.TimeoutExpired(["ssh"], 300)), \
             mock.patch.object(sys, "argv", ["deploy_remote.py", "--no-sync"]), \
             contextlib.redirect_stdout(out), \
             self.assertRaises(SystemExit) as cm:
            mod.main()

        self.assertEqual(cm.exception.code, 1)
        self.assertIn("timed out after 300s", out.getvalue())
        self.assertFalse(any("init.sh stop" in c for c in commands))

    def test_deploy_remote_factory_reset_uses_run_with_input(self):
        mod = load_tool()
        script = self.base / "factory_reset.sh"
        script.write_bytes(b"#!/bin/sh\necho ok\n")
        mod.SCRIPT_DIR = self.base
        calls = []

        def fake_run_cmd(cmd, retry=True):
            return subprocess.CompletedProcess(cmd, 0, "Linux juniper armv5tejl\n", "")

        def fake_run_with_input(cmd, data, timeout=120):
            calls.append((cmd, data, timeout))
            return subprocess.CompletedProcess(cmd, 0, b"factory-reset-steps-done\n", b"")

        out = io.StringIO()
        with mock.patch.object(mod, "run_cmd", side_effect=fake_run_cmd), \
             mock.patch.object(mod.subprocess, "run", side_effect=AssertionError("unexpected subprocess call")), \
             mock.patch.object(mod.ssh_hostkeys, "run_with_input", side_effect=fake_run_with_input), \
             mock.patch("builtins.input", return_value="RESET"), \
             mock.patch.object(sys, "argv", ["deploy_remote.py", "--factory-reset"]), \
             contextlib.redirect_stdout(out), \
             self.assertRaises(SystemExit) as cm:
            mod.main()

        self.assertEqual(cm.exception.code, 0)
        self.assertEqual(len(calls), 1)
        self.assertEqual(calls[0][1], b"#!/bin/sh\necho ok\n")
        self.assertEqual(calls[0][2], 120)

    def test_deploy_remote_factory_reset_timeout_reports_recovery_guidance(self):
        mod = load_tool()
        script = self.base / "factory_reset.sh"
        script.write_bytes(b"#!/bin/sh\necho ok\n")
        mod.SCRIPT_DIR = self.base

        def fake_run_cmd(cmd, retry=True):
            return subprocess.CompletedProcess(cmd, 0, "Linux juniper armv5tejl\n", "")

        out = io.StringIO()
        with mock.patch.object(mod, "run_cmd", side_effect=fake_run_cmd), \
             mock.patch.object(mod.subprocess, "run", side_effect=AssertionError("unexpected subprocess call")), \
             mock.patch.object(mod.ssh_hostkeys, "run_with_input", side_effect=subprocess.TimeoutExpired(["ssh"], 120)), \
             mock.patch("builtins.input", return_value="RESET"), \
             mock.patch.object(sys, "argv", ["deploy_remote.py", "--factory-reset"]), \
             contextlib.redirect_stdout(out), \
             self.assertRaises(SystemExit) as cm:
            mod.main()

        text = out.getvalue()
        self.assertEqual(cm.exception.code, 1)
        self.assertIn("timed out after 120s\n", text)
        self.assertIn("stopped waiting", text)
        self.assertIn("reboots by itself", text)
        self.assertIn("power-cycle", text)

    def test_tools_factory_reset_uses_run_with_input_and_handles_timeout(self):
        mod = self._load("tools/factory_reset.py", "factory_reset_tool_test")
        script = self.base / "factory_reset.sh"
        payload = b"#!/bin/sh\necho reset\n"
        script.write_bytes(payload)
        calls = []

        def fake_run_with_input(cmd, data, timeout=120):
            calls.append((cmd, data, timeout))
            raise subprocess.TimeoutExpired(cmd, timeout)

        out = io.StringIO()
        with mock.patch.object(mod, "reset_script_path", return_value=script), \
             mock.patch.object(mod.subprocess, "run", side_effect=AssertionError("unexpected subprocess call")), \
             mock.patch.object(mod.ssh_hostkeys, "run_with_input", side_effect=fake_run_with_input), \
             contextlib.redirect_stdout(out):
            ok = mod.run_reset_script("root@192.168.2.1", "remote", [])

        self.assertEqual(len(calls), 1)
        self.assertEqual(calls[0][1], payload)
        self.assertEqual(calls[0][2], 120)
        self.assertIn(hashlib.md5(payload).hexdigest(), calls[0][0][-1])
        text = out.getvalue()
        self.assertFalse(ok)
        self.assertIn("timed out after 120s\n", text)
        self.assertIn("stopped waiting", text)
        self.assertIn("reboots by itself", text)
        self.assertIn("power-cycle", text)


if __name__ == "__main__":
    unittest.main(verbosity=2)
