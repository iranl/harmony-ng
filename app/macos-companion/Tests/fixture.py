"""A loopback-only simulation. No forwarding or hardware access."""
import sys, base64, hashlib, json, time, copy
from pathlib import Path
from threading import Event
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

keys = "DirectionUp DirectionDown DirectionLeft DirectionRight Select Back Menu Guide Home Info Exit Play Pause Stop Rewind FastForward ChannelUp ChannelDown PowerOn PowerOff InputHDMI1".split()
devices = [
 dict(id="1", name="Living Room TV", type="Television", manufacturer="LG", model="OLED C4", commands=keys, controlPort=7, privateField=42),
 dict(id="2", name="Receiver", type="Audio", manufacturer="Denon", model="AVR-X2800H", commands=["Mute","VolumeUp","VolumeDown","PowerOn"]),
 dict(id="3", name="Apple TV 4K", type="Bluetooth", manufacturer="Apple", model="A2843", commands=[dict(name=k,id="key_"+k,transport="bt",plugin="player") for k in keys[:15]]),
 dict(id="4", name="Game console", type="Console", manufacturer="Sony", model="PS5", commands=["PowerOn"])]
names=["Watch TV","Apple TV","Movie night","Play games","Listen to music"]
activities=[dict(id=str(i),name=n,order=i,deviceIds=["1","2",str(i+1)] if i in (2,3) else ["1","2"],
 startSequence=[dict(type="Command",deviceId="1",command="PowerOn",hold=350,custom=42),dict(type="Delay",delay=1500),dict(type="Command",deviceId="2",command="PowerOn"),dict(type="Command",deviceId="1",command="InputHDMI1")],
 stopSequence=[dict(type="Command",deviceId="1",command="PowerOff")],bindings={"extra":"keep"}) for i,n in enumerate(names,1)]
status={"hub_name":"Living Room","role":"admin","hub_id":"12345678901234-123456"}
state={"activity":"2","state":2}
bt={"enabled":True}
log=[]
auth={"required":False,"token":"mock-session"}
routes={"auth/me":{"auth_enabled":True,"authenticated":True},"status":status,"activities":{"activities":activities},"activity":state,"inventory":{"devices":devices},"bt-status":bt,
 "rf/status":{"slots":[dict(slot=1,active=True,model="companion",name="Harmony Companion",battery={"percent":84}),dict(slot=2,active=True,model="elite",name="Harmony Elite",has_screen=True,battery={"percent":68})]},
 "rf-mapping?slot=2":{"activities":{"2":{"DirectionUp":{"deviceId":"3","command":"Up"},"VolumeMute":{"deviceId":"2","command":"Mute"}}}},"log":log}
# Optional shared Companion scenario. Exercise a real drop before the running event.
reconnect = "--reconnect" in sys.argv
# Opt-in auth lifecycle shared by Swift and Rust. Never record authorization headers.
lifecycle = "--lifecycle" in sys.argv
mode = {"name": "online"}
stats = {"rejected": 0, "attempts": 0, "accepted": 0}
if lifecycle:
    routes["auth/me"]["lifecycle"] = dict(version=1, session_ttl_seconds=86400, session_sliding=False, pat_expires=False)
    auth["required"] = True
started = Event()
release = Event()
issued = 0
connections = 0
if reconnect:
    snapshot = json.loads((Path(__file__).resolve().parents[3] /
                           "tests/fixtures/activity-reconnect.json").read_text())
    auth["required"] = True
    state.update(activity="-1", state=0)

def send_frame(stream, message):
    data = json.dumps(message).encode()
    size = len(data)
    length = bytes([size]) if size < 126 else b"\x7e" + size.to_bytes(2, "big")
    stream.write(b"\x81" + length + data)

