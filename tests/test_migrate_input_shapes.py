#!/usr/bin/env python3
"""tools/migrate_hub_configs.py on input it says it accepts, and on secrets it writes.

- commands given as plain names, activity ids such as "tv", non-object list entries and
  numbers written as text must not stop the whole migration;
- a stock DeviceList.json without ActivityList.json migrates the devices and warns;
- a failed migration leaves nothing in --dest and says why on stderr;
- a bundle downloaded without its passwords and keys says so;
- a bundle with unreadable Bluetooth link keys says so instead of reporting success;
- the Wi-Fi passphrase, MQTT password and link keys are written readable by the owner only;
- a codex folder or bundle that still holds 8-digit stock device ids gets short ids, in the
  activities and in the remote maps (the RF side cannot match the long ones).
"""

from __future__ import annotations

import base64
import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOL = REPO_ROOT / "tools" / "migrate_hub_configs.py"
sys.path.insert(0, str(REPO_ROOT / "tools"))

import migrate_hub_configs as mig  # noqa: E402


def write_json(path: Path, obj) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(obj))


def mode(path: Path) -> int:
    return stat.S_IMODE(path.stat().st_mode)


class MigrateInputShapes(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name)
        self.old_umask = os.umask(0o022)

    def tearDown(self):
        os.umask(self.old_umask)
        self.tmp.cleanup()

    def test_string_commands(self):
        out = mig.sanitize_devices_json({"devices": [{"id": "1", "name": "TV", "commands": ["PowerOn", 7, {"name": "Mute"}]}]})
        names = [c["name"] for c in out["devices"][0]["commands"]]
        self.assertEqual(names, ["PowerOn", "Mute"])

    def test_stock_inputs_past_32_one_warning(self):
        """A stock input past the 32nd is left out with one warning, also when it has several
        commands (not the "takes its last command" warning as well)"""
        press = lambda *names: [{"__type": "IRPressAction", "IRCommandName": n, "Order": i, "Duration": None}
                                for i, n in enumerate(names)]
        inputs = [{"InputName": "In %02d" % i, "Actions": press("Input%02d" % i)} for i in range(32)]
        inputs.append({"InputName": "Extra", "Actions": press("Exit", "InputB")})
        item = {"DeviceFeatures": [{"__type": "InputFeature", "InputType": 1, "Inputs": inputs}]}
        warnings = []
        cmds = [{"name": "Input%02d" % i} for i in range(32)] + [{"name": "InputB"}, {"name": "Exit"}]
        out = mig.stock_device_inputs(item, cmds, "TV", warnings)
        self.assertEqual(len(out), 32)
        extra = [w for w in warnings if "'Extra'" in w]
        self.assertEqual(extra, ["device 'TV': input 'Extra' left out (at most 32 inputs)"], warnings)

    def test_stock_inputs_through_a_menu_left_out(self):
        """A stock input that walks the device's source menu from where it opens (iranl on #549)
        is left out with a warning, not stored as its last key nor as a macro: what it selects
        depends on the current input (the menu profiles of #735). HDMI 1 = Source, DirectionDown,
        Select would store Select and HDMI 2 = Source, DirectionDown, DirectionDown would store
        DirectionDown. Exit presses before the input's own command are still dropped (TV), a
        command repeated stays (HDMI 3), no input becomes a navigation key (Ok alone), and a fixed
        sequence without a walk (AV = Source, InputAv) becomes a macro"""
        press = lambda *names: [{"__type": "IRPressAction", "IRCommandName": n, "Order": i, "Duration": None}
                                for i, n in enumerate(names)]
        inputs = [{"InputName": "HDMI 1", "Actions": press("Source", "DirectionDown", "Select")},
                  {"InputName": "HDMI 2", "Actions": press("Source", "DirectionDown", "DirectionDown")},
                  {"InputName": "AV", "Actions": press("Source", "InputAv")},
                  {"InputName": "Ok alone", "Actions": press("OK")},
                  {"InputName": "TV", "Actions": press("Exit", "EXIT", "InputTv")},
                  {"InputName": "HDMI 3", "Actions": press("InputHdmi3", "InputHdmi3")},
                  {"InputName": "Menu walk", "Actions": press("InputSelect", "DirectionRight", "Select")}]
        item = {"DeviceFeatures": [{"__type": "InputFeature", "InputType": 1, "Inputs": inputs}]}
        cmds = [{"name": n, "id": i} for i, n in enumerate(("Source", "DirectionDown", "Select", "InputAv", "OK",
                                                            "Exit", "InputTv", "InputHdmi3", "InputSelect",
                                                            "DirectionRight"))]
        warnings = []
        out = mig.stock_device_inputs(item, cmds, "TV", warnings)
        self.assertEqual(out, [{"name": "AV", "command": "Input AV"}, {"name": "TV", "command": "InputTv"},
                               {"name": "HDMI 3", "command": "InputHdmi3"}])
        self.assertEqual(cmds[-1], {"name": "Input AV", "id": 10, "keyCode": "", "raw": "", "transport": "macro",
                                    "macroSteps": [{"type": "command", "command": "Source"},
                                                   {"type": "delay", "delay": 300},
                                                   {"type": "command", "command": "InputAv"}]})
        for name, sent in (("HDMI 1", "Source, DirectionDown, Select"),
                           ("HDMI 2", "Source, DirectionDown, DirectionDown"),
                           ("Ok alone", "OK"), ("Menu walk", "InputSelect, DirectionRight, Select")):
            self.assertIn(f"device 'TV': input '{name}' not in its input list (stock sends {sent}: "
                          f"not one command that selects it)", warnings)
        self.assertIn("device 'TV': input 'TV' takes its last command, InputTv (stock sends Exit, EXIT, "
                      "InputTv; the commands before it are not kept)", warnings)
        self.assertIn("device 'TV': input 'AV' is the new command 'Input AV', a macro of what stock sends "
                      "(Source, InputAv)", warnings)
        self.assertEqual(len(warnings), 6, warnings)

    def test_stock_inputs_of_several_commands_become_macros(self):
        """A fixed stock sequence becomes a device macro the input names (docs/API.md 3.2): an
        Onkyo's FM and AM (InputTuner, then the band), with the stock waits between the commands
        (an action's Duration, else the device's InputDelay); a TV input reached from a direct
        input command then the menu (fixed: it starts from the same place every time). The macro's
        name is free on the device ("Input FM" taken: "Input FM 2"); a sequence longer than a
        macro, a command not migrated and two inputs with the same sequence are left out"""
        def press(*names, durations=None):
            return [{"__type": "IRPressAction", "IRCommandName": n, "Order": i,
                     "Duration": (durations or {}).get(i)} for i, n in enumerate(names)]
        inputs = [{"InputName": "FM", "Actions": press("InputTuner", "InputFm")},
                  {"InputName": "AM", "Actions": press("InputTuner", "InputAm", durations={0: 800})},
                  {"InputName": "PC", "Actions": press("InputHdmi4", "DirectionDown", "Select")},
                  {"InputName": "Long", "Actions": press(*(["InputTuner", "InputFm"] * 9))},
                  {"InputName": "Lost", "Actions": press("InputTuner", "InputDab")},
                  {"InputName": "Radio", "Actions": press("InputTuner", "InputNet")},
                  {"InputName": "Web", "Actions": press("inputtuner", "INPUTNET")}]
        item = {"DeviceFeatures": [{"__type": "InputFeature", "InputType": 1, "InputDelay": 500, "Inputs": inputs}]}
        cmds = [{"name": n, "id": 100 + i} for i, n in enumerate(("InputTuner", "InputFm", "InputAm", "InputHdmi4",
                                                                  "DirectionDown", "Select", "InputNet", "Input FM"))]
        warnings = []
        out = mig.stock_device_inputs(item, cmds, "Receiver", warnings)
        self.assertEqual(out, [{"name": "FM", "command": "Input FM 2"}, {"name": "AM", "command": "Input AM"},
                               {"name": "PC", "command": "Input PC"}])
        macros = {c["name"]: c for c in cmds if c.get("transport") == "macro"}
        self.assertEqual(sorted(macros), ["Input AM", "Input FM 2", "Input PC"])
        self.assertEqual(macros["Input FM 2"]["macroSteps"], [
            {"type": "command", "command": "InputTuner"}, {"type": "delay", "delay": 500},
            {"type": "command", "command": "InputFm"}])
        self.assertEqual(macros["Input AM"]["macroSteps"][1], {"type": "delay", "delay": 800})
        self.assertEqual([st.get("command") for st in macros["Input PC"]["macroSteps"]],
                         ["InputHdmi4", None, "DirectionDown", None, "Select"])
        self.assertEqual(len({c["id"] for c in cmds}), len(cmds), "every command keeps its own id")
        self.assertIn("device 'Receiver': input 'Long' not in its input list (stock sends 18 commands, "
                      "more than a macro of 32 steps holds)", warnings)
        self.assertIn("device 'Receiver': input 'Lost' not in its input list (command 'InputDab' not migrated)",
                      warnings)
        self.assertIn("device 'Receiver': inputs 'Radio', 'Web' not in its input list (all send InputTuner, "
                      "InputNet: one command cannot select each of them)", warnings)

    def test_stock_input_macros_in_activities(self):
        """The whole stock migration: the input of an activity's role that became a macro is one
        step that sends the macro (not its commands one by one), and the macro's steps name
        commands of the device"""
        res = self.base / "resources"
        press = lambda *names: [{"__type": "IRPressAction", "IRCommandName": n, "Order": i, "Duration": None}
                                for i, n in enumerate(names)]
        write_json(res / "DeviceList.json", {"DevicesWithFeatures": [
            {"Device": {"Id-": "75563901", "Name": "Receiver", "Transport": 1},
             "Commands": [{"Name": n, "KeyCode": "G:NEC:()(0x20DF10EF)():3"} for n in ("InputTuner", "InputFm", "InputCd")],
             "DeviceFeatures": [{"__type": "InputFeature", "InputType": 1, "InputDelay": 400, "Inputs": [
                 {"InputName": "FM", "Actions": press("InputTuner", "InputFm")},
                 {"InputName": "CD", "Actions": press("InputCd")}]}]}]})
        write_json(res / "ActivityList.json", {"Activities": [
            {"Id-": "33333333", "Name": "Radio", "ActivityOrder": 1, "EnterActions": [], "LeaveActions": [],
             "Roles": [{"__type": "VolumeActivityRole", "DeviceId-": "75563901", "SelectedInput": {"Name": "FM"},
                        "PowerOnOrder": 1}]},
            {"Id-": "33333334", "Name": "CD", "ActivityOrder": 2, "EnterActions": [], "LeaveActions": [],
             "Roles": [{"__type": "VolumeActivityRole", "DeviceId-": "75563901", "SelectedInput": {"Name": "CD"},
                        "PowerOnOrder": 1}]}]})
        out = self.base / "out"
        stats = mig.migrate(str(res), str(out))
        dev = json.loads((out / "config" / "devices.json").read_text())["devices"][0]
        acts = {a["name"]: a for a in json.loads((out / "config" / "activities.json").read_text())["activities"]}
        self.assertEqual(dev["inputs"], [{"name": "FM", "command": "Input FM"}, {"name": "CD", "command": "InputCd"}])
        macro = next(c for c in dev["commands"] if c["name"] == "Input FM")
        self.assertEqual(macro["transport"], "macro")
        self.assertEqual([(s["deviceId"], s["command"], s["delay"]) for s in acts["Radio"]["startSequence"]],
                         [(dev["id"], "Input FM", 400)])
        self.assertEqual([s["command"] for s in acts["CD"]["startSequence"]], ["InputCd"])
        self.assertFalse([w for w in stats["warnings"] if "not found on device" in w], stats["warnings"])

    def test_stock_inputs_sharing_a_command_left_out(self):
        """Stock inputs with different names that end up with the same command (iranl on #549:
        HDMI 1 = Source and HDMI 2 = Source, Source both gave Source) are all left out with a
        warning: no entry would select its input. This is checked before the 32 limit, so they
        take no place in the list, and on the command as stored (case folded). The same input
        listed twice with the same command is still one input, without a warning"""
        press = lambda *names: [{"__type": "IRPressAction", "IRCommandName": n, "Order": i, "Duration": None}
                                for i, n in enumerate(names)]
        inputs = [{"InputName": "HDMI 1", "Actions": press("Source")},
                  {"InputName": "HDMI 2", "Actions": press("Source", "Source")},
                  {"InputName": "AV", "Actions": press("SOURCE")},
                  {"InputName": "Netflix", "Actions": press("Netflix")},
                  {"InputName": "netflix", "Actions": press("Netflix")},
                  {"InputName": "TV", "Actions": press("Exit", "InputTv")},
                  {"InputName": "Live TV", "Actions": press("InputTv")}]
        inputs += [{"InputName": "In %02d" % i, "Actions": press("Input%02d" % i)} for i in range(31)]
        item = {"DeviceFeatures": [{"__type": "InputFeature", "InputType": 1, "Inputs": inputs}]}
        cmds = [{"name": n} for n in ("Source", "Netflix", "Exit", "InputTv")]
        cmds += [{"name": "Input%02d" % i} for i in range(31)]
        warnings = []
        out = mig.stock_device_inputs(item, cmds, "TV", warnings)
        self.assertEqual(out[0], {"name": "Netflix", "command": "Netflix"})
        self.assertEqual([e["name"] for e in out[1:]], ["In %02d" % i for i in range(31)])
        self.assertEqual(warnings, [
            "device 'TV': inputs 'HDMI 1', 'HDMI 2', 'AV' not in its input list (all send Source: "
            "one command cannot select each of them)",
            "device 'TV': inputs 'TV', 'Live TV' not in its input list (all send InputTv: "
            "one command cannot select each of them)"])

    def test_device_inputs_kept_by_the_rules_of_the_hub(self):
        """A harmony-ng config migrated again keeps its input lists (docs/API.md 3.2): the entries
        the Hub would store, the command in its stored case; the others are left out"""
        dev = {"id": "1", "name": "TV", "commands": [{"name": "InputHdmi1"}, {"name": "InputTv"}],
               "inputs": [{"name": "HDMI 1", "command": "inputhdmi1"}, {"name": "hdmi 1", "command": "InputTv"},
                          {"name": "X", "command": "Nope"}, {"name": "y" * 64, "command": "InputTv"},
                          {"name": "Bad\u0085", "command": "InputTv"}, {"name": " Pad", "command": "InputTv"}, "junk", {"name": "TV", "command": "InputTv"}]}
        out = mig.sanitize_devices_json({"devices": [dev, {"id": "2", "name": "Box", "commands": []}]})
        self.assertEqual(out["devices"][0]["inputs"], [{"name": "HDMI 1", "command": "InputHdmi1"},
                                                       {"name": "TV", "command": "InputTv"}])
        self.assertNotIn("inputs", out["devices"][1])
        many = {"id": "3", "name": "Amp", "commands": [{"name": "Src"}],
                "inputs": [{"name": "In %d" % i, "command": "Src"} for i in range(40)]}
        self.assertEqual(len(mig.sanitize_devices_json({"devices": [many]})["devices"][0]["inputs"]), 32)

    def test_short_text_activity_id_and_non_object_entry(self):
        acts, id_map = mig.sanitize_activities_json({"activities": ["junk", {"id": "tv", "name": "TV"},
                                                                    {"id": "2", "name": "Movie", "order": "first"}]})
        self.assertEqual([a["name"] for a in acts["activities"]], ["TV", "Movie"])
        self.assertEqual(id_map, {"tv": "1", "2": "2"})
        self.assertEqual(acts["activities"][1]["order"], 0)

    def test_numbers_written_as_text(self):
        out = mig.sanitize_devices_json({"devices": [{"id": "1", "name": "TV", "powerOnDelay": "2500",
                                                      "interKeyDelay": "fast", "btAutoReconnect": 0,
                                                      "commands": [{"name": "Up", "repeats": "2", "port": "x"}]}]})
        d = out["devices"][0]
        self.assertEqual((d["powerOnDelay"], d["interKeyDelay"], d["btAutoReconnect"]), (2500, 100, 0))
        self.assertEqual((d["commands"][0]["repeats"], d["commands"][0]["port"]), (2, 7))

    def test_stock_activity_order_as_text(self):
        res = self.base / "resources"
        write_json(res / "DeviceList.json", {"DevicesWithFeatures": [
            {"Device": {"Id-": "75563901", "Name": "TV", "Transport": "1", "InterKeyDelay": "x"},
             "Commands": [{"Name": "PowerOn", "KeyCode": "G:NEC:()(0x20DF10EF)():3"}]}]})
        write_json(res / "ActivityList.json", {"Activities": [
            {"Id-": "33333333", "Name": "Watch", "ActivityOrder": "first",
             "Roles": [{"DeviceId-": "75563901", "PowerOnOrder": "a"}]}]})
        stats = mig.migrate(str(res), str(self.base / "out"))
        self.assertEqual((stats["devices"], stats["activities"]), (1, 1))

    def test_stock_without_activity_list(self):
        res = self.base / "resources"
        write_json(res / "DeviceList.json", {"DevicesWithFeatures": [
            {"Device": {"Id-": "75563901", "Name": "TV"}, "Commands": [{"Name": "PowerOn", "KeyCode": "x"}]}]})
        stats = mig.migrate(str(res), str(self.base / "out"))
        self.assertEqual(stats["devices"], 1)
        self.assertTrue(any("ActivityList.json" in w for w in stats["warnings"]), stats["warnings"])

    def test_failure_leaves_dest_empty_and_reports_on_stderr(self):
        codex = self.base / "harmony"
        # Valid devices, then a remote map that is not JSON: the run fails after devices.json
        # was written, and must not leave it behind
        write_json(codex / "config" / "devices.json", {"devices": [{"id": "1", "name": "TV"}]})
        (codex / "remote_slot1_map.json").write_text("{cut")
        dest = self.base / "out"
        dest.mkdir()
        res = subprocess.run([sys.executable, str(TOOL), "--src", str(codex), "--dest", str(dest)],
                             capture_output=True, text=True, timeout=60)
        self.assertNotEqual(res.returncode, 0, res.stdout)
        self.assertIn("Migration failed", res.stderr)
        self.assertEqual(sorted(p.name for p in dest.iterdir()), [], "a failed run left files in --dest")

    def test_bundle_without_secrets_warns(self):
        bundle = self.base / "bundle.json"
        devices = {"devices": [{"id": "1", "name": "TV"}]}
        write_json(bundle, {"devices": devices, "secrets_left_out": [{"section": "wifi"}]})
        stats = mig.migrate(str(bundle), str(self.base / "out"))
        self.assertTrue([w for w in stats["warnings"] if "without its passwords and keys" in w], stats["warnings"])
        write_json(bundle, {"devices": devices})
        stats = mig.migrate(str(bundle), str(self.base / "out2"))
        self.assertFalse([w for w in stats["warnings"] if "passwords" in w], stats["warnings"])

    def test_bundle_bad_link_keys_warns(self):
        bundle = self.base / "bundle.json"
        write_json(bundle, {"devices": {"devices": [{"id": "1", "name": "TV"}]}, "btstack_keys": "not*base64"})
        stats = mig.migrate(str(bundle), str(self.base / "out"))
        self.assertFalse(stats["bt_keys"])
        self.assertTrue(any("link keys" in w for w in stats["warnings"]), stats["warnings"])

    def test_bundle_old_link_keys_trimmed(self):
        # a bundle from a Hub up to 4.0.1: 'A' where base64 has '=', 1 or 2 zero bytes too many
        tlv = b"BTstack\0" + bytes([0, 0, 0, 1, 0, 0, 0, 4]) + b"\xa0\xa1\xa2\xa3"
        bundle = self.base / "bundle.json"
        write_json(bundle, {"devices": {"devices": [{"id": "1", "name": "TV"}]},
                            "btstack_keys": base64.b64encode(tlv).decode().replace("=", "A")})
        out = self.base / "out"
        stats = mig.migrate(str(bundle), str(out))
        self.assertTrue(stats["bt_keys"])
        for name in ("btstack_keys.tlv", "btstack_keys.bin"):
            self.assertEqual((out / name).read_bytes(), tlv, name)

    def test_btstack_tlv_unpad(self):
        tlv = b"BTstack\0" + bytes([0, 0, 0, 1, 0, 0, 0, 4]) + b"\xa0\xa1\xa2\xa3"
        self.assertEqual(mig.btstack_tlv_unpad(tlv + b"\0"), tlv)
        self.assertEqual(mig.btstack_tlv_unpad(tlv + b"\0\0"), tlv)
        self.assertEqual(mig.btstack_tlv_unpad(tlv + b"\0\0\0"), tlv + b"\0\0\0")
        self.assertEqual(mig.btstack_tlv_unpad(tlv + b"\x01"), tlv + b"\x01")
        self.assertEqual(mig.btstack_tlv_unpad(tlv[:-1]), tlv[:-1])
        self.assertEqual(mig.btstack_tlv_unpad(b"\x01\x02\x03"), b"\x01\x02\x03")

    def test_secrets_owner_only(self):
        bundle = self.base / "bundle.json"
        write_json(bundle, {"devices": {"devices": [{"id": "1", "name": "TV"}]},
                            "mqtt": {"password": "placeholder"}, "wifi": "network={psk=\"placeholder\"}",
                            "btstack_keys": base64.b64encode(b"\x01\x02\x03").decode()})
        out = self.base / "out"
        stats = mig.migrate(str(bundle), str(out))
        self.assertTrue(stats["bt_keys"])
        for name in ("mqtt.json", "wpa_supplicant.conf", "btstack_keys.tlv", "btstack_keys.bin"):
            self.assertEqual(mode(out / name), 0o600, name)
        self.assertEqual(mode(out), 0o700)
        self.assertEqual((out / "btstack_keys.tlv").read_bytes(), b"\x01\x02\x03")

        codex = self.base / "codex"
        write_json(codex / "config" / "devices.json", {"devices": [{"id": "1", "name": "TV"}]})
        write_json(codex / "mqtt.json", {"password": "placeholder"})
        (codex / "btstack_keys.tlv").write_bytes(b"\x01")
        out2 = self.base / "out2"
        mig.migrate(str(codex), str(out2))
        self.assertEqual(mode(out2 / "mqtt.json"), 0o600)
        self.assertEqual(mode(out2 / "btstack_keys.tlv"), 0o600)

    def long_id_config(self):
        devices = {"devices": [{"id": "75563901", "name": "TV", "commands": [{"name": "PowerOn"}]},
                               {"id": "2", "name": "Player", "commands": [{"name": "Play"}]}]}
        activities = {"activities": [{"id": "1", "name": "Watch", "deviceIds": ["75563901", "2"],
                                      "startSequence": [{"deviceId": "75563901", "command": "PowerOn"}]}]}
        slot1 = {"activities": {"1": {"VolumeUp": {"type": "command", "action": "device_cmd",
                                                    "deviceId": "75563901", "command": "VolumeUp"}}},
                 "devices": {"75563901": {"Select": {"deviceId": "75563901", "command": "OK"}},
                             "2": {"Play": {"deviceId": "2", "command": "Play"}}}}
        return devices, activities, slot1

    def check_short_ids(self, out: Path) -> None:
        devs = json.loads((out / "config" / "devices.json").read_text())["devices"]
        ids = {d["name"]: d["id"] for d in devs}
        self.assertTrue(all(len(i) <= mig.RF_DEVICE_ID_MAX for i in ids.values()), ids)
        acts = json.loads((out / "config" / "activities.json").read_text())["activities"]
        self.assertEqual(acts[0]["deviceIds"], [ids["TV"], ids["Player"]])
        self.assertEqual(acts[0]["startSequence"][0]["deviceId"], ids["TV"])
        slot1 = json.loads((out / "remote_slot1_map.json").read_text())
        self.assertEqual(slot1["activities"]["1"]["VolumeUp"]["deviceId"], ids["TV"])
        self.assertEqual(sorted(slot1["devices"]), sorted([ids["TV"], ids["Player"]]))
        self.assertEqual(slot1["devices"][ids["TV"]]["Select"]["deviceId"], ids["TV"])
        self.assertEqual(slot1["devices"][ids["Player"]]["Play"]["deviceId"], ids["Player"])

    def test_long_ids_codex_folder(self):
        devices, activities, slot1 = self.long_id_config()
        codex = self.base / "harmony"
        write_json(codex / "config" / "devices.json", devices)
        write_json(codex / "config" / "activities.json", activities)
        write_json(codex / "remote_slot1_map.json", slot1)
        out = self.base / "out"
        mig.migrate(str(codex), str(out))
        self.check_short_ids(out)

    def test_long_ids_bundle(self):
        devices, activities, slot1 = self.long_id_config()
        bundle = self.base / "bundle.json"
        write_json(bundle, {"devices": devices, "activities": activities, "remote_slot1_map": slot1})
        out = self.base / "out"
        stats = mig.migrate(str(bundle), str(out))
        self.assertTrue(any("renumbered" in w for w in stats["warnings"]), stats["warnings"])
        self.check_short_ids(out)

    def test_short_ids_unchanged(self):
        devices = {"devices": [{"id": "1", "name": "TV"}, {"id": "12", "name": "Player"}]}
        acts = {"activities": [{"id": "1", "name": "Watch", "deviceIds": ["12"]}]}
        self.assertEqual(mig.shorten_long_device_ids(devices, acts, []), {})
        self.assertEqual([d["id"] for d in devices["devices"]], ["1", "12"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
