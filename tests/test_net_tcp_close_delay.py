#!/usr/bin/env python3
"""
A TCP device's close delay (tcpCloseDelayMs, net_device.h, net_action.c; harmony-ng#884): some
receivers drop a command when the connection closes right after it.

Test daemon with dry run off, local TCP servers that time the gap between the command's bytes
and the Hub's close:

- device-save keeps tcpCloseDelayMs (1 to 1000), stores none for 0, refuses -1, 1001, 2.5 and a
  string (400), and keeps it in a combined device's "tcp" connection;
- without it the Hub closes at once; with 400 a silent device's connection stays open about
  400 ms; with 1000 a device that answers at once is closed as soon as it answers;
- the held connection does not hold up the queue: another device's command goes out at once, and a
  burst of presses for the device goes over one connection, closed that long after the last;
- a TLS TCP device ignores it (plain TCP only).
"""

import os
import shutil
import socket
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

PORT = 9705


class GapServer:
    """Times each connection: from the last bytes to the Hub's close. reply: answer the first bytes."""

    def __init__(self, reply=b""):
        self.sock = socket.socket()
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(4)
        self.port = self.sock.getsockname()[1]
        self.reply = reply
        self.gaps = []   # (bytes received, seconds from them to the close)
        threading.Thread(target=self._run, daemon=True).start()

    def _run(self):
        while True:
            try:
                c, _ = self.sock.accept()
            except OSError:
                return
            c.settimeout(5)
            data, last = b"", None
            try:
                while True:
                    chunk = c.recv(4096)
                    if not chunk:
                        break
                    if last is None and self.reply:
                        c.sendall(self.reply)
                    last = time.monotonic()
                    data += chunk
            except OSError:
                pass
            self.gaps.append((data, time.monotonic() - last if last is not None else None))
            c.close()

    def wait(self, n, timeout=10.0):
        end = time.time() + timeout
        while len(self.gaps) < n and time.time() < end:
            time.sleep(0.02)
        return self.gaps[n - 1] if len(self.gaps) >= n else (None, None)


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)))
        if not cond:
            failures.append(name)

    silent, answers, burst = GapServer(), GapServer(reply=b"\xfd"), GapServer()
    tmp = tempfile.mkdtemp(prefix="net_close_delay_")
    log = os.path.join(tmp, "hub.log")
    env = {"HARMONY_TEST_NET_LOOPBACK_PORTS": "%d,%d,%d" % (silent.port, answers.port, burst.port)}
    print("[-] TCP close delay")
    try:
        with HubHarness(port=PORT, log_path=log, env=env) as hub:
            post = hub.http_post
            check(post("/api/settings", {"dry_run": False})[0] == 200, "dry run off")

            def dev(dev_id):
                st, r = hub.http_get("/api/devices")
                return next((d for d in r.get("devices", []) if d.get("id") == dev_id), None)

            def save(dev_id, port, **extra):
                body = {"id": dev_id, "name": "Receiver " + dev_id, "type": "TCP", "netHost": "127.0.0.1",
                        "netPort": port, "netTimeoutMs": 2000, "isPowerAlwaysOn": True,
                        "commands": [{"name": "Mute", "tcpPayload": "02 04 A0 53 00 01 08", "tcpFormat": "hex"}]}
                body.update(extra)
                return post("/api/device-save", body)

            def send(server, dev_id, n):
                st, _ = post("/api/ir-send", {"deviceId": dev_id, "command": "Mute"}, timeout=5)
                return st, server.wait(n)

            # the field: kept, 0 not stored, bad values refused
            st, r = save("70", silent.port, tcpCloseDelayMs=400)
            check(st == 200 and (dev("70") or {}).get("tcpCloseDelayMs") == 400, "400 is kept", (st, r, dev("70")))
            st, _ = save("71", silent.port, tcpCloseDelayMs=0)
            check(st == 200 and "tcpCloseDelayMs" not in (dev("71") or {}), "0 is not stored", dev("71"))
            for bad in (-1, 1001, 2.5, "500"):
                st, _ = save("72", silent.port, tcpCloseDelayMs=bad)
                check(st == 400, "400 for tcpCloseDelayMs %r" % (bad,), st)
            st, _ = post("/api/device-save", {"id": "70", "type": "TCP", "tcpCloseDelayMs": 1000})
            check(st == 200 and (dev("70") or {}).get("tcpCloseDelayMs") == 1000, "a save of the field alone",
                  dev("70"))
            st, _ = post("/api/device-save", {"id": "70", "type": "TCP", "tcpCloseDelayMs": 400})

            # no delay: closed at once
            st, (data, gap) = send(silent, "71", 1)
            check(st == 200 and data == bytes.fromhex("02 04 A0 53 00 01 08"), "the bytes arrive", (st, data))
            check(gap is not None and gap < 0.2, "without a delay: closed at once", gap)

            # 400 ms, the device never answers: open about that long
            st, (data, gap) = send(silent, "70", 2)
            check(gap is not None and 0.35 <= gap < 1.0, "a silent device: open about 400 ms", gap)

            # 1000 ms, the device answers at once: closed on the answer
            st, _ = save("73", answers.port, tcpCloseDelayMs=1000)
            st, (data, gap) = send(answers, "73", 1)
            check(gap is not None and gap < 0.5, "a device that answers: closed on the answer", gap)

            # the held connection does not hold up the queue: another device's command right behind it
            # goes out at once (the worker used to wait the full second first; 0.8 s leaves room for
            # the request and a slow runner)
            st, _ = save("76", burst.port, tcpCloseDelayMs=1000)
            mute = bytes.fromhex("02 04 A0 53 00 01 08")
            st, _ = post("/api/ir-send", {"deviceId": "76", "command": "Mute"}, timeout=5)
            t0 = time.monotonic()
            st, (data, gap) = send(silent, "71", 3)
            check(st == 200 and data == mute and time.monotonic() - t0 < 0.8,
                  "another device's command is not held up", time.monotonic() - t0)
            check(burst.wait(1, timeout=3)[0] == mute, "the held connection closes on its own")

            # a burst of three presses: one connection, every press on it, closed 1 s after the last,
            # all of it in well under the 3 s three waits in a row took
            t0 = time.monotonic()
            for _ in range(3):
                post("/api/ir-send", {"deviceId": "76", "command": "Mute"}, timeout=5)
                time.sleep(0.1)
            data, gap = burst.wait(2, timeout=5)
            took = time.monotonic() - t0
            check(data == mute * 3, "a burst goes over one connection, no press lost", data)
            check(gap is not None and 0.9 <= gap < 1.6 and took < 2.2, "closed 1 s after the last press", (gap, took))

            # a combined device keeps it in its "tcp" connection
            st, r = post("/api/device-save", {"id": "74", "name": "Combo", "type": "Combined", "transports": ["tcp"],
                                              "tcp": {"netHost": "127.0.0.1", "netPort": silent.port,
                                                      "tcpCloseDelayMs": 300},
                                              "commands": [{"name": "Mute", "transport": "tcp",
                                                            "tcpPayload": "x"}]})
            check(st == 200 and ((dev("74") or {}).get("tcp") or {}).get("tcpCloseDelayMs") == 300,
                  "combined: kept in the tcp connection", (st, r, dev("74")))
            st, _ = post("/api/device-save", {"id": "74", "tcp": {"tcpCloseDelayMs": 1001}})
            check(st == 400, "combined: 1001 refused", st)
            st, (data, gap) = send(silent, "74", 4)
            check(gap is not None and 0.25 <= gap < 1.0, "combined: open about 300 ms", gap)

            # TLS: not used (a TLS device goes through hub_fetch and closes at once)
            st, _ = save("75", silent.port, netTls=True, netTlsVerify="insecure", tcpCloseDelayMs=800)
            check(st == 200 and (dev("75") or {}).get("tcpCloseDelayMs") == 800, "TLS: stored as sent", dev("75"))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if failures:
        print("[!] %d failure(s): %s" % (len(failures), ", ".join(failures)))
        return 1
    print("[+] TCP close delay: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
