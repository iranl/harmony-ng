#!/usr/bin/env python3
"""
Fixed values in bindings (docs/API.md 12.4 "Fixed values in bindings") and the activity rule of
12.1, against hub_daemon_test with a fake bridge (the one of tests/test_ha_transport.py).

Covers: the saves that refuse a binding or step on a slider or select without a value the
command takes (key map, screen layout and Bluetooth remote map saves at any depth, activity
saves in JSON and text form, power sequences of device-save, Test Live; a save takes a select
option the current catalog does not offer when a catalog could offer it, Test Live does not),
the value a stored
activity step or power step sends, Test Live's value, a remote key's value through the key
channel, the MQTT alias topic's payload as the value of a slider or select (a text payload to
another command is no value), and an activity started from port 8088 (runactivity) or MQTT
(activity/set) without a broker login that still sends its Home Assistant steps (12.1). Port
8088's changeChannel refused for Home Assistant digits is checked in tests/test_ha_transport.py.
"""

import json
import os
import shutil
import socket
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_ha_transport as T  # noqa: E402
from hub_harness import HubHarness  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

T.PORT = 8964
T.LEGACY_PORT = 18089
BASE = "harmony/havalues"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


call = T.call


def refused(st, r, where):
    """a save refused for a value the command does not take, naming the binding (where)"""
    err = (r or {}).get("error") or "" if isinstance(r, dict) else ""
    return st == 400 and err.startswith("value out of range: ") and where in err
send = T.send
cmd = T.cmd

LIGHTS = {"key": "light.values", "name": "Values light", "group": "light", "state": True, "commands": [
    cmd("on", "PowerOn", cls="power_on"),
    cmd("off", "PowerOff", cls="power_off"),
    cmd("brightness", "Brightness", "slider", stateField="level", by=True),
    cmd("dim", "Dim", "slider", "step"),
    cmd("scene", "Scene"),
    cmd("one", "1"), cmd("two", "2"), cmd("bright_up", "BrightnessUp", cls="step")]}
MEDIA = {"key": "media_player.values_tv", "name": "Values TV", "group": "media_player", "state": False,
         "commands": [cmd("source", "Source", "select", "input", options=["HDMI 1", "HDMI 2", "1080"])]}
HEATER = {"key": "climate.values", "name": "Values heater", "group": "climate", "state": False, "commands": [
    cmd("temperature", "Temperature", "slider", stateField="level", range=[15, 32], step=0.5, unit="C", by=True)]}


