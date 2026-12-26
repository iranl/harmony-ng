#!/usr/bin/env python3
"""
Device inputs (docs/API.md 3.1, 3.2, design section 5; capability device_inputs) in
hub_daemon_test: the routes around the rules that tests/test_device_inputs.c checks.

  - the capability in GET /api/status and the snapshot's hub.capabilities
  - POST /api/device-save: a list is stored in its checked form (the command's saved name); each
    rule refuses the save with 400 naming the entry, and nothing is changed; null, "" and []
    remove the list; left out, it is kept; the legacy UI's form post (the list as JSON text);
    a list and new commands in one save are checked together
  - a command renamed by POST /api/command-save (by oldName, by commandId) or by a device-save
    with a commands list keeps its inputs; a deleted command's entries go (POST /api/command-delete)
  - the loader: a hand-edited file loads, the bad entries left out with one log line each, the
    rest of the file kept; a file without the field loads unchanged
  - a HomeAssistant device: no stored list; GET /api/inventory and GET /api/devices show the
    options of its input select as "inputs"; a save may send them back unchanged, not change them
  - POST /import refuses a file with a list a save would refuse, naming the device and the entry,
    and changes nothing; a valid one is restored
  - a reported input (13.4) must be one of the device's inputs, from ha and from a plugin's state
    datagram alike; a name equal without case is stored as the list spells it; another name is
    dropped: the entry is applied with input null and the answer names the device in
    inputs_dropped (REST, the WebSocket ack, the device_state action on MQTT <base>/cmd); the
    paths without an answer log it (a plugin's state datagram, MQTT <base>/device_state/report)
  - a Combined device with two commands of one name: an entry means the first; renaming the second
    (command-save by id, or a device-save commands list) leaves the entry where it was
  - a plugin device without a config object: its command datagram carries neither commands nor
    inputs (a long list made it outgrow the plugins' 4 KB buffer)
  - POST /import checks the lists of the devices it writes: a device the import leaves out (type
    HomeAssistant without ha.key) does not refuse it
  - a plugin whose config_fields has a key "inputs": a save's inputs are the device's list, not
    copied into config
  - with authentication on, GET /api/inventory over loopback (a plugin on the Hub) gives the
    names a reported input is checked against, without a token (docs/PLUGINS.md)
  - MQTT inventory/<id> carries the list; after publishes that failed (a split device back to
    whole, a removed device), the next republish clears the topics the failed ones left

Everything is local: no LAN, no device.
"""

import json
import os
import shutil
import socket
import sys
import tempfile
import time
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, PLUGIN_RUN_DIR, _http  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

PORT = 9440
PORT_LOAD = 9441
PORT_HA = 9442
PORT_MQTT = 9443
PORT_MASK = 9444
PORT_REPORT = 9445
PORT_PLUGIN = 9446
PLUG = "inputs-plug"
PORT_COMBINED = 9447
PORT_DGRAM = 9448
PORT_IMPORT = 9449
PORT_CFGKEY = 9450
PORT_LOOPBACK = 9451
PORT_REPORT_MQTT = 9452
BASE = "harmony/hub"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def tv(**extra):
    d = {"id": "3", "name": "TV", "type": "IR", "controlPort": 7, "commands": [
        {"id": "c1", "name": "InputHdmi1", "keyCode": "x", "raw": "x"},
        {"id": "c2", "name": "InputHdmi2", "keyCode": "x", "raw": "x"},
        {"id": "c3", "name": "InputTv", "keyCode": "x", "raw": "x"},
        {"id": "c4", "name": "PowerOn", "keyCode": "x", "raw": "x"}]}
    d.update(extra)
    return d


def device(hub, dev_id):
    st, inv = hub.http_get("/api/inventory")
    for d in (inv or {}).get("devices", []) if isinstance(inv, dict) else []:
        if str(d.get("id")) == dev_id:
            return d
    return None


def stored(hub):
    with open(os.path.join(hub.data_dir, "config", "devices.json")) as f:
        return f.read()


