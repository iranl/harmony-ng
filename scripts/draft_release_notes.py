#!/usr/bin/env python3
"""
draft_release_notes.py - Draft the release notes people read, from the pull requests merged between
two tags. A maintainer edits the draft and puts it on the release page: nothing here publishes.

    python scripts/draft_release_notes.py v4.1.0 --output notes.md      (since the release before)
    python scripts/draft_release_notes.py origin/main --from v4.0.1     (what the next release has)

The titles (Conventional Commits) sort the pull requests: the type says new, fixed or internal, the
scope says which part of the system. What people must do or know comes from lines that a pull
request's description holds (.github/pull_request_template.md):

    Before the update: ...
    After the update: ...
    Known problem: ...

The description is read when the draft is made, so a line can be added after the merge too. Pull
requests are found by their merge commits, the way this repository merges. A feature or fix that
went to main without one is listed by its commit.

Needs the GitHub CLI (gh) signed in, or GH_TOKEN, and the tags as they are on GitHub: a tag moved
there stays old in a clone until `git fetch --tags --force`.
"""

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from generate_release_notes import (  # noqa: E402
    MAX_BODY_CHARS, find_previous_tag, get_repo_slug, get_tags, install_block, parse_semver, run_git,
)

# Section of each title type; any other type is internal work
SECTIONS = {"feat": "What's new", "fix": "Fixed", "perf": "Fixed"}
OTHER = "Other changes"
INTERNAL = "Internal work"
INTERNAL_TYPES = {"docs", "test", "tests", "ci", "chore", "build", "refactor", "style"}
INTERNAL_SCOPES = {"build", "ci", "dev-ota", "github", "mock", "release", "sim", "test", "tests", "tooling"}
# A title without a type ("Android: use ..."): these labels say what it is
LABEL_TYPES = {"bug": "fix", "enhancement": "feat", "documentation": "docs"}

# Parts of the system in the order of the notes, with the title scopes of each
AREAS = {
    "Web app": "activities activity android app app-ui buttons commands device-studio devices help i18n icons keys "
               "remote-preview remotes ui web webui",
    "Touchscreen remotes": "remote themes",
    "Hub": "auth core eth hub hw http ir irdb logging macro mdns mqtt net opt orch orchestrator plugins pro2400 "
           "rf ssh sys time util wifi",
    "Bluetooth": "bluetooth bt btstack",
    "Home Assistant": "ha",
    "Installing and updating": "backup deploy install install_kernel6 installer kernel6 migrate ota rollback "
                               "root-hub root-lan rootfs6 update",
    "API and tools": "api mcp tools ws",
}
AREA_OF = {scope: area for area, scopes in AREAS.items() for scope in scopes.split()}
ELSEWHERE = "Elsewhere"

UPGRADE_HEADINGS = {
    "before the update": "Before you update",
    "after the update": "After the update",
    "known problem": "Known problems",
}
UPGRADE_LINE = re.compile(
    rf"^[ \t]*(?:[-*][ \t]+)?\**({'|'.join(UPGRADE_HEADINGS)})\**[ \t]*:\**[ \t]*(\S.*)$", re.I | re.M)
# What a description does not show as its own text: comments (the template's examples), code blocks
NOT_TEXT = re.compile(r"<!--.*?(?:-->|\Z)|^[ \t]*(```|~~~).*?(?:^[ \t]*\1|\Z)", re.S | re.M)
TITLE = re.compile(r"^([\w/]+)(?:\(([^)]*)\))?(!?):\s*(.+)$")
# A first word to write with a capital: not a name such as hub_rf, ar9331 or repeatPerHold
PLAIN_WORD = re.compile(r"[a-z]+(?:-[a-z]+)*[,:]?(?:\s|$)")
MERGE = re.compile(r"^Merge pull request #(\d+) from ")

PR_FIELDS = "number title body author{login __typename} labels(first:20){nodes{name}} mergeCommit{oid}"
PRS_PER_QUERY = 50


def merged_prs(git_range):
    """{number: merge commit} of the pull requests merged in a range, newest first."""
    prs = {}
    for line in run_git(["log", "--merges", "--format=%H %s", git_range]).splitlines():
        sha, _, subject = line.partition(" ")
        m = MERGE.match(subject)
        if m:
            prs[int(m.group(1))] = sha
    return prs


