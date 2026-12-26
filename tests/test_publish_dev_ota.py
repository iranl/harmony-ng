#!/usr/bin/env python3
"""scripts/dev_ota_plan.py and scripts/publish_dev_ota.py (development builds, docs/DEV_BUILDS.md).

The plan (data only, no network): the base comes from main and the newest release tag, never from
the tree; no build while main's VERSION is 3.x or main has no development key (the nightly ends
with a notice, a dispatch fails); a pull request must be open, target main and be at the commit
given; branch names become folder names (the rule of payload/source/ota_channel.h); trees without
the feature, without the Linux 6.18 system or with another ota_keys.h are refused.

The publisher (in a copy of the scripts whose ota_keys.h has the test development key): only the
allow-listed files are taken, the manifest is new (no key the build wrote), signed with the
development key and accepted by the signature check; the version must be inside the binaries;
versions only grow (a re-run of the same commit is allowed); a release key or a key not in main's
list is refused; retention keeps the nightly and the 10 newest pull request and branch builds,
drops closed pull requests and deleted branches; a branch folder taken by another branch is
refused; links in the artifact are refused.
"""

from __future__ import annotations

import hashlib
import io
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "scripts"))
import dev_ota_plan as plan  # noqa: E402

SHA = "a" * 40
SHA2 = "b" * 40
DEV_SEED = "".join("%02x" % i for i in range(33, 65))
REL_SEED = "".join("%02x" % i for i in range(1, 33))
DEV_KEY_LINE = (REPO_DIR / "tests" / "ota_test_dev_pubkey.txt").read_text().strip()
_ota_keys_txt = (REPO_DIR / "payload" / "source" / "ota_keys.h").read_text()
_dev_entry = "    { " + DEV_KEY_LINE.replace(",", ", ") + " }"
KEYS_NO_DEV = re.sub(
    r"#define OTA_DEV_PUBKEYS\b.*?(?=\n\s*\n|\n#endif)",
    "#define OTA_DEV_PUBKEYS",
    _ota_keys_txt,
    flags=re.S,
)
KEYS_WITH_DEV = (
    _ota_keys_txt.replace("#define OTA_DEV_PUBKEYS \\\n", f"#define OTA_DEV_PUBKEYS \\\n{_dev_entry}, \\\n")
    if "#define OTA_DEV_PUBKEYS \\\n" in _ota_keys_txt
    else _ota_keys_txt.replace("#define OTA_DEV_PUBKEYS\n", f"#define OTA_DEV_PUBKEYS \\\n{_dev_entry},\n")
)


def tree(files: dict[str, str]):
    return lambda path: files.get(path)


FEATURE_TREE = {"payload/source/ota_channel.h": "x", "build/ci_build_all.sh": "x", "build/build_kernel6.sh": "x",
                "payload/source/ota_keys.h": KEYS_WITH_DEV}


