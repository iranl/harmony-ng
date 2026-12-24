#!/usr/bin/env python3
"""Pack the graphical installer (app/installer) as one portable archive per system.

    python scripts/package_installer.py build --target windows-x64 --label v4.0.0 \\
        --app app/target/release/hng-installer.exe --payload payload --out dist
    python scripts/package_installer.py check dist/harmony-ng-installer-v4.0.0-windows-x64.zip --target windows-x64

The archive holds one folder, harmony-ng-installer-<label>-<target>, with the app, a Python of its
own (python-build-standalone, pinned below by version and SHA-256) in python/, and the payload: the
Hub release bundle as is, with the remote bundle in remote/, so that tools/install_hub.py and
remote/deploy_remote.py run from it unchanged. On macOS that tree is inside the app, in
Contents/Resources/harmony-ng: an app opened from a download runs from a random read-only copy
(App Translocation) that has nothing of what lay beside it. The app finds it there
(app/installer/src-tauri/src/locate.rs). Nothing is installed: the user unpacks and opens the app.

The programs the tools run that a system may lack come along, each in its own folder with its
licence and a SOURCE.txt (COMPONENTS): 7-Zip for the remote firmware's icons, and on Windows the
OpenSSH client, which the app puts at the end of PATH (a system one comes first).

check unpacks an archive, runs both scripts' --help and each component with the bundled Python,
and checks that the tools keep their backups out of the archive.
"""

from __future__ import annotations

import argparse
import hashlib
import http.client
import pathlib
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from dataclasses import dataclass

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
from backup_location import PORTABLE_MARKER  # noqa: E402

PYTHON_RELEASE = "20261215"
PYTHON_VERSION = "3.13.18"
PYTHON_URL = ("https://github.com/astral-sh/python-build-standalone/releases/download/"
              "{release}/cpython-{version}%2B{release}-{triple}-install_only_stripped.tar.gz")
# The folder of the macOS app that holds the bundle (MACOS_BUNDLE in locate.rs)
MACOS_BUNDLE = "harmony-ng"
# A download cut by the network (a refused or dropped connection, a timeout, a 5xx or 429) is tried
# again FETCH_TRIES times in all, FETCH_PAUSE s apart, then doubled; any other HTTP error at once
FETCH_TRIES = 4
FETCH_PAUSE = 5.0


@dataclass(frozen=True)
class Target:
    name: str           # in the archive's name
    triple: str         # python-build-standalone's name for the system
    python_sha256: str  # of its install_only_stripped archive
    app_name: str       # the app's name in the archive ("" for the macOS .app, which keeps its own)
    title: str          # the system, in the release notes

    @property
    def archive_suffix(self) -> str:
        return ".tar.gz" if self.triple.endswith("linux-gnu") else ".zip"

    def folder(self, label: str) -> str:
        """The archive's one folder; the archive is named after it, with archive_suffix."""
        return f"harmony-ng-installer-{label}-{self.name}"

    @property
    def macos(self) -> bool:
        return self.triple.endswith("apple-darwin")

    @property
    def windows(self) -> bool:
        return "windows" in self.triple


TARGETS = {t.name: t for t in (
    Target("windows-x64", "x86_64-pc-windows-msvc",
           "8eeb270d51cc9cd544cb6c314719f170b251859b61016ec7915494d016ef5932", "Harmony-NG-Installer.exe",
           "Windows 10 and 11 (x64)"),
    Target("macos-arm64", "aarch64-apple-darwin",
           "d48c41b0e03bb060c3a87e18b00e4b1947671fb0286fa6c9066e1637f40c82c8", "", "macOS, Apple silicon"),
    Target("macos-x64", "x86_64-apple-darwin",
           "f42a1c210e73a27dcbecb5bafc0ef6733b5d9f2606c73fc714ecef3e3428cfc0", "", "macOS, Intel"),
    Target("linux-x64", "x86_64-unknown-linux-gnu",
           "ff74eb4cbfedf13968cb04545b4626bbcd1c05bf976f7dbaa625cb5143ef44b7", "Harmony-NG-Installer.AppImage",
           "Linux (x64)"),
)}

