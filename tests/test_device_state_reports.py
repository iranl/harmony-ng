#!/usr/bin/env python3
"""
Device state reports (docs/API.md 13.4, capability device_state_reports) in hub_daemon_test: the
three ways in and their answers. tests/test_device_state.c checks the rules themselves on a fake
clock; this file checks that every way in reaches them and what each answer looks like.

  - the capability in GET /api/status and the snapshot's hub.capabilities
  - POST /api/device-state: 200 with accepted and rejected, the fields in GET /api/device-state,
    the device_state event and the retained MQTT list; the 409s with last_seq and last_session
    as exact integers in the raw body (no exponent); 429 with retry_after and Retry-After
  - WebSocket action device_state: an ack with msgId and the fields of the REST answer, refusals
    too (last_seq, retry_after)
  - MQTT <base>/device_state/report: applied, no reply; a refusal is logged; a packet over 8 KiB
    is dropped and the next report still goes in
  - rule 3 with a short silence (HARMONY_TEST_REPORT_STALE_MS): the devices go unknown and the
    session is forgotten (a lower one is then taken)
  - rule 5: nothing reported is written under /data
  - admin only: a user token gets 403 on POST /api/device-state and on the WebSocket action;
    GET /api/device-state stays open to it
  - a WebSocket frame over 4095 bytes closes the connection (section 10, unchanged)

The one-a-second limit is shortened to 0.3 s (HARMONY_TEST_REPORT_GAP_MS) and the 90 s silence to
1.5 s, so no check waits a real second or 90. Everything is local: no LAN, no device.
"""

import http.client
import json
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

PORT = 9430
PORT_AUTH = 9431
PORT_MQTT = 9432
BASE = "harmony/hub"
GAP_S = 0.3
ENV = {"HARMONY_TEST_REPORT_GAP_MS": "300", "HARMONY_TEST_REPORT_STALE_MS": "1500"}
DEVICES = {"devices": [
    {"id": "1", "name": "HA TV", "type": "IR", "stateSource": "ha"},
    {"id": "2", "name": "HA lamp", "type": "IR", "stateSource": "ha"},
    {"id": "3", "name": "Plain IR", "type": "IR"},
]}
SESSION = 1764769912000
U53 = 9007199254740991
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def report(seq, states, session=SESSION, reporter="ha"):
    return {"reporter": reporter, "session": session, "seq": seq, "states": states}


def tv(**kw):
    e = {"device": "1", "available": True, "power": "on"}
    e.update(kw)
    return e


def raw_post(hub, path, body, headers=None):
    """(status, headers, raw body text): the numbers as the Hub printed them"""
    conn = http.client.HTTPConnection(hub.host, hub.port, timeout=3)
    hdrs = {"Content-Type": "application/json"}
    hdrs.update(headers or {})
    conn.request("POST", path, body=json.dumps(body) if not isinstance(body, (bytes, str)) else body, headers=hdrs)
    r = conn.getresponse()
    text = r.read().decode("utf-8", "replace")
    out = (r.status, dict(r.getheaders()), text)
    conn.close()
    return out


def entries(hub):
    st, r = hub.http_get("/api/device-state")
    return {e["device"]: e for e in r.get("devices", [])} if st == 200 and isinstance(r, dict) else {}


def wait_entry(hub, dev, pred, timeout):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        last = entries(hub).get(dev)
        if last is not None and pred(last):
            return last
        time.sleep(0.05)
    return last


