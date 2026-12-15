"""Package the native release build and verify it from a fresh extraction. Python 3.11+."""
import argparse
import hashlib
import io
import os
from pathlib import Path, PurePosixPath
import platform
import plistlib
import shutil
import stat
import subprocess
import tempfile
import tomllib
import urllib.request
import zipfile

DESKTOP = Path(__file__).resolve().parents[1]
RELEASE = DESKTOP / "target/release"
VERSION = tomllib.loads((DESKTOP / "Cargo.toml").read_text("utf8"))["package"]["version"]
HUB_VERSION = (DESKTOP / "assets/hub-version.txt").read_text("ascii").strip()
HUB_URL = (f"https://github.com/avias8/harmony-ng/releases/download/hub-v{HUB_VERSION}/"
           f"harmony-hub-v{HUB_VERSION}.zip")
HUB_SHA = "b5f837ded4f04d8d2ac54fc436016550e70a5eaef80efd51a1a952fad08e9b57"
APP = "Harmony-NG Setup"
MAC_EXE = Path(APP + ".app/Contents/MacOS/harmony-ng-setup")
WIN_EXE = Path(APP + ".exe")


def unpack_hub(data, folder):
    # Verify the same bytes we unpack. Never copy a working release or its backups.
    if hashlib.sha256(data).hexdigest() != HUB_SHA:
        raise ValueError("Incorrect Hub release SHA-256")
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        for entry in archive.infolist():
            path = PurePosixPath(entry.filename)
            if (path.is_absolute() or ".." in path.parts or "\\" in entry.filename
                    or ":" in entry.filename or stat.S_ISLNK(entry.external_attr >> 16)
                    or path.parts[0] not in {"bin", "config", "kernel6", "scripts", "tools",
                                             "www", "VERSION", "deploy_hub.py"}):
                raise ValueError(f"Unexpected Hub archive entry {entry.filename}")
            archive.extract(entry, folder)
    if (folder / "VERSION").read_text().strip() != HUB_VERSION:
        raise ValueError("Incorrect Hub version")


def copy_app(folder, mac):
    if not mac:
        shutil.copyfile(RELEASE / "harmony-ng-setup.exe", folder / WIN_EXE)
        return
    app = Path(APP + ".app")
    # Only the files created by scripts/build-mac.sh belong in the bundle.
    files = [MAC_EXE, app / "Contents/Info.plist", app / "Contents/Resources/AppIcon.icns",
             app / "Contents/_CodeSignature/CodeResources"]
    profile = app / "Contents/embedded.provisionprofile"
    if (RELEASE / profile).is_file():
        files.append(profile)
    for relative in files:
        (folder / relative).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(RELEASE / relative, folder / relative)
    info = plistlib.loads((folder / app / "Contents/Info.plist").read_bytes())
    if info["CFBundleShortVersionString"] != VERSION:
        raise ValueError("Update macos/Info.plist to match Cargo.toml")


def smoke_test(archive, work, name, mac, signing=None, upgrade_only=False, owner_setup=False):
    dest = work / "extracted"
    dest.mkdir()
    root = dest / name
    if mac:
        subprocess.run(["ditto", "-x", "-k", archive, dest], check=True)
        subprocess.run(["codesign", "--verify", "--strict", root / (APP + ".app")], check=True)
    else:
        with zipfile.ZipFile(archive) as package:
            package.extractall(dest)
        if signing:
            signing.verify_bundle(root)
    # Never fall back to developer overrides or to another release on this machine.
    env = os.environ.copy()
    for var in ("HARMONY_NG_FOLDER", "HNG_STOCK_BUSYBOX"):
        env.pop(var, None)
    check = [root / (MAC_EXE if mac else WIN_EXE), "--check-bundle"]
    if owner_setup:
        check.append("--require-owner-setup")
    elif upgrade_only:
        check.append("--require-upgrade-only")
    subprocess.run(check, cwd=work, env=env, timeout=30, check=True)
    remote_ui = root / "Remote files/bin/remote_ui"
    original_ui = remote_ui.read_bytes()
    remote_ui.write_bytes(original_ui + b"damaged")
    if subprocess.run(check, cwd=work, env=env, timeout=30, capture_output=True).returncode != 1:
        raise RuntimeError("Setup did not reject modified remote files")
    remote_ui.write_bytes(original_ui)
    # Only damage the throwaway extraction. An incomplete package must fail closed.
    rf = root / "Hub files/bin/hub_rf"
    original = rf.read_bytes()
    rf.write_bytes(original + b"wrong build")
    if subprocess.run(check, cwd=work, env=env, timeout=30, capture_output=True).returncode != 1:
        raise RuntimeError("Setup accepted a different Hub RF binary")
    rf.write_bytes(original)
    (root / "Hub files/tools/bin/busybox").unlink()
    rejected = subprocess.run(check, cwd=work, env=env, timeout=30, capture_output=True)
    if rejected.returncode != 1:
        raise RuntimeError("Setup did not reject a missing recovery utility as expected")


