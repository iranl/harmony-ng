#!/usr/bin/env python3
"""
Test log level API endpoints and persistence.
Verifies GET /api/system-info, POST /system action: "log_level" and action: "debug_logging".
"""

import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness

PORT = 8985
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def main():
    global failed
    print("[-] Testing Log Level API and Persistence")

    with HubHarness(port=PORT) as h:
        # 1. Default log level is 1 ("default")
        st, info = h.http_get("/api/system-info")
        check(st == 200, "GET /api/system-info status 200", f"got {st}")
        check(isinstance(info, dict), "info is dict")
        check(info.get("log_level") == 1, "default log_level is 1", f"got {info.get('log_level')}")
        check(info.get("log_level_name") == "default", "default log_level_name is 'default'", f"got {info.get('log_level_name')}")
        check(info.get("debug_logging") is False, "default debug_logging is False", f"got {info.get('debug_logging')}")

        # 2. Switch to Developer level (2)
        st, resp = h.http_post("/system", {"action": "log_level", "logLevel": 2})
        check(st == 200, "POST /system action log_level status 200", f"got {st}")
        check(isinstance(resp, dict), "resp is dict")
        check(resp.get("ok") is True, "log_level switch ok is True")
        check(resp.get("log_level") == 2, "response log_level is 2", f"got {resp.get('log_level')}")
        check(resp.get("log_level_name") == "developer", "response log_level_name is 'developer'")
        check(resp.get("debug_logging") is False, "response debug_logging is False")

        # Verify persistent file
        cfg_path = os.path.join(h.mock_dir, "data", "harmony", "config", "log_level")
        check(os.path.exists(cfg_path), "log_level file created")
        if os.path.exists(cfg_path):
            with open(cfg_path, "r") as f:
                val = f.read().strip()
            check(val == "2", "log_level file contains '2'", f"got '{val}'")

        dbg_conf = os.path.join(h.mock_dir, "data", "harmony", "debug_logging.conf")
        check(not os.path.exists(dbg_conf), "debug_logging.conf not present at level 2")

        # 3. Switch to Debug level (3)
        st, resp = h.http_post("/system", {"action": "log_level", "logLevel": 3})
        check(st == 200, "POST /system action log_level 3 status 200", f"got {st}")
        check(resp.get("log_level") == 3, "response log_level is 3")
        check(resp.get("log_level_name") == "debug", "response log_level_name is 'debug'")
        check(resp.get("debug_logging") is True, "response debug_logging is True")
        check(os.path.exists(dbg_conf), "debug_logging.conf created at level 3")

        # 4. Backward compatible action: "debug_logging" turning it off (drops to default 1)
        st, resp = h.http_post("/system", {"action": "debug_logging", "debugLogging": False})
        check(st == 200, "POST /system action debug_logging false status 200", f"got {st}")
        check(resp.get("log_level") == 1, "response log_level is 1 after debug_logging=false")
        check(resp.get("debug_logging") is False, "response debug_logging is False after debug_logging=false")
        check(not os.path.exists(dbg_conf), "debug_logging.conf unlinked after debug_logging=false")

        # 5. GET /api/system-info reflects current state
        st, info = h.http_get("/api/system-info")
        check(info.get("log_level") == 1, "GET /api/system-info confirms log_level 1")

        # 6. The names the API returns are accepted
        st, resp = h.http_post("/system", {"action": "log_level", "logLevel": "developer"})
        check(st == 200 and resp.get("log_level") == 2, "logLevel 'developer' sets 2", f"got {st} {resp}")

        # 7. Values outside 0..3 are refused and change nothing
        for bad in ("abc", 9, -1, 1.5, "4"):
            st, resp = h.http_post("/system", {"action": "log_level", "logLevel": bad})
            check(st == 400, f"logLevel {bad!r} refused with 400", f"got {st} {resp}")
        st, info = h.http_get("/api/system-info")
        check(info.get("log_level") == 2, "refused values left level 2", f"got {info.get('log_level')}")

        # 8. No value is a read
        st, resp = h.http_post("/system", {"action": "log_level"})
        check(st == 200 and resp.get("log_level") == 2 and "rf_applied" not in resp, "no value reads the level", f"got {st} {resp}")
        with open(cfg_path) as f:
            check(f.read().strip() == "2", "no value left the file at 2")

        # 9. Right after a cut, /api/logs gives the end of <log>.1 (what init.sh kept), then the
        #    live file. The daemon reads /tmp/harmony-network.log itself (not under the mock root):
        #    whatever is there is put back afterwards.
        live, old = "/tmp/harmony-network.log", "/tmp/harmony-network.log.1"
        saved = {}
        for p in (live, old):
            if os.path.exists(p):
                with open(p, "rb") as f:
                    saved[p] = f.read()
        try:
            with open(old, "w") as f:
                f.write("x" * 20000 + "\nOLD-TAIL-LINE\n")
            with open(live, "w") as f:
                f.write("log capped\nNEW-LINE\n")
            st, resp = h.http_get("/api/logs?source=network")
            logs = resp.get("logs", "") if isinstance(resp, dict) else ""
            check(st == 200 and "OLD-TAIL-LINE" in logs and "NEW-LINE" in logs, "/api/logs reads <log>.1 after a cut",
                  f"got {st} {len(logs)} bytes")
            check(logs.find("OLD-TAIL-LINE") < logs.find("NEW-LINE"), "old lines come before new ones")
            check(len(logs) == 12288, "/api/logs gives 12 KB in all", f"got {len(logs)}")
        finally:
            for p in (live, old):
                if p in saved:
                    with open(p, "wb") as f:
                        f.write(saved[p])
                elif os.path.exists(p):
                    os.unlink(p)

    if failed:
        print("[-] %d checks failed" % failed)
        sys.exit(1)
    print("[+] All log level API checks passed!")


if __name__ == "__main__":
    main()
