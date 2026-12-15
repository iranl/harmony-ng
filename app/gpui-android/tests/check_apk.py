"""Check a signed suite APK against its selected runtime, including both firmware inventories.

Run with Python 3.11+ after suite.ps1 verifies the signature and ZIP alignment.
This independent readback never opens a network connection or writes to a Hub.
"""
import argparse
import hashlib
import io
import json
from pathlib import Path
import re
import struct
import sys
import zipfile

APP = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(APP.parent / "desktop/scripts"))
import upgrade_runtime as runtime  # noqa: E402


def check(valid, reason):
    if not valid:
        raise ValueError(reason)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def native(data, abi):
    check(data[:6] == b"\x7fELF\x02\x01", "Expected a 64-bit little-endian ELF")
    check(struct.unpack_from("<H", data, 18)[0] == {"arm64-v8a": 183, "x86_64": 62}[abi], "Wrong ABI")
    offset = struct.unpack_from("<Q", data, 32)[0]
    entry, count = struct.unpack_from("<HH", data, 54)
    segments = 0
    for n in range(count):
        kind, flags, start, va, _, size, _, alignment = struct.unpack_from("<II6Q", data, offset + n * entry)
        if kind == 1:
            check(alignment >= 16384 and start % 16384 == va % 16384, "Misaligned LOAD segment")
            check(start + size <= len(data) and flags & 3 != 3, "Invalid or writable executable LOAD segment")
            segments += 1
    check(segments >= 2, "Missing program headers")
    check(b"ANativeActivity_onCreate\0" in data, "Missing NativeActivity entrypoint")
    check(not re.search(rb"(?i)[a-z]:[\\/]Users[\\/][^\\/\0]{1,100}[\\/]", data), "Local user path in native code")
    check(b"Harmony Workspace" not in data, "Local build path in native code")
    return segments


def read_exact(data, pins):
    """Read only names from source control, and never extract incoming paths."""
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        check(sorted(archive.namelist()) == sorted(pins), "Unexpected, duplicate or missing files")
        for name, expected in pins.items():
            item = archive.getinfo(name)
            check(item.file_size <= 32 << 20 and sha(archive.read(name)) == expected,
                  f"Unexpected firmware bytes in {name}")
        return archive.read("remote.zip") if "remote.zip" in pins else None


def payload(archive, desktop):
    if desktop:
        check(sha(archive) == "1f39a45aed4d9bcb5c606ebfe65cc991a08375041a8f53a0e093b389475de4cc",
              "Expected the published desktop runtime")
        runtime.unpack_remote(runtime.verify(archive), None)
        return runtime.setup.HUB_VERSION, runtime.pins(), runtime.remote_pins(), runtime.REMOTE_SHA
    root = APP / "firmware/v4.0.3"
    review = json.loads((root / "review.json").read_bytes())
    check(review["version"] == "4.0.3" and sha(archive) == review["runtime_sha256"],
          "Expected the reviewed 4.0.3 runtime")
    hub, remote = ({n: d for n, d in json.loads((root / (k + "-files.json")).read_bytes()).items()
                    if not n.endswith(".py")} for k in ("hub", "remote"))
    check(len(hub) == review["hub_files"] and len(remote) == review["touchscreen_files"],
          "Unexpected inventory size")
    touch = read_exact(archive, {**hub, "remote.zip": review["remote_sha256"]})
    read_exact(touch, remote)
    return review["version"], hub, remote, review["remote_sha256"]


def verify(path, desktop=False):
    blob = path.read_bytes()
    expected = path.with_suffix(".apk.sha256").read_text().split()
    check(expected == [sha(blob), path.name], "APK digest or filename mismatch")
    with zipfile.ZipFile(io.BytesIO(blob)) as z:
        names = z.namelist()
        check(len(names) == len(set(names)) and z.testzip() is None, "Invalid APK members")
        libs = [name for name in names if name.startswith("lib/")]
        check(len(libs) == 1 and re.fullmatch(r"lib/(arm64-v8a|x86_64)/libhng_quest\.so", libs[0]), "Unexpected libraries")
        abi = libs[0].split("/")[1]
        allowed = {"AndroidManifest.xml", "classes.dex", "resources.arsc", "assets/hub.zip",
                   "assets/hub-pins.json", "res/drawable-nodpi-v4/launcher.png", libs[0]}
        check({n for n in names if not n.startswith("META-INF/")} == allowed, "Unexpected application contents")
        check(not any("probe" in n.lower() for n in names) and b"Lproof/Probe;" not in z.read("classes.dex"),
              "Instrumented APK")
        archive = z.read("assets/hub.zip")
        version, hub, remote, touch_digest = payload(archive, desktop)
        check(json.loads(z.read("assets/hub-pins.json")) == hub, "Incorrect Hub inventory")
        version_digest = sha((version + "\n").encode())
        check(hub["VERSION"] == remote["VERSION"] == version_digest, "Mixed firmware versions")
        library = z.read(libs[0])
        record = APP / ("firmware/desktop.json" if desktop else "firmware/v4.0.3/review.json")
        record_bytes = record.read_bytes().replace(b"\r\n", b"\n")
        check(hub["bin/hub_daemon"].encode() in library and touch_digest.encode() in library
              and (record_bytes in library or record_bytes.replace(b"\n", b"\r\n") in library),
              "Compiled Hub and touchscreen pins differ from the packaged assets")
        segments = native(library, abi)
    return dict(file=path.name, size=len(blob), sha256=sha(blob), abi=abi, native_sha256=sha(library),
                aligned_segments=segments, version=runtime.setup.VERSION, firmware=version,
                runtime_sha256=sha(archive), hub_files=len(hub), touchscreen_files=len(remote))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--desktop-runtime", action="store_true", help="Expect the 4.0.2 desktop bundle")
    parser.add_argument("apk", nargs="+", type=Path)
    args = parser.parse_args()
    for apk in args.apk:
        print(json.dumps(verify(apk, args.desktop_runtime), indent=2))
