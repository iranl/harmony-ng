#!/usr/bin/env python3
"""The update API on development channels (docs/DEV_BUILDS.md), on the test daemon (ports 9150-9155).

- with authentication off every LAN client is an admin: the development channels, the build list,
  and check and apply on a development channel are refused (403), as the plugin routes are; stable
  and beta still work; update-status says why;
- a development channel found at daemon start with authentication off, or set when authentication
  is turned off, goes back to stable (channel file, marker and the last check removed);
- with authentication on (an admin account): POST /api/update-channel takes nightly, pr with a
  number, branch with a folder name, or the value "pr:317"; anything else is 400; a change writes
  the channel file and the one-shot marker and drops the last check (latest version, flag,
  update_state.conf); 409 while an update runs; a user account gets 403 (route and action);
- without a development key in the firmware: 400;
- update-status: channel, channel_value, channel_pr, channel_branch, the build object, the page
  of the channel's builds, and the offer rule (a development build of the channel is offered when
  newer; an older one only while the marker names the channel);
- a client's remote_version is ignored on a development channel;
- GET /api/update-dev-builds keeps only checked fields of the (unsigned) list: entries of another
  platform, another kind or a version without a fourth field go, a title keeps its text without
  control characters, a bad commit id is null;
- the update_channel action of the command channel answers as the route;
- over MQTT the Hub's accounts do not count (the broker is trusted): a development channel is
  refused (403) unless the Hub logs in to the broker with a user name and password; stable and
  beta always work.
"""

import base64
import json
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, WsClient, build_mock_lib  # noqa: E402
from mock_mqtt import MockBroker, MockClient  # noqa: E402

PORT_OFF, PORT_ON, PORT_NOKEY, PORT_WS, PORT_MQTT_OPEN, PORT_MQTT_LOGIN = 9150, 9151, 9152, 9153, 9154, 9155
SHA = "0123456789abcdef0123456789abcdef01234567"
failures = []


def check(cond, name, detail=""):
    print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)))
    if not cond:
        failures.append(name)


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return None


def write(path, text):
    with open(path, "w") as f:
        f.write(text)


ADMIN = {"Authorization": "Basic " + base64.b64encode(b"admin:secret123").decode()}
GUEST = {"Authorization": "Basic " + base64.b64encode(b"guest:guestpass").decode()}
USERS = {"auth_enabled": True, "users": [{"username": "admin", "password": "secret123", "role": "admin"},
                                         {"username": "guest", "password": "guestpass", "role": "user"}]}


