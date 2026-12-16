#!/usr/bin/env python3
"""build/deploy_hub.py brings in the Logitech setup already on a Hub, or leaves it out.

A second-hand Hub carries its previous owner's devices and activities. stock_setup_step runs here
against a fake Hub: run_ssh answers from a dict of files, and the shell commands that write or
remove the mark change that dict. Checks:
- by default the stock setup is brought in (dry run: no files are copied), and the activities
  found are named, PowerOff left out, in the stock order;
- --start-fresh leaves it out, names what is left out and writes the mark;
- a later deploy without a flag leaves it out too; --import-stock-setup brings it in;
- a Hub that already has a Harmony-NG setup keeps it, with --start-fresh as well;
- a Hub without a stock setup gets no question and no mark.
"""

from __future__ import annotations

import contextlib
import io
import json
import pathlib
import re
import subprocess
import sys
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "build"))

import deploy_hub  # noqa: E402

MARK = deploy_hub.STOCK_LEFT_OUT_MARK
PARTIAL = deploy_hub.STOCK_PARTIAL_MARK

ACTIVITIES = {"Activities": [
    {"Activity": {"Id-": "-1", "Name": "PowerOff"}},
    {"Activity": {"Id-": "31", "Name": "Apple TV", "ActivityOrder": "2"}},
    {"Activity": {"Id-": "30", "Name": "Watch TV", "ActivityOrder": "1"}},
]}


class FakeHub:
    def __init__(self, files: dict[str, str]):
        self.files = dict(files)
        self.commands: list[str] = []

    def run_ssh(self, cmd: str) -> subprocess.CompletedProcess[str]:
        self.commands.append(cmd)
        out = ""
        if m := re.fullmatch(r"\[ -f (\S+) \] && echo 1 \|\| echo 0", cmd):
            out = "1\n" if m.group(1) in self.files else "0\n"
        elif m := re.fullmatch(r"cat (\S+) 2>/dev/null", cmd):
            out = self.files.get(m.group(1), "")
        elif cmd == f"mkdir -p /data/harmony/config && : > {MARK}":
            self.files[MARK] = ""
        elif cmd == f"rm -f {MARK}":
            self.files.pop(MARK, None)
        elif cmd == f"mkdir -p /data/harmony/config && : > {PARTIAL}":
            self.files[PARTIAL] = ""
        elif cmd == f"rm -f {PARTIAL}":
            self.files.pop(PARTIAL, None)
        else:
            raise AssertionError(f"unexpected command: {cmd}")
        return subprocess.CompletedProcess(cmd, 0, out, "")


def stock_hub() -> FakeHub:
    return FakeHub({"/data/resources/DeviceList.json": "{}",
                    "/data/resources/ActivityList.json": json.dumps(ACTIVITIES)})


def deploy(hub: FakeHub, **flags) -> str:
    d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", dry_run=flags.pop("dry_run", False),
                               **flags)
    d.run_ssh = hub.run_ssh
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        d.stock_setup_step()
    return out.getvalue()


