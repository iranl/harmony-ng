"""Android Lab fixture. Bind loopback only. No Hub discovery or forwarding."""
from pathlib import Path
from http.server import ThreadingHTTPServer
import base64
import copy
import hashlib
import importlib.util
import json
import socket
import threading
import time

APP = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("apple_fixture", APP / "macos-companion/Tests/fixture.py")
model = importlib.util.module_from_spec(spec)
spec.loader.exec_module(model)
snapshot = json.loads((APP / "input-editor/fixture.json").read_text())
model.lifecycle = True
model.auth.update(required=True)
model.status.update(auth_enabled=True, role="admin", version="4.0.2", ram_mb=64)
model.routes["auth/me"].update(role="admin", username="alex",
    lifecycle=dict(version=1, session_ttl_seconds=86400, session_sliding=False, pat_expires=False))
model.bt.update(snapshot["remote"])
model.routes["update-status"] = dict(current_version="4.0.2", remote_version="4.0.2",
    update_available=False, ota_installable=True, state="idle", channel="stable")
offers = json.loads((APP / "plugins/plugins.json").read_text(encoding="utf-8"))
offers.append(dict(id="roku-ecp", name="Roku", version="1.0.0", kind="device",
    description="Control Roku TVs and players on your network.", unpacked_bytes=48000,
    download_url="https://example.invalid/roku", sha256="a"*64))


def installed(key):
    """Model the Hub's response. Never download or execute a plugin."""
    if key == "ps3-bd-remote":
        manifest = json.loads((APP.parent / "plugins/ps3-bd-remote/manifest.json").read_text(encoding="utf-8"))
        return dict(id=key, name="PS3 Blu-ray remote", version=manifest["version"],
                    enabled=True, running=True, manifest=manifest)
    offer = next(row for row in offers if row["id"] == key)
    entry = dict(id=key, name=offer["name"], version=offer["version"], enabled=True,
                 running=True, size_bytes=offer["unpacked_bytes"], rss_kb=768)
    manifest = dict(kind="device", fork_source=True)
    if key == "apple-tv":
        manifest.update(json.loads((APP / "desktop/assets/apple-tv-preview.json").read_text(encoding="utf-8")))
    if key == "roku-ecp":
        manifest.update(device_definition=dict(display_name="Roku", config_fields=[
            dict(key="host", label="Roku address")], default_commands=[dict(name="Play", raw="Play")]))
    entry.update(manifest=manifest, device_definition=manifest.get("device_definition"))
    return entry


plugins = [installed("ps3-bd-remote"), installed("harmony-matter")]
model.routes["plugins"] = dict(plugins=plugins, platform="v4", ipv6_available=True,
    storage=dict(total_bytes=8388608, free_bytes=5120000), bundled=["ps3-bd-remote"],
    mem_total_kb=65536, mem_available_kb=18432)
model.routes["plugins/marketplace"] = dict(marketplace=[offers[-1]])
model.routes["devices"] = model.routes["inventory"]
model.routes["system-info"] = dict(mem_total_kb=65536, mem_available_kb=18432)
model.routes["remote-mapping"] = snapshot["map"]
for slot in model.routes["rf/status"]["slots"]:
    model.routes["rf-mapping?slot=" + str(slot["slot"])] = {"activities": {"-1": {}}}
    slot["rf_address"] = "0102030" + str(slot["slot"])
model.devices.extend(snapshot["devices"])
base_inventory = copy.deepcopy(model.devices)
events = []
lock = threading.Lock()
epoch = 0
connections = 0
lost_save = False
auth_events = dict(passwords=0, logouts=0, revocations=0, status_checks=0, save_attempts=0)
test_token = "pat_" + "a"*32


def read_frame(stream):
    header = stream.read(2)
    if not header or len(header) < 2 or header[0] & 15 == 8:
        return None
    size = header[1] & 127
    if size == 126:
        size = int.from_bytes(stream.read(2), "big")
    if size > 4096 or not header[1] & 128:
        raise ValueError("invalid client frame")
    mask = stream.read(4)
    data = bytes(b ^ mask[i % 4] for i, b in enumerate(stream.read(size)))
    if header[0] & 15 == 1:
        return json.loads(data)
    return {}


