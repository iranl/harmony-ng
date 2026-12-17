#!/usr/bin/env python3
"""The stock icons without Logitech's update service (tools/harmony_firmware.py).

On 2026-12-10 the service did not answer: both Hub installs spent about a minute on it (a 10 s
timeout for each of five remote skins) and ended with no icons. Checked here, with no network:

- a rooted remote's backup (backups/remote/*.tar, written by setup_remote.py) gives the archive,
  with the files and names extract_remote_icons() takes from a firmware bundle;
- such backups are found in the folder and in a remote release bundle next to it;
- extract-icons --archive uses one before any query of Logitech's service;
- a service that does not answer is probed once, and every query after that returns at once.
"""

from __future__ import annotations

import io
import os
import pathlib
import sys
import tarfile
import tempfile
import time
import unittest
import urllib.error
from unittest.mock import patch

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR))

from tools import harmony_firmware as fw  # noqa: E402

PNG = b"\x89PNG\r\n\x1a\n" + b"\0" * 16


def remote_backup(path: pathlib.Path, files: dict[str, bytes]) -> pathlib.Path:
    """A plain tar as setup_remote.py writes it: /data, /opt/luadraws and /etc."""
    path.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(path, "w") as tar:
        for name, data in files.items():
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
    return path


BACKUP_FILES = {
    "data/luadraws/settings.json": b"{}",
    "opt/luadraws/appscommon/asset/tv.png": PNG,
    "opt/luadraws/appscommon/asset/device/apple_tv.png": PNG + b"a",
    "opt/luadraws/appscommon/content/splash.png": PNG,
    "opt/luadraws/appscommon/asset/readme.txt": b"not an icon",
    "etc/version": b"4.15.330",
}


