#!/usr/bin/env python3
"""payload/scripts/start_usb_eth.sh on the Linux 6.18 Hub system (build/kernel6).

There the USB controller is a ChipIdea one whose role is set in sysfs, the adapter drivers come
from the kernel's own modules (modprobe), the stock-kernel steps (ath_udc, register_ehci) are
skipped, and a USB adapter that got eth0 or eth1 is renamed eth2 or eth3, because
network_manager.sh keeps eth0 and eth1 for the onboard ports. The script runs in a sandbox as
in test_start_usb_eth_once.py.
"""

from __future__ import annotations

import os
import pathlib
import re
import subprocess
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "start_usb_eth.sh"


class StartUsbEthKernel6(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        r = self.root = pathlib.Path(self.tmp.name)
        self.role = r / "sys/bus/platform/devices/1b000000.usb/ci_hdrc.0/role"
        self.role.parent.mkdir(parents=True)
        self.role.write_text("gadget\n")
        usbdev = r / "sys/bus/usb/devices/1-1"
        usbdev.mkdir(parents=True)
        (usbdev / "idVendor").write_text("0bda\n")
        (usbdev / "idProduct").write_text("8152\n")
        (usbdev / "speed").write_text("480\n")
        nicdev = r / "sys/devices/platform/ahb/1b000000.usb/usb1/1-1/1-1:1.0"
        nicdev.mkdir(parents=True)
        (nicdev / "bInterfaceClass").write_text("ff\n")
        net = r / "sys/class/net/eth0"
        net.mkdir(parents=True)
        # relative, as the kernel writes it
        (net / "device").symlink_to(os.path.relpath(nicdev, net))
        for d in ("tmp", "data/harmony/bin", "stub"):
            (r / d).mkdir(parents=True, exist_ok=True)
        text = re.sub(r"(?<![\w/.-])/(sys|tmp|lib|data|cache|usr)/", lambda m: f"{r}{m.group(0)}", SCRIPT.read_text())
        self.script = r / "start_usb_eth.sh"
        self.script.write_text(text)
        self.log = r / "calls"
        for cmd in ("insmod", "rmmod", "killall", "umount", "sleep", "modprobe", "ip"):
            f = r / "stub" / cmd
            f.write_text(f"#!/bin/sh\necho {cmd} \"$@\" >> '{self.log}'\nexit 0\n")
            f.chmod(0o755)
        reg = r / "data/harmony/bin/register_ehci"
        reg.write_text(f"#!/bin/sh\necho register_ehci >> '{self.log}'\n")
        reg.chmod(0o755)
        self.env = dict(os.environ, PATH=f"{r}/stub:/usr/bin:/bin")

    def tearDown(self):
        self.tmp.cleanup()

    def test_host_role_modprobe_and_rename(self):
        subprocess.run(["sh", str(self.script)], env=self.env, capture_output=True, text=True, timeout=120)
        calls = self.log.read_text().splitlines()
        self.assertEqual(self.role.read_text().strip(), "host")
        self.assertIn("modprobe r8152", calls)
        self.assertIn("ip link set eth0 name eth2", calls)
        self.assertNotIn("register_ehci", calls)
        self.assertFalse(any(c.startswith("insmod") for c in calls), calls)
        self.assertEqual((self.root / "tmp/harmony_usb_port_mode").read_text().strip(), "host")

    def test_adapter_behind_a_usb_hub_next_to_a_stick(self):
        # 1-1 is a USB 2.0 hub (class 09); the stick (1-1.1, storage only) comes first, the adapter is 1-1.2
        devs = self.root / "sys/bus/usb/devices"
        for name, vid, pid, cls, ifcls in (("1-1", "05e3", "0608", "09", "09"),
                                           ("1-1.1", "0781", "5567", "00", "08"),
                                           ("1-1.2", "0b95", "1790", "00", "ff")):
            d = devs / name
            d.mkdir(parents=True, exist_ok=True)
            (d / "idVendor").write_text(vid + "\n")
            (d / "idProduct").write_text(pid + "\n")
            (d / "speed").write_text("480\n")
            (d / "bDeviceClass").write_text(cls + "\n")
            (d / f"{name}:1.0").mkdir(exist_ok=True)
            (d / f"{name}:1.0" / "bInterfaceClass").write_text(ifcls + "\n")
        subprocess.run(["sh", str(self.script)], env=self.env, capture_output=True, text=True, timeout=120)
        calls = self.log.read_text().splitlines()
        self.assertIn("modprobe ax88179_178a", calls)
        self.assertNotIn("modprobe cdc_ether", calls)


    def test_usb_wifi_adapter_is_not_an_ethernet_adapter(self):
        # the TP-Link 802.11ac adapter (rtw88_8822bu) behind a USB hub: no Ethernet driver for it
        devs = self.root / "sys/bus/usb/devices"
        (devs / "1-1").rename(devs / "old-1-1")
        for name, vid, pid, cls, ifcls in (("1-1", "214b", "7260", "09", "09"),
                                           ("1-1.4", "2357", "0138", "00", "ff")):
            d = devs / name
            d.mkdir(parents=True, exist_ok=True)
            (d / "idVendor").write_text(vid + "\n")
            (d / "idProduct").write_text(pid + "\n")
            (d / "speed").write_text("480\n")
            (d / "bDeviceClass").write_text(cls + "\n")
            (d / f"{name}:1.0").mkdir(exist_ok=True)
            (d / f"{name}:1.0" / "bInterfaceClass").write_text(ifcls + "\n")
        rel = subprocess.run(["uname", "-r"], capture_output=True, text=True).stdout.strip()
        mods = self.root / "lib/modules" / rel
        mods.mkdir(parents=True)
        (mods / "modules.alias").write_text(
            "alias usb:v2357p0138d*dc*dsc*dp*icFFiscFFipFFin* rtw88_8822bu\n"
            "alias usb:v0B95p1790d*dc*dsc*dp*ic*isc*ip*in* ax88179_178a\n")
        res = subprocess.run(["sh", str(self.script)], env=self.env, capture_output=True, text=True, timeout=120)
        calls = self.log.read_text().splitlines() if self.log.exists() else []
        self.assertNotIn("Detected USB device 2357:0138", res.stdout)
        self.assertFalse([c for c in calls if c.startswith("modprobe") and "ci_hdrc" not in c], calls)


    def test_usb_ethernet_detected_when_usb_wifi_present(self):
        # USB hub 1-1 with both USB Wi-Fi (1-1.1, active as ath0) and USB Ethernet (1-1.2)
        devs = self.root / "sys/bus/usb/devices"
        (devs / "1-1").rename(devs / "old-1-1")
        for name, vid, pid, cls, ifcls, speed in (
            ("1-1", "214b", "7260", "09", "09", "480"),
            ("1-1.1", "2357", "0138", "00", "ff", "480"),
            ("1-1.2", "0bda", "8152", "00", "ff", "480"),
        ):
            d = devs / name
            d.mkdir(parents=True, exist_ok=True)
            (d / "idVendor").write_text(vid + "\n")
            (d / "idProduct").write_text(pid + "\n")
            (d / "speed").write_text(speed + "\n")
            (d / "bDeviceClass").write_text(cls + "\n")
            (d / f"{name}:1.0").mkdir(exist_ok=True)
            (d / f"{name}:1.0" / "bInterfaceClass").write_text(ifcls + "\n")

        # ath0 is the USB Wi-Fi interface (renamed by rc.sh at boot)
        wifi_net = self.root / "sys/class/net/ath0"
        wifi_net.mkdir(parents=True, exist_ok=True)
        (wifi_net / "device").symlink_to(devs / "1-1.1" / "1-1.1:1.0")

        # eth0 is the USB Ethernet interface
        eth_net = self.root / "sys/class/net/eth0"
        if (eth_net / "device").is_symlink() or (eth_net / "device").exists():
            (eth_net / "device").unlink()
        (eth_net / "device").symlink_to(devs / "1-1.2" / "1-1.2:1.0")

        rel = subprocess.run(["uname", "-r"], capture_output=True, text=True).stdout.strip()
        mods = self.root / "lib/modules" / rel
        mods.mkdir(parents=True, exist_ok=True)
        (mods / "modules.alias").write_text(
            "alias usb:v2357p0138d*dc*dsc*dp*icFFiscFFipFFin* rtw88_8822bu\n"
            "alias usb:v0BDAp8152d*dc*dsc*dp*ic*isc*ip*in* r8152\n")

        res = subprocess.run(["sh", str(self.script)], env=self.env, capture_output=True, text=True, timeout=120)
        calls = self.log.read_text().splitlines() if self.log.exists() else []

        self.assertIn("Detected USB device 0bda:8152", res.stdout)
        self.assertIn("modprobe r8152", calls)
        self.assertNotIn("modprobe cdc_ether", calls)
        # 6.18 renames an interface that is up: taking it down would cut a link in use
        self.assertNotIn("ip link set eth0 down", calls)
        self.assertIn("ip link set eth0 name eth2", calls)

    def test_slow_usb_device_ignores_wifi_and_bluetooth(self):
        # A combo USB Wi-Fi / Bluetooth adapter exposes Bluetooth at 12 Mbps (speed 12, class e0)
        devs = self.root / "sys/bus/usb/devices"
        (devs / "1-1").rename(devs / "old-1-1")
        for name, vid, pid, cls, ifcls, speed in (
            ("1-1", "214b", "7260", "09", "09", "480"),
            ("1-1.1", "0bda", "b820", "e0", "e0", "12"),
            ("1-1.2", "0bda", "8152", "00", "ff", "480"),
        ):
            d = devs / name
            d.mkdir(parents=True, exist_ok=True)
            (d / "idVendor").write_text(vid + "\n")
            (d / "idProduct").write_text(pid + "\n")
            (d / "speed").write_text(speed + "\n")
            (d / "bDeviceClass").write_text(cls + "\n")
            (d / f"{name}:1.0").mkdir(exist_ok=True)
            (d / f"{name}:1.0" / "bInterfaceClass").write_text(ifcls + "\n")

        eth_net = self.root / "sys/class/net/eth0"
        if (eth_net / "device").is_symlink() or (eth_net / "device").exists():
            (eth_net / "device").unlink()
        (eth_net / "device").symlink_to(devs / "1-1.2" / "1-1.2:1.0")

        res = subprocess.run(["sh", str(self.script)], env=self.env, capture_output=True, text=True, timeout=120)
        calls = self.log.read_text().splitlines() if self.log.exists() else []

        self.assertNotIn("runs at full or low speed", res.stdout)
        self.assertIn("modprobe r8152", calls)


    def usb_device(self, name: str, vid: str, pid: str, ifcls: str = "ff", speed: str = "480",
                   modalias: str = "") -> pathlib.Path:
        devs = self.root / "sys/bus/usb/devices"
        if (devs / "1-1").exists() and not (devs / "old-1-1").exists():
            (devs / "1-1").rename(devs / "old-1-1")
        d = devs / name
        d.mkdir(parents=True, exist_ok=True)
        (d / "idVendor").write_text(vid + "\n")
        (d / "idProduct").write_text(pid + "\n")
        (d / "speed").write_text(speed + "\n")
        (d / "bDeviceClass").write_text("00\n")
        i = d / f"{name}:1.0"
        i.mkdir(exist_ok=True)
        (i / "bInterfaceClass").write_text(ifcls + "\n")
        if modalias:
            (i / "modalias").write_text(modalias + "\n")
        return d

    def aliases(self, text: str) -> None:
        rel = subprocess.run(["uname", "-r"], capture_output=True, text=True).stdout.strip()
        mods = self.root / "lib/modules" / rel
        mods.mkdir(parents=True, exist_ok=True)
        (mods / "modules.alias").write_text(text)

    def run_script(self) -> tuple[str, list[str]]:
        res = subprocess.run(["sh", str(self.script)], env=self.env, capture_output=True, text=True, timeout=120)
        return res.stdout, (self.log.read_text().splitlines() if self.log.exists() else [])

    def test_rtl8150_is_an_ethernet_adapter_not_wifi(self):
        # rtl8150 is a USB Ethernet driver: the Wi-Fi patterns of modules.alias must not take it
        self.usb_device("1-1", "0bda", "8150")
        self.aliases("alias usb:v0BDAp8150d*dc*dsc*dp*ic*isc*ip*in* rtl8150\n")
        out, calls = self.run_script()
        self.assertIn("Detected USB device 0bda:8150", out)
        self.assertIn("modprobe rtl8150", calls)

    def test_unknown_id_gets_its_driver_by_modalias_and_no_cdc(self):
        alias = "usb:v13B1p0041d0100dc00dsc00dp00icFFisc00ip00in00"
        d = self.usb_device("1-1", "13b1", "0041", modalias=alias)
        # the modprobe stub binds no driver: the generic CDC drivers are loaded
        out, calls = self.run_script()
        self.assertIn(f"modprobe {alias}", calls)
        self.assertIn("modprobe cdc_ether", calls)
        # a driver took the adapter after the modalias modprobe: no CDC next to it
        self.log.unlink()
        drv = self.root / "sys/bus/usb/drivers/r8152"
        drv.mkdir(parents=True)
        (d / "1-1:1.0" / "driver").symlink_to(os.path.relpath(drv, d / "1-1:1.0"))
        out, calls = self.run_script()
        self.assertIn(f"modprobe {alias}", calls)
        self.assertNotIn("modprobe cdc_ether", calls)
        self.assertIn("The adapter already has a driver", out)

    def test_storage_interface_of_the_adapter_is_not_its_driver(self):
        # the driver CD of an adapter: usb-storage on 1-1:1.1 is no network driver
        alias = "usb:v13B1p0041d0100dc00dsc00dp00icFFisc00ip00in00"
        d = self.usb_device("1-1", "13b1", "0041", modalias=alias)
        cd = d / "1-1:1.1"
        cd.mkdir()
        (cd / "bInterfaceClass").write_text("08\n")
        (cd / "modalias").write_text("usb:v13B1p0041d0100dc00dsc00dp00ic08isc06ip50in01\n")
        drv = self.root / "sys/bus/usb/drivers/usb-storage"
        drv.mkdir(parents=True)
        (cd / "driver").symlink_to(os.path.relpath(drv, cd))
        out, calls = self.run_script()
        self.assertNotIn("modprobe usb:v13B1p0041d0100dc00dsc00dp00ic08isc06ip50in01", calls)
        self.assertIn("modprobe cdc_ether", calls)
        self.assertNotIn("The adapter already has a driver", out)

    def test_each_usb_device_is_named_in_the_log(self):
        self.usb_device("1-1", "0b95", "772b")
        res = subprocess.run(["sh", str(self.script)], env=self.env, capture_output=True, text=True, timeout=120)
        self.assertIn("[USB_ETH] USB 1-1 0b95:772b", res.stderr)
        self.assertIn("taken as the network adapter", res.stderr)

    def test_onboard_eth0_is_not_renamed(self):
        dev = self.root / "sys/devices/platform/ahb/19000000.eth"
        dev.mkdir(parents=True)
        net = self.root / "sys/class/net/eth0"
        (net / "device").unlink()
        (net / "device").symlink_to(os.path.relpath(dev, net))
        _out, calls = self.run_script()
        self.assertFalse([c for c in calls if c.startswith("ip link set eth0")], calls)


if __name__ == "__main__":
    unittest.main()
