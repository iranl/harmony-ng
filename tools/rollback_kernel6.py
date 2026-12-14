#!/usr/bin/env python3
"""Put a Hub on the Linux 6.18 system back on the stock firmware, over SSH, from the backup
tools/install_kernel6.py made at the switch (Windows, macOS, Linux; Python 3 and OpenSSH).

    python tools/rollback_kernel6.py <hub-ip> <backup-dir> [--key KEY] [--factory-fresh] [--yes]

The backup's kernel + kernel2, root, data and cache partitions are written back byte for byte:
the Hub is as it was at the switch (stock firmware, the Harmony-NG and settings of that day;
what changed since is lost). The images go to the Hub's RAM (/tmp) first; the static rescue
hub_util (TOOLCHAIN_VER=2017.05 LINK=static sh build/compile_all.sh util) checks them, makes every flash file system
read-only, writes them and restarts the Hub (hub_util restore). Do not cut the power until the
Hub is back on the stock firmware: a cut write leaves a Hub that needs the serial console.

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
from install_kernel6 import Hub, backup_folder, find_key  # noqa: E402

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
    if not a.yes:
        print("The Hub writes the stock firmware and restarts; do not cut its power until it is back.")
        if input("Continue? [y/N] ").strip().lower() not in ("y", "yes"):
            raise SystemExit("Nothing changed.")

    print("=== Copying the stock images to the Hub's RAM ===")
    hub.run("rm -rf /tmp/rb && mkdir -p /tmp/rb")
    hub.push(a.hub_util, "/tmp/rb/hub_util")
    hub.push((bk / "kernel.bin").read_bytes() + (bk / "kernel2.bin").read_bytes(), "/tmp/rb/kernels.bin")
    hub.push(root, "/tmp/rb/root.bin")
    hub.push(datacache, "/tmp/rb/datacache.bin")
    imgs = "/tmp/rb/kernels.bin /tmp/rb/root.bin /tmp/rb/datacache.bin"
    hub.run(f"chmod 755 /tmp/rb/hub_util && /tmp/rb/hub_util restore --dry-run {imgs}")

    print("=== Writing the stock system ===")
    # services off (the CC2544 shares the SPI bus with the flash); hub_util restore runs on in
    # its own session: the SSH server dies once its root file system is overwritten. Its pid (the
    # shell writes its own, then becomes hub_util) and the boot id let the wait ask the kernel
    # whether it still runs, with shell builtins only.
    out = hub.run("touch /tmp/harmony_stop; for p in $(cat /tmp/harmony_supervisors.pid 2>/dev/null); do kill -9 $p; done; "
                  "killall -15 hub_rf 2>/dev/null; sleep 1; killall -9 hub_rf hub_btstack hub_daemon 2>/dev/null; sleep 2; "
                  f"setsid sh -c 'echo $$ > /tmp/rb/pid; exec /tmp/rb/hub_util restore {imgs}' > /tmp/rb/log 2>&1 < /dev/null & "
                  "sleep 5; echo \"pid=$(cat /tmp/rb/pid 2>/dev/null)\"; "
                  "echo \"boot=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)\"; cat /tmp/rb/log",
                  check=False, timeout=60)
    kv = keyvals(out)
    print("\n".join(ln for ln in out.splitlines() if not ln.startswith(("pid=", "boot="))))

    print("=== Waiting for the stock firmware ===")
    wait_restore(hub, kv.get("pid", ""), kv.get("boot", ""))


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


def wait_restore(hub, pid: str, boot: str, sleep=time.sleep, now=time.time) -> None:
    # The 6.18 system answers until the write ends: 16 MB of NOR take about 15 minutes (test Hub,
    # 2026-11-28).
    sleep(60)
    end = now() + 600
    state = ""
    while now() < end:
        if not hub.reachable():
            state = ""   # an earlier "restarting" no longer holds: the Hub may be booting
        else:
            try:
                out = hub.run(poll_cmd(pid, boot), check=False, timeout=60)
            except subprocess.TimeoutExpired:
                state = ""
                continue   # the restart cut the session: ask again
            state, info = restore_state(out)
            if state == "done":
                print(f"Done: the Hub runs the stock kernel {info}.")
                return
            if state == "writing":
                print(f"  still writing: {info}")
                end = now() + 600
            elif state == "restarting":
                print(f"  written, the Hub restarts: {info}")   # no new limit: the restart must come
            elif state == "stopped":
                raise SystemExit(f"Error: hub_util restore failed or ended during the write ({info}): the flash is "
                                 "incomplete. Do not restart or unplug the Hub: run this tool again now, while the "
                                 "6.18 system still answers (else the serial console, "
                                 "docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md).")
            elif state == "not_started":
                raise SystemExit("Error: the Hub still runs the 6.18 system: the restore did not happen "
                                 f"({info or 'no log'}). See /tmp/rb/log or run it by hand.")
            elif state == "no_log":
                raise SystemExit("Error: the Hub restarted and runs the 6.18 system; the restore's log is gone, so "
                                 "it did not finish. Run this tool again.")
        sleep(10)
    if state == "restarting":
        raise SystemExit("Error: the stock firmware is written, but the Hub did not restart: unplug it and plug "
                         "it in again.")
    print("The Hub does not answer over SSH: the write may still be running (do not cut the power), or the "
          "stock firmware of the backup does not run SSH on this network. Check its light; the serial "
          "console shows the boot.")


if __name__ == "__main__":
    main()
