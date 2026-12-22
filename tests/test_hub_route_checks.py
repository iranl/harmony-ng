#!/usr/bin/env python3
"""
Route checks of hub_daemon (port 9101, own mock root, clients bound to 127.0.0.2, auth off):

 1  the key map and layout saves refuse a body their readers would not load (not JSON, not an
    object, empty, larger than the readers take) and keep the stored file
 2  custom icons: an image over 16 KB is refused (was saved cut), the number of icons is
    limited, and delete removes only icons the upload route made (not a stock icon) and, with
    them, only their own older name
 3  query parameters are matched by their whole name and end at '&' (logs source, rf-mapping
    slot, device delete id)
 4  GET /api/logs reads the files the Hub writes (harmony-init.log, harmony-network.log)
 5  factory reset does not answer "initiated" when its script is not installed
 6  POST /api/settings refuses a timezone name the Hub does not know (it ran as CET)
 7  mqtt.json, which holds the broker password, is made readable by its owner only
 8  there is no stock resources delete any more (no disk-space fields, the action does nothing)
 9  a packed icon archive (tools/icon_pack.py): icons are served from it, listed from its index,
    and the copy an older firmware unpacked into /tmp is removed
10  a packed icon archive of another pack version (after a downgrade) is unpacked into /tmp
    (RAM) as a plain archive only when the free RAM allows it, logged once either way; a plain
    tar.gz is unpacked whatever the RAM, by one extraction for 16 requests at once; the pack version of tools/icon_pack.py and the firmware
    match
11  a key map at the size limit (REMOTE_MAP_FILE_MAX, payload/source/remote_slots.h, the HTTP
    limit of the saves): GET /api/rf-mapping, /api/remote-mapping and /api/ui-remote-layout
    answer an error for a stored one, not an empty map; a restore (one section, or in a bundle)
    and a slot copy refuse it; one byte less is served, restored and copied; an indented map is
    restored and copied compact; at the start hub_daemon rewrites an indented map over the
    limit compact when it then fits
"""

import base64
import json
import os
import socket
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import TMP_WWW, HubHarness  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))

PORT = 9101
HOST = "127.0.0.2"
failed = 0
PNG_SIG = b"\x89PNG\r\n\x1a\n"


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def raw(method, path, body=b"", binary=False):
    """binary: the body as bytes, and Connection: close (a static file keeps the connection open)"""
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind((HOST, 0))
    s.settimeout(8)
    s.connect((HOST, PORT))
    s.sendall(("%s %s HTTP/1.1\r\nHost: %s:%d\r\nContent-Type: application/json\r\nContent-Length: %d\r\n%s\r\n"
               % (method, path, HOST, PORT, len(body), "Connection: close\r\n" if binary else "")).encode() + body)
    out = b""
    try:
        while True:
            c = s.recv(65536)
            if not c:
                break
            out += c
    except (socket.timeout, ConnectionResetError):
        pass
    s.close()
    try:
        st = int(out.split(b" ", 2)[1])
    except (IndexError, ValueError):
        st = 0
    b = out.partition(b"\r\n\r\n")[2]
    if binary:
        return st, b
    try:
        return st, json.loads(b)
    except ValueError:
        return st, b.decode("utf-8", "replace")


def read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return None


def test_map_saves():
    print("[-] 1  key map and layout saves")
    with HubHarness(port=PORT, host=HOST) as hub:
        layouts = os.path.join(hub.data_dir, "web_remote_layouts.json")
        slot1 = os.path.join(hub.data_dir, "remote_slot1_map.json")
        btmap = os.path.join(hub.data_dir, "bt_remote_map.json")
        st, _ = raw("POST", "/api/ui-remote-layout", json.dumps({"layouts": {"a": {"rows": 1}}}).encode())
        check(st == 200, "valid layout saved", str(st))
        good_layout = read(layouts)
        st, _ = raw("POST", "/api/ui-remote-layout", b"this is not JSON <<<")
        check(st == 400, "non-JSON layout refused", str(st))
        check(read(layouts) == good_layout, "stored layout kept")
        st, _ = raw("POST", "/api/ui-remote-layout", json.dumps({"layouts": {"big": "x" * 270000}}).encode())
        check(st == 413, "layout larger than the reader takes refused", str(st))
        check(read(layouts) == good_layout, "stored layout kept after the large one")
        before = read(slot1)
        st, _ = raw("POST", "/api/rf-mapping-save", b'{"activities": {"1": {"Vol')
        check(st == 400, "cut key map refused", str(st))
        check(read(slot1) == before, "stored slot 1 map kept")
        st, _ = raw("POST", "/api/rf-mapping-save", b'[1, 2, 3]')
        check(st == 400, "key map that is not an object refused", str(st))
        st, _ = raw("POST", "/api/remote-mapping-save", b"garbage")
        check(st == 400, "garbage BLE map refused", str(st))
        check(read(btmap) is None or read(btmap) != b"garbage", "garbage not stored")
        st, _ = raw("POST", "/api/remote-mapping-save", b"")
        check(st == 400, "empty body refused", str(st))
        st, _ = raw("POST", "/api/rf-mapping-save?slot=2", json.dumps({"activities": {}}).encode())
        check(st == 200 and read(os.path.join(hub.data_dir, "remote_slot2_map.json")) is not None,
              "valid slot 2 map saved", str(st))


