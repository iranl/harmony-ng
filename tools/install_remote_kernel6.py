#!/usr/bin/env python3
"""Install or update the Linux 6.18 system of a Harmony screen remote (Elite, Ultimate,
Touch, Pro 2400 remote: the one "Juniper" board) over SSH (USB network,
192.168.2.1; Windows, macOS, Linux: Python 3 and the OpenSSH client).

    python tools/install_remote_kernel6.py [remote-ip] [--key KEY] [--files DIR] [--yes]

What it does depends on what the remote runs:

  stock kernel (2.6.37)   the switch. Backs up every UBI volume to backups/remote-<date>/
                          (tools/rollback_remote_kernel6.py goes back with its kernel), copies
                          the 6.18 files to kernel6/ in the data volume (/kernel6 through the
                          stock union root), writes the 6.18 kernel to the "kernel" volume and
                          restarts.
                          The stock system has no device nodes for the UBI volumes: they are
                          made in /dev for the run and removed again. The stock system stays as it is
                          in the data volume: the 6.18 root file system has its own overlay
                          layer (/kernel6/upper), and "kernel2" keeps a stock kernel.
  6.18                    an update: the same files and kernel, no backup.

The remote needs Harmony-NG (remote/deploy_remote.py): its /data/busybox has the ubiupdatevol,
dd and md5sum the stock BusyBox lacks. /kernel6/init (build/kernel6_remote/init) mounts a new
root file system image (rootfs.sqfs.new) at the next boot and keeps the old one as
rootfs.sqfs.old, which boots when the new one does not mount.

Files, from the build: build/output/kernel6_remote/harmony-remote.uImage
(build/build_kernel6_remote.sh) and harmony-remote-rootfs.sqfs (build/build_rootfs6_remote.sh),
build/kernel6_remote/init and usb_gadget.sh (the rescue boot), remote/bin/busybox and
remote/bin/dropbearmulti_musl (static). From a release bundle (harmony-remote-*.zip): all from
its kernel6/ and bin/.
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import pathlib
import struct
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import ssh_hostkeys  # noqa: E402
from install_kernel6 import Hub, find_key, md5_file  # noqa: E402

DEFAULT_HOST = "192.168.2.1"
STOCK, CURRENT = "stock", "current"
UIMAGE_MAGIC = 0x27051956
# what the rescue boot and /kernel6/init need next to the root file system image
SUPPORT = {"init": "init", "usb_gadget.sh": "usb_gadget.sh", "busybox": "busybox",
           "dropbearmulti_musl": "dropbearmulti"}


class Remote(Hub):
    name = "remote"


def detect_mode(uname_r: str) -> str:
    rel = uname_r.strip()
    if rel.startswith("2.6.37"):
        return STOCK
    if "harmony" in rel:
        return CURRENT
    raise SystemExit(f"Error: the remote runs kernel {rel}: neither the stock 2.6.37 nor the 6.18 system")


def uimage_name(img: bytes) -> str:
    """The image name of a U-Boot uImage (e.g. "Linux-2.6.37-ge384483"); error if it is none."""
    if len(img) < 64 or struct.unpack(">I", img[:4])[0] != UIMAGE_MAGIC:
        raise SystemExit("Error: not a U-Boot kernel image (uImage)")
    size = struct.unpack(">I", img[12:16])[0] + 64
    if size > len(img):
        raise SystemExit(f"Error: the kernel image is cut ({len(img)} of {size} bytes)")
    return img[32:64].split(b"\0")[0].decode(errors="replace")


def parse_volumes(out: str) -> dict[str, tuple[str, int]]:
    """Lines "<ubi0_N> <name> <bytes> <major:minor>" (VOLUMES_CMD) to {name: (node, bytes)}."""
    vols = {}
    for ln in out.splitlines():
        p = ln.split()
        if len(p) == 4 and p[2].isdigit():
            vols[p[1]] = (f"/dev/{p[0]}", int(p[2]))
    return vols


VOLUMES_CMD = ("for v in /sys/class/ubi/ubi0_*; do echo \"${v##*/} $(cat $v/name) $(cat $v/data_bytes) "
               "$(cat $v/dev)\"; done 2>/dev/null; true")
# The stock system has no device nodes for the UBI volumes (no mdev), and ubiupdatevol takes only
# /dev/ubiN_M names. Its /dev is a folder of the union root, written to the data volume: the nodes
# this run makes are listed in RAM and removed again (UNMKNODS_CMD) before the restart.
MADE_NODES = "/tmp/k6_made_nodes"
MKNODS_CMD = ("for v in /sys/class/ubi/ubi0_*; do n=/dev/${v##*/}; [ -c $n ] || "
              f"{{ /data/busybox mknod $n c $(sed 's/:/ /' $v/dev) && echo $n >> {MADE_NODES}; }}; done")
UNMKNODS_CMD = f"[ -f {MADE_NODES} ] && rm -f $(cat {MADE_NODES}) {MADE_NODES}; true"


class Installer:
    def __init__(self, remote: Remote, files: pathlib.Path, src: pathlib.Path, bins: pathlib.Path,
                 backups: pathlib.Path):
        self.r = remote
        self.kernel = files / "harmony-remote.uImage"
        self.rootfs = files / "harmony-remote-rootfs.sqfs"
        self.support = {dst: (src if n in ("init", "usb_gadget.sh") else bins) / n for n, dst in SUPPORT.items()}
        self.backups = backups
        self.mode = ""
        self.bb = ""      # BusyBox prefix for the applets the stock BusyBox lacks
        self.k6 = ""      # /kernel6 of the data volume
        self.vols: dict[str, tuple[str, int]] = {}

    def check_files(self) -> None:
        missing = [str(p) for p in (self.kernel, self.rootfs, *self.support.values()) if not p.is_file()]
        if missing:
            raise SystemExit("Error: not found: " + ", ".join(missing))
        name = uimage_name(self.kernel.read_bytes())
        if "harmony" not in name:
            raise SystemExit(f"Error: {self.kernel} is {name}, not the 6.18 remote kernel")

    def probe(self) -> None:
        self.mode = detect_mode(self.r.run("uname -r"))
        # kernel6/ at the data volume's top: on stock that is the writable layer of the union root
        # (its /mnt/data is a plain folder of the union), on 6.18 the volume is at /mnt/data
        self.k6 = "/kernel6" if self.mode == STOCK else "/mnt/data/kernel6"
        if self.mode == STOCK:
            self.bb = "/data/busybox "
            if self.r.run("/data/busybox ubiupdatevol --help >/dev/null 2>&1 && echo ok; true").strip() != "ok":
                raise SystemExit("Error: /data/busybox with ubiupdatevol is missing: install Harmony-NG first "
                                 "(remote/deploy_remote.py). Nothing was changed.")
        self.vols = parse_volumes(self.r.run(VOLUMES_CMD))
        if "kernel" not in self.vols:
            raise SystemExit("Error: the remote has no UBI volume \"kernel\". Nothing was changed.")
        if self.kernel.stat().st_size > self.vols["kernel"][1]:
            raise SystemExit(f"Error: the kernel ({self.kernel.stat().st_size} bytes) does not fit the \"kernel\" "
                             f"volume ({self.vols['kernel'][1]} bytes). Nothing was changed.")

    def backup(self) -> pathlib.Path:
        """Every UBI volume, as tools/rollback_remote_kernel6.py reads it. The mounted ones (data,
        log) can change while they are read: their check against a second read only warns."""
        bk = self.backups / f"remote-{datetime.datetime.now():%Y%m%d-%H%M%S}"
        print(f"=== Backing up the UBI volumes to {bk} (about 120 MB) ===")
        bk.mkdir(parents=True)
        mounted = self.r.run("cat /proc/mounts")
        for name, (dev, _) in sorted(self.vols.items(), key=lambda v: v[1][0]):
            local = bk / f"{dev.rsplit('/', 1)[1]}-{name}.img"
            try:
                self.r.pull(dev, local)
            except SystemExit:
                if f"ubi0:{name} " not in mounted:
                    raise
                print(f"  [!] {name} changed while it was read (mounted): the copy is from one moment of it")
            print(f"  {name}: {local.stat().st_size} bytes")
        return bk

    def push_atomic(self, local: pathlib.Path, remote: str, mode: str = "644") -> None:
        """Copied as <remote>.tmp, checked, then renamed: a cut copy never takes the name."""
        data = local.read_bytes()
        if local.name in ("init", "usb_gadget.sh"):   # scripts: a Windows checkout has CRLF
            data = data.replace(b"\r\n", b"\n")
        have = self.r.run(f"{self.bb}md5sum '{remote}' 2>/dev/null; true").split()[:1]
        if have == [hashlib.md5(data).hexdigest()]:
            return
        self.r.push(data, f"{remote}.tmp")
        self.r.run(f"chmod {mode} '{remote}.tmp' && mv -f '{remote}.tmp' '{remote}'")

    def stage(self) -> None:
        print(f"=== Copying the 6.18 files to {self.k6} ===")
        self.r.run(f"mkdir -p '{self.k6}'; rm -f '{self.k6}'/*.tmp; true")
        for dst, src in self.support.items():
            self.push_atomic(src, f"{self.k6}/{dst}", "755")
        have = self.r.run(f"{self.bb}md5sum '{self.k6}/rootfs.sqfs' 2>/dev/null; true").split()[:1]
        if have == [md5_file(self.rootfs)]:
            self.r.run(f"rm -f '{self.k6}/rootfs.sqfs.new'; true")
            print("  the root file system image is current")
        else:
            self.push_atomic(self.rootfs, f"{self.k6}/rootfs.sqfs.new")

    def write_kernel(self) -> None:
        """ubiupdatevol, then the volume read back. A failed write leaves the "kernel" volume
        unusable: the remote must not restart until a run of this tool wrote it."""
        print("=== Writing the 6.18 kernel to the \"kernel\" volume ===")
        dev = self.vols["kernel"][0]
        size = self.kernel.stat().st_size
        self.r.push(self.kernel, "/tmp/k6.uImage")
        out = self.r.run(f"{self.bb}ubiupdatevol {dev} /tmp/k6.uImage 2>&1; echo \"rc=$?\"", check=False)
        back = self.r.run(f"{self.bb}dd if={dev} bs={size} count=1 2>/dev/null | {self.bb}md5sum", check=False)
        self.r.run("rm -f /tmp/k6.uImage; true", check=False)
        if "rc=0" not in out or back.split()[:1] != [md5_file(self.kernel)]:
            if self.mode == CURRENT:
                self.r.run(f"rm -f '{self.k6}/rootfs.sqfs.new'; true", check=False)
            raise SystemExit("Error: the kernel write failed" + (f": {out.strip()}" if "rc=0" not in out else
                             " (read back differs)") + ". Do not restart or unplug the remote: run this tool "
                             "again now. (Without a working \"kernel\" volume, U-Boot's serial console can boot "
                             "the stock kernel2: ubi read c0700000 kernel2; bootm.)")

    def restart(self) -> None:
        bb = self.bb
        self.r.run(f"{bb}sync; /bin/sh -c true && ({bb}setsid {bb}sh -c 'sleep 2; {bb}reboot' "
                   ">/dev/null 2>&1 </dev/null &)", check=False, timeout=30)

    def wait_back(self) -> None:
        print("=== Waiting for the remote ===")
        time.sleep(20)
        end = time.time() + 300
        while time.time() < end:
            if self.r.reachable():
                rel = self.r.run("uname -r").strip()
                root = self.r.run("grep -c '^overlay / overlay' /proc/mounts; true").strip()
                have = self.r.run("md5sum /mnt/data/kernel6/rootfs.sqfs 2>/dev/null; true").split()[:1]
                if detect_mode(rel) != CURRENT or root != "1":
                    raise SystemExit(f"Error: the remote is back but not on the 6.18 root file system ({rel}). "
                                     "Over SSH: dmesg, ls /mnt/data/kernel6 (or /kernel6)")
                if have != [md5_file(self.rootfs)]:
                    raise SystemExit("Error: the new root file system image did not mount: the remote booted the "
                                     "previous one (rootfs.sqfs.old). Check the build and run this tool again.")
                print(f"  back: {rel}, root file system {have[0][:8]}")
                return
            time.sleep(5)
        raise SystemExit("Error: the remote did not come back within 5 minutes. Unplug and plug the USB cable; "
                         "the serial console shows the boot.")


def main() -> None:
    ap = argparse.ArgumentParser(description="Install or update the Linux 6.18 system of a Harmony screen remote over SSH")
    ap.add_argument("host", nargs="?", default=DEFAULT_HOST, help=f"remote IP (default {DEFAULT_HOST}, USB)")
    ap.add_argument("--key", "-k", help="SSH private key for root (default: SSH_KEY, ~/.ssh/harmony_owner_*)")
    ap.add_argument("--files", type=pathlib.Path,
                    help="folder with harmony-remote.uImage and harmony-remote-rootfs.sqfs "
                         "(default: the bundle's kernel6/, else build/output/kernel6_remote)")
    ap.add_argument("--yes", "-y", action="store_true", help="do not ask before the switch")
    ap.add_argument("--no-backup", action="store_true",
                    help="switch without a new backup (a complete one of this remote exists, e.g. from a run "
                         "that stopped at the kernel write)")
    ssh_hostkeys.add_reset_option(ap, "the remote")
    a = ap.parse_args()
    ssh_hostkeys.require_known_hosts()
    if getattr(a, "reset_host_key", False):
        ssh_hostkeys.reset_host(a.host)

    repo = HERE.parent
    if (repo / "kernel6" / "harmony-remote.uImage").is_file():   # release bundle: kernel6/, bin/
        files, src, bins = repo / "kernel6", repo / "kernel6", repo / "bin"
    else:
        files, src, bins = repo / "build" / "output" / "kernel6_remote", repo / "build" / "kernel6_remote", repo / "remote" / "bin"
    inst = Installer(Remote(a.host, find_key(a.key)), a.files or files, src, bins, repo / "backups")
    inst.check_files()
    if not inst.r.reachable():
        raise SystemExit(f"Error: no SSH login as root on {a.host}")
    inst.probe()
    print(f"=== {a.host}: " + ("stock kernel: switch to the Linux 6.18 system" if inst.mode == STOCK
                               else "6.18 system: update") + " ===")
    bk = None
    if inst.mode == STOCK:
        if not a.yes:
            print("The remote restarts on the 6.18 kernel; keep it on USB until it is back (about a minute).")
            if input("Continue? [y/N] ").strip().lower() not in ("y", "yes"):
                raise SystemExit("Nothing changed.")
    try:
        if inst.mode == STOCK:
            inst.r.run(MKNODS_CMD)
            if not a.no_backup:
                bk = inst.backup()
        inst.stage()
        inst.write_kernel()
    finally:
        if inst.mode == STOCK:
            inst.r.run(UNMKNODS_CMD, check=False)
    print("=== Restarting ===")
    inst.restart()
    inst.wait_back()
    print("Done." + (f" Backup for tools/rollback_remote_kernel6.py: {bk}" if bk else ""))


if __name__ == "__main__":
    main()
