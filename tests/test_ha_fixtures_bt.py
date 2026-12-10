#!/usr/bin/env python3
"""The Home Assistant fixtures carry every field hub_btstack's status file has.

tests/fixtures/ha/bt_status.json, snapshot.json (bt_status) and mqtt_retained.json
(<base>/bt) are written by tests/record_fixtures.py and copied by the integration's tests. A field
the writer gained (pin, hosts[].profile in PR #297) and the fixtures lack is a field the
integration is never tested against. Compares the key paths of each fixture's object with the
real writer's output (tests/bt_status_sample.c via bt_status_seed). Values are not compared.
"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bt_status_seed  # noqa: E402

FIX = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures", "ha")
# Fields of the status file that hub_daemon reads itself (device state, docs/API.md 13.2) and
# removes before it passes the object on (state_watch.c bt_status_normalize()).
INTERNAL = {"hosts[].link_end", "hosts[].link_ms"}


def paths(obj, prefix=""):
    """key paths of a JSON object; a list counts by its first element (hosts[].addr ...)"""
    out = set()
    if isinstance(obj, dict):
        for k, v in obj.items():
            p = prefix + "." + k if prefix else k
            out.add(p)
            out |= paths(v, p)
    elif isinstance(obj, list) and obj:
        out |= paths(obj[0], prefix + "[]")
    return out


def main():
    writer = paths(json.loads(bt_status_seed.sample_text(pid=1))) - INTERNAL
    fixtures = [
        ("bt_status.json", lambda j: j),
        ("snapshot.json", lambda j: j["bt_status"]),
        ("mqtt_retained.json", lambda j: j["harmony/hub/bt"]),
    ]
    failed = 0
    for name, pick in fixtures:
        with open(os.path.join(FIX, name)) as f:
            have = paths(pick(json.load(f)))
        missing = sorted(writer - have)
        if missing:
            failed += 1
            print(f"  FAIL {name}: missing {', '.join(missing)} (run tests/record_fixtures.py)")
        else:
            print(f"  PASS {name}: every field of the status file")
    if failed:
        sys.exit(1)
    print("[+] test_ha_fixtures_bt: the HA fixtures carry the Bluetooth status fields")


if __name__ == "__main__":
    main()
