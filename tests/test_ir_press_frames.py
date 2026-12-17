#!/usr/bin/env python3
"""
An infrared press sends the frames a stock Hub sends (hw_action.c, ir_press_repeat_parts()).

Stock (irmanager.lua generateFromKeyCode, hal ir_send_thread) sends a press of a protocol code
as the start part, then N repeat parts, N = the device's PressMinRepeats from the Logitech
account (3 when the account has none). A keycode with an empty start group has no start part:
its frame is the repeat part, so a press sends it max(N, 1) times. A learned code goes out once.
The command's own "repeats" and the keycode's trailing ":3" do not count. Before, a tap sent the
start sequence only, whatever the device.

The daemon sends for real (dry run off) through the mock transmitter in real time, as in
tests/test_ir_hold.py, whose frame reader this test uses.

Checks:
 1. pressMinRepeats is kept by the loader and shown by GET /api/inventory, a device without it
    gets none; /api/device-save sets it, clamps it to 20, removes it with null and refuses text;
    the web UI's form post sets it and removes it with an empty field
 2. a tap of a "()(code)()" command: pressMinRepeats 1 -> 1 frame, 0 -> 1 frame, absent -> 3;
    a code with a finish group (Microsoft 36 Bit) at pressMinRepeats 0: the frame, then the finish
 3. a tap of a "(code)(Repeat)()" command with pressMinRepeats 1: the frame + 1 repeat code
 4. a learned "F..." command: one send, also without pressMinRepeats
 5. a Sony command with pressMinRepeats 1: 3 single frames (Sony receivers need a repeat)
 6. a held key released at once still sends start + N repeat parts (N 3, the field absent)
 7. an RC5 "Toggle" code goes out with its toggle bit (hw_action.c, toggle_take()): every
    frame of one press has the same bit, the next press of the device the other one, the rest
    of the code unchanged; a held key keeps its press's bit; an RC5 code without "Toggle" goes
    out as stored each time
 8. a code given as it is goes out as one press too (as stock builds one packet for every
    route): POST /api/ir-send with a Pronto code (once and repeat sequence, or repeat only) or
    a G: keycode sends the start part and N repeat parts, N its "repeats", 3 without it,
    "repeats" 0 the start part alone, as a number or as its text; a learned code once; a code without a repeat sequence (a
    Pronto once sequence only, a "(code)()()" keycode) once whatever "repeats"
 9. a Sony code given as Pronto (SIRC timings) gets Sony's three frames, as repeat only and as
    a once and a repeat sequence, also with "repeats" 1
10. POST /api/pronto-blast: the same press, "repeats" its N, 3 without it, 0 the start part
11. a saved "(code)()()" command (no repeat sequence): a tap is the frame once, without
    pressMinRepeats too, as a stock Hub's hal sends a packet without a repeat sequence; held,
    it sends the frame once more for each hold of the remote, not back to back
12. POST /api/ir-test-learned sends the start part alone: a "(code)(Repeat)()" keycode its
    frame without the repeat code, a learned code once, a code with a finish group the frame and
    the finish
13. the Logitech shim (holdAction): press, "hold" every 200 ms, release, to a device at
    pressMinRepeats 0 is one held key, the frame and then repeats from the first hold back to
    back, not one press per message; press and release alone, the frame; "pressrelease" (the
    Hubitat driver's one-message key) the frame
14. MQTT harmony/ir/pronto: one press at N 3, a Pronto once sequence alone once
"""

import errno
import json
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG, WsClient  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402
from test_ir_hold import Keys, Tx, kinds, MARGIN_MS  # noqa: E402

PORT = 8958
LEGACY_PORT = 18958   # the Logitech shim (check 13); test_hbus.py uses 18088
REMOTE_ID = 7654321
failed = 0

