#!/usr/bin/env python3
"""scripts/draft_release_notes.py on saved data (tests/fixtures/release_notes: some of what main had
after v4.0.1, with upgrade lines added to two descriptions): what people see is sorted by type and scope, the upgrade
notes come from the descriptions, the draft fits a release page, and release.yml needs none of it."""

from __future__ import annotations

import json
import pathlib
import subprocess
import sys
import unittest
from unittest import mock

import yaml

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
DATA = REPO_DIR / "tests" / "fixtures" / "release_notes"
sys.path.insert(0, str(REPO_DIR / "scripts"))
import draft_release_notes as draft  # noqa: E402

SLUG = "Harmony-NG/harmony-ng"


def saved_git(args: list[str]) -> str:
    return (DATA / ("merges.txt" if "--merges" in args else "direct.txt")).read_text(encoding="utf-8").strip()


def saved_gh(answer: dict, returncode: int = 0) -> mock._patch:
    run = subprocess.CompletedProcess([], returncode, stdout=json.dumps(answer), stderr="gh: an error")
    return mock.patch.object(draft.subprocess, "run", return_value=run)


def section(text: str, heading: str) -> str:
    return text.split(f"\n## {heading}\n", 1)[1].split("\n## ", 1)[0]


class Draft(unittest.TestCase):
    def setUp(self):
        self.answer = json.loads((DATA / "prs.json").read_text(encoding="utf-8"))
        with mock.patch.object(draft, "run_git", side_effect=saved_git), saved_gh(self.answer):
            self.merged = draft.merged_prs("v4.0.1..v4.1.0")
            self.prs = draft.fetch_prs(SLUG, self.merged)
            self.commits = draft.direct_commits("v4.0.1..v4.1.0")

    def render(self, target="v4.1.0", **options) -> str:
        return draft.render("v4.0.1", target, self.prs, self.commits, SLUG, **options)

    def test_every_merged_pull_request_is_listed_once(self):
        text = self.render()
        self.assertEqual(len(self.prs), 12)
        for pr in self.prs:
            listed = [line for line in text.splitlines()
                      if f"(#{pr['number']}, @" in line or
                      line.startswith("Documentation, tests") and f"#{pr['number']}" in line]
            self.assertEqual(len(listed), 1, pr["title"])

    def test_sections_and_areas(self):
        text = self.render()
        new, fixed = section(text, "What's new"), section(text, "Fixed")
        self.assertIn("### Bluetooth\n\n- Forward a BLE keyboard to the active Harmony device (#925, @chendoom)", new)
        self.assertIn("### Hub\n\n- hub_rf on Linux hosts with an nRF52840 USB radio (#953, @iranl)", new)
        self.assertIn("- Pace windowed OTA frames 3 ms apart (#891, @soyrauljimenez)", fixed)
        self.assertEqual(section(text, "Internal work").strip(), "Documentation, tests, builds and tools: #875, #928.")

    def test_titles_without_a_type(self):
        text = self.render()
        # "Android: ..." with the label bug, "remote/rf: ..." with enhancement, and one with neither
        self.assertIn("### Web app\n\n- Use native HTTP for local hub requests (#529", section(text, "Fixed"))
        self.assertIn("- Preserve UTF-8 device command names (#767", section(text, "What's new"))
        self.assertIn("- Offer Classic as an optional phone home screen (#800", section(text, "Other changes"))

    def test_fix_without_a_pull_request_is_listed_by_its_commit(self):
        text = self.render()
        self.assertIn("- Harmony-NG in the stock-restore screen text ([56fc805c](https://github.com/", text)
        self.assertNotIn("roadmap", text)

    def test_upgrade_notes_come_from_the_descriptions(self):
        text = self.render()
        self.assertEqual(section(text, "Before you update").strip(), "- Note the values of your sliders. (#799)")
        self.assertEqual(section(text, "After the update").strip(), "- Set them again. (#799)")
        self.assertEqual(section(text, "Known problems").strip(),
                         "- A Hub on 4.0.1 or older still updates with the old room check. (#839)")

    def test_the_template_itself_leaves_no_line(self):
        template = (REPO_DIR / ".github" / "pull_request_template.md").read_text(encoding="utf-8")
        self.assertEqual(draft.upgrade_lines(template), [])
        shown = template.replace("<!--", "").replace("-->", "")
        self.assertEqual({heading for heading, _ in draft.upgrade_lines(shown)}, set(draft.UPGRADE_HEADINGS.values()))

    def test_bundle_only_release(self):
        before = section(self.render(bundle_only=True), "Before you update")
        self.assertIn("do not install it online", before.strip().splitlines()[0])
        self.assertNotIn("do not install it online", self.render())

    def test_breaking_change(self):
        self.assertEqual(draft.classify("feat(api)!: drop /api/old"),
                         ("What's new", "API and tools", "**Breaking:** Drop /api/old"))

    def test_thanks_name_people_once_and_no_bot(self):
        self.prs[0]["author"] = {"login": "dependabot", "__typename": "Bot"}
        self.prs[1]["author"] = None
        thanks = section(self.render(), "Thanks")
        self.assertNotIn("dependabot", thanks)
        self.assertEqual(thanks.count("@taylormadearmy"), 1)

    def test_long_draft_keeps_the_upgrade_notes_and_fits(self):
        many = [dict(self.prs[0], number=n, title=f"fix(hub): change {n} " + "x" * 200) for n in range(5000, 6000)]
        self.prs += many
        text = self.render()
        self.assertLessEqual(len(text), draft.MAX_BODY_CHARS)
        self.assertGreater(len(text), draft.MAX_BODY_CHARS - 1000)
        self.assertRegex(text, r"\.\.\.and \d+ more changes: see the full changelog below")
        for kept in ("(#799)", "(#839)", "(#925, ", "## Thanks", "compare/v4.0.1...v4.1.0"):
            self.assertIn(kept, text)

    def test_next_release_from_a_branch(self):
        text = self.render("origin/main")
        self.assertIn("# Harmony-NG (next release)", text)
        self.assertIn("/compare/v4.0.1...main", text)
        self.assertNotIn("releases/download", text)
        self.assertIn("releases/download/v4.1.0/", self.render())

    def test_merge_made_in_a_fork_is_left_out(self):
        """Its number is another pull request here; gh fails on a number that is none"""
        self.merged[953] = "0" * 40
        self.merged[99999] = "1" * 40
        self.answer["data"]["repository"]["p99999"] = None
        with saved_gh(self.answer, returncode=1), mock.patch("sys.stderr"):
            numbers = [pr["number"] for pr in draft.fetch_prs(SLUG, self.merged)]
        self.assertEqual(len(numbers), 11)
        self.assertNotIn(953, numbers)

    def test_no_answer_from_github_is_an_error(self):
        with saved_gh({"message": "Bad credentials"}, returncode=1), self.assertRaises(SystemExit) as stop:
            draft.fetch_prs(SLUG, self.merged)
        self.assertIn("gh: an error", str(stop.exception))


class Workflow(unittest.TestCase):
    def test_the_release_does_not_depend_on_the_draft(self):
        jobs = yaml.safe_load((REPO_DIR / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8"))["jobs"]
        job = jobs["draft-notes"]
        self.assertIs(job["continue-on-error"], True)
        self.assertNotIn("write", job["permissions"].values())
        for name, other in jobs.items():
            needs = other.get("needs", [])
            self.assertNotIn("draft-notes", [needs] if isinstance(needs, str) else needs, name)


if __name__ == "__main__":
    unittest.main()
