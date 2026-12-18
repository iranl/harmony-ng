"""Where the host tools keep their backups.

Run from a git checkout or an extracted release bundle, a tool keeps the backups/ folder it
always used. Installed anywhere else (a distro package or Flatpak, often read-only), or run from
the installer app's archive, it uses $XDG_STATE_HOME/harmony-ng/backups
(~/.local/state/harmony-ng/backups when that is unset), created private to the user (mode 0700).
--backup-dir and then HNG_BACKUP_DIR come before both.

--backup-dir is handed on as HNG_BACKUP_DIR, so the tools a tool runs (deploy_hub.py runs
backup_hub.py, factory_reset.py runs restore_stock.py) keep their backups in the same folder.
The name is the one hng-core (docs/APP_TOOLS_DESIGN.md) can take over.
"""

from __future__ import annotations

import argparse
import os
import pathlib

ENV_VAR = "HNG_BACKUP_DIR"
OPTION = "--backup-dir"
# The root of a checkout or a bundle (the folder above tools/) has one of these: a git checkout
# (.git is a file in a worktree), a source tree without .git (payload/, as backup_hub.py has
# always checked), the Hub bundle (deploy_hub.py), the remote bundle (deploy_remote.py). A distro
# package that installs the tools elsewhere installs none of them.
IN_PLACE_MARKERS = (".git", "payload", "deploy_hub.py", "deploy_remote.py")
# The installer app's archive (scripts/package_installer.py) has the Hub bundle and, in remote/,
# the remote bundle, each with this file. It is unpacked in Downloads, or is inside the macOS app,
# which can be read-only: the stock backup, the only way back, must outlive it.
PORTABLE_MARKER = "PORTABLE"


def runs_in_place(root: pathlib.Path) -> bool:
    """root (the folder above the tool's own folder) is a checkout or an extracted bundle, not
    the installer app's."""
    return not (root / PORTABLE_MARKER).exists() and any((root / name).exists() for name in IN_PLACE_MARKERS)


def state_backup_dir() -> pathlib.Path:
    """$XDG_STATE_HOME/harmony-ng/backups; a relative XDG_STATE_HOME is ignored (XDG base directory spec)."""
    base = os.environ.get("XDG_STATE_HOME", "")
    state = pathlib.Path(base) if os.path.isabs(base) else pathlib.Path.home() / ".local" / "state"
    return state / "harmony-ng" / "backups"


def resolve(in_place_dir: pathlib.Path, *, in_place: bool) -> pathlib.Path:
    """The backups folder: HNG_BACKUP_DIR (also set by --backup-dir), else in_place_dir (the
    tool's backups/ as before) when it runs in place, else state_backup_dir(). Makes nothing."""
    chosen = os.environ.get(ENV_VAR, "")
    if chosen:
        return pathlib.Path(chosen)
    return in_place_dir if in_place else state_backup_dir()


def add_option(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(OPTION, type=pathlib.Path, metavar="DIR",
                        help=f"folder for the backups, instead of backups/ (also ${ENV_VAR}; installed outside a "
                             f"checkout or release bundle: $XDG_STATE_HOME/harmony-ng/backups)")


def use_option(value: pathlib.Path | None) -> None:
    """--backup-dir, when given: in force for this tool and the tools it runs."""
    if value is not None:
        os.environ[ENV_VAR] = os.path.abspath(value)


def mkdir(path: pathlib.Path) -> None:
    """Make the backups folder. The default under XDG_STATE_HOME, and any part of it that is
    missing, is made with mode 0700; any other folder is made as the tools always made it."""
    if path != state_backup_dir():
        path.mkdir(parents=True, exist_ok=True)
        return
    missing = []
    p = path
    while not p.exists():
        missing.append(p)
        p = p.parent
    for p in reversed(missing):
        p.mkdir(mode=0o700, exist_ok=True)


def find(path: pathlib.Path, backup_dir: pathlib.Path, in_place_dir: pathlib.Path) -> pathlib.Path:
    """A backup named on the command line. Where the backups are not in backups/ of the tree,
    a relative path that does not exist ("backups/<name>" as the docs write it, or "<name>")
    is looked up in backup_dir. Anything else is returned as given."""
    if path.exists() or path.is_absolute() or backup_dir == in_place_dir:
        return path
    rel = pathlib.Path(*path.parts[1:]) if len(path.parts) > 1 and path.parts[0] == "backups" else path
    candidate = backup_dir / rel
    return candidate if candidate.exists() else path
