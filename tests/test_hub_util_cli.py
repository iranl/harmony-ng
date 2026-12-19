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


if __name__ == "__main__":
    unittest.main()
