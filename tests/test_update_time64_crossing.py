#!/usr/bin/env python3
"""The crossing from platform v4 (uClibc-ng 1.0.24) to v4-time64 (1.0.59, 64-bit time_t): the
release that every Hub installs before it can cross.

- update.sh platform_guard: another platform's package only with the Linux 6.18 system image
  (K6=1); then its programs are staged (STAGE) and not installed.
- "update.sh apply" in the sandbox of tests/test_update_kernel6.py (DoApplyKernel6), as a v4 Hub
  on Linux 6.18, with a signed v4-time64 manifest: the programs go to /cache/kernel6/stage with
  the platform mark written last, the scripts and the web UI are installed, the root file system
  is staged and the kernel written, the Hub restarts. A failed kernel write drops the stage; a
  package without the system image is refused with nothing changed; an update of the same
  platform records /data/harmony/platform.
- update.sh follow_time64: the time64 branch named by VERSION_TIME64 on the v4 branch, when newer,
  and only from the newest release of the v4 branch.
- build/kernel6/rc.sh: the staged programs take their place only on a root file system of their
  platform; otherwise the version the old programs are is recorded again.
- payload/scripts/init.sh: no daemon when /data/harmony/platform and the root file system's differ.
"""

from __future__ import annotations

import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import test_update_apply as tua  # noqa: E402
import test_update_kernel6 as tuk  # noqa: E402

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "update.sh"
RC_SH = REPO_DIR / "build" / "kernel6" / "rc.sh"
INIT_SH = REPO_DIR / "payload" / "scripts" / "init.sh"

STAGED = ["hub_util", "hub_daemon", "hub_rf", "hub_btstack"]


def function_text(path: pathlib.Path, name: str) -> str:
    m = re.search(rf"^{name}\(\) \{{\n.*?^\}}\n", path.read_text(), re.S | re.M)
    assert m, name
    return m.group(0)


def rc_stage_script(root: pathlib.Path) -> pathlib.Path:
    """The stage block of build/kernel6/rc.sh, alone, with its paths under root"""
    block = re.search(r"^    S=/cache/kernel6/stage\n.*?^    if \[ \$RESCUE = 0 \] && \[ -d \$S \].*?^    fi\n", RC_SH.read_text(),
                      re.S | re.M).group(0)
    block = (block.replace("/cache/", f"{root}/cache/").replace("/data/", f"{root}/data/").replace("/rom/", f"{root}/rom/")
             .replace("/etc/harmony_version", f"{root}/etc/harmony_version"))
    script = root / "rc.sh"
    script.write_text('up() { echo "rc.sh: $*"; }\nRESCUE=${RESCUE:-0}\n' + block)
    return script


def boot_rc(root: pathlib.Path, rescue: str = "0") -> str:
    return subprocess.run(["sh", str(rc_stage_script(root))], capture_output=True, text=True, timeout=30,
                          env=dict(os.environ, RESCUE=rescue)).stdout


