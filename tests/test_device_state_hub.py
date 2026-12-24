#!/usr/bin/env python3
"""
Device state (docs/API.md section 13, capability device_state) in hub_daemon_test: the wiring
around the rules that tests/test_device_state.c checks on a fake clock.

  - the capability in GET /api/status and the snapshot, the snapshot's device_state list
  - probe (13.3) against local listeners on 127.0.0.1 (ports in HARMONY_TEST_NET_LOOPBACK_PORTS):
    TCP open -> on; HTTP 2xx -> on; HTTP 500, a server that never answers and a closed port ->
    off after two rounds; a host name that resolves to the Hub (2130706433 = 127.0.0.1 on a port
    not listed) -> unknown, not available
  - bt_link (13.2) from hub_btstack's status file (/tmp/hub_btstack_status.json, with link_end
    and link_ms): up -> on; closed by the host -> still on, off after the hold; closed by the
    Hub -> unknown; no file -> unknown; a file that is there but cannot be read -> no change;
    the file's link fields stay out of GET /api/bt-status
  - GET /api/device-state (13.5): only devices with a source, ?device=, every role (a "user"
    token from 127.0.0.2); entries whole, display fields only for ha
  - the device_state event: whole entries, at most one per device per second while the link
    flaps; the removed form for a deleted device and one set back to assumed
  - POST /api/device-save: 400 naming stateSource / stateProbe; a good probe is listed at once
  - the loader: a stored source the device cannot have runs as assumed, logged
  - MQTT <base>/device_state retained (type device_state_list) at connect and after changes, at
    most about once a second; published again once the Hub clock is set (since null before)

The probe round is shortened to 1 s (HARMONY_TEST_PROBE_INTERVAL_MS) and the Bluetooth hold to
1.5 s (HARMONY_TEST_BT_HOLD_MS); both are 10 s on the Hub. Everything is local: no LAN, no device.
"""

import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

PORT = 9420
PORT_AUTH = 9421
PORT_MQTT = 9422
PORT_LIMIT = 9423
PORT_CLOCK = 9424
BASE = "harmony/hub"
BT_STATUS_FILE = "/tmp/hub_btstack_status.json"
SHIELD = "00:1A:2B:3C:4D:5E"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


class Listener:
    """A local TCP server on 127.0.0.1: mode "tcp" accepts and closes, "http200"/"http500" answer
    with that status, "hang" accepts and never answers."""

    def __init__(self, mode):
        self.mode = mode
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(16)
        self.port = self.sock.getsockname()[1]
        self.held = []
        self.requests = []
        self.accepts = []    # time of each accepted connection
        self.received = []   # bytes a "tcp" connection sent before it closed
        self.stop = False
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        self.sock.settimeout(0.2)
        while not self.stop:
            try:
                c, _ = self.sock.accept()
            except OSError:
                continue
            self.accepts.append(time.time())
            if self.mode == "hang":
                self.held.append(c)
                continue
            if self.mode == "tcp":
                c.settimeout(0.5)
                data = b""
                try:
                    while True:
                        chunk = c.recv(1024)
                        if not chunk:
                            break
                        data += chunk
                except OSError:
                    pass
                self.received.append(data)
                c.close()
                continue
            if self.mode.startswith("http"):
                c.settimeout(1.0)
                data = b""
                try:
                    while b"\r\n\r\n" not in data:
                        chunk = c.recv(1024)
                        if not chunk:
                            break
                        data += chunk
                except OSError:
                    pass
                self.requests.append(data)
                code = self.mode[4:]
                try:
                    c.sendall(("HTTP/1.1 %s X\r\nContent-Length: 0\r\nConnection: close\r\n\r\n" % code).encode())
                except OSError:
                    pass
            c.close()

    def close(self):
        self.stop = True
        self.sock.close()
        for c in self.held:
            c.close()


def closed_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def has_default_route():
    """True when this network namespace has a default route (/proc/net/route, destination 0)"""
    try:
        with open("/proc/net/route") as f:
            return any(line.split()[1] == "00000000" for line in f.readlines()[1:] if len(line.split()) > 1)
    except OSError:
        return True


NO_ROUTE = not has_default_route()


def proc_cpu_s(pid):
    """user + system CPU seconds of a process, from /proc/<pid>/stat"""
    with open("/proc/%d/stat" % pid) as f:
        fields = f.read().rsplit(")", 1)[1].split()
    return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")


