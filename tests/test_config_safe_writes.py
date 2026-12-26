#!/usr/bin/env python3
"""
Config saves on a full flash, and config files replaced instead of rewritten in place.

hub_daemon_test runs with a file size limit (RLIMIT_FSIZE, SIGXFSZ ignored) standing in for a
/data partition that runs out of space: every write past the limit fails with EFBIG, as a write
to a full JFFS2 fails with ENOSPC. The saves used to print a cut file over the good one and answer
success. Checks:

  - a device save, a commands batch and an activity save whose file does not fit answer 500
    (the batch with count 0), the file keeps its old bytes, and the daemon still serves the old
    device;
  - a mapping save and a remote layout save that do not fit answer 500 and leave the old file;
  - small saves (settings) still work under the same limit, and no temporary file is left;
  - ethernet.conf is replaced by a new file (new inode), not truncated and rewritten in place;
  - a save while a push for every remote is pending does not write that notice again, and one for a
    single remote, for Home Assistant devices only or unreadable becomes one for every remote.
"""

import json
import os
import stat
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HUB_BIN, HubHarness, build_hub_daemon_test  # noqa: E402

PORT = 8955
FSIZE_LIMIT = 3000  # bytes: the sample devices.json (about 4 KB) no longer fits, settings.json does
failed = 0

WRAPPER = """#!%s
import os, resource, signal, sys
signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
resource.setrlimit(resource.RLIMIT_FSIZE, (%d, %d))
os.execv(%r, [%r] + sys.argv[1:])
"""


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return None


def leftovers(hub):
    out = []
    for root, _, files in os.walk(hub.data_dir):
        out += [os.path.join(root, f) for f in files if ".tmp" in f]
    return out


def full_flash_saves(hub_bin):
    print("[-] Saves that do not fit on the flash")
    with HubHarness(port=PORT, hub_bin=hub_bin) as hub:
        dev_path = os.path.join(hub.data_dir, "config", "devices.json")
        map_path = os.path.join(hub.data_dir, "remote_slot1_map.json")
        layout_path = os.path.join(hub.data_dir, "web_remote_layouts.json")
        dev_before = read(dev_path)
        map_before = read(map_path)
        check(dev_before is not None and len(dev_before) > FSIZE_LIMIT, "sample devices.json larger than the limit")

        st, r = hub.http_post("/api/device-save", {"deviceId": "1", "name": "Renamed on a full flash"})
        check(st == 500 and isinstance(r, dict) and r.get("ok") is False,
              "device save answers 500 (a storage failure, not a bad request)", "%s %s" % (st, r))
        check(read(dev_path) == dev_before, "devices.json keeps its old bytes",
              "%d bytes now" % len(read(dev_path) or b""))
        st, inv = hub.http_get("/api/inventory")
        names = json.dumps(inv) if st == 200 else ""
        check("Renamed on a full flash" not in names, "daemon still serves the old device", str(st))

        st, r = hub.http_post("/api/commands-batch", {"deviceId": "1", "commands": [
            {"name": "FullFlash%d" % i, "raw": "0000 006D 0002 0000 0016 0041 0016 0041"} for i in range(3)]})
        check(st == 500 and isinstance(r, dict) and r.get("ok") is False and r.get("count") == 0,
              "commands batch answers 500 and count 0 when nothing was saved", "%s %s" % (st, r))
        st, r = hub.http_post("/api/command-save", {"deviceId": "1", "name": "FullFlashOne",
                                                     "raw": "0000 006D 0002 0000 0016 0041 0016 0041"})
        check(st == 500 and isinstance(r, dict) and r.get("ok") is False,
              "command save answers 500 when devices.json does not fit", "%s %s" % (st, r))
        st, r = hub.http_post("/api/command-delete", {"deviceId": "1", "command": "PowerOn"})
        check(st == 500 and isinstance(r, dict) and r.get("ok") is False,
              "command delete answers 500 when devices.json cannot be written", "%s %s" % (st, r))
        check(read(dev_path) == dev_before, "devices.json still keeps its old bytes")

        act_path = os.path.join(hub.data_dir, "config", "activities.json")
        act_before = read(act_path)
        steps = [{"type": "Command", "deviceId": "1", "command": "PowerOn"} for _ in range(80)]
        st, r = hub.http_post("/api/activity-save", {"id": "1", "name": "Too big", "startSequence": steps})
        check(st == 500 and isinstance(r, dict) and r.get("ok") is False,
              "activity save answers 500 when activities.json does not fit", "%s %s" % (st, r))
        check(read(act_path) == act_before, "activities.json keeps its old bytes")

        big_map = json.dumps({"activities": {}, "devices": {}, "pad": "x" * (2 * FSIZE_LIMIT)})
        st, r = hub.http_post("/api/rf-mapping-save", None, raw=big_map.encode())
        check(st == 500, "mapping save answers 500", "%s %s" % (st, r))
        check(read(map_path) == map_before, "remote_slot1_map.json keeps its old bytes")

        big_layout = json.dumps({"layouts": ["y" * (2 * FSIZE_LIMIT)]})
        st, r = hub.http_post("/api/ui-remote-layout", None, raw=big_layout.encode())
        check(st == 500, "layout save answers 500", "%s %s" % (st, r))
        check(read(layout_path) is None, "no cut web_remote_layouts.json", "%d bytes" % len(read(layout_path) or b""))

        st, r = hub.http_post("/api/settings", {"hub_name": "Small Save"})
        check(st == 200 and isinstance(r, dict) and r.get("ok") is True, "small save still works", "%s %s" % (st, r))
        settings = json.loads(read(os.path.join(hub.data_dir, "config", "settings.json")) or b"{}")
        check(settings.get("hub_name") == "Small Save", "settings.json written")
        check(leftovers(hub) == [], "no temporary file left", str(leftovers(hub)))


