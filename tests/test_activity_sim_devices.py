#!/usr/bin/env python3
"""
Activity starts, switches and stops end to end, against simulated devices (roadmap 3.12,
tests/sim_devices.py): the checks look at what the devices became and at what the Hub knows of
them, not at the log. A room with one device per transport and state source:

  TV      infrared, a power toggle (a second one would switch it off), state from "ha"
  Amp     a plugin's device that replies and reports its state
  Box     a Bluetooth host, state from its link
  Player  an HTTP device, state from a network probe

- the devices: each acknowledges or refuses a command, or stays silent, through "wait" of
  POST /api/ir-send, and its state reaches GET /api/device-state
- a start brings every device on and to its input; a switch leaves the shared device alone; a
  power off leaves every device off
- the exit test of roadmap phase 3:
    an activity started twice in a row sends the power command once;
    a device switched off by hand is switched on again: by Help, by a new start and by a switch to
    another activity that uses it, and its toggle is not sent when it has to go off;
    a failed step is shown with a repair: a step that could not be sent, one that its device
    refused, and one that was lost in a device with a state source
- a start does not hang on devices that answer late or never, nor on a state source that stops
- a step that is verified waits for the device's state, and is sent again when it was lost
- a state that stays old after a command or from before it, and a Hub that restarts in the middle
  of a start, or between a start and its repair
- a discrete power on and an input command go out also to a device whose state says it is on; when
  that was late (off, then on within the warm-up that was left out), the input command goes out again
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sim_devices import NEVER, SimDevice, SimRoom, done  # noqa: E402
from wait_helpers import wait_for, wait_stable  # noqa: E402

PORT = 9700
WATCH, LISTEN, GAME, READ, OFF = "30", "31", "32", "33", "-1"
failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or detail == "" else ": %s" % (detail,)))
    if not cond:
        failures.append(name)


def step(device, command, **contract):
    return dict({"type": "Command", "deviceId": device.id, "command": command}, **contract)


def verified(device, command, condition, timeout_ms, **contract):
    return step(device, command, complete="verified", verify={"condition": condition, "timeout_ms": timeout_ms}, **contract)


class Requests(SimRoom):
    """A room, with what the tests ask of its Hub"""

    def request(self, activity):
        st, r = self.hub.http_post("/api/activity", {"activity": activity})
        return r.get("state") if st == 200 else (st, r)

    def go(self, activity):
        """Forgets what the devices got, asks for the activity and waits until the Hub is in it"""
        self.forget()
        self.request(activity)
        if not self.wait_activity(activity):
            check(False, "the Hub reaches activity %s" % activity, self.hub.http_get("/api/activity"))

    def send(self, device, command, wait=True):
        time.sleep(0.15)   # the Hub drops the same command within 90 ms as a duplicate
        return self.hub.http_post("/api/ir-send", {"deviceId": device.id, "command": command, "wait": wait})

    def check_arrived(self, expected, name):
        got = self.arrived(expected)
        check(got == expected, name, got)

    def needed(self, device):
        """The repair list's {"power": needed, "input": needed} for the device"""
        _, r = self.hub.http_get("/api/activity/help")
        entry = next((d for d in r.get("devices", []) if d["id"] == device.id), {})
        return {k: (entry.get(k) or {}).get("needed") for k in ("power", "input")}

    def fix(self, device, what):
        st, r = self.hub.http_post("/api/activity/help/fix", {"device": device.id, "fix": what})
        return st == 200 or (st, r)


class Room(Requests):
    """The four devices above, two activities that share the Amp, and one with verified steps"""

    def __init__(self, log_path, **options):
        self.tv = SimDevice("1", "TV", "ir", ["PowerToggle"], {"HDMI 1": "InputHdmi1", "HDMI 2": "InputHdmi2"},
                            "ha", warm_up_s=0.6, powerOnDelay=600)
        self.amp = SimDevice("2", "Amp", "plugin", ["PowerOn", "PowerOff"], {"CD": "InputCd", "TV": "InputTv"},
                             "plugin", warm_up_s=0.6, powerOnDelay=600)
        self.box = SimDevice("3", "Box", "bt", ["PowerOn", "PowerOff", "Home"], state_source="bt_link",
                             powerOnDelay=0)
        self.player = SimDevice("4", "Player", "http", ["PowerOn", "PowerOff", "Play"], state_source="probe",
                                powerOnDelay=0)
        activities = [
            {"id": WATCH, "name": "Watch", "type": "Custom", "deviceIds": ["1", "2", "3"], "stopSequence": [],
             "startSequence": [step(self.tv, "InputHdmi2"), step(self.amp, "InputTv"), step(self.box, "Home")]},
            {"id": LISTEN, "name": "Listen", "type": "Custom", "deviceIds": ["2", "4"], "stopSequence": [],
             "startSequence": [step(self.amp, "InputCd"), step(self.player, "Play")]},
            {"id": GAME, "name": "Game", "type": "Custom", "deviceIds": ["1"], "stopSequence": [],
             "startSequence": [verified(self.tv, "PowerToggle", "on", 20000),
                               verified(self.tv, "InputHdmi2", "input=HDMI 2", 1500, on_fail="retry")]},
            {"id": READ, "name": "Read", "type": "Custom", "deviceIds": ["1"], "stopSequence": [],
             "startSequence": [step(self.tv, "InputHdmi1")]},
        ]
        SimRoom.__init__(self, PORT, [self.tv, self.amp, self.box, self.player], activities, log_path, **options)


