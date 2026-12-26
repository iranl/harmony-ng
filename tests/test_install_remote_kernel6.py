"""Host tests for tools/install_remote_kernel6.py and tools/rollback_remote_kernel6.py (no device:
a fake remote that keeps files in memory and understands the commands the tools send)."""

from __future__ import annotations

import contextlib
import hashlib
import io
import json
import os
import pathlib
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import install_remote_kernel6 as irk  # noqa: E402
import rollback_remote_kernel6 as rrk  # noqa: E402
import ssh_hostkeys  # noqa: E402
import ssh_session  # noqa: E402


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
        # the executable bit: push writes with cat > (not executable), chmod 755 sets it
        self.executable: set[str] = set()
        self.pushed: list[str] = []
        self.ubi_fails = ubi_fails
        self.release, self.mounts, self.df_kb, self.unreadable = release, mounts, df_kb, unreadable
        self.log: list[str] = []
        self.log_to: io.StringIO | None = None   # also says the volume writes and reads back there, in order

    def run(self, cmd: str, check: bool = True, timeout: int = 600) -> str:
        self.log.append(cmd)
        if self.log_to is not None and (m := re.match(r"(?:\S+ )?(ubiupdatevol |dd if=)(\S+)", cmd)):
            self.log_to.write(f"$ {'read back ' if m[1] == 'dd if=' else m[1]}{m[2]}\n")
        if cmd == "uname -r":
            return self.release + "\n"
        if cmd == "cat /proc/mounts":
            return self.mounts
        if "df -k /mnt/data" in cmd:
            return f"ubi0:data 50000 1000 {self.df_kb} 2% /mnt/data\n"
        if "ubiupdatevol --help" in cmd:
            return "ok\n"
        if cmd.startswith("grep -c factory_reset_pending /data/init.sh"):
            f = self.files.get("/data/init.sh")
            return "" if f is None else f"{f.count(b'factory_reset_pending')}\n"
        if cmd == irk.VOLUMES_CMD:
            return "ubi0_0 kernel 4096 253:1\n"
        if m := re.fullmatch(r"cat (\S+)( 2>/dev/null; true)?", cmd):
            return self.files.get(m.group(1), b"").decode()
        if m := re.fullmatch(r"(?:\S+ )?md5sum '([^']+)'( 2>/dev/null; true)?", cmd):
            f = self.files.get(m.group(1))
            return f"{md5(f)}  {m.group(1)}\n" if f is not None else ""
        if m := re.fullmatch(r"(?:\S+ )?wc -c < (\S+)( 2>/dev/null; true)?", cmd):
            f = self.files.get(m.group(1))
            return f"{len(f)}\n" if f is not None else "\n"
        if m := re.fullmatch(r"chmod (\d+) '([^']+)\.tmp' && mv -f '\2\.tmp' '\2'", cmd):
            self.files[m.group(2)] = self.files.pop(m.group(2) + ".tmp")
            self.executable.discard(m.group(2) + ".tmp")
            if int(m.group(1), 8) & 0o100:
                self.executable.add(m.group(2))
            else:
                self.executable.discard(m.group(2))
            return ""
        if m := re.match(r"(?:\S+ )?ubiupdatevol (\S+) (\S+) 2>&1", cmd):
            if self.ubi_fails:
                return "ubiupdatevol: error\nrc=1\n"
            self.files[m.group(1)] = self.files[m.group(2)]
            return "rc=0\n"
        if m := re.match(r"(?:\S+ )?dd if=(\S+) bs=64 count=1 2>/dev/null \| (?:\S+ )?dd bs=1 skip=32 "
                         r"count=(\d+) 2>/dev/null", cmd):   # a uImage name
            return self.files.get(m.group(1), b"")[32:32 + int(m.group(2))].replace(b"\0", b"").decode(errors="replace")
        if m := re.match(r"(?:\S+ )?dd if=(\S+) bs=(\d+) count=1 2>/dev/null \| (?:\S+ )?md5sum", cmd):
            return f"{md5(self.files.get(m.group(1), b'')[:int(m.group(2))])}  -\n"
        if m := re.fullmatch(r"rm -f ((?:'[^']+'|[^' ]+)(?: (?:'[^']+'|[^' ]+))*); (?:true|sync)", cmd):
            for f in shlex.split(m.group(1)):   # one file or several, quoted or not
                self.files.pop(f, None)
            return ""
        if cmd == irk.ED25519_USER_KEY_CHECK:
            keys = self.files.get(irk.AUTHORIZED_KEYS, b"").decode()
            return "yes\n" if any(line.startswith("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI")
                                   for line in keys.splitlines()) else "no\n"
        if cmd == irk.SHARED_REMOTE_UI_CHECK:
            return f"{int(b'ld-uClibc' in self.files.get('/data/remote_ui', b'')[:1024])}\n"
        if cmd == "[ -x /data/remote_ui.static ] && echo yes; true":
            return "yes\n" if "/data/remote_ui.static" in self.executable else ""
        if cmd.startswith("grep -c '^overlay / overlay'"):
            return "1\n"
        for part in cmd.split("; "):   # stage(): "rm -f 'a'; mv -f 'b' 'c'; true"
            if m := re.fullmatch(r"rm -f '([^'*]+)'", part):
                self.files.pop(m.group(1), None)
            elif m := re.fullmatch(r"mv -f '([^']+)' '([^']+)'", part):
                self.files[m.group(2)] = self.files.pop(m.group(1))
        return ""

    def reachable(self) -> bool:
        return True

    def _cmd(self, remote: str) -> list[str]:   # as Hub._cmd: the ssh command line for a stream
        return ["ssh", remote]

    def check_link(self) -> None:
        self.log.append("check_link")

    def close(self) -> None:
        self.log.append("close")

    def push(self, local, remote: str) -> None:
        self.files[remote] = local if isinstance(local, bytes) else local.read_bytes()
        self.executable.discard(remote)
        self.pushed.append(remote)

    def pull(self, remote: str, local: pathlib.Path, size: int | None = None) -> None:
        local.write_bytes(self.files[remote])   # as Hub.pull: copied, then compared
        if remote in self.unreadable:
            raise SystemExit(f"Error: the copy of {remote} does not match the remote")

    def pull_volumes(self, parts, stop=lambda: False, bb=""):
        """As Hub.pull_volumes: stop() is asked after each volume (the real one asks twice a second)"""
        for dev, _, local in parts:
            local.write_bytes(self.files[dev])
            if stop():
                return None
        return [dev for dev, _, _ in parts if dev in self.unreadable]


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        d = pathlib.Path(self.tmp.name)
        (d / "out").mkdir()
        (d / "out" / "harmony-remote.uImage").write_bytes(uimage("Linux-6.18.65-harmony"))
        (d / "out" / "harmony-remote-rootfs.sqfs").write_bytes(b"rootfs-new")
        for n in ("init", "usb_gadget.sh", "layout.sh"):
            (d / n).write_bytes(b"#!/bin/sh\r\necho " + n.encode() + b"\r\n")
        for n in ("busybox", "dropbearmulti_musl"):
            (d / n).write_bytes(n.encode())
        (d / "factory_reset.sh").write_bytes(b"#!/bin/sh\r\necho reset\r\n")
        self.inst = irk.Installer(None, d / "out", d, d, d / "backups", d)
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

    def test_reset_script_pushed(self):
        r = self.inst.r = FakeRemote()
        self.inst.stage()
        self.assertEqual(r.files["/data/factory_reset.sh"], b"#!/bin/sh\necho reset\n")

    def test_switch_after_a_revert_stages_the_same_image_as_new(self):
        # init reverted a first switch: rootfs.sqfs is the image, no mark. A new switch must stage
        # it as .new again, so init sets the mark, and drop any .old
        self.inst.mode, self.inst.k6 = irk.STOCK, "/kernel6"
        r = self.inst.r = FakeRemote({"/kernel6/rootfs.sqfs": b"rootfs-new", "/kernel6/rootfs.sqfs.old": b"x"})
        self.inst.stage()
        self.assertEqual(r.files["/kernel6/rootfs.sqfs.new"], b"rootfs-new")
        self.assertNotIn("/kernel6/rootfs.sqfs", r.files)
        self.assertNotIn("/kernel6/rootfs.sqfs.old", r.files)

    def test_first_switch_holds_old_ui_without_changing_owner_no_ui(self):
        self.inst.mode, self.inst.k6 = irk.STOCK, "/kernel6"
        for owner_mark in (None, b"owner debug setting\n"):
            with self.subTest(owner_mark=owner_mark):
                files = {} if owner_mark is None else {"/kernel6/no-ui": owner_mark}
                r = self.inst.r = FakeRemote(files)
                self.inst.stage()
                self.assertIn("/kernel6/ui-upgrade-pending", r.files)
                self.assertEqual(r.files.get("/kernel6/no-ui"), owner_mark)

    def test_a_held_ui_names_the_deploy(self):
        # the hold stays until deploy_remote.py: every run that finds it says what comes next
        import contextlib
        import io
        import types

        for held in (True, False):
            with self.subTest(held=held):
                def run(cmd, check=True, timeout=600):
                    assert cmd == "[ -e '/kernel6/ui-upgrade-pending' ] && echo held; true", cmd
                    return "held\n" if held else ""
                out = io.StringIO()
                with contextlib.redirect_stdout(out):
                    irk.say_ui_held(types.SimpleNamespace(k6="/kernel6", r=types.SimpleNamespace(run=run)))
                self.assertEqual("remote/deploy_remote.py" in out.getvalue(), held)

    def test_current_system_update_does_not_hold_working_ui(self):
        r = self.inst.r = FakeRemote()
        self.inst.stage()
        self.assertNotIn("/mnt/data/kernel6/ui-upgrade-pending", r.files)

    def test_switch_with_another_image_drops_the_old_one(self):
        self.inst.mode, self.inst.k6 = irk.STOCK, "/kernel6"
        r = self.inst.r = FakeRemote({"/kernel6/rootfs.sqfs": b"older"})
        self.inst.stage()
        self.assertEqual(r.files["/kernel6/rootfs.sqfs.new"], b"rootfs-new")
        self.assertNotIn("/kernel6/rootfs.sqfs", r.files)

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
        self.assertIn("Run this tool again", str(cm.exception.code))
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

    def test_a_backup_is_named_once_every_volume_is_there(self):
        """A backup that fails is deleted; a complete one gets its name and its record"""
        self.inst.vols = {"kernel": ("/dev/ubi0_0", 10), "data": ("/dev/ubi0_3", 10)}
        self.inst.r = FakeRemote({"/dev/ubi0_0": b"k", "/dev/ubi0_3": b"d"}, unreadable=("/dev/ubi0_3",))
        with self.assertRaises(SystemExit):
            self.inst.backup()
        self.assertEqual(list(self.inst.backups.iterdir()), [])
        self.inst.r.unreadable = ()
        bk = self.inst.backup()
        self.assertFalse(bk.name.endswith(".partial"))
        self.assertEqual(sorted(p.name for p in bk.iterdir()), [irk.MANIFEST, "ubi0_0-kernel.img", "ubi0_3-data.img"])

    def test_a_stopped_backup_is_deleted(self):
        """Ctrl+C or the installer's stop in the middle: nothing is left that could look like a backup"""
        self.inst.vols = {"kernel": ("/dev/ubi0_0", 1), "data": ("/dev/ubi0_3", 1)}
        self.inst.r = FakeRemote({"/dev/ubi0_0": b"k", "/dev/ubi0_3": b"d"})
        with mock.patch.object(self.inst.r, "pull_volumes", side_effect=KeyboardInterrupt):
            with self.assertRaises(KeyboardInterrupt):
                self.inst.backup()
        self.assertEqual(list(self.inst.backups.iterdir()), [])


