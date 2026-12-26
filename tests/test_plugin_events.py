#!/usr/bin/env python3
"""Events from the Hub to its plugins (docs/PLUGINS.md, "Events from the Hub"), linked devices
(docs/API.md 3.12) and the activity state's target (4.2, 10.8), on a running hub_daemon:
 - HARMONY_EVENTS holds the events of the manifest the Hub knows; the unknown ones are logged
 - each plugin gets the events of its own and its linked devices, a ":all" one those of every device
 - no echo of a command that went to the plugin, nor of a state only its own report changed
 - command_sent: its fields; none for a command that failed, was skipped or was not sent
 - command_sent comes when the command goes out, not with the reply of the plugin or of hub_btstack
 - a verified step that is sent again (on_fail retry) gives one for each send
 - a plugin that reads nothing loses events, not commands (the sender itself: test_plugin_events.c)
 - links: both ways, the refused saves, delete, combine, a devices file with half a link
"""
import json
import os
import re
import shutil
import socket
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, PLUGIN_RUN_DIR  # noqa: E402
from test_bt_ack import FakeBtstack  # noqa: E402

PORT = 8954
BOX = "00:11:22:33:44:01"  # test address, not a real device
failures = []


def check(cond, name, detail=""):
    print("  [%s] %s%s" % ("PASS" if cond else "FAIL", name, (" (" + str(detail) + ")") if detail != "" and not cond else ""))
    if not cond:
        failures.append(name)


class Plugin:
    """Plays a plugin: the Hub runs a program that only sleeps, this has its socket"""

    def __init__(self, hub, pid, events):
        self.hub, self.pid = hub, pid
        self.path = os.path.join(PLUGIN_RUN_DIR, pid + ".sock")
        self.sock = None
        self.seq = 0
        d = os.path.join(hub.data_dir, "plugins", pid)
        os.makedirs(os.path.join(d, "bin"), exist_ok=True)
        manifest = {"id": pid, "version": "1.0.0", "entrypoint": "bin/drv", "platform": "any",
                    "device_definition": {"device_type": "tv", "config_fields": [{"key": "host", "type": "string"}]}}
        if events is not None:
            manifest["events"] = events
        with open(os.path.join(d, "manifest.json"), "w") as f:
            json.dump(manifest, f)
        drv = os.path.join(d, "bin", "drv")
        with open(drv, "w") as f:
            f.write('#!/bin/sh\necho "EVENTS=[${HARMONY_EVENTS-unset}]"\nexec sleep 300\n')
        os.chmod(drv, 0o755)

    def start(self):
        st, res = self.hub.http_post("/api/plugins/action", {"id": self.pid, "action": "start"})
        check(st == 200, "%s starts" % self.pid, (st, res))
        self.bind()

    def bind(self):
        if self.sock:
            self.sock.close()
        if os.path.exists(self.path):
            os.unlink(self.path)
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.sock.bind(self.path)

    def env(self):
        path = os.path.join(PLUGIN_RUN_DIR, self.pid + ".log")
        end = time.monotonic() + 5
        while time.monotonic() < end:
            with open(path) as f:
                text = f.read()
            if "EVENTS=[" in text:
                return text.split("EVENTS=[")[1].split("]")[0]
            time.sleep(0.05)
        return None

    def read(self, timeout=3.0):
        """The next datagram, None after timeout"""
        self.sock.settimeout(timeout)
        try:
            return json.loads(self.sock.recv(65536).decode("utf-8"))
        except socket.timeout:
            return None

    def event(self, name, timeout=3.0, where=lambda d: True):
        """data of the next event with this name, None after timeout; others are passed over"""
        end = time.monotonic() + timeout
        while True:
            left = end - time.monotonic()
            msg = self.read(left) if left > 0 else None
            if msg is None:
                return None
            if msg.get("event") == name and where(msg["data"]):
                return msg["data"]

    def drain(self):
        """Everything that is there and comes within 0.4 s"""
        out = []
        while True:
            msg = self.read(0.4)
            if msg is None:
                return out
            out.append(msg)

    def report(self, device, **state):
        self.seq += 1
        entry = {"device": device, "available": True, "power": "on"}
        entry.update(state)
        to_hub({"reporter": self.pid, "session": 1000, "seq": self.seq, "states": [entry]})


def to_hub(msg):
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
        s.sendto(json.dumps(msg).encode(), os.path.join(PLUGIN_RUN_DIR, "hub.sock"))


