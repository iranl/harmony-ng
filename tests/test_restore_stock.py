#!/usr/bin/env python3
"""tools/restore_stock.py against a fake Hub on the host.

restore_stock_configuration() runs unchanged; its ssh calls run with sh in a
temporary directory that stands for the Hub's root (device paths moved under
it). killall and reboot are only recorded. The fake BusyBox hands "tar" to the
host's tar. No network.
"""

from __future__ import annotations

import io
import pathlib
import re
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import restore_stock, root_hub_usb  # noqa: E402

REAL_RUN = subprocess.run
REAL_POPEN = subprocess.Popen

FAKE_BUSYBOX = '#!/bin/sh\ncase "$1" in\n  tar) shift; exec tar "$@" ;;\n  sync) exit 0 ;;\nesac\nexit 1\n'
# A tar that fails at once without reading its input (it still creates archives: the tools' probe)
FAILING_BUSYBOX = ('#!/bin/sh\ncase "$1" in\n  tar) shift; case "$1" in -c*) exec tar "$@" ;; esac\n'
                   '    echo "tar: invalid option" >&2; exit 1 ;;\n  sync) exit 0 ;;\nesac\nexit 1\n')
# A BusyBox built for the Linux 6.18 system on the stock kernel: no statx, so tar reads no file
NO_STAT_BUSYBOX = ('#!/bin/sh\ncase "$1" in\n  tar) echo "tar: can\'t stat tar file: Function not implemented" >&2; '
                   'exit 1 ;;\n  sync) exit 0 ;;\nesac\nexit 1\n')


def make_backup(path: pathlib.Path) -> None:
    with tarfile.open(path, "w") as tar:
        for name, data in (("cache/stock_cache_file", b"cache\n"), ("data/stock_data_file", b"data\n")):
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
        # Padding so the archive is not tiny
        info = tarfile.TarInfo("data/padding")
        info.size = 4096
        tar.addfile(info, io.BytesIO(b"\0" * 4096))


class FakeHub:
    def __init__(self, root: pathlib.Path):
        self.root = root
        self.commands: list[str] = []
        self.machine = "mips"
        self.release = "2.6.31-g89d565c\n"
        self.mac = "00:11:22:33:44:55\n"

    def map(self, cmd: str) -> str:
        # POSIX form: sh would read the backslashes of a Windows path as escapes
        root = self.root.as_posix()
        cmd = re.sub(r"(?<![\w./-])/(cache|data|tmp|usr|etc)/", lambda m: f"{root}/{m.group(1)}/", cmd)
        return cmd.replace("-C /", f"-C {root}/")

    def unmap(self, out):
        if isinstance(out, str):
            return out.replace(self.root.as_posix(), "")
        return out

    def run(self, argv, *args, **kwargs):
        if not argv or argv[0] != "ssh":
            return REAL_RUN(argv, *args, **kwargs)
        cmd = argv[-1]
        self.commands.append(cmd)
        if cmd == "uname -m":
            return subprocess.CompletedProcess(argv, 0, self.machine + "\n", "")
        if cmd == "uname -r":
            return subprocess.CompletedProcess(argv, 0 if self.release else 1, self.release, "")
        if "ath0/address" in cmd:
            return subprocess.CompletedProcess(argv, 0 if self.mac else 1, self.mac, "")
        if cmd.startswith("killall") or cmd.startswith("reboot"):
            return subprocess.CompletedProcess(argv, 0, "", "")
        res = REAL_RUN(["sh", "-c", self.map(cmd)], *args, **kwargs)
        res.stdout = self.unmap(res.stdout)
        return res

    def popen(self, argv, *args, **kwargs):
        # subprocess.run() itself goes through Popen: only ssh is the Hub
        if not argv or argv[0] != "ssh":
            return REAL_POPEN(argv, *args, **kwargs)
        cmd = argv[-1]
        self.commands.append(cmd)
        return REAL_POPEN(["sh", "-c", self.map(cmd)], *args, **kwargs)


