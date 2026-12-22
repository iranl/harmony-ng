#!/usr/bin/env python3
"""
test_migrate_stock_timezone.py - The stock time zone in settings.json (tools/migrate_hub_configs.py)

A stock Hub keeps its time zone in /data/resources/Context.json (Locale.UserTimeZone and
Locale.TimeZone, in lower case). The migration writes it to settings.json "timezone" under the
name the Hub knows, leaves out a name the Hub does not know (with a warning), and keeps a time
zone the migrated Harmony-NG configuration already sets.
"""

import json
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import migrate_hub_configs as mig  # noqa: E402

DEVICE_LIST = {"DevicesWithFeatures": [
    {"Device": {"Id-": 75563901, "Name": "TV", "Transport": 1, "ControlPort": 7},
     "Commands": [{"Name": n, "KeyCode": "G:Test 32 Bit:()(0x00FF00FF)():3", "Raw": "", "TransportType": 1}
                  for n in ("PowerOn", "PowerOff", "Mute")],
     "DeviceFeatures": []},
]}
ACTIVITY_LIST = {"Activities": []}


def context(user_zone=None, zone=None):
    """A stock Context.json with made-up account fields"""
    locale = {"Location": {"Longitude": 0.0, "Latitude": 0.0}}
    if zone is not None:
        locale["TimeZone"] = zone
    if user_zone is not None:
        locale["UserTimeZone"] = user_zone
    return {"AccountId-": 1, "CountryCode": "XX", "Language": "en-US", "Locale": locale}


class StockTimeZoneTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.src = self.root / "src"
        self.res = self.src / "data" / "resources"
        self.res.mkdir(parents=True)
        (self.res / "DeviceList.json").write_text(json.dumps(DEVICE_LIST), encoding="utf-8")
        (self.res / "ActivityList.json").write_text(json.dumps(ACTIVITY_LIST), encoding="utf-8")
        self.dest = self.root / "out"

    def tearDown(self):
        self.tmp.cleanup()

    def write_context(self, obj):
        text = obj if isinstance(obj, str) else json.dumps(obj)
        (self.res / "Context.json").write_text(text, encoding="utf-8")

    def migrate(self):
        stats = mig.migrate_directory(str(self.src), str(self.dest))
        settings = json.loads((self.dest / "config" / "settings.json").read_text(encoding="utf-8"))
        return stats, settings

    def zone_warnings(self, stats):
        return [w for w in stats["warnings"] if "Time zone" in w]

    def test_lower_case_stock_zone_gets_the_hub_name(self):
        self.write_context(context("europe/rome", "europe/rome"))
        stats, settings = self.migrate()
        self.assertEqual(settings["timezone"], "Europe/Rome")
        self.assertEqual(stats["timezone"], "Europe/Rome")
        self.assertEqual(settings["hub_name"], "Harmony Hub")  # the other defaults stay
        self.assertEqual(self.zone_warnings(stats), [])

    def test_user_zone_comes_first(self):
        self.write_context(context("america/new_york", "europe/rome"))
        _, settings = self.migrate()
        self.assertEqual(settings["timezone"], "America/New_York")

    def test_detected_zone_when_the_user_zone_is_unknown_or_missing(self):
        self.write_context(context("mars/olympus_mons", "asia/tokyo"))
        stats, settings = self.migrate()
        self.assertEqual(settings["timezone"], "Asia/Tokyo")
        self.assertEqual(self.zone_warnings(stats), [])
        self.write_context(context(None, "australia/sydney"))
        _, settings = self.migrate()
        self.assertEqual(settings["timezone"], "Australia/Sydney")

    def test_older_names_and_utc(self):
        for stock, hub in (("asia/calcutta", "Asia/Kolkata"), ("europe/kiev", "Europe/Kyiv"),
                           ("etc/utc", "UTC"), ("GMT", "UTC"), (" Europe/London ", "Europe/London")):
            with self.subTest(stock=stock):
                self.write_context(context(stock, stock))
                _, settings = self.migrate()
                self.assertEqual(settings["timezone"], hub)

    def test_unknown_zone_is_left_out_with_a_warning(self):
        self.write_context(context("america/boise", "america/boise"))
        stats, settings = self.migrate()
        self.assertNotIn("timezone", settings)
        self.assertNotIn("timezone", stats)
        warnings = self.zone_warnings(stats)
        self.assertEqual(len(warnings), 1)
        self.assertIn("'america/boise'", warnings[0])

    def test_no_zone_no_warning(self):
        for ctx in (None, context(), {"Locale": None}, context("", "")):
            with self.subTest(ctx=ctx):
                if ctx is None:
                    (self.res / "Context.json").unlink(missing_ok=True)
                else:
                    self.write_context(ctx)
                stats, settings = self.migrate()
                self.assertNotIn("timezone", settings)
                self.assertEqual(self.zone_warnings(stats), [])

    def test_unreadable_context_warns(self):
        self.write_context("{not json")
        stats, settings = self.migrate()
        self.assertNotIn("timezone", settings)
        self.assertEqual(len(self.zone_warnings(stats)), 1)
        self.assertGreater(stats["devices"], 0)  # the rest of the migration goes on

    def test_zone_of_the_harmony_ng_config_stays(self):
        cfg = self.src / "data" / "harmony" / "config"
        cfg.mkdir(parents=True)
        (cfg / "devices.json").write_text(json.dumps({"devices": [
            {"id": "1", "name": "TV", "type": "IR", "commands": []}]}), encoding="utf-8")
        self.write_context(context("europe/rome", "europe/rome"))
        (cfg / "settings.json").write_text(json.dumps({"hub_name": "Den", "timezone": "Asia/Tokyo"}),
                                           encoding="utf-8")
        stats, settings = self.migrate()
        self.assertEqual(settings, {"hub_name": "Den", "timezone": "Asia/Tokyo"})
        self.assertNotIn("timezone", stats)
        # a Harmony-NG settings.json without a time zone (the Hub runs on UTC) takes the stock one
        (cfg / "settings.json").write_text(json.dumps({"hub_name": "Den"}), encoding="utf-8")
        _, settings = self.migrate()
        self.assertEqual(settings, {"hub_name": "Den", "timezone": "Europe/Rome"})

    def test_summary_names_the_zone(self):
        self.write_context(context("europe/rome", "europe/rome"))
        res = subprocess.run([sys.executable, str(REPO_ROOT / "tools" / "migrate_hub_configs.py"),
                              "--src", str(self.res), "--dest", str(self.dest)],
                             capture_output=True, text=True, check=True)
        self.assertIn("Time zone: Europe/Rome", res.stdout)

    def test_names_match_the_hub_table(self):
        source = (REPO_ROOT / "payload" / "source" / "timezone_db.c").read_text(encoding="utf-8")
        table = source[source.index("s_iana_mappings[]"):]
        known = re.findall(r'\{\s*"([^"]+)"', table[:table.index("};")])
        self.assertEqual(sorted(mig.HUB_TIME_ZONES), sorted(known))
        for alias, zone in mig.TIME_ZONE_ALIASES.items():
            self.assertEqual(alias, alias.lower())
            self.assertIn(zone, known)


if __name__ == "__main__":
    unittest.main(verbosity=2)
