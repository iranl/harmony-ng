#!/usr/bin/env python3
"""
publish_ota.py - Package and publish binaries & WebUI assets to OTA repository / branch

Features:
  1. Packages native MIPS binaries (Hub), ARM binary (remote), and WebUI bundle (www.tar.gz)
  2. Generates manifest.json with SHA256 and MD5 checksums
  3. Prepares or pushes to a dedicated orphan branch (or remote repository) with a single squashed commit:
     ota4 for v4 and later (the Linux 6.18 system; --v4-pointer-branch ota also writes VERSION_V4 for v3
     Hubs), ota for v3, ota-beta for pre-releases. This tree builds v4 only: it pushes no 3.x release.
     A v4-time64 build goes to ota4-time64 or ota-beta-time64, and writes VERSION_TIME64 onto ota4 or
     ota-beta, where v4 Hubs find it (update.sh follow_time64), only with --crossing: without it the
     pointer is removed there, and v4 Hubs move with the release bundle.
     A stable one also writes VERSION_V4 onto ota with --v4-pointer-branch ota.
"""

import io
import os
import sys
import time
import json
import hashlib
import shutil
import tarfile
import argparse
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
MIPS_SEARCH_PATHS = [
    REPO_ROOT / "artifacts" / "hub-binaries",
    REPO_ROOT / "build" / "output" / "hub",
    REPO_ROOT / "build" / "output",
    REPO_ROOT / "artifacts" / "mips-binaries",
    REPO_ROOT / "payload" / "bin",
]
ARM_SEARCH_PATHS = [
    REPO_ROOT / "artifacts" / "remote-binaries",
    REPO_ROOT / "build" / "output" / "remote",
    REPO_ROOT / "build" / "output",
    REPO_ROOT / "remote" / "bin",
    REPO_ROOT / "artifacts" / "kernel6-remote-images",
]
WWW_SEARCH_PATHS = [
    REPO_ROOT / "artifacts" / "webui-assets",
    REPO_ROOT / "payload" / "www",
    REPO_ROOT / "android-app" / "dist",
]
VERSION_FILE = REPO_ROOT / "VERSION"
STAGING_DIR = REPO_ROOT / "build" / "ota_staging"

HUB_BINARIES = [
    "hub_util",
    "hub_daemon",
    "hub_fetch",
    "hub_rf",
    "hub_btstack",
    "hub_sntp",
]

# Shared libraries for plugins, installed to /data/harmony/lib by update.sh
HUB_LIBRARIES = [
    "libbearssl.so.0",
]

REMOTE_BINARIES = [
    "remote_ui",
    "remote_ui.ota.gz",
    "remote_ui-shared.ota.gz",
    "remote_system.tar",  # kernel and root file system (build/build_remote_system.sh), rf_ota.h
]

# The remote images hub_rf sends over RF (rf_ota.h) and the remote_ui each packs: the static one,
# for every remote of the platform, and the one that links the C library of the remote's Linux
# 6.18 root file system (build/compile_all.sh remote/bin/shared), for remotes that report it
SHARED_REMOTE_PACKAGE = "remote_ui-shared.ota.gz"
REMOTE_PACKAGES = {
    "remote_ui.ota.gz": "remote_ui",
    SHARED_REMOTE_PACKAGE: "shared/remote_ui",
}
REMOTE_PACKAGE_SCRIPTS = ["rcS.local", "init.sh", "remote_watchdog.sh", "safe_reboot.sh", "factory_reset.sh"]


def package_remote(ota_tar: Path, remote_bin: Path) -> None:
    """A remote image: remote_ui and the remote's scripts (no themes, no remote_sync)"""
    with tarfile.open(ota_tar, "w:gz") as tar:
        # no "elite_ui": a remote older than 2.4.0 is updated over USB (needs_usb)
        tar.add(remote_bin, arcname="remote_ui")
        for sf in REMOTE_PACKAGE_SCRIPTS:
            sp = REPO_ROOT / "remote" / sf
            if sp.is_file():
                tar.add(sp, arcname=sf)

PLATFORMS = ("v4", "v4-time64")


def shared_package_missing(signed: bool, platform) -> None:
    """No shared-library remote_ui in the build. Only a v4-time64 build has one
    (build/compile_all.sh); a release of that platform without it would send every remote the
    larger static image, so a signed v4-time64 release stops. platform: build_platform, asked
    only for a signed release."""
    if signed and platform() == "v4-time64":
        sys.exit(f"[-] No shared-library remote_ui ({REMOTE_PACKAGES[SHARED_REMOTE_PACKAGE]}) in this v4-time64 "
                 f"build: a signed release needs {SHARED_REMOTE_PACKAGE} (build/compile_all.sh remote builds it), "
                 "else every remote would get the larger static image. Stopping.")
    print(f"[-] Warning: no shared-library remote_ui ({REMOTE_PACKAGES[SHARED_REMOTE_PACKAGE]}): "
          f"{SHARED_REMOTE_PACKAGE} not published, remotes get the static image")


def check_shared_libc() -> None:
    """The shared-library remote_ui links the C library version the Hub binaries were built with
    (build/compile_all.sh: libc of the Hub, shared/libc of the remote). The Hub sends that image
    to remotes that report its own version (ota_source.h HARMONY_REMOTE_LIBC_ID), so an image
    linked to another one would go to remotes that may not run it."""
    found = []
    for name, paths, what in (("libc", MIPS_SEARCH_PATHS, "Hub binaries"),
                              ("shared/libc", ARM_SEARCH_PATHS, "shared-library remote_ui")):
        f = find_candidate_file(name, paths)
        value = f.read_text(encoding="utf-8").strip() if f else ""
        if not value:
            sys.exit(f"[-] No C library version ({name}) for the {what}: build them with build/compile_all.sh")
        found.append(value)
    if found[0] != found[1]:
        sys.exit(f"[-] The Hub binaries were built with uClibc-ng {found[0]}, the shared-library remote_ui links "
                 f"{found[1]}: build both with the same toolchain version. Stopping.")


