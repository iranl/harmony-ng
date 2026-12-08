#!/usr/bin/env python3
"""The stock backup of tools/root_hub_usb.py and tools/root_hub_lan.py (backup_stock_partitions):
the BusyBox on the Hub must read a file with tar before the backup is streamed (a Linux 6.18 build
cannot stat on the stock 2.6.31 kernel); a copy on the Hub that fails the check gives way to the
local stock build, which is staged and checked in its turn; an archive with no entries (every
path failed) is not a backup; a checkout stages payload/bin/busybox_stock, never
payload/bin/busybox; the end warning points to --backup-only, not to backup_hub.py.

Both tools carry the same code (root_hub_lan.py stands alone), so every case runs on both."""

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
sys.path.insert(0, str(REPO_DIR))

from tools import root_hub_lan as rhl  # noqa: E402
from tools import root_hub_usb as rhu  # noqa: E402

REAL_POPEN = subprocess.Popen


class StockBackupCases:
    mod = None  # the tool under test

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.base = pathlib.Path(self.tmp.name)
        self.archive = self.base / "hub.tar"
        self.commands: list[str] = []
        self.hub_bb = "/cache/bin/busybox"   # what the lookup on the Hub answers
        self.probe = {}                      # path -> exit status of the check (default 0)
        self.probe_timeout = False
        self.staged_copy_runs = False      # the copy staged from this PC passes the check
        self.staged = 0
        self.lookup = (0, "")                # exit status and stderr of the lookup (the first login)
        self.stock_answer = "2.6.31-g89d565c\n"   # what HUB_STOCK_CHECK prints (--backup-only)
        self.stock_rc = 0                    # its exit status
        self.stock_timeout = False           # it does not answer
        self.rm_timeout = False              # the removal of /tmp/busybox does not answer
        self.stage_raises: Exception | None = None

    def write_archive(self, entries: int) -> None:
        with tarfile.open(self.archive, "w") as tar:
            for i in range(entries):
                data = b"x" * 2048
                info = tarfile.TarInfo(f"data/f{i}")
                info.size = len(data)
                tar.addfile(info, io.BytesIO(data))

    def local_stock_build(self) -> pathlib.Path:
        bb = self.base / "payload" / "bin" / "busybox_stock"
        bb.parent.mkdir(parents=True, exist_ok=True)
        bb.write_bytes(b"2017.05 build")
        return bb

    def run_(self, argv, *a, **k):
        cmd = argv[-1]
        self.commands.append(cmd)
        if cmd.startswith("cat > /tmp/busybox"):
            self.staged += 1
            if self.staged_copy_runs:
                self.probe.pop("/tmp/busybox", None)
        if cmd.startswith("if [ -x /cache/bin/busybox ]"):
            if self.lookup == "timeout":
                raise subprocess.TimeoutExpired(argv, 60)
            rc, err = self.lookup
            return subprocess.CompletedProcess(argv, rc, self.hub_bb + "\n" if rc == 0 else "", err)
        if cmd == self.mod.HUB_STOCK_CHECK:
            if self.stock_timeout:
                raise subprocess.TimeoutExpired(argv, 30)
            return subprocess.CompletedProcess(argv, self.stock_rc, self.stock_answer,
                                               "" if self.stock_rc == 0 else "Connection closed")
        if cmd == "rm -f /tmp/busybox" and self.rm_timeout:
            raise subprocess.TimeoutExpired(argv, 15)
        if self.mod.STOCK_BUSYBOX_PROBE in cmd:
            if self.probe_timeout:
                raise subprocess.TimeoutExpired(argv, 60)
            return subprocess.CompletedProcess(argv, self.probe.get(cmd.split()[0], 0), b"", b"")
        return subprocess.CompletedProcess(argv, 0, b"", b"")

    def stage_busybox(self, ssh_base, local_bb, remote_path="/tmp/busybox", timeout=120, check=False, **k):
        # tools/ssh_hostkeys.py streams the file: here only the command it sends is recorded
        if self.stage_raises:
            raise self.stage_raises
        return self.run_([*ssh_base, f"cat > {remote_path} && chmod 755 {remote_path}"])

    def popen(self, argv, *a, **k):
        self.commands.append(argv[-1])
        return REAL_POPEN(["cat", str(self.archive)], *a, **k)

    def backup(self, backup_only: bool = False) -> tuple[pathlib.Path | None, str]:
        out = io.StringIO()
        with mock.patch.object(self.mod, "REPO_DIR", self.base), \
             mock.patch.object(self.mod, "SCRIPT_DIR", self.base / "tools"), \
             mock.patch.object(self.mod, "BIN_DIR", self.base / "tools" / "bin"), \
             mock.patch.object(self.mod.subprocess, "run", self.run_), \
             mock.patch.object(self.mod.subprocess, "Popen", self.popen), \
             mock.patch.object(self.mod.ssh_hostkeys, "stage_busybox", self.stage_busybox), \
             contextlib.redirect_stdout(out):
            try:
                res = self.mod.backup_stock_partitions("hub.invalid", self.base / "key", backup_only=backup_only)
            except self.mod.HubNotStock:
                res = "refused"
        return res, out.getvalue()

    def streamed(self) -> bool:
        return any("/cache /data" in c for c in self.commands)

    def test_backup_with_a_working_busybox(self):
        self.write_archive(3)
        res, out = self.backup()
        self.assertIsNotNone(res, out)
        self.assertIn("3 entries", out)

    def test_busybox_that_cannot_read_a_file_takes_no_backup(self):
        self.write_archive(3)
        self.probe = {"/cache/bin/busybox": 1}
        res, out = self.backup()
        self.assertIsNone(res)
        self.assertIn("does not run on this kernel", out)
        self.assertIn("TOOLCHAIN_VER=2017.05", out)   # where the stock build comes from
        self.assertFalse(self.streamed(), "the backup was streamed anyway")

    def test_failing_copy_on_the_hub_gives_way_to_the_local_build(self):
        # a wrong build an earlier run left in /tmp: the local stock build is staged over it
        self.write_archive(3)
        self.hub_bb = "/tmp/busybox"
        self.probe = {"/tmp/busybox": 1}
        self.local_stock_build()
        self.staged_copy_runs = True
        res, out = self.backup()
        self.assertEqual(self.staged, 1, out)
        self.assertIsNotNone(res, out)
        self.assertTrue(self.streamed())
        self.assertEqual(self.commands[-1], "rm -f /tmp/busybox", "the staged copy stays on the Hub")

    def test_staged_copy_that_fails_is_removed(self):
        self.write_archive(3)
        self.hub_bb = ""
        self.probe = {"/tmp/busybox": 1}
        self.local_stock_build()
        res, out = self.backup()
        self.assertIsNone(res)
        self.assertFalse(self.streamed())
        self.assertIn("rm -f /tmp/busybox", self.commands)

    def test_check_that_does_not_answer_is_no_traceback(self):
        self.write_archive(3)
        self.probe_timeout = True
        res, out = self.backup()
        self.assertIsNone(res)
        self.assertIn("did not complete: timed out after 60 s", out)
        self.assertNotIn("ssh", out.lower().replace("ssh to", ""), "the whole ssh command")
        self.assertFalse(self.streamed())

    def test_archive_without_entries_is_no_backup(self):
        self.write_archive(0)
        self.assertGreaterEqual(self.archive.stat().st_size, 1000)
        res, out = self.backup()
        self.assertIsNone(res)
        self.assertIn("no entries", out)
        self.assertEqual(list((self.base / "backups").glob("stock_hub_backup_2*.tar")), [])

    def latest(self) -> pathlib.Path:
        return self.base / "backups" / "stock_hub_backup_latest.tar"

    def test_backup_only_refuses_a_hub_that_is_no_longer_stock(self):
        for answer, why in (("2.6.31-g89d565c\nharmony-ng\n", "Harmony-NG is installed"),
                            ("6.18.65-harmony\n", "Linux 6.18.65-harmony")):
            with self.subTest(answer=answer):
                self.commands.clear()
                self.write_archive(3)
                self.stock_answer = answer
                self.latest().parent.mkdir(parents=True, exist_ok=True)
                self.latest().write_bytes(b"stock from the root")
                res, out = self.backup(backup_only=True)
                self.assertEqual(res, "refused")
                self.assertIn("no longer stock", out)
                self.assertIn("running --backup-only again will not change that", out)
                self.assertIn(why, out)
                self.assertFalse(self.streamed())
                self.assertEqual(self.staged, 0)
                self.assertEqual(self.latest().read_bytes(), b"stock from the root")

    def test_failed_stock_check_is_no_backup_and_no_refusal(self):
        """The check exits non-zero, times out, or answers without a kernel line: no backup, but
        no "no longer stock" either (running --backup-only again is right)"""
        # "exit 255 after the kernel line": the connection dropped before the /data/harmony test
        for name, kw, why in (("exit 255", dict(stock_rc=255, stock_answer=""), "Connection closed"),
                              ("exit 255 after the kernel line", dict(stock_rc=255), "Connection closed"),
                              ("timeout", dict(stock_timeout=True), "timed out after 30 s"),
                              ("empty answer", dict(stock_answer=""), "exit status 0, no kernel version")):
            with self.subTest(name):
                self.commands.clear()
                self.write_archive(3)
                for k, v in kw.items():
                    setattr(self, k, v)
                self.latest().parent.mkdir(parents=True, exist_ok=True)
                self.latest().write_bytes(b"stock from the root")
                res, out = self.backup(backup_only=True)
                self.assertIsNone(res)
                self.assertIn(f"did not complete ({why})", out)
                self.assertNotIn("no longer stock", out)
                self.assertNotIn("ssh", out.split("did not complete")[1].splitlines()[0], "the whole ssh command")
                self.assertFalse(self.streamed())
                self.assertEqual(self.staged, 0)
                self.assertEqual(self.latest().read_bytes(), b"stock from the root")
                self.stock_rc, self.stock_timeout, self.stock_answer = 0, False, "2.6.31-g89d565c\n"

    def test_backup_only_warns_after_a_failure_not_after_a_refusal(self):
        for made, warned in (("refused", False), (None, True), (self.base, False)):
            with self.subTest(made=made):
                def fake(*a, **k):
                    if made == "refused":
                        raise self.mod.HubNotStock("Harmony-NG is installed")
                    return made
                out = io.StringIO()
                with mock.patch.object(self.mod, "resolve_ssh_key", return_value=self.key_answer()), \
                     mock.patch.object(self.mod, "backup_stock_partitions", side_effect=fake), \
                     contextlib.redirect_stdout(out):
                    rc = self.call_backup_only()
                self.assertEqual(rc, 0 if made == self.base else 1)
                self.assertEqual("NO stock backup" in out.getvalue(), warned, out.getvalue())

    def test_backup_only_keeps_an_earlier_latest(self):
        self.write_archive(3)
        self.latest().parent.mkdir(parents=True, exist_ok=True)
        self.latest().write_bytes(b"stock from the root")
        res, out = self.backup(backup_only=True)
        self.assertIsNotNone(res, out)
        self.assertEqual(self.latest().read_bytes(), b"stock from the root")
        self.assertIn(f"--backup {res}", out)
        # the backup right after the root replaces it, and --backup-only writes one when none is there
        res, out = self.backup()
        self.assertEqual(self.latest().read_bytes(), res.read_bytes())
        self.latest().unlink()
        res, out = self.backup(backup_only=True)
        self.assertEqual(self.latest().read_bytes(), res.read_bytes())

    def test_the_stock_check_runs_only_for_backup_only(self):
        self.write_archive(3)
        self.stock_answer = "6.18.65-harmony\n"
        res, out = self.backup()
        self.assertIsNotNone(res, out)
        self.assertNotIn(self.mod.HUB_STOCK_CHECK, self.commands)

    def test_refused_login_is_reported_as_such(self):
        self.write_archive(3)
        self.lookup = (255, "Permission denied (publickey).")
        self.local_stock_build()
        res, out = self.backup()
        self.assertIsNone(res)
        self.assertIn("SSH to hub.invalid failed", out)
        self.assertIn("Permission denied", out)
        self.assertEqual(self.staged, 0, "a refused login went on to staging")

    def test_removal_that_does_not_answer_is_no_traceback(self):
        self.write_archive(3)
        self.hub_bb = ""
        self.probe = {"/tmp/busybox": 1}
        self.local_stock_build()
        self.rm_timeout = True
        res, out = self.backup()
        self.assertIsNone(res)
        self.assertIn("No stock backup was made", out)
        # and after a good backup with a staged copy
        self.probe = {}
        res, out = self.backup()
        self.assertIsNotNone(res, out)

    def test_staging_that_does_not_answer_is_no_traceback(self):
        self.write_archive(3)
        self.hub_bb = ""
        self.local_stock_build()
        self.stage_raises = subprocess.TimeoutExpired(["ssh", "-o", "ConnectTimeout=10", "root@hub.invalid"], 120)
        res, out = self.backup()
        self.assertIsNone(res)
        self.assertIn("No stock backup was made", out)
        self.assertIn("Failed to stage BusyBox on Hub: timed out after 120 s", out)
        self.assertNotIn("ConnectTimeout", out, "the whole ssh command")

    def test_backup_only_never_makes_a_new_key(self):
        home = self.base / "home"
        home.mkdir()
        ran = []
        with mock.patch.object(pathlib.Path, "home", return_value=home), \
             mock.patch.object(self.mod.subprocess, "run", lambda argv, *a, **k: ran.append(argv)), \
             mock.patch.object(self.mod, "backup_stock_partitions") as b, \
             contextlib.redirect_stdout(io.StringIO()) as out:
            rc = self.call_backup_only()
        self.assertEqual(rc, 1)
        self.assertIn("--pubkey", out.getvalue())
        self.assertEqual(ran, [], "ssh-keygen ran")
        b.assert_not_called()

    def test_checkout_takes_the_stock_build(self):
        bb = self.base / "payload" / "bin"
        bb.mkdir(parents=True)
        (bb / "busybox").write_bytes(b"6.18 rescue copy")
        with mock.patch.object(self.mod, "REPO_DIR", self.base), \
             mock.patch.object(self.mod, "SCRIPT_DIR", self.base / "tools"), \
             mock.patch.object(self.mod, "BIN_DIR", self.base / "tools" / "bin"):
            self.assertIsNone(self.mod.find_busybox_binary(), "the Linux 6.18 build is never staged on a stock Hub")
            (bb / "busybox_stock").write_bytes(b"2017.05 build")
            self.assertEqual(self.mod.find_busybox_binary(), bb / "busybox_stock")