def test_save():
    print("[-] POST /api/device-save")
    with HubHarness(port=PORT, extra_config_files={"devices.json": {"devices": [tv()]}}) as hub:
        st, s = hub.http_get("/api/status")
        check("device_inputs" in (s or {}).get("capabilities", []), "capability device_inputs in GET /api/status")
        ws = hub.ws()
        snap = ws.recv_json(5)
        ws.close()
        check("device_inputs" in (snap or {}).get("hub", {}).get("capabilities", []), "and in the snapshot's hub.capabilities")

        st, r = hub.http_post("/api/device-save", {"deviceId": "3", "inputs": [
            {"name": "HDMI 1", "command": "inputhdmi1"}, {"name": "TV", "command": "InputTv"}]})
        check(st == 200 and r.get("ok"), "a valid list is saved", str(r))
        check((device(hub, "3") or {}).get("inputs") == [{"name": "HDMI 1", "command": "InputHdmi1"},
                                                          {"name": "TV", "command": "InputTv"}],
              "stored with the command's saved name", str(device(hub, "3")))

        before = stored(hub)
        refusals = [
            ([{"name": "HDMI 9", "command": "InputHdmi9"}],
             'inputs[0] "HDMI 9": command "InputHdmi9" is not a command of the device'),
            ([{"name": "TV", "command": "InputTv"}, {"name": "tv", "command": "InputHdmi2"}],
             'inputs[1] "tv": the name is used twice (case ignored)'),
            ([{"name": "x" * 64, "command": "InputTv"}],
             "inputs[0]: name must be 1 to 63 bytes of UTF-8 text without control characters, and not start or end with a space"),
            ([{"name": "A\u0007", "command": "InputTv"}],
             "inputs[0]: name must be 1 to 63 bytes of UTF-8 text without control characters, and not start or end with a space"),
            ([{"name": "TV ", "command": "InputTv"}],
             'inputs[0] "TV ": name must be 1 to 63 bytes of UTF-8 text without control characters, and not start or end with a space'),
            ([{"name": "In %d" % i, "command": "InputTv"} for i in range(33)],
             "inputs: at most 32 entries (this list has 33)"),
            ({"name": "TV"}, 'inputs must be a list of {"name", "command"}, or null'),
            ([{"name": "TV"}], 'inputs[0] "TV": command must name a command of the device'),
        ]
        for lst, msg in refusals:
            st, r = hub.http_post("/api/device-save", {"deviceId": "3", "name": "Renamed", "inputs": lst})
            check(st == 400 and r.get("error") == msg, "400: %s" % msg, "%s %s" % (st, r))
        check(stored(hub) == before, "a refused save changes nothing (the name either)")

        st, r = hub.http_post("/api/device-save", {"deviceId": "3", "name": "TV 2"})
        check(st == 200 and len((device(hub, "3") or {}).get("inputs", [])) == 2, "left out, the list is kept")

        # the list and the commands of one save are checked together
        st, r = hub.http_post("/api/device-save", {"deviceId": "3", "commands": tv()["commands"] + [
            {"name": "InputHdmi3", "keyCode": "y", "raw": "y"}], "inputs": [
            {"name": "HDMI 1", "command": "InputHdmi1"}, {"name": "HDMI 3", "command": "InputHdmi3"}]})
        check(st == 200 and [e["command"] for e in (device(hub, "3") or {}).get("inputs", [])] == ["InputHdmi1", "InputHdmi3"],
              "a list naming a command added by the same save", "%s %s" % (st, r))

        # the legacy UI posts a form, the list as JSON text
        form = urllib.parse.urlencode({"deviceId": "3", "inputs": json.dumps([{"name": "TV", "command": "InputTv"}])})
        st, r = hub.http_post("/ir/device", None, raw=form.encode(),
                              headers={"Content-Type": "application/x-www-form-urlencoded"})
        check(st == 200 and (device(hub, "3") or {}).get("inputs") == [{"name": "TV", "command": "InputTv"}],
              "a form post with the list as JSON text", "%s %s" % (st, r))
        form = urllib.parse.urlencode({"deviceId": "3", "inputs": "not json"})
        st, r = hub.http_post("/ir/device", None, raw=form.encode(),
                              headers={"Content-Type": "application/x-www-form-urlencoded"})
        check(st == 400, "a form post with text that is not a list: 400", "%s %s" % (st, r))
        form = urllib.parse.urlencode({"deviceId": "3", "inputs": "null"})
        st, r = hub.http_post("/ir/device", None, raw=form.encode(),
                              headers={"Content-Type": "application/x-www-form-urlencoded"})
        check(st == 200 and "inputs" not in (device(hub, "3") or {}), "a form post with the text null removes the list",
              "%s %s" % (st, r))

        for empty in ([], None, ""):
            hub.http_post("/api/device-save", {"deviceId": "3", "inputs": [{"name": "TV", "command": "InputTv"}]})
            st, r = hub.http_post("/api/device-save", {"deviceId": "3", "inputs": empty})
            check(st == 200 and "inputs" not in (device(hub, "3") or {}), "%r removes the list" % (empty,), str(r))

        print("[-] renamed and deleted commands")
        hub.http_post("/api/device-save", {"deviceId": "3", "inputs": [
            {"name": "HDMI 1", "command": "InputHdmi1"}, {"name": "HDMI 2", "command": "InputHdmi2"},
            {"name": "TV", "command": "InputTv"}]})
        st, r = hub.http_post("/api/command-save", {"deviceId": "3", "oldName": "InputHdmi1", "name": "Hdmi1", "raw": "x"})
        ins = {e["name"]: e["command"] for e in (device(hub, "3") or {}).get("inputs", [])}
        check(st == 200 and ins.get("HDMI 1") == "Hdmi1", "command-save with oldName: the entry follows the rename",
              "%s %s %s" % (st, r, ins))
        cid = next(c["id"] for c in device(hub, "3")["commands"] if c["name"] == "InputHdmi2")
        st, r = hub.http_post("/api/command-save", {"deviceId": "3", "commandId": cid, "name": "Hdmi2", "raw": "x"})
        ins = {e["name"]: e["command"] for e in (device(hub, "3") or {}).get("inputs", [])}
        check(st == 200 and ins.get("HDMI 2") == "Hdmi2", "command-save by commandId: the entry follows", str(ins))
        cmds = device(hub, "3")["commands"]
        for c in cmds:
            if c["name"] == "InputTv":
                c["name"] = "Tuner"
        st, r = hub.http_post("/api/device-save", {"deviceId": "3", "commands": cmds})
        ins = {e["name"]: e["command"] for e in (device(hub, "3") or {}).get("inputs", [])}
        check(st == 200 and ins.get("TV") == "Tuner", "a device-save commands list renaming a command (same id): it follows",
              str(ins))
        cmds = device(hub, "3")["commands"]
        for c in cmds:
            c["name"] = {"Hdmi1": "Hdmi2", "Hdmi2": "Hdmi1"}.get(c["name"], c["name"])
        st, r = hub.http_post("/api/device-save", {"deviceId": "3", "commands": cmds})
        ins = {e["name"]: e["command"] for e in (device(hub, "3") or {}).get("inputs", [])}
        check(st == 200 and ins.get("HDMI 1") == "Hdmi2" and ins.get("HDMI 2") == "Hdmi1",
              "a device-save swapping two command names: each entry stays on its command (by id)", str(ins))
        for c in cmds:
            c["name"] = {"Hdmi1": "Hdmi2", "Hdmi2": "Hdmi1"}.get(c["name"], c["name"])
        hub.http_post("/api/device-save", {"deviceId": "3", "commands": cmds})
        # the same commands without ids, in another order: the Hub matches them by name, nothing moves
        no_ids = [{k: v for k, v in c.items() if k != "id"} for c in reversed(device(hub, "3")["commands"])]
        before_ins = (device(hub, "3") or {}).get("inputs")
        st, r = hub.http_post("/api/device-save", {"deviceId": "3", "commands": no_ids})
        check(st == 200 and (device(hub, "3") or {}).get("inputs") == before_ins,
              "a device-save with the commands without ids, in another order: the inputs do not move",
              "%s %s %s" % (st, before_ins, (device(hub, "3") or {}).get("inputs")))
        # one renamed without an id, sent first: the Hub gives a command without an id only the id of a
        # stored command of the same name (command_same_slot), so it gets a new one and the entries
        # whose names are still commands stay on them
        no_ids = [{k: v for k, v in c.items() if k != "id"} for c in device(hub, "3")["commands"]]
        hdmi2 = next(c for c in no_ids if c["name"] == "Hdmi2")
        hdmi2["name"] = "Hdmi2b"
        no_ids.remove(hdmi2)
        st, r = hub.http_post("/api/device-save", {"deviceId": "3", "commands": [hdmi2] + no_ids})
        ins = {e["name"]: e["command"] for e in (device(hub, "3") or {}).get("inputs", [])}
        check(st == 200 and ins.get("HDMI 1") == "Hdmi1",
              "a command renamed without an id: an entry whose command name is still there stays on it", str(ins))
        no_ids = [{k: v for k, v in c.items() if k != "id"} for c in device(hub, "3")["commands"]]
        next(c for c in no_ids if c["name"] == "Hdmi2b")["name"] = "Hdmi2"
        hub.http_post("/api/device-save", {"deviceId": "3", "commands": no_ids})
        hub.http_post("/api/device-save", {"deviceId": "3", "inputs": [
            {"name": "HDMI 1", "command": "Hdmi1"}, {"name": "HDMI 2", "command": "Hdmi2"}, {"name": "TV", "command": "Tuner"}]})
        st, r = hub.http_post("/api/command-delete", {"deviceId": "3", "command": "Tuner"})
        ins = {e["name"]: e["command"] for e in (device(hub, "3") or {}).get("inputs", [])}
        check(st == 200 and "TV" not in ins and ins.get("HDMI 1") == "Hdmi1",
              "command-delete: the entries of the deleted command go, the others stay", "%s %s" % (r, ins))

        print("[-] POST /import")
        good = json.loads(stored(hub))
        bad = json.loads(stored(hub))
        bad["devices"][0]["inputs"] = [{"name": "HDMI 1", "command": "Hdmi1"}, {"name": "X", "command": "Nope"}]
        bad["devices"][0]["name"] = "Imported"
        before = stored(hub)
        st, r = hub.http_post("/import", {"target": "devices", "payload": bad}, timeout=10)
        check(st == 400 and 'device 3: inputs[1] "X": command "Nope" is not a command of the device' in str(r.get("error")),
              "an import with a list a save would refuse: 400 naming the device and the entry", "%s %s" % (st, r))
        check(stored(hub) == before, "and nothing is changed")
        good["devices"][0]["inputs"] = [{"name": "HDMI 1", "command": "hdmi1"}]
        st, r = hub.http_post("/import", {"target": "devices", "payload": good}, timeout=10)
        check(st == 200 and (device(hub, "3") or {}).get("inputs") == [{"name": "HDMI 1", "command": "Hdmi1"}],
              "a valid import is restored in the checked form", "%s %s" % (st, r))