def replaced_not_rewritten():
    print("[-] ethernet.conf replaced through a temporary file")
    old = "ETH_ENABLED=0\n"
    with HubHarness(port=PORT, extra_data_files={"ethernet.conf": old}) as hub:
        path = os.path.join(hub.data_dir, "ethernet.conf")
        ino_before = os.stat(path)[stat.ST_INO]
        st, r = hub.http_post("/api/ethernet-save", {"eth_enabled": True, "eth_mode": "dhcp"})
        check(st == 200 and isinstance(r, dict) and r.get("ok") is True, "ethernet settings saved", "%s %s" % (st, r))
        text = (read(path) or b"").decode()
        check("ETH_ENABLED=1" in text, "new content in ethernet.conf")
        check(os.stat(path)[stat.ST_INO] != ino_before, "ethernet.conf is a new file, not truncated in place")
        check(leftovers(hub) == [], "no temporary file left", str(leftovers(hub)))


def pending_notice():
    print("[-] One notice of a pending push")
    with HubHarness(port=PORT) as hub:
        paths = [os.path.join(hub.data_dir, n) for n in ("rf_sync_pending_details.json", "rf_sync_pending.flag")]

        def save(name):
            st, r = hub.http_post("/api/device-save", {"deviceId": "1", "name": name})
            check(st == 200, "device saved as %s" % name, "%s %s" % (st, r))
            return [os.stat(p)[stat.ST_INO] if os.path.exists(p) else None for p in paths]

        def for_all():
            notice = json.loads(read(paths[0]) or b"{}")
            return notice.get("slot") == 0 and "ha_only" not in notice and "Devices" in notice.get("diff", "")

        first = save("First")
        check(None not in first and for_all(), "a save says that a push is due", str(read(paths[0])))
        check(save("Second") == first, "the next save does not write the notice again")
        for what, text in (("for one remote", '{"slot":2,"diff":"button mappings"}'),
                           ("for Home Assistant devices only", '{"slot":0,"ha_only":true,"diff":"Devices"}'),
                           ("cut short", '{"slot":0,"di')):
            with open(paths[0], "w") as f:
                f.write(text)
            save("After a notice %s" % what)
            check(for_all(), "a notice %s becomes one for every remote" % what, str(read(paths[0])))
        os.unlink(paths[1])
        check(save("After a push")[1] is not None, "details left without the flag do not hide the next change")


