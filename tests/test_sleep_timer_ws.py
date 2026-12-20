#!/usr/bin/env python3
"""
The sleep timer's WebSocket actions (docs/API.md 4.4a, 10.6e) on hub_daemon:

0. The capability sleep_timer_actions in GET /api/status and in the snapshot's hub.capabilities.
1. get_sleep_timer: the state of GET /api/sleep-timer in the ack, with msgId and id.
2. sleep_timer: the request of POST /api/sleep-timer. 409 while no activity runs, 400 without
   whole minutes or with an activity that is not a string (the error texts of API.md 4.4a, also
   on the REST route), then a start for the running activity (also minutes as text), a new start
   that replaces the deadline, 409 for an activity that does not run, minutes 0 to cancel; the ack
   carries the timer's state, and every change is a sleep_timer event, on the client that made it
   and on a second one.
3. Roles: a user token may send both, as it may use the REST route.
The daemon runs with --dry-run on a private mock root (port 9655).
"""

import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, WsClient, _http  # noqa: E402

PORT = 9655
ERR_MINUTES = "minutes must be 1 to 240, or 0 to cancel"  # SLEEP_TIMER_ERR_MINUTES
ERR_RANGE = "minutes must be 1 to 240"  # SLEEP_TIMER_ERR_RANGE
ERR_ACTIVITY = "activity must be a string"  # SLEEP_TIMER_ERR_ACTIVITY
HOST = "127.0.0.2"  # not trusted as loopback: roles apply
USERS = {
    "auth_enabled": True,
    "users": [
        {"username": "admin", "password": "secret123", "role": "admin"},
        {"username": "guest", "password": "guestpass", "role": "user"},
    ],
}
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def call(method, path, body=None, tok=None):
    hdrs = {"Content-Type": "application/json"}
    if tok:
        hdrs["Authorization"] = "Bearer %s" % tok
    data = json.dumps(body).encode("utf-8") if body is not None else None
    return _http(HOST, PORT, method, path, data, hdrs, 6.0)


def login(user, pw):
    st, r = call("POST", "/api/auth/token", {"username": user, "password": pw})
    return r.get("access_token") if st == 200 and isinstance(r, dict) else None


