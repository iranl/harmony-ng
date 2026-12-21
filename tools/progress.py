"""How far a long part of a tool has come: the bytes a transfer (a backup, an upload, a flash write)
has moved, of a total known or not, or the seconds a wait (the first boot) has run against its limit.

    meter = progress.Meter(total)
    for chunk in ...:
        meter.add(len(chunk))            # a line at most once a second
    meter.end()                          # the last count, if not written yet

    with progress.waiting(limit):        # a wait: the seconds since its start, once a second
        ...

A line on stdout says it: `[progress] 18200000 / 43000000 bytes` (`?` for an unknown total), or
`[progress] 120 / 600 s`. tools/install_core.py reads these lines in the tool's output and sends
them as the step's progress events (docs/INSTALL_HUB_EVENTS.md, Progress); on a terminal each line
is rewritten in place. Nothing is written in the first second: a transfer that ends sooner (a small
file) writes no count at all, so many small files do not flood the window. Standard library only: every bundle has this file next to the tools.
"""

from __future__ import annotations

import contextlib
import re
import subprocess
import sys
import threading
import time
from collections.abc import Callable, Iterator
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
        self.written: int | None = None   # the count of the last line, None before the first
        self.started = self.at = clock()  # at: when the last line was written
        self.tty = self.out.isatty()

    def update(self, done: int) -> None:
        self.done = min(done, self.total) if self.total is not None and self.unit == BYTES else done
        now = self.clock()
        if now - self.at >= INTERVAL or (self.written is not None and self.done == self.total):
            self._write(now)

    def add(self, count: int) -> None:
        self.update(self.done + count)

    def end(self) -> None:
        """The last count, once the transfer or the wait has written one"""
        if self.written is None:
            return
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


@contextlib.contextmanager
def waiting(limit: int, out: IO[str] | None = None) -> Iterator[None]:
    """Writes the whole seconds since its start against limit, once a second, while its body waits"""
    meter = Meter(limit, SECONDS, out=out)
    stop = threading.Event()

    def tick() -> None:
        while True:
            meter.update(int(time.monotonic() - meter.started))
            if stop.wait(INTERVAL):
                return

    ticker = threading.Thread(target=tick, daemon=True)
    ticker.start()
    try:
        yield
    finally:
        stop.set()
        ticker.join()
        meter.end()


def copy(src: BinaryIO, dst: BinaryIO, meter: Meter) -> int:
    """src copied to dst to its end, counted on meter; the bytes copied"""
    while chunk := src.read(CHUNK):
        dst.write(chunk)
        meter.add(len(chunk))
    meter.end()
    return meter.done


def stream(cmd: list[str], dst: BinaryIO, meter: Meter, timeout: float) -> subprocess.CompletedProcess[bytes]:
    """cmd's stdout copied to dst as it comes, counted on meter, its stderr kept; as subprocess.run
    with stdout=dst, a cmd still running after timeout seconds is killed and TimeoutExpired raised"""
    proc = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    err: list[bytes] = []
    killed: list[bool] = []
    reader = threading.Thread(target=lambda: err.append(proc.stderr.read()), daemon=True)
    timer = threading.Timer(timeout, lambda: (killed.append(True), proc.kill()))
    reader.start()
    timer.start()
    try:
        copy(proc.stdout, dst, meter)
        rc = proc.wait()
    except BaseException:
        proc.kill()
        proc.wait()
        raise
    finally:
        timer.cancel()
        proc.stdout.close()
    reader.join()
    proc.stderr.close()
    if killed:
        raise subprocess.TimeoutExpired(cmd, timeout, stderr=b"".join(err))
    return subprocess.CompletedProcess(cmd, rc, None, b"".join(err))
