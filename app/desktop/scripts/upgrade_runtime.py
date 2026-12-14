"""Prepare and validate the single read-only firmware input for desktop Setup builds."""
import argparse
from hashlib import sha256
import io
import json
from pathlib import Path
import zipfile

import build_remote_helper as remote
import package_setup as setup


RUNTIME = f"setup-runtime-v{setup.HUB_VERSION}.zip"
REMOTE = "remote.zip"


def pins():
    files = json.loads((setup.DESKTOP / "assets/hub-files.json").read_text("utf8"))
    return {key: val for key, val in files.items() if not key.endswith(".py")}


def prepare(source, output):
    """One-time offline step for each new firmware release. No developer files."""
    hub = (source / f"harmony-hub-v{setup.HUB_VERSION}.zip").read_bytes()
    handset = (source / f"harmony-remote-v{setup.HUB_VERSION}.zip").read_bytes()
    if sha256(hub).hexdigest() != setup.HUB_SHA or sha256(handset).hexdigest() != remote.REMOTE_SHA:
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


def verify(data, destination=None):
    """Validate all names and bytes before writing. Paths come from the source inventory."""
    inventory = {**pins(), REMOTE: remote.REMOTE_SHA}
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
    if destination is not None:
        for name, value in contents.items():
            path = destination / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(value)
    return handset


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["prepare", "helper", "package"])
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--owner-setup", action="store_true", help="Windows or Mac owner-key installation and upgrades")
    parser.add_argument("--arch", choices=["arm64", "x86_64"], help="macOS target architecture")
    args = parser.parse_args()
    if args.owner_setup and args.command != "package":
        parser.error("--owner-setup applies to packaging only")
    if args.command != "helper" and not args.output:
        parser.error("--output is required for prepare and package")
    if args.command == "prepare":
        prepare(args.source, args.output)
    else:
        runtime = (args.source / RUNTIME).read_bytes()
        if args.command == "helper":
            remote.build(verify(runtime), upgrade_only=True, target_arch=args.arch)
        else:
            setup.package(args.output.resolve(), runtime, upgrade_input=verify, owner_setup=args.owner_setup,
                          target_arch=args.arch)