class SwitchBackup(Base):
    """Which backup the switch keeps for a rollback (issue #805 section 8.4): it is the only chance to
    save the remote's original kernel2, so going without one is always asked unless a complete backup
    of this very remote is on the computer."""

    STOCK = uimage("Linux-2.6.37-ge384483", pad=36)   # 164 bytes of kernel, 200 of volume
    VOLS = {"/dev/ubi0_0": STOCK, "/dev/ubi0_1": b"original-kernel2", "/dev/ubi0_5": b"mfg of this remote"}

    def setUp(self):
        super().setUp()
        self.inst.mode, self.inst.k6, self.inst.bb = irk.STOCK, "/kernel6", "/data/busybox "
        self.inst.vols = {"kernel": ("/dev/ubi0_0", 200), "kernel2": ("/dev/ubi0_1", 16), "mfg": ("/dev/ubi0_5", 18)}
        self.inst.r = FakeRemote(dict(self.VOLS))
        skip_file = pathlib.Path(self.tmp.name) / "skip"
        self.inst.skip = irk.backup_skip.SkipRequest(skip_file)
        self.skip_file = skip_file

    def earlier(self, name: str = "remote-20260101-000000", **changed: bytes) -> pathlib.Path:
        d = self.inst.backups / name
        d.mkdir(parents=True)
        for node, data in self.VOLS.items():
            vol = next(n for n, (dev, _) in self.inst.vols.items() if dev == node)
            (d / f"{node[5:]}-{vol}.img").write_bytes(changed.get(vol, data))
        return d

    def switch(self, *answers: str, kept: bool = False, **kw) -> tuple[pathlib.Path | None, str]:
        """The backup the switch keeps, and what it printed and asked"""
        out = io.StringIO()
        replies = iter(answers)

        def answer(prompt: str) -> str:
            out.write(prompt + "\n")
            return next(replies)   # none left: StopIteration, never the end of the input asked for

        with mock.patch("builtins.input", answer if answers else mock.Mock(side_effect=EOFError)), \
                contextlib.redirect_stdout(out):
            bk = self.inst.switch_backup(kept, **kw)
        return bk, out.getvalue()

    def new_backups(self) -> list[pathlib.Path]:
        return [d for d in self.inst.backups.iterdir() if d.name != "remote-20260101-000000"]

    def test_a_complete_backup_of_this_remote_is_kept_without_asking(self):
        old = self.earlier()
        bk, out = self.switch()
        self.assertEqual(bk, old)
        self.assertIn(irk.backup_skip.SKIPPED_KEPT + str(old), out)
        self.assertEqual(self.new_backups(), [])

    def test_older_backups_without_a_record_count_too(self):
        """Folders of earlier versions have no device.json: the "mfg" image and the sizes still tell"""
        old = self.earlier()
        self.assertFalse((old / irk.MANIFEST).exists())
        self.assertEqual(self.switch()[0], old)

    def test_another_remotes_backup_does_not_count(self):
        self.earlier(mfg=b"mfg of another one!")
        bk, _ = self.switch()
        self.assertEqual(bk, self.new_backups()[0])

    def test_a_blank_mfg_tells_no_remote(self):
        """Two remotes whose "mfg" was never written have the same MD5: the backup may be the other's"""
        for blank in (b"\xff" * 18, b"\0" * 18):
            self.inst.r.files["/dev/ubi0_5"] = blank
            old = self.earlier(mfg=blank)
            with self.assertRaises(SystemExit):   # going without one is asked, although a folder is here
                self.switch("n", none=True)
            self.assertNotEqual(self.switch()[0], old)
            shutil.rmtree(self.inst.backups)

    def test_a_backup_with_another_kernel_does_not_count(self):
        other = uimage("Linux-2.6.37-ge384483", b"K" * 100, pad=36)
        for kernel in (other, b"\xff" * 200):
            old = self.earlier(kernel=kernel)
            self.assertNotEqual(self.switch()[0], old)
            shutil.rmtree(self.inst.backups)

    def test_a_kernel_written_back_by_a_rollback_still_counts(self):
        """The rollback writes the kernel without the padding the volume had"""
        old = self.earlier(kernel=self.STOCK[:164] + b"\0" * 36)
        self.assertEqual(self.switch()[0], old)

    def test_after_a_cut_kernel_write_the_kept_kernel_tells(self):
        self.inst.r.files.update({"/dev/ubi0_0": b"cut", "/kernel6/stock.uImage": self.STOCK[:164],
                                  "/kernel6/stock.uImage.md5": md5(self.STOCK[:164]).encode()})
        old = self.earlier()
        self.assertEqual(self.switch(kept=True)[0], old)
        shutil.rmtree(old)
        new, _ = self.switch(kept=True)   # its kernel image is the kept one, shorter than the volume
        self.assertEqual((new / "ubi0_0-kernel.img").read_bytes(), self.STOCK[:164])
        self.assertEqual(self.switch(kept=True)[0], new)

    def test_a_backup_missing_a_volume_or_cut_does_not_count(self):
        old = self.earlier(kernel2=b"cut")
        self.assertNotEqual(self.switch()[0], old)
        shutil.rmtree(self.inst.backups)
        old = self.earlier()
        (old / "ubi0_1-kernel2.img").unlink()
        self.assertNotEqual(self.switch()[0], old)

    def test_an_image_that_changed_since_its_record_does_not_count(self):
        first, _ = self.switch()
        first = first.rename(first.with_name("remote-20250101-000000"))   # the next one may take the same second
        (first / "ubi0_1-kernel2.img").write_bytes(b"ORIGINAL-KERNEL2")   # same size, other bytes
        second, _ = self.switch()
        self.assertNotEqual(second, first)

    def test_a_new_backup_records_this_remote(self):
        bk, _ = self.switch()
        record = json.loads((bk / irk.MANIFEST).read_text())
        self.assertEqual(record["mfg_md5"], md5(self.VOLS["/dev/ubi0_5"]))
        self.assertEqual(record["files"]["ubi0_1-kernel2.img"], {"bytes": 16, "md5": md5(b"original-kernel2")})
        self.assertEqual(self.switch()[0], bk)   # and is found by the next run

    def test_backup_option_takes_a_new_one_all_the_same(self):
        old = self.earlier()
        bk, _ = self.switch(new=True)
        self.assertNotEqual(bk, old)
        self.assertEqual(len(self.new_backups()), 1)

    def test_no_backup_without_any_is_asked_and_refused_by_default(self):
        for answers in ((), ("",), ("n",)):
            with self.assertRaises(SystemExit) as cm:
                self.switch(*answers, none=True)
            self.assertIn("Nothing was changed", str(cm.exception.code))
        self.assertFalse(self.inst.backups.exists() and list(self.inst.backups.iterdir()))

    def test_no_backup_without_any_goes_on_when_agreed(self):
        bk, out = self.switch("y", none=True)
        self.assertIsNone(bk)
        self.assertIn("kernel2", out)
        self.assertIn(irk.backup_skip.SKIPPED_NONE, out)

    def test_no_backup_without_rollback_option_does_not_ask(self):
        self.inst.unattended = True
        bk, out = self.switch(none=True)   # input() would raise EOFError: a no
        self.assertIsNone(bk)
        self.assertIn(irk.backup_skip.SKIPPED_NONE, out)

    def test_no_backup_with_a_complete_one_is_not_asked(self):
        old = self.earlier()
        self.assertEqual(self.switch(none=True)[0], old)

    def test_skip_while_it_runs_deletes_what_was_read(self):
        self.skip_file.touch()
        bk, out = self.switch("y")
        self.assertIsNone(bk)
        self.assertEqual(list(self.inst.backups.iterdir()), [])
        self.assertFalse(self.skip_file.exists())
        self.assertIn(irk.backup_skip.SKIPPED_NONE, out)

    def test_skip_while_it_runs_refused_finishes_the_backup(self):
        self.skip_file.touch()
        bk, _ = self.switch("n")
        self.assertTrue((bk / "ubi0_5-mfg.img").is_file())
        self.assertFalse(self.skip_file.exists())

    def test_skip_of_a_forced_backup_keeps_the_complete_one_without_asking(self):
        old = self.earlier()
        self.skip_file.touch()
        bk, out = self.switch(new=True)
        self.assertEqual(bk, old)
        self.assertEqual(self.new_backups(), [])
        self.assertIn(irk.backup_skip.SKIPPED_KEPT, out)

    def test_an_old_skip_file_never_skips(self):
        """The tool deletes the skip file when it starts"""
        self.skip_file.touch()
        irk.backup_skip.SkipRequest(self.skip_file)
        self.assertFalse(self.skip_file.exists())


class LinkDrops(unittest.TestCase):
    """The remote's USB link can reset for a moment (#1114): a copy that the link broke is made again;
    a Hub keeps one try"""

    def test_wait_only_for_the_remote(self):
        self.assertGreater(irk.Remote.LINK_WAIT, 0)
        self.assertEqual(irk.Hub.LINK_WAIT, 0)
        self.assertEqual(irk.Remote("192.0.2.1", None).session.login_wait, irk.Remote.LINK_WAIT)

    def push(self, cls, results: list[subprocess.CompletedProcess], closes: list | None = None) -> tuple[list, str | None]:
        data = b"image"
        calls = []

        def copy(cmd, payload, timeout=120, sent=None):
            calls.append(cmd)
            return results.pop(0)

        target = cls("192.0.2.1", None)
        error = None
        with mock.patch.object(ssh_hostkeys, "run_with_input", side_effect=copy), \
             mock.patch.object(ssh_session, "RETRY_PAUSE", 0.01), \
             mock.patch.object(cls, "run", return_value=f"{md5(data)}  /tmp/x\n"), \
             mock.patch.object(cls, "close", side_effect=lambda: (closes if closes is not None else []).append(1)), \
             contextlib.redirect_stderr(io.StringIO()), contextlib.redirect_stdout(io.StringIO()):
            try:
                target.push(data, "/tmp/x")
            except SystemExit as e:
                error = str(e)
        return calls, error

    def test_copy_made_again_after_a_drop(self):
        drop = subprocess.CompletedProcess([], 255, b"", b"client_loop: send disconnect: Broken pipe")
        calls, error = self.push(irk.Remote, [drop, subprocess.CompletedProcess([], 0, b"", b"")])
        self.assertIsNone(error)
        self.assertEqual(len(calls), 2)

    def test_session_closed_after_a_drop(self):
        """The checksum after a copy made again logs in again: the old session may be dead"""
        drop = subprocess.CompletedProcess([], 255, b"", b"client_loop: send disconnect: Broken pipe")
        closes: list = []
        self.push(irk.Remote, [drop, subprocess.CompletedProcess([], 0, b"", b"")], closes)
        self.assertEqual(len(closes), 1)
        closes.clear()
        self.push(irk.Remote, [subprocess.CompletedProcess([], 0, b"", b"")], closes)
        self.assertEqual(closes, [])

    def test_silent_drop_made_again(self):
        """At LogLevel=ERROR ssh says nothing when its keepalive ends a silent link: exit 255 alone"""
        silent = subprocess.CompletedProcess([], 255, b"", b"")
        calls, error = self.push(irk.Remote, [silent, subprocess.CompletedProcess([], 0, b"", b"")])
        self.assertIsNone(error)
        self.assertEqual(len(calls), 2)

    def test_hub_copy_not_made_again(self):
        drop = subprocess.CompletedProcess([], 255, b"", b"client_loop: send disconnect: Broken pipe")
        calls, error = self.push(irk.Hub, [drop])
        self.assertEqual(len(calls), 1)
        self.assertIn("Broken pipe", error)

    def test_failed_copy_on_the_remote_not_made_again(self):
        full = subprocess.CompletedProcess([], 1, b"", b"sh: can't create /tmp/x: No space left on device")
        calls, error = self.push(irk.Remote, [full])
        self.assertEqual(len(calls), 1)
        self.assertIn("No space", error)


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

    def test_the_write_to_kernel2_is_never_cut(self):
        """Its write and read back in a part a stop must not cut (tools/uncut.py), also when it fails"""
        for fails in (False, True):
            with self.subTest(fails=fails):
                r = self.inst.r = FakeRemote(dict(self.kept, **{"/dev/ubi0_1": b"old-kernel2"}), ubi_fails=fails)
                out = io.StringIO()
                with contextlib.redirect_stdout(out), contextlib.suppress(SystemExit):
                    r.log_to = out
                    self.inst.ensure_stock_fallback()
                lines = out.getvalue().splitlines()
                start = next(i for i, ln in enumerate(lines) if ln.startswith(irk.uncut.START))
                self.assertLess(start, lines.index("$ ubiupdatevol /dev/ubi0_1"))
                last_read = len(lines) - 1 - lines[::-1].index("$ read back /dev/ubi0_1")
                self.assertLess(last_read, lines.index(irk.uncut.END))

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


class SystemCurrent(Base):
    """An update writes nothing and does not restart only when the remote runs this very system"""

    def remote(self, **changes: bytes | str) -> FakeRemote:
        files = {"/sys/class/block/loop*/loop/backing_file": b"/mnt/data/kernel6/rootfs.sqfs\n",
                 "/dev/ubi0_0": self.inst.kernel.read_bytes() + b"\xff" * 50,
                 "/mnt/data/kernel6/rootfs.sqfs": b"rootfs-new"}
        release = str(changes.pop("release", "6.18.65-harmony"))
        files.update(changes)
        return FakeRemote(files, release=release)

    def test_this_system(self):
        self.inst.r = self.remote()
        self.assertTrue(self.inst.system_current())

    def test_anything_else(self):
        for why, remote in (
                ("another kernel in the volume", self.remote(**{"/dev/ubi0_0": uimage("Linux-6.18.65-harmony", b"o")})),
                ("another image", self.remote(**{"/mnt/data/kernel6/rootfs.sqfs": b"rootfs-old"})),
                ("the fallback image booted", self.remote(**{"/sys/class/block/loop*/loop/backing_file":
                                                              b"/mnt/data/kernel6/rootfs.sqfs.old\n"})),
                ("another release runs", self.remote(release="6.18.64-harmony"))):
            with self.subTest(why):
                self.inst.r = remote
                self.assertFalse(self.inst.system_current())

    def test_never_on_the_stock_kernel(self):
        self.inst.mode, self.inst.r = irk.STOCK, self.remote()
        self.assertFalse(self.inst.system_current())


class Confirm(Base):
    KEY = "/sys/class/block/loop*/loop/backing_file"
    MARK = "/mnt/data/kernel6/rootfs.unconfirmed"

    def test_confirms_when_the_current_image_booted(self):
        # with what an update over RF keeps until its confirm (a later fallback would use it)
        r = self.inst.r = FakeRemote({self.KEY: b"/kernel6/rootfs.sqfs\n", **{f"/mnt/data/kernel6/{f}": b"" for f in irk.CONFIRM_FILES}})
        self.assertTrue(self.inst.confirm())
        self.assertFalse(set(r.files) & {f"/mnt/data/kernel6/{f}" for f in irk.CONFIRM_FILES})

    def test_does_not_confirm_on_the_fallback_image(self):
        r = self.inst.r = FakeRemote({self.KEY: b"/kernel6/rootfs.sqfs.old\n", self.MARK: b""})
        self.assertFalse(self.inst.confirm())
        self.assertIn(self.MARK, r.files)

    def test_no_loop_backing_file_is_not_confirmed(self):
        self.inst.r = FakeRemote({self.MARK: b""})
        self.assertEqual(self.inst.booted_rootfs(), "")
        self.assertFalse(self.inst.confirm())


class WaitBack(Base):
    KEY = "/sys/class/block/loop*/loop/backing_file"

    def setUp(self):
        super().setUp()
        self.inst.r = FakeRemote(release="6.18.65-harmony")
        p = mock.patch.object(irk.time, "sleep")
        p.start()
        self.addCleanup(p.stop)

    def test_confirms_the_new_image(self):
        r = self.inst.r
        r.files.update({self.KEY: b"/kernel6/rootfs.sqfs\n", "/mnt/data/kernel6/rootfs.sqfs": b"rootfs-new",
                        **{f"/mnt/data/kernel6/{f}": b"" for f in irk.CONFIRM_FILES}})
        self.inst.wait_back()
        self.assertFalse(set(r.files) & {f"/mnt/data/kernel6/{f}" for f in irk.CONFIRM_FILES})

    def test_rerun_after_a_revert_is_not_confirmed(self):
        # init reverted: the previous image is rootfs.sqfs again (and booted), the new one .failed
        r = self.inst.r
        r.files.update({self.KEY: b"/kernel6/rootfs.sqfs\n", "/mnt/data/kernel6/rootfs.sqfs": b"previous"})
        with self.assertRaises(SystemExit) as cm:
            self.inst.wait_back()
        self.assertIn("previous one", str(cm.exception.code))

    def test_fallback_image_is_not_confirmed(self):
        r = self.inst.r
        r.files.update({self.KEY: b"/kernel6/rootfs.sqfs.old\n", "/mnt/data/kernel6/rootfs.sqfs": b"rootfs-new"})
        with self.assertRaises(SystemExit):
            self.inst.wait_back()


