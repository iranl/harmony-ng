"""scripts/publish_ota.py build_platform(): the release manifest's platform comes from the
build's platform files, and every doubt stops the publish (a v4-time64 build named v4 would
reach every 32-bit Hub)."""

import contextlib
import hashlib
import io
import json
import os
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "scripts"))
import publish_ota  # noqa: E402


class BuildPlatform(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        d = pathlib.Path(self.tmp.name)
        self.hub, self.remote = d / "hub", d / "remote"
        self.hub.mkdir()
        self.remote.mkdir()
        for name, paths in (("MIPS_SEARCH_PATHS", [self.hub]), ("ARM_SEARCH_PATHS", [self.remote, d / "none"])):
            p = mock.patch.object(publish_ota, name, paths)
            p.start()
            self.addCleanup(p.stop)

    def write(self, hub, remote):
        if hub is not None:
            (self.hub / "platform").write_text(hub + "\n")
        if remote is not None:
            (self.remote / "platform").write_text(remote + "\n")

    def test_same_known_value(self):
        self.write("v4-time64", "v4-time64")
        self.assertEqual(publish_ota.build_platform(), "v4-time64")

    def test_refusals(self):
        for hub, remote, why in ((None, "v4", "Hub"), ("v4", None, "remote"), ("v4", "v4-time64", "same toolchain"),
                                 ("v5", "v5", "unknown platform")):
            for f in (self.hub / "platform", self.remote / "platform"):
                f.unlink(missing_ok=True)
            self.write(hub, remote)
            with self.assertRaises(SystemExit) as cm:
                publish_ota.build_platform()
            self.assertIn(why, str(cm.exception.code))


class KernelPackages(unittest.TestCase):
    """package_ota(): a release with the Linux 6.18 system has its kernel build id and every package
    of kpkg/index (docs/KERNEL_PACKAGES.md), or is not made: a Hub takes a release without a
    package as one whose root file system has those drivers."""
    BUILD = "5d939b7ffad8d448"

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.repo = pathlib.Path(self.tmp.name)
        self.k6 = self.repo / "build/output/kernel6"
        (self.k6 / "kpkg").mkdir(parents=True)
        (self.k6 / "harmony-hub-flash.uImage").write_bytes(b"K")
        (self.k6 / "harmony-hub-rootfs.sqfs").write_bytes(b"R")
        (self.k6 / "kbuild-id").write_text(self.BUILD + "\n")
        (self.k6 / "kpkg/index").write_text("usb-storage kernel/a.ko\nusb-storage kernel/b.ko\nusb-wifi kernel/c.ko\n")
        for name in ("usb-storage", "usb-wifi"):
            self.package(name, self.BUILD)

    def package(self, name: str, build: str):
        with tarfile.open(self.k6 / "kpkg" / f"{name}.tar.gz", "w:gz") as tar:
            data = f"name={name}\nbuild={build}\n".encode()
            info = tarfile.TarInfo("PACKAGE")
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))

    def publish(self) -> dict:
        out = self.repo / "out"
        with mock.patch.object(publish_ota, "REPO_ROOT", self.repo), contextlib.redirect_stdout(io.StringIO()), \
             mock.patch.object(publish_ota, "build_platform", return_value="v4-time64"):
            publish_ota.package_ota(out, "4.1.0")
        files = json.loads((out / "manifest.json").read_text())["files"]
        for name, f in files.items():
            if name.startswith("kernel6/"):
                self.assertEqual(hashlib.sha256((out / name).read_bytes()).hexdigest(), f["sha256"], name)
        return files

    def test_packages_and_build_id_are_published(self):
        files = self.publish()
        self.assertEqual(sorted(n for n in files if n.startswith("kernel6/")),
                         ["kernel6/harmony-hub-flash.uImage", "kernel6/harmony-hub-rootfs.sqfs", "kernel6/kbuild-id",
                          "kernel6/pkg/usb-storage.tar.gz", "kernel6/pkg/usb-wifi.tar.gz"])
        # what update.sh kpkg_release_has_build writes and compares
        self.assertEqual(files["kernel6/kbuild-id"]["sha256"], hashlib.sha256((self.BUILD + "\n").encode()).hexdigest())

    def test_the_usb_stick_kernel_is_published_when_built(self):
        """a system on a USB stick takes its kernel from the OTA (update.sh kernel6_stick)"""
        (self.k6 / "harmony-hub-usb.uImage").write_bytes(b"U")
        files = self.publish()
        self.assertIn("kernel6/harmony-hub-usb.uImage", files)
        self.assertEqual(files["kernel6/harmony-hub-usb.uImage"]["size"], 1)

    def test_a_missing_usb_stick_kernel_is_named(self):
        out = io.StringIO()
        with mock.patch.object(publish_ota, "REPO_ROOT", self.repo), contextlib.redirect_stdout(out), \
             mock.patch.object(publish_ota, "build_platform", return_value="v4-time64"):
            publish_ota.package_ota(self.repo / "out", "4.1.0")
        self.assertIn("harmony-hub-usb.uImage not built", out.getvalue())
        self.assertNotIn("no Linux 6.18 system image", out.getvalue())

    def test_the_release_workflow_brings_every_image(self):
        """the OTA job of release.yml copies the images package_ota() reads; one it leaves out would
        only print a line there"""
        text = (REPO_DIR / ".github/workflows/release.yml").read_text(encoding="utf-8")
        copy = next(ln for ln in text.splitlines()
                    if ln.strip().startswith("cp ") and ln.rstrip().endswith("build/output/kernel6/")
                    and "artifacts/kernel6-images/harmony-hub-flash.uImage" in ln)
        for name in ("harmony-hub-flash.uImage", "harmony-hub-usb.uImage", "harmony-hub-rootfs.sqfs"):
            self.assertIn(f"artifacts/kernel6-images/{name}", copy)

    def test_a_missing_or_foreign_package_stops_the_publish(self):
        self.package("usb-wifi", "0123456789abcdef")
        with self.assertRaises(SystemExit):
            self.publish()
        (self.k6 / "kpkg/usb-wifi.tar.gz").unlink()
        with self.assertRaises(SystemExit) as cm:
            self.publish()
        self.assertIn("usb-wifi.tar.gz is missing", str(cm.exception.code))
        self.package("usb-wifi", self.BUILD)
        for f in ("kbuild-id", "kpkg/index"):
            text = (self.k6 / f).read_text()
            (self.k6 / f).unlink()
            with self.assertRaises(SystemExit):
                self.publish()
            (self.k6 / f).write_text(text)
        self.publish()


