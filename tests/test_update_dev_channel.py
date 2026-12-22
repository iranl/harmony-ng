#!/usr/bin/env python3
"""payload/scripts/update.sh on a development channel (docs/DEV_BUILDS.md), with the real
signature check.

The sandbox of tests/test_update_apply.py (paths moved into a temporary root, a fake flash), but
hub_util is a host build of the real one (-DTEST_HARNESS) with the test release key (seed 1..32)
and the test development key (seed 33..64), and the manifests are signed by tools/ota_sign.c. The
downloads come from a fake hub_fetch that serves <root>/serve/<path after Harmony-NG/harmony-ng/> and
logs every URL.

Checks: the build of the Hub's own channel installs, from the official development folder whatever
source the request names; a build of another channel, or a development build on stable, never;
on a development channel only newer builds, except a build chosen right after the channel change
(the one-shot marker), and only one the development key signed; back to stable over a development
build (the release of its base or newer), never over a release; the marker goes after a good
update; no development channel without the certificate check; the check's answer; a stale source
of a development channel is not used on stable; a hub_util without "ota-channel" never follows a
development channel; is_version_newer with four fields.
"""

from __future__ import annotations

import hashlib
import io
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import test_update_apply as tua  # noqa: E402

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SRC = REPO_DIR / "payload" / "source"
REL_SEED = "".join("%02x" % i for i in range(1, 33))
DEV_SEED = "".join("%02x" % i for i in range(33, 65))
GH = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/"

# hub_fetch stand-in: --probe works; a download copies <serve>/<path after Harmony-NG/harmony-ng/>
# (the old test layout http://pkg.invalid/ota/<path> is served from <serve>/<path>)
FAKE_FETCH = """#!/bin/sh
[ "$1" = "--probe" ] && exit 0
out=""; url=""
while [ $# -gt 0 ]; do
  case "$1" in
    -o) out="$2"; shift 2 ;;
    -T|--max|--ca|--header-file) shift 2 ;;
    -*) shift ;;
    *) url="$1"; shift ;;
  esac
done
url="${url%%\\?*}"
echo "$url" >> "$UPD_FETCH_LOG"
case "$url" in
  https://raw.githubusercontent.com/Harmony-NG/harmony-ng/*) rel="${url#https://raw.githubusercontent.com/Harmony-NG/harmony-ng/}"; f="$UPD_SERVE/gh/$rel" ;;
  http://pkg.invalid/ota/*) f="$UPD_SERVE/${url#http://pkg.invalid/ota/}" ;;
  *) echo "hub_fetch: $url: not found" >&2; exit 1 ;;
esac
[ -f "$f" ] || { echo "hub_fetch: $url: HTTP 404" >&2; exit 1; }
exec /bin/cp "$f" "$out"
"""


def build_tools(tmp: pathlib.Path) -> tuple[pathlib.Path, pathlib.Path]:
    hub_util = tmp / "hub_util_real"
    srcs = None
    for line in (REPO_DIR / "build" / "compile_all.sh").read_text().splitlines():
        if '-o "$BIN/hub_util"' in line:
            srcs = [str(REPO_DIR / t) for t in line.split() if t.startswith("payload/source/") and t.endswith(".c")]
    assert srcs, "hub_util build line not found in build/compile_all.sh"
    rel_key = (REPO_DIR / "tests" / "ota_test_pubkey.txt").read_text().strip()
    dev_key = (REPO_DIR / "tests" / "ota_test_dev_pubkey.txt").read_text().strip()
    subprocess.run(["gcc", "-O2", "-DTEST_HARNESS", f"-DOTA_EXTRA_PUBKEY={rel_key}", f"-DOTA_EXTRA_DEV_PUBKEY={dev_key}",
                    f"-I{SRC}", "-o", str(hub_util), *srcs, "-lm", "-lcrypt"], check=True)
    signer = tmp / "ota_sign"
    subprocess.run(["gcc", "-O2", f"-I{SRC}", "-o", str(signer), str(REPO_DIR / "tools" / "ota_sign.c"),
                    str(SRC / "tweetnacl.c")], check=True)
    return hub_util, signer


