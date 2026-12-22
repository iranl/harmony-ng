#!/usr/bin/env python3
"""
Records the fixtures the Home Assistant integration tests against (spec section 7), from the
host build with the sample configuration, so they can be refreshed after a change:

  tests/fixtures/ha/status.json, inventory.json, activities.json, rf_status.json, bt_status.json, device_state.json,
  snapshot.json, ws_activity_switch.ndjson (every frame a client received during a dry-run
  activity start and power off), ws_button.ndjson, ws_config_changed.ndjson, ir_raw_request.json;
  spec 3.14: ir_capture_response.json, ws_ir_capture.ndjson (on and off), ws_ir_received.ndjson (the real Hub recording
  tests/fixtures/ir/samsung36_volume_up.i2s played as the IR receiver);
  milestone 3: mqtt_retained.json (topic to payload after connect), mqtt_activity_switch.ndjson
  (topic and payload per message during a dry-run activity start and power off), mqtt_cmd_response.json;
  update state: ws_update_state.ndjson (running, failed, restarting, idle from the files update.sh
  writes), update_status_response.json (the update_status action on the WebSocket while failed, and
  on MQTT)
  device state reports (docs/API.md 13.4): device_state_report.json (a report on POST
  /api/device-state, its answer and the entry after it; one on the WebSocket action, its ack and
  the 409 of the same seq again; one whose input is not one of the device's inputs, its answer
  with inputs_dropped and the entry then applied with input null), ws_device_state.ndjson (the
  event of the REST report)
  power one device (3.13): device_power_response.json (POST /api/device-power, the device_power
  action on the WebSocket and as a dry run on MQTT)

Usage: python3 tests/record_fixtures.py [--out DIR] [--ha-commands-only]
No private data: the daemon runs on a temporary mock root with tests/fixtures/ha/sample_config
and a synthetic mfg blob (unit id 20140101120000-000001); volatile values (ts, uptime, seq,
mtimes, ip) are kept as recorded.

Home Assistant commands (API.md 12.4): ha_command_exchange.ndjson (the ha_command frames a bridge
got and the ha_command_result it sent back, in order), ha_send_answers.json (what POST
/api/ir-send answered: ok, the integration's error, no answer within 2 s, no bridge). Their names
keep them out of the app's ws_*.ndjson replay: the bridge's frames are not bus events.
--ha-commands-only records just these two.
"""

import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG, REPO_ROOT, WsClient, _http  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402
import bt_status_seed  # noqa: E402

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
OUT_DIR = os.path.join(TESTS_DIR, "fixtures", "ha")


def ds_devices():
    """The sample devices with a device state source and an input list on the first (docs/API.md
    section 13 and 3.2): its state entry is in device_state.json, the snapshot and the retained
    MQTT list. "ha" stays unknown until a report comes (the report fixtures are recorded last), so
    these do not depend on timing."""
    with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
        d = json.load(f)
    d["devices"][0]["stateSource"] = "ha"
    # its inputs (docs/API.md 3.2, capability device_inputs): in inventory.json and the MQTT
    # inventory/<id> the integration reads
    d["devices"][0]["inputs"] = [{"name": "HDMI 1", "command": "InputHdmi1"}]
    return d
PORT = 8991
UNIT_ID = "20140101120000-000001"
BT_STATUS_FILE = "/tmp/hub_btstack_status.json"


def load_rf_status():
    """hub_rf's RF status object from the real builder (tests/rf_status_sample.c: a Harmony
    Ultimate in slot 1 with skin 0x64 and EquadID 0x4021, slot 2 empty; dummy addresses)"""
    src = os.path.join(REPO_ROOT, "payload", "source")
    out = os.path.join(REPO_ROOT, "build", "tmp", "test_host", "rf_status_sample")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    subprocess.run(["gcc", "-Wall", "-O2", "-I" + src, os.path.join(REPO_ROOT, "tests", "rf_status_sample.c"),
                    os.path.join(src, "rf_state.c"), os.path.join(src, "rf_api.c"), os.path.join(src, "cJSON.c"),
                    "-lpthread", "-lm", "-o", out], check=True)
    with open(os.path.join(REPO_ROOT, "VERSION")) as f:
        version = f.read().strip()
    res = subprocess.run([out, version], check=True, capture_output=True, text=True)
    return json.loads(res.stdout)


