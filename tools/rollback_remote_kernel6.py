#!/usr/bin/env python3
"""Put a Harmony screen remote on the Linux 6.18 system back on its stock kernel, over SSH (USB network;
Windows, macOS, Linux: Python 3 and OpenSSH).

    python tools/rollback_remote_kernel6.py [remote-ip] [--backup DIR | --kernel2] [--runtime BUNDLE]
                                            [--remove-files] [--yes]

The 6.18 system changed only the "kernel" UBI volume and /kernel6 in the data volume, so this
writes the stock kernel back to "kernel" and restarts. A remote whose Harmony-NG programs are a
`v4-time64` build (/data/platform; 64-bit time, which the stock 2.6.37 kernel cannot run) first gets
the programs of a v4 release back (remote_ui, remote_sync, busybox: they run on both kernels), so
it keeps Harmony-NG and SSH on the stock kernel.

  (default)        the stock kernel the installer kept on the remote (kernel6/stock.uImage, the
                   one that ran before the switch)
  --backup DIR     the stock kernel from the backup tools/install_remote_kernel6.py made at the
                   switch (DIR/ubi0_N-kernel.img)
  --kernel2        the remote's own "kernel2" volume copied to "kernel"; only when it is the
                   release the stock root file system has modules for (kernel6/stock.release):
                   on 4.15.330 kernel2 is an older build, which would start with no modules, so
                   no USB network and no SSH
  --runtime BUNDLE the v4 programs from this v4 remote release bundle (harmony-remote-v4.x.y.tar.gz,
                   or its unpacked folder); default: the v4 bundle kept in the GitHub release
                   "stock-remote" (the last v4 release's, 4.0.0 beta3: from the final 4.0.0 the
                   releases are v4-time64), checked against that release's sha256sums.txt
  --remove-files   once the stock system is back: /kernel6 removed from the data volume

A remote that already runs stock, from "kernel2" after a 6.18 write to "kernel" was cut, is accepted
too: then only "kernel" is written back (its content is not a stock kernel).

Under U-Boot-NG ("kernel" holds U-Boot-NG, the 6.18 kernel is in "linux": install_remote_kernel6.py
--uboot-ng) U-Boot-NG stays, and with it USB recovery: the stock kernel replaces the 6.18 kernel in
"linux", which U-Boot-NG then starts, and the stock system gets its cache back (kernel6/layout.sh
back: the cache volume as large as the free space allows, and empty). A remote that runs stock
under U-Boot-NG already is refused, as one that runs its stock kernel from "kernel".
"""

from __future__ import annotations

import argparse
import hashlib
import io
import pathlib
import re
import sys
import tarfile
import tempfile
import time
import urllib.request

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import ssh_hostkeys  # noqa: E402
import backup_location  # noqa: E402
from install_kernel6 import find_key  # noqa: E402
from install_remote_kernel6 import (CURRENT, DEFAULT_HOST, MKNODS_CMD, STOCK, UNMKNODS_CMD,  # noqa: E402
                                    VOLUMES_CMD, Remote, backup_folder, detect_mode, parse_volumes,
                                    uimage_name)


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


# The remote programs built per platform (remote/deploy_remote.py DEPLOY_FILES; dropbear, scp and
# /data/mknod are the same static builds on both). Those of a v4-time64 build need the 64-bit time
# system calls the stock kernel lacks: init.sh then keeps the stock UI, and /data/busybox fails.
RUNTIME_FILES = ("remote_ui", "remote_sync", "busybox")
RELEASES = "https://github.com/Harmony-NG/harmony-ng/releases/download"
# The release that keeps the remote bundle of the last v4 release (4.0.0 beta3): the releases from
# the final 4.0.0 on are v4-time64, and a final under the same tag replaces the beta's files. Its
# sha256sums.txt lists the one bundle (harmony-remote-v4.x.y.tar.gz), so a newer v4 bundle needs
# no change here.
STOCK_REMOTE_TAG = "stock-remote"


def runtime_files(bundle: pathlib.Path | bytes, where: str) -> dict[str, bytes]:
    """RUNTIME_FILES from bin/ of a v4 remote release bundle (a .tar.gz, its bytes, or its folder).
    Refused when its bin/platform names another platform; bundles from before v4-time64 have none."""
    if isinstance(bundle, pathlib.Path) and bundle.is_dir():
        files = {p.name: p.read_bytes() for p in (bundle / "bin").glob("*") if p.is_file()}
    else:
        try:
            with tarfile.open(fileobj=io.BytesIO(bundle)) if isinstance(bundle, bytes) else tarfile.open(bundle) as tar:
                files = {m.name.split("/")[-1]: tar.extractfile(m).read() for m in tar.getmembers()
                         if m.isfile() and re.fullmatch(r"(\./)?bin/[^/]+", m.name)}
        except (OSError, tarfile.TarError) as e:
            raise SystemExit(f"Error: {where} is no remote release bundle ({e}). Nothing was changed.")
    platform = files.get("platform", b"v4").decode(errors="replace").strip()
    if platform != "v4":
        raise SystemExit(f"Error: {where} is a {platform} build, which the stock kernel cannot run: use a v4 "
                         "remote release bundle. Nothing was changed.")
    for name in RUNTIME_FILES:
        if not files.get(name, b"").startswith(b"\x7fELF"):
            raise SystemExit(f"Error: {where} has no bin/{name}. Nothing was changed.")
    return {name: files[name] for name in RUNTIME_FILES}


