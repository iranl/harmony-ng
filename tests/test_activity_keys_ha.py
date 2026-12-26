#!/usr/bin/env python3
"""
Activity keys and favorites bound to a Home Assistant device (docs/API.md 4.12, 4.13, 12.4), with
a fake hub_rf (as in tests/test_activity_keys_api.py) and the fake bridge of
tests/test_ha_transport.py.

1. REST: POST /api/activity-key answers at handover (the command reached the bridge), with what
   the key resolved to; the bridge gets the command with origin api.
2. WebSocket: the ack of activity_key and favorite waits for the bridge's result, keeps the
   action's name, msgId and the resolved fields; a failed result is ok false with reason failed.
3. MQTT <base>/cmd with a broker login: the cmd_response of activity_key keeps the action's name,
   the id and the resolved fields, after the bridge's result; a failed result has reason failed.
The daemon runs on port 9653, the fake hub_rf on 9654.
"""

import http.server
import json
import os
import shutil
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_ha_transport as T  # noqa: E402
from hub_harness import HubHarness  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

T.PORT = 9653
T.LEGACY_PORT = 18094
RF_PORT = 9654
BASE = "harmony/hakeys"
LIGHT = {"key": "light.keys", "name": "Keys light", "group": "light", "state": True, "commands": [
    T.cmd("on", "PowerOn", cls="power_on"),
    T.cmd("fail", "Broken"),
    T.cmd("level", "Level", "slider", stateField="level", by=True)]}
ha_dev = {"id": ""}   # the device id the catalog gave the light
rf_keyruns = [0]      # the key-run requests hub_rf got
failed = 0
call = T.call


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def key_answer(body):
    """What hub_rf answers POST /api/rf/key-run: keys and a favorite bound to the light"""
    if "label" in body:
        if body["label"].lower() == "lamp":
            return {"ok": True, "kind": "command", "deviceId": ha_dev["id"], "command": "PowerOn"}
        if body["label"].lower() == "dim":
            return {"ok": True, "kind": "command", "deviceId": ha_dev["id"], "command": "Level", "by": -5}
        return {"ok": False, "reason": "unknown_favorite"}
    b = body.get("button")
    if b == "Red":
        return {"ok": True, "kind": "command", "deviceId": ha_dev["id"], "command": "PowerOn"}
    if b == "Blue":
        return {"ok": True, "kind": "command", "deviceId": ha_dev["id"], "command": "Broken"}
    if b == "Green":
        return {"ok": True, "kind": "command", "deviceId": ha_dev["id"], "command": "Level", "by": 5}
    return {"ok": False, "reason": "unbound"}


class FakeRf(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n) if n else b""
        try:
            body = json.loads(raw) if raw else {}
        except ValueError:
            body = {}
        if self.path == "/api/rf/key-run":
            rf_keyruns[0] += 1
        out = key_answer(body) if self.path == "/api/rf/key-run" else {"ok": True}
        data = json.dumps(out).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        data = json.dumps({"ok": True, "slots": []}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args):
        pass


def keyed(r, button=None):
    """the resolved fields of an ack or reply for the light"""
    return (r or {}).get("kind") == "command" and r.get("deviceId") == ha_dev["id"] and r.get("slot") == 1 \
        and (button is None or r.get("button") == button)


