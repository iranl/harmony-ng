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

import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import tempfile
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

    def test_comment_names_the_published_platform(self):
        # the platform comes from the publisher (a value from its list), checked again in the shell
        pub = self.jobs["publish"]
        self.assertEqual(pub["outputs"], {"platform": "${{ steps.publish.outputs.platform }}"})
        step = next(s for s in pub["steps"] if s.get("id") == "publish")
        self.assertIn("scripts/publish_dev_ota.py", step["run"])
        self.assertNotIn("--platform", step["run"])
        self.assertNotIn("platform", self.jobs["plan"]["outputs"], "the build names the platform, not the plan")
        c = self.jobs["comment"]
        self.assertIn("publish", c["needs"])
        step = c["steps"][0]
        self.assertEqual(step["env"]["DEV_PLATFORM"], "${{ needs.publish.outputs.platform }}")
        self.assertIn('case "$DEV_PLATFORM" in v4|v4-time64) ;; *) exit 1 ;; esac', step["run"])
        # a v4-time64 build gets its own steps: a plain v4 Hub refuses it and does not list it
        self.assertIn('if [ "$DEV_PLATFORM" = v4 ]; then', step["run"])
        self.assertIn("POST /api/update-channel", step["run"])
        self.assertIn("transition release", step["run"])

    def render_comment(self, platform):
        # the comment step run with a stub gh that keeps the body
        d = pathlib.Path(tempfile.mkdtemp(prefix="devcomment_"))
        self.addCleanup(shutil.rmtree, d, True)
        (d / "gh").write_text('#!/bin/sh\nwhile [ $# -gt 0 ]; do [ "$1" = --body-file ] && cp "$2" "$OUT"; shift; done\n')
        (d / "gh").chmod(0o755)
        env = {**os.environ, "PATH": f"{d}:{os.environ['PATH']}", "RUNNER_TEMP": str(d), "OUT": str(d / "body.md"),
               "GH_TOKEN": "x", "REPO": "o/r", "DEV_PR": "4242", "DEV_VERSION": "4.0.0.58", "DEV_SHA": "ab12",
               "DEV_PLATFORM": platform, "ACTOR": "someone"}
        r = subprocess.run(["bash", "-e", "-c", self.jobs["comment"]["steps"][0]["run"]], env=env,
                           capture_output=True, text=True)
        return r.returncode, (d / "body.md").read_text() if (d / "body.md").exists() else None

    def test_comment_text_per_platform(self):
        rc, v4 = self.render_comment("v4")
        self.assertEqual(rc, 0)
        self.assertIn("Stable releases", v4)
        self.assertNotIn("v4-time64", v4)
        self.assertIn("pick #4242", v4)
        self.assertIn("Remotes are updated from the Remotes page afterwards", v4)
        rc, t64 = self.render_comment("v4-time64")
        self.assertEqual(rc, 0)
        # no channel leads back: only a v4 bundle with its kernel and root file system
        self.assertNotIn("Stable releases", t64)
        self.assertNotIn("Beta", t64)
        self.assertIn("No update channel leads back to v4", t64)
        self.assertIn("never --skip-kernel-check", t64)
        # a Hub already on v4-time64 takes it the usual way; the API way for a transition Hub
        self.assertIn("A Hub already on v4-time64", t64)
        self.assertIn('{"channel": "pr:4242"}', t64)
        self.assertIn("pick #4242", t64)
        self.assertIn("This install is the crossing to v4-time64", t64)
        self.assertNotIn("MQTT", t64)
        # remotes: the transition Hub updates them first (its remote_ui reports Linux 6.18 once the
        # remote runs it), so the crossing line sends the tester there before it crosses
        crossing = next(line for line in t64.splitlines() if "This install is the crossing" in line)
        self.assertLess(crossing.index("first update each remote (see Remotes below)"),
                        crossing.index("POST /api/update-channel"))
        remotes = next(line for line in t64.splitlines() if line.startswith("- Remotes:"))
        self.assertIn("a v4-time64 Hub updates over RF only a remote whose remote_ui reports the Linux 6.18 system", remotes)
        self.assertIn("the transition release's remote_ui does, once the remote runs Linux 6.18", remotes)
        self.assertIn("After the crossing the Remotes page updates them", remotes)
        self.assertIn("Only a remote the Hub could not update before the crossing needs USB", remotes)
        self.assertIn("tools/install_remote_kernel6.py", remotes)
        # the transition release's remote_ui reports Linux 6.18: the Remotes page before the
        # crossing, USB (built first) only for a remote it could not update
        self.assertIn("while the Hub still runs the transition release, update each remote from the Remotes page", remotes)
        self.assertIn("build this tree's remote_ui (bash build/compile_all.sh remote)", remotes)
        self.assertIn("remote/deploy_remote.py", remotes)
        self.assertNotIn("today every remote", remotes)
        self.assertNotIn("Remotes are updated from the Remotes page afterwards", t64)
        # the bundle that leads back, and the platform mark an older one leaves
        back = t64.split("No update channel leads back")[1]
        self.assertIn("a v4 release bundle", back)
        self.assertIn("4.0.0 beta3, the last v4 release; an older 4.0.0 beta's works too", back)
        self.assertIn("answer yes when it offers to write the bundle's kernel and root file system", back)
        self.assertIn("Then update the remotes from the Remotes page", t64)
        for bad in ("", "v5", "v4;id"):
            self.assertEqual(self.render_comment(bad), (1, None))

    def test_toolchains_pinned_everywhere(self):
        # every Bootlin tarball has one SHA-256 in all workflows, every download checks it, and
        # every cache key ends with the first 12 digits of that SHA-256
        url_re = re.compile(r"(?:https://toolchains\.bootlin\.com|\$B)/\S*?/((mips32|armv5-eabi)--uclibc--stable-"
                            r"(2017\.05|2026\.08-1)\S*?\.tar\.(?:bz2|xz))")
        hashes = {}
        for wf in sorted(WF.parent.glob("*.yml")):
            text = wf.read_text()
            for m in url_re.finditer(text):
                after = text[m.end():m.end() + 300]
                h = re.search(r"\b[0-9a-f]{64}\b", after)
                self.assertIsNotNone(h, f"{wf.name}: {m.group(1)} is downloaded without a SHA-256 check")
                # a direct download checks right after it; dev-ota's fetch() checks inside (below)
                if not m.group(0).startswith("$B"):
                    self.assertIn("sha256sum -c", after, f"{wf.name}: {m.group(1)}")
                arch = "mips32" if m.group(2) == "mips32" else "armv5"
                hashes.setdefault((arch, m.group(3)), set()).add(h.group(0))
        for k, v in hashes.items():
            self.assertEqual(len(v), 1, f"{k}: more than one SHA-256 across the workflows: {v}")
        # the published SHA-256 of each Bootlin tarball (toolchains.bootlin.com, .sha256 files)
        self.assertEqual({k: next(iter(v)) for k, v in hashes.items()}, {
            ("mips32", "2017.05"): "a75aeb0f82eaeaf1989a7dfdf80219486b5ed1470c29c6f253fbcf824922c29f",
            ("mips32", "2026.08-1"): "bc4529aec62251d2dc59215944354b571dd8a66c4cfb17a552663f50a6d9e290",
            ("armv5", "2017.05"): "9afe6d92b2fdb5eee75c90f776374d19aa1203d5679651b289a4030dc9982036",
            ("armv5", "2026.08-1"): "2e78440c4b37a9c84d6165f12fd2525e72bf88c32445e1c3400d1e01384c92ce",
        })
        keys = 0
        for wf in sorted(WF.parent.glob("*.yml")):
            for m in re.finditer(r"key: bootlin-(mips32|armv5)-uclibc-(2017\.05|2026\.08-1)-([0-9a-f]+)", wf.read_text()):
                keys += 1
                (h,) = hashes[(m.group(1), m.group(2))]
                self.assertEqual(m.group(3), h[:12], f"{wf.name}: {m.group(0)}")
        self.assertGreaterEqual(keys, 4)
        # the build job downloads each of the four (no restore can leave one out unseen)
        run = "".join(s.get("run", "") for s in self.jobs["build"]["steps"])
        self.assertEqual(len(re.findall(r'^\s*fetch "\$B/', run, re.M)), 4)
        self.assertIn('echo "$2  $RUNNER_TEMP/tc.tar" | sha256sum -c -', run)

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
        # Actions only: a workflow of this repository (uses: ./.github/workflows/...) has no version
        other = {u for u in re.findall(r"uses: (\S+)", "".join(p.read_text() for p in WF.parent.glob("*.yml") if p != WF))
                 if not u.startswith("./")}
        majors = {u.split("@")[0].split("/")[0] + "/" + u.split("@")[0].split("/")[1]: u.split("@")[1] for u in other}
        for u in re.findall(r"uses: (\S+)", self.text):
            base = "/".join(u.split("@")[0].split("/")[:2])
            self.assertEqual(u.split("@")[1], majors.get(base), u)


