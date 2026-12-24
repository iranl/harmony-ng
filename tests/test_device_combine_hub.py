#!/usr/bin/env python3
"""
POST /api/devices/combine (docs/API.md 3.11): devices made into one new Combined device.
- a preview answers what would change and changes nothing
- refused: fewer than 2 devices, an unknown one (400); nothing changes
- the combine: a new device of type Combined with every command (a name two infrared devices had
  is renamed after its device and keeps its own output), the old devices gone, and every
  reference moved: activity steps and device lists, another device's Bluetooth trigger, the
  remote maps (key bindings, favorites, the device pages merged into one), the Bluetooth map's
  keyboard targets and the web remote layouts; no old id is left in any file
- the moved activity's dry run sends to the new device; the new device cannot be deleted while
  the activities use it
- the activity's input target and the map's device order move too; an activity's own power steps for
  the devices go, and the number pad's device keeps its command names
- a switch between two activities that use the new device sends none of its power steps
- a map that cannot be written puts everything back (not as root: permissions)
The daemon runs with --dry-run on a private mock root (port 9334).
"""

import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 9334
failures = []
OLD = {"1", "2", "3"}


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + detail))
    if not cond:
        failures.append(name)


def config_dir():
    d = tempfile.mkdtemp(prefix="dev_combine_")
    devs = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))
    devs["devices"].append({"id": "3", "name": "Soundbar", "type": "Audio", "controlPort": 4,
                            "commands": [{"name": "PowerOn", "keyCode": "NEC:4:0:1"},
                                         {"name": "PowerOff", "keyCode": "NEC:4:0:5"},
                                         {"name": "Mute", "keyCode": "NEC:4:0:2"},
                                         {"name": "Number1", "keyCode": "NEC:4:0:4"},
                                         {"name": "InputOptical", "keyCode": "NEC:4:0:3"}],
                            "inputs": [{"name": "Optical", "command": "InputOptical"}]})
    devs["devices"][0]["commands"].append({"name": "Number1", "keyCode": "NEC:1:0:9"})
    devs["devices"][1]["commands"].append({"name": "InputOptical", "keyCode": "NEC:2:0:9"})
    devs["devices"][1]["inputs"] = [{"name": "Optical", "command": "InputOptical"}]
    devs["devices"].append({"id": "4", "name": "Receiver", "type": "BT", "commands": [],
                            "btTriggerDeviceId": "3", "btTriggerCommandName": "PowerOn"})
    json.dump(devs, open(os.path.join(d, "devices.json"), "w"))
    acts = json.load(open(os.path.join(SAMPLE_CONFIG, "activities.json")))
    acts["activities"][0]["startSequence"].append({"type": "Command", "deviceId": "3", "command": "PowerOn"})
    acts["activities"][0]["startSequence"].insert(0, {
        "type": "If", "when": {"deviceId": "3", "is": "input", "value": "Optical"}, "on_unknown": "else",
        "then": [], "else": [{"type": "Command", "deviceId": "3", "command": "Mute"}]})
    acts["activities"][0]["deviceIds"] = ["1", "3"]
    acts["activities"][0]["inputTargets"] = {"3": "Optical"}
    acts["activities"][0]["stopSequence"] = [{"type": "Command", "deviceId": "1", "command": "PowerOff"}]
    json.dump(acts, open(os.path.join(d, "activities.json"), "w"))
    m = json.load(open(os.path.join(SAMPLE_CONFIG, "remote_slot1_map.json")))
    m.setdefault("devices", {})["3"] = {"Mute": {"action": "device_cmd", "command": "Mute"},
                                        "PowerOn": {"action": "device_cmd", "command": "PowerOn"}}
    m["activities"]["10"]["favorites"] = [{"label": "Quiet", "deviceId": "3", "command": "Mute"}]
    m["deviceOrder"] = ["3", "1", "2"]
    json.dump(m, open(os.path.join(d, "remote_slot1_map.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    return d


def load(hub, name, config=False):
    with open(os.path.join(hub.data_dir, "config" if config else "", name)) as f:
        return json.load(f)


def old_refs(j, path=""):
    """Paths where a key that names a device still names an old one"""
    found = []
    if isinstance(j, dict):
        for k, v in j.items():
            if k in ("deviceId", "targetDevice", "numpadDevice", "btTriggerDeviceId") and str(v) in OLD:
                found.append(path + "/" + k)
            elif k in ("deviceIds", "deviceOrder") and isinstance(v, list) and OLD & {str(x) for x in v}:
                found.append(path + "/" + k)
            elif k == "inputTargets" and isinstance(v, dict) and OLD & set(v):
                found.append(path + "/inputTargets")
            else:
                found += old_refs(v, path + "/" + k)
    elif isinstance(j, list):
        for i, v in enumerate(j):
            found += old_refs(v, "%s/%d" % (path, i))
    return found


def snapshot(hub):
    """The files as data, and the activities as the store holds them: a save writes its normal form
    (a Delay step gets an empty command), which the store already had"""
    snap = {n: json.load(open(os.path.join(hub.data_dir, n))) for n in
            ("config/devices.json", "remote_slot1_map.json", "bt_remote_map.json", "web_remote_layouts.json")}
    snap["activities"] = hub.http_get("/api/activities")[1].get("activities")
    return snap


def step(dev, command, **more):
    return dict({"type": "Command", "deviceId": dev, "command": command}, **more)


def switches():
    """A box that sleeps and wakes by commands that are no power commands: a switch between two
    activities that use the new device sends nothing to it"""
    print("[-] switches between activities after the combine")
    d = tempfile.mkdtemp(prefix="dev_combine_")
    devs = [{"id": "1", "name": "TV", "type": "Television", "powerOnDelay": 0,
             "commands": [{"name": n, "keyCode": "NEC:1:0:%d" % i} for i, n in enumerate(("PowerOn", "PowerOff", "Hdmi"))],
             "inputs": [{"name": "HDMI", "command": "Hdmi"}]},
            {"id": "2", "name": "Box", "type": "MediaPlayer", "powerOnDelay": 0,
             "commands": [{"name": n, "keyCode": "NEC:2:0:%d" % i} for i, n in enumerate(("Home", "Sleep", "Aux"))],
             "inputs": [{"name": "AUX", "command": "Aux"}],
             "powerOnSequence": [step("2", "Home")], "powerOffSequence": [step("2", "Sleep"), {"type": "Delay", "delay": 300}]}]
    tv = {"startSequence": [step("1", "PowerOn", delay=700)], "stopSequence": [step("1", "PowerOff")]}
    full = [{"type": "Delay", "delay": 10}] * 64
    acts = [dict(tv, id="20", name="Movie", deviceIds=["1", "2"]), dict(tv, id="22", name="News", deviceIds=["1"]),
            {"id": "21", "name": "Game", "deviceIds": ["1", "2"], "startSequence": [], "stopSequence": []},
            {"id": "23", "name": "Full", "deviceIds": ["1", "2"], "inputTargets": {"1": "HDMI", "2": "AUX"},
             "startSequence": full, "stopSequence": []},
            dict(tv, id="24", name="Nap", deviceIds=["1", "2"], stopSequence=[step("2", "Sleep"), step("1", "PowerOff")]),
            # from an older file: over the limit already, and not longer after the combine
            {"id": "25", "name": "Long", "deviceIds": ["1"], "startSequence": full + full[:6] + [step("1", "PowerOn")],
             "stopSequence": []}]
    json.dump({"devices": devs}, open(os.path.join(d, "devices.json"), "w"))
    json.dump({"activities": acts}, open(os.path.join(d, "activities.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    with HubHarness(port=PORT, config_dir=d) as hub:
        def plan(act):
            r = hub.http_post("/api/activity", {"activity": act, "dry_run": True})[1]
            return [s.get("command") for s in r["steps"] if s.get("command")], [s for s in r["steps"] if s.get("type") == 0]

        def go(act):
            hub.http_post("/api/activity", {"activity": act})
            for _ in range(200):
                now = hub.http_get("/api/activity")[1]
                if now["activity"] == act and not now["busy"] and not now["sending"]:
                    return
                time.sleep(0.05)
            check(False, "switched to " + act, str(now))

        body = {"sources": ["1", "2"], "name": "Living room"}
        st, r = hub.http_post("/api/devices/combine", body)
        check(st == 400 and "activity Full: startSequence: too many steps (limit 64)" == r.get("error"),
              "an input step over 64 steps: 400", "%s %s" % (st, r))
        for key, held in (("startSequence", "PowerOn"), ("stopSequence", "PowerOff")):
            act = {"id": "23", "name": "Full", "deviceIds": ["1", "2"], "startSequence": [], "stopSequence": []}
            act[key] = full[:63] + [step("1", held, hold=3000)]
            st, r = hub.http_post("/api/activity-save", act)
            check(st == 200, "saved", "%s %s" % (st, r))
            st, r = hub.http_post("/api/devices/combine", dict(body, preview=True))
            check(st == 400 and "activity Full: %s: too many steps (limit 64)" % key == r.get("error"),
                  "%s: the box's power beside a kept step over 64 steps: 400" % key, "%s %s" % (st, r))
        st, r = hub.http_post("/api/activity-delete", {"id": "23"})
        check(st == 200, "that activity deleted", "%s %s" % (st, r))
        st, r = hub.http_post("/api/devices/combine", body)
        check(st == 200 and r.get("powerSteps") == 4, "combined", "%s %s" % (st, r))
        dev = load(hub, "devices.json", config=True)["devices"][0]
        check(dev.get("powerOnDelay") == 700, "the wait after an activity's PowerOn is the warm-up", str(dev.get("powerOnDelay")))
        for act in ("20", "22", "21", "24"):
            check(plan(act)[0] == ["PowerOn", "Home"], "start of %s: each device on once" % act, str(plan(act)))
        for a, b in (("20", "21"), ("22", "21"), ("21", "20"), ("20", "22"), ("24", "22")):
            go(a)
            check(plan(b) == ([], []), "%s to %s: nothing sent, no wait" % (a, b), str(plan(b)))
        check(plan("-1")[0] == ["PowerOff", "Sleep"], "off: each device off once", str(plan("-1")))
    shutil.rmtree(d, ignore_errors=True)


def main():
    cfg = config_dir()
    bt_map = {"activities": {"10": {"OK": {"action": "device_cmd", "deviceId": "2", "command": "Select"}}},
              "keyboard": {"source": "11:22:33:44:55:66", "targets": {"10": "2", "11": "4"}}}
    layouts = {"layouts": {"device_3": {"grid": [{"deviceId": "3", "command": "Mute"}]},
                           "activity_10": {"grid": [None, {"deviceId": "1", "command": "VolumeUp"}]}}}
    with HubHarness(port=PORT, config_dir=cfg,
                    extra_data_files={"bt_remote_map.json": bt_map, "web_remote_layouts.json": layouts}) as hub:
        before = snapshot(hub)
        body = {"sources": ["1", "2", "3"], "name": "Living room"}

        print("[-] refused, and a preview")
        st, r = hub.http_post("/api/devices/combine", {"sources": ["1"], "name": "X"})
        check(st == 400 and "2 to" in str(r.get("error")), "one device: 400", "%s %s" % (st, r))
        st, r = hub.http_post("/api/devices/combine", {"sources": ["1", "42"], "name": "X"})
        check(st == 400 and "no device 42" in str(r.get("error")), "an unknown device: 400", "%s %s" % (st, r))
        st, r = hub.http_post("/api/devices/combine", dict(body, preview=True))
        check(st == 200 and r.get("preview") is True and r.get("id") == "5", "preview: 200, the new id", "%s %s" % (st, r))
        check({"deviceId": "3", "from": "PowerOn", "to": "PowerOn (Soundbar)"} in r.get("renamed", []),
              "the renamed command listed", str(r.get("renamed")))
        check(r.get("activities") == 2 and r.get("devices") == 1, "2 activities and 1 device would change", str(r))
        check(sorted(m["file"] for m in r.get("maps", [])) ==
              ["bt_remote_map.json", "remote_slot1_map.json", "web_remote_layouts.json"], "the maps that would change",
              str(r.get("maps")))
        check(snapshot(hub) == before, "nothing changed")
        # the number pad of a remote map: its device keeps the names, the keys find commands by name
        slot1 = os.path.join(hub.data_dir, "remote_slot1_map.json")
        plain = open(slot1).read()
        pad = json.loads(plain)
        pad["activities"]["10"]["numpadDevice"] = "3"
        with open(slot1, "w") as f:
            json.dump(pad, f)
        st, r = hub.http_post("/api/devices/combine", dict(body, preview=True))
        check({"deviceId": "1", "from": "Number1", "to": "Number1 (Living Room TV)"} in r.get("renamed", []),
              "the number pad's device in a remote map keeps its names", "%s %s" % (st, r.get("renamed")))
        with open(slot1, "w") as f:
            f.write(plain)

        # a sequence with an If step has a limit: the power off of the two others makes this one too long
        watch = next(a for a in before["activities"] if str(a["id"]) == "10")
        full = [{"type": "If", "when": {"deviceId": "3", "is": "on"}, "on_unknown": "else", "then": [],
                 "else": [{"type": "Command", "deviceId": "3", "command": "Mute"}]}]
        full += [dict(s, hold=3000) for s in watch["stopSequence"]]  # a hold the TV's own power does not have: it stays
        full += [{"type": "Delay", "delay": 1}] * (64 - 1 - len(full))
        st, r = hub.http_post("/api/activity-save", dict(watch, name="Films with the family, é and more", stopSequence=full))
        check(st == 200, "a stop sequence of 64 steps with an If step is saved", "%s %s" % (st, r))
        st, r = hub.http_post("/api/devices/combine", dict(body, preview=True))
        check(st == 400 and "stopSequence" in str(r.get("error")) and "64" in str(r.get("error")),
              "its power steps would make it too long: 400", "%s %s" % (st, r))
        check(str(r.get("error")).startswith("activity Films with the family, : stopSequence"),
              "a long name is cut between two characters", str(r))
        st, r = hub.http_post("/api/activity-save", watch)
        check(st == 200 and snapshot(hub) == before, "the activity as before", "%s %s" % (st, r))

        print("[-] a map that cannot be written puts everything back")
        if os.geteuid() != 0:
            os.chmod(hub.data_dir, 0o555)
            try:
                st, r = hub.http_post("/api/devices/combine", body)
            finally:
                os.chmod(hub.data_dir, 0o755)
            check(st == 409 and "nothing was changed" in str(r.get("error")), "409", "%s %s" % (st, r))
            after = snapshot(hub)
            diff = [n for n in before if before[n] != after[n]]
            check(after == before, "every file as before", str(diff) + " " + "".join(
                "\n    before %s\n    after  %s" % (json.dumps(before[n])[:600], json.dumps(after[n])[:600]) for n in diff))
            st, d = hub.http_get("/api/devices")
            check(sorted(str(x["id"]) for x in d["devices"]) == ["1", "2", "3", "4"], "the devices as before", str(d))
        else:
            print("  SKIP as root: a read-only folder can still be written")

        print("[-] the combine")
        st, r = hub.http_post("/api/devices/combine", body)
        check(st == 200 and r.get("ok") is True and r.get("id") == "5", "200, device 5", "%s %s" % (st, r))
        devs = load(hub, "devices.json", config=True)["devices"]
        ids = sorted(str(x["id"]) for x in devs)
        check(ids == ["4", "5"], "the old devices are gone", str(ids))
        new = next((x for x in devs if str(x["id"]) == "5"), {})
        names = {c["name"]: c for c in new.get("commands", [])}
        check(new.get("type") == "Combined" and new.get("name") == "Living room" and new.get("transports") == ["ir"],
              "a Combined device of infrared", str({k: new.get(k) for k in ("type", "name", "transports")}))
        check({"PowerOn", "PowerOff", "PowerToggle", "Home", "PowerOn (Soundbar)", "Mute"} <= set(names),
              "every command, the soundbar's PowerOn renamed", str(sorted(names)))
        check(names.get("PowerOn (Soundbar)", {}).get("port") == 4 and "port" not in names.get("PowerOn", {}),
              "the soundbar's commands keep its output")

        acts = load(hub, "activities.json", config=True)
        check(old_refs(acts) == [], "no old id in the activities", str(old_refs(acts)))
        watch = next(a for a in acts["activities"] if str(a["id"]) == "10")
        last = new.get("powerOnSequence", [{}])[-1]
        check(last.get("deviceId") == "5" and last.get("command") == "PowerOn (Soundbar)"
              and last.get("commandId") == names.get("PowerOn (Soundbar)", {}).get("id"),
              "the soundbar's power on in the new device's sequence follows its renamed command", str(last))
        start = [s.get("command") for s in watch["startSequence"] if s.get("command")]
        check(start == ["PowerToggle", "PowerOn", "InputHdmi1", "PowerOn (Soundbar)"],
              "an If step looks at the soundbar before its power on: the start keeps its power steps", str(start))
        check(r.get("powerSteps") == 2 and watch["stopSequence"] == [],
              "the stop's own power step goes: the new device powers all three", "%s %s" % (r.get("powerSteps"), watch))
        cond = next((s for s in watch["startSequence"] if s.get("type") == "If"), {})
        check(cond.get("when") == {"deviceId": "5", "is": "input", "value": "Optical (Soundbar)"}
              and cond.get("else", [{}])[0].get("deviceId") == "5" and cond.get("else", [{}])[0].get("command") == "Mute",
              "an If step: its condition names the renamed input, its branch the new device", str(cond))
        check(watch.get("deviceIds") == ["5"], "the device list: the new one once", str(watch.get("deviceIds")))
        check(watch.get("inputTargets") == {"5": "Optical (Soundbar)"}, "the input target moves", str(watch.get("inputTargets")))
        recv = next(x for x in devs if str(x["id"]) == "4")
        check(recv.get("btTriggerDeviceId") == "5" and recv.get("btTriggerCommandName") == "PowerOn (Soundbar)",
              "the receiver's Bluetooth trigger", str(recv))

        m = load(hub, "remote_slot1_map.json")
        check(old_refs(m) == [] and not (OLD & set(m.get("devices", {}))), "no old id in the slot 1 map",
              str(old_refs(m)) + " " + str(list(m.get("devices", {}))))
        page = m.get("devices", {}).get("5", {})
        check(page.get("VolumeUp", {}).get("command") == "VolumeUp" and "Mute" in page
              and page.get("PowerOn", {}).get("command") == "PowerOn (Soundbar)",
              "one page: the TV's keys, and the soundbar's with its renamed PowerOn", str(page))
        check(m.get("deviceOrder") == ["5"], "the device order", str(m.get("deviceOrder")))
        fav = m["activities"]["10"]["favorites"][0]
        check(fav.get("deviceId") == "5" and fav.get("commandId") == names.get("Mute", {}).get("id"), "a favorite", str(fav))
        b = load(hub, "bt_remote_map.json")
        check(b["keyboard"]["targets"] == {"10": "5", "11": "4"} and old_refs(b) == [], "the Bluetooth map", str(b))
        lay = load(hub, "web_remote_layouts.json")["layouts"]
        check(sorted(lay) == ["activity_10", "device_5"] and old_refs(lay) == [], "the web remote layouts", str(lay))

        print("[-] the new device works and is in use")
        st, r = hub.http_post("/api/activity", {"activity": "10", "dry_run": True})
        steps = r.get("steps", []) if isinstance(r, dict) else []
        sent = [(s.get("deviceId"), s.get("command")) for s in steps if s.get("deviceId")]
        check(st == 200 and ("5", "PowerOn (Soundbar)") in sent and not [s for s in sent if s[0] in OLD],
              "the activity's dry run sends to the new device", "%s %s" % (st, sent))
        st, r = hub.http_post("/api/device-delete", {"deviceId": "5"})
        check(st == 409, "the new device is in use: not deleted", "%s %s" % (st, r))

    shutil.rmtree(cfg, ignore_errors=True)
    switches()
    print("\n%s" % ("FAILED: " + ", ".join(failures) if failures else "all passed"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