class AndroidHub(model.Hub):
    def authorized(self):
        bearer = self.headers.get("Authorization")
        if bearer == "Bearer " + test_token and model.mode["name"] == "issue":
            self.headers.replace_header("Authorization", "Bearer " + model.auth["token"])
        return self.headers.get("Authorization") == "Bearer " + model.auth["token"]

    def do_GET(self):
        global epoch, lost_save
        if self.path == "/api/test/observed":
            with lock:
                return self.reply(dict(commands=list(events), connections=connections, issued=model.issued,
                    security=auth_events.copy(), rejected=model.stats["rejected"]))
        if self.path == "/api/test/drop":
            epoch += 1
            return self.reply({"ok": True})
        if self.path == "/api/test/lost":
            lost_save = True
            return self.reply({"ok": True})
        if self.path == "/api/test/clear":
            with lock:
                events.clear()
                auth_events.update({key: 0 for key in auth_events})
            return self.reply({"ok": True})
        if self.path in {"/api/test/baseline", "/api/test/apple-ir"}:
            model.devices[:] = copy.deepcopy(base_inventory)
            if self.path.endswith("apple-ir"):
                model.devices.append(dict(id="ir-box", name="Apple TV Bedroom", type="IR",
                    manufacturer="Apple", model="Apple TV", controlPort=7,
                    commands=[dict(name="OK", id="ok-original", raw="0000 006D 0001 0000 0010 0020"),
                              dict(name="Learned", id="learned", raw="0000 006D 0001 0000 0010 0030")]))
            return self.reply({"ok": True})
        if self.path.startswith("/api/test/plugins-"):
            state = self.path.removeprefix("/api/test/plugins-")
            if state not in {"empty", "ready", "full", "crowded"}:
                return self.reply({}, 404)
            plugins[:] = [installed("ps3-bd-remote")]
            if state in {"ready", "full"}:
                plugins.append(installed("harmony-matter"))
            if state == "full":
                plugins.append(installed("apple-tv"))
            model.routes["plugins"]["storage"]["free_bytes"] = 120000 if state == "crowded" else 5120000
            return self.reply({"ok": True})
        if self.path == "/api/test/operator":
            model.status.update(role="user")
            return self.reply({"ok": True})
        if self.path == "/api/test/admin":
            model.status.update(role="admin")
            return self.reply({"ok": True})
        if self.path == "/api/test/changed":
            model.status.update(hub_id="92345678901234-123456")
            return self.reply({"ok": True})
        if self.path == "/api/test/original":
            model.status.update(hub_id="12345678901234-123456")
            return self.reply({"ok": True})
        if self.path == "/api/test/stale":
            model.activities[0]["name"] += "!"
            return self.reply({"ok": True})
        if self.path == "/api/status":
            with lock:
                auth_events["status_checks"] += 1
        if self.authorized() and self.path == "/ws" and model.mode["name"] not in ("offline", "socket-expired"):
            return self.socket()
        return super().do_GET()

    def socket(self):
        global connections
        secret = self.headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
        accept = base64.b64encode(hashlib.sha1(secret.encode()).digest()).decode()
        self.wfile.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
            "Connection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n").encode())
        current = epoch
        with lock:
            connections += 1
            number = connections
        self.close_connection = True
        active = threading.Event()
        active.set()
        def feedback():
            try:
                pressed = False
                while active.is_set() and current == epoch:
                    pressed = not pressed
                    model.send_frame(self.wfile, dict(type="button",slot=1,button="Ha1",
                        action="press" if pressed else "release", source="remote_rf"))
                    time.sleep(.65)
                if active.is_set():
                    self.connection.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        threading.Thread(target=feedback, daemon=True).start()
        try:
            while active.is_set():
                data = read_frame(self.rfile)
                if data is None:
                    break
                if data.get("action") == "send_command":
                    with lock:
                        events.append(dict(transport="ws", connection=number,
                            command=data.get("command"), action=data.get("cmdAction", "tap")))
        except (OSError, ValueError, IndexError):
            pass
        finally:
            active.clear()

    def do_DELETE(self):
        if self.path == "/api/auth/tokens?id=tok_1234abcd" and self.headers.get("Authorization") == "Bearer " + test_token:
            with lock:
                auth_events["revocations"] += 1
        return super().do_DELETE()

    def do_POST(self):
        global lost_save
        with lock:
            if self.path == "/api/auth/token":
                auth_events["passwords"] += 1
            if self.path == "/api/auth/logout":
                auth_events["logouts"] += 1
            if self.path.startswith(("/api/remote-mapping-save", "/api/rf-mapping-save")):
                auth_events["save_attempts"] += 1
        allowed = self.authorized()
        if allowed and self.path.startswith("/api/plugins/"):
            if model.status["role"] != "admin" or self.lifecycle_denied(write=True):
                if model.status["role"] != "admin":
                    return self.reply({}, 403)
                return
            row = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            action = self.path[13:]
            key = row.get("id")
            if action == "install":
                key = next((offer["id"] for offer in offers if row == dict(
                    url=offer["download_url"], sha256=offer["sha256"])), None)
                if row == {"bundled": "ps3-bd-remote"}:
                    key = "ps3-bd-remote"
                if not key:
                    return self.reply({}, 400)
                plugins[:] = [p for p in plugins if p["id"] != key] + [installed(key)]
            elif action == "uninstall":
                if any(d.get("plugin") == key for d in model.devices):
                    return self.reply({"error": "A device still uses this plugin."}, 409)
                plugins[:] = [p for p in plugins if p["id"] != key]
            elif action == "pair":
                if row.get("action") not in {"start", "cancel", "submit", "pin"}:
                    return self.reply({}, 400)
                if row.get("action") in {"submit", "pin"} and row.get("pin") != "1234":
                    return self.reply({}, 400)
            elif action != "action" or row.get("action") not in {"restart", "enable"}:
                return self.reply({}, 400)
            with lock:
                events.append(dict(transport="http", command="plugins/" + action,
                                   plugin=key, action=row.get("action")))
            if action == "pair":
                return self.reply(dict(ok=True, stage="pin" if row["action"] == "start" else "done"))
            return self.reply({"ok": True})
        if allowed and self.path == "/api/device-delete":
            row = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            if row.get("deviceId") in ("1", "2", "3", "4"):
                return self.reply({"error": "In use by an activity."}, 409)
            model.devices[:] = [d for d in model.devices if d["id"] != row.get("deviceId")]
            with lock:
                events.append(dict(transport="http", command="device-delete"))
            return self.reply({"ok": True})
        if allowed and self.path in ("/api/device-save", "/api/commands-batch"):
            with lock:
                events.append(dict(transport="http", command=self.path[5:]))
            if self.path == "/api/device-save":
                row = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                key = row.pop("deviceId", None)
                if key is None:
                    key = str(max((int(d["id"]) for d in model.devices if d["id"].isdecimal()), default=0) + 1)
                    device = dict(id=key)
                    model.devices.append(device)
                else:
                    device = next((d for d in model.devices if d["id"] == key), None)
                    if not device:
                        return self.reply({}, 404)
                row.pop("expectedPairHost", None)
                device.update(row)
                return self.reply({"ok": True, "deviceId": key})
        if allowed and self.path == "/api/update-check":
            return self.reply(model.routes["update-status"])
        if allowed and self.path.startswith(("/api/remote-mapping-save", "/api/rf-mapping-save")):
            if model.status["role"] != "admin":
                return self.reply({}, 403)
            value = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            if not isinstance(value, dict):
                return self.reply({}, 400)
            route = self.path[5:].replace("-save", "")
            if route not in model.routes:
                return self.reply({}, 404)
            model.routes[route] = value
            with lock:
                events.append(dict(transport="http", command=route))
            if lost_save:
                lost_save = False
                self.close_connection = True
                return
            return self.reply({"ok": True})
        if allowed and self.path == "/api/ir-send":
            with lock:
                events.append(dict(transport="http", command="ir-send"))
        if allowed and self.path == "/api/activity":
            with lock:
                events.append(dict(transport="http", command="activity"))
        return super().do_POST()


if __name__ == "__main__":
    with ThreadingHTTPServer(("127.0.0.1", 18189), AndroidHub) as server:
        print(server.server_port, flush=True)
        server.serve_forever()
