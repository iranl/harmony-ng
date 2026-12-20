#!/usr/bin/env python3
"""The Wi-Fi test in hub_daemon (web UI path, wifi_config.c shared with the USB setup).

hub_daemon_test runs with HARMONY_WIFI_ROOT on a temporary root: the wpa_supplicant files,
wpa_cli (a script, see test_usb_wifi.py) and the test lock live there. Checks:
- a Wi-Fi test cut short (its mark and copies left on flash, the candidate in both files, the
  lock file of a dead process) is undone when hub_daemon starts: both files back, copies gone;
- POST /api/wifi-test with a wrong password on a Hub with no Wi-Fi file before: 400 with the
  reason, and neither file exists afterwards (the candidate, password included, is removed);
- GET /api/network-status lists the stored fallback networks (wifi_fallbacks) and
  POST /api/wifi-forget removes one from both files and from the running wpa_supplicant (by its
  id, no reconnect); the Hub's
  own network and an SSID that is not stored are refused;
- saves without a test through the USB adapter (band unknown): a new network is tagged 5 GHz,
  so a network stored before the tags keeps the 2.4 GHz slot; that network saved again keeps no tag;
- a save while another process holds the Wi-Fi lock (a test or forget): 409, nothing written;
- a save next to a previous file too large to keep stores the new network alone (200);
- wifi_fallbacks stays valid UTF-8: a UTF-8 name as it is, a Latin-1 name or one with a control
  byte in wpa_cli's escaped form, which forget takes;
- a name wpa_cli prints escaped (Café as Caf\xc3\xa9): forget still refuses the network the Hub
  is connected to, and drops a fallback by its id from list_networks (no reconnect);
- the forget route under AddressSanitizer: no read after free, a name not stored gets 404, no
  or an empty SSID 400 (the route used to read the SSID after freeing the request);
- keep_password (empty password) takes the stored key of the network being saved, not the first
  key of the file (which may be a fallback's); with none stored the request gets 400.
"""

import fcntl
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import BUILD_DIR, MOCK_LIB, HubHarness, build_hub_daemon_test, build_mock_lib  # noqa: E402
from test_usb_wifi import FAKE_SUPPLICANT, FAKE_WPA_CLI, OLD_CONF  # noqa: E402

PORT = 9175
ASAN_PORT = 9176
ASAN_BIN = os.path.join(BUILD_DIR, "hub_daemon_test_asan")
TWO_NETS = ('ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n\nnetwork={\n\tssid="NewNet"\n'
            '\tpsk="goodpassword"\n\tpriority=2\n}\n\nnetwork={\n\tssid="OldNet"\n\tpsk="oldpassword1"\n\tpriority=1\n}\n')
# wpa_cli whose status and list_networks are files the test writes (wpa_supplicant prints names
# escaped there, as wpa_ssid_txt() does)
SCRIPTED_CLI = r'''#!/bin/sh
ROOT="@ROOT@"
echo "$*" >> "$ROOT/wpa_cli.log"
case "$3" in
  ping) echo PONG ;;
  status) cat "$ROOT/status" 2>/dev/null ;;
  list_networks) cat "$ROOT/list" 2>/dev/null ;;
  *) echo OK ;;
esac
'''
CAFE = ('ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n\nnetwork={\n\tssid="Own5"\n'
        '\tpsk="own5password"\n\tpriority=2\n}\n\nnetwork={\n\tssid="Caf\u00e9"\n\tpsk="cafepassword"\n\tpriority=1\n}\n')
CANDIDATE = 'ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n\nnetwork={\n\tssid="FarAway"\n\tpsk="unreachable1"\n}\n'