def ws_ack(ws, msg_id, timeout=5.0):
    """the ack of msg_id; the sleep_timer events seen meanwhile go to ws.events"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        m = ws.recv_json(deadline - time.time())
        if m is None:
            return None
        if not isinstance(m, dict):
            continue
        if m.get("type") == "sleep_timer":
            ws.events.append(m)
        if m.get("type") == "ack" and m.get("msgId") == msg_id:
            return m
    return None


def events(ws, quiet=0.4):
    out = ws.events + [m for m in ws.drain(quiet) if isinstance(m, dict) and m.get("type") == "sleep_timer"]
    ws.events = []
    return [m.get("reason") for m in out]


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
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS}):
        adm = login("admin", "secret123")
        usr = login("guest", "guestpass")
        check(adm and usr, "admin and user log in")
        st, s = call("GET", "/api/status", None, usr)
        check(st == 200 and "sleep_timer_actions" in (s or {}).get("capabilities", []),
              "capability sleep_timer_actions in GET /api/status", str((st, s)))
        ws = WsClient(HOST, PORT, "/ws?token=%s" % usr, timeout=5.0)
        snap = ws.recv_json(5.0) or {}
        check("sleep_timer_actions" in ((snap.get("hub") or {}).get("capabilities") or []),
              "and in the snapshot's hub.capabilities", str(snap.get("hub")))
        ws.events = []
        ws.drain(0.5)
        # a second client (the admin's) sees every change as well (API.md 10.6e: to every client)
        other = WsClient(HOST, PORT, "/ws?token=%s" % adm, timeout=5.0)
        other.events = []
        other.drain(0.5)

        print("[-] 1 get_sleep_timer")
        ws.send_json({"action": "get_sleep_timer", "msgId": 1, "id": "q1"})
        r = ws_ack(ws, 1) or {}
        check(r.get("ok") is True and r.get("action") == "get_sleep_timer" and r.get("id") == "q1"
              and r.get("active") is False and "activity" in r and r.get("activity") is None
              and r.get("remainingS") is None,
              "no timer: the state of GET /api/sleep-timer, msgId and id", str(r))

        print("[-] 2 sleep_timer")
        ws.send_json({"action": "sleep_timer", "minutes": 30, "msgId": 2})
        r = ws_ack(ws, 2) or {}
        check(r.get("ok") is False and r.get("code") == 409 and "activity" in (r.get("error") or ""),
              "no activity running: 409", str(r))
        for i, (bad, err) in enumerate([(None, ERR_MINUTES), ("abc", ERR_MINUTES), (1.5, ERR_MINUTES),
                                        (-1, ERR_MINUTES), (241, ERR_RANGE)]):
            req = {"action": "sleep_timer", "msgId": 10 + i}
            if bad is not None:
                req["minutes"] = bad
            ws.send_json(req)
            r = ws_ack(ws, 10 + i) or {}
            check(r.get("ok") is False and r.get("code") == 400 and r.get("error") == err,
                  "minutes %r: 400 %r" % (bad, err), str(r))
        check(events(ws) == [], "a refusal changes nothing: no event")

        st, r = call("POST", "/api/activity", {"activity": "10"}, adm)
        check(st == 200 and wait_activity(adm, "10"), "activity 10 runs", str((st, r)))
        ws.drain(0.5)
        other.drain(0.5)

        # an activity that is not a string is refused, not ignored (it would time activity 10)
        for i, (minutes, act) in enumerate([(20, 11), (20, 10), (20, None), (0, 11)]):
            ws.send_json({"action": "sleep_timer", "minutes": minutes, "activity": act, "msgId": 20 + i})
            r = ws_ack(ws, 20 + i) or {}
            check(r.get("ok") is False and r.get("code") == 400 and r.get("error") == ERR_ACTIVITY,
                  "minutes %d, activity %r: 400 %r" % (minutes, act, ERR_ACTIVITY), str(r))
        st, r = call("POST", "/api/sleep-timer", {"minutes": 20, "activity": 10}, usr)
        check(st == 400 and isinstance(r, dict) and r.get("error") == ERR_ACTIVITY,
              "and on POST /api/sleep-timer", str((st, r)))
        st, r = call("POST", "/api/sleep-timer", {"minutes": "abc"}, usr)
        check(st == 400 and isinstance(r, dict) and r.get("error") == ERR_MINUTES,
              "POST /api/sleep-timer, minutes \"abc\": the same text", str((st, r)))
        st, g = call("GET", "/api/sleep-timer", None, usr)
        check(st == 200 and g.get("active") is False and events(ws) == [], "no timer started", str((st, g)))

        ws.send_json({"action": "sleep_timer", "minutes": 30, "msgId": 3})
        r = ws_ack(ws, 3) or {}
        check(r.get("ok") is True and r.get("active") is True and r.get("activity") == "10"
              and r.get("minutes") == 30 and isinstance(r.get("endsAt"), (int, float))
              and 1790 <= (r.get("remainingS") or 0) <= 1800,
              "30 minutes: started for the running activity, the state in the ack", str(r))
        check(events(ws) == ["started"], "a sleep_timer event, reason started")
        check(events(other) == ["started"], "the second client gets it too")
        st, g = call("GET", "/api/sleep-timer", None, usr)
        check(st == 200 and g.get("active") is True and g.get("minutes") == 30, "GET /api/sleep-timer agrees", str((st, g)))

        ws.send_json({"action": "sleep_timer", "minutes": "45", "activity": "10", "msgId": 4})
        r = ws_ack(ws, 4) or {}
        check(r.get("ok") is True and r.get("minutes") == 45, "minutes as text, the activity that runs: replaced", str(r))
        ws.send_json({"action": "sleep_timer", "minutes": 60, "activity": "11", "msgId": 5})
        r = ws_ack(ws, 5) or {}
        check(r.get("ok") is False and r.get("code") == 409 and r.get("error") == "that activity is no longer running",
              "another activity: 409", str(r))
        ws.send_json({"action": "get_sleep_timer", "msgId": 6})
        r = ws_ack(ws, 6) or {}
        check(r.get("ok") is True and r.get("active") is True and r.get("minutes") == 45,
              "the 45 minutes still run", str(r))
        check(events(ws) == ["started"], "the replaced deadline is a started event, the 409 none")

        ws.send_json({"action": "sleep_timer", "minutes": 0, "msgId": 7})
        r = ws_ack(ws, 7) or {}
        check(r.get("ok") is True and r.get("active") is False and r.get("minutes") is None,
              "minutes 0: cancelled, the state in the ack", str(r))
        check(events(ws) == ["cancelled"], "a sleep_timer event, reason cancelled")
        ev = events(other)
        check(ev == ["started", "cancelled"], "the second client: the replaced deadline and the cancel", str(ev))
        other.close()

        print("[-] 3 roles")
        ws.close()
        aws = WsClient(HOST, PORT, "/ws?token=%s" % adm, timeout=5.0)
        aws.events = []
        aws.drain(0.5)
        aws.send_json({"action": "sleep_timer", "minutes": 5, "msgId": 8})
        r = ws_ack(aws, 8) or {}
        check(r.get("ok") is True and r.get("minutes") == 5, "an admin token too", str(r))
        aws.send_json({"action": "sleep_timer", "minutes": 0, "msgId": 9})
        ws_ack(aws, 9)
        aws.close()
        call("POST", "/api/poweroff", {}, adm)
        wait_activity(adm, "-1")

    if failed:
        print("[-] %d sleep timer WebSocket check(s) failed" % failed)
        return 1
    print("[+] sleep timer WebSocket checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
