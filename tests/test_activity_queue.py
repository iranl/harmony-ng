#!/usr/bin/env python3
"""
Activity requests while a transition runs are not refused (orchestrator):
- a power off asked during a start takes over at once (200, state "stopping"): the steps of the
  start not sent yet are dropped, the device it had powered on is powered off, the Hub ends idle
- a start asked during a start takes over the same way; a request for the transition's own target
  changes nothing
- behind the commands of a device-power job a request waits (state "queued"): GET /api/activity
  shows it, a later request replaces it (start 10, then power off: the Hub ends idle and 10 never
  starts), and one for the activity the Hub is in drops it
- an unknown activity is a 404 "Activity not found" (REST, and the WebSocket's start_activity),
  nothing sent or queued, and what runs or waits stays
- the WebSocket command channel answers with the same states (and names the action it was called by)
- the activity_state event carries the queued id: one event when the power off is queued, none for
  the same request again, queued null from the event of the stop on
- the starting event says sending true, the last event of a transition says sending false (also in
  the snapshot), and a queued request that cannot start (deleted meanwhile) is dropped with an event
The daemon runs with --dry-run; the test activity has a 4 s delay in its start and 1.5 s in its
stop, so the requests "during the start" or "during the power off" have seconds of room.
"""

import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 8982


def config_dir():
    d = tempfile.mkdtemp(prefix="act_queue_")
    acts = json.load(open(os.path.join(SAMPLE_CONFIG, "activities.json")))
    acts["activities"].append({
        "id": "12", "name": "Slow", "type": "Custom", "order": 3,
        "startSequence": [
            {"type": "Command", "deviceId": "1", "command": "PowerOn"},
            {"type": "Delay", "delay": 4000},
            {"type": "Command", "deviceId": "1", "command": "InputHdmi1"},
        ],
        "stopSequence": [{"type": "Delay", "delay": 1500},
                         {"type": "Command", "deviceId": "1", "command": "PowerOff"}],
    })
    json.dump(acts, open(os.path.join(d, "activities.json"), "w"))
    # a device whose power sequence takes 1.5 s: an activity asked meanwhile waits behind it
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


def state_of(hub):
    st, body = hub.http_get("/api/activity")
    return body if isinstance(body, dict) else {}


