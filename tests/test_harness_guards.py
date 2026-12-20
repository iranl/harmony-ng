#!/usr/bin/env python3
"""
Guards of tests/hub_harness.py.

 1  HubHarness.start() refuses a port another process already answers on. Before, the new
    daemon failed to bind and exited, the other process answered GET /health, and the test ran
    against the wrong daemon (wrong configuration, wrong mock root) without noticing.
 2  build_hub_daemon_test() rebuilds when the compile command changed (other flags), not only
    when a source is newer: a binary left by a coverage or sanitizer build must not stand in for
    the plain one. The compiler is replaced by a stub here, so nothing is built.
 3  WsClient.recv_frame() keeps a frame that came in two parts across a timeout (ws_server.c
    sends the rest of a frame on a later main-loop pass). Before, the timed-out call took the
    header and the next call read payload bytes as a header.
 4  WsClient.drain() returns an event the server queued before it answered drain's own ping,
    even when the server pauses longer than the quiet gap; the ping's answer is never returned.
    Before, a 0.3 s pause ended the drain and the event landed in the next read.
 5  HubHarness.stop() kills a process the daemon started in its own session (plugins call
    setsid()), and start() waits longer than 5 s for a slow daemon. A Python stand-in daemon.
 6  mock_mqtt: subscribe() returns after the SUBACK (a publish right after it is delivered even
    when the broker thread is slow); wait_hub_ready() waits for CONNECT, the /cmd SUBSCRIBE and
    "online" of a client that connected after the mark.
 7  wait_helpers.py (wait_for, wait_stable, wait_log, LogFollower.wait) and wait_until.h
    (WAIT_UNTIL, WAIT_STABLE, wait_until) wait for the condition and give up at the deadline.
"""

import base64
import hashlib
import json
import socket
import struct
import subprocess
import time

import http.server
import os
import socketserver
import sys
import tempfile
import threading
import types

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hub_harness  # noqa: E402
import mock_mqtt  # noqa: E402
import wait_helpers  # noqa: E402

PORT = 9265
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


class Healthy(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = b'{"status":"ok"}'
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def test_port_in_use():
    print("[-] 1  a port answered by another process is refused")
    socketserver.TCPServer.allow_reuse_address = True
    srv = socketserver.TCPServer(("127.0.0.1", PORT), Healthy)
    th = threading.Thread(target=srv.serve_forever, daemon=True)
    th.start()
    hub = hub_harness.HubHarness(port=PORT)
    try:
        try:
            hub.start()
            started = True
        except RuntimeError as e:
            started = False
            print("    start() refused: %s" % e)
        check(not started, "start() does not run the test against another process")
    finally:
        hub.stop()
        srv.shutdown()
        srv.server_close()


def test_rebuild_on_flags():
    print("[-] 2  a binary built with other flags is rebuilt")
    calls = []

    def fake_run(cmd, capture_output=True, text=True):
        calls.append(list(cmd))
        out = cmd[cmd.index("-o") + 1]
        with open(out, "w") as f:
            f.write("stub")
        return types.SimpleNamespace(returncode=0, stderr="", stdout="")

    real_run = hub_harness.subprocess.run
    hub_harness.subprocess.run = fake_run
    tmp = tempfile.mkdtemp(prefix="harness_guard_")
    out = os.path.join(tmp, "hub_daemon_test")
    try:
        hub_harness.build_hub_daemon_test(out=out, extra_cflags=["--coverage"])
        check(len(calls) == 1, "first build compiles", str(len(calls)))
        hub_harness.build_hub_daemon_test(out=out, extra_cflags=["--coverage"])
        check(len(calls) == 1, "same command, nothing newer: binary reused", str(len(calls)))
        hub_harness.build_hub_daemon_test(out=out)
        check(len(calls) == 2, "other flags: rebuilt", str(len(calls)))
    finally:
        hub_harness.subprocess.run = real_run
        for name in os.listdir(tmp):
            os.unlink(os.path.join(tmp, name))
        os.rmdir(tmp)


WS_GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def ws_text(obj):
    data = json.dumps(obj).encode()
    return bytes([0x81, 126]) + struct.pack("!H", len(data)) + data if len(data) >= 126 else bytes([0x81, len(data)]) + data


def fake_ws_server(script):
    """A one-client WebSocket server on a free port that runs script(conn) after the upgrade.
    Returns (port, thread)."""
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)

    def run():
        c, _ = srv.accept()
        req = b""
        while b"\r\n\r\n" not in req:
            req += c.recv(4096)
        key = [ln.split(b":", 1)[1].strip() for ln in req.split(b"\r\n") if ln.lower().startswith(b"sec-websocket-key")][0]
        c.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                  b"Sec-WebSocket-Accept: " + base64.b64encode(hashlib.sha1(key + WS_GUID).digest()) + b"\r\n\r\n")
        try:
            script(c)
        finally:
            c.close()
            srv.close()

    th = threading.Thread(target=run, daemon=True)
    th.start()
    return srv.getsockname()[1], th