def test_loader():
    print("[-] the loader")
    log = tempfile.NamedTemporaryFile(prefix="hub_inputs_", suffix=".log", delete=False)
    log.close()
    hand = {"commandPorts": 1, "devices": [tv(inputs=[
        {"name": "HDMI 1", "command": "InputHdmi1"}, {"name": "Five", "command": "InputHdmi5"},
        {"name": "hdmi 1", "command": "InputTv"}, {"name": "TV", "command": "inputtv"}]),
        {"id": "4", "name": "Box", "type": "IR", "controlPort": 7, "commands": [{"id": "b1", "name": "PowerToggle", "keyCode": "z", "raw": "z"}]}]}
    try:
        with HubHarness(port=PORT_LOAD, log_path=log.name, extra_config_files={"devices.json": hand}) as hub:
            d = device(hub, "3")
            check(d and d.get("inputs") == [{"name": "HDMI 1", "command": "InputHdmi1"}, {"name": "TV", "command": "InputTv"}],
                  "a hand-edited file loads: the valid entries kept, in the stored form", str(d))
            check(d and len(d.get("commands", [])) == 4 and device(hub, "4") is not None, "the rest of the file is kept")
            check("inputs" not in (device(hub, "4") or {}), "a device without the field gets none")
            time.sleep(0.3)
        with open(log.name, errors="replace") as f:
            text = f.read()
        check(text.count("left out") >= 2 and 'device 3: inputs[1] "Five": command "InputHdmi5" is not a command of the device, left out' in text,
              "one log line per dropped entry, naming it", text[-600:])
    finally:
        os.unlink(log.name)


def ha_device():
    return {"id": "21", "name": "Living TV", "type": "HomeAssistant", "source": "ha", "group": "media_player",
            "area": None, "ha": {"key": "k1", "exported": True}, "powerOnDelay": 0, "interDeviceDelay": 0,
            "commands": [
                {"id": "h1", "name": "PowerOn", "label": "On", "transport": "ha", "kind": "button", "class": "power_on",
                 "ha": {"key": "on", "exported": True}},
                {"id": "h2", "name": "Source", "label": "Source", "transport": "ha", "kind": "select", "class": "input",
                 "stateField": "input", "options": ["HDMI 1", "Netflix"], "ha": {"key": "src", "exported": True}}]}


def test_ha():
    print("[-] HomeAssistant devices")
    bare = ha_device()
    bare.update({"id": "22", "name": "Fan", "ha": {"key": "k2", "exported": True}})
    bare["commands"] = bare["commands"][:1]
    cfg = {"devices": [tv(), ha_device(), bare]}
    want = [{"name": "HDMI 1", "command": "Source"}, {"name": "Netflix", "command": "Source"}]
    with HubHarness(port=PORT_HA, extra_config_files={"devices.json": cfg}) as hub:
        check("inputs" not in json.loads(stored(hub))["devices"][1], "devices.json stores no list for it")
        check((device(hub, "21") or {}).get("inputs") == want, "GET /api/inventory: the options of its input select",
              str(device(hub, "21")))
        st, all_devs = hub.http_get("/api/devices")
        d21 = next((d for d in all_devs.get("devices", []) if d.get("id") == "21"), {})
        check(d21.get("inputs") == want, "GET /api/devices too", str(d21))
        check("inputs" not in (device(hub, "3") or {}), "a plain device without a list still has none")
        st, r = hub.http_post("/api/device-save", {"deviceId": "21", "inputs": want, "powerOnDelay": 500})
        check(st == 200 and (device(hub, "21") or {}).get("powerOnDelay") == 500,
              "a save may send the list back unchanged", "%s %s" % (st, r))
        st, r = hub.http_post("/api/device-save", {"deviceId": "21", "inputs": [{"name": "HDMI 1", "command": "Source"}]})
        check(st == 400 and "options of its input select" in str(r.get("error")), "not change it (400)", "%s %s" % (st, r))
        st, r = hub.http_post("/api/device-save", {"deviceId": "21", "inputs": None})
        check(st == 400, "nor remove it (400)", "%s %s" % (st, r))
        st, r = hub.http_post("/api/device-save", {"deviceId": "21", "inputs": []})
        check(st == 400, "nor empty it with [] (400)", "%s %s" % (st, r))
        st, r = hub.http_post("/api/device-save", {"deviceId": "21", "inputs": {"name": "HDMI 1"}})
        check(st == 400, "a value that is not a list: 400", "%s %s" % (st, r))
        st, r = hub.http_post("/api/device-save", {"deviceId": "22", "inputs": [], "powerOnDelay": 300})
        st2, r2 = hub.http_post("/api/device-save", {"deviceId": "22", "inputs": None})
        check(st == 200 and st2 == 200 and "inputs" not in (device(hub, "22") or {}),
              "a HomeAssistant device without an input select: [] or null is what it has (200)",
              "%s %s %s %s" % (st, r, st2, r2))
        st, r = hub.http_post("/api/device-save", {"deviceId": "22", "inputs": [{"name": "HDMI 1", "command": "PowerOn"}]})
        check(st == 400, "and a list for it is 400", "%s %s" % (st, r))



