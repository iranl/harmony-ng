#!/usr/bin/env python3
"""
Power one device (POST /api/device-power, the device_power action; docs/API.md 4.4b, roadmap
3.13), hub_daemon in --dry-run on its own mock root (sends read from its log):

- the steps are those an activity switch sends for the device: its power sequence (with the
  plugin a step names), else PowerOn / PowerOff, else PowerToggle / Power; holds; the warm-up
  (powerOnDelay) after a power on; the close of the Bluetooth link after a power off; the dry run
  lists the same steps as an activity's dry run and sends nothing
- an always-on device sends nothing (a power off still closes its Bluetooth link); a device
  without power commands sends nothing; both say why
- a power toggle is left out when the device state already shows the result (probe on a local
  listener: on, then off); with "unknown" (an "ha" source without reports) or no state source
  the toggle is sent
- the steps run in the activity the Hub is in: no activity change, no activity_progress frame,
  sending true while they run
- 409 while an activity switch runs (a dry run still answers), and for a second device job; an
  activity switch asked during a job waits behind it and starts after it; Help is refused during
  a job
- 400, 404; REST, WebSocket and MQTT; the user role; the capability
- the cases of iranl's review (review part): a PowerOff sent whatever the state says, the state
  leaves nothing out during the device's own job, a configured PowerOff activity's toggles during a
  takeover, a switch queued behind a job knows which way it powered the device, a power on that
  failed is not counted, a power off's closing wait is not a warm-up, commands that overrun keep
  the warm-up, five devices warming up at once
- the cases of iranl's re-review (review2 part): only a power command that could not be sent
  counts (a failed input after the toggle does not); a failed power off puts back what the device
  was counted as before it; a job that sends none of the device's power steps (always on: the link
  close only) does not count it as powered off
- the texts of the steps (descriptions, command names) end on a whole UTF-8 character in the plan
  and the button events (utf8 part, #592)
- Home Assistant devices (ha part, 12.4, with a fake bridge): a job's Home Assistant steps go out
  with the origin of the request (REST and WebSocket api, MQTT mqtt), never activity; with
  authentication off (REST, WebSocket, MQTT), and over MQTT without a broker login, the request
  is refused as a direct command from there would be (403) and nothing reaches the bridge, for a
  HomeAssistant device and a Combined device's "ha" power command; over MQTT the broker login is
  read again when each step goes out; power commands by class (a scene named "Power" is not
  one, a toggle named "Flip" is: chosen, left out when the state shows the result, not sent again
  by an activity that takes the job over or a power off queued behind it, and when it cannot be
  sent the device is not counted as on); a dry run without a bridge marks the step notSent
Everything is local: no LAN, no device.
"""

import http.client
import json
import os
import shutil
import socket
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG, source_address_for  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402
from key_pipe_reader import KeyPipeReader  # noqa: E402

PORT = 9351
# a whole Pronto code (the sample TV's PowerOn), so the dry-run sender takes every IR command
PRONTO = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))["devices"][0]["commands"][0]["raw"]
PORT_AUTH = 9352
PORT_RULES = 9353
PORT_REVIEW = 9354
PORT_REVIEW2 = 9355
PORT_UTF8 = 9356
PORT_HA = 9357
BASE = "harmony"
STREAMER = "00:11:22:33:44:55"  # placeholder
SPEAKER = "00:11:22:33:44:66"   # placeholder

failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)[:600]))
    if not cond:
        failures.append(name)


class Listener:
    """A local TCP server: accepts and closes (a probe target that answers)"""

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(16)
        self.port = self.sock.getsockname()[1]
        self.stop = False
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        self.sock.settimeout(0.2)
        while not self.stop:
            try:
                c, _ = self.sock.accept()
            except OSError:
                continue
            c.close()

    def close(self):
        self.stop = True
        self.sock.close()


def devices(probe_port):
    return {"devices": [
        {"id": "1", "name": "TV", "type": "Television", "powerOnDelay": 1200, "interDeviceDelay": 300,
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7},
                      {"name": "PowerOff", "raw": PRONTO, "port": 7},
                      {"name": "InputHdmi1", "raw": PRONTO, "port": 7}]},
        {"id": "2", "name": "Player", "type": "MediaPlayer", "powerOnDelay": 0, "stateSource": "probe",
         "stateProbe": {"host": "127.0.0.1", "port": probe_port},
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "2", "command": "PowerToggle"}, {"type": "Delay", "delay": 300}]},
        {"id": "3", "name": "Streamer", "type": "BT", "bdaddr": STREAMER, "powerOnDelay": 0,
         "commands": [{"name": "Home", "raw": "HID:0C:0223"}, {"name": "Sleep", "raw": "HID:0C:0032"}],
         "powerOnSequence": [{"type": "Command", "deviceId": "3", "command": "Home"}, {"type": "Delay", "delay": 400}],
         "powerOffSequence": [{"type": "Command", "deviceId": "3", "command": "Sleep", "hold": 300}]},
        {"id": "4", "name": "Soundbar", "type": "AudioReceiver", "isPowerAlwaysOn": True, "bdaddr": SPEAKER,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}]},
        {"id": "5", "name": "Lamp", "type": "Switch", "commands": [{"name": "Toggle", "raw": PRONTO, "port": 7}]},
        {"id": "6", "name": "Projector", "type": "Projector", "powerOnDelay": 0, "stateSource": "ha",
         "commands": [{"name": "Power", "raw": PRONTO, "port": 7}]},
        {"id": "8", "name": "Box", "type": "MediaPlayer", "powerOnDelay": 0, "stateSource": "probe",
         "stateProbe": {"host": "127.0.0.1", "port": probe_port},
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7}]},
        # its power sequence names a command it does not have: that step fails
        {"id": "9", "name": "Broken", "type": "Switch", "powerOnDelay": 0,
         "commands": [{"name": "Toggle", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "9", "command": "Missing"}]},
        # a sequence with a toggle and an input: on while on keeps the input, without a warm-up
        {"id": "10", "name": "Amp", "type": "AudioReceiver", "powerOnDelay": 800, "stateSource": "probe",
         "stateProbe": {"host": "127.0.0.1", "port": probe_port},
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}, {"name": "InputCd", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "10", "command": "PowerToggle"},
                             {"type": "Command", "deviceId": "10", "command": "InputCd"}]},
        # long gaps, so a request lands in its command gap or its warm-up on a slow runner too
        # two commands 1.5 s apart: a switch asked between them waits for the second one
        {"id": "90", "name": "TwoStep", "type": "Television", "powerOnDelay": 3000,
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7},
                      {"name": "InputHdmi1", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "90", "command": "PowerOn"}, {"type": "Delay", "delay": 1500},
                             {"type": "Command", "deviceId": "90", "command": "InputHdmi1"}],
         "powerOffSequence": [{"type": "Command", "deviceId": "90", "command": "PowerOff"}, {"type": "Delay", "delay": 1500},
                              {"type": "Command", "deviceId": "90", "command": "PowerOff"}]},
        {"id": "20", "name": "SlowTV", "type": "Television", "powerOnDelay": 3000, "interDeviceDelay": 1500,
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7},
                      {"name": "InputHdmi1", "raw": PRONTO, "port": 7}]},
        {"id": "7", "name": "Fan", "type": "Switch", "powerOnDelay": 0,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}]},
        # two plugins with a PowerOn each: the power sequence's step names kodi
        {"id": "59", "name": "Two", "type": "Combined", "transports": ["plugin"], "plugin": "samsung-tv",
         "powerOnDelay": 0, "plugins": {"samsung-tv": {"host": "10.0.0.91"}, "kodi": {"host": "10.0.0.92"}},
         "commands": [{"name": "PowerOn", "transport": "plugin", "plugin": "samsung-tv", "keyCode": "PLUGIN:samsung-tv:KEY_POWERON"},
                      {"name": "PowerOn", "transport": "plugin", "plugin": "kodi", "keyCode": "PLUGIN:kodi:System.Wake"}],
         "powerOnSequence": [{"type": "Command", "deviceId": "59", "command": "PowerOn", "plugin": "kodi"}]},
    ]}


ACTS = {"activities": [
    {"id": "10", "name": "Watch", "type": "Custom", "order": 1, "deviceIds": ["1"],
     "startSequence": [{"type": "Command", "deviceId": "1", "command": "InputHdmi1"}], "stopSequence": []},
    {"id": "11", "name": "Slow", "type": "Custom", "order": 2, "deviceIds": ["7"],
     "startSequence": [{"type": "Delay", "delay": 2500}], "stopSequence": []},
    # switched at once, its last command 1.5 s later (a background step)
    {"id": "12", "name": "Tail", "type": "Custom", "order": 3, "deviceIds": [],
     "startSequence": [{"type": "Switched"}, {"type": "Delay", "delay": 1500},
                       {"type": "Command", "deviceId": "1", "command": "InputHdmi1"}], "stopSequence": []},
]}


