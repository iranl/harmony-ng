#!/usr/bin/env python3
"""The stock setup from the stock partition backup (tools/stock_config_import.py).

A small JFFS2 data partition with /data/resources (a stock DeviceList.json and ActivityList.json)
is built here (the builder of test_stock_bt_import.py); the migration is the real one. No network:
the Hub of `apply` is a stand-in that runs the tool's commands with sh in a temporary folder.
"""

from __future__ import annotations

import contextlib
import io
import json
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest
from unittest import mock

TESTS = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TESTS.parent / "tools"))
sys.path.insert(0, str(TESTS))

import stock_bt_import as sbi  # noqa: E402
import stock_config_import as sci  # noqa: E402
from test_stock_bt_import import ShHub, jffs2  # noqa: E402

DEVICES = {"DevicesWithFeatures": [
    {"Device": {"Id-": "75563901", "Name": "Receiver", "Transport": 1},
     "Commands": [{"Name": n, "KeyCode": "G:NEC:()(0x20DF10EF)():3"} for n in ("PowerOn", "PowerOff", "InputCd")],
     "DeviceFeatures": []}]}
ACTIVITIES = {"Activities": [
    {"Id-": "33333333", "Name": "Listen to CD", "ActivityOrder": 1, "EnterActions": [], "LeaveActions": [],
     "Roles": [{"__type": "VolumeActivityRole", "DeviceId-": "75563901", "PowerOnOrder": 1}]}]}


def data_partition(with_setup: bool = True, devices: dict | None = None, activities: bool = True) -> bytes:
    nodes = [("dir", 1, 2, "data"), ("dir", 2, 3, "resources")]
    if with_setup:
        nodes += [("file", 3, 4, "DeviceList.json", json.dumps(devices or DEVICES).encode())]
        if activities:
            nodes += [("file", 3, 5, "ActivityList.json", json.dumps(ACTIVITIES).encode())]
        nodes += [("dir", 3, 6, "remote"), ("file", 6, 7, "notes.txt", b"not read")]
    else:
        nodes += [("file", 3, 4, "other.txt", b"x")]
    return jffs2(nodes)


class ConfigHub(ShHub):
    """The stand-in Hub with a Harmony-NG setup: settings.json, an init.sh that logs its action."""

    def __init__(self, root: pathlib.Path, activities: int = 0, devices: int = 0):
        super().__init__(root)
        self.host = "fe80::1"
        self.base = ["sh", "-c"]   # what the printed way back runs the Hub's part with
        config = self.path(sci.HUB_CONFIG)
        config.mkdir(parents=True, exist_ok=True)
        (config / "settings.json").write_text('{"hub_name": "Mine"}')
        (config / "activities.json").write_text(json.dumps({"activities": [{"id": str(i)} for i in range(activities)]}))
        (config / "devices.json").write_text(json.dumps({"devices": [{"id": str(i)} for i in range(devices)]}))
        init = self.path(f"{sci.HUB_DIR}/init.sh")
        init.write_text(f'#!/bin/sh\necho "$1" >> "{root}/init.log"\n')
        init.chmod(0o755)

    def run(self, cmd):
        r = super().run(cmd)
        if "init.sh start" in cmd and self.path(f"{sci.HUB_DIR}/init.sh").exists():
            # the tool starts it in the background: wait for it, so the folder can go after the test
            log = self.root / "init.log"
            for _ in range(200):
                if log.exists() and "start" in log.read_text():
                    break
                time.sleep(0.01)
        return r

    def config(self, name: str) -> dict:
        return json.loads(self.path(f"{sci.HUB_CONFIG}/{name}").read_text())

    def leftovers(self) -> list[str]:
        return sorted(str(p.relative_to(self.root)) for p in self.root.rglob("*.new"))


class StockConfigTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.tmp.name)
        self.folder = self.base / "backup"
        self.folder.mkdir()
        (self.folder / "data.bin").write_bytes(data_partition())

    def tearDown(self):
        self.tmp.cleanup()

    def migrated(self) -> sci.Migrated:
        m = sci.Migrated(self.folder)
        self.addCleanup(m.close)
        return m

    def hub(self, **kw) -> ConfigHub:
        return ConfigHub(self.base / "hub", **kw)

    def run_apply(self, hub, **kw) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = sci.apply(self.migrated(), hub, kw.get("replace", False), kw.get("dry_run", False),
                             self.base / "backups")
        return code, out.getvalue()

    def test_reads_and_migrates_the_stock_setup(self):
        m = self.migrated()
        self.assertEqual(m.files, 2)                          # only the files the migration reads
        self.assertEqual(m.devices, ["Receiver"])
        self.assertEqual(m.activities, ["Listen to CD"])
        devices = json.loads((m.out / "config" / "devices.json").read_text())["devices"]
        self.assertEqual([d["name"] for d in devices], ["Receiver"])
        self.assertEqual(m.stats["activities"], 1)

    def test_no_setup_in_the_backup(self):
        (self.folder / "data.bin").write_bytes(data_partition(with_setup=False))
        with self.assertRaises(SystemExit) as e:
            sci.Migrated(self.folder)
        self.assertIn("no stock setup", str(e.exception))

    def test_a_damaged_root_does_not_matter_and_a_damaged_data_says_so(self):
        (self.folder / "root.bin").write_bytes(b"\0" * 4096)
        self.assertEqual(self.migrated().devices, ["Receiver"])
        (self.folder / "data.bin").write_bytes(data_partition()[:5000])
        with self.assertRaises(SystemExit) as e:
            sci.Migrated(self.folder)
        self.assertIn("could not be read", str(e.exception))

    def test_export_writes_the_migrated_files(self):
        out = self.base / "out"
        with contextlib.redirect_stdout(io.StringIO()):
            sci.main(["export", str(self.folder), "--out", str(out)])
        self.assertTrue((out / "config" / "devices.json").is_file())
        self.assertTrue((out / "config" / "activities.json").is_file())

    def test_apply_saves_first_keeps_settings_and_restarts(self):
        hub = self.hub()
        before = hub.path(f"{sci.HUB_CONFIG}/devices.json").read_bytes()
        code, said = self.run_apply(hub)
        self.assertEqual(code, 0, said)
        saved = list((self.base / "backups").glob("fe80__1-config-before-stock-import-*.tar.gz"))
        self.assertEqual(len(saved), 1)
        self.assertEqual(saved[0].stat().st_mode & 0o777, 0o600)
        with tarfile.open(saved[0]) as tar:
            self.assertIn("config/settings.json", tar.getnames())
            self.assertEqual(tar.extractfile("config/devices.json").read(), before)   # saved before the change
        self.assertEqual(hub.config("settings.json"), {"hub_name": "Mine"})
        self.assertEqual([d["name"] for d in hub.config("devices.json")["devices"]], ["Receiver"])
        self.assertEqual(hub.leftovers(), [])
        self.assertEqual((hub.root / "init.log").read_text(), "stop\nstart\n")
        self.assertFalse(hub.path(sci.PARTIAL_MARK).exists())
        self.assertIn("To undo", said)

    def test_settings_go_to_a_hub_without_them(self):
        hub = self.hub()
        hub.path(f"{sci.HUB_CONFIG}/settings.json").unlink()
        self.assertEqual(self.run_apply(hub)[0], 0)
        self.assertTrue(hub.path(f"{sci.HUB_CONFIG}/settings.json").is_file())

    def test_old_remote_maps_go(self):
        hub = self.hub()
        for name in ("remote_slot3_map.json", "bt_remote_map.json"):
            hub.path(f"{sci.HUB_DIR}/{name}").write_text("{}")
        code, said = self.run_apply(hub)
        self.assertEqual(code, 0, said)
        self.assertFalse(hub.path(f"{sci.HUB_DIR}/remote_slot3_map.json").exists())
        self.assertFalse(hub.path(f"{sci.HUB_DIR}/bt_remote_map.json").exists())
        written = self.migrated().maps()
        self.assertTrue(written)
        for name in written:
            self.assertTrue(hub.path(f"{sci.HUB_DIR}/{name}").is_file(), name)

    def test_apply_refuses_a_hub_with_a_setup_without_replace(self):
        for kw, said_part in (({"activities": 2}, "2 activities"), ({"devices": 3}, "3 devices")):
            with self.subTest(kw):
                hub = ConfigHub(self.base / f"hub-{said_part[0]}", **kw)
                before = hub.path(f"{sci.HUB_CONFIG}/devices.json").read_bytes()
                code, said = self.run_apply(hub)
                self.assertEqual(code, 1)
                self.assertIn(said_part, said)
                self.assertIn("--replace", said)
                self.assertEqual(hub.path(f"{sci.HUB_CONFIG}/devices.json").read_bytes(), before)
                self.assertFalse((self.base / "backups").exists())
        hub = ConfigHub(self.base / "hub-r", activities=2)
        self.assertEqual(self.run_apply(hub, replace=True)[0], 0)
        self.assertEqual([d["name"] for d in hub.config("devices.json")["devices"]], ["Receiver"])

    def test_a_damaged_or_unread_setup_counts_as_one(self):
        hub = self.hub()
        hub.path(f"{sci.HUB_CONFIG}/activities.json").write_text("[{")
        code, said = self.run_apply(hub)
        self.assertEqual(code, 1)
        self.assertIn("cannot be read", said)
        hub.path(f"{sci.HUB_CONFIG}/activities.json").write_text("[]")
        hub.fail_reads.add(f"{sci.HUB_CONFIG}/devices.json")
        with self.assertRaises(SystemExit):
            self.run_apply(hub)
        self.assertFalse((self.base / "backups").exists())

    def test_an_unfinished_import_is_its_own(self):
        hub = self.hub(activities=1)
        hub.path(sci.PARTIAL_MARK).write_text("")
        code, said = self.run_apply(hub)
        self.assertEqual(code, 0, said)
        self.assertIn("left the Hub unfinished", said)
        self.assertFalse(hub.path(sci.PARTIAL_MARK).exists())

    def test_the_mark_excuses_activities_only(self):
        # a deploy's import failed, then devices were made by hand: they still need --replace
        hub = self.hub(activities=3, devices=5)
        hub.path(sci.PARTIAL_MARK).write_text("")
        code, said = self.run_apply(hub)
        self.assertEqual(code, 1, said)
        self.assertIn("5 devices", said)
        self.assertNotIn("activities of its own", said.replace("devices", ""))
        self.assertEqual(len(hub.config("devices.json")["devices"]), 5)

    def test_the_printed_way_back_restores_the_hub(self):
        for kw in ({}, {"activities": 2, "devices": 2}):
            with self.subTest(kw):
                hub = ConfigHub(self.base / f"hub-{len(kw)}", **kw)
                hub.path(f"{sci.HUB_DIR}/bt_remote_map.json").write_text('{"old": 1}')
                before = {str(p.relative_to(hub.root)): p.read_bytes() for p in hub.root.rglob("*.json")}
                out = io.StringIO()
                with contextlib.redirect_stdout(out):
                    code = sci.apply(self.migrated(), hub, True, False, self.base / f"my backups {len(kw)}")
                said = out.getvalue()
                self.assertEqual(code, 0, said)
                self.assertIn("Removed (they named the old devices; in the saved copy): bt_remote_map.json", said)
                self.assertIn("Bluetooth remote", said)
                undo = said.split("To undo", 1)[1].splitlines()[1].strip()
                (hub.root / "init.log").unlink()
                hub_part, local = undo.rsplit(" < ", 1)   # only the Hub's paths are in its folder
                r = subprocess.run(f"{hub.map(hub_part)} < {local}", shell=True, capture_output=True, timeout=60,
                                   env={"PATH": f"{hub.root}/bin:/usr/bin:/bin"})
                self.assertEqual(r.returncode, 0, r.stderr)
                after = {str(p.relative_to(hub.root)): p.read_bytes() for p in hub.root.rglob("*.json")}
                self.assertEqual(after, before)
                for _ in range(200):
                    if "start" in (hub.root / "init.log").read_text():
                        break
                    time.sleep(0.01)
                self.assertEqual((hub.root / "init.log").read_text(), "stop\nstart\n")

    def test_a_hung_copy_or_a_lost_swap(self):
        hub = self.hub()

        def hang(data, remote):
            raise SystemExit("Error: the Hub stopped answering")
        hub.push = hang
        with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(SystemExit) as e:
            sci.apply(self.migrated(), hub, False, False, self.base / "backups")
        self.assertIn("stopped answering", str(e.exception))
        self.assertEqual(hub.leftovers(), [])

        hub = ConfigHub(self.base / "hub2")
        run = hub.run
        hub.run = lambda cmd: (subprocess.CompletedProcess(cmd, 255, b"", b"reset") if "killall" in cmd else run(cmd))
        with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(SystemExit) as e:
            sci.apply(self.migrated(), hub, False, False, self.base / "backups")
        self.assertIn("result is unknown", str(e.exception))
        # the link may have gone before the Hub got the command: the mark is there already
        self.assertTrue(hub.path(sci.PARTIAL_MARK).exists())

    def test_the_way_back_after_an_unfinished_import_is_the_first_copy(self):
        hub = self.hub(devices=2)
        first = self.base / "backups" / "fe80__1-config-before-stock-import-20260101-000000.tar.gz"
        first.parent.mkdir(parents=True)
        first.write_bytes(b"x")
        hub.path(sci.PARTIAL_MARK).write_text(first.name + "\n")
        code, said = self.run_apply(hub, replace=True)
        self.assertEqual(code, 0, said)
        self.assertIn(f"the setup before that import is in {first}", said)
        self.assertIn(str(first), said.split("To undo", 1)[1])

    def test_two_unfinished_imports_keep_the_first_copy(self):
        hub = self.hub(devices=2)
        run, stamps = hub.run, iter(range(100, 200))
        with mock.patch.object(sci.time, "strftime", side_effect=lambda _: f"20260101-000{next(stamps)}"):
            hub.run = lambda cmd: (subprocess.CompletedProcess(cmd, 255, b"", b"reset") if "killall" in cmd
                                   else run(cmd))
            for _ in range(2):
                with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(SystemExit):
                    sci.apply(self.migrated(), hub, True, False, self.base / "backups")
            first = sorted((self.base / "backups").glob("*.tar.gz"))[0]
            self.assertEqual(hub.path(sci.PARTIAL_MARK).read_text().strip(), first.name)
            hub.run = run
            code, said = self.run_apply(hub, replace=True)
        self.assertEqual(code, 0, said)
        self.assertIn(str(first), said.split("To undo", 1)[1])
        self.assertFalse(hub.path(sci.PARTIAL_MARK).exists())

    def test_a_mark_without_a_name_knows_no_earlier_copy(self):
        # a deploy's mark; a copy of another, finished import is not the setup before it
        hub = self.hub()
        other = self.base / "backups" / "fe80__1-config-before-stock-import-20260101-000000.tar.gz"
        other.parent.mkdir(parents=True)
        other.write_bytes(b"x")
        hub.path(sci.PARTIAL_MARK).write_text("")
        code, said = self.run_apply(hub)
        self.assertEqual(code, 0, said)
        self.assertIn("in no copy this tool knows of", said)
        self.assertNotIn(str(other), said)

    def test_names_in_the_activity_form(self):
        path = self.base / "a.json"
        path.write_text(json.dumps({"Activities": [{"Activity": {"Name": "TV"}}]}))
        self.assertEqual(sci.names_of(path, "Activities"), ["TV"])

    def test_a_failed_copy_changes_nothing(self):
        hub = self.hub()
        before = hub.path(f"{sci.HUB_CONFIG}/devices.json").read_bytes()
        hub.cut_pushes.add(f"{sci.HUB_CONFIG}/devices.json.new")
        with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(SystemExit):
            sci.apply(self.migrated(), hub, False, False, self.base / "backups")
        self.assertEqual(hub.path(f"{sci.HUB_CONFIG}/devices.json").read_bytes(), before)
        self.assertEqual(hub.config("activities.json"), {"activities": []})
        self.assertEqual(hub.leftovers(), [])
        self.assertFalse(hub.path(sci.PARTIAL_MARK).exists())
        self.assertFalse((hub.root / "init.log").exists())

    def test_an_empty_or_partial_backup(self):
        (self.folder / "data.bin").write_bytes(data_partition(devices={"DevicesWithFeatures": []}))
        hub = self.hub()
        code, said = self.run_apply(hub, replace=True)
        self.assertEqual(code, 1)
        self.assertIn("no devices", said)
        (self.folder / "data.bin").write_bytes(data_partition(activities=False))
        hub = ConfigHub(self.base / "hub2", activities=2)
        code, said = self.run_apply(hub, replace=True)
        self.assertEqual(code, 0, said)
        self.assertEqual(hub.config("activities.json"), {"activities": []})   # the old ones do not stay

    def test_the_report_is_kept(self):
        m = self.migrated()
        (m.out / "report").mkdir(exist_ok=True)
        (m.out / "report" / "migration_dropped.json").write_text(json.dumps({"commands": [{"name": "x"}]}))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            sci.keep_report(m, self.base / "backups", self.hub())
        kept = list((self.base / "backups").glob("migration_report_fe80__1_*/migration_dropped.json"))
        self.assertEqual(len(kept), 1)
        self.assertIn("left out: 1", out.getvalue())

    def test_no_init_sh_says_to_restart(self):
        hub = self.hub()
        hub.path(f"{sci.HUB_DIR}/init.sh").unlink()
        code, said = self.run_apply(hub)
        self.assertEqual(code, 0, said)
        self.assertIn("restart the Hub", said)

    def test_dry_run_changes_nothing(self):
        hub = self.hub()
        before = sorted(p.read_bytes() for p in hub.root.rglob("*.json"))
        code, said = self.run_apply(hub, dry_run=True)
        self.assertEqual(code, 0)
        self.assertIn("would write /data/harmony/config/devices.json", said)
        self.assertEqual(sorted(p.read_bytes() for p in hub.root.rglob("*.json")), before)
        self.assertFalse((self.base / "backups").exists())


if __name__ == "__main__":
    unittest.main()
