#!/usr/bin/env python3
"""
Activity keys and favorites on hub_daemon (docs/API.md 4.12, 4.13, WebSocket 10.7f, 10.7g), with a
fake hub_rf: the lookup itself is hub_rf's (tests/test_rf_keymap_api.c), this test covers what
hub_daemon does with its answer.

1. POST /api/activity-key: the request hub_rf gets (slot 1 by default, the action normalized), a
   device command sent by hub_daemon and answered with what the key resolved to, the other
   kinds hub_daemon runs (activity start and stop, Help, the sleep timer; a layer or nothing
   held only answered), each refusal of hub_rf with its HTTP status and reason, the requests
   refused before hub_rf (slot, button, action).
2. The button event of the key (source "activity_key"): for a tap, not for a hold, not for a
   refusal (nothing sent), not for a favorite.
3. POST /api/favorite, GET /api/activity-keys and GET /api/favorites (slot and activity passed on,
   a refusal of hub_rf with its HTTP status, reason and error).
4. WebSocket actions activity_key and favorite: acks named after the action, with msgId, the
   resolved fields, and a "reason" on a refusal.
5. Roles: a user (role user) may use all four routes and both actions.
6. hub_rf's internal routes are not reachable through the /api/rf/ proxy (404).
7. The capabilities activity_keys and favorites in GET /api/status.
8. hub_rf not running: 503 with reason rf_unavailable.
The daemon runs with --dry-run on a private mock root (port 9650); the fake hub_rf on 9651.
"""

import http.server
import json
import os
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, WsClient, _http  # noqa: E402

PORT = 9650
RF_PORT = 9651
HOST = "127.0.0.2"  # not trusted as loopback: roles apply
USERS = {
    "auth_enabled": True,
    "users": [
        {"username": "admin", "password": "secret123", "role": "admin"},
        {"username": "guest", "password": "guestpass", "role": "user"},
    ],
}
failed = 0
# slot: the reason the fake hub_rf refuses its key list and its favorites with
LIST_REFUSALS = {3: "no_map", 5: "something_new"}
rf_requests = []  # (path, body) of every request the fake hub_rf got
rf_lock = threading.Lock()


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def key_answer(body):
    """What hub_rf answers POST /api/rf/key-run"""
    if body.get("slot") == 2:
        return {"ok": False, "reason": "no_map"}
    if "label" in body:
        label = body["label"].lower()
        if label == "bbc one":
            return {"ok": True, "kind": "command", "deviceId": "1", "command": "VolumeDown"}
        if label == "netflix":
            return {"ok": True, "kind": "activity_start", "activity": "11"}
        return {"ok": False, "reason": "unknown_favorite"}
    b = body.get("button")
    if b == "VolumeUp":
        return {"ok": True, "kind": "command", "deviceId": "1", "command": "VolumeUp", "commandId": "c9"}
    if b == "Red":
        return {"ok": True, "kind": "activity_start", "activity": "10"}
    if b == "Blue":
        return {"ok": True, "kind": "activity_stop"}
    if b == "Info":
        return {"ok": True, "kind": "help"}
    if b == "Guide":
        return {"ok": True, "kind": "layer"}
    if b == "Yellow":
        return {"ok": True, "kind": "sleep_timer", "minutes": 30}
    if b == "Held":
        return {"ok": True, "kind": "none"}
    if b == "Idle":
        return {"ok": False, "reason": "no_activity"}
    if b == "Weird":
        return {"ok": False, "reason": "something_new"}
    return {"ok": False, "reason": "unbound"}


class FakeRf(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n) if n else b""
        try:
            body = json.loads(raw) if raw else {}
        except ValueError:
            body = {}
        with rf_lock:
            rf_requests.append((self.path, body))
        if self.path == "/api/rf/key-run":
            out = key_answer(body)
        elif self.path in ("/api/rf/key-list", "/api/rf/favorite-list") and body.get("slot") in LIST_REFUSALS:
            out = {"ok": False, "reason": LIST_REFUSALS[body["slot"]]}
        elif self.path == "/api/rf/key-list":
            out = {"ok": True, "activity": body.get("activity", "10"), "layer": None, "keys": ["Number1", "VolumeUp"]}
            if body.get("detail") is True:
                out["bindings"] = {"Number1": {"kind": "command", "deviceId": "1", "command": "1"},
                                   "VolumeUp": {"kind": "command", "deviceId": "1", "command": "VolumeUp"}}
        elif self.path == "/api/rf/favorite-list":
            out = {"ok": True, "activity": body.get("activity", "10"), "enabled": True,
                   "favorites": [{"label": "BBC One", "deviceId": "1", "command": "VolumeDown"}]}
        else:
            out = {"ok": True}
        data = json.dumps(out).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        with rf_lock:
            rf_requests.append((self.path, None))
        data = json.dumps({"ok": True, "slots": []}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args):
        pass


