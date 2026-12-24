#!/usr/bin/env python3
"""
Simulated devices for the hub_daemon tests (roadmap 3.12): a TV, an amplifier or a player that
receives what the Hub really sends, has a power state and an input, and answers through the
channels the Hub already has. Built on hub_harness.py and the mock hardware. Pure stdlib.

  tv = SimDevice("1", "TV", "ir", ["PowerToggle"], inputs={"HDMI 1": "InputHdmi1"},
                 state_source="ha", warm_up_s=0.2, powerOnDelay=500)
  with SimRoom(PORT, [tv], activities) as room:
      room.hub.http_post("/api/activity", {"activity": "30"})
      room.wait_activity("30")
      check(tv.power == "on" and tv.input == "HDMI 1", ...)

How a command reaches a device, and what answers it (docs/API.md 5.1, 6.9 and 13):

  transport  the Hub sends                              acknowledged by
  ir         frames on the mock /dev/i2s, decoded here  nothing, as in a room
  bt         lines on hub_btstack's key pipe            ACK / NACK, and the link events (bt_link)
  plugin     datagrams to the plugin's socket           the reply datagram, and state reports
  http       requests to netHost:netPort                the HTTP status

  state_source  the Hub learns the state from
  ha            reports of the "ha" reporter, POST /api/device-state
  plugin        state datagrams of the device's plugin
  probe         GET <device>/state, 200 while the device is on and 503 otherwise
  bt_link       the link events: up once the device is on; when it is switched off by hand the
                host closes the link at once, after a command the link stays up until the Hub closes
                it (an Android TV box keeps it for about 20 s)

A device that is off takes power commands only (a Bluetooth host wakes on any key, by the
connection), and one that warms up takes nothing. The state it shows is "off" until it is warm.
What can go wrong is set per device: fail(), silent, unplugged, answer_delay_s, finish_warm_up(),
show_delay_s and show_state() (a state that stays old after a command). A source can stop
(SimRoom.reporters[name].quiet) and the Hub can restart (SimRoom.restart()).

Time: an infrared or plugin command counts from the time the Hub stamped on it (the end of the
frame, the datagram's "ts"), not from when this process read it. So a warm-up shorter than the
Hub's wait is over in time however late a loaded machine runs these threads. HTTP and Bluetooth
commands have no such stamp: give those devices no warm-up a test depends on.
"""

import json
import os
import shutil
import socket
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, PLUGIN_RUN_DIR, SAMPLE_CONFIG  # noqa: E402
from test_bt_ack import FakeBtstack  # noqa: E402
from test_ir_hold import Tx  # noqa: E402
from wait_helpers import wait_for, wait_stable  # noqa: E402

PLUGIN_ID = "sim-plugin"
POWER_EFFECTS = {"PowerOn": "on", "PowerOff": "off", "PowerToggle": "toggle", "Power": "toggle"}
REPORT_EVERY_S = 0.2   # a reporter's heartbeat (30 s in a home): a lost report is soon repeated
NEVER = float("inf")