def test_devices(room):
    print("[-] the devices acknowledge, refuse and show their state")
    for d, off in ((room.tv, "off"), (room.amp, "off"), (room.box, "unknown"), (room.player, "off")):
        check(room.wait_state(d, off), "%s: %s at first" % (d.name, off), room.hub_state(d))
    for d, command, on_input in ((room.tv, "PowerToggle", "HDMI 1"), (room.amp, "PowerOn", "CD"),
                                 (room.box, "PowerOn", None), (room.player, "PowerOn", None)):
        st, _ = room.send(d, command)
        check(st == 200 and room.wait_state(d, "on", on_input), "%s: on after %s" % (d.name, command), room.hub_state(d))

    for d, command, key in ((room.amp, "InputTv", "reply"), (room.box, "Home", "bt")):
        st, r = room.send(d, command)
        check(st == 200 and key in r, "%s acknowledges %s" % (d.name, command), (st, r))
        d.fail(command, "refused")
        st, r = room.send(d, command)
        check(st == 503 and key in r, "%s refuses it when told to" % d.name, (st, r))
        d.silent = True
        st, r = room.send(d, command, wait=200)
        check(st == 202 and wait_for(lambda: d.received[-1] == (command, "done")),
              "%s silent: done, but no answer (202)" % d.name, (st, r))
        d.silent = False
        d.answer_delay_s = 0.6
        st, _ = room.send(d, command, wait=200)
        check(st == 202, "%s slow: not answered within 200 ms (202)" % d.name, st)
        d.answer_delay_s = 0.0
        got = len(d.received)
        d.unplugged = True
        st, r = room.send(d, command)
        check(st == 503 and len(d.received) == got, "%s unplugged: not reached (503)" % d.name, (st, r))
        d.unplugged = False

    room.amp.silent = room.tv.silent = True
    check(room.wait_state(room.amp, "unknown") and room.wait_state(room.tv, "unknown"),
          "a device that shows no state is unknown, never off", (room.hub_state(room.amp), room.hub_state(room.tv)))
    room.amp.silent = room.tv.silent = False
    for d in room.devices:
        d.by_hand("off")
    check(room.wait_state(room.box, "off") and room.wait_state(room.player, "off"),
          "switched off by hand: the closed link and the probe say off", (room.hub_state(room.box), room.hub_state(room.player)))


def check_watching(room, name):
    tv, amp, box = room.tv, room.amp, room.box
    check((tv.power, tv.input, amp.power, amp.input, box.power) == ("on", "HDMI 2", "on", "TV", "on"), name,
          [(d.name, d.power, d.input) for d in room.devices])
    check(room.wait_state(tv, "on", "HDMI 2") and room.wait_state(amp, "on", "TV") and room.wait_state(box, "on"),
          "and the Hub knows it", [room.hub_state(d) for d in (tv, amp, box)])


def test_start_switch_stop(room):
    print("[-] start, start again, switch, power off")
    started = {"TV": done("PowerToggle", "InputHdmi2"), "Amp": done("PowerOn", "InputTv"), "Box": done("PowerOn", "Home")}
    room.amp.by_hand("CD")   # on another input than Watch's
    room.forget()
    check(room.request(WATCH) == "starting", "Watch starts")
    room.request(WATCH)   # again while it starts
    check(room.wait_activity(WATCH), "Watch runs")
    room.check_arrived(started, "each device got its power command once, then its step, when it was warm")
    check_watching(room, "every device is on and on its input")
    room.request(WATCH)   # and again once it runs
    check(room.wait_activity(WATCH), "Watch still runs")
    room.check_arrived(started, "started twice in a row: the power commands went out once")
    check_watching(room, "nothing changed")

    room.go(LISTEN)
    room.check_arrived({"TV": done("PowerToggle"), "Amp": done("InputCd"), "Box": done("PowerOff"),
                        "Player": done("PowerOn", "Play")},
                       "a switch: the Amp both use gets its input only, the TV and the Box go off")
    check([d.power for d in room.devices] == ["off", "on", "off", "on"], "the devices of Listen are on, the others off",
          [(d.name, d.power) for d in room.devices])
    check(room.wait_state(room.box, "unknown"), "the Hub closed the Box's link itself: unknown", room.hub_state(room.box))
    check(room.wait_state(room.player, "on") and room.wait_state(room.amp, "on", "CD"), "the Hub knows the devices of Listen",
          (room.hub_state(room.player), room.hub_state(room.amp)))

    room.go(OFF)
    room.check_arrived({"Amp": done("PowerOff"), "Player": done("PowerOff")}, "a power off: only what was on")
    check([d.power for d in room.devices] == ["off"] * 4, "every device is off", [(d.name, d.power) for d in room.devices])


