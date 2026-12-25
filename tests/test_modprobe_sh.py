#!/usr/bin/env python3
"""build/kernel6/modprobe.sh: the Linux 6.18 Hub system's modprobe (and the kernel's on-demand
loader). A name resolves through modules.dep (dashes and underscores alike) or modules.alias, the
needs load first, and a name that is not there fails without loading anything. IPv6 loads only with
its opt-in marker, and then with addresses that do not carry the MAC. A module of a kernel module
package (kpkg.index) loads from that package when it is installed for the root file system's kernel
build (/cache/kernel6/pkg/<build>/<package>/modules/), and fails before anything loads when it is
not (docs/KERNEL_PACKAGES.md)."""

from __future__ import annotations

import os
import pathlib
import subprocess
import tempfile
import time
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "build" / "kernel6" / "modprobe.sh"

DEP = """kernel/net/wireless/cfg80211.ko:
kernel/net/mac80211/mac80211.ko: kernel/lib/crypto/libarc4.ko kernel/net/wireless/cfg80211.ko
kernel/lib/crypto/libarc4.ko:
kernel/drivers/bluetooth/hci_uart.ko: kernel/net/bluetooth/bluetooth.ko
kernel/net/bluetooth/bluetooth.ko:
kernel/drivers/net/wireless/rtw88/rtw88_8822bu.ko: kernel/drivers/net/wireless/rtw88/rtw88_usb.ko kernel/drivers/net/wireless/rtw88/rtw88_core.ko kernel/net/mac80211/mac80211.ko
kernel/drivers/net/wireless/rtw88/rtw88_usb.ko: kernel/drivers/net/wireless/rtw88/rtw88_core.ko
kernel/drivers/net/wireless/rtw88/rtw88_core.ko: kernel/net/mac80211/mac80211.ko
kernel/net/ipv6/ipv6.ko: kernel/lib/crypto/libsha1.ko
kernel/lib/crypto/libsha1.ko:
kernel/net/bridge/bridge.ko: kernel/net/802/stp.ko kernel/net/llc/llc.ko kernel/net/ipv6/ipv6.ko kernel/lib/crypto/libsha1.ko
kernel/net/802/stp.ko: kernel/net/llc/llc.ko
kernel/net/llc/llc.ko:
kernel/drivers/usb/storage/usb-storage.ko: kernel/drivers/scsi/scsi_mod.ko kernel/drivers/usb/core/usbcore.ko
kernel/drivers/scsi/scsi_mod.ko:
kernel/drivers/usb/core/usbcore.ko:
"""
# the usb-storage package holds usb-storage and scsi_mod; usbcore is the root file system's
INDEX = """usb-storage kernel/drivers/scsi/scsi_mod.ko
usb-storage kernel/drivers/usb/storage/usb-storage.ko
"""
BUILD = "0123456789abcdef"
ALIAS = """alias tty-ldisc-15 hci_uart
alias net-pf-31 bluetooth
alias net-pf-10 ipv6
alias usb:v0B95p772Bd*dc*dsc*dp*ic*isc*ip*in* asix
"""


