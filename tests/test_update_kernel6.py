#!/usr/bin/env python3
"""payload/scripts/update.sh kernel6_fetch and apply_kernel6: the Linux 6.18 system image of a
release, on a Hub that runs it. The two functions run alone in a harness (kernel6_fetch, and
apply_kernel6 when it returned 0): /proc and /cache move into a temporary root, uname, df, the
download, the signature check and hub_util are stubs.

The root file system must be staged in /cache before the kernel is written (a failure leaves the
old kernel with the old root file system), nothing may be written when a file does not match the
signed manifest or /cache is too small, and a kernel write that fails removes the staged image.

DoApplyKernel6: the whole "update.sh apply" in the sandbox of tests/test_update_apply.py, as a
6.18 Hub, after a kernel write that failed twice: the update fails (state failed, version not
recorded, the services restart, the mark is set); the same version again, once the restarted
daemon recorded it, runs and writes the kernel; an older release is still refused.

ApplyKernel6Packages: the kernel module packages this Hub uses (docs/KERNEL_PACKAGES.md), of the
new system's kernel build, fetched with the images and stored beside the running system's before
the kernel is written; a usb-storage package that a Hub with its data on a stick needs and that
cannot be fetched or stored stops the update before the kernel is written.
"""

from __future__ import annotations

import hashlib
import json
import os
import pathlib
import random
import re
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import test_update_apply as tua  # noqa: E402

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "update.sh"


def function_text(name: str) -> str:
    text = SCRIPT.read_text()
    m = re.search(rf"^{name}\(\) \{{\n.*?^\}}\n", text, re.S | re.M)
    assert m, name
    return m.group(0)


class ApplyKernel6(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        r = self.root = pathlib.Path(self.tmp.name)
        for d in ("proc", "cache/kernel6", "tmpdir", "serve", "stub", "tmp", "data/harmony"):
            (r / d).mkdir(parents=True)
        (r / "proc/mtd").write_text(
            'dev:    size   erasesize  name\nmtd1: 000f0000 00010000 "kernel"\n'
            'mtd2: 000f0000 00010000 "kernel2"\nmtd3: 00400000 00010000 "root"\n')
        (r / "proc/mounts").write_text("overlay / overlay rw 0 0\n")
        (r / "tmpdir/manifest.json").write_text(
            '{"files": {"kernel6/harmony-hub-flash.uImage": {}, "kernel6/harmony-hub-rootfs.sqfs": {}}}')
        (r / "serve/harmony-hub-flash.uImage").write_bytes(b"K" * 1000)
        (r / "serve/harmony-hub-rootfs.sqfs").write_bytes(b"R" * 2048)
        (r / "cache/kernel6/modules").mkdir()
        self.log = r / "calls"
        stubs = {
            "uname": "echo 6.18.65-harmony",
            # CACHE_FREE KB free, less what a rootfs.sqfs.new in /cache takes
            # (/tmp, RAM: TMP_FREE KB)
            "df": f'case "$*" in */cache*) ;; *) echo "Filesystem 1K-blocks Used Available"; echo "tmpfs 9 0 ${{TMP_FREE:-20000}}"; exit 0 ;; esac; '
                  f'free=${{CACHE_FREE:-4000}}; n="{r}/cache/kernel6/rootfs.sqfs.new"; '
                  '[ -f "$n" ] && free=$((free - $(wc -c < "$n") / 1024)); '
                  'echo "Filesystem 1K-blocks Used Available"; echo "mtd:cache 5120 0 $free"',
            "killall": "exit 0",
            "sleep": "exit 0",
            # MV_FAIL=1: staging the root file system fails
            "mv": '[ "${MV_FAIL:-}" = 1 ] && exit 1; exec /bin/mv "$@"',
        }
        for name, body in stubs.items():
            f = r / "stub" / name
            f.write_text(f"#!/bin/sh\n{body}\n")
            f.chmod(0o755)
        hub_util = r / "stub" / "hub_util"
        # FLASH_RC: every write's exit code (FLASH_RC2: the second write's, when set);
        # FLASH_FAIL_ONCE=1: only the first write fails.
        # Each call records whether the services' stop flag was there, and in <root>/mark_seen
        # whether the incomplete mark was.
        hub_util.write_text(
            f"#!/bin/sh\nstop=no; [ -e '{r}/tmp/harmony_stop' ] && stop=yes\n"
            f"echo \"hub_util $* stop=$stop\" >> '{self.log}'\n"
            f"if [ -e '{r}/tmp/harmony_kernel_incomplete' ]; then echo yes; else echo no; fi >> '{r}/mark_seen'\n"
            f"if [ \"${{FLASH_FAIL_ONCE:-}}\" = 1 ] && [ ! -e '{r}/failed_once' ]; then : > '{r}/failed_once'; exit 1; fi\n"
            f"if [ -n \"${{FLASH_RC2:-}}\" ] && [ -e '{r}/first_done' ]; then exit $FLASH_RC2; fi\n"
            f": > '{r}/first_done'\n"
            "exit ${FLASH_RC:-0}\n")
        hub_util.chmod(0o755)
        func = "".join(function_text(n) for n in ("flash_reserve_kb", "flash_free_kb", "flash_bytes", "icons_dest", "drop_icons",
                                                  "icons_gone_note", "icons_to_ram", "ram_free_kb", "flash_holds", "kernel6_same",
                                                  "kernel6_fetch", "kernel6_incomplete", "kernel6_not_written",
                                                  "kernel_retry_early", "kernel6_flash", "stage_commit",
                                                  "apply_kernel6", "stage_drop", "file_md5", "kpkg_name_ok",
                                                  "kpkg_field", "kpkg_manifest_sha", "kpkg_flash_kb", "kpkg_wanted",
                                                  "kpkg_adapter_on", "kpkg_wifi_24_fallback",
                                                  "kpkg_manifest_kb", "kpkg_tmp_ok", "kpkg_stick",
                                                  "kpkg_platform", "kpkg_required", "kpkg_pre_reboot_required", "kpkg_hint", "kpkg_release_has_build",
                                                  "kpkg_stored", "kpkg_fetch", "kpkg_unpack", "kpkg_plan", "kpkg_drop",
                                                  "kpkg_get", "kpkg_get_failed", "kpkg_bring_optional", "kpkg_prune",
                                                  "kernel6_store", "room_need_kb",
                                                  "kpkg_mark_synced"))
        func = re.sub(r"(?<![\w/.-])/(proc|cache|tmp|data|etc|usr/lib/kernel6)/", lambda m: f"{r}{m.group(0)}", func)
        func = func.replace(" /dev/$_fh_m", f" {r}/dev/$_fh_m")   # flash_holds
        harness = f"""
TMPDIR='{r}/tmpdir'
STAGE_DIR='{r}/cache/kernel6/stage'
TAR=tar
KPKG_DIR='{r}/cache/kernel6/pkg'
KPKG_INDEX='{r}/usr/lib/kernel6/kpkg.index'
KPKG_WANTED_FILE='{r}/cache/kernel6/kpkg-wanted'
KPKG_BUILD=$(tr -d '\r\n ' 2>/dev/null < '{r}/usr/lib/kernel6/kpkg.build')
NEW_VER=9.9.9
REPO=http://pkg.invalid
TIMESTAMP=1
HUB_UTIL='{r}/stub/hub_util'
K6_DEFER_KB=0
K6_PF=v4
install_room_kb() {{ _irk_kb=100; }}
download_retry() {{ echo "${{1%%\\?*}}" >> '{r}/downloads'; cp "{r}/serve/$(basename "${{1%%\\?*}}")" "$2" 2>/dev/null; }}
# as hub_util ota-verify for the files the manifest gives a SHA-256 (the images here have none)
verify_files() {{
  [ "${{BAD_SIG:-}}" != 1 ] || return 1
  for _vf; do
    _vs=$(kpkg_manifest_sha "${{_vf%%=*}}")
    case "$_vf" in kernel6/harmony*) continue ;; esac
    [ "$_vs" = "$(sha256sum "${{_vf#*=}}" | cut -d' ' -f1)" ] || return 1
  done
}}
{func}
kernel6_fetch
f=$?
echo "fetch=$f"
[ $f = 0 ] || exit 0
echo "room=$(room_need_kb pkg "" "")"
kernel6_store
s=$?
echo "store=$s"
[ $s = 0 ] || exit 0
apply_kernel6
echo "rc=$?"
"""
        self.harness = r / "harness.sh"
        self.harness.write_text(harness)

    def tearDown(self):
        self.tmp.cleanup()

    def run_it(self, **env) -> str:
        import os
        e = dict(os.environ, PATH=f"{self.root}/stub:/usr/bin:/bin", **env)
        return subprocess.run(["sh", str(self.harness)], env=e, capture_output=True, text=True, timeout=60).stdout

    def calls(self) -> list[str]:
        return self.log.read_text().splitlines() if self.log.exists() else []

    def staged(self) -> pathlib.Path:
        return self.root / "cache/kernel6/rootfs.sqfs"

    def test_stages_root_then_writes_kernel(self):
        out = self.run_it()
        self.assertIn("rc=0", out)
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())
        self.assertEqual(self.staged().read_bytes(), b"R" * 2048)
        self.assertEqual(len(self.calls()), 1)
        self.assertRegex(self.calls()[0], r"flash-image \S+harmony-hub-flash.uImage /dev/mtd1 /dev/mtd2 stop=yes$")
        self.assertFalse((self.root / "cache/kernel6/modules").exists())  # root file system boot

    def test_bad_signature_changes_nothing(self):
        # before anything is installed: the update stops (fetch 1), nothing is written
        out = self.run_it(BAD_SIG="1")
        self.assertIn("fetch=1", out)
        self.assertIn("Nothing was changed", out)
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())
        self.assertFalse(self.staged().exists())
        self.assertEqual(self.calls(), [])

    def test_no_room_in_cache_writes_no_kernel(self):
        out = self.run_it(CACHE_FREE="1")
        self.assertIn("fetch=1", out)
        self.assertFalse(self.staged().exists())
        self.assertEqual(self.calls(), [])

    def test_failed_kernel_write_removes_staged_root(self):
        # two failed writes: the update fails (2) with a one-line error, no new root stays staged
        out = self.run_it(FLASH_RC="1")
        self.assertIn("rc=2", out)
        self.assertFalse(self.staged().exists())
        self.assertEqual(len(self.calls()), 2)
        err = [l for l in out.splitlines() if l.startswith("[-]")]
        self.assertEqual(len(err), 1)
        self.assertIn("kernel partition is incomplete", err[0])
        self.assertTrue((self.root / "tmp/harmony_kernel_incomplete").exists(),
                        "the mark that allows the same version again and blocks a reboot")

    def test_kernel_write_retried_with_the_services_stopped(self):
        out = self.run_it(FLASH_FAIL_ONCE="1")
        self.assertIn("rc=0", out)
        self.assertEqual(len(self.calls()), 2)
        self.assertTrue(all(c.endswith("stop=yes") for c in self.calls()), self.calls())
        self.assertTrue(self.staged().exists(), "the retry worked: the root stays staged")

    def test_incomplete_mark_exists_while_the_kernel_is_written(self):
        """The reboot routes (safe_reboot.sh, the web UI and the API) check the mark: it must be
        there during every try of the write, not only after a failed one"""
        out = self.run_it(FLASH_FAIL_ONCE="1")
        self.assertIn("rc=0", out)
        self.assertEqual((self.root / "mark_seen").read_text().split(), ["yes", "yes"])
        self.assertFalse((self.root / "tmp/harmony_kernel_incomplete").exists())

    def test_written_kernel_clears_the_incomplete_mark(self):
        (self.root / "tmp/harmony_kernel_incomplete").write_text("")
        self.assertIn("rc=0", self.run_it())
        self.assertFalse((self.root / "tmp/harmony_kernel_incomplete").exists())

    def test_old_flash_layout_is_left_to_the_install_tool(self):
        mtd = self.root / "proc/mtd"
        mtd.write_text(mtd.read_text() + 'mtd4: 00500000 00010000 "data"\nmtd5: 00500000 00010000 "cache"\n')
        out = self.run_it()
        self.assertIn("fetch=0", out)
        self.assertIn("rc=1", out)   # nothing to write: the update goes on without it
        self.assertIn("install_kernel6.py", out)
        self.assertFalse(self.staged().exists())
        self.assertEqual(self.calls(), [])

    def test_release_without_system_image(self):
        (self.root / "tmpdir/manifest.json").write_text('{"files": {}}')
        out = self.run_it()
        self.assertIn("rc=1", out)
        self.assertEqual(self.calls(), [])

    def test_copy_left_by_a_cut_update_does_not_block(self):
        # a power cut or kill -9 during the install leaves rootfs.sqfs.new (no EXIT trap): the
        # next update removes it before it measures the room
        (self.root / "cache/kernel6/rootfs.sqfs.new").write_bytes(b"S" * 200 * 1024)
        # 400 KB free less the 200 KB copy: 200 KB, under the 322 KB the 2 KB image needs with the
        # flash reserve (flash_reserve_kb, 256 KB); once the copy is removed 400 KB is enough
        out = self.run_it(CACHE_FREE="400")
        self.assertIn("rc=0", out)
        self.assertEqual(self.staged().read_bytes(), b"R" * 2048)

    def test_kernel_refused_before_any_erase_keeps_the_old_system(self):
        # flash-image exit code 3 on both tries: nothing was erased, the old kernel is whole
        out = self.run_it(FLASH_RC="3")
        self.assertIn("rc=3", out)
        self.assertEqual((self.root / "data/harmony/kernel_retry").read_text().strip(), "9.9.9",
                         "the mark names the version whose kernel step did not run")
        self.assertEqual(len(self.calls()), 2)
        self.assertFalse(self.staged().exists(), "never a new root under an old kernel")
        self.assertTrue((self.root / "data/harmony/kernel_retry").exists())
        self.assertFalse((self.root / "tmp/harmony_kernel_incomplete").exists())
        err = [l for l in out.splitlines() if l.startswith("[-]")]
        self.assertEqual(len(err), 1)
        self.assertIn("can be restarted", err[0])
        self.assertNotIn("do not restart", out)

    def test_marks_that_cannot_be_written_do_not_end_the_shell(self):
        """A mark that cannot be written (here a directory in its place) gives a warning, and
        apply_kernel6 still returns, so do_apply's clean-up runs"""
        (self.root / "data/harmony/kernel_retry").mkdir()
        out = self.run_it(FLASH_RC="3")
        self.assertIn("rc=3", out)
        self.assertRegex(out, r"\[!\] The mark \S*/data/harmony/kernel_retry could not be written")
        (self.root / "data/harmony/kernel_retry").rmdir()
        (self.root / "cache/kernel6/rootfs.sqfs.new").unlink(missing_ok=True)
        (self.root / "tmp/harmony_kernel_incomplete").mkdir()
        out = self.run_it(FLASH_RC="1")
        self.assertIn("rc=2", out)
        self.assertRegex(out, r"\[!\] The mark \S*/tmp/harmony_kernel_incomplete could not be written")

    def test_nothing_written_on_an_incomplete_kernel_stays_incomplete(self):
        # an earlier apply left the kernel partition incomplete: a run that writes nothing (both
        # tries exit 3, or the root file system not staged) must not say the Hub can restart
        for env in ({"FLASH_RC": "3"}, {"MV_FAIL": "1"}):
            (self.root / "tmp/harmony_kernel_incomplete").write_text("")
            out = self.run_it(**env)
            self.assertIn("rc=2", out, env)
            self.assertIn("kernel partition is incomplete", out, env)
            self.assertNotIn("can be restarted", out, env)
            self.assertTrue((self.root / "tmp/harmony_kernel_incomplete").exists(), env)
            self.assertFalse((self.root / "data/harmony/kernel_retry").exists(), env)
            (self.root / "cache/kernel6/rootfs.sqfs.new").unlink(missing_ok=True)

    def test_refusal_after_a_failed_write_is_still_incomplete(self):
        # the first try may have erased the header block: a second one refused early changes nothing
        for first, second in (("1", "3"), ("3", "1")):
            for f in ("first_done", "failed_once"):
                (self.root / f).unlink(missing_ok=True)
            (self.root / "tmp/harmony_kernel_incomplete").unlink(missing_ok=True)
            out = self.run_it(FLASH_RC=first, FLASH_RC2=second)
            self.assertIn("rc=2", out, (first, second))
            self.assertTrue((self.root / "tmp/harmony_kernel_incomplete").exists(), (first, second))
            (self.root / "cache/kernel6/rootfs.sqfs.new").unlink(missing_ok=True)

    def test_root_not_staged_writes_no_kernel(self):
        # the old system stays whole: 3, the retry mark, no kernel write, no new root
        out = self.run_it(MV_FAIL="1")
        self.assertIn("rc=3", out)
        self.assertEqual(self.calls(), [])
        self.assertFalse(self.staged().exists())
        self.assertTrue((self.root / "data/harmony/kernel_retry").exists())
        self.assertFalse((self.root / "tmp/harmony_kernel_incomplete").exists())
        err = [l for l in out.splitlines() if l.startswith("[-]")]
        self.assertEqual(len(err), 1)
        self.assertIn("can be restarted", err[0])