def wait_idle(session, act=None, timeout=8.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        st, r = call("GET", "/api/activity", None, session)
        r = r or {}
        if not r.get("busy") and not r.get("sending") and (act is None or r.get("activity") == act):
            return True
        time.sleep(0.2)
    return False


def frames(br, mark, n, timeout=3.0, session=None):
    br.wait_cmds(mark, n, timeout)
    if session:
        wait_idle(session)
    time.sleep(0.3)
    return br.since(mark)


def main():
    tmp = tempfile.mkdtemp(prefix="ha_values_")
    sock = os.path.join(tmp, "keys.sock")
    log = os.path.join(tmp, "hub.log")
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "havalues", "haDiscovery": False}

    print("[-] ha values: fixed values in bindings, the activity rule")
    with HubHarness(port=T.PORT, host=T.HOST, log_path=log,
                    env={"HARMONY_MQTT_LIVE": "1", "HARMONY_TEST_HA_TIMEOUT_MS": str(T.TIMEOUT_MS)},
                    args=["--key-socket", sock, "--legacy-port", str(T.LEGACY_PORT), "--ssdp-port", "0"],
                    extra_config_files={"users.json": T.USERS, "settings.json": T.settings_legacy()},
                    extra_data_files={"mqtt.json": mqtt_cfg},
                    extra_root_files={"luaworks/provision/preferences": {"remoteId": T.REMOTE_ID, "accountId": 42}}):
        st, r = call("POST", "/api/auth/token", {"username": "admin", "password": "secret123"})
        session = r.get("access_token") if isinstance(r, dict) else None
        st, r = call("POST", "/api/auth/tokens", {"name": "ha-bridge", "role": "admin"}, session)
        admin_tok = r.get("token") if isinstance(r, dict) else None
        check(session and admin_tok, "session and admin token", str(r))

        st, r = call("GET", "/api/status", None, session)
        check("ha_value_by" in (r or {}).get("capabilities", []), "capability ha_value_by in GET /api/status", str(r))

        br = T.FakeBridge(admin_tok)
        ack = br.catalog([LIGHTS, MEDIA, HEATER])
        ids = {d["key"]: d["deviceId"] for d in (ack or {}).get("devices") or []}
        light, tv = ids.get(LIGHTS["key"]), ids.get(MEDIA["key"])
        check(ack and ack.get("ok") is True and light and tv, "catalog accepted", str(ack)[:300])
        br.start()

        # ---- key map, screen layout and Bluetooth remote map saves: every binding at any depth
        def kmap(binding, where="key"):
            act = {"VolumeUp": {"action": "device_cmd", "deviceId": tv, "command": "Source"}}
            if where == "key":
                act["VolumeUp"] = binding
            elif where == "long":
                act["VolumeUp"]["value"] = "HDMI 1"
                act["VolumeUp"]["longPress"] = binding
            elif where == "screen":
                act["VolumeUp"]["value"] = "HDMI 1"
                act["screen_buttons"] = [dict(binding, label="X")]
            elif where == "favorite":
                act["VolumeUp"]["value"] = "HDMI 1"
                act["favorites"] = [dict(binding, label="X")]
            return {"activities": {"-1": act}}

        b_none = {"action": "device_cmd", "deviceId": tv, "command": "Source"}
        # an option the catalog does not offer now (a media player's source list changes, often while
        # it is off): a save keeps it, its press sends nothing until a catalog offers it again
        b_gone = dict(b_none, value="HDMI 3")
        # a value no catalog could offer as an option (ha_catalog.c: 1 to 31 bytes, no <, > or
        # control characters): a save refuses it
        b_bad = dict(b_none, value="HDMI <3>")
        b_ok = dict(b_none, value="HDMI 2")
        # no value: today's editors write none, so the save takes it (the press sends nothing)
        for where in ("key", "long", "screen", "favorite"):
            st, r = call("POST", "/api/rf-mapping-save?slot=1", kmap(b_none, where), session)
            check(st == 200, "key map save, %s: a select without a value is saved" % where, "%s %s" % (st, r))
        paths = {"key": "activities.-1.VolumeUp", "long": "activities.-1.VolumeUp.longPress",
                 "screen": "activities.-1.screen_buttons[0]", "favorite": "activities.-1.favorites[0]"}
        for where in ("key", "long", "screen", "favorite"):
            st, r = call("POST", "/api/rf-mapping-save?slot=1", kmap(b_gone, where), session)
            check(st == 200, "key map save, %s: an option the catalog does not offer now is saved" % where,
                  "%s %s" % (st, r))
        for where in ("key", "long", "screen", "favorite"):
            st, r = call("POST", "/api/rf-mapping-save?slot=1", kmap(b_bad, where), session)
            check(refused(st, r, paths[where]) and "device %s, command Source" % tv in r.get("error", ""),
                  "key map save, %s: a value no catalog could offer is refused, the binding named" % where,
                  "%s %s" % (st, r))
        st, r = call("POST", "/api/rf-mapping-save?slot=1",
                     kmap({"action": "device_cmd", "deviceId": light, "command": "Brightness", "value": 1.5}), session)
        check(refused(st, r, "VolumeUp"), "key map save: a slider value above 1 is refused", "%s %s" % (st, r))
        st, r = call("POST", "/api/rf-mapping-save?slot=1",
                     kmap({"action": "device_cmd", "deviceId": light, "command": "Brightness", "value": "0.5"}), session)
        check(refused(st, r, "VolumeUp"), "key map save: a slider value given as text is refused", "%s %s" % (st, r))
        st, r = call("POST", "/api/rf-mapping-save?slot=1", kmap(b_ok, "screen"), session)
        check(st == 200, "key map save: a select with one of its options is saved", "%s %s" % (st, r))
        st, r = call("POST", "/api/rf-mapping-save?slot=1",
                     kmap({"action": "device_cmd", "deviceId": light, "command": "Scene", "value": 3}), session)
        check(st == 200, "key map save: a value on a command that takes none is let through", "%s %s" % (st, r))
        # a device page: its bindings take the device from the section key, as hub_rf reads them
        st, r = call("POST", "/api/rf-mapping-save?slot=1",
                     {"activities": {}, "devices": {tv: {"OK": {"command": "Source", "value": ""}}}}, session)
        check(refused(st, r, "devices.%s.OK" % tv), "key map save: a device page key's value is checked",
              "%s %s" % (st, r))
        st, r = call("POST", "/api/rf-mapping-save?slot=1",
                     {"activities": {}, "devices": {tv: {"screen_buttons": [{"label": "X", "command": "Source",
                                                                             "value": 7}]}}}, session)
        check(refused(st, r, "devices.%s.screen_buttons[0]" % tv),
              "key map save: a device page screen button's value is checked", "%s %s" % (st, r))
        st, r = call("POST", "/api/rf-mapping-save?slot=1",
                     {"activities": {}, "devices": {tv: {"OK": {"command": "Source", "value": "HDMI 2"},
                                                         "screen_buttons": [{"label": "X", "command": "Source"}]}}},
                     session)
        check(st == 200, "key map save: a device page with a good value and one without is saved", "%s %s" % (st, r))
        st, r = call("POST", "/api/remote-mapping-save",
                     {"remote": {"bdaddr": ""}, "activities": {"-1": {"Up": b_none}}}, session)
        check(st == 200, "Bluetooth remote map save: a select without a value is saved", "%s %s" % (st, r))
        st, r = call("POST", "/api/remote-mapping-save",
                     {"remote": {"bdaddr": ""}, "activities": {"-1": {"Up": b_gone}}}, session)
        check(st == 200, "Bluetooth remote map save: an option the catalog does not offer now is saved",
              "%s %s" % (st, r))
        st, r = call("POST", "/api/remote-mapping-save",
                     {"remote": {"bdaddr": ""}, "activities": {"-1": {"Up": {"action": "device_cmd", "targetDevice": tv,
                                                                            "command": "Source", "value": "H" * 32}}}},
                     session)
        check(refused(st, r, "activities.-1.Up"),
              "Bluetooth remote map save: a binding that names its device targetDevice only is checked",
              "%s %s" % (st, r))
        st, r = call("POST", "/api/ui-remote-layout", {"buttons": [dict(b_none, label="TV")]}, session)
        check(st == 200, "screen layout save: a select without a value is saved", "%s %s" % (st, r))
        st, r = call("POST", "/api/ui-remote-layout", {"buttons": [dict(b_gone, label="TV")]}, session)
        check(st == 200, "screen layout save: an option the catalog does not offer now is saved", "%s %s" % (st, r))
        st, r = call("POST", "/api/ui-remote-layout", {"buttons": [dict(b_bad, label="TV")]}, session)
        check(refused(st, r, "buttons[0]"), "screen layout save: a value no catalog could offer is refused",
              "%s %s" % (st, r))

        # ---- "by": a slider changed by a step, instead of a value
        heater = ids.get(HEATER["key"])

        def by_error(st, r, text, where="activities.-1.VolumeUp"):
            err = (r or {}).get("error") or ""
            return st == 400 and err.startswith(text + ": ") and where in err

        b_by = {"action": "device_cmd", "deviceId": light, "command": "Brightness", "by": -5}
        for where in ("key", "long", "screen", "favorite"):
            st, r = call("POST", "/api/rf-mapping-save?slot=1", kmap(b_by, where), session)
            check(st == 200, "key map save, %s: a slider's by is saved" % where, "%s %s" % (st, r))
        st, r = call("GET", "/api/rf-mapping?slot=1", None, session)
        check('"by": -5' in json.dumps(r), "the key map keeps the by", json.dumps(r)[:300])
        for bad in (0, "1", True, 65536, -65536):
            st, r = call("POST", "/api/rf-mapping-save?slot=1", kmap(dict(b_by, by=bad)), session)
            check(by_error(st, r, "by out of range"), "key map save: by %r is refused" % (bad,), "%s %s" % (st, r))
        st, r = call("POST", "/api/rf-mapping-save?slot=1", kmap(dict(b_by, value=0.5)), session)
        check(by_error(st, r, "by out of range"), "key map save: by and a value together are refused", "%s %s" % (st, r))
        st, r = call("POST", "/api/rf-mapping-save?slot=1", kmap(dict(b_none, by=1)), session)
        check(by_error(st, r, "the command cannot be changed by a step"), "key map save: a select has no by",
              "%s %s" % (st, r))
        # a slider the catalog does not mark now may be marked again: saved, and refused at a press
        st, r = call("POST", "/api/rf-mapping-save?slot=1", kmap(dict(b_by, command="Dim")), session)
        check(st == 200, "key map save: a by on a slider the catalog does not mark now is saved", "%s %s" % (st, r))
        m = br.mark()
        st, r = call("POST", "/api/ir-send", {"deviceId": light, "command": "Dim", "by": 1}, session)
        check(st == 400 and r.get("error") == "the command cannot be changed by a step" and not br.since(m),
              "a send: a by on a slider the catalog does not mark is refused", "%s %s" % (st, r))
        st, r = call("POST", "/api/ir-send", {"deviceId": light, "command": "Brightness", "by": 0}, session)
        check(st == 400 and r.get("error") == "by out of range", "a send: by 0 is refused", "%s %s" % (st, r))
        m = br.mark()
        st, r = call("POST", "/api/ir-send", {"deviceId": light, "command": "Brightness", "by": 2.5}, session)
        got = frames(br, m, 1)
        check(st == 200 and len(got) == 1 and got[0].get("by") == 2.5 and "value" not in got[0],
              "a send: the by reaches Home Assistant, without a value", "%s %s %s" % (st, r, got))

        # ---- activity saves: JSON steps and the text form
        def act_body(steps, aid="61", devs=None):
            return {"id": aid, "name": "Values %s" % aid, "deviceIds": devs if devs is not None else [],
                    "startSequence": steps, "stopSequence": []}

        st, r = call("POST", "/api/activity-save",
                     act_body([{"type": "Command", "deviceId": tv, "command": "Source"}]), session)
        check(st == 200, "activity save: a select step without a value is saved", "%s %s" % (st, r))
        st, r = call("POST", "/api/activity-save",
                     act_body("Command|%s|Source|0|0" % tv), session)
        check(st == 200, "activity save: a text-form line on a select is saved", "%s %s" % (st, r))
        st, r = call("POST", "/api/activity-save",
                     act_body([{"type": "Delay", "delay": 100},
                               {"type": "Command", "deviceId": light, "command": "Brightness", "value": True}]), session)
        check(refused(st, r, "startSequence[1]") and "command Brightness" in r.get("error", ""),
              "activity save: a value of the wrong type is out of range, the step named", "%s %s" % (st, r))
        body = act_body([])
        body["stopSequence"] = [{"type": "Command", "deviceId": tv, "command": "Source", "value": "HDMI\t9"}]
        st, r = call("POST", "/api/activity-save", body, session)
        check(refused(st, r, "stopSequence[0]"), "activity save: a stop step's value is checked too", "%s %s" % (st, r))
        st, r = call("POST", "/api/activity-save",
                     act_body([{"type": "Command", "deviceId": tv, "command": "Source", "value": "H" * 40}]), session)
        check(refused(st, r, "startSequence[0]"),
              "activity save: a value longer than a stored step holds is refused, not cut", "%s %s" % (st, r))
        st, r = call("POST", "/api/activity-save",
                     act_body([{"type": "Command", "deviceId": tv, "command": "Source", "value": "HDMI 9"}]), session)
        check(st == 200, "activity save: an option the catalog does not offer now is saved", "%s %s" % (st, r))
        steps = [{"type": "Command", "deviceId": tv, "command": "Source", "value": "HDMI 2"},
                 {"type": "Command", "deviceId": light, "command": "Brightness", "value": 0.123456789123},
                 {"type": "Command", "deviceId": "1", "command": "VolumeUp", "value": {"x": "y" * 4000}},
                 {"type": "Command", "deviceId": "1", "command": "PowerOn", "value": "z" * 3000},
                 {"type": "Command", "deviceId": light, "command": "Scene", "value": 3}]
        st, r = call("POST", "/api/activity-save", act_body(steps), session)
        check(st == 200, "activity save: steps with their values are saved", "%s %s" % (st, r))
        st, r = call("GET", "/api/activities", None, session)
        saved = [a for a in ((r or {}).get("activities") if isinstance(r, dict) else r) or [] if str(a.get("id")) == "61"]
        seq = saved[0].get("startSequence") if saved else None
        check(isinstance(seq, list) and len(seq) == 5 and seq[0].get("value") == "HDMI 2"
              and seq[1].get("value") == 0.123456789123,
              "activity save: the values are stored with the steps", json.dumps(seq)[:300])
        check(isinstance(seq, list) and len(seq) == 5 and all("value" not in x for x in seq[2:]),
              "activity save: a value is stored only on a step whose command takes one (none on infrared"
              " steps, none on a button)", json.dumps(seq)[:400])

        # ---- the stored steps send their values
        m = br.mark()
        st, r = call("POST", "/api/activity", {"activity": "61"}, session)
        got = frames(br, m, 3, session=session)
        wait_idle(session, "61")
        vals = [(f.get("commandKey"), f.get("value"), f.get("origin")) for f in got]
        check(st == 200 and ("source", "HDMI 2", "activity") in vals and ("brightness", 0.123456789123, "activity") in vals,
              "an activity's steps send their fixed values (origin activity)", str(vals))

        # ---- power sequences: a Combined device's "ha" command on the select (every power step is
        # the device's own command), and the value its power step sends
        st, r = call("POST", "/api/device-save", {"name": "Values combo", "type": "Combined", "transports": ["ir", "ha"]},
                     session)
        combo = (r or {}).get("deviceId")
        st2, r2 = call("POST", "/api/command-save", {"deviceId": combo, "name": "Input", "transport": "ha",
                                                     "ha": {"device": tv, "key": "source"}}, session)
        check(combo and st2 == 200, "Combined device with an ha command on the select", "%s %s %s" % (r, st2, r2))
        dev = {"deviceId": combo, "powerOnSequence": [{"type": "Command", "command": "Input"}]}
        st, r = call("POST", "/api/device-save", dev, session)
        check(st == 200, "device-save: a power step on the select without a value is saved", "%s %s" % (st, r))
        dev["powerOnSequence"] = [{"type": "Command", "deviceId": "999", "command": "Input", "value": "HDMI <3>"}]
        st, r = call("POST", "/api/device-save", dev, session)
        check(refused(st, r, "powerOnSequence[0]"),
              "device-save: the device's own command is checked, whatever deviceId the step names", "%s %s" % (st, r))
        dev["powerOnSequence"] = [{"type": "Command", "command": "Input", "value": "HDMI 1"}]
        dev["powerOffSequence"] = [{"type": "Command", "command": "Input", "value": 9}]
        st, r = call("POST", "/api/device-save", dev, session)
        check(refused(st, r, "powerOffSequence[0]"), "device-save: a power-off step's value is checked too",
              "%s %s" % (st, r))
        dev["powerOffSequence"] = [{"type": "Command", "command": "Input", "value": "HDMI 9"}]
        st, r = call("POST", "/api/device-save", dev, session)
        check(st == 200, "device-save: a power step on an option the catalog does not offer now is saved",
              "%s %s" % (st, r))
        dev["powerOffSequence"] = [{"type": "Command", "command": "Input", "value": "HDMI 2"}]
        st, r = call("POST", "/api/device-save", dev, session)
        check(st == 200, "device-save: a power step with its value is saved", "%s %s" % (st, r))
        call("POST", "/api/poweroff", {}, session)
        wait_idle(session)
        st, r = call("POST", "/api/activity-save", act_body([], "62", [combo]), session)
        m = br.mark()
        st2, r2 = call("POST", "/api/activity", {"activity": "62"}, session)
        got = frames(br, m, 1, timeout=6.0, session=session)
        vals = [(f.get("commandKey"), f.get("value")) for f in got]
        check(st == 200 and st2 == 200 and ("source", "HDMI 1") in vals,
              "a power step sends its fixed value", "%s %s %s" % (st, st2, vals))
        m = br.mark()
        call("POST", "/api/poweroff", {}, session)
        got = frames(br, m, 1, timeout=6.0, session=session)
        vals = [(f.get("commandKey"), f.get("value")) for f in got]
        check(("source", "HDMI 2") in vals, "a power-off step sends its fixed value", str(vals))
        wait_idle(session)

        # ---- Test Live: refused before anything runs, else sent with the value
        m = br.mark()
        st, r = call("POST", "/api/activity-test-sequence",
                     {"steps": [{"type": "Command", "deviceId": light, "command": "Scene"},
                                {"type": "Command", "deviceId": tv, "command": "Source"}]}, session)
        got = frames(br, m, 1)
        check(st == 200 and [f.get("commandKey") for f in got] == ["scene"],
              "Test Live: a select step without a value runs, it sends nothing (the others go)",
              "%s %s %s" % (st, r, got))
        m = br.mark()
        st, r = call("POST", "/api/activity-test-sequence",
                     {"steps": [{"type": "Command", "deviceId": light, "command": "Scene"},
                                {"type": "Command", "deviceId": tv, "command": "Source", "value": "HDMI 9"}]}, session)
        time.sleep(0.5)
        check(refused(st, r, "steps[1]") and not br.since(m),
              "Test Live: a value the select does not take refuses the request, nothing sent",
              "%s %s %s" % (st, r, br.since(m)))
        m = br.mark()
        st, r = call("POST", "/api/activity-test-sequence",
                     {"steps": [{"type": "Command", "deviceId": tv, "command": "Source", "value": "HDMI 1"}]}, session)
        got = frames(br, m, 1)
        check(st == 200 and got and got[0].get("value") == "HDMI 1" and got[0].get("origin") == "api",
              "Test Live: the step's value is sent", "%s %s %s" % (st, r, got))

        # ---- a remote key's fixed value through the key channel (hub_rf sends it with the key)
        def key(slot, action, dev, command, value=None, button="VolumeUp", by=None):
            key.seq += 1
            d = {"seq": key.seq, "ts": int(time.monotonic() * 1000), "slot": slot, "button": button,
                 "action": action, "deviceId": dev, "command": command}
            if value is not None:
                d["value"] = value
            if by is not None:
                d["by"] = by
            k = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
            k.sendto(json.dumps(d).encode(), sock)
            k.close()
        key.seq = 0
        m = br.mark()
        key(2, "press", tv, "Source", "HDMI 2")
        key(2, "hold", tv, "Source", "HDMI 2")
        key(2, "release", tv, "Source", "HDMI 2")
        got = frames(br, m, 1)
        check(len(got) == 1 and got[0].get("value") == "HDMI 2" and got[0].get("origin") == "remote"
              and got[0].get("slot") == 2, "a remote key's value: sent once on the press, origin remote, slot 2", str(got))
        lt0 = len(T.log_text(log))
        m = br.mark()
        key(1, "tap", light, "Brightness", "high")
        time.sleep(0.5)
        delta = T.log_text(log)[lt0:]
        check(not br.since(m) and "value out of range" in delta,
              "a remote key with a value the slider does not take: nothing sent, logged", delta[-300:])
        # a key saved on an option the catalog does not offer now: its press is checked against the
        # catalog of that moment, sends nothing and is logged
        lt0 = len(T.log_text(log))
        m = br.mark()
        key(1, "press", tv, "Source", "HDMI 9", button="Input")
        key(1, "release", tv, "Source", "HDMI 9", button="Input")
        time.sleep(0.5)
        delta = T.log_text(log)[lt0:]
        check(not br.since(m) and "value out of range" in delta,
              "a remote key on an option the catalog does not offer now: nothing sent, logged", delta[-300:])
        # a binding saved without a value (decision 2a): its press sends nothing and is logged once
        lt0 = len(T.log_text(log))
        m = br.mark()
        key(1, "press", tv, "Source", None, button="Input")
        key(1, "hold", tv, "Source", None, button="Input")
        key(1, "hold", tv, "Source", None, button="Input")
        key(1, "release", tv, "Source", None, button="Input")
        time.sleep(0.8)
        delta = T.log_text(log)[lt0:]
        check(not br.since(m) and delta.count("value required") == 1,
              "a remote key on a select without a value: nothing sent, logged once", delta[-400:])
        # a slider with class step (the catalog takes it): every hold tick carries the press's value
        m = br.mark()
        key(2, "press", light, "Dim", 0.3, button="Light")
        br.wait_cmds(m, 1, 3)
        for _ in range(2):
            time.sleep(0.35)
            key(2, "hold", light, "Dim", None, button="Light")
        time.sleep(0.6)
        key(2, "release", light, "Dim", None, button="Light")
        got = frames(br, m, 3)
        dims = [f.get("value") for f in got if f.get("commandKey") == "dim"]
        check(len(dims) >= 2 and all(v == 0.3 for v in dims),
              "a held step slider: every tick carries the press's value", str(dims))

        # a held key goes on changing a light; a thermostat's target changes once for each press; a
        # button ignores the by, held or not
        for dev, command, by in ((light, "Brightness", -5), (heater, "Temperature", 1), (light, "BrightnessUp", 5)):
            m = br.mark()
            key(1, "press", dev, command, by=by, button="Light")
            br.wait_cmds(m, 1, 3)
            for _ in range(3):
                time.sleep(0.35)
                key(1, "hold", dev, command, by=by, button="Light")
            time.sleep(0.4)
            key(1, "release", dev, command, by=by, button="Light")
            steps = [f.get("by") for f in frames(br, m, 1)]
            check(set(steps) == {None if command == "BrightnessUp" else by} and (len(steps) >= 3 if dev == light else len(steps) == 1),
                  "a held key with a by on %s: %s" % (command, "it goes on" if dev == light else "once"), str(steps))
        # the same press twice within 90 ms is a remote's duplicate, not two steps
        m = br.mark()
        key(1, "tap", light, "Brightness", by=5, button="Light")
        key(1, "tap", light, "Brightness", by=5, button="Light")
        got = frames(br, m, 2, timeout=0.8)
        check(len(got) == 1, "a doubled press of a by counts once", str(got))
        # "+" and then "-" of the same slider are two keys, however quick
        m = br.mark()
        key(1, "tap", light, "Brightness", by=5, button="Light")
        key(1, "tap", light, "Brightness", by=-5, button="Red")
        got = [f.get("by") for f in frames(br, m, 2, timeout=2)]
        check(got == [5, -5], "a quick other by is another press", str(got))
        # "+" and "-" held together: each hold and release is its own key's
        m = br.mark()
        key(1, "press", light, "Brightness", by=5, button="Light")
        key(1, "press", light, "Brightness", by=-5, button="Red")
        frames(br, m, 2)
        m = br.mark()
        for _ in range(3):
            time.sleep(0.35)
            key(1, "hold", light, "Brightness", by=-5, button="Red")
        got = [f.get("by") for f in frames(br, m, 3)]
        check(len(got) >= 2 and set(got) == {-5}, "+ and - held together: a hold of - goes on with -", str(got))
        key(1, "release", light, "Brightness", by=-5, button="Red")
        m = br.mark()
        for _ in range(3):
            time.sleep(0.35)
            key(1, "hold", light, "Brightness", by=5, button="Light")
        got = [f.get("by") for f in frames(br, m, 3)]
        check(len(got) >= 2 and set(got) == {5}, "+ and - held together: the release of - leaves + held", str(got))
        key(1, "release", light, "Brightness", by=5, button="Light")

        # the device_command event names the by, and a by never waits behind a running job
        ws = T.WsCaller(admin_tok)
        ws.ask({"action": "send_command", "deviceId": light, "command": "Brightness", "by": -5})
        evs = [e for e in ws.events + ws.collect(0.7) if e.get("type") == "device_command"]
        check([(e.get("command"), e.get("by"), "value" in e) for e in evs] == [("Brightness", -5, False)],
              "device_command: the by of the command, no value", str(evs))
        m = br.mark()
        job, _ = ws.ask({"action": "send_command", "deviceId": light, "command": ["1", "2"], "delay_secs": 2})
        br.wait_cmds(m, 1)
        ack, _ = ws.ask({"action": "send_command", "deviceId": light, "command": "Brightness", "by": 5})
        got = [(f.get("commandKey"), f.get("by")) for f in br.wait_cmds(m, 3, 4)]
        check(job and job.get("ok") is True and ack and ack.get("ok") is True and ack.get("state") != "queued"
              and got == [("one", None), ("brightness", 5), ("two", None)],
              "a by while a job runs is sent at once", "%s %s %s" % (job, ack, got))
        wait_idle(session)
        ws.close()

        # a Combined device's command that points at the slider
        st, r = call("POST", "/api/command-save", {"deviceId": combo, "name": "Warmer", "transport": "ha",
                                                   "ha": {"device": heater, "key": "temperature"}}, session)
        m = br.mark()
        key(1, "tap", combo, "Warmer", by=0.5, button="Red")
        got = frames(br, m, 1)
        check(st == 200 and len(got) == 1 and got[0].get("by") == 0.5 and got[0].get("commandKey") == "temperature",
              "a Combined device's command changes the slider it points at", "%s %s %s" % (st, r, got))

        # ---- a remote's binding value on a command that takes none (decision 5): hub_rf's and
        # hub_btstack's HTTP posts send the key as without it, as the key channel does
        for origin in ("remote", "bt_remote"):
            st, r = call("POST", "/api/ir-send", {"deviceId": "1", "command": "VolumeUp", "value": "HDMI 2",
                                                 "origin": origin, "slot": 1, "action": "press"},
                         session, host="127.0.0.1")
            call("POST", "/api/ir-send", {"deviceId": "1", "command": "VolumeUp", "origin": origin, "slot": 1,
                                         "action": "release"}, session, host="127.0.0.1")
            check(st == 200, "a %s post of an infrared key with a text value: sent (%s)" % (origin, r), "%s %s" % (st, r))
            time.sleep(0.15)
        # an API client's text value on a command that takes none is still refused (5.1)
        st, r = call("POST", "/api/ir-send", {"deviceId": "1", "command": "VolumeUp", "value": "HDMI 2"}, session)
        check(st == 400, "an API client's text value on an infrared command: 400 (5.1)", "%s %s" % (st, r))
        # a remote's integer value on a plugin command (decision 5): ignored, the plugin gets no
        # value; an API client's integer value still reaches the plugin (5.1)
        st, r = call("POST", "/api/device-save", {
            "name": "Values plugin", "type": "Combined", "transports": ["plugin"], "plugin": "samsung-tv",
            "plugins": {"samsung-tv": {"host": "10.0.0.91"}},
            "commands": [{"name": "VolumeUp", "transport": "plugin", "plugin": "samsung-tv",
                          "keyCode": "PLUGIN:samsung-tv:KEY_VOLUP"}]}, session)
        pdev = str((r or {}).get("deviceId") or (r or {}).get("id") or "") if isinstance(r, dict) else ""
        check(st == 200 and pdev, "plugin device saved", "%s %s" % (st, r))
        mark = os.path.getsize(log)
        for origin in ("remote", "bt_remote"):
            call("POST", "/api/ir-send", {"deviceId": pdev, "command": "VolumeUp", "value": 7, "origin": origin,
                                         "slot": 1, "action": "press"}, session, host="127.0.0.1")
            call("POST", "/api/ir-send", {"deviceId": pdev, "command": "VolumeUp", "origin": origin, "slot": 1,
                                         "action": "release"}, session, host="127.0.0.1")
            time.sleep(0.15)
        call("POST", "/api/ir-send", {"deviceId": pdev, "command": "VolumeUp", "value": 7}, session)
        time.sleep(0.5)
        with open(log, errors="replace") as fh:
            fh.seek(mark)
            plines = [ln for ln in fh.read().splitlines() if "Plugin command simulated" in ln and "KEY_VOLUP" in ln]
        presses = [ln for ln in plines if "action=press" in ln or "action=tap" in ln]
        check(len(presses) == 3 and all("val=7" not in ln for ln in presses[:2]) and "val=7" in presses[2],
              "a remote's integer value on a plugin command is ignored; an API client's reaches the plugin",
              str(plines))

        # ---- 12.1, decided: an activity sends its Home Assistant steps whoever started it, as a
        # normal user action: port 8088 (runactivity) and MQTT activity/set without a broker login
        st, r = call("POST", "/api/activity-save",
                     act_body([{"type": "Command", "deviceId": light, "command": "Scene"}], "63"), session)
        check(st == 200, "activity 63 saved", "%s %s" % (st, r))
        time.sleep(1.2)
        m = br.mark()
        rep = T.legacy_cmd("harmony.activityengine?runactivity", {"activityId": "63", "timestamp": 0})
        got = frames(br, m, 2, session=session)
        check(rep is not None and any(f.get("commandKey") == "scene" and f.get("origin") == "activity" for f in got),
              "an activity started from port 8088 sends its Home Assistant steps (origin activity)",
              "%s %s" % (rep, got))
        call("POST", "/api/poweroff", {}, session)
        wait_idle(session)
        time.sleep(1.2)
        mc = MockClient("127.0.0.1", broker.port, "values-mqtt")
        m = br.mark()
        mc.publish(BASE + "/activity/set", "63", qos=1)
        got = frames(br, m, 2, session=session)
        check(any(f.get("commandKey") == "scene" and f.get("origin") == "activity" for f in got),
              "an activity started over MQTT without a broker login sends its Home Assistant steps", str(got))
        call("POST", "/api/poweroff", {}, session)
        wait_idle(session)

        # ---- the MQTT alias topic <base>/command/<device>/<command>: its payload is the value of
        # a slider (a number) or a select (an option's text, quoted or not); with a broker login
        st, r = call("POST", "/api/mqtt-save", dict(mqtt_cfg, username="hub", password="pw"), session)
        check(st == 200, "MQTT login saved", "%s %s" % (st, r))
        time.sleep(1.5)
        mc.close()
        mc = MockClient("127.0.0.1", broker.port, "values-mqtt2")
        time.sleep(0.3)

        def alias(dev, command, payload, n=1):
            m = br.mark()
            mc.publish("%s/command/%s/%s" % (BASE, dev, command), payload, qos=1)
            got = frames(br, m, n)
            time.sleep(0.15)  # past the 90 ms duplicate filter before the next one
            return got

        got = alias(light, "Brightness", "0.4")
        check(len(got) == 1 and got[0].get("value") == 0.4 and got[0].get("origin") == "mqtt",
              "MQTT alias: a slider takes the payload as its number", str(got))
        got = alias(tv, "Source", "HDMI 2")
        check(len(got) == 1 and got[0].get("value") == "HDMI 2", "MQTT alias: a select takes the payload as its option", str(got))
        got = alias(tv, "Source", '"HDMI 1"')
        check(len(got) == 1 and got[0].get("value") == "HDMI 1", "MQTT alias: a quoted option is taken as its text", str(got))
        got = alias(tv, "Source", "1080")
        check(len(got) == 1 and got[0].get("value") == "1080",
              "MQTT alias: an option that looks like a number is sent as the option's text", str(got))
        got = alias(light, "Scene", "PRESS")
        check(len(got) == 1 and "value" not in got[0] and got[0].get("commandKey") == "scene",
              "MQTT alias: a text payload to a command that takes no value is no value, still sent", str(got))
        lt0 = len(T.log_text(log))
        m = br.mark()
        mc.publish("%s/command/%s/%s" % (BASE, light, "Brightness"), "high", qos=1)
        time.sleep(0.8)
        delta = T.log_text(log)[lt0:]
        check(not br.since(m) and "value out of range" in delta,
              "MQTT alias: a text payload to a slider is out of range, nothing sent, logged", delta[-300:])
        lt0 = len(T.log_text(log))
        m = br.mark()
        mc.publish("%s/command/%s/%s" % (BASE, tv, "Source"), "HDMI 9", qos=1)
        time.sleep(0.8)
        delta = T.log_text(log)[lt0:]
        check(not br.since(m) and "value out of range" in delta,
              "MQTT alias: an option the select has not, nothing sent, logged", delta[-300:])
        for dev, command, payload in ((light, "Brightness", "0.4abc"), (tv, "Source", '"HDMI 1"x')):
            lt0 = len(T.log_text(log))
            m = br.mark()
            mc.publish("%s/command/%s/%s" % (BASE, dev, command), payload, qos=1)
            time.sleep(0.8)
            delta = T.log_text(log)[lt0:]
            check(not br.since(m) and "value out of range" in delta,
                  "MQTT alias: a payload with trailing text (%s) is not taken in part" % payload,
                  "%s %s" % (br.since(m), delta[-300:]))
        got = alias(light, "Brightness", "1")
        check(len(got) == 1 and got[0].get("value") == 1 and isinstance(got[0].get("value"), (int, float)),
              "MQTT alias: a slider payload 1 is the number 1", str(got))
        mc.close()

        br.stop()

    broker.close()
    if not os.environ.get("HA_VALUES_KEEP"):
        shutil.rmtree(tmp, ignore_errors=True)
    print("[%s] ha values: %d failed" % ("PASS" if not failed else "FAIL", failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
