#!/usr/bin/env python3
"""
The Logitech protocol shim (port 8088, docs/API.md 1.12) driven the way Hubitat's community
"Logitech Harmony Hub Parent" driver (ogiewon/Hubitat, v0.1.20230311) drives a stock Hub, with
its exact request strings: the provisioning POST with "id": 1 and the Origin header, the
WebSocket with hubId, config (activity roles for volume and channel keys, the Number9 function
for channel numbers), getCurrentActivity, runactivity with "args": {"rule": "start"}, the
notifications it parses, and holdAction with status "pressrelease" (one tap, not a held key).
"""

import copy
import json
import os
import socket
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, WsClient, SAMPLE_CONFIG  # noqa: E402

PORT = 8994
LEGACY_PORT = 18089
WAIT = 15.0
failed = 0

CMD_CONFIG = "vnd.logitech.harmony/vnd.logitech.harmony.engine?config"
CMD_CURRENT = "vnd.logitech.harmony/vnd.logitech.harmony.engine?getCurrentActivity"
CMD_HOLD = "vnd.logitech.harmony/vnd.logitech.harmony.engine?holdAction"


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def load(name):
    with open(os.path.join(SAMPLE_CONFIG, name)) as f:
        return json.load(f)


def fixtures():
    """TV (1) with volume, channel and digit keys; Media Player (2); a receiver (3) with volume
    keys that activity 10 lists in deviceIds; slot 1 sends activity 10's VolumeUp to the receiver"""
    s = load("settings.json")
    s["legacy_enabled"] = True
    devs = load("devices.json")
    raw = devs["devices"][0]["commands"][0]["raw"]
    for d in devs["devices"]:
        if d.get("id") == "1":
            for name in ["Mute", "ChannelUp", "ChannelDown", "PrevChannel"] + [str(n) for n in range(10)]:
                d["commands"].append({"name": name, "raw": raw, "port": 7, "repeats": 1})
    avr = copy.deepcopy(devs["devices"][0])
    avr.update({"id": "3", "name": "Receiver"})
    avr["commands"] = [{"name": n, "raw": raw, "port": 7, "repeats": 1} for n in ("PowerOn", "VolumeUp", "VolumeDown", "Mute")]
    devs["devices"].append(avr)
    acts = load("activities.json")
    for a in acts["activities"]:
        if a.get("id") == "10":
            a["deviceIds"] = ["3"]
    smap = load("remote_slot1_map.json")
    smap["activities"]["10"]["VolumeUp"] = {"type": "command", "action": "device_cmd", "deviceId": "3", "command": "VolumeUp"}
    return s, devs, acts, smap


def provision():
    # Hubitat's httpPost: contentType and requestContentType application/json, the Origin the
    # driver sets, and its body (no trailing space in "id", unlike aioharmony)
    body = '{"id": 1, "cmd": "setup.account?getProvisionInfo", "params": {}}'
    conn = socket.create_connection(("127.0.0.1", LEGACY_PORT), timeout=3.0)
    req = ("POST / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nOrigin: http://sl.dhg.myharmony.com\r\n"
           "Accept: application/json\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n%s"
           % (LEGACY_PORT, len(body), body))
    conn.sendall(req.encode())
    data = b""
    while True:
        chunk = conn.recv(65536)
        if not chunk:
            break
        data += chunk
    conn.close()
    head, _, payload = data.partition(b"\r\n\r\n")
    return int(head.split(b" ")[1]), head.decode(), json.loads(payload.decode() or "{}")


def send(ws, text):
    ws.send_text(text) if hasattr(ws, "send_text") else ws.send_json(json.loads(text))


def recv_until(ws, pred, timeout=5.0):
    before = []
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            m = ws.recv_json(timeout=max(0.05, deadline - time.monotonic()))
        except Exception:
            break
        if m is None:
            break
        if pred(m):
            return m, before
        before.append(m)
    return None, before


def ir_sent(log_path):
    with open(log_path) as f:
        return f.read().count("[DRY-RUN] IR ")


def hold(rid, command, device):
    # deviceCommand() of the driver, character for character
    return ('{"hubId":"' + rid + '","timeout":30,"hbus":{"cmd":"vnd.logitech.harmony/vnd.logitech.harmony.engine?holdAction",'
            '"id": "0", "params":{"status": "pressrelease","timestamp": "0","verb": "render", "action": '
            '"{\\"command\\": \\"' + command + '\\", \\"type\\":\\"IRCommand\\", \\"deviceId\\": \\"' + device + '\\"}"}}}')


