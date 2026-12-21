#!/usr/bin/env python3
"""
test_migrate_stock_config.py - Stock Logitech config migration (tools/migrate_hub_configs.py)

Builds a small stock /data/resources tree (DeviceList, ActivityList, MapList) and checks
device transports and power, activity inputs, and the remote maps generated from the stock
ButtonMaps and roles.
"""

import json
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import migrate_hub_configs as mig  # noqa: E402

TV, SOUNDBAR, PLAYER = 75563901, 67964582, 68073190
WATCH, LISTEN = 51097176, 43427356


def ir(name, transport=1):
    return {"Name": name, "KeyCode": f"G:Test 32 Bit:()(0x{abs(hash(name)) % 0xFFFFFFFF:08X})():3",
            "Raw": "", "TransportType": transport}


def press(*names):
    return [{"__type": "IRPressAction", "IRCommandName": n, "Order": i, "Duration": None} for i, n in enumerate(names)]


DEVICE_LIST = {"DevicesWithFeatures": [
    {"Device": {"Id-": TV, "Name": "TV", "Transport": 33, "ControlPort": 7, "PressMinRepeats": 1},
     "Commands": [ir(n) for n in ("PowerOn", "PowerOff", "Exit", "InputTv", "InputHdmi2", "Mute", "VolumeUp",
                                  "VolumeDown", "ChannelUp", "Return", "Select", "SmartHub", "0", "1", "2", "-", ".", "ENT",
                                  "InputHdmi1")]
     + [ir("HIDDirectionUp", 32), ir("DongleHome", 2)],
     "DeviceFeatures": [
         {"__type": "InputFeature", "InputType": 1, "InputDelay": 0,
          # the real stock shapes of a Samsung TV: the selecting command last, Exit presses (and a
          # delay) before it
          "Inputs": [{"InputName": "TV", "Actions": press("Exit", "Exit", "InputTv")},
                     {"InputName": "Smart Hub", "Actions": [
                         {"__type": "IRPressAction", "IRCommandName": "Exit", "Order": 0, "Duration": None},
                         {"__type": "IRDelayAction", "Order": 1, "Delay": 2000},
                         {"__type": "IRPressAction", "IRCommandName": "Exit", "Order": 2, "Duration": None},
                         {"__type": "IRPressAction", "IRCommandName": "SmartHub", "Order": 3, "Duration": None}]},
                     {"InputName": "HDMI 2", "Actions": press("InputHdmi2", "InputHdmi2")},
                     {"InputName": "Hdmi 2", "Actions": press("InputHdmi2")},
                     {"InputName": "Keyboard", "Actions": press("HIDDirectionUp")},
                     {"InputName": "Dongle", "Actions": press("DongleHome")},
                     {"InputName": "Tuner", "Actions": None},
                     {"InputName": "HDMI 1", "Actions": press("inputhdmi1")}]},
         {"__type": "PowerFeature", "PowerTypeId": 1, "PowerOnDelay": 5000, "IsPowerAlwaysOn": False,
          "PowerOnActions": press("PowerOn"), "PowerOffActions": press("PowerOff"), "PowerToggleActions": None}]},
    {"Device": {"Id-": SOUNDBAR, "Name": "Soundbar", "Transport": 1, "ControlPort": 7, "PressMinRepeats": 0},
     "Commands": [ir(n) for n in ("PowerToggle", "Source", "Mute", "VolumeUp", "VolumeDown")],
     "DeviceFeatures": [
         {"__type": "InputFeature", "InputType": 4, "InputDelay": 1000,
          "Inputs": [{"InputName": "eARC", "Actions": None}]},
         {"__type": "PowerFeature", "PowerTypeId": 2, "PowerOnDelay": 4000, "IsPowerAlwaysOn": False,
          "PowerOnActions": None, "PowerOffActions": None, "PowerToggleActions": press("PowerToggle")}]},
    {"Device": {"Id-": PLAYER, "Name": "Player", "Transport": 32, "ControlPort": 7},
     "Commands": [ir(n, 32) for n in ("Home", "Sleep", "Select", "Back", "DirectionUp", "Play")],
     "DeviceFeatures": [
         {"__type": "PowerFeature", "PowerTypeId": 1, "PowerOnDelay": 1500,
          "PowerOnActions": press("Home"), "PowerOffActions": press("Sleep")}]},
]}