RF_STATUS = load_rf_status()

IR_RAW_REQUEST = {"frequency": 38000, "timings": [9000, -4500, 560, -560, 560, -1690, 560, -560, 560, -39000],
                  "port": 1, "repeats": 1}


def rec(s):
    b = s.encode("ascii") if isinstance(s, str) else s
    return struct.pack("!I", len(b)) + b


def mfg_blob(unit_id):
    recs = b"harmony!" + rec("unitid") + rec(unit_id) + rec("arch") + rec("0x11") + rec("skin") + rec("0x61") \
        + rec("usb_vendor_id") + rec("0x046D") + rec("hw_ver") + rec("01.00") + rec("key") + rec(bytes(range(256)) * 4)
    img = bytearray(b"\xff" * 0x10000)
    img[0x9000:0x9000 + len(recs)] = recs
    return bytes(img)


DOC_IP = "192.0.2.10"  # RFC 5737 documentation address


def host_addresses():
    """The recording host's IPv4 addresses (not loopback): they must not end up in a fixture"""
    import socket
    found = set()
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("192.0.2.1", 9))  # nothing is sent: picks the source address of the default route
        found.add(s.getsockname()[0])
        s.close()
    except OSError:
        pass
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            found.add(info[4][0])
    except OSError:
        pass
    return [a for a in found if a and not a.startswith("127.")]


def scrub_dir(out_dir):
    """Replaces the recording host's addresses with DOC_IP in every fixture written"""
    addrs = host_addresses()
    if not addrs:
        return
    for name in sorted(os.listdir(out_dir)):
        path = os.path.join(out_dir, name)
        if not os.path.isfile(path):
            continue
        with open(path, newline="") as f:
            text = f.read()
        new = text
        for a in addrs:
            new = re.sub(r"(?<![0-9.])" + re.escape(a) + r"(?![0-9])", DOC_IP, new)
        if new != text:
            with open(path, "w", newline="") as f:
                f.write(new)
            print("  scrubbed the host address in %s" % name)


def write_json(out_dir, name, obj):
    with open(os.path.join(out_dir, name), "w") as f:
        json.dump(obj, f, indent=2, sort_keys=False)
        f.write("\n")
    print("  wrote %s" % name)


def write_ndjson(out_dir, name, frames):
    with open(os.path.join(out_dir, name), "w") as f:
        for fr in frames:
            f.write(json.dumps(fr, sort_keys=False) + "\n")
    print("  wrote %s (%d frames)" % (name, len(frames)))


HA_HOST = "127.0.0.2"  # not trusted as loopback: the bridge needs its admin token
HA_LIGHTS = {"key": "3f2a9c41d0b84e6f8a1b2c3d4e5f6071", "name": "Living lights", "group": "light",
             "area": "Living room", "state": True, "commands": [
                 {"key": "toggle", "name": "PowerToggle", "label": "Power", "kind": "switch", "class": "power_toggle"},
                 {"key": "brightness", "name": "Brightness", "label": "Brightness", "kind": "slider", "class": "action",
                  "stateField": "level"}]}


