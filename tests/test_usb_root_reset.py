"""build/kernel6/usb_root.sh: the factory reset of a system on a USB stick (usb_root.sh --reset), on a
folder as on the stick. It empties data/ but for the Bluetooth PSKEY files, which no image has, and
must keep them when it runs again after a power cut at any point."""
import pathlib
import shutil
import subprocess
import tempfile
import unittest

REPO = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO / "build" / "kernel6" / "usb_root.sh"
SH = shutil.which("sh")
PSR = "csr8811-a12.psr"


@unittest.skipUnless(SH, "no sh")
class FactoryReset(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.s = pathlib.Path(self.tmp.name) / "main"
        fw = self.s / "data" / "upper" / "kernel6" / "firmware"
        fw.mkdir(parents=True)
        (fw / PSR).write_bytes(b"pskey")
        (self.s / "data" / "upper" / "etc").mkdir(parents=True)
        (self.s / "data" / "upper" / "etc" / "devices.json").write_text("{}")
        (self.s / "data" / "work").mkdir()
        (self.s / "cache" / "kernel6").mkdir(parents=True)
        self.flag = self.s / "cache" / "kernel6" / "factory-reset"
        self.flag.write_text("")

    def reset(self) -> subprocess.CompletedProcess:
        return subprocess.run([SH, str(SCRIPT), "--reset", str(self.s)], capture_output=True, text=True)

    def psr(self) -> pathlib.Path:
        return self.s / "data" / "upper" / "kernel6" / "firmware" / PSR

    def assert_reset(self) -> None:
        self.assertEqual(self.psr().read_bytes(), b"pskey")
        self.assertFalse((self.s / "data" / "upper" / "etc").exists(), "the settings go")
        self.assertFalse((self.s / "pskeys-keep").exists())
        self.assertFalse(self.flag.exists())

    def test_reset_keeps_the_pskey_files(self):
        out = self.reset()
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assert_reset()
        self.assertTrue((self.s / "cache" / "kernel6").is_dir(), "the cache stays")

    def test_no_flag_no_reset(self):
        self.flag.unlink()
        self.assertEqual(self.reset().returncode, 0)
        self.assertTrue((self.s / "data" / "upper" / "etc" / "devices.json").exists())

    def test_again_after_a_cut_with_the_files_kept_aside(self):
        """cut after the PSKEY files went to pskeys-keep, before data/ went: a second run must not
        delete them (the old block removed pskeys-keep first)"""
        shutil.move(str(self.s / "data" / "upper" / "kernel6" / "firmware"), str(self.s / "pskeys-keep"))
        self.assertEqual(self.reset().returncode, 0)
        self.assert_reset()

    def test_again_after_a_cut_with_data_gone(self):
        shutil.move(str(self.s / "data" / "upper" / "kernel6" / "firmware"), str(self.s / "pskeys-keep"))
        shutil.rmtree(self.s / "data")
        self.assertEqual(self.reset().returncode, 0)
        self.assert_reset()

    def test_again_after_a_cut_with_the_files_back(self):
        """cut after the files were back, before the flag went: the reset runs again, keeping them"""
        self.assertEqual(self.reset().returncode, 0)
        self.flag.write_text("")
        (self.s / "data" / "upper" / "etc").mkdir()
        self.assertEqual(self.reset().returncode, 0)
        self.assert_reset()

    def test_without_pskey_files(self):
        shutil.rmtree(self.s / "data" / "upper" / "kernel6" / "firmware")
        self.assertEqual(self.reset().returncode, 0)
        self.assertFalse((self.s / "data").exists())
        self.assertFalse(self.flag.exists())


@unittest.skipUnless(SH, "no sh")
class NewRoot(unittest.TestCase):
    """usb_root.sh --new: an update's root file system in place at boot, only under the kernel of
    its tag (update.sh kernel6_stick renames the root, then the kernel: a cut between the two leaves
    the old kernel)"""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.s = pathlib.Path(self.tmp.name) / "main"
        self.s.mkdir()
        (self.s / "uImage").write_bytes(b"K" * 24 + bytes.fromhex("12ab007f") + b"K" * 100)
        (self.s / "rootfs.sqfs").write_bytes(b"old")
        (self.s / "rootfs.sqfs.new").write_bytes(b"new")

    def new(self) -> None:
        res = subprocess.run([SH, str(SCRIPT), "--new", str(self.s)], capture_output=True, text=True)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_the_root_of_this_kernel_goes_in_place(self):
        (self.s / "rootfs.sqfs.new.kernel").write_text("12ab007f\n")
        self.new()
        self.assertEqual((self.s / "rootfs.sqfs").read_bytes(), b"new")
        self.assertEqual(sorted(p.name for p in self.s.iterdir()), ["rootfs.sqfs", "uImage"])

    def test_the_root_of_another_kernel_is_dropped(self):
        (self.s / "rootfs.sqfs.new.kernel").write_text("0badf00d\n")
        self.new()
        self.assertEqual((self.s / "rootfs.sqfs").read_bytes(), b"old")
        self.assertEqual(sorted(p.name for p in self.s.iterdir()), ["rootfs.sqfs", "uImage"])

    def test_a_tag_cut_short_drops_the_root(self):
        """a power cut can leave the tag's file empty or short: it names no kernel"""
        for tag in ("", "\n", "12ab"):
            (self.s / "rootfs.sqfs.new").write_bytes(b"new")
            (self.s / "rootfs.sqfs.new.kernel").write_text(tag)
            self.new()
            self.assertEqual((self.s / "rootfs.sqfs").read_bytes(), b"old", repr(tag))
            self.assertEqual(sorted(p.name for p in self.s.iterdir()), ["rootfs.sqfs", "uImage"])

    def test_a_root_without_a_tag_goes_in_place(self):
        """usb_boot.sh update of an older root file system wrote none"""
        self.new()
        self.assertEqual((self.s / "rootfs.sqfs").read_bytes(), b"new")

    def test_a_tag_without_a_root_goes(self):
        (self.s / "rootfs.sqfs.new").unlink()
        (self.s / "rootfs.sqfs.new.kernel").write_text("12ab007f\n")
        self.new()
        self.assertEqual(sorted(p.name for p in self.s.iterdir()), ["rootfs.sqfs", "uImage"])


if __name__ == "__main__":
    unittest.main()
