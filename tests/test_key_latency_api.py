#!/usr/bin/env python3
"""
GET and DELETE /api/latency (docs/API.md 1.13): the latency of the keys of RF remotes, from the
RF packet to the moment their command starts, kept by hub_daemon (key_latency.c).

The test plays hub_rf on the key channel (hub_key_channel.h) with datagrams that carry its times
("ts", "dts", "kts", "kd"), on a daemon with dry run off and the mock transmitter
(<mock>/i2s_tx_realtime: a frame takes as long as on a Hub, its start in <mock>/i2s_tx_log):

1. no key yet: six empty groups (fast and disambiguated, each ir, bt, ip);
2. a fast infrared press: one key in fast/ir; rf is dts - ts, total ends at the first frame's
   start on the mock bus (within a few ms), send = total - rf; its hold and release add nothing;
3. a long press (kd 1, kts the key-down 600 ms before): disambiguated/ir, counted from the
   key-down, so rf and total include the wait for the long press;
4. a tap of a screen button (action tap, sent by the player as one press): fast/ir;
5. a press of an HTTP device: fast/ip, when the request starts;
6. a press older than HUB_KEY_STALE_MS: skipped and counted in "stale", no group;
7. DELETE /api/latency: everything back to zero; then an older hub_rf (no "dts"): total only,
   rf and send null;
8. another method: 405.
"""

import json
import os
import socket
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG, _http  # noqa: E402

PORT = 9817
HTTP_PORT = 9818
TV = "1"
failed = 0
GOT = []


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