class ToolchainStep(unittest.TestCase):
    """Runs the build job's "Install the Bootlin toolchains a cache did not hold" step as GitHub
    does (bash -e: the step has no shell:, so GitHub runs "bash -e {0}"), with file:// stand-ins for the four tarballs (their pinned SHA-256
    replaced by the stand-ins'), in a tree whose compile_all.sh is main's (2017.05 only) or the
    v4-time64 one (names 2026.08-1)."""

    NAMES = {
        "mips32--uclibc--stable": ("mips32", "mips32--uclibc--stable-2017.05-toolchains-1-1.tar.bz2",
                                   "a75aeb0f82eaeaf1989a7dfdf80219486b5ed1470c29c6f253fbcf824922c29f"),
        "mips32--uclibc--stable-2026.08-1": ("mips32", "mips32--uclibc--stable-2026.08-1.tar.xz",
                                             "bc4529aec62251d2dc59215944354b571dd8a66c4cfb17a552663f50a6d9e290"),
        "armv5-eabi--uclibc--stable": ("armv5-eabi", "armv5-eabi--uclibc--stable-2017.05-toolchains-1-1.tar.bz2",
                                       "9afe6d92b2fdb5eee75c90f776374d19aa1203d5679651b289a4030dc9982036"),
        "armv5-eabi--uclibc--stable-2026.08-1": ("armv5-eabi", "armv5-eabi--uclibc--stable-2026.08-1.tar.xz",
                                                 "2e78440c4b37a9c84d6165f12fd2525e72bf88c32445e1c3400d1e01384c92ce"),
    }
    OLD = {"mips32--uclibc--stable", "armv5-eabi--uclibc--stable"}
    NEW = {"mips32--uclibc--stable", "mips32--uclibc--stable-2026.08-1", "armv5-eabi--uclibc--stable-2026.08-1"}

    @classmethod
    def setUpClass(cls):
        wf = yaml.safe_load(WF.read_text())
        cls.script = next(s["run"] for s in wf["jobs"]["build"]["steps"]
                          if s.get("name") == "Install the Bootlin toolchains a cache did not hold")

    def setUp(self):
        self.d = pathlib.Path(tempfile.mkdtemp(prefix="tcstep_"))
        self.addCleanup(shutil.rmtree, self.d, True)
        self.srv = self.d / "srv"
        self.sha = {}
        for folder, (arch, name, _) in self.NAMES.items():
            src = self.d / "src" / folder
            (src / folder / "bin").mkdir(parents=True)
            (src / folder / "bin" / "gcc").write_text("#!/bin/sh\n")
            # a large second file, so that a cut tarball unpacks part of the folder
            (src / folder / "zz.bin").write_bytes(os.urandom(1 << 20))
            out = self.srv / arch / "tarballs" / name
            out.parent.mkdir(parents=True, exist_ok=True)
            subprocess.run(["tar", "-c" + ("j" if name.endswith("bz2") else "J") + "f", str(out), "-C", str(src), folder],
                           check=True)
            self.sha[folder] = hashlib.sha256(out.read_bytes()).hexdigest()

    def tarball(self, folder):
        arch, name, _ = self.NAMES[folder]
        return self.srv / arch / "tarballs" / name

    def cut(self, folder):
        # a truncated tarball whose SHA-256 is the pinned one: tar fails half-way
        p = self.tarball(folder)
        p.write_bytes(p.read_bytes()[: p.stat().st_size // 2])
        self.sha[folder] = hashlib.sha256(p.read_bytes()).hexdigest()

    def run_step(self, new_tree, keep=()):
        tree = self.d / "tree"
        shutil.rmtree(tree, True)
        (tree / "build").mkdir(parents=True)
        (tree / "build" / "compile_all.sh").write_text(
            'TC_VER="${TOOLCHAIN_VER:-2026.08-1}"\n' if new_tree else 'export PATH="$PWD/build/toolchains/mips32--uclibc--stable/bin:$PATH"\n')
        for folder in keep:
            (tree / "build" / "toolchains" / folder).mkdir(parents=True)
        script = self.script
        self.assertEqual(script.count("B=https://toolchains.bootlin.com/downloads/releases/toolchains\n"), 1)
        script = script.replace("B=https://toolchains.bootlin.com/downloads/releases/toolchains\n", f"B=file://{self.srv}\n")
        for folder, (_, _, pinned) in self.NAMES.items():
            self.assertEqual(script.count(pinned), 1, folder)
            script = script.replace(pinned, self.sha[folder])
        tmp = self.d / "runner_temp"
        tmp.mkdir(exist_ok=True)
        r = subprocess.run(["bash", "--noprofile", "--norc", "-e", "-c", script], cwd=tree,
                           env={**os.environ, "RUNNER_TEMP": str(tmp)}, capture_output=True, text=True, timeout=120)
        tc = tree / "build" / "toolchains"
        have = {p.name for p in tc.iterdir()} if tc.is_dir() else set()
        return r, have, list(tmp.iterdir())

    def test_each_tree_gets_the_toolchains_it_uses(self):
        r, have, left = self.run_step(new_tree=False)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(have, self.OLD)
        self.assertEqual(left, [])
        r, have, _ = self.run_step(new_tree=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(have, self.NEW, "the v4-time64 tree does not use ARM 2017.05")
        for folder in have:
            self.assertTrue((self.d / "tree" / "build" / "toolchains" / folder / "bin" / "gcc").is_file())

    def test_a_folder_already_there_is_not_downloaded(self):
        for f in self.NAMES:
            self.tarball(f).unlink()
        r, have, _ = self.run_step(new_tree=True, keep=self.NEW)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(have, self.NEW)

    def test_new_toolchain_failures_are_warnings_and_leave_no_folder(self):
        for name, spoil in (("wrong SHA-256", lambda f: self.sha.__setitem__(f, "0" * 64)),
                            ("missing", lambda f: self.tarball(f).unlink()),
                            ("cut", self.cut)):
            with self.subTest(name):
                self.setUp()
                # both: the ARM one is the last fetch, so no later download hides a temp file left
                spoil("mips32--uclibc--stable-2026.08-1")
                spoil("armv5-eabi--uclibc--stable-2026.08-1")
                r, have, left = self.run_step(new_tree=True)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertEqual(r.stdout.count("::warning::"), 2)
                self.assertEqual(have, {"mips32--uclibc--stable"})
                self.assertEqual(left, [])

    def test_a_tarball_without_its_folder_is_refused(self):
        # a good hash, but the tarball unpacks to another folder name: 2017.05 stops, 2026.08-1 warns
        for folder, new_tree, ok in (("mips32--uclibc--stable", False, False),
                                     ("armv5-eabi--uclibc--stable-2026.08-1", True, True)):
            with self.subTest(folder):
                self.setUp()
                arch, name, _ = self.NAMES[folder]
                src = self.d / "other"
                (src / "renamed" / "bin").mkdir(parents=True)
                out = self.tarball(folder)
                subprocess.run(["tar", "-c" + ("j" if name.endswith("bz2") else "J") + "f", str(out), "-C", str(src),
                                "renamed"], check=True)
                self.sha[folder] = hashlib.sha256(out.read_bytes()).hexdigest()
                r, have, left = self.run_step(new_tree=new_tree)
                self.assertEqual(r.returncode == 0, ok, r.stdout + r.stderr)
                self.assertNotIn(folder, have)
                self.assertEqual(left, [])

    def test_old_toolchain_failures_stop_the_step(self):
        cases = (("v4 tree, ARM missing", False, "armv5-eabi--uclibc--stable", lambda f: self.tarball(f).unlink()),
                 ("v4 tree, MIPS wrong SHA-256", False, "mips32--uclibc--stable", lambda f: self.sha.__setitem__(f, "0" * 64)),
                 ("v4 tree, MIPS cut", False, "mips32--uclibc--stable", self.cut),
                 ("v4-time64 tree, MIPS missing", True, "mips32--uclibc--stable", lambda f: self.tarball(f).unlink()))
        for name, new_tree, folder, spoil in cases:
            with self.subTest(name):
                self.setUp()
                spoil(folder)
                r, _, _ = self.run_step(new_tree=new_tree)
                self.assertNotEqual(r.returncode, 0)
                self.assertIn("::error::", r.stdout)

    def test_downloads_are_retried(self):
        self.assertRegex(self.script, r"curl -fsSL --retry 3 ")


if __name__ == "__main__":
    unittest.main()
