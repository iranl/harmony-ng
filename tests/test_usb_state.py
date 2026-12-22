#!/usr/bin/env python3
"""Unit tests for tools/usb_state.py."""

from __future__ import annotations

import pathlib
import sys
import unittest
from unittest.mock import MagicMock, patch

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools.usb_state import (
    UsbMode,
    UsbState,
    detect_remote_usb_state,
    print_usb_state_banner,
    require_firmware_or_exit,
)


class TestUsbState(unittest.TestCase):
    def test_state_defaults(self):
        s = UsbState(mode=UsbMode.DISCONNECTED)
        self.assertEqual(s.mode, UsbMode.DISCONNECTED)
        self.assertFalse(s.ip_valid)
        self.assertTrue(s.driver_ok)
        self.assertFalse(s.http_reachable)
        self.assertFalse(s.ssh_reachable)

    def test_banner_printing(self):
        """Ensure banner formatting executes without exception across all states."""
        for mode in [UsbMode.USB_HID, UsbMode.USB_ETHERNET, UsbMode.DRIVER_ERROR, UsbMode.DISCONNECTED]:
            s = UsbState(
                mode=mode,
                pid=0xC12B,
                description="Test Remote",
                adapter_name="Ethernet 2",
                ip_address="192.168.2.2" if mode == UsbMode.USB_ETHERNET else "169.254.1.1",
                ip_valid=(mode == UsbMode.USB_ETHERNET),
                driver_ok=(mode != UsbMode.DRIVER_ERROR),
                error_code=28 if mode == UsbMode.DRIVER_ERROR else None,
                error_details="Code 28 missing driver" if mode == UsbMode.DRIVER_ERROR else None,
                fw_version="4.15.330",
                fw_skin=111,
                fw_latest="4.15.330",
                fw_up_to_date=True,
                remediation_cmd="Set-StaticIP" if not (mode == UsbMode.USB_ETHERNET) else None,
            )
            print_usb_state_banner(s, label=f"TEST BANNER {mode}")

    def test_require_firmware_success(self):
        mock_hid = MagicMock()
        mock_hid.get_sysinfo.return_value = {
            "sw_version": "4.15.330",
            "skin": "111",
        }
        fw, skin = require_firmware_or_exit(mock_hid)
        self.assertEqual(fw, "4.15.330")
        self.assertEqual(skin, 111)

    def test_require_firmware_fw_ver_and_hex_skin(self):
        mock_hid = MagicMock()
        mock_hid.get_sysinfo.return_value = {
            "fw_ver": "4.15.330",
            "skin": "0x6f",
        }
        fw, skin = require_firmware_or_exit(mock_hid)
        self.assertEqual(fw, "4.15.330")
        self.assertEqual(skin, 111)  # 0x6f == 111


    def test_require_firmware_fallback_read(self):
        mock_hid = MagicMock()
        mock_hid.get_sysinfo.return_value = {}
        mock_hid.read_file.return_value = b"sw_version,4.15.260\nskin,116\n"

        fw, skin = require_firmware_or_exit(mock_hid, skin_default=116)
        self.assertEqual(fw, "4.15.260")
        self.assertEqual(skin, 116)

    def test_require_firmware_failure_aborts(self):
        mock_hid = MagicMock()
        mock_hid.get_sysinfo.return_value = {}
        mock_hid.read_file.return_value = b""

        with self.assertRaises(SystemExit) as cm:
            require_firmware_or_exit(mock_hid)
        self.assertEqual(cm.exception.code, 1)

    @patch("tools.harmony_hid.HarmonyHid.open", return_value=False)
    @patch("tools.usb_state._query_windows_state")
    @patch("tools.usb_state.probe_tcp")
    def test_windows_driver_error_detection(self, mock_tcp, mock_win, mock_hid_open):
        mock_tcp.return_value = False
        mock_win.return_value = (
            None,
            {
                "FriendlyName": "CDC Composite Gadget",
                "InstanceId": "USB\\VID_0525&PID_A4A2\\12345",
                "Status": "Error",
                "Problem": "CM_PROB_FAILED_INSTALL",
            },
            [],
            [],
        )

        with patch("sys.platform", "win32"):
            state = detect_remote_usb_state(check_firmware=False)
            self.assertEqual(state.mode, UsbMode.DRIVER_ERROR)
            self.assertFalse(state.driver_ok)
            self.assertEqual(state.error_code, 28)

    @patch("tools.harmony_hid.HarmonyHid.open", return_value=False)
    @patch("tools.usb_state._query_windows_state")
    @patch("tools.usb_state.probe_tcp")
    def test_windows_ip_remediation_detection(self, mock_tcp, mock_win, mock_hid_open):
        mock_tcp.return_value = False
        mock_win.return_value = (
            None,
            {
                "FriendlyName": "Remote NDIS Compatible Device",
                "InstanceId": "USB\\VID_0525&PID_A4A2\\12345",
                "Status": "OK",
                "Problem": "CM_PROB_NONE",
            },
            [{"Name": "Ethernet 3", "InterfaceDescription": "Remote NDIS Compatible Device"}],
            [{"InterfaceAlias": "Ethernet 3", "IPAddress": "169.254.12.34"}],
        )

        with patch("sys.platform", "win32"):
            state = detect_remote_usb_state(check_firmware=False)
            self.assertEqual(state.mode, UsbMode.USB_ETHERNET)
            self.assertTrue(state.driver_ok)
            self.assertFalse(state.ip_valid)
            self.assertIn("192.168.2.2", state.remediation_cmd)
            self.assertIn("Ethernet 3", state.remediation_cmd)
            self.assertNotIn("DefaultGateway", state.remediation_cmd)

    @patch("tools.harmony_hid.HarmonyHid.open", return_value=False)
    @patch("tools.usb_state._query_windows_state")
    @patch("tools.usb_state.probe_tcp")
    def test_windows_serial_port_trap_detection(self, mock_tcp, mock_win, mock_hid_open):
        mock_tcp.return_value = False
        mock_win.return_value = (
            None,
            {
                "FriendlyName": "USB Serial Device (COM12)",
                "InstanceId": "USB\\VID_0525&PID_A4A2\\6&3878EF1F&0&4",
                "Status": "OK",
                "Class": "Ports",
                "Problem": "CM_PROB_NONE",
            },
            [],
            [],
        )

        with patch("sys.platform", "win32"):
            state = detect_remote_usb_state(check_firmware=False)
            self.assertEqual(state.mode, UsbMode.DRIVER_ERROR)
            self.assertFalse(state.driver_ok)
            self.assertEqual(state.error_code, 28)
            self.assertIn("setup_remote_driver.ps1", state.remediation_cmd)
            self.assertIn("USB Serial", state.error_details)