def test_switched_off_by_hand(room):
    print("[-] a device switched off by hand")
    room.go(WATCH)
    room.tv.by_hand("off")
    check(room.wait_state(room.tv, "off"), "the Hub sees the TV go off", room.hub_state(room.tv))
    check(room.needed(room.tv)["power"] is True and room.needed(room.amp)["power"] is False,
          "the repair list says the TV, and not the Amp", (room.needed(room.tv), room.needed(room.amp)))
    room.forget()
    st, r = room.hub.http_post("/api/activity/help", {"activity": WATCH})
    check(st == 200 and r.get("toggleDevices") == [] and room.wait_activity(WATCH), "Help runs and asks nothing", (st, r))
    room.check_arrived({"TV": done("PowerToggle", "InputHdmi2"), "Amp": done("PowerOn", "InputTv"), "Box": done("PowerOn", "Home")},
                       "Help sends the TV its toggle, and the others the power on that does no harm")
    check_watching(room, "everything is on again")

    room.tv.by_hand("off")
    check(room.wait_state(room.tv, "off"), "the TV goes off once more", room.hub_state(room.tv))
    ws = room.hub.ws()
    room.go(OFF)
    room.check_arrived({"Amp": done("PowerOff"), "Box": done("PowerOff")}, "a power off does not send the TV its toggle")
    check([d.power for d in room.devices] == ["off"] * 4, "every device is off", [(d.name, d.power) for d in room.devices])
    ev, _ = ws.wait_for("device_command", 5, lambda m: m.get("device") == room.tv.id)
    ws.close()
    check(ev and (ev.get("result"), ev.get("reason")) == ("skipped", "already off"), "its command's event says why", ev)
    room.go(WATCH)
    check_watching(room, "a new start switches the TV on again, without Help")

    room.tv.by_hand("off")
    room.amp.by_hand("off")
    check(room.wait_state(room.tv, "off") and room.wait_state(room.amp, "off"), "the TV and the Amp go off",
          (room.hub_state(room.tv), room.hub_state(room.amp)))
    room.go(LISTEN)
    room.check_arrived({"Amp": done("PowerOn", "InputCd"), "Box": done("PowerOff"), "Player": done("PowerOn", "Play")},
                       "a switch away: the TV gets no toggle, and the Amp that both use is switched on")
    check([d.power for d in room.devices] == ["off", "on", "off", "on"], "the devices of Listen are on, the others off",
          [(d.name, d.power) for d in room.devices])
    room.go(WATCH)
    room.tv.by_hand("off")
    check(room.wait_state(room.tv, "off"), "the TV, which has only a toggle, goes off", room.hub_state(room.tv))
    room.forget()
    room.go(READ)
    room.check_arrived({"TV": done("PowerToggle", "InputHdmi1"), "Amp": done("PowerOff"), "Box": done("PowerOff")},
                       "a switch to another activity with the TV: its toggle goes out, then its input")
    check((room.tv.power, room.tv.input) == ("on", "HDMI 1"), "the TV is on, on the new input", (room.tv.power, room.tv.input))
    room.go(OFF)


