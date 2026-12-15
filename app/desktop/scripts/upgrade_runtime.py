"""Prepare and validate the single read-only firmware input for desktop Setup builds."""
import argparse
from hashlib import sha256
import io
import json
from pathlib import Path, PurePosixPath
import stat
import zipfile

import package_setup as setup


RUNTIME = f"setup-runtime-v{setup.HUB_VERSION}.zip"
REMOTE = "remote.zip"
REMOTE_SHA = "e1464ee5e2be1c620a66bcfadb92c16ffdfec50ceedfa383a1d16b7d4bfd17fb"
REMOTE_URL = (
    f"https://github.com/avias8/harmony-ng/releases/download/hub-v{setup.HUB_VERSION}/"
    f"harmony-remote-v{setup.HUB_VERSION}.zip"
)


def pins():
    files = json.loads((setup.DESKTOP / "assets/hub-files.json").read_text("utf8"))
    return {key: val for key, val in files.items() if not key.endswith(".py")}


def remote_pins():
    files = json.loads((setup.DESKTOP / "assets/remote-files.json").read_text("utf8"))
    return {key: val for key, val in files.items() if not key.endswith(".py")}


def unpack_remote(data, destination):
    """Validate remote.zip against REMOTE_SHA and assets/remote-files.json before extracting."""
    if sha256(data).hexdigest() != REMOTE_SHA:
        raise ValueError("Remote ZIP checksum mismatch")
    inventory = remote_pins()
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        entries = []
        for info in archive.infolist():
            if info.is_dir():
                continue
            path = PurePosixPath(info.filename)
            if (path.is_absolute() or ".." in path.parts or "\\" in info.filename
                    or ":" in info.filename or stat.S_ISLNK(info.external_attr >> 16)):
                raise ValueError(f"Unexpected remote archive entry {info.filename}")
            entries.append(info.filename)
        if sorted(entries) != sorted(inventory):
            raise ValueError("Unexpected, duplicate or missing remote entries")
        contents = {}
        for name, digest in inventory.items():
            if archive.getinfo(name).file_size > 32 * 1024 * 1024:
                raise ValueError("Oversized remote entry")
            value = archive.read(name)
            if sha256(value).hexdigest() != digest:
                raise ValueError(f"Remote SHA-256 mismatch for {name}")
            contents[name] = value
    if destination is not None:
        for name, value in contents.items():
            path = destination / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(value)


def prepare(source, output):
    """One-time offline step for each new firmware release. No developer files."""
    hub = (source / f"harmony-hub-v{setup.HUB_VERSION}.zip").read_bytes()
    handset = (source / f"harmony-remote-v{setup.HUB_VERSION}.zip").read_bytes()
    if sha256(hub).hexdigest() != setup.HUB_SHA or sha256(handset).hexdigest() != REMOTE_SHA:
        raise ValueError("Firmware input does not match the reviewed archives")
    data = io.BytesIO()
    with zipfile.ZipFile(io.BytesIO(hub)) as source_zip, zipfile.ZipFile(data, "w") as result:
        for name in sorted(pins()):
            result.writestr(zipfile.ZipInfo(name), source_zip.read(name), zipfile.ZIP_DEFLATED)
        result.writestr(zipfile.ZipInfo(REMOTE), handset)
    verify(data.getvalue())
    output.mkdir(exist_ok=True, parents=True)
    (output / RUNTIME).write_bytes(data.getvalue())
    print(sha256(data.getvalue()).hexdigest(), RUNTIME)


def verify(data, destination=None, remote_destination=None):
    """Validate all names and bytes before writing. Paths come from the source inventory."""
    inventory = {**pins(), REMOTE: REMOTE_SHA}
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        if sorted(archive.namelist()) != sorted(inventory):
            raise ValueError("Unexpected, duplicate or missing runtime entries")
        contents = {}
        for name, digest in inventory.items():
            if archive.getinfo(name).file_size > 32 * 1024 * 1024:
                raise ValueError("Oversized runtime entry")
            value = archive.read(name)
            if sha256(value).hexdigest() != digest:
                raise ValueError(f"Runtime SHA-256 mismatch for {name}")
            contents[name] = value
    handset = contents.pop(REMOTE)
    if remote_destination is not None:
        unpack_remote(handset, remote_destination)
    if destination is not None:
        for name, value in contents.items():
            path = destination / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(value)
    return handset


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["prepare", "package"])
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--owner-setup", action="store_true", help="Windows or Mac owner-key installation and upgrades")
    parser.add_argument("--arch", choices=["arm64", "x86_64"], help="macOS target architecture")
    args = parser.parse_args()
    if args.owner_setup and args.command != "package":
        parser.error("--owner-setup applies to packaging only")
    if args.command == "prepare":
        prepare(args.source, args.output)
    else:
        runtime = (args.source / RUNTIME).read_bytes()
        setup.package(args.output.resolve(), runtime, upgrade_input=verify, owner_setup=args.owner_setup,
                      target_arch=args.arch)
