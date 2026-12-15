#!/usr/bin/env python3
"""
The dry runs list a large plan whole: an activity start (POST /api/activity), a power off
(POST /api/poweroff) and a Help re-send (POST /api/activity/help), each with "dry_run".
Before, the plan was printed into a fixed buffer (4096 bytes for a start or power off, 8192 for
Help); a plan past it was cut, did not parse, and the answer listed no step ("steps": [], or no
"preview" for Help) with 200, as if the activity sent nothing. A start of about 40 steps did it.
The daemon runs with --dry-run: nothing is sent.
"""

import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 8968
N = 60  # steps in each sequence (the configuration keeps up to 64)


def cmd(prefix, i, width=60):
    # a long command name (the configuration keeps 63 bytes): 60 such steps make about 13 KB
    return ("%s%02d_" % (prefix, i)).ljust(width, "x")


def config_dir():
    d = tempfile.mkdtemp(prefix="dry_run_size_")
    acts = json.load(open(os.path.join(SAMPLE_CONFIG, "activities.json")))
    acts["activities"].append({
        "id": "20", "name": "Big plan", "type": "Custom", "order": 3, "deviceIds": ["1"],
        "startSequence": [{"type": "Command", "deviceId": "1", "command": cmd("Start", i), "delay": 1}
                          for i in range(N)],
        "stopSequence": [{"type": "Command", "deviceId": "1", "command": cmd("Stop", i), "delay": 1}
                         for i in range(N)]})
    acts["activities"].append({
        "id": "21", "name": "Big start", "type": "Custom", "order": 4, "deviceIds": ["1"],
        "startSequence": [{"type": "Command", "deviceId": "1", "command": cmd("Go", i, 63), "delay": 1}
                          for i in range(64)],
        "stopSequence": []})
    json.dump(acts, open(os.path.join(d, "activities.json"), "w"))
    for name in ("devices.json", "settings.json"):
        shutil.copy(os.path.join(SAMPLE_CONFIG, name), os.path.join(d, name))
    return d


def commands(steps, prefix):
    return [s.get("command") for s in steps or [] if str(s.get("command", "")).startswith(prefix)]


def wait_state(hub, activity, timeout=15.0):
    end = time.time() + timeout
    while time.time() < end:
        st, s = hub.http_get("/api/activity")
        if isinstance(s, dict) and str(s.get("activity")) == activity and s.get("state") in (0, 2) \
                and not s.get("busy") and not s.get("sending"):
            return True
        time.sleep(0.05)
    return False


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + detail))
        if not cond:
            failures.append(name)

    want_start = [cmd("Start", i) for i in range(N)]
    want_stop = [cmd("Stop", i) for i in range(N)]
    cfg = config_dir()
    try:
        with HubHarness(port=PORT, config_dir=cfg) as hub:
            st, r = hub.http_post("/api/activity", {"activity": "20", "dry_run": True})
            steps = r.get("steps") if isinstance(r, dict) else None
            got = commands(steps, "Start")
            check(st == 200 and got == want_start, "start dry run lists all %d sequence steps, in order" % N,
                  "HTTP %s, %d listed" % (st, len(got)))
            check(st == 200 and any(s.get("stepType") == "Switched" for s in steps or []),
                  "start dry run lists the Switched marker after them")
            check(st == 200 and len(json.dumps(r)) > 8192, "the plan is past the old buffers (8192 bytes)",
                  "%d bytes" % len(json.dumps(r)))

            # small plans answer as before: the current activity, no step; an unknown one, the marker
            for act, want in (("-1", []), ("99", ["Activity switched"])):
                st, r = hub.http_post("/api/activity", {"activity": act, "dry_run": True})
                steps = r.get("steps") if isinstance(r, dict) else None
                got = [s.get("description") for s in steps] if isinstance(steps, list) else None
                check(st == 200 and got == want, "dry run to %s answers 200 with %s" % (act, want),
                      "HTTP %s %s" % (st, r))

            st, r = hub.http_post("/api/activity/help", {"activity": "20", "dry_run": True})
            pv = r.get("preview") if isinstance(r, dict) else None
            got = commands(pv.get("steps") if isinstance(pv, dict) else None, "Start")
            check(st == 200 and got == want_start, "Help dry run lists all %d steps" % N,
                  "HTTP %s, preview %s, %d listed" % (st, "present" if pv else "missing", len(got)))

            st, _ = hub.http_post("/api/activity", {"activity": "20"})
            check(st == 200 and wait_state(hub, "20"), "activity 20 runs")
            st, r = hub.http_post("/api/poweroff", {"dry_run": True})
            got = commands(r.get("steps") if isinstance(r, dict) else None, "Stop")
            check(st == 200 and got == want_stop, "power off dry run lists all %d stop steps" % N,
                  "HTTP %s, %d listed" % (st, len(got)))

            # about the largest plan a configuration makes: a switch between two activities, the
            # stop of one (60 steps) and the start of the other (64, the configuration's limit)
            st, r = hub.http_post("/api/activity", {"activity": "21", "dry_run": True})
            steps = r.get("steps") if isinstance(r, dict) else None
            got_stop, got_start = commands(steps, "Stop"), commands(steps, "Go")
            size = len(json.dumps(r, separators=(",", ":")))
            print("    switch 20 -> 21: %d main steps, %d bytes" % (len(steps or []), size))
            check(st == 200 and got_stop == want_stop and got_start == [cmd("Go", i, 63) for i in range(64)],
                  "switch dry run 20 -> 21 lists its %d stop and 64 start steps" % N,
                  "HTTP %s, %d and %d listed" % (st, len(got_stop), len(got_start)))
    finally:
        shutil.rmtree(cfg, ignore_errors=True)

    if failures:
        print("activity dry run size: %d FAILED" % len(failures))
        return 1
    print("all activity dry run size checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
