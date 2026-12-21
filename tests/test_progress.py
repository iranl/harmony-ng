"""tools/progress.py: the counts a tool writes for a long transfer or wait, and how they read back."""

from __future__ import annotations

import io
import pathlib
import sys
import unittest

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

    def test_at_most_one_line_a_second_and_the_end(self):
        meter = progress.Meter(100, out=io.StringIO(), clock=Clock(0.0, 0.4, 0.9, 1.0, 1.5))
        for done in (10, 20, 30, 40, 100):
            meter.update(done)
        meter.end()
        self.assertEqual(self.written(meter), ["[progress] 10 / 100 bytes", "[progress] 40 / 100 bytes",
                                               "[progress] 100 / 100 bytes"])

    def test_end_writes_the_last_count_once(self):
        meter = progress.Meter(None, out=io.StringIO(), clock=Clock(0.0, 0.5, 0.6))
        meter.add(10)
        meter.add(15)
        meter.end()
        self.assertEqual(self.written(meter), ["[progress] 10 / ? bytes", "[progress] 25 / ? bytes"])

    def test_a_transfer_never_passes_its_total_a_wait_passes_its_limit(self):
        meter = progress.Meter(100, out=io.StringIO(), clock=Clock(0.0))
        meter.update(120)
        wait = progress.Meter(600, progress.SECONDS, out=io.StringIO(), clock=Clock(0.0))
        wait.update(610)
        self.assertEqual((meter.done, wait.done), (100, 610))

    def test_a_terminal_sees_one_line_that_moves(self):
        out = Tty()
        meter = progress.Meter(10, out=out, clock=Clock(0.0, 2.0))
        meter.update(5)
        meter.update(10)
        meter.end()
        self.assertEqual(out.getvalue(), "\r[progress] 5 / 10 bytes\r[progress] 10 / 10 bytes\n")

    def test_copy_counts_every_byte(self):
        data = bytes(range(256)) * 1000
        dst = io.BytesIO()
        meter = progress.Meter(len(data), out=io.StringIO(), clock=lambda: 0.0)
        self.assertEqual(progress.copy(io.BytesIO(data), dst, meter), len(data))
        self.assertEqual(dst.getvalue(), data)
        self.assertEqual(self.written(meter)[-1], f"[progress] {len(data)} / {len(data)} bytes")


if __name__ == "__main__":
    unittest.main()
