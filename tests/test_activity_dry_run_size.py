#!/usr/bin/env python3
"""
The dry runs list a large plan whole: an activity start (POST /api/activity), a power off
(POST /api/poweroff) and a Help re-send (POST /api/activity/help), each with "dry_run".
Before, the plan was printed into a fixed buffer (4096 bytes for a start or power off, 8192 for
Help); a plan past it was cut, did not parse, and the answer listed no step ("steps": [], or no
"preview" for Help) with 200, as if the activity sent nothing. A start of about 40 steps did it.
A plan that cannot be listed answers 500, never an empty one:
- one past the buffer (a daemon built with a small PLAN_JSON_MAX): "The plan is too large to list";
- one whose steps or buffer cannot be allocated (an LD_PRELOAD shim fails the large allocations):
  "Could not build the plan". A start or power off dry run answered 200 with "steps": [] when the
  activity inventory could not be allocated.
While a transition runs, the start and power off dry runs answer 409.
The daemon runs with --dry-run: nothing is sent.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import BUILD_DIR, HubHarness, MOCK_LIB, SAMPLE_CONFIG, build_hub_daemon_test, \
    build_mock_lib  # noqa: E402

PORT = 8968
PORT_SMALL = 8969   # the daemon built with an 8192-byte plan buffer
PORT_NOMEM = 8966   # the daemon whose large allocations fail on demand
SMALL_BIN = os.path.join(BUILD_DIR, "hub_daemon_test_plan8k")
SHIM = os.path.join(BUILD_DIR, "libfail_large_alloc.so")
N = 60  # steps in each sequence (the configuration keeps up to 64)
TOO_LARGE = "The plan is too large to list"
NO_PLAN = "Could not build the plan"

# Fails malloc and calloc of FAIL_ALLOC_MIN bytes or more while the file FAIL_ALLOC_FLAG exists
# (glibc's own entry points behind it, no dlsym)
SHIM_SRC = r"""
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>
extern void *__libc_malloc(size_t);
extern void *__libc_calloc(size_t, size_t);
static int fail(size_t n) {
    const char *min = getenv("FAIL_ALLOC_MIN"), *flag = getenv("FAIL_ALLOC_FLAG");
    return min && flag && n >= (size_t)strtoul(min, NULL, 10) && access(flag, F_OK) == 0;
}
void *malloc(size_t n) { if (fail(n)) { errno = ENOMEM; return NULL; } return __libc_malloc(n); }
void *calloc(size_t a, size_t b) { if (fail(a * b)) { errno = ENOMEM; return NULL; } return __libc_calloc(a, b); }
"""
# On x86-64 the activity inventory of a plan build is about 900 KB and the plan buffer
# (PLAN_JSON_MAX) 409856 bytes: 600000 fails only the first, 400000 the buffer first
INVENTORY_ONLY = 600000
PLAN_BUFFER = 400000


def cmd(prefix, i, width=60):
    # a long command name (a plan step keeps 63 bytes of it): 60 such steps make about 13 KB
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
    # a start that stays busy for a while: the dry runs meanwhile answer 409
    acts["activities"].append({
        "id": "22", "name": "Slow start", "type": "Custom", "order": 5, "deviceIds": ["1"],
        "startSequence": [{"type": "Delay", "delay": 10000}], "stopSequence": []})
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


def error_of(r):
    return r.get("error") if isinstance(r, dict) else r


def build_shim():
    build_mock_lib()
    src = os.path.join(BUILD_DIR, "fail_large_alloc.c")
    with open(src, "w") as f:
        f.write(SHIM_SRC)
    subprocess.check_call(["gcc", "-Wall", "-O2", "-fPIC", "-shared", "-o", SHIM, src])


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

            # a dry run is not queued: while a transition runs, 409
            st, _ = hub.http_post("/api/activity", {"activity": "22"})
            st_a, r_a = hub.http_post("/api/activity", {"activity": "21", "dry_run": True})
            st_p, r_p = hub.http_post("/api/poweroff", {"dry_run": True})
            hub.http_post("/api/activity-cancel", {})
            check(st == 200 and st_a == 409 and error_of(r_a) == "Interlock busy",
                  "start dry run while a transition runs: 409 Interlock busy", "HTTP %s %s" % (st_a, r_a))
            check(st == 200 and st_p == 409 and error_of(r_p) == "busy",
                  "power off dry run while a transition runs: 409 busy", "HTTP %s %s" % (st_p, r_p))

        # a plan past the buffer: 500, not an empty plan (a daemon built with 8192 bytes)
        build_hub_daemon_test(extra_cflags=["-DPLAN_JSON_MAX=8192"], out=SMALL_BIN)
        with HubHarness(port=PORT_SMALL, hub_bin=SMALL_BIN, config_dir=cfg) as hub:
            st, r = hub.http_post("/api/activity", {"activity": "-1", "dry_run": True})
            check(st == 200 and isinstance(r, dict) and r.get("steps") == [],
                  "8192-byte buffer: a small plan still answers 200", "HTTP %s %s" % (st, r))
            st, r = hub.http_post("/api/activity", {"activity": "20", "dry_run": True})
            check(st == 500 and error_of(r) == TOO_LARGE, "8192-byte buffer: start dry run 500 (%s)" % TOO_LARGE,
                  "HTTP %s %s" % (st, str(r)[:200]))
            st, r = hub.http_post("/api/activity/help", {"activity": "20", "dry_run": True})
            check(st == 500 and error_of(r) == TOO_LARGE, "8192-byte buffer: Help dry run 500",
                  "HTTP %s %s" % (st, str(r)[:200]))
            st, _ = hub.http_post("/api/activity", {"activity": "20"})
            check(st == 200 and wait_state(hub, "20"), "8192-byte buffer: activity 20 runs")
            st, r = hub.http_post("/api/poweroff", {"dry_run": True})
            check(st == 500 and error_of(r) == TOO_LARGE, "8192-byte buffer: power off dry run 500",
                  "HTTP %s %s" % (st, str(r)[:200]))

        # no memory for the plan: 500, not an empty plan
        build_shim()
        flag = os.path.join(cfg, "fail_alloc")
        cases = ((INVENTORY_ONLY, "the activity inventory", "Could not build the activity's commands"),
                 (PLAN_BUFFER, "the plan buffer", "out of memory"))
        for min_size, what, help_err in cases:
            env = {"LD_PRELOAD": MOCK_LIB + ":" + SHIM, "FAIL_ALLOC_MIN": str(min_size), "FAIL_ALLOC_FLAG": flag}
            with HubHarness(port=PORT_NOMEM, config_dir=cfg, env=env) as hub:
                st, _ = hub.http_post("/api/activity", {"activity": "10"})
                running = st == 200 and wait_state(hub, "10")
                open(flag, "w").close()
                try:
                    st_a, r_a = hub.http_post("/api/activity", {"activity": "20", "dry_run": True})
                    st_p, r_p = hub.http_post("/api/poweroff", {"dry_run": True})
                    st_h, r_h = hub.http_post("/api/activity/help", {"activity": "20", "dry_run": True})
                    if min_size == INVENTORY_ONLY:
                        st_s, r_s = hub.http_post("/api/activity", {"activity": "20"})
                finally:
                    os.unlink(flag)
                if min_size == INVENTORY_ONLY:
                    check(st_s == 500 and error_of(r_s) == "Could not build the transition",
                          "no memory for %s: a start is a 500, not the 404 of an unknown activity" % what,
                          "HTTP %s %s" % (st_s, r_s))
                st_ok, r_ok = hub.http_post("/api/activity", {"activity": "20", "dry_run": True})
                check(running and st_a == 500 and error_of(r_a) == NO_PLAN,
                      "no memory for %s: start dry run 500 (%s)" % (what, NO_PLAN), "HTTP %s %s" % (st_a, r_a))
                check(running and st_p == 500 and error_of(r_p) == NO_PLAN,
                      "no memory for %s: power off dry run 500" % what, "HTTP %s %s" % (st_p, r_p))
                check(st_h == 500 and error_of(r_h) == help_err,
                      "no memory for %s: Help dry run 500 (%s)" % (what, help_err), "HTTP %s %s" % (st_h, r_h))
                check(st_ok == 200 and commands(r_ok.get("steps"), "Start") == want_start,
                      "with memory again the start dry run lists its plan", "HTTP %s" % st_ok)
    finally:
        shutil.rmtree(cfg, ignore_errors=True)

    if failures:
        print("activity dry run size: %d FAILED" % len(failures))
        return 1
    print("all activity dry run size checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
