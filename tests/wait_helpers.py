#!/usr/bin/env python3
"""
Waits with a deadline for the tests, instead of a fixed sleep and then a check. Every deadline
is on time.monotonic(). Pure stdlib.

  wait_for(pred, timeout=5.0, interval=0.02)
      calls pred() until it returns a true value; returns that value, or pred()'s last
      (false) value at the deadline.
  wait_stable(fn, quiet=0.2, timeout=5.0, interval=0.02)
      calls fn() until its value has not changed for `quiet` seconds (a count that stopped
      growing); returns the last value (also at the deadline).
  log_mark(path)
      the current size of a log file, for wait_log(..., since=mark).
  wait_log(path_or_follower, pattern, timeout=5.0, since=0, count=1)
      waits until a log file (or a LogFollower) holds `count` matches of `pattern` after
      `since`; returns the count-th re.Match, None at the deadline. A str pattern is plain
      text, a compiled re.Pattern a regular expression.
  LogFollower(path, interval=0.002)
      a thread that reads a log as it grows and stamps each line with the time it was read;
      mark(), since(mark), wait(pattern, timeout, since, count).

The C tests have the same in tests/wait_until.h.
"""

import os
import re
import threading
import time


def _compile(pattern):
    if isinstance(pattern, re.Pattern):
        return pattern
    if isinstance(pattern, bytes):
        pattern = pattern.decode("utf-8", "replace")
    return re.compile(re.escape(pattern))


def wait_for(pred, timeout=5.0, interval=0.02):
    """pred()'s first true value, or its last value when `timeout` seconds have passed (pred is
    called once more at the deadline).

        st = wait_for(lambda: hub.http_get("/api/status")[1].get("state") == 0, 5)
    """
    deadline = time.monotonic() + timeout
    while True:
        value = pred()
        if value:
            return value
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return value
        time.sleep(min(interval, remaining))


def wait_stable(fn, quiet=0.2, timeout=5.0, interval=0.02):
    """fn()'s value once it has stayed the same for `quiet` seconds (or the last value at the
    deadline). For "all events arrived": wait for the expected count with wait_for, then
    wait_stable for no more.

        n = wait_stable(lambda: len(fake.events), quiet=0.3, timeout=3)
    """
    deadline = time.monotonic() + timeout
    value = fn()
    since = time.monotonic()
    while True:
        now = time.monotonic()
        if now - since >= quiet or now >= deadline:
            return value
        time.sleep(min(interval, max(0.0, deadline - now)))
        new = fn()
        if new != value:
            value, since = new, time.monotonic()


def log_mark(path):
    """Size of the file in bytes (0 when it does not exist yet)"""
    try:
        return os.path.getsize(path)
    except OSError:
        return 0


def wait_log(path_or_follower, pattern, timeout=5.0, since=0, count=1):
    """The count-th match of `pattern` in the log after `since`, or None at the deadline.

    path_or_follower: a file path (since = a byte offset from log_mark()) or a LogFollower
    (since = a line index from its mark()). pattern: plain text (str) or a compiled regular
    expression.

        m = log_mark(log_path)
        hub.http_post("/api/mqtt-save", cfg)
        assert wait_log(log_path, "MQTT: connected", 10, since=m)
    """
    if isinstance(path_or_follower, LogFollower):
        hit = path_or_follower.wait(pattern, timeout, since=since, count=count)
        return hit[2] if hit else None
    rx = _compile(pattern)
    deadline = time.monotonic() + timeout
    while True:
        try:
            with open(path_or_follower, "rb") as f:
                f.seek(since)
                text = f.read().decode("utf-8", "replace")
        except OSError:
            text = ""
        found = list(rx.finditer(text))
        if len(found) >= count:
            return found[count - 1]
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return None
        time.sleep(min(0.02, remaining))


class LogFollower(threading.Thread):
    """Reads a log file as it grows and keeps (time.monotonic() when read, line) pairs in
    `lines`. Start it with start() (or use it as a context manager), stop with stop().

    The stamp is the time of the read, `interval` seconds of polling at most after the write
    (2 ms by default; was 10 ms). Lines that came in one read share a stamp: `batch[i]` is the
    number of lines read together with lines[i] (1 = the stamp is the line's own read).
    The daemon log has no time of its own: a gap that is what a test checks needs a bound well
    clear of this, or a stamp the daemon writes."""

    def __init__(self, path, interval=0.002):
        threading.Thread.__init__(self, daemon=True)
        self.path = path
        self.interval = interval
        self.lines = []
        self.batch = []
        self.lock = threading.Lock()
        self.cond = threading.Condition(self.lock)
        self.stop_flag = False

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, *exc):
        self.stop()
        return False

    def run(self):
        pos, part, f = 0, b"", None
        try:
            while not self.stop_flag:
                if f is None:
                    try:
                        f = open(self.path, "rb")
                    except OSError:
                        f = None
                data = b""
                if f is not None:
                    f.seek(pos)
                    data = f.read()
                    pos = f.tell()
                elif f is not None:
                    # truncated (a new start with the same log_path) or replaced: from the top
                    try:
                        st = os.stat(self.path)
                        if st.st_ino != os.fstat(f.fileno()).st_ino or st.st_size < pos:
                            f.close()
                            f, pos, part = None, 0, b""
                    except OSError:
                        pass
                if data:
                    now = time.monotonic()
                    part += data
                    *full, part = part.split(b"\n")
                    with self.cond:
                        for ln in full:
                            self.lines.append((now, ln.decode("utf-8", "replace")))
                            self.batch.append(len(full))
                        self.cond.notify_all()
                time.sleep(self.interval)
        finally:
            if f is not None:
                f.close()

    def stop(self):
        self.stop_flag = True
        if self.is_alive() and threading.current_thread() is not self:
            self.join(timeout=1.0)

    def mark(self):
        with self.lock:
            return len(self.lines)

    def since(self, mark):
        with self.lock:
            return list(self.lines[mark:])

    def wait(self, pattern, timeout=5.0, since=None, count=1):
        """(time, line, re.Match) of the count-th line after `since` (a mark(); None = from
        the start) that matches `pattern`, or None at the deadline. pattern: plain text (str)
        or a compiled regular expression.

            m = log.mark()
            cmdc.publish(BASE + "/cmd", ...)
            hit = log.wait("MQTT seq [2/2]", 3, since=m)
        """
        rx = _compile(pattern)
        deadline = time.monotonic() + timeout
        start = since or 0
        n = 0
        with self.cond:
            while True:
                while start < len(self.lines):
                    t, ln = self.lines[start]
                    start += 1
                    mt = rx.search(ln)
                    if mt:
                        n += 1
                        if n >= count:
                            return t, ln, mt
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    return None
                self.cond.wait(remaining)