TV_CODE = "G:GoVideoO1 32 Bit:()(0x0707FD02)():3"
ONCE_CODE = "G:GoVideoO1 32 Bit:(0x0707FD02)()():3"   # the code in the start group: no repeat part
XBOX_CODE = "G:Toshiba 32 Bit:(0x011B946B)(Repeat)():3"
SONY_CODE = "G:Sony 12 Bit:()(0x481)():3"
FINISH_CODE = "G:Microsoft 36 Bit:()(0x414003D04)(1x400000000):3"   # a finish group, as stock's hal sends
# a learned NEC frame: header, 32 bits, end mark, 40 ms gap (F = carrier in Hz, hex)
RC5_VALUE = 0x140D
RC5_TOGGLE_CODE = "G:Philips RC5 13 Bit Toggle:()(0x%04X)():3" % RC5_VALUE
RC5_PLAIN_CODE = "G:Philips RC5 13 Bit:()(0x%04X)():3" % RC5_VALUE
RC5_TOGGLE_BIT = 0x0800   # bit 11 of the 13 in the code
LEARNED = "F9470P2328S1194" + "".join("P230S%X" % (0x668 if (0x20DF10EF >> (31 - i)) & 1 else 0x230)
                                       for i in range(32)) + "P230S9C40"


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def device(dev_id, name, code, press_min_repeats=None):
    d = {"id": dev_id, "name": name, "type": "IR", "manufacturer": "Example", "model": name,
         "controlPort": 7, "interDeviceDelay": 0, "interKeyDelay": 0, "holdInterKeyDelay": 0,
         "commands": [{"name": "Key", "keyCode": code, "repeats": 3}]}
    if press_min_repeats is not None:
        d["pressMinRepeats"] = press_min_repeats
    return d


def devices():
    with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
        d = json.load(f)
    d["devices"] += [
        device("21", "TvOne", TV_CODE, 1),
        device("22", "TvZero", TV_CODE, 0),
        device("23", "TvUnset", TV_CODE),
        device("24", "XboxOne", XBOX_CODE, 1),
        device("25", "Learned", LEARNED),
        device("26", "SonyOne", SONY_CODE, 1),
        device("27", "XboxUnset", XBOX_CODE),
        device("28", "TextCount", TV_CODE, "2"),
        device("29", "BadCount", TV_CODE, "many"),
        device("30", "BigCount", TV_CODE, 99),
        device("31", "Rc5Toggle", RC5_TOGGLE_CODE),
        device("32", "Rc5Plain", RC5_PLAIN_CODE),
        device("33", "OnceOnly", ONCE_CODE),
        device("34", "FinishZero", FINISH_CODE, 0),
    ]
    return d


def settings():
    with open(os.path.join(SAMPLE_CONFIG, "settings.json")) as f:
        s = json.load(f)
    s["legacy_enabled"] = True
    return s


def inventory(hub):
    st, r = hub.http_get("/api/inventory")
    return {str(d.get("id")): d for d in (r.get("devices") or [])} if st == 200 else {}


def test_field(hub):
    print("[*] 1. the pressMinRepeats field")
    inv = inventory(hub)
    check(inv.get("21", {}).get("pressMinRepeats") == 1 and inv.get("22", {}).get("pressMinRepeats") == 0,
          "kept by the loader (1 and 0)", str({k: inv.get(k, {}).get("pressMinRepeats") for k in ("21", "22")}))
    check("pressMinRepeats" not in inv.get("23", {"pressMinRepeats": "?"}), "none added to a device without it")
    check(inv.get("28", {}).get("pressMinRepeats") == 2, "numeric text loaded as a number")
    check("pressMinRepeats" not in inv.get("29", {"pressMinRepeats": "?"}), "a value that is no number dropped")
    check(inv.get("30", {}).get("pressMinRepeats") == 20, "99 lowered to 20")

    st, _ = hub.http_post("/api/device-save", {"deviceId": "23", "pressMinRepeats": 5})
    check(st == 200 and inventory(hub).get("23", {}).get("pressMinRepeats") == 5, "device-save sets it", str(st))
    st, _ = hub.http_post("/api/device-save", {"deviceId": "23", "name": "TvUnset"})
    check(st == 200 and inventory(hub).get("23", {}).get("pressMinRepeats") == 5, "a save without it keeps it")
    st, _ = hub.http_post("/api/device-save", {"deviceId": "23", "pressMinRepeats": 50})
    check(st == 200 and inventory(hub).get("23", {}).get("pressMinRepeats") == 20, "device-save lowers 50 to 20")
    st, _ = hub.http_post("/api/device-save", {"deviceId": "23", "pressMinRepeats": "abc"})
    check(st == 400 and inventory(hub).get("23", {}).get("pressMinRepeats") == 20, "device-save refuses text (400)", str(st))
    st, _ = hub.http_post("/api/device-save", {"deviceId": "23", "pressMinRepeats": None})
    check(st == 200 and "pressMinRepeats" not in inventory(hub).get("23", {"pressMinRepeats": "?"}),
          "device-save with null removes it", str(st))
    # the legacy web UI posts a form (/ir/device): a number as text sets it, an empty field removes it
    form = {"Content-Type": "application/x-www-form-urlencoded"}
    st, _ = hub.http_post("/ir/device", None, headers=form, raw=b"deviceId=23&pressMinRepeats=4")
    check(st == 200 and inventory(hub).get("23", {}).get("pressMinRepeats") == 4, "form post sets it", str(st))
    st, _ = hub.http_post("/ir/device", None, headers=form, raw=b"deviceId=23&pressMinRepeats=")
    check(st == 200 and "pressMinRepeats" not in inventory(hub).get("23", {"pressMinRepeats": "?"}),
          "form post with an empty field removes it", str(st))


