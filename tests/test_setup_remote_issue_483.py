#!/usr/bin/env python3
"""Tests for issue #483:
1. TCP probes to 192.168.2.1 must verify the local socket address is in 192.168.2.0/24.
2. DRIVER_ERROR must stop before SSH wait/backup and name tools/setup_remote_driver.ps1,
   including after reboot in --step 1 (offering the Windows driver installer).
3. 'REMOTE IS PERMANENTLY ROOTED' is only printed after an SSH login succeeds.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import usb_state  # noqa: E402


def load_setup_remote():
    spec = importlib.util.spec_from_file_location("setup_remote_483", REPO_DIR / "remote" / "setup_remote.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class FakeSocket:
    def __init__(self, local_ip: str):
        self.local_ip = local_ip
        self.closed = False

    def settimeout(self, _timeout: float) -> None:
        pass

    def connect(self, _addr) -> None:
        pass

    def getsockname(self) -> tuple[str, int]:
        return (self.local_ip, 54321)

    def close(self) -> None:
        self.closed = True


class ProbeTcpRouteTests(unittest.TestCase):
    def test_usb_state_probe_tcp_rejects_non_usb_route(self):
        with mock.patch.object(usb_state.socket, "socket", return_value=FakeSocket("192.168.1.50")):
            self.assertFalse(usb_state.probe_tcp("192.168.2.1", 22))

    def test_usb_state_probe_tcp_accepts_usb_route(self):
        with mock.patch.object(usb_state.socket, "socket", return_value=FakeSocket("192.168.2.2")):
            self.assertTrue(usb_state.probe_tcp("192.168.2.1", 22))

    def test_setup_remote_probe_tcp_rejects_non_usb_route_and_reports(self):
        mod = load_setup_remote()
        out = io.StringIO()
        with mock.patch.object(usb_state.socket, "socket", return_value=FakeSocket("192.168.1.50")), \
             contextlib.redirect_stdout(out):
            ok = mod.probe_tcp("192.168.2.1", 22)
        self.assertFalse(ok)
        self.assertIn("192.168.1.50", out.getvalue())
        self.assertIn("192.168.2.0/24", out.getvalue())

    def test_setup_remote_probe_remote_rejects_non_usb_route(self):
        mod = load_setup_remote()
        out = io.StringIO()
        with mock.patch.object(usb_state.socket, "socket", return_value=FakeSocket("192.168.1.50")), \
             contextlib.redirect_stdout(out):
            ok = mod.probe_remote("192.168.2.1", 8088)
        self.assertFalse(ok)
        self.assertIn("192.168.1.50", out.getvalue())

    def test_wait_for_ssh_rejects_non_usb_route_and_warns_once(self):
        mod = load_setup_remote()
        out = io.StringIO()
        t_vals = iter([0.0, 0.1, 0.5, 1.5])
        with mock.patch.object(usb_state.socket, "socket", side_effect=lambda: FakeSocket("192.168.1.50")), \
             mock.patch.object(mod.time, "time", side_effect=lambda: next(t_vals, 2.0)), \
             mock.patch.object(mod.time, "sleep", lambda _s: None), \
             contextlib.redirect_stdout(out):
            ok = mod.wait_for_ssh("192.168.2.1", 22, timeout_s=1)
        self.assertFalse(ok)
        self.assertEqual(out.getvalue().count("192.168.1.50"), 1)

    def test_setup_remote_probe_tcp_accepts_usb_route(self):
        mod = load_setup_remote()
        with mock.patch.object(usb_state.socket, "socket", return_value=FakeSocket("192.168.2.2")):
            self.assertTrue(mod.probe_tcp("192.168.2.1", 22))


class DriverErrorAndSshVerifyTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.tmp.name)
        env = mock.patch.dict(os.environ, {"HARMONY_KNOWN_HOSTS": str(self.base / "known_hosts")})
        env.start()
        self.addCleanup(env.stop)
        self.mod = load_setup_remote()
        self.key = self.base / "harmony_owner_test"
        self.key.write_text("private\n")
        (self.base / "harmony_owner_test.pub").write_text("ssh-ed25519 AAAAtest user@test\n")

    def tearDown(self):
        self.tmp.cleanup()

    def _run_main(self, argv: list[str], patches: list) -> tuple[int, str]:
        out = io.StringIO()
        code = 0
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(sys, "argv", ["setup_remote.py", "--key", str(self.key), *argv]))
            stack.enter_context(mock.patch.object(self.mod.pathlib.Path, "home", lambda: self.base))
            stack.enter_context(mock.patch.object(self.mod, "print_usb_state_banner", lambda *a, **k: None))
            for p in patches:
                stack.enter_context(p)
            stack.enter_context(contextlib.redirect_stdout(out))
            try:
                self.mod.main()
            except SystemExit as e:
                code = int(e.code or 0)
        return code, out.getvalue()

    def test_backup_stops_on_driver_error(self):
        mod = self.mod
        driver_err = mod.UsbState(mode=mod.UsbMode.DRIVER_ERROR, driver_ok=False)
        probe = mock.MagicMock(side_effect=AssertionError("probe_tcp should not be called"))
        backup = mock.MagicMock(side_effect=AssertionError("backup_remote should not be called"))
        code, out = self._run_main(
            ["--backup"],
            [
                mock.patch.object(mod, "detect_remote_usb_state", return_value=driver_err),
                mock.patch.object(mod, "probe_tcp", probe),
                mock.patch.object(mod, "backup_remote", backup),
            ],
        )
        self.assertNotEqual(code, 0)
        self.assertIn("tools/setup_remote_driver.ps1", out)

    def test_step2_stops_on_driver_error(self):
        mod = self.mod
        driver_err = mod.UsbState(mode=mod.UsbMode.DRIVER_ERROR, driver_ok=False)
        probe = mock.MagicMock(side_effect=AssertionError("probe_remote should not be called"))
        code, out = self._run_main(
            ["--step", "2"],
            [
                mock.patch.object(mod, "detect_remote_usb_state", return_value=driver_err),
                mock.patch.object(mod, "probe_remote", probe),
            ],
        )
        self.assertNotEqual(code, 0)
        self.assertIn("tools/setup_remote_driver.ps1", out)

    def test_step1_offers_driver_install_and_stops_on_driver_error(self):
        mod = self.mod
        hid_state = mod.UsbState(mode=mod.UsbMode.USB_HID)
        driver_err = mod.UsbState(mode=mod.UsbMode.DRIVER_ERROR, driver_ok=False)
        wait_ssh = mock.MagicMock(side_effect=AssertionError("wait_for_ssh should not be called"))
        backup = mock.MagicMock(side_effect=AssertionError("backup_remote should not be called"))
        fix_driver = mock.MagicMock(return_value=True)
        calls = iter([hid_state, driver_err])
        t_now = [0.0]

        def fake_time():
            return t_now[0]

        def fake_sleep(secs):
            t_now[0] += secs

        code, out = self._run_main(
            ["--step", "1"],
            [
                mock.patch.object(mod.sys, "platform", "win32"),
                mock.patch.object(mod.time, "time", side_effect=fake_time),
                mock.patch.object(mod.time, "sleep", side_effect=fake_sleep),
                mock.patch.object(mod, "detect_remote_usb_state", side_effect=lambda **_k: next(calls, driver_err)),
                mock.patch.object(mod, "step1_enable_usb_debug", return_value=True),
                mock.patch.object(mod, "check_and_fix_windows_driver", fix_driver),
                mock.patch.object(mod, "wait_for_ssh", wait_ssh),
                mock.patch.object(mod, "backup_remote", backup),
            ],
        )
        self.assertNotEqual(code, 0)
        fix_driver.assert_called_once()
        self.assertIn("tools/setup_remote_driver.ps1", out)
        self.assertNotIn("REMOTE IS PERMANENTLY ROOTED", out)

    def test_step1_recovers_when_adapter_comes_up_after_driver_script(self):
        mod = self.mod
        hid_state = mod.UsbState(mode=mod.UsbMode.USB_HID)
        driver_err = mod.UsbState(mode=mod.UsbMode.DRIVER_ERROR, driver_ok=False)
        eth_state = mod.UsbState(mode=mod.UsbMode.USB_ETHERNET, ip_valid=True)
        ok_ssh = subprocess.CompletedProcess(["ssh"], 0, "", "")
        fix_driver = mock.MagicMock(return_value=True)
        # pre_state=hid, transition=driver_err -> settle still driver_err -> driver script -> driver_err once -> eth_state -> post_state=eth_state
        states = iter([hid_state] + [driver_err] * 14 + [driver_err, eth_state, eth_state])
        t_now = [0.0]

        def fake_sleep(secs):
            t_now[0] += secs

        code, out = self._run_main(
            ["--step", "1", "--no-backup", "--no-backup-without-rollback"],
            [
                mock.patch.object(mod.sys, "platform", "win32"),
                mock.patch.object(mod.time, "time", side_effect=lambda: t_now[0]),
                mock.patch.object(mod.time, "sleep", side_effect=fake_sleep),
                mock.patch.object(mod, "detect_remote_usb_state", side_effect=lambda **_k: next(states, eth_state)),
                mock.patch.object(mod, "step1_enable_usb_debug", return_value=True),
                mock.patch.object(mod, "check_and_fix_windows_driver", fix_driver),
                mock.patch.object(mod, "wait_for_ssh", return_value=True),
                mock.patch.object(mod.subprocess, "run", return_value=ok_ssh),
            ],
        )
        self.assertEqual(code, 0)
        fix_driver.assert_called_once()
        self.assertIn("REMOTE IS PERMANENTLY ROOTED", out)

    def test_step1_does_not_report_rooted_when_ssh_login_fails(self):
        mod = self.mod
        hid_state = mod.UsbState(mode=mod.UsbMode.USB_HID)
        eth_state = mod.UsbState(mode=mod.UsbMode.USB_ETHERNET, ip_valid=True)
        backup = mock.MagicMock(side_effect=AssertionError("backup_remote should not be called when SSH login fails"))
        failed_ssh = subprocess.CompletedProcess(["ssh"], 255, "", "root@192.168.2.1: Permission denied (publickey,password).\n")
        code, out = self._run_main(
            ["--step", "1"],
            [
                mock.patch.object(mod, "detect_remote_usb_state", side_effect=[hid_state, eth_state]),
                mock.patch.object(mod, "step1_enable_usb_debug", return_value=True),
                mock.patch.object(mod, "wait_for_ssh", return_value=True),
                mock.patch.object(mod.subprocess, "run", return_value=failed_ssh),
                mock.patch.object(mod, "backup_remote", backup),
            ],
        )
        self.assertNotEqual(code, 0)
        self.assertNotIn("REMOTE IS PERMANENTLY ROOTED", out)

    def test_step1_reports_rooted_when_ssh_login_succeeds(self):
        mod = self.mod
        hid_state = mod.UsbState(mode=mod.UsbMode.USB_HID)
        eth_state = mod.UsbState(mode=mod.UsbMode.USB_ETHERNET, ip_valid=True)
        ok_ssh = subprocess.CompletedProcess(["ssh"], 0, "", "")
        code, out = self._run_main(
            ["--step", "1", "--no-backup", "--no-backup-without-rollback"],
            [
                mock.patch.object(mod, "detect_remote_usb_state", side_effect=[hid_state, eth_state, eth_state]),
                mock.patch.object(mod, "step1_enable_usb_debug", return_value=True),
                mock.patch.object(mod, "wait_for_ssh", return_value=True),
                mock.patch.object(mod.subprocess, "run", return_value=ok_ssh),
            ],
        )
        self.assertEqual(code, 0)
        self.assertIn("REMOTE IS PERMANENTLY ROOTED", out)


if __name__ == "__main__":
    unittest.main(verbosity=2)
