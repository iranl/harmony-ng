#!/usr/bin/env python3
"""
The Home Assistant bridge against hub_daemon_test (docs/API.md 12.1, 12.2, 12.3 and 12.6), with
this test as the integration: a fake bridge on port 8089's WebSocket that sends ha_catalog as
Harmony-NG/ha-harmony-ng does (its tests/bridge_hub.py is the matching fake Hub).

Covers: who may be the bridge (403 without a token, from loopback, with a user token, with
authentication off), the accepted catalog and its ack, the devices it stores after the real ones,
an unchanged catalog, the 5 s rule (429), another instance (409), name clashes (400), large frames
only for the admin-token connection, the 10 s ping, the rules for the other writers (device-save,
command-save, device-delete, a new device's id), leaving the export and the removal by the save
that drops the last reference (an activity, a key map; a device's own map page and a key layer
do not count), a retired id asked for by device-save, GET /api/ha-bridge, the ha_bridge event and
snapshot field, the ha_bridge capability (GET /api/status, the snapshot), and forget. Review of #423: the exact frame limits (4095/4096 for a user token,
65535/65536 for an admin token, past 4095 only ha_catalog and device_state), no remote sync from a catalog, the
send answers that name Home Assistant, the real write gate probed with command-save during
catalogs, and on a second Hub the plain devices a downgrade leaves (counted nowhere, retyped,
deleted with their id retired, still clashing) and an import on a Hub without Home Assistant
devices, whose first catalog gives the entries their old ids. One catalog at a time (409 "applying"), the gate for the other writers
and the store's lock left free while a catalog is written are timing cases: tests/test_ha_bridge.c
covers them.
"""

import json
import os
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import SAMPLE_CONFIG, HubHarness, WsClient, WsHandshakeError, _http  # noqa: E402

PORT = 8961
HOST = "127.0.0.2"  # not trusted as loopback
USERS = {
    "auth_enabled": True,
    "users": [
        {"username": "admin", "password": "secret123", "role": "admin"},
        {"username": "guest", "password": "guestpass", "role": "user"},
    ],
}
INST_A = "8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f"
INST_B = "0123456789abcdef0123456789abcdef"
RF_CAP_HA_DEVICES = 0x040000  # rf_proto.h: the remote takes Home Assistant devices
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def call(method, path, body=None, tok=None, host=HOST):
    hdrs = {"Content-Type": "application/json"}
    if tok:
        hdrs["Authorization"] = "Bearer %s" % tok
    data = json.dumps(body).encode("utf-8") if body is not None else None
    return _http(host, PORT, method, path, data, hdrs, 5.0)


def login(user, password):
    st, r = call("POST", "/api/auth/token", {"username": user, "password": password})
    tok = r.get("access_token") if isinstance(r, dict) else None
    check(st == 200 and tok, "login %s" % user, "%s %s" % (st, r))
    return tok


def make_pat(session, name, role):
    st, r = call("POST", "/api/auth/tokens", {"name": name, "role": role}, session)
    ok = st in (200, 201) and isinstance(r, dict) and r.get("token")
    check(ok, "%s token created" % role, "%s %s" % (st, r))
    return r.get("token") if ok else None


class Bridge:
    """The integration's side of 12.1: one WebSocket, catalogs answered by an ack."""

    def __init__(self, tok=None, host=HOST):
        path = "/ws?token=%s" % tok if tok else "/ws"
        self.ws = WsClient(host, PORT, path, timeout=5.0)
        self.snapshot = None
        self.events = []
        self.pings = 0
        self.msg_id = 0
        first = self.ws.recv_json(3.0)
        if isinstance(first, dict) and first.get("type") == "snapshot":
            self.snapshot = first

    def read(self, timeout):
        """Next JSON frame (counts pings, keeps ha_bridge events), None on timeout, "closed"."""
        deadline = time.time() + timeout
        while True:
            remaining = deadline - time.time()
            if remaining <= 0:
                return None
            try:
                fr = self.ws.recv_frame(remaining)
            except (ConnectionError, OSError):
                return "closed"
            if fr is None:
                return None
            op, data = fr
            if op == 0x9:
                self.pings += 1
                self.ws.send_frame(0xA, data)
                continue
            if op == 0x8:
                return "closed"
            if op != 0x1:
                continue
            msg = json.loads(data.decode("utf-8", "replace"))
            if msg.get("type") == "ha_bridge":
                self.events.append(msg)
            return msg

    def catalog(self, cat, timeout=10.0):
        self.msg_id += 1
        mid = self.msg_id
        body = dict(cat, action="ha_catalog", msgId=mid)
        try:
            self.ws.send_json(body)
        except OSError:
            return "closed"
        deadline = time.time() + timeout
        while time.time() < deadline:
            msg = self.read(deadline - time.time())
            if msg is None or msg == "closed":
                return msg
            if msg.get("type") == "ack" and msg.get("msgId") == mid:
                return msg
        return None

    def wait(self, seconds):
        """Reads (and answers pings) for that long."""
        deadline = time.time() + seconds
        while time.time() < deadline:
            if self.read(deadline - time.time()) == "closed":
                return "closed"
        return None

    def close(self):
        self.ws.close()


def entry(key, name, commands, group="light", area=None, state=False):
    return {"key": key, "name": name, "group": group, "area": area, "state": state, "commands": commands}


def cmd(key, name, kind="button", cls="action", **extra):
    c = {"key": key, "name": name, "label": name, "kind": kind, "class": cls}
    c.update(extra)
    return c


LIGHTS = entry("3f2a9c41d0b84e6f8a1b2c3d4e5f6071", "Living lights",
               [cmd("toggle", "PowerToggle", "switch", "power_toggle"), cmd("on", "PowerOn", cls="power_on"),
                cmd("brightness", "Brightness", "slider", stateField="level"),
                cmd("color_temp", "ColorTemperature", "slider", stateField="color_temp", range=[2000, 6535]),
                cmd("target", "Target", "slider", stateField="level", range=[15, 32], step=0.5, unit="\u00b0C")],
               area="Living room", state=True)
SCENES = entry("area:living_room:run", "Scenes Living room",
               [cmd("9c1e0d7a5b3f4e2a8d6c4b2a0f9e8d7c", "Movie"), cmd("0b8d6c4a2e0f4d1c9b7a5e3c1a9f7d5b", "Dinner")],
               group="scene", area="Living room")


def catalog(devices, instance=INST_A, name="Home"):
    return {"instance": instance, "name": name, "devices": devices}


def devices_file(hub):
    with open(os.path.join(hub.data_dir, "config", "devices.json")) as f:
        return json.load(f)["devices"]


def ha_devices(hub):
    """The Home Assistant devices: type HomeAssistant with ha.key (12.3)"""
    return [d for d in devices_file(hub) if d.get("type") == "HomeAssistant" and (d.get("ha") or {}).get("key")]


def sync_flag(hub):
    return os.path.join(hub.data_dir, "rf_sync_pending.flag")


def write_sync_notice(hub, details):
    with open(os.path.join(hub.data_dir, "rf_sync_pending_details.json"), "w") as f:
        f.write(details)
    with open(sync_flag(hub), "w") as f:
        f.write("1\n")


def write_remote_caps(hub, slot, caps):
    """The version file hub_rf keeps of a paired remote, with these capabilities"""
    with open(os.path.join(hub.data_dir, "remote_slot%d_version.json" % slot), "w") as f:
        json.dump({"slot": slot, "version": "4.0.1", "config_version": 7, "caps": caps, "timestamp": 1}, f)


def sync_details(hub):
    try:
        with open(os.path.join(hub.data_dir, "rf_sync_pending_details.json")) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def frame_of(obj, size):
    """obj as a JSON text of exactly size bytes (padded in "pad")"""
    base = json.dumps(dict(obj, pad=""), separators=(",", ":")).encode("utf-8")
    data = json.dumps(dict(obj, pad="x" * (size - len(base))), separators=(",", ":")).encode("utf-8")
    assert len(data) == size, (len(data), size)
    return data


def send_sized(b, obj, size, timeout=3.0):
    """Sends obj as one text frame of size bytes; the first answer that is not an event, "closed",
    or None when nothing came"""
    try:
        b.ws.send_frame(0x1, frame_of(obj, size))
    except OSError:
        return "closed"
    deadline = time.time() + timeout
    while time.time() < deadline:
        msg = b.read(deadline - time.time())
        if msg is None or msg == "closed":
            return msg
        if isinstance(msg, dict) and msg.get("type") not in ("ha_bridge", "snapshot") and "seq" not in msg:
            return msg
    return None


def send_raw(b, data, timeout=3.0, op=0x1):
    """Sends data (bytes) as one frame (text unless op says otherwise); the first answer that is not
    an event, "closed", or None when nothing came"""
    try:
        b.ws.send_frame(op, data)
    except OSError:
        return "closed"
    deadline = time.time() + timeout
    while time.time() < deadline:
        msg = b.read(deadline - time.time())
        if msg is None or msg == "closed":
            return msg
        if isinstance(msg, dict) and msg.get("type") not in ("ha_bridge", "snapshot") and "seq" not in msg:
            return msg
    return None


