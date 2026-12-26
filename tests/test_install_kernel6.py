#!/usr/bin/env python3
"""tools/install_kernel6.py picks the step from what the Hub runs, and tools/rollback_kernel6.py
builds the 10 MB data + cache image (or refuses a backup without one)."""

from __future__ import annotations

import contextlib
import io
import pathlib
import re
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import install_kernel6 as ik  # noqa: E402
import rollback_kernel6 as rk  # noqa: E402

OLD_MTD = 'mtd4: 00500000 00010000 "data"\nmtd5: 00500000 00010000 "cache"\n'
NEW_MTD = 'mtd4: 009f0000 00010000 "data"\nmtd5: 00010000 00010000 "state"\n'


class BackupTransfer(unittest.TestCase):
    def test_stalled_partition_restarts_and_only_publishes_verified_bytes(self):
        from contextlib import redirect_stdout
        from unittest.mock import patch
        import hashlib
        import io
        import subprocess

        block = ik.BACKUP_BLOCK_BYTES
        data = b"a" * block + b"b" * 4096
        hub = ik.Hub("example", None)
        for failure in ("short", "timeout", "checksum", None):
            def stream(cmd, dst, meter, timeout):
                self.assertEqual((cmd, meter.total), ("cat '/dev/mtd4'", len(data)))
                dst.write(b"partial")
                raise subprocess.TimeoutExpired(cmd, timeout)

            def run(cmd, **kwargs):
                if cmd == f"dd if=/dev/mtd4 bs=4096 skip=0 count={block // 4096}":
                    return subprocess.CompletedProcess(cmd, 0, data[:block])
                self.assertEqual(cmd, f"dd if=/dev/mtd4 bs=4096 skip={block // 4096} count=1")
                if failure == "timeout":
                    raise subprocess.TimeoutExpired(cmd, ik.BACKUP_BLOCK_TIMEOUT)
                return subprocess.CompletedProcess(cmd, 0, b"x" if failure == "short" else data[block:])

            digest = "wrong" if failure == "checksum" else hashlib.md5(data).hexdigest()
            buf = io.StringIO()
            with tempfile.TemporaryDirectory() as tmp, patch.object(hub, "_cmd", side_effect=lambda c: c), \
                    patch.object(hub, "run", side_effect=[f"mtd4: {len(data):08x} 00010000"] * 2 + [digest]), \
                    patch.object(ik.progress, "stream", side_effect=stream), \
                    patch.object(ik.progress, "INTERVAL", 0), \
                    patch.object(ik.subprocess, "run", side_effect=run), \
                    redirect_stdout(buf):
                path = pathlib.Path(tmp) / "data.bin"
                if failure:
                    with self.assertRaises(SystemExit):
                        hub.pull("/dev/mtd4", path)
                    self.assertEqual(list(path.parent.iterdir()), [])
                else:
                    hub.pull("/dev/mtd4", path)
                    self.assertEqual(path.read_bytes(), data)
                    out = buf.getvalue()
                    self.assertIn("1 MiB blocks", out)
                    self.assertEqual(out.splitlines()[-1], f"[progress] {len(data)} / {len(data)} bytes")


class DetectMode(unittest.TestCase):
    def test_modes(self):
        self.assertEqual(ik.detect_mode("2.6.31-g89d565c\n", OLD_MTD), ik.STOCK)
        self.assertEqual(ik.detect_mode("6.18.65-harmony", OLD_MTD), ik.OLD_LAYOUT)
        self.assertEqual(ik.detect_mode("6.18.65-harmony", NEW_MTD), ik.CURRENT)
        with self.assertRaises(SystemExit):
            ik.detect_mode("3.3.8", NEW_MTD)


class FakeHub:
    """Answers like a freshly rooted stock Hub: no df anywhere, the static hub_util has one"""
    def __init__(self):
        self.cmds, self.pushed = [], []

    def run(self, remote, check=True, timeout=600):
        self.cmds.append(remote)
        if "k6_hub_util df" in remote:
            return "4321\n"
        return ""

    def push(self, local, remote):
        self.pushed.append(remote)

    def mtd_if_any(self, name):
        """as the real Hub: the partition when it has one (the test's mtd), else an empty string"""
        mtd = getattr(self, "mtd", None)
        return mtd(name) if mtd else ""

    def led(self, value):
        """The front light the tool sets (Hub.led), kept in order"""
        self.__dict__.setdefault("leds", []).append(value)

    def close(self):
        self.cmds.append("(session closed)")


class StockHubWithoutHarmonyNG(unittest.TestCase):
    def test_free_space_from_the_static_hub_util(self):
        hub = FakeHub()
        inst = ik.Installer(hub, pathlib.Path("files"), pathlib.Path("scripts"), None, pathlib.Path("bk"))
        self.assertEqual(inst.free_kb("/data"), 4321, "no df on the Hub: hub_util df answers")
        self.assertEqual(hub.pushed, ["/tmp/k6_hub_util"])

    def test_ssh_server_kept_until_the_kernel_is_written(self):
        self.assertFalse(any("dropbear" in p for p in ik.STOCK_ERA), ik.STOCK_ERA)
        self.assertNotIn("/data/harmony/bin", ik.STOCK_ERA)
        # the loop itself, on a copy of the folder
        import subprocess
        with tempfile.TemporaryDirectory() as d:
            b = pathlib.Path(d) / "bin"
            b.mkdir()
            for n in ("dropbearmulti", "dropbear", "scp", "ssh", "hub_daemon", "hub_rf", "busybox"):
                (b / n).write_text("x")
            subprocess.run(["sh", "-c", ik.STOCK_ERA_BIN.replace("/data/harmony/bin", str(b))], check=True)
            self.assertEqual(sorted(p.name for p in b.iterdir()), ["dropbear", "dropbearmulti", "scp", "ssh"])

    def test_refused_before_anything_is_deleted(self):
        # free space plus every file a deploy puts back is not enough: nothing removed, nothing stopped
        class Tight(FakeHub):
            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                if "k6_hub_util df" in remote:
                    return "100\n"
                if remote.startswith("walk()"):
                    return "50\n"
                return ""
        hub = Tight()
        with tempfile.TemporaryDirectory() as d:
            files = pathlib.Path(d)
            (files / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * 3_000_000)
            inst = ik.Installer(hub, files, files, None, files / "bk")
            inst.rescue_bb = None
            with self.assertRaises(SystemExit) as ctx:
                inst.from_stock_room()
        self.assertIn("Nothing was changed", str(ctx.exception))
        self.assertFalse([c for c in hub.cmds if c.startswith(("rm ", "for f in", "for p in")) or "killall" in c],
                         hub.cmds)

    def test_stock_copies_removed_only_where_the_data_partition_has_one(self):
        # the stock kernel's union root: non-executable copies in the merged root are removed
        # (whiteout); executable stock originals and other programs stay
        import subprocess
        with tempfile.TemporaryDirectory() as d:
            r = pathlib.Path(d)
            for p, mode in (("/usr/bin/hal", 0o644), ("/usr/sbin/bluetoothd", 0o644),
                            ("/usr/bin/dbus-daemon", 0o755), ("/usr/bin/watchdog", 0o644),
                            ("/opt/luaworks/luaworks", 0o755), ("/usr/bin/lua", 0o644)):
                (r / p[1:]).parent.mkdir(parents=True, exist_ok=True)
                (r / p[1:]).write_text("merged view")
                (r / p[1:]).chmod(mode)
            cmd = ik.STOCK_COPIES_RM.replace('"$p"', f'"{r}$p"')
            subprocess.run(["sh", "-c", cmd], check=True)
            left = sorted(str(f.relative_to(r)) for f in r.rglob("*") if f.is_file())
            self.assertEqual(left, ["opt/luaworks/luaworks", "usr/bin/dbus-daemon", "usr/bin/lua"])

    def test_switch_removes_the_stock_copies_with_the_old_binaries(self):
        # from_stock passes the copies' removal to make_room, after the backup and the stop
        calls = []

        class Stop(Exception):
            pass

        class Stock(FakeHub):
            host = "hub.invalid"

            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                if remote.startswith("ls /lib/firmware"):
                    return "ok\n"
                return ""

            def pull(self, remote, local):
                local.write_bytes(b"")

            def mtd(self, name):
                return "/dev/mtd0"
        with tempfile.TemporaryDirectory() as d:
            files = pathlib.Path(d)
            (files / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * 1024)
            inst = ik.Installer(Stock(), files, files, None, files / "bk")
            inst.from_stock_room = lambda: 100
            inst.stop_services = lambda: calls.append("stop")

            def make_room(top, need, prefix, always, if_short, first=""):
                calls.append(("make_room", first))
                raise Stop
            inst.make_room = make_room
            with self.assertRaises(Stop):
                inst.from_stock()
        self.assertEqual(calls[0], "stop")
        self.assertIn(ik.STOCK_ERA_BIN, calls[1][1])
        self.assertIn(ik.STOCK_COPIES_RM, calls[1][1])


LS_WITHOUT_R = """#!/bin/sh
# ls of the stock Hub BusyBox 1.13.4: no -R
for a in "$@"; do case "$a" in -*R*) echo "ls: invalid option -- R" >&2; exit 1 ;; esac; done
exec /bin/ls "$@"
"""


class LocalHub:
    """Runs the tool's shell commands here, with /data under a temp folder and an ls without -R
    first in PATH; df and md5sum answers are scripted."""
    def __init__(self, root: pathlib.Path, free: str = "100"):
        self.root, self.free, self.cmds, self.pushed = root, free, [], []
        self.bin = root / "fakebin"
        self.bin.mkdir(exist_ok=True)
        (self.bin / "ls").write_text(LS_WITHOUT_R)
        (self.bin / "ls").chmod(0o755)

    def led(self, value):
        """The front light the tool sets (Hub.led), kept in order"""
        self.__dict__.setdefault("leds", []).append(value)

    def run(self, remote, check=True, timeout=600):
        import os
        import subprocess
        self.cmds.append(remote)
        if "df" in remote:
            return self.free() if callable(self.free) else self.free + "\n"
        if remote.startswith("walk()"):
            env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}")
            cmd = remote.replace("'/data'", f"'{self.root}/data'")
            for prefix in ("/data/", "/mnt/", "/usr/", "/opt/"):
                cmd = cmd.replace(f"'{prefix}", f"'{self.root}{prefix}")
            out = subprocess.run(["sh", "-c", cmd], capture_output=True, text=True, env=env, check=False).stdout
            return out.replace(str(self.root), "")   # the paths as on the Hub
        return ""

    def push(self, local, remote):
        self.pushed.append(remote)


def v3_data_tree(root: pathlib.Path) -> None:
    """What a v3.0.0 deploy leaves in /data/harmony (sizes in bytes); www and icons are links
    into /cache on a v3 Hub"""
    import os
    b = root / "data" / "harmony" / "bin"
    b.mkdir(parents=True)
    (root / "data" / "harmony" / "lib").mkdir()
    for n, size in (("hub_daemon", 600 * 1024), ("hub_rf", 300 * 1024), ("hub_util", 100 * 1024),
                    ("dropbearmulti", 296 * 1024)):
        (b / n).write_bytes(b"x" * size)
    (root / "data" / "harmony" / "lib" / "libbearssl.so.0").write_bytes(b"x" * 200 * 1024)
    for link, to in (("hub_sntp", "hub_util"), ("dropbear", "dropbearmulti"), ("scp", "dropbearmulti")):
        os.symlink(to, b / link)
    (root / "cache").mkdir()
    (root / "cache" / "www").mkdir()
    (root / "cache" / "www" / "index.html.gz").write_bytes(b"w" * 900 * 1024)
    os.symlink("../../cache/www", root / "data" / "harmony" / "www")


