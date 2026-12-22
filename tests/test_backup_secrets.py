#!/usr/bin/env python3
"""
The secrets of a backup (docs/API.md 9.1 and 9.2 "Secrets"), against hub_daemon under
AddressSanitizer: an export has none of them unless asked with ?secrets=1 and lists what it left
out; an import of such a file keeps the Hub's own, never sends one to another address, and names
what is missing or went away; a file from before this, or with the secrets, restores as it is.
"""

import base64
import copy
import hashlib
import json
import os
import shutil
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import MOCK_LIB, HubHarness, build_hub_daemon_test, build_mock_lib  # noqa: E402
from test_backup_bundle_all import ASAN_BIN, asan_runtime  # noqa: E402

PORT = 9616
WIFI_ROOT = tempfile.mkdtemp(prefix="secrets_wifi_")
os.makedirs(os.path.join(WIFI_ROOT, "etc"))
failed = 0

# every secret of the configuration below: none may be anywhere in an export without secrets
MQTT_PW, WIFI_PW = "mqtt-broker-pw", "wifi-pre-shared"
BASIC_PW, BEARER, COOKIE = "amp-basic-pw", "lamp-bearer-token", "session-cookie-1"
CMD_KEY, PLUGIN_PW, PLUGIN_KEY, PLUGIN_PIN = "command-api-key", "tv-declared-pw", "tv-client-key", 48151
HA1 = hashlib.sha256(b"admin:Harmony Hub:pw").hexdigest()


def tlv(*entries):
    return b"BTstack\0" + b"".join(tag + struct.pack(">I", len(value)) + value for tag, value in entries)


KEYS = tlv((b"SMER", b"i" * 16), (b"BTL\0", b"link-key-of-a-tv"))
SECRETS = [MQTT_PW, WIFI_PW, BASIC_PW, BEARER, COOKIE, CMD_KEY, PLUGIN_PW, PLUGIN_KEY, str(PLUGIN_PIN), HA1,
           base64.b64encode(KEYS).decode()]

MANIFEST = {"id": "demo-tv", "name": "Demo TV", "version": "1.0.0", "entrypoint": "run.sh",
            "device_definition": {"config_fields": [{"key": "host", "type": "string"},
                                                    {"key": "phrase", "type": "password"}]}}
MQTT = {"enabled": False, "host": "192.0.2.5", "port": 1883, "username": "hub", "password": MQTT_PW}
WIFI = 'network={\n\tssid="Example"\n\tpsk="%s"\n}\n' % WIFI_PW
USERS = {"auth_enabled": False, "users": [{"username": "admin", "ha1": HA1, "role": "admin"}]}
DEVICES = {"commandPorts": 1, "devices": [
    {"id": "50", "name": "Amplifier", "type": "HTTP", "netHost": "192.0.2.10", "netPort": 80,
     "httpAuthType": "basic", "httpUser": "me", "httpPassword": BASIC_PW,
     "httpHeaders": [{"name": "Cookie", "value": COOKIE}, {"name": "Accept", "value": "text/plain"}],
     "commands": [{"id": "1", "name": "Mute", "httpPath": "/mute",
                   "httpHeaders": [{"name": "X-Api-Key", "value": CMD_KEY}]}]},
    {"id": "51", "name": "Lamp", "type": "Combined", "transports": ["http"],
     "http": {"netHost": "192.0.2.11", "netPort": 80, "httpAuthType": "bearer", "httpToken": BEARER},
     "commands": [{"id": "1", "name": "On", "transport": "http", "httpPath": "/on"}]},
    {"id": "52", "name": "TV", "type": "plugin:demo-tv", "plugin": "demo-tv",
     "config": {"host": "192.0.2.12", "phrase": PLUGIN_PW, "client_key": PLUGIN_KEY, "pin": PLUGIN_PIN},
     "commands": [{"id": "1", "name": "Home"}]},
]}
DEVICE_FIELDS = {("50", None, "httpPassword"), ("50", None, "httpHeaders.Cookie"), ("50", "Mute", "httpHeaders.X-Api-Key"),
                 ("51", None, "http.httpToken"),
                 ("52", None, "config.phrase"), ("52", None, "config.client_key"), ("52", None, "config.pin")}
SECTIONS = {"wifi", "users", "btstack_keys"}


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def path(hub, name):
    return os.path.join(WIFI_ROOT, "etc", name) if name.startswith("wpa_") else os.path.join(hub.data_dir, name)


def stored(hub, name):
    with open(path(hub, name)) as f:
        return json.load(f)


def put(hub, name, data):
    with open(path(hub, name), "wb") as f:
        f.write(data)