def direct_commits(git_range):
    """The commits made on the branch itself, as (hash, subject)."""
    out = run_git(["log", "--first-parent", "--no-merges", "--format=%H %s", git_range])
    return [(line[:40], line[41:]) for line in out.splitlines()]


def fetch_prs(repo_slug, prs):
    """The pull requests of merged_prs() from GitHub. One whose merge commit is another one is left
    out: a merge made in a fork has that fork's numbers."""
    owner, name = repo_slug.split("/")
    numbers, found = list(prs), []
    for i in range(0, len(numbers), PRS_PER_QUERY):
        fields = " ".join(f"p{n}: pullRequest(number: {n}) {{{PR_FIELDS}}}" for n in numbers[i:i + PRS_PER_QUERY])
        query = f'{{repository(owner: "{owner}", name: "{name}") {{{fields}}}}}'
        # gh fails when one number is no pull request, and still prints the others
        run = subprocess.run(["gh", "api", "graphql", "-f", f"query={query}"],
                             capture_output=True, text=True, encoding="utf-8")
        try:
            found += json.loads(run.stdout)["data"]["repository"].values()
        except (ValueError, KeyError, TypeError, AttributeError):
            sys.exit(f"[-] GitHub did not answer with the pull requests: {run.stderr.strip() or run.stdout[:500]}")
    kept = [pr for pr in found if pr and (pr["mergeCommit"] or {}).get("oid") == prs[pr["number"]]]
    left_out = set(prs) - {pr["number"] for pr in kept}
    if left_out:
        print(f"[!] Left out, not merged here under that number: {sorted(left_out)}", file=sys.stderr)
    return kept


def with_capital(text):
    return text[0].upper() + text[1:] if PLAIN_WORD.match(text) else text


def upgrade_lines(body):
    """[(heading, text)] of a description's lines for the upgrade notes."""
    text = NOT_TEXT.sub("", (body or "").replace("\r\n", "\n"))
    return [(UPGRADE_HEADINGS[kind.lower()], with_capital(line.strip())) for kind, line in UPGRADE_LINE.findall(text)]


def classify(title, labels=()):
    """(section, area, text) of a title."""
    m = TITLE.match(title)
    kind, scope_list, breaking, text = m.groups() if m else ("", "", "", title)
    kind, scopes = kind.lower(), [s.strip().lower() for s in (scope_list or "").split(",")]
    if kind not in SECTIONS and kind not in INTERNAL_TYPES:
        # what stands before the colon is a part of the system, not a type
        scopes = kind.split("/") + scopes
        kind = next((LABEL_TYPES[n] for n in labels if n in LABEL_TYPES), "")
    if kind in INTERNAL_TYPES or scopes[0] in INTERNAL_SCOPES:
        section = INTERNAL
    else:
        section = SECTIONS.get(kind, OTHER)
    area = next((AREA_OF[s] for s in scopes if s in AREA_OF), ELSEWHERE)
    text = with_capital(text)
    return section, area, f"**Breaking:** {text}" if breaking else text


def author_of(pr):
    """"@login", or "" for a bot or a deleted account."""
    author = pr["author"] or {}
    return f"@{author['login']}" if author.get("__typename") == "User" else ""


def collect(prs, commits, repo_slug):
    """(entries, internal, upgrade): (section, area, line) of each change people see, the numbers of
    the internal pull requests, and {heading: [line]} of the upgrade notes."""
    entries, internal, upgrade = [], [], {heading: [] for heading in UPGRADE_HEADINGS.values()}
    for pr in prs:
        ref = f"#{pr['number']}"
        for heading, text in upgrade_lines(pr["body"]):
            upgrade[heading].append(f"- {text} ({ref})")
        section, area, text = classify(pr["title"], [label["name"] for label in pr["labels"]["nodes"]])
        if section == INTERNAL:
            internal.append(pr["number"])
        else:
            entries.append((section, area, f"- {text} ({', '.join(filter(None, (ref, author_of(pr))))})"))
    for sha, subject in commits:
        section, area, text = classify(subject)
        if section in SECTIONS.values():
            entries.append((section, area, f"- {text} ([{sha[:8]}](https://github.com/{repo_slug}/commit/{sha}))"))
    # the order of the notes, which is also the order of what stays when they are too long
    sections, areas = [*dict.fromkeys(SECTIONS.values()), OTHER], [*AREAS, ELSEWHERE]
    entries.sort(key=lambda e: (sections.index(e[0]), areas.index(e[1])))
    return entries, internal, upgrade


