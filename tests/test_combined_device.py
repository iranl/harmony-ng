#!/usr/bin/env python3
"""
Combined devices (payload/source/net_device.h): one device, a transport per command.

- device-save keeps the settings of each listed transport (IR controlPort, plugin + config, the
  "http" and "tcp" connections) and drops those of transports it does not list;
- every command keeps the fields of its own transport: IR port/repeats only on IR commands,
  HTTP:/TCP: keyCodes and request fields only on HTTP/TCP commands; an unknown transport falls
  back to the device's first one;
- a transport taken off the list keeps its commands (not sent: ir-send says why) and its
  connection; ticking it again sends them again;
- a save with another type (the plugin settings form: "plugin:<id>") keeps the device combined;
- two commands of one name are refused (400, naming it); a pair from before blocks only a
  command-save into its own slot;
- command-save without "transport" puts a Pronto code on IR, not on the first transport;
- a plugin device converted to combined keeps its commands' infrared alternative (irKeyCode);
- an HTTP command (and the connection test) uses the "http" connection, a TCP command the "tcp"
  one, on two ports of one host; the command's own headers win over the connection's;
- httpPassword inside "http" is never returned (hasHttpPassword) and a save without it keeps it;
- in dry run, IR and plugin commands go to their own senders;
- command-save and commands-batch set the transport; a plain HTTP device turned into a combined
  one keeps its connection (moved into "http") and its commands (marked "http");
- a plain HTTP device saves as before (no "transport" on its commands).
"""

import json
import os
import shutil
import socket
import sys
import tempfile
import time
from urllib.parse import urlencode

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402
from test_net_device_command import REQUESTS, TcpRecorder, http_server  # noqa: E402
from key_pipe_reader import KeyPipeReader  # noqa: E402

PORT = 8976