class SimDevice:
    """One device: its entry of devices.json (config) and what the real device would do.

    received: (command, result) of each command that arrived; result is "done", "ignored" (off,
    warming up, or fail()) or "refused"."""

    def __init__(self, dev_id, name, transport, commands, inputs=None, state_source=None, warm_up_s=0.0, **config):
        self.id, self.name, self.transport, self.state_source = dev_id, name, transport, state_source
        self.inputs = dict(inputs or {})
        self.warm_up_s = warm_up_s   # NEVER: until finish_warm_up()
        self.silent = False          # does what it is told, but answers nothing and shows no state
        self.unplugged = False       # receives nothing
        self.answer_delay_s = 0.0
        self.show_delay_s = 0.0      # from a change to the source that shows it; NEVER: until show_state()
        self.received = []
        self.switched_by_hand = False   # who switched it last
        self.listeners = []   # called when the state it shows changes
        self._input_of = {command: name for name, command in self.inputs.items()}
        self._lock = threading.Lock()
        self._on = False
        self._ready_at = 0.0
        self._input = next(iter(self.inputs), None)
        self._shown = (0, "off", None)   # number of the change, power, input
        self._changes = 0
        self._fail = {}
        self.commands = list(commands) + list(self.inputs.values())
        self.config = {"id": dev_id, "name": name, "interDeviceDelay": 100, "interKeyDelay": 0,
                       "commands": [self._command_entry(i, c) for i, c in enumerate(self.commands)]}
        if self.inputs:
            self.config["inputs"] = [{"name": n, "command": c} for n, c in self.inputs.items()]
        if state_source:
            self.config["stateSource"] = state_source
        self.config.update({
            "ir": {"type": "IR", "controlPort": 7, "pressMinRepeats": 0},
            "bt": {"type": "BT", "bdaddr": self.address},
            "plugin": {"type": "plugin:" + PLUGIN_ID, "plugin": PLUGIN_ID},
            "http": {"type": "HTTP", "netHost": "127.0.0.1"},   # SimRoom adds the port
        }[transport])
        self.config.update(config)

    @property
    def address(self):
        return "00:11:22:33:55:%02X" % int(self.id)

    def code(self, index):
        """What names the command on the air: 32 bits in infrared, a Consumer usage over Bluetooth"""
        return 0x20DF0000 | int(self.id) << 8 | index if self.transport == "ir" else 0x200 + index

    def _command_entry(self, index, name):
        return dict({"name": name}, **{
            "ir": {"keyCode": "G:Toshiba 32 Bit:(0x%08X)(Repeat)():1" % self.code(index)},
            "bt": {"raw": "HID:0C:%04X" % self.code(index)},
            "plugin": {"keyCode": "PLUGIN:%s:%s" % (PLUGIN_ID, name)},
            "http": {"httpPath": "/%s/%s" % (self.id, name)},
        }[self.transport])

    def command_of(self, code):
        """The command a received code stands for, None when it is another device's"""
        return next((c for i, c in enumerate(self.commands) if self.code(i) == code), None)

    # What the device is

    def _power_at(self, at):
        if not self._on:
            return "off"
        return "on" if at >= self._ready_at else "warming"

    @property
    def power(self):
        """"off", "warming" or "on" """
        with self._lock:
            return self._power_at(time.monotonic())

    @property
    def input(self):
        """The selected input, None while the device is not on"""
        with self._lock:
            return self._input if self._power_at(time.monotonic()) == "on" else None

    @property
    def shown(self):
        """(power, input) as its state source sees it: "on" or "off", late by show_delay_s"""
        return self._shown[1:]

    # What a person does to it

    def by_hand(self, what):
        """Switched "on" or "off", or to one of its inputs, with its own remote: the Hub sends
        nothing. A device that is off comes on with the input it had."""
        with self._lock:
            if what in self.inputs:
                self._input = what
            else:
                self._switch(what == "on", time.monotonic(), by_hand=True)
        self._changed()

    def fail(self, command, how="ignored"):
        """The next time `command` arrives: "ignored" (lost, acknowledged all the same) or
        "refused" (the acknowledgement says no)"""
        self._fail[command] = how

    def finish_warm_up(self):
        with self._lock:
            self._ready_at = time.monotonic()
        self._changed()

    def show_state(self):
        """Its state source sees it as it is now"""
        self._changed(delay_s=0.0)

    # What the Hub does to it

    def receive(self, command, at=None):
        """A command arrived at `at` (time.monotonic(), now when None). Returns its result."""
        at = time.monotonic() if at is None else at
        with self._lock:
            result = self._fail.pop(command, None) or self._react(command, at)
            self.received.append((command, result))
        self._changed()
        return result

    def _react(self, command, at):
        power = self._power_at(at)
        effect = POWER_EFFECTS.get(command)
        if power == "off" and self.transport == "bt" and effect != "off":
            self._switch(True, at)   # the connection wakes the host
            return "done"
        if power == "warming" or (power == "off" and effect is None):
            return "ignored"
        if effect:
            on = power == "off" if effect == "toggle" else effect == "on"
            if on != self._on:
                self._switch(on, at)
        elif command in self._input_of:
            self._input = self._input_of[command]
        return "done"

    def _switch(self, on, at, by_hand=False):
        self._on = on
        self.switched_by_hand = by_hand
        self._ready_at = at + self.warm_up_s
        if on and 0 < self.warm_up_s < NEVER:
            _later(self._ready_at - time.monotonic(), self._changed)

    def _changed(self, delay_s=None):
        delay_s = self.show_delay_s if delay_s is None else delay_s
        with self._lock:
            self._changes += 1
            on = self._power_at(time.monotonic()) == "on"
            state = (self._changes, "on" if on else "off", self._input if on else None)
        if delay_s <= 0:
            self._show(state)
        elif delay_s < NEVER:
            _later(delay_s, lambda: self._show(state))

    def _show(self, state):
        with self._lock:
            if state[0] < self._shown[0]:
                return   # a newer state is shown already
            self._shown = state
        for listener in self.listeners:
            listener()


