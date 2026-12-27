#!/usr/bin/env python3
"""payload/scripts/network_manager.sh on the host (functions only, nothing touches the network).

The script's /data, /etc and /tmp paths are moved into a temporary directory, its final
command dispatch is cut off, and the functions are called from a small driver with the
network commands replaced by shell functions. Checks:
- ETH_ENABLED and ETH_FALLBACK_WIFI from ethernet.conf are read (they were fixed at 1);
- with Ethernet turned off, the boot does not start Ethernet (no USB host mode switch);
- a DNS list with two servers becomes two nameserver lines; only blanks or commas leave
  resolv.conf alone, and a "*" is not expanded to file names;
- wpa_supplicant is (re)started with /etc/wpa_supplicant.conf, the file every writer updates,
  also when the older wpa_supplicant.ath0.conf copy exists;
- a boot with no Ethernet link, no Wi-Fi link and no Wi-Fi network stored starts no access
  point: a recovery_ap.sh left by an older release is not run, and the scripts no longer
  name it;
- USB port mode (Wi-Fi setup over USB): with Ethernet on, a boot keeps the port a USB device
  and starts no Ethernet over USB only when usbhid connected to hub_usbwifi a second time (a
  computer set the device up), also when that happens during the wait; interrupts in /proc/udc
  alone only make the boot wait USB_PC_WAIT_IRQ seconds, then it switches to host mode (a stray
  interrupt from an adapter never costs Ethernet); with neither, it waits USB_PC_WAIT seconds at
  most; without /proc/udc it does not wait; USB_WIFI_SETUP=0 skips the wait and keeps host mode;
  the mode is written to /tmp/harmony_usb_port_mode (device when kept, also with Ethernet off);
  the onboard Ethernet of the Pro never looks at the USB port;
- Wi-Fi watchdog: reconnect after 30 s, reassociate after 60 s and a new wpa_supplicant after 100 s
  without Wi-Fi, the first two not while a connection is in progress;
- link monitor (issue #863): one poll without carrier neither moves the address to Wi-Fi nor
  reaches the link pipe, two in a row do; with ETH_FALLBACK_WIFI=0 or no Wi-Fi network stored,
  the address stays on Ethernet; moving to Wi-Fi in DHCP mode stops only the Wi-Fi DHCP client;
- Ethernet in DHCP mode: one DHCP client while no server answers; a cable plugged in later gets a
  lease of its own, and Wi-Fi goes on until it has one;
- trial of a fixed address (FixedAddressTrial): on a simulated network, a wrong address goes back
  to the previous settings by itself, on Ethernet and on Wi-Fi, and one the network answers from
  is kept; two power cuts, at any two steps, always leave whole settings;
- a fixed address of before stays out of use with DHCP;
- Wi-Fi monitor: a fixed address without a gateway stays (no DHCP client is started for it); when
  the gateway stops answering, a new DHCP client only starts once a DHCP server answers.
"""

from __future__ import annotations

import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS = REPO_DIR / "payload" / "scripts"


