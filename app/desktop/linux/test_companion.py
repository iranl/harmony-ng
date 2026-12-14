"""Exercise the real Linux executable against an in-memory, loopback-only Hub.

Run only inside a dedicated Xvfb display. No Hub discovery or real hardware.
"""
from base64 import b64encode
from hashlib import sha1
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import queue
import subprocess
import sys
import tempfile
import threading
import time

TOKEN = "local-integration-session"
# An authenticated Hub ID is required before any configuration write.
STATUS = {"hub_id": "loopback-fixture", "hub_name": "Local fixture", "role": "admin",
          "version": "4.0.3", "mem_total_kb": 30720}
ACTIVITIES = [
    {"id": "1", "name": "Watch TV", "deviceIds": ["1", "2"], "order": 1,
     "startSequence": [{"type": "Command", "command": "PowerOn", "deviceId": "1", "hold": 500, "keep": 17}],
     "stopSequence": [], "bindings": {"custom": True}},
    {"id": "2", "name": "Movie night", "deviceIds": ["1", "2", "3"], "order": 2,
     "startSequence": [], "stopSequence": []},
]
DEVICES = [
    {"id": "1", "type": "TV", "name": "TV", "controlPort": 7, "private": 42, "commands": ["Up", "OK", "PowerOn"]},
    {"id": "2", "type": "Audio", "name": "Receiver", "commands": ["VolumeUp", "Mute"]},
    {"id": "3", "type": "Player", "name": "Streamer", "commands": [
        {"id": "bt-up", "name": "CursorUp", "transport": "bt", "plugin": "player"}, "OK"]},
]
STATE = {"activity": "2", "state": 2}
ROUTES = {
    "status": STATUS, "activities": {"activities": ACTIVITIES}, "inventory": {"devices": DEVICES},
    "activity": STATE, "rf/status": {"slots": [{"slot": 1, "active": True, "model": "companion"},
        {"slot": 3, "active": True, "has_screen": True, "model": "elite"}]}, "bt-status": {},
    "rf-mapping?slot=3": {"activities": {"2": {"Select": None, "VolumeMute": {"deviceId": "2", "command": "Mute"}}}},
}
posts = []
requests = []
frames = queue.Queue()
authorized = False
password = "fixture-secret"


class Hub(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, data, code=200):
        body = json.dumps(data).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def allowed(self):
        return authorized and self.headers.get("Authorization") == "Bearer " + TOKEN

    def do_GET(self):
        requests.append(self.path)
        if self.path == "/health":
            return self.reply({"status": "ok", "service": "hub_daemon"})
        if not self.allowed():
            return self.reply({}, 401)
        if self.path == "/ws":
            key = (self.headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()
            proof = b64encode(sha1(key).digest()).decode()
            self.wfile.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                              "Connection: Upgrade\r\nSec-WebSocket-Accept: " + proof + "\r\n\r\n").encode())
            try:
                while True:
                    msg = frames.get(timeout=45)
                    if msg is None:
                        return
                    body = json.dumps(msg, separators=(",", ":")).encode()
                    assert len(body) < 126
                    self.wfile.write(bytes([129, len(body)]) + body)
            except (OSError, queue.Empty):
                return
        route = self.path.removeprefix("/api/")
        if route not in ROUTES:
            return self.reply({}, 404)
        self.reply(ROUTES[route])

    def do_POST(self):
        global authorized
        route = self.path.removeprefix("/api/")
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if route == "auth/token":
            if body != {"username": "alex+home@example.com", "password": password}:
                return self.reply({}, 401)
            authorized = True
            return self.reply({"access_token": TOKEN})
        if not self.allowed():
            return self.reply({}, 401)
        posts.append((route, body))
        if route == "activity":
            STATE.update(activity=body["activity"], state=2)
        elif route == "poweroff":
            STATE.update(activity="-1", state=0)
        elif route == "activity-save":
            if "id" in body:
                next(a for a in ACTIVITIES if a["id"] == body["id"]).update(body)
            else:
                ACTIVITIES.append({**body, "id": str(len(ACTIVITIES)+1)})
                # Save took effect but the response was lost. No retry may
                # create a duplicate until the user has reviewed the list.
                return
        elif route == "device-save":
            next(d for d in DEVICES if d["id"] == body["deviceId"]).update(body)
        elif route == "auth/logout":
            authorized = False
        elif route != "ir-send":
            return self.reply({}, 404)
        self.reply({"ok": True})


def wait_for(predicate, description):
    deadline = time.monotonic() + 12
    while not predicate():
        assert time.monotonic() < deadline, f"Timeout waiting for {description}, calls={requests}, posts={posts}"
        time.sleep(.05)
    time.sleep(.32)


def x(*args):
    return subprocess.check_output(["xdotool", *map(str, args)], timeout=18, text=True).strip()