def config_dir(probe_port):
    d = tempfile.mkdtemp(prefix="device_power_")
    json.dump(devices(probe_port), open(os.path.join(d, "devices.json"), "w"))
    json.dump(ACTS, open(os.path.join(d, "activities.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    return d


def log_len(path):
    return len(open(path, errors="replace").read())


def log_since(path, mark):
    return open(path, errors="replace").read()[mark:]


def activity(hub, headers=None):
    st, s = hub.http_get("/api/activity", headers=headers)
    return s if isinstance(s, dict) and st == 200 else {"busy": "no answer %s" % st}


def wait_quiet(hub, timeout=10.0, headers=None):
    end = time.time() + timeout
    while time.time() < end:
        s = activity(hub, headers)
        if not s.get("busy") and not s.get("sending") and not s.get("queued"):
            return True
        time.sleep(0.05)
    return False


def wait_power(hub, dev, want, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        st, r = hub.http_get("/api/device-state?device=%s" % dev)
        es = r.get("devices", []) if isinstance(r, dict) else []
        if es and es[0].get("available") and es[0].get("power") == want:
            return True
        time.sleep(0.1)
    return False


def power(hub, dev, pw, dry=False, headers=None):
    body = {"device": dev, "power": pw}
    if dry:
        body["dry_run"] = True
    return hub.http_post("/api/device-power", body, headers=headers)


def descs(r):
    return [s.get("description") for s in r.get("steps", [])] if isinstance(r, dict) else None


def orch_steps(text):
    return [ln.split(": ", 1)[1].split(" (type=")[0] for ln in text.splitlines() if "Orch step" in ln and ": " in ln]


def ws_ask(ws, req, timeout=5.0):
    ws.send_json(req)
    end = time.time() + timeout
    while time.time() < end:
        m = ws.recv_json(timeout=max(0.1, end - time.time()))
        if m and m.get("type") == "ack" and m.get("msgId") == req.get("msgId"):
            return m
    return None


def main_checks():
    lsn = Listener()
    broker = MockBroker()
    cfg = config_dir(lsn.port)
    log_path = os.path.join(cfg, "hub.log")
    env = {"HARMONY_MQTT_LIVE": "1", "HARMONY_TEST_PROBE_INTERVAL_MS": "500",
           "HARMONY_TEST_NET_LOOPBACK_PORTS": str(lsn.port)}
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "harmony-test", "haDiscovery": False}
    try:
        with HubHarness(port=PORT, config_dir=cfg, log_path=log_path, env=env,
                        extra_data_files={"mqtt.json": mqtt_cfg}) as hub:
            # the key pipe's reader, as hub_btstack holds it: the Bluetooth keys of a job go out
            pipe = KeyPipeReader(hub.mock_dir)
            pipe.settle()
            print("[-] capability")
            st, s = hub.http_get("/api/status")
            check(st == 200 and "device_power" in s.get("capabilities", []), "GET /api/status lists device_power",
                  s.get("capabilities"))
            ws = hub.ws()
            snap = ws.recv_json(5)
            check(snap and "device_power" in snap.get("hub", {}).get("capabilities", []),
                  "the snapshot's hub.capabilities lists device_power")

            print("[-] dry run: the steps of an activity switch for that device, nothing sent")
            mark = log_len(log_path)
            st, r = power(hub, "1", "on", dry=True)
            check(st == 200 and r.get("ok") is True and r.get("state") == "dry_run" and r.get("device") == "1" and
                  r.get("name") == "TV" and r.get("power") == "on", "200, state dry_run", r)
            check(descs(r) == ["Power on TV", "Warmup delay 1200ms"] and r.get("durationMs") == 1500,
                  "PowerOn (interDeviceDelay 300), then the warm-up of 1200 ms: 1500 ms", r)
            st, a = hub.http_post("/api/activity", {"activity": "10", "dry_run": True})
            act_tv = [s for s in a.get("steps", []) if s.get("description") in ("Power on TV", "Warmup delay 1200ms")]
            check(r.get("steps") == act_tv, "the same steps as the activity's dry run lists for the TV", [r.get("steps"), act_tv])
            time.sleep(0.4)
            check(orch_steps(log_since(log_path, mark)) == [], "a dry run sends nothing")
            st, r = power(hub, "3", "off", dry=True)
            check(descs(r) == ["Power off Streamer: Sleep", "Power off Streamer: close the Bluetooth link"] and
                  r["steps"][0].get("holdMs") == 300 and r.get("durationMs") == 250 + 300 + 100,
                  "power-off sequence with its hold, then the close of the Bluetooth link", r)

            print("[-] power on: the steps run in the activity the Hub is in")
            ws.drain(0.3)
            mark = log_len(log_path)
            st, r = power(hub, "1", "on")
            check(st == 200 and r.get("state") == "started" and r.get("durationMs") == 1500 and r.get("reason") is None and
                  r.get("powerState") is None, "200 started, 1500 ms, no reason, powerState null (no state source)", r)
            s = activity(hub)
            check(s.get("activity") == "-1" and s.get("state") == 0 and s.get("busy") is False and s.get("sending") is True,
                  "while it runs: still PowerOff, not busy, sending", s)
            check(wait_quiet(hub), "the job ends")
            text = log_since(log_path, mark)
            check(orch_steps(text) == ["Power on TV", "Warmup delay 1200ms"], "the log shows both steps", orch_steps(text))
            check("Orch: device 1 powered on, 0 step(s) not sent" in text and "[!] Orch: step" not in text,
                  "every step went out", [ln for ln in text.splitlines() if "not sent" in ln])
            frames = ws.drain(0.5)
            check(not [f for f in frames if f.get("type") == "activity_progress"], "no activity_progress frame",
                  [f for f in frames if f.get("type") == "activity_progress"])
            states = [f for f in frames if f.get("type") == "activity_state"]
            check(states and all(f.get("activity") == "-1" and f.get("state") == 0 for f in states) and
                  [f.get("sending") for f in states] == [True, False],
                  "activity_state: PowerOff all along, sending true then false", states)
            s = activity(hub)
            check(s.get("activity") == "-1", "the activity did not change", s)

            print("[-] power off; sequences, plugins, Bluetooth")
            mark = log_len(log_path)
            st, r = power(hub, "1", "off")
            check(st == 200 and descs(r) == ["Power off TV"] and r.get("durationMs") == 300, "PowerOff, no warm-up", r)
            wait_quiet(hub)
            mark = log_len(log_path)
            pipe.clear()
            st, r = power(hub, "3", "on")
            check(st == 200 and descs(r) == ["Power on Streamer: Home", "Power on Streamer: Delay 400ms"],
                  "power-on sequence (no warm-up: powerOnDelay 0)", r)
            wait_quiet(hub)
            text = log_since(log_path, mark)
            check(orch_steps(text) == ["Power on Streamer: Home", "Power on Streamer: Delay 400ms"],
                  "the sequence ran", orch_steps(text))
            keys = [(c["target"], c["command"]) for c in pipe.wait(1)]
            check(keys[:1] == [(STREAMER, "CONSUMER 223")] and "Orch: device 3 powered on, 0 step(s) not sent" in text,
                  "the Home key went to the streamer's host on the key pipe, every step sent",
                  [keys, [ln for ln in text.splitlines() if "not sent" in ln]])
            mark = log_len(log_path)
            pipe.clear()
            st, r = power(hub, "3", "off")
            wait_quiet(hub)
            keys = [(c["target"], c["command"]) for c in pipe.wait(2)]
            check(keys[:2] == [(STREAMER, "CONSUMER_DOWN 32"), (STREAMER, "CONSUMER_UP")] and
                  "Orch: device 3 powered off, 0 step(s) not sent" in log_since(log_path, mark),
                  "the Sleep key went down and up on the streamer's host, every step sent",
                  [keys, [ln for ln in log_since(log_path, mark).splitlines() if "not sent" in ln]])
            lines = log_since(log_path, mark).splitlines()
            sleep_i = next((i for i, ln in enumerate(lines) if "Orch step" in ln and "Power off Streamer: Sleep" in ln), -1)
            disc_i = next((i for i, ln in enumerate(lines) if "disconnect_host %s" % STREAMER in ln), -1)
            check(sleep_i >= 0 and disc_i > sleep_i, "the Bluetooth link is closed after the power-off step",
                  [ln for ln in lines if "Orch" in ln or "disconnect" in ln])
            mark = log_len(log_path)
            st, r = power(hub, "59", "on")
            wait_quiet(hub)
            text = log_since(log_path, mark)
            check("plugin=kodi dev=59 (Two) cmd=System.Wake" in text and "KEY_POWERON" not in text,
                  "a sequence step goes to the plugin it names", [ln for ln in text.splitlines() if "Plugin" in ln])

            print("[-] nothing to send")
            mark = log_len(log_path)
            st, r = power(hub, "4", "on")
            check(st == 200 and r.get("state") == "nothing_to_send" and r.get("reason") == "power_always_on" and
                  r.get("steps") == [], "always-on, on: nothing, reason power_always_on", r)
            st, r = power(hub, "4", "off")
            check(st == 200 and r.get("state") == "started" and r.get("reason") == "power_always_on" and
                  descs(r) == ["Power off Soundbar: close the Bluetooth link"],
                  "always-on, off: only the link close (as an activity's power off)", r)
            wait_quiet(hub)
            text = log_since(log_path, mark)
            check("disconnect_host %s" % SPEAKER in text and "PowerToggle" not in "".join(orch_steps(text)),
                  "its toggle is never sent", orch_steps(text))
            for pw in ("on", "off"):
                st, r = power(hub, "5", pw)
                check(st == 200 and r.get("state") == "nothing_to_send" and r.get("reason") == "no_power_commands" and
                      r.get("steps") == [] and r.get("durationMs") == 0, "no power command, %s: nothing to send" % pw, r)
            mark = log_len(log_path)
            st, r = power(hub, "9", "on")
            wait_quiet(hub)
            st, r = power(hub, "1", "off")
            wait_quiet(hub)
            text = log_since(log_path, mark)
            check("Orch: device 9 powered on, 1 step(s) not sent" in text and
                  "Orch: device 1 powered off, 0 step(s) not sent" in text,
                  "a step that fails is counted for its job only", [ln for ln in text.splitlines() if "not sent" in ln])

            print("[-] power toggles and the device state")
            st, r = power(hub, "7", "on")
            check(st == 200 and descs(r) == ["Power on Fan"] and r.get("powerState") is None,
                  "no state source: the toggle is sent", r)
            wait_quiet(hub)
            st, r = power(hub, "6", "off")
            check(st == 200 and descs(r) == ["Power off Projector"] and r["steps"][0].get("command") == "Power" and
                  r.get("powerState") == "unknown", "state unknown: the toggle (Power) is sent", r)
            wait_quiet(hub)
            seq = [0]

            def ha_report(avail, pw):
                seq[0] += 1
                return hub.http_post("/api/device-state", {"reporter": "ha", "session": 5, "seq": seq[0],
                                                           "states": [{"device": "6", "available": avail, "power": pw}]})
            st, r = ha_report(True, "on")
            check(st == 200, "Home Assistant reports the projector on", r)
            st, r = power(hub, "6", "on", dry=True)
            check(descs(r) == ["Power on Projector"] and r.get("powerState") == "on" and r.get("reason") is None,
                  "that can be from before the toggle that switched it off just now: it leaves nothing out (4.6b)", r)
            time.sleep(1.1)  # one report a second (API.md 13.4)
            st, r = ha_report(True, "off")
            check(st == 200, "then off", r)
            st, r = power(hub, "6", "off", dry=True)
            check(descs(r) == [] and r.get("powerState") == "off" and r.get("reason") == "already_off",
                  "that is what the toggle led to: it counts at once", r)
            time.sleep(1.1)  # one report a second (API.md 13.4)
            st, r = ha_report(True, "on")
            check(st == 200, "Home Assistant reports the projector on: a change, so it counts", r)
            st, r = power(hub, "6", "on")
            check(st == 200 and r.get("state") == "nothing_to_send" and r.get("reason") == "already_on" and
                  r.get("powerState") == "on", "reported on and asked on: the toggle named Power is left out", r)
            st, r = power(hub, "6", "off", dry=True)
            check(descs(r) == ["Power off Projector"] and r.get("powerState") == "on" and r.get("reason") is None,
                  "reported on and asked off: the toggle is sent", r)
            time.sleep(1.1)  # one report a second (API.md 13.4)
            st, r = ha_report(False, "unknown")
            check(st == 200, "and then not available", r)
            st, r = power(hub, "6", "on", dry=True)
            check(descs(r) == ["Power on Projector"] and r.get("powerState") == "unknown",
                  "reported not available: unknown, the toggle is sent", r)
            check(wait_power(hub, "2", "on"), "the player's probe says on")
            check(wait_power(hub, "8", "on"), "the box's probe says on")
            check(wait_power(hub, "10", "on"), "the amp's probe says on")
            st, r = power(hub, "10", "on", dry=True)
            check(st == 200 and descs(r) == ["Power on Amp: InputCd"] and r.get("reason") == "already_on",
                  "on and asked on: the toggle is left out, the input stays, no warm-up", r)
            mark = log_len(log_path)
            st, r = power(hub, "8", "on")
            check(st == 200 and r.get("state") == "started" and descs(r) == ["Power on Box"] and
                  r.get("powerState") == "on" and r.get("reason") is None,
                  "probe says on and asked on: the discrete PowerOn is sent", r)
            wait_quiet(hub)
            check(orch_steps(log_since(log_path, mark)) == ["Power on Box"], "it went out", orch_steps(log_since(log_path, mark)))
            st, r = power(hub, "8", "off", dry=True)
            check(descs(r) == ["Power off Box"] and r.get("reason") is None, "probe says on and asked off: PowerOff sent", r)
            mark = log_len(log_path)
            st, r = power(hub, "2", "on")
            check(st == 200 and r.get("state") == "nothing_to_send" and r.get("reason") == "already_on" and
                  r.get("powerState") == "on" and r.get("steps") == [] and r.get("durationMs") == 0,
                  "on and asked on: the toggle is left out, and its sequence's delay with it", r)
            st, r = power(hub, "2", "on", dry=True)
            check(st == 200 and r.get("steps") == [] and r.get("reason") == "already_on", "the dry run says the same", r)
            time.sleep(0.3)
            check("PowerToggle" not in log_since(log_path, mark), "nothing was sent")
            st, r = power(hub, "2", "off")
            check(st == 200 and descs(r) == ["Power off Player"] and r.get("reason") is None,
                  "on and asked off: the toggle is sent", r)
            wait_quiet(hub)
            lsn.close()
            check(wait_power(hub, "2", "off"), "the listener closed: the probe says off")
            st, r = power(hub, "2", "off")
            check(st == 200 and r.get("state") == "nothing_to_send" and r.get("reason") == "already_off" and
                  r.get("powerState") == "off", "off and asked off: the toggle is left out", r)
            st, r = power(hub, "2", "on")
            check(st == 200 and descs(r) == ["Power on Player: PowerToggle", "Power on Player: Delay 300ms"],
                  "off and asked on: the sequence with its toggle is sent", r)
            wait_quiet(hub)

            print("[-] busy")
            st, _ = hub.http_post("/api/activity", {"activity": "11"})
            time.sleep(0.3)
            st, r = power(hub, "1", "on")
            check(st == 409 and r.get("ok") is False and r.get("busy") == "activity_switch" and r.get("busyId") == "11" and
                  "11" in r.get("error", ""), "during an activity switch: 409 naming it", r)
            st, r = power(hub, "1", "on", dry=True)
            check(st == 200 and r.get("state") == "dry_run", "a dry run still answers", r)
            st, r = power(hub, "5", "on")
            check(st == 200 and r.get("state") == "nothing_to_send", "a request that sends nothing still answers", r)
            check(wait_quiet(hub), "activity 11 started")
            mark = log_len(log_path)
            st, r = power(hub, "90", "on")
            check(st == 200 and r.get("state") == "started" and isinstance(r.get("jobId"), int),
                  "power the two-step TV in activity 11: started, with a job id", r)
            st2, r2 = power(hub, "3", "on")
            check(st2 == 409 and r2.get("busy") == "device_power" and r2.get("busyId") == "90",
                  "a second device job while its commands go out: 409 naming the first", r2)
            st3, r3 = hub.http_post("/api/activity/help", {})
            check(st3 == 409, "Help during a job: 409", r3)
            st, r = hub.http_post("/api/activity", {"activity": "10"})
            check(st == 200 and r.get("state") == "queued", "an activity switch during the job's commands is queued", r)
            s = activity(hub)
            check(s.get("activity") == "11" and s.get("queued") == "10" and s.get("busy") is False and s.get("sending") is True,
                  "GET /api/activity: still 11, 10 queued, sending", s)
            w0, w1 = wait_log(log_path, mark, "Power on TwoStep: InputHdmi1 (type=2")
            q0, q1 = wait_log(log_path, mark, "Orch: starting the queued request 10")
            check(w1 is not None and q1 is not None and q1 - w0 < 1.0,
                  "10 starts when the job's last command is out, not after its 3 s of warm-up", [w0, w1, q1])
            check(wait_quiet(hub), "then 10 runs")
            text = log_since(log_path, mark)
            steps = orch_steps(text)
            last = steps.index("Power on TwoStep: InputHdmi1") if "Power on TwoStep: InputHdmi1" in steps else -1
            start = next((i for i, d in enumerate(steps) if d.startswith("Starting:")), -1)
            check(last >= 0 and start > last and "Warmup delay 3000ms" not in steps and "activity 10 takes over its warm-up" in text,
                  "the job's commands went out first, then the switch took over its warm-up",
                  [steps, [ln for ln in text.splitlines() if "takes over" in ln]])
            ws.drain(0.2)
            mark2 = log_len(log_path)
            st, r = power(hub, "90", "off")
            check(st == 200 and r.get("state") == "started", "the two-step TV off, in 10", r)
            hub.http_post("/api/activity", {"activity": "11"})
            frames = ws.drain(0.3)
            check(any(f.get("type") == "activity_state" and f.get("queued") == "11" for f in frames),
                  "the activity_state event says 11 is queued", [f for f in frames if f.get("type") == "activity_state"])
            hub.http_post("/api/activity", {"activity": "10"})
            s = activity(hub)
            frames = [f for f in ws.drain(0.3) if f.get("type") == "activity_state"]
            check(s.get("activity") == "10" and s.get("queued") is None and frames and frames[-1].get("queued") is None,
                  "asking for the activity the Hub is in drops the queued switch", [s, frames])
            check(wait_quiet(hub) and activity(hub).get("activity") == "10" and
                  not [x for x in orch_steps(log_since(log_path, mark2)) if x.startswith("Starting:")],
                  "11 never starts", orch_steps(log_since(log_path, mark2)))
            st, _ = hub.http_post("/api/activity", {"activity": "12"})
            end = time.time() + 5
            while time.time() < end and activity(hub).get("activity") != "12":
                time.sleep(0.02)
            s = activity(hub)
            st, r = power(hub, "1", "on")
            check(s.get("busy") is False and s.get("sending") is True and st == 409 and
                  r.get("busy") == "activity_switch" and r.get("busyId") == "12",
                  "switched, but its last command still to send: 409", [s, r])
            wait_quiet(hub)
            hub.http_post("/api/poweroff", {})
            wait_quiet(hub)
            mark = log_len(log_path)
            st, r = power(hub, "1", "on")
            hub.http_post("/api/activity-cancel", {})
            s = activity(hub)
            check(s.get("sending") is False and s.get("activity") == "-1", "a cancel ends the job", s)
            st, r = power(hub, "3", "on")
            check(st == 200 and r.get("state") == "started", "and a new job is accepted at once", r)
            wait_quiet(hub)

            print("[-] the running activity is removed during a job")
            hub.http_post("/api/activity", {"activity": "10"})
            check(wait_quiet(hub) and activity(hub).get("activity") == "10", "in activity 10")
            mark = log_len(log_path)
            st, r = power(hub, "1", "on")
            st, r = hub.http_post("/import", {"target": "activities", "payload": json.dumps(
                {"activities": [a for a in ACTS["activities"] if a["id"] != "10"]})}, timeout=15)
            check(st == 200, "an import without activity 10 during the job", r)
            check(wait_quiet(hub), "the job ends")
            end = time.time() + 5
            while time.time() < end and activity(hub).get("activity") != "-1":
                time.sleep(0.1)
            text = log_since(log_path, mark)
            check(activity(hub).get("activity") == "-1" and "activity 10 is no longer configured" in text,
                  "at its end the Hub sees 10 is gone: PowerOff",
                  [activity(hub), [ln for ln in text.splitlines() if "Orch" in ln]])
            st, r = hub.http_post("/import", {"target": "activities", "payload": json.dumps(ACTS)}, timeout=15)
            check(st == 200, "the activities back", r)
            time.sleep(1.2)

            print("[-] bad requests")
            st, r = power(hub, "99", "on")
            check(st == 404 and r.get("ok") is False and r.get("error") == "Device not found", "unknown device: 404", r)
            st, r = power(hub, "TV", "on")
            check(st == 404, "a device name is not an id: 404", r)
            for body, what in (({"power": "on"}, "no device"), ({"device": "1"}, "no power"),
                               ({"device": "1", "power": "ON"}, "power ON"), ({"device": "1", "power": True}, "power true"),
                               ({"device": ["1"], "power": "on"}, "device a list")):
                st, r = hub.http_post("/api/device-power", body)
                check(st == 400 and r.get("ok") is False, "400: %s" % what, r)
            st, r = hub.http_post("/api/device-power", {"device": "x" * 40, "power": "on"})
            check(st == 400 and r.get("error") == "device is not a device id", "an id too long: 400, not an id", r)
            for bad in (-1, 1e20, 1.5):
                st, r = hub.http_post("/api/device-power", {"device": bad, "power": "on"})
                check(st == 400, "the number %r: 400" % bad, r)
            st, r = hub.http_post("/api/device-power", None, raw=b"not json")
            check(st == 400, "a body that is not JSON: 400", r)
            st, r = power(hub, 1, "off")
            check(st == 200 and r.get("device") == "1", "a number as the id", r)
            wait_quiet(hub)

            print("[-] WebSocket and MQTT")
            ws.drain(0.2)
            m = ws_ask(ws, {"action": "device_power", "device": "20", "power": "on", "msgId": 71})
            check(m and m.get("ok") is True and m.get("state") == "started" and m.get("durationMs") == 4500 and
                  len(m.get("steps", [])) == 2 and isinstance(m.get("jobId"), int),
                  "WebSocket device_power: ack with the reply's fields", m)
            m = ws_ask(ws, {"action": "device_power", "device": "3", "power": "on", "msgId": 72})
            check(m and m.get("ok") is False and m.get("code") == 409 and m.get("busy") == "device_power" and
                  m.get("busyId") == "20", "WebSocket 409 names the running job", m)
            m = ws_ask(ws, {"action": "device_power", "device": "99", "power": "on", "msgId": 73})
            check(m and m.get("code") == 404, "WebSocket 404", m)
            wait_quiet(hub)
            ws.close()
            deadline = time.time() + 10
            while time.time() < deadline and (BASE + "/status") not in broker.retained:
                time.sleep(0.1)
            cmd = MockClient("127.0.0.1", broker.port, "commander")
            cmd.subscribe(BASE + "/cmd/response")
            cmd.publish(BASE + "/cmd", json.dumps({"id": "p1", "action": "device_power", "device": "1", "power": "off",
                                                   "dry_run": True}), qos=1)
            got = cmd.wait_for(BASE + "/cmd/response", 5, lambda p: json.loads(p).get("id") == "p1")
            r = json.loads(got[1]) if got else None
            check(r and r.get("ok") is True and r.get("action") == "device_power" and r.get("state") == "dry_run" and
                  [s.get("description") for s in r.get("steps", [])] == ["Power off TV"],
                  "MQTT <base>/cmd device_power: cmd_response with the steps", r)
            replies = {}
            for rid, dev in (("p2", "20"), ("p3", "3")):
                cmd.publish(BASE + "/cmd", json.dumps({"id": rid, "action": "device_power", "device": dev, "power": "on"}),
                            qos=1)
                got = cmd.wait_for(BASE + "/cmd/response", 5, lambda p, rid=rid: json.loads(p).get("id") == rid)
                replies[rid] = json.loads(got[1]) if got else None
            check(replies["p2"] and replies["p2"].get("ok") is True and replies["p2"].get("state") == "started",
                  "MQTT: a real run starts", replies["p2"])
            check(replies["p3"] and replies["p3"].get("ok") is False and replies["p3"].get("code") == 409 and
                  replies["p3"].get("busy") == "device_power", "MQTT: a second device job is refused with 409",
                  replies["p3"])
            wait_quiet(hub)
            cmd.close()
            pipe.close()
    finally:
        lsn.close()
        broker.close()
        shutil.rmtree(cfg, ignore_errors=True)


def rules_devices(probe_port):
    probe = {"host": "127.0.0.1", "port": probe_port}
    devs = devices(probe_port)["devices"]
    devs += [
        # a device with a warm-up of its own, shorter than what is left of the slow TV's
        {"id": "21", "name": "Lamp2", "type": "Switch", "powerOnDelay": 500, "interDeviceDelay": 300,
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7}]},
        # a toggle only, no state source, long gaps
        {"id": "22", "name": "ToggleBox", "type": "MediaPlayer", "powerOnDelay": 2000, "interDeviceDelay": 1500,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}]},
        # on while on: the toggle goes, and the sequence's wait after it
        {"id": "23", "name": "Amp2", "type": "AudioReceiver", "powerOnDelay": 0, "stateSource": "probe", "stateProbe": probe,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}, {"name": "InputCd", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "23", "command": "PowerToggle"},
                             {"type": "Delay", "delay": 5000},
                             {"type": "Command", "deviceId": "23", "command": "InputCd"}]},
        # power sequences longer than the queue
        {"id": "24", "name": "Long", "type": "MediaPlayer", "powerOnDelay": 100, "bdaddr": "00:11:22:33:44:77",
         "commands": [{"name": "InputA", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "24", "command": "InputA"}] * 130,
         "powerOffSequence": [{"type": "Command", "deviceId": "24", "command": "InputA"}] * 130},
        # its PowerOn is a macro (a toggle, a wait, an input)
        {"id": "25", "name": "Mac", "type": "MediaPlayer", "powerOnDelay": 0, "interDeviceDelay": 300,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}, {"name": "Input", "raw": PRONTO, "port": 7},
                      {"name": "PowerOn", "transport": "macro",
                       "macroSteps": [{"command": "PowerToggle"}, {"type": "delay", "delay": 800}, {"command": "Input"}]}]},
        # the same with a state source and a warm-up
        {"id": "36", "name": "Mac2", "type": "MediaPlayer", "powerOnDelay": 400, "stateSource": "probe", "stateProbe": probe,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}, {"name": "Input", "raw": PRONTO, "port": 7},
                      {"name": "PowerOn", "transport": "macro",
                       "macroSteps": [{"command": "PowerToggle"}, {"type": "delay", "delay": 800}, {"command": "Input"}]}]},
        # a toggle, a wait and a discrete PowerOn in its sequence
        {"id": "37", "name": "Both", "type": "MediaPlayer", "powerOnDelay": 400, "stateSource": "probe", "stateProbe": probe,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}, {"name": "PowerOn", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "37", "command": "PowerToggle"}, {"type": "Delay", "delay": 900},
                             {"type": "Command", "deviceId": "37", "command": "PowerOn"}]},
        # discrete commands with a Home Assistant state, and with an assumed one
        {"id": "29", "name": "HaBox", "type": "MediaPlayer", "powerOnDelay": 400, "stateSource": "ha",
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7}]},
        {"id": "35", "name": "AssumedBox", "type": "MediaPlayer", "powerOnDelay": 400, "stateSource": "assumed",
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7}]},
        # a power sequence of delays only: nothing to send
        {"id": "28", "name": "OnlyDelay", "type": "Switch", "powerOnDelay": 0,
         "commands": [{"name": "Other", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Delay", "delay": 400}]},
        # a power off whose sequence ends with a wait: that wait is not a warm-up
        {"id": "27", "name": "OffDelay", "type": "Switch", "powerOnDelay": 0, "interDeviceDelay": 300,
         "commands": [{"name": "PowerOff", "raw": PRONTO, "port": 7}],
         "powerOffSequence": [{"type": "Command", "deviceId": "27", "command": "PowerOff"},
                              {"type": "Delay", "delay": 2500}]},
        # discrete commands, a state source, a long warm-up
        {"id": "26", "name": "Box2", "type": "MediaPlayer", "powerOnDelay": 2500, "stateSource": "probe", "stateProbe": probe,
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7}]},
    ]
    return {"devices": devs}