def wait_for(hub, pred, timeout=15.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        s = state_of(hub)
        if pred(s):
            return s
        time.sleep(0.1)
    return None


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + detail))
        if not cond:
            failures.append(name)

    cfg = config_dir()
    log_path = os.path.join(cfg, "hub.log")
    try:
        with HubHarness(port=PORT, config_dir=cfg, log_path=log_path) as hub:
            print("[-] power off during a start")
            ev = hub.ws()
            snap = ev.recv_json(5)  # snapshot
            check(snap is not None and snap.get("type") == "snapshot" and "queued" in snap.get("activity_state", {}),
                  "the snapshot's activity_state has the queued field", str(snap)[:200])
            st, r = hub.http_post("/api/activity", {"activity": "12"})
            check(st == 200 and r.get("state") == "starting", "start 12 accepted", "%s %s" % (st, r))
            m, seen = ev.wait_for("activity_state", 5, lambda m: m.get("stateName") == "starting")
            check(m is not None and m.get("queued") is None, "activity_state starting, queued null", str(m))
            time.sleep(0.3)
            st, r = hub.http_post("/api/poweroff", {})
            check(st == 200 and r.get("state") == "stopping", "power off during the start: 200, stopping", "%s %s" % (st, r))
            m, seen = ev.wait_for("activity_state", 5)
            check(m is not None and m.get("stateName") == "stopping" and m.get("activity") == "-1"
                  and m.get("queued") is None and m.get("busy") is True,
                  "activity_state event at once: stopping, nothing queued", str(m))
            st, r = hub.http_post("/api/poweroff", {})
            check(st == 200 and r.get("state") == "stopping", "asking again: still stopping", "%s %s" % (st, r))
            t0 = time.monotonic()
            s = wait_for(hub, lambda s: str(s.get("activity")) == "-1" and s.get("state") == 0 and not s.get("busy"))
            check(s is not None and time.monotonic() - t0 < 3.5, "idle, without the 4 s wait of the start", str(state_of(hub)))
            m, seen = ev.wait_for("activity_state", 5, lambda m: m.get("stateName") == "idle" and m.get("sending") is False)
            names = [(x.get("stateName"), x.get("queued")) for x in seen if x.get("type") == "activity_state"]
            check(m is not None and "running" not in [n for n, _ in names] and all(q is None for _, q in names),
                  "never running, never queued", str(names))
            log = open(log_path, errors="replace").read()
            check("Starting: InputHdmi1" not in log, "the start's last step is not sent")
            check("Power off Living Room TV" in log, "the TV the start had powered on is powered off", log[-600:])

            print("[-] a start during a start")
            st, r = hub.http_post("/api/activity", {"activity": "12"})
            time.sleep(0.3)
            st, r = hub.http_post("/api/activity", {"activity": "999"})
            check(st == 404 and state_of(hub).get("busy") is True, "an unknown activity during the start: 404, the start goes on",
                  "%s %s %s" % (st, r, state_of(hub)))
            st, r = hub.http_post("/api/activity", {"activity": "12"})
            check(st == 200 and r.get("state") == "starting", "the transition's own target: starting", "%s %s" % (st, r))
            mark = len(open(log_path, errors="replace").read())
            st, r = hub.http_post("/api/activity", {"activity": "10"})
            check(st == 200 and r.get("state") == "starting", "start 10 during the start of 12: starting", "%s %s" % (st, r))
            s = wait_for(hub, lambda s: str(s.get("activity")) == "10" and s.get("state") == 2 and s.get("sending") is False)
            log = open(log_path, errors="replace").read()[mark:]
            check(s is not None and "10 takes over the switch to 12" in log, "10 running", "%s %s" % (state_of(hub), log[-300:]))
            steps = [ln for ln in log.splitlines() if "Orch step" in ln]
            check(not [ln for ln in steps if "Power" in ln], "the TV both use, powered on by the start of 12, is left alone", str(steps))

            print("[-] a request behind a device-power job")

            def job():
                st, r = hub.http_post("/api/device-power", {"device": "20", "power": "on"})
                check(st == 200 and r.get("state") == "started", "device 20 powers on (1.5 s)", "%s %s" % (st, r))

            ev.drain(0.3)
            job()
            st, r = hub.http_post("/api/activity", {"activity": "12"})
            check(st == 200 and r.get("state") == "queued", "start 12 behind the job: 200, queued", "%s %s" % (st, r))
            st, r = hub.http_post("/api/poweroff", {})
            s = state_of(hub)
            check(st == 200 and r.get("state") == "queued" and s.get("queued") == "-1" and s.get("busy") is False
                  and s.get("sending") is True, "power off replaces the queued 12", "%s %s" % (r, s))
            st, r = hub.http_post("/api/poweroff", {})
            check(st == 200 and r.get("state") == "queued", "asking again: still queued")
            st, r = hub.http_post("/api/activity", {"activity": "999"})
            check(st == 404 and state_of(hub).get("queued") == "-1",
                  "an unknown activity: 404, the queue keeps the power off", "%s %s %s" % (st, r, state_of(hub)))
            s = wait_for(hub, lambda s: str(s.get("activity")) == "-1" and s.get("state") == 0 and not s.get("busy")
                         and s.get("sending") is False)
            check(s is not None and s.get("queued") is None, "the queued power off ran: idle, queue empty", str(state_of(hub)))
            m, seen = ev.wait_for("activity_state", 5, lambda m: m.get("stateName") == "idle")
            names = [(x.get("stateName"), x.get("activity"), x.get("queued")) for x in seen if x.get("type") == "activity_state"]
            queued = [n for n in names if n[2] is not None]
            check(m is not None and queued == [("running", "10", "12"), ("running", "10", "-1")]
                  and names.index(("running", "10", "-1")) < names.index(("stopping", "10", None)),
                  "one event per queued request, none for the repeated one, queued null from stopping on", str(names))
            ev.close()

            st, r = hub.http_post("/api/activity", {"activity": "12"})
            s = wait_for(hub, lambda s: str(s.get("activity")) == "12" and s.get("state") == 2 and s.get("sending") is False)
            check(s is not None, "12 running", str(state_of(hub)))
            job()
            st, r = hub.http_post("/api/activity", {"activity": "10"})
            check(state_of(hub).get("queued") == "10", "start 10 queued behind the job", str(state_of(hub)))
            st, r = hub.http_post("/api/activity", {"activity": "12"})
            check(st == 200 and r.get("state") == "starting" and state_of(hub).get("queued") is None,
                  "asking for the activity the Hub is in drops the queue", "%s %s %s" % (st, r, state_of(hub)))
            check(wait_for(hub, lambda s: s.get("sending") is False) is not None, "the job ends")
            time.sleep(0.5)
            check(str(state_of(hub).get("activity")) == "12", "and 12 stays running (no stale request)")

            print("[-] an unknown activity with no transition running")
            before, mark = state_of(hub), len(open(log_path, errors="replace").read())
            ws = hub.ws()
            ws.recv_json(5)  # snapshot
            for path, body in (("/api/activity", {"activity": "999"}), ("/api/activity-start", {"id": 999})):
                st, r = hub.http_post(path, body)
                check(st == 404 and r == {"ok": False, "error": "Activity not found"},
                      "%s %s: 404 Activity not found" % (path, body), "%s %s" % (st, r))
            ws.send_json({"action": "start_activity", "activity": "999", "msgId": 6})
            m, _ = ws.wait_for("ack", 5)
            check(m is not None and m.get("ok") is False and m.get("code") == 404 and m.get("error") == "Activity not found",
                  "start_activity: the same code and text", str(m))
            log = open(log_path, errors="replace").read()[mark:]
            check(state_of(hub) == before and "simulated" not in log, "the state is unchanged and nothing was sent",
                  "%s %s" % (state_of(hub), log[-300:]))

            print("[-] WebSocket command channel")
            ws.send_json({"action": "power_off", "msgId": 7})
            m, _ = ws.wait_for("ack", 5)
            check(m is not None and m.get("ok") is True and m.get("state") == "stopping" and m.get("action") == "power_off",
                  "power_off while 12 runs: stopping, ack names the action", str(m))
            ws.send_json({"action": "start_activity", "activity": "10", "msgId": 8})
            m, _ = ws.wait_for("ack", 5)
            check(m is not None and m.get("ok") is True and m.get("state") == "starting", "start_activity during the power off: ok, starting", str(m))
            s = wait_for(hub, lambda s: str(s.get("activity")) == "10" and s.get("state") == 2 and not s.get("busy"))
            check(s is not None, "the start takes over from the power off (10 running)", str(state_of(hub)))
            ws.close()

            print("[-] the sending flag and the queued id of the last activity_state event")
            ev = hub.ws()
            ev.recv_json(5)  # snapshot
            st, r = hub.http_post("/api/activity", {"activity": "12"})
            m, seen = ev.wait_for("activity_state", 15, lambda m: m.get("stateName") == "running" and m.get("activity") == "12"
                                  and m.get("sending") is False)
            states = [(x.get("stateName"), x.get("activity"), x.get("sending")) for x in seen if x.get("type") == "activity_state"]
            check(m is not None, "an event 'running, sending false' ends the start of 12", str(states))
            starting = [x for x in seen if x.get("type") == "activity_state" and x.get("stateName") == "starting"]
            check(len(starting) > 0 and all(x.get("sending") is True for x in starting),
                  "the starting event says sending true (its steps are queued)", str(states))
            snap_ws = hub.ws()
            snap = snap_ws.recv_json(5)
            snap_ws.close()
            check(snap is not None and snap.get("activity_state", {}).get("sending") is False,
                  "the snapshot after the transition says sending false", str(snap.get("activity_state") if snap else snap))
            st, r = hub.http_post("/api/poweroff", {})
            check(wait_for(hub, lambda s: str(s.get("activity")) == "-1" and s.get("state") == 0 and not s.get("busy")) is not None,
                  "power off before the queue case")
            ev.drain(0.5)
            job()
            st, r = hub.http_post("/api/activity", {"activity": "11"})
            check(st == 200 and r.get("state") == "queued", "start 11 behind a device-power job: queued", "%s %s" % (st, r))
            st, r = hub.http_post("/api/activity-delete", {"id": "11"})
            check(st == 200 and r.get("ok") is True, "activity 11 deleted while it is queued", "%s %s" % (st, r))
            s = wait_for(hub, lambda s: str(s.get("activity")) == "-1" and s.get("state") == 0 and not s.get("busy")
                         and s.get("sending") is False and s.get("queued", "") is None, 20)
            check(s is not None, "still idle, the dropped request is not queued", str(state_of(hub)))
            time.sleep(0.3)
            last = [x for x in ev.drain(0.5) if x.get("type") == "activity_state"]
            seen_states = [(x.get("stateName"), x.get("queued"), x.get("sending")) for x in last]
            check(len(last) > 0 and last[-1].get("queued") is None and last[-1].get("sending") is False,
                  "the last event drops the queued id that could not start and says sending false", str(seen_states))
            ev.close()

        log = open(log_path, errors="replace").read()
        check("requested while device 20 is being powered" in log and "starting the queued request" in log, "the queue is logged")
    finally:
        shutil.rmtree(cfg, ignore_errors=True)

    if failures:
        print("activity queue: %d FAILED" % len(failures))
        return 1
    print("all activity queue checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