class Plan(unittest.TestCase):
    def run_plan(self, kind="pr", **kw):
        args = dict(main_version="4.0.0\n", tags=["v3.1.1", "v4.0.0"], main_keys_text=KEYS_WITH_DEV, run_number=58,
                    show=tree(FEATURE_TREE), sha=SHA, pr="317", pr_info={"state": "open", "base": {"ref": "main"},
                                                                         "title": "fix: thing\x07 <b>"},
                    head_sha=SHA)
        args.update(kw)
        return plan.plan(kind, **args)

    def test_pr(self):
        out = self.run_plan()
        self.assertEqual(out["version"], "4.0.0.58")
        self.assertEqual(out["channel"], "pr:317")
        self.assertEqual(out["folder"], "pr/317")
        self.assertNotIn("platform", out)  # the build names it, the publisher checks it
        self.assertEqual(out["title"], "fix: thing <b>")

    def test_base_from_main_and_tags_not_the_tree(self):
        self.assertEqual(plan.compute_base("4.0.0", ["v4.0.2", "v4.0.1", "v4.1.0-beta", "vX"]), "4.0.2")
        evil = dict(FEATURE_TREE, VERSION="4.9.9\n")
        self.assertEqual(self.run_plan(show=tree(evil))["version"], "4.0.0.58")

    def test_v3_main_refused(self):
        with self.assertRaises(plan.PlanSkip):
            self.run_plan("nightly", main_version="3.1.1\n")
        with self.assertRaises(plan.PlanError):
            self.run_plan("pr", main_version="3.1.1\n")

    def test_no_dev_key_refused(self):
        with self.assertRaises(plan.PlanSkip):
            self.run_plan("nightly", main_keys_text=KEYS_NO_DEV, show=tree(dict(FEATURE_TREE, **{"payload/source/ota_keys.h": KEYS_NO_DEV})))
        with self.assertRaises(plan.PlanError):
            self.run_plan("pr", main_keys_text=KEYS_NO_DEV)

    def test_pr_checks(self):
        with self.assertRaisesRegex(plan.PlanError, "not open"):
            self.run_plan(pr_info={"state": "closed", "base": {"ref": "main"}})
        with self.assertRaisesRegex(plan.PlanError, "main"):
            self.run_plan(pr_info={"state": "open", "base": {"ref": "ota4"}})
        with self.assertRaisesRegex(plan.PlanError, "one commit"):
            self.run_plan(head_sha=SHA2)
        with self.assertRaises(plan.PlanError):
            self.run_plan(sha="abc")
        with self.assertRaises(plan.PlanError):
            self.run_plan(pr="0317")

    def test_tree_checks(self):
        for missing, why in (("payload/source/ota_channel.h", "predates"), ("build/ci_build_all.sh", "predates"),
                             ("build/build_kernel6.sh", "6.18")):
            t = dict(FEATURE_TREE)
            del t[missing]
            with self.assertRaisesRegex(plan.PlanError, why):
                self.run_plan(show=tree(t))
        with self.assertRaisesRegex(plan.PlanError, "ota_keys.h"):
            self.run_plan(show=tree(dict(FEATURE_TREE, **{"payload/source/ota_keys.h": KEYS_WITH_DEV + "// x\n"})))

    def test_nightly(self):
        out = self.run_plan("nightly", pr="", pr_info=None)
        self.assertEqual((out["channel"], out["folder"]), ("nightly", "nightly"))
        with self.assertRaises(plan.PlanSkip):
            self.run_plan("nightly", published_nightly_sha=SHA)
        self.assertEqual(self.run_plan("nightly", published_nightly_sha=SHA, force=True)["version"], "4.0.0.58")

    def test_skip_with_sweep_only_for_an_unchanged_nightly(self):
        """The nightly skipped because main did not move: the workflow still sweeps; skipped
        because main is 3.x or has no development key: nothing to sweep"""
        with self.assertRaises(plan.PlanSkip) as e:
            self.run_plan("nightly", pr="", pr_info=None, published_nightly_sha=SHA)
        self.assertTrue(e.exception.sweep)
        with self.assertRaises(plan.PlanSkip) as e:
            self.run_plan("nightly", main_version="3.1.1\n")
        self.assertFalse(e.exception.sweep)
        with self.assertRaises(plan.PlanSkip) as e:
            self.run_plan("nightly", main_keys_text=KEYS_NO_DEV, show=tree(dict(FEATURE_TREE, **{"payload/source/ota_keys.h": KEYS_NO_DEV})))
        self.assertFalse(e.exception.sweep)

    def test_nightly_is_mains_head_only(self):
        """A commit left in the form while the kind is nightly (an old commit of main, a branch)
        is refused: it would be published to every nightly Hub as the nightly of main"""
        with self.assertRaises(plan.PlanError) as e:
            self.run_plan("nightly", pr="", pr_info=None, sha=SHA2, head_sha=SHA)
        self.assertIn("main's head", str(e.exception))
        with self.assertRaises(plan.PlanError):
            self.run_plan("nightly", pr="", pr_info=None, sha=SHA, head_sha="")
        self.assertEqual(self.run_plan("nightly", pr="", pr_info=None, sha=SHA, head_sha=SHA)["sha"], SHA)

    def test_branch(self):
        out = self.run_plan("branch", branch="feat/dev-ota", pr="")
        self.assertEqual((out["channel"], out["folder"], out["branch"]), ("branch:feat-dev-ota", "branch/feat-dev-ota", "feat/dev-ota"))
        for bad in ("../x", "-x", "a..b", "x" * 65, "féat", "refs/heads/x"):
            with self.assertRaises(plan.PlanError, msg=bad):
                self.run_plan("branch", branch=bad)
        with self.assertRaisesRegex(plan.PlanError, "not at"):
            self.run_plan("branch", branch="x", head_sha="")

    def test_folder_rule_matches_c(self):
        """The same names pass the C rule (ota_channel.h) and the Python rule"""
        src = REPO_DIR / "payload" / "source"
        with tempfile.TemporaryDirectory() as d:
            c = pathlib.Path(d) / "t.c"
            c.write_text('#include <stdio.h>\n#include "ota_channel.h"\nint main(int c, char **v) { for (int i = 1; i < c; i++) '
                         'printf("%d", ota_branch_folder_ok(v[i])); return 0; }\n')
            exe = pathlib.Path(d) / "t"
            subprocess.run(["gcc", f"-I{src}", "-o", str(exe), str(c)], check=True)
            names = ["fix-x", "v3.1.x", "a", "A_b-c.d", "-x", ".x", "a..b", "x" * 64, "x" * 65, "f/x", "a b", ""]
            got = subprocess.run([str(exe), *names], capture_output=True, text=True).stdout
            want = "".join("1" if (plan.BRANCH_FOLDER_RE.match(n) and ".." not in n) else "0" for n in names)
            self.assertEqual(got, want)

    def test_dev_pubkeys_parser(self):
        self.assertEqual(len(plan.dev_pubkeys(KEYS_WITH_DEV)), len(plan.dev_pubkeys(_ota_keys_txt)) + 1)
        self.assertEqual(plan.dev_pubkeys(KEYS_NO_DEV), [])


