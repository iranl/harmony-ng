#!/usr/bin/env python3
"""The releases of the web app and of hng-core (.github/workflows/app-release.yml,
scripts/app_release.py) leave the firmware's alone: their tags start no firmware release, they are
never GitHub's "latest" release, and what reads the releases or the tags for a firmware passes
over them. And only a tag that fits its tree, on main, is released."""

from __future__ import annotations

import fnmatch
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest

import yaml

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
WORKFLOWS = REPO_DIR / ".github" / "workflows"
sys.path.insert(0, str(REPO_DIR / "scripts"))
import app_release  # noqa: E402
import dev_ota_plan  # noqa: E402
import generate_release_notes  # noqa: E402

APP_TAGS = ("ui-v9.0.0", "hng-core-v9.0.0")


def workflow(path: pathlib.Path) -> tuple[dict, dict]:
    """A workflow and its triggers (YAML 1.1 reads the key "on" as true)"""
    wf = yaml.safe_load(path.read_text(encoding="utf-8"))
    on = wf.get("on", wf.get(True))
    return wf, on if isinstance(on, dict) else dict.fromkeys([on] if isinstance(on, str) else on)


def started_by_tag(on: dict, tag: str) -> bool:
    if "push" not in on:
        return False
    push = on["push"] or {}
    if "tags" in push:
        return any(fnmatch.fnmatchcase(tag, pattern) for pattern in push["tags"])
    # a push trigger with only branches ignores tags; one with neither takes them all
    return "branches" not in push


class FirmwareUnaffected(unittest.TestCase):
    def test_each_tag_starts_its_own_release_only(self):
        triggers = {path.name: workflow(path)[1] for path in sorted(WORKFLOWS.glob("*.yml"))}
        for tag, want in (*((t, ["app-release.yml"]) for t in APP_TAGS), ("v9.0.0", ["release.yml"])):
            with self.subTest(tag=tag):
                self.assertEqual([name for name, on in triggers.items() if started_by_tag(on, tag)], want)

    def test_release_is_never_the_latest(self):
        """Run as the workflow runs it, with a stub for gh: a pre-release, which GitHub's
        releases/latest never returns."""
        steps = workflow(WORKFLOWS / "app-release.yml")[0]["jobs"]["publish"]["steps"]
        script = next(s["run"] for s in steps if s.get("name") == "Create GitHub Release")
        for tag, files in (("ui-v9.0.0", ["SHA256SUMS", "harmony-ng-ui-v9.0.0.tar.gz"]), ("hng-core-v9.0.0", [])):
            with self.subTest(tag=tag), tempfile.TemporaryDirectory() as tmp:
                t = pathlib.Path(tmp)
                (t / "bin").mkdir()
                for tool, body in (("python", "echo notes"), ("gh", f'printf "%s\\n" "$@" > "{t}/gh_args"')):
                    (t / "bin" / tool).write_text(f"#!/bin/sh\n{body}\n")
                    (t / "bin" / tool).chmod(0o755)
                if files:
                    (t / "assets").mkdir()
                for name in files:
                    (t / "assets" / name).write_bytes(b"")
                subprocess.run(["bash", "-e", "-c", script], check=True, cwd=t, capture_output=True, env={
                    **os.environ, "PATH": f"{t}/bin:{os.environ['PATH']}", "GITHUB_REF_NAME": tag, "TITLE": "A title"})
                args = (t / "gh_args").read_text().splitlines()
                self.assertEqual(args[:3], ["release", "create", tag])
                self.assertEqual(sorted(a for a in args if a.startswith("assets/")), [f"assets/{f}" for f in files])
                self.assertIn("--prerelease", args)
                self.assertIn("--latest=false", args)
                self.assertIn("A title", args)

    def test_the_updaters_ask_for_the_latest_release_only(self):
        """The full list of releases has the pre-releases too"""
        found = subprocess.run(
            ["git", "-C", str(REPO_DIR), "grep", "-oE", r"api\.github\.com/repos/[^ \"'`]*/releases[^ \"'`]*", "--",
             "payload", "android-app/src", "frontend/src", "app", "tools", "remote", ":!*.test.ts"],
            capture_output=True, text=True).stdout.splitlines()
        readers = dict(line.split(":", 1) for line in found)
        self.assertLessEqual({"payload/scripts/update.sh", "android-app/src/update_source.js",
                              "frontend/src/utils/update_source.js"}, set(readers))
        self.assertEqual([r for r in readers.items() if not r[1].endswith("/releases/latest")], [])

    def test_ci_checks_the_fallback_of_firmware_releases_only(self):
        """ci.yml lists the pre-releases too: its filter keeps the firmware's tags"""
        pattern = re.search(r'\.tagName \| test\("([^"]+)"\)', (WORKFLOWS / "ci.yml").read_text(encoding="utf-8"))[1]
        self.assertTrue(re.search(pattern, "v4.0.1"))
        for tag in APP_TAGS:
            self.assertIsNone(re.search(pattern, tag))

    def test_firmware_versions_come_from_firmware_tags(self):
        tags = ["v4.0.0", "v4.0.1", *APP_TAGS]
        self.assertEqual(dev_ota_plan.compute_base("4.0.0", tags), "4.0.1")
        self.assertEqual(generate_release_notes.find_previous_tag("10.0.0", tags), "v4.0.1")


