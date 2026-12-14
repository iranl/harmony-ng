#!/usr/bin/env python3
"""build/deploy_hub.py --stage-remote-ota: the remote images it puts into the Hub's /tmp.

hub_rf sends a staged image before it downloads one (payload/source/rf_ota.c), so a staged
shared-library image that this build does not have must go: it would reach the remotes with the
C library in place of the static one staged with it. No network: ssh and the upload are
replaced.
"""

from __future__ import annotations

import contextlib
import io
import pathlib
import subprocess
import sys
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "build"))

import deploy_hub  # noqa: E402


class StageRemoteOta(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = pathlib.Path(self.tmp.name)
        (root / "remote" / "bin").mkdir(parents=True)
        (root / "bin").mkdir()
        self.bin = root / "remote" / "bin"
        self.d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", stage_remote_ota=True)
        self.d.repo_root, self.d.bin_dir = root, root / "bin"
        self.ssh: list[str] = []
        self.uploads: list[tuple[str, str]] = []
        self.d.run_ssh = lambda cmd: (self.ssh.append(cmd), subprocess.CompletedProcess(cmd, 0, "", ""))[1]
        self.d.deploy_file_if_changed = lambda src, dst, perm="755", selftest="": (self.uploads.append((src.name, dst)), True)[1]

    def write_libc(self, hub: str | None, remote: str | None) -> None:
        for path, value in (("build/output/libc", hub), ("remote/bin/shared/libc", remote)):
            f = self.d.repo_root / path
            f.parent.mkdir(parents=True, exist_ok=True)
            f.unlink(missing_ok=True)
            if value:
                f.write_text(value + "\n")

    def test_shared_one_of_another_c_library_not_staged(self):
        for n in ("remote_ui.ota.gz", "remote_ui-shared.ota.gz"):
            (self.bin / n).write_bytes(n.encode())
        for hub, remote in (("1.0.59", "1.0.60"), ("1.0.59", None), (None, "1.0.59"), (None, None)):
            with self.subTest(hub=hub, remote=remote):
                self.uploads.clear()
                self.ssh.clear()
                self.write_libc(hub, remote)
                err = io.StringIO()
                with contextlib.redirect_stderr(err):
                    self.d.stage_remote_ota_images()
                self.assertEqual(self.uploads, [("remote_ui.ota.gz", "/tmp/remote_ui.ota.gz")])
                self.assertIn("rm -f /tmp/remote_ui-shared.ota.gz 2>/dev/null || true", self.ssh)
                self.assertIn("remote_ui-shared.ota.gz not staged", err.getvalue())

    def test_both_built_both_staged(self):
        self.write_libc("1.0.59", "1.0.59")
        for n in ("remote_ui.ota.gz", "remote_ui-shared.ota.gz"):
            (self.bin / n).write_bytes(n.encode())
        self.d.stage_remote_ota_images()
        self.assertEqual(self.uploads, [("remote_ui.ota.gz", "/tmp/remote_ui.ota.gz"),
                                        ("remote_ui-shared.ota.gz", "/tmp/remote_ui-shared.ota.gz")])
        self.assertFalse([c for c in self.ssh if "rm -f /tmp/remote_ui-shared.ota.gz" in c])

    def test_static_only_removes_an_older_staged_shared_one(self):
        (self.bin / "remote_ui.ota.gz").write_bytes(b"static")
        self.d.stage_remote_ota_images()
        self.assertEqual(self.uploads, [("remote_ui.ota.gz", "/tmp/remote_ui.ota.gz")])
        self.assertIn("rm -f /tmp/remote_ui-shared.ota.gz 2>/dev/null || true", self.ssh)

    def test_without_the_option_both_removed(self):
        self.d.stage_remote_ota = False
        (self.bin / "remote_ui.ota.gz").write_bytes(b"static")
        self.d.stage_remote_ota_images()
        self.assertEqual(self.uploads, [])
        self.assertTrue(any("/tmp/remote_ui.ota.gz" in c and "/tmp/remote_ui-shared.ota.gz" in c for c in self.ssh))

    def test_dry_run_changes_nothing(self):
        self.d.dry_run = True
        (self.bin / "remote_ui.ota.gz").write_bytes(b"static")
        self.d.stage_remote_ota_images()
        self.assertEqual((self.uploads, self.ssh), ([], []))


if __name__ == "__main__":
    unittest.main()