class ScriptCase(unittest.TestCase):
    """The two scripts moved into a temporary root, their functions called by run_sh."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        for d in ("tmp", "etc", "data/harmony", "run"):
            (self.root / d).mkdir(parents=True)
        text = (SCRIPTS / "network_manager.sh").read_text()
        text = text.replace("/tmp/", f"{self.root}/tmp/")
        text = text.replace("/data/harmony", f"{self.root}/data/harmony")
        text = text.replace("/etc/", f"{self.root}/etc/")
        text = text.replace("/var/run/", f"{self.root}/run/")
        text = text.replace("/proc/udc", f"{self.root}/proc_udc")
        text = text.replace("/sys/class/net", f"{self.root}/sys/class/net")
        # functions only: drop the command dispatch at the end
        text = text[: text.rindex('case "$1" in')]
        self.lib = self.root / "nm_lib.sh"
        self.lib.write_text(text)
        mon = (SCRIPTS / "network_monitor.sh").read_text()
        mon = mon.replace("/tmp/", f"{self.root}/tmp/").replace("/sys/class/net", f"{self.root}/sys/class/net")
        mon = mon.replace("/var/run/", f"{self.root}/run/")
        (self.root / "network_monitor.sh").write_text(mon)
        self.conf = self.root / "data" / "harmony" / "ethernet.conf"

    def tearDown(self):
        self.tmp.cleanup()

    def run_sh(self, body: str) -> str:
        script = f". '{self.lib}'\n{body}\n"
        res = subprocess.run(["sh", "-c", script], capture_output=True, text=True, timeout=30, cwd=self.root)
        self.assertEqual(res.returncode, 0, res.stderr)
        return res.stdout

    def netlog(self) -> str:
        log = self.root / "tmp" / "harmony-network.log"
        return log.read_text() if log.exists() else ""


class NetworkManagerScript(ScriptCase):
    def test_eth_flags_read_from_conf(self):
        self.conf.write_text('ETH_ENABLED=0\nETH_FALLBACK_WIFI=0\nETH_MODE="dhcp"\n')
        out = self.run_sh('load_config; echo "E=$ETH_ENABLED F=$ETH_FALLBACK_WIFI"')
        self.assertIn("E=0 F=0", out)
        self.conf.write_text('ETH_MODE="dhcp"\n')
        out = self.run_sh('load_config; echo "E=$ETH_ENABLED F=$ETH_FALLBACK_WIFI"')
        self.assertIn("E=1 F=1", out, "missing keys keep the default 1")

    def test_boot_skips_ethernet_when_disabled(self):
        stubs = (
            "start_eth() { echo START_ETH; return 1; }\n"
            "ensure_wifi() { return 0; }\nstart_monitor() { :; }\n"
            "killall() { :; }\nis_onboard_eth() { return 1; }\n"
        )
        self.conf.write_text('ETH_ENABLED=0\nETH_MODE="dhcp"\n')
        self.assertNotIn("START_ETH", self.run_sh(stubs + "do_boot"))
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        self.assertIn("START_ETH", self.run_sh(stubs + "do_boot"))

    def test_dns_list_one_line_per_server(self):
        self.conf.write_text('ETH_MODE="static"\nETH_DNS="192.168.1.1, 9.9.9.9"\n')
        self.run_sh("load_config; write_resolv_conf")
        resolv = (self.root / "etc" / "resolv.conf").read_text()
        self.assertEqual(resolv, "nameserver 192.168.1.1\nnameserver 9.9.9.9\n")

    def test_dns_blank_keeps_resolv_conf(self):
        resolv = self.root / "etc" / "resolv.conf"
        resolv.write_text("nameserver 192.168.1.1\n")
        self.conf.write_text('ETH_MODE="static"\nETH_DNS=" , "\n')
        self.run_sh("load_config; write_resolv_conf")
        self.assertEqual(resolv.read_text(), "nameserver 192.168.1.1\n", "only blanks and commas: no empty nameserver line")

    def test_dns_wildcard_not_expanded(self):
        self.conf.write_text('ETH_MODE="static"\nETH_DNS="*"\n')
        self.run_sh("load_config; write_resolv_conf")
        self.assertEqual((self.root / "etc" / "resolv.conf").read_text(), "nameserver *\n", "a * stays a *, not the file names")

    def test_wpa_conf_is_the_main_file(self):
        (self.root / "etc" / "wpa_supplicant.conf").write_text("network={\n}\n")
        (self.root / "etc" / "wpa_supplicant.ath0.conf").write_text("network={\n}\n")
        out = self.run_sh('echo "W=$WPA_CONF"')
        self.assertIn(f"W={self.root}/etc/wpa_supplicant.conf\n", out)
        (self.root / "etc" / "wpa_supplicant.conf").unlink()
        out = self.run_sh('echo "W=$WPA_CONF"')
        self.assertIn(f"W={self.root}/etc/wpa_supplicant.ath0.conf\n", out)


    def test_boot_without_link_starts_no_access_point(self):
        marker = self.root / "ap_started"
        # what an older release left on the Hub
        for d in ("data/harmony", "data/harmony/scripts", "data/harmony/bin"):
            old = self.root / d / "recovery_ap.sh"
            old.parent.mkdir(parents=True, exist_ok=True)
            old.write_text(f"#!/bin/sh\necho \"$*\" >> '{marker}'\n")
            old.chmod(0o755)
        stubs = (
            "start_eth() { return 1; }\nensure_wifi() { return 1; }\nstart_monitor() { echo MONITOR; }\n"
            "killall() { :; }\nis_onboard_eth() { return 1; }\nfind_eth_interface() { return 1; }\n"
        )
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        out = self.run_sh(stubs + "do_boot")
        self.assertIn("MONITOR", out, "the link monitor (Wi-Fi retries, Ethernet) still starts")
        self.assertFalse(marker.exists(), "an access point script was run")
        self.assertFalse((self.root / "run" / "hub-recovery-ap.pid").exists())
        log = self.root / "tmp" / "harmony-network.log"
        self.assertNotIn("recovery", log.read_text().lower() if log.exists() else "")
        for name in ("network_manager.sh", "network_monitor.sh", "init.sh"):
            text = (SCRIPTS / name).read_text()
            for word in ("recovery_ap", "hub_portal", "hub_dhcpd", "hub-recovery-ap"):
                self.assertNotIn(word, text, f"{name} still refers to {word}")

    # ---- find_eth_interface: the USB Ethernet interface (also a USB adapter left as eth0) ----

    def net_if(self, name: str, usb: bool) -> None:
        dev = self.root / "sys/devices" / ("usb1/1-1/1-1:1.0" if usb else "platform/19000000.eth")
        dev.mkdir(parents=True, exist_ok=True)
        if usb:
            (dev / "bInterfaceClass").write_text("ff\n")
        net = self.root / "sys/class/net" / name
        net.mkdir(parents=True, exist_ok=True)
        (net / "device").symlink_to(os.path.relpath(dev, net))   # relative, as the kernel writes it

    def find_eth(self) -> str:
        return self.run_sh("is_onboard_eth() { return 1; }\nfind_eth_interface || echo NONE").strip()

    def test_find_eth_usb_adapter_left_as_eth0(self):
        self.net_if("eth0", usb=True)
        self.assertEqual(self.find_eth(), "eth0")

    def test_find_eth_onboard_eth0_is_not_usb(self):
        self.net_if("eth0", usb=False)
        self.assertEqual(self.find_eth(), "NONE")

    def test_find_eth_renamed_adapter_before_usb_eth0(self):
        self.net_if("eth0", usb=True)
        (self.root / "sys/class/net/eth2").mkdir(parents=True)
        self.assertEqual(self.find_eth(), "eth2")

    # ---- USB port mode: a computer at boot keeps the port a USB device ----

    PORT_STUBS = (
        "start_eth() { echo START_ETH; return 1; }\nensure_wifi() { return 0; }\nstart_monitor() { :; }\n"
        "killall() { :; }\nfind_eth_interface() { return 1; }\nsleep() { echo SLEPT; }\n"
    )

    def udc(self, count: int) -> None:
        (self.root / "proc_udc").write_text(
            "Atheros USB Device Controller\nTotal interrupt count = %d\nEndpoints: 3\n" % count)

    def test_udc_interrupt_count_read(self):
        self.udc(1234)
        self.assertIn("I=1234\n", self.run_sh('echo "I=$(udc_interrupts)"'))

    def mode(self) -> str:
        p = self.root / "tmp" / "harmony_usb_port_mode"
        return p.read_text().strip() if p.exists() else ""

    def test_interrupts_alone_wait_longer_then_host_mode(self):
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        self.udc(57)
        (self.root / "tmp" / "harmony_usbwifi.state").write_text("connections=1\nrequests=0\nlast_attempt=none\n")
        out = self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertIn("START_ETH", out, "an interrupt count alone kept the port a device (Ethernet adapter lost)")
        self.assertEqual(out.count("SLEPT"), 20, "waits USB_PC_WAIT_IRQ seconds for the second usbhid connection")
        log = (self.root / "tmp" / "harmony-network.log").read_text()
        self.assertIn("interrupts seen", log)
        self.assertNotIn("A computer is using the USB port", log)

    def test_computer_during_the_wait_keeps_device_mode(self):
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        self.udc(57)
        state = self.root / "tmp" / "harmony_usbwifi.state"
        state.write_text("connections=1\n")
        stubs = self.PORT_STUBS.replace(
            "sleep() { echo SLEPT; }",
            f"sleep() {{ echo SLEPT; _n=$((${{_n:-0}} + 1)); [ \"$_n\" -eq 9 ] && echo connections=2 > '{state}'; :; }}")
        out = self.run_sh(stubs + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertNotIn("START_ETH", out, "the second usbhid connection 9 s in was not waited for")
        self.assertEqual(out.count("SLEPT"), 9)
        self.assertIn("A computer is using the USB port", (self.root / "tmp" / "harmony-network.log").read_text())
        self.assertEqual(self.mode(), "device")

    def test_second_usbhid_connection_keeps_device_mode(self):
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        self.udc(0)
        (self.root / "tmp" / "harmony_usbwifi.state").write_text("connections=2\nrequests=0\nlast_attempt=none\n")
        out = self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertNotIn("START_ETH", out)
        self.assertNotIn("SLEPT", out)
        self.assertEqual(self.mode(), "device")

    def test_request_on_first_connection_keeps_device_mode(self):
        # a host that set the device up only once, or a tool already talking to the Hub
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        self.udc(57)
        state = self.root / "tmp" / "harmony_usbwifi.state"
        state.write_text("connections=1\nrequests=0\nlast_attempt=none\n")
        stubs = self.PORT_STUBS.replace(
            "sleep() { echo SLEPT; }",
            f"sleep() {{ echo SLEPT; _n=$((${{_n:-0}} + 1)); [ \"$_n\" -eq 3 ] && "
            f"printf 'connections=1\\nrequests=1\\nlast_attempt=none\\n' > '{state}'; :; }}")
        out = self.run_sh(stubs + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertNotIn("START_ETH", out, "a request from the computer did not keep the port a device")
        self.assertEqual(out.count("SLEPT"), 3)
        self.assertEqual(self.mode(), "device")

    def test_setting_off_skips_the_wait(self):
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\nUSB_WIFI_SETUP=0\n')
        self.udc(57)
        (self.root / "tmp" / "harmony_usbwifi.state").write_text("connections=2\n")
        out = self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertIn("START_ETH", out, "USB_WIFI_SETUP=0: Ethernet over USB starts as before")
        self.assertNotIn("SLEPT", out)

    def test_ethernet_off_marks_device_mode(self):
        self.conf.write_text('ETH_ENABLED=0\nETH_MODE="dhcp"\n')
        self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertEqual(self.mode(), "device")

    def test_no_computer_switches_to_host_mode(self):
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        self.udc(0)
        (self.root / "tmp" / "harmony_usbwifi.state").write_text("connections=1\nrequests=0\nlast_attempt=none\n")
        out = self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertIn("START_ETH", out, "a charger or an adapter on the port: Ethernet over USB as before")
        self.assertEqual(out.count("SLEPT"), 6, "waits USB_PC_WAIT seconds for a computer, no more")

    def test_no_udc_no_wait(self):
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        out = self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertIn("START_ETH", out)
        self.assertNotIn("SLEPT", out, "no device controller: no wait")

    def test_usb_wifi_adapter_keeps_host_mode(self):
        # rc.sh found a USB Wi-Fi adapter at boot: no wait for a computer, the mode stays host
        # also with Ethernet off
        (self.root / "tmp" / "harmony_wifi_adapter").write_text("mt76x0u\n")
        self.udc(57)
        (self.root / "tmp" / "harmony_usbwifi.state").write_text("connections=2\n")
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        out = self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertIn("START_ETH", out)
        self.assertNotIn("SLEPT", out, "no wait for a computer on a port in host mode")
        self.conf.write_text('ETH_ENABLED=0\nETH_MODE="dhcp"\n')
        self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertEqual(self.mode(), "host")

    def test_usb_bluetooth_adapter_keeps_host_mode(self):
        # the same for a USB Bluetooth adapter: no wait, the mode, and the port after a search
        # for an Ethernet adapter that found none
        (self.root / "tmp" / "harmony_bt_adapter").write_text("btusb\n")
        self.udc(57)
        (self.root / "tmp" / "harmony_usbwifi.state").write_text("connections=2\n")
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        out = self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertIn("START_ETH", out)
        self.assertNotIn("SLEPT", out, "no wait for a computer on a port in host mode")
        self.conf.write_text('ETH_ENABLED=0\nETH_MODE="dhcp"\n')
        self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 1; }\ndo_boot")
        self.assertEqual(self.mode(), "host")
        bin_dir = self.root / "data" / "harmony" / "bin"
        bin_dir.mkdir()
        (bin_dir / "start_usb_eth.sh").write_text("#!/bin/sh\n")
        (bin_dir / "start_usb_eth.sh").chmod(0o755)
        self.run_sh("find_eth_interface() { :; }\nsleep() { :; }\nstart_eth; true")
        self.assertIn("USB port stays in host mode (USB Bluetooth adapter)", self.netlog())

    def test_wifi_adapter_unplugged_keeps_host_mode_for_bluetooth(self):
        (self.root / "tmp" / "harmony_wifi_adapter").write_text("rtw88_8822bu\n")
        (self.root / "tmp" / "harmony_bt_adapter").write_text("btusb\n")
        self.run_sh(self.adapter_env(usb_devices=False) + "adapter_fallback")
        self.assertNotIn("GADGET_start", self.netlog())
        self.assertIn("USB port stays in host mode (USB Bluetooth adapter)", self.netlog())

    def adapter_env(self, usb_devices: bool, ath9k_fails: int = 0, unload_fails: bool = False,
                    driver_link: bool = True, no_iface: bool = False, rename_fails: bool = False) -> str:
        net = self.root / "net"
        usb = self.root / "usb"
        drivers = self.root / "drivers"
        net.mkdir(exist_ok=True)
        usb.mkdir(exist_ok=True)
        for d in ("ath9k", "rtw88_8822bu", "mt76x2u"):
            (drivers / d).mkdir(parents=True, exist_ok=True)
        if usb_devices:
            (usb / "1-1").mkdir(exist_ok=True)
        (self.root / "role").write_text("host\n")
        (self.root / "modules").write_text("rtw88_8822bu 98304 0 - Live 0x0\nmt76x2u 65536 0 - Live 0x0\n")
        (self.root / "ath9k_fails").write_text(str(ath9k_fails))
        gadget = self.root / "usb_gadget.sh"
        gadget.write_text("echo GADGET_$1\n")
        # modprobe ath9k: wlan0 with ath9k as its driver (fails while ath9k_fails > 0)
        return (f"NET_DIR='{net}'; USB_DEV_DIR='{usb}'; USB_ROLE='{self.root}/role'; USB_GADGET_SH='{gadget}'\n"
                f"PROC_MODULES='{self.root}/modules'\n"
                f"modprobe() {{ echo MODPROBE $*; if [ \"$1\" = -r ]; then {'return 1' if unload_fails else 'return 0'}; fi\n"
                f"  n=$(cat '{self.root}/ath9k_fails'); if [ \"$1\" = ath9k ] && [ \"$n\" -gt 0 ]; then echo $((n - 1)) > '{self.root}/ath9k_fails'; return 1; fi\n"
                + ("  [ \"$1\" = ath9k ] && return 0\n" if no_iface else "")
                + f"  [ \"$1\" = ath9k ] && mkdir -p '{net}/wlan0/device'"
                + (f" && ln -sfn '{drivers}/ath9k' '{net}/wlan0/device/driver'" if driver_link else "")
                + "; return 0; }\n"
                + (f"ip() {{ echo IP $*; return 1; }}\n" if rename_fails else f"ip() {{ echo IP $*; mv '{net}/wlan0' '{net}/ath0'; }}\n")
                + "ensure_wifi() { echo ENSURE_WIFI; }\nkillall() { echo KILLALL $*; }\nsleep() { :; }\n")

    def adapter_ath0(self, driver: str) -> None:
        dev = self.root / "net" / "ath0" / "device"
        dev.mkdir(parents=True, exist_ok=True)
        (dev / "driver").symlink_to(self.root / "drivers" / driver)

    def test_adapter_unplugged_back_to_builtin_wifi(self):
        # ath0 of the adapter still there: nothing happens
        (self.root / "tmp" / "harmony_wifi_adapter").write_text("rtw88_8822bu\n")
        env = self.adapter_env(usb_devices=False)
        self.adapter_ath0("rtw88_8822bu")
        out = self.run_sh(env + "adapter_fallback && echo FELL_BACK; true")
        self.assertNotIn("FELL_BACK", out)
        # unplugged: the adapter's driver goes, ath9k becomes ath0, Wi-Fi restarts on the stored
        # networks, and with nothing on the port it is a USB device again
        shutil.rmtree(self.root / "net" / "ath0")
        out = self.run_sh(env + "adapter_fallback && echo FELL_BACK")
        self.assertIn("FELL_BACK", out)
        self.assertIn("MODPROBE -r rtw88_8822bu", out)
        self.assertIn("MODPROBE ath9k", out)
        self.assertIn("IP link set wlan0 name ath0", out)
        self.assertIn("ENSURE_WIFI", out)
        self.assertIn("GADGET_start", self.netlog())
        self.assertFalse((self.root / "tmp" / "harmony_wifi_adapter").exists())
        # once done, it does not run again
        out = self.run_sh(env + "adapter_fallback && echo AGAIN; true")
        self.assertNotIn("AGAIN", out)

    def test_adapter_unplugged_hub_still_on_the_port_keeps_host_mode(self):
        (self.root / "tmp" / "harmony_wifi_adapter").write_text("mt76x2u\n")
        env = self.adapter_env(usb_devices=True)
        out = self.run_sh(env + "adapter_fallback")
        self.assertIn("ENSURE_WIFI", out)
        self.assertNotIn("GADGET_start", self.netlog(), "a USB hub is still plugged in: host mode stays")

    def wifi_up_env(self, net_id: int) -> str:
        # Wi-Fi associated on the network block net_id of the file, ath0 with an address
        return ("ifconfig() { [ \"$1\" = ath0 ] && echo '          inet addr:192.0.2.10  Bcast:192.0.2.255'; return 0; }\n"
                "ps() { echo ' 99 root wpa_supplicant -s -iath0'; }\n"
                f"wpa_cli() {{ case \"$3\" in status) printf 'id={net_id}\\nssid=Net\\nwpa_state=COMPLETED\\n' ;; "
                f"scan) echo SCAN >> '{self.root}/scans' ;; esac; }}\n"
                "route() { echo '0.0.0.0 192.0.2.1 0.0.0.0 UG 0 0 0 ath0'; }\nping() { return 0; }\n")

    def test_on_a_fallback_network_scans_now_and_then(self):
        # wpa_supplicant (no bgscan) does not scan while connected: on a fallback the monitor asks
        # for a scan every FALLBACK_SCAN_CYCLES cycles, so it goes back to the preferred network
        scans = self.root / "scans"
        self.run_sh(self.wifi_up_env(1) + "FALLBACK_SCAN_CYCLES=3\n"
                    "for i in 1 2 3 4 5 6 7; do monitor_wifi; done")
        self.assertEqual(scans.read_text().count("SCAN") if scans.exists() else 0, 2)
        self.assertEqual(self.netlog().count("fallback network"), 1, "logged once, not every cycle")
        # on the Hub's own network (the first block, id 0): no scan
        scans.unlink()
        self.run_sh(self.wifi_up_env(0) + "FALLBACK_SCAN_CYCLES=3\n"
                    "for i in 1 2 3 4 5 6 7; do monitor_wifi; done")
        self.assertFalse(scans.exists())

    def wifi_watchdog(self, state: str) -> list[str]:
        """What monitor_wifi does in 40 cycles of run_monitor (3 s each) with Wi-Fi in state."""
        did = self.root / "did"
        did.unlink(missing_ok=True)
        self.run_sh("t=0\nfind_eth_interface() { return 1; }\nget_current_gw() { :; }\ntrial_check() { :; }\n"
                    "ifconfig() { :; }\npidof() { return 0; }\n"
                    f"wpa_cli() {{ case \"$3\" in status) echo wpa_state={state} ;; *) echo \"$t $3\" >> did ;; esac; }}\n"
                    "killall() { [ \"$1\" != wpa_supplicant ] || echo \"$t killed\" >> did; }\n"
                    "sleep() { t=$((t + $1)); [ $1 -ne 3 ] || { n=$((${n:-0} + 1)); [ $n -le 40 ] || exit 0; }; }\n"
                    "run_monitor")
        return did.read_text().splitlines()

    def test_wifi_watchdog_waits_as_long_as_it_says(self):
        self.assertEqual(self.wifi_watchdog("SCANNING"), ["30 reconnect", "60 reassociate", "102 killed"])

    def test_wifi_watchdog_leaves_a_connection_in_progress(self):
        for state in ("ASSOCIATED", "4WAY_HANDSHAKE"):
            with self.subTest(state=state):
                self.assertEqual(self.wifi_watchdog(state), ["102 killed"])

    def test_adapter_fallback_retried_until_done(self):
        # ath9k does not load the first time: the marker stays, nothing is half done, the next
        # cycle finishes the job; the failure is logged once
        marker = self.root / "tmp" / "harmony_wifi_adapter"
        marker.write_text("rtw88_8822bu\n")
        env = self.adapter_env(usb_devices=False, ath9k_fails=2)
        out = self.run_sh(env + "adapter_fallback; adapter_fallback; adapter_fallback && echo FELL_BACK")
        self.assertIn("FELL_BACK", out)
        self.assertTrue((self.root / "net" / "ath0").exists(), "ath0 of ath9k in the end")
        self.assertFalse(marker.exists(), "the marker goes once ath0 is ath9k's")
        self.assertEqual(out.count("ENSURE_WIFI"), 1)
        self.assertEqual(self.netlog().count("did not load"), 1, "logged once, not every cycle")

    def test_corrupted_conf_resets_to_dhcp_enabled(self):
        self.conf.write_text("CORRUPT_GARBAGE\n\x00\n")
        out = self.run_sh('load_config; echo "EN=$ETH_ENABLED MODE=$ETH_MODE"')
        self.assertIn("EN=1 MODE=dhcp\n", out)
        saved = self.conf.read_text()
        self.assertIn("ETH_ENABLED=1", saved)
        self.assertIn('ETH_MODE="dhcp"', saved)

    def test_onboard_eth_ignores_disabled_setting(self):
        self.conf.write_text('ETH_ENABLED=0\nETH_MODE="dhcp"\n')
        out = self.run_sh('is_pro_2400() { return 0; }\nload_config\necho "EN=$ETH_ENABLED"')
        self.assertIn("EN=1\n", out)

    def test_non_pro_onboard_eth_allows_disabled_setting(self):
        self.conf.write_text('ETH_ENABLED=0\nETH_MODE="dhcp"\n')
        out = self.run_sh(
            'is_pro_2400() { return 1; }\n'
            'is_onboard_eth() { return 0; }\n'
            'load_config\necho "EN=$ETH_ENABLED"'
        )
        self.assertIn("EN=0\n", out)

    def test_effective_netmask_preserves_dhcp_subnet(self):
        mask_file = self.root / "tmp" / "udhcpc.eth1.mask"
        mask_file.write_text("255.255.254.0\n")
        out = self.run_sh('echo "M1=$(effective_netmask eth1)"')
        self.assertIn("M1=255.255.254.0\n", out)
        mask_file.unlink()
        out = self.run_sh('echo "M2=$(effective_netmask eth1)"')
        self.assertIn("M2=255.255.255.0\n", out)

    def test_adapter_fallback_cut_after_the_rename_is_finished(self):
        # killed after ath9k became ath0 (marker still there): the next cycle restarts Wi-Fi and
        # removes the marker, without touching the drivers again
        marker = self.root / "tmp" / "harmony_wifi_adapter"
        marker.write_text("rtw88_8822bu\n")
        env = self.adapter_env(usb_devices=False)
        self.adapter_ath0("ath9k")
        out = self.run_sh(env + "adapter_fallback && echo FELL_BACK")
        self.assertIn("FELL_BACK", out)
        self.assertIn("ENSURE_WIFI", out)
        self.assertNotIn("MODPROBE", out)
        self.assertFalse(marker.exists())

    def test_adapter_fallback_without_a_driver_link(self):
        # the driver link of ath9k's interface says nothing (another kernel naming): this run's
        # own rename is enough, and a later cycle tells ath9k's ath0 by the loaded modules
        marker = self.root / "tmp" / "harmony_wifi_adapter"
        marker.write_text("rtw88_8822bu\n")
        env = self.adapter_env(usb_devices=False, driver_link=False)
        out = self.run_sh(env + "adapter_fallback && echo FELL_BACK")
        self.assertIn("FELL_BACK", out)
        self.assertIn("ENSURE_WIFI", out)
        self.assertFalse(marker.exists())
        # cut after the rename, no link: ath9k loaded and the adapter's driver gone finish it
        marker.write_text("rtw88_8822bu\n")
        (self.root / "modules").write_text("ath9k 131072 0 - Live 0x0\n")
        out = self.run_sh(env + "adapter_fallback && echo FELL_BACK")
        self.assertIn("ENSURE_WIFI", out)
        self.assertFalse(marker.exists())
        # with the adapter's driver still loaded, an ath0 without a link is the adapter's
        marker.write_text("rtw88_8822bu\n")
        (self.root / "modules").write_text("ath9k 131072 0 - Live 0x0\nrtw88_8822bu 98304 1 - Live 0x0\n")
        out = self.run_sh(env + "adapter_fallback && echo FELL_BACK; true")
        self.assertNotIn("FELL_BACK", out)

    def test_adapter_fallback_no_ath0_keeps_the_marker(self):
        # ath9k loaded but no interface within the wait, or the rename failed: no ath0, so the
        # marker stays and the next cycle tries again (no "ath0 again" without an ath0)
        marker = self.root / "tmp" / "harmony_wifi_adapter"
        for kind in ("no_iface", "rename_fails"):
            shutil.rmtree(self.root / "net", ignore_errors=True)
            marker.write_text("rtw88_8822bu\n")
            env = self.adapter_env(usb_devices=False, driver_link=False, **{kind: True})
            (self.root / "modules").write_text("ath9k 131072 0 - Live 0x0\n")
            out = self.run_sh(env + "adapter_fallback")
            self.assertNotIn("ENSURE_WIFI", out, kind)
            self.assertTrue(marker.exists(), kind)

    def test_adapter_fallback_two_failures_logged_once_each(self):
        # the unload and the ath9k load both keep failing: each is logged once, not every cycle
        marker = self.root / "tmp" / "harmony_wifi_adapter"
        marker.write_text("rtw88_8822bu\n")
        env = self.adapter_env(usb_devices=False, ath9k_fails=20, unload_fails=True)
        self.run_sh(env + "for i in 1 2 3 4 5 6; do adapter_fallback; done")
        log = self.netlog()
        self.assertEqual(log.count("did not unload"), 1, log)
        self.assertEqual(log.count("did not load"), 1, log)

    def test_adapter_driver_not_unloaded_no_rename(self):
        # modprobe -r failed: wlan0 may be the adapter come back, so it is not renamed ath0
        marker = self.root / "tmp" / "harmony_wifi_adapter"
        marker.write_text("rtw88_8822bu\n")
        env = self.adapter_env(usb_devices=False, unload_fails=True)
        out = self.run_sh(env + "adapter_fallback")
        self.assertNotIn("IP link set", out)
        self.assertNotIn("ENSURE_WIFI", out)
        self.assertTrue(marker.exists(), "tried again next cycle")

    def test_onboard_ethernet_ignores_usb_port(self):
        self.conf.write_text('ETH_ENABLED=1\nETH_MODE="dhcp"\n')
        self.udc(57)
        out = self.run_sh(self.PORT_STUBS + "is_onboard_eth() { return 0; }\ndo_boot")
        self.assertIn("START_ETH", out)

    def test_get_hub_hostname_sanitization_and_fallbacks(self):
        cfg_dir = self.root / "data" / "harmony" / "config"
        cfg_dir.mkdir(parents=True, exist_ok=True)
        settings = cfg_dir / "settings.json"
        etc_hostname = self.root / "etc" / "hostname"
        # No settings.json and no /etc/hostname -> HarmonyHub
        self.assertEqual(self.run_sh("get_hub_hostname").strip(), "HarmonyHub")
        # Fallback to settings.json when /etc/hostname is absent
        settings.write_text('{"hub_name": "Harmony Hub"}\n')
        self.assertEqual(self.run_sh("get_hub_hostname").strip(), "HarmonyHub")
        settings.write_text('{"hub_name": "Living/Room: Hub #1"}\n')
        self.assertEqual(self.run_sh("get_hub_hostname").strip(), "Living-Room-Hub-1")
        # /etc/hostname (written by hub_daemon) takes precedence over settings.json
        etc_hostname.write_text("CustomFileHost\n")
        self.assertEqual(self.run_sh("get_hub_hostname").strip(), "CustomFileHost")

    def test_udhcpc_receives_configured_hostname(self):
        cfg_dir = self.root / "data" / "harmony" / "config"
        cfg_dir.mkdir(parents=True, exist_ok=True)
        (cfg_dir / "settings.json").write_text('{"hub_name": "Living Room Hub"}\n')
        self.conf.write_text('ETH_ENABLED=0\nETH_MODE="dhcp"\n')
        (self.root / "etc" / "wpa_supplicant.conf").write_text("network={}\n")
        stubs = (
            "load_config\n"
            "ifconfig() { :; }\n"
            "pidof() { return 0; }\n"
            "sleep() { :; }\n"
            "udhcpc() { echo \"UDHCPC:$*\" >> \"$LOG\"; }\n"
            "ensure_wifi || true\n"
            # udhcpc runs in the background (start_udhcpc_wifi): wait for its line in the log
            "wait\n"
        )
        self.run_sh(stubs)
        self.assertIn("-x hostname:Living-Room-Hub", self.netlog())

    def test_renew_dhcp_restarts_only_when_hostname_differs(self):
        cfg_dir = self.root / "data" / "harmony" / "config"
        cfg_dir.mkdir(parents=True, exist_ok=True)
        (cfg_dir / "settings.json").write_text('{"hub_name": "Bedroom Hub"}\n')
        self.conf.write_text('ETH_ENABLED=0\nETH_MODE="dhcp"\n')
        pid_file = self.root / "run" / "udhcpc.ath0.pid"
        pid_file.write_text("12345\n")
        proc_dir = self.root / "proc_fake" / "12345"
        proc_dir.mkdir(parents=True, exist_ok=True)
        (proc_dir / "cmdline").write_bytes(b"udhcpc\x00-i\x00ath0\x00-x\x00hostname:HarmonyHub\x00")
        stubs = (
            f"PROC_DIR='{self.root / 'proc_fake'}'\n"
            "hostname() { echo \"HOSTNAME:$*\"; }\n"
            "kill() { echo \"KILL:$*\"; return 0; }\n"
            "udhcpc() { echo \"UDHCPC:$*\" >> \"$LOG\"; }\n"
            "do_renew_dhcp\n"
            "wait\n"
        )
        out = self.run_sh(stubs)
        self.assertIn("HOSTNAME:Bedroom-Hub", out)
        self.assertIn("KILL:-9 12345", out)
        self.assertIn("-x hostname:Bedroom-Hub", self.netlog())
        # When already running with the target hostname, do_renew_dhcp skips restart
        (self.root / "tmp" / "harmony-network.log").write_text("")
        pid_file.write_text("12345\n")
        (proc_dir / "cmdline").write_bytes(b"udhcpc\x00-i\x00ath0\x00-x\x00hostname:Bedroom-Hub\x00")
        out_same = self.run_sh(stubs)
        self.assertNotIn("KILL:-9", out_same)
        self.assertNotIn("UDHCPC:", self.netlog())
        # Static mode never starts udhcpc
        (self.root / "tmp" / "harmony-network.log").write_text("")
        (proc_dir / "cmdline").write_bytes(b"udhcpc\x00-i\x00ath0\x00-x\x00hostname:HarmonyHub\x00")
        self.conf.write_text('ETH_ENABLED=0\nETH_MODE="static"\nETH_IP="192.168.1.50"\n')
        self.run_sh(stubs)
        self.assertNotIn("UDHCPC:", self.netlog())

    # ---- link monitor: false carrier drops, no Wi-Fi to fall back to (issue #863) ----

    MON_STUBS = (
        "find_eth_interface() { echo eth1; }\n"
        "ifconfig() { :; }\nroute() { :; }\nkillall() { :; }\nget_current_gw() { :; }\n"
        "effective_netmask() { echo 255.255.255.0; }\nmonitor_wifi() { :; }\n"
        "ensure_wifi() { echo ENSURE_WIFI; }\n"
        "migrate_to_wifi() { echo \"MIGRATE_WIFI $*\"; }\n"
        # each poll of the monitor starts with sleep 3: give it the next carrier value, stop at the end
        "sleep() {\n"
        "  _poll=$((${_poll:-0} + 1))\n"
        "  _c=$(sed -n \"${_poll}p\" carriers)\n"
        "  [ -n \"$_c\" ] || exit 0\n"
        "  echo \"$_c\" > sys/class/net/eth1/carrier\n"
        "}\n"
    )

    def monitor(self, carriers: str, conf: str, ssid: bool) -> str:
        """run_monitor on eth1 holding 192.0.2.10, one poll per character of carriers."""
        (self.root / "sys/class/net/eth1").mkdir(parents=True)
        (self.root / "carriers").write_text("".join(c + "\n" for c in carriers))
        (self.root / "etc" / "wpa_supplicant.conf").write_text(
            'network={\n\tssid="example"\n}\n' if ssid else "ctrl_interface=/var/run/wpa_supplicant\n")
        (self.root / "tmp" / "harmony_active_net_state").write_text("eth1:ethernet:192.0.2.10\n")
        self.conf.write_text(conf)
        return self.run_sh(self.MON_STUBS + "run_monitor")

    def pipe(self) -> str:
        return (self.root / "tmp" / "eth_conn_pipe").read_text()

    def test_monitor_one_poll_without_carrier_keeps_ethernet(self):
        out = self.monitor("101010", 'ETH_MODE="dhcp"\n', ssid=True)
        self.assertNotIn("MIGRATE_WIFI", out, "a single poll without carrier (a 1 s blip) moved the address")
        self.assertNotIn("ENSURE_WIFI", out)
        self.assertEqual(self.pipe(), "1\n", "a single poll without carrier was reported as a lost link")

    def test_monitor_two_polls_without_carrier_move_to_wifi(self):
        out = self.monitor("100", 'ETH_MODE="dhcp"\n', ssid=True)
        self.assertEqual(out.count("MIGRATE_WIFI eth1 192.0.2.10"), 1, out)
        self.assertEqual(self.pipe(), "0\n")

    def assert_stays_on_ethernet(self, out: str) -> None:
        self.assertNotIn("MIGRATE_WIFI", out)
        self.assertNotIn("ENSURE_WIFI", out)
        state = (self.root / "tmp" / "harmony_active_net_state").read_text()
        self.assertEqual(state, "eth1:ethernet:192.0.2.10\n", "the address left Ethernet")
        self.assertEqual(self.netlog().count("the address stays on eth1"), 1, "logged once per outage")
        self.assertEqual(self.pipe(), "0\n", "a lost link (two polls) is reported")

    def test_monitor_no_wifi_network_keeps_ethernet(self):
        # an Ethernet-only Pro 2400: no Wi-Fi network stored
        self.assert_stays_on_ethernet(self.monitor("0000", 'ETH_MODE="dhcp"\n', ssid=False))

    def test_monitor_fallback_off_keeps_ethernet(self):
        self.assert_stays_on_ethernet(self.monitor("0000", 'ETH_FALLBACK_WIFI=0\nETH_MODE="dhcp"\n', ssid=True))

    def monitor_no_lease(self, carriers: str, stubs: str) -> list[str]:
        """run_monitor on eth1 with no address anywhere and no DHCP answer, a poll per character of
        carriers; a client of before (PID 4000) still runs."""
        # only the sleep 3 of a poll takes the next carrier value
        polls = self.MON_STUBS.replace("sleep() {\n", "sleep() {\n  [ \"$1\" = 3 ] || return 0\n")
        (self.root / "sys/class/net/eth1").mkdir(parents=True, exist_ok=True)
        (self.root / "carriers").write_text("".join(c + "\n" for c in carriers))
        (self.root / "run/udhcpc.eth1.pid").write_text("4000\n")
        self.conf.write_text('ETH_MODE="dhcp"\n')
        return self.run_sh(polls + "start_udhcpc_eth() { _n=$((${_n:-4000} + 1)); echo CLIENT $_n; echo $_n > run/udhcpc.eth1.pid; }\n"
                           "kill() { [ \"$1\" != -9 ] || echo KILL $2; }\n" + stubs + "run_monitor").splitlines()

    def test_monitor_one_dhcp_client_while_nothing_answers(self):
        # a client stays in the background when nothing answers: each poll added one more
        self.assertEqual(self.monitor_no_lease("1111", ""), ["KILL 4000", "CLIENT 4001"])
        # the link comes back: a new one, since the old one may hold a lease and ask for nothing
        self.assertEqual(self.monitor_no_lease("11011", ""), ["KILL 4000", "CLIENT 4001", "KILL 4001", "CLIENT 4002"])
        # one that died is started again
        self.assertEqual(self.monitor_no_lease("11", "kill() { [ \"$1\" = -9 ]; }\n"), ["CLIENT 4001", "CLIENT 4002"])

    def migrate_to_wifi(self, conf: str) -> str:
        run = self.root / "run"
        (run / "udhcpc.ath0.pid").write_text("111\n")
        (run / "udhcpc.eth1.pid").write_text("222\n")
        self.conf.write_text(conf)
        stubs = (
            "load_config\n"
            # route fails: the code clears default routes with "while route del default"
            "ifconfig() { :; }\nroute() { return 1; }\nensure_wifi() { :; }\nsend_garp() { :; }\n"
            "configure_arp_isolation() { :; }\nwrite_resolv_conf() { :; }\n"
            "killall() { echo \"KILLALL $*\"; }\nkill() { echo \"KILL $*\"; }\n"
        )
        return self.run_sh(stubs + "migrate_to_wifi eth1 192.0.2.10 255.255.255.0 192.0.2.1")

    def test_migrate_to_wifi_dhcp_keeps_the_ethernet_dhcp_client(self):
        for conf in ('ETH_MODE="dhcp"\n',
                     'ETH_MODE="static"\nETH_IP=""\n'):   # static without an address: the Hub runs DHCP
            out = self.migrate_to_wifi(conf)
            self.assertIn("KILL -9 111", out, "the Wi-Fi DHCP client is stopped")
            self.assertNotIn("KILLALL", out, f"{conf!r}: every DHCP client was stopped, the Ethernet one too")
            self.assertTrue((self.root / "run" / "udhcpc.eth1.pid").exists())

    def test_migrate_to_wifi_static_stops_every_dhcp_client(self):
        out = self.migrate_to_wifi('ETH_MODE="static"\nETH_IP="192.0.2.10"\n')
        self.assertIn("KILLALL -9 udhcpc", out)


class FixedAddressTrial(ScriptCase):
    """do_apply, do_boot and the monitor on simulated interfaces: net_<if> holds an address, gw the
    default route, and "answers" the addresses other devices hold. The DHCP server gives
    192.168.1.50 on a network whose gateway is 192.168.1.1."""

    OLD = 'ETH_MODE="dhcp"\nETH_IP=""\nETH_NETMASK=""\nETH_GATEWAY=""\n'
    OLD_FIXED = 'ETH_MODE="static"\nETH_IP="192.168.1.60"\nETH_NETMASK="255.255.255.0"\nETH_GATEWAY="192.168.1.1"\n'
    WRONG = 'ETH_MODE="static"\nETH_IP="192.168.77.50"\nETH_NETMASK="255.255.255.0"\nETH_GATEWAY="192.168.77.1"\n'
    GOOD = 'ETH_MODE="static"\nETH_IP="192.168.1.70"\nETH_NETMASK="255.255.255.0"\nETH_GATEWAY="192.168.1.1"\n'
    NO_GATEWAY = 'ETH_MODE="static"\nETH_IP="192.168.1.70"\nETH_NETMASK="255.255.255.0"\nETH_GATEWAY=""\n'

    NET = r"""