# What the host tools never use, removed from python/ (Windows has Lib/, the others lib/python3.x/):
# headers, Tk, IDLE, pip, the test suite. About a third of the size.
_STDLIB_UNUSED = ("idlelib", "tkinter", "turtledemo", "turtle.py", "ensurepip", "test", "site-packages/pip*")
TRIM = (
    "include", "share", "libs", "tcl", "Scripts",
    "bin/idle3*", "bin/pip*", "bin/pydoc3*", "bin/python3*-config",
    # Tcl/Tk's versioned folders: "lib/thread*" would also take Windows' Lib/threading.py
    "lib/pkgconfig", "lib/tcl[0-9]*", "lib/tk[0-9]*", "lib/itcl[0-9]*", "lib/thread[0-9]*", "lib/libtcl*",
    "lib/python3.*/config-3.*",
    "lib/python3.*/lib-dynload/_tkinter*", "lib/python3.*/lib-dynload/_test*", "lib/python3.*/lib-dynload/_xxtestfuzz*",
    "DLLs/_tkinter.pyd", "DLLs/tcl*.dll", "DLLs/tk*.dll", "DLLs/_test*.pyd",
    *(f"{lib}/{name}" for lib in ("lib/python3.*", "Lib") for name in _STDLIB_UNUSED),
)


@dataclass(frozen=True)
class Download:
    url: str
    sha256: str

    @property
    def file_name(self) -> str:
        return urllib.parse.unquote(self.url.rsplit("/", 1)[1])


@dataclass(frozen=True)
class Component:
    """A program the tools run, in its own folder of the bundle with its licence."""
    folder: str
    title: str                          # name and version
    licence: str
    download: Download
    files: tuple[tuple[str, str], ...]  # (in the download, in folder)
    probe: tuple[str, ...]              # a file of folder and its arguments: shows it runs
    expect: str                         # in what the probe prints
    why: str
    via: Download | None = None         # the extractor of a self-extracting download


SEVEN_ZIP = "https://github.com/ip7z/7zip/releases/download/26.06/"
SEVEN_ZIP_WHY = "unpacks the remote firmware for the 1,350 Logitech icons (tools/harmony_firmware.py)"
SEVEN_ZIP_LICENCE = "GNU LGPL 2.1 or later, unRAR restriction (License.txt)"
SEVEN_ZIP_TEXTS = (("License.txt", "License.txt"), ("readme.txt", "readme.txt"))


def seven_zip_unix(archive: str, sha: str, binary: str) -> Component:
    return Component("7zip", "7-Zip 26.06", SEVEN_ZIP_LICENCE, Download(SEVEN_ZIP + archive, sha),
                     ((binary, "7zz"), *SEVEN_ZIP_TEXTS), ("7zz", "i"), "SquashFS", SEVEN_ZIP_WHY)