class FirstSwitch(Base):
    """probe() on stock, then wait_back() on the 6.18 system that booted (k6 changes place)."""
    KEY = "/sys/class/block/loop*/loop/backing_file"

    def setUp(self):
        super().setUp()
        p = mock.patch.object(irk.time, "sleep")
        p.start()
        self.addCleanup(p.stop)

    def test_switch_from_stock_is_confirmed(self):
        r = self.inst.r = FakeRemote({"/data/init.sh": b"[ -f /data/factory_reset_pending ]"})
        self.inst.probe()
        self.assertEqual((self.inst.mode, self.inst.k6), (irk.STOCK, "/kernel6"))
        # the boot: data volume at /mnt/data, .new promoted, mark set
        r.release = "6.18.65-harmony"
        r.files.update({self.KEY: b"/kernel6/rootfs.sqfs\n", "/mnt/data/kernel6/rootfs.sqfs": b"rootfs-new",
                        **{f"/mnt/data/kernel6/{f}": b"" for f in irk.CONFIRM_FILES}})
        self.inst.wait_back()
        self.assertFalse(set(r.files) & {f"/mnt/data/kernel6/{f}" for f in irk.CONFIRM_FILES})

    def test_stock_under_ubootng_keeps_it_and_writes_linux(self):
        """the way back to stock kept U-Boot-NG, which starts the stock kernel from "linux": the switch
        back to 6.18 writes "linux", never "kernel" (read with the UBI nodes the stock system lacks)"""
        r = NgRemote({"/data/init.sh": b"[ -f /data/factory_reset_pending ]",
                      "/dev/ubi0_0": uimage("U-Boot-NG v2026.10 remote")}, release="2.6.37-ge384483")
        r.vols["linux"] = "/dev/ubi0_7"
        self.inst.r = r
        self.inst.probe()
        self.assertEqual(self.inst.mode, irk.STOCK)
        self.assertTrue(self.inst.ng)
        self.assertEqual(self.inst.kvol, "linux")
        read = next(i for i, c in enumerate(r.log) if "skip=32" in c)
        self.assertEqual(r.log[read - 1], irk.MKNODS_CMD)
        self.assertEqual(r.log[read + 1], irk.UNMKNODS_CMD)
        self.assertTrue(r.log[read].startswith("/data/busybox dd if=/dev/ubi0_0"))

    def test_stock_with_a_stock_kernel_is_no_ubootng(self):
        r = NgRemote({"/data/init.sh": b"[ -f /data/factory_reset_pending ]",
                      "/dev/ubi0_0": uimage("Linux-2.6.37-ge384483")}, release="2.6.37-ge384483")
        r.vols["linux"] = "/dev/ubi0_7"   # left by a cut install
        self.inst.r = r
        self.inst.probe()
        self.assertFalse(self.inst.ng)
        self.assertEqual(self.inst.kvol, "kernel")

    def test_old_init_sh_refused(self):
        self.inst.r = FakeRemote({"/data/init.sh": b"old"})
        with self.assertRaises(SystemExit) as cm:
            self.inst.probe()
        self.assertIn("Nothing was changed", str(cm.exception.code))

    def test_rerun_of_an_image_that_fell_back_to_old_refused(self):
        self.inst.r = FakeRemote({"/data/init.sh": b"factory_reset_pending", self.KEY: b"/x/rootfs.sqfs.old\n",
                                  "/mnt/data/kernel6/rootfs.sqfs": b"rootfs-new"}, release="6.18.65-harmony")
        with self.assertRaises(SystemExit) as cm:
            self.inst.probe()
        self.assertIn("rootfs.sqfs.old", str(cm.exception.code))

    def test_rerun_of_an_image_that_failed_refused(self):
        self.inst.r = FakeRemote({"/data/init.sh": b"factory_reset_pending", self.KEY: b"/x/rootfs.sqfs.old\n",
                                  "/mnt/data/kernel6/rootfs.sqfs.failed": b"rootfs-new"}, release="6.18.65-harmony")
        with self.assertRaises(SystemExit) as cm:
            self.inst.probe()
        self.assertIn("rootfs.sqfs.failed", str(cm.exception.code))


class CutKernelRerun(Base):
    def test_backup_takes_the_kept_kernel_instead_of_the_cut_volume(self):
        self.inst.mode, self.inst.k6 = irk.STOCK, "/kernel6"
        self.inst.vols = {"kernel": ("/dev/ubi0_0", 10), "kernel2": ("/dev/ubi0_1", 10)}
        img = uimage("Linux-2.6.37-ge384483")
        self.inst.r = FakeRemote({"/dev/ubi0_0": b"cut", "/dev/ubi0_1": img, "/kernel6/stock.uImage": img},
                                 unreadable=("/dev/ubi0_0",))
        bk = self.inst.backup(kept=True)
        self.assertEqual((bk / "ubi0_0-kernel.img").read_bytes(), img)
        self.assertEqual(rrk.backup_kernel(bk), img)

    def test_failure_message_names_kernel2_only_when_written(self):
        self.inst.mode, self.inst.bb = irk.STOCK, "/data/busybox "
        self.inst.r = FakeRemote(ubi_fails=True)
        with self.assertRaises(SystemExit) as cm:
            self.inst.write_kernel()
        self.assertIn("--no-backup", str(cm.exception.code))
        self.assertIn("Do not restart", str(cm.exception.code))
        self.inst.fallback = True
        with self.assertRaises(SystemExit) as cm:
            self.inst.write_kernel()
        self.assertIn("U-Boot boots the stock kernel", str(cm.exception.code))


class RollbackOnStock(unittest.TestCase):
    def test_a_cut_or_6_18_kernel_volume_is_not_stock(self):
        self.assertTrue(rrk.is_stock_kernel(uimage("Linux-2.6.37-ge384483", pad=10)))
        self.assertFalse(rrk.is_stock_kernel(uimage("Linux-6.18.65-harmony")))
        self.assertFalse(rrk.is_stock_kernel(b"\xff" * 200))
        self.assertFalse(rrk.is_stock_kernel(uimage("Linux-2.6.37-ge384483")[:100]))


def remote_bundle(platform: str | None = None, skip: str = "") -> bytes:
    """A remote release bundle (.tar.gz bytes) with bin/ as release.yml packs it."""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tar:
        files = {f"./bin/{n}": b"\x7fELF" + n.encode() for n in rrk.RUNTIME_FILES + ("dropbear",) if n != skip}
        files["./init.sh"] = b"#!/bin/sh\n"
        if platform:
            files["./bin/platform"] = platform.encode() + b"\n"
        for name, data in files.items():
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
    return buf.getvalue()


class RollbackRemote(FakeRemote):
    """A remote on 6.18 that comes back on the stock kernel after the restart."""

    def run(self, cmd: str, check: bool = True, timeout: int = 600) -> str:
        if cmd == "printf 'v4\\n' > /data/platform":
            self.log.append(cmd)
            self.files["/data/platform"] = b"v4\n"
            return ""
        if "reboot" in cmd:
            self.release = "2.6.37-ge384483"
        return super().run(cmd, check, timeout)


class UserKey(Base):
    """The new image's dropbear takes Ed25519 keys only: no install without one."""

    def test_rsa_only_refused_before_anything_changes(self):
        r = self.inst.r = FakeRemote({irk.AUTHORIZED_KEYS: b"ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQ me\n"})
        with self.assertRaises(SystemExit) as e:
            self.inst.check_user_key()
        self.assertIn("Ed25519", str(e.exception))
        self.assertIn("Nothing was changed", str(e.exception))
        self.assertEqual(r.pushed, [])

    def test_no_file_refused(self):
        self.inst.r = FakeRemote()
        with self.assertRaises(SystemExit):
            self.inst.check_user_key()

    def test_ed25519_key_passes(self):
        self.inst.r = FakeRemote({irk.AUTHORIZED_KEYS: b"ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI" + b"A" * 43 + b" me\n"})
        self.inst.check_user_key()

    def test_patterns_are_the_hubs(self):
        sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "build"))
        import deploy_hub  # noqa: E402
        self.assertEqual(irk.ED25519_KEY_SKIP, deploy_hub.ED25519_KEY_SKIP)
        self.assertEqual(irk.ED25519_KEY_LINE, deploy_hub.ED25519_KEY_LINE)


class StaticFallback(Base):
    """A shared-library /data/remote_ui gets a static fallback before another image goes in."""

    def setUp(self):
        super().setUp()
        (pathlib.Path(self.tmp.name) / "remote_ui").write_bytes(b"\x7fELF static")

    def test_shared_remote_ui_without_fallback_gets_the_bundles_static_one(self):
        r = self.inst.r = FakeRemote({"/data/remote_ui": b"\x7fELF..../lib/ld-uClibc.so.0\0"})
        self.inst.keep_static_fallback()
        self.assertEqual(r.files["/data/remote_ui.static"], b"\x7fELF static")
        self.assertIn("/data/remote_ui.static", r.executable)

    def test_existing_fallback_kept(self):
        r = self.inst.r = FakeRemote({"/data/remote_ui": b"\x7fELF..../lib/ld-uClibc.so.0\0",
                                      "/data/remote_ui.static": b"older static"})
        r.executable.add("/data/remote_ui.static")
        self.inst.keep_static_fallback()
        self.assertEqual(r.files["/data/remote_ui.static"], b"older static")
        self.assertEqual(r.pushed, [])

    def test_static_remote_ui_needs_none(self):
        r = self.inst.r = FakeRemote({"/data/remote_ui": b"\x7fELF static build"})
        self.inst.keep_static_fallback()
        self.assertNotIn("/data/remote_ui.static", r.files)

    def test_not_on_the_stock_system(self):
        self.inst.mode = irk.STOCK
        r = self.inst.r = FakeRemote({"/data/remote_ui": b"\x7fELF..../lib/ld-uClibc.so.0\0"})
        self.inst.keep_static_fallback()
        self.assertNotIn("/data/remote_ui.static", r.files)


class MainRun(Base):
    """main() on a fake remote that runs the 6.18 system (run_main)"""

    ED25519 = b"ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI" + b"A" * 43 + b" me\n"
    remote_cls = FakeRemote

    def run_main(self, keys: bytes, *args: str, files: dict[str, bytes] | None = None) -> FakeRemote:
        """main() on a 6.18 remote with files on top of its own; self.out: what it printed, with RESTART and
        BACK where it restarted the remote and saw it back"""
        d = pathlib.Path(self.tmp.name)
        (d / "tools").mkdir()
        (d / "build").mkdir()
        (d / "build" / "kernel6_remote").mkdir()
        (d / "remote" / "bin").mkdir(parents=True)
        for n in ("init", "usb_gadget.sh", "layout.sh"):
            shutil.copy(d / n, d / "build" / "kernel6_remote" / n)
        for n in ("busybox", "dropbearmulti_musl"):
            shutil.copy(d / n, d / "remote" / "bin" / n)
        shutil.copy(d / "factory_reset.sh", d / "remote" / "factory_reset.sh")
        (d / "remote" / "bin" / "remote_ui").write_bytes(b"\x7fELF static")
        r = self.remote_cls({irk.AUTHORIZED_KEYS: keys, "/data/init.sh": b"factory_reset_pending",
                             "/data/remote_ui": b"\x7fELF..../lib/ld-uClibc.so.0\0",
                             "/sys/class/block/loop*/loop/backing_file": b"/kernel6/rootfs.sqfs\n",
                             **(files or {})},
                            release="6.18.65-harmony")
        self.out = io.StringIO()
        with mock.patch.object(irk, "HERE", d / "tools"), mock.patch.object(irk, "Remote", lambda *a: r), \
                mock.patch.object(irk, "find_key", lambda k: None), \
                mock.patch.object(irk.ssh_hostkeys, "require_known_hosts", lambda: None), \
                mock.patch.object(irk.Installer, "restart", lambda s, first="": print("RESTART")), \
                mock.patch.object(irk.Installer, "wait_back", lambda s: print("BACK")), \
                mock.patch.object(sys, "argv", ["install_remote_kernel6.py", "--yes", "--files", str(d / "out"), *args]), \
                contextlib.redirect_stdout(self.out):
            try:
                irk.main()
            finally:
                self.r = r
        return r

    def current_system(self) -> dict[str, bytes]:
        """The remote's files when it runs this release's 6.18 system"""
        d = pathlib.Path(self.tmp.name)
        return {"/dev/ubi0_0": (d / "out" / "harmony-remote.uImage").read_bytes() + b"\xff" * 50,
                "/mnt/data/kernel6/rootfs.sqfs": b"rootfs-new"}


