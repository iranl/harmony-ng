"""Embed the exact, reviewed USB package into a self-contained host helper."""
import argparse
from hashlib import sha256
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib
import urllib.request
import zipfile
import io

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
VERSION = (HERE.parent / "assets/hub-version.txt").read_text().strip()
REMOTE_SHA = "e1464ee5e2be1c620a66bcfadb92c16ffdfec50ceedfa383a1d16b7d4bfd17fb"
REMOTE_URL = (f"https://github.com/avias8/harmony-ng/releases/download/hub-v{VERSION}/"
              f"harmony-remote-v{VERSION}.zip")


def windows_version(version):
    """PyInstaller version resource matching the native Windows Setup application."""
    parts = tuple(int(field) for field in version.split("-", 1)[0].split("+", 1)[0].split("."))
    if len(parts) != 3 or any(v < 0 or v > 65535 for v in parts):
        raise ValueError("Expected a three-part Setup version")
    numeric = (*parts, 0)
    text = ".".join(map(str, numeric))
    return f"""VSVersionInfo(
      ffi=FixedFileInfo(filevers={numeric}, prodvers={numeric}),
      kids=[StringFileInfo([StringTable('040904B0', [
        StringStruct('ProductName', 'Harmony-NG'),
        StringStruct('ProductVersion', '{text}'),
        StringStruct('FileVersion', '{text}'),
        StringStruct('FileDescription', 'Harmony-NG Remote Helper'),
        StringStruct('InternalName', 'hng-remote'),
        StringStruct('OriginalFilename', 'hng-remote.exe')])]),
        VarFileInfo([VarStruct('Translation', [1033, 1200])])])"""


def build(data, *, upgrade_only=False, target_arch=None):
    if sha256(data).hexdigest() != REMOTE_SHA:
        raise ValueError("Remote ZIP checksum mismatch")
    dest = HERE.parent / "target" / ("upgrade-helper" if upgrade_only else "remote")
    dest.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        content = Path(tmp) / "runtime"
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            if z.read("VERSION").decode().strip() != VERSION or z.read("bin/platform").strip() != b"v4":
                raise ValueError("Wrong remote version or platform")
            z.extractall(content)
        platform_args = []
        if sys.platform == "win32":
            cargo = tomllib.loads((ROOT / "app/desktop/Cargo.toml").read_text("utf8"))
            resource = Path(tmp) / "version.txt"
            resource.write_text(windows_version(cargo["package"]["version"]), encoding="utf8")
            platform_args = ["--version-file", str(resource)]
        elif sys.platform == "darwin" and target_arch:
            if target_arch not in {"arm64", "x86_64"}:
                raise ValueError("Expected macOS arch arm64 or x86_64")
            platform_args = ["--target-arch", target_arch]
        subprocess.run([sys.executable, "-m", "PyInstaller", "--onefile", "--noconfirm", *platform_args,
                        "--name", "hng-remote", "--paths", str(ROOT), "--paths", str(ROOT / "tools"),
                        "--paths", str(ROOT / "remote"), "--distpath", str(dest),
                        "--add-data", f"{content}:.", str(HERE / ("remote_update.py" if upgrade_only else "remote_install.py"))], cwd=tmp, check=True)
    binary = dest / ("hng-remote.exe" if sys.platform == "win32" else "hng-remote")
    if sys.platform == "darwin" and target_arch:
        actual = subprocess.check_output(["lipo", "-archs", str(binary)], text=True).strip()
        if actual != target_arch:
            raise RuntimeError(f"Expected {target_arch} hng-remote binary, got '{actual}'")
    if not (sys.platform == "darwin" and target_arch == "x86_64"):
        subprocess.run([binary, "bundle"], timeout=60, check=True)
    digest = sha256(binary.read_bytes()).hexdigest()
    (dest / "sha256").write_text(digest, encoding="ascii")
    print("Remote helper ready", VERSION, digest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--remote-zip", type=Path)
    parser.add_argument("--upgrade-only", action="store_true")
    parser.add_argument("--target-arch", choices=["arm64", "x86_64"])
    args = parser.parse_args()
    if args.remote_zip:
        build(args.remote_zip.read_bytes(), upgrade_only=args.upgrade_only, target_arch=args.target_arch)
    else:
        with urllib.request.urlopen(REMOTE_URL, timeout=90) as response:
            build(response.read(), upgrade_only=args.upgrade_only, target_arch=args.target_arch)