def test_audio_file():
    print("[-] What hub_rf shows on the remotes (rf_receiver.c): /tmp/device_audio.json")
    with HubHarness(port=PORT, env=ENV, extra_config_files={"devices.json": DEVICES}) as hub:
        def audio_file():
            try:
                with open("/tmp/device_audio.json", encoding="utf-8") as f:
                    return json.load(f)
            except (OSError, ValueError):
                return None

        def wait_audio(want):
            end = time.time() + 3
            while audio_file() != want and time.time() < end:
                time.sleep(0.05)
            return audio_file()
        st, r = hub.http_post("/api/device-state", report(1, [tv(input="HDMI 2", volume=0.35, muted=False)]))
        want = [{"device": "1", "input": "HDMI 2", "volume": 0.35, "muted": False}]
        check(wait_audio(want) == want, "/tmp/device_audio.json lists the device that reports a volume", str(audio_file()))
        time.sleep(GAP_S + 0.05)
        st, r = hub.http_post("/api/device-state", report(2, [
            dict(tv(input="HDMI 2", volume=0.35, muted=False), power="off")]))
        check(st == 200 and wait_audio([]) == [], "and no longer once it is off, with its volume still reported", str(audio_file()))
        time.sleep(GAP_S + 0.05)
        st, r = hub.http_post("/api/device-state", report(3, [
            tv(input="HDMI 2", volume=0.35, muted=False, volumeText="-34 dB", soundMode="Stereo", signal="PCM 2.0")]))
        want[0].update(volumeText="-34 dB", soundMode="Stereo", signal="PCM 2.0")
        check(st == 200 and wait_audio(want) == want, "the device's own words are in it", str(audio_file()))
        e1 = entries(hub).get("1", {})
        check((e1.get("volumeText"), e1.get("soundMode"), e1.get("signal")) == ("-34 dB", "Stereo", "PCM 2.0"),
              "and in GET /api/device-state", str(e1))


