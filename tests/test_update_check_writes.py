#!/usr/bin/env python3
"""payload/scripts/update.sh check writes the flash only when its result changes.

The Hub now checks by itself every day (payload/source/ota_autocheck.c), so a check that finds
what the last one found must leave latest_version, update_available.flag and update_state.conf
untouched (not even their dates). The sandbox of tests/test_update_dev_channel.py: paths moved
into a temporary root, a fake hub_fetch serving local files and logging every URL.

Checks, on a custom source, the stable channel and the nightly channel: the first check writes
the result, a second one with the same result writes nothing, a new release rewrites what
changed; a check that cannot reach the source writes nothing; each channel reads its own source,
as a manual check does.
"""

from __future__ import annotations

import pathlib
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import test_update_dev_channel as tudc  # noqa: E402

GH = tudc.GH
FILES = ("latest_version", "update_available.flag", "update_state.conf")


class CheckWrites(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tools = tempfile.TemporaryDirectory()
        cls.hub_util, cls.signer = tudc.build_tools(pathlib.Path(cls.tools.name))

    @classmethod
    def tearDownClass(cls):
        cls.tools.cleanup()

    def setUp(self):
        # the sandbox and helpers of the development channel tests, without their cases
        s = self.s = tudc.DevChannel("setUp")
        s.hub_util, s.signer = self.hub_util, self.signer
        s.setUp()
        self.data = s.data

    def tearDown(self):
        self.s.tearDown()

    def stamps(self) -> dict:
        """inode and modification time of each file the check may write (None: absent)"""
        out = {}
        for name in FILES:
            p = self.data / name
            out[name] = (p.stat().st_ino, p.stat().st_mtime_ns) if p.exists() else None
        return out

    def check(self, *args: str) -> str:
        c = self.s.run_cmd("check", *args)
        return c.stdout + c.stderr

    def assert_same_twice(self, *args: str) -> None:
        before = self.stamps()
        time.sleep(0.05)  # a rewrite would get another modification time
        out = self.check(*args)
        self.assertIn('"ok":true', out)
        self.assertEqual(self.stamps(), before, "a check with the same result rewrote a file")

    def test_custom_source(self):
        src = "http://pkg.invalid/ota"
        self.s.publish("", "2.9.9", key="release")
        out = self.check(src)
        self.assertIn('"update_available":true', out)
        self.assertEqual((self.data / "latest_version").read_text(), "2.9.9\n")
        self.assertTrue((self.data / "update_available.flag").exists())
        conf = (self.data / "update_state.conf").read_text()
        self.assertIn("remote_version=2.9.9\n", conf)
        self.assertIn(f"source={src}\n", conf)
        self.assertNotIn("checkedAt", conf, "the time of the check is not on flash")
        self.assert_same_twice(src)
        # a newer release: rewritten
        self.s.publish("", "3.0.1", key="release")
        self.check(src)
        self.assertEqual((self.data / "latest_version").read_text(), "3.0.1\n")
        self.assertIn("remote_version=3.0.1\n", (self.data / "update_state.conf").read_text())
        # the source out of reach: nothing written, the error said
        before = self.stamps()
        (self.s.root / "serve" / "VERSION").unlink()
        out = self.check(src)
        self.assertIn('"ok":false', out)
        self.assertEqual(self.stamps(), before)

    def test_up_to_date_writes_no_flag(self):
        self.s.publish("", tudc.tua.OLD_VER, key="release")
        out = self.check("http://pkg.invalid/ota")
        self.assertIn('"update_available":false', out)
        self.assertFalse((self.data / "update_available.flag").exists())
        self.assert_same_twice("http://pkg.invalid/ota")

    def test_stable_channel_reads_its_branch(self):
        self.s.installed_version("4.0.0")
        self.s.publish("gh/ota4", "4.0.1", key="release")
        out = self.check()
        self.assertIn('"remote_version":"4.0.1"', out)
        self.assertTrue(any(u.startswith(GH + "ota4/VERSION") for u in self.s.fetched()), self.s.fetched())
        self.assert_same_twice()

    def test_nightly_channel_reads_its_folder(self):
        self.s.channel("nightly")
        self.s.publish("gh/ota-dev/nightly", "2.9.9.58", dev_channel="nightly")
        out = self.check()
        self.assertIn('"remote_version":"2.9.9.58"', out)
        self.assertTrue(all(u.startswith(GH + "ota-dev/nightly/") for u in self.s.fetched()), self.s.fetched())
        self.assert_same_twice()


if __name__ == "__main__":
    unittest.main(verbosity=2)
