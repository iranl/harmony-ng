#!/usr/bin/env python3
"""hub_util CLI tests (hub_util built for the host).

- flash-image exits 3 when it stops before anything is erased or written (update.sh then keeps
  the old kernel and the Hub may restart), also while hub_rf runs, 2 on a usage error;
- the recovery access point helpers are gone: "portal" and "dhcpd" are unknown commands (usage,
  exit 1, nothing listens) and the usage text does not list them.
- removed applets (mknod, register_ehci, eth_fix, sync, hub_sync) are unknown commands.
- restore: a JFFS2 the overlayfs root keeps rw has its garbage collection thread stopped, and
  the write does not start while it runs (test-remount-ro on a stand-in /proc).
"""

from __future__ import annotations

import os
import pathlib
import subprocess
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SRC = REPO_DIR / "payload" / "source"


def hub_util_sources() -> list[str]:
    """hub_util's sources as build/compile_all.sh lists them (the list may grow)"""
    for line in (REPO_DIR / "build" / "compile_all.sh").read_text().splitlines():
        if '-o "$BIN/hub_util"' in line:
            return [str(REPO_DIR / t) for t in line.split() if t.startswith("payload/source/") and t.endswith(".c")]
    raise RuntimeError("hub_util build line not found in build/compile_all.sh")


