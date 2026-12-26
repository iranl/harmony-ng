#!/usr/bin/env python3
"""
Bluetooth acknowledgements, hub_daemon's side (roadmap 3.3, payload/source/bt_ack.c, docs/API.md
6.9), in hub_daemon_test with a fake hub_btstack played by this test: it reads the key pipe
(<mock>/bthid_input), answers on hub_daemon's reply socket (--bt-reply-socket) and receives
link_sync on its own command socket (HARMONY_TEST_BTSTACK_SOCK).

  - an older hub_btstack (no HELLO): the key line has no req=, "wait": true answers at once with
    bt.result "untracked", bt_link follows the status file as before
  - hub_daemon asks a running hub_btstack for its links at start (link_sync)
  - after a HELLO: "TARGET <addr> req=<id>"; "wait": true (or a millisecond count) answers 200 acked (with the host),
    503 on a NACK (ok false, the reason, an error text), 202 pending when no reply comes within
    the limit; without "wait" the answer is 200 at once, also with no reply
  - a NACK of a press or tap is logged with the key, the device and the reason; of a release not
  - a key from a remote (key channel) and a live press never wait for a reply
  - bt_link from the link events: LINK_UP on, LINK_DOWN host off after the hold (1.5 s here),
    the status file ignored while the events run; a sequence gap asks for link_sync again
  - one name on two transports of a Combined device: "wait" answers for the command the request
    names (its commandId, or its name with a transport), not for the first of that name
  - hub_btstack killed: its links unknown within about a second, a pending wait answers 202
    unknown; the next HELLO (a new hub_btstack) brings its links back
  - an older hub_daemon with a new hub_btstack is test_bt_reply.c (no socket: keys still go out)

Everything is local: no LAN, no device. HARMONY_TEST_BT_WAIT_MS shortens the wait to 600 ms
(2 s on the Hub) and HARMONY_TEST_BT_HOLD_MS the bt_link hold to 1.5 s (10 s on the Hub).
"""

import json
import os
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 9440
BOX = "00:11:22:33:44:01"  # test address, not a real device
COMBO_BT_FIRST = "00:11:22:33:44:04"  # test addresses of the two Combined devices
COMBO_IR_FIRST = "00:11:22:33:44:05"
BT_STATUS_FILE = "/tmp/hub_btstack_status.json"
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