class FromBackup(unittest.TestCase):
    def setUp(self):
        self.tmp = pathlib.Path(tempfile.mkdtemp(prefix="icons-offline."))

    def test_the_backup_gives_the_icons_under_the_firmware_names(self):
        backup = remote_backup(self.tmp / "golden_remote_backup.tar", BACKUP_FILES)
        archive = self.tmp / "out" / "icons.tar.gz"
        self.assertEqual(fw.icons_from_remote_backup(backup, archive), 2)
        with tarfile.open(archive) as tar:
            names = tar.getnames()
            self.assertEqual(names, ["icons/device/apple_tv.png", "icons/tv.png"])
            self.assertEqual(tar.extractfile("icons/tv.png").read(), PNG)
        self.assertFalse((self.tmp / "out" / "icons.tar.gz.part").exists())

    def test_a_backup_without_icons_makes_no_archive(self):
        backup = remote_backup(self.tmp / "b.tar", {"data/x.json": b"{}"})
        archive = self.tmp / "icons.tar.gz"
        self.assertEqual(fw.icons_from_remote_backup(backup, archive), 0)
        self.assertFalse(archive.exists())

    def test_names_that_climb_out_are_left_out(self):
        backup = remote_backup(self.tmp / "b.tar", {
            "opt/luadraws/appscommon/asset/../../../../evil.png": PNG,
            "opt/luadraws/appscommon/asset/ok.png": PNG,
        })
        archive = self.tmp / "icons.tar.gz"
        self.assertEqual(fw.icons_from_remote_backup(backup, archive), 1)
        with tarfile.open(archive) as tar:
            self.assertEqual(tar.getnames(), ["icons/ok.png"])

    def test_backups_are_found_here_and_in_a_remote_bundle_next_to_it(self):
        hub = self.tmp / "harmony-hub-v4.0.0"
        here = remote_backup(hub / "backups" / "remote" / "a.tar", BACKUP_FILES)
        beside = remote_backup(self.tmp / "harmony-remote-v4.0.0" / "backups" / "remote" / "b.tar",
                               BACKUP_FILES)
        os.utime(here, (time.time() - 100, time.time() - 100))
        found = fw.remote_backup_candidates(hub)
        self.assertEqual(found, [beside.resolve(), here.resolve()], "newest first")
        alone = pathlib.Path(tempfile.mkdtemp(prefix="icons-alone.")) / "harmony-hub-v4.0.0"
        self.assertEqual(fw.remote_backup_candidates(alone), [])

    def test_extract_icons_uses_a_backup_before_asking_logitech(self):
        hub = self.tmp / "harmony-hub-v4.0.0"
        remote_backup(self.tmp / "harmony-remote-v4.0.0" / "backups" / "remote" / "g.tar", BACKUP_FILES)
        archive = hub / "icons.tar.gz"

        def no_network(*_a, **_k):
            raise AssertionError("Logitech's service was asked although a backup has the icons")

        argv = ["harmony_firmware.py", "extract-icons", "--archive", str(archive)]
        with patch.object(fw, "REPO_DIR", hub), patch.object(sys, "argv", argv), \
                patch.object(fw, "MIN_STOCK_ICONS", 2), \
                patch.object(fw, "query_latest_remote_firmware", no_network), \
                patch.object(fw, "urlopen_verified", no_network):
            fw.main()
        self.assertTrue(archive.is_file())

    def test_a_cut_backup_is_passed_over(self):
        backup = remote_backup(self.tmp / "b.tar", BACKUP_FILES)
        archive = self.tmp / "icons.tar.gz"
        self.assertEqual(fw.icons_from_remote_backup(backup, archive, fw.MIN_STOCK_ICONS), 0)
        self.assertFalse(archive.exists())
        self.assertLess(fw.MIN_STOCK_ICONS, 1350)

        # extract-icons tries the older, full backup next
        hub = self.tmp / "harmony-hub-v4.0.0"
        folder = hub / "backups" / "remote"
        full = remote_backup(folder / "full.tar", BACKUP_FILES)
        cut = remote_backup(folder / "cut.tar", {"opt/luadraws/appscommon/asset/tv.png": PNG})
        os.utime(full, (time.time() - 100, time.time() - 100))
        self.assertEqual(fw.remote_backup_candidates(hub)[0], cut.resolve())
        argv = ["harmony_firmware.py", "extract-icons", "--archive", str(archive)]
        with patch.object(fw, "REPO_DIR", hub), patch.object(sys, "argv", argv), \
                patch.object(fw, "MIN_STOCK_ICONS", 2):
            fw.main()
        with tarfile.open(archive) as tar:
            self.assertEqual(len(tar.getnames()), 2)

    def test_archive_with_android_or_out_dir_does_not_skip_firmware_extraction(self):
        hub = self.tmp / "harmony-hub-v4.0.0"
        remote_backup(hub / "backups" / "remote" / "g.tar", BACKUP_FILES)
        fw_file = hub / "firmware" / "remote_111_4.15.330.hfw2"
        fw_file.parent.mkdir(parents=True, exist_ok=True)
        fw_file.write_bytes(b"fake")
        archive = hub / "icons.tar.gz"
        calls = []

        def fake_extract(fw_path, out_dir, archive_path=None, android_sync=False):
            calls.append((fw_path, out_dir, archive_path, android_sync))
            return 1

        for extra in (["--android"], ["--out-dir", str(self.tmp / "loose")]):
            calls.clear()
            argv = ["harmony_firmware.py", "extract-icons", "--archive", str(archive), *extra]
            with patch.object(fw, "REPO_DIR", hub), patch.object(sys, "argv", argv), \
                    patch.object(fw, "extract_remote_icons", fake_extract):
                fw.main()
            self.assertEqual(len(calls), 1, extra)

    def test_hng_backup_dir_is_searched(self):
        hub = self.tmp / "harmony-hub-v4.0.0"
        custom = self.tmp / "custom-backups"
        bk = remote_backup(custom / "remote" / "env.tar", BACKUP_FILES)
        with patch.dict(os.environ, {"HNG_BACKUP_DIR": str(custom)}):
            found = fw.remote_backup_candidates(hub)
        self.assertIn(bk.resolve(), found)


class LogitechDown(unittest.TestCase):
    def setUp(self):
        fw._service_unreachable = None

    def tearDown(self):
        fw._service_unreachable = None

    def test_a_server_that_does_not_answer_is_asked_once(self):
        calls = []

        def timed_out(req, timeout):
            calls.append((req.full_url, timeout))
            raise urllib.error.URLError("timed out")

        with patch.object(fw, "urlopen_verified", timed_out), \
                patch("sys.stderr", new_callable=io.StringIO) as err:
            started = time.monotonic()
            result, _skin = fw.query_latest_remote_firmware()
            self.assertIsNone(fw.query_latest_firmware(106, silent_on_empty=True))
        self.assertIsNone(result)
        self.assertEqual(len(calls), 1, calls)
        self.assertLess(time.monotonic() - started, 2)
        self.assertIn("timed out", err.getvalue())

    def test_a_server_that_answers_is_queried(self):
        body = b'{"GetLatestImageUpdateResult": {"URI": "https://example.invalid/r.hfw2", "Id": "4.15.330"}}'

        class Answer(io.BytesIO):
            status = 200

            def __enter__(self):
                return self

            def __exit__(self, *exc):
                return False

        urls = []

        def answers(req, timeout):
            urls.append(req.full_url)
            return Answer(body), "system"

        with patch.object(fw, "urlopen_verified", answers):
            result = fw.query_latest_firmware(111)
        self.assertEqual(result["Id"], "4.15.330")
        self.assertEqual(len(urls), 1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
