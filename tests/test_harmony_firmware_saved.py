#!/usr/bin/env python3
"""tools/harmony_firmware.py flash: which firmware file it uses when Logitech's update service
cannot be used (no network, service gone, download fails) or --offline is given. No USB, no network:
the device, the service and the flash itself are replaced by fakes."""

from __future__ import annotations

import contextlib
import io
import pathlib
import sys
import tempfile
import unittest
from unittest.mock import patch

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import harmony_firmware as fw  # noqa: E402


class FakeHid:
    def __init__(self, pid: int):
        self.pid = pid

    def open(self) -> bool:
        return self.pid == fw.HUB_PID

    def close(self) -> None:
        pass


class Run:
    """One run of `flash` with fakes. Records what was asked of Logitech, the download and the flash."""

    def __init__(self, args, query=None, download_ok=True, saved=(), extra_saved=(), env_dir=None):
        self.queries = 0
        self.downloads = []
        self.flashed = []
        self.tmp = tempfile.TemporaryDirectory()
        root = pathlib.Path(self.tmp.name)
        (root / "firmware").mkdir()
        (root / "extra").mkdir()
        for name in saved:
            (root / "firmware" / name).write_bytes(b"x")
        for name in extra_saved:
            (root / "extra" / name).write_bytes(b"x")
        self.root = root

        def fake_query(skin_id, silent_on_empty=False, record_error=None):
            self.queries += 1
            if query is None and not silent_on_empty:
                print("[-] Error connecting to Logitech update service: fake outage", file=sys.stderr)
            return query

        def fake_download(url, dest, progress_desc="Downloading"):
            self.downloads.append(dest.name)
            if download_ok:
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(b"x")
            else:
                print("\n[-] Download failed: fake", file=sys.stderr)
            return download_ok

        def fake_flash(bundle, **kwargs):
            self.flashed.append(bundle)
            return True

        argv = ["harmony_firmware.py", "flash", "--target", "hub", "--yes"] + list(args)
        self.out, self.err = io.StringIO(), io.StringIO()
        env = {"HARMONY_FIRMWARE_DIR": env_dir} if env_dir else {}
        self.argv_patch = patch.object(sys, "argv", argv)
        patches = [
            self.argv_patch,
            patch.object(fw, "REPO_DIR", root),
            patch.object(fw, "HarmonyHid", FakeHid),
            patch.object(fw, "query_latest_firmware", fake_query),
            patch.object(fw, "download_file", fake_download),
            patch.object(fw, "parse_hfw2_bundle", lambda path: path),
            patch.object(fw, "flash_firmware", fake_flash),
            patch.dict("os.environ", env),
        ]
        self.code = 0
        with contextlib.ExitStack() as stack:
            for p in patches:
                stack.enter_context(p)
            stack.enter_context(contextlib.redirect_stdout(self.out))
            stack.enter_context(contextlib.redirect_stderr(self.err))
            try:
                fw.main()
            except SystemExit as e:
                self.code = e.code if isinstance(e.code, int) else 1

    @property
    def flashed_name(self):
        return self.flashed[0].name if self.flashed else None

    @property
    def text(self):
        return self.out.getvalue() + self.err.getvalue()

    def close(self):
        self.tmp.cleanup()


LATEST = {"Id": "4.15.600", "URI": "https://example.invalid/hub.hfw2"}


