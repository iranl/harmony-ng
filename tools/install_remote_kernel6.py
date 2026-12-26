#!/usr/bin/env python3
"""Install or update the Linux 6.18 system of a Harmony screen remote (Elite, Ultimate,
Touch, Pro 2400 remote: the one "Juniper" board) over SSH (USB network,
192.168.2.1; Windows, macOS, Linux: Python 3 and the OpenSSH client).

    python tools/install_remote_kernel6.py [remote-ip] [--key KEY] [--files DIR] [--yes] [--uboot-ng]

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
  6.18                    an update: the same files and kernel, no backup. Files of the overlay's
                          upper layer that the new image would not see through (a hand-copied
                          module, an older script) are found by comparing that layer with the
                          new image before the restart: its lib/modules/<release>/ of the new
                          kernel is removed whole (built for another kernel build, nothing in it
                          is right), the others are listed with how to remove them (--keep-upper:
                          no removal, all listed).

Before the first write to "kernel", the running stock kernel is checked (its image name must be
the running release, whose modules the stock root file system has) and kept on the remote as
kernel6/stock.uImage (+ .md5, stock.release): tools/rollback_remote_kernel6.py, the factory reset
and /kernel6/init take it back from there. Once the remote is back on the new system, this tool
confirms it (removes kernel6/rootfs.unconfirmed); /kernel6/init goes back from an image that was
never confirmed at the next boot. The confirmation covers the root file system image: a kernel-only
update that reaches init but brings no USB network has no automatic way back, so Menu + Off (the
stock reset, which writes the kept stock kernel back) is then the only exit.

--uboot-ng (opt-in, on a remote that runs the 6.18 system): U-Boot-NG, the USB fastboot recovery
bootloader (u-boot-ng-remote.uImage, build/build_uboot_ng.sh BOARDS=remote). The stock U-Boot boots
it from the "kernel" volume, and it boots the 6.18 kernel from a new volume "linux", made with
space from the stock cache volume (build/kernel6_remote/layout.sh: cache 4.8 MiB, linux 2.9 MiB,
the rest free). The boot area of the NAND is never written. The tool lays the volumes out, writes
the 6.18 kernel to "linux", then U-Boot-NG to "kernel", restarts and checks that U-Boot-NG started
the system (ubootng=1 in its command line). "kernel2" keeps the stock kernel: a cut U-Boot-NG write
starts the stock system (USB network and SSH; run the switch from there, then --uboot-ng again).
Later updates write the 6.18 kernel to "linux". The way back to stock (rollback_remote_kernel6.py,
Menu + Off, the factory reset) keeps U-Boot-NG: the stock kernel goes to "linux", which U-Boot-NG
then starts, and the cache grows back (layout.sh back). From that stock system this tool writes the
6.18 kernel to "linux" again (U-Boot-NG stays, also without --uboot-ng).

The remote needs Harmony-NG (remote/deploy_remote.py): its /data/busybox has the ubiupdatevol,
dd and md5sum the stock BusyBox lacks. /kernel6/init (build/kernel6_remote/init) mounts a new
root file system image (rootfs.sqfs.new) at the next boot and keeps the old one as
rootfs.sqfs.old, which boots when the new one does not mount.

Files, from the build: build/output/kernel6_remote/harmony-remote.uImage
(build/build_kernel6_remote.sh) and harmony-remote-rootfs.sqfs (build/build_rootfs6_remote.sh),
build/kernel6_remote/init, layout.sh and usb_gadget.sh (the rescue boot), remote/bin/busybox and
remote/bin/dropbearmulti_musl (static). From a release bundle (harmony-remote-*.zip): all from
its kernel6/ and bin/.
"""

from __future__ import annotations

import argparse
import contextlib
import datetime
import hashlib
import json
import pathlib
import shlex
import shutil
import struct
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import ssh_hostkeys  # noqa: E402
from install_kernel6 import Hub, find_key, md5_file  # noqa: E402
import backup_location  # noqa: E402
import backup_skip  # noqa: E402
import progress  # noqa: E402
import uncut  # noqa: E402

# What a confirm removes: the mark, and what an update over RF keeps until its confirm (remote_ui
# removes the same). Left behind, a later unconfirmed update would write that old kernel back
# next to a newer root file system.
CONFIRM_FILES = ("rootfs.unconfirmed", "system.rf", "kernel.old", "kernel.old.md5")


def rm_confirm(k6: str) -> str:
    return "rm -f " + " ".join(shlex.quote(f"{k6}/{f}") for f in CONFIRM_FILES)


# Decided by where this file is: backups/ of the checkout or release bundle as before
RUNS_IN_PLACE = backup_location.runs_in_place(HERE.parent)


def backup_folder() -> pathlib.Path:
    """backups/ of the checkout or release bundle; installed elsewhere, or with HNG_BACKUP_DIR set,
    the folder tools/backup_location.py picks"""
    return backup_location.resolve(HERE.parent / "backups", in_place=RUNS_IN_PLACE)


DEFAULT_HOST = "192.168.2.1"
STOCK, CURRENT = "stock", "current"
UIMAGE_MAGIC = 0x27051956
# printed when an update finds the remote on the bundle's system: tools/install_remote.py looks for this exact
# text in the output to skip the step, so never reword it (nor translate it)
SYSTEM_CURRENT = "the 6.18 system is current"
# what the rescue boot and /kernel6/init need next to the root file system image
SUPPORT = {"init": "init", "usb_gadget.sh": "usb_gadget.sh", "layout.sh": "layout.sh", "busybox": "busybox",
           "dropbearmulti_musl": "dropbearmulti"}
SOURCES = ("init", "usb_gadget.sh", "layout.sh")   # from build/kernel6_remote (the others: the binaries)
UBOOTNG_IMAGE = "u-boot-ng-remote.uImage"
UBOOTNG_MARK = "ubootng=1"   # U-Boot-NG adds it to the command line it gives Linux
LEB = 126976   # the remotes' UBI eraseblock
# Under U-Boot-NG the data volume takes all the free space (the cache and the stock root are small
# there: layout.sh), once, formatted anew (/kernel6/init and layout.sh growdata). Its files first
# come here, then go back: this copy, in the backup folder's remote-data/, is all there is of them
# meanwhile. growdata names it; restore.pending names it until it is back (a cut run: the next run
# puts it back first).
DATA = "/mnt/data"
DATA_COPIES = "remote-data"
GROW_MARK, RESTORE_MARK = f"{DATA}/kernel6/growdata", f"{DATA}/kernel6/restore.pending"
GROW_LOG = f"{DATA}/kernel6/growdata.log"   # what /kernel6/init and layout.sh growdata did
# the mounts on the data volume: the 6.18 kernel's /dev and the image's lower layer (the dirs stay)
DATA_TAR = f"cd {DATA} && printf './dev/*\\n./kernel6/rom/*\\n' > /tmp/data.x && tar cf - -X /tmp/data.x ."
DATA_SUMS = f"cd {DATA} && find . -xdev -type f -exec md5sum {{}} +"
# /data is the data volume's data/ (rcS binds it at boot, which on a volume formatted anew finds no
# data/ yet): bound once the files are back, as rcS does, for the checks and copies that follow
BIND_DATA = f"grep -q ' /data ' /proc/mounts || mount --bind {DATA}/data /data"
# remote_ui, its supervisor (init.sh stop: it restarts a killed remote_ui) and its watchdogs: nothing
# writes the data volume while it is copied. Then BusyBox feeds the hardware watchdog (60 s on 6.18),
# as rcS does when no remote_ui runs; START_UI hands it back to remote_ui (one opener at a time), but
# not while rcS holds the UI (no-ui, ui-upgrade-pending): the feeder goes on then.
STOP_UI = ("[ -x /data/init.sh ] && /data/init.sh stop >/dev/null 2>&1; "
           "killall -9 remote_watchdog.sh elite_watchdog.sh codex_watchdog.sh remote_ui watchdog 2>/dev/null; "
           "sleep 1; watchdog -T 60 -t 5 /dev/watchdog; true")
START_UI = (f"if [ ! -f {DATA}/kernel6/no-ui ] && [ ! -f {DATA}/kernel6/ui-upgrade-pending ]; then "
            "killall -9 watchdog 2>/dev/null; rm -f /tmp/remote_stop /tmp/elite_stop; "
            "(/data/init.sh start >/dev/null 2>&1 &); fi; true")