class PlatformGuard(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        (self.root / "tmpdir").mkdir()
        (self.root / "harness.sh").write_text(
            "TMPDIR=tmpdir\nSTAGE_DIR=stage\nLOCAL_VER=4.0.0\n" + function_text(SCRIPT, "platform_guard")
            + 'platform_guard\necho "rc=$? stage=$STAGE new=$NEW_PLATFORM"\n')

    def run_guard(self, manifest: str, rom: str, k6: str) -> str:
        (self.root / "tmpdir/manifest.json").write_text(manifest)
        e = dict(os.environ, PATH="/usr/bin:/bin", K6=k6, ROM_PLATFORM=rom)
        return subprocess.run(["sh", "harness.sh"], cwd=str(self.root), env=e, capture_output=True, text=True,
                              timeout=30).stdout

    def test_same_platform_installs_in_place(self):
        out = self.run_guard('{"platform": "v4"}', "v4", "0")
        self.assertIn("rc=0 stage= new=v4", out)
        self.assertFalse((self.root / "stage").exists())

    def test_no_field_is_v4(self):
        self.assertIn("rc=0 stage= new=v4", self.run_guard('{"files": {}}', "v4", "0"))

    def test_other_platform_without_system_image_refused(self):
        out = self.run_guard('{"platform": "v4-time64"}', "v4", "0")
        self.assertIn("rc=1", out)
        self.assertIn("nothing was changed", out)
        self.assertFalse((self.root / "stage").exists())

    def test_other_platform_with_system_image_is_staged(self):
        out = self.run_guard('{"platform": "v4-time64"}', "v4", "1")
        self.assertIn("rc=0 stage=stage.new new=v4-time64", out)
        self.assertEqual((self.root / "stage.new/prev_version").read_text().strip(), "4.0.0")
        self.assertTrue((self.root / "stage.new/bin").is_dir())
        self.assertFalse((self.root / "stage.new/platform").exists(), "the mark is written once the set is whole")
        self.assertFalse((self.root / "stage").exists(), "built beside a pending stage (stage_commit)")

    def test_v4_package_on_a_time64_root_refused(self):
        self.assertIn("rc=1", self.run_guard('{"platform": "v4", "files": {}}', "v4-time64", "0"))


class ApplyCrossing(unittest.TestCase):
    """A v4 Hub on Linux 6.18 (no /rom marker: v4) given a signed v4-time64 release, in the sandbox
    of DoApplyKernel6 (its set-up and helpers, not its tests)"""

    tearDown = tuk.DoApplyKernel6.tearDown
    apply = tuk.DoApplyKernel6.apply
    fail_twice = tuk.DoApplyKernel6.fail_twice

    def setUp(self):
        tuk.DoApplyKernel6.setUp(self)
        # a crossing writes the kernel with the installed (old) hub_util: the new one is staged
        self.u.write(self.u.data / "bin/hub_util", tuk.K6_HUB_UTIL.replace("@ROOT@", str(self.root)) + "# old\n", 0o755)
        self.serve_platform("v4-time64")
        self.stage = self.root / "cache/kernel6/stage"

    def serve_platform(self, platform: str, kernel6: bool = True, version: str = tua.NEW_VER) -> None:
        k6 = ('"kernel6/harmony-hub-flash.uImage": {}, "kernel6/harmony-hub-rootfs.sqfs": {}' if kernel6 else "")
        self.u.write(self.root / "serve/manifest.json",
                     f'{{"version": "{version}", "platform": "{platform}", "files": {{{k6}}}}}\n')

    def staged(self) -> dict[str, str]:
        return {str(f.relative_to(self.stage)): f.read_text() for f in sorted(self.stage.rglob("*")) if f.is_file()}

    def old(self, b: str) -> str:
        return (self.u.data / "bin" / b).read_text()

    def test_programs_staged_not_installed(self):
        before = {b: self.old(b) for b in STAGED}
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertIn("Crossing from platform v4 to v4-time64", a.stdout)
        for b in STAGED:
            self.assertEqual(self.old(b), before[b], f"{b} stays the old one until the new root boots")
            self.assertEqual((self.stage / "bin" / b).read_text(), self.u.new_files[f"bin/{b}"], b)
        self.assertEqual((self.stage / "platform").read_text().strip(), "v4-time64")
        self.assertEqual((self.stage / "prev_version").read_text().strip(), tua.OLD_VER)
        self.assertFalse((self.stage / "bin/dropbearmulti").exists(), "the new root brings its SSH server")
        self.assertFalse((self.stage / "bin/busybox").exists(), "and its BusyBox")
        self.assertNotEqual((self.root / "cache/bin/busybox").read_text(), self.u.new_files["bin/busybox"])
        # the platform-neutral files are installed
        self.assertEqual((self.u.data / "init.sh").read_text(), self.u.new_files["scripts/init.sh"])
        self.assertEqual((self.u.data / "cacert.pem").read_text(), "new ca\n")
        self.assertEqual(self.u.version(), tua.NEW_VER)
        self.assertFalse((self.u.data / "platform").exists(), "rc.sh writes it when the programs are in place")
        self.assertTrue((self.root / "cache/kernel6/rootfs.sqfs").exists())
        self.assertIn("safe_reboot.sh", self.u.restarted(), "the new root file system needs a reboot")

    def test_failed_kernel_write_drops_the_stage(self):
        before = {b: self.old(b) for b in STAGED}
        a = self.fail_twice()
        self.assertNotEqual(a.returncode, 0)
        self.assertFalse(self.stage.exists(), "staged programs never run under the old root file system")
        for b in STAGED:
            self.assertEqual(self.old(b), before[b], b)
        self.assertEqual(self.u.version(), tua.OLD_VER)
        self.assertIn("init.sh restart", self.u.restarted())

    def test_without_system_image_nothing_changes(self):
        self.serve_platform("v4-time64", kernel6=False)
        before = self.u.installed()
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertIn("carries no Linux 6.18 system image", a.stdout)
        self.assertEqual(self.u.installed(), before)
        self.assertEqual(self.u.version(), tua.OLD_VER)
        self.assertFalse(self.stage.exists())

    def test_package_that_cannot_be_installed_leaves_no_stage(self):
        self.u.write(self.root / "serve/hub_ota.tar.gz", "not a package")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertIn("needs it", a.stdout)
        self.assertFalse(self.stage.exists())
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs").exists())
        self.assertEqual(self.u.version(), tua.OLD_VER)

    def test_kill_during_the_kernel_write_drops_the_stage(self):
        """The apply subshell killed with -9 while the (old) hub_util writes the kernel:
        kernel6_killed drops the root file system and the stage with it"""
        r = self.root
        self.u.write(self.u.data / "bin/hub_util", (
            "#!/bin/sh\n"
            "case \"$1\" in\n"
            "  ota-verify) [ $# -eq 3 ] && sed -n 's/.*\"version\": *\"\\([^\"]*\\)\".*/\\1/p' \"$2\"; exit 0 ;;\n"
            f"  flash-image) while [ ! -s '{r}/tmp/harmony_kernel_step' ]; do /bin/sleep 0.01; done\n"
            "    kill -9 $PPID; /bin/sleep 0.2; exit 1 ;;\n"
            "esac\nexit 1\n"), 0o755)
        self.u.write(r / "fakebin/sleep", "#!/bin/sh\nexec /bin/sleep 0.05\n", 0o755)
        a = self.apply()
        self.assertEqual(a.returncode, 137, a.stdout + a.stderr)
        self.assertIn("stopped during the kernel write", a.stdout)
        self.assertFalse((r / "cache/kernel6/rootfs.sqfs").exists())
        self.assertFalse(self.stage.exists(), "no stage without its root file system")
        self.assertFalse(pathlib.Path(f"{self.stage}.new").exists())

    def test_pending_crossing_keeps_its_stage(self):
        """A crossing applied, the Hub not restarted yet: a second apply refused as not newer, or
        one that fails after the platform check (the package cannot be unpacked), leaves the
        pending root file system with its stage"""
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        staged = self.staged()
        self.assertIn("platform", staged)
        root = (self.root / "cache/kernel6/rootfs.sqfs").read_text()
        again = self.apply()
        self.assertNotEqual(again.returncode, 0)
        self.assertEqual(self.staged(), staged, "refused as not newer: the stage stays")
        self.serve_platform("v4-time64", version="2.9.10")
        self.u.write(self.root / "serve/hub_ota.tar.gz", "not a package")
        b = self.apply()
        self.assertNotEqual(b.returncode, 0)
        self.assertIn("Crossing from platform v4 to v4-time64", b.stdout, "it got past the platform check")
        self.assertEqual(self.staged(), staged, "the pending root keeps its programs")
        self.assertEqual((self.root / "cache/kernel6/rootfs.sqfs").read_text(), root)
        self.assertFalse(pathlib.Path(f"{self.stage}.new").exists())

    def test_update_of_the_running_platform_drops_a_pending_stage(self):
        """A crossing pending, then an update of the running platform (v4) with its own root file
        system: that root replaces the pending one, and the stage goes with it (rc.sh would put
        back the old version over the new one)"""
        self.assertEqual(self.apply().returncode, 0)
        self.assertTrue(self.stage.exists())
        self.serve_platform("v4", version="2.9.10")
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertFalse(self.stage.exists())
        self.assertEqual(self.u.version(), "2.9.10")

    def test_an_old_unfinished_stage_is_not_reused(self):
        leftover = pathlib.Path(f"{self.stage}.new")
        (leftover / "bin").mkdir(parents=True)
        (leftover / "bin/hub_stale").write_text("from an earlier run\n")
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertNotIn("bin/hub_stale", self.staged())
        self.assertFalse(leftover.exists())

    # A fake mv that stops the run at one of apply_kernel6's two renames: CUT_AT=root (the root
    # file system) or stage (stage.new to stage). It first copies /cache/kernel6 to snap (what a
    # power cut there would leave), then kills the shell that runs it (as an OOM kill).
    def cut_at(self, at: str) -> tuple[subprocess.CompletedProcess, pathlib.Path]:
        r = self.root
        snap = r / f"snap_{at}"
        self.u.write(r / "fakebin/mv", (
            "#!/bin/sh\n"
            "cut=\n"
            'case "$2" in\n'
            '  *rootfs.sqfs.new) case "$3" in *rootfs.sqfs) [ "$CUT_AT" = root ] && cut=1 ;; esac ;;\n'
            '  *stage.new) case "$3" in */stage) [ "$CUT_AT" = stage ] && cut=1 ;; esac ;;\n'
            "esac\n"
            f'if [ -n "$cut" ]; then cp -a "{r}/cache/kernel6" "{snap}"; kill -9 $PPID; /bin/sleep 1; exit 1; fi\n'
            'exec /bin/mv "$@"\n'), 0o755)
        (r / "tmp/restarted").unlink(missing_ok=True)
        a = self.u.run_apply(extra_env={"CUT_AT": at})
        (r / "fakebin/mv").unlink()
        self.assertTrue(snap.is_dir(), f"the run never reached the {at} rename: {a.stdout}{a.stderr}")
        return a, snap

    def assert_root_has_its_stage(self, kernel6: pathlib.Path, where: str) -> None:
        """A staged v4-time64 root file system always has its programs beside it: stage, or
        stage.old when a cut stage_commit left only that (rc.sh puts it back)"""
        if (kernel6 / "rootfs.sqfs").exists():
            stage = kernel6 / "stage" if (kernel6 / "stage").is_dir() else kernel6 / "stage.old"
            self.assertEqual((stage / "platform").read_text().strip() if (stage / "platform").exists()
                             else None, "v4-time64", f"{where}: a v4-time64 root without its programs")
            self.assertEqual((stage / "prev_version").read_text().strip(), tua.OLD_VER, where)

    def test_cut_between_the_renames_never_leaves_a_root_without_its_stage(self):
        """The stage takes its place before the root file system: a kill or a power cut at either
        rename leaves the old root with the new stage (the old root's rc.sh drops it) or the new
        root with its stage, never a v4-time64 root whose programs are gone"""
        for at in ("stage", "root"):
            with self.subTest(cut=at):
                a, snap = self.cut_at(at)
                self.assertNotEqual(a.returncode, 0)
                self.assert_root_has_its_stage(snap, f"power cut at the {at} rename")
                self.assert_root_has_its_stage(self.root / "cache/kernel6", f"kill at the {at} rename")
                # the kill: nothing pending is left, the old programs stay
                self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs").exists())
                self.assertFalse(self.stage.exists())
                self.assertFalse(pathlib.Path(f"{self.stage}.new").exists())
                self.assertNotEqual(self.old("hub_daemon"), self.u.new_files["bin/hub_daemon"])

    def test_cut_while_replacing_a_pending_crossing(self):
        """A crossing pending, a newer one applied and cut at either rename: the pending root
        (or the newer one) still has a stage of its platform, recorded against the programs that run"""
        self.assertEqual(self.apply().returncode, 0)
        self.serve_platform("v4-time64", version="2.9.10")
        self.u.write(self.root / "serve/kernel6/harmony-hub-rootfs.sqfs", "S" * 4096)
        for at in ("stage", "root"):
            with self.subTest(cut=at):
                a, snap = self.cut_at(at)
                self.assertNotEqual(a.returncode, 0)
                self.assert_root_has_its_stage(snap, f"power cut at the {at} rename")
                self.assert_root_has_its_stage(self.root / "cache/kernel6", f"kill at the {at} rename")

    def test_crossing_order_stage_before_root(self):
        """apply_kernel6 of a crossing: stage_commit before the root file system's rename; for the
        running platform after it"""
        body = function_text(SCRIPT, "apply_kernel6")
        commit = body.index('if [ -n "$STAGE" ] && ! stage_commit')
        root_mv = body.index("mv -f /cache/kernel6/rootfs.sqfs.new /cache/kernel6/rootfs.sqfs")
        after = body.index('if [ -z "$STAGE" ]; then\n    stage_commit')
        self.assertLess(commit, root_mv)
        self.assertLess(root_mv, after)

    def test_stage_that_cannot_be_put_in_place_writes_no_kernel(self):
        r = self.root
        self.u.write(r / "fakebin/mv", (
            '#!/bin/sh\ncase "$2" in *stage.new) case "$3" in */stage) exit 1 ;; esac ;; esac\nexec /bin/mv "$@"\n'), 0o755)
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertIn("staged programs could not be put beside the root file system", a.stdout)
        self.assertFalse((r / "cache/kernel6/rootfs.sqfs").exists())
        self.assertFalse(self.stage.exists())
        self.assertFalse(pathlib.Path(f"{self.stage}.new").exists())
        log = (r / "flash_calls").read_text() if (r / "flash_calls").exists() else ""
        self.assertNotIn("flash-image", log)
        self.assertNotIn("safe_reboot.sh", self.u.restarted())

    def test_replaced_crossing_keeps_the_version_to_go_back_to(self):
        """Two crossings before the restart: the stage of the second records the programs that
        run (2.4.2 and its development build mark), not the first crossing's version"""
        mark = "version=2.4.2.7\nchannel=pr:416\nsha=" + "a" * 40 + "\n"
        (self.u.data / "installed_build").write_text(mark)
        self.assertEqual(self.apply().returncode, 0)
        self.assertEqual(self.u.version(), tua.NEW_VER)
        self.serve_platform("v4-time64", version="2.9.10")
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertEqual((self.stage / "prev_version").read_text().strip(), tua.OLD_VER)
        self.assertEqual((self.stage / "prev_installed_build").read_text(), mark)
        # the new root refused: the old version and its mark come back
        boot_rc(self.root)
        self.assertEqual(self.u.version(), tua.OLD_VER)
        self.assertEqual((self.u.data / "installed_build").read_text(), mark)

    def test_refused_root_after_a_full_apply(self):
        """A full apply, then the boot on a root that is not v4-time64: with a development build
        mark before the crossing it comes back; without one, a mark the crossing wrote goes"""
        for before in ("version=2.4.2.7\nchannel=pr:416\nsha=" + "a" * 40 + "\n", None):
            with self.subTest(installed_build=bool(before)):
                ib = self.u.data / "installed_build"
                (self.u.data / "VERSION").write_text(tua.OLD_VER + "\n")
                ib.unlink(missing_ok=True)
                if before:
                    ib.write_text(before)
                a = self.apply()
                self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
                self.assertEqual((self.stage / "prev_installed_build").exists(), bool(before))
                # what a crossing on a development channel writes (here: a release, so write it)
                ib.write_text("version=2.9.9.3\nchannel=pr:367\nsha=" + "b" * 40 + "\n")
                out = boot_rc(self.root)
                self.assertIn("not installed", out)
                self.assertEqual(self.u.version(), tua.OLD_VER)
                if before:
                    self.assertEqual(ib.read_text(), before)
                else:
                    self.assertFalse(ib.exists(), "the refused crossing's development build mark stayed")
                (self.root / "cache/kernel6/rootfs.sqfs").unlink(missing_ok=True)

    MARK = "version=2.4.2.7\nchannel=pr:416\nsha=" + "a" * 40 + "\n"

    def record(self) -> tuple:
        ib = self.u.data / "installed_build"
        rv = self.u.data / "remote_ui.version"
        return (self.u.version(), rv.read_text().strip() if rv.exists() else None,
                ib.read_text() if ib.exists() else None)

    def pending_crossing(self) -> None:
        """2.9.9 crossed from 2.4.2 (a development build mark), the Hub not restarted; 2.9.10 served"""
        (self.u.data / "installed_build").write_text(self.MARK)
        (self.u.data / "remote_ui.version").write_text(tua.OLD_VER + "\n")
        self.assertEqual(self.apply().returncode, 0)
        self.assertEqual(self.u.version(), tua.NEW_VER)
        self.serve_platform("v4-time64", version="2.9.10")

    def kill_in_kernel_write(self) -> None:
        r = self.root
        self.u.write(self.u.data / "bin/hub_util", (
            "#!/bin/sh\n"
            "case \"$1\" in\n"
            "  ota-verify) [ $# -eq 3 ] && sed -n 's/.*\"version\": *\"\\([^\"]*\\)\".*/\\1/p' \"$2\"; exit 0 ;;\n"
            f"  flash-image) while [ ! -s '{r}/tmp/harmony_kernel_step' ]; do /bin/sleep 0.01; done\n"
            "    kill -9 $PPID; /bin/sleep 0.2; exit 1 ;;\n"
            "esac\nexit 1\n"), 0o755)
        self.u.write(r / "fakebin/sleep", "#!/bin/sh\nexec /bin/sleep 0.05\n", 0o755)

    def test_failed_replacing_crossing_puts_the_record_back(self):
        """A crossing pending, a newer one fails and drops it with its root file system: the
        programs that run are 2.4.2 again, and so are VERSION, remote_ui.version and the mark"""
        def mv_fails(target):
            def spoil():
                self.u.write(self.root / "fakebin/mv", (
                    f'#!/bin/sh\ncase "$3" in */{target}) case "$2" in *.new) exit 1 ;; esac ;; esac\nexec /bin/mv "$@"\n'), 0o755)
            return spoil
        cases = (("stage_commit fails", mv_fails("stage")),
                 ("root rename fails", mv_fails("rootfs.sqfs")),
                 ("flash-image refuses twice", lambda: (self.root / "flash_rc3").write_text("")),
                 ("killed in the kernel write", self.kill_in_kernel_write))
        for name, spoil in cases:
            with self.subTest(name):
                self.tearDown()
                self.setUp()
                self.pending_crossing()
                spoil()
                a = self.apply()
                self.assertNotEqual(a.returncode, 0, a.stdout)
                self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs").exists())
                self.assertFalse(self.stage.exists())
                self.assertEqual(self.record(), (tua.OLD_VER, tua.OLD_VER, self.MARK))
                for f in ("fakebin/mv", "flash_rc3"):
                    (self.root / f).unlink(missing_ok=True)
                boot_rc(self.root)
                self.assertEqual(self.record(), (tua.OLD_VER, tua.OLD_VER, self.MARK), "after the boot")

    def test_failed_first_crossing_keeps_the_record(self):
        """The same failure without a pending crossing: nothing was recorded, nothing changes"""
        (self.u.data / "installed_build").write_text(self.MARK)
        (self.u.data / "remote_ui.version").write_text(tua.OLD_VER + "\n")
        (self.root / "flash_rc3").write_text("")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertEqual(self.record(), (tua.OLD_VER, tua.OLD_VER, self.MARK))

    def test_update_stopped_inside_stage_commit(self):
        """update.sh stopped as a whole between its stage_commit renames (stage.old and stage.new,
        no stage; the parent has no trap): the next apply finds the pending stage again and records
        2.4.2 and the mark, not the pending crossing's version"""
        self.pending_crossing()
        self.stage.rename(f"{self.stage}.old")
        pathlib.Path(f"{self.stage}.new/bin").mkdir(parents=True)
        self.serve_platform("v4-time64", version="2.9.11")
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertEqual((self.stage / "prev_version").read_text().strip(), tua.OLD_VER)
        self.assertEqual((self.stage / "prev_installed_build").read_text(), self.MARK)
        self.assertFalse(pathlib.Path(f"{self.stage}.old").exists())
        body = function_text(SCRIPT, "apply_locked")
        self.assertLess(body.index("stage_recover"), body.index("( do_apply )"))

    def test_superseded_pending_stage_keeps_the_new_record(self):
        """A crossing pending, then an update of the running platform killed right after its root
        rename: the time64 stage beside the new v4 root is marked superseded, and rc.sh drops it
        without putting back 2.4.2 (the programs in place are the v4 update's)"""
        self.pending_crossing()
        self.serve_platform("v4", version="2.9.10")
        self.u.write(self.root / "fakebin/mv", (
            '#!/bin/sh\n/bin/mv "$@"; rc=$?\n'
            'case "$2" in *rootfs.sqfs.new) case "$3" in *rootfs.sqfs) kill -9 $PPID; /bin/sleep 1 ;; esac ;; esac\n'
            'exit $rc\n'), 0o755)
        a = self.apply()
        (self.root / "fakebin/mv").unlink()
        self.assertNotEqual(a.returncode, 0)
        self.assertTrue((self.root / "cache/kernel6/rootfs.sqfs").exists())
        self.assertTrue((self.stage / "superseded").exists())
        self.assertEqual(self.old("hub_daemon"), self.u.new_files["bin/hub_daemon"], "the v4 update's programs")
        before = self.record()
        out = boot_rc(self.root)
        self.assertIn("not installed", out)
        self.assertFalse(self.stage.exists())
        self.assertEqual(self.record(), before, "a superseded record is not put back")
        self.assertNotEqual(self.u.version(), tua.OLD_VER)

    def test_failed_update_of_the_running_platform_does_not_put_back_a_superseded_record(self):
        """A crossing pending, then a v4 update whose root rename fails: the pending crossing goes,
        but its record is not put back (the programs in place are the v4 update's)"""
        self.pending_crossing()
        self.serve_platform("v4", version="2.9.10")
        before = self.record()
        self.u.write(self.root / "fakebin/mv", (
            '#!/bin/sh\ncase "$3" in */rootfs.sqfs) case "$2" in *.new) exit 1 ;; esac ;; esac\nexec /bin/mv "$@"\n'), 0o755)
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertFalse(self.stage.exists())
        self.assertEqual(self.record(), before)

    def kill_after_root_rename(self) -> subprocess.CompletedProcess:
        self.u.write(self.root / "fakebin/mv", (
            '#!/bin/sh\n/bin/mv "$@"; rc=$?\n'
            'case "$2" in *rootfs.sqfs.new) case "$3" in *rootfs.sqfs) kill -9 $PPID; /bin/sleep 1 ;; esac ;; esac\n'
            'exit $rc\n'), 0o755)
        a = self.apply()
        (self.root / "fakebin/mv").unlink()
        return a

    def test_next_crossing_does_not_carry_a_superseded_record(self):
        """A crossing pending, a v4 update killed after its root rename (its programs in place,
        the time64 stage superseded), then a crossing without a restart: its stage records the
        version that runs now, not 2.4.2, and a refused root or a failed apply puts that back"""
        for end in ("refused root", "failed apply"):
            with self.subTest(end):
                self.tearDown()
                self.setUp()
                self.pending_crossing()
                self.serve_platform("v4", version="2.9.10")
                self.assertNotEqual(self.kill_after_root_rename().returncode, 0)
                running = self.u.version()
                self.assertNotEqual(running, tua.OLD_VER)
                self.serve_platform("v4-time64", version="2.9.11")
                if end == "failed apply":
                    (self.root / "flash_rc3").write_text("")
                a = self.apply()
                if end == "refused root":
                    self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
                    self.assertEqual((self.stage / "prev_version").read_text().strip(), running)
                    self.assertFalse((self.stage / "prev_installed_build").exists())
                    boot_rc(self.root)
                else:
                    self.assertNotEqual(a.returncode, 0)
                    (self.root / "flash_rc3").unlink()
                self.assertEqual(self.u.version(), running)
                self.assertFalse((self.u.data / "installed_build").exists(), "the 2.4.2 mark came back")

    def test_failed_apply_keeps_the_running_roots_own_stage(self):
        """A v4-time64 root whose first boot could not install all its staged programs (its root
        written, the stage left for the next boot): a failed apply leaves that stage and the record
        alone (here the root is v4, so the stage is marked v4)"""
        self.stage.joinpath("bin").mkdir(parents=True)
        (self.stage / "bin/hub_daemon").write_text("still staged\n")
        (self.stage / "prev_version").write_text(tua.OLD_VER + "\n")
        (self.stage / "prev_installed_build").write_text(self.MARK)
        (self.stage / "platform").write_text("v4\n")
        (self.u.data / "VERSION").write_text(tua.NEW_VER + "\n")
        (self.u.data / "remote_ui.version").write_text(tua.NEW_VER + "\n")
        self.serve_platform("v4", version=tua.NEW_VER)
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertIn("not newer", a.stdout)
        self.assertEqual((self.stage / "bin/hub_daemon").read_text(), "still staged\n")
        self.assertEqual(self.record()[:2], (tua.NEW_VER, tua.NEW_VER))
        self.assertFalse((self.u.data / "installed_build").exists())

    def test_no_update_in_the_rescue_while_a_stage_waits_for_the_stick(self):
        """The data on a USB stick that did not come at this boot: /data is the flash's old copy, the
        stage of the running root waits for the stick. A newer release of the running platform would
        install into that copy and drop the stage."""
        missing = self.root / "cache/kernel6/usb-missing"
        missing.parent.mkdir(parents=True, exist_ok=True)
        missing.write_text("")
        self.serve_platform("v4")
        for name in ("stage", "stage.old"):
            with self.subTest(name=name):
                stage = self.root / "cache/kernel6" / name
                (stage / "bin").mkdir(parents=True)
                (stage / "bin/hub_daemon").write_text("waits for the stick\n")
                (stage / "platform").write_text("v4\n")
                before = self.old("hub_daemon"), self.u.version()
                a = self.apply()
                self.assertNotEqual(a.returncode, 0, a.stdout)
                self.assertIn("USB stick is missing", a.stdout)
                self.assertIn("Nothing was changed", a.stdout)
                self.assertEqual((stage / "bin/hub_daemon").read_text(), "waits for the stick\n")
                self.assertEqual((self.old("hub_daemon"), self.u.version()), before)
                self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs").exists())
                self.assertFalse((self.root / "tmp/ota_update.lock").exists())
                shutil.rmtree(stage)
        # no stage waits: the update runs as before
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout)
        self.assertEqual(self.u.version(), tua.NEW_VER)

    def test_update_without_system_image_over_a_pending_crossing_refused(self):
        self.pending_crossing()
        before = self.u.installed()
        self.serve_platform("v4", kernel6=False, version="2.9.10")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertIn("A crossing to another platform is pending", a.stdout)
        self.assertEqual(self.u.installed(), before)
        self.assertFalse((self.stage / "superseded").exists())
        self.assertTrue((self.root / "cache/kernel6/rootfs.sqfs").exists())
        # a pending stage of the running platform (v4 here) is no crossing: not refused for it
        (self.stage / "platform").write_text("v4\n")
        a = self.apply()
        self.assertNotIn("A crossing to another platform is pending", a.stdout)

    def apply_with_failing(self, cmd: str):
        """The update with every cp or mv to hub_rf failing: a cp stops it before any program moved,
        a mv while they take their place (finish_install.sh)"""
        self.u.write(self.root / "fakebin" / cmd, (
            '#!/bin/sh\nfor last; do :; done\n'
            f'case "$last" in */bin/hub_rf|*/bin/hub_rf.new) exit 1 ;; esac\nexec /bin/{cmd} "$@"\n'), 0o755)
        a = self.apply()
        (self.root / "fakebin" / cmd).unlink()
        self.assertNotEqual(a.returncode, 0)
        return a

    def test_failed_copy_keeps_the_pending_crossing(self):
        """A v4 update over a pending crossing that stops at a copy: no program moved, so the
        crossing stays as it was, and a refused root puts back 2.4.2"""
        self.pending_crossing()
        self.serve_platform("v4", version="2.9.10")
        before = self.u.installed()
        a = self.apply_with_failing("cp")
        self.assertIn("a file could not be written to flash", a.stdout)
        self.assertEqual(self.u.installed(), before)
        self.assertFalse((self.stage / "superseded").exists(), a.stdout)
        self.assertFalse((self.u.data / "kernel_retry").exists(), a.stdout)
        boot_rc(self.root)
        self.assertEqual(self.record(), (tua.OLD_VER, tua.OLD_VER, self.MARK))

    def test_stage_superseded_before_programs_move(self):
        """A v4 update over a pending crossing that stops while its programs take their place: the
        pending stage is already marked, and the version is marked for a retry"""
        self.pending_crossing()
        self.serve_platform("v4", version="2.9.10")
        a = self.apply_with_failing("mv")
        self.assertIn("Not every new file could be put in place", a.stdout)
        self.assertTrue((self.stage / "superseded").exists(), a.stdout)
        self.assertEqual((self.u.data / "kernel_retry").read_text().strip(), "2.9.10", a.stdout)

    def test_failed_install_without_system_image_writes_no_retry_mark(self):
        """An update without a system image (K6=0) that stops while its programs take their
        place: no kernel_retry (it has no kernel to offer again)"""
        self.serve_platform("v4", kernel6=False, version="2.9.10")
        a = self.apply_with_failing("mv")
        self.assertIn("Not every new file could be put in place", a.stdout)
        self.assertFalse((self.u.data / "kernel_retry").exists(), a.stdout)

    def test_package_platform_mark_is_not_installed_in_place(self):
        """scripts/platform is for the update.sh of 4.0.x; this one writes the mark itself (the
        version record, or rc.sh after a crossing)"""
        self.u.new_files["scripts/platform"] = "v4-time64\n"
        self.u.serve_bundle()
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertNotEqual((self.u.data / "platform").read_text().strip() if (self.u.data / "platform").exists()
                            else None, "v4-time64", "a crossing's mark before its root boots")

    def test_running_platform_update_marks_its_version_for_a_retry(self):
        """Every update with a system image writes kernel_retry where its programs start to move: a
        kill after its root rename leaves the version offered again. A web UI copy that fails comes
        before that: the old programs stay, and so does their version"""
        self.serve_platform("v4", version="2.9.10")
        self.assertNotEqual(self.kill_after_root_rename().returncode, 0)
        self.assertEqual((self.u.data / "kernel_retry").read_text().strip(), "2.9.10")
        self.tearDown()
        self.setUp()
        self.u.new_files["www/index.html"] = "<html>new</html>\n"
        self.u.serve_bundle()
        self.serve_platform("v4", version="2.9.10")
        self.u.write(self.root / "fakebin/cp", (
            '#!/bin/sh\nfor last; do :; done\n'
            'case "$last" in */cache/www/) exit 1 ;; esac\nexec /bin/cp "$@"\n'), 0o755)
        a = self.apply()
        (self.root / "fakebin/cp").unlink()
        self.assertNotEqual(a.returncode, 0)
        self.assertIn("WebUI bundle could not be copied", a.stdout)
        self.assertFalse((self.u.data / "kernel_retry").exists(), a.stdout)
        self.assertNotEqual(self.old("hub_daemon"), self.u.new_files["bin/hub_daemon"])

    def serve_fallback(self, missing: str = "") -> None:
        """A v4 2.9.10 with a system image and no hub_ota.tar.gz: the modular fallback, every
        program listed, the one named missing not served"""
        bins = ["hub_util", "hub_daemon", "hub_fetch", "hub_rf", "hub_btstack"]
        files = ", ".join(f'"bin/mips/{b}": {{}}' for b in bins)
        self.u.write(self.root / "serve/manifest.json", (
            f'{{"version": "2.9.10", "platform": "v4", "files": {{{files}, '
            '"kernel6/harmony-hub-flash.uImage": {}, "kernel6/harmony-hub-rootfs.sqfs": {}}}\n'))
        (self.root / "serve/hub_ota.tar.gz").unlink()
        for b in bins:
            if b != missing:
                self.u.write(self.root / "serve/bin/mips" / b, self.u.new_files.get(f"bin/{b}", f"new {b}\n"), 0o755)

    def test_fallback_that_changes_nothing_keeps_the_pending_crossing(self):
        """The modular fallback ending "nothing was changed" (a listed program not downloadable)
        leaves a pending crossing's stage unmarked and writes no retry mark: a refused root then
        puts back 2.4.2 and its development build mark"""
        self.pending_crossing()
        self.serve_fallback(missing="hub_rf")
        before = self.u.installed()
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertIn("Falling back to modular", a.stdout)
        self.assertIn("nothing was changed", a.stdout)
        self.assertEqual(self.u.installed(), before)
        self.assertFalse((self.stage / "superseded").exists())
        self.assertFalse((self.u.data / "kernel_retry").exists())
        boot_rc(self.root)
        self.assertEqual(self.record(), (tua.OLD_VER, tua.OLD_VER, self.MARK))

    def test_fallback_refused_for_room_keeps_the_pending_crossing(self):
        """The modular fallback refused by its room check: nothing installed, the pending
        crossing's stage not marked and no retry mark"""
        self.pending_crossing()
        self.serve_fallback()
        self.u.stock_layout()
        before = self.u.installed()
        (self.root / "tmp/restarted").unlink(missing_ok=True)
        a = self.u.run_apply(data_budget=self.u.data_used() + 1024, cache_budget=64 * 1024 * 1024)
        self.assertNotEqual(a.returncode, 0)
        self.assertIn("Falling back to modular", a.stdout)
        self.assertRegex(a.stdout, r"The update needs about [0-9]+ KB on .* Nothing was changed")
        self.assertEqual(self.u.installed(), before)
        self.assertFalse((self.stage / "superseded").exists())
        self.assertFalse((self.u.data / "kernel_retry").exists())

    def test_fallback_marks_the_stage_and_the_retry_before_programs_move(self):
        """The modular fallback: a failed copy marks nothing, a stop while its programs take their
        place comes after both marks (stage superseded, version offered again)"""
        for cmd, marked in (("cp", False), ("mv", True)):
            with self.subTest(cmd=cmd):
                self.tearDown()
                self.setUp()
                self.pending_crossing()
                self.serve_fallback()
                a = self.apply_with_failing(cmd)
                self.assertIn("Falling back to modular", a.stdout)
                self.assertEqual((self.stage / "superseded").exists(), marked, a.stdout)
                self.assertEqual((self.u.data / "kernel_retry").exists(), marked, a.stdout)

    def test_failed_replacing_crossing_from_a_release(self):
        """The same with no development build mark before the crossing and an /etc/harmony_version:
        the mark the crossing wrote goes, /etc/harmony_version is 2.4.2 again"""
        (self.root / "etc").mkdir(exist_ok=True)
        (self.root / "etc/harmony_version").write_text(tua.OLD_VER + "\n")
        (self.u.data / "remote_ui.version").write_text(tua.OLD_VER + "\n")
        self.assertEqual(self.apply().returncode, 0)
        (self.u.data / "installed_build").write_text("version=2.9.9.3\nchannel=pr:367\nsha=" + "b" * 40 + "\n")
        self.serve_platform("v4-time64", version="2.9.10")
        (self.root / "flash_rc3").write_text("")
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertEqual(self.record(), (tua.OLD_VER, tua.OLD_VER, None))
        self.assertEqual((self.root / "etc/harmony_version").read_text().strip(), tua.OLD_VER)

    def test_crossing_marks_its_version_for_a_retry(self):
        """A crossing cut after its stage moved: kernel_retry names its version (offered again);
        a full apply leaves no mark"""
        a, _ = self.cut_at("root")
        self.assertEqual((self.u.data / "kernel_retry").read_text().strip(), tua.NEW_VER)
        self.assertEqual(self.apply().returncode, 0)
        self.assertFalse((self.u.data / "kernel_retry").exists())

    def test_same_platform_records_the_platform(self):
        self.serve_platform("v4")
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertNotIn("Crossing", a.stdout)
        self.assertFalse(self.stage.exists())
        self.assertEqual((self.u.data / "platform").read_text().strip(), "v4")
        self.assertEqual(self.old("hub_daemon"), self.u.new_files["bin/hub_daemon"])


