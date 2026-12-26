#!/usr/bin/env python3
"""
A held infrared key repeats until its release (hw_action.c, the held-key player).

A press starts the code and returns: one thread of hub_daemon sends the code's start sequence,
then its repeat sequence again and again with the code's own timing, until the release, until
no hold came for HW_IR_HOLD_DEADLINE_MS (600 ms), or until another command needs the
transmitter. A hold is only the heartbeat of the key that plays. Before, the press was one
blocking send, every hold another one (the remote sent them after 450 ms and then every
150 ms) and the release nothing: the device saw separate bursts, the first gap 0.45 s long.

The daemon sends for real (dry run off) through the mock transmitter in real time
(<mock>/i2s_tx_realtime): <mock>/i2s_tx holds every stream that went out and <mock>/i2s_tx_log
its start time and length. Keys come in on the key channel, as hub_rf sends them.

Checks 1, 3, 4, 5 and 9 hold a key of a TV at pressMinRepeats 1 (repeats from the press);
2 and 6 tap the same codes at pressMinRepeats 0.

Checks:
 1. held key (press, hold every 300 ms, release at 1.5 s): start sequence once, then only the
    repeat sequence, back to back for 1.5 s, the last frame within one frame of the release;
    the press does not block the key thread (the release is taken while the frame is on air)
 2. quick tap (release 30 ms after the press): exactly the start sequence (the TV here has
    pressMinRepeats 0; tests/test_ir_press_frames.py checks the repeat parts of a press)
 3. lost release (press, two holds, nothing): stops by itself 600 ms after the last hold
 4. old remote timing (first hold after 450 ms, then every 150 ms): no stop in between
 5. second key pressed while the first is held: the first ends after its frame, the second
    starts at once, no stream overlaps another; the late release of the first is ignored
 6. a tap, a list of commands and the steps of an activity start send one start sequence
    each, as before; a tap while a key is held ends it, and holds for a key that does not play
    send nothing
 7. hold_secs of the send_command action (WebSocket, MQTT) holds the command for that long; so does
    the hold of a sequence step, also for PowerToggle, which fires once when a remote keeps it pressed
 8. a code without a repeat sequence repeats its whole frame at the frame's own length; an NEC
    type code ("Toshiba 32 Bit") repeats its 108 ms repeat code, and "NEC 32 Bit" its 42.4 ms
    repeat code; a Sony code sends single frames, at least three for a press
 9. capture mode on: light read during the whole hold gives no ir_received event; the next
    real press after the release does
10. pressMinRepeats 0, as a stock Hub's min_repeat 0: a held key sends its start sequence, then
    nothing until the remote's first hold, then repeats back to back until the release; a release
    or no hold by the deadline ends the press with the start sequence alone; a key pressed while
    the first waits starts at once
11. transmit errors stop held keys cleanly without extra frames: drain errors and I2S_START
    queue errors on start, repeat, and finish parts each log exact queued frame counts
12. repeatPerHold: a held key sends its press, then one step (the code's shortest press) per hold
    that comes once the line has been quiet for a step's length, nothing between holds; a hold
    while a frame is on air, or sooner after it, is dropped but keeps the key alive; a release
    before any hold sends the press alone; a lost release stops it; a Sony code steps three frames
    at a time; the beats of Companion and BLE remotes (350 ms, then every 140 ms) and of the web
    UI (180 ms) step every other beat, a step's length of silence before each, and the key ends at
    the release; an RC5 "Toggle" code flips its toggle bit at every step, and the next press goes
    on from the last step; a timed hold still streams
"""

import errno
import json
import os
import re
import socket
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402
from ir_rx_signal import append_rx, ir_rx_bitstream, nec_timings  # noqa: E402

PORT = 8951
DEADLINE_MS = 600        # HW_IR_HOLD_DEADLINE_MS
MARGIN_MS = 45           # scheduling slack of the test host
STALL_MS = 90            # and the longest single stall between two frames (a frame left out is 109)
failed = 0

# The sample TV's codes are Pronto with a start sequence (an NEC frame: 34 marks) and a repeat
# sequence (the NEC repeat code: 2 marks, 108.9 ms with its space)
TV = "1"
PLAYER = "2"   # its PowerToggle fires once (cmd_class.h)
HELD = "10"   # the TV's codes at pressMinRepeats 1: a held key repeats from the press
STEP = "11"   # the same with repeatPerHold: a held key steps once per hold
AMP_STEP = "91"   # the Amp's codes with repeatPerHold
PRONTO_REPEAT_MS = (0x0157 + 0x0056 + 0x0016 + 0x0E6C) * 0x6D * 0.241246 / 1000.0
# A code without a repeat sequence: the whole frame repeats. GoVideoO1 32 Bit comes from the
# archive table, which pads the frame to 108.0 ms from its start (ProtocolList.json)
WHOLE_CODE = 0xE0E0E01F
WHOLE_MS = 108.0
NEC_REPEAT_MS = (8990 + 2230 + 568 + 96077) / 1000.0
NEC32_REPEAT_MS = (8993 + 2230 + 582 + 30643) / 1000.0
# An RC5 code with a toggle bit (hw_action.c, toggle_take()); tests/test_ir_press_frames.py check 7
RC5_VALUE = 0x140D
RC5_TOGGLE_CODE = "G:Philips RC5 13 Bit Toggle:()(0x%04X)():3" % RC5_VALUE
RC5_TOGGLE_BIT = 0x0800   # bit 11 of the 13 in the code


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def devices():
    with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
        d = json.load(f)
    d["devices"].append({
        "id": "9", "name": "Amp", "type": "Amplifier", "manufacturer": "Example", "model": "A-1",
        "controlPort": 7, "interDeviceDelay": 0, "interKeyDelay": 0, "holdInterKeyDelay": 0,
        "commands": [
            {"name": "Whole", "keyCode": "G:GoVideoO1 32 Bit:()(0x%08X)():1" % WHOLE_CODE, "repeats": 1},
            {"name": "Nec", "keyCode": "G:Toshiba 32 Bit:(0x20DF40BF)(Repeat)():1", "repeats": 1},
            {"name": "Nec32", "keyCode": "G:NEC 32 Bit:(0x7A851AE5)(Repeat)():1", "repeats": 1},
            {"name": "Sony", "keyCode": "G:Sony 12 Bit:()(0x481)():3", "repeats": 3},
            {"name": "Finish", "keyCode": "G:Microsoft 36 Bit:()(0x414003D04)(1x400000000):3", "repeats": 1},
            {"name": "Rc5", "keyCode": RC5_TOGGLE_CODE, "repeats": 1},
        ],
    })
    for dev in d["devices"]:
        if dev["id"] == TV:   # the test times the keys itself; a press is its start sequence only
            dev.update({"interDeviceDelay": 0, "interKeyDelay": 0, "holdInterKeyDelay": 0, "pressMinRepeats": 0})
    held = json.loads(json.dumps(next(dev for dev in d["devices"] if dev["id"] == TV)))
    held.update({"id": HELD, "name": "TV held", "pressMinRepeats": 1})
    d["devices"].append(held)
    step = json.loads(json.dumps(held))
    step.update({"id": STEP, "name": "TV step", "repeatPerHold": True})
    d["devices"].append(step)
    amp = json.loads(json.dumps(next(dev for dev in d["devices"] if dev["id"] == "9")))
    amp.update({"id": AMP_STEP, "name": "Amp step", "repeatPerHold": True})
    d["devices"].append(amp)
    return d