class Remote(Hub):
    name = "remote"
    # the remote's USB link can reset for a moment (a USB port that sags, #1114): a login or a copy
    # that fails on the link is tried again for up to a minute
    LINK_WAIT = 60


# What a switch without a backup loses (backup_skip.confirmed)
NO_BACKUP_WHY = ("No complete backup of this remote is on this computer. Its original \"kernel2\" can be saved only "
                 "now, before its first switch to the Linux 6.18 system: without this backup there is no way back to "
                 "its original firmware (tools/rollback_remote_kernel6.py needs it).")
# A backup's own record (backup()): which remote (the MD5 of its "mfg" volume, the factory data that
# differ on every remote and never change), each image's size and MD5, and whether the kernel image
# is the stock kernel kept on the remote instead of a read of the volume
MANIFEST = "device.json"


# The 6.18 root file system's dropbear (build/build_minimal_dropbear.sh arm) takes Ed25519 user
# keys only: root's authorized_keys (/home/root, on the data volume in both systems) must hold
# one, or the remote is not reachable over SSH on the new image (and /kernel6/init goes back from
# it, unconfirmed, at the next restart). The same patterns as build/deploy_hub.py
# ED25519_KEY_SKIP and ED25519_KEY_LINE (the Hub's dropbear; tests/test_install_remote_kernel6.py
# checks they are equal).
ED25519_KEY_SKIP = r"^[[:blank:]]*\(ssh-\|ecdsa-\|sk-\)[^[:blank:]]*[[:blank:]]ssh-ed25519 "
ED25519_KEY_LINE = (r'^\([[:blank:]]*\([^[:blank:]"]\|"[^"]*"\)\{1,\}[[:blank:]]\)\{0,1\}'
                    r"ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI[A-Za-z0-9+/]\{43\}\( \|$\)")
AUTHORIZED_KEYS = "/home/root/.ssh/authorized_keys"
ED25519_USER_KEY_CHECK = (
    f"f={AUTHORIZED_KEYS}; [ -f \"$f\" ] && grep -v '^[[:blank:]]*#' \"$f\" | grep -v '" + ED25519_KEY_SKIP + "' | "
    "grep -q '" + ED25519_KEY_LINE + "' && echo yes || echo no"
)
# /data/remote_ui is a shared-library build (the loader named in its first 1024 bytes, PT_INTERP)
SHARED_REMOTE_UI_CHECK = "dd if=/data/remote_ui bs=1024 count=1 2>/dev/null | grep -c ld-uClibc; true"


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
# /dev/ubiN_M names (ubimkvol and ubirmvol of layout.sh: /dev/ubi0). Its /dev is a folder of the union root, written to the data volume: the nodes
# this run makes are listed in RAM and removed again (UNMKNODS_CMD) before the restart.
MADE_NODES = "/tmp/k6_made_nodes"
MKNODS_CMD = ("for v in /sys/class/ubi/ubi0 /sys/class/ubi/ubi0_*; do n=/dev/${v##*/}; [ -c $n ] || "
              f"{{ /data/busybox mknod $n c $(sed 's/:/ /' $v/dev) && echo $n >> {MADE_NODES}; }}; done")
UNMKNODS_CMD = f"[ -f {MADE_NODES} ] && rm -f $(cat {MADE_NODES}) {MADE_NODES}; true"

# kernel6/upper, the overlay's writable layer on the 6.18 system, survives image updates: a file put
# in / for one image (a module copied by hand, a script edited in place) keeps hiding the same path
# of every later image. UPPER_LIST_CMD lists its non-directory entries, one line each:
# "<1 if the new image has that path, else 0> <c|l|f> <major:minor of a c, else -> ./<path>".
UPPER_LIST_CMD = ("cd {upper} && find . ! -type d | while IFS= read -r p; do "
                  "if [ -e {image}/\"$p\" ] || [ -L {image}/\"$p\" ]; then i=1; else i=0; fi; "
                  "if [ -c \"$p\" ]; then t=\"c $(stat -c %t:%T \"$p\")\"; elif [ -L \"$p\" ]; then t=\"l -\"; "
                  "else t=\"f -\"; fi; echo \"$i $t $p\"; done")
UPPER_LISTED = "upper-listed"
UPPER_MODULES = "upper-modules"   # the upper layer has lib/modules/<release> of the new kernel
# the seconds a listing or removal may take: after the kernel write nothing may stop the restart
UPPER_TIMEOUT = 120
# What the remote's own programs write to / on the 6.18 system (so to this layer): remote_ui's
# time zone (remote_rf_sync.c), init.sh's watchdog mark, the RF update's rcS.local. Not stale copies.
EXPECTED_UPPER = frozenset({"etc/TZ", "etc/nowatchdog", "etc/init.d/rcS.local"})


def upper_check_cmd(k6: str, release: str) -> str:
    """UPPER_MODULES when the upper layer has lib/modules/<release> (also an empty, opaque one,
    which the listing does not show); then mount the image the next boot takes (rootfs.sqfs.new,
    else rootfs.sqfs) read-only on a temporary folder and list the upper layer against it
    (UPPER_LIST_CMD), then UPPER_LISTED. No upper layer: just UPPER_LISTED. The image is unmounted
    again whatever the listing does."""
    upper = f"{k6}/upper"
    listing = UPPER_LIST_CMD.format(upper=upper, image='"$d"')
    return (f"[ -d {upper} ] || {{ echo {UPPER_LISTED}; exit 0; }}; "
            f"[ -d {shlex.quote(f'{upper}/lib/modules/{release}')} ] && echo {UPPER_MODULES}; "
            f"img={k6}/rootfs.sqfs.new; [ -f $img ] || img={k6}/rootfs.sqfs; "
            "d=$(mktemp -d /tmp/k6new.XXXXXX) || exit 1; "
            f"if mount -t squashfs -o loop,ro $img \"$d\"; then ({listing}) && echo {UPPER_LISTED}; "
            "umount \"$d\"; fi; rmdir \"$d\"")


def remove_modules_cmd(k6: str, release: str) -> str:
    """Remove the upper layer's lib/modules/<release> whole: its files, whiteouts and opaque
    folders all hide the new kernel's modules. Every error, the cd's included, on stdout."""
    return f"{{ cd {k6}/upper && rm -rf -- {shlex.quote(f'lib/modules/{release}')}; }} 2>&1; sync"


def stale_upper(listing: str, release: str) -> tuple[list[str], list[str]]:
    """From UPPER_LIST_CMD lines: (the files under lib/modules/<release>/, whether the image has
    them or not, which go with that folder (remove_modules_cmd); the other files that hide a path
    of the new image). Whiteouts (character devices 0:0: a path of the image deleted on purpose)
    and EXPECTED_UPPER are neither."""
    modules = f"lib/modules/{release}/"
    remove: list[str] = []
    warn: list[str] = []
    for ln in listing.splitlines():
        parts = ln.split(" ", 3)
        if len(parts) != 4 or parts[0] not in ("0", "1") or not parts[3].startswith("./"):
            continue
        in_image, kind, dev, path = parts[0] == "1", parts[1], parts[2], parts[3][2:]
        if kind == "c" and dev == "0:0":
            continue
        if path.startswith(modules):
            remove.append(path)
        elif in_image and path not in EXPECTED_UPPER:
            warn.append(path)
    return remove, warn