class ApplyKernel6Packages(ApplyKernel6):
    """the ApplyKernel6 harness, with packages in the release and a Hub that uses them"""
    BUILD = "0123456789abcdef"
    NEW_BUILD = "fedcba9876543210"

    def setUp(self):
        super().setUp()
        (self.root / "usr/lib/kernel6").mkdir(parents=True)
        (self.root / "usr/lib/kernel6/kpkg.build").write_text(self.BUILD + "\n")
        self.release(self.NEW_BUILD)

    def release(self, build: str, builds: dict | None = None, platform: str = "v4", manifest_build: str | None = None):
        """the release: kernel build `build`, its packages (builds: another build in a package's
        PACKAGE file, platform: the packages' platform; the manifest always says v4)"""
        import io
        import tarfile
        r = self.root
        kid = ((build if manifest_build is None else manifest_build) + "\n").encode()
        files = {"kernel6/harmony-hub-flash.uImage": {}, "kernel6/harmony-hub-rootfs.sqfs": {}}
        if manifest_build != "":
            files["kernel6/kbuild-id"] = {"size": len(kid), "sha256": hashlib.sha256(kid).hexdigest()}
        for name in ("usb-storage", "usb-wifi"):
            pb = (builds or {}).get(name, build)
            buf = io.BytesIO()
            with tarfile.open(fileobj=buf, mode="w:gz") as tar:
                for path, data in ((("PACKAGE", f"name={name}\nbuild={pb}\nplatform={platform}\n".encode()),
                                    (f"modules/kernel/{name}.ko", b"m" * 30000))):
                    info = tarfile.TarInfo(path)
                    info.size = len(data)
                    tar.addfile(info, io.BytesIO(data))
            (r / "serve" / f"{name}.tar.gz").write_bytes(buf.getvalue())
            files[f"kernel6/pkg/{name}.tar.gz"] = {"size": len(buf.getvalue()),
                                                   "sha256": hashlib.sha256(buf.getvalue()).hexdigest()}
        (r / "tmpdir/manifest.json").write_text(json.dumps({"platform": "v4", "files": files}, indent=2))

    def stick(self):
        (self.root / "cache/kernel6/usb-storage").write_text("1234-abcd\n")

    def switch(self):
        (self.root / "data/harmony/ethernet.conf").write_text("USB_WIFI_ADAPTER=1\n")

    def asked_for(self, name: str):
        (self.root / "cache/kernel6/kpkg-wanted").write_text(name + "\n")

    def installed(self, name: str, build: str | None = None, sha: str = ""):
        d = self.root / "cache/kernel6/pkg" / (build or self.BUILD) / name
        d.mkdir(parents=True)
        (d / "PACKAGE").write_text(f"name={name}\nbuild={build or self.BUILD}\nplatform=v4\n")
        if sha:
            (d / ".sha256").write_text(sha + "\n")
        return d

    def new_pkg(self, name, build: str | None = None):
        return self.root / "cache/kernel6/pkg" / (build or self.NEW_BUILD) / name

    def downloads(self) -> str:
        f = self.root / "downloads"
        return f.read_text() if f.exists() else ""

    def fail_unpack(self):
        """tar -x to a folder fails, as with a full flash (the PACKAGE read with -O still works)"""
        f = self.root / "stub/tar"
        f.write_text('#!/bin/sh\ncase "$1" in -xzf) exit 1 ;; esac\nexec /usr/bin/tar "$@"\n')
        f.chmod(0o755)

    def test_required_packages_stored_with_the_image(self):
        self.stick()
        self.switch()
        self.installed("usb-wifi")
        out = self.run_it()
        self.assertIn("rc=0", out)
        for name in ("usb-storage", "usb-wifi"):
            self.assertIn(f"build={self.NEW_BUILD}", (self.new_pkg(name) / "PACKAGE").read_text(), out)
            self.assertLess(out.index(f"package {name} stored"), out.index("fetch=0"), "before anything is installed")
        self.assertTrue((self.root / "cache/kernel6/pkg" / self.BUILD / "usb-wifi").exists(),
                        "the running system's package stays until the new root file system runs (rc.sh)")
        self.assertTrue((self.root / "cache/kernel6/rootfs.sqfs.kpkg").exists(), "kpkg-sync has nothing left to do")
        self.assertEqual(len(self.calls()), 1)

    def test_unused_packages_are_not_fetched(self):
        out = self.run_it()
        self.assertIn("rc=0", out)
        self.assertFalse((self.root / "cache/kernel6/pkg").exists())

    def test_packages_count_in_the_room_check(self):
        # the 2 KB image needs 322 KB with the flash reserve (fits in 330), the two packages
        # (32 KB of node headers each, their data compress to nearly nothing) do not
        self.stick()
        self.switch()
        out = self.run_it(CACHE_FREE="330")
        self.assertIn("fetch=1", out)
        self.assertIn("kernel module packages (usb-storage usb-wifi)", out)
        self.assertEqual(self.calls(), [])
        self.assertFalse(self.new_pkg("usb-storage").exists())

    def test_refusal_names_the_packages_nothing_uses(self):
        self.stick()
        self.installed("usb-storage")
        self.installed("usb-wifi")
        out = self.run_it(CACHE_FREE="330")
        self.assertIn("Driver packages you can remove when no device needs them: usb-wifi (", out)
        self.assertIn("kpkg-remove usb-wifi", out)

    def test_deferred_image_counts_the_packages_once(self):
        # the image fits only without the icon archive: it and the packages are stored after the
        # package's room check, which counts both (100: the stand-in install_room_kb)
        self.stick()
        self.switch()
        (self.root / "cache/icons.tar.gz").write_bytes(os.urandom(400 * 1024))
        out = self.run_it(CACHE_FREE="330")
        self.assertIn("decided with the package's room check", out)
        self.assertLess(out.index("fetch=0"), out.index("[*] Kernel module package"))
        need = int(re.search(r"room=(\d+)", out).group(1))
        kb = [(self.root / "serve" / f"{n}.tar.gz").stat().st_size for n in ("usb-storage", "usb-wifi")]
        self.assertEqual(need, 100 + (2 + 64) + sum((k + 1023) // 1024 * 5 // 4 + 32 for k in kb) + 256, out)
        self.assertIn("rc=0", out)
        self.assertTrue((self.new_pkg("usb-wifi") / "PACKAGE").exists())

    def test_stored_packages_are_not_counted_again(self):
        self.stick()
        self.assertIn("room=356", self.run_it(), "df counts what is on flash already")

    def flash_holds_the_image(self):
        """The release has the running kernel build, and the flash holds its images already"""
        self.release(self.BUILD)
        r = self.root
        m = json.loads((r / "tmpdir/manifest.json").read_text())
        images = {n: (r / "serve" / n).read_bytes() for n in ("harmony-hub-flash.uImage", "harmony-hub-rootfs.sqfs")}
        for n, d in images.items():
            m["files"][f"kernel6/{n}"] = {"size": len(d), "sha256": hashlib.sha256(d).hexdigest()}
        (r / "tmpdir/manifest.json").write_text(json.dumps(m, indent=2))
        (r / "dev").mkdir()
        kernel = images["harmony-hub-flash.uImage"]
        (r / "dev/mtd1").write_bytes(kernel[:600])
        (r / "dev/mtd2").write_bytes(kernel[600:] + b"\xff" * 100)
        (r / "dev/mtd3").write_bytes(images["harmony-hub-rootfs.sqfs"] + b"\xff" * 100)

    def test_same_image_without_a_required_package_takes_the_whole_path(self):
        self.flash_holds_the_image()
        self.stick()
        out = self.run_it()
        self.assertNotIn("not written again", out)
        self.assertIn("rc=0", out)
        self.assertTrue((self.new_pkg("usb-storage", self.BUILD) / "PACKAGE").exists(), out)
        self.assertEqual(len(self.calls()), 1)

    def test_same_image_brings_the_packages_asked_for(self):
        self.flash_holds_the_image()
        self.asked_for("usb-wifi")
        out = self.run_it()
        self.assertIn("not written again", out)
        self.assertTrue((self.new_pkg("usb-wifi", self.BUILD) / "PACKAGE").exists(), out)
        self.assertEqual(self.calls(), [])
        self.assertFalse(self.staged().exists())

    def test_same_image_with_programs_staged_before_a_cut(self):
        for name in ("stage", "stage.old"):
            with self.subTest(name):
                self.tearDown()
                self.setUp()
                self.flash_holds_the_image()
                (self.root / "cache/kernel6" / name).mkdir()
                self.assertNotIn("not written again", self.run_it())
                self.assertEqual(len(self.calls()), 1)

    def test_same_image_in_one_kernel_partition(self):
        self.flash_holds_the_image()
        r = self.root
        (r / "proc/mtd").write_text('dev:    size   erasesize  name\nmtd1: 001e0000 00010000 "kernel"\n'
                                    'mtd3: 00400000 00010000 "root"\n')
        (r / "dev/mtd1").write_bytes((r / "serve/harmony-hub-flash.uImage").read_bytes() + b"\xff" * 100)
        self.assertIn("not written again", self.run_it())
        self.assertEqual(self.calls(), [])

    def test_required_package_missing_stops_before_anything(self):
        for use, name, why in ((self.stick, "usb-storage", "USB stick"), (self.switch, "usb-wifi", "Hub uses the usb-wifi package")):
            with self.subTest(name=name):
                use()
                (self.root / f"serve/{name}.tar.gz").rename(self.root / "away")
                out = self.run_it()
                (self.root / "away").rename(self.root / f"serve/{name}.tar.gz")
                self.assertIn("fetch=1", out)
                self.assertIn(why, out)
                self.assertFalse(self.staged().exists())
                self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())
                self.assertFalse(self.new_pkg("usb-storage").exists(), "what this run stored goes again")
                self.assertEqual(self.calls(), [])

    def test_a_package_nothing_uses_never_stops_an_update(self):
        # installed or asked for, and it cannot come: not on the source, no room, no RAM
        for setup in ("installed", "asked for"):
            for why in ("source", "room", "ram"):
                with self.subTest(setup=setup, why=why):
                    self.tearDown()
                    self.setUp()
                    if setup == "installed":
                        self.installed("usb-wifi")
                    else:
                        self.asked_for("usb-wifi")
                    env = {"room": {"CACHE_FREE": "330"}, "ram": {"TMP_FREE": "500"}}.get(why, {})
                    if why == "room":   # a package of 200 KB: the image fits, not both
                        m = self.root / "tmpdir/manifest.json"
                        d = json.loads(m.read_text())
                        d["files"]["kernel6/pkg/usb-wifi.tar.gz"]["size"] = 200 * 1024
                        m.write_text(json.dumps(d, indent=2))
                    if why == "source":
                        (self.root / "serve/usb-wifi.tar.gz").unlink()
                    out = self.run_it(**env)
                    self.assertIn("rc=0", out)
                    self.assertIn("usb-wifi package", out)
                    self.assertNotIn("[-]", out, "no error line: the web UI shows the first one")
                    self.assertFalse(self.new_pkg("usb-wifi").exists())
                    self.assertEqual(len(self.calls()), 1)

    def test_a_failed_optional_package_keeps_the_required_one(self):
        # the data on a stick: without usb-storage the new system would start in the rescue
        self.stick()
        self.asked_for("usb-wifi")
        (self.root / "serve/usb-wifi.tar.gz").unlink()
        out = self.run_it()
        self.assertIn("rc=0", out)
        self.assertIn("comes without the usb-wifi package", out)
        self.assertFalse(self.new_pkg("usb-wifi").exists())
        self.assertTrue((self.new_pkg("usb-storage") / "PACKAGE").exists(), out)
        self.assertEqual(len(self.calls()), 1, "the kernel is written")

    def test_a_package_nothing_uses_comes_along(self):
        # also one that waited for this update (kpkg-install answered update_required)
        self.asked_for("usb-wifi")
        out = self.run_it()
        self.assertIn("rc=0", out)
        self.assertIn(f"build={self.NEW_BUILD}", (self.new_pkg("usb-wifi") / "PACKAGE").read_text())
        self.assertLess(out.index("store=0"), out.index("package usb-wifi stored"), "after the install")

    def test_no_ram_for_a_required_package_stops_before_anything(self):
        self.switch()
        out = self.run_it(TMP_FREE="500")
        self.assertIn("fetch=1", out)
        self.assertIn("Not enough free RAM", out)
        self.assertEqual(self.calls(), [])

    def test_required_package_not_stored_changes_nothing(self):
        self.stick()
        self.fail_unpack()
        out = self.run_it()
        self.assertIn("fetch=1", out)
        self.assertIn("could not be stored on flash", out)
        self.assertEqual(self.calls(), [])
        self.assertFalse(self.staged().exists(), "never a root whose stick the next boot cannot reach")

    def test_failure_keeps_the_running_systems_packages(self):
        # the release has the running kernel build, and a package cannot be stored: only what this
        # run stored goes, not the folder that holds the stick's driver
        self.release(self.BUILD)
        self.stick()
        self.switch()
        used = self.installed("usb-storage")
        self.fail_unpack()
        out = self.run_it()
        self.assertIn("fetch=1", out)
        self.assertTrue((used / "PACKAGE").exists(), out)
        self.assertFalse(self.new_pkg("usb-wifi", self.BUILD).exists())

    def test_failure_keeps_a_package_it_replaced(self):
        # the same kernel build, the package made for another platform: replaced, then the next one
        # fails. The replaced one stays: the stick needs its drivers, which are the same
        self.release(self.BUILD)
        self.stick()
        self.switch()
        d = self.installed("usb-storage")
        (d / "PACKAGE").write_text((d / "PACKAGE").read_text().replace("platform=v4", "platform=other"))
        (self.root / "serve/usb-wifi.tar.gz").unlink()
        out = self.run_it()
        self.assertIn("fetch=1", out)
        self.assertIn("platform=v4\n", (d / "PACKAGE").read_text())

    def test_packages_of_another_system_are_refused(self):
        other = "00000000000000aa"
        for name, kw in (("platform", {"platform": "v4-time64"}),
                         ("two builds", {"builds": {"usb-wifi": other}, "manifest_build": ""}),
                         ("not the kernel's build", {"builds": {"usb-storage": other, "usb-wifi": other}}),
                         ("no build id", {"builds": {"usb-storage": "../../etc", "usb-wifi": "../../etc"}, "manifest_build": ""})):
            with self.subTest(name=name):
                self.stick()
                self.switch()
                self.release(self.NEW_BUILD, **kw)
                out = self.run_it()
                self.assertIn("fetch=1", out)
                self.assertEqual([p for p in (self.root / "cache/kernel6").rglob("PACKAGE")], [], out)
                self.assertEqual(self.calls(), [])

    def test_unpacked_package_must_name_the_build(self):
        # kpkg_unpack itself: the last check before the files are in place
        func = "".join(function_text(n) for n in ("kpkg_name_ok", "kpkg_field", "kpkg_unpack"))
        func = func.replace("/cache/", f"{self.root}/cache/")
        for build, ok in ((self.NEW_BUILD, True), (self.BUILD, False)):
            res = subprocess.run(["sh", "-c", f"TAR=tar\n{func}\nkpkg_unpack '{self.root}/serve/usb-wifi.tar.gz' usb-wifi {build} x"],
                                 capture_output=True, text=True, timeout=30)
            self.assertEqual(res.returncode == 0, ok)
            self.assertEqual(self.new_pkg("usb-wifi", build).exists(), ok)

    def test_retry_after_a_failed_kernel_write_reuses_the_packages(self):
        self.stick()
        self.switch()
        out = self.run_it(FLASH_RC="1")
        self.assertIn("rc=2", out)
        self.assertTrue((self.new_pkg("usb-storage") / "PACKAGE").exists(), "kept for the retry")
        self.assertFalse(self.staged().exists())
        (self.root / "downloads").unlink()
        (self.root / "failed_once").unlink(missing_ok=True)
        # room for the image only
        out = self.run_it(CACHE_FREE="330")
        self.assertIn("rc=0", out)
        self.assertNotIn("kernel6/pkg/", self.downloads())

    def test_packages_of_an_abandoned_update_go(self):
        # an update whose kernel write failed, then another release: not while a root is staged
        self.installed("usb-wifi")
        old = self.installed("usb-storage", build="00000000000000aa", sha="1" * 64)
        self.staged().write_bytes(b"pending")
        self.assertIn("fetch=0", self.run_it())
        self.assertTrue(old.exists())
        self.staged().unlink()
        self.assertIn("fetch=0", self.run_it())
        self.assertFalse(old.parent.exists())
        self.assertTrue((self.root / "cache/kernel6/pkg" / self.BUILD / "usb-wifi").exists(), "the running system's")

    def test_same_package_or_build_fetches_nothing_new(self):
        self.switch()
        sha = hashlib.sha256((self.root / "serve/usb-wifi.tar.gz").read_bytes()).hexdigest()
        d = self.installed("usb-wifi", sha=sha)
        self.assertIn("rc=0", self.run_it())
        self.assertNotIn("kernel6/pkg/", self.downloads())
        # another file for the same kernel build: the drivers are the same
        (d / ".sha256").write_text("2" * 64)
        self.release(self.BUILD)
        self.assertIn("rc=0", self.run_it())
        self.assertNotIn("kernel6/pkg/", self.downloads())


class IconArchive(unittest.TestCase):
    """drop_icons, icons_to_ram and icons_back alone: when the copy in RAM is made, and used"""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        r = self.root = pathlib.Path(self.tmp.name)
        for d in ("proc", "cache", "tmp", "stub", "data/harmony"):
            (r / d).mkdir(parents=True)
        self.icons, self.ram = r / "cache/icons.tar.gz", r / "tmp/ota_icons.tar.gz"
        self.old = os.urandom(300 * 1024)
        self.icons.write_bytes(self.old)
        (r / "stub/df").write_text('#!/bin/sh\necho "Filesystem 1K-blocks Used Available"; echo "mtd:data 9999 0 $FREE"\n')
        # CP_BAD: a copy to this file ends without an error, but one byte is wrong
        (r / "stub/cp").write_text('#!/bin/sh\n/bin/cp "$@" || exit 1\nfor last; do :; done\n'
                                   '[ "$last" != "$CP_BAD" ] || printf X | dd of="$last" bs=1 seek=9 conv=notrunc 2>/dev/null\n')
        for f in (r / "stub").iterdir():
            f.chmod(0o755)
        text = SCRIPT.read_text()
        self.spare = int(re.search(r"^PLUGIN_RAM_SPARE_KB=(\d+)$", text, re.M).group(1))
        func = f"PLUGIN_RAM_SPARE_KB={self.spare}\nICON_RAM=/tmp/ota_icons.tar.gz\n" + "".join(function_text(n) for n in (
            "flash_reserve_kb", "flash_free_kb", "flash_bytes", "icons_dest", "ram_free_kb", "drop_icons",
            "icons_gone_note", "icons_to_ram", "icons_back", "icons_back_or_gone"))
        self.func = re.sub(r"(?<![\w/.-])/(proc|cache|tmp|data)/", lambda m: f"{r}{m.group(0)}", func)

    def tearDown(self):
        self.tmp.cleanup()

    def run_it(self, command: str, free: int = 9000, ram: int = 60000, bad: pathlib.Path | str = "") -> str:
        (self.root / "proc/meminfo").write_text(f"MemAvailable: {ram} kB\n")
        env = {"PATH": f"{self.root}/stub:/usr/bin:/bin", "FREE": str(free), "CP_BAD": str(bad)}
        return subprocess.run(["sh", "-c", f"{self.func}\n{command}\necho rc=$?"], env=env, capture_output=True,
                              text=True, timeout=30).stdout

    def test_the_copy_leaves_ram_to_spare(self):
        for ram, kept in ((self.spare + 299, False), (self.spare + 300, True)):
            with self.subTest(ram=ram):
                self.icons.write_bytes(self.old)
                out = self.run_it("drop_icons 0 100", ram=ram)
                self.assertIn("rc=0", out)
                self.assertFalse(self.icons.exists())
                self.assertEqual(self.ram.exists(), kept)
                self.assertIn("waits in RAM" if kept else "deploy_hub.py", out)

    def test_a_bad_copy_in_ram_is_not_kept(self):
        out = self.run_it("drop_icons 0 100", bad=self.ram)
        self.assertFalse(self.ram.exists())
        self.assertIn("deploy_hub.py", out)

    def test_a_bad_copy_back_on_flash_is_not_used(self):
        self.icons.replace(self.ram)
        self.assertIn("rc=1", self.run_it("icons_back undo", bad=f"{self.icons}.new"))
        self.assertFalse(self.icons.exists())
        self.assertFalse(pathlib.Path(f"{self.icons}.new").exists())
        self.assertEqual(self.ram.read_bytes(), self.old, "still there for the next try")

    def test_the_reserve_stays_free_after_a_good_update(self):
        self.icons.replace(self.ram)
        need = 300 + 1
        self.assertIn("rc=1", self.run_it("icons_back", free=need + 255))
        self.assertFalse(self.icons.exists())
        self.assertIn("rc=0", self.run_it("icons_back", free=need + 256))
        self.assertEqual(self.icons.read_bytes(), self.old)
        self.assertFalse(self.ram.exists())
        # it was there before a failed update: without the reserve
        self.icons.replace(self.ram)
        self.assertIn("rc=1", self.run_it("icons_back undo", free=need - 1))
        self.assertIn("rc=0", self.run_it("icons_back undo", free=need))
        self.assertEqual(self.icons.read_bytes(), self.old)

    def test_an_archive_that_came_meanwhile_stays(self):
        self.ram.write_bytes(self.old)
        self.icons.write_bytes(b"the package's")
        self.assertIn("rc=0", self.run_it("icons_back"))
        self.assertEqual(self.icons.read_bytes(), b"the package's")
        self.assertFalse(self.ram.exists())


# the package's hub_util: ota-verify as in test_update_apply.py; flash-image fails while
# <root>/flash_fail exists (exit 1), or refuses before writing while <root>/flash_rc3 exists (exit 3)
K6_HUB_UTIL = """#!/bin/sh
case "$1" in
  ota-verify) [ $# -eq 3 ] && sed -n 's/.*"version": *"\\([^"]*\\)".*/\\1/p' "$2"; exit 0 ;;
  flash-image) [ -e "@ROOT@/flash_fail" ] && { echo "flash-image: write failed at 0x30000" >&2; exit 1; }
               [ -e "@ROOT@/flash_rc3" ] && { echo "flash-image: refused before anything was written" >&2; exit 3; }
               exit 0 ;;
esac
exit 1
"""


# One flash budget for <root>/data and <root>/cache (the 6.18 layout has one data partition):
# cp fails (half a file written) past <root>/budget bytes, df reports what is left. <root>/held
# holds what running programs keep on flash after being replaced (BUDGET_MV). A second name of a file
# (what update_trial.sh keeps) takes no room
BUDGET_CP = """#!/bin/sh
for last; do :; done
for src; do break; done
case "$last" in
  @ROOT@/data/*|@ROOT@/cache/*)
    if [ -f "$src" ]; then
      used=$(find @ROOT@/data @ROOT@/cache @ROOT@/held -type f ! -path "$last" -printf '%i %s\\n' | sort -u | awk '{s += $2} END {print s + 0}')
      if [ $((used + $(wc -c < "$src"))) -gt $(cat @ROOT@/budget) ]; then
        head -c $(( $(wc -c < "$src") / 2 )) "$src" > "$last"
        echo "cp: write error: No space left on device" >&2; exit 1
      fi
    fi ;;
esac
exec /bin/cp "$@"
"""
BUDGET_DF = """#!/bin/sh
used=$(find @ROOT@/data @ROOT@/cache @ROOT@/held -type f -printf '%i %s\\n' | sort -u | awk '{s += $2} END {print s + 0}')
echo "Filesystem 1K-blocks Used Available"; echo "mtd:data 9999 0 $(( ($(cat @ROOT@/budget) - used) / 1024 ))"
"""
# mv over a file that a process executes (<root>/proc/<pid>/exe): the
# process keeps the old file's blocks until it exits, so they stay counted (<root>/held)
BUDGET_MV = """#!/bin/sh
for last; do :; done
held=@ROOT@/held/$(echo "$last" | tr / _)
for exe in @ROOT@/proc/[0-9]*/exe; do
  [ "$(readlink "$exe")" = "$last" ] && [ -f "$last" ] && [ ! -e "$held" ] && ln "$last" "$held"
done
exec /bin/mv "$@"
"""


class StaleStockCopies(unittest.TestCase):
    """cleanup_stale on a 6.18 Hub removes the copies of stock programs (made by chmod -x on the
    stock union root up to 3.x) that came along with the data partition: paths the 6.18 root file
    system (/rom) does not have. A path /rom has stays; a stock-kernel Hub is left alone."""

    def run_cleanup(self, kernel: str, mounts: str = "overlay / overlay rw 0 0\n") -> pathlib.Path:
        import os
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        r = pathlib.Path(self.tmp.name)
        for f in ("usr/bin/hal", "usr/bin/watchdog", "usr/sbin/bluetoothd", "usr/bin/dbus-daemon",
                  "opt/luaworks/luaworks", "rom/usr/sbin/bluetoothd", "rom/usr/bin/lua"):
            (r / f).parent.mkdir(parents=True, exist_ok=True)
            (r / f).write_text("x")
        (r / "proc").mkdir()
        (r / "proc/mounts").write_text(mounts)
        (r / "stub").mkdir()
        (r / "stub/uname").write_text(f"#!/bin/sh\necho {kernel}\n")
        (r / "stub/uname").chmod(0o755)
        func = function_text("cleanup_stale")
        func = re.sub(r"(?<![\w/.$-])/(proc|cache|data)/", lambda m: f"{r}{m.group(0)}", func)
        func = func.replace("find / -xdev", f"find {r} -xdev").replace('"/rom$_p"', f'"{r}/rom$_p"')
        func = func.replace('rm -f "$_p"', f'rm -f "{r}$_p"')
        for d in ("-d /rom/usr ", "-e /rom/opt/luaworks ", "-e /rom/opt ", "rmdir /opt/luaworks ", "rmdir /opt "):
            func = func.replace(d, d.replace("/", f"{r}/", 1))
        (r / "harness.sh").write_text(func + "cleanup_stale\n")
        subprocess.run(["sh", str(r / "harness.sh")], env=dict(os.environ, PATH=f"{r}/stub:/usr/bin:/bin"),
                       check=True, timeout=60)
        return r

    def test_copies_removed_on_6_18(self):
        r = self.run_cleanup("6.18.65-harmony")
        self.assertFalse((r / "usr/bin/hal").exists())
        self.assertFalse((r / "usr/bin/watchdog").exists())
        self.assertFalse((r / "usr/bin/dbus-daemon").exists())
        self.assertFalse((r / "opt").exists(), "the emptied /opt goes too")
        self.assertTrue((r / "usr/sbin/bluetoothd").exists(), "a path the 6.18 root has stays")
        self.assertTrue((r / "rom/usr/bin/lua").exists())

    def test_stock_kernel_left_alone(self):
        r = self.run_cleanup("2.6.31--LSDK-9.2.0_U4.2007")
        self.assertTrue((r / "usr/bin/hal").exists())
        self.assertTrue((r / "opt/luaworks/luaworks").exists())

    def test_fallback_boot_without_overlay_left_alone(self):
        r = self.run_cleanup("6.18.65-harmony", mounts="rootfs / rootfs rw 0 0\n")
        self.assertTrue((r / "usr/bin/hal").exists())


class DoApplyKernel6(unittest.TestCase):
    def setUp(self):
        u = self.u = tua.UpdateApply("run_apply")
        u.setUp()
        r = self.root = u.root
        # the sandbox also for /proc and for the whole-root search of cleanup_stale
        text = u.script.read_text()
        text = re.sub(r"(?<![\w./])/proc/", f"{r}/proc/", text).replace("find / -xdev", f"find {r} -xdev")
        text = text.replace(" /dev/$_fh_m", f" {r}/dev/$_fh_m")   # flash_holds
        u.script.write_text(text)
        u.write(r / "proc/mtd", 'dev:    size   erasesize  name\nmtd1: 000f0000 00010000 "kernel"\n'
                                'mtd2: 00300000 00010000 "kernel2"\nmtd3: 00500000 00010000 "root"\n')
        u.write(r / "proc/mounts", "overlay / overlay rw 0 0\n")
        u.write(r / "proc/uptime", "500.00 400.00\n")
        u.write(r / "fakebin/uname", "#!/bin/sh\necho 6.18.65-harmony\n", 0o755)
        u.new_files["bin/hub_util"] = K6_HUB_UTIL.replace("@ROOT@", str(r))
        u.serve_bundle()
        u.write(r / "serve/manifest.json",
                f'{{"version": "{tua.NEW_VER}", "files": {{"kernel6/harmony-hub-flash.uImage": {{}}, '
                '"kernel6/harmony-hub-rootfs.sqfs": {}}}\n')
        u.write(r / "serve/kernel6/harmony-hub-flash.uImage", "K" * 4096)
        u.write(r / "serve/kernel6/harmony-hub-rootfs.sqfs", "R" * 4096)
        self.mark = r / "tmp/harmony_kernel_incomplete"

    def tearDown(self):
        self.u.tearDown()

    def apply(self):
        (self.root / "tmp/restarted").unlink(missing_ok=True)
        return self.u.run_apply()

    def fail_twice(self):
        (self.root / "flash_fail").write_text("")
        a = self.apply()
        (self.root / "flash_fail").unlink()
        return a

    def test_failed_kernel_write_fails_the_update(self):
        a = self.fail_twice()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertIn("kernel partition is incomplete", a.stdout)
        self.assertNotIn("applied successfully", a.stdout)
        self.assertIn("state=failed", (self.root / "tmp/hub_update.state").read_text())
        self.assertEqual(self.u.version(), tua.OLD_VER, "the version is not recorded")
        self.assertTrue(self.mark.exists())
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs").exists(), "no new root under an old kernel")
        self.assertIn("init.sh restart", self.u.restarted(), "the services restart, no reboot")

    def test_same_version_again_writes_the_kernel(self):
        self.fail_twice()
        # the restarted (new) hub_daemon writes its own version
        self.u.write(self.u.data / "VERSION", tua.NEW_VER + "\n")
        b = self.apply()
        self.assertEqual(b.returncode, 0, b.stdout + b.stderr)
        self.assertNotIn("not newer", b.stdout)
        self.assertIn("Linux 6.18 kernel written", b.stdout)
        self.assertFalse(self.mark.exists(), "a written kernel removes the mark")
        self.assertTrue((self.root / "cache/kernel6/rootfs.sqfs").exists())
        self.assertIn("safe_reboot.sh", self.u.restarted(), "the new kernel needs a reboot")

    def test_nothing_written_fails_and_survives_a_restart(self):
        """Both kernel writes refused before anything was erased (exit 3): the update fails, the
        version is not recorded, the services restart, the retry mark is on flash. After a restart
        (/tmp cleared) with the new daemon's version recorded, the same version runs again"""
        (self.root / "flash_rc3").write_text("")
        a = self.apply()
        (self.root / "flash_rc3").unlink()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertIn("can be restarted", a.stdout)
        self.assertNotIn("applied successfully", a.stdout)
        self.assertIn("state=failed", (self.root / "tmp/hub_update.state").read_text())
        self.assertEqual(self.u.version(), tua.OLD_VER)
        retry = self.root / "data/harmony/kernel_retry"
        self.assertTrue(retry.exists())
        self.assertFalse(self.mark.exists())
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs").exists())
        self.assertIn("init.sh restart", self.u.restarted())
        # the restart: RAM cleared, the new hub_daemon records its version
        for f in (self.root / "tmp").iterdir():
            if f.is_file():
                f.unlink()
        self.u.write(self.u.data / "VERSION", tua.NEW_VER + "\n")
        b = self.apply()
        self.assertEqual(b.returncode, 0, b.stdout + b.stderr)
        self.assertNotIn("not newer", b.stdout)
        self.assertIn("Linux 6.18 kernel written", b.stdout)
        self.assertFalse(retry.exists(), "a written kernel removes the retry mark")
        self.assertIn("safe_reboot.sh", self.u.restarted())

    def budget(self, free_kb: int, root_kb: int = 1024, icons: str | bytes | None = "I" * 300 * 1024,
               installed_icons: str | bytes | None = None):
        """One flash budget; icons: the package's icon archive (by default a new one, the largest
        file; None: the package has none, as the official ones); installed_icons: what
        /cache/icons.tar.gz holds before (default: the test's small old one)"""
        r = self.root
        (r / "held").mkdir(exist_ok=True)
        for name, fake in (("cp", BUDGET_CP), ("df", BUDGET_DF), ("mv", BUDGET_MV)):
            self.u.write(r / "fakebin" / name, fake.replace("@ROOT@", str(r)), 0o755)
        if icons is None:
            self.u.new_files.pop("icons.tar.gz", None)
        else:
            self.u.new_files["icons.tar.gz"] = icons
        if isinstance(installed_icons, bytes):
            (r / "cache/icons.tar.gz").write_bytes(installed_icons)
        elif installed_icons is not None:
            self.u.write(r / "cache/icons.tar.gz", installed_icons)
        self.u.serve_bundle()
        self.u.write(r / "serve/kernel6/harmony-hub-rootfs.sqfs", "R" * root_kb * 1024)
        used = sum(f.stat().st_size for d in ("data", "cache") for f in (r / d).rglob("*") if f.is_file())
        (r / "budget").write_text(str(used + free_kb * 1024))

    def test_package_that_does_not_fit_beside_the_staged_root_changes_nothing(self):
        """Room for the root image but not for the package beside it: stop before the install
        (before, the install stopped half way on every try)"""
        self.budget(1150 + 256)   # 256: the flash reserve (flash_reserve_kb)
        before = self.u.installed()
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertIn("Nothing was changed", a.stdout)
        self.assertNotIn("Could not write", a.stdout)
        self.assertEqual(self.u.installed(), before)
        self.assertEqual(self.u.version(), tua.OLD_VER)
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())

    def test_retry_after_a_failed_kernel_write_is_not_refused(self):
        """The retry is the only way out while the kernel partition is incomplete: its files are
        installed already (same MD5), so the room check must not ask for them again. 1900 KB:
        run 1 passes the check and fails the kernel write; before, the retry was refused here"""
        self.budget(1900 + 256)
        (self.root / "flash_fail").write_text("")
        a = self.apply()
        (self.root / "flash_fail").unlink()
        self.assertIn("kernel partition is incomplete", a.stdout)
        self.u.write(self.u.data / "VERSION", tua.NEW_VER + "\n")   # the restarted daemon
        b = self.apply()
        self.assertEqual(b.returncode, 0, b.stdout + b.stderr)
        self.assertNotIn("Nothing was changed", b.stdout)
        self.assertIn("Linux 6.18 kernel written", b.stdout)
        self.assertFalse(self.mark.exists())

    def test_unchanged_large_icon_archive_needs_no_room(self):
        """An icon archive the update does not change (1.6 MB, as in a real package) is not
        written, so it needs no room: 1700 KB free fits a 1 MB root image and the package (before,
        the check asked for the whole archive again and refused)"""
        icons = "".join(chr(65 + i % 26) for i in range(1600 * 1024))
        self.budget(1700, icons=icons, installed_icons=icons)
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertEqual(self.u.version(), tua.NEW_VER)

    def icon_budget(self, free_kb: int, same_in_package: bool = False):
        """A 900 KB icon archive that does not compress (flash_bytes counts it in full), installed;
        a 1 MB root image that fits only if it goes. same_in_package: the package carries the
        same archive (otherwise none, as the official packages)"""
        import os
        self.old_icons = os.urandom(900 * 1024)
        self.budget(free_kb, icons=self.old_icons if same_in_package else None, installed_icons=self.old_icons)
        return self.root / "cache/icons.tar.gz"

    def test_icon_archive_stays_when_the_update_does_not_fit_anyway(self):
        """Review of 73c2f2d1, point 2: the root image fits only without the archive, the package
        beside it does not fit even then. Before, kernel6_fetch removed the archive and the room
        check of the package then refused: the archive was gone for an update that was refused.
        Now nothing is removed and nothing is staged"""
        icons = self.icon_budget(500)
        before = self.u.installed()
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertIn("Nothing was changed", a.stdout)
        self.assertNotIn("icon archive", a.stdout.replace("fits only if the icon archive goes", ""))
        self.assertEqual(icons.read_bytes(), self.old_icons, "the archive stays")
        self.assertEqual(self.u.installed(), before)
        self.assertEqual(self.u.version(), tua.OLD_VER)
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())

    def test_icon_archive_goes_when_root_and_package_then_fit(self):
        """The root image and the package fit only without the archive: one decision, with both
        counted (install_room_check), then the image is copied (kernel6_store) and installed"""
        icons = self.icon_budget(1200)
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertIn("fits only if the icon archive goes", a.stdout)
        self.assertIn("the icon archive (", a.stdout)
        self.assertIn("build/deploy_hub.py", a.stdout)
        self.assertFalse(icons.exists())
        self.assertEqual(self.u.version(), tua.NEW_VER)
        self.assertTrue((self.root / "cache/kernel6/rootfs.sqfs").exists())
        self.assertIn("Linux 6.18 kernel written", a.stdout)

    def test_icon_archive_stays_when_the_package_brings_it_again(self):
        """A package that carries the same icon archive: with it installed the archive needs
        nothing (same MD5), without it all of it. So the estimate made as if it were gone
        (ICONS_GONE) decides: here the update would then not fit, and nothing is removed (an
        estimate with the archive in place removed it, then refused)"""
        icons = self.icon_budget(1000, same_in_package=True)
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertIn("Nothing was changed", a.stdout)
        self.assertEqual(icons.read_bytes(), self.old_icons, "the archive stays")
        self.assertEqual(self.u.version(), tua.OLD_VER)
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())

    def test_unused_web_ui_bundle_is_removed_before_the_room_is_measured(self):
        """An old bundle no page loads (the Hub had four of 435 KB): do_apply removes it
        (prune_www) before kernel6_fetch measures, so the update fits only with it gone"""
        import gzip
        import os
        r = self.root
        www = r / "cache/www"
        (www / "index.html.gz").write_bytes(gzip.compress(b'<script src="./assets/index-NOW12345.js">'))
        (www / "assets/index-NOW12345.js.gz").write_bytes(gzip.compress(b"app"))
        (www / "assets/index-OLD12345.js.gz").write_bytes(os.urandom(700 * 1024))
        self.budget(2050 - 700)
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertIn("Removed web UI files no page loads", a.stdout)
        self.assertFalse((www / "assets/index-OLD12345.js.gz").exists())
        self.assertEqual(self.u.version(), tua.NEW_VER)

    def issue_917(self, icons: bool):
        """Issue #917 (4.0.0 to 4.0.1 on a 64 MB Hub): hub_daemon, hub_rf and hub_btstack run
        during the install, with their compressed sizes on that Hub (540, 157 and 196 KB), and
        the root image is staged before the room check. 950 KB are left beside it, enough for the
        check that subtracted the old size of a running program (860 KB with the reserve), not
        for the install: 893 KB stay held by the old copies, then the SSH server needs 105 KB.
        icons: a 2 MB icon archive is installed (not in the package, as the official ones)"""
        r = self.root
        for i, (name, kb) in enumerate((("hub_daemon", 540), ("hub_rf", 157), ("hub_btstack", 196))):
            (self.u.data / "bin" / name).write_bytes(b"o" * kb * 1024)
            self.u.new_files[f"bin/{name}"] = b"n" * kb * 1024
            (r / f"proc/{101 + i}").mkdir(parents=True)
            (r / f"proc/{101 + i}/exe").symlink_to(self.u.data / "bin" / name)
        self.budget(950 + 1024, icons=None, installed_icons=os.urandom(2048 * 1024) if icons else None)

    def test_issue_917_icon_archive_goes_before_anything_is_written(self):
        """The room check counts the running programs' new copies in full (1318 KB with the
        reserve): the icon archive goes, then the update installs. Before #839 the check passed,
        the install stopped part way and left new and old programs side by side"""
        self.issue_917(icons=True)
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertNotIn("Could not write", a.stdout)
        self.assertIn("the icon archive (", a.stdout)
        self.assertFalse((self.root / "cache/icons.tar.gz").exists())
        self.assertEqual(self.u.version(), tua.NEW_VER)
        for name in ("hub_daemon", "hub_rf", "hub_btstack"):
            self.assertEqual((self.u.data / "bin" / name).read_bytes(), self.u.new_files[f"bin/{name}"], name)
        self.assertEqual((self.u.data / "bin/dropbearmulti").read_text(), self.u.new_files["bin/dropbearmulti"])

    def test_issue_917_without_icon_archive_changes_nothing(self):
        """The same Hub without the icon archive: refused before anything is written"""
        self.issue_917(icons=False)
        before = self.u.installed()
        a = self.apply()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertIn("Nothing was changed", a.stdout)
        self.assertNotIn("Could not write", a.stdout)
        self.assertEqual(self.u.installed(), before)
        self.assertEqual(self.u.version(), tua.OLD_VER)
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())

    def flash(self, kernel: bytes | None = None, root: bytes | None = None):
        """The release's manifest with the sizes and hashes of its images, and a flash that holds
        them (kernel over two partitions, erased flash behind each image) unless told otherwise"""
        r = self.root
        k = (r / "serve/kernel6/harmony-hub-flash.uImage").read_bytes()
        s = (r / "serve/kernel6/harmony-hub-rootfs.sqfs").read_bytes()
        files = {f"kernel6/{n}": {"size": len(d), "sha256": hashlib.sha256(d).hexdigest()}
                 for n, d in (("harmony-hub-flash.uImage", k), ("harmony-hub-rootfs.sqfs", s))}
        self.u.write(r / "serve/manifest.json", json.dumps({"version": tua.NEW_VER, "files": files}, indent=2))
        k = (k if kernel is None else kernel) + b"\xff" * 1024
        (r / "dev").mkdir(exist_ok=True)
        (r / "dev/mtd1").write_bytes(k[:3000])
        (r / "dev/mtd2").write_bytes(k[3000:])
        (r / "dev/mtd3").write_bytes((s if root is None else root) + b"\xff" * 4096)

    def ram(self, kb: int = 30000):
        self.u.write(self.root / "proc_meminfo", f"MemTotal: 60000 kB\nMemAvailable: {kb} kB\n")

    def test_same_system_image_is_not_written_and_the_icons_stay(self):
        """A Hub short of flash, and a release with the kernel and root file system it already runs.
        The update staged the image again, and the icon archive went to make room for it"""
        icons = self.icon_budget(1000)
        self.ram(0)
        self.flash()
        for f in (self.root / "serve/kernel6").iterdir():
            f.unlink()   # not even downloaded
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertIn("system image already", a.stdout)
        self.assertEqual(icons.read_bytes(), self.old_icons)
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs").exists())
        self.assertEqual(self.u.version(), tua.NEW_VER)
        self.assertIn("init.sh restart", self.u.restarted(), "no new system: the services restart, no reboot")

    def test_another_or_unsettled_system_is_written(self):
        """Anything but this very image on flash, with nothing pending, takes the whole path"""
        cases = {
            "kernel": lambda: self.flash(kernel=b"K" * 4095 + b"X"),
            "root": lambda: self.flash(root=b"R" * 4095 + b"X"),
            "unreadable": lambda: (self.root / "dev/mtd3").unlink(),
            "pending root": lambda: self.u.write(self.root / "cache/kernel6/rootfs.sqfs", "another root"),
            "staged programs": lambda: (self.root / "cache/kernel6/stage").mkdir(parents=True),
            "incomplete kernel": lambda: self.mark.write_text(""),
        }
        for name, change in cases.items():
            with self.subTest(name):
                self.tearDown()
                self.setUp()
                self.flash()
                change()
                a = self.apply()
                self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
                self.assertIn("Linux 6.18 kernel written", a.stdout)
                self.assertEqual((self.root / "cache/kernel6/rootfs.sqfs").read_text(), "R" * 4096)

    def test_icon_archive_comes_back_when_the_install_leaves_room(self):
        """The archive goes only for the running programs' second copies: once they stopped it
        fits beside the new root file system and is back before the restart"""
        r = self.root
        (self.u.data / "bin/hub_daemon").write_bytes(b"o" * 600 * 1024)
        self.u.new_files["bin/hub_daemon"] = b"n" * 600 * 1024
        self.u.new_files["scripts/init.sh"] = (
            f"#!/bin/sh\n[ \"$1\" = stop ] && rm -f {r}/held/*\n" + self.u.restart_script("new "))
        (r / "proc/101").mkdir(parents=True)
        (r / "proc/101/exe").symlink_to(self.u.data / "bin/hub_daemon")
        icons = self.icon_budget(1024 + 256 + 500)
        (self.u.data / "icons.tar.gz").symlink_to(r / "cache/icons.tar.gz")
        self.ram()
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertIn("waits in RAM", a.stdout)
        self.assertIn("back on flash", a.stdout)
        self.assertNotIn("deploy_hub.py", a.stdout)
        self.assertEqual(icons.read_bytes(), self.old_icons)
        self.assertEqual((self.u.data / "icons.tar.gz").read_bytes(), self.old_icons, "the link too")
        self.assertFalse((r / "tmp/ota_icons.tar.gz").exists())
        self.assertTrue((r / "cache/kernel6/rootfs.sqfs").exists())
        self.assertIn("safe_reboot.sh", self.u.restarted())

    def trial(self):
        """The real update_trial.sh, on the Hub and in the package. Its watcher starts only in
        end_trial, where hub_daemon answers when the new version works"""
        r = self.root

        def sandboxed(text: str) -> str:
            text = self.u.sandboxed(text)
            return re.sub(r"(?<![\w./])/proc/", f"{r}/proc/", text)
        text = sandboxed((SCRIPT.with_name("update_trial.sh")).read_text())
        text, n = re.subn(r"\$BB wget -q -T 5 -O - http://127.0.0.1:8089/health", "echo '\"hub_daemon\"'", text)
        self.assertEqual(n, 1)
        text, n = re.subn(r"\$\(pidof ", f"$({r}/trial_pidof ", text)
        self.assertEqual(n, 1)
        text, n = re.subn(r"(?m)^  sh (\S+/update_trial.sh) watch .*&$", "  : &", text)
        self.assertEqual(n, 1)
        self.u.write(self.u.data / "update_trial.sh", text, 0o755)
        self.u.new_files["scripts/update_trial.sh"] = text + "# new\n"
        self.u.write(self.u.data / "update.sh", self.u.script.read_text() + "# old\n", 0o755)
        self.u.new_files["scripts/update.sh"] = self.u.script.read_text()
        (r / "proc/101").mkdir(parents=True, exist_ok=True)
        (r / "proc/101/exe").unlink(missing_ok=True)
        (r / "proc/101/exe").symlink_to(self.u.data / "bin/hub_daemon")
        # (not in the PATH: update.sh would ask that hub_daemon for the activity)
        self.u.write(r / "trial_pidof", f"#!/bin/sh\n[ $1 = hub_daemon ] && [ ! -e {r}/broken ] && echo 101\n", 0o755)

    def end_trial(self, works: bool = True):
        r = self.root
        self.assertTrue((self.u.data / "update_prev/list").exists(), "a trial is on")
        for f in (r / "held").iterdir():   # the services have restarted
            f.unlink()
        if not works:
            (r / "broken").write_text("")
            (r / "proc/101/exe").unlink()   # stopped before the old programs come back
        env = {"PATH": f"{r}/fakebin:/usr/bin:/bin", "UPDATE_TRIAL_GOOD_SECS": "0", "UPDATE_TRIAL_POLL_SECS": "0",
               "UPDATE_TRIAL_LIMIT_SECS": "600" if works else "0"}
        subprocess.run(["sh", str(self.u.data / "update_trial.sh"), "watch"], env=env, check=True, timeout=60)
        self.assertFalse((self.u.data / "update_prev").exists(), "the trial is over")

    def same_image_short_of_flash(self):
        """The flash holds the release's image. A running program of 600 KB changes, and the icon
        archive has to go for its second copy"""
        r = self.root
        (self.u.data / "bin/hub_daemon").write_bytes(os.urandom(600 * 1024))
        self.u.new_files["bin/hub_daemon"] = os.urandom(600 * 1024)
        self.trial()
        icons = self.icon_budget(256 + 500)
        self.ram()
        self.flash()
        return icons

    def test_icon_archive_waits_for_the_end_of_the_trial(self):
        """The old programs keep their room until the new ones have proved to work (update_trial.sh):
        the services are not stopped for the archive, and its copy in RAM goes back afterwards"""
        for works in (True, False):
            with self.subTest(works=works):
                self.tearDown()
                self.setUp()
                old = (self.u.data / "VERSION").read_text()
                icons = self.same_image_short_of_flash()
                a = self.apply()
                self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
                self.assertIn("waits in RAM", a.stdout)
                self.assertIn("once this version has proved to work", a.stdout)
                self.assertIn("init.sh restart", self.u.restarted(), "no stop, no reboot")
                self.assertFalse(icons.exists())
                self.assertEqual((self.root / "tmp/ota_icons.tar.gz").read_bytes(), self.old_icons)
                self.end_trial(works)
                self.assertEqual(self.u.version() + "\n", tua.NEW_VER + "\n" if works else old)
                self.assertEqual(icons.read_bytes(), self.old_icons)
                self.assertFalse((self.root / "tmp/ota_icons.tar.gz").exists())

    def test_the_end_of_a_trial_never_starts_an_update(self):
        """An update.sh that does not know icons-back would take it for "apply\""""
        self.same_image_short_of_flash()
        self.assertEqual(self.apply().returncode, 0)
        self.u.write(self.u.data / "update.sh", f"#!/bin/sh\necho \"$*\" > {self.root}/ran\n", 0o755)
        self.end_trial()
        self.assertFalse((self.root / "ran").exists())

    def test_icon_archive_is_lost_with_a_new_image_during_a_trial(self):
        """The reboot into the new root file system comes before the end of the trial: the log says
        that the archive is gone"""
        icons = self.same_image_short_of_flash()
        self.flash(root=b"another root")
        (self.root / "budget").write_text(str(int((self.root / "budget").read_text()) + 1024 * 1024))
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertIn("waits in RAM", a.stdout)
        self.assertIn("deploy_hub.py", a.stdout)
        self.assertIn("safe_reboot.sh", self.u.restarted())
        self.assertFalse(icons.exists())
        self.assertFalse((self.root / "tmp/ota_icons.tar.gz").exists())

    def test_icon_archive_of_a_killed_run_comes_back(self):
        """kill -9 of the whole update: the next one puts the archive back before it measures"""
        r = self.root
        old = os.urandom(300 * 1024)
        (r / "cache/icons.tar.gz").unlink()
        (r / "tmp/ota_icons.tar.gz").write_bytes(old)
        self.u.new_files.pop("icons.tar.gz")
        self.u.serve_bundle()
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertLess(a.stdout.index("back on flash"), a.stdout.index("system image in the release"))
        self.assertEqual((r / "cache/icons.tar.gz").read_bytes(), old)

    def test_icon_archive_is_back_before_the_failure_is_recorded(self):
        """From state=failed on another update may start, and the light is the normal one again"""
        self.icon_budget(1000)
        self.ram()
        r = self.root
        cp = (r / "fakebin/cp").read_text()
        self.u.write(r / "fakebin/cp", cp.replace("#!/bin/sh\n", "#!/bin/sh\n"
                     f'case "$1" in */tmp/ota_icons.tar.gz) head -n 1 {r}/tmp/hub_update.state > {r}/state_seen ;; esac\n', 1), 0o755)
        self.assertNotEqual(self.fail_twice().returncode, 0)
        self.assertEqual((r / "state_seen").read_text(), "state=running\n")
        self.assertIn("state=failed", (r / "tmp/hub_update.state").read_text())

    def test_icon_archive_that_cannot_come_back_is_reported(self):
        """The new root file system waits on flash where the archive was: the log says it is gone"""
        icons = self.icon_budget(1000)
        self.ram()
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertFalse(icons.exists())
        self.assertIn("build/deploy_hub.py", a.stdout)
        self.assertFalse((self.root / "tmp/ota_icons.tar.gz").exists())

    def test_icon_archive_comes_back_after_a_failed_update(self):
        icons = self.icon_budget(1000)
        self.ram()
        a = self.fail_twice()
        self.assertNotEqual(a.returncode, 0, a.stdout)
        self.assertIn("waits in RAM", a.stdout)
        self.assertEqual(icons.read_bytes(), self.old_icons)
        self.assertFalse((self.root / "tmp/ota_icons.tar.gz").exists())

    def test_package_and_root_that_fit_are_installed(self):
        self.budget(2050)
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertEqual(self.u.version(), tua.NEW_VER)
        self.assertTrue((self.root / "cache/kernel6/rootfs.sqfs").exists())

    def test_long_device_name_room_for_the_root_image(self):
        """df names the flash with more than 20 characters: BusyBox wraps the name onto a line of
        its own unless -P is given. Before, kernel6_fetch read an empty free figure and refused
        ("/cache has  KB free") with room to spare"""
        self.budget(2050)
        r = self.root
        dev = "/dev/mapper/harmony-flash-volume"
        self.u.write(r / "fakebin/df", BUDGET_DF.replace("@ROOT@", str(r)).replace(
            'echo "mtd:data ',
            f'dev={dev}; for a; do case "$a" in -P*) dev="";; esac; done\n'
            f'[ -z "$dev" ] || {{ echo "$dev"; dev="                    "; }}\n'
            f'echo "${{dev:-{dev}}} '), 0o755)
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertNotIn("not checked", a.stdout)
        self.assertEqual(self.u.version(), tua.NEW_VER)
        self.assertTrue((r / "cache/kernel6/rootfs.sqfs").exists())

    def test_kill_9_during_the_install_leaves_no_staged_copy(self):
        """The apply subshell killed with -9 (an OOM kill) skips its EXIT trap: apply_locked
        removes the staged system image copy"""
        r = self.root
        self.u.write(r / "fakebin/cp", '#!/bin/sh\nfor last; do :; done\n'
                     'case "$last" in */hub_rf.new) kill -9 $PPID; exit 1 ;; esac\nexec /bin/cp "$@"\n', 0o755)
        a = self.apply()
        self.assertNotEqual(a.returncode, 0)
        self.assertFalse((r / "cache/kernel6/rootfs.sqfs.new").exists())

    def test_failed_package_copy_leaves_no_staged_copy(self):
        """The system image staged, then a package file cannot be written: apply_locked removes
        the staged copy"""
        a = self.u.run_apply(fail_cp="hub_rf")
        self.assertNotEqual(a.returncode, 0)
        self.assertIn("Could not write", a.stdout + a.stderr)
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())

    def test_cleanup_removes_a_staged_copy(self):
        new = self.root / "cache/kernel6/rootfs.sqfs.new"
        self.u.write(new, "R" * 4096)
        env = {"PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin"}
        subprocess.run(["sh", str(self.u.script), "cleanup"], capture_output=True, text=True, timeout=60, env=env)
        self.assertFalse(new.exists())

    def test_system_image_failures_stop_before_the_install(self):
        """A failed download or check of the system image, or no room for it: the update fails
        with nothing installed and the version unchanged, so it can run again"""
        before = self.u.installed()
        img = self.root / "serve/kernel6/harmony-hub-flash.uImage"
        for how in ("download", "room"):
            if how == "download":
                img.rename(img.with_suffix(".gone"))
                path = self.root / "fakebin/df"
                if path.exists():
                    path.unlink()
            else:
                img.with_suffix(".gone").rename(img)
                self.u.write(self.root / "fakebin/df",
                             '#!/bin/sh\necho "Filesystem 1K-blocks Used Available"; echo "x 10 10 0"\n', 0o755)
            a = self.apply()
            self.assertNotEqual(a.returncode, 0, how)
            self.assertIn("Nothing was changed", a.stdout, how)
            self.assertNotIn("applied successfully", a.stdout, how)
            self.assertEqual(self.u.version(), tua.OLD_VER, how)
            self.assertEqual(self.u.installed(), before, how)
            self.assertIn("state=failed", (self.root / "tmp/hub_update.state").read_text(), how)
            self.assertEqual(self.u.restarted(), "", how)

    def test_complete_update_settles_the_retry_mark(self):
        """A later update that completes (here a release without a system image) removes the retry
        mark; an incomplete kernel keeps its mark until a kernel is written"""
        retry = self.root / "data/harmony/kernel_retry"
        retry.write_text(tua.NEW_VER + "\n")
        self.mark.write_text("")
        self.u.write(self.root / "serve/manifest.json", f'{{"version": "{tua.NEW_VER}", "files": {{}}}}\n')
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertEqual(self.u.version(), tua.NEW_VER)
        self.assertFalse(retry.exists())
        self.assertTrue(self.mark.exists())

    def activity_busy_twice(self) -> None:
        """The package's busybox answers the activity query "busy" twice, then "idle"; act_calls counts"""
        r = self.root
        busy = '{"activity":"10","state":1,"busy":true,"queued":null,"sending":true}'
        idle = '{"activity":"10","state":2,"busy":false,"queued":null,"sending":false}'
        anchor = '    rel="${url%%\\?*}"; rel="${rel#*/ota/}"'
        self.assertIn(anchor, tua.FAKE_BUSYBOX)
        answer = ('    case "$url" in *127.0.0.1:8089/api/activity*)\n'
                  f'      n=$(cat "{r}/act_calls" 2>/dev/null || echo 0); echo $((n + 1)) > "{r}/act_calls"\n'
                  f"      [ $n -lt 2 ] && echo '{busy}' || echo '{idle}'; exit 0 ;;\n"
                  '    esac\n')
        self.u.new_files["bin/busybox"] = tua.FAKE_BUSYBOX.replace(anchor, answer + anchor)
        self.u.serve_bundle()

    def test_failed_kernel_step_waits_for_an_activity_switch(self):
        """After code 2 or 3 the services restart, as at the normal end not in the middle of an
        activity switch"""
        r = self.root
        self.activity_busy_twice()
        (r / "flash_rc3").write_text("")
        a = self.apply()
        (r / "flash_rc3").unlink()
        self.assertIn("can be restarted", a.stdout)
        self.assertIn("An activity switch is running", a.stdout)
        self.assertIn("init.sh restart", self.u.restarted())

    def test_kernel_step_waits_before_it_stops_the_radios(self):
        """hub_rf and hub_btstack send the steps of an activity switch: the kernel step stops them
        once the switch is over, and stages no root file system before that"""
        r = self.root
        self.activity_busy_twice()
        self.u.write(r / "fakebin/killall",
                     f"#!/bin/sh\ncase \"$*\" in *hub_rf*) cat '{r}/act_calls' > '{r}/calls_at_stop' 2>/dev/null ;; esac\n", 0o755)
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        self.assertEqual((r / "calls_at_stop").read_text(), "4\n", "stopped while the switch still ran")
        self.assertLess(a.stdout.index("Activity switch finished"), a.stdout.index("kernel written"), a.stdout)

    def test_kill_during_the_kernel_write(self):
        """The apply subshell killed with -9 while flash-image runs: apply_locked waits for the
        orphaned writer before it lets go of the lock, keeps the incomplete mark (set before the
        first try), drops the staged root file system and starts the services again"""
        r = self.root
        self.u.new_files["bin/hub_util"] = (
            "#!/bin/sh\n"
            "case \"$1\" in\n"
            "  ota-verify) [ $# -eq 3 ] && sed -n 's/.*\"version\": *\"\\([^\"]*\\)\".*/\\1/p' \"$2\"; exit 0 ;;\n"
            # the kill comes once the apply shell has noted the writer's pid, as an outside kill would
            f"  flash-image) while [ ! -s '{r}/tmp/harmony_kernel_step' ]; do /bin/sleep 0.01; done\n"
            f"    kill -9 $PPID; /bin/sleep 1\n"
            f"    [ -d '{r}/tmp/ota_update.lock' ] && : > '{r}/writer_done'; exit 1 ;;\n"
            "esac\nexit 1\n")
        # the harness's sleep returns at once, so kernel6_killed's wait (counted in sleeps) would
        # end before the writer: a short real sleep makes it wait as on the Hub
        self.u.write(r / "fakebin/sleep", "#!/bin/sh\nexec /bin/sleep 0.05\n", 0o755)
        self.u.serve_bundle()
        a = self.apply()
        self.assertEqual(a.returncode, 137, a.stdout)
        self.assertTrue((r / "writer_done").exists(), "the lock was let go before flash-image ended")
        self.assertIn("stopped during the kernel write", a.stdout)
        self.assertTrue(self.mark.exists(), "no incomplete mark after a kill during the kernel write")
        self.assertFalse((r / "cache/kernel6/rootfs.sqfs").exists())
        self.assertFalse((r / "tmp/harmony_stop").exists())
        self.assertFalse((r / "tmp/harmony_kernel_step").exists())
        self.assertIn("init.sh restart", self.u.restarted())

    def test_retry_mark_of_another_version_is_dropped(self):
        """A retry mark that names neither the running version nor the release (another version
        was put on since, by a deploy or a restore) lets nothing through and goes"""
        retry = self.root / "data/harmony/kernel_retry"
        retry.write_text("1.0.0\n")
        self.u.write(self.u.data / "VERSION", tua.NEW_VER + "\n")
        a = self.apply()
        self.assertIn("not newer", a.stdout)
        self.assertFalse(retry.exists())

    def test_mark_lets_no_older_version_through(self):
        self.mark.write_text("")
        # same major version, newer than the release (three fields: a fourth would make the
        # installed version a development build, and the release of its base the way back)
        maj, mi, pa = tua.NEW_VER.split(".")
        newer = f"{maj}.{mi}.{int(pa) + 1}"
        self.u.write(self.u.data / "VERSION", newer + "\n")
        c = self.apply()
        self.assertNotEqual(c.returncode, 0)
        self.assertIn("not newer", c.stdout)
        self.assertEqual(self.u.version(), newer)

    def test_archive_removed_before_room_check_on_crossing(self):
        """On a v4 -> v4-time64 crossing, hub_ota.tar.gz is removed before install_room_check"""
        self.u.write(self.u.data / "bin/hub_util", K6_HUB_UTIL.replace("@ROOT@", str(self.root)), 0o755)
        self.u.write(
            self.root / "serve/manifest.json",
            f'{{"version": "{tua.NEW_VER}", "platform": "v4-time64", '
            '"files": {"kernel6/harmony-hub-flash.uImage": {}, "kernel6/harmony-hub-rootfs.sqfs": {}}}\n',
        )
        seen = self.root / "tmp/tarball_during_df"
        self.u.write(
            self.root / "fakebin/df",
            f"#!/bin/sh\n"
            f"if [ -e '{self.root}/tmp/ota_update/hub_ota.tar.gz' ]; then echo present; else echo gone; fi >> '{seen}'\n"
            f"exec /bin/df \"$@\"\n",
            0o755,
        )
        a = self.apply()
        self.assertEqual(a.returncode, 0, a.stdout + a.stderr)
        lines = seen.read_text().splitlines()
        self.assertTrue(lines, "df was not called")
        self.assertTrue(all(l == "gone" for l in lines), lines)