def test_failed_steps(room):
    print("[-] failed steps and their repair")
    ws = room.hub.ws()
    room.amp.by_hand("CD")
    room.plugin.stop()
    room.go(WATCH)
    end, _ = ws.wait_for("activity_progress", 10, lambda m: m.get("failedSteps", -1) >= 0)
    check(end and end["failedSteps"] == 2, "the plugin is not running: its two steps are counted as failed", end)
    check(room.needed(room.amp)["power"] is True, "and the repair list says the Amp is off", room.needed(room.amp))
    room.plugin.start()
    check(room.fix(room.amp, "power") is True and room.wait_state(room.amp, "on", "CD") and room.wait_activity(WATCH),
          "its power is repaired", room.hub_state(room.amp))
    check(room.needed(room.amp) == {"power": False, "input": True}, "then the list says its input", room.needed(room.amp))
    check(room.fix(room.amp, "input") is True and room.wait_state(room.amp, "on", "TV"), "and that is repaired",
          room.hub_state(room.amp))
    check_watching(room, "the activity is as it should be")
    room.go(OFF)

    room.tv.by_hand("HDMI 1")
    room.amp.by_hand("CD")
    room.tv.fail("InputHdmi2")
    room.go(WATCH)
    room.check_arrived({"TV": [("PowerToggle", "done"), ("InputHdmi2", "ignored")], "Amp": done("PowerOn", "InputTv"),
                        "Box": done("PowerOn", "Home")}, "the TV's input command is lost on its way")
    check(room.wait_state(room.tv, "on", "HDMI 1") and room.needed(room.tv) == {"power": False, "input": True},
          "the repair list says the TV's input", room.needed(room.tv))
    check(room.fix(room.tv, "input") is True and room.wait_state(room.tv, "on", "HDMI 2"), "one fix repairs it",
          room.hub_state(room.tv))
    check(room.needed(room.tv) == {"power": False, "input": False}, "and the list is clear", room.needed(room.tv))
    ws.close()
    room.go(OFF)

    room.tv.by_hand("HDMI 1")
    room.amp.by_hand("CD")
    room.amp.fail("InputTv", "refused")
    room.box.fail("Home", "refused")
    ws = room.hub.ws()
    room.go(WATCH)
    end, _ = ws.wait_for("activity_progress", 10, lambda m: m.get("failedSteps", -1) >= 0)
    check(end and end["failedSteps"] == 2, "a step that its device refuses (the reply of a plugin, a NACK) counts as failed", end)
    room.check_arrived({"TV": done("PowerToggle", "InputHdmi2"), "Amp": [("PowerOn", "done"), ("InputTv", "refused")],
                        "Box": [("PowerOn", "done"), ("Home", "refused")]}, "and is not sent again without an on_fail")
    ws.close()
    room.go(OFF)


def test_slow_devices(room):
    print("[-] devices that are slow or silent")
    room.tv.by_hand("HDMI 1")
    room.tv.warm_up_s = NEVER   # longer than powerOnDelay, whatever the machine does
    room.amp.silent = True
    room.box.answer_delay_s = 1.0
    room.go(WATCH)
    room.check_arrived({"TV": [("PowerToggle", "done"), ("InputHdmi2", "ignored")], "Amp": done("PowerOn", "InputTv"),
                        "Box": done("PowerOn", "Home")},
                       "the start ends without them; the TV, still warming up, ignores its input")
    check(room.hub_state(room.amp) == ("unknown", None) and room.needed(room.amp) == {"power": None, "input": None},
          "the repair list does not guess about a silent device", room.needed(room.amp))
    room.tv.finish_warm_up()
    check(room.wait_state(room.tv, "on", "HDMI 1") and room.needed(room.tv)["input"] is True,
          "once the TV is warm, the list says its input", room.needed(room.tv))
    check(room.fix(room.tv, "input") is True and wait_for(lambda: room.tv.input == "HDMI 2"), "one fix repairs it",
          room.tv.input)
    room.tv.warm_up_s = 0.6
    room.amp.silent = False
    room.box.answer_delay_s = 0.0
    check_watching(room, "everything is as it should be")
    room.go(OFF)
    check([d.power for d in room.devices] == ["off"] * 4, "every device is off", [(d.name, d.power) for d in room.devices])


def test_verified_steps(room):
    print("[-] steps that wait for the device's state")
    tv = room.tv
    tv.by_hand("HDMI 1")
    tv.warm_up_s = NEVER
    room.forget()
    room.request(GAME)
    check(wait_for(lambda: tv.received == done("PowerToggle")), "the TV gets its power command", tv.received)
    check(not wait_for(lambda: len(tv.received) > 1, 1.5) and room.hub.http_get("/api/activity")[1].get("busy"),
          "the start waits until the TV shows that it is on", tv.received)
    tv.finish_warm_up()
    check(room.wait_activity(GAME), "then it goes on", room.hub.http_get("/api/activity"))
    room.check_arrived({"TV": done("PowerToggle", "InputHdmi2")}, "so its input is not lost")
    check((tv.power, tv.input) == ("on", "HDMI 2"), "the TV is on its input", (tv.power, tv.input))
    tv.warm_up_s = 0.6
    room.go(OFF)

    tv.by_hand("HDMI 1")
    tv.fail("InputHdmi2")
    ws = room.hub.ws()
    room.go(GAME)
    end, frames = ws.wait_for("activity_progress", 10, lambda m: m.get("failedSteps", -1) >= 0)
    ws.close()
    room.check_arrived({"TV": [("PowerToggle", "done"), ("InputHdmi2", "ignored"), ("InputHdmi2", "done")]},
                       "an input that is lost on its way: not confirmed in time, sent again by its on_fail")
    check(end and end["failedSteps"] == 0 and tv.input == "HDMI 2", "and then it is there", (end, tv.input))
    got = [(f.get("result"), f.get("reason")) for f in frames if f.get("type") == "device_command" and f.get("command") == "InputHdmi2"]
    check(got == [("failed", "the device state says HDMI 1"), ("verified", None)], "each command's event says what came of it", got)
    room.go(OFF)


