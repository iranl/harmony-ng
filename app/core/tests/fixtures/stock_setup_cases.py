#!/usr/bin/env python3
"""Records what tools/migrate_hub_configs.py makes of a stock Hub's Logitech setup, for
hng_core::hub::stock_setup's test (stock_setup_cases.json).

Each case is the stock files (DeviceList.json, ActivityList.json, MapList.json as text), the
files the migration writes (parsed) and its warnings. The cases are every stock import the
Python tool's own tests make (tests/test_migrate_*.py, run with migrate_directory recorded),
the remote maps those tests make directly, and the synthetic cases below, for the branches
those tests do not reach.

    python stock_setup_cases.py --repo <checkout> > stock_setup_cases.json

--private <backup.tar>... records the stock files of Hub backups instead (to compare with a
real setup on this computer only: the output holds that home's devices; never commit it).
"""

import argparse
import copy
import inspect
import json
import os
import shutil
import sys
import tarfile
import tempfile
import unittest

STOCK_FILES = ("DeviceList.json", "ActivityList.json", "MapList.json")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True, help="a checkout with tools/ and tests/")
    ap.add_argument("--private", nargs="*", default=[], help="Hub backups (.tar) to record instead")
    args = ap.parse_args()
    sys.path.insert(0, os.path.join(args.repo, "tools"))
    import migrate_hub_configs as mig

    original = mig.migrate_directory
    cases = []
    inside = [False]  # in a migration: its inner calls are not cases of their own

    def run_case(name, inputs):
        with tempfile.TemporaryDirectory() as tmp:
            res = os.path.join(tmp, "resources")
            os.makedirs(res)
            for fname, text in inputs.items():
                if text is not None:
                    with open(os.path.join(res, fname), "w", encoding="utf-8", newline="") as f:
                        f.write(text)
            out = os.path.join(tmp, "out")
            inside[0] = True
            try:
                stats = original(res, out)
            except Exception as e:  # the tool stops: nothing is brought in
                return {"kind": "stock", "name": name, "inputs": inputs, "error": f"{type(e).__name__}: {e}"}
            finally:
                inside[0] = False
            files = {}
            for root, _dirs, names in os.walk(out):
                for n in names:
                    rel = os.path.relpath(os.path.join(root, n), out).replace(os.sep, "/")
                    with open(os.path.join(root, n), encoding="utf-8") as f:
                        files[rel] = json.load(f)
        return {"kind": "stock", "name": name, "inputs": inputs, "files": files,
                "warnings": stats["warnings"], "devices": stats["devices"], "activities": stats["activities"]}

    def caller():
        for fr in inspect.stack():
            if os.path.basename(fr.filename).startswith("test_migrate_"):
                return f"{os.path.basename(fr.filename)[:-3]}.{fr.function}"
        return "?"

    def stock_inputs(root):
        """The stock files migrate_directory would import from root: none when it finds a
        Harmony-NG or codex config there (not the stock path)."""
        res_dir = next((c for c in (os.path.join(root, "data", "resources"), os.path.join(root, "resources"), root)
                        if os.path.isfile(os.path.join(c, "DeviceList.json"))), None)
        cfg = any(os.path.isfile(os.path.join(c, "config", "devices.json")) or os.path.isfile(os.path.join(c, "devices.json"))
                  for c in (os.path.join(root, "data", "harmony"), os.path.join(root, "data", "codex"),
                            os.path.join(root, "codex"), root))
        if not res_dir or cfg:
            return None
        inputs = {}
        for fname in STOCK_FILES:
            p = os.path.join(res_dir, fname)
            inputs[fname] = open(p, encoding="utf-8", newline="").read() if os.path.isfile(p) else None
        return inputs

    if args.private:
        for path in args.private:
            with tarfile.open(path) as tar:
                inputs = {}
                for fname in STOCK_FILES:
                    try:
                        inputs[fname] = tar.extractfile(f"data/resources/{fname}").read().decode("utf-8")
                    except KeyError:
                        inputs[fname] = None
            cases.append(run_case(os.path.basename(path), inputs))
        json.dump(cases, sys.stdout, indent=1, ensure_ascii=False)
        return

    def recorded_directory(source_root, dest):
        inputs = stock_inputs(source_root)
        if inputs:
            cases.append(run_case(caller(), inputs))
        inside[0] = True
        try:
            return original(source_root, dest)
        finally:
            inside[0] = False

    stock_maps = mig.generate_stock_remote_maps
    default_map = mig.generate_default_remote_map

    def recorded_stock_maps(map_list_path, devices_obj, dev_map, act_map, warnings):
        if inside[0]:
            return stock_maps(map_list_path, devices_obj, dev_map, act_map, warnings)
        case = {"kind": "maps", "name": caller(), "map_list": open(map_list_path, encoding="utf-8").read(),
                "devices": copy.deepcopy(devices_obj), "dev_map": dict(dev_map), "act_map": dict(act_map)}
        mine = []
        out = stock_maps(map_list_path, devices_obj, dev_map, act_map, mine)
        warnings.extend(mine)
        case.update(maps=copy.deepcopy(out), warnings=mine)
        cases.append(case)
        return out

    def recorded_default_map(activities_obj, devices_obj, remote_name, roles=None, only_activities=None):
        out = default_map(activities_obj, devices_obj, remote_name, roles, only_activities)
        if not inside[0]:
            cases.append({"kind": "default_map", "name": caller(), "activities": copy.deepcopy(activities_obj),
                          "devices": copy.deepcopy(devices_obj), "remote": remote_name, "roles": roles,
                          "only": only_activities, "map": copy.deepcopy(out)})
        return out

    mig.migrate_directory = recorded_directory
    mig.generate_stock_remote_maps = recorded_stock_maps
    mig.generate_default_remote_map = recorded_default_map

    suite = unittest.defaultTestLoader.discover(os.path.join(args.repo, "tests"), pattern="test_migrate_*.py")
    result = unittest.TextTestRunner(stream=open(os.devnull, "w")).run(suite)
    # Windows has no owner-only file modes: the bundle test that checks them cannot pass there
    failed = [f for f in result.failures + result.errors
              if not (os.name == "nt" and "test_secrets_owner_only" in f[0].id())]
    if failed:
        sys.exit(f"the Python tool's tests failed: {failed}")

    for name, inputs in synthetic():
        cases.append(run_case(name, inputs))
    # one case a line: the file stays small and a changed case shows as one line in a diff
    sys.stdout.write("[\n" + ",\n".join(json.dumps(c, ensure_ascii=False, separators=(",", ":")) for c in cases)
                     + "\n]\n")