def main():
    tmp = tempfile.mkdtemp(prefix="activity_keys_ha_")
    log = os.path.join(tmp, "hub.log")
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "hakeys", "haDiscovery": False, "username": "hub", "password": "pw"}
    rf = http.server.ThreadingHTTPServer(("127.0.0.1", RF_PORT), FakeRf)
    rf.daemon_threads = True
    threading.Thread(target=rf.serve_forever, daemon=True).start()

    print("[-] activity keys bound to a Home Assistant device")
    with HubHarness(port=T.PORT, host=T.HOST, log_path=log,
                    env={"HARMONY_MQTT_LIVE": "1", "HARMONY_TEST_HA_TIMEOUT_MS": str(T.TIMEOUT_MS),
                         "HARMONY_TEST_RF_PORT": str(RF_PORT)},
                    args=["--legacy-port", str(T.LEGACY_PORT), "--ssdp-port", "0"],
                    extra_config_files={"users.json": T.USERS, "settings.json": T.settings_legacy()},
                    extra_data_files={"mqtt.json": mqtt_cfg},
                    extra_root_files={"luaworks/provision/preferences": {"remoteId": T.REMOTE_ID, "accountId": 42}}):
        st, r = call("POST", "/api/auth/token", {"username": "admin", "password": "secret123"})
        session = r.get("access_token") if isinstance(r, dict) else None
        st, r = call("POST", "/api/auth/tokens", {"name": "ha-bridge", "role": "admin"}, session)
        admin_tok = r.get("token") if isinstance(r, dict) else None
        check(session and admin_tok, "session and admin token", str(r))

        br = T.FakeBridge(admin_tok)
        ack = br.catalog([LIGHT])
        ha_dev["id"] = ((ack or {}).get("devices") or [{}])[0].get("deviceId") or ""
        check(ack and ack.get("ok") is True and ha_dev["id"], "catalog accepted", str(ack)[:300])
        br.start()

        # ---- 1 REST: answered at handover
        m = br.mark()
        st, r = call("POST", "/api/activity-key", {"button": "Red"}, session)
        got = br.wait_cmds(m, 1)
        check(st == 200 and (r or {}).get("ok") is True and keyed(r, "Red") and r.get("command") == "PowerOn",
              "REST: a key bound to the light answers ok with what it resolved to", "%s %s" % (st, r))
        check([(x.get("commandKey"), x.get("origin")) for x in got] == [("on", "api")],
              "REST: the bridge gets the command, origin api", str(got))
        time.sleep(0.3)
        m = br.mark()
        st, r = call("POST", "/api/favorite", {"label": "LAMP"}, session)
        got = br.wait_cmds(m, 1)
        check(st == 200 and (r or {}).get("ok") is True and r.get("label") == "LAMP" and r.get("deviceId") == ha_dev["id"]
              and [x.get("commandKey") for x in got] == ["on"],
              "REST: a favorite bound to the light is sent", "%s %s %s" % (st, r, got))
        time.sleep(0.3)

        # ---- 2 WebSocket: the ack waits for the bridge's result
        ws = T.WsCaller(admin_tok)
        m = br.mark()
        a, _ = ws.ask({"action": "activity_key", "button": "Red"})
        got = br.since(m)
        check(a and a.get("action") == "activity_key" and a.get("ok") is True and keyed(a, "Red")
              and [x.get("commandKey") for x in got] == ["on"],
              "WebSocket: activity_key acked as activity_key after the result, with the resolved fields",
              "%s %s" % (a, got))
        time.sleep(0.3)
        a, _ = ws.ask({"action": "activity_key", "button": "Blue"})
        check(a and a.get("action") == "activity_key" and a.get("ok") is False and a.get("reason") == "failed"
              and keyed(a, "Blue") and a.get("command") == "Broken",
              "WebSocket: a failed result is ok false, reason failed, the fields kept", str(a))
        time.sleep(0.3)
        a, _ = ws.ask({"action": "favorite", "label": "lamp"})
        check(a and a.get("action") == "favorite" and a.get("ok") is True and a.get("label") == "lamp"
              and a.get("deviceId") == ha_dev["id"],
              "WebSocket: a favorite on the light acked as favorite", str(a))
        time.sleep(0.3)
        # a key and a favorite that change the light's level by a step (12.4 "Steps")
        for ask, by in (({"action": "activity_key", "button": "Green"}, 5), ({"action": "favorite", "label": "dim"}, -5)):
            m = br.mark()
            a, _ = ws.ask(ask)
            got = br.since(m)
            check(a and a.get("ok") is True and [(x.get("commandKey"), x.get("by"), "value" in x) for x in got]
                  == [("level", by, False)], "WebSocket: %s sends its by" % ask["action"], "%s %s" % (a, got))
        for more in ({"command": ["Level", "Level"]}, {"repeat": 3}, {"hold_secs": 1}):
            m = br.mark()
            a, _ = ws.ask(dict({"action": "send_command", "deviceId": ha_dev["id"], "command": "Level", "by": 5}, **more))
            check(a and a.get("ok") is False and "by takes a single command" in json.dumps(a) and not br.since(m),
                  "WebSocket: a by with %s is refused" % sorted(more)[0], str(a))
        ws.close()
        time.sleep(0.3)

        # ---- 3 MQTT <base>/cmd with a broker login
        cmdc = MockClient("127.0.0.1", broker.port, "keys-commander")
        cmdc.subscribe(BASE + "/cmd/response")
        time.sleep(0.5)
        m = br.mark()
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "activity_key", "button": "Red", "id": "k1"}), qos=1)
        mm = cmdc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"k1"' in p)
        resp = json.loads(mm[1]) if mm else {}
        got = br.wait_cmds(m, 1)
        check(resp.get("action") == "activity_key" and resp.get("ok") is True and keyed(resp, "Red")
              and [(x.get("commandKey"), x.get("origin")) for x in got] == [("on", "mqtt")],
              "MQTT: cmd_response named activity_key, the fields kept, the bridge gets origin mqtt",
              "%s %s" % (resp, got))
        time.sleep(0.3)
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "activity_key", "button": "Blue", "id": "k2"}), qos=1)
        mm = cmdc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"k2"' in p)
        resp = json.loads(mm[1]) if mm else {}
        check(resp.get("action") == "activity_key" and resp.get("ok") is False and resp.get("reason") == "failed"
              and keyed(resp, "Blue"),
              "MQTT: a failed result is ok false, reason failed", str(resp))
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "favorite", "label": "nope", "id": "k3"}), qos=1)
        mm = cmdc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"k3"' in p)
        resp = json.loads(mm[1]) if mm else {}
        check(resp.get("action") == "favorite" and resp.get("ok") is False and resp.get("reason") == "unknown_favorite"
              and resp.get("code") == 404,
              "MQTT: an unknown favorite is refused with its reason", str(resp))
        # a cmdAction that is not text: refused (400 bad_request) as on REST and the WebSocket, not a tap
        n = rf_keyruns[0]
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "activity_key", "button": "Red", "cmdAction": 5, "id": "k4"}),
                     qos=1)
        mm = cmdc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"k4"' in p)
        resp = json.loads(mm[1]) if mm else {}
        check(resp.get("action") == "activity_key" and resp.get("ok") is False and resp.get("code") == 400
              and resp.get("reason") == "bad_request" and rf_keyruns[0] == n,
              "MQTT: cmdAction 5 is refused with 400 bad_request, hub_rf not asked", str(resp))
        cmdc.close()
        br.close()

    rf.shutdown()
    broker.close()
    if failed:
        print("[-] hub log tail:\n" + T.log_text(log)[-3000:])
    shutil.rmtree(tmp, ignore_errors=True)
    if failed:
        print("[!] test_activity_keys_ha: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] test_activity_keys_ha: all checks passed")


if __name__ == "__main__":
    main()