class FollowTime64(unittest.TestCase):
    """follow_time64 alone: VERSION files and VERSION_TIME64 pointers served from a dict"""

    STABLE = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4"
    BETA = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-beta"
    T64 = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4-time64"
    T64_BETA = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-beta-time64"

    def run_follow(self, files: dict[str, str], repo: str = STABLE, channel: str = "stable", rom: str = "v4",
                   kernel: str = "6.18.65-harmony", mtd: str = '"kernel"', dev: str = "0", local: str = "4.0.1") -> str:
        with tempfile.TemporaryDirectory() as t:
            r = pathlib.Path(t)
            (r / "srv").mkdir()
            for url, body in files.items():
                (r / "srv" / url.replace("/", "_")).write_text(body)
            (r / "mtd").write_text(mtd + "\n")
            (r / "uname").write_text(f"#!/bin/sh\necho {kernel}\n")
            (r / "uname").chmod(0o755)
            text = SCRIPT.read_text()
            head = re.search(r"^OTA_STABLE=.*?^DEFAULT_OTA=", text, re.S | re.M).group(0)
            funcs = "".join(function_text(SCRIPT, n) for n in ("is_version_newer", "follow_time64"))
            funcs = funcs.replace("/tmp/", f"{r}/").replace("/proc/mtd", f"{r}/mtd")
            head = head.replace("/rom/etc/harmony/platform", f"{r}/rom")
            (r / "rom").write_text(rom + "\n")
            harness = f"""{head}x
download_retry() {{ f="{r}/srv/$(echo "${{1%%\\?*}}" | tr / _)"; [ -f "$f" ] && cp "$f" "$2"; }}
source_version() {{ f="{r}/srv/$(echo "$1/VERSION" | tr / _)"; [ -f "$f" ] && tr -d '\\r\\n v' < "$f"; }}
get_local_version() {{ echo {local}; }}
{funcs}
REPO="$OTA_STABLE"; [ "{channel}" = beta ] && REPO="$OTA_BETA"
[ -n "{repo}" ] && [ "{repo}" != "{self.STABLE}" ] && REPO="{repo}"
UPDATE_CHANNEL={channel}; DEV_CHANNEL={dev}; TIMESTAMP=1; PICKED_REPO=""; PICKED_VER=""
follow_time64
echo "repo=$REPO ver=$PICKED_VER"
"""
            (r / "h.sh").write_text(harness)
            return subprocess.run(["sh", str(r / "h.sh")], env=dict(os.environ, PATH=f"{r}:/usr/bin:/bin"),
                                  capture_output=True, text=True, timeout=30).stdout.strip()

    def test_newer_time64_release_is_followed(self):
        out = self.run_follow({f"{self.STABLE}/VERSION": "4.0.1", f"{self.STABLE}/VERSION_TIME64": "4.1.0"})
        self.assertEqual(out, f"repo={self.T64} ver=4.1.0")

    def test_hub_on_an_older_v4_release_takes_that_first(self):
        """A fix of the transition code published on the v4 branch reaches the Hub before it
        crosses; also a Hub whose install of the transition release stopped half way (the version
        is not recorded) installs it again instead of a release its hub_util refuses"""
        files = {f"{self.STABLE}/VERSION": "4.0.1", f"{self.STABLE}/VERSION_TIME64": "4.1.0"}
        self.assertEqual(self.run_follow(files, local="4.0.0"), f"repo={self.STABLE} ver=")
        self.assertEqual(self.run_follow(files, local="4.0.1.57"), f"repo={self.T64} ver=4.1.0",
                         "a development build of that release")

    def test_v4_branch_version_unknown_stays(self):
        self.assertEqual(self.run_follow({f"{self.STABLE}/VERSION_TIME64": "4.1.0"}), f"repo={self.STABLE} ver=")

    def test_only_check_and_apply_follow(self):
        """the remote commands (fetch-remote) want this Hub's own release"""
        self.assertIn('case "$CMD" in check|apply) follow_time64 ;; esac', SCRIPT.read_text())

    def test_not_newer_stays(self):
        out = self.run_follow({f"{self.STABLE}/VERSION": "4.1.0", f"{self.STABLE}/VERSION_TIME64": "4.1.0"})
        self.assertEqual(out, f"repo={self.STABLE} ver=")

    def test_no_pointer_stays(self):
        self.assertEqual(self.run_follow({f"{self.STABLE}/VERSION": "4.0.1"}), f"repo={self.STABLE} ver=")

    def test_pointer_is_compared_with_the_branch_not_the_hub(self):
        """The branches after v4.0.0 (documents why publish_ota.py without --crossing removes the
        pointer; update.sh is unchanged): ota4 holds 3.1.0, its pointer names 4.0.0, a beta Hub on
        the stable channel runs 4.0.0. The pointer still moves its source to ota4-time64 (check offers nothing
        there only because the version read is the pointer's), and apply follows too; with no
        pointer the Hub stays."""
        files = {f"{self.STABLE}/VERSION": "3.1.0", f"{self.STABLE}/VERSION_TIME64": "4.0.0"}
        self.assertEqual(self.run_follow(files, local="4.0.0"), f"repo={self.T64} ver=4.0.0")
        del files[f"{self.STABLE}/VERSION_TIME64"]
        self.assertEqual(self.run_follow(files, local="4.0.0"), f"repo={self.STABLE} ver=")

    def test_beta_takes_the_newer_pointer(self):
        files = {f"{self.BETA}/VERSION": "4.0.1", f"{self.STABLE}/VERSION_TIME64": "4.1.0",
                 f"{self.BETA}/VERSION_TIME64": "4.1.1-beta"}
        # a pre-release tag is not a version of digits: ignored, the stable pointer counts
        self.assertEqual(self.run_follow(files, channel="beta"), f"repo={self.T64} ver=4.1.0")
        files[f"{self.BETA}/VERSION_TIME64"] = "4.1.1"
        self.assertEqual(self.run_follow(files, channel="beta"), f"repo={self.T64_BETA} ver=4.1.1")

    def test_stable_ignores_the_beta_pointer(self):
        files = {f"{self.STABLE}/VERSION": "4.0.1", f"{self.BETA}/VERSION_TIME64": "4.2.0"}
        self.assertEqual(self.run_follow(files), f"repo={self.STABLE} ver=")

    def test_only_a_hub_that_can_cross(self):
        files = {f"{self.STABLE}/VERSION": "4.0.1", f"{self.STABLE}/VERSION_TIME64": "4.1.0"}
        self.assertIn(f"repo={self.STABLE} ", self.run_follow(files, kernel="2.6.31--LSDK-9.2.0_U4.2007"))
        self.assertIn(f"repo={self.STABLE} ", self.run_follow(files, mtd='"cache"'), "old flash layout")
        self.assertIn(f"repo={self.STABLE} ", self.run_follow(files, dev="1"), "a development channel")
        self.assertIn("repo=https://mirror.example/ota ver=", self.run_follow(files, repo="https://mirror.example/ota"))

    def test_time64_hub_uses_its_own_branches(self):
        files = {f"{self.T64}/VERSION_TIME64": "9.9.9"}
        out = self.run_follow(files, rom="v4-time64", repo="")
        self.assertEqual(out, f"repo={self.T64} ver=", "OTA_STABLE is the time64 branch, nothing to follow")