def press(*names, durations=None):
    return [{"__type": "IRPressAction", "IRCommandName": n, "Order": i,
             "Duration": (durations or {}).get(n)} for i, n in enumerate(names)]


def cmd(name, transport=1, **more):
    c = {"Name": name, "KeyCode": "", "Raw": "", "TransportType": transport}
    c.update(more)
    return c


def action(dev, command):
    return {"__type": "ButtonCommandAction", "DeviceId-": dev, "CommandName": command}


def hard(key, dev, command, **more):
    b = {"__type": "HardRemoteButton", "ButtonKey": key, "ButtonAction": action(dev, command)}
    b.update(more)
    return b


def soft(index, dev, command, group=0, text=None):
    return {"__type": "SoftRemoteButton", "TextOnRemote": command if text is None else text,
            "FunctionGroupType": group, "MenuItem": {"IndexInMenu": index}, "ButtonAction": action(dev, command)}


def synthetic():
    """Stock setups for the branches the Python tool's tests do not reach."""
    tv, amp, box, kbd, odd, bridge, lamp = 11111111, 22222222, 33333333, 44444444, 55555555, 66666666, 77777777
    watch, game, music, off = 90000001, 90000002, 90000003, -1
    devices = {"DevicesWithFeatures": [
        {"Device": {"Id-": tv, "Name": "Big TV", "Manufacturer": "Acme", "Model": "T1", "Transport": "1",
                    "ControlPort": 0, "InterDeviceDelay": "700", "InterKeyDelay": 0, "HoldInterKeyDelay": 2.5,
                    "DefaultInterDeviceDelay": "soon", "PressMinRepeats": 30},
         "Commands": [cmd("PowerOn", Id=5), cmd("PowerOff", **{"Id-": 6}), cmd("InputHdmi1", KeyCode="G:HID(0x07, 0x0028)"),
                      cmd("Mute", Raw="(070027)"), cmd("VolumeUp"), cmd("VolumeDown"), cmd(""), cmd("Menu"),
                      cmd("DirectionUp"), cmd("DirectionDown"), cmd("Select"), cmd("Exit"), cmd("Guide"),
                      cmd("Info"), cmd("Red"), cmd("Green"), cmd("Yellow"), cmd("Blue"), cmd("Live"),
                      cmd("ChannelUp"), cmd("ChannelDown")]
                     + [cmd(str(d)) for d in range(10)] + [cmd("Enter"), cmd("."), cmd("HidKey", 32)],
         "DeviceFeatures": [
             {"__type": "InputFeature", "InputType": 1, "InputDelay": 0,
              "Inputs": [{"InputName": "HDMI 1", "Actions": press("InputHdmi1", durations={"InputHdmi1": 800})},
                         {"InputName": "hdmi 1", "Actions": press("PowerOn")},
                         {"InputName": "Cable", "Actions": []}]},
             {"__type": "PowerFeature", "PowerOnDelay": None, "IsPowerAlwaysOn": True,
              "PowerOnActions": press("PowerOn"), "PowerOffActions": press("PowerOff", "Missing")}]},
        {"Device": {"Id-": amp, "FriendlyName": "Receiver", "Transport": 1, "ControlPort": "3",
                    "PowerOnDelay": 2500, "PressMinRepeats": -1},
         "Commands": [cmd("Toggle"), cmd("VolumeUp"), cmd("VolumeDown"), cmd("VolumeMute"), cmd("PageUp"),
                      cmd("PageDown")],
         "DeviceFeatures": [
             {"__type": "InputFeature", "InputType": 4, "InputDelay": "1200",
              "Inputs": [{"InputName": "Game", "Actions": [{"IRCommandName": "Toggle", "Order": "1"},
                                                           {"CommandName": "VolumeUp", "Order": 0},
                                                           {"Order": 2}, "junk"]}]},
             {"__type": "PowerFeature", "PowerOnActions": None, "PowerOffActions": [],
              "PowerToggleActions": press("Toggle")}]},
        {"Device": {"Id-": box, "Name": "Streamer", "Transport": 33, "PressMinRepeats": "2"},
         "Commands": [cmd("Power"), cmd("Home", 32), cmd("Play"), cmd("Pause"), cmd("Stop"), cmd("Rewind"),
                      cmd("FastForward"), cmd("Record"), cmd("DVR"), cmd("Return"), cmd("OK"), cmd("1"), cmd("2"),
                      cmd("NumberPlus"), cmd("ENT")],
         "DeviceFeatures": [{"__type": "PowerFeature", "PowerToggleActions": press("Power")}]},
        {"Device": {"Id-": kbd, "Name": "Console", "Transport": 32, "BTAddress": "00:11:22:33:44:55",
                    "PressMinRepeats": 2},
         "Commands": [cmd("Connect", 32), cmd("PS", 32), cmd("Cross", 32), cmd("IrOnly", 1)],
         "DeviceFeatures": []},
        {"Device": {"Id": odd, "DeviceTypeDisplayName": "Bluetooth speaker", "Transport": 2},
         "Commands": [cmd("Play", 0), cmd("Disconnect", 0)]},
        {"Device": {"Id-": bridge, "Name": "Hue", "DeviceTypeDisplayName": "MQTT Bridge", "Transport": 4},
         "Commands": [cmd("On", 4), cmd("Off", 4)]},
        {"Device": {"Id-": lamp, "Name": "Lamp", "Type": "bluetooth thing", "Transport": 0},
         "Commands": [cmd("Glow", None)]},
        {"Device": {"Name": "No id"}, "Commands": []},
        {"Commands": [cmd("x")]},
    ]}
    activities = {"Activities": [
        {"Activity": {"Id-": watch, "Name": "Watch TV", "Type": "VirtualTelevisionN", "ActivityOrder": "2",
                      "Roles": [
                          {"__type": "DisplayActivityRole", "DeviceId-": tv, "SelectedInput": {"Name": "HDMI 1"},
                           "PowerOnOrder": 2},
                          {"__type": "VolumeActivityRole", "DeviceId-": amp, "SelectedInput": {"Name": "Game"},
                           "PowerOnOrder": 1},
                          {"__type": "ChannelChangingActivityRole", "DeviceId-": box, "SelectedInput": None},
                          {"__type": "DisplayActivityRole", "DeviceId-": tv, "SelectedInput": {"Name": "Cable"},
                           "PowerOnOrder": 3}],
                      "EnterActions": [
                          {"__type": "DelayActivityAction", "Duration": 500, "Id": 77},
                          {"__type": "CommandActivityAction", "DeviceId-": tv, "CommandName": "Menu", "Delay": "250"},
                          {"Type": "Switched"},
                          {"__type": "CommandActivityAction", "DeviceId-": box, "CommandName": "Nope", "delay": 0},
                          {"__type": "CommandActivityAction", "DeviceId-": tv, "CommandName": "Exit", "delay": "x"}],
                      "LeaveActions": [
                          {"__type": "CommandActivityAction", "DeviceId-": tv, "CommandName": "Exit", "ActionOrder": 4},
                          {"type": "delay", "delayMs": 300, "Order": "first"}]}},
        {"Id-": game, "Name": "Play PS3", "SuggestedDisplay": "Game", "Order": 3, "Icon": "custom.png",
         "Roles": [{"__type": "PlayGameActivityRole", "DeviceId-": kbd, "PowerOnOrder": 1},
                   {"__type": "VolumeActivityRole", "DeviceId-": amp, "PowerOnOrder": 2},
                   {"__type": "DisplayActivityRole", "DeviceId-": tv, "SelectedInput": {"Name": "Satellite"},
                    "PowerOnOrder": 3}],
         "EnterActions": [], "LeaveActions": []},
        {"Id-": music, "Type": "VirtualCdMulti",
         "Roles": [{"__type": "PlayMusicActivityRole", "DeviceId-": box, "order": 1},
                   {"__type": "VolumeActivityRole", "DeviceId-": amp, "order": 2}],
         "StartSequence": [{"command": "Play", "deviceId": box}]},
        {"Id-": off, "Name": "", "Roles": []},
        {"Id-": 0, "Name": "Zero"},
        {"Name": "No id"},
        "not an activity",
    ]}
    maps = {"ButtonMaps": [
        {"ButtonMapIdentifier": f"16417Activity{watch}", "Buttons": [
            hard("VolumeUp", amp, "VolumeUp"), hard("Rewind", box, "Rewind"), hard("Number1", tv, "1"),
            hard("Ha1", tv, "Nope"), hard("Swipeup", tv, "Menu"), hard("NoSuchKey", tv, "Menu"),
            hard("Menu", tv, "Menu", ButtonDoublePressAction=action(tv, "Exit")),
            {"__type": "HardRemoteButton", "ButtonKey": "Ha2", "ButtonAction": {"__type": "ButtonActivityAction",
                                                                               "ActivityId-": game}},
            {"__type": "HardRemoteButton", "ButtonKey": "Ha3", "ButtonAction": {"__type": "ButtonActivityAction",
                                                                               "ActivityId-": 12345}},
            {"__type": "SoftRemoteButton", "ButtonAction": {"__type": "ButtonActivityAction", "ActivityId-": game}},
            {"__type": "OtherButton", "ButtonAction": action(tv, "Menu")},
            {"__type": "HardRemoteButton", "ButtonKey": "Ha4"},
            soft(3, tv, "Guide", text="A very long label for a button"), soft(1, tv, "Info", text=""),
            soft(0, tv, "1", group=2), soft(1, tv, "2", group=2), soft(2, tv, ".", group=2),
            soft(3, tv, "Enter", group=2), soft(4, tv, "Enter", group=2), soft(5, tv, "3", group=2),
            soft(6, tv, "Red", group=2),
            {"__type": "GestureRemoteButton", "ButtonKey": "Tap", "ButtonState": 4, "ButtonAction": action(tv, "Select")},
            {"__type": "GestureRemoteButton", "ButtonKey": "SwipeLeft", "ButtonAction": action(tv, "Missing")},
            {"__type": "GestureRemoteButton", "ButtonKey": "Pinch", "ButtonAction": action(tv, "Select")},
            {"__type": "GestureRemoteButton", "ButtonKey": "SwipeRight", "ButtonState": "4"},
            {"__type": "GestureRemoteButton", "ButtonKey": "SwipeDown",
             "ButtonAction": {"__type": "ButtonActivityAction", "ActivityId-": game}},
            "junk"]},
        {"ButtonMapIdentifier": f"16417Device{tv}", "Buttons": [
            hard("Select", tv, "Select"), soft(0, tv, "Menu"),
            {"__type": "GestureRemoteButton", "ButtonKey": "Tap", "ButtonAction": action(tv, "Select")}]},
        {"ButtonMapIdentifier": "16417Root", "Buttons": [
            hard("VolumeUp", amp, "VolumeUp"),
            {"__type": "HardRemoteButton", "ButtonKey": "WatchTVActivity",
             "ButtonAction": {"__type": "ButtonActivityAction", "ActivityId-": watch}}]},
        {"ButtonMapIdentifier": "16417Device999", "Buttons": []},
        {"ButtonMapIdentifier": "Garbage", "Buttons": []},
        {"ButtonMapIdentifier": f"Activity{music}", "RemoteId-": 4242, "Buttons": [hard("Play", box, "Play")]},
        {"ButtonMapIdentifier": f"16422Activity{game}", "Buttons": [
            hard("DirectionUp", tv, "DirectionUp")] + [soft(i, kbd, "Cross") for i in range(130)]},
        {"ButtonMapIdentifier": f"16422Activity{watch}", "Buttons": [soft(i, tv, "Menu") for i in range(130)]},
        {"ButtonMapIdentifier": f"16422Activity{music}", "Buttons": [soft(0, box, "Play")]},
        {"ButtonMapIdentifier": f"16414Activity{watch}", "Buttons": [hard("Info", tv, "Info")]},
        {"ButtonMapIdentifier": f"16415Activity{watch}", "Buttons": [hard("Info", tv, "Info")]},
        {"ButtonMapIdentifier": f"16416Activity{watch}", "Buttons": [hard("Info", tv, "Info")]},
        {"ButtonMapIdentifier": f"16418Activity{watch}", "Buttons": [hard("Info", tv, "Info")]},
        {"ButtonMapIdentifier": f"16419Activity{watch}", "Buttons": [hard("Info", tv, "Info")]},
        {"ButtonMapIdentifier": f"x12y16420Root", "Buttons": [hard("Info", tv, "Info")]},
        {"ButtonMapIdentifier": f"16421Activity{off}", "Buttons": [hard("Menu", tv, "Menu")]},
        "junk",
    ]}
    full = {"DeviceList.json": json.dumps(devices), "ActivityList.json": json.dumps(activities),
            "MapList.json": json.dumps(maps)}
    yield "synthetic.everything", full
    yield "synthetic.no_map_list", dict(full, **{"MapList.json": None})
    yield "synthetic.no_activity_list", dict(full, **{"ActivityList.json": None})
    bare = [{"Id-": watch, "Name": "Bare list", "Roles": [{"DeviceId-": tv}]}]
    yield "synthetic.activity_list_is_a_list", {"DeviceList.json": json.dumps(devices),
                                                "ActivityList.json": json.dumps(bare), "MapList.json": None}
    yield "synthetic.empty_files", {"DeviceList.json": "{}", "ActivityList.json": "{}", "MapList.json": "{}"}
    yield "synthetic.text_spacing", {"DeviceList.json": json.dumps(devices, indent=4),
                                     "ActivityList.json": json.dumps(activities, ensure_ascii=False),
                                     "MapList.json": json.dumps({"ButtonMaps": []})}


if __name__ == "__main__":
    main()