class DevChannel(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tools = tempfile.TemporaryDirectory()
        cls.hub_util, cls.signer = build_tools(pathlib.Path(cls.tools.name))

    @classmethod
    def tearDownClass(cls):
        cls.tools.cleanup()

    def setUp(self):
        u = self.u = tua.UpdateApply("run_apply")
        u.setUp()
        r = self.root = u.root
        self.data = u.data
        self.log = r / "fetch.log"
        u.write(self.data / "bin" / "hub_fetch", FAKE_FETCH, 0o755)
        self.real_hub_util()
        u.serve_bundle()
        self.pkg = (r / "serve" / "hub_ota.tar.gz").read_bytes()
        # nothing at the old layout: every case serves what it needs
        for name in ("manifest.json", "manifest.json.sig", "hub_ota.tar.gz"):
            (r / "serve" / name).unlink(missing_ok=True)

    def tearDown(self):
        self.u.tearDown()

    # helpers
    def real_hub_util(self) -> None:
        """the host build of the real hub_util (an apply installs the package's stand-in over it)"""
        self.u.write(self.data / "bin" / "hub_util",
                     f"#!/bin/sh\nHARMONY_TEST_UPDATE_CHANNEL='{self.data}/update_channel' "
                     f"HARMONY_TEST_UPDATE_CHANNEL_SWITCH='{self.data}/update_channel_switch' exec '{self.hub_util}' \"$@\"\n",
                     0o755)

    def channel(self, value: str | None, switch: str | None = None) -> None:
        for name, v in (("update_channel", value), ("update_channel_switch", switch)):
            p = self.data / name
            if v is None:
                p.unlink(missing_ok=True)
            else:
                p.write_text(v + "\n")

    def installed_version(self, v: str) -> None:
        (self.data / "VERSION").write_text(v + "\n")

    def publish(self, folder: str, version: str, key: str = "dev", dev_channel: str | None = None,
                platform: str | None = "v4", dev_sha: str | None = None,
                extra_files: tuple[str, ...] = ()) -> None:
        """A build at <serve>/<folder>: folder "gh/ota-dev/pr/317" or "" (the old layout)"""
        d = self.root / "serve" / folder if folder else self.root / "serve"
        d.mkdir(parents=True, exist_ok=True)
        (d / "hub_ota.tar.gz").write_bytes(self.pkg)
        (d / "VERSION").write_text(version + "\n")
        parts = [f'"version": "{version}"']
        if platform:
            parts.append(f'"platform": "{platform}"')
        if dev_channel:
            sha_part = f', "sha": "{dev_sha}"' if dev_sha else ""
            parts.append(f'"dev": {{"channel": "{dev_channel}", "kind": "x"{sha_part}}}')
        sha = hashlib.sha256(self.pkg).hexdigest()
        extra = "".join(f', "{n}": {{"size": 1, "sha256": "{"0" * 64}"}}' for n in extra_files)
        parts.append(f'"files": {{"hub_ota.tar.gz": {{"size": {len(self.pkg)}, "sha256": "{sha}"}}{extra}}}')
        text = "{" + ", ".join(parts) + "}\n"
        (d / "manifest.json").write_text(text)
        seed = DEV_SEED if key == "dev" else REL_SEED
        sig = subprocess.run([str(self.signer), "sign", str(d / "manifest.json")], capture_output=True, text=True,
                             env={"OTA_SIGNING_KEY": seed}, check=True).stdout.strip()
        (d / "manifest.json.sig").write_text(sig + "\n")

    def env(self, **extra) -> dict:
        return {"UPD_FETCH_LOG": str(self.log), **extra}

    def apply(self, repo: str = tua.REPO, **extra) -> subprocess.CompletedProcess[str]:
        (self.root / "tmp" / "restarted").unlink(missing_ok=True)
        e = self.env(**extra)
        if repo != tua.REPO:
            # run_apply always names tua.REPO: replace the argument
            return subprocess.run(["sh", str(self.u.script), "apply", repo], capture_output=True, text=True, timeout=60,
                                  env={"PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin", "UPD_SERVE": str(self.root / "serve"),
                                       "UPD_DATA_DIR": str(self.root / "data"), "UPD_CACHE_DIR": str(self.root / "cache"), **e})
        return self.u.run_apply(extra_env=e)

    def run_cmd(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(["sh", str(self.u.script), *args], capture_output=True, text=True, timeout=60,
                              env={"PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin", "UPD_SERVE": str(self.root / "serve"),
                                   **self.env()})

    def fetched(self) -> list[str]:
        return self.log.read_text().splitlines() if self.log.exists() else []

    def version(self) -> str:
        return self.u.version()

    # cases
    def test_pr_build_installs_from_the_official_folder(self):
        self.channel("pr:317", "pr:317")
        self.publish("gh/ota-dev/pr/317", "2.9.9.58", dev_channel="pr:317")
        a = self.apply()   # names http://pkg.invalid/ota: ignored on a development channel
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertEqual(self.version(), "2.9.9.58")
        self.assertIn("signed by the development key for the pr:317 channel", a.stdout)
        self.assertTrue(all(u.startswith(GH + "ota-dev/pr/317/") for u in self.fetched()), self.fetched())
        self.assertFalse((self.data / "update_channel_switch").exists(), "the marker goes after a good update")
        self.assertEqual((self.data / "remote_ui.version").read_text().strip(), "2.9.9.58")

    def test_branch_build_page_is_its_commit(self):
        """The channel value is the folder ("/" as "-"): the page of a branch channel is the commit
        of the installed build (kept from its signed manifest), else the branch list"""
        commit = "0123456789abcdef0123456789abcdef01234567"
        self.channel("branch:feat-x", "branch:feat-x")
        self.publish("gh/ota-dev/branch/feat-x", "2.9.9.58", dev_channel="branch:feat-x", dev_sha=commit)
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertEqual((self.data / "installed_build").read_text(),
                         f"version=2.9.9.58\nchannel=branch:feat-x\nsha={commit}\n")
        self.real_hub_util()
        c = self.run_cmd("check")
        self.assertIn(f'"release_url":"https://github.com/Harmony-NG/harmony-ng/commit/{commit}"', c.stdout, c.stdout + c.stderr)
        # another branch's channel, or an installed version that differs: the branch list
        self.channel("branch:other")
        self.publish("gh/ota-dev/branch/other", "2.9.9.59", dev_channel="branch:other")
        c = self.run_cmd("check")
        self.assertIn('"release_url":"https://github.com/Harmony-NG/harmony-ng/branches"', c.stdout, c.stdout + c.stderr)
        self.assertNotIn("/tree/", c.stdout)
        # a release installed afterwards: the record goes
        self.real_hub_util()
        self.channel(None)
        self.publish("", "2.9.9", key="release")
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertFalse((self.data / "installed_build").exists())

    def test_build_of_another_pr_refused(self):
        self.channel("pr:317")
        self.publish("gh/ota-dev/pr/317", "2.9.9.58", dev_channel="pr:318")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertIn("no valid release signature", a.stdout)
        self.assertEqual(self.version(), tua.OLD_VER)

    def test_dev_build_never_on_stable(self):
        self.channel(None)
        self.publish("", "2.9.9.58", dev_channel="nightly")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertEqual(self.version(), tua.OLD_VER)
        self.channel("beta")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertEqual(self.version(), tua.OLD_VER)

    def test_dev_build_of_another_platform_refused(self):
        self.channel("nightly")
        self.publish("gh/ota-dev/nightly", "2.9.9.58", dev_channel="nightly", platform="v3")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertEqual(self.version(), tua.OLD_VER)

    def test_older_nightly_only_right_after_the_change(self):
        self.installed_version("2.9.9.60")
        self.channel("nightly")
        self.publish("gh/ota-dev/nightly", "2.9.9.58", dev_channel="nightly")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertIn("older than the installed", a.stdout)
        self.assertEqual(self.version(), "2.9.9.60")
        # a marker of another channel does not count
        self.channel("nightly", "pr:317")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertEqual(self.version(), "2.9.9.60")
        # the marker of this channel lets the chosen build through once
        self.channel("nightly", "nightly")
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertEqual(self.version(), "2.9.9.58")
        self.assertFalse((self.data / "update_channel_switch").exists())

    def test_check_drops_a_marker_that_is_not_needed(self):
        """The channel's published build is not older than the installed one: the one-shot marker
        goes at the check (it stayed until the next install before)"""
        marker = self.data / "update_channel_switch"
        self.installed_version("2.9.9.58")
        for published, kept in (("2.9.9.50", True), ("2.9.9.58", False)):
            self.channel("nightly", "nightly")
            self.publish("gh/ota-dev/nightly", published, dev_channel="nightly")
            c = self.run_cmd("check")
            self.assertIn('"ok":true', c.stdout, c.stdout + c.stderr)
            self.assertEqual(marker.exists(), kept, f"published {published} over 2.9.9.58")
        self.channel("nightly", "nightly")
        self.publish("gh/ota-dev/nightly", "2.9.9.60", dev_channel="nightly")
        c = self.run_cmd("check")
        self.assertIn('"update_available":true', c.stdout)
        self.assertFalse(marker.exists())
        # an older build served afterwards is not installed any more
        self.publish("gh/ota-dev/nightly", "2.9.9.50", dev_channel="nightly")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertEqual(self.version(), "2.9.9.58")
        # a marker of another channel is not touched
        self.channel("nightly", "pr:317")
        self.publish("gh/ota-dev/nightly", "2.9.9.60", dev_channel="nightly")
        self.run_cmd("check")
        self.assertEqual(marker.read_text(), "pr:317\n")

    def test_older_release_never_rides_the_marker(self):
        """A release-signed older manifest served on the development folder (a person in the
        middle): the release key is accepted on every channel, the marker is not for it"""
        self.installed_version("2.9.9.60")
        self.channel("nightly", "nightly")
        self.publish("gh/ota-dev/nightly", "2.5.0", key="release")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertEqual(self.version(), "2.9.9.60")

    def test_back_to_stable_over_a_dev_build(self):
        self.installed_version("2.9.9.58")
        self.channel(None)
        self.publish("", "2.9.9", key="release")
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertIn("Back from the development build", a.stdout)
        self.assertEqual(self.version(), "2.9.9")

    def test_no_release_older_than_the_base(self):
        self.installed_version("2.9.10.58")
        self.channel(None)
        self.publish("", "2.9.9", key="release")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertIn("not newer", a.stdout)
        self.assertEqual(self.version(), "2.9.10.58")

    def test_no_way_back_for_a_release_hub(self):
        self.installed_version("2.9.9")
        self.channel(None)
        self.publish("", "2.9.9", key="release")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertEqual(self.version(), "2.9.9")

    def test_check_says_when_there_is_no_way_back_yet(self):
        """A development build on stable or beta, the channel has no release of its base yet (a
        pre-release period): the check says so, naming the Beta channel and the release bundle"""
        self.installed_version("2.9.10.58")
        self.channel(None)
        self.publish("gh/ota4", "2.9.9", key="release")
        c = self.run_cmd("check")
        self.assertIn('"update_available":false', c.stdout, c.stdout + c.stderr)
        self.assertIn('"message":"v2.9.10.58 is a development build, and the Stable channel has no release of v2.9.10 '
                      'or newer yet: nothing is offered. While v2.9.10 is a pre-release, choose the Beta channel; '
                      'otherwise install a release with the release bundle (deploy_hub.py)."', c.stdout)
        self.channel("beta")
        self.publish("gh/ota-beta", "2.9.9", key="release")
        c = self.run_cmd("check")
        self.assertIn('the Beta channel has no release of v2.9.10 or newer yet', c.stdout, c.stdout + c.stderr)
        self.assertIn("release bundle", c.stdout)
        # the release of the base is there: offered, no message
        self.channel(None)
        self.publish("gh/ota4", "2.9.10", key="release")
        c = self.run_cmd("check")
        self.assertIn('"update_available":true', c.stdout, c.stdout + c.stderr)
        self.assertNotIn('"message"', c.stdout)
        # a release installed: up to date, no message
        self.installed_version("2.9.10")
        c = self.run_cmd("check")
        self.assertIn('"update_available":false', c.stdout)
        self.assertNotIn('"message"', c.stdout)

    def test_dev_channel_needs_the_certificate_check(self):
        (self.data / "bin" / "hub_fetch").unlink()
        self.channel("pr:317")
        self.publish("gh/ota-dev/pr/317", "2.9.9.58", dev_channel="pr:317")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertIn("needs the certificate check", a.stdout)
        self.assertEqual(self.version(), tua.OLD_VER)
        c = self.run_cmd("check")
        self.assertIn("needs the certificate check", c.stdout)

    def test_check_on_a_dev_channel(self):
        self.channel("pr:317")
        self.publish("gh/ota-dev/pr/317", "2.9.9.58", dev_channel="pr:317")
        c = self.run_cmd("check")
        self.assertIn('"update_available":true', c.stdout, c.stdout + c.stderr)
        self.assertIn('"channel":"pr:317"', c.stdout)
        conf = (self.data / "update_state.conf").read_text()
        self.assertIn("source=" + GH + "ota-dev/pr/317\n", conf)
        self.assertIn("channel=pr:317\n", conf)
        self.assertIn("release_url=https://github.com/Harmony-NG/harmony-ng/pull/317\n", conf)
        self.assertIn("available=1\n", conf)
        self.assertFalse(any("api.github.com" in u or "VERSION_V4" in u for u in self.fetched()), self.fetched())

    def test_check_of_a_removed_build(self):
        self.channel("pr:317")
        c = self.run_cmd("check")
        self.assertIn("No build published for the pr:317 channel", c.stdout)
        self.assertFalse(any("api.github.com" in u for u in self.fetched()), "no release list fallback")

    def test_stale_dev_source_not_used_on_stable(self):
        self.channel(None)
        (self.data / "update_state.conf").write_text(f"source={GH}ota-dev/pr/317\nchannel=pr:317\n")
        self.run_cmd("fetch-remote-ota")
        self.assertTrue(self.fetched(), "nothing fetched")
        self.assertFalse(any("ota-dev" in u for u in self.fetched()), self.fetched())
        self.assertIn(GH + "ota4/manifest.json", self.fetched())

    def test_fetch_remote_ota_image_names(self):
        """hub_rf names the remote image (REMOTE_OTA_IMAGE, rf_ota.h): the static one by default,
        the shared-library one when asked, and no other name"""
        self.channel(None)
        self.publish("gh/ota4", "2.9.9", key="rel",
                     extra_files=("bin/arm/remote_ui.ota.gz", "bin/arm/remote_ui-shared.ota.gz"))
        arm = self.root / "serve" / "gh" / "ota4" / "bin" / "arm"
        arm.mkdir(parents=True)
        for name in ("remote_ui.ota.gz", "remote_ui-shared.ota.gz"):
            (arm / name).write_bytes(name.encode())
        for image in (None, "remote_ui-shared.ota.gz"):
            with self.subTest(image=image):
                self.log.unlink(missing_ok=True)
                env = {"REMOTE_OTA_IMAGE": image} if image else {}
                c = subprocess.run(["sh", str(self.u.script), "fetch-remote-ota"], capture_output=True, text=True, timeout=60,
                                   env={"PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin", "UPD_SERVE": str(self.root / "serve"),
                                        **self.env(**env)})
                name = image or "remote_ui.ota.gz"
                self.assertTrue(any(u.split("?")[0] == GH + "ota4/bin/arm/" + name for u in self.fetched()),
                                c.stdout + c.stderr + str(self.fetched()))
                other = "remote_ui.ota.gz" if image else "remote_ui-shared.ota.gz"
                self.assertFalse(any(u.split("?")[0].endswith("/" + other) for u in self.fetched()), self.fetched())
        # a release whose manifest lists no shared-library image: exit 3, nothing downloaded for it
        self.publish("gh/ota4", "2.9.9", key="rel", extra_files=("bin/arm/remote_ui.ota.gz",))
        self.log.unlink(missing_ok=True)
        c = subprocess.run(["sh", str(self.u.script), "fetch-remote-ota"], capture_output=True, text=True, timeout=60,
                           env={"PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin", "UPD_SERVE": str(self.root / "serve"),
                                **self.env(REMOTE_OTA_IMAGE="remote_ui-shared.ota.gz")})
        self.assertEqual(c.returncode, 3, c.stdout + c.stderr)
        self.assertIn("lists no remote_ui-shared.ota.gz", c.stdout)
        self.assertFalse([u for u in self.fetched() if "/bin/arm/" in u], self.fetched())
        self.log.unlink(missing_ok=True)
        c = subprocess.run(["sh", str(self.u.script), "fetch-remote-ota"], capture_output=True, text=True, timeout=60,
                           env={"PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin", "UPD_SERVE": str(self.root / "serve"),
                                **self.env(REMOTE_OTA_IMAGE="../../etc/passwd")})
        self.assertNotEqual(c.returncode, 0)
        self.assertIn("Unknown remote image", c.stdout)
        self.assertFalse([u for u in self.fetched() if "/bin/arm/" in u or "manifest.json" in u],
                         "no remote image (nor its manifest) fetched for an unknown name")

    def test_hub_util_without_ota_channel_follows_stable(self):
        self.u.write(self.data / "bin" / "hub_util", tua.FAKE_HUB_UTIL, 0o755)
        self.channel("nightly")
        self.run_cmd("check")
        self.assertTrue(self.fetched(), "nothing fetched")
        self.assertFalse(any("ota-dev" in u for u in self.fetched()), self.fetched())

    def test_dev_list(self):
        (self.root / "serve" / "gh" / "ota-dev").mkdir(parents=True)
        (self.root / "serve" / "gh" / "ota-dev" / "index.json").write_text('{"builds": []}\n')
        c = self.run_cmd("dev-list")
        self.assertEqual(c.returncode, 0, c.stdout + c.stderr)
        self.assertEqual((self.root / "tmp" / "update_dev_index.json").read_text(), '{"builds": []}\n')

    def test_is_version_newer_four_fields(self):
        text = tua.SCRIPT.read_text()
        start = text.index("is_version_newer() {")
        func = text[start:text.index("\n}\n", start) + 3]
        cases = [("4.0.0.57", "4.0.0", True), ("4.0.0", "4.0.0.57", False), ("4.0.0.58", "4.0.0.57", True),
                 ("4.0.1", "4.0.0.57", True), ("4.0.0.57", "4.0.1", False), ("4.0.0.65536", "4.0.0.65535", True),
                 ("4.0.0", "4.0.0", False), ("v4.0.1", "4.0.0", True)]
        for a, b, want in cases:
            rc = subprocess.run(["sh", "-c", f"{func}\nis_version_newer '{a}' '{b}'"]).returncode
            self.assertEqual(rc == 0, want, f"{a} vs {b}")


if __name__ == "__main__":
    unittest.main()
