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
OFFICIAL = {"OTA_V4_STABLE": "ota4", "OTA_V4_BETA": "ota-beta", "OTA_T64_STABLE": "ota4-time64", "OTA_T64_BETA": "ota-beta-time64"}
FUNCS = ("kpkg_name_ok", "kpkg_field", "kpkg_manifest_sha", "kpkg_flash_kb", "kpkg_wanted", "kpkg_adapter_on", "kpkg_bt_on",
         "kpkg_wifi_24_fallback",
         "kpkg_want", "kpkg_unwant", "kpkg_manifest_kb", "kpkg_tmp_ok", "kpkg_stick", "kpkg_platform", "kpkg_required",
         "kpkg_pre_reboot_required",
         "kpkg_hint", "kpkg_release_has_build", "kpkg_stored", "kpkg_fetch", "kpkg_unpack", "kpkg_plan", "kpkg_drop",
         "kpkg_get", "kpkg_get_failed", "kpkg_bring_optional", "kpkg_prune", "kpkg_sources", "kpkg_followed",
         "kpkg_find", "kpkg_room", "kpkg_mark_synced", "kpkg_lock",
         "kpkg_end", "do_kpkg_install", "do_kpkg_remove", "do_kpkg_sync", "do_kpkg_status", "flash_reserve_kb",
         "flash_free_kb", "room_hint", "file_md5", "repo_ok", "is_version_newer")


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
        for d in ("cache/kernel6", "tmp", "data/harmony", "etc", "proc", "usr/lib/kernel6", "serve", "stub"):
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
        func = re.sub(r"(?<![\w/.-])/(proc|cache|tmp|data|etc|usr/lib/kernel6)/", lambda m: f"{r}{m.group(0)}", func)
        # the lock's owner is a real process: these read the host's /proc
        func += "".join(function_text(text, n) for n in ("apply_lock_owner_runs", "proc_start"))
        self.downloads = r / "downloads"
        harness = f"""
{"".join(f"{k}=http://host.invalid/{v}" + chr(10) for k, v in OFFICIAL.items())}
OTA_STABLE="$OTA_V4_STABLE"
OTA_BETA="$OTA_V4_BETA"
UPDATE_CHANNEL="${{UPDATE_CHANNEL:-stable}}"
DEV_CHANNEL=0
REPO="http://host.invalid/${{SOURCE:-ota4}}"
TOKEN_ARG="${{TOKEN_ARG:-}}"
TIMESTAMP=1
TAR=tar
ROM_PLATFORM=v4
get_local_version() {{ echo "${{LOCAL_VER:-4.0.0}}"; }}
APPLY_LOCK='{r}/tmp/ota_update.lock'
KPKG_DIR='{r}/cache/kernel6/pkg'
KPKG_INDEX='{r}/usr/lib/kernel6/kpkg.index'
KPKG_BUILD=$(tr -d '\\r\\n ' 2>/dev/null < '{r}/usr/lib/kernel6/kpkg.build')
KPKG_WANTED_FILE='{r}/cache/kernel6/kpkg-wanted'
KPKG_KB=0
KPKG_NEW=""
KPKG_STORED=""
KPKG_LOCKED=0
# a source is the folder of its branch in serve/; every manifest read is noted with the token sent
fetch_signed_manifest() {{
  echo "${{REPO##*/}} ${{TOKEN_ARG:--}}" >> '{r}/asked'
  [ "${{NO_MANIFEST:-}}" != 1 ] && cp "{r}/serve/${{REPO##*/}}/manifest.json" "$1/manifest.json" 2>/dev/null || return 1
  sed -n 's/.*"version": "\\(.*\\)",.*/\\1/p' "$1/manifest.json"
}}
download_retry() {{ echo "$1" >> '{self.downloads}'; cp "{r}/serve/${{REPO##*/}}/$(basename "${{1%%\\?*}}")" "$2" 2>/dev/null; }}
# the SHA-256 of each file against the manifest, as hub_util ota-verify
verify_files() {{
  for _vf; do
    case "$_vf" in *.tar.gz=*) [ "${{BAD_SIG:-}}" = 1 ] && return 1 ;; esac
    [ "$(kpkg_manifest_sha "${{_vf%%=*}}")" = "$(sha256sum "${{_vf#*=}}" | cut -d' ' -f1)" ] || return 1
  done
}}
{func}
"$@"
"""
        self.harness = r / "harness.sh"
        self.harness.write_text(harness)

    def tearDown(self):
        self.tmp.cleanup()

    def serve(self, build: str, platform: str = "v4", source: str = "ota4", version: str = "9.9.9",
              root: bytes = b"R" * 4096):
        """the release of a branch: its manifest, the two packages, the root file system's hash"""
        serve = self.root / "serve" / source
        serve.mkdir(parents=True, exist_ok=True)
        kid = (build + "\n").encode()
        files = {"kernel6/kbuild-id": {"size": len(kid), "md5": "0", "sha256": hashlib.sha256(kid).hexdigest()}}
        for name in ("usb-storage", "usb-wifi"):
            data = package(name, build, platform)
            (serve / f"{name}.tar.gz").write_bytes(data)
            files[f"kernel6/pkg/{name}.tar.gz"] = {"size": len(data), "md5": hashlib.md5(data).hexdigest(),
                                                   "sha256": hashlib.sha256(data).hexdigest()}
        files["kernel6/harmony-hub-rootfs.sqfs"] = {"size": len(root), "md5": "0",
                                                     "sha256": hashlib.sha256(root).hexdigest()}
        (serve / "manifest.json").write_text(
            json.dumps({"version": version, "platform": platform, "files": files}, indent=2))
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
        sha = hashlib.sha256((self.root / "serve/ota4/usb-storage.tar.gz").read_bytes()).hexdigest()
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
        # the manifest names this platform, the package another one
        self.serve(BUILD, platform="v4-time64")
        m = self.root / "serve/ota4/manifest.json"
        m.write_text(m.read_text().replace('"platform": "v4-time64"', '"platform": "v4"'))
        res = self.run_it("do_kpkg_install", "usb-wifi")
        self.assertEqual(res.returncode, 1)
        self.assertIn("is for another system", res.stdout)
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
        self.assertIn("KB needed on flash", res.stdout)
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

    def test_usb_bluetooth_in_use(self):
        conf = self.root / "data/harmony/config/bt_adapters.json"
        conf.parent.mkdir()
        conf.write_text('{"adapters": [{"id": "default"}]}')
        self.assertEqual(self.run_it("kpkg_wanted").stdout, "")
        conf.write_text('{"adapters": [{"id": "default"}, {"id": "usb1"}]}')
        self.assertEqual(self.run_it("kpkg_wanted").stdout.split(), ["usb-bluetooth"])
        self.assertEqual(self.run_it("kpkg_required", "usb-bluetooth").returncode, 1, "it never stops an update")
        self.installed("usb-bluetooth")
        self.assertEqual(self.run_it("kpkg_hint").stdout, "")
        res = self.run_it("do_kpkg_remove", "usb-bluetooth")
        self.assertEqual(res.returncode, 1)
        self.assertIn("USB Bluetooth adapter is set up", res.stdout)
        conf.unlink()
        self.assertIn("usb-bluetooth", self.run_it("kpkg_hint").stdout)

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

    def test_usb_storage_not_wanted_off_usb(self):
        self.installed("usb-storage")
        self.installed("usb-wifi")
        self.assertEqual(self.run_it("kpkg_wanted").stdout.split(), ["usb-wifi"])
        (self.root / "cache/kernel6/kpkg-wanted").write_text("usb-storage\n")
        self.assertEqual(self.run_it("kpkg_wanted").stdout.split(), ["usb-storage", "usb-wifi"])

    def test_usb_wifi_deferred_with_24ghz_fallback(self):
        (self.root / "data/harmony/ethernet.conf").write_text("USB_WIFI_ADAPTER=1\n")
        self.installed("usb-wifi")
        wpa_cli = self.root / "stub" / "wpa_cli"
        wpa_cli.write_text(
            "#!/bin/sh\n"
            "d=\"$(dirname \"$0\")/..\"\n"
            "case \"$*\" in\n"
            "  *scan_results*) cat \"$d/scan_results\" 2>/dev/null ;;\n"
            "  *scan*) echo OK ;;\n"
            "esac\n"
        )
        wpa_cli.chmod(0o755)
        (self.root / "scan_results").write_text("bssid / frequency / signal level / flags / ssid\n")

        # kpkg_required stays 0 (in use) and kpkg_hint never suggests removing usb-wifi
        self.assertEqual(self.run_it("kpkg_required", "usb-wifi").returncode, 0)
        self.assertEqual(self.run_it("kpkg_hint").stdout, "")

        # No wpa_supplicant.conf -> usb-wifi stays pre-reboot required
        self.assertEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)

        # Stored 2.4 GHz network, but NOT in scan_results (or only on 5 GHz) -> stays required
        (self.root / "etc/wpa_supplicant.conf").write_text(
            'network={\n\tssid="Home2G"\n\tpsk="secret"\n\tid_str="hng-2g"\n}\n'
        )
        (self.root / "scan_results").write_text(
            "bssid / frequency / signal level / flags / ssid\n"
            "aa:bb:cc:dd:ee:ff\t5180\t-45\t[WPA2-PSK-CCMP][ESS]\tHome2G\n"
            "aa:bb:cc:dd:ee:01\t2437\t-50\t[WPA2-PSK-CCMP][ESS]\tOtherNet\n"
        )
        self.assertEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)

        # Disabled block or block without ssid does not count even if SSID is in 2.4 GHz scan
        (self.root / "etc/wpa_supplicant.conf").write_text(
            'network={\n\tkey_mgmt=NONE\n}\n'
            'network={\n\tssid="Home2G"\n\tdisabled=1\n}\n'
        )
        (self.root / "scan_results").write_text(
            "bssid / frequency / signal level / flags / ssid\n"
            "aa:bb:cc:dd:ee:ff\t2437\t-45\t[WPA2-PSK-CCMP][ESS]\tHome2G\n"
        )
        self.assertEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)

        # SSID with embedded quote reads to the last quote (Bob"s != Bob)
        (self.root / "etc/wpa_supplicant.conf").write_text(
            'network={\n\tssid="Bob"s"\n\tpsk="secret"\n}\n'
        )
        (self.root / "scan_results").write_text(
            "bssid / frequency / signal level / flags / ssid\n"
            "aa:bb:cc:dd:ee:ff\t2437\t-45\t[WPA2-PSK-CCMP][ESS]\tBob\n"
        )
        self.assertEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)

        # When both wpa_supplicant.conf and wpa_supplicant.ath0.conf exist, wpa_supplicant.conf wins (N16)
        (self.root / "etc/wpa_supplicant.conf").write_text(
            'network={\n\tssid="Only5G"\n\tpsk="secret"\n}\n'
        )
        (self.root / "etc/wpa_supplicant.ath0.conf").write_text(
            'network={\n\tssid="Home2G"\n\tpsk="secret"\n}\n'
        )
        (self.root / "scan_results").write_text(
            "bssid / frequency / signal level / flags / ssid\n"
            "aa:bb:cc:dd:ee:ff\t2437\t-45\t[WPA2-PSK-CCMP][ESS]\tHome2G\n"
        )
        self.assertEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)

        # Active stored SSID visible on 2.4 GHz in scan_results -> deferred (kpkg_pre_reboot_required != 0)
        # while kpkg_required remains 0 and kpkg_hint stays empty
        (self.root / "etc/wpa_supplicant.conf").write_text(
            'network={\n\tssid="Home2G"\n\tpsk="secret"\n\tid_str="hng-5g"\n}\n'
        )
        self.assertNotEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)
        self.assertEqual(self.run_it("kpkg_required", "usb-wifi").returncode, 0)
        self.assertEqual(self.run_it("kpkg_hint").stdout, "")

        # Also works via wpa_supplicant.ath0.conf when wpa_supplicant.conf is absent
        (self.root / "etc/wpa_supplicant.conf").unlink()
        self.assertNotEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)

        # do_kpkg_sync with low flash (100 KB) succeeds without usb-wifi and logs the built-in Wi-Fi message;
        # optional usb-storage still logs the "Nothing uses it now" message (N7)
        (self.root / "cache/kernel6/kpkg-wanted").write_text("usb-storage\n")
        (self.root / "cache/kernel6/rootfs.sqfs").write_bytes(b"R" * 4096)
        self.serve(NEW_BUILD)
        res = self.run_it("do_kpkg_sync", CACHE_FREE="100")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn("built-in 2.4 GHz Wi-Fi after the restart while rc.sh installs it", res.stdout)
        self.assertIn("No room for the usb-storage package of the new system", res.stdout)
        self.assertIn("Nothing uses it now: install it again after the update if you need it.", res.stdout)
        (self.root / "cache/kernel6/kpkg-wanted").unlink()

        # do_kpkg_sync when deferred usb-wifi fetch fails logs the built-in Wi-Fi message, not "Nothing uses it now" (N9)
        (self.root / "cache/kernel6/rootfs.sqfs.kpkg").unlink(missing_ok=True)
        res = self.run_it("do_kpkg_sync", CACHE_FREE="4000", BAD_SIG="1")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn("The new system will use built-in 2.4 GHz Wi-Fi after the restart while rc.sh installs usb-wifi", res.stdout)
        self.assertNotIn("Nothing uses it now", res.stdout)

        # Race test (R1): scan_results returns 2437 on first call and only 5180 on any subsequent call;
        # decision is cached once per run so optional pass still sees usb-wifi as deferred and stores it
        (self.root / "scan_results_2").write_text(
            "bssid / frequency / signal level / flags / ssid\n"
            "aa:bb:cc:dd:ee:ff\t5180\t-45\t[WPA2-PSK-CCMP][ESS]\tHome2G\n"
        )
        wpa_cli.write_text(
            "#!/bin/sh\n"
            "d=\"$(dirname \"$0\")/..\"\n"
            "case \"$*\" in\n"
            "  *scan_results*)\n"
            "    cat \"$d/scan_results\" 2>/dev/null\n"
            "    [ -f \"$d/scan_results_2\" ] && mv -f \"$d/scan_results_2\" \"$d/scan_results\"\n"
            "    ;;\n"
            "  *scan*) echo OK ;;\n"
            "esac\n"
        )
        wpa_cli.chmod(0o755)
        (self.root / "cache/kernel6/rootfs.sqfs.kpkg").unlink(missing_ok=True)
        res = self.run_it("do_kpkg_sync", CACHE_FREE="4000")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertTrue((self.pkg("usb-wifi", NEW_BUILD) / "PACKAGE").exists())

    def test_usb_wifi_fresh_scan_and_timeout(self):
        (self.root / "data/harmony/ethernet.conf").write_text("USB_WIFI_ADAPTER=1\n")
        (self.root / "etc/wpa_supplicant.conf").write_text(
            'network={\n\tssid="Home2G"\n\tpsk="secret"\n}\n'
        )
        sleep_stub = self.root / "stub" / "sleep"
        sleep_stub.write_text(
            "#!/bin/sh\n"
            "d=\"$(dirname \"$0\")/..\"\n"
            "cur=$(cat \"$d/elapsed\" 2>/dev/null || echo 0)\n"
            "echo $((cur + ${1:-0})) > \"$d/elapsed\"\n"
        )
        sleep_stub.chmod(0o755)
        wpa_cli = self.root / "stub" / "wpa_cli"
        wpa_cli.write_text(
            "#!/bin/sh\n"
            "d=\"$(dirname \"$0\")/..\"\n"
            "echo \"$*\" >> \"$d/wpa_calls\"\n"
            "case \"$*\" in\n"
            "  *\"scan TYPE=ONLY freq=2412-2484\"*)\n"
            "    touch \"$d/scanned\"\n"
            "    echo OK\n"
            "    ;;\n"
            "  *scan_results*)\n"
            "    echo \"bssid / frequency / signal level / flags / ssid\"\n"
            "    echo \"aa:bb:cc:dd:ee:01\t5180\t-45\t[WPA2-PSK-CCMP][ESS]\tHome5G\"\n"
            "    t=$(cat \"$d/elapsed\" 2>/dev/null || echo 0)\n"
            "    need=$(cat \"$d/need_sec\" 2>/dev/null || echo 4)\n"
            "    if [ -f \"$d/scanned\" ] && [ \"$t\" -ge \"$need\" ]; then\n"
            "      echo \"aa:bb:cc:dd:ee:02\t2437\t-45\t[WPA2-PSK-CCMP][ESS]\tHome2G\"\n"
            "    fi\n"
            "    ;;\n"
            "esac\n"
        )
        wpa_cli.chmod(0o755)

        # Late result arrives at 4 s: scan must precede scan_results, and polling stops at 4 s
        (self.root / "elapsed").write_text("0\n")
        (self.root / "need_sec").write_text("4\n")
        res = self.run_it("kpkg_pre_reboot_required", "usb-wifi")
        self.assertNotEqual(res.returncode, 0)
        calls = (self.root / "wpa_calls").read_text().splitlines()
        self.assertEqual(calls[0], "-i ath0 scan TYPE=ONLY freq=2412-2484")
        self.assertTrue(all(c == "-i ath0 scan_results" for c in calls[1:]), calls)
        self.assertEqual((self.root / "elapsed").read_text().strip(), "4")

        # Never appears within 10 s -> stays pre-reboot required after 10 s
        (self.root / "scanned").unlink(missing_ok=True)
        (self.root / "wpa_calls").unlink(missing_ok=True)
        (self.root / "elapsed").write_text("0\n")
        (self.root / "need_sec").write_text("99\n")
        res = self.run_it("kpkg_pre_reboot_required", "usb-wifi")
        self.assertEqual(res.returncode, 0)
        self.assertEqual((self.root / "elapsed").read_text().strip(), "10")

        # Refused scan (FAIL): checks cached scan_results once without sleeping
        wpa_cli.write_text(
            "#!/bin/sh\n"
            "d=\"$(dirname \"$0\")/..\"\n"
            "case \"$*\" in\n"
            "  *scan_results*) cat \"$d/scan_results\" 2>/dev/null ;;\n"
            "  *scan*) cat \"$d/scan_reply\" 2>/dev/null ;;\n"
            "esac\n"
        )
        wpa_cli.chmod(0o755)
        (self.root / "scan_reply").write_text("FAIL\n")
        (self.root / "elapsed").write_text("0\n")
        (self.root / "scan_results").write_text(
            "bssid / frequency / signal level / flags / ssid\n"
            "aa:bb:cc:dd:ee:02\t2437\t-45\t[WPA2-PSK-CCMP][ESS]\tHome2G\n"
        )
        self.assertNotEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)
        self.assertEqual((self.root / "elapsed").read_text().strip(), "0")

        (self.root / "scan_results").write_text(
            "bssid / frequency / signal level / flags / ssid\n"
            "aa:bb:cc:dd:ee:01\t5180\t-45\t[WPA2-PSK-CCMP][ESS]\tHome5G\n"
        )
        self.assertEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)
        self.assertEqual((self.root / "elapsed").read_text().strip(), "0")

        # FAIL-BUSY (another scan or association is running): polls scan_results until it appears or 10 s elapse
        wpa_cli.write_text(
            "#!/bin/sh\n"
            "d=\"$(dirname \"$0\")/..\"\n"
            "case \"$*\" in\n"
            "  *scan_results*)\n"
            "    echo \"bssid / frequency / signal level / flags / ssid\"\n"
            "    echo \"aa:bb:cc:dd:ee:01\t5180\t-45\t[WPA2-PSK-CCMP][ESS]\tHome5G\"\n"
            "    t=$(cat \"$d/elapsed\" 2>/dev/null || echo 0)\n"
            "    need=$(cat \"$d/need_sec\" 2>/dev/null || echo 3)\n"
            "    [ \"$t\" -ge \"$need\" ] && echo \"aa:bb:cc:dd:ee:02\t2437\t-45\t[WPA2-PSK-CCMP][ESS]\tHome2G\"\n"
            "    ;;\n"
            "  *scan*) echo FAIL-BUSY ;;\n"
            "esac\n"
        )
        wpa_cli.chmod(0o755)
        (self.root / "elapsed").write_text("0\n")
        (self.root / "need_sec").write_text("3\n")
        self.assertNotEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)
        self.assertEqual((self.root / "elapsed").read_text().strip(), "3")

        (self.root / "elapsed").write_text("0\n")
        (self.root / "need_sec").write_text("99\n")
        self.assertEqual(self.run_it("kpkg_pre_reboot_required", "usb-wifi").returncode, 0)
        self.assertEqual((self.root / "elapsed").read_text().strip(), "10")

    def test_kpkg_plan_skips_scan_when_stored_or_unpublished(self):
        (self.root / "data/harmony/ethernet.conf").write_text("USB_WIFI_ADAPTER=1\n")
        (self.root / "etc/wpa_supplicant.conf").write_text(
            'network={\n\tssid="Home2G"\n\tpsk="secret"\n}\n'
        )
        wpa_cli = self.root / "stub" / "wpa_cli"
        wpa_cli.write_text("#!/bin/sh\necho \"$*\" >> \"$(dirname \"$0\")/../wpa_calls\"\necho FAIL\n")
        wpa_cli.chmod(0o755)
        (self.root / "cache/kernel6/rootfs.sqfs").write_bytes(b"R" * 4096)

        # 1. usb-wifi already stored for the staged build -> no wpa_cli call
        self.serve(NEW_BUILD)
        pkg_dir = self.pkg("usb-wifi", NEW_BUILD)
        pkg_dir.mkdir(parents=True)
        (pkg_dir / "PACKAGE").write_text(f"name=usb-wifi\nbuild={NEW_BUILD}\nplatform=v4\n")
        manifest = json.loads((self.root / "serve/ota4/manifest.json").read_text())
        (pkg_dir / ".sha256").write_text(manifest["files"]["kernel6/pkg/usb-wifi.tar.gz"]["sha256"] + "\n")
        res = self.run_it("do_kpkg_sync")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertFalse((self.root / "wpa_calls").exists())

        # 2. usb-wifi not published in the manifest -> no wpa_cli call
        import shutil
        shutil.rmtree(pkg_dir)
        (self.root / "cache/kernel6/rootfs.sqfs.kpkg").unlink(missing_ok=True)
        manifest["files"].pop("kernel6/pkg/usb-wifi.tar.gz")
        (self.root / "serve/ota4/manifest.json").write_text(json.dumps(manifest))
        res = self.run_it("do_kpkg_sync")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertFalse((self.root / "wpa_calls").exists())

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
        (self.root / "cache/kernel6/rootfs.sqfs").write_bytes(b"another")
        res = self.run_it("do_kpkg_sync")
        self.assertEqual(res.returncode, 1)
        self.assertIn("not the one of a release on an update source", res.stdout)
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
        m = json.loads((self.root / "serve/ota4/manifest.json").read_text())
        del m["files"]["kernel6/pkg/usb-wifi.tar.gz"]
        (self.root / "serve/ota4/manifest.json").write_text(json.dumps(m, indent=2))
        self.assertEqual(self.run_it("do_kpkg_sync").returncode, 0)
        self.assertFalse(self.pkg("usb-wifi", NEW_BUILD).exists())
        self.assertFalse(self.downloads.exists())

    def asked(self) -> list[str]:
        f = self.root / "asked"
        return [line.split()[0] for line in f.read_text().splitlines()] if f.exists() else []

    def test_the_release_is_found_on_the_other_channels_branch(self):
        # beta channel, the Hub runs the full release (stable branch only), the beta branch holds
        # an older pre-release: the package comes from the stable branch
        self.serve(BUILD, version="4.1.0")
        self.serve(NEW_BUILD, source="ota-beta", version="4.0.9")
        res = self.run_it("do_kpkg_install", "usb-wifi", UPDATE_CHANNEL="beta", SOURCE="ota-beta", LOCAL_VER="4.1.0")
        self.assertEqual(res.returncode, 0, res.stdout)
        self.assertTrue((self.pkg("usb-wifi") / "PACKAGE").exists())
        self.assertIn("/ota4/kernel6/pkg/usb-wifi.tar.gz", self.downloads.read_text())

    def test_update_required_only_for_a_newer_release(self):
        # a local build, or an older release on the source: an update would change nothing
        for version in ("4.0.0", "3.9.0"):
            self.serve(NEW_BUILD, version=version)
            res = self.run_it("do_kpkg_install", "usb-wifi")
            self.assertEqual(res.returncode, 1, res.stdout)
            self.assertNotIn("update_required", res.stdout)
            self.assertIn("No update source holds the release of the system this Hub runs", res.stdout)
        # a newer pre-release is not what a Hub on the stable channel updates to
        self.serve(NEW_BUILD, version="4.0.0")
        self.serve(NEW_BUILD, source="ota-beta", version="4.2.0")
        self.assertEqual(self.run_it("do_kpkg_install", "usb-wifi").returncode, 1)
        self.assertEqual(self.run_it("do_kpkg_install", "usb-wifi", UPDATE_CHANNEL="beta", SOURCE="ota-beta").returncode, 4)
        # the crossing: a v4 Hub's update is the newer release on the time64 branch
        self.serve(NEW_BUILD, platform="v4-time64", source="ota4-time64", version="4.2.0")
        self.assertEqual(self.run_it("do_kpkg_install", "usb-wifi").returncode, 4)

    def test_the_token_goes_to_its_source_only(self):
        self.serve(NEW_BUILD, source="private", version="4.0.0")
        self.run_it("do_kpkg_install", "usb-wifi", SOURCE="private", TOKEN_ARG="secret")
        lines = (self.root / "asked").read_text().splitlines()
        self.assertEqual(lines[0], "private secret")
        self.assertGreater(len(lines), 1)
        self.assertTrue(all(line.endswith(" -") for line in lines[1:]), lines)

    def test_free_ram_counts_not_only_tmp(self):
        (self.root / "proc/meminfo").write_text("MemTotal: 60000 kB\nMemFree: 900 kB\nMemAvailable: 1000 kB\n")
        res = self.run_it("do_kpkg_install", "usb-wifi")
        self.assertEqual(res.returncode, 1)
        self.assertIn("Not enough free RAM", res.stdout)

    def test_a_killed_runs_download_is_removed(self):
        left = self.root / "tmp/kpkg.4711"
        left.mkdir()
        (left / "kpkg-usb-wifi.tar.gz").write_text("x")
        self.assertEqual(self.run_it("do_kpkg_install", "usb-wifi").returncode, 0)
        self.assertFalse(left.exists())

    def test_no_error_text_without_ethernet_conf(self):
        res = self.run_it("kpkg_wanted")
        self.assertEqual((res.stdout, res.stderr), ("", ""))

    def test_sync_after_a_crossing_by_an_update_that_knew_no_packages(self):
        # 4.0.0 on v4 staged the root of the time64 release: not on this platform's branch
        (self.root / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
        (self.root / "usr/lib/kernel6/kpkg.build").unlink()   # 4.0.0: every driver in the image
        self.serve(BUILD, version="4.0.0", root=b"old")
        (self.root / "cache/kernel6/rootfs.sqfs").write_bytes(b"T" * 5000)
        self.serve(NEW_BUILD, platform="v4-time64", source="ota4-time64", version="4.1.0", root=b"T" * 5000)
        res = self.run_it("do_kpkg_sync")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn("platform=v4-time64", (self.pkg("usb-storage", NEW_BUILD) / "PACKAGE").read_text())

    def test_sync_after_a_beta_hub_took_the_stable_release(self):
        (self.root / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
        self.serve(BUILD, source="ota-beta", version="4.0.9", root=b"old")
        (self.root / "cache/kernel6/rootfs.sqfs").write_bytes(b"R" * 4096)
        self.serve(NEW_BUILD, version="4.1.0")
        res = self.run_it("do_kpkg_sync", UPDATE_CHANNEL="beta", SOURCE="ota-beta")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertTrue((self.pkg("usb-storage", NEW_BUILD) / "PACKAGE").exists())

    def test_sync_needs_room(self):
        (self.root / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
        self.stage_root()
        res = self.run_it("do_kpkg_sync", CACHE_FREE="100")
        self.assertEqual(res.returncode, 1)
        self.assertIn("KB needed on flash", res.stdout)
        self.assertFalse(self.pkg("usb-storage", NEW_BUILD).exists())

    def test_sync_goes_on_without_a_package_nothing_uses(self):
        self.installed("usb-wifi")
        self.stage_root()
        (self.root / "serve/ota4/usb-wifi.tar.gz").unlink()
        res = self.run_it("do_kpkg_sync")
        self.assertEqual(res.returncode, 0, res.stdout)
        self.assertIn("[!] The new system comes without the usb-wifi package", res.stdout)
        self.assertNotIn("[-]", res.stdout)
        # with the adapter switch on it is needed
        (self.root / "data/harmony/ethernet.conf").write_text("USB_WIFI_ADAPTER=1\n")
        (self.root / "cache/kernel6/rootfs.sqfs.kpkg").unlink()
        self.assertEqual(self.run_it("do_kpkg_sync").returncode, 1)


class WholeScript(unittest.TestCase):
    """update.sh itself from its first line, so with its own choice of the source: what 4.0.0 (no
    packages) leaves when it applied the crossing to v4-time64, and safe_reboot.sh then runs"""

    def setUp(self):
        self.k = KpkgCommands("test_status")
        self.k.setUp()
        self.addCleanup(self.k.tearDown)
        r = self.root = self.k.root
        for d in ("rom/etc/harmony", "data/harmony/bin", "cache/bin"):
            (r / d).mkdir(parents=True)
        (r / "rom/etc/harmony/platform").write_text("v4\n")
        (r / "data/harmony/VERSION").write_text("4.1.0\n")   # 4.0.0 recorded the new version
        (r / "usr/lib/kernel6/kpkg.build").unlink()
        (r / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
        (r / "cache/kernel6/rootfs.sqfs").write_bytes(b"T" * 5000)
        self.k.serve(BUILD, version="4.0.0", root=b"old")
        self.k.serve(NEW_BUILD, platform="v4-time64", source="ota4-time64", version="4.1.0", root=b"T" * 5000)
        bb = r / "cache/bin/busybox"
        # wget: the branch folders of raw.githubusercontent.com are those of serve/
        bb.write_text(f"""#!/bin/sh
c=$1; shift
[ "$c" = tar ] && exec tar "$@"
[ "$c" = wget ] || exit 1
for u; do [ "$p" = -O ] && o=$u; p=$u; done
echo "$u" >> '{r}/urls'
u="${{u%%\\?*}}"; u="${{u#https://raw.githubusercontent.com/Harmony-NG/harmony-ng/}}"
case "$u" in */manifest.json.sig) echo sig > "$o"; exit 0 ;; esac
exec cp "{r}/serve/${{u%%/*}}/${{u##*/}}" "$o" 2>/dev/null
""")
        bb.chmod(0o755)
        hu = r / "data/harmony/bin/hub_util"
        hu.write_text("""#!/bin/sh
[ "$1" = ota-verify ] || exit 1
m=$2; shift 3
for f; do
  [ "$(awk -v k="\\"${f%%=*}\\"" 'index($0, k) { x = 1 } x && /"sha256"/ { gsub(/.*: "|".*/, ""); print; exit }' "$m")" = \\
    "$(sha256sum "${f#*=}" | cut -d' ' -f1)" ] || exit 1
done
sed -n 's/.*"version": "\\([^"]*\\)".*/\\1/p' "$m"
""")
        hu.chmod(0o755)
        text = re.sub(r"(?<![\w/.])/(proc|cache|tmp|data|rom|etc|usr/lib/kernel6)/", lambda m: f"{r}{m.group(0)}",
                      SCRIPT.read_text())
        (r / "update.sh").write_text(text)

    def run_it(self, *args: str) -> subprocess.CompletedProcess:
        env = dict(os.environ, PATH=f"{self.root}/stub:/usr/bin:/bin")
        return subprocess.run(["sh", str(self.root / "update.sh"), *args], env=env, capture_output=True, text=True, timeout=60)

    def test_sync_after_4_0_0_crossed(self):
        res = self.run_it("kpkg-sync")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn(f"build={NEW_BUILD}", (self.k.pkg("usb-storage", NEW_BUILD) / "PACKAGE").read_text())
        self.assertIn("/ota4-time64/kernel6/pkg/usb-storage.tar.gz", (self.root / "urls").read_text())

    def test_sync_fails_when_the_release_is_gone(self):
        (self.root / "serve/ota4-time64/manifest.json").unlink()
        res = self.run_it("kpkg-sync")
        self.assertEqual(res.returncode, 1)
        self.assertIn("[-] The staged root file system is not the one of a release", res.stdout)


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
        block = self.sandbox(block).replace("/dev/kmsg", f"'{self.root}/kmsg'")
        if update_sh is not None:
            (self.root / "usr/lib/kernel6/update.sh").write_text(update_sh)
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
                  f"F='{self.root}/cache/kernel6'\nK='{self.root}/usr/lib/kernel6'\nT=\"$K/bin\"\n{block}\nwait\n")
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

    def test_rescue_uses_the_root_images_own_script_and_tool(self):
        # the flash's update.sh is from the day the data moved to the stick (4.0.0: no packages)
        old = self.root / "data/harmony/update.sh"
        old.write_text(f"#!/bin/sh\necho old >> '{self.root}/old_ran'\nexit 1\n")
        old.chmod(0o755)
        log = self.root / "update_calls"
        self.rescue(BUILD, f"#!/bin/sh\necho \"$HARMONY_HUB_UTIL $*\" > '{log}'\nexit 1\n")
        self.assertEqual(log.read_text().strip(), f"{self.root}/usr/lib/kernel6/bin/hub_util kpkg-install usb-storage")
        self.assertFalse((self.root / "old_ran").exists())
        build = (REPO_DIR / "build/build_rootfs6.sh").read_text()
        self.assertIn('"$REPO_ROOT/payload/scripts/update.sh" > usr/lib/kernel6/update.sh', build)
        self.assertIn('HUB_UTIL="${HARMONY_HUB_UTIL:-/data/harmony/bin/hub_util}"', SCRIPT.read_text())

    def test_rescue_does_not_restart_without_the_package_on_flash(self):
        self.assertFalse(self.rescue(BUILD, "#!/bin/sh\nexit 0\n").exists())

    def adapter(self, installed: bool) -> subprocess.CompletedProcess:
        block = self.sandbox(rc_block("    rm -f /tmp/harmony_usb_wifi_pkg_missing\n", '    if [ -n "$WIFI_DRV" ] && modprobe'))
        return self.run_sh(f"up() {{ :; }}\nkpkg_ok() {{ [ \"$1\" = usb-wifi ] && {'true' if installed else 'false'}; }}\n"
                           f"KPKG_BG=\nWIFI_DRV=rtw88_8822bu\n{block}\n"
                           '[ -z "$KPKG_BG" ] || echo "install $KPKG_BG"\necho "drv=$WIFI_DRV"\n')

    def test_adapter_without_its_package(self):
        # noted for the web UI, installed in the background, and the built-in radio for this boot
        note = self.root / "tmp/harmony_usb_wifi_pkg_missing"
        res = self.adapter(False)
        self.assertEqual(res.stdout.split("\n")[:2], ["install usb-wifi", "drv="], res.stderr)
        self.assertEqual(note.read_text().strip(), "rtw88_8822bu")
        res = self.adapter(True)
        self.assertEqual(res.stdout, "drv=rtw88_8822bu\n")
        self.assertFalse(note.exists())

    def test_rescue_stays_when_the_fetch_fails(self):
        trigger = self.rescue(BUILD, "#!/bin/sh\n# kpkg-install\nexit 1\n")
        self.assertFalse(trigger.exists())

    def test_rescue_updates_when_the_package_comes_with_a_newer_system(self):
        log = self.root / "update_calls"
        trigger = self.rescue(BUILD, f"#!/bin/sh\n# kpkg-install\necho \"$*\" >> '{log}'\n"
                                     "[ \"$1\" = kpkg-install ] && exit 4\nexit 0\n")
        self.assertEqual(log.read_text().split("\n")[:2], ["kpkg-install usb-storage", "apply"])
        self.assertFalse(trigger.exists(), "the update restarts the Hub itself")

    def test_rescue_says_when_the_newer_system_was_not_installed(self):
        kmsg = self.root / "kmsg"
        for rc, want in ((0, "with a newer system: updating"), (1, "was not installed")):
            with self.subTest(rc=rc):
                self.rescue(BUILD, f"#!/bin/sh\n# kpkg-install\n[ \"$1\" = kpkg-install ] && exit 4\nexit {rc}\n")
                self.assertIn(want, kmsg.read_text(), "the last line")

    def test_own_build_id_only_hex(self):
        # the build names a folder below /cache/kernel6/pkg
        lines = re.search(r"^KPKG_BUILD=.*\n^case \"\$KPKG_BUILD\" in .*\n",
                          SCRIPT.read_text(), re.M).group(0)
        f = self.root / "usr/lib/kernel6/kpkg.build"
        for text, want in ((BUILD + "\r\n", BUILD), ("../../etc\n", ""), ("0123 xyz\n", ""), ("", "")):
            with self.subTest(text=text):
                f.write_text(text)
                res = self.run_sh(lines.replace("/usr/lib/kernel6/kpkg.build", str(f)) + 'echo "[$KPKG_BUILD]"\n')
                self.assertEqual(res.stdout, f"[{want}]\n")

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

    def test_background_install_of_two_in_turn(self):
        m = re.search(r"^kpkg_bg_install\(\) \{\n.*?^\}\n", RC.read_text(), re.S | re.M)
        (self.root / "data/harmony/update.sh").write_text(
            f"# kpkg-install\necho $2 >> '{self.root}/update_calls'\necho \"log $2\"\n[ $2 != usb-wifi ] || exit 4\n")
        (self.root / "proc").mkdir(exist_ok=True)
        (self.root / "proc/uptime").write_text("123.45 100.00\n")
        (self.root / "stub/ip").write_text("#!/bin/sh\necho 'default via 10.0.0.1 dev ath0'\n")
        (self.root / "stub/ip").chmod(0o755)
        res = self.run_sh(self.sandbox(m.group(0)) + "kpkg_bg_install usb-wifi usb-bluetooth\nwait\n")
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual((self.root / "update_calls").read_text(), "usb-wifi\nusb-bluetooth\n")
        self.assertEqual((self.root / "tmp/kernel_pkg.rc").read_text().strip(), "4", "the failed one's code")
        self.assertEqual((self.root / "tmp/kernel_pkg.log").read_text(), "log usb-wifi\n", "and its log")

    def usb_port(self, adapters: str | None, installed: bool = True, off: bool = False) -> tuple[str, str]:
        """rc.sh's USB Bluetooth part, then its USB device side with the real usb_gadget.sh: the port's
        role at the end, and what was printed"""
        role = self.root / "role"
        role.write_text("none\n")
        for f in ("harmony_bt_adapter", "harmony_usb_bt_pkg_missing", "harmony_usb_port_mode"):
            (self.root / "tmp" / f).unlink(missing_ok=True)
        (self.root / "data/harmony/config").mkdir(exist_ok=True)
        conf = self.root / "data/harmony/config/bt_adapters.json"
        conf.unlink(missing_ok=True)
        if adapters is not None:
            conf.write_text(adapters)
        flag = self.root / "data/harmony/bt_disabled.conf"
        flag.unlink(missing_ok=True)
        if off:
            flag.touch()
        gadget = (REPO_DIR / "build/kernel6/usb_gadget.sh").read_text()
        gadget = re.sub(r"^ROLE=.*$", f"ROLE={role}", gadget, flags=re.M)
        (self.root / "usr/lib/kernel6/usb_gadget.sh").write_text(self.sandbox(gadget))
        for cmd in ("ip", "ifconfig", "udhcpd", "kill", "sleep", "mount"):
            (self.root / "stub" / cmd).write_text("#!/bin/sh\nexit 0\n")
            (self.root / "stub" / cmd).chmod(0o755)
        (self.root / "stub/modprobe").write_text("#!/bin/sh\n[ $1 = btusb ]\n")
        (self.root / "stub/modprobe").chmod(0o755)
        block = self.sandbox(rc_block("BT_USB=0\n", 'up "USB drivers"') +
                             rc_block('if [ "$skin" = 115 ]; then\n    echo none', '[ $RESCUE = 1 ] && echo'))
        res = self.run_sh(f"up() {{ :; }}\nkpkg_ok() {{ {'true' if installed else 'false'}; }}\n"
                          'kpkg_bg_install() { echo "install $*"; }\n'
                          f"ROOTFS=1; RESCUE=0; USBDATA=0; WIFI_DRV=; KPKG_BG=usb-wifi; skin=97; R={role}; T=/nonexistent\n"
                          f"{block}")
        self.assertEqual(res.returncode, 0, res.stderr)
        return role.read_text().strip(), res.stdout

    def test_usb_bluetooth_keeps_the_port_in_host_mode(self):
        two = '{"adapters": [{"id": "default"}, {"id": "usb1", "label": "x"}]}'
        role, out = self.usb_port(two)
        self.assertEqual(role, "host")
        self.assertTrue((self.root / "tmp/harmony_bt_adapter").exists())
        self.assertIn("install usb-wifi\n", out)
        self.assertEqual(self.usb_port(None)[0], "gadget")
        self.assertEqual(self.usb_port('{"adapters": [{"id": "default"}]}')[0], "gadget")
        self.assertEqual(self.usb_port(two, off=True)[0], "gadget", "Bluetooth turned off")
        role, out = self.usb_port(two, installed=False)
        self.assertEqual(role, "gadget", "nothing to drive the adapter with yet")
        self.assertIn("install usb-wifi usb-bluetooth\n", out, "one job for both")
        self.assertTrue((self.root / "tmp/harmony_usb_bt_pkg_missing").exists())

    def test_rescue_for_another_cause_fetches_nothing(self):
        # the note of another build (a root file system written since)
        pkg = self.root / "cache/kernel6/pkg" / BUILD / "usb-storage"
        self.assertFalse(self.rescue(NEW_BUILD, self.FAKE_UPDATE.replace("@PKG@", str(pkg))).exists())
        self.assertFalse(pkg.exists())


class InitCache(unittest.TestCase):
    def test_flash_cache_is_bound_for_the_sticks_driver(self):
        """build/kernel6/init.c usb_storage(), compiled alone with stand-ins: usb_storage.sh boot runs
        chrooted in /rom and finds the usb-storage package in /cache/kernel6/pkg, so /cache must be
        bound there before it starts"""
        text = (REPO_DIR / "build/kernel6/init.c").read_text()
        m = re.search(r"^static int usb_storage\(void\) \{\n.*?^\}\n", text, re.S | re.M)
        self.assertTrue(m)
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            (t / "flag").write_text("1234-abcd\n")
            (t / "t.c").write_text(f"""
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/mount.h>
#include <sys/wait.h>
#define USB_FLAG "{t}/flag"
static int f_mount(const char *a, const char *b, int f) {{ if (f & MS_BIND) printf("bind %s %s\\n", a, b); return 0; }}
static int f_wait(int *st) {{ puts("run"); *st = 0; return 1; }}
static void msg(const char *a, const char *b, int e) {{ (void)a; (void)b; (void)e; }}
#define move_mount f_move
static void move_mount(const char *a, const char *b) {{ printf("move %s %s\\n", a, b); }}
#define mount(a, b, c, f, d) f_mount(a, b, f)
#define umount2(a, f) printf("unbind %s\\n", a)
#define fork() 1234
#define waitpid(p, st, f) f_wait(st)
{m.group(0)}
int main(void) {{ return usb_storage() == 0 ? 0 : 1; }}
""")
            cc = subprocess.run(["gcc", "-o", str(t / "t"), str(t / "t.c")], capture_output=True, text=True, timeout=60)
            self.assertEqual(cc.returncode, 0, cc.stderr)
            res = subprocess.run([str(t / "t")], capture_output=True, text=True, timeout=10)
        self.assertEqual(res.returncode, 0)
        before, after = res.stdout.split("run\n")
        self.assertIn("bind /cache /rom/cache\n", before)
        self.assertIn("unbind /rom/cache\n", after, "unbound again, or the flash could not be unmounted")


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
                   "HARMONY_TEST_BT_ADAPTERS": str(t / "bt_adapters.json"),
                   "HARMONY_UPDATE_SH": str(t / "update.sh")}
            with HubHarness(port=PORT, env=env) as hub:
                st, r = hub.http_get("/api/kernel-packages")
                self.assertEqual(st, 200)
                self.assertEqual(r["build"], BUILD)
                self.assertEqual(r["packages"], [{"name": "usb-storage", "installed": False, "needed": False, "used": False},
                                                 {"name": "usb-wifi", "installed": True, "needed": False, "used": False}])
                self.assertFalse(r["busy"])

                # the data on a stick without the package; an adapter rc.sh found without its package
                (t / "cache/kernel6/usb-storage").write_text("1234-abcd\n")
                (t / "harmony_usb_wifi_pkg_missing").write_text("rtw88_8822bu\n")
                import shutil
                shutil.rmtree(pkg / BUILD / "usb-wifi")
                # (before the first package there is no pkg folder at all)
                shutil.rmtree(pkg)
                st, r = hub.http_get("/api/kernel-packages")
                self.assertEqual(r["packages"], [
                    {"name": "usb-storage", "installed": False, "needed": True, "reason": "usb-data", "used": True},
                    {"name": "usb-wifi", "installed": False, "needed": True, "reason": "adapter", "used": False,
                     "driver": "rtw88_8822bu"}])

                # a USB Bluetooth adapter set up: its package is needed, then used
                (lib / "kpkg.index").write_text("usb-bluetooth kernel/d.ko\n")
                self.assertEqual(hub.http_get("/api/kernel-packages")[1]["packages"], [
                    {"name": "usb-bluetooth", "installed": False, "needed": False, "used": False}])
                (t / "bt_adapters.json").write_text('{"adapters": [{"id": "default"}, {"id": "usb1", "hci": "hci1"}]}')
                (t / "harmony_usb_bt_pkg_missing").write_text("btusb\n")
                import time
                time.sleep(1.1)  # the file is looked at once a second
                self.assertEqual(hub.http_get("/api/kernel-packages")[1]["packages"], [
                    {"name": "usb-bluetooth", "installed": False, "needed": True, "used": True, "reason": "bt-adapter"}])
                (pkg / BUILD / "usb-bluetooth").mkdir(parents=True)
                (pkg / BUILD / "usb-bluetooth" / "PACKAGE").write_text("name=usb-bluetooth\n")
                self.assertEqual(hub.http_get("/api/kernel-packages")[1]["packages"], [
                    {"name": "usb-bluetooth", "installed": True, "needed": False, "used": True, "restart_needed": True}])
                (lib / "kpkg.index").write_text("usb-storage kernel/a.ko\nusb-storage kernel/b.ko\nusb-wifi kernel/c.ko\n")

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
                self.assertEqual(r["packages"][1], {"name": "usb-wifi", "installed": True, "needed": False, "used": False,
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
                st, r = hub.http_get("/api/kernel-packages")
                self.assertTrue(r["packages"][1]["used"], "the adapter switch is on")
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