def tap(hub, tx, dev):
    tx.mark()
    st, r = hub.http_post("/api/ir-send", {"deviceId": dev, "command": "Key"}, timeout=10)
    fr = tx.wait_quiet()
    return st, fr


def test_taps(hub, tx):
    print("[*] 2-5. taps")
    st, fr = tap(hub, tx, "21")
    check(st == 200 and kinds(fr) == "S", "()(code)() with pressMinRepeats 1: one frame (%s)" % kinds(fr))
    st, fr = tap(hub, tx, "22")
    check(st == 200 and kinds(fr) == "S", "()(code)() with pressMinRepeats 0: one frame (%s)" % kinds(fr))
    st, fr = tap(hub, tx, "23")
    check(st == 200 and kinds(fr) == "SSS" and len(set(f.code() for f in fr)) == 1,
          "()(code)() without pressMinRepeats: the frame 3 times (%s)" % kinds(fr))
    st, fr = tap(hub, tx, "24")
    check(st == 200 and kinds(fr) == "Sr" and fr[0].code() == 0x011B946B,
          "(code)(Repeat)() with pressMinRepeats 1: the frame and one repeat code (%s)" % kinds(fr))
    st, fr = tap(hub, tx, "25")
    check(st == 200 and len(fr) == 1 and fr[0].code() == 0x20DF10EF,
          "a learned code without pressMinRepeats: sent once (%d send(s))" % len(fr))
    st, fr = tap(hub, tx, "26")
    marks = [len(f.marks) for f in fr]
    check(st == 200 and marks == [13, 13, 13],
          "Sony with pressMinRepeats 1: three single frames (marks per stream %s)" % marks)
    st, fr = tap(hub, tx, "34")
    check(st == 200 and len(fr) == 2 and fr[0].marks != fr[1].marks,
          "a finish group with pressMinRepeats 0: the frame, then the finish (%d send(s))" % len(fr))

    err_path = os.path.join(hub.mock_dir, "i2s_tx_drain_err")
    with open(err_path, "w") as f:
        f.write("%d 1\n" % errno.ETIMEDOUT)
    tx.mark()
    st, r = hub.http_post("/api/ir-send", {"deviceId": "34", "command": "Key"}, timeout=10)
    fr = tx.wait_quiet()
    if os.path.exists(err_path):
        os.unlink(err_path)
    check(st == 500 and r.get("ok") is False and len(fr) == 2 and fr[0].marks != fr[1].marks,
          "a finish group whose finish drain fails returns 500 ok=false (st=%s, r=%s, frames=%d)" % (st, r, len(fr)))


def test_quick_hold(hub, tx, keys):
    print("[*] 6. a held key released at once")
    tx.mark()
    keys.play([(0, "press", "Key", "27"), (20, "release", "Key", "27")])
    fr = tx.wait_quiet()
    check(kinds(fr) == "Srrr", "(code)(Repeat)() without pressMinRepeats: the frame and 3 repeat codes (%s)" % kinds(fr))


