#!/usr/bin/env python3
"""
Hub Pro 2400 (issue #827): the old "All" (7) of a device or command takes every output (127)
once at start, marked with "proPorts": 1 in devices.json; a 7 picked after that is kept. A
standard Hub keeps its 7s. GET /api/status carries ir_outputs (7 on a Pro, else 3).
"""

import json
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, SAMPLE_CONFIG  # noqa: E402

PORT = 8998


def rec(s):
    b = s.encode("ascii") if isinstance(s, str) else s
    return struct.pack("!I", len(b)) + b


def mfg_blob(skin):
    """A 64 KB partition image: 0xFF, records at 0x9000 as on the Hub"""
    recs = b"harmony!" + rec("unitid") + rec("20140101120000-000002") + rec("skin") + rec(skin)
    img = bytearray(b"\xff" * 0x10000)
    img[0x9000:0x9000 + len(recs)] = recs
    return bytes(img)


def devices_config(marker):
    with open(os.path.join(SAMPLE_CONFIG, "devices.json")) as f:
        sample = json.load(f)
    a = dict(sample["devices"][0])
    cmds = [dict(c) for c in a["commands"][:2]]
    cmds[0]["port"] = 7
    cmds[1]["port"] = 3
    a.update(controlPort=7, commands=cmds)
    b = dict(sample["devices"][1])
    b.update(controlPort=2, commands=[dict(c) for c in b["commands"][:1]])
    b["commands"][0].pop("port", None)
    root = {"commandPorts": 1, "devices": [a, b]}
    if marker:
        root["proPorts"] = 1
    return root


def main():
    failed = 0

    def check(cond, name, detail=""):
        nonlocal failed
        if cond:
            print("  PASS %s" % name)
        else:
            failed += 1
            print("  FAIL %s %s" % (name, detail))

    def run(skin, marker):
        with tempfile.NamedTemporaryFile(prefix="mfg_", suffix=".bin", delete=False) as f:
            f.write(mfg_blob(skin))
            mfg_path = f.name
        try:
            with HubHarness(port=PORT, args=["--mfg-file", mfg_path],
                            extra_config_files={"devices.json": devices_config(marker)}) as hub:
                st, s = hub.http_get("/api/status")
                with open(os.path.join(hub.data_dir, "config", "devices.json")) as f:
                    return s.get("ir_outputs"), json.load(f)
        finally:
            os.unlink(mfg_path)

    print("[-] Hub Pro 2400: the old \"All\" (7) becomes every output, once")
    outputs, root = run("115", marker=False)
    a, b = root["devices"][0], root["devices"][1]
    check(outputs == 7, "ir_outputs 7 on a Pro", str(outputs))
    check(root.get("proPorts") == 1, "devices.json marked proPorts 1", str(root.get("proPorts")))
    check(a.get("controlPort") == 127, "device controlPort 7 -> 127", str(a.get("controlPort")))
    check(a["commands"][0].get("port") == 127, "command port 7 -> 127", str(a["commands"][0].get("port")))
    check(a["commands"][1].get("port") == 3, "command port 3 kept", str(a["commands"][1].get("port")))
    check(b.get("controlPort") == 2, "device controlPort 2 kept", str(b.get("controlPort")))

    print("[-] Hub Pro 2400 already marked: a 7 picked later is kept")
    outputs, root = run("115", marker=True)
    a = root["devices"][0]
    check(a.get("controlPort") == 7, "controlPort 7 kept", str(a.get("controlPort")))
    check(a["commands"][0].get("port") == 7, "command port 7 kept", str(a["commands"][0].get("port")))

    print("[-] Standard Hub: 7 stays the three outputs")
    outputs, root = run("0x61", marker=False)
    a = root["devices"][0]
    check(outputs == 3, "ir_outputs 3 on a standard Hub", str(outputs))
    check("proPorts" not in root, "no proPorts marker", str(root.get("proPorts")))
    check(a.get("controlPort") == 7, "controlPort 7 kept", str(a.get("controlPort")))
    check(a["commands"][0].get("port") == 7, "command port 7 kept", str(a["commands"][0].get("port")))

    if failed:
        print("[-] %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] all checks passed")


if __name__ == "__main__":
    main()
