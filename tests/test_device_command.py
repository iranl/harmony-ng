#!/usr/bin/env python3
"""
The device_command event (docs/API.md section 14, roadmap 3.7) in hub_daemon_test: one event on the
WebSocket and on MQTT for every command the Hub sends to a device.

  - sources (dry run on): the key channel of the RF remotes, POST /api/ir-send with the origin
    fields of the Hub's own programs (taken from loopback only), REST, WebSocket, <base>/cmd and
    the inbound topics of MQTT, port 8088, an activity's steps, Help, a device-power job, a macro
  - holds and repeats: press and release only, heldMs, one event per queued command
  - what gives none: a late hold, a duplicate press, an unknown command; the button event as before
  - results (dry run off): HTTP, TCP, MQTT, Bluetooth by hub_btstack's reply (a fake one, also for
    the keys it sends itself), Home Assistant by the bridge's (a fake one), late and refused keys
"""

import json
import os
import shutil
import socket
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_ha_transport as T  # noqa: E402
from hub_harness import HubHarness, SAMPLE_CONFIG, _http  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402
from test_bt_ack import FakeBtstack  # noqa: E402

PORT = 9720
LEGACY_PORT = 18089
HTTP_PORT, MUTE_PORT, TCP_PORT, CLOSED_PORT = 9721, 9722, 9723, 9724
BASE = "harmony/dctest"
BOX = "00:11:22:33:44:01"  # test address, not a real device
IR = "0000 006D 0000 0002 0010 0010 0010 0010"
LONG_NAME = "É" * 40  # 80 bytes: cut to 62, the 32nd É does not fit whole in 63
DRY = "dry run, not sent"
failed = 0


def check(cond, name, detail=""):
    global failed
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond else ": %s" % (detail,)))
    if not cond:
        failed += 1


def mono_ms():
    return int(time.monotonic() * 1000)


class Events:
    """The device_command events of one WebSocket client"""

    def __init__(self, ws):
        self.ws = ws
        self.other = []
        ws.recv_json(5)  # snapshot

    def take(self, n, timeout=5.0, quiet=0.4):
        """The next n events, and any more that come within quiet seconds"""
        out, end = [], time.monotonic() + timeout
        while True:
            left = (end - time.monotonic()) if len(out) < n else quiet
            m = self.ws.recv_json(left) if left > 0 else None
            if m is None:
                return out
            (out if m.get("type") == "device_command" else self.other).append(m)

    def take_other(self, kind):
        got = [m for m in self.other if m.get("type") == kind]
        self.other = []
        return got


def has(ev, **want):
    """want: a field's value, None for an absent one"""
    return ev is not None and all(ev.get(k) == v for k, v in want.items())


class Keys:
    """hub_rf's side of the key channel"""

    def __init__(self, path):
        self.path = path
        self.seq = 0
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        for _ in range(50):
            if os.path.exists(path):
                break
            time.sleep(0.1)

    def __call__(self, action, dev, command, button="VolumeUp", slot=1, age=0, **extra):
        self.seq += 1
        d = dict({"seq": self.seq, "ts": mono_ms() - age, "slot": slot, "button": button, "action": action,
                  "deviceId": dev, "command": command}, **extra)
        self.sock.sendto(json.dumps(d).encode(), self.path)