class RootHubUsb(StockBackupCases, unittest.TestCase):
    mod = rhu

    def test_warning_points_to_the_full_backup(self):
        text = rhu.no_stock_backup_warning("hub.invalid", "tools/root_hub_usb.py --backup-only --hub-ip hub.invalid")
        self.assertIn("--backup-only --hub-ip hub.invalid", text)
        self.assertIn("not a stock backup", text)   # backup_hub.py only as a copy in the meantime

    def test_backup_only_reports_a_failure(self):
        out = io.StringIO()
        with mock.patch.object(rhu, "resolve_ssh_key", return_value=(self.base / "k.pub", "")), \
             mock.patch.object(rhu, "backup_stock_partitions", return_value=None) as b, \
             contextlib.redirect_stdout(out):
            self.assertEqual(rhu.backup_only("hub.invalid", None, False), 1)
        b.assert_called_once_with("hub.invalid", self.base / "k", backup_only=True, pubkey=None)
        self.assertIn("NO stock backup", out.getvalue())

    def call_backup_only(self) -> int:
        return rhu.backup_only("hub.invalid", None, False)

    def key_answer(self):
        return self.base / "k.pub", ""

    def after_reboot(self, ip, ssh_up=True, backup=True, no_backup=False, pubkey=None):
        out = io.StringIO()
        with mock.patch.object(rhu, "wait_for_ssh", return_value=ssh_up), \
             mock.patch.object(rhu, "backup_stock_partitions", return_value=self.base if backup else None) as b, \
             contextlib.redirect_stdout(out):
            res = rhu.after_reboot(ip, self.base / "k.pub", no_backup, False, pubkey)
        return res, out.getvalue(), b

    def test_printed_commands_name_the_key_given(self):
        """A Hub rooted with --pubkey refuses the default key: every printed --backup-only command
        carries the key that was given (quoted), and none when none was given"""
        key = "/keys/my key.pub"
        self.assertTrue(rhu.backup_only_command("hub.invalid", key).endswith("--pubkey '/keys/my key.pub'"))
        self.assertNotIn("--pubkey", rhu.backup_only_command("hub.invalid"))
        self.assertIn("--pubkey '/keys/my key.pub'", rhu.deferred_reboot_note("hub.invalid", False, key))
        out = io.StringIO()
        with mock.patch.object(rhu, "wait_for_ssh", return_value=False), contextlib.redirect_stdout(out):
            rhu.after_reboot("hub.invalid", self.base / "k.pub", False, False, key)
        self.assertIn("--pubkey '/keys/my key.pub'", out.getvalue())
        out = io.StringIO()
        with mock.patch.object(rhu, "resolve_ssh_key", return_value=(self.base / "k.pub", "")), \
             mock.patch.object(rhu, "backup_stock_partitions", return_value=None) as b, contextlib.redirect_stdout(out):
            rhu.backup_only("hub.invalid", key, False)
        self.assertIn("--pubkey '/keys/my key.pub'", out.getvalue())
        b.assert_called_once_with("hub.invalid", self.base / "k", backup_only=True, pubkey=key)  # reaches the hint
        _, _, b = self.after_reboot("hub.invalid", backup=False, pubkey=key)
        b.assert_called_once_with("hub.invalid", self.base / "k", pubkey=key)
        # the host-key hint: both commands it names log in with the key given
        self.lookup = (255, "Host key verification failed.")
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.backup_with_key(key)
        hint = err.getvalue()
        self.assertIn(f"backup_hub.py hub.invalid --reset-host-key --key '{self.base / 'my key'}'", hint)
        self.assertIn("--backup-only --hub-ip hub.invalid --pubkey '/keys/my key.pub' --reset-host-key", hint)
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.backup_with_key(None)
        self.assertNotIn("--key", err.getvalue())
        self.assertNotIn("--pubkey", err.getvalue())

    def backup_with_key(self, pubkey):
        with mock.patch.object(self.mod.subprocess, "run", self.run_), contextlib.redirect_stdout(io.StringIO()):
            self.assertIsNone(self.mod.backup_stock_partitions("hub.invalid", self.base / "my key", pubkey=pubkey))

    def test_no_reboot_names_backup_only(self):
        self.assertIn("--backup-only --hub-ip hub.invalid", rhu.deferred_reboot_note("hub.invalid", False))
        self.assertIn("--hub-ip <Hub IP>", rhu.deferred_reboot_note(None, False))
        self.assertIsNone(rhu.deferred_reboot_note("hub.invalid", True))

    def test_every_way_without_a_backup_ends_with_the_warning(self):
        for kw, want in ((dict(ip="hub.invalid", backup=False), "NOT MADE"),
                         (dict(ip="hub.invalid", ssh_up=False), "NOT MADE"),
                         (dict(ip=None), "NOT MADE")):
            with self.subTest(**kw):
                res, out, _ = self.after_reboot(**kw)
                self.assertEqual(res, want)
                self.assertIn("NO stock backup", out)
                self.assertIn("--backup-only --hub-ip", out)
        res, out, b = self.after_reboot("hub.invalid")
        self.assertEqual(res, "saved")
        self.assertNotIn("NO stock backup", out)
        b.assert_called_once_with("hub.invalid", self.base / "k", pubkey=None)
        for kw in (dict(ip="hub.invalid"), dict(ip="hub.invalid", ssh_up=False), dict(ip=None)):
            with self.subTest(no_backup=True, **kw):
                res, out, b = self.after_reboot(no_backup=True, **kw)
                self.assertNotIn("NO stock backup", out)
                b.assert_not_called()