class RestoreStock(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = pathlib.Path(self.tmp.name)
        self.root = base / "hub"
        for d in ("cache/bin", "data/harmony", "tmp", "usr/sbin", "etc"):
            (self.root / d).mkdir(parents=True)
        (self.root / "etc" / "passwd").write_text("root:x:0:0::/root:/bin/sh\n")
        (self.root / "cache" / "www_leftover").write_text("old\n")
        # The stock files on the Hub (the backups made here hold none)
        (self.root / "data" / "resources").mkdir()
        (self.root / "data" / "resources" / "DeviceList.json").write_text("{}\n")
        self.backups = base / "backups"
        self.backups.mkdir()
        dir_patch = patch.object(restore_stock, "BACKUP_DIR", self.backups)
        dir_patch.start()
        self.addCleanup(dir_patch.stop)
        self.backup = base / "stock_hub_backup_latest.tar"
        make_backup(self.backup)
        self.hub = FakeHub(self.root)
        # the BusyBox on this PC (none unless a test puts one): never the checkout's real build
        self.local_bb: pathlib.Path | None = None

    def tearDown(self):
        self.tmp.cleanup()

    def install_busybox(self, rel: str, script: str = FAKE_BUSYBOX) -> None:
        bb = self.root / rel
        bb.parent.mkdir(parents=True, exist_ok=True)
        bb.write_text(script)
        bb.chmod(0o755)

    def restore(self, pure_stock: bool = False, stock_copy: pathlib.Path | None = None) -> None:
        try:
            with tarfile.open(self.backup, "r:*") as tar:
                members = tar.getnames()
        except (tarfile.TarError, OSError, EOFError):
            members = []
        with patch.object(restore_stock.subprocess, "run", side_effect=self.hub.run), \
             patch.object(restore_stock.subprocess, "Popen", side_effect=self.hub.popen), \
             patch.object(root_hub_usb, "find_busybox_binary", lambda: self.local_bb), \
             patch.object(restore_stock.time, "sleep"):
            restore_stock.restore_stock_configuration("hub.invalid", None, self.backup, pure_stock, members,
                                                      stock_copy)

    def rebooted(self) -> bool:
        return any(c.startswith("reboot") for c in self.hub.commands)

    def test_busybox_in_cache(self):
        """Harmony-NG Hub: BusyBox in /cache/bin, which the restore empties."""
        self.install_busybox("cache/bin/busybox")
        self.restore()
        self.assertTrue((self.root / "cache" / "stock_cache_file").is_file())
        self.assertTrue((self.root / "data" / "stock_data_file").is_file())
        self.assertFalse((self.root / "cache" / "www_leftover").exists())
        self.assertTrue(self.rebooted())

    def test_busybox_in_data(self):
        self.install_busybox("data/harmony/bin/busybox")
        self.restore()
        self.assertTrue((self.root / "cache" / "stock_cache_file").is_file())
        self.assertTrue((self.root / "data" / "stock_data_file").is_file())
        self.assertTrue(self.rebooted())

    def test_a_reboot_that_cuts_the_session_is_no_failure(self):
        """reboot -f stops the Hub before ssh returns, so the 5 s timeout fires: on a real Hub
        that printed "Restoration failed" after a restore that had worked."""
        self.install_busybox("cache/bin/busybox")
        run = self.hub.run

        def cut_at_reboot(argv, *args, **kwargs):
            if argv and argv[0] == "ssh" and argv[-1].startswith("reboot"):
                self.hub.commands.append(argv[-1])
                raise subprocess.TimeoutExpired(argv, kwargs.get("timeout", 5))
            return run(argv, *args, **kwargs)

        self.hub.run = cut_at_reboot
        self.restore(pure_stock=True)
        self.assertTrue((self.root / "data" / "stock_data_file").is_file())
        self.assertTrue(self.rebooted())

    def test_failed_extraction_stops_before_reboot(self):
        self.install_busybox("cache/bin/busybox")
        # Cut archive: tar fails
        data = self.backup.read_bytes()
        self.backup.write_bytes(data[:700])
        with self.assertRaises(RuntimeError):
            self.restore(pure_stock=True)
        self.assertFalse(self.rebooted())
        self.assertFalse(any("dropbear" in c for c in self.hub.commands))

    def test_tar_failing_at_once_reports_its_error(self):
        """tar exits before reading the archive: the restore stops with tar's exit code and
        message, not with a broken pipe."""
        self.install_busybox("cache/bin/busybox", FAILING_BUSYBOX)
        # Larger than a pipe buffer, so the copy is still writing when tar has gone
        with tarfile.open(self.backup, "a") as tar:
            info = tarfile.TarInfo("data/big")
            info.size = 1 << 20
            tar.addfile(info, io.BytesIO(b"\0" * info.size))
        with self.assertRaises(RuntimeError) as ctx:
            self.restore(pure_stock=True)
        self.assertIn("tar exit code 1", str(ctx.exception))
        self.assertIn("invalid option", str(ctx.exception))
        self.assertFalse(self.rebooted())
        self.assertFalse(any("dropbear" in c for c in self.hub.commands))

    def test_busybox_that_cannot_read_files_is_refused_first(self):
        """A BusyBox whose tar cannot read a file (a Linux 6.18 build on the stock kernel): the
        restore stops before /cache is emptied"""
        self.install_busybox("cache/bin/busybox", NO_STAT_BUSYBOX)
        with self.assertRaises(RuntimeError) as ctx:
            self.restore(pure_stock=True)
        self.assertIn("No BusyBox that runs on this Hub", str(ctx.exception))
        self.assertTrue((self.root / "cache" / "www_leftover").exists(), "nothing was changed")
        self.assertFalse(self.rebooted())

    def test_failing_busybox_on_the_hub_gives_way_to_the_local_one(self):
        """A copy on the Hub that fails the check (a wrong build an earlier run left in /tmp) does
        not block a good local stock BusyBox: that one is staged over it and used"""
        self.install_busybox("tmp/busybox", NO_STAT_BUSYBOX)
        self.local_bb = pathlib.Path(self.tmp.name) / "busybox_stock"
        self.local_bb.write_text(FAKE_BUSYBOX)
        self.restore(pure_stock=True)
        self.assertTrue((self.root / "cache" / "stock_cache_file").exists(), "the backup was not restored")
        self.assertFalse((self.root / "cache" / "www_leftover").exists())

    def test_hub_copy_that_cannot_go_to_tmp_gives_way_to_the_local_one(self):
        """The Hub's BusyBox works but cannot be copied to /tmp (the extraction empties /cache):
        the local stock build is staged and used, not a refusal"""
        self.install_busybox("cache/bin/busybox")
        self.local_bb = pathlib.Path(self.tmp.name) / "busybox_stock"
        self.local_bb.write_text(FAKE_BUSYBOX)
        real = self.hub.run

        def run(argv, *a, **k):
            if argv and argv[0] == "ssh" and argv[-1].startswith("cp -f /cache/bin/busybox /tmp/busybox"):
                self.hub.commands.append(argv[-1])
                return subprocess.CompletedProcess(argv, 1, "", "cp: write error: No space left on device")
            return real(argv, *a, **k)
        self.hub.run = run
        self.restore(pure_stock=True)
        self.assertTrue((self.root / "cache" / "stock_cache_file").exists(), "the backup was not restored")
        self.assertTrue(any(c.startswith("cp -f /cache/bin/busybox") for c in self.hub.commands))
        self.assertTrue(any(c.startswith("cat > /tmp/busybox") or "/tmp/busybox" in c and "chmod" in c
                            for c in self.hub.commands), self.hub.commands)

    def test_local_busybox_that_fails_too_is_refused(self):
        self.install_busybox("cache/bin/busybox", NO_STAT_BUSYBOX)
        self.local_bb = pathlib.Path(self.tmp.name) / "busybox_stock"
        self.local_bb.write_text(NO_STAT_BUSYBOX)
        with self.assertRaises(RuntimeError):
            self.restore(pure_stock=True)
        self.assertTrue((self.root / "cache" / "www_leftover").exists(), "nothing was changed")
        self.assertFalse((self.root / "tmp" / "busybox").exists(), "the failing staged copy was left on the Hub")

    def emptied_hub(self) -> None:
        for f in (self.root / "data" / "resources").iterdir():
            f.unlink()

    def test_emptied_hub_without_saved_stock_files_is_refused(self):
        """The stock files were removed and the archive has none: stop before anything changes."""
        self.install_busybox("cache/bin/busybox")
        self.emptied_hub()
        with self.assertRaises(RuntimeError) as ctx:
            self.restore()
        self.assertIn("stock_resources_001122334455.tar", str(ctx.exception))
        self.assertTrue((self.root / "cache" / "www_leftover").exists())
        self.assertFalse(any(c.startswith("killall") for c in self.hub.commands))

    STOCK_DATA = b'{"devices": []}\n'

    def stock_copy(self, name: str = "stock_resources_001122334455.tar") -> pathlib.Path:
        saved = self.backups / name
        with tarfile.open(saved, "w") as tar:
            info = tarfile.TarInfo("data/resources/DeviceList.json")
            info.size = len(self.STOCK_DATA)
            tar.addfile(info, io.BytesIO(self.STOCK_DATA))
        return saved

    def test_emptied_hub_gets_the_saved_stock_files_back(self):
        self.install_busybox("cache/bin/busybox")
        self.emptied_hub()
        self.stock_copy()
        self.restore()
        self.assertEqual((self.root / "data" / "resources" / "DeviceList.json").read_bytes(), self.STOCK_DATA)
        self.assertTrue((self.root / "data" / "stock_data_file").is_file())
        self.assertTrue(self.rebooted())

    def config_backup(self) -> None:
        """A rolling backup (hub_backup_<hub>_<time>.tar): Harmony-NG's own data, no stock files"""
        with tarfile.open(self.backup, "a") as tar:
            info = tarfile.TarInfo("data/harmony/config/devices.json")
            info.size = 2
            tar.addfile(info, io.BytesIO(b"{}"))

    def test_config_restore_on_an_emptied_hub_adds_no_stock_files(self):
        self.install_busybox("cache/bin/busybox")
        self.emptied_hub()
        self.config_backup()
        self.restore()  # no copy here: not needed
        self.assertTrue((self.root / "data" / "harmony" / "config" / "devices.json").is_file())
        self.stock_copy()
        self.install_busybox("cache/bin/busybox")  # the restore emptied /cache
        self.restore()  # a copy here: not put back unasked
        self.assertEqual(list((self.root / "data" / "resources").iterdir()), [])

    def test_stock_copy_named_on_the_command_line(self):
        self.install_busybox("cache/bin/busybox")
        self.emptied_hub()
        self.config_backup()
        self.restore(stock_copy=self.stock_copy("elsewhere.tar"))
        self.assertEqual((self.root / "data" / "resources" / "DeviceList.json").read_bytes(), self.STOCK_DATA)

    def test_unreadable_mac_asks_for_the_copy(self):
        self.install_busybox("cache/bin/busybox")
        self.emptied_hub()
        self.stock_copy()
        self.hub.mac = ""
        with self.assertRaises(RuntimeError) as ctx:
            self.restore()
        self.assertIn("--stock-resources", str(ctx.exception))
        self.assertFalse(any(c.startswith("killall") for c in self.hub.commands))

    def test_refuses_a_device_that_is_not_a_hub(self):
        """The remote answers at 192.168.2.1 with the same key: nothing may be stopped or emptied there."""
        self.install_busybox("cache/bin/busybox")
        self.hub.machine = "armv5tejl"
        with self.assertRaises(RuntimeError):
            self.restore()
        self.assertEqual(self.hub.commands, ["uname -m"])
        self.assertTrue((self.root / "cache" / "www_leftover").exists())

    def test_refuses_the_linux_618_system_and_an_unknown_kernel(self):
        """A 6.18 Hub goes back with tools/rollback_kernel6.py; a Hub that does not answer uname -r
        is not taken for a stock one"""
        self.install_busybox("cache/bin/busybox")
        for release, words in (("6.18.65-harmony\n", "rollback_kernel6.py"), ("", "uname -r")):
            self.hub.commands.clear()
            self.hub.release = release
            with self.assertRaises(RuntimeError) as ctx:
                self.restore()
            self.assertIn(words, str(ctx.exception))
            self.assertEqual(self.hub.commands, ["uname -m", "uname -r"])
            self.assertTrue((self.root / "cache" / "www_leftover").exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
