#!/usr/bin/env python3
"""build/deploy_hub.py must upload the converted stock configuration under its own file names.

After migrate_hub_configs.py, config/*.json goes to /data/harmony/config/ and the remote maps
to /data/harmony/. Each scp names the file on the Hub in full: scp into a folder names the copy
after the local path, and the Windows scp sends the whole path, so the Hub got
"C:\\...\\out\\config\\devices.json" and started with no devices. config/devices.json goes last
and the first failed copy ends the upload (a Hub without devices.json imports again on the next
deploy); a failed copy is a deploy failure, not "uploaded successfully".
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

CONFIGS = ("activities.json", "devices.json", "settings.json")
MAPS = ("remote_slot1_map.json", "remote_slot2_map.json")


def write_migration_output(out_dir: pathlib.Path) -> None:
    (out_dir / "config").mkdir(parents=True, exist_ok=True)
    for name in CONFIGS:
        (out_dir / "config" / name).write_text("{}")
    for name in MAPS:
        (out_dir / name).write_text("{}")


class PushMigratedConfig(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.out_dir = pathlib.Path(tmp.name) / "out"
        write_migration_output(self.out_dir)
        self.d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", no_backup=True)
        self.scp: list[list[str]] = []

    def push(self, fail_dst: str | None = None) -> tuple[bool, str]:
        def fake_run(cmd, *args, **kwargs):
            self.scp.append(cmd)
            if fail_dst and cmd[-1].endswith(f":{fail_dst}"):
                return subprocess.CompletedProcess(cmd, 1, "", "Connection reset by peer")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        out = io.StringIO()
        with mock.patch.object(deploy_hub.subprocess, "run", side_effect=fake_run), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            ok = self.d.push_migrated_config(self.out_dir, ["scp", "-O"])
        return ok, out.getvalue()

    def targets(self) -> list[str]:
        return [cmd[-1].split(":", 1)[1] for cmd in self.scp]

    def test_each_file_named_in_full_on_the_hub(self):
        ok, out = self.push()
        self.assertTrue(ok, out)
        self.assertEqual(sorted(self.targets()),
                         sorted([f"/data/harmony/config/{n}" for n in CONFIGS] + [f"/data/harmony/{n}" for n in MAPS]))
        for cmd in self.scp:
            self.assertEqual(pathlib.Path(cmd[-2]).name, pathlib.PurePosixPath(cmd[-1]).name,
                             "the Hub copy must keep the local file's name")
            self.assertTrue(cmd[-1].startswith("root@hub.invalid:"), cmd)
        self.assertEqual(self.d.deploy_failures, [])

    def test_devices_json_goes_last(self):
        self.push()
        self.assertEqual(self.targets()[-1], "/data/harmony/config/devices.json")

    def test_failed_copy_stops_before_devices_json(self):
        ok, out = self.push(fail_dst="/data/harmony/remote_slot1_map.json")
        self.assertFalse(ok)
        self.assertNotIn("/data/harmony/config/devices.json", self.targets())
        self.assertNotIn("/data/harmony/remote_slot2_map.json", self.targets(), "upload went on after a failure")
        self.assertEqual(self.d.deploy_failures, ["/data/harmony/remote_slot1_map.json (upload failed)"])
        self.assertIn("Connection reset by peer", out)

    def test_failed_devices_json_is_a_failure(self):
        ok, _ = self.push(fail_dst="/data/harmony/config/devices.json")
        self.assertFalse(ok)
        self.assertEqual(self.d.deploy_failures, ["/data/harmony/config/devices.json (upload failed)"])


class StockImportInDeploy(unittest.TestCase):
    """The import step of deploy(): no success line when a copy failed, and the deploy fails"""

    def run_deploy(self, push_ok: bool) -> tuple[object, str]:
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", ui_choice="legacy", no_backup=True)
        d.www_dir = REPO_DIR / "nonexistent_www"

        def fake_ssh(cmd: str) -> subprocess.CompletedProcess[str]:
            if cmd == "uname -m":
                return subprocess.CompletedProcess(cmd, 0, "mips\n", "")
            if cmd == "uname -r":
                return subprocess.CompletedProcess(cmd, 0, "6.18.65-harmony\n", "")
            if cmd.startswith("pidof"):
                return subprocess.CompletedProcess(cmd, 0, "101 102 103", "")
            if "config/devices.json ] && echo 1" in cmd:
                return subprocess.CompletedProcess(cmd, 0, "0\n", "")
            if "resources/DeviceList.json ] && echo 1" in cmd:
                return subprocess.CompletedProcess(cmd, 0, "1\n", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.run_ssh = fake_ssh
        d.local_platform = lambda: "v4"
        d.deploy_file_if_changed = lambda *a, **k: True
        bins = tempfile.TemporaryDirectory()
        self.addCleanup(bins.cleanup)
        d.bin_dir = pathlib.Path(bins.name)
        for b in deploy_hub.REQUIRED_HUB_BINARIES:
            (d.bin_dir / b).write_bytes(b"")
        self.pushed: list[str] = []

        def fake_run(cmd, *args, **kwargs):
            if cmd and cmd[0] == sys.executable and "--dest" in cmd:
                write_migration_output(pathlib.Path(cmd[cmd.index("--dest") + 1]))
                return subprocess.CompletedProcess(cmd, 0, "", "")
            if cmd and cmd[0] == "scp" and str(cmd[-1]).startswith("root@hub.invalid:/data/harmony/"):
                self.pushed.append(cmd[-1])
                return subprocess.CompletedProcess(cmd, 0 if push_ok else 1, "", "" if push_ok else "lost connection")
            if cmd and cmd[0] in ("scp", "ssh"):
                return subprocess.CompletedProcess(cmd, 0, "", "")
            return subprocess.CompletedProcess(cmd, 1, "", "not run in this test")

        clock = [1000.0]  # time.monotonic() that only time.sleep() moves

        def sleep(s: float) -> None:
            clock[0] += s

        out = io.StringIO()
        result: object = None
        with mock.patch.object(deploy_hub.subprocess, "run", side_effect=fake_run), \
             mock.patch.object(deploy_hub.shutil, "which", return_value=None), \
             mock.patch.object(deploy_hub.time, "sleep", sleep), \
             mock.patch.object(deploy_hub.time, "monotonic", lambda: clock[0]), \
             mock.patch("builtins.input", return_value="n"), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            try:
                result = d.deploy()
            except Exception as e:  # noqa: BLE001
                result = e
        return result, out.getvalue()

    def test_import_uploads_named_files(self):
        _, out = self.run_deploy(push_ok=True)
        self.assertIn("Stock configurations converted and uploaded successfully", out)
        self.assertIn("root@hub.invalid:/data/harmony/config/devices.json", self.pushed)

    def test_failed_import_is_not_success(self):
        result, out = self.run_deploy(push_ok=False)
        self.assertNotIn("Stock configurations converted and uploaded successfully", out)
        self.assertIsNot(result, True, out)
        self.assertIn("/data/harmony/", out)


if __name__ == "__main__":
    unittest.main()