def config_dir():
    d = tempfile.mkdtemp(prefix="device_command_")
    devices = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))
    devices["devices"][0]["commands"][3]["id"] = "c_1a2b3c4d"  # VolumeUp
    devices["devices"] += [
        {"id": "3", "name": "Lamp", "type": "MQTT", "mqttEnabled": True, "mqttTopic": "home/lamp",
         "commands": [{"name": "PowerToggle"}]},
        {"id": "4", "name": LONG_NAME, "type": "Television", "commands": [{"name": "Ok", "raw": IR}]},
        {"id": "5", "name": "Combo", "type": "Combined", "transports": ["ir", "bt"], "bdaddr": BOX, "commands": [
            {"name": "Up", "transport": "ir", "raw": IR}, {"name": "Down", "transport": "ir", "raw": IR},
            {"name": "Twin", "transport": "ir", "raw": IR}, {"name": "Twin", "transport": "bt", "keyCode": "HID:0C:0223"},
            {"name": "Both", "id": "c_both", "transport": "macro", "macroSteps": [
                {"command": "Up"}, {"type": "delay", "delay": 150}, {"command": "Down"}]}]},
        {"id": "6", "name": "Box", "type": "BT", "bdaddr": BOX,
         "commands": [{"name": "Home", "raw": "HID:0C:0223"}, {"name": "Down", "raw": "HID:07:51"},
                      {"name": "Connect"}]},
        {"id": "7", "name": "Unpaired", "type": "BT", "commands": [{"name": "Home", "raw": "HID:0C:0223"}]},
    ]
    json.dump(devices, open(os.path.join(d, "devices.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "activities.json"), d)
    json.dump(T.settings_legacy(), open(os.path.join(d, "settings.json"), "w"))
    return d


def sources(cfg, tmp):
    print("[-] sources, dry run on")
    key_sock = os.path.join(tmp, "keys.sock")
    broker = MockBroker()
    mqtt = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE, "clientId": "dctest",
            "haDiscovery": False}
    T.LEGACY_PORT = LEGACY_PORT
    mark = broker.event_mark()
    with HubHarness(port=PORT, config_dir=cfg, env={"HARMONY_MQTT_LIVE": "1"},
                    args=["--key-socket", key_sock, "--legacy-port", str(LEGACY_PORT), "--ssdp-port", "0"],
                    extra_data_files={"mqtt.json": mqtt},
                    extra_root_files={"luaworks/provision/preferences": {"remoteId": T.REMOTE_ID, "accountId": 42}}) as hub:
        broker.wait_hub_ready(mark, BASE + "/cmd")
        st, s = hub.http_get("/api/status")
        check("device_command" in (s or {}).get("capabilities", []), "capability device_command", s)
        ev = Events(hub.ws())
        cmd = hub.ws()
        cmd.recv_json(5)
        key = Keys(key_sock)

        # a key of an RF remote, held: a press and a release, none for the holds
        key("press", "1", "VolumeUp", slot=2, buttonEvent=True)
        for _ in range(3):
            time.sleep(0.2)
            key("hold", "1", "VolumeUp", slot=2)
        time.sleep(0.2)
        key("release", "1", "VolumeUp", slot=2, buttonEvent=True)
        got = ev.take(2)
        want = {"device": "1", "deviceName": "Living Room TV", "command": "VolumeUp", "commandId": "c_1a2b3c4d",
                "transport": "ir", "origin": "remote", "slot": 2, "button": "VolumeUp", "result": "sent", "reason": DRY,
                "requestId": None, "activity": None, "step": None, "plugin": None, "value": None}
        check(len(got) == 2 and has(got[0], action="press", heldMs=None, **want) and has(got[1], action="release", **want),
              "remote key held: one press, one release, no hold", got)
        check(got and 700 <= got[-1].get("heldMs", 0) < 3000, "the release says how long the key was held", got)
        check(got and isinstance(got[0].get("seq"), int) and isinstance(got[0].get("ts"), int), "seq and ts", got)
        btn = ev.take_other("button")
        check([(b.get("action"), sorted(b)) for b in btn] ==
              [(a, ["action", "button", "command", "deviceId", "seq", "slot", "source", "ts", "type"])
               for a in ("press", "release")], "the button events are as before", btn)

        # late keys: the press is told, the hold is not
        key("press", "1", "VolumeUp", age=1500)
        key("hold", "1", "VolumeUp", age=1500)
        got = ev.take(1)
        check(len(got) == 1 and has(got[0], action="press", origin="remote", slot=1, transport="ir", result="skipped",
                                    reason="late"), "a late press: skipped", got)

        # two presses within 90 ms are one; what the Hub does not have gives nothing
        key("tap", "1", "VolumeDown")
        key("tap", "1", "VolumeDown")
        key("tap", "1", "NoSuch")
        key("tap", "99", "VolumeUp")
        got = ev.take(1)
        check(len(got) == 1 and has(got[0], action="tap", command="VolumeDown"),
              "a duplicate press, an unknown command and device: no event", got)

        # POST /api/ir-send: the Hub's own programs name the origin, nobody else
        body = {"deviceId": "1", "command": "volumeup", "origin": "bt_remote", "button": "VolUp", "live": True}
        hub.http_post("/api/ir-send", body)
        time.sleep(0.15)
        _http("127.0.0.2", PORT, "POST", "/api/ir-send", json.dumps(dict(body, slot=3)).encode(),
              {"Content-Type": "application/json"}, 5)
        time.sleep(0.15)
        hub.http_post("/api/ir-send", dict(body, origin="remote", slot=3))
        got = ev.take(3)
        check([(e["origin"], e.get("slot"), e.get("button"), e["command"]) for e in got] ==
              [("bt_remote", None, "VolUp", "VolumeUp"), ("api", None, None, "VolumeUp"), ("remote", 3, "VolUp", "VolumeUp")],
              "POST /api/ir-send: origin, slot and button from the Hub itself only", got)

        # WebSocket: the request's text id, never its msgId; cut on a character
        cmd.send_json({"action": "send_command", "deviceId": "Living Room TV", "command": "VolumeUp", "id": "ui-1", "msgId": 7})
        got = ev.take(1)
        check(len(got) == 1 and has(got[0], origin="api", requestId="ui-1", device="1", action="tap"),
              "WebSocket: api with the request's id, the device by id", got)
        cmd.send_json({"action": "send_command", "deviceId": "4", "command": "Ok", "id": "x" * 63 + "é"})
        got = ev.take(1)
        check(len(got) == 1 and has(got[0], requestId="x" * 63, deviceName="É" * 31), "names and ids are cut on a character", got)
        cmd.send_json({"action": "send_command", "deviceId": "1", "command": "VolumeUp", "msgId": 8})
        got = ev.take(1)
        check(len(got) == 1 and has(got[0], origin="api", requestId=None), "a msgId is not in the event", got)
        cmd.send_json({"action": "send_command", "deviceId": "5", "command": "Twin", "id": "ui-2"})
        got = ev.take(1)
        check(len(got) == 1 and has(got[0], command="Twin", commandId=None, transport=None, result="failed", requestId="ui-2",
                                    reason="Multiple commands match that name; specify commandId or transport"),
              "an ambiguous name: failed", got)

        # queued commands keep their request: a list with repeats, a timed hold
        cmd.send_json({"action": "send_command", "deviceId": "1", "commands": ["VolumeUp", "VolumeDown"], "num_repeats": 2,
                       "id": "ui-3"})
        got = ev.take(4, 8)
        check([(e["command"], e["action"], e.get("requestId")) for e in got] ==
              [("VolumeUp", "tap", "ui-3"), ("VolumeDown", "tap", "ui-3")] * 2, "a list with repeats: one event each", got)
        cmd.send_json({"action": "send_command", "deviceId": "1", "command": "VolumeUp", "hold_secs": 0.8, "id": "ui-4"})
        got = ev.take(2)
        check([(e["action"], e.get("requestId")) for e in got] == [("press", "ui-4"), ("release", "ui-4")]
              and 700 <= got[1].get("heldMs", 0) < 2500, "a timed hold: press and release", got)

        # a macro: its steps, with the caller's origin, and nothing for the macro itself
        cmd.send_json({"action": "send_command", "deviceId": "5", "command": "Both", "id": "ui-5"})
        got = ev.take(2)
        check([(e["device"], e["command"], e["origin"], e.get("requestId")) for e in got] ==
              [("5", "Up", "api", "ui-5"), ("5", "Down", "api", "ui-5")], "a macro: one event per step", got)
        key("tap", "5", "Both", button="Red", slot=4)
        got = ev.take(2)
        check([(e["origin"], e.get("slot"), e.get("button")) for e in got] == [("remote", 4, "Red")] * 2,
              "a macro on a remote's key: the steps carry the key", got)

        # MQTT, both ways
        mq = MockClient("127.0.0.1", broker.port, "listener")
        mq.subscribe(BASE + "/device_command")
        broker.clear_log()
        mq.publish(BASE + "/cmd", json.dumps({"action": "send_command", "deviceId": "1", "command": "VolumeUp", "id": "m1"}), qos=1)
        got = ev.take(1)
        check(len(got) == 1 and has(got[0], origin="mqtt", requestId="m1"), "<base>/cmd: mqtt with the request's id", got)
        time.sleep(0.15)
        mq.publish(BASE + "/command/1/VolumeUp", "")
        time.sleep(0.15)
        mq.publish(BASE + "/send_command", json.dumps({"deviceId": "1", "command": "VolumeDown"}))
        got2 = ev.take(2)
        check([(e["origin"], e["command"], e.get("requestId")) for e in got2] ==
              [("mqtt", "VolumeUp", None), ("mqtt", "VolumeDown", None)], "the inbound topics: mqtt", got2)
        time.sleep(0.3)
        with broker.lock:
            pub = [(json.loads(p), retain, qos) for t, p, retain, qos in broker.log if t == BASE + "/device_command"]
        check([p[0].get("command") for p in pub] == ["VolumeUp", "VolumeUp", "VolumeDown"] and
              all(not r and q == 1 for _, r, q in pub) and got and
              {k: v for k, v in pub[0][0].items() if k in got[0]} == got[0],
              "<base>/device_command: the same event, QoS 1, not retained", pub)

        # an MQTT-type device: its button event stays, the command event comes with it
        ev.take_other("button")
        hub.http_post("/api/ir-send", {"deviceId": "3", "command": "PowerToggle"})
        got = ev.take(1)
        check(len(got) == 1 and has(got[0], transport="mqtt", device="3") and len(ev.take_other("button")) == 1,
              "an MQTT-type device: one event and its button event", got)

        # port 8088
        T.legacy_hold("1", "VolumeUp")
        T.legacy_hold("1", "VolumeUp", "release")
        got = ev.take(2)
        check([(e["origin"], e["action"]) for e in got] == [("legacy", "press"), ("legacy", "release")], "port 8088: legacy", got)

        # an activity: every step's event names its progress frame
        ev.other = []
        hub.http_post("/api/activity", {"activity": "10"})
        got = ev.take(2, 15, 1.5)
        frames = {f["step"]: f for f in ev.take_other("activity_progress") if f.get("step")}
        check([(e["command"], e["origin"], e.get("activity")) for e in got] ==
              [("PowerOn", "activity", "10"), ("InputHdmi1", "activity", "10")], "an activity's steps", got)
        check(got and all(e.get("step") in frames and e["command"] in json.dumps(frames[e["step"]]) for e in got),
              "their step is the one of the activity_progress frame", (got, frames))
        hub.http_post("/api/activity/help", {"activity": "10"})
        got = ev.take(1, 10, 1.5)
        check(got and all(e["origin"] == "repair" and e.get("activity") == "10" and e.get("step") for e in got),
              "Help: repair, with the running activity", got)
        hub.http_post("/api/activity", {"activity": "-1"})
        got = ev.take(1, 15, 1.5)
        check(got and all(e["origin"] == "activity" and e.get("activity") == "-1" for e in got) and
              got[0]["command"] == "PowerOff", "a power off: activity -1", got)

        cmd.send_json({"action": "device_power", "device": "1", "power": "on", "id": "ui-6"})
        got = ev.take(1, 10, 1.0)
        check(got and all(has(e, origin="api", requestId="ui-6", activity=None, step=None) for e in got),
              "a device-power job: its caller's origin and id", got)
        mq.close()
    broker.close()


class Answers(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(404 if self.path == "/gone" else 200)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *a):
        pass


def listener(port):
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", port))
    s.listen(16)
    held = []

    def loop():
        while True:
            try:
                held.append(s.accept()[0])
            except OSError:
                return
    threading.Thread(target=loop, daemon=True).start()
    return s


def results(cfg, tmp):
    print("[-] results, dry run off")
    web = ThreadingHTTPServer(("127.0.0.1", HTTP_PORT), Answers)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    socks = [listener(MUTE_PORT), listener(TCP_PORT)]
    key_sock, reply_sock, cmd_sock = (os.path.join(tmp, n) for n in ("keys2.sock", "reply.sock", "btstack.sock"))
    env = {"HARMONY_TEST_NET_LOOPBACK_PORTS": "%d,%d,%d,%d" % (HTTP_PORT, MUTE_PORT, TCP_PORT, CLOSED_PORT),
           "HARMONY_TEST_BTSTACK_SOCK": cmd_sock, "HARMONY_TEST_BT_REPLY_MAX_MS": "1500"}
    fake = FakeBtstack(cmd_sock, reply_sock)
    try:
        with HubHarness(port=PORT, config_dir=cfg, env=env, args=["--bt-reply-socket", reply_sock, "--key-socket", key_sock]) as hub:
            fake.attach_pipe(os.path.join(hub.mock_dir, "bthid_input"))
            hub.http_post("/api/settings", {"dry_run": False})
            for did, kind, port in (("63", "HTTP", HTTP_PORT), ("64", "HTTP", MUTE_PORT), ("65", "TCP", TCP_PORT),
                                    ("66", "HTTP", CLOSED_PORT)):
                st, r = hub.http_post("/api/device-save", {
                    "id": did, "name": "Net " + did, "type": kind, "netHost": "127.0.0.1", "netPort": port,
                    "netTimeoutMs": 3000, "isPowerAlwaysOn": True,
                    "commands": [{"name": "Ok", "httpPath": "/ok", "tcpPayload": "OK\\r"},
                                 {"name": "Gone", "httpPath": "/gone", "tcpPayload": "GONE\\r"}]})
                check(st == 200, "device %s saved" % did, r)
            ev = Events(hub.ws())
            key = Keys(key_sock)

            def rest(dev, command, **extra):
                time.sleep(0.12)  # not a duplicate of the last one (90 ms filter)
                return hub.http_post("/api/ir-send", dict({"deviceId": dev, "command": command}, **extra), timeout=5)

            def one(name, want, dev, command, timeout=5.0, **extra):
                rest(dev, command, **extra)
                got = ev.take(1, timeout)
                check(len(got) == 1 and has(got[0], device=dev, command=command, **want), name, got)

            one("HTTP 200: acked", {"transport": "http", "result": "acked", "reason": None}, "63", "Ok")
            one("HTTP 404: failed", {"result": "failed", "reason": "HTTP 404"}, "63", "Gone")
            one("HTTP release: nothing to send", {"result": "sent", "reason": "nothing to send on release"}, "63", "Ok",
                action="release")
            one("TCP: sent", {"transport": "tcp", "result": "sent", "reason": None}, "65", "Ok")
            rest("66", "Ok")
            got = ev.take(1, 6)
            check(len(got) == 1 and has(got[0], result="failed") and got[0].get("reason"), "a refused connection: failed", got)
            one("MQTT without a broker: failed", {"transport": "mqtt", "result": "failed", "reason": "MQTT broker not connected"},
                "3", "PowerToggle")
            one("Bluetooth without a host: skipped", {"transport": "bt", "result": "skipped",
                                                      "reason": "no Bluetooth host paired"}, "7", "Home")

            # a live key behind a device that does not answer: dropped late, the event says so
            rest("64", "Ok")
            key("tap", "63", "Ok", button="Green")
            got = ev.take(2, 10)
            check(any(has(e, device="64", result="failed") for e in got) and
                  any(has(e, device="63", origin="remote", button="Green", result="skipped", reason="late") for e in got),
                  "a remote key that waited too long behind another device: skipped", got)
            key("tap", "64", "Ok", button="Red")
            got = ev.take(1)
            check(len(got) == 1 and has(got[0], device="64", button="Red", result="skipped", reason="device timed out"),
                  "a remote key for the device that just timed out: skipped", got)

            # Bluetooth: no request id before the first HELLO, then hub_btstack's reply
            one("Bluetooth before a HELLO: sent at once", {"result": "sent", "reason": None}, "6", "Home")
            fake.hello(os.getpid(), [(BOX, True, "-", mono_ms())])
            time.sleep(0.3)
            closed = "the host's link closed before it went out (link_closed)"
            for reply, action, want in (
                    ("ACK %s " + BOX, "tap", {"result": "acked", "reason": None}),
                    ("NACK %s no_link", "press", {"result": "skipped", "reason": "host not connected"}),
                    ("NACK %s no_link", "release", {"result": "sent", "reason": "host not connected (no_link)"}),
                    ("NACK %s no_host", "tap", {"result": "failed", "reason": "its host cannot be used (no_host)"}),
                    ("NACK %s link_closed", "tap", {"result": "failed", "reason": closed}),
                    ("NACK %s timeout", "tap", {"result": "sent", "reason": "still waiting after 5 s (timeout)"}),
                    ("ACK %s -", "release", {"result": "sent", "reason": "nothing to send on release"})):
                fake.answer = lambda req, target, line, r=reply: r % req
                one("Bluetooth %s, %s" % (reply.split()[-1] if "NACK" in reply else reply[:3], action),
                    dict(want, action=action), "6", "Home", action=action)
            fake.answer = None
            t0 = time.monotonic()
            one("Bluetooth without a reply: sent at the limit", {"result": "sent", "reason": "no reply from hub_btstack"}, "6", "Down")
            check(time.monotonic() - t0 >= 1.4, "and not before it", time.monotonic() - t0)

            # the keys hub_btstack sends to a host itself
            own = 0x80000000
            for n, (action, reply, want) in enumerate((
                    ("press", "ACK %d " + BOX, {"result": "acked", "heldMs": None}),
                    ("release", "ACK %d " + BOX, {"result": "acked"}),
                    ("tap", "NACK %d no_link", {"result": "skipped", "reason": "host not connected"}))):
                fake.send("KEY %d %s\t6\t\tHome\tHomeKey" % (own + n, action))
                fake.send(reply % (own + n))
                got = ev.take(1)
                check(len(got) == 1 and has(got[0], origin="bt_remote", button="HomeKey", device="6", deviceName="Box",
                                            command="Home", transport="bt", action=action, **want),
                      "a key hub_btstack sent itself: %s" % action, got)
            fake.send("KEY %d tap\t6\t\tHome\tHomeKey" % (own + 9))
            fake.send("KEY %d none" % (own + 9))
            fake.send("KEY %d tap\t6\t\tNoSuch\tHomeKey" % (own + 10))
            fake.send("ACK %d %s" % (own + 10, BOX))
            fake.send("KEY 12 tap\t6\t\tHome\tHomeKey")
            got = ev.take(1, 2.2)
            check(got == [], "one that went another way, an unknown command or an id of hub_daemon's: no event", got)
    finally:
        fake.close()
        web.shutdown()
        for s in socks:
            s.close()


def home_assistant(tmp):
    print("[-] Home Assistant")
    T.PORT = PORT
    with HubHarness(port=PORT, host=T.HOST, env={"HARMONY_TEST_HA_TIMEOUT_MS": str(T.TIMEOUT_MS)},
                    extra_config_files={"users.json": T.USERS}) as hub:
        _, r = T.call("POST", "/api/auth/token", {"username": "admin", "password": "secret123"})
        session = r["access_token"]
        _, r = T.call("POST", "/api/auth/tokens", {"name": "ha-bridge", "role": "admin"}, session)
        T.call("POST", "/api/settings", {"dry_run": False}, session)
        br = T.FakeBridge(r["token"])
        ack = br.catalog([T.LIGHTS])
        lights = ack["devices"][0]["deviceId"]
        br.start()
        ev = Events(hub.ws("/ws?token=" + r["token"]))
        for name, body, want in (
                ("ok: acked, with its value", {"command": "Brightness", "value": 0.6}, {"result": "acked", "value": 0.6}),
                ("an error: failed with it", {"command": "Fail"},
                 {"result": "failed", "reason": "Entity light.living is unavailable"}),
                ("no answer: sent, the reason says so", {"command": "Slow1"},
                 {"result": "sent", "reason": "Home Assistant did not answer"}),
                ("a value out of range: failed", {"command": "Brightness", "value": 1.5},
                 {"result": "failed", "reason": "value out of range"})):
            T.call("POST", "/api/ir-send", dict(body, deviceId=lights), session)
            got = ev.take(1)
            check(len(got) == 1 and has(got[0], transport="ha", device=lights, origin="api", **want), name, got)
        br.stop()
        br.ws.close()
        time.sleep(0.5)
        T.call("POST", "/api/ir-send", {"deviceId": lights, "command": "PowerOn"}, session)
        got = ev.take(1)
        check(len(got) == 1 and has(got[0], result="failed", reason="Home Assistant not connected"), "no bridge: failed", got)


def main():
    tmp = tempfile.mkdtemp(prefix="dc_", dir="/tmp")
    cfg = config_dir()
    try:
        sources(cfg, tmp)
        results(cfg, tmp)
        home_assistant(tmp)
    finally:
        shutil.rmtree(cfg, ignore_errors=True)
        shutil.rmtree(tmp, ignore_errors=True)
    print("[%s] device_command: %d failed" % ("FAIL" if failed else "PASS", failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