class ToolMain(MainRun):
    """main() itself on a remote that runs the 6.18 system: the key check stops it before any
    change, and a shared-library remote_ui has its static fallback before the image is staged."""

    def test_a_remote_on_this_system_is_neither_written_nor_restarted(self):
        """Issue #805, section 9"""
        r = self.run_main(self.ED25519, files=self.current_system())
        self.assertFalse(any("ubiupdatevol /dev/ubi0_0" in c for c in r.log))
        self.assertNotIn("RESTART", self.out.getvalue())
        self.assertIn(irk.SYSTEM_CURRENT, self.out.getvalue())
        self.assertNotIn(irk.uncut.START, self.out.getvalue())

    def test_force_writes_and_restarts_all_the_same(self):
        r = self.run_main(self.ED25519, "--force", files=self.current_system())
        self.assertTrue(any("ubiupdatevol /dev/ubi0_0" in c for c in r.log))
        self.assertIn("RESTART", self.out.getvalue())

    def test_from_the_kernel_write_to_the_remote_back_nothing_stops_it(self):
        self.run_main(self.ED25519)
        lines = self.out.getvalue().splitlines()
        start = next(i for i, ln in enumerate(lines) if ln.startswith(irk.uncut.START))
        self.assertLess(start, lines.index('=== Writing the 6.18 kernel to the "kernel" volume ==='))
        self.assertLess(lines.index("BACK"), lines.index("Done."))
        self.assertLess(lines.index("Done."), lines.index(irk.uncut.END))

    def test_a_grow_mark_left_by_an_earlier_run_goes_first(self):
        r = self.run_main(self.ED25519, files={irk.GROW_MARK: b"old.tar\n", **self.current_system()})
        self.assertNotIn(irk.GROW_MARK, r.files)
        self.assertLess(r.log.index(f"rm -f {irk.GROW_MARK}; true"), r.log.index("uname -r"), "before the probe")

    def test_a_pending_copy_goes_back_first_then_a_forced_install(self):
        backups = pathlib.Path(self.tmp.name) / "bk"
        (backups / irk.DATA_COPIES).mkdir(parents=True)
        (backups / irk.DATA_COPIES / "x.tar").write_bytes(b"")
        put = []
        with mock.patch.object(irk, "backup_folder", return_value=backups), \
                mock.patch.object(irk.Installer, "restore_data", autospec=True,
                                  side_effect=lambda inst, tar: put.append((tar.name, len(inst.r.log)))):
            r = self.run_main(self.ED25519, files={irk.RESTORE_MARK: b"x.tar\n", **self.current_system()})
        self.assertEqual([n for n, _ in put], ["x.tar"])
        self.assertLessEqual(put[0][1], r.log.index("uname -r"), "before the probe")
        self.assertTrue(any("ubiupdatevol /dev/ubi0_0" in c for c in r.log), "forced: the system written again")

    def test_rsa_key_only_stops_before_any_change(self):
        with self.assertRaises(SystemExit) as e:
            self.run_main(b"ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQ me\n")
        self.assertIn("no Ed25519 key", str(e.exception))
        self.assertEqual(self.r.pushed, [])

    def test_static_fallback_before_the_image(self):
        r = self.run_main(self.ED25519)
        self.assertEqual(r.files["/data/remote_ui.static"], b"\x7fELF static")
        fallback = next(i for i, p in enumerate(r.pushed) if "remote_ui.static" in p)
        image = next(i for i, p in enumerate(r.pushed) if "rootfs.sqfs" in p)
        self.assertLess(fallback, image)

    def upper_check(self, *args: str) -> list[tuple[bool, bool]]:
        """(keep, kernel written before) of each clear_stale_upper call of a run"""
        calls = []
        with mock.patch.object(irk.Installer, "clear_stale_upper", autospec=True,
                               side_effect=lambda inst, keep: calls.append(
                                   (keep, any("ubiupdatevol" in c for c in inst.r.log)))):
            self.run_main(self.ED25519, *args)
        return calls

    def test_upper_layer_checked_after_the_kernel_write(self):
        self.assertEqual(self.upper_check(), [(False, True)])

    def test_keep_upper_reaches_the_check(self):
        self.assertEqual(self.upper_check("--keep-upper"), [(True, True)])


class NgRemote(FakeRemote):
    """A 6.18 remote with its UBI volumes by name (kernel /dev/ubi0_0, kernel2 /dev/ubi0_1, cache), and
    "linux" (/dev/ubi0_7) once layout.sh made it; bootargs: what U-Boot gave the running kernel."""

    def __init__(self, files=None, **kw):
        super().__init__(files, **kw)
        self.vols = {"kernel": "/dev/ubi0_0", "kernel2": "/dev/ubi0_1", "cache": "/dev/ubi0_4"}
        self.layout_fails = False
        self.bootargs = "mem=64M console=ttyS2,115200n8 ubootng=1"

    def run(self, cmd: str, check: bool = True, timeout: int = 600) -> str:
        if cmd == irk.VOLUMES_CMD:
            self.log.append(cmd)
            return "".join(f"{dev.rsplit('/', 1)[1]} {name} {24 * 126976} 253:1\n" for name, dev in self.vols.items())
        if re.fullmatch(r"sh '\S+/layout\.sh' ubootng 2>&1; echo \"rc=\$\?\"", cmd):
            self.log.append(cmd)
            if self.layout_fails:
                return "layout: no room for the linux volume\nrc=1\n"
            self.vols["linux"] = "/dev/ubi0_7"
            return "layout: U-Boot-NG volumes: cache 40 LEBs, linux 24 LEBs, 217 free\nrc=0\n"
        if m := re.match(r"dd if=(\S+) bs=64 count=1 2>/dev/null \| dd bs=1 skip=32 count=32 2>/dev/null \| tr", cmd):
            self.log.append(cmd)
            return self.files.get(m[1], b"")[32:64].rstrip(b"\0").decode(errors="replace") + "\n"
        if cmd.startswith("cat /sys/firmware/devicetree/base/chosen/u-boot,bootargs"):
            self.log.append(cmd)
            return self.bootargs
        return super().run(cmd, check, timeout)


class UBootNG(MainRun):
    """--uboot-ng: the U-Boot-NG volumes, the 6.18 kernel to "linux", then U-Boot-NG to "kernel"; and
    updates under U-Boot-NG"""

    remote_cls = NgRemote
    STOCK_IMG = uimage("Linux-2.6.37-ge384483")
    IMAGE = uimage("U-Boot-NG v2026.10 remote", b"u" * 300)

    def setUp(self):
        super().setUp()
        (pathlib.Path(self.tmp.name) / "out" / irk.UBOOTNG_IMAGE).write_bytes(self.IMAGE)

    def kernel(self) -> bytes:
        return (pathlib.Path(self.tmp.name) / "out" / "harmony-remote.uImage").read_bytes()

    def system(self, ng: bool = False, kernel: bytes | None = None) -> dict[str, bytes]:
        """A 6.18 remote of this release with the stock kernel kept (kernel2 and kernel6/stock.uImage);
        with ng, U-Boot-NG in "kernel" and the kernel (default: this one) in "linux"."""
        k = self.kernel() if kernel is None else kernel
        files = {"/mnt/data/kernel6/rootfs.sqfs": b"rootfs-new",
                 "/mnt/data/kernel6/stock.uImage": self.STOCK_IMG,
                 "/mnt/data/kernel6/stock.uImage.md5": md5(self.STOCK_IMG).encode() + b"\n",
                 "/dev/ubi0_1": self.STOCK_IMG + b"\xff" * 20}
        if ng:
            files.update({"/dev/ubi0_0": self.IMAGE + b"\xff" * 20, "/dev/ubi0_7": k + b"\xff" * 20})
        else:
            files["/dev/ubi0_0"] = k + b"\xff" * 20
        return files

    def writes(self) -> list[str]:
        return [c.split()[1] for c in self.r.log if c.startswith("ubiupdatevol ")]

    def run_ng(self, *args: str, files: dict[str, bytes], prepare=None) -> NgRemote:
        """run_main with the volumes of files' state ("linux" there when "kernel" holds U-Boot-NG)"""
        def remote(*a, **kw):
            r = NgRemote(*a, **kw)
            if r.files.get("/dev/ubi0_0", b"").startswith(self.IMAGE):
                r.vols["linux"] = "/dev/ubi0_7"
            if prepare:
                prepare(r)
            return r
        with mock.patch.object(self, "remote_cls", remote):
            return self.run_main(self.ED25519, *args, files=files)

    def test_layout_then_kernel_to_linux_then_ubootng(self):
        r = self.run_ng("--uboot-ng", files=self.system())
        layout = next(i for i, c in enumerate(r.log) if "layout.sh' ubootng" in c)
        linux = r.log.index("ubiupdatevol /dev/ubi0_7 /tmp/k6.uImage 2>&1; echo \"rc=$?\"")
        boot = r.log.index("ubiupdatevol /dev/ubi0_0 /tmp/ubootng.uImage 2>&1; echo \"rc=$?\"")
        self.assertLess(layout, linux)
        self.assertLess(linux, boot)
        self.assertEqual(r.files["/dev/ubi0_7"], self.kernel())
        self.assertEqual(r.files["/dev/ubi0_0"], self.IMAGE)
        out = self.out.getvalue()
        self.assertIn("RESTART", out)
        lines = out.splitlines()
        start = next(i for i, ln in enumerate(lines) if ln.startswith(irk.uncut.START))
        self.assertLess(lines.index('=== U-Boot-NG volumes: a small cache, "linux" for the 6.18 kernel, "ngboot" ==='), start)
        self.assertLess(start, lines.index('=== Writing the 6.18 kernel to the "linux" volume ==='))
        self.assertIn("/mnt/data/kernel6/layout.sh", r.files)

    def test_failed_layout_writes_nothing(self):
        with self.assertRaises(SystemExit) as e:
            self.run_ng("--uboot-ng", files=self.system(), prepare=lambda r: setattr(r, "layout_fails", True))
        self.assertIn("U-Boot-NG volumes could not be made", str(e.exception))
        self.assertEqual(self.writes(), [])
        self.assertNotIn("RESTART", self.out.getvalue())

    def test_needs_the_stock_kernel_in_kernel2(self):
        files = self.system()
        del files["/mnt/data/kernel6/stock.uImage.md5"]
        with self.assertRaises(SystemExit) as e:
            self.run_ng("--uboot-ng", files=files)
        self.assertIn("kernel2", str(e.exception))
        self.assertEqual(self.writes(), [])

    def test_installed_and_current_writes_nothing(self):
        self.run_ng("--uboot-ng", files=self.system(ng=True))
        self.assertEqual(self.writes(), [])
        self.assertNotIn("RESTART", self.out.getvalue())
        self.assertIn("U-Boot-NG starts this remote", self.out.getvalue())

    def test_update_under_ubootng_writes_linux_only(self):
        self.run_ng(files=self.system(ng=True, kernel=uimage("Linux-6.18.64-harmony")))
        self.assertEqual(self.writes(), ["/dev/ubi0_7"])
        self.assertEqual(self.r.files["/dev/ubi0_7"], self.kernel())
        self.assertTrue(self.r.files["/dev/ubi0_0"].startswith(self.IMAGE))
        self.assertIn("RESTART", self.out.getvalue())

    def test_newer_ubootng_only(self):
        older = uimage("U-Boot-NG v2026.07 remote", b"o" * 300)
        files = self.system(ng=True)
        files["/dev/ubi0_0"] = older

        def prepare(r):
            r.vols["linux"] = "/dev/ubi0_7"
        self.run_ng("--uboot-ng", files=files, prepare=prepare)
        self.assertEqual(self.writes(), ["/dev/ubi0_0"])
        self.assertEqual(self.r.files["/dev/ubi0_0"], self.IMAGE)
        # layout.sh ubootng runs again: it adds what an older layout lacks ("ngboot"), else nothing
        self.assertTrue(any("layout.sh' ubootng" in c for c in self.r.log))

    def grown(self, *args: str, ng: bool = False) -> int:
        calls = []
        with mock.patch.object(irk.Installer, "grow_data", autospec=True, side_effect=lambda inst: calls.append(1)):
            self.run_ng("--uboot-ng", *args, files=self.system(ng=ng))
        return len(calls)

    def test_data_grows_after_the_install_and_on_a_current_system(self):
        self.assertEqual(self.grown(), 1)
        self.tearDown()
        self.setUp()
        self.assertEqual(self.grown(ng=True), 1)

    def test_keep_data_size_leaves_the_volume(self):
        self.assertEqual(self.grown("--keep-data-size"), 0)
        self.tearDown()
        self.setUp()
        self.assertEqual(self.grown("--keep-data-size", ng=True), 0)

    def test_ubootng_too_large_for_kernel_is_refused(self):
        self.inst.ubootng = pathlib.Path(self.tmp.name) / "out" / irk.UBOOTNG_IMAGE
        self.inst.vols = {"kernel": ("/dev/ubi0_0", len(self.IMAGE) - 1)}
        with self.assertRaises(SystemExit) as e:
            self.inst.check_ubootng()
        self.assertIn("does not fit", str(e.exception))

    def test_kernel_too_large_for_linux_is_refused(self):
        r = NgRemote({}, release="6.18.65-harmony")
        r.vols = {"kernel": "/dev/ubi0_0"}
        self.inst.r = r
        with mock.patch.object(irk, "parse_volumes", return_value={"linux": ("/dev/ubi0_7", 10)}), \
                contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaises(SystemExit) as e:
                self.inst.ubootng_layout()
        self.assertIn("does not fit the \"linux\" volume", str(e.exception))
        self.assertFalse(self.inst.to_ng)

    def test_stock_under_ubootng_without_its_kept_kernel_is_refused(self):
        """under U-Boot-NG "kernel" holds U-Boot-NG: without the kept stock kernel there is none to back up"""
        def probe(inst):
            inst.mode, inst.ng, inst.k6 = irk.STOCK, True, "/kernel6"
        with mock.patch.object(irk.Installer, "probe", autospec=True, side_effect=probe), \
                mock.patch.object(irk.Installer, "stock_kernel_kept", return_value=False), \
                mock.patch.object(irk.Installer, "switch_backup") as backup:
            with self.assertRaises(SystemExit) as e:
                self.run_ng(files=self.system(ng=True))
        self.assertIn("stock under U-Boot-NG", str(e.exception))
        backup.assert_not_called()
        self.assertEqual(self.writes(), [])

    def test_refused_on_the_stock_system(self):
        self.inst.mode, self.inst.ubootng = irk.STOCK, pathlib.Path(self.tmp.name) / "out" / irk.UBOOTNG_IMAGE
        with self.assertRaises(SystemExit) as e:
            self.inst.check_ubootng()
        self.assertIn("switch first", str(e.exception))

    def test_refuses_another_image(self):
        other = pathlib.Path(self.tmp.name) / "hub.uImage"
        other.write_bytes(uimage("U-Boot-NG v2026.10 hub"))
        self.inst.ubootng = other
        with self.assertRaises(SystemExit) as e:
            self.inst.check_ubootng()
        self.assertIn("not U-Boot-NG for the remotes", str(e.exception))

    def wait_back(self, bootargs: str):
        r = NgRemote({"/mnt/data/kernel6/rootfs.sqfs": b"rootfs-new",
                      "/sys/class/block/loop*/loop/backing_file": b"/kernel6/rootfs.sqfs\n"},
                     release="6.18.65-harmony")
        r.bootargs = bootargs
        self.inst.r, self.inst.to_ng = r, True
        with mock.patch.object(irk.time, "sleep", lambda s: None), contextlib.redirect_stdout(io.StringIO()) as out:
            self.inst._wait_back()
        return out.getvalue()

    def test_back_through_ubootng(self):
        self.assertIn("started by U-Boot-NG", self.wait_back("mem=64M console=ttyS2 ubootng=1"))

    def test_back_without_ubootng_is_an_error(self):
        with self.assertRaises(SystemExit) as e:
            self.wait_back("mem=64M console=ttyS2")
        self.assertIn("U-Boot-NG did not start it", str(e.exception))