def write_bt(hosts, pid=None):
    data = {"backend": "btstack", "pid": os.getpid() if pid is None else pid, "state": "standby", "hosts": hosts}
    tmp = BT_STATUS_FILE + ".tmp"
    with open(tmp, "w") as f:
        json.dump(data, f)
    os.rename(tmp, BT_STATUS_FILE)


def bt_host(connected, end=None, link_ms=None):
    return {"addr": SHIELD, "name": "Shield", "connected": connected, "paired": True, "cid": 2 if connected else 0,
            "profile": "keyboard", "pages": ["keyboard"], "paired_pages": ["keyboard"],
            "link_end": end, "link_ms": int(time.monotonic() * 1000) if link_ms is None else link_ms}


def entries(hub, query=""):
    st, r = hub.http_get("/api/device-state" + query)
    return st, ({e["device"]: e for e in r.get("devices", [])} if isinstance(r, dict) else {})


def wait_state(hub, dev, pred, timeout):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        _, es = entries(hub)
        last = es.get(dev)
        if last is not None and pred(last):
            return last
        time.sleep(0.1)
    return last


def devices_config(ports):
    probe = lambda host, port: {"host": host, "port": port}  # noqa: E731
    return {"devices": [
        {"id": "1", "name": "TCP up", "type": "IR", "stateSource": "probe", "stateProbe": probe("127.0.0.1", ports["tcp"])},
        {"id": "2", "name": "HTTP ok", "type": "IR", "stateSource": "probe",
         "stateProbe": {"url": "http://127.0.0.1:%d/status?x=1" % ports["ok"]}},
        {"id": "3", "name": "HTTP 500", "type": "IR", "stateSource": "probe",
         "stateProbe": {"url": "http://127.0.0.1:%d/" % ports["bad"]}},
        {"id": "4", "name": "Hangs", "type": "IR", "stateSource": "probe",
         "stateProbe": {"url": "http://127.0.0.1:%d/" % ports["hang"]}},
        {"id": "13", "name": "Hangs too", "type": "IR", "stateSource": "probe",
         "stateProbe": {"host": "127.0.0.1", "port": ports["hang2"]}},
        {"id": "5", "name": "Closed port", "type": "TCP", "netHost": "127.0.0.1", "netPort": ports["closed"],
         "stateSource": "probe"},
        {"id": "6", "name": "Points at the Hub", "type": "IR", "stateSource": "probe",
         "stateProbe": {"host": "2130706433", "port": 5}},
        {"id": "7", "name": "Shield", "type": "BT", "bdaddr": SHIELD, "stateSource": "bt_link"},
        {"id": "8", "name": "No address", "type": "IR", "stateSource": "bt_link"},
        {"id": "9", "name": "HA lamp", "type": "IR", "stateSource": "ha"},
        {"id": "10", "name": "Plain IR", "type": "IR"},
    ] + ([
        # only where nothing routes it (the suite's own network namespace): connect() fails at once
        {"id": "11", "name": "No route", "type": "IR", "stateSource": "probe", "stateProbe": {"host": "192.0.2.10", "port": 80}},
    ] if NO_ROUTE else [])}