class WifiHub(HubHarness):
    """A Wi-Fi test, save or country change answers once it is over: it polls the link for
    HARMONY_WIFI_TEST_WAIT seconds and runs wpa_cli at every step, and it holds the Wi-Fi lock
    until then. The default 3 s cut a 2 s rollback short on a busy machine, and the next case
    then found the lock taken. Waiting for the answer is waiting for the lock."""

    def http_post(self, path, payload, headers=None, timeout=30.0, raw=None):
        return super().http_post(path, payload, headers=headers, timeout=timeout, raw=raw)


def make_root(base: pathlib.Path) -> pathlib.Path:
    for d in ("etc", "tmp", "usr/sbin", "var/run"):
        (base / d).mkdir(parents=True, exist_ok=True)
    for name, text in (("wpa_cli", FAKE_WPA_CLI), ("wpa_supplicant", FAKE_SUPPLICANT)):
        p = base / "usr" / "sbin" / name
        p.write_text(text.replace("@ROOT@", str(base)))
        p.chmod(0o755)
    return base


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)))
        if not cond:
            failures.append(name)

    build_mock_lib()
    with tempfile.TemporaryDirectory() as d:
        root = make_root(pathlib.Path(d))
        etc = root / "etc"
        conf, ath0 = etc / "wpa_supplicant.conf", etc / "wpa_supplicant.ath0.conf"
        # what a test killed in the middle leaves
        conf.write_text(CANDIDATE)
        ath0.write_text(CANDIDATE)
        (etc / "wpa_supplicant.conf.pretest").write_text(OLD_CONF)
        (etc / "wpa_supplicant.ath0.conf.pretest").write_text(OLD_CONF)
        (etc / "wpa_supplicant.pretest").write_text("conf=1\nath0=1\n")
        dead = subprocess.Popen(["true"])
        dead.wait()
        (root / "tmp" / "harmony_wifi_test.lock").write_text(f"{dead.pid}\n")
        env = {"HARMONY_WIFI_ROOT": str(root), "HARMONY_WIFI_TEST_WAIT": "2"}
        with WifiHub(port=PORT, env=env) as hub:
            check(conf.read_text() == OLD_CONF and ath0.read_text() == OLD_CONF,
                  "hub_daemon start puts the previous Wi-Fi files back", conf.read_text())
            check(not any("pretest" in p.name for p in etc.iterdir()), "copies and mark removed")
            with open(root / "tmp" / "harmony_wifi_test.lock", "a+") as lk:
                try:
                    fcntl.flock(lk, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    free = True
                except BlockingIOError:
                    free = False
            check(free, "lock released after the recovery")

            conf.unlink()
            ath0.unlink()
            st, r = hub.http_post("/api/wifi-test", {"ssid": "NewNet", "password": "wrongpassword"}, timeout=30)
            check(st == 400 and "Incorrect Wi-Fi password" in str(r), "wrong password refused with the reason", (st, r))
            check(not conf.exists() and not ath0.exists(),
                  "no Wi-Fi file before: the failed candidate is removed again",
                  [p.name for p in etc.iterdir()])

            # the fallback networks: listed, and one can be forgotten
            conf.write_text(TWO_NETS)
            ath0.write_text(TWO_NETS)
            st, r = hub.http_get("/api/network-status")
            check(st == 200 and r.get("wifi_fallbacks") == ["OldNet"], "network-status lists the fallback network",
                  r.get("wifi_fallbacks") if isinstance(r, dict) else r)
            st, r = hub.http_post("/api/wifi-forget", {"ssid": "NewNet"})
            check(st == 400 and conf.read_text() == TWO_NETS, "the Hub's own network cannot be forgotten", (st, r))
            st, r = hub.http_post("/api/wifi-forget", {"ssid": "Nowhere"})
            check(st == 404, "an SSID that is not stored: 404", (st, r))
            log = root / "wpa_cli.log"
            log.write_text("")
            st, r = hub.http_post("/api/wifi-forget", {"ssid": "OldNet"})
            check(st == 200 and "OldNet" not in conf.read_text() and conf.read_text() == ath0.read_text()
                  and '"NewNet"' in conf.read_text(), "the fallback is removed from both files", (st, r, conf.read_text()))
            for _ in range(30):  # wpa_cli runs in a child: give its log line a moment
                if "remove_network" in log.read_text() or "reconfigure" in log.read_text():
                    break
                time.sleep(0.1)
            check("remove_network 1" in log.read_text() and "reconfigure" not in log.read_text(),
                  "the running wpa_supplicant drops it by its id, without a reconnect", log.read_text())
            st, r = hub.http_get("/api/network-status")
            check(r.get("wifi_fallbacks") == [], "no fallback listed any more", r.get("wifi_fallbacks"))

            # names that are not plain UTF-8 text (a file wpa_supplicant or a person wrote)
            hexnets = ('ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n\nnetwork={\n\tssid="Own5"\n'
                       '\tpsk="own5password"\n\tpriority=4\n}\n')
            for prio, hexname in ((3, "436166c3a9"), (2, "4361e9"), (1, "41000a42")):
                hexnets += 'network={\n\tssid=%s\n\tpsk="somepassword"\n\tpriority=%d\n}\n' % (hexname, prio)
            conf.write_text(hexnets)
            ath0.write_text(hexnets)
            import urllib.request
            raw = urllib.request.urlopen("http://127.0.0.1:%d/api/network-status" % PORT, timeout=5).read()
            try:
                listed = json.loads(raw.decode("utf-8")).get("wifi_fallbacks")
            except (UnicodeDecodeError, ValueError) as e:
                listed = "not UTF-8 JSON: %s" % e
            check(listed == ["Caf\u00e9", "Ca\\xe9", "A\\x00\\nB"], "wifi_fallbacks: UTF-8 as it is, the others escaped", listed)
            st, r = hub.http_post("/api/wifi-forget", {"ssid": "Ca\\xe9"})
            check(st == 200 and "4361e9\n" not in conf.read_text() and "436166c3a9" in conf.read_text(),
                  "forget takes the escaped form of a Latin-1 name", (st, r))

            # a name wpa_cli prints escaped
            cli = root / "usr" / "sbin" / "wpa_cli"
            plain_cli = cli.read_text()
            cli.write_text(SCRIPTED_CLI.replace("@ROOT@", str(root)))
            conf.write_text(CAFE)
            ath0.write_text(CAFE)
            (root / "status").write_text("ssid=Caf\\xc3\\xa9\nid=1\nwpa_state=COMPLETED\n")
            st, r = hub.http_post("/api/wifi-forget", {"ssid": "Caf\u00e9"})
            check(st == 400 and conf.read_text() == CAFE, "forget refuses the network in use, also with an escaped name", (st, r))
            (root / "status").write_text("ssid=Own5\nid=0\nwpa_state=COMPLETED\n")
            (root / "list").write_text("network id / ssid / bssid / flags\n0\tOwn5\tany\t[CURRENT]\n1\tCaf\\xc3\\xa9\tany\t\n")
            log.write_text("")
            st, r = hub.http_post("/api/wifi-forget", {"ssid": "Caf\u00e9"})
            for _ in range(30):
                if "remove_network" in log.read_text() or "reconfigure" in log.read_text():
                    break
                time.sleep(0.1)
            check(st == 200 and "Caf" not in conf.read_text() and "remove_network 1" in log.read_text()
                  and "reconfigure" not in log.read_text(), "an escaped fallback is dropped by its id", (st, r, log.read_text()))
            cli.write_text(plain_cli)

            # keep_password: the key of the network saved (Home24 is a fallback below Fast5)
            fast_home = ('ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n\nnetwork={\n\tssid="Fast5"\n'
                         '\tpsk="fast5-password"\n\tpriority=2\n}\n\nnetwork={\n\tssid="Home24"\n'
                         '\tpsk="home24-password"\n\tpriority=1\n}\n')
            conf.write_text(fast_home)
            ath0.write_text(fast_home)
            st, r = hub.http_post("/api/wifi-save", {"ssid": "Home24", "password": "", "keep_password": 1, "apply": "save"})
            first = conf.read_text().split("network={")[1]
            check(st == 200 and '"Home24"' in first and 'psk="home24-password"' in first,
                  "keep_password stores the saved network's own key", (st, r, conf.read_text()))
            # untested saves through the adapter: the band is unknown
            def blocks():
                out = []
                for part in conf.read_text().split("network={")[1:]:
                    ssid = next((ln.split("=", 1)[1] for ln in part.splitlines() if ln.strip().startswith("ssid=")), "")
                    tag = next((ln.split("=", 1)[1] for ln in part.splitlines() if ln.strip().startswith("id_str=")), "")
                    out.append((ssid, tag))
                return out
            adapter = root / "tmp" / "harmony_wifi_adapter"
            adapter.write_text("rtw88_8822bu\n")
            conf.write_text(OLD_CONF)
            ath0.write_text(OLD_CONF)
            for name in ("Fast5a", "Fast5b"):
                hub.http_post("/api/wifi-save", {"ssid": name, "password": "goodpassword", "apply": "save"})
            check(blocks() == [('"Fast5b"', '"hng-5g"'), ('"Fast5a"', '"hng-5g"'), ('"OldNet"', "")],
                  "untested saves through the adapter keep the untagged network", blocks())
            hub.http_post("/api/wifi-save", {"ssid": "OldNet", "password": "newpassword1", "apply": "save"})
            check(blocks()[0] == ('"OldNet"', ""), "the untagged network saved again keeps no tag", blocks())
            adapter.unlink()

            # a save while a test or forget holds the lock
            before = conf.read_text()
            with open(root / "tmp" / "harmony_wifi_test.lock", "a+") as lk:
                fcntl.flock(lk, fcntl.LOCK_EX)
                st, r = hub.http_post("/api/wifi-save", {"ssid": "Racer", "password": "goodpassword", "apply": "save"})
            check(st == 409 and conf.read_text() == before, "a save while the Wi-Fi lock is held: 409, nothing written", (st, r))

            # a previous file too large to keep next to the new network: the new one alone,
            # not "flash full?"
            big = ('ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n\nnetwork={\n\tssid="Big"\n'
                   '\tpsk="bigpassword1"\n' + "".join("\t# %s\n" % ("x" * 70) for _ in range(70)) + "}\n")
            conf.write_text(big)
            ath0.write_text(big)
            st, r = hub.http_post("/api/wifi-save", {"ssid": "NewNet", "password": "goodpassword", "apply": "save"})
            check(st == 200 and '"NewNet"' in conf.read_text() and '"Big"' not in conf.read_text(),
                  "a previous network that does not fit: the new network saved alone", (st, r))
            for path in ("/api/wifi-save", "/api/wifi-test"):
                st, r = hub.http_post(path, {"ssid": "Elsewhere", "password": "", "keep_password": 1, "apply": "save"})
                check(st == 400 and "No password is stored" in str(r), path + ": keep_password with no key stored: 400", (st, r))

            # Wi-Fi country: set with live link check, rollback on disconnect, refused requests leave
            # files untouched, ath0 fallback, stopping at network={, "00" clears, and no leftover file
            cli.write_text(SCRIPTED_CLI.replace("@ROOT@", str(root)))
            log.write_text("")
            (root / "status").write_text("wpa_state=COMPLETED\nssid=NewNet\n")
            st, r = hub.http_post("/api/wifi-country", {"country": "PT"})
            cli_log = log.read_text()
            check(st == 200 and r.get("country") == "PT" and "country=PT\n" in conf.read_text()
                  and "set country PT" in cli_log and "reconfigure" in cli_log and "status" in cli_log,
                  "wifi-country writes country=PT and verifies link via wpa_cli", (st, r, cli_log))
            st, r = hub.http_get("/api/network-status")
            check(st == 200 and r.get("wifi_country") == "PT", "network-status reports wifi_country=PT", r)

            # A country that drops the link (connected before, status never COMPLETED after) is rolled back
            cli.write_text(r'''#!/bin/sh
ROOT="@ROOT@"
echo "$*" >> "$ROOT/wpa_cli.log"
case "$3" in
  ping) echo PONG ;;
  set)
    [ "$5" = "US" ] && echo "wpa_state=SCANNING" > "$ROOT/status"
    echo OK ;;
  status) cat "$ROOT/status" 2>/dev/null ;;
  *) echo OK ;;
esac
'''.replace("@ROOT@", str(root)))
            log.write_text("")
            (root / "status").write_text("wpa_state=COMPLETED\nssid=NewNet\n")
            st, r = hub.http_post("/api/wifi-country", {"country": "US"})
            cli_log = log.read_text()
            check(st == 400 and "country=PT\n" in conf.read_text() and "country=PT\n" in ath0.read_text()
                  and "set country PT" in cli_log and "reconfigure" in cli_log,
                  "wifi-country rolls back when link fails to reconnect", (st, r, conf.read_text(), cli_log))
            cli.write_text(SCRIPTED_CLI.replace("@ROOT@", str(root)))

            # Refused or failed wifi-save / wifi-test must not store the country
            before_conf = conf.read_text()
            st, r = hub.http_post("/api/wifi-save", {"ssid": "Chan13Net", "password": "abc", "country": "FR"})
            check(st == 400 and conf.read_text() == before_conf and ath0.read_text() == before_conf,
                  "refused wifi-save (short password) leaves country unchanged", (st, r))
            st, r = hub.http_post("/api/wifi-save", {"ssid": "Chan13Net", "password": "goodpassword",
                                                      "apply": "reconfigure", "country": "ES"})
            check(st == 400 and conf.read_text() == before_conf and ath0.read_text() == before_conf,
                  "failed wifi-save test leaves country unchanged", (st, r))

            # Successful wifi-test with country stores it; wifi-save with country stores it;
            # wifi-save without country preserves it
            (root / "status").write_text("wpa_state=COMPLETED\nssid=Chan13Net\n")
            st, r = hub.http_post("/api/wifi-test", {"ssid": "Chan13Net", "password": "goodpassword", "country": "GB"})
            check(st == 200 and "country=GB\n" in conf.read_text() and "country=GB\n" in ath0.read_text(),
                  "successful wifi-test stores country=GB in both files", (st, r, conf.read_text()))
            st, r = hub.http_post("/api/wifi-save", {"ssid": "Chan13Net", "password": "goodpassword",
                                                      "apply": "save", "country": "DE"})
            check(st == 400 and "POST /api/wifi-country" in str(r) and "country=GB\n" in conf.read_text(),
                  "wifi-save apply=save refuses changed country=DE", (st, r))
            st, r = hub.http_post("/api/wifi-save", {"ssid": "Chan13Net", "password": "goodpassword",
                                                      "apply": "reconfigure", "force": 1, "country": "DE"})
            check(st == 400 and "POST /api/wifi-country" in str(r) and "country=GB\n" in conf.read_text(),
                  "wifi-save force=1 refuses changed country=DE", (st, r))
            st, r = hub.http_post("/api/wifi-save", {"ssid": "Chan13Net", "password": "goodpassword",
                                                      "apply": "save", "country": "GB"})
            check(st == 200 and "country=GB\n" in conf.read_text(),
                  "wifi-save apply=save accepts unchanged country=GB", (st, r))
            st, r = hub.http_post("/api/wifi-save", {"ssid": "Chan13Net", "password": "goodpassword", "apply": "save"})
            check(st == 200 and "country=GB\n" in conf.read_text() and "country=GB\n" in ath0.read_text(),
                  "wifi-save without country preserves country=GB in both files", conf.read_text())

            # Repeated Apply of the same country is a no-op (no reconfigure)
            log.write_text("")
            st, r = hub.http_post("/api/wifi-country", {"country": "GB"})
            check(st == 200 and "reconfigure" not in log.read_text() and "set country" not in log.read_text(),
                  "repeated wifi-country with same value is a no-op", (st, r, log.read_text()))

            # wifi-save with apply=reconfigure and country tests with that country; "00" on Test/Save clears it
            log.write_text("")
            st, r = hub.http_post("/api/wifi-save", {"ssid": "Chan13Net", "password": "goodpassword",
                                                      "apply": "reconfigure", "country": "PT"})
            check(st == 200 and "set country PT" in log.read_text() and "country=PT\n" in conf.read_text(),
                  "wifi-save apply=reconfigure tests with request country=PT", (st, r, log.read_text()))
            st, r = hub.http_post("/api/wifi-test", {"ssid": "Chan13Net", "password": "goodpassword", "country": "00"})
            check(st == 200 and "country=" not in conf.read_text() and "country=" not in ath0.read_text(),
                  "wifi-test with country=00 leaves no country= line", conf.read_text())
            st, r = hub.http_post("/api/wifi-save", {"ssid": "Chan13Net", "password": "goodpassword",
                                                      "apply": "reconfigure", "country": "PT"})
            check(st == 200 and "country=PT\n" in conf.read_text(), "wifi-save sets country=PT", conf.read_text())
            st, r = hub.http_post("/api/wifi-save", {"ssid": "Chan13Net", "password": "goodpassword",
                                                      "apply": "reconfigure", "country": "00"})
            check(st == 200 and "country=" not in conf.read_text() and "country=" not in ath0.read_text(),
                  "wifi-save with country=00 leaves no country= line", conf.read_text())
            for empty_cc in ("00", ""):
                st, r = hub.http_post("/api/wifi-save", {"ssid": "Chan13Net", "password": "goodpassword",
                                                          "apply": "save", "country": empty_cc})
                check(st == 200, "wifi-save apply=save accepts country=%r when none stored" % (empty_cc,), (st, r))

            # Failed wifi-test keeping stored country sends no set country; changing country restores old one
            (root / "status").write_text("wpa_state=SCANNING\n")
            log.write_text("")
            st, r = hub.http_post("/api/wifi-test", {"ssid": "MissingNet", "password": "goodpassword"})
            check(st == 400 and "set country" not in log.read_text(),
                  "failed wifi-test without country change sends no set country", (st, r, log.read_text()))
            log.write_text("")
            st, r = hub.http_post("/api/wifi-test", {"ssid": "MissingNet", "password": "goodpassword", "country": "FR"})
            check(st == 400 and "set country FR" in log.read_text() and "set country 00" in log.read_text(),
                  "failed wifi-test with different country restores 00", (st, r, log.read_text()))
            (root / "status").write_text("wpa_state=COMPLETED\nssid=Chan13Net\n")

            # Reading country from ath0 copy when main file is missing, and ignoring country= inside network={
            hub.http_post("/api/wifi-country", {"country": "DE"})
            conf.unlink()
            st, r = hub.http_get("/api/network-status")
            check(st == 200 and r.get("wifi_country") == "DE",
                  "network-status reads wifi_country from ath0 copy when main file is missing", r)
            ath0.write_text('ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n\n'
                            'network={\n\tssid="Chan13Net"\n\tcountry=JP\n\tpsk="goodpassword"\n}\n')
            st, r = hub.http_get("/api/network-status")
            check(st == 200 and r.get("wifi_country") == "",
                  "wifi_config_get_country stops at network={", r)

            # "00" clears stored country, and failed wifi-test with country on empty Hub leaves no file
            conf.write_text('ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\ncountry=DE\n')
            ath0.write_text(conf.read_text())
            st, r = hub.http_post("/api/wifi-country", {"country": "00"})
            check(st == 200 and r.get("country") == "" and "country=" not in conf.read_text(),
                  "wifi-country 00 clears country= line", (st, r, conf.read_text()))

            # Rollback on a >4096-byte file without country still sends set country 00
            big_no_cc = ('ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n\nnetwork={\n\tssid="Chan13Net"\n'
                         '\tpsk="goodpassword"\n' + "".join("\t# %s\n" % ("x" * 70) for _ in range(60)) + "}\n")
            conf.write_text(big_no_cc)
            ath0.write_text(big_no_cc)
            cli.write_text(r'''#!/bin/sh
ROOT="@ROOT@"
echo "$*" >> "$ROOT/wpa_cli.log"
case "$3" in
  ping) echo PONG ;;
  set)
    [ "$5" = "US" ] && echo "wpa_state=SCANNING" > "$ROOT/status"
    echo OK ;;
  status) cat "$ROOT/status" 2>/dev/null ;;
  *) echo OK ;;
esac
'''.replace("@ROOT@", str(root)))
            log.write_text("")
            (root / "status").write_text("wpa_state=COMPLETED\nssid=Chan13Net\n")
            st, r = hub.http_post("/api/wifi-country", {"country": "US"})
            check(st == 400 and "set country 00" in log.read_text() and conf.read_text() == big_no_cc,
                  "wifi-country rollback on >4096-byte file sends set country 00", (st, r, log.read_text()))
            cli.write_text(SCRIPTED_CLI.replace("@ROOT@", str(root)))
            conf.unlink()
            ath0.unlink()
            (root / "status").write_text("wpa_state=SCANNING\n")
            st, r = hub.http_post("/api/wifi-test", {"ssid": "MissingNet", "password": "goodpassword", "country": "FR"})
            check(st == 400 and not conf.exists() and not ath0.exists(),
                  "failed wifi-test with country on empty Hub leaves no wpa_supplicant files", (st, r))
            cli.write_text(plain_cli)

    # the forget route under AddressSanitizer (it read the request's SSID after freeing it)
    build_hub_daemon_test(extra_cflags=["-O1", "-fno-omit-frame-pointer", "-fsanitize=address"], out=ASAN_BIN)
    lddout = subprocess.run(["ldd", ASAN_BIN], capture_output=True, text=True).stdout
    asan = next((ln.split("=>")[1].split()[0] for ln in lddout.splitlines() if "libasan" in ln and "=>" in ln), "")
    with tempfile.TemporaryDirectory() as d:
        root = make_root(pathlib.Path(d))
        for p in (root / "etc" / "wpa_supplicant.conf", root / "etc" / "wpa_supplicant.ath0.conf"):
            p.write_text(TWO_NETS)
        env = {"HARMONY_WIFI_ROOT": str(root), "HARMONY_WIFI_TEST_WAIT": "2",
               "LD_PRELOAD": (asan + ":" if asan else "") + MOCK_LIB,
               "ASAN_OPTIONS": "detect_leaks=0:log_path=" + os.path.join(d, "asan")}
        with WifiHub(port=ASAN_PORT, hub_bin=ASAN_BIN, env=env) as hub:
            answers = [hub.http_post("/api/wifi-forget", body)[0]
                       for body in ({"ssid": "Nowhere"}, {"ssid": ""}, {}, {"ssid": "Nowhere"})]
            alive = hub.proc.poll() is None
        reports = [f for f in os.listdir(d) if f.startswith("asan")]
        check(not reports and alive, "forget: no AddressSanitizer report",
              [open(os.path.join(d, f)).read()[:300] for f in reports])
        check(answers == [404, 400, 400, 404], "forget: not stored 404, no or an empty SSID 400", answers)

    if failures:
        print("Wi-Fi test recovery: %d FAILED" % len(failures))
        return 1
    print("all Wi-Fi test recovery checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