class OfficialBranchMapping(unittest.TestCase):
    """The source normalisation of update.sh: either platform's official branches mean this
    Hub's own (hub_rf and the web UI pass the v4 URL; a check may have followed a time64 branch)"""

    V4 = FollowTime64.STABLE
    V4_BETA = FollowTime64.BETA
    T64 = FollowTime64.T64
    T64_BETA = FollowTime64.T64_BETA

    def repo(self, arg: str, rom: str, channel: str = "stable") -> str:
        text = SCRIPT.read_text()
        head = re.search(r"^OTA_STABLE=.*?^DEFAULT_OTA=.*?\n", text, re.S | re.M).group(0)
        norm = re.search(r'^REPO="\$\{REPO_ARG:-\$DEFAULT_OTA\}"\n.*?^esac\n.*?^\[ "\$UPDATE_CHANNEL" = beta \].*?\n', text, re.S | re.M).group(0)
        with tempfile.TemporaryDirectory() as t:
            (pathlib.Path(t) / "rom").write_text(rom + "\n")
            head = head.replace("/rom/etc/harmony/platform", f"{t}/rom")
            sh = f'REPO_ARG="{arg}"; UPDATE_CHANNEL={channel}\n{head}{norm}echo "$REPO"\n'
            return subprocess.run(["sh", "-c", sh], capture_output=True, text=True, timeout=30).stdout.strip()

    def test_time64_hub_maps_the_v4_urls(self):
        self.assertEqual(self.repo(self.V4, "v4-time64"), self.T64)
        self.assertEqual(self.repo(self.V4_BETA, "v4-time64"), self.T64_BETA)
        self.assertEqual(self.repo(self.V4, "v4-time64", channel="beta"), self.T64_BETA)

    def test_v4_hub_maps_the_time64_urls(self):
        self.assertEqual(self.repo(self.T64, "v4"), self.V4)
        self.assertEqual(self.repo(self.T64_BETA, "v4"), self.V4_BETA)

    def test_other_sources_unchanged(self):
        self.assertEqual(self.repo("https://mirror.example/ota", "v4-time64"), "https://mirror.example/ota")