def download(url: str) -> bytes:
    from harmony_firmware import urlopen_verified
    try:
        resp, _ = urlopen_verified(urllib.request.Request(url), 120)
        with resp:
            return resp.read()
    except OSError as e:
        raise SystemExit(f"Error: downloading {url}: {e}. Use --runtime BUNDLE. Nothing was changed.")


def newest_v4_bundle() -> tuple[bytes, str]:
    """The v4 remote bundle kept in the release STOCK_REMOTE_TAG: the one its sha256sums.txt lists,
    checked against it (runtime_files then refuses a bundle of another platform)."""
    base = f"{RELEASES}/{STOCK_REMOTE_TAG}"
    sums = download(f"{base}/sha256sums.txt").decode(errors="replace").split("\n")
    found = [m for m in (re.fullmatch(r"([0-9a-f]{64})  (harmony-remote-v4\.\d+\.\d+\.tar\.gz)", ln.strip())
                         for ln in sums) if m]
    if len(found) != 1:
        raise SystemExit(f"Error: the release {STOCK_REMOTE_TAG} lists {len(found)} v4 remote bundles, not one: use "
                         "--runtime BUNDLE (harmony-remote-v4.x.y.tar.gz of a v4 release). Nothing was changed.")
    digest, name = found[0].groups()
    print(f"  downloading {name} (v4 programs for the stock kernel)")
    data = download(f"{base}/{name}")
    if hashlib.sha256(data).hexdigest() != digest:
        raise SystemExit(f"Error: {name} does not match the release's sha256sums.txt. Nothing was changed.")
    return data, name


def install_runtime(r: Remote, files: dict[str, bytes]) -> None:
    """The v4 programs into /data (each through a .tmp copy that push checked, made executable,
    then renamed: push writes with cat, and init.sh starts no remote_ui that is not executable),
    then /data/platform: init.sh starts them on the stock kernel. They run on 6.18 too. The
    previous remote_ui (remote_ui.bak, kept by an RF update) goes, and so does the static fallback
    (remote_ui.static, kept when a shared-library build was installed): on a v4-time64 remote
    they are v4-time64 builds, which init.sh and remote_watchdog.sh would start after failed starts
    on the stock kernel, where they cannot run."""
    for name, data in files.items():
        r.push(data, f"/data/{name}.tmp")
        r.run(f"chmod 755 '/data/{name}.tmp' && mv -f '/data/{name}.tmp' '/data/{name}'")
    r.run("rm -f '/data/remote_ui.bak' '/data/remote_ui.static'; true")
    r.run("printf 'v4\\n' > /data/platform")
    print("  v4 programs installed (" + ", ".join(files) + ")")


def restore_stock_layout(r: Remote, k6: str, bb: str, stock: bool, ng: bool = False) -> None:
    """After the stock kernel is back: the volumes that go with it (layout.sh back). Under U-Boot-NG
    the stock system's cache back, U-Boot-NG and "linux" stay; else the stock volumes again. Only
    warns when it fails: the stock system starts either way, with less cache."""
    print("=== The stock system's cache back (U-Boot-NG and \"linux\" stay) ===" if ng else
          "=== The stock volumes again (cache back, \"linux\" removed) ===")
    if stock:
        r.run(MKNODS_CMD, check=False)   # /dev/ubi0 for ubimkvol and ubirmvol
    else:
        # "root" back to its stock size (layout.sh growroot, in back) only while nothing has it open:
        # remote_ui (the stock assets from it) stops first; the remote restarts right after
        r.run("killall -9 remote_watchdog.sh elite_watchdog.sh codex_watchdog.sh remote_ui 2>/dev/null; "
              "umount /opt/luadraws/appscommon/asset /mnt/stock_root 2>/dev/null; true", check=False)
    try:
        out = r.run(f"[ -f {k6}/layout.sh ] && LAYOUT_BB='{bb}' sh {k6}/layout.sh back 2>&1; echo \"rc=$?\"",
                    check=False)
    finally:
        if stock:
            r.run(UNMKNODS_CMD, check=False)
    for ln in out.splitlines():
        if ln.startswith("layout: "):
            print(f"  {ln.removeprefix('layout: ')}")
    if "rc=0" not in out:
        print(f"  [!] the stock volumes were not restored ({out.strip()}): the stock system starts anyway. Run "
              f"this tool's step again later: LAYOUT_BB='{bb}' sh {k6}/layout.sh back")


