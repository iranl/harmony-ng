#!/usr/bin/env python3
"""Kernel module packages (docs/KERNEL_PACKAGES.md): drivers the Linux 6.18 root file system leaves
out (USB storage, USB Wi-Fi), downloaded on demand and checked against the signed release manifest.

payload/scripts/update.sh kpkg-install, kpkg-remove, kpkg-sync and kpkg-status, their functions
alone in a harness: /cache, /tmp, /data, /proc and /usr/lib/kernel6 move into a temporary root;
the signed manifest, the download and the signature check are stubs, df reports CACHE_FREE KB
(TMP_FREE for /tmp, RAM).
- install: the package of the running kernel build lands in /cache/kernel6/pkg/<build>/<name>
  with the manifest's SHA-256 of its tarball; a package of another build ("update first"), a bad
  signature, too little room, a name the root file system does not list or a running update
  changes nothing;
- remove: not usb-storage while the data are on a stick, not a package whose driver is loaded;
- sync (safe_reboot.sh, for a root file system an update staged): the packages this Hub uses, of
  the staged root's build, only when the staged root is the release's, and only once;
- which packages a Hub uses (kpkg_wanted), also on the first update from a root file system that
  has every driver.

GET/POST /api/kernel-packages on the host test daemon (HARMONY_KPKG_LIB, HARMONY_KPKG_DIR,
HARMONY_UPDATE_SH): the build and each package (installed, needed with why); only install and
remove of a listed package start a background job (202), a second one answers 409; a failed job
and its last line are reported.
"""

from __future__ import annotations

import hashlib
import io
import json
import os
import pathlib
import re
import subprocess
import sys
import tarfile
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, build_hub_daemon_test  # noqa: E402

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "update.sh"
PORT = 8937
BUILD = "0123456789abcdef"
NEW_BUILD = "fedcba9876543210"
FUNCS = ("kpkg_name_ok", "kpkg_field", "kpkg_manifest_sha", "kpkg_flash_kb", "kpkg_wanted", "kpkg_adapter_on",
         "kpkg_want", "kpkg_unwant", "kpkg_manifest_kb", "kpkg_tmp_ok", "kpkg_required",
         "kpkg_fetch", "kpkg_unpack", "kpkg_refresh_fetch", "kpkg_refresh_store", "kpkg_mark_synced", "kpkg_lock",
         "kpkg_end", "do_kpkg_install", "do_kpkg_remove", "do_kpkg_sync", "do_kpkg_status", "flash_reserve_kb",
         "flash_free_kb", "room_hint", "file_md5")


def function_text(text: str, name: str) -> str:
    m = re.search(rf"^{name}\(\) \{{\n.*?^\}}\n", text, re.S | re.M)
    assert m, name
    return m.group(0)


def package(name: str, build: str, platform: str = "v4") -> bytes:
    """a package tarball as build/build_rootfs6.sh makes it"""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tar:
        files = {"PACKAGE": f"name={name}\nbuild={build}\nkernel=6.18.65\nplatform={platform}\n".encode(),
                 f"modules/kernel/drivers/{name}.ko": b"\x7fELF" + b"m" * 4000}
        if name == "usb-storage":
            files["bin/mke2fs"] = b"\x7fELF" + b"e" * 3000
        for path, data in files.items():
            info = tarfile.TarInfo(path)
            info.size = len(data)
            info.mode = 0o755 if path.startswith("bin/") else 0o644
            tar.addfile(info, io.BytesIO(data))
    return buf.getvalue()


