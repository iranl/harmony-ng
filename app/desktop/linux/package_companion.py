"""Build standalone Companion downloads without the Setup toolchain or runtime."""
import argparse
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
from datetime import UTC, datetime
from pathlib import Path
from xml.etree import ElementTree

from package_common import ARCHES, copy_file, native

HERE = Path(__file__).resolve().parent
DESKTOP = HERE.parent
ROOT = DESKTOP.parents[1]
APP = "io.github.avias8.harmonyng.companion"
NAME = "harmony-ng-companion"
COMMAND = NAME + "-app"  # The Setup bundle already owns /usr/bin/harmony-ng-companion.
VERSION = (DESKTOP / "assets/companion-version.txt").read_text("ascii").strip()
RUNTIME = "26.08"
RUNTIME_REPO = "https://dl.flathub.org/repo/flathub.flatpakrepo"
BRANCH = "beta"


def versions(preview):
    """A candidate must never replace an installed preview of the same version."""
    if not preview:
        return VERSION, VERSION + "~dev"
    if not re.fullmatch(r"[1-9][0-9]*", preview):
        raise ValueError("Expected a positive Companion preview number without leading zeros")
    return f"{VERSION}-preview.{preview}", f"{VERSION}~preview{preview}"


def stage_metadata(path, version, timestamp):
    tree = ElementTree.parse(path)
    release = tree.find("./releases/release")
    if release is None or release.get("version") != VERSION:
        raise ValueError("Update the Companion release in the AppStream metadata")
    release.set("version", version)
    if timestamp:
        date = datetime.fromtimestamp(int(timestamp), UTC).date()
        release.set("date", date.isoformat())
    tree.write(path, encoding="utf-8", xml_declaration=True)


def run(*args):
    subprocess.run(args, check=True, timeout=180)


def stage(binary, prefix, expected_version):
    program = prefix / "bin" / COMMAND
    copy_file(binary, program, executable=True)
    native(program)
    version = subprocess.check_output([program, "--version"], text=True, timeout=15).strip()
    if version != f"Harmony-NG Companion {expected_version}":
        raise ValueError(f"Expected Companion {expected_version}, got {version!r}")
    share = prefix / "share"
    desktop = share / "applications" / f"{APP}.desktop"
    meta = share / "metainfo" / f"{APP}.metainfo.xml"
    for path in (desktop, meta):
        copy_file(HERE / "companion" / path.name, path)
    stage_metadata(meta, expected_version, os.getenv("SOURCE_DATE_EPOCH"))
    run("desktop-file-validate", desktop)
    run("appstreamcli", "validate", "--no-net", "--strict", meta)
    icons = share / "icons/hicolor"
    icon = icons / "scalable/apps" / f"{APP}.svg"
    copy_file(HERE / f"{NAME}.svg", icon)
    for px in (64, 128):
        dest = icons / f"{px}x{px}/apps" / f"{APP}.png"
        dest.parent.mkdir(parents=True)
        run("rsvg-convert", "--width", str(px), "--height", str(px), "-o", dest, icon)


def debian(files, tmp, output, deb_version):
    arch = ARCHES[platform.machine()][0]
    tree = tmp / "deb"
    shutil.copytree(files, tree / "usr")
    copy_file(ROOT / "LICENSE", tree / "usr/share/doc" / NAME / "copyright")
    size = sum((p.stat().st_size + 1023) // 1024 for p in tree.rglob("*") if p.is_file())
    control = tree / "DEBIAN/control"
    control.parent.mkdir()
    control.write_text(f"""Package: {NAME}
Version: {deb_version}
Architecture: {arch}
Section: net
Priority: optional
Maintainer: Harmony-NG <avias8@users.noreply.github.com>
Homepage: https://github.com/avias8/harmony-ng
Installed-Size: {size}
Depends: libc6 (>= 2.39), libgcc-s1, libfontconfig1, libfreetype6, libxkbcommon0, libxkbcommon-x11-0, libxcb1, libxcb-xkb1, libx11-6, libx11-xcb1, libwayland-client0, libwayland-cursor0, libvulkan1
Recommends: mesa-vulkan-drivers, fonts-noto-core
Description: Harmony-NG Companion for Linux
 Control devices and activities on your local Harmony-NG Hub.
 See remote button presses and edit activities as an administrator.
 Try the demo without hardware. This preview installs only Companion.
""", encoding="utf-8")
    run("dpkg-deb", "--root-owner-group", "-Zxz", "-z5", "--build", tree, output / f"{NAME}-{arch}.deb")


def flatpak(files, tmp, output):
    arch = platform.machine()
    build, repo = tmp / "build", tmp / "repo"
    # The native program is already compiled. Only the Platform is needed here.
    runtime = "org.freedesktop.Platform"
    run("flatpak", "build-init", build, APP, runtime, runtime, RUNTIME)
    dest = build / "files"
    shutil.copytree(files, dest, dirs_exist_ok=True)
    copy_file(ROOT / "LICENSE", dest / "share/licenses" / APP / "LICENSE")
    info = dest / "share/app-info"
    run("appstreamcli", "compose", "--no-net", "--prefix=/",
        f"--origin={APP}", f"--result-root={dest}", f"--data-dir={info}/xmls",
        f"--icons-dir={info}/icons/flatpak", f"--components={APP}", dest)
    if not (info / "xmls" / f"{APP}.xml.gz").is_file():
        raise ValueError("Missing software center metadata")
    run("flatpak", "build-finish", f"--command={COMMAND}", f"--sdk=org.freedesktop.Sdk/{arch}/{RUNTIME}",
        "--share=network", "--share=ipc", "--socket=wayland", "--socket=fallback-x11",
        "--device=dri", build)
    flags = []
    if epoch := os.getenv("SOURCE_DATE_EPOCH"):
        stamp = datetime.fromtimestamp(int(epoch), UTC).strftime("%Y-%m-%dT%H:%M:%SZ")
        flags.append(f"--timestamp={stamp}")
    run("flatpak", "build-export", *flags, repo, build, BRANCH)
    run("flatpak", "build-bundle", f"--runtime-repo={RUNTIME_REPO}",
        repo, output / f"Harmony-NG-Companion-{arch}.flatpak", APP, BRANCH)


def package(binary, output):
    if sys.platform != "linux" or platform.machine() not in ARCHES:
        raise SystemExit("Build on x86-64 or ARM64 Linux")
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as work:
        tmp = Path(work)
        files = tmp / "prefix"
        version, deb_version = versions(os.getenv("HNG_COMPANION_PREVIEW"))
        stage(binary, files, version)
        debian(files, tmp, output, deb_version)
        flatpak(files, tmp, output)


if __name__ == "__main__":
    os.umask(0o022)
    parser = argparse.ArgumentParser(description=__doc__)
    target = Path(os.getenv("CARGO_TARGET_DIR", DESKTOP / "target"))
    parser.add_argument("--binary", type=Path, default=target / "release" / NAME)
    parser.add_argument("--output", type=Path, default=DESKTOP / "target/companion-downloads")
    args = parser.parse_args()
    package(args.binary, args.output.resolve())