MAP_MAX = 256 * 1024


def map_text(size):
    """A valid key map of exactly size bytes"""
    head = '{"activities":{},"devices":{},"pad":"'
    return head + "x" * (size - len(head) - 2) + '"}'


def test_map_size_limit():
    print("[-] 11 key maps at the size limit")
    with HubHarness(port=PORT, host=HOST) as hub:
        slot = lambda n: os.path.join(hub.data_dir, "remote_slot%d_map.json" % n)
        with open(slot(1), "w") as f:
            f.write(map_text(MAP_MAX))
        st, r = raw("GET", "/api/rf-mapping?slot=1")
        check(st == 500 and isinstance(r, dict) and r.get("ok") is False and "mappings" not in r
              and "export a backup" in r.get("error", ""),
              "a stored map at the limit is an error, not an empty map", "%s %s" % (st, str(r)[:120]))
        before = read(slot(2))
        st, r = raw("POST", "/api/rf-mapping-copy", json.dumps({"from": 1, "to": 2, "targetHasScreen": True}).encode())
        check(st == 500 and read(slot(2)) == before, "a copy of it refused, the target kept",
              "%s %s" % (st, str(r)[:120]))
        with open(slot(1), "w") as f:
            f.write(map_text(MAP_MAX - 1))
        st, r = raw("GET", "/api/rf-mapping?slot=1")
        check(st == 200 and isinstance(r, dict) and "pad" in r, "one byte less is served", str(st))
        st, r = raw("POST", "/api/rf-mapping-copy", json.dumps({"from": 1, "to": 2, "targetHasScreen": True}).encode())
        check(st == 200 and len(read(slot(2)) or b"") == MAP_MAX - 1, "and copied", "%s %s" % (st, str(r)[:120]))
        st, _ = raw("POST", "/api/rf-mapping-save?slot=3", map_text(MAP_MAX - 1).encode())
        check(st == 200 and len(read(slot(3)) or b"") == MAP_MAX - 1, "and saved", str(st))
        st, _ = raw("POST", "/api/rf-mapping-save?slot=3", map_text(MAP_MAX).encode())
        check(st == 413, "a save at the limit refused", str(st))

        before = read(slot(4))
        st, r = raw("POST", "/import", json.dumps({"target": "remote_slot4_map", "payload": map_text(MAP_MAX)}).encode())
        check(st == 413 and read(slot(4)) == before and "256 KB" in str(r),
              "a restored map at the limit refused, nothing written", "%s %s" % (st, str(r)[:160]))
        st, r = raw("POST", "/import", json.dumps({"target": "bundle", "payload": {
            "remote_slot4_map": map_text(MAP_MAX - 1), "remote_slot5_map": map_text(MAP_MAX)}}).encode())
        check(st == 413 and read(slot(4)) == before and "remote_slot5_map" in str(r),
              "a bundle with one refused, nothing written", "%s %s" % (st, str(r)[:160]))
        st, r = raw("POST", "/import", json.dumps({"target": "remote_slot4_map", "payload": map_text(MAP_MAX - 1)}).encode())
        check(st == 200 and len(read(slot(4)) or b"") == MAP_MAX - 1, "one byte less is restored",
              "%s %s" % (st, str(r)[:160]))
        st, r = raw("POST", "/import", json.dumps({"target": "ui-remote-layout", "payload": map_text(MAP_MAX)}).encode())
        check(st == 413 and "256 KB" in str(r), "a restored layout at the limit refused", "%s %s" % (st, str(r)[:160]))
        bt = os.path.join(hub.data_dir, "bt_remote_map.json")
        bt_before = read(bt)
        st, r = raw("POST", "/import", json.dumps({"target": "bt_remote_map", "payload": map_text(MAP_MAX)}).encode())
        check(st == 413 and read(bt) == bt_before and "256 KB" in str(r),
              "a restored Bluetooth map at the limit refused, nothing written", "%s %s" % (st, str(r)[:160]))
        st, r = raw("POST", "/import", json.dumps({"target": "bundle", "payload": {
            "bt_remote_map": map_text(MAP_MAX - 1), "remote_slot5_map": map_text(MAP_MAX)}}).encode())
        check(st == 413 and "remote_slot5_map" in str(r) and "256 KB" in str(r) and read(bt) == bt_before,
              "a bundle's refused map says the map limit", "%s %s" % (st, str(r)[:160]))
        # an indented map over the limit only by its indentation is written compact (the file's size counts)
        st, r = raw("POST", "/import", json.dumps({"target": "remote_slot4_map", "payload": indented_map(300001)}).encode())
        stored = read(slot(4)) or b""
        check(st == 200 and stored == compact_of(indented_map(300001)).encode(),
              "a restored indented map over the limit that fits compact is written compact",
              "%s %s %d bytes" % (st, str(r)[:160], len(stored)))

        # the Bluetooth map: GET answers an error at the limit, not the empty default map
        with open(bt, "w") as f:
            f.write(map_text(MAP_MAX))
        st, r = raw("GET", "/api/remote-mapping")
        check(st == 500 and isinstance(r, dict) and r.get("ok") is False and "remote" not in r
              and "export a backup" in r.get("error", ""),
              "a stored Bluetooth map at the limit is an error, not an empty map", "%s %s" % (st, str(r)[:120]))
        with open(bt, "w") as f:
            f.write(map_text(MAP_MAX - 1))
        st, r = raw("GET", "/api/remote-mapping")
        check(st == 200 and isinstance(r, dict) and "pad" in r, "one byte less is served", str(st))

        # pair and unpair write the Bluetooth map compact, and never one the Hub does not read
        addr = "AA:BB:CC:DD:EE:01"
        small = '{"activities": {"10": {"VolumeUp": {"deviceId": "1", "command": "VolumeUp"}}},\n  "remote": {}\n}'
        with open(bt, "w") as f:
            f.write(small)
        st, r = raw("POST", "/api/remote-pair", json.dumps({"bdaddr": addr}).encode())
        got = read(bt) or b""
        check(st == 200 and json.loads(got).get("remote", {}).get("bdaddr") == addr and b"\n" not in got
              and b": " not in got, "a pair writes the Bluetooth map compact", "%s %s %r" % (st, str(r)[:120], got[:120]))
        st, r = raw("POST", "/api/remote-unpair")
        got = read(bt) or b""
        check(st == 200 and isinstance(r, dict) and r.get("map_cleared") is True and b"bdaddr" not in got
              and got == compact_of(small).encode(), "an unpair writes it compact without the address",
              "%s %s %r" % (st, str(r)[:120], got[:120]))
        near = '{"activities":{},"devices":{},"remote":{},"pad":"'
        near += "x" * (MAP_MAX - 10 - len(near) - 2) + '"}'
        with open(bt, "w") as f:
            f.write(near)
        st, r = raw("POST", "/api/remote-pair", json.dumps({"bdaddr": addr}).encode())
        check(st == 200 and read(bt) == near.encode(),
              "a pair that would bring the map to the limit keeps the map as it was",
              "%s %s %d bytes" % (st, str(r)[:120], len(read(bt) or b"")))
        nums = '{"remote":{"bdaddr":"%s"},"n":[' % addr + ",".join(["1e9"] * 30000) + "]}"
        with open(bt, "w") as f:
            f.write(nums)
        st, r = raw("POST", "/api/remote-unpair")
        check(st == 200 and isinstance(r, dict) and r.get("map_cleared") is False and read(bt) == nums.encode(),
              "an unpair that would print the map at the limit keeps it, map_cleared false",
              "%s %s %d bytes" % (st, str(r)[:120], len(read(bt) or b"")))

        # the web remote layouts: the same
        lay = os.path.join(hub.data_dir, "web_remote_layouts.json")
        with open(lay, "w") as f:
            f.write(map_text(MAP_MAX))
        st, r = raw("GET", "/api/ui-remote-layout")
        check(st == 500 and isinstance(r, dict) and r.get("ok") is False and "layouts" not in r
              and "export a backup" in r.get("error", ""),
              "stored layouts at the limit are an error, not empty layouts", "%s %s" % (st, str(r)[:120]))
        with open(lay, "w") as f:
            f.write(map_text(MAP_MAX - 1))
        st, r = raw("GET", "/api/ui-remote-layout")
        check(st == 200 and isinstance(r, dict) and "pad" in r, "one byte less is served", str(st))

        # the copy to a slot without a screen is written compact: a compact source just under the
        # limit fits; one whose numbers print longer (1e9) does not and is refused
        src = ('{"activities":{"10":{"screen_buttons":[1]' + "".join(',"k%05d":1' % i for i in range(15000))
               + '}},"devices":{},"pad":"')
        src += "x" * (MAP_MAX - 1 - len(src) - 2) + '"}'
        with open(slot(1), "w") as f:
            f.write(src)
        st, r = raw("POST", "/api/rf-mapping-copy", json.dumps({"from": 1, "to": 2, "targetHasScreen": False}).encode())
        got = read(slot(2)) or b""
        check(st == 200 and len(got) < MAP_MAX and b"screen_buttons" not in got and b"\n" not in got,
              "a copy without the screen parts is written compact", "%s %s %d bytes" % (st, str(r)[:120], len(got)))
        nums = '{"activities":{},"devices":{},"n":[' + ",".join(["1e9"] * 30000) + "]}"
        with open(slot(1), "w") as f:
            f.write(nums)
        before = read(slot(2))
        st, r = raw("POST", "/api/rf-mapping-copy", json.dumps({"from": 1, "to": 2, "targetHasScreen": False}).encode())
        check(st == 413 and isinstance(r, dict) and r.get("ok") is False and read(slot(2)) == before,
              "a copy that comes out at the limit refused (413), the target kept",
              "%s %s source %d bytes" % (st, str(r)[:120], len(nums)))

        # slot 1's old map file (elite_remote_map.json) is read as slot 1's: not copied as an empty
        # map when it is too large for the Hub
        os.unlink(slot(1))
        elite = os.path.join(hub.data_dir, "elite_remote_map.json")
        with open(elite, "w") as f:
            f.write(map_text(MAP_MAX))
        before = read(slot(2))
        st, r = raw("POST", "/api/rf-mapping-copy", json.dumps({"from": 1, "to": 2, "targetHasScreen": True}).encode())
        check(st == 500 and read(slot(2)) == before, "a copy of slot 1's old map file at the limit refused",
              "%s %s" % (st, str(r)[:120]))
        with open(elite, "w") as f:
            f.write(map_text(MAP_MAX - 1))
        st, r = raw("POST", "/api/rf-mapping-copy", json.dumps({"from": 1, "to": 2, "targetHasScreen": True}).encode())
        check(st == 200 and len(read(slot(2)) or b"") == MAP_MAX - 1, "one byte less is copied", "%s %s" % (st, str(r)[:120]))
        os.unlink(elite)
    test_map_start_compact()


