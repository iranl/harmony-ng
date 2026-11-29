#!/usr/bin/env python3
"""build/deploy_hub.py must start the Hub services again when it ends after stopping them.

The deployer runs in-process with its ssh commands recorded (no network), uploads
reported as done, and npm replaced: a failed web UI build and a missing npm both end
the deployment after the services were stopped. The services must then be started again.
When pidof finds no service at the end, the run must not report success. After the stop,
the files of the removed recovery access point are deleted and no hub_portal or hub_dhcpd
link is made. With --reboot and the Hub's incomplete-kernel mark the services restart instead.
A --webui-only deploy restarts nothing (hub_daemon reads /cache/www at each request): a
restart there took the Hub off the network. After a restart only a new hub_daemon (a PID not
running before it) counts as the services being back.
"""

from __future__ import annotations

import contextlib
import io
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "build"))

import deploy_hub  # noqa: E402


class DeployHubRestart(unittest.TestCase):
    def make(self, pidof: str = "101 102 103", ui: str = "new", reboot: bool = False, incomplete: bool = False):
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", ui_choice=ui, no_backup=True,
                                   reboot_hub=reboot)
        self.ssh: list[str] = []

        def fake_ssh(cmd: str) -> subprocess.CompletedProcess[str]:
            self.ssh.append(cmd)
            if cmd == "uname -m":
                return subprocess.CompletedProcess(cmd, 0, "mips\n", "")
            if cmd == "uname -r":
                return subprocess.CompletedProcess(cmd, 0, "6.18.65-harmony\n", "")
            if cmd.startswith("pidof"):
                return subprocess.CompletedProcess(cmd, 0, pidof, "")
            if "devices.json ] && echo 1" in cmd:
                return subprocess.CompletedProcess(cmd, 0, "1\n", "")
            if "harmony_kernel_incomplete" in cmd:
                return subprocess.CompletedProcess(cmd, 0 if incomplete else 1, "incomplete\n" if incomplete else "", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.run_ssh = fake_ssh
        d.deploy_file_if_changed = lambda *a, **k: True
        # Repository layout with the web UI built from frontend/
        d.www_dir = d.repo_root / "payload" / "www"
        # The core binaries a deploy needs (payload/bin is empty in a clean checkout)
        bins = tempfile.TemporaryDirectory()
        self.addCleanup(bins.cleanup)
        d.bin_dir = pathlib.Path(bins.name)
        for b in deploy_hub.REQUIRED_HUB_BINARIES:
            (d.bin_dir / b).write_bytes(b"")
        return d

    def stopped_then_started(self) -> tuple[bool, bool]:
        stop = next((i for i, c in enumerate(self.ssh) if "init.sh stop" in c and "touch /tmp/harmony_stop" in c), None)
        start = next((i for i, c in enumerate(self.ssh) if "rm -f /tmp/harmony_stop" in c and "init.sh restart" in c), None)
        return stop is not None, start is not None and stop is not None and start > stop

    def run_deploy(self, d, npm) -> tuple[object, str]:
        def fake_run(cmd, *args, **kwargs):
            if cmd and cmd[0] in ("npm", "npm.cmd"):
                return npm(cmd)
            if cmd and cmd[0] in ("scp", "ssh"):
                return subprocess.CompletedProcess(cmd, 0, "", "")
            # nothing else runs for real (no firmware download, no theme build)
            return subprocess.CompletedProcess(cmd, 1, "", "not run in this test")

        out = io.StringIO()
        result: object = None
        with mock.patch.object(deploy_hub.subprocess, "run", side_effect=fake_run), \
             mock.patch.object(deploy_hub.shutil, "which", return_value=None), \
             mock.patch.object(deploy_hub.time, "sleep", lambda s: None), \
             mock.patch("builtins.input", return_value="n"), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            try:
                result = d.deploy()
            except Exception as e:  # noqa: BLE001
                result = e
        return result, out.getvalue()

    def test_webui_build_fails(self):
        d = self.make()
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 1, "", ""))
        self.assertFalse(result is True, out)
        stopped, started = self.stopped_then_started()
        self.assertTrue(stopped, "precondition: the services were stopped")
        self.assertTrue(started, "services left stopped after a failed web UI build")

    def test_npm_missing(self):
        d = self.make()

        def no_npm(cmd):
            raise FileNotFoundError(2, "No such file or directory", "npm")

        result, out = self.run_deploy(d, no_npm)
        self.assertFalse(result is True, out)
        stopped, started = self.stopped_then_started()
        self.assertTrue(stopped)
        self.assertTrue(started, "services left stopped when npm is missing")

    def test_no_service_running_is_not_success(self):
        d = self.make(pidof="", ui="legacy")
        d.www_dir = REPO_DIR / "nonexistent_www"  # no web UI build or upload in this case
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertIsNot(result, True, out)
        self.assertNotIn("Services started", out)


    def test_reboot_with_an_incomplete_kernel_restarts_the_services(self):
        """--reboot while the Hub's last update left the kernel partition incomplete: safe_reboot.sh
        would refuse with the services stopped; the deploy says why and restarts them"""
        d = self.make(ui="legacy", reboot=True, incomplete=True)
        d.www_dir = REPO_DIR / "nonexistent_www"
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertFalse(any("safe_reboot.sh) " in c or "&& /data/harmony/safe_reboot.sh" in c for c in self.ssh), self.ssh)
        self.assertTrue(self.stopped_then_started()[1], "the services were not started again")
        self.assertIn("kernel partition is incomplete", out)
        self.assertNotIn("rebooting safely", out)
        # without the mark --reboot reboots as before
        d = self.make(ui="legacy", reboot=True, incomplete=False)
        d.www_dir = REPO_DIR / "nonexistent_www"
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertTrue(any("&& /data/harmony/safe_reboot.sh" in c for c in self.ssh), self.ssh)

    def test_missing_core_binary_refused(self):
        """A deploy without hub_rf (or another core binary) changes nothing; --webui-only needs none"""
        for dry in (False, True):
            d = self.make()
            d.dry_run = dry
            (d.bin_dir / "hub_rf").unlink()
            result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
            self.assertIs(result, False, out)
            self.assertIn("hub_rf", out)
            self.assertFalse(self.stopped_then_started()[0], "nothing may be stopped")
        d = self.make()
        d.webui_only = True
        for b in deploy_hub.REQUIRED_HUB_BINARIES:
            (d.bin_dir / b).unlink()
        _, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertNotIn("Hub binaries missing", out)

    def test_bundle_rescue_busybox_from_tools_bin(self):
        """A release bundle has the static BusyBox in tools/bin only (release.yml): the deploy
        puts it in /cache/kernel6 from there"""
        d = self.make(ui="legacy")
        d.www_dir = REPO_DIR / "nonexistent_www"
        bundle = tempfile.TemporaryDirectory()
        self.addCleanup(bundle.cleanup)
        d.bundle_layout = True
        d.script_dir = pathlib.Path(bundle.name)
        (d.script_dir / "tools" / "bin").mkdir(parents=True)
        bb = d.script_dir / "tools" / "bin" / "busybox"
        bb.write_bytes(b"static")
        pushed = []
        d.deploy_file_if_changed = lambda src, dst, *a, **k: pushed.append((pathlib.Path(src), dst)) or True
        self.assertFalse((d.bin_dir / "busybox").exists(), "precondition: bin/ has no busybox")
        self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertIn((bb, "/cache/kernel6/busybox"), pushed)

    def test_recovery_ap_leftovers_removed_after_the_stop(self):
        d = self.make(ui="legacy")
        d.www_dir = REPO_DIR / "nonexistent_www"
        self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        stop = next((i for i, c in enumerate(self.ssh) if "init.sh stop" in c and "touch /tmp/harmony_stop" in c), None)
        clean = next((i for i, c in enumerate(self.ssh) if c == deploy_hub.RECOVERY_AP_CLEANUP), None)
        self.assertIsNotNone(stop, "precondition: the services were stopped")
        self.assertIsNotNone(clean, "the recovery access point files of an older release were not removed")
        self.assertGreater(clean, stop)
        links = [c for c in self.ssh if "ln -sf /data/harmony/bin/hub_util" in c]
        self.assertTrue(links, "precondition: the hub_util links were made")
        for c in links:
            self.assertNotIn("hub_portal", c)
            self.assertNotIn("hub_dhcpd", c)

    def test_webui_only_restarts_nothing(self):
        d = self.make(ui="legacy")
        d.webui_only = True
        d.www_dir = REPO_DIR / "nonexistent_www"
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertIs(result, True, out)
        for c in self.ssh:
            self.assertNotIn("init.sh restart", c, "a web UI deploy restarted the services")
            self.assertNotIn("init.sh stop", c, "a web UI deploy stopped the services")
            self.assertNotIn("safe_reboot", c)
        self.assertIn(deploy_hub.HubDeployer.FLUSH_CMD, self.ssh, "the flash was not flushed")
        self.assertIn("no restart", out)

    def test_webui_only_dry_run_says_no_restart(self):
        d = self.make(ui="legacy")
        d.webui_only = True
        d.dry_run = True
        d.www_dir = REPO_DIR / "nonexistent_www"
        _, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertIn("no service restart", out)
        self.assertNotIn("restart hub services", out)

    def test_old_daemon_pids_do_not_count_as_restarted(self):
        """pidof still showing the PIDs from before the restart is not a restart"""
        d = self.make()
        seq = iter(["5 6 7", "5", "5", "", "", "42", "42 43 44"])

        def fake_ssh(cmd):
            self.ssh.append(cmd)
            return subprocess.CompletedProcess(cmd, 0, next(seq) if cmd.startswith("pidof") else "", "")

        d.run_ssh = fake_ssh
        d.services_stopped = True  # a full deploy stopped them; the old PIDs are read anyway
        with mock.patch.object(deploy_hub.time, "sleep", lambda s: None), \
             contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertTrue(d.finish_services())
        self.assertIn("42 43 44", out.getvalue())
        polls = [c for c in self.ssh if c == "pidof hub_daemon 2>/dev/null || true"]
        self.assertEqual(len(polls), 5, "returned before a new hub_daemon ran")

    def test_restart_waits_long_enough(self):
        """A restart takes 10-20 s on the Hub; the wait covers at least 45 s"""
        d = self.make(pidof="")
        sleeps: list[float] = []
        with mock.patch.object(deploy_hub.time, "sleep", sleeps.append):
            self.assertEqual(d.wait_for_services(), "")
        self.assertGreaterEqual(sum(sleeps), 45)


if __name__ == "__main__":
    unittest.main(verbosity=2)
