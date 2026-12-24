"""tools/uncut.py: the part of a tool a stop must not cut (the lines that mark it, SIGINT held)."""

from __future__ import annotations

import contextlib
import io
import os
import pathlib
import signal
import subprocess
import sys
import threading
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import uncut  # noqa: E402

from wait_helpers import wait_for  # noqa: E402


def slow_to_end(proc: subprocess.Popen, installer):
    """For a stop with a limit shorter than the tool's uncut part: the waits on proc in that part are the
    real ones and never say that it ended, the first one after it always runs out (a tool that takes some
    time to end), and the next one lasts until proc has ended. So the limit must start again at the end of
    the part, and a loaded machine does not make the tool miss it. A tool that is killed (Windows) keeps
    the real waits, and only a few of them after the part (KILL_WAIT, counted whatever the load)."""
    real_wait, waits_after = proc.wait, 0

    def wait(timeout=None):
        nonlocal waits_after
        if timeout is None:   # it was killed
            return real_wait(timeout)
        if installer.tool_uncut:
            waits_after = 0
            code = real_wait(timeout)
            if not wait_for(lambda: not installer.tool_uncut):
                return code   # it ended without the line that ends the part
            raise subprocess.TimeoutExpired(proc.args, timeout)   # ended in this very wait: the limit counts first
        waits_after += 1
        if installer.windows:
            assert waits_after <= 6, "a tool stopped on Windows is killed within KILL_WAIT of the part's end"
            return real_wait(timeout)
        if waits_after == 1:
            raise subprocess.TimeoutExpired(proc.args, timeout)
        return real_wait(30)
    return mock.patch.object(proc, "wait", wait)


def section(body) -> tuple[list[str], BaseException | None]:
    """The lines a section around body prints, and what it raised"""
    out, raised = io.StringIO(), None
    with contextlib.redirect_stdout(out):
        try:
            with uncut.section("writing"):
                body()
        except BaseException as e:   # noqa: BLE001 - KeyboardInterrupt is what is checked
            raised = e
    return out.getvalue().splitlines(), raised


@unittest.skipIf(os.name == "nt", "POSIX signals")
class HeldSigint(unittest.TestCase):
    def test_a_sigint_waits_for_the_end_of_the_part(self):
        done = []
        lines, raised = section(lambda: (signal.raise_signal(signal.SIGINT), done.append(True)))
        self.assertEqual(done, [True], "the part ran to its end")
        self.assertIsInstance(raised, KeyboardInterrupt)
        self.assertEqual(lines, [uncut.START + "writing", uncut.END])

    def test_a_sigint_right_after_the_start_line_is_held(self):
        """The installer forwards a stop as soon as it reads the start line: the hold is in place by then"""
        class Out(io.StringIO):
            def write(self, s):
                n = super().write(s)
                if s.startswith(uncut.START):
                    signal.raise_signal(signal.SIGINT)
                return n

        done, out = [], Out()
        with contextlib.redirect_stdout(out), self.assertRaises(KeyboardInterrupt):
            with uncut.section("writing"):
                done.append(True)
        self.assertEqual(done, [True], "the part ran to its end")
        self.assertEqual(out.getvalue().splitlines(), [uncut.START + "writing", uncut.END])

    def test_the_handler_comes_back(self):
        before = signal.getsignal(signal.SIGINT)
        section(lambda: None)
        self.assertIs(signal.getsignal(signal.SIGINT), before)


class Lines(unittest.TestCase):
    def test_no_sigint_nothing_raised(self):
        self.assertEqual(section(lambda: None), ([uncut.START + "writing", uncut.END], None))

    def test_an_error_goes_on_and_the_end_is_said(self):
        lines, raised = section(lambda: sys.exit("write failed"))
        self.assertEqual((lines[-1], str(raised)), (uncut.END, "write failed"))

    def test_outside_the_main_thread_only_the_lines(self):
        """signal.signal() works in the main thread only"""
        found = []
        thread = threading.Thread(target=lambda: found.append(section(lambda: None)))
        thread.start()
        thread.join()
        self.assertEqual(found, [([uncut.START + "writing", uncut.END], None)])


if __name__ == "__main__":
    unittest.main()