def main():
    s, devs, acts, smap = fixtures()
    log_path = os.path.join(tempfile.mkdtemp(prefix="hbus_hubitat_"), "hub.log")
    with HubHarness(port=PORT, args=["--legacy-port", str(LEGACY_PORT), "--ssdp-port", "0"], log_path=log_path,
                    extra_config_files={"settings.json": s, "devices.json": devs, "activities.json": acts},
                    extra_data_files={"remote_slot1_map.json": smap}) as hub:
        print("[-] initialize(): provisioning POST")
        st, head, prov = provision()
        rid = (prov.get("data") or {}).get("activeRemoteId", "")
        check(st == 200 and "application/json" in head and prov.get("id") == 1 and rid.isdigit(),
              "response.data.data.activeRemoteId", str(prov)[:200])

        print("[-] webSocketConnect")
        ws = WsClient("127.0.0.1", LEGACY_PORT, path="/?domain=svcs.myharmony.com&hubId=%s" % rid, timeout=5.0)
        first, _ = recv_until(ws, lambda m: m.get("type") == "connect.stateDigest?notify", WAIT)
        check(first is not None, "connected (digest notify)")

        print("[-] getConfig()")
        send(ws, '{"hubId":"' + rid + '","timeout":60,"hbus":{"cmd":"' + CMD_CONFIG + '","id":"0","params":{"verb":"get"}}}')
        r, _ = recv_until(ws, lambda m: m.get("cmd") == CMD_CONFIG, WAIT)
        check(r is not None and r.get("msg") == "OK", "config: json.cmd matches and msg OK", str(r)[:120])
        acts_out = {a["id"]: a for a in (r or {}).get("data", {}).get("activity", [])}
        a10, a11 = acts_out.get("10", {}), acts_out.get("11", {})
        check(a10.get("roles", {}).get("VolumeActivityRole") == "3",
              "activity 10 VolumeActivityRole is the receiver slot 1 sends VolumeUp to", str(a10.get("roles")))
        check(a10.get("roles", {}).get("ChannelChangingActivityRole") == "1",
              "activity 10 ChannelChangingActivityRole is the TV (first device with ChannelUp)", str(a10.get("roles")))
        check(a11.get("roles", {}).get("VolumeActivityRole") == "1",
              "activity 11 VolumeActivityRole falls back to the first device with VolumeUp", str(a11.get("roles")))
        check("roles" not in acts_out.get("-1", {}), "PowerOff has no roles")
        numeric = [f for g in a10.get("controlGroup", []) if g.get("name") == "NumericBasic" for f in g.get("function", [])]
        n9 = [f for f in numeric if f.get("name") == "Number9"]
        check(len(n9) == 1 and json.loads(n9[0]["action"]).get("deviceId") == "1" and json.loads(n9[0]["action"]).get("command") == "9"
              and n9[0].get("label") == "9", "NumericBasic has Number9 (label and command 9) on the TV", str(numeric[:2]))
        check(len(numeric) == 10, "ten digit functions, one per digit", str(len(numeric)))

        print("[-] getCurrentActivity()")
        send(ws, '{"hubId":"' + rid + '","timeout":30,"hbus":{"cmd":"' + CMD_CURRENT + '","id":"0","params":{"verb": "get","format": "json"}}}')
        r, _ = recv_until(ws, lambda m: m.get("cmd") == CMD_CURRENT, WAIT)
        check(r is not None and r.get("msg") == "OK" and r.get("code") == 200 and r["data"].get("result") == "-1",
              "json.cmd matches, code 200, data.result -1", str(r))

        print("[-] startActivity(10)")
        send(ws, '{"hubId":"' + rid + '","timeout":30,"hbus":{"cmd":"harmony.activityengine?runactivity","id":"0",'
                 '"params":{"async": "true","timestamp": 0,"args": {"rule": "start"},"activityId": "10"}}}')
        fin, frames = recv_until(ws, lambda m: m.get("type") == "harmony.engine?startActivityFinished", WAIT)
        check(fin is not None and fin["data"].get("errorString") == "OK" and fin["data"].get("errorCode") == "200"
              and fin["data"].get("activityId") == "10", "startActivityFinished errorString OK, errorCode \"200\"", str(fin))
        check(any(f.get("type") == "connect.stateDigest?notify" and f["data"].get("activityStatus") == 1
                  and f["data"].get("activityId") == "10" for f in frames), "digest notify activityStatus 1 with activityId 10")
        recv_until(ws, lambda m: m.get("type") == "connect.stateDigest?notify" and m["data"].get("activityStatus") == 2, WAIT)

        print("[-] deviceCommand(): holdAction pressrelease is one tap")
        time.sleep(0.5)
        before = ir_sent(log_path)
        send(ws, hold(rid, "VolumeUp", a10["roles"]["VolumeActivityRole"]))
        m, _ = recv_until(ws, lambda m: m.get("cmd") == CMD_HOLD, 1.0)
        check(m is None, "no reply on success", str(m))
        time.sleep(1.5)
        after = ir_sent(log_path)
        check(after - before == 1, "one IR frame", "%d -> %d" % (before, after))

        print("[-] channelNumber(42): one pressrelease per digit to the Number9 device")
        before = ir_sent(log_path)
        for d in "42":
            send(ws, hold(rid, d, json.loads(n9[0]["action"])["deviceId"]))
        time.sleep(1.5)
        check(ir_sent(log_path) - before == 2, "two IR frames", "%d -> %d" % (before, ir_sent(log_path)))

        print("[-] unknown command for the device: code 500 reply")
        send(ws, hold(rid, "NoSuchKey", "1"))
        m, _ = recv_until(ws, lambda m: m.get("cmd") == CMD_HOLD, WAIT)
        check(m is not None and m.get("code") == 500, "holdAction error reply", str(m))

        print("[-] stopActivity(): runactivity -1")
        send(ws, '{"hubId":"' + rid + '","timeout":30,"hbus":{"cmd":"harmony.activityengine?runactivity","id":"0",'
                 '"params":{"async": "true","timestamp": 0,"args": {"rule": "start"},"activityId": "-1"}}}')
        fin, _ = recv_until(ws, lambda m: m.get("type") == "harmony.engine?startActivityFinished", WAIT)
        check(fin is not None and fin["data"].get("activityId") == "-1" and fin["data"].get("errorCode") == "200",
              "startActivityFinished -1", str(fin))
        ws.close()

    if failed:
        print("\n%d HUBITAT SHIM CHECK(S) FAILED" % failed)
        sys.exit(1)
    print("\nALL HUBITAT SHIM CHECKS PASSED")


if __name__ == "__main__":
    main()
