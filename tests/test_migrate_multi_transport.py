#!/usr/bin/env python3
"""
test_migrate_multi_transport.py - Stock devices with more than one transport (tools/migrate_hub_configs.py)

The stock "Transport" of a device is a bitmask (1 IR, 2 RF dongle, 8 classic Bluetooth,
32 Bluetooth keyboard, 64 network) and each command has its own "TransportType". A device left
with more than one transport Harmony-NG can send becomes a Combined device (docs/API.md 3.10),
IR first; network commands go to a plugin only for a known maker (Roku: roku-ecp), without an
address; commands of a transport with no equivalent are left out, warned about and listed in
report/migration_dropped.json. A Combined device survives a second pass through the tool (the
Harmony-NG config path, sanitize_devices_json()).
"""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import migrate_hub_configs as mig  # noqa: E402

TV, ROKU_TV, STREAMER, STICK, SPEAKER, CONSOLE = 71000001, 71000002, 71000003, 71000004, 71000005, 71000006
WATCH = 52000001
BT_ADDR = "00:00:5E:00:53:01"  # documentation address (RFC 7042)


def cmd(name, transport, code=None):
    return {"Name": name, "KeyCode": code or f"G:Test 32 Bit:()(0x{abs(hash(name)) % 0xFFFFFFFF:08X})():3",
            "Raw": "", "TransportType": transport}


def press(*names):
    return [{"__type": "IRPressAction", "IRCommandName": n, "Order": i, "Duration": None} for i, n in enumerate(names)]


def device(did, name, transport, commands, manufacturer="Maker", power_on=None, **extra):
    dev = {"Id-": did, "Name": name, "Manufacturer": manufacturer, "Model": "M1", "Transport": transport,
           "ControlPort": 3, **extra}
    features = []
    if power_on:
        features.append({"__type": "PowerFeature", "PowerTypeId": 1, "PowerOnDelay": 1000,
                         "PowerOnActions": press(*power_on), "PowerOffActions": None})
    return {"Device": dev, "Commands": commands, "DeviceFeatures": features}


DEVICE_LIST = {"DevicesWithFeatures": [
    # IR + Bluetooth keyboard (a Samsung TV): its BT commands are HID keys
    device(TV, "TV", 33, [cmd("PowerOn", 1), cmd("VolumeUp", 1),
                          cmd("HIDDirectionUp", 32, "G:HID 16 Bit:()(07000052)():1")], BTAddress=BT_ADDR),
    # network + IR (65) with one name on both transports
    device(ROKU_TV, "Roku TV", 65, [cmd("Home", 1), cmd("Home", 64, "roku:Home"), cmd("Search", 64, "roku:Search")],
           manufacturer="Roku", power_on=["Home"]),
    # IR + Bluetooth + network
    device(STREAMER, "Streamer", 97, [cmd("PowerToggle", 1), cmd("HIDSelect", 32, "G:HID 16 Bit:()(07000028)():1"),
                                      cmd("Play", 64, "roku:Play")],
           manufacturer="Roku", BTAddress=BT_ADDR),
    # network only, known maker: a plugin device
    device(STICK, "Stick", 64, [cmd("Home", 64, "roku:Home"), cmd("Back", 64, "roku:Back")], manufacturer="Roku"),
    # network only, no Harmony-NG plugin for it
    device(SPEAKER, "Speaker", 64, [cmd("VolumeUp", 64, "sonos:VolumeUp")], manufacturer="Sonos"),
    # classic Bluetooth (a PS3) next to IR
    device(CONSOLE, "Console", 9, [cmd("Eject", 1), cmd("PS", 8, "ps3:PS")]),
]}

ACTIVITY_LIST = {"Activities": [
    {"Id-": WATCH, "Name": "Watch", "Type": "VirtualGeneric", "ActivityOrder": 1, "LeaveActions": [],
     "EnterActions": [{"__type": "CommandActivityAction", "DeviceId-": ROKU_TV, "CommandName": "Home",
                       "ActionOrder": 1},
                      {"__type": "CommandActivityAction", "DeviceId-": ROKU_TV, "CommandName": "Search",
                       "ActionOrder": 2}],
     "Roles": [{"__type": "DisplayActivityRole", "DeviceId-": ROKU_TV, "SelectedInput": None, "PowerOnOrder": 1},
               {"__type": "VolumeActivityRole", "DeviceId-": TV, "SelectedInput": None, "PowerOnOrder": 2}]},
]}


