#!/usr/bin/env python3
"""
A CC2544 radio that does not answer (seen after a short power cut): hub_rf ran on, logged "ready and
operational" and gave a status like that of a working radio. The real hub_rf (host build, mocked
/dev/rfspi, tests/test_rf_restart_state.py):

1. a radio that takes every query and sends nothing: radio_ok is still true right after the start,
   false once the start's queries went unanswered, and the log says so once
2. a frame from it after that: radio_ok is true again
3. a radio that answers for one slot, but not the version query: radio_ok stays true
"""

import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_rf_restart_state as rf  # noqa: E402

SILENT = "radio does not answer"


class Radio(rf.Radio):
    """Keeps hub_rf's connection, to send a frame later"""

    def _serve(self, c):
        self.conn = c
        super()._serve(c)


def radio_ok():
    st, body = rf.api("GET", "/api/rf/status")
    return json.loads(body).get("radio_ok") if st == 200 else "HTTP %s" % st


def wait_radio_ok(want, limit):
    t0 = time.time()
    while radio_ok() is not want and time.time() - t0 < limit:
        time.sleep(0.2)
    return radio_ok()


def run(root, name, remotes, scenario):
    md, log = os.path.join(root, name), os.path.join(root, name + ".log")
    os.makedirs(os.path.join(md, "data", "harmony", "config"))
    radio = Radio(md, remotes)
    p = rf.start(md, log)
    try:
        scenario(radio, lambda: open(log).read())
    finally:
        p.kill()
        p.wait()
        radio.close()


def silent(radio, log):
    rf.check(radio_ok() is True, "a radio not heard yet right after the start is no error", str(radio_ok()))
    rf.check(wait_radio_ok(False, 15) is False, "radio_ok is false for a radio that never answers", str(radio_ok()))
    time.sleep(2)
    rf.check(log().count(SILENT) == 1, "the log says it, once", str(log().count(SILENT)))
    radio.conn.sendall(bytes([0x11, 0xFF, 0x83, 0xB5, 0x20, 0, 0, 0x40, 0x21]) + bytes(11))
    rf.check(wait_radio_ok(True, 5) is True, "and is true again after a frame", str(radio_ok()))


def answering(radio, log):
    time.sleep(8)
    rf.check(radio_ok() is True and SILENT not in log(), "a radio that sends frames is no error without its version",
             str(radio_ok()))


def main():
    print("[-] hub_rf with a radio that does not answer: radio_ok and the log")
    rf.build()
    rf.clear_batteries()
    root = tempfile.mkdtemp(prefix="rf_silent_")
    try:
        run(root, "silent", set(), silent)
        run(root, "answers", {1}, answering)
    finally:
        rf.clear_batteries()
        shutil.rmtree(root, ignore_errors=True)
    print("[+] all passed" if not rf.failed else "[-] %d FAILED" % rf.failed)
    return 1 if rf.failed else 0


if __name__ == "__main__":
    sys.exit(main())
