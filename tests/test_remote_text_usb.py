#!/usr/bin/env python3
"""Real host worker/font loader, failure paths and USB/OTA build contract. No devices."""
import importlib.util
import os
from pathlib import Path
import struct
import sys
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

def run(*args, **kw):
    return subprocess.run(args, cwd=ROOT, check=True, timeout=30, **kw)

with tempfile.TemporaryDirectory(prefix="hng-text-usb-") as tmp:
    d = Path(tmp)
    helper, fonts = d / "remote_bidi_v1", d / "remote_fonts_v1.bin"
    sanitize = ["-fsanitize=address,undefined"] if os.environ.get("TEXT_SANITIZE") else []
    run("cc", "-O2", *sanitize, "payload/source/remote_text_support/remote_bidi_v1.c", "-o", str(helper))
    run("cc", "-O2", "-Ipayload/source", "tools/hebrew/export_font.c", "-o", str(d / "export"))
    run(str(d / "export"), str(fonts))
    pristine_helper, pristine_fonts = helper.read_bytes(), fonts.read_bytes()
    flags = ["-O1", "-g", "-DHARMONY_EXTERNAL_TEXT", "-Ipayload/source",
             f'-DREMOTE_BIDI_PATH="{helper}"', f'-DREMOTE_FONT_PATH="{fonts}"',
             "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections"]
    sources = [f"payload/source/remote/{n}.c" for n in ("remote_fb", "remote_theme", "remote_i18n")]
    if os.environ.get("TEXT_SANITIZE"):
        flags += ["-fsanitize=address,undefined"]
    for name in ("hebrew", "text_external"):
        test_sources = sources
        extra_flags = []
        if name == "text_external":
            test_sources = [str(p.relative_to(ROOT)) for p in sorted((ROOT / "payload/source/remote").glob("*.c"))
                            if p.name != "remote_main.c"]
            test_sources += [f"payload/source/{n}.c" for n in ("remote_stock_icons", "cJSON", "sha256", "timezone_db",
                                                                     "remote_plugin_pkg")]
            extra_flags = ["-Wl,--wrap=ui_wall_time"]
        run("cc", *flags, *extra_flags, f"tests/test_remote_{name}.c", *test_sources, "-lpthread", "-lm", "-o", str(d / name))
    run(str(d / "hebrew"))
    run(str(d / "text_external"), "ready")
    malformed_glyph = bytearray(pristine_fonts)
    first_font = 16 + 4 * struct.unpack_from('<I', pristine_fonts, 12)[0]
    malformed_glyph[first_font + 8:first_font + 15] = bytes([255, 255, 0, 0, 255, 255, 255])
    # Missing/corrupt font files must not expose partial glyph pointers.
    for broken in (b"", pristine_fonts[:100], b"badmagic" + pristine_fonts[8:],
                   pristine_fonts[:12] + struct.pack("<I", 0xffffffff) + pristine_fonts[16:],
                   pristine_fonts + b"trailing", bytes(malformed_glyph)):
        fonts.write_bytes(broken)
        run(str(d / "text_external"), "missing")
    fonts.unlink()
    run(str(d / "text_external"), "missing")
    fonts.write_bytes(pristine_fonts)
    helper.unlink()
    run(str(d / "text_external"), "missing")
    # Invalid executable, incompatible handshake and a worker that stalls on startup.
    for script in (b"not an executable", b"#!/bin/sh\nprintf BAD!\n", b"#!/bin/sh\nexec sleep 10\n"):
        helper.write_bytes(script)
        helper.chmod(0o755)
        run(str(d / "text_external"), "missing")
    # Correct handshake followed by a stalled or invalid response disables the worker once.
    for response in ("time.sleep(10)", "sys.stdout.buffer.write(struct.pack('=I', 513)); sys.stdout.flush()"):
        helper.write_text(f"#!{sys.executable}\nimport sys,struct,time\nsys.stdout.buffer.write(struct.pack('=I',0x484e4701));sys.stdout.flush()\nsys.stdin.buffer.read(4)\n{response}\n")
        helper.chmod(0o755)
        run(str(d / "text_external"), "fails-after-start")
    helper.write_bytes(pristine_helper)
    helper.chmod(0o755)
    # The helper refuses oversized requests and exits on stdin EOF.
    for request in (struct.pack("=I", 513), struct.pack("=II", 1, 0xd800)):
        result = subprocess.run([str(helper), "--protocol-v1"], input=request, capture_output=True, timeout=3)
        assert result.returncode != 0
    result = subprocess.run([str(helper), "--protocol-v1"], input=b"", capture_output=True, timeout=3)
    assert result.returncode == 0 and result.stdout == struct.pack("=I", 0x484e4701)

# Deployment must require both assets and upload them before replacing the runtime.
spec = importlib.util.spec_from_file_location("deploy_remote_usb_test", ROOT / "remote/deploy_remote.py")
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
names = [p.name for p in mod.DEPLOY_FILES]
for name in ("remote_bidi_v1", "remote_fonts_v1.bin"):
    assert name in [p.name for p in mod.REQUIRED_FILES]
    assert names.index(name) < names.index("remote_ui")
build = (ROOT / "build/compile_all.sh").read_text()
assert "-DHARMONY_EXTERNAL_TEXT" in build
# The OTA staging uses an explicit allowlist: new USB assets must never be copied to it.
ota = build.split('echo "[-] Packaging remote_ui.ota.gz')[1].split('tar -czf')[0]
assert "remote_bidi" not in ota and "remote_fonts" not in ota
assert "remote_bidi_v1.c" in build and "export_font.c" in build
print("PASS: USB text support, failure bounds, protocol validation, deploy order and OTA exclusion")
