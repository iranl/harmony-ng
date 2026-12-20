#!/usr/bin/env python3
"""The "Install" block of the release notes (scripts/generate_release_notes.py): one link per
installer archive, named as scripts/package_installer.py packs it and release.yml publishes it,
and links to sections of the Hub guide that exist."""

from __future__ import annotations

import pathlib
import re
import sys
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "scripts"))
import generate_release_notes as notes  # noqa: E402
import package_installer  # noqa: E402

WORKFLOWS = REPO_DIR / ".github" / "workflows"


def anchors(markdown: str) -> set[str]:
    """GitHub's anchors of a document's headings (lower case, spaces to dashes, no punctuation)."""
    return {re.sub(r"[^\w\- ]", "", m[1].strip().lower()).replace(" ", "-")
            for m in re.finditer(r"^#{1,6} +(.+)$", markdown, re.M)}


class InstallBlock(unittest.TestCase):
    def setUp(self):
        self.text = notes.generate_markdown("4.0.0", "v3.9.0", notes.categorize_commits([]), "Harmony-NG/harmony-ng")

    def test_links_every_archive_of_the_release(self):
        links = re.findall(r"\]\((https://github\.com/Harmony-NG/harmony-ng/releases/download/v4\.0\.0/([^)]+))\)", self.text)
        want = [t.folder("v4.0.0") + t.archive_suffix for t in package_installer.TARGETS.values()]
        self.assertEqual([name for _, name in links], want)
        for target in package_installer.TARGETS.values():
            self.assertIn(f"| {target.title} |", self.text)

    def test_comes_before_the_changes(self):
        self.assertLess(self.text.index("#### Install"), self.text.index("No code changes"))

    def test_guide_sections_exist(self):
        guide = (REPO_DIR / "docs" / "FIRST_INSTALL_HUB.md").read_text(encoding="utf-8")
        for anchor in re.findall(r"/blob/v4\.0\.0/docs/FIRST_INSTALL_HUB\.md#([\w-]+)", self.text):
            with self.subTest(anchor=anchor):
                self.assertIn(anchor, anchors(guide))

    def test_the_workflows_name_and_publish_them_so(self):
        """installer-app.yml labels a release's archives v<version>; release.yml uploads them."""
        app = (WORKFLOWS / "installer-app.yml").read_text(encoding="utf-8")
        self.assertIn('label="v$VERSION"', app)
        self.assertIn("name: installer-${{ matrix.target }}", app)
        targets = set(re.findall(r"^ +- target: ([\w-]+)$", app, re.M))
        self.assertEqual(targets, set(package_installer.TARGETS))
        release = (WORKFLOWS / "release.yml").read_text(encoding="utf-8")
        self.assertIn("archives=(artifacts/installer-*/harmony-ng-installer-*)", release)
        self.assertIn("uses: ./.github/workflows/installer-app.yml", release)
        self.assertIn("--assets release_assets", release)

    def test_the_release_does_not_wait_on_the_installer(self):
        """publish-release runs when the bundles are packed, whatever became of build-installer."""
        release = (WORKFLOWS / "release.yml").read_text(encoding="utf-8")
        job = release[release.index("  publish-release:"):]
        self.assertIn("if: ${{ !cancelled() && needs.package-release.result == 'success' }}", job)

    def test_lists_only_the_archives_there(self):
        with tempfile.TemporaryDirectory() as tmp:
            linux = package_installer.TARGETS["linux-x64"]
            (pathlib.Path(tmp) / (linux.folder("v4.0.0") + linux.archive_suffix)).write_bytes(b"")
            text = notes.generate_markdown("4.0.0", None, notes.categorize_commits([]), "Harmony-NG/harmony-ng", tmp)
            self.assertEqual(re.findall(r"\| ([^|]+) \| \[harmony-ng-installer", text), ["Linux (x64)"])
            empty = notes.generate_markdown("4.0.0", None, notes.categorize_commits([]), "Harmony-NG/harmony-ng",
                                            pathlib.Path(tmp) / "none")
            self.assertNotIn("#### Install", empty)


if __name__ == "__main__":
    unittest.main()
