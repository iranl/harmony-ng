#!/usr/bin/env python3
"""Catch stock Hub U-Boot (bootdelay=0) at the `ar7240>` prompt via continuous key flood.

On Harmony Hub (especially Pro 2400 U-Boot 1.1.4 with bootdelay=0), a single Enter
often misses the autoboot window. Set your USB-serial adapter's latency timer to
1 ms (Windows Device Manager -> Ports -> Port Settings -> Advanced) before running.

Usage:
    python tools/uboot_catch.py COM4
    python tools/uboot_catch.py /dev/ttyUSB0 --timeout 60
"""

from __future__ import annotations

import argparse
import sys
import time

PROMPT = b"ar7240>"


def catch_uboot(port: str, baud: int = 115200, timeout_s: float = 60.0) -> bool:
    try:
        import serial  # pyserial
    except ImportError:
        sys.exit("[-] pyserial is required (install with: pip install pyserial)")

    ser = serial.Serial(port, baud, timeout=0.01, write_timeout=0.05)
    buf = b""
    print(f"[*] Flooding {port} at {baud} baud — power on the Hub now...", flush=True)
    end = time.monotonic() + timeout_s
    try:
        while time.monotonic() < end:
            try:
                ser.write(b"\r\r\r\r\x03 ")
            except serial.SerialTimeoutException:
                pass
            data = ser.read(ser.in_waiting or 1)
            if data:
                sys.stdout.buffer.write(data)
                sys.stdout.buffer.flush()
                buf += data
                if PROMPT in buf:
                    print("\n[+] Caught U-Boot prompt (ar7240>). Close this tool and open your terminal.", flush=True)
                    return True
                if len(buf) > 4096:
                    buf = buf[-2048:]
    finally:
        ser.close()
    print("\n[-] Timed out waiting for ar7240> prompt.", file=sys.stderr)
    return False


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("port", help="Serial port (e.g. COM4 or /dev/ttyUSB0)")
    parser.add_argument("--baud", type=int, default=115200, help="Baud rate (default: 115200)")
    parser.add_argument("--timeout", type=float, default=60.0, help="Seconds to wait for prompt (default: 60)")
    args = parser.parse_args()
    if not catch_uboot(args.port, args.baud, args.timeout):
        sys.exit(1)


if __name__ == "__main__":
    main()
