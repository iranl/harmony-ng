#!/usr/bin/env python3
"""What the update check found, for clients that do not poll, and the setting of the Hub's own
check (port 9158).

- the setting auto_update_check: true by default in GET /api/settings, stored by POST
  /api/settings (settings.json), read back;
- GET /api/update-status and the hub object (WebSocket snapshot "hub") carry update_available,
  remote_version and last_check (null until a check got an answer since the Hub started);
- a check records its time in RAM (the last-check file, never the flash): last_check in
  GET /api/update-status, pushed in an update_state event;
- a new latest version found by a check pushes an update_state event with update_available and
  remote_version, as an install state does;
- a channel change forgets last_check (null), keeping the time of the last try;
- a check while the last install failed (issue #917) leaves it failed: it starts no install,
  writes no updating flag and no apply log.

The test build never runs the updater: the check reads the stored result (latest_version).
The scheduling itself is tests/test_ota_autocheck.c.
"""

import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, WsClient, build_mock_lib  # noqa: E402

PORT = 9158
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, str(detail)[:400]))


def write(path, text):
    tmp = path + ".tmp"
    with open(tmp, "w") as f:
        f.write(text)
    os.replace(tmp, path)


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


def main():
    build_mock_lib()
    tmp = tempfile.mkdtemp(prefix="hub_autocheck_")
    last_check = os.path.join(tmp, "update_last_check")
    state = os.path.join(tmp, "hub_update.state")
    flag = os.path.join(tmp, "hub_updating.flag")
    log = os.path.join(tmp, "update_apply.log")
    env = {"HARMONY_TEST_LAST_CHECK": last_check, "HARMONY_TEST_UPDATE_STATE": state,
           "HARMONY_TEST_UPDATING_FLAG": flag, "HARMONY_TEST_UPDATE_LOG": log,
           "HARMONY_TEST_UPTIME_FILE": os.path.join(tmp, "uptime"),
           "HARMONY_TEST_UPDATE_CHANNEL": os.path.join(tmp, "update_channel"),
           "HARMONY_TEST_UPDATE_CONF": os.path.join(tmp, "update_state.conf")}
    write(env["HARMONY_TEST_UPTIME_FILE"], "1000.50 0.0\n")
    try:
        with HubHarness(port=PORT, env=env) as hub:
            print("[1] The setting")
            st, s = hub.http_get("/api/settings")
            check(st == 200 and s.get("auto_update_check") is True, "auto_update_check is on by default", s)
            st, s = hub.http_post("/api/settings", {"auto_update_check": False})
            check(st == 200 and s.get("auto_update_check") is False, "turned off: the reply says so", s)
            with open(os.path.join(hub.data_dir, "config", "settings.json")) as f:
                check(json.load(f).get("auto_update_check") is False, "stored in settings.json")
            st, s = hub.http_get("/api/settings")
            check(s.get("auto_update_check") is False, "read back off", s)
            st, s = hub.http_post("/api/settings", {"hub_name": "Kitchen"})
            check(s.get("auto_update_check") is False, "another setting leaves it as it is", s)
            hub.http_post("/api/settings", {"auto_update_check": True})

            print("[2] Before any check")
            st, u = hub.http_get("/api/update-status")
            check(st == 200 and u.get("last_check", 0) is None and u.get("update_available") is False,
                  "update-status: last_check null, nothing offered", u)
            ws = WsClient("127.0.0.1", PORT)
            snap = ws_until(ws, lambda m: m.get("type") == "snapshot", 5) or {}
            h = snap.get("hub", {})
            check(h.get("update_available") is False and "remote_version" in h and h.get("last_check", 0) is None,
                  "snapshot hub: update_available, remote_version, last_check null", h)

            print("[3] A check records its time in RAM and pushes it")
            before = int(time.time())
            st, c = hub.http_post("/api/update-check", {})
            check(st == 200 and c.get("ok") is True, "the check answers", c)
            st, u = hub.http_get("/api/update-status")
            lc = u.get("last_check")
            check(isinstance(lc, (int, float)) and before - 1 <= lc <= time.time() + 1, "update-status: last_check now", u)
            with open(last_check) as f:
                rec = f.read()
            check("try_up=1000\n" in rec and ("ok_at=%d\n" % lc) in rec, "the record: uptime and time of the check", rec)
            ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("last_check") == lc, 5)
            check(ev is not None and ev.get("update_state") == "idle", "pushed: update_state event with last_check", ev)
            check(not os.path.exists(os.path.join(hub.data_dir, "update_last_check")), "nothing on the flash for it")

            # state_watch reads the record every second: a reader that opened it before a check still
            # reads it whole, because a check replaces the file and never cuts it
            with open(last_check) as held:
                write(env["HARMONY_TEST_UPTIME_FILE"], "2000.50 0.0\n")
                hub.http_post("/api/update-check", {})
                check(held.read() == rec, "a check replaces the record, never rewrites it in place")
            with open(last_check) as f:
                check("try_up=2000\n" in f.read(), "the new record is in place")
            check(sorted(n for n in os.listdir(tmp) if n.startswith("update_last_check")) == ["update_last_check"],
                  "no temporary file left", os.listdir(tmp))
            write(env["HARMONY_TEST_UPTIME_FILE"], "1000.50 0.0\n")
            hub.http_post("/api/update-check", {})

            print("[4] A new release found is pushed")
            write(os.path.join(hub.data_dir, "latest_version"), "99.0.0\n")
            ev = ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_available") is True, 5)
            check(ev is not None and ev.get("remote_version") == "99.0.0", "pushed: update_available and remote_version", ev)
            st, u = hub.http_get("/api/update-status")
            check(u.get("update_available") is True and u.get("remote_version") == "99.0.0", "update-status agrees", u)

            print("[5] A channel change forgets the last check")
            st, r = hub.http_post("/api/update-channel", {"channel": "beta"})
            check(st == 200, "channel set to beta", r)
            st, u = hub.http_get("/api/update-status")
            check(u.get("last_check", 0) is None and u.get("update_available") is False,
                  "update-status: last_check null, nothing offered", u)
            with open(last_check) as f:
                check("try_up=1000\n" in f.read(), "the hour since the last check still counts")

            print("[6] A check after a failed install starts nothing")
            write(state, "state=failed\nrun=run-917\nsince=900\n")
            write(log, "[-] Not enough room on /data\n")
            ws_until(ws, lambda m: m.get("type") == "update_state" and m.get("update_state") == "failed", 5)
            st, c = hub.http_post("/api/update-check", {})
            time.sleep(1.5)
            st, u = hub.http_get("/api/update-status")
            check(u.get("update_state") == "failed" and u.get("update_run") == "run-917" and u.get("updating") is False,
                  "still failed, same run, not updating", u)
            check(not os.path.exists(flag), "no updating flag written")
            with open(log) as f:
                check(f.read() == "[-] Not enough room on /data\n", "the apply log untouched")
            ws.close()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("[+] all passed" if not failed else "[-] %d failed" % failed)
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
