#!/usr/bin/env python3
"""The release test form lists the checks of docs/RELEASE_TESTS.md: the same ids, in the same order."""

import pathlib
import re
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent


class ReleaseChecklist(unittest.TestCase):
    def test_form_lists_every_check(self):
        doc = (REPO_DIR / "docs" / "RELEASE_TESTS.md").read_text(encoding="utf-8")
        form = (REPO_DIR / ".github" / "ISSUE_TEMPLATE" / "release_test.yml").read_text(encoding="utf-8")
        checks = re.findall(r"^\| ([A-Z]\d+) \|", doc, re.M)
        self.assertTrue(checks, "no check found in docs/RELEASE_TESTS.md")
        self.assertEqual(len(checks), len(set(checks)), "an id is used twice")
        self.assertEqual(re.findall(r"^ +([A-Z]\d+)$", form, re.M), checks)


if __name__ == "__main__":
    unittest.main()
