#!/usr/bin/env python3
"""
Unit tests for Plugin System Fixes:
1. Saving devices as plugin device type (clean schema, config persistence, no controlPort, no port/repeats on commands).
2. Storage metrics and file sizes on GET /api/plugins.
3. Prevent deleting/uninstalling plugins currently setup as a device.
4. Dev version direct download from raw manifest URL.
5. Review of PR #243: a device belongs to a plugin only through "plugin" / "plugin:<id>" (an IR
   device whose type matches a plugin name stays IR), unsafe plugin ids refused, unknown keys not
   copied into config, the action route reply, installs refused while authentication is off.
"""

import base64
import hashlib
import http.server
import io
import json
import os
from pathlib import Path
import shutil
import socketserver
import sys
import tarfile
import threading
import time
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness
from test_bt_api_checks import PIPE, open_pipe_reader, read_pipe
from test_bt_pairing_pin_api import FakeBtstack

PORT = 8945
PORT_NOAUTH = 8946
failed = 0
# Authentication on: plugin installs need it. 127.0.0.1 is trusted as admin, so the requests
# below need no credentials.
USERS = {"auth_enabled": True, "users": [{"username": "admin", "password": "secret123", "role": "admin"}]}


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def plugin_archive(path, pid, version, min_version=None):
    """A plugin archive (manifest.json at the top, as build_plugins.sh packs it); its SHA-256"""
    import hashlib
    import io
    import tarfile
    manifest = {"id": pid, "name": pid, "version": version, "entrypoint": "run.sh", "files": ["manifest.json", "run.sh"]}
    if min_version is not None:
        manifest["min_harmony_version"] = min_version
    with tarfile.open(path, "w:gz") as tar:
        for name, data in (("manifest.json", json.dumps(manifest).encode()), ("run.sh", b"#!/bin/sh\nsleep 60\n")):
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mode = 0o755
            tar.addfile(info, io.BytesIO(data))
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def check_min_version_and_next(hub, repo_dir):
    """The top level of an entry is the release every Hub runs; "next" holds releases that need a
    newer Harmony-NG: the newest one this Hub meets stands in for the entry, the others are left
    out. A top level this Hub cannot run, without a next release it can, is incompatible; a
    minimum that is not a version string is refused"""
    base = "http://127.0.0.1:9994"
    v4_sha = plugin_archive(os.path.join(repo_dir, "nx-1.3.0.tar.gz"), "nx", "1.3.0", "99.0.0")
    v3_sha = plugin_archive(os.path.join(repo_dir, "nx-1.2.0.tar.gz"), "nx", "1.2.0")
    met_sha = plugin_archive(os.path.join(repo_dir, "met-1.4.0.tar.gz"), "met", "1.4.0", "0.0.1")
    bad_sha = plugin_archive(os.path.join(repo_dir, "bad-1.0.0.tar.gz"), "bad", "1.0.0", 4)
    v4 = {"version": "1.3.0", "min_harmony_version": "99.0.0", "download_url": f"{base}/nx-1.3.0.tar.gz", "sha256": v4_sha}
    met = {"version": "1.4.0", "min_harmony_version": "0.0.1", "download_url": f"{base}/met-1.4.0.tar.gz", "sha256": met_sha,
           "platform": "v4", "unpacked_bytes": 2222}
    repo = {"repo_name": "t", "plugins": [
        {"id": "nx", "name": "nx", "version": "1.2.0", "download_url": f"{base}/nx-1.2.0.tar.gz", "sha256": v3_sha,
         "unpacked_bytes": 1111, "next": v4},
        {"id": "met", "name": "met", "version": "1.2.0", "download_url": f"{base}/nx-1.2.0.tar.gz", "sha256": v3_sha,
         "unpacked_bytes": 1111, "next": [v4, met]},
        {"id": "only4", "name": "only4", "version": "1.3.0", "min_harmony_version": "99.0.0",
         "download_url": f"{base}/nx-1.3.0.tar.gz", "sha256": v4_sha},
        {"id": "bad", "name": "bad", "version": "1.0.0", "min_harmony_version": 4,
         "download_url": f"{base}/bad-1.0.0.tar.gz", "sha256": bad_sha},
        # three blocks this Hub meets, the newest in the middle: the newest one, not the first or last
        {"id": "newest", "name": "newest", "version": "1.2.0", "download_url": f"{base}/nx-1.2.0.tar.gz", "sha256": v3_sha,
         "next": [dict(met, version="1.3.0"), dict(met, version="1.5.0", platform=4), dict(met, version="1.4.0")]},
        # a top level this Hub runs that is newer than the block: the top level stays
        {"id": "older", "name": "older", "version": "1.6.0", "download_url": f"{base}/nx-1.2.0.tar.gz", "sha256": v3_sha,
         "next": [met]},
        # Linux only (hdmi-cec, harmony-ng-plugins#80): not listed on a Hub; with a block a Hub runs,
        # that block stands in and it is listed; another Hub platform is listed, not installable
        {"id": "linonly", "name": "linonly", "version": "1.0.0", "min_harmony_version": "4.0.0", "platform": "linux-arm64",
         "download_url": f"{base}/nx-1.2.0.tar.gz", "sha256": v3_sha,
         "next": [dict(met, platform="linux-armhf")]},
        {"id": "linhub", "name": "linhub", "version": "1.0.0", "platform": "linux-arm64",
         "download_url": f"{base}/nx-1.2.0.tar.gz", "sha256": v3_sha, "next": [met]},
        {"id": "t64only", "name": "t64only", "version": "1.0.0", "platform": "v4-time64",
         "download_url": f"{base}/nx-1.2.0.tar.gz", "sha256": v3_sha},
        # a top level this Hub cannot run: a block it meets stands in, even an older one
        {"id": "fallback", "name": "fallback", "version": "1.3.0", "min_harmony_version": "99.0.0",
         "download_url": f"{base}/nx-1.3.0.tar.gz", "sha256": v4_sha, "unpacked_bytes": 1111,
         "next": {k: v for k, v in dict(met, version="1.2.5").items() if k != "unpacked_bytes"}},
    ]}
    with open(os.path.join(repo_dir, "repository.json"), "w") as f:
        json.dump(repo, f)
    handler = lambda *args, **kwargs: http.server.SimpleHTTPRequestHandler(*args, directory=repo_dir, **kwargs)
    socketserver.TCPServer.allow_reuse_address = True
    httpd = socketserver.TCPServer(("127.0.0.1", 9994), handler)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    time.sleep(0.2)
    try:
        st, res = hub.http_post("/api/plugins/repositories", {"action": "add", "url": f"{base}/repository.json"})
        check(st == 200, "test repository added", str((st, res)))
        st, res = hub.http_get("/api/plugins/marketplace?refresh=1")
        cat = {e.get("id"): e for e in res.get("marketplace", [])}
        nx = cat.get("nx", {})
        check(nx.get("version") == "1.2.0" and nx.get("compatible") is True and nx.get("sha256") == v3_sha
              and nx.get("unpacked_bytes") == 1111 and "next" not in nx,
              "a next release this Hub cannot run: the top level stays, with its unpacked size", str(nx))
        m = cat.get("met", {})
        check(m.get("version") == "1.4.0" and m.get("sha256") == met_sha and m.get("compatible") is True
              and m.get("min_harmony_version") == "0.0.1" and m.get("platform") == "v4"
              and m.get("unpacked_bytes") == 2222 and "next" not in m,
              "the newest next release this Hub meets stands in, with its own platform and unpacked size", str(m))
        check(cat.get("only4", {}).get("compatible") is False, "only a release this Hub cannot run: incompatible",
              str(cat.get("only4")))
        check(cat.get("bad", {}).get("compatible") is False, "a minimum that is not a version: incompatible", str(cat.get("bad")))
        nw = cat.get("newest", {})
        check(nw.get("version") == "1.5.0" and nw.get("unpacked_bytes") == 2222 and "platform" not in nw,
              "of several next releases the newest one stands in; only its size is copied as a number", str(nw))
        o = cat.get("older", {})
        check(o.get("version") == "1.6.0" and o.get("compatible") is True and "min_harmony_version" not in o,
              "a next release older than a top level this Hub runs is left out", str(o))
        check("linonly" not in cat, "a Linux-only entry is not listed on a Hub", str(cat.get("linonly")))
        lh = cat.get("linhub", {})
        check(lh.get("version") == "1.4.0" and lh.get("platform") == "v4" and lh.get("compatible") is True,
              "a Linux top level with a block this Hub runs: listed with that block", str(lh))
        t64 = cat.get("t64only", {})
        check(t64.get("compatible") is False and "v4-time64" in t64.get("incompatible_reason", ""),
              "another Hub platform: listed, not installable", str(t64))
        fb = cat.get("fallback", {})
        check(fb.get("version") == "1.2.5" and fb.get("compatible") is True and fb.get("sha256") == met_sha
              and "unpacked_bytes" not in fb,
              "a top level this Hub cannot run: an older next release stands in, without the top level's size",
              str(fb))
        st, res = hub.http_post("/api/plugins/install", {"url": f"{base}/nx-1.3.0.tar.gz", "sha256": v4_sha})
        check(st != 200 and "99.0.0" in str(res.get("error", "")), "the release needing 99.0.0 is refused", str((st, res)))
        st, res = hub.http_post("/api/plugins/install", {"url": f"{base}/bad-1.0.0.tar.gz", "sha256": bad_sha})
        check(st != 200 and "invalid min_harmony_version" in str(res.get("error", "")), "invalid minimum refused", str((st, res)))
        st, res = hub.http_post("/api/plugins/install", {"url": f"{base}/met-1.4.0.tar.gz"})
        check(st == 200 and res.get("ok") is True, "the next release installs (catalog SHA-256)", str((st, res)))
        with open(os.path.join(hub.data_dir, "plugins", "met", "manifest.json")) as f:
            check(json.load(f).get("version") == "1.4.0", "next release installed")
        hub.http_post("/api/plugins/uninstall", {"id": "met"})
    finally:
        httpd.shutdown()
        httpd.server_close()