class RcShStage(unittest.TestCase):
    """The stage block of build/kernel6/rc.sh, alone"""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        r = self.root = pathlib.Path(self.tmp.name)
        rc_stage_script(r)
        for d in ("cache/kernel6/stage/bin", "cache/kernel6/stage/lib", "data/harmony/bin", "rom/etc/harmony", "etc"):
            (r / d).mkdir(parents=True)
        self.stage = r / "cache/kernel6/stage"
        for b in STAGED:
            (r / "data/harmony/bin" / b).write_text(f"old {b}\n")
            (self.stage / "bin" / b).write_text(f"new {b}\n")
        (self.stage / "lib/libbearssl.so.0").write_text("new lib\n")
        (self.stage / "prev_version").write_text("4.0.0\n")
        (r / "data/harmony/VERSION").write_text("4.1.0\n")
        (r / "data/harmony/remote_ui.version").write_text("4.1.0\n")
        (r / "etc/harmony_version").write_text("4.1.0\n")
        (r / "data/harmony/platform").write_text("v4\n")

    def boot(self, rom: str | None, staged: str | None = "v4-time64", rescue: str = "0") -> str:
        if rom is not None:
            (self.root / "rom/etc/harmony/platform").write_text(rom + "\n")
        if staged is not None:
            (self.stage / "platform").write_text(staged + "\n")
        return subprocess.run(["sh", str(self.root / "rc.sh")], capture_output=True, text=True, timeout=30,
                              env=dict(os.environ, RESCUE=rescue)).stdout

    def test_moved_on_the_new_root(self):
        out = self.boot("v4-time64")
        self.assertIn("installed", out)
        for b in STAGED:
            self.assertEqual((self.root / "data/harmony/bin" / b).read_text(), f"new {b}\n")
        self.assertEqual((self.root / "data/harmony/lib/libbearssl.so.0").read_text(), "new lib\n")
        self.assertEqual((self.root / "data/harmony/platform").read_text().strip(), "v4-time64")
        self.assertEqual((self.root / "data/harmony/VERSION").read_text().strip(), "4.1.0")
        self.assertFalse(self.stage.exists())
        self.assertEqual(list(self.root.rglob("*.new")), [])

    def test_root_not_switched_keeps_the_old_programs(self):
        out = self.boot(None)   # no marker: v4
        self.assertIn("not installed", out)
        for b in STAGED:
            self.assertEqual((self.root / "data/harmony/bin" / b).read_text(), f"old {b}\n")
        self.assertEqual((self.root / "data/harmony/VERSION").read_text().strip(), "4.0.0", "offered again")
        self.assertEqual((self.root / "data/harmony/remote_ui.version").read_text().strip(), "4.0.0",
                         "hub_rf offers the remotes the v4 branch's image, not the refused one")
        self.assertEqual((self.root / "etc/harmony_version").read_text().strip(), "4.0.0")
        self.assertFalse((self.root / "data/harmony/installed_build").exists())
        self.assertEqual((self.root / "data/harmony/platform").read_text().strip(), "v4")
        self.assertFalse(self.stage.exists())

    def test_refused_root_puts_back_the_development_build_mark(self):
        (self.root / "data/harmony/installed_build").write_text("version=4.1.0.3\nchannel=pr:416\n")
        (self.stage / "prev_installed_build").write_text("version=4.0.0.9\nchannel=pr:416\n")
        self.boot(None)
        self.assertEqual((self.root / "data/harmony/installed_build").read_text(), "version=4.0.0.9\nchannel=pr:416\n")

    def test_rescue_boot_keeps_the_stage(self):
        """/data is the flash's old data (USB stick missing): the stage waits for the boot with
        the stick"""
        out = self.boot("v4-time64", rescue="1")
        self.assertNotIn("rc.sh:", out)
        self.assertEqual((self.root / "data/harmony/bin/hub_daemon").read_text(), "old hub_daemon\n")
        self.assertTrue((self.stage / "platform").exists())

    def test_unfinished_new_stage_removed(self):
        new = pathlib.Path(f"{self.stage}.new")
        (new / "bin").mkdir(parents=True)
        self.boot("v4-time64")
        self.assertFalse(new.exists())

    def test_stage_set_aside_by_a_cut_update_is_put_back(self):
        """stage.old with no stage (update.sh stage_commit cut between its renames): it is this
        root's stage and is installed"""
        (self.stage / "platform").write_text("v4-time64\n")
        self.stage.rename(pathlib.Path(f"{self.stage}.old"))
        out = self.boot("v4-time64", staged=None)
        self.assertIn("installed", out)
        self.assertEqual((self.root / "data/harmony/bin/hub_daemon").read_text(), "new hub_daemon\n")
        self.assertFalse(pathlib.Path(f"{self.stage}.old").exists())

    def test_stage_old_beside_a_stage_goes(self):
        old = pathlib.Path(f"{self.stage}.old")
        (old / "bin").mkdir(parents=True)
        (old / "bin/hub_daemon").write_text("older\n")
        self.boot("v4-time64")
        self.assertFalse(old.exists())
        self.assertEqual((self.root / "data/harmony/bin/hub_daemon").read_text(), "new hub_daemon\n")

    def test_unfinished_stage_is_not_moved(self):
        out = self.boot("v4-time64", staged=None)
        self.assertIn("unfinished", out)
        self.assertEqual((self.root / "data/harmony/bin/hub_daemon").read_text(), "old hub_daemon\n")
        self.assertFalse(self.stage.exists())