def test_main():
    print("[-] probes, bt_link, readers, events, saves")
    ls = {"tcp": Listener("tcp"), "ok": Listener("http204"), "bad": Listener("http500"), "hang": Listener("hang"),
          "hang2": Listener("hang")}
    ports = {k: v.port for k, v in ls.items()}
    ports["closed"] = closed_port()
    env = {"HARMONY_TEST_PROBE_INTERVAL_MS": "1000", "HARMONY_TEST_BT_HOLD_MS": "1500",
           "HARMONY_TEST_NET_LOOPBACK_PORTS": ",".join(str(p) for p in ports.values())}
    write_bt([bt_host(False, None, 0)])
    log = tempfile.NamedTemporaryFile(prefix="ds_hub_", suffix=".log", delete=False).name
    try:
        with HubHarness(port=PORT, env=env, log_path=log,
                        extra_config_files={"devices.json": devices_config(ports)}) as hub:
            st, s = hub.http_get("/api/status")
            check("device_state" in (s or {}).get("capabilities", []), "capability device_state in GET /api/status", str(s)[:200])
            ws = hub.ws()
            snap = ws.recv_json(timeout=5) or {}
            check("device_state" in snap.get("hub", {}).get("capabilities", []) and isinstance(snap.get("device_state"), list),
                  "snapshot: capability and a device_state list", str(snap.get("device_state"))[:200])

            st, es = entries(hub)
            check(st == 200 and sorted(es) == sorted(["1", "2", "3", "4", "5", "6", "7", "9", "13"] + (["11"] if NO_ROUTE else [])),
                  "only devices with a usable source are listed (8: bt_link without bdaddr, 10: assumed)", str(sorted(es)))
            e9 = es.get("9", {})
            check(all(k in e9 and e9[k] is None for k in ("volume", "muted", "playing", "app", "level", "color_temp", "hue", "title", "artist", "album", "elapsed", "elapsedAt", "duration", "volumeText", "soundMode", "signal", "input")) and
                  e9.get("power") == "unknown" and e9.get("available") is False and e9.get("source") == "ha",
                  "ha entry: unknown until a report comes, the sixteen display fields as null", str(e9))
            check("volume" not in es.get("1", {}) and set(es.get("1", {})) == {"device", "source", "available", "power", "input", "since", "age"},
                  "probe entry: the fields of 13.5, no display fields", str(es.get("1")))
            st, one = entries(hub, "?device=7")
            check(st == 200 and list(one) == ["7"], "?device= returns that entry only", str(one))
            st, none = entries(hub, "?device=10")
            check(st == 200 and none == {}, "?device= of a device without a source: an empty list", str(none))

            on1 = wait_state(hub, "1", lambda e: e["power"] == "on", 6)
            check(on1 and on1["available"] and on1["age"] is not None, "TCP probe of an open port: on", str(on1))
            on2 = wait_state(hub, "2", lambda e: e["power"] == "on", 6)
            check(on2 is not None and on2["power"] == "on", "HTTP probe answered 204: on", str(on2))
            req = ls["ok"].requests[0].decode("latin-1") if ls["ok"].requests else ""
            check(req.startswith("GET /status?x=1 HTTP/1.1\r\n") and "\r\nConnection: close\r\n" in req and
                  ("\r\nHost: 127.0.0.1:%d\r\n" % ports["ok"]) in req, "one GET with the path, Host and Connection: close", repr(req))
            off3 = wait_state(hub, "3", lambda e: e["power"] == "off", 8)
            check(off3 is not None and off3["power"] == "off" and off3["available"], "HTTP 500 twice: off", str(off3))
            off5 = wait_state(hub, "5", lambda e: e["power"] == "off", 8)
            check(off5 is not None and off5["power"] == "off", "TCP device, its own closed port: off", str(off5))
            off4 = wait_state(hub, "4", lambda e: e["power"] == "off", 12)
            check(off4 is not None and off4["power"] == "off", "a server that never answers: off after two 2 s timeouts", str(off4))
            check(len(ls["tcp"].received) >= 1 and all(d == b"" for d in ls["tcp"].received),
                  "a TCP probe sends nothing", str(ls["tcp"].received[:3]))
            a1, a2 = ls["hang"].accepts, ls["hang2"].accepts
            check(a1 and a2 and abs(a1[0] - a2[0]) < 0.5,
                  "every probe of a round starts at once (two servers that never answer: %s)" %
                  ("%.2f s apart" % abs(a1[0] - a2[0]) if a1 and a2 else "no connection"))
            # a probe that finished (the open port) must not wake poll() again while the server that
            # never answers runs to its timeout: the probe thread sleeps, it does not spin
            cpu0 = proc_cpu_s(hub.proc.pid)
            time.sleep(4.0)
            used = proc_cpu_s(hub.proc.pid) - cpu0
            check(used < 0.8, "the probe rounds sleep while a probe waits for its timeout (%.2f s CPU in 4 s)" % used)
            if NO_ROUTE:
                e11 = entries(hub)[1].get("11", {})
                check(e11.get("power") == "unknown" and e11.get("available") is False,
                      "a probe the Hub cannot start (no route) is not a failure: unknown, not off", str(e11))
            else:
                print("  SKIP the no-route probe: this network has a default route")
            e6 = entries(hub)[1].get("6", {})
            check(e6.get("power") == "unknown" and e6.get("available") is False,
                  "a host that resolves to the Hub (2130706433): not probed, unknown", str(e6))

            ls["tcp"].close()
            off1 = wait_state(hub, "1", lambda e: e["power"] == "off", 8)
            check(off1 is not None and off1["power"] == "off", "the listener went away: off after two failures", str(off1))

            print("[-] bt_link")
            write_bt([bt_host(True)])
            e7 = wait_state(hub, "7", lambda e: e["power"] == "on", 7)
            check(e7 is not None and e7["power"] == "on" and e7["available"], "link up: on", str(e7))
            st, bts = hub.http_get("/api/bt-status")
            check(st == 200 and all("link_end" not in h and "link_ms" not in h for h in bts.get("hosts", [])),
                  "GET /api/bt-status: link_end and link_ms are not passed on", str(bts)[:300])
            for route in ("/api/remote-status", "/api/remote-pair-status"):
                st, rs = hub.http_get(route)
                check(st == 200 and rs.get("hosts") and
                      all("link_end" not in h and "link_ms" not in h for h in rs.get("hosts", [])),
                      "GET %s: link_end and link_ms are not passed on" % route, str(rs)[:300])
            write_bt([bt_host(False, "host")])
            time.sleep(0.8)
            check(entries(hub)[1]["7"]["power"] == "on", "closed by the host: still on before the hold ends")
            e7 = wait_state(hub, "7", lambda e: e["power"] == "off", 4)
            check(e7 is not None and e7["power"] == "off" and e7["available"], "and off once it stayed down", str(e7))
            write_bt([bt_host(True)])
            wait_state(hub, "7", lambda e: e["power"] == "on", 7)
            write_bt([bt_host(False, "hub")])
            e7 = wait_state(hub, "7", lambda e: e["power"] == "unknown", 7)
            check(e7 is not None and e7["power"] == "unknown" and e7["available"] is False, "closed by the Hub: unknown", str(e7))
            # hub_btstack not running: a status file whose pid is gone, or no file at all
            write_bt([bt_host(True)])
            wait_state(hub, "7", lambda e: e["power"] == "on", 7)
            gone = subprocess.Popen(["true"])
            gone.wait()
            write_bt([bt_host(True)], pid=gone.pid)
            e7 = wait_state(hub, "7", lambda e: e["power"] == "unknown", 7)
            check(e7 is not None and e7["power"] == "unknown" and e7["available"] is False,
                  "a status file of a hub_btstack that is gone: unknown", str(e7))
            write_bt([bt_host(True)])
            wait_state(hub, "7", lambda e: e["power"] == "on", 7)
            os.unlink(BT_STATUS_FILE)
            e7 = wait_state(hub, "7", lambda e: e["power"] == "unknown", 8)
            check(e7 is not None and e7["power"] == "unknown" and e7["available"] is False,
                  "no status file at all: unknown", str(e7))
            # a status file that is there but cannot be read (here a symlink to itself: ELOOP, the
            # same for root) is no missing file: nothing is fed, the device keeps its state (third
            # review). Renamed over the file, so the file is never missing in between.
            write_bt([bt_host(True)])
            wait_state(hub, "7", lambda e: e["power"] == "on", 7)
            loop_tmp = BT_STATUS_FILE + ".loop"
            os.symlink(os.path.basename(BT_STATUS_FILE), loop_tmp)
            os.rename(loop_tmp, BT_STATUS_FILE)
            powers = set()
            t_end = time.time() + 6.5  # the rename, then the 5 s recheck
            while time.time() < t_end:
                powers.add(entries(hub)[1].get("7", {}).get("power"))
                time.sleep(0.2)
            check(powers == {"on"}, "a status file that cannot be read (not missing): the device keeps its state",
                  str(sorted(str(p) for p in powers)))
            write_bt([bt_host(True)])

            print("[-] device_state events")
            ws.drain(0.5)
            seen = []
            t0 = time.time()
            n = 0
            while time.time() - t0 < 2.5:
                write_bt([bt_host(n % 2 == 0, None if n % 2 == 0 else "hub")])
                n += 1
                time.sleep(0.1)
                while True:
                    m = ws.recv_json(timeout=0.01)
                    if m is None:
                        break
                    if m.get("type") == "device_state":
                        seen.append(m)
            end = time.time() + 2.0
            while time.time() < end:
                m = ws.recv_json(timeout=0.2)
                if m and m.get("type") == "device_state":
                    seen.append(m)
            ev7 = [(m.get("ts"), d) for m in seen for d in m.get("devices", []) if d.get("device") == "7"]
            check(len(ev7) >= 2, "a flapping link sends events", str(len(ev7)))
            check(len(ev7) <= 6, "at most about one event per device per second (25 changes in 2.5 s -> %d events)" % len(ev7))
            # the Hub's send times (ts, whole seconds): two events at least a second apart never share
            # one. Not the receive times: one event delivered late on a busy machine (0.3 to 0.5 s
            # on CI) made the next one look early.
            ts7 = [t for t, _ in ev7]
            check(all(isinstance(t, (int, float)) for t in ts7) and all(b > a for a, b in zip(ts7, ts7[1:])),
                  "events of one device at least a second apart (no two in one second of the Hub's ts)", str(ts7))
            check(all(set(d) == {"device", "source", "available", "power", "input", "since", "age"} for _, d in ev7),
                  "each event entry is whole", str(ev7[:1]))

            print("[-] saves")
            st, r = hub.http_post("/api/device-save", {"deviceId": "10", "stateSource": "bt_link"})
            check(st == 400 and str(r.get("error", "")).startswith("stateSource:"), "bt_link without bdaddr: 400 naming stateSource", str(r))
            st, r = hub.http_post("/api/device-save", {"deviceId": "10", "stateSource": "probe",
                                                        "stateProbe": {"url": "https://127.0.0.1/"}})
            check(st == 400 and str(r.get("error", "")).startswith("stateProbe:"), "an https url: 400 naming stateProbe", str(r))
            st, r = hub.http_post("/api/device-save", {"deviceId": "10", "stateSource": "probe"})
            check(st == 400 and "stateProbe" in str(r.get("error", "")), "probe without a target: 400", str(r))
            st, r = hub.http_post("/api/device-save", {"deviceId": "10", "stateSource": "probe",
                                                        "stateProbe": {"host": "localhost", "port": 80}})
            check(st == 400 and str(r.get("error", "")).startswith("stateProbe:"), "the Hub itself as probe host: 400", str(r))
            st, r = hub.http_post("/api/device-save", {"deviceId": "10", "stateSource": "probe",
                                                        "stateProbe": {"host": "127.0.0.1", "port": ports["ok"]}})
            check(st == 200, "a probe with a usable target is saved", str(r))
            e10 = wait_state(hub, "10", lambda e: True, 3)
            check(e10 is not None and e10["source"] == "probe", "and listed right after the save", str(e10))
            st, inv = hub.http_get("/api/inventory")
            d10 = [d for d in inv.get("devices", []) if d.get("id") == "10"]
            check(d10 and d10[0].get("stateSource") == "probe" and d10[0].get("stateProbe") == {"host": "127.0.0.1", "port": ports["ok"]},
                  "stateSource and stateProbe are stored", str(d10))
            st, r = hub.http_post("/api/device-save", {"deviceId": "10", "name": "Renamed"})
            check(st == 200, "a save of other fields keeps them", str(r))
            st, inv = hub.http_get("/api/inventory")
            d10 = [d for d in inv.get("devices", []) if d.get("id") == "10"]
            check(d10 and d10[0].get("stateSource") == "probe", "still stored after it", str(d10))
            # 13.1: a save that leaves the device with a source it cannot have is refused, also one that
            # does not name stateSource; a stateProbe that cannot be used is refused whatever the source
            st, r = hub.http_post("/api/device-save", {"deviceId": "7", "bdaddr": ""})
            check(st == 400 and str(r.get("error", "")).startswith("stateSource:"),
                  "removing the bdaddr of a bt_link device: 400 naming stateSource", str(r))
            # a device whose settings stopped being usable outside a save (8: bt_link without a
            # bdaddr, as after a bt-forget-host) can be saved without naming them; naming them is checked
            st, r = hub.http_post("/api/device-save", {"deviceId": "8", "name": "No address renamed"})
            check(st == 200, "a save of other fields on a device whose source is unusable: 200", str(r))
            st, inv = hub.http_get("/api/inventory")
            d8 = [d for d in inv.get("devices", []) if d.get("id") == "8"]
            check(d8 and d8[0].get("name") == "No address renamed" and d8[0].get("stateSource") == "bt_link",
                  "saved, the stored stateSource kept", str(d8))
            st, r = hub.http_post("/api/device-save", {"deviceId": "8", "stateSource": "bt_link"})
            check(st == 400 and str(r.get("error", "")).startswith("stateSource:"),
                  "naming the unusable source again: 400 naming stateSource", str(r))
            st, r = hub.http_post("/api/device-save", {"deviceId": "9", "stateProbe": {"url": "https://127.0.0.1/"}})
            check(st == 400 and str(r.get("error", "")).startswith("stateProbe:"),
                  "a stateProbe that cannot be used on a ha device: 400 naming stateProbe", str(r))
            st, inv = hub.http_get("/api/inventory")
            d7 = [d for d in inv.get("devices", []) if d.get("id") == "7"]
            d9 = [d for d in inv.get("devices", []) if d.get("id") == "9"]
            check(d7 and d7[0].get("bdaddr") == SHIELD and d9 and "stateProbe" not in d9[0],
                  "both refused saves changed nothing", str(d7) + str(d9))

            ws.drain(1.2)
            st, r = hub.http_post("/api/device-save", {"deviceId": "9", "stateSource": "assumed"})
            check(st == 200, "set back to assumed", str(r))
            st, r = hub.http_post("/api/device-delete", {"deviceId": "3"})
            check(st == 200 and r.get("ok"), "a probe device deleted", str(r))
            removed = set()
            deadline = time.time() + 4
            while time.time() < deadline and removed != {"9", "3"}:
                m = ws.recv_json(timeout=0.3)
                for d in (m or {}).get("devices", []) if (m or {}).get("type") == "device_state" else []:
                    if d.get("removed") is True and set(d) == {"device", "removed"}:
                        removed.add(d["device"])
            check(removed == {"9", "3"}, "both are sent once as {device, removed: true}", str(removed))
            st, es = entries(hub)
            check("9" not in es and "3" not in es, "and are no longer listed", str(sorted(es)))

            # 13.1 / 9.2: an import is not checked as a save is; the loader rebuilds the list from it
            imported = {"devices": [
                {"id": "12", "name": "Imported probe", "type": "IR", "stateSource": "probe",
                 "stateProbe": {"host": "127.0.0.1", "port": ports["ok"]}},
                {"id": "14", "name": "Imported broken", "type": "IR", "stateSource": "bt_link"}]}
            st, r = hub.http_post("/import", {"target": "devices", "payload": imported}, timeout=10)
            check(st == 200, "devices imported", str(r))
            e12 = wait_state(hub, "12", lambda e: True, 3)
            st, es = entries(hub)
            check(e12 is not None and sorted(es) == ["12"], "the list follows the import at once", str(sorted(es)))
            ws.close()

        with open(log, "rb") as f:
            text = f.read().decode("utf-8", "replace")
        check("device 8 runs as assumed: stateSource: bt_link needs the device's bdaddr" in text,
              "the loader logs a stored source the device cannot have")
        check("probe host 2130706433 is the Hub itself" in text, "the lookup that points at the Hub is logged")
        check("device 14 runs as assumed: stateSource: bt_link needs the device's bdaddr" in text,
              "the loader logs an imported source the device cannot have")
    finally:
        for v in ls.values():
            v.close()
        try:
            os.unlink(BT_STATUS_FILE)
        except OSError:
            pass
        try:
            os.unlink(log)
        except OSError:
            pass