def call(method, path, body=None, tok=None):
    hdrs = {"Content-Type": "application/json"}
    if tok:
        hdrs["Authorization"] = "Bearer %s" % tok
    data = json.dumps(body).encode("utf-8") if body is not None else None
    return _http(HOST, PORT, method, path, data, hdrs, 6.0)


def login(user, pw):
    st, r = call("POST", "/api/auth/token", {"username": user, "password": pw})
    return r.get("access_token") if st == 200 and isinstance(r, dict) else None


def last_rf(path):
    with rf_lock:
        for p, b in reversed(rf_requests):
            if p == path:
                return b
    return None


def rf_count(prefix):
    with rf_lock:
        return sum(1 for p, _ in rf_requests if p.startswith(prefix))


def buttons(ws, quiet=0.4):
    return [m for m in ws.drain(quiet) if m.get("type") == "button"]


def ws_ack(ws, msg_id, timeout=5.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        m = ws.recv_json(deadline - time.time())
        if m is None:
            return None
        if isinstance(m, dict) and m.get("type") == "ack" and m.get("msgId") == msg_id:
            return m
    return None


def wait_activity(tok, act, timeout=10.0):
    """until the activity act runs (or nothing, "-1") and the Hub is idle"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        st, r = call("GET", "/api/activity", None, tok)
        r = r if isinstance(r, dict) else {}
        if str(r.get("activity")) == act and not r.get("busy") and not r.get("sending"):
            return True
        time.sleep(0.2)
    return False


def main():
    global failed
    rf = http.server.ThreadingHTTPServer(("127.0.0.1", RF_PORT), FakeRf)
    rf.daemon_threads = True
    threading.Thread(target=rf.serve_forever, daemon=True).start()
    with HubHarness(port=PORT, host=HOST, env={"HARMONY_TEST_RF_PORT": str(RF_PORT)},
                    extra_config_files={"users.json": USERS}):
        adm = login("admin", "secret123")
        usr = login("guest", "guestpass")
        check(adm and usr, "admin and user log in")
        ev = WsClient(HOST, PORT, "/ws?token=%s" % adm, timeout=5.0)
        ev.drain(0.5)

        print("[-] 1 POST /api/activity-key")
        st, r = call("POST", "/api/activity-key", {"button": "VolumeUp"}, adm)
        sent = last_rf("/api/rf/key-run")
        check(sent == {"slot": 1, "button": "VolumeUp", "action": "tap"}, "hub_rf asked for slot 1, a tap", str(sent))
        check(st == 200 and r.get("ok") is True and r.get("kind") == "command" and r.get("deviceId") == "1"
              and r.get("command") == "VolumeUp" and r.get("slot") == 1 and r.get("button") == "VolumeUp"
              and "type" not in r and "code" not in r,
              "a device command: sent, answered with what the key resolved to", str((st, r)))
        evs = buttons(ev)
        check(len(evs) == 1 and evs[0].get("source") == "activity_key" and evs[0].get("button") == "VolumeUp"
              and evs[0].get("action") == "tap" and evs[0].get("slot") == 1 and evs[0].get("deviceId") == "1",
              "one button event, source activity_key", str(evs))

        call("POST", "/api/activity-key", {"slot": 3, "button": "VolumeUp", "action": "down"}, adm)
        sent = last_rf("/api/rf/key-run")
        check(sent == {"slot": 3, "button": "VolumeUp", "action": "press"}, "slot 3 and action down as press", str(sent))
        buttons(ev)
        st, r = call("POST", "/api/activity-key", {"button": "VolumeUp", "action": "hold"}, adm)
        check(st == 200 and r.get("ok") is True, "a hold is sent", str((st, r)))
        check(buttons(ev) == [], "and gives no button event")
        call("POST", "/api/activity-key", {"button": "VolumeUp", "action": "release"}, adm)
        evs = buttons(ev)
        check(len(evs) == 1 and evs[0].get("action") == "release", "a release gives its event", str(evs))

        # what the binding asks for runs here, as the client's action: the answer is its outcome
        st, r = call("POST", "/api/activity-key", {"button": "Yellow"}, adm)
        check(st == 409 and r.get("ok") is False and r.get("reason") == "failed" and r.get("kind") == "sleep_timer"
              and r.get("minutes") == 30 and "activity" in (r.get("error") or ""),
              "sleep timer with nothing running: the timer's 409, reason failed, the key's fields", str((st, r)))
        check(buttons(ev) == [], "a refused key gives no button event")
        st, r = call("POST", "/api/activity-key", {"button": "Red"}, usr)
        check(st == 200 and r.get("kind") == "activity_start" and r.get("activity") == "10"
              and r.get("state") in ("starting", "queued"),
              "an activity start: started by hub_daemon, its state in the answer", str((st, r)))
        check(wait_activity(adm, "10"), "and activity 10 runs")
        buttons(ev)
        st, r = call("POST", "/api/activity-key", {"button": "Yellow"}, adm)
        check(st == 200 and r.get("kind") == "sleep_timer" and r.get("minutes") == 30 and r.get("active") is True,
              "sleep timer while it runs: set, the timer's state in the answer", str((st, r)))
        call("DELETE", "/api/sleep-timer", None, adm)
        st, r = call("POST", "/api/activity-key", {"button": "Info", "action": "tap"}, usr)
        check(st == 200 and r.get("kind") == "help" and "toggleDevices" in r,
              "Help bound to a key: run for a user token too (the remote's key), the Help fields", str((st, r)))
        wait_activity(adm, "10")
        st, r = call("POST", "/api/activity-key", {"button": "Guide"}, adm)
        check(st == 200 and r.get("kind") == "layer", "a layer toggle: kind layer", str((st, r)))
        st, r = call("POST", "/api/activity-key", {"button": "Held", "action": "release"}, adm)
        check(st == 200 and r.get("kind") == "none", "a release with nothing held: 200, kind none", str((st, r)))
        st, r = call("POST", "/api/activity-key", {"button": "Blue"}, adm)
        check(st == 200 and r.get("kind") == "activity_stop" and r.get("state") in ("stopping", "queued"),
              "an activity stop: stopped by hub_daemon, its state in the answer", str((st, r)))
        check(wait_activity(adm, "-1"), "and nothing runs")
        buttons(ev)

        for button, slot, code, reason in [("ChannelUp", 1, 409, "unbound"), ("Idle", 1, 409, "no_activity"),
                                           ("VolumeUp", 2, 404, "no_map"), ("Weird", 1, 500, "something_new")]:
            st, r = call("POST", "/api/activity-key", {"slot": slot, "button": button}, adm)
            check(st == code and r.get("ok") is False and r.get("reason") == reason and r.get("error"),
                  "%s on slot %d: %d %s" % (button, slot, code, reason), str((st, r)))
        check(buttons(ev) == [], "refusals give no button event")

        n = rf_count("/api/rf/key-run")
        for body, why in [({"slot": 0, "button": "VolumeUp"}, "slot 0"), ({"slot": 7, "button": "VolumeUp"}, "slot 7"),
                          ({"slot": "1", "button": "VolumeUp"}, "slot as text"), ({"slot": 1.5, "button": "VolumeUp"}, "slot 1.5")]:
            st, r = call("POST", "/api/activity-key", body, adm)
            check(st == 400 and r.get("reason") == "invalid_slot", "%s: 400 invalid_slot" % why, str((st, r)))
        for body, why in [({}, "no button"), ({"button": ""}, "empty button"), ({"button": "VolumeUp", "action": "long"},
                          "action long"), ({"button": "VolumeUp", "action": 3}, "action not text"),
                          ({"button": "VolumeUp", "action": None}, "action null")]:
            st, r = call("POST", "/api/activity-key", body, adm)
            check(st == 400 and r.get("reason") == "bad_request", "%s: 400 bad_request" % why, str((st, r)))
        st, r = _http(HOST, PORT, "POST", "/api/activity-key", b"[1]", {"Authorization": "Bearer %s" % adm,
                                                                         "Content-Type": "application/json"}, 6.0)
        check(st == 400 and r.get("reason") == "bad_request", "a body that is not an object: 400", str((st, r)))
        check(rf_count("/api/rf/key-run") == n, "none of them reached hub_rf")

        print("[-] 2 favorites and the lists")
        st, r = call("POST", "/api/favorite", {"label": "BBC One"}, adm)
        sent = last_rf("/api/rf/key-run")
        check(sent == {"slot": 1, "label": "BBC One"}, "hub_rf asked for the label", str(sent))
        check(st == 200 and r.get("kind") == "command" and r.get("command") == "VolumeDown" and r.get("label") == "BBC One",
              "a favorite's command sent", str((st, r)))
        check(buttons(ev) == [], "a favorite gives no button event")
        st, r = call("POST", "/api/favorite", {"label": "Arte"}, adm)
        check(st == 404 and r.get("reason") == "unknown_favorite", "an unknown label: 404 unknown_favorite", str((st, r)))
        st, r = call("POST", "/api/favorite", {}, adm)
        check(st == 400 and r.get("reason") == "bad_request", "no label: 400", str((st, r)))

        st, r = call("GET", "/api/activity-keys", None, adm)
        check(st == 200 and r.get("keys") == ["Number1", "VolumeUp"] and last_rf("/api/rf/key-list") == {"slot": 1},
              "GET /api/activity-keys: hub_rf's list of slot 1", str((st, r)))
        st, r = call("GET", "/api/activity-keys?slot=4", None, adm)
        check(st == 200 and last_rf("/api/rf/key-list") == {"slot": 4}, "?slot=4 passed on", str(last_rf("/api/rf/key-list")))
        st, r = call("GET", "/api/activity-keys?slot=2&detail=1&activity=20", None, usr)
        check(st == 200 and last_rf("/api/rf/key-list") == {"slot": 2, "activity": "20", "detail": True}
              and r.get("activity") == "20" and r.get("bindings", {}).get("VolumeUp", {}).get("kind") == "command",
              "?detail=1&activity=20 (user token): passed on, the bindings", str((st, r, last_rf("/api/rf/key-list"))))
        st, r = call("GET", "/api/activity-keys?detail=true", None, adm)
        check(st == 200 and last_rf("/api/rf/key-list") == {"slot": 1, "detail": True}, "?detail=true passed on",
              str(last_rf("/api/rf/key-list")))
        st, r = call("GET", "/api/activity-keys?detail=0", None, adm)
        check(st == 200 and last_rf("/api/rf/key-list") == {"slot": 1} and "bindings" not in r,
              "?detail=0: no detail asked, no bindings", str((st, r)))
        st, r = call("GET", "/api/favorites?detail=1", None, adm)
        check(st == 200 and last_rf("/api/rf/favorite-list") == {"slot": 1}, "GET /api/favorites ignores detail",
              str(last_rf("/api/rf/favorite-list")))
        for path in ["/api/activity-keys", "/api/favorites"]:
            for slot, code, reason, error in [(3, 404, "no_map", "the slot has no button map"),
                                              (5, 500, "something_new", "hub_rf refused")]:
                st, r = call("GET", "%s?slot=%d" % (path, slot), None, adm)
                check(st == code and r == {"ok": False, "reason": reason, "error": error},
                      "GET %s, hub_rf refuses: %d %s" % (path, code, reason), str((st, r)))
        st, r = call("GET", "/api/activity-keys?slot=x", None, adm)
        check(st == 400 and r.get("reason") == "invalid_slot", "?slot=x: 400 invalid_slot", str((st, r)))
        st, r = call("GET", "/api/favorites?activity=20", None, adm)
        check(st == 200 and r.get("activity") == "20" and last_rf("/api/rf/favorite-list") == {"slot": 1, "activity": "20"}
              and r.get("favorites", [{}])[0].get("label") == "BBC One",
              "GET /api/favorites?activity=20: passed on, the list", str((st, r)))

        print("[-] 3 WebSocket actions")
        ws = WsClient(HOST, PORT, "/ws?token=%s" % usr, timeout=5.0)
        ws.drain(0.5)
        ws.send_json({"action": "activity_key", "msgId": 11, "button": "VolumeUp", "cmdAction": "tap"})
        a = ws_ack(ws, 11)
        check(a and a.get("action") == "activity_key" and a.get("ok") is True and a.get("kind") == "command"
              and a.get("deviceId") == "1" and a.get("button") == "VolumeUp",
              "activity_key (role user): ack activity_key with what was sent", str(a))
        ws.send_json({"action": "activity_key", "msgId": 12, "button": "ChannelUp"})
        a = ws_ack(ws, 12)
        check(a and a.get("action") == "activity_key" and a.get("ok") is False and a.get("code") == 409
              and a.get("reason") == "unbound", "unbound: ack with code 409 and reason", str(a))
        ws.send_json({"action": "favorite", "msgId": 13, "label": "bbc one"})
        a = ws_ack(ws, 13)
        check(a and a.get("action") == "favorite" and a.get("ok") is True and a.get("command") == "VolumeDown",
              "favorite: ack favorite", str(a))
        ws.send_json({"action": "favorite", "msgId": 14, "label": "Netflix"})
        a = ws_ack(ws, 14)
        check(a and a.get("action") == "favorite" and a.get("ok") is True and a.get("kind") == "activity_start"
              and a.get("activity") == "11" and a.get("state") in ("starting", "queued"),
              "a favorite that starts an activity: the start's ack named favorite", str(a))
        wait_activity(adm, "11")
        for i, field in enumerate(["_ackAction", "_keyReply"]):
            req = {"action": "send_command", "msgId": 20 + i, "deviceId": "1", "command": "VolumeUp"}
            req[field] = "activity_key" if field == "_ackAction" else {"kind": "x"}
            ws.send_json(req)
            a = ws_ack(ws, 20 + i)
            check(a and a.get("action") == "send_command" and a.get("ok") is False and a.get("code") == 400
                  and "kind" not in a, "a client's send_command with %s: refused, not renamed" % field, str(a))
        # a cmdAction that is not text: refused as over REST, not a tap; hub_rf is not asked
        n = rf_count("/api/rf/key-run")
        for i, bad in enumerate([5, None, True]):
            ws.send_json({"action": "activity_key", "msgId": 30 + i, "button": "VolumeUp", "cmdAction": bad})
            a = ws_ack(ws, 30 + i)
            check(a and a.get("action") == "activity_key" and a.get("ok") is False and a.get("code") == 400
                  and a.get("reason") == "bad_request", "cmdAction %r: ack 400 bad_request" % (bad,), str(a))
        check(rf_count("/api/rf/key-run") == n, "none of them reached hub_rf")
        ws.send_json({"action": "activity_key", "msgId": 15, "slot": 9, "button": "VolumeUp"})
        a = ws_ack(ws, 15)
        check(a and a.get("ok") is False and a.get("code") == 400 and a.get("reason") == "invalid_slot",
              "slot 9: invalid_slot", str(a))
        ws.close()

        print("[-] 4 roles: a user may use the REST routes")
        for method, path, body in [("POST", "/api/activity-key", {"button": "VolumeUp"}),
                                   ("POST", "/api/favorite", {"label": "BBC One"}),
                                   ("GET", "/api/activity-keys", None), ("GET", "/api/favorites", None)]:
            st, r = call(method, path, body, usr)
            check(st == 200, "user: %s %s" % (method, path), str((st, r)))
        st, r = call("POST", "/api/activity-key", {"button": "VolumeUp"}, None)
        check(st == 401, "no login: 401", str(st))

        print("[-] 5 hub_rf's internal routes stay internal")
        # (the proxy would answer 200: it passes the request on to 8092, or answers for a hub_rf
        # that is not running)
        for path in ["/api/rf/key-run", "/api/rf/key-list", "/api/rf/favorite-list", "/api/rf/ha-bridge",
                     "/api/rf/ha-state", "/api/rf/ha-icons"]:
            st, r = call("POST", path, {"slot": 1, "button": "VolumeUp"}, adm)
            check(st == 404, "POST %s through the proxy: 404" % path, str((st, r)))

        print("[-] 6 capabilities")
        st, r = call("GET", "/api/status", None, adm)
        caps = (r or {}).get("capabilities", []) if isinstance(r, dict) else []
        check("activity_keys" in caps and "favorites" in caps, "activity_keys and favorites in GET /api/status", str(caps))

        print("[-] 7 hub_rf not running")
        buttons(ev)
        rf.shutdown()
        rf.server_close()
        st, r = call("POST", "/api/activity-key", {"button": "VolumeUp"}, adm)
        check(st == 503 and r.get("reason") == "rf_unavailable", "POST /api/activity-key: 503 rf_unavailable", str((st, r)))
        st, r = call("GET", "/api/favorites", None, adm)
        check(st == 503 and r.get("reason") == "rf_unavailable", "GET /api/favorites: 503 rf_unavailable", str((st, r)))
        check(buttons(ev) == [], "and no button event")
        ev.close()

    if failed:
        print("[-] test_activity_keys_api: %d FAILED" % failed)
        sys.exit(1)
    print("[+] test_activity_keys_api: all checks passed")


if __name__ == "__main__":
    main()
