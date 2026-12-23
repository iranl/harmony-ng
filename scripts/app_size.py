#!/usr/bin/env python3
"""
app_size.py - The web app's size at each firmware release (.github/workflows/release.yml)

Each release carries app-ui-size.json: the sizes of its app/ui, as `npm run size -- --json` measured
them, after those of the releases before it. The history comes from the newest release that has the
file, so a release without one leaves no hole behind it. Pre-releases and drafts do not count: a
release is compared with the full release before it. generate_release_notes.py writes the last
two sizes in the notes.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from itertools import chain
from pathlib import Path

ASSET = "app-ui-size.json"


def gh_api(*args: str) -> str:
    return subprocess.run(["gh", "api", *args], check=True, capture_output=True, text=True).stdout


def published_history(repo: str) -> list[dict]:
    """The sizes recorded so far, oldest first; empty when no full release has the file"""
    pages = json.loads(gh_api("--paginate", "--slurp", f"repos/{repo}/releases?per_page=100"))
    for release in chain.from_iterable(pages):
        if release["prerelease"] or release["draft"]:
            continue
        for asset in release["assets"]:
            if asset["name"] == ASSET:
                return json.loads(gh_api("-H", "Accept: application/octet-stream",
                                         f"repos/{repo}/releases/assets/{asset['id']}"))
    return []


def record(history: list[dict], version: str, size: dict) -> list[dict]:
    """The history with this version last, once: a release that is run again replaces its entry"""
    return [*(entry for entry in history if entry["version"] != version), {"version": version, **size}]


def _kib(size: int) -> str:
    return f"{size / 1024:.1f} KiB"


def notes_line(assets: str | Path) -> str | None:
    """The size for the release notes, next to the release before; None when it was not recorded"""
    path = Path(assets) / ASSET
    if not path.is_file():
        return None
    history = json.loads(path.read_text(encoding="utf-8"))
    if not history:
        return None
    *before, now = history
    line = (f"New app, gzipped: first load {_kib(now['first_load'])}, "
            f"whole app {_kib(now['whole_app'])} in {now['files']} files")
    if before:
        last = before[-1]
        line += f" (v{last['version']}: {_kib(last['first_load'])}, {_kib(last['whole_app'])}, {last['files']} files)"
    return line + "."


def main() -> int:
    parser = argparse.ArgumentParser(description="Add the web app's size to the history of the releases")
    parser.add_argument("--version", required=True)
    parser.add_argument("--repo", required=True, help="owner/repo, whose releases hold the history")
    parser.add_argument("--size", required=True, type=Path, help="file written by `npm run size -- --json`")
    parser.add_argument("--assets", required=True, type=Path, help=f"folder of the release's files, for {ASSET}")
    args = parser.parse_args()
    size = json.loads(args.size.read_text(encoding="utf-8"))
    history = record(published_history(args.repo), args.version.lstrip("v"), size)
    (args.assets / ASSET).write_text(json.dumps(history, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