class Tags(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(app_release.parse_tag("ui-v0.1.0"), ("ui", "0.1.0"))
        self.assertEqual(app_release.parse_tag("hng-core-v1.20.3"), ("hng-core", "1.20.3"))
        for tag in ("v4.0.1", "ui-v1", "ui-v1.0", "ui-v1.0.0-rc.1", "ui-v01.0.0", "hub-v1.0.0", "ui-v1.0.0\n"):
            with self.subTest(tag=tag), self.assertRaises(app_release.ReleaseError):
                app_release.parse_tag(tag)

    def test_previous_is_of_the_same_component(self):
        tags = ["ui-v0.9.0", "ui-v0.10.0", "ui-v0.11.0", "hng-core-v0.10.5", "v0.10.9"]
        self.assertEqual(app_release.previous_tag(tags, "ui-v0.11.0"), "ui-v0.10.0")
        self.assertIsNone(app_release.previous_tag(tags, "hng-core-v0.10.5"))


class ReleasedTree(unittest.TestCase):
    """check and notes on a small repository with the files they read"""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = pathlib.Path(tmp.name)
        self.git("init", "-q", "-b", "main")
        (self.root / "app" / "ui").mkdir(parents=True)
        (self.root / "VERSION").write_text("4.0.1\n")
        self.set_versions("0.1.0")
        self.commit("feat: start")

    def git(self, *args: str) -> None:
        subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false",
                        "-c", "tag.gpgsign=false", "-C", str(self.root), *args], check=True, capture_output=True)

    def commit(self, subject: str) -> None:
        self.git("add", ".")
        self.git("commit", "-q", "--allow-empty", "-m", subject)

    def set_versions(self, version: str, lock: str | None = None) -> None:
        ui = self.root / "app" / "ui"
        (ui / "package.json").write_text(json.dumps({"version": version}))
        (ui / "package-lock.json").write_text(
            json.dumps({"version": version, "packages": {"": {"version": lock or version}}}))
        (self.root / "app" / "Cargo.toml").write_text(f'[workspace.package]\nversion = "{version}"\n')

    def check(self, tag: str) -> dict[str, str]:
        return app_release.check(self.root, tag, main="main")

    def test_released(self):
        self.assertEqual(self.check("ui-v0.1.0"),
                         {"component": "ui", "version": "0.1.0", "title": "Harmony-NG web app v0.1.0"})
        self.assertEqual(self.check("hng-core-v0.1.0")["title"], "hng-core v0.1.0")

    def test_refused_on_another_version(self):
        for tag in ("ui-v0.2.0", "hng-core-v0.2.0"):
            with self.subTest(tag=tag), self.assertRaisesRegex(app_release.ReleaseError, "says 0.1.0"):
                self.check(tag)
        self.set_versions("0.2.0", lock="0.1.0")
        with self.assertRaisesRegex(app_release.ReleaseError, "package-lock.json"):
            self.check("ui-v0.2.0")

    def test_refused_off_main(self):
        self.git("checkout", "-q", "-b", "other")
        self.commit("feat: not merged")
        with self.assertRaisesRegex(app_release.ReleaseError, "not on main"):
            self.check("ui-v0.1.0")

    def test_notes(self):
        first = app_release.notes(self.root, "hng-core-v0.1.0")
        self.assertIn('hng-core = { git = "https://github.com/Harmony-NG/harmony-ng", tag = "hng-core-v0.1.0" }', first)
        self.assertIn("on firmware v4.0.1", first)
        self.assertIn("First release.", first)
        self.git("tag", "ui-v0.1.0")
        (self.root / "app" / "ui" / "a").write_text("a")
        self.commit("feat(ui): a change of the app")
        (self.root / "VERSION").write_text("4.0.2\n")
        self.commit("chore: a change of the firmware")
        text = app_release.notes(self.root, "ui-v0.2.0")
        self.assertIn("harmony-ng-ui-v0.2.0.tar.gz", text)
        self.assertIn("### Changes since ui-v0.1.0", text)
        self.assertIn("- feat(ui): a change of the app (", text)
        self.assertNotIn("a change of the firmware", text)


if __name__ == "__main__":
    unittest.main()