class RoomCheck(unittest.TestCase):
    def test_counts_on_the_stock_busybox_ls(self):
        # the stock ls has no -R: the old "ls -lR" summed 0 KB there. The walk counts the stock-era
        # binaries and the library (1200 KB), not the SSH server STOCK_ERA_BIN keeps (dropbear*,
        # scp), not what www links to in /cache
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            v3_data_tree(root)
            hub = LocalHub(root)
            inst = ik.Installer(hub, root, root, None, root / "bk")
            self.assertEqual(inst.size_kb(ik.STOCK_ERA + ("/data/harmony/bin",) + ik.REDEPLOYABLE), 1200)

    def test_freed_space_is_half_of_the_sizes(self):
        # JFFS2 stores the binaries compressed: deleting 1200 KB of files frees about 600 KB
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            v3_data_tree(root)
            (root / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * (3000 * 1024))
            inst = ik.Installer(LocalHub(root, free="2400"), root, root, None, root / "bk")
            inst.rescue_bb = None
            plugin = root / "data/harmony/plugins/my plugin"
            plugin.mkdir(parents=True)
            (plugin / "tool").write_bytes(b"p" * 300 * 1024)
            (root / "data/harmony/devices.json").write_text("{}")
            with self.assertRaises(SystemExit) as ctx:   # 2400 + 600 < 3256
                inst.from_stock_room()
            # what was counted, what is short of it, and what else is big (without what is counted)
            said = str(ctx.exception)
            for words in ("needs 3256 KB", "2400 KB are free", "can remove (1200 KB) free about 600 KB",
                          "256 KB are missing", "Nothing was changed",
                          "in /data:\n    300 KB  /data/harmony/plugins/my plugin/tool\n      1 KB  /data/harmony/devices.json\n"):
                self.assertIn(words, said)
            self.assertNotIn("USB stick", said)
            inst = ik.Installer(LocalHub(root, free="2700"), root, root, None, root / "bk")
            self.assertEqual(inst.from_stock_room(), 3256)   # 2700 + 600 >= 3256

    def test_stock_copies_counted(self):
        # the copies the stock union root made of the programs older releases made non-executable
        # count like the other files (half of their sizes): with them a switch the old count
        # refused fits. Non-executable copies in the merged root count, executable stock
        # originals (never chmod -x) do not
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            v3_data_tree(root)
            for p, kb in (("usr/bin/hal", 355), ("usr/sbin/bluetoothd", 476), ("usr/bin/dbus-daemon", 468),
                          ("usr/bin/watchdog", 7), ("opt/luaworks/luaworks", 3)):
                (root / p).parent.mkdir(parents=True, exist_ok=True)
                (root / p).write_bytes(b"c" * kb * 1024)
                (root / p).chmod(0o644)
            (root / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * (3000 * 1024))
            inst = ik.Installer(LocalHub(root, free="2100"), root, root, None, root / "bk")
            inst.rescue_bb = None
            # 2100 + (1200 + 1309) / 2 = 3354 >= 3256; without the copies 2100 + 600 < 3256
            self.assertEqual(inst.from_stock_room(), 3256)
            for p in ("usr/bin/hal", "usr/sbin/bluetoothd", "usr/bin/dbus-daemon"):
                (root / p).chmod(0o755)
            with self.assertRaises(SystemExit) as ctx:
                inst.from_stock_room()
            self.assertIn("Nothing was changed", str(ctx.exception))

    def test_busybox_not_counted_in_the_switch(self):
        # the rescue BusyBox (1.3 MB) is staged only when it fits after the image, else after the
        # first boot: it does not decide whether the switch can run
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            (root / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * (3000 * 1024))
            (root / "busybox").write_bytes(b"B" * 1_300_000)
            inst = ik.Installer(LocalHub(root), root, root, None, root / "bk")
            inst.rescue_bb = root / "busybox"
            self.assertEqual(inst.need_kb(), 3256)

    def test_busybox_staged_after_the_first_boot_when_short(self):
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            scripts = root / "scripts"
            scripts.mkdir()
            for s in ik.RESCUE_SCRIPTS:
                (scripts / s).write_text("#!/bin/sh\n")
            (root / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * 1024)
            (root / "busybox").write_bytes(b"B" * 1_300_000)
            hub = LocalHub(root, free="500")
            inst = ik.Installer(hub, root, scripts, None, root / "bk")
            inst.rescue_bb = root / "busybox"
            inst.stage("/cache-import/kernel6", "/data")
            self.assertNotIn("/cache-import/kernel6/busybox.new", hub.pushed)
            self.assertTrue(inst.busybox_later)
            inst.push_rescue_busybox()
            self.assertEqual(hub.pushed[-1], "/cache/kernel6/busybox.new")
            self.assertTrue(any("mv -f '/cache/kernel6/busybox.new' '/cache/kernel6/busybox'" in c for c in hub.cmds))
            # with room: staged at once, as busybox.new then renamed, nothing after the boot
            hub = LocalHub(root, free="5000")
            inst = ik.Installer(hub, root, scripts, None, root / "bk")
            inst.rescue_bb = root / "busybox"
            inst.stage("/cache-import/kernel6", "/data")
            self.assertIn("/cache-import/kernel6/busybox.new", hub.pushed)
            self.assertFalse(inst.busybox_later)

    def test_update_keeps_a_busybox_that_matches(self):
        # an update does not write the 1.3 MB again when the Hub has the same file
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            scripts = root / "scripts"
            scripts.mkdir()
            for s in ik.RESCUE_SCRIPTS:
                (scripts / s).write_text("#!/bin/sh\n")
            (root / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * 1024)
            (root / "busybox").write_bytes(b"B" * 1000)

            class Same(LocalHub):
                def run(self, remote, check=True, timeout=600):
                    if remote.startswith("md5sum '/cache/kernel6/busybox'"):
                        self.cmds.append(remote)
                        return ik.md5_file(root / "busybox") + "  /cache/kernel6/busybox\n"
                    return super().run(remote, check, timeout)
            hub = Same(root, free="5000")
            inst = ik.Installer(hub, root, scripts, None, root / "bk")
            inst.rescue_bb = root / "busybox"
            inst.stage("/cache/kernel6", "/cache/kernel6")
            self.assertFalse([p for p in hub.pushed if "busybox" in p], hub.pushed)

    def test_unmeasurable_space_removes_nothing(self):
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            hub = LocalHub(root, free="")
            inst = ik.Installer(hub, root, root, None, root / "bk")
            with self.assertRaises(SystemExit) as ctx:
                inst.make_room("/data", 100, "", ik.STOCK_ERA, ik.REDEPLOYABLE)
            self.assertIn("could not be measured", str(ctx.exception))
            self.assertFalse([c for c in hub.cmds if c.startswith("rm ")], hub.cmds)

    def test_room_refused_before_the_backup(self):
        # a refusal must not cost the 16 MB backup download first
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            v3_data_tree(root)
            (root / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * (4000 * 1024))

            class Stock(LocalHub):
                host = "hub.invalid"

                def run(self, remote, check=True, timeout=600):
                    if remote.startswith("ls /lib/firmware"):
                        return "ok\n"
                    return super().run(remote, check, timeout)

                def pull(self, remote, local):
                    self.cmds.append("pull " + remote)
                    local.write_bytes(b"")

                def mtd(self, name):
                    return "/dev/mtd0"
            hub = Stock(root, free="100")
            inst = ik.Installer(hub, root, root, None, root / "bk")
            with self.assertRaises(SystemExit):
                inst.from_stock()
            self.assertFalse([c for c in hub.cmds if c.startswith("pull ")], hub.cmds)


class WriteKernel(unittest.TestCase):
    def run_flash(self, rc: str, incomplete: bool = False, staged_root: str = "", ng_layout: bool = False,
                  keep_ubootng: bool = False):
        import subprocess
        parts = {"kernel": "/dev/mtd3"} if ng_layout else {"kernel": "/dev/mtd1", "kernel2": "/dev/mtd2"}

        class Flash(FakeHub):
            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                if "flash-image" in remote:
                    if rc == "timeout":
                        raise subprocess.TimeoutExpired(remote, timeout)
                    return f"flash-image: image does not fit\nrc={rc}\n"
                if remote.startswith("[ -e /tmp/harmony_kernel_incomplete ]"):
                    return "y\n" if incomplete else ""
                return ""

            def mtd(self, name):
                return parts[name]

            def mtd_if_any(self, name):
                return parts.get(name, "")
        hub = Flash()
        with tempfile.TemporaryDirectory() as d:
            inst = ik.Installer(hub, pathlib.Path(d), pathlib.Path(d), None, pathlib.Path(d))
            inst.keep_ubootng = keep_ubootng
            err = None
            import contextlib
            import io
            self.printed = io.StringIO()
            try:
                with contextlib.redirect_stdout(self.printed):
                    inst.write_kernel(staged_root)
            except SystemExit as e:
                err = str(e)
        if rc != "0":
            self.assertIsNotNone(err, "a failed flash-image must stop the tool")
        return hub, err

    def test_written_kernel_clears_the_marks(self):
        hub, err = self.run_flash("0")
        self.assertIsNone(err)
        self.assertTrue(any(c.startswith("rm -f /tmp/harmony_kernel_incomplete /data/harmony/kernel_retry")
                            for c in hub.cmds), hub.cmds)

    def test_both_stock_kernel_partitions(self):
        hub, _err = self.run_flash("0")
        self.assertTrue(any(re.search(r"flash-image \S+ /dev/mtd1 /dev/mtd2 2>&1", c) for c in hub.cmds), hub.cmds)

    def test_stock_under_uboot_ng_writes_behind_it(self):
        # the stock system under U-Boot-NG: both stock partitions, the kernel behind U-Boot-NG
        hub, err = self.run_flash("0", keep_ubootng=True)
        self.assertIsNone(err)
        self.assertTrue(any(re.search(r"flash-image --keep-ubootng \S+ /dev/mtd1 /dev/mtd2 2>&1", c) for c in hub.cmds),
                        hub.cmds)
        hub, _err = self.run_flash("0")
        self.assertFalse(any("--keep-ubootng" in c for c in hub.cmds), hub.cmds)

    def test_uboot_ng_layout_one_kernel_partition(self):
        # booted by U-Boot-NG: one "kernel" partition, no "kernel2"
        hub, err = self.run_flash("0", ng_layout=True)
        self.assertIsNone(err)
        self.assertTrue(any(re.search(r"flash-image \S+ /dev/mtd3  2>&1", c) for c in hub.cmds), hub.cmds)

    def test_nothing_written(self):
        hub, err = self.run_flash("3")
        self.assertIn("wrote nothing", err)
        self.assertIn("old kernel is whole", err)
        self.assertFalse(any("harmony_kernel_incomplete; true" in c for c in hub.cmds if c.startswith(": >")))
        self.assertFalse(any(c.startswith("rm -f /tmp/harmony_kernel_incomplete") for c in hub.cmds))

    def test_nothing_written_on_an_incomplete_kernel(self):
        _hub, err = self.run_flash("3", incomplete=True)
        self.assertIn("may be incomplete", err)

    def test_reason_shown(self):
        # flash-image writes its reason to stderr: it is shown, not dropped
        hub, _err = self.run_flash("3")
        self.assertTrue(any("flash-image" in c and "2>&1" in c for c in hub.cmds), hub.cmds)
        self.assertIn("image does not fit", self.printed.getvalue())

    def test_nothing_written_in_update_mode_removes_the_staged_root(self):
        # the old 6.18 kernel's init would write a staged root at its next boot
        hub, err = self.run_flash("3", staged_root="/cache/kernel6/rootfs.sqfs")
        self.assertIn("started again", err)
        self.assertTrue(any(c.startswith("rm -f '/cache/kernel6/rootfs.sqfs' '/cache/kernel6/rootfs.sqfs.kernel'")
                            for c in hub.cmds), hub.cmds)
        self.assertTrue(any("init.sh start" in c for c in hub.cmds), "the services run again")
        _hub, err = self.run_flash("127")
        self.assertIn("wrote nothing", err, "hub_util did not run: nothing written")

    def test_session_cut_during_the_write(self):
        hub, err = self.run_flash("timeout")
        self.assertIn("Do not restart", err)
        self.assertTrue(any(c.startswith(": > /tmp/harmony_kernel_incomplete") for c in hub.cmds), hub.cmds)

    def test_failed_write(self):
        hub, err = self.run_flash("1")
        self.assertIn("Do not restart", err)
        self.assertTrue(any(c.startswith(": > /tmp/harmony_kernel_incomplete") for c in hub.cmds), hub.cmds)


