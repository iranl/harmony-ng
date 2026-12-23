#!/usr/bin/env python3
"""Check the way to a Harmony Hub and a screen remote, without installing anything (issue #805
section 8.3): the computer's OpenSSH and keys, what is on USB and its network address, the Hubs on
the network, and for the Hub and the remote that answer: SSH login, system, free space, the speed of
the link, and on a Hub its update channel and its plugins. Read-only: nothing is written to the Hub
or the remote (the speed test sends zeros that nobody keeps), and a Hub's recorded host key is never
replaced.

With --json, stdout carries the events of docs/INSTALL_HUB_EVENTS.md (Diagnostics): one `check` per
finding, debug lines, and a `result`. A finding never fails the run; only a stop cuts it short.

Usage:
    python tools/diagnose.py
    python tools/diagnose.py --hub-ip 192.168.1.50
"""

from __future__ import annotations

import argparse
import json
import pathlib
import platform
import re
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import hub_discovery  # noqa: E402
import install_core  # noqa: E402
import install_kernel6  # noqa: E402
import link_speed  # noqa: E402
import root_hub_usb  # noqa: E402
import set_wifi_usb  # noqa: E402
import ssh_hostkeys  # noqa: E402
import usb_state  # noqa: E402
from install_core import SSH_CLIENT, Text, json_stdout, text  # noqa: E402

COMPUTER, HUB, REMOTE = "computer", "hub", "remote"
OK, INFO, WARN, FAIL = "ok", "info", "warn", "fail"
HUB_USB, REMOTE_USB = root_hub_usb.USB_NETWORK_HUB, usb_state.REMOTE_IP
SSH_WAIT = 90        # seconds of the first command: one login to a busy remote took 52 s
PORT_WAIT = 2.0      # seconds an SSH port has to answer
LOW_SPACE_KB = 2048  # less free than this: an update may not fit
API = "http://127.0.0.1:8089/api"
# The data volume, then the Hub's /cache. The stock Hub's BusyBox has no df, and
# no tail to keep df's last line: $o unquoted puts all of it on one line.
SPACE = ("for d in /data {more}; do for b in '' /cache/bin/busybox /data/busybox; do "
         "o=$($b df -k $d 2>/dev/null) && {{ echo $d $o; break; }}; done; done; true")
SYSTEM = "uname -r; cat /data/harmony/VERSION 2>/dev/null; true"


class Ui(install_core.Ui):
    def check(self, group: str, cid: str, status: str, message: Text) -> None:
        """One finding: about the computer, the Hub or the remote"""
        english = install_core.redact(str(message), self.secrets)
        if self.json:
            self.emit({"type": "check", "group": group, "id": cid, "status": status, "message": english,
                       **self.keyed(message)})
        else:
            self.human(f"[{status:<4}] {group}: {english}")


def free_space(out: str) -> list[tuple[str, int]]:
    """(folder, free KB) of each line of SPACE's output: "<folder> <df's output>\""""
    found = (re.match(r"(\S+) .*?\d+\s+\d+\s+(\d+)\s+\d+%", line) for line in out.splitlines())
    return [(m[1], int(m[2])) for m in found if m]


def megabytes(kb: int) -> str:
    return f"{kb / 1024:.1f}"