class PruneWww(unittest.TestCase):
    """prune_www() alone: the web UI files no page loads go before the room is measured (bundles
    of earlier installs: a Hub had four 435 KB ones beside the one in use); what index.html names,
    and what that bundle names (its lazy chunks), stay. Nothing goes without a readable page."""

    def setUp(self):
        import gzip
        self.gzip = gzip
        self.tmp = tempfile.TemporaryDirectory()
        self.root = r = pathlib.Path(self.tmp.name)
        self.assets = r / "cache/www/assets"
        self.assets.mkdir(parents=True)
        body = re.sub(r"(?<![\w/.-])/(cache|tmp)/", lambda m: f"{r}{m.group(0)}", function_text("prune_www"))
        (r / "tmp").mkdir()
        (r / "f.sh").write_text(body + "\nprune_www\n")

    def tearDown(self):
        self.tmp.cleanup()

    def gz(self, rel: str, text: str):
        (self.root / "cache/www" / rel).write_bytes(self.gzip.compress(text.encode()))

    def run_it(self) -> str:
        return subprocess.run(["sh", str(self.root / "f.sh")], capture_output=True, text=True, timeout=30).stdout

    def test_unused_bundles_go_used_ones_stay(self):
        self.gz("index.html.gz", '<script src="./assets/index-CURRENT1.js"></script>'
                                 '<link href="./assets/index-CSSNOW12.css">')
        # the bundle imports the language chunk statically (android-app/vite.config.js)
        self.gz("assets/index-CURRENT1.js.gz", 'import "./web-languages-LANGNOW1.js"; import("./web-LAZYNOW1.js"); '
                                               'fetch("remote_render.wasm")')
        for keep in ("index-CSSNOW12.css.gz", "web-LAZYNOW1.js.gz", "web-languages-LANGNOW1.js.gz",
                     "remote_render.wasm.gz", "favicon-X.png"):
            (self.assets / keep).write_bytes(b"k" * 100)
        for old in ("index-OLDONE11.js.gz", "index-OLDTWO22.js.gz", "web-OLDLAZY1.js.gz", "index-OLDCSS11.css.gz",
                    "web-languages-LANGOLD1.js.gz"):
            (self.assets / old).write_bytes(b"o" * 2048)
        out = self.run_it()
        self.assertEqual(sorted(p.name for p in self.assets.iterdir()),
                         ["favicon-X.png", "index-CSSNOW12.css.gz", "index-CURRENT1.js.gz", "remote_render.wasm.gz",
                          "web-LAZYNOW1.js.gz", "web-languages-LANGNOW1.js.gz"])
        self.assertIn("Removed web UI files no page loads (10 KB)", out)
        self.assertFalse(list((self.root / "tmp").iterdir()), "its temporary file is removed")

    def test_no_page_removes_nothing(self):
        for name in ("index-OLDONE11.js.gz", "web-OLDLAZY1.js.gz"):
            (self.assets / name).write_bytes(b"o" * 2048)
        self.assertEqual(self.run_it(), "")
        self.assertEqual(len(list(self.assets.iterdir())), 2)


