#!/usr/bin/env python3
"""Install Harmony-NG on a Harmony Hub with one command.

Runs the existing tools one after the other, each as it runs on its own:
  detect   USB (standard Hub) or LAN (Pro 2400, or a Hub USB does not see); without an address the
           Hubs on the network are offered first (hub_discovery: a Harmony-NG Hub is updated over
           the network, a stock one installed at its address); a Hub whose address is known and
           that already answers over SSH is inspected, and the root is skipped. A Hub on USB that
           runs Harmony-NG goes the same way at the address of its USB network (192.168.7.1), else
           at the Wi-Fi address it reports over USB
  wifi     the Wi-Fi settings the USB root tool sends (asked here, never on the command line)
  root     tools/root_hub_usb.py, or tools/root_hub_lan.py <ip> --no-shell; for a Harmony-NG Hub on
           USB whose root does not log in yet, tools/set_wifi_usb.py --ssh-key <pubkey>
  backup   the stock backup of /cache and /data, checked (the root tools take it; --backup-only
           when it is missing). Nothing more is written to the Hub before this step is done.
  kernel6  tools/install_kernel6.py <ip> --no-deploy --yes (required on the stock kernel); with --uboot-ng
           (opt-in) also U-Boot-NG, the USB recovery bootloader (Harmony Hub only)
  deploy   deploy_hub.py <ip> --skip-kernel-check (the kernel6 step compared the system already)
  verify   hub_daemon runs and the web UI answers

With --json, stdout carries the events of docs/INSTALL_HUB_EVENTS.md (one JSON object per line),
prompts are answered on stdin, and everything else goes to stderr. The tools' own questions become
prompts too (QUESTIONS). Every text for the user stays English and carries a message key and its
params (Text), by which the window shows it in its own language.

Usage:
    python tools/install_hub.py
    python tools/install_hub.py --discover                # list the Hubs on the network, change nothing
    python tools/install_hub.py --hub-ip 192.168.1.50
    python tools/install_hub.py --wifi-ssid "MyNetwork"   # asks for the Wi-Fi password
"""

from __future__ import annotations

import argparse
import importlib.util
import ipaddress
import json
import os
import pathlib
import re
import shlex
import shutil  # noqa: F401  (install_core.setup_error looks the OpenSSH client up with it)
import subprocess
import sys
import time
import urllib.error
import urllib.request
from collections.abc import Sequence
from typing import Any

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import backup_skip  # noqa: E402
import hub_discovery  # noqa: E402
import install_kernel6  # noqa: E402
import root_hub_usb  # noqa: E402
import set_wifi_usb  # noqa: E402
import ssh_hostkeys  # noqa: E402
from install_core import (  # noqa: E402,F401  (clip, json_stdout, redact, REPLY_LIMIT: install_hub's as before)
    FIRMWARE_QUESTION, REPLY_LIMIT, STOP_WAIT, TOOL_CONFIRM, WINDOWS, Cancelled, StepFailed, Text, ToolSteps, clip,
    dated_backups, earlier_backup, json_stdout, new_backup, redact, setup_error, stop_result, text)
import install_core  # noqa: E402

STEPS = ("detect", "wifi", "root", "backup", "kernel6", "deploy", "verify")
WEB_UI_PORT = 8089
# The Hub's plugin API on its loopback, where root's requests need no token (http_auth.c)
PLUGIN_API = "http://127.0.0.1:8089/api/plugins"
# How long the installer waits for one plugin update on the Hub (s)
PLUGIN_PULL_WAIT = 300
USB_NETWORK_WAIT = 20   # seconds this computer has to set up the Hub's USB network (the Hub's DHCP answer)
# the kernel, Harmony-NG on the stock kernel (root_hub_usb's check) and the partitions, in one call
PROBE = root_hub_usb.HUB_STOCK_CHECK + "; cat /proc/mtd"

# The tools' questions, as they wait for an answer on stdin: (the line, prompt id, kind, --yes answer;
# None: asked all the same, message key; its named groups are the key's parameters). With --json each
# becomes a prompt and its answer goes to the tool. A key here is never one of a text() call: the
# tool's English is its own. A new tool question: add its pattern and key here (and to the window's
# texts); test_each_tool_question_gets_its_prompt_id fails until it is listed.
QUESTIONS = (
    FIRMWARE_QUESTION,
    (r"Build (?P<file>\S*icons\S*) now .*\? \[Y/n\] $", "icons", "confirm", True, "prompt.icons"),
    (r"SSID cannot be empty\. Enter Wi-Fi SSID: $", "wifi_ssid", "text", None, "prompt.wifi_ssid_empty"),
    (r"Enter Wi-Fi SSID(?: \(2\.4 GHz\))?: $", "wifi_ssid", "text", None, "prompt.root_wifi_ssid"),
    (r"Enter Wi-Fi password for '(?P<ssid>.*)': $", "wifi_password", "secret", None,
     "prompt.root_wifi_password"),
    (r"Enter fallback Wi-Fi SSID .*: $", "fallback_wifi_ssid", "text", None, "prompt.fallback_wifi_ssid"),
    (r"Enter fallback Wi-Fi password .*: $", "fallback_wifi_password", "secret", None, "prompt.fallback_wifi_password"),
    TOOL_CONFIRM,
)