def add_device(hub, name, **fields):
    body = {"name": name, "type": "TV"}
    body.update(fields)
    st, res = hub.http_post("/ir/new-device", body)
    dev = str(res.get("deviceId") or res.get("id")) if isinstance(res, dict) else ""
    check(st == 200 and dev not in ("", "None"), "device %s made" % name, (st, res))
    return dev


def save(hub, dev, **fields):
    body = {"deviceId": dev}
    body.update(fields)
    return hub.http_post("/api/device-save", body)


def links(hub):
    with open(os.path.join(hub.data_dir, "config", "devices.json")) as f:
        return {str(d["id"]): d.get("linkedDevices") for d in json.load(f)["devices"]}


def send(hub, dev, command, **more):
    body = {"deviceId": dev, "command": command}
    body.update(more)
    return hub.http_post("/api/ir-send", body)


IR = "G:GoVideoO1 32 Bit:()(0xE0E0%s)():3"


def test_links(hub, tv, bar, amp):
    print("[-] linked devices")
    st, res = save(hub, tv, linkedDevices=[int(bar), amp])
    got = links(hub)
    check(st == 200 and got[tv] == [bar, amp] and got[bar] == [tv] and got[amp] == [tv],
          "a save links both ways, a number is stored as text", (st, res, got))
    before = got
    for value, word in (([tv], "itself"), (["999"], "999"), ([bar, bar], "twice"), ("7", "list"), ([True], "list"),
                        ([{"id": bar}], "list"), ([bar, None], "list")):
        st, res = save(hub, tv, linkedDevices=value)
        check(st == 400 and word in json.dumps(res) and links(hub) == before, "refused, nothing changed: %s" % json.dumps(value),
              (st, res, links(hub)))
    st, res = save(hub, tv, interKeyDelay=120)
    check(st == 200 and links(hub) == before, "a save without the field keeps the links", (st, links(hub)))
    st, _ = save(hub, bar, linkedDevices=[])
    got = links(hub)
    check(st == 200 and got[bar] is None and got[tv] == [amp] and got[amp] == [tv], "[] takes the device out on both sides", got)
    st, _ = save(hub, amp, linkedDevices=None)
    got = links(hub)
    check(st == 200 and got[amp] is None and got[tv] is None, "null too", got)

    many = [add_device(hub, "Many %d" % i) for i in range(17)]
    st, res = save(hub, tv, linkedDevices=many)
    check(st == 400 and "16" in json.dumps(res) and links(hub)[tv] is None, "a 17th link on this device is refused", (st, res))
    st, _ = save(hub, tv, linkedDevices=many[:16])
    check(st == 200 and len(links(hub)[tv]) == 16, "16 links are taken", st)
    st, res = save(hub, many[16], linkedDevices=[tv])
    check(st == 400 and links(hub)[many[16]] is None and len(links(hub)[tv]) == 16, "a 17th link on the other one is refused", (st, res))
    st, res = hub.http_post("/api/device-delete", {"deviceId": many[0]})
    got = links(hub)
    check(st == 200 and many[0] not in got and got[tv] == many[1:16], "a deleted device leaves the other's list", (st, res, got[tv]))
    save(hub, tv, linkedDevices=None)
    for dev in many[1:]:
        hub.http_post("/api/device-delete", {"deviceId": dev})
    check(not any(links(hub).values()), "no link is left", links(hub))


