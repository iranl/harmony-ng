#!/usr/bin/env python3
"""
Two activities side by side (docs/API.md 4.4c, #815) on the running daemon; the machine's cases are in
tests/test_orch_beside.c. Here: the setting and its default, "running" in GET /api/activity, get_state and the
activity_state event, the file for hub_rf, a selection, a power off of one and of all, a restart of the daemon,
and nothing of it while the setting is off.
"""

import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 9397
PRONTO = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))["devices"][0]["commands"][0]["raw"]
failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)[:900]))
    if not cond:
        failures.append(name)


def device(i):
    return {"id": i, "name": "Dev" + i, "type": "Television", "powerOnDelay": 0,
            "commands": [{"name": n, "raw": PRONTO, "port": 7} for n in ("PowerOn", "PowerOff")]}


DEVICES = {"devices": [device(i) for i in "1234"]}
ACTS = {"activities": [
    {"id": i, "name": n, "type": "Custom", "deviceIds": d, "startSequence": [], "stopSequence": []}
    for i, n, d in (("30", "Living room", ["1", "2"]), ("31", "Bedroom", ["3"]), ("32", "Both rooms", ["2", "3"]))]}


def settle(hub, timeout=20.0):
    end = time.time() + timeout
    s = {}
    while time.time() < end:
        st, s = hub.http_get("/api/activity")
        if st == 200 and not s.get("busy") and not s.get("sending") and not s.get("queued"):
            return s
        time.sleep(0.05)
    return s


def main():
    tmp = tempfile.mkdtemp(prefix="hng_parallel.")
    cfg = os.path.join(tmp, "config")
    os.makedirs(cfg)
    for name, data in (("devices.json", DEVICES), ("activities.json", ACTS)):
        with open(os.path.join(cfg, name), "w") as f:
            json.dump(data, f)
    shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), os.path.join(cfg, "settings.json"))
    try:
        with HubHarness(port=PORT, config_dir=cfg) as hub:
            st, s = hub.http_get("/api/settings")
            check(st == 200 and s.get("parallel_activities") is False, "the setting is off by default", s)
            check("parallel_activities" in hub.http_get("/api/status")[1].get("capabilities", []), "capability")
            hub.http_post("/api/activity", {"activity": "30"})
            s = settle(hub)
            check(s.get("activity") == "30" and "running" not in s, "off: no running list", s)
            hub.http_post("/api/activity", {"activity": "31"})
            s = settle(hub)
            check(s.get("activity") == "31" and "running" not in s, "off: a switch as always", s)
            st, s = hub.http_post("/api/settings", {"parallel_activities": True})
            check(st == 200 and s.get("parallel_activities") is True, "turned on", s)
            s = settle(hub)
            check(s.get("running") == ["31"], "on: the running list", s)
            hub.http_post("/api/activity", {"activity": "30"})
            s = settle(hub)
            check(s.get("activity") == "30" and s.get("running") == ["30", "31"], "no shared device: both run", s)
            st, a = hub.http_post("/api/activity", {"activity": "31"})
            s = settle(hub)
            check(st == 200 and s.get("running") == ["31", "30"], "a start of the other one selects it", (a, s))
            with_ws = hub.ws()
            with_ws.send_json({"action": "get_state", "msgId": 1})
            r, _ = with_ws.wait_for("activity_state", where=lambda m: m.get("msgId") == 1)
            check(r and r.get("running") == ["31", "30"], "get_state", r)
            hub.http_post("/api/activity", {"activity": "30"})
            r, _ = with_ws.wait_for("activity_state", where=lambda m: m.get("running") == ["30", "31"] and m.get("state") == 2)
            check(r and r.get("activity") == "30", "the event of a selection", r)
            hub.http_post("/api/activity", {"activity": "31"})
            settle(hub)
            with_ws.close()
            hub.restart()
            s = settle(hub)
            check(s.get("running") == ["31", "30"], "both are kept over a restart", s)
            st, p = hub.http_post("/api/activity", {"activity": "30", "dry_run": True})
            check(st == 200 and p.get("steps") == [], "its dry run has no steps", p)
            hub.http_post("/api/poweroff", {})
            s = settle(hub)
            check(s.get("activity") == "30" and s.get("state") == 2 and s.get("running") == ["30"], "a power off ends one", s)
            hub.http_post("/api/activity", {"activity": "31"})
            settle(hub)
            hub.http_post("/api/activity", {"activity": "32"})
            s = settle(hub)
            check(s.get("running") == ["32"], "devices of both: both end", s)
            hub.http_post("/api/poweroff", {})
            s = settle(hub)
            check(s.get("activity") == "-1" and s.get("running") == [], "off", s)
            hub.http_post("/api/activity", {"activity": "30"})
            settle(hub)
            hub.http_post("/api/activity", {"activity": "31"})
            settle(hub)
            hub.http_post("/api/poweroff", {"all": True})
            s = settle(hub)
            check(s.get("activity") == "-1" and s.get("running") == [], "all: both end at once", s)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if failures:
        print("[-] test_parallel_activities: %d failure(s)" % len(failures))
        return 1
    print("[+] test_parallel_activities: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
