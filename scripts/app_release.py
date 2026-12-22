#!/usr/bin/env python3
"""
app_release.py - The releases of app/ui and hng-core (.github/workflows/app-release.yml)

The web app and the Rust library of the device tools have tags and versions of their own, apart
from the firmware's v* tags (docs/APP_RELEASES.md):

  ui-v<x.y.z>        app/ui
  hng-core-v<x.y.z>  app/core

  app_release.py check <tag>   the tag fits the version in the tree and its commit is on main;
                               writes component=, version= and title= to $GITHUB_OUTPUT
  app_release.py notes <tag>   prints the release notes
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tomllib
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
REPO_URL = "https://github.com/Harmony-NG/harmony-ng"
TAG_RE = re.compile(r"([a-z-]+)-v((?:0|[1-9]\d*)(?:\.(?:0|[1-9]\d*)){2})")
# GitHub refuses a release body over 125000 characters
MAX_COMMITS = 200


class ReleaseError(Exception):
    """The tag cannot be released; the message says why"""


def ui_versions(root: Path) -> dict[str, str]:
    package = json.loads((root / "app/ui/package.json").read_text(encoding="utf-8"))
    lock = json.loads((root / "app/ui/package-lock.json").read_text(encoding="utf-8"))
    return {
        "app/ui/package.json": package["version"],
        "app/ui/package-lock.json": lock["version"],
        "app/ui/package-lock.json (packages)": lock["packages"][""]["version"],
    }


def core_versions(root: Path) -> dict[str, str]:
    """The lock file is left to the checks: cargo --locked refuses one that does not fit"""
    manifest = tomllib.loads((root / "app/Cargo.toml").read_text(encoding="utf-8"))
    return {"app/Cargo.toml": manifest["workspace"]["package"]["version"]}


@dataclass(frozen=True)
class Component:
    title: str
    paths: tuple[str, ...]
    versions: Callable[[Path], dict[str, str]]
    usage: str  # "{version}" stands for the version


COMPONENTS = {
    "ui": Component(
        title="Harmony-NG web app",
        paths=("app/ui",),
        versions=ui_versions,
        usage="`harmony-ng-ui-v{version}.tar.gz` holds the built app, with `index.html` at its root. "
              "Pin its SHA-256 from `SHA256SUMS`.",
    ),
    "hng-core": Component(
        title="hng-core",
        paths=("app/core", "app/Cargo.toml", "app/Cargo.lock"),
        versions=core_versions,
        usage="```toml\n"
              f'hng-core = {{ git = "{REPO_URL}", tag = "hng-core-v{{version}}" }}\n'
              "```",
    ),
}


def parse_tag(tag: str) -> tuple[str, str]:
    """The component and version of a tag"""
    m = TAG_RE.fullmatch(tag)
    if not m or m[1] not in COMPONENTS:
        names = " or ".join(f"{name}-v<x.y.z>" for name in COMPONENTS)
        raise ReleaseError(f"{tag!r} is not a tag of an app release: {names}")
    return m[1], m[2]


def git(root: Path, *args: str) -> str:
    return subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True, text=True).stdout.strip()


def check(root: Path, tag: str, main: str = "origin/main") -> dict[str, str]:
    name, version = parse_tag(tag)
    component = COMPONENTS[name]
    for file, found in component.versions(root).items():
        if found != version:
            raise ReleaseError(f"{tag} is tagged on a tree whose {file} says {found}")
    merged = subprocess.run(["git", "-C", str(root), "merge-base", "--is-ancestor", "HEAD", main])
    if merged.returncode != 0:
        raise ReleaseError(f"the commit of {tag} is not on {main}")
    return {"component": name, "version": version, "title": f"{component.title} v{version}"}


def previous_tag(tags: list[str], tag: str) -> str | None:
    """The newest release of the same component before this one"""
    def key(version: str) -> tuple[int, ...]:
        return tuple(map(int, version.split(".")))

    name, version = parse_tag(tag)
    older = [(key(m[2]), t) for t in tags
             if (m := TAG_RE.fullmatch(t)) and m[1] == name and key(m[2]) < key(version)]
    return max(older)[1] if older else None


def notes(root: Path, tag: str) -> str:
    name, version = parse_tag(tag)
    component = COMPONENTS[name]
    firmware = (root / "VERSION").read_text(encoding="utf-8").strip()
    lines = [
        component.usage.replace("{version}", version),
        "",
        f"Commit {git(root, 'rev-parse', 'HEAD')}, on firmware v{firmware}. For apps built on Harmony-NG: "
        f"to install Harmony-NG, take the [latest release]({REPO_URL}/releases/latest).",
        "",
    ]
    previous = previous_tag(git(root, "tag", "-l", f"{name}-v*").split(), tag)
    if previous is None:
        return "\n".join([*lines, "First release."])
    commits = git(root, "log", "--no-merges", "--format=- %s (%h)", f"{previous}..HEAD", "--",
                  *component.paths).splitlines()
    lines += [f"### Changes since {previous}", "", *(commits[:MAX_COMMITS] or ["No code changes."])]
    if len(commits) > MAX_COMMITS:
        lines.append(f"- and {len(commits) - MAX_COMMITS} more")
    return "\n".join([*lines, "", f"[Full comparison]({REPO_URL}/compare/{previous}...{tag})"])


def main() -> int:
    parser = argparse.ArgumentParser(description="Releases of app/ui and hng-core (docs/APP_RELEASES.md)")
    parser.add_argument("action", choices=("check", "notes"))
    parser.add_argument("tag")
    args = parser.parse_args()
    try:
        if args.action == "notes":
            print(notes(REPO_ROOT, args.tag))
            return 0
        outputs = "".join(f"{key}={value}\n" for key, value in check(REPO_ROOT, args.tag).items())
    except ReleaseError as e:
        print(f"::error::{e}", file=sys.stderr)
        return 1
    print(outputs, end="")
    if output_file := os.environ.get("GITHUB_OUTPUT"):
        with open(output_file, "a", encoding="utf-8") as f:
            f.write(outputs)
    return 0


if __name__ == "__main__":
    sys.exit(main())