class Http(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        GOT.append(self.path)
        self.send_response(200)
        self.send_header("Content-Length", "2")
        self.end_headers()
        self.wfile.write(b"ok")

    def log_message(self, *a):
        pass


def devices():
    with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
        d = json.load(f)
    for dev in d["devices"]:
        if dev["id"] == TV:   # a press is its start sequence only
            dev.update({"interDeviceDelay": 0, "interKeyDelay": 0, "holdInterKeyDelay": 0, "pressMinRepeats": 0})
    d["devices"].append({"id": "63", "name": "Box", "type": "HTTP", "netHost": "127.0.0.1", "netPort": HTTP_PORT,
                         "netTimeoutMs": 2000, "isPowerAlwaysOn": True,
                         "commands": [{"name": "Power", "httpPath": "/power"}]})
    return d


def now_ms():
    return int(time.monotonic() * 1000)   # CLOCK_MONOTONIC, as hub_rf and hub_daemon


class Keys:
    def __init__(self, path):
        self.path = path
        self.seq = 0

    def send(self, button, action, dev=TV, cmd=None, ts=None, dts=None, kts=None, kd=False):
        self.seq += 1
        o = {"seq": self.seq, "ts": ts if ts is not None else now_ms(), "slot": 1, "button": button,
             "action": action, "deviceId": dev, "command": cmd or button}
        if dts is not None:
            o["dts"] = dts
        if kts is not None:
            o["kts"] = kts
        if kd:
            o["kd"] = 1
        s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        try:
            s.sendto(json.dumps(o).encode(), self.path)
        finally:
            s.close()


def latency(hub):
    st, body = hub.http_get("/api/latency")
    return st, (body if st == 200 and isinstance(body, dict) else {})


def group(lat, path, transport):
    for g in lat.get("groups", []):
        if g["path"] == path and g["transport"] == transport:
            return g
    return None


def counts(lat):
    return {(g["path"], g["transport"]): g["count"] for g in lat.get("groups", [])}


def wait_count(hub, path, transport, want, timeout=3.0):
    end = time.time() + timeout
    while True:
        st, lat = latency(hub)
        g = group(lat, path, transport) if st == 200 else None
        if (g and g["count"] >= want) or time.time() > end:
            return lat, g
        time.sleep(0.05)


def tx_starts_ms(hub):
    try:
        with open(os.path.join(hub.mock_dir, "i2s_tx_log")) as f:
            return [int(line.split()[0]) // 1000 for line in f if line.strip()]
    except OSError:
        return []


def main():
    srv = ThreadingHTTPServer(("127.0.0.1", HTTP_PORT), Http)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    with tempfile.TemporaryDirectory(prefix="keylat_", dir="/tmp" if os.path.isdir("/tmp") else None) as tmp:
        sock_path = os.path.join(tmp, "keys.sock")
        log_path = os.path.join(tmp, "daemon.log")
        env = {"HARMONY_TEST_NET_LOOPBACK_PORTS": str(HTTP_PORT)}
        with HubHarness(port=PORT, log_path=log_path, env=env, args=["--key-socket", sock_path],
                        extra_config_files={"devices.json": devices()}) as hub:
            with open(os.path.join(hub.mock_dir, "i2s_tx_realtime"), "w") as f:
                f.write("1")
            st, _ = hub.http_post("/api/settings", {"dry_run": False})
            check(st == 200 and os.path.exists(sock_path), "daemon up: real sends through the mock, key channel bound")
            keys = Keys(sock_path)

            # 1. empty
            st, lat = latency(hub)
            check(st == 200 and len(lat.get("groups", [])) == 6 and not any(counts(lat).values())
                  and lat.get("window") == 64 and lat.get("stale") == 0,
                  "GET /api/latency: six empty groups", lat)

            # 2. a fast infrared press: rf 15 ms, total to the first frame's start
            t = now_ms()
            keys.send("VolumeUp", "press", ts=t - 40, dts=t - 25)
            lat, g = wait_count(hub, "fast", "ir", 1)
            keys.send("VolumeUp", "hold")
            keys.send("VolumeUp", "release")
            time.sleep(0.4)
            st, lat = latency(hub)
            g = group(lat, "fast", "ir")
            check(g and g["count"] == 1, "fast press: one key in fast/ir (hold and release add none)", g)
            starts = tx_starts_ms(hub)
            if g and g["count"] == 1 and starts:
                tot = g["total"]["min"]
                check(g["rf"]["min"] == 15 and g["rf"]["p50"] == 15, "fast press: rf = dts - ts", g["rf"])
                check(abs((starts[0] - (t - 40)) - tot) <= 3, "fast press: total ends at the first frame on the bus",
                      (tot, starts[0] - (t - 40)))
                check(abs(g["send"]["min"] - (tot - 15)) <= 1, "fast press: send = total - rf", g["send"])
                r = g["recent"][0] if g["recent"] else {}
                check(r.get("button") == "VolumeUp" and r.get("channel") is not None and r.get("ageMs", -1) >= 0,
                      "fast press: listed in recent", r)
            else:
                check(False, "fast press: a frame went out", (g, starts))
            check(group(lat, "disambiguated", "ir")["count"] == 0, "fast press: nothing in disambiguated/ir")

            # 3. a long press decided 600 ms after its key-down
            t = now_ms()
            keys.send("VolumeDown", "press", ts=t - 5, dts=t - 2, kts=t - 600, kd=True)
            lat, g = wait_count(hub, "disambiguated", "ir", 1)
            keys.send("VolumeDown", "release", kd=True)
            check(g and g["count"] == 1, "long press: disambiguated/ir", g)
            if g and g["count"] == 1:
                check(g["rf"]["min"] == 598, "long press: rf counts from the key-down (kts)", g["rf"])
                check(g["total"]["min"] >= 600, "long press: total includes the long-press wait", g["total"])
            time.sleep(0.4)

            # 4. a tap (screen button): one press, played by the player
            t = now_ms()
            keys.send("PowerOn", "tap", ts=t - 10, dts=t - 8)
            lat, g = wait_count(hub, "fast", "ir", 2)
            check(g and g["count"] == 2, "tap: counted in fast/ir", g)
            time.sleep(0.4)

            # 5. an HTTP device: fast/ip when the request starts
            t = now_ms()
            keys.send("Power", "press", dev="63", ts=t - 12, dts=t - 6)
            lat, g = wait_count(hub, "fast", "ip", 1)
            keys.send("Power", "release", dev="63")
            check(g and g["count"] == 1 and g["rf"]["min"] == 6 and g["total"]["min"] >= 12,
                  "HTTP device press: fast/ip", g)
            end = time.time() + 3
            while "/power" not in GOT and time.time() < end:
                time.sleep(0.05)
            check("/power" in GOT, "HTTP device press: the request went out", GOT)

            # 6. a stale press: skipped, counted in stale only
            before = counts(latency(hub)[1])
            t = now_ms()
            keys.send("VolumeUp", "press", ts=t - 1500, dts=t - 1490)
            time.sleep(0.3)
            keys.send("VolumeUp", "release")
            time.sleep(0.3)
            st, lat = latency(hub)
            check(lat.get("stale") == 1 and counts(lat) == before, "stale press: in stale, no group",
                  (lat.get("stale"), counts(lat), before))

            # 7. the reset, then an older hub_rf without dts: total only
            st, lat = _http(hub.host, hub.port, "DELETE", "/api/latency", None, {}, 3.0)
            check(st == 200 and isinstance(lat, dict) and lat.get("stale") == 0 and not any(counts(lat).values()),
                  "DELETE /api/latency: counts start again", (st, lat))
            t = now_ms()
            keys.send("VolumeUp", "press", ts=t - 20)
            lat, g = wait_count(hub, "fast", "ir", 1)
            keys.send("VolumeUp", "release")
            check(g and g["count"] == 1 and g["rf"]["min"] is None and g["send"]["p50"] is None
                  and g["total"]["min"] >= 20, "older hub_rf (no dts): total only", g)

            # 8. method
            st, _ = hub.http_post("/api/latency", {})
            check(st == 405, "POST /api/latency: 405", st)
    srv.shutdown()
    if failed:
        print("[-] test_key_latency_api: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] test_key_latency_api passed")


if __name__ == "__main__":
    main()