PROC_DIR=proc
ifconfig() {
  _i=$1; shift
  case "$1" in
    "") [ -s "net_$_i" ] && echo "          inet addr:$(cat "net_$_i")  Bcast:x  Mask:255.255.255.0"; return 0 ;;
    0.0.0.0) : > "net_$_i" ;;
    [0-9]*) echo "$1" > "net_$_i" ;;
  esac
  return 0
}
route() {
  case "$1" in
    -n) [ -s gw ] && echo "0.0.0.0 $(cat gw)"; return 0 ;;
    add) echo "$4 0.0.0.0 UG 0 0 0 $6" > gw ;;
    del) [ -s gw ] || return 1
         [ -z "$4" ] || grep -q " $4\$" gw || return 1
         : > gw ;;
  esac
}
ping() { for _to in "$@"; do :; done; grep -qx "$_to" answers; }
udhcpc() { echo "$2" >> dhcp; echo 192.168.1.50 > "net_$2"; }
wpa_cli() { [ "$3" = status ] && printf 'id=0\nwpa_state=COMPLETED\n'; return 0; }
killall() { :; }; kill() { return 1; }; pidof() { return 0; }; hostname() { :; }; sync() { :; }
send_garp() { echo "$1 $2" >> announced; }
is_onboard_eth() { [ -d "$NET_DIR/eth1" ]; }
usb_computer_attached() { return 1; }
start_monitor() { :; }
# time passes only here; run_monitor stops after POLLS cycles of CYCLE seconds
sleep() {
  read -r _up _ < proc/uptime
  [ "$1" != 3 ] || set -- 3 "${CYCLE:-3}"
  echo "$((_up + ${2:-${1%%.*}})) 0" > proc/uptime
  [ "$1" = 3 ] || return 0
  _polls=$((${_polls:-0} + 1))
  [ "$_polls" -le "${POLLS:-45}" ] || exit 0
  [ "$_polls" != "${CONTACT_AT:-}" ] || : > tmp/harmony_eth_contact
}
"""
    ARPING = """#!/bin/sh
