#!/usr/bin/env python3
""".github/workflows/dev-ota.yml keeps its security model (docs/DEV_BUILDS.md). Read as YAML; the
workflow itself cannot run here.

- only schedule and workflow_dispatch (never pull_request_target or pull_request);
- no permission by default, cache-mode read for the workflow;
- the build job runs untrusted code: contents read only, no Environment, no secret, cache-mode
  read, checks out the pinned commit without credentials, tries a cache save before the build
  (the canary) and uploads its result as an artifact only;
- the publish job: Environment ota-dev, main's commit, actions/* only, the artifact downloaded
  outside the checkout, refuses to sign when the canary was saved, cache-mode none;
- in the trusted jobs no expression is expanded inside a shell line (values go through env), and
  in the build job no plan output either;
- the comment job can only write comments.
"""

from __future__ import annotations

import pathlib
import re
import unittest

import yaml

WF = pathlib.Path(__file__).resolve().parent.parent / ".github" / "workflows" / "dev-ota.yml"


class DevOtaWorkflow(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = WF.read_text()
        cls.wf = yaml.safe_load(cls.text)
        cls.jobs = cls.wf["jobs"]

    def test_triggers(self):
        on = self.wf.get("on", self.wf.get(True))
        self.assertEqual(set(on), {"schedule", "workflow_dispatch"})
        code = "\n".join(line for line in self.text.splitlines() if not line.lstrip().startswith("#"))
        self.assertNotIn("pull_request_target", code)
        self.assertEqual(set(on["workflow_dispatch"]["inputs"]["kind"]["options"]), {"nightly", "pr", "branch"})

    def test_defaults(self):
        self.assertEqual(self.wf["permissions"], {})
        self.assertEqual(self.wf["cache-mode"], "read")
        self.assertEqual(set(self.jobs), {"plan", "build", "publish", "comment", "sweep"})

    def run_lines(self, job):
        return [s.get("run", "") for s in self.jobs[job]["steps"] if "run" in s]

    def test_build_job_is_untrusted(self):
        b = self.jobs["build"]
        self.assertEqual(b["permissions"], {"contents": "read"})
        self.assertEqual(b["cache-mode"], "read")
        self.assertNotIn("environment", b)
        self.assertNotIn("secrets.", yaml.safe_dump(b))
        steps = b["steps"]
        names = [s.get("name", "") for s in steps]
        canary = next(i for i, s in enumerate(steps) if s.get("uses", "").startswith("actions/cache/save"))
        checkout = next(i for i, s in enumerate(steps) if s.get("uses", "").startswith("actions/checkout"))
        build = next(i for i, n in enumerate(names) if n.startswith("Build"))
        self.assertLess(canary, checkout, "the canary is saved before the build's code is there")
        self.assertTrue(steps[canary].get("continue-on-error"))
        self.assertEqual(steps[checkout]["with"]["persist-credentials"], False)
        self.assertEqual(steps[checkout]["with"]["ref"], "${{ needs.plan.outputs.sha }}")
        self.assertLess(checkout, build)
        for s in steps:
            u = s.get("uses", "")
            self.assertFalse(u.startswith("actions/cache@"), "a cache step that saves: " + u)
            if u.startswith("actions/setup-node"):
                self.assertNotIn("cache", s.get("with", {}), "setup-node must not cache")
        upload = [s for s in steps if s.get("uses", "").startswith("actions/upload-artifact")]
        self.assertEqual(len(upload), 1)
        for line in self.run_lines("build"):
            self.assertNotIn("needs.plan.outputs", line, "plan outputs go through env")

    def test_publish_job(self):
        p = self.jobs["publish"]
        self.assertEqual(p["environment"], "ota-dev")
        self.assertEqual(p["cache-mode"], "none")
        self.assertEqual(p["permissions"], {"contents": "write", "actions": "read", "pull-requests": "read"})
        steps = p["steps"]
        for s in steps:
            u = s.get("uses", "")
            if u:
                self.assertTrue(u.startswith("actions/"), "only actions/* in the signing job: " + u)
        co = next(s for s in steps if s.get("uses", "").startswith("actions/checkout"))
        self.assertEqual(co["with"]["ref"], "${{ github.sha }}")
        self.assertEqual(co["with"]["persist-credentials"], False)
        dl = next(s for s in steps if s.get("uses", "").startswith("actions/download-artifact"))
        self.assertTrue(dl["with"]["path"].startswith("${{ runner.temp }}"), "the artifact is unpacked outside the checkout")
        self.assertTrue(any("actions/caches?key=" in line for line in self.run_lines("publish")), "the canary check")
        self.assertTrue(any("scripts/publish_dev_ota.py" in line for line in self.run_lines("publish")))

    def test_canary_checked_for_every_attempt(self):
        """The publish job asks for the canary of every attempt of the run (a prefix): a re-run of
        the failed publish job is a later attempt whose build job never ran again"""
        save = next(s for s in self.jobs["build"]["steps"] if s.get("uses", "").startswith("actions/cache/save"))
        check = next(s for s in self.jobs["publish"]["steps"] if "actions/caches?key=" in s.get("run", ""))
        prefix = check["env"]["KEY"]
        self.assertEqual(prefix, "dev-ota-canary-${{ github.run_id }}-")
        self.assertNotIn("run_attempt", prefix)
        self.assertTrue(save["with"]["key"].startswith(prefix), save["with"]["key"])
        self.assertIn('actions/caches?key=$KEY"', check["run"])
        self.assertIn('[ "$n" != 0 ]', check["run"])

    def test_publish_queue_keeps_every_pending_run(self):
        c = self.jobs["publish"]["concurrency"]
        self.assertEqual(c["group"], "ota-dev-publish")
        self.assertIs(c["cancel-in-progress"], False)
        self.assertEqual(c.get("queue"), "max", "a third queued publish must not cancel the pending one")

    def test_no_expression_in_trusted_shell_lines(self):
        for job in ("plan", "publish", "comment", "sweep"):
            for line in self.run_lines(job):
                self.assertNotRegex(line, r"\$\{\{", f"{job}: an expression inside a shell line")

    def test_listings_stop_on_failure(self):
        step = next(s for s in self.jobs["publish"]["steps"] if s.get("name", "").startswith("Open pull requests"))
        self.assertEqual(step.get("shell"), "bash")
        self.assertIn("set -euo pipefail", step["run"])

    def test_sweep_job(self):
        """A nightly skipped because main did not move still removes the builds of closed pull
        requests and deleted branches: the publishing credential only (no signing key), main's
        commit, the publish job's concurrency group, the same fail-closed listings"""
        w = self.jobs["sweep"]
        self.assertEqual(w["needs"], "plan")
        self.assertEqual(w["if"], "needs.plan.outputs.sweep == 'true'")
        self.assertEqual(self.jobs["plan"]["outputs"]["sweep"], "${{ steps.plan.outputs.sweep }}")
        self.assertEqual(w["environment"], "ota-dev")
        self.assertEqual(w["cache-mode"], "none")
        self.assertEqual(w["permissions"], {"contents": "write", "pull-requests": "read"})
        self.assertEqual(w["concurrency"], self.jobs["publish"]["concurrency"])
        dump = yaml.safe_dump(w)
        self.assertNotIn("OTA_DEV_SIGNING_KEY", dump)
        for s in w["steps"]:
            u = s.get("uses", "")
            if u:
                self.assertTrue(u.startswith("actions/"), u)
        co = next(s for s in w["steps"] if s.get("uses", "").startswith("actions/checkout"))
        self.assertEqual(co["with"]["ref"], "${{ github.sha }}")
        self.assertEqual(co["with"]["persist-credentials"], False)
        listing = next(s for s in w["steps"] if s.get("name", "").startswith("Open pull requests"))
        self.assertEqual(listing.get("shell"), "bash")
        self.assertIn("set -euo pipefail", listing["run"])
        self.assertTrue(any("publish_dev_ota.py --sweep-only" in line for line in self.run_lines("sweep")))

    def test_comment_job(self):
        c = self.jobs["comment"]
        self.assertEqual(c["permissions"], {"pull-requests": "write"})
        self.assertNotIn("title", yaml.safe_dump(c["steps"]), "the comment carries no attacker text")
        # the way back: Stable, or Beta while the build's base is a pre-release, or the release bundle
        text = "".join(s.get("run", "") for s in c["steps"])
        self.assertIn("Stable releases", text)
        self.assertIn("Beta (pre-releases)", text)
        self.assertIn("release bundle", text)

    def test_plan_job(self):
        p = self.jobs["plan"]
        self.assertEqual(p.get("if"), "github.ref == 'refs/heads/main'", "the plan runs for main only")
        self.assertEqual(p["permissions"], {"contents": "read", "pull-requests": "read"})
        co = next(s for s in p["steps"] if s.get("uses", "").startswith("actions/checkout"))
        self.assertEqual(co["with"]["ref"], "${{ github.sha }}")
        self.assertTrue(any("scripts/dev_ota_plan.py" in line for line in self.run_lines("plan")))

    def test_setup_limits_the_deploy_key(self):
        """docs/DEV_BUILDS.md 2.3: the deploy key can push only ota-dev (a ruleset on all branches
        but ota-dev and on all tags, creations restricted too), and it is created only once the
        release key is in an Environment"""
        doc = (WF.parent.parent.parent / "docs" / "DEV_BUILDS.md").read_text()
        setup = doc[doc.index("### 2.3"):doc.index("### 2.4")]
        step3 = setup[setup.index("3. A deploy key"):setup.index("4. Rulesets")]
        self.assertIn("Only after steps 4 and\n   6", step3)
        step4 = setup[setup.index("4. Rulesets"):setup.index("5. The branch")]
        for want in ("**All branches**", "excluding `ota-dev`", "Restrict creations", "Restrict updates",
                     "Restrict deletions", "**All tags**", "GitHub Actions app", 'never "Deploy keys"',
                     "a push of a new branch name"):
            self.assertIn(want, step4)
        self.assertNotIn("target\n   `main`, `ota`, `ota4`, `ota-beta` and all tags", setup)
        step6 = setup[setup.index("6. "):]
        self.assertIn("Required before step 3", step6)
        self.assertIn("environment: release", step6)

    def test_actions_pinned_like_the_other_workflows(self):
        other = set(re.findall(r"uses: (\S+)", "".join(p.read_text() for p in WF.parent.glob("*.yml") if p != WF)))
        majors = {u.split("@")[0].split("/")[0] + "/" + u.split("@")[0].split("/")[1]: u.split("@")[1] for u in other}
        for u in re.findall(r"uses: (\S+)", self.text):
            base = "/".join(u.split("@")[0].split("/")[:2])
            self.assertEqual(u.split("@")[1], majors.get(base), u)


if __name__ == "__main__":
    unittest.main()
