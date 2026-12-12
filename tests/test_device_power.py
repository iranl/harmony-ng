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
Everything is local: no LAN, no device.
"""

import json
import os
import shutil
import socket
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

PORT = 9351
# a whole Pronto code (the sample TV's PowerOn), so the dry-run sender takes every IR command
PRONTO = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))["devices"][0]["commands"][0]["raw"]
PORT_AUTH = 9352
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


def activity(hub):
    st, s = hub.http_get("/api/activity")
    return s if isinstance(s, dict) else {}


def wait_quiet(hub, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        s = activity(hub)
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
            st, r = power(hub, "3", "on")
            check(st == 200 and descs(r) == ["Power on Streamer: Home", "Power on Streamer: Delay 400ms"],
                  "power-on sequence (no warm-up: powerOnDelay 0)", r)
            wait_quiet(hub)
            text = log_since(log_path, mark)
            check(orch_steps(text) == ["Power on Streamer: Home", "Power on Streamer: Delay 400ms"],
                  "the sequence ran", orch_steps(text))
            mark = log_len(log_path)
            st, r = power(hub, "3", "off")
            wait_quiet(hub)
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
            st, r = power(hub, "8", "on")
            check(st == 200 and r.get("state") == "started" and descs(r) == ["Power on Box"] and
                  r.get("powerState") == "on" and r.get("reason") is None,
                  "on and asked on: a discrete PowerOn is still sent", r)
            wait_quiet(hub)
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

            print("[-] a second device during the first one's warm-up")
            mark = log_len(log_path)
            t0 = time.time()
            st, r = power(hub, "1", "on")
            st2, r2 = power(hub, "7", "on")
            check(st == 200 and st2 == 409 and r2.get("busy") == "device_power" and r2.get("busyId") == "1",
                  "while the TV's commands go out: 409", r2)
            time.sleep(0.7)
            st, r = power(hub, "7", "on")
            d = descs(r) or []
            ms = int(d[1][len("Warmup delay "):-2]) if len(d) == 2 and d[1].startswith("Warmup delay ") else -1
            # the fan's command waits 500 ms (default interDeviceDelay), its warm-up the rest of the TV's
            check(st == 200 and r.get("state") == "started" and d[:1] == ["Power on Fan"] and 0 < ms <= 400 and
                  650 <= r.get("durationMs", 0) <= 900,
                  "during its warm-up: 200, the fan's command, then the rest of the TV's warm-up", [r, ms])
            check(wait_quiet(hub) and time.time() - t0 >= 1.45, "the job ends with the TV's warm-up, not before",
                  time.time() - t0)
            text = log_since(log_path, mark)
            check("Orch: device 1 powered on, 0 step(s) not sent; device 7 takes over its warm-up" in text and
                  "Orch: device 7 powered on, 0 step(s) not sent" in text and
                  "Power on Fan" in orch_steps(text), "both devices' commands went out",
                  [ln for ln in text.splitlines() if "Orch" in ln])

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
            st, r = power(hub, "1", "on")
            check(st == 200 and r.get("state") == "started", "power the TV in activity 11", r)
            st2, r2 = power(hub, "3", "on")
            check(st2 == 409 and r2.get("busy") == "device_power" and r2.get("busyId") == "1",
                  "a second device job: 409 naming the first", r2)
            st3, r3 = hub.http_post("/api/activity/help", {})
            check(st3 == 409, "Help during a job: 409", r3)
            st, r = hub.http_post("/api/activity", {"activity": "10"})
            check(st == 200 and r.get("state") == "queued", "an activity switch during a job is queued", r)
            s = activity(hub)
            check(s.get("activity") == "11" and s.get("queued") == "10" and s.get("busy") is False and s.get("sending") is True,
                  "GET /api/activity: still 11, 10 queued, sending", s)
            end = time.time() + 10
            while time.time() < end and activity(hub).get("activity") != "10":
                time.sleep(0.05)
            check(wait_quiet(hub) and activity(hub).get("activity") == "10", "then 10 starts and runs")
            ws.drain(0.2)
            mark2 = log_len(log_path)
            st, r = power(hub, "1", "on")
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
            steps = orch_steps(log_since(log_path, mark))
            warm = steps.index("Warmup delay 1200ms") if "Warmup delay 1200ms" in steps else -1
            start = next((i for i, d in enumerate(steps) if d.startswith("Starting:")), -1)
            check(warm >= 0 and start > warm, "the job's steps all went out before the switch's", steps)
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
            m = ws_ask(ws, {"action": "device_power", "device": "1", "power": "on", "msgId": 71})
            check(m and m.get("ok") is True and m.get("state") == "started" and m.get("durationMs") == 1500 and
                  len(m.get("steps", [])) == 2, "WebSocket device_power: ack with the reply's fields", m)
            m = ws_ask(ws, {"action": "device_power", "device": "3", "power": "on", "msgId": 72})
            check(m and m.get("ok") is False and m.get("code") == 409 and m.get("busy") == "device_power" and
                  m.get("busyId") == "1", "WebSocket 409 names the running job", m)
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
            for rid, dev in (("p2", "1"), ("p3", "3")):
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
    finally:
        lsn.close()
        broker.close()
        shutil.rmtree(cfg, ignore_errors=True)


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


def main():
    main_checks()
    role_checks()
    if failures:
        print("device power: %d FAILED" % len(failures))
        for f in failures:
            print("   - " + f)
        return 1
    print("all device power checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