# arping of the Hub's BusyBox: -D exits 1 when another device answers, -f exits 0 on an answer
for a in "$@"; do ip=$a; done
grep -qx "$ip" answers; found=$?
case "$*" in *" -D "*) [ $found -ne 0 ] ;; *" -f "*) [ $found -eq 0 ] ;; esac
"""

    def setUp(self):
        super().setUp()
        self.lib.write_text(self.lib.read_text().replace("NET_DIR=/sys", f"NET_DIR={self.root}/sys"))
        (self.root / "proc").mkdir()
        (self.root / "proc/uptime").write_text("50 0\n")
        (self.root / "answers").write_text("192.168.1.1\n")
        busybox = self.root / "data/harmony/bin/busybox"
        busybox.parent.mkdir()
        busybox.write_text(self.ARPING)
        busybox.chmod(0o755)
        self.prev = self.conf.with_name("ethernet.conf.prev")
        self.trial = self.conf.with_name("ethernet.conf.trial")
        self.trial_file = self.root / "tmp/harmony_eth_trial"

    def link(self, iface: str, address: str = "192.168.1.50") -> None:
        """The Hub on iface only: eth1 with its cable and no Wi-Fi network stored, or ath0."""
        (self.root / "etc/wpa_supplicant.conf").write_text(
            'network={\n\tssid="example"\n}\n' if iface == "ath0" else "ctrl_interface=/var/run/wpa_supplicant\n")
        if iface == "eth1":
            net = self.root / "sys/class/net/eth1"
            net.mkdir(parents=True)
            (net / "carrier").write_text("1\n")
        (self.root / f"net_{iface}").write_text(address + "\n")

    def save(self, new: str, old: str) -> None:
        """What POST /api/ethernet-save leaves on flash (test_network_settings_api.py)"""
        self.prev.write_text(old)
        self.conf.write_text(new)

    def go(self, body: str = "do_apply\nrun_monitor") -> None:
        self.run_sh(self.NET + body)

    def address(self, iface: str) -> str:
        return (self.root / f"net_{iface}").read_text().strip()

    def assert_went_back(self, iface: str, reason: str, old: str, address: str) -> None:
        self.assertEqual(self.conf.read_text(), old)
        self.assertEqual(self.address(iface), address)
        self.assertFalse(self.prev.exists() or self.trial.exists())
        self.assertRegex(self.trial_file.read_text(), rf"^reverted [0-9.]+ {reason}\n$")

    def assert_kept(self, iface: str, new: str, address: str) -> None:
        self.assertEqual(self.conf.read_text(), new)
        self.assertEqual(self.address(iface), address)
        self.assertFalse(self.prev.exists() or self.trial.exists() or self.trial_file.exists())

    def test_wrong_address_goes_back(self):
        for iface in ("eth1", "ath0"):
            for old, address in ((self.OLD, "192.168.1.50"), (self.OLD_FIXED, "192.168.1.60")):
                with self.subTest(iface=iface, old=old):
                    shutil.rmtree(self.root / "sys", ignore_errors=True)
                    self.link(iface, address)
                    self.save(self.WRONG, old)
                    self.go()
                    self.assert_went_back(iface, "no_answer", old, address)
                    if old == self.OLD_FIXED:
                        self.assertIn("192.168.1.1 ", (self.root / "gw").read_text(), "the previous default route is back")

    def test_wrong_address_waits_two_minutes(self):
        self.link("eth1")
        self.save(self.WRONG, self.OLD)
        self.go("do_apply\nPOLLS=35\nrun_monitor")
        self.assertEqual(self.address("eth1"), "192.168.77.50")
        self.assertTrue(self.trial.exists())
        self.assertRegex(self.trial_file.read_text(), r"^trying 192\.168\.77\.50 \d+\n$")
        # the services restart meanwhile (init.sh starts the monitor again): the time goes on
        self.go("POLLS=10\nrun_monitor")
        self.assert_went_back("eth1", "no_answer", self.OLD, "192.168.1.50")

    def test_address_kept_when_the_gateway_answers(self):
        for iface in ("eth1", "ath0"):
            with self.subTest(iface=iface):
                self.link(iface)
                self.save(self.GOOD, self.OLD)
                self.go("do_apply\nPOLLS=2\nrun_monitor")
                self.assert_kept(iface, self.GOOD, "192.168.1.70")
                shutil.rmtree(self.root / "sys", ignore_errors=True)

    def test_gateway_asked_by_ping_without_arping(self):
        (self.root / "data/harmony/bin/busybox").unlink()
        self.link("eth1")
        self.save(self.GOOD, self.OLD)
        self.go("do_apply\nPOLLS=2\nrun_monitor")
        self.assert_kept("eth1", self.GOOD, "192.168.1.70")

    def test_without_a_gateway_a_connection_keeps_the_address(self):
        self.link("eth1")
        self.save(self.NO_GATEWAY, self.OLD)
        self.go("do_apply\nCONTACT_AT=30\nPOLLS=31\nrun_monitor")
        self.assert_kept("eth1", self.NO_GATEWAY, "192.168.1.70")

    def test_without_a_gateway_nor_a_connection_it_goes_back(self):
        # a contact left from an earlier trial does not count
        (self.root / "tmp/harmony_eth_contact").write_text("")
        self.link("eth1")
        self.save(self.NO_GATEWAY, self.OLD)
        self.go()
        self.assert_went_back("eth1", "no_answer", self.OLD, "192.168.1.50")

    def test_address_of_another_device_is_never_taken(self):
        (self.root / "answers").write_text("192.168.1.1\n192.168.1.70\n")
        self.link("eth1")
        self.save(self.GOOD, self.OLD)
        self.go("do_apply")
        self.assert_went_back("eth1", "in_use", self.OLD, "192.168.1.50")
        self.assertNotIn("192.168.1.70", (self.root / "announced").read_text())

    def test_address_of_another_device_found_after_a_boot(self):
        # at boot there is no link yet to ask on: the monitor asks before it keeps the address
        (self.root / "answers").write_text("192.168.1.1\n192.168.1.70\n")
        self.link("eth1")
        self.save(self.GOOD, self.OLD)
        self.go("do_boot\nPOLLS=3\nrun_monitor")
        self.assert_went_back("eth1", "in_use", self.OLD, "192.168.1.50")

    def test_saved_only_address_waits_for_the_next_start(self):
        # Wi-Fi in use, the adapter without a cable: the monitor moved a new address to Wi-Fi at once
        self.link("eth1")
        self.link_wifi_with_dead_ethernet()
        self.save(self.WRONG, self.OLD)
        self.go("POLLS=60\nrun_monitor")
        self.assertEqual(self.address("ath0"), "192.168.1.50")
        self.assertTrue(self.prev.exists())
        self.assertFalse(self.trial_file.exists())
        self.go("do_boot\nrun_monitor")
        self.assert_went_back("ath0", "no_answer", self.OLD, "192.168.1.50")

    def link_wifi_with_dead_ethernet(self) -> None:
        (self.root / "sys/class/net/eth1/carrier").write_text("0\n")
        (self.root / "net_eth1").write_text("")
        (self.root / "net_ath0").write_text("192.168.1.50\n")
        (self.root / "tmp/harmony_active_net_state").write_text("ath0:wifi:192.168.1.50\n")

    def test_prev_dropped_when_there_is_nothing_to_try(self):
        for new in (self.OLD, self.OLD_FIXED):
            self.save(new, self.OLD_FIXED)
            self.go("trial_prepare")
            self.assertFalse(self.prev.exists() or self.trial.exists() or self.trial_file.exists())
            self.assertEqual(self.conf.read_text(), new)

    def test_revert_cut_by_a_monitor_restart_is_finished(self):
        self.link("eth1", "192.168.77.50")
        self.conf.write_text(self.OLD)
        self.trial_file.write_text("reverting 192.168.77.50 no_answer\n")
        self.go("POLLS=1\nrun_monitor")
        self.assert_went_back("eth1", "no_answer", self.OLD, "192.168.1.50")

    def test_fixed_address_leaves_wifi_after_a_change_to_dhcp(self):
        self.link("ath0", "192.168.77.50")
        self.conf.write_text(self.OLD)
        (self.root / "gw").write_text("192.168.77.1 0.0.0.0 UG 0 0 0 ath0\n")
        self.go("do_apply\nwait")
        self.assertEqual(self.address("ath0"), "192.168.1.50")
        self.assertEqual((self.root / "gw").read_text(), "", "the old default route is gone")

    def test_cable_plugged_in_gets_a_lease_of_its_own(self):
        # the lease of Wi-Fi is for another MAC address, and no client renewed it on Ethernet
        self.link("ath0")
        (self.root / "sys/class/net/eth1").mkdir(parents=True)
        (self.root / "sys/class/net/eth1/carrier").write_text("1\n")
        self.conf.write_text(self.OLD)
        state = self.root / "tmp/harmony_active_net_state"
        state.write_text("ath0:wifi:192.168.1.50\n")
        (self.root / "run/udhcpc.ath0.pid").write_text("111\n")
        dhcp = ("start_udhcpc_eth() { echo 222 > \"run/udhcpc.$1.pid\"; [ ! -f server ] || echo 192.168.1.80 > \"net_$1\"; }\n"
                "kill() { [ \"$1\" != -9 ] || echo \"$2\" >> killed; [ -n \"$2\" ]; }\n")
        # nothing answers on that cable: Wi-Fi keeps its address and its client
        self.go(dhcp + "POLLS=5\nrun_monitor")
        self.assertEqual((self.address("ath0"), state.read_text()), ("192.168.1.50", "ath0:wifi:192.168.1.50\n"))
        self.assertTrue((self.root / "run/udhcpc.ath0.pid").exists())
        (self.root / "server").write_text("")
        self.go(dhcp + "POLLS=5\nrun_monitor")
        self.assertEqual((self.address("eth1"), self.address("ath0")), ("192.168.1.80", ""))
        self.assertEqual(state.read_text(), "eth1:ethernet:192.168.1.80\n")
        self.assertIn("111", (self.root / "killed").read_text().split(), "the Wi-Fi client would bring its address back")
        self.assertEqual((self.root / "run/udhcpc.eth1.pid").read_text(), "222\n", "a client renews the lease of Ethernet")

    def test_address_moved_to_wifi_comes_back_to_ethernet(self):
        # the link was lost and is back: Ethernet's own lease, whose client still runs
        self.link("ath0", "192.168.1.80")
        (self.root / "sys/class/net/eth1").mkdir(parents=True)
        (self.root / "sys/class/net/eth1/carrier").write_text("1\n")
        self.conf.write_text(self.OLD)
        (self.root / "tmp/harmony_active_net_state").write_text("ath0:wifi-fallback:192.168.1.80\n")
        (self.root / "run/udhcpc.eth1.pid").write_text("222\n")
        self.go("start_udhcpc_eth() { echo eth1 >> dhcp; }\nkill() { [ -n \"$2\" ]; }\nPOLLS=3\nrun_monitor")
        self.assertEqual((self.address("eth1"), self.address("ath0")), ("192.168.1.80", ""))
        self.assertFalse((self.root / "dhcp").exists(), "no new lease asked for")

    def test_apply_keeps_a_live_lease(self):
        self.link("ath0")
        self.conf.write_text(self.OLD)
        (self.root / "run/udhcpc.ath0.pid").write_text("111\n")
        self.go("kill() { return 0; }\ndo_apply\nwait")
        self.assertEqual(self.address("ath0"), "192.168.1.50")
        self.assertFalse((self.root / "dhcp").exists(), "no new lease asked for")

    def test_change_to_dhcp_keeps_the_fixed_address_out_of_use(self):
        # the web app leaves the old address in the file: at the next start it took the lease's place
        self.link("eth1")
        self.link("ath0")   # a Pro on Wi-Fi: its Ethernet port has no cable
        (self.root / "sys/class/net/eth1/carrier").write_text("0\n")
        (self.root / "gw").write_text("192.168.1.1 0.0.0.0 UG 0 0 0 ath0\n")
        self.conf.write_text(self.WRONG.replace("static", "dhcp"))
        self.go("do_boot\nPOLLS=10\nrun_monitor")
        self.assertEqual(self.address("ath0"), "192.168.1.50")
        self.assertIn('ETH_IP="192.168.77.50"', self.conf.read_text(), "kept for the form of the web app")

    def test_fixed_address_without_a_gateway_stays_on_wifi(self):
        # no default route there: the monitor must not ask a DHCP server for another address
        self.link("ath0", "192.168.1.70")
        self.conf.write_text(self.NO_GATEWAY)
        self.go("POLLS=20\nrun_monitor")
        self.assertEqual(self.address("ath0"), "192.168.1.70")
        self.assertFalse((self.root / "dhcp").exists(), "a DHCP client was started")
        # a fixed mode without an address runs DHCP (ensure_wifi): asked again as before
        self.link("ath0")
        self.conf.write_text('ETH_MODE="static"\nETH_IP=""\n')
        self.go("start_udhcpc_wifi() { udhcpc -i ath0; }\nPOLLS=20\nrun_monitor")
        self.assertTrue((self.root / "dhcp").exists())

    def test_router_off_keeps_the_lease(self):
        # the access point still works, the router (gateway and DHCP server) answered once and is off
        router = """
