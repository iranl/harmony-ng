#!/usr/bin/env python3
"""
A text the Hub cuts to a byte limit is cut on a UTF-8 character boundary: a character that does
not fit whole is left out, never split (docs/API.md 1.9, 3, 10, 11.3). A split character made the
stored configuration and the answers invalid UTF-8, and a browser closes a WebSocket that gets a
text frame that is not valid UTF-8.

 1  device, manufacturer, model and activity names (255 bytes) and command names (127 bytes),
    at load and at save: the stored file and /api/inventory are valid UTF-8; a command saved with
    a longer name is still sent by that name (/api/ir-send and /api/device-net-test cut it the
    same way)
 2  the Help answer names a device by its whole name (it was cut to 127 bytes)
 3  the request id of a WebSocket reply (64 bytes): an ack, a refused ha_catalog and the
    snapshot of get_snapshot; and the id the MQTT command channel recovers from a malformed
    request (a well-formed MQTT request gets its id back whole)
 4  a token name (63 bytes) and the Hub name (63 bytes)
 5  a device name copied to 63 bytes for a command (the MQTT topic of an MQTT-type device, also a
    plugin's datagram and an HTTP or TCP template) and activity names copied to 63 bytes for the
    Home Assistant discovery
 6  names in activity progress, the activity plan and button events: an activity step's command
    name (79 bytes) and a step's description (127 bytes, "Power on <device name>"), the
    command name of a step (63 bytes), the description of POST /api/activity-progress (127
    bytes), and a command name sent with send_command on the WebSocket and on MQTT (63 bytes),
    each to an MQTT-type device (it takes any command name: its topic and its button event)
 7  a Bluetooth device whose reconnect trigger names a device by a name with a 2-byte character
    across byte 63: both names are cut the same way (63 bytes), so the trigger still fires
A name an older firmware already stored with a split character at the limit loses it at load.

Every check reads the raw bytes and decodes them strictly (the harness decodes with replacement,
which would hide a split character).
"""

import http.client
import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG, WsClient, source_address_for  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

PORT = 9417
BASE = "harmony/hub"
HOST = "127.0.0.2"
USERS = {
    "auth_enabled": True,
    "users": [{"username": "admin", "password": "secret123", "role": "admin"}],
}
failed = 0

# (sent, kept): a 2, 3 and 4 byte character across the limit, and one that ends on it
DEV_NAMES = [
    ("a" * 254 + "é", "a" * 254),
    ("a" * 253 + "€", "a" * 253),
    ("a" * 252 + "😀", "a" * 252),
    ("a" * 253 + "é", "a" * 253 + "é"),
]
CMD_NAMES = [
    ("b" * 126 + "é", "b" * 126),
    ("b" * 125 + "€", "b" * 125),
    ("b" * 124 + "😀x", "b" * 124),
    ("b" * 125 + "é", "b" * 125 + "é"),
]


# an activity step to the MQTT-type device 33: its name and the step's command name are longer
# than the step and description buffers, with a 2-byte character across each limit
STEP_DEV = "x" + "é" * 69
STEP_CMD = "PP" + "é" * 40
# device 32, named by the reconnect trigger of the Bluetooth device 40 (device 41 names it by id)
TRIG_DEV = "x" * 62 + "é" + "yz"


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def strict(data):
    """data decoded as UTF-8, or None when it is not valid UTF-8"""
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return None


def raw_http(hub, method, path, payload=None, headers=None):
    """(status, raw body bytes)"""
    conn = http.client.HTTPConnection(hub.host, hub.port, timeout=5, source_address=source_address_for(hub.host))
    hdrs = {"Content-Type": "application/json"}
    hdrs.update(headers or {})
    conn.request(method, path, body=json.dumps(payload).encode("utf-8") if payload is not None else None, headers=hdrs)
    r = conn.getresponse()
    body = r.read()
    conn.close()
    return r.status, body


def strict_json(data, what):
    text = strict(data)
    check(text is not None, "%s is valid UTF-8" % what, repr(data[-40:]))
    try:
        return json.loads(text) if text is not None else None
    except ValueError:
        check(False, "%s is JSON" % what, repr(data[:80]))
        return None