def _later(delay_s, fn):
    """fn() after delay_s, on a thread of its own: the caller may hold a device's lock"""
    timer = threading.Timer(delay_s, fn)
    timer.daemon = True
    timer.start()


class Reporter:
    """Sends the state of its devices as one report (docs/API.md 13.4), at each change and as a
    heartbeat. A device that is silent or unplugged is reported as not available."""

    def __init__(self, name, devices, send):
        self.name, self.devices, self.send = name, devices, send
        self.seq = 0
        self.quiet = False   # sends nothing at all, as a reporter that hangs
        self.changed = threading.Event()
        self.stopped = False
        for d in devices:
            d.listeners.append(self.changed.set)
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    @staticmethod
    def _entry(d):
        if d.silent or d.unplugged:
            return {"device": d.id, "available": False, "power": "unknown"}
        power, input_name = d.shown
        return {"device": d.id, "available": True, "power": power, "input": input_name}

    def _run(self):
        while not self.stopped:
            self.changed.clear()
            if not self.quiet:
                self.seq += 1
                self.send({"reporter": self.name, "session": 1, "seq": self.seq,
                           "states": [self._entry(d) for d in self.devices]})
            self.changed.wait(REPORT_EVERY_S)
            time.sleep(0.005)   # the Hub takes one report per HARMONY_TEST_REPORT_GAP_MS

    def close(self):
        self.stopped = True
        self.changed.set()
        self.thread.join(5)


class InfraredAir:
    """Decodes what the mock transmitter plays, in real time, and gives each frame to its device"""

    def __init__(self, hub, devices):
        self.devices = devices
        self.tx = Tx(hub)
        self.stopped = False
        self.cut = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def cut_off(self):
        """The Hub is down: what it sent whole still arrives, a frame it had not started is dropped"""
        self.cut.set()
        wait_for(lambda: not self.cut.is_set())

    def _run(self):
        while not self.stopped:
            cut = self.cut.is_set()
            for frame in self.tx.take():
                end = frame.end / 1e6
                time.sleep(max(0.0, end - time.monotonic()))   # the log has a frame as it starts
                for d in self.devices:
                    command = d.command_of(frame.code())
                    if command and not d.unplugged:
                        d.receive(command, end)
            if cut:
                self.tx.mark()
                self.cut.clear()
            time.sleep(0.01)

    def close(self):
        self.stopped = True
        self.thread.join(5)


class SimBtstack(FakeBtstack):
    """hub_btstack with the simulated Bluetooth hosts behind it"""

    def __init__(self, cmd_sock, reply_sock, devices):
        self.hosts = {d.address: d for d in devices}
        self.links = dict.fromkeys(self.hosts, (False, "none", 0))   # up, how it ended, when
        self.link_lock = threading.Lock()
        FakeBtstack.__init__(self, cmd_sock, reply_sock)
        self.answer = self._answer
        for d in devices:
            d.listeners.append(lambda d=d: self._follow(d))

    def connect(self, mock_dir):
        self.attach_pipe(os.path.join(mock_dir, "bthid_input"))
        self.asked("link_sync")

    def asked(self, command):
        if command == "link_sync":   # the Hub starts, or lost an event
            with self.link_lock:
                self.hello(os.getpid(), [(a,) + link for a, link in self.links.items()])

    def _follow(self, d, end="host"):
        """Opens or closes the link as the device is now; `end`: who closes it"""
        on = d.shown[0] == "on"
        if end == "host" and not on and not d.switched_by_hand:
            return   # it sleeps after a command: the link stays as it is
        up = on and end == "host"
        with self.link_lock:
            if up == self.links[d.address][0]:
                return
            now = int(time.monotonic() * 1000)
            self.links[d.address] = (up, "none" if up else end, now)
            if up:
                self.link_up(d.address, now)
            else:
                self.link_down(d.address, end, now)

    def _answer(self, req, target, line):
        d = self.hosts.get(target)
        word, _, usage = line.partition(" ")
        if d is None or d.unplugged:
            return "NACK %s %s" % (req, "no_link" if d else "no_host")
        if word in ("CONSUMER", "CONSUMER_DOWN"):
            command = d.command_of(int(usage, 16))
            if command and d.receive(command) == "refused":
                return "NACK %s refused" % req
        if not d.silent:
            _later(d.answer_delay_s, lambda: self.send("ACK %s %s" % (req, target)))
        return None

    def untracked(self, line):
        word, _, address = line.partition(" ")
        if word == "disconnect_host" and address in self.hosts:
            self._follow(self.hosts[address], end="hub")


