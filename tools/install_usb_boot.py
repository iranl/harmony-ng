#!/usr/bin/env python3
"""Put a Linux 6.18 Hub system on a USB stick that U-Boot-NG boots (boot from USB).

The stick (on an OTG Y cable or a powered hub that also powers the Hub) then holds the whole
system: kernel, root file system, data and cache. U-Boot-NG tries it on the first boot after a
healthy one; without the stick, or after a stick system that did not come up, the flash boots
as before. The flash is never written by a stick system (U-Boot-NG passes it read-only).
Several systems fit on one stick: --default picks the one that boots.

    python tools/install_usb_boot.py 192.168.1.20 --format /dev/sda --copy-data
    python tools/install_usb_boot.py 192.168.1.20 --system test --default
    python tools/install_usb_boot.py 192.168.1.20 --update       # a new build, the data kept
    python tools/install_usb_boot.py 192.168.1.20 --list
    python tools/install_usb_boot.py 192.168.1.20 --use test     # boot another system on the stick

Run it on the Hub's flash system (or on a stick system, for another system than the running one).
It needs U-Boot-NG on the Hub (tools/install_kernel6.py --uboot-ng) and, on a flash boot, the
usb-storage kernel module package (the Hub fetches it; tools/install_kernel6.py installs it). The
images: harmony-hub-usb.uImage and harmony-hub-rootfs.sqfs of one build (build/build_kernel6.sh
with BUSYBOX, then build/build_rootfs6.sh), or kernel6/ of a release bundle.

A system that is on the stick already is not installed again (that would erase its data):
--update puts a new build on it and keeps its data, --replace starts it anew.
"""
from __future__ import annotations

import argparse
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import install_kernel6 as ik  # noqa: E402

REPO = pathlib.Path(__file__).resolve().parent.parent
REMOTE_SCRIPT = "/tmp/usb_boot.sh"
# usb_boot.sh's rule (name_ok): 1 to 32 letters, digits, . _ -, not starting with a dot
NAME = re.compile(r"[A-Za-z0-9_-][A-Za-z0-9._-]{0,31}")


def default_files() -> pathlib.Path:
    """build/output/kernel6 of a checkout, or kernel6/ of a release bundle"""
    return next((p for p in (REPO / "build" / "output" / "kernel6", REPO / "kernel6") if p.is_dir()),
                REPO / "build" / "output" / "kernel6")


def script_path(files: pathlib.Path) -> pathlib.Path:
    """usb_boot.sh: a checkout's build/kernel6, else beside the images (a release bundle's kernel6/)"""
    src = REPO / "build" / "kernel6" / "usb_boot.sh"
    return src if src.is_file() else files / "usb_boot.sh"


def system_name(value: str) -> str:
    if not NAME.fullmatch(value):
        raise argparse.ArgumentTypeError(f"bad system name {value!r} (1 to 32 letters, digits, . _ -; "
                                         "not starting with .)")
    return value


def usb_boot(hub, args: str, timeout: int = 900) -> str:
    """usb_boot.sh on the Hub (this repository's copy: the Hub's root file system may predate it)"""
    out = hub.run(f"sh {REMOTE_SCRIPT} {args} 2>&1; echo rc=$?", check=False, timeout=timeout)
    text, _, rc = out.rstrip().rpartition("rc=")
    print(text.rstrip())
    if rc.strip() != "0":
        raise SystemExit(f"Error: usb_boot.sh {args.split()[0]} failed")
    return text


def main(argv: list[str] | None = None) -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("host", help="Hub IP or host name")
    ap.add_argument("--key", "-k", help="SSH private key for root (default: SSH_KEY, ~/.ssh/harmony_owner_*)")
    ap.add_argument("--files", type=pathlib.Path, default=None,
                    help="folder with harmony-hub-usb.uImage and harmony-hub-rootfs.sqfs "
                         "(default: build/output/kernel6, or kernel6/ of a release bundle)")
    ap.add_argument("--system", default="main", type=system_name,
                    help="the system's name on the stick (default main)")
    ap.add_argument("--format", metavar="DEV", help="erase the stick first (/dev/sdX on the Hub)")
    ap.add_argument("--copy-data", action="store_true",
                    help="start the system with the running one's data and cache (Harmony-NG, settings)")
    ap.add_argument("--default", action="store_true", help="boot this system from now on")
    ap.add_argument("--list", action="store_true", help="only list the systems on the stick")
    ap.add_argument("--use", metavar="NAME", type=system_name,
                    help="only make this system on the stick the one that boots")
    ap.add_argument("--off", action="store_true", help="only stop booting from the stick (systems stay)")
    how = ap.add_mutually_exclusive_group()
    how.add_argument("--update", action="store_true",
                     help="put the new build on a system that is on the stick; its data stay")
    how.add_argument("--replace", action="store_true",
                     help="install over a system that is on the stick: its data are erased")
    a = ap.parse_args(argv)
    if a.update and (a.format or a.copy_data):
        ap.error("--update keeps the system's data: not with --format or --copy-data")
    files = a.files or default_files()
    script = script_path(files)
    if not script.is_file():
        raise SystemExit(f"Error: {script} is missing")

    hub = ik.Hub(a.host, ik.find_key(a.key))
    if '"u-boot-ng"' not in hub.run("cat /proc/mtd", check=False) and \
            "harmony.usb=" not in hub.run("cat /proc/cmdline", check=False):
        raise SystemExit("Error: this Hub has no U-Boot-NG, which boots the stick: tools/install_kernel6.py --uboot-ng")
    hub.push(script.read_bytes(), REMOTE_SCRIPT)
    if a.list:
        usb_boot(hub, "list")
        return
    if a.off:
        usb_boot(hub, "off")
        return
    if a.use:
        usb_boot(hub, f"default {a.use}")
        usb_boot(hub, "list")
        return
    kernel, rootfs = files / "harmony-hub-usb.uImage", files / "harmony-hub-rootfs.sqfs"
    for f in (kernel, rootfs):
        if not f.is_file():
            raise SystemExit(f"Error: {f} is missing (build/build_kernel6.sh with BUSYBOX, build/build_rootfs6.sh)")
    if a.format:
        usb_boot(hub, f"format {a.format} --yes")
    print(f"=== Sending {kernel.name} and {rootfs.name} ===")
    hub.push(kernel, "/tmp/usbboot-uImage")
    hub.push(rootfs, "/tmp/usbboot-rootfs.sqfs")
    try:
        if a.update:
            usb_boot(hub, f"update {a.system} /tmp/usbboot-rootfs.sqfs /tmp/usbboot-uImage")
        else:
            usb_boot(hub, f"install {a.system} /tmp/usbboot-uImage /tmp/usbboot-rootfs.sqfs"
                          f"{' --copy-data' if a.copy_data else ''}{' --replace' if a.replace else ''}")
        if a.default:
            usb_boot(hub, f"default {a.system}")
        usb_boot(hub, "list")
    finally:
        hub.run("rm -f /tmp/usbboot-uImage /tmp/usbboot-rootfs.sqfs", check=False)
    print("Done. The Hub boots the stick's default system at its next start (with the stick in);"
          " without the stick, the flash.")


if __name__ == "__main__":
    main()