def indented_map(size, pad=100):
    """A valid key map of exactly size bytes, pad characters of text, spaces and line ends after
    its first brace (as an indented writer leaves them)"""
    tail = map_text(len('{"activities":{},"devices":{},"pad":"') + pad + 2)[1:]
    gap = size - 1 - len(tail)
    return "{" + "".join("\n" if i % 64 == 63 else " " for i in range(gap)) + tail


def compact_of(text):
    return json.dumps(json.loads(text), separators=(",", ":"))


def test_map_start_compact():
    """hub_daemon's start: a stored map or layout over the limit only because it is indented (an
    older version wrote some maps indented, and read them up to 500000 bytes) is rewritten compact,
    so the slot keeps its bindings; one that does not fit compact is left and logged"""
    print("[-] 11 key maps over the limit at the start")
    ind = indented_map(300001)
    too_big = indented_map(300000, MAP_MAX)
    log_fd, log_path = tempfile.mkstemp(prefix="route_checks_", suffix=".log")
    os.close(log_fd)
    try:
        with HubHarness(port=PORT, host=HOST, log_path=log_path, extra_data_files={
                "remote_slot1_map.json": ind, "remote_slot3_map.json": too_big, "bt_remote_map.json": ind,
                "web_remote_layouts.json": ind}) as hub:
            slot = lambda n: os.path.join(hub.data_dir, "remote_slot%d_map.json" % n)
            st, r = raw("GET", "/api/rf-mapping?slot=1")
            check(st == 200 and isinstance(r, dict) and "pad" in r and read(slot(1)) == compact_of(ind).encode(),
                  "an indented slot map over the limit that fits compact is rewritten compact and served",
                  "%s %s" % (st, str(r)[:120]))
            st, r = raw("GET", "/api/remote-mapping")
            check(st == 200 and isinstance(r, dict) and "pad" in r, "and the Bluetooth map", "%s %s" % (st, str(r)[:120]))
            st, r = raw("GET", "/api/ui-remote-layout")
            check(st == 200 and isinstance(r, dict) and "pad" in r, "and the web remote layouts", "%s %s" % (st, str(r)[:120]))
            st, r = raw("GET", "/api/rf-mapping?slot=3")
            check(st == 500 and read(slot(3)) == too_big.encode(), "one over the limit even compact is left as it is",
                  "%s %s" % (st, str(r)[:120]))
        with open(log_path, errors="replace") as f:
            log = f.read()
        check("remote_slot1_map.json rewritten compact" in log and "remote_slot3_map.json is 300000 bytes" in log
              and "left as it is" in log, "both are logged", log[-400:])
    finally:
        os.unlink(log_path)