def upgrade_guide(label="Unsigned preview"):
    return (
        f"Harmony-NG Setup {VERSION} for Windows x64 | {label}\n"
        f"Includes the avias8 Hub and touchscreen updates for {HUB_VERSION}.\n\n"
        "Only for existing Harmony-NG devices. This cannot convert Logitech firmware.\n"
        "Use a spare v4 Hub on Harmony-NG 4.x no newer than the included update.\n"
        "This build has not been validated on hardware. Windows may warn about the\n"
        "unknown publisher. Check the ZIP checksum on GitHub before opening Setup.\n\n"
        "1. Extract the whole ZIP into a private, writable folder outside cloud sync.\n"
        "2. Use the PC with your Hub owner key on the same network as your Hub.\n"
        "3. Open Harmony-NG Setup.exe and choose Upgrade Harmony-NG. Review the Hub\n"
        "   before continuing. Keep it powered and the PC awake during the update.\n"
        "4. Review activities before adding Matter to your home. Sign in to the Hub\n"
        "   when prompted. Keep pairing codes private. You can skip this step.\n"
        "5. For a touchscreen already on Harmony-NG, use its owner key and a USB\n"
        "   data cable. Companion and Smart Control need no USB firmware update.\n\n"
        "Keep Hub files/backups when moving or replacing this folder. Do not share backups.\n"
        "For help or newer downloads visit https://github.com/avias8/harmony-ng/releases\n"
    )