COMPONENTS: dict[str, tuple[Component, ...]] = {
    # 7zzs: the static build, for any glibc
    "linux-x64": (seven_zip_unix("7z2606-linux-x64.tar.xz",
                                 "2b539cf067b2ad48e1baa5093dbaa8818b73542d1222a0ffde9dc5f2922ea62e", "7zzs"),),
    "macos-arm64": (seven_zip_unix("7z2606-mac.tar.xz",
                                   "b6f17920b4240940461dac8ef4009891881ac44d2a5ead625ede2ec8472185dd", "7zz"),),
    "macos-x64": (seven_zip_unix("7z2606-mac-x64.tar.xz",
                                 "3af68b124052da7fc2a246c96b0bea6a68bfee389baa788f4cead1a133445586", "7zz"),),
    "windows-x64": (
        # The installer is a 7z archive: 7zr.exe unpacks it, nothing is installed
        Component("7zip", "7-Zip 26.06", SEVEN_ZIP_LICENCE,
                  Download(SEVEN_ZIP + "7z2606-x64.exe", "9b697f65ecc2d9b0152f5ee96d72dde522a7827690349d9307935dacf40f42ec"),
                  (("7z.exe", "7z.exe"), ("7z.dll", "7z.dll"), *SEVEN_ZIP_TEXTS), ("7z.exe", "i"), "SquashFS",
                  SEVEN_ZIP_WHY,
                  via=Download(SEVEN_ZIP + "7zr.exe", "e80db2dad715a6c5adabe292d31ed54e11f4e9b99ca349827b50573b175891bc")),
        Component("openssh", "Win32-OpenSSH 10.4.0.0p1 (published as Preview)", "BSD-style, OpenSSH's (LICENSE.txt, NOTICE.txt)",
                  Download("https://github.com/PowerShell/Win32-OpenSSH/releases/download/10.4.0.0p1-Preview/"
                           "OpenSSH-Win64.zip", "b67ff8becd203502190ec42ac7787c24c2cd3325ed7700485fe7a1c83d2a7957"),
                  tuple((f"OpenSSH-Win64/{name}", name) for name in
                        ("ssh.exe", "scp.exe", "ssh-keygen.exe", "libcrypto.dll", "LICENSE.txt", "NOTICE.txt")),
                  ("ssh.exe", "-V"), "OpenSSH",
                  "ssh, scp and ssh-keygen reach the Hub and the remotes; Windows' optional OpenSSH Client may be "
                  "missing (LTSC, Server, removed); used only when PATH has none"),
    ),
}


def python_download(target: Target) -> Download:
    return Download(PYTHON_URL.format(release=PYTHON_RELEASE, version=PYTHON_VERSION, triple=target.triple),
                    target.python_sha256)


