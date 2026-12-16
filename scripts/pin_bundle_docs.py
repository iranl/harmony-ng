#!/usr/bin/env python3
"""Make the links of the documents in a release bundle work outside the repository.

    python scripts/pin_bundle_docs.py --version 4.0.0 staging_hub

A bundle holds only a few of the repository's documents. Each relative link or image in its
README.md and docs/*.md whose target is not in the bundle is pointed at that file on GitHub, at
the tag of the release. Links to files in the bundle stay relative, so they work offline. A
link to a file the repository does not have either is an error (.github/workflows/release.yml).
"""

from __future__ import annotations

import argparse
import pathlib
import posixpath
import re
import sys
from urllib.parse import unquote

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
REPO = "iranl/harmony-ng"
# ](target), ](target "title"), src="target", href="target"
LINK = re.compile(r"""(?P<pre>\]\(\s*|\b(?:src|href)=["'])(?P<target>[^)\s"']+)""")
# Code is left alone: fenced blocks, then `inline code` on one line
CODE = re.compile(r"^[ \t>]*(?P<fence>`{3,}|~{3,}).*?^[ \t>]*(?P=fence)[ \t]*$|(?P<tick>`+)[^\n]*?(?P=tick)", re.M | re.S)
EXTERNAL = re.compile(r"^(?:[a-z][a-z0-9+.-]*:|//|#)", re.I)
IMAGE = (".png", ".jpg", ".jpeg", ".gif", ".svg", ".webp")


def relative_links(text: str) -> list[re.Match]:
    """The links of a Markdown text that are relative to its file (not those in code)."""
    code = [m.span() for m in CODE.finditer(text)]
    return [m for m in LINK.finditer(text)
            if not EXTERNAL.match(m["target"]) and not any(a <= m.start() < b for a, b in code)]


def pin(text: str, folder: str, staging: pathlib.Path, version: str) -> tuple[str, list[str]]:
    """The text of a document in folder ("" or "docs") with its links pinned, and the links
    whose target is nowhere."""
    out, pos, broken = [], 0, []
    for m in relative_links(text):
        path, hash_, anchor = m["target"].partition("#")
        rel = posixpath.normpath(posixpath.join(folder, unquote(path)))
        if not rel.startswith("../") and (staging / rel).exists():
            continue
        src = REPO_DIR / rel
        if rel.startswith("../") or not src.exists():
            broken.append(m["target"])
            continue
        full = posixpath.normpath(posixpath.join(folder, path))
        if rel.lower().endswith(IMAGE):
            url = f"https://raw.githubusercontent.com/{REPO}/v{version}/{full}"
        else:
            url = f"https://github.com/{REPO}/{'tree' if src.is_dir() else 'blob'}/v{version}/{full}{hash_}{anchor}"
        out += [text[pos:m.start("target")], url]
        pos = m.end("target")
    return "".join(out) + text[pos:], broken


def main() -> int:
    ap = argparse.ArgumentParser(description="Pin the links of a release bundle's documents to the release tag")
    ap.add_argument("--version", required=True, help="release version, such as 4.0.0")
    ap.add_argument("staging", type=pathlib.Path, help="the bundle's folder before it is packed")
    a = ap.parse_args()
    failed = False
    for doc in [a.staging / "README.md", *sorted((a.staging / "docs").glob("*.md"))]:
        folder = "" if doc.parent == a.staging else "docs"
        text, broken = pin(doc.read_text(encoding="utf-8"), folder, a.staging, a.version.removeprefix("v"))
        for target in broken:
            print(f"Error: {doc}: {target} is not in the repository", file=sys.stderr)
            failed = True
        doc.write_text(text, encoding="utf-8", newline="\n")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
