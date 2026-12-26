#!/usr/bin/env python3
"""Install or update the Linux 6.18 Hub system over SSH (Windows, macOS, Linux; needs only
Python 3 and the OpenSSH client).

    python tools/install_kernel6.py <hub-ip> [--key KEY] [--no-deploy] [--yes] [--uboot-ng]

What it does depends on what the Hub runs:

  stock kernel (2.6.31)   the switch. Backs up kernel, kernel2, root, mfg, data and cache to
                          backups/<hub>-<date>/ (tools/rollback_kernel6.py goes back with it),
                          removes the stock-era Harmony-NG binaries and the copies of stock
                          programs older releases made non-executable (neither runs on 6.18)
                          and, when the data partition is still short of room, the other files a
                          deploy puts back (web UI, icons), stages the root file system image
                          in the data partition (the rescue BusyBox too when it fits, else after
                          the first boot), empties /cache but its BusyBox (the 6.18 system makes
                          a new one; the kernel image is staged there), writes the 6.18 kernel
                          and restarts. A stock system under U-Boot-NG (the way back to stock
                          keeps it) keeps it: the 6.18 kernel goes behind it, to 0x70000.
  6.18, old flash layout  the switch to one data partition (stock data + cache): stages the
  (a "cache" partition)   image and the boot flags in the data partition, writes the kernel and
                          restarts. Everything else in /cache goes (a deploy puts it back).
  6.18                    an update: kernel, root file system image, rescue scripts. The kernel
                          and root partitions are read and compared with the images first: what
                          they already hold is not written again (and nothing at all, no restart,
                          when both match and no failed kernel write is marked); --force writes both.

--uboot-ng (opt-in) then installs U-Boot-NG (u-boot-ng-hub.uImage, build/build_uboot_ng.sh): a
bootloader the stock U-Boot starts, which gives USB fastboot recovery (Pair held at power-on, seven
failed boots, or a bad kernel) instead of the serial console. hub_util ubootng-install moves the
kernel to 0x70000 and stages the root for 0x250000, then the Hub restarts through it; on a Hub that
has U-Boot-NG it writes the newer one in place.

The kernel's init then does the rest at the restart (build/kernel6/init.c): it erases the old
cache file system once, moves the staged files (cache-import/ at the data partition's top) into
/cache, writes the root file system image and boots it. The tool waits for the Hub and runs
build/deploy_hub.py (Harmony-NG for 6.18) unless --no-deploy. Only this tool switches a Hub to
6.18 or to the new layout: an OTA update never does (payload/scripts/update.sh).

Files, from the build (build/output/kernel6) or a release bundle (kernel6/ next to
deploy_hub.py): harmony-hub-flash.uImage (build/build_kernel6.sh), harmony-hub-rootfs.sqfs
(build/build_rootfs6.sh), kpkg/<name>.tar.gz (the kernel module packages of that build, which
an update puts beside the root file system for the drivers the Hub uses: docs/KERNEL_PACKAGES.md)
with kpkg/index and kbuild-id (which packages the build has, and the kernel build they fit),
static/hub_util (LINK=static TOOLCHAIN_VER=2017.05 sh build/compile_all.sh
util: it runs on the stock kernel too), and the
rescue boot's scripts (build/kernel6/*.sh). The CSR8811 PSKEY files come from the Hub's own
stock root (on a stock Hub) or from --stock-root.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import contextlib
import datetime
import hashlib
import os
import pathlib
import re
import socket
import subprocess
import sys
import threading
import time
from collections.abc import Callable

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import ssh_hostkeys  # noqa: E402
import ssh_session  # noqa: E402
import link_speed  # noqa: E402
import backup_location  # noqa: E402
import progress  # noqa: E402
import uncut  # noqa: E402

# Decided by where this file is: backups/ of the checkout or release bundle as before
RUNS_IN_PLACE = backup_location.runs_in_place(HERE.parent)


def backup_folder() -> pathlib.Path:
    """backups/ of the checkout or release bundle; installed elsewhere, or with HNG_BACKUP_DIR set,
    the folder tools/backup_location.py picks"""
    return backup_location.resolve(HERE.parent / "backups", in_place=RUNS_IN_PLACE)


RESCUE_SCRIPTS = ("rc.sh", "udhcpc.sh", "modprobe.sh", "usb_gadget.sh")
# stock firmware the 6.18 system loads from /kernel6/firmware (data partition): the CSR8811
# Bluetooth PSKEY files
STOCK_FIRMWARE = ("csr8811-a06.psr", "csr8811-a08.psr", "csr8811-a08-pb1.psr")
# boot flags that survive the switch to one data partition (build/kernel6/init.c, rc.sh)
KEEP_FLAGS = ("usb-storage", "serial-console")
# The front light while the tool works (docs/HUB_LED.md; payload/source/hub_led.h): red and green
# alternating slowly while it prepares with the services stopped, fast while it writes flash
# (do not unplug), red flashing slowly when it stopped with nothing written
LED_WORKING, LED_WRITING, LED_FAILED = 15, 10, 3
# Harmony-NG files a deploy puts back: always (stock-era builds, wrong C library for 6.18) ...
STOCK_ERA = ("/data/harmony/lib", "/data/codex", "/data/test_hub_tx", "/data/rf_pair_test")
# ... and the stock-era binaries in /data/harmony/bin except the SSH server (dropbearmulti and its
# links): the stock Hub needs it until the 6.18 kernel is written; rc.sh links it to the 6.18
# one at the first boot and update.sh cleanup_stale removes /data/dropbearmulti
STOCK_ERA_BIN = ("for f in /data/harmony/bin/*; do case \"${f##*/}\" in dropbear*|scp|ssh) ;; "
                 "*) rm -rf \"$f\" ;; esac; done; true")
# ... and only when the data partition is still short of room
REDEPLOYABLE = ("/data/harmony/www", "/data/harmony/icons.tar.gz", "/data/harmony/remote_ui.ota.gz")
# Stock programs every release up to 3.x made non-executable at each start (init.sh, rcS.local:
# chmod -x). The stock root is a union of the data partition (/mnt/data, written) over the stock
# root (/mnt/root), so each chmod wrote a full copy of the program into the data partition: 1.3 MB
# of file size for the five, about 0.6 MB on flash. They do not run on 6.18 and its root file
# system has none of these paths.
# The switch counts and removes them; removed through the union root they leave a whiteout, so the
# stock original stays hidden and the stock software cannot start again, also if the switch stops.
STOCK_COPIES = ("/usr/bin/hal", "/usr/sbin/bluetoothd", "/usr/bin/dbus-daemon", "/usr/bin/watchdog",
                "/opt/luaworks/luaworks")
# Only where the data partition holds a copy: a Hub that never ran Harmony-NG keeps its programs.
# On the stock kernel the union is mounted over / itself and neither layer is reachable under /mnt,
# so the copies are found in the merged root: the stock SquashFS has all five executable, a regular
# non-executable file there is a copy. A copy made executable again (the 3.x factory reset runs
# chmod +x) is not seen; it only lowers the estimate, and the first 4.x deploy removes it.
STOCK_COPIES_TEST = '[ -f "$p" ] && [ ! -x "$p" ]'
STOCK_COPIES_RM = ("for p in " + " ".join(STOCK_COPIES) + f"; do {STOCK_COPIES_TEST} && rm -f \"$p\"; done; true")

STOCK, OLD_LAYOUT, CURRENT = "stock", "old-layout", "current"
# behind U-Boot-NG and its env (0x70000) up to the stock root (0x1f0000): payload/source/ubootng.h
UBOOTNG_KERNEL_MAX = 0x1f0000 - 0x70000
# the uImage name at the start of the stock "kernel" partition, by the static hub_util (the stock
# BusyBox has no dd)
UBOOTNG_PROBE = ("k=$(grep '\"kernel\"' /proc/mtd | cut -d: -f1); "
                 "[ -n \"$k\" ] && /tmp/k6_hub_util uimage-name /dev/$k 2>/dev/null; true")
# marks of a failed OTA kernel step (payload/scripts/update.sh): a written kernel clears them
KERNEL_MARKS = "/tmp/harmony_kernel_incomplete /data/harmony/kernel_retry"
# the switch's backup: the partitions, and the mark (RAM) that names it for a run after it
BACKUP_PARTS = ("kernel", "kernel2", "root", "mfg", "data", "cache")
BACKUP_MARK = "/tmp/k6_backup_done"
# Kernel module packages (docs/KERNEL_PACKAGES.md): /cache/kernel6/pkg/<build>/<name>. The ones a
# Hub uses, as update.sh kpkg_wanted: installed for the running system (except usb-storage when
# not on a stick), asked for (/cache/kernel6/kpkg-wanted), usb-storage when the data are on a
# stick (init needs it at the next boot), usb-wifi while the USB Wi-Fi adapter switch is on
KPKG = "/cache/kernel6/pkg"
KPKG_WANTED_CMD = ("b=$(cat /usr/lib/kernel6/kpkg.build 2>/dev/null); "
                   "if [ -n \"$b\" ]; then for f in /cache/kernel6/pkg/$b/*/PACKAGE; do "
                   "[ -f \"$f\" ] && { n=$(sed -n 's/^name=//p' \"$f\"); "
                   "[ \"$n\" = usb-storage ] && [ ! -s /cache/kernel6/usb-storage ] || echo \"$n\"; }; done; fi; "
                   "cat /cache/kernel6/kpkg-wanted 2>/dev/null; "
                   "[ -s /cache/kernel6/usb-storage ] && echo usb-storage; "
                   "[ -f /data/harmony/ethernet.conf ] && tr -d '\\r\"' < /data/harmony/ethernet.conf | "
                   "grep -qx 'USB_WIFI_ADAPTER=1' && echo usb-wifi; true")


def package_info(path: pathlib.Path) -> dict[str, str]:
    """The PACKAGE file of a kernel module package (build/build_rootfs6.sh): name, build, ..."""
    import tarfile
    with tarfile.open(path, "r:gz") as tar:
        f = tar.extractfile("PACKAGE")
        text = f.read().decode("ascii", "replace") if f else ""
    return dict(line.split("=", 1) for line in text.splitlines() if "=" in line)


def package_ok(info: dict[str, str], name: str) -> bool:
    return info.get("name") == name and re.fullmatch(r"[0-9a-f]{1,64}", info.get("build", "")) is not None


def complete_backup(d: pathlib.Path) -> bool:
    return all((d / f"{p}.bin").is_file() for p in BACKUP_PARTS)


def file_walk_cmd(paths: tuple[str, ...], stock_copies: tuple[str, ...] = ()) -> str:
    """Shell command that prints an "ls -ld" line for each regular file under paths (links not
    followed, dropbear*, scp and ssh left out). Shell builtins and ls only: it runs on the stock
    BusyBox 1.13.4. stock_copies: only where they are copies (STOCK_COPIES_TEST)."""
    copies = ""
    if stock_copies:
        merged = " ".join(f"'{p}'" for p in stock_copies)
        copies = f"for p in {merged}; do {STOCK_COPIES_TEST} && ls -ld \"$p\"; done; "
    return ('walk() { for f in "$1"/* "$1"/.[!.]* "$1"/..?*; do '
            'if [ -L "$f" ]; then :; '
            'elif [ -f "$f" ]; then case "${f##*/}" in dropbear*|scp|ssh) ;; *) ls -ld "$f" ;; esac; '
            'elif [ -d "$f" ]; then walk "$f"; fi; done; }; '
            '{ for p in ' + " ".join(f"'{p}'" for p in paths) + '; do '
            'if [ -L "$p" ]; then :; elif [ -f "$p" ]; then ls -ld "$p"; elif [ -d "$p" ]; then walk "$p"; fi; '
            f"done; {copies}}} 2>/dev/null")


def size_walk_cmd(paths: tuple[str, ...], stock_copies: tuple[str, ...] = ()) -> str:
    """Shell command that prints the KB the files of file_walk_cmd add up to"""
    return file_walk_cmd(paths, stock_copies) + " | awk '{ s += $5 } END { print int(s / 1024) }'"


STICK_BOOT = ("Error: this Hub runs a system from a USB stick, and the flash is read-only there. Nothing was "
              "changed. The stick system takes software updates (the kernel included), or "
              "tools/install_usb_boot.py --update; to install on the flash, "
              "unplug the stick and restart the Hub.")


# the restart of an install came back on a USB stick system: the flash's new system waits there
STICK_BACK = ("Error: the Hub restarted on its USB stick system (U-Boot-NG boots the stick's default system "
              "first), not on the flash. The kernel is written to the flash; its root file system is written "
              "at the flash's next boot. Unplug the stick (or on the Hub: sh /usr/lib/kernel6/usb_boot.sh off), "
              "restart the Hub (/data/harmony/safe_reboot.sh), then run this tool again to finish.")


def stick_boot(cmdline: str) -> bool:
    """U-Boot-NG booted a system from a USB stick (harmony.usb=<name> in /proc/cmdline)"""
    return any(arg.startswith("harmony.usb=") for arg in cmdline.split())


def detect_mode(uname_r: str, proc_mtd: str) -> str:
    """What the Hub runs, from uname -r and /proc/mtd."""
    rel = uname_r.strip()
    if rel.startswith("2.6.31"):
        return STOCK
    if "harmony" not in rel:
        raise SystemExit(f"Error: the Hub runs kernel {rel}: neither the stock 2.6.31 nor the 6.18 system")
    return OLD_LAYOUT if '"cache"' in proc_mtd else CURRENT


def md5_file(path: pathlib.Path) -> str:
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def sha256_file(path: pathlib.Path) -> str:
    if not path.is_file():
        return ""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest().lower()


EMPTY_SHA256 = hashlib.sha256(b"").hexdigest()


def hub_images_cmd(kernel_len: int, root_len: int) -> str:
    """One shell command for a Hub on the 6.18 system (head -c, sha256sum): a "mark" line per mark
    of a failed kernel write (KERNEL_MARKS), then the SHA-256 of the first kernel_len bytes of the
    kernel partitions (kernel, then kernel2) and of the first root_len bytes of root. Read from
    the flash every time: update.sh, init and a failed write change them without this tool."""
    return ("for f in " + KERNEL_MARKS + "; do [ -e \"$f\" ] && echo mark; done; "
            "p() { n=$(grep \"\\\"$1\\\"\" /proc/mtd | cut -d: -f1); [ -n \"$n\" ] && echo /dev/$n; }; "
            f"cat $(p kernel) $(p kernel2) </dev/null 2>/dev/null | head -c {int(kernel_len)} | sha256sum; "
            f"k=$(p root); [ -n \"$k\" ] && head -c {int(root_len)} $k 2>/dev/null | sha256sum; true")


def parse_hub_images(out: str) -> tuple[bool, str, str]:
    """hub_images_cmd's answer: (a kernel mark is set, kernel SHA-256, root SHA-256). A hash that
    could not be read (no answer, or the hash of nothing read) is ""."""
    marked = False
    hashes = []
    for ln in out.splitlines():
        w = ln.split()
        if w == ["mark"]:
            marked = True
        elif w and len(w[0]) == 64 and all(c in "0123456789abcdef" for c in w[0].lower()):
            hashes.append("" if w[0].lower() == EMPTY_SHA256 else w[0].lower())
    hashes += ["", ""]
    return marked, hashes[0], hashes[1]


def find_key(explicit: str | None) -> str | None:
    if explicit:
        return explicit
    if os.environ.get("SSH_KEY"):
        return os.environ["SSH_KEY"]
    owners = sorted((p for p in (pathlib.Path.home() / ".ssh").glob("harmony_owner_*")
                     if not p.name.endswith(".pub")), key=lambda p: p.stat().st_mtime, reverse=True)
    return str(owners[0]) if owners else None   # else ssh's own choice


BACKUP_STREAM_TIMEOUT = 900
BACKUP_BLOCK_BYTES = 1024 * 1024
BACKUP_BLOCK_TIMEOUT = 120
# seconds without a byte of a backup stream (pull_volumes): taken as dead
BACKUP_STALL = 120


class _StreamCut(Exception):
    """A backup stream that the link cut (Hub.pull_volumes): message, and the last line ssh said"""

    def __init__(self, message: str, said: str):
        super().__init__(message)
        self.message, self.said = message, said


class Hub:
    name = "Hub"   # in messages (tools/install_remote_kernel6.py: "remote")
    # how long a login or a copy that fails on the link is tried again (s, tools/ssh_session.py
    # retry_link): none for a Hub; a remote's USB link can reset for a moment (#1114)
    LINK_WAIT = 0

    def __init__(self, host: str, key: str | None):
        self._host = host
        self.key = key
        # the short commands: one login for the run (tools/ssh_session.py); transfers have their own
        self.session = ssh_session.Session(self._base(), self.LINK_WAIT)

    @property
    def host(self) -> str:
        return self._host

    @host.setter
    def host(self, host: str) -> None:
        """The device moved to another address: the next command logs in there"""
        self.close()
        self._host = host
        self.session = ssh_session.Session(self._base(), self.LINK_WAIT)

    def close(self) -> None:
        """Ends the session; the next command logs in again"""
        self.session.close()

    def _base(self) -> list[str]:
        # A session kept between commands (and a long backup stream) must notice a target that is gone
        # without a word (a restart, a cut cable): no answer to a keepalive for a minute ends it. Lenient,
        # as a busy remote answers late.
        cmd = ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", "-o", "LogLevel=ERROR",
               "-o", "ServerAliveInterval=15", "-o", "ServerAliveCountMax=4", *ssh_hostkeys.ssh_options(self.host)]
        if self.key:
            cmd += ["-i", self.key]
        return cmd + [f"root@{self.host}"]

    def _cmd(self, remote: str) -> list[str]:
        return self._base() + [remote]

    def run(self, remote: str, check: bool = True, timeout: int = 600) -> str:
        """Runs a shell command on the Hub (its /bin/sh), returns stdout."""
        r = self.session.run(remote, timeout=timeout)
        if check and r.returncode != 0:
            ssh_hostkeys.report_failure(r.stderr, self.host)
            raise SystemExit(f"Error: on the {self.name}: {remote.splitlines()[0][:80]}\n{r.stderr.strip()}")
        return r.stdout

    def led(self, value: int) -> None:
        """The Hub's front light (docs/HUB_LED.md, payload/source/hub_led.h), on the stock kernel as
        on 6.18 (the same driver file); best effort: a light that does not change stops nothing."""
        try:
            self.run(f"echo {int(value)} > /sys/class/input/input0/led 2>/dev/null; true", check=False, timeout=20)
        except (subprocess.TimeoutExpired, SystemExit):
            pass

    def check_link(self) -> None:
        """Before a backup over USB: the link's speed, and what to try when it is slow (tools/link_speed.py)"""
        link_speed.check(self._base(), self.host)

    def reachable(self) -> bool:
        """Whether root logs in; the session it opens stays for the commands that follow"""
        try:
            return self.session.run("true", timeout=20, login_wait=0).returncode == 0
        except subprocess.TimeoutExpired:
            return False

    def push(self, local: pathlib.Path | bytes, remote: str) -> None:
        """Copies a file (or bytes) to the Hub and checks its MD5 there."""
        data = local if isinstance(local, bytes) else local.read_bytes()
        def copy() -> subprocess.CompletedProcess:
            # a whole new copy each time (cat > replaces the file): safe to repeat
            meter = progress.Meter(len(data))
            r = ssh_hostkeys.run_with_input(self._cmd(f"cat > '{remote}'"), data, timeout=900, sent=meter.add)
            meter.end()
            r.stderr = r.stderr.decode(errors="replace") if isinstance(r.stderr, bytes) else r.stderr
            return r

        tries = [0]
        def counted() -> subprocess.CompletedProcess:
            tries[0] += 1
            return copy()

        r = ssh_session.retry_link(counted, self.LINK_WAIT, f"copying to {remote}")
        if tries[0] > 1:
            # the link dropped: the session opened before it may be dead without ssh knowing yet, and a
            # checksum sent into it would fail with no second try. The next command logs in again.
            self.close()
        if r.returncode != 0:
            raise SystemExit(f"Error: copying to {remote}: {r.stderr.strip() or 'the connection was lost'}")
        if self.run(f"md5sum '{remote}'").split()[0] != hashlib.md5(data).hexdigest():
            raise SystemExit(f"Error: {remote} on the {self.name} does not match the local file")

    def pull(self, remote: str, local: pathlib.Path, size: int | None = None) -> None:
        """Copies a file or a partition (/dev/mtdN, whose size the Hub says) from the device and
        checks its MD5. size: the bytes it holds, when the caller knows them (a progress count)."""
        # Never let a short final transfer make an incomplete set look complete.
        part = local.with_suffix(local.suffix + ".partial")
        f = part.open("xb")
        mtd = re.fullmatch(r"/dev/mtd[0-9]+", remote)
        try:
            total = self.mtd_size(remote) if mtd else size
            tries = [0]

            def read() -> subprocess.CompletedProcess:
                # a whole new read each time (reading changes nothing on the target): safe to repeat
                tries[0] += 1
                f.seek(0)
                f.truncate()
                return progress.stream(self._cmd(f"cat '{remote}'"), f, progress.Meter(total), BACKUP_STREAM_TIMEOUT)

            try:
                r = ssh_session.retry_link(read, self.LINK_WAIT, f"reading {remote}")
            except subprocess.TimeoutExpired:
                if not mtd:
                    raise
                if BACKUP_BLOCK_BYTES >= 1024 * 1024 and BACKUP_BLOCK_BYTES % (1024 * 1024) == 0:
                    block_label = f"{BACKUP_BLOCK_BYTES // (1024 * 1024)} MiB"
                else:
                    block_label = f"{BACKUP_BLOCK_BYTES // 1024} KiB"
                print(f"Reading {remote} timed out. Retrying in {block_label} blocks.", flush=True)
                f.seek(0)
                f.truncate()
                self._pull_blocks(remote, f)
            else:
                if r.returncode != 0:
                    said = r.stderr.decode(errors="replace").strip()
                    raise SystemExit(f"Error: reading {remote}: {said or 'the connection was lost'}")
            f.close()
            if tries[0] > 1:
                self.close()   # as in push(): the session may have died with the link
            checksum = self.run(f"md5sum '{remote}'").split()
            if not part.stat().st_size or not checksum or checksum[0] != md5_file(part):
                raise SystemExit(f"Error: the copy of {remote} does not match the {self.name}")
            if os.name == 'nt':
                part.rename(local)  # Windows refuses an existing destination
            else:
                os.link(part, local)
        except subprocess.TimeoutExpired:
            raise SystemExit(f"Error: reading {remote} timed out. Backup incomplete. Check the connection and retry.") from None
        finally:
            f.close()
            part.unlink(missing_ok=True)

    def pull_volumes(self, parts: list[tuple[str, int, pathlib.Path]],
                     stop: Callable[[], bool] = lambda: False, bb: str = "") -> list[str] | None:
        """Every (device, bytes, local file) of parts in one ssh stream (one login, issue #805 section
        8.6), cut at their sizes; then each device's MD5 on the target against its copy. The devices
        whose copy differs; None when stop() asked to end it (the files are then incomplete: the
        caller deletes them). An error when the stream ends short or stalls BACKUP_STALL seconds. bb:
        the BusyBox prefix of md5sum. A stream that the link cut is read again from the start (reading
        changes nothing on the target), for up to LINK_WAIT seconds from the cut."""
        give_up = None
        while True:
            try:
                return self._pull_volumes_once(parts, stop, bb)
            except _StreamCut as cut:
                now = time.monotonic()
                if give_up is None:
                    give_up = now + self.LINK_WAIT
                    if now + ssh_session.RETRY_PAUSE <= give_up:
                        print(f"  [!] the backup stream: no link to the target ({cut.said or 'no answer'}); "
                              f"reading it again for up to {round(self.LINK_WAIT)} s", file=sys.stderr, flush=True)
                if now + ssh_session.RETRY_PAUSE > give_up:
                    raise SystemExit(cut.message) from None
                for _, _, local in parts:
                    local.unlink(missing_ok=True)
                self.close()   # the session may have died with the link: the checksums log in again
                time.sleep(ssh_session.RETRY_PAUSE)

    def _pull_volumes_once(self, parts: list[tuple[str, int, pathlib.Path]],
                           stop: Callable[[], bool], bb: str) -> list[str] | None:
        """pull_volumes() without the second try: _StreamCut when the link cut the stream"""
        total = sum(size for _, size, _ in parts)
        proc = subprocess.Popen(self._cmd("cat " + " ".join(f"'{dev}'" for dev, _, _ in parts)),
                                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        done, err = [0], bytearray()

        def errors() -> None:   # read apart: a process left on the pipe never holds the end up
            with proc.stderr:
                while chunk := proc.stderr.read1(4096):
                    err.extend(chunk[:max(0, 4096 - len(err))])

        def copy() -> None:
            for _, size, local in parts:
                with local.open("xb") as f:
                    while (left := size - f.tell()) and (chunk := proc.stdout.read1(min(left, 65536))):
                        f.write(chunk)
                        done[0] += len(chunk)

        reader = threading.Thread(target=copy, daemon=True)
        reader.start()
        threading.Thread(target=errors, daemon=True).start()
        moved, moved_at, meter = 0, time.monotonic(), progress.Meter(total)
        rc = None
        try:
            while reader.is_alive():
                reader.join(0.5)
                if stop():
                    return None
                now, have = time.monotonic(), done[0]
                if have != moved:
                    moved, moved_at = have, now
                    meter.update(have)
                elif now - moved_at > BACKUP_STALL:
                    raise SystemExit(f"Error: the backup stream stalled ({have} of {total} bytes). Backup "
                                     "incomplete. Check the connection and retry.")
            meter.update(done[0])
            meter.end()
            try:
                rc = proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
        finally:
            proc.kill()
            proc.wait()
            reader.join(5)
            if not reader.is_alive():
                proc.stdout.close()
        if done[0] != total:
            said = bytes(err).decode(errors="replace").strip()
            message = (f"Error: the backup stream ended at {done[0]} of {total} bytes. Backup incomplete."
                       + (f" {said}" if said else ""))
            # ssh says nothing at LogLevel=ERROR when its keepalive ends a silent link (exit status
            # 255); a cat that ends early by itself is no link failure
            if (not said and rc == 255) or ssh_session.link_error(said):
                raise _StreamCut(message, said.splitlines()[-1] if said else "")
            raise SystemExit(message)
        return [dev for dev, _, local in parts
                if self.run(f"{bb}md5sum '{dev}'").split()[:1] != [md5_file(local)]]

    def mtd_size(self, remote: str) -> int:
        """The bytes of partition /dev/mtdN, as the Hub's /proc/mtd says"""
        device = remote.removeprefix("/dev/")
        sizes = [int(row[1], 16) for line in self.run("cat /proc/mtd").splitlines()
                 if len(row := line.split()) >= 2 and row[0] == device + ":" and re.fullmatch("[0-9a-fA-F]{1,8}", row[1])]
        if len(sizes) != 1 or not 0 < sizes[0] <= 128 * 1024 * 1024 or sizes[0] % 4096:
            raise SystemExit(f"Error: cannot verify the size of {remote}")
        return sizes[0]

    def _pull_blocks(self, remote, out):
        size = self.mtd_size(remote)
        meter = progress.Meter(size)
        for start in range(0, size, BACKUP_BLOCK_BYTES):
            length = min(BACKUP_BLOCK_BYTES, size - start)
            cmd = f"dd if={remote} bs=4096 skip={start // 4096} count={length // 4096}"
            r = subprocess.run(self._cmd(cmd), stdin=subprocess.DEVNULL, capture_output=True, timeout=BACKUP_BLOCK_TIMEOUT)
            if r.returncode or len(r.stdout) != length:
                raise SystemExit(f"Error: incomplete read of {remote} at byte {start}")
            out.write(r.stdout)
            meter.add(length)
        meter.end()

    def mtd(self, name: str) -> str:
        n = self.run(f"grep '\"{name}\"' /proc/mtd | cut -d: -f1").strip()
        if not n:
            raise SystemExit(f"Error: the Hub has no \"{name}\" partition")
        return f"/dev/{n}"

    def mtd_if_any(self, name: str) -> str:
        """/dev/mtdN of the partition, "" when the Hub has none"""
        n = self.run(f"grep '\"{name}\"' /proc/mtd | cut -d: -f1").strip()
        return f"/dev/{n}" if n else ""



def kernel_tag(uimage: pathlib.Path) -> str:
    """The data CRC of a uImage header, 8 hex digits ("" when it is no uImage): the tag of the
    kernel a staged root goes with (/cache/kernel6/rootfs.sqfs.kernel, build/kernel6/init.c)."""
    try:
        hdr = uimage.read_bytes()[:64]
    except OSError:
        return ""
    return hdr[24:28].hex() if len(hdr) == 64 and hdr[:4] == b"\x27\x05\x19\x56" else ""


class Installer:
    def __init__(self, hub: Hub, files: pathlib.Path, scripts: pathlib.Path, stock_root: pathlib.Path | None,
                 backups: pathlib.Path, force: bool = False):
        self.hub = hub
        self.files = files
        self.scripts = scripts
        self.stock_root = stock_root
        self.backups = backups
        self.force = force
        self.flash = files / "harmony-hub-flash.uImage"
        self.rootfs = files / "harmony-hub-rootfs.sqfs"
        self.kpkg = files / "kpkg"
        self.kpkg_plan: list[tuple[str, pathlib.Path, str]] = []   # (name, tarball, build): plan_packages
        self.hub_util = files / "static" / "hub_util"
        # the static BusyBox the fallback boot runs (build/kernel6/init.c): bundle tools/bin, or a
        # checkout's LINK=static build
        self.rescue_bb = next((p for p in (HERE / "bin" / "busybox", HERE.parent / "payload" / "bin" / "busybox")
                                if p.is_file()), None)
        self.busybox_later = False
        self.rootfs_staged = False   # an earlier run staged this very image (prepare_staged)
        self.stale: tuple[str, ...] = ()   # staged files of another run, removed by stage()
        self.stale_kb = 0
        self.backup_dir: pathlib.Path | None = None   # the stock-mode backup of this run
        # where write_kernel copies the kernel image: RAM, or /cache when the switch from stock emptied it
        self.kernel_path = "/tmp/k6_flash.uImage"
        # the stock system under U-Boot-NG (the way back to stock keeps it): the kernel goes behind it
        self.keep_ubootng = False
        self.unsafe = contextlib.ExitStack()   # the part a stop must not cut (stop_services)
        self.services_down = False   # stopped by this run, and the kernel not touched yet: failed_light()

    def same_as_hub(self) -> tuple[bool, bool]:
        """(the kernel partitions hold this kernel and no failed write is marked, the root partition
        holds this root file system), read from the flash; both False with --force"""
        if self.force or not (self.flash.is_file() and self.rootfs.is_file()):
            return False, False
        marked, k_sha, r_sha = parse_hub_images(self.hub.run(
            hub_images_cmd(self.flash.stat().st_size, self.rootfs.stat().st_size), check=False))
        return (not marked and k_sha == sha256_file(self.flash)), r_sha == sha256_file(self.rootfs)

    def check_files(self) -> None:
        missing = [p for p in (self.flash, self.rootfs, self.hub_util, *(self.scripts / s for s in RESCUE_SCRIPTS))
                   if not p.is_file()]
        if missing:
            raise SystemExit("Error: not found: " + ", ".join(str(p) for p in missing))

    # --- steps shared by the modes ---

    def stop_services(self) -> None:
        """Harmony-NG and the stock services stopped. From here to the Hub's return on the new system
        nothing stops the run (uncut.section, closed by main()): a cut would leave the Hub without
        services, half emptied or with a half-written kernel."""
        self.unsafe.enter_context(uncut.section("installing the Linux 6.18 system, then restarting the Hub on it"))
        self.services_down = True
        # hub_rf first, gracefully: the CC2544 shares the SPI bus with the flash (AGENTS.md)
        self.hub.run("touch /tmp/harmony_stop; for p in $(cat /tmp/harmony_supervisors.pid 2>/dev/null); "
                     "do kill -9 $p; done; killall -15 hub_rf 2>/dev/null; sleep 1; "
                     "killall -9 hub_rf hub_btstack hub_daemon hal luaworks 2>/dev/null; sleep 2; true")
        self.hub.led(LED_WORKING)

    def prepare_staged(self, kernel6_dir: str) -> None:
        """What an earlier run of this tool left in kernel6_dir (one that stopped at the kernel
        write and said to run it again): the same image is kept and counts as staged. Anything
        else staged there is only noted here (stale, stale_kb): the room checks count its space,
        and stage() removes it after every check, right before the push. A refusal removes
        nothing (an update may have staged that image for the next boot)."""
        have = self.hub.run(f"md5sum '{kernel6_dir}/rootfs.sqfs' 2>/dev/null; true").split()[:1]
        self.rootfs_staged = have == [md5_file(self.rootfs)]
        names = ("rootfs.sqfs.new", "rootfs.sqfs.failed", "busybox.new") + (() if self.rootfs_staged else ("rootfs.sqfs",))
        self.stale = tuple(f"{kernel6_dir}/{n}" for n in names)
        out = self.hub.run("for f in " + " ".join(f"'{p}'" for p in self.stale) + "; do "
                           "[ -f \"$f\" ] && ls -ld \"$f\"; done 2>/dev/null | "
                           # a cut busybox.new is stored compressed (JFFS2): its delete frees about half
                           "awk '{ if ($NF ~ /busybox\\.new$/) s += $5 / 2; else s += $5 } END { print int(s / 1024) }'; "
                           "true").strip()
        self.stale_kb = int(out) if out.isdigit() else 0
        if self.rootfs_staged:
            print(f"  the root file system image is staged already ({kernel6_dir}): kept")

    def room_kb(self, path: str) -> int:
        """Free KB plus what stage() will remove first (prepare_staged); -1: not measurable."""
        free = self.free_kb(path)
        return free + self.stale_kb if free >= 0 else -1

    def refuse_during_update(self) -> None:
        """An OTA update stages its own system image and stops the services itself: never both.
        Nor while safe_reboot.sh runs (an update that wrote its kernel restarts the Hub with it)."""
        if self.hub.run("ps | grep -c -e '[u]pdate.sh apply' -e '[s]afe_reboot.sh'; true").strip() not in ("", "0"):
            raise SystemExit("Error: an update or a restart runs on the Hub: run this again when it has ended. "
                             "Nothing was changed.")

    def start_services(self) -> None:
        """After a refusal on a 6.18 Hub: Harmony-NG back (best effort)."""
        self.hub.run("rm -f /tmp/harmony_stop; (/data/harmony/init.sh start >/dev/null 2>&1 &); true", check=False)
        self.services_down = False

    def steady_light(self) -> None:
        """The light hub_daemon chose (/tmp/hub_led_steady), else the led_mode setting's, as
        update.sh led_restore: after LED_WRITING on a path that goes on without a restart
        (hub_daemon writes the light only when its value changes)."""
        self.hub.run("v=$(cat /tmp/hub_led_steady 2>/dev/null); case \"$v\" in [0-9]|1[0-5]) ;; *) "
                     "m=$(sed -n 's/.*\"led_mode\": *\"\\([^\"]*\\)\".*/\\1/p' /data/harmony/config/settings.json 2>/dev/null); "
                     "case \"$m\" in off|always_off) v=0 ;; red) v=1 ;; amber|orange) v=5 ;; *) v=4 ;; esac ;; esac; "
                     "echo $v > /sys/class/input/input0/led 2>/dev/null; true", check=False)

    @contextlib.contextmanager
    def failed_light(self):
        """A run that ends with an error between stop_services() and the kernel write, without the
        services started again: the light says so, not "busy" or "writing" until the restart."""
        try:
            yield
        except BaseException:
            if self.services_down:
                self.hub.led(LED_FAILED)
            raise

    def free_kb(self, path: str) -> int:
        # the stock BusyBox has no df: Harmony-NG's own in /cache/bin, else (a freshly rooted stock
        # Hub without Harmony-NG) the static hub_util's df
        out = self.hub.run(f"(/cache/bin/busybox df -k '{path}' || df -k '{path}') 2>/dev/null | "
                           "awk 'NR == 2 { print $4 }'").strip()
        if not out.isdigit():
            self.push_hub_util()
            out = self.hub.run(f"/tmp/k6_hub_util df '{path}' 2>/dev/null; true").strip()
        return int(out) if out.isdigit() else -1   # -1: could not be measured

    def push_hub_util(self) -> None:
        """The static hub_util at /tmp/k6_hub_util, for what the stock BusyBox lacks (df, dd)"""
        if self.hub.run("[ -x /tmp/k6_hub_util ] && echo ok; true").strip() != "ok":
            self.hub.push(self.hub_util, "/tmp/k6_hub_util")
            self.hub.run("chmod 755 /tmp/k6_hub_util")

    def size_kb(self, paths: tuple[str, ...], stock_copies: tuple[str, ...] = ()) -> int:
        """KB the files under paths add up to by their sizes, without the SSH server STOCK_ERA_BIN
        keeps (dropbear*, scp, ssh) and without following links. The stock BusyBox 1.13.4 has no
        du, find or "ls -R" (the plain ls of an SSH command on a v3 Hub is the stock one): the
        shell walks the tree and "ls -ld" gives each size, as tools/backup_hub.py does. -1 when
        the Hub gives no number."""
        out = self.hub.run(size_walk_cmd(paths, stock_copies)).strip()
        return int(out) if out.isdigit() else -1

    def largest_files(self, but: tuple[str, ...], count: int = 5) -> str:
        """The largest files in /data outside of but, a line each, for the refusal for lack of room"""
        files = []
        for line in self.hub.run(file_walk_cmd(("/data",)) + "; true", check=False).splitlines():
            f = line.split(None, 8)   # mode, links, owner, group, size, date (3), path
            if len(f) == 9 and f[4].isdigit() and not any(f[8] == p or f[8].startswith(p + "/") for p in but):
                files.append((int(f[4]), f[8]))
        return "".join(f"  {(size + 1023) // 1024:5} KB  {path}\n" for size, path in sorted(files, reverse=True)[:count])

    def need_kb(self) -> int:
        """Room the root file system image needs, with a margin. The rescue BusyBox comes after it,
        only when there is room left (stage), else after the first boot (push_rescue_busybox).
        An image an earlier run staged (prepare_staged) is there already: then only the scripts."""
        return 32 if self.rootfs_staged else self.rootfs.stat().st_size // 1024 + 256

    def busybox_kb(self) -> int:
        return self.rescue_bb.stat().st_size // 1024 + 64 if self.rescue_bb else 0

    def make_room(self, data_top: str, need_kb: int, prefix: str, always: tuple[str, ...],
                  if_short: tuple[str, ...], first: str = "") -> None:
        """Runs first (a shell command) and removes always, then what a deploy puts back (if_short)
        until the data partition has need_kb free. prefix: where /data is seen from here (''
        through the running root). Nothing is removed when the free space cannot be measured."""
        if self.free_kb(data_top) < 0:
            raise SystemExit("Error: the free space of the data partition could not be measured: nothing was "
                             "removed or staged.")
        removed = bool(first or always)
        if first:
            self.hub.run(first)
        if always:
            self.hub.run("rm -rf " + " ".join(f"'{prefix}{p}'" for p in always) + "; true")
        for p in if_short:
            if self.room_kb(data_top) >= need_kb:
                break
            print(f"  removing {p} for room (the deploy puts it back)")
            self.hub.run(f"rm -rf '{prefix}{p}'; true")
            removed = True
        free = self.room_kb(data_top)
        # Harmony-NG is stopped by then and, on a stock Hub, its binaries are gone: no web UI left
        kernel = ("the kernel partition is incomplete from an earlier run: do not restart the Hub"
                  if removed and self.hub.run("[ -e /tmp/harmony_kernel_incomplete ] && echo y; true",
                                              check=False).strip() == "y" else "the kernel was not touched")
        how = (f" Harmony-NG is stopped and files a deploy puts back were removed already ({kernel}): free room "
               "over SSH (for example in /data/harmony/plugins or the custom icons) or deploy the release you "
               "had before, then run this again." if removed else
               " Remove plugins or custom icons (or move them to a USB stick) and run this again.")
        if free < 0:
            raise SystemExit("Error: the free space of the data partition could not be measured: nothing was staged."
                             + how)
        if free < need_kb:
            raise SystemExit(f"Error: the data partition has {free} KB free, the root file system image needs "
                             f"{need_kb} KB.{how}")

    def stage(self, kernel6_dir: str, data_top: str) -> None:
        """The root file system image and the rescue scripts to kernel6_dir on the Hub, then the
        rescue BusyBox when the data partition (data_top) still has room for it. Else it waits for
        the first boot of the 6.18 system (one data partition, about 10 MB; push_rescue_busybox)."""
        self.hub.led(LED_WRITING)
        stale = " ".join(f"'{p}'" for p in self.stale)
        self.hub.run(f"mkdir -p '{kernel6_dir}'; rm -f '{kernel6_dir}/rootfs.sqfs.failed' {stale}; true")
        for s in RESCUE_SCRIPTS:
            self.hub.push((self.scripts / s).read_bytes().replace(b"\r\n", b"\n"), f"{kernel6_dir}/{s}")
        self.hub.run(f"chmod 755 '{kernel6_dir}'/*.sh")
        # the kernel the root goes with (build/kernel6/init.c drops a staged root whose kernel is not
        # in flash, as after a cut install repaired with another release)
        tag = kernel_tag(self.flash)
        if not self.rootfs_staged:
            self.hub.push(self.rootfs, f"{kernel6_dir}/rootfs.sqfs.new")
            if tag:
                self.hub.run(f"echo {tag} > '{kernel6_dir}/rootfs.sqfs.kernel'")
            self.hub.run(f"mv -f '{kernel6_dir}/rootfs.sqfs.new' '{kernel6_dir}/rootfs.sqfs'")
        elif tag:
            self.hub.run(f"echo {tag} > '{kernel6_dir}/rootfs.sqfs.kernel'")
        if not self.rescue_bb:
            print("[!] No static BusyBox (tools/bin/busybox, or LINK=static build/build_busybox.sh mips): the "
                  "fallback boot will have no rescue shell")
            return
        if self.hub.run(f"md5sum '{kernel6_dir}/busybox' 2>/dev/null; true").split()[:1] == [md5_file(self.rescue_bb)]:
            return
        if self.free_kb(data_top) < self.busybox_kb():
            self.busybox_later = True
            print("[!] No room for the rescue BusyBox next to the root file system image: it goes to "
                  "/cache/kernel6 after the first boot. Until then the fallback boot has no rescue shell.")
            return
        try:
            self.push_busybox(kernel6_dir)
        except SystemExit as e:   # optional: the switch goes on without it
            self.hub.run(f"rm -f '{kernel6_dir}/busybox.new'; true", check=False)
            self.busybox_later = True
            print(f"[!] The rescue BusyBox could not be staged ({e}): it goes to /cache/kernel6 after the first boot.")

    def plan_packages(self) -> int:
        """The kernel module packages of this build that the Hub uses (KPKG_WANTED_CMD), to put
        beside the root file system (push_packages); returns the KB they need on flash. Which
        packages the build has: kpkg/index beside the images. One it does not have: its root file
        system has those drivers. Every other one the Hub uses must be there and fit this build,
        else nothing is changed: the new system would lose those features, with the data on a USB
        stick the data too. Images without an index: a build from before the packages, or an
        incomplete copy, which nothing tells apart; refused too (--force goes on without)."""
        local = {p.name[:-len(".tar.gz")]: p for p in sorted(self.kpkg.glob("*.tar.gz"))} if self.kpkg.is_dir() else {}
        self.kpkg_plan = []
        wanted = {n for n in self.hub.run(KPKG_WANTED_CMD, check=False).split() if re.fullmatch(r"[a-z0-9][a-z0-9-]*", n)}
        if not wanted:
            return 0
        index, kbuild = self.kpkg / "index", self.rootfs.parent / "kbuild-id"
        has = ({line.split()[0] for line in index.read_text().splitlines() if line.strip()}
               if index.is_file() else None)
        missing = sorted((wanted if has is None else wanted & has) - set(local))
        if missing:
            why = (f"{self.kpkg} lacks {', '.join(n + '.tar.gz' for n in missing)}" if has is not None else
                   f"{index} is missing, so it is not known whether this build has the drivers of "
                   f"{', '.join(missing)} in its root file system")
            if not self.force:
                raise SystemExit(f"Error: {why}, and the Hub uses {'it' if len(missing) == 1 else 'them'}. Nothing was "
                                 "changed: copy kpkg/ and kbuild-id of the build with the images (--force goes on "
                                 "without: a USB stick with the Hub's data or a USB Wi-Fi adapter may then not work).")
            print(f"[!] {why}: going on without (--force)")
        build = kbuild.read_text().strip() if kbuild.is_file() else ""
        for name in sorted((wanted if has is None else wanted & has) & set(local)):
            info = package_info(local[name])
            if not package_ok(info, name):
                raise SystemExit(f"Error: {local[name]} is not the {name} package. Nothing was changed.")
            builds = {build or info["build"], info["build"], *(b for _, _, b in self.kpkg_plan)}
            if len(builds) != 1:
                raise SystemExit(f"Error: {local[name]} is for another kernel build ({info['build']}) than the images "
                                 f"or the other packages ({', '.join(sorted(builds - {info['build']}))}). Nothing was changed.")
            self.kpkg_plan.append((name, local[name], info["build"]))
        return sum(p.stat().st_size * 5 // 4 // 1024 + 32 for _, p, _ in self.kpkg_plan)

    def push_packages(self) -> None:
        """The planned packages to KPKG/<build>/<name> (unpacked beside an installed one, which is
        renamed away and goes only when the new one is in its place, as kpkg_unpack of update.sh
        does), with the SHA-256 of their tarball as update.sh writes it, and the mark
        that the staged root file system has its packages (update.sh kpkg-sync then has nothing
        to do). A failure: the staged root file system goes and nothing is written (the new
        system would lack a driver the Hub uses)."""
        for name, path, build in self.kpkg_plan:
            d, tmp, sha = f"{KPKG}/{build}", f"/tmp/kpkg-{name}.tar.gz", sha256_file(path)
            if self.hub.run(f"cat '{d}/{name}/.sha256' 2>/dev/null; true", check=False).strip() == sha:
                continue
            print(f"  kernel module package {name} (build {build})")
            try:
                self.hub.push(path, tmp)
                new, old, dst = f"'{d}/.{name}.new'", f"'{d}/.{name}.old'", f"'{d}/{name}'"
                self.hub.run(f"mkdir -p '{d}' && rm -rf {new} {old} && mkdir {new} && "
                             f"tar -xzf '{tmp}' -C {new} && echo {sha} > {new}/.sha256 && "
                             f"{{ [ ! -d {dst} ] || mv {dst} {old}; }} && "
                             f"if mv {new} {dst}; then rm -rf {old}; "
                             f"else [ ! -d {old} ] || mv {old} {dst}; false; fi; "
                             f"r=$?; rm -rf '{tmp}' {new}; exit $r")
            except SystemExit as e:
                self.hub.run("rm -f /cache/kernel6/rootfs.sqfs; true", check=False)
                self.start_services()
                raise SystemExit(f"{e}\nError: the Hub uses the {name} package, and the new system's could not be "
                                 "stored: the staged root file system was removed and the kernel not written. "
                                 "Nothing else was changed: free space and run this again.") from None
        if self.kpkg_plan:
            # also for an image an earlier run staged (it may have stopped before this mark); no
            # image is staged when the root partition holds it already
            self.hub.run(f"[ ! -f /cache/kernel6/rootfs.sqfs ] || echo {md5_file(self.rootfs)} > "
                         "/cache/kernel6/rootfs.sqfs.kpkg; true", check=False)

    def push_busybox(self, kernel6_dir: str) -> None:
        """The rescue BusyBox as busybox.new, then renamed: a cut copy never replaces a good one."""
        self.hub.push(self.rescue_bb, f"{kernel6_dir}/busybox.new")
        self.hub.run(f"chmod 755 '{kernel6_dir}/busybox.new' && mv -f '{kernel6_dir}/busybox.new' '{kernel6_dir}/busybox'")

    def push_rescue_busybox(self) -> None:
        """After the first boot: the rescue BusyBox stage() had no room for."""
        if not self.busybox_later:
            return
        try:
            self.push_busybox("/cache/kernel6")
            print("  rescue BusyBox in /cache/kernel6")
        except SystemExit as e:
            print(f"[!] The rescue BusyBox could not be copied ({e}): build/deploy_hub.py puts it in "
                  "/cache/kernel6; until then the fallback boot has no rescue shell.")

    def firmware_from_stock_root(self, target: str) -> int:
        """PSKEY files from --stock-root, for a Hub whose stock root is gone.
        Returns how many files were added."""
        self.hub.run(f"mkdir -p '{target}'")
        have = self.hub.run(f"ls '{target}' 2>/dev/null; true").split()
        added = 0
        for name in STOCK_FIRMWARE:
            if name in have:
                continue
            src = self.stock_root / "lib" / "firmware" / name if self.stock_root else None
            if src and src.is_file():
                self.hub.push(src, f"{target}/{name}")
                added += 1
            else:
                print(f"[!] {name} is not on the Hub and no --stock-root has it: Bluetooth will not start")
        return added

    def write_kernel(self, staged_root: str = "") -> None:
        """flash-image (build/flash_image.c): 0 written, 3 nothing written (the old kernel is
        whole; 2, 126 and 127: it did not run), else the kernel partition may be incomplete. A
        written kernel clears the marks of a failed OTA kernel step (update.sh), which would keep
        refusing every reboot route. staged_root: the system image the old 6.18 kernel would write
        at its next boot (update mode); it goes when nothing was written, as update.sh does."""
        self.hub.push(self.hub_util, "/tmp/k6_hub_util")
        try:
            self.hub.push(self.flash, self.kernel_path)
        except SystemExit as e:
            if self.kernel_path == "/tmp/k6_flash.uImage":
                raise
            # /cache took no copy: RAM, as before the switch stages in /cache
            print(f"[!] {e}: the kernel image goes to /tmp instead")
            self.hub.run(f"rm -f '{self.kernel_path}'; true", check=False)
            self.kernel_path = "/tmp/k6_flash.uImage"
            self.hub.push(self.flash, self.kernel_path)
        kernel_path = self.kernel_path
        # kernel + kernel2 (stock U-Boot layout), or the one kernel partition of the U-Boot-NG layout
        k, k2 = self.hub.mtd("kernel"), self.hub.mtd_if_any("kernel2")
        self.hub.led(LED_WRITING)
        self.services_down = False   # from here on the result below says what the light shows
        try:
            out = self.hub.run(f"chmod 755 /tmp/k6_hub_util; killall -9 hub_rf hub_btstack 2>/dev/null; sleep 1; "
                               f"/tmp/k6_hub_util flash-image {'--keep-ubootng ' if self.keep_ubootng else ''}"
                               f"{kernel_path} {k} {k2} 2>&1; echo \"rc=$?\"",
                               check=False)
        except subprocess.TimeoutExpired:
            out = ""
        for ln in out.splitlines():
            if not ln.startswith("rc="):
                print(f"  {ln}")
        rc = next((ln[3:].strip() for ln in reversed(out.splitlines()) if ln.startswith("rc=")), "")
        if rc == "0":
            self.hub.run(f"rm -f {KERNEL_MARKS} '{kernel_path}'; true", check=False)
            return
        incomplete = self.hub.run("[ -e /tmp/harmony_kernel_incomplete ] && echo y; true",
                                  check=False).strip() == "y"
        if rc in ("2", "3", "126", "127") and not incomplete:
            if staged_root:
                # never a new root under the old kernel (build/kernel6/init.c writes it at any boot)
                self.hub.run(f"rm -f '{staged_root}' '{staged_root}.kernel'; true", check=False)
                self.start_services()
                raise SystemExit(f"Error: flash-image wrote nothing (exit {rc}): the old kernel is whole, the staged "
                                 "root file system image was removed again and Harmony-NG started again. Run this "
                                 "tool again.")
            self.hub.led(LED_FAILED)
            keep = (f" The backup for tools/rollback_kernel6.py is {self.backup_dir}: keep it (a run after a "
                    "restart backs up the Hub as it is now)." if self.backup_dir else "")
            raise SystemExit(f"Error: flash-image wrote nothing (exit {rc}): the old kernel is whole.{keep} The Hub "
                             "may be restarted (files removed for room come back with a deploy). The staged files "
                             "stay (the next run uses them). Run this tool again.")
        self.hub.run(": > /tmp/harmony_kernel_incomplete; true", check=False)
        raise SystemExit(f"Error: flash-image failed (exit {rc or 'unknown'}): the kernel partition may be "
                         "incomplete. Do not restart or unplug the Hub: run this tool again now. If the Hub "
                         "will not boot: with U-Boot-NG (USB recovery) it starts fastboot (amber), repair it with "
                         "the installer app over USB; without it, recover over serial with tools/uboot_mm_load.py "
                         "and harmony-hub-recovery.uImage (see docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md).")

    def install_uboot_ng(self, image: pathlib.Path) -> bool:
        """--uboot-ng (opt-in): U-Boot-NG, the USB fastboot recovery bootloader, on a Hub that runs this
        6.18 system (hub_util ubootng-install, payload/source/ubootng.c). On the stock layout it moves
        the kernel to 0x70000 and stages the root for 0x250000; True when the Hub must restart for
        that. On a Hub that has U-Boot-NG it writes the newer one in place (no restart). Exit 3 of
        hub_util: nothing written (a warning, the run goes on: U-Boot-NG is optional); 4: nothing written, an earlier install was cut; 5: the update in
        place was cut (only U-Boot-NG was written: run it again, never restart first); anything else
        stops the run with what to do (never "run it again": the moved kernel is gone from flash)."""
        print("=== U-Boot-NG (USB recovery bootloader) ===")
        self.hub.push(self.hub_util, "/tmp/k6_hub_util")
        self.hub.push(image, "/tmp/u-boot-ng.uImage")
        self.unsafe.enter_context(uncut.section("writing U-Boot-NG, the Hub's boot loader"))
        self.hub.run("touch /tmp/harmony_stop; for p in $(cat /tmp/harmony_supervisors.pid 2>/dev/null); "
                     "do kill -9 $p; done; killall -15 hub_rf 2>/dev/null; sleep 1; "
                     "killall -9 hub_rf hub_btstack 2>/dev/null; sleep 2; true")
        self.hub.led(LED_WRITING)
        try:
            out = self.hub.run("chmod 755 /tmp/k6_hub_util; /tmp/k6_hub_util ubootng-install /tmp/u-boot-ng.uImage 2>&1; "
                               "echo \"rc=$?\"", check=False)
        except subprocess.TimeoutExpired:
            out = ""
        for ln in out.splitlines():
            if not ln.startswith("rc="):
                print(f"  {ln}")
        rc = next((ln[3:].strip() for ln in reversed(out.splitlines()) if ln.startswith("rc=")), "")
        self.hub.run("rm -f /tmp/u-boot-ng.uImage; true", check=False)
        if rc == "0":
            if "Restart the Hub" in out:
                return True
            self.steady_light()
            self.start_services()   # a newer U-Boot-NG in place: it starts at the next boot
            return False
        if rc in ("2", "3", "126", "127"):
            # U-Boot-NG is optional: a refusal (a Hub Pro 2400, no room in /cache, a staged update)
            # wrote nothing, and the run goes on (install_hub.py: the deploy follows)
            self.steady_light()
            self.start_services()
            print("[!] U-Boot-NG was not installed (nothing was written; the reason is above). The Hub runs on "
                  "as before; the rest of the install goes on.")
            return False
        if rc == "4":
            # an earlier run was cut: its kernel is gone from flash, nothing this run could write fixes it
            self.steady_light()
            self.start_services()
            raise SystemExit("Error: an earlier U-Boot-NG install on this Hub was cut (above: what to do). Nothing "
                             "was written now. Do not run --uboot-ng again.")
        if rc == "5":
            # the update in place: kernel and root untouched, U-Boot-NG alone is cut; a run finishes it
            self.start_services()
            raise SystemExit("Error: updating U-Boot-NG in place failed (above: the reason). The kernel and root "
                             "are untouched. Do not restart the Hub (it would need the serial console): run this "
                             "tool again with --uboot-ng now, it writes U-Boot-NG again.")
        raise SystemExit("Error: writing U-Boot-NG failed (above: the reason and what to do). Running this tool "
                         "again cannot finish it: the kernel it moved is no longer in flash. Keep the Hub running "
                         "until you have read the message. After a restart, amber means USB recovery (fastboot: "
                         "repair it with the installer app); nothing at all means it needs the serial console.")

    def restart(self) -> None:
        self.services_down = False   # an error after this is no failed copy: the restarted Hub sets its light
        self.hub.run("(/data/harmony/bin/hub_sync || /cache/bin/busybox sync || sync) 2>/dev/null || true; sleep 2; "
                     "for m in $(awk '$3 == \"jffs2\" { print $2 }' /proc/mounts); do mount -o remount,ro $m 2>/dev/null; done; "
                     "/bin/sh -c true && (sleep 1; echo b > /proc/sysrq-trigger 2>/dev/null; reboot -f) >/dev/null 2>&1 &",
                     check=False, timeout=30)

    def _probe_relocated_candidate(self, ip: str, pinned_keys: list[str]) -> tuple[str, str, str] | None:
        """Verify candidate IP matches the pinned SSH host key. Returns ('ok', rel, ip) on the
        expected Linux 6.18 overlay root, ('stick', rel, ip) on a USB stick system (made with
        --copy-data it has the same host key), ('unexpected', rel, ip) when the pinned key matches
        on another system, or None if unreachable / host key differs."""
        pin_file = ssh_hostkeys.write_temp_known_hosts(ip, pinned_keys)
        try:
            check_cmd = (
                "uname -r; echo ---MTD---; cat /proc/mtd; echo ---OVR---; "
                "grep -c '^overlay / overlay' /proc/mounts; echo ---CMD---; cat /proc/cmdline; true"
            )
            cmd = ssh_hostkeys.pinned_probe_command(ip, pin_file, key_file=self.hub.key, command=check_cmd)
            try:
                r = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=15)
            except (subprocess.TimeoutExpired, OSError):
                return None
            if r.returncode != 0:
                return None
            parts_mtd = r.stdout.split("---MTD---", 1)
            if len(parts_mtd) != 2:
                return None
            rel = parts_mtd[0].strip()
            parts_ovr = parts_mtd[1].split("---OVR---", 1)
            if len(parts_ovr) != 2:
                return None
            mtd = parts_ovr[0]
            ovr, _, cmdline = parts_ovr[1].partition("---CMD---")
            ovr = ovr.strip()
            if stick_boot(cmdline):
                return "stick", rel, ip
            try:
                if detect_mode(rel, mtd) == CURRENT and ovr == "1":
                    return "ok", rel, ip
            except SystemExit:
                pass
            return "unexpected", rel, ip
        finally:
            try:
                pin_file.unlink()
            except OSError:
                pass

    def _find_relocated_hub(self, orig_ip: str, pinned_keys: list[str]) -> tuple[str, str, str] | None:
        """Scan nearby private /24 IPs for port 22 and verify pinned SSH host key + 6.18 state."""
        candidates = ssh_hostkeys.nearby_lan_ips(orig_ip)
        if not candidates or not pinned_keys:
            return None

        def _port_open(ip: str) -> str | None:
            try:
                with socket.create_connection((ip, 22), timeout=0.25):
                    return ip
            except OSError:
                return None

        for i in range(0, len(candidates), 16):
            chunk = candidates[i:i + 16]
            with concurrent.futures.ThreadPoolExecutor(max_workers=len(chunk)) as pool:
                open_ips = [ip for ip in pool.map(_port_open, chunk) if ip is not None]
            for ip in open_ips:
                hit = self._probe_relocated_candidate(ip, pinned_keys)
                if hit is not None:
                    return hit
        return None

    def wait_back(self) -> None:
        print("=== Waiting for the Hub (the first boot writes the root file system: a few minutes) ===")
        with progress.waiting(20 + 600):   # the pause, then the tries: the first boot's limit
            self._wait_back()

    def _wait_back(self) -> None:
        orig_ip = self.hub.host
        pinned_keys = ssh_hostkeys.pinned_keys_for_host(orig_ip)
        announced_scan = False
        self.hub.close()   # the restart ends it, maybe without a word: the tries start with a new login
        time.sleep(20)
        end = time.time() + 600
        attempts = 0
        while time.time() < end:
            if self.hub.reachable():
                # U-Boot-NG boots a USB stick's default system first (docs/USB_BOOT.md): that one
                # runs with the flash read-only, and is no place for the rest of the install
                cmdline = self.hub.run("cat /proc/cmdline", check=False)
                if stick_boot(cmdline):
                    raise SystemExit(STICK_BACK)
                rel = self.hub.run("uname -r").strip()
                mtd = self.hub.run("cat /proc/mtd")
                if detect_mode(rel, mtd) == CURRENT and self.hub.run("grep -c '^overlay / overlay' /proc/mounts; true").strip() == "1":
                    print(f"  back: {rel}, one data partition, root file system boot")
                    return
                raise SystemExit(f"Error: the Hub is back but not as expected ({rel}; root file system boot: no). "
                                 "Over SSH: cat /tmp/rc.log, ls /cache/kernel6")
            attempts += 1
            if attempts >= 3 and attempts % 2 == 1 and pinned_keys:
                if not announced_scan:
                    subnet = ".".join(orig_ip.split(".")[:3]) + ".0/24"
                    print(f"  not at {orig_ip}: looking for the Hub on {subnet}")
                    announced_scan = True
                hit = self._find_relocated_hub(orig_ip, pinned_keys)
                if hit is not None:
                    state, rel, new_ip = hit
                    ssh_hostkeys.record_pinned_keys(new_ip, pinned_keys)
                    self.hub.host = new_ip
                    if state == "stick":
                        raise SystemExit(STICK_BACK)
                    if state != "ok":
                        raise SystemExit(
                            f"Error: the Hub is back at {new_ip} but not as expected ({rel}; root file system boot: no). "
                            "Over SSH: cat /tmp/rc.log, ls /cache/kernel6"
                        )
                    print(f"  back: {rel}, one data partition, root file system boot (Hub moved to {new_ip})")
                    print(f"HUB_RELOCATED_IP={new_ip}")
                    return
            time.sleep(10)
        raise SystemExit("Error: the Hub did not come back within 10 minutes. Check the light; the serial "
                         "console shows the boot. If the Hub will not boot, recover over serial with "
                         "tools/uboot_mm_load.py and harmony-hub-recovery.uImage "
                         "(docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md).")

    # --- the modes ---

    def from_stock_room(self) -> int:
        """The KB the switch needs in the stock data partition (the stock union root writes to its
        top: /kernel6, /cache-import). Measured before anything goes (also before the backup): a
        refusal leaves Harmony-NG as it was. What the delete frees is an estimate: JFFS2 stores the
        files compressed, so about half of their sizes (the root file system image is squashfs and
        takes its full size). The files: the stock-era Harmony-NG files, what a deploy puts back and
        the copies of stock programs in the data partition (STOCK_COPIES)."""
        need = self.need_kb()
        free = self.room_kb("/data")
        if free < 0:
            raise SystemExit("Error: the free space of the data partition could not be measured: nothing was changed.")
        removable = STOCK_ERA + ("/data/harmony/bin",) + REDEPLOYABLE
        files = self.size_kb(removable, STOCK_COPIES)
        if files < 0:
            raise SystemExit("Error: the files in the data partition could not be counted: nothing was changed.")
        if free + files // 2 < need:
            # (a USB stick, as make_room says, needs the 6.18 system)
            largest = self.largest_files(removable)
            raise SystemExit(f"Error: the 6.18 system needs {need} KB in the data partition and {free} KB are free. "
                             f"The files the switch can remove ({files} KB) free about {files // 2} KB more, since "
                             f"they are stored compressed: {need - free - files // 2} KB are missing. Nothing was "
                             "changed.\n"
                             + (f"The largest other files in /data:\n{largest}" if largest else "")
                             + "Remove plugins or custom icons and run this again.")
        return need

    def ubootng_in_kernel(self) -> bool:
        """The stock system runs under U-Boot-NG: the stock "kernel" partition (0x10000) starts
        with U-Boot-NG, the stock kernel is behind it (hub_util restore keeps U-Boot-NG). The switch
        then writes the 6.18 kernel behind it too (flash-image --keep-ubootng); it must fit before
        the stock root (0x1f0000), which stays mounted until the restart."""
        self.push_hub_util()
        name = self.hub.run(UBOOTNG_PROBE, check=False)
        if not name.startswith("U-Boot-NG"):
            return False
        if self.flash.is_file() and self.flash.stat().st_size > UBOOTNG_KERNEL_MAX:
            raise SystemExit(f"Error: {self.flash.name} is {self.flash.stat().st_size} bytes: behind U-Boot-NG "
                             f"there are {UBOOTNG_KERNEL_MAX}. Nothing was changed.")
        print("  U-Boot-NG starts this stock system: it stays, the 6.18 kernel goes behind it")
        return True

    def from_stock(self) -> None:
        h = self.hub
        self.keep_ubootng = self.ubootng_in_kernel()
        if h.run("ls /lib/firmware/csr8811-a06.psr /lib/firmware/csr8811-a08.psr "
                 "/lib/firmware/csr8811-a08-pb1.psr >/dev/null 2>&1 && echo ok; true").strip() != "ok":
            raise SystemExit("Error: the stock PSKEY files are missing from /lib/firmware")
        self.prepare_staged("/cache-import/kernel6")
        need = self.from_stock_room()
        # Stop hal, luaworks, and Harmony-NG before reading mtd4/mtd5: a live daemon writing to
        # /data or /cache changes the partition between cat and md5sum in pull()
        print("=== Stopping Harmony-NG and stock services ===")
        self.stop_services()
        # A run before this one in the same boot took the backup (BACKUP_MARK, in RAM: a restart
        # clears it) and may have removed files since: that backup is the stock one, if it is here
        # and Harmony-NG is not back (STOCK_ERA_BIN removed hub_daemon, a deploy puts it back)
        prev = h.run(f"[ -e /data/harmony/bin/hub_daemon ] || cat {BACKUP_MARK} 2>/dev/null; true").strip()
        bk = self.backups / prev if prev and "/" not in prev and prev not in (".", "..") else None
        if bk and complete_backup(bk):
            print(f"=== A run before this one backed the Hub up: no new backup. Backup for "
                  f"tools/rollback_kernel6.py: {bk} ===")
        else:
            prepared = self.rootfs_staged or h.run(
                "{ [ -d /data/harmony ] && [ ! -e /data/harmony/bin/hub_daemon ]; } || "
                "[ -e /tmp/harmony_kernel_incomplete ] && echo y; true").strip() == "y"
            if prepared:
                older = sorted(str(d) for d in self.backups.glob(f"{h.host}-*") if complete_backup(d))
                print("[!] An earlier run removed Harmony-NG's binaries (or left the kernel incomplete): this "
                      "backup is not the Hub as it was. For a rollback keep the backup of the first run"
                      + (": " + ", ".join(older) if older else " (none found in this folder)") + ".")
            bk = self.backups / f"{h.host}-{datetime.datetime.now():%Y%m%d-%H%M%S}"
            print(f"=== Backing up to {bk} ===")
            backup_location.mkdir(self.backups)
            bk.mkdir(parents=True)
            for part in BACKUP_PARTS:
                h.pull(h.mtd(part), bk / f"{part}.bin")
                print(f"  {part}: {(bk / f'{part}.bin').stat().st_size} bytes")
            h.run(f"echo '{bk.name}' > {BACKUP_MARK}")
        self.backup_dir = bk
        print("=== Making room in the data partition ===")
        self.make_room("/data", need, "", STOCK_ERA, REDEPLOYABLE, first=STOCK_ERA_BIN + "; " + STOCK_COPIES_RM)
        # The 6.18 system makes a new /cache: empty the stock one, so the kernel image is staged
        # there and not in RAM. /cache/bin (BusyBox: sync for restart()) stays until the restart.
        print("=== Clearing /cache and staging the 6.18 system ===")
        self.hub.run('for p in /cache/* /cache/.[!.]*; do [ "$p" = /cache/bin ] || rm -rf "$p"; done; true',
                     check=False)
        self.stage("/cache-import/kernel6", "/data")
        # the first 6.18 start has no Harmony-NG yet (the deploy follows): rc.sh shows "busy", not "failed"
        h.run("touch /cache-import/kernel6/installing; true", check=False)
        h.run("mkdir -p /kernel6/firmware && cp " + " ".join(f"/lib/firmware/{n}" for n in STOCK_FIRMWARE)
              + " /kernel6/firmware/")
        print("=== Writing the 6.18 kernel ===")
        self.kernel_path = "/cache/k6_flash.uImage"
        self.write_kernel()
        print("=== Restarting ===")
        self.restart()
        print(f"Backup for tools/rollback_kernel6.py: {bk}")

    def from_old_layout(self) -> None:
        h = self.hub
        mounts = h.run("cat /proc/mounts")
        if " /overlay jffs2 " in mounts:
            top, prefix = "/overlay", ""   # the running overlay root shows /data
        elif " /mnt/data jffs2 " in mounts:
            top = "/mnt/data"
            prefix = "/mnt/data/upper" if h.run("[ -d /mnt/data/upper ] && echo y; true").strip() else "/mnt/data"
        elif " /tmp/k6data jffs2 " in mounts:   # mounted by a run before this one
            top, prefix = "/tmp/k6data", "/tmp/k6data/upper"
        else:   # data and cache on a USB stick: the flash data partition is not mounted
            h.run("mkdir -p /tmp/k6data && mount -t jffs2 mtd:data /tmp/k6data")
            top, prefix = "/tmp/k6data", "/tmp/k6data/upper"
        self.prepare_staged(f"{top}/cache-import/kernel6")
        need = self.need_kb()
        if self.free_kb(top) < 0:
            raise SystemExit("Error: the free space of the data partition could not be measured: nothing was changed.")
        print("=== Stopping Harmony-NG ===")
        self.stop_services()
        # the 6.18 binaries in /data/harmony/bin work: they go only when room is short
        try:
            self.make_room(top, need, prefix, (), REDEPLOYABLE + ("/data/harmony/bin",))
        except SystemExit:
            self.start_services()
            raise
        print("=== Staging the 6.18 system and the boot flags ===")
        self.stage(f"{top}/cache-import/kernel6", top)
        for flag in KEEP_FLAGS:
            h.run(f"[ -f /cache/kernel6/{flag} ] && cp /cache/kernel6/{flag} '{top}/cache-import/kernel6/'; true")
        self.firmware_from_stock_root(f"{prefix}/kernel6/firmware")
        print("=== Writing the 6.18 kernel (one data partition) ===")
        self.write_kernel()
        print("=== Restarting ===")
        self.restart()

    def update(self, confirm=None) -> bool:
        """Writes what differs from the Hub's partitions and restarts; False when nothing differs
        (nothing is stopped or written, no restart)."""
        kernel_same, root_same = self.same_as_hub()
        if kernel_same and root_same:
            print("  The Hub's kernel and root file system partitions hold these images: nothing to write "
                  "(--force writes them again).")
            # the firmware files are no part of the images: --stock-root still adds missing ones
            if self.firmware_from_stock_root("/kernel6/firmware"):
                print("  Firmware files added from --stock-root: restart the Hub for Bluetooth to use them.")
            return False
        if confirm is not None:
            confirm()
        # measured before the services stop: a refusal leaves the Hub running
        self.prepare_staged("/cache/kernel6")
        if root_same:
            # the root partition holds this image: only the rescue scripts are staged (a different
            # image staged earlier is removed by stage(), prepare_staged counted it as stale)
            self.rootfs_staged = True
        need = (32 if self.rootfs_staged else self.rootfs.stat().st_size // 1024 + 128) + self.plan_packages()
        free = self.room_kb("/cache/kernel6")
        if free < need:
            raise SystemExit((f"Error: /cache has {free} KB free, the root file system image needs {need} KB"
                              if free >= 0 else "Error: the free space of /cache could not be measured")
                             + ". Nothing was changed.")
        print("=== Stopping Harmony-NG ===")
        self.stop_services()
        print("=== Staging the root file system and the rescue scripts ===")
        self.stage("/cache/kernel6", "/cache/kernel6")
        self.push_packages()
        self.firmware_from_stock_root("/kernel6/firmware")
        if kernel_same:
            print("  The Hub's kernel partitions hold this kernel: not written again (--force writes it)")
        else:
            print("=== Writing the kernel ===")
            self.write_kernel(staged_root="/cache/kernel6/rootfs.sqfs")
        print("=== Restarting ===")
        self.restart()
        return True


def cache_note(mode: str) -> str:
    """What the install takes from /cache, for the question before it ("" when nothing)"""
    if mode == OLD_LAYOUT:
        return "Everything in /cache except the boot flags goes (the deploy afterwards puts Harmony-NG's files back)."
    if mode == STOCK:
        return ("Everything in /cache goes (the 6.18 system makes a new one; the deploy afterwards puts "
                "Harmony-NG's files back).")
    return ""


def confirm_install(mode: str) -> None:
    print("WARNING: Powering off or disconnecting the Hub during kernel installation or its first")
    print("reboot can soft-brick the device and require serial UART recovery")
    print("(docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md).")
    print("Strongly advised: only proceed when the Hub is powered from a battery-backed device")
    print("(such as a power bank or a laptop) until the installation and reboot finish.")
    if cache_note(mode):
        print(cache_note(mode))
    try:
        ans = input("Is the Hub connected to a battery-backed power source and ready to continue? [y/N] ")
    except (EOFError, RuntimeError, OSError):
        raise SystemExit("Nothing changed: no answer (stdin is not a terminal); --yes runs without the question.")
    if ans.strip().lower() not in ("y", "yes"):
        raise SystemExit("Nothing changed.")


def find_deploy_tool() -> pathlib.Path | None:
    for p in (HERE.parent / "build" / "deploy_hub.py", HERE.parent / "deploy_hub.py"):
        if p.is_file():
            return p
    return None


def main() -> None:
    ap = argparse.ArgumentParser(description="Install or update the Linux 6.18 Hub system over SSH")
    ap.add_argument("host", help="Hub IP or host name")
    ap.add_argument("--key", "-k", help="SSH private key for root (default: SSH_KEY, ~/.ssh/harmony_owner_*)")
    ap.add_argument("--files", type=pathlib.Path,
                    help="folder with harmony-hub-flash.uImage, harmony-hub-rootfs.sqfs, static/hub_util "
                         "(default: build/output/kernel6, or kernel6/ of a release bundle)")
    ap.add_argument("--stock-root", type=pathlib.Path,
                    help="extracted stock root file system, for the PSKEY files on a Hub "
                         "that has none (default: background/hub_firmware_extracted/squashfs-root)")
    ap.add_argument("--force", "-f", action="store_true",
                    help="update: write the kernel and root file system also when the Hub's partitions hold them")
    ap.add_argument("--no-deploy", action="store_true", help="do not run build/deploy_hub.py afterwards")
    ap.add_argument("--start-fresh", action="store_true",
                    help="passed to build/deploy_hub.py: leave out the Logitech setup already on the Hub "
                         "(a second-hand Hub's devices and activities)")
    ap.add_argument("--yes", "-y", action="store_true", help="do not ask for confirmation before installing or updating")
    ap.add_argument("--uboot-ng", action="store_true",
                    help="afterwards install U-Boot-NG (u-boot-ng-hub.uImage in --files): USB recovery with "
                         "fastboot instead of the serial console; moves the kernel and root partitions")
    ssh_hostkeys.add_reset_option(ap, "the Hub")
    backup_location.add_option(ap)
    a = ap.parse_args()
    backup_location.use_option(a.backup_dir)
    if getattr(a, "reset_host_key", False):
        ssh_hostkeys.reset_host(a.host)

    repo = HERE.parent
    files = a.files or next((p for p in (repo / "build" / "output" / "kernel6", repo / "kernel6") if p.is_dir()),
                            repo / "build" / "output" / "kernel6")
    scripts = repo / "build" / "kernel6" if (repo / "build" / "kernel6").is_dir() else files
    stock_root = a.stock_root or repo / "background" / "hub_firmware_extracted" / "squashfs-root"
    inst = Installer(Hub(a.host, find_key(a.key)), files, scripts, stock_root if stock_root.is_dir() else None,
                     backup_folder(), force=a.force)
    inst.check_files()
    # beside the images (a release bundle's kernel6/), else a checkout's build/build_uboot_ng.sh output
    uboot_ng = next((p for p in (files / "u-boot-ng-hub.uImage", repo / "build" / "output" / "uboot_ng" / "u-boot-ng-hub.uImage")
                     if p.is_file()), files / "u-boot-ng-hub.uImage")
    if a.uboot_ng and not uboot_ng.is_file():
        raise SystemExit(f"Error: not found: {uboot_ng} (build/build_uboot_ng.sh)")

    h = inst.hub
    if not h.reachable():
        raise SystemExit(f"Error: no SSH login as root on {a.host}")
    # booted from a USB stick (U-Boot-NG, docs/USB_BOOT.md): the flash is read-only and has no
    # kernel partition. Before anything is asked or stopped, as update.sh does
    if stick_boot(h.run("cat /proc/cmdline", check=False)):
        raise SystemExit(STICK_BOOT)
    mode = detect_mode(h.run("uname -r"), h.run("cat /proc/mtd"))
    print(f"=== {a.host}: " + {STOCK: "stock kernel: switch to the Linux 6.18 system",
                                OLD_LAYOUT: "6.18 system, old flash layout: switch to one data partition",
                                CURRENT: "6.18 system: update"}[mode] + " ===")
    inst.refuse_during_update()
    with inst.unsafe, inst.failed_light():
        if mode == CURRENT:
            changed = inst.update(confirm=None if a.yes else lambda: confirm_install(CURRENT))
        else:
            if not a.yes:
                confirm_install(mode)
            changed = {STOCK: inst.from_stock, OLD_LAYOUT: inst.from_old_layout}[mode]() is not False
        if changed:
            inst.wait_back()
        if a.uboot_ng and inst.install_uboot_ng(uboot_ng):
            print("=== Restarting through U-Boot-NG ===")
            inst.restart()
            inst.wait_back()
        inst.push_rescue_busybox()
    deploy = find_deploy_tool()
    if a.no_deploy or not deploy:
        flag = " --start-fresh" if a.start_fresh else ""
        if a.no_deploy and a.start_fresh:
            print(f"Done. Run build/deploy_hub.py{flag} to install Harmony-NG without the stock setup.")
        elif a.no_deploy:
            print("Done.")
        else:
            print(f"Done. Run build/deploy_hub.py{flag} to install Harmony-NG.")
        return
    print("=== Harmony-NG (build/deploy_hub.py) ===")
    # the Hub holds these images now (or held them already): no second comparison by the deploy,
    # which would compare with its own folder, not with --files
    cmd = [sys.executable, str(deploy), inst.hub.host, "--skip-kernel-check"] + (["--key", inst.hub.key] if inst.hub.key else [])
    if a.start_fresh:
        cmd.append("--start-fresh")
    sys.exit(subprocess.call(cmd))


if __name__ == "__main__":
    main()