def owner_guide(mac=False, target=None):
    """The checked public runtime never enrols a new owner or converts a handset."""
    if mac:
        platform_label = ("Intel Mac (x86_64) | Experimental preview"
                          if target == "macos-x86_64"
                          else "Apple silicon | Experimental preview")
    else:
        platform_label = "Windows x64 | Unsigned preview"
    show = "Show in Finder" if mac else "Show in File Explorer"
    platform_help = (
        "Mac USB detection is unconfirmed. If the Hub is missing, stop here.\n"
        "  Keep Harmony-NG Setup.app, Remote files and Hub files together.\n"
        "  Open Setup from the complete extracted folder, with a USB data cable."
        if mac else
        "Windows may warn about the publisher. This build is unsigned.\n"
        "  Keep Harmony-NG Setup.exe, Remote files and Hub files together.\n"
        "  In Parallels, use a private local C: folder and connect USB to Windows."
    )
    demo = ('"./Harmony-NG Setup.app/Contents/MacOS/harmony-ng-setup"' if mac else '"Harmony-NG Setup.exe"')
    return f"""Harmony-NG Setup {VERSION} for {platform_label}
Includes Hub and supported touchscreen software {HUB_VERSION} from avias8.

Before you start
  A Logitech Hub must already accept this computer's owner key over SSH.
  An untouched factory Hub cannot be converted by this preview. USB detection
  alone does not grant access. Use a spare Hub on a trusted local network.
  Keep a stock touchscreen and its Hub together on Logitech firmware.

  {platform_help}
  Compare the ZIP's SHA-256 with the release listing before opening Setup.
  Extract everything into a new writable folder outside cloud sync.
  Keep earlier Hub files/backups folders. Never share keys, backups or codes.

Save the Logitech settings first
  1. Connect one supported Hub by USB and keep it on its existing network.
     Choose Set up Hub. Check the Hub and its address, keep its Wi-Fi and
     choose whether to keep your devices and activities.
  2. Select Back up settings (or Back up Hub settings). If prompted, choose
     the existing trusted-hosts file for this Hub. Stop on a key mismatch.
     If the Hub lacks TAR, Setup tries to build one locally using read-only
     file access. Setup never uploads a tool to make this settings backup.
  3. Wait for the verified archive screen. Select {show}.
     Keep the dated TAR and its .sha256 file together in a private second
     location. This copy covers /cache and /data. It is not a full firmware
     image or a tested restore. An empty /cache needs live confirmation.
  4. Choose Stop here to finish with the copy. If any check fails, leave
     the Hub on Logitech firmware. Retry after resolving the problem.
     Only choose Continue installation if you intend to replace firmware.
     Keep the Hub powered and this computer awake through installation.

Already running Harmony-NG
  Choose Upgrade Harmony-NG on a compatible v4 Hub running 4.x through
  {HUB_VERSION}. Leave a newer build in place. Use Manage a Hub for settings.
  This preview uses simulated backup tests. Hardware coverage is incomplete.

Matter, plugins and remotes
  Review activities before pairing Matter. Keep setup codes private.
  Confirm the device name and address before combining an Apple TV with
  an infrared device. Removing a plugin can delete its data and pairings.
  PS3 Blu-ray needs compatible Hub firmware. Companion and Smart Control
  pair directly. Updating a touchscreen requires Harmony-NG on that remote,
  owner access and a USB network connection. Hub updates leave the handset
  unchanged.

Explore with sample data in a terminal in the extracted folder
  {demo} --preview
  Check for Simulated Hub. Use fictional details only.

https://github.com/avias8/harmony-ng/releases

Image credits
  Harmony handset images from Logitech Harmony support. Smart Control product
  photograph from Newegg. PS3 Bluetooth remote photo by Evan-Amos. These images
  are credited separately from the project's software license.
  https://github.com/avias8/harmony-ng/blob/69616092/app/gpui-ios/README.md#product-images
"""