def test_rest_and_ws():
    print("[-] POST /api/device-state and the WebSocket action")
    with HubHarness(port=PORT, env=ENV, extra_config_files={"devices.json": DEVICES}) as hub:
        st, s = hub.http_get("/api/status")
        check("device_state_reports" in (s or {}).get("capabilities", []), "capability device_state_reports in GET /api/status")
        check("device_state_media" in (s or {}).get("capabilities", []), "capability device_state_media in GET /api/status")
        check("device_state_audio" in (s or {}).get("capabilities", []), "capability device_state_audio in GET /api/status")
        check("ha_light_color" in (s or {}).get("capabilities", []), "capability ha_light_color in GET /api/status")
        ws = hub.ws()
        snap = ws.recv_json(timeout=5) or {}
        check("device_state_reports" in snap.get("hub", {}).get("capabilities", []), "and in the snapshot's hub.capabilities")
        check("device_state_media" in snap.get("hub", {}).get("capabilities", []), "and device_state_media in the snapshot's hub.capabilities")
        ws.drain(0.3)

        st, r = hub.http_post("/api/device-state", report(1, [
            tv(input="HDMI 2", volume=0.35, muted=False, playing="playing", app="Netflix",
               title="Pilot", artist="Director", album="Season 1", elapsed=42, duration=2700),
            {"device": "2", "available": True, "power": "on", "level": 0.5},
            {"device": "3", "available": True, "power": "on"},
            {"device": "9", "available": True, "power": "on"}]))
        check(st == 200 and r == {"ok": True, "accepted": 2, "rejected": [
            {"device": "3", "error": "state source is assumed"}, {"device": "9", "error": "device does not exist"}]},
            "REST: 200, two applied, the device without the ha source and the unknown one rejected", str(r))
        es = entries(hub)
        e1 = es.get("1", {})
        check(e1.get("power") == "on" and e1.get("available") is True and e1.get("input") == "HDMI 2" and
              e1.get("volume") == 0.35 and e1.get("muted") is False and e1.get("playing") == "playing" and
              e1.get("app") == "Netflix" and e1.get("level") is None and
              e1.get("title") == "Pilot" and e1.get("artist") == "Director" and e1.get("album") == "Season 1" and
              e1.get("elapsed") == 42 and isinstance(e1.get("elapsedAt"), int) and e1.get("elapsedAt") > 1700000000000 and
              e1.get("duration") == 2700 and e1.get("age") == 0,
              "GET /api/device-state lists the reported fields", str(e1))
        check(es.get("2", {}).get("level") == 0.5, "and device 2's level", str(es.get("2")))
        ev, _ = ws.wait_for("device_state", timeout=3,
                            where=lambda m: any(d.get("device") == "1" and d.get("input") == "HDMI 2" and
                                                d.get("title") == "Pilot" and d.get("elapsed") == 42 and
                                                isinstance(d.get("elapsedAt"), int) and
                                                d.get("duration") == 2700 for d in m.get("devices", [])))
        check(ev is not None, "the device_state event carries the reported fields")

        # Smooth elapsed progression updates GET without emitting a WS event
        ws.drain(0.2)
        time.sleep(GAP_S + 0.05)
        st, r = hub.http_post("/api/device-state", report(100, [
            tv(input="HDMI 2", volume=0.35, muted=False, playing="playing", app="Netflix",
               title="Pilot", artist="Director", album="Season 1", elapsed=43, duration=2700),
            {"device": "2", "available": True, "power": "on", "level": 0.5},
            {"device": "3", "available": True, "power": "on"},
            {"device": "9", "available": True, "power": "on"}]))
        check(st == 200 and r.get("accepted") == 2, "smooth elapsed report accepted", str(r))
        smooth_ev, _ = ws.wait_for("device_state", timeout=0.8,
                                   where=lambda m: any(d.get("device") == "1" for d in m.get("devices", [])))
        check(smooth_ev is None, "smooth elapsed progression emits no device_state event", str(smooth_ev))
        es_s = entries(hub)
        check(es_s.get("1", {}).get("elapsed") == 43 and isinstance(es_s.get("1", {}).get("elapsedAt"), int),
              "GET /api/device-state reflects smooth elapsed advance", str(es_s.get("1")))

        time.sleep(GAP_S + 0.05)
        st, r = hub.http_post("/api/device-state", report(U53, [tv()]))
        check(st == 200, "seq 2^53 - 1 accepted", str(r))
        time.sleep(GAP_S + 0.05)
        st, hdr, text = raw_post(hub, "/api/device-state", report(U53, [tv()]))
        check(st == 409 and text == '{"ok":false,"error":"seq not newer","last_seq":9007199254740991}',
              "the same seq: 409, last_seq printed as the exact integer", text)
        st, hdr, text = raw_post(hub, "/api/device-state", report(5, [tv()], session=SESSION - 1))
        check(st == 409 and text == '{"ok":false,"error":"session older","last_session":1764769912000}',
              "a lower session: 409, last_session printed as the exact integer", text)
        st, hdr, text = raw_post(hub, "/api/device-state",
                                 '{"reporter": "ha", "session": %d, "seq": 9007199254740992, "states": []}' % SESSION)
        check(st == 400 and "seq must be an integer" in text, "seq 2^53: 400", text)
        st, r = hub.http_post("/api/device-state", report(0, [tv(input="TV")], session=SESSION + 1))
        check(st == 200 and wait_entry(hub, "1", lambda e: e.get("input") == "TV", 1), "a higher session: a restart, accepted", str(r))
        st, hdr, text = raw_post(hub, "/api/device-state", report(1, [tv()], session=SESSION + 1))
        check(st == 429 and json.loads(text) == {"ok": False, "error": "too many reports", "retry_after": 1} and
              hdr.get("Retry-After") == "1", "a second report within the limit: 429, retry_after 1, Retry-After: 1",
              "%s %s %s" % (st, text, hdr))
        st, r = hub.http_post("/api/device-state", report(1, [], reporter="roku"))
        check(st == 400 and r.get("error") == "plugins report through the plugin protocol", "reporter roku: 400", str(r))
        st, r = hub.http_post("/api/device-state", None, raw=b"{not json")
        check(st == 400 and r.get("ok") is False, "not JSON: 400", str(r))
        st, r = hub.http_post("/api/device-state", report(2, [tv(), tv()], session=SESSION + 1))
        check(st == 400 and r.get("error") == "device 1 is named twice", "a device named twice: 400", str(r))
        st, r = hub.http_post("/api/device-state", report(2, [{"device": "d%d" % i, "available": True, "power": "on"}
                                                              for i in range(97)], session=SESSION + 1))
        check(st == 400 and "device limit (96)" in str(r.get("error")), "97 entries: 400", str(r))

        print("[-] the WebSocket action")
        time.sleep(GAP_S + 0.05)
        ws.drain(0.1)
        msg = report(1, [tv(power="off")], session=SESSION + 1)
        msg.update({"action": "device_state", "msgId": 41})
        ws.send_json(msg)
        ack, _ = ws.wait_for("ack", timeout=3, where=lambda m: m.get("msgId") == 41)
        check(ack is not None and ack.get("action") == "device_state" and ack.get("ok") is True and
              ack.get("accepted") == 1 and ack.get("rejected") == [], "WS: ack with msgId, accepted and rejected", str(ack))
        check(wait_entry(hub, "1", lambda e: e.get("power") == "off", 1) is not None, "WS: applied")
        msg.update({"msgId": 42})
        ws.send_json(msg)
        ack, _ = ws.wait_for("ack", timeout=3, where=lambda m: m.get("msgId") == 42)
        check(ack is not None and ack.get("ok") is False and ack.get("code") == 429 and ack.get("retry_after") == 1,
              "WS: 429 ack with code and retry_after", str(ack))
        time.sleep(GAP_S + 0.05)
        msg.update({"msgId": 43})
        ws.send_json(msg)
        ack, _ = ws.wait_for("ack", timeout=3, where=lambda m: m.get("msgId") == 43)
        check(ack is not None and ack.get("ok") is False and ack.get("code") == 409 and ack.get("error") == "seq not newer" and
              ack.get("last_seq") == 1, "WS: 409 ack with code, error and last_seq", str(ack))

        print("[-] rule 3 (silence shortened to 1.5 s) and rule 5")
        time.sleep(GAP_S + 0.05)
        st, r = hub.http_post("/api/device-state", report(10, [tv(app="Netflix", title="SecretTitle")], session=SESSION + 1))
        check(st == 200, "on", str(r))
        gone = wait_entry(hub, "1", lambda e: e.get("power") == "unknown", 4)
        check(gone is not None and gone.get("power") == "unknown" and gone.get("available") is False and
              gone.get("app") is None and gone.get("title") is None and gone.get("artist") is None and
              gone.get("album") is None and gone.get("elapsed") is None and gone.get("duration") is None,
              "no report for the silence: unknown, not available, fields null", str(gone))
        st, r = hub.http_post("/api/device-state", report(0, [tv()], session=SESSION - 100))
        check(st == 200, "the session is forgotten: a lower one is taken", str(r))
        hits = []
        for root, _, files in os.walk(os.path.join(hub.mock_dir, "data")):
            for f in files:
                try:
                    with open(os.path.join(root, f), "rb") as fh:
                        data = fh.read()
                        if b"Netflix" in data or b"SecretTitle" in data:
                            hits.append(f)
                except OSError:
                    pass
        check(hits == [], "rule 5: nothing reported was written under /data", str(hits))

        print("[-] size limits")
        big = report(11, [tv(app="x" * 32, input="i" * 63) for _ in range(1)] +
                     [{"device": "z%02d" % i, "available": True, "power": "on", "input": "i" * 63, "app": "a" * 32}
                      for i in range(30)], session=SESSION - 100)
        big.update({"action": "device_state", "msgId": 50})
        text = json.dumps(big)
        check(len(text.encode()) > 4095, "a report of %d bytes" % len(text.encode()))
        ws2 = hub.ws()
        ws2.recv_json(timeout=5)
        ws2.send_text(text)
        closed = False
        try:
            deadline = time.time() + 3
            while time.time() < deadline:
                fr = ws2.recv_frame(0.5)
                if fr is not None and fr[0] == 0x8:
                    closed = True
                    break
                if fr is None:
                    continue
        except (OSError, ConnectionError):
            closed = True
        except Exception:
            closed = True
        check(closed, "a WebSocket frame over 4095 bytes closes the connection")
        ws2.close()
        del big["action"], big["msgId"]
        time.sleep(GAP_S + 0.05)
        st, r = hub.http_post("/api/device-state", big)
        check(st == 200 and r.get("accepted") == 1 and len(r.get("rejected", [])) == 30,
              "the same report over REST (64 KiB): taken", str(r)[:200])

        print("[-] reported text: UTF-8 without control characters")
        time.sleep(GAP_S + 0.05)
        body = (b'{"reporter": "ha", "session": %d, "seq": 12, "states": '
                b'[{"device": "1", "available": true, "power": "on", "app": "Caf\xc3"}]}' % (SESSION - 100))
        st, _, text = raw_post(hub, "/api/device-state", body)
        check(st == 200 and "app must be UTF-8 text without control characters" in text,
              "an app cut inside a UTF-8 sequence: the entry is rejected", text)
        time.sleep(GAP_S + 0.05)
        body = (b'{"reporter": "ha", "session": %d, "seq": 13, "states": '
                b'[{"device": "1", "available": true, "power": "on", "title": "Caf\xc3"}]}' % (SESSION - 100))
        st, _, text = raw_post(hub, "/api/device-state", body)
        check(st == 200 and "title must be UTF-8 text without control characters" in text,
              "a title cut inside a UTF-8 sequence: the entry is rejected", text)
        conn = http.client.HTTPConnection(hub.host, hub.port, timeout=3)
        conn.request("GET", "/api/device-state")
        raw = conn.getresponse().read()
        conn.close()
        try:
            raw.decode("utf-8")
            valid = True
        except UnicodeDecodeError:
            valid = False
        check(valid, "GET /api/device-state stays valid UTF-8")

        print("[-] the WebSocket ack prints last_seq 2^53 - 1 exactly")
        time.sleep(GAP_S + 0.05)
        msg = report(U53, [tv()], session=SESSION - 100)
        msg.update({"action": "device_state", "msgId": 60})
        ws.send_json(msg)
        ack, _ = ws.wait_for("ack", timeout=3, where=lambda m: m.get("msgId") == 60)
        check(ack is not None and ack.get("ok") is True, "WS: seq 2^53 - 1 accepted", str(ack))
        time.sleep(GAP_S + 0.05)
        msg.update({"msgId": 61})
        ws.send_json(msg)
        ack, _ = ws.wait_for("ack", timeout=3, where=lambda m: m.get("msgId") == 61)
        check(ack is not None and ack.get("code") == 409 and ack.get("last_seq") == U53,
              "WS: the 409 ack carries last_seq 9007199254740991 whole", str(ack))
        ws.close()