class Installer:
    def __init__(self, remote: Remote, files: pathlib.Path, src: pathlib.Path, bins: pathlib.Path,
                 backups: pathlib.Path, scripts: pathlib.Path | None = None):
        self.r = remote
        self.kernel = files / "harmony-remote.uImage"
        self.rootfs = files / "harmony-remote-rootfs.sqfs"
        self.support = {dst: (src if n in SOURCES else bins) / n for n, dst in SUPPORT.items()}
        # the reset script Settings runs (/data/factory_reset.sh): it must know the 6.18 system
        self.reset_script = scripts / "factory_reset.sh" if scripts else None
        self.backups = backups
        self.mode = ""
        self.bb = ""      # BusyBox prefix for the applets the stock BusyBox lacks
        self.k6 = ""      # /kernel6 of the data volume
        self.vols: dict[str, tuple[str, int]] = {}
        self.fallback = False   # "kernel2" holds the kept stock kernel (ensure_stock_fallback)
        self.skip = backup_skip.SkipRequest(None)   # --skip-file: a skip of the running backup
        self.unattended = False   # --no-backup-without-rollback
        self.earlier: pathlib.Path | None = None   # a complete backup of this remote (complete_backup)
        self.ubootng: pathlib.Path | None = None   # --uboot-ng: the U-Boot-NG image to install
        self.ng = False      # "kernel" holds U-Boot-NG (and "linux" the 6.18 kernel)
        self.to_ng = False   # this run moves the 6.18 kernel to "linux" (--uboot-ng)

    def check_files(self) -> None:
        need = [self.kernel, self.rootfs, *self.support.values()] + ([self.reset_script] if self.reset_script else [])
        missing = [str(p) for p in need if not p.is_file()]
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
            if self.r.run("/data/busybox ubiupdatevol --help >/dev/null 2>&1 && /data/busybox stat / >/dev/null 2>&1 && echo ok; true").strip() != "ok":
                raise SystemExit("Error: /data/busybox is missing or cannot run on this stock kernel "
                                 "(64-bit time BusyBox from 6.18): run remote/deploy_remote.py first to install "
                                 "busybox_stock. Nothing was changed.")
        # the stock system finishes a 6.18 factory reset through /data/init.sh (the pending mark);
        # an older Harmony-NG lacks that step, and its init.sh is not replaced here (it goes with
        # the remote's binaries)
        if self.r.run("grep -c factory_reset_pending /data/init.sh 2>/dev/null; true").strip() in ("", "0"):
            raise SystemExit("Error: /data/init.sh is from an older Harmony-NG: a factory reset started on 6.18 would "
                             "not finish on the stock system, and a later update would then reset without asking. "
                             "Update it first (remote/deploy_remote.py). Nothing was changed.")
        self.vols = parse_volumes(self.r.run(VOLUMES_CMD))
        if "kernel" not in self.vols:
            raise SystemExit("Error: the remote has no UBI volume \"kernel\". Nothing was changed.")
        # U-Boot-NG in "kernel": the 6.18 kernel goes to "linux". Also on the stock system, which
        # U-Boot-NG starts from "linux" after a way back to stock: U-Boot-NG stays (USB recovery)
        if "linux" in self.vols:
            if self.mode == STOCK:
                self.r.run(MKNODS_CMD, check=False)   # the stock system has no UBI device nodes
            try:
                self.ng = self.volume_name("kernel").startswith("U-Boot-NG ")
            finally:
                if self.mode == STOCK:
                    self.r.run(UNMKNODS_CMD, check=False)
        if self.ng:
            print("  U-Boot-NG starts this remote: " + ("it runs stock from the \"linux\" volume, where the 6.18 "
                  "kernel goes; U-Boot-NG stays" if self.mode == STOCK else
                  "the 6.18 kernel is in the \"linux\" volume"))
        if self.kernel.stat().st_size > self.vols["kernel"][1]:
            raise SystemExit(f"Error: the kernel ({self.kernel.stat().st_size} bytes) does not fit the \"kernel\" "
                             f"volume ({self.vols['kernel'][1]} bytes). Nothing was changed.")
        if self.mode == STOCK:
            # a stale mark from a remote taken back to stock while unconfirmed would make
            # /kernel6/init revert the reinstall at its first boot
            self.r.run(f"{rm_confirm(self.k6)}; true", check=False)
        elif self.confirm():
            print("  the running 6.18 root file system is confirmed")
        elif self.booted_rootfs() == "rootfs.sqfs.old":
            have = self.r.run(f"md5sum '{self.k6}/rootfs.sqfs' 2>/dev/null; true").split()[:1]
            if have == [md5_file(self.rootfs)]:
                raise SystemExit("Error: the remote runs its previous root file system (rootfs.sqfs.old): this image "
                                 "did not mount or gave no SSH here. Check the build. Nothing was changed.")
        failed = self.r.run(f"md5sum '{self.k6}/rootfs.sqfs.failed' 2>/dev/null; true").split()[:1]
        if failed == [md5_file(self.rootfs)]:
            raise SystemExit(f"Error: this image is the remote's {self.k6}/rootfs.sqfs.failed: it did not mount or gave "
                             "no SSH here. Check the build (to try it again anyway, remove that file on the remote). "
                             "Nothing was changed.")

    @property
    def kvol(self) -> str:
        """The volume of the 6.18 kernel: "linux" under U-Boot-NG (or once this run installs it), else
        "kernel", which the stock U-Boot boots."""
        return "linux" if (self.ng or self.to_ng) and "linux" in self.vols else "kernel"

    def volume_name(self, vol: str) -> str:
        """The uImage name at the start of a volume (empty when it holds none)"""
        return self.r.run(f"{self.bb}dd if={self.vols[vol][0]} bs=64 count=1 2>/dev/null | "
                          f"{self.bb}dd bs=1 skip=32 count=32 2>/dev/null | {self.bb}tr -d '\\000'; true",
                          check=False).strip()

    def check_ubootng(self) -> None:
        """--uboot-ng: the image is U-Boot-NG for the remotes; only on the 6.18 system, which keeps
        the stock kernel in "kernel2" (ensure_stock_fallback): the way back for a cut U-Boot-NG write"""
        if self.mode != CURRENT:
            raise SystemExit("Error: --uboot-ng installs on the 6.18 system: switch first (this tool without "
                             "--uboot-ng), then run it again with --uboot-ng. Nothing was changed.")
        name = uimage_name(self.ubootng.read_bytes())
        if not (name.startswith("U-Boot-NG ") and name.endswith(" remote")):
            raise SystemExit(f"Error: {self.ubootng} is {name}, not U-Boot-NG for the remotes. Nothing was changed.")
        if self.ubootng.stat().st_size > self.vols["kernel"][1]:
            raise SystemExit(f"Error: {self.ubootng} does not fit the \"kernel\" volume. Nothing was changed.")

    def ubootng_current(self) -> bool:
        """The "kernel" volume starts with this U-Boot-NG image (read back, MD5)"""
        return self.volume_starts_with("kernel", self.ubootng)

    def volume_starts_with(self, vol: str, image: pathlib.Path) -> bool:
        if vol not in self.vols:
            return False
        dev, size = self.vols[vol][0], image.stat().st_size
        back = self.r.run(f"{self.bb}dd if={dev} bs={size} count=1 2>/dev/null | {self.bb}md5sum", check=False)
        return back.split()[:1] == [md5_file(image)]

    def ubootng_layout(self) -> None:
        """The U-Boot-NG volumes (layout.sh ubootng: cache small, "linux" and "ngboot" made). Nothing in it
        is needed to start: a cut leaves the 6.18 kernel in "kernel", and a rerun goes on."""
        print("=== U-Boot-NG volumes: a small cache, \"linux\" for the 6.18 kernel, \"ngboot\" ===")
        out = self.r.run(f"sh '{self.k6}/layout.sh' ubootng 2>&1; echo \"rc=$?\"", check=False)
        for ln in out.splitlines():
            if ln.startswith("layout: "):
                print(f"  {ln.removeprefix('layout: ')}")
        self.vols = parse_volumes(self.r.run(VOLUMES_CMD))
        if "rc=0" not in out or "linux" not in self.vols:
            raise SystemExit("Error: the U-Boot-NG volumes could not be made" +
                             (f": {out.strip()}" if "rc=0" not in out else "") +
                             ". The 6.18 kernel in \"kernel\" was not touched: run this tool again.")
        if self.kernel.stat().st_size > self.vols["linux"][1]:
            raise SystemExit("Error: the kernel does not fit the \"linux\" volume. \"kernel\" was not touched.")
        self.to_ng = True

    def write_ubootng(self) -> None:
        """U-Boot-NG over "kernel", read back. Cut: the stock U-Boot boots the stock "kernel2"."""
        print("=== Writing U-Boot-NG to the \"kernel\" volume ===")
        self.r.push(self.ubootng.read_bytes(), "/tmp/ubootng.uImage")
        out = self.r.run(f"ubiupdatevol {self.vols['kernel'][0]} /tmp/ubootng.uImage 2>&1; echo \"rc=$?\"",
                         check=False)
        written = self.ubootng_current()
        self.r.run("rm -f /tmp/ubootng.uImage; true", check=False)
        if "rc=0" not in out or not written:
            raise SystemExit("Error: the U-Boot-NG write failed" + (f": {out.strip()}" if "rc=0" not in out else
                             " (read back differs)") + ". Run this tool again now with --uboot-ng. (If the remote "
                             "restarts first, the stock U-Boot boots the stock kernel in \"kernel2\": the stock "
                             "system with USB network and SSH. Run this tool from there without --uboot-ng, then "
                             "again with it.)")

    @property
    def host(self) -> str:
        return getattr(self.r, "host", DEFAULT_HOST)

    def check_user_key(self) -> None:
        """Root's authorized_keys holds an Ed25519 key, the only kind the new image's dropbear
        takes. Without one the install would end with "did not come back" and a revert."""
        if self.r.run(ED25519_USER_KEY_CHECK, check=False).strip() == "yes":
            return
        raise SystemExit(f"Error: {AUTHORIZED_KEYS} on the remote holds no Ed25519 key. The Linux 6.18 root file "
                         "system's SSH server takes Ed25519 keys only (no RSA or ECDSA), so the remote would not be "
                         "reachable over SSH after the restart. Add one first, for example:\n"
                         "  ssh-keygen -t ed25519 -f ~/.ssh/harmony_owner_ed25519\n"
                         f"  ssh root@{self.host} 'cat >> {AUTHORIZED_KEYS}' < ~/.ssh/harmony_owner_ed25519.pub\n"
                         "then run this tool again with --key ~/.ssh/harmony_owner_ed25519. Nothing was changed.")

    def keep_static_fallback(self) -> None:
        """A shared-library remote_ui (sent over RF to a remote whose root file system has the C
        library) does not start on an image without that library, such as an older one this tool
        installs. init.sh then starts /data/remote_ui.static, which the RF update keeps; when it
        is not there (a remote updated before that), the bundle's static remote_ui goes there."""
        if self.mode != CURRENT or self.r.run(SHARED_REMOTE_UI_CHECK, check=False).strip() in ("", "0"):
            return
        if self.r.run("[ -x /data/remote_ui.static ] && echo yes; true", check=False).strip() == "yes":
            return
        static = self.support["busybox"].parent / "remote_ui"
        if not static.is_file():
            print(f"  [!] /data/remote_ui is a shared-library build and {static} is missing: no static fallback "
                  "for a root file system without its C library")
            return
        print("=== Keeping a static remote_ui as /data/remote_ui.static (the remote's is a shared-library build) ===")
        self.push_atomic(static, "/data/remote_ui.static", "755")

    def keep_stock_kernel(self, img: bytes) -> None:
        """The running stock kernel (a copy of the "kernel" volume) to kernel6/stock.uImage, after
        checking it is the running one: a kernel of another release would boot without modules
        (no USB network, no SSH)."""
        rel = self.r.run("uname -r").strip()
        name = uimage_name(img)
        if not name.endswith(rel):
            raise SystemExit(f"Error: the \"kernel\" volume holds {name}, not the running stock kernel {rel}. "
                             "Nothing was changed.")
        img = img[:struct.unpack(">I", img[12:16])[0] + 64]
        print(f"=== Keeping the stock kernel {name} on the remote ({self.k6}/stock.uImage) ===")
        self.r.run(f"mkdir -p '{self.k6}'")
        self.push_bytes(img, f"{self.k6}/stock.uImage")
        self.push_bytes(hashlib.md5(img).hexdigest().encode(), f"{self.k6}/stock.uImage.md5")
        self.push_bytes(rel.encode(), f"{self.k6}/stock.release")

    def stock_kernel_image(self, bk: pathlib.Path | None) -> bytes:
        """The "kernel" volume as the backup has it, else read from the remote."""
        if bk is not None:
            found = sorted(bk.glob("ubi0_*-kernel.img"))
            if len(found) == 1:
                return found[0].read_bytes()
        backup_location.mkdir(self.backups)
        local = self.backups / "stock-kernel.tmp"
        try:
            self.r.pull(self.vols["kernel"][0], local)
            return local.read_bytes()
        finally:
            local.unlink(missing_ok=True)

    def keep_stock_kernel_unchecked(self, img: bytes) -> None:
        """A stock kernel from a backup, on a remote that runs 6.18 (its stock release cannot be read)."""
        img = img[:struct.unpack(">I", img[12:16])[0] + 64]
        rel = uimage_name(img).removeprefix("Linux-")
        print(f"=== Keeping the stock kernel Linux-{rel} of the backup on the remote ===")
        self.push_bytes(img, f"{self.k6}/stock.uImage")
        self.push_bytes(hashlib.md5(img).hexdigest().encode(), f"{self.k6}/stock.uImage.md5")
        self.push_bytes(rel.encode(), f"{self.k6}/stock.release")

    def has_stock_kernel(self) -> bool:
        return self.r.run(f"[ -s '{self.k6}/stock.uImage.md5' ] && echo yes; true").strip() == "yes"

    def stock_copy_valid(self) -> bool:
        """kernel6/stock.uImage matches its stored checksum (whatever kernel runs now)."""
        want = self.r.run(f"cat {self.k6}/stock.uImage.md5 2>/dev/null; true").strip()
        have = self.r.run(f"{self.bb}md5sum '{self.k6}/stock.uImage' 2>/dev/null; true").split()[:1]
        return bool(want) and have == [want]

    def stock_kernel_kept(self) -> bool:
        """A valid copy of the running stock kernel is already on the remote: its stored checksum
        matches the file and its release is the running one. A rerun after a failed kernel write
        then reuses it instead of reading the "kernel" volume, which that write left cut."""
        if self.r.run(f"cat {self.k6}/stock.release 2>/dev/null; true").strip() != self.r.run("uname -r").strip():
            return False
        return self.stock_copy_valid()

    def ensure_stock_fallback(self) -> None:
        """Write the kept, release-matched stock kernel to the "kernel2" volume, so U-Boot's own
        fallback (kernel -> kernel2) starts a working stock system if a write to "kernel" is ever
        cut. Done before "kernel" is touched (at the switch, and at every 6.18 update, which covers
        remotes switched before "kernel2" was written): a failure here stops before "kernel".
        Skipped when "kernel2" already holds this image."""
        kv = self.vols.get("kernel2")
        if not kv:
            print("  [!] no \"kernel2\" volume: U-Boot has no stock fallback if a kernel write is cut")
            return
        want = self.r.run(f"cat {self.k6}/stock.uImage.md5 2>/dev/null; true").strip()
        size = self.r.run(f"{self.bb}wc -c < {self.k6}/stock.uImage 2>/dev/null; true").strip()
        if not want or not size.isdigit():
            raise SystemExit("Error: no kept stock kernel for the U-Boot fallback. Nothing was changed.")
        read_back = f"{self.bb}dd if={kv[0]} bs={size} count=1 2>/dev/null | {self.bb}md5sum"
        if self.r.run(read_back, check=False).split()[:1] == [want]:
            self.fallback = True
            return
        print("=== Writing the stock kernel to \"kernel2\" (U-Boot fallback) ===")
        with uncut.section("writing the stock kernel to \"kernel2\""):
            out = self.r.run(f"{self.bb}ubiupdatevol {kv[0]} {self.k6}/stock.uImage 2>&1; echo \"rc=$?\"", check=False)
            written = "rc=0" in out and self.r.run(read_back, check=False).split()[:1] == [want]
        if not written:
            raise SystemExit("Error: writing the stock kernel to \"kernel2\" failed" +
                             (f": {out.strip()}" if "rc=0" not in out else " (read back differs)") +
                             ". The \"kernel\" volume was not touched: run this tool again.")
        self.fallback = True

    def booted_rootfs(self) -> str:
        """The root file system image the running 6.18 system mounted, from the loop device's
        backing file: "rootfs.sqfs" when the current image booted, "rootfs.sqfs.old" on the
        fallback. Empty when it cannot be read."""
        out = self.r.run("cat /sys/class/block/loop*/loop/backing_file 2>/dev/null; true")
        for ln in out.splitlines():
            name = ln.split(" (deleted)")[0].strip().rsplit("/", 1)[-1]
            if name in ("rootfs.sqfs", "rootfs.sqfs.old"):
                return name
        return ""

    def confirm(self) -> bool:
        """Remove the unconfirmed mark once the running 6.18 system booted the current image
        (rootfs.sqfs, not the fallback .old). /kernel6/init reverts an image that stays unconfirmed
        at the next boot, so a rerun after a timeout must confirm, not stage and restart into a
        revert."""
        if self.booted_rootfs() != "rootfs.sqfs":
            return False
        self.r.run(f"{rm_confirm('/mnt/data/kernel6')}; sync")
        return True

    def check_space(self) -> None:
        """Room in the data volume for the new root file system image next to the current one."""
        need = self.rootfs.stat().st_size + sum(p.stat().st_size for p in self.support.values()) + (1 << 20)
        if self.mode == STOCK and "kernel" in self.vols:
            need += self.vols["kernel"][1]   # the switch first keeps the stock kernel (stock.uImage) here
        out = self.r.run(f"{self.bb}df -k /mnt/data | sed -n 2p; true").split()
        if len(out) >= 4 and out[3].isdigit() and int(out[3]) * 1024 < need:
            raise SystemExit(f"Error: the data volume has {out[3]} KB free, {need // 1024} KB needed. "
                             "Nothing was changed.")

    def mfg_md5(self) -> str | None:
        """The MD5 of the "mfg" volume: which remote this is (MANIFEST); None without one"""
        if "mfg" not in self.vols:
            return None
        out = self.r.run(f"{self.bb}md5sum '{self.vols['mfg'][0]}' 2>/dev/null; true").split()[:1]
        return out[0] if out else None

    def holds_stock_kernel(self, img: bytes, kept: bool) -> bool:
        """The remote's stock kernel is the one img starts with (a copy of the "kernel" volume, or the kept
        stock kernel): read from that volume, or with kept (a cut write left the volume unreadable) the
        kept one. Only the kernel itself: a rollback writes it back without the volume's old padding."""
        try:
            uimage_name(img)
        except SystemExit:   # no kernel image, or a cut one
            return False
        size = struct.unpack(">I", img[12:16])[0] + 64
        have = self.r.run(f"cat {self.k6}/stock.uImage.md5 2>/dev/null; true" if kept else
                          f"{self.bb}dd if={self.vols['kernel'][0]} bs={size} count=1 2>/dev/null | {self.bb}md5sum",
                          check=False).split()[:1]
        return have == [hashlib.md5(img[:size]).hexdigest()]

    def backup_of_this_remote(self, d: pathlib.Path, mfg: str, kept: bool) -> bool:
        """d holds every volume of this remote at the size the remote gives (its "mfg" image this
        remote's and not blank, which would tell no remote from another; its kernel the remote's stock
        kernel, see holds_stock_kernel, maybe the kept one when MANIFEST says so), and each image the MD5
        MANIFEST names when it has one. A backup folder takes its name once every image was read and
        checked (backup()), so one without MANIFEST (an older version) still counts."""
        try:
            manifest = json.loads((d / MANIFEST).read_text(encoding="utf-8")) if (d / MANIFEST).is_file() else {}
        except (OSError, ValueError):
            return False
        files = manifest.get("files", {})
        images = {name: d / f"{dev.rsplit('/', 1)[1]}-{name}.img" for name, (dev, _) in self.vols.items()}
        if not images["mfg"].is_file() or md5_file(images["mfg"]) != mfg:
            return False
        if len(set(images["mfg"].read_bytes())) < 2:
            return False
        for name, (_, size) in self.vols.items():
            img = images[name]
            trimmed = name == "kernel" and manifest.get("kernel") == "kept"
            if not img.is_file() or not (trimmed or img.stat().st_size == size):
                return False
            if img.name in files and files[img.name].get("md5") != md5_file(img):
                return False
        return self.holds_stock_kernel(images["kernel"].read_bytes(), kept)

    def complete_backup(self, kept: bool) -> pathlib.Path | None:
        """The newest complete backup of this remote on this computer (backup_of_this_remote); also
        kept as self.earlier"""
        mfg = self.mfg_md5()
        found = sorted((d for d in self.backups.glob("remote-*") if d.is_dir() and not d.name.endswith(".partial")),
                       reverse=True) if mfg else []
        self.earlier = next((d for d in found if self.backup_of_this_remote(d, mfg, kept)), None)
        return self.earlier

    def skip_now(self) -> bool:
        """The --skip-file asks to skip the running backup: at once when a complete backup of this
        remote is here, else when the user agrees (backup_skip.confirmed)"""
        if not self.skip():
            return False
        self.skip.clear()
        print("=== Skipping the backup was asked ===", flush=True)
        return self.earlier is not None or backup_skip.confirmed(NO_BACKUP_WHY, self.unattended)

    def switch_backup(self, kept: bool, new: bool = False, none: bool = False) -> pathlib.Path | None:
        """The backup for a rollback of the switch: a complete one of this remote on this computer, else
        a new one (also with new: --backup). none (--no-backup), or a skip while it runs, goes without
        one only when the user agrees (backup_skip.confirmed); then None. Says which it is
        (backup_skip.SKIPPED_*)."""
        earlier = self.complete_backup(kept)
        if earlier and not new:
            print("  a complete backup of this remote is on this computer: no new one (--backup takes one)")
            bk = earlier
        elif none and not earlier:
            if not backup_skip.confirmed(NO_BACKUP_WHY, self.unattended):
                raise SystemExit("Nothing was changed. Run this tool again without --no-backup to back the remote up.")
            bk = None
        else:
            self.r.check_link()
            bk = self.backup(kept) or earlier
        if bk is None:
            print(backup_skip.SKIPPED_NONE, flush=True)
        elif bk == earlier:
            print(backup_skip.SKIPPED_KEPT + str(earlier), flush=True)
        return bk

    def backup(self, kept: bool = False) -> pathlib.Path | None:
        """Every UBI volume, as tools/rollback_remote_kernel6.py reads it, in one stream. The mounted
        ones (data, log) can change while they are read: their check against the remote only warns.
        With kept (a rerun after a cut kernel write, which leaves "kernel" unreadable), the backup's
        kernel is the stock kernel kept on the remote instead of a read of that volume. Read into
        <name>.partial, renamed once every volume is there: a stopped backup never looks complete,
        and one that fails, is stopped or skipped (skip_now: then None) is deleted."""
        bk = self.backups / f"remote-{datetime.datetime.now():%Y%m%d-%H%M%S}"
        total = sum(size for name, (_, size) in self.vols.items() if not (kept and name == "kernel"))
        print(f"=== Backing up the UBI volumes to {bk} ({total / 2**20:.0f} MB) ===", flush=True)
        backup_location.mkdir(self.backups)
        partial = bk.with_name(bk.name + ".partial")
        partial.mkdir(parents=True, exist_ok=True)   # a stop in this very second left it
        try:
            mounted = self.r.run("cat /proc/mounts")
            vols = sorted(self.vols.items(), key=lambda v: v[1][0])
            images = {name: partial / f"{dev.rsplit('/', 1)[1]}-{name}.img" for name, (dev, _) in vols}
            if kept:
                self.r.pull(f"{self.k6}/stock.uImage", images["kernel"])
                print(f"  kernel: {images['kernel'].stat().st_size} bytes (the kept stock kernel, not read from "
                      "the volume)")
            with backup_skip.skippable(self.skip):
                differ = self.r.pull_volumes([(dev, size, images[name]) for name, (dev, size) in vols
                                              if not (kept and name == "kernel")], self.skip_now, self.bb)
            if differ is None:
                shutil.rmtree(partial)
                return None
            for name, (dev, _) in vols:
                if dev in differ:
                    if f"ubi0:{name} " not in mounted:
                        raise SystemExit(f"Error: the copy of {dev} does not match the remote")
                    print(f"  [!] {name} changed while it was read (mounted): the copy is from one moment of it")
                if not (kept and name == "kernel"):
                    print(f"  {name}: {images[name].stat().st_size} bytes")
            files = {img.name: {"bytes": img.stat().st_size, "md5": md5_file(img)} for img in images.values()}
            mfg = images.get("mfg")
            (partial / MANIFEST).write_text(json.dumps({
                "device": "remote", "mfg_md5": files[mfg.name]["md5"] if mfg else None,
                "kernel": "kept" if kept else "volume", "files": files}, indent=1) + "\n", encoding="utf-8")
        except BaseException:
            shutil.rmtree(partial, ignore_errors=True)
            raise
        partial.rename(bk)
        return bk

    def data_room(self) -> int:
        """The free eraseblocks the data volume would grow by"""
        out = self.r.run("cat /sys/class/ubi/ubi0/avail_eraseblocks 2>/dev/null; true").strip()
        return int(out) if out.isdigit() else 0

    def data_sums(self) -> dict[str, str]:
        """The data volume's files ("./path"): their MD5"""
        sums = {}
        for ln in self.r.run(DATA_SUMS, timeout=900).splitlines():
            md5, _, name = ln.partition("  ")
            if name:
                sums[name] = md5
        return sums

    def copy_data(self) -> pathlib.Path:
        """The whole data volume into a tar in the backup folder, checked file by file"""
        d = backup_folder() / DATA_COPIES
        d.mkdir(parents=True, exist_ok=True)
        tar = d / f"{(self.mfg_md5() or 'remote')[:12]}-{time.strftime('%Y%m%d-%H%M%S')}.tar"
        print(f"=== Copying the data volume to {tar} ===")
        part = tar.with_suffix(".partial")
        meter = progress.Meter(None)
        try:
            with part.open("wb") as f:
                r = progress.stream(self.r._cmd(DATA_TAR), f, meter, 1800)
        except BaseException:   # a timeout, Ctrl-C: no part copy left behind
            part.unlink(missing_ok=True)
            raise
        meter.end()
        if r.returncode != 0:
            part.unlink(missing_ok=True)
            raise SystemExit(f"Error: copying the data volume: {r.stderr.decode(errors='replace').strip()}. "
                             "Nothing was changed.")
        have, want = tar_sums(part), self.data_sums()
        if have != want:
            part.unlink(missing_ok=True)
            odd = sorted(set(have.items()) ^ set(want.items()))[:3]
            raise SystemExit(f"Error: the copy of the data volume differs from it ({odd}). Nothing was changed.")
        part.rename(tar)
        print(f"  {len(have)} files, {tar.stat().st_size // 1024} KB")
        return tar

    def restore_data(self, tar: pathlib.Path) -> None:
        """The data volume's files back from that copy, checked file by file"""
        print(f"=== Putting the data volume's files back from {tar} ===")
        data = tar.read_bytes()
        meter = progress.Meter(len(data))
        r = ssh_hostkeys.run_with_input(self.r._cmd(f"tar xf - -C {DATA} && sync"), data, timeout=1800,
                                        sent=meter.add)
        meter.end()
        want, have = tar_sums(tar), self.data_sums()
        bad = sorted(n for n, md5 in want.items() if have.get(n) != md5)
        if r.returncode != 0 or bad:
            raise SystemExit("Error: putting the data volume's files back failed" +
                             (f" ({bad[:3]})" if bad else f": {r.stderr.decode(errors='replace').strip()}") +
                             f". Run this tool again: it puts them back from {tar} first.")
        self.r.run(BIND_DATA)
        self.r.run(f"rm -f {RESTORE_MARK}; sync")
        print(f"  {len(want)} files back")

    def pending_data(self) -> pathlib.Path | None:
        """The copy a reformatted data volume still waits for (restore.pending, a cut run); None when
        none waits. A copy this computer does not have stops the run."""
        name = self.r.run(f"cat {RESTORE_MARK} 2>/dev/null; true").strip()
        if not name:
            return None
        tar = backup_folder() / DATA_COPIES / pathlib.Path(name).name
        if not tar.is_file():
            raise SystemExit(f"Error: the remote's data volume was formatted anew and waits for its files from "
                             f"{name}, which is not in {tar.parent} on this computer: run this tool where that "
                             "copy is (or with --backup-dir to the folder that holds remote-data/).")
        return tar

    def grow_data(self) -> None:
        """Under U-Boot-NG: the data volume grown by all the free space and formatted anew, its files
        copied here first and back after, then the kernel and the root file system image written
        again (a forced install) and the remote restarted on them."""
        room = self.data_room()
        if room <= 0:
            return
        print(f"=== The data volume: {room} free eraseblocks ({room * LEB / 1e6:.1f} MB) added to it ===")
        self.r.run(STOP_UI)
        try:
            tar = self.copy_data()
        except BaseException:
            self.r.run(START_UI, check=False)   # nothing changed: the remote as it was
            raise
        with uncut.section("formatting the data volume anew, then putting its files back"):
            print("=== Restarting: the remote formats the data volume ===")
            # the mark in the restart's own command: a link lost in between leaves no mark that
            # formats the volume at some later start
            self.restart(first=f"echo {shlex.quote(tar.name)} > {GROW_MARK}; sync; ")
            self.wait_back()
            for ln in self.r.run(f"cat {GROW_LOG} 2>/dev/null; true").splitlines():
                print(f"  remote: {ln}")
            if not self.r.run(f"cat {RESTORE_MARK} 2>/dev/null; true").strip():
                self.r.run(f"rm -f {GROW_MARK}; true", check=False)
                print(f"  [!] the data volume was not formatted anew: its files are as they were. Its copy: {tar}")
                return
            self.restore_data(tar)
            self.reinstall()

    def reinstall(self) -> None:
        """The system again on the new data volume: the 6.18 files, the image (as .new, so init
        takes it and it is confirmed) and the kernel written, then a restart"""
        self.stage()
        self.r.run(f"rm -f '{self.k6}/rootfs.sqfs.new'; true")
        self.push_atomic(self.rootfs, f"{self.k6}/rootfs.sqfs.new")
        self.write_kernel()
        print("=== Restarting ===")
        self.restart()
        self.wait_back()
        out = self.r.run(f"df -k {DATA} | sed -n 2p; true").split()
        if len(out) >= 4:
            print(f"  the data volume: {int(out[1]) // 1024} MB, {int(out[3]) // 1024} MB free")

    def push_atomic(self, local: pathlib.Path, remote: str, mode: str = "644") -> None:
        """Copied as <remote>.tmp, checked, then renamed: a cut copy never takes the name."""
        data = local.read_bytes()
        if local.name == "init" or local.suffix == ".sh":   # scripts: a Windows checkout has CRLF
            data = data.replace(b"\r\n", b"\n")
        self.push_bytes(data, remote, mode)

    def push_bytes(self, data: bytes, remote: str, mode: str = "644") -> None:
        have = self.r.run(f"{self.bb}md5sum '{remote}' 2>/dev/null; true").split()[:1]
        if have == [hashlib.md5(data).hexdigest()]:
            return
        self.r.push(data, f"{remote}.tmp")
        self.r.run(f"chmod {mode} '{remote}.tmp' && mv -f '{remote}.tmp' '{remote}'")

    def stage(self) -> None:
        print(f"=== Copying the 6.18 files to {self.k6} ===")
        self.r.run(f"mkdir -p '{self.k6}'; rm -f '{self.k6}'/*.tmp '{self.k6}/rootfs.sqfs.failed'; true")
        for dst, src in self.support.items():
            self.push_atomic(src, f"{self.k6}/{dst}", "755")
        if self.reset_script:
            self.push_atomic(self.reset_script, "/data/factory_reset.sh", "755")
        k6 = self.k6
        current = self.rootfs_current()
        if self.mode == STOCK:
            # The retained 3.x UI still uses stock-only sysfs paths. Starting it on
            # 6.18 can misread USB as unplugged and stop the gadget and SSH before
            # wait_back() can confirm this boot. deploy_remote.py releases this
            # separate hold only after installing the compatible runtime.
            self.push_bytes(b"Deploy the 6.18 remote runtime before starting the UI.\n",
                            f"{k6}/ui-upgrade-pending")
            # a switch starts clean, also after a revert or a rollback that left the image there: no
            # .old, and the image always staged as .new, so init promotes it, sets the unconfirmed
            # mark, and an unconfirmed first boot goes back to the stock kernel
            self.r.run(f"rm -f '{k6}/rootfs.sqfs.old'; " +
                       (f"mv -f '{k6}/rootfs.sqfs' '{k6}/rootfs.sqfs.new'" if current else f"rm -f '{k6}/rootfs.sqfs'") +
                       "; true")
            if not current:
                self.push_atomic(self.rootfs, f"{k6}/rootfs.sqfs.new")
        elif current:
            self.r.run(f"rm -f '{k6}/rootfs.sqfs.new'; true")
            print("  the root file system image is current")
        else:
            self.push_atomic(self.rootfs, f"{k6}/rootfs.sqfs.new")

    def rootfs_current(self) -> bool:
        """kernel6/rootfs.sqfs is this root file system image"""
        have = self.r.run(f"{self.bb}md5sum '{self.k6}/rootfs.sqfs' 2>/dev/null; true").split()[:1]
        return have == [md5_file(self.rootfs)]

    def kernel_written(self) -> bool:
        """The 6.18 kernel's volume (kvol) starts with this kernel image (read back, MD5)"""
        return self.volume_starts_with(self.kvol, self.kernel)

    def system_current(self) -> bool:
        """The remote runs this 6.18 system: its kernel volume (kvol) holds this kernel, whose release
        runs, and the root file system that booted (rootfs.sqfs, not the fallback .old) is this
        image. An update then writes no kernel and does not restart."""
        if self.mode != CURRENT or self.booted_rootfs() != "rootfs.sqfs" or not self.rootfs_current():
            return False
        release = uimage_name(self.kernel.read_bytes()).removeprefix("Linux-")
        return self.r.run("uname -r").strip() == release and self.kernel_written()

    def write_kernel(self) -> None:
        """ubiupdatevol, then the volume read back. A failed write leaves the volume (kvol) unusable:
        the remote must not restart until a run of this tool wrote it."""
        vol = self.kvol
        print(f"=== Writing the 6.18 kernel to the \"{vol}\" volume ===")
        self.r.push(self.kernel, "/tmp/k6.uImage")
        out = self.r.run(f"{self.bb}ubiupdatevol {self.vols[vol][0]} /tmp/k6.uImage 2>&1; echo \"rc=$?\"",
                         check=False)
        written = self.kernel_written()
        self.r.run("rm -f /tmp/k6.uImage; true", check=False)
        if "rc=0" not in out or not written:
            if self.mode == CURRENT:
                self.r.run(f"rm -f '{self.k6}/rootfs.sqfs.new'; true", check=False)
            if vol == "linux":
                raise SystemExit("Error: the kernel write to \"linux\" failed" +
                                 (f": {out.strip()}" if "rc=0" not in out else " (read back differs)") +
                                 ". Run this tool again now" + (" with --uboot-ng" if self.to_ng else "") + "." +
                                 (" (U-Boot-NG starts fastboot if the remote restarts first: the orange band; "
                                  "the installer flashes the kernel over USB.)" if self.ng else
                                  " (\"kernel\" still holds the 6.18 kernel: a restart starts it.)"))
            raise SystemExit("Error: the kernel write failed" + (f": {out.strip()}" if "rc=0" not in out else
                             " (read back differs)") + ". Run this tool again now" +
                             (" (add --no-backup if a complete backup of this remote exists)" if self.mode == STOCK
                              else "") + "." +
                             (" (If the remote restarts first, U-Boot boots the stock kernel this tool wrote to "
                              "\"kernel2\": the stock system with USB network and SSH; run this tool again from "
                              "there.)" if self.fallback else
                              " Do not restart the remote: \"kernel2\" holds no stock kernel this tool checked."))

    def clear_stale_upper(self, keep: bool = False) -> None:
        """On a 6.18 update, before the restart: remove the upper layer's lib/modules/<release>/ of
        the new kernel (remove_modules_cmd) and list the other upper files that hide a file of the
        new image (stale_upper), with how to remove them. With keep, nothing is removed and all
        are listed. A check that cannot run only warns: the update goes on as before."""
        if self.mode != CURRENT:
            return
        release = uimage_name(self.kernel.read_bytes()).removeprefix("Linux-")
        upper, modules = f"{self.k6}/upper", f"{self.k6}/upper/lib/modules/{release}"
        out = self.run_soft(upper_check_cmd(self.k6, release))
        if out is None or UPPER_LISTED not in out.splitlines():
            print(f"  [!] could not compare {upper} with the new image: files there that hide the image's are "
                  "not checked")
            return
        files, warn = stale_upper(out, release)
        folder = UPPER_MODULES in out.splitlines()
        if folder and not keep:
            print(f"=== Removing {modules}, from an earlier kernel build ===")
            err = self.run_soft(remove_modules_cmd(self.k6, release))
            if err is not None and not err.strip():
                for p in files:
                    print(f"  removed {upper}/{p}")
                print(f"  removed {modules}")
                folder = False
            else:
                print(f"  [!] {err.strip() if err else f'no answer within {UPPER_TIMEOUT} s'}")
        if folder:
            self.warn_upper(modules, "is from an earlier kernel build: the new kernel may not load what is there, "
                                     "nor its own modules it hides", "rm -rf")
        for p in warn:
            self.warn_upper(f"{upper}/{p}", f"hides the new image's /{p}")

    def run_soft(self, cmd: str) -> str | None:
        """Its output, None when it took longer than UPPER_TIMEOUT."""
        try:
            return self.r.run(cmd, check=False, timeout=UPPER_TIMEOUT)
        except subprocess.TimeoutExpired:
            return None

    def warn_upper(self, full: str, why: str, rm: str = "rm") -> None:
        remote = f"{rm} {shlex.quote(full)} && reboot"
        print(f"  [!] {full} {why}. To remove it once the remote is back: "
              f"ssh root@{self.host} {shlex.quote(remote)}")

    def restart(self, first: str = "") -> None:
        bb = self.bb
        self.r.run(f"{first}{bb}sync; /bin/sh -c true && ({bb}setsid {bb}sh -c 'sleep 2; {bb}reboot' "
                   ">/dev/null 2>&1 </dev/null &)", check=False, timeout=30)

    def wait_back(self) -> None:
        print("=== Waiting for the remote ===")
        with progress.waiting(20 + 300):   # the pause, then the tries: the first boot's limit
            self._wait_back()

    def _wait_back(self) -> None:
        self.r.close()   # the restart ends it, maybe without a word: the tries start with a new login
        time.sleep(20)
        end = time.time() + 300
        while time.time() < end:
            if self.r.reachable():
                rel = self.r.run("uname -r").strip()
                root = self.r.run("grep -c '^overlay / overlay' /proc/mounts; true").strip()
                booted = self.booted_rootfs()
                if detect_mode(rel) != CURRENT or root != "1":
                    raise SystemExit(f"Error: the remote is back but not on the 6.18 root file system ({rel}). "
                                     "Over SSH: dmesg, ls /mnt/data/kernel6 (or /kernel6)")
                # both: the image that booted is rootfs.sqfs, and rootfs.sqfs is the new image (after
                # a revert, rootfs.sqfs is the previous image again and the new one is .failed)
                # the 6.18 path: self.k6 is /kernel6 when this run started on stock
                have = self.r.run("md5sum '/mnt/data/kernel6/rootfs.sqfs' 2>/dev/null; true").split()[:1]
                if booted != "rootfs.sqfs" or have != [md5_file(self.rootfs)]:
                    raise SystemExit("Error: the new root file system image did not mount or gave no SSH: the remote "
                                     "runs the previous one. Check the build and run this tool again.")
                self.r.run(f"{rm_confirm('/mnt/data/kernel6')}; sync")
                if self.ng or self.to_ng:
                    args = self.r.run("cat /sys/firmware/devicetree/base/chosen/u-boot,bootargs 2>/dev/null | "
                                      "tr '\\000' ' '; true")
                    if UBOOTNG_MARK not in args.split():
                        raise SystemExit("Error: the remote is back on 6.18, but U-Boot-NG did not start it (no "
                                         f"{UBOOTNG_MARK} in its command line): check \"kernel\" "
                                         "(dd if=/dev/ubi0_0 bs=64 count=1).")
                print(f"  back: {rel}, root file system confirmed" + (", started by U-Boot-NG"
                                                                       if self.ng or self.to_ng else ""))
                return
            time.sleep(5)
        raise SystemExit("Error: the remote did not come back within 5 minutes. Unplug and plug the USB cable, "
                         "then run this tool again: it confirms the new system. Unconfirmed, the remote goes back "
                         "to the previous root file system (or the stock kernel) at its next restart.")