def sample_pronto():
    """The sample TV's PowerOn: Pronto with a once (NEC frame) and a repeat (NEC repeat code) sequence"""
    with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
        d = json.load(f)
    return next(c["raw"] for c in d["devices"][0]["commands"] if c["name"] == "PowerOn").strip()


def repeat_only(pronto):
    """The once sequence of a Pronto code as its only, repeat sequence"""
    w = pronto.split()
    once = int(w[2], 16)
    return " ".join(w[:2] + ["0000", "%04x" % once] + w[4:4 + 2 * once])


# Sony SIRC 12 bit (power): 2.4 ms leader, 0.6 / 1.2 ms marks, 0.6 ms spaces, at 40 kHz
SONY_PRONTO = ("0000 0067 0000 000d 0060 0018 0030 0018 0018 0018 0030 0018 0018 0018 0030 0018 0018 0018 "
               "0018 0018 0030 0018 0018 0018 0018 0018 0018 0018 0018 03a0")
SONY_ONCE_REPEAT = " ".join(SONY_PRONTO.split()[:2] + ["000d", "000d"] + SONY_PRONTO.split()[4:] * 2)


def send_code(hub, tx, body, path="/api/ir-send"):
    tx.mark()
    st, r = hub.http_post(path, body, timeout=10)
    return st, tx.wait_quiet()


def once_only(pronto):
    """The once sequence of a Pronto code alone, without its repeat sequence"""
    w = pronto.split()
    once = int(w[2], 16)
    return " ".join(w[:3] + ["0000"] + w[4:4 + 2 * once])


