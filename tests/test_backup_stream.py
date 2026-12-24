#!/usr/bin/env python3
"""tools/install_kernel6.py Hub.pull_volumes: every volume of a backup in one ssh stream (issue #805
sections 8.4 and 8.6).

A fake ssh first in PATH (no network) runs its last argument with the local sh, as dropbear runs
the command it is given; the "devices" are files of a temporary folder, and md5sum is a small
script (macOS has none). Each login is written to a log.
"""

from __future__ import annotations

import contextlib
import io
import os
import pathlib
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))
import install_kernel6  # noqa: E402

# FAKE_CUT: a file whose presence makes the next stream stop after a few bytes with exit status 255
# and no message (it is removed), as ssh ends at LogLevel=ERROR when its keepalive ends a silent link
FAKE_SSH = r"""#!/bin/sh
for last; do :; done
echo "$last" >> "$FAKE_LOG"
case "$last" in cat\ *) if [ -n "$FAKE_CUT" ] && [ -e "$FAKE_CUT" ]; then rm -f "$FAKE_CUT"; printf abc; exit 255; fi ;; esac
exec sh -c "$last"
"""
# md5sum FILE; FAKE_CHANGED names a file whose sum changed since it was read (a mounted volume). A
# FIFO is not opened (no writer is left once the stream ended): its sum is that of no bytes
FAKE_MD5SUM = f"""#!{sys.executable}
import hashlib, os, stat, sys
p = sys.argv[1]
d = hashlib.md5((b"" if stat.S_ISFIFO(os.stat(p).st_mode) else open(p, "rb").read()) + (b"!" if p == os.environ.get("FAKE_CHANGED") else b"")).hexdigest()
print(d + "  " + p)
"""