def test_state_from_before(room):
    print("[-] a state from before a command is no answer to it")
    amp, reporter = room.amp, room.plugin.reporter
    room.go(WATCH)
    check(room.wait_state(amp, "on", "TV"), "the Amp shows that it is on", room.hub_state(amp))
    reporter.quiet = True   # its last report is from before the power off
    time.sleep(0.3)         # one being sent has arrived
    room.go(OFF)
    check(amp.power == "off" and room.hub_state(amp) == ("on", "TV"), "a power off: it is off, its state still says on",
          (amp.power, room.hub_state(amp)))
    room.go(WATCH)
    check((amp.power, amp.input) == ("on", "TV"), "a start switches it on all the same", amp.received)
    reporter.quiet = False
    check_watching(room, "its state is back")
    amp.show_delay_s = NEVER   # its reports go on, with the old state
    room.go(OFF)
    time.sleep(0.5)
    check(amp.power == "off" and room.hub_state(amp) == ("on", "TV"), "a power off, and reports after it that still say on",
          (amp.power, room.hub_state(amp)))
    room.go(WATCH)
    check((amp.power, amp.input) == ("on", "TV"), "a start a moment later switches it on all the same", amp.received)
    amp.show_delay_s = 0.0
    amp.show_state()
    check_watching(room, "its state is back")
    room.go(OFF)


def test_answer_lost(room):
    print("[-] a command without an answer may have arrived; one that never left the Hub did not")
    player, amp = room.player, room.amp
    room.go(LISTEN)
    check(room.wait_state(player, "on"), "the Player shows that it is on", room.hub_state(player))
    player.show_delay_s = NEVER
    player.silent = True
    room.request(OFF)
    check(wait_for(lambda: player.power == "off"), "a power off that the Player does, without an answer", player.power)
    player.silent = False   # its page answers again, with the old state
    check(room.wait_activity(OFF), "the power off ends", room.hub.http_get("/api/activity"))
    check(room.wait_state(player, "on"), "the Hub still reads \"on\"", room.hub_state(player))
    room.go(LISTEN)
    check(player.power == "on", "a start switches it on all the same", player.received)
    player.show_delay_s = 0.0
    player.show_state()

    check(room.wait_state(amp, "on", "CD"), "the Amp shows its state", room.hub_state(amp))
    room.plugin.stop()
    room.go(OFF)
    check((amp.power, amp.received) == ("on", []), "a power off that never left the Hub: the Amp is still on",
          (amp.power, amp.received))
    room.plugin.start()
    check(room.wait_state(amp, "on", "CD"), "and its state says so", room.hub_state(amp))
    room.go(LISTEN)
    room.check_arrived({"Player": done("PowerOn", "Play"), "Amp": done("PowerOn", "InputCd")},
                       "which a start believes at once: the Amp's input goes out without a warm-up")
    room.go(OFF)


def test_activity_restart_late_state(room):
    print("[-] a restart soon after a start, the TV's state still from before it: no toggle to the TV")
    tv = room.tv
    tv.show_delay_s = NEVER   # its reports go on, with the old state (off)
    room.go(WATCH)
    check(tv.power == "on", "Watch runs, the TV is on", tv.power)
    room.forget()
    st, r = room.hub.http_post("/api/activity-restart", {"activity": WATCH})
    check(st == 200, "the restart is accepted", (st, r))
    got = wait_stable(lambda: [c for c, _ in tv.received], quiet=1.0)
    check("PowerToggle" not in got and tv.power == "on", "the TV gets no toggle and stays on", (got, tv.power))
    tv.show_delay_s = 0.0
    tv.show_state()
    check_watching(room, "its state is back")
    room.go(OFF)
    check([d.power for d in room.devices] == ["off"] * 4, "every device is off", [(d.name, d.power) for d in room.devices])


