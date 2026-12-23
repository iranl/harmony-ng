#!/usr/bin/env python3
"""Update state for the Home Assistant integration, by push and on request (port 9148, 9149).

- update_status on the WebSocket and the MQTT command channel answers with the fields of
  GET /api/update-status (an ack, cmd_response on MQTT: action, msgId or id, ok) and runs nothing: no apply log, no
  updating flag, the state file untouched;
- the same role as GET /api/update-status: a user account gets 403 for both;
- the hub object (WebSocket snapshot "hub", GET /api/status, retained MQTT <base>/hub) carries
  updating, update_state, update_target (restarting only) and update_error (failed only), and
  the capability update_state; GET /api/status has one "updating" key;
- a change of the state files update.sh writes (running, failed with an error line, restarting,
  idle) pushes an update_state event to WebSocket clients and republishes <base>/hub;
- a repair of the running version (restarting with update_target equal to it: the kernel retry)
  reports restarting as well, in the event, the hub object and GET /api/update-status; an older
  target reports idle;
- update_run (the run= id of the state file) is in the event, the retained hub object, GET
  /api/status (once), GET /api/update-status and the snapshot whenever the state file names one:
  two applies that fail with the same error are two events even when the watcher never saw the
  second one run; the daemon's own apply writes a new id that the failure keeps; an idle state with
  its record still there keeps the id; no record (or no valid id), no update_run.

The test build points the flag, state, log and uptime at temporary files (HARMONY_TEST_*) and
never runs the updater.
"""

import base64
import json
import os
import shutil
import socket
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, WsClient, build_mock_lib  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

PORT = 9148
PORT_AUTH = 9149
BASE = "harmony/hub"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, str(detail)[:400]))


def jload(p):
    try:
        return json.loads(p)
    except (TypeError, ValueError):
        return None


def write(path, text):
    # write and rename, as update.sh does: the watcher never reads a half-written file (an empty
    # state file would be a stray idle event between two states)
    tmp = path + ".tmp"
    with open(tmp, "w") as f:
        f.write(text)
    os.replace(tmp, path)


def raw_get(host, port, path, headers=None):
    """The raw body of a GET (json.loads keeps only the last of two equal keys)"""
    s = socket.create_connection((host, port), timeout=3)
    req = "GET %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n" % (path, host, port)
    for k, v in (headers or {}).items():
        req += "%s: %s\r\n" % (k, v)
    s.sendall((req + "\r\n").encode())
    data = b""
    while True:
        chunk = s.recv(65536)
        if not chunk:
            break
        data += chunk
    s.close()
    return data.partition(b"\r\n\r\n")[2].decode("utf-8", "replace")


def ws_until(ws, pred, seconds):
    deadline = time.time() + seconds
    while time.time() < deadline:
        try:
            m = ws.recv_json(timeout=max(0.1, deadline - time.time()))
        except Exception:
            continue
        if m and pred(m):
            return m
    return None


def same_fields(reply, rest, skip=("ok",)):
    """Keys of rest (but skip) that differ in reply"""
    return [k for k in rest if k not in skip and reply.get(k) != rest.get(k)]