def test_user_role():
    print("[-] admin only: a user token")
    users = {"auth_enabled": True, "users": [
        {"username": "admin", "password": "secret123", "role": "admin"},
        {"username": "guest", "password": "guestpass", "role": "user"}]}
    with HubHarness(port=PORT_AUTH, host="127.0.0.2", env=ENV,
                    extra_config_files={"users.json": users, "devices.json": DEVICES}) as hub:
        tokens = {}
        for u, p in (("guest", "guestpass"), ("admin", "secret123")):
            st, r = hub.http_post("/api/auth/token", {"username": u, "password": p})
            tokens[u] = r.get("access_token") if isinstance(r, dict) else None
        check(tokens["guest"] and tokens["admin"], "tokens", str(tokens))
        user = {"Authorization": "Bearer %s" % tokens["guest"]}
        admin = {"Authorization": "Bearer %s" % tokens["admin"]}
        st, r = hub.http_post("/api/device-state", report(1, [tv()]), headers=user)
        check(st == 403, "POST /api/device-state as user: 403", "%s %s" % (st, r))
        st, r = hub.http_get("/api/device-state", headers=user)
        check(st == 200 and r["devices"][0]["power"] == "unknown", "GET stays open to the user, nothing applied", str(r))
        ws = hub.ws(headers=user)
        ws.recv_json(timeout=5)
        msg = report(1, [tv()])
        msg.update({"action": "device_state", "msgId": 7})
        ws.send_json(msg)
        ack, _ = ws.wait_for("ack", timeout=3, where=lambda m: m.get("msgId") == 7)
        check(ack is not None and ack.get("ok") is False and ack.get("code") == 403, "WS action as user: 403", str(ack))
        ws.close()
        st, r = hub.http_post("/api/device-state", report(1, [tv()]), headers=admin)
        check(st == 200 and r.get("accepted") == 1, "POST as admin: 200", str(r))