class NgRollbackRemote(RollbackRemote):
    """A remote under U-Boot-NG ("linux" there) for the rollback; layout_rc: what layout.sh back ends with"""

    layout_rc = 0

    def run(self, cmd: str, check: bool = True, timeout: int = 600) -> str:
        if cmd == irk.VOLUMES_CMD:
            self.log.append(cmd)
            return "ubi0_0 kernel 4096 253:1\nubi0_1 kernel2 4096 253:2\nubi0_7 linux 4096 253:8\n"
        if "layout.sh back" in cmd:
            self.log.append(cmd)
            return f"layout: stock under U-Boot-NG: cache 256 LEBs, linux 24 LEBs, 0 free\nrc={self.layout_rc}\n"
        return super().run(cmd, check, timeout)


class RollbackUBootNG(unittest.TestCase):
    """Under U-Boot-NG it stays in "kernel": the stock kernel replaces the 6.18 kernel in "linux", then
    the stock system's cache comes back (layout.sh back)"""
    UBOOTNG = uimage("U-Boot-NG v2026.10 remote")

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = pathlib.Path(self.tmp.name)
        (self.d / "bk").mkdir()
        self.stock = uimage("Linux-2.6.37-ge384483")
        (self.d / "bk" / "ubi0_0-kernel.img").write_bytes(self.stock + b"\xff" * 10)

    def rollback(self, layout_rc: int = 0, release: str = "6.18.65-harmony",
                 linux: bytes | None = None) -> tuple[NgRollbackRemote, str]:
        r = NgRollbackRemote({"/dev/ubi0_0": self.UBOOTNG,
                              "/dev/ubi0_7": linux if linux is not None else uimage("Linux-6.18.65-harmony")},
                             release=release)
        r.layout_rc = layout_rc
        argv = ["rollback_remote_kernel6.py", "--backup", str(self.d / "bk"), "--yes"]
        with mock.patch.object(sys, "argv", argv), mock.patch.object(rrk, "Remote", return_value=r), \
                mock.patch.object(rrk, "find_key", return_value=None), \
                mock.patch.object(rrk.ssh_hostkeys, "require_known_hosts"), \
                mock.patch.object(rrk.time, "sleep"), contextlib.redirect_stdout(io.StringIO()) as out:
            rrk.main()
        return r, out.getvalue()

    def test_stock_kernel_to_linux_ubootng_stays_then_cache_then_restart(self):
        r, out = self.rollback()
        self.assertEqual(r.files["/dev/ubi0_7"], self.stock)
        self.assertEqual(r.files["/dev/ubi0_0"], self.UBOOTNG, "U-Boot-NG stays")
        self.assertFalse(any(c.startswith("ubiupdatevol /dev/ubi0_0") for c in r.log))
        write = next(i for i, c in enumerate(r.log) if c.startswith("ubiupdatevol /dev/ubi0_7"))
        layout = next(i for i, c in enumerate(r.log) if "layout.sh back" in c)
        restart = next(i for i, c in enumerate(r.log) if "reboot" in c)
        self.assertLess(write, layout)
        self.assertLess(layout, restart)
        self.assertIn("LAYOUT_BB='' sh /mnt/data/kernel6/layout.sh back", r.log[layout])
        self.assertIn("stock under U-Boot-NG: cache 256 LEBs", out)
        self.assertIn("U-Boot-NG starts this remote: it stays", out)
        self.assertIn("Done", out)

    def test_a_failed_layout_only_warns(self):
        r, out = self.rollback(layout_rc=1)
        self.assertIn("the stock volumes were not restored", out)
        self.assertIn("Done", out)

    def test_on_the_stock_system_with_the_stock_busybox_prefix_and_nodes(self):
        # stock from "kernel2", "linux" holding no stock kernel: /data/busybox has the UBI applets
        r, out = self.rollback(release="2.6.37-ge384483")
        layout = next(i for i, c in enumerate(r.log) if "layout.sh back" in c)
        self.assertIn("LAYOUT_BB='/data/busybox ' sh /kernel6/layout.sh back", r.log[layout])
        self.assertEqual(r.log[layout - 1], irk.MKNODS_CMD)
        self.assertEqual(r.log[layout + 1], irk.UNMKNODS_CMD)
        self.assertEqual(r.files["/dev/ubi0_0"], self.UBOOTNG)

    def test_stock_under_ubootng_already_is_refused(self):
        with self.assertRaises(SystemExit) as cm:
            self.rollback(release="2.6.37-ge384483", linux=self.stock + b"\xff" * 10)
        self.assertIn("runs the stock kernel already", str(cm.exception))