def build_platform() -> str:
    """The platform of the Hub binaries (build/output/platform) and of the remote image
    (build/output/remote/platform), as build/compile_all.sh wrote them: both there and equal. A
    missing file is an error, not "v4": a v4-time64 build named v4 would reach every 32-bit Hub."""
    found = []
    for paths, what in ((MIPS_SEARCH_PATHS, "Hub"), (ARM_SEARCH_PATHS[:2], "remote")):
        f = find_candidate_file("platform", paths)
        if not f:
            raise SystemExit(f"[-] No platform file for the {what} binaries: build them with build/compile_all.sh")
        value = f.read_text(encoding="utf-8").strip()
        if value not in PLATFORMS:
            raise SystemExit(f"[-] {f}: unknown platform {value!r}")
        found.append(value)
    if found[0] != found[1]:
        raise SystemExit(f"[-] The Hub binaries are for {found[0]}, the remote image for {found[1]}: "
                         "build both with the same toolchain version")
    return found[0]


def find_candidate_file(name: str, search_paths: list[Path]) -> Path | None:
    for sp in search_paths:
        candidate = sp / name
        if candidate.is_file():
            return candidate
    return None

def get_file_hashes(path: Path):
    h_md5 = hashlib.md5()
    h_sha = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h_md5.update(chunk)
            h_sha.update(chunk)
    return h_md5.hexdigest().lower(), h_sha.hexdigest().lower()

def kernel6_packages(k6_src: Path) -> list[Path]:
    """kbuild-id and the kernel module packages of the Linux 6.18 system in k6_src. Every package of
    kpkg/index must be there and fit that kernel build: a release without one tells the Hubs that
    its root file system has those drivers (update.sh kpkg_plan), and they would lose them."""
    kbuild, index = k6_src / "kbuild-id", k6_src / "kpkg" / "index"
    for f in (kbuild, index):
        if not f.is_file():
            raise SystemExit(f"[!] {f} is missing (build/build_kernel6.sh): the kernel module packages are not known")
    build = kbuild.read_text().strip()
    files = [kbuild]
    for name in sorted({line.split()[0] for line in index.read_text().splitlines() if line.strip()}):
        pkg = k6_src / "kpkg" / f"{name}.tar.gz"
        if not pkg.is_file():
            raise SystemExit(f"[!] {pkg} is missing (build/build_rootfs6.sh), and {index} lists it")
        with tarfile.open(pkg, "r:gz") as tar:
            info = tar.extractfile("PACKAGE").read().decode("ascii").splitlines()
        if f"name={name}" not in info or f"build={build}" not in info:
            raise SystemExit(f"[!] {pkg} is not the {name} package of kernel build {build}")
        files.append(pkg)
    return files


