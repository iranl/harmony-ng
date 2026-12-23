#!/usr/bin/env python3
"""End-to-end test for bidirectional plugin datagrams (roadmap 1.4 & 1.5):
 - GET /api/status announces capabilities 'plugin_reply' and 'plugin_state'
 - hub_daemon binds HARMONY_HUB_SOCKET (<run_dir>/hub.sock)
 - Outbound command datagrams carry 'id'
 - Reply datagram (ok: true / ok: false, reason) resolves POST /api/ir-send with wait
 - Silent plugin times out with HTTP 504
 - State datagram updates GET /api/device-state for stateSource: plugin
 - Reporter 'ha' over HARMONY_HUB_SOCKET is rejected
 - "wait" is one field for plugin and Bluetooth replies: neither answer leaks into the other
"""
import json
import os
import socket
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, PLUGIN_RUN_DIR  # noqa: E402

PORT = 8955
PID = "bidir-plug"
failures = []


def check(cond, name, detail=""):
    print("  [%s] %s%s" % ("PASS" if cond else "FAIL", name, (" (" + detail + ")") if detail and not cond else ""))
    if not cond:
        failures.append(name)


class PluginResponder:
    """Plays the plugin side on <PLUGIN_RUN_DIR>/<PID>.sock -> <PLUGIN_RUN_DIR>/hub.sock."""

    def __init__(self):
        os.makedirs(PLUGIN_RUN_DIR, exist_ok=True)
        self.path = os.path.join(PLUGIN_RUN_DIR, PID + ".sock")
        self.hub_sock = os.path.join(PLUGIN_RUN_DIR, "hub.sock")
        self.seen_ids = []
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        s = None
        while not self.stop.is_set():
            if s is None or not os.path.exists(self.path):
                if s:
                    s.close()
                try:
                    os.unlink(self.path)
                except OSError:
                    pass
                s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
                s.bind(self.path)
                s.settimeout(0.05)
            try:
                data = s.recv(8192)
            except socket.timeout:
                continue
            try:
                msg = json.loads(data.decode("utf-8"))
            except ValueError:
                continue

            cmd = msg.get("command", "")
            req_id = msg.get("id", "")
            dev_id = msg.get("device_id", "")
            if req_id:
                self.seen_ids.append(req_id)

            if cmd == "OkCmd" and req_id:
                s.sendto(json.dumps({"id": req_id, "ok": True}).encode("utf-8"), self.hub_sock)
            elif cmd == "FailCmd" and req_id:
                s.sendto(json.dumps({"id": req_id, "ok": False, "reason": "tv unreachable"}).encode("utf-8"),
                         self.hub_sock)
            elif cmd == "SendState":
                # Reporter 'ha' must be rejected on the plugin socket
                s.sendto(json.dumps({
                    "reporter": "ha", "session": 1000, "seq": 1,
                    "states": [{"device": dev_id, "available": True, "power": "off"}]
                }).encode("utf-8"), self.hub_sock)
                # Valid plugin state report
                s.sendto(json.dumps({
                    "reporter": PID, "session": 1000, "seq": 1,
                    "states": [{
                        "device": dev_id, "available": True, "power": "on",
                        "input": "HDMI 2", "volume": 0.45, "muted": False,
                        "playing": "playing", "app": "YouTube",
                        "title": "Demo", "artist": "Channel", "album": "Mix",
                        "elapsed": 18, "duration": 240
                    }]
                }).encode("utf-8"), self.hub_sock)
                if req_id:
                    s.sendto(json.dumps({"id": req_id, "ok": True}).encode("utf-8"), self.hub_sock)
            # SilentCmd intentionally sends no reply
        if s:
            s.close()
        try:
            os.unlink(self.path)
        except OSError:
            pass

    def wait_ids(self, count, timeout=5.0):
        """Waits until <count> request ids arrived: a reply without wait (live) returns before
        the datagram reaches this thread."""
        end = time.time() + timeout
        while len(self.seen_ids) < count and time.time() < end:
            time.sleep(0.02)
        return list(self.seen_ids)

    def close(self):
        self.stop.set()
        self.thread.join()