def tgz(members: dict[str, bytes]) -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as t:
        for name, data in members.items():
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mode = 0o755
            t.addfile(info, io.BytesIO(data))
    return buf.getvalue()


class Publish(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        root = pathlib.Path(cls.tmp.name) / "repo"
        (root / "scripts").mkdir(parents=True)
        (root / "payload" / "source").mkdir(parents=True)
        (root / "tools").mkdir()
        for f in ("publish_dev_ota.py", "dev_ota_plan.py"):
            shutil.copy(REPO_DIR / "scripts" / f, root / "scripts" / f)
        for f in ("tweetnacl.c", "tweetnacl.h"):
            shutil.copy(REPO_DIR / "payload" / "source" / f, root / "payload" / "source" / f)
        shutil.copy(REPO_DIR / "tools" / "ota_sign.c", root / "tools" / "ota_sign.c")
        # the test release key in the release list too: a release key must be refused as the dev key
        rel_line = (REPO_DIR / "tests" / "ota_test_pubkey.txt").read_text().strip()
        (root / "payload" / "source" / "ota_keys.h").write_text(KEYS_WITH_DEV.replace(
            "#define OTA_RELEASE_PUBKEYS \\\n", "#define OTA_RELEASE_PUBKEYS \\\n    { " + rel_line + " }, \\\n"))
        cls.root = root
        # the signature check of the firmware, with the test keys
        cls.verify = pathlib.Path(cls.tmp.name) / "verify"
        src = REPO_DIR / "payload" / "source"
        prog = pathlib.Path(cls.tmp.name) / "verify.c"
        prog.write_text('#include <stdio.h>\n#include <stdlib.h>\n#include "ota_verify.h"\n'
                        'int main(int c, char **v) { ota_channel_t ch; ota_channel_parse(v[3], &ch); char err[160]; int k = 0;\n'
                        '  char *m = ota_load_signed_manifest_class(v[1], v[2], &ch, &k, err, sizeof(err));\n'
                        '  if (!m) { printf("refused: %s\\n", err); return 1; } printf("%d\\n", k); return 0; }\n')
        subprocess.run(["gcc", "-O2", f"-I{src}", f"-DOTA_EXTRA_DEV_PUBKEY={DEV_KEY_LINE}", "-o", str(cls.verify), str(prog),
                        str(src / "ota_verify.c"), str(src / "tweetnacl.c"), str(src / "sha256.c"), str(src / "cJSON.c"), "-lm"],
                       check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.d = pathlib.Path(tempfile.mkdtemp(prefix="pubdev_"))
        self.current = self.d / "current"
        self.current.mkdir()

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def artifact(self, version: str, name="art", daemon_version=None, extra=None) -> pathlib.Path:
        a = self.d / name
        shutil.rmtree(a, ignore_errors=True)
        dv = daemon_version or version
        (a / "bin" / "arm").mkdir(parents=True)
        (a / "kernel6").mkdir()
        (a / "hub_ota.tar.gz").write_bytes(tgz({"VERSION": (version + "\n").encode(),
                                                "bin/hub_daemon": b"\x7fELF...\x00" + dv.encode() + b"\x00rest"}))
        (a / "bin/arm/remote_ui.ota.gz").write_bytes(tgz({"remote_ui": b"ARM\x00" + dv.encode() + b"\x00", "init.sh": b"#!/bin/sh\n"}))
        (a / "kernel6/harmony-hub-flash.uImage").write_bytes(b"K" * 1000)
        (a / "kernel6/harmony-hub-rootfs.sqfs").write_bytes(b"R" * 1000)
        (a / "manifest.json").write_text('{"version": "9.9.9", "evil": true}')
        (a / "scripts").mkdir()
        (a / "scripts" / "publish_dev_ota.py").write_text("raise SystemExit('artifact code ran')\n")
        for k, v in (extra or {}).items():
            (a / k).parent.mkdir(parents=True, exist_ok=True)
            (a / k).write_bytes(v)
        return a

    def publish(self, version="4.0.0.58", kind="pr", pr="317", branch="", run=None, sha=SHA, art=None, key=DEV_SEED,
                open_prs=None, branches=None, title="t", out=None, check=True):
        folder = {"pr": f"pr/{pr}", "nightly": "nightly", "branch": f"branch/{branch.replace('/', '-')}"}[kind]
        channel = {"pr": f"pr:{pr}", "nightly": "nightly", "branch": f"branch:{branch.replace('/', '-')}"}[kind]
        out = out or (self.d / "out")
        cmd = [sys.executable, str(self.root / "scripts" / "publish_dev_ota.py"), "--artifact", str(art or self.artifact(version)),
               "--version", version, "--kind", kind, "--channel", channel, "--folder", folder, "--pr", pr if kind == "pr" else "",
               "--branch", branch, "--sha", sha, "--run", str(run or version.split(".")[-1]), "--title", title,
               "--current", str(self.current), "--output", str(out), "--built-at", "1796000000"]
        if open_prs is not None:
            (self.d / "prs.json").write_text(json.dumps(open_prs))
            cmd += ["--open-prs", str(self.d / "prs.json")]
        if branches is not None:
            (self.d / "branches.json").write_text(json.dumps(branches))
            cmd += ["--branches", str(self.d / "branches.json")]
        gh_out = self.d / "github_output"
        gh_out.write_text("")
        r = subprocess.run(cmd, capture_output=True, text=True, cwd=self.d,
                           env=dict(os.environ, OTA_DEV_SIGNING_KEY=key, GITHUB_OUTPUT=str(gh_out)))
        self.outputs = gh_out.read_text()
        if check:
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return r

    def advance(self):
        """the output becomes the published tree"""
        shutil.rmtree(self.current)
        shutil.move(str(self.d / "out"), str(self.current))
        for a in self.d.glob("art*"):
            shutil.rmtree(a)

    def test_the_usb_stick_kernel_is_published(self):
        art = self.artifact("4.0.0.58", extra={"kernel6/harmony-hub-usb.uImage": b"U" * 1000})
        self.publish(art=art)
        f = self.d / "out" / "pr" / "317"
        self.assertTrue((f / "kernel6/harmony-hub-usb.uImage").is_file())
        self.assertIn("kernel6/harmony-hub-usb.uImage", json.loads((f / "manifest.json").read_text())["files"])

    def test_publish_pr(self):
        r = self.publish()
        f = self.d / "out" / "pr" / "317"
        names = sorted(p.relative_to(f).as_posix() for p in f.rglob("*") if p.is_file())
        self.assertEqual(names, ["VERSION", "bin/arm/remote_ui.ota.gz", "build.json", "hub_ota.tar.gz",
                                 "kernel6/harmony-hub-flash.uImage", "kernel6/harmony-hub-rootfs.sqfs", "manifest.json",
                                 "manifest.json.sig", "release.json"], r.stdout)
        m = json.loads((f / "manifest.json").read_text())
        self.assertEqual(set(m), {"version", "ota_installable", "platform", "dev", "files"})
        self.assertEqual(m["version"], "4.0.0.58")
        self.assertEqual(m["platform"], "v4")
        self.assertEqual(m["dev"]["channel"], "pr:317")
        self.assertEqual(set(m["files"]), set(["hub_ota.tar.gz", "bin/arm/remote_ui.ota.gz", "kernel6/harmony-hub-flash.uImage",
                                               "kernel6/harmony-hub-rootfs.sqfs"]))
        self.assertNotIn("artifact code ran", r.stdout + r.stderr)
        v = subprocess.run([str(self.verify), str(f / "manifest.json"), str(f / "manifest.json.sig"), "pr:317"],
                           capture_output=True, text=True)
        self.assertEqual(v.stdout.strip(), "2", v.stdout)  # OTA_CLASS_DEV
        v = subprocess.run([str(self.verify), str(f / "manifest.json"), str(f / "manifest.json.sig"), "stable"],
                           capture_output=True, text=True)
        self.assertNotEqual(v.returncode, 0)
        idx = json.loads((self.d / "out" / "index.json").read_text())
        self.assertEqual([b["channel"] for b in idx["builds"]], ["pr:317"])
        self.assertEqual(idx["builds"][0]["title"], "t")

    def test_kernel_module_packages(self):
        # docs/KERNEL_PACKAGES.md: the two packages of the 6.18 system, in the signed manifest
        art = self.artifact("4.0.0.58", extra={"kernel6/pkg/usb-wifi.tar.gz": b"W" * 500,
                                               "kernel6/pkg/usb-storage.tar.gz": b"S" * 700,
                                               "kernel6/kbuild-id": b"5d939b7ffad8d448\n"})
        self.publish(art=art)
        m = json.loads((self.d / "out" / "pr" / "317" / "manifest.json").read_text())
        self.assertEqual(m["files"]["kernel6/pkg/usb-wifi.tar.gz"]["size"], 500)
        self.assertEqual(m["files"]["kernel6/pkg/usb-storage.tar.gz"]["size"], 700)
        self.assertEqual(m["files"]["kernel6/kbuild-id"]["size"], 17)

    def test_platform_from_the_build(self):
        # a uClibc-ng 1.0.59 build names v4-time64: every 32-bit time Hub refuses its manifest
        self.publish(art=self.artifact("4.0.0.58", extra={"platform": b"v4-time64\n"}))
        m = json.loads((self.d / "out" / "pr" / "317" / "manifest.json").read_text())
        self.assertEqual(m["platform"], "v4-time64")
        self.assertNotIn("platform", m["files"])
        self.assertFalse((self.d / "out" / "pr" / "317" / "platform").exists())
        # the index entry and build.json name it too: a Hub lists only the builds of its platform
        idx = json.loads((self.d / "out" / "index.json").read_text())
        self.assertEqual([b["platform"] for b in idx["builds"]], ["v4-time64"])
        self.assertEqual(set(idx), {"builds"})  # no top-level platform: each entry names its own
        b = json.loads((self.d / "out" / "pr" / "317" / "build.json").read_text())
        self.assertEqual(b["platform"], "v4-time64")
        # the comment job gets it (a value from the list only) for the tester steps
        self.assertEqual(self.outputs, "platform=v4-time64\n")

    def test_build_without_a_platform_file_is_v4(self):
        self.publish(art=self.artifact("4.0.0.58"))
        m = json.loads((self.d / "out" / "pr" / "317" / "manifest.json").read_text())
        self.assertEqual(m["platform"], "v4")
        self.assertEqual(self.outputs, "platform=v4\n")

    def test_platform_line_endings_accepted(self):
        for i, raw in enumerate((b"v4-time64", b"v4-time64\r\n", b"  v4\n\n")):
            with self.subTest(raw=raw):
                out = self.d / f"out{i}"
                self.publish(art=self.artifact("4.0.0.58", name=f"art{i}", extra={"platform": raw}), out=out)
                m = json.loads((out / "pr" / "317" / "manifest.json").read_text())
                self.assertEqual(m["platform"], raw.strip().decode())

    def test_unknown_platform_refused(self):
        # the whole file must be a name from the list: nothing padded past a cut, nothing empty
        bad = (b"v5\n", b"", b"  \n", b"v4" + b" " * 30 + b"x", b"v4-time64" + b" " * 23 + b"junk",
               b"V4", b"v4\x00", b"\xef\xbb\xbfv4", b"v4\nv4-time64\n", b"v4" * 600000)
        for i, raw in enumerate(bad):
            with self.subTest(raw=raw[:40]):
                r = self.publish(art=self.artifact("4.0.0.58", name=f"art{i}", extra={"platform": raw}),
                                 out=self.d / f"out{i}", check=False)
                self.assertNotEqual(r.returncode, 0)
                self.assertIn("unknown platform", r.stdout)
                self.assertEqual(self.outputs, "")
                # the refusal quotes the start of the file and its length, never all of it
                self.assertLess(len(r.stdout) + len(r.stderr), 2000)
                self.assertIn(f"({len(raw.decode('ascii', 'replace').strip())} characters)", r.stdout)

    def test_shared_remote_image(self):
        """the shared-library remote image of a v4-time64 build is published with its hashes, and
        checked for the version like the static one"""
        def shared(v):
            return tgz({"remote_ui": b"ARM\x00" + v.encode() + b"\x00", "init.sh": b"#!/bin/sh\n"})
        self.publish(art=self.artifact("4.0.0.58", extra={"platform": b"v4-time64\n",
                                                          "bin/arm/remote_ui-shared.ota.gz": shared("4.0.0.58")}))
        f = self.d / "out" / "pr" / "317"
        m = json.loads((f / "manifest.json").read_text())
        img = f / "bin" / "arm" / "remote_ui-shared.ota.gz"
        self.assertTrue(img.is_file())
        self.assertEqual(m["files"]["bin/arm/remote_ui-shared.ota.gz"]["sha256"], hashlib.sha256(img.read_bytes()).hexdigest())
        r = self.publish(art=self.artifact("4.0.0.58", name="art2", extra={"platform": b"v4-time64\n",
                         "bin/arm/remote_ui-shared.ota.gz": shared("4.0.0")}), out=self.d / "out2", check=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("remote_ui-shared.ota.gz does not carry", r.stdout)

    def test_version_must_reach_the_binaries(self):
        r = self.publish(art=self.artifact("4.0.0.58", daemon_version="4.0.0"), check=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("did not reach the binaries", r.stdout)
        r = self.publish(art=self.artifact("4.0.0.58", daemon_version="4.0.0.580"), check=False)
        self.assertNotEqual(r.returncode, 0, "4.0.0.580 is not 4.0.0.58")

    def test_versions_only_grow(self):
        self.publish(version="4.0.0.58")
        self.advance()
        r = self.publish(version="4.0.0.57", check=False)
        self.assertIn("not newer", r.stdout)
        r = self.publish(version="4.0.0.58", sha=SHA2, check=False)
        self.assertIn("another commit", r.stdout)
        r = self.publish(version="4.0.0.58")
        self.assertIn("re-run", r.stdout)

    def test_runs_of_two_channels_publish_in_either_order(self):
        # runs 57 (pr 317) and 58 (pr 318) dispatched together: 58 published first
        self.publish(version="4.0.0.58", pr="318")
        self.advance()
        self.publish(version="4.0.0.57", pr="317")
        self.advance()
        self.assertEqual(sorted(b["version"] for b in json.loads((self.current / "index.json").read_text())["builds"]),
                         ["4.0.0.57", "4.0.0.58"])

    def test_keys(self):
        r = self.publish(key=REL_SEED, check=False)
        self.assertIn("release key", r.stdout)
        r = self.publish(key="ab" * 32, check=False)
        self.assertIn("not in main's OTA_DEV_PUBKEYS", r.stdout)
        r = self.publish(key="", check=False)
        self.assertIn("not set", r.stdout)

    def test_artifact_links_refused(self):
        a = self.artifact("4.0.0.58")
        (a / "hub_ota.tar.gz").unlink()
        (a / "hub_ota.tar.gz").symlink_to("/etc/passwd")
        r = self.publish(art=a, check=False)
        self.assertIn("not a regular file", r.stdout)

    def test_retention(self):
        run = 60
        for n in range(1, 13):
            self.publish(version=f"4.0.0.{run}", pr=str(n), run=run, open_prs=list(range(1, 14)))
            self.advance()
            run += 1
        self.publish(version=f"4.0.0.{run}", kind="nightly", run=run)
        self.advance()
        idx = json.loads((self.current / "index.json").read_text())["builds"]
        prs = [b["pr"] for b in idx if b["kind"] == "pr"]
        self.assertEqual(len(prs), 10)
        self.assertEqual(sorted(prs), list(range(3, 13)))
        self.assertEqual(idx[0]["kind"], "nightly")
        self.assertFalse((self.current / "pr" / "1").exists())
        # a closed pull request and a deleted branch go
        self.publish(version="4.0.0.80", kind="branch", branch="feat/x", run=80, open_prs=list(range(1, 14)))
        self.advance()
        self.publish(version="4.0.0.81", pr="13", run=81, open_prs=[13, 12], branches=["main"])
        self.advance()
        idx = json.loads((self.current / "index.json").read_text())["builds"]
        self.assertEqual(sorted(b["channel"] for b in idx), ["nightly", "pr:12", "pr:13"])
        self.assertFalse((self.current / "branch").exists())

    def sweep(self, open_prs=None, branches=None):
        cmd = [sys.executable, str(self.root / "scripts" / "publish_dev_ota.py"), "--sweep-only",
               "--current", str(self.current), "--output", str(self.d / "out")]
        if open_prs is not None:
            (self.d / "prs.json").write_text(json.dumps(open_prs))
            cmd += ["--open-prs", str(self.d / "prs.json")]
        if branches is not None:
            (self.d / "branches.json").write_text(json.dumps(branches))
            cmd += ["--branches", str(self.d / "branches.json")]
        shutil.rmtree(self.d / "out", ignore_errors=True)
        return subprocess.run(cmd, capture_output=True, text=True, env={k: v for k, v in os.environ.items()
                                                                         if k != "OTA_DEV_SIGNING_KEY"}, cwd=self.d)

    def test_sweep_only(self):
        """A skipped nightly: the builds of closed pull requests and deleted branches go without a
        new build and without the signing key; nothing is written when nothing goes"""
        self.publish(version="4.0.0.58", pr="317", run=58, open_prs=[317, 318])
        self.advance()
        self.publish(version="4.0.0.59", pr="318", run=59, open_prs=[317, 318])
        self.advance()
        self.publish(version="4.0.0.60", kind="branch", branch="feat/x", run=60, open_prs=[317, 318])
        self.advance()
        self.publish(version="4.0.0.61", kind="nightly", run=61)
        self.advance()
        r = self.sweep(open_prs=[317, 318], branches=["main", "feat/x"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("Nothing to remove", r.stdout)
        self.assertFalse((self.d / "out").exists(), "nothing written when nothing goes")
        r = self.sweep(open_prs=[318], branches=["main"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        out = self.d / "out"
        idx = json.loads((out / "index.json").read_text())["builds"]
        self.assertEqual([b["channel"] for b in idx], ["nightly", "pr:318"])
        self.assertFalse((out / "pr" / "317").exists())
        self.assertFalse((out / "branch").exists())
        self.assertTrue((out / "pr" / "318" / "manifest.json.sig").exists())
        self.assertTrue((out / "nightly" / "manifest.json").exists())
        # fail closed: a failed branch listing, or a listing missing, removes nothing
        r = self.sweep(open_prs=[], branches=[])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("has no main", r.stdout)
        r = self.sweep(open_prs=[318])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("needs both listings", r.stdout)

    def test_failed_listings_fail_closed(self):
        self.publish(version="4.0.0.58", pr="317", open_prs=[317])
        self.advance()
        r = self.publish(version="4.0.0.59", kind="nightly", run=59, branches=[], check=False)
        self.assertIn("has no main", r.stdout)
        r = self.publish(version="4.0.0.59", pr="318", run=59, open_prs=[], check=False)
        self.assertIn("not in the list of open pull requests", r.stdout)
        (self.d / "bad.json").write_text("{}")
        r = self.publish(version="4.0.0.59", kind="nightly", run=59, check=False, out=None)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertTrue((self.d / "out" / "pr" / "317").exists(), "no listing given: nothing removed")

    def test_branch_folder_collision(self):
        self.publish(version="4.0.0.58", kind="branch", branch="feat/x")
        self.advance()
        r = self.publish(version="4.0.0.59", kind="branch", branch="feat-x", check=False)
        self.assertIn("same folder name", r.stdout)

    def test_mismatched_values_refused(self):
        cmd = [sys.executable, str(self.root / "scripts" / "publish_dev_ota.py"), "--artifact", str(self.artifact("4.0.0.58")),
               "--version", "4.0.0.58", "--kind", "pr", "--channel", "pr:318", "--folder", "pr/317", "--pr", "317",
               "--sha", SHA, "--run", "58", "--current", str(self.current), "--output", str(self.d / "out")]
        r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, OTA_DEV_SIGNING_KEY=DEV_SEED))
        self.assertIn("do not agree", r.stdout)
        cmd[cmd.index("--folder") + 1] = "../ota4"
        cmd[cmd.index("--channel") + 1] = "pr:317"
        r = subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, OTA_DEV_SIGNING_KEY=DEV_SEED))
        self.assertIn("not a build folder", r.stdout)


if __name__ == "__main__":
    unittest.main()