def test_probe_limit():
    print("[-] the 32-probe limit through POST /api/device-save")
    ports = [closed_port() for _ in range(34)]
    env = {"HARMONY_TEST_NET_LOOPBACK_PORTS": ",".join(str(p) for p in ports)}
    devs = [{"id": str(i + 1), "name": "P%d" % (i + 1), "type": "IR", "stateSource": "probe",
             "stateProbe": {"host": "127.0.0.1", "port": ports[i]}} for i in range(32)]
    devs.append({"id": "33", "name": "P33", "type": "IR"})
    with HubHarness(port=PORT_LIMIT, env=env, extra_config_files={"devices.json": {"devices": devs}}) as hub:
        st, r = hub.http_post("/api/device-save", {"deviceId": "33", "stateSource": "probe",
                                                    "stateProbe": {"host": "127.0.0.1", "port": ports[32]}})
        check(st == 400 and r.get("error") == "at most 32 devices can have a probe", "a 33rd probe: 400", str(r))
        st, r = hub.http_post("/api/device-save", {"deviceId": "32", "stateProbe": {"host": "127.0.0.1", "port": ports[33]}})
        check(st == 200, "the 32nd changes its own target: 200", str(r))
        st, es = entries(hub)
        check(len(es) == 32 and "33" not in es, "32 entries listed", str(sorted(es)))


