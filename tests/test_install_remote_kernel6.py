"""Host tests for tools/install_remote_kernel6.py and tools/rollback_remote_kernel6.py (no device:
a fake remote that keeps files in memory and understands the commands the tools send)."""

from __future__ import annotations

import hashlib
import pathlib
import re
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import install_remote_kernel6 as irk  # noqa: E402
import rollback_remote_kernel6 as rrk  # noqa: E402


def uimage(name: str, payload: bytes = b"k" * 100, pad: int = 0) -> bytes:
    hdr = struct.pack(">IIIIIIIBBBB", irk.UIMAGE_MAGIC, 0, 0, len(payload), 0, 0, 0, 5, 2, 2, 0)
    return hdr + name.encode().ljust(32, b"\0") + payload + b"\xff" * pad


def md5(b: bytes) -> str:
    return hashlib.md5(b).hexdigest()


class FakeRemote:
    """Files by path; the UBI kernel volume is the file /dev/ubi0_0."""

    def __init__(self, files: dict[str, bytes] | None = None, ubi_fails: bool = False,
                 release: str = "2.6.37-ge384483", mounts: str = "", df_kb: int = 100000,
                 unreadable: tuple[str, ...] = ()):
        self.files = dict(files or {})
        self.ubi_fails = ubi_fails
        self.release, self.mounts, self.df_kb, self.unreadable = release, mounts, df_kb, unreadable
        self.log: list[str] = []

    def run(self, cmd: str, check: bool = True, timeout: int = 600) -> str:
        self.log.append(cmd)
        if cmd == "uname -r":
            return self.release + "\n"
        if cmd == "cat /proc/mounts":
            return self.mounts
        if "df -k /mnt/data" in cmd:
            return f"ubi0:data 50000 1000 {self.df_kb} 2% /mnt/data\n"
        if m := re.fullmatch(r"cat (\S+)( 2>/dev/null; true)?", cmd):
            return self.files.get(m.group(1), b"").decode()
        if m := re.fullmatch(r"(?:\S+ )?md5sum '([^']+)'( 2>/dev/null; true)?", cmd):
            f = self.files.get(m.group(1))
            return f"{md5(f)}  {m.group(1)}\n" if f is not None else ""
        if m := re.fullmatch(r"(?:\S+ )?wc -c < (\S+)( 2>/dev/null; true)?", cmd):
            f = self.files.get(m.group(1))
            return f"{len(f)}\n" if f is not None else "\n"
        if m := re.fullmatch(r"chmod \d+ '([^']+)\.tmp' && mv -f '\1\.tmp' '\1'", cmd):
            self.files[m.group(1)] = self.files.pop(m.group(1) + ".tmp")
            return ""
        if m := re.match(r"(?:\S+ )?ubiupdatevol (\S+) (\S+) 2>&1", cmd):
            if self.ubi_fails:
                return "ubiupdatevol: error\nrc=1\n"
            self.files[m.group(1)] = self.files[m.group(2)]
            return "rc=0\n"
        if m := re.match(r"(?:\S+ )?dd if=(\S+) bs=(\d+) count=1 2>/dev/null \| (?:\S+ )?md5sum", cmd):
            return f"{md5(self.files.get(m.group(1), b'')[:int(m.group(2))])}  -\n"
        if m := re.fullmatch(r"rm -f '?([^' ]+)'?; (?:true|sync)", cmd):
            self.files.pop(m.group(1), None)
        return ""

    def push(self, local, remote: str) -> None:
        self.files[remote] = local if isinstance(local, bytes) else local.read_bytes()

    def pull(self, remote: str, local: pathlib.Path) -> None:
        local.write_bytes(self.files[remote])   # as Hub.pull: copied, then compared
        if remote in self.unreadable:
            raise SystemExit(f"Error: the copy of {remote} does not match the remote")


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        d = pathlib.Path(self.tmp.name)
        (d / "out").mkdir()
        (d / "out" / "harmony-remote.uImage").write_bytes(uimage("Linux-6.18.65-harmony"))
        (d / "out" / "harmony-remote-rootfs.sqfs").write_bytes(b"rootfs-new")
        for n in ("init", "usb_gadget.sh"):
            (d / n).write_bytes(b"#!/bin/sh\r\necho " + n.encode() + b"\r\n")
        for n in ("busybox", "dropbearmulti_musl"):
            (d / n).write_bytes(n.encode())
        self.inst = irk.Installer(None, d / "out", d, d, d / "backups")
        self.inst.k6, self.inst.mode = "/mnt/data/kernel6", irk.CURRENT
        self.inst.vols = {"kernel": ("/dev/ubi0_0", 4096)}


