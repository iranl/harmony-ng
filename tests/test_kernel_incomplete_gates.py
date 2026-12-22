#!/usr/bin/env python3
"""A kernel write that failed (update.sh apply_kernel6 rc 2) leaves the mark
/tmp/harmony_kernel_incomplete: the kernel partition holds no bootable kernel, so no route may
restart the Hub until the update ran again (test daemon on a private mock root, port 9147).

- every route that ends in a reboot answers 409 while the mark exists: the system action
  "reboot", the factory reset (factory_reset.sh reboots), the Wi-Fi save with apply "reboot" and
  the USB storage setup (usb_storage.sh reboots onto the stick); without the mark the system
  action, the factory reset and the USB storage setup go on as before (the Wi-Fi save fails in
  the mock root before it would reboot, so that one is not checked);
- update-status reports kernel_incomplete and keeps update_available true, and update-check
  offers the same version again (the restarted daemon is already the new version);
- /data/harmony/kernel_retry (the kernel was not written, the old system is whole; it holds that
  release's version): the update stays offered, kernel_incomplete is false and the Hub may reboot;
  a mark of another version is ignored;
- the test build reads the marks from HARMONY_TEST_KERNEL_INCOMPLETE and HARMONY_TEST_KERNEL_RETRY,
  never the host's /tmp.
"""

import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, build_mock_lib  # noqa: E402

PORT = 9147
REPO_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def harmony_version():
    with open(os.path.join(REPO_DIR, "payload", "source", "harmony_version.h")) as f:
        return re.search(r'#define HARMONY_VERSION "([^"]+)"', f.read()).group(1)


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)))
        if not cond:
            failures.append(name)

    build_mock_lib()
    work = tempfile.mkdtemp(prefix="kernel_incomplete_")
    mark = os.path.join(work, "harmony_kernel_incomplete")
    retry = os.path.join(work, "harmony_kernel_retry")
    uptime = os.path.join(work, "uptime")
    with open(uptime, "w") as f:
        f.write("1000.00 0.0\n")
    env = {"HARMONY_TEST_KERNEL_INCOMPLETE": mark, "HARMONY_TEST_KERNEL_RETRY": retry, "HARMONY_TEST_UPTIME_FILE": uptime,
           "HARMONY_TEST_UPDATE_STATE": os.path.join(work, "state"),
           "HARMONY_TEST_UPDATE_LOG": os.path.join(work, "log"),
           "HARMONY_TEST_UPDATING_FLAG": os.path.join(work, "flag")}
    wifi = {"ssid": "Home", "password": "secret-password", "apply": "reboot", "force": True}
    usb = {"action": "setup", "device": "/dev/sda", "confirm": True}
    ver = harmony_version()

    with HubHarness(port=PORT, env=env) as hub:
        # without the mark
        st, r = hub.http_get("/api/update-status")
        check(st == 200 and r.get("kernel_incomplete") is False, "status without the mark: kernel_incomplete false", r)
        st, r = hub.http_post("/api/system-action", {"action": "reboot"})
        check(st == 200, "reboot without the mark: accepted (test build does not run it)", (st, r))
        for confirm in ({}, {"confirm": "yes"}):
            st, r = hub.http_post("/api/system-action", dict(confirm, action="factory_reset"))
            check(st == 400 and "RESET" in str(r), "factory reset not confirmed with RESET: 400 (%s)" % confirm, (st, r))
        st, r = hub.http_post("/api/system-action", {"action": "factory_reset", "confirm": "RESET"})
        check(st != 409, "factory reset without the mark: not refused for the kernel", (st, r))
        st, r = hub.http_post("/api/usb-storage", usb)
        check(st != 409, "USB storage setup without the mark: not refused for the kernel", (st, r))
        st, r = hub.http_post("/api/update-check", {"remote_version": "v" + ver})
        check(r.get("update_available") is False, "same version without the mark: up to date", r)

        open(mark, "w").close()
        st, r = hub.http_get("/api/update-status")
        check(r.get("kernel_incomplete") is True and r.get("update_available") is True,
              "status with the mark: kernel_incomplete, update offered", r)
        st, r = hub.http_post("/api/update-check", {"remote_version": "v" + ver})
        check(r.get("update_available") is True, "same version with the mark: offered again", r)
        st, r = hub.http_post("/api/system-action", {"action": "reboot"})
        check(st == 409 and "kernel" in r.get("error", ""), "reboot with the mark: 409", (st, r))
        st, r = hub.http_post("/api/system-action", {"action": "factory_reset", "confirm": "RESET"})
        check(st == 409 and "kernel" in r.get("error", ""), "factory reset with the mark: 409", (st, r))
        st, r = hub.http_post("/api/wifi-save", wifi)
        check(st == 409 and "kernel" in r.get("error", ""), "Wi-Fi save with reboot and the mark: 409", (st, r))
        st, r = hub.http_post("/api/usb-storage", usb)
        check(st == 409 and "kernel" in r.get("error", ""), "USB storage setup with the mark: 409", (st, r))
        os.unlink(mark)

        with open(retry, "w") as f:   # the mark holds the version whose kernel step did not run
            f.write(ver + "\n")
        st, r = hub.http_get("/api/update-status")
        check(r.get("kernel_incomplete") is False and r.get("update_available") is True,
              "status with the retry mark: update offered, kernel not incomplete", r)
        st, r = hub.http_post("/api/update-check", {"remote_version": "v" + ver})
        check(r.get("update_available") is True, "same version with the retry mark: offered again", r)
        st, r = hub.http_post("/api/system-action", {"action": "reboot"})
        check(st == 200, "reboot with the retry mark: allowed (the old system is whole)", (st, r))
        with open(retry, "w") as f:   # left by another version (a deploy since): not counted
            f.write("0.0.1\n")
        st, r = hub.http_get("/api/update-status")
        check(r.get("update_available") is False, "a retry mark of another version is ignored", r)
        os.unlink(retry)

    if failures:
        print("FAILED: %d check(s): %s" % (len(failures), ", ".join(failures)))
        sys.exit(1)
    print("all kernel incomplete gate checks passed")


if __name__ == "__main__":
    main()
