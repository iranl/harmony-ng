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
        raw = "https://raw.githubusercontent.com/iranl/harmony-ng/"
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

    def seed(self, branch: str, version: str):
        w = self.t / f"w-{branch}"
        subprocess.run(["git", "init", "-q", "-b", branch, str(w)], check=True)
        (w / "VERSION").write_text(version + "\n")
        subprocess.run(["git", "-C", str(w), "add", "."], check=True)
        subprocess.run(["git", "-C", str(w), "commit", "-qm", "v"], check=True)
        subprocess.run(["git", "-C", str(w), "push", "-q", str(self.bare), branch], check=True)

    def show(self, ref: str) -> str:
        return subprocess.run(["git", "--git-dir", str(self.bare), "show", ref], capture_output=True,
                              text=True).stdout.strip()

    def tarball(self, version: str, platform: str) -> pathlib.Path:
        d = self.t / f"st-{version}"
        d.mkdir()
        (d / "manifest.json").write_text(json.dumps({"version": version, "platform": platform, "files": {}}))
        (d / "manifest.json.sig").write_text("ab" * 64 + "\n")
        (d / "VERSION").write_text(version + "\n")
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
        self.promote(self.tarball("4.1.0", "v4-time64"))
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4-time64"), "4.1.0")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.1.0")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4"), "4.0.1", "the v4 release stays")
        self.assertEqual(self.show("ota:VERSION_V4"), "4.0.1", "v3 Hubs keep the v4 pointer")
        # a later v4 release keeps the pointer (CARRIED_FILES)
        self.promote(self.tarball("4.0.2", "v4"))
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.1.0")
        # the 4.2.0 promotion pushed ota4-time64, then its pointer push failed: the re-run writes it
        with mock.patch.object(publish_ota, "publish_pointer", side_effect=SystemExit("push failed")):
            with self.assertRaises(SystemExit):
                self.promote(self.tarball("4.2.0", "v4-time64"))
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.1.0")
        self.promote(self.t / "ota-staging-v4.2.0.tar.gz")
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.2.0")
        # the release push fails: no pointer to a release ota4-time64 does not hold (v4 Hubs would
        # try to cross to it), so the pointer goes after the release
        with mock.patch.object(publish_ota, "push_to_ota_branch", side_effect=SystemExit("push failed")):
            with self.assertRaises(SystemExit):
                self.promote(self.tarball("4.3.0", "v4-time64"))
        self.assertEqual(self.show("ota4:VERSION_TIME64"), "4.2.0", "pointer unchanged")
        self.assertEqual(publish_ota.branch_version(str(self.bare), "ota4-time64"), "4.2.0")

    def test_beta_of_a_time64_build(self):
        self.seed("ota-beta", "4.0.1")

        def package(out, version, **_):
            out.mkdir(parents=True, exist_ok=True)
            (out / "VERSION").write_text(version + "\n")

        argv = ["publish_ota.py", "--version", "4.1.0", "--channel", "beta", "--push", "--remote", str(self.bare)]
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
