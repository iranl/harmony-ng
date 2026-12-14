"""Build a pinned touchscreen helper and package the two native Linux apps."""
import argparse
import gzip
import hashlib
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile

from package_common import ARCHES, copy_file, native

HERE = Path(__file__).resolve().parent
DESKTOP = HERE.parent
ROOT = DESKTOP.parents[1]
sys.path.insert(0, str(DESKTOP / "scripts"))
import upgrade_runtime as runtime

RUNTIME_SHA256 = "1f39a45aed4d9bcb5c606ebfe65cc991a08375041a8f53a0e093b389475de4cc"
NAMES = ("harmony-ng-setup", "harmony-ng-companion")
HELPER = DESKTOP / "target" / "remote"
VERSION = runtime.setup.VERSION + "~preview1"
RULE = "70-harmony-ng.rules"


def payload(path):
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != RUNTIME_SHA256:
        raise ValueError("The approved setup runtime checksum does not match")
    return data


def validate(path):
    for name in (*NAMES, "hng-remote"):
        native(path / name)
    subprocess.run([path / NAMES[0], "--check-bundle", "--require-stock-hub", "--require-stock-remote"],
                   check=True, timeout=60)
    companion = (DESKTOP / "assets/companion-version.txt").read_text("ascii").strip()
    for name, expected in zip(NAMES, (f"Harmony-NG Setup {runtime.setup.VERSION}",
                                      f"Harmony-NG Companion {companion}"), strict=True):
        version = subprocess.check_output([path / name, "--version"], text=True, timeout=15)
        if version.strip() != expected:
            raise ValueError(f"Expected {expected}, got {version.strip()!r}")


def portable(folder, filename):
    # Normalized metadata, no local usernames or build paths.
    epoch = int(os.getenv("SOURCE_DATE_EPOCH", "0"))
    def clean(item):
        if not item.isfile() and not item.isdir():
            raise ValueError("Unexpected member type")
        item.uid = item.gid = 0
        item.uname = item.gname = ""
        item.mtime = epoch
        return item

    with filename.open("wb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", mtime=epoch, compresslevel=6) as dest:
        with tarfile.open(fileobj=dest, mode="w|") as archive:
            archive.add(folder, arcname="Harmony-NG", filter=clean)


def debian(folder, tree, filename):
    arch = ARCHES[platform.machine()][0]
    private = tree / "usr/lib/harmony-ng"
    shutil.copytree(folder, private)
    share = tree / "usr/share"
    for name in NAMES:
        alias = tree / "usr/bin" / name
        alias.parent.mkdir(parents=True, exist_ok=True)
        alias.symlink_to("../lib/harmony-ng/" + name)
        copy_file(HERE / (name + ".desktop"), share / "applications" / (name + ".desktop"))
        copy_file(HERE / (name + ".svg"), share / "icons/hicolor/scalable/apps" / (name + ".svg"))
    doc = share / "doc/harmony-ng-desktop"
    doc.mkdir(parents=True)
    (private / "LINUX.md").rename(doc / "LINUX.md")
    (private / "LICENSE").rename(doc / "copyright")
    rules = tree / "usr/lib/udev/rules.d"
    rules.mkdir(parents=True)
    (private / RULE).rename(rules / RULE)
    control = tree / "DEBIAN"
    control.mkdir()
    size = sum((p.stat().st_size + 1023) // 1024 for p in tree.rglob("*") if p.is_file() and not p.is_symlink())
    (control / "control").write_text(f"""Package: harmony-ng-desktop
Version: {VERSION}
Architecture: {arch}
Section: utils
Priority: optional
Maintainer: Harmony-NG <avias8@users.noreply.github.com>
Homepage: https://github.com/avias8/harmony-ng
Installed-Size: {size}
Depends: libc6 (>= 2.39), libgcc-s1, zlib1g, libfontconfig1, libfreetype6, libxkbcommon0, libxkbcommon-x11-0, libxcb1, libxcb-xkb1, libx11-6, libx11-xcb1, libwayland-client0, libwayland-cursor0, libvulkan1, openssh-client, iproute2, udev
Recommends: mesa-vulkan-drivers, fonts-noto-core, xdg-utils
Suggests: network-manager
Description: Harmony-NG Setup and Companion for Linux
 Install or upgrade Harmony-NG on supported owner-controlled hardware.
 Manage Hub settings and control local activities and devices.
""", encoding="utf-8")
    subprocess.run(["dpkg-deb", "--root-owner-group", "-Zxz", "-z4", "--build", tree, filename], check=True)


def package(data, build, output):
    if platform.machine() not in ARCHES or sys.platform != "linux":
        raise SystemExit("Build on the target Linux architecture")
    arch = ARCHES[platform.machine()][0]
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temp:
        stage = Path(temp)
        folder = stage / "Harmony-NG"
        runtime.verify(data, folder / "Hub files")
        for name in NAMES:
            copy_file(build / name, folder / name, True)
        copy_file(HELPER / "hng-remote", folder / "hng-remote", True)
        copy_file(ROOT / "LICENSE", folder / "LICENSE")
        for name in ("LINUX.md", RULE):
            copy_file(HERE / name, folder / name)
        validate(folder)
        portable(folder, output / f"Harmony-NG-Linux-{platform.machine()}.tar.gz")
        debian(folder, stage / "deb", output / f"harmony-ng-desktop-{arch}.deb")


if __name__ == "__main__":
    os.umask(0o022)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("helper", "package"))
    parser.add_argument("archive", type=Path)
    parser.add_argument("--build", type=Path, default=Path(os.getenv("CARGO_TARGET_DIR", DESKTOP / "target")) / "release")
    parser.add_argument("--output", type=Path, default=DESKTOP / "target/downloads")
    args = parser.parse_args()
    data = payload(args.archive)
    if args.action == "helper":
        runtime.remote.build(runtime.verify(data))
    else:
        package(data, args.build.resolve(), args.output.resolve())
