#!/usr/bin/env python3
"""
One import or export at a time (http_api_backup.c). The slot is held until the answer is sent
(test_request_body_limit.py checks that a second export while one is still sending gets 409), and
it is freed only after the answer and the close. A client that sends its next import or export as
soon as it has the answer could find the slot still taken by the request it had just been
answered (seen in CI: test_import_slot_map.py got 409 "Another import or export is running" on a
sequential import). A request that finds the slot taken now waits up to 1 s for it.

The test widens the window after the answer (HARMONY_TEST_BACKUP_DONE_DELAY_MS, test build only)
and sends each next request right after the previous answer: all must be answered, none with 409.
"""

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, build_hub_daemon_test, build_mock_lib  # noqa: E402

PORT = 9614
DELAY_MS = 300
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def main():
    print("[-] Backup import/export: a request sent right after an answer is not refused")
    build_mock_lib()
    build_hub_daemon_test()
    env = {"HARMONY_TEST_BACKUP_DONE_DELAY_MS": str(DELAY_MS)}
    with HubHarness(port=PORT, env=env) as hub:
        t0 = time.monotonic()
        st, bundle = hub.http_get("/export/bundle", timeout=10)
        answered = time.monotonic() - t0
        check(st == 200 and isinstance(bundle, dict), "first export answered", repr(st))
        check(answered < DELAY_MS / 1000.0, "the answer does not wait for the end of the request",
              "%.2f s" % answered)

        st, r = hub.http_get("/export/bundle", timeout=10)
        check(st == 200, "export right after an export is not refused", "%r %r" % (st, r))

        st, r = hub.http_get("/export/rf_slot_map", timeout=10)
        check(st in (200, 404), "single-target export right after an export is not refused",
              "%r %r" % (st, r))

        st, r = hub.http_get("/export/no_such_target", timeout=10)
        check(st == 404, "unknown target answered 404, not 409", "%r %r" % (st, r))

        st, r = hub.http_post("/import", {"target": "rf_slot_map", "payload": "banana"}, timeout=10)
        check(st == 400, "refused import right after an export answered 400, not 409", "%r %r" % (st, r))

        st, r = hub.http_get("/export/bundle", timeout=10)
        check(st == 200, "export right after a refused import is not refused", "%r %r" % (st, r))

    print("[%s] backup busy release: %d failed" % ("+" if failed == 0 else "-", failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