def test_user_role():
    print("[-] GET /api/device-state for the user role")
    users = {"auth_enabled": True, "users": [
        {"username": "admin", "password": "secret123", "role": "admin"},
        {"username": "guest", "password": "guestpass", "role": "user"}]}
    cfg = {"devices": [{"id": "9", "name": "HA lamp", "type": "IR", "stateSource": "ha"}]}
    with HubHarness(port=PORT_AUTH, host="127.0.0.2", extra_config_files={"users.json": users, "devices.json": cfg}) as hub:
        st, r = hub.http_post("/api/auth/token", {"username": "guest", "password": "guestpass"})
        tok = r.get("access_token") if isinstance(r, dict) else None
        check(st == 200 and tok, "user token", str(r))
        st, r = hub.http_get("/api/device-state", headers={"Authorization": "Bearer %s" % tok})
        check(st == 200 and [d["device"] for d in r.get("devices", [])] == ["9"], "a user reads the device state", str(r))
        st, r = hub.http_get("/api/device-state")
        check(st == 401, "without a credential: 401", str(st))


def test_mqtt():
    print("[-] MQTT <base>/device_state")
    broker = MockBroker()
    lsn = Listener("tcp")
    env = {"HARMONY_MQTT_LIVE": "1", "HARMONY_TEST_PROBE_INTERVAL_MS": "1000", "HARMONY_TEST_BT_HOLD_MS": "1500",
           "HARMONY_TEST_NET_LOOPBACK_PORTS": str(lsn.port)}
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "harmony-test", "haDiscovery": False}
    addrs = ["00:1A:2B:3C:4D:%02X" % (0x70 + i) for i in range(3)]
    cfg = {"devices": [
        {"id": "1", "name": "TCP up", "type": "IR", "stateSource": "probe", "stateProbe": {"host": "127.0.0.1", "port": lsn.port}},
        {"id": "9", "name": "HA lamp", "type": "IR", "stateSource": "ha"}] +
        [{"id": str(20 + i), "name": "BT %d" % i, "type": "BT", "bdaddr": a, "stateSource": "bt_link"} for i, a in enumerate(addrs)]}

    def hosts(up):
        out = []
        for i, a in enumerate(addrs):
            h = bt_host(up[i], None if up[i] else "hub")
            h["addr"] = a
            out.append(h)
        return out

    def retained(topic):
        p = broker.retained.get(topic)
        return json.loads(p) if p else {}

    write_bt(hosts([False, False, False]))
    topic = BASE + "/device_state"
    try:
        with HubHarness(port=PORT_MQTT, env=env, extra_data_files={"mqtt.json": mqtt_cfg},
                        extra_config_files={"devices.json": cfg}) as hub:
            deadline = time.time() + 10
            while time.time() < deadline and topic not in broker.retained:
                time.sleep(0.1)
            lst = retained(topic)
            check(lst.get("type") == "device_state_list" and isinstance(lst.get("ts"), (int, float)) and
                  sorted(d["device"] for d in lst.get("devices", [])) == ["1", "20", "21", "22", "9"],
                  "retained: type device_state_list, every entry", str(lst))
            deadline = time.time() + 6
            on = False
            while time.time() < deadline and not on:
                on = any(d["device"] == "1" and d["power"] == "on" for d in retained(topic).get("devices", []))
                time.sleep(0.1)
            check(on, "rebuilt after the probe came on (the whole list)")

            # nothing changes now: a reconnect alone must publish the list again
            time.sleep(1.5)
            broker.retained.pop(topic, None)
            st, r = hub.http_post("/api/mqtt-save", {"baseTopic": BASE, "haDiscovery": False})
            check(st == 200, "MQTT settings saved (the client reconnects)", str(r))
            deadline = time.time() + 10
            while time.time() < deadline and topic not in broker.retained:
                time.sleep(0.1)
            check(len(retained(topic).get("devices", [])) == 5, "published again at a reconnect with no change",
                  str(retained(topic)))

            time.sleep(1.2)
            mark = len(broker.log)
            cmd = MockClient("127.0.0.1", broker.port, "commander")
            cmd.publish(BASE + "/sync", "PRESS", qos=1)
            deadline = time.time() + 4
            got = False
            while time.time() < deadline and not got:
                got = any(t == topic for (t, p, rt, q) in list(broker.log)[mark:])
                time.sleep(0.1)
            check(got, "republished on sync")
            cmd.close()

            # three links that change at different moments: each device has its own event a second,
            # the retained list still goes out at most about once a second
            time.sleep(1.5)
            n0 = len([1 for (t, p, rt, q) in list(broker.log) if t == topic])
            up = [False, False, False]
            t0 = time.time()
            k = 0
            while time.time() - t0 < 4.0:
                up[k % 3] = not up[k % 3]
                write_bt(hosts(up))
                k += 1
                time.sleep(0.12)
            time.sleep(1.2)
            n = len([1 for (t, p, rt, q) in list(broker.log) if t == topic]) - n0
            check(2 <= n <= 6, "%d staggered changes in 4 s: %d publishes (at most about one a second)" % (k, n))

            st, r = hub.http_post("/api/device-save", {"deviceId": "9", "stateSource": "assumed"})
            deadline = time.time() + 4
            gone = False
            while time.time() < deadline and not gone:
                gone = "9" not in [d["device"] for d in retained(topic).get("devices", [])] and topic in broker.retained
                time.sleep(0.1)
            check(st == 200 and gone, "a device that left the list is not in the retained list")
    finally:
        lsn.close()
        broker.close()
        try:
            os.unlink(BT_STATUS_FILE)
        except OSError:
            pass