class Ui(install_core.Ui):
    def found(self, hubs: list[hub_discovery.FoundHub]) -> None:
        """The Hubs on the network, as --discover lists them: a hub event each with --json"""
        if not self.json:
            self.human("\n".join(map(hub_discovery.describe, hubs)) or "No Hub answered on the network.")
            return
        for hub in hubs:
            self.emit({"type": "hub", "kind": hub.kind, "address": hub.address, "name": hub.name,
                       **({"version": hub.version} if hub.version else {})})

    def result(self, status: str, hub: dict[str, str] | None = None, backup: str | None = None,
               rollback: str | None = None, error: dict[str, Any] | None = None) -> None:
        """error: step, code, message and hint (Text or str); rollback "none" when the stock backup was
        skipped and none is on this computer"""
        self.finish(status, {"hub": hub, "backup": backup, "rollback": rollback}, error,
                    lambda: f"Harmony-NG is installed. Web UI: {hub['web_ui']}" + (
                        " No stock backup of this Hub exists: there is no way back to Logitech's firmware."
                        if rollback == "none" else ""))


# deploy_hub.py keep_migration_report(): the stock commands the import left out
STOCK_LEFT_OUT_LINE = "[!] Stock commands left out: "
STOCK_BACKUP = "stock_hub_backup"   # stock_hub_backup_<date>.tar, from the root tools
# a stock backup taken before (the one restore_stock.py takes first)
EARLIER_BACKUPS = ("stock_hub_backup_latest.tar", "stock_hub_backup_*.tar", "golden_hub_backup*.tar")