class RootHubLan(StockBackupCases, unittest.TestCase):
    mod = rhl

    def test_warning_points_to_the_full_backup(self):
        text = rhl.no_stock_backup_warning("hub.invalid")
        self.assertIn("root_hub_lan.py hub.invalid --backup-only", text)
        self.assertIn("not a stock backup", text)

    def call_backup_only(self) -> int:
        return rhl.backup_only("hub.invalid", None)

    def key_answer(self):
        return self.base / "k", None, ""

    def test_backup_only_exit_status(self):
        for made, rc in ((None, 1), (self.base, 0)):
            with self.subTest(made=made):
                out = io.StringIO()
                with mock.patch.object(rhl, "resolve_ssh_key", return_value=(self.base / "k", None, "")), \
                     mock.patch.object(rhl, "backup_stock_partitions", return_value=made) as b, \
                     contextlib.redirect_stdout(out):
                    self.assertEqual(rhl.backup_only("hub.invalid", None), rc)
                b.assert_called_once_with("hub.invalid", self.base / "k", backup_only=True)
                self.assertEqual("NO stock backup" in out.getvalue(), made is None)

    def test_lookup_that_does_not_answer_names_the_timeout(self):
        self.lookup = "timeout"
        res, out = self.backup()
        self.assertIsNone(res)
        self.assertIn("did not answer: timed out after 60 s", out)
        self.assertNotIn("-o", out, "the whole ssh command")

    def test_printed_commands_name_the_key_given(self):
        key = "/keys/my key.pub"
        self.assertIn("--backup-only --pubkey '/keys/my key.pub'", rhl.no_stock_backup_warning("hub.invalid", key))
        self.assertNotIn("--pubkey", rhl.no_stock_backup_warning("hub.invalid"))
        with mock.patch.object(rhl, "backup_stock_partitions", return_value=None):
            _, warning = rhl.stock_backup_step("hub.invalid", self.base / "k", False, key)
        self.assertIn("--pubkey '/keys/my key.pub'", warning)
        out = io.StringIO()
        with mock.patch.object(rhl, "resolve_ssh_key", return_value=(self.base / "k", None, "")), \
             mock.patch.object(rhl, "backup_stock_partitions", return_value=None), contextlib.redirect_stdout(out):
            rhl.backup_only("hub.invalid", key)
        self.assertIn("--pubkey '/keys/my key.pub'", out.getvalue())

    def test_summary_and_warning(self):
        with mock.patch.object(rhl, "backup_stock_partitions", return_value=None):
            status, warning = rhl.stock_backup_step("hub.invalid", self.base / "k", False)
        self.assertEqual(status, "NOT MADE")
        self.assertIn("--backup-only", warning)
        with mock.patch.object(rhl, "backup_stock_partitions", return_value=self.base):
            self.assertEqual(rhl.stock_backup_step("hub.invalid", self.base / "k", False), ("saved", None))
        with mock.patch.object(rhl, "backup_stock_partitions") as b:
            self.assertEqual(rhl.stock_backup_step("hub.invalid", self.base / "k", True), ("skipped (--no-backup)", None))
        b.assert_not_called()


if __name__ == "__main__":
    unittest.main()