def tar_sums(tar: pathlib.Path) -> dict[str, str]:
    """A tar's regular files ("./path", as find names them), hard links too: their MD5"""
    import tarfile
    sums = {}
    with tarfile.open(tar) as t:
        for m in t:
            if m.isfile() or m.islnk():
                f = t.extractfile(m)
                name = m.name if m.name.startswith("./") else "./" + m.name.lstrip("/")
                sums[name] = hashlib.md5(f.read() if f else b"").hexdigest()
    return sums


def main() -> None:
    ap = argparse.ArgumentParser(description="Install or update the Linux 6.18 system of a Harmony screen remote over SSH")
    ap.add_argument("host", nargs="?", default=DEFAULT_HOST, help=f"remote IP (default {DEFAULT_HOST}, USB)")
    ap.add_argument("--key", "-k", help="SSH private key for root (default: SSH_KEY, ~/.ssh/harmony_owner_*)")
    ap.add_argument("--files", type=pathlib.Path,
                    help="folder with harmony-remote.uImage and harmony-remote-rootfs.sqfs "
                         "(default: the bundle's kernel6/, else build/output/kernel6_remote)")
    ap.add_argument("--yes", "-y", action="store_true", help="do not ask before the switch")
    ap.add_argument("--stock-from", type=pathlib.Path, metavar="BACKUP_DIR",
                    help="6.18 system installed by an older version of this tool, without kernel6/stock.uImage: "
                         "put the stock kernel of this backup there (for the rollback and the factory reset)")
    backups = ap.add_mutually_exclusive_group()
    backups.add_argument("--no-backup", action="store_true",
                         help="switch without a new backup; asked first (not with --yes) when no complete backup of "
                              "this remote is on this computer: it is then the only chance to save its original kernel2")
    backups.add_argument("--backup", action="store_true",
                         help="back the remote up even when a complete backup of it is on this computer (the switch "
                              "skips it by default then)")
    backup_skip.add_options(ap)
    ap.add_argument("--uboot-ng", action="store_true",
                    help="6.18 system: install U-Boot-NG, the USB fastboot recovery bootloader, in \"kernel\", the "
                         "6.18 kernel moving to a new volume \"linux\" (space from the cache volume); "
                         f"{UBOOTNG_IMAGE} from the bundle's kernel6/, else build/output/uboot_ng")
    ap.add_argument("--keep-data-size", action="store_true",
                    help="with --uboot-ng: leave the data volume as it is (by default it takes all the free "
                         "space: its files are copied to the backup folder, it is formatted anew, they go back)")
    ap.add_argument("--force", "-f", action="store_true",
                    help="6.18 update: write the kernel and restart even when the remote runs these images already")
    ap.add_argument("--keep-upper", action="store_true",
                    help="6.18 update: do not remove the overlay upper layer's lib/modules/<release>/ of the new "
                         "kernel (only list it, as the other upper files that hide the new image's)")
    ssh_hostkeys.add_reset_option(ap, "the remote", DEFAULT_HOST)
    backup_location.add_option(ap)
    a = ap.parse_args()
    backup_location.use_option(a.backup_dir)
    if a.stock_from:
        a.stock_from = backup_location.find(a.stock_from, backup_folder(), HERE.parent / "backups")
    ssh_hostkeys.require_known_hosts()
    if getattr(a, "reset_host_key", False):
        ssh_hostkeys.reset_host(a.host)

    repo = HERE.parent
    if (repo / "kernel6" / "harmony-remote.uImage").is_file():   # release bundle: kernel6/, bin/
        files, src, bins, scripts = repo / "kernel6", repo / "kernel6", repo / "bin", repo
    else:
        files, src, bins = repo / "build" / "output" / "kernel6_remote", repo / "build" / "kernel6_remote", repo / "remote" / "bin"
        scripts = repo / "remote"
    inst = Installer(Remote(a.host, find_key(a.key)), a.files or files, src, bins, backup_folder(), scripts)
    inst.skip, inst.unattended = backup_skip.SkipRequest(a.skip_file), a.no_backup_without_rollback
    if a.uboot_ng:
        inst.ubootng = (a.files or files) / UBOOTNG_IMAGE
        if not inst.ubootng.is_file():
            inst.ubootng = repo / "build" / "output" / "uboot_ng" / UBOOTNG_IMAGE
        if not inst.ubootng.is_file():
            raise SystemExit(f"Error: no {UBOOTNG_IMAGE} (build/build_uboot_ng.sh with BOARDS=remote)")
    inst.check_files()
    if not inst.r.reachable():
        raise SystemExit(f"Error: no SSH login as root on {a.host}")
    # a grow mark that outlived its run (cut before the restart) would format the data volume at
    # some later start: only grow_data sets it, in the command that restarts
    inst.r.run(f"rm -f {GROW_MARK}; true", check=False)
    # a run cut after the data volume's reformat: its files first (the checks below read some of
    # them, /data/init.sh), then the system as asked, forced
    pending = inst.pending_data()
    if pending:
        inst.restore_data(pending)
        a.force = True
    inst.probe()
    if inst.ubootng:
        inst.check_ubootng()
    inst.check_user_key()
    print(f"=== {a.host}: " + ("stock kernel: switch to the Linux 6.18 system" if inst.mode == STOCK
                               else "6.18 system: update") + " ===")
    bk = None
    if inst.mode == STOCK:
        if not a.yes:
            print("The remote restarts on the 6.18 kernel; keep it on USB until it is back (about a minute).")
            if input("Continue? [y/N] ").strip().lower() not in ("y", "yes"):
                raise SystemExit("Nothing changed.")
    inst.check_space()
    # an update to the system the remote runs already: no kernel write, no restart
    current = not a.force and inst.system_current() and (not inst.ubootng or (inst.ng and inst.ubootng_current()))
    # from the kernel write on, nothing stops the run before the remote is back on the new system
    with contextlib.ExitStack() as unsafe:
        try:
            if inst.mode == STOCK:
                inst.r.run(MKNODS_CMD)
                kept = inst.stock_kernel_kept()
                if inst.ng and not kept:
                    # under U-Boot-NG "kernel" holds U-Boot-NG, not the stock kernel to keep
                    raise SystemExit("Error: the remote runs stock under U-Boot-NG, but its copy of the stock kernel "
                                     f"({inst.k6}/stock.uImage) is missing or does not match the running one. "
                                     "Nothing was changed.")
                bk = inst.switch_backup(kept, new=a.backup, none=a.no_backup)
                if kept:
                    # not read from "kernel": a run cut at the kernel write leaves that volume cut
                    print("  the stock kernel is already kept on the remote (a previous run): reusing it")
                else:
                    inst.keep_stock_kernel(inst.stock_kernel_image(bk))
                inst.ensure_stock_fallback()
            elif a.stock_from:
                img = inst.stock_kernel_image(a.stock_from) if list(a.stock_from.glob("ubi0_*-kernel.img")) else b""
                if not img or not uimage_name(img).startswith("Linux-2.6.37"):
                    raise SystemExit(f"Error: {a.stock_from} has no stock kernel (ubi0_N-kernel.img). Nothing was "
                                     "changed.")
                inst.keep_stock_kernel_unchecked(img)
                inst.ensure_stock_fallback()
            elif inst.stock_copy_valid():
                inst.ensure_stock_fallback()
            elif not inst.has_stock_kernel():
                print("  [!] No copy of the stock kernel on the remote (installed by an older version of this tool): "
                      "the factory reset and the automatic way back need it. Add --stock-from BACKUP_DIR.")
            if inst.ubootng and not inst.fallback:
                raise SystemExit("Error: \"kernel2\" holds no stock kernel this tool checked, so a cut U-Boot-NG "
                                 "write would leave no system to start. Add --stock-from BACKUP_DIR. Nothing was "
                                 "changed.")
            inst.keep_static_fallback()
            inst.stage()
            if current:
                print(f"  {SYSTEM_CURRENT}: no kernel write and no restart (--force writes and restarts)")
                if inst.ubootng and not a.keep_data_size:
                    inst.grow_data()
                say_ui_held(inst)
                return
            if inst.ubootng:
                # also with U-Boot-NG there already: a layout of an older version gets what it lacks
                # ("ngboot"); a complete one is left as it is
                inst.ubootng_layout()
            unsafe.enter_context(uncut.section("writing the 6.18 kernel, then restarting the remote on it"))
            # "linux" may hold this kernel already (a rerun, or only a newer U-Boot-NG): not again
            if a.force or not (inst.to_ng and inst.kernel_written()):
                inst.write_kernel()
            if inst.ubootng and not inst.ubootng_current():
                inst.write_ubootng()
            inst.clear_stale_upper(a.keep_upper)
        finally:
            if inst.mode == STOCK:
                inst.r.run(UNMKNODS_CMD, check=False)
        print("=== Restarting ===")
        inst.restart()
        inst.wait_back()
        if inst.ubootng and not a.keep_data_size:
            inst.grow_data()
        print("Done." + (f" Backup for tools/rollback_remote_kernel6.py: {bk}" if bk else
                         " No backup was made: there is no way back to the original firmware." if inst.mode == STOCK
                         else ""))
    say_ui_held(inst)


UI_HELD = ("Next: run remote/deploy_remote.py. Until it has installed the 6.18 remote runtime the remote "
           "starts without its screen UI (ui-upgrade-pending: SSH and the USB network only).")


def say_ui_held(inst) -> None:
    """The switch from stock holds the UI (ui-upgrade-pending) until deploy_remote.py installs the
    6.18 runtime: say so whenever the hold is there, also on a later run that finds it left."""
    if inst.r.run(f"[ -e '{inst.k6}/ui-upgrade-pending' ] && echo held; true", check=False).strip() == "held":
        print(UI_HELD)


if __name__ == "__main__":
    main()
