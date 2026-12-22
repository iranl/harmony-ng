#!/usr/bin/env python3
"""dev_ota_plan.py - the trusted first job of .github/workflows/dev-ota.yml (docs/DEV_BUILDS.md).

Runs from main's checkout, before any code of the build is run. It decides what is built and how
it is numbered; nothing it reads from the tree to build is executed (git show only):

  1. base = the higher of main's VERSION and the newest v<x.y.z> tag (a release made by pushing a
     tag does not push the bump to main). The build's own VERSION is never used: a pull request
     that sets 4.9.9 would leave a Hub with no way back to the stable release.
  2. No development builds until main's VERSION says 4.x (the Linux 6.18 system), and none while
     main's firmware has no development key (OTA_DEV_PUBKEYS): the nightly ends early with a
     notice, a dispatched build fails with the reason.
  3. The commit: nightly = main's head, and only that (a commit given for the nightly must be it;
     skipped when the published nightly is that commit, unless forced); pr = the 40-character commit given, which must be the head of the open pull request
     (fetched as refs/pull/<N>/head and compared: a new push needs a new dispatch); branch = the
     commit given, which must be the head of that branch of this repository.
  4. The tree must have the feature (payload/source/ota_channel.h and build/ci_build_all.sh: a
     build without them could never leave the development channel), the Linux 6.18 system
     (build/build_kernel6.sh), and main's payload/source/ota_keys.h byte for byte.
  5. version = <base>.<run number> (github.run_number: monotonic for this workflow file; do not
     rename it), channel = nightly | pr:<N> | branch:<folder>. The platform is not
     decided here: the build names it (build/output/platform) and the publisher checks it.

Writes key=value lines to $GITHUB_OUTPUT (or stdout). The pull request title is attacker text:
it is passed on only as an output that later steps read through env, never in a shell line.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
# The folder of a branch build: the branch name with "/" as "-". The same rule is in
# payload/source/ota_channel.h (ota_branch_folder_ok): 1-64 of A-Z a-z 0-9 . _ -, starting with a
# letter or a digit, no "..".
BRANCH_FOLDER_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$")
SHA_RE = re.compile(r"^[0-9a-f]{40}$")
REQUIRED_FILES = ("payload/source/ota_channel.h", "build/ci_build_all.sh", "build/build_kernel6.sh")
KEYS_FILE = "payload/source/ota_keys.h"


class PlanError(Exception):
    """A build that must not be made: the message says why"""


class PlanSkip(Exception):
    """Nothing to build now (the nightly only): the message says why. sweep: the published
    nightly is main's head already, so the workflow still removes the builds of closed pull
    requests and deleted branches (an ota-dev branch exists and main can follow it)"""

    def __init__(self, msg: str, sweep: bool = False):
        super().__init__(msg)
        self.sweep = sweep


def version_tuple(v: str) -> tuple[int, ...]:
    v = v.strip().lstrip("v")
    if not re.fullmatch(r"\d+(\.\d+)*", v):
        raise PlanError(f"not a version: {v!r}")
    return tuple(int(x) for x in v.split("."))


def compute_base(main_version: str, tags: list[str]) -> str:
    """The higher of main's VERSION and the newest plain release tag (vX.Y.Z)"""
    best = version_tuple(main_version)[:3]
    for t in tags:
        m = re.fullmatch(r"v(\d+)\.(\d+)\.(\d+)", t.strip())
        if m:
            best = max(best, tuple(int(x) for x in m.groups()))
    return ".".join(str(x) for x in best)


def branch_folder(name: str) -> str:
    folder = name.replace("/", "-")
    if not BRANCH_FOLDER_RE.match(folder) or ".." in folder:
        raise PlanError(f"branch {name!r}: no published folder name can be made of it "
                        "(letters, digits, . _ - and /, at most 64 characters)")
    return folder


def dev_pubkeys(keys_text: str) -> list[str]:
    """The development keys of an ota_keys.h, as 64 hex characters each"""
    m = re.search(r"#define\s+OTA_DEV_PUBKEYS((?:\\\n|[^\n])*)", keys_text)
    if not m:
        return []
    body = m.group(1).replace("\\\n", " ")
    keys = []
    for block in re.findall(r"\{([^}]*)\}", body):
        b = re.findall(r"0x([0-9a-fA-F]{2})", block)
        if len(b) == 32:
            keys.append("".join(b).lower())
    return keys