class PureFunctions(unittest.TestCase):
    def test_modes(self):
        self.assertEqual(irk.detect_mode("2.6.37-ge384483\n"), irk.STOCK)
        self.assertEqual(irk.detect_mode("6.18.65-harmony"), irk.CURRENT)
        with self.assertRaises(SystemExit):
            irk.detect_mode("5.10.0")

    def test_uimage(self):
        self.assertEqual(irk.uimage_name(uimage("Linux-2.6.37-ge384483", pad=50)), "Linux-2.6.37-ge384483")
        with self.assertRaises(SystemExit):
            irk.uimage_name(b"\0" * 200)
        with self.assertRaises(SystemExit):   # cut short
            irk.uimage_name(uimage("Linux-6.18")[:120])

    def test_volumes(self):
        out = "ubi0_0 kernel 2158592 253:1\nubi0_1 kernel2 2158592 253:2\nubi0_3 data 52695040 253:4\nbad line\n"
        v = irk.parse_volumes(out)
        self.assertEqual(v["kernel"], ("/dev/ubi0_0", 2158592))
        self.assertEqual(v["data"], ("/dev/ubi0_3", 52695040))
        self.assertEqual(len(v), 3)

    def test_rollback_takes_only_a_stock_kernel_and_drops_the_padding(self):
        img = uimage("Linux-2.6.37-g0bc2ea5", pad=1000)
        self.assertEqual(rrk.stock_image(img, "x"), img[:164])
        with self.assertRaises(SystemExit):
            rrk.stock_image(uimage("Linux-6.18.65-harmony"), "x")


class Stage(Base):
    def test_files_go_through_tmp_and_scripts_lose_crlf(self):
        r = self.inst.r = FakeRemote()
        self.inst.stage()
        k6 = "/mnt/data/kernel6"
        self.assertEqual(r.files[f"{k6}/init"], b"#!/bin/sh\necho init\n")
        self.assertEqual(r.files[f"{k6}/dropbearmulti"], b"dropbearmulti_musl")
        self.assertEqual(r.files[f"{k6}/rootfs.sqfs.new"], b"rootfs-new")
        self.assertFalse([p for p in r.files if p.endswith(".tmp")])

    def test_current_image_not_staged_again(self):
        r = self.inst.r = FakeRemote({"/mnt/data/kernel6/rootfs.sqfs": b"rootfs-new",
                                      "/mnt/data/kernel6/rootfs.sqfs.new": b"older-staged"})
        self.inst.stage()
        self.assertNotIn("/mnt/data/kernel6/rootfs.sqfs.new", r.files)

    def test_unchanged_files_not_copied(self):
        r = self.inst.r = FakeRemote({"/mnt/data/kernel6/busybox": b"busybox"})
        self.inst.stage()
        self.assertFalse(any("busybox.tmp" in c for c in r.log))


class WriteKernel(Base):
    def test_written_and_read_back(self):
        r = self.inst.r = FakeRemote()
        self.inst.write_kernel()
        self.assertEqual(r.files["/dev/ubi0_0"], self.inst.kernel.read_bytes())
        self.assertNotIn("/tmp/k6.uImage", r.files)

    def test_failed_write_drops_the_staged_root(self):
        r = self.inst.r = FakeRemote({"/mnt/data/kernel6/rootfs.sqfs.new": b"rootfs-new"}, ubi_fails=True)
        with self.assertRaises(SystemExit) as cm:
            self.inst.write_kernel()
        self.assertIn("Do not restart", str(cm.exception.code))
        self.assertNotIn("/mnt/data/kernel6/rootfs.sqfs.new", r.files)

    def test_stock_uses_the_harmony_busybox(self):
        self.inst.mode, self.inst.bb = irk.STOCK, "/data/busybox "
        r = self.inst.r = FakeRemote()
        self.inst.write_kernel()
        self.assertTrue(any(c.startswith("/data/busybox ubiupdatevol /dev/ubi0_0") for c in r.log))


