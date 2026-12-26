#!/usr/bin/env python3
"""A release stops when CI is not green on its commit (.github/scripts/release_ci.sh, the first job of
release.yml), with a switch in the form to release anyway. Runs against a scratch repository and a
stand-in gh that passes saved runs through the --jq program of the script (needs jq)."""
import json
import os
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

import yaml

ROOT = pathlib.Path(__file__).resolve().parent.parent
WORKFLOWS = ROOT / ".github" / "workflows"
SCRIPT = ROOT / ".github" / "scripts" / "release_ci.sh"
CHECKS = ("ci", "app-ui", "app-rust", "app-mcp", "c-checks", "host-tools", "installer", "installer-app")
# answers with the first --limit runs (20, as gh does) of $GH_RUNS/<workflow>.json, keeps its
# arguments; no file: gh fails
GH = """#!/bin/sh
echo "$*" >> "$GH_RUNS/log"
limit=20
while [ $# -gt 0 ]; do
    case "$1" in --limit) limit=$2;; --workflow) file=$2;; --jq) prog=$2;; esac
    shift
done
[ -f "$GH_RUNS/$file.json" ] || { echo "HTTP 502" >&2; exit 1; }
jq ".[:$limit]" "$GH_RUNS/$file.json" | jq -r "$prog"
"""


