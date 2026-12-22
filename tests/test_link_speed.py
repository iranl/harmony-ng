#!/usr/bin/env python3
"""tools/link_speed.py: the speed check before a backup over USB (issue #805 section 8.1).

A fake ssh first in PATH (no network) runs its last argument with the local sh, as dropbear runs the
command it is given; FAKE_RATE slows what comes back to that many bytes a second (a hub of a
monitor), FAKE_REFUSE fails the login. Its arguments are written to a log.
"""

from __future__ import annotations

import contextlib
import io
import os
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))
import link_speed  # noqa: E402

FAKE_SSH = f"""#!/bin/sh
echo "$*" >> "$FAKE_LOG"
[ -n "$FAKE_REFUSE" ] && {{ echo "Connection refused" >&2; exit 255; }}
for last; do :; done
if [ -n "$FAKE_RATE" ]; then sh -c "$last" | "{sys.executable}" "$FAKE_THROTTLE"; else exec sh -c "$last"; fi
"""
THROTTLE = """import os, sys, time
rate = int(os.environ["FAKE_RATE"])
while chunk := sys.stdin.buffer.read1(rate // 10):
    sys.stdout.buffer.write(chunk)
    sys.stdout.buffer.flush()
    time.sleep(0.1)
"""


class LinkSpeed(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        d = pathlib.Path(self.tmp.name)
        (d / "ssh").write_text(FAKE_SSH)
        (d / "ssh").chmod(0o755)
        (d / "throttle.py").write_text(THROTTLE)
        self.log = d / "log"
        env = mock.patch.dict(os.environ, {"PATH": f"{d}{os.pathsep}{os.environ['PATH']}", "FAKE_LOG": str(self.log),
                                           "FAKE_THROTTLE": str(d / "throttle.py")})
        env.start()
        self.addCleanup(env.stop)
        for name in ("FAKE_RATE", "FAKE_REFUSE", link_speed.CHECKED_ENV):
            os.environ.pop(name, None)

    def check(self, host: str = "192.168.2.1") -> tuple[link_speed.Speed | None, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            speed = link_speed.check(["ssh", f"root@{host}"], host)
        return speed, out.getvalue()

    def test_a_good_link_is_measured_and_said(self):
        speed, out = self.check()
        self.assertFalse(speed.slow)
        self.assertIn(speed.line(), out.splitlines())
        self.assertNotIn("[!]", out)
        self.assertEqual(link_speed.parse(speed.line())["slow"], False)

    def test_a_slow_link_says_what_to_try(self):
        os.environ["FAKE_RATE"] = "40000"
        with mock.patch.object(link_speed, "CAP", 1.5):
            speed, out = self.check()
        self.assertTrue(speed.slow)
        self.assertLess(speed.down, 60000)
        self.assertIn("not a hub, dock or monitor", out)
        self.assertIn("another data cable", out)
        line = next(ln for ln in out.splitlines() if ln.startswith("Link speed: "))
        self.assertEqual(link_speed.parse(line)["slow"], True)

    def test_no_login_is_no_speed(self):
        os.environ["FAKE_REFUSE"] = "1"
        speed, out = self.check()
        self.assertIsNone(speed)
        self.assertIn("no answer", out)

    def test_only_usb_links_and_only_once_per_install(self):
        self.assertEqual(self.check("192.168.1.20"), (None, ""))
        os.environ[link_speed.CHECKED_ENV] = "1"
        self.assertEqual(self.check(), (None, ""))
        self.assertFalse(self.log.exists())

    def test_cipher_is_passed_to_ssh(self):
        self.assertIsNotNone(link_speed.measure(["ssh", "root@192.168.2.1"], "aes128-ctr"))
        self.assertTrue(self.log.read_text().startswith("-c aes128-ctr root@192.168.2.1 "))

    def test_parse_takes_only_its_line(self):
        self.assertEqual(link_speed.parse("Link speed: up 900 KB/s, down 120 KB/s"),
                         {"up_kbps": 900, "down_kbps": 120, "slow": True})
        self.assertIsNone(link_speed.parse("Link speed: fast"))


if __name__ == "__main__":
    unittest.main()