class SavedFirmware(unittest.TestCase):
    def run_flash(self, *a, **k):
        r = Run(*a, **k)
        self.addCleanup(r.close)
        return r

    def test_newest_saved_copy_wins_by_number(self):
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            for n in ("hub_97_4.15.600.hfw2", "hub_97_4.9.1.hfw2", "hub_97_4.15.70.hfw2",
                      "hub_115_9.9.9.hfw2", "remote_97_9.9.9.hfw2", "hub_97_9.0.0.hfw2.part"):
                (d / n).write_bytes(b"x")
            self.assertEqual(fw.find_saved_firmware("hub", 97, [d]).name, "hub_97_4.15.600.hfw2")
            self.assertIsNone(fw.find_saved_firmware("hub", 106, [d]))
            self.assertIsNone(fw.find_saved_firmware("hub", 97, [d / "missing"]))

    def test_logitech_answers_and_downloads(self):
        r = self.run_flash([], query=LATEST, saved=["hub_97_4.0.0.hfw2"])
        self.assertEqual(r.code, 0)
        self.assertEqual(r.flashed_name, "hub_97_4.15.600.hfw2")
        self.assertEqual(r.downloads, ["hub_97_4.15.600.hfw2"])
        self.assertNotIn("saved copy", r.text)

    def test_cached_download_is_reused(self):
        r = self.run_flash([], query=LATEST, saved=["hub_97_4.15.600.hfw2"])
        self.assertEqual(r.downloads, [])
        self.assertIn("Using cached firmware", r.text)

    def test_offline_uses_saved_copy_without_asking_logitech(self):
        r = self.run_flash(["--offline"], query=LATEST, saved=["hub_97_4.15.600.hfw2"])
        self.assertEqual(r.queries, 0)
        self.assertEqual(r.code, 0)
        self.assertEqual(r.flashed_name, "hub_97_4.15.600.hfw2")
        self.assertIn("--offline", r.text)
        self.assertIn("using the saved copy", r.text)

    def test_offline_without_a_copy_stops_and_says_where_it_looked(self):
        r = self.run_flash(["--offline"], query=LATEST)
        self.assertEqual(r.code, 1)
        self.assertFalse(r.flashed)
        self.assertIn("hub_97_<version>.hfw2", r.err.getvalue())
        self.assertIn(str(r.root / "firmware"), r.err.getvalue())
        self.assertIn("Nothing was changed on the device", r.err.getvalue())

    def test_service_down_falls_back_and_reports_the_reason(self):
        r = self.run_flash([], query=None, saved=["hub_97_4.15.600.hfw2"])
        self.assertEqual(r.code, 0)
        self.assertEqual(r.flashed_name, "hub_97_4.15.600.hfw2")
        self.assertIn("fake outage", r.err.getvalue())  # the reason, from the query
        self.assertIn("update service gave no usable firmware", r.text)
        self.assertIn("not compared with Logitech's current release", r.text)

    def test_service_down_and_no_copy_stops(self):
        r = self.run_flash([], query=None)
        self.assertEqual(r.code, 1)
        self.assertFalse(r.flashed)
        self.assertIn("fake outage", r.err.getvalue())
        self.assertIn("harmony_firmware.py download --target hub", r.err.getvalue())

    def test_failed_download_falls_back(self):
        r = self.run_flash([], query=LATEST, download_ok=False, saved=["hub_97_4.0.0.hfw2"])
        self.assertEqual(r.code, 0)
        self.assertEqual(r.flashed_name, "hub_97_4.0.0.hfw2")
        self.assertIn("The download did not complete", r.err.getvalue())
        self.assertIn("using the saved copy", r.text)

    def test_failed_download_and_no_copy_stops(self):
        r = self.run_flash([], query=LATEST, download_ok=False)
        self.assertEqual(r.code, 1)
        self.assertFalse(r.flashed)

    def test_extra_folder_by_option_and_by_environment(self):
        r = self.run_flash(["--offline", "--firmware-dir", "PLACEHOLDER"], extra_saved=[])
        self.assertEqual(r.code, 1)
        # the option is read from the command line: point it at the temp "extra" folder
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        (pathlib.Path(tmp.name) / "hub_97_4.15.600.hfw2").write_bytes(b"x")
        r = self.run_flash(["--offline", "--firmware-dir", tmp.name])
        self.assertEqual(r.flashed_name, "hub_97_4.15.600.hfw2")
        r = self.run_flash(["--offline"], env_dir=tmp.name)
        self.assertEqual(r.flashed_name, "hub_97_4.15.600.hfw2")

    def test_explicit_firmware_file_is_untouched(self):
        with tempfile.NamedTemporaryFile(suffix=".hfw2") as f:
            r = self.run_flash(["--firmware", f.name], query=None)
        self.assertEqual(r.queries, 0)
        self.assertEqual(r.code, 0)


if __name__ == "__main__":
    unittest.main()
