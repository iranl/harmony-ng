"""The parts of a tool that a stop must not cut: a write to a kernel volume or partition, and what
must follow it (the restart, the confirmation of the new system).

    with uncut.section("writing the kernel"):
        ...

A line on stdout marks where such a part starts (START + what) and where it ends (END):
tools/install_core.py reads them in the tool's output, never kills the tool in between, and tells
the installer app (the step event's "uncut"), which then never ends the process tree either.
Ctrl+C, or the installer's SIGINT, is held until the part ends and then raised. Standard library
only: every bundle has this file next to the tools.
"""

from __future__ import annotations

import contextlib
import signal
import threading
from collections.abc import Iterator

START = ">>> Do not stop now: "
END = "<<< Safe to stop again"


@contextlib.contextmanager
def section(what: str) -> Iterator[None]:
    """what runs in it is not cut by SIGINT: a SIGINT that comes meanwhile is raised as
    KeyboardInterrupt once it ends (an error raised in it goes on as it is). Outside the main thread
    no signal handler can be set: only the lines are written."""
    held: list[int] = []
    previous = None
    # the handler first: the installer forwards a stop as soon as it reads START, and expects it held
    if threading.current_thread() is threading.main_thread():
        previous = signal.signal(signal.SIGINT, lambda signum, _frame: held.append(signum))
    try:
        print(START + what, flush=True)
        yield
    finally:
        if previous is not None:
            signal.signal(signal.SIGINT, previous)
        print(END, flush=True)
    if held:
        raise KeyboardInterrupt