RULES_ACTS = {"activities": [
    {"id": "30", "name": "UsesSlow", "type": "Custom", "order": 1, "deviceIds": ["20"],
     "startSequence": [{"type": "Command", "deviceId": "20", "command": "PowerOn"},
                       {"type": "Command", "deviceId": "20", "command": "InputHdmi1"}], "stopSequence": []},
    {"id": "32", "name": "UsesSlowPlain", "type": "Custom", "order": 3, "deviceIds": ["20"],
     "startSequence": [{"type": "Command", "deviceId": "20", "command": "InputHdmi1"}], "stopSequence": []},
    {"id": "31", "name": "Other", "type": "Custom", "order": 2, "deviceIds": ["7"],
     "startSequence": [{"type": "Delay", "delay": 300}], "stopSequence": []},
]}


def wait_log(path, mark, text, timeout=10.0):
    """Waits until text is in the log after mark; returns (last time it was not there, time seen)"""
    before = time.time()
    end = before + timeout
    while time.time() < end:
        if text in log_since(path, mark):
            return before, time.time()
        before = time.time()
        time.sleep(0.02)
    return before, None


def job_start(hub, dev, pw="on"):
    """Asks for a job; returns (time asked, time answered, status, reply)"""
    tb = time.time()
    st, r = power(hub, dev, pw)
    return tb, time.time(), st, r