class SharedLibc(BuildPlatform):
    """The shared-library remote image is published only when it links the C library version of
    the Hub binaries: the Hub sends it to the remotes that report the Hub's own."""

    def libc(self, hub, remote):
        (self.remote / "shared").mkdir(exist_ok=True)
        for f, value in ((self.hub / "libc", hub), (self.remote / "shared" / "libc", remote)):
            f.unlink(missing_ok=True)
            if value is not None:
                f.write_text(value + "\n")

    def test_same_version(self):
        self.libc("1.0.59", "1.0.59")
        publish_ota.check_shared_libc()

    def test_refused(self):
        for hub, remote, why in (("1.0.59", "1.0.60", "links 1.0.60"), (None, "1.0.59", "Hub binaries"),
                                 ("1.0.59", None, "remote_ui"), ("", "", "Hub binaries")):
            self.libc(hub, remote)
            with self.assertRaises(SystemExit) as cm:
                publish_ota.check_shared_libc()
            self.assertIn(why, str(cm.exception.code))


class SharedRemotePackage(unittest.TestCase):
    """A signed v4-time64 release without the shared-library remote image stops (with the
    reason); a v4 one, or an unsigned build, goes on with the static image."""

    def test_signed_time64_stops(self):
        with self.assertRaises(SystemExit) as cm:
            publish_ota.shared_package_missing(True, lambda: "v4-time64")
        self.assertIn("a signed release needs remote_ui-shared.ota.gz", str(cm.exception.code))

    def test_v4_and_unsigned_go_on(self):
        asked = []
        publish_ota.shared_package_missing(True, lambda: asked.append(1) or "v4")
        publish_ota.shared_package_missing(False, lambda: asked.append(2) or "v4-time64")
        self.assertEqual(asked, [1], "the platform is read for a signed release only")


