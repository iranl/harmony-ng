#!/usr/bin/env python3
"""tools/harmony_firmware.py finds 7-Zip, which unpacks the remote firmware's icons: the one of the
installer app's archive (7zip/ beside tools/) first, then the system's (PATH, Program Files)."""

from __future__ import annotations

import pathlib
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import harmony_firmware as fw  # noqa: E402


class Find7z(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = pathlib.Path(tmp.name)
        patch = mock.patch.object(fw, "REPO_DIR", self.root)
        patch.start()
        self.addCleanup(patch.stop)

    def bundle_7z(self) -> pathlib.Path:
        path = self.root / fw.BUNDLED_7Z
        path.parent.mkdir()
        path.write_bytes(b"7z")
        return path

    def test_the_bundled_one_comes_first(self):
        bundled = self.bundle_7z()
        with mock.patch.object(fw.shutil, "which", return_value="/usr/bin/7z"):
            self.assertEqual(fw.find_7z_executable(), str(bundled))

    def test_the_system_one_without_a_bundle(self):
        with mock.patch.object(fw.shutil, "which", side_effect=lambda name: f"/usr/bin/{name}" if name == "7zz" else None):
            self.assertEqual(fw.find_7z_executable(), "/usr/bin/7zz")

    def test_none_at_all(self):
        with mock.patch.object(fw.shutil, "which", return_value=None), \
             mock.patch.object(fw.os.path, "isfile", return_value=False):
            self.assertIsNone(fw.find_7z_executable())

    def test_the_bundled_name_of_each_system(self):
        self.assertEqual(fw.BUNDLED_7Z.parent, pathlib.Path("7zip"))
        self.assertEqual(fw.BUNDLED_7Z.name, "7z.exe" if sys.platform == "win32" else "7zz")


if __name__ == "__main__":
    unittest.main()
