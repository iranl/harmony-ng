#!/usr/bin/env python3
"""
The ha transport (docs/API.md 12.4) against hub_daemon_test, for the points of iranl's reviews of
#553 that the daemon decides: a macro's Home Assistant steps keep the caller's route, origin and
slot (12.1's refusals apply to them as to the command itself). Same fake bridge as
tests/test_ha_transport.py, on its own port.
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

T.PORT = 8963
LEGACY_PORT = 18088
BASE = "harmony/hareview"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def legacy_hold(dev, command, status="press"):
    """holdAction on this test's port 8088; the reply (or None)"""
    act = '{"command":: "%s","type":: "IRCommand","deviceId":: "%s"}' % (command, dev)
    ws = T.WsClient("127.0.0.1", LEGACY_PORT, path="/?domain=svcs.myharmony.com&hubId=%s" % T.REMOTE_ID, timeout=5.0)
    rid = "cmd-%d" % int(time.time() * 1000)
    ws.send_json({"hubId": str(T.REMOTE_ID), "timeout": 5, "hbus": {
        "cmd": "vnd.logitech.harmony/vnd.logitech.harmony.engine?holdAction", "id": rid,
        "params": {"status": status, "timestamp": "0", "verb": "render", "action": act}}})
    deadline = time.time() + 1.0
    reply = None
    while time.time() < deadline:
        try:
            m = ws.recv_json(timeout=max(0.05, deadline - time.time()))
        except Exception:
            break
        if m is None:
            break
        if m.get("id") == rid:
            reply = m
            break
    ws.close()
    return reply