class ModprobeScript(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        r = pathlib.Path(self.tmp.name)
        self.mods = r / "modules"
        self.mods.mkdir()
        (self.mods / "modules.dep").write_text(DEP)
        (self.mods / "modules.alias").write_text(ALIAS)
        for m in ("kernel/net/wireless/cfg80211.ko", "kernel/net/mac80211/mac80211.ko", "kernel/lib/crypto/libarc4.ko",
                  "kernel/drivers/bluetooth/hci_uart.ko", "kernel/net/bluetooth/bluetooth.ko",
                  "kernel/drivers/net/wireless/rtw88/rtw88_8822bu.ko", "kernel/drivers/net/wireless/rtw88/rtw88_usb.ko",
                  "kernel/drivers/net/wireless/rtw88/rtw88_core.ko", "kernel/drivers/usb/core/usbcore.ko",
                  "kernel/net/ipv6/ipv6.ko", "kernel/lib/crypto/libsha1.ko",
                  "kernel/net/bridge/bridge.ko", "kernel/net/802/stp.ko", "kernel/net/llc/llc.ko"):
            (self.mods / m).parent.mkdir(parents=True, exist_ok=True)
            (self.mods / m).write_bytes(b"")
        self.kpkg = r / "kpkg"
        self.kpkg.mkdir()
        (self.kpkg / "kpkg.build").write_text(BUILD + "\n")
        (self.kpkg / "kpkg.index").write_text(INDEX)
        self.pkgs = r / "pkg"
        stub = r / "stub"
        stub.mkdir()
        self.log = r / "calls"
        self.paths = r / "paths"
        # the file's name (then its parameters if any), and the path it was loaded from
        (stub / "insmod").write_text(f"#!/bin/sh\necho \"$1\" >> '{self.paths}'\n"
                                     f"f=${{1##*/}}; shift\necho \"insmod $f${{*:+ $*}}\" >> '{self.log}'\n")
        (stub / "insmod").chmod(0o755)
        (stub / "rmmod").write_text(f"#!/bin/sh\necho rmmod \"$1\" >> '{self.log}'\n")
        (stub / "rmmod").chmod(0o755)
        # nothing loaded yet: an empty list in place of the host's /proc/modules
        self.loaded = loaded = r / "loaded"
        loaded.write_text("")
        # IPv6: the marker (not there until a test writes it), /sys/module and the sysctls with
        # the interfaces a Hub has when Wi-Fi is up
        self.flag = r / "ipv6-flag"
        self.sys = r / "sys-module"
        self.sys.mkdir()
        self.sysctl = r / "sysctl"
        for c in ("all", "default", "lo", "ath0"):
            d = self.sysctl / "conf" / c
            d.mkdir(parents=True)
            (d / "addr_gen_mode").write_text("0\n")
            (d / "disable_ipv6").write_text("1\n")
        self.env = dict(os.environ, PATH=f"{stub}:/usr/bin:/bin", MODPROBE_DIR=str(self.mods),
                        MODPROBE_LOADED=str(loaded), MODPROBE_IPV6_FLAG=str(self.flag),
                        MODPROBE_SYS=str(self.sys), MODPROBE_SYSCTL=str(self.sysctl),
                        MODPROBE_KPKG=str(self.kpkg), MODPROBE_PKGS=str(self.pkgs))

    def tearDown(self):
        self.tmp.cleanup()

    def run_mp(self, *args):
        return subprocess.run(["sh", str(SCRIPT), *args], env=self.env, capture_output=True, text=True,
                              timeout=30)

    def calls(self):
        return self.log.read_text().split("\n")[:-1] if self.log.exists() else []

    def test_name_with_needs_first(self):
        self.assertEqual(self.run_mp("mac80211").returncode, 0)
        self.assertEqual(self.calls(), ["insmod cfg80211.ko", "insmod libarc4.ko", "insmod mac80211.ko"])

    def test_alias(self):
        self.assertEqual(self.run_mp("tty-ldisc-15").returncode, 0)
        self.assertEqual(self.calls(), ["insmod bluetooth.ko", "insmod hci_uart.ko"])

    def test_dash_and_underscore_alike(self):
        self.assertEqual(self.run_mp("hci-uart").returncode, 0)
        self.assertIn("insmod hci_uart.ko", self.calls())

    def test_remove_takes_unused_needs_along(self):
        # what the loaded list says once the adapter's driver is gone: rtw88_usb and rtw88_core
        # unused, mac80211 still used (by ath9k)
        self.loaded.write_text("rtw88_8822bu 98304 0 - Live 0x0\nrtw88_usb 32768 0 - Live 0x0\n"
                               "rtw88_core 245760 0 - Live 0x0\nmac80211 524288 1 ath9k, Live 0x0\n")
        self.assertEqual(self.run_mp("-r", "rtw88_8822bu").returncode, 0)
        self.assertEqual(self.calls(), ["rmmod rtw88_8822bu", "rmmod rtw88_usb", "rmmod rtw88_core"])

    def test_missing_fails_fast(self):
        start = time.monotonic()
        res = self.run_mp("-q", "net-pf-99")
        self.assertEqual(res.returncode, 1)
        self.assertEqual(self.calls(), [])
        self.assertEqual(res.stderr, "")
        self.assertLess(time.monotonic() - start, 5)

    def sysctls(self, name):
        return {c: (self.sysctl / "conf" / c / name).read_text().strip()
                for c in ("all", "default", "lo", "ath0")}

    def test_ipv6_off_without_the_marker(self):
        # the kernel's request at each socket(AF_INET6), and a modprobe by name: nothing loads,
        # and it is refused before modules.dep is read (one that is not there does not matter)
        (self.mods / "modules.dep").rename(self.mods / "modules.dep.away")
        for name in ("net-pf-10", "net-pf-10-proto-0-type-1", "ipv6"):
            res = self.run_mp("-q", name)
            self.assertEqual(res.returncode, 1, name)
            self.assertEqual(res.stderr, "", name)
        self.assertEqual(self.calls(), [])
        (self.mods / "modules.dep.away").rename(self.mods / "modules.dep")
        res = self.run_mp("ipv6")
        self.assertEqual(res.returncode, 1)
        self.assertIn("ipv6 is off", res.stderr)

    def test_ipv6_with_the_marker_never_has_the_macs_address(self):
        self.flag.write_text("")
        self.assertEqual(self.run_mp("-q", "net-pf-10").returncode, 0)
        self.assertEqual(self.calls(), ["insmod libsha1.ko", "insmod ipv6.ko disable_ipv6=1"])
        self.assertEqual(set(self.sysctls("addr_gen_mode").values()), {"3"})
        self.assertEqual(set(self.sysctls("disable_ipv6").values()), {"0"})

    def test_ipv6_addresses_mode_set_before_ipv6_goes_on(self):
        # The final values alone do not show the order: with IPv6 turned on before addr_gen_mode
        # is 3, the interfaces get the MAC's address first and the end state is the same. The
        # trace (sh -x) shows the order of the writes: every addr_gen_mode before any
        # disable_ipv6, and both after the module is in with IPv6 off.
        self.flag.write_text("")
        res = subprocess.run(["sh", "-x", str(SCRIPT), "-q", "net-pf-10"], env=self.env, capture_output=True,
                             text=True, timeout=30)
        self.assertEqual(res.returncode, 0, res.stderr)
        # bash as sh quotes the [ of a test in its trace
        trace = res.stderr.replace("'", "").splitlines()
        load = [i for i, ln in enumerate(trace) if ln.startswith("+ insmod") and ln.endswith("ipv6.ko disable_ipv6=1")]
        self.assertEqual(len(load), 1, res.stderr)
        mode = [i for i, ln in enumerate(trace) if ln.startswith("+ echo 3")]
        on = [i for i, ln in enumerate(trace) if ln.startswith("+ echo 0")]
        # default, each interface (all, default, lo, ath0 under conf/), then all
        self.assertEqual((len(mode), len(on)), (6, 6), res.stderr)
        self.assertLess(load[0], min(mode))
        self.assertLess(max(mode), min(on))
        # the same order by the files the loop looked at
        mode_f = [i for i, ln in enumerate(trace) if ln.startswith("+ [ -f ") and ln.endswith("/addr_gen_mode ]")]
        on_f = [i for i, ln in enumerate(trace) if ln.startswith("+ [ -f ") and ln.endswith("/disable_ipv6 ]")]
        self.assertTrue(mode_f and on_f, res.stderr)
        self.assertLess(max(mode_f), min(on_f))

    def test_ipv6_loaded_already(self):
        # loaded (on a Pro 2400 possibly with disable=1 by bridge): nothing more to do
        self.flag.write_text("")
        (self.sys / "ipv6").mkdir()
        self.assertEqual(self.run_mp("-q", "net-pf-10").returncode, 0)
        self.assertEqual(self.calls(), [])

    def test_bridge_gets_ipv6_disabled_without_the_marker(self):
        # Hub Pro 2400: bridge.ko imports ipv6 symbols (CONFIG_BRIDGE_IGMP_SNOOPING)
        self.assertEqual(self.run_mp("bridge").returncode, 0)
        self.assertEqual(self.calls(), ["insmod libsha1.ko", "insmod ipv6.ko disable=1", "insmod llc.ko",
                                        "insmod stp.ko", "insmod bridge.ko"])
        self.assertEqual(set(self.sysctls("disable_ipv6").values()), {"1"})

    def test_bridge_brings_ipv6_up_with_the_marker(self):
        self.flag.write_text("")
        self.assertEqual(self.run_mp("bridge").returncode, 0)
        self.assertIn("insmod ipv6.ko disable_ipv6=1", self.calls())
        self.assertEqual(self.calls()[-1], "insmod bridge.ko")
        self.assertEqual(set(self.sysctls("addr_gen_mode").values()), {"3"})


    def install_package(self, build=BUILD):
        d = self.pkgs / build / "usb-storage"
        for m in ("kernel/drivers/scsi/scsi_mod.ko", "kernel/drivers/usb/storage/usb-storage.ko"):
            (d / "modules" / m).parent.mkdir(parents=True, exist_ok=True)
            (d / "modules" / m).write_bytes(b"")
        (d / "PACKAGE").write_text(f"name=usb-storage\nbuild={build}\n")
        return d

    def test_package_module_from_its_package(self):
        d = self.install_package()
        self.assertEqual(self.run_mp("usb-storage").returncode, 0)
        self.assertEqual(self.calls(), ["insmod usbcore.ko", "insmod scsi_mod.ko", "insmod usb-storage.ko"])
        self.assertEqual(self.paths.read_text().split(),
                         [str(self.mods / "kernel/drivers/usb/core/usbcore.ko"),
                          str(d / "modules/kernel/drivers/scsi/scsi_mod.ko"),
                          str(d / "modules/kernel/drivers/usb/storage/usb-storage.ko")])

    def test_package_not_installed_loads_nothing(self):
        res = self.run_mp("usb-storage")
        self.assertEqual(res.returncode, 1)
        self.assertEqual(self.calls(), [], "usbcore must not load when the module itself cannot")
        self.assertIn("usb-storage package", res.stderr)

    def test_package_of_another_build_is_not_used(self):
        # left by an update for the root file system it staged: never loaded into this kernel
        self.install_package(build="fedcba9876543210")
        self.assertEqual(self.run_mp("-q", "usb-storage").returncode, 1)
        self.assertEqual(self.calls(), [])

    def test_no_build_no_packages(self):
        # the fallback boot (no root file system: no kpkg.build) loads only its own modules
        self.install_package()
        (self.kpkg / "kpkg.build").unlink()
        self.assertEqual(self.run_mp("-q", "usb-storage").returncode, 1)
        self.assertEqual(self.calls(), [])
        self.assertEqual(self.run_mp("mac80211").returncode, 0)


if __name__ == "__main__":
    unittest.main()
