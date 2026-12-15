"""Validate the Windows Setup release on the read-only builder."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile
import zipfile

import package_setup as setup
import upgrade_runtime


# Only named PNGs from the same reviewed snapshot as the existing hotspot maps.
# Fetch-depth 0 includes the fork's iOS history, without checking out an app or running its code.
ART_COMMIT = "69616092d9e38f7f29c9ddaac235bac4549c10e7"
HANDSETS = ("harmony-950", "harmony-companion", "harmony-elite", "harmony-smart-control",
            "harmony-touch", "harmony-ultimate-home", "harmony-ultimate", "ps3-bd")


def product_images():
    files = {}
    for model in HANDSETS:
        name = model + ".png"
        obj = f"{ART_COMMIT}:app/gpui-ios/assets/products/{name}"
        png = subprocess.check_output(["git", "cat-file", "blob", obj],
                                      cwd=setup.DESKTOP, timeout=15)
        if not png.startswith(b"\x89PNG\r\n\x1a\n") or len(png) > 1_000_000:
            raise ValueError(f"Invalid product PNG: {name}")
        files[name] = png
    return files


def stage_photos(destination):
    files = product_images()
    destination.mkdir(exist_ok=True, parents=True)
    for name, png in files.items():
        (destination / name).write_bytes(png)
    print("Staged", len(files), "handsets from", ART_COMMIT)


def plan(ref):
    for number in [setup.VERSION, setup.HUB_VERSION]:
        if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", number):
            raise ValueError("Invalid release version")
    if ref.startswith("refs/tags/") and not re.fullmatch(
            rf"refs/tags/setup-v{re.escape(setup.VERSION)}-rc\.[1-9][0-9]*", ref):
        raise ValueError(f"Use a new tag matching setup-v{setup.VERSION}-rc.N")
    return {"firmware": setup.HUB_VERSION}


def verify_photos(executable):
    for name, data in product_images().items():
        if data not in executable:
            raise ValueError(f"Missing or different remote artwork: {name}")


def verify_public_setup(executable):
    # The UI and helper independently limit actions. Catch a packaging mix-up as well.
    if any(marker in executable for marker in (b"HNG_ROOT_CONFIRM", b"Convert and continue",
                                                b"Open the Hub for the install")):
        raise ValueError("Unexpected developer features in public Setup")
    verify_photos(executable)


def verify_exes(paths):
    script = r"""
$ErrorActionPreference = 'Stop'
$env:PSModulePath = "$PSHOME\Modules"
Import-Module Microsoft.PowerShell.Security
foreach ($path in ($env:HNG_CHECK_FILES -split "\n")) {
    $info = (Get-Item -LiteralPath $path).VersionInfo
    if ($info.ProductName -ne 'Harmony-NG' -or $info.OriginalFilename -ne (Split-Path $path -Leaf) -or
        $info.ProductVersion -ne $env:HNG_CHECK_VERSION -or $info.FileVersion -ne $env:HNG_CHECK_VERSION) {
        throw "Unexpected Windows version metadata on $path"
    }
    if ((Get-AuthenticodeSignature -LiteralPath $path).Status -ne 'NotSigned') {
        throw 'This channel accepts unsigned executables only. Never distribute a local test signature.'
    }
}
"""
    env = dict(os.environ, HNG_CHECK_FILES="\n".join(map(str, paths)), HNG_CHECK_VERSION=setup.VERSION + ".0")
    tool = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
    subprocess.run([tool, "-NoProfile", "-NonInteractive", "-Command", script], env=env, check=True, timeout=60)


def check(folder):
    name = f"Harmony-NG-Setup-{setup.VERSION}-windows-x64"
    archive = folder / f"{name}.zip"
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if (folder / f"{name}.zip.sha256").read_bytes() != f"{digest}  {archive.name}\n".encode():
        raise ValueError("Checksum mismatch")
    exes = ["Harmony-NG Setup.exe"]
    pins = upgrade_runtime.pins()
    remote_pins = upgrade_runtime.remote_pins()
    files = [
        *exes,
        "LICENSE",
        "Start Here.txt",
        *("Hub files/" + p for p in pins),
        *("Remote files/" + p for p in remote_pins),
    ]
    with zipfile.ZipFile(archive) as z, tempfile.TemporaryDirectory() as tmp:
        if sorted(z.namelist()) != sorted(f"{name}/{p}" for p in files) or z.testzip():
            raise ValueError("Unexpected ZIP contents")
        if z.read(f"{name}/Start Here.txt").decode("utf8").replace("\r\n", "\n") != setup.owner_guide():
            raise ValueError("Missing or incorrect owner key and unsigned preview notices")
        if z.read(f"{name}/LICENSE") != (setup.DESKTOP.parents[1] / "LICENSE").read_bytes():
            raise ValueError("Missing or altered project license")
        verify_public_setup(z.read(f"{name}/{exes[0]}"))
        for p, expected in pins.items():
            if hashlib.sha256(z.read(f"{name}/Hub files/{p}")).hexdigest() != expected:
                raise ValueError(f"Wrong payload at {p}")
        for p, expected in remote_pins.items():
            if hashlib.sha256(z.read(f"{name}/Remote files/{p}")).hexdigest() != expected:
                raise ValueError(f"Wrong remote payload at {p}")
        paths = []
        for exe in exes:
            file = Path(tmp) / exe
            file.write_bytes(z.read(f"{name}/{exe}"))
            paths.append(file)
        verify_exes(paths)
    return {"archive": archive.name, "digest": digest}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["plan", "photos", "check"])
    parser.add_argument("--folder", type=Path, default=Path("download"))
    args = parser.parse_args()
    if args.action == "photos":
        stage_photos(args.folder.resolve())
        raise SystemExit(0)
    result = plan(os.environ["GITHUB_REF"]) if args.action == "plan" else check(args.folder)
    for key, value in result.items():
        print(f"{key}={value}")
        if os.getenv("GITHUB_OUTPUT"):
            with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf8") as stream:
                print(f"{key}={value}", file=stream)