class InitShPlatformCheck(unittest.TestCase):
    """Section 4b of payload/scripts/init.sh, alone, with what follows reduced to the exit before 6"""

    def run_check(self, rom: str | None, data: str | None) -> tuple[str, str]:
        with tempfile.TemporaryDirectory() as t:
            r = pathlib.Path(t)
            text = INIT_SH.read_text()
            block = re.search(r"^# 4b\. Platform check.*?^# 5\. Network Time Sync", text, re.S | re.M).group(0)
            exit_line = re.search(r"^\[ -n \"\$PLATFORM_MISMATCH\" \] && exit 0\n", text, re.M).group(0)
            block = block.replace("/rom/", f"{r}/rom/").replace("/data/", f"{r}/data/").replace("/dev/kmsg", "/dev/null")
            (r / "init.sh").write_text(f'LOG="{r}/log"\n{block}\n{exit_line}echo daemons started\n')
            (r / "rom").mkdir()
            (r / "data").mkdir()
            if rom is not None:
                (r / "rom/platform").write_text(rom + "\n")
            if data is not None:
                (r / "data/platform").write_text(data + "\n")
            text = (r / "init.sh").read_text().replace(f"{r}/rom/etc/harmony/platform", f"{r}/rom/platform") \
                .replace(f"{r}/data/harmony/platform", f"{r}/data/platform")
            (r / "init.sh").write_text(text)
            out = subprocess.run(["sh", str(r / "init.sh")], capture_output=True, text=True, timeout=30).stdout
            log = (r / "log").read_text() if (r / "log").exists() else ""
            return out, log

    def test_no_markers_start(self):
        self.assertIn("daemons started", self.run_check(None, None)[0])

    def test_same_platform_starts(self):
        self.assertIn("daemons started", self.run_check("v4-time64", "v4-time64")[0])
        self.assertIn("daemons started", self.run_check(None, "v4")[0])

    def test_v4_programs_on_a_time64_root_do_not_start(self):
        out, log = self.run_check("v4-time64", None)
        self.assertNotIn("daemons started", out)
        self.assertIn("platform v4 but the root file system is v4-time64", log)

    def test_time64_programs_on_a_v4_root_do_not_start(self):
        out, _ = self.run_check(None, "v4-time64")
        self.assertNotIn("daemons started", out)


if __name__ == "__main__":
    unittest.main()