def read_client_json(c, timeout):
    c.settimeout(timeout)
    try:
        h = c.recv(2)
        ln = h[1] & 0x7F
        if ln == 126:
            ln = struct.unpack("!H", c.recv(2))[0]
        mask = c.recv(4)
        data = b""
        while len(data) < ln:
            data += c.recv(ln - len(data))
        return json.loads(bytes(b ^ mask[i % 4] for i, b in enumerate(data)))
    except (OSError, ValueError, IndexError):
        return None


def test_split_frame():
    print("[-] 3  a frame that arrives in two parts survives a timeout between them")

    def script(c):
        fr = ws_text({"type": "big", "pad": "x" * 280})
        c.sendall(fr[:3])
        time.sleep(0.5)
        c.sendall(fr[3:])
        time.sleep(1.0)

    port, th = fake_ws_server(script)
    ws = hub_harness.WsClient("127.0.0.1", port)
    first = ws.recv_frame(0.2)
    try:
        msg = ws.recv_json(2.0)
    except ConnectionError as e:
        msg = "raised %r" % e
    check(first is None, "the read in the middle of the frame times out", repr(first))
    check(isinstance(msg, dict) and msg.get("type") == "big", "the next read gets the whole frame", str(msg)[:80])
    ws.close()
    th.join(3)


def test_drain_sentinel():
    print("[-] 4  drain() waits for the answer to its own ping")

    def script(c):
        time.sleep(0.6)  # a main loop paused longer than the quiet gap, an event already due
        c.sendall(ws_text({"type": "late_event"}))
        req = read_client_json(c, 2.0)
        if req and req.get("action") == "ping":
            c.sendall(ws_text({"type": "pong", "msgId": req.get("msgId")}))
        time.sleep(1.0)

    port, th = fake_ws_server(script)
    ws = hub_harness.WsClient("127.0.0.1", port)
    got = [m.get("type") for m in ws.drain(0.3)]
    nxt = ws.recv_json(0.5)
    check(got == ["late_event"], "drain() returns the event queued before its ping's answer", str(got))
    check(nxt is None, "nothing left for the next read (no event, no pong)", str(nxt))
    ws.close()
    th.join(3)
    # a ping answer that comes after drain() gave up is dropped by the later reads
    late = {}

    def script2(c):
        req = read_client_json(c, 2.0)
        late["req"] = req
        time.sleep(0.5)
        c.sendall(ws_text({"type": "pong", "msgId": (req or {}).get("msgId")}))
        c.sendall(ws_text({"type": "after"}))
        time.sleep(1.0)

    port, th = fake_ws_server(script2)
    ws = hub_harness.WsClient("127.0.0.1", port)
    ws.drain(0.1, sentinel_timeout=0.2)
    nxt = ws.recv_json(2.0)
    check(isinstance(nxt, dict) and nxt.get("type") == "after", "a late answer to drain's ping is not returned", str(nxt))
    ws.close()
    th.join(3)