def upload(name, data):
    return raw("POST", "/api/custom-icons", json.dumps(
        {"name": name, "image_base64": "data:image/png;base64," + base64.b64encode(data).decode()}).encode())


def test_icons():
    print("[-] 2  custom icons")
    tag = "p%d" % os.getpid()
    tmp_icons = os.path.join(TMP_WWW, "assets", "icons")
    made = []
    with HubHarness(port=PORT, host=HOST, extra_root_files={"harmony/custom_icons/.keep": ""}) as hub:
        cache_icons = os.path.join(hub.mock_dir, "cache", "www", "assets", "icons")
        os.makedirs(cache_icons, exist_ok=True)
        custom = os.path.join(hub.data_dir, "custom_icons")
        stock = os.path.join(cache_icons, "stock%s.png" % tag)
        with open(stock, "wb") as f:
            f.write(PNG_SIG + b"stock")

        st, r = upload("big" + tag, PNG_SIG + b"\0" * 20000)
        check(st == 413, "20 KB image refused", "%s %s" % (st, r))
        check(not os.path.exists(os.path.join(custom, "custom_big%s.png" % tag)), "nothing saved for it")

        st, r = upload("ok" + tag, PNG_SIG + b"\0" * 500)
        made.append("custom_ok%s.png" % tag)
        saved = read(os.path.join(custom, "custom_ok%s.png" % tag))
        check(st == 200 and saved is not None and len(saved) == 508, "small image saved whole", "%s %s" % (st, r))

        st, _ = raw("DELETE", "/api/custom-icons?filename=stock%s.png" % tag)
        check(os.path.exists(stock), "stock icon not deleted", str(st))
        st, _ = raw("DELETE", "/api/custom-icons?filename=..%2Fx.png")
        check(st == 400, "name outside the pattern refused", str(st))
        st, _ = raw("DELETE", "/api/custom-icons?filename=custom_ok%s.png&_=1" % tag)
        check(st == 200 and not os.path.exists(os.path.join(custom, "custom_ok%s.png" % tag)),
              "uploaded icon deleted (extra query parameter)", str(st))

        # The older name of the same icon goes with it; another icon that shares the part after
        # the first '_' stays (deleting "activity_watch_tv.png" removed "watch_tv.png")
        for n in ("activity_watch_tv%s.png" % tag, "watch_tv%s.png" % tag,
                  "activity_77%s.png" % tag, "77%s.png" % tag):
            with open(os.path.join(custom, n), "wb") as f:
                f.write(PNG_SIG + b"\0" * 10)
        st, _ = raw("DELETE", "/api/custom-icons?filename=activity_watch_tv%s.png" % tag)
        check(st == 200 and not os.path.exists(os.path.join(custom, "activity_watch_tv%s.png" % tag)),
              "icon deleted by file name", str(st))
        check(os.path.exists(os.path.join(custom, "watch_tv%s.png" % tag)),
              "other icon sharing the name after '_' kept")
        st, _ = raw("DELETE", "/api/custom-icons?id=77%s&type=activity" % tag)
        check(st == 200 and not os.path.exists(os.path.join(custom, "activity_77%s.png" % tag))
              and not os.path.exists(os.path.join(custom, "77%s.png" % tag)),
              "icon deleted by id, its older name too", str(st))
        os.unlink(os.path.join(custom, "watch_tv%s.png" % tag))

        for i in range(128):
            with open(os.path.join(custom, "custom_fill_%03d.png" % i), "wb") as f:
                f.write(PNG_SIG + b"\0" * 100)
        st, r = upload("more" + tag, PNG_SIG + b"\0" * 100)
        made.append("custom_more%s.png" % tag)
        check(st == 507, "no new icon past the limit", "%s %s" % (st, r))
        st, r = upload("fill_000", PNG_SIG + b"\0" * 100)
        check(st == 200, "replacing an existing icon is not a new one", str(st))
    for n in made + ["custom_fill_000.png"]:
        try:
            os.unlink(os.path.join(tmp_icons, n))
        except OSError:
            pass