class InstallUbootNg(unittest.TestCase):
    """--uboot-ng: hub_util ubootng-install, and what its exit code means for the run"""
    def run_install(self, answer: str):
        class Hub(FakeHub):
            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                return answer if "ubootng-install" in remote else ""
        hub = Hub()
        inst = ik.Installer(hub, pathlib.Path("files"), pathlib.Path("scripts"), None, pathlib.Path("bk"))
        import contextlib
        import io
        err = restart = None
        with contextlib.redirect_stdout(io.StringIO()):
            try:
                restart = inst.install_uboot_ng(pathlib.Path("u-boot-ng-hub.uImage"))
            except SystemExit as e:
                err = str(e)
        inst.unsafe.close()
        return hub, restart, err

    def test_migration_restarts_the_hub(self):
        hub, restart, err = self.run_install("ubootng-install: done, 29 blocks rewritten and verified. Restart the "
                                             "Hub (/data/harmony/safe_reboot.sh): it boots through U-Boot-NG\nrc=0\n")
        self.assertIsNone(err)
        self.assertTrue(restart)
        self.assertEqual(hub.pushed, ["/tmp/k6_hub_util", "/tmp/u-boot-ng.uImage"])
        stop = next(i for i, c in enumerate(hub.cmds) if "killall -9 hub_rf hub_btstack" in c)
        write = next(i for i, c in enumerate(hub.cmds) if "ubootng-install" in c)
        self.assertLess(stop, write, "hub_rf shares the SPI bus: stopped before the write")
        self.assertFalse(any("init.sh start" in c for c in hub.cmds), "the services stay off until the restart")

    def test_newer_uboot_ng_in_place_no_restart(self):
        hub, restart, err = self.run_install("ubootng-install: U-Boot-NG updated, 2 blocks rewritten and verified\nrc=0\n")
        self.assertIsNone(err)
        self.assertFalse(restart)
        self.assertTrue(any("init.sh start" in c for c in hub.cmds), "the services run again")

    def test_nothing_written(self):
        """U-Boot-NG is optional: a refusal is a warning and the run goes on (no SystemExit), so
        install_hub.py deploys Harmony-NG all the same"""
        hub, restart, err = self.run_install("ubootng-install: this is a Hub Pro 2400 (skin 115)\nrc=3\n")
        self.assertIsNone(err)
        self.assertFalse(restart)
        self.assertTrue(any("init.sh start" in c for c in hub.cmds), "the services run again")

    def test_failed_write(self):
        for answer in ("ubootng-install: erase failed\nrc=1\n", ""):
            hub, _restart, err = self.run_install(answer)
            self.assertIn("Keep the Hub running", err)
            self.assertIn("cannot finish it", err, "never \"run it again\": the moved kernel is gone")
            self.assertNotIn("nothing was written", err)
            self.assertFalse(any("init.sh start" in c for c in hub.cmds))

    def test_earlier_install_cut(self):
        """exit 4: an earlier run was cut, this one wrote nothing; the services run again"""
        hub, _restart, err = self.run_install("ubootng-install: an earlier install was cut\nrc=4\n")
        self.assertIn("was cut", err)
        self.assertIn("Do not run --uboot-ng again", err)
        self.assertTrue(any("init.sh start" in c for c in hub.cmds), "the services run again")

    def test_update_in_place_cut(self):
        """exit 5: only U-Boot-NG was rewritten (kernel and root untouched): run it again, never
        restart first; never the "cannot finish it" of a first install"""
        hub, restart, err = self.run_install("ubootng-install: erase failed. U-Boot-NG may be incomplete; the "
                                             "kernel and root are untouched. Do not restart: run it again\nrc=5\n")
        self.assertIn("run this tool again with --uboot-ng", err)
        self.assertIn("Do not restart", err)
        self.assertNotIn("cannot finish it", err)
        self.assertFalse(restart)

    def test_light_after_the_write(self):
        """LED_WRITING for the write; on the paths that go on without a restart the light goes back
        to hub_daemon's (it writes it only on a change); exit 5 keeps the "do not unplug" light"""
        for answer, back in (("ubootng-install: U-Boot-NG updated, 2 blocks rewritten and verified\nrc=0\n", True),
                             ("ubootng-install: this is a Hub Pro 2400 (skin 115)\nrc=3\n", True),
                             ("ubootng-install: an earlier install was cut\nrc=4\n", True),
                             ("ubootng-install: erase failed. Do not restart: run it again\nrc=5\n", False)):
            hub, _restart, _err = self.run_install(answer)
            self.assertEqual(hub.leds, [ik.LED_WRITING], answer)
            write = next(i for i, c in enumerate(hub.cmds) if "ubootng-install" in c)
            steady = [i for i, c in enumerate(hub.cmds) if "/tmp/hub_led_steady" in c]
            self.assertEqual(bool(steady), back, answer)
            if back:
                self.assertGreater(steady[0], write)
                self.assertLess(steady[0], next(i for i, c in enumerate(hub.cmds) if "init.sh start" in c))


class RunAgain(unittest.TestCase):
    """The tool says "run this tool again" after a failed kernel write: the second run must get
    to the kernel write, with the image the first run staged."""
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        (self.root / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * (3000 * 1024))
        self.md5 = ik.md5_file(self.root / "harmony-hub-rootfs.sqfs")

    def hub(self, staged_md5: str, free: str):
        md5, root = staged_md5, self.root

        class Again(LocalHub):
            host = "hub.invalid"

            def run(self, remote, check=True, timeout=600):
                if remote.startswith("md5sum") and "rootfs.sqfs" in remote:
                    self.cmds.append(remote)
                    return f"{md5}  x\n" if md5 else ""
                if remote.startswith("ls /lib/firmware"):
                    self.cmds.append(remote)
                    return "ok\n"
                if f"cat {ik.BACKUP_MARK}" in remote:
                    self.cmds.append(remote)
                    # the real "[ -e hub_daemon ] || cat MARK": nothing while Harmony-NG is back
                    gated = remote.startswith("[ -e /data/harmony/bin/hub_daemon ] ||")
                    return "" if self.daemon_back and gated else self.mark
                if remote.startswith("[ -e /tmp/harmony_kernel_incomplete ] && echo y"):
                    self.cmds.append(remote)
                    return "y\n" if self.incomplete else ""
                if "harmony_kernel_incomplete ] && echo y" in remote:
                    self.cmds.append(remote)
                    return "y\n" if self.prepared else ""
                if remote.startswith("for f in"):   # sizes of stale staged files
                    self.cmds.append(remote)
                    return self.stale_out
                return super().run(remote, check, timeout)

            def pull(self, remote, local):
                self.cmds.append("pull " + remote)
                local.write_bytes(b"")

            def mtd(self, name):
                return "/dev/mtd1"
        h = Again(root, free=free)
        h.mark, h.stale_out, h.daemon_back, h.prepared, h.incomplete = "", "0\n", False, False, False
        return h

    def test_stock_rerun_uses_the_staged_image(self):
        # after a failed kernel write the first run's image takes the room: the second run needs
        # only the scripts' room and takes no second backup (the first one, named by the mark in
        # RAM, is the stock one)
        hub = self.hub(self.md5, free="50")
        bk = self.root / "bk" / "hub.invalid-20261128-120000"
        bk.mkdir(parents=True)
        for p in ik.BACKUP_PARTS:
            (bk / f"{p}.bin").write_bytes(b"")
        hub.mark = bk.name + "\n"
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        inst.rescue_bb = None
        wrote = []
        inst.write_kernel = lambda staged_root="": wrote.append(staged_root)
        inst.restart = lambda: None
        for s in ik.RESCUE_SCRIPTS:
            (self.root / s).write_text("#!/bin/sh\n")
        inst.from_stock()
        self.assertEqual(wrote, [""], "reached the kernel write")
        self.assertNotIn("/cache-import/kernel6/rootfs.sqfs.new", hub.pushed, "the staged image is kept")
        self.assertFalse([c for c in hub.cmds if c.startswith("pull ")], "no second backup")

    def test_a_failed_copy_shows_the_failed_light(self):
        hub = self.hub("", free="5000")
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        inst.rescue_bb = None
        for s in ik.RESCUE_SCRIPTS:
            (self.root / s).write_text("#!/bin/sh\n")

        def push(local, remote):
            # hub_util goes first, before the services stop (ubootng_in_kernel)
            if not remote.endswith("hub_util"):
                raise SystemExit("Error: copy failed")
        hub.push = push
        with self.assertRaises(SystemExit), inst.failed_light():
            inst.from_stock()
        self.assertEqual(hub.leds[-1], ik.LED_FAILED)
        # with the services started again the light is theirs
        inst.start_services()
        hub.leds.clear()
        with self.assertRaises(SystemExit), inst.failed_light():
            raise SystemExit("later")
        self.assertEqual(hub.leds, [])
        # nor after the restart (an update of the root file system only writes no kernel)
        inst.services_down = True
        with self.assertRaises(SystemExit), inst.failed_light():
            inst.restart()
            raise SystemExit("the Hub did not come back")
        self.assertEqual(hub.leds, [])

    def test_stock_run_without_a_complete_backup_backs_up(self):
        # a mark whose backup is not on this PC (deleted, another PC) is no reason to skip it
        hub = self.hub(self.md5, free="5000")
        hub.mark = "hub.invalid-20261128-120000\n"
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        inst.rescue_bb = None
        inst.write_kernel = lambda staged_root="": None
        inst.restart = lambda: None
        for s in ik.RESCUE_SCRIPTS:
            (self.root / s).write_text("#!/bin/sh\n")
        inst.from_stock()
        self.assertEqual(len([c for c in hub.cmds if c.startswith("pull ")]), 6)
        self.assertTrue(any(c.startswith("echo 'hub.invalid-") and ik.BACKUP_MARK in c for c in hub.cmds),
                        "the mark names the new backup")

    def complete(self, name: str) -> pathlib.Path:
        bk = self.root / "bk" / name
        bk.mkdir(parents=True)
        for p in ik.BACKUP_PARTS:
            (bk / f"{p}.bin").write_bytes(b"")
        return bk

    def run_stock(self, hub):
        import contextlib
        import io
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        inst.rescue_bb = None
        inst.write_kernel = lambda staged_root="": None
        inst.restart = lambda: None
        for s in ik.RESCUE_SCRIPTS:
            (self.root / s).write_text("#!/bin/sh\n")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            inst.from_stock()
        return out.getvalue()

    def test_marked_backup_not_reused_once_harmonyng_is_back(self):
        # same boot, the old release deployed again (hub_daemon back): the Hub changed since
        hub = self.hub(self.md5, free="5000")
        hub.mark = self.complete("hub.invalid-20261128-120000").name + "\n"
        hub.daemon_back = True
        self.run_stock(hub)
        self.assertEqual(len([c for c in hub.cmds if c.startswith("pull ")]), 6)

    def test_backup_of_a_prepared_hub_warns_and_names_the_first(self):
        # after a restart (mark gone) a run on a Hub an earlier run stripped: the new backup is not
        # the Hub as it was; the older complete backup is named
        first = self.complete("hub.invalid-20261128-120000")
        hub = self.hub(self.md5, free="5000")   # image staged by the first run
        out = self.run_stock(hub)
        self.assertIn("this backup is not the Hub as it was", out)
        self.assertIn(str(first), out)

    def test_exit_3_names_the_backup_to_keep(self):
        class Flash(FakeHub):
            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                return "rc=3\n" if "flash-image" in remote else ""

            def mtd(self, name):
                return "/dev/mtd1"
        inst = ik.Installer(Flash(), self.root, self.root, None, self.root / "bk")
        inst.backup_dir = self.root / "bk" / "hub.invalid-20261128-120000"
        with self.assertRaises(SystemExit) as ctx:
            inst.write_kernel()
        self.assertIn("hub.invalid-20261128-120000: keep it", str(ctx.exception))

    def test_update_rerun_with_the_image_staged_needs_no_room_for_it(self):
        hub = self.hub(self.md5, free="50")
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        inst.rescue_bb = None
        wrote = []
        inst.write_kernel = lambda staged_root="": wrote.append(staged_root)
        inst.restart = lambda: None
        for s in ik.RESCUE_SCRIPTS:
            (self.root / s).write_text("#!/bin/sh\n")
        inst.update()
        self.assertEqual(wrote, ["/cache/kernel6/rootfs.sqfs"])

    def test_another_staged_image_goes_after_the_checks(self):
        # another run's image is only noted (its room counts); stage() removes it before the push,
        # a refusal removes nothing
        hub = self.hub("0" * 32, free="5000")
        hub.stale_out = "3000\n"
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        inst.prepare_staged("/cache/kernel6")
        self.assertFalse(inst.rootfs_staged)
        self.assertIn("/cache/kernel6/rootfs.sqfs", inst.stale)
        self.assertEqual(inst.stale_kb, 3000)
        self.assertFalse([c for c in hub.cmds if c.startswith("rm ")], hub.cmds)
        for s in ik.RESCUE_SCRIPTS:
            (self.root / s).write_text("#!/bin/sh\n")
        inst.rescue_bb = None
        inst.stage("/cache/kernel6", "/cache/kernel6")
        first = next(c for c in hub.cmds if c.startswith("mkdir -p"))
        self.assertIn("'/cache/kernel6/rootfs.sqfs'", first)
        self.assertIn("'/cache/kernel6/rootfs.sqfs.failed'", first)

    def test_refusal_removes_nothing(self):
        hub = self.hub("0" * 32, free="")
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        with self.assertRaises(SystemExit) as ctx:
            inst.update()
        self.assertIn("Nothing was changed", str(ctx.exception))
        self.assertFalse([c for c in hub.cmds if c.startswith("rm ") or "rm -f" in c], hub.cmds)

    def test_old_layout_usb_mount_of_a_run_before(self):
        # a second run in the same boot finds the data partition mounted at /tmp/k6data
        hub = self.hub("", free="")
        real = hub.run

        def run(remote, check=True, timeout=600):
            if remote == "cat /proc/mounts":
                return "mtd:data /tmp/k6data jffs2 rw 0 0\n"
            return real(remote, check, timeout)
        hub.run = run
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        with self.assertRaises(SystemExit):
            inst.from_old_layout()   # refused for room later, not by a second mount
        self.assertFalse([c for c in hub.cmds if "mount -t jffs2" in c], hub.cmds)

    def test_update_refused_for_room_before_the_stop(self):
        hub = self.hub("", free="100")
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        with self.assertRaises(SystemExit) as ctx:
            inst.update()
        self.assertIn("Nothing was changed", str(ctx.exception))
        self.assertFalse([c for c in hub.cmds if "killall" in c], "services left running")

    def test_busybox_push_failure_is_not_fatal(self):
        hub = self.hub(self.md5, free="5000")
        for s in ik.RESCUE_SCRIPTS:
            (self.root / s).write_text("#!/bin/sh\n")
        (self.root / "busybox").write_bytes(b"B" * 1000)

        def push(local, remote):
            if remote.endswith("busybox.new"):
                raise SystemExit("Error: /cache/kernel6/busybox.new on the Hub does not match the local file")
            hub.pushed.append(remote)
        hub.push = push
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        inst.rescue_bb = self.root / "busybox"
        inst.stage("/cache/kernel6", "/cache/kernel6")
        self.assertTrue(inst.busybox_later)

    def test_old_layout_refusal_starts_the_services_again(self):
        hub = self.hub("", free="100")
        real = hub.run

        def run(remote, check=True, timeout=600):
            if remote == "cat /proc/mounts":
                return "mtd:data /overlay jffs2 rw 0 0\n"
            return real(remote, check, timeout)
        hub.run = run
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        with self.assertRaises(SystemExit):
            inst.from_old_layout()
        stop = next(i for i, c in enumerate(hub.cmds) if "killall" in c)
        self.assertTrue(any("init.sh start" in c for c in hub.cmds[stop:]), hub.cmds)

    def test_room_message_with_an_incomplete_kernel_says_do_not_restart(self):
        hub = self.hub("", free="100")
        hub.incomplete = True
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        with self.assertRaises(SystemExit) as ctx:
            inst.make_room("/data", 3000, "", ik.STOCK_ERA, (), first=ik.STOCK_ERA_BIN)
        self.assertIn("do not restart the Hub", str(ctx.exception))
        self.assertNotIn("the kernel was not touched", str(ctx.exception))

    def test_stale_busybox_counts_half(self):
        # the real size command on files: a cut busybox.new frees about half its size (compressed)
        import os
        import subprocess
        d = self.root / "k6"
        d.mkdir()
        (d / "rootfs.sqfs.failed").write_bytes(b"R" * 1000 * 1024)
        (d / "busybox.new").write_bytes(b"B" * 1000 * 1024)

        class Sh(FakeHub):
            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                if remote.startswith("for f in"):
                    return subprocess.run(["sh", "-c", remote], capture_output=True, text=True, check=False,
                                          env=dict(os.environ)).stdout
                return ""
        inst = ik.Installer(Sh(), self.root, self.root, None, self.root / "bk")
        inst.prepare_staged(str(d))
        self.assertEqual(inst.stale_kb, 1500)

    def test_room_message_says_what_was_removed(self):
        hub = self.hub("", free="100")
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        with self.assertRaises(SystemExit) as ctx:
            inst.make_room("/data", 3000, "", ik.STOCK_ERA, (), first=ik.STOCK_ERA_BIN)
        self.assertIn("removed already", str(ctx.exception))