ACTIVITY_LIST = {"Activities": [
    {"Id-": WATCH, "Name": "Watch TV", "Type": "VirtualTelevisionN", "ActivityOrder": 1, "StartScreen": "Favorites",
     "EnterActions": [],
     "LeaveActions": [],
     "Roles": [
         {"__type": "DisplayActivityRole", "DeviceId-": TV, "SelectedInput": {"Name": "TV"}, "PowerOnOrder": 1},
         {"__type": "VolumeActivityRole", "DeviceId-": SOUNDBAR, "SelectedInput": {"Name": "eARC"},
          "PowerOnOrder": 2}]},
    {"Id-": LISTEN, "Name": "Player", "Type": "VirtualGeneric", "ActivityOrder": 2, "StartScreen": "Commands",
     "EnterActions": [{"__type": "CommandActivityAction", "DeviceId-": PLAYER, "CommandName": "Home",
                       "ActionOrder": 5}],
     "LeaveActions": [],
     "Roles": [
         {"__type": "DisplayActivityRole", "DeviceId-": TV, "SelectedInput": {"Name": "HDMI 2"}, "PowerOnOrder": 1},
         {"__type": "PlayMovieActivityRole", "DeviceId-": PLAYER, "SelectedInput": None, "PowerOnOrder": 3},
         {"__type": "VolumeActivityRole", "DeviceId-": TV, "SelectedInput": {"Name": "HDMI 2"},
          "PowerOnOrder": 1}]},
]}


def hard(key, dev, cmd, long_cmd=None):
    b = {"__type": "HardRemoteButton", "ButtonKey": key,
         "ButtonAction": {"__type": "ButtonCommandAction", "DeviceId-": dev, "CommandName": cmd}}
    if long_cmd:
        b["ButtonLongPressAction"] = {"__type": "ButtonCommandAction", "DeviceId-": dev, "CommandName": long_cmd}
    return b


def gesture(key, dev, cmd, hold=None, double=None):
    def action(d, c):
        return {"__type": "ButtonCommandAction", "DeviceId-": d, "CommandName": c}
    return {"__type": "GestureRemoteButton", "ButtonKey": key, "ButtonState": 1, "FunctionGroupType": 0,
            "ButtonAction": action(dev, cmd) if cmd else None,
            "ButtonLongPressAction": action(*hold) if hold else None,
            "ButtonDoublePressAction": action(*double) if double else None}


def soft(index, dev, cmd, group=0):
    return {"__type": "SoftRemoteButton", "TextOnRemote": cmd, "FunctionGroupType": group,
            "MenuItem": {"IndexInMenu": index},
            "ButtonAction": {"__type": "ButtonCommandAction", "DeviceId-": dev, "CommandName": cmd}}


MAP_LIST = {"ButtonMaps": [
    # Only the "Watch TV" activity has a stock map; "Player" must get a role-based default
    {"ButtonMapIdentifier": f"16417Activity{WATCH}", "RemoteId-": 1234567, "Buttons": [
        hard("VolumeMute", SOUNDBAR, "Mute"),
        hard("PrevChannel", TV, "Return"),
        hard("Menu", TV, "SmartHub", long_cmd="Exit"),
        hard("Select", TV, "Select"),
        hard("TelevisionPower", TV, "PowerOn"),
        soft(1, TV, "Exit"),
        soft(0, TV, "SmartHub"),
        soft(0, TV, "Mute", group=2),
        # The stock number pad: FunctionGroupType 2 buttons named after their key. "-" and "." both
        # name the dash key: the last one wins, the other stays on screen. The hard Number1 below
        # wins over the pad's "1", which stays on screen.
        soft(1, TV, "1", group=2),
        soft(2, TV, "2", group=2),
        soft(10, TV, "-", group=2),
        soft(11, TV, "0", group=2),
        soft(12, TV, "ENT", group=2),
        soft(13, TV, ".", group=2),
        hard("Number1", TV, "Select"),
        # A digit outside the pad group stays an on-screen button
        soft(2, TV, "2"),
        # The stock gesture pad, as a real stock config has it: a swipe with a command, a swipe with
        # only a hold, a tap with a hold and a double tap; one cleared on the remote, one with a
        # client action, one with a command the device lacks
        gesture("SwipeUp", SOUNDBAR, "VolumeUp"),
        gesture("SwipeDown", SOUNDBAR, "VolumeDown"),
        gesture("SwipeLeft", None, None, hold=(TV, "Return")),
        gesture("Tap", PLAYER, "Play", hold=(TV, "Mute"), double=(PLAYER, "Home")),
        {"__type": "GestureRemoteButton", "ButtonKey": "SwipeRight", "ButtonState": 4, "ButtonAction": None},
        # cleared on the remote although it still carries a command: the stock pad ignores it too
        {**gesture("SwipeRight", SOUNDBAR, "VolumeUp"), "ButtonState": 4},
        {"__type": "GestureRemoteButton", "ButtonKey": "swiperight",
         "ButtonAction": {"__type": "ButtonClientAction", "ActionName": "PLAY_PAUSE_TOGGLE"}},
    ]},
    {"ButtonMapIdentifier": f"16417Device{TV}", "RemoteId-": 1234567, "Buttons": [
        hard("PrevChannel", TV, "Return"),
        hard("VolumeMute", TV, "Mute"),
        # the stock pad had gestures in activity maps only: one here is reported, not imported
        gesture("SwipeUp", TV, "VolumeUp"),
    ]},
]}


