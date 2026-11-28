#!/usr/bin/env python3
"""
GET /api/network-status answers in time when the ifconfig program it runs for its "ifconfig"
text hangs or prints a lot: the program is killed after 1 s and the text keeps what it printed
until then. (The route read ifconfig's output to the end with no time limit: a slow ifconfig
held back the answer, and test_openapi.py's client gave up after 3.5 s.)

The test build runs the program named in HARMONY_IFCONFIG instead of /sbin/ifconfig.
No check needs a program to start within the 1 s limit: a slow start on a busy machine (the
likely trigger of the CI failure) gives a shorter text, not a failed check.
Daemon on a private mock root, port 9146.
"""

import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

PORT = 9146
# the route's limit for the program is 1 s; without it the hanging case got no answer in 10 s
ANSWER_MAX_S = 5.0
# a program run by the test may start late: a script line put in front of it, for a manual check
SCRIPT_PREFIX = os.environ.get("NETSTATUS_TEST_SCRIPT_PREFIX", "")

failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def write_script(path, body, head=""):
    with open(path, "w") as f:
        f.write("#!/bin/sh\n" + head + SCRIPT_PREFIX + body)
    os.chmod(path, 0o755)


def pid_alive(pid):
    """True while the process exists and is not a zombie"""
    try:
        with open("/proc/%d/stat" % pid) as f:
            return f.read().rsplit(")", 1)[1].split()[0] != "Z"
    except OSError:
        return False


def timed_get(hub, path):
    t0 = time.monotonic()
    st, body = hub.http_get(path, timeout=10.0)
    return st, body, time.monotonic() - t0


def main():
    work = tempfile.mkdtemp(prefix="netstatus_")
    try:
        script = os.path.join(work, "ifconfig")
        pid_file = os.path.join(work, "ifconfig.pid")
        with HubHarness(port=PORT, env={"HARMONY_IFCONFIG": script}) as hub:
            print("[-] ifconfig that prints a line and then hangs")
            write_script(script, 'echo "slow0: flags=73<UP>"\nexec sleep 30\n', head='echo $$ > "%s"\n' % pid_file)
            st, body, secs = timed_get(hub, "/api/network-status")
            check(st == 200 and isinstance(body, dict) and body.get("ok") is True,
                  "GET /api/network-status answers 200", "%s %r" % (st, body if st != 200 else ""))
            check(secs < ANSWER_MAX_S, "answered in %.2f s (under %.1f s)" % (secs, ANSWER_MAX_S))
            text = body.get("ifconfig", "") if isinstance(body, dict) else ""
            check(text in ("", "slow0: flags=73<UP>\n"), "ifconfig text is what came before the kill", repr(text))
            pid = 0
            try:
                with open(pid_file) as f:
                    pid = int(f.read().strip() or 0)
            except (OSError, ValueError):
                pass
            gone = False
            for _ in range(20):
                if pid and not pid_alive(pid):
                    gone = True
                    break
                time.sleep(0.05)
            check(gone, "the hanging ifconfig was killed and reaped", "pid %d" % pid)

            print("[-] ifconfig that prints more than the text holds")
            write_script(script, "i=0\nwhile [ $i -lt 2000 ]; do echo \"eth$i Link encap:Ethernet  HWaddr 00:11:22:33:44:55\"; i=$((i+1)); done\n")
            st, body, secs = timed_get(hub, "/api/network-status")
            text = body.get("ifconfig", "") if isinstance(body, dict) else ""
            full = "".join("eth%d Link encap:Ethernet  HWaddr 00:11:22:33:44:55\n" % i for i in range(2000))
            check(st == 200 and secs < ANSWER_MAX_S, "answers 200 in %.2f s" % secs, str(st))
            check(len(text) <= 8191 and full.startswith(text),
                  "text is the start of the output, at most 8191 bytes (%d)" % len(text))

            print("[-] ifconfig that ends at once")
            write_script(script, 'echo "eth0      Link encap:Ethernet"\necho "lo        Link encap:Local Loopback"\n')
            st, body, secs = timed_get(hub, "/api/network-status")
            text = body.get("ifconfig", "") if isinstance(body, dict) else ""
            full = "eth0      Link encap:Ethernet\nlo        Link encap:Local Loopback\n"
            check(st == 200 and secs < ANSWER_MAX_S, "answers 200 in %.2f s" % secs, str(st))
            # the whole output; only a program that took the whole second may have printed less
            check(text == full or (secs >= 1.0 and full.startswith(text)), "text is the output", repr(text))

            print("[-] no ifconfig program")
            os.unlink(script)
            st, body, secs = timed_get(hub, "/api/network-status")
            check(st == 200 and isinstance(body, dict) and body.get("ifconfig") == "" and secs < ANSWER_MAX_S,
                  "answers 200 with an empty text in %.2f s" % secs, "%s %r" % (st, body if st != 200 else body.get("ifconfig")))
    finally:
        shutil.rmtree(work, ignore_errors=True)

    if failed:
        print("[!] network-status time limit: %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] network-status time limit: all checks passed")


if __name__ == "__main__":
    main()
