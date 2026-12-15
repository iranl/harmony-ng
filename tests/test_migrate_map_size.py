#!/usr/bin/env python3
"""
test_migrate_map_size.py - remote maps written by tools/migrate_hub_configs.py

The Hub reads a remote map file below REMOTE_MAP_FILE_MAX (payload/source/remote_slots.h, 256 KB):
the tool wrote every slot map and the Bluetooth map indented (about 1.7 times the bytes) with no
size check, and build/deploy_hub.py copies its output to the Hub as it is. It writes them compact
now, and leaves out (with a warning) a map the Hub would not read, migrating the rest.
"""

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import migrate_hub_configs as mig  # noqa: E402

MAX = 256 * 1024


def remote_slots_max():
    text = (REPO_ROOT / "payload" / "source" / "remote_slots.h").read_text()
    return text.split("#define REMOTE_MAP_FILE_MAX", 1)[1].split("\n", 1)[0].strip()


def big_map(n):
    """A key map whose compact JSON grows with n: one binding per activity"""
    return {"activities": {str(1000 + i): {"VolumeUp": {"deviceId": "1", "command": "VolumeUp"}} for i in range(n)},
            "devices": {}}


def compact(obj):
    return json.dumps(obj, separators=(",", ":"), ensure_ascii=False)


class MigrateMapSizeTest(unittest.TestCase):

    def source(self, root, maps):
        cfg = root / "src" / "data" / "harmony" / "config"
        cfg.mkdir(parents=True)
        (cfg / "devices.json").write_text(json.dumps({"devices": []}))
        (cfg / "activities.json").write_text(json.dumps({"activities": []}))
        for name, obj in maps.items():
            (cfg.parent / name).write_text(json.dumps(obj, indent=2))
        return root / "src"

    def test_same_limit_as_the_hub(self):
        self.assertEqual(remote_slots_max(), "(256 * 1024)")
        self.assertEqual(mig.REMOTE_MAP_FILE_MAX, MAX)

    def test_indented_maps_are_written_compact(self):
        # over the limit indented, under it compact
        m = big_map(3000)
        self.assertGreaterEqual(len(json.dumps(m, indent=2)), MAX)
        self.assertLess(len(compact(m)), MAX)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = self.source(root, {"remote_slot1_map.json": m, "remote_slot3_map.json": m, "bt_remote_map.json": m})
            dest = root / "dest"
            stats = mig.migrate_directory(str(src), str(dest))
            self.assertTrue(stats["slot1_map"] and stats["bt_remote_map"])
            for name in ("remote_slot1_map.json", "remote_slot3_map.json", "bt_remote_map.json"):
                text = (dest / name).read_text()
                self.assertEqual(text, compact(m), name)
                self.assertLess(len(text.encode()), MAX, name)

    def test_bundle_maps_are_written_compact(self):
        m = big_map(3000)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bundle = root / "bundle.json"
            bundle.write_text(json.dumps({"remote_slot2_map": m, "bt_remote_map": m}, indent=2))
            dest = root / "dest"
            mig.migrate_bundle_file(str(bundle), str(dest))
            self.assertEqual((dest / "remote_slot2_map.json").read_text(), compact(m))
            self.assertEqual((dest / "bt_remote_map.json").read_text(), compact(m))

    def test_a_map_the_hub_would_not_read_is_skipped_the_rest_migrated(self):
        # one generated or stored map too large must not cost the whole import (devices, activities,
        # the other maps): that map alone is left out, with a warning naming it and its size
        m = big_map(7000)
        small = big_map(3)
        self.assertGreaterEqual(len(compact(m)), MAX)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = self.source(root, {"remote_slot1_map.json": small, "remote_slot2_map.json": m})
            dest = root / "dest"
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                stats = mig.migrate(str(src), str(dest))
            self.assertTrue((dest / "config" / "devices.json").is_file())
            self.assertEqual((dest / "remote_slot1_map.json").read_text(), compact(small))
            self.assertTrue(stats["slot1_map"])
            self.assertFalse((dest / "remote_slot2_map.json").exists())
            self.assertFalse(stats["slot2_map"])
            size = str(len(compact(m).encode()))
            warned = [w for w in stats["warnings"] if "remote_slot2_map.json" in w]
            self.assertEqual(len(warned), 1, stats["warnings"])
            self.assertIn(size, warned[0])
            self.assertIn(str(MAX), warned[0])
            self.assertIn("remote_slot2_map.json", err.getvalue())

            bundle = root / "bundle.json"
            bundle.write_text(json.dumps({"bt_remote_map": m, "remote_slot2_map": small}))
            dest2 = root / "dest2"
            with contextlib.redirect_stderr(io.StringIO()):
                stats = mig.migrate(str(bundle), str(dest2))
            self.assertFalse((dest2 / "bt_remote_map.json").exists())
            self.assertFalse(stats["bt_remote_map"])
            self.assertEqual((dest2 / "remote_slot2_map.json").read_text(), compact(small))
            self.assertTrue(any("bt_remote_map.json" in w for w in stats["warnings"]), stats["warnings"])

    def test_the_exact_limit(self):
        # a map of REMOTE_MAP_FILE_MAX bytes is one the Hub does not read; one byte less it reads
        def of_size(n):
            head = '{"activities":{},"devices":{},"pad":"'
            obj = json.loads(head + "x" * (n - len(head) - 2) + '"}')
            self.assertEqual(len(compact(obj).encode()), n)
            return obj
        with tempfile.TemporaryDirectory() as tmp:
            warnings = []
            at, under = Path(tmp) / "at.json", Path(tmp) / "under.json"
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertFalse(mig.write_remote_map(str(at), of_size(MAX), warnings))
            self.assertFalse(at.exists())
            self.assertEqual(len(warnings), 1)
            self.assertTrue(mig.write_remote_map(str(under), of_size(MAX - 1), warnings))
            self.assertEqual(len(under.read_bytes()), MAX - 1)
            self.assertEqual(len(warnings), 1)

if __name__ == "__main__":
    unittest.main(verbosity=2)