def rules_checks():
    """The rules around a running job: the same device again, a takeover with a warm-up of its
    own, an activity switch during the warm-up, what a state that is already right leaves out"""
    lsn = Listener()
    d = tempfile.mkdtemp(prefix="device_power_rules_")
    json.dump(rules_devices(lsn.port), open(os.path.join(d, "devices.json"), "w"))
    json.dump(RULES_ACTS, open(os.path.join(d, "activities.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    log_path = os.path.join(d, "hub.log")
    env = {"HARMONY_TEST_PROBE_INTERVAL_MS": "500", "HARMONY_TEST_NET_LOOPBACK_PORTS": str(lsn.port)}
    try:
        with HubHarness(port=PORT_RULES, config_dir=d, log_path=log_path, env=env) as hub:
            print("[-] the job's own device asked again")
            mark = log_len(log_path)
            st, r = power(hub, "22", "on")
            job = r.get("jobId")
            check(st == 200 and r.get("state") == "started" and isinstance(job, int), "toggle device on: started", r)
            st, r = power(hub, "22", "on")
            check(st == 200 and r.get("state") == "running" and r.get("jobId") == job and r.get("steps") == [] and
                  r.get("durationMs", 0) > 0, "on again while its command goes out: running, the same job, nothing sent", r)
            wait_log(log_path, mark, "Warmup delay 2000ms (type=0")
            st, r = power(hub, "22", "on")
            check(st == 200 and r.get("state") == "running" and r.get("jobId") == job,
                  "on again during its warm-up: running, the same job", r)
            check(wait_quiet(hub), "the job ends")
            check(orch_steps(log_since(log_path, mark)).count("Power on ToggleBox") == 1,
                  "the toggle went out once", orch_steps(log_since(log_path, mark)))

            mark = log_len(log_path)
            st, r = power(hub, "20", "on")
            st2, r2 = power(hub, "20", "off")
            check(st2 == 409 and r2.get("busy") == "device_power" and r2.get("busyId") == "20",
                  "off while its power-on command goes out: 409", r2)
            wait_log(log_path, mark, "Warmup delay 3000ms (type=0")
            st2, r2 = power(hub, "20", "off")
            check(st2 == 200 and r2.get("state") == "started" and descs(r2) == ["Power off SlowTV"] and
                  r2.get("durationMs") == 1500 and r2.get("jobId") != r.get("jobId"),
                  "off during its own warm-up: taken over, the power off only, no wait for the warm-up", r2)
            check(wait_quiet(hub), "the job ends")
            check("device 20 powered on, 0 step(s) not sent; device 20 takes over its warm-up" in log_since(log_path, mark),
                  "the log says the power off took over", [ln for ln in log_since(log_path, mark).splitlines() if "Orch" in ln])

            print("[-] another device during the warm-up")
            mark = log_len(log_path)
            t0 = time.time()
            st, r = power(hub, "20", "on")
            w0, w1 = wait_log(log_path, mark, "Warmup delay 3000ms (type=0")
            tb, ta, st2, r2 = job_start(hub, "21")
            d2 = descs(r2) or []
            ms = int(d2[1][len("Warmup delay "):-2]) if len(d2) == 2 and d2[1].startswith("Warmup delay ") else -1
            # the TV is ready 3 s after its warm-up began; the lamp's own warm-up (500 ms) is lengthened to that
            lo, hi = (w0 + 3.0 - ta) * 1000 - 100, (w1 + 3.0 - tb) * 1000 + 100
            check(st2 == 200 and d2[:1] == ["Power on Lamp2"] and ms > 500 and lo <= r2.get("durationMs", 0) <= hi,
                  "a warm-up of its own, shorter than the rest of the TV's: lengthened to it", [r2, lo, hi])
            check(wait_quiet(hub) and time.time() - w0 >= 2.9, "the job ends with the TV's warm-up, not before",
                  time.time() - w0)
            hub.http_post("/api/activity", {"activity": "-1"})
            wait_quiet(hub)
            mark = log_len(log_path)
            st, r = power(hub, "20", "on")
            w0, w1 = wait_log(log_path, mark, "Warmup delay 3000ms (type=0")
            tb, ta, st2, r2 = job_start(hub, "7")
            d2 = descs(r2) or []
            lo, hi = (w0 + 3.0 - ta) * 1000 - 100, (w1 + 3.0 - tb) * 1000 + 100
            check(st2 == 200 and d2[:1] == ["Power on Fan"] and len(d2) == 2 and
                  d2[1].startswith("Wait for the warm-up of the devices powered on before: ") and
                  lo <= r2.get("durationMs", 0) <= hi,
                  "no warm-up of its own: a wait for the TV's warm-up, named for what it is", [r2, lo, hi])
            wait_quiet(hub)

            print("[-] a power off whose sequence ends with a wait")
            mark = log_len(log_path)
            st, r = power(hub, "27", "off")
            check(st == 200 and descs(r) == ["Power off OffDelay: PowerOff", "Power off OffDelay: Delay 2500ms"],
                  "power off, then the sequence's wait", r)
            wait_log(log_path, mark, "Power off OffDelay: Delay 2500ms (type=0")
            st2, r2 = power(hub, "7", "on")
            check(st2 == 409 and r2.get("busy") == "device_power" and r2.get("busyId") == "27",
                  "another device during that wait: 409 (only a warm-up after a power on is taken over)", r2)
            wait_quiet(hub)

            print("[-] an activity switch queued behind a job")
            hub.http_post("/api/activity", {"activity": "-1"})
            wait_quiet(hub)
            mark = log_len(log_path)
            t0 = time.time()
            st, r = power(hub, "90", "on")
            st, r = hub.http_post("/api/activity", {"activity": "31"})
            check(st == 200 and r.get("state") == "queued", "a switch while the job's commands go out: queued", r)
            w0, w1 = wait_log(log_path, mark, "Orch: starting the queued request 31")
            st2, r2 = power(hub, "26", "off")
            check(st2 == 409 and r2.get("busy") == "activity_switch",
                  "once the commands are out the switch runs: another device is refused, not let in before it", r2)
            end = time.time() + 10
            while time.time() < end and activity(hub).get("activity") != "31":
                time.sleep(0.05)
            check(activity(hub).get("activity") == "31" and w1 is not None and time.time() - w1 < 2.5 and
                  "activity 31 takes over its warm-up" in log_since(log_path, mark),
                  "the switch started when the commands were out, it did not wait for the warm-up", [w0, w1, time.time()])
            wait_quiet(hub)

            print("[-] an activity switch during a job's warm-up")
            hub.http_post("/api/activity", {"activity": "-1"})
            check(wait_quiet(hub) and activity(hub).get("activity") == "-1", "off")
            mark = log_len(log_path)
            t0 = time.time()
            st, r = power(hub, "20", "on")
            w0, w1 = wait_log(log_path, mark, "Warmup delay 3000ms (type=0")
            st, pv = hub.http_post("/api/activity", {"activity": "30", "dry_run": True})
            pdesc = [x.get("description") for x in pv.get("steps", [])]
            check("Power on SlowTV" not in pdesc and "Starting: PowerOn" not in pdesc and
                  any(x.startswith("Warmup delay ") for x in pdesc),
                  "the dry run: no power on of the TV, a wait for the rest of its warm-up", pdesc)
            tb = time.time()
            st, r = hub.http_post("/api/activity", {"activity": "30"})
            ta = time.time()
            check(st == 200 and r.get("state") != "queued", "the switch starts at once", r)
            end = time.time() + 10
            while time.time() < end and activity(hub).get("activity") != "30":
                time.sleep(0.05)
            check(wait_quiet(hub) and activity(hub).get("activity") == "30" and time.time() - w0 < 4.5,
                  "it reaches 30 when the TV is warm (3 s after its warm-up began), not after a second power on "
                  "and warm-up", time.time() - w0)
            text = log_since(log_path, mark)
            steps = orch_steps(text)
            warm = [x for x in steps[steps.index("Warmup delay 3000ms") + 1:]
                    if x.startswith("Warmup delay ")] if "Warmup delay 3000ms" in steps else []
            rest = int(warm[0][len("Warmup delay "):-2]) if warm else -1
            lo, hi = (w0 + 3.0 - ta) * 1000 - 100, (w1 + 3.0 - tb) * 1000 + 100
            check(steps.count("Power on SlowTV") == 1 and "Starting: PowerOn" not in steps and
                  "Starting: InputHdmi1" in steps and lo <= rest <= hi and
                  "activity 30 takes over its warm-up" in text and "device 20 counted as on" in text,
                  "the TV is counted as on: no second power on, the rest of its warm-up, then the input",
                  [steps, rest, lo, hi])
            hub.http_post("/api/activity", {"activity": "-1"})
            wait_quiet(hub)

            print("[-] the same, for an activity that powers the TV by its device list")
            mark = log_len(log_path)
            st, r = power(hub, "20", "on")
            w0, w1 = wait_log(log_path, mark, "Warmup delay 3000ms (type=0")
            time.sleep(0.3)  # asked at once, the rest can still be the whole 3000 ms
            tb = time.time()
            st, r = hub.http_post("/api/activity", {"activity": "32"})
            ta = time.time()
            check(wait_quiet(hub) and activity(hub).get("activity") == "32", "in 32")
            steps = orch_steps(log_since(log_path, mark))
            warm = [int(x[len("Warmup delay "):-2]) for x in steps if x.startswith("Warmup delay ")]
            lo, hi = (w0 + 3.0 - ta) * 1000 - 100, (w1 + 3.0 - tb) * 1000 + 100
            check(steps.count("Power on SlowTV") == 1 and "Starting: InputHdmi1" in steps and
                  len(warm) == 2 and warm[0] == 3000 and lo <= warm[1] <= hi,
                  "no second power on from the device list, the rest of the warm-up, then the input", [steps, lo, hi])
            hub.http_post("/api/activity", {"activity": "-1"})
            wait_quiet(hub)

            print("[-] a state that is already right")
            check(wait_power(hub, "26", "on") and wait_power(hub, "23", "on"), "the probes say on")
            st, r = power(hub, "26", "on")
            check(st == 200 and r.get("state") == "started" and r.get("reason") == "already_on" and
                  descs(r) == ["Power on Box2"] and r.get("powerState") == "on",
                  "measured (probe) on, asked on: the discrete PowerOn is sent, and only its warm-up left out", r)
            wait_quiet(hub)
            st, r = power(hub, "26", "off", dry=True)
            check(descs(r) == ["Power off Box2"] and r.get("reason") is None, "and asked off: PowerOff sent", r)
            st, r = hub.http_post("/api/device-state", {"reporter": "ha", "session": 1, "seq": 1,
                                                        "states": [{"device": "29", "available": True, "power": "on"}]})
            check(st == 200, "Home Assistant reports HaBox on", r)
            st, r = power(hub, "29", "on", dry=True)
            check(st == 200 and descs(r) == ["Power on HaBox"] and r.get("reason") == "already_on" and r.get("powerState") == "on",
                  "measured (ha) on, asked on: the discrete PowerOn is sent, without the warm-up", r)
            time.sleep(1.1)  # one report a second (API.md 13.4)
            st, r = hub.http_post("/api/device-state", {"reporter": "ha", "session": 1, "seq": 2,
                                                        "states": [{"device": "29", "available": True, "power": "off"}]})
            st, r = power(hub, "29", "off", dry=True)
            check(descs(r) == ["Power off HaBox"] and r.get("reason") is None and r.get("powerState") == "off",
                  "measured (ha) off, asked off: the discrete PowerOff is still sent (design 5.3: everything off "
                  "must work when the state lags the device)", r)
            time.sleep(1.1)
            st, r = hub.http_post("/api/device-state", {"reporter": "ha", "session": 1, "seq": 3,
                                                        "states": [{"device": "29", "available": False, "power": "unknown"}]})
            st, r = power(hub, "29", "on", dry=True)
            check(descs(r) == ["Power on HaBox", "Warmup delay 400ms"] and r.get("powerState") == "unknown" and
                  r.get("reason") is None, "unknown, asked on: the PowerOn and its warm-up are sent", r)
            st, r = power(hub, "35", "on", dry=True)
            check(descs(r) == ["Power on AssumedBox", "Warmup delay 400ms"] and r.get("powerState") is None and
                  r.get("reason") is None, "assumed (no measured state), asked on: sent", r)
            st, r = power(hub, "28", "on", dry=True)
            check(r.get("steps") == [] and r.get("reason") == "no_power_commands",
                  "a power sequence of delays only: nothing to send", r)
            st, r = power(hub, "23", "on", dry=True)
            check(st == 200 and descs(r) == ["Power on Amp2: InputCd"] and r.get("durationMs") == 250 and
                  r.get("reason") == "already_on", "a toggle left out takes the Delay after it with it", r)

            check(wait_power(hub, "37", "on"), "the probe says on")
            st, r = power(hub, "37", "on", dry=True)
            check(descs(r) == ["Power on Both: PowerOn"] and r.get("reason") == "already_on" and r.get("durationMs") == 250,
                  "a toggle and a PowerOn in one sequence: the toggle and its Delay are left out, the PowerOn is not", r)

            print("[-] power sequences longer than the queue")
            st, r = power(hub, "24", "on", dry=True)
            d2 = descs(r) or []
            check(st == 200 and len(d2) == 127 and d2[-1] == "Warmup delay 100ms" and
                  d2.count("Power on Long: InputA") == 126, "126 commands, then the warm-up", [len(d2), d2[-2:]])
            st, r = power(hub, "24", "off", dry=True)
            d2 = descs(r) or []
            check(st == 200 and len(d2) == 127 and d2[-1] == "Power off Long: close the Bluetooth link",
                  "126 commands, then the close of the Bluetooth link", [len(d2), d2[-2:]])

            print("[-] a power command that is a macro: its steps are the job's (docs/API.md 4.4b)")
            mark = log_len(log_path)
            st, r = power(hub, "25", "on")
            check(st == 200 and descs(r) == ["Power on Mac: PowerToggle", "Power on Mac: Delay 800ms", "Power on Mac: Input"] and
                  r.get("durationMs") == 1200 and r.get("reason") is None,
                  "the macro's toggle, wait and input are the job's steps, and its time is counted", r)
            check(wait_quiet(hub), "the job ends after the macro's last step")
            t_end = time.time()
            n_end = log_since(log_path, mark).count("IR Keycode simulated")
            time.sleep(1.5)
            n_after = log_since(log_path, mark).count("IR Keycode simulated")
            check(n_end == 2 and n_after == 2, "the macro's toggle and input both go out before the job ends",
                  [n_end, n_after, time.time() - t_end])

            check(wait_power(hub, "36", "on"), "the probe of the other one says on")
            st, r = power(hub, "36", "on", dry=True)
            check(descs(r) == [] and r.get("reason") == "already_on",
                  "a macro PowerOn with a toggle in it is left out as a toggle is: it would switch the device off", r)

            print("[-] /ir/device-power is a name of device-save, not of this route")
            st, r = hub.http_post("/ir/device-power", {"id": "7", "powerOnDelay": 600})
            s = activity(hub)
            check(st == 200 and s.get("sending") is False, "it stores the device's settings and sends nothing", [r, s])
            st, r = power(hub, "7", "on", dry=True)
            check(descs(r) == ["Power on Fan", "Warmup delay 600ms"], "the stored warm-up", r)
    finally:
        lsn.close()
        shutil.rmtree(d, ignore_errors=True)


def review_devices(probe_on, probe_off):
    """The devices of the review part (iranl's review of #556, 2026-12-14). probe_on: a port that
    answers (the probe says on), probe_off: one that does not (it says off)."""
    return {"devices": [
        # toggles only, a probe that lags the device (point 2)
        {"id": "40", "name": "ProbeOff", "type": "Television", "powerOnDelay": 3200, "interDeviceDelay": 1500,
         "stateSource": "probe", "stateProbe": {"host": "127.0.0.1", "port": probe_off},
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}]},
        {"id": "41", "name": "ProbeOn", "type": "Television", "powerOnDelay": 0, "interDeviceDelay": 1500,
         "stateSource": "probe", "stateProbe": {"host": "127.0.0.1", "port": probe_on},
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}]},
        # two commands 1.5 s apart: a switch asked between them waits for the second one
        {"id": "90", "name": "TwoStep", "type": "Television", "powerOnDelay": 3000,
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7},
                      {"name": "InputHdmi1", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "90", "command": "PowerOn"}, {"type": "Delay", "delay": 1500},
                             {"type": "Command", "deviceId": "90", "command": "InputHdmi1"}],
         "powerOffSequence": [{"type": "Command", "deviceId": "90", "command": "PowerOff"}, {"type": "Delay", "delay": 1500},
                              {"type": "Command", "deviceId": "90", "command": "PowerOff"}]},
        {"id": "20", "name": "SlowTV", "type": "Television", "powerOnDelay": 3000, "interDeviceDelay": 1500,
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7}]},
        {"id": "7", "name": "Fan", "type": "Switch", "powerOnDelay": 0,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}]},
        # a power off whose sequence ends with a wait (point 6)
        {"id": "27", "name": "OffDelay", "type": "Switch", "powerOnDelay": 0, "interDeviceDelay": 300,
         "commands": [{"name": "PowerOff", "raw": PRONTO, "port": 7}],
         "powerOffSequence": [{"type": "Command", "deviceId": "27", "command": "PowerOff"},
                              {"type": "Delay", "delay": 2500}]},
        # 60 equal commands 1 ms apart: the send path keeps the device's gap between two equal
        # commands (holdInterKeyDelay, 200 ms), so they take about 12 s instead of the 60 ms planned,
        # far longer than the warm-up (point 7)
        {"id": "45", "name": "SlowSend", "type": "MediaPlayer", "powerOnDelay": 500,
         "commands": [{"name": "Input", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "45", "command": "Input", "delay": 1}] * 60},
        # its power-on sequence names a PowerOn it does not have: that step fails; a warm-up (point 5)
        {"id": "43", "name": "Failing", "type": "Switch", "powerOnDelay": 3100,
         "commands": [{"name": "Other", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "43", "command": "PowerOn"}]},
        # a toggle only, no warm-up, no state source, a long gap (point 4)
        {"id": "44", "name": "Toggle44", "type": "MediaPlayer", "powerOnDelay": 0, "interDeviceDelay": 1500,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}]},
        # five devices powered on one after the other, each during the warm-up of the one before (point 8)
    ] + [
        {"id": str(i), "name": "Chain%d" % i, "type": "Switch", "powerOnDelay": 4000, "interDeviceDelay": 100,
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7}]}
        for i in range(61, 66)
    ] + [
        # a toggle only, a warm-up: the configured PowerOff activity toggles it off (point 3)
        {"id": "42", "name": "Toggle42", "type": "MediaPlayer", "powerOnDelay": 3300, "interDeviceDelay": 300,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}]},
    ]}