def show(s):
    return "%d bytes, ends %r" % (len(s.encode("utf-8", "surrogatepass")), s[-3:]) if isinstance(s, str) else repr(s)


def saved_devices(hub):
    with open(os.path.join(hub.data_dir, "config", "devices.json"), "rb") as f:
        return strict_json(f.read(), "saved devices.json")


def test_names(hub, cfg_dev0):
    print("[-] 1  names cut on a character at load")
    st, body = raw_http(hub, "GET", "/api/inventory")
    inv = strict_json(body, "/api/inventory")
    devs = inv.get("devices", []) if isinstance(inv, dict) else []
    d0 = next((d for d in devs if str(d.get("id")) == cfg_dev0), {})
    check(d0.get("name") == "é" * 127, "device name of 130 'é' listed as 127", show(d0.get("name")))
    check(d0.get("manufacturer") == "a" * 252, "manufacturer with a 4-byte character on the limit", show(d0.get("manufacturer")))
    names = [c.get("name") if isinstance(c, dict) else c for c in d0.get("commands", [])]
    check("c" * 126 in names, "command name with a 2-byte character on the limit", str([show(n) for n in names[:3]]))
    check(d0.get("model") == "m" * 254, "a stored model of 254 'm' and a split character loses the byte", show(d0.get("model")))
    check("k" * 126 in names, "a stored command name of 126 'k' and a split character loses the byte",
          str([show(n) for n in names[:3]]))
    st, body = raw_http(hub, "GET", "/api/activities")
    acts = strict_json(body, "/api/activities")
    alist = acts.get("activities", acts) if isinstance(acts, dict) else acts
    anames = [a.get("name") for a in alist] if isinstance(alist, list) else []
    check("ü" * 127 in anames, "activity name of 130 'ü' listed as 127", str([show(n) for n in anames]))

    print("[-] 1  names cut on a character at save")
    ids = []
    for sent, kept in DEV_NAMES:
        st, r = hub.http_post("/api/device-save", {"name": sent, "manufacturer": sent, "model": sent,
                                                    "type": "IR", "commands": []})
        ids.append(str(r.get("deviceId")) if isinstance(r, dict) else "")
        check(st == 200 and ids[-1], "device %s saved" % show(sent), "%s %s" % (st, r))
    saved = saved_devices(hub) or {"devices": []}
    by_id = {str(d.get("id")): d for d in saved.get("devices", [])}
    for (sent, kept), did in zip(DEV_NAMES, ids):
        d = by_id.get(did, {})
        check(d.get("name") == kept and d.get("manufacturer") == kept and d.get("model") == kept,
              "device %s stored as %s" % (show(sent), show(kept)),
              "name %s, manufacturer %s, model %s" % (show(d.get("name")), show(d.get("manufacturer")), show(d.get("model"))))
    raw = "0000 006D 0000 0002 0157 00AB 0015 0040"
    st, r = hub.http_post("/api/commands-batch", {"deviceId": ids[0], "commands": [{"name": s, "raw": raw}
                                                                                for s, _ in CMD_NAMES]})
    check(st == 200, "commands-batch accepted", "%s %s" % (st, r))
    saved = saved_devices(hub) or {"devices": []}
    d = next((x for x in saved.get("devices", []) if str(x.get("id")) == ids[0]), {})
    snames = [c.get("name") for c in d.get("commands", [])]
    for sent, kept in CMD_NAMES:
        check(kept in snames, "command %s stored as %s" % (show(sent), show(kept)), str([show(n) for n in snames]))
    st, body = raw_http(hub, "GET", "/api/inventory")
    strict_json(body, "/api/inventory after the saves")
    # /api/ir-send cuts the name it is given as the sanitizer cut it: the name as saved still sends
    for sent, kept in CMD_NAMES:
        st, r = hub.http_post("/api/ir-send", {"deviceId": ids[0], "command": sent})
        check(st == 200, "command %s sent by the name it was saved with" % show(sent), "%s %s" % (st, str(r)[-80:]))
    # /api/device-net-test cuts it the same way: the HTTP device 31 has a command saved as 126 'a'
    # plus 'é' (126 'a' at load). Our device has no usable address: the answer after the lookup.
    st, r = hub.http_post("/api/device-net-test", {"id": "31", "command": "a" * 126 + "é"}, timeout=15)
    check(st == 200 and "no command" not in str(r), "/api/device-net-test finds the command by the name it was saved with",
          "%s %s" % (st, str(r)[-80:]))


