#!/usr/bin/env python3
"""Edge cases of the command save and send routes (hub_daemon_test, dry run):

1. POST /api/command-save without "raw" (a rename) on a Combined device keeps a plugin command
   whose plugin is only in its code (PLUGIN:<id>:..., no "plugin" field) on that plugin, as the
   sender reads it. It was given the device's plugin and then sent there.
2. POST /api/ir-send (and send_command) of an infrared command without a code answers 409 with
   the same error every time: by name, by id, and for a retry within the 90 ms duplicate filter,
   which answered 200 for a retry of the failed send. A hold or release of it leaves the duplicate
   record of another command alone and is not logged (a release cleared it: a quick second tap of
   that command went out twice).
3. A command-save, device-save or activity-save whose name holds only '<', '>' and control
   characters (cleaned to nothing) is refused with 400. The command was dropped, the device and
   the activity renamed "Device" and "Activity". commands-batch skips such an entry, as one
   without a name (it was counted, then dropped).
4. A save by name (no commandId, no oldName) of the one code-only plugin command of that name
   keeps it on its plugin: it added a second command on the device's plugin.
5. Every route that maps a send result through hw_send_result_http() answers a command without a
   code as ir-send does (409): an activity step carries "error": 409 in activity_progress (it
   carried -1030), and a Help answer for a power toggle without a code is refused with 409 and
   stays open (it answered 200 "sent": true for a toggle that never went out).
"""

import json
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import SAMPLE_CONFIG, HubHarness  # noqa: E402

PORT = 8933
NAME_MSG = "name must have a character other than <, > and control characters"
NO_CODE_MSG = "The command has no code to send"
PRONTO = "0000 006D 0000 0002 0001 0001 0001 0001"
NAME_CODE = "0000 006D 0000 0002 0011 0011 0011 0031"  # a command name that is itself a code
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def devices():
    with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
        sample = json.load(f)["devices"]
    ir_cmds = [{"id": "c_blank", "name": "Blank", "keyCode": "", "raw": ""}]
    for i, n in enumerate(("Mute", "Info", "Guide", "Exit")):
        ir_cmds.append({"id": "c_%d" % i, "name": n, "keyCode": PRONTO, "raw": PRONTO})
    ir_cmds.append({"id": "c_held", "name": "Held", "keyCode": "", "raw": "", "commandClass": "repeatable"})
    ir_cmds.append({"id": "c_once", "name": "Once", "keyCode": "", "raw": "", "commandClass": "fire_once"})
    return sample + [
        {"id": "30", "name": "Empty TV", "type": "Television", "controlPort": 7, "commands": ir_cmds},
        # an activity device whose power toggle has no code (section 5)
        {"id": "33", "name": "Dark TV", "type": "Television", "controlPort": 7,
         "commands": [{"id": "t1", "name": "PowerToggle", "keyCode": "", "raw": ""}]},
        # stored commands without a code: one whose name is itself a code, one whose name is not
        {"id": "34", "name": "Code TV", "type": "Television", "controlPort": 7,
         "commands": [{"id": "k1", "name": NAME_CODE, "keyCode": "", "raw": ""},
                      {"id": "k2", "name": "Fav", "keyCode": "", "raw": ""}]},
        {"id": "31", "name": "Combo", "type": "Combined", "transports": ["plugin", "ir"], "plugin": "alpha",
         "plugins": {"alpha": {}, "beta": {}},
         "commands": [
             # plugin only in the code (an imported or hand-written config)
             {"id": "p1", "name": "Ok", "keyCode": "PLUGIN:beta:ok", "raw": "PLUGIN:beta:ok", "transport": "plugin"},
             {"id": "p2", "name": "Up", "keyCode": "PLUGIN:alpha:up", "raw": "PLUGIN:alpha:up", "transport": "plugin"},
             {"id": "p3", "name": "Back", "keyCode": "PLUGIN:beta:back", "raw": "PLUGIN:beta:back", "transport": "plugin"},
             {"id": "p4", "name": "Menu", "keyCode": "PLUGIN:beta:menu", "raw": "PLUGIN:beta:menu", "transport": "plugin"},
             # a plugin field wins over the code, as before
             {"id": "p5", "name": "Home", "keyCode": "PLUGIN:beta:home", "raw": "PLUGIN:beta:home",
              "transport": "plugin", "plugin": "alpha"},
             # saved by name, by the request's code, and a name two plugins have
             {"id": "p6", "name": "Play", "keyCode": "PLUGIN:beta:play", "raw": "PLUGIN:beta:play", "transport": "plugin"},
             {"id": "p7", "name": "Stop", "keyCode": "PLUGIN:beta:stop", "raw": "PLUGIN:beta:stop", "transport": "plugin"},
             {"id": "p8", "name": "Pause", "keyCode": "PLUGIN:beta:pause", "raw": "PLUGIN:beta:pause", "transport": "plugin"},
             {"id": "p9", "name": "Rec", "keyCode": "PLUGIN:beta:rec", "raw": "PLUGIN:beta:rec", "transport": "plugin"},
             {"id": "p10", "name": "Rec", "keyCode": "PLUGIN:alpha:rec", "raw": "PLUGIN:alpha:rec", "transport": "plugin"},
             {"id": "p11", "name": "Next", "keyCode": "PLUGIN:beta:next", "raw": "PLUGIN:beta:next", "transport": "plugin"},
             # a pair in the other order: the device's plugin, not the first or the last of the two
             {"id": "p12", "name": "Fwd", "keyCode": "PLUGIN:alpha:fwd", "raw": "PLUGIN:alpha:fwd", "transport": "plugin"},
             {"id": "p13", "name": "Fwd", "keyCode": "PLUGIN:beta:fwd", "raw": "PLUGIN:beta:fwd", "transport": "plugin"},
             # a name on a code-only beta command and on an infrared command (the device's first
             # transport is plugin): saved by name without transport, with it, and in a batch
             {"id": "p14", "name": "Ch", "keyCode": "PLUGIN:beta:ch", "raw": "PLUGIN:beta:ch", "transport": "plugin"},
             {"id": "i14", "name": "Ch", "keyCode": PRONTO, "raw": PRONTO, "transport": "ir"},
             {"id": "p15", "name": "Guide", "keyCode": "PLUGIN:beta:guide", "raw": "PLUGIN:beta:guide", "transport": "plugin"},
             {"id": "i15", "name": "Guide", "keyCode": PRONTO, "raw": PRONTO, "transport": "ir"},
             {"id": "p16", "name": "Rew", "keyCode": "PLUGIN:beta:rew", "raw": "PLUGIN:beta:rew", "transport": "plugin"},
             {"id": "i16", "name": "Rew", "keyCode": PRONTO, "raw": PRONTO, "transport": "ir"}]},
    ]