def test_scope(hub, own, other, bridge, quiet, tv, bar, amp):
    print("[-] whose events a plugin gets")
    check(own.env() == "config_changed,activity_state,device_state,command_sent", "HARMONY_EVENTS: the known names, once each", own.env())
    check(bridge.env() == "device_state:all,command_sent:all", "HARMONY_EVENTS keeps :all", bridge.env())
    check(quiet.env() == "unset", "no HARMONY_EVENTS without events", quiet.env())
    with open(hub.log_path) as f:
        log = f.read()
    check("this Hub has no event \"media_watch\"" in log and "no event \"command_sent:mine\"" in log, "the unknown ones are logged")

    for p in (own, other, bridge, quiet):
        p.drain()
    st, _ = save(hub, tv, linkedDevices=[bar])
    ev = own.event("config_changed")
    check(st == 200 and ev is not None and "devices" in ev.get("files", []) and ev.get("type") == "config_changed" and "seq" in ev,
          "config_changed: the WebSocket message", ev)
    for p in (own, other, bridge, quiet):
        p.drain()

    # tv belongs to own (its "plugin"), bar to other and is linked to tv, amp has no plugin and no link
    send(hub, tv, "PowerOn", commandId="")
    ev = own.event("command_sent")
    check(ev is not None and ev.get("device") == tv and ev.get("command") == "PowerOn" and ev.get("transport") == "ir" and
          ev.get("action") == "tap" and ev.get("origin") == "api" and ev.get("power") == "on" and ev.get("commandId") and
          "linkedTo" not in ev and "seq" not in ev and "result" not in ev and "input" not in ev,
          "command_sent of the own device over infrared", ev)
    ev = other.event("command_sent")
    check(ev is not None and ev.get("device") == tv and ev.get("linkedTo") == [bar], "the linked device's plugin gets it, with linkedTo", ev)
    ev = bridge.event("command_sent")
    check(ev is not None and ev.get("device") == tv and "linkedTo" not in ev, "so does a :all plugin", ev)

    send(hub, amp, "PowerOff")
    ev = bridge.event("command_sent")
    check(ev is not None and ev.get("device") == amp and ev.get("power") == "off", "a device without a plugin: the :all one gets it", ev)
    rest = own.drain() + other.drain()
    check(not [m for m in rest if m.get("event") == "command_sent"], "nobody else", rest)

    send(hub, tv, "HDMI 2")
    ev = own.event("command_sent")
    check(ev is not None and ev.get("input") == "Console" and "power" not in ev, "an input command names the input", ev)
    send(hub, tv, "Power")
    ev = own.event("command_sent")
    check(ev is not None and ev.get("power") == "toggle", "a toggle the Hub cannot tell", ev)

    for p in (own, other, bridge):
        p.drain()
    send(hub, tv, "Home")
    msgs = own.drain()
    check(len(msgs) == 1 and "event" not in msgs[0] and msgs[0].get("command") == "Home",
          "no echo: the plugin gets its command and no event of it", msgs)
    ev = other.event("command_sent")
    check(ev is not None and ev.get("transport") == "plugin" and ev.get("plugin") == own.pid, "the linked one's plugin gets the event", ev)
    check(not [m for m in quiet.drain() if "event" in m], "a plugin without events gets none")


def test_own_by_command(hub, own):
    print("[-] a device that belongs to a plugin by one of its commands")
    body = {"type": "Combined", "transports": ["ir", "plugin"]}
    mine = add_device(hub, "By command", commands=json.dumps([
        {"name": "Mute", "transport": "ir", "keyCode": IR % "F00F"},
        {"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:ev-own:Home"}]), **body)
    others = add_device(hub, "By another's", commands=json.dumps([
        {"name": "Mute", "transport": "ir", "keyCode": IR % "F00F"},
        {"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:ev-other:Home"}]), **body)
    with open(os.path.join(hub.data_dir, "config", "devices.json")) as f:
        named = [d["id"] for d in json.load(f)["devices"] if str(d["id"]) in (mine, others) and (d.get("plugin") or d.get("plugins"))]
    check(named == [], "neither names a plugin itself", named)
    own.drain()
    send(hub, others, "Mute")
    send(hub, mine, "Mute")
    got = [m["data"].get("device") for m in own.drain() if m.get("event") == "command_sent"]
    check(got == [mine], "its infrared command: only for the plugin its other command goes to", got)
    for dev in (mine, others):
        hub.http_post("/api/device-delete", {"deviceId": dev})


def in_background(hub, dev, command):
    """A send that waits for the reply: its thread, and the list its answer goes into"""
    out = []
    t = threading.Thread(target=lambda: out.append(send(hub, dev, command, wait=True)), daemon=True)
    t.start()
    return t, out