class KernelPackages(unittest.TestCase):
    """An update puts the kernel module packages of the new build that the Hub uses beside the
    root file system (docs/KERNEL_PACKAGES.md): a Hub with its data on a USB stick needs the
    usb-storage package at the next boot."""
    BUILD = "5d939b7ffad8d448"

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        (self.root / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * 4096)
        (self.root / "kpkg").mkdir()
        for name in ("usb-storage", "usb-wifi"):
            self.package(name, f"name={name}\nbuild={self.BUILD}\nkernel=6.18\nplatform=v4\n")

    def package(self, name: str, info: str) -> pathlib.Path:
        import io
        import tarfile
        p = self.root / "kpkg" / f"{name}.tar.gz"
        with tarfile.open(p, "w:gz") as tar:
            for member, data in (("PACKAGE", info.encode()), ("modules/x.ko", b"k" * 20000)):
                ti = tarfile.TarInfo(member)
                ti.size = len(data)
                tar.addfile(ti, io.BytesIO(data))
        return p

    def hub(self, wanted: str, installed_sha: str = "", fail_push: bool = False):
        class Pkg(FakeHub):
            def __init__(self):
                super().__init__()
                self.cmds, self.pushed = [], []

            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                if remote == ik.KPKG_WANTED_CMD:
                    return wanted
                if remote.startswith("cat '/cache/kernel6/pkg/"):
                    return installed_sha
                return ""

            def push(self, local, remote):
                if fail_push:
                    raise SystemExit(f"Error: copying to {remote}: no space")
                self.pushed.append(remote)
        return Pkg()

    def installer(self, hub):
        inst = ik.Installer(hub, self.root, self.root, None, self.root / "bk")
        inst.start_services = lambda: hub.cmds.append("start")
        return inst

    def test_only_the_packages_the_hub_uses(self):
        hub = self.hub("usb-storage\n")
        inst = self.installer(hub)
        kb = inst.plan_packages()
        self.assertEqual([n for n, _, _ in inst.kpkg_plan], ["usb-storage"])
        size = (self.root / "kpkg" / "usb-storage.tar.gz").stat().st_size
        self.assertEqual(kb, size * 5 // 4 // 1024 + 32)
        inst.push_packages()
        self.assertEqual(hub.pushed, ["/tmp/kpkg-usb-storage.tar.gz"])
        unpack = next(c for c in hub.cmds if "tar -xzf" in c)
        self.assertIn(f"'/cache/kernel6/pkg/{self.BUILD}/.usb-storage.new'", unpack)
        self.assertIn(f"mv '/cache/kernel6/pkg/{self.BUILD}/.usb-storage.new' '/cache/kernel6/pkg/{self.BUILD}/usb-storage'", unpack)
        self.assertTrue(any("rootfs.sqfs.kpkg" in c for c in hub.cmds), hub.cmds)

    def test_kpkg_wanted_cmd_skips_unused_usb_storage(self):
        import subprocess
        box = self.root / "wanted_box"
        (box / "usr/lib/kernel6").mkdir(parents=True)
        (box / "cache/kernel6/pkg" / self.BUILD / "usb-storage").mkdir(parents=True)
        (box / "cache/kernel6/pkg" / self.BUILD / "usb-wifi").mkdir(parents=True)
        (box / "data/harmony").mkdir(parents=True)
        (box / "usr/lib/kernel6/kpkg.build").write_text(self.BUILD + "\n")
        (box / "cache/kernel6/pkg" / self.BUILD / "usb-storage/PACKAGE").write_text("name=usb-storage\n")
        (box / "cache/kernel6/pkg" / self.BUILD / "usb-wifi/PACKAGE").write_text("name=usb-wifi\n")
        cmd = (ik.KPKG_WANTED_CMD
               .replace("/usr/lib/kernel6/", f"{box}/usr/lib/kernel6/")
               .replace("/cache/kernel6/", f"{box}/cache/kernel6/")
               .replace("/data/harmony/", f"{box}/data/harmony/"))
        out = subprocess.check_output(["sh", "-c", cmd], text=True).splitlines()
        self.assertEqual(sorted(set(out)), ["usb-wifi"])
        (box / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
        out = subprocess.check_output(["sh", "-c", cmd], text=True).splitlines()
        self.assertEqual(sorted(set(out)), ["usb-storage", "usb-wifi"])

    def sandbox_hub(self, mv: str = ""):
        """A hub whose commands run in self.root/hub; mv: a shell function in place of mv"""
        import shutil
        import subprocess
        box = self.root / "hub"
        (box / "tmp").mkdir(parents=True)
        (box / "cache/kernel6").mkdir(parents=True)
        hub = self.hub("usb-storage\n")

        def run(remote, check=True, timeout=600):
            if remote == ik.KPKG_WANTED_CMD:
                return "usb-storage\n"
            cmd = remote.replace("/cache/", f"{box}/cache/").replace("/tmp/kpkg-", f"{box}/tmp/kpkg-")
            res = subprocess.run(["sh", "-c", mv + cmd], capture_output=True, text=True)
            if check and res.returncode:
                raise SystemExit(f"Error: {res.stderr}")
            return res.stdout
        hub.run = run
        hub.push = lambda local, remote: shutil.copy(local, f"{box}{remote}")
        return hub, box / "cache/kernel6"

    def test_replaced_package_stays_until_the_new_one_is_there(self):
        # the second rename fails: the installed package is back in its place
        for mv, kept in (("", False), ('mv() { case "$1" in *.new) return 1 ;; esac; command mv "$@"; }; ', True)):
            with self.subTest(kept=kept):
                hub, k6 = self.sandbox_hub(mv)
                d = k6 / "pkg" / self.BUILD
                (d / "usb-storage").mkdir(parents=True)
                (d / "usb-storage" / "installed").write_text("before\n")
                inst = self.installer(hub)
                inst.plan_packages()
                if kept:
                    with self.assertRaises(SystemExit):
                        inst.push_packages()
                else:
                    inst.push_packages()
                self.assertEqual((d / "usb-storage" / "installed").exists(), kept)
                self.assertEqual((d / "usb-storage" / "PACKAGE").exists(), not kept)
                self.assertEqual([p.name for p in d.iterdir()], ["usb-storage"], "no .new or .old left")
                self.assertEqual(list((self.root / "hub/tmp").iterdir()), [])
                import shutil
                shutil.rmtree(self.root / "hub")

    def test_staged_root_is_tagged_with_its_kernel(self):
        """init writes the staged root only under the kernel whose uImage data CRC (header bytes
        24-27) is in rootfs.sqfs.kernel"""
        import struct
        hub, k6 = self.sandbox_hub()
        inst = self.installer(hub)
        hdr = struct.pack(">I", 0x27051956) + b"\0" * 20 + bytes.fromhex("12ab007f") + b"\0" * 36
        inst.flash.write_bytes(hdr + b"K" * 100)
        inst.scripts = self.root / "scripts"
        inst.scripts.mkdir(exist_ok=True)
        for name in ik.RESCUE_SCRIPTS:
            (inst.scripts / name).write_text("#")
        inst.rescue_bb = None
        box = k6.parent.parent
        copy = hub.push
        hub.push = lambda local, remote: (pathlib.Path(f"{box}{remote}").write_bytes(local)
                                          if isinstance(local, bytes) else copy(local, remote))
        with contextlib.redirect_stdout(io.StringIO()):
            inst.stage("/cache/kernel6", "/cache")
        self.assertEqual((k6 / "rootfs.sqfs.kernel").read_text(), "12ab007f\n")
        self.assertEqual((k6 / "rootfs.sqfs").read_bytes(), inst.rootfs.read_bytes())
        self.assertEqual(ik.kernel_tag(inst.flash), "12ab007f")
        inst.flash.write_bytes(b"K" * 100)
        self.assertEqual(ik.kernel_tag(inst.flash), "", "no uImage: no tag")

    def test_an_image_staged_by_an_earlier_run_is_marked(self):
        # that run may have stopped before the mark: kpkg-sync would look for the release again
        hub, k6 = self.sandbox_hub()
        inst = self.installer(hub)
        inst.rootfs_staged = True
        inst.plan_packages()
        inst.push_packages()
        self.assertFalse((k6 / "rootfs.sqfs.kpkg").exists(), "no staged image: the root partition holds it")
        (k6 / "rootfs.sqfs").write_bytes(inst.rootfs.read_bytes())
        inst.push_packages()
        self.assertEqual((k6 / "rootfs.sqfs.kpkg").read_text().strip(), ik.md5_file(inst.rootfs))

    def refused(self, wanted: str) -> str:
        hub = self.hub(wanted)
        with self.assertRaises(SystemExit) as cm:
            self.installer(hub).plan_packages()
        self.assertIn("Nothing was changed", str(cm.exception.code))
        self.assertEqual(hub.pushed, [])
        return str(cm.exception.code)

    def test_a_build_whose_root_has_the_drivers(self):
        # kpkg/index does not name the package: its root file system has the drivers
        (self.root / "kpkg" / "usb-storage.tar.gz").unlink()
        (self.root / "kpkg" / "index").write_text("usb-wifi kernel/b.ko\n")
        hub = self.hub("usb-storage\n")
        inst = self.installer(hub)
        self.assertEqual(inst.plan_packages(), 0)
        inst.push_packages()
        self.assertEqual(hub.pushed, [])

    def test_images_copied_without_their_packages_refused(self):
        # no kpkg/ beside the images: also when the Hub runs a system from before the packages,
        # which has no kpkg.build (KPKG_WANTED_CMD names the stick's package there too)
        import shutil
        shutil.rmtree(self.root / "kpkg")
        self.assertIn("not known", self.refused("usb-storage\n"))
        self.assertNotIn("kpkg.build ]", ik.KPKG_WANTED_CMD.split(";")[0])
        # nothing used: nothing to ask for; --force: on the user's word
        self.assertEqual(self.installer(self.hub("")).plan_packages(), 0)
        inst = self.installer(self.hub("usb-storage\n"))
        inst.force = True
        self.assertEqual(inst.plan_packages(), 0)

    def test_a_partial_copy_refused(self):
        # kpkg/ is there, the package the Hub uses is not; with and without the index
        (self.root / "kpkg" / "usb-storage.tar.gz").unlink()
        self.refused("usb-storage\nusb-wifi\n")
        (self.root / "kpkg" / "index").write_text("usb-storage kernel/a.ko\nusb-wifi kernel/b.ko\n")
        self.assertIn("lacks usb-storage.tar.gz", self.refused("usb-storage\nusb-wifi\n"))

    def test_packages_of_another_build_refused(self):
        (self.root / "kbuild-id").write_text("0123456789abcdef\n")
        self.assertIn("another kernel build", self.refused("usb-wifi\n"))
        (self.root / "kbuild-id").write_text(self.BUILD + "\n")
        self.assertGreater(self.installer(self.hub("usb-wifi\n")).plan_packages(), 0)
        self.package("usb-storage", "name=usb-storage\nbuild=0123456789abcdef\n")
        (self.root / "kbuild-id").unlink()
        self.assertIn("another kernel build", self.refused("usb-storage\nusb-wifi\n"))

    def test_update_counts_and_pushes_them(self):
        """update() itself: the packages count in the room check before the services stop, and are
        on the Hub before the kernel is written"""
        hub = self.hub("usb-storage\n")
        inst = self.installer(hub)
        inst.rescue_bb = None
        order = []
        inst.same_as_hub = lambda: (False, False)
        inst.prepare_staged = lambda d: None
        inst.stop_services = lambda: order.append("stop")
        inst.stage = lambda *a: order.append("stage")
        inst.firmware_from_stock_root = lambda d: 0
        inst.write_kernel = lambda staged_root="": order.append("kernel")
        inst.restart = lambda: order.append("restart")
        push = hub.push
        hub.push = lambda local, remote: (push(local, remote), order.append("package"))
        root_kb = 4096 // 1024 + 128
        inst.room_kb = lambda d: root_kb
        with self.assertRaises(SystemExit) as cm:
            inst.update()
        self.assertIn("Nothing was changed", str(cm.exception.code))
        self.assertEqual(order, [])
        inst.room_kb = lambda d: root_kb + 200
        inst.update()
        self.assertEqual(order, ["stop", "stage", "package", "kernel", "restart"])

    def test_installed_copy_kept(self):
        sha = ik.sha256_file(self.root / "kpkg" / "usb-wifi.tar.gz")
        hub = self.hub("usb-wifi\n", installed_sha=sha + "\n")
        inst = self.installer(hub)
        inst.plan_packages()
        inst.push_packages()
        self.assertEqual(hub.pushed, [])

    def test_a_package_of_another_name_refused(self):
        self.package("usb-wifi", f"name=usb-storage\nbuild={self.BUILD}\n")
        with self.assertRaises(SystemExit) as cm:
            self.installer(self.hub("usb-wifi\n")).plan_packages()
        self.assertIn("Nothing was changed", str(cm.exception.code))

    def test_usb_storage_failure_on_a_stick_hub_removes_the_staged_root(self):
        hub = self.hub("usb-storage\n", fail_push=True)
        inst = self.installer(hub)
        inst.plan_packages()
        with self.assertRaises(SystemExit) as cm:
            inst.push_packages()
        self.assertIn("kernel not written", str(cm.exception.code))
        self.assertIn("rm -f /cache/kernel6/rootfs.sqfs; true", hub.cmds)
        self.assertIn("start", hub.cmds)

    def test_any_package_failure_writes_nothing(self):
        # the adapter's package too: the new system would lose the USB Wi-Fi the Hub has now
        hub = self.hub("usb-wifi\n", fail_push=True)
        inst = self.installer(hub)
        inst.plan_packages()
        with self.assertRaises(SystemExit) as cm:
            inst.push_packages()
        self.assertIn("kernel not written", str(cm.exception.code))
        self.assertIn("rm -f /cache/kernel6/rootfs.sqfs; true", hub.cmds)

    def test_wanted_command_on_the_hub_shell(self):
        import subprocess
        sandbox = self.root / "hub"
        build = sandbox / "usr/lib/kernel6"
        build.mkdir(parents=True)
        (build / "kpkg.build").write_text(self.BUILD + "\n")
        d = sandbox / "cache/kernel6/pkg" / self.BUILD / "usb-wifi"
        d.mkdir(parents=True)
        (d / "PACKAGE").write_text("name=usb-wifi\nbuild=x\n")
        (sandbox / "cache/kernel6/usb-storage").write_text("/dev/sda1\n")
        (sandbox / "data/harmony").mkdir(parents=True)
        (sandbox / "data/harmony/ethernet.conf").write_text('USB_WIFI_ADAPTER="1"\r\n')
        (sandbox / "cache/kernel6/kpkg-wanted").write_text("usb-storage\n")
        cmd = ik.KPKG_WANTED_CMD
        for prefix in ("/usr/", "/cache/", "/data/"):
            cmd = cmd.replace(prefix, f"{sandbox}{prefix}")
        out = subprocess.run(["sh", "-c", cmd], capture_output=True, text=True, check=True).stdout.split()
        self.assertEqual(sorted(set(out)), ["usb-storage", "usb-wifi"])
        (build / "kpkg.build").unlink()   # a system with every driver: the adapter switch counts
        (sandbox / "cache/kernel6/kpkg-wanted").unlink()
        (sandbox / "cache/kernel6/usb-storage").unlink()
        out = subprocess.run(["sh", "-c", cmd], capture_output=True, text=True, check=True).stdout.split()
        self.assertEqual(out, ["usb-wifi"])


class UpdateDuringOta(unittest.TestCase):
    def test_refused_while_an_update_runs(self):
        class Busy(FakeHub):
            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                return "1\n" if "pdate.sh apply" in remote else ""
        hub = Busy()
        with tempfile.TemporaryDirectory() as d:
            (pathlib.Path(d) / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * 1024)
            inst = ik.Installer(hub, pathlib.Path(d), pathlib.Path(d), None, pathlib.Path(d))
            with self.assertRaises(SystemExit) as ctx:
                inst.refuse_during_update()
        self.assertIn("an update or a restart runs", str(ctx.exception))
        self.assertFalse([c for c in hub.cmds if "killall" in c], hub.cmds)


class RollbackWait(unittest.TestCase):
    def test_poll_reads_the_process_with_builtins(self):
        # the real command under sh: a running process is "run", a gone one "gone", a pid of
        # another boot "gone"
        import subprocess
        with tempfile.TemporaryDirectory() as d:
            log = pathlib.Path(d) / "log"
            log.write_text("restore: kernels 1, root 2, data + cache 3 bytes: valid\nrestore: writing root\n")
            p = subprocess.Popen(["sleep", "30"])
            try:
                boot = pathlib.Path("/proc/sys/kernel/random/boot_id").read_text().strip()

                def run(pid, b):
                    return subprocess.run(["sh", "-c", rk.poll_cmd(str(pid), b, str(log))],
                                          capture_output=True, text=True, check=False).stdout
                out = run(p.pid, boot)
                self.assertIn("state=run", out)
                self.assertEqual(rk.restore_state(out)[0], "writing")
                self.assertIn("state=gone", run(p.pid, "another-boot"))
                self.assertIn("state=run", run(p.pid, ""), "no boot id read: the pid alone")
            finally:
                p.kill()
                p.wait()
            out = run(p.pid, boot)
            self.assertIn("state=gone", out)
            # gone during the write: not "still writing" for ever, and not "did not happen"
            self.assertEqual(rk.restore_state(out), ("stopped", "restore: writing root"))
            # the log is read with builtins: the same answer with no grep or tail in PATH
            import os
            noext = subprocess.run(["/bin/sh", "-c", rk.poll_cmd(str(p.pid), boot, str(log))], capture_output=True,
                                   text=True, check=False, env={**os.environ, "PATH": "/nonexistent"}).stdout
            self.assertIn("wrote=1", noext)
            self.assertIn("last=restore: writing root", noext)
            log.write_text("restore: writing the kernels\nrestore: kernels: verify failed at block 3\n"
                           "restore: writing root\nrestore: written, restarting\n")
            self.assertIn("err=restore: kernels: verify failed at block 3", run(p.pid, boot))
            log.unlink()
            self.assertIn("nolog=1", run(p.pid, boot))

    def test_states(self):
        self.assertEqual(rk.restore_state("state=gone\nrel=2.6.31-g89d565c\nwrote=\nlast=\n")[0], "done")
        self.assertEqual(rk.restore_state("state=gone\nrel=6.18.65-harmony\nwrote=3\n"
                                          "last=restore: written, restarting\n")[0], "restarting")
        # written and hub_util still there (reboot() blocked): restarting, not "still writing"
        self.assertEqual(rk.restore_state("state=run\nrel=6.18.65-harmony\nwrote=3\n"
                                          "last=restore: written, restarting\n")[0], "restarting")
        # a part failed and hub_util still ended "written": the failure wins (run again, do not unplug)
        self.assertEqual(rk.restore_state("state=gone\nrel=6.18.65-harmony\nwrote=3\nlast=restore: written, "
                                          "restarting\nerr=restore: kernels: verify failed at block 3\n"),
                         ("stopped", "restore: kernels: verify failed at block 3"))
        # the Hub restarted into 6.18: the log is gone
        self.assertEqual(rk.restore_state("state=gone\nrel=6.18.65-harmony\nnolog=1\n")[0], "no_log")
        self.assertEqual(rk.restore_state("state=gone\nrel=6.18.65-harmony\nwrote=0\n"
                                          "last=restore: nothing written\n")[0], "not_started")
        self.assertEqual(rk.restore_state(""), ("", ""), "no answer: ask again")

    def test_wait_ends_when_the_process_died_during_the_write(self):
        class Hub:
            def __init__(self):
                self.outs = ["state=run\nrel=6.18.65-harmony\nwrote=1\nlast=restore: writing root\n",
                             "state=gone\nrel=6.18.65-harmony\nwrote=2\nlast=restore: writing data + cache\n"]

            def reachable(self):
                return True

            def run(self, remote, check=True, timeout=600):
                return self.outs.pop(0)
        t = [0.0]

        def sleep(sec):
            t[0] += sec
        with self.assertRaises(SystemExit) as ctx:
            rk.wait_restore(Hub(), "123", "b", sleep=sleep, now=lambda: t[0])
        self.assertIn("ended during the write", str(ctx.exception))
        self.assertIn("Do not restart", str(ctx.exception))
        self.assertIn("serial console", str(ctx.exception))
        # U-Boot-NG stayed: USB recovery, no serial console
        with self.assertRaises(SystemExit) as ctx:
            rk.wait_restore(Hub(), "123", "b", sleep=sleep, now=lambda: t[0], ubootng=True)
        self.assertIn("U-Boot-NG starts fastboot", str(ctx.exception))
        self.assertNotIn("serial console", str(ctx.exception))

    def test_restarting_then_unreachable_is_no_power_cycle_advice(self):
        # one "written, restarting" answer, then the Hub boots the stock firmware without SSH here
        class Hub:
            def __init__(self):
                self.n = 0

            def reachable(self):
                self.n += 1
                return self.n == 1

            def run(self, remote, check=True, timeout=600):
                return "state=gone\nrel=6.18.65-harmony\nwrote=3\nlast=restore: written, restarting\n"
        t = [0.0]

        def sleep(sec):
            t[0] += sec
        import contextlib
        import io
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rk.wait_restore(Hub(), "123", "b", sleep=sleep, now=lambda: t[0])
        self.assertIn("does not answer over SSH", out.getvalue())

    def test_restarting_does_not_wait_for_ever(self):
        class Hub:
            def reachable(self):
                return True

            def run(self, remote, check=True, timeout=600):
                return "state=gone\nrel=6.18.65-harmony\nwrote=3\nlast=restore: written, restarting\n"
        t = [0.0]

        def sleep(sec):
            t[0] += sec
        with self.assertRaises(SystemExit) as ctx:   # ends at the limit
            rk.wait_restore(Hub(), "123", "b", sleep=sleep, now=lambda: t[0])
        self.assertLess(t[0], 60 + 600 + 20)
        self.assertIn("did not restart", str(ctx.exception))

    def test_restart_on_a_stick_system_is_no_failed_restore(self):
        """U-Boot-NG boots a stick's default system first: the stock firmware is in the flash"""
        class Hub:
            cmdline = "console=ttyATH0,115200 harmony.usb=main\n"

            def reachable(self):
                return True

            def run(self, remote, check=True, timeout=600):
                return self.cmdline if remote == "cat /proc/cmdline" else "state=gone\nrel=6.18.65-harmony\nnolog=1\n"
        with self.assertRaises(SystemExit) as ctx:
            rk.wait_restore(Hub(), "123", "b", sleep=lambda _s: None, now=lambda: 0.0, ubootng=True)
        self.assertIn("firmware is written", str(ctx.exception))
        self.assertIn("Unplug the stick", str(ctx.exception))
        Hub.cmdline = "console=ttyATH0,115200\n"
        with self.assertRaisesRegex(SystemExit, "did not finish"):
            rk.wait_restore(Hub(), "123", "b", sleep=lambda _s: None, now=lambda: 0.0, ubootng=True)

    def test_alt_hub_answers_stock_after_usb_reboot(self):
        import contextlib
        import io
        n = [0]

        class UsbHub:
            host = "192.168.7.1"

            def reachable(self):
                return n[0] == 0

            def run(self, remote, check=True, timeout=600):
                n[0] += 1
                return "state=run\nrel=6.18.65-harmony\nwrote=1\nlast=restore: writing root\n"

        class WifiHub:
            host = "10.234.234.96"

            def reachable(self):
                return n[0] > 0

            def run(self, remote, check=True, timeout=600):
                return "state=gone\nrel=2.6.31-g89d565c\nnolog=1\n"

        t = [0.0]

        def sleep(sec):
            t[0] += sec

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rk.wait_restore(UsbHub(), "123", "b", sleep=sleep, now=lambda: t[0], alt_hubs=[WifiHub()])
        self.assertIn("2.6.31-g89d565c (at 10.234.234.96)", out.getvalue())

    def test_hub_ips_filters_self_and_loopback(self):
        class Hub:
            host = "192.168.7.1"

            def run(self, remote, check=False, timeout=600):
                return "127.0.0.1\n192.168.7.1\n10.234.234.96\n10.234.234.96\n"

        self.assertEqual(rk.hub_ips(Hub()), ["10.234.234.96"])


class DatacacheImage(unittest.TestCase):
    def test_backup_and_factory_fresh(self):
        with tempfile.TemporaryDirectory() as d:
            bk = pathlib.Path(d)
            with self.assertRaises(SystemExit):
                rk.datacache_image(bk, False)
            self.assertEqual(rk.datacache_image(bk, True), b"\xff" * 0xA00000)
            (bk / "data.bin").write_bytes(b"D" * 0x500000)
            (bk / "cache.bin").write_bytes(b"C" * 0x500000)
            img = rk.datacache_image(bk, False)
            self.assertEqual(img[:1] + img[-1:], b"DC")
            (bk / "cache.bin").write_bytes(b"C")
            with self.assertRaises(SystemExit):
                rk.datacache_image(bk, False)


class StageImages(unittest.TestCase):
    def _run_stage(self, tmp_free_kb, data_free_kb):
        class Hub:
            def __init__(self):
                self.pushed = []
                self.cmds = []

            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                if "df -k '/tmp'" in remote:
                    return f"{tmp_free_kb}\n"
                if "df -k '/data'" in remote:
                    return f"{data_free_kb}\n"
                return ""

            def push(self, local, remote):
                self.pushed.append(remote)

        hub = Hub()
        with tempfile.TemporaryDirectory() as d:
            hu = pathlib.Path(d) / "hub_util"
            hu.write_bytes(b"U" * 200_000)
            imgs = rk.stage_images(hub, hu, b"K" * 3_000_000, b"R" * 3_500_000, b"D" * 10_485_760)
        return imgs, hub.pushed, hub.cmds

    def test_large_tmp_stages_all_in_tmp(self):
        imgs, pushed, _ = self._run_stage(30000, 8000)
        self.assertEqual(imgs, "/tmp/rb/kernels.bin /tmp/rb/root.bin /tmp/rb/datacache.bin")
        self.assertEqual(pushed, [
            "/tmp/rb/datacache.bin", "/tmp/rb/hub_util", "/tmp/rb/kernels.bin", "/tmp/rb/root.bin"
        ])

    def test_small_tmp_32mb_hub_stages_kernels_and_root_on_data(self):
        imgs, pushed, cmds = self._run_stage(13964, 8000)
        self.assertEqual(imgs, "/data/rb/kernels.bin /data/rb/root.bin /tmp/rb/datacache.bin")
        self.assertTrue(any("mkdir -p /data/rb" in c for c in cmds))
        self.assertEqual(pushed, [
            "/tmp/rb/datacache.bin", "/tmp/rb/hub_util", "/data/rb/kernels.bin", "/data/rb/root.bin"
        ])

    def test_small_tmp_and_full_data_raises(self):
        with self.assertRaises(SystemExit):
            self._run_stage(13964, 1000)

    def test_tmp_too_small_for_datacache_deletes_nothing(self):
        # datacache.bin always goes to RAM: with /tmp below hub_util + datacache.bin no room on
        # /data helps, so nothing is deleted, also when /data has room for kernels + root
        for data_free in (1000, 8000):
            cmds = []

            class Hub:
                def run(self, remote, check=True, timeout=600):
                    cmds.append(remote)
                    if "df -k '/tmp'" in remote:
                        return "9000\n"
                    if "df -k '/data'" in remote:
                        return f"{data_free}\n"
                    return ""

                def push(self, local, remote):
                    cmds.append(f"push {remote}")

            with tempfile.TemporaryDirectory() as d:
                hu = pathlib.Path(d) / "hub_util"
                hu.write_bytes(b"U" * 200_000)
                with self.assertRaises(SystemExit) as cm:
                    rk.stage_images(Hub(), hu, b"K" * 3_000_000, b"R" * 3_500_000, b"D" * 10_485_760, [])
            self.assertIn("hub_util + datacache.bin", str(cm.exception))
            self.assertFalse([c for c in cmds if "rm -rf" in c or c.startswith("push")], cmds)

    def test_rescue_files_are_never_deleted(self):
        # the fallback boot's BusyBox and the kernel module packages stay, also when nothing fits
        for p in rk.REDEPLOYABLE:
            self.assertFalse(p.startswith("/cache/kernel6"), p)

    def test_small_tmp_frees_redeployable_on_data(self):
        # neither layout fits as it is (/tmp too small even for kernels.bin): files go one at a
        # time, least needed first, until kernels + root fit on /data
        class Hub:
            def __init__(self):
                self.pushed = []
                self.data_free = 4080

            def run(self, remote, check=True, timeout=600):
                if "df -k '/tmp'" in remote:
                    return "12000\n"
                if "df -k '/data'" in remote:
                    return f"{self.data_free}\n"
                if "rm -rf '/data/harmony/www'" in remote:
                    self.data_free += 3000
                return ""

            def push(self, local, remote):
                self.pushed.append(remote)

        hub = Hub()
        with tempfile.TemporaryDirectory() as d:
            hu = pathlib.Path(d) / "hub_util"
            hu.write_bytes(b"U" * 200_000)
            deleted = []
            imgs = rk.stage_images(hub, hu, b"K" * 3_000_000, b"R" * 3_500_000, b"D" * 10_485_760, deleted)
        self.assertEqual(imgs, "/data/rb/kernels.bin /data/rb/root.bin /tmp/rb/datacache.bin")
        self.assertEqual(deleted, ["/data/harmony/crashlogs", "/data/harmony/www"])
        self.assertIn("/data/harmony/www", rk.abort_message(deleted))

    def test_small_tmp_splits_kernels_to_tmp_before_deleting_anything(self):
        imgs, pushed, cmds = self._run_stage(13944, 4920)
        self.assertFalse([c for c in cmds if "rm -rf" in c], cmds)
        self.assertEqual(imgs, "/tmp/rb/kernels.bin /data/rb/root.bin /tmp/rb/datacache.bin")
        self.assertEqual(pushed, [
            "/tmp/rb/datacache.bin", "/tmp/rb/hub_util", "/tmp/rb/kernels.bin", "/data/rb/root.bin"
        ])


class AbortMessage(unittest.TestCase):
    def test_says_services_are_stopped(self):
        msg = rk.abort_message([])
        self.assertIn("services are stopped", msg)
        self.assertNotIn("Removed", msg)


class RollbackAbort(unittest.TestCase):
    def test_timeout_while_staging_cleans_up_and_says_services_are_stopped(self):
        # a copy that hangs (subprocess.TimeoutExpired) takes the same abort path as an error
        import contextlib
        import io
        import subprocess
        from unittest import mock

        cmds = []

        class StubHub:
            def __init__(self, host, key):
                self.host, self.key = host, key

            def run(self, remote, check=True, timeout=600):
                cmds.append(remote)
                return "6.18.0-harmony\n" if remote == "uname -r" else ""

        def hang(*_a, **_k):
            raise subprocess.TimeoutExpired("ssh", 900)

        with tempfile.TemporaryDirectory() as d:
            bk = pathlib.Path(d)
            (bk / "kernel.bin").write_bytes(b"k")
            (bk / "kernel2.bin").write_bytes(b"k")
            (bk / "root.bin").write_bytes(b"hsqs" + b"r" * 16)
            hu = bk / "hub_util"
            hu.write_bytes(b"u")
            err = io.StringIO()
            with mock.patch.object(rk, "Hub", StubHub), \
                 mock.patch.object(rk, "find_key", return_value=None), \
                 mock.patch.object(rk.backup_location, "find", return_value=bk), \
                 mock.patch.object(rk, "stage_images", hang), \
                 mock.patch.object(sys, "argv", ["rollback_kernel6.py", "10.0.0.1", str(bk), "--hub-util", str(hu),
                                                 "--factory-fresh", "--yes"]), \
                 contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
                with self.assertRaises(subprocess.TimeoutExpired):
                    rk.main()
        self.assertIn("rm -rf /tmp/rb /data/rb", cmds[-1])
        self.assertIn("services are stopped", err.getvalue())

    def test_rollback_on_a_stick_system_stops_nothing(self):
        import contextlib
        import io
        from unittest import mock
        cmds = []

        class StickHub:
            def __init__(self, host, key):
                self.host, self.key = host, key

            def run(self, remote, check=True, timeout=600):
                cmds.append(remote)
                return {"uname -r": "6.18.0-harmony\n", "cat /proc/cmdline": "harmony.usb=main\n"}.get(remote, "")

        with tempfile.TemporaryDirectory() as d:
            bk = pathlib.Path(d)
            for name, data in (("kernel.bin", b"k"), ("kernel2.bin", b"k"), ("root.bin", b"hsqs" + b"r" * 16), ("hub_util", b"u")):
                (bk / name).write_bytes(data)
            with mock.patch.object(rk, "Hub", StickHub), \
                 mock.patch.object(rk, "find_key", return_value=None), \
                 mock.patch.object(rk.backup_location, "find", return_value=bk), \
                 mock.patch.object(sys, "argv", ["rollback_kernel6.py", "10.0.0.1", str(bk), "--hub-util",
                                                 str(bk / "hub_util"), "--factory-fresh", "--yes"]), \
                 contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaisesRegex(SystemExit, "Unplug the stick"):
                    rk.main()
        self.assertEqual(cmds, ["uname -r", "cat /proc/cmdline"])


class UncutPart(unittest.TestCase):
    """From the stop of the Hub's services to its return on the new system, nothing stops the tool
    (tools/uncut.py): tools/install_hub.py and the installer app wait for that part to end"""

    def run_main(self, update) -> list[str]:
        import contextlib
        import io
        from unittest import mock

        class StubHub:
            def __init__(self, host, key):
                self.host, self.key = host, key

            def reachable(self):
                return True

            def run(self, remote, check=True, timeout=600):
                return {"uname -r": "6.18.65-harmony", "cat /proc/mtd": NEW_MTD}.get(remote, "")

            def led(self, value):
                pass

        with tempfile.TemporaryDirectory() as d:
            files = pathlib.Path(d)
            (files / "static").mkdir()
            for name in ("harmony-hub-flash.uImage", "harmony-hub-rootfs.sqfs", "static/hub_util", *ik.RESCUE_SCRIPTS):
                (files / name).write_bytes(b"x")
            out = io.StringIO()
            with mock.patch.object(ik, "Hub", StubHub), mock.patch.object(ik.Installer, "update", update), \
                    mock.patch.object(ik.Installer, "wait_back", lambda s: print("BACK")), \
                    mock.patch.object(ik.Installer, "push_rescue_busybox", lambda s: print("RESCUE")), \
                    mock.patch.object(sys, "argv", ["install_kernel6.py", "10.0.0.1", "--files", str(files), "--yes",
                                                    "--no-deploy"]), \
                    contextlib.redirect_stdout(out):
                ik.main()
        return [ln.split(":")[0] if ln.startswith(ik.uncut.START[:3]) else ln for ln in out.getvalue().splitlines()]

    def test_from_the_stop_of_the_services_to_the_hub_back(self):
        def update(inst, confirm=None):
            inst.stop_services()
            print("WRITING")
            return True
        lines = self.run_main(update)
        start = ik.uncut.START.split(":")[0]
        self.assertEqual([ln for ln in lines if ln in (start, "WRITING", "BACK", "RESCUE", ik.uncut.END)],
                         [start, "WRITING", "BACK", "RESCUE", ik.uncut.END])

    def test_nothing_uncut_when_nothing_is_written(self):
        self.assertNotIn(ik.uncut.END, self.run_main(lambda inst, confirm=None: False))


class ConfirmPrompt(unittest.TestCase):
    def _run_main(self, mode_mtd, uname, answer, extra_args=(), cmdline=""):
        import contextlib
        import io
        from unittest import mock

        class Sentinel(Exception):
            pass

        class StubHub:
            def __init__(self, host, key):
                self.host, self.key = host, key

            def reachable(self):
                return True

            def run(self, remote, check=True, timeout=600):
                if remote == "uname -r":
                    return uname
                if remote == "cat /proc/mtd":
                    return mode_mtd
                if remote == "cat /proc/cmdline":
                    return cmdline
                return ""

        with tempfile.TemporaryDirectory() as d:
            files = pathlib.Path(d)
            (files / "static").mkdir()
            for name in ("harmony-hub-flash.uImage", "harmony-hub-rootfs.sqfs", "static/hub_util", *ik.RESCUE_SCRIPTS):
                (files / name).write_bytes(b"x")
            def fake_update(self, confirm=None):
                if confirm is not None:
                    confirm()
                raise Sentinel()

            out = io.StringIO()
            with mock.patch.object(ik, "Hub", StubHub), \
                 mock.patch.object(ik.Installer, "from_stock", side_effect=Sentinel), \
                 mock.patch.object(ik.Installer, "from_old_layout", side_effect=Sentinel), \
                 mock.patch.object(ik.Installer, "update", fake_update), \
                 mock.patch("builtins.input", return_value=answer) as m_in, \
                 mock.patch.object(sys, "argv", ["install_kernel6.py", "10.0.0.1", "--files", str(files), *extra_args]), \
                 contextlib.redirect_stdout(out):
                try:
                    ik.main()
                except Sentinel:
                    return out.getvalue(), m_in.called, True
                return out.getvalue(), m_in.called, False

    def test_prompts_in_all_modes_and_aborts_on_no(self):
        for uname, mtd in (("2.6.31-g89d565c\n", OLD_MTD), ("6.18.65-harmony", OLD_MTD), ("6.18.65-harmony", NEW_MTD)):
            with self.assertRaises(SystemExit) as ctx:
                self._run_main(mtd, uname, "n")
            self.assertEqual(str(ctx.exception), "Nothing changed.")

    def test_proceeds_on_yes_and_skips_prompt_with_flag(self):
        out, asked, proceeded = self._run_main(NEW_MTD, "6.18.65-harmony", "y")
        self.assertTrue(asked)
        self.assertTrue(proceeded)
        self.assertIn("battery-backed", out)
        self.assertIn("OFFLINE_UNBRICK_AND_ROOT_GUIDE.md", out)

        out, asked, proceeded = self._run_main(NEW_MTD, "6.18.65-harmony", "n", extra_args=("--yes",))
        self.assertFalse(asked)
        self.assertTrue(proceeded)

    def test_stick_boot_stops_before_anything(self):
        """booted from a USB stick: stopped before the question and before the services stop
        (the update), not at the kernel write with Harmony-NG left stopped"""
        stick = ('dev:    size   erasesize  name\nmtd0: 01000000 00010000 "flash"\n'
                 'mtd1: 00010000 00010000 "mfg"\n')
        with self.assertRaises(SystemExit) as ctx:
            self._run_main(stick, "6.18.65-harmony", "y", cmdline="console=ttyS0,115200 harmony.usb=main rootwait\n")
        self.assertIn("USB stick", str(ctx.exception))
        self.assertIn("Nothing was changed", str(ctx.exception))
        self.assertTrue(ik.stick_boot("harmony.usb=a"))
        self.assertFalse(ik.stick_boot("xharmony.usb=a console=ttyS0"))

    def test_eoferror_exits_cleanly(self):
        from unittest import mock

        with mock.patch("builtins.input", side_effect=EOFError):
            with self.assertRaises(SystemExit) as ctx:
                ik.confirm_install(ik.CURRENT)
        self.assertIn("--yes", str(ctx.exception))

    def test_update_skips_prompt_when_same_as_hub(self):
        from unittest import mock

        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            (root / "static").mkdir()
            for name in ("harmony-hub-flash.uImage", "harmony-hub-rootfs.sqfs", "static/hub_util", *ik.RESCUE_SCRIPTS):
                (root / name).write_bytes(b"x")
            inst = ik.Installer(mock.Mock(), root, root, None, root / "bk")
            inst.same_as_hub = lambda: (True, True)
            inst.firmware_from_stock_root = lambda _p: False
            called = []
            self.assertFalse(inst.update(confirm=lambda: called.append(True)))
            self.assertEqual(called, [])

    def test_update_prompts_when_images_differ(self):
        from unittest import mock

        class PromptCalled(Exception):
            pass

        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            (root / "static").mkdir()
            for name in ("harmony-hub-flash.uImage", "harmony-hub-rootfs.sqfs", "static/hub_util", *ik.RESCUE_SCRIPTS):
                (root / name).write_bytes(b"x")
            inst = ik.Installer(mock.Mock(), root, root, None, root / "bk")
            inst.same_as_hub = lambda: (False, True)
            called = []

            def confirm():
                called.append(True)
                raise PromptCalled()

            with self.assertRaises(PromptCalled):
                inst.update(confirm=confirm)
            self.assertEqual(called, [True])

    def test_recovery_init_sh_syntax(self):
        import subprocess
        rec_init = pathlib.Path(__file__).resolve().parent.parent / "build" / "kernel6" / "recovery_init"
        res = subprocess.run(["sh", "-n", str(rec_init)], capture_output=True, text=True)
        self.assertEqual(res.returncode, 0, msg=res.stderr)


class KernelSha256Check(unittest.TestCase):
    """update() reads the Hub's kernel and root partitions every run (no cached checksum files)"""

    def make(self, d, hub_k=None, hub_r=None, marked=False, force=False):
        root = pathlib.Path(d)
        (root / "harmony-hub-flash.uImage").write_bytes(b"K" * 1024)
        (root / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * 2048)
        for s in ik.RESCUE_SCRIPTS:
            (root / s).write_text("#!/bin/sh\n")
        k = ik.sha256_file(root / "harmony-hub-flash.uImage") if hub_k is None else hub_k
        r = ik.sha256_file(root / "harmony-hub-rootfs.sqfs") if hub_r is None else hub_r

        class Hub(FakeHub):
            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                if "sha256sum" in remote:
                    self.reads = getattr(self, "reads", 0) + 1
                    return ("mark\n" if marked else "") + f"{k}  -\n{r}  -\n"
                if "df" in remote:
                    return "50000\n"
                return ""

        hub = Hub()
        inst = ik.Installer(hub, root, root, None, root / "bk", force=force)
        inst.rescue_bb = None
        self.called = []
        inst.write_kernel = lambda *a, **kw: self.called.append("write_kernel")
        inst.restart = lambda *a, **kw: self.called.append("restart")
        inst.stop_services = lambda: self.called.append("stop")
        return hub, inst

    def test_same_images_write_nothing_and_do_not_restart(self):
        with tempfile.TemporaryDirectory() as d:
            hub, inst = self.make(d)
            self.assertIs(inst.update(), False)
            self.assertEqual(self.called, [])
            self.assertEqual(hub.reads, 1, "one SSH call reads both partitions")
            self.assertFalse(any("kernel.sha256" in c or "rootfs.sha256" in c for c in hub.cmds))

    def test_forced(self):
        with tempfile.TemporaryDirectory() as d:
            hub, inst = self.make(d, force=True)
            self.assertIs(inst.update(), True)
            self.assertEqual(self.called, ["stop", "write_kernel", "restart"])
            self.assertFalse(any("sha256sum" in c for c in hub.cmds), "--force does not read the partitions")

    def test_marked_kernel_is_written_although_it_matches(self):
        # a failed write (update.sh or this tool) set a mark: the partitions may be half written
        with tempfile.TemporaryDirectory() as d:
            _hub, inst = self.make(d, marked=True)
            self.assertIs(inst.update(), True)
            self.assertEqual(self.called, ["stop", "write_kernel", "restart"])

    def test_other_kernel_on_the_hub_is_written(self):
        # e.g. an OTA update wrote another kernel after this tool ran
        with tempfile.TemporaryDirectory() as d:
            _hub, inst = self.make(d, hub_k="0" * 64)
            inst.update()
            self.assertEqual(self.called, ["stop", "write_kernel", "restart"])

    def test_same_kernel_other_root_restarts_without_a_kernel_write(self):
        with tempfile.TemporaryDirectory() as d:
            _hub, inst = self.make(d, hub_r="1" * 64)
            self.assertIs(inst.update(), True)
            self.assertEqual(self.called, ["stop", "restart"])

    def test_same_images_stock_root_still_adds_missing_firmware(self):
        with tempfile.TemporaryDirectory() as d:
            hub, inst = self.make(d)
            fw = pathlib.Path(d) / "stock" / "lib" / "firmware"
            fw.mkdir(parents=True)
            for name in ik.STOCK_FIRMWARE + ("cc2544.bin",):
                (fw / name).write_bytes(b"F")
            inst.stock_root = pathlib.Path(d) / "stock"
            self.assertIs(inst.update(), False)
            self.assertEqual(self.called, [])
            # the PSKEY files only: the CC2544 firmware has no user since /dev/rffw is gone
            self.assertEqual(sorted(hub.pushed), sorted(f"/kernel6/firmware/{n}" for n in ik.STOCK_FIRMWARE))
            self.assertEqual(sorted(ik.STOCK_FIRMWARE), ["csr8811-a06.psr", "csr8811-a08-pb1.psr", "csr8811-a08.psr"])

    def test_other_kernel_same_root_uploads_no_root_image(self):
        with tempfile.TemporaryDirectory() as d:
            hub, inst = self.make(d, hub_k="0" * 64)
            inst.update()
            self.assertEqual(self.called, ["stop", "write_kernel", "restart"])
            self.assertFalse(any("rootfs.sqfs" in p for p in hub.pushed), hub.pushed)
            self.assertTrue(any(p.endswith(ik.RESCUE_SCRIPTS[0]) for p in hub.pushed), "the rescue scripts are staged")

    def test_unreadable_partitions_count_as_different(self):
        with tempfile.TemporaryDirectory() as d:
            _hub, inst = self.make(d, hub_k=ik.EMPTY_SHA256, hub_r=ik.EMPTY_SHA256)
            inst.update()
            self.assertEqual(self.called, ["stop", "write_kernel", "restart"])

    def test_from_stock_empties_cache_but_bin_and_stages_the_kernel_there(self):
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            (root / "harmony-hub-flash.uImage").write_bytes(b"K" * 1024)
            (root / "harmony-hub-rootfs.sqfs").write_bytes(b"R" * 2048)

            class Hub(FakeHub):
                host = "hub.invalid"

                def run(self, remote, check=True, timeout=600):
                    self.cmds.append(remote)
                    if remote.startswith("ls /lib/firmware"):
                        return "ok\n"
                    return ""

                def pull(self, remote, local):
                    local.write_bytes(b"")

                def mtd(self, name):
                    return "/dev/mtd0"

            hub = Hub()
            inst = ik.Installer(hub, root, root, None, root / "bk")
            inst.rescue_bb = None
            inst.from_stock_room = lambda: 100
            inst.stop_services = lambda: None
            inst.make_room = lambda *a, **kw: None
            for s in ik.RESCUE_SCRIPTS:
                (root / s).write_text("#!/bin/sh\n")
            called = []
            inst.write_kernel = lambda *a, **kw: called.append(inst.kernel_path)
            inst.restart = lambda *a, **kw: None
            inst.from_stock()
            wipe = [c for c in hub.cmds if "rm -rf" in c and "/cache/*" in c]
            self.assertEqual(len(wipe), 1, hub.cmds)
            self.assertIn('[ "$p" = /cache/bin ] ||', wipe[0], "BusyBox (sync) stays until the restart")
            self.assertEqual(called, ["/cache/k6_flash.uImage"])

    def ubootng_probe(self, name: str, flash_size: int = 1024):
        """Installer.ubootng_in_kernel on a stock Hub whose "kernel" starts with a uImage of this name"""
        class Hub(FakeHub):
            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                return name if remote == ik.UBOOTNG_PROBE else ""

        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            (root / "harmony-hub-flash.uImage").write_bytes(b"K" * flash_size)
            return ik.Installer(Hub(), root, root, None, root / "bk").ubootng_in_kernel()

    def test_stock_under_uboot_ng_is_seen(self):
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(self.ubootng_probe("U-Boot-NG"))
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(self.ubootng_probe("U-Boot-NG v2026.10 hub\n"))   # as hub_util prints it
        self.assertFalse(self.ubootng_probe("Pimento Kernel Image\n"))   # the stock kernel at 0x10000
        self.assertFalse(self.ubootng_probe(""))

    def test_a_kernel_too_large_for_behind_uboot_ng_is_refused(self):
        with self.assertRaises(SystemExit) as e:
            self.ubootng_probe("U-Boot-NG", flash_size=ik.UBOOTNG_KERNEL_MAX + 1)
        self.assertIn("Nothing was changed", str(e.exception))
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(self.ubootng_probe("U-Boot-NG", flash_size=ik.UBOOTNG_KERNEL_MAX))

    def test_from_stock_stops_services_before_backup_and_after_room_check(self):
        events = []

        class Stop(Exception):
            pass

        class Hub(FakeHub):
            host = "hub.invalid"

            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                if remote.startswith("ls /lib/firmware"):
                    return "ok\n"
                return ""

            def pull(self, remote, local):
                events.append(("pull", remote))
                local.write_bytes(b"")

            def mtd(self, name):
                return f"/dev/mtd_{name}"

        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            inst = ik.Installer(Hub(), root, root, None, root / "bk")
            inst.prepare_staged = lambda _p: events.append("prepare_staged")
            inst.from_stock_room = lambda: events.append("room") or 100
            inst.stop_services = lambda: events.append("stop")
            inst.make_room = lambda *a, **kw: (_ for _ in ()).throw(Stop())
            with self.assertRaises(Stop):
                inst.from_stock()
        self.assertEqual(events[:3], ["prepare_staged", "room", "stop"])
        self.assertEqual(events[3:], [("pull", f"/dev/mtd_{p}") for p in ik.BACKUP_PARTS])

    def test_from_stock_room_refusal_does_not_stop_services(self):
        stopped = []

        class Hub(FakeHub):
            host = "hub.invalid"

            def run(self, remote, check=True, timeout=600):
                return "ok\n" if remote.startswith("ls /lib/firmware") else ""

        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            inst = ik.Installer(Hub(), root, root, None, root / "bk")
            inst.prepare_staged = lambda _p: None
            inst.from_stock_room = lambda: (_ for _ in ()).throw(SystemExit("no room"))
            inst.stop_services = lambda: stopped.append(True)
            with self.assertRaises(SystemExit):
                inst.from_stock()
        self.assertEqual(stopped, [])

    def test_kernel_goes_to_tmp_when_cache_takes_no_copy(self):
        class Hub(FakeHub):
            def push(self, local, remote):
                if remote.startswith("/cache/"):
                    raise SystemExit(f"Error: copying to {remote}: No space left on device")
                self.pushed.append(remote)

            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                return "rc=0\n" if "flash-image" in remote else ""

            def mtd(self, name):
                return "/dev/mtd1"
        hub = Hub()
        with tempfile.TemporaryDirectory() as d:
            inst = ik.Installer(hub, pathlib.Path(d), pathlib.Path(d), None, pathlib.Path(d))
            inst.kernel_path = "/cache/k6_flash.uImage"
            import contextlib
            import io
            with contextlib.redirect_stdout(io.StringIO()):
                inst.write_kernel()
        self.assertIn("/tmp/k6_flash.uImage", hub.pushed)
        self.assertTrue(any("flash-image /tmp/k6_flash.uImage" in c for c in hub.cmds), hub.cmds)


class HubImagesCommand(unittest.TestCase):
    def test_parse(self):
        a, b = "a" * 64, "b" * 64
        self.assertEqual(ik.parse_hub_images(f"{a}  -\n{b}  -\n"), (False, a, b))
        self.assertEqual(ik.parse_hub_images(f"mark\nmark\n{a}  -\n{b}  -\n"), (True, a, b))
        self.assertEqual(ik.parse_hub_images(f"{ik.EMPTY_SHA256}  -\n{b}  -\n"), (False, "", b))
        self.assertEqual(ik.parse_hub_images(""), (False, "", ""))
        self.assertEqual(ik.parse_hub_images("sh: sha256sum: not found\n"), (False, "", ""))


class RelocatedHubWait(unittest.TestCase):
    def test_wait_back_relocates_with_pinned_key_and_records_it(self):
        import contextlib
        import io
        from unittest import mock

        class MovedHub(FakeHub):
            host = "192.168.1.128"
            key = None

            def reachable(self):
                return False

        hub = MovedHub()
        with tempfile.TemporaryDirectory() as d:
            inst = ik.Installer(hub, pathlib.Path(d), pathlib.Path(d), None, pathlib.Path(d))
            buf = io.StringIO()
            with mock.patch.object(ik.ssh_hostkeys, "pinned_keys_for_host", return_value=["ssh-ed25519 AAAA1"]), \
                 mock.patch.object(ik.ssh_hostkeys, "record_pinned_keys") as record_mock, \
                 mock.patch.object(inst, "_find_relocated_hub", return_value=("ok", "6.18.65-harmony", "192.168.1.127")), \
                 mock.patch.object(ik.time, "sleep"), \
                 contextlib.redirect_stdout(buf):
                inst.wait_back()
            self.assertEqual(hub.host, "192.168.1.127")
            record_mock.assert_called_once_with("192.168.1.127", ["ssh-ed25519 AAAA1"])
            self.assertIn("not at 192.168.1.128: looking for the Hub on 192.168.1.0/24", buf.getvalue())
            self.assertIn("HUB_RELOCATED_IP=192.168.1.127", buf.getvalue())

    def test_commands_after_the_move_go_to_the_new_address(self):
        """The real Hub class with a fake ssh: main() goes on with push_rescue_busybox at the new address"""
        import contextlib
        import io
        import os
        from unittest import mock

        with tempfile.TemporaryDirectory() as d:
            tmp = pathlib.Path(d)
            log = tmp / "log"
            # the old address no longer answers; the target is the argument before the command
            (tmp / "ssh").write_text('#!/bin/sh\nwhile [ $# -gt 2 ]; do shift; done\necho "$1" >> "$FAKE_LOG"\n'
                                     '[ "$1" = root@192.168.1.128 ] && [ -e "$FAKE_LOG.moved" ] && exit 255\n'
                                     'exec sh -c "$2"\n')
            (tmp / "ssh").chmod(0o755)
            env = {"PATH": f"{tmp}{os.pathsep}{os.environ['PATH']}", "FAKE_LOG": str(log),
                   "HARMONY_KNOWN_HOSTS": str(tmp / "known_hosts")}
            with mock.patch.dict(os.environ, env):
                os.environ.pop("HNG_SSH_SESSION", None)
                hub = ik.Hub("192.168.1.128", None)
                self.addCleanup(hub.close)
                self.assertEqual(hub.run("echo before"), "before\n")
                (tmp / "log.moved").touch()
                inst = ik.Installer(hub, tmp, tmp, None, tmp)
                with mock.patch.object(ik.ssh_hostkeys, "pinned_keys_for_host", return_value=["ssh-ed25519 AAAA1"]), \
                     mock.patch.object(ik.ssh_hostkeys, "record_pinned_keys"), \
                     mock.patch.object(inst, "_find_relocated_hub",
                                       return_value=("ok", "6.18.65-harmony", "192.168.1.127")), \
                     mock.patch.object(ik.time, "sleep"), \
                     contextlib.redirect_stdout(io.StringIO()):
                    inst.wait_back()
                self.assertEqual(hub.run("echo after"), "after\n")
                self.assertEqual(log.read_text().splitlines()[-1], "root@192.168.1.127")

    def test_wait_back_stops_when_the_hub_came_back_on_its_stick(self):
        """U-Boot-NG boots a stick's default system first: the deploy must not go there (.97,
        2026-12-24: the restart of an install came back on the stick system "main")"""
        import contextlib
        import io
        from unittest import mock

        class StickHub(FakeHub):
            host = "192.168.1.128"
            key = None

            def reachable(self):
                return True

            def run(self, remote, check=True, timeout=600):
                self.cmds.append(remote)
                if remote == "cat /proc/cmdline":
                    return "console=ttyATH0,115200 mtdparts=spi0.0:16320k(flash)ro,64k(mfg)ro harmony.usb=main\n"
                return "6.18.65-harmony\n" if remote == "uname -r" else ""

        hub = StickHub()
        with tempfile.TemporaryDirectory() as d:
            inst = ik.Installer(hub, pathlib.Path(d), pathlib.Path(d), None, pathlib.Path(d))
            with mock.patch.object(ik.ssh_hostkeys, "pinned_keys_for_host", return_value=[]), \
                 mock.patch.object(ik.time, "sleep"), contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaisesRegex(SystemExit, "USB stick system"):
                    inst.wait_back()

    def test_wait_back_fails_fast_when_relocated_hub_not_expected_system(self):
        import contextlib
        import io
        from unittest import mock

        class MovedHub(FakeHub):
            host = "192.168.1.128"
            key = None

            def reachable(self):
                return False

        hub = MovedHub()
        with tempfile.TemporaryDirectory() as d:
            inst = ik.Installer(hub, pathlib.Path(d), pathlib.Path(d), None, pathlib.Path(d))
            with mock.patch.object(ik.ssh_hostkeys, "pinned_keys_for_host", return_value=["ssh-ed25519 AAAA1"]), \
                 mock.patch.object(ik.ssh_hostkeys, "record_pinned_keys"), \
                 mock.patch.object(inst, "_find_relocated_hub", return_value=("unexpected", "2.6.31", "192.168.1.127")), \
                 mock.patch.object(ik.time, "sleep"), \
                 contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaisesRegex(SystemExit, "back at 192.168.1.127 but not as expected"):
                    inst.wait_back()

    def test_probe_relocated_candidate_uses_strict_pinned_key(self):
        import subprocess
        from unittest import mock

        hub = FakeHub()
        hub.host = "192.168.1.128"
        hub.key = None
        with tempfile.TemporaryDirectory() as d:
            inst = ik.Installer(hub, pathlib.Path(d), pathlib.Path(d), None, pathlib.Path(d))
            good_out = f"6.18.65-harmony\n---MTD---\n{NEW_MTD}---OVR---\n1\n"
            bad_out = "2.6.31\n---MTD---\n---OVR---\n0\n"
            with mock.patch.object(ik.subprocess, "run", return_value=subprocess.CompletedProcess(["ssh"], 0, bad_out, "")):
                self.assertEqual(
                    inst._probe_relocated_candidate("192.168.1.127", ["ssh-ed25519 AAAA1"]),
                    ("unexpected", "2.6.31", "192.168.1.127"),
                )
            with mock.patch.object(ik.subprocess, "run", return_value=subprocess.CompletedProcess(["ssh"], 0, good_out, "")) as run_mock:
                self.assertEqual(
                    inst._probe_relocated_candidate("192.168.1.127", ["ssh-ed25519 AAAA1"]),
                    ("ok", "6.18.65-harmony", "192.168.1.127"),
                )
                cmd = run_mock.call_args[0][0]
                self.assertIn("StrictHostKeyChecking=yes", cmd)
                self.assertNotIn("StrictHostKeyChecking=no", cmd)
            # a stick system made with --copy-data has the same host key
            stick_out = good_out + "---CMD---\nconsole=ttyATH0,115200 harmony.usb=main\n"
            with mock.patch.object(ik.subprocess, "run", return_value=subprocess.CompletedProcess(["ssh"], 0, stick_out, "")):
                self.assertEqual(
                    inst._probe_relocated_candidate("192.168.1.127", ["ssh-ed25519 AAAA1"]),
                    ("stick", "6.18.65-harmony", "192.168.1.127"),
                )

    def test_wait_back_stops_for_a_stick_system_at_a_new_address(self):
        import contextlib
        import io
        from unittest import mock

        class MovedHub(FakeHub):
            host = "192.168.1.128"
            key = None

            def reachable(self):
                return False

        with tempfile.TemporaryDirectory() as d:
            inst = ik.Installer(MovedHub(), pathlib.Path(d), pathlib.Path(d), None, pathlib.Path(d))
            with mock.patch.object(ik.ssh_hostkeys, "pinned_keys_for_host", return_value=["ssh-ed25519 AAAA1"]), \
                 mock.patch.object(ik.ssh_hostkeys, "record_pinned_keys"), \
                 mock.patch.object(inst, "_find_relocated_hub", return_value=("stick", "6.18.65-harmony", "192.168.1.127")), \
                 mock.patch.object(ik.time, "sleep"), \
                 contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaisesRegex(SystemExit, "USB stick system"):
                    inst.wait_back()


if __name__ == "__main__":
    unittest.main()