def main() -> None:
    ap = argparse.ArgumentParser(description="Put a Harmony screen remote on the 6.18 system back on its stock kernel")
    ap.add_argument("host", nargs="?", default=DEFAULT_HOST, help=f"remote IP (default {DEFAULT_HOST}, USB)")
    src = ap.add_mutually_exclusive_group()
    src.add_argument("--backup", type=pathlib.Path, help="backup folder of tools/install_remote_kernel6.py")
    src.add_argument("--kernel2", action="store_true", help="copy the remote's own stock kernel2 to kernel")
    ap.add_argument("--runtime", type=pathlib.Path,
                    help="v4 remote release bundle (.tar.gz or folder) for a remote on v4-time64 programs")
    ap.add_argument("--remove-files", action="store_true", help="remove /kernel6 once the stock system is back")
    ap.add_argument("--key", "-k", help="SSH private key for root (default: SSH_KEY, ~/.ssh/harmony_owner_*)")
    ap.add_argument("--yes", "-y", action="store_true", help="do not ask")
    ssh_hostkeys.add_reset_option(ap, "the remote", DEFAULT_HOST)
    backup_location.add_option(ap)
    a = ap.parse_args()
    backup_location.use_option(a.backup_dir)
    if a.backup:   # where tools/install_remote_kernel6.py wrote it
        a.backup = backup_location.find(a.backup, backup_folder(), HERE.parent / "backups")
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
    runtime = None
    if r.run("cat /data/platform 2>/dev/null; true").strip() == "v4-time64":
        runtime = runtime_files(a.runtime, str(a.runtime)) if a.runtime else runtime_files(*newest_v4_bundle())
    if stock:
        r.run(MKNODS_CMD, check=False)
    try:
        # under U-Boot-NG the stock kernel goes to "linux", which U-Boot-NG starts: it stays in "kernel"
        ng = "linux" in vols and r.run(
            f"{bb}dd if={vols['kernel'][0]} bs=64 count=1 2>/dev/null | {bb}dd bs=1 skip=32 count=9 2>/dev/null; true",
            check=False).strip() == "U-Boot-NG"
        target = "linux" if ng else "kernel"
        if ng:
            print("  U-Boot-NG starts this remote: it stays, the stock kernel goes to \"linux\"")
        with tempfile.TemporaryDirectory() as tmp:
            if stock:
                local = pathlib.Path(tmp) / "kernel.img"
                try:
                    r.pull(vols[target][0], local)
                    cut = not is_stock_kernel(local.read_bytes())
                except SystemExit:
                    cut = True   # unreadable: an update that was cut leaves the volume so
                if not cut:
                    raise SystemExit("Error: the remote runs the stock kernel already. Nothing was changed.")
                print(f"  the remote runs stock from \"kernel2\"; \"{target}\" holds no stock kernel: writing it back")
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

        if runtime:
            # first: on stock (a cut write) {bb} is /data/busybox, which a v4-time64 build of it fails
            install_runtime(r, runtime)
            if stock:
                # the nodes again with the v4 BusyBox: MKNODS_CMD ran /data/busybox mknod before,
                # the v4-time64 build, which may not run on 2.6.37 (it makes only nodes still
                # missing and lists them for UNMKNODS_CMD)
                r.run(MKNODS_CMD, check=False)
        dev = vols[target][0]
        r.push(img, "/tmp/stock.uImage")
        out = r.run(f"{bb}ubiupdatevol {dev} /tmp/stock.uImage 2>&1; echo \"rc=$?\"", check=False)
        back = r.run(f"{bb}dd if={dev} bs={len(img)} count=1 2>/dev/null | {bb}md5sum", check=False).split()[:1]
        r.run("rm -f /tmp/stock.uImage; true", check=False)
    finally:   # every exit, also the refusals: the nodes are in the data volume's /dev
        if stock:
            r.run(UNMKNODS_CMD, check=False)
    if "rc=0" not in out or back != [hashlib.md5(img).hexdigest()]:
        if ng:
            raise SystemExit(f"Error: the kernel write to \"linux\" failed ({out.strip()}). Run this again now. If "
                             "the remote restarts first, U-Boot-NG starts USB recovery (the fastboot band): repair "
                             "it with the installer app.")
        raise SystemExit(f"Error: the kernel write failed ({out.strip()}). Run this again now (a restart boots "
                         "\"kernel2\" when \"kernel\" is cut; the serial console's U-Boot can boot it too: "
                         "ubi read c0700000 kernel2; bootm).")
    if "linux" in vols:
        restore_stock_layout(r, K6, bb, stock, ng)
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