class Installer(ToolSteps):
    """The steps, in order. run_tool, ssh, web_ui_answers, find_hubs, ng_hub, usb_status and
    ssh_port_answers are the only ways out (tests replace them)."""

    STEPS = STEPS
    QUESTIONS = QUESTIONS
    REPLY_SOURCE = "hub"

    def __init__(self, ui: Ui, args: argparse.Namespace):
        super().__init__(ui)
        self.args = args
        self.ip: str | None = args.hub_ip
        self.own_key = args.key or os.environ.get("SSH_KEY")   # the root tools authorize its .pub
        self.key = install_kernel6.find_key(args.key)
        self.method = ""                 # usb, lan, ssh (the Hub already answers over SSH), or usb_ng (a
        #                                  Harmony-NG Hub on USB whose root does not log in yet)
        self.mode = ""                   # install_kernel6's STOCK, OLD_LAYOUT or CURRENT once SSH answers
        self.not_stock = None            # why a stock-kernel Hub is no longer stock (Harmony-NG 3.x)
        self.wifi_ssid = args.wifi_ssid
        self.wifi_pass: str | None = None
        self.folder = root_hub_usb.backup_folder()
        self.backups_before = dated_backups(self.folder, STOCK_BACKUP)
        self.backup: pathlib.Path | None = None
        self.rollback: str | None = None   # "none": the stock backup was skipped (--no-backup), and none is here
        self.kernel_write = False        # install_kernel6.py has started: a stop there must not restart

    # read at each stop: this module's limits
    @property
    def stop_wait(self) -> float:
        return STOP_WAIT

    @property
    def windows(self) -> bool:
        return WINDOWS

    # ---- a tool that ended badly ----------------------------------------------------------
    def killed(self, script: pathlib.Path) -> Text:
        """A killed deploy_hub.py had no time for its cleanup: the Hub's services are started again"""
        name = script.name
        if name != "deploy_hub.py":
            return super().killed(script)
        if self.restart_services(script):
            return text("stop.killed_restarted", "{tool} was killed in the middle of its step; the "
                        "Hub's services were started again", tool=name)
        return text("stop.killed_not_restarted", "{tool} was killed in the middle of its step; the "
                    "Hub's services could not be started again: run /data/harmony/init.sh start "
                    "on {ip}", tool=name, ip=self.ip)

    def timed_out(self, name: str) -> Text:
        return text("stop.timeout", "{tool} did not end its step within {seconds} s and was killed: "
                    "the Hub may be half done", tool=name, seconds=STOP_WAIT)

    def killed_half(self, name: str) -> Text:
        return text("stop.killed_half", "{tool} was killed in the middle of its step: the Hub may be "
                    "half done", tool=name)

    def restart_services(self, deploy: pathlib.Path) -> bool:
        """Whether the Hub's services started again with the deploy's own command (the deploy was killed
        before its cleanup could do it)"""
        spec = importlib.util.spec_from_file_location("deploy_hub", deploy)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return self.ssh(module.HubDeployer.RESTART_CMD).returncode == 0

    def ssh_command(self, command: str) -> list[str]:
        """install_kernel6's ssh options (the shared host key policy included)"""
        return install_kernel6.Hub(self.ip, self.key)._cmd(command)

    def web_ui_answers(self) -> bool:
        url = f"http://{self.ip}:{WEB_UI_PORT}/app/"
        self.ui.debug("http", f"GET {url}")
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        try:
            with opener.open(url, timeout=10) as resp:   # an error status raises HTTPError
                self.ui.debug("hub", f"HTTP {resp.status}")
                return True
        except urllib.error.HTTPError as e:
            with e:
                self.ui.debug("hub", f"HTTP {e.code}")
            return False
        except (urllib.error.URLError, OSError) as e:
            self.ui.debug("hub", str(e))
            return False

    def find_hubs(self) -> list[hub_discovery.FoundHub]:
        self.ui.debug("lan", f"mDNS {hub_discovery.SERVICE}, SSDP {hub_discovery.SSDP_URN}")
        hubs = hub_discovery.discover()
        self.ui.debug("hub", "\n".join(map(hub_discovery.describe, hubs)) or "(no answer)")
        return hubs

    def ng_hub(self) -> hub_discovery.FoundHub | None:
        """The Harmony-NG Hub at self.ip (asked over mDNS), or None"""
        self.ui.debug("lan", f"mDNS {hub_discovery.SERVICE} at {self.ip}")
        hub = hub_discovery.ng_hub_at(self.ip)
        self.ui.debug("hub", hub_discovery.describe(hub) if hub else "(no answer)")
        return hub

    def usb_status(self) -> dict[str, str]:
        """The Wi-Fi status of the Hub on USB, read over USB HID as set_wifi_usb.py reads it; {} when no
        Hub answers there"""
        self.ui.debug("usb", "read /sys/wifi/connect")
        try:
            hid = set_wifi_usb.connect()
        except set_wifi_usb.UsbAccessError as e:
            self.ui.debug("usb", str(e))
            return {}
        if hid is None:
            self.ui.debug("usb", "no Hub on USB")
            return {}
        current: set_wifi_usb.HarmonyHid | None = hid
        try:
            current, status = set_wifi_usb.read_status(hid)
        finally:
            if current is not None:
                current.close()
        self.ui.debug("hub", ", ".join(f"{k}={v}" for k, v in status.items() if k != "password") or "(no answer)")
        return status

    def ssh_port_answers(self, ip: str, wait: float) -> bool:
        """Whether the SSH port of ip answers within wait seconds"""
        self.ui.debug("ssh", f"connect {ip}:22")
        deadline = time.monotonic() + wait
        while not root_hub_usb.check_tcp_port(ip, 22):
            if time.monotonic() >= deadline:
                self.ui.debug("hub", f"{ip}:22 does not answer")
                return False
            time.sleep(1)
        return True

    # ---- Hub state ------------------------------------------------------------------------
    def probe(self) -> bool:
        """Whether root logs in over SSH; sets self.mode and self.not_stock. A changed host key stops
        until the user decides."""
        while True:
            res = self.ssh(PROBE)
            if res.returncode == 0:
                break
            if not ssh_hostkeys.is_host_key_failure(res.stderr):
                return False
            if not self.ui.prompt("host_key", "confirm",
                                  text("prompt.host_key", "The SSH host key of {ip} changed (Hub rooted again, reset "
                                       "or replaced?). Forget the old key and trust the new one?", ip=self.ip),
                                  default=False, when_yes=None):
                raise StepFailed("host_key_changed", text("error.host_key_changed", "The SSH host key of {ip} changed.",
                                                          ip=self.ip),
                                 self.ui.pick(f"Check that {self.ip} is your Hub, then {self.run_again()} and accept "
                                              "the new key (or forget it with tools/backup_hub.py --reset-host-key).",
                                              text("hint.host_key_changed", "Check that {ip} is your Hub, then run "
                                                   "the install again and accept the new key.", ip=self.ip)))
            ssh_hostkeys.reset_host(self.ip)
        rel = (res.stdout.split() or ["(none)"])[0]
        try:
            self.mode = install_kernel6.detect_mode(rel, res.stdout)
        except SystemExit:
            raise StepFailed("unknown_kernel", text("error.unknown_kernel", "{ip} runs kernel {release}: not a "
                                                    "Harmony Hub.", ip=self.ip, release=rel),
                             self.ui.pick("Check the address (--hub-ip).",
                                          text("hint.check_address", "Check the Hub's address."))) from None
        self.not_stock = root_hub_usb.hub_not_stock_reason(res.stdout) if self.stock else None
        return True

    @property
    def stock(self) -> bool:
        return self.mode == install_kernel6.STOCK

    @property
    def rooted_earlier(self) -> bool:
        """Whether root SSH was set up before this run (on stock, by an earlier root)"""
        return self.method in ("ssh", "usb_ng")

    def usb_ng_address(self) -> str | None:
        """Where SSH reaches the Hub on USB when it runs Harmony-NG: its USB network (Linux 6.18), else
        the Wi-Fi address it reports over USB (Harmony-NG 3.x has no USB network). None when the Hub on
        USB is not Harmony-NG or does not answer: the root tool takes it, as for a stock Hub."""
        status = self.usb_status()
        if not root_hub_usb.runs_harmony_ng(status):
            return None
        usb = root_hub_usb.USB_NETWORK_HUB
        if self.ssh_port_answers(usb, USB_NETWORK_WAIT):
            return usb
        wifi = root_hub_usb.usb_wifi_address(status)
        if wifi and self.ssh_port_answers(wifi, 0):
            return wifi
        replug = ("Unplug the USB cable, plug it in again and wait a minute: this computer must set up a network "
                  "adapter for the Hub (address 192.168.7.2). Then ")
        raise StepFailed("usb_network", text("error.usb_network", "The Hub on USB runs Harmony-NG, but SSH answers "
                                             "neither on its USB network ({ip}) nor over Wi-Fi.", ip=usb),
                         self.ui.pick(replug + f"{self.run_again()}, or give its Wi-Fi address with --hub-ip.",
                                      text("hint.usb_network", replug + "run the install again.")))

    def command(self) -> str:
        """install_hub.py with the address once it is known: a new run cannot inspect a Hub on USB
        without it (with --json the window adds it itself, from result.hub)"""
        return f"install_hub.py{f' --hub-ip {self.ip}' if self.ip else ''}"

    def run_again(self) -> str:
        """How a plain-text hint says to run again (with --json the hints say "run the install again")"""
        return f"run {self.command()} again"

    def rerun_hint(self) -> str | Text:
        if self.kernel_write and self.current == "kernel6":
            return self.ui.pick(f"Read the last lines of install_kernel6.py: when it says the kernel write failed, do "
                                f"not restart the Hub and {self.run_again()} at once.",
                                text("hint.kernel_write", "Read the last lines of the log: when it says the kernel "
                                     "write failed, do not restart the Hub and run the install again at once."))
        if self.ip:
            return self.ui.pick(f"{self.run_again().capitalize()}: it checks the Hub and skips the steps already done.",
                                text("hint.resume", "Run the install again: it checks the Hub and skips the steps "
                                     "already done."))
        return self.ui.pick(f"{self.run_again().capitalize()}.", text("hint.run_again", "Run the install again."))

    def password_stdin(self) -> list[str]:
        """--json has no console: a tool asks its passwords on stdin, where the answers go"""
        return ["--password-stdin"] if self.ui.json else []

    def pubkey(self) -> list[str]:
        """--pubkey for the root tools when a key was chosen (--key, SSH_KEY): they authorize it"""
        return ["--pubkey", f"{self.own_key}.pub"] if self.own_key else []

    # ---- steps ----------------------------------------------------------------------------
    def need_ip(self) -> str:
        if not self.ip:
            self.ip = self.ui.prompt("hub_ip", "text",
                                     text("prompt.hub_ip", "The Hub's IP address on your network")).strip()
            if not self.ip:
                raise StepFailed("no_address", text("error.no_address", "No Hub address was given."),
                                 self.ui.pick("Give it with --hub-ip.",
                                              text("hint.enter_address", "Enter the Hub's address.")))
        return self.ip

    def choose_method(self, found: Sequence[hub_discovery.FoundHub] = ()) -> str:
        """usb or lan, or "" with self.ip set when the user picks one of the Hubs found. A Harmony-NG
        Hub is the answer offered only when it is the one Hub that answered: with another Hub there
        (a stock one to root over USB, say), Enter keeps meaning USB."""
        hubs = {f"hub:{hub.address}": hub for hub in found}
        only = next(iter(hubs), None) if len(hubs) == 1 else None
        choices = [self.ui.choice(value, text("prompt.method_update", "Update {name} at {address} over the network "
                                              "(Harmony-NG)", name=hub.name, address=hub.address)
                                  if hub.kind == hub_discovery.NG else
                                  text("prompt.method_install", "Install on {name} at {address} (stock firmware)",
                                       name=hub.name, address=hub.address)) for value, hub in hubs.items()]
        self.method = self.args.method or self.ui.prompt(
            "method", "choice", text("prompt.method", "How is the Hub connected?"),
            default=only if only and hubs[only].kind == hub_discovery.NG else "usb",
            choices=[*choices, self.ui.choice("usb", text("prompt.method_usb", "USB cable (Harmony Hub)")),
                     self.ui.choice("lan", text("prompt.method_lan", "Network only (Harmony Pro 2400, or a Hub "
                                                "USB does not see)"))])
        if self.method in hubs:
            self.ip, self.method = hubs[self.method].address, ""
        return self.method

    def step_detect(self) -> None:
        self.ui.step("detect", "start", text("detect.looking", "Looking for the Hub"))
        found: list[hub_discovery.FoundHub] = []
        if not self.ip and not self.args.method:
            self.ui.step("detect", "progress", text("detect.searching", "Looking for Hubs on the network"))
            found = self.find_hubs()
        if not self.ip and self.choose_method(found) == "lan":
            self.need_ip()
        if self.ip and self.probe():
            self.detected_ssh()
            return
        if self.ip and (hub := self.ng_hub()):   # the root tools refuse a Harmony-NG Hub: no other way in
            raise StepFailed("ng_no_ssh", text("error.ng_no_ssh", "{name} at {ip} runs Harmony-NG, but root does not "
                                               "log in over SSH from this computer.", name=hub.name, ip=self.ip),
                             self.ui.pick(f"Run {self.command()} on the computer that installed Harmony-NG on this "
                                          "Hub, or give its SSH key with --key. If the Hub has just restarted, wait a "
                                          "minute and try again.",
                                          text("hint.ng_no_ssh", "Run the install on the computer that installed "
                                               "Harmony-NG on this Hub: it has the Hub's SSH key. If the Hub has just "
                                               "restarted, wait a minute and try again.")))
        if not self.method:
            self.choose_method()
        if self.method == "lan":
            self.ui.step("detect", "done", text("detect.lan", "Hub on the network at {ip} (not rooted yet)", ip=self.ip))
        elif usb_ip := self.usb_ng_address():
            self.ip = usb_ip
            if self.probe():
                self.detected_ssh()
                return
            self.method = "usb_ng"
            self.ui.step("detect", "done", text("detect.usb_ng", "Hub on USB runs Harmony-NG; root does not log in "
                                                "over SSH at {ip} yet", ip=self.ip))
        else:
            self.ui.step("detect", "done", text("detect.usb", "Hub on USB (the root tool finds it)"))

    def detected_ssh(self) -> None:
        self.method = "ssh"
        self.ui.step("detect", "done",
                     text("detect.ssh_system", "Hub at {ip} answers over SSH (Linux 6.18 system)", ip=self.ip)
                     if not self.stock else
                     text("detect.ssh_ng3", "Hub at {ip} answers over SSH (stock kernel, Harmony-NG 3.x)",
                          ip=self.ip) if self.not_stock else
                     text("detect.ssh_rooted", "Hub at {ip} answers over SSH (stock system, rooted)", ip=self.ip))

    def step_wifi(self) -> None:
        if self.method != "usb":
            self.ui.step("wifi", "skipped", text("wifi.rooted", "Already rooted") if self.method == "ssh" else
                         text("wifi.harmony_ng", "Harmony-NG already runs on the Hub") if self.method == "usb_ng" else
                         text("wifi.on_network", "The Hub is already on the network"))
            return
        self.ui.step("wifi", "start", text("wifi.settings", "Wi-Fi settings"))
        if not self.wifi_ssid and self.ui.prompt(
                "wifi_setup", "confirm", text("prompt.wifi_setup", "Set the Hub's Wi-Fi now? (No: it is already on "
                                              "your 2.4 GHz network)"),
                default=False, when_yes=False):
            self.wifi_ssid = self.ui.prompt("wifi_ssid", "text",
                                            text("prompt.wifi_ssid", "Wi-Fi network name (2.4 GHz)")).strip()
        if not self.wifi_ssid:
            self.ui.step("wifi", "skipped", text("wifi.kept", "The Hub keeps its Wi-Fi (the root tool checks that it "
                                                 "is connected)"))
            return
        self.wifi_pass = self.ui.prompt("wifi_password", "secret",
                                        text("prompt.wifi_password", "Wi-Fi password for '{ssid}'", ssid=self.wifi_ssid))
        self.ui.secrets.append(self.wifi_pass)
        self.ui.step("wifi", "done", text("wifi.set", "The root step sends the settings for '{ssid}' over USB",
                                          ssid=self.wifi_ssid))

    def step_root(self) -> None:
        if self.method == "ssh":
            self.ui.step("root", "skipped", text("root.ssh_works", "Root SSH already works"))
            return
        if self.method == "usb_ng":
            self.ui.step("root", "start", text("root.usb_key", "Installing your SSH key over USB"))
            self.install_usb_key()
            if not self.probe():
                raise StepFailed("no_ssh", text("error.no_ssh_usb_key", "The SSH key was installed over USB, but root "
                                                "does not log in over SSH at {ip}.", ip=self.ip))
        else:
            self.root()
        self.ui.step("root", "done", text("root.done", "Root SSH works at {ip}", ip=self.ip))

    def root(self) -> None:
        """Root a stock Hub with the root tool of its method; root logs in over SSH afterwards"""
        self.ui.step("root", "start", text("root.rooting", "Rooting the Hub (SSH access, stock backup)"))
        if self.method == "usb":
            argv = [*(["--hub-ip", self.ip] if self.ip else []), *(["--wifi-ssid", self.wifi_ssid] if self.wifi_ssid else []),
                    *self.pubkey(), *(["--skip-fw-check"] if self.args.skip_fw_check else []), *self.password_stdin()]
            env = {root_hub_usb.WIFI_PASS_ENV: self.wifi_pass} if self.wifi_pass is not None else None
            rc, out = self.run_tool(HERE / "root_hub_usb.py", [*argv, *self.backup_args()], env)
        else:
            rc, out = self.run_tool(HERE / "root_hub_lan.py", [self.ip, "--no-shell", *self.pubkey(), *self.backup_args()])
        self.read_skip(out)
        if rc != 0:
            raise StepFailed("root_failed", text("error.root_failed", "The root tool stopped (exit status {status}); "
                                                 "see its output.", status=rc),
                             self.ui.pick(f"Fix the cause it names, then {self.run_again()}.",
                                          text("hint.root_failed", "Fix the cause it names, then run the install "
                                               "again.")))
        found = re.findall(r"root@(\d{1,3}(?:\.\d{1,3}){3})", out)
        self.ip = found[-1] if found else self.ip
        self.need_ip()
        self.key = self.key or install_kernel6.find_key(None)   # the key the root tool just made
        if not self.probe():
            raise StepFailed("no_ssh", text("error.no_ssh", "The Hub was rooted, but root does not log in over SSH at "
                                            "{ip}.", ip=self.ip),
                             self.ui.pick(f"Check that {self.ip} is the Hub's address, then {self.run_again()}.",
                                          text("hint.no_ssh", "Check that {ip} is the Hub's address, then run the "
                                               "install again.", ip=self.ip)))

    def backup_args(self) -> list[str]:
        """--no-backup for the root tools, which ask first (tools/backup_skip.py)"""
        return [*(["--no-backup"] if self.args.no_backup else []),
                *(["--no-backup-without-rollback"] if self.args.no_backup_without_rollback else [])]

    def read_skip(self, out: str) -> None:
        """A root tool's output: whether it went without the stock backup"""
        if backup_skip.SKIPPED_NONE in out.splitlines():
            self.rollback = "none"

    def install_usb_key(self) -> None:
        """Install the chosen key (--key, SSH_KEY, else the newest owner key, made when there is none) over
        USB with set_wifi_usb.py, which the Hub takes when it has no key yet; ssh then logs in with it"""
        try:
            pub, _ = root_hub_usb.resolve_ssh_key(f"{self.own_key}.pub" if self.own_key else None)
        except (OSError, ValueError, subprocess.CalledProcessError) as e:
            raise StepFailed("ssh_key", text("error.ssh_key", "No SSH key to install over USB: {error}", error=e),
                             self.ui.pick(f"Give an Ed25519 key with --key, then {self.run_again()}.",
                                          text("hint.ssh_key", "Fix the key it names, then run the install "
                                               "again."))) from None
        rc, _ = self.run_tool(HERE / "set_wifi_usb.py", ["--ssh-key", str(pub)])
        if rc != 0:
            raise StepFailed("usb_key_failed", text("error.usb_key_failed", "The Hub took no SSH key over USB (exit "
                                                    "status {status}); see its output.", status=rc),
                             self.ui.pick(f"When it says the Hub has a key already, or the Hub runs Harmony-NG 3.x "
                                          f"(which takes no key over USB), {self.run_again()} with the key the Hub was "
                                          "rooted with (--key <private key>).",
                                          text("hint.usb_key_failed", "When the log says the Hub has a key already, "
                                               "or the Hub runs Harmony-NG 3.x (which takes no key over USB), copy "
                                               "the key the Hub was rooted with (the harmony_owner_ files in the .ssh "
                                               "folder of the computer that rooted it) to this computer's .ssh "
                                               "folder, then run the install again.")))
        self.key = str(root_hub_usb.private_key_path(pub))

    def step_backup(self) -> None:
        earlier = earlier_backup(self.folder, EARLIER_BACKUPS)
        if not self.stock or self.not_stock:
            if not earlier:
                self.ui.log("warn", f"No stock backup in {self.folder}: a return to stock needs the one taken at "
                                    "the first install.")
            # a stock kernel that is not stock any more has Harmony-NG 3.x in /data (detect_mode: 2.6.31 only)
            self.ui.step("backup", "skipped",
                         text("backup.ng3", "The Hub is no longer stock: {reason}", reason=self.not_stock)
                         if self.not_stock else
                         text("backup.system", "The Hub is no longer stock: it runs the Linux 6.18 system"))
            return
        if self.rooted_earlier and earlier:   # a backup now may not be stock any more
            self.backup = earlier
            self.ui.log("warn", f"Rooted earlier: no new stock backup; the one kept is {earlier}")
            self.ui.step("backup", "skipped", text("backup.earlier", "Taken before: {path}", path=earlier))
            return
        self.ui.step("backup", "start", text("backup.saving", "Stock backup of /cache and /data"))
        self.backup = new_backup(self.folder, STOCK_BACKUP, self.backups_before)
        if not self.backup and self.rollback is None:
            tool = ("root_hub_lan.py", [self.ip, "--backup-only"]) if self.method == "lan" else \
                   ("root_hub_usb.py", ["--backup-only", "--hub-ip", self.ip])
            self.read_skip(self.run_tool(HERE / tool[0], [*tool[1], *self.pubkey(), *self.backup_args()])[1])
            self.backup = new_backup(self.folder, STOCK_BACKUP, self.backups_before)
        if not self.backup and self.rollback == "none":
            self.ui.step("backup", "skipped", text("backup.skipped_none", "Skipped: no backup for a way back is on "
                                                   "this computer"))
            return
        if not self.backup:
            raise StepFailed("backup_failed", text("error.backup_failed", "No verified stock backup: nothing more is "
                                                   "written to the Hub."),
                             self.ui.pick(f"Fix the cause the backup names, then {self.run_again()}.",
                                          text("hint.backup_failed", "Fix the cause the backup names, then run the "
                                               "install again.")))
        self.ui.step("backup", "done", text("backup.saved", "Saved and checked: {path}", path=self.backup))

    def step_kernel6(self) -> None:
        if self.args.no_kernel6:
            if self.stock:
                raise StepFailed("kernel6_required", text("error.kernel6_required", "This Harmony-NG needs the Linux "
                                                          "6.18 system; the Hub runs the stock kernel."),
                                 self.ui.pick(f"Run {self.command()} again without --no-kernel6.",
                                              text("hint.kernel6_required", "Run the install again with the Linux "
                                                   "6.18 system.")))
            self.ui.step("kernel6", "skipped", text("kernel6.kept", "--no-kernel6: the Hub keeps its 6.18 system"))
            return
        battery = ("Is the Hub powered from a battery-backed source (power bank, laptop)? A power cut while the "
                   "kernel is written can brick it.")
        note = install_kernel6.cache_note(self.mode)   # what goes from /cache, by what the Hub runs
        label = (text("prompt.battery_stock", battery + " {note}", note=note) if self.mode == install_kernel6.STOCK
                 else text("prompt.battery_old_layout", battery + " {note}", note=note)
                 if self.mode == install_kernel6.OLD_LAYOUT else text("prompt.battery", battery))
        if not self.ui.prompt("battery", "confirm", label, default=False):
            raise Cancelled("battery")
        self.ui.step("kernel6", "start", text("kernel6.switching", "Switching to the Linux 6.18 system") if self.stock
                     else text("kernel6.updating", "Updating the Linux 6.18 system"))
        self.kernel_write = True
        rc, out = self.run_tool(HERE / "install_kernel6.py",
                                [self.ip, "--no-deploy", "--yes", *(["--uboot-ng"] if self.args.uboot_ng else []),
                                 *(["--key", self.key] if self.key else [])])
        if rc != 0:
            raise StepFailed("kernel6_failed", text("error.kernel6_failed", "install_kernel6.py stopped (exit status "
                                                    "{status}); see its output.", status=rc))
        relocated = _relocated_ip(out)
        old_ip = self.ip
        if relocated:
            self.ui.log("info", f"Hub moved from {old_ip} to {relocated} after the Linux 6.18 reboot.")
            self.ip = relocated
        self.mode = install_kernel6.CURRENT
        if self.args.uboot_ng and "U-Boot-NG was not installed" in out:
            # optional: refused with nothing written (a Hub Pro 2400, no room, a staged update); the
            # deploy goes on
            self.ui.log("warn", "U-Boot-NG was not installed (nothing written); see the output above.")
            self.ui.step("kernel6", "done", text("kernel6.uboot_ng_refused", "The Hub runs the Linux 6.18 system; "
                                                 "USB recovery (U-Boot-NG) was not installed, nothing was written"))
        elif self.args.uboot_ng and "=== U-Boot-NG" in out:   # written even when kernel and root were current
            self.ui.step("kernel6", "done", text("kernel6.uboot_ng", "The Hub runs the Linux 6.18 system, with USB "
                                                 "recovery (U-Boot-NG)"))
        elif "nothing to write" in out:
            self.ui.step("kernel6", "skipped", text("kernel6.unchanged", "The Hub already holds this kernel and root "
                                                    "file system"))
        elif relocated:
            self.ui.step("kernel6", "done", text("kernel6.moved", "The Hub runs the Linux 6.18 system (moved from "
                                                 "{old} to {new})", old=old_ip, new=relocated))
        else:
            self.ui.step("kernel6", "done", text("kernel6.done", "The Hub runs the Linux 6.18 system"))

    def step_deploy(self) -> None:
        self.ui.step("deploy", "start", text("deploy.deploying", "Deploying Harmony-NG"))
        tool = install_kernel6.find_deploy_tool()
        if not tool:
            raise StepFailed("deploy_missing", text("error.deploy_missing", "deploy_hub.py was not found next to the "
                                                    "tools."),
                             self.ui.pick(f"Run {self.command()} from the release bundle or the repository.",
                                          text("hint.deploy_missing", "Use the installer of a complete release "
                                               "bundle.")))
        rc, out = self.run_tool(tool, [self.ip, "--skip-kernel-check", *(["--key", self.key] if self.key else []),
                                       *(["--start-fresh"] if self.args.start_fresh else []), *self.password_stdin()])
        # the stock commands the import left out, and where the deploy kept their list: a warning
        # of its own, not only a line of the deploy's output (a debug line with --json)
        for line in out.splitlines():
            if line.startswith(STOCK_LEFT_OUT_LINE):
                self.ui.log("warn", line.removeprefix("[!] "))
        if rc != 0:
            raise StepFailed("deploy_failed", text("error.deploy_failed", "deploy_hub.py stopped (exit status "
                                                   "{status}); see its output.", status=rc))
        self.ui.step("deploy", "done", text("deploy.done", "Harmony-NG deployed"))

    def _probe_moved_hub(self, candidate_ip: str, pinned_keys: list[str]) -> str | None:
        """Verify candidate_ip matches the pinned SSH host key (strictly via a temporary
        known_hosts file) and runs hub_daemon. Returns pidof output or None."""
        pin_file = ssh_hostkeys.write_temp_known_hosts(candidate_ip, pinned_keys)
        try:
            key_file = self.key or install_kernel6.find_key(self.args.key)
            cmd = ssh_hostkeys.pinned_probe_command(
                candidate_ip, pin_file, key_file=key_file, command="pidof hub_daemon", timeout=5,
            )
            try:
                res = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=15)
            except (subprocess.TimeoutExpired, OSError):
                return None
            if res.returncode == 0 and res.stdout.strip():
                return res.stdout.strip()
            return None
        finally:
            try:
                pin_file.unlink()
            except OSError:
                pass

    def _relocate_after_deploy(self) -> str | None:
        """When the Hub changes DHCP address after deploy_hub.py starts network_manager.sh,
        rediscover it via mDNS and verify its pinned SSH host key strictly before updating self.ip."""
        if not self.ip:
            return None
        pinned = ssh_hostkeys.pinned_keys_for_host(self.ip)
        if not pinned:
            return None
        nearby = set(ssh_hostkeys.nearby_lan_ips(self.ip))
        if not nearby:
            return None
        old_ip = self.ip
        for hub in self.find_hubs():
            if hub.kind != hub_discovery.NG or hub.address not in nearby:
                continue
            moved_pid = self._probe_moved_hub(hub.address, pinned)
            if moved_pid:
                ssh_hostkeys.record_pinned_keys(hub.address, pinned)
                self.ip = hub.address
                self.ui.step("verify", "progress", text(
                    "verify.moved", "The Hub moved from {old} to {new} after deployment",
                    old=old_ip, new=self.ip,
                ))
                return moved_pid
        return None

    def step_verify(self) -> None:
        self.ui.step("verify", "start", text("verify.checking", "Checking the services and the web UI"))
        res = self.ssh("pidof hub_daemon")
        pid_out = res.stdout.strip()
        if res.returncode == 255:
            moved_pid = self._relocate_after_deploy()
            if not moved_pid:
                raise StepFailed("verify_failed", text("error.verify_ssh", "SSH to {ip} failed: the services could not be "
                                                       "checked.", ip=self.ip),
                                 text("hint.verify_ssh", "Wait for the Hub to come back, then open the web UI in a "
                                      "browser."))
            pid_out = moved_pid
        if not pid_out:
            raise StepFailed("verify_failed", text("error.verify_daemon", "hub_daemon is not running."),
                             text("hint.verify_daemon", "Check /tmp/harmony-init.log on the Hub."))
        if not self.web_ui_answers():
            raise StepFailed("verify_failed", text("error.verify_web", "The web UI does not answer on {ip}:{port}.",
                                                   ip=self.ip, port=WEB_UI_PORT),
                             text("hint.verify_web", "Wait a minute and open it in a browser; check "
                                  "/tmp/harmony-init.log on the Hub."))
        left = self.update_plugins()
        if left is None:
            self.ui.step("verify", "done", text("verify.done_plugins_unchecked", "Services run and the web UI "
                                                "answers. The plugins could not be checked: look in Settings, "
                                                "Plugins."))
            return
        if left:
            self.ui.step("verify", "done", text("verify.done_plugins", "Services run and the web UI answers. Update "
                                                "these plugins in Settings, Plugins: {names}", names=", ".join(left)))
            return
        self.ui.step("verify", "done", text("verify.done", "Services run and the web UI answers"))

    def installed_plugins(self) -> list[dict] | None:
        """GET /api/plugins on the Hub's loopback: its plugins, or None when the list could not be read"""
        res = self.ssh(f"wget -q -T 10 -O - {PLUGIN_API}")
        if res.returncode != 0:
            return None
        try:
            plugins = json.loads(res.stdout).get("plugins")
        except (ValueError, AttributeError):
            return None
        return [p for p in plugins if isinstance(p, dict)] if isinstance(plugins, list) else None

    def update_plugins(self) -> list[str] | None:
        """Updates the plugins the Hub does not start (compatible false in GET /api/plugins): a 4.0.0
        beta Hub's plugins are built for platform v4, and after the switch to v4-time64 none starts
        (issue #805). Each is updated in place from where it came from (POST /api/plugins/pull, as the
        web UI's Update does), which keeps its data in /data/harmony/plugin-data: never uninstalled.
        The Hub's loopback is trusted, so no token is needed. Returns the names of those the Hub
        still does not start, read from its list again after the pulls (a pull that outlasts wget may
        still finish on the Hub), or None when the list could not be read."""
        plugins = self.installed_plugins()
        if plugins is None:
            return None
        stale = [p for p in plugins if p.get("compatible") is False and isinstance(p.get("id"), str) and p["id"]]
        if not stale:
            return []
        self.ui.step("verify", "progress", text("verify.plugins", "Updating plugins for this system: {count}",
                                                count=len(stale)))
        for plugin in stale:
            body = shlex.quote(json.dumps({"id": plugin["id"]}))
            # The Hub answers when the whole pull is done: the catalog (up to 20 s a repository), the
            # archive (up to 120 s), the copy to flash and the plugin's restart
            res = self.ssh(f"wget -q -T {PLUGIN_PULL_WAIT} -O - --header 'Content-Type: application/json' "
                           f"--post-data {body} {PLUGIN_API}/pull", timeout=PLUGIN_PULL_WAIT + 30)
            if res.returncode != 0:
                self.ui.debug(self.REPLY_SOURCE, f"{plugin['id']}: the pull did not answer success")
        after = self.installed_plugins()
        if after is None:
            return None   # every wget may say yes and a plugin still not start: only the list tells
        ids = {p["id"] for p in stale}
        return [str(p.get("name") or p["id"]) for p in after
                if p.get("id") in ids and p.get("compatible") is False]