class Time64Branches(unittest.TestCase):
    """A v4-time64 build goes to its own branches and points v4 Hubs at it (VERSION_TIME64 on the
    v4 branch, update.sh follow_time64); a v4 build never goes there."""

    def test_branch_by_platform(self):
        self.assertEqual(publish_ota.ota_branch("4.1.0", "stable", "v4-time64"), "ota4-time64")
        self.assertEqual(publish_ota.ota_branch("4.1.0", "beta", "v4-time64"), "ota-beta-time64")
        self.assertEqual(publish_ota.ota_branch("4.1.0", "stable", "v4"), "ota4")
        publish_ota.check_ota_branch("4.1.0", "ota-beta-time64", "v4-time64")
        for branch, platform in (("ota4", "v4-time64"), ("ota-beta", "v4-time64"), ("ota4-time64", "v4"),
                                 ("ota-beta-time64", "v4")):
            with self.assertRaises(SystemExit, msg=(branch, platform)):
                publish_ota.check_ota_branch("4.1.0", branch, platform)

    def test_hubs_read_the_branches_the_script_writes(self):
        # update.sh and the programs' default source (ota_source.h, by the C library's time_t)
        import re
        import shutil
        sh = (REPO_DIR / "payload" / "scripts" / "update.sh").read_text()
        raw = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/"
        for var, branch in (("OTA_T64_STABLE", "ota4-time64"), ("OTA_T64_BETA", "ota-beta-time64"),
                            ("OTA_STABLE", "ota4"), ("OTA_BETA", "ota-beta")):
            self.assertIn(f'{var}="{raw}{branch}"', sh)
            self.assertTrue(branch in publish_ota.TIME64_POINTER or branch in publish_ota.TIME64_POINTER.values())
        cc = shutil.which("cc") or shutil.which("gcc")
        if not cc:
            self.skipTest("no C compiler")
        for flags, branch in ((["-D__UCLIBC_USE_TIME64__"], "ota4-time64"), ([], "ota4")):
            out = subprocess.run([cc, "-E", "-dM", "-x", "c", "-I", str(REPO_DIR / "payload" / "source"), *flags,
                                  "-include", "ota_source.h", os.devnull], capture_output=True, text=True, check=True)
            m = re.search(r'#define HARMONY_OTA_DEFAULT_URL "([^"]+)"', out.stdout)
            self.assertEqual(m.group(1), raw + branch, flags)

    def test_release_workflow_lets_the_script_pick_the_branch(self):
        text = (REPO_DIR / ".github" / "workflows" / "release.yml").read_text()
        step = text[text.index("- name: Publish to OTA Branch"):]
        step = step[:step.index("gh release upload")]
        self.assertNotIn("--branch", step)
        self.assertIn("--channel \"$CHANNEL\"", step)
        # the crossing input (off by default) reaches the script
        inputs = text[:text.index("permissions:")]
        crossing = inputs[inputs.index("      crossing:\n"):]
        self.assertIn("default: false", crossing[:crossing.index("type: boolean")])
        self.assertIn('[ "${{ github.event.inputs.crossing }}" = "true" ] && EXTRA="$EXTRA --crossing"', step)
        self.assertIn("$EXTRA", step[step.index("python scripts/publish_ota.py"):])

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.t = pathlib.Path(self.tmp.name)
        (self.t / "gitconfig").write_text("[user]\n\tname = t\n\temail = t@t\n")
        env = {"GIT_CONFIG_GLOBAL": str(self.t / "gitconfig"), "GIT_CONFIG_NOSYSTEM": "1"}
        p = mock.patch.dict(os.environ, env)
        p.start()
        self.addCleanup(p.stop)
        self.bare = self.t / "remote.git"
        subprocess.run(["git", "init", "-q", "--bare", str(self.bare)], check=True)

    def seed(self, branch: str, version: str, **files):
        w = self.t / f"w-{branch}"
        subprocess.run(["git", "init", "-q", "-b", branch, str(w)], check=True)
        (w / "VERSION").write_text(version + "\n")
        for name, text in files.items():
            (w / name).write_text(text + "\n")
        subprocess.run(["git", "-C", str(w), "add", "."], check=True)
        subprocess.run(["git", "-C", str(w), "commit", "-qm", "v"], check=True)
        subprocess.run(["git", "-C", str(w), "push", "-q", str(self.bare), branch], check=True)

    def show(self, ref: str) -> str:
        return subprocess.run(["git", "--git-dir", str(self.bare), "show", ref], capture_output=True,
                              text=True).stdout.strip()

    def tarball(self, version: str, platform: str, crossing=None) -> pathlib.Path:
        """A staging as release.yml leaves it; crossing None: one made before the choice (its
        release.json has no "crossing" key, as v4.0.0's)."""
        d = self.t / f"st-{version}"
        d.mkdir()
        (d / "manifest.json").write_text(json.dumps({"version": version, "platform": platform, "files": {}}))
        (d / "manifest.json.sig").write_text("ab" * 64 + "\n")
        (d / "VERSION").write_text(version + "\n")
        publish_ota.write_release_info(d, version, True, "beta", crossing)
        tb = self.t / f"ota-staging-v{version}.tar.gz"
        with tarfile.open(tb, "w:gz") as tar:
            for item in d.iterdir():
                tar.add(item, arcname=item.name)
        return tb

    def promote(self, tb: pathlib.Path):
        argv = ["publish_ota.py", "--promote", str(tb), "--push", "--remote", str(self.bare),
                "--v4-pointer-branch", "ota"]
        with mock.patch.object(publish_ota, "STAGING_DIR", self.t / "staging"), mock.patch.object(sys, "argv", argv):
            publish_ota.main()

    def test_promote_of_a_time64_release(self):
        self.seed("ota", "3.1.2")
        self.promote(self.tarball("4.0.1", "v4"))
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "")
        self.assertNotIn("crossing", json.loads(self.show("ota4:release.json")), "a v4 release has none")
        self.promote(self.tarball("4.1.0", "v4-time64", crossing=True))
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4-time64"), "4.1.0")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.1.0")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4"), "4.0.1", "the v4 release stays")
        self.assertEqual(self.show("ota:VERSION_V4"), "4.1.0", "v3 Hubs are pointed at the time64 release")
        self.assertEqual(self.show("ota:v4/VERSION"), "4.1.0")
        # a later v4 release keeps the pointer (CARRIED_FILES), and the v3 one never goes back
        self.promote(self.tarball("4.0.2", "v4"))
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.1.0")
        self.assertEqual(self.show("ota:VERSION_V4"), "4.1.0", "an older v4 release does not lower it")
        # the 4.2.0 promotion pushed ota4-time64, then its pointer push failed: the re-run writes it
        with mock.patch.object(publish_ota, "publish_pointer", side_effect=SystemExit("push failed")):
            with self.assertRaises(SystemExit):
                self.promote(self.tarball("4.2.0", "v4-time64", crossing=True))
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.1.0")
        self.promote(self.t / "ota-staging-v4.2.0.tar.gz")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.2.0")
        # the release push fails: no pointer to a release ota4-time64 does not hold (v4 Hubs would
        # try to cross to it), so the pointer goes after the release
        with mock.patch.object(publish_ota, "push_to_ota_branch", side_effect=SystemExit("push failed")):
            with self.assertRaises(SystemExit):
                self.promote(self.tarball("4.3.0", "v4-time64", crossing=True))
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.2.0", "pointer unchanged")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4-time64"), "4.2.0")

    def test_v3_pointer_from_the_first_time64_release(self):
        """The branches as v4.0.0 found them: ota with v3.1.2 and no pointer (the 4.0.0 betas were
        pre-releases only), ota4 with an older release. Its promotion points v3 Hubs at it."""
        self.seed("ota", "3.1.2")
        self.seed("ota4", "3.1.0")
        self.promote(self.tarball("4.0.0", "v4-time64", crossing=True))
        self.assertEqual(self.show("ota:VERSION_V4"), "4.0.0")
        self.assertEqual(self.show("ota:v4/VERSION"), "4.0.0")
        self.assertEqual(self.show("ota:VERSION"), "3.1.2", "v3 Hubs keep their release")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.0.0")
        # a re-run of the same promotion (the release is there): the pointers stay, nothing fails
        self.promote(self.t / "ota-staging-v4.0.0.tar.gz")
        self.assertEqual(self.show("ota:VERSION_V4"), "4.0.0")

    def release(self, version: str, *extra, platform: str = "v4-time64"):
        """release.yml's call: package (stubbed, with the real release.json), sign (stubbed), push,
        and the staging tarball that release-promote.yml later promotes."""
        def package(out, ver, ota_installable=True, channel="stable", crossing=None):
            out.mkdir(parents=True, exist_ok=True)
            (out / "VERSION").write_text(ver + "\n")
            (out / "manifest.json").write_text(json.dumps({"version": ver, "platform": platform, "files": {}}))
            (out / "manifest.json.sig").write_text("ab" * 64 + "\n")
            publish_ota.write_release_info(out, ver, ota_installable, channel, crossing)

        tb = self.t / f"ota-staging-v{version}.tar.gz"
        argv = ["publish_ota.py", "--version", version, "--push", "--remote", str(self.bare),
                "--staging-tarball", str(tb), *extra]
        with mock.patch.object(publish_ota, "STAGING_DIR", self.t / "staging"), mock.patch.object(sys, "argv", argv), \
                mock.patch.object(publish_ota, "build_platform", return_value=platform), \
                mock.patch.object(publish_ota, "package_ota", side_effect=package), \
                mock.patch.object(publish_ota, "sign_manifest", return_value=True):
            publish_ota.main()
        return tb

    def test_no_crossing_by_default_draft_then_promotion(self):
        """Without --crossing (release.yml's crossing input off, a tag push): the v4 branches lose
        VERSION_TIME64, on the beta channel and, after the promotion of the same staging, on
        stable; v3 Hubs are still pointed."""
        self.seed("ota", "3.1.2")
        self.seed("ota4", "3.1.0", VERSION_TIME64="4.0.0")
        self.seed("ota-beta", "4.0.0", VERSION_TIME64="4.0.0")
        removal = mock.patch.object(publish_ota, "remove_time64_pointer", wraps=publish_ota.remove_time64_pointer)
        with removal as removed:
            tb = self.release("4.0.1", "--channel", "beta")
        self.assertEqual(removed.call_count, 1, "removed once, before the release push")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota-beta-time64"), "4.0.1")
        self.assertEqual(self.show("ota-beta:VERSION_TIME64"), "", "no crossing on beta: pointer removed")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota-beta"), "4.0.0", "the rest stays")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.0.0", "a draft leaves the stable branch")
        rel = json.loads(self.show("ota-beta-time64:release.json"))
        self.assertIs(rel["crossing"], False)
        self.assertEqual(rel["channel"], "beta")
        with removal as removed:
            self.promote(tb)
        self.assertEqual(removed.call_count, 1)
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4-time64"), "4.0.1")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "", "the promotion keeps the choice")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4"), "3.1.0", "the rest stays")
        rel = json.loads(self.show("ota4-time64:release.json"))
        self.assertIs(rel["crossing"], False)
        self.assertEqual(rel["channel"], "stable")
        self.assertIs(rel["ota_installable"], True, "Hubs on 4.0.0 install it online")
        self.assertEqual(self.show("ota:VERSION_V4"), "4.0.1", "v3 Hubs are still told")
        # a re-run of the promotion (the release is there) does not bring it back, and removes
        # one that came back meanwhile
        self.promote(tb)
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "")
        publish_ota.publish_pointer("4.0.0", str(self.bare), "ota4", ("VERSION_TIME64",))
        self.promote(tb)
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "", "the re-run removes it")

    def test_failed_v3_pointer_leaves_no_crossing(self):
        """Without --crossing the pointer goes before the release push, so whatever fails after it
        (VERSION_V4, the network) leaves no pointer to the new release (follow_time64 and apply
        would cross)."""
        self.seed("ota", "3.1.2")
        self.seed("ota4", "3.1.0", VERSION_TIME64="4.0.0")
        with mock.patch.object(publish_ota, "publish_pointers", side_effect=SystemExit("push failed")):
            with self.assertRaises(SystemExit):
                self.release("4.0.1", "--v4-pointer-branch", "ota")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4-time64"), "4.0.1")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "", "removed before the release went out")
        # the promotion path the same way
        self.seed("ota-beta", "4.0.0")
        tb = self.release("4.0.2", "--channel", "beta")
        publish_ota.publish_pointer("4.0.0", str(self.bare), "ota4", ("VERSION_TIME64",))
        with mock.patch.object(publish_ota, "publish_pointers", side_effect=SystemExit("push failed")):
            with self.assertRaises(SystemExit):
                self.promote(tb)
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4-time64"), "4.0.2")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "")

    def test_promote_with_crossing_on_the_command_line(self):
        """A staging made without the choice (no release.json) is promoted without the crossing;
        by hand with --crossing it gets one, also on a re-run of a promotion made without."""
        self.seed("ota", "3.1.2")
        self.seed("ota4", "3.1.0", VERSION_TIME64="4.0.0")

        def promote(tb, *extra):
            argv = ["publish_ota.py", "--promote", str(tb), "--push", "--remote", str(self.bare),
                    "--v4-pointer-branch", "ota", *extra]
            with mock.patch.object(publish_ota, "STAGING_DIR", self.t / "staging"), \
                    mock.patch.object(sys, "argv", argv):
                publish_ota.main()

        tb = self.tarball("4.0.1", "v4-time64")
        promote(tb)
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "", "no choice: no crossing")
        self.assertIs(json.loads(self.show("ota4-time64:release.json"))["crossing"], False)
        promote(tb, "--crossing")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.0.1", "the re-run writes it")
        promote(self.tarball("4.0.2", "v4-time64", crossing=False), "--crossing")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.0.2")
        self.assertIs(json.loads(self.show("ota4-time64:release.json"))["crossing"], True)

    def test_unreadable_staging_notice_stops_the_promotion(self):
        self.seed("ota4", "3.1.0")
        tb = self.tarball("4.0.1", "v4-time64")
        d = self.t / "bad"
        with tarfile.open(tb) as tar:
            tar.extractall(d, filter="data")
        (d / "release.json").write_text("{not json")
        with tarfile.open(tb, "w:gz") as tar:
            for item in d.iterdir():
                tar.add(item, arcname=item.name)
        with self.assertRaises(SystemExit) as cm:
            self.promote(tb)
        self.assertIn("does not parse", str(cm.exception))
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4-time64"), "", "nothing published")

    def test_v3_pointer_rules(self):
        """VERSION_V4 only from a stable v4 branch, and a pointer that is no version is written over."""
        self.seed("ota", "3.1.2", VERSION_V4="<html>")
        self.seed("ota-beta", "4.0.0")
        self.seed("ota4", "3.1.0")
        self.release("4.0.1", "--channel", "beta", "--v4-pointer-branch", "ota")
        self.assertEqual(self.show("ota:VERSION_V4"), "<html>", "a beta release never writes it")
        self.release("4.0.1", "--v4-pointer-branch", "ota")
        self.assertEqual(self.show("ota:VERSION_V4"), "4.0.1", "not a version: written over")

    def test_crossing_ignored_for_a_v4_build(self):
        """A v4 build has no crossing: with or without the option it keeps the pointer of the
        time64 release (CARRIED_FILES), and release.json says nothing."""
        self.seed("ota", "3.1.2")
        self.seed("ota4", "4.0.0", VERSION_TIME64="4.0.0")
        self.release("4.0.1", "--crossing", platform="v4")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4"), "4.0.1")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.0.0", "carried, not written")
        self.assertNotIn("crossing", json.loads(self.show("ota4:release.json")))
        tb = self.release("4.0.2", platform="v4")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.0.0", "carried, not removed")
        self.assertNotIn("crossing", json.loads(self.show("ota4:release.json")))
        self.promote(tb)
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.0.0", "a re-run does not remove it")

    def test_crossing_with_the_option(self):
        """--crossing (release.yml's crossing input): the release points v4 Hubs at itself, and
        release.json says so for the promotion."""
        self.seed("ota4", "3.1.0", VERSION_TIME64="4.0.0")
        self.release("4.0.1", "--crossing")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.0.1")
        self.assertIs(json.loads(self.show("ota4-time64:release.json"))["crossing"], True)
        # the VERSION_V4 push fails after the release went out: the crossing is there as chosen
        self.seed("ota", "3.1.2")
        with mock.patch.object(publish_ota, "publish_v4_pointer", side_effect=SystemExit("push failed")):
            with self.assertRaises(SystemExit):
                self.release("4.0.2", "--crossing", "--v4-pointer-branch", "ota")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.0.2")
        # it names what its time64 branch holds, also when that is lower (not newer-only):
        # update.sh check offers the pointer's version
        publish_ota.publish_pointer("4.2.0", str(self.bare), "ota4", ("VERSION_TIME64",))
        self.release("4.0.3", "--crossing")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.0.3")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4-time64"), "4.0.3")

    def test_beta_of_a_time64_build(self):
        self.seed("ota-beta", "4.0.1")

        def package(out, version, **_):
            out.mkdir(parents=True, exist_ok=True)
            (out / "VERSION").write_text(version + "\n")

        argv = ["publish_ota.py", "--version", "4.1.0", "--channel", "beta", "--crossing", "--push", "--remote",
                str(self.bare)]
        with mock.patch.object(publish_ota, "STAGING_DIR", self.t / "staging"), mock.patch.object(sys, "argv", argv), \
                mock.patch.object(publish_ota, "build_platform", return_value="v4-time64"), \
                mock.patch.object(publish_ota, "package_ota", side_effect=package), \
                mock.patch.object(publish_ota, "sign_manifest", return_value=True):
            publish_ota.main()
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota-beta-time64"), "4.1.0")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota-beta"), "4.0.1")
        self.assertEqual(self.show("ota-beta:VERSION_TIME64"), "4.1.0")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "", "a beta never points the stable branch")


if __name__ == "__main__":
    unittest.main()
