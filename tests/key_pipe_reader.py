#!/usr/bin/env python3
"""
The reading end of hub_btstack's key pipe for hub_daemon tests. The mock hardware library
maps /tmp/bthid_input to <mock root>/bthid_input, so a test creates the FIFO there, holds it
open the way hub_btstack does and sees every command hub_daemon hands over, with the time it
arrived (CLOCK_MONOTONIC, in ms).

The arrival time "ms" is the time of the read() that brought the line. When the reader thread
runs late, two of the daemon's writes come in one read and share one "ms" (their gap looks like
0). For gaps, use "hub_ms": the daemon's own CLOCK_MONOTONIC ms of the write, from the TS line it
adds while debug logging is on and a key came in with the key trace (hw_action.c; give the
daemon extra_data_files={"debug_logging.conf": ""}). "shared" > 1 tells which "ms" are not the
command's own.

Used by test_live_key_gaps.py, test_key_trace.py, test_device_power.py and
test_combined_device.py. Pure stdlib.
"""

import os
import select
import threading
import time


def ts_times(lines):
    """The three ints of the last "TS <rx> <daemon> <write>" line in lines, or None"""
    for text in reversed(lines):
        parts = text.split()
        if len(parts) == 4 and parts[0] == "TS" and all(p.isdigit() for p in parts[1:]):
            return tuple(int(p) for p in parts[1:])
    return None


def gaps(commands, key="hub_ms"):
    """Gaps in ms between consecutive commands, from `key` ("hub_ms" or "ms"); None where a
    command has no value for it."""
    out = []
    for a, b in zip(commands, commands[1:]):
        if a.get(key) is None or b.get(key) is None:
            out.append(None)
        else:
            out.append(round(b[key] - a[key], 1))
    return out


class KeyPipeReader:
    """Collects a dict per command line:
      ms        arrival time (CLOCK_MONOTONIC ms) of the read() that brought it
      target    the bdaddr of the last TARGET line
      command   the line itself
      extra     the other lines ("TS ...") between the TARGET line and it
      ts        (rx_ms, daemon_ms, write_ms) of its TS line, or None
      hub_ms    write_ms of its TS line (the daemon's own stamp of the write), or None
      read      index in self.reads of the chunk that brought it
      shared    how many commands that chunk brought (> 1: "ms" is not the command's own)
      one_read  its TARGET line, extra lines and command came in one read (one write)
    Use as a context manager."""

    def __init__(self, mock_dir):
        self.path = os.path.join(mock_dir, "bthid_input")
        os.mkfifo(self.path)
        # read-write, as hub_btstack opens it: the FIFO stays open without a writer
        self.fd = os.open(self.path, os.O_RDWR | os.O_NONBLOCK)
        self.lock = threading.Lock()
        self.commands = []  # dicts: ms, target, command, extra (list of lines before the command)
        self.reads = []     # raw chunks, one per read()
        self._stop = False
        self._buf = b""
        self._target = ""
        self._extra = []
        self._first_read = None  # read index of the TARGET line of the command being built
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
        return False

    def _run(self):
        while not self._stop:
            ready, _, _ = select.select([self.fd], [], [], 0.05)
            if not ready:
                continue
            try:
                chunk = os.read(self.fd, 4096)
            except BlockingIOError:
                continue
            now = time.monotonic() * 1000.0
            if not chunk:
                continue
            with self.lock:
                idx = len(self.reads)
                self.reads.append(chunk)
                self._buf += chunk
                added = []
                while b"\n" in self._buf:
                    line, self._buf = self._buf.split(b"\n", 1)
                    text = line.decode("utf-8", "replace").strip()
                    if not text:
                        continue
                    if text.startswith("TARGET "):
                        self._target = text[7:]
                        self._first_read = idx
                    elif text.startswith("TS "):
                        self._extra.append(text)
                        if self._first_read is None:
                            self._first_read = idx
                    else:
                        ts = ts_times(self._extra)
                        first = idx if self._first_read is None else self._first_read
                        c = {"ms": now, "target": self._target, "command": text, "extra": self._extra,
                             "ts": ts, "hub_ms": ts[2] if ts else None, "read": idx,
                             "one_read": first == idx}
                        self.commands.append(c)
                        added.append(c)
                        self._extra = []
                        self._first_read = None
                for c in added:
                    c["shared"] = len(added)

    def wait(self, count, timeout=3.0):
        """Waits until `count` commands arrived (or the timeout); returns a copy of the list."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            with self.lock:
                if len(self.commands) >= count:
                    break
            time.sleep(0.005)
        with self.lock:
            return list(self.commands)

    def settle(self, timeout=3.0):
        """hub_daemon sends one RELEASE after its start, as soon as the pipe takes it (it tries
        once a second): waits for it and forgets it, so it does not land between a test's keys."""
        got = self.wait(1, timeout)
        self.clear()
        return [c["command"] for c in got] == ["RELEASE"]

    def clear(self):
        with self.lock:
            self.commands = []
            self.reads = []

    def close(self):
        self._stop = True
        self._thread.join(timeout=1.0)
        try:
            os.close(self.fd)
        except OSError:
            pass
