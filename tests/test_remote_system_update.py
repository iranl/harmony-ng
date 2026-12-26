#!/usr/bin/env python3
"""A remote system update over RF (build/kernel6_remote/system_install.sh and /kernel6/init): kernel
and root file system stay a pair when the power goes at any step, an unconfirmed system goes back
with both, U-Boot-NG is never overwritten, and a bundle that does not fit is refused unchanged.
The scripts run as they are on files in a test folder; ubiupdatevol is a copy, reboot a mark."""
import hashlib
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "build" / "kernel6_remote"
sys.path.insert(0, str(ROOT / "tools"))
from install_remote_kernel6 import CONFIRM_FILES  # noqa: E402


def uimage(name, body):
    return b"\x27\x05\x19\x56" + bytes(28) + name.encode().ljust(32, b"\0") + body


OLD, NEW = uimage("Linux-6.18.65-harmony", b"old" * 900), uimage("Linux-6.18.66-harmony", b"new" * 1000)
USB = uimage("Linux-6.18.67-harmony", b"usb" * 1100)
UBOOT = uimage("U-Boot-NG v2026.10 remote", b"uboot" * 100)


class Box:
    def __init__(self, tmp, ng):
        self.t = pathlib.Path(tmp)
        self.k, self.ubi, self.dev = self.t / "kernel6", self.t / "ubi", self.t / "dev"
        self.bin = self.t / "bin"
        for d in (self.k / "upper/lib/modules/x", self.dev, self.bin):
            d.mkdir(parents=True)
        for n, name in enumerate(["kernel", "kernel2"] + (["linux"] if ng else [])):
            (self.ubi / f"ubi0_{n}").mkdir(parents=True)
            (self.ubi / f"ubi0_{n}/name").write_text(name + "\n")
            (self.ubi / f"ubi0_{n}/data_bytes").write_text("100000\n")
        self.kernel = self.dev / ("ubi0_2" if ng else "ubi0_0")
        (self.dev / "ubi0_0").write_bytes(UBOOT)
        self.kernel.write_bytes(OLD)
        self.ng = ng
        # a cut write leaves the volume torn, and UBI refuses to read it until a write works
        self.stub("ubiupdatevol", '[ -f "$T/cut.kernel" ] && { echo torn > "$1"; echo "$1" > "$T/unreadable"; exit 1; }; '
                                  'cat "$2" > "$1"; rm -f "$T/unreadable"')
        self.stub("reboot", 'touch "$T/rebooted"')
        self.stub("bb", '[ -f "$T/unreadable" ] && [ "$1" != ubiupdatevol ] && '
                        'case "$*" in *"$(cat "$T/unreadable")"*) exit 1 ;; esac; exec "$@"')
        self.stub("sync", ":")
        (self.k / "rootfs.sqfs").write_text("rootfs old")
        (self.k / "init").write_text("old init")
        self.bundle()

    def stub(self, name, body):
        p = self.bin / name
        p.write_text("#!/bin/sh\n" + body + "\n")
        p.chmod(0o755)

    def bundle(self, layout=True):
        d = self.t / "bundle"
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir()
        (d / "uImage").write_bytes(NEW)
        (d / "rootfs.sqfs").write_text("rootfs new")
        (d / "usb_gadget.sh").write_text("gadget")
        shutil.copy(SRC / "init", d / "init")
        if layout:
            (d / "layout.sh").write_text("layout")
            with (d / "init").open("a") as f:
                f.write("# ubootng\n")
        (d / "MD5SUMS").write_text("".join(
            f"{hashlib.md5(p.read_bytes()).hexdigest()}  {p.name}\n" for p in sorted(d.iterdir())))
        self.d = d

    def env(self):
        return dict(os.environ, T=str(self.t), PATH=f"{self.bin}:{os.environ['PATH']}", SYS_K=str(self.k),
                    SYS_UBI=str(self.ubi), SYS_DEV=str(self.dev), SYS_BUSYBOX=str(self.bin / "bb"))

    def install(self, what):
        return subprocess.run(["sh", str(SRC / "system_install.sh"), what, str(self.d)], env=self.env(),
                              stdout=subprocess.DEVNULL).returncode

    def boot(self):
        """/kernel6/init up to the mount of the root file system"""
        s = (SRC / "init").read_text()
        s = s[s.index("# A valid kept copy"):s.index("\nrom=0\n")]
        s = s.replace("$K", str(self.k)).replace("/sys/class/ubi", str(self.ubi)).replace("[ -c ", "[ -f ")
        s = s.replace("/dev/${v##*/}", str(self.dev) + "/${v##*/}")
        (self.t / "rebooted").unlink(missing_ok=True)
        subprocess.run(["sh", "-c", 'say() { :; }\nreboot() { touch "$T/rebooted"; exit; }\n' + s], env=self.env(),
                       check=True, stderr=subprocess.DEVNULL)
        if (self.t / "rebooted").exists():
            return self.boot()
        return self.state()

    def state(self):
        assert not self.ng or (self.dev / "ubi0_0").read_bytes() == UBOOT, "U-Boot-NG overwritten"
        k = {OLD: "old", NEW: "new", USB: "usb"}.get(self.kernel.read_bytes()[:len(USB)].rstrip(b"\0"), "torn")
        return k, (self.k / "rootfs.sqfs").read_text()[7:]

    def has(self, name):
        return (self.k / name).exists()