def test_help_answer(hub):
    print("[-] 2  the Help answer names the device whole")
    st, _ = hub.http_post("/api/activity", {"activity": "11"})
    end = time.time() + 10
    while time.time() < end:
        st, s = hub.http_get("/api/activity")
        if isinstance(s, dict) and str(s.get("activity")) == "11" and s.get("state") == 2 and not s.get("busy"):
            break
        time.sleep(0.05)
    st, body = raw_http(hub, "POST", "/api/activity/help", {"activity": "11"})
    r = strict_json(body, "the Help answer")
    tds = (r or {}).get("toggleDevices") or []
    d2 = next((d for d in tds if str(d.get("id")) == "2"), {})
    check(d2.get("name") == "ö" * 127, "device 2 named whole (127 'ö', 254 bytes)", "%s %s" % (st, show(d2.get("name"))))
    hub.http_post("/api/poweroff", {})


def ws_ack_id(ws, req):
    ws.send_json(req)
    end = time.time() + 5
    while time.time() < end:
        fr = ws.recv_frame(end - time.time())
        if fr is None:
            break
        op, data = fr
        if op != 0x1:
            continue
        text = strict(data)
        if text is None:
            return None, data
        msg = json.loads(text)
        if msg.get("type") == "ack" and msg.get("action") == req["action"]:
            return msg, data
    return {}, b""


def test_ws_ack(hub):
    print("[-] 3  the request id of a WebSocket ack")
    ws = hub.ws()
    time.sleep(0.2)
    ws.drain(0.3)
    cases = [
        ("a" * 63 + "é", "a" * 63),
        ("a" * 62 + "€", "a" * 62),
        ("a" * 61 + "😀", "a" * 61),
        ("é" * 40, "é" * 32),
        ("a" * 62 + "é", "a" * 62 + "é"),
    ]
    for sent, kept in cases:
        msg, data = ws_ack_id(ws, {"action": "no_such_action", "id": sent})
        check(msg is not None, "ack for id %s is valid UTF-8" % show(sent), repr(data[-60:]))
        check(isinstance(msg, dict) and msg.get("id") == kept, "id %s answered as %s" % (show(sent), show(kept)),
              show((msg or {}).get("id")))
    sent = "a" * 63 + "é" + "b" * 5
    ws.drain(0.3)
    ws.send_json({"action": "get_snapshot", "id": sent})
    raws, msgs = ws_frames(ws, 5, lambda m: m.get("type") == "snapshot" and "id" in m)
    check_frames(raws, "get_snapshot")
    snap = next((m for m in msgs if m and m.get("type") == "snapshot" and "id" in m), {})
    check(snap.get("id") == "a" * 63, "get_snapshot answers the id %s as 63 bytes" % show(sent), show(snap.get("id")))
    ws.close()


def ws_frames(ws, secs, until=None):
    """(raw text frames, decoded messages) for secs, or until until(msg) is true"""
    raws, msgs = [], []
    end = time.time() + secs
    while time.time() < end:
        fr = ws.recv_frame(max(0.05, end - time.time()))
        if fr is None:
            break
        op, data = fr
        if op != 0x1:
            continue
        raws.append(data)
        text = strict(data)
        msg = json.loads(text) if text is not None else None
        msgs.append(msg)
        if msg is not None and until and until(msg):
            break
    return raws, msgs


def check_frames(raws, what):
    bad = [r for r in raws if strict(r) is None]
    check(raws and not bad, "%s: %d text frames, all valid UTF-8" % (what, len(raws)), repr(bad[0][-80:]) if bad else "no frames")