def test_wait_reply(hub, own, other, tv):
    print("[-] a command whose sender waits for the plugin")
    for p in (own, other):
        p.drain()
    t, out = in_background(hub, tv, "Home")
    ev = other.event("command_sent", timeout=1.5)
    check(ev is not None and ev.get("command") == "Home" and not out, "command_sent comes before the plugin's reply", (ev, out))
    cmd = own.read()
    to_hub({"id": (cmd or {}).get("id"), "ok": False, "reason": "tv unreachable"})
    t.join(5)
    check(out and out[0][0] == 503, "the plugin says no", (cmd, out))
    rest = [m for m in other.drain() if m.get("event") == "command_sent"]
    check(not rest, "no second event with the reply", rest)
    own.drain()

    # a step that waits for the reply before the next one: its device_command waits too
    st, res = hub.http_post("/api/activity-save", {"id": "40", "name": "Acked", "deviceIds": [tv], "stopSequence": [], "startSequence": [
        {"type": "Command", "deviceId": tv, "command": "Home", "complete": "acked"}]})
    check(st == 200, "an activity with such a step", (st, res))
    hub.http_post("/api/activity", {"activity": "40"})
    cmd = None
    end = time.monotonic() + 10
    while (cmd or {}).get("command") != "Home" and time.monotonic() < end:
        cmd = own.read(1.0)
    ev = other.event("command_sent", timeout=1.0, where=lambda d: d.get("command") == "Home")
    check(ev is not None and ev.get("origin") == "activity", "a step that waits for the reply: command_sent comes before it", (cmd, ev))
    to_hub({"id": (cmd or {}).get("id"), "ok": True})
    rest = [m for m in other.drain() if m.get("event") == "command_sent" and m["data"].get("command") == "Home"]
    check(not rest, "and not again with it", rest)
    hub.http_post("/api/activity", {"activity": "-1"})
    own.event("activity_state", timeout=30, where=lambda d: d.get("state") == 0)
    st, res = hub.http_post("/api/activity-delete", {"id": "40", "activityId": "40"})
    check(st == 200, "deleted again", (st, res))


def test_bluetooth(hub, bridge, fake):
    print("[-] a Bluetooth key whose sender waits for hub_btstack")
    box = add_device(hub, "Events Box", type="BT", bdaddr=BOX, commands=json.dumps([{"name": "Home", "keyCode": "HID:0C:0223"}]))
    fake.attach_pipe(os.path.join(hub.mock_dir, "bthid_input"))
    fake.hello(os.getpid(), [(BOX, True, "-", int(time.monotonic() * 1000))])
    time.sleep(0.3)
    asked = []
    fake.answer = lambda req, target, line: asked.append(req)  # no reply yet
    bridge.drain()
    t, out = in_background(hub, box, "Home")
    ev = bridge.event("command_sent", timeout=1.5)
    check(ev is not None and ev.get("device") == box and ev.get("transport") == "bt" and not out,
          "command_sent comes before its reply", (ev, out))
    end = time.monotonic() + 3
    while not asked and time.monotonic() < end:
        time.sleep(0.02)
    fake.send("NACK %s link_closed" % (asked[0] if asked else "0"))
    t.join(8)
    check(asked and out and out[0][0] != 200, "hub_btstack says no", (asked, out))
    rest = [m for m in bridge.drain() if m.get("event") == "command_sent"]
    check(not rest, "no second event with the reply", rest)
    hub.http_post("/api/device-delete", {"deviceId": box})


def test_not_sent(hub, own, bridge, tv, bar):
    print("[-] commands that did not leave the Hub")
    for p in (own, bridge):
        p.drain()
    st, res = send(hub, bar, "BtKey")
    http = send(hub, bar, "HttpDead")
    hub.http_post("/api/settings", {"dry_run": True})
    send(hub, tv, "PowerOn")
    hub.http_post("/api/settings", {"dry_run": False})
    send(hub, tv, "PowerOn", action="press")
    send(hub, tv, "PowerOn", action="release")
    first = bridge.event("command_sent")
    check(first is not None and first.get("device") == tv and first.get("action") == "press" and first.get("power") == "on",
          "no event for no Bluetooth host, a failed request or a dry run", (st, res, http, first))
    ev = bridge.event("command_sent", timeout=1.0)
    check(ev is None or (ev.get("action") == "release" and "power" not in ev), "a release names no power", ev)