class RoomMeasurement(unittest.TestCase):
    """Exercise the real preflight with a missing result at each depth of the walk."""

    def check_room(self, fault, icons=True, expect_rc=None, setup_fn=None):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "cache").mkdir()
            if icons:
                (root / "cache/icons.tar.gz").write_bytes(b"x" * 4096)
            (root / "pkg/scripts").mkdir(parents=True)
            (root / "pkg/scripts/test.sh").write_bytes(b"abc")
            if setup_fn:
                setup_fn(root)
            funcs = "".join(function_text(n) for n in (
                "file_md5", "flash_bytes", "www_room_bytes", "install_room_kb", "room_need_kb",
                "install_room_check", "drop_icons", "icons_gone_note", "icons_to_ram", "ram_free_kb", "icons_dest", "pkg_dropbear", "link_kept"))
            funcs = re.sub(r"(?<![\w/.-])/(cache|data|etc|proc)/", lambda m: tmp + m[0], funcs)
            script = funcs + """
df() { echo header; echo 'flash 1000 935 65'; }
flash_free_kb() { echo 69; }
flash_reserve_kb() { echo 1; }
room_hint() { :; }
kpkg_hint() { :; }
gzip() { return 1; }
plugins_to_ram() { return 1; }
""" + fault + '\ninstall_room_check pkg\n'
            r = subprocess.run(["sh", "-c", script], cwd=root, capture_output=True, text=True, timeout=10)
            if expect_rc is None:
                self.assertNotEqual(r.returncode, 0, r.stdout)
            else:
                self.assertEqual(r.returncode, expect_rc, r.stdout)
            self.assertEqual(r.stderr, "")
            return r.stdout, (root / "cache/icons.tar.gz").exists()

    def test_file_measurement_failed(self):
        out, kept = self.check_room('wc() { return 1; }')
        self.assertIn("Could not measure", out)
        self.assertTrue(kept)

    def test_installed_file_measurement_failed(self):
        def setup(root):
            # the one file whose installed size counts: it is replaced at once
            (root / "cache/icons.tar.gz").write_bytes(b"FAIL_INSTALLED")
            (root / "pkg/icons.tar.gz").write_bytes(b"new icons")
        out, kept = self.check_room(
            'wc() { _d=$(cat); case "$_d" in *FAIL_INSTALLED*) return 1;; *) printf "%s" "$_d" | command wc -c;; esac; }',
            setup_fn=setup)
        self.assertIn("Could not measure", out)
        self.assertTrue(kept)

    def test_www_file_measurement_failed(self):
        def setup(root):
            (root / "pkg/www").mkdir(parents=True)
            (root / "pkg/www/index.html.gz").write_bytes(b"FAIL_WWW")
        out, kept = self.check_room(
            'wc() { _d=$(cat); case "$_d" in *FAIL_WWW*) return 1;; *) printf "%s" "$_d" | command wc -c;; esac; }',
            setup_fn=setup)
        self.assertIn("Could not measure", out)
        self.assertTrue(kept)

    def test_installed_www_measurement_failed(self):
        # Exercise both replacement and files removed by step E. Only the
        # installed file has the marker, so the package scan still succeeds.
        for name in ("index.html.gz", "assets/index-old.js.gz",
                     "assets/icons/old.png", "app/old.js"):
            with self.subTest(name=name):
                def setup(root):
                    (root / "pkg/www").mkdir(parents=True)
                    (root / "pkg/www/index.html.gz").write_bytes(b"new")
                    old = root / "cache/www" / name
                    old.parent.mkdir(parents=True)
                    old.write_bytes(b"FAIL_OLD")

                out, kept = self.check_room(
                    'wc() { _d=$(cat); case "$_d" in FAIL_OLD) return 1;; '
                    '*) printf "%s" "$_d" | command wc -c;; esac; }',
                    setup_fn=setup)
                self.assertIn("Could not measure", out)
                self.assertTrue(kept)

    def test_missing_reserve(self):
        out, kept = self.check_room('flash_reserve_kb() { :; }')
        self.assertIn("Could not measure", out)
        self.assertTrue(kept)

    def test_failed_icons_estimate_keeps_archive(self):
        out, kept = self.check_room('install_room_kb() { [ -z "$ICONS_GONE" ] || return 1; _irk_kb=66; }')
        self.assertIn("Nothing was changed: restart the Hub and run the update again.", out)
        self.assertTrue(kept)

    def test_no_icons_no_second_walk(self):
        out, _ = self.check_room('install_room_kb() { [ -z "$ICONS_GONE" ] || echo repeated >&2; _irk_kb=66; }',
                                 icons=False)
        self.assertIn("67 KB", out)

    def test_no_free_space_reading_after_removal(self):
        out, kept = self.check_room('install_room_kb() { _irk_kb=66; }\nflash_free_kb() { :; }', expect_rc=0)
        self.assertFalse(kept)

    def test_drop_icons_unreadable_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "cache").mkdir()
            (root / "cache/icons.tar.gz").write_bytes(b"FAIL_ICON")
            funcs = "".join(function_text(n) for n in ("flash_bytes", "icons_dest", "drop_icons"))
            funcs = re.sub(r"(?<![\w/.-])/(cache|data|etc|proc)/", lambda m: tmp + m[0], funcs)
            script = funcs + """
_fb_bytes=99999999
gzip() { return 1; }
wc() { _d=$(cat); case "$_d" in *FAIL_ICON*) return 1;; *) printf "%s" "$_d" | command wc -c;; esac; }
drop_icons 10 100
"""
            r = subprocess.run(["sh", "-c", script], cwd=root, capture_output=True, text=True, timeout=10)
            self.assertNotEqual(r.returncode, 0, r.stdout)
            self.assertEqual(r.stderr, "")
            self.assertTrue((root / "cache/icons.tar.gz").exists())

    def test_kernel6_fetch_unreadable_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "cache").mkdir()
            (root / "cache/icons.tar.gz").write_bytes(b"FAIL_ICON")
            (root / "proc").mkdir()
            (root / "proc/mtd").write_text("")
            (root / "proc/mounts").write_text("")
            (root / "tmp").mkdir()
            (root / "tmp/manifest.json").write_text(
                '{"kernel6/harmony-hub-flash.uImage": {}, "kernel6/harmony-hub-rootfs.sqfs": {}}'
            )
            (root / "tmp/harmony-hub-rootfs.sqfs").write_bytes(b"r" * (200 * 1024))
            funcs = "".join(function_text(n) for n in ("flash_bytes", "icons_dest", "flash_holds", "kernel6_same", "kernel6_fetch"))
            funcs = re.sub(r"(?<![\w/.-])/(cache|data|etc|proc)/", lambda m: tmp + m[0], funcs)
            script = f"""
TMPDIR="{tmp}/tmp"
K6=0
_fb_bytes=99999999
uname() {{ echo harmony; }}
download_retry() {{ :; }}
verify_files() {{ return 0; }}
kpkg_platform() {{ echo v4; }}
kpkg_prune() {{ :; }}
kpkg_plan() {{ KPKG_KB=0; }}
flash_free_kb() {{ echo 10; }}
flash_reserve_kb() {{ echo 1; }}
kpkg_hint() {{ :; }}
df() {{ echo header; echo 'flash 1000 990 10'; }}
gzip() {{ return 1; }}
wc() {{ _d=$(cat); case "$_d" in *FAIL_ICON*) return 1;; *) printf "%s" "$_d" | command wc -c;; esac; }}
""" + funcs + '\nkernel6_fetch\n'
            r = subprocess.run(["sh", "-c", script], cwd=root, capture_output=True, text=True, timeout=10)
            self.assertNotEqual(r.returncode, 0, r.stdout)
            self.assertEqual(r.stderr, "")
            self.assertNotIn("decided with the package's room check", r.stdout)
            self.assertTrue((root / "cache/icons.tar.gz").exists())