class StockKernel(Base):
    def setUp(self):
        super().setUp()
        self.inst.mode, self.inst.k6 = irk.STOCK, "/kernel6"

    def test_running_kernel_kept_trimmed_with_checksum_and_release(self):
        img = uimage("Linux-2.6.37-ge384483", pad=500)
        r = self.inst.r = FakeRemote()
        self.inst.keep_stock_kernel(img)
        self.assertEqual(r.files["/kernel6/stock.uImage"], img[:164])
        self.assertEqual(r.files["/kernel6/stock.uImage.md5"], md5(img[:164]).encode())
        self.assertEqual(r.files["/kernel6/stock.release"], b"2.6.37-ge384483")

    def test_another_release_in_kernel_refused(self):
        # 4.15.330: the stock root has modules for the running kernel only
        r = self.inst.r = FakeRemote(release="2.6.37-ge384483")
        with self.assertRaises(SystemExit) as cm:
            self.inst.keep_stock_kernel(uimage("Linux-2.6.37-gc563a3e"))
        self.assertIn("Nothing was changed", str(cm.exception.code))
        self.assertFalse(r.files)

    def test_kernel_read_from_the_remote_without_a_backup(self):
        img = uimage("Linux-2.6.37-ge384483", pad=20)
        self.inst.r = FakeRemote({"/dev/ubi0_0": img})
        self.assertEqual(self.inst.stock_kernel_image(None), img)
        self.assertFalse(list(self.inst.backups.glob("*.tmp")))


class Space(Base):
    def test_too_little_room_refused(self):
        self.inst.r = FakeRemote(df_kb=500)
        with self.assertRaises(SystemExit):
            self.inst.check_space()

    def test_enough_room(self):
        self.inst.r = FakeRemote(df_kb=100000)
        self.inst.check_space()


class Backup(Base):
    def test_every_volume_and_a_mounted_one_that_changed(self):
        self.inst.vols = {"kernel": ("/dev/ubi0_0", 10), "data": ("/dev/ubi0_3", 10)}
        self.inst.r = FakeRemote({"/dev/ubi0_0": b"k", "/dev/ubi0_3": b"d"},
                                 mounts="ubi0:data /mnt/data ubifs rw 0 0\n", unreadable=("/dev/ubi0_3",))
        bk = self.inst.backup()
        self.assertEqual((bk / "ubi0_0-kernel.img").read_bytes(), b"k")
        self.assertTrue((bk / "ubi0_3-data.img").exists())

    def test_unmounted_volume_that_differs_stops(self):
        self.inst.vols = {"kernel": ("/dev/ubi0_0", 10)}
        self.inst.r = FakeRemote({"/dev/ubi0_0": b"k"}, unreadable=("/dev/ubi0_0",))
        with self.assertRaises(SystemExit):
            self.inst.backup()


class RollbackRelease(unittest.TestCase):
    def test_kernel2_of_another_release_refused(self):
        with self.assertRaises(SystemExit) as cm:
            rrk.check_release(uimage("Linux-2.6.37-gc563a3e"), "2.6.37-ge384483", "kernel2")
        self.assertIn("modules", str(cm.exception.code))

    def test_same_release_and_unknown_release_pass(self):
        rrk.check_release(uimage("Linux-2.6.37-ge384483"), "2.6.37-ge384483", "kernel2")
        rrk.check_release(uimage("Linux-2.6.37-ge384483"), "", "backup")