def sha256(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def verify(path: pathlib.Path, expected: str) -> None:
    actual = sha256(path)
    if actual != expected:
        raise SystemExit(f"Error: {path} has SHA-256 {actual}, expected {expected}")


def fetch(download: Download, cache: pathlib.Path) -> pathlib.Path:
    """A pinned download, into cache unless it is there; checked either way."""
    path = cache / download.file_name
    if not path.is_file():
        cache.mkdir(parents=True, exist_ok=True)
        part = path.with_name(path.name + ".part")
        for attempt in range(1, FETCH_TRIES + 1):
            try:
                with urllib.request.urlopen(download.url, timeout=120) as response, part.open("wb") as f:
                    shutil.copyfileobj(response, f)
                break
            except (OSError, http.client.HTTPException) as e:   # URLError and HTTPError are OSErrors
                refused = isinstance(e, urllib.error.HTTPError) and e.code < 500 and e.code != 429
                if refused or attempt == FETCH_TRIES:
                    raise
                pause = FETCH_PAUSE * 2 ** (attempt - 1)
                print(f"[!] {download.url}: {e}; trying again in {pause:g} s", file=sys.stderr)
                time.sleep(pause)
        part.replace(path)
    verify(path, download.sha256)
    return path


def unpack_python(archive: pathlib.Path, target: Target, bundle: pathlib.Path) -> pathlib.Path:
    """The archive's python/ folder in bundle, without what TRIM names, with a note of its source."""
    with tarfile.open(archive) as tar:
        tar.extractall(bundle, filter="data")
    python = bundle / "python"
    for pattern in TRIM:
        for path in python.glob(pattern, case_sensitive=True):
            if path.is_dir() and not path.is_symlink():
                shutil.rmtree(path)
            else:
                path.unlink()
    (python / "SOURCE.txt").write_text(
        f"CPython {PYTHON_VERSION} from python-build-standalone {PYTHON_RELEASE}, for the Harmony-NG installer\n"
        f"{python_download(target).url}\n"
        f"SHA-256 {sha256(archive)}\n"
        "Without IDLE, Tk, pip, the headers and the test suite.\n"
        "Licences: CPython's in LICENSE.txt (Windows) or lib/python3.13/LICENSE.txt; those of the libraries it is\n"
        "built with: https://gregoryszorc.com/docs/python-build-standalone/main/running.html#licensing\n",
        encoding="utf-8", newline="\n")
    return python


def write_source(folder: pathlib.Path, title: str, download: Download, licence: str) -> None:
    (folder / "SOURCE.txt").write_text(
        f"{title}, for the Harmony-NG installer\n{download.url}\nSHA-256 {download.sha256}\nLicence: {licence}\n",
        encoding="utf-8", newline="\n")


def unpack_component(component: Component, archive: pathlib.Path, via: pathlib.Path | None,
                     bundle: pathlib.Path) -> pathlib.Path:
    """The files of component in its folder of bundle, modes kept, with SOURCE.txt."""
    with tempfile.TemporaryDirectory() as tmp:
        work = pathlib.Path(tmp)
        if via:
            subprocess.run([str(via), "x", f"-o{work}", "-y", str(archive)], check=True, capture_output=True)
        elif archive.name.endswith(".zip"):
            with zipfile.ZipFile(archive) as z:
                z.extractall(work)
        else:
            with tarfile.open(archive) as tar:
                tar.extractall(work, filter="data")
        folder = bundle / component.folder
        folder.mkdir()
        for member, name in component.files:
            shutil.copy2(work / member, folder / name)
    write_source(folder, component.title, component.download, component.licence)
    return folder


def mark_portable(bundle: pathlib.Path) -> None:
    """The marker of both bundles that sends the tools' backups out of the archive (PORTABLE_MARKER
    in tools/backup_location.py)."""
    for root in (bundle, bundle / "remote"):
        if root.is_dir():
            (root / PORTABLE_MARKER).write_text(
                "Unpacked from the Harmony-NG installer app's archive: the tools keep their backups in\n"
                "~/.local/state/harmony-ng/backups ($XDG_STATE_HOME/harmony-ng/backups), not in this folder.\n",
                encoding="utf-8", newline="\n")


def bundle_dir(top: pathlib.Path, target: Target, app: pathlib.Path) -> pathlib.Path:
    """Where the payload and python/ go: the archive's folder, or the macOS app's Resources."""
    return top / app.name / "Contents" / "Resources" / MACOS_BUNDLE if target.macos else top


# A component and its fetched download and extractor
Fetched = tuple[Component, pathlib.Path, pathlib.Path | None]


def stage(target: Target, label: str, app: pathlib.Path, payload: pathlib.Path,
          python_archive: pathlib.Path, out: pathlib.Path, components: tuple[Fetched, ...] = ()) -> pathlib.Path:
    """The archive's folder in out: the app, the payload, python/ and the components laid out for target."""
    top = out / target.folder(label)
    if top.exists():
        raise SystemExit(f"Error: {top} exists already")
    top.mkdir(parents=True)
    if target.macos:
        if app.suffix != ".app" or not app.is_dir():
            raise SystemExit(f"Error: {app} is not a macOS .app")
        shutil.copytree(app, top / app.name)
    else:
        if not app.is_file():
            raise SystemExit(f"Error: {app} is not a file")
        shutil.copy2(app, top / target.app_name)
    bundle = bundle_dir(top, target, app)
    if not (payload / "tools" / "install_hub.py").is_file():
        raise SystemExit(f"Error: {payload} has no tools/install_hub.py")
    shutil.copytree(payload, bundle, dirs_exist_ok=True)
    mark_portable(bundle)
    unpack_python(python_archive, target, bundle)
    for component, archive, via in components:
        unpack_component(component, archive, via, bundle)
    return top


def sign_macos(top: pathlib.Path) -> None:
    """Adding the bundle to the app broke its seal: sign it again, ad hoc (no identity)."""
    for app in top.glob("*.app"):
        subprocess.run(["codesign", "--force", "--deep", "--sign", "-", str(app)], check=True)
        subprocess.run(["codesign", "--verify", "--deep", "--strict", str(app)], check=True)


def pack(top: pathlib.Path, target: Target) -> pathlib.Path:
    """top as a zip (Windows, macOS) or a tar.gz (Linux), beside it; links and modes kept."""
    archive = top.with_name(top.name + target.archive_suffix)
    if target.macos:
        # ditto keeps the links of the app and of python/, and the modes
        subprocess.run(["ditto", "-c", "-k", "--keepParent", str(top), str(archive)], check=True)
    elif target.windows:
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9,
                             strict_timestamps=False) as z:
            for path in sorted(top.rglob("*")):
                z.write(path, path.relative_to(top.parent).as_posix())
    else:
        with tarfile.open(archive, "w:gz", compresslevel=9) as tar:
            tar.add(top, top.name)
    return archive