class FakeBtstack:
    """hub_btstack as hub_daemon sees it: the command socket, the key pipe, the replies."""

    def __init__(self, cmd_sock, reply_sock):
        self.reply_sock = reply_sock
        self.pipe_fd = None
        self.cmd = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        if os.path.exists(cmd_sock):
            os.unlink(cmd_sock)
        self.cmd.bind(cmd_sock)
        self.cmd.settimeout(0.05)
        self.out = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.lines = []
        self.cmds = []
        self.syncs = []  # when each link_sync came (time.monotonic)
        self.answer = None  # function(req_id, target, line) -> reply line or None
        self.seq = 0
        self.stop = False
        self.lock = threading.Lock()
        self.carry = b""
        threading.Thread(target=self.run, daemon=True).start()

    def attach_pipe(self, pipe):
        if os.path.exists(pipe):
            os.unlink(pipe)
        os.mkfifo(pipe, 0o600)
        self.pipe_fd = os.open(pipe, os.O_RDONLY | os.O_NONBLOCK)

    def send(self, line):
        try:
            self.out.sendto(line.encode(), self.reply_sock)
        except OSError:
            pass

    def run(self):
        target, req = None, None
        while not self.stop:
            try:
                data, _ = self.cmd.recvfrom(512)
                with self.lock:
                    self.cmds.append(data.decode())
                    if data.decode().strip() == "link_sync":
                        self.syncs.append(time.monotonic())
                self.asked(data.decode())
            except (socket.timeout, OSError):
                pass
            if self.pipe_fd is None:
                continue
            try:
                chunk = os.read(self.pipe_fd, 4096)
            except OSError:
                chunk = b""
            if not chunk:
                continue
            buf = self.carry + chunk
            parts = buf.split(b"\n")
            self.carry = parts.pop()
            for raw in parts:
                line = raw.decode("utf-8", "replace")
                with self.lock:
                    self.lines.append(line)
                if line.startswith("TARGET "):
                    f = line.split()
                    target = f[1] if len(f) > 1 else None
                    req = None
                    for w in f[2:]:
                        if w.startswith("req="):
                            req = w[4:]
                    continue
                if line.startswith("TS "):
                    continue
                if req and self.answer:
                    reply = self.answer(req, target, line)
                    if reply:
                        self.send(reply)
                elif not req:
                    self.untracked(line)
                req = None

    def asked(self, command):
        """A command on the socket (link_sync): for a subclass"""

    def untracked(self, line):
        """A command line without a request id (RELEASE, disconnect_host): for a subclass"""

    def take_lines(self, wait_for=0):
        """The lines read so far; with wait_for, until that many TARGET lines came (1 s at most)"""
        deadline = time.time() + 1.0
        while wait_for and time.time() < deadline:
            with self.lock:
                if len([x for x in self.lines if x.startswith("TARGET")]) >= wait_for:
                    break
            time.sleep(0.02)
        with self.lock:
            out, self.lines = self.lines, []
        return out

    def take_cmds(self):
        with self.lock:
            out, self.cmds = self.cmds, []
        return out

    def wait_sync(self, count, timeout):
        """Waits until `count` link_sync came in all; whether they did"""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            with self.lock:
                if len(self.syncs) >= count:
                    return True
            time.sleep(0.01)
        return False

    def between_syncs(self):
        """Returns the number of link_syncs so far at a moment when an asked one goes out at once
        and no periodic one is due: hub_daemon sends at most one a second, and here one every 10 s
        by itself"""
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            with self.lock:
                if self.syncs and 1.2 <= time.monotonic() - self.syncs[-1] <= 5:
                    break
            time.sleep(0.02)
        return len(self.syncs)

    def hello(self, pid, links=()):
        self.seq += 1
        parts = ["HELLO", str(pid), "1", str(self.seq), str(len(links))]
        for addr, up, end, ms in links:
            parts += [addr, "up" if up else "down", end, str(ms)]
        self.send(" ".join(parts))

    def link_up(self, addr, ms, seq_step=1):
        self.seq += seq_step
        self.send("LINK_UP %s %d %d" % (addr, ms, self.seq))

    def link_down(self, addr, end, ms):
        self.seq += 1
        self.send("LINK_DOWN %s %s %d %d" % (addr, end, ms, self.seq))

    def link_gone(self, addr):
        self.seq += 1
        self.send("LINK_GONE %s %d" % (addr, self.seq))

    def close(self):
        self.stop = True
        time.sleep(0.1)
        if self.pipe_fd is not None:
            os.close(self.pipe_fd)
        self.cmd.close()
        self.out.close()


def config_dir():
    d = tempfile.mkdtemp(prefix="bt_ack_")
    devices = json.load(open(os.path.join(SAMPLE_CONFIG, "devices.json")))
    devices["devices"].append({
        "id": "3", "name": "Box", "type": "BT", "bdaddr": BOX, "stateSource": "bt_link",
        "commands": [{"name": "Home", "raw": "HID:0C:0223"}, {"name": "Down", "raw": "HID:07:51"}],
    })
    # one name on two transports, in both orders (iranl's review of #466)
    for dev_id, name, addr, order in (("4", "ComboBtFirst", COMBO_BT_FIRST, ("bt", "ir")),
                                      ("5", "ComboIrFirst", COMBO_IR_FIRST, ("ir", "bt"))):
        cmds = [{"name": "Home", "transport": "bt", "keyCode": "HID:0C:0223"} if t == "bt" else
                {"name": "Home", "transport": "ir", "raw": "0000 006D 0000 0002 0010 0010 0010 0010"}
                for t in order]
        devices["devices"].append({"id": dev_id, "name": name, "type": "Combined", "transports": list(order),
                                   "bdaddr": addr, "commands": cmds})
    json.dump(devices, open(os.path.join(d, "devices.json"), "w"))
    for name in ("activities.json", "settings.json", "remote_slot1_map.json"):
        src = os.path.join(SAMPLE_CONFIG, name)
        if os.path.exists(src):
            shutil.copy(src, os.path.join(d, name))
    return d


