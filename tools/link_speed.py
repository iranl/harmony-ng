#!/usr/bin/env python3
"""Speed of the USB link to a remote or a Hub over SSH (issue #805 sections 8.1 and 8.5).

On the USB hub of a monitor, a remote's first backup ran at 21 KB/s; on a port of the computer itself
at about 1 MB/s, and nothing said why. check() sends SAMPLE bytes to the device and reads SAMPLE bytes
back over one ssh login (each way for at most CAP seconds) and, below SLOW, says what to try. The
tools run it before a backup over USB (tools/install_remote_kernel6.py, remote/setup_remote.py); the
installers read its LINE and set CHECKED_ENV, so the later tools of the same install do not log in
again for it.

    python tools/link_speed.py [host] [--key KEY]       # the speed, as the tools check it
    python tools/link_speed.py --cipher-test            # the same with each cipher, for comparison

--cipher-test is for measuring on real hardware (section 8.5): the tools keep ssh's own choice of
cipher. The Linux 6.18 system's dropbear offers chacha20-poly1305 only; the stock remote's dropbear
(remote/bin/dropbearmulti_musl) also offers aes128-ctr and aes256-ctr.
Standard library only: every bundle has this file next to the tools.
"""

from __future__ import annotations

import argparse
import contextlib
import dataclasses
import os
import pathlib
import re
import sys
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
from ssh_session import Login  # noqa: E402

SAMPLE = 1 << 20
CAP = 10.0
# bytes per second: the monitor's hub gave 21 KB/s, a port of the computer about 1 MB/s
SLOW = 250 * 1024
LOGIN_WAIT = 90.0   # one login to a busy remote took 52 s
# the remote's and the Hub's address on their USB network: the only links the check is for
USB_HOSTS = ("192.168.2.1", "192.168.7.1")
# printed by check(): tools/install_remote.py reads it (parse()), so never reword it
LINE = "Link speed: up {up} KB/s, down {down} KB/s"
LINE_PATTERN = re.compile(r"^Link speed: up (\d+) KB/s, down (\d+) KB/s$")
HINT = ("The USB link is slow ({rate} KB/s). Plug the cable into a port of the computer itself (not a hub, dock "
        "or monitor), or try another data cable: a backup takes minutes on a good link, and can take an hour on "
        "a slow one.")
# set by an installer for its later tools once one of them measured
CHECKED_ENV = "HNG_LINK_CHECKED"
CIPHERS = ("chacha20-poly1305@openssh.com", "aes128-ctr", "aes256-ctr")
# on the device: R once logged in, U once the upload is read, then zeros until ssh ends
SCRIPT = "echo R; cat >/dev/null; echo U; exec cat /dev/zero"


@dataclasses.dataclass(frozen=True)
class Speed:
    up: float     # bytes per second (SAMPLE / CAP when the sample did not get through in CAP seconds)
    down: float

    @property
    def slow(self) -> bool:
        return min(self.up, self.down) < SLOW

    def line(self) -> str:
        return LINE.format(up=round(self.up / 1024), down=round(self.down / 1024))


def measure(ssh_base: list[str], cipher: str | None = None) -> Speed | None:
    """SAMPLE bytes up and down over one ssh (ssh_base: up to and including the target); None when
    it does not log in"""
    cmd = [ssh_base[0], *(["-c", cipher] if cipher else []), *ssh_base[1:], SCRIPT]
    login = Login(cmd)
    try:
        ready = login.find(b"R\n", time.monotonic() + LOGIN_WAIT)
        if ready is None or ready < 0:
            return None

        def upload() -> None:
            for _ in range(SAMPLE // 65536):
                if not login.send("\0" * 65536):
                    return
            with contextlib.suppress(OSError, ValueError):
                login.proc.stdin.close()

        threading.Thread(target=upload, daemon=True).start()
        start = time.monotonic()
        at = login.find(b"U\n", start + CAP)
        if at == -1:
            return None
        up = SAMPLE / CAP if at is None else SAMPLE / max(time.monotonic() - start, 1e-3)
        if at is None:   # the upload did not get through: nothing comes back before it does
            return Speed(up, up)
        start = time.monotonic()
        login.wait_size(at + 2 + SAMPLE, start + CAP)
        with login.cond:
            got = min(len(login.out) - at - 2, SAMPLE)
        return Speed(up, got / max(time.monotonic() - start, 1e-3))
    finally:
        login.close(kill=True)


def check(ssh_base: list[str], host: str) -> Speed | None:
    """Before a backup: on a USB address, unless an installer measured already (CHECKED_ENV), the speed
    of the link (LINE), and what to try when it is slow (HINT)"""
    if host.rsplit("@", 1)[-1] not in USB_HOSTS or os.environ.get(CHECKED_ENV):
        return None
    print("=== Checking the speed of the USB link (a few seconds) ===", flush=True)
    speed = measure(ssh_base)
    if speed is None:
        print("  the speed check got no answer", flush=True)
        return None
    print(speed.line(), flush=True)
    if speed.slow:
        print("[!] " + HINT.format(rate=round(min(speed.up, speed.down) / 1024)), flush=True)
    return speed


def parse(line: str) -> dict[str, object] | None:
    """A LINE of a tool's output as the installers' result gives it; None for any other line"""
    m = LINE_PATTERN.match(line.strip())
    if not m:
        return None
    up, down = int(m[1]), int(m[2])
    return {"up_kbps": up, "down_kbps": down, "slow": min(up, down) * 1024 < SLOW}


def main() -> int:
    import install_kernel6   # here only: the module itself stays standard library and light
    ap = argparse.ArgumentParser(description="Speed of the SSH link to a remote or a Hub")
    ap.add_argument("host", nargs="?", default=USB_HOSTS[0], help=f"device address (default {USB_HOSTS[0]}, a remote)")
    ap.add_argument("--key", "-k", help="SSH private key for root (default: SSH_KEY, ~/.ssh/harmony_owner_*)")
    ap.add_argument("--cipher-test", action="store_true", help="measure with ssh's choice, then with each of " +
                    ", ".join(CIPHERS))
    a = ap.parse_args()
    base = install_kernel6.Hub(a.host, install_kernel6.find_key(a.key))._base()
    for cipher in (None, *CIPHERS) if a.cipher_test else (None,):
        speed = measure(base, cipher)
        name = cipher or "ssh's choice"
        print(f"{name}: {speed.line() if speed else 'no login (cipher not offered, or no SSH)'}", flush=True)
        if speed and speed.slow and not cipher:
            print("[!] " + HINT.format(rate=round(min(speed.up, speed.down) / 1024)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