class InstallRoomKb(unittest.TestCase):
    """install_room_kb() alone on a crafted package, with the KB it must answer worked out by hand
    (sizes in KB; growth G and highest point P walked in install_bundle's order):
      (a new file stays beside the installed one: it adds its whole size, issue #917)
      scripts: init.sh 10 -> 12 (P 12, G 12); rcS.local new to /data/harmony (P 16, G 16);
               update.sh the same (skipped); rcS.local to /etc/init.d the same (skipped);
      config/cacert.pem the same (skipped);
      bin: hub_util 60 -> 66 (P 82, G 82); hub_daemon 500 -> 520 (P 602, G 602);
      lib: libbearssl the same (skipped);
      icons.tar.gz: A the same (skipped) / B changed, 1600 over 1600 (P 602 + 1600 = 2202);
      www: 300 -> 310 (P 612, G 612) / C 300 -> 2300 (P 2602);
    answer = P + 64: A 676, B 2266, C 2666.
    D: bin/busybox goes to /cache/bin/busybox (there the same: skipped, nothing to write: 0), not
       /data/harmony/bin.
    E: bin/dropbearmulti_ed25519 goes to /data/harmony/bin/dropbearmulti, 40 -> 50 (114), and only
       when root has an Ed25519 key (install_bundle skips it otherwise: 0)."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = r = pathlib.Path(self.tmp.name)
        text = SCRIPT.read_text()
        bins = re.search(r"^BUNDLE_BINS=.*$", text, re.M).group(0)
        funcs = "".join(function_text(n) for n in ("file_md5", "pkg_dropbear", "has_ed25519_user_key",
                                                  "icons_dest", "www_room_bytes", "link_kept", "flash_bytes",
                                                  "install_room_kb"))
        body = re.sub(r"(?<![\w/.-])/(data|cache|etc)/", lambda m: f"{r}{m.group(0)}", bins + "\n" + funcs)
        (r / "f.sh").write_text(body + '\ninstall_room_kb "$1" && echo "$_irk_kb"\n')
        self.pkg = r / "pkg"

    def tearDown(self):
        self.tmp.cleanup()

    def put(self, rel: str, kb: int, fill: str):
        """kb KB of bytes that do not compress (flash_bytes counts them whole), the same for the
        same fill"""
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(random.Random(fill).randbytes(kb * 1024))

    def scenario(self, icons_changed: bool, www_new_kb: int) -> int:
        P = "pkg/"
        self.put("data/harmony/init.sh", 10, "a"); self.put(P + "scripts/init.sh", 12, "A")
        self.put("data/harmony/update.sh", 20, "u"); self.put(P + "scripts/update.sh", 20, "u")
        self.put("etc/init.d/rcS.local", 4, "r"); self.put(P + "scripts/rcS.local", 4, "r")
        self.put("data/harmony/cacert.pem", 100, "c"); self.put(P + "config/cacert.pem", 100, "c")
        self.put("data/harmony/bin/hub_util", 60, "h"); self.put(P + "bin/hub_util", 66, "H")
        self.put("data/harmony/bin/hub_daemon", 500, "d"); self.put(P + "bin/hub_daemon", 520, "D")
        self.put("data/harmony/lib/libbearssl.so.0", 200, "l"); self.put(P + "lib/libbearssl.so.0", 200, "l")
        self.put("cache/icons.tar.gz", 1600, "i"); self.put(P + "icons.tar.gz", 1600, "I" if icons_changed else "i")
        self.put("cache/www/index.html.gz", 300, "w"); self.put(P + "www/index.html.gz", www_new_kb, "W")
        out = subprocess.run(["sh", str(self.root / "f.sh"), str(self.pkg)], capture_output=True, text=True, timeout=60)
        self.assertEqual(out.stderr, "")
        return int(out.stdout.strip())

    def run_fn(self) -> int:
        out = subprocess.run(["sh", str(self.root / "f.sh"), str(self.pkg)], capture_output=True, text=True, timeout=60)
        self.assertEqual(out.stderr, "")
        return int(out.stdout.strip())

    def test_d_busybox_destination(self):
        self.put("cache/bin/busybox", 100, "b"); self.put("pkg/bin/busybox", 100, "b")
        self.assertEqual(self.run_fn(), 0)

    def test_e_dropbear_name_and_key_gate(self):
        self.put("data/harmony/bin/dropbearmulti", 40, "o"); self.put("pkg/bin/dropbearmulti_ed25519", 50, "n")
        self.assertEqual(self.run_fn(), 0, "no Ed25519 key: install_bundle keeps the old server")
        home = self.root / "home/root"
        (home / ".ssh").mkdir(parents=True)
        (home / ".ssh/authorized_keys").write_text(tua.ED_KEY + "\n")
        (self.root / "etc").mkdir(exist_ok=True)
        (self.root / "etc/passwd").write_text(f"root:x:0:0:root:{home}:/bin/sh\n")
        self.assertEqual(self.run_fn(), 114)

    def test_f_compressible_file_counts_its_size_on_flash(self):
        """JFFS2 compresses: a program that gzip shrinks counts gzip size and a quarter plus 128
        bytes (flash_bytes), not its raw size. 400 KB of one byte: under 1 KB, so 0 + 64."""
        p = self.root / "pkg/bin/hub_daemon"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b"D" * 400 * 1024)
        self.assertEqual(self.run_fn(), 64)
        self.put("pkg/bin/hub_rf", 300, "R")
        self.assertEqual(self.run_fn(), 364, "a file that does not compress counts whole")

    def test_a_icons_unchanged(self):
        self.assertEqual(self.scenario(False, 310), 676)

    def test_b_icons_changed_applet_links_stay(self):
        self.assertEqual(self.scenario(True, 310), 2266)

    def test_c_web_ui_growth_above_the_highest_point(self):
        self.assertEqual(self.scenario(False, 2300), 2666)


if __name__ == "__main__":
    unittest.main()