def main():
    print("[-] Running Plugin Device Save & Architecture Tests...")

    # Authentication off (the default): installs, pulls and repository changes are refused
    with HubHarness(port=PORT_NOAUTH) as hub:
        for path, body in (("/api/plugins/install", {"url": "http://127.0.0.1:9/p.tar.gz", "sha256": "0" * 64}),
                           ("/api/plugins/pull", {"id": "x"}),
                           ("/api/plugins/repositories", {"action": "add", "url": "https://example.com/r.json"})):
            st, res = hub.http_post(path, body)
            check(st == 403 and "authentication" in str(res.get("error", "")).lower(), "%s refused while auth is off" % path, str((st, res)))
        st, _ = hub.http_get("/api/plugins")
        check(st == 200, "GET /api/plugins still answers while auth is off")

    with HubHarness(port=PORT, extra_config_files={"users.json": USERS, "repositories.json": []}) as hub:
        # Data-only remote input plugin (ps3-bd-remote) and output plugin (ps3)
        remote = "ps3-bd-remote"
        st, data = hub.http_get("/api/plugins")
        check(st == 200 and not any(p["id"] == remote for p in data.get("plugins", [])),
              "no built-in PS3 remote plugin", str(data))
        manifest = Path(__file__).resolve().parent / "fixtures" / remote / "manifest.json"
        packed = io.BytesIO()
        with tarfile.open(fileobj=packed, mode="w:gz", format=tarfile.USTAR_FORMAT) as tar:
            tar.add(manifest, arcname="manifest.json")
        archive = packed.getvalue()
        install = {"archive_base64": base64.b64encode(archive).decode("ascii"),
                   "sha256": hashlib.sha256(archive).hexdigest()}
        with FakeBtstack():
            st, res = hub.http_post("/api/bt-classic-input", {"action": "pair"})
            check(st == 409 and "plugin" in str(res), "pair explains missing plugin", str(res))
            st, res = hub.http_post("/api/plugins/install", install)
            check(st == 200, "verified data-only remote archive installs", str(res))
            st, data = hub.http_get("/api/plugins")
            profile = next((p for p in data.get("plugins", []) if p["id"] == remote), {})
            check(profile.get("kind") == "remote" and profile.get("running") and "pid" not in profile
                  and "device_definition" not in profile,
                  "Classic HID remote input is active without a process", str(profile))
            st, res = hub.http_post("/api/bt-classic-input", {"action": "pair"})
            check(st == 200 and res.get("message") == "Looking for a remote in pairing mode for about 10 s",
                  "Classic HID pair route works with the installed plugin, and names no brand's keys", str(res))
            st, res = hub.http_post("/api/plugins/action", {"id": remote, "action": "disable"})
            check(st == 200 and not res.get("running"), "remote plugin disabled", str(res))
            st, res = hub.http_post("/api/bt-classic-input", {"action": "pair"})
            check(st == 409 and "plugin" in str(res), "pair needs the plugin turned on", str(res))
            st, res = hub.http_post("/api/bt-classic-input", {"action": "forget"})
            check(st == 200, "forget is available while disabled", str(res))
            st, res = hub.http_post("/api/plugins/uninstall", {"id": remote})
            check(st == 200, "remote plugin uninstalled", str(res))

            # Data-only output plugin (ps3): create a device, send by keyCode over BT pipe
            ps3_manifest = {
                "id": "ps3",
                "name": "PlayStation 3 (BD remote)",
                "version": "1.0.0",
                "kind": "device",
                "platform": "any",
                "output_definition": {"transport": "bluetooth-bd-v1", "pairing_profile": "ps3"},
                "device_definition": {
                    "device_type": "ps3",
                    "display_name": "PlayStation 3",
                    "default_commands": [
                        {"name": "DirectionUp", "keyCode": "PS3:54"},
                        {"name": "PS", "keyCode": "PS3:43"},
                    ],
                },
            }
            ps3_raw = json.dumps(ps3_manifest).encode("utf-8")
            ps3_buf = io.BytesIO()
            with tarfile.open(fileobj=ps3_buf, mode="w:gz", format=tarfile.USTAR_FORMAT) as tar:
                info = tarfile.TarInfo("manifest.json")
                info.size = len(ps3_raw)
                tar.addfile(info, io.BytesIO(ps3_raw))
            ps3_arc = ps3_buf.getvalue()
            st, res = hub.http_post("/api/plugins/install", {
                "archive_base64": base64.b64encode(ps3_arc).decode("ascii"),
                "sha256": hashlib.sha256(ps3_arc).hexdigest(),
            })
            check(st == 200, "verified data-only output plugin installs", str(res))
            st, data = hub.http_get("/api/plugins")
            out_plug = next((p for p in data.get("plugins", []) if p["id"] == "ps3"), {})
            check(out_plug.get("kind") == "device" and out_plug.get("running") and "pid" not in out_plug,
                  "ps3 output plugin is running without a process", str(out_plug))
            st, res = hub.http_post("/ir/new-device", {
                "name": "PS3",
                "type": "plugin:ps3",
                "plugin": "ps3",
                "bdaddr": "00:11:22:33:44:03",
            })
            check(st == 200, "create device from ps3 output plugin", str((st, res)))
            st, devs = hub.http_get("/api/devices")
            ps3_dev = next((d for d in devs.get("devices", []) if d.get("plugin") == "ps3"), None)
            check(ps3_dev is not None and len(ps3_dev.get("commands", [])) == 2,
                  "ps3 output plugin device has default commands", str(ps3_dev))
            if ps3_dev:
                def send_ps3(code):
                    mock_pipe = os.path.join(hub.mock_dir, "bthid_input")
                    pipe_fd = open_pipe_reader(PIPE)
                    mock_fd = open_pipe_reader(mock_pipe)
                    try:
                        st_s, res_s = hub.http_post("/api/ir-send", {"deviceId": ps3_dev["id"], "keyCode": code})
                        pdata = (read_pipe(pipe_fd, 0.4) if pipe_fd is not None else "") + \
                                (read_pipe(mock_fd, 0.1) if mock_fd is not None else "")
                        return st_s, res_s, pdata
                    finally:
                        if pipe_fd is not None:
                            os.close(pipe_fd)
                            os.unlink(PIPE)
                        if mock_fd is not None:
                            os.close(mock_fd)
                            os.unlink(mock_pipe)

                st, res, pipe_data = send_ps3("PS3:54")
                check(st == 200 and res.get("command") == "DirectionUp" and "PS3 54" in pipe_data,
                      "output plugin keyCode PS3:54 resolves DirectionUp and sends over BT pipe",
                      str((st, res, pipe_data)))
                st, res = hub.http_post("/api/ir-send", {"deviceId": ps3_dev["id"], "keyCode": "PS3:FE"})
                check(st == 404, "unknown keyCode returns 404", str((st, res)))
                # Stopped or disabled output plugin must refuse sends
                st, res = hub.http_post("/api/plugins/action", {"id": "ps3", "action": "stop"})
                check(st == 200 and not res.get("running"), "ps3 output plugin stopped", str(res))
                st, res, _ = send_ps3("PS3:54")
                check(st != 200, "stopped output plugin refuses PS3:54 send", str((st, res)))
                st, res = hub.http_post("/api/plugins/action", {"id": "ps3", "action": "start"})
                check(st == 200 and res.get("running"), "ps3 output plugin restarted", str(res))
                st, res, pipe_data = send_ps3("PS3:54")
                check(st == 200 and "PS3 54" in pipe_data, "restarted output plugin sends again", str((st, res, pipe_data)))
                st, res = hub.http_post("/api/plugins/action", {"id": "ps3", "action": "disable"})
                check(st == 200 and not res.get("running"), "ps3 output plugin disabled", str(res))
                st, res, _ = send_ps3("PS3:54")
                check(st != 200, "disabled output plugin refuses PS3:54 send", str((st, res)))
                st, res = hub.http_post("/api/plugins/action", {"id": "ps3", "action": "enable"})
                check(st == 200 and res.get("running"), "ps3 output plugin re-enabled", str(res))
                st, res = hub.http_post("/api/device-save", {"id": ps3_dev["id"], "name": "PS3", "type": "Combined",
                                                             "transports": ["plugin"], "plugin": "ps3",
                                                             "commands": [{"name": "DirectionUp", "transport": "plugin",
                                                                           "plugin": "ps3", "keyCode": "PS3:54"}]})
                check(st == 200, "ps3 device saved as Combined", str((st, res)))
                st, res, pipe_data = send_ps3("PS3:54")
                check(st == 200 and "PS3 54" in pipe_data, "a Combined device's PS3: command reaches the pipe",
                      str((st, res, pipe_data)))
                st, res = hub.http_post("/api/plugins/action", {"id": "ps3", "action": "disable"})
                check(st == 200 and not res.get("running"), "ps3 output plugin disabled again", str(res))
                st, res, pipe_data = send_ps3("PS3:54")
                check(st != 200 and "PS3" not in pipe_data,
                      "a disabled output plugin refuses a Combined device's command, and nothing reaches the pipe",
                      str((st, res, pipe_data)))
                hub.http_post("/api/device-delete", {"id": ps3_dev["id"]})
            hub.http_post("/api/plugins/uninstall", {"id": "ps3"})

        # Create mock installed plugin 'philips-hue'
        plug_dir = os.path.join(hub.data_dir, "plugins", "philips-hue")
        os.makedirs(plug_dir, exist_ok=True)
        manifest_data = {
            "id": "philips-hue",
            "name": "Philips Hue Bridge",
            "version": "1.0.0",
            "entrypoint": "bin/drv",
            "device_definition": {
                "device_type": "hue_light",
                "display_name": "Hue Bridge",
                "config_fields": [
                    {"key": "bridge_ip", "label": "Bridge IP", "type": "string"},
                    {"key": "api_key", "label": "API Key", "type": "string"}
                ],
                "default_commands": [
                    {"name": "PowerToggle", "keyCode": "PLUGIN:philips-hue:PowerToggle"},
                    {"name": "BrightUp", "keyCode": "PLUGIN:philips-hue:BrightUp"}
                ]
            }
        }
        with open(os.path.join(plug_dir, "manifest.json"), "w") as mf:
            json.dump(manifest_data, mf)
        os.makedirs(os.path.join(plug_dir, "bin"), exist_ok=True)
        with open(os.path.join(plug_dir, "bin", "drv"), "w") as rf:
            rf.write("#!/bin/sh\nexit 0\n")
        os.chmod(os.path.join(plug_dir, "bin", "drv"), 0o755)

        # -------------------------------------------------------------
        # Test 1: GET /api/plugins returns storage and plugin file size
        # -------------------------------------------------------------
        st, res = hub.http_get("/api/plugins")
        check(st == 200, "GET /api/plugins succeeds")
        plugs = res.get("plugins", [])
        hue_plug = next((p for p in plugs if p.get("id") == "philips-hue"), None)
        check(hue_plug is not None, "philips-hue found in installed plugins")
        check("size_bytes" in hue_plug and hue_plug["size_bytes"] > 0, "size_bytes telemetry present and > 0")
        check("size_formatted" in hue_plug and len(hue_plug["size_formatted"]) > 0, "size_formatted string present")

        storage = res.get("storage", {})
        check("total_bytes" in storage and storage["total_bytes"] > 0, "storage total_bytes > 0")
        check("free_bytes" in storage and storage["free_bytes"] > 0, "storage free_bytes > 0")
        check("free_formatted" in storage, "storage free_formatted present")

        # -------------------------------------------------------------
        # Test 2: Save new device as plugin device type via POST /ir/new-device
        # -------------------------------------------------------------
        new_dev_payload = {
            "name": "Living Room Hue",
            "type": "plugin:philips-hue",
            "plugin": "philips-hue",
            "manufacturer": "Philips",
            "model": "Hue Light",
            "config": json.dumps({"bridge_ip": "192.168.1.100", "api_key": "test_token_123"}),
            "commands": json.dumps([
                {"name": "PowerToggle", "keyCode": "PLUGIN:philips-hue:PowerToggle", "raw": "PLUGIN:philips-hue:PowerToggle"},
                {"name": "BrightUp", "keyCode": "PLUGIN:philips-hue:BrightUp", "raw": "PLUGIN:philips-hue:BrightUp"}
            ])
        }
        st, res = hub.http_post("/ir/new-device", new_dev_payload)
        check(st == 200 and isinstance(res, dict) and res.get("ok") is True, "POST /ir/new-device saves plugin device")
        dev_id = str(res.get("deviceId") or res.get("id"))
        check(len(dev_id) > 0, f"Assigned deviceId {dev_id}")

        # Verify devices.json
        st, dev_res = hub.http_get("/api/devices")
        check(st == 200, "GET /api/devices succeeds")
        devices = dev_res.get("devices", [])
        saved_dev = next((d for d in devices if str(d.get("id")) == dev_id), None)
        check(saved_dev is not None, "Saved plugin device appears in inventory")
        check(saved_dev.get("type") == "plugin:philips-hue", "Device type preserved as plugin:philips-hue")
        check(saved_dev.get("plugin") == "philips-hue", "Device plugin id preserved as philips-hue")
        check("controlPort" not in saved_dev, "controlPort correctly excluded from plugin device")

        # Config verified
        cfg = saved_dev.get("config", {})
        check(cfg.get("bridge_ip") == "192.168.1.100", "Plugin config bridge_ip correctly parsed")
        check(cfg.get("api_key") == "test_token_123", "Plugin config api_key correctly parsed")

        # Commands verified (no port, no repeats)
        cmds = saved_dev.get("commands", [])
        check(len(cmds) == 2, f"Plugin commands preserved (count: {len(cmds)})")
        for cmd in cmds:
            check("port" not in cmd, f"Command '{cmd.get('name')}' has no IR port attribute")
            check("repeats" not in cmd, f"Command '{cmd.get('name')}' has no IR repeats attribute")
            check(cmd.get("keyCode", "").startswith("PLUGIN:philips-hue:"), f"Command '{cmd.get('name')}' has valid keyCode")

        # -------------------------------------------------------------
        # Test 2b: Update plugin device settings via POST /ir/device
        # -------------------------------------------------------------
        update_dev_payload = {
            "id": dev_id,
            "deviceId": dev_id,
            "name": "Updated Hue Bridge",
            "type": "plugin:philips-hue",
            "plugin": "philips-hue",
            "config": json.dumps({"bridge_ip": "192.168.1.222", "api_key": "new_secret_key"}),
        }
        st, res = hub.http_post("/ir/device", update_dev_payload)
        check(st == 200 and res.get("ok") is True, "POST /ir/device updates plugin device settings")

        st, dev_res2 = hub.http_get("/api/devices")
        check(st == 200, "GET /api/devices succeeds after update")
        updated_dev = next((d for d in dev_res2.get("devices", []) if str(d.get("id")) == dev_id), None)
        check(updated_dev is not None, "Updated device found in inventory")
        check(updated_dev.get("name") == "Updated Hue Bridge", "Device name updated")
        check(updated_dev.get("type") == "plugin:philips-hue", "Device type preserved as plugin:philips-hue")
        check(updated_dev.get("plugin") == "philips-hue", "Device plugin preserved as philips-hue")
        updated_cfg = updated_dev.get("config", {})
        check(updated_cfg.get("bridge_ip") == "192.168.1.222", f"Config bridge_ip updated: {updated_cfg}")
        check(updated_cfg.get("api_key") == "new_secret_key", f"Config api_key updated: {updated_cfg}")
        # Flat top-level keys: only those the plugin's config_fields declare reach config
        st, res = hub.http_post("/ir/device", {"deviceId": dev_id, "plugin": "philips-hue", "bridge_ip": "10.0.0.9",
                                               "room": "living", "name": "Updated Hue Bridge"})
        check(st == 200, "Flat plugin field saved")
        st, dev_res3 = hub.http_get("/api/devices")
        cfg3 = next((d for d in dev_res3.get("devices", []) if str(d.get("id")) == dev_id), {}).get("config", {})
        check(cfg3.get("bridge_ip") == "10.0.0.9", "Declared flat key bridge_ip copied into config", str(cfg3))
        check("room" not in cfg3, "Undeclared flat key room not copied into config", str(cfg3))

        # The action route answers with the id and action it was given (they pointed into freed JSON)
        st, act = hub.http_post("/api/plugins/action", {"id": "philips-hue", "action": "stop"})
        check(st == 200 and act.get("id") == "philips-hue" and act.get("action") == "stop", "Action reply carries id and action", str(act))

        st, del_res = hub.http_post("/api/plugins/uninstall", {"id": "philips-hue"})
        check(st == 400, "Uninstalling plugin in use by device rejected with HTTP 400")
        check("currently in use" in del_res.get("error", "").lower() or "in use" in del_res.get("message", "").lower(),
              "Error message indicates plugin is in use", f"Got: {del_res}")
        check(os.path.exists(plug_dir), "Plugin files remain intact after rejected uninstall")

        # -------------------------------------------------------------
        # Test 3: Save Roku device with type "Roku"
        # -------------------------------------------------------------
        roku_plug_dir = os.path.join(hub.data_dir, "plugins", "roku-ecp")
        os.makedirs(roku_plug_dir, exist_ok=True)
        roku_manifest = {
            "id": "roku-ecp",
            "name": "Roku ECP Controller",
            "version": "1.0.0",
            "entrypoint": "bin/drv",
            "device_definition": {
                "device_type": "roku",
                "display_name": "Roku Player / TV",
                "config_fields": [
                    {"key": "ip_address", "label": "IP Address", "type": "string"},
                    {"key": "port", "label": "Port", "type": "number", "default": 8060}
                ],
                "default_commands": [
                    {"name": "Home", "keyCode": "PLUGIN:roku-ecp:Home"},
                    {"name": "Back", "keyCode": "PLUGIN:roku-ecp:Back"},
                    {"name": "Select", "keyCode": "PLUGIN:roku-ecp:Select"},
                    {"name": "DirectionUp", "keyCode": "PLUGIN:roku-ecp:Up"},
                    {"name": "DirectionDown", "keyCode": "PLUGIN:roku-ecp:Down"},
                    {"name": "DirectionLeft", "keyCode": "PLUGIN:roku-ecp:Left"},
                    {"name": "DirectionRight", "keyCode": "PLUGIN:roku-ecp:Right"},
                    {"name": "Play", "keyCode": "PLUGIN:roku-ecp:Play"},
                    {"name": "Rev", "keyCode": "PLUGIN:roku-ecp:Rev"},
                    {"name": "Fwd", "keyCode": "PLUGIN:roku-ecp:Fwd"},
                    {"name": "PowerOff", "keyCode": "PLUGIN:roku-ecp:PowerOff"}
                ]
            }
        }
        with open(os.path.join(roku_plug_dir, "manifest.json"), "w") as rf:
            json.dump(roku_manifest, rf)
        os.makedirs(os.path.join(roku_plug_dir, "bin"), exist_ok=True)
        with open(os.path.join(roku_plug_dir, "bin", "drv"), "w") as rf:
            rf.write("#!/bin/sh\nexit 0\n")
        os.chmod(os.path.join(roku_plug_dir, "bin", "drv"), 0o755)

        # A device whose free-text type matches a plugin's name is not that plugin's device
        tv_plug_dir = os.path.join(hub.data_dir, "plugins", "thirdparty")
        os.makedirs(os.path.join(tv_plug_dir, "bin"), exist_ok=True)
        with open(os.path.join(tv_plug_dir, "manifest.json"), "w") as f:
            json.dump({"id": "thirdparty", "version": "1", "entrypoint": "bin/drv",
                       "device_definition": {"device_type": "television", "display_name": "television"}}, f)
        st, res = hub.http_post("/api/ir-send", {"deviceId": "1", "command": "PowerOn"}, timeout=5)
        check("plugin" not in json.dumps(res).lower(), "IR device of type Television still sends IR", str(res))
        st, res = hub.http_post("/api/device-save", {"deviceId": "1", "name": "Living Room TV", "type": "Television",
                                                     "defaultInterDeviceDelay": 500, "room": "living"})
        check(st == 200, "Unchanged IR device saved")
        st, devs = hub.http_get("/api/devices")
        tv = next((d for d in devs.get("devices", []) if str(d.get("id")) == "1"), {})
        check("plugin" not in tv and tv.get("controlPort") == 7, "IR device keeps no plugin and its controlPort", str(tv))
        check("config" not in tv, "Unknown keys of a non-plugin device not copied into config", str(tv.get("config")))

        # A plugin id goes into a socket path: an unsafe one is refused
        st, res = hub.http_post("/api/device-save", {"deviceId": "1", "plugin": "../../tmp/evil"})
        check(st == 400, "Unsafe plugin id refused", str((st, res)))
        st, res = hub.http_post("/api/device-save", {"deviceId": "1", "type": "plugin:../x"})
        check(st == 400, "Unsafe plugin:<id> type refused", str((st, res)))

        # Plugin routes: unknown uninstall is 404, a URL install without a SHA-256 is refused
        st, res = hub.http_post("/api/plugins/uninstall", {"id": "not-installed"})
        check(st == 404, "Uninstall of a plugin that is not installed answers 404", str((st, res)))
        st, res = hub.http_post("/api/plugins/install", {"url": "http://127.0.0.1:9/p.tar.gz"})
        check(st == 400 and "SHA-256" in res.get("error", ""), "URL install without sha256 refused", str((st, res)))
        st, res = hub.http_post("/api/plugins/install", {"url": "http://127.0.0.1:9/m/manifest.json"})
        check(st == 400 and "SHA-256" in res.get("error", ""), "A manifest URL is no dev install unless dev is set", str((st, res)))
        st, res = hub.http_post("/api/plugins/install", {"archive_base64": "AAAA"})
        check(st == 400 and "sha256" in res.get("error", ""), "Upload without sha256 or dev refused", str((st, res)))

        roku_payload = {
            "name": "My Roku TV",
            "type": "Roku",
            "plugin": "roku-ecp",
            "manufacturer": "Roku",
            "model": "Streaming Stick",
            "config": json.dumps({"ip_address": "192.168.1.88", "port": 8060})
        }
        st, res = hub.http_post("/ir/new-device", roku_payload)
        check(st == 200 and res.get("ok") is True, "POST /ir/new-device saves Roku device with type Roku")
        roku_dev_id = str(res.get("deviceId") or res.get("id"))
        check(len(roku_dev_id) > 0, f"Assigned deviceId {roku_dev_id} for Roku")

        st, dev_res_r = hub.http_get("/api/devices")
        roku_saved = next((d for d in dev_res_r.get("devices", []) if str(d.get("id")) == roku_dev_id), None)
        check(roku_saved is not None, "Roku device found in inventory")
        check(roku_saved.get("type") in ("Roku", "plugin:roku-ecp"), f"Roku device type valid: {roku_saved.get('type')}")
        check(roku_saved.get("plugin") == "roku-ecp", f"Roku device plugin is roku-ecp: {roku_saved.get('plugin')}")
        check("controlPort" not in roku_saved, "controlPort not present on Roku device")
        r_cfg = roku_saved.get("config", {})
        check(r_cfg.get("ip_address") == "192.168.1.88", f"Roku IP address preserved: {r_cfg}")
        check(r_cfg.get("port") == 8060 or r_cfg.get("port") == "8060", f"Roku port preserved: {r_cfg}")
        r_cmds = roku_saved.get("commands", [])
        check(len(r_cmds) >= 10, f"Roku default commands auto-populated: {len(r_cmds)}")
        home_cmd = next((c for c in r_cmds if c.get("name") == "Home"), None)
        check(home_cmd is not None and "PLUGIN:roku-ecp:Home" in home_cmd.get("keyCode", ""), "Home command has valid plugin keyCode")
        st, del_roku_plug = hub.http_post("/api/plugins/uninstall", {"id": "roku-ecp"})
        check(st == 400, "Uninstalling roku-ecp rejected while Roku device exists")
        hub.http_post("/ir/delete-device", {"id": roku_dev_id, "deviceId": roku_dev_id})

        # A plugin device whose type or manufacturer says "Bluetooth" keeps its plugin (the
        # Bluetooth guess was made first and dropped it)
        st, res = hub.http_post("/ir/new-device", {"name": "BT Amp", "type": "Bluetooth Speaker", "plugin": "roku-ecp",
                                                   "manufacturer": "Bluetooth Amp Plugin", "config": {"ip_address": "10.0.0.5"}})
        bt_id = str(res.get("deviceId") or res.get("id"))
        st, devs = hub.http_get("/api/devices")
        bt_dev = next((d for d in devs.get("devices", []) if str(d.get("id")) == bt_id), {})
        check(bt_dev.get("plugin") == "roku-ecp" and "bdaddr" not in bt_dev, "Bluetooth-named plugin device keeps its plugin", str(bt_dev))
        # a save without "plugin" (a rename) keeps the plugin ...
        st, res = hub.http_post("/api/device-save", {"deviceId": bt_id, "name": "BT Amp 2"})
        st, devs = hub.http_get("/api/devices")
        bt_dev = next((d for d in devs.get("devices", []) if str(d.get("id")) == bt_id), {})
        check(bt_dev.get("plugin") == "roku-ecp", "A rename keeps the plugin", str(bt_dev))
        # ... and the form the legacy web UI sends, with an empty plugin=, makes it IR again
        form = urllib.parse.urlencode({"deviceId": bt_id, "name": "BT Amp", "type": "IR", "plugin": ""}).encode()
        st, res = hub.http_post("/ir/device", None, headers={"Content-Type": "application/x-www-form-urlencoded"}, raw=form)
        check(st == 200, "Plugin device saved back as IR", str((st, res)))
        st, devs = hub.http_get("/api/devices")
        bt_dev = next((d for d in devs.get("devices", []) if str(d.get("id")) == bt_id), {})
        check("plugin" not in bt_dev and not str(bt_dev.get("type", "")).startswith("plugin:"), "plugin \"\" clears the plugin", str(bt_dev))
        hub.http_post("/ir/delete-device", {"id": bt_id, "deviceId": bt_id})

        # stop of a plugin that is not installed: 404, no marker for any id a client names
        st, res = hub.http_post("/api/plugins/action", {"id": "never-installed", "action": "stop"})
        check(st == 404, "Stop of an unknown plugin answers 404", str((st, res)))

        # -------------------------------------------------------------
        # Test 4: Delete device, then uninstall plugin successfully
        # -------------------------------------------------------------
        st, del_dev_res = hub.http_post("/ir/delete-device", {"id": dev_id, "deviceId": dev_id})
        check(st == 200, "Deleting device succeeds")

        st, del_plug_res = hub.http_post("/api/plugins/uninstall", {"id": "philips-hue"})
        check(st == 200 and del_plug_res.get("ok") is True, "Uninstall succeeds once device is removed")
        check(not os.path.exists(plug_dir), "Plugin files removed after successful uninstall")

        # -------------------------------------------------------------
        # Test 5: Dev download from raw manifest URL
        # -------------------------------------------------------------
        mock_repo_dir = os.path.join(hub.mock_dir, "mock_raw_repo")
        os.makedirs(os.path.join(mock_repo_dir, "sub"), exist_ok=True)
        dev_manifest = {
            "id": "dev-tado",
            "name": "Dev Tado Smart AC",
            "version": "2.1.0",
            "files": ["manifest.json", "driver.sh", "sub/worker.sh"],
            "entrypoint": "driver.sh"
        }
        with open(os.path.join(mock_repo_dir, "manifest.json"), "w") as f:
            json.dump(dev_manifest, f)
        with open(os.path.join(mock_repo_dir, "driver.sh"), "w") as f:
            f.write("#!/bin/sh\necho tado\n")
        with open(os.path.join(mock_repo_dir, "sub", "worker.sh"), "w") as f:
            f.write("#!/bin/sh\necho worker\n")

        # Serve mock_repo_dir via local HTTP server
        handler = lambda *args, **kwargs: http.server.SimpleHTTPRequestHandler(*args, directory=mock_repo_dir, **kwargs)
        socketserver.TCPServer.allow_reuse_address = True
        httpd = socketserver.TCPServer(("127.0.0.1", 9993), handler)
        http_thread = threading.Thread(target=httpd.serve_forever, daemon=True)
        http_thread.start()
        time.sleep(0.2)

        try:
            dev_url = "http://127.0.0.1:9993/manifest.json"
            st, inst_res = hub.http_post("/api/plugins/install", {"url": dev_url, "dev": True})
            check(st == 200 and inst_res.get("ok") is True, "Dev direct file download succeeds")

            tado_dir = os.path.join(hub.data_dir, "plugins", "dev-tado")
            check(os.path.exists(os.path.join(tado_dir, "manifest.json")), "Dev manifest downloaded")
            check(os.path.exists(os.path.join(tado_dir, "driver.sh")), "Dev driver.sh downloaded")
            check(os.path.exists(os.path.join(tado_dir, "sub", "worker.sh")), "Dev sub/worker.sh downloaded")
            check(os.access(os.path.join(tado_dir, "driver.sh"), os.X_OK), "driver.sh is executable")
            check(os.access(os.path.join(tado_dir, "sub", "worker.sh"), os.X_OK), "sub/worker.sh is executable")
        finally:
            httpd.shutdown()
            httpd.server_close()

        check_min_version_and_next(hub, mock_repo_dir)

    if failed:
        print(f"\n[!] {failed} checks FAILED.")
        sys.exit(1)
    else:
        print("\n[+] All Plugin Device Save & Architecture Tests PASSED!")
        sys.exit(0)


if __name__ == "__main__":
    main()
