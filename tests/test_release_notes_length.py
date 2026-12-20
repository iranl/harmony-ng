#!/usr/bin/env python3
"""The release notes (scripts/generate_release_notes.py) stay under GitHub's 125000-character limit
of a release body: release.yml failed with HTTP 422 "body is too long" on v4.0.0, whose notes
listed every commit since v3.1.2."""

from __future__ import annotations

import pathlib
import sys
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "scripts"))
import generate_release_notes as notes  # noqa: E402

SLUG = "Harmony-NG/harmony-ng"


def commits(kind: str, n: int) -> list[dict]:
    return [{"full_hash": f"{i:040x}", "short_hash": f"{i:08x}",
             "subject": f"{kind}(core): change number {i} " + "x" * 60, "author": "a"}
            for i in range(n)]


def categories(**counts: int) -> dict:
    return notes.categorize_commits([c for kind, n in counts.items() for c in commits(kind, n)])


class Length(unittest.TestCase):
    def test_github_limit_is_kept_with_room(self):
        self.assertLess(notes.MAX_BODY_CHARS, 125000)

    def test_short_notes_list_every_commit(self):
        text = notes.generate_markdown("4.0.0", "v3.9.0", categories(feat=3, fix=3, chore=3), SLUG)
        self.assertEqual(text.count("\n* "), 9)
        self.assertNotIn("more: see the full changelog", text)

    def test_long_notes_fit_and_collapse_the_least_read_first(self):
        cats = categories(feat=50, fix=50, chore=2000)
        text = notes.generate_markdown("4.0.0", "v3.9.0", cats, SLUG, max_chars=40000)
        self.assertLessEqual(len(text), 40000)
        self.assertIn("* ...2000 commits more: see the full changelog below", text)
        self.assertNotIn("chore(core)", text)
        self.assertEqual(text.count("feat(core)"), 50)
        self.assertEqual(text.count("fix(core)"), 50)
        self.assertIn(f"**Full Changelog**: https://github.com/{SLUG}/compare/v3.9.0...v4.0.0", text)

    def test_features_are_shortened_last(self):
        cats = categories(feat=3000, fix=3000)
        text = notes.generate_markdown("4.0.0", "v3.9.0", cats, SLUG, max_chars=30000)
        self.assertLessEqual(len(text), 30000)
        self.assertNotIn("fix(core)", text)
        shown = text.count("feat(core)")
        self.assertGreater(shown, 0)
        self.assertIn(f"* ...and {3000 - shown} commits more: see the full changelog below", text)

    def test_full_changelog_link_without_a_previous_tag(self):
        text = notes.generate_markdown("4.0.0", "", categories(chore=2000), SLUG, max_chars=5000)
        self.assertLessEqual(len(text), 5000)
        self.assertIn(f"**Full Changelog**: https://github.com/{SLUG}/commits/v4.0.0", text)

    def test_default_cap_holds_for_a_release_of_v4_size(self):
        text = notes.generate_markdown("4.0.0", "v3.1.2", categories(feat=800, fix=1500, chore=900), SLUG)
        self.assertLessEqual(len(text), notes.MAX_BODY_CHARS)


if __name__ == "__main__":
    unittest.main()