def device(hub, dev_id):
    return next(d for d in stored(hub, "config/devices.json")["devices"] if d["id"] == dev_id)


def fields(entries):
    """The devices' entries as (id, command, field)"""
    return {(e["id"], e.get("command"), e["field"]) for e in entries if e["section"] == "devices"}


def sections(entries):
    return {e["section"] for e in entries if "field" not in e}


def secret_values(root):
    """The secrets found in a devices tree"""
    text = json.dumps(root)
    return {s for s in SECRETS if s in text and s in json.dumps(DEVICES)}


def full_hub(env, **kwargs):
    """A Hub with every kind of secret, its accounts stored but sign-in off"""
    return HubHarness(port=PORT, hub_bin=ASAN_BIN, env=env,
                      extra_config_files={"devices.json": DEVICES, "users.json": USERS},
                      extra_data_files={"mqtt.json": MQTT, "hub_id": "20000101000000-000001\n"},
                      extra_root_files={"harmony/plugins/demo-tv/manifest.json": MANIFEST}, **kwargs)


def fill(hub):
    put(hub, "wpa_supplicant.conf", WIFI.encode())
    put(hub, "btstack_keys.tlv", KEYS)


def imported(hub, payload, target="bundle", **more):
    st, r = hub.http_post("/import", dict({"target": target, "payload": payload}, **more), timeout=15)
    check(st == 200 and r.get("ok") is True, "%s imported" % target, "%s %s" % (st, r))
    got = (r or {}).get("secrets") or {"kept": [], "missing": [], "removed": []}
    return got["kept"], got["missing"], got["removed"]


def run_export(env):
    print("[-] export: no secret unless asked for")
    with full_hub(env) as hub:
        fill(hub)
        st, status = hub.http_get("/api/status")
        check("backup_secrets" in status["capabilities"], "capability backup_secrets")
        st, bundle = hub.http_get("/export/bundle")
        text = json.dumps(bundle)
        check(st == 200 and not [s for s in SECRETS if s in text], "no secret in a plain bundle",
              str([s for s in SECRETS if s in text]))
        left = bundle["secrets_left_out"]
        check(fields(left) == DEVICE_FIELDS, "every device secret listed", str(left))
        check(sections(left) == SECTIONS, "Wi-Fi, accounts and Bluetooth keys listed", str(left))
        check({"section": "mqtt", "field": "password"} in left, "the broker password listed", str(left))
        amp = next(e for e in left if e.get("field") == "httpPassword")
        check(amp["name"] == "Amplifier", "an entry names the device", str(amp))
        check(not {"wifi", "auth", "users", "btstack_keys", "bt_host_profiles"} & set(bundle), "no secret section")
        check(bundle["mqtt"]["username"] == "hub" and
              bundle["devices"]["devices"][0]["httpHeaders"][1]["value"] == "text/plain", "the rest is there")

        st, full = hub.http_get("/export/bundle?secrets=1")
        text = json.dumps(full)
        check(st == 200 and not [s for s in SECRETS if s not in text] and "secrets_left_out" not in full,
              "every secret with secrets=1", str([s for s in SECRETS if s not in text]))

        for target, secret in (("devices", BASIC_PW), ("mqtt", MQTT_PW)):
            st, one = hub.http_get("/export/%s" % target)
            check(st == 200 and secret not in json.dumps(one) and one["secrets_left_out"], "%s alone: left out" % target, str(one)[:200])
            st, one = hub.http_get("/export/%s?secrets=1" % target)
            check(st == 200 and secret in json.dumps(one), "%s alone with secrets=1" % target)
        for target, secret in (("wifi", WIFI_PW), ("users", HA1)):
            st, one = hub.http_get("/export/%s" % target)
            check(st == 200 and secret in (one if isinstance(one, str) else json.dumps(one)),
                  "%s alone is complete" % target, str(one)[:200])

        put(hub, "mqtt.json", b'{"password": "' + MQTT_PW.encode())
        st, bundle = hub.http_get("/export/bundle")
        check(MQTT_PW not in json.dumps(bundle), "a cut mqtt.json does not put its password in the bundle")
        st, r = hub.http_get("/export/mqtt")
        check(st == 500 and MQTT_PW not in json.dumps(r), "nor in its own export", "%s %s" % (st, r))
        return full