class TestMacosNetworkDetection(unittest.TestCase):
    @patch("tools.usb_state.probe_tcp", return_value=False)
    def test_macos_detects_harmony_remote_and_formats_remediation(self, _mock_probe):
        from subprocess import CompletedProcess
        from tools import usb_state

        def fake_run(cmd, **_kwargs):
            if cmd[:2] == ["networksetup", "-listallnetworkservices"]:
                return CompletedProcess(cmd, 0, "Wi-Fi\nHarmony Remote\n", "")
            if cmd[:2] == ["networksetup", "-getinfo"]:
                return CompletedProcess(cmd, 0, "DHCP Configuration\nIP address: 169.254.1.10\n", "")
            raise AssertionError(f"unexpected cmd: {cmd}")

        with patch("sys.platform", "darwin"), patch.object(usb_state.subprocess, "run", side_effect=fake_run):
            state = detect_remote_usb_state(check_firmware=False)
            self.assertEqual(state.mode, UsbMode.USB_ETHERNET)
            self.assertEqual(state.adapter_name, "Harmony Remote")
            self.assertFalse(state.ip_valid)
            self.assertIn('"Harmony Remote"', state.remediation_cmd)

    def test_macos_detects_stock_rndis_gadget_with_valid_ip(self):
        from subprocess import CompletedProcess
        from tools import usb_state

        def fake_run(cmd, **_kwargs):
            if cmd[:2] == ["networksetup", "-listallnetworkservices"]:
                return CompletedProcess(cmd, 0, "Wi-Fi\nRNDIS/Ethernet Gadget\n", "")
            if cmd[:2] == ["networksetup", "-getinfo"]:
                return CompletedProcess(cmd, 0, "Manual Configuration\nIP address: 192.168.2.2\n", "")
            raise AssertionError(f"unexpected cmd: {cmd}")

        with patch.object(usb_state.subprocess, "run", side_effect=fake_run):
            name, ip, ok = usb_state._query_macos_network()
            self.assertEqual((name, ip, ok), ("RNDIS/Ethernet Gadget", "192.168.2.2", True))

    def test_macos_prefers_active_service_over_remembered_stale_service(self):
        from subprocess import CompletedProcess
        from tools import usb_state

        def fake_run(cmd, **_kwargs):
            if cmd[:2] == ["networksetup", "-listallnetworkservices"]:
                return CompletedProcess(cmd, 0, "Wi-Fi\nRNDIS/Ethernet Gadget\nHarmony Remote\n", "")
            if cmd[:2] == ["networksetup", "-getinfo"]:
                if cmd[2] == "RNDIS/Ethernet Gadget":
                    return CompletedProcess(cmd, 0, "DHCP Configuration\n", "")
                if cmd[2] == "Harmony Remote":
                    return CompletedProcess(cmd, 0, "DHCP Configuration\nIP address: 192.168.2.2\n", "")
            raise AssertionError(f"unexpected cmd: {cmd}")

        with patch.object(usb_state.subprocess, "run", side_effect=fake_run):
            name, ip, ok = usb_state._query_macos_network()
            self.assertEqual((name, ip, ok), ("Harmony Remote", "192.168.2.2", True))


if __name__ == "__main__":
    unittest.main()