def unpack(archive: pathlib.Path, target: Target, dest: pathlib.Path) -> pathlib.Path:
    """The archive's one folder, unpacked into dest."""
    if target.macos:
        subprocess.run(["ditto", "-x", "-k", str(archive), str(dest)], check=True)
    elif target.windows:
        with zipfile.ZipFile(archive) as z:
            z.extractall(dest)
    else:
        with tarfile.open(archive) as tar:
            tar.extractall(dest, filter="data")
    folders = list(dest.iterdir())
    if len(folders) != 1 or not folders[0].is_dir():
        raise SystemExit(f"Error: {archive} does not hold one folder: {[p.name for p in folders]}")
    return folders[0]


def bundled_python(bundle: pathlib.Path, target: Target) -> pathlib.Path:
    """The Python the app runs (bundled_python in locate.rs)."""
    return bundle / "python" / ("python.exe" if target.windows else "bin/python3")


# Modules the host tools import only on some paths (certificates, USB, archives, the firmware
# catalogue): the trimmed Python must still have them
LATE_IMPORTS = "import ssl, ctypes, hashlib, tarfile, zipfile, urllib.request, xml.etree.ElementTree, concurrent.futures"


# The scripts the check starts, each the first of its places that exists: the remote installer is in
# remote/tools/ of a release, in tools/ when a pull request packs the repository (installer-app.yml)
STARTED = (("tools/install_hub.py",), ("tools/diagnose.py",),
           ("remote/tools/install_remote.py", "tools/install_remote.py"), ("remote/deploy_remote.py",))

# The backups folder of a Hub tool and of a remote tool, as each computes it from where it is
BACKUP_PROBE = "import sys; sys.path.insert(0, sys.argv[1]); print(__import__(sys.argv[2]).backup_folder())"
BACKUP_TOOLS = ("tools/root_hub_usb.py", "remote/tools/setup_remote.py", "remote/setup_remote.py")


def run(python: pathlib.Path, args: list[str], cwd: pathlib.Path, what: str) -> str:
    """The output of python with args; an error naming what failed."""
    res = subprocess.run([str(python), "-I", *args], cwd=cwd, capture_output=True, text=True, timeout=120)
    if res.returncode:
        raise SystemExit(f"Error: {what} failed with the bundled Python ({res.returncode}):\n{res.stderr}")
    return res.stdout


def check_backups(python: pathlib.Path, bundle: pathlib.Path, top: pathlib.Path) -> None:
    """The tools keep their backups out of the unpacked archive (the PORTABLE markers)."""
    tools = [bundle / name for name in BACKUP_TOOLS if (bundle / name).is_file()]
    if len(tools) != 2:
        raise SystemExit(f"Error: expected a Hub and a remote tool with backups, found {tools}")
    for tool in tools:
        folder = pathlib.Path(run(python, ["-c", BACKUP_PROBE, str(tool.parent), tool.stem], bundle,
                                  f"{tool.name}'s backup folder").strip())
        if folder.resolve().is_relative_to(top.resolve()):
            raise SystemExit(f"Error: {tool.relative_to(bundle)} keeps its backups in the archive: {folder}")
        print(f"[+] {tool.relative_to(bundle)} keeps its backups in {folder}")