class RollbackRuntime(unittest.TestCase):
    """A remote on v4-time64 programs gets the v4 ones back before its kernel is written."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = pathlib.Path(self.tmp.name)
        (self.d / "bk").mkdir()
        (self.d / "bk" / "ubi0_0-kernel.img").write_bytes(uimage("Linux-2.6.37-ge384483", pad=10))

    def rollback(self, platform: bytes | None, *args: str, release: str = "6.18.65-harmony") -> RollbackRemote:
        files = {"/data/remote_ui": b"t64-ui", "/data/remote_ui.bak": b"t64-ui-old", "/data/busybox": b"t64-bb",
                 "/data/remote_ui.static": b"t64-ui-static",
                 "/dev/ubi0_0": b"\xff" * 200}   # the kernel volume: cut
        if platform is not None:
            files["/data/platform"] = platform
        r = RollbackRemote(files, release=release)
        argv = ["rollback_remote_kernel6.py", "--backup", str(self.d / "bk"), "--yes", *args]
        with mock.patch.object(sys, "argv", argv), mock.patch.object(rrk, "Remote", return_value=r), \
                mock.patch.object(rrk, "find_key", return_value=None), \
                mock.patch.object(rrk.ssh_hostkeys, "require_known_hosts"), \
                mock.patch.object(rrk.time, "sleep"):
            try:
                rrk.main()
            finally:
                self.log = r.log
        return r

    def test_time64_remote_gets_the_bundles_v4_programs_first(self):
        (self.d / "b.tar.gz").write_bytes(remote_bundle())   # a 4.0.x bundle: no bin/platform
        r = self.rollback(b"v4-time64\n", "--runtime", str(self.d / "b.tar.gz"))
        for n in rrk.RUNTIME_FILES:
            self.assertEqual(r.files[f"/data/{n}"], b"\x7fELF" + n.encode())
            # init.sh starts no remote_ui that is not executable: chmod, then the rename
            self.assertIn(f"/data/{n}", r.executable, f"{n} is executable")
            self.assertNotIn(f"/data/{n}", r.pushed, f"{n} is written only by the rename")
        self.assertEqual(r.files["/data/platform"], b"v4\n")
        self.assertNotIn("/data/remote_ui.bak", r.files, "no time64 fallback left for the stock kernel")
        self.assertNotIn("/data/remote_ui.static", r.files, "no time64 static fallback left either")
        self.assertNotIn("/data/dropbear", r.files)
        first_write = next(i for i, c in enumerate(self.log) if "ubiupdatevol" in c)
        self.assertGreater(first_write, self.log.index("printf 'v4\\n' > /data/platform"))

    def test_on_stock_the_nodes_are_made_again_with_the_v4_busybox(self):
        # stock from kernel2 after a cut write: MKNODS_CMD ran the v4-time64 /data/busybox first
        (self.d / "b.tar.gz").write_bytes(remote_bundle())
        r = self.rollback(b"v4-time64\n", "--runtime", str(self.d / "b.tar.gz"), release="2.6.37-ge384483")
        busybox_in = self.log.index("chmod 755 '/data/busybox.tmp' && mv -f '/data/busybox.tmp' '/data/busybox'")
        write = next(i for i, c in enumerate(self.log) if "ubiupdatevol" in c)
        again = [i for i, c in enumerate(self.log) if c == rrk.MKNODS_CMD and busybox_in < i < write]
        self.assertTrue(again, "MKNODS_CMD after the v4 BusyBox, before the kernel write")
        self.assertEqual(r.files["/dev/ubi0_0"][:4], uimage("Linux-2.6.37-ge384483")[:4])
        self.assertIn("/data/busybox", r.executable)

    def test_folder_bundle_with_v4_platform(self):
        (self.d / "f" / "bin").mkdir(parents=True)
        for n in rrk.RUNTIME_FILES:
            (self.d / "f" / "bin" / n).write_bytes(b"\x7fELF" + n.encode())
        (self.d / "f" / "bin" / "platform").write_text("v4\n")
        self.assertEqual(set(rrk.runtime_files(self.d / "f", "f")), set(rrk.RUNTIME_FILES))

    def test_unusable_bundles_change_nothing(self):
        for bundle, why in ((remote_bundle("v4-time64"), "v4-time64 build"),
                            (remote_bundle(skip="remote_sync"), "no bin/remote_sync"),
                            (b"not a tar", "no remote release bundle")):
            (self.d / "b.tar.gz").write_bytes(bundle)
            with self.assertRaises(SystemExit) as cm:
                self.rollback(b"v4-time64\n", "--runtime", str(self.d / "b.tar.gz"))
            self.assertIn(why, str(cm.exception.code))
            self.assertIn("Nothing was changed", str(cm.exception.code))
            self.assertFalse([c for c in self.log if "ubiupdatevol" in c or "mv -f" in c])

    def test_v4_remote_downloads_nothing(self):
        for platform in (b"v4\n", None):
            with mock.patch.object(rrk, "download", side_effect=AssertionError("downloaded")):
                r = self.rollback(platform)
            self.assertEqual(r.files["/data/remote_ui"], b"t64-ui")
            self.assertEqual(r.files["/data/remote_ui.bak"], b"t64-ui-old", "a v4 remote keeps its fallback")

    def test_default_is_the_kept_v4_bundle_checked_by_its_sums(self):
        import hashlib as h
        data = remote_bundle()
        base = f"{rrk.RELEASES}/{rrk.STOCK_REMOTE_TAG}"
        good = f"{h.sha256(data).hexdigest()}  harmony-remote-v4.0.0.tar.gz\n"
        other = "1" * 64 + "  harmony-hub-v4.0.0.tar.gz\n"   # other files of the release are skipped
        for sums, ok in ((other + good, True), ("0" * 64 + "  harmony-remote-v4.0.0.tar.gz\n", False)):
            pages = {f"{base}/harmony-remote-v4.0.0.tar.gz": data, f"{base}/sha256sums.txt": sums.encode()}
            with mock.patch.object(rrk, "download", side_effect=pages.__getitem__):
                if ok:
                    r = self.rollback(b"v4-time64\n")
                    self.assertEqual(r.files["/data/platform"], b"v4\n")
                else:
                    with self.assertRaises(SystemExit) as cm:
                        self.rollback(b"v4-time64\n")
                    self.assertIn("sha256sums.txt", str(cm.exception.code))
        # no bundle listed, or two: which one is meant is unknown
        for sums in (other, good + good.replace("v4.0.0", "v4.0.1")):
            with mock.patch.object(rrk, "download", return_value=sums.encode()):
                with self.assertRaises(SystemExit) as cm:
                    self.rollback(b"v4-time64\n")
                self.assertIn("--runtime", str(cm.exception.code))
        # a v4-time64 bundle put there by mistake is refused by its bin/platform
        t64 = remote_bundle(platform="v4-time64")
        pages = {f"{base}/harmony-remote-v4.0.0.tar.gz": t64,
                 f"{base}/sha256sums.txt": f"{h.sha256(t64).hexdigest()}  harmony-remote-v4.0.0.tar.gz\n".encode()}
        with mock.patch.object(rrk, "download", side_effect=pages.__getitem__):
            with self.assertRaises(SystemExit) as cm:
                self.rollback(b"v4-time64\n")
            self.assertIn("stock kernel cannot run", str(cm.exception.code))


INIT = pathlib.Path(__file__).resolve().parent.parent / "build" / "kernel6_remote" / "init"
SH = shutil.which("sh")


@unittest.skipUnless(SH, "no sh")
class InitDecisions(unittest.TestCase):
    """The decision part of /kernel6/init (stock kernel back, revert, promotion) on a fake data
    volume: stubs for mount, reboot, uname and ubiupdatevol (ok, failing before it writes, cut)."""
    RUNNING = uimage("Linux-6.18.65-harmony")
    STOCK_IMG = uimage("Linux-2.6.37-ge384483")

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = pathlib.Path(self.tmp.name)
        self.k = self.d / "kernel6"
        (self.k / "cache").mkdir(parents=True)
        (self.d / "sys" / "ubi0_0").mkdir(parents=True)
        (self.d / "sys" / "ubi0_0" / "name").write_text("kernel\n")
        (self.d / "dev").mkdir()
        self.kernel = self.d / "dev" / "ubi0_0"
        self.kernel.write_bytes(self.RUNNING)
        (self.k / "stock.uImage").write_bytes(self.STOCK_IMG)
        (self.k / "stock.uImage.md5").write_text(md5(self.STOCK_IMG) + "\n")
        (self.d / "bootargs").write_text("")

    def run_init(self, ubi: str = "ok", bootargs: str = "", layout: str = "") -> str:
        """layout: stand-ins for layout.sh's functions (the real init sources layout.sh), if any"""
        (self.d / "bootargs").write_text(bootargs)
        src = INIT.read_bytes().decode().replace("\r\n", "\n")
        part = src[src.index("have_stock_copy() {"):src.index("for img in $K/rootfs.sqfs")]
        part = (part.replace("/sys/class/ubi", f"{self.d.as_posix()}/sys")
                .replace("/dev/${v##*/}", f"{self.d.as_posix()}/dev/${{v##*/}}")
                .replace('[ -c "$dev" ]', '[ -f "$dev" ]')
                .replace("/sys/firmware/devicetree/base/chosen/u-boot,bootargs", f"{self.d.as_posix()}/bootargs"))
        stubs = f"""K={self.k.as_posix()}
say() {{ echo "say: $*"; }}
mount() {{ return 0; }}
umount() {{ return 0; }}
sync() {{ :; }}
reboot() {{ echo REBOOT; exit 0; }}
uname() {{ echo 6.18.65-harmony; }}
ubiupdatevol() {{
    case {ubi} in
    ok) cat "$2" > "$1" ;;
    cut) printf 'cut' > "$1"; return 1 ;;
    *) return 1 ;;
    esac
}}
""" + layout
        script = self.d / "sim.sh"
        script.write_bytes((stubs + part + "echo CONTINUE\n").encode())
        return subprocess.run([SH, script.as_posix()], capture_output=True, text=True, check=True).stdout

    def mark(self, on: bool = True):
        if on:
            (self.k / "rootfs.unconfirmed").write_bytes(b"")
        (self.k / "rootfs.sqfs").write_bytes(b"A")

    def test_unconfirmed_first_switch_goes_back_to_stock(self):
        self.mark()
        out = self.run_init()
        self.assertIn("REBOOT", out)
        self.assertEqual(self.kernel.read_bytes(), self.STOCK_IMG)
        self.assertFalse((self.k / "rootfs.unconfirmed").exists())

    def test_write_failing_before_it_writes_boots_on(self):
        # "kernel" still holds the running 6.18 kernel: a restart would loop
        self.mark()
        out = self.run_init(ubi="fail")
        self.assertNotIn("REBOOT", out)
        self.assertIn("CONTINUE", out)
        self.assertIn("unchanged", out)
        self.assertFalse((self.k / "rootfs.unconfirmed").exists())

    def test_cut_write_keeps_the_mark_and_restarts_to_kernel2(self):
        self.mark()
        out = self.run_init(ubi="cut")
        self.assertIn("REBOOT", out)
        self.assertTrue((self.k / "rootfs.unconfirmed").exists())

    def test_menu_off_with_a_failed_write_disarms_the_reset(self):
        self.mark(on=False)
        out = self.run_init(ubi="fail", bootargs="console=x factoryreset")
        self.assertNotIn("REBOOT", out)
        self.assertIn("no factory reset", out)
        self.assertFalse((self.k / "cache" / "factoryreset").exists())

    def test_menu_off_writes_the_stock_kernel_and_arms_the_reset(self):
        self.mark(on=False)
        out = self.run_init(bootargs="factoryreset")
        self.assertIn("REBOOT", out)
        self.assertEqual(self.kernel.read_bytes(), self.STOCK_IMG)
        self.assertTrue((self.k / "cache" / "factoryreset").exists())

    def test_menu_off_with_a_cut_write_restarts_armed(self):
        self.mark(on=False)
        out = self.run_init(ubi="cut", bootargs="factoryreset")
        self.assertIn("REBOOT", out)
        self.assertTrue((self.k / "cache" / "factoryreset").exists())

    def test_unconfirmed_image_does_not_replace_the_last_good_one(self):
        self.mark()
        (self.k / "rootfs.sqfs.old").write_bytes(b"good")
        (self.k / "rootfs.sqfs.new").write_bytes(b"C")
        self.assertIn("CONTINUE", self.run_init())
        self.assertEqual((self.k / "rootfs.sqfs").read_bytes(), b"C")
        self.assertEqual((self.k / "rootfs.sqfs.old").read_bytes(), b"good")
        self.assertEqual((self.k / "rootfs.sqfs.failed").read_bytes(), b"A")
        self.assertTrue((self.k / "rootfs.unconfirmed").exists())

    def test_confirmed_image_becomes_the_old_one(self):
        self.mark(on=False)
        (self.k / "rootfs.sqfs.old").write_bytes(b"older")
        (self.k / "rootfs.sqfs.new").write_bytes(b"C")
        self.run_init()
        self.assertEqual((self.k / "rootfs.sqfs.old").read_bytes(), b"A")
        self.assertTrue((self.k / "rootfs.unconfirmed").exists())


    # Under U-Boot-NG: "kernel" holds U-Boot-NG, "linux" the running 6.18 kernel, layout.sh's
    # volumes are there; the way back to stock keeps U-Boot-NG and writes "linux"
    UBOOTNG = uimage("U-Boot-NG v2026.10 remote")

    def ng(self) -> pathlib.Path:
        """the U-Boot-NG volumes: U-Boot-NG in "kernel", the 6.18 kernel in "linux" (ubi0_7)"""
        self.kernel.write_bytes(self.UBOOTNG)
        (self.d / "sys" / "ubi0_7").mkdir()
        (self.d / "sys" / "ubi0_7" / "name").write_text("linux\n")
        linux = self.d / "dev" / "ubi0_7"
        linux.write_bytes(self.RUNNING)
        return linux

    def ng_layout(self) -> str:
        return f"""layout_show() {{ echo ubootng; }}
layout_stock_dev() {{ echo {self.d.as_posix()}/dev/ubi0_7; }}
layout_back() {{ echo "layout: stock under U-Boot-NG"; rm -f $K/cache/factoryreset; }}
"""

    def test_ubootng_menu_off_stock_kernel_to_linux_ubootng_stays_reset_armed_again(self):
        linux = self.ng()
        self.mark(on=False)
        out = self.run_init(bootargs="factoryreset", layout=self.ng_layout())
        self.assertIn("REBOOT", out)
        self.assertEqual(linux.read_bytes(), self.STOCK_IMG)
        self.assertEqual(self.kernel.read_bytes(), self.UBOOTNG, "U-Boot-NG stays")
        self.assertIn("say: layout: stock under U-Boot-NG", out)
        # the new cache is empty: the reset is armed in it again
        self.assertTrue((self.k / "cache" / "factoryreset").exists())

    def test_ubootng_menu_off_with_a_failed_write_keeps_ubootng(self):
        linux = self.ng()
        self.mark(on=False)
        out = self.run_init(ubi="fail", bootargs="factoryreset", layout=self.ng_layout())
        self.assertNotIn("REBOOT", out)
        self.assertIn("unchanged", out)
        self.assertNotIn("stock under U-Boot-NG", out)
        self.assertEqual(self.kernel.read_bytes(), self.UBOOTNG)
        self.assertEqual(linux.read_bytes(), self.RUNNING)
        self.assertFalse((self.k / "cache" / "factoryreset").exists())

    def test_ubootng_menu_off_with_a_cut_write_disarms_and_names_usb_recovery(self):
        # no "kernel2" fallback under U-Boot-NG: a cut "linux" means USB recovery, then 6.18 again
        self.ng()
        self.mark(on=False)
        out = self.run_init(ubi="cut", bootargs="factoryreset", layout=self.ng_layout())
        self.assertNotIn("REBOOT", out)
        self.assertIn("USB recovery", out)
        self.assertEqual(self.kernel.read_bytes(), self.UBOOTNG)
        self.assertFalse((self.k / "cache" / "factoryreset").exists())

    def test_ubootng_never_confirmed_stays_on_6_18(self):
        self.ng()
        self.mark()
        out = self.run_init(layout=self.ng_layout())
        self.assertIn("CONTINUE", out)
        self.assertIn("U-Boot-NG stays", out)
        self.assertEqual(self.kernel.read_bytes(), self.UBOOTNG)
        self.assertFalse((self.k / "rootfs.unconfirmed").exists())

    def test_volumes_shrink_only_under_ubootng(self):
        """layout_ubootng at the start only when "kernel" holds U-Boot-NG: a cut install (the 6.18
        kernel still in "kernel") keeps the volumes as they are"""
        layout = """layout_show() { echo ubootng; }
layout_ubootng() { echo "layout: made small"; }
"""
        self.assertNotIn("made small", self.run_init(layout=layout))
        self.ng()
        self.assertIn("say: layout: made small", self.run_init(layout=layout))

    def test_devtmpfs_mounted_when_the_volume_has_no_dev(self):
        """a data volume formatted anew has no dev/: the kernel mounts no devtmpfs, init does"""
        src = INIT.read_bytes().decode().replace("\r\n", "\n")
        part = src[src.index("if [ ! -c /dev/null ]; then"):]
        part = part[:part.index("\nfi\n") + 4]
        for null, mounts in (("/dev/null", False), ((self.d / "none").as_posix(), True)):
            with self.subTest(null=null):
                script = self.d / "dev.sh"
                script.write_text(f'B="echo busybox"\n' + part.replace("[ ! -c /dev/null ]", f"[ ! -c {null} ]"))
                out = subprocess.run([SH, script.as_posix()], capture_output=True, text=True, check=True).stdout
                self.assertEqual("mount -t devtmpfs dev /dev" in out, mounts, out)

    def test_ram_and_rescue_starts_feed_the_watchdog(self):
        """with no remote_ui the hardware watchdog restarts the remote after a minute, SSH with it"""
        src = INIT.read_bytes().decode().replace("\r\n", "\n")
        ram = src[src.index("if [ $rc = 2 ]"):src.index("while :; do sleep 3600; done")]
        rescue = src[src.index("\n# rescue\n"):src.index("exec setsid cttyhack sh")]
        for name, part in (("RAM", ram), ("rescue", rescue)):
            with self.subTest(start=name):
                self.assertRegex(part, r"(?m)^\s*watchdog -T 60 -t 5 /dev/watchdog")

    def test_stock_layout_menu_off_leaves_the_volumes(self):
        self.mark(on=False)
        out = self.run_init(bootargs="factoryreset", layout="""layout_show() { echo stock; }
layout_stock() { echo "layout: stock volumes"; }
""")
        self.assertIn("REBOOT", out)
        self.assertNotIn("stock volumes", out)
        self.assertTrue((self.k / "cache" / "factoryreset").exists())

    def test_hidden_c_library_is_the_rescue_shell(self):
        # a file of the image's C library that a whiteout in upper/lib hides: no pivot
        libs = ("ld-uClibc.so.0", "ld-uClibc.so.1", "libc.so.0")
        src = INIT.read_bytes().decode().replace("\r\n", "\n")
        part = src[src.index('    hidden=""\n'):src.index("        umount /sys\n")] + "        echo PIVOT\n    fi\n"
        for image, hidden, pivots in ((libs, None, True), ((), None, True), *((libs, name, False) for name in libs)):
            with self.subTest(image=image, hidden=hidden), tempfile.TemporaryDirectory() as tmp:
                for tree in ("rom", "root"):
                    lib = pathlib.Path(tmp) / tree / "lib"
                    lib.mkdir(parents=True)
                    for name in image:
                        if tree == "rom" or name != hidden:
                            (lib / name).write_bytes(b"")
                script = f'K={pathlib.Path(tmp).as_posix()}\nsay() {{ echo "say: $*"; }}\numount() {{ :; }}\n{part}'
                out = subprocess.run([SH, "-c", script], capture_output=True, text=True, check=True).stdout
                self.assertEqual("PIVOT" in out, pivots, out)
                self.assertEqual(f"({hidden})" in out, not pivots, out)


@unittest.skipUnless(SH, "no sh")
class RuntimeBootGate(unittest.TestCase):
    """Run the actual rcS UI gate against a temporary data volume and a fake UI."""
    def test_migration_and_owner_holds_prevent_old_ui_start(self):
        rcs = INIT.with_name("rcS").read_text()
        gate = rcs[rcs.index('if [ ! -f $D/kernel6/no-ui ]'):]
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "kernel6").mkdir()
            script = root / "init.sh"
            script.write_text("#!/bin/sh\necho UI_STARTED\n")
            script.chmod(0o755)
            gate = gate.replace("/data/init.sh", script.as_posix())
            power = root / "powersource"
            power.write_text("usb\n")
            gate = gate.replace("/sys/bus/i2c/devices/1-0048/tps6507x-juniper/powersource", power.as_posix())
            for owner, migration, starts in ((False, False, True), (False, True, False),
                                              (True, False, False), (True, True, False)):
                with self.subTest(owner=owner, migration=migration):
                    for name, present in (("no-ui", owner), ("ui-upgrade-pending", migration)):
                        mark = root / "kernel6" / name
                        if present:
                            mark.touch()
                        else:
                            mark.unlink(missing_ok=True)
                    run = subprocess.run([SH, "-c", f'D="{tmp}"; logo_at=; up() {{ :; }};\n' + gate],
                                         text=True, capture_output=True, check=True)
                    self.assertEqual("UI_STARTED" in run.stdout, starts)


class NodeCleanup(unittest.TestCase):
    def test_only_the_nodes_this_run_made_are_removed(self):
        self.assertIn(irk.MADE_NODES, irk.MKNODS_CMD)
        self.assertIn("[ -c $n ] ||", irk.MKNODS_CMD)     # an existing node is not listed
        self.assertEqual(irk.UNMKNODS_CMD, f"[ -f {irk.MADE_NODES} ] && rm -f $(cat {irk.MADE_NODES}) "
                                           f"{irk.MADE_NODES}; true")


MODULES = "lib/modules/6.18.65-harmony"   # the release of Base's kernel


