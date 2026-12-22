#!/usr/bin/env python3
"""Make the links of the documents in a release bundle work outside the repository.

    python scripts/pin_bundle_docs.py staging_hub

A bundle holds only a few of the repository's documents. Each relative link or image in its
README.md and docs/*.md whose target is not in the bundle is pointed at that file on GitHub, at
the commit that is packaged: the tag of a version that is released again stays at its first
commit. Links to files in the bundle stay relative, so they work offline. A link to a file the
repository does not have either is an error, and so is a relative reference-style definition
("[api]: API.md"), which is not pinned (.github/workflows/release.yml).
"""

from __future__ import annotations

import argparse
import pathlib
import posixpath
import re
import subprocess
import sys
from urllib.parse import unquote

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
REPO = "Harmony-NG/harmony-ng"
# ](target), ](target "title"), src="target", srcset="target" (one image), href="target"
LINK = re.compile(r"""(?P<pre>\]\(\s*|\b(?:src(?:set)?|href)=["'])(?P<target>[^)\s"']+)""")
# [name]: target (a footnote "[^1]: text" is none)
REFERENCE = re.compile(r"^[ \t>]*\[[^\]^][^\]]*\]:[ \t]*(?P<target>\S+)", re.M)
# Code is left alone: fenced blocks, then `inline code` on one line
CODE = re.compile(r"^[ \t>]*(?P<fence>`{3,}|~{3,}).*?^[ \t>]*(?P=fence)[ \t]*$|(?P<tick>`+)[^\n]*?(?P=tick)", re.M | re.S)
EXTERNAL = re.compile(r"^(?:[a-z][a-z0-9+.-]*:|//|#)", re.I)
IMAGE = (".png", ".jpg", ".jpeg", ".gif", ".svg", ".webp")


def relative_links(text: str, pattern: re.Pattern = LINK) -> list[re.Match]:
    """The links of a Markdown text that are relative to its file (not those in code)."""
    code = [m.span() for m in CODE.finditer(text)]
    return [m for m in pattern.finditer(text)
            if not EXTERNAL.match(m["target"]) and not any(a <= m.start() < b for a, b in code)]


def pin(text: str, folder: str, staging: pathlib.Path, ref: str) -> tuple[str, list[str]]:
    """The text of a document in folder ("" or "docs") with its links pinned, and the links
    that stay broken: no such file, or a reference-style definition."""
    out, pos = [], 0
    broken = [m["target"] for m in relative_links(text, REFERENCE)]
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
            url = f"https://raw.githubusercontent.com/{REPO}/{ref}/{full}"
        else:
            url = f"https://github.com/{REPO}/{'tree' if src.is_dir() else 'blob'}/{ref}/{full}{hash_}{anchor}"
        out += [text[pos:m.start("target")], url]
        pos = m.end("target")
    return "".join(out) + text[pos:], broken


def main() -> int:
    ap = argparse.ArgumentParser(description="Pin the links of a release bundle's documents to the packaged commit")
    ap.add_argument("--ref", help="commit the links go to (default: the one checked out)")
    ap.add_argument("staging", type=pathlib.Path, help="the bundle's folder before it is packed")
    a = ap.parse_args()
    if a.ref:
        ref = a.ref
    else:
        try:
            ref = subprocess.run(["git", "-C", str(REPO_DIR), "rev-parse", "HEAD"],
                                 check=True, capture_output=True, text=True).stdout.strip()
        except (subprocess.CalledProcessError, FileNotFoundError) as exc:
            print(f"Error: could not determine git commit ({exc}); pass --ref <commit>", file=sys.stderr)
            return 1
    failed = False
    for doc in [a.staging / "README.md", *sorted((a.staging / "docs").glob("*.md"))]:
        folder = "" if doc.parent == a.staging else "docs"
        text, broken = pin(doc.read_text(encoding="utf-8"), folder, a.staging, ref)
        for target in broken:
            print(f"Error: {doc}: {target} is not in the repository, or is a reference-style link", file=sys.stderr)
            failed = True
        doc.write_text(text, encoding="utf-8", newline="\n")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