def test_mask_and_views():
    print("[-] credentials hidden and HomeAssistant views in one answer (a copy of the tree)")
    http_dev = {"id": "50", "name": "Lamp", "type": "HTTP", "netHost": "192.0.2.10", "netPort": 80,
                "httpAuthType": "basic", "httpUser": "u", "httpPassword": "p",
                "commands": [{"name": "Power", "httpPath": "/p"}]}
    want = [{"name": "HDMI 1", "command": "Source"}, {"name": "Netflix", "command": "Source"}]
    with HubHarness(port=PORT_MASK, extra_config_files={"devices.json": {"devices": [tv(), ha_device(), http_dev]}}) as hub:
        d50, d21 = device(hub, "50") or {}, device(hub, "21") or {}
        check(d50.get("httpPassword") == "" and d50.get("hasHttpPassword") is True and d21.get("inputs") == want,
              "credentials hidden and the view added in the same answer", "%s %s" % (d50, d21))
        on_disk = json.loads(stored(hub))["devices"]
        check(next(d for d in on_disk if d.get("id") == "50").get("httpPassword") == "p" and
              all("inputs" not in d for d in on_disk if d.get("type") == "HomeAssistant"),
              "the stored file keeps the password and no HomeAssistant list")


def test_report_input():
    print("[-] a reported input (docs/API.md 13.4) is one of the device's inputs")
    tv_dev = tv(inputs=[{"name": "HDMI 1", "command": "InputHdmi1"}, {"name": "TV", "command": "InputTv"}],
                stateSource="ha")
    box = {"id": "4", "name": "Box", "type": "IR", "stateSource": "ha",
           "commands": [{"id": "b1", "name": "PowerOn", "keyCode": "x", "raw": "x"}]}
    ha = ha_device()
    ha["stateSource"] = "ha"
    plain = tv(inputs=[{"name": "HDMI 1", "command": "InputHdmi1"}])
    plain["id"] = "6"
    seq = [0]

    def send(states):
        seq[0] += 1
        return hub.http_post("/api/device-state", {"reporter": "ha", "session": 1, "seq": seq[0], "states": states})

    def entry(dev_id):
        st, r = hub.http_get("/api/device-state")
        return next((e for e in (r or {}).get("devices", []) if e.get("device") == dev_id), {})

    def state(dev, inp):
        return {"device": dev, "available": True, "power": "on", "input": inp}

    with HubHarness(port=PORT_REPORT, env={"HARMONY_TEST_REPORT_GAP_MS": "50"},
                    extra_config_files={"devices.json": {"devices": [tv_dev, box, ha, plain]}}) as hub:
        st, r = send([state("3", "HDMI 1"), state("4", "Anything at all"), state("21", "Netflix")])
        check(st == 200 and r.get("accepted") == 3 and r.get("rejected") == [] and "inputs_dropped" not in r,
              "names from the lists, and any text for a device without a list: all taken, no inputs_dropped",
              "%s %s" % (st, r))
        check(entry("3").get("input") == "HDMI 1" and entry("4").get("input") == "Anything at all"
              and entry("21").get("input") == "Netflix", "stored as reported", str([entry("3"), entry("4"), entry("21")]))
        time.sleep(0.1)
        st, r = send([state("3", "hdmi 1"), state("21", "NETFLIX")])
        check(st == 200 and r.get("accepted") == 2 and entry("3").get("input") == "HDMI 1"
              and entry("21").get("input") == "Netflix",
              "a name equal without case is taken and stored as the list spells it", "%s %s %s" % (st, r, entry("3")))
        time.sleep(0.1)
        st, r = send([dict(state("3", "HDMI 9"), volume=0.4, app="Netflix"), state("4", "HDMI 9"),
                      state("21", "HDMI 2")])
        drop = {e.get("device"): e.get("error") for e in (r or {}).get("inputs_dropped", [])}
        check(st == 200 and r.get("accepted") == 3 and r.get("rejected") == []
              and drop == {"3": "input is not one of the device's inputs",
                           "21": "input is not one of the device's inputs"},
              "a name not in the list is dropped: the entry is taken (200, accepted) and named in "
              "inputs_dropped; no list: taken as it is", "%s %s" % (st, r))
        e3, e21, e4 = entry("3"), entry("21"), entry("4")
        check(e3.get("available") is True and e3.get("power") == "on" and e3.get("input") is None
              and e3.get("volume") == 0.4 and e3.get("app") == "Netflix",
              "the dropped device keeps its power and every other field, with input null", str(e3))
        check(e21.get("power") == "on" and e21.get("input") is None and e4.get("input") == "HDMI 9",
              "the HomeAssistant device too; the device without a list keeps its text", str([e21, e4]))
        time.sleep(0.1)
        ws = hub.ws()
        try:
            seq[0] += 1
            ws.send_json({"action": "device_state", "msgId": 77, "reporter": "ha", "session": 1, "seq": seq[0],
                          "states": [state("3", "HDMI 9")]})
            ack, _ = ws.wait_for("ack", timeout=3, where=lambda m: m.get("msgId") == 77)
        finally:
            ws.close()
        check(ack is not None and ack.get("ok") is True and ack.get("accepted") == 1
              and ack.get("inputs_dropped") == [{"device": "3", "error": "input is not one of the device's inputs"}],
              "the WebSocket ack carries inputs_dropped", str(ack))
        time.sleep(0.1)
        st, r = send([dict(state("3", "HDMI 1"), commands={"Lamp 1": "on", "Lamp 2": "dim"}), state("21", None)])
        check(st == 200 and r.get("accepted") == 2 and r.get("rejected") == [] and "inputs_dropped" not in r
              and r.get("commands_dropped") == [{"device": "3", "commands": ["Lamp 2"],
                                                 "error": "a command's power must be on, off or unknown"}]
              and entry("3").get("commands") == {"Lamp 1": {"power": "on", "level": None}},
              "a command state that cannot be read is left out and named in commands_dropped, the entry applies",
              "%s %s %s" % (st, r, entry("3")))
        time.sleep(0.1)
        st, r = send([{"device": "3", "available": True, "power": "on", "input": ""},
                      {"device": "21", "available": True, "power": "on", "input": 5}])
        rej = {e.get("device"): e.get("error") for e in (r or {}).get("rejected", [])}
        check(st == 200 and r.get("accepted") == 0 and "inputs_dropped" not in r
              and rej.get("3") == "input must be a name of 1 to 63 bytes, or null"
              and rej.get("21") == "input must be a name of 1 to 63 bytes, or null",
              "an input that breaks the text rule (empty, not a string) still rejects the entry", "%s %s" % (st, r))
        e3 = entry("3")
        check(e3.get("available") is False and e3.get("power") == "unknown",
              "a rejected entry goes to unknown, as one left out of the report (rule 1)", str(e3))
        time.sleep(0.1)
        st, r = send([{"device": "3", "available": True, "power": "on", "input": None}])
        check(st == 200 and r.get("accepted") == 1, "an input of null is not checked", "%s %s" % (st, r))
        time.sleep(0.1)
        st, r = send([state("6", "HDMI 9")])
        rej = {e.get("device"): e.get("error") for e in (r or {}).get("rejected", [])}
        check(st == 200 and rej.get("6") == "state source is assumed" and "inputs_dropped" not in r,
              "a device the reporter does not own gives its state source reason, and no input is dropped",
              "%s %s" % (st, r))
        time.sleep(0.1)
        st, r = send([state("3", "HDMI 1")])

        def wait_input(want):
            deadline = time.time() + 5
            while time.time() < deadline and entry("3").get("input") != want:
                time.sleep(0.05)
            return entry("3")

        st, r = hub.http_post("/api/device-save", {"deviceId": "3", "inputs": [
            {"name": "Hdmi 1", "command": "InputHdmi1"}, {"name": "TV", "command": "InputTv"}]})
        e3 = wait_input("Hdmi 1")
        check(st == 200 and e3.get("power") == "on" and e3.get("input") == "Hdmi 1",
              "a list that spells the stored input otherwise: given out as the list now spells it", str(e3))
        st, r = hub.http_post("/api/device-save", {"deviceId": "3", "inputs": [
            {"name": "HDMI One", "command": "InputHdmi1"}, {"name": "TV", "command": "InputTv"}]})
        e3 = wait_input(None)
        check(st == 200 and e3.get("power") == "on" and e3.get("input") is None,
              "a list without the stored input: input null, the rest of the state kept", str(e3))


