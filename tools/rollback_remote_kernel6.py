#!/usr/bin/env python3
"""Put a Harmony screen remote on the Linux 6.18 system back on its stock kernel, over SSH (USB network;
Windows, macOS, Linux: Python 3 and OpenSSH).

    python tools/rollback_remote_kernel6.py [remote-ip] [--backup DIR | --kernel2] [--remove-files] [--yes]

The 6.18 system changed only the "kernel" UBI volume and /kernel6 in the data volume, so this
writes the stock kernel back to "kernel" and restarts: `init.sh` / `rcS.local` skips any `v4-time64`
`/data/remote_ui` on the stock kernel and restores the stock UI (`hal`, `luaworks`, `luadraws`).

  (default)        the stock kernel the installer kept on the remote (kernel6/stock.uImage, the
                   one that ran before the switch)
  --backup DIR     the stock kernel from the backup tools/install_remote_kernel6.py made at the
                   switch (DIR/ubi0_N-kernel.img)
  --kernel2        the remote's own "kernel2" volume copied to "kernel"; only when it is the
                   release the stock root file system has modules for (kernel6/stock.release):
                   on 4.15.330 kernel2 is an older build, which would start with no modules, so
                   no USB network and no SSH
  --remove-files   once the stock system is back: /kernel6 removed from the data volume

A remote that already runs stock, from "kernel2" after a 6.18 write to "kernel" was cut, is accepted
too: then only "kernel" is written back (its content is not a stock kernel).
"""

from __future__ import annotations

import argparse
import hashlib
import pathlib
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import ssh_hostkeys  # noqa: E402
from install_kernel6 import find_key  # noqa: E402
from install_remote_kernel6 import (CURRENT, DEFAULT_HOST, MKNODS_CMD, STOCK, UNMKNODS_CMD,  # noqa: E402
                                    VOLUMES_CMD, Remote, detect_mode, parse_volumes, uimage_name)


def stock_image(img: bytes, where: str) -> bytes:
    """The uImage in img (a volume copy, padded to the volume size), checked to be a stock kernel."""
    name = uimage_name(img)
    if not name.startswith("Linux-2.6.37"):
        raise SystemExit(f"Error: {where} holds {name}, not a stock 2.6.37 kernel")
    return img[:int.from_bytes(img[12:16], "big") + 64]


def is_stock_kernel(img: bytes) -> bool:
    """img (a volume copy) holds a whole stock 2.6.37 uImage."""
    try:
        return uimage_name(img).startswith("Linux-2.6.37")
    except SystemExit:
        return False


def check_release(img: bytes, release: str, where: str) -> None:
    """A stock kernel of another release than the stock root's modules boots without them."""
    if release and not uimage_name(img).endswith(release):
        raise SystemExit(f"Error: {where} holds {uimage_name(img)}, but the stock root file system has modules for "
                         f"{release} only (no USB network or SSH with it). Nothing was changed.")


def backup_kernel(bk: pathlib.Path) -> bytes:
    found = sorted(bk.glob("ubi0_*-kernel.img"))
    if len(found) != 1:
        raise SystemExit(f"Error: {bk} has no ubi0_N-kernel.img (a backup of tools/install_remote_kernel6.py)")
    return stock_image(found[0].read_bytes(), str(found[0]))


