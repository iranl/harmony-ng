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
            # MV_FAIL_ON=<file>: only the rename onto that file; MV_CUT=1: the shell ends there
            "mv": '[ "${MV_FAIL:-}" = 1 ] && exit 1; for t; do :; done; '
                  'if [ "${t##*/}" = "${MV_FAIL_ON:-/}" ]; then [ "${MV_CUT:-}" = 1 ] && kill -9 $PPID; exit 1; fi; '
                  'exec /bin/mv "$@"',
            # CP_FAIL_ON=<file>: that copy fails half way (a full stick)
            "cp": 'for t; do :; done; '
                  'if [ "${t##*/}" = "${CP_FAIL_ON:-/}" ]; then echo half > "$t"; exit 1; fi; exec /bin/cp "$@"',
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
                                                  "k6_stick_dir", "k6_tmp_drop", "k6_stick_settle",
                                                  "kernel6_fetch", "kernel6_incomplete", "kernel6_not_written",
                                                  "kernel_retry_early", "kernel6_flash", "kernel6_stick", "stage_commit",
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
K6_USB_MNT='{r}/usb'
K6_DEFER_KB=0
K6_PF=v4
install_room_kb() {{ _irk_kb=100; }}
download_retry() {{ echo "${{1%%\\?*}}" >> '{r}/downloads'; cp "{r}/serve/$(basename "${{1%%\\?*}}")" "$2" 2>/dev/null; }}
# as hub_util ota-verify for the files the manifest gives a SHA-256 (the images here have none)
verify_files() {{
  [ "${{BAD_SIG:-}}" != 1 ] || return 1
  case "$1" in "kernel6/${{BAD_FILE:-none}}="*) return 1 ;; esac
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

    def test_uboot_ng_layout_writes_one_kernel_partition(self):
        # booted by U-Boot-NG: one "kernel" partition (1.875 MB at 0x70000), no "kernel2"
        (self.root / "proc/mtd").write_text(
            'dev:    size   erasesize  name\nmtd0: 00010000 00010000 "u-boot"\n'
            'mtd1: 00050000 00010000 "u-boot-ng"\nmtd2: 00010000 00010000 "u-boot-env"\n'
            'mtd3: 001e0000 00010000 "kernel"\nmtd4: 003a0000 00010000 "root"\n')
        out = self.run_it()
        self.assertIn("rc=0", out)
        self.assertEqual(len(self.calls()), 1)
        self.assertRegex(self.calls()[0], r"flash-image \S+harmony-hub-flash.uImage /dev/mtd3 stop=yes$")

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

    def tag(self) -> pathlib.Path:
        return self.root / "cache/kernel6/rootfs.sqfs.kernel"

    def tagged_kernel(self) -> None:
        """a kernel whose uImage data CRC (header bytes 24-27) is 12ab007f"""
        (self.root / "serve/harmony-hub-flash.uImage").write_bytes(b"K" * 24 + b"\x12\xab\x00\x7f" + b"K" * 972)

    def test_staged_root_is_tagged_with_its_kernel(self):
        """init (build/kernel6/init.c) writes the staged root only under the kernel of this tag"""
        self.tagged_kernel()
        self.assertIn("rc=0", self.run_it())
        self.assertEqual(self.tag().read_text(), "12ab007f\n")

    def test_failed_kernel_write_removes_the_tag_with_the_root(self):
        self.tagged_kernel()
        self.assertIn("rc=2", self.run_it(FLASH_RC="1"))
        self.assertFalse(self.staged().exists())
        self.assertFalse(self.tag().exists())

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

    def test_stick_system_stops_before_anything(self):
        # booted from a USB stick (U-Boot-NG): the flash is read-only, no kernel partition
        (self.root / "proc/cmdline").write_text("console=ttyS0,115200 harmony.usb=test1 rootwait\n")
        (self.root / "proc/mtd").write_text(
            'dev:    size   erasesize  name\nmtd0: 01000000 00010000 "flash"\nmtd1: 00010000 00010000 "mfg"\n')
        out = self.run_it()
        self.assertIn("fetch=1", out)
        self.assertIn("USB stick", out)
        self.assertIn("Nothing was changed", out)
        self.assertFalse((self.root / "downloads").exists())
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())
        self.assertFalse(self.staged().exists())
        self.assertEqual(self.calls(), [])

    def stick_release(self) -> pathlib.Path:
        """booted from the stick system "main", and a release with the USB kernel (data CRC
        12ab007f); the system's folder on the stick with its running kernel and root"""
        r = self.root
        (r / "proc/cmdline").write_text("console=ttyS0,115200 harmony.usb=main rootwait\n")
        (r / "proc/mtd").write_text(
            'dev:    size   erasesize  name\nmtd0: 01000000 00010000 "flash"\nmtd1: 00010000 00010000 "mfg"\n')
        (r / "tmpdir/manifest.json").write_text(
            '{"files": {"kernel6/harmony-hub-flash.uImage": {}, "kernel6/harmony-hub-usb.uImage": {}, '
            '"kernel6/harmony-hub-rootfs.sqfs": {}}}')
        (r / "serve/harmony-hub-usb.uImage").write_bytes(b"U" * 24 + b"\x12\xab\x00\x7f" + b"U" * 972)
        s = r / "usb/harmony/main"
        s.mkdir(parents=True)
        (s / "uImage").write_bytes(b"O" * 1000)
        (s / "rootfs.sqfs").write_bytes(b"o" * 2048)
        return s

    def test_stick_system_gets_the_new_kernel_and_root(self):
        """full update of a stick system: the USB kernel and the root on the stick, nothing on the
        flash; the root in place at the next boot (usb_root.sh), with the tag of its kernel"""
        s = self.stick_release()
        out = self.run_it()
        self.assertIn("fetch=0", out)
        self.assertIn("rc=0", out, out)
        self.assertEqual(self.calls(), [], "no flash write")
        downloads = (self.root / "downloads").read_text()
        self.assertIn("kernel6/harmony-hub-usb.uImage", downloads)
        self.assertNotIn("harmony-hub-flash.uImage", downloads)
        self.assertEqual((s / "uImage").read_bytes()[24:28], b"\x12\xab\x00\x7f")
        self.assertEqual((s / "rootfs.sqfs.new").read_bytes(), b"R" * 2048)
        self.assertEqual((s / "rootfs.sqfs.new.kernel").read_text(), "12ab007f\n")
        self.assertEqual((s / "rootfs.sqfs").read_bytes(), b"o" * 2048, "the running root stays")
        self.assertEqual(sorted(p.name for p in s.iterdir()),
                         ["rootfs.sqfs", "rootfs.sqfs.new", "rootfs.sqfs.new.kernel", "uImage"])
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())
        self.assertFalse(self.staged().exists(), "nothing staged for the flash")

    def test_stick_system_whose_rename_fails_keeps_the_old_system(self):
        s = self.stick_release()
        out = self.run_it(MV_FAIL="1")
        self.assertIn("rc=3", out)
        self.assertIn("old system stays", out)
        self.assertEqual((s / "uImage").read_bytes(), b"O" * 1000)
        self.assertEqual(sorted(p.name for p in s.iterdir()), ["rootfs.sqfs", "uImage"])
        self.assertEqual((self.root / "data/harmony/kernel_retry").read_text().strip(), "9.9.9")

    def test_stick_system_whose_copies_went_meanwhile_leaves_the_folder(self):
        """another tool between the download and the renames: it removed one of this update's copies
        or both, and put its own kernel and waiting root in place; those stay, with their tag"""
        s = self.stick_release()
        harness = self.harness.read_text()
        for gone in (("uImage.tmp", "rootfs.sqfs.tmp"), ("rootfs.sqfs.tmp",), ("uImage.tmp",)):
            with self.subTest(gone=gone):
                rm = " ".join(f'"$K6_STICK/{n}"' for n in gone)
                self.harness.write_text(harness.replace(
                    "kernel6_stick() {",
                    f"kernel6_stick() {{ rm -f {rm}; "
                    "printf P > \"$K6_STICK/uImage\"; printf p > \"$K6_STICK/rootfs.sqfs.new\"; "
                    "echo 50505050 > \"$K6_STICK/rootfs.sqfs.new.kernel\";", 1))
                out = self.run_it()
                self.assertIn("rc=3", out)
                self.assertIn("copies on the USB stick are gone", out)
                self.assertEqual((s / "uImage").read_bytes(), b"P")
                self.assertEqual((s / "rootfs.sqfs.new").read_bytes(), b"p")
                self.assertEqual((s / "rootfs.sqfs.new.kernel").read_text(), "50505050\n")
                self.assertEqual((self.root / "data/harmony/kernel_retry").read_text().strip(), "9.9.9")

    OLD = ["rootfs.sqfs", "uImage"]

    def next_boot(self, s: pathlib.Path) -> tuple[bytes, bytes]:
        """(kernel, root) after usb_root.sh at the next boot"""
        subprocess.run(["sh", str(REPO_DIR / "build/kernel6/usb_root.sh"), "--new", str(s)], check=True, capture_output=True)
        return (s / "uImage").read_bytes()[:1], (s / "rootfs.sqfs").read_bytes()[:1]

    def test_stick_system_renames_the_kernel_last(self):
        """a power cut at the kernel's rename: the old kernel boots with the old root"""
        s = self.stick_release()
        self.run_it(MV_FAIL_ON="uImage", MV_CUT="1")
        self.assertTrue((s / "rootfs.sqfs.new").exists(), "the root is there, the kernel is not")
        self.assertEqual(self.next_boot(s), (b"O", b"o"))

    def test_stick_system_whose_copy_fails_changes_nothing(self):
        s = self.stick_release()
        for name in ("uImage.tmp", "rootfs.sqfs.tmp"):
            out = self.run_it(CP_FAIL_ON=name)
            self.assertIn("fetch=1", out, name)
            self.assertIn("Nothing was changed", out)
            self.assertEqual(sorted(p.name for p in s.iterdir()), self.OLD, name)
            self.assertEqual(self.next_boot(s), (b"O", b"o"))

    def test_stick_system_checks_both_images_against_the_manifest(self):
        s = self.stick_release()
        for name in ("harmony-hub-usb.uImage", "harmony-hub-rootfs.sqfs"):
            out = self.run_it(BAD_FILE=name)
            self.assertIn("fetch=1", out, name)
            self.assertIn(f"kernel6/{name} does not match", out)
            self.assertEqual(sorted(p.name for p in s.iterdir()), self.OLD, name)

    def test_stick_system_without_room_stops(self):
        """more than the image itself: 1 MB stays free on the stick"""
        s = self.stick_release()
        out = self.run_it(CACHE_FREE="1000")
        self.assertIn("fetch=1", out)
        self.assertEqual(sorted(p.name for p in s.iterdir()), self.OLD)

    def test_stick_system_drops_the_copies_of_a_cut_update(self):
        s = self.stick_release()
        for name in ("rootfs.sqfs.tmp", "uImage.tmp"):
            (s / name).write_bytes(b"cut")
        self.assertIn("fetch=1", self.run_it(BAD_SIG="1"))
        self.assertEqual(sorted(p.name for p in s.iterdir()), self.OLD)

    def test_stick_system_drops_cut_copies_before_the_first_download(self):
        """their room counts for the new ones: gone before anything is fetched"""
        s = self.stick_release()
        for name in ("rootfs.sqfs.tmp", "uImage.tmp"):
            (s / name).write_bytes(b"cut")
        self.harness.write_text(self.harness.read_text().replace(
            "download_retry() {", f"download_retry() {{ ls '{s}' | tr '\\n' ' ' >> '{self.root}/stick'; echo >> '{self.root}/stick';", 1))
        self.assertIn("rc=0", self.run_it())
        self.assertEqual((self.root / "stick").read_text().splitlines()[0].split(), self.OLD)

    def test_stick_system_stores_a_late_root_on_the_stick(self):
        """the root that fits only without the icon archive (kernel6_store) goes to the system's
        folder too, not to /cache"""
        s = self.stick_release()
        (self.root / "cache/icons.tar.gz").write_bytes(os.urandom(400 * 1024))
        out = self.run_it(CACHE_FREE="1000")
        self.assertIn("decided with the package's room check", out)
        self.assertIn("rc=0", out, out)
        self.assertEqual((s / "rootfs.sqfs.new").read_bytes(), b"R" * 2048)
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.new").exists())

    def test_stick_system_puts_a_waiting_root_without_tag_in_place(self):
        """as usb_root.sh at the boot: a root an older usb_boot.sh left without a tag goes in place"""
        s = self.stick_release()
        (s / "rootfs.sqfs.new").write_bytes(b"p" * 100)
        self.assertIn("fetch=1", self.run_it(BAD_SIG="1"))
        self.assertEqual((s / "rootfs.sqfs").read_bytes(), b"p" * 100)
        self.assertEqual(sorted(p.name for p in s.iterdir()), self.OLD)

    def test_stick_system_clears_the_retry_mark(self):
        (self.root / "data/harmony/kernel_retry").write_text("9.9.9\n")
        self.stick_release()
        self.assertIn("rc=0", self.run_it())
        self.assertFalse((self.root / "data/harmony/kernel_retry").exists())

    def test_stick_system_keeps_the_update_light(self):
        """the stick writes take a while: the light stays on "updating" (led_keep)"""
        self.stick_release()
        self.harness.write_text(self.harness.read_text().replace(
            "kernel6_fetch\nf=$?",
            f"LED_UPDATING=1\nled_keep() {{ echo keep >> '{self.root}/led'; }}\nkernel6_fetch\nf=$?", 1))
        self.assertIn("rc=0", self.run_it())
        self.assertEqual((self.root / "led").read_text().split(), ["keep"])

    def test_stick_system_frees_the_kernels_ram_early(self):
        """the USB kernel is on the stick, not in RAM, when the root file system comes"""
        s = self.stick_release()
        (self.root / "serve/harmony-hub-rootfs.sqfs").unlink()
        self.harness.write_text(self.harness.read_text().replace(
            "download_retry() {", f"download_retry() {{ ls '{self.root}/tmpdir' >> '{self.root}/ram'; ls '{s}' >> '{self.root}/stick';", 1))
        out = self.run_it()
        self.assertIn("fetch=1", out)
        self.assertNotIn("harmony-hub-usb.uImage", (self.root / "ram").read_text())
        self.assertIn("uImage.tmp", (self.root / "stick").read_text())
        self.assertEqual(sorted(p.name for p in s.iterdir()), self.OLD)

    def test_stick_system_finishes_a_waiting_update_first(self):
        """updated (from a PC) without a restart since, then an update that fails: the first one's
        kernel and root stay a pair"""
        s = self.stick_release()
        (s / "uImage").write_bytes(b"P" * 24 + b"\x01\x02\x03\x04" + b"P" * 100)
        (s / "rootfs.sqfs.new").write_bytes(b"p" * 100)
        (s / "rootfs.sqfs.new.kernel").write_text("01020304\n")
        self.assertIn("rc=3", self.run_it(MV_FAIL_ON="uImage"))
        self.assertEqual(self.next_boot(s), (b"P", b"p"))
        # one of another kernel goes, as at the boot
        (s / "rootfs.sqfs.new").write_bytes(b"x" * 100)
        (s / "rootfs.sqfs.new.kernel").write_text("")
        self.assertIn("rc=3", self.run_it(MV_FAIL_ON="uImage"))
        self.assertEqual(self.next_boot(s), (b"P", b"p"))

    def test_stick_system_without_its_folder_stops(self):
        s = self.stick_release()
        (s / "uImage").unlink()
        out = self.run_it()
        self.assertIn("fetch=1", out)
        self.assertIn("Nothing was changed", out)
        self.assertFalse((self.root / "downloads").exists())

    def test_stick_system_with_a_bad_name_stops(self):
        self.stick_release()
        (self.root / "proc/cmdline").write_text("console=ttyS0,115200 harmony.usb=../x\n")
        out = self.run_it()
        self.assertIn("fetch=1", out)
        self.assertEqual(self.calls(), [])

    def test_flash_boot_with_other_arguments_updates(self):
        (self.root / "proc/cmdline").write_text("console=ttyS0,115200 xharmony.usb=1\n")
        self.assertIn("rc=0", self.run_it())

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

    def stick_boot(self) -> None:
        """booted from a USB stick (U-Boot-NG): the flash read-only, no kernel partition"""
        (self.root / "proc/cmdline").write_text("console=ttyS0,115200 harmony.usb=main rootwait\n")
        (self.root / "proc/mtd").write_text(
            'dev:    size   erasesize  name\nmtd0: 01000000 00010000 "flash"\nmtd1: 00010000 00010000 "mfg"\n')

    def test_stick_system_with_the_releases_build_updates_the_programs(self):
        """every release lists the system image: one of the build the stick runs is not new, and
        updates the programs as a release without one"""
        self.release(self.BUILD)
        self.stick_boot()
        out = self.run_it()
        self.assertIn("fetch=0", out)
        self.assertIn("only the programs are updated", out)
        self.assertNotIn("Nothing was changed", out)
        self.assertFalse((self.root / "downloads").exists())
        self.assertFalse(self.staged().exists())
        self.assertEqual(self.calls(), [])

    def test_stick_system_with_another_build_stops(self):
        self.stick_boot()
        out = self.run_it()
        self.assertIn("fetch=1", out)
        self.assertIn("another Linux 6.18 build", out)
        self.assertIn("Nothing was changed", out)
        self.assertFalse((self.root / "downloads").exists())
        self.assertFalse(self.staged().exists())
        self.assertEqual(self.calls(), [])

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
# holds what running programs keep on flash after being replaced (BUDGET_MV)
BUDGET_CP = """#!/bin/sh
for last; do :; done
for src; do break; done
case "$last" in
  @ROOT@/data/*|@ROOT@/cache/*)
    if [ -f "$src" ]; then
      used=$(find @ROOT@/data @ROOT@/cache @ROOT@/held -type f ! -path "$last" -printf '%s\\n' | awk '{s += $1} END {print s + 0}')
      if [ $((used + $(wc -c < "$src"))) -gt $(cat @ROOT@/budget) ]; then
        head -c $(( $(wc -c < "$src") / 2 )) "$src" > "$last"
        echo "cp: write error: No space left on device" >&2; exit 1
      fi
    fi ;;
esac
exec /bin/cp "$@"
"""
BUDGET_DF = """#!/bin/sh
used=$(find @ROOT@/data @ROOT@/cache @ROOT@/held -type f -printf '%s\\n' | awk '{s += $1} END {print s + 0}')
echo "Filesystem 1K-blocks Used Available"; echo "mtd:data 9999 0 $(( ($(cat @ROOT@/budget) - used) / 1024 ))"
"""
# mv over a file that a process executes (<root>/proc/<pid>/exe): the
# process keeps the old file's blocks until it exits, so they stay counted (<root>/held)
BUDGET_MV = """#!/bin/sh
for last; do :; done
held=@ROOT@/held/$(echo "$last" | tr / _)
for exe in @ROOT@/proc/[0-9]*/exe; do
  [ "$(readlink "$exe")" = "$last" ] && [ -f "$last" ] && [ ! -e "$held" ] && /bin/cp "$last" "$held"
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

    def test_kill_9_on_a_stick_system_drops_its_copies(self):
        """booted from the stick system "main": the apply subshell killed with -9 after
        kernel6_fetch put its copies beside the running system; apply_locked removes them"""
        r = self.root
        self.u.write(r / "proc/cmdline", "console=ttyS0,115200 harmony.usb=main rootwait\n")
        self.u.write(r / "proc/mtd", 'dev:    size   erasesize  name\nmtd0: 01000000 00010000 "flash"\n')
        self.u.write(r / "serve/manifest.json",
                     f'{{"version": "{tua.NEW_VER}", "files": {{"kernel6/harmony-hub-flash.uImage": {{}}, '
                     '"kernel6/harmony-hub-usb.uImage": {}, "kernel6/harmony-hub-rootfs.sqfs": {}}}\n')
        self.u.write(r / "serve/kernel6/harmony-hub-usb.uImage", "U" * 4096)
        s = r / "usb/harmony/main"
        self.u.write(s / "uImage", "O" * 100)
        self.u.write(s / "rootfs.sqfs", "o" * 100)
        self.u.write(r / "fakebin/cp", '#!/bin/sh\nfor last; do :; done\n'
                     f'case "$last" in */hub_rf.new) ls "{s}" > "{r}/at_kill"; kill -9 $PPID; exit 1 ;; esac\n'
                     'exec /bin/cp "$@"\n', 0o755)
        a = self.u.run_apply(extra_env={"K6_USB_MNT": str(r / "usb")})
        self.assertNotEqual(a.returncode, 0)
        self.assertEqual((r / "at_kill").read_text().split(), ["rootfs.sqfs", "rootfs.sqfs.tmp", "uImage", "uImage.tmp"])
        self.assertEqual(sorted(p.name for p in s.iterdir()), ["rootfs.sqfs", "uImage"], a.stdout + a.stderr)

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
                "install_room_check", "drop_icons", "icons_dest", "pkg_dropbear", "link_kept"))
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
            (root / "proc/cmdline").write_text("console=none\n")
            (root / "tmp/manifest.json").write_text(
                '{"kernel6/harmony-hub-flash.uImage": {}, "kernel6/harmony-hub-rootfs.sqfs": {}}'
            )
            (root / "tmp/harmony-hub-rootfs.sqfs").write_bytes(b"r" * (200 * 1024))
            funcs = "".join(function_text(n) for n in ("flash_bytes", "icons_dest", "k6_stick_dir", "k6_tmp_drop", "kernel6_fetch"))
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