class StockKernelKept(Base):
    def setUp(self):
        super().setUp()
        self.inst.mode, self.inst.k6 = irk.STOCK, "/kernel6"
        self.img = uimage("Linux-2.6.37-ge384483")[:164]

    def _files(self, release=b"2.6.37-ge384483", checksum=None):
        return {"/kernel6/stock.uImage": self.img,
                "/kernel6/stock.uImage.md5": (checksum or md5(self.img)).encode(),
                "/kernel6/stock.release": release}

    def test_valid_kept_copy_is_reused(self):
        self.inst.r = FakeRemote(self._files(), release="2.6.37-ge384483")
        self.assertTrue(self.inst.stock_kernel_kept())

    def test_another_release_not_reused(self):
        self.inst.r = FakeRemote(self._files(release=b"2.6.37-gOTHER"), release="2.6.37-ge384483")
        self.assertFalse(self.inst.stock_kernel_kept())

    def test_wrong_checksum_not_reused(self):
        self.inst.r = FakeRemote(self._files(checksum="0" * 32), release="2.6.37-ge384483")
        self.assertFalse(self.inst.stock_kernel_kept())

    def test_no_copy_not_reused(self):
        self.inst.r = FakeRemote(release="2.6.37-ge384483")
        self.assertFalse(self.inst.stock_kernel_kept())


class EnsureStockFallback(Base):
    def setUp(self):
        super().setUp()
        self.inst.mode, self.inst.k6 = irk.STOCK, "/kernel6"
        self.inst.vols = {"kernel": ("/dev/ubi0_0", 4096), "kernel2": ("/dev/ubi0_1", 4096)}
        self.stock = uimage("Linux-2.6.37-ge384483")[:164]
        self.kept = {"/kernel6/stock.uImage": self.stock, "/kernel6/stock.uImage.md5": md5(self.stock).encode()}

    def test_written_to_kernel2_when_it_differs(self):
        r = self.inst.r = FakeRemote(dict(self.kept, **{"/dev/ubi0_1": b"old-kernel2"}))
        self.inst.ensure_stock_fallback()
        self.assertEqual(r.files["/dev/ubi0_1"], self.stock)

    def test_skipped_when_kernel2_already_matches(self):
        r = self.inst.r = FakeRemote(dict(self.kept, **{"/dev/ubi0_1": self.stock}))
        self.inst.ensure_stock_fallback()
        self.assertFalse(any("ubiupdatevol /dev/ubi0_1" in c for c in r.log))

    def test_no_kernel2_volume_is_a_warning_not_an_error(self):
        self.inst.vols = {"kernel": ("/dev/ubi0_0", 4096)}
        r = self.inst.r = FakeRemote(self.kept)
        self.inst.ensure_stock_fallback()
        self.assertFalse(any("ubiupdatevol" in c for c in r.log))

    def test_no_kept_copy_refuses(self):
        self.inst.r = FakeRemote({"/dev/ubi0_1": b"old-kernel2"})
        with self.assertRaises(SystemExit):
            self.inst.ensure_stock_fallback()


class Confirm(Base):
    KEY = "/sys/class/block/loop*/loop/backing_file"
    MARK = "/mnt/data/kernel6/rootfs.unconfirmed"

    def test_confirms_when_the_current_image_booted(self):
        r = self.inst.r = FakeRemote({self.KEY: b"/kernel6/rootfs.sqfs\n", self.MARK: b""})
        self.assertTrue(self.inst.confirm())
        self.assertNotIn(self.MARK, r.files)

    def test_does_not_confirm_on_the_fallback_image(self):
        r = self.inst.r = FakeRemote({self.KEY: b"/kernel6/rootfs.sqfs.old\n", self.MARK: b""})
        self.assertFalse(self.inst.confirm())
        self.assertIn(self.MARK, r.files)

    def test_no_loop_backing_file_is_not_confirmed(self):
        self.inst.r = FakeRemote({self.MARK: b""})
        self.assertEqual(self.inst.booted_rootfs(), "")
        self.assertFalse(self.inst.confirm())


class NodeCleanup(unittest.TestCase):
    def test_only_the_nodes_this_run_made_are_removed(self):
        self.assertIn(irk.MADE_NODES, irk.MKNODS_CMD)
        self.assertIn("[ -c $n ] ||", irk.MKNODS_CMD)     # an existing node is not listed
        self.assertEqual(irk.UNMKNODS_CMD, f"[ -f {irk.MADE_NODES} ] && rm -f $(cat {irk.MADE_NODES}) "
                                           f"{irk.MADE_NODES}; true")


if __name__ == "__main__":
    unittest.main()