def wait_idle(hub, secs=10):
    end = time.time() + secs
    while time.time() < end:
        st, s = hub.http_get("/api/activity")
        if isinstance(s, dict) and not s.get("busy") and s.get("state") in (0, 2):
            return s
        time.sleep(0.05)
    return None


def test_progress(hub):
    print("[-] 6  activity progress, the activity plan and button events")
    wait_idle(hub)
    hub.http_post("/api/poweroff", {})
    wait_idle(hub)
    on_desc = "Power on " + "x" + "é" * 58  # 126 bytes: the description holds 127
    step_desc = "Starting: PP" + "é" * 38  # the step keeps 79 bytes of its command name
    step_cmd = "PP" + "é" * 30  # a step to a device keeps 63
    st, body = raw_http(hub, "POST", "/api/activity", {"activity": "11", "dry_run": True})
    plan = strict_json(body, "the plan of activity 11")
    steps = [s for s in (plan or {}).get("steps", []) if str(s.get("deviceId")) == "33"]
    descs = [s.get("description") for s in steps]
    check(on_desc in descs, "the plan describes powering device 33 on as %s" % show(on_desc), str([show(d) for d in descs]))
    check(step_desc in descs, "the plan describes its step as %s" % show(step_desc), str([show(d) for d in descs]))
    check(step_cmd in [s.get("command") for s in steps], "the plan names the step's command %s" % show(step_cmd),
          str([show(s.get("command")) for s in steps]))

    ws = hub.ws()
    time.sleep(0.2)
    ws.drain(0.3)
    hub.http_post("/api/activity", {"activity": "11"})
    raws, msgs = ws_frames(ws, 15, lambda m: m.get("type") == "activity_progress" and m.get("desc") == "Transition completed")
    check_frames(raws, "starting activity 11")
    pdescs = [m.get("desc") for m in msgs if m and m.get("type") == "activity_progress"]
    check(on_desc in pdescs and step_desc in pdescs, "activity_progress describes both steps of device 33",
          str([show(d) for d in pdescs]))
    buttons = [m.get("button") for m in msgs if m and m.get("type") == "button" and str(m.get("deviceId")) == "33"]
    check(step_cmd in buttons, "the step's button event names %s" % show(step_cmd), str([show(b) for b in buttons]))

    # a progress report a client sends: its description is kept to 127 bytes
    ws.drain(0.3)
    st, _ = hub.http_post("/api/activity-progress", {"activity": "11", "desc": "d" * 126 + "é"})
    raws, msgs = ws_frames(ws, 3, lambda m: m.get("type") == "activity_progress")
    check_frames(raws, "POST /api/activity-progress")
    pdescs = [m.get("desc") for m in msgs if m and m.get("type") == "activity_progress"]
    check(st == 200 and "d" * 126 in pdescs, "a reported description of 126 'd' and 'é' sent as 126 'd'",
          "%s %s" % (st, [show(d) for d in pdescs]))

    # send_command on the WebSocket: a command name and a list
    for req, want in (({"command": "a" * 62 + "é" + "zz"}, "a" * 62), ({"command": ["b" * 62 + "é"]}, "b" * 62)):
        ws.drain(0.3)
        req = dict(req, action="send_command", deviceId="30", id="s")
        ws.send_json(req)
        raws, msgs = ws_frames(ws, 3, lambda m: m.get("type") == "button")
        check_frames(raws, "send_command %s" % ("list" if isinstance(req["command"], list) else "name"))
        buttons = [m.get("button") for m in msgs if m and m.get("type") == "button"]
        check(want in buttons, "send_command of %s gives the button %s" % (show(req["command"] if isinstance(req["command"], str) else req["command"][0]), show(want)),
              str([show(b) for b in buttons]))
    ws.close()
    hub.http_post("/api/poweroff", {})
    wait_idle(hub)