REVIEW_ACTS = {"activities": [
    {"id": "51", "name": "Empty", "type": "Custom", "order": 1, "deviceIds": [],
     "startSequence": [{"type": "Delay", "delay": 100}], "stopSequence": []},
    {"id": "53", "name": "UsesToggle44", "type": "Custom", "order": 3, "deviceIds": ["44"],
     "startSequence": [], "stopSequence": []},
    {"id": "54", "name": "UsesFailing", "type": "Custom", "order": 4, "deviceIds": ["43"],
     "startSequence": [], "stopSequence": []},
    {"id": "56", "name": "UsesChain", "type": "Custom", "order": 6, "deviceIds": [str(i) for i in range(61, 66)],
     "startSequence": [], "stopSequence": []},
    {"id": "55", "name": "UsesSlowSend", "type": "Custom", "order": 5, "deviceIds": ["45"],
     "startSequence": [], "stopSequence": []},
]}

# a configured PowerOff activity (a migrated stock config): its start sequence switches devices off
REVIEW_ACTS_OFF = {"activities": REVIEW_ACTS["activities"] + [
    {"id": "-1", "name": "PowerOff", "type": "PowerOff", "order": 0, "deviceIds": [],
     "startSequence": [{"type": "Command", "deviceId": "42", "command": "PowerToggle"}], "stopSequence": []},
]}


def review_checks():
    """The cases of iranl's review of #556 (2026-12-14), each on its own device"""
    lsn = Listener()
    dead = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    dead.bind(("127.0.0.1", 0))
    dead_port = dead.getsockname()[1]
    dead.close()  # nothing listens there: the probe says off
    d = tempfile.mkdtemp(prefix="device_power_review_")
    json.dump(review_devices(lsn.port, dead_port), open(os.path.join(d, "devices.json"), "w"))
    json.dump(REVIEW_ACTS, open(os.path.join(d, "activities.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    log_path = os.path.join(d, "hub.log")
    env = {"HARMONY_TEST_PROBE_INTERVAL_MS": "500",
           "HARMONY_TEST_NET_LOOPBACK_PORTS": "%d,%d" % (lsn.port, dead_port)}
    try:
        with HubHarness(port=PORT_REVIEW, config_dir=d, log_path=log_path, env=env) as hub:
            print("[-] the other way during a job, while the state still shows the old one (review point 2)")
            check(wait_power(hub, "40", "off") and wait_power(hub, "41", "on"), "the probes say 40 off, 41 on")
            mark = log_len(log_path)
            st, r = power(hub, "40", "on")
            check(st == 200 and r.get("state") == "started" and descs(r) == ["Power on ProbeOff", "Warmup delay 3200ms"],
                  "40 on: its toggle and warm-up", r)
            st, r = power(hub, "40", "off")
            check(st == 409 and r.get("busy") == "device_power" and r.get("busyId") == "40",
                  "40 off while its toggle goes out, the probe still off: 409, not already_off", r)
            wait_log(log_path, mark, "Warmup delay 3200ms (type=0")
            st, r = power(hub, "40", "off")
            check(st == 200 and r.get("state") == "started" and descs(r) == ["Power off ProbeOff"] and
                  r.get("powerState") == "off" and r.get("reason") is None,
                  "40 off during its warm-up, the probe still off: taken over, the toggle sent", r)
            check(wait_quiet(hub), "the job ends")
            st, r = power(hub, "41", "off")
            check(st == 200 and r.get("state") == "started" and descs(r) == ["Power off ProbeOn"], "41 off: its toggle", r)
            st, r = power(hub, "41", "on")
            check(st == 409 and r.get("busy") == "device_power" and r.get("busyId") == "41",
                  "41 on while its toggle goes out, the probe still on: 409, not already_on", r)
            check(wait_quiet(hub), "the job ends")

            print("[-] a power off's closing wait while another device warms up (review point 6)")
            mark = log_len(log_path)
            st, r = power(hub, "20", "on")
            w0, w1 = wait_log(log_path, mark, "Warmup delay 3000ms (type=0")
            st, r = power(hub, "27", "off")
            check(st == 200 and r.get("state") == "started" and descs(r)[:2] == [
                "Power off OffDelay: PowerOff", "Power off OffDelay: Delay 2500ms"],
                "27 off during the TV's warm-up: taken over", r)
            wait_log(log_path, mark, "Power off OffDelay: Delay 2500ms (type=0")
            st2, r2 = power(hub, "7", "on")
            check(st2 == 409 and r2.get("busy") == "device_power" and r2.get("busyId") == "27",
                  "another device during 27's own closing wait: 409, though the TV still warms up", r2)
            check(wait_quiet(hub), "the job ends")

            print("[-] commands that take longer than planned (review point 7)")
            mark = log_len(log_path)
            st, r = power(hub, "45", "on")
            check(st == 200 and r.get("durationMs") == 560, "45 on: 60 commands of 1 ms, then 500 ms of warm-up", r)
            st, r = hub.http_post("/api/activity", {"activity": "55"})
            check(st == 200 and r.get("state") == "queued", "an activity that uses 45, queued behind the job", r)
            time.sleep(0.9)
            st2, r2 = power(hub, "7", "on")
            check(st2 == 409, "another device while 45's commands still go out (past their planned end): 409", r2)
            check(wait_quiet(hub, 40) and activity(hub).get("activity") == "55", "then 55 runs")
            text = log_since(log_path, mark)
            check(orch_steps(text).count("Power on SlowSend: Input") == 60 and
                  "activity 55 takes over its warm-up" in text and "device 45 counted as on" in text,
                  "55 took over 45's warm-up and did not send its power on again",
                  [orch_steps(text).count("Power on SlowSend: Input"),
                   [ln for ln in text.splitlines() if "takes over" in ln or "counted as" in ln]])
            hub.http_post("/api/activity", {"activity": "-1"})
            check(wait_quiet(hub), "off")

            print("[-] a power on whose command could not be sent (review point 5)")
            mark = log_len(log_path)
            st, r = power(hub, "43", "on")
            check(st == 200 and r.get("state") == "started", "43 on: started", r)
            w0, w1 = wait_log(log_path, mark, "Warmup delay 3100ms (type=0")
            check(w1 is not None and "step 'Power on Failing: PowerOn' not sent" in log_since(log_path, mark),
                  "its PowerOn could not be sent; the job goes on to its warm-up",
                  [ln for ln in log_since(log_path, mark).splitlines() if "Orch" in ln])
            st, r = power(hub, "43", "on")
            check(st == 409 and r.get("busy") == "device_power" and r.get("busyId") == "43",
                  "asked on again during that warm-up: not 'running' (nothing went out), 409 while the job runs", r)
            st, pv = hub.http_post("/api/activity", {"activity": "54", "dry_run": True})
            pdesc = [x.get("description") for x in pv.get("steps", [])]
            check("Power on Failing: PowerOn" in pdesc,
                  "an activity that uses 43, during that warm-up, sends its power on (43 is not counted as on)", pdesc)
            check(wait_quiet(hub), "the job ends")
            check("device 43 powered on, 1 step(s) not sent" in log_since(log_path, mark), "the job counts the failed step")

            print("[-] five devices warming up at once (review point 8)")
            mark = log_len(log_path)
            got = []
            for i in range(61, 66):
                end = time.time() + 5
                mark_i = log_len(log_path)
                st, r = power(hub, str(i), "on")
                while st == 409 and time.time() < end:  # the command of the one before still goes out
                    time.sleep(0.03)
                    st, r = power(hub, str(i), "on")
                got.append((i, st, r.get("state")))
                wait_log(log_path, mark_i, "Warmup delay ")  # this one's warm-up begins
            check(all(st == 200 and state == "started" for _, st, state in got),
                  "each one taken over during the warm-up of the one before", got)
            st, pv = hub.http_post("/api/activity", {"activity": "56", "dry_run": True})
            pdesc = [x.get("description") for x in pv.get("steps", [])]
            check(not [x for x in pdesc if x.startswith("Power on Chain")] and
                  any(x.startswith("Warmup delay ") for x in pdesc),
                  "an activity that uses all five counts all five as on: no power on sent again", pdesc)
            hub.http_post("/api/activity-cancel", {})
            check(wait_quiet(hub), "cancelled")

            print("[-] a switch queued behind a job without a warm-up (review point 4)")
            mark = log_len(log_path)
            st, r = power(hub, "44", "on")
            check(st == 200 and descs(r) == ["Power on Toggle44"], "44 on: its toggle, no warm-up", r)
            st, r = hub.http_post("/api/activity", {"activity": "53"})
            check(st == 200 and r.get("state") == "queued", "an activity that uses 44, queued behind the job", r)
            check(wait_quiet(hub) and activity(hub).get("activity") == "53", "then 53 runs")
            text = log_since(log_path, mark)
            check(orch_steps(text).count("Power on Toggle44") == 1 and "device 44 counted as on" in text,
                  "53 counts 44 as on: its toggle went out once (twice would switch it off)", orch_steps(text))
            mark = log_len(log_path)
            st, r = power(hub, "44", "off")
            check(st == 200 and descs(r) == ["Power off Toggle44"], "44 off in 53: its toggle", r)
            st, r = hub.http_post("/api/poweroff", {})
            check(st == 200 and r.get("state") == "queued", "53 powered off, queued behind the job", r)
            check(wait_quiet(hub) and activity(hub).get("activity") == "-1", "then the power off runs")
            text = log_since(log_path, mark)
            check(orch_steps(text).count("Power off Toggle44") == 1 and "device 44 counted as off" in text,
                  "the power off counts 44 as off: its toggle went out once (twice would switch it on)", orch_steps(text))

            print("[-] the configured PowerOff activity during a warm-up (review point 3)")
            st, r = hub.http_post("/import", {"target": "activities", "payload": json.dumps(REVIEW_ACTS_OFF)}, timeout=15)
            check(st == 200, "a configured PowerOff activity whose start sequence toggles 42", r)
            hub.http_post("/api/activity", {"activity": "51"})
            check(wait_quiet(hub) and activity(hub).get("activity") == "51", "in 51, which does not use 42")
            mark = log_len(log_path)
            st, r = power(hub, "42", "on")
            check(st == 200 and r.get("state") == "started", "42 on: started", r)
            w0, w1 = wait_log(log_path, mark, "Warmup delay 3300ms (type=0")
            check(w1 is not None, "its warm-up begins")
            st, r = hub.http_post("/api/poweroff", {})
            check(wait_quiet(hub) and activity(hub).get("activity") == "-1", "powered off during the warm-up", r)
            steps = orch_steps(log_since(log_path, mark))
            check(steps.count("Power on Toggle42") == 1 and "PowerOff: PowerToggle" in steps,
                  "the PowerOff activity's toggle of 42 goes out: there it switches 42 off", steps)
            st, r = hub.http_post("/import", {"target": "activities", "payload": json.dumps(REVIEW_ACTS)}, timeout=15)
            check(st == 200, "the activities back", r)
    finally:
        lsn.close()
        shutil.rmtree(d, ignore_errors=True)


def review2_devices():
    """The devices of iranl's re-review of #556 (2026-12-15), one per case"""
    return {"devices": [
        # a toggle, then an input the device no longer has: that step fails, the toggle went out (point 1)
        {"id": "80", "name": "Toggle80", "type": "Television", "powerOnDelay": 3000, "interDeviceDelay": 300,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}],
         "powerOnSequence": [{"type": "Command", "deviceId": "80", "command": "PowerToggle"},
                             {"type": "Command", "deviceId": "80", "command": "InputGone"}]},
        # a toggle only; its power-off sequence names a PowerOff it does not have, with a long gap
        # after it, so an activity asked then waits behind the job (point 2)
        {"id": "73", "name": "Toggle73", "type": "MediaPlayer", "powerOnDelay": 3000, "interDeviceDelay": 300,
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}],
         "powerOffSequence": [{"type": "Command", "deviceId": "73", "command": "PowerOff", "delay": 2000}]},
        # always on, with a Bluetooth host: its power off only closes the link (point 3)
        {"id": "72", "name": "AlwaysOn72", "type": "AudioReceiver", "isPowerAlwaysOn": True,
         "bdaddr": "00:11:22:33:44:72", "commands": [{"name": "PowerOff", "raw": PRONTO, "port": 7}]},
        # discrete commands, a long warm-up: another device warming up (point 3)
        {"id": "74", "name": "Slow74", "type": "Television", "powerOnDelay": 3000, "interDeviceDelay": 1500,
         "commands": [{"name": "PowerOn", "raw": PRONTO, "port": 7}, {"name": "PowerOff", "raw": PRONTO, "port": 7}]},
    ]}


