#!/usr/bin/env python3
"""
The Home Assistant bridge against hub_daemon_test (docs/API.md 12.1, 12.2, 12.3 and 12.6), with
this test as the integration: a fake bridge on port 8089's WebSocket that sends ha_catalog as
alexdelprete/ha-harmony-ng does (its tests/bridge_hub.py is the matching fake Hub).

Covers: who may be the bridge (403 without a token, from loopback, with a user token, with
authentication off), the accepted catalog and its ack, the devices it stores after the real ones,
an unchanged catalog, the 5 s rule (429), another instance (409), name clashes (400), large frames
only for the admin-token connection, the 10 s ping, the rules for the other writers (device-save,
command-save, device-delete, a new device's id), leaving the export and the removal by the save
that drops the last reference (an activity, a key map; a device's own map page and a key layer
do not count), a retired id asked for by device-save, GET /api/ha-bridge, the ha_bridge event and
snapshot field, and forget. One catalog at a time (409 "applying"), the gate for the other writers
and the store's lock left free while a catalog is written are timing cases: tests/test_ha_bridge.c
covers them.
"""

import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, WsClient, WsHandshakeError, _http  # noqa: E402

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
                cmd("brightness", "Brightness", "slider", stateField="level")],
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
    return [d for d in devices_file(hub) if d.get("type") == "HomeAssistant"]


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
        cat_full = catalog([LIGHTS, SCENES])
        cat_full["pad"] = "y" * 8000  # a 65535-byte frame limit for this connection: 8 KB is taken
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
        bc = next((c for c in lights.get("commands", []) if c.get("ha", {}).get("key") == "brightness"), {})
        check(bc.get("transport") == "ha" and bc.get("kind") == "slider" and bc.get("stateField") == "level"
              and bc.get("id") and "keyCode" not in bc, "12.3 fields of a command", json.dumps(bc))
        bridge.wait(0.5)
        check(any(e.get("connected") is True and e.get("instance") == INST_A and e.get("devices") == 2
                  for e in bridge.events), "ha_bridge event: connected", str(bridge.events)[-300:])
        st, r = call("GET", "/api/ha-bridge", tok=guest)
        check(r.get("connected") is True and r.get("name") == "Home" and isinstance(r.get("since"), (int, float)),
              "GET /api/ha-bridge: connected", str(r))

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

        # ---- kept names: a command renamed on the Hub stays renamed
        sent = dict(renamed, commands=[dict(c, name="Toggle") if c["key"] == "toggle" else c for c in renamed["commands"]])
        r = bridge.catalog(catalog([sent, SCENES]))
        check(isinstance(r, dict) and r.get("ok") is True and r.get("changed") is True
              and r.get("keptNames") == [{"key": LIGHTS["key"], "command": "toggle", "name": "PowerToggle", "sent": "Toggle"}],
              "renamed device applied, the command keeps its name (keptNames)", str(r)[:300])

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
        r = bridge.catalog(catalog([]))
        check(isinstance(r, dict) and r.get("ok") is True and r.get("changed") is True, "catalog without entries applied", str(r))
        has = {d["id"]: d for d in ha_devices(hub)}
        check(lights_id not in has, "the lights, named by nothing, are removed", str(list(has)))
        sc = has.get(scenes_id, {})
        check(sc.get("ha", {}).get("exported") is False
              and [c["name"] for c in sc.get("commands", [])] == ["Movie"], "the scenes stay with exported false, only Movie kept",
              json.dumps(sc)[:300])
        st, r = call("GET", "/api/ha-bridge", tok=guest)
        check(r.get("devices") == 1 and r.get("notExported") == 1, "status counts notExported", str(r))
        # a new device: the lowest free id, but not the retired one; before the HA devices
        st, r = call("POST", "/api/device-save", {"name": "Projector", "type": "IR"}, session)
        new_id = (r or {}).get("deviceId")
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

        # ---- an id that named a Home Assistant device is not given to another device, even when asked for
        st, r = call("POST", "/api/device-save", {"deviceId": lights_id, "name": "Reuse", "type": "IR"}, session)
        check(st == 400 and lights_id not in [d["id"] for d in devices_file(hub)],
              "device-save with a retired id: 400", "%s %s" % (st, r))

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


    if failed:
        print("[-] Home Assistant bridge: %d check(s) failed" % failed)
        sys.exit(1)
    print("[-] Home Assistant bridge: all checks passed")


if __name__ == "__main__":
    main()
