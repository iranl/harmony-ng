"""Activity input selection against the host daemon and mock IR transmitter."""
import json
import time
from pathlib import Path

from hub_harness import HubHarness, SAMPLE_CONFIG
from test_activity_switch_timing import state_of, tx_size, wait_state


def wait_done(hub, activity):
    """The activity runs and nothing is being sent any more: an input position is refused (409) until
    then, and "sending" ends just after "busy" """
    if not wait_state(hub, activity):
        return False
    end = time.monotonic() + 2
    while state_of(hub).get("sending") and time.monotonic() < end:
        time.sleep(.02)
    return not state_of(hub).get("sending")


NAMES = ["TV", "HDMI 1", "HDMI 2", "HDMI 3"]
INPUTS = [{"name": n} for n in NAMES]
MENU = dict(mode="current", open="Source", next="Down",
            confirm="Select", menuDelayMs=300, stepDelayMs=150)


def main():
    raw = json.loads((Path(SAMPLE_CONFIG) / "devices.json").read_text())["devices"][0]["commands"][0]["raw"]
    keys = ["Source", "Down", "Up", "Select", "HDMI1", "HDMI2"]
    devices = [dict(id=i, name="Same TV", type="Television", isPowerAlwaysOn=True,
                    commands=[dict(name=k, raw=raw) for k in keys]) for i in ("tv", "tv2")]
    cfg = {"devices.json": {"devices": devices}, "activities.json": {"activities": []}}
    with HubHarness(port=8978, extra_config_files=cfg) as hub:
        def post(route, expected=200, **data):
            status, reply = hub.http_post("/api/" + route, data)
            assert status == expected, (route, status, reply)
            return reply

        def position(device="tv", **opts):
            return post("input-position", deviceId=device, **opts)["input"]

        def profile(p, device="tv", expected=200, inputs=INPUTS):
            data = {"id": device, "inputSwitching": p}
            if inputs is not None:
                data["inputs"] = inputs
            post("device-save", expected, **data)

        def activity(i, target, device="tv"):
            post("activity-save", id=i, name=i, deviceIds=[device], inputTargets={device: target})

        def plan(i):
            return post("activity", activity=i, dry_run=True)["steps"]

        def commands(i):
            return [s["command"] for s in plan(i) if "command" in s]

        assert "input_switching" in hub.http_get("/api/status")[1]["capabilities"]
        profile(MENU)
        profile(MENU, "tv2")
        profile(dict(MENU, mode="direct"), expected=400, inputs=None)
        profile(dict(MENU, inputs=NAMES), expected=400, inputs=None)
        profile(dict(MENU, stepDelayMs=20), expected=400, inputs=None)
        profile(None, expected=400, inputs=[{"name": "TV"}])
        post("device-save", 400, id="tv", inputs=[{"name": "TV"}, {"name": "TV"}])
        post("device-save", 400, id="tv", inputs=[{"name": str(i)} for i in range(33)])
        post("activity-save", 400, id="bad", inputTargets=["TV"])
        post("input-position", 400, deviceId="tv", input="not present")
        for i, target in enumerate(NAMES):
            activity("act" + str(i), target)
        activity("other", "HDMI 1", "tv2")
        assert "sync" in plan("act0")[0]["notSent"]
        for start, source in enumerate(NAMES):
            position(input=source)
            for end in range(len(NAMES)):
                moves = (end - start) % len(NAMES)
                expected = ["Source"] + ["Down"] * moves + ["Select"] if moves else []
                assert commands("act" + str(end)) == expected, (source, end)
        assert position(input="HDMI 3") == "HDMI 3"
        assert position("tv2") == "" and "notSent" in plan("other")[0]
        assert commands("act0") == ["Source", "Down", "Select"]
        assert commands("act1") == ["Source", "Down", "Down", "Select"]
        assert commands("act3") == [] and position() == "HDMI 3"
        assert [s["delayMs"] for s in plan("act1")[:-1]] == [300, 150, 150, 150]
        post("activity-save", id="act1", name="Renamed", deviceIds=["tv"])
        assert commands("act1") == ["Source", "Down", "Down", "Select"]
        print("PASS unknown position, isolation, validation, wraparound and side-effect-free preview")

        post("settings", dry_run=True)
        post("activity", activity="act0")
        assert wait_done(hub, "act0") and position() == "HDMI 3"
        post("settings", dry_run=False)
        post("ir-send", deviceId="tv", command="Source")
        one = tx_size(hub)
        assert one > 0
        time.sleep(.2)
        post("activity", activity="act1")
        post("input-position", 409, deviceId="tv", input="TV")
        assert wait_done(hub, "act1")
        assert position() == "HDMI 1" and tx_size(hub) == 5 * one, (position(), tx_size(hub), one)
        assert commands("act2") == ["Source", "Down", "Select"]
        post("activity", activity="act0")
        end = time.monotonic() + 2
        while tx_size(hub) == 5 * one and time.monotonic() < end:
            time.sleep(.02)
        post("activity-cancel")
        assert position() == ""
        print("PASS actual mock IR frame count, activity switch, busy correction and cancel")

        # A menu edit during the opening delay must invalidate the already planned arrows and OK.
        profile(dict(MENU, menuDelayMs=1200))
        position(input="TV")
        before = tx_size(hub)
        post("activity", activity="act2")
        end = time.monotonic() + 2
        while tx_size(hub) == before and time.monotonic() < end:
            time.sleep(.02)
        profile(MENU)
        assert wait_done(hub, "act2")
        assert tx_size(hub) == before + one and position() == ""
        position(input="TV")
        post("activity/help", activity="act2")
        assert wait_done(hub, "act2") and position() == "HDMI 2"
        post("poweroff")
        assert wait_done(hub, "-1") and position() == "HDMI 2"
        print("PASS menu change during switch, Help after sync and standby retention")

        profile(dict(MENU, previous="Up"))
        position(input="TV")
        assert commands("act3") == ["Source", "Up", "Select"]
        profile(dict(MENU, mode="fixed"), inputs=None)
        assert position() == ""
        assert commands("act0") == ["Source", "Select"]
        assert commands("act2") == ["Source", "Down", "Down", "Select"]
        profile(dict(mode="cycle", next="Source"))
        position(input="HDMI 2")
        assert commands("act0") == ["Source", "Source"]
        # Reported input from a state source takes precedence over the Hub's estimate.
        post("device-save", id="tv", stateSource="ha")
        post("device-state", reporter="ha", session=1, seq=1,
             states=[{"device": "tv", "available": True, "power": "on", "input": "HDMI 3"}])
        assert commands("act0") == ["Source"]
        post("device-save", id="tv", stateSource="assumed")
        # Mixed list: entry with command sends it directly; without command walks the menu.
        mixed = [{"name": "TV"}, {"name": "HDMI 1", "command": "HDMI1"}, {"name": "HDMI 2", "command": "HDMI2"}, {"name": "HDMI 3"}]
        profile(MENU, inputs=mixed)
        assert commands("act1") == ["HDMI1"]
        assert commands("act2") == ["HDMI2"]
        # Deleting a command on a device with a profile keeps the entry without command.
        post("device-save", id="tv", commands=[dict(name=k, raw=raw) for k in keys if k != "HDMI1"])
        position(input="TV")
        assert commands("act1") == ["Source", "Down", "Select"]
        profile(dict(MENU, next="Missing"), inputs=None)
        position(input="TV")
        assert "command" in plan("act1")[0]["notSent"] and commands("act1") == []
        profile(None, inputs=None, expected=400)
        profile(None, inputs=[{"name": "HDMI 2", "command": "HDMI2"}])
        assert commands("act2") == ["HDMI2"]
        post("activity-save", id="act2", name="Removed", deviceIds=[])
        profile(MENU)
        post("activity-save", id="act2", name="Added again", deviceIds=["tv"])
        assert all("notSent" not in s for s in plan("act2"))
        print("PASS reverse, fixed, cycle, reported input, mixed direct/menu, missing command and removal")


if __name__ == "__main__":
    main()