def box(ng):
    return Box(tempfile.mkdtemp(prefix="hng_sys."), ng)


def main():
    for ng in (False, True):
        # a good update, confirmed
        b = box(ng)
        assert b.install("check") == 0 and b.state() == ("old", "old")
        assert b.install("apply") == 0 and (b.t / "rebooted").exists()
        assert b.boot() == ("new", "new") and b.has("rootfs.unconfirmed") and not b.has("upper/lib/modules")
        b.bundle()  # the first one's folder went with the install
        assert b.install("check") == 4, "a second update before the first is confirmed"
        for f in ("rootfs.unconfirmed", "kernel.old", "kernel.old.md5", "system.rf"):  # remote_ui
            (b.k / f).unlink()
        assert b.boot() == ("new", "new")
        # confirmed by the USB installer, then a USB update that is never confirmed: the kernel the
        # update over RF kept must not come back next to the newer root file system
        b = box(ng)
        b.install("apply")
        assert b.boot() == ("new", "new")
        for f in CONFIRM_FILES:
            (b.k / f).unlink(missing_ok=True)
        b.kernel.write_bytes(USB)
        (b.k / "rootfs.sqfs.new").write_text("rootfs usb")
        assert b.boot() == ("usb", "usb")
        assert b.boot()[0] != "old"
        # never confirmed: both go back, and stay
        b = box(ng)
        b.install("apply")
        assert b.boot() == ("new", "new")
        assert b.boot() == ("old", "old") and b.boot() == ("old", "old") and not b.has("kernel.old")
        # power lost after the staging, before the kernel; and after the kernel, before the rename
        for kernel in (OLD, NEW):
            b = box(ng)
            b.kernel.write_bytes(kernel)
            (b.k / "rootfs.sqfs.staged").write_text("rootfs new")
            (b.k / "rootfs.staged.kernel").write_text(f"{hashlib.md5(NEW).hexdigest()} {len(NEW)}\n")
            (b.k / "kernel.old").write_bytes(OLD)
            (b.k / "kernel.old.md5").write_text(hashlib.md5(OLD).hexdigest())
            want = "old" if kernel is OLD else "new"
            assert b.boot() == (want, want), (ng, want)
            if kernel is NEW:
                assert b.boot() == ("old", "old")
        # the kernel cannot be written: nothing is taken, the saved kernel stays for a repair
        b = box(ng)
        (b.t / "cut.kernel").touch()
        assert b.install("apply") == 5 and b.has("kernel.old") and not b.has("rootfs.sqfs.new")
        # ...and the next try works: the kept kernel.old is the one that goes back if unconfirmed
        (b.t / "cut.kernel").unlink()
        b.bundle()
        assert b.install("apply") == 0 and (b.k / "kernel.old").read_bytes() == OLD
        assert b.boot() == ("new", "new") and b.boot() == ("old", "old")
        # refused, nothing changed
        b = box(ng)
        (b.d / "rootfs.sqfs").write_text("damaged")
        assert b.install("apply") == 1 and b.state() == ("old", "old") and not b.has("kernel.old")
        assert not b.d.exists(), "a refused bundle stays on the data volume"
        b = box(ng)
        for v in b.ubi.iterdir():
            (v / "data_bytes").write_text("100\n")
        assert b.install("check") == 5
        b.bundle(layout=False)
        assert b.install("check") == (3 if ng else 5)
    print("test_remote_system_update: OK")


if __name__ == "__main__":
    main()