def main():
    build_mock_lib()
    tmp = tempfile.mkdtemp(prefix="hub_update_push_")
    flag = os.path.join(tmp, "hub_updating.flag")
    state = os.path.join(tmp, "hub_update.state")
    log = os.path.join(tmp, "update_apply.log")
    uptime = os.path.join(tmp, "uptime")
    rolled_back = os.path.join(tmp, "update_rolled_back")
    env = {"HARMONY_TEST_UPDATING_FLAG": flag, "HARMONY_TEST_UPDATE_STATE": state, "HARMONY_TEST_UPDATE_LOG": log,
           "HARMONY_TEST_UPTIME_FILE": uptime, "HARMONY_TEST_UPDATE_CHANNEL": os.path.join(tmp, "update_channel"),
           "HARMONY_TEST_UPDATE_CONF": os.path.join(tmp, "update_state.conf"), "HARMONY_MQTT_LIVE": "1",
           "HARMONY_TEST_UPDATE_ROLLED_BACK": rolled_back}
    write(uptime, "1000.50 0.0\n")
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": BASE, "clientId": "harmony-test",
                "haDiscovery": False}

    def retained_hub():
        p = broker.retained.get(BASE + "/hub")
        return jload(p.decode("utf-8", "replace") if isinstance(p, bytes) else p)

    def wait_hub(pred, seconds):
        deadline = time.time() + seconds
        h = None
        while time.time() < deadline:
            h = retained_hub()
            if h and pred(h):
                return h
            time.sleep(0.1)
        return h

    try:
        with HubHarness(port=PORT, env=env, extra_data_files={"mqtt.json": mqtt_cfg}) as hub:
            deadline = time.time() + 10
            while time.time() < deadline and (BASE + "/status") not in broker.retained:
                time.sleep(0.1)
            cmd = MockClient("127.0.0.1", broker.port, "commander")
            cmd.subscribe(BASE + "/cmd/response")

            print("[-] the hub object while no update runs")
            ws = WsClient("127.0.0.1", PORT)
            snap = ws.recv_json(timeout=5)
            h = (snap or {}).get("hub", {})
            check(h.get("updating") is False and h.get("update_state") == "idle"
                  and "update_target" not in h and "update_error" not in h,
                  "snapshot hub: updating false, update_state idle, no target or error", h)
            check("update_state" in h.get("capabilities", []), "capability update_state", h.get("capabilities"))
            check("sleep_timer" in h.get("capabilities", []), "capability sleep_timer", h.get("capabilities"))
            body = raw_get("127.0.0.1", PORT, "/api/status")
            check(body.count('"updating"') == 1, "GET /api/status has one updating key", body.count('"updating"'))
            st, s = hub.http_get("/api/status")
            check(s.get("updating") is False and s.get("update_state") == "idle", "GET /api/status: idle", s)
            rh = wait_hub(lambda x: "update_state" in x, 5)
            check(rh is not None and rh.get("updating") is False and rh.get("update_state") == "idle",
                  "retained <base>/hub: updating false, update_state idle", rh)

            print("[-] update_status on the WebSocket and MQTT")
            ws.send_json({"action": "update_status", "msgId": 7})
            r = ws_until(ws, lambda m: m.get("msgId") == 7, 3)
            st, rest = hub.http_get("/api/update-status")
            check(r is not None and r.get("type") == "ack" and r.get("action") == "update_status" and r.get("ok") is True,
                  "WebSocket: ack ok with msgId", r)
            check(r is not None and st == 200 and not same_fields(r, rest),
                  "WebSocket: the fields of GET /api/update-status", same_fields(r or {}, rest))
            cmd.publish(BASE + "/cmd", json.dumps({"id": "us1", "action": "update_status"}), qos=1)
            m = cmd.wait_for(BASE + "/cmd/response", 5, lambda p: (jload(p) or {}).get("id") == "us1")
            r = jload(m[1]) if m else None
            check(r is not None and r.get("type") == "cmd_response" and r.get("action") == "update_status" and r.get("ok") is True,
                  "MQTT: cmd_response ok with id", r)
            check(r is not None and not same_fields(r, rest), "MQTT: the fields of GET /api/update-status",
                  same_fields(r or {}, rest))
            check(not os.path.exists(log) and not os.path.exists(flag) and not os.path.exists(state),
                  "update_status runs nothing: no apply log, no flag, no state file")

            print("[-] update_rolled_back: the update the Hub went back from")
            check("update_rolled_back" not in rest, "absent when there is none", rest)
            running = rest.get("current_version")
            write(rolled_back, "version=9.9.9\nto=%s\nreason=hub_daemon\n" % running)
            st, rest = hub.http_get("/api/update-status")
            check(rest.get("update_rolled_back") == {"version": "9.9.9", "to": running, "reason": "hub_daemon"},
                  "the version that did not work, the one that runs again and why", rest.get("update_rolled_back"))
            write(rolled_back, "version=9.9.9\nto=0.0.1\nreason=hub_daemon\n")
            st, rest = hub.http_get("/api/update-status")
            check("update_rolled_back" not in rest, "absent once another version runs", rest.get("update_rolled_back"))
            os.unlink(rolled_back)

            print("[-] state changes are pushed")
            write(flag, "")
            write(state, "state=running\nsince=1000\n")
            write(log, "[*] Starting software update from x...\n")
            ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "running", 4)
            check(ev is not None and ev.get("updating") is True and "update_error" not in ev,
                  "WebSocket event update_state: running", ev)
            rh = wait_hub(lambda x: x.get("update_state") == "running", 4)
            check(rh is not None and rh.get("updating") is True, "retained <base>/hub republished: running", rh)

            write(log, "[*] Starting\n[-] Update refused: no valid release signature from x. Nothing was changed.\n"
                       "[-] The software update ended with exit code 1.\n")
            write(state, "state=failed\nsince=1010\n")
            os.unlink(flag)
            err = "[-] Update refused: no valid release signature from x. Nothing was changed."
            ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "failed", 4)
            check(ev is not None and ev.get("updating") is False and ev.get("update_error") == err,
                  "WebSocket event update_state: failed, with the first error line", ev)
            rh = wait_hub(lambda x: x.get("update_state") == "failed", 4)
            check(rh is not None and rh.get("updating") is False and rh.get("update_error") == err,
                  "retained <base>/hub republished: failed with update_error", rh)
            ws2 = WsClient("127.0.0.1", PORT)
            h = (ws2.recv_json(timeout=5) or {}).get("hub", {})
            check(h.get("update_state") == "failed" and h.get("update_error") == err, "a new client's snapshot: failed", h)
            ws2.close()
            st, s = hub.http_get("/api/status")
            check(s.get("update_state") == "failed" and s.get("update_error") == err and s.get("updating") is False,
                  "GET /api/status: failed with update_error", s)

            write(state, "state=restarting\nversion=99.0.0\nsince=1020\n")
            ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "restarting", 4)
            check(ev is not None and ev.get("updating") is True and ev.get("update_target") == "99.0.0"
                  and "update_error" not in ev, "WebSocket event update_state: restarting with update_target", ev)
            rh = wait_hub(lambda x: x.get("update_state") == "restarting", 4)
            check(rh is not None and rh.get("update_target") == "99.0.0", "retained <base>/hub: restarting", rh)

            print("[-] a repair of the running version restarts too, and so does an older target")
            st, s = hub.http_get("/api/status")
            running_ver = s.get("version")
            write(state, "state=failed\nsince=1025\n")
            ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "failed", 4)
            write(state, "state=restarting\nversion=%s\nsince=1030\n" % running_ver)
            ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "restarting", 4)
            check(ev is not None and ev.get("updating") is True and ev.get("update_target") == running_ver,
                  "WebSocket event update_state: restarting with the running version as update_target", ev)
            rh = wait_hub(lambda x: x.get("update_state") == "restarting" and x.get("update_target") == running_ver, 4)
            check(rh is not None and rh.get("updating") is True and rh.get("update_target") == running_ver,
                  "retained <base>/hub: restarting with the running version", rh)
            st, rest = hub.http_get("/api/update-status")
            check(rest.get("update_state") == "restarting" and rest.get("updating") is True
                  and rest.get("update_target") == running_ver,
                  "GET /api/update-status: restarting with the running version", rest)
            st, s = hub.http_get("/api/status")
            check(s.get("update_state") == "restarting" and s.get("updating") is True,
                  "GET /api/status: restarting with the running version", s)
            write(state, "state=restarting\nversion=0.0.1\nsince=1035\n")
            # back from a development build installs a lower version: the daemon that reads the
            # state is still the old one
            ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_target") == "0.0.1", 4)
            check(ev is not None and ev.get("update_state") == "restarting" and ev.get("updating") is True,
                  "WebSocket event update_state: an older target is restarting", ev)
            st, rest = hub.http_get("/api/update-status")
            check(rest.get("update_state") == "restarting" and rest.get("update_target") == "0.0.1",
                  "GET /api/update-status: an older target is restarting", rest)
            write(state, "state=restarting\nversion=99.0.0\nsince=1040\n")
            ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "restarting", 4)

            os.unlink(state)
            ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "idle", 4)
            check(ev is not None and ev.get("updating") is False and "update_target" not in ev and "update_error" not in ev,
                  "WebSocket event update_state: idle again", ev)
            seen = ws.drain(quiet=2.5)
            check(not [x for x in seen if x.get("type") == "update_state"], "no event while nothing changes",
                  [x for x in seen if x.get("type") == "update_state"])

            print("[-] two applies that fail the same way are two changes (update_run)")
            fail_log = ("[*] Starting\n[-] Update refused: no valid release signature from x. Nothing was changed.\n"
                        "[-] The software update ended with exit code 1.\n")
            write(log, fail_log)
            write(state, "state=failed\nrun=run-a-0001\nsince=1100\n")
            ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "failed", 4)
            check(ev is not None and ev.get("update_run") == "run-a-0001" and ev.get("update_error") == err,
                  "WebSocket event update_state: failed with update_run", ev)
            rh = wait_hub(lambda x: x.get("update_run") == "run-a-0001", 4)
            check(rh is not None and rh.get("update_run") == "run-a-0001" and rh.get("update_state") == "failed",
                  "retained <base>/hub: update_run", rh)
            # the next apply ran and failed the same way before the watcher looked again: only
            # update_run tells the two apart
            write(state, "state=failed\nrun=run-b-0002\nsince=1100\n")
            ev = ws_until(ws, lambda m: m.get("type") == "update_state", 4)
            check(ev is not None and ev.get("update_state") == "failed" and ev.get("update_run") == "run-b-0002"
                  and ev.get("update_error") == err,
                  "WebSocket event update_state: the same failure again, with the new update_run", ev)
            rh = wait_hub(lambda x: x.get("update_run") == "run-b-0002", 4)
            check(rh is not None and rh.get("update_run") == "run-b-0002" and rh.get("update_state") == "failed"
                  and rh.get("update_error") == err, "retained <base>/hub republished for the same failure again", rh)
            st, s = hub.http_get("/api/status")
            check(s.get("update_run") == "run-b-0002", "GET /api/status: update_run", s)
            body = raw_get("127.0.0.1", PORT, "/api/status")
            check(body.count('"update_run"') == 1, "GET /api/status has one update_run key", body.count('"update_run"'))
            st, rest = hub.http_get("/api/update-status")
            check(rest.get("update_run") == "run-b-0002", "GET /api/update-status: update_run", rest)
            ws2 = WsClient("127.0.0.1", PORT)
            h = (ws2.recv_json(timeout=5) or {}).get("hub", {})
            ws2.close()
            check(h.get("update_run") == "run-b-0002", "a new client's snapshot: update_run", h)

            # through the daemon's own apply: running and the failure update.sh records share an id
            runs = []
            for _ in range(2):
                st, r = hub.http_post("/api/update-apply", {})
                ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "running", 4)
                rid = (ev or {}).get("update_run")
                check(st == 200 and rid and rid not in runs and ev.get("updating") is True,
                      "apply %d: running with a new update_run" % (len(runs) + 1), (st, r, ev))
                check(isinstance(r, dict) and r.get("update_run") == rid,
                      "apply %d: its reply names the same update_run" % (len(runs) + 1), (r, rid))
                runs.append(rid)
                write(log, fail_log)
                write(state, "state=failed\nrun=%s\nsince=1100\n" % rid)
                os.unlink(flag)
                ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "failed", 4)
                check(ev is not None and ev.get("update_run") == rid and ev.get("update_error") == err,
                      "apply %d: failed with the same update_run" % len(runs), ev)

            # idle while the record is still there (a run that never removed its flag ended): the id stays
            write(state, "state=running\nrun=run-c-0003\nsince=1100\n")
            ev = ws_until(ws, lambda m: m.get("type") == "update_state", 4)
            check(ev is not None and ev.get("update_state") == "idle" and ev.get("update_run") == "run-c-0003",
                  "WebSocket event update_state: idle with the update_run of its record", ev)
            write(state, "state=failed\nrun=x;y\nsince=1100\n")
            ev = ws_until(ws, lambda m: m.get("type") == "update_state", 4)
            check(ev is not None and ev.get("update_state") == "failed" and "update_run" not in ev,
                  "a run= that is not a valid id is not reported", ev)
            os.unlink(state)
            ev = ws_until(ws, lambda m: m.get("type") == "update_state", 4)
            check(ev is not None and ev.get("update_state") == "idle" and "update_run" not in ev,
                  "WebSocket event update_state: idle without a record, no update_run", ev)
            ws.close()
            cmd.close()

        print("[-] the role of GET /api/update-status")
        users = {"auth_enabled": True, "users": [
            {"username": "admin", "password": "secret123", "role": "admin"},
            {"username": "guest", "password": "guestpass", "role": "user"}]}
        with HubHarness(port=PORT_AUTH, host="127.0.0.2", env=env, extra_config_files={"users.json": users}) as ahub:
            def basic(u, p):
                return {"Authorization": "Basic " + base64.b64encode(("%s:%s" % (u, p)).encode()).decode()}

            for user, pw in (("guest", "guestpass"), ("admin", "secret123")):
                st, _ = ahub.http_get("/api/update-status", headers=basic(user, pw))
                w = WsClient("127.0.0.2", PORT_AUTH, headers=basic(user, pw))
                w.recv_json(timeout=5)  # snapshot
                w.send_json({"action": "update_status", "msgId": 9})
                r = ws_until(w, lambda m: m.get("msgId") == 9, 3) or {}
                w.close()
                code = 200 if r.get("ok") is True else r.get("code")
                check(code == st, "%s: update_status answers as GET /api/update-status (%s)" % (user, st), r)
                check((user == "guest") == (st == 403), "%s: %s" % (user, "403" if user == "guest" else "200"), st)
    finally:
        broker.close()
        shutil.rmtree(tmp, ignore_errors=True)
    print("\n%s" % ("%d check(s) failed" % failed if failed else "all update state push checks passed"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