def test_bt_trigger(hub, log):
    print("[-] 7  a Bluetooth reconnect trigger that names a device by a long name")
    st, _ = hub.http_post("/api/system-action", {"action": "log_level", "logLevel": 2})
    check(st == 200, "developer log level")
    hub.http_post("/api/activity", {"activity": "11"})
    s = wait_idle(hub)
    check(isinstance(s, dict) and str(s.get("activity")) == "11", "activity 11 runs", str(s))
    with open(log, "rb") as f:
        before = f.read()
    st, r = hub.http_post("/api/ir-send", {"deviceId": "32", "command": "Home"})
    check(st == 200, "Home sent to device 32", "%s %s" % (st, r))
    time.sleep(0.5)
    with open(log, "rb") as f:
        new = f.read()[len(before):]
    lines = [l for l in new.splitlines() if b"BT reconnect trigger" in l]
    check(any(b"device='BT Ctl'" in l for l in lines), "the trigger by id fires (control)", repr(lines))
    check(any(b"device='BT Box'" in l for l in lines), "the trigger by the name %s fires" % show(TRIG_DEV), repr(lines))
    hub.http_post("/api/poweroff", {})
    wait_idle(hub)


def test_auth_names(hub):
    print("[-] 4  token name and Hub name")
    st, login = hub.http_post("/api/auth/token", {"username": "admin", "password": "secret123"})
    session = login.get("access_token") if isinstance(login, dict) else None
    check(st == 200 and session, "admin logs in", "%s %s" % (st, login))
    auth = {"Authorization": "Bearer %s" % session}
    st, body = raw_http(hub, "POST", "/api/auth/tokens", {"name": "t" * 62 + "é", "role": "user"}, headers=auth)
    r = strict_json(body, "the token creation answer")
    check(st in (200, 201) and (r or {}).get("name") == "t" * 62, "token name cut to 62 bytes", "%s %s" % (st, show((r or {}).get("name"))))
    st, body = raw_http(hub, "GET", "/api/auth/tokens", headers=auth)
    r = strict_json(body, "the token list")
    names = [t.get("name") for t in (r or {}).get("tokens", [])]
    check("t" * 62 in names, "token listed with the cut name", str([show(n) for n in names]))

    # a user token may not send a catalog: the refusal is ha_bridge's own ack (12.2)
    st, r = hub.http_post("/api/auth/tokens", {"name": "ws", "role": "user"}, headers=auth)
    user_pat = r.get("token") if isinstance(r, dict) else None
    check(st in (200, 201) and user_pat, "user token for the WebSocket", "%s %s" % (st, r))
    ws = WsClient(hub.host, hub.port, "/ws?token=%s" % user_pat)
    time.sleep(0.2)
    ws.drain(0.3)
    msg, data = ws_ack_id(ws, {"action": "ha_catalog", "id": "a" * 63 + "é", "devices": []})
    check(msg is not None, "ha_catalog refusal is valid UTF-8", repr(data[-80:]))
    check(isinstance(msg, dict) and msg.get("code") == 403 and msg.get("id") == "a" * 63,
          "ha_catalog refusal answers the id as 63 bytes", "%s %s" % ((msg or {}).get("code"), show((msg or {}).get("id"))))
    ws.close()

    # settings.json holds a name an older cut split (63 bytes, the last a first byte): healed at load
    st, body = raw_http(hub, "GET", "/api/settings", headers=auth)
    r = strict_json(body, "GET /api/settings with a split stored name")
    check((r or {}).get("hub_name") == "h" * 62, "stored Hub name of 62 'h' and a split character read as 62 bytes",
          "%s %s" % (st, show((r or {}).get("hub_name"))))
    st, body = raw_http(hub, "POST", "/api/settings", {"hub_name": "h" * 61 + "€"}, headers=auth)
    strict_json(body, "the settings answer")
    st, body = raw_http(hub, "GET", "/api/settings", headers=auth)
    r = strict_json(body, "GET /api/settings")
    check((r or {}).get("hub_name") == "h" * 61, "Hub name cut to 61 bytes", "%s %s" % (st, show((r or {}).get("hub_name"))))


