#!/usr/bin/env python3
"""POST /api/update-check and GET /api/update-status on a host build with its own release
revision (tests/fixtures/platform/override_ota.h: PLATFORM_OTA_REVISION "2", so it runs x.y.z-2;
private mock root, port 9156).

- a client's remote_version compares the revision: x.y.z-3 is offered, x.y.z-1, x.y.z-2 and the
  plain x.y.z are not, and latest_version keeps x.y.z-2 (not x.y.z) when nothing is newer;
- current_version, the messages and an up-to-date release_url name x.y.z-2 (the platform's own
  release pages, PLATFORM_OTA_RELEASES_URL); "version" stays the plain x.y.z.
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import BUILD_DIR, HubHarness, build_hub_daemon_test, build_mock_lib  # noqa: E402

PORT = 9156
TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
REV_BIN = os.path.join(BUILD_DIR, "hub_daemon_test_ota_revision")
RELEASES = "https://example.invalid/test-ota/releases"


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)))
        if not cond:
            failures.append(name)

    build_mock_lib()
    override = os.path.join(TESTS_DIR, "fixtures", "platform", "override_ota.h")
    build_hub_daemon_test(extra_cflags=['-DHARMONY_PLATFORM_OVERRIDE="%s"' % override], out=REV_BIN)
    tmp = tempfile.mkdtemp(prefix="hub_ota_revision_")
    env = {"HARMONY_TEST_UPDATING_FLAG": os.path.join(tmp, "hub_updating.flag"),
           "HARMONY_TEST_UPDATE_STATE": os.path.join(tmp, "hub_update.state"),
           "HARMONY_TEST_UPDATE_LOG": os.path.join(tmp, "update_apply.log"),
           "HARMONY_TEST_UPDATE_CHANNEL": os.path.join(tmp, "update_channel"),
           "HARMONY_TEST_UPDATE_CONF": os.path.join(tmp, "update_state.conf")}

    print("[-] Update check on a host build with a release revision")
    with HubHarness(port=PORT, hub_bin=REV_BIN, env=env) as hub:
        latest = os.path.join(hub.data_dir, "latest_version")
        avail = os.path.join(hub.data_dir, "update_available.flag")

        def latest_text():
            try:
                with open(latest) as f:
                    return f.read().strip()
            except OSError:
                return None

        st, r = hub.http_get("/api/update-status")
        ver = r.get("version", "")
        cur = ver + "-2"
        check(st == 200 and ver and r.get("current_version") == cur,
              "status: current_version is the release, version the plain one", (st, r))
        check(r.get("remote_version") == "v" + cur and r.get("update_available") is False,
              "status with nothing checked: the running release", r)

        st, r = hub.http_post("/api/update-check", {"remote_version": "v" + ver + "-3"})
        check(st == 200 and r.get("update_available") is True and r.get("remote_version") == ver + "-3",
              "a client's next revision is offered", (st, r))
        check(latest_text() == ver + "-3" and os.path.exists(avail), "latest_version and the flag name it",
              latest_text())
        check(r.get("current_version") == cur and ("Current: v%s)" % cur) in r.get("message", ""),
              "the message names the running release", r)
        check(r.get("release_url") == "%s/tag/v%s-3" % (RELEASES, ver), "its page: the platform's release", r)
        st, r = hub.http_get("/api/update-status")
        check(r.get("update_available") is True and r.get("remote_version") == ver + "-3",
              "status: the next revision", r)

        for older in (ver + "-1", ver + "-2", ver):
            st, r = hub.http_post("/api/update-check", {"remote_version": "v" + older})
            check(st == 200 and r.get("update_available") is False and not os.path.exists(avail),
                  "%s is not offered over %s" % (older, cur), (st, r))
            check(latest_text() == cur, "latest_version keeps the running release after %s" % older,
                  latest_text())
        check(r.get("remote_version") == cur and ("up to date (v%s)" % cur) in r.get("message", "")
              and r.get("release_url") == "%s/tag/v%s" % (RELEASES, cur),
              "up to date: the running release and its page", r)
        st, r = hub.http_get("/api/update-status")
        check(r.get("update_available") is False and r.get("remote_version") == "v" + cur
              and r.get("release_url") == "%s/tag/v%s" % (RELEASES, cur), "status: up to date", r)

    if failures:
        print("[!] %d failure(s): %s" % (len(failures), ", ".join(failures)))
        return 1
    print("[+] Update check with a release revision: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