class HubUtilCli(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = pathlib.Path(cls.tmp.name) / "hub_util"
        srcs = hub_util_sources()
        subprocess.run(["gcc", "-Wall", "-O2", "-DTEST_HARNESS", f"-I{SRC}", "-o", str(cls.bin), *srcs, "-lm", "-lcrypt"], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_removed_commands_are_unknown(self):
        for cmd in ("mknod", "register_ehci", "eth_fix", "sync", "hub_sync"):
            res = subprocess.run([str(self.bin), cmd], capture_output=True, text=True)
            self.assertEqual(res.returncode, 1)
            self.assertIn("Usage:", res.stderr)
            self.assertNotIn(f"  {cmd}", res.stderr)


    def test_flash_image_nothing_written_is_exit_3(self):
        d = pathlib.Path(self.tmp.name)
        res = subprocess.run([str(self.bin), "flash-image", str(d / "missing.uImage"), "/dev/mtd1"],
                             capture_output=True, text=True, timeout=10)
        self.assertEqual(res.returncode, 3, res.stderr)
        bad = d / "bad.uImage"
        bad.write_bytes(b"not a uImage" * 100)
        res = subprocess.run([str(self.bin), "flash-image", str(bad), "/dev/mtd1"], capture_output=True, text=True, timeout=10)
        self.assertEqual(res.returncode, 3, res.stderr)
        res = subprocess.run([str(self.bin), "flash-image"], capture_output=True, text=True, timeout=10)
        self.assertEqual(res.returncode, 2, res.stderr)

    def test_flash_image_with_hub_rf_running_is_exit_3(self):
        """Refused while hub_rf runs (it shares the SPI bus): nothing written, exit 3. A process
        named hub_rf (a copy of sleep) in a PID namespace of its own (hub_util looks at pids under
        32768, as on the Hub)."""
        import shutil
        if not shutil.which("unshare"):
            self.skipTest("unshare not available")
        d = pathlib.Path(self.tmp.name)
        fake = d / "hub_rf"
        shutil.copy("/bin/sleep", fake)
        script = (f"'{fake}' 5 & sleep 0.3; '{self.bin}' flash-image '{d / 'missing.uImage'}' /dev/mtd1; "
                  "echo rc=$?; kill %1")
        res = subprocess.run(["unshare", "--user", "--map-root-user", "--pid", "--fork", "--mount-proc",
                              "sh", "-c", script], capture_output=True, text=True, timeout=20)
        if res.returncode != 0 and "rc=" not in res.stdout:
            self.skipTest(f"no PID namespace here: {res.stderr.strip()[:80]}")
        self.assertIn("rc=3", res.stdout, res.stderr)
        self.assertIn("stop hub_rf", res.stderr)

    def test_no_portal_or_dhcpd_command(self):
        for cmd in (["portal", "9141"], ["dhcpd", "lo", "127.0.0.1", "127.0.0.2", "127.0.0.3"]):
            res = subprocess.run([str(self.bin), *cmd], capture_output=True, text=True, timeout=10)
            self.assertEqual(res.returncode, 1, cmd)
            self.assertIn("Usage:", res.stderr)
        self.assertNotIn("portal", res.stderr)
        self.assertNotIn("dhcpd", res.stderr)

    def _remount_ro(self, mounts, threads=(), busy="/:/overlay:/cache", unkillable=False):
        """hub_util test-remount-ro on a stand-in /proc: mounts lines, kernel threads {pid: name}"""
        import os
        with tempfile.TemporaryDirectory() as root:
            proc = pathlib.Path(root) / "proc"
            proc.mkdir()
            (proc / "mounts").write_text("".join(f"{ln}\n" for ln in mounts))
            (proc / "mtd").write_text('dev:    size   erasesize  name\nmtd5: 00a00000 00010000 "root"\n'
                                      'mtd6: 009f0000 00010000 "data"\n')
            for pid, name in dict(threads).items():
                (proc / str(pid)).mkdir()
                (proc / str(pid) / "stat").write_text(f"{pid} ({name}) S 2 0 0\n")
            env = dict(os.environ, HUB_UTIL_TEST_ROOT=root, HUB_UTIL_TEST_EBUSY=busy)
            if unkillable:
                env["HUB_UTIL_TEST_UNKILLABLE"] = "1"
            res = subprocess.run([str(self.bin), "test-remount-ro"], capture_output=True, text=True,
                                 timeout=30, env=env)
            alive = {pid for pid in dict(threads) if (proc / str(pid) / "stat").exists()}
        return res, alive

    # as the 6.18 kernel lists them: the /cache bind mount under its device source
    OVERLAY_618 = ["mtd:data /overlay jffs2 rw,relatime 0 0", "mtd:data /cache jffs2 rw,relatime 0 0",
                   "overlay / overlay rw,lowerdir=/rom,upperdir=/overlay/upper,workdir=/overlay/work 0 0"]

    def test_restore_stops_gc_of_busy_jffs2_under_overlay(self):
        # the "data" JFFS2 stays rw under the overlayfs root: its GC thread is stopped, then go on
        res, alive = self._remount_ro(self.OVERLAY_618, {57: "jffs2_gcd_mtd6", 58: "jffs2_gcd_mtd9"})
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(alive, {58})
        self.assertIn("stopped jffs2_gcd_mtd6", res.stderr)

    def test_restore_refuses_when_gc_thread_survives(self):
        res, alive = self._remount_ro(self.OVERLAY_618, {57: "jffs2_gcd_mtd6"}, unkillable=True)
        self.assertEqual(res.returncode, 1)
        self.assertIn("jffs2_gcd_mtd6 still runs", res.stderr)

    def test_restore_goes_on_when_gc_already_stopped(self):
        # an earlier run stopped it: nothing left that writes
        res, _ = self._remount_ro(self.OVERLAY_618)
        self.assertEqual(res.returncode, 0, res.stderr)

    def test_restore_refuses_busy_jffs2_of_unknown_partition(self):
        mounts = ["overlay / overlay rw 0 0", "ubi0:x /overlay jffs2 rw 0 0"]
        res, _ = self._remount_ro(mounts)
        self.assertEqual(res.returncode, 1)
        self.assertIn("is unknown", res.stderr)

    def test_restore_refuses_busy_jffs2_without_overlay(self):
        # stock layout (no overlayfs): a busy JFFS2 stays fatal, as before
        res, alive = self._remount_ro(["/dev/mtdblock6 /data jffs2 rw 0 0"], {57: "jffs2_gcd_mtd6"}, busy="/data")
        self.assertEqual(res.returncode, 1)
        self.assertEqual(alive, {57})
        self.assertIn("cannot make /data read-only", res.stderr)

    def test_restore_remounts_free_jffs2_read_only(self):
        res, alive = self._remount_ro(["/dev/mtdblock6 /data jffs2 rw 0 0"], {57: "jffs2_gcd_mtd6"}, busy="")
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(alive, {57})


def uimage(name: bytes, load: int, data: bytes) -> bytes:
    """a legacy uImage: MIPS Linux kernel, LZMA"""
    import struct
    import zlib
    hdr = struct.pack(">IIIIIIIBBBB32s", 0x27051956, 0, 0, len(data), load, load, zlib.crc32(data),
                      5, 5, 2, 3, name)
    return hdr[:4] + struct.pack(">I", zlib.crc32(hdr)) + hdr[8:] + data


class UbootNgInstall(unittest.TestCase):
    """hub_util ubootng-install refuses, writing nothing (exit 3), unless the Hub has the stock layout
    and a kernel that knows the U-Boot-NG one. A stand-in /proc/mtd and /sys tree."""
    STOCK = ('dev:    size   erasesize  name\nmtd0: 00010000 00010000 "u-boot"\n'
             'mtd1: 000f0000 00010000 "kernel"\nmtd2: 000f0000 00010000 "kernel2"\n'
             'mtd3: 00400000 00010000 "root"\nmtd4: 009f0000 00010000 "data"\n'
             'mtd5: 00010000 00010000 "state"\nmtd6: 00010000 00010000 "mfg"\n')
    OFFSETS = {0: 0, 1: 0x10000, 2: 0x100000, 3: 0x1f0000, 4: 0x5f0000, 5: 0xfe0000, 6: 0xff0000}

    @classmethod
    def setUpClass(cls):
        HubUtilCli.setUpClass.__func__(cls)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_install(self, image: bytes, proc_mtd: str = STOCK, offsets=None, bootstate=True,
                    mfg_node="partition-mfg@ff0000", dev=None):
        """dev: {N: bytes} stand-in /dev/mtdN files (their size is the partition's)"""
        with tempfile.TemporaryDirectory() as root:
            r = pathlib.Path(root)
            (r / "dev").mkdir()
            for n, data in (dev or {}).items():
                (r / "dev" / f"mtd{n}").write_bytes(data)
            (r / "proc").mkdir()
            (r / "proc" / "mtd").write_text(proc_mtd)
            for n, off in (self.OFFSETS if offsets is None else offsets).items():
                d = r / "sys" / "class" / "mtd" / f"mtd{n}"
                d.mkdir(parents=True)
                (d / "offset").write_text(f"{off}\n")
            (r / "fw" / mfg_node).mkdir(parents=True)
            (r / "sys" / "class" / "mtd" / "mtd6").mkdir(parents=True, exist_ok=True)
            os.symlink(r / "fw" / mfg_node, r / "sys" / "class" / "mtd" / "mtd6" / "of_node")
            if bootstate:
                b = r / "sys" / "devices" / "platform" / "bootstate"
                b.mkdir(parents=True)
                (b / "next").write_text("linux\n")
            img = r / "u-boot-ng.uImage"
            img.write_bytes(image)
            return subprocess.run([str(self.bin), "ubootng-install", "--dry-run", str(img)], capture_output=True,
                                  text=True, timeout=30, env=dict(os.environ, HUB_UTIL_TEST_ROOT=root))

    GOOD = uimage(b"U-Boot-NG v2026.10 hub", 0x80100000, b"\x5d" * 4096)

    def test_usage(self):
        res = subprocess.run([str(self.bin), "ubootng-install"], capture_output=True, text=True, timeout=10)
        self.assertEqual(res.returncode, 2)

    def test_not_a_uboot_ng_image(self):
        res = self.run_install(uimage(b"MIPS OpenWrt Linux", 0x80100000, b"x" * 100))
        self.assertEqual(res.returncode, 3)
        self.assertIn("not a U-Boot-NG image", res.stderr)
        res = self.run_install(uimage(b"U-Boot-NG", 0x80060000, b"x" * 100))
        self.assertEqual(res.returncode, 3)
        self.assertIn("load address", res.stderr)
        res = self.run_install(uimage(b"U-Boot-NG", 0x80100000, b"x" * 0x50000))
        self.assertEqual(res.returncode, 3)
        self.assertIn("slot holds", res.stderr)
        bad = bytearray(self.GOOD)
        bad[-1] ^= 1
        self.assertEqual(self.run_install(bytes(bad)).returncode, 3)

    def test_not_the_stock_layout(self):
        res = self.run_install(self.GOOD, offsets={**self.OFFSETS, 2: 0x110000})
        self.assertEqual(res.returncode, 3)
        self.assertIn("not the stock layout", res.stderr)
        res = self.run_install(self.GOOD, proc_mtd=self.STOCK.replace('"kernel2"', '"spare"'))
        self.assertEqual(res.returncode, 3)
        self.assertIn("not the stock layout", res.stderr)

    def test_offsets_from_proc_mtd_without_sysfs(self):
        """The stock kernel (2.6.31) has no /sys/class/mtd/mtdN/offset: the partitions follow each other
        from 0, so their offsets are the sums of the sizes before them in /proc/mtd."""
        res = self.run_install(self.GOOD, offsets={})
        self.assertNotIn("not the stock layout", res.stderr)
        self.assertIn("update first", self.run_install(self.GOOD, offsets={}, bootstate=False).stderr)
        res = self.run_install(self.GOOD, proc_mtd=self.STOCK.replace("mtd1: 000f0000", "mtd1: 000e0000"),
                               offsets={})
        self.assertEqual(res.returncode, 3)
        self.assertIn("not the stock layout", res.stderr)
        res = self.run_install(self.GOOD, proc_mtd=self.STOCK.replace("mtd0:", "mtd9:"), offsets={})
        self.assertIn("not the stock layout", res.stderr)   # a gap: not one flash from 0

    def test_kernel_without_the_uboot_ng_layout(self):
        res = self.run_install(self.GOOD, bootstate=False)
        self.assertEqual(res.returncode, 3)
        self.assertIn("update first", res.stderr)
        res = self.run_install(self.GOOD, mfg_node="mfg@ff0000")
        self.assertEqual(res.returncode, 3)
        self.assertIn("update first", res.stderr)

    def test_a_cut_install_is_refused(self):
        """0x10000 erased (U-Boot-NG cut) or holding U-Boot-NG (the kernel cut): the kernel the cut run
        read back is gone, and U-Boot-NG must never be taken for the kernel. Exit 4, nothing written,
        never "run it again"."""
        part = 0xf0000
        erased = b"\xff" * part
        for kernel, says in ((erased, "starts erased"),
                             (self.GOOD + b"\xff" * (part - len(self.GOOD)), "holds U-Boot-NG")):
            res = self.run_install(self.GOOD, dev={1: kernel, 2: erased})
            self.assertEqual(res.returncode, 4, res.stderr)
            self.assertIn("an earlier install was cut", res.stderr)
            self.assertIn(says, res.stderr)
            self.assertIn("Do not run it again", res.stderr)

    def test_installed_already_needs_its_partition_at_0x10000(self):
        ng = ('dev:    size   erasesize  name\nmtd0: 00010000 00010000 "u-boot"\n'
              'mtd1: 00050000 00010000 "u-boot-ng"\nmtd2: 00010000 00010000 "u-boot-env"\n')
        res = self.run_install(self.GOOD, proc_mtd=ng, offsets={0: 0, 1: 0x20000, 2: 0x60000, 6: 0xff0000})
        self.assertEqual(res.returncode, 3)
        self.assertIn("320 KB partition at 0x10000", res.stderr)


class FlashImageUbootNgMark(unittest.TestCase):
    """With U-Boot-NG installed, flash-image writes only a kernel that takes its mtdparts= (uImage
    name ending in " mtdparts"): an older one runs on the stock partitions, and its own next update
    writes over U-Boot-NG. Refused before any device is opened: exit 3."""
    NG = ('dev:    size   erasesize  name\nmtd0: 00010000 00010000 "u-boot"\n'
          'mtd1: 00050000 00010000 "u-boot-ng"\nmtd2: 00010000 00010000 "u-boot-env"\n'
          'mtd3: 001e0000 00010000 "kernel"\nmtd4: 003a0000 00010000 "root"\n')

    @classmethod
    def setUpClass(cls):
        HubUtilCli.setUpClass.__func__(cls)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def flash(self, name: bytes, proc_mtd: str = NG, keep: bool = False):
        with tempfile.TemporaryDirectory() as root:
            r = pathlib.Path(root)
            (r / "proc").mkdir()
            (r / "proc" / "mtd").write_text(proc_mtd)
            img = r / "k.uImage"
            img.write_bytes(uimage(name, 0x80060000, b"\x5d" * 4096))
            return subprocess.run([str(self.bin), "flash-image", "--dry-run", *(["--keep-ubootng"] if keep else []),
                                   str(img), "/dev/mtd3"],
                                  capture_output=True, text=True, timeout=30,
                                  env=dict(os.environ, HUB_UTIL_TEST_ROOT=root))

    def test_an_older_kernel_is_refused(self):
        res = self.flash(b"Linux-6.18.65-harmony")
        self.assertEqual(res.returncode, 3, res.stderr)
        self.assertIn("does not know the U-Boot-NG layout", res.stderr)

    def test_a_marked_kernel_passes_the_mark_check(self):
        res = self.flash(b"Linux-6.18.65-harmony mtdparts")
        self.assertNotIn("does not know the U-Boot-NG layout", res.stderr)

    def test_keep_ubootng_refuses_an_older_6_18_kernel(self):
        """--keep-ubootng is for the stock kernel; a 6.18 one without the mark is refused there too"""
        res = self.flash(b"Linux-6.18.65-harmony", keep=True)
        self.assertEqual(res.returncode, 3, res.stderr)
        self.assertIn("does not know the U-Boot-NG layout", res.stderr)
        res = self.flash(b"Linux-6.18.65-harmony mtdparts", keep=True)
        self.assertNotIn("does not know the U-Boot-NG layout", res.stderr)
        res = self.flash(b"Linux-2.6.31-g89d565c", keep=True)
        self.assertNotIn("does not know the U-Boot-NG layout", res.stderr, "the stock kernel")

    def test_the_stock_layout_takes_any_kernel(self):
        stock = self.NG.replace('"u-boot-ng"', '"kernel2"')
        res = self.flash(b"Linux-6.18.65-harmony", stock)
        self.assertNotIn("does not know the U-Boot-NG layout", res.stderr)


if __name__ == "__main__":
    unittest.main()