def check_tree(show, main_keys_text: str) -> None:
    """show(path) -> the file's text at the commit to build, or None when it is not there"""
    for path in REQUIRED_FILES:
        if show(path) is None:
            if path == "build/build_kernel6.sh":
                raise PlanError("the tree has no Linux 6.18 system (build/build_kernel6.sh): development builds "
                                "are for v4 Hubs only")
            raise PlanError(f"the tree predates development builds ({path} missing): merge or rebase it on main first; "
                            "a build without the feature could never leave the development channel")
    if show(KEYS_FILE) != main_keys_text:
        raise PlanError(f"{KEYS_FILE} differs from main's: merge or rebase the tree on main first")


def plan(kind: str, *, main_version: str, tags: list[str], main_keys_text: str, run_number: int,
         show, sha: str, pr: str = "", branch: str = "", pr_info: dict | None = None,
         head_sha: str = "", published_nightly_sha: str = "", force: bool = False) -> dict:
    """The decision, from data only (the caller fetched it). head_sha: the head of the pull
    request (refs/pull/<N>/head) or of the branch, as fetched; for the nightly, main's head."""
    if kind not in ("nightly", "pr", "branch"):
        raise PlanError(f"kind must be nightly, pr or branch, not {kind!r}")
    base = compute_base(main_version, tags)
    if version_tuple(main_version)[0] < 4:
        msg = (f"main's VERSION is {main_version.strip()}: development builds start with the v4 system "
               "(VERSION 4.x, the first v4 pre-release or a bump)")
        if kind == "nightly":
            raise PlanSkip(msg)
        raise PlanError(msg)
    if not dev_pubkeys(main_keys_text):
        msg = f"main's firmware has no development key (OTA_DEV_PUBKEYS in {KEYS_FILE}): no Hub could install a build"
        if kind == "nightly":
            raise PlanSkip(msg)
        raise PlanError(msg)
    if not SHA_RE.match(sha or ""):
        raise PlanError("a 40-character commit id (lowercase hex) is required")
    out = {"kind": kind, "sha": sha, "base": base, "title": "", "pr": "", "branch": "",
           "folder": "", "ref": ""}
    if kind == "nightly":
        # the nightly is main's head, nothing else: an older commit of main would be a downgrade
        # with a higher version, a commit of another branch untested code under main's name
        if head_sha != sha:
            raise PlanError(f"the nightly is main's head ({head_sha[:12] or 'unknown'}), not {sha[:12]}: leave the "
                            "commit empty for the nightly, or build that commit as kind pr or branch")
        if published_nightly_sha == sha and not force:
            raise PlanSkip(f"the published nightly is main at {sha[:12]} already", sweep=True)
        out.update(channel="nightly", folder="nightly", title="main")
    elif kind == "pr":
        if not re.fullmatch(r"[1-9][0-9]{0,5}", pr or ""):
            raise PlanError("pr must be a pull request number (1-999999)")
        info = pr_info or {}
        if info.get("state") != "open":
            raise PlanError(f"pull request {pr} is not open")
        if (info.get("base") or {}).get("ref") != "main":
            raise PlanError(f"pull request {pr} does not target main")
        if head_sha != sha:
            raise PlanError(f"pull request {pr} is at {head_sha[:12] or 'unknown'}, not at {sha[:12]}: the approval is "
                            "for one commit; dispatch again with the new head after reading its diff")
        title = re.sub(r"[\x00-\x1f\x7f]", "", str(info.get("title") or ""))[:200]
        out.update(channel=f"pr:{int(pr)}", folder=f"pr/{int(pr)}", pr=str(int(pr)), ref=str(int(pr)), title=title)
    else:
        if not branch or branch.startswith("-") or branch.startswith("refs/"):
            raise PlanError("branch must be the name of a branch of this repository")
        folder = branch_folder(branch)
        if head_sha != sha:
            raise PlanError(f"branch {branch} is at {head_sha[:12] or 'unknown (no such branch)'}, not at {sha[:12]}")
        out.update(channel=f"branch:{folder}", folder=f"branch/{folder}", branch=branch, ref=folder, title=branch)
    check_tree(show, main_keys_text)
    out["version"] = f"{base}.{int(run_number)}"
    return out


# --- what the workflow runs: fetches the data, then plan() -------------------------------------

def git(*args: str, check: bool = True) -> str:
    r = subprocess.run(["git", *args], cwd=REPO_ROOT, capture_output=True, text=True)
    if check and r.returncode != 0:
        raise PlanError(f"git {' '.join(args)}: {r.stderr.strip()}")
    return r.stdout