def package(output, data, *, signing=None, upgrade_input=None, owner_setup=False, target_arch=None,
            remote_data=None):
    host = platform.system()
    arch = target_arch.lower() if (host == "Darwin" and target_arch) else platform.machine().lower()
    target = {("Windows", "amd64"): "windows-x64",
              ("Darwin", "arm64"): "macos-arm64",
              ("Darwin", "x86_64"): "macos-x86_64"}.get((host, arch))
    if not target:
        raise ValueError("Build on Windows x64 or macOS (arm64 or x86_64)")
    mac = target.startswith("macos")
    if owner_setup and not upgrade_input:
        raise ValueError("Owner Setup requires the verified Windows runtime input shared with Mac Setup")
    if upgrade_input and ((mac and not owner_setup) or signing):
        raise ValueError("Upgrade downloads require the unsigned Windows build")
    if signing and mac:
        raise ValueError("Windows signing requires a Windows x64 host")
    name = f"Harmony-NG-Setup-{VERSION}-{target}"
    warning = ""
    if signing:
        name += "-local-test"
        warning = ("LOCAL TEST ONLY. This Windows executable uses an untrusted test certificate.\n"
                   "Do not distribute this build or change Windows trust settings.\n\n")
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as scratch:
        work = Path(scratch)
        root = work / name
        if upgrade_input:
            upgrade_input(data, root / "Hub files", root / "Remote files")
        else:
            unpack_hub(data, root / "Hub files")
            if remote_data is not None:
                import upgrade_runtime
                upgrade_runtime.unpack_remote(remote_data, root / "Remote files")
        if signing:
            signing.build(root)
            signing.verify_bundle(root)
        else:
            if upgrade_input and not mac:
                target_dir = Path(os.environ.get("CARGO_TARGET_DIR", DESKTOP / "target"))
                shutil.copyfile(target_dir / "release/harmony-ng-setup.exe", root / WIN_EXE)
            else:
                copy_app(root, mac)
        shutil.copyfile(DESKTOP.parents[1] / "LICENSE", root / "LICENSE")
        (root / "Start Here.txt").write_text(
            owner_guide(mac=mac, target=target) if owner_setup else upgrade_guide() if upgrade_input else (warning + upgrade_guide("Local test build")) if signing else warning + f"Harmony-NG Setup {VERSION} for {target}\nIncludes Hub {HUB_VERSION} (prerelease).\n\n"
            "Experimental firmware. Use a spare Hub. This build has not been tested on hardware.\n"
            "Download future Setup versions from https://github.com/avias8/harmony-ng/releases\n"
            "Hub and touchscreen updates use avias8 signing and download sources.\n"
            "This local preview has no live update feed yet.\n\n"
            "Ultimate and other touchscreen remotes will not work until each remote runs Harmony-NG.\n"
            "Check each touchscreen remote before changing the Hub. The Hub install will not update it.\n"
            "Check remote reads the model and firmware without installing anything.\n"
            "Already running Harmony-NG? Choose Upgrade Harmony-NG over Wi-Fi on the PC with the\n"
            "Hub owner key. Review the avias8 release, back up and upgrade, then set up Matter and\n"
            "your remotes. Touchscreen updates require Harmony-NG and a USB data cable.\n"
            "Keep stock touchscreens and their Hubs on Logitech software. Stock conversion is\n"
            "unverified and changes a remote before backup. Older Logitech firmware is not\n"
            "automatically updated. This upgrade guide is for existing Harmony-NG remotes only.\n"
            "Touchscreen updates require owner-authorized USB Ethernet.\n"
            "A backup is required before installation. Keep the computer awake and the handset connected.\n"
            "After setup, open Remotes and test a button. Choose Pair remote only if needed.\n"
            "Companion and Smart Control pair directly without a USB install.\n\n"
            "Extract the entire ZIP into a private, writable folder outside cloud sync.\n"
            "Keep Harmony-NG Setup, Remote files and Hub files together. Open Harmony-NG Setup.\n"
            "For an existing Harmony-NG Hub, choose Upgrade Harmony-NG. No Hub USB cable needed.\n\n"
            "For a new Hub only, connect one Hub by USB data cable. Check the Hub and network.\n"
            "Start install enables SSH, then saves backups before replacing the firmware.\n"
            "Keep the USB cable connected and the computer awake until Setup finishes.\n\n"
            "Preserve Hub files/backups when moving or upgrading. Never share that folder.\n",
            encoding="utf8")
        archive = work / (name + ".zip")
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as package_zip:
            for file in sorted(root.rglob("*")):
                if file.is_file():
                    package_zip.write(file, file.relative_to(work))
        # The signed local test is an upgrade-only build. Prove it before it leaves scratch.
        smoke_test(archive, work, name, mac, signing, bool(upgrade_input or signing), owner_setup)
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        checksum = work / (archive.name + ".sha256")
        checksum.write_text(f"{digest}  {archive.name}\n", encoding="ascii", newline="\n")
        for result in (archive, checksum):
            result.replace(output / result.name)
        print(f"{digest}  {output / archive.name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--hub-zip", type=Path, help="use a local copy of the pinned Hub ZIP")
    parser.add_argument("--remote-zip", type=Path, help="use a local copy of the pinned Remote ZIP")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--arch", choices=["arm64", "x86_64"])
    args = parser.parse_args()
    if args.hub_zip:
        data = args.hub_zip.read_bytes()
    else:
        with urllib.request.urlopen(HUB_URL, timeout=90) as response:
            data = response.read()
    if args.remote_zip:
        remote_data = args.remote_zip.read_bytes()
    else:
        import upgrade_runtime
        with urllib.request.urlopen(upgrade_runtime.REMOTE_URL, timeout=90) as response:
            remote_data = response.read()
    package(args.output.resolve(), data, target_arch=args.arch, remote_data=remote_data)


if __name__ == "__main__":
    main()
