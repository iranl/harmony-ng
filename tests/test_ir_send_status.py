#!/usr/bin/env python3
"""
POST /api/ir-send status codes (docs/API.md 5.1; daemon in --dry-run, sends read from its log):
- a device or command the Hub does not have answers 404 "Device not found" / "Command not found",
  as WebSocket send_command acks it, with deviceId and command; /ir/send the same; nothing sent
- a pronto (or code) that is neither Pronto nor a Harmony code answers 400, nothing sent; a real
  Pronto code and a Harmony code still go out
- the routes that answer {"success": true} also carry "ok": true: POST /api/pronto-blast,
  /api/activity, /api/poweroff, /api/activity-cancel, /api/activity/help
"""

import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

PORT = 9131
PRONTO = "0000 006D 0002 0000 0016 0041 0016 0041"
HARMONY = "F9470P0123S0456P0123S9999"

failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + detail))
    if not cond:
        failures.append(name)


def log_since(path, mark):
    return open(path, errors="replace").read()[mark:]


def log_len(path):
    return len(open(path, errors="replace").read())


def ws_ask(ws, req, timeout=5.0):
    ws.send_json(req)
    end = time.time() + timeout
    while time.time() < end:
        m = ws.recv_json(timeout=max(0.1, end - time.time()))
        if m and m.get("type") == "ack" and m.get("msgId") == req.get("msgId"):
            return m
    return None


def wait_state(hub, activity, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        st, s = hub.http_get("/api/activity")
        if isinstance(s, dict) and str(s.get("activity")) == activity and s.get("state") in (0, 2) and not s.get("busy"):
            return True
        time.sleep(0.05)
    return False


def sent(log):
    return "simulated" in log


def main():
    log_dir = tempfile.mkdtemp(prefix="ir_send_status_")
    log_path = os.path.join(log_dir, "hub.log")
    try:
        with HubHarness(port=PORT, log_path=log_path) as hub:
            ws = hub.ws()
            print("[-] an unknown device or command: 404, as the WebSocket answers")
            for path in ("/api/ir-send", "/ir/send"):
                mark = log_len(log_path)
                st, r = hub.http_post(path, {"deviceId": "999", "command": "PowerOn"})
                check(st == 404 and isinstance(r, dict) and r.get("ok") is False and r.get("error") == "Device not found"
                      and r.get("deviceId") == "999" and r.get("command") == "PowerOn",
                      "%s: unknown device: 404 Device not found" % path, "%s %s" % (st, r))
                st, r = hub.http_post(path, {"deviceId": "1", "command": "NoSuchCmd"})
                check(st == 404 and isinstance(r, dict) and r.get("ok") is False and r.get("error") == "Command not found"
                      and r.get("deviceId") == "1" and r.get("command") == "NoSuchCmd",
                      "%s: unknown command: 404 Command not found" % path, "%s %s" % (st, r))
                st, r = hub.http_post(path, {"deviceId": "1", "commandId": "c_nosuch"})
                check(st == 404 and isinstance(r, dict) and r.get("error") == "Command not found",
                      "%s: unknown commandId: 404 Command not found" % path, "%s %s" % (st, r))
                check(not sent(log_since(log_path, mark)), "%s: nothing sent" % path)
            st, r = hub.http_post("/api/ir-send", {"device": "No Such TV", "command": "PowerOn"})
            check(st == 404 and isinstance(r, dict) and r.get("error") == "Device not found",
                  "an unknown device name: 404 Device not found", "%s %s" % (st, r))
            a = ws_ask(ws, {"action": "send_command", "msgId": 1, "deviceId": "999", "command": "PowerOn"})
            b = ws_ask(ws, {"action": "send_command", "msgId": 2, "deviceId": "1", "command": "NoSuchCmd"})
            check(a is not None and a.get("code") == 404 and a.get("error") == "Device not found" and
                  b is not None and b.get("code") == 404 and b.get("error") == "Command not found",
                  "the WebSocket's send_command gives the same codes and texts", "%s %s" % (a, b))
            st, r = hub.http_post("/api/ir-send", {"deviceId": "1", "command": "PowerOn"})
            check(st == 200 and isinstance(r, dict) and r.get("ok") is True, "a known command: 200", "%s %s" % (st, r))
            st, r = hub.http_post("/api/ir-send", {"deviceId": "1", "command": "PowerOn", "value": "abc"})
            check(st == 400, "a value that is not an integer: still 400", "%s %s" % (st, r))
            st, r = hub.http_post("/api/ir-send", {"deviceId": "999", "command": "PowerOn", "value": "abc"})
            check(st == 400, "an unknown device with a value that is not an integer: 400, as the WebSocket", "%s %s" % (st, r))

            print("[-] a code that is neither Pronto nor a Harmony code: 400")
            for body in ({"pronto": "zzzz"}, {"code": "G:NoSuchProtocol:()(0x1):1"}, {"raw": "Fnope"},
                         {"pronto": "0000 006D"}):
                mark = log_len(log_path)
                st, r = hub.http_post("/api/ir-send", body)
                check(st == 400 and isinstance(r, dict) and r.get("ok") is False and
                      r.get("error") == "Code not understood by the IR encoder" and not sent(log_since(log_path, mark)),
                      "%s: 400, nothing sent" % body, "%s %s" % (st, r))
            for body in ({"pronto": PRONTO}, {"raw": HARMONY}):
                mark = log_len(log_path)
                st, r = hub.http_post("/api/ir-send", body)
                check(st == 200 and isinstance(r, dict) and r.get("ok") is True and sent(log_since(log_path, mark)),
                      "%s: still sent" % body, "%s %s" % (st, r))

            print("[-] \"ok\": true next to \"success\": true")
            st, r = hub.http_post("/api/pronto-blast", {"pronto": PRONTO})
            check(st == 200 and r == {"ok": True, "success": True}, "POST /api/pronto-blast", "%s %s" % (st, r))
            st, r = hub.http_post("/api/activity", {"activity": "10"})
            check(st == 200 and r.get("ok") is True and r.get("success") is True and r.get("state") in ("starting", "queued"),
                  "POST /api/activity", "%s %s" % (st, r))
            check(wait_state(hub, "10"), "10 running")
            st, r = hub.http_post("/api/activity/help", {})
            check(st == 200 and r.get("ok") is True and r.get("success") is True and r.get("activity") == "10",
                  "POST /api/activity/help", "%s %s" % (st, r))
            check(wait_state(hub, "10"), "the Help's steps sent")
            a = ws_ask(ws, {"action": "activity_help", "msgId": 3})
            check(a is not None and a.get("ok") is True and "success" not in a, "the activity_help ack keeps its own ok",
                  str(a))
            check(wait_state(hub, "10"), "and the ack's")
            st, r = hub.http_post("/api/poweroff", {})
            check(st == 200 and r.get("ok") is True and r.get("success") is True and r.get("state") in ("stopping", "queued"),
                  "POST /api/poweroff", "%s %s" % (st, r))
            st, r = hub.http_post("/api/activity-cancel", {})
            check(st == 200 and r.get("ok") is True and r.get("success") is True, "POST /api/activity-cancel",
                  "%s %s" % (st, r))
            ws.close()
    finally:
        shutil.rmtree(log_dir, ignore_errors=True)

    if failures:
        print("ir-send status: %d FAILED" % len(failures))
        return 1
    print("all ir-send status checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