class StaleUpperRules(unittest.TestCase):
    """stale_upper: which upper-layer entries are removed, which are listed, which are left alone."""

    def check(self, *lines: str) -> tuple[list[str], list[str]]:
        return irk.stale_upper("".join(f"{ln}\n" for ln in lines) + irk.UPPER_LISTED + "\n", "6.18.65-harmony")

    def test_module_of_the_release_removed_whether_the_image_has_it_or_not(self):
        self.assertEqual(self.check(f"1 f - ./{MODULES}/extra/harmony_ili9340.ko",
                                    f"0 f - ./{MODULES}/updates/harmony_ili9340.ko"),
                         ([f"{MODULES}/extra/harmony_ili9340.ko", f"{MODULES}/updates/harmony_ili9340.ko"], []))

    def test_depmod_output_removed(self):
        self.assertEqual(self.check(f"0 f - ./{MODULES}/modules.dep.bb", f"1 l - ./{MODULES}/modules.dep"),
                         ([f"{MODULES}/modules.dep.bb", f"{MODULES}/modules.dep"], []))

    def test_other_release_and_lookalike_folders_not_removed(self):
        self.assertEqual(self.check("0 f - ./lib/modules/6.18.60-harmony/x.ko",
                                    "0 f - ./lib/modules/6.18.65-harmony-old/x.ko",
                                    "0 f - ./usr/lib/modules/6.18.65-harmony/x.ko"), ([], []))

    def test_other_file_that_hides_the_image_listed(self):
        self.assertEqual(self.check("1 f - ./etc/usb_gadget.sh", "1 l - ./etc/dropbear"),
                         ([], ["etc/usb_gadget.sh", "etc/dropbear"]))

    def test_file_the_image_lacks_not_listed(self):
        self.assertEqual(self.check("0 f - ./etc/my_notes", "0 l - ./usr/bin/mine"), ([], []))

    def test_expected_files_not_listed(self):
        self.assertEqual(self.check(*(f"1 f - ./{p}" for p in sorted(irk.EXPECTED_UPPER))), ([], []))

    def test_whiteouts_ignored(self):
        self.assertEqual(self.check("1 c 0:0 ./etc/usb_gadget.sh", f"1 c 0:0 ./{MODULES}/kernel/x.ko"), ([], []))

    def test_a_real_device_node_is_no_whiteout(self):
        self.assertEqual(self.check("1 c 1:3 ./dev/null"), ([], ["dev/null"]))

    def test_nothing_to_do(self):
        self.assertEqual(self.check(), ([], []))

    def test_other_lines_skipped(self):
        self.assertEqual(self.check("find: ./x: Permission denied", "1 f - etc/no_dot", "2 f - ./etc/a"), ([], []))

    def test_path_with_spaces_kept_whole(self):
        self.assertEqual(self.check("1 f - ./etc/a b"), ([], ["etc/a b"]))


class UpperRemote(FakeRemote):
    """Gives check_out to the upper-layer check and rm_out to the removal of the modules folder;
    None does not answer (the SSH timeout)."""

    def __init__(self, check_out: str | None, rm_out: str | None = ""):
        super().__init__(release="6.18.65-harmony")
        self.check_out, self.rm_out, self.removed = check_out, rm_out, False

    def run(self, cmd: str, check: bool = True, timeout: int = 600) -> str:
        if cmd == irk.upper_check_cmd("/mnt/data/kernel6", "6.18.65-harmony"):
            return self.answer(cmd, timeout, self.check_out)
        if cmd == irk.remove_modules_cmd("/mnt/data/kernel6", "6.18.65-harmony"):
            out = self.answer(cmd, timeout, self.rm_out)
            self.removed = not out
            return out
        return super().run(cmd, check, timeout)

    def answer(self, cmd: str, timeout: int, out: str | None) -> str:
        self.log.append(cmd)
        assert timeout == irk.UPPER_TIMEOUT, timeout
        if out is None:
            raise subprocess.TimeoutExpired(cmd, timeout)
        return out


@unittest.skipUnless(SH, "no sh")
class ClearStaleUpper(Base):
    MODULES_FOLDER = f"/mnt/data/kernel6/upper/{MODULES}"
    LISTING = (f"{irk.UPPER_MODULES}\n0 f - ./{MODULES}/updates/harmony_ili9340.ko\n"
               f"0 f - ./{MODULES}/updates/modules.dep.bb\n1 f - ./etc/usb_gadget.sh\n1 f - ./etc/TZ\n"
               "1 c 0:0 ./etc/inittab\n0 f - ./etc/nowatchdog\n")

    def clear(self, listing: str | None, keep: bool = False, rm_out: str | None = "",
              listed: bool = True) -> tuple[UpperRemote, str]:
        """clear_stale_upper on a listing (the listing mark added when listed; None: no answer)"""
        mark = irk.UPPER_LISTED + "\n" if listed else ""
        r = self.inst.r = UpperRemote(None if listing is None else listing + mark, rm_out)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.inst.clear_stale_upper(keep)
        return r, out.getvalue()

    def hint(self, out: str, path: str) -> list[str]:
        """The removal hint printed for path, run by a local sh (with an ssh that prints the remote
        command it gets), then split as the remote shell splits it."""
        line = next(ln for ln in out.splitlines() if ln.startswith(f"  [!] {path} "))
        cmd = line.split("To remove it once the remote is back: ", 1)[1]
        self.assertTrue(cmd.startswith("ssh root@192.168.2.1 "), cmd)
        run = subprocess.run([SH, "-c", 'ssh() { shift; printf %s "$*"; }; ' + cmd], text=True, capture_output=True,
                             check=True)
        return shlex.split(run.stdout)

    def test_modules_folder_removed_and_others_listed(self):
        r, out = self.clear(self.LISTING)
        self.assertTrue(r.removed)
        self.assertIn(f"removed /mnt/data/kernel6/upper/{MODULES}/updates/harmony_ili9340.ko", out)
        self.assertIn(f"removed /mnt/data/kernel6/upper/{MODULES}/updates/modules.dep.bb", out)
        self.assertIn(f"removed {self.MODULES_FOLDER}\n", out)
        self.assertIn("[!] /mnt/data/kernel6/upper/etc/usb_gadget.sh hides the new image's /etc/usb_gadget.sh", out)
        self.assertEqual(self.hint(out, "/mnt/data/kernel6/upper/etc/usb_gadget.sh"),
                         ["rm", "/mnt/data/kernel6/upper/etc/usb_gadget.sh", "&&", "reboot"])
        self.assertEqual(out.count("[!]"), 1, "TZ, the whiteout and nowatchdog are not listed")

    def test_empty_or_whiteout_only_modules_folder_removed(self):
        # an opaque updates/ emptied, or a whiteout over an image module, still hides the image's
        for listing in (f"{irk.UPPER_MODULES}\n", f"{irk.UPPER_MODULES}\n1 c 0:0 ./{MODULES}/updates/x.ko\n"):
            with self.subTest(listing=listing):
                r, out = self.clear(listing)
                self.assertTrue(r.removed)
                self.assertIn(f"removed {self.MODULES_FOLDER}\n", out)

    def test_keep_upper_removes_nothing_and_lists_the_modules_folder(self):
        r, out = self.clear(self.LISTING, keep=True)
        self.assertFalse(any("rm -rf" in c for c in r.log))
        self.assertNotIn("removed", out)
        self.assertIn(f"[!] {self.MODULES_FOLDER} is from an earlier kernel build", out)
        self.assertEqual(self.hint(out, self.MODULES_FOLDER), ["rm", "-rf", self.MODULES_FOLDER, "&&", "reboot"])
        self.assertEqual(out.count("[!]"), 2)

    def test_failed_removal_lists_instead_and_goes_on(self):
        r, out = self.clear(self.LISTING, rm_out="sh: cd: can't cd to /mnt/data/kernel6/upper\n")
        self.assertNotIn("removed", out)
        self.assertIn("[!] sh: cd: can't cd", out)
        self.assertIn(f"[!] {self.MODULES_FOLDER} is from an earlier kernel build", out)

    def test_removal_that_does_not_answer_lists_instead_and_goes_on(self):
        r, out = self.clear(self.LISTING, rm_out=None)
        self.assertNotIn("removed", out)
        self.assertIn(f"[!] no answer within {irk.UPPER_TIMEOUT} s", out)
        self.assertIn(f"[!] {self.MODULES_FOLDER} is from an earlier kernel build", out)

    def test_nothing_to_do(self):
        r, out = self.clear("1 c 0:0 ./etc/inittab\n0 f - ./etc/nowatchdog\n")
        self.assertFalse(any("rm -rf" in c for c in r.log))
        self.assertEqual(out, "")

    def test_check_that_did_not_run_or_answer_only_warns(self):
        for listing, listed in ((self.LISTING, False), (None, True)):   # no listing mark; the SSH timeout
            with self.subTest(listed=listed):
                r, out = self.clear(listing, listed=listed)
                self.assertFalse(any("rm -rf" in c for c in r.log))
                self.assertIn("[!] could not compare /mnt/data/kernel6/upper with the new image", out)

    def test_hint_survives_shell_characters_in_the_path(self):
        r, out = self.clear("1 f - ./etc/a $(b) `c`\n")
        self.assertEqual(self.hint(out, "/mnt/data/kernel6/upper/etc/a $(b) `c`"),
                         ["rm", "/mnt/data/kernel6/upper/etc/a $(b) `c`", "&&", "reboot"])

    def test_not_on_the_stock_system(self):
        self.inst.mode = irk.STOCK
        r, out = self.clear(self.LISTING)
        self.assertEqual((r.log, out), ([], ""))


@unittest.skipUnless(SH, "no sh")
class UpperCheckShell(unittest.TestCase):
    """upper_check_cmd run by sh on a folder tree, with a mount that unpacks a tar "image"."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = pathlib.Path(self.tmp.name)
        self.k6, self.bin = self.d / "kernel6", self.d / "bin"
        self.bin.mkdir()
        (self.bin / "mount").write_text('#!/bin/sh\necho "mount $5 $6" >> "$LOG"\n'
                                        '[ -n "$MOUNT_FAILS" ] && exit 1\ntar -xf "$5" -C "$6"\n')
        (self.bin / "umount").write_text('#!/bin/sh\necho "umount $1" >> "$LOG"\nrm -rf "$1"/* "$1"/.[!.]*\n')
        for f in ("mount", "umount"):
            (self.bin / f).chmod(0o755)
        self.log = self.d / "log"
        self.upper = self.k6 / "upper"
        (self.upper / "etc").mkdir(parents=True)
        (self.upper / MODULES / "updates").mkdir(parents=True)

    def image(self, name: str, files: dict[str, str | None]) -> None:
        """A tar standing for a squashfs image: path -> content, or -> link target for "@target"."""
        with tarfile.open(self.k6 / name, "w") as tar:
            for path, data in files.items():
                info = tarfile.TarInfo(path)
                if data.startswith("@"):
                    info.type, info.linkname = tarfile.SYMTYPE, data[1:]
                    tar.addfile(info)
                else:
                    info.size = len(data)
                    tar.addfile(info, io.BytesIO(data.encode()))

    def run_check(self, mount_fails: bool = False) -> str:
        env = {"PATH": f"{self.bin}:/usr/bin:/bin", "LOG": str(self.log)} | ({"MOUNT_FAILS": "1"} if mount_fails else {})
        return subprocess.run([SH, "-c", irk.upper_check_cmd(str(self.k6), "6.18.65-harmony")], text=True,
                              capture_output=True, env=env, check=False).stdout

    def test_listing_against_the_new_image(self):
        self.image("rootfs.sqfs.new", {"etc/usb_gadget.sh": "new", "etc/dropbear": "@/mnt/data/etc/dropbear",
                                       "etc/a b": "x", f"{MODULES}/kernel/x.ko": "m"})
        self.image("rootfs.sqfs", {"etc/my_notes": "the running image's"})
        (self.upper / "etc" / "usb_gadget.sh").write_text("old")
        (self.upper / "etc" / "dropbear").symlink_to("/nowhere")
        (self.upper / "etc" / "a b").write_text("old")
        (self.upper / "etc" / "my_notes").write_text("mine")
        (self.upper / MODULES / "updates" / "harmony_ili9340.ko").write_text("old build")
        out = self.run_check()
        self.assertEqual(sorted(out.splitlines()), sorted([
            "1 f - ./etc/usb_gadget.sh", "1 l - ./etc/dropbear", "1 f - ./etc/a b", "0 f - ./etc/my_notes",
            f"0 f - ./{MODULES}/updates/harmony_ili9340.ko", irk.UPPER_MODULES, irk.UPPER_LISTED]))
        remove, warn = irk.stale_upper(out, "6.18.65-harmony")
        self.assertEqual((remove, sorted(warn)), ([f"{MODULES}/updates/harmony_ili9340.ko"],
                                                  ["etc/a b", "etc/dropbear", "etc/usb_gadget.sh"]))
        mounted = self.log.read_text().split()
        self.assertEqual(mounted[:2], ["mount", str(self.k6 / "rootfs.sqfs.new")])
        self.assertEqual(mounted[3:], ["umount", mounted[2]])
        self.assertFalse(pathlib.Path(mounted[2]).exists(), "the temporary folder is removed")

    def test_current_image_when_nothing_is_staged(self):
        self.image("rootfs.sqfs", {"etc/usb_gadget.sh": "x"})
        (self.upper / "etc" / "usb_gadget.sh").write_text("old")
        self.assertIn("1 f - ./etc/usb_gadget.sh", self.run_check())
        self.assertIn(f"mount {self.k6 / 'rootfs.sqfs'} ", self.log.read_text())

    def test_modules_folder_reported_even_empty_and_only_that_release(self):
        self.image("rootfs.sqfs", {})
        self.assertIn(irk.UPPER_MODULES, self.run_check().splitlines(), "empty (an opaque folder lists nothing)")
        shutil.rmtree(self.upper / "lib" / "modules")
        (self.upper / "lib" / "modules" / "6.18.60-harmony").mkdir(parents=True)
        out = self.run_check()
        self.assertNotIn(irk.UPPER_MODULES, out.splitlines())
        self.assertIn(irk.UPPER_LISTED, out.splitlines())

    def test_modules_folder_removed_whole_and_nothing_else(self):
        (self.upper / MODULES / "updates" / "harmony_ili9340.ko").write_text("old build")
        (self.upper / "lib" / "modules" / "6.18.60-harmony").mkdir()
        (self.upper / "etc" / "usb_gadget.sh").write_text("old")
        run = subprocess.run([SH, "-c", irk.remove_modules_cmd(str(self.k6), "6.18.65-harmony")], text=True,
                             capture_output=True, check=False)
        self.assertEqual((run.stdout, run.stderr), ("", ""))
        self.assertFalse((self.upper / MODULES).exists())
        self.assertTrue((self.upper / "lib" / "modules" / "6.18.60-harmony").is_dir())
        self.assertTrue((self.upper / "etc" / "usb_gadget.sh").is_file())

    def test_failed_removal_says_so_on_stdout(self):
        shutil.rmtree(self.upper)   # the cd fails: its error must reach stdout (Hub.run returns only that)
        run = subprocess.run([SH, "-c", irk.remove_modules_cmd(str(self.k6), "6.18.65-harmony")], text=True,
                             capture_output=True, check=False)
        self.assertNotEqual(run.stdout.strip(), "")

    def test_no_upper_layer(self):
        shutil.rmtree(self.upper)
        self.assertEqual(self.run_check(), irk.UPPER_LISTED + "\n")
        self.assertFalse(self.log.exists(), "nothing mounted")

    def test_failed_listing_gives_no_listing_mark(self):
        self.image("rootfs.sqfs", {})
        self.upper.chmod(0)   # cd fails (as root it would not: skipped then)
        self.addCleanup(self.upper.chmod, 0o755)
        if os.access(self.upper, os.X_OK):
            self.skipTest("runs as root")
        self.assertNotIn(irk.UPPER_LISTED, self.run_check())
        self.assertIn("umount", self.log.read_text())

    def test_mount_failure_gives_no_listing(self):
        self.image("rootfs.sqfs", {})
        out = self.run_check(mount_fails=True)
        self.assertNotIn(irk.UPPER_LISTED, out)
        tmp = self.log.read_text().split()[2]
        self.assertNotIn("umount", self.log.read_text())
        self.assertFalse(pathlib.Path(tmp).exists(), "the temporary folder is removed")


def data_tar(files: dict[str, bytes]) -> bytes:
    """a tar as the remote's BusyBox makes it of the data volume ("./" names)"""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as t:
        for name, data in files.items():
            info = tarfile.TarInfo(name)
            info.size = len(data)
            t.addfile(info, io.BytesIO(data))
    return buf.getvalue()