def test_plugin_report_input():
    print("[-] a plugin's state datagram (13.4, capability plugin_state) gets the same input check")
    dev = {"id": "5", "name": "Plugin TV", "type": "plugin:" + PLUG, "plugin": PLUG, "stateSource": "plugin",
           "commands": [{"id": "p1", "name": "InputHdmi1", "keyCode": "PLUGIN:%s:InputHdmi1" % PLUG},
                        {"id": "p2", "name": "InputTv", "keyCode": "PLUGIN:%s:InputTv" % PLUG}],
           "inputs": [{"name": "HDMI 1", "command": "InputHdmi1"}, {"name": "TV", "command": "InputTv"}]}
    seq = [0]
    out = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    hub_sock = os.path.join(PLUGIN_RUN_DIR, "hub.sock")

    def entry(hub):
        st, r = hub.http_get("/api/device-state?device=5")
        devs = (r or {}).get("devices", [])
        return devs[0] if devs else {}

    def report(hub, inp, done):
        """Sends the datagram and waits until the entry shows it (done): the Hub reads datagrams on
        its main loop, so a read right after the send can still see the entry from before"""
        seq[0] += 1
        out.sendto(json.dumps({"reporter": PLUG, "session": 1, "seq": seq[0], "states": [
            {"device": "5", "available": True, "power": "on", "input": inp}]}).encode("utf-8"), hub_sock)
        deadline = time.time() + 5
        e = entry(hub)
        while time.time() < deadline and not done(e):
            time.sleep(0.05)
            e = entry(hub)
        return e

    log_dir = tempfile.mkdtemp(prefix="inputs_plug_log_")
    log_path = os.path.join(log_dir, "hub.log")
    try:
        with HubHarness(port=PORT_PLUGIN, env={"HARMONY_TEST_REPORT_GAP_MS": "50"}, log_path=log_path,
                        extra_config_files={"devices.json": {"devices": [dev]}}) as hub:
            deadline = time.time() + 5
            while time.time() < deadline and not os.path.exists(hub_sock):
                time.sleep(0.05)
            e = report(hub, "tv", lambda e: e.get("power") == "on")
            check(e.get("source") == "plugin" and e.get("power") == "on" and e.get("input") == "TV",
                  "a name equal without case is taken and stored as the list spells it", str(e))
            time.sleep(0.1)
            e = report(hub, "HDMI 9", lambda e: e.get("input") != "TV")
            check(e.get("available") is True and e.get("power") == "on" and e.get("input") is None,
                  "a name not in the list is dropped: the entry is taken with input null", str(e))
            deadline = time.time() + 3
            text = ""
            while time.time() < deadline and "input of 1 device(s) dropped" not in text:
                time.sleep(0.05)
                with open(log_path, "r", errors="replace") as fh:
                    text = fh.read()
            check("Plugin '%s' state report: input of 1 device(s) dropped, input null (first 5: "
                  "input is not one of the device's inputs)" % PLUG in text,
                  "the plugin path logs the dropped input (a plugin has no answer to read)")
    finally:
        out.close()
        shutil.rmtree(log_dir, ignore_errors=True)


def test_report_input_mqtt():
    print("[-] a dropped input over MQTT: <base>/cmd answers with inputs_dropped, device_state/report logs it")
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "harmony-test", "haDiscovery": False}
    dev = tv(inputs=[{"name": "HDMI 1", "command": "InputHdmi1"}], stateSource="ha")
    log_dir = tempfile.mkdtemp(prefix="inputs_mqtt_log_")
    log_path = os.path.join(log_dir, "hub.log")

    def entry(hub):
        st, r = hub.http_get("/api/device-state?device=3")
        devs = (r or {}).get("devices", [])
        return devs[0] if devs else {}

    def wait_entry(hub, pred):
        deadline = time.time() + 5
        while time.time() < deadline and not pred(entry(hub)):
            time.sleep(0.05)
        return entry(hub)

    def rep(seq, app):
        return {"reporter": "ha", "session": 1, "seq": seq, "states": [
            {"device": "3", "available": True, "power": "on", "input": "HDMI 9", "app": app}]}

    try:
        with HubHarness(port=PORT_REPORT_MQTT, log_path=log_path,
                        env={"HARMONY_MQTT_LIVE": "1", "HARMONY_TEST_REPORT_GAP_MS": "50"},
                        extra_data_files={"mqtt.json": mqtt_cfg},
                        extra_config_files={"devices.json": {"devices": [dev]}}) as hub:
            deadline = time.time() + 10
            while time.time() < deadline and BASE + "/device_state" not in broker.retained:
                time.sleep(0.1)
            cli = MockClient("127.0.0.1", broker.port, "reporter")
            try:
                cli.publish(BASE + "/device_state/report", json.dumps(rep(1, "A")), qos=1)
                e = wait_entry(hub, lambda x: x.get("app") == "A")
                check(e.get("power") == "on" and e.get("input") is None and e.get("app") == "A",
                      "device_state/report: the entry applied with input null", str(e))
                deadline = time.time() + 3
                text = ""
                while time.time() < deadline and "input of 1 device(s) dropped" not in text:
                    time.sleep(0.05)
                    with open(log_path, "r", errors="replace") as fh:
                        text = fh.read()
                check("MQTT device_state/report: input of 1 device(s) dropped, input null (first 3: "
                      "input is not one of the device's inputs)" in text,
                      "device_state/report has no reply: the Hub logs the dropped input")
                time.sleep(0.1)
                cli.subscribe(BASE + "/cmd/response")
                time.sleep(0.2)
                msg = rep(2, "B")
                msg.update({"id": "in1", "action": "device_state"})
                cli.publish(BASE + "/cmd", json.dumps(msg), qos=1)
                m = cli.wait_for(BASE + "/cmd/response", 5, lambda p: json.loads(p).get("id") == "in1")
                r = json.loads(m[1]) if m else {}
                check(r.get("ok") is True and r.get("accepted") == 1 and r.get("rejected") == []
                      and r.get("inputs_dropped") == [{"device": "3", "error": "input is not one of the device's inputs"}],
                      "<base>/cmd device_state: the reply carries inputs_dropped", str(r))
            finally:
                cli.close()
    finally:
        broker.close()
        shutil.rmtree(log_dir, ignore_errors=True)