def main():
    print("[-] Command save and send edge cases")
    log = tempfile.NamedTemporaryFile(prefix="cmd_api_edge_", suffix=".log", delete=False).name
    with HubHarness(port=PORT, log_path=log, extra_config_files={"devices.json": {"devices": devices()}}) as hub:
        def dev(did):
            st, inv = hub.http_get("/api/inventory")
            for d in inv.get("devices", []) if isinstance(inv, dict) else []:
                if str(d.get("id")) == did:
                    return d
            return None

        def cmd(did, cid):
            for c in (dev(did) or {}).get("commands", []):
                if c.get("id") == cid:
                    return c
            return None

        def log_text():
            with open(log, "r", errors="replace") as f:
                return f.read()

        # 1. the stored PLUGIN:<id> code before the device's plugin
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "commandId": "p1", "name": "Select",
                                                    "transport": "plugin"})
        c = cmd("31", "p1") or {}
        check(st == 200 and c.get("name") == "Select" and c.get("plugin") == "beta",
              "rename by commandId keeps the plugin of the code (beta, not the device's alpha)", (st, r, c))
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "oldName": "Menu", "name": "Settings",
                                                    "transport": "plugin"})
        c = cmd("31", "p4") or {}
        check(st == 200 and c.get("name") == "Settings" and c.get("plugin") == "beta",
              "rename by oldName keeps the plugin of the code", (st, r, c))
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "commandId": "p3", "name": "Up",
                                                    "transport": "plugin"})
        c = cmd("31", "p3") or {}
        check(st == 200 and c.get("name") == "Up" and c.get("plugin") == "beta",
              "a beta command renamed onto alpha's Up is not a duplicate", (st, r, c))
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "commandId": "p5", "name": "Start",
                                                    "transport": "plugin"})
        c = cmd("31", "p5") or {}
        check(st == 200 and c.get("plugin") == "alpha", "a stored plugin field still wins over the code", (st, r, c))
        st, r = hub.http_post("/api/ir-send", {"deviceId": "31", "commandId": "p1"})
        time.sleep(0.2)
        check(st == 200 and "plugin=beta dev=31 (Combo) cmd=ok" in log_text(),
              "the renamed command goes to beta", (st, r))
        # the request's PLUGIN:<id> code comes before the stored command's plugin
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "commandId": "p8", "name": "Pause",
                                                    "raw": "PLUGIN:alpha:pause", "transport": "plugin"})
        c = cmd("31", "p8") or {}
        check(st == 200 and c.get("plugin") == "alpha" and c.get("raw") == "PLUGIN:alpha:pause",
              "a PLUGIN:alpha code sent over a code-only beta command puts it on alpha", (st, r, c))

        # 2. an infrared command without a code: 409, the same answer every time
        # live first: no gap before them, so the second arrives within the 90 ms of the first
        sends = [{"deviceId": "30", "command": "Blank", "live": True},
                 {"deviceId": "Empty TV", "command": "Blank", "live": True},
                 {"deviceId": "30", "commandId": "c_blank"}, {"deviceId": "30", "command": "Blank"},
                 {"deviceId": "30", "command": "Blank", "action": "release"}]
        got = [hub.http_post("/api/ir-send", b) for b in sends]
        check(all(st == 409 and (r or {}).get("error") == NO_CODE_MSG for st, r in got),
              "ir-send of a command without a code: 409 by id, by name and for a retry", got)
        time.sleep(0.2)
        st, r = hub.http_post("/api/ir-send", {"deviceId": "30", "command": "Blank"})
        check(st == 409, "and after the duplicate filter's 90 ms", (st, r))
        ws = hub.ws()
        ws.send_json({"action": "send_command", "device": "30", "command": "Blank", "requestId": "nc"})
        ack, _ = ws.wait_for("ack", timeout=3)
        ws.close()
        check(ack and ack.get("code") == 409 and ack.get("error") == NO_CODE_MSG and ack.get("ok") is False,
              "send_command of a command without a code: 409", ack)
        st, r = hub.http_post("/api/ir-send", {"deviceId": "30", "command": "Mute"})
        check(st == 200 and (r or {}).get("ok") is True, "a command with a code is still sent", (st, r))

        # a held key without a code: 409 at each beat, one log line (for its press)
        n0 = log_text().count("Command 'Held'")
        got = [hub.http_post("/api/ir-send", {"deviceId": "30", "command": "Held", "action": a, "live": True})[0]
               for a in ["press"] + ["hold"] * 6 + ["release"]]
        time.sleep(0.2)
        lines = log_text().count("Command 'Held'") - n0
        check(got == [409] * 8 and lines == 1, "press, 6 holds and a release without a code: 409 each, 1 log line",
              (got, lines))
        # its release between two quick taps of Mute leaves Mute's duplicate record: the second tap is
        # dropped. Timed here: only a try whose three requests all fell within 85 ms counts
        seen = None
        for _ in range(8):
            time.sleep(0.3)
            off = len(log_text())
            t0 = time.monotonic()
            got = [hub.http_post("/api/ir-send", b)[0] for b in (
                {"deviceId": "30", "command": "Mute", "live": True},
                {"deviceId": "30", "command": "Held", "action": "release", "live": True},
                {"deviceId": "30", "command": "Mute", "live": True})]
            dt = time.monotonic() - t0
            if dt < 0.085:
                time.sleep(0.3)
                seen = (got, log_text()[off:].count("IR Keycode simulated"), round(dt, 3))
                break
        check(seen and seen[0] == [200, 409, 200] and seen[1] == 1,
              "a release without a code between two quick taps of Mute: Mute sent once", seen)
        # a fire_once command skips a hold and a release before it looks for a code
        got = [hub.http_post("/api/ir-send", b)[0] for b in (
            {"deviceId": "30", "command": "Once"}, {"deviceId": "30", "command": "Once", "action": "hold"},
            {"deviceId": "30", "command": "Once", "action": "release"})]
        check(got == [409, 200, 200], "a fire_once command without a code: tap 409, hold and release 200", got)

        # 3. a name cleaned to nothing is refused, the command or device is kept as it was
        for cid, name in (("c_0", "<>"), ("c_1", "\u0001\u0002"), ("c_2", "<\u007f>")):
            before = cmd("30", cid)
            st, r = hub.http_post("/api/command-save", {"deviceId": "30", "commandId": cid, "name": name})
            check(st == 400 and (r or {}).get("error") == NAME_MSG and cmd("30", cid) == before and before,
                  "command-save rename to %r: 400, command kept" % name, (st, r, cmd("30", cid)))
        st, r = hub.http_post("/api/command-save", {"deviceId": "30", "oldName": "Exit", "name": "<>"})
        check(st == 400 and (cmd("30", "c_3") or {}).get("name") == "Exit", "rename by oldName to '<>': 400", (st, r))
        n = len((dev("30") or {}).get("commands", []))
        st, r = hub.http_post("/api/command-save", {"deviceId": "30", "name": "<<>>", "raw": PRONTO})
        check(st == 400 and len((dev("30") or {}).get("commands", [])) == n, "new command '<<>>': 400, none added",
              (st, r))
        st, r = hub.http_post("/api/command-save", {"deviceId": "30", "commandId": "c_0", "name": ""})
        check(st == 200 and (r or {}).get("ok") is False and (cmd("30", "c_0") or {}).get("name") == "Mute",
              "an empty name still answers 200 ok false (documented)", (st, r))
        st, r = hub.http_post("/api/command-save", {"deviceId": "30", "commandId": "c_0", "name": "<b>Mute</b>"})
        check(st == 200 and (cmd("30", "c_0") or {}).get("name") == "bMute/b",
              "a name with other characters is saved, cleaned", (st, r, cmd("30", "c_0")))

        st, r = hub.http_post("/api/device-save", {"deviceId": "2", "name": "<>"})
        check(st == 400 and (r or {}).get("error") == NAME_MSG and (dev("2") or {}).get("name") == "Media Player",
              "device-save rename to '<>': 400, name kept", (st, r, (dev("2") or {}).get("name")))
        st, r = hub.http_post("/api/device-save", {"deviceId": "2", "name": "\u0007"})
        check(st == 400 and (dev("2") or {}).get("name") == "Media Player", "device-save rename to a bell: 400",
              (st, r))
        n = len(hub.http_get("/api/inventory")[1].get("devices", []))
        st, r = hub.http_post("/api/device-save", {"name": "<>", "type": "Television"})
        check(st == 400 and len(hub.http_get("/api/inventory")[1].get("devices", [])) == n,
              "new device '<>': 400, none added", (st, r))
        st, r = hub.http_post("/api/device-save", {"deviceId": "2", "name": ""})
        check(st == 200 and (r or {}).get("ok") is True and (dev("2") or {}).get("name") == "Media Player",
              "device-save with an empty name: 200, the stored name kept", (st, r, (dev("2") or {}).get("name")))
        st, r = hub.http_post("/api/device-save", {"deviceId": "2", "name": "Player 2"})
        check(st == 200 and (dev("2") or {}).get("name") == "Player 2", "a plain rename is saved", (st, r))

        def acts():
            a = hub.http_get("/api/activities")[1]
            a = a.get("activities", []) if isinstance(a, dict) else (a or [])
            return [(x.get("id"), x.get("name")) for x in a]

        before = acts()
        st, r = hub.http_post("/api/activity-save", {"name": "<>", "devices": []})
        check(st == 400 and (r or {}).get("error") == NAME_MSG and acts() == before, "new activity '<>': 400, none added",
              (st, r, acts()))
        st, r = hub.http_post("/api/activity-save", {"id": before[0][0], "name": "\u0001"})
        check(st == 400 and acts() == before, "activity rename to a control character: 400, name kept", (st, r, acts()))
        st, r = hub.http_post("/api/activity-save", {"name": "Movie", "devices": []})
        check(st == 200 and ("Movie" in [n for _, n in acts()]), "a plain new activity is saved", (st, r))
        movie = [i for i, n in acts() if n == "Movie"]
        st, r = hub.http_post("/api/activity-save", {"id": movie[0] if movie else "", "name": ""})
        check(st == 200 and movie and dict(acts()).get(movie[0]) == "Movie",
              "activity-save with an empty name: 200, the stored name kept", (st, r, acts()))

        n = len((dev("30") or {}).get("commands", []))
        st, r = hub.http_post("/api/commands-batch", {"deviceId": "30", "commands": [{"name": "<>", "raw": PRONTO},
                                                                                     {"name": "Good", "raw": PRONTO}]})
        names = [c.get("name") for c in (dev("30") or {}).get("commands", [])]
        check(st == 200 and (r or {}).get("count") == 1 and len(names) == n + 1 and "Good" in names,
              "commands-batch skips a '<>' entry and does not count it", (st, r, names))
        st, r = hub.http_post("/api/command-save", {"deviceId": "30", "name": "<>",
                                                    "macroSteps": [{"commandId": "c_0"}, {"commandId": "c_1"}]})
        check(st == 400 and (r or {}).get("error") == NAME_MSG, "a macro named '<>': 400", (st, r))
        st, r = hub.http_post("/api/command-save", {"deviceId": "30", "name": "Both",
                                                    "macroSteps": [{"commandId": "c_0"}, {"commandId": "c_1"}]})
        check(st == 200 and "Both" in [c.get("name") for c in (dev("30") or {}).get("commands", [])],
              "a macro with a plain name is saved", (st, r))
        # a device-save's commands list drops such an entry as one without a name (documented)
        st, r = hub.http_post("/api/device-save", {"name": "Lister", "type": "Television",
                                                   "commands": [{"name": "<>", "raw": PRONTO}, {"name": "Kept", "raw": PRONTO}]})
        new_id = str((r or {}).get("deviceId"))
        check(st == 200 and [c.get("name") for c in (dev(new_id) or {}).get("commands", [])] == ["Kept"],
              "device-save commands list: a '<>' entry is dropped, the others kept", (st, r, dev(new_id)))

        # 4. a save by name of the one code-only plugin command of that name keeps its plugin
        def named(name):
            return sorted((c.get("id"), c.get("plugin") or "", c.get("commandClass") or "")
                          for c in (dev("31") or {}).get("commands", []) if c.get("name") == name)

        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "name": "Play", "commandClass": "fire_once"})
        check(st == 200 and named("Play") == [("p6", "beta", "fire_once")],
              "save by name keeps the one Play on beta (no second Play on alpha)", (st, r, named("Play")))
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "name": "Stop", "transport": "plugin",
                                                    "commandClass": "fire_once"})
        check(st == 200 and named("Stop") == [("p7", "beta", "fire_once")],
              "the same with transport plugin", (st, r, named("Stop")))
        st, r = hub.http_post("/api/commands-batch", {"deviceId": "31", "commands": [
            {"name": "Next", "transport": "plugin", "raw": "next"}]})
        check(st == 200 and (r or {}).get("count") == 1 and [x[:2] for x in named("Next")] == [("p11", "beta")],
              "commands-batch by name keeps the one Next on beta", (st, r, named("Next")))
        # a name two plugins have: the device's plugin decides, as before
        for body in ({"deviceId": "31", "name": "Rec", "transport": "plugin", "commandClass": "fire_once"},
                     {"deviceId": "31", "name": "Rec", "commandClass": "fire_once"}):
            st, r = hub.http_post("/api/command-save", body)
            check(st == 200 and named("Rec") == [("p10", "alpha", "fire_once"), ("p9", "", "")],
                  "Rec on alpha and beta, saved by name%s: alpha's" % (" with transport" if "transport" in body else ""),
                  (st, r, named("Rec")))
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "name": "Fwd", "transport": "plugin",
                                                    "commandClass": "fire_once"})
        check(st == 200 and named("Fwd") == [("p12", "alpha", "fire_once"), ("p13", "", "")],
              "Fwd on alpha and beta (alpha listed first), saved by name with transport: alpha's", (st, r, named("Fwd")))
        # a name a code-only beta command shares with an infrared command: beta's is saved, no new command
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "name": "Ch", "commandClass": "fire_once"})
        check(st == 200 and named("Ch") == [("i14", "", ""), ("p14", "beta", "fire_once")],
              "Ch on beta and on IR, saved by name without transport: beta's", (st, r, named("Ch")))
        st, r = hub.http_post("/api/command-save", {"deviceId": "31", "name": "Guide", "transport": "plugin",
                                                    "commandClass": "fire_once"})
        check(st == 200 and named("Guide") == [("i15", "", ""), ("p15", "beta", "fire_once")],
              "Guide on beta and on IR, saved by name with transport plugin: beta's", (st, r, named("Guide")))
        st, r = hub.http_post("/api/commands-batch", {"deviceId": "31", "commands": [{"name": "Rew", "raw": "rew2"}]})
        check(st == 200 and (r or {}).get("count") == 1 and [x[:2] for x in named("Rew")] == [("i16", ""), ("p16", "beta")],
              "Rew on beta and on IR, a commands-batch entry by name: beta's", (st, r, named("Rew")))

        # 5. an activity whose device's power toggle has no code: its step and a Help answer
        def act_state():
            st, a = hub.http_get("/api/activity")
            return a if isinstance(a, dict) else {}

        def wait_act(aid, timeout=10.0):
            end = time.time() + timeout
            while time.time() < end:
                a = act_state()
                if str(a.get("activity")) == aid and a.get("state") in (0, 2) and not a.get("busy"):
                    return True
                time.sleep(0.05)
            return False

        st, r = hub.http_post("/api/activity-save", {"id": "41", "name": "Dark", "deviceIds": ["33"],
                                                     "startSequence": [], "stopSequence": []})
        check(st == 200, "activity 41 with the device saved", (st, r))
        wsc = hub.ws()
        st, _ = hub.http_post("/api/activity", {"activity": "41"})
        prog, seen = wsc.wait_for("activity_progress", 5.0, lambda m: "error" in m)
        wsc.close()
        check(st == 200 and wait_act("41") and prog is not None and prog.get("error") == 409,
              "the power toggle step without a code carries error 409 in activity_progress",
              (st, [m for m in seen if m.get("type") == "activity_progress"]))
        time.sleep(0.5)
        st, r = hub.http_post("/api/activity/help", {"activity": "41"})
        ids = [d.get("id") for d in (r.get("toggleDevices") or [])] if isinstance(r, dict) else []
        check(st == 200 and "33" in ids and wait_act("41"), "Help in 41 asks about the device", (st, r))
        time.sleep(0.5)
        st, r = hub.http_post("/api/activity/help/answer", {"device": "33", "on": False})
        check(st == 409 and (r or {}).get("error") == NO_CODE_MSG and (r or {}).get("sent") is not True,
              "a Help answer for a power toggle without a code: 409, not 200 sent", (st, r))
        st, r = hub.http_post("/api/activity/help/answer", {"device": "33", "on": False})
        check(st == 409, "the refused answer stays open (409 again, not 404)", (st, r))

        # a step on a stored command without a code whose name is itself a code: the name goes out
        # as infrared, as before the 409 row; a name that is no code keeps the step's 409
        st, r = hub.http_post("/api/activity-save", {"id": "42", "name": "Codes", "deviceIds": [],
                                                     "startSequence": [{"type": "Command", "deviceId": "34", "command": NAME_CODE},
                                                                       {"type": "Command", "deviceId": "34", "command": "Fav"}],
                                                     "stopSequence": []})
        check(st == 200, "activity 42 with the two steps saved", (st, r))
        wsc = hub.ws()
        st, _ = hub.http_post("/api/activity", {"activity": "42"})
        prog, seen = wsc.wait_for("activity_progress", 8.0, lambda m: m.get("step") == m.get("total"))
        wsc.close()
        check(st == 200 and wait_act("42"), "activity 42 started", st)
        progs = [m for m in seen if m.get("type") == "activity_progress"]
        # (leaving activity 41 powers off Dark TV, whose toggle has no code: 409 too)
        errs = {(m.get("desc"), m.get("error")) for m in progs
                if "error" in m and str(m.get("desc", "")).startswith("Starting:")}
        check(errs == {("Starting: Fav", 409)},
              "of activity 42's own steps only the one named Fav carries an error, 409 (not -2)", errs)
        time.sleep(0.3)
        with open(log, errors="replace") as f:
            text = f.read()
        check(("IR Keycode simulated: " + NAME_CODE) in text,
              "a stored command without a code whose name is a code goes out as infrared by its name",
              [l for l in text.splitlines() if "Code TV" in l or "IR Keycode" in l][-6:])

    if failed:
        print("[-] %d check(s) failed; daemon log: %s" % (failed, log))
        sys.exit(1)
    os.unlink(log)
    print("[+] Command save and send edge cases: all passed")


if __name__ == "__main__":
    main()