def record_ha_commands(out_dir):
    """12.4: a fake bridge answers ha_command frames; the frames, its results and the REST answers"""
    print("[-] Recording the Home Assistant command fixtures into %s" % out_dir)
    users = {"auth_enabled": True, "users": [{"username": "admin", "password": "secret123", "role": "admin"}]}
    with HubHarness(port=PORT, host=HA_HOST, extra_config_files={"users.json": users}) as hub:
        def call(method, path, body, tok, host=HA_HOST):
            hdrs = {"Content-Type": "application/json"}
            if tok:
                hdrs["Authorization"] = "Bearer %s" % tok
            return _http(host, hub.port, method, path, json.dumps(body).encode(), hdrs, 6.0)

        st, r = call("POST", "/api/auth/token", {"username": "admin", "password": "secret123"}, None)
        session = r["access_token"]
        st, r = call("POST", "/api/auth/tokens", {"name": "ha-bridge", "role": "admin"}, session)
        bridge = WsClient(HA_HOST, hub.port, "/ws?token=%s" % r["token"], timeout=5.0)
        bridge.recv_json(3)  # snapshot
        bridge.send_json({"action": "ha_catalog", "msgId": 1, "instance": "8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f",
                          "name": "Home", "devices": [HA_LIGHTS]})
        while True:
            m = bridge.recv_json(5)
            if m.get("type") == "ack" and m.get("msgId") == 1:
                break
        lights = m["devices"][0]["deviceId"]

        def next_command():
            while True:
                m = bridge.recv_json(5)
                if m.get("type") == "ha_command":
                    return m

        exchange, answers = [], {}

        def one(name, body, result, host=HA_HOST, tok=session):
            box = {}
            t = threading.Thread(target=lambda: box.update(r=call("POST", "/api/ir-send", body, tok, host)))
            t.start()
            cmd = next_command()
            exchange.append(cmd)
            if result is not None:
                res = dict({"action": "ha_command_result", "requestId": cmd["requestId"]}, **result)
                bridge.send_json(res)
                exchange.append(res)
            t.join(6)
            st, r = box["r"]
            answers[name] = {"request": body, "status": st, "body": r}
            time.sleep(0.6)  # past the device's interDeviceDelay and the duplicate filter

        one("ok", {"deviceId": lights, "command": "PowerToggle"}, {"ok": True})
        one("error", {"deviceId": lights, "command": "Brightness", "value": 0.6},
            {"ok": False, "error": "Entity light.living is unavailable"})
        one("remote_key", {"deviceId": lights, "command": "PowerToggle", "origin": "remote", "slot": 1},
            {"ok": True}, host="127.0.0.1", tok=None)
        answers.pop("remote_key")  # the frame is what counts (origin and slot)
        one("timeout", {"deviceId": lights, "command": "PowerToggle"}, None)
        bridge.close()
        time.sleep(0.5)
        body = {"deviceId": lights, "command": "PowerToggle"}
        st, r = call("POST", "/api/ir-send", body, session)
        answers["no_bridge"] = {"request": body, "status": st, "body": r}
        write_ndjson(out_dir, "ha_command_exchange.ndjson", exchange)
        write_json(out_dir, "ha_send_answers.json", answers)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=OUT_DIR)
    ap.add_argument("--ha-commands-only", action="store_true",
                    help="record only ha_command_exchange.ndjson and ha_send_answers.json")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    if args.ha_commands_only:
        record_ha_commands(args.out)
        scrub_dir(args.out)
        print("[+] done")
        return 0

    with tempfile.NamedTemporaryFile(prefix="mfg_", suffix=".bin", delete=False) as f:
        f.write(mfg_blob(UNIT_ID))
        mfg_path = f.name
    tmp = BT_STATUS_FILE + ".tmp"
    try:
        # hub_btstack's file from its real writer (tests/bt_status_sample.c); pid 1 is always
        # alive, so "running" is true and the fixtures do not change with the recorder's pid
        bt_status_seed.write_status(BT_STATUS_FILE, pid=1)
        print("[-] Recording milestone 1 fixtures into %s" % args.out)
        upd_dir = tempfile.mkdtemp(prefix="hub_update_rec_")
        upd = {k: os.path.join(upd_dir, k) for k in ("flag", "state", "log", "uptime")}
        upd_env = {"HARMONY_TEST_UPDATING_FLAG": upd["flag"], "HARMONY_TEST_UPDATE_STATE": upd["state"],
                   "HARMONY_TEST_UPDATE_LOG": upd["log"], "HARMONY_TEST_UPTIME_FILE": upd["uptime"]}
        with open(upd["uptime"], "w") as f:
            f.write("1000.50 0.0\n")
        with HubHarness(port=PORT, args=["--mfg-file", mfg_path], env=upd_env,
                        extra_config_files={"devices.json": ds_devices()}) as hub:
            time.sleep(1.5)  # watcher baseline (bt_status emitted from the file)
            st, r = hub.http_post("/api/rf/status-changed", RF_STATUS)
            assert st == 200, (st, r)
            time.sleep(0.3)

            for name, path in (("status.json", "/api/status"), ("inventory.json", "/api/inventory"),
                               ("activities.json", "/api/activities"), ("bt_status.json", "/api/bt-status"),
                               ("device_state.json", "/api/device-state")):
                st, body = hub.http_get(path)
                assert st == 200, (path, st, body)
                write_json(args.out, name, body)
            # rf_status: what the daemon's proxy would return is hub_rf's object; record the pushed one
            write_json(args.out, "rf_status.json", RF_STATUS)

            ws = hub.ws()
            snap = ws.recv_json(5)
            assert snap and snap.get("type") == "snapshot", snap
            write_json(args.out, "snapshot.json", snap)

            # activity switch: start 10, wait for running, power off, wait for idle
            frames = []
            st, _ = hub.http_post("/api/activity", {"activity": "10"})
            m, seen = ws.wait_for("activity_state", 15, lambda x: x.get("state") == 2 and x.get("activity") == "10")
            frames += seen
            st, _ = hub.http_post("/api/poweroff", {})
            m, seen = ws.wait_for("activity_state", 15, lambda x: x.get("state") == 0)
            frames += seen
            frames += ws.drain(0.5)
            write_ndjson(args.out, "ws_activity_switch.ndjson", frames)

            # button press and release
            for action in ("press", "release"):
                hub.http_post("/api/button-press", {"button": "VolumeUp", "action": action, "source": "remote_rf",
                                                    "slot": 1, "deviceId": "1", "command": "VolumeUp"})
            time.sleep(0.3)
            frames = [f for f in ws.drain(0.5) if f.get("type") == "button"]
            write_ndjson(args.out, "ws_button.ndjson", frames)

            # config change: newer mtime on devices.json
            devices = os.path.join(hub.data_dir, "config", "devices.json")
            os.utime(devices, (time.time() + 5, time.time() + 5))
            m, seen = ws.wait_for("config_changed", 5)
            write_ndjson(args.out, "ws_config_changed.ndjson", [f for f in seen if f.get("type") == "config_changed"])

            # IR capture mode (3.14): a real Hub recording (Samsung soundbar remote, Volume Up)
            # played as the mock's IR receiver
            rx = os.path.join(hub.mock_dir, "i2s_rx")
            with open(rx, "wb") as f:
                f.write(b"\xff" * 4096)
            st, r = hub.http_post("/api/ir-capture", {"enabled": True})
            assert st == 200, (st, r)
            write_json(args.out, "ir_capture_response.json", r)
            ev_on, _ = ws.wait_for("ir_capture", 5)
            assert ev_on is not None and ev_on.get("ir_capture") is True, ev_on
            with open(rx, "ab") as f, open(os.path.join(REPO_ROOT, "tests", "fixtures", "ir", "samsung36_volume_up.i2s"), "rb") as g:
                f.write(g.read())
                f.write(b"\xff" * 30000)
            m, seen = ws.wait_for("ir_received", 5)
            assert m is not None, seen
            write_ndjson(args.out, "ws_ir_received.ndjson", [m])
            st, r = hub.http_post("/api/ir-capture", {"enabled": False})
            assert st == 200, (st, r)
            ev_off, _ = ws.wait_for("ir_capture", 5)
            assert ev_off is not None and ev_off.get("ir_capture") is False, ev_off
            write_ndjson(args.out, "ws_ir_capture.ndjson", [ev_on, ev_off])
            ws.close()

            write_json(args.out, "ir_raw_request.json", IR_RAW_REQUEST)
            st, r = hub.http_post("/api/ir-raw", IR_RAW_REQUEST)
            assert st == 200, (st, r)
            write_json(args.out, "ir_raw_response.json", r)

            # update state: the files update.sh writes, one state at a time (running and failed are
            # one apply, the restart another: each its own run= id, update_run)
            ws = hub.ws()
            ws.recv_json(5)  # snapshot
            frames = []
            steps = (
                ("running", {"flag": "", "state": "state=running\nrun=6f1c2b7e-0d4a-4c3e-9b52-1a8e7d3f0c61\nsince=1000\n",
                             "log": "[*] Starting software update from Harmony-NG/harmony-ng...\n"}),
                ("failed", {"state": "state=failed\nrun=6f1c2b7e-0d4a-4c3e-9b52-1a8e7d3f0c61\nsince=1010\n",
                            "log": "[*] Starting software update from Harmony-NG/harmony-ng...\n"
                                   "[-] Update refused: no valid release signature. Nothing was changed.\n"
                                   "[-] The software update ended with exit code 1.\n"}),
            )
            for want, files in steps:
                for k, text in files.items():
                    with open(upd[k], "w") as f:
                        f.write(text)
                if want == "failed":
                    os.remove(upd["flag"])
                m, _ = ws.wait_for("update_state", 5, lambda x, w=want: x.get("update_state") == w)
                assert m is not None, want
                frames.append(m)
            ws.send_json({"action": "update_status", "msgId": 43})
            ack, _ = ws.wait_for("ack", 5, lambda x: x.get("msgId") == 43)
            assert ack is not None and ack.get("ok") is True, ack
            with open(upd["state"], "w") as f:
                f.write("state=restarting\nversion=99.0.0\nrun=b3d9e4a1-7c2f-4e8b-a650-2f9d1c7e5b08\nsince=1020\n")
            m, _ = ws.wait_for("update_state", 5, lambda x: x.get("update_state") == "restarting")
            assert m is not None
            frames.append(m)
            os.remove(upd["state"])
            m, _ = ws.wait_for("update_state", 5, lambda x: x.get("update_state") == "idle")
            assert m is not None
            frames.append(m)
            write_ndjson(args.out, "ws_update_state.ndjson", frames)
            update_status_ws = ({"action": "update_status", "msgId": 43}, ack)

            # power one device (3.13): REST power on of the TV (stateSource "ha", unknown before the
            # reports below), then the WebSocket power off; each waits for the last one's steps
            def wait_sent(timeout=10):
                end = time.time() + timeout
                while time.time() < end:
                    st, a = hub.http_get("/api/activity")
                    if isinstance(a, dict) and not a.get("busy") and not a.get("sending"):
                        return True
                    time.sleep(0.05)
                return False
            assert wait_sent()
            dp_rest_req = {"device": "1", "power": "on"}
            st, dp_rest = hub.http_post("/api/device-power", dp_rest_req)
            assert st == 200 and dp_rest.get("state") == "started", (st, dp_rest)
            assert wait_sent()
            dp_ws_req = {"action": "device_power", "device": "1", "power": "off", "msgId": 71}
            ws.send_json(dp_ws_req)
            dp_ws, _ = ws.wait_for("ack", 5, lambda x: x.get("msgId") == 71)
            assert dp_ws is not None and dp_ws.get("ok") is True, dp_ws
            assert wait_sent()
            ws.close()

            # device state reports (docs/API.md 13.4): one report on the REST route, the device_state
            # event it causes, then one on the WebSocket action and its ack; the input is one of the
            # device's inputs (ds_devices), as a device with a list takes no other (recorded last, so the
            # fixtures above keep the ha device unknown)
            st, es = hub.http_get("/api/device-state")
            ha_id = [e["device"] for e in es["devices"] if e["source"] == "ha"][0]
            ws = hub.ws()
            ws.recv_json(5)  # snapshot
            ws.drain(0.3)
            report = {"reporter": "ha", "session": 1764769912000, "seq": 17, "states": [
                {"device": ha_id, "available": True, "power": "on", "input": "HDMI 1", "volume": 0.35,
                 "muted": False, "playing": "playing", "app": "Netflix"},
                {"device": "99", "available": True, "power": "on"}]}
            st, resp = hub.http_post("/api/device-state", report)
            assert st == 200, (st, resp)
            ev, _ = ws.wait_for("device_state", 5)
            assert ev is not None
            st, after = hub.http_get("/api/device-state?device=%s" % ha_id)
            time.sleep(1.1)  # one report a second
            ws_req = dict(report, seq=18, states=[dict(report["states"][0], power="off", playing="idle")],
                          action="device_state", msgId=44)
            ws.send_json(ws_req)
            ws_ack, _ = ws.wait_for("ack", 5, lambda x: x.get("msgId") == 44)
            assert ws_ack is not None and ws_ack.get("ok") is True, ws_ack
            time.sleep(1.1)
            ws.send_json(dict(ws_req, msgId=45))
            ws_409, _ = ws.wait_for("ack", 5, lambda x: x.get("msgId") == 45)
            ws.close()
            # an input outside the device's list (13.4, capability device_inputs): the input is
            # dropped, the entry applied with input null (power and the rest kept), the answer
            # names the device in inputs_dropped
            in_req = dict(report, seq=19, states=[dict(report["states"][0], input="HDMI 9")])
            st, in_resp = hub.http_post("/api/device-state", in_req)
            assert st == 200 and in_resp.get("inputs_dropped") and not in_resp.get("rejected"), (st, in_resp)
            st, in_after = hub.http_get("/api/device-state?device=%s" % ha_id)
            write_json(args.out, "device_state_report.json", {
                "request": report, "response": resp, "device_state_after": after,
                "ws_request": ws_req, "ws_response": ws_ack, "ws_refused": ws_409,
                "input_dropped_request": in_req, "input_dropped_response": in_resp,
                "input_dropped_after": in_after})
            write_ndjson(args.out, "ws_device_state.ndjson", [ev])

        shutil.rmtree(upd_dir, ignore_errors=True)

        # Milestone 3: MQTT v2 against the mock broker
        print("[-] Recording MQTT fixtures")
        broker = MockBroker()
        mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": "harmony/hub",
                    "clientId": "harmony_hub"}
        try:
            with HubHarness(port=PORT + 1, args=["--mfg-file", mfg_path], env={"HARMONY_MQTT_LIVE": "1"},
                            extra_data_files={"mqtt.json": mqtt_cfg},
                            extra_config_files={"devices.json": ds_devices()}) as hub:
                obs = MockClient("127.0.0.1", broker.port, "observer")
                obs.subscribe("harmony/hub/#")
                time.sleep(1.5)
                hub.http_post("/api/rf/status-changed", RF_STATUS)
                deadline = time.time() + 10
                while time.time() < deadline and "harmony/hub/rf" not in broker.retained:
                    time.sleep(0.1)
                time.sleep(0.5)
                retained = {}
                for topic, payload in sorted(broker.retained.items()):
                    try:
                        retained[topic] = json.loads(payload.decode("utf-8"))
                    except ValueError:
                        retained[topic] = payload.decode("utf-8", "replace")
                write_json(args.out, "mqtt_retained.json", retained)
                obs.drain()
                hub.http_post("/api/activity", {"activity": "10"})
                obs.wait_for("harmony/hub/activity_state", 15, lambda p: json.loads(p).get("state") == 2)
                hub.http_post("/api/poweroff", {})
                obs.wait_for("harmony/hub/activity_state", 15, lambda p: json.loads(p).get("state") == 0)
                time.sleep(0.5)
                lines = []
                for topic, payload, retain in obs.drain():
                    try:
                        body = json.loads(payload.decode("utf-8"))
                    except ValueError:
                        body = payload.decode("utf-8", "replace")
                    lines.append({"topic": topic, "payload": body})
                write_ndjson(args.out, "mqtt_activity_switch.ndjson", lines)
                cmd = MockClient("127.0.0.1", broker.port, "commander")
                cmd.subscribe("harmony/hub/cmd/response")
                cmd.publish("harmony/hub/cmd", json.dumps({"id": "c7d1", "action": "start_activity", "activity": "10"}), qos=1)
                m = cmd.wait_for("harmony/hub/cmd/response", 5, lambda p: json.loads(p).get("id") == "c7d1")
                cmd.publish("harmony/hub/cmd", json.dumps({"id": "c7d2", "action": "start_activity", "activity": "11"}), qos=1)
                m2 = cmd.wait_for("harmony/hub/cmd/response", 5, lambda p: json.loads(p).get("id") == "c7d2")
                cmd.publish("harmony/hub/cmd", json.dumps({"id": "u1", "action": "update_status"}), qos=1)
                m3 = cmd.wait_for("harmony/hub/cmd/response", 5, lambda p: json.loads(p).get("id") == "u1")
                dp_mqtt_req = {"id": "p1", "action": "device_power", "device": "2", "power": "on", "dry_run": True}
                cmd.publish("harmony/hub/cmd", json.dumps(dp_mqtt_req), qos=1)
                m4 = cmd.wait_for("harmony/hub/cmd/response", 5, lambda p: json.loads(p).get("id") == "p1")
                write_json(args.out, "device_power_response.json", {
                    "rest_request": dp_rest_req,
                    "rest_response": dp_rest,
                    "ws_request": dp_ws_req,
                    "ws_response": dp_ws,
                    "mqtt_request": dp_mqtt_req,
                    "mqtt_response": json.loads(m4[1]) if m4 else None,
                })
                write_json(args.out, "update_status_response.json", {
                    "ws_request": update_status_ws[0],
                    "ws_response": update_status_ws[1],
                    "mqtt_request": {"id": "u1", "action": "update_status"},
                    "mqtt_response": json.loads(m3[1]) if m3 else None,
                })
                write_json(args.out, "mqtt_cmd_response.json", {
                    "request": {"id": "c7d1", "action": "start_activity", "activity": "10"},
                    "response": json.loads(m[1]) if m else None,
                    "queued_request": {"id": "c7d2", "action": "start_activity", "activity": "11"},
                    "queued_response": json.loads(m2[1]) if m2 else None,
                })
                cmd.close()
                obs.close()
        finally:
            broker.close()

        # Milestone 4: the Logitech protocol shim and SSDP
        print("[-] Recording Logitech shim fixtures")
        import test_hbus
        import test_ssdp
        test_hbus.LEGACY_PORT = PORT + 100
        test_ssdp.SSDP_PORT = PORT + 200
        with open(os.path.join(SAMPLE_CONFIG, "settings.json")) as f:
            legacy_settings = json.load(f)
        legacy_settings["legacy_enabled"] = True
        with HubHarness(port=PORT + 2, args=["--mfg-file", mfg_path, "--legacy-port", str(test_hbus.LEGACY_PORT),
                                             "--ssdp-port", str(test_ssdp.SSDP_PORT)],
                        extra_config_files={"settings.json": legacy_settings},
                        extra_root_files={"luaworks/provision/preferences": {"remoteId": 1234567}}) as hub:
            time.sleep(0.5)
            st, head, prov = test_hbus.provision(hub)
            write_json(args.out, "hbus_provision.json", prov)
            # the LOCATION carries the recording host's address and the test port: documented values instead
            ssdp = test_ssdp.msearch("urn:myharmony-com:device:harmony:1")
            ssdp = re.sub(r"LOCATION: http://[0-9.]+:[0-9]+/", "LOCATION: http://192.0.2.10:8088/", ssdp)
            with open(os.path.join(args.out, "ssdp_response.txt"), "w") as f:
                f.write(ssdp)
            st, head, xml = test_hbus.http_get("/description")
            with open(os.path.join(args.out, "description.xml"), "w") as f:
                f.write(xml)
            ws = test_hbus.legacy_ws(1234567)
            frames = []
            first, _ = test_hbus.recv_until(ws, lambda m: m.get("type") == "connect.stateDigest?notify", 3.0)
            frames.append(first)
            rid = test_hbus.hbus(ws, "vnd.logitech.harmony/vnd.logitech.harmony.engine?config")
            r, _ = test_hbus.reply_for(ws, rid)
            write_json(args.out, "hbus_config.json", r)
            rid = test_hbus.hbus(ws, "harmony.activityengine?runactivity", {"async": "true", "timestamp": 0, "activityId": "10"})
            m, seen = test_hbus.recv_until(ws, lambda m: m.get("type") == "connect.stateDigest?notify" and m["data"].get("activityStatus") == 2, 15.0)
            frames += seen + ([m] if m else [])
            rid = test_hbus.hbus(ws, "harmony.activityengine?runactivity", {"async": "true", "timestamp": 0, "activityId": "-1"})
            m, seen = test_hbus.recv_until(ws, lambda m: m.get("type") == "harmony.engine?startActivityFinished", 15.0)
            frames += seen + ([m] if m else [])
            m, seen = test_hbus.recv_until(ws, lambda m: m.get("type") == "connect.stateDigest?notify", 5.0)
            frames += seen + ([m] if m else [])
            write_ndjson(args.out, "hbus_activity_switch.ndjson", [f for f in frames if f])
            ws.close()
    finally:
        for p in (tmp, BT_STATUS_FILE, mfg_path):
            try:
                os.remove(p)
            except OSError:
                pass
    record_ha_commands(args.out)
    scrub_dir(args.out)
    print("[+] done")
    return 0


if __name__ == "__main__":
    sys.exit(main())