def test_state(hub, own, other, bridge, tv, bar):
    print("[-] device_state")
    st, res = save(hub, tv, stateSource="plugin")
    st2, res2 = save(hub, bar, stateSource="plugin")
    check(st == 200 and st2 == 200, "both report their state", (res, res2))
    for p in (own, other, bridge):
        p.event("device_state", timeout=1.0)
        p.drain()
    own.report(tv, input="Console")
    ev = other.event("device_state", where=lambda d: d["devices"][0].get("power") == "on")
    ok = ev is not None and len(ev["devices"]) == 1
    e = ev["devices"][0] if ok else {}
    check(ok and e.get("device") == tv and e.get("linkedTo") == [bar] and e.get("input") == "Console" and
          ev.get("type") == "device_state" and "seq" in ev and "_hub" not in ev, "the linked device's plugin gets the change", ev)
    ev = bridge.event("device_state")
    check(ev is not None and ev["devices"][0].get("device") == tv and "linkedTo" not in ev["devices"][0], "the :all plugin too", ev)
    check(not [m for m in own.drain() if m.get("event") == "device_state"], "no echo to the one that reported it")
    # the state of single commands (13.4) alone, new and then gone, is its own change as well
    for p in (own, other):
        p.drain()
    for commands in ({"HDMI 2": "on"}, None):
        time.sleep(1.1)  # one report a second
        own.report(tv, input="Console", **({"commands": commands} if commands else {}))
        ev = other.event("device_state")
        shown = ((ev or {}).get("devices") or [{}])[0].get("commands") or {}
        check(ev is not None and {n: c["power"] for n, c in shown.items()} == (commands or {}), "the state of its commands: %s" % commands, ev)
        check(not [m for m in own.drain() if m.get("event") == "device_state"], "no echo of that either")
    ws = hub.ws()
    try:
        ws.drain()
        time.sleep(1.1)  # one report a second
        own.report(tv, power="off")
        msg, _ = ws.wait_for("device_state", timeout=3.0, where=lambda m: m["devices"][0].get("power") == "off")
        check(msg is not None and "_hub" not in msg, "a WebSocket client sees nothing of it", msg)
    finally:
        ws.close()
    for p in (own, other, bridge):
        p.drain()
    save(hub, tv, stateSource=None)
    ev = bridge.event("device_state", where=lambda d: d["devices"][0].get("removed"))
    check(ev is not None and ev["devices"][0].get("device") == tv, "an entry that leaves the list", ev)
    ev = own.event("device_state", where=lambda d: d["devices"][0].get("removed"))
    check(ev is not None, "the plugin itself gets that one: not its own report", ev)
    ev = other.event("device_state", where=lambda d: d["devices"][0].get("removed"))
    check(ev is not None and ev["devices"][0].get("linkedTo") == [bar], "the linked device's plugin too", ev)

    gone = add_device(hub, "Gone", type="plugin:ev-own", plugin="ev-own", config={"host": "h"}, commands=json.dumps([
        {"name": "Home", "keyCode": "PLUGIN:ev-own:Home"}]))
    save(hub, gone, stateSource="plugin", linkedDevices=[bar])
    bridge.event("device_state", where=lambda d: d["devices"][0].get("device") == gone)
    for p in (own, other, bridge):
        p.drain()
    hub.http_post("/api/device-delete", {"deviceId": gone})
    ev = bridge.event("device_state", timeout=5, where=lambda d: d["devices"][0].get("removed"))
    check(ev is not None and ev["devices"][0].get("device") == gone, "a deleted device: the :all plugin gets the removed entry", ev)
    mine, linked = own.drain(), other.drain()
    check([m for m in mine if m.get("event") == "config_changed"] and
          not [m for m in mine + linked if m.get("event") == "device_state"],
          "its own plugin learns it from config_changed, the linked one not at all", (mine, linked))


def test_retry(hub, own):
    """The device misses the first command: the plugin reports the unchanged state (PLUGINS.md, rule 6)"""
    print("[-] a verified step that is sent again: a power command and an input")
    dev = add_device(hub, "Events Set", type="Combined", transports=["ir", "plugin"], plugin="ev-own", config={"host": "h"},
                     isPowerAlwaysOn=True, commands=json.dumps([
                         {"name": "PowerOn", "transport": "ir", "keyCode": IR % "9966"},
                         {"name": "HDMI 1", "transport": "ir", "keyCode": IR % "7E81"},
                         {"name": "HDMI 2", "transport": "ir", "keyCode": IR % "7D82"},
                         {"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:ev-own:Home"}]))
    st, res = save(hub, dev, stateSource="plugin", isPowerAlwaysOn=True,
                   inputs=[{"name": "TV box", "command": "HDMI 1"}, {"name": "Console", "command": "HDMI 2"}])
    check(st == 200, "a device whose plugin reports", (st, res))
    for command, condition, field, want, before, after in (
            ("PowerOn", "on", "power", "on", {"power": "off"}, {"power": "on"}),
            ("HDMI 2", "input=Console", "input", "Console", {"input": "TV box"}, {"input": "Console"})):
        st, res = hub.http_post("/api/activity-save", {"id": "41", "name": "Verified", "deviceIds": [dev], "stopSequence": [], "startSequence": [
            {"type": "Command", "deviceId": dev, "command": command, "complete": "verified", "on_fail": "retry",
             "verify": {"condition": condition, "timeout_ms": 2500}}]})
        check(st == 200, "%s: an activity with such a step" % command, (st, res))
        time.sleep(1.1)  # one report a second
        own.report(dev, **before)
        own.drain()
        hub.http_post("/api/activity", {"activity": "41"})
        first = own.event("command_sent", timeout=10)
        check(first is not None and first.get("command") == command and first.get(field) == want, "%s: the first send" % command, first)
        time.sleep(1.1)
        own.report(dev, **before)
        second = own.event("command_sent", timeout=10)
        check(second is not None and second.get("command") == command and second.get(field) == want,
              "%s: sent again, its own event" % command, second)
        own.report(dev, **after)
        ev = own.event("activity_state", timeout=10, where=lambda d: d.get("state") == 2)
        rest = [m for m in own.drain() if m.get("event") == "command_sent"]
        check(ev is not None and not rest, "%s: verified, no third one" % command, (ev, rest))
        hub.http_post("/api/activity", {"activity": "-1"})
        own.event("activity_state", timeout=30, where=lambda d: d.get("state") == 0)
        hub.http_post("/api/activity-delete", {"id": "41", "activityId": "41"})
    hub.http_post("/api/device-delete", {"deviceId": dev})
    own.drain()