class StockSetup(unittest.TestCase):
    def test_brought_in_by_default_with_the_activities_named(self):
        hub = stock_hub()
        out = deploy(hub, dry_run=True)
        self.assertIn("Bringing in the setup already on this Hub (activities: Watch TV, Apple TV)", out)
        self.assertIn("--start-fresh", out)
        self.assertIn("would migrate stock configuration", out)
        self.assertNotIn(MARK, hub.files)

    def test_start_fresh_leaves_it_out_and_remembers(self):
        hub = stock_hub()
        out = deploy(hub, start_fresh=True)
        self.assertIn("Starting fresh: the setup already on this Hub is left out (activities: Watch TV, Apple TV)", out)
        self.assertIn(MARK, hub.files)
        self.assertNotIn("Migrating", out)
        # the stock files stay where they are
        self.assertIn("/data/resources/DeviceList.json", hub.files)

        again = deploy(hub, dry_run=True)
        self.assertIn("left out: an earlier deploy started it fresh", again)
        self.assertNotIn("would migrate", again)

        back = deploy(hub, dry_run=True, import_stock_setup=True)
        self.assertIn("Bringing in the setup already on this Hub", back)
        self.assertIn("would migrate stock configuration", back)

    def test_start_fresh_in_a_dry_run_writes_nothing(self):
        hub = stock_hub()
        out = deploy(hub, start_fresh=True, dry_run=True)
        self.assertIn("left out", out)
        self.assertNotIn(MARK, hub.files)

    def test_a_harmony_ng_setup_is_kept(self):
        hub = stock_hub()
        hub.files["/data/harmony/config/devices.json"] = "{}"
        out = deploy(hub, start_fresh=True)
        self.assertIn("already has a Harmony-NG setup: --start-fresh changes nothing", out)
        self.assertNotIn(MARK, hub.files)
        self.assertEqual(len(hub.commands), 1)

    def test_no_stock_setup_no_question(self):
        hub = FakeHub({})
        self.assertEqual(deploy(hub), "")
        self.assertEqual(deploy(hub, start_fresh=True), "")
        self.assertNotIn(MARK, hub.files)

    def test_an_unreadable_activity_list_still_works(self):
        hub = stock_hub()
        hub.files["/data/resources/ActivityList.json"] = "not json"
        self.assertIn("(activities: could not be read)", deploy(hub, start_fresh=True))

    def test_start_fresh_records_failure_when_mark_cannot_be_written(self):
        hub = stock_hub()
        orig = hub.run_ssh
        def fail_mark(cmd: str) -> subprocess.CompletedProcess[str]:
            if cmd == f"mkdir -p /data/harmony/config && : > {MARK}":
                return subprocess.CompletedProcess(cmd, 1, "", "No space left on device")
            return orig(cmd)
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", start_fresh=True)
        d.run_ssh = fail_mark
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            d.stock_setup_step()
        self.assertEqual(out.getvalue(), "")
        self.assertIn("Could not mark the stock setup as left out", err.getvalue())
        self.assertTrue(d.deploy_failures)
        self.assertNotIn(MARK, hub.files)

    def test_import_stock_setup_reports_when_devices_exist_and_allows_empty_list(self):
        hub = stock_hub()
        hub.files["/data/harmony/config/devices.json"] = json.dumps({"devices": [{"id": "1"}]})
        out = deploy(hub, import_stock_setup=True)
        self.assertIn("already has a Harmony-NG setup: --import-stock-setup changes nothing", out)

        hub.files["/data/harmony/config/devices.json"] = json.dumps({"devices": []})
        out_empty = deploy(hub, dry_run=True, import_stock_setup=True)
        self.assertIn("Bringing in the setup already on this Hub", out_empty)
        self.assertIn("would migrate stock configuration", out_empty)

    def test_import_stock_setup_refuses_when_hub_has_own_activities(self):
        hub = stock_hub()
        hub.files["/data/harmony/config/devices.json"] = json.dumps({"devices": []})
        hub.files["/data/harmony/config/activities.json"] = json.dumps([{"id": "1", "name": "Movie"}])
        out = deploy(hub, import_stock_setup=True)
        self.assertIn("already has a Harmony-NG setup: --import-stock-setup changes nothing", out)
        self.assertNotIn("Bringing in", out)

        hub.files["/data/harmony/config/activities.json"] = json.dumps({"activities": []})
        out_empty = deploy(hub, dry_run=True, import_stock_setup=True)
        self.assertIn("Bringing in the setup already on this Hub", out_empty)

    def test_push_migrated_config_keeps_existing_settings_json_and_retry_hint(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            out_dir = pathlib.Path(tmp) / "out"
            (out_dir / "config").mkdir(parents=True)
            for name in ("activities.json", "devices.json", "settings.json"):
                (out_dir / "config" / name).write_text("{}")
            hub = FakeHub({"/data/harmony/config/settings.json": '{"hub_name": "Living Room"}'})
            d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", import_stock_setup=True)
            d.run_ssh = hub.run_ssh
            uploaded: list[str] = []
            def fake_deploy_file(src, dst, mode):
                uploaded.append(dst)
                return dst != "/data/harmony/config/devices.json"
            d.deploy_file_if_changed = fake_deploy_file
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                ok = d.push_migrated_config(out_dir)
            self.assertFalse(ok)
            self.assertNotIn("/data/harmony/config/settings.json", uploaded)
            self.assertIn("/data/harmony/config/activities.json", uploaded)
            self.assertIn("/data/harmony/config/devices.json", uploaded)
            self.assertIn("Keeping existing /data/harmony/config/settings.json", out.getvalue())
            self.assertIn("--import-stock-setup", err.getvalue())
            self.assertNotIn("next deploy imports it again", err.getvalue())

    def test_an_unfinished_import_is_retried(self):
        import tempfile
        activities = "/data/harmony/config/activities.json"
        devices = "/data/harmony/config/devices.json"
        for flags in ({}, {"import_stock_setup": True}):
            with self.subTest(flags=flags), tempfile.TemporaryDirectory() as tmp:
                out_dir = pathlib.Path(tmp) / "out"
                (out_dir / "config").mkdir(parents=True)
                (out_dir / "config" / "activities.json").write_text('{"activities": [{"id": "30"}]}')
                (out_dir / "config" / "devices.json").write_text('{"devices": [{"id": "1"}]}')
                hub = stock_hub()
                d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", **flags)
                d.run_ssh = hub.run_ssh
                refused = {devices}

                def upload(src, dst, mode):
                    if dst in refused:
                        return False
                    hub.files[dst] = pathlib.Path(src).read_text()
                    return True

                d.deploy_file_if_changed = upload
                with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                    self.assertFalse(d.push_migrated_config(out_dir))
                self.assertIn(activities, hub.files)
                self.assertNotIn(devices, hub.files)
                # the stock activities left behind do not stop the next import
                self.assertIn("Bringing in the setup already on this Hub", deploy(hub, dry_run=True, **flags))
                refused.clear()
                with contextlib.redirect_stdout(io.StringIO()):
                    self.assertTrue(d.push_migrated_config(out_dir))
                self.assertNotIn(PARTIAL, hub.files)

    def test_start_fresh_names_activities_left_by_an_unfinished_import(self):
        hub = stock_hub()
        hub.files["/data/harmony/config/activities.json"] = json.dumps({"activities": [{"id": "30"}]})
        out = deploy(hub, start_fresh=True)
        self.assertIn(MARK, hub.files)
        self.assertIn("Activities are already on this Hub", out)

    def test_the_flags_exclude_each_other(self):
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            sys.argv = ["deploy_hub.py", "hub.invalid", "--start-fresh", "--import-stock-setup"]
            deploy_hub.main()


if __name__ == "__main__":
    unittest.main(verbosity=2)