def test_raw_codes(hub, tx):
    print("[*] 8. a code given as it is: one press")
    nec = sample_pronto()
    st, fr = send_code(hub, tx, {"pronto": nec, "port": 7})
    check(st == 200 and kinds(fr) == "Srrr", "Pronto once + repeat, no repeats: the frame and 3 repeat codes (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": nec, "port": 7, "repeats": 1})
    check(st == 200 and kinds(fr) == "Sr", "Pronto once + repeat, repeats 1: the frame and one repeat code (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": repeat_only(nec), "port": 7})
    check(st == 200 and kinds(fr) == "SSS", "Pronto repeat only, no repeats: the frame 3 times (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": repeat_only(nec), "port": 7, "repeats": 1})
    check(st == 200 and kinds(fr) == "S", "Pronto repeat only, repeats 1: one frame (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"code": TV_CODE, "port": 7})
    check(st == 200 and kinds(fr) == "SSS" and len(set(f.code() for f in fr)) == 1,
          "a G: keycode, no repeats: the frame 3 times (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"code": TV_CODE, "port": 7, "repeats": 2})
    check(st == 200 and kinds(fr) == "SS", "a G: keycode, repeats 2: the frame twice (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"code": LEARNED, "port": 7})
    check(st == 200 and len(fr) == 1 and fr[0].code() == 0x20DF10EF, "a learned code: sent once (%d send(s))" % len(fr))
    st, fr = send_code(hub, tx, {"pronto": nec, "port": 7, "repeats": 0})
    check(st == 200 and kinds(fr) == "S", "Pronto once + repeat, repeats 0: the frame alone (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": repeat_only(nec), "port": 7, "repeats": 0})
    check(st == 200 and kinds(fr) == "S", "Pronto repeat only, repeats 0: one frame (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": nec, "port": 7, "repeats": "0"})
    check(st == 200 and kinds(fr) == "S", "Pronto once + repeat, repeats \"0\" as text: the frame alone (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": nec, "port": 7, "repeats": "x"})
    check(st == 200 and kinds(fr) == "Srrr", "repeats \"x\": not given, the frame and 3 repeat codes (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"code": XBOX_CODE, "port": 7, "repeats": 0})
    check(st == 200 and kinds(fr) == "S", "a (code)(Repeat)() keycode, repeats 0: the frame alone (%s)" % kinds(fr))
    for reps in (None, 3):
        body = {"pronto": once_only(nec), "port": 7}
        if reps is not None:
            body["repeats"] = reps
        st, fr = send_code(hub, tx, body)
        check(st == 200 and kinds(fr) == "S", "Pronto once only, repeats %s: the frame once (%s)" % (reps, kinds(fr)))
        body = {"code": ONCE_CODE, "port": 7}
        if reps is not None:
            body["repeats"] = reps
        st, fr = send_code(hub, tx, body)
        check(st == 200 and kinds(fr) == "S" and fr[0].code() == 0x0707FD02,
              "a (code)()() keycode, repeats %s: the frame once (%s)" % (reps, kinds(fr)))

    print("[*] 9. Sony as Pronto")
    for name, code in (("repeat only", SONY_PRONTO), ("once + repeat", SONY_ONCE_REPEAT)):
        st, fr = send_code(hub, tx, {"pronto": code, "port": 7, "repeats": 1})
        marks = [len(f.marks) for f in fr]
        check(st == 200 and marks == [13, 13, 13],
              "Sony Pronto %s, repeats 1: three single frames (marks per stream %s)" % (name, marks))

    print("[*] 10. POST /api/pronto-blast")
    st, fr = send_code(hub, tx, {"pronto": repeat_only(nec), "ports": 7, "repeats": 2}, "/api/pronto-blast")
    check(st == 200 and kinds(fr) == "SS", "repeats 2: the frame twice (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": repeat_only(nec), "ports": 7}, "/api/pronto-blast")
    check(st == 200 and kinds(fr) == "SSS", "no repeats: the frame 3 times (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": nec, "ports": 7, "repeats": 0}, "/api/pronto-blast")
    check(st == 200 and kinds(fr) == "S", "once + repeat, repeats 0: the frame alone (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": nec, "ports": 7, "repeats": "0"}, "/api/pronto-blast")
    check(st == 200 and kinds(fr) == "S", "once + repeat, repeats \"0\" as text: the frame alone (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": nec, "ports": 7, "repeats": "x"}, "/api/pronto-blast")
    check(st == 200 and kinds(fr) == "Srrr", "repeats \"x\": not given, the frame and 3 repeat codes (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"pronto": once_only(nec), "ports": 7, "repeats": 3}, "/api/pronto-blast")
    check(st == 200 and kinds(fr) == "S", "once only, repeats 3: the frame once (%s)" % kinds(fr))


def test_once_only(hub, tx, keys):
    print("[*] 11. a saved (code)()() command")
    st, fr = tap(hub, tx, "33")
    check(st == 200 and kinds(fr) == "S" and fr[0].code() == 0x0707FD02,
          "a tap without pressMinRepeats: the frame once (%s)" % kinds(fr))
    time.sleep(0.3)
    tx.mark()
    keys.play([(0, "press", "Key", "33"), (30, "release", "Key", "33")])
    fr = tx.wait_quiet()
    check(kinds(fr) == "S", "pressed and released at once: the frame once (%s)" % kinds(fr))
    time.sleep(0.3)
    tx.mark()
    holds = (300, 600, 900)
    t0 = keys.play([(0, "press", "Key", "33")] + [(h, "hold", "Key", "33") for h in holds]
                   + [(1000, "release", "Key", "33")])
    fr = tx.wait_quiet()
    at = [round((f.start - t0) / 1000.0) for f in fr]
    check(kinds(fr) == "SSSS" and all(h - 5 <= a <= h + MARGIN_MS for h, a in zip(holds, at[1:])),
          "held with holds at 300, 600 and 900 ms: the frame, then one frame per hold (%s at %s ms)" % (kinds(fr), at))
    time.sleep(0.3)
    tx.mark()
    keys.play([(0, "press", "Key", "33"), (300, "hold", "Key", "33")])
    fr = tx.wait_quiet(quiet=1.2)
    check(kinds(fr) == "SS", "one hold, then nothing: the frame twice, ended at the deadline (%s)" % kinds(fr))
    time.sleep(0.3)
    tx.mark()
    holds = (300, 1050, 1350)
    t0 = keys.play([(0, "press", "Key", "33")] + [(h, "hold", "Key", "33") for h in holds]
                   + [(1450, "release", "Key", "33")])
    fr = tx.wait_quiet(quiet=1.2)
    at = [round((f.start - t0) / 1000.0) for f in fr]
    check(kinds(fr) == "SSSS" and all(h - 5 <= a <= h + MARGIN_MS for h, a in zip(holds, at[1:])),
          "one lost hold (the next 750 ms after the last): the key goes on (%s at %s ms)" % (kinds(fr), at))
    time.sleep(0.3)
    tx.mark()
    t0 = keys.play([(0, "press", "Key", "33"), (300, "hold", "Key", "33"), (1300, "hold", "Key", "33")])
    fr = tx.wait_quiet(quiet=1.2)
    check(kinds(fr) == "SS", "two lost holds (the next 1000 ms after the last): the key has ended (%s)" % kinds(fr))


def test_learned_test_route(hub, tx):
    print("[*] 12. POST /api/ir-test-learned")
    st, fr = send_code(hub, tx, {"deviceId": "24", "keycode": XBOX_CODE}, "/api/ir-test-learned")
    check(st == 200 and kinds(fr) == "S", "a (code)(Repeat)() keycode: the frame alone (%s)" % kinds(fr))
    st, fr = send_code(hub, tx, {"deviceId": "25", "raw": LEARNED}, "/api/ir-test-learned")
    check(st == 200 and len(fr) == 1 and fr[0].code() == 0x20DF10EF, "a learned code: sent once (%d send(s))" % len(fr))
    st, fr = send_code(hub, tx, {"deviceId": "34", "keycode": FINISH_CODE}, "/api/ir-test-learned")
    check(st == 200 and len(fr) == 2, "a code with a finish group: the frame and the finish (%d send(s))" % len(fr))


def hbus_hold(ws, status, dev):
    act = '{"command":: "Key","type":: "IRCommand","deviceId":: "%s"}' % dev
    ws.send_json({"hubId": str(REMOTE_ID), "timeout": 5,
                  "hbus": {"cmd": "vnd.logitech.harmony/vnd.logitech.harmony.engine?holdAction", "id": status,
                           "params": {"status": status, "timestamp": "0", "verb": "render", "action": act}}})


def test_shim_hold(tx):
    print("[*] 13. the Logitech shim's holdAction")
    ws = WsClient("127.0.0.1", LEGACY_PORT, path="/?domain=svcs.myharmony.com&hubId=%s" % REMOTE_ID, timeout=5.0)
    try:
        tx.mark()
        t0 = time.monotonic()
        hbus_hold(ws, "press", "22")
        for ms in (200, 400, 600, 800):
            time.sleep(max(0.0, t0 + ms / 1000.0 - time.monotonic()))
            hbus_hold(ws, "hold", "22")
        time.sleep(max(0.0, t0 + 1.0 - time.monotonic()))
        hbus_hold(ws, "release", "22")
        fr = tx.wait_quiet()
        gaps = [round((b.start - a.end) / 1000.0) for a, b in zip(fr[1:], fr[2:])]
        check(len(fr) >= 6 and set(kinds(fr)) == {"S"} and all(g <= MARGIN_MS for g in gaps),
              "press, hold every 200 ms, release at 1 s (pressMinRepeats 0): one held key, repeats back to back "
              "from the first hold (%s, gaps %s ms)" % (kinds(fr), gaps))
        time.sleep(0.3)
        tx.mark()
        hbus_hold(ws, "press", "22")
        time.sleep(0.05)
        hbus_hold(ws, "release", "22")
        fr = tx.wait_quiet()
        check(kinds(fr) == "S", "press and release: the frame once (%s)" % kinds(fr))
        # Hubitat's Harmony driver sends a key as one "pressrelease" message: a tap
        time.sleep(0.3)
        tx.mark()
        hbus_hold(ws, "pressrelease", "22")
        fr = tx.wait_quiet()
        check(kinds(fr) == "S", "pressrelease (Hubitat): the frame once (%s)" % kinds(fr))
    finally:
        ws.close()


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


def test_rc5_toggle(hub, tx, keys):
    print("[*] 7. the RC5 toggle bit on the wire")
    sent = []
    for _ in range(3):
        st, fr = tap(hub, tx, "31")
        sent.append([rc5_value(f) for f in fr])
        check(st == 200 and len(fr) == 3, "a tap of a Toggle code: 3 frames (%d)" % len(fr), str(st))
    hexes = [["None" if v is None else "0x%04X" % v for v in vals] for vals in sent]
    check(all(len(set(vals)) == 1 and vals[0] is not None for vals in sent),
          "every frame of one tap is the same RC5 frame", str(hexes))
    first = [vals[0] if vals else None for vals in sent]
    check(first == [RC5_VALUE, RC5_VALUE ^ RC5_TOGGLE_BIT, RC5_VALUE],
          "the taps go out as stored, with bit 11 flipped, as stored", str(hexes))

    # the fourth press of the device, held: the press and its repeats have one bit
    tx.mark()
    keys.play([(0, "press", "Key", "31"), (400, "release", "Key", "31")])
    held = [rc5_value(f) for f in tx.wait_quiet()]
    check(len(held) >= 3 and set(held) == {RC5_VALUE ^ RC5_TOGGLE_BIT},
          "a held key: every frame with the press's bit (%d frames)" % len(held),
          str(["None" if v is None else "0x%04X" % v for v in held]))
    time.sleep(0.3)
    st, fr = tap(hub, tx, "31")
    check(st == 200 and [rc5_value(f) for f in fr] == [RC5_VALUE] * 3, "the tap after the hold: as stored again")

    plain = []
    for _ in range(2):
        st, fr = tap(hub, tx, "32")
        plain.append([rc5_value(f) for f in fr])
    check(plain == [[RC5_VALUE] * 3] * 2, "a code without Toggle: as stored both times", str(plain))


def test_mqtt_pronto(broker, tx):
    print("[*] 14. MQTT harmony/ir/pronto")
    nec = sample_pronto()
    pub = MockClient("127.0.0.1", broker.port, "pronto-test")
    try:
        for name, code, want in (("once + repeat", nec, "Srrr"), ("once only", once_only(nec), "S")):
            tx.mark()
            pub.publish("harmony/ir/pronto", code)
            fr = tx.wait_quiet()
            check(kinds(fr) == want, "Pronto %s: %s (%s)" % (name, want, kinds(fr)))
    finally:
        pub.close()


def main():
    broker = MockBroker()
    mqtt_cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": "harmony_press",
                "clientId": "harmony-press-test", "haDiscovery": False}
    with tempfile.TemporaryDirectory(prefix="irpress_", dir="/tmp" if os.path.isdir("/tmp") else None) as tmp:
        sock_path = os.path.join(tmp, "keys.sock")
        log_path = os.path.join(tmp, "daemon.log")
        with HubHarness(port=PORT, log_path=log_path,
                        args=["--key-socket", sock_path, "--legacy-port", str(LEGACY_PORT), "--ssdp-port", "0"],
                        env={"HARMONY_MQTT_LIVE": "1"}, extra_data_files={"mqtt.json": mqtt_cfg},
                        extra_config_files={"devices.json": devices(), "settings.json": settings()},
                        extra_root_files={"luaworks/provision/preferences": {"remoteId": REMOTE_ID, "accountId": 42}}) as hub:
            with open(os.path.join(hub.mock_dir, "i2s_tx_realtime"), "w") as f:
                f.write("1")
            st, _ = hub.http_post("/api/settings", {"dry_run": False})
            check(st == 200 and os.path.exists(sock_path), "daemon up: real sends through the mock transmitter")
            tx = Tx(hub)
            keys = Keys(sock_path)
            test_field(hub)
            test_taps(hub, tx)
            time.sleep(0.3)
            test_quick_hold(hub, tx, keys)
            time.sleep(0.3)
            test_rc5_toggle(hub, tx, keys)
            time.sleep(0.3)
            test_raw_codes(hub, tx)
            time.sleep(0.3)
            test_once_only(hub, tx, keys)
            time.sleep(0.3)
            test_learned_test_route(hub, tx)
            time.sleep(0.3)
            test_shim_hold(tx)
            time.sleep(0.3)
            deadline = time.time() + 10
            while time.time() < deadline and "harmony_press/status" not in broker.retained:
                time.sleep(0.1)
            check("harmony_press/status" in broker.retained, "the daemon is on the test broker")
            test_mqtt_pronto(broker, tx)
    broker.close()
    if failed:
        print("[-] test_ir_press_frames: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] test_ir_press_frames passed")


if __name__ == "__main__":
    main()
