"""build/kernel6/usb_boot.sh, the systems on a USB stick that U-Boot-NG boots, in a host sandbox:
a stick boot's /usb (USB_BOOT_USB) and mount table, so install, default, off, list and update run
on a folder as on the stick."""
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest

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
                   USB_BOOT_CMDLINE=str(self.cmdline), USB_BOOT_PSKEYS=str(self.pskeys))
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
        self.assertFalse((self.usb / "harmony/boot.env").exists())
        self.assertTrue((self.usb / "harmony/other/uImage").exists(), "the systems stay")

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

    def test_bad_names_are_refused(self):
        for name in ("", "a/b", "../x", "a b"):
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