class KpkgCommands(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        r = self.root = pathlib.Path(self.tmp.name)
        for d in ("cache/kernel6", "tmp", "data/harmony", "proc", "usr/lib/kernel6", "serve", "stub"):
            (r / d).mkdir(parents=True)
        (r / "proc/mtd").write_text('dev:    size   erasesize  name\nmtd4: 009f0000 00010000 "data"\n')
        (r / "proc/modules").write_text("ath9k 98304 0 - Live 0x0\n")
        (r / "usr/lib/kernel6/kpkg.build").write_text(BUILD + "\n")
        (r / "usr/lib/kernel6/kpkg.index").write_text(
            "usb-storage kernel/drivers/usb-storage.ko\nusb-wifi kernel/drivers/usb-wifi.ko\n"
            "usb-wifi kernel/drivers/net/wireless/mediatek/mt76/mt76x0/mt76x0u.ko\n")
        self.serve(BUILD)
        stubs = {
            "df": 'case "$*" in */cache*) f=${CACHE_FREE:-4000} ;; *) f=${TMP_FREE:-20000} ;; esac\n'
                  'echo "Filesystem 1K-blocks Used Available"; echo "mtd:data 9999 0 $f"',
            "sync": "exit 0",
            "sleep": "exit 0",
        }
        for name, body in stubs.items():
            f = r / "stub" / name
            f.write_text(f"#!/bin/sh\n{body}\n")
            f.chmod(0o755)
        text = SCRIPT.read_text()
        func = "".join(function_text(text, n) for n in FUNCS)
        func = re.sub(r"(?<![\w/.-])/(proc|cache|tmp|data|usr/lib/kernel6)/", lambda m: f"{r}{m.group(0)}", func)
        # the lock's owner is a real process: these read the host's /proc
        func += "".join(function_text(text, n) for n in ("apply_lock_owner_runs", "proc_start"))
        self.downloads = r / "downloads"
        harness = f"""
REPO=http://pkg.invalid
TIMESTAMP=1
TAR=tar
ROM_PLATFORM=v4
APPLY_LOCK='{r}/tmp/ota_update.lock'
KPKG_DIR='{r}/cache/kernel6/pkg'
KPKG_INDEX='{r}/usr/lib/kernel6/kpkg.index'
KPKG_BUILD=$(tr -d '\\r\\n ' 2>/dev/null < '{r}/usr/lib/kernel6/kpkg.build')
KPKG_WANTED_FILE='{r}/cache/kernel6/kpkg-wanted'
KPKG_KB=0
KPKG_NEW=""
KPKG_NEW_BUILD=""
KPKG_LOCKED=0
fetch_signed_manifest() {{ [ "${{NO_MANIFEST:-}}" != 1 ] && cp '{r}/serve/manifest.json' "$1/manifest.json"; }}
download_retry() {{ echo "$1" >> '{self.downloads}'; cp "{r}/serve/$(basename "${{1%%\\?*}}")" "$2" 2>/dev/null; }}
verify_files() {{
  case "$*" in
    *harmony-hub-rootfs.sqfs=*) [ "${{BAD_ROOT:-}}" != 1 ] ;;
    *) [ "${{BAD_SIG:-}}" != 1 ] ;;
  esac
}}
{func}
"$@"
"""
        self.harness = r / "harness.sh"
        self.harness.write_text(harness)

    def tearDown(self):
        self.tmp.cleanup()

    def serve(self, build: str, platform: str = "v4"):
        files = {}
        for name in ("usb-storage", "usb-wifi"):
            data = package(name, build, platform)
            (self.root / "serve" / f"{name}.tar.gz").write_bytes(data)
            files[f"kernel6/pkg/{name}.tar.gz"] = {"size": len(data), "md5": hashlib.md5(data).hexdigest(),
                                                   "sha256": hashlib.sha256(data).hexdigest()}
        files["kernel6/harmony-hub-rootfs.sqfs"] = {"size": 1, "md5": "0", "sha256": "0" * 64}
        (self.root / "serve/manifest.json").write_text(
            json.dumps({"version": "9.9.9", "platform": platform, "files": files}, indent=2))
        return files

    def run_it(self, func: str, *args: str, **env) -> subprocess.CompletedProcess:
        e = dict(os.environ, PATH=f"{self.root}/stub:/usr/bin:/bin", **env)
        return subprocess.run(["sh", str(self.harness), func, *args], env=e, capture_output=True, text=True, timeout=60)

    def pkg(self, name: str, build: str = BUILD) -> pathlib.Path:
        return self.root / "cache/kernel6/pkg" / build / name

    def installed(self, name: str, build: str = BUILD):
        d = self.pkg(name, build)
        for f in ("PACKAGE", "modules/kernel/drivers/x.ko"):
            (d / f).parent.mkdir(parents=True, exist_ok=True)
        (d / "PACKAGE").write_text(f"name={name}\nbuild={build}\n")
        return d

    def test_install(self):
        res = self.run_it("do_kpkg_install", "usb-storage")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn("[+] Installed the usb-storage package", res.stdout)
        d = self.pkg("usb-storage")
        self.assertIn(f"build={BUILD}", (d / "PACKAGE").read_text())
        self.assertTrue(os.access(d / "bin/mke2fs", os.X_OK))
        self.assertTrue((d / "modules/kernel/drivers/usb-storage.ko").is_file())
        sha = hashlib.sha256((self.root / "serve/usb-storage.tar.gz").read_bytes()).hexdigest()
        self.assertEqual((d / ".sha256").read_text().strip(), sha)
        self.assertEqual(sorted(p.name for p in d.parent.iterdir()), ["usb-storage"], "no .new left behind")
        self.assertFalse((self.root / "tmp/ota_update.lock").exists())
        self.assertEqual([p.name for p in (self.root / "tmp").iterdir()], [], "the download in RAM goes")
        # installed: nothing fetched again
        self.downloads.unlink()
        res = self.run_it("do_kpkg_install", "usb-storage")
        self.assertEqual(res.returncode, 0)
        self.assertFalse(self.downloads.exists())

    def test_install_clears_the_rescue_note(self):
        (self.root / "cache/kernel6/usb-pkg-missing").write_text(BUILD + "\n")
        self.assertEqual(self.run_it("do_kpkg_install", "usb-storage").returncode, 0)
        self.assertFalse((self.root / "cache/kernel6/usb-pkg-missing").exists())

    def test_package_of_another_build_needs_an_update(self):
        # the update source holds a newer release than the Hub runs: exit 4 (update_required), and
        # the package stays wanted, so the update installs it with the new system
        self.serve(NEW_BUILD)
        res = self.run_it("do_kpkg_install", "usb-wifi")
        self.assertEqual(res.returncode, 4)
        self.assertIn("update_required", res.stdout)
        self.assertFalse((self.root / "cache/kernel6/pkg").exists())
        self.assertEqual(self.run_it("kpkg_wanted").stdout.split(), ["usb-wifi"])

    def test_too_little_ram_changes_nothing(self):
        res = self.run_it("do_kpkg_install", "usb-wifi", TMP_FREE="1000")
        self.assertEqual(res.returncode, 1)
        self.assertIn("Not enough free RAM", res.stdout)
        self.assertFalse(self.downloads.exists())

    def test_installed_stays_wanted_until_removed(self):
        self.assertEqual(self.run_it("do_kpkg_install", "usb-wifi").returncode, 0)
        self.assertEqual((self.root / "cache/kernel6/kpkg-wanted").read_text(), "usb-wifi\n")
        self.assertEqual(self.run_it("do_kpkg_remove", "usb-wifi").returncode, 0)
        self.assertFalse((self.root / "cache/kernel6/kpkg-wanted").exists())
        self.assertEqual(self.run_it("kpkg_wanted").stdout, "")

    def test_remove_refused_with_the_adapter_switch_on(self):
        self.installed("usb-wifi")
        (self.root / "data/harmony/ethernet.conf").write_text("USB_WIFI_ADAPTER=1\n")
        res = self.run_it("do_kpkg_remove", "usb-wifi")
        self.assertEqual(res.returncode, 1)
        self.assertIn("switch is on", res.stdout)
        self.assertTrue(self.pkg("usb-wifi").exists())

    def test_package_of_another_platform_is_refused(self):
        self.serve(BUILD, platform="v4-time64")
        res = self.run_it("do_kpkg_install", "usb-wifi")
        self.assertEqual(res.returncode, 1)
        self.assertFalse(self.pkg("usb-wifi").exists())

    def test_bad_signature_changes_nothing(self):
        res = self.run_it("do_kpkg_install", "usb-wifi", BAD_SIG="1")
        self.assertEqual(res.returncode, 1)
        self.assertIn("does not match the signed manifest", res.stdout)
        self.assertFalse((self.root / "cache/kernel6/pkg").exists())
        res = self.run_it("do_kpkg_install", "usb-wifi", NO_MANIFEST="1")
        self.assertEqual(res.returncode, 1)
        self.assertFalse((self.root / "cache/kernel6/pkg").exists())

    def test_no_room_changes_nothing(self):
        # the flash reserve alone (four 64 KB blocks) is more than 100 KB
        res = self.run_it("do_kpkg_install", "usb-wifi", CACHE_FREE="100")
        self.assertEqual(res.returncode, 1)
        self.assertIn("needs about", res.stdout)
        self.assertFalse(self.pkg("usb-wifi").exists())

    def test_names(self):
        for name in ("usb-ethernet", "../usb-wifi", "-r", ""):
            res = self.run_it("do_kpkg_install", name)
            self.assertEqual(res.returncode, 1, name)
        self.assertFalse(self.downloads.exists())

    def test_no_packages_on_this_system(self):
        # a root file system that has every driver
        (self.root / "usr/lib/kernel6/kpkg.build").unlink()
        res = self.run_it("do_kpkg_install", "usb-wifi")
        self.assertEqual(res.returncode, 1)
        self.assertIn("no kernel module packages", res.stdout)

    def test_not_during_an_update(self):
        lock = self.root / "tmp/ota_update.lock"
        lock.mkdir()
        sleeper = subprocess.Popen(["sleep", "30"])
        try:
            (lock / "pid").write_text(f"{sleeper.pid}\n")
            start = pathlib.Path(f"/proc/{sleeper.pid}/stat").read_text().rsplit(")", 1)[1].split()[19]
            (lock / "start").write_text(start + "\n")
            res = self.run_it("do_kpkg_install", "usb-wifi")
            self.assertEqual(res.returncode, 1)
            self.assertIn("software update is running", res.stdout)
            self.assertTrue(lock.is_dir(), "the update's lock stays")
        finally:
            sleeper.kill()
            sleeper.wait()
        self.assertFalse(self.pkg("usb-wifi").exists())

    def test_remove(self):
        self.installed("usb-wifi")
        res = self.run_it("do_kpkg_remove", "usb-wifi")
        self.assertEqual(res.returncode, 0)
        self.assertFalse(self.pkg("usb-wifi").exists())
        self.assertEqual(self.run_it("do_kpkg_remove", "usb-wifi").returncode, 0, "not installed: nothing to do")

    def test_remove_refused_while_used(self):
        self.installed("usb-storage")
        (self.root / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
        res = self.run_it("do_kpkg_remove", "usb-storage")
        self.assertEqual(res.returncode, 1)
        self.assertIn("USB stick", res.stdout)
        self.assertTrue(self.pkg("usb-storage").exists())
        self.installed("usb-wifi")
        (self.root / "proc/modules").write_text("mt76x0u 65536 0 - Live 0x0\n")
        res = self.run_it("do_kpkg_remove", "usb-wifi")
        self.assertEqual(res.returncode, 1)
        self.assertIn("mt76x0u is loaded", res.stdout)
        self.assertTrue(self.pkg("usb-wifi").exists())

    def test_status(self):
        self.installed("usb-wifi")
        res = self.run_it("do_kpkg_status")
        self.assertEqual(res.stdout.split("\n")[:3], [f"build={BUILD}", "usb-storage available", "usb-wifi installed"])

    def test_wanted(self):
        self.assertEqual(self.run_it("kpkg_wanted").stdout, "")
        self.installed("usb-wifi")
        self.installed("usb-storage", build=NEW_BUILD)   # another build's: not this system's
        self.assertEqual(self.run_it("kpkg_wanted").stdout.split(), ["usb-wifi"])
        (self.root / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
        self.assertEqual(self.run_it("kpkg_wanted").stdout.split(), ["usb-storage", "usb-wifi"])

    def test_wanted_on_a_root_with_every_driver(self):
        # the first update to a system with packages: the stick and USB Wi-Fi adapters in use
        (self.root / "usr/lib/kernel6/kpkg.build").unlink()
        (self.root / "data/harmony/ethernet.conf").write_text('USB_WIFI_ADAPTER="1"\r\n')
        self.assertEqual(self.run_it("kpkg_wanted").stdout.split(), ["usb-wifi"])
        # also on a system with packages: the switch on wants the adapter's drivers
        (self.root / "usr/lib/kernel6/kpkg.build").write_text(BUILD + "\n")
        self.assertEqual(self.run_it("kpkg_wanted").stdout.split(), ["usb-wifi"])
        (self.root / "usr/lib/kernel6/kpkg.build").unlink()
        (self.root / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
        self.assertEqual(self.run_it("kpkg_wanted").stdout.split(), ["usb-storage", "usb-wifi"])

    def stage_root(self):
        (self.root / "cache/kernel6/rootfs.sqfs").write_bytes(b"R" * 4096)
        self.serve(NEW_BUILD)

    def test_sync_for_the_staged_root(self):
        self.installed("usb-wifi")
        (self.root / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
        self.stage_root()
        res = self.run_it("do_kpkg_sync")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        for name in ("usb-storage", "usb-wifi"):
            self.assertIn(f"build={NEW_BUILD}", (self.pkg(name, NEW_BUILD) / "PACKAGE").read_text())
        self.assertTrue(self.pkg("usb-wifi").exists(), "the running system keeps its own until rc.sh")
        md5 = hashlib.md5(b"R" * 4096).hexdigest()
        self.assertEqual((self.root / "cache/kernel6/rootfs.sqfs.kpkg").read_text().strip(), md5)
        # once: the mark says the staged root has its packages
        self.downloads.unlink()
        self.assertEqual(self.run_it("do_kpkg_sync").returncode, 0)
        self.assertFalse(self.downloads.exists())

    def test_sync_needs_the_releases_root(self):
        (self.root / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
        self.stage_root()
        res = self.run_it("do_kpkg_sync", BAD_ROOT="1")
        self.assertEqual(res.returncode, 1)
        self.assertFalse(self.pkg("usb-storage", NEW_BUILD).exists())
        self.assertFalse((self.root / "cache/kernel6/rootfs.sqfs.kpkg").exists())

    def test_sync_without_anything_to_do(self):
        # nothing staged, or nothing used: no download at all
        self.assertEqual(self.run_it("do_kpkg_sync").returncode, 0)
        self.stage_root()
        self.assertEqual(self.run_it("do_kpkg_sync").returncode, 0)
        self.assertFalse(self.downloads.exists())

    def test_sync_skips_a_package_the_release_does_not_have(self):
        # its root file system has the drivers again
        self.installed("usb-wifi")
        self.stage_root()
        m = json.loads((self.root / "serve/manifest.json").read_text())
        del m["files"]["kernel6/pkg/usb-wifi.tar.gz"]
        (self.root / "serve/manifest.json").write_text(json.dumps(m, indent=2))
        self.assertEqual(self.run_it("do_kpkg_sync").returncode, 0)
        self.assertFalse(self.pkg("usb-wifi", NEW_BUILD).exists())
        self.assertFalse(self.downloads.exists())


RC = REPO_DIR / "build" / "kernel6" / "rc.sh"


def rc_block(start: str, end: str) -> str:
    text = RC.read_text()
    i = text.index(start)
    return text[i:text.index(end, i)]


class RcPackages(unittest.TestCase):
    """build/kernel6/rc.sh: the packages of other kernel builds go (not while a root file system
    is staged: it may be theirs), the installed packages' firmware is linked into the firmware
    path, and a rescue boot caused by a missing usb-storage package fetches it and restarts"""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        r = self.root = pathlib.Path(self.tmp.name)
        for d in ("cache/kernel6/pkg", "usr/lib/kernel6/firmware", "var/volatile", "sys", "stub", "data/harmony", "tmp"):
            (r / d).mkdir(parents=True)
        (r / "usr/lib/kernel6/kpkg.build").write_text(BUILD + "\n")
        (r / "usr/lib/kernel6/kpkg.index").write_text("usb-storage kernel/a.ko\nusb-wifi kernel/b.ko\n")
        (r / "usr/lib/kernel6/firmware/regulatory.db").write_text("db")

    def tearDown(self):
        self.tmp.cleanup()

    def sandbox(self, block: str) -> str:
        return re.sub(r"(?<![\w/.-])/(cache|usr/lib/kernel6|var/volatile|sys|data|tmp|proc)/",
                      lambda m: f"{self.root}{m.group(0)}", block).replace("$K/", f"{self.root}/usr/lib/kernel6/")

    def run_sh(self, script: str, **env) -> subprocess.CompletedProcess:
        e = dict(os.environ, PATH=f"{self.root}/stub:/usr/bin:/bin", **env)
        return subprocess.run(["sh", "-c", script], env=e, capture_output=True, text=True, timeout=30)

    def pkg(self, build: str, name: str) -> pathlib.Path:
        d = self.root / "cache/kernel6/pkg" / build / name
        d.mkdir(parents=True)
        (d / "PACKAGE").write_text(f"name={name}\n")
        return d

    def packages_block(self) -> str:
        return self.sandbox(rc_block("KB=\"\"\nKP=\"\"\n", "ln -sf ttyATH0"))

    def test_other_builds_go(self):
        self.pkg(BUILD, "usb-wifi")
        self.pkg(NEW_BUILD, "usb-wifi")
        res = self.run_sh("ROOTFS=1\n" + self.packages_block() + 'echo "KP=$KP"\nkpkg_ok usb-wifi && echo ok-wifi\n'
                          "kpkg_ok usb-storage || echo no-storage\nkpkg_ok usb-ethernet && echo ok-builtin\n")
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(sorted(p.name for p in (self.root / "cache/kernel6/pkg").iterdir()), [BUILD])
        self.assertIn(f"KP={self.root}/cache/kernel6/pkg/{BUILD}", res.stdout)
        self.assertIn(f"kernel module packages of build {NEW_BUILD} removed", res.stdout)
        self.assertEqual(res.stdout.split()[-3:], ["ok-wifi", "no-storage", "ok-builtin"])

    def test_nothing_goes_while_a_root_is_staged(self):
        # an update stored the packages of the root file system init writes at the next boot
        self.pkg(NEW_BUILD, "usb-storage")
        (self.root / "cache/kernel6/rootfs.sqfs").write_text("R")
        res = self.run_sh("ROOTFS=1\n" + self.packages_block())
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertTrue((self.root / "cache/kernel6/pkg" / NEW_BUILD / "usb-storage").exists())

    def test_fallback_boot_leaves_packages(self):
        self.pkg(NEW_BUILD, "usb-storage")
        res = self.run_sh("ROOTFS=0\n" + self.packages_block() + "kpkg_ok usb-storage || echo no\n")
        self.assertTrue((self.root / "cache/kernel6/pkg" / NEW_BUILD).exists())
        self.assertEqual(res.stdout.split(), ["no"])

    def firmware(self) -> tuple[str, pathlib.Path]:
        block = self.sandbox(rc_block("FW=/usr/lib/kernel6/firmware\n", "\n# USB Wi-Fi adapter"))
        path = self.root / "sys/module/firmware_class/parameters/path"
        path.parent.mkdir(parents=True)
        res = self.run_sh(f"KP='{self.root}/cache/kernel6/pkg/{BUILD}'\n" + block)
        self.assertEqual(res.returncode, 0, res.stderr)
        return path.read_text().strip(), self.root / "var/volatile/firmware"

    def test_firmware_path_without_packages(self):
        path, links = self.firmware()
        self.assertEqual(path, f"{self.root}/usr/lib/kernel6/firmware")
        self.assertFalse(links.exists())

    def test_firmware_path_with_the_usb_wifi_package(self):
        d = self.pkg(BUILD, "usb-wifi")
        (d / "firmware/rtw88").mkdir(parents=True)
        (d / "firmware/rtw88/rtw8822b_fw.bin").write_text("fw")
        (d / "firmware/mt7662.bin").write_text("fw")
        path, links = self.firmware()
        self.assertEqual(path, str(links))
        self.assertEqual(sorted(p.name for p in links.iterdir()), ["mt7662.bin", "regulatory.db", "rtw88"])
        self.assertEqual((links / "rtw88/rtw8822b_fw.bin").read_text(), "fw")
        self.assertEqual((links / "regulatory.db").read_text(), "db")

    def rescue(self, missing: str, update_sh: str | None) -> pathlib.Path:
        block = rc_block("# The stick could not mount because the usb-storage package", "up \"USB device side\"")
        block = self.sandbox(block).replace("/dev/kmsg", "/dev/null")
        if update_sh is not None:
            u = self.root / "data/harmony/update.sh"
            u.write_text(update_sh)
            u.chmod(0o755)
        (self.root / "cache/kernel6/usb-pkg-missing").write_text(missing + "\n")
        ip = self.root / "stub/ip"
        ip.write_text("#!/bin/sh\necho 'default via 10.0.0.1 dev ath0'\n")
        ip.chmod(0o755)
        for name in ("sleep", "sync"):
            (self.root / "stub" / name).write_text("#!/bin/sh\nexit 0\n")
            (self.root / "stub" / name).chmod(0o755)
        trigger = self.root / "proc/sysrq-trigger"
        trigger.parent.mkdir(exist_ok=True)
        script = (f"RESCUE=1\nROOTFS=1\nKB={BUILD}\nKP='{self.root}/cache/kernel6/pkg/{BUILD}'\n"
                  f"F='{self.root}/cache/kernel6'\n{block}\nwait\n")
        res = self.run_sh(script)
        self.assertEqual(res.returncode, 0, res.stderr)
        return trigger

    FAKE_UPDATE = ("#!/bin/sh\n# kpkg-install\n[ \"$1 $2\" = 'kpkg-install usb-storage' ] || exit 1\n"
                   f"mkdir -p '@PKG@' && echo name=usb-storage > '@PKG@/PACKAGE'\n")

    def test_rescue_fetches_the_missing_package_and_restarts(self):
        pkg = self.root / "cache/kernel6/pkg" / BUILD / "usb-storage"
        trigger = self.rescue(BUILD, self.FAKE_UPDATE.replace("@PKG@", str(pkg)))
        self.assertTrue((pkg / "PACKAGE").exists())
        self.assertEqual(trigger.read_text().strip(), "b")

    def test_rescue_stays_when_the_fetch_fails(self):
        trigger = self.rescue(BUILD, "#!/bin/sh\n# kpkg-install\nexit 1\n")
        self.assertFalse(trigger.exists())

    def test_rescue_updates_when_the_package_comes_with_a_newer_system(self):
        log = self.root / "update_calls"
        trigger = self.rescue(BUILD, f"#!/bin/sh\n# kpkg-install\necho \"$*\" >> '{log}'\n"
                                     "[ \"$1\" = kpkg-install ] && exit 4\nexit 0\n")
        self.assertEqual(log.read_text().split("\n")[:2], ["kpkg-install usb-storage", "apply"])
        self.assertFalse(trigger.exists(), "the update restarts the Hub itself")

    def test_background_install_as_the_api_job(self):
        # an adapter found at boot without its package: one run of kpkg-install once a route is up
        m = re.search(r"^kpkg_bg_install\(\) \{\n.*?^\}\n", RC.read_text(), re.S | re.M)
        func = self.sandbox(m.group(0))
        u = self.root / "data/harmony/update.sh"
        u.write_text(f"#!/bin/sh\n# kpkg-install\necho \"$*\" > '{self.root}/update_calls'\necho '[+] Installed'\n")
        (self.root / "proc").mkdir(exist_ok=True)
        (self.root / "proc/uptime").write_text("123.45 100.00\n")
        ip = self.root / "stub/ip"
        ip.write_text("#!/bin/sh\necho 'default via 10.0.0.1 dev ath0'\n")
        ip.chmod(0o755)
        res = self.run_sh(func + "kpkg_bg_install usb-wifi\nwait\n")
        self.assertEqual(res.returncode, 0, res.stderr)
        import time
        for _ in range(50):
            if (self.root / "tmp/kernel_pkg.rc").exists():
                break
            time.sleep(0.1)
        self.assertEqual((self.root / "update_calls").read_text(), "kpkg-install usb-wifi\n")
        self.assertEqual((self.root / "tmp/kernel_pkg.rc").read_text().strip(), "0")
        self.assertEqual((self.root / "tmp/kernel_pkg.log").read_text(), "[+] Installed\n")
        self.assertFalse((self.root / "tmp/kernel_pkg_running").exists())

    def test_rescue_for_another_cause_fetches_nothing(self):
        # the note of another build (a root file system written since), or no update.sh that knows packages
        pkg = self.root / "cache/kernel6/pkg" / BUILD / "usb-storage"
        self.assertFalse(self.rescue(NEW_BUILD, self.FAKE_UPDATE.replace("@PKG@", str(pkg))).exists())
        self.assertFalse(pkg.exists())
        self.assertFalse(self.rescue(BUILD, "#!/bin/sh\nexit 0\n").exists())


class KpkgApi(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build_hub_daemon_test()

    def test_api(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            lib, pkg = t / "lib", t / "cache/kernel6/pkg"
            lib.mkdir()
            pkg.mkdir(parents=True)
            (lib / "kpkg.build").write_text(BUILD + "\n")
            (lib / "kpkg.index").write_text("usb-storage kernel/a.ko\nusb-storage kernel/b.ko\nusb-wifi kernel/c.ko\n")
            (pkg / BUILD / "usb-wifi").mkdir(parents=True)
            (pkg / BUILD / "usb-wifi" / "PACKAGE").write_text("name=usb-wifi\n")
            env = {"HARMONY_TEST_TMP_DIR": tmp, "HARMONY_KPKG_LIB": str(lib), "HARMONY_KPKG_DIR": str(pkg),
                   "HARMONY_UPDATE_SH": str(t / "update.sh")}
            with HubHarness(port=PORT, env=env) as hub:
                st, r = hub.http_get("/api/kernel-packages")
                self.assertEqual(st, 200)
                self.assertEqual(r["build"], BUILD)
                self.assertEqual(r["packages"], [{"name": "usb-storage", "installed": False, "needed": False},
                                                 {"name": "usb-wifi", "installed": True, "needed": False}])
                self.assertFalse(r["busy"])

                # the data on a stick without the package; an adapter rc.sh found without its package
                (t / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
                (t / "harmony_usb_wifi_pkg_missing").write_text("rtw88_8822bu\n")
                import shutil
                shutil.rmtree(pkg / BUILD / "usb-wifi")
                st, r = hub.http_get("/api/kernel-packages")
                self.assertEqual(r["packages"], [
                    {"name": "usb-storage", "installed": False, "needed": True, "reason": "usb-data"},
                    {"name": "usb-wifi", "installed": False, "needed": True, "reason": "adapter",
                     "driver": "rtw88_8822bu"}])

                for body in ({"action": "install"}, {"action": "install", "name": "usb-ethernet"},
                             {"action": "install", "name": "usb-wifi;reboot"}, {"action": "upgrade", "name": "usb-wifi"},
                             {}):
                    st, r = hub.http_post("/api/kernel-packages", body)
                    self.assertEqual(st, 400, body)
                st, r = hub.http_post("/api/kernel-packages", {"action": "install", "name": "usb-wifi"})
                self.assertEqual((st, r.get("action"), r.get("name")), (202, "install", "usb-wifi"))
                st, r = hub.http_get("/api/kernel-packages")
                self.assertTrue(r["busy"])
                st, r = hub.http_post("/api/kernel-packages", {"action": "remove", "name": "usb-wifi"})
                self.assertEqual(st, 409)

                os.unlink(os.path.join(tmp, "kernel_pkg_running"))
                (t / "kernel_pkg.rc").write_text("1\n")
                (t / "kernel_pkg.log").write_text("[*] ...\n[-] The usb-wifi package on x is for another system\n\n")
                st, r = hub.http_get("/api/kernel-packages")
                self.assertFalse(r["busy"])
                self.assertTrue(r.get("failed"))
                self.assertEqual(r["message"], "[-] The usb-wifi package on x is for another system")
                self.assertNotIn("update_required", r)
                # exit 4: the package comes with the newer system the update source holds
                (t / "kernel_pkg.rc").write_text("4\n")
                st, r = hub.http_get("/api/kernel-packages")
                self.assertTrue(r.get("update_required"))

                # installed after the boot found the adapter: taken at the next restart
                (pkg / BUILD / "usb-wifi").mkdir(parents=True)
                (pkg / BUILD / "usb-wifi" / "PACKAGE").write_text("name=usb-wifi\n")
                st, r = hub.http_get("/api/kernel-packages")
                self.assertEqual(r["packages"][1], {"name": "usb-wifi", "installed": True, "needed": False,
                                                    "restart_needed": True})

                # the adapter switch turned on installs the package in the background
                import shutil
                shutil.rmtree(pkg / BUILD / "usb-wifi")
                st, r = hub.http_post("/api/ethernet-save", {"eth_enabled": True, "eth_mode": "dhcp",
                                                             "usb_wifi_adapter": True})
                self.assertEqual(st, 200, r)
                self.assertTrue(r.get("package_install"), r)
                self.assertTrue((t / "kernel_pkg_running").exists())
                os.unlink(t / "kernel_pkg_running")
                st, r = hub.http_post("/api/ethernet-save", {"eth_enabled": True, "eth_mode": "dhcp",
                                                             "usb_wifi_adapter": False})
                self.assertNotIn("package_install", r)
                self.assertFalse((t / "kernel_pkg_running").exists())

                # a system without packages
                (lib / "kpkg.build").unlink()
                st, r = hub.http_get("/api/kernel-packages")
                self.assertEqual((r["build"], r["packages"]), ("", []))
                st, r = hub.http_post("/api/kernel-packages", {"action": "install", "name": "usb-wifi"})
                self.assertEqual(st, 400)


if __name__ == "__main__":
    unittest.main(verbosity=2)