def main():
    build_mock_lib()
    d = tempfile.mkdtemp(prefix="hub_devapi_")
    channel = os.path.join(d, "update_channel")
    switch = os.path.join(d, "update_channel_switch")
    conf = os.path.join(d, "update_state.conf")
    index = os.path.join(d, "index.json")
    state = os.path.join(d, "hub_update.state")
    flag = os.path.join(d, "hub_updating.flag")
    uptime = os.path.join(d, "uptime")
    write(uptime, "1000.00 0.0\n")
    rtmp = os.path.join(d, "rtmp")  # hub_rf's /tmp: the retained remote image
    os.mkdir(rtmp)
    remote_files = [os.path.join(rtmp, n) for n in ("remote_ui.ota.gz", "remote_manifest.json",
                                                    "remote_manifest.json.sig", "remote_ui.ota.channel",
                                                    "remote_ui-shared.ota.gz", "remote_ui-shared.ota.channel")]

    def stage_remote():
        for p in remote_files:
            write(p, "x")

    def remote_left():
        return [os.path.basename(p) for p in remote_files if os.path.exists(p)]
    env = {"HARMONY_TEST_UPDATE_CHANNEL": channel, "HARMONY_TEST_UPDATE_CHANNEL_SWITCH": switch,
           "HARMONY_TEST_UPDATE_CONF": conf, "HARMONY_TEST_DEV_INDEX": index, "HARMONY_TEST_UPDATE_STATE": state,
           "HARMONY_TEST_UPDATING_FLAG": flag, "HARMONY_TEST_UPTIME_FILE": uptime, "HARMONY_TEST_DEV_KEYS": "1",
           "HARMONY_TEST_REMOTE_OTA_DIR": rtmp}
    try:
        print("[-] Authentication off")
        write(channel, "pr:5\n")  # left from a time with authentication on
        write(switch, "pr:5\n")
        with HubHarness(port=PORT_OFF, host="127.0.0.2", env=env) as hub:
            check(read(channel) is None and read(switch) is None,
                  "a development channel found at start with authentication off goes back to stable",
                  (read(channel), read(switch)))
            st, r = hub.http_get("/api/update-status")
            check(st == 200 and r.get("dev_channel_available") is True and r.get("dev_channel_allowed") is False
                  and "Enable authentication" in (r.get("dev_channel_refusal") or ""), "status says why", r)
            b = r.get("build") or {}
            check(b.get("kind") == "release" and b.get("dev") is False and b.get("pr") is None and b.get("version") == r.get("current_version"),
                  "build object of a release", b)
            check(r.get("channel") == "stable" and r.get("channel_value") == "stable" and r.get("channel_pr") is None, "stable", r)
            for body in ({"channel": "nightly"}, {"channel": "pr", "pr": 317}, {"channel": "branch", "branch": "fix-x"}):
                st, r = hub.http_post("/api/update-channel", body)
                check(st == 403 and "Enable authentication" in str(r.get("error")) and read(channel) is None,
                      "%s refused while authentication is off" % body["channel"], (st, r))
            st, r = hub.http_post("/api/update-channel", {"channel": "beta"})
            check(st == 200 and read(channel) == "beta\n" and read(switch) is None, "beta still works", (st, r))
            st, r = hub.http_get("/api/update-dev-builds")
            check(st == 403, "the build list refused", (st, r))
            write(channel, "nightly\n")  # put there before authentication was turned off again
            st, r = hub.http_post("/api/update-check", {})
            check(st == 403 and r.get("status") == "auth_required", "check refused on a development channel", (st, r))
            st, r = hub.http_post("/api/update-apply", {})
            check(st == 403 and r.get("status") == "auth_required" and not os.path.exists(flag),
                  "apply refused on a development channel, nothing started", (st, r))
            os.unlink(channel)

        print("[-] Authentication on")
        with HubHarness(port=PORT_ON, host="127.0.0.2", env=env, extra_config_files={"users.json": USERS}) as hub:
            latest = os.path.join(hub.data_dir, "latest_version")
            avail = os.path.join(hub.data_dir, "update_available.flag")
            write(latest, "3.0.0\n")
            write(avail, "")
            write(conf, "source=https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4\n")
            stage_remote()
            st, r = hub.http_post("/api/update-channel", {"channel": "pr", "pr": 317}, headers=ADMIN)
            check(remote_left() == [], "a channel change removes the retained remote image, its manifest and record",
                  remote_left())
            stage_remote()
            st, r = hub.http_post("/api/update-channel", {"channel": "pr", "pr": 317}, headers=ADMIN)
            check(len(remote_left()) == len(remote_files), "the same channel again keeps it", remote_left())
            check(st == 200 and r.get("ok") is True and r.get("channel") == "pr" and r.get("channel_pr") == 317
                  and r.get("channel_value") == "pr:317", "pr 317 set", (st, r))
            check(read(channel) == "pr:317\n" and read(switch) == "pr:317\n", "channel file and marker written",
                  (read(channel), read(switch)))
            check(not os.path.exists(latest) and not os.path.exists(avail) and not os.path.exists(conf),
                  "the last check is dropped (version, flag, source)")
            st, r = hub.http_get("/api/update-status", headers=ADMIN)
            check(r.get("channel") == "pr" and r.get("channel_pr") == 317 and r.get("channel_branch") is None
                  and r.get("release_url") == "https://github.com/Harmony-NG/harmony-ng/pull/317"
                  and r.get("dev_channel_allowed") is True and r.get("dev_channel_refusal") is None, "status on pr:317", r)
            for body, why in (({"channel": "pr", "pr": 0}, "pr 0"), ({"channel": "pr", "pr": "317x"}, "pr 317x"),
                              ({"channel": "pr", "pr": 1000000}, "pr 1000000"), ({"channel": "pr"}, "pr without a number"),
                              ({"channel": "branch", "branch": "feat/x"}, "branch with /"),
                              ({"channel": "branch", "branch": "../ota4"}, "branch ../ota4"),
                              ({"channel": "pr: 317"}, "a value with a blank"), ({"channel": "dev"}, "an unknown value"),
                              ({"channel": 3}, "a number")):
                st, r = hub.http_post("/api/update-channel", body, headers=ADMIN)
                check(st == 400 and read(channel) == "pr:317\n", "%s: 400, nothing changed" % why, (st, r))
            st, r = hub.http_post("/api/update-channel", {"channel": "branch:fix-x"}, headers=ADMIN)
            check(st == 200 and r.get("channel") == "branch" and r.get("channel_branch") == "fix-x"
                  and read(channel) == "branch:fix-x\n" and read(switch) == "branch:fix-x\n", "the value form branch:fix-x", (st, r))
            # release_url of a branch channel: the folder is not a branch name; the commit of the
            # installed build of that branch, else the branch list
            ib = os.path.join(hub.data_dir, "installed_build")
            st, r = hub.http_get("/api/update-status", headers=ADMIN)
            check(r.get("release_url") == "https://github.com/Harmony-NG/harmony-ng/branches", "branch: the branch list", r.get("release_url"))
            cur0 = r.get("current_version")
            write(ib, "version=%s\nchannel=branch:fix-x\nsha=%s\n" % (cur0, SHA))
            st, r = hub.http_get("/api/update-status", headers=ADMIN)
            check(r.get("release_url") == "https://github.com/Harmony-NG/harmony-ng/commit/" + SHA,
                  "branch: the commit of the installed build of it", r.get("release_url"))
            for text, why in (("version=%s\nchannel=branch:other\nsha=%s\n" % (cur0, SHA), "another branch"),
                              ("version=0.0.1.5\nchannel=branch:fix-x\nsha=%s\n" % SHA, "not the running version"),
                              ("version=%s\nchannel=branch:fix-x\nsha=%s'\n" % (cur0, SHA[:39]), "not a commit id")):
                write(ib, text)
                st, r = hub.http_get("/api/update-status", headers=ADMIN)
                check(r.get("release_url") == "https://github.com/Harmony-NG/harmony-ng/branches", "branch, %s: the branch list" % why,
                      r.get("release_url"))
            os.unlink(ib)
            st, r = hub.http_post("/api/update-channel", {"channel": "nightly"}, headers=GUEST)
            check(st == 403 and read(channel) == "branch:fix-x\n", "a user account: 403", (st, r))
            st, r = hub.http_get("/api/update-dev-builds", headers=GUEST)
            check(st == 403, "a user account: no build list", (st, r))
            ws = WsClient("127.0.0.2", PORT_ON, headers=GUEST)
            ws.recv_json(timeout=5)  # snapshot
            ws.send_json({"action": "update_channel", "channel": "nightly", "msgId": 5})
            m = None
            for _ in range(40):
                m = ws.recv_json(timeout=5)
                if m and m.get("msgId") == 5:
                    break
            check(m and m.get("ok") is False and m.get("code") == 403 and read(channel) == "branch:fix-x\n",
                  "a user account: the update_channel action gets 403", m)
            ws.close()

            # the offer rule (this daemon runs a three-field release version)
            cur = hub.http_get("/api/update-status", headers=ADMIN)[1].get("current_version")
            maj, mi, pa = cur.split(".")
            st, r = hub.http_post("/api/update-channel", {"channel": "nightly"}, headers=ADMIN)
            write(latest, cur + ".57\n")
            st, r = hub.http_get("/api/update-status", headers=ADMIN)
            check(r.get("update_available") is True and r.get("remote_version") == cur + ".57", "a newer nightly is offered", r)
            if int(pa) > 0:
                older = "%s.%s.%d.99" % (maj, mi, int(pa) - 1)
            elif int(mi) > 0:
                older = "%s.%d.9.99" % (maj, int(mi) - 1)
            else:  # x.0.0 (main's VERSION right after a major bump)
                older = "%d.9.9.99" % (int(maj) - 1)
            write(latest, older + "\n")
            st, r = hub.http_get("/api/update-status", headers=ADMIN)
            check(r.get("update_available") is True, "an older nightly right after the change (marker): offered", r)
            os.unlink(switch)
            st, r = hub.http_get("/api/update-status", headers=ADMIN)
            check(r.get("update_available") is False, "an older nightly without the marker: not offered", r)
            write(switch, "pr:317\n")
            st, r = hub.http_get("/api/update-status", headers=ADMIN)
            check(r.get("update_available") is False, "a marker of another channel does not count", r)
            os.unlink(switch)
            # a client's version is a release version: ignored on a development channel
            write(latest, cur + "\n")
            st, r = hub.http_post("/api/update-check", {"remote_version": "99.0.0"}, headers=ADMIN)
            check(st == 200 and read(latest) == cur + "\n", "remote_version from a client ignored on nightly", (st, r, read(latest)))

            # the build list
            builds = [
                {"kind": "pr", "channel": "pr:317", "pr": 317, "title": "<img src=x onerror=alert(1)>\u0007 fix é",
                 "version": cur + ".58", "sha": SHA, "built_at": "2026-11-29T02:30:00Z", "platform": "v4", "size": 9000000},
                {"kind": "nightly", "channel": "nightly", "title": "main", "version": cur + ".57", "sha": "nothex",
                 "built_at": "yesterday", "platform": "v4", "size": -5},
                {"kind": "branch", "channel": "branch:fix-x", "branch": "fix/x\u001b[31m", "title": "fix/x",
                 "version": cur + ".59", "sha": SHA, "built_at": "2026-11-29T03:00:00Z", "platform": "v4", "size": 1},
                {"kind": "pr", "channel": "pr:318", "pr": 318, "title": "v3", "version": cur + ".60", "platform": "v3"},
                {"kind": "pr", "channel": "pr:319", "title": "three fields", "version": cur, "platform": "v4"},
                {"kind": "nightly", "channel": "pr:320", "title": "kind and channel differ", "version": cur + ".61", "platform": "v4"},
                {"kind": "branch", "channel": "branch:../ota4", "title": "path", "version": cur + ".62", "platform": "v4"},
                {"kind": "pr", "channel": "pr:0321", "title": "leading zero", "version": cur + ".63", "platform": "v4"},
                "not an object",
                {"kind": "pr", "channel": "pr:322", "title": "a" * 199 + "\u00e9", "version": cur + ".64", "platform": "v4"},
            ]
            write(index, json.dumps({"builds": builds}))
            st, r = hub.http_get("/api/update-dev-builds", headers=ADMIN)
            got = r.get("builds") or []
            check(st == 200 and r.get("platform") == "v4" and [b.get("channel") for b in got] == ["pr:317", "nightly", "branch:fix-x", "pr:322"],
                  "only checked entries of this platform", (st, r))
            if len(got) == 4:
                check(got[0]["title"] == "<img src=x onerror=alert(1)> fix é" and got[0]["pr"] == 317
                      and got[0]["sha"] == SHA and got[0]["size"] == 9000000, "title as text without control characters", got[0])
                check(got[1]["sha"] is None and got[1]["built_at"] is None and got[1]["size"] is None and got[1]["selected"] is True,
                      "bad fields are null; the selected channel is marked", got[1])
                check(got[2]["folder"] == "fix-x" and got[2]["branch"] == "fix/x[31m", "branch: folder and the name without control characters", got[2])
                check(got[3]["title"] == "a" * 199, "a title cut at 200 bytes never keeps half a character", got[3]["title"][-5:])
            write(index, "{not json")
            st, r = hub.http_get("/api/update-dev-builds", headers=ADMIN)
            check(st == 502, "a list that is not valid: 502", (st, r))

            # authentication turned off while a development channel is set: back to stable
            st, r = hub.http_post("/api/update-channel", {"channel": "pr", "pr": 9}, headers=ADMIN)
            write(latest, cur + ".70\n")
            check(st == 200 and read(channel) == "pr:9\n", "pr 9 set before authentication goes off", (st, r))
            stage_remote()  # a pr:9 remote image kept after a transfer that can be resumed
            st, r = hub.http_post("/api/system-action", {"action": "auth", "authEnabled": False}, headers=ADMIN)
            check(st == 200 and read(channel) is None and read(switch) is None and not os.path.exists(latest),
                  "authentication off: channel, marker and the last check gone", (st, r, read(channel)))
            check(remote_left() == [], "authentication off: the retained remote image of pr:9 gone", remote_left())
            st, r = hub.http_get("/api/update-status")
            check(r.get("channel") == "stable" and r.get("dev_channel_allowed") is False, "status: stable, development refused", r)
            st, r = hub.http_post("/api/system-action", {"action": "auth", "authEnabled": True}, headers=ADMIN)
            check(st == 200, "authentication on again", (st, r))
            st, r = hub.http_post("/api/update-channel", {"channel": "nightly"}, headers=ADMIN)
            check(st == 200 and read(channel) == "nightly\n", "nightly set again", (st, r))

            # busy
            write(state, "state=running\nsince=990\n")
            write(flag, "")
            st, r = hub.http_post("/api/update-channel", {"channel": "stable"}, headers=ADMIN)
            check(st == 409 and read(channel) == "nightly\n", "an update runs: 409", (st, r))
            os.unlink(flag)
            os.unlink(state)
            st, r = hub.http_post("/api/update-channel", {"channel": "stable"}, headers=ADMIN)
            check(st == 200 and read(channel) is None and read(switch) is None, "stable: channel file and marker removed", (st, r))

        print("[-] No development key in the firmware")
        nokey = dict(env)
        nokey["HARMONY_TEST_DEV_KEYS"] = "0"
        with HubHarness(port=PORT_NOKEY, host="127.0.0.2", env=nokey, extra_config_files={"users.json": USERS}) as hub:
            st, r = hub.http_post("/api/update-channel", {"channel": "nightly"}, headers=ADMIN)
            check(st == 400 and "No development key" in str(r.get("error")), "400 without a development key", (st, r))
            write(channel, "nightly\n")
            st, r = hub.http_get("/api/update-status", headers=ADMIN)
            check(r.get("channel") == "stable" and r.get("dev_channel_available") is False,
                  "a development channel file without a key is the stable channel", r)
            os.unlink(channel)

        print("[-] The update_channel action")
        with HubHarness(port=PORT_WS, env=env, extra_config_files={"users.json": USERS}) as hub:
            ws = WsClient("127.0.0.1", PORT_WS)
            ws.recv_json(timeout=5)  # snapshot

            def action(body):
                ws.send_json(body)
                for _ in range(40):
                    m = ws.recv_json(timeout=5)
                    if m and m.get("msgId") == body.get("msgId"):
                        return m
                return None

            m = action({"action": "update_channel", "channel": "pr", "pr": 42, "msgId": 7})
            check(m and m.get("ok") is True and m.get("channel_value") == "pr:42" and read(channel) == "pr:42\n",
                  "action sets pr:42", m)
            m = action({"action": "update_channel", "channel": "pr", "pr": -1, "msgId": 8})
            check(m and m.get("ok") is False and m.get("code") == 400, "action: a bad value is 400", m)
            ws.close()

        print("[-] The update_channel action over MQTT")
        base = "harmony/devota"
        for port, login in ((PORT_MQTT_OPEN, False), (PORT_MQTT_LOGIN, True)):
            broker = MockBroker()
            cfg = {"enabled": True, "host": "127.0.0.1", "port": broker.port, "baseTopic": base,
                   "clientId": "harmony-devota", "haDiscovery": False}
            if login:
                cfg.update(username="hub", password="brokerpass")
            what = "a broker with a login" if login else "an open broker"
            try:
                with HubHarness(port=port, env=dict(env, HARMONY_MQTT_LIVE="1"),
                                extra_config_files={"users.json": USERS}, extra_data_files={"mqtt.json": cfg}):
                    cl = MockClient("127.0.0.1", broker.port, "devota-test")
                    cl.subscribe(base + "/cmd/response")
                    cl.subscribe(base + "/hub")
                    cl.wait_for(base + "/hub", 10)  # the Hub is connected and subscribed

                    def mqtt_action(body):
                        cl.publish(base + "/cmd", json.dumps(body), qos=1)
                        m = cl.wait_for(base + "/cmd/response", 5, lambda p: json.loads(p).get("id") == body["id"])
                        return json.loads(m[1]) if m else None

                    write(channel, "beta\n")
                    m = mqtt_action({"id": "d1", "action": "update_channel", "channel": "nightly"})
                    if login:
                        check(m and m.get("ok") is True and read(channel) == "nightly\n", "%s: nightly over MQTT" % what, m)
                    else:
                        check(m and m.get("ok") is False and m.get("code") == 403 and "user name and password" in str(m.get("error"))
                              and read(channel) == "beta\n", "%s: nightly over MQTT refused (403), nothing changed" % what, m)
                        m = mqtt_action({"id": "d2", "action": "update_channel", "channel": "pr", "pr": 317})
                        check(m and m.get("code") == 403 and read(channel) == "beta\n", "%s: pr over MQTT refused" % what, m)
                        m = mqtt_action({"id": "d3", "action": "update_channel", "channel": "pr", "pr": 0})
                        check(m and m.get("code") == 400, "%s: a bad value is still 400" % what, m)
                        write(channel, "nightly\n")  # chosen from the web UI
                        m = mqtt_action({"id": "d4", "action": "update_channel", "channel": "stable"})
                        check(m and m.get("ok") is True and read(channel) is None, "%s: back to stable over MQTT" % what, m)
                        m = mqtt_action({"id": "d5", "action": "update_channel", "channel": "beta"})
                        check(m and m.get("ok") is True and read(channel) == "beta\n", "%s: beta over MQTT" % what, m)
                    cl.close()
            finally:
                broker.close()
                for p in (channel, switch):
                    if os.path.exists(p):
                        os.unlink(p)
    finally:
        shutil.rmtree(d, ignore_errors=True)
    if failures:
        print("[-] test_update_dev_api: %d failed" % len(failures))
        sys.exit(1)
    print("[+] test_update_dev_api: all checks passed")


if __name__ == "__main__":
    main()
