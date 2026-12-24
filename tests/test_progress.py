"""tools/progress.py: the counts a tool writes for a long transfer or wait, and how they read back."""

from __future__ import annotations

import io
import itertools
import pathlib
import subprocess
import sys
import time
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import progress  # noqa: E402


COUNTS = ("done_bytes", "total_bytes", "elapsed_s", "limit_s")


def check_counts(obj: dict) -> None:
    """The counts of a step event (docs/INSTALL_HUB_EVENTS.md, Progress), or AssertionError"""
    counts = {k: obj[k] for k in COUNTS if k in obj}
    if not counts:
        return
    assert obj["status"] == "progress" and all(isinstance(v, int) and v >= 0 for v in counts.values()), obj
    assert not ("done_bytes" in obj and "elapsed_s" in obj), obj
    assert "total_bytes" not in obj or ("done_bytes" in obj and 0 < obj["total_bytes"] >= obj["done_bytes"]), obj
    assert "limit_s" not in obj or ("elapsed_s" in obj and obj["limit_s"] > 0), obj
    if "total_bytes" in obj:
        assert obj["percent"] == obj["done_bytes"] * 100 // obj["total_bytes"], obj
    else:
        assert "percent" not in obj, obj


class Clock:
    def __init__(self, *times: float):
        self.times = list(times)

    def __call__(self) -> float:
        return self.times.pop(0)


class Tty(io.StringIO):
    def isatty(self) -> bool:
        return True


class Lines(unittest.TestCase):
    def test_a_line_reads_back(self):
        for count in (("bytes", 0, 43_000_000), ("bytes", 5, None), ("s", 120, 600)):
            unit, done, total = count
            self.assertEqual(progress.parse(progress.line(done, total, unit)), count)

    def test_other_lines_are_not_counts(self):
        for line in ("Uploaded 5 / 10 bytes (50%)", "[progress] 5 / 10 KB", "[progress] -1 / 10 bytes",
                     "x [progress] 5 / 10 bytes", "[progress] 5 /  bytes", ""):
            self.assertIsNone(progress.parse(line), line)

    def test_the_end_of_line_of_a_terminal_is_no_matter(self):
        self.assertEqual(progress.parse("[progress] 5 / 10 bytes\r"), ("bytes", 5, 10))


class Meter(unittest.TestCase):
    def written(self, meter: progress.Meter) -> list[str]:
        return meter.out.getvalue().splitlines()

    def test_one_line_a_second_from_the_first_and_the_end(self):
        meter = progress.Meter(100, out=io.StringIO(), clock=Clock(0.0, 0.5, 1.0, 1.4, 2.1, 2.2))
        for done in (10, 20, 30, 40, 100):
            meter.update(done)
        meter.end()
        self.assertEqual(self.written(meter), [progress.line(20, 100), progress.line(40, 100),
                                               progress.line(100, 100)])

    def test_a_transfer_that_ends_within_a_second_writes_nothing(self):
        meter = progress.Meter(100, out=io.StringIO(), clock=Clock(0.0, 0.2, 0.9))
        meter.add(50)
        meter.add(50)
        meter.end()
        self.assertEqual(self.written(meter), [])

    def test_end_writes_the_last_count_once(self):
        meter = progress.Meter(None, out=io.StringIO(), clock=Clock(0.0, 1.0, 1.5, 1.6))
        meter.add(10)
        meter.add(15)
        meter.end()
        self.assertEqual(self.written(meter), ["[progress] 10 / ? bytes", "[progress] 25 / ? bytes"])

    def test_a_transfer_never_passes_its_total_a_wait_passes_its_limit(self):
        meter = progress.Meter(100, out=io.StringIO(), clock=Clock(0.0, 1.0))
        meter.update(120)
        wait = progress.Meter(600, progress.SECONDS, out=io.StringIO(), clock=Clock(0.0, 1.0))
        wait.update(610)
        self.assertEqual((meter.done, wait.done), (100, 610))
        self.assertEqual(self.written(wait), [progress.line(610, 600, progress.SECONDS)])

    def test_a_terminal_sees_one_line_that_moves(self):
        out = Tty()
        meter = progress.Meter(10, out=out, clock=Clock(0.0, 1.0, 2.0))
        meter.update(5)
        meter.update(10)
        meter.end()
        self.assertEqual(out.getvalue(), f"\r{progress.line(5, 10)}\r{progress.line(10, 10)}\n")

    def test_copy_counts_every_byte(self):
        data = bytes(range(256)) * 1000
        dst = io.BytesIO()
        ticks = itertools.count()   # a second between two reads
        meter = progress.Meter(len(data), out=io.StringIO(), clock=lambda: float(next(ticks)))
        self.assertEqual(progress.copy(io.BytesIO(data), dst, meter), len(data))
        self.assertEqual(dst.getvalue(), data)
        self.assertEqual(self.written(meter)[-1], progress.line(len(data), len(data)))


class Stream(unittest.TestCase):
    def test_a_commands_output_is_copied_and_counted_its_stderr_kept(self):
        # the second half after the first second, which writes no count
        code = ("import sys, time; out = sys.stdout.buffer; out.write(b'x' * 1_500_000); out.flush(); "
                "time.sleep(1.2); out.write(b'x' * 1_500_000); sys.stderr.write('note')")
        dst, out = io.BytesIO(), io.StringIO()
        res = progress.stream([sys.executable, "-c", code], dst, progress.Meter(3_000_000, out=out), 30)
        self.assertEqual((res.returncode, res.stderr, len(dst.getvalue())), (0, b"note", 3_000_000))
        self.assertEqual(out.getvalue().splitlines()[-1], progress.line(3_000_000, 3_000_000))

    def test_a_command_past_its_time_is_killed(self):
        code = "import sys, time; sys.stdout.write('partial'); sys.stdout.flush(); time.sleep(30)"
        dst = io.BytesIO()
        started = time.monotonic()
        with self.assertRaises(subprocess.TimeoutExpired):
            progress.stream([sys.executable, "-c", code], dst, progress.Meter(None, out=io.StringIO()), 1)
        self.assertLess(time.monotonic() - started, 10)
        self.assertEqual(dst.getvalue(), b"partial")


class Waiting(unittest.TestCase):
    def test_the_seconds_since_its_start_against_its_limit(self):
        out = io.StringIO()
        with progress.waiting(600, out=out):
            time.sleep(2.3)
        self.assertEqual(out.getvalue().splitlines(), [progress.line(1, 600, "s"), progress.line(2, 600, "s")])

if __name__ == "__main__":
    unittest.main()