def test_packed_icons():
    print("[-] 9  stock icons read from the packed icon archive")
    import icon_pack
    import test_icon_pack
    tag = "p%d" % os.getpid()
    tmp_icons = os.path.join(TMP_WWW, "assets", "icons")
    os.makedirs(tmp_icons, exist_ok=True)
    with open(os.path.join(tmp_icons, "stale%s.png" % tag), "wb") as f:
        f.write(PNG_SIG)
    files = test_icon_pack.make_files()
    with HubHarness(port=PORT, host=HOST) as hub:
        os.makedirs(os.path.join(hub.mock_dir, "cache"), exist_ok=True)
        archive = os.path.join(hub.mock_dir, "cache", "icons.tar.gz")
        test_icon_pack.make_archive(archive, files)
        icon_pack.pack(archive, archive)
        st, b = raw("GET", "/assets/icons/shared.png", binary=True)
        check(st == 200 and b == b"from-b", "folder icon by file name (later folder)", "%s %r" % (st, b[:20]))
        st, b = raw("GET", "/assets/icons/a/shared.png", binary=True)
        check(st == 200 and b == b"from-a", "icon by its folder path", "%s %r" % (st, b[:20]))
        st, b = raw("GET", "/assets/icons/big.png", binary=True)
        check(st == 200 and b == files["icons/big.png"], "icon larger than a part, byte for byte", str(st))
        st, r = raw("GET", "/api/icons")
        check(st == 200 and isinstance(r, list) and "top02.png" in r and "shared.png" in r
              and not any("/" in n for n in r), "icon list from the index", repr(r)[:80])
        st, r = raw("GET", "/api/status")
        check(isinstance(r, dict) and r.get("has_icons") is True, "has_icons", repr(r)[:80])
        st, b = raw("GET", "/api/icons/archive", binary=True)
        check(st == 200 and b == read(archive), "archive route sends the packed archive as it is", str(st))
        check(not os.path.exists(tmp_icons), "unpacked copy in /tmp removed")


