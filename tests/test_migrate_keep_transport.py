#!/usr/bin/env python3
"""tools/migrate_hub_configs.py must keep the device fields the Hub reads (non-stock paths).

The codex folder and JSON bundle paths rebuild every device in sanitize_devices_json().
A device marked Bluetooth only by "transport": 32 must stay a Bluetooth device (no IR
port or repeats added), and a command's "isMacro" flag must survive, as in the Hub's own
sanitiser (payload/source/config_sanitize.c).
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import migrate_hub_configs as mig  # noqa: E402


class MigrateKeepTransport(unittest.TestCase):
    def test_transport_and_macro_kept(self):
        src = {"devices": [
            {"id": "2", "name": "Player", "transport": 32,
             "commands": [{"name": "Home", "keyCode": "HID:0C:0223"},
                          {"name": "Login", "raw": "MACRO:x", "isMacro": True}]},
            {"id": "3", "name": "TV", "type": "IR",
             "commands": [{"name": "PowerOn", "keyCode": "G:NEC:()(0x20DF10EF)():3"}]},
        ]}
        out = mig.sanitize_devices_json(src)["devices"]
        player, tv = out
        self.assertEqual(player.get("transport"), 32)
        self.assertEqual(player["type"], "BT")
        for c in player["commands"]:
            self.assertNotIn("port", c, "IR fields added to a Bluetooth command")
            self.assertNotIn("repeats", c)
        login = next(c for c in player["commands"] if c["name"] == "Login")
        self.assertIs(login.get("isMacro"), True)
        self.assertNotIn("isMacro", player["commands"][0])
        self.assertEqual(tv["type"], "IR")
        self.assertNotIn("transport", tv)
        self.assertEqual(tv["commands"][0]["repeats"], 3)
        self.assertEqual(tv["commands"][0]["port"], 7)

    def test_combined_device_kept(self):
        """A Combined device (docs/API.md 3.10) keeps its transports, connections and plugin, and
        each command its transport (IR fields on IR commands only); a device command sequence
        keeps its macroSteps and commandClass"""
        src = {"devices": [
            {"id": "4", "name": "TV", "type": "Combined", "transports": ["ir", "bt", "plugin", "http"],
             "controlPort": 2, "bdaddr": "00:00:5E:00:53:01", "plugin": "roku-ecp",
             "config": {"ip_address": "<ROKU_IP>"}, "http": {"netHost": "<TV_IP>", "netPort": 8080},
             "stateSource": "bt_link",
             "commands": [
                 {"name": "PowerOn", "id": "c_1", "transport": "ir", "keyCode": "G:NEC:()(0x20DF10EF)():3"},
                 {"name": "Up", "id": "c_2", "transport": "bt", "keyCode": "HID:07:0052"},
                 {"name": "Home", "id": "c_3", "transport": "plugin", "plugin": "roku-ecp",
                  "keyCode": "PLUGIN:roku-ecp:Home"},
                 {"name": "Status", "id": "c_4", "transport": "http", "keyCode": "HTTP:Status",
                  "httpPath": "/status"},
                 {"name": "Boot", "id": "c_5", "transport": "macro", "commandClass": "fire_once",
                  "macroSteps": [{"command": "PowerOn", "transport": "ir"}, {"command": "Home"}]},
             ]},
        ]}
        tv = mig.sanitize_devices_json(src)["devices"][0]
        self.assertEqual(tv["type"], "Combined")
        self.assertEqual(tv["transports"], ["ir", "bt", "plugin", "http"])
        self.assertEqual(tv["plugin"], "roku-ecp")
        self.assertEqual(tv["config"], {"ip_address": "<ROKU_IP>"})
        self.assertEqual(tv["http"], {"netHost": "<TV_IP>", "netPort": 8080})
        self.assertEqual(tv["stateSource"], "bt_link")
        cmds = {c["name"]: c for c in tv["commands"]}
        self.assertEqual({n: c.get("transport") for n, c in cmds.items()},
                         {"PowerOn": "ir", "Up": "bt", "Home": "plugin", "Status": "http", "Boot": "macro"})
        self.assertEqual(cmds["PowerOn"]["port"], 2)
        for n in ("Up", "Home", "Status", "Boot"):
            self.assertNotIn("port", cmds[n], n)
            self.assertNotIn("repeats", cmds[n], n)
        self.assertEqual(cmds["Home"]["plugin"], "roku-ecp")
        self.assertEqual(cmds["Status"]["httpPath"], "/status")
        self.assertEqual(cmds["Boot"]["commandClass"], "fire_once")
        self.assertEqual(len(cmds["Boot"]["macroSteps"]), 2)

    def test_macro_on_ir_device_kept(self):
        src = {"devices": [{"id": "5", "name": "Amp", "type": "IR", "commands": [
            {"name": "On", "keyCode": "G:NEC:()(0x20DF10EF)():3"},
            {"name": "Movie", "transport": "macro", "macroSteps": [{"command": "On"}]}]}]}
        movie = mig.sanitize_devices_json(src)["devices"][0]["commands"][1]
        self.assertEqual(movie.get("transport"), "macro")
        self.assertEqual(movie.get("macroSteps"), [{"command": "On"}])
        self.assertNotIn("port", movie)

    def test_step_transport_kept(self):
        """A step that picks one command of a same-named pair keeps commandId, transport and plugin"""
        src = {"activities": [{"id": "1", "name": "Watch", "startSequence": [
            {"type": "Command", "deviceId": "4", "command": "Home", "transport": "plugin", "plugin": "roku-ecp",
             "commandId": "c_3", "delay": 0, "order": 0},
            {"type": "Command", "deviceId": "4", "command": "PowerOn", "delay": 0, "order": 1}]}]}
        steps = mig.sanitize_activities_json(src)[0]["activities"][0]["startSequence"]
        self.assertEqual([(s.get("transport"), s.get("plugin"), s.get("commandId")) for s in steps],
                         [("plugin", "roku-ecp", "c_3"), (None, None, None)])

    def test_if_step_kept(self):
        """An If step (docs/API.md 4.6c) keeps its condition and branches; a new device id reaches both"""
        step = {"type": "If", "when": {"not": {"deviceId": "75563901", "is": "on", "at": "start"}},
                "on_unknown": "else", "then": [],
                "else": [{"type": "Command", "deviceId": "75563901", "command": "Home", "hold": 300}]}
        src = {"activities": [{"id": "1", "name": "Watch", "startSequence": [step], "stopSequence": [step]}]}
        acts = mig.sanitize_activities_json(src)[0]
        self.assertEqual((acts["activities"][0]["startSequence"], acts["activities"][0]["stopSequence"]),
                         ([step], [step]))
        devices = {"devices": [{"id": "75563901", "name": "Box", "commands": [{"name": "Play"}]}]}
        mig.apply_device_id_map(devices, acts, {"75563901": "3"})
        new = acts["activities"][0]["startSequence"][0]
        self.assertEqual((new["when"]["not"]["deviceId"], new["else"][0]["deviceId"]), ("3", "3"))
        warnings = []
        mig.check_step_commands(devices, acts, warnings)
        self.assertEqual(len(warnings), 2, warnings)  # "Home", in both sequences


if __name__ == "__main__":
    unittest.main(verbosity=2)
