#!/usr/bin/env python3
"""
The role table of docs/API.md 11.5 against the running hub_daemon, for every route the sources and
docs/openapi.yaml name and every method: without credentials each guarded route answers 401, and
the "user" role gets 403 on exactly the methods and paths the table does not list. The same for
the WebSocket actions of 11.5. The raw RF frame and the Wi-Fi scan, both admin only, are also
asked for as an admin: the frame reaches hub_rf whole, an operator's never does. A new route is covered without a change here; one an operator may
use needs its entry in the table.
Clients bind to 127.0.0.2 (not trusted as loopback). Port 9204, private mock roots.
"""

import base64
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HTTP_TIMEOUT_S, REPO_ROOT, HubHarness, _http  # noqa: E402
from test_backup_bundle_all import FakeHubRf  # noqa: E402

PORT = 9204
HOST = "127.0.0.2"
METHODS = ("GET", "HEAD", "POST", "PUT", "DELETE")
GUARDED_PREFIXES = ("/api/", "/ir/", "/bt/", "/export/")
GUARDED = {"/import", "/wifi", "/ethernet", "/system", "/mqtt"}
OPEN = {("GET", "/api/auth/providers"), ("GET", "/api/auth/oidc/login"), ("GET", "/api/auth/oidc/callback"),
        ("POST", "/api/auth/oidc/handoff")}   # and /api/auth/token, whatever the method
USERS = {"auth_enabled": True, "users": [
    {"username": "owner", "password": "pw-owner", "role": "admin"},
    {"username": "operator", "password": "pw-operator", "role": "user"}]}
OPERATOR = {"Authorization": "Basic " + base64.b64encode(b"operator:pw-operator").decode()}
ADMIN = {"Authorization": "Basic " + base64.b64encode(b"owner:pw-owner").decode()}

WS_ALLOWED = {
    "ping", "get_state", "get_snapshot", "send_command", "ir_send", "cancel_commands", "start_activity",
    "stop_activity", "power_off", "cancel_activity", "reset_interlock", "device_power", "activity_help_fix",
    "activity_step_answer",
    "activity_help_list", "bt_key", "bt_text", "bt_mouse", "ir_raw", "activity_key", "favorite",
    "get_sleep_timer", "sleep_timer", "restart_activity"}
WS_REFUSED = {
    "ir_capture", "rf_wake", "rf_sleep", "sync", "update_check", "update_apply", "update_channel",
    "update_status", "activity_help", "activity_help_answer", "device_state"}
# The Home Assistant integration's own actions, refused by their handlers (12.1)
WS_BRIDGE = {"ha_catalog", "ha_command_result"}

failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + detail))
    if not cond:
        failures.append(name)


def read(*parts):
    with open(os.path.join(REPO_ROOT, *parts), encoding="utf-8") as f:
        return f.read()


def role_table():
    """[(methods, path)] of the "user" role; a path ending in / stands for everything under it"""
    section = read("docs", "API.md").split("### 11.5 ", 1)[1].split("\n### ", 1)[0]
    entries = []
    for methods, paths in re.findall(r"^\s*\| (`[A-Z`, ]+) \| (.*) \|$", section, re.M):
        for path, note in re.findall(r"`(/[^`]+)`(?: \(`(GET)` only\))?", paths):
            entries.append(({note} if note else set(re.findall("[A-Z]+", methods)), path.replace("...", "")))
    return entries


def allowed(table, method, path):
    return any(method in methods and (path == p or (p.endswith("/") and path.startswith(p)))
               for methods, p in table)


def routes():
    found = set()
    for src in glob.glob(os.path.join(REPO_ROOT, "payload", "source", "http*.c")):
        found.update(re.findall(r'strcmp\((?:clean_)?path, "(/[^"]+)"', read(src)))
    found.update(re.findall(r'route_is\(buf, "[A-Z]+ ([^"]+)"', read("payload", "source", "rf_api.c")))
    found.update(re.sub(r"\{[^}]+\}", "x", p) for p in re.findall(r"^  (/[^:]*):$", read("docs", "openapi.yaml"), re.M))
    return sorted(p for p in found if (p.startswith(GUARDED_PREFIXES) or p in GUARDED)
                  and p != "/api/auth/token" and not p.startswith("/api/test/"))