def state_file(hub):
    """ha_bridge.json, or {} while there is none (a check then FAILs instead of raising)"""
    try:
        with open(os.path.join(hub.data_dir, "config", "ha_bridge.json")) as f:
            return json.load(f)
    except FileNotFoundError:
        return {}


def downgrade_and_restore(backup_ha):
    """A Hub after a downgrade and upgrade (12.3 "Downgrade": type kept, source, ha and the command
    fields dropped by main): such devices are plain. Then a restore on a Hub without Home Assistant
    devices or instance (12.3 "Import on a Hub without them") and the first catalog."""
    print("[-] Home Assistant bridge: plain devices left by a downgrade, import on a Hub without them")
    with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
        sample = json.load(f)
    plain_ha = [{"id": "30", "name": "Old lights", "type": "HomeAssistant", "powerOnDelay": 0,
                 "commands": [{"id": "c_0001", "name": "PowerToggle"}]},
                {"id": "31", "name": "Old scenes", "type": "HomeAssistant",
                 "commands": [{"id": "c_0002", "name": "Movie"}]}]
    devices = {"devices": list(sample["devices"]) + plain_ha}
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS, "devices.json": devices}) as hub:
        session = login("admin", "secret123")
        admin_tok = make_pat(session, "ha-bridge", "admin")
        st, r = call("GET", "/api/ha-bridge", tok=session)
        check(st == 200 and r.get("devices") == 0, "plain devices of type HomeAssistant are not counted", str(r))
        # 3.x applies: retyped, deleted (its id retired)
        st, r = call("POST", "/api/device-save", {"deviceId": "31", "name": "Old scenes", "type": "IR"}, session)
        d31 = next((d for d in devices_file(hub) if d["id"] == "31"), {})
        check(st == 200 and d31.get("type") == "IR", "a plain device of that type may be retyped", "%s %s %s" % (st, r, d31))
        st, r = call("POST", "/api/device-save", {"deviceId": "30", "name": "Old lights", "type": "HomeAssistant"}, session)
        check(st == 200, "... and saved keeping its type", "%s %s" % (st, r))
        # a catalog naming an entry like it: the clash names it
        b = Bridge(admin_tok)
        r = b.catalog(catalog([dict(LIGHTS, name="old lights")]))
        check(isinstance(r, dict) and r.get("code") == 400 and [c.get("device") for c in r.get("clashes", [])] == ["30"],
              "its name still clashes with a catalog entry", str(r))
        st, r = call("POST", "/api/device-delete", {"deviceId": "30"}, session)
        check(st == 200 and "30" not in [d["id"] for d in devices_file(hub)], "a plain device of that type may be deleted", "%s %s" % (st, r))
        check("30" in state_file(hub).get("haRetiredIds", []), "deleting it retires its id", str(state_file(hub)))
        st, r = call("POST", "/api/device-save", {"deviceId": "30", "name": "Reuse", "type": "IR"}, session)
        check(st == 400, "the retired id is not given again", "%s %s" % (st, r))

        # the restore: the file's Home Assistant devices with ha.key are taken, with their ids
        others = [d for d in devices_file(hub) if d.get("type") != "HomeAssistant"]
        taken_ids = [d["id"] for d in backup_ha]
        file_devs = others + backup_ha + [{"id": "62", "name": "No key", "type": "HomeAssistant", "commands": []}]
        st, r = call("POST", "/import", {"target": "devices", "payload": {"devices": file_devs}}, session)
        has = ha_devices(hub)
        ids_now = [d["id"] for d in devices_file(hub)]
        check(st == 200 and [d["id"] for d in has] == taken_ids and ids_now[-len(taken_ids):] == taken_ids
              and "62" not in ids_now, "import on a Hub without them: taken with their ids, stored last", "%s %s %s" % (st, r, ids_now))
        check(len(has) == len(taken_ids) and all(d.get("ha", {}).get("exported") is False and all(c.get("ha", {}).get("exported") is False
                                                                   for c in d.get("commands", [])) for d in has),
              "taken out of the export: every device and command exported false", json.dumps(has)[:300])
        check(state_file(hub).get("haNextId", 0) > max(int(i) for i in taken_ids), "haNextId raised above their ids", str(state_file(hub)))
        st, r = call("GET", "/api/ha-bridge", tok=session)
        check(r.get("devices") == len(taken_ids) and r.get("notExported") == len(taken_ids), "status counts them", str(r))
        st, r = call("POST", "/api/ir-send", {"deviceId": taken_ids[0], "command": "PowerOn"}, session)
        check(st == 409 and (r or {}).get("error") == "not exported by Home Assistant",
              "their commands: 409 not exported until a catalog", "%s %s" % (st, r))
        # nothing names them yet: a save before the first catalog does not remove them
        check(state_file(hub).get("haImportPending") is True, "the wait for the first catalog is stored", str(state_file(hub)))
        st, r = call("POST", "/api/device-save", {"name": "Spare", "type": "IR"}, session)
        check(st == 200 and [d["id"] for d in ha_devices(hub)] == taken_ids,
              "a save before the first catalog keeps them", "%s %s %s" % (st, r, [d["id"] for d in ha_devices(hub)]))
        # the first catalog finds them by key: the same ids
        r = b.catalog(catalog([LIGHTS, SCENES]))
        got = {d["key"]: d["deviceId"] for d in (r.get("devices") or [])} if isinstance(r, dict) else {}
        want = {d["ha"]["key"]: d["id"] for d in backup_ha}
        check(isinstance(r, dict) and r.get("ok") is True and got == want, "the first catalog gives the entries their old ids",
              "%s vs %s" % (str(r)[:200], want))
        check(len(ha_devices(hub)) == len(taken_ids) and all(d.get("ha", {}).get("exported") is not False for d in ha_devices(hub)),
              "exported again", json.dumps(ha_devices(hub))[:300])
        check("haImportPending" not in state_file(hub), "the first catalog ends the wait", str(state_file(hub)))
        b.close()