def check_components(target: Target, bundle: pathlib.Path) -> None:
    """Each component runs on this system: what its probe prints names what the tools need."""
    for component in COMPONENTS[target.name]:
        program, *args = component.probe
        res = subprocess.run([str(bundle / component.folder / program), *args], capture_output=True, text=True,
                             timeout=60)
        if res.returncode or component.expect not in res.stdout + res.stderr:
            raise SystemExit(f"Error: {component.title} did not run ({res.returncode}), or printed no "
                             f"{component.expect}:\n{res.stdout}{res.stderr}")
        print(f"[+] {component.title} runs from {component.folder}/")


# Files a step that needs administrator rights takes from the bundle, where the tools look for them:
# the Windows USB network driver of the remotes, beside the folder of the script that installs it,
# and the Linux udev rule for USB access
SYSTEM_FILES = {
    "windows-x64": ("setup_remote_driver.ps1", "../drivers/windows/rndis/rndis.inf"),
    "linux-x64": ("install_hub.py", "udev/60-harmony.rules"),
}


def check_system_files(target: Target, bundle: pathlib.Path) -> None:
    if target.name not in SYSTEM_FILES:
        return
    script, wanted = SYSTEM_FILES[target.name]
    found = [path for path in bundle.rglob(script) if (path.parent / wanted).is_file()]
    if not found:
        raise SystemExit(f"Error: no {script} in the archive has {wanted} beside it")
    print(f"[+] {found[0].relative_to(bundle)} finds {wanted}")


def check(archive: pathlib.Path, target: Target) -> None:
    """Unpack archive and start the installers and the remote deploy with its Python: they find their
    files there, and keep their backups elsewhere."""
    with tempfile.TemporaryDirectory() as tmp:
        top = unpack(archive, target, pathlib.Path(tmp))
        apps = list(top.glob("*.app")) if target.macos else [top / target.app_name]
        if len(apps) != 1 or not apps[0].exists():
            raise SystemExit(f"Error: {archive} holds no app")
        bundle = bundle_dir(top, target, apps[0])
        python = bundled_python(bundle, target)
        run(python, ["-c", LATE_IMPORTS], bundle, "importing the modules the tools use")
        for candidates in STARTED:
            script = next((name for name in candidates if (bundle / name).is_file()), candidates[0])
            if "usage:" not in run(python, [str(bundle / script), "--help"], bundle, f"{script} --help"):
                raise SystemExit(f"Error: {script} --help printed no usage")
            print(f"[+] {script} starts with {python.relative_to(top)}")
        check_backups(python, bundle, top)
        check_components(target, bundle)
        check_system_files(target, bundle)


def main() -> int:
    ap = argparse.ArgumentParser(description="Pack the graphical installer as a portable archive")
    sub = ap.add_subparsers(dest="command", required=True)
    build = sub.add_parser("build", help="stage and pack one archive")
    build.add_argument("--target", choices=TARGETS, required=True)
    build.add_argument("--label", required=True, help="the archive's version part, e.g. v4.0.0")
    build.add_argument("--app", type=pathlib.Path, required=True, help="the built app: .exe, .AppImage or .app")
    build.add_argument("--payload", type=pathlib.Path, required=True, help="the Hub bundle, with the remote's in remote/")
    build.add_argument("--out", type=pathlib.Path, required=True)
    build.add_argument("--cache", type=pathlib.Path, help="where the downloads go (default: --out)")
    chk = sub.add_parser("check", help="unpack an archive and start its scripts")
    chk.add_argument("archive", type=pathlib.Path)
    chk.add_argument("--target", choices=TARGETS, required=True)
    a = ap.parse_args()
    target = TARGETS[a.target]
    if a.command == "check":
        check(a.archive, target)
        return 0
    with tempfile.TemporaryDirectory() as tmp:
        cache = a.cache or a.out
        components = tuple((c, fetch(c.download, cache), c.via and fetch(c.via, cache))
                           for c in COMPONENTS[target.name])
        top = stage(target, a.label, a.app, a.payload, fetch(python_download(target), cache), pathlib.Path(tmp),
                    components)
        if target.macos:
            sign_macos(top)
        archive = pack(top, target)
        a.out.mkdir(parents=True, exist_ok=True)
        final = shutil.move(archive, a.out / archive.name)
    print(f"[+] {final}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
