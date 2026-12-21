"""How far a long part of a tool has come: the bytes a transfer (a backup, an upload, a flash write)
has moved, of a total known or not, or the seconds a wait (the first boot) has run against its limit.

    meter = progress.Meter(total)        # progress.Meter(limit, progress.SECONDS) for a wait
    for chunk in ...:
        meter.add(len(chunk))            # a line at most once a second
    meter.end()                          # the last count, if not written yet

A line on stdout says it: `[progress] 18200000 / 43000000 bytes` (`?` for an unknown total), or
`[progress] 120 / 600 s`. tools/install_core.py reads these lines in the tool's output and sends them
as the step's progress events (docs/INSTALL_HUB_EVENTS.md, Progress); on a terminal each line is
rewritten in place. Standard library only: every bundle has this file next to the tools.
"""

from __future__ import annotations

import re
import sys
import time
from collections.abc import Callable
from typing import IO, BinaryIO

PREFIX = "[progress] "
BYTES = "bytes"
SECONDS = "s"
INTERVAL = 1.0   # seconds between two lines; the window reads a rate from them
CHUNK = 64 * 1024

_LINE = re.compile(r"\[progress\] (\d+) / (\d+|\?) (bytes|s)")


def line(done: int, total: int | None, unit: str = BYTES) -> str:
    return f"{PREFIX}{done} / {'?' if total is None else total} {unit}"


def parse(text: str) -> tuple[str, int, int | None] | None:
    """(unit, done, total or None) of a whole progress line, else None"""
    m = _LINE.fullmatch(text.strip())
    if not m:
        return None
    return m[3], int(m[1]), None if m[2] == "?" else int(m[2])


class Meter:
    """Writes the count of one transfer or one wait. total: bytes in all, or the wait's limit in
    seconds; None when not known (a transfer only). The count never passes a known total."""

    def __init__(self, total: int | None, unit: str = BYTES, out: IO[str] | None = None,
                 clock: Callable[[], float] = time.monotonic):
        self.total = total
        self.unit = unit
        self.out = out or sys.stdout
        self.clock = clock
        self.done = 0
        self.written: int | None = None
        self.at = 0.0
        self.tty = self.out.isatty()

    def update(self, done: int) -> None:
        self.done = min(done, self.total) if self.total is not None and self.unit == BYTES else done
        now = self.clock()
        if self.written is None or now - self.at >= INTERVAL or self.done == self.total:
            self._write(now)

    def add(self, count: int) -> None:
        self.update(self.done + count)

    def end(self) -> None:
        if self.written != self.done:
            self._write(self.clock())
        if self.tty:
            self.out.write("\n")
            self.out.flush()

    def _write(self, now: float) -> None:
        text = line(self.done, self.total, self.unit)
        # a terminal sees one line that moves; a pipe (the installer) one line per count
        self.out.write(f"\r{text}" if self.tty else text + "\n")
        self.out.flush()
        self.written, self.at = self.done, now


def copy(src: BinaryIO, dst: BinaryIO, meter: Meter) -> int:
    """src copied to dst to its end, counted on meter; the bytes copied"""
    while chunk := src.read(CHUNK):
        dst.write(chunk)
        meter.add(len(chunk))
    meter.end()
    return meter.done
