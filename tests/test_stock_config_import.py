#!/usr/bin/env python3
"""The stock setup from the stock partition backup (tools/stock_config_import.py).

A small JFFS2 data partition with /data/resources (a stock DeviceList.json and ActivityList.json)
is built here (the builder of test_stock_bt_import.py); the migration is the real one. No network:
the Hub of `apply` is a stand-in that keeps its files in a dict.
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
import unittest

TESTS = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TESTS.parent / "tools"))
sys.path.insert(0, str(TESTS))

import stock_bt_import as sbi  # noqa: E402
import stock_config_import as sci  # noqa: E402
from test_stock_bt_import import jffs2  # noqa: E402

DEVICES = {"DevicesWithFeatures": [
    {"Device": {"Id-": "75563901", "Name": "Receiver", "Transport": 1},
     "Commands": [{"Name": n, "KeyCode": "G:NEC:()(0x20DF10EF)():3"} for n in ("PowerOn", "PowerOff", "InputCd")],
     "DeviceFeatures": []}]}
ACTIVITIES = {"Activities": [
    {"Id-": "33333333", "Name": "Listen to CD", "ActivityOrder": 1, "EnterActions": [], "LeaveActions": [],
     "Roles": [{"__type": "VolumeActivityRole", "DeviceId-": "75563901", "PowerOnOrder": 1}]}]}


def data_partition(with_setup: bool = True) -> bytes:
    nodes = [("dir", 1, 2, "data"), ("dir", 2, 3, "resources")]
    if with_setup:
        nodes += [("file", 3, 4, "DeviceList.json", json.dumps(DEVICES).encode()),
                  ("file", 3, 5, "ActivityList.json", json.dumps(ACTIVITIES).encode()),
                  ("dir", 3, 6, "remote"), ("file", 6, 7, "notes.txt", b"kept")]
    else:
        nodes += [("file", 3, 4, "other.txt", b"x")]
    return jffs2(nodes)


class FakeHub(sbi.Hub):
    def __init__(self, activities: int = 0):
        self.host = "10.0.0.5"
        self.files: dict[str, bytes] = {
            f"{sci.HUB_CONFIG}/settings.json": b'{"hub_name": "Mine"}',
            f"{sci.HUB_CONFIG}/activities.json": json.dumps(
                {"activities": [{"id": str(i)} for i in range(activities)]}).encode()}
        self.commands: list[str] = []

    def run(self, cmd):
        self.commands.append(cmd)
        out = b""
        if cmd.startswith(f"cat {sci.HUB_CONFIG}/activities.json"):
            out = self.files.get(f"{sci.HUB_CONFIG}/activities.json", b"")
        elif cmd.startswith(f"[ -d {sci.HUB_DIR} ]"):
            out = b"ok\n"
        elif cmd.startswith(f"[ -f {sci.HUB_CONFIG}/settings.json ]"):
            out = b"1\n" if f"{sci.HUB_CONFIG}/settings.json" in self.files else b""
        elif cmd.startswith(f"cd {sci.HUB_DIR} && tar czf"):
            buf = io.BytesIO()
            with tarfile.open(fileobj=buf, mode="w:gz") as tar:
                for path, data in self.files.items():
                    info = tarfile.TarInfo(path.removeprefix(sci.HUB_DIR + "/"))
                    info.size = len(data)
                    tar.addfile(info, io.BytesIO(data))
            out = buf.getvalue()
        elif cmd.startswith("mv '"):
            src, dst = cmd[4:].split("' '")
            self.files[dst.rstrip("'")] = self.files.pop(src)
        return subprocess.CompletedProcess(cmd, 0, out, b"")

    def push(self, data, remote):
        self.files[remote] = data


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

    def run_apply(self, hub, **kw) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = sci.apply(self.migrated(), hub, kw.get("replace", False), kw.get("dry_run", False),
                             self.base / "backups")
        return code, out.getvalue()

    def test_reads_and_migrates_the_stock_setup(self):
        m = self.migrated()
        self.assertEqual(m.files, 3)                          # subfolders too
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

    def test_export_writes_the_migrated_files(self):
        out = self.base / "out"
        with contextlib.redirect_stdout(io.StringIO()):
            sci.main(["export", str(self.folder), "--out", str(out)])
        self.assertTrue((out / "config" / "devices.json").is_file())
        self.assertTrue((out / "config" / "activities.json").is_file())

    def test_apply_saves_first_keeps_settings_and_restarts(self):
        hub = FakeHub()
        code, said = self.run_apply(hub)
        self.assertEqual(code, 0, said)
        saved = list((self.base / "backups").glob("10.0.0.5-config-before-stock-import-*.tar.gz"))
        self.assertEqual(len(saved), 1)
        with tarfile.open(saved[0]) as tar:
            self.assertIn("config/settings.json", tar.getnames())
        self.assertEqual(hub.files[f"{sci.HUB_CONFIG}/settings.json"], b'{"hub_name": "Mine"}')
        devices = json.loads(hub.files[f"{sci.HUB_CONFIG}/devices.json"])["devices"]
        self.assertEqual([d["name"] for d in devices], ["Receiver"])
        self.assertFalse([p for p in hub.files if p.endswith(".new")])
        writes = [c for c in hub.commands if c.startswith("mv '")]
        self.assertTrue(writes[-1].endswith(f"'{sci.HUB_CONFIG}/devices.json'"))   # devices.json last
        self.assertTrue(any("init.sh restart" in c for c in hub.commands))
        self.assertTrue(any(c.startswith(f"rm -f {sci.PARTIAL_MARK}") for c in hub.commands))

    def test_apply_refuses_a_hub_with_activities_without_replace(self):
        hub = FakeHub(activities=2)
        code, said = self.run_apply(hub)
        self.assertEqual(code, 1)
        self.assertIn("--replace", said)
        self.assertNotIn(f"{sci.HUB_CONFIG}/devices.json", hub.files)
        self.assertFalse((self.base / "backups").exists())
        code, _ = self.run_apply(hub, replace=True)
        self.assertEqual(code, 0)
        self.assertIn(f"{sci.HUB_CONFIG}/devices.json", hub.files)

    def test_dry_run_changes_nothing(self):
        hub = FakeHub()
        before = dict(hub.files)
        code, said = self.run_apply(hub, dry_run=True)
        self.assertEqual(code, 0)
        self.assertIn("would write /data/harmony/config/devices.json", said)
        self.assertEqual(hub.files, before)


if __name__ == "__main__":
    unittest.main()
