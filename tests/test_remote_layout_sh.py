"""build/kernel6_remote/layout.sh, the screen remote's UBI volume layouts (stock and U-Boot-NG), on a
fake UBI device: a sysfs tree as /sys/class/ubi has it and ubimkvol / ubirmvol stand-ins that keep it
the way UBI does (lowest free volume ID, free eraseblocks)."""

import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parent.parent / "build" / "kernel6_remote" / "layout.sh"
SH = shutil.which("sh")
LEB = 126976

# the test Elite's volumes (stock layout): name, LEBs; the device has no free eraseblocks
STOCK = (("kernel", 17), ("kernel2", 17), ("root", 248), ("data", 415), ("cache", 281), ("mfg", 2), ("log", 9))

UBIMKVOL = """#!/bin/sh
echo "ubimkvol $*" >> "$FAKE_SYS/calls"
[ -f "$FAKE_SYS/fail_mk" ] && exit 1
shift
while [ $# -gt 0 ]; do
    case $1 in -N) name=$2; shift 2 ;; -s) size=$2; shift 2 ;; *) shift ;; esac
done
lebs=$((size / 126976))
avail=$(cat "$FAKE_SYS/ubi0/avail_eraseblocks")
[ "$lebs" -le "$avail" ] || exit 1
n=0
while [ -d "$FAKE_SYS/ubi0_$n" ]; do n=$((n + 1)); done
mkdir "$FAKE_SYS/ubi0_$n"
echo "$name" > "$FAKE_SYS/ubi0_$n/name"
echo "$lebs" > "$FAKE_SYS/ubi0_$n/reserved_ebs"
echo $((avail - lebs)) > "$FAKE_SYS/ubi0/avail_eraseblocks"
"""

UBIRMVOL = """#!/bin/sh
echo "ubirmvol $*" >> "$FAKE_SYS/calls"
[ -f "$FAKE_SYS/fail_rm" ] && exit 1
for v in "$FAKE_SYS"/ubi0_*; do
    if [ "$(cat "$v/name")" = "$3" ]; then
        avail=$(cat "$FAKE_SYS/ubi0/avail_eraseblocks")
        echo $((avail + $(cat "$v/reserved_ebs"))) > "$FAKE_SYS/ubi0/avail_eraseblocks"
        rm -r "$v"
        exit 0
    fi
done
exit 1
"""

def uimage(name: str) -> bytes:
    """a uImage header with this name (at 32), as the volumes start"""
    return b"\x27\x05\x19\x56" + bytes(28) + name.encode().ljust(32, b"\0")


UBIRSVOL = """#!/bin/sh
echo "ubirsvol $*" >> "$FAKE_SYS/calls"
[ -f "$FAKE_SYS/fail_rs" ] && exit 1
shift
while [ $# -gt 0 ]; do
    case $1 in -n) id=$2; shift 2 ;; -s) size=$2; shift 2 ;; *) shift ;; esac
done
lebs=$(((size + 126975) / 126976))
v="$FAKE_SYS/ubi0_$id"
old=$(cat "$v/reserved_ebs")
avail=$(cat "$FAKE_SYS/ubi0/avail_eraseblocks")
[ $((lebs - old)) -le "$avail" ] || exit 1
echo "$lebs" > "$v/reserved_ebs"
echo $((avail - lebs + old)) > "$FAKE_SYS/ubi0/avail_eraseblocks"
# garble: what the volume reads after the resize (a resize that went wrong)
[ -f "$FAKE_SYS/garble" ] && cat "$FAKE_SYS/garble" > "$LAYOUT_DEV/ubi0_$id"
exit 0
"""

# the Elite's stock root: a squashfs of 11369857 bytes (90 LEBs) in its 248-LEB volume
SQUASHFS_USED = 11369857


def squashfs(used: int) -> bytes:
    """a squashfs superblock with this bytes_used (offset 40)"""
    return b"hsqs" + bytes(36) + used.to_bytes(8, "little") + bytes(16)


UBIUPDATEVOL = """#!/bin/sh
echo "ubiupdatevol $*" >> "$FAKE_SYS/calls"
if [ "$2" = -t ]; then echo wiped > "$FAKE_SYS/written_${1##*/}"; exit 0; fi
cp "$2" "$FAKE_SYS/written_${1##*/}"
"""