def test_target(hub, own):
    print("[-] the activity state's target")
    acts = hub.http_get("/api/activities")[1]["activities"]
    act = str(acts[0]["id"])
    own.drain()
    ws = hub.ws()
    try:
        ws.drain()
        hub.http_post("/api/activity", {"activity": act})
        ev = own.event("activity_state", timeout=10, where=lambda d: d.get("state") == 1)
        check(ev is not None and ev.get("target") == act and ev.get("activity") == "-1", "starting: target is where it goes", ev)
        msg, _ = ws.wait_for("activity_state", timeout=5.0, where=lambda m: m.get("state") == 1)
        check(msg is not None and msg.get("target") == act, "the WebSocket message has it too", msg)
        st, res = hub.http_get("/api/activity")
        check(st == 200 and res.get("state") == 1 and res.get("target") == act, "GET /api/activity too", (st, res))
        ws.send_json({"action": "get_state", "msgId": 77})
        msg, _ = ws.wait_for("activity_state", timeout=5.0, where=lambda m: m.get("msgId") == 77)
        check(msg is not None and msg.get("state") == 1 and msg.get("target") == act, "and get_state", msg)
        late = hub.ws()
        snap = late.recv_json(5) or {}
        late.close()
        now = snap.get("activity_state") or {}
        check(now.get("state") == 1 and now.get("target") == act, "and a client's snapshot", now)
        ev = own.event("activity_state", timeout=30, where=lambda d: d.get("state") == 2)
        check(ev is not None and "target" not in ev and ev.get("activity") == act, "running: no target", ev)
        st, res = hub.http_get("/api/activity")
        check(st == 200 and "target" not in res, "GET /api/activity: none while it runs", res)
        own.drain()
        hub.http_post("/api/activity", {"activity": act})  # again: starting and running at once
        ev = own.event("activity_state", timeout=5, where=lambda d: d.get("state") == 1)
        check(ev is not None and ev.get("target") == act, "the same activity again names itself", ev)
        own.drain()
        hub.http_post("/api/activity", {"activity": "-1"})
        ev = own.event("activity_state", timeout=10, where=lambda d: d.get("state") == 3)
        check(ev is not None and ev.get("target") == "-1", "stopping: target is -1", ev)
        own.event("activity_state", timeout=30, where=lambda d: d.get("state") == 0)
    finally:
        ws.close()


def test_target_after_restart(hub, own):
    print("[-] the target after a restart of hub_daemon")
    act = str(hub.http_get("/api/activities")[1]["activities"][0]["id"])
    hub.http_post("/api/activity", {"activity": act})
    own.event("activity_state", timeout=30, where=lambda d: d.get("state") == 2)
    hub.restart()
    ws = hub.ws()
    try:
        now = (ws.recv_json(5) or {}).get("activity_state") or {}
        check(now.get("activity") == act and now.get("state") == 2, "the activity still runs", now)
        hub.http_post("/api/activity", {"activity": act})
        msg, _ = ws.wait_for("activity_state", timeout=5.0, where=lambda m: m.get("state") == 1)
        check(msg is not None and msg.get("target") == act, "asked for again it names itself, though no switch ran yet", msg)
        hub.http_post("/api/activity", {"activity": "-1"})
        ws.wait_for("activity_state", timeout=30, where=lambda m: m.get("state") == 0)
    finally:
        ws.close()