def run_same_hub(env):
    print("[-] restore on the same Hub: its secrets stay")
    with full_hub(env) as hub:
        fill(hub)
        _, bundle = hub.http_get("/export/bundle")
        _, full = hub.http_get("/export/bundle?secrets=1")
        before = stored(hub, "mqtt.json")
        kept, missing, removed = imported(hub, bundle, restore_network=True)
        check(fields(kept) == DEVICE_FIELDS and sections(kept) == SECTIONS and not missing and not removed,
              "every secret kept", "%s %s %s" % (kept, missing, removed))
        devs = stored(hub, "config/devices.json")
        check(secret_values(devs) == secret_values(full["devices"]) and len(secret_values(devs)) == len(DEVICE_FIELDS),
              "every device secret has its value", str(secret_values(devs)))
        check("secrets_left_out" not in devs, "the list is not stored")
        check(stored(hub, "mqtt.json") == before, "MQTT settings as before", str(stored(hub, "mqtt.json")))
        check([u["ha1"] for u in stored(hub, "config/users.json")["users"]] == [HA1], "accounts as before")
        with open(path(hub, "wpa_supplicant.conf")) as f:
            check(f.read() == WIFI, "Wi-Fi as before")
        with open(path(hub, "btstack_keys.tlv"), "rb") as f:
            check(f.read() == KEYS, "Bluetooth keys as before")

        # the plugin was removed since: its manifest no longer says which field is a password
        shutil.rmtree(path(hub, "plugins/demo-tv"))
        kept, missing, removed = imported(hub, bundle)
        check(fields(kept) == DEVICE_FIELDS and device(hub, "52")["config"]["phrase"] == PLUGIN_PW and not missing and not removed,
              "a removed plugin's password is kept", "%s %s %s" % (kept, missing, removed))

        for target in ("devices", "mqtt"):
            _, one = hub.http_get("/export/%s" % target)
            kept, missing, removed = imported(hub, one, target)
            check(kept and not missing and not removed, "%s alone: kept" % target, "%s %s %s" % (kept, missing, removed))
        check(device(hub, "50")["httpPassword"] == BASIC_PW and stored(hub, "mqtt.json")["password"] == MQTT_PW, "and stored")


def run_changed(env):
    print("[-] a kept secret does not follow a device or a broker to another address")
    with full_hub(env) as hub:
        fill(hub)
        _, bundle = hub.http_get("/export/bundle")
        moved = copy.deepcopy(bundle)
        moved["mqtt"]["host"] = "192.0.2.99"
        amp, lamp, tv = moved["devices"]["devices"]
        amp["netHost"] = "192.0.2.98"
        lamp["http"]["netTls"] = True
        tv["config"]["host"] = "192.0.2.97"
        kept, missing, removed = imported(hub, moved)
        check(fields(missing) == DEVICE_FIELDS and {"section": "mqtt", "field": "password"} in missing and not fields(kept) and not removed,
              "each one to be entered again", "%s %s %s" % (kept, missing, removed))
        text = json.dumps([stored(hub, "config/devices.json"), stored(hub, "mqtt.json")])
        check(not [s for s in SECRETS if s in text], "none stored for the new address", text[:600])

    with full_hub(env) as hub:
        fill(hub)
        # a password typed into the file is used; what the file does not have goes, and is named
        edited = copy.deepcopy(bundle)
        edited["mqtt"]["password"] = "typed-by-hand"
        edited["devices"]["devices"][0]["httpUser"] = "another"
        del edited["devices"]["devices"][1:]
        kept, missing, removed = imported(hub, edited)
        check(stored(hub, "mqtt.json")["password"] == "typed-by-hand", "a password in the file wins")
        check(fields(missing) == {f for f in DEVICE_FIELDS if f[0] == "50"}, "another user: enter it again", str(missing))
        check(fields(removed) == {f for f in DEVICE_FIELDS if f[0] != "50"}, "the secrets of removed devices are named", str(removed))


def run_new_hub(env):
    print("[-] restore on a Hub that has none of them")
    with full_hub(env) as hub:
        fill(hub)
        _, bundle = hub.http_get("/export/bundle")
    put(hub, "wpa_supplicant.conf", b"ctrl_interface=/var/run/wpa_supplicant\n")
    with HubHarness(port=PORT, hub_bin=ASAN_BIN, env=env, extra_data_files={"hub_id": "20000101000000-000001\n"}) as hub:
        # the Hub's own Bluetooth identity and a deleted pairing are no pairing
        put(hub, "btstack_keys.tlv", tlv((b"SMER", b"i" * 16), (b"BTL\0", b"k"), (b"BTL\0", b"")))
        kept, missing, removed = imported(hub, bundle)
        check(sections(missing) == SECTIONS and fields(missing) == DEVICE_FIELDS and not kept and not removed,
              "everything to be entered again", "%s %s %s" % (kept, missing, removed))
        check([d["name"] for d in stored(hub, "config/devices.json")["devices"]] == ["Amplifier", "Lamp", "TV"], "devices restored")
        st, _ = hub.http_get("/api/status")
        check(st == 200 and hub.http_get("/api/auth/me")[1].get("auth_enabled") is not True, "the Hub stays open", str(st))
    with HubHarness(port=PORT, hub_bin=ASAN_BIN, env=env, extra_data_files={"hub_id": "20000101000000-000002\n"}) as hub:
        put(hub, "btstack_keys.tlv", KEYS)
        kept, missing, _ = imported(hub, bundle)
        check("btstack_keys" in sections(missing), "the pairings of another Hub are not this one's", str(kept))