def import_odd_ids():
    """Second review of #423: an import that takes Home Assistant devices whose ids are not numbers
    keeps them (haImportPending), drops their commands without ha.key, and both the import and a
    device-delete send the ha_bridge event (12.6)."""
    print("[-] Home Assistant bridge: import of devices with ids that are not numbers, events")
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS}) as hub:
        session = login("admin", "secret123")
        user_tok = make_pat(session, "watch", "user")
        watcher = Bridge(user_tok)
        others = [d for d in devices_file(hub) if d.get("type") != "HomeAssistant"]
        # third review of #423: a taken device whose commands repeat an ha.key is refused, by name
        before = devices_file(hub)
        twice = [{"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"},
                  "commands": [{"id": "c_1", "name": "PowerOn", "label": "On", "kind": "button", "ha": {"key": "on"}},
                               {"id": "c_2", "name": "Light On", "label": "Light On", "kind": "button", "ha": {"key": "on"}}]}]
        st, r = call("POST", "/import", {"target": "devices", "payload": {"devices": others + twice}}, session)
        err = (r or {}).get("error", "") if isinstance(r, dict) else ""
        check(st == 400 and "21" in err and "on" in err, "import: a device with one ha.key on two commands is refused",
              "%s %s" % (st, r))
        check(devices_file(hub) == before and state_file(hub).get("haImportPending") is None,
              "... and nothing changes", str(state_file(hub)))
        # fourth review of #423: command names equal without case and invalid name text are refused
        dup_name = [{"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"},
                     "commands": [{"id": "c_1", "name": "Power", "label": "Power", "kind": "button", "ha": {"key": "on"}},
                                  {"id": "c_2", "name": "power", "label": "Power 2", "kind": "button", "ha": {"key": "off"}}]}]
        st, r = call("POST", "/import", {"target": "devices", "payload": {"devices": others + dup_name}}, session)
        err = (r or {}).get("error", "") if isinstance(r, dict) else ""
        check(st == 400 and "21" in err and "power" in err.lower(),
              "import: a device with two commands sharing a name (case-insensitive) is refused", "%s %s" % (st, r))
        check(devices_file(hub) == before and state_file(hub).get("haImportPending") is None,
              "... and nothing changes (duplicate command name)", str(state_file(hub)))
        bad_text = [{"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"},
                     "commands": [{"id": "c_1", "name": "<b>On</b>", "label": "On", "kind": "button", "ha": {"key": "on"}}]}]
        st, r = call("POST", "/import", {"target": "devices", "payload": {"devices": others + bad_text}}, session)
        err = (r or {}).get("error", "") if isinstance(r, dict) else ""
        check(st == 400 and "21" in err, "import: a taken command with markup in its name is refused",
              "%s %s" % (st, r))
        check(devices_file(hub) == before and state_file(hub).get("haImportPending") is None,
              "... and nothing changes (invalid command name)", str(state_file(hub)))
        # fifth & sixth review of #423: sanitize_devices_json_for_import() keeps missing/non-string
        # names for import_take() to refuse; required/invalid catalog fields and bad power sequences
        # on taken devices/commands are refused with 400
        for label, bad_dev in (
            ("taken device without name",
             {"id": "21", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"}, "commands": []}),
            ("taken keyed command without name",
             {"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"},
              "commands": [{"id": "c_1", "label": "On", "kind": "button", "ha": {"key": "on"}}]}),
            ("taken keyed command with numeric name",
             {"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"},
              "commands": [{"id": "c_1", "name": 5, "label": "On", "kind": "button", "ha": {"key": "on"}}]}),
            ("taken device without group",
             {"id": "21", "name": "Twice", "type": "HomeAssistant", "ha": {"key": "ka"}, "commands": []}),
            ("taken device with markup in area",
             {"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "area": "<b>Living</b>",
              "ha": {"key": "ka"}, "commands": []}),
            ("taken command without label",
             {"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"},
              "commands": [{"id": "c_1", "name": "On", "kind": "button", "ha": {"key": "on"}}]}),
            ("taken command without kind",
             {"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"},
              "commands": [{"id": "c_1", "name": "On", "label": "On", "ha": {"key": "on"}}]}),
            ("taken command with invalid kind",
             {"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"},
              "commands": [{"id": "c_1", "name": "On", "label": "On", "kind": "zzz", "ha": {"key": "on"}}]}),
            ("taken command with non-ha transport",
             {"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"},
              "commands": [{"id": "c_1", "name": "On", "label": "On", "kind": "button", "transport": "ir", "ha": {"key": "on"}}]}),
            ("taken device with powerOnSequence naming another device",
             {"id": "21", "name": "Twice", "type": "HomeAssistant", "group": "light", "ha": {"key": "ka"},
              "powerOnSequence": [{"type": "Command", "deviceId": "1", "command": "On"}],
              "commands": [{"id": "c_1", "name": "On", "label": "On", "kind": "button", "ha": {"key": "on"}}]}),
        ):
            st, r = call("POST", "/import", {"target": "devices", "payload": {"devices": others + [bad_dev]}}, session)
            err = (r or {}).get("error", "") if isinstance(r, dict) else ""
            check(st == 400 and "21" in err and devices_file(hub) == before
                  and state_file(hub).get("haImportPending") is None,
                  "import: %s is refused and nothing changes" % label, "%s %s" % (st, r))
        odd = [{"id": "ha_a", "name": "Odd A", "type": "HomeAssistant", "group": "light", "ha": {"key": "odd_a"},
                "commands": [{"id": "c_1", "name": "On", "label": "On", "kind": "button", "ha": {"key": "on"}},
                             {"id": "c_2", "name": "Loose"}]},
               {"id": "ha_b", "name": "Odd B", "type": "HomeAssistant", "group": "light", "ha": {"key": "odd_b"}, "commands": []}]
        st, r = call("POST", "/import", {"target": "devices", "payload": {"devices": others + odd}}, session)
        ids = [d["id"] for d in ha_devices(hub)]
        check(st == 200 and ids == ["ha_a", "ha_b"], "import: devices with ids that are not numbers are taken",
              "%s %s %s" % (st, r, ids))
        check(state_file(hub).get("haImportPending") is True and state_file(hub).get("haRetiredIds", []) == [],
              "... the wait is stored and nothing is retired", str(state_file(hub)))
        a = next((d for d in ha_devices(hub) if d["id"] == "ha_a"), {})
        check([c["name"] for c in a.get("commands", [])] == ["On"], "a taken command without ha.key is dropped",
              json.dumps(a)[:300])
        watcher.wait(1.0)
        check(len(watcher.events) >= 1, "ha_bridge event after the import", str(watcher.events))
        st, r = call("POST", "/api/device-save", {"name": "Spare", "type": "IR"}, session)
        check(st == 200 and [d["id"] for d in ha_devices(hub)] == ["ha_a", "ha_b"], "a later save keeps them",
              "%s %s" % (st, [d["id"] for d in ha_devices(hub)]))
        n = len(watcher.events)
        st, r = call("POST", "/api/device-delete", {"deviceId": "ha_b"}, session)
        watcher.wait(1.0)
        check(st == 200 and [d["id"] for d in ha_devices(hub)] == ["ha_a"], "device-delete of a taken device", "%s %s" % (st, r))
        check(len(watcher.events) > n and watcher.events[-1].get("devices") == 1, "ha_bridge event after the device-delete",
              str(watcher.events[n:]))
        watcher.close()


def loader_repairs_nameless_ha():
    """Sixth review of #423 (finding 2): on load, sanitize_ha_device() still repairs a damaged
    devices.json (device without string name gets its id, nameless keyed command is dropped) so a
    subsequent catalog restores the command with its catalog name."""
    print("[-] Home Assistant bridge: loader repairs damaged devices.json (nameless HA device/command)")
    damaged = {"devices": [
        {"id": "21", "type": "HomeAssistant", "source": "ha", "group": "light", "area": None,
         "ha": {"key": LIGHTS["key"], "exported": True},
         "commands": [
             {"id": "c_1", "label": "On", "transport": "ha", "kind": "button", "ha": {"key": "on", "exported": True}},
             {"id": "c_2", "name": "Off", "label": "Off", "transport": "ha", "kind": "button",
              "ha": {"key": "off", "exported": True}},
         ]},
        {"id": "22", "name": 5, "type": "HomeAssistant", "source": "ha", "group": "scene", "area": None,
         "ha": {"key": SCENES["key"], "exported": True},
         "commands": [
             {"id": "c_3", "name": 5, "label": "Movie", "transport": "ha", "kind": "button",
              "ha": {"key": SCENES["commands"][0]["key"], "exported": True}},
         ]},
    ]}
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS, "devices.json": damaged}) as hub:
        session = login("admin", "secret123")
        admin_tok = make_pat(session, "ha-bridge", "admin")
        st, r = call("GET", "/api/devices", tok=session)
        devs = {d["id"]: d for d in (r or {}).get("devices", [])}
        d21, d22 = devs.get("21", {}), devs.get("22", {})
        check(st == 200 and d21.get("name") == "21" and [c.get("name") for c in d21.get("commands", [])] == ["Off"],
              "loader gives nameless HA device its id and drops nameless keyed command", str(d21)[:240])
        check(d22.get("name") == "22" and d22.get("commands") == [],
              "loader repairs numeric HA device name to id and drops numeric-name command", str(d22)[:240])
        b = Bridge(admin_tok)
        r = b.catalog(catalog([LIGHTS, SCENES]))
        check(isinstance(r, dict) and r.get("ok") is True, "catalog restores repaired devices and commands", str(r)[:200])
        st, r = call("GET", "/api/devices", tok=session)
        devs = {d["id"]: d for d in (r or {}).get("devices", [])}
        d21_cmds = {c.get("ha", {}).get("key"): c.get("name") for c in devs.get("21", {}).get("commands", [])}
        d22_cmds = {c.get("ha", {}).get("key"): c.get("name") for c in devs.get("22", {}).get("commands", [])}
        check(d21_cmds.get("on") == "PowerOn" and d22_cmds.get(SCENES["commands"][0]["key"]) == "Movie",
              "restored commands get their catalog names", "%s %s" % (d21_cmds, d22_cmds))
        b.close()


def device_state_ids(session, wait_for=None, expect_present=True, timeout=2.0):
    """GET /api/device-state device ids, polling briefly when waiting for device_state_tick."""
    deadline = time.time() + (timeout if wait_for is not None else 0.0)
    ids = set()
    while True:
        st, r = call("GET", "/api/device-state", tok=session)
        ids = {d.get("device") for d in ((r or {}).get("devices") or [])} if st == 200 and isinstance(r, dict) else set()
        if wait_for is None or ((wait_for in ids) == expect_present) or time.time() >= deadline:
            return ids
        time.sleep(0.1)