def test_old_state(room):
    print("[-] a state that stays old after a command")
    tv, amp, box, player = room.devices
    for d, command, before, after in ((amp, "PowerOn", ("off", None), ("on", "CD")),
                                      (amp, "InputTv", ("on", "CD"), ("on", "TV")),
                                      (amp, "PowerOff", ("on", "TV"), ("off", None)),
                                      (player, "PowerOn", ("off", None), ("on", None)),
                                      (player, "PowerOff", ("on", None), ("off", None))):
        check(room.wait_state(d, *before), "%s: %s before" % (d.name, before), room.hub_state(d))
        d.show_delay_s = NEVER
        room.send(d, command)
        check(wait_for(lambda: (d.power, d.input) == after), "%s: does %s" % (d.name, command), (d.power, d.input))
        check(not wait_for(lambda: room.hub_state(d) != before, 0.7), "and the Hub still has the old state",
              room.hub_state(d))
        d.show_state()
        check(room.wait_state(d, *after), "until it shows", room.hub_state(d))
        d.show_delay_s = 0.0
    amp.show_delay_s = 0.5
    asked = time.monotonic()
    room.send(amp, "InputCd")   # off: ignored, nothing changes
    room.send(amp, "PowerOn")
    check(room.wait_state(amp, "on", "TV") and time.monotonic() - asked >= amp.warm_up_s + 0.5,
          "a state shown 0.5 s late", (room.hub_state(amp), time.monotonic() - asked))
    amp.show_delay_s = 1.0
    room.send(amp, "InputCd")
    amp.show_delay_s = 0.0
    room.send(amp, "InputTv")
    check(room.wait_state(amp, "on", "TV") and not wait_for(lambda: room.hub_state(amp) != ("on", "TV"), 1.3),
          "a late state does not replace a newer one", room.hub_state(amp))
    amp.by_hand("off")

    box.show_delay_s = 0.5
    room.send(box, "PowerOn")
    box.show_delay_s = NEVER
    box.by_hand("off")
    check(room.wait_state(box, "on") and box.power == "off", "Box: its link comes up late, when it is off again",
          (box.power, room.hub_state(box)))
    box.show_delay_s = 0.0
    box.show_state()
    check(room.wait_state(box, "off"), "until it shows", room.hub_state(box))

    tv.show_delay_s = NEVER
    room.go(WATCH)
    check((tv.power, tv.input) == ("on", "HDMI 2") and room.hub_state(tv) == ("off", None),
          "after a start the TV is on, and its state still says off", (tv.power, tv.input, room.hub_state(tv)))
    tv.show_delay_s = 0.0
    tv.show_state()
    check_watching(room, "then it shows")
    check(room.needed(tv) == {"power": False, "input": False}, "and nothing needs a repair", room.needed(tv))


def test_quiet_source(room):
    print("[-] a state source that stops")
    ha, plugin = room.reporters["ha"], room.plugin.reporter

    def on():
        return (room.tv.power, room.tv.input, room.amp.power, room.amp.input) == ("on", "HDMI 2", "on", "TV")

    ha.quiet = True
    check(room.wait_state(room.tv, "unknown"), "\"ha\" stops: the TV is unknown", room.hub_state(room.tv))
    check(room.hub_state(room.amp) == ("on", "TV"), "the Amp, of another source, is not", room.hub_state(room.amp))
    check(room.needed(room.tv) == {"power": None, "input": None}, "the repair list does not guess", room.needed(room.tv))
    plugin.quiet = True
    check(room.wait_state(room.amp, "unknown"), "the plugin's reports stop: the Amp is unknown", room.hub_state(room.amp))
    st, r = room.send(room.amp, "InputTv")
    check(st == 200 and "reply" in r, "and still acknowledges a command", (st, r))
    room.go(OFF)
    room.go(WATCH)
    check(on(), "a power off and a start end without them", [(d.name, d.power, d.input) for d in room.devices])
    ha.quiet = plugin.quiet = False
    check_watching(room, "the sources are back")
    room.go(OFF)

    room.forget()
    room.request(WATCH)
    check(wait_for(lambda: room.tv.received), "the TV got its power command")
    ha.quiet = plugin.quiet = True
    check(room.wait_activity(WATCH) and on(), "both stop while a start waits for the TV: it ends all the same",
          [(d.name, d.power, d.input) for d in room.devices])
    check(room.wait_state(room.tv, "unknown") and room.wait_state(room.amp, "unknown") and
          room.needed(room.tv) == room.needed(room.amp) == {"power": None, "input": None},
          "then both are unknown, and the repair list does not guess", (room.needed(room.tv), room.needed(room.amp)))
    ha.quiet = plugin.quiet = False
    check_watching(room, "the sources are back")
    room.go(OFF)