class Diagnosis:
    """The checks, in order. Its ways out (USB, the network, SSH) are methods, which tests replace."""

    def __init__(self, ui: Ui, hub_ip: str | None, key: str | None):
        self.ui = ui
        self.hub_ip = hub_ip
        self.key = install_kernel6.find_key(key)

    # ---- ways out -------------------------------------------------------------------------
    def ssh_version(self) -> str:
        res = subprocess.run(["ssh", "-V"], capture_output=True, text=True, timeout=10)
        return (res.stderr or res.stdout).strip()

    def hub_wifi(self) -> dict[str, str] | None:
        """The Wi-Fi status a Hub on USB gives ({} when it does not answer), None without a Hub"""
        try:
            hid = set_wifi_usb.connect()
        except set_wifi_usb.UsbAccessError as e:
            self.ui.debug("usb", str(e))
            return None
        if hid is None:
            return None
        try:
            return hid.get_wifi_status()
        finally:
            hid.close()

    def remote_usb(self) -> usb_state.UsbState:
        return usb_state.detect_remote_usb_state(check_firmware=True, query_service=False)

    def find_hubs(self) -> list[hub_discovery.FoundHub]:
        return hub_discovery.discover()

    def port_open(self, ip: str) -> bool:
        return usb_state.probe_tcp(ip, 22, timeout_s=PORT_WAIT)

    def device(self, ip: str) -> install_kernel6.Hub:
        return install_kernel6.Hub(ip, self.key)

    def measure(self, device: install_kernel6.Hub) -> link_speed.Speed | None:
        return link_speed.measure(device._base())

    # ---- the checks -----------------------------------------------------------------------
    def run(self) -> None:
        self.computer()
        hub = self.find_hub()
        if hub:
            self.reach(HUB, hub)
        if self.remote_on_usb():
            self.reach(REMOTE, REMOTE_USB)

    def computer(self) -> None:
        system = f"{platform.system()} {platform.release()} ({platform.machine()}), Python {platform.python_version()}"
        self.ui.check(COMPUTER, "system", INFO, text("check.system", "{system}", system=system))
        missing = [tool for tool in SSH_CLIENT if not shutil.which(tool)]
        if missing:
            self.ui.check(COMPUTER, "ssh_client", FAIL, text("check.no_ssh_client", "OpenSSH client not found: "
                                                             "{missing}", missing=", ".join(missing)))
        else:
            self.ui.check(COMPUTER, "ssh_client", OK, text("check.ssh_client", "{version}", version=self.ssh_version()))
        if self.key:   # its name only: the folder names the user
            self.ui.check(COMPUTER, "ssh_key", OK, text("check.ssh_key", "SSH key {name}",
                                                        name=pathlib.Path(self.key).name))
        else:
            self.ui.check(COMPUTER, "ssh_key", INFO, text("check.no_ssh_key", "No Harmony-NG SSH key on this computer: "
                                                          "the first install makes one"))

    def find_hub(self) -> str | None:
        """What is known of a Hub on USB and on the network; the address to check, if any"""
        self.ui.debug("usb", "read /sys/wifi/connect")
        wifi = self.hub_wifi()
        if wifi is None:
            self.ui.check(HUB, "usb", INFO, text("check.hub_no_usb", "No Hub on USB"))
        else:
            self.ui.check(HUB, "usb", OK, text("check.hub_usb_ng", "Hub on USB, with Harmony-NG")
                          if root_hub_usb.runs_harmony_ng(wifi) else text("check.hub_usb", "Hub on USB"))
        self.ui.debug("lan", f"mDNS {hub_discovery.SERVICE}, SSDP {hub_discovery.SSDP_URN}")
        hubs = self.find_hubs()
        self.ui.debug("hub", "\n".join(map(hub_discovery.describe, hubs)) or "(no answer)")
        if hubs:
            names = ", ".join(f"{h.name} ({h.address})" for h in hubs)
            self.ui.check(HUB, "network", OK, text("check.hubs", "On the network: {names}", names=names))
        else:
            self.ui.check(HUB, "network", INFO, text("check.no_hubs", "No Hub answered on the network"))
        if self.hub_ip:
            return self.hub_ip
        if wifi is not None and self.port_open(HUB_USB):
            return HUB_USB
        own = root_hub_usb.usb_wifi_address(wifi or {})   # the Hub on USB first, else one that has SSH
        ng = [h.address for h in hubs if h.kind == hub_discovery.NG]
        return own or next(iter(ng), None) or next((h.address for h in hubs), None)

    def remote_on_usb(self) -> bool:
        """What is known of a remote on USB; whether its USB network answers on SSH"""
        self.ui.debug("usb", f"USB HID and network, {REMOTE_USB}:22 and :{usb_state.REMOTE_HTTP_PORT}")
        state = self.remote_usb()
        self.ui.debug("remote", f"{state.mode}: {state.description or '-'}, adapter {state.adapter_name or '-'}, "
                                f"address {state.ip_address or '-'}, SSH {state.ssh_reachable}, web "
                                f"{state.http_reachable}" + (f", {state.error_details}" if state.error_details else ""))
        if state.mode == usb_state.UsbMode.DISCONNECTED and not state.ssh_reachable:
            self.ui.check(REMOTE, "usb", INFO, text("check.remote_no_usb", "No remote on USB"))
            return False
        if state.mode == usb_state.UsbMode.USB_HID:
            self.ui.check(REMOTE, "usb", OK, text("check.remote_hid", "Remote on USB, original firmware {version}",
                                                  version=state.fw_version or "?"))
            return False
        if state.mode == usb_state.UsbMode.DRIVER_ERROR:
            self.ui.check(REMOTE, "usb", FAIL, text("check.remote_driver", "Remote on USB, but this computer has no "
                                                    "driver for its USB network"))
            return False
        self.ui.check(REMOTE, "usb", OK, text("check.remote_usb", "Remote on USB, on its USB network"))
        if state.needs_address:
            self.ui.check(REMOTE, "address", WARN, text("check.remote_address", "The USB network adapter has only the "
                                                        "address {ip}, which does not reach the remote",
                                                        ip=state.ip_address or "?"))
        elif state.ip_address:
            self.ui.check(REMOTE, "address", OK, text("check.address", "USB network adapter at {ip}",
                                                      ip=state.ip_address))
        return True

    def reach(self, group: str, ip: str) -> None:
        """SSH login at ip, then what only a login tells"""
        self.ui.debug("ssh", f"connect {ip}:22")
        if not self.port_open(ip):
            self.ui.check(group, "ssh", WARN, text("check.ssh_silent", "{ip} does not answer on SSH (original firmware "
                                                   "not opened yet, or restarting)", ip=ip))
            return
        device = self.device(ip)
        try:
            res = self.ask(group, device, SYSTEM, SSH_WAIT)
            if res.returncode == 255 and "timed out" in res.stderr:   # ask()'s words, and ssh's own
                self.ui.check(group, "ssh", WARN, text("check.ssh_timeout", "The SSH login at {ip} got no answer in "
                                                       "time: the device may be busy or restarting. Check again in a "
                                                       "minute", ip=ip))
                return
            if res.returncode == 255 or not res.stdout.split():
                self.ui.check(group, "ssh", FAIL, text("check.ssh_key_changed", "The SSH host key of {ip} changed since "
                                                       "this computer last saw it", ip=ip)
                              if ssh_hostkeys.is_host_key_failure(res.stderr) else
                              text("check.ssh_refused", "root does not log in over SSH at {ip} with this computer's key",
                                   ip=ip))
                return
            self.ui.check(group, "ssh", OK, text("check.ssh", "root logs in over SSH at {ip}", ip=ip))
            kernel, *version = res.stdout.split()
            self.ui.check(group, "system", INFO, text("check.kernel_version", "Harmony-NG {version}, Linux {kernel}",
                                                      version=version[0], kernel=kernel) if version else
                          text("check.kernel", "Linux {kernel}", kernel=kernel))
            self.space(group, device)
            if group == HUB:
                self.updates(device)
                self.plugins(device)
            self.speed(group, ip, device)
        finally:
            device.session.close()

    def ask(self, group: str, device: install_kernel6.Hub, command: str,
            timeout: int = 30) -> subprocess.CompletedProcess[str]:
        self.ui.debug("ssh", f"$ {command}")
        try:
            res = device.session.run(command, timeout=timeout)
        except subprocess.TimeoutExpired:
            res = subprocess.CompletedProcess(command, 255, "", f"timed out after {timeout} s")
        self.ui.debug(group, (res.stdout + res.stderr).strip() or f"(exit status {res.returncode})")
        return res

    def space(self, group: str, device: install_kernel6.Hub) -> None:
        for folder, free in free_space(self.ask(group, device, SPACE.format(more="/cache" if group == HUB else "")).stdout):
            self.ui.check(group, f"space{folder.replace('/', '_')}", WARN if free < LOW_SPACE_KB else OK,
                          text("check.space", "{free} MB free in {folder}", free=megabytes(free), folder=folder))

    def api(self, device: install_kernel6.Hub, path: str) -> dict:
        """GET path from the Hub's own loopback, which needs no token; {} without an answer"""
        res = self.ask(HUB, device, f"wget -q -T 10 -O - {API}/{path}")
        try:
            answer = json.loads(res.stdout)
        except ValueError:
            return {}
        return answer if isinstance(answer, dict) else {}

    def updates(self, device: install_kernel6.Hub) -> None:
        status = self.api(device, "update-status")
        if not status:
            self.ui.check(HUB, "channel", INFO, text("check.no_api", "Harmony-NG's services do not answer on the Hub"))
            return
        channel = str(status.get("channel_value") or status.get("channel") or "?")
        self.ui.check(HUB, "channel", INFO, text("check.channel_update", "Update channel {channel}: {version} is "
                                                 "available", channel=channel, version=str(status.get("remote_version")))
                      if status.get("update_available") else
                      text("check.channel", "Update channel {channel}: up to date", channel=channel))

    def plugins(self, device: install_kernel6.Hub) -> None:
        listed = self.api(device, "plugins").get("plugins")
        if not isinstance(listed, list):
            return
        plugins = [p for p in listed if isinstance(p, dict)]
        stale = [str(p.get("name") or p.get("id")) for p in plugins if p.get("compatible") is False]
        self.ui.check(HUB, "plugins", WARN, text("check.plugins_stale", "Plugins built for another platform, which do "
                                                 "not start: {names}", names=", ".join(stale))) if stale else \
            self.ui.check(HUB, "plugins", OK, text("check.plugins", "Plugins that fit this system: {count}",
                                                   count=len(plugins)))

    def speed(self, group: str, ip: str, device: install_kernel6.Hub) -> None:
        self.ui.debug("ssh", f"speed test: {link_speed.SAMPLE >> 20} MB each way")
        speed = self.measure(device)
        if speed is None:
            self.ui.check(group, "speed", WARN, text("check.no_speed", "The speed test got no answer"))
            return
        self.ui.debug(group, speed.line())
        rates = {"up": round(speed.up / 1024), "down": round(speed.down / 1024)}
        # over Wi-Fi a rate says nothing about a cable
        self.ui.check(group, "speed", WARN, text("check.speed_slow", "Slow USB link: {up} KB/s up, {down} KB/s down. "
                                                 "Plug the cable into a port of the computer itself (not a hub, dock or "
                                                 "monitor), or try another data cable", **rates)) \
            if speed.slow and ip in link_speed.USB_HOSTS else \
            self.ui.check(group, "speed", OK, text("check.speed", "Link: {up} KB/s up, {down} KB/s down", **rates))


def diagnose(ui: Ui, diagnosis: Diagnosis) -> int:
    """Every check, then one result; the exit code (0 when they all ran)"""
    try:
        diagnosis.run()
    except KeyboardInterrupt:
        if ui.json:
            ui.emit({"type": "result", "status": "cancelled"})
        return 2
    if ui.json:
        ui.emit({"type": "result", "status": "ok", "diagnosed": True})
    return 0


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description="Check the way to a Harmony Hub and a screen remote; changes nothing")
    p.add_argument("--hub-ip", help="the Hub's address (default: the one on USB, else one found on the network)")
    p.add_argument("--key", "-k", help="SSH private key (default: SSH_KEY, else the newest ~/.ssh/harmony_owner_*)")
    p.add_argument("--json", action="store_true", help="JSON events on stdout (docs/INSTALL_HUB_EVENTS.md)")
    p.add_argument("--verbose", "-v", action="store_true", help="print the commands and the answers to stderr")
    args = p.parse_args(argv)
    ui = Ui(args.json, args.verbose, out=json_stdout() if args.json else None)
    return diagnose(ui, Diagnosis(ui, args.hub_ip, args.key))


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    sys.exit(main())