def combo():
    return {"id": "7", "name": "Combo", "type": "Combined", "transports": ["ir", "http"], "controlPort": 7,
            "http": {"netHost": "192.0.2.9", "netPort": 80},
            "commands": [{"id": "a1", "name": "HDMI1", "transport": "ir", "keyCode": "x", "raw": "x"},
                         {"id": "a2", "name": "HDMI1", "transport": "http", "httpPath": "/h1"},
                         {"id": "a3", "name": "Power", "transport": "ir", "keyCode": "x", "raw": "x"}],
            "inputs": [{"name": "HDMI 1", "command": "HDMI1"}]}


def test_combined():
    print("[-] a Combined device: two commands named HDMI1 (ir first, then http)")
    with HubHarness(port=PORT_COMBINED, extra_config_files={"devices.json": {"devices": [combo()]}}) as hub:
        d = device(hub, "7")
        check(d and [c.get("id") for c in d.get("commands", [])] == ["a1", "a2", "a3"]
              and d.get("inputs") == [{"name": "HDMI 1", "command": "HDMI1"}], "loaded as written", str(d))
        st, r = hub.http_post("/api/command-save", {"deviceId": "7", "commandId": "a2", "name": "HDMI1-http",
                                                    "transport": "http", "httpPath": "/h1"})
        d = device(hub, "7")
        check(st == 200 and d.get("inputs") == [{"name": "HDMI 1", "command": "HDMI1"}],
              "command-save renaming the second HDMI1 leaves the entry on the first", "%s %s %s" % (st, r, d))
        st, r = hub.http_post("/api/command-save", {"deviceId": "7", "commandId": "a1", "name": "HDMI1-ir",
                                                    "transport": "ir", "keyCode": "x"})
        d = device(hub, "7")
        check(st == 200 and d.get("inputs") == [{"name": "HDMI 1", "command": "HDMI1-ir"}],
              "renaming the first one moves the entry with it", "%s %s %s" % (st, r, d))
    with HubHarness(port=PORT_COMBINED, extra_config_files={"devices.json": {"devices": [combo()]}}) as hub:
        cmds = device(hub, "7")["commands"]
        for c in cmds:
            if c.get("id") == "a2":
                c["name"] = "HDMI1-http"
        st, r = hub.http_post("/api/device-save", {"deviceId": "7", "commands": cmds})
        d = device(hub, "7")
        check(st == 200 and d.get("inputs") == [{"name": "HDMI 1", "command": "HDMI1"}],
              "a device-save renaming the second HDMI1 leaves the entry on the first", "%s %s %s" % (st, r, d))


def test_plugin_datagram_size():
    print("[-] the command datagram of a plugin device without config leaves the input list out")
    pid = "sizer"
    big = [{"name": ("Input %02d " % i) + "n" * 54, "command": "InputTelevisionTunerAntennaCableSatellite"}
           for i in range(32)]
    dev = {"id": "5", "name": "Plugin TV", "type": "plugin:" + pid, "plugin": pid,
           "commands": [{"id": "p1", "name": "InputTelevisionTunerAntennaCableSatellite", "keyCode": "PLUGIN:%s:tv" % pid},
                        {"id": "p2", "name": "Home", "keyCode": "PLUGIN:%s:home" % pid}],
           "inputs": big}
    os.makedirs(PLUGIN_RUN_DIR, exist_ok=True)
    path = os.path.join(PLUGIN_RUN_DIR, pid + ".sock")
    with HubHarness(port=PORT_DGRAM, dry_run=False, extra_config_files={"devices.json": {"devices": [dev]}}) as hub:
        d = os.path.join(hub.data_dir, "plugins", pid)
        os.makedirs(os.path.join(d, "bin"), exist_ok=True)
        with open(os.path.join(d, "manifest.json"), "w") as f:
            json.dump({"id": pid, "version": "1.0.0", "entrypoint": "bin/drv"}, f)
        with open(os.path.join(d, "bin", "drv"), "w") as f:
            f.write("#!/bin/sh\nexec sleep 300\n")
        os.chmod(os.path.join(d, "bin", "drv"), 0o755)
        check(len((device(hub, "5") or {}).get("inputs", [])) == 32, "the device has its 32 inputs")
        try:
            os.unlink(path)
        except OSError:
            pass
        s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        s.bind(path)
        s.settimeout(3)
        try:
            hub.http_post("/api/ir-send", {"deviceId": "5", "command": "Home"})
            try:
                raw = s.recv(65536)
            except socket.timeout:
                raw = b""
        finally:
            s.close()
            try:
                os.unlink(path)
            except OSError:
                pass
        try:
            cfg = json.loads(raw).get("config") or {}
        except ValueError:
            cfg = None
        check(raw and len(raw) < 4096 and cfg is not None and "inputs" not in cfg and "commands" not in cfg
              and cfg.get("plugin") == pid,
              "one datagram under 4 KB, the device as config without commands and inputs",
              "%d bytes, %s" % (len(raw), sorted(cfg) if isinstance(cfg, dict) else cfg))


def test_import_ignored():
    print("[-] /import: the list of a device the import leaves out is not checked")
    plain = {"id": "30", "name": "OldHA", "type": "HomeAssistant",
             "commands": [{"id": "z1", "name": "Source", "keyCode": "x", "raw": "x"}],
             "inputs": [{"name": "A", "command": "Nope"}]}
    with HubHarness(port=PORT_IMPORT, extra_config_files={"devices.json": {"devices": [tv()]}}) as hub:
        st, r = hub.http_post("/import", {"target": "devices", "payload": {"devices": [tv(), plain]}}, timeout=10)
        ids = [str(d.get("id")) for d in json.loads(stored(hub)).get("devices", [])]
        check(st == 200 and "30" not in ids and "3" in ids,
              "a HomeAssistant-typed device without ha.key and a bad list: ignored, the import taken",
              "%s %s %s" % (st, r, ids))
        bad_tv = tv(inputs=[{"name": "A", "command": "Nope"}])
        st, r = hub.http_post("/import", {"target": "devices", "payload": {"devices": [bad_tv]}}, timeout=10)
        check(st == 400 and "device 3" in json.dumps(r), "a written device's bad list still refuses it", "%s %s" % (st, r))