def hard(key, dev, name):
    return {"__type": "HardRemoteButton", "ButtonKey": key,
            "ButtonAction": {"__type": "ButtonCommandAction", "DeviceId-": dev, "CommandName": name}}


MAP_LIST = {"ButtonMaps": [
    {"ButtonMapIdentifier": f"16417Activity{WATCH}", "RemoteId-": 1, "Buttons": [
        hard("Menu", ROKU_TV, "Home"), hard("Guide", ROKU_TV, "Search"), hard("DirectionUp", TV, "HIDDirectionUp"),
        hard("VolumeUp", TV, "VolumeUp")]},
]}


def run_migration(src_root: Path, dest: Path):
    stats = mig.migrate(str(src_root), str(dest))
    devices = {d["name"]: d for d in json.loads((dest / "config" / "devices.json").read_text())["devices"]}
    return stats, devices


class MultiTransportMigrationTest(unittest.TestCase):

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        root = Path(cls.tmp.name)
        res = root / "src" / "data" / "resources"
        res.mkdir(parents=True)
        (res / "DeviceList.json").write_text(json.dumps(DEVICE_LIST))
        (res / "ActivityList.json").write_text(json.dumps(ACTIVITY_LIST))
        (res / "MapList.json").write_text(json.dumps(MAP_LIST))
        cls.dest = root / "dest"
        cls.stats, cls.devices = run_migration(root / "src", cls.dest)
        cls.activities = json.loads((cls.dest / "config" / "activities.json").read_text())["activities"]
        cls.slot1 = json.loads((cls.dest / "remote_slot1_map.json").read_text())
        # the migrated folder as the source of a second run: the Harmony-NG config path
        cls.stats2, cls.devices2 = run_migration(cls.dest, root / "again")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def warned(self, text):
        return any(text in w for w in self.stats["warnings"])

    @staticmethod
    def by_name(dev):
        out = {}
        for c in dev["commands"]:
            out.setdefault(c["name"], []).append(c)
        return out

    def test_ir_and_bluetooth(self):
        tv = self.devices["TV"]
        self.assertEqual((tv["type"], tv["transports"]), ("Combined", ["ir", "bt"]))
        self.assertEqual(tv["bdaddr"], BT_ADDR)
        cmds = self.by_name(tv)
        self.assertEqual([(c["transport"], c.get("port")) for c in cmds["PowerOn"]], [("ir", 3)])
        up = cmds["HIDDirectionUp"][0]
        self.assertEqual((up["transport"], up["keyCode"]), ("bt", "HID:07:0052"))
        self.assertNotIn("port", up)
        self.assertNotIn("Connect", cmds)
        self.assertEqual(tv.get("pressMinRepeats"), None)
        self.assertFalse(self.warned("device 'TV': 1 Bluetooth commands not migrated"))

    def test_ir_and_network_same_name(self):
        """65: a Combined device of IR and the roku-ecp plugin, without an address; the name on both
        transports is kept twice, with distinct ids"""
        roku = self.devices["Roku TV"]
        self.assertEqual((roku["type"], roku["transports"]), ("Combined", ["ir", "plugin"]))
        self.assertEqual((roku["plugin"], roku["config"]), ("roku-ecp", {}))
        homes = self.by_name(roku)["Home"]
        self.assertEqual(sorted(c["transport"] for c in homes), ["ir", "plugin"])
        self.assertNotEqual(homes[0]["id"], homes[1]["id"])
        net_home = next(c for c in homes if c["transport"] == "plugin")
        self.assertEqual((net_home["keyCode"], net_home["plugin"]), ("PLUGIN:roku-ecp:Home", "roku-ecp"))
        self.assertNotIn("port", net_home)
        self.assertTrue(self.warned("device 'Roku TV': 2 network commands migrated for the roku-ecp plugin: "
                                    "install it and set the device's address"))

    def test_same_name_pinned_to_first_transport(self):
        """Steps and keys naming the command both transports have get "transport": "ir"; a name
        on one transport only needs none"""
        roku_id = self.devices["Roku TV"]["id"]
        self.assertEqual(self.devices["Roku TV"]["powerOnSequence"][0].get("transport"), "ir")
        steps = [s for s in self.activities[0]["startSequence"] if s.get("deviceId") == roku_id
                 and s.get("command") in ("Home", "Search")]
        self.assertEqual({s["command"]: s.get("transport") for s in steps}, {"Home": "ir", "Search": None})
        keys = self.slot1["activities"][self.activities[0]["id"]]
        self.assertEqual(keys["Menu"].get("transport"), "ir")
        self.assertNotIn("transport", keys["Guide"])
        self.assertNotIn("transport", keys["DirectionUp"])

    def test_ir_bluetooth_and_network(self):
        streamer = self.devices["Streamer"]
        self.assertEqual((streamer["type"], streamer["transports"]), ("Combined", ["ir", "bt", "plugin"]))
        self.assertEqual({c["name"]: c["transport"] for c in streamer["commands"]},
                         {"PowerToggle": "ir", "HIDSelect": "bt", "Play": "plugin"})

    def test_network_only_known_maker(self):
        stick = self.devices["Stick"]
        self.assertEqual((stick["type"], stick["plugin"]), ("plugin:roku-ecp", "roku-ecp"))
        self.assertNotIn("transports", stick)
        self.assertEqual([(c["name"], c["keyCode"]) for c in stick["commands"]],
                         [("Home", "PLUGIN:roku-ecp:Home"), ("Back", "PLUGIN:roku-ecp:Back")])
        for c in stick["commands"]:
            self.assertNotIn("transport", c)
            self.assertNotIn("port", c)

    def test_plugin_devices_without_address_in_summary(self):
        """The roku-ecp devices, migrated without an address, are named in the tool's summary as
        well as in the per-device warnings"""
        self.assertEqual(self.stats["plugin_without_address"], {"roku-ecp": ["Roku TV", "Streamer", "Stick"]})
        self.assertNotIn("plugin_without_address", self.stats2, "only the stock path leaves the address out")
        with tempfile.TemporaryDirectory() as out:
            res = subprocess.run([sys.executable, str(REPO_ROOT / "tools" / "migrate_hub_configs.py"),
                                  "--src", str(Path(self.tmp.name) / "src"), "--dest", out],
                                 capture_output=True, text=True, check=True)
        self.assertIn("    roku-ecp devices without an address: 3 (Roku TV, Streamer, Stick), "
                      "set it in the plugin settings\n", res.stdout)
        self.assertIn("    Stock commands left out: 2, listed in ", res.stdout)

    def test_left_out_commands_listed(self):
        """Network commands of a maker without a plugin and classic Bluetooth commands are left out,
        warned about and listed for a recovery by hand; nothing else is listed"""
        self.assertEqual(self.devices["Speaker"]["commands"], [])
        self.assertTrue(self.warned("device 'Speaker': unsupported stock transport 64"))
        self.assertTrue(self.warned("device 'Speaker': 1 network commands not migrated (no Harmony-NG plugin"))
        console = self.devices["Console"]
        self.assertEqual((console["type"], [c["name"] for c in console["commands"]]), ("IR", ["Eject"]))
        self.assertTrue(self.warned("device 'Console': 1 classic Bluetooth commands not migrated"))
        report = json.loads((self.dest / mig.DROPPED_COMMANDS_FILE).read_text())
        self.assertEqual([(e["device"], e["command"], e["transportType"], e["keyCode"]) for e in report["commands"]],
                         [("Speaker", "VolumeUp", 64, "sonos:VolumeUp"), ("Console", "PS", 8, "ps3:PS")])
        self.assertEqual(self.stats["dropped_commands"], 2)
        # the deploy uploads config/*.json and *.json of the folder: the list is not among them
        self.assertFalse((self.dest / "migration_dropped.json").exists())

    def test_second_pass_keeps_combined(self):
        """The Harmony-NG config path (sanitize_devices_json, sanitize_activities_json) keeps what
        the stock path wrote"""
        acts = json.loads((Path(self.tmp.name) / "again" / "config" / "activities.json").read_text())["activities"]
        self.assertEqual([(s["command"], s.get("transport")) for s in acts[0]["startSequence"]],
                         [(s["command"], s.get("transport")) for s in self.activities[0]["startSequence"]])
        for name in ("TV", "Roku TV", "Streamer", "Stick"):
            first, again = self.devices[name], self.devices2[name]
            self.assertEqual(again["type"], first["type"], name)
            self.assertEqual(again.get("transports"), first.get("transports"), name)
            self.assertEqual(again.get("plugin"), first.get("plugin"), name)
            self.assertEqual([(c["name"], c.get("transport"), c.get("plugin"), c["keyCode"], c.get("port"))
                              for c in again["commands"]],
                             [(c["name"], c.get("transport"), c.get("plugin"), c["keyCode"], c.get("port"))
                              for c in first["commands"]], name)


if __name__ == "__main__":
    unittest.main()
