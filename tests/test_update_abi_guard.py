#!/usr/bin/env python3
"""payload/scripts/update.sh abi_guard: the update refuses to install Hub binaries of another
C-library ABI (uClibc-ng 1.0.59's 64-bit time_t breaks the ABI against 1.0.24) unless the bundle
also carries the matching kernel6 system images (K6=1). The function runs alone in a harness:
TMPDIR/manifest.json is the signed manifest, /etc/harmony_libc_abi the running root file system's
ABI (moved into a temp root), $K6 says a system image is staged.
"""

from __future__ import annotations

import os
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "update.sh"


def abi_guard_text() -> str:
    text = SCRIPT.read_text()
    m = re.search(r"^abi_guard\(\) \{\n.*?^\}\n", text, re.S | re.M)
    assert m, "abi_guard not found in update.sh"
    return m.group(0)


class AbiGuard(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        (self.root / "etc").mkdir()
        (self.root / "tmpdir").mkdir()
        # relative paths + cwd=root: avoids backslash issues with a Windows temp path under sh
        func = re.sub(r"(?<![\w/.-])/etc/", lambda m: "etc/", abi_guard_text())
        self.harness = self.root / "harness.sh"
        self.harness.write_text(f"TMPDIR='tmpdir'\n{func}\nabi_guard\necho \"rc=$?\"\n")

    def run_guard(self, *, manifest: str, running_abi: str | None, k6: str) -> str:
        (self.root / "tmpdir" / "manifest.json").write_text(manifest)
        marker = self.root / "etc" / "harmony_libc_abi"
        if running_abi is None:
            marker.unlink(missing_ok=True)
        else:
            marker.write_text(running_abi + "\n")
        e = dict(os.environ, PATH="/usr/bin:/bin", K6=k6)
        return subprocess.run(["sh", "harness.sh"], cwd=str(self.root), env=e,
                              capture_output=True, text=True, timeout=30).stdout

    def test_same_abi_allowed(self):
        out = self.run_guard(manifest='{"libc_abi": "ng-1.0.59"}', running_abi="ng-1.0.59", k6="0")
        self.assertIn("rc=0", out)

    def test_mismatch_without_system_image_refused(self):
        out = self.run_guard(manifest='{"libc_abi": "ng-1.0.59"}', running_abi="ng-1.0.24", k6="0")
        self.assertIn("rc=1", out)
        self.assertIn("C library", out)

    def test_mismatch_with_system_image_allowed(self):
        out = self.run_guard(manifest='{"libc_abi": "ng-1.0.59"}', running_abi="ng-1.0.24", k6="1")
        self.assertIn("rc=0", out)

    def test_no_marker_and_no_field_is_legacy_on_legacy(self):
        # old root file system (no marker -> 1.0.24) and old bundle (no field -> 1.0.24): no change
        out = self.run_guard(manifest='{"files": {}}', running_abi=None, k6="0")
        self.assertIn("rc=0", out)

    def test_old_binaries_on_new_rootfs_refused(self):
        # a bundle with no libc_abi (legacy 1.0.24) on a 1.0.59 root file system, no system image
        out = self.run_guard(manifest='{"files": {}}', running_abi="ng-1.0.59", k6="0")
        self.assertIn("rc=1", out)


if __name__ == "__main__":
    unittest.main()
