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
            return subprocess.CompletedProcess(argv, 0, self.hub_bb + "\n", "")
        if self.mod.STOCK_BUSYBOX_PROBE in cmd:
            if self.probe_timeout:
                raise subprocess.TimeoutExpired(argv, 60)
            return subprocess.CompletedProcess(argv, self.probe.get(cmd.split()[0], 0), b"", b"")
        return subprocess.CompletedProcess(argv, 0, b"", b"")

    def stage_busybox(self, ssh_base, local_bb, remote_path="/tmp/busybox", timeout=120, check=False, **k):
        # tools/ssh_hostkeys.py streams the file: here only the command it sends is recorded
        return self.run_([*ssh_base, f"cat > {remote_path} && chmod 755 {remote_path}"])

    def popen(self, argv, *a, **k):
        self.commands.append(argv[-1])
        return REAL_POPEN(["cat", str(self.archive)], *a, **k)

    def backup(self) -> tuple[pathlib.Path | None, str]:
        out = io.StringIO()
        with mock.patch.object(self.mod, "REPO_DIR", self.base), \
             mock.patch.object(self.mod, "SCRIPT_DIR", self.base / "tools"), \
             mock.patch.object(self.mod, "BIN_DIR", self.base / "tools" / "bin"), \
             mock.patch.object(self.mod.subprocess, "run", self.run_), \
             mock.patch.object(self.mod.subprocess, "Popen", self.popen), \
             mock.patch.object(self.mod.ssh_hostkeys, "stage_busybox", self.stage_busybox), \
             contextlib.redirect_stdout(out):
            res = self.mod.backup_stock_partitions("hub.invalid", self.base / "key")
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
        self.assertIn("did not complete", out)
        self.assertFalse(self.streamed())

    def test_archive_without_entries_is_no_backup(self):
        self.write_archive(0)
        self.assertGreaterEqual(self.archive.stat().st_size, 1000)
        res, out = self.backup()
        self.assertIsNone(res)
        self.assertIn("no entries", out)
        self.assertEqual(list((self.base / "backups").glob("stock_hub_backup_2*.tar")), [])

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
        b.assert_called_once_with("hub.invalid", self.base / "k")
        self.assertIn("NO stock backup", out.getvalue())


class RootHubLan(StockBackupCases, unittest.TestCase):
    mod = rhl

    def test_warning_points_to_the_full_backup(self):
        text = rhl.no_stock_backup_warning("hub.invalid")
        self.assertIn("root_hub_lan.py hub.invalid --backup-only", text)
        self.assertIn("not a stock backup", text)


if __name__ == "__main__":
    unittest.main()