def power_seq_roundtrip_and_rf_copy():
    """Seventh & eighth review of #423:
    1) A Hub's own backup of an HA device whose powerOnSequence has a delay and a step without
       deviceId (both stored with deviceId "0") saves, re-saves, and restores on a fresh Hub.
    2) A command referenced by that stored "deviceId": "0" power sequence stays with exported false
       when a catalog stops listing it.
    3) Catalog state: true/false feeds GET /api/device-state (config_store g_devices_listener).
    4) /api/rf-mapping-copy early refusals (400), write failures (500), and success (200) leave
       the config store write lock free, and overwriting the last reference to an unexported HA
       device prunes it."""
    print("[-] Home Assistant bridge: power sequence deviceId \"0\" round trip, keep rule, device-state feed, rf-mapping-copy")
    exported_devs = None
    lamp_copy = entry("lamp_copy_prune", "Copy Lamp", [cmd("on", "On")])
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS}) as hub:
        session = login("admin", "secret123")
        admin_tok = make_pat(session, "ha-bridge", "admin")
        b = Bridge(admin_tok)
        r = b.catalog(catalog([LIGHTS, lamp_copy]))
        devs_ack = {d["key"]: d["deviceId"] for d in (r.get("devices") or [])} if isinstance(r, dict) else {}
        lid = devs_ack.get(LIGHTS["key"])
        cid = devs_ack.get(lamp_copy["key"])
        check(isinstance(r, dict) and r.get("ok") is True and lid and cid, "roundtrip: catalog applied", str(r)[:200])
        # eighth review (Y07/Y07a): catalog with state: true puts lid in GET /api/device-state
        ds_ids = device_state_ids(session, wait_for=lid, expect_present=True)
        check(lid in ds_ids, "device-state feed: catalog with state: true lists HA device", str(ds_ids))
        # save a powerOnSequence with delays ("0", own id, and another device's id) and an own command without deviceId
        seq = [{"type": "Delay", "command": "", "deviceId": "0", "delay": 500},
               {"type": "Delay", "deviceId": lid, "delay": 200},
               {"type": "Delay", "deviceId": cid, "delay": 100},
               {"type": "Command", "command": "PowerOn"}]
        st, r = call("POST", "/api/device-save", {"deviceId": lid, "powerOnSequence": seq}, session)
        check(st == 200, "roundtrip: device-save with delays (deviceId \"0\" / own / other) and own command accepted", "%s %s" % (st, r))
        stored_dev = next((d for d in devices_file(hub) if d.get("id") == lid), {})
        stored_seq = stored_dev.get("powerOnSequence") or []
        check(len(stored_seq) == 4 and all(s.get("deviceId") == "0" for s in stored_seq),
              "roundtrip: sanitizer stored all four steps with deviceId \"0\"", str(stored_seq))
        # re-sending the exact stored sequence to device-save must also succeed
        st, r = call("POST", "/api/device-save", {"deviceId": lid, "powerOnSequence": stored_seq}, session)
        check(st == 200, "roundtrip: re-saving the stored deviceId \"0\" sequence succeeds", "%s %s" % (st, r))
        exported_devs = [d for d in devices_file(hub) if d.get("id") != cid]
        # bind lamp_copy ONLY in slot 2's map; keep slot 1's map empty
        st, r = call("POST", "/api/rf-mapping-save?slot=1", {"activities": {}, "devices": {}}, session)
        check(st == 200, "slot 1 map cleared", "%s %s" % (st, r))
        st, r = call("POST", "/api/rf-mapping-save?slot=2",
                     {"activities": {"10": {"Power": {"deviceId": cid, "command": "On"}}}, "devices": {}}, session)
        check(st == 200, "slot 2 map binds lamp_copy", "%s %s" % (st, r))
        # catalog that stops listing PowerOn and lamp_copy, and turns state off on LIGHTS
        time.sleep(5.2)
        lights_no_on = entry(LIGHTS["key"], LIGHTS["name"],
                             [c for c in LIGHTS["commands"] if c["key"] != "on"],
                             area=LIGHTS["area"], state=False)
        r = b.catalog(catalog([lights_no_on]))
        kept = next((c for d in ha_devices(hub) if d.get("id") == lid
                     for c in d.get("commands", []) if (c.get("ha") or {}).get("key") == "on"), None)
        check(isinstance(r, dict) and r.get("ok") is True and kept is not None
              and (kept.get("ha") or {}).get("exported") is False,
              "keep rule: command named by powerOnSequence with deviceId \"0\" stays unexported", str(kept))
        ds_ids = device_state_ids(session, wait_for=lid, expect_present=False)
        check(lid not in ds_ids, "device-state feed: catalog with state: false removes HA device", str(ds_ids))
        check(cid in [d["id"] for d in ha_devices(hub)],
              "unexported lamp_copy stays while slot 2 map names it", str([d["id"] for d in ha_devices(hub)]))
        # rf-mapping-copy early refusals (after #421 merge) must not hold the config store write lock
        for label, body in (
            ("nothing selected", {"from": 1, "to": 2, "copyMappings": False, "copySettings": False}),
            ("screenless target settings only", {"from": 1, "to": 2, "copyMappings": False, "copySettings": True, "targetHasScreen": False}),
            ("empty source settings", {"from": 5, "to": 6, "copyMappings": False, "copySettings": True, "targetHasScreen": True}),
        ):
            st, r = call("POST", "/api/rf-mapping-copy", body, session)
            check(st == 400, "rf-mapping-copy refused early (%s): 400" % label, "%s %s" % (st, r))
        st, r = call("POST", "/api/device-save", {"name": "AfterCopyRefusal", "type": "IR"}, session)
        check(st == 200, "device-save succeeds right after early rf-mapping-copy refusals", "%s %s" % (st, r))
        # eighth review (Y04, Y05): write failures in rf-mapping-copy (target file is a directory) release the lock
        bad_map = os.path.join(hub.data_dir, "remote_slot4_map.json")
        os.makedirs(bad_map, exist_ok=True)
        st, r = call("POST", "/api/rf-mapping-copy",
                     {"from": 1, "to": 4, "copyMappings": True, "copySettings": False, "targetHasScreen": True}, session)
        os.rmdir(bad_map)
        check(st == 500, "rf-mapping-copy map write failure returns 500", "%s %s" % (st, r))
        st, r = call("POST", "/api/device-save", {"name": "AfterCopyMapFail", "type": "IR"}, session)
        check(st == 200, "device-save succeeds right after rf-mapping-copy map write failure", "%s %s" % (st, r))
        with open(os.path.join(hub.data_dir, "remote_slot1_config.json"), "w") as f:
            json.dump({"slot": 1, "brightness": 80}, f)
        bad_cfg = os.path.join(hub.data_dir, "remote_slot4_config.json")
        os.makedirs(bad_cfg, exist_ok=True)
        st, r = call("POST", "/api/rf-mapping-copy",
                     {"from": 1, "to": 4, "copyMappings": False, "copySettings": True, "targetHasScreen": True}, session)
        os.rmdir(bad_cfg)
        check(st == 500, "rf-mapping-copy settings write failure returns 500", "%s %s" % (st, r))
        st, r = call("POST", "/api/device-save", {"name": "AfterCopyCfgFail", "type": "IR"}, session)
        check(st == 200, "device-save succeeds right after rf-mapping-copy settings write failure", "%s %s" % (st, r))
        # eighth review (Y06): copying empty slot 1 over slot 2 drops lamp_copy's last reference and prunes it
        st, r = call("POST", "/api/rf-mapping-copy",
                     {"from": 1, "to": 2, "copyMappings": True, "copySettings": False, "targetHasScreen": True}, session)
        check(st == 200 and (r or {}).get("ok") is True, "rf-mapping-copy mappings succeeds", "%s %s" % (st, r))
        check(cid not in [d["id"] for d in ha_devices(hub)],
              "rf-mapping-copy prunes unexported HA device whose last reference was overwritten",
              str([d["id"] for d in ha_devices(hub)]))
        st, r = call("POST", "/api/device-save", {"name": "AfterCopyOk", "type": "IR"}, session)
        check(st == 200, "device-save succeeds right after rf-mapping-copy", "%s %s" % (st, r))
        b.close()

    # restore Hub 1's devices.json (with stored deviceId "0" powerOnSequence) onto a fresh Hub
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS}) as hub:
        session = login("admin", "secret123")
        st, r = call("POST", "/import", {"target": "devices", "payload": {"devices": exported_devs}}, session)
        taken = ha_devices(hub)
        check(st == 200 and len(taken) == 1 and len(taken[0].get("powerOnSequence") or []) == 4,
              "roundtrip: Hub backup with deviceId \"0\" powerOnSequence imports on a fresh Hub",
              "%s %s %s" % (st, r, str(taken)[:240]))


def device_state_ha_budget():
    """Eighth review of #423 (finding 1): 64 places in the 96-entry device state table are reserved
    for Home Assistant devices; plain devices take at most 32, so 32 plain + 64 HA with state: true
    all appear in GET /api/device-state."""
    print("[-] Home Assistant bridge: device state table budget (32 plain + 64 HA = 96)")
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS}) as hub:
        session = login("admin", "secret123")
        admin_tok = make_pat(session, "ha-bridge", "admin")
        ok_plain = 0
        for i in range(1, 33):
            st, r = call("POST", "/api/device-save",
                         {"name": "PlainState%d" % i, "type": "IR", "stateSource": "ha"}, session)
            if st == 200:
                ok_plain += 1
        check(ok_plain == 32, "32 plain devices with stateSource saved", str(ok_plain))
        st, r = call("POST", "/api/device-save",
                     {"name": "PlainState33", "type": "IR", "stateSource": "ha"}, session)
        check(st == 400 and (r or {}).get("error") == "at most 32 devices other than Home Assistant devices can have a state source",
              "33rd plain device with stateSource refused (400)", "%s %s" % (st, r))
        b = Bridge(admin_tok)
        entries = [entry("ha_s_%d" % i, "HA State %d" % i, [cmd("on", "On")], state=True) for i in range(1, 65)]
        r = b.catalog(catalog(entries))
        ack_ids = [d["deviceId"] for d in (r.get("devices") or [])] if isinstance(r, dict) else []
        check(isinstance(r, dict) and r.get("ok") is True and len(ack_ids) == 64,
              "catalog of 64 HA devices with state: true accepted", str(r)[:200])
        ds_ids = device_state_ids(session, wait_for=ack_ids[-1] if ack_ids else None, expect_present=True)
        check(len(ds_ids) == 96 and all(i in ds_ids for i in ack_ids),
              "GET /api/device-state lists all 32 plain + all 64 HA devices (96)",
              "count=%d missing=%s" % (len(ds_ids), [i for i in ack_ids if i not in ds_ids][:5]))
        b.close()


