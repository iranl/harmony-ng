"""Skipping a backup, before it starts or while it runs (issue #805 section 8.4).

A backup is skipped without a word only when a complete backup of this very device is on the
computer already (the tool that takes it knows how to tell). Without one, skipping can lose the only
way back: the remote's original "kernel2" can be saved only before its first switch to the Linux
6.18 system (docs/FIRST_INSTALL_REMOTE.md section 8), and the Hub's stock backup is the only way back
to Logitech's firmware. Then the tool asks QUESTION, which --yes never answers
(tools/install_core.py TOOL_CONFIRM asks it all the same); --no-backup-without-rollback answers it
for a script.

While a backup runs, a skip is asked for by creating the --skip-file (the installer app does, for its
Skip button): the tool stops the transfer, deletes what it read, and goes on as with --no-backup. The
tool deletes the file when it starts and once it has read it, so an old one never skips a later
backup.

A skipped backup ends with one of the lines SKIPPED_NONE or SKIPPED_KEPT (+ the backup's path) on
stdout: tools/install_remote.py and tools/install_hub.py read them, so never reword them.
"""

from __future__ import annotations

import argparse
import contextlib
import pathlib
import sys
from collections.abc import Iterator

QUESTION = "Go on without a backup? [y/N] "
# What a root without the Hub's stock backup loses (tools/root_hub_usb.py, tools/root_hub_lan.py): no
# backup on the computer can be told to be this Hub's, so it is always asked
HUB_STOCK_WHY = ("The stock backup of this Hub (/cache and /data) is taken only now, while it is still stock, and no "
                 "backup on this computer can be told to be this Hub's: without one there is no way back to "
                 "Logitech's firmware.")
SKIPPED_NONE = "Backup skipped: no rollback backup of this device is on this computer"
SKIPPED_KEPT = "Backup skipped: the complete backup kept for a rollback is "


# where a backup that --skip-file can skip starts and ends in a tool's output: tools/install_core.py
# reads them, and the window shows its Skip button in between
SKIPPABLE = "[backup] running: it can be skipped"
SKIPPABLE_END = "[backup] no longer running"


def add_options(ap: argparse.ArgumentParser, skip_file: bool = True) -> None:
    """--no-backup-without-rollback, and --skip-file where a running backup can be skipped"""
    ap.add_argument("--no-backup-without-rollback", action="store_true",
                    help="with --no-backup, or a skip while the backup runs: go on without asking even when no "
                         "complete backup of this device is on this computer (there is then no way back)")
    if skip_file:
        ap.add_argument("--skip-file", type=pathlib.Path, metavar="PATH",
                        help="while the backup runs, a file created at PATH skips it (the installer app's Skip)")


def refuse_or_skip(why: str, unattended: bool, only_backup: bool) -> None:
    """--no-backup of a tool that cannot tell a backup of this device: asked (confirmed); a no stops the
    tool before it changes anything, a yes says SKIPPED_NONE, and ends a run that was only the backup"""
    if not confirmed(why, unattended):
        sys.exit("Nothing was changed. Run this tool again without --no-backup to take the backup.")
    print(SKIPPED_NONE, flush=True)
    if only_backup:
        sys.exit(0)


class SkipRequest:
    """Whether the --skip-file asks for a skip (a callable); None as path: never"""

    def __init__(self, path: pathlib.Path | None):
        self.path = path
        self.clear()

    def __call__(self) -> bool:
        return self.path is not None and self.path.exists()

    def clear(self) -> None:
        if self.path is not None:
            self.path.unlink(missing_ok=True)


@contextlib.contextmanager
def skippable(skip: SkipRequest) -> Iterator[None]:
    """Around the transfer of a backup: says when the --skip-file is looked at, if there is one"""
    if skip.path is None:
        yield
        return
    print(SKIPPABLE, flush=True)
    try:
        yield
    finally:
        print(SKIPPABLE_END, flush=True)


def confirmed(why: str, unattended: bool) -> bool:
    """Whether to go on without a backup when none of this device is on the computer: why says what
    is lost; asked unless unattended (--no-backup-without-rollback). The end of the input is a no."""
    if unattended:
        print(f"[!] {why}\n[!] --no-backup-without-rollback: going on without a backup.", flush=True)
        return True
    try:   # one line: the installers' window shows the question's line alone (tool_confirm)
        return input(f"[!] {why} {QUESTION}").strip().lower() in ("y", "yes")
    except EOFError:
        return False
