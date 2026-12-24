#!/usr/bin/env python3
"""The Logitech icon archive kept only for the icons in use (payload/source/icon_trim.c, #1115).

- With the keep mark (/data/harmony/icons_keep) the whole archive stays; GET /api/settings
  reports icon_archive_installed, icon_archive_bytes and icon_archive_keep.
- POST /api/settings icon_archive_keep false: the icons a .json file of the configuration names
  (by any of their variants: TOP07_small.png keeps top07.png) are written to
  /data/harmony/stock_icons, served at /assets/icons/<name> and listed by /api/icons; the others
  and the archive are gone. icon_archive_keep true sets the mark again.

The daemon runs on a private mock root with --dry-run; the trim runs in test builds only when
HARMONY_TEST_ICON_TRIM_DELAY is set.
"""

import json
import os
import sys
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools"))
from hub_harness import HubHarness, build_mock_lib  # noqa: E402
import icon_pack  # noqa: E402
import test_icon_pack  # noqa: E402

PORT = 9874


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)))
        if not cond:
            failures.append(name)

    def get(path):
        try:
            with urllib.request.urlopen("http://127.0.0.1:%d%s" % (PORT, path), timeout=10) as r:
                return r.status, r.read()
        except urllib.error.HTTPError as e:
            return e.code, b""

    build_mock_lib()
    files = test_icon_pack.make_files()
    refs = {"icon": "top03.png", "buttons": [{"image": "/assets/icons/TOP07_small.png?v=1"}], "name": "top04"}
    with HubHarness(port=PORT, env={"HARMONY_TEST_ICON_TRIM_DELAY": "2"},
                    extra_config_files={"icon_refs_test.json": refs},
                    extra_data_files={"icons_keep": "1\n"}) as hub:
        os.makedirs(os.path.join(hub.mock_dir, "cache"), exist_ok=True)
        archive = os.path.join(hub.mock_dir, "cache", "icons.tar.gz")
        test_icon_pack.make_archive(archive, files)
        icon_pack.pack(archive, archive)
        stock = os.path.join(hub.data_dir, "stock_icons")

        time.sleep(3.5)
        check(os.path.exists(archive) and not os.path.exists(stock), "keep mark: the whole archive stays")
        st, r = hub.http_get("/api/settings")
        check(st == 200 and r.get("icon_archive_installed") is True and r.get("icon_archive_keep") is True
              and r.get("icon_archive_bytes") == os.path.getsize(archive), "settings report the archive", r)

        st, r = hub.http_post("/api/settings", {"icon_archive_keep": False})
        check(st == 200 and r.get("icon_archive_keep") is False, "icon_archive_keep false saved", r)
        deadline = time.time() + 10
        while time.time() < deadline and os.path.exists(archive):
            time.sleep(0.2)
        kept = sorted(os.listdir(stock)) if os.path.isdir(stock) else []
        check(not os.path.exists(archive), "the archive is removed")
        check(kept == ["top03.png", "top07.png"], "only the icons in use are kept", kept)
        st, b = get("/assets/icons/top03.png")
        check(st == 200 and b == files["icons/top03.png"], "a kept icon is served byte for byte", st)
        st, b = get("/assets/icons/top05.png")
        check(st == 404, "an icon not in use is gone", st)
        st, r = hub.http_get("/api/icons")
        check(st == 200 and "top07.png" in r and "top05.png" not in r, "/api/icons lists the kept icons", r)
        st, r = hub.http_get("/api/settings")
        check(r.get("icon_archive_installed") is False and r.get("icon_archive_bytes") == 0,
              "settings: no archive", r)

        st, r = hub.http_post("/api/settings", {"icon_archive_keep": True})
        check(st == 200 and r.get("icon_archive_keep") is True
              and os.path.exists(os.path.join(hub.data_dir, "icons_keep")), "icon_archive_keep true sets the mark", r)

    print("%s: %d failure(s)" % ("FAIL" if failures else "OK", len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