class Hub(BaseHTTPRequestHandler):
 def log_message(self,*args):pass
 def reply(self,v,code=200):
    data=json.dumps(v).encode()
    self.send_response(code)
    self.send_header("Content-Type","application/json")
    self.send_header("Content-Length",str(len(data)))
    self.end_headers()
    self.wfile.write(data)
 def lifecycle_denied(self, write=False):
    if mode["name"] == "offline":
        self.reply({},503)
    elif (mode["name"] == "socket-expired" and self.path == "/ws") or self.headers.get("Authorization") != "Bearer "+auth["token"]:
        if self.headers.get("Authorization"):
            stats["rejected"] += 1
        self.reply({},401)
    elif mode["name"] == "forbidden" and (write or self.path == "/ws"):
        self.reply({},403)
    else:
        return False
    return True
 def do_GET(self):
    if lifecycle:
        # A rejected WebSocket upgrade is still an HTTP/1.1 handshake.
        if self.path == "/ws":
            self.protocol_version = "HTTP/1.1"
        if self.path.startswith("/api/test/"):
            action = self.path.split("/")[-1]
            if action in ("offline","online","forbidden","socket-expired"):
                mode["name"] = action
            elif action == "expire":
                auth.update(token=auth["token"]+"-new")
            elif action in ("hold","deny","ambiguous","delay-logout","issue"):
                mode["name"]=action
            elif action=="waiting":
                return self.reply({"waiting":int(started.is_set())})
            elif action=="issued":
                return self.reply({"requests":issued})
            elif action=="release":
                release.set()
            elif action != "stats":
                return self.reply({},404)
            return self.reply(stats)
        if self.path=="/api/activity" and mode["name"] in ("hold","deny"):
            started.set()
            release.wait(10)
            return self.reply({"activity":"5","state":2},401 if mode["name"]=="deny" else 200)
        if self.lifecycle_denied():
            return
    if self.path=="/api/test/auth":auth.update(required=True)
    if self.path=="/api/test/expire":auth.update(token="expired")
    if auth["required"] and not self.path.startswith("/api/test/") and self.headers.get("Authorization")!="Bearer "+auth["token"]:
        return self.reply({},401)
    if self.path=="/ws":
        key=self.headers["Sec-WebSocket-Key"]+"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
        val=base64.b64encode(hashlib.sha1(key.encode()).digest()).decode()
        self.wfile.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: "+val+"\r\n\r\n").encode())
        if reconnect:
            global connections
            connections += 1
            if connections == 1:
                send_frame(self.wfile, {"type":"snapshot", "activity_state":state,
                                        "sleep_timer":{"active":False}, "device_state":[]})
                started.wait(15)
                self.close_connection = True
                return
            running = snapshot["activity_state"]
            state.update(activity=running["activity"], state=running["state"])
            send_frame(self.wfile, snapshot)
            # A duplicate snapshot must also be side-effect free.
            send_frame(self.wfile, snapshot)
            self.connection.settimeout(15)
            try:
                while self.connection.recv(4096):
                    log.append(["unexpected-ws-write", {}])
            except OSError:
                pass
            return
        try:
            while True:
                for k in ["Ha1","Ha2","Ha3","Ha4","RockerUp","RockerDown"]:
                    for a in ["press","release"]:
                        data=json.dumps(dict(type="button",slot=1,button=k,action=a,source="remote_rf")).encode()
                        self.wfile.write(bytes([129,len(data)])+data)
                        time.sleep(0.72 if a=="press" else 0.45)
        except OSError:return
    if reconnect and self.path=="/api/test/reconnect":
        return self.reply({"connections": connections, "writes":log})
    if self.path=="/api/test/reset":
        log.clear();state.update(activity="2",state=2);status.update(role="admin");bt.clear();bt.update(enabled=True)
    if self.path=="/api/test/operator":status.update(role="user")
    if self.path=="/api/test/stale":activities[0]["name"]+="!"
    if self.path.startswith("/api/test/"):return self.reply({})
    if self.path[5:] not in routes:return self.reply({},404)
    self.reply(routes[self.path[5:]])
 def do_DELETE(self):
    if not lifecycle or self.path!="/api/auth/tokens?id=tok_1234abcd":
        return self.reply({},404)
    if self.headers.get("Authorization")!="Bearer pat_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa":
        return self.reply({},401)
    if mode["name"]=="offline":return self.reply({},503)
    if mode["name"]=="ambiguous":return self.reply({"ok":False})
    return self.reply({"ok":True})
 def do_POST(self):
    global issued
    row=json.loads(self.rfile.read(int(self.headers.get("Content-Length",0))) or b"{}")
    route=self.path[5:]
    if route=="auth/token":
        if row=={"username":"alex","password":"demo"}:return self.reply({"access_token":auth["token"], "expires_in":86400})
        return self.reply({},401)
    if lifecycle and route != "auth/tokens":
        stats["attempts"] += 1
        if self.lifecycle_denied(write=True):
            return
        stats["accepted"] += 1
    if reconnect or lifecycle:
        if self.headers.get("Authorization")!="Bearer "+auth["token"]:
            return self.reply({},401)
        if route=="auth/tokens":
            issued+=1
            if mode["name"]=="issue":
                return self.reply({"id":"tok_1234abcd","token":"pat_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"})
            return self.reply({},403)
        if route=="auth/logout":
            if mode["name"]=="delay-logout":
                started.set()
                release.wait(10)
                return self.reply({},503)
            if mode["name"]=="ambiguous":return self.reply({})
            return self.reply({"ok":True})
    log.append([route,copy.deepcopy(row)])
    if route=="activity-save":
        if "id" in row:next(a for a in activities if a["id"]==row["id"]).update(row)
        else: activities.append(dict(row,id=str(len(activities)+1)))
    elif route=="device-save" and "deviceId" not in row:
        item=dict(row,id=str(len(devices)+1))
        devices.append(item)
        return self.reply({"ok":True,"deviceId":item["id"]})
    elif route=="commands-batch":
        next(d for d in devices if d["id"]==row["deviceId"])["commands"].extend(row["commands"])
        return self.reply({"ok":True,"count":len(row["commands"])})
    elif route=="device-save":next(d for d in devices if d["id"]==row["deviceId"]).update(row)
    elif route=="activity":
        state.update(activity=row["activity"],state=1 if reconnect else 2)
        started.set()
    elif route=="poweroff":state.update(activity="-1",state=0)
    elif route=="bt-bd-remote":bt["bd_remote"]={"addr":"AA:BB:CC:DD:EE:FF"}
    elif route!="ir-send":return self.reply({},404)
    self.reply({"ok":True})
if __name__ == "__main__":
    server=ThreadingHTTPServer(("127.0.0.1",int(sys.argv[1]) if len(sys.argv)>1 else 18189),Hub)
    print(server.server_port,flush=True)
    server.serve_forever()