class StockMigrationTest(unittest.TestCase):

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        root = Path(cls.tmp.name)
        res = root / "src" / "data" / "resources"
        res.mkdir(parents=True)
        (res / "DeviceList.json").write_text(json.dumps(DEVICE_LIST))
        (res / "ActivityList.json").write_text(json.dumps(ACTIVITY_LIST))
        (res / "MapList.json").write_text(json.dumps(MAP_LIST))
        dest = root / "dest"
        cls.stats = mig.migrate(str(root / "src"), str(dest))
        cls.devices = {d["name"]: d for d in json.loads((dest / "config" / "devices.json").read_text())["devices"]}
        cls.activities = {a["name"]: a for a in
                          json.loads((dest / "config" / "activities.json").read_text())["activities"]}
        cls.slot1 = json.loads((dest / "remote_slot1_map.json").read_text())
        cls.slot2 = json.loads((dest / "remote_slot2_map.json").read_text())

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def warned(self, text):
        return any(text in w for w in self.stats["warnings"])

    def test_short_device_ids(self):
        self.assertEqual([self.devices[n]["id"] for n in ("TV", "Soundbar", "Player")], ["1", "2", "3"])

    def test_transport_bitmask(self):
        """Each command goes over its own TransportType: the IR + Bluetooth TV (33) becomes a
        Combined device with IR first, its Bluetooth command kept; a command of a transport
        Harmony-NG has none for (2, an RF dongle) is left out, with a warning"""
        tv = self.devices["TV"]
        self.assertEqual(tv["type"], "Combined")
        self.assertEqual(tv["transports"], ["ir", "bt"])
        cmds = {c["name"]: c for c in tv["commands"]}
        self.assertEqual((cmds["PowerOn"]["transport"], cmds["PowerOn"]["port"]), ("ir", 7))
        self.assertEqual(cmds["HIDDirectionUp"]["transport"], "bt")
        self.assertNotIn("port", cmds["HIDDirectionUp"])
        self.assertNotIn("DongleHome", cmds)
        self.assertNotIn("Connect", cmds)  # the Hub adds Connect and Disconnect to a Combined with bt
        self.assertTrue(self.warned("device 'TV': stock transport 33, migrated as a Combined device (ir, bt)"))
        self.assertTrue(self.warned("device 'TV': 1 RF dongle commands not migrated"))
        self.assertFalse(self.warned("Bluetooth commands not migrated"))
        self.assertEqual(self.devices["Player"]["type"], "BT")
        self.assertNotIn("transports", self.devices["Player"])
        self.assertEqual(self.devices["Soundbar"]["type"], "IR")
        self.assertNotIn("transport", self.devices["Soundbar"]["commands"][0])

    def test_press_min_repeats(self):
        """The account's PressMinRepeats becomes the device's pressMinRepeats (0 kept); none
        is written for a device without it (the Hub then uses 3, as stock does)"""
        self.assertEqual(self.devices["TV"].get("pressMinRepeats"), 1)
        self.assertEqual(self.devices["Soundbar"].get("pressMinRepeats"), 0)
        self.assertNotIn("pressMinRepeats", self.devices["Player"])

    def test_power_feature(self):
        tv = self.devices["TV"]
        self.assertEqual(tv["powerOnDelay"], 5000)
        self.assertEqual([s["command"] for s in tv["powerOnSequence"]], ["PowerOn"])
        self.assertEqual([s["command"] for s in tv["powerOffSequence"]], ["PowerOff"])
        sb = self.devices["Soundbar"]
        self.assertEqual(sb["powerOnDelay"], 4000)
        self.assertEqual(sb["powerOnSequence"], [])
        self.assertEqual(sb["powerOffSequence"], [])
        self.assertEqual([s["command"] for s in self.devices["Player"]["powerOffSequence"]], ["Sleep"])

    def test_activity_inputs(self):
        watch = self.activities["Watch TV"]
        self.assertEqual(watch["deviceIds"], ["1", "2"])
        self.assertEqual([(s["deviceId"], s["command"]) for s in watch["startSequence"]],
                         [("1", "Exit"), ("1", "Exit"), ("1", "InputTv")])
        self.assertTrue(self.warned("input 'eARC' on 'Soundbar' not migrated"))
        player = self.activities["Player"]
        self.assertEqual([(s["deviceId"], s["command"]) for s in player["startSequence"]],
                         [("1", "InputHdmi2"), ("1", "InputHdmi2"), ("3", "Home")])
        self.assertEqual([s["order"] for s in player["startSequence"]], [0, 1, 2])

    def test_stock_activity_run_order_and_delay_units(self):
        actions = {
            "EnterActions": [
                {"CommandName": "Route", "ActionOrder": 10},
                {"CommandName": "Output", "ActionOrder": 11},
                {"CommandName": "Input", "ActionOrder": "2"},
                {"__type": "DelayActivityAction", "ActionOrder": 3, "Duration": 5},
            ],
            "LeaveActions": [
                {"CommandName": "Off", "ActionOrder": 2},
                {"CommandName": "Exit", "ActionOrder": 0},
                {"__type": "DelayActivityAction", "ActionOrder": 1, "Duration": "0.5"},
            ],
        }
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "ActivityList.json"
            path.write_text(json.dumps({"Activities": [{**ACTIVITY_LIST["Activities"][0], **actions}]}))
            devices = Path(tmp) / "DeviceList.json"
            devices.write_text(json.dumps(DEVICE_LIST))
            result, _ = mig.migrate_stock_activities(str(path), str(devices))
        activity = result["activities"][0]
        start = activity["startSequence"]
        stop = activity["stopSequence"]
        self.assertEqual([s["command"] for s in start], ["Exit", "Exit", "InputTv", "Input", "", "Route", "Output"])
        self.assertEqual([s["command"] for s in stop], ["Exit", "", "Off"])
        self.assertEqual([s["order"] for s in stop], [0, 1, 2])
        self.assertEqual((start[4]["delay"], stop[1]["delay"]), (5000, 500))

    def test_stock_fallback_and_canonical_steps(self):
        actions = [{"CommandName": "B", "ActionOrder": None, "Order": 2},
                   {"CommandName": "A", "ActionOrder": 1},
                   {"CommandName": "C", "ActionOrder": 2}]
        canonical = [{"type": "Delay", "delay": 250}, {"type": "Delay", "delay": 0}]
        result, _ = mig.sanitize_activities_json({"activities": [
            {"id": "1", "EnterActions": actions, "LeaveActions": [
                {"__type": "DelayActivityAction", "Duration": 3, "delay": 120},
                {"__type": "DelayActivityAction", "Duration": "invalid"},
                {"__type": "DelayActivityAction", "Duration": 5, "delay_ms": 0}]},
            {"id": "2", "startSequence": canonical, "EnterActions": actions},
        ]})
        first, second = result["activities"]
        self.assertEqual([s["command"] for s in first["startSequence"]], ["A", "B", "C"])
        self.assertEqual([s["delay"] for s in first["stopSequence"]], [120, 0, 0])
        self.assertEqual([s["delay"] for s in second["startSequence"]], [250, 0])

    def test_device_inputs(self):
        """InputFeature.Inputs[] becomes the device's input list (docs/API.md 3.2): an input is an
        entry, named as in stock, with the migrated name of its command (sent once or repeated), or
        of its last command when it has several (the Exit presses before it are not kept, with a
        warning); one without actions, of a command not migrated, a name listed twice and every
        input of a device that cycles (InputType 4) are left out, with a warning"""
        self.assertEqual(self.devices["TV"].get("inputs"), [{"name": "TV", "command": "InputTv"},
                                                          {"name": "Smart Hub", "command": "SmartHub"},
                                                          {"name": "HDMI 2", "command": "InputHdmi2"},
                                                          {"name": "Keyboard", "command": "HIDDirectionUp"},
                                                          {"name": "HDMI 1", "command": "InputHdmi1"}])
        self.assertTrue(self.warned("input 'TV' takes its last command, InputTv (stock sends Exit, Exit, InputTv; "
                                    "the commands before it are not kept)"))
        self.assertTrue(self.warned("input 'Smart Hub' takes its last command, SmartHub (stock sends Exit, Exit, "
                                    "SmartHub; the commands before it are not kept)"))
        self.assertTrue(self.warned("input 'Dongle' not in its input list (command 'DongleHome' not migrated)"))
        self.assertTrue(self.warned("input 'Tuner' not in its input list (no command)"))
        self.assertFalse(self.warned("input 'Hdmi 2' listed twice"))  # the same input again (other case): silent
        self.assertNotIn("inputs", self.devices["Soundbar"])
        self.assertTrue(self.warned("device 'Soundbar': 1 inputs not migrated as its input list (stock InputType 4"))
        self.assertNotIn("inputs", self.devices["Player"])

    def test_stock_activity_map(self):
        watch_id = self.activities["Watch TV"]["id"]
        m = self.slot1["activities"][watch_id]
        self.assertEqual(m["VolumeMute"], {"type": "command", "action": "device_cmd", "deviceId": "2",
                                           "command": "Mute"})
        self.assertEqual(m["Back"]["command"], "Return")
        self.assertEqual(m["Menu"]["command"], "SmartHub")
        self.assertEqual(m["Menu"]["longPress"], {"type": "command", "action": "device_cmd",
                                                  "deviceId": "1", "command": "Exit"})
        self.assertNotIn("TelevisionPower", m)
        self.assertTrue(self.warned("stock key 'TelevisionPower' has no hub_rf button name"))
        self.assertEqual([b["label"] for b in m["screen_buttons"]], ["SmartHub", "Exit", "2", "Mute", "1", "-"])

    def test_stock_gestures(self):
        watch_id = self.activities["Watch TV"]["id"]
        m = self.slot1["activities"][watch_id]
        gestures = {k: (v.get("deviceId"), v.get("command")) for k, v in m.items() if k.startswith("Swipe") or k == "Tap"}
        # SwipeLeft had only a hold (now longPress), SwipeRight was cleared or a client action: no key
        bar, tv, player = self.devices["Soundbar"]["id"], self.devices["TV"]["id"], self.devices["Player"]["id"]
        self.assertEqual(gestures, {"SwipeUp": (bar, "VolumeUp"), "SwipeDown": (bar, "VolumeDown"),
                                    "SwipeLeft": (None, None), "Tap": (player, "Play")})
        self.assertEqual(m["SwipeLeft"]["longPress"],
                         {"type": "command", "action": "device_cmd", "deviceId": tv, "command": "Return"})
        self.assertEqual(m["Tap"]["longPress"],
                         {"type": "command", "action": "device_cmd", "deviceId": tv, "command": "Mute"})
        self.assertEqual(m["Tap"]["doublePress"],
                         {"type": "command", "action": "device_cmd", "deviceId": player, "command": "Home"})
        # what hub_rf still has no place for is said, not dropped quietly
        warning = next(w for w in self.stats["warnings"] if w.startswith(f"activity {watch_id}: not supported"))
        self.assertIn("1 non-command gestures", warning)
        self.assertNotIn(" gestures,", warning.replace("non-command gestures", ""))
        # a gesture in a device map: reported, no key
        tv = self.devices["TV"]["id"]
        self.assertNotIn("SwipeUp", self.slot1["devices"][tv])
        self.assertTrue(self.warned(f"device {tv}: not supported by hub_rf, dropped: 1 gestures"))
        # the gestures are no on-screen buttons
        self.assertFalse(any(b["command"] in ("VolumeUp", "VolumeDown", "Play") for b in m["screen_buttons"]))

    def test_stock_number_pad(self):
        watch_id = self.activities["Watch TV"]["id"]
        m = self.slot1["activities"][watch_id]
        pad = {k: (v["deviceId"], v["command"]) for k, v in m.items() if k.startswith("Number")}
        self.assertEqual(pad, {"Number0": ("1", "0"), "Number1": ("1", "Select"), "Number2": ("1", "2"),
                               "NumberPlus": ("1", "."), "NumberEnter": ("1", "ENT")})
        # The pad buttons are keys, not on-screen buttons; one that gets no key stays on screen
        screen = [b["command"] for b in m["screen_buttons"]]
        self.assertNotIn("ENT", screen)
        self.assertNotIn(".", screen)
        self.assertNotIn("0", screen)
        self.assertEqual(screen.count("2"), 1)
        self.assertEqual(screen.count("1"), 1, "the pad's 1, under the hard Number1, is lost")
        self.assertEqual(screen.count("-"), 1, "the first dash button is lost")

    def test_number_pad_first(self):
        """The stock remote opened Watch TV (StartScreen "Favorites", no favourite channels
        imported) on its number pad: its map says so; Player (no stock map) does not, nor the
        Companion's map"""
        watch_id, player_id = self.activities["Watch TV"]["id"], self.activities["Player"]["id"]
        self.assertEqual(self.slot1["activities"][watch_id].get("startPage"), "numpad")
        self.assertNotIn("startPage", self.slot1["activities"][player_id])
        self.assertFalse(any("startPage" in a for a in self.slot2["activities"].values()))
        self.assertFalse(any("numpadFirst" in a for m in (self.slot1, self.slot2)
                             for a in m["activities"].values()), "the old field is not written")

    def test_number_pad_first_needs_pad_digits_and_start_screen(self):
        """Only an activity whose stock start screen comes before its commands and whose digit
        keys came from its number pad buttons opens on the pad"""
        devices = {"devices": [{"id": "1", "name": "TV",
                                "commands": [{"name": n} for n in ("1", "2", "ENT", "A")]}]}
        acts = {str(10 + i): str(i) for i in range(6)}
        maps = {
            "0": [soft(0, TV, "1", group=2), soft(1, TV, "2", group=2)],   # Favorites, pad digits
            "1": [soft(0, TV, "1", group=2)],                              # Commands
            "2": [soft(0, TV, "ENT", group=2), soft(1, TV, "A")],          # Favorites, no digit
            "3": [soft(0, TV, "1"), soft(1, TV, "2")],                     # digits outside the pad
            "4": [soft(0, TV, "1", group=2), hard("Number1", TV, "A")],    # the hard key has the digit
            "5": [soft(0, TV, "2", group=2)],                              # NumberPad
        }
        screens = {"0": "Favorites", "1": "Commands", "2": "Favorites", "3": "Favorites", "4": "favorites",
                   "5": "NumberPad"}
        stock = {"ButtonMaps": [{"ButtonMapIdentifier": f"16417Activity{sid}", "RemoteId-": 1, "Buttons": b}
                                for sid, b in ((k, maps[v]) for k, v in acts.items())]}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "MapList.json"
            path.write_text(json.dumps(stock))
            out = mig.generate_stock_remote_maps(str(path), devices, {str(TV): "1"}, acts, [], screens)
            no_screens = mig.generate_stock_remote_maps(str(path), devices, {str(TV): "1"}, acts, [])
        first = {aid: a["startPage"] for aid, a in out[0]["activities"].items() if "startPage" in a}
        self.assertEqual(first, {"0": "numpad", "5": "numpad"})
        self.assertFalse(any("startPage" in a for a in no_screens[0]["activities"].values()))

    def test_stock_start_screens(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "ActivityList.json"
            path.write_text(json.dumps(ACTIVITY_LIST))
            screens = mig.stock_activity_start_screens(str(path), {str(WATCH): "1", str(LISTEN): "2"})
        self.assertEqual(screens, {"1": "Favorites", "2": "Commands"})

    def test_default_map_number_pad(self):
        """An activity without a stock map gets the dash and Enter keys by the stock names too"""
        m = self.slot1["activities"][self.activities["Player"]["id"]]
        self.assertEqual((m["NumberPlus"]["deviceId"], m["NumberPlus"]["command"]), ("1", "-"))
        self.assertEqual((m["NumberEnter"]["deviceId"], m["NumberEnter"]["command"]), ("1", "ENT"))
        self.assertEqual(m["Number0"]["command"], "0")

    def test_default_dash_and_enter_follow_the_digits(self):
        """The default dash and Enter keys go to the device the digits went to, never to another
        device of the activity; an activity without digits gets neither"""
        cmds = lambda *names: [{"name": n} for n in names]
        devices = {"devices": [
            {"id": "1", "name": "TV", "commands": cmds("-", "Enter")},
            {"id": "2", "name": "Box", "commands": cmds(*[str(i) for i in range(10)])},
            {"id": "3", "name": "Player", "commands": cmds("Enter")},
        ]}
        activities = {"activities": [{"id": "10", "deviceIds": ["1", "2"]}, {"id": "11", "deviceIds": ["3"]}]}
        roles = {"10": {"DisplayActivityRole": "1", "ChannelChangingActivityRole": "1"}}
        m = mig.generate_default_remote_map(activities, devices, "remote", roles)["activities"]
        self.assertEqual(m["10"]["Number5"]["deviceId"], "2")
        self.assertNotIn("NumberPlus", m["10"], "the dash key went to another device than the digits")
        self.assertNotIn("NumberEnter", m["10"], "the Enter key went to another device than the digits")
        self.assertNotIn("NumberEnter", m["11"], "an activity without digits got an Enter key")
        devices["devices"][1]["commands"] += cmds("-", "ENT")
        m = mig.generate_default_remote_map(activities, devices, "remote", roles)["activities"]
        self.assertEqual((m["10"]["NumberPlus"]["deviceId"], m["10"]["NumberPlus"]["command"]), ("2", "-"))
        self.assertEqual((m["10"]["NumberEnter"]["deviceId"], m["10"]["NumberEnter"]["command"]), ("2", "ENT"))

    def test_screen_buttons_of_one_index_keep_the_map_order(self):
        """Screen buttons with the same group and index keep the order of the map, also a pad
        button that goes back to the screen because a hard key has its key"""
        devices = {"devices": [{"id": "1", "name": "TV", "commands": [{"name": n} for n in ("1", "A", "B", "C")]}]}
        stock = {"ButtonMaps": [{"ButtonMapIdentifier": f"16417Activity{WATCH}", "RemoteId-": 1, "Buttons": [
            soft(4, TV, "A"), soft(4, TV, "1", group=2), soft(4, TV, "B", group=2), hard("Number1", TV, "1"), soft(4, TV, "C")]}]}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "MapList.json"
            path.write_text(json.dumps(stock))
            maps = mig.generate_stock_remote_maps(str(path), devices, {str(TV): "1"}, {str(WATCH): "10"}, [])
        screen = maps[0]["activities"]["10"]["screen_buttons"]
        self.assertEqual([b["command"] for b in screen], ["A", "C", "1", "B"])

    def test_pad_only_touch_remote_keeps_slot_1(self):
        """A touchscreen map whose screen buttons are all number pad keys still goes first, ahead
        of a Companion map listed before it"""
        devices = {"devices": [{"id": "1", "name": "TV", "commands": [{"name": n} for n in ("1", "2", "VolumeUp")]}]}
        stock = {"ButtonMaps": [
            {"ButtonMapIdentifier": f"16422Activity{WATCH}", "RemoteId-": 1, "Buttons": [hard("VolumeUp", TV, "VolumeUp")]},
            {"ButtonMapIdentifier": f"16417Activity{WATCH}", "RemoteId-": 1, "Buttons": [
                soft(1, TV, "1", group=2), soft(2, TV, "2", group=2)]},
        ]}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "MapList.json"
            path.write_text(json.dumps(stock))
            maps = mig.generate_stock_remote_maps(str(path), devices, {str(TV): "1"}, {str(WATCH): "10"}, [])
        self.assertEqual(maps[0]["remote"], "Stock remote 16417")
        self.assertEqual(maps[0]["activities"]["10"]["Number1"]["command"], "1")

    def test_smart_control_gesture_keys_are_not_imported(self):
        """The stock config copies the gestures to the Smart Control's maps as keys named like them:
        that remote has no gesture screen, so they are reported, not bound; the touchscreen remote's
        gestures are bound"""
        devices = {"devices": [{"id": "1", "name": "TV", "commands": [{"name": n} for n in ("VolumeUp", "Play")]}]}
        stock = {"ButtonMaps": [
            {"ButtonMapIdentifier": f"16414Activity{WATCH}", "RemoteId-": 1, "Buttons": [
                hard("VolumeUp", TV, "VolumeUp"), hard("SwipeUp", TV, "VolumeUp"), hard("Tap", TV, "Play")]},
            {"ButtonMapIdentifier": f"16417Activity{WATCH}", "RemoteId-": 1, "Buttons": [
                gesture("SwipeUp", TV, "VolumeUp"), gesture("Tap", TV, "Play")]},
        ]}
        warnings = []
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "MapList.json"
            path.write_text(json.dumps(stock))
            maps = {m["remote"]: m for m in mig.generate_stock_remote_maps(str(path), devices, {str(TV): "1"},
                                                                           {str(WATCH): "10"}, warnings)}
        smart = maps["Stock remote 16414"]["activities"]["10"]
        touch = maps["Stock remote 16417"]["activities"]["10"]
        self.assertEqual(sorted(smart), ["VolumeUp"])
        self.assertEqual({k: v["command"] for k, v in touch.items()}, {"SwipeUp": "VolumeUp", "Tap": "Play"})
        self.assertIn("activity 10: not supported by hub_rf, dropped: 2 gestures", warnings)
        self.assertFalse(any("has no hub_rf button name" in w for w in warnings))

    def test_home_control_keys(self):
        """The stock home control keys of an Elite or Companion (HomeControl1..4, HomeControlPlus,
        HomeControlMinus) are bound to the keys hub_rf names Ha1..Ha4, RockerUp and RockerDown, with
        their hold, in activity and device maps; none is skipped as a key without a hub_rf name"""
        cmds = ("Mode1", "Mode2", "Mode3", "Mode4", "LevelUp", "LevelDown", "Dim")
        devices = {"devices": [{"id": "1", "name": "Receiver", "commands": [{"name": n} for n in cmds]}]}
        stock_keys = ("HomeControl1", "HomeControl2", "HomeControl3", "HomeControl4", "HomeControlPlus",
                      "HomeControlMinus")
        buttons = [hard(k, TV, c) for k, c in zip(stock_keys, cmds)]
        buttons[4]["ButtonLongPressAction"] = {"__type": "ButtonCommandAction", "DeviceId-": TV, "CommandName": "Dim"}
        stock = {"ButtonMaps": [
            {"ButtonMapIdentifier": f"16417Activity{WATCH}", "RemoteId-": 1, "Buttons": buttons},
            {"ButtonMapIdentifier": f"16422Device{TV}", "RemoteId-": 1, "Buttons": [hard("homecontrolminus", TV, "Dim")]},
        ]}
        warnings = []
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "MapList.json"
            path.write_text(json.dumps(stock))
            maps = {m["remote"]: m for m in mig.generate_stock_remote_maps(str(path), devices, {str(TV): "1"},
                                                                           {str(WATCH): "10"}, warnings)}
        act = maps["Stock remote 16417"]["activities"]["10"]
        self.assertEqual({k: (v["deviceId"], v["command"]) for k, v in act.items()},
                         {"Ha1": ("1", "Mode1"), "Ha2": ("1", "Mode2"), "Ha3": ("1", "Mode3"), "Ha4": ("1", "Mode4"),
                          "RockerUp": ("1", "LevelUp"), "RockerDown": ("1", "LevelDown")})
        self.assertEqual(act["RockerUp"]["longPress"],
                         {"type": "command", "action": "device_cmd", "deviceId": "1", "command": "Dim"})
        self.assertEqual(maps["Stock remote 16422"]["devices"]["1"]["RockerDown"]["command"], "Dim")
        self.assertFalse(any("has no hub_rf button name" in w for w in warnings), warnings)

    def test_stock_device_map(self):
        self.assertEqual(self.slot1["devices"]["1"]["Back"]["command"], "Return")
        self.assertEqual(self.slot1["devices"]["1"]["VolumeMute"]["command"], "Mute")

    def test_default_map_uses_roles(self):
        player_id = self.activities["Player"]["id"]
        m = self.slot1["activities"][player_id]
        self.assertEqual((m["VolumeUp"]["deviceId"], m["VolumeUp"]["command"]), ("1", "VolumeUp"))
        self.assertEqual((m["Select"]["deviceId"], m["Select"]["command"]), ("3", "Select"))
        self.assertEqual((m["Back"]["deviceId"], m["Back"]["command"]), ("3", "Back"))
        companion = self.slot2["activities"][self.activities["Watch TV"]["id"]]
        self.assertEqual((companion["VolumeMute"]["deviceId"], companion["VolumeMute"]["command"]), ("2", "Mute"))
        self.assertEqual((companion["Back"]["deviceId"], companion["Back"]["command"]), ("1", "Return"))

    def test_convert_hid_code(self):
        self.assertEqual(mig.convert_hid_code("HID:07:0027"), "HID:07:0027")
        self.assertEqual(mig.convert_hid_code("G:HID(0x07, 0x0028)"), "HID:07:0028")
        self.assertEqual(mig.convert_hid_code("G:HID 16 Bit:()(07000027)():1"), "HID:07:0027")
        self.assertEqual(mig.convert_hid_code("G:HID 16 Bit:()(0C000041)():1"), "HID:0C:0041")

    def test_convert_hid_code_keeps_modifiers(self):
        """Issue #724: Win+1 and the like keep their modifier, as the key name the Hub sends."""
        check = mig.convert_hid_code_checked
        # a modifier usage (E0 to E7) beside the key, in its own bracket or the key's
        self.assertEqual(check("G:HID 16 Bit:(070000E3)(0700001E)():1"), ("win+1", ""))
        self.assertEqual(check("G:HID 16 Bit:()(070000E00700001B)():1"), ("ctrl+x", ""))
        self.assertEqual(check("G:HID 16 Bit:()(0700001E)(070000E3):1"), ("win+1", ""))
        # a modifier byte: right Alt and left Shift, written in hub_btstack's order
        # (an unverified form: kept, and named for a check)
        code, note = check("G:HID 16 Bit:(42)(0700003D)():1")
        self.assertEqual(code, "shift+alt+f4")
        self.assertIn("short bracket", note)
        code, note = check("G:HID 16 Bit:(08)(07000052)():1")
        self.assertEqual(code, "win+up")
        self.assertIn("win", note)
        # no modifier: unchanged
        self.assertEqual(check("G:HID 16 Bit:()(0700001E)():1"), ("HID:07:001E", ""))
        # a modifier the key-name form cannot carry is reported, not silently dropped
        code, lost = check("G:HID 16 Bit:(01)(0C0000E9)():1")
        self.assertEqual(code, "HID:0C:00E9")
        self.assertIn("ctrl", lost)
        code, lost = check("G:HID 16 Bit:(LGUI)(0700001E)():1")
        self.assertEqual(code, "HID:07:001E")
        self.assertTrue(lost)

    def test_convert_hid_code_stock_middle_byte(self):
        """Issue #724: stock codes carry the modifier byte in the middle of the eight-digit usage,
        PP MM UUUU (codes from a real stock DeviceList.json)."""
        check = mig.convert_hid_code_checked
        self.assertEqual(check("G:HID 16 Bit:()(0708001E)():1"), ("win+1", ""))
        self.assertEqual(check("G:HID 16 Bit:()(07080022)():1"), ("win+5", ""))
        self.assertEqual(check("G:HID 16 Bit:()(07550026)():1"), ("ctrl+alt+9", ""))
        self.assertEqual(check("G:HID 16 Bit:()(07330004)():1"), ("ctrl+shift+a", ""))
        self.assertEqual(check("G:HID 16 Bit:()(07440058)():1"), ("alt+enter", ""))
        self.assertEqual(check("G:HID 16 Bit:()(0722002B)():1"), ("shift+tab", ""))
        # a modifier alone: its own usage, sent as a key
        self.assertEqual(check("G:HID 16 Bit:()(07080000)():1"), ("HID:07:00E3", ""))
        self.assertEqual(check("G:HID 16 Bit:()(070000E2)():1"), ("HID:07:00E2", ""))
        # Logitech's own "Win+Alt+Enter" holds 0x52: its bits are kept as they are
        self.assertEqual(check("G:HID 16 Bit:()(07520058)():1"), ("ctrl+shift+alt+enter", ""))
        # a modifier on a key without a name (Print Screen) is still reported, not dropped silently
        code, lost = check("G:HID 16 Bit:()(07040046)():1")
        self.assertEqual(code, "HID:07:0046")
        self.assertIn("alt", lost)

    def test_dropped_modifier_warns(self):
        """A Bluetooth command whose modifier cannot be kept is named in a warning."""
        warnings = []
        stock = {"DevicesWithFeatures": [{
            "Device": {"Id": "77", "Name": "PC", "Type": "Computer", "Transport": 32},
            "Commands": [
                {"Name": "Pinned1", "KeyCode": "G:HID 16 Bit:(070000E3)(0700001E)():1"},
                {"Name": "CtrlVolUp", "KeyCode": "G:HID 16 Bit:(01)(0C0000E9)():1"},
                {"Name": "AltF4", "KeyCode": "G:HID 16 Bit:(04)(0700003D)():1"},
            ],
        }]}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "DeviceList.json"
            path.write_text(json.dumps(stock))
            dev = mig.migrate_stock_devices(str(path), warnings=warnings)["devices"][0]
        codes = {c["name"]: c["keyCode"] for c in dev["commands"]}
        self.assertEqual(codes["Pinned1"], "win+1")
        self.assertEqual(codes["CtrlVolUp"], "HID:0C:00E9")
        self.assertEqual(codes["AltF4"], "alt+f4")
        # a dropped modifier and a guessed one are named; a modifier usage (E0 to E7) is not
        self.assertTrue(any("CtrlVolUp" in w and "AltF4" in w and "Pinned1" not in w for w in warnings),
                        warnings)


if __name__ == "__main__":
    unittest.main()