class PullVolumes(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = pathlib.Path(self.tmp.name)
        bin_dir = self.d / "bin"
        bin_dir.mkdir()
        for name, body in (("ssh", FAKE_SSH), ("md5sum", FAKE_MD5SUM)):
            (bin_dir / name).write_text(body)
            (bin_dir / name).chmod(0o755)
        self.log = self.d / "log"
        env = mock.patch.dict(os.environ, {"PATH": f"{bin_dir}{os.pathsep}{os.environ['PATH']}",
                                           "FAKE_LOG": str(self.log)})
        env.start()
        self.addCleanup(env.stop)
        os.environ.pop("HNG_SSH_SESSION", None)
        os.environ.pop("FAKE_CHANGED", None)
        self.hub = install_kernel6.Hub("192.168.2.1", None)
        self.addCleanup(self.hub.session.close)
        self.addCleanup(self.tmp.cleanup)
        (self.d / "out").mkdir()

    def volume(self, name: str, data: bytes) -> tuple[str, int, pathlib.Path]:
        dev = self.d / name
        dev.write_bytes(data)
        return str(dev), len(data), self.d / "out" / f"{name}.img"

    def test_every_volume_in_one_stream(self):
        parts = [self.volume("ubi0_0", os.urandom(300000)), self.volume("ubi0_1", b""),
                 self.volume("ubi0_2", os.urandom(70001))]
        self.assertEqual(self.hub.pull_volumes(parts), [])
        for dev, _, local in parts:
            self.assertEqual(local.read_bytes(), pathlib.Path(dev).read_bytes())
        logins = self.log.read_text().splitlines()
        self.assertEqual(len(logins), 2, logins)   # the stream, and the session of the checks
        self.assertTrue(logins[0].startswith("cat "))
        self.assertEqual(logins[1], "exec sh")

    def test_a_copy_that_differs_is_named(self):
        parts = [self.volume("ubi0_0", b"kernel"), self.volume("ubi0_3", b"data")]
        os.environ["FAKE_CHANGED"] = parts[1][0]
        self.assertEqual(self.hub.pull_volumes(parts), [parts[1][0]])

    def test_a_short_stream_is_an_error(self):
        dev, size, local = self.volume("ubi0_0", b"x" * 1000)
        with self.assertRaises(SystemExit) as cm:
            self.hub.pull_volumes([(dev, size + 10, local)])
        self.assertIn("ended at 1000 of 1010 bytes", str(cm.exception.code))

    def test_a_stop_ends_the_stream_at_once(self):
        fifo = self.d / "slow"
        os.mkfifo(fifo)   # nobody writes: the stream never moves
        start = time.monotonic()
        self.assertIsNone(self.hub.pull_volumes([(str(fifo), 100, self.d / "out" / "slow.img")], stop=lambda: True))
        self.assertLess(time.monotonic() - start, 10)

    def test_a_stalled_stream_is_an_error(self):
        fifo = self.d / "stalled"
        os.mkfifo(fifo)
        with mock.patch.object(install_kernel6, "BACKUP_STALL", 1), self.assertRaises(SystemExit) as cm:
            self.hub.pull_volumes([(str(fifo), 100, self.d / "out" / "stalled.img")])
        self.assertIn("stalled", str(cm.exception.code))

    def test_the_whole_stream_is_counted_as_one_transfer(self):
        fifo = self.d / "growing"
        os.mkfifo(fifo)

        def feed() -> None:   # 1 MiB every 0.6 s, as a slow link gives it
            with open(fifo, "wb") as f:
                for _ in range(4):
                    f.write(b"v" * 2**20)
                    f.flush()
                    time.sleep(0.6)

        threading.Thread(target=feed, daemon=True).start()
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.hub.pull_volumes([self.volume("ubi0_0", b"k" * 1000),
                                   (str(fifo), 4 * 2**20, self.d / "out" / "growing.img")])
        counts = [install_kernel6.progress.parse(ln) for ln in out.getvalue().splitlines()]
        total = 4 * 2**20 + 1000
        self.assertTrue(len(counts) > 1 and all(c and c[2] == total for c in counts), out.getvalue())
        self.assertEqual(counts[-1][1], total)

    def cut_once(self) -> None:
        cut = self.d / "cut"
        cut.touch()
        os.environ["FAKE_CUT"] = str(cut)
        self.addCleanup(os.environ.pop, "FAKE_CUT", None)

    def test_a_cut_stream_is_read_again_on_a_remote(self):
        """A remote (LINK_WAIT above 0): the stream that the link cut is read again from the start"""
        parts = [self.volume("ubi0_0", os.urandom(5000)), self.volume("ubi0_1", os.urandom(300))]
        self.cut_once()
        with mock.patch.object(self.hub, "LINK_WAIT", 30), \
             mock.patch.object(install_kernel6.ssh_session, "RETRY_PAUSE", 0.01), \
             contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(self.hub.pull_volumes(parts), [])
        for dev, _, local in parts:
            self.assertEqual(local.read_bytes(), pathlib.Path(dev).read_bytes())
        self.assertEqual(sum(ln.startswith("cat ") for ln in self.log.read_text().splitlines()), 2)
        self.assertIn("no link to the target", err.getvalue())

    def test_a_stream_that_ends_short_by_itself_is_read_once(self):
        """cat ends normally (exit status 0, no message) with fewer bytes: no link failure, no second read"""
        dev, size, local = self.volume("ubi0_0", b"x" * 1000)
        with mock.patch.object(self.hub, "LINK_WAIT", 30), self.assertRaises(SystemExit) as cm:
            self.hub.pull_volumes([(dev, size + 10, local)])
        self.assertIn("ended at 1000 of 1010 bytes", str(cm.exception.code))
        self.assertEqual(sum(ln.startswith("cat ") for ln in self.log.read_text().splitlines()), 1)

    def test_a_cut_stream_is_an_error_on_a_hub(self):
        dev, size, local = self.volume("ubi0_0", b"x" * 1000)
        self.cut_once()
        with self.assertRaises(SystemExit) as cm:
            self.hub.pull_volumes([(dev, size, local)])
        self.assertIn("ended at 3 of 1000 bytes", str(cm.exception.code))


if __name__ == "__main__":
    unittest.main()