def main():
    tmp = tempfile.mkdtemp(prefix="ha_review_")
    sock = os.path.join(tmp, "keys.sock")
    log = os.path.join(tmp, "hub.log")
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "hareview", "haDiscovery": False}
    seq = [0]

    def key(slot, action, dev, command, button="VolumeUp"):
        seq[0] += 1
        d = {"seq": seq[0], "ts": int(time.monotonic() * 1000), "slot": slot, "button": button,
             "action": action, "deviceId": dev, "command": command}
        k = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        k.sendto(json.dumps(d).encode(), sock)
        k.close()

    print("[-] ha transport, review points of #553")
    with HubHarness(port=T.PORT, host=T.HOST, log_path=log,
                    env={"HARMONY_MQTT_LIVE": "1", "HARMONY_TEST_HA_TIMEOUT_MS": str(T.TIMEOUT_MS)},
                    args=["--key-socket", sock, "--legacy-port", str(LEGACY_PORT), "--ssdp-port", "0"],
                    extra_config_files={"users.json": T.USERS, "settings.json": T.settings_legacy()},
                    extra_data_files={"mqtt.json": mqtt_cfg},
                    extra_root_files={"luaworks/provision/preferences": {"remoteId": T.REMOTE_ID, "accountId": 42}}) as hub:
        st, r = T.call("POST", "/api/auth/token", {"username": "admin", "password": "secret123"})
        session = r.get("access_token") if isinstance(r, dict) else None
        st, r = T.call("POST", "/api/auth/tokens", {"name": "ha-bridge", "role": "admin"}, session)
        admin_tok = r.get("token") if isinstance(r, dict) else None
        check(session and admin_tok, "session and admin token", str(r))

        br = T.FakeBridge(admin_tok)
        ack = br.catalog([T.LIGHTS, T.MEDIA])
        ids = {d["key"]: d["deviceId"] for d in (ack or {}).get("devices") or []}
        lights, media = ids.get(T.LIGHTS["key"]), ids.get(T.MEDIA["key"])
        check(ack and ack.get("ok") is True and lights and media, "catalog accepted", str(ack)[:300])
        br.start()

        # a Combined device with Home Assistant commands and a macro whose step is one of them
        st, r = T.call("POST", "/api/device-save", {"name": "Review combo", "type": "Combined",
                                                    "transports": ["ir", "ha"]}, session)
        combo = (r or {}).get("deviceId")
        saved = []
        for body in ({"name": "LampOn", "transport": "ha", "ha": {"device": lights, "key": "on"}},
                     {"name": "LampMacro", "transport": "macro",
                      "macroSteps": [{"type": "command", "command": "LampOn", "transport": "ha"}]},
                     # fire once by its class (set below): a press is sent as a tap (cmd_class.h)
                     {"name": "SlowOnce", "transport": "ha", "ha": {"device": lights, "key": "slow1"}},
                     # a step command (BrightUp, class step), and the same with an explicit class
                     {"name": "LampUp", "transport": "ha", "ha": {"device": lights, "key": "up"}},
                     {"name": "LampUpOnce", "transport": "ha", "ha": {"device": lights, "key": "up"}},
                     {"name": "LampTwice", "transport": "macro",
                      "macroSteps": [{"type": "command", "command": "LampOn", "transport": "ha"},
                                     {"type": "delay", "delay": 1500},
                                     {"type": "command", "command": "LampOn", "transport": "ha"}]}):
            st, r = T.call("POST", "/api/command-save", dict(body, deviceId=combo), session)
            saved.append((st, r))
        check(combo and all(s == 200 for s, _ in saved), "Combined device with ha commands and a macro saved", str(saved))
        # an explicit commandClass on an ha command: command-save keeps only the pointer (12.3),
        # a stored config keeps the class (config_sanitize.c): written there, then reloaded
        path = os.path.join(hub.data_dir, "config", "devices.json")
        with open(path) as f:
            devs = json.load(f)
        for d in devs.get("devices", []):
            for c in d.get("commands", []) if str(d.get("id")) == str(combo) else []:
                if c.get("name") in ("SlowOnce", "LampUpOnce"):
                    c["commandClass"] = "fire_once"
        with open(path, "w") as f:
            json.dump(devs, f)
        st, r = T.call("POST", "/api/reload", {}, session)
        st2, r2 = T.call("GET", "/api/devices", None, session)
        dl = r2 if isinstance(r2, list) else (r2 or {}).get("devices") or []
        classes = sorted(c.get("commandClass", "") for d in dl if str(d.get("id")) == str(combo)
                         for c in d.get("commands", []) if c.get("name") in ("SlowOnce", "LampUpOnce"))
        check(st == 200 and classes == ["fire_once", "fire_once"], "commandClass fire_once stored on two ha commands",
              "%s %s %s" % (st, r, classes))
        time.sleep(0.3)

        # ---- 1. a macro's Home Assistant step keeps the caller's route, origin and slot
        m = br.mark()
        st, r = T.send(combo, "LampMacro", session)
        got = br.wait_cmds(m, 1)
        check(st == 200 and [(x.get("commandKey"), x.get("origin")) for x in got] == [("on", "api")],
              "macro over REST: its ha step is sent, origin api", "%s %s %s" % (st, r, got))
        time.sleep(0.3)
        m = br.mark()
        key(2, "tap", combo, "LampMacro")
        got = br.wait_cmds(m, 1)
        check([(x.get("commandKey"), x.get("origin"), x.get("slot")) for x in got] == [("on", "remote", 2)],
              "macro from a remote key: its ha step carries origin remote and the slot",
              str([(x.get("commandKey"), x.get("origin"), x.get("slot")) for x in got]))
        time.sleep(0.3)
        m = br.mark()
        lt0 = len(T.log_text(log))
        rep = legacy_hold(combo, "LampMacro")
        time.sleep(0.8)
        delta = T.log_text(log)[lt0:]
        check(br.since(m) == [] and "Command 'LampOn' of device 'Review combo' not sent: Home Assistant devices are not available on port 8088" in delta,
              "macro from port 8088 holdAction: its ha step is refused (403 rule), nothing sent, logged",
              "%s %s %s" % (rep, br.since(m), delta[-400:]))
        cmdc = MockClient("127.0.0.1", broker.port, "reviewer")
        cmdc.subscribe(BASE + "/cmd/response")
        time.sleep(0.3)
        m = br.mark()
        lt0 = len(T.log_text(log))
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "send_command", "deviceId": combo, "command": "LampMacro",
                                                "id": "r1"}), qos=1)
        cmdc.wait_for(BASE + "/cmd/response", 5, lambda p: b'"r1"' in p)
        time.sleep(0.8)
        delta = T.log_text(log)[lt0:]
        check(br.since(m) == [] and "Command 'LampOn' of device 'Review combo' not sent: " in delta
              and "user name and a password" in delta,
              "macro over MQTT without a broker login: its ha step is refused, nothing sent, logged",
              "%s %s" % (br.since(m), delta[-400:]))
        cmdc.close()
        # with a broker login: sent, origin mqtt; the login is read again at each step, so a login
        # removed while the macro waits refuses its later step (as for a queued job)
        st, r = T.call("POST", "/api/mqtt-save", dict(mqtt_cfg, username="hub", password="pw"), session)
        time.sleep(1.5)
        cmdc = MockClient("127.0.0.1", broker.port, "reviewer2")
        cmdc.subscribe(BASE + "/cmd/response")
        time.sleep(0.3)
        m = br.mark()
        cmdc.publish(BASE + "/cmd", json.dumps({"action": "send_command", "deviceId": combo, "command": "LampTwice",
                                                "id": "r2"}), qos=1)
        first = br.wait_cmds(m, 1, 3.0)
        st2, r2 = T.call("POST", "/api/mqtt-save", dict(mqtt_cfg, username="", password=""), session)
        time.sleep(2.2)
        got = br.since(m)
        check(st == 200 and st2 == 200 and [(x.get("commandKey"), x.get("origin")) for x in first[:1]] == [("on", "mqtt")]
              and len(got) == 1, "macro over MQTT with a broker login: origin mqtt; the login gone, the later step refused",
              "%s %s" % (first, got))
        cmdc.close()
        T.call("POST", "/api/mqtt-save", dict(mqtt_cfg, username="hub", password="pw"), session)
        time.sleep(1.5)

        # ---- 3. a held step command of a Combined device steps as on the HomeAssistant device
        def held(dev, command, beats=4):
            time.sleep(1.2)
            m = br.mark()
            key(1, "press", dev, command)
            for _ in range(beats):
                time.sleep(0.3)
                key(1, "hold", dev, command)
            time.sleep(0.1)
            key(1, "release", dev, command)
            time.sleep(0.4)
            return [(x.get("commandKey"), x.get("origin")) for x in br.since(m)]
        own = held(lights, "BrightUp")
        combined = held(combo, "LampUp")
        once = held(combo, "LampUpOnce")
        check(len(own) >= 3 and len(combined) >= 3 and all(x == ("up", "remote") for x in own + combined),
              "held step key: a Combined ha command ticks as the HomeAssistant device's own command",
              "%s %s" % (own, combined))
        check(once == [("up", "remote")], "held step key with commandClass fire_once: sent once", str(once))

        # ---- 4. a press is answered at once (5.1, 12.4), also for a command that fires once,
        # whose press is sent as a tap: only the caller's own tap waits for the result
        time.sleep(0.3)
        m = br.mark()
        t0 = time.time()
        st, r = T.send(combo, "SlowOnce", session, action="press")
        el = time.time() - t0
        got = br.wait_cmds(m, 1)
        check(st == 200 and el < 0.5 and len(got) == 1,
              "REST press of a fire-once command: sent, answered at once", "%s %s %.2f %s" % (st, r, el, got))
        T.send(combo, "SlowOnce", session, action="release")
        time.sleep(1.2)  # its entry's time limit
        wsc = T.WsCaller(admin_tok)
        m = br.mark()
        a, el = wsc.ask({"action": "send_command", "deviceId": combo, "command": "SlowOnce", "cmdAction": "press"})
        got = br.wait_cmds(m, 1)
        check(a and a.get("ok") is True and el < 0.5 and len(got) == 1,
              "WebSocket press of a fire-once command: sent, acked at once", "%s %.2f %s" % (a, el, got))
        wsc.ask({"action": "send_command", "deviceId": combo, "command": "SlowOnce", "cmdAction": "release"})
        time.sleep(1.2)
        m = br.mark()
        t0 = time.time()
        st, r = T.send(combo, "SlowOnce", session)
        el = time.time() - t0
        check(st == 504 and el >= T.TIMEOUT_MS / 1000.0 - 0.1,
              "REST tap of the same command still waits for its result (504)", "%s %s %.2f" % (st, r, el))

        # ---- 5. a wrong value over WebSocket: "value out of range", as POST /api/ir-send answers
        time.sleep(1.2)
        got = []
        for dev, command, value in ((lights, "Brightness", 1.5), (media, "Source", "HDMI 3")):
            a, _ = wsc.ask({"action": "send_command", "deviceId": dev, "command": command, "value": value})
            st, r = T.send(dev, command, session, value=value)
            got.append(((a or {}).get("code"), (a or {}).get("error"), st, (r or {}).get("error")))
        check(got == [(400, "value out of range", 400, "value out of range")] * 2,
              "WebSocket and REST: slider 1.5 and an unknown select option answer value out of range", str(got))
        a, _ = wsc.ask({"action": "send_command", "deviceId": "1", "command": "VolumeUp", "value": 1.5})
        check(a and a.get("code") == 400 and a.get("error") == "value must be an integer",
              "WebSocket: a non-integer value to another device is still value must be an integer", str(a))

        # ---- 9. a hold of a Home Assistant command is never queued behind a running job: it
        # ticks the held key now, and nothing keeps stepping after the release (12.4)
        time.sleep(1.2)
        m = br.mark()
        wsc.ask({"action": "send_command", "deviceId": lights, "command": "BrightUp", "cmdAction": "press"})
        a, _ = wsc.ask({"action": "send_command", "deviceId": lights, "command": ["StepA", "StepB"],
                        "delay_secs": 2.0})
        for _ in range(4):
            time.sleep(0.3)
            wsc.ask({"action": "send_command", "deviceId": lights, "command": "BrightUp", "cmdAction": "hold"})
        wsc.ask({"action": "send_command", "deviceId": lights, "command": "BrightUp", "cmdAction": "release"})
        released = time.monotonic()
        time.sleep(2.5)  # the job ends; anything queued behind it goes out
        ups = [(round(t - released, 2), x.get("commandKey")) for t, x in br.timed_since(m) if x.get("commandKey") == "up"]
        steps = [x.get("commandKey") for x in br.since(m) if x.get("commandKey") in ("a", "b")]
        check(a and a.get("ok") is True and steps == ["a", "b"] and len(ups) >= 2 and all(t < 0.3 for t, _ in ups),
              "WebSocket holds while a job runs: they tick the held key, none goes out after the release",
              "%s %s %s" % (a, steps, ups))
        # the MQTT topic <base>/send_command with "action": "repeat": a hold beat, never a tap of
        # its own (a held key whose command is unanswered sends no tick)
        time.sleep(1.2)
        cmdc = MockClient("127.0.0.1", broker.port, "reviewer3")
        time.sleep(0.3)
        m = br.mark()
        topic = BASE + "/send_command"
        cmdc.publish(topic, json.dumps({"device_id": lights, "command": "SlowUp", "action": "press"}), qos=1)
        br.wait_cmds(m, 1, 2.0)
        for _ in range(3):
            time.sleep(0.25)
            cmdc.publish(topic, json.dumps({"device_id": lights, "command": "SlowUp", "action": "repeat"}), qos=1)
        cmdc.publish(topic, json.dumps({"device_id": lights, "command": "SlowUp", "action": "release"}), qos=1)
        time.sleep(0.8)
        got = [(x.get("commandKey"), x.get("origin")) for x in br.since(m)]
        check(got == [("slowup", "mqtt")], "MQTT send_command topic: repeat beats of an unanswered held key send nothing",
              str(got))
        cmdc.close()
        wsc.close()

        # ---- 10. a step refused for its value carries 400 in activity_progress (as its REST send
        # answers), not the internal code: a later catalog dropped the option the step uses
        st, r = T.call("POST", "/api/activity-save", {
            "id": "40", "name": "Review value", "deviceIds": [media],
            "startSequence": [{"type": "Command", "deviceId": media, "command": "Source", "value": "HDMI 2"}],
            "stopSequence": []}, session)
        br.stop()
        media_less = dict(T.MEDIA, commands=[T.cmd("source", "Source", "select", "input", options=["HDMI 1"])])
        ack = br.catalog([T.LIGHTS, media_less])
        br.start()
        wsc = T.WsCaller(admin_tok)
        wsc.collect(0.2)
        m = br.mark()
        T.call("POST", "/api/activity", {"activity": "40"}, session)
        prog = wsc.collect(4.0, lambda x: x.get("type") == "activity_progress")
        errs = [p.get("error") for p in prog if p.get("error")]
        check(st == 200 and ack and ack.get("ok") is True and errs == [400] and br.since(m) == [],
              "an activity step whose option left the catalog: error 400 in activity_progress, nothing sent",
              "%s %s %s %s" % (st, str(ack)[:120], errs, br.since(m)))
        T.call("POST", "/api/poweroff", {}, session)
        time.sleep(0.5)
        wsc.close()

        br.close()

    broker.close()
    shutil.rmtree(tmp, ignore_errors=True)
    print("[%s] ha transport review points: %d failed" % ("PASS" if not failed else "FAIL", failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