def mono_ms():
    return int(time.monotonic() * 1000)


def box_state(hub, dev="3"):
    st, r = hub.http_get("/api/device-state?device=%s" % dev)
    if st != 200 or not isinstance(r, dict):
        return None
    for e in r.get("devices", []):
        if str(e.get("device")) == dev:
            return e
    return None


def wait_power(hub, power, timeout, dev="3"):
    deadline = time.time() + timeout
    e = None
    while time.time() < deadline:
        e = box_state(hub, dev)
        if e and e.get("power") == power:
            return e
        time.sleep(0.1)
    return e


def send(hub, body, timeout=5.0):
    # hw_action.c drops a second send of the same command within 90 ms as a duplicate
    time.sleep(0.15)
    t0 = time.time()
    st, r = hub.http_post("/api/ir-send", body, timeout=timeout)
    return st, r, time.time() - t0


def check_init_sh_qlen():
    """init.sh raises the queue of local datagram sockets before it starts hub_btstack and hub_daemon:
    with the default (11 unread lines) a burst of replies is lost (API.md 6.9)"""
    text = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "payload", "scripts", "init.sh")).read()
    import re
    m = re.search(r"^echo (\d+) > /proc/sys/net/unix/max_dgram_qlen", text, re.M)
    start = text.find("# 6. Unified Hub Daemon and Services Supervisor")
    check(m and int(m.group(1)) >= 40 and 0 <= m.start() < start,
          "init.sh raises net.unix.max_dgram_qlen before the daemons start", m.group(0) if m else "none")


def check_socket_paths_once():
    """each socket between hub_daemon and hub_btstack is named in one place (bt_sockets.h)"""
    import re
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "payload", "source")
    found = {"/tmp/hub_btstack.sock": [], "/tmp/hub_daemon_bt.sock": []}
    for root, _dirs, files in os.walk(src):
        for name in files:
            if not name.endswith((".c", ".h")):
                continue
            path = os.path.join(root, name)
            for n, line in enumerate(open(path, errors="replace"), 1):
                for p in found:
                    if re.match(r'\s*#\s*define\s+\w+\s+"%s"' % re.escape(p), line):
                        found[p].append("%s:%d" % (os.path.relpath(path, src), n))
    for p, where in found.items():
        check(len(where) == 1 and where[0].startswith("bt_sockets.h:"),
              "%s is defined once, in bt_sockets.h" % p, str(where))