def now_us():
    return int(time.monotonic() * 1e6)   # CLOCK_MONOTONIC, as the daemon and the mock


class Frame:
    def __init__(self, start_us, dur_us, data):
        self.start = start_us
        self.dur = dur_us
        self.end = start_us + dur_us
        self.nbytes = len(data)
        # the stream as built: bytes of every 16-bit word swapped, a mark is 1 bits, MSB first
        raw = bytes(data[i ^ 1] for i in range(len(data)))
        bits = bin(int.from_bytes(raw, "big"))[2:].zfill(len(raw) * 8)
        self.us_per_bit = dur_us / float(len(bits))
        body = bits.strip("0")
        # inside a mark the carrier is dark for half a period (6 bits); 13 dark bits are a space
        self.marks = [m for m in re.split("0{13,}", body) if m]
        self.spaces = re.findall("0{13,}", body)

    def code(self):
        """The 32 bits of an NEC type frame (header mark, 32 bit marks, end mark)"""
        if len(self.marks) != 34:
            return None
        v = 0
        for sp in self.spaces[1:33]:
            v = (v << 1) | (1 if len(sp) * self.us_per_bit > 1100 else 0)
        return v


class Tx:
    """The mock transmitter's output since the last mark()"""

    def __init__(self, hub):
        self.log = os.path.join(hub.mock_dir, "i2s_tx_log")
        self.raw = os.path.join(hub.mock_dir, "i2s_tx")
        self.lines = 0
        self.offset = 0

    def _read(self):
        lines = []
        if os.path.exists(self.log):
            with open(self.log) as f:
                lines = [ln.split() for ln in f.read().splitlines() if ln.strip()]
        data = b""
        if os.path.exists(self.raw):
            with open(self.raw, "rb") as f:
                data = f.read()
        return lines, data

    def mark(self):
        lines, data = self._read()
        self.lines, self.offset = len(lines), len(data)

    def frames(self):
        lines, data = self._read()
        out, off = [], self.offset
        for ln in lines[self.lines:]:
            start, nbytes, dur = int(ln[0]), int(ln[1]), int(ln[2])
            out.append(Frame(start, dur, data[off:off + nbytes]))
            off += nbytes
        return out

    def take(self):
        """The frames since the last mark() or take(): the next take() starts after them"""
        out = self.frames()
        self.lines += len(out)
        self.offset += sum(f.nbytes for f in out)
        return out

    def wait_quiet(self, quiet=0.45, timeout=8.0):
        """Returns the frames once nothing new went out for `quiet` seconds"""
        t_end = time.time() + timeout
        last, last_change = -1, time.time()
        while time.time() < t_end:
            n = len(self._read()[0])
            if n != last:
                last, last_change = n, time.time()
            elif time.time() - last_change >= quiet:
                break
            time.sleep(0.02)
        return self.frames()


class Keys:
    """Key events on the key channel, as hub_rf sends them"""

    def __init__(self, path):
        self.path = path
        self.seq = 0
        # when each event of the last play() really went out (ms after its start): on a loaded
        # machine this process wakes late, and a release sent 150 ms after its planned time made
        # the Hub look late. Checks of what the Hub does after an event count from these.
        self.t0, self.sent_ms = None, []

    def send(self, action, command, dev=TV):
        self.seq += 1
        if self.t0 is not None:
            self.sent_ms.append((time.monotonic() - self.t0) * 1000.0)
        s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        try:
            s.sendto(json.dumps({"seq": self.seq, "ts": int(time.monotonic() * 1000), "slot": 1, "button": command,
                                 "action": action, "deviceId": dev, "command": command}).encode(), self.path)
        finally:
            s.close()

    def play(self, events, dev=TV):
        """events: (ms after the start, action, command[, device]); returns the start (us)"""
        t0 = time.monotonic()
        self.t0, self.sent_ms = t0, []
        for ev in events:
            delay = t0 + ev[0] / 1000.0 - time.monotonic()
            if delay > 0:
                time.sleep(delay)
            self.send(ev[1], ev[2], ev[3] if len(ev) > 3 else dev)
        return int(t0 * 1e6)


def kinds(frames):
    return "".join("S" if len(f.marks) == 34 else ("r" if len(f.marks) == 2 else "?") for f in frames)


def rc5_value(frame):
    """The 13 bits of an RC5 frame as the keycode has them (None: no RC5 frame). On the wire it
    is 14 bits of two 889 us halves each, a 0 a mark then a space, a 1 a space then a mark; the
    first bit is the start bit 1, whose space half is the idle line before the frame."""
    halves = [0]
    for i, mark in enumerate(frame.marks):
        halves += [1] * int(round(len(mark) * frame.us_per_bit / 889.0))
        if i < len(frame.spaces):
            halves += [0] * int(round(len(frame.spaces[i]) * frame.us_per_bit / 889.0))
    if len(halves) == 27:
        halves.append(0)   # a last bit 0 ends on a space, which the frame reader drops
    if len(halves) != 28:
        return None
    v = 0
    for first, second in zip(halves[0::2], halves[1::2]):
        if first == second:
            return None
        v = (v << 1) | second
    return v & 0x1FFF if v & 0x2000 else None


def max_start_gap_ms(frames):
    return max([(b.start - a.start) / 1000.0 for a, b in zip(frames, frames[1:])] or [0.0])


def overlaps(frames):
    return [(i, (a.end - b.start) / 1000.0) for i, (a, b) in enumerate(zip(frames, frames[1:])) if b.start < a.end - 1000]