REVIEW2_ACTS = {"activities": [
    {"id": "81", "name": "UsesToggle80", "type": "Custom", "order": 1, "deviceIds": ["80"],
     "startSequence": [], "stopSequence": []},
    {"id": "82", "name": "UsesToggle73", "type": "Custom", "order": 2, "deviceIds": ["73"],
     "startSequence": [], "stopSequence": []},
    # its stop sequence sends 72's PowerOff
    {"id": "83", "name": "UsesAlwaysOn72", "type": "Custom", "order": 3, "deviceIds": ["72"],
     "startSequence": [], "stopSequence": [{"type": "Command", "deviceId": "72", "command": "PowerOff"}]},
]}


def review2_checks():
    """The cases of iranl's re-review of #556 (2026-12-15)"""
    d = tempfile.mkdtemp(prefix="device_power_review2_")
    json.dump(review2_devices(), open(os.path.join(d, "devices.json"), "w"))
    json.dump(REVIEW2_ACTS, open(os.path.join(d, "activities.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    log_path = os.path.join(d, "hub.log")
    try:
        with HubHarness(port=PORT_REVIEW2, config_dir=d, log_path=log_path) as hub:
            print("[-] a failed step after the toggle (re-review point 1)")
            mark = log_len(log_path)
            st, r = power(hub, "80", "on")
            check(st == 200 and r.get("state") == "started" and descs(r) == [
                "Power on Toggle80: PowerToggle", "Power on Toggle80: InputGone", "Warmup delay 3000ms"],
                "80 on: its toggle, its input, its warm-up", r)
            w0, w1 = wait_log(log_path, mark, "Warmup delay 3000ms (type=0")
            check(w1 is not None and "step 'Power on Toggle80: InputGone' not sent" in log_since(log_path, mark),
                  "its input could not be sent; its toggle went out",
                  [ln for ln in log_since(log_path, mark).splitlines() if "Orch" in ln])
            st, r = power(hub, "80", "on")
            check(st == 200 and r.get("state") == "running",
                  "asked on again during the warm-up: running (the toggle went out, the input does not count)", r)
            st, r = hub.http_post("/api/activity", {"activity": "81"})
            check(st == 200, "an activity that uses 80, during its warm-up", r)
            check(wait_quiet(hub) and activity(hub).get("activity") == "81", "then 81 runs")
            text = log_since(log_path, mark)
            check(orch_steps(text).count("Power on Toggle80: PowerToggle") == 1 and "device 80 counted as on" in text,
                  "81 counts 80 as on: its toggle went out once (twice would switch it off)", orch_steps(text))
            hub.http_post("/api/poweroff", {})
            check(wait_quiet(hub), "off")

            print("[-] a power off that failed during the warm-up of its power on (re-review point 2)")
            mark = log_len(log_path)
            st, r = power(hub, "73", "on")
            check(st == 200 and descs(r) == ["Power on Toggle73", "Warmup delay 3000ms"], "73 on: its toggle, its warm-up", r)
            w0, w1 = wait_log(log_path, mark, "Warmup delay 3000ms (type=0")
            check(w1 is not None, "its warm-up begins")
            st, r = power(hub, "73", "off")
            check(st == 200 and r.get("state") == "started" and descs(r) == ["Power off Toggle73: PowerOff"],
                  "73 off during its warm-up: taken over", r)
            st, r = hub.http_post("/api/activity", {"activity": "82"})
            check(st == 200 and r.get("state") in ("queued", "starting"),
                  "an activity that uses 73, which takes over once the power off's command is out", r)
            check(wait_quiet(hub) and activity(hub).get("activity") == "82", "then 82 runs")
            text = log_since(log_path, mark)
            check("step 'Power off Toggle73: PowerOff' not sent" in text, "the power off could not be sent",
                  [ln for ln in text.splitlines() if "Orch" in ln])
            check(orch_steps(text).count("Power on Toggle73") == 1 and "device 73 counted as on" in text,
                  "82 counts 73 as on, as before the failed power off: its toggle went out once (twice would "
                  "switch it off)", orch_steps(text))
            hub.http_post("/api/poweroff", {})
            check(wait_quiet(hub), "off")

            print("[-] an always-on device asked off: no power command, not counted (re-review point 3)")
            hub.http_post("/api/activity", {"activity": "83"})
            check(wait_quiet(hub) and activity(hub).get("activity") == "83", "in 83, whose stop sequence has 72's PowerOff")
            st, pv = hub.http_post("/api/activity", {"activity": "-1", "dry_run": True})
            stop = [x.get("description") for x in pv.get("steps", []) if str(x.get("deviceId")) == "72"]
            check("Stop: PowerOff" in stop, "without a job, the power off sends it", pv)
            mark = log_len(log_path)
            st, r = power(hub, "74", "on")
            w0, w1 = wait_log(log_path, mark, "Warmup delay 3000ms (type=0")
            check(st == 200 and w1 is not None, "74 on, its warm-up begins", r)
            st, r = power(hub, "72", "off")
            d72 = descs(r) or []
            check(st == 200 and r.get("state") == "started" and r.get("reason") == "power_always_on" and
                  d72[:1] == ["Power off AlwaysOn72: close the Bluetooth link"] and len(d72) == 2 and
                  d72[1].startswith("Wait for the warm-up"), "72 off during 74's warm-up: taken over, the link close only", r)
            st, r2 = power(hub, "72", "off")
            check(st == 200 and r2.get("state") == "running" and r2.get("jobId") == r.get("jobId"),
                  "72 off again during that job: running, nothing sent", r2)
            st, r = hub.http_post("/api/poweroff", {})
            check(st == 200, "83 powered off during the warm-up", r)
            check(wait_quiet(hub) and activity(hub).get("activity") == "-1", "then the power off runs")
            text = log_since(log_path, mark)
            check("Stop: PowerOff" in orch_steps(text) and "device 72 counted as off" not in text,
                  "the power off sends 72's PowerOff: the job sent no power command, so 72 is not counted as off",
                  [orch_steps(text), [ln for ln in text.splitlines() if "counted as" in ln]])
            check("device 74 counted as on" in text, "74 still counted as on", [ln for ln in text.splitlines() if "counted as" in ln])
    finally:
        shutil.rmtree(d, ignore_errors=True)


def role_checks():
    print("[-] the user role")
    users = {"auth_enabled": True, "users": [
        {"username": "admin", "password": "secret123", "role": "admin"},
        {"username": "guest", "password": "guestpass", "role": "user"}]}
    with HubHarness(port=PORT_AUTH, host="127.0.0.2", extra_config_files={"users.json": users}) as hub:
        st, r = hub.http_post("/api/auth/token", {"username": "guest", "password": "guestpass"})
        tok = r.get("access_token") if isinstance(r, dict) else None
        check(st == 200 and tok, "user token", r)
        auth = {"Authorization": "Bearer %s" % tok}
        st, r = hub.http_post("/api/device-power", {"device": "1", "power": "on", "dry_run": True}, headers=auth)
        check(st == 200 and r.get("ok") is True, "a user may power a device", r)
        st, r = hub.http_post("/api/device-power", {"device": "1", "power": "on", "dry_run": True})
        check(st == 401, "without a credential: 401", st)
        ws = hub.ws(headers=auth)
        ws.recv_json(5)
        m = ws_ask(ws, {"action": "device_power", "device": "1", "power": "on", "dry_run": True, "msgId": 5})
        check(m and m.get("ok") is True, "a user token may send device_power", m)
        ws.close()


# A name longer than a step's buffers, with a 2-byte character across each limit: the description
# holds 127 bytes, the command name 63
UTF8_DEV_ON = "x" + "é" * 69
UTF8_DEV_OFF = "yy" + "é" * 69
UTF8_CMD = "PP" + "é" * 40


def strict(data):
    """data decoded as UTF-8, or None when it is not valid UTF-8"""
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return None


def raw_post(hub, path, payload):
    """(status, raw body bytes): the harness decodes with replacement, which would hide a split
    character"""
    conn = http.client.HTTPConnection(hub.host, hub.port, timeout=5, source_address=source_address_for(hub.host))
    conn.request("POST", path, body=json.dumps(payload).encode("utf-8"), headers={"Content-Type": "application/json"})
    r = conn.getresponse()
    body = r.read()
    conn.close()
    return r.status, body


def strict_json(data, what):
    text = strict(data)
    check(text is not None, "%s is valid UTF-8" % what, repr(data[-60:]))
    try:
        return json.loads(text) if text is not None else {}
    except ValueError:
        check(False, "%s is JSON" % what, repr(data[:80]))
        return {}


def show(s):
    return "%d bytes, ends %r" % (len(s.encode("utf-8", "surrogatepass")), s[-3:]) if isinstance(s, str) else repr(s)


def utf8_checks():
    """The texts of a device-power job's steps end on a whole UTF-8 character (#592: the steps are
    built with byte cuts; orch_build_steps() trims them for an activity, and the device-power
    builder must too). Its plan (HTTP and WebSocket) and its button events reach clients."""
    print("[-] names cut on a whole UTF-8 character (#592)")
    d = tempfile.mkdtemp(prefix="device_power_utf8_")
    devs = {"devices": [
        # an MQTT-type device takes any command name; its power-on sequence names a long one
        {"id": "33", "name": UTF8_DEV_ON, "type": "MQTT", "mqttEnabled": True, "powerOnDelay": 0,
         "commands": [{"name": "PowerToggle"}, {"name": UTF8_CMD}],
         "powerOnSequence": [{"type": "Command", "deviceId": "33", "command": UTF8_CMD, "delay": 100}]},
        # its power off: the toggle ("Power off <name>") and the close of its Bluetooth link
        {"id": "34", "name": UTF8_DEV_OFF, "type": "MediaPlayer", "powerOnDelay": 0, "bdaddr": "00:11:22:33:44:88",
         "commands": [{"name": "PowerToggle", "raw": PRONTO, "port": 7}]},
    ]}
    json.dump(devs, open(os.path.join(d, "devices.json"), "w"), ensure_ascii=False)
    json.dump({"activities": []}, open(os.path.join(d, "activities.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    on_desc = "Power on x" + "é" * 58     # 126 bytes: the next 'é' would cross byte 127
    off_desc = "Power off yy" + "é" * 57  # 126 bytes
    cmd = "PP" + "é" * 30                 # 62 bytes: the next 'é' would cross byte 63
    try:
        with HubHarness(port=PORT_UTF8, config_dir=d, log_path=os.path.join(d, "hub.log")) as hub:
            st, body = raw_post(hub, "/api/device-power", {"device": "33", "power": "on", "dry_run": True})
            r = strict_json(body, "the plan of 33 on (dry run)")
            check(st == 200 and descs(r) == [on_desc], "it describes the step as %s" % show(on_desc),
                  [show(x) for x in descs(r) or []])
            check([s.get("command") for s in r.get("steps", [])] == [cmd], "it names the command %s" % show(cmd),
                  [show(s.get("command")) for s in r.get("steps", [])])
            st, body = raw_post(hub, "/api/device-power", {"device": "34", "power": "off", "dry_run": True})
            r = strict_json(body, "the plan of 34 off (dry run)")
            check(st == 200 and descs(r) == [off_desc, off_desc],
                  "its toggle and its link close both described as %s" % show(off_desc), [show(x) for x in descs(r) or []])

            ws = hub.ws()
            time.sleep(0.2)
            ws.drain(0.3)
            ws.send_json({"action": "device_power", "device": "33", "power": "on", "msgId": 7})
            raws, msgs = [], []
            end = time.time() + 5
            while time.time() < end:
                fr = ws.recv_frame(max(0.05, end - time.time()))
                if fr is None:
                    break
                op, data = fr
                if op != 0x1:
                    continue
                raws.append(data)
                text = strict(data)
                m = json.loads(text) if text is not None else None
                msgs.append(m)
                if m and m.get("type") == "activity_state" and m.get("sending") is False and \
                        any(x and x.get("type") == "button" for x in msgs):
                    break
            ws.close()
            bad = [x for x in raws if strict(x) is None]
            check(raws and not bad, "33 on over the WebSocket: %d text frames, all valid UTF-8" % len(raws),
                  repr(bad[0][-80:]) if bad else "no frames")
            ack = next((m for m in msgs if m and m.get("type") == "ack" and m.get("msgId") == 7), None)
            check(ack and ack.get("state") == "started" and descs(ack) == [on_desc],
                  "the reply's plan describes the step as %s" % show(on_desc), ack)
            buttons = [m.get("button") for m in msgs if m and m.get("type") == "button" and str(m.get("deviceId")) == "33"]
            check(cmd in buttons, "the step's button event names %s" % show(cmd), [show(b) for b in buttons])
            check(wait_quiet(hub), "the job ends")
            st, body = raw_post(hub, "/api/device-power", {"device": "34", "power": "off"})
            r = strict_json(body, "the answer of 34 off")
            check(st == 200 and r.get("state") == "started" and descs(r) == [off_desc, off_desc],
                  "started, both steps described as %s" % show(off_desc), [show(x) for x in descs(r) or []])
            check(wait_quiet(hub), "the job ends")
    finally:
        shutil.rmtree(d, ignore_errors=True)


# The Home Assistant side (ha part): a catalog with a HomeAssistant device whose discrete power
# commands go by class, one whose action is named "Power" and whose toggle is "Flip", and a
# Combined device whose PowerOn is an "ha" command
HA_USERS = {"auth_enabled": True, "users": [{"username": "admin", "password": "secret123", "role": "admin"}]}
HA_BASE = "harmony/dptest"
HA_INST = "5b1e0c7d9a2f4e3b8c6d1a0f9e8d7c6b"


def ha_cmd(key, name, kind="button", cls="action"):
    return {"key": key, "name": name, "label": name, "kind": kind, "class": cls}


HA_LAMP = {"key": "light.dp_lamp", "name": "DP lamp", "group": "light", "state": False, "commands": [
    ha_cmd("on", "LampOn", cls="power_on"), ha_cmd("off", "LampOff", cls="power_off"), ha_cmd("dim", "Dim")]}
HA_FAN = {"key": "switch.dp_fan", "name": "DP fan", "group": "switch", "state": True, "commands": [
    ha_cmd("scene", "Power"), ha_cmd("t", "Flip", "switch", "power_toggle")]}


class HaBridge:
    """The integration's side: a WebSocket with an admin token that sends a catalog, then answers
    every ha_command ok and keeps the frames"""

    def __init__(self, hub, tok):
        self.ws = hub.ws("/ws?token=%s" % tok)
        self.ws.recv_json(3.0)
        self.frames = []
        self.lock = threading.Lock()
        self.running = False
        self.thread = None
        self.seq = 0
        self.acks = []

    def catalog(self, devices):
        self.ws.send_json({"action": "ha_catalog", "msgId": 1, "instance": HA_INST, "name": "Home", "devices": devices})
        end = time.time() + 10
        while time.time() < end:
            m = self.ws.recv_json(timeout=max(0.1, end - time.time()))
            if m and m.get("type") == "ack" and m.get("msgId") == 1:
                return m
        return None

    def start(self):
        self.running = True
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        while self.running:
            try:
                fr = self.ws.recv_frame(0.05)
            except (ConnectionError, OSError):
                return
            if not fr:
                continue
            op, data = fr
            if op == 0x9:
                self.ws.send_frame(0xA, data)
            elif op == 0x8:
                return
            elif op == 0x1:
                m = json.loads(data.decode("utf-8", "replace"))
                if m.get("type") == "ack" and m.get("action") == "device_state":
                    with self.lock:
                        self.acks.append(m)
                if m.get("type") == "ha_command":
                    with self.lock:
                        self.frames.append(m)
                    try:
                        self.ws.send_json({"action": "ha_command_result", "requestId": m.get("requestId"), "ok": True})
                    except OSError:
                        return

    def report(self, hub, dev, power_state, headers):
        """A device_state report (12.5, 13.4) of one device; True once the Hub shows it"""
        self.seq += 1
        time.sleep(0.35)  # one report per gap (HARMONY_TEST_REPORT_GAP_MS)
        self.ws.send_json({"action": "device_state", "msgId": 500 + self.seq, "reporter": "ha",
                           "session": 1764769912000, "seq": self.seq,
                           "states": [{"device": dev, "available": True, "power": power_state}]})
        end = time.time() + 5
        while time.time() < end:
            st, r = hub.http_get("/api/device-state", headers=headers)
            e = {x["device"]: x for x in r.get("devices", [])} if st == 200 and isinstance(r, dict) else {}
            if (e.get(dev) or {}).get("power") == power_state:
                return True
            time.sleep(0.05)
        print("    report not shown: %s %s" % (self.acks[-1:], e.get(dev)))
        return False

    def mark(self):
        with self.lock:
            return len(self.frames)

    def since(self, mark):
        with self.lock:
            return list(self.frames[mark:])

    def close(self):
        self.running = False
        if self.thread:
            self.thread.join(3)
        self.ws.close()


def sent(frames):
    return [(f.get("device"), f.get("commandKey"), f.get("origin")) for f in frames]


def ha_checks():
    print("[-] Home Assistant devices: the origin and the gates of the request, power by class")
    broker = MockBroker()
    d = tempfile.mkdtemp(prefix="dp_ha_")
    log_path = os.path.join(d, "hub.log")
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": HA_BASE,
                "clientId": "dptest", "haDiscovery": False}
    br = None
    mq = None
    try:
        with HubHarness(port=PORT_HA, host="127.0.0.2", log_path=log_path,
                        env={"HARMONY_MQTT_LIVE": "1", "HARMONY_TEST_REPORT_GAP_MS": "300"},
                        extra_config_files={"users.json": HA_USERS},
                        extra_data_files={"mqtt.json": mqtt_cfg}) as hub:
            st, r = hub.http_post("/api/auth/token", {"username": "admin", "password": "secret123"})
            session = r.get("access_token") if isinstance(r, dict) else None
            auth = {"Authorization": "Bearer %s" % session}
            st, r = hub.http_post("/api/auth/tokens", {"name": "ha-bridge", "role": "admin"}, headers=auth)
            admin_tok = r.get("token") if isinstance(r, dict) else None
            check(session and admin_tok, "session and admin token", r)
            br = HaBridge(hub, admin_tok)
            ack = br.catalog([HA_LAMP, HA_FAN])
            ids = {x["key"]: x["deviceId"] for x in (ack or {}).get("devices") or []}
            lamp, fan = ids.get(HA_LAMP["key"]), ids.get(HA_FAN["key"])
            check(ack and ack.get("ok") is True and lamp and fan, "catalog accepted", ack)
            br.start()
            st, r = hub.http_post("/api/device-save", {"name": "DP combo", "type": "Combined", "transports": ["ir", "ha"]},
                                  headers=auth)
            combo = (r or {}).get("deviceId")
            st2, r2 = hub.http_post("/api/command-save", {"deviceId": combo, "name": "PowerOn", "transport": "ha",
                                                          "ha": {"device": lamp, "key": "on"}}, headers=auth)
            check(combo and st2 == 200, "a Combined device whose PowerOn is an ha command", "%s %s" % (r, r2))
            time.sleep(0.3)

            # ---- REST and WebSocket: the steps go out with origin api, not activity
            m0 = br.mark()
            st, r = power(hub, lamp, "on", headers=auth)
            check(st == 200 and r.get("state") == "started" and [s.get("command") for s in r.get("steps", [])] == ["LampOn"],
                  "REST: a HomeAssistant device's power on (by class) starts", r)
            check(wait_quiet(hub, headers=auth), "the job ends")
            check(sent(br.since(m0)) == [(lamp, "on", "api")], "REST: sent to the bridge with origin api (not activity)",
                  br.since(m0))
            ws = hub.ws(headers=auth)
            ws.recv_json(5)
            m0 = br.mark()
            m = ws_ask(ws, {"action": "device_power", "device": combo, "power": "on", "msgId": 11})
            check(m and m.get("ok") is True and m.get("state") == "started", "WebSocket: a Combined ha power on starts", m)
            check(wait_quiet(hub, headers=auth), "the job ends")
            check(sent(br.since(m0)) == [(lamp, "on", "api")],
                  "WebSocket: the Combined device's ha PowerOn reaches the bridge with origin api", br.since(m0))

            # ---- MQTT without a broker login: 403 as a direct command, nothing sent
            mq = MockClient("127.0.0.1", broker.port, "dp-commander")
            mq.subscribe(HA_BASE + "/cmd/response")
            time.sleep(0.3)

            def mqtt_power(rid, dev, pw):
                mq.publish(HA_BASE + "/cmd", json.dumps({"id": rid, "action": "device_power", "device": dev, "power": pw}),
                           qos=1)
                got = mq.wait_for(HA_BASE + "/cmd/response", 5, lambda p: json.loads(p).get("id") == rid)
                return json.loads(got[1]) if got else None

            def mqtt_direct(rid, dev, command):
                mq.publish(HA_BASE + "/cmd", json.dumps({"id": rid, "action": "send_command", "deviceId": dev,
                                                         "command": command}), qos=1)
                got = mq.wait_for(HA_BASE + "/cmd/response", 5, lambda p: json.loads(p).get("id") == rid)
                return json.loads(got[1]) if got else None

            m0 = br.mark()
            direct = mqtt_direct("d1", lamp, "LampOff")
            r1 = mqtt_power("n1", lamp, "off")
            r2 = mqtt_power("n2", combo, "on")
            time.sleep(1.0)
            check(direct and direct.get("code") == 403, "MQTT without a broker login: a direct command is 403", direct)
            check(r1 and r1.get("ok") is False and r1.get("code") == 403 and r1.get("error") == (direct or {}).get("error"),
                  "MQTT without a broker login: a HomeAssistant device's power off answers as the direct command", r1)
            check(r2 and r2.get("ok") is False and r2.get("code") == 403 and r2.get("error") == (direct or {}).get("error"),
                  "MQTT without a broker login: a Combined device's ha power on answers as the direct command", r2)
            check(br.since(m0) == [], "MQTT without a broker login: nothing reaches the bridge", br.since(m0))
            check(wait_quiet(hub, headers=auth), "nothing runs")

            # ---- MQTT with a broker login: sent, origin mqtt
            st, r = hub.http_post("/api/mqtt-save", dict(mqtt_cfg, username="hub", password="pw"), headers=auth)
            check(st == 200, "MQTT login saved", r)
            time.sleep(1.5)
            mq.close()
            mq = MockClient("127.0.0.1", broker.port, "dp-commander2")
            mq.subscribe(HA_BASE + "/cmd/response")
            time.sleep(0.3)
            m0 = br.mark()
            r1 = mqtt_power("l1", lamp, "off")
            check(r1 and r1.get("ok") is True and r1.get("state") == "started", "MQTT with a broker login: started", r1)
            check(wait_quiet(hub, headers=auth), "the job ends")
            r2 = mqtt_power("l2", combo, "on")
            check(r2 and r2.get("ok") is True and r2.get("state") == "started",
                  "MQTT with a broker login: the Combined device's power on starts", r2)
            check(wait_quiet(hub, headers=auth), "the job ends")
            check(sent(br.since(m0)) == [(lamp, "off", "mqtt"), (lamp, "on", "mqtt")],
                  "MQTT with a broker login: sent with origin mqtt (not activity)", br.since(m0))
            # the broker login is read again when each step goes out: removed while the job waits,
            # the step after the wait is refused
            st, r = hub.http_post("/api/device-save", {"id": lamp, "powerOffSequence": [
                {"type": "Command", "deviceId": lamp, "command": "Dim"}, {"type": "Delay", "delay": 2500},
                {"type": "Command", "deviceId": lamp, "command": "LampOff"}]}, headers=auth)
            check(st == 200, "the lamp's power-off sequence: Dim, a wait of 2.5 s, LampOff", r)
            m0 = br.mark()
            r1 = mqtt_power("l3", lamp, "off")
            first = [k for _, k, _ in sent(br.since(m0))]
            end = time.time() + 2
            while time.time() < end and not first:
                time.sleep(0.05)
                first = [k for _, k, _ in sent(br.since(m0))]
            st, r = hub.http_post("/api/mqtt-save", dict(mqtt_cfg, username="", password=""), headers=auth)
            check(wait_quiet(hub, headers=auth), "the job ends")
            time.sleep(0.3)
            check(r1 and r1.get("state") == "started" and first == ["dim"] and st == 200 and
                  sent(br.since(m0)) == [(lamp, "dim", "mqtt")],
                  "MQTT: the broker login removed during the job's wait: the step after it is refused",
                  "%s %s %s" % (r1, first, sent(br.since(m0))))
            hub.http_post("/api/device-save", {"id": lamp, "powerOffSequence": []}, headers=auth)
            st, r = hub.http_post("/api/mqtt-save", dict(mqtt_cfg, username="hub", password="pw"), headers=auth)
            time.sleep(1.5)
            mq.close()
            mq = MockClient("127.0.0.1", broker.port, "dp-commander3")
            mq.subscribe(HA_BASE + "/cmd/response")
            time.sleep(0.3)

            # ---- power by class: a scene named Power is not the power command, the toggle Flip is
            st, r = power(hub, fan, "on", dry=True, headers=auth)
            check(st == 200 and [s.get("command") for s in r.get("steps", [])] == ["Flip"],
                  "dry run: the fan's power on is its toggle Flip, not the scene named Power", r)
            m0 = br.mark()
            st, r = power(hub, fan, "on", headers=auth)
            check(st == 200 and r.get("state") == "started", "the fan's power on starts", r)
            check(wait_quiet(hub, headers=auth), "the job ends")
            check(sent(br.since(m0)) == [(fan, "t", "api")], "the fan's power on sends Flip, never the scene", br.since(m0))
            # the bridge reports the fan off (after on, else it could be the state from before Flip): a power
            # off leaves the toggle out (it would switch the fan on); by name Flip was not a toggle and went out
            check(br.report(hub, fan, "on", auth), "the bridge reports the fan on")
            check(br.report(hub, fan, "off", auth), "the bridge reports the fan off")
            st, r = power(hub, fan, "off", headers=auth)
            check(st == 200 and r.get("powerState") == "off" and r.get("state") == "nothing_to_send" and
                  r.get("reason") == "already_off",
                  "the state shows the fan off: its toggle Flip is left out of a power off (already_off)", r)

            # ---- a job's toggle by class is not sent again by an activity that takes it over
            st, r = hub.http_post("/api/device-save", {"id": fan, "powerOnDelay": 3000}, headers=auth)
            check(st == 200, "the fan gets a 3 s warm-up", r)
            st, r = hub.http_post("/api/activity-save", {"id": "61", "name": "Fan on", "deviceIds": [fan],
                                                         "startSequence": [{"type": "Command", "deviceId": fan,
                                                                            "command": "Flip"},
                                                                           {"type": "Command", "deviceId": fan,
                                                                            "command": "Power"}],
                                                         "stopSequence": []}, headers=auth)
            check(st == 200, "an activity whose start sequence has Flip and the scene Power", r)
            check(br.report(hub, fan, "off", auth), "the bridge reports the fan off")
            m0 = br.mark()
            st, r = power(hub, fan, "on", headers=auth)
            check(st == 200 and r.get("state") == "started", "the fan's power on starts (warm-up 3 s)", r)
            time.sleep(0.8)
            st2, r2 = hub.http_post("/api/activity", {"activity": "61"}, headers=auth)
            deadline = time.time() + 10
            while time.time() < deadline:
                st3, r3 = hub.http_get("/api/activity", headers=auth)
                if (r3 or {}).get("activity") == "61" and not (r3 or {}).get("busy") and not (r3 or {}).get("sending"):
                    break
                time.sleep(0.2)
            time.sleep(0.5)
            keys = [k for _, k, _ in sent(br.since(m0))]
            check(st2 == 200 and keys == ["t", "scene"],
                  "the activity taking over the warm-up leaves Flip out (by class a toggle) and sends the scene Power",
                  sent(br.since(m0)))
            # a power off queued behind the fan's power-off job: the stop sequence's Flip is a
            # power command by class and the job has just sent it, so it is left out
            st, r = hub.http_post("/api/activity-save", {"id": "61", "name": "Fan on", "deviceIds": [fan],
                                                         "startSequence": [],
                                                         "stopSequence": [{"type": "Command", "deviceId": fan,
                                                                           "command": "Flip"}]}, headers=auth)
            st2, r2 = hub.http_post("/api/device-save", {"id": fan, "interDeviceDelay": 1500}, headers=auth)
            check(st == 200 and st2 == 200, "the activity's stop sequence has Flip; the fan's gap is 1.5 s", "%s %s" % (r, r2))
            check(br.report(hub, fan, "on", auth), "the bridge reports the fan on")
            check(wait_quiet(hub, headers=auth) and activity(hub, auth).get("activity") == "61", "the activity runs")
            m0 = br.mark()
            st, r = power(hub, fan, "off", headers=auth)
            st2, r2 = hub.http_post("/api/poweroff", {}, headers=auth)
            check(st == 200 and r.get("state") == "started" and st2 == 200, "the fan's power off, then a power off queued",
                  "%s %s" % (r, r2))
            check(wait_quiet(hub, headers=auth, timeout=15), "both end")
            time.sleep(0.4)
            check([k for _, k, _ in sent(br.since(m0))] == ["t"],
                  "the queued power off leaves the stop sequence's Flip out (the job sent it)", sent(br.since(m0)))
            check(br.report(hub, fan, "off", auth), "the bridge reports the fan off")

            # ---- authentication off: 403 over REST and the WebSocket, nothing sent
            st, r = hub.http_post("/api/system-action", {"action": "auth", "authEnabled": False}, headers=auth)
            check(st == 200, "authentication off", r)
            time.sleep(0.3)
            m0 = br.mark()
            st1, r1 = hub.http_post("/api/ir-send", {"deviceId": lamp, "command": "LampOn"})
            st2, r2 = power(hub, lamp, "on")
            st3, r3 = power(hub, combo, "on")
            ws2 = hub.ws()
            ws2.recv_json(5)
            m = ws_ask(ws2, {"action": "device_power", "device": lamp, "power": "on", "msgId": 21})
            ws2.close()
            rm = mqtt_power("a1", lamp, "on")
            time.sleep(1.0)
            check(st1 == 403, "authentication off: a direct command is 403", "%s %s" % (st1, r1))
            check(st2 == 403 and r2.get("ok") is False and r2.get("error") == (r1 or {}).get("error"),
                  "authentication off: REST power of a HomeAssistant device answers as the direct command", r2)
            check(st3 == 403 and r3.get("error") == (r1 or {}).get("error"),
                  "authentication off: REST power of a Combined device's ha power on answers 403", r3)
            check(m and m.get("ok") is False and m.get("code") == 403,
                  "authentication off: WebSocket device_power of a HomeAssistant device answers 403", m)
            check(rm and rm.get("ok") is False and rm.get("code") == 403 and rm.get("error") == (r1 or {}).get("error"),
                  "authentication off: MQTT (with a broker login) answers 403 as the direct command", rm)
            check(br.since(m0) == [], "authentication off: nothing reaches the bridge", br.since(m0))
            st, r = power(hub, lamp, "on", dry=True)
            check(st == 200 and r.get("state") == "dry_run", "authentication off: a dry run still answers (sends nothing)", r)
            hub.http_post("/api/system-action", {"action": "auth", "authEnabled": True})
            time.sleep(0.3)
            st, r = hub.http_post("/api/auth/token", {"username": "admin", "password": "secret123"})
            auth = {"Authorization": "Bearer %s" % (r or {}).get("access_token")}

            # ---- no bridge: the dry run marks the Home Assistant step notSent
            br.close()
            br = None
            time.sleep(0.8)
            st, r = power(hub, lamp, "off", dry=True, headers=auth)
            ns = [(x.get("command"), x.get("notSent")) for x in r.get("steps", [])] if isinstance(r, dict) else r
            check(st == 200 and ns == [("LampOff", "Home Assistant not connected")],
                  "no bridge: the dry run marks the Home Assistant step notSent", r)
            st, r = power(hub, combo, "on", dry=True, headers=auth)
            ns = [(x.get("command"), x.get("notSent")) for x in r.get("steps", []) if x.get("command")] \
                if isinstance(r, dict) else r
            check(st == 200 and ns == [("PowerOn", "Home Assistant not connected")],
                  "no bridge: the dry run marks the Combined device's ha step notSent", r)
            # the fan's toggle Flip (a power command by class) cannot be sent: the fan is not
            # counted as on, so a second power on during the warm-up is not answered "running" (until
            # the machine's thread has tried the toggle, "running" is right: wait for its log line)
            mark = log_len(log_path)
            st, r = power(hub, fan, "on", headers=auth)
            w0, w1 = wait_log(log_path, mark, "step 'Power on DP fan' not sent")
            st2, r2 = power(hub, fan, "on", headers=auth)
            check(st == 200 and r.get("state") == "started" and w1 is not None
                  and not (st2 == 200 and r2.get("state") == "running"),
                  "no bridge: a toggle by class that could not be sent does not count the fan as on", "%s %s" % (r, r2))
            wait_quiet(hub, headers=auth)
            ws.close()
    finally:
        if br:
            br.close()
        if mq:
            mq.close()
        broker.close()
        shutil.rmtree(d, ignore_errors=True)


def deferred_bt_checks():
    print("[-] deferred Bluetooth link disconnect past entering/PowerOff steps")
    d = tempfile.mkdtemp(prefix="deferred_bt_")
    log_path = os.path.join(d, "hub.log")
    acts = {"activities": [
        {"id": "30", "name": "Listen", "type": "Custom", "order": 1, "deviceIds": ["4"],
         "startSequence": [], "stopSequence": []},
        {"id": "31", "name": "Watch", "type": "Custom", "order": 2, "deviceIds": ["1"],
         "startSequence": [{"type": "Command", "deviceId": "1", "command": "InputHdmi1"}], "stopSequence": []},
        {"id": "-1", "name": "PowerOff", "type": "PowerOff", "order": 99, "deviceIds": [],
         "startSequence": [{"type": "Command", "deviceId": "4", "command": "PowerToggle"}], "stopSequence": []},
    ]}
    json.dump(devices(0), open(os.path.join(d, "devices.json"), "w"))
    json.dump(acts, open(os.path.join(d, "activities.json"), "w"))
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(d, "settings.json"))
    try:
        with HubHarness(port=PORT + 4, config_dir=d, log_path=log_path,
                        env={"HARMONY_DEVICE_STATE_POLL_MS": "60000"}) as hub:
            # Enter activity 30 (uses always-on BT device 4)
            st, r = hub.http_post("/api/activity", {"activity": "30"})
            check(st == 200, "started activity 30 (always-on BT device 4)", r)
            wait_quiet(hub)
            # PowerOff targets device 4 in startSequence: disconnect must be deferred after it
            st, r = hub.http_post("/api/activity", {"activity": "-1", "dry_run": True})
            steps = descs(r)
            toggle_i = next((i for i, s in enumerate(steps) if "PowerToggle" in s), -1)
            disc_i = next((i for i, s in enumerate(steps) if "close the Bluetooth link" in s), -1)
            check(st == 200 and toggle_i >= 0 and disc_i > toggle_i,
                  "30 -> PowerOff defers BT disconnect past PowerOff startSequence step", steps)
            # Activity 31 does NOT target device 4: disconnect must stay before 31's startSequence
            st, r = hub.http_post("/api/activity", {"activity": "31", "dry_run": True})
            steps = descs(r)
            disc_i = next((i for i, s in enumerate(steps) if "close the Bluetooth link" in s), -1)
            hdmi_i = next((i for i, s in enumerate(steps) if "InputHdmi1" in s), -1)
            check(st == 200 and disc_i >= 0 and hdmi_i > disc_i,
                  "30 -> 31 keeps BT disconnect before entering startSequence", steps)
    finally:
        shutil.rmtree(d, ignore_errors=True)


def main():
    # DEVICE_POWER_PARTS=main,rules,review,review2,utf8,ha,roles,deferred_bt runs only those parts
    # (for quick reruns); default: all
    parts = [x for x in os.environ.get("DEVICE_POWER_PARTS", "main,rules,review,review2,utf8,ha,roles,deferred_bt").split(",") if x]
    if "main" in parts:
        main_checks()
    if "rules" in parts:
        rules_checks()
    if "review" in parts:
        review_checks()
    if "review2" in parts:
        review2_checks()
    if "utf8" in parts:
        utf8_checks()
    if "ha" in parts:
        ha_checks()
    if "roles" in parts:
        role_checks()
    if "deferred_bt" in parts:
        deferred_bt_checks()
    if failures:
        print("device power: %d FAILED" % len(failures))
        for f in failures:
            print("   - " + f)
        return 1
    print("all device power checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
