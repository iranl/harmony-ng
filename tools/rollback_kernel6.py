#!/usr/bin/env python3
"""Put a Hub on the Linux 6.18 system back on the stock firmware, over SSH, from the backup
tools/install_kernel6.py made at the switch (Windows, macOS, Linux; Python 3 and OpenSSH).

    python tools/rollback_kernel6.py <hub-ip> <backup-dir> [--key KEY] [--factory-fresh] [--yes]

The backup's kernel + kernel2, root, data and cache partitions are written back byte for byte:
the Hub is as it was at the switch (stock firmware, the Harmony-NG and settings of that day;
what changed since is lost). The images go to the Hub's RAM (/tmp) first (on a 32 MB Hub with
too little /tmp, kernels and root go to /data/rb, deleting redeployable files only when needed); the static rescue
hub_util (TOOLCHAIN_VER=2017.05 LINK=static sh build/compile_all.sh util) checks them, makes every flash file system
read-only, writes them and restarts the Hub (hub_util restore). Do not cut the power until the
Hub is back on the stock firmware: a cut write leaves a Hub that needs the serial console.

A Hub with U-Boot-NG (USB recovery, install_kernel6.py --uboot-ng) keeps it: the stock kernel goes
behind it (0x70000) and U-Boot-NG starts it with the stock boot arguments; the stock root goes where
the stock kernel looks for it (0x1f0000). Pair held at power on then starts fastboot (USB recovery)
instead of the stock factory reset, also on the stock firmware, and a cut write needs no serial
console: the installer app repairs the Hub over USB. That repair writes the 6.18 system of the app's
release, not the stock firmware: the Hub then runs 6.18 without Harmony-NG's programs, and this tool
has to be run again. install_kernel6.py later writes the 6.18 kernel behind U-Boot-NG again.

--factory-fresh: for a backup without data.bin/cache.bin (made by the old shell tool): the data
and cache partitions are erased instead, and the stock firmware starts like a new Hub.
"""

from __future__ import annotations

import argparse
import pathlib
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import ssh_hostkeys  # noqa: E402
import backup_location  # noqa: E402
from install_kernel6 import Hub, backup_folder, find_key, stick_boot  # noqa: E402

STOCK_PART = 0x500000   # the stock data and cache partitions


def datacache_image(bk: pathlib.Path, factory_fresh: bool) -> bytes:
    """data.bin + cache.bin of the backup, or erased flash for --factory-fresh."""
    data, cache = bk / "data.bin", bk / "cache.bin"
    if data.is_file() and cache.is_file():
        img = data.read_bytes() + cache.read_bytes()
        if len(img) != 2 * STOCK_PART:
            raise SystemExit(f"Error: data.bin and cache.bin must be {STOCK_PART} bytes each")
        return img
    if not factory_fresh:
        raise SystemExit(f"Error: {bk} has no data.bin/cache.bin (a backup of the old shell tool). "
                         "--factory-fresh erases the data instead: the stock firmware then starts like a new Hub.")
    return b"\xff" * (2 * STOCK_PART)


def free_kb(hub, path: str) -> int:
    """Free space in KiB on the filesystem holding path, or -1 if unknown."""
    out = hub.run(f"df -k '{path}' 2>/dev/null | awk 'NR == 2 {{ print $4 }}'", check=False).strip()
    return int(out) if out.isdigit() else -1


# Redeployable (build/deploy_hub.py) or disposable files that may go for room on /data, least
# needed first. Never the fallback boot's rescue BusyBox or the kernel module packages under
# /cache/kernel6: the Hub needs them if the rollback stops halfway.
REDEPLOYABLE = ("/data/harmony/crashlogs", "/data/harmony/www", "/data/harmony/icons.tar.gz",
                "/data/harmony/remote_ui.ota.gz", "/data/harmony/plugins", "/data/harmony/bin")