def test_plugin_config_key():
    print("[-] a plugin config field named inputs does not take the device's list")
    pid = "ckey"
    dev = {"id": "5", "name": "Plugin Box", "type": "plugin:" + pid, "plugin": pid, "config": {"host": "x"},
           "commands": [{"id": "k1", "name": "Home", "keyCode": "PLUGIN:%s:home" % pid}]}
    with HubHarness(port=PORT_CFGKEY, extra_config_files={"devices.json": {"devices": [dev]}}) as hub:
        d = os.path.join(hub.data_dir, "plugins", pid)
        os.makedirs(os.path.join(d, "bin"), exist_ok=True)
        with open(os.path.join(d, "manifest.json"), "w") as f:
            json.dump({"id": pid, "version": "1.0.0", "entrypoint": "bin/drv", "device_definition": {
                "display_name": "Key Box", "config_fields": [{"key": "host", "type": "string"},
                                                             {"key": "inputs", "type": "string"}]}}, f)
        with open(os.path.join(d, "bin", "drv"), "w") as f:
            f.write("#!/bin/sh\nexit 0\n")
        os.chmod(os.path.join(d, "bin", "drv"), 0o755)
        # the legacy editor's form post sends the list as JSON text, which a config field would copy
        text = json.dumps([{"name": "Home", "command": "Home"}])
        st, r = hub.http_post("/ir/device", {"deviceId": "5", "plugin": pid, "host": "y", "inputs": text})
        got = device(hub, "5") or {}
        cfg = got.get("config") or {}
        check(st == 200 and got.get("inputs") == [{"name": "Home", "command": "Home"}]
              and cfg.get("inputs") != text and cfg.get("host") == "y",
              "the list is the device's; config does not get its text (the other field is copied)",
              "%s %s %s" % (st, r, got))


def test_plugin_reads_names():
    print("[-] a plugin reads the names over loopback, with authentication on (docs/PLUGINS.md)")
    users = {"auth_enabled": True, "users": [{"username": "admin", "password": "secret123", "role": "admin"}]}
    cfg = {"devices": [tv(inputs=[{"name": "HDMI 1", "command": "InputHdmi1"}])]}
    with HubHarness(port=PORT_LOOPBACK, host="127.0.0.2",
                    extra_config_files={"users.json": users, "devices.json": cfg}) as hub:
        st, r = hub.http_get("/api/inventory")
        check(st == 401, "from another address without a token: 401", str(st))
        st, inv = _http("127.0.0.1", PORT_LOOPBACK, "GET", "/api/inventory", None, {}, 3.0)
        d3 = next((d for d in (inv or {}).get("devices", []) if str(d.get("id")) == "3"), {}) if isinstance(inv, dict) else {}
        check(st == 200 and d3.get("inputs") == [{"name": "HDMI 1", "command": "InputHdmi1"}],
              "from 127.0.0.1 without a token: 200 with the device's inputs", "%s %s" % (st, d3))


