#!/usr/bin/env python3
"""payload/scripts/update.sh platform_guard: the update refuses to install Hub binaries of another
platform (v4-time64, uClibc-ng 1.0.59's 64-bit time_t, breaks the ABI against v4) unless the
bundle also carries the matching kernel6 system images (K6=1). The function runs alone in a
harness: TMPDIR/manifest.json is the signed manifest, /rom/etc/harmony/platform the running root
file system's platform (moved into a temp root), $K6 says a system image is staged.
"""

from __future__ import annotations

import os
import pathlib
import re
import subprocess
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "update.sh"


def guard_text() -> str:
    text = SCRIPT.read_text()
    m = re.search(r"^platform_guard\(\) \{\n.*?^\}\n", text, re.S | re.M)
    assert m, "platform_guard not found in update.sh"
    return m.group(0)


class PlatformGuard(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        (self.root / "rom" / "etc" / "harmony").mkdir(parents=True)
        (self.root / "tmpdir").mkdir()
        # relative paths + cwd=root: avoids backslash issues with a Windows temp path under sh
        func = guard_text().replace("/rom/etc/", "rom/etc/")
        self.harness = self.root / "harness.sh"
        # as update.sh sets them before platform_guard (ROM_PLATFORM: the running root's mark, none: v4)
        head = ("TMPDIR='tmpdir'\nSTAGE_DIR='stage'\nLOCAL_VER=4.0.0\n"
                "ROM_PLATFORM=$(tr -d '\\r\\n ' 2>/dev/null < rom/etc/harmony/platform)\n"
                '[ -n "$ROM_PLATFORM" ] || ROM_PLATFORM=v4\n')
        self.harness.write_text(f"{head}{func}\nplatform_guard\necho \"rc=$?\"\n")

    def run_guard(self, *, manifest: str, running: str | None, k6: str) -> str:
        (self.root / "tmpdir" / "manifest.json").write_text(manifest)
        marker = self.root / "rom" / "etc" / "harmony" / "platform"
        if running is None:
            marker.unlink(missing_ok=True)
        else:
            marker.write_text(running + "\n")
        e = dict(os.environ, PATH="/usr/bin:/bin", K6=k6)
        return subprocess.run(["sh", "harness.sh"], cwd=str(self.root), env=e,
                              capture_output=True, text=True, timeout=30).stdout

    def test_same_platform_allowed(self):
        out = self.run_guard(manifest='{"platform": "v4-time64"}', running="v4-time64", k6="0")
        self.assertIn("rc=0", out)

    def test_mismatch_without_system_image_refused(self):
        out = self.run_guard(manifest='{"platform": "v4-time64"}', running="v4", k6="0")
        self.assertIn("rc=1", out)
        self.assertIn("platform", out)

    def test_mismatch_with_system_image_allowed(self):
        out = self.run_guard(manifest='{"platform": "v4-time64"}', running="v4", k6="1")
        self.assertIn("rc=0", out)

    def test_no_marker_and_no_field_is_v4_on_v4(self):
        # old root file system (no marker: v4) and old bundle (no field: v4): no change
        out = self.run_guard(manifest='{"files": {}}', running=None, k6="0")
        self.assertIn("rc=0", out)

    def test_v4_binaries_on_a_time64_rootfs_refused(self):
        out = self.run_guard(manifest='{"platform": "v4", "files": {}}', running="v4-time64", k6="0")
        self.assertIn("rc=1", out)


if __name__ == "__main__":
    unittest.main()