def test_room(hub, own, tv):
    print("[-] a plugin that reads nothing")
    save(hub, tv, interKeyDelay=0)
    own.bind()  # an empty queue
    for i in range(120):
        send(hub, tv, ("HDMI 2", "Power")[i % 2])
    time.sleep(0.5)  # the Hub waits a moment for each plugin that does not read
    st, res = send(hub, tv, "Home")
    msgs = own.drain()
    events = [m for m in msgs if "event" in m]
    check(st == 200 and [m for m in msgs if m.get("command") == "Home" and "event" not in m],
          "the command after 120 events still goes in", (st, res, len(msgs)))
    check(0 < len(events) < 64, "the events that came after the room was used are gone", len(events))
    with open(hub.log_path) as f:
        n = len(re.findall(r"Plugin 'ev-own': \d+ event\(s\) not sent \(command_sent: too many wait", f.read()))
    check(1 <= n <= 3, "logged, not once per event", n)
    send(hub, tv, "HDMI 2")
    check(own.event("command_sent") is not None, "and events come again once it reads")


def test_combine_and_load(hub, tv, bar, amp):
    print("[-] links of combined devices and of a file edited by hand")
    extra = add_device(hub, "Extra", type="IR", commands=json.dumps([{"name": "Mute", "keyCode": IR % "F00F"}]))
    save(hub, extra, linkedDevices=[bar])
    save(hub, amp, linkedDevices=[bar, tv])
    st, res = hub.http_post("/api/devices/combine", {"sources": [extra, amp], "name": "Both"})
    got = links(hub)
    new = str(res.get("id")) if isinstance(res, dict) else ""
    check(st == 200 and sorted(got.get(new) or []) == sorted([bar, tv]) and extra not in got and
          new in (got[bar] or []) and new in (got[tv] or []) and extra not in (got[bar] or []) and amp not in (got[tv] or []),
          "the new device has the links of both, the others name it", (st, res, got))

    path = os.path.join(hub.data_dir, "config", "devices.json")

    def edit():
        with open(path) as f:
            root = json.load(f)
        root["devices"].append({
            "id": "900", "name": "Living Lights", "type": "HomeAssistant", "source": "ha", "group": "light", "area": None,
            "ha": {"key": "k1", "exported": True}, "commands": [
                {"id": "h1", "name": "On", "label": "On", "transport": "ha", "kind": "button", "class": None,
                 "ha": {"key": "on", "exported": True}}]})
        for d in root["devices"]:
            d.pop("linkedDevices", None)
            if str(d["id"]) == tv:
                d["linkedDevices"] = [int(bar), "999", tv, bar, {"x": 1}]
        with open(path, "w") as f:
            json.dump(root, f)

    hub.restart(while_down=edit)
    st, res = hub.http_get("/api/inventory")
    devs = {str(d["id"]): d.get("linkedDevices") for d in res["devices"]} if st == 200 else {}
    check(devs.get(tv) == [bar] and devs.get(bar) == [tv], "half a link is completed, what cannot be kept is left out", devs)
    st, res = save(hub, "900", linkedDevices=[tv])
    got = links(hub)
    check(st == 200 and got.get("900") == [tv] and got[tv] == [bar, "900"], "a HomeAssistant device can be linked", (st, res, got))
    st, res = save(hub, "900", linkedDevices=["900"])
    check(st == 400 and links(hub) == got, "with the same checks", (st, res))
    # a file of another configuration, where the TV's id is another device; bar names the kept one too
    st, res = hub.http_post("/import", {"target": "bundle", "payload": {"version": 1, "devices": {"devices": [
        {"id": tv, "name": "Another Set", "type": "TV", "commands": []},
        {"id": bar, "name": "Another Bar", "type": "TV", "commands": []}]}}})
    check(st == 200 and links(hub) == {tv: None, bar: None, "900": None},
          "an import: the HomeAssistant device it keeps is not linked to another device with the TV's id", (st, res, links(hub)))
    save(hub, "900", linkedDevices=[tv, bar])
    st, res = hub.http_get("/export/bundle")
    check(st == 200, "a backup", st)
    save(hub, "900", linkedDevices=[tv])
    st, res = hub.http_post("/import", {"target": "bundle", "payload": res})
    check(st == 200 and links(hub) == {tv: ["900"], bar: None, "900": [tv]},
          "the backup restored: a link both name stays, one removed since then does not come back", (st, res, links(hub)))
    st, res = hub.http_post("/import", {"target": "bundle", "payload": {"version": 1, "devices": {"devices": [
        {"id": "1", "name": "A", "type": "TV", "commands": [], "linkedDevices": ["2"]},
        {"id": "2", "name": "B", "type": "TV", "commands": []}]}}})
    check(st == 200 and links(hub) == {"1": ["2"], "2": ["1"], "900": None},
          "an import completes the links, and the HomeAssistant device it keeps loses the one to a device that is gone",
          (st, res, links(hub)))