def test_mqtt(cfg):
    print("[-] 3  the id the MQTT command channel recovers from a malformed request")
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "harmony-test", "discoveryPrefix": "homeassistant", "haDiscovery": True}
    disc = "homeassistant/select/harmony-test_activity/config"
    with HubHarness(port=PORT + 2, config_dir=cfg, env={"HARMONY_MQTT_LIVE": "1"},
                    extra_data_files={"mqtt.json": mqtt_cfg}) as hub:
        deadline = time.time() + 10
        while time.time() < deadline and (broker.retained.get(BASE + "/status") != b"online" or disc not in broker.retained):
            time.sleep(0.1)
        check(broker.retained.get(BASE + "/status") == b"online", "the Hub is connected to the broker")
        cmd = MockClient("127.0.0.1", broker.port, "commander")
        cmd.subscribe(BASE + "/cmd/response")
        for sent, kept in (("a" * 63 + "é", "a" * 63), ("a" * 61 + "😀", "a" * 61), ("a" * 62 + "é", "a" * 62 + "é")):
            cmd.drain()
            cmd.publish(BASE + "/cmd", ('{"id":"%s","action":"ping",' % sent).encode("utf-8"), qos=1)
            m = cmd.wait_for(BASE + "/cmd/response", 5)
            payload = m[1] if m else b""
            r = strict_json(payload, "the answer to a malformed request with id %s" % show(sent)) if m else None
            check(isinstance(r, dict) and r.get("code") == 400 and r.get("id") == kept,
                  "malformed request id %s answered as %s" % (show(sent), show(kept)), show((r or {}).get("id")))
        # a well-formed request gets its id back whole (docs/API.md 8.1)
        sent = "a" * 63 + "é" + "b" * 5
        for action in ("ping", "get_snapshot"):
            cmd.drain()
            cmd.publish(BASE + "/cmd", json.dumps({"id": sent, "action": action}, ensure_ascii=False).encode("utf-8"), qos=1)
            m = cmd.wait_for(BASE + "/cmd/response", 5)
            r = strict_json(m[1], "the answer to %s with id %s" % (action, show(sent))) if m else None
            check(isinstance(r, dict) and r.get("id") == sent, "MQTT %s answers the id %s whole" % (action, show(sent)),
                  show((r or {}).get("id")))

        print("[-] 5  names copied to 63 bytes: Home Assistant discovery and an MQTT device's topic")
        r = strict_json(broker.retained.get(disc) or b"", "the activity select discovery payload")
        opts = (r or {}).get("options") or []
        check("ü" * 31 in opts, "activity of 127 'ü' offered as 31 'ü' (62 bytes)", str([show(o) for o in opts]))
        # read on the broker: mock_mqtt.py forwards a topic that is not ASCII with a wrong length
        st, r = hub.http_post("/api/ir-send", {"deviceId": "30", "command": "PowerToggle"}, timeout=5)
        check(st == 200, "command to the MQTT device of 40 'é' accepted", "%s %s" % (st, r))
        prefix = BASE + "/button/"
        deadline = time.time() + 5
        topics = []
        while time.time() < deadline and not topics:
            with broker.lock:
                topics = [t for (t, _p, _r, _q) in broker.log if t.startswith(prefix)]
            time.sleep(0.05)
        want = prefix + "é" * 31 + "/PowerToggle"
        check(topics and topics[0] == want, "its topic names it as 31 'é' (62 bytes)", repr(topics[:1]))

        print("[-] 6  a command name sent on MQTT to an MQTT-type device")
        for n, (cmdv, want) in enumerate(((("c" * 62 + "é" + "zz"), "c" * 62), (["d" * 62 + "é"], "d" * 62))):
            cmd.publish(BASE + "/send_command", json.dumps({"device": "30", "command": cmdv}, ensure_ascii=False).encode("utf-8"), qos=1)
            want_t = prefix + "é" * 31 + "/" + want
            deadline = time.time() + 5
            topics = []
            while time.time() < deadline and want_t not in topics:
                with broker.lock:
                    topics = [t for (t, _p, _r, _q) in broker.log if t.startswith(prefix)]
                time.sleep(0.05)
            check(want_t in topics, "MQTT send_command %s: the topic ends in %s" % ("list" if n else "name", show(want)),
                  repr([t[-12:] for t in topics]))
        cmd.close()
    broker.close()


