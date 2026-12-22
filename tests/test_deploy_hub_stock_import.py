#!/usr/bin/env python3
"""build/deploy_hub.py must upload the converted stock configuration under its own file names.

After migrate_hub_configs.py, config/*.json goes to /data/harmony/config/ and the remote maps
to /data/harmony/. Each scp names the file on the Hub in full: scp into a folder names the copy
after the local path, and the Windows scp sends the whole path, so the Hub got
"C:\\...\\out\\config\\devices.json" and started with no devices. Each copy is staged as
<name>.new and renamed once its MD5 matches, so a cut copy leaves no empty devices.json.
config/devices.json goes last and the first failed copy ends the upload (a Hub without
devices.json imports again on the next deploy). A failed copy, a failed pull of /data/resources
and a failed conversion each fail the deploy: none of them ends as "uploaded successfully".
The migration's warnings are shown, and its report/ (the stock commands it left out) is kept in
the local backups folder with a line that says where.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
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


def write_migration_output(out_dir: pathlib.Path, dropped: list[dict] | None = None) -> None:
    (out_dir / "config").mkdir(parents=True, exist_ok=True)
    for name in CONFIGS:
        (out_dir / "config" / name).write_text("{}")
    for name in MAPS:
        (out_dir / name).write_text("{}")
    if dropped is not None:  # migrate_hub_configs.py DROPPED_COMMANDS_FILE
        (out_dir / "report").mkdir()
        (out_dir / "report" / "migration_dropped.json").write_text(json.dumps({"commands": dropped}))


class PushMigratedConfig(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.out_dir = pathlib.Path(tmp.name) / "out"
        write_migration_output(self.out_dir)
        self.d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", no_backup=True)
        self.scp: list[list[str]] = []
        self.installed: list[str] = []

    def push(self, fail_dst: str | None = None) -> tuple[bool, str]:
        def fake_run(cmd, *args, **kwargs):
            if cmd == ["scp", "-O"]:
                # The local option probe has no transfer operands.
                return subprocess.CompletedProcess(cmd, 1, "", "usage: scp [-O] source target")
            if cmd[0] == "scp":
                self.scp.append(cmd)
                if fail_dst and cmd[-1].endswith(f":{fail_dst}.new"):
                    return subprocess.CompletedProcess(cmd, 1, "", "Connection reset by peer")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        def fake_ssh(cmd: str) -> subprocess.CompletedProcess[str]:
            if "staged-mismatch" in cmd:  # the install step: the staged copy replaces dst
                self.installed.append(cmd.split("d='", 1)[1].split("'", 1)[0])
                return subprocess.CompletedProcess(cmd, 0, "ok\n", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        self.d.run_ssh = fake_ssh
        out = io.StringIO()
        with mock.patch.object(deploy_hub.subprocess, "run", side_effect=fake_run), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            ok = self.d.push_migrated_config(self.out_dir)
        return ok, out.getvalue()

    def targets(self) -> list[str]:
        """The final names on the Hub, in upload order (each scp goes to <name>.new)"""
        names = [cmd[-1].split(":", 1)[1] for cmd in self.scp]
        for n in names:
            self.assertTrue(n.endswith(".new"), f"{n}: not staged")
        return [n.removesuffix(".new") for n in names]

    def test_each_file_named_in_full_on_the_hub(self):
        ok, out = self.push()
        self.assertTrue(ok, out)
        self.assertEqual(sorted(self.targets()),
                         sorted([f"/data/harmony/config/{n}" for n in CONFIGS] + [f"/data/harmony/{n}" for n in MAPS]))
        for cmd in self.scp:
            self.assertEqual(pathlib.Path(cmd[-2]).name + ".new", pathlib.PurePosixPath(cmd[-1]).name,
                             "the Hub copy must keep the local file's name")
            self.assertTrue(cmd[-1].startswith("root@hub.invalid:"), cmd)
        self.assertEqual(self.installed, self.targets(), "each staged copy is installed under its name")
        self.assertEqual(self.d.deploy_failures, [])

    def test_devices_json_goes_last(self):
        self.push()
        self.assertEqual(self.targets()[-1], "/data/harmony/config/devices.json")

    def test_failed_copy_stops_before_devices_json(self):
        ok, out = self.push(fail_dst="/data/harmony/remote_slot1_map.json")
        self.assertFalse(ok)
        self.assertNotIn("/data/harmony/config/devices.json", self.targets())
        self.assertNotIn("/data/harmony/remote_slot2_map.json", self.targets(), "upload went on after a failure")
        self.assertNotIn("/data/harmony/remote_slot1_map.json", self.installed)
        self.assertEqual(self.d.deploy_failures, ["/data/harmony/remote_slot1_map.json (upload failed)",
                                                  deploy_hub.HubDeployer.STOCK_IMPORT_FAILED])
        self.assertIn("/data/harmony/remote_slot1_map.json was not uploaded", out)

    def test_failed_devices_json_is_a_failure(self):
        ok, _ = self.push(fail_dst="/data/harmony/config/devices.json")
        self.assertFalse(ok)
        self.assertNotIn("/data/harmony/config/devices.json", self.installed)
        self.assertEqual(self.d.deploy_failures, ["/data/harmony/config/devices.json (upload failed)",
                                                  deploy_hub.HubDeployer.STOCK_IMPORT_FAILED])


class StockImportInDeploy(unittest.TestCase):
    """The import step of deploy(): a failed copy, pull or conversion fails the deploy, with no
    success line; a good import ends in a successful deploy"""

    def run_deploy(self, push_ok: bool = True, pull_ok: bool = True, convert_ok: bool = True,
                   script: bool = True, dropped: list[dict] | None = None,
                   mig_stdout: str = "") -> tuple[object, str]:
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", ui_choice="legacy", no_backup=True)
        d.www_dir = REPO_DIR / "nonexistent_www"
        restarted = [False]

        def fake_ssh(cmd: str) -> subprocess.CompletedProcess[str]:
            if cmd == "uname -m":
                return subprocess.CompletedProcess(cmd, 0, "mips\n", "")
            if cmd == "uname -r":
                return subprocess.CompletedProcess(cmd, 0, "6.18.65-harmony\n", "")
            if "init.sh restart" in cmd:
                restarted[0] = True
            if cmd.startswith("pidof"):  # new PIDs once the services were restarted
                return subprocess.CompletedProcess(cmd, 0, "201 202 203" if restarted[0] else "101 102 103", "")
            if "staged-mismatch" in cmd:  # deploy_file_if_changed(): the staged copy replaces dst
                return subprocess.CompletedProcess(cmd, 0, "ok\n", "")
            if "config/devices.json ] && echo 1" in cmd:
                return subprocess.CompletedProcess(cmd, 0, "0\n", "")
            if "resources/DeviceList.json ] && echo 1" in cmd:
                return subprocess.CompletedProcess(cmd, 0, "1\n", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.run_ssh = fake_ssh
        d.local_platform = lambda: "v4"
        real_deploy_file = d.deploy_file_if_changed
        # only the stock import goes through the real upload; everything else is taken as deployed
        d.install_programs = lambda files: True
        d.deploy_file_if_changed = lambda src, dst, *a, **k: (
            real_deploy_file(src, dst, *a, **k) if dst.startswith("/data/harmony/") and dst.endswith(".json") else True)
        bins = tempfile.TemporaryDirectory()
        self.addCleanup(bins.cleanup)
        d.bin_dir = pathlib.Path(bins.name)
        for b in deploy_hub.REQUIRED_HUB_BINARIES:
            (d.bin_dir / b).write_bytes(b"")
        self.pushed: list[str] = []

        def fake_run(cmd, *args, **kwargs):
            if cmd == ["scp", "-O"]:
                # The local option probe has no transfer operands.
                return subprocess.CompletedProcess(cmd, 1, "", "usage: scp [-O] source target")
            if cmd and cmd[0] == sys.executable and "--dest" in cmd:
                if not convert_ok:
                    return subprocess.CompletedProcess(cmd, 1, "", "[-] Migration failed: ValueError: bad input")
                write_migration_output(pathlib.Path(cmd[cmd.index("--dest") + 1]), dropped)
                return subprocess.CompletedProcess(cmd, 0, mig_stdout, "")
            if cmd and cmd[0] == "scp" and str(cmd[-2]).endswith(":/data/resources"):
                return subprocess.CompletedProcess(cmd, 0 if pull_ok else 1, "", "" if pull_ok else "scp: /data/resources: I/O error")
            if cmd and cmd[0] == "scp" and str(cmd[-1]).startswith("root@hub.invalid:/data/harmony/") \
                    and str(cmd[-1]).endswith(".json.new"):
                self.pushed.append(cmd[-1])
                return subprocess.CompletedProcess(cmd, 0 if push_ok else 1, "", "" if push_ok else "lost connection")
            if cmd and cmd[0] in ("scp", "ssh"):
                return subprocess.CompletedProcess(cmd, 0, "", "")
            return subprocess.CompletedProcess(cmd, 1, "", "not run in this test")

        clock = [1000.0]  # time.monotonic() that only time.sleep() moves

        def sleep(s: float) -> None:
            clock[0] += s

        real_is_file = pathlib.Path.is_file

        def is_file(path: pathlib.Path) -> bool:
            return (script or path.name != "migrate_hub_configs.py") and real_is_file(path)

        backups = tempfile.TemporaryDirectory()
        self.addCleanup(backups.cleanup)
        self.backups = pathlib.Path(backups.name)
        out = io.StringIO()
        result: object = None
        with mock.patch.object(deploy_hub.subprocess, "run", side_effect=fake_run), \
             mock.patch.dict(os.environ, {"HNG_BACKUP_DIR": str(self.backups)}), \
             mock.patch.object(pathlib.Path, "is_file", is_file), \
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

    def assert_not_imported(self, result: object, out: str) -> None:
        self.assertNotIn("Stock configurations converted and uploaded successfully", out)
        self.assertIs(result, False, out)
        self.assertIn(f"    {deploy_hub.HubDeployer.STOCK_IMPORT_FAILED}\n", out, "not in the closing list")

    def test_import_uploads_named_files(self):
        result, out = self.run_deploy()
        self.assertIn("Stock configurations converted and uploaded successfully", out)
        self.assertIn("root@hub.invalid:/data/harmony/config/devices.json.new", self.pushed)
        self.assertEqual(self.pushed[-1], "root@hub.invalid:/data/harmony/config/devices.json.new")
        self.assertIs(result, True, out)

    def test_report_kept_and_warnings_shown(self):
        """report/ of the migration is copied into the backups folder before the temporary folder
        goes, the count of left out commands says where the list is, and the migration's warnings
        are shown on a good import too"""
        dropped = [{"device": "Speaker", "command": "VolumeUp", "transportType": 64, "keyCode": "sonos:VolumeUp",
                    "reason": "no Harmony-NG plugin for this device"}]
        result, out = self.run_deploy(dropped=dropped, mig_stdout=(
            "[+] Migration complete -> /tmp/x/out\n    Devices: 1\n"
            "[!] device 'Speaker': unsupported stock transport 64\n"
            "[!] device 'Stick': 2 network commands migrated for the roku-ecp plugin\n"))
        self.assertIs(result, True, out)
        kept = list(self.backups.glob("migration_report_hub.invalid_*/migration_dropped.json"))
        self.assertEqual(len(kept), 1, out)
        self.assertEqual(json.loads(kept[0].read_text())["commands"], dropped)
        self.assertIn(f"[!] Stock commands left out: 1, listed in {kept[0]}\n", out)
        self.assertIn("[!] The migration of the stock configuration gave 2 warnings:\n"
                      "    - device 'Speaker': unsupported stock transport 64\n"
                      "    - device 'Stick': 2 network commands migrated for the roku-ecp plugin\n", out)
        self.assertNotIn("Migration complete", out, "only the warnings of the tool's output are shown")
        self.assertFalse([p for p in self.pushed if "migration_dropped" in p], "the report is not uploaded")

    def test_nothing_left_out_keeps_no_report(self):
        result, out = self.run_deploy()
        self.assertIs(result, True, out)
        self.assertEqual(list(self.backups.iterdir()), [])
        self.assertNotIn("Stock commands left out", out)

    def test_failed_import_is_not_success(self):
        result, out = self.run_deploy(push_ok=False)
        self.assert_not_imported(result, out)
        self.assertIn("    /data/harmony/config/activities.json (upload failed)\n", out)
        self.assertEqual(self.pushed, ["root@hub.invalid:/data/harmony/config/activities.json.new"],
                         "upload went on after a failure")

    def test_failed_pull_is_not_success(self):
        result, out = self.run_deploy(pull_ok=False)
        self.assert_not_imported(result, out)
        self.assertIn("scp: /data/resources: I/O error", out, "scp's own error is shown")
        self.assertEqual(self.pushed, [])

    def test_failed_conversion_is_not_success(self):
        result, out = self.run_deploy(convert_ok=False)
        self.assert_not_imported(result, out)
        self.assertIn("ValueError: bad input", out)
        self.assertEqual(self.pushed, [])

    def test_missing_migration_script_is_not_success(self):
        result, out = self.run_deploy(script=False)
        self.assert_not_imported(result, out)
        self.assertIn("migrate_hub_configs.py missing", out)


if __name__ == "__main__":
    unittest.main()