# on a runner a missing jq fails: skipped tests would pass unseen
@unittest.skipUnless(shutil.which("jq") or os.environ.get("CI"), "no jq on this machine")
class ReleaseCi(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = pathlib.Path(tmp.name)
        self.env = {**os.environ, "GIT_CONFIG_GLOBAL": "/dev/null", "GIT_CONFIG_SYSTEM": "/dev/null",
                    "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t",
                    "GIT_COMMITTER_EMAIL": "t@t", "GH_RUNS": str(self.dir),
                    "PATH": f"{self.dir}:{os.environ['PATH']}"}
        (self.dir / "gh").write_text(GH)
        (self.dir / "gh").chmod(0o755)
        # main: old, before, head (the release), later (a merge after it)
        self.repo = self.dir / "repo"
        self.git("init", "-q", "-b", "main", str(self.repo), cwd=self.dir)
        self.old, self.before, self.head, self.later = (self.commit(n) for n in ("old", "before", "head", "later"))
        self.git("checkout", "-q", self.head)
        for check in CHECKS:
            self.runs(check, (self.head, "success"))

    def git(self, *args, cwd=None):
        return subprocess.run(["git", *args], cwd=cwd or self.repo, env=self.env, check=True,
                              capture_output=True, text=True).stdout.strip()

    def commit(self, name):
        self.git("commit", "-q", "--allow-empty", "-m", name)
        return self.git("rev-parse", "HEAD")

    def runs(self, check, *runs):
        """The runs of a workflow, newest first; a conclusion of None: it still runs."""
        (self.dir / f"{check}.yml.json").write_text(json.dumps(
            [{"headSha": sha, "status": "completed" if end else "in_progress", "conclusion": end or "",
              "url": f"https://x/{check}/{i}"} for i, (sha, end) in enumerate(runs)]))

    def release(self, *anyway):
        res = subprocess.run(["sh", str(SCRIPT), "o/r", *anyway], cwd=self.repo, env=self.env,
                             capture_output=True, text=True)
        return res.returncode, res.stdout

    def stops(self, workflow, why):
        """The release stops for this workflow alone, and the switch turns that into a warning."""
        rc, out = self.release("false")
        self.assertEqual(rc, 1, out)
        self.assertEqual(re.findall(r"::error::(\S+) is not green \(([^)]*)\)", out), [(workflow + ".yml", why)], out)
        rc, out = self.release("true")
        self.assertEqual(rc, 0, out)
        self.assertNotIn("::error::", out)
        self.assertIn(f"::warning::{workflow}.yml is not green ({why})", out)
        self.assertIn("released anyway", out)

    def test_green(self):
        for anyway in ((), ("",), ("false",), ("true",)):   # a tag push has no inputs: empty
            rc, out = self.release(*anyway)
            self.assertEqual(rc, 0, out)
            self.assertIn(f"CI is green on {self.head}", out)
            self.assertNotIn("::", out)
        log = (self.dir / "log").read_text()
        for check in CHECKS:
            self.assertIn(f"run list --repo o/r --workflow {check}.yml --event push --branch main ", log)

    def test_each_workflow_counts(self):
        for check in CHECKS:
            with self.subTest(check):
                self.runs(check, (self.head, "failure"))
                self.stops(check, "failure")
                self.runs(check, (self.head, "success"))

    def test_a_run_that_did_not_succeed(self):
        for end, why in ((None, "still runs"), ("cancelled", "cancelled"), ("timed_out", "timed out")):
            with self.subTest(why):
                self.runs("ci", (self.head, end))
                self.stops("ci", why)

    def test_the_newest_run_of_a_commit_counts(self):
        self.runs("app-ui", (self.head, "success"), (self.head, "failure"))
        self.assertEqual(self.release()[0], 0)

    def test_red_before_a_commit_that_did_not_start_it(self):
        self.runs("app-rust", (self.before, "failure"), (self.old, "success"))
        self.stops("app-rust", "failure")
        self.runs("app-rust", (self.before, "success"), (self.old, "failure"))
        self.assertEqual(self.release()[0], 0)

    def test_runs_of_later_commits_do_not_count(self):
        gone = "1" * 40   # a commit that this repository does not have
        self.runs("app-ui", (self.later, "success"), (gone, "success"), (self.before, "failure"))
        self.stops("app-ui", "failure")
        self.runs("app-ui", (self.later, "failure"), (gone, "failure"), (self.before, "success"))
        self.assertEqual(self.release()[0], 0)

    def test_many_merges_after_the_commit(self):
        # a release re-run days later: the runs of 49 newer merges come first
        self.runs("app-ui", *[(self.later, "failure")] * 49, (self.before, "success"))
        self.assertEqual(self.release()[0], 0)

    def test_ci_must_have_run_on_the_commit(self):
        self.runs("ci", (self.later, "success"), (self.before, "success"))
        self.stops("ci", "unknown")

    def test_unknown_is_not_green(self):
        self.runs("host-tools")
        self.stops("host-tools", "unknown")
        (self.dir / "host-tools.yml.json").unlink()   # gh fails
        self.stops("host-tools", "unknown")


class Workflow(unittest.TestCase):
    def setUp(self):
        self.release = yaml.safe_load((WORKFLOWS / "release.yml").read_text(encoding="utf-8"))

    def test_the_check_comes_first(self):
        jobs = self.release["jobs"]
        # nothing is written before it, and every other job waits for it through prepare-version
        self.assertEqual([n for n, j in jobs.items() if "needs" not in j], ["check-ci"])
        self.assertEqual(jobs["prepare-version"]["needs"], "check-ci")
        self.assertNotIn("if", jobs["prepare-version"])
        self.assertEqual(jobs["check-ci"]["permissions"], {"contents": "read", "actions": "read"})
        self.assertNotIn("continue-on-error", jobs["check-ci"])
        checkout, step = jobs["check-ci"]["steps"]
        self.assertEqual(set(step), {"name", "env", "run"})   # no "if", no "continue-on-error"
        self.assertEqual(checkout["with"]["fetch-depth"], 0)
        self.assertEqual(step["run"], 'sh .github/scripts/release_ci.sh "$REPO" "$ANYWAY"')
        self.assertEqual(step["env"]["ANYWAY"], "${{ inputs.release_anyway }}")

    def test_only_two_jobs_write(self):
        self.assertEqual(self.release["permissions"], {"contents": "read"})
        self.assertEqual({n for n, j in self.release["jobs"].items() if "write" in str(j.get("permissions", ""))},
                         {"prepare-version", "publish-release"})

    def test_the_switch_is_off_by_default(self):
        switch = self.release[True]["workflow_dispatch"]["inputs"]["release_anyway"]   # True: "on" in YAML 1.1
        self.assertEqual((switch["type"], switch["default"]), ("boolean", False))

    def test_every_check_of_main_is_in_the_list(self):
        listed = re.search(r"^for workflow in (.*); do$", SCRIPT.read_text(encoding="utf-8"), re.M)[1].split()
        self.assertEqual(tuple(listed), CHECKS)
        on_main = set()
        for path in WORKFLOWS.glob("*.yml"):
            on = yaml.safe_load(path.read_text(encoding="utf-8"))[True]
            push = on.get("push") if isinstance(on, dict) else None
            if push and "main" in push.get("branches", []):
                on_main.add(path.stem)
        self.assertEqual(on_main - {"pages"}, set(CHECKS))   # pages.yml publishes the web page of docs/


if __name__ == "__main__":
    unittest.main()