def git_show(sha: str):
    def show(path: str):
        r = subprocess.run(["git", "show", f"{sha}:{path}"], cwd=REPO_ROOT, capture_output=True)
        return r.stdout.decode("utf-8", "replace") if r.returncode == 0 else None
    return show


def gh_json(path: str) -> dict:
    r = subprocess.run(["gh", "api", path], capture_output=True, text=True)
    if r.returncode != 0:
        raise PlanError(f"gh api {path}: {r.stderr.strip()}")
    return json.loads(r.stdout)


def published_nightly(remote: str) -> str:
    """The commit of the published nightly (index.json of ota-dev), "" when there is none"""
    if git("ls-remote", "--heads", remote, "ota-dev", check=False).strip() == "":
        return ""
    git("fetch", "-q", "--depth", "1", remote, "ota-dev")
    text = subprocess.run(["git", "show", "FETCH_HEAD:index.json"], cwd=REPO_ROOT, capture_output=True, text=True)
    if text.returncode != 0:
        return ""
    for b in json.loads(text.stdout).get("builds", []):
        if b.get("kind") == "nightly":
            return str(b.get("sha", ""))
    return ""


def write_outputs(values: dict) -> None:
    path = os.environ.get("GITHUB_OUTPUT")
    lines = []
    for k, v in values.items():
        v = str(v)
        if "\n" in v or "\r" in v:
            raise PlanError(f"output {k} has a line break")
        lines.append(f"{k}={v}")
    if path:
        with open(path, "a", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
    else:
        print("\n".join(lines))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--kind", default=os.environ.get("INPUT_KIND", "nightly") or "nightly")
    ap.add_argument("--pr", default=os.environ.get("INPUT_PR", ""))
    ap.add_argument("--branch", default=os.environ.get("INPUT_BRANCH", ""))
    ap.add_argument("--sha", default=os.environ.get("INPUT_SHA", ""))
    ap.add_argument("--force", default=os.environ.get("INPUT_FORCE", "false"))
    ap.add_argument("--run-number", type=int, default=int(os.environ.get("GITHUB_RUN_NUMBER", "0") or 0))
    ap.add_argument("--repository", default=os.environ.get("GITHUB_REPOSITORY", "Harmony-NG/harmony-ng"))
    args = ap.parse_args()
    remote = f"https://github.com/{args.repository}.git"
    try:
        main_version = (REPO_ROOT / "VERSION").read_text(encoding="utf-8")
        main_keys = (REPO_ROOT / KEYS_FILE).read_text(encoding="utf-8")
        git("fetch", "-q", "--tags", remote)
        tags = git("tag", "-l", "v*").split()
        sha = args.sha.strip().lower()
        head = ""
        info = None
        nightly_sha = ""
        if args.kind == "nightly":
            head = git("rev-parse", "HEAD").strip()
            sha = sha or head
            nightly_sha = published_nightly(remote)
        elif args.kind == "pr":
            if re.fullmatch(r"[1-9][0-9]{0,5}", args.pr or ""):
                info = gh_json(f"repos/{args.repository}/pulls/{args.pr}")
                git("fetch", "-q", remote, f"refs/pull/{args.pr}/head")
                head = git("rev-parse", "FETCH_HEAD").strip()
        elif args.kind == "branch" and args.branch and not args.branch.startswith("-"):
            ls = git("ls-remote", "--heads", remote, f"refs/heads/{args.branch}", check=False).split()
            if ls:
                head = ls[0]
                git("fetch", "-q", remote, f"refs/heads/{args.branch}")
        if SHA_RE.match(sha) and args.kind != "nightly" and head == sha:
            git("cat-file", "-e", f"{sha}^{{commit}}")
        out = plan(args.kind, main_version=main_version, tags=tags, main_keys_text=main_keys,
                   run_number=args.run_number, show=git_show(sha), sha=sha, pr=args.pr.strip(),
                   branch=args.branch.strip(), pr_info=info, head_sha=head, published_nightly_sha=nightly_sha,
                   force=args.force == "true")
    except PlanSkip as e:
        print(f"::notice title=No development build::{e}")
        write_outputs({"skip": "true", "sweep": "true" if e.sweep else "false"})
        return 0
    except PlanError as e:
        print(f"::error title=Development build refused::{e}")
        return 1
    out["skip"] = "false"
    out["sweep"] = "false"
    write_outputs(out)
    print(f"[+] {out['channel']}: v{out['version']} from {out['sha']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