def main():
    print("[-] Events from the Hub to its plugins...")
    log = os.path.join(os.environ.get("TMPDIR", "/tmp"), "test_plugin_events_%d.log" % os.getpid())
    os.makedirs(PLUGIN_RUN_DIR, exist_ok=True)
    socks = tempfile.mkdtemp(prefix="evbt_", dir="/tmp")
    cmd_sock, reply_sock = os.path.join(socks, "btstack.sock"), os.path.join(socks, "reply.sock")
    fake = FakeBtstack(cmd_sock, reply_sock)
    with HubHarness(port=PORT, log_path=log, dry_run=False, args=["--bt-reply-socket", reply_sock],
                    env={"HARMONY_MOCK_PLUGINS": "1", "HARMONY_TEST_BTSTACK_SOCK": cmd_sock}) as hub:
        own = Plugin(hub, "ev-own", ["config_changed", "activity_state", "device_state", "command_sent", "command_sent",
                                     "media_watch", "command_sent:mine"])
        other = Plugin(hub, "ev-other", ["device_state", "command_sent"])
        bridge = Plugin(hub, "ev-bridge", ["device_state:all", "command_sent:all"])
        quiet = Plugin(hub, "ev-quiet", None)
        st, res = hub.http_get("/api/status")
        caps = res.get("capabilities", []) if st == 200 else []
        check(all(c in caps for c in ("plugin_events", "linked_devices", "activity_target")), "the capabilities", caps)
        for p in (own, other, bridge, quiet):
            p.start()
        tv = add_device(hub, "Events TV", type="Combined", transports=["ir", "plugin"], plugin="ev-own", config={"host": "h"}, commands=json.dumps([
            {"name": "PowerOn", "transport": "ir", "keyCode": IR % "9966"},
            {"name": "Power", "transport": "ir", "keyCode": IR % "40BF"},
            {"name": "HDMI 2", "transport": "ir", "keyCode": IR % "7D82"},
            {"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:ev-own:Home"}]))
        bar = add_device(hub, "Events Bar", type="Combined", transports=["plugin", "bt", "http"], plugin="ev-other", config={"host": "h"}, commands=json.dumps([
            {"name": "VolumeUp", "transport": "plugin", "keyCode": "PLUGIN:ev-other:VolumeUp"},
            {"name": "BtKey", "transport": "bt", "keyCode": "HID:0C:0223"},
            {"name": "HttpDead", "transport": "http", "raw": "GET http://127.0.0.1:9/x"}]))
        amp = add_device(hub, "Events Amp", type="IR", commands=json.dumps([{"name": "PowerOff", "keyCode": IR % "19E6"}]))
        st, res = save(hub, tv, inputs=[{"name": "Console", "command": "HDMI 2"}])
        check(st == 200, "the TV's input list", (st, res))

        test_links(hub, tv, bar, amp)
        test_scope(hub, own, other, bridge, quiet, tv, bar, amp)
        test_own_by_command(hub, own)
        test_wait_reply(hub, own, other, tv)
        test_not_sent(hub, own, bridge, tv, bar)
        test_state(hub, own, other, bridge, tv, bar)
        test_retry(hub, own)
        test_target(hub, own)
        test_bluetooth(hub, bridge, fake)
        test_room(hub, own, tv)
        test_target_after_restart(hub, own)
        test_combine_and_load(hub, tv, bar, amp)
        for p in (own, other, bridge, quiet):
            p.sock.close()
    fake.close()
    shutil.rmtree(socks, ignore_errors=True)

    if failures:
        print("[-] test_plugin_events: %d failed (%s)" % (len(failures), ", ".join(failures)))
        with open(log) as f:
            print("--- end of the daemon's log ---\n" + f.read()[-3000:])
        sys.exit(1)
    os.unlink(log)
    print("[+] test_plugin_events: all passed")


if __name__ == "__main__":
    main()