ping() { [ -z "$_pinged" ] || return 1; _pinged=1; }
timeout() { shift 3; "$@"; }
udhcpc() { case " $* " in *" -s /bin/true "*) [ -f dhcp_server ] ;; *) echo "$2" >> dhcp; echo 192.168.20.50 > net_ath0 ;; esac; }
start_udhcpc_wifi() { udhcpc -i ath0; }
POLLS=45
run_monitor"""
        self.conf.write_text(self.OLD)
        for server, address in ((False, "192.168.1.50"), (True, "192.168.20.50")):
            with self.subTest(dhcp_server=server):
                self.link("ath0")
                (self.root / "gw").write_text("192.168.1.1 0.0.0.0 UG 0 0 0 ath0\n")
                if server:   # another router took its place: a new lease is needed
                    (self.root / "dhcp_server").write_text("")
                self.go(router)
                self.assertEqual(self.address("ath0"), address)
                self.assertEqual((self.root / "dhcp").exists(), server, "a DHCP client clears the address")

    # the Hub loses power at step $CUT of its writes to ethernet.conf*: before the write when
    # CUT_BEFORE is set, else right after it
    CUTS = r"""
cut_at() {
  case "$*" in *ethernet.conf*) ;; *) command "$@"; return ;; esac
  _step=$((${_step:-0} + 1))
  [ "$_step" != "$CUT" ] || [ -z "$CUT_BEFORE" ] || exit 0
  command "$@"; _rc=$?
  [ "$_step" != "$CUT" ] || exit 0
  return $_rc
}
mv() { cut_at mv "$@"; }
rm() { cut_at rm "$@"; }
"""

    def power_cut(self) -> None:
        shutil.rmtree(self.root / "tmp")
        (self.root / "tmp").mkdir()
        (self.root / "net_eth1").write_text("")
        (self.root / "gw").write_text("")

    def test_two_power_cuts_leave_whole_settings(self):
        self.link("eth1")
        run = "\ndo_boot\nCYCLE=40\nPOLLS=5\nrun_monitor"
        cuts = [(step, before) for step in (1, 2) for before in ("", "1")]
        for first in cuts:
            for second in cuts:
                with self.subTest(first=first, second=second):
                    self.power_cut()
                    self.save(self.WRONG, self.OLD_FIXED)
                    for step, before in (first, second):
                        self.go(self.CUTS + f"CUT={step}\nCUT_BEFORE={before}" + run)
                        self.assertIn(self.conf.read_text(), (self.WRONG, self.OLD_FIXED))
                        self.power_cut()
                    self.go(run)
                    self.assertEqual(self.conf.read_text(), self.OLD_FIXED)
                    self.assertEqual(self.address("eth1"), "192.168.1.60")
                    self.assertFalse(self.prev.exists() or self.trial.exists())

    def test_power_cut_during_the_wait_goes_back(self):
        self.link("eth1")
        self.save(self.WRONG, self.OLD)
        self.go("do_apply\nPOLLS=10\nrun_monitor")
        self.assertEqual(self.conf.read_text(), self.WRONG)
        self.power_cut()
        self.go("do_boot\nPOLLS=1\nrun_monitor")
        self.assert_went_back("eth1", "interrupted", self.OLD, "192.168.1.50")

    def test_api_announces_the_same_time(self):
        source = (REPO_DIR / "payload/source/http_api_network.c").read_text()
        self.assertIn("TRIAL_SECONDS=120\n", self.lib.read_text())
        self.assertIn("#define ETH_TRIAL_SECONDS 120\n", source)

    def test_a_trial_writes_flash_twice(self):
        self.link("eth1")
        for new in (self.WRONG, self.GOOD):
            self.save(new, self.OLD)
            self.go("rm -f writes\n" + self.CUTS.replace("_step=$((", 'echo "$*" >> writes; _step=$((') + "do_apply\nrun_monitor")
            self.assertEqual(len((self.root / "writes").read_text().splitlines()), 2, new)


if __name__ == "__main__":
    unittest.main()
