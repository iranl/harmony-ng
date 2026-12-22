#!/usr/bin/env python3
"""tools/diagnose.py against fake devices (issue #805 section 8.3): USB, the network and SSH are
replaced. What each state of a Hub and a remote is reported as, that a device that does not answer is
left at that, that nothing but reading commands is sent, and every --json line against the contract."""

from __future__ import annotations

import io
import json
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))
import diagnose as dg  # noqa: E402

UsbMode = dg.usb_state.UsbMode
LAN = "192.0.2.10"
STATUS = {"ok": True, "channel": "beta", "channel_value": "beta", "update_available": False, "remote_version": "4.1.0"}
PLUGINS = [{"id": "a", "name": "Lights", "compatible": True}, {"id": "b", "name": "Old one", "compatible": False}]
# what the checks may run on a device: they read
READS = re.compile(r"uname -r; cat |for d in /data |wget -q -T 10 -O - http://127\.0\.0\.1:8089/api/(update-status|plugins)$")


class FakeDevice:
    def __init__(self, answers: dict[str, str], stderr: str = ""):
        self.answers, self.stderr = answers, stderr
        self.asked: list[str] = []
        self.session = self
        self.closed = False

    def run(self, command: str, timeout: float) -> subprocess.CompletedProcess[str]:
        self.asked.append(command)
        if self.stderr:
            return subprocess.CompletedProcess(command, 255, "", self.stderr)
        out = next((v for k, v in self.answers.items() if k in command), "")
        return subprocess.CompletedProcess(command, 0, out, "")

    def close(self) -> None:
        self.closed = True


def hub(**changed: str) -> FakeDevice:
    return FakeDevice({"uname -r": "6.18.2-harmony\n4.1.0\n",
                       "df -k": "/data /dev/ubi0_1 40000 30000 10000 75% /data\n/cache ubi0:cache 5000 4500 500 90% /cache\n",
                       "update-status": json.dumps(STATUS), "api/plugins": json.dumps({"plugins": PLUGINS}), **changed})


class Fake(dg.Diagnosis):
    """No Hub and no remote, until a test says otherwise"""

    def __init__(self, ui):
        super().__init__(ui, None, "/home/someone/.ssh/harmony_owner_ed25519")
        self.wifi: dict[str, str] | None = None
        self.usb = dg.usb_state.UsbState(mode=UsbMode.DISCONNECTED)
        self.hubs: list = []
        self.devices: dict[str, FakeDevice] = {}
        self.rate = dg.link_speed.Speed(900 * 1024, 1000 * 1024)

    def ssh_version(self):
        return "OpenSSH_9.9"

    def hub_wifi(self):
        return self.wifi

    def remote_usb(self):
        return self.usb

    def find_hubs(self):
        return self.hubs

    def port_open(self, ip):
        return ip in self.devices

    def device(self, ip):
        return self.devices[ip]

    def measure(self, device):
        return self.rate


def found(kind: str = dg.hub_discovery.NG, address: str = LAN) -> dg.hub_discovery.FoundHub:
    return dg.hub_discovery.FoundHub(kind, address, "Living Room", "4.1.0")