DATA_FILES = {"./data/remote_ui": b"ui", "./kernel6/init": b"init", "./home/root/.ssh/authorized_keys": b"key"}


class GrowData(Base):
    """Under U-Boot-NG the data volume takes all the free space: copied here, formatted anew by the
    remote (kernel6/growdata), its files back, then a forced install"""

    def setUp(self):
        super().setUp()
        self.inst.r = FakeRemote({"/dev/ubi0_5": b"mfg"})
        self.inst.vols["mfg"] = ("/dev/ubi0_5", 3)
        self.backups = pathlib.Path(self.tmp.name) / "backups"
        patch = mock.patch.object(irk, "backup_folder", return_value=self.backups)
        patch.start()
        self.addCleanup(patch.stop)
        self.sums = {n: hashlib.md5(d).hexdigest() for n, d in DATA_FILES.items()}

    def stream_tar(self, files=DATA_FILES):
        def stream(cmd, dst, meter, timeout):
            self.assertIn(irk.DATA_TAR, cmd)
            dst.write(data_tar(files))
            return subprocess.CompletedProcess(cmd, 0, None, b"")
        return mock.patch.object(irk.progress, "stream", side_effect=stream)

    def test_tar_sums_name_files_as_find_does(self):
        tar = pathlib.Path(self.tmp.name) / "d.tar"
        tar.write_bytes(data_tar({"./a": b"1", "b/c": b"2"}))
        self.assertEqual(irk.tar_sums(tar), {"./a": md5(b"1"), "./b/c": md5(b"2")})

    def test_copy_data_checks_each_file(self):
        with self.stream_tar(), mock.patch.object(self.inst, "data_sums", return_value=self.sums):
            tar = self.inst.copy_data()
        self.assertEqual(tar.parent, self.backups / irk.DATA_COPIES)
        self.assertTrue(tar.name.startswith(md5(b"mfg")[:12]))
        self.assertEqual(irk.tar_sums(tar), self.sums)

    def test_copy_data_that_differs_is_not_kept(self):
        wrong = dict(self.sums, **{"./data/remote_ui": md5(b"other")})
        with self.stream_tar(), mock.patch.object(self.inst, "data_sums", return_value=wrong):
            with self.assertRaises(SystemExit) as e:
                self.inst.copy_data()
        self.assertIn("Nothing was changed", str(e.exception))
        self.assertEqual(list((self.backups / irk.DATA_COPIES).iterdir()), [])

    def test_restore_data_checks_and_clears_the_mark(self):
        tar = self.backups / irk.DATA_COPIES / "x.tar"
        tar.parent.mkdir(parents=True)
        tar.write_bytes(data_tar(DATA_FILES))
        self.inst.r.files[irk.RESTORE_MARK] = b"x.tar\n"
        ok = subprocess.CompletedProcess([], 0, b"", b"")
        with mock.patch.object(irk.ssh_hostkeys, "run_with_input", return_value=ok) as send, \
                mock.patch.object(self.inst, "data_sums", return_value=self.sums):
            self.inst.restore_data(tar)
        self.assertEqual(send.call_args[0][1], tar.read_bytes())
        self.assertNotIn(irk.RESTORE_MARK, self.inst.r.files)
        # /data bound to the files put back, before the mark goes (the checks after read /data)
        log = self.inst.r.log
        self.assertLess(log.index(irk.BIND_DATA), log.index(f"rm -f {irk.RESTORE_MARK}; sync"))

    def test_restore_data_missing_a_file_keeps_the_mark(self):
        tar = self.backups / "x.tar"
        self.backups.mkdir()
        tar.write_bytes(data_tar(DATA_FILES))
        self.inst.r.files[irk.RESTORE_MARK] = b"x.tar\n"
        ok = subprocess.CompletedProcess([], 0, b"", b"")
        short = {n: m for n, m in self.sums.items() if n != "./kernel6/init"}
        with mock.patch.object(irk.ssh_hostkeys, "run_with_input", return_value=ok), \
                mock.patch.object(self.inst, "data_sums", return_value=short):
            with self.assertRaises(SystemExit) as e:
                self.inst.restore_data(tar)
        self.assertIn("Run this tool again", str(e.exception))
        self.assertIn(irk.RESTORE_MARK, self.inst.r.files)

    def test_pending_data(self):
        self.assertIsNone(self.inst.pending_data())
        self.inst.r.files[irk.RESTORE_MARK] = b"x.tar\n"
        with self.assertRaises(SystemExit) as e:
            self.inst.pending_data()
        self.assertIn("x.tar", str(e.exception))
        (self.backups / irk.DATA_COPIES).mkdir(parents=True)
        (self.backups / irk.DATA_COPIES / "x.tar").write_bytes(b"")
        self.assertEqual(self.inst.pending_data(), self.backups / irk.DATA_COPIES / "x.tar")

    def grow(self, formats: bool = True, room: int = 369, copy_fails: bool = False) -> list[str]:
        steps: list[str] = []
        tar = self.backups / irk.DATA_COPIES / "x.tar"
        r = self.inst.r

        def restart(first=""):
            steps.append("restart")
            # the mark only in the restart's own command
            if m := re.fullmatch(r"echo (\S+) > (\S+); sync; ", first):
                r.files[m[2]] = m[1].encode()
            if formats and irk.GROW_MARK in r.files:
                r.files[irk.RESTORE_MARK] = r.files.pop(irk.GROW_MARK)
        orig_run = r.run

        def run(cmd, check=True, timeout=600):
            return orig_run(cmd, check, timeout)

        def copy():
            steps.append("copy")
            if copy_fails:
                raise SystemExit("Error: copying the data volume: cut. Nothing was changed.")
            return tar
        with mock.patch.object(self.inst, "data_room", return_value=room), \
                mock.patch.object(self.inst, "copy_data", side_effect=copy), \
                mock.patch.object(self.inst, "restart", side_effect=restart), \
                mock.patch.object(self.inst, "wait_back", side_effect=lambda: steps.append("back")), \
                mock.patch.object(self.inst, "restore_data", side_effect=lambda t: steps.append(f"restore {t.name}")), \
                mock.patch.object(self.inst, "reinstall", side_effect=lambda: steps.append("reinstall")), \
                mock.patch.object(r, "run", side_effect=run):
            self.inst.grow_data()
        return steps

    def test_grow_data(self):
        self.assertEqual(self.grow(), ["copy", "restart", "back", "restore x.tar", "reinstall"])
        self.assertEqual(self.inst.r.log[0], irk.STOP_UI)
        self.assertNotIn(irk.START_UI, self.inst.r.log)
        self.assertFalse(any(f"> {irk.GROW_MARK};" in c for c in self.inst.r.log), "the mark goes with the restart only")

    def test_stop_ui_stops_the_supervisor_and_feeds_the_watchdog(self):
        """init.sh's supervisor starts a killed remote_ui again a second later: init.sh stop; and
        with no remote_ui nothing feeds the hardware watchdog (60 s): BusyBox's watchdog does"""
        stop = irk.STOP_UI.split("; ")
        self.assertTrue(stop[0].endswith("/data/init.sh stop >/dev/null 2>&1"))
        self.assertIn("watchdog -T 60 -t 5 /dev/watchdog", stop)
        self.assertLess(next(i for i, c in enumerate(stop) if "killall -9" in c and " watchdog " in c),
                        stop.index("watchdog -T 60 -t 5 /dev/watchdog"))

    @unittest.skipUnless(SH, "no sh")
    def test_start_ui_keeps_a_held_ui_held(self):
        """no-ui and ui-upgrade-pending hold the UI, as in rcS: BusyBox's watchdog goes on feeding"""
        for hold in (None, "no-ui", "ui-upgrade-pending"):
            with self.subTest(hold=hold), tempfile.TemporaryDirectory() as tmp:
                root = pathlib.Path(tmp)
                (root / "kernel6").mkdir()
                if hold:
                    (root / "kernel6" / hold).touch()
                init = root / "init.sh"
                init.write_text(f"#!/bin/sh\necho \"init $*\" >> '{tmp}/log'\n")
                init.chmod(0o755)
                cmd = (irk.START_UI.replace(irk.DATA, tmp).replace("/data/init.sh", init.as_posix())
                       .replace("/tmp/remote_stop", f"{tmp}/remote_stop").replace("/tmp/elite_stop", f"{tmp}/elite_stop"))
                subprocess.run([SH, "-c", f"killall() {{ echo \"killall $*\" >> '{tmp}/log'; }}\n{cmd}\nwait; sleep 0.3"],
                               check=True)
                log = (root / "log").read_text().splitlines() if (root / "log").exists() else []
                # one opener: the feeder goes before remote_ui takes the watchdog over
                self.assertEqual(log, [] if hold else ["killall -9 watchdog", "init start"])

    def test_failed_copy_starts_the_ui_again(self):
        with self.assertRaises(SystemExit):
            self.grow(copy_fails=True)
        self.assertEqual(self.inst.r.log, [irk.STOP_UI, irk.START_UI])

    def test_grow_data_not_formatted_leaves_the_files(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(self.grow(formats=False), ["copy", "restart", "back"])
        self.assertIn("not formatted anew", out.getvalue())
        self.assertNotIn(irk.GROW_MARK, self.inst.r.files, "no mark left to format the volume later")

    def test_restart_carries_the_mark(self):
        """the mark and the restart in one command: a link lost in between leaves neither"""
        self.inst.restart(first=f"echo x.tar > {irk.GROW_MARK}; sync; ")
        self.assertEqual(len(self.inst.r.log), 1)
        self.assertTrue(self.inst.r.log[0].startswith(f"echo x.tar > {irk.GROW_MARK}; sync; "))
        self.assertIn("reboot", self.inst.r.log[0])

    def test_tar_sums_count_hard_links(self):
        """find lists a hard link as a file: so does the copy's list"""
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w") as t:
            info = tarfile.TarInfo("./a")
            info.size = 1
            t.addfile(info, io.BytesIO(b"1"))
            link = tarfile.TarInfo("./b")
            link.type, link.linkname = tarfile.LNKTYPE, "./a"
            t.addfile(link)
        tar = pathlib.Path(self.tmp.name) / "l.tar"
        tar.write_bytes(buf.getvalue())
        self.assertEqual(irk.tar_sums(tar), {"./a": md5(b"1"), "./b": md5(b"1")})

    def test_copy_data_whose_tar_fails_is_not_kept(self):
        def stream(cmd, dst, meter, timeout):
            dst.write(data_tar(DATA_FILES))   # all there, but tar said it failed
            return subprocess.CompletedProcess(cmd, 1, None, b"tar: short read")
        with mock.patch.object(irk.progress, "stream", side_effect=stream), \
                mock.patch.object(self.inst, "data_sums", return_value=self.sums):
            with self.assertRaises(SystemExit) as e:
                self.inst.copy_data()
        self.assertIn("short read", str(e.exception))
        self.assertEqual(list((self.backups / irk.DATA_COPIES).iterdir()), [])

    def test_copy_data_cut_leaves_no_part(self):
        def stream(cmd, dst, meter, timeout):
            dst.write(b"half")
            raise subprocess.TimeoutExpired(cmd, timeout)
        with mock.patch.object(irk.progress, "stream", side_effect=stream):
            with self.assertRaises(subprocess.TimeoutExpired):
                self.inst.copy_data()
        self.assertEqual(list((self.backups / irk.DATA_COPIES).iterdir()), [])

    def test_restore_data_whose_tar_fails_keeps_the_mark(self):
        tar = self.backups / "x.tar"
        self.backups.mkdir()
        tar.write_bytes(data_tar(DATA_FILES))
        self.inst.r.files[irk.RESTORE_MARK] = b"x.tar\n"
        bad = subprocess.CompletedProcess([], 2, b"", b"tar: write error")
        with mock.patch.object(irk.ssh_hostkeys, "run_with_input", return_value=bad), \
                mock.patch.object(self.inst, "data_sums", return_value=self.sums):
            with self.assertRaises(SystemExit) as e:
                self.inst.restore_data(tar)
        self.assertIn("write error", str(e.exception))
        self.assertIn(irk.RESTORE_MARK, self.inst.r.files)

    def test_reinstall_writes_the_kernel(self):
        steps = []
        with mock.patch.object(self.inst, "stage", side_effect=lambda: steps.append("stage")), \
                mock.patch.object(self.inst, "push_atomic", side_effect=lambda *a: steps.append("image")), \
                mock.patch.object(self.inst, "write_kernel", side_effect=lambda: steps.append("kernel")), \
                mock.patch.object(self.inst, "restart", side_effect=lambda: steps.append("restart")), \
                mock.patch.object(self.inst, "wait_back", side_effect=lambda: steps.append("back")), \
                contextlib.redirect_stdout(io.StringIO()):
            self.inst.reinstall()
        self.assertEqual(steps, ["stage", "image", "kernel", "restart", "back"])

    def test_no_free_space_no_grow(self):
        self.assertEqual(self.grow(room=0), [])
        self.assertEqual(self.inst.r.log, [])


if __name__ == "__main__":
    unittest.main()
