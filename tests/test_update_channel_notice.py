#!/usr/bin/env python3
"""Releases that Hubs show but do not install online, and the beta update channel.

payload/scripts/update.sh do_check runs alone in a harness (download_retry serves files from a
temporary "branch" directory, /data moves into a temporary root): another major version and a
release whose release.json says ota_installable false are reported as available but not
installable, with the release page; the beta channel file switches the source to branch
ota-beta, also when the web UI passes the stable URL. scripts/publish_ota.py writes release.json
and promotes a pre-release's staging to the stable channel with the signed manifest unchanged.
"""

from __future__ import annotations

import contextlib
import hashlib
import io
import json
import os
import pathlib
import re
import subprocess
import sys
import tarfile
import unittest.mock
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "update.sh"
sys.path.insert(0, str(REPO_DIR / "scripts"))
import publish_ota  # noqa: E402

# the Linux 6.18 (v4) tree: the stable branch is ota4 (the v3 releases stay on ota)
STABLE = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4"
V3_STABLE = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota"
BETA = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-beta"


def function_text(text: str, name: str) -> str:
    m = re.search(rf"^{name}\(\) \{{\n.*?^\}}\n", text, re.S | re.M)
    assert m, name
    return m.group(0)


class UpdateCheck(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        r = self.root = pathlib.Path(self.tmp.name)
        (r / "data/harmony").mkdir(parents=True)
        (r / "data/harmony/VERSION").write_text("3.4.0\n")
        (r / "data/harmony/bin").mkdir()
        self.serve = {STABLE: r / "ota", BETA: r / "ota-beta"}
        for d in self.serve.values():
            (d / "v2").mkdir(parents=True)

    def tearDown(self):
        self.tmp.cleanup()

    def publish(self, branch: str, version: str, installable: bool | None = None,
                notice_version: str | None = None, url: str | None = None):
        d = self.serve[branch]
        (d / "v2" / "VERSION").write_text(version + "\n")
        if installable is not None:
            v = notice_version or version
            (d / "v2" / "release.json").write_text(json.dumps({
                "version": v, "ota_installable": installable,
                "release_url": url or f"https://github.com/Harmony-NG/harmony-ng/releases/tag/v{v}"}))

    def run_sh(self, repo_arg: str, cmd: str, tail: str, real_fetch: bool = False) -> str:
        """real_fetch: the script's own download_retry (attempts, waits) over a fake wget that logs
        each request to <root>/requests, fails once for the URL named in <root>/fail_once, and a
        sleep that logs to <root>/sleeps. Otherwise download_retry serves a file in one call."""
        r = self.root
        text = SCRIPT.read_text()
        head = text[text.index('OTA_STABLE="'):text.index("TIMESTAMP=")]
        names = ("get_local_version", "is_version_newer", "version_fields", "offer_rule", "source_version",
                 "pick_official_branch", "write_if_changed", "do_check")
        if real_fetch:
            names = ("fetch_usable", "download_retry") + names
        funcs = "".join(function_text(text, n) for n in names)
        body = re.sub(r"(?<![\w/.-])/data/", lambda m: f"{r}{m.group(0)}", head + funcs)
        if real_fetch:
            serve_cases = "\n".join(f'    {url}/*) _s="{path}/${{_u#{url}/}}" ;;' for url, path in self.serve.items())
            fetch = f"""
USE_FETCH=0
WGET=fake_wget
fake_wget() {{
  _o=""; _u=""
  while [ $# -gt 0 ]; do
    case "$1" in
      -O) _o="$2"; shift 2 ;;
      -T|--header) shift 2 ;;
      -*) shift ;;
      *) _u="$1"; shift ;;
    esac
  done
  _u="${{_u%%\\?*}}"
  echo "$_u" >> "{r}/requests"
  case "$_u" in
{serve_cases}
    *) return 1 ;;
  esac
  if [ -f "{r}/fail_once" ] && [ "$(cat "{r}/fail_once")" = "$_u" ]; then
    rm -f "{r}/fail_once"
    return 1
  fi
  [ -f "$_s" ] && cp "$_s" "$_o"
}}
sleep() {{ echo "$1" >> "{r}/sleeps"; }}
"""
        else:
            serve_cases = "\n".join(f'    {url}/*) src="{path}/${{1#{url}/}}" ;;' for url, path in self.serve.items())
            fetch = f"""
download_retry() {{
  case "$1" in
{serve_cases}
    *) return 1 ;;
  esac
  src="${{src%%\\?*}}"
  [ -f "$src" ] && cp "$src" "$2"
}}
"""
        harness = f"""
CMD={cmd}
REPO_ARG='{repo_arg}'
{fetch}
{body}
pick_official_branch
{tail}
"""
        out = subprocess.run(["sh", "-c", harness], capture_output=True, text=True, timeout=60)
        self.assertEqual(out.stderr, "")
        return out.stdout

    def check(self, repo_arg: str = "") -> dict:
        stdout = self.run_sh(repo_arg, "check", "do_check")
        line = [ln for ln in stdout.splitlines() if ln.startswith("{")]
        self.assertTrue(line, stdout)
        return json.loads(line[-1])

    def fetch_log(self, name: str) -> list[str]:
        f = self.root / name
        lines = f.read_text().splitlines() if f.exists() else []
        f.unlink(missing_ok=True)
        return lines

    def test_no_wait_after_the_last_attempt(self):
        # three attempts that fail: two waits between them, none after the last
        out = self.run_sh("", "check", f'download_retry "{STABLE}/nothing" "{self.root}/x" 8 3; echo "rc=$?"',
                          real_fetch=True)
        self.assertIn("rc=1", out)
        self.assertEqual((len(self.fetch_log("requests")), len(self.fetch_log("sleeps"))), (3, 2))
        # one attempt: no wait at all
        self.run_sh("", "check", f'download_retry "{STABLE}/nothing" "{self.root}/x" 8 1', real_fetch=True)
        self.assertEqual((len(self.fetch_log("requests")), len(self.fetch_log("sleeps"))), (1, 0))
        # the second attempt gets the file: one wait
        self.publish(STABLE, "3.5.0")
        (self.root / "fail_once").write_text(f"{STABLE}/v2/VERSION\n")
        out = self.run_sh("", "check", f'download_retry "{STABLE}/v2/VERSION" "{self.root}/x" 8 3; echo "rc=$?"',
                          real_fetch=True)
        self.assertIn("rc=0", out)
        self.assertEqual((len(self.fetch_log("requests")), len(self.fetch_log("sleeps"))), (2, 1))

    def test_same_major_installs_online(self):
        self.publish(STABLE, "3.5.0")
        st = self.check()
        self.assertTrue(st["update_available"])
        self.assertTrue(st["ota_installable"])
        self.assertEqual(st["channel"], "stable")

    def test_new_major_is_bundle_only(self):
        self.publish(STABLE, "4.0.0")
        st = self.check()
        self.assertTrue(st["ok"])
        self.assertTrue(st["update_available"])
        self.assertFalse(st["ota_installable"])
        self.assertEqual(st["release_url"], "https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.0.0")
        conf = (self.root / "data/harmony/update_state.conf").read_text()
        self.assertIn("ota_installable=0", conf)

    def test_release_notice_makes_it_bundle_only(self):
        self.publish(STABLE, "3.5.0", installable=False)
        st = self.check()
        self.assertTrue(st["update_available"])
        self.assertFalse(st["ota_installable"])

    def test_beta_channel_reads_branch_ota_beta(self):
        self.publish(STABLE, "3.5.0")
        self.publish(BETA, "3.6.0")
        (self.root / "data/harmony/update_channel").write_text("beta\n")
        self.assertEqual(self.check()["remote_version"], "3.6.0")
        # the web UI passes the stable URL by default
        st = self.check(repo_arg=STABLE + "/bin/mips/")
        self.assertEqual(st["remote_version"], "3.6.0")
        self.assertEqual(st["channel"], "beta")
        # a source kept from v3 (ota) means ota4, and on the beta channel ota-beta
        self.assertEqual(self.check(repo_arg=V3_STABLE)["remote_version"], "3.6.0")

    def test_release_notice_of_another_version_or_url_is_ignored(self):
        self.publish(STABLE, "3.5.0", installable=False, notice_version="9.9.9")
        self.assertTrue(self.check()["ota_installable"])
        self.publish(STABLE, "3.5.0", installable=False, url="https://example.org/bundle.zip")
        st = self.check()
        self.assertFalse(st["ota_installable"])
        self.assertEqual(st["release_url"], "https://github.com/Harmony-NG/harmony-ng/releases/tag/v3.5.0")

    def test_version_v4_pointer_is_next_major(self):
        self.publish(STABLE, "3.4.0")
        (self.serve[STABLE] / "VERSION_V4").write_text("4.0.0\n")
        st = self.check()
        self.assertFalse(st["update_available"])
        self.assertEqual(st["next_major_version"], "4.0.0")
        self.assertIn("next_major=4.0.0", (self.root / "data/harmony/update_state.conf").read_text())
        # also on beta (the pointer is on ota only)
        (self.root / "data/harmony/update_channel").write_text("beta\n")
        self.publish(BETA, "3.5.0")
        self.assertEqual(self.check()["next_major_version"], "4.0.0")
        (self.serve[STABLE] / "VERSION_V4").write_text("<html>\n")
        self.assertEqual(self.check()["next_major_version"], "")

    def test_beta_follows_the_newer_branch(self):
        (self.root / "data/harmony/update_channel").write_text("beta\n")
        # no ota-beta yet: the stable branch, not the GitHub release list
        self.publish(STABLE, "3.5.0")
        st = self.check()
        self.assertEqual((st["remote_version"], st["channel"]), ("3.5.0", "beta"))
        self.assertIn(f"source={STABLE}", (self.root / "data/harmony/update_state.conf").read_text())
        # a full release newer than the last pre-release
        self.publish(BETA, "3.5.0")
        self.publish(STABLE, "3.5.1")
        self.assertEqual(self.check()["remote_version"], "3.5.1")
        # ota-beta with a v4 pre-release: never followed by a v3 Hub
        self.publish(BETA, "4.0.0")
        st = self.check()
        self.assertEqual((st["remote_version"], st["ota_installable"]), ("3.5.1", True))

    def test_remote_image_from_the_branch_of_the_own_version(self):
        self.publish(STABLE, "3.4.0")
        self.publish(BETA, "3.5.0")
        (self.root / "data/harmony/update_channel").write_text("beta\n")
        self.assertEqual(self.run_sh("", "fetch-remote-ota", 'echo "$REPO"').strip(), STABLE)
        self.publish(STABLE, "3.3.0")
        (self.root / "data/harmony/VERSION").write_text("3.5.0\n")
        (self.root / "data/harmony/update_channel").unlink()
        self.assertEqual(self.run_sh(STABLE, "fetch-remote-ota", 'echo "$REPO"').strip(), BETA)

    def test_quick_read_takes_the_v4_layout(self):
        # a v4 branch has a plain VERSION and no v2/ (scripts/publish_ota.py from 4.0.0 on)
        (self.root / "data/harmony/VERSION").write_text("4.0.0\n")
        (self.root / "data/harmony/update_channel").write_text("beta\n")
        self.publish(STABLE, "3.9.0")
        (self.serve[BETA] / "v2").rmdir()
        (self.serve[BETA] / "VERSION").write_text("4.1.0\n")
        st = self.check()
        self.assertEqual((st["remote_version"], st["update_available"]), ("4.1.0", True))
        self.assertIn(f"source={BETA}", (self.root / "data/harmony/update_state.conf").read_text())
        # the remote image of the own version, found on the other branch in that layout
        (self.root / "data/harmony/VERSION").write_text("4.1.0\n")
        (self.root / "data/harmony/update_channel").unlink()
        self.assertEqual(self.run_sh(STABLE, "fetch-remote-ota", 'echo "$REPO"').strip(), BETA)

    def test_one_failed_read_keeps_the_beta_branch(self):
        (self.root / "data/harmony/update_channel").write_text("beta\n")
        self.publish(STABLE, "3.5.0")
        self.publish(BETA, "3.6.0")
        # a v3 branch also has the plain VERSION of the 1.x Hubs: the second try must be v2/VERSION
        (self.serve[BETA] / "VERSION").write_text("1.14.0\n")
        for cmd, tail in (("check", "do_check"), ("apply", 'echo "$REPO|$PICKED_VER"')):
            (self.root / "fail_once").write_text(f"{BETA}/v2/VERSION\n")
            out = self.run_sh("", cmd, tail, real_fetch=True)
            if cmd == "check":
                self.assertEqual(json.loads(out.splitlines()[-1])["remote_version"], "3.6.0", out)
                self.assertIn(f"source={BETA}", (self.root / "data/harmony/update_state.conf").read_text())
            else:
                self.assertEqual(out.strip(), f"{BETA}|3.6.0")
        self.fetch_log("requests")
        self.fetch_log("sleeps")
        # cost on beta without ota-beta: v2/VERSION twice and the plain VERSION once, one wait
        for f in list((self.serve[BETA]).rglob("*")):
            if f.is_file():
                f.unlink()
        self.run_sh("", "apply", 'echo "$REPO"', real_fetch=True)
        beta_reqs = [u for u in self.fetch_log("requests") if u.startswith(BETA + "/")]
        self.assertEqual(beta_reqs, [f"{BETA}/v2/VERSION"] * 2 + [f"{BETA}/VERSION"])
        self.assertEqual(len(self.fetch_log("sleeps")), 1)
        # fetch-remote-ota: the followed branch gets the second try, the other one is only compared
        self.publish(STABLE, "3.4.0")
        self.assertEqual(self.run_sh("", "fetch-remote-ota", 'echo "$REPO"', real_fetch=True).strip(), STABLE)
        beta_reqs = [u for u in self.fetch_log("requests") if u.startswith(BETA + "/")]
        self.assertEqual(beta_reqs, [f"{BETA}/v2/VERSION"] * 2 + [f"{BETA}/VERSION"])
        self.assertEqual(len(self.fetch_log("sleeps")), 1)
        stable_reqs = [u for u in self.fetch_log("requests") if u.startswith(STABLE + "/")]
        self.assertEqual(stable_reqs, [])  # fetch_log was emptied above; STABLE answered at once
        # one failed read of the followed branch, both holding the own version: it stays there
        self.publish(BETA, "3.4.0")
        (self.root / "fail_once").write_text(f"{BETA}/v2/VERSION\n")
        self.assertEqual(self.run_sh("", "fetch-remote-ota", 'echo "$REPO"', real_fetch=True).strip(), BETA)

    def test_stable_channel_never_sees_beta(self):
        self.publish(STABLE, "3.4.0")
        self.publish(BETA, "3.6.0")
        st = self.check()
        self.assertEqual(st["remote_version"], "3.4.0")
        self.assertFalse(st["update_available"])


class PublishOta(unittest.TestCase):
    def test_package_carries_the_platform_mark(self):
        """hub_ota.tar.gz has scripts/platform, the manifest's platform: every update.sh installs
        scripts/ into /data/harmony, so the one of 4.0.0 beta-2 and older replaces a mark a Hub kept from v4-time64"""
        # the build's own platform (build_platform(): build/output/platform), both values
        for pf in ("v4", "v4-time64"):
            with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()), \
                 unittest.mock.patch.object(publish_ota, "ARM_SEARCH_PATHS", [pathlib.Path(tmp) / "none"]), \
                 unittest.mock.patch.object(publish_ota, "build_platform", return_value=pf):
                out = pathlib.Path(tmp)
                publish_ota.package_ota(out, "4.0.1")
                with tarfile.open(out / "hub_ota.tar.gz") as tar:
                    mark = tar.extractfile("scripts/platform").read().decode()
                self.assertEqual(mark, pf + "\n")
                self.assertEqual(json.loads((out / "manifest.json").read_text())["platform"], pf)

    def test_remote_package_has_no_elite_ui(self):
        """A remote older than 2.4.0 is updated over USB (needs_usb): the remote package has no
        "elite_ui" member, and no bin/arm/elite_ui.ota.gz is published, even when one lies around"""
        from unittest import mock
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()):
            arm = pathlib.Path(tmp) / "arm"
            arm.mkdir()
            for name in ("remote_ui", "elite_ui", "elite_ui.ota.gz"):
                (arm / name).write_bytes(b"stand-in " + name.encode())
            out = pathlib.Path(tmp) / "out"
            # the build's platform (build/output/platform, which compile_all.sh writes) as in
            # test_package_carries_the_platform_mark: the stand-in folder has none
            with mock.patch.object(publish_ota, "ARM_SEARCH_PATHS", [arm]), \
                 mock.patch.object(publish_ota, "build_platform", return_value="v4-time64"):
                publish_ota.package_ota(out, "4.0.1")
            with tarfile.open(out / "bin" / "arm" / "remote_ui.ota.gz") as tar:
                names = tar.getnames()
            self.assertIn("remote_ui", names)
            self.assertNotIn("elite_ui", names)
            files = json.loads((out / "manifest.json").read_text())["files"]
            self.assertIn("bin/arm/remote_ui.ota.gz", files)
            self.assertFalse([k for k in files if "elite_ui" in k])
            self.assertFalse((out / "bin" / "arm" / "elite_ui.ota.gz").exists())

    def test_shared_remote_package(self):
        """The shared-library remote_ui (remote/bin/shared, compile_all.sh) becomes
        bin/arm/remote_ui-shared.ota.gz, packed like the static image and listed in the manifest;
        without it only the static image is published"""
        from unittest import mock
        for with_shared in (True, False):
            with self.subTest(with_shared=with_shared), tempfile.TemporaryDirectory() as tmp, \
                 contextlib.redirect_stdout(io.StringIO()):
                arm = pathlib.Path(tmp) / "arm"
                (arm / "shared").mkdir(parents=True)
                (arm / "remote_ui").write_bytes(b"static remote_ui")
                if with_shared:
                    (arm / "shared" / "remote_ui").write_bytes(b"shared remote_ui")
                    (arm / "shared" / "libc").write_text("1.0.59\n")
                hub = pathlib.Path(tmp) / "hub"
                hub.mkdir()
                (hub / "libc").write_text("1.0.59\n")
                out = pathlib.Path(tmp) / "out"
                with mock.patch.object(publish_ota, "ARM_SEARCH_PATHS", [arm]), \
                     mock.patch.object(publish_ota, "MIPS_SEARCH_PATHS", [hub]), \
                     mock.patch.object(publish_ota, "build_platform", return_value="v4-time64"):
                    publish_ota.package_ota(out, "4.0.1")
                files = json.loads((out / "manifest.json").read_text())["files"]
                shared = out / "bin" / "arm" / "remote_ui-shared.ota.gz"
                with tarfile.open(out / "bin" / "arm" / "remote_ui.ota.gz") as tar:
                    self.assertEqual(tar.extractfile("remote_ui").read(), b"static remote_ui")
                    static_names = sorted(tar.getnames())
                self.assertEqual("bin/arm/remote_ui-shared.ota.gz" in files, with_shared)
                self.assertEqual(shared.exists(), with_shared)
                if with_shared:
                    with tarfile.open(shared) as tar:
                        self.assertEqual(tar.extractfile("remote_ui").read(), b"shared remote_ui")
                        self.assertEqual(sorted(tar.getnames()), static_names, "the same scripts")
                    self.assertEqual(files["bin/arm/remote_ui-shared.ota.gz"]["sha256"],
                                     hashlib.sha256(shared.read_bytes()).hexdigest())
                    # it links another C library than the Hub binaries: nothing is packaged
                    (hub / "libc").write_text("1.0.60\n")
                    with mock.patch.object(publish_ota, "ARM_SEARCH_PATHS", [arm]), \
                         mock.patch.object(publish_ota, "MIPS_SEARCH_PATHS", [hub]), \
                         mock.patch.object(publish_ota, "build_platform", return_value="v4-time64"), \
                         self.assertRaises(SystemExit) as cm:
                        publish_ota.package_ota(pathlib.Path(tmp) / "out2", "4.0.1")
                    self.assertIn("links 1.0.59", str(cm.exception.code))

    def test_release_info_and_promotion(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            staging = t / "staging"
            (staging / "v2").mkdir(parents=True)
            manifest = {"version": "3.6.0", "ota_installable": True, "files": {}}
            (staging / "manifest.json").write_text(json.dumps(manifest))
            (staging / "manifest.json.sig").write_text("ab" * 64 + "\n")
            publish_ota.write_release_info(staging, "3.6.0", True, "beta")
            rel = json.loads((staging / "v2" / "release.json").read_text())
            self.assertEqual((rel["channel"], rel["ota_installable"]), ("beta", True))
            self.assertTrue(rel["release_url"].endswith("/releases/tag/v3.6.0"))
            tarball = t / "ota-staging-v3.6.0.tar.gz"
            with tarfile.open(tarball, "w:gz") as tar:
                for item in staging.iterdir():
                    tar.add(item, arcname=item.name)
            out = t / "promoted"
            self.assertEqual(publish_ota.promote_staging(tarball, out), ("3.6.0", False))
            self.assertEqual(json.loads((out / "release.json").read_text())["channel"], "stable")
            # the signed files are the pre-release's
            self.assertEqual((out / "manifest.json").read_text(), (staging / "manifest.json").read_text())
            self.assertEqual((out / "manifest.json.sig").read_text(), (staging / "manifest.json.sig").read_text())

    def test_promotion_refuses_a_damaged_staging(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            staging = t / "staging"
            (staging / "bin").mkdir(parents=True)
            (staging / "bin" / "x").write_text("good\n")
            sha = publish_ota.get_file_hashes(staging / "bin" / "x")[1]
            (staging / "manifest.json").write_text(json.dumps(
                {"version": "3.6.0", "files": {"bin/x": {"sha256": sha}}}))
            (staging / "manifest.json.sig").write_text("ab" * 64 + "\n")
            tarball = t / "s.tar.gz"
            (staging / "bin" / "x").write_text("replaced\n")
            with tarfile.open(tarball, "w:gz") as tar:
                for item in staging.iterdir():
                    tar.add(item, arcname=item.name)
            with self.assertRaises(SystemExit):
                publish_ota.promote_staging(tarball, t / "out")

    def test_push_keeps_the_v4_pointer(self):
        # release.yml and --promote push one commit built from the staging; the v4 release writes
        # VERSION_V4 and v4/VERSION onto the v3 branch, and a later push must not drop them
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            (t / "gitconfig").write_text("[user]\n\tname = t\n\temail = t@t\n")
            env = {"GIT_CONFIG_GLOBAL": str(t / "gitconfig"), "GIT_CONFIG_NOSYSTEM": "1"}
            bare = t / "remote.git"
            subprocess.run(["git", "init", "-q", "--bare", str(bare)], check=True, env={**os.environ, **env})

            def files(branch: str) -> dict:
                names = subprocess.run(["git", "--git-dir", str(bare), "ls-tree", "-r", "--name-only", branch],
                                       capture_output=True, text=True, check=True).stdout.split()
                return {n: subprocess.run(["git", "--git-dir", str(bare), "show", f"{branch}:{n}"],
                                          capture_output=True, text=True, check=True).stdout.strip() for n in names}

            def staging(version: str, **extra: str) -> pathlib.Path:
                d = t / f"st-{version}"
                (d / "v2").mkdir(parents=True)
                (d / "v2" / "VERSION").write_text(version + "\n")
                for name, text in extra.items():
                    (d / name).write_text(text)
                return d

            old = dict(os.environ)
            os.environ.update(env)
            try:
                publish_ota.push_to_ota_branch(staging("3.9.0"), "3.9.0", remote_url=str(bare), branch="ota")
                self.assertEqual(files("ota"), {"v2/VERSION": "3.9.0"}, "nothing to keep on a new branch")
                # the pointer, as the v4 release writes it (a second commit on ota)
                work = t / "work"
                subprocess.run(["git", "clone", "-q", "--branch", "ota", str(bare), str(work)], check=True)
                (work / "v4").mkdir()
                (work / "v4" / "VERSION").write_text("4.0.0\n")
                (work / "VERSION_V4").write_text("4.0.0\n")
                subprocess.run(["git", "-C", str(work), "add", "."], check=True)
                subprocess.run(["git", "-C", str(work), "commit", "-qm", "VERSION_V4: v4.0.0"], check=True)
                subprocess.run(["git", "-C", str(work), "push", "-q", "origin", "ota"], check=True)
                publish_ota.push_to_ota_branch(staging("3.9.1"), "3.9.1", remote_url=str(bare), branch="ota")
                self.assertEqual(files("ota"), {"v2/VERSION": "3.9.1", "VERSION_V4": "4.0.0", "v4/VERSION": "4.0.0"})
                n = subprocess.run(["git", "--git-dir", str(bare), "rev-list", "--count", "ota"],
                                   capture_output=True, text=True, check=True).stdout.strip()
                self.assertEqual(n, "1", "still one commit")
                # a pointer in the staging itself wins
                publish_ota.push_to_ota_branch(staging("3.9.2", VERSION_V4="4.1.0\n"), "3.9.2", remote_url=str(bare),
                                               branch="ota")
                self.assertEqual(files("ota")["VERSION_V4"], "4.1.0")
                self.assertEqual(files("ota")["v4/VERSION"], "4.0.0")
                # another branch has nothing of it
                publish_ota.push_to_ota_branch(staging("3.10.0"), "3.10.0", remote_url=str(bare), branch="ota-beta")
                self.assertEqual(files("ota-beta"), {"v2/VERSION": "3.10.0"})
                # an unreachable remote stops before anything is pushed
                with self.assertRaises(SystemExit):
                    publish_ota.push_to_ota_branch(staging("3.10.1"), "3.10.1", remote_url=str(t / "missing"),
                                                   branch="ota")
            finally:
                os.environ.clear()
                os.environ.update(old)

    def test_promote_refuses_another_major_version(self):
        # --promote (release-promote.yml): a v4 staging never lands on the v3 branch, a newer 3.x does
        from unittest import mock
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            (t / "gitconfig").write_text("[user]\n\tname = t\n\temail = t@t\n")
            env = {"GIT_CONFIG_GLOBAL": str(t / "gitconfig"), "GIT_CONFIG_NOSYSTEM": "1"}
            bare = t / "remote.git"
            subprocess.run(["git", "init", "-q", "--bare", str(bare)], check=True, env={**os.environ, **env})

            def tarball(version: str, v4_layout: bool) -> pathlib.Path:
                d = t / f"st-{version}"
                d.mkdir()
                (d / "manifest.json").write_text(json.dumps({"version": version, "files": {}}))
                (d / "manifest.json.sig").write_text("ab" * 64 + "\n")
                if v4_layout:
                    (d / "VERSION").write_text(version + "\n")
                else:
                    (d / "v2").mkdir()
                    (d / "v2" / "VERSION").write_text(version + "\n")
                tb = t / f"ota-staging-v{version}.tar.gz"
                with tarfile.open(tb, "w:gz") as tar:
                    for item in d.iterdir():
                        tar.add(item, arcname=item.name)
                return tb

            def promote(tb: pathlib.Path):
                argv = ["publish_ota.py", "--promote", str(tb), "--push", "--remote", str(bare), "--branch", "ota"]
                with mock.patch.object(publish_ota, "STAGING_DIR", t / "staging"), mock.patch.object(sys, "argv", argv):
                    publish_ota.main()

            old = dict(os.environ)
            os.environ.update(env)
            try:
                promote(tarball("3.9.0", False))
                self.assertEqual(publish_ota.branch_version(str(bare), "ota"), "3.9.0")
                with self.assertRaises(SystemExit) as cm:
                    promote(tarball("4.1.0", True))
                self.assertIn("another major version", str(cm.exception))
                self.assertEqual(publish_ota.branch_version(str(bare), "ota"), "3.9.0", "the v3 branch is unchanged")
                promote(tarball("3.9.5", False))
                self.assertEqual(publish_ota.branch_version(str(bare), "ota"), "3.9.5")
            finally:
                os.environ.clear()
                os.environ.update(old)

    def test_branch_by_major_version(self):
        self.assertEqual(publish_ota.ota_branch("4.0.0"), "ota4")
        self.assertEqual(publish_ota.ota_branch("v4.2.1"), "ota4")
        self.assertEqual(publish_ota.ota_branch("10.0.0"), "ota4")
        self.assertEqual(publish_ota.ota_branch("3.9.0"), "ota")
        self.assertEqual(publish_ota.ota_branch("4.0.0", "beta"), "ota-beta")
        with self.assertRaises(SystemExit):
            publish_ota.check_ota_branch("4.0.0", "ota")
        with self.assertRaises(SystemExit):
            publish_ota.check_ota_branch("3.9.0", "ota4")
        publish_ota.check_ota_branch("4.0.0", "ota-beta")

    def test_package_and_push_of_a_v3_version_refused(self):
        # this tree's binaries need the 6.18 system: no 3.x release from it (the default version
        # is the tree's VERSION, still 3.x)
        from unittest import mock
        argv = ["publish_ota.py", "--version", "3.2.0", "--push", "--remote", "/nonexistent"]
        with mock.patch.object(sys, "argv", argv), mock.patch.object(publish_ota, "package_ota") as pkg:
            with self.assertRaises(SystemExit) as cm:
                publish_ota.main()
        self.assertIn("Linux 6.18", str(cm.exception))
        pkg.assert_not_called()

    def test_promote_picks_the_branch_and_the_pointer(self):
        # release-promote.yml names no branch: a v4 staging goes to ota4 and VERSION_V4 onto ota,
        # a v3 staging to ota without touching the pointer
        from unittest import mock
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            (t / "gitconfig").write_text("[user]\n\tname = t\n\temail = t@t\n")
            env = {"GIT_CONFIG_GLOBAL": str(t / "gitconfig"), "GIT_CONFIG_NOSYSTEM": "1"}
            bare = t / "remote.git"
            subprocess.run(["git", "init", "-q", "--bare", str(bare)], check=True, env={**os.environ, **env})

            def tarball(version: str) -> pathlib.Path:
                d = t / f"st-{version}"
                d.mkdir()
                (d / "manifest.json").write_text(json.dumps({"version": version, "files": {}}))
                (d / "manifest.json.sig").write_text("ab" * 64 + "\n")
                if version.startswith("4"):
                    (d / "VERSION").write_text(version + "\n")
                else:
                    (d / "v2").mkdir()
                    (d / "v2" / "VERSION").write_text(version + "\n")
                tb = t / f"ota-staging-v{version}.tar.gz"
                with tarfile.open(tb, "w:gz") as tar:
                    for item in d.iterdir():
                        tar.add(item, arcname=item.name)
                return tb

            def promote(tb: pathlib.Path):
                text = (REPO_DIR / ".github" / "workflows" / "release-promote.yml").read_text()
                self.assertNotIn("--branch", text)
                self.assertIn("--v4-pointer-branch ota", text)
                argv = ["publish_ota.py", "--promote", str(tb), "--push", "--remote", str(bare),
                        "--v4-pointer-branch", "ota"]
                with mock.patch.object(publish_ota, "STAGING_DIR", t / "staging"), mock.patch.object(sys, "argv", argv):
                    publish_ota.main()

            def show(ref: str) -> str:
                return subprocess.run(["git", "--git-dir", str(bare), "show", ref], capture_output=True,
                                      text=True).stdout.strip()

            old = dict(os.environ)
            os.environ.update(env)
            try:
                promote(tarball("3.9.0"))
                self.assertEqual(publish_ota.branch_version(str(bare), "ota"), "3.9.0")
                self.assertEqual(show("ota:VERSION_V4"), "", "no pointer from a v3 release")
                promote(tarball("4.1.0"))
                self.assertEqual(publish_ota.branch_version(str(bare), "ota4"), "4.1.0")
                self.assertEqual(show("ota:VERSION_V4"), "4.1.0")
                self.assertEqual(publish_ota.branch_version(str(bare), "ota"), "3.9.0", "the v3 release stays")
                promote(tarball("3.9.5"))
                self.assertEqual(publish_ota.branch_version(str(bare), "ota"), "3.9.5")
                self.assertEqual(show("ota:VERSION_V4"), "4.1.0", "the pointer is kept, not set to 3.9.5")
                # the 4.2.0 promotion pushed ota4, then its pointer push failed: the re-run writes it
                with mock.patch.object(publish_ota, "publish_v4_pointer", side_effect=SystemExit("push failed")):
                    with self.assertRaises(SystemExit):
                        promote(tarball("4.2.0"))
                self.assertEqual(publish_ota.branch_version(str(bare), "ota4"), "4.2.0")
                self.assertEqual(show("ota:VERSION_V4"), "4.1.0")
                promote(t / "ota-staging-v4.2.0.tar.gz")
                self.assertEqual(show("ota:VERSION_V4"), "4.2.0", "re-run: pointer written")
            finally:
                os.environ.clear()
                os.environ.update(old)

    def test_v4_push_keeps_the_time64_pointer(self):
        # a v4-time64 release writes VERSION_TIME64 onto ota4 (update.sh follow_time64 reads it):
        # the force push of a later v4 release must keep it, or v4 Hubs stop crossing
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            (t / "gitconfig").write_text("[user]\n\tname = t\n\temail = t@t\n")
            env = {"GIT_CONFIG_GLOBAL": str(t / "gitconfig"), "GIT_CONFIG_NOSYSTEM": "1"}
            old = dict(os.environ)
            os.environ.update(env)
            try:
                bare = t / "remote.git"
                subprocess.run(["git", "init", "-q", "--bare", str(bare)], check=True)
                for version, extra in (("4.0.1", {"VERSION_TIME64": "4.1.0\n"}), ("4.0.2", {})):
                    st = t / f"st-{version}"
                    st.mkdir()
                    (st / "VERSION").write_text(version + "\n")
                    for name, text in extra.items():
                        (st / name).write_text(text)
                    publish_ota.push_to_ota_branch(st, version, remote_url=str(bare), branch="ota4")
                show = subprocess.run(["git", "--git-dir", str(bare), "show", "ota4:VERSION_TIME64"],
                                      capture_output=True, text=True).stdout.strip()
                self.assertEqual(publish_ota.branch_version(str(bare), "ota4"), "4.0.2")
                self.assertEqual(show, "4.1.0")
            finally:
                os.environ.clear()
                os.environ.update(old)

    def determine_version(self, version, git_cases="", tag=False):
        """The step "Determine Version" of release.yml with stand-ins for python and git, which log
        their arguments; git_cases: lines of a shell case on them; tag: a pushed tag
        v<version>, not the form. (exit status, output, calls, log)"""
        text = (REPO_DIR / ".github" / "workflows" / "release.yml").read_text()
        step = text[text.index("- name: Determine Version"):]
        lines = step.split("\n")
        start = next(i for i, ln in enumerate(lines) if ln.strip() == "run: |") + 1
        indent = len(lines[start]) - len(lines[start].lstrip())
        body = []
        for ln in lines[start:]:
            if ln.strip() and len(ln) - len(ln.lstrip()) < indent:
                break
            body.append(ln[indent:])
        # what is typed into the form reaches the script as a variable, never as a part of it
        self.assertNotIn("${{", "\n".join(body))
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            calls = t / "calls"
            for tool, answer in (("python", ""), ("git", f'case "$*" in {git_cases}\nesac\n')):
                (t / tool).write_text(f'#!/bin/sh\necho "{tool} $*" >> "{calls}"\n{answer}')
                (t / tool).chmod(0o755)
            out = t / "out"
            res = subprocess.run(["bash", "-e", "-c", "\n".join(body)], cwd=t, capture_output=True, text=True,
                                 env={**os.environ, "PATH": f"{t}:{os.environ['PATH']}", "GITHUB_OUTPUT": str(out),
                                      "GITHUB_EVENT_NAME": "push" if tag else "workflow_dispatch",
                                      "GITHUB_REF": f"refs/tags/v{version}" if tag else "refs/heads/main",
                                      "INPUT_VERSION": version, "INPUT_BUMP": "patch", "DEFAULT_BRANCH": "main"})
            return (res.returncode, out.read_text().strip() if out.exists() else "",
                    calls.read_text() if calls.exists() else "",
                    res.stdout + res.stderr)

    NEW_TAG = '\n"diff "*|"rev-parse "*) exit 1;;'

    def test_release_version_input_with_a_v(self):
        # the dispatch form's version "v4.0.0" must give tag v4.0.0 and VERSION 4.0.0, not vv4.0.0
        rc, out, calls, log = self.determine_version("v4.0.0", self.NEW_TAG)
        self.assertEqual((rc, out), (0, "version=4.0.0"), log)
        self.assertIn("python scripts/bump_version.py --version 4.0.0\n", calls)
        self.assertIn("git tag v4.0.0\ngit push origin v4.0.0\ngit push origin HEAD:refs/heads/main\n", calls)
        self.assertNotIn("vv4", calls)
        self.assertNotIn("::warning::", log)

    def test_release_version_is_three_plain_numbers(self):
        for tag in (False, True):
            for version in ("4.0.0", "4.10.25", "10.0.1"):
                with self.subTest(version, tag=tag):
                    rc, out, calls, log = self.determine_version(version, self.NEW_TAG, tag)
                    self.assertEqual((rc, out), (0, f"version={version}"), log)
                    self.assertIn(f"python scripts/bump_version.py --version {version}\n", calls)
            for version in ("3.1.2", "4.0", "4.0.0.1", "4.0.0-beta1", "4.0.0 ", "4.0.0\n1", "04.0.0", "4.01.0",
                            "vv4.0.0", "4.0.x", "4.0.0;id", "4.0.0$(id)"):
                with self.subTest(version, tag=tag):
                    rc, out, calls, log = self.determine_version(version, self.NEW_TAG, tag)
                    self.assertEqual((rc, out, calls), (1, "", ""), log)   # nothing was changed or pushed
                    self.assertIn("::error::", log)

    def test_release_pushes_that_fail(self):
        # without its tag the release would get one on the newest commit of main: it stops
        rc, out, _, _ = self.determine_version("4.0.0", self.NEW_TAG + '\n"push origin v"*) exit 1;;')
        self.assertNotEqual(rc, 0)
        self.assertEqual(out, "")
        # the version commit alone does not stop it, but is not hidden either
        rc, out, _, log = self.determine_version("4.0.0", self.NEW_TAG + '\n"push origin HEAD:"*) exit 1;;')
        self.assertEqual((rc, out), (0, "version=4.0.0"), log)
        self.assertIn("::warning::", log)
        # a second run keeps the tag of the first
        rc, out, calls, log = self.determine_version("4.0.0")
        self.assertEqual((rc, out), (0, "version=4.0.0"), log)
        self.assertNotIn("git tag", calls)
        self.assertNotIn("git push origin v4.0.0", calls)

    def test_release_rerun_replaces_the_assets(self):
        # a re-run keeps the release; sha256sums.txt of the new run must not list the old archives
        text = (REPO_DIR / ".github" / "workflows" / "release.yml").read_text()
        step = text[text.index("- name: Create GitHub Release"):text.index("- name: Publish to OTA Branch")]
        exists = step[step.index('if gh release view "v${VERSION}"'):step.index("else")]
        self.assertRegex(exists, r'gh release upload "v\$\{VERSION\}" release_assets/\* --clobber')

    def test_release_uses_the_project_name(self):
        # the official name is "Harmony-NG": release title and the heading of the release notes
        text = (REPO_DIR / ".github" / "workflows" / "release.yml").read_text()
        self.assertIn('--title "Harmony-NG v${VERSION}"', text)
        self.assertNotIn("HarmonyNG", text)
        sys.path.insert(0, str(REPO_DIR / "scripts"))
        import generate_release_notes
        md = generate_release_notes.generate_markdown("v3.1.0", None, {"Other Changes": []}, "Harmony-NG/harmony-ng")
        self.assertTrue(md.startswith("### Harmony-NG Release v3.1.0"), md[:60])

    def test_branch_version_of_a_remote(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            src = t / "src"
            (src / "v2").mkdir(parents=True)
            (src / "v2" / "VERSION").write_text("3.9.1\n")
            git = ["git", "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false"]
            subprocess.run(["git", "init", "-q", "-b", "ota", str(src)], check=True)
            subprocess.run(git + ["-C", str(src), "add", "."], check=True)
            subprocess.run(git + ["-C", str(src), "commit", "-qm", "v"], check=True)
            self.assertEqual(publish_ota.branch_version(str(src), "ota"), "3.9.1")
            self.assertEqual(publish_ota.branch_version(str(src), "ota-beta"), "")
            # an unreachable remote stops instead of reading as "nothing there"
            with self.assertRaises(SystemExit):
                publish_ota.branch_version(str(t / "missing"), "ota")
            # a branch with a plain VERSION (the v4 layout)
            subprocess.run(["git", "-C", str(src), "checkout", "-q", "-b", "ota4"], check=True)
            subprocess.run(git + ["-C", str(src), "rm", "-q", "-r", "v2"], check=True)
            (src / "VERSION").write_text("4.0.0\n")
            subprocess.run(git + ["-C", str(src), "add", "."], check=True)
            subprocess.run(git + ["-C", str(src), "commit", "-qm", "v4"], check=True)
            self.assertEqual(publish_ota.branch_version(str(src), "ota4"), "4.0.0")
            self.assertLessEqual(publish_ota.version_tuple("3.9.0"), publish_ota.version_tuple("3.9.1"))


if __name__ == "__main__":
    unittest.main()