def main():
    print("[-] Home Assistant bridge: catalog, refusals, rules for the other writers, forget")
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS}) as hub:
        session = login("admin", "secret123")
        admin_tok = make_pat(session, "ha-bridge", "admin")
        user_tok = make_pat(session, "viewer", "user")
        guest = login("guest", "guestpass")

        # ---- status before any catalog
        st, r = call("GET", "/api/ha-bridge", tok=guest)
        check(st == 200 and r.get("ok") is True and r.get("instance") is None and r.get("connected") is False
              and r.get("since") is None and r.get("devices") == 0, "GET /api/ha-bridge (user role): no instance", "%s %s" % (st, r))

        # ---- 403: who may be the bridge
        b_loop = Bridge(host="127.0.0.1")  # the Hub itself: no token
        r = b_loop.catalog(catalog([LIGHTS]))
        check(isinstance(r, dict) and r.get("ok") is False and r.get("code") == 403
              and r.get("error") == "the bridge needs an admin token while authentication is on",
              "403 from loopback without a token", str(r))
        b_loop.close()
        b_user = Bridge(user_tok)
        r = b_user.catalog(catalog([LIGHTS]))
        check(isinstance(r, dict) and r.get("code") == 403, "403 with a user token", str(r))
        # 4095 bytes for every other client: a larger frame closes it
        big = catalog([entry("pad", "Pad", [cmd("p%d" % i, "P%d" % i) for i in range(24)])])
        big["pad"] = "x" * 6000
        r = b_user.catalog(big, timeout=3.0)
        check(r in ("closed", None) or (isinstance(r, dict) and r.get("code") != 200),
              "a 6 KB frame from a user-token connection is not taken", str(r)[:120])
        b_user.close()
        # the exact limits (review of #423): 4095 bytes taken from a user token, 4096 close it;
        # 65535 taken from an admin token for ha_catalog, 65536 close it. A bad instance makes the
        # admin's catalog a 400 refusal: taken, nothing applied.
        b_user = Bridge(user_tok)
        r = send_sized(b_user, {"action": "ha_catalog", "msgId": 1}, 4095)
        check(isinstance(r, dict) and r.get("code") == 403, "user token: a 4095-byte frame is taken (403 ack)", str(r)[:120])
        r = send_sized(b_user, {"action": "ha_catalog", "msgId": 2}, 4096)
        check(r == "closed", "user token: a 4096-byte frame closes the connection", str(r)[:120])
        b_user.close()
        bad_cat = {"action": "ha_catalog", "msgId": 3, "instance": "not-hex", "name": "X", "devices": []}
        b_adm = Bridge(admin_tok)
        r = send_sized(b_adm, bad_cat, 65535, timeout=5.0)
        check(isinstance(r, dict) and r.get("code") == 400 and "instance" in r.get("error", ""),
              "admin token: a 65535-byte ha_catalog is taken (400 ack)", str(r)[:160])
        r = send_sized(b_adm, {"action": "cancel_commands", "msgId": 4}, 4095)
        check(r not in ("closed", None), "admin token: a 4095-byte frame of another action is taken", str(r)[:120])
        r = send_sized(b_adm, {"action": "cancel_commands", "msgId": 5}, 5000)
        check(r == "closed", "admin token: past 4095 bytes only ha_catalog and device_state: another action closes it",
              str(r)[:120])
        b_adm.close()
        b_adm = Bridge(admin_tok)
        r = send_sized(b_adm, {"action": "device_state", "msgId": 9, "reporter": "ha", "session": 1, "seq": 1,
                               "states": "x"}, 5000)
        check(isinstance(r, dict) and r.get("code") == 400, "admin token: a 5000-byte device_state is taken (400 ack)",
              str(r)[:120])
        b_adm.close()
        # second review of #423: 5000 bytes that are not JSON close it too; 4096 bytes of ha_catalog
        # are still taken
        b_adm = Bridge(admin_tok)
        r = send_raw(b_adm, b"x" * 5000)
        check(r == "closed", "admin token: 5000 bytes that are not JSON close the connection", str(r)[:120])
        b_adm.close()
        b_adm = Bridge(admin_tok)
        r = send_sized(b_adm, dict(bad_cat, msgId=7), 4096, timeout=5.0)
        check(isinstance(r, dict) and r.get("code") == 400 and "instance" in r.get("error", ""),
              "admin token: a 4096-byte ha_catalog is taken (400 ack)", str(r)[:160])
        b_adm.close()
        # third review of #423: past 4095 bytes a frame that is not text closes it too (binary,
        # ping), for an admin token as for a user token; a small binary frame is still ignored
        b_adm = Bridge(admin_tok)
        r = send_raw(b_adm, b"\x00" * 100, timeout=1.0, op=0x2)
        r2 = send_sized(b_adm, {"action": "cancel_commands", "msgId": 8}, 200)
        check(r is None and r2 not in ("closed", None), "admin token: a small binary frame is ignored", "%s %s" % (r, str(r2)[:120]))
        r = send_raw(b_adm, b"\x00" * 5000, op=0x2)
        check(r == "closed", "admin token: a 5000-byte binary frame closes the connection", str(r)[:120])
        b_adm.close()
        b_adm = Bridge(admin_tok)
        r = send_raw(b_adm, b"\x00" * 4096, op=0x2)
        check(r == "closed", "admin token: a 4096-byte binary frame closes the connection", str(r)[:120])
        b_adm.close()
        b_adm = Bridge(admin_tok)
        r = send_raw(b_adm, b"p" * 5000, op=0x9)
        check(r == "closed", "admin token: a 5000-byte ping closes the connection", str(r)[:120])
        b_adm.close()
        b_user = Bridge(user_tok)
        r = send_raw(b_user, b"\x00" * 5000, op=0x2)
        check(r == "closed", "user token: a 5000-byte binary frame closes the connection", str(r)[:120])
        b_user.close()
        b_adm = Bridge(admin_tok)
        r = send_sized(b_adm, dict(bad_cat, msgId=6), 65536, timeout=5.0)
        check(r == "closed", "admin token: a 65536-byte frame closes the connection", str(r)[:120])
        b_adm.close()
        try:
            Bridge()  # no token at all from another host: the upgrade itself is refused
            check(False, "upgrade without a token refused while authentication is on")
        except WsHandshakeError as e:
            check(e.status in (401, 403), "upgrade without a token refused while authentication is on", str(e.status))

        # ---- the bridge: an accepted catalog
        bridge = Bridge(admin_tok)
        check(bridge.snapshot is not None and "ha_bridge" in bridge.snapshot
              and bridge.snapshot["ha_bridge"].get("instance") is None, "snapshot has ha_bridge (instance null)",
              str((bridge.snapshot or {}).get("ha_bridge")))
        # 12.1 to 12.6 work: the capability is announced (discussion #461), in GET /api/status and
        # in the snapshot's hub.capabilities (1.2, 10.14)
        st, status = call("GET", "/api/status", tok=admin_tok)
        check(st == 200 and "ha_bridge" in (status or {}).get("capabilities", []),
              "GET /api/status announces ha_bridge", str((status or {}).get("capabilities")))
        check("ha_bridge" in ((bridge.snapshot or {}).get("hub") or {}).get("capabilities", []),
              "the snapshot's hub.capabilities announces ha_bridge",
              str(((bridge.snapshot or {}).get("hub") or {}).get("capabilities")))
        cat_full = catalog([LIGHTS, SCENES])
        cat_full["pad"] = "y" * 8000  # a 65535-byte frame limit for this connection: 8 KB is taken
        if os.path.exists(sync_flag(hub)):
            os.unlink(sync_flag(hub))
        r = bridge.catalog(cat_full)
        ok = isinstance(r, dict) and r.get("ok") is True and r.get("changed") is True
        check(ok, "catalog accepted (8 KB frame from the admin-token connection)", str(r)[:300])
        ids = {d["key"]: d["deviceId"] for d in (r.get("devices") or [])} if ok else {}
        check(ok and r.get("keptNames") == [] and len(ids) == 2, "ack lists the devices and keptNames", str(r)[:300])
        lights_id, scenes_id = ids.get(LIGHTS["key"]), ids.get(SCENES["key"])
        devs = devices_file(hub)
        check([d["id"] for d in devs[:2]] == ["1", "2"] and [d["id"] for d in devs[2:]] == [lights_id, scenes_id],
              "stored after the real devices, in catalog order", str([d["id"] for d in devs]))
        lights = next((d for d in devs if d["id"] == lights_id), {})
        check(lights.get("type") == "HomeAssistant" and lights.get("source") == "ha" and lights.get("group") == "light"
              and lights.get("area") == "Living room" and lights.get("stateSource") == "ha"
              and lights.get("ha", {}).get("key") == LIGHTS["key"] and lights.get("powerOnDelay") == 0,
              "12.3 fields of an exported device", json.dumps(lights)[:300])
        time.sleep(0.5)
        check(os.path.exists(sync_flag(hub)) and sync_details(hub).get("ha_only") is True,
              "a catalog marks a sync only for remotes that take Home Assistant devices (ha_only)",
              str(sync_details(hub)))
        backup_ha = [dict(d) for d in ha_devices(hub)]  # for the import on a Hub without them, below
        st, r = call("POST", "/api/ir-send", {"deviceId": lights_id, "command": "PowerOn"}, session)
        check(st == 504 and (r or {}).get("error") == "Home Assistant did not answer",
              "a send to a Home Assistant device goes to the bridge (12.4; this fake bridge never answers: 504)",
              "%s %s" % (st, r))
        got = None
        deadline = time.time() + 2.0
        while time.time() < deadline and got is None:
            m = bridge.read(deadline - time.time())
            if isinstance(m, dict) and m.get("type") == "ha_command":
                got = m
        check(got is not None and got.get("device") == lights_id and got.get("commandKey") == "on"
              and got.get("origin") == "api", "the bridge got the ha_command", str(got))
        bc = next((c for c in lights.get("commands", []) if c.get("ha", {}).get("key") == "brightness"), {})
        check(bc.get("transport") == "ha" and bc.get("kind") == "slider" and bc.get("stateField") == "level"
              and bc.get("id") and "keyCode" not in bc, "12.3 fields of a command", json.dumps(bc))
        bw = next((c for c in lights.get("commands", []) if c.get("ha", {}).get("key") == "color_temp"), {})
        check(bw.get("stateField") == "color_temp" and bw.get("range") == [2000, 6535],
              "a white slider keeps its range", json.dumps(bw))
        bt = next((c for c in lights.get("commands", []) if c.get("ha", {}).get("key") == "target"), {})
        check(bt.get("range") == [15, 32] and bt.get("step") == 0.5 and bt.get("unit") == "\u00b0C",
              "a thermostat's target keeps its range, step and unit", json.dumps(bt))
        bridge.wait(0.5)
        check(any(e.get("connected") is True and e.get("instance") == INST_A and e.get("devices") == 2
                  for e in bridge.events), "ha_bridge event: connected", str(bridge.events)[-300:])
        st, r = call("GET", "/api/ha-bridge", tok=guest)
        check(r.get("connected") is True and r.get("name") == "Home" and isinstance(r.get("since"), (int, float)),
              "GET /api/ha-bridge: connected", str(r))

        # ---- device state reports (13.4) while an instance is stored: the bridge's connection only
        rep = {"action": "device_state", "msgId": 50, "reporter": "ha", "session": 1, "seq": 1,
               "states": [{"device": lights_id, "available": True, "power": "on"}]}
        r = send_sized(bridge, rep, 6000)
        check(isinstance(r, dict) and r.get("ok") is True and r.get("accepted") == 1,
              "a 6000-byte report from the bridge's connection is taken and applied", str(r)[:200])
        body = {k: v for k, v in rep.items() if k not in ("action", "msgId")}
        st, r = call("POST", "/api/device-state", dict(body, seq=2), session)
        check(st == 403 and (r or {}).get("error") == "reporter ha is the Home Assistant bridge",
              "an admin REST report as ha while an instance is stored: 403", "%s %s" % (st, r))
        other = Bridge(admin_tok)
        r = send_sized(other, dict(rep, msgId=51, seq=2), 300)
        check(isinstance(r, dict) and r.get("code") == 403, "another admin WebSocket client: 403", str(r)[:200])
        other.close()

        # ---- unchanged: answered at once, nothing written
        mtime = os.stat(os.path.join(hub.data_dir, "config", "devices.json")).st_mtime_ns
        r = bridge.catalog(catalog([SCENES, LIGHTS]))  # order of entries does not count
        check(isinstance(r, dict) and r.get("ok") is True and r.get("changed") is False, "unchanged catalog: changed false", str(r)[:200])
        check(os.stat(os.path.join(hub.data_dir, "config", "devices.json")).st_mtime_ns == mtime, "unchanged catalog writes nothing")

        # ---- 429 within 5 s of the last catalog that changed something
        renamed = dict(LIGHTS, name="Lights")
        r = bridge.catalog(catalog([renamed, SCENES]))
        check(isinstance(r, dict) and r.get("code") == 429 and isinstance(r.get("retry_after"), int)
              and 1 <= r["retry_after"] <= 5, "429 with retry_after", str(r))

        # ---- the 10 s ping, while waiting out the 5 s rule
        pings = bridge.pings
        bridge.wait(11)
        check(bridge.pings > pings, "the bridge is pinged within 11 s", "%d pings" % (bridge.pings - pings))

        # ---- no remote takes Home Assistant devices: the notice for one remote's settings stays
        write_remote_caps(hub, 2, 0x10FFFF)
        write_sync_notice(hub, '{"slot":2,"diff":"button mappings"}')
        r = bridge.catalog(catalog([dict(renamed, area="Attic"), SCENES]))
        check(isinstance(r, dict) and r.get("ok") is True and r.get("changed") is True, "device moved to another area", str(r)[:300])
        time.sleep(0.5)
        check(sync_details(hub) == {"slot": 2, "diff": "button mappings"},
              "no remote takes these devices: a notice for one remote is kept", str(sync_details(hub)))
        time.sleep(5.2)

        # ---- kept names: a command renamed on the Hub stays renamed
        write_remote_caps(hub, 3, 0x10FFFF | RF_CAP_HA_DEVICES)
        sent = dict(renamed, commands=[dict(c, name="Toggle") if c["key"] == "toggle" else c for c in renamed["commands"]])
        write_sync_notice(hub, '{"slot":2,"diff":"brightness: 50->80"}')
        r = bridge.catalog(catalog([sent, SCENES]))
        check(isinstance(r, dict) and r.get("ok") is True and r.get("changed") is True
              and r.get("keptNames") == [{"key": LIGHTS["key"], "command": "toggle", "name": "PowerToggle", "sent": "Toggle"}],
              "renamed device applied, the command keeps its name (keptNames)", str(r)[:300])
        time.sleep(0.5)
        check(sync_details(hub).get("slot") == 0 and "ha_only" not in sync_details(hub),
              "a notice for one remote's settings does not hide a catalog's change: a sync for every remote", str(sync_details(hub)))
        for slot in (2, 3):
            os.unlink(os.path.join(hub.data_dir, "remote_slot%d_version.json" % slot))

        # ---- another instance: 409 with the stored one
        other = Bridge(admin_tok)
        r = other.catalog(catalog([entry("lamp", "Lamp", [cmd("on", "PowerOn")])], instance=INST_B, name="Other"))
        check(isinstance(r, dict) and r.get("code") == 409 and r.get("reason") == "instance"
              and r.get("instance") == INST_A and r.get("name") == "Home"
              and r.get("error") == "Home Assistant instance Home (%s) is stored" % INST_A, "409 instance", str(r))
        other.close()

        # ---- clashes: every name taken by another device, at once
        time.sleep(5.2)
        r = bridge.catalog(catalog([dict(renamed, name="living room tv"), dict(SCENES, name="2")]))
        check(isinstance(r, dict) and r.get("code") == 400 and r.get("error") == "device names already in use"
              and sorted(c.get("device") for c in r.get("clashes", [])) == ["1", "2"], "400 clashes", str(r))

        # ---- the other writers (12.2, 12.3)
        st, r = call("POST", "/api/device-save", {"deviceId": lights_id, "name": "Other name"}, session)
        check(st == 400, "device-save: a catalog field that differs is refused", "%s %s" % (st, r))
        st, r = call("POST", "/api/device-save", {"deviceId": lights_id, "name": "Lights", "icon": "bulb",
                                                   "hideOnRemote": True, "manufacturer": "ignored"}, session)
        lights = next((d for d in ha_devices(hub) if d["id"] == lights_id), {})
        check(st == 200 and lights.get("icon") == "bulb" and lights.get("hideOnRemote") is True
              and "manufacturer" not in lights, "device-save: icon and hideOnRemote taken, others ignored", "%s %s" % (st, json.dumps(lights)[:200]))
        st, r = call("POST", "/api/device-save", {"name": "LIGHTS", "type": "IR"}, session)
        check(st == 400, "device-save: a new device named like a Home Assistant device", "%s %s" % (st, r))
        st, r = call("POST", "/api/device-save", {"name": "Fake", "type": "HomeAssistant"}, session)
        check(st == 400, "device-save: type HomeAssistant is the catalog's", "%s %s" % (st, r))
        st, r = call("POST", "/api/command-save", {"deviceId": lights_id, "name": "X", "raw": "0000 006D"}, session)
        check(st == 400, "command-save on a Home Assistant device", "%s %s" % (st, r))
        st, r = call("POST", "/api/command-delete", {"deviceId": lights_id, "command": "PowerOn"}, session)
        check(st == 400, "command-delete on a Home Assistant device", "%s %s" % (st, r))
        st, r = call("POST", "/api/device-delete", {"deviceId": lights_id}, session)
        check(st == 409 and "exported by Home Assistant" in (r or {}).get("error", ""), "device-delete of an exported device: 409", "%s %s" % (st, r))
        st, r = call("POST", "/api/ir-send", {"device": "Lights", "command": "PowerOn"}, session)
        check(st == 400 and (r or {}).get("error") == "address Home Assistant devices by id", "a send by name is refused", "%s %s" % (st, r))

        # ---- leaving the export: an activity keeps the scenes, nothing keeps the lights
        st, r = call("POST", "/api/activity-save", {"name": "Movie time", "startSequence": [
            {"type": "Command", "deviceId": scenes_id, "command": "Movie"}]}, session)
        check(st == 200, "activity naming the scenes saved", "%s %s" % (st, r))
        time.sleep(5.2)
        write_sync_notice(hub, '{"slot":0,"diff":"kept"}')
        r = bridge.catalog(catalog([]))
        check(isinstance(r, dict) and r.get("ok") is True and r.get("changed") is True, "catalog without entries applied", str(r))
        time.sleep(0.5)
        check(sync_details(hub).get("diff") == "kept", "a notice for every remote covers a catalog's change: kept",
              str(sync_details(hub)))
        has = {d["id"]: d for d in ha_devices(hub)}
        check(lights_id not in has, "the lights, named by nothing, are removed", str(list(has)))
        sc = has.get(scenes_id, {})
        check(sc.get("ha", {}).get("exported") is False
              and [c["name"] for c in sc.get("commands", [])] == ["Movie"], "the scenes stay with exported false, only Movie kept",
              json.dumps(sc)[:300])
        st, r = call("GET", "/api/ha-bridge", tok=guest)
        check(r.get("devices") == 1 and r.get("notExported") == 1, "status counts notExported", str(r))
        st, r = call("POST", "/api/ir-send", {"deviceId": scenes_id, "command": "Movie"}, session)
        check(st == 409 and (r or {}).get("error") == "not exported by Home Assistant",
              "a send to a device that left the export: 409 not exported", "%s %s" % (st, r))
        # a new device: the lowest free id, but not the retired one; before the HA devices
        st, r = call("POST", "/api/device-save", {"name": "Projector", "type": "IR"}, session)
        new_id = (r or {}).get("deviceId")
        check(os.path.exists(sync_flag(hub)) and "ha_only" not in sync_details(hub),
              "a save of a plain device marks a sync for every remote (no ha_only)", str(sync_details(hub)))
        check(st == 200 and new_id and new_id != lights_id, "a new device skips the retired id", "%s %s (retired %s)" % (st, r, lights_id))
        order = [d["id"] for d in devices_file(hub)]
        check(order.index(new_id) < order.index(scenes_id), "a new device is stored before the HA devices", str(order))
        st, r = call("POST", "/api/device-delete", {"deviceId": new_id}, session)
        # the activity is deleted: the save that drops the last reference removes the scenes
        acts_path = os.path.join(hub.data_dir, "config", "activities.json")
        with open(acts_path) as f:
            act_id = next(a["id"] for a in json.load(f)["activities"] if a.get("name") == "Movie time")
        st, r = call("POST", "/api/activity-delete", {"id": act_id}, session)
        check(st == 200 and not ha_devices(hub), "activity-delete removes the scenes", "%s %s" % (st, [d["id"] for d in ha_devices(hub)]))

        # ---- an id that named a Home Assistant device is not given to another device, even when
        # asked for (while a Home Assistant device is left: the forget below that keeps none clears
        # the retired ids, 12.2)
        st, r = call("POST", "/api/device-save", {"deviceId": lights_id, "name": "Reuse", "type": "IR"}, session)
        check(st == 400 and lights_id not in [d["id"] for d in devices_file(hub)],
              "device-save with a retired id: 400", "%s %s" % (st, r))

        # ---- the icons of the Home Assistant levels on the remotes (12.6): every role reads, admin sets
        st, r = call("GET", "/api/ha-bridge/icons", tok=guest)
        check(st == 200 and r.get("icons") == {}, "ha icons: none chosen", "%s %s" % (st, r))
        st, r = call("POST", "/api/ha-bridge/icons", {"icons": {"ha_light": "bulb_on.png"}}, guest)
        check(st == 403, "ha icons: setting needs admin", "%s %s" % (st, r))
        st, r = call("POST", "/api/ha-bridge/icons", {"icons": {"ha_light": "../x.png"}}, session)
        check(st == 400, "ha icons: a path is refused", "%s %s" % (st, r))
        st, r = call("POST", "/api/ha-bridge/icons", {"icons": {"ha_vacuum": "bulb_on.png"}}, session)
        check(st == 400, "ha icons: an unknown level is refused", "%s %s" % (st, r))
        st, r = call("POST", "/api/ha-bridge/icons",
                     {"icons": {"ha_light": "bulb_on.png", "homeassistant": "custom_home.png"}}, session)
        check(st == 200 and r.get("icons") == {"ha_light": "bulb_on.png", "homeassistant": "custom_home.png"},
              "ha icons: set two", "%s %s" % (st, r))
        st, r = call("POST", "/api/ha-bridge/icons", {"icons": {"homeassistant": ""}}, session)
        check(st == 200 and r.get("icons") == {"ha_light": "bulb_on.png"}, "ha icons: \"\" takes one away",
              "%s %s" % (st, r))
        with open(os.path.join(hub.data_dir, "config", "ha_icons.json")) as f:
            check(json.load(f) == {"ha_light": "bulb_on.png"}, "ha icons: stored in config/ha_icons.json")
        levels = ["ha_light", "ha_switch", "ha_fan", "ha_climate"]
        lost = 0
        for n in range(5):
            want = {level: "i%d_%d.png" % (n, i) for i, level in enumerate(levels)}
            jobs = [threading.Thread(target=call, args=("POST", "/api/ha-bridge/icons", {"icons": {k: v}}, session))
                    for k, v in want.items()]
            for j in jobs:
                j.start()
            for j in jobs:
                j.join()
            st, r = call("GET", "/api/ha-bridge/icons", tok=session)
            lost += r.get("icons") != want
        check(lost == 0, "ha icons: four chosen at the same time are all kept", "%d of 5 rounds lost one" % lost)

        # ---- forget: the instance goes, the bridge is closed, the place is free
        time.sleep(5.2)
        r = bridge.catalog(catalog([LIGHTS]))
        check(isinstance(r, dict) and r.get("ok") is True, "lights exported again", str(r))
        new_lights = (r.get("devices") or [{}])[0].get("deviceId") if isinstance(r, dict) else None
        check(new_lights and new_lights != lights_id, "a device back in the export gets a new id", "%s vs %s" % (new_lights, lights_id))
        watcher = Bridge(user_tok)
        st, r = call("POST", "/api/ha-bridge/forget", {}, guest)
        check(st == 403, "forget needs admin", "%s %s" % (st, r))
        st, r = call("POST", "/api/ha-bridge/forget", {}, session)
        check(st == 200 and r.get("ok") is True and r.get("removed") == 1 and r.get("kept") == 0, "forget answer", "%s %s" % (st, r))
        check(state_file(hub).get("haRetiredIds") == [], "a forget that keeps no device clears haRetiredIds",
              str(state_file(hub)))
        check(bridge.wait(2.0) == "closed", "the bridge's connection is closed by the forget")
        watcher.wait(1.0)
        check(any(e.get("instance") is None for e in watcher.events), "ha_bridge event after the forget: instance null", str(watcher.events))
        watcher.close()
        st, r = call("GET", "/api/ha-bridge", tok=guest)
        check(r.get("instance") is None and r.get("connected") is False and r.get("devices") == 0, "status after forget", str(r))
        # the other instance may take the place (the 5 s rule still counts)
        other = Bridge(admin_tok)
        r = other.catalog(catalog([entry("lamp", "Lamp", [cmd("on", "PowerOn")])], instance=INST_B, name="Other"))
        if isinstance(r, dict) and r.get("code") == 429:
            time.sleep(r.get("retry_after", 5) + 0.2)
            r = other.catalog(catalog([entry("lamp", "Lamp", [cmd("on", "PowerOn")])], instance=INST_B, name="Other"))
        check(isinstance(r, dict) and r.get("ok") is True, "another instance takes the free place", str(r))

        # ---- frames over 65535 bytes are not taken from an admin-token connection either; the
        # bridge keeps its place
        lamp = entry("lamp", "Lamp", [cmd("on", "PowerOn")])
        huge = Bridge(admin_tok)
        hc = catalog([lamp], instance=INST_B, name="Other")
        hc["pad"] = "z" * 70000
        r = huge.catalog(hc, timeout=3.0)
        check(r in ("closed", None) or (isinstance(r, dict) and r.get("ok") is not True),
              "a 70 KB frame from an admin-token connection is not taken", str(r)[:120])
        huge.close()
        st, r = call("GET", "/api/ha-bridge", tok=guest)
        check(r.get("connected") is True and r.get("instance") == INST_B, "the bridge keeps its place", str(r))

        # ---- the remote maps count as 3.3 counts them: a device's own page and a key layer keep
        # nothing; the device goes with the catalog that drops it, and its page with it
        slot1 = os.path.join(hub.data_dir, "remote_slot1_map.json")

        def read_map():
            with open(slot1) as f:
                return json.load(f)

        def save_map(m):
            return call("POST", "/api/rf-mapping-save", m, session)

        lamp_id = next((d["id"] for d in ha_devices(hub) if d.get("ha", {}).get("key") == "lamp"), None)
        check(lamp_id is not None, "the lamp is stored", str([d["id"] for d in ha_devices(hub)]))
        m = read_map()
        bind = {"type": "command", "action": "device_cmd", "deviceId": lamp_id, "command": "PowerOn"}
        m.setdefault("devices", {})[lamp_id] = {"OK": dict(bind)}
        m.setdefault("layers", {})["shift"] = {"OK": dict(bind)}
        st, r = save_map(m)
        check(st == 200, "key map with the lamp on its own page and in a layer saved", "%s %s" % (st, r))
        check(lamp_id in [d["id"] for d in ha_devices(hub)], "the save keeps the exported lamp")
        time.sleep(5.2)
        r = other.catalog(catalog([], instance=INST_B, name="Other"))
        check(isinstance(r, dict) and r.get("ok") is True and r.get("changed") is True, "catalog without the lamp applied", str(r))
        check(lamp_id not in [d["id"] for d in ha_devices(hub)], "bound only on its own page and in a layer: removed",
              str([d["id"] for d in ha_devices(hub)]))
        check(lamp_id not in read_map().get("devices", {}), "its own page is dropped from the map", str(list(read_map().get("devices", {}))))

        # ---- removal by a key-map save: a binding in an activity's section keeps the device until
        # the save that drops it
        time.sleep(5.2)
        r = other.catalog(catalog([lamp], instance=INST_B, name="Other"))
        lamp2 = (r.get("devices") or [{}])[0].get("deviceId") if isinstance(r, dict) else None
        check(lamp2 and lamp2 != lamp_id, "the lamp is exported again with a new id", str(r))
        m = read_map()
        m.setdefault("activities", {}).setdefault("10", {})["Lamp"] = dict(bind, deviceId=lamp2)
        st, r = save_map(m)
        check(st == 200, "key map with the lamp in activity 10 saved", "%s %s" % (st, r))
        time.sleep(5.2)
        r = other.catalog(catalog([], instance=INST_B, name="Other"))
        kept = next((d for d in ha_devices(hub) if d["id"] == lamp2), {})
        check(isinstance(r, dict) and r.get("ok") is True and kept.get("ha", {}).get("exported") is False,
              "the lamp, bound in an activity's section, stays with exported false", json.dumps(kept)[:200])
        del m["activities"]["10"]["Lamp"]
        st, r = save_map(m)
        check(st == 200 and lamp2 not in [d["id"] for d in ha_devices(hub)], "the key-map save that drops the binding removes it",
              "%s %s" % (st, [d["id"] for d in ha_devices(hub)]))

        # ---- an import keeps the stored Home Assistant devices and refuses a device named like one
        time.sleep(5.2)
        r = other.catalog(catalog([lamp], instance=INST_B, name="Other"))
        lamp3 = (r.get("devices") or [{}])[0].get("deviceId") if isinstance(r, dict) else None
        check(lamp3 is not None, "the lamp is exported again", str(r))
        plain = [d for d in devices_file(hub) if d.get("type") != "HomeAssistant"]
        st, r = call("POST", "/import", {"target": "devices", "payload": {"devices": plain + [
            {"id": "60", "name": "LAMP", "type": "IR", "commands": []}]}}, session)
        check(st == 400 and "Home Assistant" in (r or {}).get("error", ""), "import of a device named like a Home Assistant device: 400",
              "%s %s" % (st, r))
        st, r = call("POST", "/import", {"target": "devices", "payload": {"devices": plain + [
            {"id": "61", "name": "Old lamp", "type": "HomeAssistant", "commands": []}]}}, session)
        ids_now = [d["id"] for d in devices_file(hub)]
        check(st == 200 and lamp3 in ids_now and "61" not in ids_now and ids_now[-1] == lamp3,
              "an import keeps the stored Home Assistant device (last) and ignores the file's", "%s %s %s" % (st, r, ids_now))

        # ---- Combined "ha" command keeps an unexported HA device against device-delete (409),
        # and command-delete drops the HA device once it is the last reference
        st, r = call("POST", "/api/device-save", {"name": "Living combo", "type": "Combined",
                                                  "transports": ["ir", "ha"]}, session)
        combo_id = (r or {}).get("deviceId")
        check(st == 200 and combo_id, "Combined device with ha transport created", "%s %s" % (st, r))
        st, r = call("POST", "/api/command-save", {"deviceId": combo_id, "name": "LampOn",
                                                   "transport": "ha", "ha": {"device": lamp3, "key": "on"}}, session)
        check(st == 200 and (r or {}).get("ok") is True, "Combined ha command saved", "%s %s" % (st, r))
        time.sleep(5.2)
        r = other.catalog(catalog([], instance=INST_B, name="Other"))
        kept_lamp = next((d for d in ha_devices(hub) if d["id"] == lamp3), {})
        check(isinstance(r, dict) and r.get("ok") is True and kept_lamp.get("ha", {}).get("exported") is False,
              "Combined ha command keeps the unexported HA device", json.dumps(kept_lamp)[:200])
        st, r = call("POST", "/api/device-delete", {"deviceId": lamp3}, session)
        users = (r or {}).get("users") or []
        check(st == 409 and any(u.get("type") == "device" and u.get("id") == combo_id for u in users),
              "device-delete of an unexported HA device used by a Combined ha command: 409", "%s %s" % (st, r))
        st, r = call("POST", "/api/command-delete", {"deviceId": combo_id, "command": "LampOn"}, session)
        check(st == 200 and lamp3 not in [d["id"] for d in ha_devices(hub)],
              "command-delete of the Combined ha command removes the unexported HA device",
              "%s %s" % (st, [d["id"] for d in ha_devices(hub)]))
        call("POST", "/api/device-delete", {"deviceId": combo_id}, session)

        # ---- the real gate (config_store_lock_for_write), as in the review of #423: command-save in a
        # loop while catalogs are applied. A save is refused (409) or kept: every accepted command
        # is in devices.json afterwards.
        accepted, refused, errors = [], [], []
        stop = threading.Event()

        def saver():
            i = 0
            while not stop.is_set():
                name = "Probe%d" % i
                i += 1
                st2, r2 = call("POST", "/api/command-save", {"deviceId": "1", "name": name, "raw": "0000 006D 0000 0002 0010 0010 0010 0010"}, session)
                if st2 == 200:
                    accepted.append(name)
                elif st2 == 409:
                    refused.append(name)
                else:
                    errors.append((st2, r2))

        th = threading.Thread(target=saver)
        th.start()
        applied = 0
        t_end = time.time() + 11.0
        flip = False
        last_change = 0.0
        try:
            while time.time() < t_end:
                if time.time() - last_change > 5.2:
                    flip = not flip
                    r = other.catalog(catalog([lamp] if flip else [], instance=INST_B, name="Other"))
                    if isinstance(r, dict) and r.get("ok") is True and r.get("changed") is True:
                        applied += 1
                        last_change = time.time()
                else:
                    other.catalog(catalog([lamp] if flip else [], instance=INST_B, name="Other"))  # unchanged: the gate still goes up
        finally:
            stop.set()
            th.join(10)
        stored_names = {c.get("name") for d in devices_file(hub) if d.get("id") == "1" for c in d.get("commands", [])}
        lost = [n for n in accepted if n not in stored_names]
        check(applied >= 2 and accepted and not lost and not errors,
              "gate probe: every command-save accepted during catalogs is in devices.json",
              "applied %d, accepted %d, refused %d, lost %s, errors %s" % (applied, len(accepted), len(refused), lost[:5], errors[:3]))
        print("  gate probe: %d catalogs changed, %d saves accepted, %d refused (409)" % (applied, len(accepted), len(refused)))
        if flip:
            time.sleep(5.2)
            other.catalog(catalog([], instance=INST_B, name="Other"))

        # ---- authentication turned off: the Hub closes the bridge, and a catalog is refused
        st, r = call("POST", "/api/users", {"username": "admin", "role": "admin", "auth_enabled": False}, session)
        check(st == 200, "authentication turned off", "%s %s" % (st, r))
        check(other.wait(3.0) == "closed", "the bridge is closed when authentication is turned off")
        loop = Bridge(host="127.0.0.1")
        r = loop.catalog(catalog([LIGHTS], instance=INST_B, name="Other"))
        check(isinstance(r, dict) and r.get("code") == 403, "403 while authentication is off", str(r))
        loop.close()
        st, r = call("GET", "/api/ha-bridge")
        check(st == 200 and r.get("connected") is False and r.get("instance") == INST_B
              and isinstance(r.get("since"), (int, float)), "status after the bridge left: since is when it left", str(r))


    downgrade_and_restore(backup_ha)
    import_odd_ids()
    loader_repairs_nameless_ha()
    power_seq_roundtrip_and_rf_copy()
    device_state_ha_budget()

    if failed:
        print("[-] Home Assistant bridge: %d check(s) failed" % failed)
        sys.exit(1)
    print("[-] Home Assistant bridge: all checks passed")


if __name__ == "__main__":
    main()