def test_mqtt_clock():
    """The retained list published before SNTP has since null in every entry; once the clock is set
    it goes out again with the times, though no entry changed (third review). The test build takes
    the clock as unset while HARMONY_TEST_CLOCK_UNSET_FILE exists (as test_boot_time.py does)."""
    print("[-] MQTT <base>/device_state once the Hub clock is set")
    broker = MockBroker()
    marker = tempfile.NamedTemporaryFile(prefix="ds_clock_unset_", delete=False)
    marker.close()
    env = {"HARMONY_MQTT_LIVE": "1", "HARMONY_TEST_CLOCK_UNSET_FILE": marker.name}
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE,
                "clientId": "harmony-test", "haDiscovery": False}
    cfg = {"devices": [{"id": "9", "name": "HA lamp", "type": "IR", "stateSource": "ha"}]}
    topic = BASE + "/device_state"

    def lists(start):
        out = []
        for _, p in broker.messages(topic)[start:]:
            try:
                out.append(json.loads(p.decode("utf-8")))
            except ValueError:
                pass
        return out

    try:
        with HubHarness(port=PORT_CLOCK, env=env, extra_data_files={"mqtt.json": mqtt_cfg},
                        extra_config_files={"devices.json": cfg}):
            deadline = time.time() + 10
            while time.time() < deadline and topic not in broker.retained:
                time.sleep(0.1)
            time.sleep(1.5)  # the list after the start's event went out too; nothing changes from here
            first = json.loads(broker.retained[topic]) if topic in broker.retained else {}
            devs = first.get("devices", [])
            check(len(devs) == 1 and devs[0].get("since", 0) is None,
                  "retained list before the clock is set: since null", str(first))
            start = len(broker.messages(topic))
            os.remove(marker.name)  # SNTP has set the clock
            got = None
            deadline = time.time() + 12
            while time.time() < deadline and got is None:
                for lst in lists(start):
                    d = lst.get("devices", [])
                    if len(d) == 1 and isinstance(d[0].get("since"), (int, float)):
                        got = lst
                time.sleep(0.2)
            check(got is not None, "published again with since once the clock is set, though no entry changed",
                  str(lists(start))[:300])
            if got:
                since = got["devices"][0]["since"]
                check(abs(since - time.time()) < 60, "and since is a Hub clock time (%s)" % since)
    finally:
        broker.close()
        try:
            os.unlink(marker.name)
        except OSError:
            pass


def main():
    test_main()
    test_probe_limit()
    test_user_role()
    test_mqtt()
    test_mqtt_clock()
    if failed:
        print("[-] test_device_state_hub: %d failed" % failed)
        sys.exit(1)
    print("[+] test_device_state_hub: probes, bt_link, readers, events, saves, MQTT")


if __name__ == "__main__":
    main()