def test_restart(room):
    print("[-] the Hub restarts between a start and its repair")
    room.tv.by_hand("HDMI 1")
    room.tv.fail("InputHdmi2")
    room.go(WATCH)
    check(room.wait_state(room.tv, "on", "HDMI 1") and room.wait_state(room.box, "on"), "Watch runs, the TV's input was lost",
          (room.hub_state(room.tv), room.hub_state(room.box)))
    room.forget()
    room.restart(while_down=lambda: room.box.by_hand("off"))
    check(room.wait_activity(WATCH), "the Hub is still in Watch", room.hub.http_get("/api/activity"))
    check(room.wait_state(room.tv, "on", "HDMI 1") and room.wait_state(room.amp, "on", "TV") and
          room.wait_state(room.box, "off"), "it learns every state again, the Box switched off meanwhile too",
          [room.hub_state(d) for d in room.devices])
    room.check_arrived({}, "and sends nothing by itself")
    check(room.needed(room.tv) == {"power": False, "input": True} and room.needed(room.box)["power"] is True,
          "the repair list says the TV's input and the Box", (room.needed(room.tv), room.needed(room.box)))
    check(room.fix(room.tv, "input") is True and room.fix(room.box, "power") is True, "both are repaired")
    room.check_arrived({"TV": done("InputHdmi2"), "Box": done("PowerOn")}, "with one command each")
    check_watching(room, "the activity is as it should be")
    room.go(OFF)
    check([d.power for d in room.devices] == ["off"] * 4, "every device is off", [(d.name, d.power) for d in room.devices])


def test_restart_in_a_start(room):
    print("[-] the Hub restarts in the middle of a start")
    room.tv.by_hand("HDMI 2")
    room.forget()
    frames = room.air.tx.lines
    room.request(WATCH)
    wait_for(lambda: room.air.tx.lines > frames)
    whole = []
    room.restart(while_down=lambda: whole.extend(room.tv.received))
    check(whole == done("PowerToggle"), "the TV gets the frame that was on the air", whole)
    check(room.wait_activity(OFF), "the Hub is in no activity: the switch had not ended", room.hub.http_get("/api/activity"))
    check(room.wait_state(room.tv, "on", "HDMI 2"), "but it learns that the TV is on", room.hub_state(room.tv))
    got = wait_stable(lambda: [c for d in room.devices for c, _ in d.received], quiet=1.0)
    check(set(got) <= {"PowerToggle", "PowerOn"}, "and does not go on with the start: no input is sent", got)
    room.go(WATCH)
    check_watching(room, "a new start leaves the TV on and switches the others on")
    check(room.tv.received == done("InputHdmi2"), "the TV gets no toggle, only its input", room.tv.received)
    room.go(OFF)
    check([d.power for d in room.devices] == ["off"] * 4, "every device is off", [(d.name, d.power) for d in room.devices])


class LateRoom(Requests):
    """Two TVs with a discrete power on, whose warm-up is long enough to look into. Nothing confirms the
    commands of the second one."""

    def __init__(self, log_path):
        self.tv = SimDevice("5", "TV", "plugin", ["PowerOn", "PowerOff"], {"HDMI 1": "InputHdmi1", "HDMI 2": "InputHdmi2"},
                            "plugin", warm_up_s=1.0, powerOnDelay=3000)
        self.ir_tv = SimDevice("6", "Set", "ir", ["PowerOn", "PowerOff"], {"HDMI 1": "InputHdmi1", "HDMI 2": "InputHdmi2"},
                               "ha", warm_up_s=1.0, powerOnDelay=2500)
        SimRoom.__init__(self, PORT, [self.tv, self.ir_tv], [
            {"id": WATCH, "name": "Watch", "type": "Custom", "deviceIds": ["6"], "stopSequence": [],
             "startSequence": [step(self.ir_tv, "InputHdmi2")]},
            {"id": GAME, "name": "Game", "type": "Custom", "deviceIds": ["5"], "stopSequence": [],
             "startSequence": [step(self.tv, "InputHdmi2")]}], log_path)


