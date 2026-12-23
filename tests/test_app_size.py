#!/usr/bin/env python3
"""The new app's size recorded at each firmware release (scripts/app_size.py): the history of the
releases before it is kept, and the release notes compare the last two."""

from __future__ import annotations

import json
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest

import yaml

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "scripts"))
import app_size  # noqa: E402
import generate_release_notes as notes  # noqa: E402

SLUG = "Harmony-NG/harmony-ng"
OLD = {"version": "4.1.0", "first_load": 206234, "whole_app": 699290, "files": 169}
NEW = {"first_load": 176493, "whole_app": 676218, "files": 130}


def release(*assets: dict, prerelease: bool = False, draft: bool = False) -> dict:
    return {"prerelease": prerelease, "draft": draft, "assets": list(assets)}


class Record(unittest.TestCase):
    def test_a_release_run_again_replaces_its_entry(self):
        first = app_size.record([OLD], "4.2.0", {**NEW, "files": 1})
        self.assertEqual(app_size.record(first, "4.2.0", NEW), [OLD, {"version": "4.2.0", **NEW}])


class Release(unittest.TestCase):
    """release.yml's own command, with a stub for gh."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = pathlib.Path(tmp.name)
        for folder in ("bin", "release_assets", "artifacts/app-ui-size"):
            (self.dir / folder).mkdir(parents=True)
        (self.dir / "scripts").symlink_to(REPO_DIR / "scripts")
        (self.dir / "bin/python").symlink_to(sys.executable)
        (self.dir / "artifacts/app-ui-size/size.json").write_text(json.dumps(NEW))
        workflow = yaml.safe_load((REPO_DIR / ".github/workflows/release.yml").read_text(encoding="utf-8"))
        steps = workflow["jobs"]["publish-release"]["steps"]
        script = next(s["run"] for s in steps if s.get("name") == "Collect Release Assets")
        start = script.index("python scripts/app_size.py")
        self.command = script[start:script.index("cd release_assets", start)].replace(
            "${{ needs.prepare-version.outputs.version }}", "4.2.0")

    def run_with(self, releases: list[dict] | None) -> str:
        """Runs the command against these releases (None: GitHub cannot be reached)"""
        pages = [releases[i:i + 100] for i in range(0, len(releases), 100)] if releases else [[]]
        (self.dir / "releases").write_text(json.dumps(pages))
        (self.dir / "history").write_text(json.dumps([OLD]))
        gh = ("exit 1" if releases is None else
              f'case "$*" in *releases/assets/7) cat "{self.dir}/history";; '
              f'"api --paginate --slurp repos/{SLUG}/releases?per_page=100") cat "{self.dir}/releases";; '
              '*) exit 1;; esac')
        (self.dir / "bin/gh").write_text(f"#!/bin/sh\n{gh}\n")
        (self.dir / "bin/gh").chmod(0o755)
        return subprocess.run(["bash", "-e", "-c", self.command], check=True, cwd=self.dir, text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env={
                                  **os.environ, "PATH": f"{self.dir}/bin:{os.environ['PATH']}",
                                  "GITHUB_REPOSITORY": SLUG}).stdout

    def history(self) -> list[dict]:
        return json.loads((self.dir / "release_assets" / app_size.ASSET).read_text())

    def test_continues_the_newest_history_of_a_full_release(self):
        self.run_with([release({"name": app_size.ASSET, "id": 5}, draft=True),
                       release({"name": app_size.ASSET, "id": 6}, prerelease=True),
                       release({"name": "sha256sums.txt", "id": 9}),
                       release({"name": app_size.ASSET, "id": 7}),
                       release({"name": app_size.ASSET, "id": 8})])
        self.assertEqual(self.history(), [OLD, {"version": "4.2.0", **NEW}])

    def test_finds_the_history_past_the_first_page_of_releases(self):
        self.run_with([release(prerelease=True)] * 100 + [release({"name": app_size.ASSET, "id": 7})])
        self.assertEqual(self.history(), [OLD, {"version": "4.2.0", **NEW}])

    def test_the_first_one_starts_the_history(self):
        self.run_with([release()])
        self.assertEqual(self.history(), [{"version": "4.2.0", **NEW}])

    def test_records_nothing_and_goes_on_when_the_history_cannot_be_read(self):
        """A file without the earlier releases would be the history the next one continues"""
        self.assertIn("::warning::", self.run_with(None))
        self.assertFalse((self.dir / "release_assets" / app_size.ASSET).exists())


class Notes(unittest.TestCase):
    def text(self, history: list[dict] | None) -> str:
        with tempfile.TemporaryDirectory() as tmp:
            if history is not None:
                (pathlib.Path(tmp) / app_size.ASSET).write_text(json.dumps(history))
            return notes.generate_markdown("4.2.0", "v4.1.0", notes.categorize_commits([]), SLUG, tmp)

    def test_compares_with_the_release_before(self):
        self.assertIn("New app, gzipped: first load 172.4 KiB, whole app 660.4 KiB in 130 files "
                      "(v4.1.0: 201.4 KiB, 682.9 KiB, 169 files).", self.text([OLD, {"version": "4.2.0", **NEW}]))

    def test_first_recorded_release_and_none(self):
        self.assertIn("whole app 660.4 KiB in 130 files.\n", self.text([{"version": "4.2.0", **NEW}]))
        self.assertNotIn("New app, gzipped", self.text(None))
        self.assertNotIn("New app, gzipped", self.text([]))


if __name__ == "__main__":
    unittest.main()