def package_ota(output_dir: Path, version: str, ota_installable: bool = True, channel: str = "stable",
                crossing=None):
    print(f"[*] Packaging OTA release v{version} to {output_dir}...")
    if output_dir.exists():
        shutil.rmtree(output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)

    # 1. Version file
    # For v2+ releases, keep root VERSION at 1.14.0 so existing 1.*.* hubs do not attempt 2.0 upgrade over the air.
    # Write v2/VERSION and VERSION_V2 for 2.0+ clients.
    # v4 (Linux 6.18 system) has a branch of its own (ota4) with a plain VERSION: the ota branch keeps
    # the last v3 release for v3 Hubs, which only get VERSION_V4 there (publish_v4_pointer).
    try:
        major = int(version.split(".")[0])
    except Exception:
        major = 1

    if major >= 4:
        (output_dir / "VERSION").write_text(version + "\n", encoding="utf-8")
    elif major >= 2:
        (output_dir / "VERSION").write_text("1.14.0\n", encoding="utf-8")
        (output_dir / "VERSION_V2").write_text(version + "\n", encoding="utf-8")
        v2_dir = output_dir / "v2"
        v2_dir.mkdir(parents=True, exist_ok=True)
        (v2_dir / "VERSION").write_text(version + "\n", encoding="utf-8")
    else:
        (output_dir / "VERSION").write_text(version + "\n", encoding="utf-8")

    # 2. MIPS binaries
    mips_target = output_dir / "bin" / "mips"
    mips_target.mkdir(parents=True, exist_ok=True)
    manifest_files = {}

    for bname in HUB_BINARIES:
        src = find_candidate_file(bname, MIPS_SEARCH_PATHS)
        if src and src.exists():
            dst = mips_target / bname
            shutil.copy2(src, dst)
            md5, sha = get_file_hashes(dst)
            manifest_files[f"bin/mips/{bname}"] = {
                "size": dst.stat().st_size,
                "md5": md5,
                "sha256": sha
            }
        else:
            print(f"[-] Warning: Hub binary {bname} not found in search paths")

    # Shared libraries also as files of their own: "update.sh repair-tls" fetches a missing one
    # of the installed release (an update from v2.5.3 or older installs no lib/)
    lib_target = output_dir / "lib"
    for lname in HUB_LIBRARIES:
        src = find_candidate_file(lname, MIPS_SEARCH_PATHS + [REPO_ROOT / "payload" / "lib"])
        if src and src.exists():
            lib_target.mkdir(parents=True, exist_ok=True)
            dst = lib_target / lname
            shutil.copy2(src, dst)
            md5, sha = get_file_hashes(dst)
            manifest_files[f"lib/{lname}"] = {"size": dst.stat().st_size, "md5": md5, "sha256": sha}
        else:
            # without it a Hub updated from v2.5.3 or older can never repair its TLS (repair-tls)
            print(f"[-] {lname} not found: this release has no TLS library for repair-tls or the update")
            if "--require-signature" in sys.argv:
                sys.exit(1)

    # 3. ARM binaries (remote)
    arm_target = output_dir / "bin" / "arm"
    arm_target.mkdir(parents=True, exist_ok=True)
    for bname in REMOTE_BINARIES:
        if bname in REMOTE_PACKAGES:
            remote_bin = find_candidate_file(REMOTE_PACKAGES[bname], ARM_SEARCH_PATHS)
            if remote_bin and remote_bin.is_file():
                if bname == SHARED_REMOTE_PACKAGE:
                    check_shared_libc()
                ota_tar = arm_target / bname
                print(f"[*] Packaging remote OTA bundle (binary + scripts) into {ota_tar.name}...")
                package_remote(ota_tar, remote_bin)
                md5, sha = get_file_hashes(ota_tar)
                manifest_files[f"bin/arm/{bname}"] = {
                    "size": ota_tar.stat().st_size,
                    "md5": md5,
                    "sha256": sha
                }
            elif bname == SHARED_REMOTE_PACKAGE:
                shared_package_missing("--require-signature" in sys.argv, build_platform)
            else:
                print(f"[-] Warning: remote binary {REMOTE_PACKAGES[bname]} not found in search paths")
            continue

        src = find_candidate_file(bname, ARM_SEARCH_PATHS)
        if src and src.exists():
            dst = arm_target / bname
            shutil.copy2(src, dst)
            md5, sha = get_file_hashes(dst)
            manifest_files[f"bin/arm/{bname}"] = {
                "size": dst.stat().st_size,
                "md5": md5,
                "sha256": sha
            }
        else:
            print(f"[-] Warning: remote binary {bname} not found in search paths")

    # 4. WebUI bundle (tar.gz)
    www_src = None
    for wsp in WWW_SEARCH_PATHS:
        if (wsp / "index.html").is_file() or (wsp / "index.html.gz").is_file():
            www_src = wsp
            break

    www_tar = output_dir / "www.tar.gz"
    if www_src:
        print(f"[*] Creating {www_tar.name} from {www_src}...")
        with tarfile.open(www_tar, "w:gz") as tar:
            for root, _, files in os.walk(www_src):
                for file in files:
                    full_path = Path(root) / file
                    rel_path = full_path.relative_to(www_src)
                    tar.add(full_path, arcname=str(rel_path).replace("\\", "/"))

        md5, sha = get_file_hashes(www_tar)
        manifest_files["www.tar.gz"] = {
            "size": www_tar.stat().st_size,
            "md5": md5,
            "sha256": sha
        }
    else:
        print("[-] Warning: No built WebUI bundle found with index.html")

    # 4b. Linux 6.18 system (build/build_kernel6.sh, build/build_rootfs6.sh): kernel and root
    # file system images, for Hubs that run it (update.sh writes the kernel and stages the root
    # file system for the next boot). Optional: a release without them updates Harmony-NG only.
    k6_src = REPO_ROOT / "build" / "output" / "kernel6"
    k6_target = output_dir / "kernel6"
    # harmony-hub-usb.uImage: the kernel of a system on a USB stick (docs/USB_BOOT.md; update.sh
    # puts it on the stick with the root file system)
    for k6name in ("harmony-hub-flash.uImage", "harmony-hub-usb.uImage", "harmony-hub-rootfs.sqfs"):
        src = k6_src / k6name
        if not src.is_file():
            print("[*] harmony-hub-usb.uImage not built: this release updates no Linux 6.18 system on a USB stick"
                  if k6name == "harmony-hub-usb.uImage" else
                  f"[*] {k6name} not built: no Linux 6.18 system image in this release")
            continue
        k6_target.mkdir(parents=True, exist_ok=True)
        dst = k6_target / k6name
        shutil.copy2(src, dst)
        md5, sha = get_file_hashes(dst)
        manifest_files[f"kernel6/{k6name}"] = {"size": dst.stat().st_size, "md5": md5, "sha256": sha}
    # The kernel module packages of that system (build/build_rootfs6.sh kpkg/<name>.tar.gz: the
    # drivers its root file system leaves out, docs/KERNEL_PACKAGES.md). Only with its root file
    # system: a package fits only the kernel build it came from (its PACKAGE names it). update.sh
    # kpkg-install fetches one on demand, and an update the ones a Hub uses.
    # kernel6/kbuild-id names that build: update.sh finds the release of the running system by it.
    if "kernel6/harmony-hub-rootfs.sqfs" in manifest_files:
        for src in kernel6_packages(k6_src):
            name = "pkg/" + src.name if src.parent.name == "kpkg" else src.name
            dst = k6_target / name
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
            md5, sha = get_file_hashes(dst)
            manifest_files[f"kernel6/{name}"] = {"size": dst.stat().st_size, "md5": md5, "sha256": sha}

    # 5. Unified Hub OTA bundle (hub_ota.tar.gz)
    hub_tar = output_dir / "hub_ota.tar.gz"
    print(f"[*] Creating unified Hub OTA package {hub_tar.name}...")
    with tarfile.open(hub_tar, "w:gz") as tar:
        # Version
        ver_file = (output_dir / "v2" / "VERSION") if (major >= 2 and (output_dir / "v2" / "VERSION").exists()) else (output_dir / "VERSION")
        tar.add(ver_file, arcname="VERSION")
        # Binaries
        # BusyBox and dropbear are the Linux 6.18 root file system's (build/build_rootfs6.sh)
        for bname in HUB_BINARIES:
            src = find_candidate_file(bname, MIPS_SEARCH_PATHS)
            if src and src.exists():
                tar.add(src, arcname=f"bin/{bname}")
        # Scripts
        scripts_dir = REPO_ROOT / "payload" / "scripts"
        if scripts_dir.is_dir():
            for f in scripts_dir.iterdir():
                if f.is_file():
                    tar.add(f, arcname=f"scripts/{f.name}")
        # The platform mark as a script file: every update.sh installs scripts/ into /data/harmony,
        # so also the one of 4.0.0 beta-2 and older replaces a mark a Hub kept from v4-time64 after it
        # went back with such a beta's bundle (init.sh starts no service when it differs from the root file system's).
        # The update.sh of the transition release on skips it (it writes the mark itself).
        if major >= 4:
            data = (build_platform() + "\n").encode("ascii")
            info = tarfile.TarInfo("scripts/platform")
            info.size = len(data)
            info.mode = 0o644
            info.mtime = int(time.time())
            tar.addfile(info, io.BytesIO(data))
        # Config (CA bundle etc.)
        config_dir = REPO_ROOT / "payload" / "config"
        if config_dir.is_dir():
            for f in config_dir.iterdir():
                if f.is_file():
                    tar.add(f, arcname=f"config/{f.name}")
        # Shared libraries for plugins (built by compile_all.sh into payload/lib; the release
        # workflow brings them in the hub-binaries artifact)
        for lname in HUB_LIBRARIES:
            src = find_candidate_file(lname, MIPS_SEARCH_PATHS + [REPO_ROOT / "payload" / "lib"])
            if src and src.exists():
                tar.add(src, arcname=f"lib/{lname}")
            else:
                print(f"[-] Warning: {lname} not found: plugins that need it will not start")
        # WebUI
        if www_src and www_src.is_dir():
            for root, _, files in os.walk(www_src):
                for file in files:
                    full_path = Path(root) / file
                    rel_path = full_path.relative_to(www_src)
                    tar.add(full_path, arcname=f"www/{str(rel_path).replace(os.sep, '/')}")

        # Icons Archive
        icons_tar = REPO_ROOT / "build" / "icons.tar.gz"
        if not icons_tar.is_file() and (REPO_ROOT / "data" / "remote_icons" / "icons").is_dir():
            print("[*] Creating icons.tar.gz from data/remote_icons/icons...")
            with tarfile.open(icons_tar, "w:gz") as itar:
                itar.add(REPO_ROOT / "data" / "remote_icons" / "icons", arcname="icons")
        if icons_tar.is_file():
            # the packed form, as deploy_hub.py installs it: a plain archive put over a packed one
            # had the Hub unpack about 6.8 MB into RAM again
            try:
                sys.path.insert(0, str(REPO_ROOT / "tools"))
                import icon_pack
                if not icon_pack.is_packed(icons_tar):
                    print(f"[*] Repacking {icons_tar.name} so the Hub reads icons from flash...")
                    icon_pack.pack(icons_tar, icons_tar)
            except (ImportError, OSError, ValueError, tarfile.TarError) as e:
                print(f"[-] Warning: {icons_tar.name} not packed ({e}): Hubs unpack it into RAM")
            tar.add(icons_tar, arcname="icons.tar.gz")
            shutil.copy2(icons_tar, output_dir / "icons.tar.gz")
            imd5, isha = get_file_hashes(output_dir / "icons.tar.gz")
            manifest_files["icons.tar.gz"] = {
                "size": (output_dir / "icons.tar.gz").stat().st_size,
                "md5": imd5,
                "sha256": isha
            }

    md5, sha = get_file_hashes(hub_tar)
    manifest_files["hub_ota.tar.gz"] = {
        "size": hub_tar.stat().st_size,
        "md5": md5,
        "sha256": sha
    }

    # MD5 checksum files expected by Hub OTA updater
    (output_dir / "hub_ota.tar.gz.md5").write_text(f"{md5}  hub_ota.tar.gz\n", encoding="utf-8")
    (output_dir / "hub_ota.md5").write_text(f"{md5}\n", encoding="utf-8")
    if (output_dir / "v2").is_dir():
        (output_dir / "v2" / "hub_ota.tar.gz.md5").write_text(f"{md5}  hub_ota.tar.gz\n", encoding="utf-8")
        (output_dir / "v2" / "hub_ota.md5").write_text(f"{md5}\n", encoding="utf-8")

    # 6. Manifest.json. ota_installable false: Hubs show the release but do not install it over
    # the air (payload/scripts/update.sh apply refuses it; signed, so it cannot be turned on)
    manifest = {
        "version": version,
        "ota_installable": ota_installable,
        "files": manifest_files
    }
    # The system the binaries run on (payload/source/ota_source.h: v4, or v4-time64 for uClibc-ng
    # 1.0.59), as build/compile_all.sh read it from the compilers. Signed with the rest: a Hub
    # refuses a manifest that names another platform (payload/source/ota_verify.c), whatever its
    # version number says.
    if major >= 4:
        manifest["platform"] = build_platform()
    (output_dir / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    write_release_info(output_dir, version, ota_installable, channel, crossing)
    print(f"[+] Packaged {len(manifest_files)} artifacts into {output_dir}")


def release_url(version: str) -> str:
    repo = os.environ.get("GITHUB_REPOSITORY", "Harmony-NG/harmony-ng")
    return f"https://github.com/{repo}/releases/tag/v{version}"


def write_release_info(output_dir: Path, version: str, ota_installable: bool, channel: str,
                       crossing=None):
    """release.json next to VERSION (and in v2/): what the update check and the web UI show.
    Not signed and not in the manifest: it only words the notice; update.sh apply decides on the
    signed manifest. "crossing" (true or false) for a v4-time64 release only (None: no key): true
    (--crossing) writes VERSION_TIME64 onto its v4 branch, false removes it (publish_pointers),
    and a promotion of the staging keeps that choice (promote_staging)."""
    info = {
        "version": version,
        "ota_installable": ota_installable,
        "channel": channel,
        "release_url": release_url(version),
    }
    if crossing is not None:
        info["crossing"] = bool(crossing)
    text = json.dumps(info, indent=2) + "\n"
    (output_dir / "release.json").write_text(text, encoding="utf-8")
    if (output_dir / "v2").is_dir():
        (output_dir / "v2" / "release.json").write_text(text, encoding="utf-8")


def promote_staging(tarball: Path, output_dir: Path, crossing: bool = False) -> tuple:
    """A pre-release's OTA staging (release asset ota-staging-v<version>.tar.gz, signed) as the
    stable release: unpacked, release.json set to the stable channel, its "crossing" choice kept
    (only "crossing": true counts; crossing, the command line's --crossing, turns it on too). The
    signed manifest is unchanged. Returns the version and whether v4 Hubs are pointed at it
    (VERSION_TIME64)."""
    import tarfile
    if output_dir.exists():
        shutil.rmtree(output_dir)
    output_dir.mkdir(parents=True)
    with tarfile.open(tarball, "r:gz") as tar:
        tar.extractall(output_dir, filter="data")
    manifest = json.loads((output_dir / "manifest.json").read_text(encoding="utf-8"))
    version = manifest["version"]
    check_staging(output_dir, manifest)
    staged = output_dir / "release.json"
    if staged.is_file():
        try:
            crossing = json.loads(staged.read_text(encoding="utf-8")).get("crossing") is True or crossing
        except (ValueError, AttributeError):
            raise SystemExit("[-] Staging release.json does not parse: not published.")
    time64 = manifest.get("platform") == "v4-time64"
    crossing = bool(crossing) and time64
    write_release_info(output_dir, version, manifest.get("ota_installable", True) is not False, "stable",
                       crossing if time64 else None)
    return version, crossing


def check_staging(output_dir: Path, manifest: dict):
    """A damaged or replaced staging asset is not published: the signature is there and every
    file the manifest lists has its SHA-256 (Hubs check the signature itself)."""
    sig = (output_dir / "manifest.json.sig")
    if not sig.is_file() or len(sig.read_text(encoding="utf-8").strip()) != 128:
        raise SystemExit("[-] Staging has no manifest signature: not published.")
    for name, meta in manifest.get("files", {}).items():
        f = output_dir / name
        if not f.is_file() or get_file_hashes(f)[1] != str(meta.get("sha256", "")).lower():
            raise SystemExit(f"[-] Staging file {name} does not match the manifest: not published.")


def version_tuple(v: str) -> tuple:
    return tuple(int(x) for x in v.strip().lstrip("v").split("."))


def branch_version(remote_url: str, branch: str) -> str:
    """The release on the remote's branch (v2/VERSION, else VERSION), "" when the branch does not
    exist. Any other failure (remote not reachable, no version file) stops: "" means "nothing
    there to protect", so it must never stand for an error."""
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(["git", "init", "-q"], cwd=tmp, check=True)
        ls = subprocess.run(["git", "ls-remote", "--heads", remote_url, branch], cwd=tmp, capture_output=True, text=True)
        if ls.returncode != 0:
            raise SystemExit(f"[-] Cannot read {branch} of the remote: {ls.stderr.strip()}")
        if not ls.stdout.strip():
            return ""
        subprocess.run(["git", "fetch", "-q", "--depth", "1", remote_url, branch], cwd=tmp, check=True)
        for name in ("v2/VERSION", "VERSION"):
            res = subprocess.run(["git", "show", f"FETCH_HEAD:{name}"], cwd=tmp, capture_output=True, text=True)
            if res.returncode == 0 and res.stdout.strip():
                return res.stdout.strip()
    raise SystemExit(f"[-] {branch} has no VERSION file: not promoted.")


def sign_manifest(output_dir: Path, require: bool) -> bool:
    """Sign manifest.json with the Ed25519 release key in $OTA_SIGNING_KEY (64 hex characters)
    and write manifest.json.sig (128 hex characters). Hubs install nothing from an OTA source
    without a valid signature (payload/source/ota_verify.c)."""
    sig_path = output_dir / "manifest.json.sig"
    sig_path.unlink(missing_ok=True)
    if not os.environ.get("OTA_SIGNING_KEY", "").strip():
        if require:
            print("[-] OTA_SIGNING_KEY is not set: refusing to publish an unsigned release.", file=sys.stderr)
            return False
        print("[!] OTA_SIGNING_KEY not set: manifest left unsigned (Hubs will refuse this source).")
        return True
    tool = output_dir.parent / "ota_sign"
    cc = os.environ.get("CC_HOST", "cc")
    subprocess.run([cc, "-O2", f"-I{REPO_ROOT / 'payload' / 'source'}", "-o", str(tool),
                    str(REPO_ROOT / "tools" / "ota_sign.c"), str(REPO_ROOT / "payload" / "source" / "tweetnacl.c")],
                   check=True)
    res = subprocess.run([str(tool), "sign", str(output_dir / "manifest.json")], capture_output=True, text=True)
    tool.unlink(missing_ok=True)
    if res.returncode != 0 or len(res.stdout.strip()) != 128:
        print(f"[-] Signing manifest.json failed: {res.stderr.strip()}", file=sys.stderr)
        return False
    sig_path.write_text(res.stdout.strip() + "\n", encoding="utf-8")
    print("[+] manifest.json signed (manifest.json.sig)")
    return True

# Files that other steps keep on a branch and that the single commit pushed below would drop: the
# v4 pointer that the v4 release writes onto the v3 branch (VERSION_V4, v4/VERSION), and the
# time64 pointer that a v4-time64 release writes onto its v4 branch (VERSION_TIME64, read by
# update.sh follow_time64): a later v4 release keeps the crossing offered.
CARRIED_FILES = ("VERSION_V4", "v4", "VERSION_TIME64")


def carry_branch_files(work: Path, remote_url: str, branch: str, staging_dir: Path) -> list:
    """Check out CARRIED_FILES from the tip of the remote's branch into the git work tree `work`,
    except those the staging holds itself. A missing branch, or a tip without them, carries
    nothing; any other failure stops: the force push would drop them."""
    ls = subprocess.run(["git", "ls-remote", "--heads", remote_url, branch], cwd=work, capture_output=True, text=True)
    if ls.returncode != 0:
        raise SystemExit(f"[-] Cannot read {branch} of the remote: {ls.stderr.strip()}")
    if not ls.stdout.strip():
        return []
    subprocess.run(["git", "fetch", "-q", "--depth", "1", remote_url, branch], cwd=work, check=True)
    carried = []
    for name in CARRIED_FILES:
        if (staging_dir / name).exists():
            continue
        if subprocess.run(["git", "cat-file", "-e", f"FETCH_HEAD:{name}"], cwd=work, capture_output=True).returncode == 0:
            subprocess.run(["git", "checkout", "FETCH_HEAD", "--", name], cwd=work, check=True)
            carried.append(name)
    return carried


def push_to_ota_branch(staging_dir: Path, version: str, remote_url: str = None, branch: str = "ota"):
    print(f"[*] Preparing git commit on single squashed branch '{branch}'...")
    import tempfile

    with tempfile.TemporaryDirectory() as tmp_git:
        tmp_path = Path(tmp_git)
        # Initialize repository on target branch
        subprocess.run(["git", "init", "-b", branch], cwd=tmp_path, check=True)
        # Configure author identity for newly initialized repo
        subprocess.run(["git", "config", "user.name", "github-actions[bot]"], cwd=tmp_path, check=True)
        subprocess.run(["git", "config", "user.email", "github-actions[bot]@users.noreply.github.com"], cwd=tmp_path, check=True)
        if remote_url:
            for name in carry_branch_files(tmp_path, remote_url, branch, staging_dir):
                print(f"[*] {name} kept from {branch}")
        # Copy staging contents
        for item in staging_dir.iterdir():
            if item.is_dir():
                shutil.copytree(item, tmp_path / item.name)
            else:
                shutil.copy2(item, tmp_path / item.name)

        subprocess.run(["git", "add", "."], cwd=tmp_path, check=True)
        subprocess.run(["git", "commit", "-m", f"OTA Release v{version} (single squashed commit)"], cwd=tmp_path, check=True)

        if remote_url:
            print(f"[*] Force-pushing to {remote_url} branch {branch}...")
            subprocess.run(["git", "remote", "add", "origin", remote_url], cwd=tmp_path, check=True)
            subprocess.run(["git", "push", "-f", "origin", branch], cwd=tmp_path, check=True)
            print(f"[+] Successfully pushed single-commit OTA release to {remote_url}:{branch}!")
        else:
            print(f"[+] Single-commit git repository created locally in staging for branch '{branch}'.")
            print("    To push to GitHub, run with --remote <url> or git push -f.")

# The stable branches of v4 and later whose releases v3 Hubs are pointed at (VERSION_V4 on ota):
# ota4 (platform v4) and ota4-time64 (v4-time64, from the final 4.0.0 on).
V4_POINTER_SOURCES = ("ota4", "ota4-time64")


def publish_v4_pointer(version: str, remote_url: str, branch: str = "ota"):
    """Write VERSION_V4 and v4/VERSION onto the v3 branch, keeping everything else on it: v3 Hubs
    install only the v3 release there and show the v4 banner from these files. Two branches feed
    it (V4_POINTER_SOURCES), so it never goes back to an older release."""
    publish_pointer(version, remote_url, branch, ("VERSION_V4", "v4/VERSION"), newer_only=True)


def publish_pointer(version: str, remote_url: str, branch: str, names: tuple, newer_only: bool = False):
    """Write version into the files `names` on the remote's branch, keeping everything else on it.
    newer_only: leave the branch as it is when names[0] holds a newer release already."""
    import tempfile
    with tempfile.TemporaryDirectory() as tmp_git:
        tmp_path = Path(tmp_git)
        subprocess.run(["git", "clone", "--depth", "1", "--branch", branch, remote_url, str(tmp_path)], check=True)
        if newer_only and (tmp_path / names[0]).is_file():
            held = (tmp_path / names[0]).read_text(encoding="utf-8").strip()
            try:
                if version_tuple(held) > version_tuple(version):
                    print(f"[*] {branch}: {names[0]} names v{held}, newer than v{version}: left as it is.")
                    return
            except ValueError:
                pass  # not a version: written over
        for name in names:
            (tmp_path / name).parent.mkdir(exist_ok=True)
            (tmp_path / name).write_text(version + "\n", encoding="utf-8")
        subprocess.run(["git", "add", *names], cwd=tmp_path, check=True)
        if subprocess.run(["git", "diff", "--cached", "--quiet"], cwd=tmp_path).returncode == 0:
            print(f"[+] {branch} already points to v{version}.")
            return
        subprocess.run(["git", "-c", "user.name=github-actions[bot]",
                        "-c", "user.email=github-actions[bot]@users.noreply.github.com",
                        "commit", "-m", f"{names[0]}: v{version}"], cwd=tmp_path, check=True)
        subprocess.run(["git", "push", "origin", branch], cwd=tmp_path, check=True)
        print(f"[+] {branch}: {' and '.join(names)} point to v{version}.")


# The v4-time64 branches and the v4 branch each one's VERSION_TIME64 is on: update.sh
# follow_time64 on a v4 Hub reads it there, and crosses when it names a newer release.
TIME64_POINTER = {"ota4-time64": "ota4", "ota-beta-time64": "ota-beta"}


def publish_time64_pointer(version: str, remote_url: str, branch: str):
    """After a v4-time64 release reached `branch`: VERSION_TIME64 onto its v4 branch. Not
    newer-only, unlike VERSION_V4: it must name the release its time64 branch holds, as it is
    written only right after that branch was pushed (or on a re-run of the same version).
    update.sh check offers the pointer's version, and on the beta channel follows the branch
    whose pointer is newer: a pointer left above a lowered branch would offer a release that is
    not there, or lead a Hub past a newer one on the other branch."""
    if branch in TIME64_POINTER:
        publish_pointer(version, remote_url, TIME64_POINTER[branch], ("VERSION_TIME64",))


def remove_time64_pointer(version: str, remote_url: str, branch: str):
    """A v4-time64 release without the crossing (no --crossing): VERSION_TIME64 off its v4 branch.
    Leaving an older pointer is not enough: follow_time64 compares it with the release the v4
    branch holds, not with the Hub's own, and ota4 holds 3.1.0, older than every 4.0.0 beta. So on
    the stable channel a pointer to 4.0.0 still moves a beta Hub's source to ota4-time64, where
    `update.sh apply` (it follows too) would install this release; with no pointer the Hub stays on
    its own branch (on beta, ota-beta holds 4.0.0 and the Hub stays anyway)."""
    if branch not in TIME64_POINTER:
        return
    v4_branch = TIME64_POINTER[branch]
    import tempfile
    with tempfile.TemporaryDirectory() as tmp_git:
        tmp_path = Path(tmp_git)
        subprocess.run(["git", "clone", "--depth", "1", "--branch", v4_branch, remote_url, str(tmp_path)], check=True)
        if not (tmp_path / "VERSION_TIME64").exists():
            print(f"[*] No crossing: {v4_branch} has no VERSION_TIME64.")
            return
        subprocess.run(["git", "rm", "-q", "VERSION_TIME64"], cwd=tmp_path, check=True)
        subprocess.run(["git", "-c", "user.name=github-actions[bot]",
                        "-c", "user.email=github-actions[bot]@users.noreply.github.com",
                        "commit", "-m", f"VERSION_TIME64: removed, v{version} without the crossing"],
                       cwd=tmp_path, check=True)
        subprocess.run(["git", "push", "origin", v4_branch], cwd=tmp_path, check=True)
        print(f"[+] No crossing: VERSION_TIME64 removed from {v4_branch}.")


def major_of(version: str) -> int:
    try:
        return int(version.strip().lstrip("v").split(".")[0])
    except ValueError:
        return 0


def ota_branch(version: str, channel: str = "stable", platform: str = "v4") -> str:
    """The branch a release goes to: pre-releases and drafts to ota-beta; full releases of v4 and
    later (the Linux 6.18 system) to ota4, of v2 and v3 to ota. A v4-time64 build to the same
    name with -time64: a Hub reads its own platform's branches (update.sh)."""
    branch = "ota-beta" if channel == "beta" else "ota4" if major_of(version) >= 4 else "ota"
    return branch + "-time64" if platform == "v4-time64" else branch


def check_ota_branch(version: str, branch: str, platform: str = "v4") -> None:
    """ota holds the v3 releases (v3 Hubs install from it), ota4 the v4 ones: never the other. A
    v4-time64 build goes to a -time64 branch only, and a v4 build never: each Hub refuses the other
    platform's manifest, so on its branch a build would stop the updates of every Hub that reads it."""
    if (platform == "v4-time64") != (branch in TIME64_POINTER):
        raise SystemExit(f"[-] A {platform} build does not go to {branch}: its branch is "
                         f"{ota_branch(version, 'beta' if 'beta' in branch else 'stable', platform)}.")
    if major_of(version) >= 4 and branch == "ota":
        raise SystemExit(f"[-] v{version} is another major version than the v3 releases on ota (it runs on the "
                         "Linux 6.18 system only): not published there. Its branch is ota4 "
                         "(with --v4-pointer-branch ota).")
    if major_of(version) < 4 and branch == "ota4":
        raise SystemExit(f"[-] v{version} is no v4 release: not on ota4.")


def publish_pointers(args, ver: str, crossing: bool, removed: bool = False):
    """After the release reached args.branch (or is there already, a re-run): VERSION_TIME64 onto
    the v4 branch for a v4-time64 release, or off it when crossing is off (removed: main() did
    that before the release push already; a re-run does it here), then VERSION_V4 onto the v3
    branch for a stable v4 release (--v4-pointer-branch). A failed VERSION_V4 push leaves the
    crossing as chosen."""
    if crossing:
        publish_time64_pointer(ver, args.remote, args.branch)
    elif not removed:
        remove_time64_pointer(ver, args.remote, args.branch)
    if args.v4_pointer_branch and major_of(ver) >= 4 and args.branch in V4_POINTER_SOURCES:
        publish_v4_pointer(ver, args.remote, args.v4_pointer_branch)


def main():
    parser = argparse.ArgumentParser(description="Package and deploy Harmony OTA assets")
    parser.add_argument("--version", "-v", help="Release version (default: from VERSION file)")
    parser.add_argument("--push", "-p", action="store_true", help="Push to git remote OTA branch")
    parser.add_argument("--remote", "-r", default="", help="Remote git URL (e.g. git@github.com:Harmony-NG/harmony-ng.git)")
    parser.add_argument("--branch", "-b", default="",
                        help="Target branch (default: ota4 for v4 and later, ota for v3; ota-beta with --channel beta; "
                             "a v4-time64 build: ota4-time64, ota-beta-time64)")
    parser.add_argument("--v4-pointer-branch", default="",
                        help="v4 release: also write VERSION_V4 and v4/VERSION onto this v3 branch (e.g. ota); "
                             "ignored for an older release")
    parser.add_argument("--require-signature", action="store_true",
                        help="Fail when OTA_SIGNING_KEY is not set (release workflow)")
    parser.add_argument("--channel", choices=("stable", "beta"), default="stable",
                        help="stable (branch ota4, v3: ota) or beta (pre-releases and drafts, branch ota-beta): "
                             "written to release.json")
    parser.add_argument("--crossing", action="store_true",
                        help="v4-time64 release: write VERSION_TIME64 onto ota4 or ota-beta, so Hubs on the v4 "
                             "platform (the 4.0.0 betas) are offered it online and cross with update.sh apply. "
                             "Without it the pointer is removed there: they neither are offered it nor install it, "
                             "and move with the release bundle. Kept in release.json for --promote")
    parser.add_argument("--install-tool-only", action="store_true",
                        help="Hubs show this release but install it only with the release bundle "
                             "(signed manifest ota_installable: false)")
    parser.add_argument("--staging-tarball", type=Path,
                        help="Also write the signed staging as this .tar.gz (release asset, for a later promotion)")
    parser.add_argument("--promote", type=Path, metavar="TARBALL",
                        help="Publish a pre-release's staging tarball as the stable release (no packaging, no signing)")
    args = parser.parse_args()

    if args.promote:
        # --crossing on the command line counts too (a staging made without the choice)
        ver, crossing = promote_staging(args.promote, STAGING_DIR, crossing=args.crossing)
        platform = json.loads((STAGING_DIR / "manifest.json").read_text(encoding="utf-8")).get("platform", "v4")
        args.branch = args.branch or ota_branch(ver, platform=platform)
        check_ota_branch(ver, args.branch, platform)
        # an older draft or pre-release published later must not replace a newer stable release
        current = branch_version(args.remote, args.branch) if args.remote else ""
        if current and version_tuple(ver)[:1] != version_tuple(current)[:1]:
            # another major version has a branch of its own (3 and 4 are told apart by
            # check_ota_branch; this guards ota4 against a later major version)
            raise SystemExit(f"[-] {args.branch} holds v{current}: v{ver} is another major version, not promoted.")
        if current and version_tuple(ver) <= version_tuple(current):
            print(f"[*] {args.branch} holds v{current}: v{ver} is not newer, not promoted.")
            # a re-run after the pointer push failed: the release is there, the pointer may not be
            if version_tuple(ver) == version_tuple(current):
                publish_pointers(args, ver, crossing)
            return
    else:
        ver = (args.version or (VERSION_FILE.read_text().strip() if VERSION_FILE.exists() else "1.3.0")).lstrip("v")
        platform = build_platform() if major_of(ver) >= 4 else "v4"
        args.branch = args.branch or ota_branch(ver, args.channel, platform)
        check_ota_branch(ver, args.branch, platform)
        if (args.push or args.remote) and major_of(ver) < 4:
            # this tree's binaries link the 6.18 root file system's C library: a v3 Hub installing
            # them loses hub_daemon (v3 releases come from a v3 tree)
            raise SystemExit(f"[-] v{ver}: this tree builds the Linux 6.18 system (v4 and later) only. Nothing was "
                             "packaged or pushed.")
        # only a v4-time64 release has a crossing (VERSION_TIME64): on another build the option is ignored
        time64 = platform == "v4-time64"
        crossing = args.crossing and time64
        if args.crossing and not time64:
            print(f"[*] --crossing ignored: a {platform} build has no crossing.")
        package_ota(STAGING_DIR, ver, ota_installable=not args.install_tool_only, channel=args.channel,
                    crossing=crossing if time64 else None)
        if not sign_manifest(STAGING_DIR, args.require_signature):
            sys.exit(1)
        if args.staging_tarball:
            import tarfile
            with tarfile.open(args.staging_tarball, "w:gz") as tar:
                for item in sorted(STAGING_DIR.iterdir()):
                    tar.add(item, arcname=item.name)
            print(f"[+] Signed staging written to {args.staging_tarball}")

    if args.push or args.remote:
        if args.remote and not crossing:
            # before the release: a failure after its push (VERSION_V4, the network) must not leave
            # the old pointer naming a branch that holds this release (follow_time64, apply)
            remove_time64_pointer(ver, args.remote, args.branch)
        push_to_ota_branch(STAGING_DIR, ver, remote_url=args.remote or None, branch=args.branch)
        if args.remote:
            publish_pointers(args, ver, crossing, removed=not crossing)

if __name__ == "__main__":
    main()