def run_rest(hub):
    table, paths = role_table(), routes()
    check(len(table) > 40 and len(paths) > 150, "table and routes read", "%d entries, %d routes" % (len(table), len(paths)))
    unknown = [p for _, p in table if not p.endswith("/") and p.startswith("/api/") and p not in paths
               and p not in ("/api/bt-key", "/api/bt-text")]
    check(not unknown, "every route of the table exists", str(unknown))
    anonymous, too_much, too_little = [], [], []
    for path in paths:
        for method in METHODS:
            if (method, path) in OPEN:
                continue
            body = None if method in ("GET", "HEAD") else b"{}"
            what = method + " " + path
            st, _ = _http(HOST, PORT, method, path, body, {}, HTTP_TIMEOUT_S)
            if st != 401:
                anonymous.append("%s: %s" % (what, st))
            st, _ = _http(HOST, PORT, method, path, body, OPERATOR, HTTP_TIMEOUT_S)
            if allowed(table, method, path):
                if st in (0, 401, 403):
                    too_little.append("%s: %s" % (what, st))
            elif st != 403:
                too_much.append("%s: %s" % (what, st))
    check(not anonymous, "401 without credentials on every guarded route", str(anonymous))
    check(not too_much, "403 for an operator on every route the table does not list", str(too_much))
    check(not too_little, "an operator may use every route of the table", str(too_little))


def run_ws(hub):
    known = set(re.findall(r'strcmp\(action, "([a-z_]+)"', read("payload", "source", "hub_cmd.c")))
    listed = WS_ALLOWED | WS_REFUSED | WS_BRIDGE
    check(known == listed, "every WebSocket action has its role here", str(sorted(known ^ listed)))
    ws = hub.ws(headers=OPERATOR)
    wrong = []
    for n, action in enumerate(sorted(WS_ALLOWED | WS_REFUSED), 1):
        ws.send_json({"action": action, "msgId": n})
        reply = ws.recv_json(timeout=5)
        while reply is not None and reply.get("msgId") != n:
            reply = ws.recv_json(timeout=5)
        refused = "Admin access required" in str(reply)
        if reply is None or refused != (action in WS_REFUSED):
            wrong.append("%s: %s" % (action, str(reply)[:120]))
    ws.close()
    check(not wrong, "an operator's WebSocket actions", str(wrong))


def run_admin(hub):
    # no wpa_supplicant on ath0 here: the scan fails
    reply = hub.http_get("/api/wifi-scan", headers=ADMIN)
    check(reply == (200, {"ok": True, "networks": []}), "an admin's Wi-Fi scan that fails: no networks", str(reply))

    rf = FakeHubRf()
    if rf.srv is None:
        print("  SKIP raw RF frame through hub_daemon (port 8092 in use)")
        return
    path = "/api/rf/send?hex=" + "5a" * 64  # the longest frame
    refused, _ = hub.http_get(path, headers=OPERATOR)
    check(refused == 403 and not rf.lines, "an operator's raw RF frame stops at hub_daemon", str((refused, rf.lines)))
    hub.http_get(path, headers=ADMIN)
    check(rf.lines == ["GET %s HTTP/1.1" % path], "an admin's raw RF frame reaches hub_rf whole", str(rf.lines))
    rf.close()


def main():
    print("[-] Roles per route and WebSocket action (docs/API.md 11.5)")
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS}) as hub:
        run_rest(hub)
        run_ws(hub)
        run_admin(hub)
        check(hub.http_get("/health")[0] == 200, "hub_daemon still answers")
    if failures:
        print("[!] %d failure(s): %s" % (len(failures), ", ".join(failures)))
        return 1
    print("[+] test_route_roles: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
