"""build/kernel6/usb_boot.sh, the systems on a USB stick that U-Boot-NG boots, in a host sandbox:
a stick boot's /usb (USB_BOOT_USB) and mount table, so install, default, off, list and update run
on a folder as on the stick."""
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO / "build" / "kernel6" / "usb_boot.sh"
sys.path.insert(0, str(REPO / "tests"))
from hub_harness import HubHarness, build_hub_daemon_test  # noqa: E402

PORT = 8960


class UsbBoot(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        self.usb = self.root / "usb"
        (self.usb / "harmony").mkdir(parents=True)
        self.mounts = self.root / "mounts"
        self.mounts.write_text(f"/dev/sda {self.usb} ext4 rw 0 0\n")
        self.cmdline = self.root / "cmdline"
        self.cmdline.write_text("console=none harmony.usb=main\n")
        self.lock = self.root / "ota_update.lock"
        self.pskeys = self.root / "firmware"
        self.pskeys.mkdir()
        (self.pskeys / "csr8811-a08.psr").write_text("pskey")
        self.kernel = self.root / "uImage"
        self.kernel.write_bytes(b"K" * 100)
        self.rootfs = self.root / "rootfs.sqfs"
        self.rootfs.write_bytes(b"R" * 100)

    def tearDown(self):
        self.tmp.cleanup()

    def run_script(self, *args):
        env = dict(os.environ, USB_BOOT_USB=str(self.usb), USB_BOOT_MOUNTS=str(self.mounts),
                   USB_BOOT_CMDLINE=str(self.cmdline), USB_BOOT_PSKEYS=str(self.pskeys),
                   USB_BOOT_LOCK=str(self.lock))
        return subprocess.run(["sh", str(SCRIPT), *args], capture_output=True, text=True, timeout=30, env=env)

    def install(self, name):
        return self.run_script("install", name, str(self.kernel), str(self.rootfs))

    def test_install_puts_the_system_and_the_pskeys(self):
        res = self.install("test")
        self.assertEqual(res.returncode, 0, res.stderr)
        s = self.usb / "harmony" / "test"
        self.assertEqual((s / "uImage").read_bytes(), b"K" * 100)
        self.assertEqual((s / "rootfs.sqfs").read_bytes(), b"R" * 100)
        self.assertEqual((s / "data/upper/kernel6/firmware/csr8811-a08.psr").read_text(), "pskey")
        self.assertTrue((s / "data/work").is_dir() and (s / "cache/kernel6").is_dir())
        # the first system becomes the default
        self.assertEqual((self.usb / "harmony/boot.env").read_text(), "hng_system=test\n")

    def test_a_second_system_does_not_change_the_default(self):
        self.install("test")
        self.install("other")
        self.assertEqual((self.usb / "harmony/boot.env").read_text(), "hng_system=test\n")
        res = self.run_script("list")
        self.assertEqual(res.returncode, 0, res.stderr)
        lines = sorted(res.stdout.splitlines())
        self.assertTrue(lines[0].startswith("  other "), lines)
        self.assertTrue(lines[1].startswith("* test "), lines)

    def test_default_and_off(self):
        self.install("test")
        self.install("other")
        res = self.run_script("default", "other")
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual((self.usb / "harmony/boot.env").read_text(), "hng_system=other\n")
        self.assertNotEqual(self.run_script("default", "missing").returncode, 0)
        self.assertEqual(self.run_script("off").returncode, 0)
        # an empty name: U-Boot-NG boots the flash (boot_usb: test -n), and the choice stays
        self.assertEqual((self.usb / "harmony/boot.env").read_text(), "hng_system=\n")
        self.assertTrue((self.usb / "harmony/other/uImage").exists(), "the systems stay")
        self.assertFalse(any(l.startswith("*") for l in self.run_script("list").stdout.splitlines()))
        self.assertEqual(self.install("third").returncode, 0)
        self.assertEqual((self.usb / "harmony/boot.env").read_text(), "hng_system=\n",
                         "installing another system does not turn the stick boot on again")

    def test_install_over_a_system_keeps_its_data(self):
        """a second install of a name would erase its settings: refused, update keeps them"""
        self.install("test")
        devices = self.usb / "harmony/test/data/upper/etc/devices.json"
        devices.parent.mkdir(parents=True)
        devices.write_text("{}")
        res = self.install("test")
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("update keeps its data", res.stderr)
        self.assertTrue(devices.exists())
        res = self.run_script("install", "test", str(self.kernel), str(self.rootfs), "--replace")
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertFalse(devices.exists(), "--replace starts it anew")
        self.assertTrue((self.usb / "harmony/test/uImage").exists())
        self.assertEqual(sorted(p.name for p in (self.usb / "harmony").iterdir()), ["boot.env", "test"],
                         "nothing left of the folders it built in")

    def test_install_without_data_says_so(self):
        self.assertIn("--copy-data", self.install("test").stdout)

    def test_the_running_system_is_not_reinstalled(self):
        self.install("other")
        (self.usb / "harmony/main").mkdir()
        res = self.install("main")
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("running system", res.stderr)

    def test_update_waits_for_the_next_boot(self):
        self.cmdline.write_text("console=none harmony.usb=other\n")
        self.install("main")
        self.cmdline.write_text("console=none harmony.usb=main\n")   # the running one: updated
        new = self.root / "new.sqfs"
        new.write_bytes(b"N" * 10)
        res = self.run_script("update", "main", str(new))
        self.assertEqual(res.returncode, 0, res.stderr)
        s = self.usb / "harmony" / "main"
        self.assertEqual((s / "rootfs.sqfs").read_bytes(), b"R" * 100, "the running root stays")
        self.assertEqual((s / "rootfs.sqfs.new").read_bytes(), b"N" * 10)

    def test_update_with_a_missing_kernel_changes_nothing(self):
        """the new root must never be in place under the old kernel"""
        self.cmdline.write_text("console=none harmony.usb=other\n")
        self.install("main")
        new = self.root / "new.sqfs"
        new.write_bytes(b"N" * 10)
        res = self.run_script("update", "main", str(new), str(self.root / "missing.uImage"))
        self.assertNotEqual(res.returncode, 0)
        s = self.usb / "harmony" / "main"
        self.assertEqual(sorted(p.name for p in s.iterdir()), ["cache", "data", "rootfs.sqfs", "uImage"])

    def test_update_refuses_while_the_hub_updates(self):
        """update.sh apply puts its own copies in the same folder (kernel6_stick): never both"""
        self.cmdline.write_text("console=none harmony.usb=other\n")
        self.install("main")
        new = self.root / "new.sqfs"
        new.write_bytes(b"N" * 10)
        self.lock.mkdir()
        (self.lock / "pid").write_text(f"{os.getpid()}\n")
        stat = pathlib.Path(f"/proc/{os.getpid()}/stat").read_text()
        (self.lock / "start").write_text(stat.rpartition(") ")[2].split()[19] + "\n")
        res = self.run_script("update", "main", str(new), str(self.kernel))
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("an update runs", res.stderr)
        self.assertTrue((self.lock / "pid").exists(), "the other update's lock stays")
        s = self.usb / "harmony" / "main"
        self.assertEqual(sorted(p.name for p in s.iterdir()), ["cache", "data", "rootfs.sqfs", "uImage"])
        (self.lock / "start").write_text("1\n")   # the pid went to another process: taken over
        res = self.run_script("update", "main", str(new), str(self.kernel))
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertFalse(self.lock.exists())

    def test_the_hub_does_not_update_while_update_copies(self):
        """update.sh's own check (apply_lock_owner_runs) sees the lock while the copies are made"""
        self.cmdline.write_text("console=none harmony.usb=other\n")
        self.install("main")
        new = self.root / "new.sqfs"
        new.write_bytes(b"N" * 10)
        text = (REPO / "payload/scripts/update.sh").read_text()
        check = self.root / "check.sh"
        check.write_text(f"APPLY_LOCK='{self.lock}'\n" +
                         text[text.index("proc_start() {"):text.index("apply_locked() {")] +
                         "apply_lock_owner_runs && echo held || echo free\n")
        seen = self.root / "seen"
        self.stub("cp", f"sh '{check}' >> '{seen}'\nexec /bin/cp \"$@\"")
        with mock.patch.dict(os.environ, PATH=f"{self.root / 'stub'}:{os.environ['PATH']}"):
            res = self.run_script("update", "main", str(new), str(self.kernel))
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(seen.read_text().split(), ["held", "held"])
        self.assertFalse(self.lock.exists(), "released at the end")

    def test_update_with_a_kernel(self):
        self.cmdline.write_text("console=none harmony.usb=other\n")
        self.install("main")
        new, kernel = self.root / "new.sqfs", self.root / "new.uImage"
        new.write_bytes(b"N" * 10)
        kernel.write_bytes(b"L" * 24 + b"\x01\x02\x03\x04" + b"L" * 4)
        (self.usb / "harmony/main/rootfs.sqfs.new.kernel").write_text("deadbeef\n")   # an earlier update's
        res = self.run_script("update", "main", str(new), str(kernel))
        self.assertEqual(res.returncode, 0, res.stderr)
        s = self.usb / "harmony" / "main"
        self.assertEqual((s / "uImage").read_bytes(), kernel.read_bytes())
        # the kernel the new root goes with: usb_root.sh puts the root in place only under it
        self.assertEqual((s / "rootfs.sqfs.new.kernel").read_text(), "01020304\n")
        self.assertEqual((s / "rootfs.sqfs.new").read_bytes(), b"N" * 10)
        self.assertFalse((s / "rootfs.sqfs.tmp").exists() or (s / "uImage.tmp").exists())

    def stub(self, name: str, body: str) -> None:
        """a command of the script replaced (first in PATH)"""
        d = self.root / "stub"
        d.mkdir(exist_ok=True)
        (d / name).write_text(f"#!/bin/sh\n{body}\n")
        (d / name).chmod(0o755)

    def updated(self, *rename_fails: str, cut: bool = False):
        """update main (kernel tag 01020304) with the rename onto each of rename_fails failing, or
        ending the script there (cut: SIGKILL, as a power cut)"""
        self.cmdline.write_text("console=none harmony.usb=other\n")
        if not (self.usb / "harmony/main").exists():
            self.install("main")
        new, kernel = self.root / "new.sqfs", self.root / "new.uImage"
        new.write_bytes(b"N" * 10)
        kernel.write_bytes(b"L" * 24 + b"\x01\x02\x03\x04" + b"L" * 4)
        stop = "kill -9 $PPID; exit 1" if cut else "exit 1"
        cases = "".join(f"*/{n}) {stop} ;; " for n in rename_fails)
        self.stub("mv", f'for t; do :; done; case "$t" in {cases}esac; exec /bin/mv "$@"')
        env = dict(os.environ, PATH=f"{self.root}/stub:{os.environ['PATH']}", USB_BOOT_USB=str(self.usb),
                   USB_BOOT_MOUNTS=str(self.mounts), USB_BOOT_CMDLINE=str(self.cmdline),
                   USB_BOOT_PSKEYS=str(self.pskeys),
                   USB_BOOT_LOCK=str(self.lock))
        res = subprocess.run(["sh", str(SCRIPT), "update", "main", str(new), str(kernel)],
                             capture_output=True, text=True, timeout=30, env=env)
        return res, self.usb / "harmony" / "main"

    def next_boot(self, s: pathlib.Path) -> tuple[bytes, bytes]:
        """(kernel, root) after usb_root.sh at the next boot"""
        subprocess.run(["sh", str(SCRIPT.with_name("usb_root.sh")), "--new", str(s)], check=True, capture_output=True)
        return (s / "uImage").read_bytes()[:1], (s / "rootfs.sqfs").read_bytes()[:1]

    def test_update_renames_the_kernel_last(self):
        """cut or failed at the kernel's rename: the old kernel boots with the old root"""
        for cut in (True, False):
            res, s = self.updated("uImage", cut=cut)
            self.assertNotEqual(res.returncode, 0)
            self.assertEqual((s / "rootfs.sqfs.new").exists(), cut, "a failed update leaves nothing, a cut one the root")
            self.assertEqual(self.next_boot(s), (b"K", b"R"))
        res, s = self.updated("rootfs.sqfs.new")
        self.assertIn("stays as it was", res.stderr)
        self.assertEqual(sorted(p.name for p in s.iterdir()), ["cache", "data", "rootfs.sqfs", "uImage"])

    def test_a_failed_second_update_keeps_the_first(self):
        """two updates without a restart in between: the first one's root is in place under its
        kernel before the second starts"""
        res, s = self.updated()
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertTrue((s / "rootfs.sqfs.new").exists())
        res, s = self.updated("uImage")
        self.assertNotEqual(res.returncode, 0)
        self.assertEqual(self.next_boot(s), (b"L", b"N"))

    def test_no_room_changes_nothing(self):
        self.cmdline.write_text("console=none harmony.usb=other\n")
        self.install("main")
        s = self.usb / "harmony" / "main"
        self.stub("df", "echo 'Filesystem 1K-blocks Used Available'; echo '/dev/sda 9000 8000 1000'")
        with mock.patch.dict(os.environ, PATH=f"{self.root}/stub:{os.environ['PATH']}"):
            for args in (("install", "test"), ("update", "main")):
                files = (self.kernel, self.rootfs) if args[0] == "install" else (self.rootfs, self.kernel)
                res = self.run_script(*args, *map(str, files))
                self.assertNotEqual(res.returncode, 0, args)
                self.assertIn("not enough room", res.stderr)
        self.assertEqual([p.name for p in (self.usb / "harmony").iterdir() if p.is_dir()], ["main"])
        self.assertEqual(sorted(p.name for p in s.iterdir()), ["cache", "data", "rootfs.sqfs", "uImage"])

    def test_bad_names_are_refused(self):
        # the daemon's rule (usb_boot_name_ok): at most 32, no dot names (install .. would put
        # a system in the stick's top folder)
        for name in ("", "a/b", "../x", "a b", ".", "..", ".x", "a" * 33):
            res = self.run_script("install", name, str(self.kernel), str(self.rootfs))
            self.assertNotEqual(res.returncode, 0, name)
        self.assertEqual(list((self.usb / "harmony").iterdir()), [])

    def test_format_is_refused_on_a_stick_boot_and_without_yes(self):
        self.assertIn("--yes", self.run_script("format", "/dev/sda").stderr)
        self.assertIn("flash system", self.run_script("format", "/dev/sda", "--yes").stderr)


FAKE = """#!/bin/sh
echo "$*" >> "$FAKE_DIR/calls"
case "$1" in
  list) cat "$FAKE_DIR/list" ;;
  default) [ "$2" = main ] || [ "$2" = test ] ;;
  off) true ;;
esac
"""


class UsbBootApi(unittest.TestCase):
    """GET/POST /api/usb-boot on the host test daemon: a fake usb_boot.sh and kernel arguments"""
    @classmethod
    def setUpClass(cls):
        build_hub_daemon_test()

    def test_api(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            (t / "usb_boot.sh").write_text(FAKE)
            (t / "list").write_text("* main 9760\n  test 9700\n")
            cmdline = t / "cmdline"
            cmdline.write_text("console=none mtdparts=spi0.0:64k(u-boot)ro\n")
            env = {"HARMONY_TEST_TMP_DIR": tmp, "HARMONY_USB_BOOT_SH": str(t / "usb_boot.sh"),
                   "HARMONY_PROC_CMDLINE": str(cmdline), "FAKE_DIR": tmp}
            with HubHarness(port=PORT, env=env) as hub:
                # a flash boot: the stick is not read, nothing can be picked
                st, r = hub.http_get("/api/usb-boot")
                self.assertEqual((st, r["running"], r["systems"], r["default"]), (200, "", [], ""))
                st, _ = hub.http_post("/api/usb-boot", {"action": "off"})
                self.assertEqual(st, 409)
                self.assertFalse((t / "calls").exists())

                cmdline.write_text("console=none harmony.usb=main\n")
                st, r = hub.http_get("/api/usb-boot")
                self.assertEqual((r["running"], r["default"]), ("main", "main"))
                self.assertEqual(r["systems"], [{"name": "main", "size_kb": 9760}, {"name": "test", "size_kb": 9700}])
                for body in ({"action": "default"}, {"action": "default", "system": "a;reboot"},
                             {"action": "format"}, {}):
                    st, _ = hub.http_post("/api/usb-boot", body)
                    self.assertEqual(st, 400, body)
                st, _ = hub.http_post("/api/usb-boot", {"action": "default", "system": "test"})
                self.assertEqual(st, 200)
                st, _ = hub.http_post("/api/usb-boot", {"action": "default", "system": "gone"})
                self.assertEqual(st, 400)
                st, _ = hub.http_post("/api/usb-boot", {"action": "off"})
                self.assertEqual(st, 200)
                calls = (t / "calls").read_text().splitlines()
                self.assertIn("default test", calls)
                self.assertIn("off", calls)
                self.assertNotIn("default a;reboot", calls)


if __name__ == "__main__":
    unittest.main()