def back_to_back(frames):
    """Whether the frames follow each other at the repeat period: nearly all of them do (the median),
    and no gap is long enough for a frame left out (twice the period). One stall of a loaded test
    host in between is not the Hub's."""
    gaps = [(b.start - a.start) / 1000.0 for a, b in zip(frames, frames[1:])]
    return bool(gaps) and median(gaps) <= PRONTO_REPEAT_MS + 10 and max(gaps) <= PRONTO_REPEAT_MS + STALL_MS


def median(values):
    v = sorted(values)
    return v[len(v) // 2] if v else 0.0


def test_held_key(hub, tx, keys, ws):
    print("[*] 1. held key: press, hold every 300 ms, release at 1.5 s")
    tx.mark()
    ws.drain(0.2)
    t0 = keys.play([(0, "press", "VolumeUp"), (300, "hold", "VolumeUp"), (600, "hold", "VolumeUp"),
                    (900, "hold", "VolumeUp"), (1200, "hold", "VolumeUp"), (1500, "release", "VolumeUp")], dev=HELD)
    fr = tx.wait_quiet()
    k = kinds(fr)
    check(len(fr) >= 12 and k[0] == "S" and set(k[1:]) == {"r"},
          "the start sequence once, then only the repeat sequence (%s)" % k)
    if not fr:
        return
    check((fr[0].start - t0) / 1000.0 < MARGIN_MS, "the first frame starts at the press (%.0f ms)" % ((fr[0].start - t0) / 1000.0))
    gap = max_start_gap_ms(fr)
    check(back_to_back(fr), "frames back to back: a start every %.1f ms, none left out (max %.1f ms)" % (PRONTO_REPEAT_MS, gap))
    release_ms = keys.sent_ms[-1]   # planned at 1500
    last_start = (fr[-1].start - t0) / 1000.0
    last_end = (fr[-1].end - t0) / 1000.0
    check(last_end >= release_ms - MARGIN_MS, "frames go on until the release (last ends at %.0f ms)" % last_end)
    check(last_start <= release_ms + MARGIN_MS, "nothing starts after the release (last starts at %.0f ms)" % last_start)
    check(not overlaps(fr), "no stream overlaps the next", str(overlaps(fr)))
    rep = [(b.start - a.start) / 1000.0 for a, b in zip(fr[1:], fr[2:])]
    check(PRONTO_REPEAT_MS - 1.5 <= median(rep) <= PRONTO_REPEAT_MS + 10,
          "the repeat sequence at the code's own period %.1f ms (median %.1f ms)" % (PRONTO_REPEAT_MS, median(rep)))


def test_press_does_not_block(hub, tx, keys, ws):
    print("[*] 2. quick tap: release 30 ms after the press")
    tx.mark()
    ws.drain(0.3)
    t_press = time.monotonic()
    keys.send("press", "VolumeUp")
    time.sleep(0.03)
    keys.send("release", "VolumeUp")
    t_rel_event = None
    t_end = time.time() + 2.0
    while time.time() < t_end:
        m = ws.recv_json(0.5)
        if m and m.get("type") == "button" and m.get("action") == "release":
            t_rel_event = time.monotonic()
            break
    fr = tx.wait_quiet()
    check(kinds(fr) == "S", "exactly the start sequence went out (%s)" % kinds(fr))
    took = (t_rel_event - t_press) * 1000.0 if t_rel_event else -1
    check(t_rel_event is not None and fr and took < 0.8 * fr[0].dur / 1000.0,
          "the release is taken while the frame is on air (%.0f ms after the press; the frame lasts %.0f ms)"
          % (took, fr[0].dur / 1000.0 if fr else 0))


def test_lost_release(hub, tx, keys, log_path):
    print("[*] 3. lost release: press, two holds, then nothing")
    tx.mark()
    t0 = keys.play([(0, "press", "VolumeUp"), (300, "hold", "VolumeUp"), (600, "hold", "VolumeUp")], dev=HELD)
    fr = tx.wait_quiet(quiet=0.6)
    if not fr:
        check(False, "frames went out")
        return
    stop_ms = keys.sent_ms[-1] + DEADLINE_MS   # the last hold, planned at 600
    last_start = (fr[-1].start - t0) / 1000.0
    last_end = (fr[-1].end - t0) / 1000.0
    check(last_end >= stop_ms - MARGIN_MS,
          "it goes on for %d ms after the last hold (last frame ends at %.0f ms)" % (DEADLINE_MS, last_end))
    check(last_start <= stop_ms + MARGIN_MS,
          "it stops by itself: nothing starts after %d ms (last starts at %.0f ms)" % (stop_ms, last_start))
    check(back_to_back(fr) and kinds(fr)[1:].count("r") == len(fr) - 1,
          "back to back until then (%s)" % kinds(fr))
    with open(log_path, "rb") as f:
        text = f.read().decode("utf-8", "replace")
    check("no hold or release for %d ms" % DEADLINE_MS in text, "the stop is logged")


def test_old_remote_timing(hub, tx, keys):
    print("[*] 4. old remote timing: first hold after 450 ms, then every 150 ms")
    tx.mark()
    events = [(0, "press", "VolumeUp")] + [(t, "hold", "VolumeUp") for t in range(450, 1500, 150)] + [(1500, "release", "VolumeUp")]
    t0 = keys.play(events, dev=HELD)
    fr = tx.wait_quiet()
    gap = max_start_gap_ms(fr)
    k = kinds(fr)
    check(len(fr) >= 12 and back_to_back(fr),
          "no stop in between: %d frames, max start-to-start %.1f ms" % (len(fr), gap))
    check(k[:1] == "S" and set(k[1:]) == {"r"}, "one start sequence, then repeats (%s)" % k)
    if fr:
        check((fr[-1].end - t0) / 1000.0 >= keys.sent_ms[-1] - MARGIN_MS,
              "until the release (last ends at %.0f ms, released at %.0f)" % ((fr[-1].end - t0) / 1000.0, keys.sent_ms[-1]))


def test_second_key(hub, tx, keys):
    print("[*] 5. a second key pressed while the first is held")
    tx.mark()
    t0 = keys.play([(0, "press", "VolumeUp"), (300, "hold", "VolumeUp"), (500, "press", "VolumeDown"),
                    (800, "hold", "VolumeDown"), (900, "release", "VolumeUp"), (1100, "hold", "VolumeDown"),
                    (1300, "release", "VolumeDown")], dev=HELD)
    fr = tx.wait_quiet()
    k = kinds(fr)
    starts = [i for i, c in enumerate(k) if c == "S"]
    check(len(starts) == 2 and starts[0] == 0 and "?" not in k, "two start sequences, each followed by repeats (%s)" % k)
    if len(starts) != 2:
        return
    a, b = fr[0], fr[starts[1]]
    check(a.code() is not None and b.code() is not None and a.code() != b.code(),
          "the second start sequence is the second key's code (%s, %s)"
          % ("%08X" % a.code() if a.code() is not None else None, "%08X" % b.code() if b.code() is not None else None))
    b_ms = (b.start - t0) / 1000.0
    pressed_ms = keys.sent_ms[2]   # VolumeDown, planned at 500
    check(pressed_ms <= b_ms <= pressed_ms + PRONTO_REPEAT_MS + MARGIN_MS,
          "the second key starts when the first key's frame on air is out (%.0f ms, pressed at %.0f)" % (b_ms, pressed_ms))
    check(not overlaps(fr), "no stream overlaps the next", str(overlaps(fr)))
    check(back_to_back(fr), "back to back across the change (max %.1f ms)" % max_start_gap_ms(fr))
    last_end = (fr[-1].end - t0) / 1000.0
    check(last_end >= keys.sent_ms[-1] - MARGIN_MS,
          "the first key's late release does not stop the second (last frame ends at %.0f ms, released at %.0f)"
          % (last_end, keys.sent_ms[-1]))


def test_taps_and_sequences(hub, tx, keys, ws):
    print("[*] 6. taps and command lists: one start sequence each")
    tx.mark()
    t0 = time.monotonic()
    st, r = hub.http_post("/api/ir-send", {"deviceId": TV, "command": "VolumeUp"}, timeout=5)
    took = (time.monotonic() - t0) * 1000.0
    fr = tx.wait_quiet()
    check(st == 200 and kinds(fr) == "S", "a tap: one start sequence (%s)" % kinds(fr), "%s %s" % (st, r))
    check(fr and took >= fr[0].dur / 1000.0 - 5, "the tap returns when the frame is out (%.0f ms)" % took)

    tx.mark()
    ws.send_json({"action": "send_command", "deviceId": TV, "commands": ["VolumeUp", "VolumeDown"], "delay_secs": 0.2, "msgId": 61})
    ack, _ = ws.wait_for("ack", 5, lambda m: m.get("msgId") == 61)
    fr = tx.wait_quiet()
    codes = [f.code() for f in fr]
    check(ack is not None and ack.get("ok") is True and kinds(fr) == "SS" and codes[0] != codes[1],
          "a list of two commands: two start sequences (%s)" % kinds(fr), str(ack))

    tx.mark()
    st, r = hub.http_post("/api/activity", {"activity": "10"})
    fr = tx.wait_quiet(quiet=1.0, timeout=15)
    check(st == 200 and kinds(fr) == "SS", "an activity start (PowerOn, InputHdmi1): one start sequence per step (%s)" % kinds(fr),
          "%s %s" % (st, r))

    tx.mark()
    res = {}

    def tap():
        time.sleep(0.4)
        res["t"] = now_us()
        res["r"] = hub.http_post("/api/ir-send", {"deviceId": TV, "command": "VolumeDown"}, timeout=5)

    th = threading.Thread(target=tap)
    th.start()
    t0 = keys.play([(0, "press", "VolumeUp"), (300, "hold", "VolumeUp"), (600, "hold", "VolumeUp"),
                    (900, "hold", "VolumeUp"), (1200, "release", "VolumeUp")])
    th.join()
    fr = tx.wait_quiet()
    k = kinds(fr)
    starts = [i for i, c in enumerate(k) if c == "S"]
    check(len(starts) == 2 and starts[1] == len(fr) - 1 and set(k[1:-1]) <= {"r"},
          "a tap while a key is held: the key ends, the tap's start sequence is the last frame (%s)" % k)
    if len(starts) == 2:
        tap_ms = (fr[-1].start - res["t"]) / 1000.0
        check(0 <= tap_ms <= PRONTO_REPEAT_MS + MARGIN_MS and not overlaps(fr),
              "the tap waits only for the frame on air (starts %.0f ms after the request)" % tap_ms)


def test_hold_secs(hub, tx, keys, ws):
    print("[*] 7. hold_secs of send_command")
    tx.mark()
    ws.drain(0.2)
    t0 = now_us()
    ws.send_json({"action": "send_command", "deviceId": TV, "command": "VolumeUp", "hold_secs": 1.2, "msgId": 71})
    ack, _ = ws.wait_for("ack", 5, lambda m: m.get("msgId") == 71)
    fr = tx.wait_quiet()
    k = kinds(fr)
    check(ack is not None and ack.get("ok") is True and len(fr) >= 9 and k[:1] == "S" and set(k[1:]) == {"r"},
          "the command repeats while it is held (%s)" % k, str(ack))
    if fr:
        last_end = (fr[-1].end - t0) / 1000.0
        check(1200 - MARGIN_MS <= last_end <= 1200 + PRONTO_REPEAT_MS + 2 * MARGIN_MS and back_to_back(fr),
              "for 1.2 s, back to back (last frame ends at %.0f ms)" % last_end)

    time.sleep(0.3)
    tx.mark()
    t0 = now_us()
    st, r = hub.http_post("/api/activity-test-sequence", {"steps": [
        {"type": "Command", "deviceId": PLAYER, "command": "PowerToggle", "hold": 1200}]}, timeout=10)
    fr = tx.wait_quiet()
    k = kinds(fr)
    last_end = (fr[-1].end - t0) / 1000.0 if fr else 0
    check(st == 200 and k[:1] == "S" and set(k[1:]) == {"r"} and last_end >= 1200 - MARGIN_MS
          and back_to_back(fr),
          "a step holds PowerToggle for 1.2 s (%s, last frame ends at %.0f ms)" % (k, last_end), str(r))

    time.sleep(0.3)
    tx.mark()
    st, _ = hub.http_post("/api/ir-send", {"deviceId": PLAYER, "command": "PowerToggle"}, timeout=10)
    tap = kinds(tx.wait_quiet())
    time.sleep(0.3)
    tx.mark()
    keys.play([(0, "press", "PowerToggle"), (300, "hold", "PowerToggle"), (600, "hold", "PowerToggle"),
               (900, "release", "PowerToggle")], dev=PLAYER)
    k = kinds(tx.wait_quiet())
    check(st == 200 and tap and k == tap, "a remote that keeps PowerToggle pressed sends one tap (%s, a tap: %s)" % (k, tap))


def test_repeat_formats(hub, tx, keys):
    print("[*] 8. a code without a repeat sequence, an NEC type code, a Sony code")
    tx.mark()
    keys.play([(0, "press", "Whole", "9"), (300, "hold", "Whole", "9"), (600, "hold", "Whole", "9"), (800, "release", "Whole", "9")])
    fr = tx.wait_quiet()
    check(len(fr) >= 6 and all(f.code() == WHOLE_CODE for f in fr),
          "no repeat sequence: every frame is the whole code (%d frames, %s)"
          % (len(fr), sorted(set("%08X" % f.code() if f.code() is not None else "?" for f in fr))))
    per = [(b.start - a.start) / 1000.0 for a, b in zip(fr, fr[1:])]
    check(per and WHOLE_MS - 1.5 <= median(per) <= WHOLE_MS + 10 and abs(fr[0].dur / 1000.0 - WHOLE_MS) <= 1.5,
          "repeated at the frame's own length %.1f ms: stream %.1f ms, median start-to-start %.1f ms"
          % (WHOLE_MS, fr[0].dur / 1000.0 if fr else 0, median(per)))

    tx.mark()
    keys.play([(0, "press", "Nec", "9"), (300, "hold", "Nec", "9"), (600, "hold", "Nec", "9"), (800, "release", "Nec", "9")])
    fr = tx.wait_quiet()
    k = kinds(fr)
    check(len(fr) >= 6 and k[0] == "S" and set(k[1:]) == {"r"} and fr[0].code() == 0x20DF40BF,
          "NEC type: the frame once, then the repeat code (%s)" % k)
    rep = [(b.start - a.start) / 1000.0 for a, b in zip(fr[1:], fr[2:])]
    check(rep and NEC_REPEAT_MS - 1.5 <= median(rep) <= NEC_REPEAT_MS + 10,
          "the repeat code every %.1f ms (median %.1f ms)" % (NEC_REPEAT_MS, median(rep)))

    tx.mark()
    keys.play([(0, "press", "Nec32", "9"), (300, "hold", "Nec32", "9"), (500, "release", "Nec32", "9")])
    fr = tx.wait_quiet()
    k = kinds(fr)
    rep = [(b.start - a.start) / 1000.0 for a, b in zip(fr[1:], fr[2:])]
    check(len(fr) >= 6 and k[0] == "S" and set(k[1:]) == {"r"},
          "NEC 32 Bit (<45 ms repeat): start then repeats (%s)" % k)
    check(rep and NEC32_REPEAT_MS - 1.5 <= median(rep) <= NEC32_REPEAT_MS + 1.5,
          "NEC 32 Bit repeat every %.1f ms (not padded >=45 ms; median %.1f ms)"
          % (NEC32_REPEAT_MS, median(rep)))

    # Sony: single 45 ms frames (13 marks each), at least three for a press
    tx.mark()
    keys.play([(0, "press", "Sony", "9"), (300, "hold", "Sony", "9"), (500, "release", "Sony", "9")])
    fr = tx.wait_quiet()
    marks = [len(f.marks) for f in fr]
    check(len(fr) >= 6 and set(marks) == {13},
          "Sony: single frames while held (marks per stream %s)" % marks)
    rep = [(b.start - a.start) / 1000.0 for a, b in zip(fr[1:], fr[2:])]
    check(rep and 45 - 1.5 <= median(rep) <= 45 + 10, "one frame every 45 ms (median %.1f ms)" % median(rep))


def test_capture_mode(hub, tx, keys):
    print("[*] 9. capture mode on while a key is held")
    rx = os.path.join(hub.mock_dir, "i2s_rx")
    with open(rx, "wb") as f:
        f.write(b"\xff" * 4096)   # the line is idle
    ws = hub.ws()
    ws.recv_json(5)
    st, r = hub.http_post("/api/ir-capture", {"enabled": True})
    check(st == 200 and r.get("ir_capture") is True, "capture mode on", "%s %s" % (st, r))
    ws.drain(0.5)
    tx.mark()
    nec = nec_timings(0x20DF10EF)
    light = ir_rx_bitstream(nec, idle_before_bytes=1024, idle_after_us=200000)

    def own_light():
        # what the receiver sees of the Hub's own blaster: light between two frames of the hold
        for at in (0.23, 0.53, 0.83):
            time.sleep(max(0.0, t_start + at - time.monotonic()))
            append_rx(rx, light)

    t_start = time.monotonic()
    th = threading.Thread(target=own_light)
    th.start()
    keys.play([(0, "press", "VolumeUp"), (300, "hold", "VolumeUp"), (600, "hold", "VolumeUp"),
               (900, "hold", "VolumeUp"), (1100, "release", "VolumeUp")], dev=HELD)
    th.join()
    fr = tx.wait_quiet()
    leaked = [m for m in ws.drain(0.6) if m.get("type") == "ir_received"]
    check(len(fr) >= 9, "the key was held (%d frames)" % len(fr))
    check(leaked == [], "no ir_received event from the Hub's own held key", "%d event(s)" % len(leaked))
    time.sleep(0.2)   # the capture also drops 100 ms after a send
    append_rx(rx, light)
    msg, frames = ws.wait_for("ir_received", 5)
    check(msg is not None, "after the release the next press is received", str(frames)[:200])
    hub.http_post("/api/ir-capture", {"enabled": False})
    ws.close()


def test_wait_for_hold(hub, tx, keys, log_path):
    print("[*] 10. pressMinRepeats 0: repeats wait for the first hold")
    tx.mark()
    t0 = keys.play([(0, "press", "VolumeUp"), (300, "hold", "VolumeUp"), (600, "hold", "VolumeUp"),
                    (900, "hold", "VolumeUp"), (1100, "release", "VolumeUp")])
    fr = tx.wait_quiet()
    k = kinds(fr)
    check(len(fr) >= 8 and k[0] == "S" and set(k[1:]) == {"r"}, "held: the start sequence, then repeats (%s)" % k)
    if len(fr) >= 2:
        first_r = (fr[1].start - t0) / 1000.0
        check(300 - 5 <= first_r <= 300 + MARGIN_MS,
              "nothing between the start sequence and the first hold: the first repeat at %.0f ms (hold at 300)" % first_r)
        gap = max_start_gap_ms(fr[1:])
        check(back_to_back(fr[1:]), "then back to back (max start-to-start %.1f ms)" % gap)
        last_end = (fr[-1].end - t0) / 1000.0
        check(1100 - MARGIN_MS <= last_end <= 1100 + PRONTO_REPEAT_MS + MARGIN_MS,
              "until the release (last frame ends at %.0f ms)" % last_end)

    time.sleep(0.3)
    tx.mark()
    keys.play([(0, "press", "VolumeUp"), (200, "release", "VolumeUp")])
    fr = tx.wait_quiet()
    check(kinds(fr) == "S", "released before any hold: the start sequence alone (%s)" % kinds(fr))

    time.sleep(0.3)
    tx.mark()
    keys.play([(0, "press", "VolumeUp")])
    fr = tx.wait_quiet(quiet=DEADLINE_MS / 1000.0 + 0.3)
    with open(log_path, "rb") as f:
        text = f.read().decode("utf-8", "replace")
    check(kinds(fr) == "S" and "no hold or release for %d ms, stopped after 1 frame(s)" % DEADLINE_MS in text,
          "no hold and no release: the start sequence alone, the stop logged (%s)" % kinds(fr))

    time.sleep(0.3)
    tx.mark()
    t0 = keys.play([(0, "press", "VolumeUp"), (200, "press", "VolumeDown"), (250, "release", "VolumeUp"),
                    (400, "release", "VolumeDown")])
    fr = tx.wait_quiet()
    k = kinds(fr)
    b_ms = (fr[1].start - t0) / 1000.0 if len(fr) == 2 else -1
    check(k == "SS" and 200 - 5 <= b_ms <= 200 + MARGIN_MS,
          "a key pressed while the first waits starts at once (%s, the second at %.0f ms, pressed at 200)" % (k, b_ms))


def test_drain_error_stops_hold(hub, tx, keys, log_path):
    print("[*] 11. a drain error ends the held key cleanly")
    with open(log_path, "rb") as f:
        log_off = len(f.read())
    tx.mark()
    err_path = os.path.join(hub.mock_dir, "i2s_tx_drain_err")
    with open(err_path, "w") as f:
        f.write("%d\n" % errno.ETIMEDOUT)
    keys.play([(0, "press", "VolumeUp"), (300, "hold", "VolumeUp"), (600, "release", "VolumeUp")], dev=HELD)
    fr = tx.wait_quiet(quiet=0.5)
    if os.path.exists(err_path):
        os.unlink(err_path)
    with open(log_path, "rb") as f:
        f.seek(log_off)
        new_log = f.read().decode("utf-8", "replace")
    check(len(fr) == 1 and ("send failed (%d) after 1 frame(s)" % -errno.ETIMEDOUT) in new_log,
          "held key stops after failed start frame and logs send failed (%d frame(s))" % len(fr), new_log.strip())

    time.sleep(0.3)
    with open(log_path, "rb") as f:
        log_off = len(f.read())
    tx.mark()
    with open(err_path, "w") as f:
        f.write("%d 2\n" % errno.ETIMEDOUT)
    # held until the error came: a fixed release at 600 ms came first when the machine stood still for 0.5 s
    keys.play([(0, "press", "VolumeUp"), (300, "hold", "VolumeUp")], dev=HELD)
    for _ in range(20):
        time.sleep(0.25)
        with open(log_path, "rb") as f:
            f.seek(log_off)
            if b"send failed" in f.read():
                break
        keys.send("hold", "VolumeUp", HELD)
    keys.send("release", "VolumeUp", HELD)
    fr = tx.wait_quiet(quiet=0.5)
    if os.path.exists(err_path):
        os.unlink(err_path)
    with open(log_path, "rb") as f:
        f.seek(log_off)
        new_log = f.read().decode("utf-8", "replace")
    check(len(fr) == 3 and kinds(fr) == "Srr" and ("send failed (%d) after 3 frame(s)" % -errno.ETIMEDOUT) in new_log,
          "held key stops after failed second repeat and logs send failed (%s)" % kinds(fr), new_log.strip())

    time.sleep(0.3)
    with open(log_path, "rb") as f:
        log_off = len(f.read())
    tx.mark()
    with open(err_path, "w") as f:
        f.write("%d 3\n" % errno.ETIMEDOUT)
    keys.play([(0, "press", "Finish"), (20, "release", "Finish")], dev="9")
    fr = tx.wait_quiet(quiet=0.5)
    if os.path.exists(err_path):
        os.unlink(err_path)
    with open(log_path, "rb") as f:
        f.seek(log_off)
        new_log = f.read().decode("utf-8", "replace")
    check(len(fr) == 4 and fr[0].marks != fr[3].marks and ("send failed (%d) after 4 frame(s)" % -errno.ETIMEDOUT) in new_log,
          "held finish key counts finish frame on failed drain (%d frame(s))" % len(fr), new_log.strip())

    start_err_path = os.path.join(hub.mock_dir, "i2s_tx_start_err")
    for skip, want in ((0, 0), (1, 1), (3, 3)):
        time.sleep(0.3)
        with open(log_path, "rb") as f:
            log_off = len(f.read())
        tx.mark()
        with open(start_err_path, "w") as f:
            f.write("%d %d\n" % (errno.EIO, skip))
        keys.play([(0, "press", "Finish"), (20, "release", "Finish")], dev="9")
        fr = tx.wait_quiet(quiet=0.5)
        if os.path.exists(start_err_path):
            os.unlink(start_err_path)
        with open(log_path, "rb") as f:
            f.seek(log_off)
            new_log = f.read().decode("utf-8", "replace")
        check(len(fr) == want and ("send failed (-6) after %d frame(s)" % want) in new_log,
              "held finish key stops without counting unqueued part (skip=%d, frames=%d)" % (skip, len(fr)),
              new_log.strip())


def log_text(log_path):
    with open(log_path, "rb") as f:
        return f.read().decode("utf-8", "replace")


def silences_ms(frames):
    """The silence before each frame after the first: its start minus the end of the one before"""
    return [(b.start - a.end) / 1000.0 for a, b in zip(frames, frames[1:])]


def check_beat(tx, keys, label, dev, command, press_frames, step_frames, first, beat, until=1400):
    """Holds at `first`, then every `beat` ms, until `until`; the release 60 ms after the last.
    Every step must start at a hold, after at least a step's length of silence, and nothing may
    start after the release."""
    holds = list(range(first, until, beat))
    release = holds[-1] + 60
    tx.mark()
    t0 = keys.play([(0, "press", command, dev)] + [(h, "hold", command, dev) for h in holds]
                   + [(release, "release", command, dev)])
    fr = tx.wait_quiet()
    hold_sent, release_sent = keys.sent_ms[1:-1], keys.sent_ms[-1]
    steps = fr[press_frames:]
    groups = [steps[i:i + step_frames] for i in range(0, len(steps), step_frames)]
    if len(fr) < press_frames + step_frames or len(steps) % step_frames:
        check(False, "%s: the press, then whole steps (%d frames)" % (label, len(fr)))
        return []
    step_ms = sum(f.dur for f in fr[:step_frames]) / 1000.0   # the press starts with one step
    starts = [(g[0].start - t0) / 1000.0 for g in groups]
    # the silence before each step: from the end of the frame before it
    before = [(g[0].start - p.end) / 1000.0 for g, p in zip(groups, [fr[press_frames - 1]] + [g[-1] for g in groups[:-1]])]
    at_hold = all(any(h - 5 <= at <= h + MARGIN_MS for h in hold_sent) for at in starts)
    check(len(groups) >= 3, "%s: %d steps of %d frame(s) after a press of %d (%d frames)"
          % (label, len(groups), step_frames, press_frames, len(fr)))
    check(at_hold, "%s: each step starts at a hold (%s ms; holds at %s)"
          % (label, ["%.0f" % a for a in starts], ["%.0f" % h for h in hold_sent]))
    check(min(before) >= step_ms - 1, "%s: at least a step's length (%.0f ms) of silence before every step (%s ms)"
          % (label, step_ms, ["%.0f" % b for b in before]))
    # a step of several frames that started at the last hold is sent whole, past the release too
    late = [at for at in starts if at > release_sent + 5]
    check(not late, "%s: no step starts after the release at %.0f ms (%s)" % (label, release_sent, late))
    return starts


def test_repeat_per_hold(hub, tx, keys, ws, log_path):
    print("[*] 12. repeatPerHold: one step per hold instead of a stream")
    # the TV's press at pressMinRepeats 1 is the start sequence and one repeat (about 220 ms); a
    # step is its shortest press, the start sequence alone (about 110 ms). The hold at 300 comes
    # about 80 ms after the press: too soon, dropped; the holds at 600 and 900 step.
    tx.mark()
    t0 = keys.play([(0, "press", "VolumeUp"), (300, "hold", "VolumeUp"), (600, "hold", "VolumeUp"),
                    (900, "hold", "VolumeUp"), (1000, "release", "VolumeUp")], dev=STEP)
    fr = tx.wait_quiet()
    k = kinds(fr)
    check(k == "SrSS", "held: the press, then one start sequence per hold after a step's length of silence (%s)" % k)
    if k == "SrSS":
        ok = True
        for f, hold_ms in zip(fr[2:], keys.sent_ms[2:4]):
            at = (f.start - t0) / 1000.0
            ok = ok and hold_ms - 5 <= at <= hold_ms + MARGIN_MS
        check(ok, "each step goes out at its hold (%s ms, holds at %s)"
              % (["%.0f" % ((f.start - t0) / 1000.0) for f in fr[2:]], ["%.0f" % h for h in keys.sent_ms[2:4]]))
        gaps = silences_ms(fr[1:])
        check(min(gaps) >= fr[0].dur / 1000.0 - 1,
              "a step's length (%.0f ms) of silence before every step (%s ms)"
              % (fr[0].dur / 1000.0, ["%.0f" % g for g in gaps]))

    # a hold while the press is on air is dropped: the first step waits for the next hold
    time.sleep(0.3)
    tx.mark()
    t0 = keys.play([(0, "press", "VolumeUp"), (100, "hold", "VolumeUp"), (400, "hold", "VolumeUp"),
                    (500, "release", "VolumeUp")], dev=STEP)
    fr = tx.wait_quiet()
    k = kinds(fr)
    at = (fr[2].start - t0) / 1000.0 if len(fr) == 3 else -1
    check(k == "SrS" and keys.sent_ms[2] - 5 <= at <= keys.sent_ms[2] + MARGIN_MS,
          "a hold during the press is dropped (%s, the step at %.0f ms, second hold at %.0f)" % (k, at, keys.sent_ms[2]))

    time.sleep(0.3)
    tx.mark()
    keys.play([(0, "press", "VolumeUp"), (150, "release", "VolumeUp")], dev=STEP)
    fr = tx.wait_quiet()
    check(kinds(fr) == "Sr", "released before any hold: the press alone (%s)" % kinds(fr))

    time.sleep(0.3)
    tx.mark()
    t0 = keys.play([(0, "press", "VolumeUp"), (400, "hold", "VolumeUp")], dev=STEP)
    fr = tx.wait_quiet(quiet=(DEADLINE_MS + 300) / 1000.0 + 0.3)
    check(kinds(fr) == "SrS" and "no hold or release for %d ms, stopped after 3 frame(s)" % (DEADLINE_MS + 300) in log_text(log_path),
          "a lost release: the step of its last hold, then it stops, logged (%s)" % kinds(fr))

    # a dropped hold still keeps the key alive: without it the key would end 900 ms after the
    # press (600 + 300), before the hold at 1000
    time.sleep(0.3)
    log_mark = len(log_text(log_path))
    tx.mark()
    t0 = keys.play([(0, "press", "VolumeUp"), (260, "hold", "VolumeUp"), (1000, "hold", "VolumeUp"),
                    (1100, "release", "VolumeUp")], dev=STEP)
    fr = tx.wait_quiet()
    at = (fr[-1].start - t0) / 1000.0 if fr else -1
    check(kinds(fr) == "SrS" and keys.sent_ms[2] - 5 <= at <= keys.sent_ms[2] + MARGIN_MS
          and "no hold or release" not in log_text(log_path)[log_mark:],
          "a hold too soon after the press is dropped and still keeps the key alive (%s, the step at %.0f ms, hold at %.0f)"
          % (kinds(fr), at, keys.sent_ms[2]))

    # Sony: a press is three frames at least, and so is every step
    time.sleep(0.3)
    tx.mark()
    keys.play([(0, "press", "Sony", AMP_STEP), (300, "hold", "Sony", AMP_STEP), (600, "hold", "Sony", AMP_STEP),
               (700, "release", "Sony", AMP_STEP)])
    fr = tx.wait_quiet()
    starts = [(f.start - fr[0].start) / 1000.0 for f in fr] if fr else []
    groups = len([1 for a, b in zip(starts, starts[1:]) if b - a > 45 + MARGIN_MS]) + 1 if starts else 0
    check(len(fr) == 9 and groups == 3, "Sony: the press and two steps of three frames each (%d frames, %d groups)"
          % (len(fr), groups))

    # the field: kept by the loader, set and removed by device-save
    def inv():
        st, r = hub.http_get("/api/inventory")
        return {str(d.get("id")): d for d in (r.get("devices") or [])} if st == 200 else {}
    check(inv().get(STEP, {}).get("repeatPerHold") is True and "repeatPerHold" not in inv().get(HELD, {}),
          "the loader keeps repeatPerHold and adds none")
    st, _ = hub.http_post("/api/device-save", {"deviceId": HELD, "repeatPerHold": True})
    check(st == 200 and inv().get(HELD, {}).get("repeatPerHold") is True, "device-save sets it", str(st))
    st, _ = hub.http_post("/api/device-save", {"deviceId": HELD, "name": "TV held"})
    check(st == 200 and inv().get(HELD, {}).get("repeatPerHold") is True, "a save without it keeps it", str(st))
    st, _ = hub.http_post("/api/device-save", {"deviceId": HELD, "repeatPerHold": False})
    check(st == 200 and "repeatPerHold" not in inv().get(HELD, {}), "false removes it", str(st))

    # a timed hold (send_command with hold_secs) gets no holds: it streams as before
    time.sleep(0.3)
    tx.mark()
    ws.drain(0.2)
    ws.send_json({"action": "send_command", "deviceId": STEP, "command": "VolumeUp", "hold_secs": 1, "msgId": 121})
    ack, _ = ws.wait_for("ack", 5, lambda m: m.get("msgId") == 121)
    fr = tx.wait_quiet()
    check(ack is not None and ack.get("ok") is True and len(fr) >= 8 and back_to_back(fr),
          "a timed hold streams (%d frames, max start-to-start %.1f ms)" % (len(fr), max_start_gap_ms(fr)), str(ack))


def test_repeat_per_hold_beats(hub, tx, keys):
    """Check 12, continued (kept apart from the WebSocket checks: their client answers the Hub's
    keepalive pings only while it reads)"""
    print("[*] 12. repeatPerHold at the beats of other remotes, and a code with a toggle bit")
    # the beats of Companion and BLE remotes (rf_keymap.c, bt_remote.c: 350 ms, then every 140 ms)
    # and of the web UI (180 ms): a hold that comes just after a step is dropped, the next steps
    starts = check_beat(tx, keys, "140 ms beat", STEP, "VolumeUp", 2, 1, 350, 140)
    check(len(starts) >= 2 and all(250 <= b - a <= 310 for a, b in zip(starts, starts[1:])),
          "140 ms beat: a step every other hold (%s ms apart)" % ["%.0f" % (b - a) for a, b in zip(starts, starts[1:])])
    time.sleep(0.3)
    starts = check_beat(tx, keys, "180 ms beat", STEP, "VolumeUp", 2, 1, 180, 180)
    check(len(starts) >= 2 and all(330 <= b - a <= 390 for a, b in zip(starts, starts[1:])),
          "180 ms beat: a step every other hold (%s ms apart)" % ["%.0f" % (b - a) for a, b in zip(starts, starts[1:])])
    time.sleep(0.3)
    check_beat(tx, keys, "Sony, 140 ms beat", AMP_STEP, "Sony", 3, 3, 350, 140)

    # an RC5 "Toggle" code: every step is a new press, with the device's next toggle bit, and the
    # next press goes on from the last step
    time.sleep(0.3)
    tx.mark()
    keys.play([(0, "press", "Rc5", AMP_STEP), (300, "hold", "Rc5", AMP_STEP), (600, "hold", "Rc5", AMP_STEP),
               (900, "hold", "Rc5", AMP_STEP), (1000, "release", "Rc5", AMP_STEP)])
    fr = tx.wait_quiet()
    time.sleep(0.3)
    tx.mark()
    st, _ = hub.http_post("/api/ir-send", {"deviceId": AMP_STEP, "command": "Rc5"}, timeout=10)
    tap = tx.wait_quiet()
    vals = [rc5_value(f) for f in fr]
    hexes = ["None" if v is None else "0x%04X" % v for v in vals]
    press, steps = vals[:3], vals[3:]
    check(len(fr) >= 5 and None not in vals and len(set(press)) == 1,
          "RC5 Toggle: the press (three frames, one bit), then steps (%s)" % hexes)
    if len(fr) >= 5 and None not in vals:
        seq = [press[0]] + steps + [rc5_value(tap[0]) if tap else None]
        check(st == 200 and all(b == a ^ RC5_TOGGLE_BIT for a, b in zip(seq, seq[1:])),
              "RC5 Toggle: the bit flips at every step, and the tap after the hold flips it again (%s)"
              % ["None" if v is None else "0x%04X" % v for v in seq])


def main():
    with tempfile.TemporaryDirectory(prefix="irhold_", dir="/tmp" if os.path.isdir("/tmp") else None) as tmp:
        sock_path = os.path.join(tmp, "keys.sock")
        log_path = os.path.join(tmp, "daemon.log")
        with HubHarness(port=PORT, log_path=log_path, args=["--key-socket", sock_path],
                        extra_config_files={"devices.json": devices()}) as hub:
            with open(os.path.join(hub.mock_dir, "i2s_tx_realtime"), "w") as f:
                f.write("1")
            st, _ = hub.http_post("/api/settings", {"dry_run": False})
            check(st == 200 and os.path.exists(sock_path), "daemon up: real sends through the mock transmitter, key channel bound")
            tx = Tx(hub)
            keys = Keys(sock_path)
            ws = hub.ws()
            ws.recv_json(5)
            test_held_key(hub, tx, keys, ws)
            time.sleep(0.3)
            test_press_does_not_block(hub, tx, keys, ws)
            time.sleep(0.3)
            test_lost_release(hub, tx, keys, log_path)
            time.sleep(0.3)
            test_old_remote_timing(hub, tx, keys)
            time.sleep(0.3)
            test_second_key(hub, tx, keys)
            time.sleep(0.3)
            test_taps_and_sequences(hub, tx, keys, ws)
            time.sleep(0.3)
            test_hold_secs(hub, tx, keys, ws)
            time.sleep(0.3)
            test_repeat_formats(hub, tx, keys)
            time.sleep(0.3)
            test_capture_mode(hub, tx, keys)
            time.sleep(0.3)
            test_wait_for_hold(hub, tx, keys, log_path)
            time.sleep(0.3)
            test_drain_error_stops_hold(hub, tx, keys, log_path)
            time.sleep(0.3)
            test_repeat_per_hold(hub, tx, keys, ws, log_path)
            ws.close()
            time.sleep(0.3)
            test_repeat_per_hold_beats(hub, tx, keys)
    if failed:
        print("[-] test_ir_hold: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] test_ir_hold passed")


if __name__ == "__main__":
    main()