def run(binary, output, port):
    with tempfile.TemporaryDirectory() as home:
        env = {**os.environ, "HOME": home, "XDG_STATE_HOME": home, "XDG_CONFIG_HOME": home}
        app = subprocess.Popen([binary, "--connect", f"127.0.0.1:{port}"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
        try:
            # Each test owns an isolated Xvfb display. Flatpak applications report
            # the PID inside their sandbox, which differs from the launcher PID.
            win = x("search", "--sync", "--onlyvisible", "--name", "Harmony-NG").splitlines()[0]
            x("windowsize", win, 1160, 810)
            x("windowfocus", win)

            def shot(name):
                subprocess.run(["import", "-window", win, output / (name + ".png")], check=True)

            def click(a, b):
                x("mousemove", "--window", win, a, b, "click", "1")
                time.sleep(.38)

            def type_text(value):
                x("type", "--delay", 35, value)
                time.sleep(.15)

            def key(k):
                x("key", "--clearmodifiers", k)
                time.sleep(.3)

            wait_for(lambda: "/api/status" in requests, "authentication challenge")
            time.sleep(.55)
            shot("sign-in")
            click(710, 415)
            key("ctrl+a")
            type_text("alex+home@example.com")
            key("Tab")
            type_text(password)
            assert not authorized, "filling a password must not submit it"
            key("Return")
            assert not authorized, "Enter in the field must not silently sign in"
            click(906, 607)  # Sign in once
            wait_for(lambda: "/ws" in requests, "authenticated WebSocket")
            assert "/api/rf-mapping?slot=3" in requests and not posts
            shot("connected")
            click(518, 294)
            wait_for(lambda: len(posts) == 1, "up")
            assert posts[-1] == ("ir-send", {"deviceId": "3", "command": "CursorUp", "transport": "bt",
                                              "plugin": "player", "commandId": "bt-up", "live": True})
            key("m")
            wait_for(lambda: len(posts) == 2, "mapped mute")
            assert posts[-1] == ("ir-send", {"deviceId": "2", "command": "Mute", "live": True})
            key("Return")
            assert len(posts) == 2, "explicitly unassigned OK must do nothing"
            frames.put({"type": "activity_state", "activity": "2", "state": 1, "busy": True})
            time.sleep(.4)
            click(518, 294)
            assert len(posts) == 2, "no activity commands mid-transition"
            frames.put({"type": "activity_state", **STATE})
            time.sleep(.4)
            click(79, 242)
            assert len(posts) == 2, "selecting an activity must not start it"
            shot("browse")
            click(1090, 119)
            wait_for(lambda: len(posts) == 3, "start")
            assert posts[-1] == ("activity", {"activity": "1"})
            click(1115, 113)
            key("ctrl+a")
            type_text("Television")
            shot("edit-name")
            click(1105, 34)
            wait_for(lambda: len(posts) == 4, "save")
            assert posts[-1][0] == "activity-save"
            result = posts[-1][1]
            assert result["name"] == "Television" and result["bindings"]["custom"]
            assert result["startSequence"][0]["keep"] == 17
            click(1115, 113)
            ACTIVITIES[0]["name"] = "Edited elsewhere"
            type_text(" draft")
            click(1105, 34)
            time.sleep(.5)
            assert len(posts) == 4, "stale draft must not be written"
            shot("conflict")
            click(1027, 33)
            click(80, 380)
            click(1117, 114)
            key("ctrl+a")
            type_text("Screen")
            click(1105, 34)
            wait_for(lambda: len(posts) == 5, "device patch")
            assert posts[-1] == ("device-save", {"deviceId": "1", "name": "Screen"})
            click(192, 198)
            type_text("Radio")
            click(111, 402)
            click(1105, 34)
            wait_for(lambda: len(posts) == 6, "create with interrupted reply")
            assert posts[-1][0] == "activity-save" and "id" not in posts[-1][1]
            assert ACTIVITIES[-1]["name"] == "Radio" and ACTIVITIES[-1]["deviceIds"] == ["1"]
            shot("interrupted-save")
            click(1105, 34)
            assert len(posts) == 6 and len(ACTIVITIES) == 3, "never retry a lost save"
            reads = requests.count("/api/inventory")
            click(1027, 33)
            wait_for(lambda: requests.count("/api/inventory") > reads, "reconcile after uncertain save")
            click(100, 777)
            wait_for(lambda: len(posts) == 7, "power off")
            assert posts[-1] == ("poweroff", {})
            click(1090, 33)
            wait_for(lambda: len(posts) == 8, "sign out")
            assert posts[-1] == ("auth/logout", {})
            assert not authorized and all(TOKEN not in path for path in requests)
            print("Companion loopback checks passed")
        finally:
            frames.put(None)
            if app.poll() is None:
                try:
                    if authorized:
                        shot("last")
                finally:
                    app.terminate()
            output_bytes = app.communicate(timeout=10)[0]
            assert TOKEN.encode() not in output_bytes and password.encode() not in output_bytes
            if app.returncode not in (-15, 0):
                print(output_bytes.decode(errors="replace")[-1500:], file=sys.stderr)
                raise RuntimeError("Application failed")


if __name__ == "__main__":
    assert os.environ.get("HNG_ISOLATED_DISPLAY") == "1", "Run inside the dedicated test display"
    with ThreadingHTTPServer(("127.0.0.1", 0), Hub) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            output = Path(sys.argv[2])
            output.mkdir(parents=True, exist_ok=True)
            run(Path(sys.argv[1]).resolve(), output, server.server_port)
        finally:
            server.shutdown()