def test_late_state(room):
    print("[-] the state says on: the commands go out all the same, only the warm-up does not")
    tv = room.tv
    tv.by_hand("on")
    check(room.wait_state(tv, "on", "HDMI 1"), "the TV is on", room.hub_state(tv))
    room.forget()
    asked = time.monotonic()
    room.request(GAME)
    check(room.wait_activity(GAME) and time.monotonic() - asked < 2.5, "a start without its warm-up", time.monotonic() - asked)
    room.check_arrived({"TV": done("PowerOn", "InputHdmi2")}, "its power on and its input go out")
    room.send(tv, "PowerOff")
    room.request(OFF)
    check(room.wait_activity(OFF) and room.wait_state(tv, "off"), "off", room.hub_state(tv))

    print("[-] the state said on, but the TV was off")
    tv.by_hand("on")
    check(room.wait_state(tv, "on", "HDMI 2"), "the TV is on", room.hub_state(tv))
    tv.by_hand("HDMI 1")
    check(room.wait_state(tv, "on", "HDMI 1"), "on another input", room.hub_state(tv))
    tv.show_delay_s = NEVER
    tv.by_hand("off")
    check(room.hub_state(tv) == ("on", "HDMI 1"), "switched off by hand, and the Hub has not seen it", room.hub_state(tv))
    room.forget()
    asked = time.monotonic()
    room.request(GAME)
    check(wait_for(lambda: len(tv.received) == 2) and tv.received == [("PowerOn", "done"), ("InputHdmi2", "ignored")],
          "its input command comes while it starts, and is lost", tv.received)
    tv.show_delay_s = 0.0
    tv.show_state()   # off, and on 1 s after the power on
    check(room.wait_state(tv, "on", "HDMI 1"), "the source says off, then on", room.hub_state(tv))
    check(len(tv.received) == 2, "the Hub waits the rest of the warm-up", tv.received)
    check(wait_for(lambda: tv.input == "HDMI 2") and time.monotonic() - asked >= 3.0,
          "then the input command goes out again", (tv.received, time.monotonic() - asked))
    check(room.wait_activity(GAME) and room.wait_state(tv, "on", "HDMI 2"), "the TV is on its input", room.hub_state(tv))
    check(not wait_for(lambda: len(tv.received) > 3, 0.7), "once", tv.received)
    room.go(OFF)
    check(tv.power == "off", "and goes off with the activity", tv.power)

    print("[-] the same, and the source says its old on once more before the off")
    tv.warm_up_s = 2.0
    off_unseen(room, tv)
    room.request(GAME)
    check(wait_for(lambda: len(tv.received) == 2) and tv.received[1] == ("InputHdmi2", "ignored"), "the input command is lost",
          tv.received)
    time.sleep(1.3)   # its reports go on, and the Hub takes one a second
    tv.show_delay_s = 0.0
    tv.show_state()
    check(wait_for(lambda: tv.input == "HDMI 2", 6), "it goes out again all the same", tv.received)
    room.go(OFF)

    print("[-] the same, and a power request comes right before the start")
    tv.warm_up_s = 1.0
    off_unseen(room, tv)
    st, r = room.hub.http_post("/api/device-power", {"device": tv.id, "power": "on"})
    check(st == 200 and (r.get("state"), r.get("reason")) == ("started", "already_on"), "its power on goes out", (st, r))
    room.request(GAME)
    check(wait_for(lambda: ("InputHdmi2", "ignored") in tv.received), "the start takes it over; its input command is lost",
          tv.received)
    tv.show_delay_s = 0.0
    tv.show_state()
    check(wait_for(lambda: tv.input == "HDMI 2", 6), "it goes out again", tv.received)
    room.go(OFF)


def off_unseen(room, tv):
    """The TV is off, switched off by hand, and its source still says on"""
    tv.show_delay_s = 0.0
    tv.by_hand("on")
    tv.by_hand("HDMI 1")
    check(room.wait_state(tv, "on", "HDMI 1"), "the TV is on", room.hub_state(tv))
    tv.show_delay_s = NEVER
    tv.by_hand("off")
    room.forget()


def test_off_after_late_start(room):
    print("[-] the state said on, but the TV was off: an Off that comes while it starts")
    tv = room.ir_tv
    for how in ("Off", "Off, asked again", "a cancel, then Off"):
        off_unseen(room, tv)
        room.request(WATCH)
        check(wait_for(lambda: ("PowerOn", "done") in tv.received), how + ": the TV starts", tv.received)
        time.sleep(0.4)
        if how.startswith("a cancel"):
            room.hub.http_post("/api/activity-cancel", {})
        room.request(OFF)
        check(wait_for(lambda: ("PowerOff", "ignored") in tv.received), "it does not hear the first power off", tv.received)
        if "again" in how:
            room.request(OFF)
        check(wait_for(lambda: tv.power == "off", 6) and tv.received[-1] == ("PowerOff", "done"),
              "a second one at the end of its warm-up switches it off", (tv.power, tv.received))
        tv.show_delay_s = 0.0
        tv.show_state()
        check(room.wait_activity(OFF) and room.wait_state(tv, "off"), "the Hub knows", room.hub_state(tv))


def main():
    with tempfile.TemporaryDirectory(prefix="act_sim_") as tmp:
        log = os.path.join(tmp, "hub.log")
        for room_type, tests, options in (
                (Room, (test_devices, test_start_switch_stop, test_switched_off_by_hand, test_failed_steps, test_slow_devices,
                        test_verified_steps, test_state_from_before, test_answer_lost,
                        test_activity_restart_late_state), {}),
                (Room, (test_old_state, test_quiet_source, test_restart, test_restart_in_a_start), {"report_stale_ms": 3000}),
                (LateRoom, (test_late_state, test_off_after_late_start), {})):
            with room_type(log, **options) as room:
                for test in tests:
                    test(room)
            if failures:
                with open(log, errors="replace") as f:
                    print(f.read()[-6000:])
                break
    if failures:
        print("[-] test_activity_sim_devices: %d check(s) failed" % len(failures))
        return 1
    print("[+] test_activity_sim_devices: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