def wait_for_path(path, secs):
    """True as soon as path exists, False after secs (the unpacking runs in its own thread)"""
    end = time.time() + secs
    while time.time() < end:
        if os.path.exists(path):
            return True
        time.sleep(0.1)
    return os.path.exists(path)


def header_pack_version():
    """ICON_PACK_VERSION from payload/source/icon_pack.h"""
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(os.path.join(root, "payload", "source", "icon_pack.h")) as f:
        for line in f:
            parts = line.split()
            if len(parts) >= 3 and parts[:2] == ["#define", "ICON_PACK_VERSION"]:
                return int(parts[2])
    return None


def test_other_version_pack():
    print("[-] 10 a packed icon archive of another pack version: unpacked into /tmp (RAM) only when it fits")
    import shutil
    import icon_pack
    import test_icon_pack
    check(header_pack_version() == icon_pack.EXTRA_VERSION, "tools/icon_pack.py and icon_pack.h: same pack version",
          "%r %r" % (header_pack_version(), icon_pack.EXTRA_VERSION))
    other = icon_pack.EXTRA_VERSION + 1
    tmp_icons = os.path.join(TMP_WWW, "assets", "icons")
    files = test_icon_pack.make_files()
    log_path = os.path.join(TMP_WWW, "route_checks_%d.log" % os.getpid())
    head = "pack version %d, this firmware reads version %d: " % (other, icon_pack.EXTRA_VERSION)
    refused = head + "not unpacked into /tmp"
    unpacked = head + "unpacked into /tmp as a plain archive"

    def other_pack(archive):
        test_icon_pack.make_archive(archive, files)
        icon_pack.pack(archive, archive)
        blob = bytearray(read(archive))
        blob[16] = other  # pack version byte of the 'HI' gzip field
        with open(archive + ".new", "wb") as f:
            f.write(blob)
        os.rename(archive + ".new", archive)

    def log_count(msg):
        with open(log_path, "rb") as f:
            return f.read().decode(errors="replace").count(msg)

    for free_kb, fits in (("1024", False), ("1048576", True)):
        shutil.rmtree(tmp_icons, ignore_errors=True)
        os.makedirs(os.path.join(TMP_WWW, "assets"), exist_ok=True)
        try:
            with HubHarness(port=PORT, host=HOST, log_path=log_path,
                            env={"HARMONY_TEST_FREE_RAM_KB": free_kb, "HARMONY_TEST_EXTRACT_DELAY_MS": "200"}) as hub:
                os.makedirs(os.path.join(hub.mock_dir, "cache"), exist_ok=True)
                archive = os.path.join(hub.mock_dir, "cache", "icons.tar.gz")
                other_pack(archive)
                for _ in range(3):
                    raw("GET", "/api/icons")
                if not fits:
                    st, b = raw("GET", "/assets/icons/shared.png", binary=True)
                    check(st != 200, "%s KB free: icon of the version %d pack not served" % (free_kb, other),
                          "%s %r" % (st, b[:20]))
                    st, r = raw("GET", "/api/status")
                    check(isinstance(r, dict) and r.get("has_icons") is False, "%s KB free: has_icons false" % free_kb,
                          repr(r)[:80])
                    check(not wait_for_path(tmp_icons, 3), "%s KB free: not unpacked into /tmp" % free_kb)
                    n = log_count(refused)
                    check(n == 1, "%s KB free: refusal logged once over three requests" % free_kb, "%d lines" % n)

                    # a plain tar.gz is unpacked whatever the RAM, by one extraction even when
                    # many HTTP workers ask for the icons at once
                    test_icon_pack.make_archive(archive + ".new", files)
                    os.rename(archive + ".new", archive)
                    import threading
                    workers = [threading.Thread(target=raw, args=("GET", "/api/icons")) for _ in range(16)]
                    for w in workers:
                        w.start()
                    for w in workers:
                        w.join()
                    check(wait_for_path(os.path.join(tmp_icons, "shared.png"), 10),
                          "%s KB free: plain archive unpacked into /tmp" % free_kb)
                    time.sleep(1)
                    n = log_count("[+] Unpacking icon archive ")
                    check(n == 1, "%s KB free: 16 requests at once start one extraction" % free_kb, "%d" % n)
                else:
                    check(wait_for_path(os.path.join(tmp_icons, "shared.png"), 10),
                          "%s KB free: version %d pack unpacked into /tmp" % (free_kb, other))
                    st, b = raw("GET", "/assets/icons/shared.png", binary=True)
                    check(st == 200 and b == files["icons/b/shared.png"], "%s KB free: icon served from /tmp" % free_kb,
                          "%s %r" % (st, b[:20]))
                    n = log_count(unpacked)
                    check(n == 1, "%s KB free: unpacking logged once" % free_kb, "%d lines" % n)
                    check(log_count(refused) == 0, "%s KB free: no refusal logged" % free_kb)
        finally:
            shutil.rmtree(tmp_icons, ignore_errors=True)
            try:
                os.unlink(log_path)
            except OSError:
                pass