class SimPlugin:
    """The plugin side of the plugin protocol (docs/PLUGINS.md) for the "plugin" devices"""

    def __init__(self, devices):
        self.devices = {d.id: d for d in devices}
        self.path = os.path.join(PLUGIN_RUN_DIR, PLUGIN_ID + ".sock")
        self.sock = None
        self.stopped = False
        self.start()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()
        self.reporter = Reporter(PLUGIN_ID, [d for d in devices if d.state_source == "plugin"], self._send)

    def start(self):
        """Opens the plugin's socket (again, after stop())"""
        os.makedirs(PLUGIN_RUN_DIR, exist_ok=True)
        self.stop()
        sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        sock.bind(self.path)
        sock.settimeout(0.05)
        self.sock = sock

    def stop(self):
        """The plugin is not running: the Hub cannot hand it a command"""
        self.sock = None
        if os.path.exists(self.path):
            os.unlink(self.path)

    def _send(self, message):
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
            try:
                s.sendto(json.dumps(message).encode(), os.path.join(PLUGIN_RUN_DIR, "hub.sock"))
            except OSError:
                pass   # the Hub is starting or stopping

    def _run(self):
        while not self.stopped:
            sock = self.sock
            if sock is None:
                time.sleep(0.01)
                continue
            try:
                message = json.loads(sock.recv(8192).decode())
            except socket.timeout:
                continue
            d = self.devices.get(message.get("device_id"))
            if d is None or message.get("action") not in ("tap", "press"):
                continue
            answer = {"id": message.get("id"), "ok": False, "reason": "device unreachable"}
            if not d.unplugged:
                result = d.receive(message["command"], message["ts"] / 1000.0)
                answer = {"id": message.get("id"), "ok": result != "refused", "reason": result}
            if not d.silent:
                _later(d.answer_delay_s, lambda answer=answer: self._send(answer))

    def close(self):
        self.reporter.close()
        self.stopped = True
        self.thread.join(5)
        self.stop()


class SimNetwork:
    """The HTTP devices, all on one local server: /<device id>/<command> and /<device id>/state"""

    def __init__(self, devices):
        by_id = {d.id: d for d in devices}

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                _, dev_id, what = self.path.split("/")
                d = by_id[dev_id]
                if what == "state":
                    status = 200 if d.shown[0] == "on" else 503
                elif not d.unplugged:
                    status = 500 if d.receive(what) == "refused" else 200
                    time.sleep(d.answer_delay_s)
                if d.silent or d.unplugged:
                    return   # the connection closes without an answer
                self.send_response(status)
                self.send_header("Content-Length", "0")
                self.end_headers()

            do_POST = do_GET

            def log_message(self, *args):
                pass

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.server.server_address[1]
        for d in devices:
            d.config.setdefault("netPort", self.port)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def probe(self, d):
        return {"url": "http://127.0.0.1:%d/%s/state" % (self.port, d.id)}

    def close(self):
        self.server.shutdown()
        self.server.server_close()