def size_limit():
    """A commands batch that takes devices.json to 1 MB or more (CONFIG_FILE_MAX_BYTES, the size
    hub_rf, hub_btstack and the MQTT inventory still read) is refused with 413 and writes nothing;
    under the limit it is saved. Above 4 MB the daemon itself started with no devices."""
    print("[-] devices.json size limit")
    code = "F9470" + "P1F4S1F4" * 1000  # about 9 KB a command
    with HubHarness(port=PORT) as hub:
        dev_path = os.path.join(hub.data_dir, "config", "devices.json")
        before = read(dev_path)
        st, r = hub.http_post("/api/commands-batch", {"deviceId": "1", "commands": [
            {"name": "Big%d" % i, "raw": code} for i in range(5)]})
        check(st == 200 and isinstance(r, dict) and r.get("count") == 5, "a batch under the limit is saved", "%s %s" % (st, r))
        refused = 0
        for n in range(30):   # 30 batches of 5 x 9 KB: past 1 MB
            st, r = hub.http_post("/api/commands-batch", {"deviceId": "1", "commands": [
                {"name": "More%d_%d" % (n, i), "raw": code} for i in range(5)]})
            if st != 200:
                refused = n
                break
        check(st == 413 and isinstance(r, dict) and r.get("ok") is False and r.get("count") == 0,
              "the batch that would pass 1 MB answers 413, count 0", "%s %s" % (st, r))
        size = os.path.getsize(dev_path)
        check(refused > 0 and size < 1000000, "devices.json stays under 1 MB (%d bytes)" % size)
        check(read(dev_path) != before, "the batches before it were saved")
        # every other save says the same, not "flash full?" (hub_btstack drops a 413 link)
        st, r = hub.http_post("/api/command-save", {"deviceId": "1", "name": "One more", "raw": code * 3})
        check(st == 413 and isinstance(r, dict) and "1 MB" in str(r.get("error")),
              "command-save past the limit answers 413 with the size text", "%s %s" % (st, r))
        st, r = hub.http_get("/api/status")
        check(st == 200 and isinstance(r, dict) and r.get("configMaxBytes") == 1000000 and
              0 < r.get("devicesBytes", 0) <= size, "status reports devicesBytes and configMaxBytes", "%s" % r)
        st, r = hub.http_post("/api/command-delete", {"deviceId": "1", "command": "Big0"})
        check(st == 200 and isinstance(r, dict) and r.get("ok") is True, "a delete is saved", "%s %s" % (st, r))
        devices = json.loads(read(dev_path))
        big = {"devices": [{"id": "99", "name": "Big", "type": "IR",
                            "commands": [{"name": "C%d" % i, "raw": code} for i in range(140)]}]}
        st, r = hub.http_post("/import", {"target": "devices", "payload": big}, timeout=10.0)
        check(st == 413 and json.loads(read(dev_path)) == devices,
              "a restore past the limit answers 413 and writes nothing", "%s %s" % (st, r))
        # about 560 KB as sent, but the Hub stores every code as keyCode and raw: over 1 MB
        half = {"devices": [{"id": "99", "name": "Half", "type": "IR",
                             "commands": [{"name": "C%d" % i, "raw": code} for i in range(70)]}]}
        st, r = hub.http_post("/import", {"target": "devices", "payload": half}, timeout=10.0)
        check(st == 413 and json.loads(read(dev_path)) == devices,
              "a restore is measured as the Hub stores it (code twice), not as sent", "%s %s" % (st, r))


def main():
    build_hub_daemon_test()
    size_limit()
    with tempfile.TemporaryDirectory() as tmp:
        wrapper = os.path.join(tmp, "hub_daemon_fsize")
        with open(wrapper, "w") as f:
            f.write(WRAPPER % (sys.executable, FSIZE_LIMIT, FSIZE_LIMIT, HUB_BIN, HUB_BIN))
        os.chmod(wrapper, 0o755)
        full_flash_saves(wrapper)
    replaced_not_rewritten()
    pending_notice()
    if failed:
        print("config safe writes: %d FAILED" % failed)
        sys.exit(1)
    print("all config safe write checks passed")


if __name__ == "__main__":
    main()
