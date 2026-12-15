"""Loopback-only simulated Hubs for watchOS tests and manual previews."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from threading import Lock, Thread
from math import ceil
from time import monotonic

ACTIVITIES = [
    {"id": 1, "name": "Watch TV", "deviceIds": ["tv", "sound"]},
    {"id": 2, "name": "Apple TV", "deviceIds": ["player", "sound"]},
    {"id": 3, "name": "Movie night", "deviceIds": ["player", "sound"]},
    {"id": 4, "name": "Listen to music", "deviceIds": ["sound"]},
    {"id": 5, "name": "Play games", "deviceIds": ["tv", "sound"]},
]
NAV = ["Up", "Down", "Left", "Right", "Select", "Home", "Menu", "Back"]
AV = ["Play", "Pause", "Rewind", "FastForward", "Stop"]
DEVICES = [
    {"id": "tv", "name": "Living Room TV", "type": "TV",
     "commands": NAV + AV + ["ChannelUp", "ChannelDown", "Guide", "InputHDMI1"]},
    {"id": "player", "name": "Apple TV", "type": "Media",
     "commands": NAV + AV + [{"id": "pp", "name": "PlayPause", "transport": "plugin", "plugin": "apple_tv"}]},
    {"id": "sound", "name": "Soundbar", "type": "Audio",
     "commands": ["VolumeUp", "VolumeDown", "Mute", "Play", "Pause", "Stop"]},
]
# The screen-equipped primary remote is deliberately not the first entry.
HANDSETS = [
    {"slot": 3, "active": True, "model": "Companion",
     "link": {"last_seen_s": 480}, "battery": {"percent": 12}},
    {"slot": 1, "active": True, "model": "Elite", "has_screen": True,
     "link": {"last_seen_s": 12}, "battery": {"percent": 86}},
    {"slot": 2, "active": True, "model": "Smart Control"},
]
TOKEN = "pat_" + "a" * 32
SESSION = "fixture"
TOKEN_ID = "tok_1234abcd"


class Hub(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass  # Never print requests, credentials or headers.

    def reply(self, value, code=200):
        raw = json.dumps(value).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    @property
    def mode(self):
        return self.headers.get("Test-Mode")

    def allowed(self):
        if self.mode == "offline" or self.server.offline:
            self.reply({}, 503)
            return False
        if self.mode == "revoked":
            self.reply({}, 401)
            return False
        if self.mode == "other":
            self.reply({}, 403 if self.headers.get("Authorization") else 401)
            return False
        if self.mode == "open":
            return True
        if not self.server.protected:
            return True
        auth = self.headers.get("Authorization")
        if (self.server.session and auth == "Bearer " + SESSION) or (
                self.server.saved and auth == "Bearer " + TOKEN):
            return True
        self.reply({"ok": False}, 401)
        return False

    def timer(self):
        if self.mode == "legacy":
            return self.reply({}, 404)
        seconds = ceil(self.server.timer - monotonic())
        if seconds <= 0:
            return self.reply({"active": False, "activity": None, "remainingS": None})
        return self.reply({"active": True, "activity": self.server.current, "remainingS": seconds})

    def do_GET(self):
        with self.server.state_lock:
            self.get_response()

    def get_response(self):
        if not self.allowed():
            return
        if self.mode == "outage" and self.path == "/api/activity":
            self.server.polls += 1
            if self.server.polls == 2:
                return self.reply({}, 503)
        if self.path == "/test/events":
            return self.reply(self.server.events)
        if self.path == "/api/sleep-timer":
            return self.timer()
        active = self.server.current
        state = (1 if active != "-1" else 3) if monotonic() < self.server.until else (2 if active != "-1" else 0)
        if self.mode == "starting":
            state = 1
        if self.mode == "operator" and self.path.startswith("/api/rf"):
            return self.reply({}, 400)
        data = {
            "/api/auth/me": {"auth_enabled":True,"authenticated":True},
            "/api/plugins": {"mem_available_kb":11264,"mem_total_kb":61000,
            "storage":{"free_bytes":3670016,"total_bytes":10485760},
            "plugins":[{"id":"harmony-matter","name":"Matter bridge","running":True,"rss_kb":1456,"size_bytes":879216},
                       {"id":"ps3-bd-remote","name":"PS3 Blu-ray","enabled":False,"running":False,"size_bytes":13760}]},
            "/api/bt-status": {
                "running": True,
                "bd_remote": {"addr": "02:00:00:00:00:01", "connected": True, "scoped_mapping": True},
                "remote": {"addr": "02:00:00:00:00:02", "connected": False},
            },
            "/api/remote-mapping": {"activities":{"-1":{"ps3:red":{"deviceId":"lights","command":"Button1"}}}},
            "/api/status": {"version":"4.0.3","mem_total_kb":61000,"hub_name": "Living Room", "role": "user" if self.mode == "operator" else "admin",
                            "auth_enabled": self.server.protected and self.mode != "open"},
            "/api/activities": {"activities": ACTIVITIES},
            "/api/inventory": {"devices": DEVICES + [{"id":"lights","plugin":"harmony-matter","name":"Lights","commands":[{"name":"Button1","label":"Reading lights"}]}]},
            "/api/activity": {"activity": active, "state": state},
            "/api/rf/status": {"slots": HANDSETS},
            "/api/rf-mapping?slot=1": {"activities": {"2": {"PlayPause": {
                "deviceId": "player", "command": "PlayPause", "commandId": "pp",
                "transport": "plugin", "plugin": "apple_tv"
            }}}},
        }
        if self.mode:
            layout = data["/api/rf-mapping?slot=1"]
            page = layout["activities"]["2"]
            page.update({"Back": {}, "Select": page["PlayPause"]})
            layout["devices"] = {"player": {"DirectionUp": {"deviceId": "player", "command": "Select"}}}
            data["/api/inventory"]["devices"] = DEVICES + [
                {"id": 5, "hideOnRemote": True, "commands": ["Play"]}
            ]
        self.reply(data.get(self.path, {}), 200 if self.path in data else 404)

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        with self.server.state_lock:
            self.post_response(body)

    def post_response(self, body):
        if self.path in ("/test/offline", "/test/online") and not self.server.protected:
            # Keep command history across an outage so UI tests can detect replay.
            self.server.offline = self.path == "/test/offline"
            return self.reply({"ok": True})
        if self.path == "/test/reset" and not self.server.protected:
            self.server.offline = False
            self.server.current = "2"
            self.server.until = 0
            self.server.timer = 0
            self.server.events = []
            return self.reply({"ok": True})
        if self.path == "/api/auth/token" and self.server.protected:
            if self.mode == "redirect":
                self.send_response(307)
                self.send_header("Location", "http://127.0.0.1:18289/test/unexpected-login")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            if body.get("username") not in ("admin", "alex") or body.get("password") != "demo":
                return self.reply({"ok": False}, 401)
            self.server.polls = 0
            self.server.session = True
            return self.reply({"access_token": SESSION})
        if not self.allowed():
            return
        if self.path == "/api/auth/tokens":
            if self.mode == "expiredAtIssue":
                return self.reply({}, 401)
            if self.mode in ("legacy", "full"):
                return self.reply({}, 404 if self.mode == "legacy" else 409)
            if body.get("role") != ("user" if self.mode == "operator" else "admin"):
                return self.reply({}, 403)
            self.server.saved = True
            return self.reply({"token": TOKEN, "id": TOKEN_ID, "role": body.get("role")}, 201)
        if self.path == "/api/auth/logout":
            self.server.session = False
        elif self.path == "/api/sleep-timer":
            if body.get("activity") != self.server.current or self.mode == "changed":
                return self.reply({}, 409)
            minutes = body.get("minutes")
            if not isinstance(minutes, int) or not 0 <= minutes <= 240:
                return self.reply({}, 400)
            self.server.timer = monotonic() + minutes * 60
            return self.timer()
        elif self.path in ("/api/activity", "/api/poweroff"):
            self.server.timer = 0
            self.server.current = body.get("activity", "-1")
            self.server.until = monotonic() + 0.65
        elif self.path == "/api/ir-send":
            device = next((d for d in DEVICES if d["id"] == body.get("deviceId")), None)
            valid = device and any((c if isinstance(c, str) else c["name"]) == body.get("command")
                                   for c in device["commands"])
            if not valid or body.get("live") is not True:
                return self.reply({"ok": False}, 400)
            if self.mode in ("send", "outage"):
                expected = {"deviceId": "player", "command": "PlayPause", "commandId": "pp",
                            "transport": "plugin", "plugin": "apple_tv", "live": True}
                return self.reply({}, 401 if body == expected else 400)
            self.server.events.append([device["id"], body["command"]])
        else:
            return self.reply({}, 404)
        self.reply({"ok": True})

    def do_DELETE(self):
        with self.server.state_lock:
            self.delete_response()

    def delete_response(self):
        if self.mode == "deleteFailed":
            return self.reply({}, 503)
        if self.allowed():
            if self.path == "/api/auth/tokens?id=" + TOKEN_ID:
                self.server.saved = False
                return self.reply({"ok": True})
            self.reply({}, 404)


def server(port, protected):
    # Keep idle URLSession connections from blocking the next activity poll.
    # Serialize state changes only after a client has sent its request.
    hub = ThreadingHTTPServer(("127.0.0.1", port), Hub)
    hub.state_lock = Lock()
    hub.protected = protected
    hub.offline = False
    hub.session = hub.saved = False
    hub.polls = 0
    hub.current = "2"
    hub.until = 0
    hub.timer = 0
    hub.events = []
    return hub


if __name__ == "__main__":
    protected = server(18290, True)
    Thread(target=protected.serve_forever, daemon=True).start()
    try:
        server(18289, False).serve_forever()
    except KeyboardInterrupt:
        pass