class SimRoom:
    """A hub_daemon_test that sends for real, with the simulated devices around it. `hub` is its
    HubHarness, `plugin` its SimPlugin, `reporters` the "ha" and the plugin's Reporter by name.
    report_stale_ms: how long the Hub believes a reporter that went quiet (90 s in a home).
    Use as a context manager."""

    def __init__(self, port, devices, activities, log_path=None, report_stale_ms=90000):
        self.devices = devices
        self.parts = []
        self.work = tempfile.mkdtemp(prefix="sim_", dir="/tmp")   # short: it holds socket paths
        cmd_sock, reply_sock = (os.path.join(self.work, n) for n in ("btstack.sock", "reply.sock"))
        self.network = SimNetwork([d for d in devices if d.transport == "http"])
        self.parts.append(self.network)
        for d in devices:
            if d.state_source == "probe":
                d.config.setdefault("stateProbe", self.network.probe(d))
        self.btstack = SimBtstack(cmd_sock, reply_sock, [d for d in devices if d.transport == "bt"])
        self.parts.append(self.btstack)
        for name, content in (("devices", {"devices": [d.config for d in devices]}),
                              ("activities", {"activities": activities})):
            with open(os.path.join(self.work, name + ".json"), "w") as f:
                json.dump(content, f)
        shutil.copy(os.path.join(SAMPLE_CONFIG, "settings.json"), self.work)
        self.hub = HubHarness(port=port, config_dir=self.work, dry_run=False, log_path=log_path,
                              args=["--bt-reply-socket", reply_sock],
                              env={"HARMONY_TEST_BTSTACK_SOCK": cmd_sock,
                                   "HARMONY_TEST_NET_LOOPBACK_PORTS": str(self.network.port),
                                   "HARMONY_TEST_PROBE_INTERVAL_MS": "200",
                                   "HARMONY_TEST_BT_HOLD_MS": "200",
                                   "HARMONY_TEST_REPORT_GAP_MS": "1",
                                   "HARMONY_TEST_REPORT_STALE_MS": str(report_stale_ms)})

    def __enter__(self):
        try:
            self.hub.start()
            open(os.path.join(self.hub.mock_dir, "i2s_tx_realtime"), "w").close()
            self.btstack.connect(self.hub.mock_dir)
            self.air = InfraredAir(self.hub, [d for d in self.devices if d.transport == "ir"])
            self.parts.append(self.air)
            self.plugin = SimPlugin([d for d in self.devices if d.transport == "plugin"])
            self.parts.append(self.plugin)
            ha = Reporter("ha", [d for d in self.devices if d.state_source == "ha"],
                          lambda report: self.hub.http_post("/api/device-state", report))
            self.parts.append(ha)
            self.reporters = {r.name: r for r in (ha, self.plugin.reporter)}
        except BaseException:
            self.__exit__(*sys.exc_info())
            raise
        return self

    def __exit__(self, *exc):
        for part in reversed(self.parts):
            part.close()
        shutil.rmtree(self.work, ignore_errors=True)
        return self.hub.__exit__(*exc)

    def restart(self, while_down=None):
        """The Hub's daemon restarts and keeps its files; the devices, the plugin and hub_btstack go
        on. while_down() is called in between: what happens then, the Hub does not see happen."""
        def down():
            self.air.cut_off()
            if while_down:
                while_down()
        self.hub.restart(down)

    # What the Hub says

    def wait_activity(self, activity, timeout=20.0):
        """True once the Hub is in the activity ("-1": off) with nothing left to send"""
        def settled():
            st, s = self.hub.http_get("/api/activity")
            return (st == 200 and s.get("activity") == activity and
                    not (s.get("busy") or s.get("sending") or s.get("queued")))
        return wait_for(settled, timeout)

    def hub_state(self, d):
        """(power, input) of the device as GET /api/device-state gives it"""
        _, r = self.hub.http_get("/api/device-state?device=" + d.id)
        entry = (r.get("devices") or [{}])[0]
        return entry.get("power"), entry.get("input")

    def wait_state(self, d, power, input_name=None, timeout=10.0):
        """True once the Hub knows the device in that state"""
        return wait_for(lambda: self.hub_state(d) == (power, input_name), timeout)

    # What the devices got

    def _received(self):
        return {d.name: list(d.received) for d in self.devices if d.received}

    def arrived(self, expected, timeout=10.0):
        """What each device received since forget(), {name: [(command, result), ...]}, once it is
        `expected` or the time is up, and nothing more arrived for a moment"""
        wait_for(lambda: self._received() == expected, timeout)
        return wait_stable(self._received, quiet=0.3)

    def forget(self):
        """Starts the received lists again, once nothing is on its way any more"""
        wait_stable(self._received, quiet=0.2)
        for d in self.devices:
            d.received = []


def done(*commands):
    """The commands as a device's received list has them when it did all of them"""
    return [(c, "done") for c in commands]
