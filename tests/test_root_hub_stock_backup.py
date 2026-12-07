#!/usr/bin/env python3
"""tools/root_hub_usb.py backup_stock_partitions: the BusyBox on the Hub must read a file with tar
before the backup is streamed (a Linux 6.18 build cannot stat on the stock 2.6.31 kernel), and an
archive with no entries (every path failed) is not a backup."""

from __future__ import annotations

import contextlib
import importlib.util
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
spec = importlib.util.spec_from_file_location("root_hub_usb_backup", REPO_DIR / "tools" / "root_hub_usb.py")
rhu = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rhu)

REAL_POPEN = subprocess.Popen


class StockBackup(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.base = pathlib.Path(self.tmp.name)
        self.archive = self.base / "hub.tar"
        self.commands: list[str] = []
        self.probe_rc = 0

    def write_archive(self, entries: int) -> None:
        with tarfile.open(self.archive, "w") as tar:
            for i in range(entries):
                data = b"x" * 2048
                info = tarfile.TarInfo(f"data/f{i}")
                info.size = len(data)
                tar.addfile(info, io.BytesIO(data))

    def run_(self, argv, *a, **k):
        cmd = argv[-1]
        self.commands.append(cmd)
        if cmd.startswith("if [ -x /cache/bin/busybox ]"):
            return subprocess.CompletedProcess(argv, 0, "/cache/bin/busybox\n", "")
        if rhu.STOCK_BUSYBOX_PROBE in cmd:
            return subprocess.CompletedProcess(argv, self.probe_rc, b"", b"")
        return subprocess.CompletedProcess(argv, 0, b"", b"")

    def popen(self, argv, *a, **k):
        self.commands.append(argv[-1])
        return REAL_POPEN(["cat", str(self.archive)], *a, **k)

    def backup(self) -> tuple[pathlib.Path | None, str]:
        out = io.StringIO()
        with mock.patch.object(rhu, "REPO_DIR", self.base), \
             mock.patch.object(rhu.subprocess, "run", self.run_), \
             mock.patch.object(rhu.subprocess, "Popen", self.popen), \
             contextlib.redirect_stdout(out):
            res = rhu.backup_stock_partitions("hub.invalid", self.base / "key")
        return res, out.getvalue()

    def test_backup_with_a_working_busybox(self):
        self.write_archive(3)
        res, out = self.backup()
        self.assertIsNotNone(res, out)
        self.assertIn("3 entries", out)

    def test_busybox_that_cannot_read_a_file_takes_no_backup(self):
        self.write_archive(3)
        self.probe_rc = 1
        res, out = self.backup()
        self.assertIsNone(res)
        self.assertIn("does not run on this Hub", out)
        self.assertIn("TOOLCHAIN_VER=2017.05", out)
        self.assertFalse([c for c in self.commands if "/cache /data" in c], "the backup was streamed anyway")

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
        with mock.patch.object(rhu, "REPO_DIR", self.base), mock.patch.object(rhu, "SCRIPT_DIR", self.base / "tools"):
            self.assertIsNone(rhu.find_busybox_binary(), "the Linux 6.18 build is never staged on a stock Hub")
            (bb / "busybox_stock").write_bytes(b"2017.05 build")
            self.assertEqual(rhu.find_busybox_binary(), bb / "busybox_stock")


if __name__ == "__main__":
    unittest.main()