FAKE_HUB = r'''
import http.server, os, subprocess, sys, time
port = int(sys.argv[sys.argv.index("--port") + 1])
child = subprocess.Popen(["sleep", "300"], start_new_session=True)
open(os.environ["FAKE_HUB_CHILD"], "w").write(str(child.pid))
time.sleep(float(os.environ["FAKE_HUB_DELAY"]))
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Length", "2")
        self.end_headers()
        self.wfile.write(b"{}")
    def log_message(self, *a):
        pass
http.server.HTTPServer(("127.0.0.1", port), H).serve_forever()
'''


def test_stop_kills_tree():
    print("[-] 5  start() waits for a slow daemon, stop() kills what it started")
    tmp = tempfile.mkdtemp(prefix="harness_guard_")
    fake = os.path.join(tmp, "fake_hub")
    with open(fake, "w") as f:
        f.write("#!%s\n%s" % (sys.executable, FAKE_HUB))
    os.chmod(fake, 0o755)
    childf = os.path.join(tmp, "child")
    real_mock, real_fetch = hub_harness.build_mock_lib, hub_harness.build_hub_fetch_test
    hub_harness.build_mock_lib = lambda *a, **k: None
    hub_harness.build_hub_fetch_test = lambda *a, **k: "/bin/true"
    child = None
    try:
        hub = hub_harness.HubHarness(port=PORT, hub_bin=fake, env={"LD_PRELOAD": "", "FAKE_HUB_DELAY": "6",
                                                                  "FAKE_HUB_CHILD": childf})
        t0 = time.monotonic()
        try:
            hub.start()
            started = True
        except RuntimeError as e:
            started = False
            print("    %s" % str(e).splitlines()[0])
        check(started, "a daemon that answers after 6 s is waited for (%.1f s)" % (time.monotonic() - t0))
        child = int(open(childf).read())
        hub.stop()
        time.sleep(0.2)
        try:
            with open("/proc/%d/stat" % child) as f:
                gone = f.read().rsplit(") ", 1)[1][0] == "Z"
        except OSError:
            gone = True
        check(gone, "a child of the daemon in its own session is killed by stop()")
    finally:
        hub_harness.build_mock_lib, hub_harness.build_hub_fetch_test = real_mock, real_fetch
        if child:
            try:
                os.kill(child, 9)
            except OSError:
                pass
        for name in os.listdir(tmp):
            os.unlink(os.path.join(tmp, name))
        os.rmdir(tmp)


def test_mqtt_waits():
    print("[-] 6  mock_mqtt: subscribe() waits for its SUBACK, wait_hub_ready()")
    real = mock_mqtt._Client._subscribe

    def slow(self, data):
        time.sleep(0.3)  # the broker thread of this client gets the CPU late
        real(self, data)

    mock_mqtt._Client._subscribe = slow
    b = mock_mqtt.MockBroker()
    try:
        sub = mock_mqtt.MockClient("127.0.0.1", b.port, "sub")
        pub = mock_mqtt.MockClient("127.0.0.1", b.port, "pub")
        sub.subscribe("x/live")
        pub.publish("x/live", "1", qos=1)
        check(sub.wait_for("x/live", 1.0) is not None, "a publish right after subscribe() is delivered")
        mock_mqtt._Client._subscribe = real
        mark = b.event_mark()
        check(b.wait_hub_ready(mark, timeout=0.3) is None, "wait_hub_ready: nothing connected after the mark: None")
        hub = mock_mqtt.MockClient("127.0.0.1", b.port, "fake-hub")
        hub.subscribe("base/cmd")
        check(b.wait_hub_ready(mark, timeout=0.3) is None, "subscribed but no online yet: None")
        hub.publish("base/status", "online", retain=True, qos=1)
        check(b.wait_hub_ready(mark, timeout=2) == "fake-hub", "connect, /cmd subscribe and online: the client id")
        check(b.wait_hub_ready(b.event_mark(), timeout=0.2) is None, "a later mark ignores that connection")
        for c in (sub, pub, hub):
            c.close()
    finally:
        mock_mqtt._Client._subscribe = real
        b.close()