def test_mqtt():
    print("[-] MQTT <base>/device_state/report")
    broker = MockBroker()
    env = dict(ENV)
    env["HARMONY_MQTT_LIVE"] = "1"
    env["HARMONY_TEST_REPORT_STALE_MS"] = "30000"  # the device must stay on across the waits below
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "harmony-test", "haDiscovery": False}
    log = tempfile.NamedTemporaryFile(prefix="ds_reports_", suffix=".log", delete=False).name
    topic = BASE + "/device_state/report"
    # a report left retained on the broker (from an earlier run): the broker replays it at the
    # Hub's subscribe, with the retain flag, and the Hub must not take it as fresh (rules 3 and 5)
    broker.retained[topic] = json.dumps(report(1, [tv(app="Retained")])).encode()
    cmd_retained = report(1, [tv(app="RetainedCmd")])
    cmd_retained.update({"action": "device_state", "id": "r1"})
    broker.retained[BASE + "/cmd"] = json.dumps(cmd_retained).encode()
    try:
        with HubHarness(port=PORT_MQTT, env=env, log_path=log, extra_data_files={"mqtt.json": mqtt_cfg},
                        extra_config_files={"devices.json": DEVICES}) as hub:
            # the command topics are subscribed before the Hub says online; the retained list follows
            deadline = time.time() + 10
            while time.time() < deadline and BASE + "/device_state" not in broker.retained:
                time.sleep(0.1)
            time.sleep(1.0)
            e0 = entries(hub).get("1", {})
            check(e0.get("power") == "unknown" and e0.get("app") is None,
                  "a retained report replayed at the subscribe is ignored, on both topics", str(e0))
            broker.retained.pop(topic, None)
            broker.retained.pop(BASE + "/cmd", None)
            cli = MockClient("127.0.0.1", broker.port, "reporter")
            cli.publish(topic, json.dumps(report(1, [tv(input="HDMI 1", app="YouTube", title="Track 1",
                                                          artist="Artist 1", album="Album 1", elapsed=12, duration=200)])), qos=1)
            e1 = wait_entry(hub, "1", lambda e: e.get("power") == "on", 4)
            check(e1 is not None and e1.get("input") == "HDMI 1" and e1.get("app") == "YouTube" and
                  e1.get("title") == "Track 1" and e1.get("elapsed") == 12 and e1.get("duration") == 200, "MQTT: applied", str(e1))
            deadline = time.time() + 4
            ret = {}
            while time.time() < deadline:
                p = broker.retained.get(BASE + "/device_state")
                ret = json.loads(p) if p else {}
                if any(d.get("device") == "1" and d.get("app") == "YouTube" and d.get("title") == "Track 1"
                       and d.get("elapsed") == 12 and d.get("duration") == 200 for d in ret.get("devices", [])):
                    break
                time.sleep(0.1)
            check(any(d.get("device") == "1" and d.get("app") == "YouTube" and d.get("title") == "Track 1"
                      and d.get("artist") == "Artist 1" and d.get("album") == "Album 1"
                      and d.get("elapsed") == 12 and d.get("duration") == 200 for d in ret.get("devices", [])),
                  "the retained <base>/device_state carries the reported fields", str(ret)[:300])
            check(not [m for m in list(broker.log) if m[0].startswith(BASE + "/device_state/report") and m[0] != topic],
                  "no reply topic")
            time.sleep(GAP_S + 0.05)
            # a packet over 8 KiB is dropped by the client; the connection stays and the next report goes in
            big = report(2, [tv(power="off", app="z" * 32)])
            big["pad"] = "p" * 9000
            cli.publish(topic, json.dumps(big), qos=1)
            time.sleep(1.0)
            check(entries(hub).get("1", {}).get("power") == "on", "a packet over 8 KiB is dropped")
            cli.publish(topic, json.dumps(report(3, [tv(power="off")])), qos=1)
            e1 = wait_entry(hub, "1", lambda e: e.get("power") == "off", 4)
            check(e1 is not None and e1.get("power") == "off", "and the next report still goes in", str(e1))
            time.sleep(GAP_S + 0.05)
            cli.publish(topic, json.dumps(report(3, [tv()])), qos=1)
            time.sleep(1.0)
            # accepted and refused in turns (two reporters on one broker, say): 429 and 409 come in
            # turns, and each code warns at most once a minute
            for seq in (4, 5):
                time.sleep(GAP_S + 0.05)
                cli.publish(topic, json.dumps(report(seq, [tv(app="W%d" % seq)])), qos=1)
                cli.publish(topic, json.dumps(report(seq, [tv(app="W%d" % seq)])), qos=1)  # within a second: 429
                wait_entry(hub, "1", lambda e, a="W%d" % seq: e.get("app") == a, 4)
                time.sleep(GAP_S + 0.05)  # past the one-a-second limit: the repeat gets the 409
                cli.publish(topic, json.dumps(report(seq, [tv(app="W%d" % seq)])), qos=1)
                time.sleep(0.5)
            # the device_state action on <base>/cmd answers on <base>/cmd/response (8.1, 13.6)
            cli.subscribe(BASE + "/cmd/response")
            time.sleep(GAP_S + 0.05)
            msg = report(6, [tv(app="Cmd")])
            msg.update({"id": "ds1", "action": "device_state"})
            cli.publish(BASE + "/cmd", json.dumps(msg), qos=1)
            m = cli.wait_for(BASE + "/cmd/response", 5, lambda p: json.loads(p).get("id") == "ds1")
            r = json.loads(m[1]) if m else {}
            check(r.get("ok") is True and r.get("accepted") == 1 and r.get("rejected") == [],
                  "<base>/cmd device_state: accepted, with the answer fields", str(r))
            check(wait_entry(hub, "1", lambda e: e.get("app") == "Cmd", 4) is not None, "and applied")
            time.sleep(GAP_S + 0.05)
            msg.update({"id": "ds2"})
            cli.publish(BASE + "/cmd", json.dumps(msg), qos=1)
            m = cli.wait_for(BASE + "/cmd/response", 5, lambda p: json.loads(p).get("id") == "ds2")
            r = json.loads(m[1]) if m else {}
            check(r.get("ok") is False and r.get("last_seq") == 6 and r.get("error") == "seq not newer",
                  "<base>/cmd device_state: a 409 carries last_seq", str(r))
            cli.close()
        with open(log, "rb") as f:
            text = f.read().decode("utf-8", "replace")
        check("MQTT device_state/report refused (409): seq not newer" in text, "a refusal over MQTT is logged")
        warns = text.count("[!] MQTT device_state/report refused (409)")
        warns429 = text.count("[!] MQTT device_state/report refused (429)")
        check(warns429 == 1, "two 429s in turn with 409s within a minute: one warning", str(warns429))
        check(warns == 1,
              "three 409s between accepted reports within a minute: one warning", str(warns))
        check("dropped a" in text, "the client logged the dropped packet")
        check("MQTT device_state/report: a retained report is ignored" in text and
              "MQTT cmd device_state: a retained report is ignored" in text,
              "the ignored retained reports are logged, both topics")
    finally:
        broker.close()
        try:
            os.unlink(log)
        except OSError:
            pass


if __name__ == "__main__":
    test_rest_and_ws()
    test_audio_file()
    test_user_role()
    test_mqtt()
    if failed:
        print("[-] test_device_state_reports: %d failed" % failed)
        sys.exit(1)
    print("[+] test_device_state_reports: all passed")