def test_mqtt():
    print("[-] MQTT inventory/<id>")
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "harmony-test", "haDiscovery": False}
    long_list = [{"name": ("Input %02d " % i) + "n" * 54, "command": "InputTelevisionTunerAntennaCableSatellite"}
                 for i in range(32)]
    few = {"id": "8", "name": "Few", "type": "IR", "controlPort": 7, "inputs": long_list, "commands": [
        {"id": "f%d" % i, "name": n, "keyCode": "x", "raw": "x"}
        for i, n in enumerate(["InputTelevisionTunerAntennaCableSatellite", "PowerOn", "PowerOff", "Home"])]}
    many_cmds = [{"id": "m%d" % i, "name": "CommandWithALongName%04d" % i, "keyCode": "x", "raw": "x"}
                 for i in range(200)]
    many = {"id": "9", "name": "Many", "type": "IR", "controlPort": 7, "commands": many_cmds[:3],
            "inputs": [{"name": "TV", "command": "CommandWithALongName0000"}]}
    cfg = {"devices": [tv(inputs=[{"name": "TV", "command": "InputTv"}]), ha_device(), few, many]}

    def wait_for(pred, timeout=10):
        deadline = time.time() + timeout
        while time.time() < deadline and not pred():
            time.sleep(0.1)
        return pred()

    def topic_json(t):
        try:
            return json.loads(broker.retained.get(t) or "null")
        except ValueError:
            return None

    fail_dir = tempfile.mkdtemp(prefix="hng-inputs-mqtt-")
    fail_file = os.path.join(fail_dir, "publish_fails")
    try:
        with HubHarness(port=PORT_MQTT, env={"HARMONY_MQTT_LIVE": "1", "HARMONY_TEST_MQTT_FAIL_FILE": fail_file},
                        extra_data_files={"mqtt.json": mqtt_cfg},
                        extra_config_files={"devices.json": cfg}) as hub:
            topics = (BASE + "/inventory/3", BASE + "/inventory/21", BASE + "/inventory/8", BASE + "/inventory/9")
            wait_for(lambda: all(t in broker.retained for t in topics))
            d3, d21, d8, d9 = (topic_json(t) or {} for t in topics)
            check(d3.get("inputs") == [{"name": "TV", "command": "InputTv"}], "a plain device's list", str(d3))
            check(d21.get("inputs") == [{"name": "HDMI 1", "command": "Source"}, {"name": "Netflix", "command": "Source"}],
                  "a HomeAssistant device's select options", str(d21))
            check(len(d8.get("inputs", [])) == 32 and "part" not in d8 and BASE + "/inventory/8/1" not in broker.retained,
                  "few commands and a long input list: one topic with the whole list (the split counts commands)",
                  "%s keys, parts %s" % (sorted(d8), [t for t in broker.retained if t.startswith(BASE + "/inventory/8/")]))
            check(d9.get("inputs") == [{"name": "TV", "command": "CommandWithALongName0000"}] and "part" not in d9,
                  "a small device is one topic", str(d9))
            st, r = hub.http_post("/api/device-save", {"deviceId": "9", "commands": many_cmds})
            parts = (BASE + "/inventory/9/1", BASE + "/inventory/9/2")
            wait_for(lambda: all(t in broker.retained for t in parts) and BASE + "/inventory/9" not in broker.retained)
            p1, p2 = (topic_json(t) or {} for t in parts)
            check(st == 200 and p1.get("parts") == 2 and p1.get("inputs") == d9.get("inputs") and "inputs" not in p2,
                  "split by its 200 commands: the list in part 1 only", "%s %s %s" % (st, sorted(p1), sorted(p2)))
            check(BASE + "/inventory/9" not in broker.retained,
                  "the whole topic of a device now in parts is cleared (a client reading it saw no list)",
                  str(sorted(t for t in broker.retained if "/inventory/9" in t)))
            st, r = hub.http_post("/api/device-save", {"deviceId": "9", "commands": many_cmds[:3]})
            wait_for(lambda: BASE + "/inventory/9" in broker.retained and not any(t in broker.retained for t in parts))
            check(st == 200 and BASE + "/inventory/9" in broker.retained and not any(t in broker.retained for t in parts),
                  "back to whole: the parts are cleared", str(sorted(t for t in broker.retained if "/inventory/9" in t)))

            # Publishes that fail (a send error while the Hub still counts the link as up): the
            # record of what the broker may hold must not follow them, so a later republish (a
            # reconnect, a sync) clears what the failed one could not
            st, r = hub.http_post("/api/device-save", {"deviceId": "9", "commands": many_cmds})
            wait_for(lambda: all(t in broker.retained for t in parts) and BASE + "/inventory/9" not in broker.retained)
            check(st == 200 and all(t in broker.retained for t in parts), "split again", str(st))
            open(fail_file, "w").close()
            st, r = hub.http_post("/api/device-save", {"deviceId": "9", "commands": many_cmds[:3]})
            st_del, r_del = hub.http_post("/api/device-delete", {"deviceId": "8"})
            time.sleep(1.0)  # the failed publishes of both changes are done
            check(st == 200 and st_del == 200 and all(t in broker.retained for t in parts)
                  and BASE + "/inventory/8" in broker.retained,
                  "with publishing failing nothing reaches the broker", "%s %s %s" % (st, st_del, sorted(
                      t for t in broker.retained if "/inventory/9" in t or "/inventory/8" in t)))
            os.unlink(fail_file)
            cmd = MockClient("127.0.0.1", broker.port, "commander")
            cmd.publish(BASE + "/sync", "PRESS", qos=1)
            wait_for(lambda: BASE + "/inventory/9" in broker.retained and not any(t in broker.retained for t in parts)
                     and BASE + "/inventory/8" not in broker.retained)
            cmd.close()
            check(BASE + "/inventory/9" in broker.retained and not any(t in broker.retained for t in parts),
                  "split to whole while the publishes failed: the next republish clears the parts",
                  str(sorted(t for t in broker.retained if "/inventory/9" in t)))
            check(BASE + "/inventory/8" not in broker.retained,
                  "a device removed while the clears failed: the next republish clears its topic",
                  str(sorted(t for t in broker.retained if "/inventory/8" in t)))

            # One publish of a pass fails (part 2), the device then goes back to what it was: the
            # failed pass must not leave the old hash, or the change back is not published and the
            # broker keeps part 1 alone
            def fail_only(topic):
                with open(fail_file, "w") as f:
                    f.write(topic)
            whole_t = BASE + "/inventory/9"
            fail_only(BASE + "/inventory/9/2")
            st, r = hub.http_post("/api/device-save", {"deviceId": "9", "commands": many_cmds})
            wait_for(lambda: parts[0] in broker.retained and whole_t not in broker.retained)
            os.unlink(fail_file)
            st2, r = hub.http_post("/api/device-save", {"deviceId": "9", "commands": many_cmds[:3]})
            wait_for(lambda: whole_t in broker.retained and not any(t in broker.retained for t in parts))
            check(st == 200 and st2 == 200 and whole_t in broker.retained
                  and not any(t in broker.retained for t in parts),
                  "a pass with one failed part, then the device back as it was: published again at once",
                  str(sorted(t for t in broker.retained if "/inventory/9" in t)))
            # Whole to split with one clear failing (part 2), then split again: the whole topic the
            # failed pass published is cleared by the next one
            st, r = hub.http_post("/api/device-save", {"deviceId": "9", "commands": many_cmds})
            wait_for(lambda: all(t in broker.retained for t in parts) and whole_t not in broker.retained)
            fail_only(BASE + "/inventory/9/2")
            st2, r = hub.http_post("/api/device-save", {"deviceId": "9", "commands": many_cmds[:3]})
            wait_for(lambda: whole_t in broker.retained and parts[0] not in broker.retained)
            os.unlink(fail_file)
            st3, r = hub.http_post("/api/device-save", {"deviceId": "9", "commands": many_cmds[:150]})
            wait_for(lambda: all(t in broker.retained for t in parts) and whole_t not in broker.retained)
            check(st2 == 200 and st3 == 200 and all(t in broker.retained for t in parts) and whole_t not in broker.retained,
                  "back to parts after a pass whose clear failed: the whole topic it published is cleared",
                  str(sorted(t for t in broker.retained if "/inventory/9" in t)))
            # A device removed while one clear fails (part 2), then restored unchanged (iranl on
            # #549): the kept record must not keep the old hash, or the restored device matches it
            # and part 1, already cleared, stays missing until a reconnect or a sync
            saved = json.loads(stored(hub))
            fail_only(BASE + "/inventory/9/2")
            st, r = hub.http_post("/api/device-delete", {"deviceId": "9"})
            wait_for(lambda: parts[0] not in broker.retained)
            time.sleep(0.5)  # the failed clear of part 2 is done
            removed = sorted(t for t in broker.retained if "/inventory/9" in t)
            os.unlink(fail_file)
            st2, r = hub.http_post("/import", {"target": "devices", "payload": saved}, timeout=10)
            wait_for(lambda: all(t in broker.retained for t in parts))
            check(st == 200 and removed == [parts[1]] and st2 == 200 and all(t in broker.retained for t in parts)
                  and whole_t not in broker.retained,
                  "a device removed while a clear failed, then restored unchanged: published again at once",
                  "%s %s %s %s" % (st, removed, st2, sorted(t for t in broker.retained if "/inventory/9" in t)))
    finally:
        broker.close()
        if os.path.exists(fail_file):
            os.unlink(fail_file)
        os.rmdir(fail_dir)


def main():
    test_save()
    test_loader()
    test_ha()
    test_mask_and_views()
    test_report_input()
    test_plugin_report_input()
    test_report_input_mqtt()
    test_combined()
    test_plugin_datagram_size()
    test_import_ignored()
    test_plugin_config_key()
    test_plugin_reads_names()
    test_mqtt()
    if failed:
        print("[-] test_device_inputs_hub: %d failed" % failed)
        sys.exit(1)
    print("[+] test_device_inputs_hub: all passed")


if __name__ == "__main__":
    main()