C_PROBE = r'''
#include <pthread.h>
#include <stdio.h>
#include "wait_until.h"
static volatile int s_n;
static void *bump(void *a) { (void)a; for (int i = 0; i < 5; i++) { usleep(30000); s_n++; } return NULL; }
static bool at3(void *a) { (void)a; return s_n >= 3; }
int main(void) {
    pthread_t t;
    pthread_create(&t, NULL, bump, NULL);
    long long t0 = wait_until_now_ms();
    int ok = WAIT_UNTIL(s_n >= 2, 2000);
    int cb = wait_until(at3, NULL, 2000);
    long long n = WAIT_STABLE(s_n, 100, 2000);
    long long t1 = wait_until_now_ms();
    int no = WAIT_UNTIL(s_n > 100, 150);
    long long t2 = wait_until_now_ms();
    pthread_join(t, NULL);
    printf("%d %d %lld %lld %d %lld\n", ok, cb, n, t1 - t0, no, t2 - t1);
    return 0;
}
'''


def test_waits():
    print("[-] 7  wait_helpers.py and wait_until.h")
    box = []
    threading.Timer(0.1, lambda: box.append(1)).start()
    t0 = time.monotonic()
    check(wait_helpers.wait_for(lambda: box, 2) == [1], "wait_for: the true value once it holds")
    check(time.monotonic() - t0 < 1.0, "wait_for: returns as soon as it holds")
    t0 = time.monotonic()
    check(wait_helpers.wait_for(lambda: 0, 0.2) == 0 and time.monotonic() - t0 >= 0.2, "wait_for: the false value at the deadline")
    cnt = []

    def grow():
        for _ in range(4):
            time.sleep(0.05)
            cnt.append(1)

    threading.Thread(target=grow).start()
    check(wait_helpers.wait_stable(lambda: len(cnt), quiet=0.2, timeout=3) == 4, "wait_stable: the count once it stopped growing")
    tmp = tempfile.mkdtemp(prefix="harness_guard_")
    path = os.path.join(tmp, "log")
    with open(path, "w") as f:
        f.write("old [x] line\n")
    mark = wait_helpers.log_mark(path)
    follower = wait_helpers.LogFollower(path)
    follower.start()

    def write():
        time.sleep(0.1)
        with open(path, "a") as f:
            f.write("new [x] line\n")

    threading.Thread(target=write).start()
    m = wait_helpers.wait_log(path, "[x] line", 2, since=mark)
    check(m is not None and m.string[m.start() - 4:m.start()] == "new ", "wait_log: plain text after the mark", repr(m))
    check(wait_helpers.wait_log(path, "[x] line", 0.1, since=mark, count=2) is None, "wait_log: None at the deadline")
    hit = follower.wait(wait_helpers.re.compile(r"new \[(\w)\]"), 2)
    check(hit is not None and hit[2].group(1) == "x", "LogFollower.wait: the line and the match", repr(hit))
    follower.stop()
    os.unlink(path)
    exe = os.path.join(tmp, "wait_until_probe")
    src = exe + ".c"
    with open(src, "w") as f:
        f.write(C_PROBE)
    res = subprocess.run(["gcc", "-Wall", "-Werror", "-O2", "-I" + hub_harness.TESTS_DIR, "-o", exe, src, "-lpthread"],
                         capture_output=True, text=True)
    check(res.returncode == 0, "wait_until.h compiles without warnings", res.stderr[-300:])
    if res.returncode == 0:
        out = subprocess.run([exe], capture_output=True, text=True, timeout=10).stdout.split()
        ok, cb, n, took, no, waited = (int(x) for x in out)
        check(ok == 1 and cb == 1, "WAIT_UNTIL and wait_until: true once the other thread got there", out)
        check(n == 5 and took < 1500, "WAIT_STABLE: the final count", out)
        check(no == 0 and 150 <= waited < 1000, "WAIT_UNTIL: 0 at the deadline", out)
        os.unlink(exe)
    os.unlink(src)
    os.rmdir(tmp)


def main():
    test_port_in_use()
    test_rebuild_on_flags()
    test_split_frame()
    test_drain_sentinel()
    test_stop_kills_tree()
    test_mqtt_waits()
    test_waits()
    if failed:
        print("[-] %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] harness guards: all checks passed")


if __name__ == "__main__":
    main()