def main() -> None:
    ap = argparse.ArgumentParser(description="Put a Harmony screen remote on the 6.18 system back on its stock kernel")
    ap.add_argument("host", nargs="?", default=DEFAULT_HOST, help=f"remote IP (default {DEFAULT_HOST}, USB)")
    src = ap.add_mutually_exclusive_group()
    src.add_argument("--backup", type=pathlib.Path, help="backup folder of tools/install_remote_kernel6.py")
    src.add_argument("--kernel2", action="store_true", help="copy the remote's own stock kernel2 to kernel")
    ap.add_argument("--remove-files", action="store_true", help="remove /kernel6 once the stock system is back")
    ap.add_argument("--key", "-k", help="SSH private key for root (default: SSH_KEY, ~/.ssh/harmony_owner_*)")
    ap.add_argument("--yes", "-y", action="store_true", help="do not ask")
    ssh_hostkeys.add_reset_option(ap, "the remote")
    a = ap.parse_args()
    ssh_hostkeys.require_known_hosts()
    if getattr(a, "reset_host_key", False):
        ssh_hostkeys.reset_host(a.host)

    r = Remote(a.host, find_key(a.key))
    img = backup_kernel(a.backup) if a.backup else None
    if not r.reachable():
        raise SystemExit(f"Error: no SSH login as root on {a.host}")
    stock = detect_mode(r.run("uname -r")) == STOCK
    # on stock: the data volume's top is the union root's writable layer, and the stock BusyBox
    # lacks ubiupdatevol (Harmony-NG's /data/busybox has it)
    K6, bb = ("/kernel6", "/data/busybox ") if stock else ("/mnt/data/kernel6", "")
    vols = parse_volumes(r.run(VOLUMES_CMD))
    if "kernel" not in vols or (a.kernel2 and "kernel2" not in vols):
        raise SystemExit("Error: the remote lacks the \"kernel\" or \"kernel2\" volume. Nothing was changed.")
    release = r.run(f"cat {K6}/stock.release 2>/dev/null; true").strip()
    if stock:
        r.run(MKNODS_CMD, check=False)
    try:
        with tempfile.TemporaryDirectory() as tmp:
            if stock:
                local = pathlib.Path(tmp) / "kernel.img"
                try:
                    r.pull(vols["kernel"][0], local)
                    cut = not is_stock_kernel(local.read_bytes())
                except SystemExit:
                    cut = True   # unreadable: an update that was cut leaves the volume so
                if not cut:
                    raise SystemExit("Error: the remote runs the stock kernel already. Nothing was changed.")
                print("  the remote runs stock from \"kernel2\"; \"kernel\" holds no stock kernel: writing it back")
            if img is None:
                local = pathlib.Path(tmp) / "stock.img"
                if a.kernel2:
                    if not release:
                        raise SystemExit("Error: the remote has no kernel6/stock.release, so kernel2 cannot be checked; "
                                         "use --backup DIR. Nothing was changed.")
                    r.pull(vols["kernel2"][0], local)
                    img = stock_image(local.read_bytes(), "kernel2")
                else:
                    if r.run(f"[ -s {K6}/stock.uImage ] && echo yes; true").strip() != "yes":
                        raise SystemExit("Error: the remote has no kernel6/stock.uImage (installed by an older version of "
                                         "tools/install_remote_kernel6.py): use --backup DIR. Nothing was changed.")
                    r.pull(f"{K6}/stock.uImage", local)
                    img = stock_image(local.read_bytes(), "kernel6/stock.uImage")
                    want = r.run(f"cat {K6}/stock.uImage.md5").strip()
                    if hashlib.md5(img).hexdigest() != want:
                        raise SystemExit("Error: kernel6/stock.uImage differs from its checksum. Nothing was changed.")
        check_release(img, release, "kernel2" if a.kernel2 else str(a.backup or "kernel6/stock.uImage"))
        print(f"=== {a.host}: back to the stock kernel {uimage_name(img)} ===")
        if not a.yes and input("The remote restarts on the stock system. Continue? [y/N] ").strip().lower() not in ("y", "yes"):
            raise SystemExit("Nothing changed.")

        dev = vols["kernel"][0]
        r.push(img, "/tmp/stock.uImage")
        out = r.run(f"{bb}ubiupdatevol {dev} /tmp/stock.uImage 2>&1; echo \"rc=$?\"", check=False)
        back = r.run(f"{bb}dd if={dev} bs={len(img)} count=1 2>/dev/null | {bb}md5sum", check=False).split()[:1]
        r.run("rm -f /tmp/stock.uImage; true", check=False)
    finally:   # every exit, also the refusals: the nodes are in the data volume's /dev
        if stock:
            r.run(UNMKNODS_CMD, check=False)
    if "rc=0" not in out or back != [hashlib.md5(img).hexdigest()]:
        raise SystemExit(f"Error: the kernel write failed ({out.strip()}). Run this again now (a restart boots "
                         "\"kernel2\" when \"kernel\" is cut; the serial console's U-Boot can boot it too: "
                         "ubi read c0700000 kernel2; bootm).")
    print("=== Restarting ===")
    r.run(f"{bb}sync; ({bb}setsid {bb}sh -c 'sleep 2; {bb}reboot' >/dev/null 2>&1 </dev/null &)", check=False,
          timeout=30)
    time.sleep(20)
    end = time.time() + 300
    while time.time() < end:
        if r.reachable():
            if detect_mode(r.run("uname -r")) != STOCK:
                raise SystemExit("Error: the remote is back, but not on the stock kernel")
            if a.remove_files:
                r.run("rm -rf /kernel6")   # the data volume's top is the stock union's writable layer
                print("  /kernel6 removed")
            print("Done: the remote runs its stock kernel.")
            return
        time.sleep(5)
    raise SystemExit("Error: the remote did not come back within 5 minutes (the stock system has no SSH without "
                     "Harmony-NG: check its screen).")


if __name__ == "__main__":
    main()
