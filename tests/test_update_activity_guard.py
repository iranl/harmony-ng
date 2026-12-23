#!/usr/bin/env python3
"""
A software update must not reboot the Hub in the middle of an activity switch (as agreed in #220):
- POST /api/update-apply while a switch runs answers 409 with status "activity_switch" and the
  orchestrator fields (busy, sending, queued), and starts nothing
- the same over the WebSocket command channel (update_apply): an ack with code 409, the error and
  the status, busy, sending, queued fields
- a request queued behind the commands of a device-power job keeps the refusal
- between the end of those commands and the start of the request queued behind them, the Hub never
  looks idle: GET /api/activity never says not busy, not sending, nothing queued while it is still
  in the slow activity, and an update is refused there. The queue used to empty before the next
  switch was busy, and a client could take that moment for the end (CI, 2026-11-28: the test saw
  "idle", then the update met the queued power off). The test build widens that hand-off by
  0.3 s (HARMONY_TEST_HANDOFF_DELAY_MS) so the readers below land in it.
- once the switch has completed, the update starts (200, status "applying"; the test build never
  runs the updater)
The daemon runs with --dry-run on a private mock root (port 9200); the start sequence of the test
activity has a 2.5 s delay.
"""

import json
import os
import shutil
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 9200
failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + detail))
    if not cond:
        failures.append(name)


def config_dir():
    d = tempfile.mkdtemp(prefix="upd_guard_")
    acts = json.load(open(os.path.join(SAMPLE_CONFIG, "activities.json")))
    acts["activities"].append({
        "id": "12", "name": "Slow", "type": "Custom", "order": 3,
        "startSequence": [
            {"type": "Command", "deviceId": "1", "command": "PowerOn"},
            {"type": "Delay", "delay": 2500},
            {"type": "Command", "deviceId": "1", "command": "InputHdmi1"},
        ],
        "stopSequence": [{"type": "Command", "deviceId": "1", "command": "PowerOff"}],
    })
    json.dump(acts, open(os.path.join(d, "activities.json"), "w"))
    # a device whose power sequence takes 1.5 s: a switch asked meanwhile waits behind it
    devs = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))
    tv = next(x for x in devs["devices"] if x["id"] == "1")
    devs["devices"].append(dict(tv, id="20", name="Projector", powerOnDelay=0, powerOnSequence=[
        {"type": "Command", "deviceId": "20", "command": "PowerOn"},
        {"type": "Delay", "delay": 1500},
        {"type": "Command", "deviceId": "20", "command": "InputHdmi1"}]))
    json.dump(devs, open(os.path.join(d, "devices.json"), "w"))
    for name in ("settings.json", "remote_slot1_map.json"):
        src = os.path.join(SAMPLE_CONFIG, name)
        if os.path.exists(src):
            shutil.copy(src, os.path.join(d, name))
    return d


def wait_idle(hub, timeout=15.0):
    end = time.time() + timeout
    while time.time() < end:
        st, body = hub.http_get("/api/activity")
        if isinstance(body, dict) and not body.get("busy") and not body.get("sending") and body.get("queued") is None:
            return body
        time.sleep(0.1)
    return None