# growdata's mounts: logged; the UBIFS mount and the old root's unmount fail on request
MOUNT = """#!/bin/sh
echo "mount $*" >> "$FAKE_SYS/calls"
# sysfs moved into the RAM root: only then is its ubifs parameter there (as on the remote)
case "$1 $3" in "--move "*/sys) mkdir -p "$3/module/ubifs/parameters" ;; esac
case "$*" in *ubifs*) [ -f "$FAKE_SYS/fail_ubifs" ] && exit 1 ;; esac
exit 0
"""

UMOUNT = """#!/bin/sh
echo "umount $*" >> "$FAKE_SYS/calls"
case "$1" in */old) [ -f "$FAKE_SYS/fail_umount" ] && exit 1 ;; esac
exit 0
"""


@unittest.skipUnless(SH, "no sh")
class Layout(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        d = pathlib.Path(self.tmp.name)
        self.sys = d / "sys"
        (self.sys / "ubi0").mkdir(parents=True)
        for i, (name, lebs) in enumerate(STOCK):
            self.make(i, name, lebs)
        self.set_free(0)
        self.bin = d / "bin"
        self.bin.mkdir()
        for name, text in (("ubimkvol", UBIMKVOL), ("ubirmvol", UBIRMVOL), ("ubiupdatevol", UBIUPDATEVOL),
                           ("ubirsvol", UBIRSVOL), ("mount", MOUNT), ("umount", UMOUNT)):
            (self.bin / name).write_text(text)
            (self.bin / name).chmod(0o755)
        self.mounts = d / "mounts"
        self.mounts.write_text("ubi0:data /mnt/data ubifs rw 0 0\n")
        # the device nodes: "kernel" (ubi0_0) holds the stock kernel
        self.dev = d / "dev"
        self.dev.mkdir()
        self.kernel_holds("Linux-2.6.37-ge384483")
        # "root" (ubi0_2) holds the stock squashfs; kernel6/ on the data volume
        (self.dev / "ubi0_2").write_bytes(squashfs(SQUASHFS_USED) + bytes(1000))
        self.k6 = d / "kernel6"
        self.k6.mkdir()
        # growdata's RAM root: what /kernel6/init kept there
        self.ram = d / "ram"
        (self.ram / "keep" / "kernel6").mkdir(parents=True)
        (self.ram / "keep" / "kernel6" / "init").write_text("init\n")
        (self.ram / "keep" / "home" / "root" / ".ssh").mkdir(parents=True)
        (self.ram / "keep" / "home" / "root" / ".ssh" / "authorized_keys").write_text("ssh-ed25519 x\n")
        self.ubifs_ver = self.ram / "sys" / "module" / "ubifs" / "parameters" / "default_version"
        self.log = ""

    def kernel_holds(self, name: str) -> None:
        (self.dev / "ubi0_0").write_bytes(uimage(name) + bytes(1000))

    def make(self, i: int, name: str, lebs: int) -> None:
        (self.sys / f"ubi0_{i}").mkdir()
        (self.sys / f"ubi0_{i}" / "name").write_text(name + "\n")
        (self.sys / f"ubi0_{i}" / "reserved_ebs").write_text(f"{lebs}\n")

    def set_free(self, n: int) -> None:
        (self.sys / "ubi0" / "avail_eraseblocks").write_text(f"{n}\n")

    def free(self) -> int:
        return int((self.sys / "ubi0" / "avail_eraseblocks").read_text())

    def vols(self) -> dict[str, tuple[int, int]]:
        """name: (volume ID, LEBs)"""
        return {(v / "name").read_text().strip(): (int(v.name.split("_")[1]), int((v / "reserved_ebs").read_text()))
                for v in self.sys.glob("ubi0_*")}

    def calls(self) -> list[str]:
        f = self.sys / "calls"
        return f.read_text().splitlines() if f.exists() else []

    def run_layout(self, cmd: str) -> subprocess.CompletedProcess:
        env = dict(os.environ, PATH=f"{self.bin}{os.pathsep}{os.environ['PATH']}", FAKE_SYS=str(self.sys),
                   LAYOUT_SYS=str(self.sys), LAYOUT_DEV=str(self.dev), LAYOUT_MOUNTS=str(self.mounts),
                   LAYOUT_DIR=str(self.k6), LAYOUT_RAM=str(self.ram), LAYOUT_UBIFS_VER=str(self.ubifs_ver),
                   LAYOUT_LOG=self.log)
        return subprocess.run([SH, str(SCRIPT), cmd], capture_output=True, text=True, env=env)

    def ubootng(self) -> None:
        self.assertEqual(self.run_layout("ubootng").returncode, 0)

    def test_ubootng_from_stock(self):
        out = self.run_layout("ubootng")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        v = self.vols()
        self.assertEqual(v["cache"], (4, 40))     # the freed ID again: the stock system mounts by name anyway
        self.assertEqual(v["linux"], (7, 24))
        self.assertEqual(v["ngboot"], (8, 1))
        # and root down to its squashfs (shrinkroot): 158 LEBs more
        self.assertEqual(v["root"], (2, 90))
        self.assertEqual(self.free(), 281 - 40 - 24 - 1 + 248 - 90)
        for name, lebs in STOCK:
            if name not in ("cache", "root"):
                self.assertEqual(v[name][1], lebs)
        self.assertIn("linux 24 LEBs", out.stdout)
        self.assertIn(f"-s {40 * LEB}", " ".join(self.calls()))

    def test_ubootng_twice_changes_nothing(self):
        self.ubootng()
        before, calls = self.vols(), len(self.calls())
        self.ubootng()
        self.assertEqual(self.vols(), before)
        self.assertEqual(len(self.calls()), calls)

    def test_ubootng_goes_on_after_a_cut_without_cache(self):
        shutil.rmtree(self.sys / "ubi0_4")
        self.set_free(281)
        self.ubootng()
        self.assertEqual(self.vols()["cache"][1], 40)
        self.assertEqual(self.vols()["linux"][1], 24)

    def test_ubootng_goes_on_after_a_cut_before_linux(self):
        shutil.rmtree(self.sys / "ubi0_4")
        self.make(4, "cache", 40)
        self.set_free(241)
        self.ubootng()
        self.assertEqual(self.vols()["cache"], (4, 40))
        self.assertEqual(self.vols()["linux"][1], 24)
        self.assertFalse(any(c.startswith("ubirmvol") for c in self.calls()))

    def test_mounted_cache_is_left_alone(self):
        self.mounts.write_text("ubi0:cache /mnt/cache ubifs rw 0 0\n")
        out = self.run_layout("ubootng")
        self.assertEqual(out.returncode, 1)
        self.assertIn("cache is mounted", out.stdout)
        self.assertEqual(self.calls(), [])

    def test_not_a_remotes_layout(self):
        shutil.rmtree(self.sys / "ubi0_5")   # no mfg
        out = self.run_layout("ubootng")
        self.assertEqual(out.returncode, 1)
        self.assertIn("no volume mfg", out.stdout)
        self.assertEqual(self.calls(), [])

    def test_a_failed_volume_creation_says_so(self):
        (self.sys / "fail_mk").write_text("")
        out = self.run_layout("ubootng")
        self.assertEqual(out.returncode, 1)
        self.assertIn("making the volume cache", out.stdout)

    def test_stock_again(self):
        self.ubootng()
        out = self.run_layout("stock")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        v = self.vols()
        self.assertNotIn("linux", v)
        self.assertNotIn("ngboot", v)
        # cache made while "linux" and "ngboot" still held their 25 LEBs: all that was free then
        self.assertEqual(v["cache"][1], 281 - 25)
        self.assertEqual(self.free(), 25)
        rm_cache = self.calls().index("ubirmvol /dev/ubi0 -N cache")
        mk_cache = next(i for i, c in enumerate(self.calls()) if c.startswith("ubimkvol /dev/ubi0 -N cache")
                        and i > rm_cache)
        self.assertLess(mk_cache, self.calls().index("ubirmvol /dev/ubi0 -N ngboot"))
        self.assertLess(self.calls().index("ubirmvol /dev/ubi0 -N ngboot"), self.calls().index("ubirmvol /dev/ubi0 -N linux"))

    def test_stock_on_a_stock_remote_changes_nothing(self):
        out = self.run_layout("stock")
        self.assertEqual(out.returncode, 0)
        self.assertEqual(self.calls(), [])
        self.assertEqual(self.vols()["cache"], (4, 281))

    def test_show(self):
        self.assertEqual(self.run_layout("show").stdout.strip(), "stock")
        self.ubootng()
        self.assertEqual(self.run_layout("show").stdout.strip(), "ubootng")

    def test_ubootng_adds_ngboot_to_an_older_ubootng_layout(self):
        self.ubootng()
        shutil.rmtree(self.sys / "ubi0_8")
        self.set_free(self.free() + 1)
        self.ubootng()
        self.assertEqual(self.vols()["ngboot"][1], 1)
        self.assertEqual(self.vols()["cache"][1], 40)

    def test_fastboot_writes_the_request(self):
        self.ubootng()
        out = self.run_layout("fastboot")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertIn(f"ubiupdatevol {self.dev}/ubi0_8 ", "\n".join(self.calls()))
        # U-Boot-NG (env ngboot) compares the first word with "fast", little endian 0x74736166
        self.assertEqual((self.sys / "written_ubi0_8").read_bytes(), b"fastboot")

    def test_fastboot_without_ubootng(self):
        out = self.run_layout("fastboot")
        self.assertEqual(out.returncode, 1)
        self.assertIn("no volume ngboot", out.stdout)
        self.assertEqual(self.calls(), [])

    def test_stockdev_is_kernel_without_ubootng(self):
        self.assertEqual(self.run_layout("stockdev").stdout.strip(), f"{self.dev}/ubi0_0")
        self.ubootng()   # the volumes made, U-Boot-NG not written yet (a cut install)
        self.assertEqual(self.run_layout("stockdev").stdout.strip(), f"{self.dev}/ubi0_0")

    def test_stockdev_is_linux_under_ubootng(self):
        self.ubootng()
        self.kernel_holds("U-Boot-NG 2026.10 remote")
        self.assertEqual(self.run_layout("stockdev").stdout.strip(), f"{self.dev}/ubi0_7")

    def test_back_under_ubootng_keeps_it(self):
        """stock under U-Boot-NG: "linux" (now the stock kernel) and "ngboot" stay, the stock system
        gets all the cache the free space allows"""
        self.ubootng()
        self.kernel_holds("U-Boot-NG 2026.10 remote")
        out = self.run_layout("back")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        v = self.vols()
        self.assertEqual(v["linux"], (7, 24))
        self.assertEqual(v["ngboot"], (8, 1))
        self.assertEqual(v["cache"][1], 281 - 25)
        self.assertEqual(self.free(), 0)
        self.assertIn("stock under U-Boot-NG", out.stdout)
        self.assertEqual(self.run_layout("show").stdout.strip(), "ubootng")
        # again: nothing changes
        calls = len(self.calls())
        self.assertEqual(self.run_layout("back").returncode, 0)
        self.assertEqual(len(self.calls()), calls)

    def test_back_without_ubootng_is_the_stock_layout(self):
        self.ubootng()   # "kernel" still the stock kernel: the volumes go
        out = self.run_layout("back")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertNotIn("linux", self.vols())
        self.assertNotIn("ngboot", self.vols())

    def test_back_on_a_stock_remote_changes_nothing(self):
        self.assertEqual(self.run_layout("back").returncode, 0)
        self.assertEqual(self.calls(), [])

    def test_ngstock_needs_linux(self):
        out = self.run_layout("ngstock")
        self.assertEqual(out.returncode, 1)
        self.assertIn("no volume linux", out.stdout)

    def test_ubootng_shrinks_a_cache_that_grew_back_and_root(self):
        """after a way back to stock (cache grown back, "linux" and "ngboot" kept) and a switch to 6.18
        again: init's ubootng makes everything small again, cache and root"""
        self.ubootng()
        self.kernel_holds("U-Boot-NG 2026.10 remote")
        self.assertEqual(self.run_layout("growroot").returncode, 0)
        self.assertEqual(self.run_layout("back").returncode, 0)
        self.assertEqual(self.vols()["cache"][1], 281 - 25)
        out = self.run_layout("ubootng")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        v = self.vols()
        self.assertEqual(v["cache"][1], 40)
        self.assertEqual(v["root"][1], 90)
        self.assertEqual(self.free(), 216 + 158)

    def test_growdata_takes_all_the_free_space(self):
        """under U-Boot-NG (cache and root small): data grows by all the free space, is wiped (the
        mount formats it, LZO, format 4 for the stock kernel), and the kept files go back on it"""
        self.ubootng()
        free = self.free()
        (self.sys / "calls").unlink()
        out = self.run_layout("growdata")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertEqual(self.vols()["data"], (3, 415 + free))
        self.assertEqual(self.free(), 0)
        self.assertEqual(self.ubifs_ver.read_text().strip(), "4")
        calls = self.calls()
        steps = [next(i for i, c in enumerate(calls) if c.startswith(w)) for w in
                 (f"umount {self.ram}/old", "ubirsvol", "ubiupdatevol", "mount -t ubifs")]
        self.assertEqual(steps, sorted(steps))
        self.assertIn(f"ubiupdatevol {self.dev}/ubi0_3 -t", calls)
        self.assertIn(f"mount -t ubifs -o compr=lzo ubi0:data {self.ram}/new", calls)
        self.assertEqual((self.ram / "new" / "kernel6" / "init").read_text(), "init\n")
        # the kernel's devtmpfs mount point
        self.assertTrue((self.ram / "new" / "dev").is_dir())
        self.assertTrue((self.ram / "new" / "home" / "root" / ".ssh" / "authorized_keys").is_file())
        self.assertIn(f"415 -> {415 + free} LEBs", out.stdout)
        # sysfs first: before it is in the RAM root no volume shows
        self.assertEqual(calls[1], f"mount --move {self.ram}/old/sys {self.ram}/sys")

    def test_growdata_leaves_its_log_on_the_new_volume(self):
        """no serial console on every remote: what growdata did goes to kernel6/growdata.log"""
        self.ubootng()
        self.log = str(self.ram / "growdata.log")
        self.assertEqual(self.run_layout("growdata").returncode, 0)
        self.assertIn("formatted anew", (self.ram / "new" / "kernel6" / "growdata.log").read_text())

    def test_growdata_leaves_a_volume_in_use(self):
        self.ubootng()
        free = self.free()
        (self.sys / "calls").unlink()
        (self.sys / "fail_umount").touch()
        out = self.run_layout("growdata")
        self.assertEqual(out.returncode, 1)
        self.assertEqual(self.vols()["data"][1], 415)
        self.assertEqual(self.free(), free)
        self.assertFalse(any(c.startswith("ubiupdatevol") for c in self.calls()))
        self.assertIn("still in use", out.stdout)

    def test_growdata_without_format_4_changes_nothing(self):
        """a kernel that cannot make format 4 would make a data volume the stock kernel cannot mount"""
        self.ubootng()
        (self.sys / "calls").unlink()
        self.ubifs_ver = self.ubifs_ver.parent / "missing" / "default_version"
        out = self.run_layout("growdata")
        self.assertEqual(out.returncode, 1)
        self.assertFalse(any(c.startswith(("umount", "ubirsvol", "ubiupdatevol")) for c in self.calls()))

    def test_growdata_without_free_space_changes_nothing(self):
        out = self.run_layout("growdata")
        self.assertEqual(out.returncode, 1)
        self.assertFalse(any(c.startswith(("umount", "ubirsvol", "ubiupdatevol")) for c in self.calls()))

    def test_growdata_failing_after_the_wipe_says_so(self):
        self.ubootng()
        (self.sys / "fail_ubifs").touch()
        out = self.run_layout("growdata")
        self.assertEqual(out.returncode, 2)
        self.assertIn("formatting failed", out.stdout)

    def test_shrinkroot_to_its_squashfs(self):
        """root down to the LEBs its squashfs uses (bytes_used): 158 LEBs back on the Elite; the size it
        had is kept for the way back; a second run changes nothing"""
        out = self.run_layout("shrinkroot")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertEqual(self.vols()["root"], (2, 90))
        self.assertEqual(self.free(), 158)
        self.assertEqual((self.k6 / "stock_root.lebs").read_text().strip(), "248")
        self.assertIn("root: 248 -> 90 LEBs", out.stdout)
        calls = len(self.calls())
        self.assertEqual(self.run_layout("shrinkroot").returncode, 0)
        self.assertEqual(len(self.calls()), calls)

    def test_shrinkroot_leaves_a_mounted_root(self):
        """remote_ui's stock assets (ubiblock) or the stock system's root (mtdblock): UBI would refuse,
        and the space is only a bonus: nothing changes, no failure"""
        for line in ("/dev/ubiblock0_2 /mnt/stock_root squashfs ro 0 0\n", "/dev/mtdblock6 /mnt/root squashfs ro 0 0\n"):
            self.mounts.write_text("ubi0:data /mnt/data ubifs rw 0 0\n" + line)
            out = self.run_layout("shrinkroot")
            self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
            self.assertIn("in use", out.stdout)
            self.assertEqual(self.vols()["root"], (2, 248))
            self.assertEqual(self.calls(), [])

    def test_shrinkroot_that_does_not_read_back_says_so(self):
        """the stock system's root must read the same after the resize: else a failure"""
        (self.sys / "garble").write_bytes(squashfs(SQUASHFS_USED - 1) + bytes(1000))
        out = self.run_layout("shrinkroot")
        self.assertNotEqual(out.returncode, 0)
        self.assertIn("does not read back", out.stdout)
        self.assertNotIn("root: 248 -> 90 LEBs", out.stdout)

    def test_shrinkroot_needs_a_squashfs(self):
        (self.dev / "ubi0_2").write_bytes(bytes(100))
        out = self.run_layout("shrinkroot")
        self.assertEqual(out.returncode, 0)
        self.assertEqual(self.vols()["root"], (2, 248))
        self.assertEqual(self.calls(), [])

    def test_growroot_back_to_its_size(self):
        self.run_layout("shrinkroot")
        out = self.run_layout("growroot")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertEqual(self.vols()["root"], (2, 248))
        self.assertEqual(self.free(), 0)
        self.assertFalse((self.k6 / "stock_root.lebs").exists())

    def test_back_under_ubootng_grows_root_before_the_cache(self):
        """the way back to stock: root its stock size first, then the cache as before"""
        self.ubootng()
        self.assertEqual(self.run_layout("shrinkroot").returncode, 0)
        self.kernel_holds("U-Boot-NG 2026.10 remote")
        out = self.run_layout("back")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        v = self.vols()
        self.assertEqual(v["root"][1], 248)
        self.assertEqual(v["cache"][1], 281 - 25)
        self.assertEqual(self.free(), 0)
        calls = self.calls()
        grow = next(i for i, c in enumerate(calls) if c.startswith("ubirsvol") and "-s 31490048" in c)
        cache = max(i for i, c in enumerate(calls) if c.startswith("ubimkvol /dev/ubi0 -N cache"))
        self.assertLess(grow, cache, "root grows before the cache takes the free space")

    def test_back_with_root_in_use_still_restores_the_cache(self):
        """root mounted (the stock assets): it stays small, the cache comes back all the same"""
        self.ubootng()
        self.assertEqual(self.run_layout("shrinkroot").returncode, 0)
        self.kernel_holds("U-Boot-NG 2026.10 remote")
        self.mounts.write_text("ubi0:data /mnt/data ubifs rw 0 0\n/dev/ubiblock0_2 /mnt/stock_root squashfs ro 0 0\n")
        out = self.run_layout("back")
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        self.assertEqual(self.vols()["root"][1], 90)
        self.assertEqual(self.vols()["cache"][1], 281)
        self.assertIn("root is in use: not grown back", out.stdout)

    def test_usage(self):
        self.assertEqual(self.run_layout("other").returncode, 2)


if __name__ == "__main__":
    unittest.main()
