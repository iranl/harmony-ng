"""Loopback-only demo Hub for Debug simulator launches with -fixture."""
import json
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

names = ["Watch TV", "Apple TV", "Movie night", "Listen to music", "Play games",
         "Listen to radio", "Watch sports", "Blu-ray"]
commands = ["Direction" + key for key in ("Up", "Down", "Left", "Right")]
commands += "PowerOn PowerOff InputHDMI1 InputHDMI2 VolumeUp VolumeDown ChannelUp ChannelDown Select Back Home Menu Guide Info Mute Play Pause Rewind Stop FastForward".split()
data = {
    "plugins": {"mem_available_kb":11264,"mem_total_kb":61000,
            "storage":{"free_bytes":3670016,"total_bytes":10485760},
            "plugins":[{"id":"harmony-matter","name":"Matter bridge","running":True,"rss_kb":1456,"size_bytes":879216},
                       {"id":"ps3-bd-remote","name":"PS3 Blu-ray","enabled":False,"running":False,"size_bytes":13760}]},
    "status": {"mem_total_kb":61000,"hub_name": "Living Room", "role": "admin"},
    "activity": {"activity": "2", "state": 2},
    "activities": {"activities": [{"id": i, "name": name, "deviceIds": [1, "2"], "order": i,
                                  "startSequence": [{"type": "Command", "deviceId": "1", "command": "PowerOn", "hold": 350},
                                                    {"type": "Delay", "delay": 1500}],
                                  "stopSequence": [{"type": "Command", "deviceId": "1", "command": "PowerOff"}]}
                                  for i, name in enumerate(names, 1)]},
    "inventory": {"devices": [{"id": 1, "name": "Living Room TV", "type": "Television", "controlPort": 7, "manufacturer": "LG", "model": "OLED",
                               "commands": [{"name": key} for key in commands]},
                              {"id": "2", "name": "Receiver", "type": "Audio",
                               "commands": ["VolumeUp", "VolumeDown", "Mute"]},
                              {"id": 3, "name": "Media player", "type": "Bluetooth",
                               "commands": ["Home", "Select", "Play"]}]},
    "rf/status": {"slots": [{"slot": 1, "name": "Harmony Ultimate", "active": True,
                            "battery": {"percent": 84}, "has_screen": True}]},
    "bt-status": {"enabled": True}, "rf-mapping?slot=1": {"activities": {}},
}

class Hub(BaseHTTPRequestHandler):
    def reply(self, value, status=200):
        payload = json.dumps(value).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def do_GET(self):
        self.reply(data[self.path[5:]])

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if self.path == "/api/activity":
            data["activity"] = {"activity":body["activity"],"state":2}
        elif self.path == "/api/poweroff":
            data["activity"] = {"activity":"-1","state":0}
        elif self.path == "/api/ir-send":
            pass
        elif self.path == "/api/activity-save":
            items = data["activities"]["activities"]
            if "id" in body:
                current = next(row for row in items if str(row["id"]) == str(body["id"]))
                current.update(body)
            else:
                items.append(dict(body, id=len(items) + 1))
            items.sort(key=lambda item: item["order"])
        elif self.path == "/api/device-save":
            key = body.pop("deviceId")
            current = next(row for row in data["inventory"]["devices"] if str(row["id"]) == key)
            current.update(body)
        elif self.path == "/api/bt-bd-remote":
            data["bt-status"]["bd_remote"] = {"addr": "AB:CD:EF:12:34:56"}
        else:
            self.send_error(404)
            return
        print(self.path, body, flush=True)
        self.reply({"ok": True})

class ProtectedHub(Hub):
    # Only the permanent credential works after the temporary session logs out.
    token = "pat_" + "a" * 32
    temporary = False
    remembered = False

    def do_GET(self):
        auth = self.headers.get("Authorization")
        if ((auth == "Bearer temporary" and self.temporary) or
                (auth == "Bearer " + self.token and self.remembered)):
            if self.path == "/api/auth/me":
                return self.reply({"auth_enabled":True,"authenticated":True})
            return super().do_GET()
        self.reply({"ok": False}, 401)

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        auth = self.headers.get("Authorization")
        if self.path == "/api/auth/token":
            if json.loads(body) != {"username": "admin", "password": "test123"}:
                self.reply({"ok": False}, 401)
                return
            ProtectedHub.temporary = True
            self.reply({"access_token": "temporary"})
        elif self.path == "/api/auth/tokens" and auth == "Bearer temporary" and self.temporary:
            ProtectedHub.remembered = True
            self.reply({"token": self.token, "id": "tok_1234abcd", "role": "admin"}, 201)
        elif self.path == "/api/auth/logout" and auth == "Bearer temporary":
            ProtectedHub.temporary = False
            self.reply({"ok": True})
        else:
            self.reply({"ok": False}, 403)

    def do_DELETE(self):
        if (self.path == "/api/auth/tokens?id=tok_1234abcd" and
                self.headers.get("Authorization") == "Bearer " + self.token):
            ProtectedHub.remembered = False
            self.reply({"ok": True})
        else:
            self.reply({"ok": False}, 403)


protected = HTTPServer(("127.0.0.1", 18090), ProtectedHub)
threading.Thread(target=protected.serve_forever, daemon=True).start()
HTTPServer(("127.0.0.1", 18089), Hub).serve_forever()