# stored before this firmware: a combined device that already holds two commands of one name
OLD_PAIR = {"id": "66", "name": "Old pair", "type": "Combined", "transports": ["plugin", "ir"], "plugin": "samsung-tv",
            "commands": [{"name": "HDMI 2", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2"},
                         {"name": "hdmi 2", "transport": "ir", "keyCode": "G:GoVideoO1 32 Bit:()(0xE0E07D82)():3"}]}
# the same, with the two in one (transport, plugin) slot: "Home" and "home" on samsung-tv
SLOT_PAIR = {"id": "67", "name": "Slot pair", "type": "Combined", "transports": ["plugin", "ir"], "plugin": "samsung-tv",
             "commands": [{"id": "sp1", "name": "Home", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HOME"},
                          {"id": "sp2", "name": "home", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HOME2"},
                          {"id": "sp3", "name": "Vol", "transport": "ir", "keyCode": "G:GoVideoO1 32 Bit:()(0xE0E07D82)():3"}]}


def config_dir():
    d = tempfile.mkdtemp(prefix="combined_dev_")
    for name in ("activities.json", "settings.json"):
        shutil.copy(os.path.join(SAMPLE_CONFIG, name), os.path.join(d, name))
    with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
        dj = json.load(f)
    dj["devices"].append(OLD_PAIR)
    dj["devices"].append(SLOT_PAIR)
    with open(os.path.join(d, "devices.json"), "w") as f:
        json.dump(dj, f)
    return d


PRONTO = ("0000 0067 0000 000d 0060 0018 0030 0018 0018 0018 0030 0018 0018 0018 0030 0018 0018 0018 "
          "0018 0018 0030 0018 0018 0018 0018 0018 0018 0018 0018 03a0")


# Two plugins with a command of the same name: a step that names its plugin (no commandId, or a
# stale one) goes to that plugin, after the save and after a restart (load)
STEP_DEV = {"id": "59", "name": "Two", "type": "Combined", "transports": ["plugin"], "plugin": "samsung-tv",
            "plugins": {"samsung-tv": {"host": "10.0.0.91"}, "kodi": {"host": "10.0.0.92"}},
            "commands": [{"name": "Play", "transport": "plugin", "plugin": "samsung-tv", "keyCode": "PLUGIN:samsung-tv:KEY_PLAY"},
                         {"name": "Play", "transport": "plugin", "plugin": "kodi", "keyCode": "PLUGIN:kodi:Player.Play"},
                         {"name": "PowerOn", "transport": "plugin", "plugin": "samsung-tv", "keyCode": "PLUGIN:samsung-tv:KEY_POWERON"},
                         {"name": "PowerOn", "transport": "plugin", "plugin": "kodi", "keyCode": "PLUGIN:kodi:System.Wake"}],
            "powerOnSequence": [{"type": "Command", "deviceId": "59", "command": "PowerOn", "plugin": "kodi"}]}
STEP_ACT = {"id": "77", "name": "KodiAct", "deviceIds": ["59"], "stopSequence": [],
            "startSequence": [{"type": "Command", "deviceId": "59", "command": "Play", "plugin": "kodi"},
                              {"type": "Command", "deviceId": "59", "command": "Play", "transport": "plugin",
                               "plugin": "kodi", "commandId": "c_deadbeef"}]}


def step_plugin_checks(check, cfg, tmp):
    """Activity steps and device power steps keep their plugin at save and at load"""

    def start_77(hub, log):
        hub.http_post("/api/activity", {"activity": "-1"}, timeout=10)
        time.sleep(1.0)
        mark = len(open(log, errors="replace").read())
        st, _ = hub.http_post("/api/activity", {"activity": "77"}, timeout=10)
        sends = []
        end = time.time() + 6
        while time.time() < end:
            time.sleep(0.3)
            sends = [ln.split("simulated: ", 1)[1].split(" action=")[0]
                     for ln in open(log, errors="replace").read()[mark:].splitlines()
                     if "Plugin command simulated" in ln and "dev=59" in ln]
            if len(sends) >= 3:
                break
        # The third send is not the end of the activity: wait until the Hub is idle, or the next
        # request finds it busy (409), and the next key of the same command within 90 ms is
        # dropped by the duplicate filter.
        end = time.time() + 10
        while time.time() < end:
            _, a = hub.http_get("/api/activity")
            if isinstance(a, dict) and not a.get("busy") and not a.get("sending"):
                break
            time.sleep(0.1)
        time.sleep(0.2)
        return st, sends

    want = ["plugin=kodi dev=59 (Two) cmd=System.Wake", "plugin=kodi dev=59 (Two) cmd=Player.Play",
            "plugin=kodi dev=59 (Two) cmd=Player.Play"]
    saved = tempfile.mkdtemp(prefix="combined_steps_")
    for name in ("settings.json",):
        shutil.copy(os.path.join(cfg, name), os.path.join(saved, name))
    log1 = os.path.join(tmp, "hub_steps1.log")
    with HubHarness(port=PORT, config_dir=cfg, log_path=log1) as hub:
        st1, _ = hub.http_post("/api/device-save", STEP_DEV)
        st2, _ = hub.http_post("/api/activity-save", STEP_ACT)
        st, r = hub.http_get("/api/devices")
        d = next((x for x in r.get("devices", []) if x.get("id") == "59"), {})
        check(st1 == 200 and [x.get("plugin") for x in d.get("powerOnSequence", [])] == ["kodi"],
              "power sequence step keeps its plugin at save", d.get("powerOnSequence"))
        st, r = hub.http_get("/api/activities")
        acts = r.get("activities", r) if isinstance(r, dict) else r
        a = next((x for x in acts if str(x.get("id")) == "77"), {})
        check(st2 == 200 and [x.get("plugin") for x in a.get("startSequence", [])] == ["kodi", "kodi"],
              "activity step keeps its plugin at save", a.get("startSequence"))
        st, sends = start_77(hub, log1)
        check(st == 200 and sends == want, "steps with plugin kodi go to kodi after the save", sends)

        # The dry run marks a step as not sent the way the run looks it up: within its plugin
        st, _ = hub.http_post("/api/device-save", {
            "id": "58", "name": "One left", "type": "Combined", "transports": ["plugin"], "plugin": "kodi",
            "plugins": {"kodi": {"host": "10.0.0.92"}},
            "commands": [{"name": "Play", "transport": "plugin", "plugin": "samsung-tv", "keyCode": "PLUGIN:samsung-tv:KEY_PLAY"},
                         {"name": "Play", "transport": "plugin", "plugin": "kodi", "keyCode": "PLUGIN:kodi:Player.Play"}]})
        st2, _ = hub.http_post("/api/activity-save", {
            "id": "76", "name": "Dry", "deviceIds": ["58"], "stopSequence": [],
            "startSequence": [{"type": "Command", "deviceId": "58", "command": "Play", "plugin": "kodi"},
                              {"type": "Command", "deviceId": "58", "command": "Play", "plugin": "samsung-tv"}]})
        st3, r = hub.http_post("/api/activity", {"activity": "76", "dry_run": True})
        marks = [x.get("notSent") for x in (r.get("steps") or []) if x.get("deviceId") == "58" and x.get("command") == "Play"]
        check(st == 200 and st2 == 200 and st3 == 200 and marks == [None, "transport off"],
              "dry run: only the step of the removed plugin is marked not sent", (st, st2, st3, marks))

        # A PLUGIN:<id> code sent in a command-save comes before the stored command's plugin
        st, _ = hub.http_post("/api/device-save", {
            "id": "57", "name": "Code wins", "type": "Combined", "transports": ["plugin"], "plugin": "samsung-tv",
            "plugins": {"samsung-tv": {"host": "10.0.0.91"}, "kodi": {"host": "10.0.0.92"}},
            "commands": [{"name": "Info", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_INFO"}]})
        st2, _ = hub.http_post("/api/command-save", {"deviceId": "57", "oldName": "Info", "name": "Info",
                                                     "raw": "PLUGIN:kodi:Input.Info", "transport": "plugin"})
        st3, r = hub.http_get("/api/devices")
        info = [c for x in r.get("devices", []) if x.get("id") == "57" for c in x.get("commands", [])]
        check(st == 200 and st2 == 200 and [(c.get("plugin"), c.get("raw")) for c in info] == [("kodi", "PLUGIN:kodi:Input.Info")],
              "a PLUGIN:kodi code saved over a samsung-tv command puts it on kodi", (st, st2, info))
        for name in ("devices.json", "activities.json"):
            shutil.copy(os.path.join(hub.data_dir, "config", name), os.path.join(saved, name))
    log2 = os.path.join(tmp, "hub_steps2.log")
    sock = os.path.join(tmp, "keys.sock")
    with HubHarness(port=PORT, config_dir=saved, log_path=log2, args=["--key-socket", sock]) as hub:
        st, r = hub.http_get("/api/activities")
        acts = r.get("activities", r) if isinstance(r, dict) else r
        a = next((x for x in acts if str(x.get("id")) == "77"), {})
        check([x.get("plugin") for x in a.get("startSequence", [])] == ["kodi", "kodi"],
              "activity step keeps its plugin at load", a.get("startSequence"))
        st, sends = start_77(hub, log2)
        check(st == 200 and sends == want, "steps with plugin kodi go to kodi after a restart", sends)

        # A remote key whose plugin matches no command of the device: one log line per key
        seq = [0]

        def key(**kw):
            seq[0] += 1
            d = dict(seq=seq[0], ts=int(time.monotonic() * 1000), slot=1, button="Play", deviceId="59",
                     command="Play", transport="plugin", **kw)
            k = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
            k.sendto(json.dumps(d).encode(), sock)
            k.close()

        mark = len(open(log2, errors="replace").read())
        key(action="tap", plugin="kodi")
        for action in ("press", "hold", "hold", "release"):
            key(action=action, plugin="roku")
        key(action="tap", plugin="roku")
        time.sleep(1.5)
        delta = open(log2, errors="replace").read()[mark:]
        lines = [ln for ln in delta.splitlines() if "has no command 'Play', transport plugin, plugin roku, nothing sent" in ln]
        check(len(lines) == 2 and "cmd=Player.Play" in delta and "plugin=samsung-tv dev=59" not in delta,
              "key with a plugin the device lacks: one log line per press or tap", delta[-600:])
    shutil.rmtree(saved, ignore_errors=True)


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)))
        if not cond:
            failures.append(name)

    cfg = config_dir()
    tmp = tempfile.mkdtemp(prefix="combined_log_")
    log = os.path.join(tmp, "hub.log")
    web = http_server()
    tcp = TcpRecorder()
    wport = web.server_address[1]
    ports = "%d,%d" % (wport, tcp.port)
    pronto = PRONTO

    def log_text():
        time.sleep(0.3)
        return open(log, errors="replace").read()

    try:
        with HubHarness(port=PORT, config_dir=cfg, log_path=log, env={"HARMONY_TEST_NET_LOOPBACK_PORTS": ports}) as hub:
            def dev_by_id(dev_id):
                st, r = hub.http_get("/api/devices")
                return next((d for d in r.get("devices", []) if d.get("id") == dev_id), None)

            dev = {"id": "60", "name": "Living Receiver", "type": "Combined",
                   "transports": ["tcp", "http", "ir", "plugin"],
                   "controlPort": 2, "plugin": "samsung-tv", "config": {"host": "10.0.0.9"},
                   "mqttTopic": "should/be/dropped",
                   "http": {"netHost": "127.0.0.1", "netPort": wport, "httpAuthType": "basic",
                            "httpUser": "u", "httpPassword": "p",
                            "httpHeaders": [{"name": "X-Dev", "value": "d"}, {"name": "SOAPACTION", "value": "dev"}]},
                   "tcp": {"netHost": "127.0.0.1", "netPort": tcp.port},
                   "commands": [
                       {"name": "PowerOn", "transport": "tcp", "tcpPayload": "PWON\\r", "port": 3, "repeats": 5},
                       {"name": "Play", "transport": "http", "httpMethod": "POST", "httpPath": "/ctl",
                        "httpBody": "<x/>", "httpHeaders": [{"name": "SOAPACTION", "value": "cmd#Play"}]},
                       {"name": "HDMI 1", "transport": "ir", "keyCode": pronto, "port": 4},
                       {"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HOME"},
                       {"name": "Odd", "transport": "fax", "tcpPayload": "X"}]}
            st, r = hub.http_post("/api/device-save", dev)
            check(st == 200 and r.get("ok") is not False, "combined device saved", (st, r))
            d = dev_by_id("60") or {}
            check(d.get("type") == "Combined" and d.get("transports") == ["tcp", "http", "ir", "plugin"],
                  "type and transports kept", (d.get("type"), d.get("transports")))
            check(d.get("controlPort") == 2 and d.get("plugin") == "samsung-tv" and
                  d.get("config", {}).get("host") == "10.0.0.9", "IR port and plugin settings kept", d)
            check("mqttTopic" not in d and "netHost" not in d, "settings of unlisted transports dropped", d)
            h = d.get("http", {})
            check(h.get("netPort") == wport and h.get("httpPassword") == "" and h.get("hasHttpPassword") is True,
                  "http connection kept, password hidden", h)
            check(d.get("tcp", {}).get("netPort") == tcp.port, "tcp connection kept", d.get("tcp"))
            cmds = {c["name"]: c for c in d.get("commands", [])}
            p_on = cmds.get("PowerOn", {})
            check(p_on.get("transport") == "tcp" and p_on.get("keyCode") == "TCP:PowerOn" and
                  "port" not in p_on and "repeats" not in p_on, "TCP command: TCP keyCode, no IR fields", p_on)
            play = cmds.get("Play", {})
            check(play.get("keyCode") == "HTTP:Play" and play.get("httpHeaders") == [{"name": "SOAPACTION", "value": "cmd#Play"}],
                  "HTTP command keeps its own headers", play)
            hdmi = cmds.get("HDMI 1", {})
            check(hdmi.get("transport") == "ir" and hdmi.get("port") == 4 and hdmi.get("keyCode") == pronto,
                  "IR command keeps port and code", hdmi)
            check(cmds.get("Home", {}).get("transport") == "plugin", "plugin command", cmds.get("Home"))
            odd = cmds.get("Odd", {})
            check(odd.get("transport") == "tcp" and odd.get("keyCode") == "TCP:Odd", "unlisted transport falls back to the first", odd)

            # password kept on a save without it
            st, r = hub.http_post("/api/device-save", {"id": "60", "http": {"netHost": "127.0.0.1", "netPort": wport}})
            check(st == 200, "save without the password", (st, r))

            REQUESTS.clear()
            st, r = hub.http_post("/api/device-net-test", {"id": "60", "command": "Play"}, timeout=15)
            check(st == 200 and r.get("ok") is True, "HTTP command test", (st, r))
            req = REQUESTS[-1] if REQUESTS else {}
            hh = req.get("headers", {})
            check(req.get("method") == "POST" and req.get("path") == "/ctl" and req.get("body") == b"<x/>",
                  "HTTP command sent to the http connection", req)
            check(hh.get("SOAPACTION") == "cmd#Play" and hh.get("X-Dev") == "d", "command header wins, device header kept", hh)
            check(hh.get("Authorization") == "Basic dTpw", "stored password used", hh.get("Authorization"))

            st, r = hub.http_post("/api/device-net-test", {"id": "60", "command": "PowerOn"}, timeout=15)
            check(st == 200 and r.get("ok") is True and tcp.got and tcp.got[-1] == b"PWON\r",
                  "TCP command sent to the tcp connection", (r, tcp.got[-1:]))
            st, r = hub.http_post("/api/device-net-test", {"id": "60", "transport": "http"}, timeout=15)
            check(st == 200 and r.get("ok") is True, "connection test of the http connection", (st, r))
            st, r = hub.http_post("/api/device-net-test", {"id": "60"}, timeout=15)
            check(st == 400, "connection test needs a transport on a combined device", st)
            st, r = hub.http_post("/api/device-net-test", {"id": "60", "command": "HDMI 1"}, timeout=15)
            check(st == 400, "IR command is not a net test", st)

            # dry run: each command over its own sender
            for name in ("HDMI 1", "Home", "Play", "PowerOn"):
                st, r = hub.http_post("/api/ir-send", {"deviceId": "60", "command": name}, timeout=5)
                check(st == 200, "ir-send " + name, (st, r))
            text = log_text()
            check("port_mask 0x04" in text, "IR command over IR with its own port")
            check("Plugin command simulated: plugin=samsung-tv dev=60" in text and "cmd=KEY_HOME" in text,
                  "plugin command to the plugin")
            check("[DRY-RUN] HTTP POST http://127.0.0.1:%d/ctl" % wport in text, "HTTP command in dry run")
            check("[DRY-RUN] TCP 127.0.0.1:%d" % tcp.port in text, "TCP command in dry run")

            # command-save and commands-batch
            st, r = hub.http_post("/api/command-save", {"deviceId": "60", "name": "VolUp", "raw": "",
                                                        "transport": "tcp", "tcpPayload": "MVUP\\r"})
            st, r = hub.http_post("/api/command-save", {"deviceId": "60", "name": "Back", "raw": pronto,
                                                        "transport": "ir", "port": 1, "repeats": 2})
            st, r = hub.http_post("/api/commands-batch", {"deviceId": "60", "commands": [
                {"name": "Status", "raw": "", "transport": "http", "httpPath": "/status"},
                {"name": "Menu", "raw": "PLUGIN:samsung-tv:KEY_MENU"}]})
            cmds = {c["name"]: c for c in (dev_by_id("60") or {}).get("commands", [])}
            v = cmds.get("VolUp", {})
            check(v.get("transport") == "tcp" and v.get("tcpPayload") == "MVUP\\r", "command-save TCP command", v)
            b = cmds.get("Back", {})
            check(b.get("transport") == "ir" and b.get("port") == 1 and b.get("repeats") == 2, "command-save IR command", b)
            s = cmds.get("Status", {})
            check(s.get("transport") == "http" and s.get("httpPath") == "/status", "batch HTTP command", s)
            m = cmds.get("Menu", {})
            check(m.get("transport") == "plugin" and "port" not in m, "batch PLUGIN: code goes to the plugin", m)

            # a code without "transport": a Pronto code is IR, not the first transport (tcp)
            st, r = hub.http_post("/api/command-save", {"deviceId": "60", "name": "Learned", "raw": pronto})
            cmds = {c["name"]: c for c in (dev_by_id("60") or {}).get("commands", [])}
            check(cmds.get("Learned", {}).get("transport") == "ir", "command-save: a Pronto code goes on IR", cmds.get("Learned"))

            # the plugin settings form saves with type plugin:<id>: the device stays combined
            st, r = hub.http_post("/api/device-save", {"id": "60", "type": "plugin:samsung-tv", "config": {"host": "10.0.0.10"}})
            d = dev_by_id("60") or {}
            cmds = {c["name"]: c for c in d.get("commands", [])}
            check(st == 200 and d.get("type") == "Combined" and d.get("transports") == ["tcp", "http", "ir", "plugin"] and
                  d.get("tcp", {}).get("netPort") == tcp.port and cmds.get("PowerOn", {}).get("transport") == "tcp" and
                  d.get("config", {}).get("host") == "10.0.0.10",
                  "a plugin settings save keeps the device combined", (st, d.get("type"), d.get("transports"), d.get("config")))

            # taking tcp off the list: its command and connection stay, the command is not sent
            st, r = hub.http_post("/api/device-save", {"id": "60", "transports": ["http", "ir", "plugin"]})
            d = dev_by_id("60") or {}
            cmds = {c["name"]: c for c in d.get("commands", [])}
            check(st == 200 and cmds.get("PowerOn", {}).get("transport") == "tcp" and
                  cmds.get("PowerOn", {}).get("tcpPayload") == "PWON\\r" and d.get("tcp", {}).get("netPort") == tcp.port,
                  "tcp off the list: command and connection kept", (cmds.get("PowerOn"), d.get("tcp")))
            st, r = hub.http_post("/api/ir-send", {"deviceId": "60", "command": "PowerOn"}, timeout=5)
            check(st == 409 and "transport" in str(r.get("error", "")), "a command of a transport off the list is not sent", (st, r))
            st, r = hub.http_post("/api/device-save", {"id": "60", "transports": ["tcp", "http", "ir", "plugin"]})
            st, r = hub.http_post("/api/ir-send", {"deviceId": "60", "command": "PowerOn"}, timeout=5)
            check(st == 200, "tcp ticked again: the command is sent again", (st, r))
            st, r = hub.http_post("/api/ir-send", {"deviceId": "60", "command": "Nope"}, timeout=5)
            check(r.get("error") == "The device has no command of that name", "a missing command says so", (st, r))

            # two commands of one name on different transports are allowed (issue #382), each with a unique id
            st, r = hub.http_post("/api/device-save", {
                "id": "62", "name": "TV D", "type": "Combined", "transports": ["plugin", "ir"], "plugin": "samsung-tv",
                "commands": [{"name": "HDMI 2", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2"},
                             {"name": "hdmi 2", "transport": "ir", "keyCode": pronto}]})
            d62 = dev_by_id("62") or {}
            cmds62 = d62.get("commands", [])
            check(st == 200 and len(cmds62) == 2 and cmds62[0].get("id") and cmds62[1].get("id") and
                  cmds62[0]["id"] != cmds62[1]["id"],
                  "two commands of one name on different transports: 200 with unique ids", (st, cmds62))

            # every route checks names as the sender matches them: case ignored, names as stored
            # ('<', '>' and control characters dropped), per (transport, plugin) slot
            ir2 = "G:GoVideoO1 32 Bit:()(0xE0E07D82)():3"

            def tv(dev_id, cmds=None):
                return {"id": dev_id, "name": "TV " + dev_id, "type": "Combined", "transports": ["plugin", "ir"],
                        "plugin": "samsung-tv",
                        "commands": cmds or [{"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HOME"},
                                             {"name": "HDMI 2", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2"}]}

            def names(dev_id):
                return [(c["name"], c.get("transport")) for c in (dev_by_id(dev_id) or {}).get("commands", [])]

            def cmd_by_id(dev_id, cid):
                return next((c for c in (dev_by_id(dev_id) or {}).get("commands", []) if c.get("id") == cid), None)

            hub.http_post("/api/device-save", tv("70"))
            st, r = hub.http_post("/api/command-save", {"deviceId": "70", "name": "hdmi 2", "raw": ir2, "transport": "ir"})
            check(st == 200 and names("70") == [("Home", "plugin"), ("HDMI 2", "plugin"), ("hdmi 2", "ir")],
                  "command-save 'hdmi 2' on ir keeps 'HDMI 2' on plugin", (st, names("70")))
            st, r = hub.http_post("/api/command-save", {"deviceId": "70", "name": "Ho<me", "raw": "PLUGIN:samsung-tv:KEY_HOME", "transport": "plugin"})
            check(names("70") == [("Home", "plugin"), ("HDMI 2", "plugin"), ("hdmi 2", "ir")],
                  "command-save 'Ho<me' on same transport is 'Home'", names("70"))
            # rename onto another command's name in the SAME transport slot: 400
            st, r = hub.http_post("/api/command-save", {"deviceId": "70", "oldName": "Home", "name": "HDMI 2",
                                                        "raw": "PLUGIN:samsung-tv:KEY_HOME", "transport": "plugin"})
            check(st == 400 and "unique" in str(r.get("error", "")) and names("70") == [("Home", "plugin"), ("HDMI 2", "plugin"), ("hdmi 2", "ir")],
                  "rename onto another command's name in same transport: 400, nothing saved", (st, r, names("70")))
            hub.http_post("/api/device-save", tv("76", [
                {"name": "HDMI 2", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2"},
                {"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HOME"}]))
            st, r = hub.http_post("/api/command-save", {"deviceId": "76", "oldName": "Home", "name": "HDMI 2",
                                                        "raw": "PLUGIN:samsung-tv:KEY_HOME", "transport": "plugin"})
            check(st == 400 and names("76") == [("HDMI 2", "plugin"), ("Home", "plugin")],
                  "rename onto an earlier command's name in same transport: 400", (st, r, names("76")))
            st, r = hub.http_post("/api/command-save", {"deviceId": "76", "oldName": "home", "name": "Start",
                                                        "raw": "PLUGIN:samsung-tv:KEY_HOME"})
            check(st == 200 and names("76") == [("HDMI 2", "plugin"), ("Start", "plugin")], "rename by oldName (case ignored)",
                  (st, names("76")))
            hub.http_post("/api/device-save", tv("71"))
            st, r = hub.http_post("/api/commands-batch", {"deviceId": "71", "commands": [
                {"name": "hdmi 2", "raw": ir2, "transport": "ir"}, {"name": "Home>", "raw": ir2, "transport": "ir"},
                {"name": "Vol", "raw": "PLUGIN:samsung-tv:KEY_VOLUP", "transport": "plugin"},
                {"name": "VOL", "raw": ir2, "transport": "ir"}]})
            check(st == 200 and sorted((n.lower(), t) for n, t in names("71")) ==
                  [("hdmi 2", "ir"), ("hdmi 2", "plugin"), ("home", "ir"), ("home", "plugin"), ("vol", "ir"), ("vol", "plugin")],
                  "commands-batch: keeps one command per (name, transport)", (st, names("71")))
            pair = [{"name": "HDMI 2", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2"},
                    {"name": "HDMI 2", "transport": "ir", "keyCode": ir2}]
            for label, body in (("no type", {"id": "70", "commands": pair}),
                                ("type plugin:<id>", {"id": "70", "type": "plugin:samsung-tv", "commands": pair})):
                st, r = hub.http_post("/api/device-save", body)
                check(st == 200 and names("70") == [("HDMI 2", "plugin"), ("HDMI 2", "ir")],
                      "device-save of a stored combined device (%s) with a cross-transport pair: 200" % label, (st, r, names("70")))
            for i, other in enumerate(("Ho<me", "Home>", "Ho\tme")):
                did = str(72 + i)
                st, r = hub.http_post("/api/device-save", tv(did, [
                    {"name": "Home", "transport": "ir", "keyCode": ir2},
                    {"name": other, "transport": "ir", "keyCode": pronto}]))
                check(st == 400 and dev_by_id(did) is None, "new device with same-transport 'Home' and %r: 400" % other, (st, r))
            # the error names the command whole, also at the longest command name (127 bytes), and
            # says the rule: one name per transport and plugin, not per device (iranl on #589)
            long_name = "N" + "\u00e9" * 63
            st, r = hub.http_post("/api/device-save", tv("68", [
                {"name": long_name, "transport": "ir", "keyCode": ir2},
                {"name": long_name, "transport": "ir", "keyCode": pronto}]))
            check(st == 400 and r.get("error") == "Two commands are named \"%s\": a name must be unique per transport "
                  "and plugin" % long_name and dev_by_id("68") is None,
                  "device-save of a same-slot pair: 400, the whole name and the rule in the error", (st, r))
            hub.http_post("/api/device-save", tv("68", [{"name": long_name, "transport": "ir", "keyCode": ir2},
                                                        {"name": "Mute", "transport": "ir", "keyCode": pronto}]))
            st, r = hub.http_post("/api/command-save", {"deviceId": "68", "oldName": "Mute", "name": long_name,
                                                        "raw": pronto, "transport": "ir"})
            check(st == 400 and r.get("error") == "Another command of the device is named \"%s\": a name must be unique "
                  "per transport and plugin" % long_name,
                  "command-save onto a name in its slot: 400, the whole name and the rule in the error", (st, r))
            hub.http_post("/api/device-save", {"id": "75", "name": "Plain pair", "type": "plugin:samsung-tv", "plugin": "samsung-tv",
                                               "commands": [{"name": "HDMI 2", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2"},
                                                            {"name": "HDMI 2", "keyCode": ir2}]})
            st, r = hub.http_post("/api/device-save", {"id": "75", "type": "Combined"})
            check(st == 400 and (dev_by_id("75") or {}).get("type") != "Combined",
                  "Convert of a plugin device holding a same-transport pair: 400, still a plugin device", (st, r, (dev_by_id("75") or {}).get("type")))
            st, r = hub.http_post("/api/device-save", {"id": "66", "name": "Old pair renamed"})
            check(st == 200 and (dev_by_id("66") or {}).get("name") == "Old pair renamed",
                  "a device that holds a pair from before still takes other changes", (st, r))
            # a same-slot pair from before blocks only a save into that slot (API.md 3.5)
            st, r = hub.http_post("/api/command-save", {"deviceId": "67", "commandId": "sp3", "name": "Vol", "raw": ir2,
                                                        "transport": "ir", "commandClass": "repeatable"})
            check(st == 200 and (cmd_by_id("67", "sp3") or {}).get("commandClass") == "repeatable",
                  "command-save of a command outside a pair from before: 200", (st, r, names("67")))
            st, r = hub.http_post("/api/command-save", {"deviceId": "67", "name": "Mute", "raw": ir2, "transport": "ir"})
            check(st == 200 and ("Mute", "ir") in names("67"), "command-save of a new command beside a pair from before: 200",
                  (st, r, names("67")))
            st, r = hub.http_post("/api/command-save", {"deviceId": "67", "commandId": "sp2", "name": "home",
                                                        "raw": "PLUGIN:samsung-tv:KEY_HOME2", "transport": "plugin",
                                                        "commandClass": "repeatable"})
            check(st == 400 and "\"Home\"" in str(r.get("error", "")) and
                  (cmd_by_id("67", "sp2") or {}).get("commandClass") is None,
                  "command-save into the pair's own slot: 400 naming the other command, nothing saved", (st, r))
            st, r = hub.http_post("/api/command-save", {"deviceId": "67", "commandId": "sp3", "name": "HOME",
                                                        "raw": "PLUGIN:samsung-tv:KEY_VOLUP", "transport": "plugin"})
            check(st == 400 and (cmd_by_id("67", "sp3") or {}).get("name") == "Vol",
                  "rename onto the pair's name in its slot: 400", (st, r, names("67")))
            st, r = hub.http_post("/api/command-save", {"deviceId": "67", "commandId": "sp2", "name": "Home 2",
                                                        "raw": "PLUGIN:samsung-tv:KEY_HOME2", "transport": "plugin"})
            check(st == 200 and names("67")[:2] == [("Home", "plugin"), ("Home 2", "plugin")],
                  "renaming one of the pair to a free name: 200", (st, r, names("67")))

            # a plugin device with an infrared alternative, converted: irKeyCode stays on the command
            st, r = hub.http_post("/api/device-save", {
                "id": "63", "name": "TV E", "type": "plugin:samsung-tv", "plugin": "samsung-tv",
                "commands": [{"name": "HDMI 2", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2", "irKeyCode": pronto}]})
            before = ((dev_by_id("63") or {}).get("commands") or [{}])[0]
            st, r = hub.http_post("/api/device-save", {"id": "63", "type": "Combined"})
            after = ((dev_by_id("63") or {}).get("commands") or [{}])[0]
            check(before.get("irKeyCode") == pronto and after.get("irKeyCode") == pronto and after.get("transport") == "plugin",
                  "converted plugin device keeps irKeyCode", (before, after))

            # a command's transport on save (second review, point 3): a code saved over an existing
            # command without "transport" goes by the code when it plainly belongs to another listed
            # transport; a "transport" the device does not list (other than the command's own) or does
            # not know is refused with 400 and nothing is saved
            form_hdr = {"Content-Type": "application/x-www-form-urlencoded"}
            hub.http_post("/api/device-save", {
                "id": "64", "name": "TV T", "type": "Combined", "transports": ["plugin", "ir"], "plugin": "samsung-tv",
                "commands": [{"name": "HDMI 2", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2"},
                             {"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HOME"},
                             {"name": "Menu", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_MENU"}]})
            st, r = hub.http_post("/ir/command", None, headers=form_hdr,
                                  raw=urlencode({"deviceId": "64", "name": "HDMI 2", "raw": pronto}).encode())
            cmds = {c["name"]: c for c in (dev_by_id("64") or {}).get("commands", [])}
            check(st == 200 and cmds.get("HDMI 2", {}).get("transport") == "ir",
                  "learned code over a plugin command goes on IR", (st, cmds.get("HDMI 2")))
            st, r = hub.http_post("/api/commands-batch", {"deviceId": "64", "commands": [
                {"name": "Home", "raw": "G:GoVideoO1 32 Bit:()(0xE0E0E01F)():3"}]})
            cmds = {c["name"]: c for c in (dev_by_id("64") or {}).get("commands", [])}
            check(cmds.get("Home", {}).get("transport") == "ir", "batch: IR code over a plugin command goes on IR", cmds.get("Home"))
            st, r = hub.http_post("/api/command-save", {"deviceId": "64", "name": "Menu", "raw": "FADE_UP"})
            cmds = {c["name"]: c for c in (dev_by_id("64") or {}).get("commands", [])}
            check(cmds.get("Menu", {}).get("transport") == "plugin", "a text that only looks like IR keeps the stored transport",
                  cmds.get("Menu"))
            for n, raw, want in (("c1", "FADE_UP", "plugin"), ("c2", "F1_PRESS", "plugin"), ("c3", "CAFE mode", "plugin"),
                                 ("c4", "2024 show", "plugin"), ("c5", "f38000P100S200", "ir"), ("c6", pronto, "ir"),
                                 ("c7", "0000 006D 0000 0001", "plugin")):
                hub.http_post("/api/command-save", {"deviceId": "64", "name": n, "raw": raw})
                c = next((x for x in (dev_by_id("64") or {}).get("commands", []) if x["name"] == n), {})
                check(c.get("transport") == want, "code %r without transport: %s" % (raw, want), c)
            before = dev_by_id("64")
            for t in ("http", "infrared", 5):
                st, r = hub.http_post("/api/command-save", {"deviceId": "64", "name": "New_" + str(t), "raw": pronto, "transport": t})
                check(st == 400 and "transport" in str(r.get("error", "")), "command-save transport %r: 400" % (t,), (st, r))
            st, r = hub.http_post("/api/commands-batch", {"deviceId": "64", "commands": [
                {"name": "B1", "raw": pronto, "transport": "ir"}, {"name": "B2", "raw": pronto, "transport": "tcp"}]})
            check(st == 400 and dev_by_id("64") == before, "batch with an unlisted transport: 400, nothing saved", (st, r))
            # a command kept while its transport is off the list: saved with its own transport it stays
            hub.http_post("/api/device-save", {
                "id": "65", "name": "Amp T", "type": "Combined", "transports": ["plugin", "ir", "http"], "plugin": "samsung-tv",
                "controlPort": 4, "http": {"netHost": "127.0.0.1", "netPort": wport},
                "commands": [{"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HOME"},
                             {"name": "Vol+", "transport": "ir", "keyCode": pronto, "port": 2},
                             {"name": "Play", "transport": "http", "httpMethod": "POST", "httpPath": "/ctl"}]})
            hub.http_post("/api/device-save", {"id": "65", "transports": ["plugin"]})
            for n, tr in (("Vol+", "ir"), ("Play", "http")):
                c = next(x for x in dev_by_id("65")["commands"] if x["name"] == n)
                st, r = hub.http_post("/ir/command", None, headers=form_hdr, raw=urlencode(
                    {"deviceId": "65", "name": n, "oldName": n, "raw": c.get("raw") or c.get("keyCode"), "mode": "plugin",
                     "transport": tr}).encode())
                c2 = next(x for x in dev_by_id("65")["commands"] if x["name"] == n)
                check(st == 200 and c2.get("transport") == tr and (c2.get("port") == 2 if tr == "ir" else c2.get("httpPath") == "/ctl"),
                      "%s saved with its own (unticked) transport keeps it" % n, (st, c2))

            # each transport's own send path, and what keeps the settings of a transport taken off
            # the list (second review, suggestions: tests that catch a change of the fix commit)
            pdir = os.path.join(hub.data_dir, "plugins", "samsung-tv")
            os.makedirs(pdir, exist_ok=True)
            with open(os.path.join(pdir, "manifest.json"), "w") as f:
                json.dump({"id": "samsung-tv", "name": "Samsung TV", "version": "1.1.0", "entrypoint": "bin/drv",
                           "device_definition": {
                               "device_type": "samsung_tv", "display_name": "Samsung TV",
                               "config_fields": [{"key": "host", "type": "string"},
                                                 {"key": "hdmi_via_ir", "type": "boolean"}],
                               "default_commands": [
                                   {"name": "HDMI 2", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2", "irKeyCode": ir2,
                                    "irWhen": "hdmi_via_ir"},
                                   {"name": "Volume", "keyCode": "PLUGIN:samsung-tv:SET_VOLUME", "range": [0, 100]}]}}, f)
            ws = hub.ws()
            ws.drain()
            with KeyPipeReader(hub.mock_dir) as pipe:
                # hub_daemon sends one RELEASE once the key pipe opens (tried once a second after
                # start): let it arrive before the sends below
                time.sleep(1.5)
                hub.http_post("/api/device-save", {
                    "id": "80", "name": "Six", "type": "Combined", "transports": ["ir", "bt", "mqtt", "plugin"],
                    "controlPort": 4, "bdaddr": "00:11:22:33:44:55", "mqttTopic": "home/six/{command}",
                    "plugin": "samsung-tv", "config": {"host": "10.0.0.9", "hdmi_via_ir": True},
                    "commands": [{"name": "IrKey", "transport": "ir", "keyCode": ir2},
                                 {"name": "BtKey", "transport": "bt", "keyCode": "HID:07:52"},
                                 {"name": "MqKey", "transport": "mqtt", "keyCode": ""},
                                 {"name": "HDMI 2", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2",
                                  "irKeyCode": ir2, "irWhen": "hdmi_via_ir"}]})

                def sent(name, action=None):
                    time.sleep(0.3)
                    mark = len(open(log, errors="replace").read())
                    with pipe.lock:
                        pipe.commands.clear()
                    body = {"deviceId": "80", "command": name}
                    if action:
                        body["action"] = action
                    st, r = hub.http_post("/api/ir-send", body, timeout=5)
                    time.sleep(0.3)
                    text = open(log, errors="replace").read()[mark:]
                    with pipe.lock:
                        keys = [c["command"] for c in pipe.commands]
                    events = []
                    while True:
                        try:
                            m = ws.recv_json(timeout=0.2)
                        except Exception:
                            break
                        if not m:
                            break
                        if m.get("type") == "button":
                            events.append("%s/%s" % (m.get("button") or m.get("command"), m.get("action")))
                    return st, text, keys, events

                st, text, keys, ev = sent("BtKey", "press")
                check(st == 200 and keys == ["KBD_DOWN 52"] and "IR Keycode simulated" not in text,
                      "Bluetooth command goes through the key pipe", (st, keys, text[-300:]))
                st, text, keys, ev = sent("BtKey", "release")
                check(keys == ["RELEASE"], "Bluetooth release through the key pipe", keys)
                st, text, keys, ev = sent("MqKey")
                check(st == 200 and "MqKey/press" in ev and "IR Keycode simulated" not in text and not keys,
                      "MQTT command is a button event", (st, ev, keys, text[-300:]))
                st, text, keys, ev = sent("HDMI 2")
                check("IR Keycode simulated: %s" % ir2 in text and "Plugin command simulated" not in text,
                      "plugin command with its infrared alternative on: sent as IR", text[-400:])
                hub.http_post("/api/device-save", {"id": "80", "config": {"host": "10.0.0.9", "hdmi_via_ir": False}})
                st, text, keys, ev = sent("HDMI 2")
                check("Plugin command simulated" in text and "cmd=KEY_HDMI2" in text, "infrared alternative off: to the plugin",
                      text[-400:])
                st, text, keys, ev = sent("IrKey")
                check("port_mask 0x04" in text and not keys, "IR command over IR with the device's port", text[-300:])

            # the plugin's manifest fills only a plugin command: an IR command named like a manifest
            # command gets neither its range nor its infrared alternative
            st, r = hub.http_post("/api/device-save", {"id": "80", "commands": (dev_by_id("80") or {}).get("commands", []) + [
                {"name": "Volume", "transport": "ir", "keyCode": ir2}]})
            vol = next((c for c in (dev_by_id("80") or {}).get("commands", []) if c["name"] == "Volume"), {})
            check(st == 200 and vol.get("transport") == "ir" and "range" not in vol and "irKeyCode" not in vol,
                  "manifest range not put on an IR command", (st, vol))
            hub.http_post("/api/command-save", {"deviceId": "80", "name": "Volume2", "raw": ir2, "transport": "ir"})
            st, r = hub.http_post("/api/commands-batch", {"deviceId": "80", "commands": [
                {"name": "HDMI 2b", "raw": ir2, "transport": "ir"}, {"name": "Empty", "raw": "", "transport": "plugin"}]})
            cmds = {c["name"]: c for c in (dev_by_id("80") or {}).get("commands", [])}
            check("irKeyCode" not in cmds.get("HDMI 2b", {}) and "Empty" not in cmds,
                  "batch: no manifest fill on IR, no plugin command without a code", (r, cmds.get("HDMI 2b"), cmds.get("Empty")))
            # a transport taken off the list keeps its settings while a command names it
            st, r = hub.http_post("/api/device-save", {"id": "80", "transports": ["plugin"]})
            d = dev_by_id("80") or {}
            check(d.get("controlPort") == 4 and d.get("mqttTopic") == "home/six/{command}" and
                  d.get("bdaddr") == "00:11:22:33:44:55" and "btAutoReconnect" in d,
                  "unticked ir, bt and mqtt keep their settings", d)
            time.sleep(0.4)
            ws.send_json({"action": "send_command", "deviceId": "80", "command": "IrKey", "id": "off1"})
            ack = None
            end = time.time() + 3
            while time.time() < end and ack is None:
                try:
                    m = ws.recv_json(timeout=0.5)
                except Exception:
                    break
                if m and m.get("id") == "off1":
                    ack = m
            check(ack is not None and ack.get("ok") is False and ack.get("code") == 409,
                  "WebSocket: a command of an unticked transport is 409", ack)
            hub.http_post("/api/device-save", {"id": "80", "transports": ["ir", "bt", "mqtt", "plugin"]})
            time.sleep(0.4)
            mark = len(open(log, errors="replace").read())
            st, r = hub.http_post("/api/ir-send", {"deviceId": "80", "command": "IrKey"}, timeout=5)
            time.sleep(0.3)
            check(st == 200 and "port_mask 0x04" in open(log, errors="replace").read()[mark:],
                  "ticked again: sent with the kept port", st)
            ws.close()

            # a kept connection can be removed (second review, suggestion): "http": null drops it,
            # with its user and password, once no transport lists it and no command names it
            def stored_dev(dev_id):
                with open(os.path.join(hub.data_dir, "config", "devices.json")) as f:
                    return next((d for d in json.load(f)["devices"] if str(d.get("id")) == dev_id), {})

            hub.http_post("/api/device-save", {
                "id": "81", "name": "Lamp C", "type": "Combined", "transports": ["plugin", "http"], "plugin": "samsung-tv",
                "http": {"netHost": "127.0.0.1", "netPort": wport, "httpAuthType": "basic", "httpUser": "u", "httpPassword": "pw"},
                "commands": [{"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HOME"},
                             {"name": "On", "transport": "http", "httpPath": "/on"}]})
            st, r = hub.http_post("/api/device-save", {"id": "81", "http": None})
            check(st == 400 and stored_dev("81").get("http", {}).get("httpPassword") == "pw",
                  "http: null while http is listed: 400, connection kept", (st, r))
            hub.http_post("/api/device-save", {"id": "81", "transports": ["plugin"]})
            st, r = hub.http_post("/api/device-save", {"id": "81", "http": None})
            check(st == 400 and "http" in stored_dev("81"), "http: null while a command names it: 400", (st, r))
            hub.http_post("/api/command-delete", {"deviceId": "81", "command": "On"})
            st, r = hub.http_post("/api/device-save", {"id": "81", "http": None})
            d = stored_dev("81")
            check(st == 200 and "http" not in d and "http" not in (dev_by_id("81") or {}) and
                  [c["name"] for c in d.get("commands", [])] == ["Home"],
                  "http: null once nothing uses it: connection and password removed", (st, r, d.get("http")))

            # a new device gets the sequences of its plugins' default commands, and their steps stay
            # with their own plugin when another one has a command of that name
            for pid in ("seq-a", "seq-b"):
                pdir = os.path.join(hub.data_dir, "plugins", pid)
                os.makedirs(pdir, exist_ok=True)
                with open(os.path.join(pdir, "manifest.json"), "w") as f:
                    json.dump({"id": pid, "name": pid, "version": "1.0.0", "entrypoint": "bin/drv",
                               "device_definition": {"device_type": pid, "display_name": pid, "default_commands": [
                                   {"name": "Check"},
                                   {"name": "Wake " + pid, "transport": "macro", "macroSteps": [
                                       {"type": "command", "command": "Check", "stopOnError": True},
                                       {"type": "delay", "delay": 500}]}]}}, f)
            st, r = hub.http_post("/api/device-save", {"id": "83", "name": "Two", "type": "Combined",
                                                       "transports": ["plugin"], "plugin": "seq-a",
                                                       "plugins": {"seq-a": {}, "seq-b": {}}, "commands": []})
            cmds = stored_dev("83").get("commands", [])
            for pid in ("seq-a", "seq-b"):
                chk = next((c for c in cmds if c["name"] == "Check" and c.get("plugin") == pid), {})
                steps = next((c for c in cmds if c["name"] == "Wake " + pid), {}).get("macroSteps")
                check(st == 200 and chk.get("id") and steps == [
                    {"type": "command", "commandId": chk["id"], "command": "Check", "transport": "plugin",
                     "plugin": pid, "stopOnError": True}, {"type": "delay", "delay": 500}],
                      "sequence of %s: steps tied to that plugin" % pid, (st, r, cmds))

            # a combined device stays combined, so a save with another type is refused (second
            # review, suggestion "Convert is one way" and the smaller point on plugin:<other id>)
            hub.http_post("/api/device-save", {"id": "82", "name": "TV Y", "type": "Combined", "transports": ["plugin", "ir"],
                                               "plugin": "samsung-tv", "commands": []})
            for t in ("IR", "HTTP", "BT", "Generic", "plugin", "plugin:other-plug"):
                st, r = hub.http_post("/api/device-save", {"id": "82", "type": t, "name": "TV Y " + t})
                d = dev_by_id("82") or {}
                check(st == 400 and "combined" in str(r.get("error", "")).lower() and d.get("name") == "TV Y" and
                      d.get("plugin") == "samsung-tv" and d.get("type") == "Combined", "type %r on a combined device: 400" % t, (st, r, d.get("plugin")))
            for t in ("Combined", "combined", "", "plugin:samsung-tv"):
                st, r = hub.http_post("/api/device-save", {"id": "82", "type": t, "isPowerAlwaysOn": True})
                check(st == 200 and (dev_by_id("82") or {}).get("type") == "Combined", "type %r on a combined device: 200" % t, (st, r))
            st, r = hub.http_post("/api/device-save", {"id": "82", "plugin": "kodi"})
            check(st == 200 and (dev_by_id("82") or {}).get("plugin") == "kodi", "the plugin field still changes the plugin", (st, r))

            # a command of an unticked transport is refused by every send path up front (second
            # review, smaller point): REST 409, a queued WebSocket send 409 (it was acked "started"
            # and skipped later), an activity dry run marks the step
            hub.http_post("/api/device-save", {
                "id": "83", "name": "Amp Q", "type": "Combined", "transports": ["plugin", "tcp"], "plugin": "samsung-tv",
                "tcp": {"netHost": "127.0.0.1", "netPort": tcp.port},
                "commands": [{"name": "Home", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HOME"},
                             {"name": "Play", "transport": "tcp", "tcpPayload": "PLAY"}]})
            hub.http_post("/api/device-save", {"id": "83", "transports": ["plugin"]})
            st, r = hub.http_post("/api/ir-send", {"deviceId": "83", "command": "Play"}, timeout=5)
            check(st == 409 and "transport" in str(r.get("error", "")), "REST: an unticked transport's command is 409", (st, r))
            ws = hub.ws()
            ws.drain()
            time.sleep(0.4)
            mark = len(open(log, errors="replace").read())
            ws.send_json({"action": "send_command", "deviceId": "83", "command": ["Home", "Play"], "id": "q1"})
            ack = None
            end = time.time() + 3
            while time.time() < end and ack is None:
                try:
                    m = ws.recv_json(timeout=0.5)
                except Exception:
                    break
                if m and m.get("id") == "q1":
                    ack = m
            time.sleep(1.0)
            check(ack is not None and ack.get("ok") is False and ack.get("code") == 409 and
                  "Plugin command simulated: plugin=samsung-tv dev=83" not in open(log, errors="replace").read()[mark:],
                  "queued send with an unticked transport's command: 409, nothing sent", ack)
            ws.close()
            st, r = hub.http_post("/api/activity-save", {
                "id": "33", "name": "Amp Q on", "type": "Custom", "devices": ["83"], "deviceIds": ["83"],
                "startSequence": [{"type": "Command", "deviceId": "83", "command": "Home"},
                                  {"type": "Command", "deviceId": "83", "command": "Play"}], "stopSequence": []})
            st, r = hub.http_post("/api/activity", {"activity": "33", "dry_run": True})
            steps = [(x.get("command"), x.get("notSent")) for x in (r.get("steps") or []) if x.get("deviceId") == "83"]
            check(st == 200 and ("Play", "transport off") in steps and ("Home", None) in steps,
                  "activity dry run marks the step that will not be sent", (st, steps))

            # a queued send asks for a value only for a plugin command with a range: an IR command of a
            # combined device that carries its own range is sent like a single one (second review,
            # smaller point on hw_device_command_needs_value())
            hub.http_post("/api/device-save", {
                "id": "84", "name": "TV R", "type": "Combined", "transports": ["ir", "plugin"], "plugin": "samsung-tv",
                "commands": [{"name": "VolIr", "transport": "ir", "keyCode": ir2, "range": [0, 100]},
                             {"name": "VolPl", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:SET_VOLUME", "range": [0, 100]}]})
            ws = hub.ws()
            ws.drain()
            acks = {}
            for rid, cmd in (("v1", ["VolIr", "VolIr"]), ("v2", ["VolPl", "VolPl"])):
                time.sleep(1.5)
                ws.send_json({"action": "send_command", "deviceId": "84", "command": cmd, "id": rid})
                end = time.time() + 3
                while time.time() < end and rid not in acks:
                    try:
                        m = ws.recv_json(timeout=0.5)
                    except Exception:
                        break
                    if m and m.get("id") == rid:
                        acks[rid] = m
            ws.close()
            check(acks.get("v1", {}).get("ok") is True, "queued IR command with its own range: sent", acks.get("v1"))
            check(acks.get("v2", {}).get("ok") is False and acks.get("v2", {}).get("code") == 400,
                  "queued plugin command with a range: value required", acks.get("v2"))

            # the infrared alternative belongs to the device's plugin: a combined device without a
            # plugin does not send a plugin command's irKeyCode (second review, smaller point)
            hub.http_post("/api/device-save", {
                "id": "85", "name": "No plugin", "type": "Combined", "transports": ["plugin", "ir"],
                "config": {"hdmi_via_ir": True},
                "commands": [{"name": "HDMI 2", "transport": "plugin", "keyCode": "PLUGIN:samsung-tv:KEY_HDMI2",
                              "irKeyCode": ir2, "irWhen": "hdmi_via_ir"}]})
            time.sleep(0.4)
            mark = len(open(log, errors="replace").read())
            st, r = hub.http_post("/api/ir-send", {"deviceId": "85", "command": "HDMI 2"}, timeout=5)
            time.sleep(0.3)
            check("IR Keycode simulated" not in open(log, errors="replace").read()[mark:],
                  "no plugin on the device: the infrared alternative is not used", (st, r))

            # a plain HTTP device: unchanged, then turned into a combined one
            plain = {"id": "61", "name": "Lamp", "type": "HTTP", "netHost": "127.0.0.1", "netPort": wport,
                     "httpAuthType": "bearer", "httpToken": "t0k",
                     "commands": [{"name": "On", "httpPath": "/on",
                                   "httpHeaders": [{"name": "X-Cmd", "value": "1"}]}]}
            hub.http_post("/api/device-save", plain)
            d = dev_by_id("61") or {}
            on = (d.get("commands") or [{}])[0]
            check(d.get("type") == "HTTP" and "transport" not in on and "transports" not in d,
                  "plain HTTP device saves as before", d)
            check(on.get("httpHeaders") == [{"name": "X-Cmd", "value": "1"}], "plain HTTP command keeps its headers", on)
            st, r = hub.http_post("/api/device-save", {"id": "61", "type": "Combined"})
            d = dev_by_id("61") or {}
            on = (d.get("commands") or [{}])[0]
            check(d.get("transports") == ["http"] and d.get("http", {}).get("netPort") == wport and
                  d.get("http", {}).get("hasHttpToken") is True and "netHost" not in d,
                  "converted: connection moved into http", d)
            check(on.get("transport") == "http" and on.get("keyCode") == "HTTP:On", "converted: command marked http", on)
            REQUESTS.clear()
            st, r = hub.http_post("/api/device-net-test", {"id": "61", "command": "On"}, timeout=15)
            req = REQUESTS[-1] if REQUESTS else {}
            check(r.get("ok") is True and req.get("headers", {}).get("Authorization") == "Bearer t0k",
                  "converted: token still sent", (r, req.get("headers")))

            # a new combined device in one JSON request (the web UI's device templates)
            st, r = hub.http_post("/api/new-device", {
                "name": "Kodi", "manufacturer": "Kodi", "model": "21", "type": "Combined", "transports": ["http", "bt"],
                "http": {"netHost": "127.0.0.1", "netPort": wport, "httpAuthType": "basic",
                         "httpUser": "kodi", "httpPassword": "pw"},
                "commands": [{"name": "Home", "transport": "http", "httpMethod": "POST", "httpPath": "/jsonrpc",
                              "httpBody": '{"jsonrpc":"2.0","id":1,"method":"Input.Home"}'}]})
            new_id = r.get("deviceId") if isinstance(r, dict) else None
            d = dev_by_id(new_id) or {}
            names = {c["name"]: c for c in d.get("commands", [])}
            check(st == 200 and d.get("transports") == ["http", "bt"] and d.get("http", {}).get("hasHttpPassword") is True,
                  "new combined device from one JSON request", (st, r, d))
            check(names.get("Home", {}).get("keyCode") == "HTTP:Home" and names.get("Connect", {}).get("transport") == "bt",
                  "its HTTP command, and Connect added for bt", names)
            REQUESTS.clear()
            st, r = hub.http_post("/api/device-net-test", {"id": new_id, "command": "Home"}, timeout=15)
            req = REQUESTS[-1] if REQUESTS else {}
            check(r.get("ok") is True and req.get("headers", {}).get("Authorization") == "Basic a29kaTpwdw==",
                  "new combined device sends with its password", (r, req.get("headers")))

            st, _ = hub.http_post("/api/device-save", {"id": "60", "transports": ["fax"]})
            check(st == 400, "400 for an unknown transport", st)
            st, _ = hub.http_post("/api/device-save", {"id": "60", "http": {"netPort": 70000}})
            check(st == 400, "400 for a bad port in http", st)

            # Issue #382 + multi-plugin: multiple plugins on one combined device, ambiguous name -> 409,
            # commandId & transport disambiguation, and id stability across rename
            st, r = hub.http_post("/api/device-save", {
                "id": "90", "name": "Multi TV", "type": "Combined",
                "transports": ["ir", "plugin"],
                "plugins": {
                    "samsung-tv": {"host": "10.0.0.91", "hdmi_ir": True},
                    "kodi": {"host": "10.0.0.92", "hdmi_ir": False}
                },
                "commands": [
                    {"name": "Play", "transport": "ir", "keyCode": pronto, "port": 1},
                    {"name": "Play", "transport": "plugin", "plugin": "samsung-tv", "keyCode": "PLUGIN:samsung-tv:KEY_PLAY",
                     "irKeyCode": ir2, "irWhen": "hdmi_ir"},
                    {"name": "Play", "transport": "plugin", "plugin": "kodi", "keyCode": "PLUGIN:kodi:Player.PlayPause"}
                ]
            })
            d90 = dev_by_id("90") or {}
            cmds90 = d90.get("commands", [])
            check(st == 200 and len(cmds90) == 3 and len({c.get("id") for c in cmds90}) == 3,
                  "multi-plugin + ir same-named Play commands saved with 3 unique ids", (st, cmds90))
            id_ir = cmds90[0]["id"]
            id_sam = cmds90[1]["id"]
            id_kodi = cmds90[2]["id"]

            # Ambiguous name-only send -> 409; live: true -> 200; queued WS -> 409
            st, r = hub.http_post("/api/ir-send", {"deviceId": "90", "command": "Play"}, timeout=5)
            check(st == 409 and "commandId" in str(r.get("error", "")), "ambiguous ir-send returns 409", (st, r))

            st, r = hub.http_post("/api/ir-send", {"deviceId": "90", "command": "Play", "live": True}, timeout=5)
            check(st == 200 and r.get("ok") is True, "live ir-send on ambiguous Play succeeds (first match)", (st, r))

            ws = hub.ws()
            ws.drain()
            ws.send_json({"action": "send_command", "deviceId": "90", "command": "Play", "num_repeats": 2, "id": "ambig_q"})
            ack_q = None
            end = time.time() + 3
            while time.time() < end and not ack_q:
                try:
                    m = ws.recv_json(timeout=0.5)
                except Exception:
                    break
                if m and m.get("id") == "ambig_q":
                    ack_q = m
            ws.close()
            check(ack_q and ack_q.get("ok") is False and ack_q.get("code") == 409,
                  "queued WS send_command on ambiguous Play refuses with 409", ack_q)

            # Disambiguate by commandId: samsung-tv uses its own config (hdmi_ir=True -> IR), kodi goes to kodi plugin
            st, r = hub.http_post("/api/ir-send", {"deviceId": "90", "commandId": id_sam}, timeout=5)
            check(st == 200, "ir-send by commandId (samsung-tv with hdmi_ir)", (st, r))
            st, r = hub.http_post("/api/ir-send", {"deviceId": "90", "commandId": id_kodi}, timeout=5)
            check(st == 200, "ir-send by commandId (kodi)", (st, r))
            text = log_text()
            check("Plugin command simulated: plugin=kodi dev=90 (Multi TV) cmd=Player.PlayPause" in text,
                  "multi-plugin kodi command dispatched to kodi", text[-400:])

            # Rename by commandId preserves id and leaves siblings untouched
            st, r = hub.http_post("/api/command-save", {"deviceId": "90", "commandId": id_ir, "name": "Play IR"})
            cmds90_after = {c["id"]: c for c in (dev_by_id("90") or {}).get("commands", [])}
            check(st == 200 and cmds90_after.get(id_ir, {}).get("name") == "Play IR" and
                  cmds90_after.get(id_sam, {}).get("name") == "Play" and
                  cmds90_after.get(id_kodi, {}).get("name") == "Play",
                  "rename by commandId keeps id and siblings", (st, cmds90_after))

            # Ambiguous delete -> 409; delete by commandId -> 200
            st, r = hub.http_post("/api/command-delete", {"deviceId": "90", "command": "Play"})
            check(st == 409, "ambiguous command-delete returns 409", (st, r))
            st, r = hub.http_post("/api/command-delete", {"deviceId": "90", "commandId": id_sam})
            cmds90_del = (dev_by_id("90") or {}).get("commands", [])
            check(st == 200 and [c["id"] for c in cmds90_del] == [id_ir, id_kodi],
                  "command-delete by commandId removes only target", (st, cmds90_del))

            # Finding 1: form post with config as JSON text updates plugins[primary]
            st, r = hub.http_post("/api/device-save", None,
                                  raw=urlencode({"id": "90", "type": "plugin:samsung-tv", "config": json.dumps({"host": "10.0.0.99"})}).encode(),
                                  headers=form_hdr)
            d90_cfg = dev_by_id("90") or {}
            check(st == 200 and d90_cfg.get("plugins", {}).get("samsung-tv", {}).get("host") == "10.0.0.99",
                  "form post config JSON text updates plugins[primary]", (st, d90_cfg.get("plugins")))

            # Finding 3: stale commandId falls back to name; device-save without ids keeps stored ids; Finding 5: long id replaced
            st, r = hub.http_post("/api/ir-send", {"deviceId": "60", "commandId": "c_deadbeef", "command": "PowerOn"}, timeout=5)
            check(st == 200, "stale commandId falls back to name", (st, r))
            st, r = hub.http_post("/api/device-save", {
                "id": "91", "name": "IdKeep", "type": "Combined", "transports": ["ir"],
                "commands": [{"id": "x" * 40, "name": "Up", "transport": "ir", "keyCode": pronto}]})
            cid_1 = ((dev_by_id("91") or {}).get("commands") or [{}])[0].get("id", "")
            check(st == 200 and len(cid_1) <= 15 and cid_1 != "x" * 40, "overlong id replaced with bounded id", cid_1)
            st, r = hub.http_post("/api/device-save", {
                "id": "91", "commands": [{"name": "Up", "transport": "ir", "keyCode": pronto}]})
            cid_2 = ((dev_by_id("91") or {}).get("commands") or [{}])[0].get("id", "")
            check(st == 200 and cid_2 == cid_1, "device-save without id keeps stored slot id", (cid_1, cid_2))

            # Finding 4: WS send_command with commandId alone + hold_secs
            ws = hub.ws()
            ws.drain()
            ws.send_json({"action": "send_command", "deviceId": "90", "commandId": id_kodi, "hold_secs": 0.3, "id": "cid_hold"})
            ack_h = None
            end = time.time() + 3
            while time.time() < end and not ack_h:
                try:
                    m = ws.recv_json(timeout=0.5)
                except Exception:
                    break
                if m and m.get("id") == "cid_hold":
                    ack_h = m
            ws.close()
            check(ack_h and ack_h.get("ok") is True, "WS send_command with commandId alone + hold_secs", ack_h)

            # Pass-3 Finding 2 & 3: held send_command with plugin targets kodi (not samsung-tv),
            # and live: true single press by name succeeds even while a hold job is running
            st, _ = hub.http_post("/api/device-save", {
                "id": "90", "name": "Multi TV", "type": "Combined",
                "transports": ["ir", "plugin"],
                "plugins": {
                    "samsung-tv": {"host": "10.0.0.91", "hdmi_ir": False},
                    "kodi": {"host": "10.0.0.92", "hdmi_ir": False}
                },
                "commands": [
                    {"name": "Play", "transport": "ir", "keyCode": pronto, "port": 1},
                    {"name": "Play", "transport": "plugin", "plugin": "samsung-tv", "keyCode": "PLUGIN:samsung-tv:KEY_PLAY"},
                    {"name": "Play", "transport": "plugin", "plugin": "kodi", "keyCode": "PLUGIN:kodi:Player.PlayPause"}
                ]
            })
            check(st == 200, "re-save Multi TV with two plugins for hold+live checks", st)
            mark = len(log_text())
            ws = hub.ws()
            ws.drain()
            ws.send_json({"action": "send_command", "deviceId": "90", "command": "Play",
                          "transport": "plugin", "plugin": "kodi", "hold_secs": 0.4, "id": "plug_hold"})
            ws.send_json({"action": "send_command", "deviceId": "90", "command": "Play",
                          "live": True, "id": "live_queued"})
            acks = {}
            end = time.time() + 3
            while time.time() < end and len(acks) < 2:
                try:
                    m = ws.recv_json(timeout=0.5)
                except Exception:
                    break
                if m and m.get("id") in ("plug_hold", "live_queued"):
                    acks[m["id"]] = m
            ws.close()
            time.sleep(0.55)
            delta = log_text()[mark:]
            check(acks.get("plug_hold", {}).get("ok") is True and
                  "plugin=kodi dev=90 (Multi TV) cmd=Player.PlayPause" in delta and
                  "plugin=samsung-tv" not in delta,
                  "held send_command with plugin targets kodi only", (acks, delta[-300:]))
            check(acks.get("live_queued", {}).get("ok") is True,
                  "live WS send_command by name succeeds while hold job runs", acks.get("live_queued"))

            # Suggestion: case-pair device-save without ids keeps stored ids
            st, _ = hub.http_post("/api/device-save", {
                "id": "92", "name": "CasePair", "type": "Combined", "transports": ["ir"],
                "commands": [
                    {"name": "Mute", "transport": "ir", "keyCode": pronto},
                    {"name": "mute", "transport": "ir", "keyCode": ir2}
                ]
            })
            # Inject case pair directly if deduplicated by device-save: test when both exist
            d92_cmds = (dev_by_id("92") or {}).get("commands", [])
            if len(d92_cmds) == 2:
                cid_u, cid_l = d92_cmds[0]["id"], d92_cmds[1]["id"]
                st, _ = hub.http_post("/api/device-save", {
                    "id": "92",
                    "commands": [
                        {"name": "mute", "transport": "ir", "keyCode": ir2},
                        {"name": "Mute", "transport": "ir", "keyCode": pronto}
                    ]
                })
                d92_after = {c["name"]: c["id"] for c in (dev_by_id("92") or {}).get("commands", [])}
                check(st == 200 and d92_after.get("Mute") == cid_u and d92_after.get("mute") == cid_l,
                      "case-pair device-save without ids keeps exact-case ids", (cid_u, cid_l, d92_after))

            # Finding 7: plugin removed from plugins -> 409 instead of passing whole device
            st, r = hub.http_post("/api/device-save", {
                "id": "90", "plugins": {"samsung-tv": {"host": "10.0.0.99"}}})
            st, r = hub.http_post("/api/ir-send", {"deviceId": "90", "commandId": id_kodi}, timeout=5)
            check(st == 409, "removed plugin command refused with 409", (st, r))
        step_plugin_checks(check, cfg, tmp)
    finally:
        web.shutdown()
        shutil.rmtree(cfg, ignore_errors=True)

    if failures:
        print("FAILED: %d check(s): %s" % (len(failures), ", ".join(failures)))
        if os.path.exists(log):
            print(open(log, errors="replace").read()[-3000:])
        sys.exit(1)
    shutil.rmtree(tmp, ignore_errors=True)
    print("all combined device checks passed")


if __name__ == "__main__":
    main()