def main():
    cfg = tempfile.mkdtemp(prefix="utf8_cuts_")
    for f in os.listdir(SAMPLE_CONFIG):
        shutil.copy(os.path.join(SAMPLE_CONFIG, f), cfg)
    with open(os.path.join(cfg, "devices.json")) as f:
        devs = json.load(f)
    d0 = devs["devices"][0]
    d0["name"] = "é" * 130
    d0["manufacturer"] = "a" * 252 + "😀"
    d0["commands"][0]["name"] = "c" * 126 + "é"
    d0["model"] = "@HEALDEV@"
    d0["commands"][1]["name"] = "@HEALCMD@"
    devs["devices"].append({"id": "30", "name": "é" * 40, "type": "MQTT", "mqttEnabled": True,
                            "commands": [{"name": "PowerToggle"}]})
    devs["devices"].append({"id": "31", "name": "Lamp", "type": "HTTP", "netHost": "127.0.0.1", "netPort": 9,
                            "commands": [{"name": "a" * 126 + "é", "httpPath": "/on"}]})
    devs["devices"].append({"id": "32", "name": TRIG_DEV, "type": "IR",
                            "commands": [{"name": "Home", "raw": "0000 006D 0000 0002 0157 00AB 0015 0040"}]})
    for did, trig in (("40", TRIG_DEV), ("41", "32")):
        devs["devices"].append({"id": did, "name": "BT Box" if did == "40" else "BT Ctl", "type": "BT",
                                "bdaddr": "AA:BB:CC:DD:EE:%s" % did, "btAutoReconnect": 1, "btTriggerDeviceId": trig,
                                "btTriggerCommandName": "Home", "commands": [{"name": "Select", "keyCode": "HID:0x07:0x28"}]})
    devs["devices"].append({"id": "33", "name": STEP_DEV, "type": "MQTT", "mqttEnabled": True,
                            "commands": [{"name": "PowerToggle"}]})
    for d in devs["devices"]:
        if str(d.get("id")) == "2":
            d["name"] = "ö" * 127
    # names an older firmware stored split at the limit: the first byte of a character alone
    text = json.dumps(devs, ensure_ascii=False).encode("utf-8")
    text = text.replace(b"@HEALDEV@", b"m" * 254 + b"\xc3").replace(b"@HEALCMD@", b"k" * 126 + b"\xc3")
    with open(os.path.join(cfg, "devices.json"), "wb") as f:
        f.write(text)
    with open(os.path.join(cfg, "settings.json"), "wb") as f:
        f.write(b'{"hub_name": "' + b"h" * 62 + b'\xc3", "timezone": "UTC"}')
    with open(os.path.join(cfg, "activities.json")) as f:
        acts = json.load(f)
    acts["activities"][0]["name"] = "ü" * 130
    a11 = next(a for a in acts["activities"] if str(a.get("id")) == "11")
    a11["startSequence"].insert(1, {"type": "Command", "deviceId": "33", "command": STEP_CMD, "delay": 0})
    with open(os.path.join(cfg, "activities.json"), "w") as f:
        json.dump(acts, f, ensure_ascii=False)

    log = os.path.join(cfg, "hub.log")
    with HubHarness(port=PORT, config_dir=cfg, log_path=log) as hub:
        test_names(hub, str(d0.get("id")))
        test_help_answer(hub)
        test_ws_ack(hub)
        test_progress(hub)
        test_bt_trigger(hub, log)
    with HubHarness(port=PORT + 1, host=HOST, config_dir=cfg, extra_config_files={"users.json": USERS}) as hub:
        test_auth_names(hub)
    test_mqtt(cfg)
    shutil.rmtree(cfg, ignore_errors=True)
    if failed:
        print("[-] %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] all checks passed")


if __name__ == "__main__":
    main()