def watch_handoff(hub, timeout=15.0):
    """Reads GET /api/activity and asks for an update, as fast as possible, until the power off
    queued behind the slow activity has completed (timeout seconds at most). Returns (idle
    readings while still in the slow activity, updates accepted before the power off completed,
    completed)."""
    idle_in_slow, early_updates = [], []
    done = threading.Event()
    end = time.time() + timeout

    def poll_state():
        while not done.is_set() and time.time() < end:
            try:
                st, b = hub.http_get("/api/activity")
            except Exception:
                continue
            if not isinstance(b, dict):
                continue
            quiet = not b.get("busy") and not b.get("sending") and b.get("queued") is None
            if quiet and b.get("activity") == "-1":
                done.set()
            elif quiet:
                idle_in_slow.append(b)

    def poll_update():
        while not done.is_set() and time.time() < end:
            try:
                st, b = hub.http_post("/api/update-apply", {})
                if st == 200:
                    # accepted: too early unless the power off had completed (it is still running
                    # or just starting when the update came in the gap)
                    _, after = hub.http_get("/api/activity")
                    if not isinstance(after, dict) or after.get("busy") or after.get("activity") != "-1":
                        early_updates.append(after)
            except Exception:
                pass
            time.sleep(0.01)

    threads = [threading.Thread(target=poll_state, daemon=True), threading.Thread(target=poll_update, daemon=True)]
    for t in threads:
        t.start()
    for t in threads:
        t.join(timeout + 5)
    return idle_in_slow, early_updates, done.is_set()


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
    cfg = config_dir()
    log_path = os.path.join(cfg, "hub.log")
    try:
        with HubHarness(port=PORT, config_dir=cfg, log_path=log_path,
                        env={"HARMONY_TEST_HANDOFF_DELAY_MS": "300"}) as hub:
            print("[-] update while idle is allowed (baseline)")
            check(wait_idle(hub) is not None, "idle at start")

            print("[-] update during an activity switch")
            st, r = hub.http_post("/api/activity", {"activity": "12"})
            check(st == 200, "start of the slow activity accepted", "%s %s" % (st, r))
            time.sleep(0.3)
            st, r = hub.http_post("/api/update-apply", {})
            check(st == 409, "POST /api/update-apply: 409", "%s %s" % (st, r))
            check(isinstance(r, dict) and r.get("ok") is False and r.get("status") == "activity_switch"
                  and r.get("busy") is True and "error" in r, "reply names the activity switch", str(r))

            ws = hub.ws()
            ws.recv_json(timeout=5)  # snapshot
            ws.send_json({"action": "update_apply", "msgId": 51})
            ack = ws_until(ws, lambda m: m.get("msgId") == 51, 3)
            check(ack is not None and ack.get("ok") is False and ack.get("code") == 409
                  and "activity switch" in (ack.get("error") or ""), "command channel update_apply: 409", str(ack))
            check(ack is not None and ack.get("status") == "activity_switch" and ack.get("busy") is True
                  and "sending" in ack and "queued" in ack, "the ack carries status, busy, sending, queued", str(ack))

            print("[-] update while a request is queued")
            check(wait_idle(hub) is not None, "the switch has completed")
            st, r = hub.http_post("/api/device-power", {"device": "20", "power": "on"})
            check(st == 200 and isinstance(r, dict) and r.get("state") == "started", "device 20 powers on", str(r))
            st, r = hub.http_post("/api/poweroff", {})
            check(st == 200 and isinstance(r, dict) and r.get("state") == "queued", "power off queued", str(r))
            st, r = hub.http_post("/api/update-apply", {})
            check(st == 409 and isinstance(r, dict) and r.get("queued") == "-1",
                  "refused while a request is queued, queued id in the reply", "%s %s" % (st, r))

            print("[-] hand-off to the queued power off")
            idle_in_slow, early_updates, done = watch_handoff(hub)
            check(done, "device job and queued power off completed")
            check(not idle_in_slow, "never idle while still in the slow activity",
                  "%d reading(s), first %s" % (len(idle_in_slow), idle_in_slow[:1]))
            check(not early_updates, "no update accepted before the queued power off ran",
                  "%d accepted" % len(early_updates))

            print("[-] after the switch")
            check(wait_idle(hub) is not None, "idle")
            st, r = hub.http_post("/api/update-apply", {})
            check(st == 200 and isinstance(r, dict) and r.get("status") == "applying", "update starts once idle",
                  "%s %s" % (st, r))
            ws.send_json({"action": "update_apply", "msgId": 52})
            ack = ws_until(ws, lambda m: m.get("msgId") == 52, 3)
            check(ack is not None and ack.get("ok") is True, "command channel update_apply once idle", str(ack))
            ws.close()
    finally:
        shutil.rmtree(cfg, ignore_errors=True)

    if failures:
        print("FAILED: %d check(s)" % len(failures))
        sys.exit(1)
    print("All update guard checks passed")


if __name__ == "__main__":
    main()