class Checks(unittest.TestCase):
    def setUp(self):
        self.out = io.StringIO()
        self.fake = Fake(dg.Ui(True, out=self.out, err=io.StringIO()))

    def run_checks(self) -> dict[tuple[str, str], dict]:
        self.assertEqual(dg.diagnose(self.fake.ui, self.fake), 0)
        events = [json.loads(line) for line in self.out.getvalue().splitlines()]
        for e in events:
            self.assertEqual(e.pop("v"), 1)
            self.assertIn(e["type"], ("check", "log", "result"))
        self.assertEqual(events[-1], {"type": "result", "status": "ok", "diagnosed": True})
        checks = [e for e in events if e["type"] == "check"]
        for c in checks:
            self.assertLessEqual({"type", "group", "id", "status", "message", "key"}, set(c))
            self.assertLessEqual(set(c), {"type", "group", "id", "status", "message", "key", "params"})
            self.assertIn(c["group"], ("computer", "hub", "remote"))
            self.assertIn(c["status"], ("ok", "info", "warn", "fail"))
        by_id = {(c["group"], c["id"]): c for c in checks}
        self.assertEqual(len(by_id), len(checks), "one check per id")
        for device in self.fake.devices.values():
            for command in device.asked:
                self.assertRegex(command, READS, "only reads")
        self.log = [e for e in events if e["type"] == "log"]
        return by_id

    def status(self, checks, group: str, cid: str) -> tuple[str, str]:
        c = checks[group, cid]
        return c["status"], c["key"]

    def test_nothing_connected(self):
        checks = self.run_checks()
        self.assertEqual(self.status(checks, "hub", "usb"), ("info", "check.hub_no_usb"))
        self.assertEqual(self.status(checks, "hub", "network"), ("info", "check.no_hubs"))
        self.assertEqual(self.status(checks, "remote", "usb"), ("info", "check.remote_no_usb"))
        self.assertNotIn(("hub", "ssh"), checks)

    def test_the_key_s_folder_is_not_told(self):
        self.assertEqual(self.run_checks()["computer", "ssh_key"]["message"], "SSH key harmony_owner_ed25519")
        self.assertNotIn("someone", self.out.getvalue())

    def test_no_ssh_client(self):
        with mock.patch.object(dg.shutil, "which", lambda tool: None):
            self.assertEqual(self.status(self.run_checks(), "computer", "ssh_client"), ("fail", "check.no_ssh_client"))

    def test_hub_on_the_network(self):
        device = self.fake.devices[LAN] = hub()
        self.fake.hubs = [found()]
        checks = self.run_checks()
        self.assertEqual(self.status(checks, "hub", "ssh"), ("ok", "check.ssh"))
        self.assertEqual(checks["hub", "system"]["message"], "Harmony-NG 4.1.0, Linux 6.18.2-harmony")
        self.assertEqual(self.status(checks, "hub", "space_data")[0], "ok")
        self.assertEqual(self.status(checks, "hub", "space_cache")[0], "warn", "500 KB left")
        self.assertEqual(checks["hub", "channel"]["message"], "Update channel beta: up to date")
        self.assertEqual(checks["hub", "plugins"]["params"], {"names": "Old one"})
        self.assertEqual(self.status(checks, "hub", "speed"), ("ok", "check.speed"))
        self.assertTrue(device.closed)

    def test_a_slow_network_is_not_blamed_on_a_cable(self):
        self.fake.devices[LAN], self.fake.hubs = hub(), [found()]
        self.fake.rate = dg.link_speed.Speed(20 * 1024, 20 * 1024)
        self.assertEqual(self.status(self.run_checks(), "hub", "speed"), ("ok", "check.speed"))

    def test_hub_whose_services_do_not_answer(self):
        self.fake.devices[LAN], self.fake.hubs = hub(**{"update-status": "", "api/plugins": ""}), [found()]
        checks = self.run_checks()
        self.assertEqual(self.status(checks, "hub", "channel"), ("info", "check.no_api"))
        self.assertNotIn(("hub", "plugins"), checks)

    def test_hub_with_an_update(self):
        status = json.dumps({**STATUS, "update_available": True})
        self.fake.devices[LAN], self.fake.hubs = hub(**{"update-status": status}), [found()]
        self.assertEqual(self.run_checks()["hub", "channel"]["key"], "check.channel_update")

    def test_stock_hub_not_opened_yet(self):
        self.fake.hubs = [found(dg.hub_discovery.STOCK)]
        self.assertEqual(self.status(self.run_checks(), "hub", "ssh"), ("warn", "check.ssh_silent"))

    def test_hub_on_usb_comes_before_the_others(self):
        self.fake.wifi = {"firmware": "harmony-ng", "password": "hunter2", "ip_address": "0.0.0.0"}
        self.fake.hubs = [found()]
        self.fake.devices = {dg.HUB_USB: hub(), LAN: hub()}
        self.fake.rate = dg.link_speed.Speed(20 * 1024, 21 * 1024)
        checks = self.run_checks()
        self.assertEqual(self.status(checks, "hub", "usb"), ("ok", "check.hub_usb_ng"))
        self.assertEqual(self.fake.devices[LAN].asked, [])
        self.assertEqual(self.status(checks, "hub", "speed"), ("warn", "check.speed_slow"))
        self.assertNotIn("hunter2", self.out.getvalue())

    def test_an_address_given_wins(self):
        self.fake.hub_ip = "192.0.2.99"
        self.fake.hubs, self.fake.devices = [found()], {LAN: hub(), "192.0.2.99": hub()}
        self.run_checks()
        self.assertEqual(self.fake.devices[LAN].asked, [])

    def test_login_refused_and_key_changed(self):
        for stderr, key in (("Permission denied (publickey).", "check.ssh_refused"),
                            ("Host key verification failed.", "check.ssh_key_changed")):
            with self.subTest(key):
                self.setUp()
                self.fake.hubs, self.fake.devices = [found()], {LAN: FakeDevice({}, stderr)}
                checks = self.run_checks()
                self.assertEqual(self.status(checks, "hub", "ssh"), ("fail", key))
                self.assertNotIn(("hub", "speed"), checks)

    def test_a_login_that_times_out_is_not_a_refused_key(self):
        busy = FakeDevice({}, "Connection timed out during banner exchange")   # ssh's ConnectTimeout
        slow = FakeDevice({})                                                  # SSH_WAIT
        slow.run = mock.Mock(side_effect=subprocess.TimeoutExpired("uname -r", dg.SSH_WAIT))
        for name, device in (("ssh", busy), ("command", slow)):
            with self.subTest(name):
                self.setUp()
                self.fake.usb = dg.usb_state.UsbState(mode=UsbMode.USB_ETHERNET, ssh_reachable=True)
                self.fake.devices[dg.REMOTE_USB] = device
                checks = self.run_checks()
                self.assertEqual(self.status(checks, "remote", "ssh"), ("warn", "check.ssh_timeout"))
                self.assertNotIn(("remote", "speed"), checks)
                self.assertTrue(device.closed)

    def test_remote_states(self):
        state = dg.usb_state.UsbState
        for usb, cid, want in (
                (state(mode=UsbMode.USB_HID, fw_version="4.15.330"), "usb", ("ok", "check.remote_hid")),
                (state(mode=UsbMode.DRIVER_ERROR), "usb", ("fail", "check.remote_driver")),
                (state(mode=UsbMode.USB_ETHERNET, ip_address="169.254.1.2", needs_address=True), "address",
                 ("warn", "check.remote_address")),
                (state(mode=UsbMode.USB_ETHERNET, ip_address="192.168.2.2", ip_valid=True), "address",
                 ("ok", "check.address"))):
            with self.subTest(want[1]):
                self.setUp()
                self.fake.usb = usb
                self.assertEqual(self.status(self.run_checks(), "remote", cid), want)

    def test_remote_that_answers(self):
        self.fake.usb = dg.usb_state.UsbState(mode=UsbMode.USB_ETHERNET, ssh_reachable=True)
        self.fake.devices[dg.REMOTE_USB] = FakeDevice({"uname -r": "2.6.37-ge384483\n", "df -k": ""})
        self.fake.rate = None
        checks = self.run_checks()
        self.assertEqual(self.status(checks, "remote", "system"), ("info", "check.kernel"))
        self.assertEqual(self.status(checks, "remote", "speed"), ("warn", "check.no_speed"))
        self.assertNotIn(("remote", "channel"), checks)

    def test_a_stop_ends_with_its_result(self):
        with mock.patch.object(self.fake, "find_hubs", side_effect=KeyboardInterrupt):
            self.assertEqual(dg.diagnose(self.fake.ui, self.fake), 2)
        self.assertEqual(json.loads(self.out.getvalue().splitlines()[-1]),
                         {"v": 1, "type": "result", "status": "cancelled"})

    def test_plain_text(self):
        out = io.StringIO()
        fake = Fake(dg.Ui(False, out=out))
        self.assertEqual(dg.diagnose(fake.ui, fake), 0)
        self.assertIn("[info] hub: No Hub on USB", out.getvalue())


class Space(unittest.TestCase):
    def test_the_command_needs_nothing_but_df(self):
        """In a shell whose PATH has only df: the stock BusyBox has no tail (nor head)"""
        with tempfile.TemporaryDirectory() as folder:
            df = pathlib.Path(folder, "df")
            df.write_text("#!/bin/sh\necho 'Filesystem 1K-blocks Used Available Use% Mounted on'\n"
                          "echo '/dev/a_long_device_name'\necho \"  40000 30000 10000 75% $2\"\n")
            df.chmod(0o755)
            res = subprocess.run(["/bin/sh", "-c", dg.SPACE.format(more="/cache")], env={"PATH": folder},
                                 capture_output=True, text=True, timeout=10)
        self.assertEqual((dg.free_space(res.stdout), res.stderr), ([("/data", 10000), ("/cache", 10000)], ""))

    def test_df_lines(self):
        self.assertEqual(dg.free_space("/data ubi0:data 40000 30000 10000 75% /mnt/data\n/cache \njunk\n"
                                       "/x 40000 30000 77 75% /x"),   # a long device name wraps df's line
                         [("/data", 10000), ("/x", 77)])


if __name__ == "__main__":
    unittest.main()