def run_complete(env, full):
    print("[-] a bundle with the secrets, as every older one, restores all of them")
    with HubHarness(port=PORT, hub_bin=ASAN_BIN, env=env) as hub:
        kept, missing, removed = imported(hub, full, restore_network=True)
        check(not kept and not missing and not removed, "nothing to report", "%s %s %s" % (kept, missing, removed))
        text = json.dumps([stored(hub, "config/devices.json"), stored(hub, "mqtt.json"), stored(hub, "config/users.json")])
        check(all(s in text for s in (BASIC_PW, BEARER, COOKIE, CMD_KEY, PLUGIN_PW, PLUGIN_KEY, MQTT_PW, HA1)), "all stored")
        with open(path(hub, "btstack_keys.tlv"), "rb") as f:
            got = f.read()
        check(got == KEYS, "Bluetooth keys stored", str(got))

        # an old file that never had the password clears it, as before, and says so
        old = copy.deepcopy(full)
        del old["mqtt"]["password"]
        old["devices"]["devices"][0]["httpPassword"] = ""
        kept, missing, removed = imported(hub, old)
        check(not kept and not missing and {"section": "mqtt", "field": "password"} in removed and
              fields(removed) == {("50", None, "httpPassword")}, "what an old file clears is named", "%s %s %s" % (kept, missing, removed))
        check("password" not in stored(hub, "mqtt.json"), "and it restores as it is")

        # a pairing made after a restore is in the next backup
        newer = KEYS + tlv((b"BTL\1", b"another-link-key"))[8:]
        put(hub, "btstack_keys.tlv", newer)
        _, bundle = hub.http_get("/export/bundle?secrets=1")
        check(base64.b64decode(bundle["btstack_keys"]) == newer, "hub_btstack's current keys are exported")


def run_lock_out(env):
    print("[-] accounts that would lock everybody out are refused")
    with full_hub(env) as hub:
        user = {"username": "kid", "ha1": HA1, "role": "user"}
        for name, users in (("no account", {"users": []}), ("no administrator", {"users": [user]}),
                            ("no password", {"auth_enabled": True, "users": [{"username": "admin", "role": "admin"}]})):
            for target, payload in (("users", users), ("bundle", {"users": users, "settings": {"hub_name": "changed"}})):
                st, r = hub.http_post("/import", {"target": target, "payload": payload})
                check(st == 400 and "without an administrator" in r.get("error", ""), "%s, %s" % (name, target), "%s %s" % (st, r))
        check(stored(hub, "config/users.json")["users"][0]["ha1"] == HA1, "the accounts are unchanged")
        check(stored(hub, "config/settings.json").get("hub_name") != "changed", "nothing else was changed either")
        os.remove(path(hub, "config/users.json"))
        imported(hub, hub.http_get("/export/users")[1], "users")  # of a Hub without accounts


def main():
    print("[-] Backup secrets: export, import (AddressSanitizer)")
    build_mock_lib()
    build_hub_daemon_test(extra_cflags=["-O1", "-fno-omit-frame-pointer", "-fsanitize=address"], out=ASAN_BIN)
    asan = asan_runtime(ASAN_BIN)
    log_dir = tempfile.mkdtemp(prefix="secrets_asan_")
    env = {
        "HARMONY_WIFI_ROOT": WIFI_ROOT,
        "LD_PRELOAD": (asan + ":" if asan else "") + MOCK_LIB,
        "ASAN_OPTIONS": "detect_leaks=0:abort_on_error=0:log_path=" + os.path.join(log_dir, "asan"),
    }
    full = run_export(env)
    run_same_hub(env)
    run_changed(env)
    run_new_hub(env)
    run_complete(env, full)
    run_lock_out(env)
    detail = ""
    for name in os.listdir(log_dir):
        with open(os.path.join(log_dir, name)) as f:
            detail += f.read()[:2000]
    check(not detail, "no AddressSanitizer report", detail)
    if failed:
        print("[-] FAIL: %d backup secrets check(s) failed" % failed)
        sys.exit(1)
    print("[+] Backup secrets: all checks passed")


if __name__ == "__main__":
    main()
