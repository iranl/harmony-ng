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

    def __init__(self, files: dict[str, bytes] | None = None, ubi_fails: bool = False):
        self.files = dict(files or {})
        self.ubi_fails = ubi_fails
        self.log: list[str] = []

    def run(self, cmd: str, check: bool = True, timeout: int = 600) -> str:
        self.log.append(cmd)
        if m := re.fullmatch(r"(?:\S+ )?md5sum '([^']+)'( 2>/dev/null; true)?", cmd):
            f = self.files.get(m.group(1))
            return f"{md5(f)}  {m.group(1)}\n" if f is not None else ""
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
        if m := re.fullmatch(r"rm -f '?([^' ]+)'?; true", cmd):
            self.files.pop(m.group(1), None)
        return ""

    def push(self, local, remote: str) -> None:
        self.files[remote] = local if isinstance(local, bytes) else local.read_bytes()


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


if __name__ == "__main__":
    unittest.main()