def stage_layout(hub_util_size: int, kernels: int, root: int, datacache: int, tmp_free: int,
                 data_free: int) -> tuple[str, str] | None:
    """Where kernels.bin and root.bin go ("/tmp/rb" or "/data/rb"; hub_util and datacache.bin
    always go to /tmp/rb), or None when nothing fits. A free size of -1 (unknown) counts as
    enough: the copy itself then says when it is not."""
    if tmp_free < 0 or tmp_free >= (hub_util_size + kernels + root + datacache) // 1024 + 1024:
        return "/tmp/rb", "/tmp/rb"
    tmp_left = tmp_free - ((hub_util_size + datacache) // 1024 + 256)
    if tmp_left < 0:
        return None   # hub_util and datacache.bin alone do not fit: no room on /data helps
    if data_free < 0 or data_free >= (kernels + root) // 1024 + 512:
        return "/data/rb", "/data/rb"
    if tmp_left >= kernels // 1024 + 256 and data_free >= root // 1024 + 256:
        return "/tmp/rb", "/data/rb"
    return None


def stage_images(hub, hub_util: pathlib.Path, kernels: bytes, root: bytes, datacache: bytes,
                 deleted: list[str] | None = None) -> str:
    """Stage hub_util and the stock images. All in /tmp/rb (RAM) when /tmp has room; on 32 MB
    Hubs (/tmp ~14 MB) kernels.bin and root.bin go on /data/rb (flash, the "data" JFFS2: hub_util
    restore writes them before it overwrites that partition), or kernels.bin in /tmp/rb and
    root.bin on /data/rb. Only when none of these fits are REDEPLOYABLE files deleted, one at a
    time; each deleted path is appended to deleted."""
    sizes = (hub_util.stat().st_size, len(kernels), len(root), len(datacache))
    tmp_free = free_kb(hub, "/tmp")
    data_free = free_kb(hub, "/data")
    layout = stage_layout(*sizes, tmp_free, data_free)
    need_tmp_kb = (sizes[0] + sizes[3]) // 1024 + 256
    if layout is None and 0 <= tmp_free < need_tmp_kb:
        # deleting files on /data cannot help: datacache.bin always goes to RAM
        raise SystemExit(f"Error: /tmp has {tmp_free} KB free, too little for hub_util + datacache.bin "
                         f"({need_tmp_kb} KB). Restart the Hub and try again.")
    for p in REDEPLOYABLE:
        if layout:
            break
        print(f"  removing {p} for room on /data")
        hub.run(f"rm -rf '{p}'", check=False)
        if deleted is not None:
            deleted.append(p)
        data_free = free_kb(hub, "/data")
        layout = stage_layout(*sizes, tmp_free, data_free)
    if layout is None:
        raise SystemExit(
            f"Error: /tmp has {tmp_free} KB free and /data {data_free} KB: too little for the stock images "
            f"({(len(kernels) + len(root)) // 1024} KB of kernels.bin + root.bin). Free space under /data and "
            "try again."
        )

    kdir, rdir = layout
    where = {("/tmp/rb", "/tmp/rb"): "the Hub's RAM",
             ("/data/rb", "/data/rb"): "RAM, kernels and root to /data/rb",
             ("/tmp/rb", "/data/rb"): "RAM, root to /data/rb"}[layout]
    print(f"=== Copying the stock images to {where} ===")
    if "/data/rb" in layout:
        hub.run("mkdir -p /data/rb")
    hub.push(datacache, "/tmp/rb/datacache.bin")
    hub.push(hub_util, "/tmp/rb/hub_util")
    hub.push(kernels, f"{kdir}/kernels.bin")
    hub.push(root, f"{rdir}/root.bin")
    return f"{kdir}/kernels.bin {rdir}/root.bin /tmp/rb/datacache.bin"


def abort_message(deleted: list[str]) -> str:
    """What the Hub is left with when the rollback stops before the write: services off, maybe
    files deleted for room."""
    msg = ("Nothing was written to the flash, but Harmony-NG's services are stopped: restart the Hub "
           "(unplug it and plug it in again) to start them.")
    if deleted:
        msg += (f" Removed for room on /data: {', '.join(deleted)}; build/deploy_hub.py puts Harmony-NG's "
                "files back (reinstall removed plugins).")
    return msg


def main() -> None:
    ap = argparse.ArgumentParser(description="Back to the stock firmware from an install_kernel6.py backup")
    ap.add_argument("host")
    ap.add_argument("backup", type=pathlib.Path, help="backups/<hub>-<date> of tools/install_kernel6.py")
    ap.add_argument("--key", "-k", help="SSH private key for root (default: SSH_KEY, ~/.ssh/harmony_owner_*)")
    ap.add_argument("--hub-util", type=pathlib.Path,
                    default=next((p for p in (HERE.parent / "build" / "output" / "kernel6" / "static" / "hub_util",
                                              HERE.parent / "kernel6" / "static" / "hub_util") if p.is_file()),
                                 HERE.parent / "build" / "output" / "kernel6" / "static" / "hub_util"),
                    help="static hub_util (TOOLCHAIN_VER=2017.05 LINK=static sh build/compile_all.sh util; kernel6/static in a release bundle)")
    ap.add_argument("--factory-fresh", action="store_true", help="erase data and cache when the backup has none")
    ap.add_argument("--yes", "-y", action="store_true", help="do not ask")
    ssh_hostkeys.add_reset_option(ap, "the Hub")
    backup_location.add_option(ap)
    a = ap.parse_args()
    backup_location.use_option(a.backup_dir)
    if getattr(a, "reset_host_key", False):
        ssh_hostkeys.reset_host(a.host)

    # where tools/install_kernel6.py wrote it
    bk = backup_location.find(a.backup, backup_folder(), HERE.parent / "backups")
    for f in ("kernel.bin", "kernel2.bin", "root.bin"):
        if not (bk / f).is_file():
            raise SystemExit(f"Error: {bk / f} not found")
    if not a.hub_util.is_file():
        raise SystemExit(f"Error: {a.hub_util} not found")
    root = (bk / "root.bin").read_bytes()
    if root[:4] != b"hsqs":
        raise SystemExit(f"Error: {bk / 'root.bin'} is not a squashfs")
    datacache = datacache_image(bk, a.factory_fresh)

    hub = Hub(a.host, find_key(a.key))
    if "harmony" not in hub.run("uname -r"):
        raise SystemExit(f"Error: {a.host} does not run the 6.18 system")
    if stick_boot(hub.run("cat /proc/cmdline", check=False)):
        raise SystemExit("Error: this Hub runs a system from a USB stick, and the flash is read-only there. Nothing "
                         "was changed. Unplug the stick, restart the Hub, then run this tool again.")
    if not a.yes:
        print("The Hub writes the stock firmware and restarts; do not cut its power until it is back.")
        if input("Continue? [y/N] ").strip().lower() not in ("y", "yes"):
            raise SystemExit("Nothing changed.")

    kernels = (bk / "kernel.bin").read_bytes() + (bk / "kernel2.bin").read_bytes()
    ng = '"u-boot-ng"' in hub.run("cat /proc/mtd", check=False)
    if ng:
        print("U-Boot-NG (USB recovery) stays: the stock kernel goes behind it.")

    print("=== Stopping Harmony-NG services ===")
    # services off before copying images to RAM (/tmp) and before flash writes (CC2544 shares
    # the SPI bus with the flash)
    hub.run("touch /tmp/harmony_stop; for p in $(cat /tmp/harmony_supervisors.pid 2>/dev/null); do kill -9 $p; done; "
            "killall -15 hub_rf 2>/dev/null; sleep 1; killall -9 hub_rf hub_btstack hub_daemon 2>/dev/null; sleep 2; "
            "rm -rf /tmp/rb /data/rb && mkdir -p /tmp/rb; "
            "echo 3 > /proc/sys/vm/drop_caches 2>/dev/null || true")

    deleted: list[str] = []
    try:
        imgs = stage_images(hub, a.hub_util, kernels, root, datacache, deleted)
        hub.run(f"chmod 755 /tmp/rb/hub_util && /tmp/rb/hub_util restore --dry-run {imgs}")
    except BaseException:   # also a copy that times out (subprocess.TimeoutExpired)
        try:
            hub.run("rm -rf /tmp/rb /data/rb", check=False, timeout=60)
        except (OSError, subprocess.SubprocessError):
            pass
        print(abort_message(deleted), file=sys.stderr)
        raise
    alt_hubs = [Hub(ip, hub.key) for ip in hub_ips(hub)]

    print("=== Writing the stock system ===")
    # hub_util restore runs on in its own session: the SSH server dies once its root file system
    # is overwritten. Its pid (the shell writes its own, then becomes hub_util) and the boot id
    # let the wait ask the kernel whether it still runs, with shell builtins only.
    out = hub.run(f"setsid sh -c 'echo $$ > /tmp/rb/pid; exec /tmp/rb/hub_util restore {imgs}' > /tmp/rb/log 2>&1 < /dev/null & "
                  "sleep 5; echo \"pid=$(cat /tmp/rb/pid 2>/dev/null)\"; "
                  "echo \"boot=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)\"; cat /tmp/rb/log",
                  check=False, timeout=60)
    kv = keyvals(out)
    print("\n".join(ln for ln in out.splitlines() if not ln.startswith(("pid=", "boot="))))

    print("=== Waiting for the stock firmware ===")
    wait_restore(hub, kv.get("pid", ""), kv.get("boot", ""), alt_hubs=alt_hubs, ubootng=ng)


def hub_ips(hub) -> list[str]:
    """Other non-loopback IPv4 addresses on the Hub (e.g. Wi-Fi when connected over USB)."""
    # ip when there is one, else ifconfig (a "||" after the pipe would test awk, not ip)
    out = hub.run(
        "if command -v ip >/dev/null 2>&1; then "
        "ip -4 -o addr show scope global 2>/dev/null | awk '{sub(/\\/.*/, \"\", $4); print $4}'; "
        "else ifconfig 2>/dev/null | awk '/inet addr:/{sub(/addr:/, \"\", $2); print $2}'; fi",
        check=False,
    )
    ips: list[str] = []
    for ln in out.splitlines():
        ip = ln.strip()
        if ip and ip != "127.0.0.1" and ip != getattr(hub, "host", "") and ip not in ips:
            ips.append(ip)
    return ips


def keyvals(out: str) -> dict:
    """key=value lines of a command's output"""
    return dict(ln.split("=", 1) for ln in out.splitlines() if "=" in ln and ln.split("=", 1)[0].isidentifier())


def poll_cmd(pid: str, boot: str, log: str = "/tmp/rb/log") -> str:
    """Whether hub_util restore still runs and what its log says, read with shell builtins only
    (read, [, case, echo, $((...))): while the root partition is rewritten, nothing may be
    loadable from it. The boot id keeps a pid of another boot from counting. Without a pid: ps,
    as before. "nolog=1" when the log is gone (the Hub restarted)."""
    if pid.isdigit():
        same_boot = f'b=""; read b < /proc/sys/kernel/random/boot_id 2>/dev/null; [ "$b" = "{boot}" ] && ' if boot else ""
        alive = f"if {same_boot}[ -d /proc/{pid} ]; then echo state=run; else echo state=gone; fi"
    else:
        alive = ("if [ \"$(ps | grep -c '[r]b/hub_util restore')\" != 0 ]; then echo state=run; "
                 "else echo state=gone; fi")
    # hub_util restore goes on after a failed part (hub_util.c) and still ends "written": its
    # error line ("restore: kernels: ...", "restore: root: ...", "restore: data + cache: ...")
    # is kept as err=
    logread = (f'if [ -f {log} ]; then w=0; l=""; e=""; while IFS= read -r x; do l="$x"; '
               f'case "$x" in "restore: writing"*) w=$((w + 1));; '
               '"restore: kernels:"*|"restore: root:"*|"restore: data + cache:"*) e="$x";; esac; '
               f'done < {log}; echo "wrote=$w"; echo "last=$l"; echo "err=$e"; else echo nolog=1; fi')
    return f'{alive}; echo "rel=$(uname -r 2>/dev/null)"; {logread}'


def restore_state(out: str) -> tuple[str, str]:
    """From poll_cmd's output: ("done", kernel) on the stock kernel, ("restarting", last log
    line) when hub_util restore wrote everything and restarts the Hub (whether or not it is
    still there), ("writing", last line) while it runs, ("stopped", last line) when it ended
    during the write on the 6.18 system or a part failed (then the error line), ("not_started",
    last line) when it wrote nothing,
    ("no_log", "") when the Hub runs the 6.18 system without the log (it restarted), ("", "")
    without an answer."""
    kv = keyvals(out)
    rel, last = kv.get("rel", "").strip(), kv.get("last", "").strip()
    if rel.startswith("2.6.31"):
        return "done", rel
    if "state" not in kv:
        return "", ""
    if kv.get("err", "").strip():
        # a part failed: the flash is incomplete whatever the last line says
        return ("writing" if kv["state"] == "run" and not last.startswith("restore: written") else "stopped",
                kv["err"].strip())
    if last.startswith("restore: written"):
        return "restarting", last
    if kv["state"] == "run":
        return "writing", last
    if "nolog" in kv:
        return "no_log", ""
    if kv.get("wrote", "").strip() not in ("", "0"):
        return "stopped", last
    return "not_started", last


def wait_restore(hub, pid: str, boot: str, sleep=time.sleep, now=time.time, alt_hubs: list | None = None,
                 ubootng: bool = False) -> None:
    # The 6.18 system answers until the write ends: 16 MB of NOR take about 15 minutes (test Hub,
    # 2026-11-28).
    sleep(60)
    end = now() + 600
    state = ""
    while now() < end:
        target = hub if hub.reachable() else next((h for h in (alt_hubs or ()) if h.reachable()), None)
        if target is None:
            state = ""   # an earlier "restarting" no longer holds: the Hub may be booting
        else:
            try:
                out = target.run(poll_cmd(pid, boot), check=False, timeout=60)
            except subprocess.TimeoutExpired:
                state = ""
                continue   # the restart cut the session: ask again
            state, info = restore_state(out)
            if state == "done":
                where = f" (at {target.host})" if target is not hub else ""
                print(f"Done: the Hub runs the stock kernel {info}{where}.")
                return
            if state == "writing":
                print(f"  still writing: {info}")
                end = now() + 600
            elif state == "restarting":
                print(f"  written, the Hub restarts: {info}")   # no new limit: the restart must come
            elif state == "stopped":
                fallback = ("else hold Pair while you plug the Hub in: U-Boot-NG starts fastboot (amber), and "
                            "the installer app repairs it over USB" if ubootng else
                            "else the serial console, docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md")
                raise SystemExit(f"Error: hub_util restore failed or ended during the write ({info}): the flash is "
                                 "incomplete. Do not restart or unplug the Hub: run this tool again now, while the "
                                 f"6.18 system still answers ({fallback}).")
            elif state == "not_started":
                raise SystemExit("Error: the Hub still runs the 6.18 system: the restore did not happen "
                                 f"({info or 'no log'}). See /tmp/rb/log or run it by hand.")
            elif state == "no_log" and stick_boot(target.run("cat /proc/cmdline", check=False)):
                # U-Boot-NG boots a stick's default system first; hub_util restarts the Hub only
                # after the write
                raise SystemExit("The stock firmware is written, but the Hub restarted on its USB stick system: "
                                 "U-Boot-NG boots the stick's default system first. Unplug the stick, then unplug the "
                                 "Hub and plug it in again: it starts the stock firmware. (Was the Hub's power cut "
                                 "during the write? Then the flash is incomplete: hold Pair while you plug the Hub "
                                 "in, and the installer app repairs it over USB.)")
            elif state == "no_log":
                raise SystemExit("Error: the Hub restarted and runs the 6.18 system; the restore's log is gone, so "
                                 "it did not finish. Run this tool again.")
        sleep(10)
    if state == "restarting":
        raise SystemExit("Error: the stock firmware is written, but the Hub did not restart: unplug it and plug "
                         "it in again.")
    tried = ", ".join(h.host for h in [hub, *(alt_hubs or ())] if getattr(h, "host", ""))
    tried = f" (tried {tried})" if tried else ""
    print(f"The Hub does not answer over SSH{tried}: the write may still be running (do not cut the "
          "power), or the stock firmware of the backup does not run SSH on this network. ssh also refuses an "
          "address where the stock firmware shows another host key than the 6.18 system did: try "
          "ssh root@<address>. Check its light; the serial console shows the boot.")


if __name__ == "__main__":
    main()