def _relocated_ip(output: str) -> str | None:
    """Return a validated private IPv4 address from a HUB_RELOCATED_IP= line, or None."""
    for line in reversed(output.splitlines()):
        stripped = line.strip()
        if stripped.startswith("HUB_RELOCATED_IP="):
            raw = stripped.split("=", 1)[1].strip()
            try:
                addr = ipaddress.IPv4Address(raw)
            except ipaddress.AddressValueError:
                return None
            if addr.is_private and not addr.is_loopback and not addr.is_link_local:
                return str(addr)
            return None
    return None


def install(ui: Ui, installer: Installer) -> int:
    """Run every step and end with one result; the exit code (0 only when installed)"""
    try:
        installer.run()
    except BaseException as e:
        status, code, message = stop_result(ui, installer, e)
        # the address once known: the window retries with --hub-ip, which a USB-rooted Hub needs
        ui.result(status, hub={"address": installer.ip} if installer.ip else None, rollback=installer.rollback,
                  error={"step": installer.current, "code": code, "message": message,
                         "hint": getattr(e, "hint", None) or installer.rerun_hint()})
        return 1 if status == "failed" else 2
    ip = installer.ip
    ui.result("ok", hub={"address": ip, "web_ui": f"http://{ip}:{WEB_UI_PORT}/app/"},
              backup=str(installer.backup) if installer.backup else None, rollback=installer.rollback)
    return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Install Harmony-NG on a Harmony Hub (root, backup, 6.18 system, deploy)")
    p.add_argument("--hub-ip", help="the Hub's LAN address (needed for a Hub on the network only)")
    p.add_argument("--method", choices=("usb", "lan"), help="how the Hub is connected (asked when not given)")
    p.add_argument("--wifi-ssid", help="Wi-Fi network to set over USB (the password is asked, never taken here)")
    p.add_argument("--key", "-k", help="SSH private key (default: SSH_KEY, else the newest ~/.ssh/harmony_owner_*)")
    p.add_argument("--no-kernel6", action="store_true", help="do not update the 6.18 system of a Hub that runs it")
    p.add_argument("--start-fresh", action="store_true",
                   help="passed to deploy_hub.py: leave out the Logitech setup already on the Hub (a second-hand "
                        "Hub's devices and activities)")
    p.add_argument("--uboot-ng", action="store_true",
                   help="passed to install_kernel6.py: also install U-Boot-NG, the USB recovery bootloader "
                        "(Harmony Hub only, opt-in)")
    p.add_argument("--skip-fw-check", action="store_true", help="no Logitech firmware check in the USB root step")
    p.add_argument("--no-backup", action="store_true",
                   help="passed to the root tools: no stock backup of the Hub; they ask first (not with --yes), as it is "
                        "the only way back to Logitech's firmware")
    backup_skip.add_options(p, skip_file=False)
    p.add_argument("--yes", "-y", action="store_true",
                   help="answer the confirmations (battery power yes, Wi-Fi kept, icons built); the host key and "
                        "firmware questions are still asked")
    p.add_argument("--discover", action="store_true",
                   help="list the Hubs on the network (Harmony-NG over mDNS, stock over SSDP) and change nothing")
    p.add_argument("--json", action="store_true", help="JSON events on stdout (docs/INSTALL_HUB_EVENTS.md)")
    p.add_argument("--verbose", "-v", action="store_true", help="print the commands and the Hub's answers to stderr")
    args = p.parse_args(argv)
    if args.uboot_ng and args.no_kernel6:
        p.error("--uboot-ng is written by the Linux 6.18 step: leave out --no-kernel6")
    return args


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.json:   # the window's answers are UTF-8 whatever the locale (a Windows code page would garble an SSID)
        sys.stdin.reconfigure(encoding="utf-8")
    ui = Ui(args.json, args.verbose, out=json_stdout() if args.json else None, assume_yes=args.yes)
    if args.discover:   # read-only, no SSH: nothing else to check
        ui.found(hub_discovery.discover())
        return 0
    hub = {"address": args.hub_ip} if args.hub_ip else None   # as in every result: the address given
    error = setup_error(ui, "install_hub.py")
    if error:
        ui.result("failed", hub=hub, error=error)
        return 1
    return install(ui, Installer(ui, args))


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    sys.exit(main())
