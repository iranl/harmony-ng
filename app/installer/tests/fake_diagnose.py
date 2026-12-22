#!/usr/bin/env python3
"""A stand-in for tools/diagnose.py --json: findings of every status, with the script's own message
keys (docs/INSTALL_HUB_EVENTS.md, Diagnostics). It touches nothing: the installer app's tests and
screenshots run against it, never against a Hub or a remote.

    fake_diagnose.py --json [--hub-ip ADDRESS] [--scenario ok|hang]

FAKE_INSTALL_HUB_DELAY waits that many seconds between events, for screenshots.
"""

import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from fake_install_hub import debug, idle, keyed, send  # noqa: E402

HUB, REMOTE = "192.0.2.10", "192.168.2.1"


def check(group, cid, status, message, key, params=None):
    send("check", group=group, id=cid, status=status, message=message, **keyed(f"check.{key}", params))


def play(hub):
    system = "Linux 6.8.0 (x86_64), Python 3.13.9"
    check("computer", "system", "info", system, "system", {"system": system})
    check("computer", "ssh_client", "ok", "OpenSSH_9.6p1", "ssh_client", {"version": "OpenSSH_9.6p1"})
    check("computer", "ssh_key", "ok", "SSH key harmony_owner_ed25519", "ssh_key", {"name": "harmony_owner_ed25519"})
    check("hub", "usb", "info", "No Hub on USB", "hub_no_usb")
    names = f"Living Room ({hub})"
    check("hub", "network", "ok", f"On the network: {names}", "hubs", {"names": names})
    debug("ssh", "$ uname -r; cat /data/harmony/VERSION 2>/dev/null; true")
    debug("hub", "6.18.2-harmony\n4.1.0")
    check("hub", "ssh", "ok", f"root logs in over SSH at {hub}", "ssh", {"ip": hub})
    check("hub", "system", "info", "Harmony-NG 4.1.0, Linux 6.18.2-harmony", "kernel_version",
          {"version": "4.1.0", "kernel": "6.18.2-harmony"})
    check("hub", "space_cache", "warn", "0.5 MB free in /cache", "space", {"free": "0.5", "folder": "/cache"})
    check("hub", "channel", "info", "Update channel stable: up to date", "channel", {"channel": "stable"})
    check("hub", "plugins", "ok", "Plugins that fit this system: 3", "plugins", {"count": 3})
    check("hub", "speed", "ok", "Link: 1480 KB/s up, 1210 KB/s down", "speed", {"up": 1480, "down": 1210})
    check("remote", "usb", "ok", "Remote on USB, on its USB network", "remote_usb")
    check("remote", "address", "ok", "USB network adapter at 192.168.2.2", "address", {"ip": "192.168.2.2"})
    check("remote", "ssh", "ok", f"root logs in over SSH at {REMOTE}", "ssh", {"ip": REMOTE})
    check("remote", "system", "info", "Linux 6.18.2-harmony", "kernel", {"kernel": "6.18.2-harmony"})
    check("remote", "speed", "warn", "Slow USB link: 24 KB/s up, 21 KB/s down. Plug the cable into a port of the "
          "computer itself (not a hub, dock or monitor), or try another data cable", "speed_slow", {"up": 24, "down": 21})


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--json", action="store_true", required=True)
    parser.add_argument("--hub-ip", default=HUB)
    parser.add_argument("--scenario", choices=("ok", "hang"), default="ok")
    args = parser.parse_args()
    try:
        play(args.hub_ip)
        if args.scenario == "hang":
            idle(30)
    except KeyboardInterrupt:
        send("result", status="cancelled")
        return 2
    send("result", status="ok", diagnosed=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