def main():
    check_init_sh_qlen()
    check_socket_paths_once()
    work = tempfile.mkdtemp(prefix="bt_ack_", dir="/tmp")
    reply_sock = os.path.join(work, "reply.sock")
    cmd_sock = os.path.join(work, "btstack.sock")
    key_sock = os.path.join(work, "keys.sock")
    log = os.path.join(work, "hub.log")
    cfg = config_dir()
    sleeper = subprocess.Popen(["sleep", "600"])
    sleeper2 = subprocess.Popen(["sleep", "600"])
    sleeper3 = subprocess.Popen(["sleep", "600"])
    env = {"HARMONY_TEST_BTSTACK_SOCK": cmd_sock, "HARMONY_TEST_BT_WAIT_MS": "1500", "HARMONY_TEST_BT_HOLD_MS": "1500",
           "HARMONY_TEST_BT_NACK_LOG_MS": "1500", "HARMONY_TEST_BT_SYNC_MS": "1000"}
    fake = None
    try:
        # the fake's command socket first: hub_daemon sends link_sync as it starts
        fake = FakeBtstack(cmd_sock, reply_sock)
        hub = HubHarness(port=PORT, env=env, config_dir=cfg, log_path=log,
                         args=["--bt-reply-socket", reply_sock, "--key-socket", key_sock])
        hub.start()
        fake.attach_pipe(os.path.join(hub.mock_dir, "bthid_input"))

        print("[-] capability bt_ack")
        st, s = hub.http_get("/api/status")
        check("bt_ack" in (s or {}).get("capabilities", []), "capability bt_ack in GET /api/status")
        ws = hub.ws()
        snap = ws.recv_json(timeout=5) or {}
        check("bt_ack" in snap.get("hub", {}).get("capabilities", []), "and in the snapshot's hub.capabilities")
        ws.close()

        print("[-] an older hub_btstack (no HELLO)")
        check(fake.wait_sync(1, 5), "hub_daemon asks a running hub_btstack for its links at start")
        check(fake.wait_sync(len(fake.syncs) + 1, 5), "and asks again while no HELLO came (a HELLO missed at a start)")
        fake.take_lines()
        st, r, dt = send(hub, {"deviceId": "3", "command": "Home", "wait": True})
        lines = fake.take_lines(1)
        tline = [x for x in lines if x.startswith("TARGET ")]
        check(st == 200 and r.get("bt", {}).get("result") == "untracked" and dt < 0.5,
              "wait: true answers at once, untracked", "%s %s %.2f" % (st, r, dt))
        check(tline and tline[0] == "TARGET %s" % BOX, "the key line carries no req= (unchanged for it)", str(lines))
        st, r = hub.http_get("/api/devices")
        box = next((d for d in (r.get("devices", []) if isinstance(r, dict) else []) if d.get("id") == "3"), {})
        home_id = next((c.get("id") for c in box.get("commands", []) if c.get("name") == "Home"), None)
        st, r, dt = send(hub, {"deviceId": "3", "commandId": home_id, "wait": True})
        fake.take_lines(1)
        check(home_id and st == 200 and r.get("bt", {}).get("result") == "untracked",
              "by commandId alone: untracked too", "%s %s %s" % (home_id, st, r))
        # one name on two transports (no HELLO: a Bluetooth command answers untracked, any other
        # gets no bt object): the answer follows the command the request names
        st, r = hub.http_get("/api/devices")
        devs = {d.get("id"): d for d in (r.get("devices", []) if isinstance(r, dict) else [])}

        def cmd_id(dev, tr):
            return next((c.get("id") for c in devs.get(dev, {}).get("commands", [])
                         if c.get("name") == "Home" and c.get("transport") == tr), None)
        for dev, first in (("4", "bt"), ("5", "ir")):
            for tr in ("ir", "bt"):
                want = "untracked" if tr == "bt" else None
                for how, body in (("commandId", {"deviceId": dev, "commandId": cmd_id(dev, tr), "wait": True}),
                                  ("transport", {"deviceId": dev, "command": "Home", "transport": tr, "wait": True})):
                    st, r, dt = send(hub, body)
                    targets = [x for x in fake.take_lines(1 if tr == "bt" else 0) if x.startswith("TARGET")]
                    got = r.get("bt", {}).get("result") if isinstance(r, dict) and "bt" in r else None
                    check(st == 200 and got == want and (how != "commandId" or body["commandId"]),
                          "%s first, the %s command by %s: %s" % (first, tr, how, want or "no bt object"),
                          "%s %s %s" % (st, r, body))
                    # and the sender agrees: a key line for the bt command only
                    check(len(targets) == (1 if tr == "bt" else 0),
                          "  it went out as %s" % tr, str(targets))
        time.sleep(0.2)
        fake.take_lines()
        # bt_link from the status file while no events come
        with open(BT_STATUS_FILE + ".tmp", "w") as f:
            json.dump({"pid": os.getpid(), "hosts": [{"addr": BOX, "name": "Box", "connected": True, "link_end": None,
                                                      "link_ms": mono_ms()}]}, f)
        os.rename(BT_STATUS_FILE + ".tmp", BT_STATUS_FILE)
        e = wait_power(hub, "on", 8)
        check(e and e.get("power") == "on", "bt_link from the status file without events", str(e))

        print("[-] HELLO: requests and replies")
        fake.hello(sleeper.pid, [(BOX, False, "host", mono_ms() - 60000)])
        e = wait_power(hub, "off", 3)
        check(e and e.get("power") == "off", "the HELLO's links drive bt_link (closed by the host a minute ago: off)", str(e))

        fake.answer = lambda req, target, line: "ACK %s %s" % (req, target)
        fake.take_lines()
        st, r, dt = send(hub, {"deviceId": "3", "command": "Home", "wait": True})
        lines = fake.take_lines(1)
        tline = [x for x in lines if x.startswith("TARGET ")]
        check(tline and tline[0].startswith("TARGET %s req=" % BOX), "the key line carries req=<id>", str(lines))
        check(tline and not tline[0].endswith(" req=1"),
              "ids differ per run (a reply to the hub_daemon before must not answer a new request)", str(tline))
        check(st == 200 and r.get("ok") is True and r.get("bt", {}).get("result") == "acked" and r["bt"].get("host") == BOX
              and dt < 0.4, "ACK: 200, acked, the host, as soon as it comes", "%s %s %.2f" % (st, r, dt))

        fake.answer = lambda req, target, line: "NACK %s no_link" % req
        st, r, dt = send(hub, {"deviceId": "3", "command": "Home", "wait": True})
        check(st == 503 and r.get("ok") is False and r.get("bt", {}).get("result") == "nacked" and
              r["bt"].get("reason") == "no_link" and "host not connected" in r.get("error", "") and dt < 0.4,
              "NACK: 503, nacked, the reason and an error text, as soon as it comes", "%s %s %.2f" % (st, r, dt))

        fake.answer = None
        st, r, dt = send(hub, {"deviceId": "3", "command": "Home", "wait": True})
        check(st == 202 and r.get("bt", {}).get("result") == "pending" and 1.4 < dt < 2.5,
              "no reply within the limit: 202 pending", "%s %s %.2f" % (st, r, dt))
        st, r, dt = send(hub, {"deviceId": "3", "command": "Home"})
        check(st == 200 and "bt" not in r and dt < 0.5, "without wait: 200 at once, no reply needed", "%s %s %.2f" % (st, r, dt))
        # "wait" as a millisecond count (the form plugin replies take too): that long, at most the limit
        st, r, dt = send(hub, {"deviceId": "3", "command": "Home", "wait": 400})
        check(st == 202 and r.get("bt", {}).get("result") == "pending" and 0.35 < dt < 1.0,
              "wait: 400 waits 0.4 s: 202 pending", "%s %s %.2f" % (st, r, dt))
        fake.answer = lambda req, target, line: "ACK %s %s" % (req, target)
        st, r, dt = send(hub, {"deviceId": "3", "command": "Home", "wait": 400})
        check(st == 200 and r.get("bt", {}).get("result") == "acked" and dt < 0.4,
              "wait: 400 with a reply: 200 acked at once", "%s %s %.2f" % (st, r, dt))
        fake.answer = None

        print("[-] NACKs in the log (one line per 1.5 s here, 5 s on the Hub)")
        time.sleep(0.2)  # the 503 check's line is 1.5 s old by now (the 202 check waited 1.5 s)
        fake.answer = lambda req, target, line: "NACK %s no_link" % req
        send(hub, {"deviceId": "3", "command": "Down", "action": "press"})
        send(hub, {"deviceId": "3", "command": "Down", "action": "release"})
        time.sleep(0.4)
        text = open(log, errors="replace").read()
        check("Bluetooth key 'Down' (Box) not sent: host not connected (no_link)" in text,
              "a NACK of a press is logged with the key, the device and the reason")
        check(text.count("'Down' (Box) not sent") == 1, "a NACK of a release is not logged (its host released the key itself)")
        for cmd in ("Home", "Down", "Home"):
            send(hub, {"deviceId": "3", "command": cmd, "action": "press"})
        time.sleep(0.3)
        text2 = open(log, errors="replace").read()
        check(text2.count(" not sent: ") == text.count(" not sent: "), "three more within the window: no line")
        time.sleep(1.4)
        send(hub, {"deviceId": "3", "command": "Down", "action": "press"})
        time.sleep(0.3)
        text3 = open(log, errors="replace").read()
        check("not sent: host not connected (no_link) (and 3 more Bluetooth keys not sent since the last such line)" in text3,
              "the next line after the window counts them", text3[-400:])

        print("[-] keys that never wait")
        fake.answer = None  # nothing is ever answered
        st, r, dt = send(hub, {"deviceId": "3", "command": "Home", "live": True, "wait": True})
        check(st == 200 and "bt" not in r and dt < 0.5, "a live press with wait: true does not wait", "%s %s %.2f" % (st, r, dt))
        ks = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        time.sleep(0.15)  # the live Home above is not a duplicate of the remote's Home (90 ms filter)
        fake.take_lines()
        t0 = time.time()
        for i, (cmd, action) in enumerate((("Home", "press"), ("Home", "release"), ("Down", "press"), ("Down", "release"))):
            ks.sendto(json.dumps({"seq": 100 + i, "ts": mono_ms(), "slot": 1, "button": cmd, "action": action,
                                  "deviceId": "3", "command": cmd}).encode(), key_sock)
        got = []
        while time.time() - t0 < 3 and len([x for x in got if x.startswith("TARGET")]) < 4:
            got += fake.take_lines()
            time.sleep(0.02)
        dt = time.time() - t0
        ks.close()
        check(len([x for x in got if x.startswith("TARGET %s req=" % BOX)]) == 4 and dt < 1.0,
              "four keys from a remote reach hub_btstack with ids though none is answered (%.2f s)" % dt, str(got))

        print("[-] link events")
        fake.link_up(BOX, mono_ms())
        e = wait_power(hub, "on", 3)
        check(e and e.get("power") == "on", "LINK_UP: on", str(e))
        with open(BT_STATUS_FILE + ".tmp", "w") as f:
            json.dump({"pid": os.getpid(), "hosts": [{"addr": BOX, "connected": False, "link_end": "timeout",
                                                      "link_ms": mono_ms()}]}, f)
        os.rename(BT_STATUS_FILE + ".tmp", BT_STATUS_FILE)
        time.sleep(1.5)
        e = box_state(hub)
        check(e and e.get("power") == "on", "the status file is ignored while the events run", str(e))
        fake.link_down(BOX, "host", mono_ms())
        time.sleep(0.5)
        e = box_state(hub)
        check(e and e.get("power") == "on", "LINK_DOWN host: still on during the hold", str(e))
        e = wait_power(hub, "off", 3)
        check(e and e.get("power") == "off", "and off after the hold", str(e))
        n = fake.between_syncs()
        fake.link_up(BOX, mono_ms(), seq_step=2)
        check(fake.wait_sync(n + 1, 3), "a sequence gap (a lost event) asks for link_sync")
        fake.link_up(BOX, mono_ms(), seq_step=2)
        asked = fake.wait_sync(n + 2, 4)
        apart = fake.syncs[n + 1] - fake.syncs[n] if asked else 0
        check(asked, "a second gap within the second: remembered and asked")
        check(not asked or apart > 0.5, "but not at once, only when the second is over", "%.2f s after the first" % apart)

        print("[-] hub_btstack killed, then a new one")
        fake.answer = None
        res = {}

        def waiter():
            res["r"] = send(hub, {"deviceId": "3", "command": "Home", "wait": True})

        th = threading.Thread(target=waiter)
        th.start()
        time.sleep(0.1)
        sleeper.kill()
        sleeper.wait()
        th.join(5)
        st, r, dt = res.get("r", (None, {}, 0))
        check(st == 202 and r.get("bt", {}).get("result") == "unknown",
              "a wait open when hub_btstack dies answers 202 unknown", "%s %s" % (st, r))
        os.unlink(BT_STATUS_FILE)
        e = wait_power(hub, "unknown", 4)
        check(e and e.get("power") == "unknown", "hub_btstack gone: bt_link unknown", str(e))
        st, r, dt = send(hub, {"deviceId": "3", "command": "Home", "wait": True})
        check(st == 200 and r.get("bt", {}).get("result") == "untracked", "no ids while it is gone", "%s %s" % (st, r))
        fake.answer = lambda req, target, line: "ACK %s %s" % (req, target)
        fake.hello(sleeper2.pid, [(BOX, True, "none", mono_ms())])
        e = wait_power(hub, "on", 3)
        check(e and e.get("power") == "on", "a new hub_btstack's HELLO brings its links back", str(e))
        st, r, dt = send(hub, {"deviceId": "3", "command": "Home", "wait": True})
        check(st == 200 and r.get("bt", {}).get("result") == "acked", "and its replies", "%s %s" % (st, r))

        print("[-] the links reach devices saved later, and a third hub_btstack")
        st, r = hub.http_post("/api/device-save", {"id": "44", "name": "Box two", "type": "BT", "bdaddr": BOX,
                                                   "stateSource": "bt_link",
                                                   "commands": [{"name": "Home", "raw": "HID:0C:0223"}]})
        e = wait_power(hub, "on", 2, dev="44")
        check(st == 200 and e and e.get("power") == "on",
              "a device saved for a host whose link is up: on, with no new link event", "%s %s" % (st, e))
        fake.answer = None
        res = {}
        th = threading.Thread(target=waiter)
        th.start()
        time.sleep(0.2)
        fake.hello(sleeper3.pid, [])
        th.join(5)
        st, r, dt = res.get("r", (None, {}, 0))
        check(st == 202 and r.get("bt", {}).get("result") == "unknown" and dt < 1.0,
              "a HELLO of another process ends the open requests: 202 unknown at once", "%s %s %.2f" % (st, r, dt))
        e = wait_power(hub, "unknown", 2)
        check(e and e.get("power") == "unknown", "its HELLO without hosts replaces the links: unknown", str(e))
        fake.link_up(BOX, mono_ms())
        e = wait_power(hub, "on", 2)
        check(e and e.get("power") == "on", "LINK_UP from the third: on", str(e))
        fake.link_gone(BOX)
        e = wait_power(hub, "unknown", 2)
        check(e and e.get("power") == "unknown", "LINK_GONE (the host forgotten): unknown", str(e))
        hub.stop()
    finally:
        if fake:
            fake.close()
        for p in (sleeper, sleeper2, sleeper3):
            if p.poll() is None:
                p.kill()
                p.wait()
        for p in (BT_STATUS_FILE,):
            if os.path.exists(p):
                os.unlink(p)
        shutil.rmtree(cfg, ignore_errors=True)
        if failed:
            print(open(log, errors="replace").read()[-4000:] if os.path.exists(log) else "")
        shutil.rmtree(work, ignore_errors=True)
    if failed:
        print("[-] test_bt_ack: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] test_bt_ack: Bluetooth requests, replies and link events in hub_daemon")



if __name__ == "__main__":
    main()