def test_query_params():
    print("[-] 3  query parameters, 4  log files")
    with HubHarness(port=PORT, host=HOST, extra_data_files={"mqtt.json": {"enabled": False, "password": "x"}}) as hub:
        mode = os.stat(os.path.join(hub.data_dir, "mqtt.json")).st_mode & 0o777
        check(mode == 0o600, "mqtt.json (broker password) readable by its owner only", oct(mode))
        st, r = raw("GET", "/api/logs?source=rf&_=123")
        check(st == 200 and isinstance(r, dict) and r.get("source") == "rf", "source=rf with an extra parameter",
              repr(r)[:80])
        st, r = raw("GET", "/api/logs?source=rfoo")
        check(isinstance(r, dict) and r.get("source") == "daemon", "source=rfoo is not rf", repr(r)[:80])
        with open(os.path.join(hub.data_dir, "remote_slot2_map.json"), "w") as f:
            json.dump({"activities": {"77": {"VolumeUp": {"deviceId": "1", "command": "VolumeUp"}}}}, f)
        st, r = raw("GET", "/api/rf-mapping?slot=25")
        txt = json.dumps(r)
        check('"77"' not in txt, "slot=25 is not slot 2", txt[:80])
        st, r = raw("GET", "/api/rf-mapping?x=1&slot=2")
        check('"77"' in json.dumps(r), "slot=2 after another parameter", json.dumps(r)[:80])

        marks = {}
        for path in ("/tmp/harmony-init.log", "/tmp/harmony-network.log"):
            if os.path.exists(path):
                continue
            marks[path] = "MARK-%s-%d" % (os.path.basename(path), os.getpid())
            with open(path, "w") as f:
                f.write(marks[path] + "\n")
        try:
            if "/tmp/harmony-init.log" in marks:
                st, r = raw("GET", "/api/logs")
                check(marks["/tmp/harmony-init.log"] in (r.get("logs", "") if isinstance(r, dict) else ""),
                      "daemon log is harmony-init.log")
            else:
                print("  SKIP daemon log check (/tmp/harmony-init.log exists on this host)")
            if "/tmp/harmony-network.log" in marks:
                st, r = raw("GET", "/api/logs?source=network")
                check(marks["/tmp/harmony-network.log"] in (r.get("logs", "") if isinstance(r, dict) else ""),
                      "network log is harmony-network.log")
            else:
                print("  SKIP network log check (/tmp/harmony-network.log exists on this host)")
        finally:
            for path in marks:
                os.unlink(path)

        print("[-] 6  timezones")
        st, r = raw("POST", "/api/settings", json.dumps({"timezone": "America/Argentina/Buenos_Aires"}).encode())
        check(st == 400, "unlisted Area/City timezone refused", "%s %s" % (st, r))
        st, r = raw("POST", "/api/settings", json.dumps({"timezone": "Europe/Rome"}).encode())
        check(st == 200 and isinstance(r, dict) and r.get("timezone") == "Europe/Rome", "listed timezone saved", str(st))

        print("[-] 5  factory reset")
        st, r = raw("POST", "/system", json.dumps({"action": "factory_reset", "confirm": "RESET"}).encode())
        check(st == 500, "missing script reported, not 'initiated'", "%s %s" % (st, r))
        import platform
        if int(platform.release().split(".", 1)[0]) >= 5:
            fr_path = os.path.join(hub.mock_dir, "data", "harmony", "bin", "factory_reset.sh")
            os.makedirs(os.path.dirname(fr_path), exist_ok=True)
            with open(fr_path, "w") as f:
                f.write("#!/bin/sh\n")
            os.chmod(fr_path, 0o755)
            st, r = raw("POST", "/system", json.dumps({"action": "factory_reset", "confirm": "RESET"}).encode())
            check(st == 409 and "6.18" in (r.get("error", "") if isinstance(r, dict) else ""),
                  "factory reset refused with 409 on Linux >= 5", "%s %s" % (st, r))


def test_no_stock_resources_delete():
    print("[-] 8  no stock resources delete")
    stock = {"resources/DeviceList.json": "x" * 3000}
    with HubHarness(port=PORT, host=HOST, extra_root_files=stock) as hub:
        res_dir = os.path.join(hub.mock_dir, "data", "resources")
        st, r = raw("GET", "/api/disk-space")
        check(st == 200 and not any(k.startswith(("stock_resources", "can_empty")) for k in r),
              "disk-space has no stock resources fields", str(r))
        st, r = raw("POST", "/system", json.dumps({"action": "clean_stock_resources", "confirm": "EMPTY"}).encode())
        # unknown actions get the generic answer: what counts is that nothing is removed
        check(os.path.isfile(os.path.join(res_dir, "DeviceList.json")),
              "the action is gone: files kept", "%s %s" % (st, r))


def main():
    test_map_saves()
    test_map_size_limit()
    test_icons()
    test_packed_icons()
    test_other_version_pack()
    test_query_params()
    test_no_stock_resources_delete()
    if failed:
        print("[-] %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] Route checks: all checks passed")


if __name__ == "__main__":
    main()