def render(prev_tag, target, prs, commits, repo_slug, bundle_only=False, max_chars=MAX_BODY_CHARS):
    """The draft. Over max_chars, the last changes of the list give way to a count; the upgrade
    notes and the thanks always stay."""
    entries, internal, upgrade = collect(prs, commits, repo_slug)
    is_release = parse_semver(target) is not None
    if bundle_only:
        upgrade["Before you update"].insert(
            0, "- Hubs show this release but do not install it online: install it with the installer app or the "
               "release bundle.")

    head = [f"# Harmony-NG {target if is_release else '(next release)'}", "",
            "<!-- Draft: say in a sentence or two what this release brings, then edit what follows. -->", ""]
    for heading, lines in upgrade.items():
        head += [f"## {heading}", "",
                 *(lines or ["<!-- No pull request left a line here: write one, or delete this heading. -->"]), ""]

    tail = []
    if internal:
        tail += [f"## {INTERNAL}", "", f"Documentation, tests, builds and tools: {', '.join(f'#{n}' for n in sorted(internal))}.", ""]
    thanks = sorted({author_of(pr) for pr in prs} - {""}, key=str.lower)
    if thanks:
        tail += ["## Thanks", "", f"To everyone whose work is in this release: {', '.join(thanks)}.", ""]
    if is_release:
        tail += install_block(target, repo_slug)
    end = target.removeprefix("origin/")
    tail.append(f"**Full Changelog**: https://github.com/{repo_slug}/compare/{prev_tag}...{end}")

    def text(shown):
        lines, section, area = [], None, None
        for entry_section, entry_area, line in entries[:shown]:
            if entry_section != section:
                lines += ["", f"## {entry_section}"]
                section, area = entry_section, None
            if entry_area != area:
                lines += ["", f"### {entry_area}", ""]
                area = entry_area
            lines.append(line)
        if shown < len(entries):
            lines += ["", f"...and {len(entries) - shown} more changes: see the full changelog below."]
        return "\n".join([*head, *lines[1:], "", *tail]) + "\n"

    if len(text(len(entries))) <= max_chars:
        return text(len(entries))
    fits, too_many = 0, len(entries)
    while too_many - fits > 1:
        middle = (fits + too_many) // 2
        if len(text(middle)) <= max_chars:
            fits = middle
        else:
            too_many = middle
    if len(text(fits)) > max_chars:
        sys.exit(f"[-] The upgrade notes alone are over {max_chars} characters")
    return text(fits)


def main():
    parser = argparse.ArgumentParser(description="Draft release notes from the pull requests merged between two tags.")
    parser.add_argument("target", help="The release's tag (v4.1.0), or a branch or commit: what the next release has")
    parser.add_argument("--from", dest="prev_tag", default="",
                        help="The release before. Found from the target's version if omitted.")
    parser.add_argument("--bundle-only", action="store_true",
                        help="Hubs do not install this release online (install_tool_only in release.yml)")
    parser.add_argument("--output", "-o", default="", help="File to write (prints if omitted)")
    parser.add_argument("--repo", default="", help="GitHub repository (owner/repo). Detected if omitted.")
    args = parser.parse_args()

    prev_tag = args.prev_tag or find_previous_tag(args.target, get_tags())
    if not prev_tag:
        parser.error(f"no release before {args.target} found: name it with --from")
    for ref in (prev_tag, args.target):
        if not run_git(["rev-parse", "--verify", "--quiet", f"{ref}^{{commit}}"]):
            parser.error(f"{ref} is not in this clone (git fetch --tags --force)")
    repo_slug = args.repo or get_repo_slug()
    git_range = f"{prev_tag}..{args.target}"

    prs = fetch_prs(repo_slug, merged_prs(git_range))
    draft = render(prev_tag, args.target, prs, direct_commits(git_range), repo_slug, args.bundle_only)
    if args.output:
        Path(args.output).write_text(draft, encoding="utf-8")
        print(f"[+] Draft of the release notes written to {args.output}: {len(prs)} pull requests since {prev_tag}")
    else:
        print(draft, end="")


if __name__ == "__main__":
    main()