def install_plugin(hub):
    d = os.path.join(hub.data_dir, "plugins", PID)
    os.makedirs(os.path.join(d, "bin"), exist_ok=True)
    with open(os.path.join(d, "manifest.json"), "w") as f:
        json.dump({
            "id": PID,
            "version": "1.0.0",
            "entrypoint": "bin/drv",
            "device_definition": {
                "device_type": "tv",
                "display_name": "Bidir Test TV",
                "config_fields": [{"key": "host", "label": "Host", "type": "string"}],
                "default_commands": [
                    {"name": "OkCmd", "keyCode": "PLUGIN:%s:OkCmd" % PID},
                    {"name": "FailCmd", "keyCode": "PLUGIN:%s:FailCmd" % PID},
                    {"name": "SilentCmd", "keyCode": "PLUGIN:%s:SilentCmd" % PID},
                    {"name": "SendState", "keyCode": "PLUGIN:%s:SendState" % PID},
                ],
            },
        }, f)
    drv = os.path.join(d, "bin", "drv")
    with open(drv, "w") as f:
        f.write("#!/bin/sh\nexec sleep 300\n")
    os.chmod(drv, 0o755)


def main():
    print("[-] Bidirectional plugin datagrams (1.4 reply + 1.5 state)...")
    log = os.path.join(os.environ.get("TMPDIR", "/tmp"), "test_plugin_datagrams_%d.log" % os.getpid())
    with HubHarness(port=PORT, log_path=log, dry_run=False) as hub:
        install_plugin(hub)
        sock = PluginResponder()
        try:
            st, status = hub.http_get("/api/status")
            caps = status.get("capabilities", []) if isinstance(status, dict) else []
            check(st == 200 and "plugin_reply" in caps and "plugin_state" in caps,
                  "GET /api/status announces plugin_reply and plugin_state", str(caps))
            check(os.path.exists(sock.hub_sock), "hub.sock bound in PLUGIN_RUN_DIR", sock.hub_sock)

            # Create plugin device with stateSource: plugin
            st, res = hub.http_post("/ir/new-device", {
                "name": "Bidir TV",
                "type": "plugin:" + PID,
                "plugin": PID,
                "stateSource": "plugin",
                "config": json.dumps({"host": "192.168.1.90"}),
                "commands": json.dumps([
                    {"name": "OkCmd", "keyCode": "PLUGIN:%s:OkCmd" % PID},
                    {"name": "FailCmd", "keyCode": "PLUGIN:%s:FailCmd" % PID},
                    {"name": "SilentCmd", "keyCode": "PLUGIN:%s:SilentCmd" % PID},
                    {"name": "SendState", "keyCode": "PLUGIN:%s:SendState" % PID},
                ]),
            })
            dev_id = str(res.get("deviceId") or res.get("id")) if isinstance(res, dict) else ""
            check(st == 200 and dev_id, "plugin device with stateSource=plugin saved", str((st, res)))

            # 1.4 Reply ok: true
            st, res = hub.http_post("/api/ir-send", {"deviceId": dev_id, "command": "OkCmd", "wait": True})
            check(st == 200 and res.get("ok") is True and res.get("reply", {}).get("ok") is True,
                  "OkCmd wait=true returns 200 with reply.ok=true", str((st, res)))

            # 1.4 Reply ok: false with reason -> 503 (matches #466)
            st, res = hub.http_post("/api/ir-send", {"deviceId": dev_id, "command": "FailCmd", "wait": True})
            check(st == 503 and res.get("ok") is False and res.get("error") == "tv unreachable" and
                  res.get("reply", {}).get("reason") == "tv unreachable",
                  "FailCmd wait=true returns 503 with refusal reason", str((st, res)))

            # 1.4 Timeout on silent command -> 202 pending (matches #466)
            st, res = hub.http_post("/api/ir-send", {"deviceId": dev_id, "command": "SilentCmd", "wait": 250})
            check(st == 202 and res.get("ok") is True and res.get("reply", {}).get("pending") is True,
                  "SilentCmd wait=250 returns 202 pending", str((st, res)))

            # 1.4 live=true ignores wait
            st, res = hub.http_post("/api/ir-send", {"deviceId": dev_id, "command": "SilentCmd", "wait": True, "live": True})
            check(st == 200 and res.get("ok") is True and "reply" not in res,
                  "live=true ignores wait and returns 200 without reply", str((st, res)))

            ids = sock.wait_ids(4)
            check(len(ids) == 4 and len(set(ids)) == 4, "command datagrams carry unique request ids", str(ids))

            # A "PS3:<code>" command of a plugin with a process is the plugin's, not a Bluetooth key
            st, res = hub.http_post("/ir/new-device", {
                "name": "Bidir PS3", "type": "plugin:" + PID, "plugin": PID,
                "config": json.dumps({"host": "192.168.1.91"}),
                "commands": json.dumps([{"name": "OkCmd", "keyCode": "PS3:54"}]),
            })
            ps3_id = str(res.get("deviceId") or res.get("id")) if isinstance(res, dict) else ""
            st, res = hub.http_post("/api/ir-send", {"deviceId": ps3_id, "command": "OkCmd", "wait": True})
            check(st == 200 and res.get("reply", {}).get("ok") is True,
                  "a process plugin's PS3: command goes to the plugin", str((st, res)))

            # 1.5 State datagram
            st, res = hub.http_post("/api/ir-send", {"deviceId": dev_id, "command": "SendState", "wait": True})
            check(st == 200 and res.get("ok") is True, "SendState acknowledged", str((st, res)))

            st, ds = hub.http_get("/api/device-state?device=" + dev_id)
            devs = ds.get("devices", []) if isinstance(ds, dict) else []
            entry = devs[0] if devs else {}
            check(st == 200 and len(devs) == 1 and entry.get("source") == "plugin" and
                  entry.get("available") is True and entry.get("power") == "on" and
                  entry.get("input") == "HDMI 2" and entry.get("app") == "YouTube" and
                  entry.get("volume") == 0.45 and entry.get("title") == "Demo" and
                  entry.get("artist") == "Channel" and entry.get("album") == "Mix" and
                  entry.get("elapsed") == 18 and isinstance(entry.get("elapsedAt"), int) and
                  entry.get("duration") == 240,
                  "GET /api/device-state reflects plugin state report", str(ds))

            # "wait" is one field for plugin and Bluetooth replies (API.md 5.1, 6.9): a plugin
            # wait leaves nothing behind for a Bluetooth wait after it, and the other way round
            pipe = os.path.join(hub.mock_dir, "bthid_input")
            if os.path.exists(pipe):
                os.unlink(pipe)
            os.mkfifo(pipe, 0o600)
            pipe_fd = os.open(pipe, os.O_RDONLY | os.O_NONBLOCK)  # plays an older hub_btstack: no HELLO
            try:
                st, res = hub.http_post("/ir/new-device", {
                    "name": "Bidir BT Box", "type": "BT", "bdaddr": "00:11:22:33:44:09",
                    "commands": json.dumps([{"name": "Home", "raw": "HID:0C:0223"}]),
                })
                bt_id = str(res.get("deviceId") or res.get("id")) if isinstance(res, dict) else ""
                st, res = hub.http_post("/api/ir-send", {"deviceId": dev_id, "command": "OkCmd", "wait": True})
                check(st == 200 and res.get("reply", {}).get("ok") is True and "bt" not in res,
                      "a plugin wait: the reply object, no bt object", str((st, res)))
                t0 = time.time()
                st, res = hub.http_post("/api/ir-send", {"deviceId": bt_id, "command": "Home", "wait": True})
                dt = time.time() - t0
                check(st == 200 and res.get("bt", {}).get("result") == "untracked" and "reply" not in res and dt < 1.5,
                      "a Bluetooth wait after it: bt untracked, no reply object, no 2 s plugin wait", "%s %.2f" % ((st, res), dt))
                st, res = hub.http_post("/api/ir-send", {"deviceId": dev_id, "command": "OkCmd", "wait": True})
                check(st == 200 and res.get("reply", {}).get("ok") is True and "bt" not in res,
                      "and a plugin wait after that: the reply object again, no bt object", str((st, res)))
            finally:
                os.close(pipe_fd)
        finally:
            sock.close()

    if failures:
        print("[-] test_plugin_datagrams: %d failed (%s)" % (len(failures), ", ".join(failures)))
        sys.exit(1)
    print("[+] test_plugin_datagrams: all passed")


if __name__ == "__main__":
    main()
