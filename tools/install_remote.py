#!/usr/bin/env python3
"""Install Harmony-NG on a Harmony screen remote (Elite, 950, Ultimate, Touch, Pro 2400 remote) with
one command, over its USB cable.

Runs the existing remote tools one after the other, each as it runs on its own:
  detect   what is on USB: a stock remote in USB HID mode (its model and firmware), or on its USB
           network (192.168.2.1) with its stock web service, or a remote root already logs in to over
           SSH (its kernel: stock 2.6.37 or the Linux 6.18 system); a Harmony Hub there instead stops
  network  the remote's USB network, when it is there but does not answer yet: on Windows without its
           driver, the driver is installed (setup_remote_driver.ps1, as administrator) when the user
           agrees; an adapter with only a self-assigned address (169.254.x.x: the stock kernel runs no
           DHCP server) gets a static one, on Windows by the same script, elsewhere by the command it
           names; a remote set up before #745 is restarted with the cable plugged in
  root     remote/setup_remote.py (stock remote only): root SSH, and the backup of its original files
  backup   that backup, checked (setup_remote.py --backup when it is missing, and always for a stock
           remote opened before). Nothing more is written to the remote before this step is done
  kernel6  tools/install_remote_kernel6.py: the switch to the Linux 6.18 system on the stock kernel
           (deploy_remote.py first installs the BusyBox and scripts the switch needs there), the
           update on 6.18
  deploy   remote/deploy_remote.py: remote_ui, its programs and themes
  verify   remote_ui runs, /data/remote_ui is the one of this release, and whether the remote is
           paired with a Hub

With --json, stdout carries the events of docs/INSTALL_HUB_EVENTS.md (one JSON object per line; the
remote's own section there), prompts are answered on stdin, and everything else goes to stderr. The
tools' own questions become prompts too (QUESTIONS).

Every remote answers at 192.168.2.1: for another remote, plug it in and run this again.

Usage:
    python tools/install_remote.py
    python tools/install_remote.py --skip-fw-check
    python tools/install_remote.py --usb-state      # whether a Harmony Hub is on USB, change nothing
"""

from __future__ import annotations

import argparse
import importlib.util
import pathlib
import subprocess
import sys
import time
from collections.abc import Callable
from typing import Any

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import backup_skip  # noqa: E402
import harmony_firmware  # noqa: E402
import harmony_hid  # noqa: E402
import install_core  # noqa: E402
import install_kernel6  # noqa: E402
import install_remote_kernel6  # noqa: E402
import link_speed  # noqa: E402
import usb_state  # noqa: E402
from install_core import (  # noqa: E402
    FIRMWARE_QUESTION, TOOL_CONFIRM, Cancelled, StepFailed, Text, ToolSteps, dated_backups, earlier_backup,
    json_stdout, new_backup, setup_error, stop_result, text)

STEPS = ("detect", "network", "root", "backup", "kernel6", "deploy", "verify")
REMOTE_IP = usb_state.REMOTE_IP
QUESTIONS = (FIRMWARE_QUESTION, TOOL_CONFIRM)   # the tools' questions, see install_hub.QUESTIONS
PROBE = "uname -r"
# whether remote_ui runs, which one, and whether the remote keeps a pairing with a Hub (remote_ui's
# is_remote_paired(): the RF configuration a pairing saves)
REMOTE_UI = "echo pid=$(pidof remote_ui); md5sum /data/remote_ui; [ -f /data/remote_rf_config.json ] && echo paired"
HUB_USB_NETWORK = "192.168.7.1"   # root_hub_usb.USB_NETWORK_HUB: a Hub on Harmony-NG over USB (not in this bundle)
NETWORK_WAIT = 20   # seconds a remote just plugged in has to come up on USB
DRIVER_WAIT = 25    # seconds Windows has to set up the network adapter once the driver is installed
DHCP_WAIT = 10      # seconds the remote's network adapter has to get an address by itself
ADDRESS_WAIT = 20   # seconds the remote has to answer once its network adapter has a static address
VERIFY_WAIT = 90    # seconds remote_ui has to run after the deploy (which may restart the remote)
PING_TIMEOUT = 10   # seconds ping has for its two packets
REMOTE_BACKUP = "remote_backup"   # remote_backup_<date>.tar, from setup_remote.py
EARLIER_BACKUPS = ("remote_backup_*.tar", "golden_remote_backup.tar")
# where each tool is: the repository's layout (tools/, remote/), then the remote bundle's (tools/ and
# deploy_remote.py at its top), which the portable installer holds as it is in remote/
SETUP = (HERE / "setup_remote.py", HERE.parent / "remote" / "setup_remote.py")
KERNEL6 = (HERE / "install_remote_kernel6.py",)
DEPLOY = (HERE.parent / "deploy_remote.py", HERE.parent / "remote" / "deploy_remote.py")
DRIVER = HERE / "setup_remote_driver.ps1"
DRIVER_MANUAL = 3   # setup_remote_driver.ps1's exit status: no RNDIS driver could be bound (Windows on ARM)
VERSION = HERE.parent / "VERSION"   # this release's, at the top of the repository and of the remote bundle


def find_tool(candidates: tuple[pathlib.Path, ...]) -> pathlib.Path | None:
    return next((p for p in candidates if p.is_file()), None)


def load(path: pathlib.Path) -> Any:
    """A tool as a module, for a function of its own (setup_remote's backup folder)"""
    spec = importlib.util.spec_from_file_location(path.stem, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def restart_hint() -> Text:
    return text("hint.remote_restart", "Restart the remote with the USB cable plugged in, then run the install "
                "again.")


def deploy_failed(rc: int) -> StepFailed:
    return StepFailed("deploy_failed", text("error.remote_deploy_failed", "deploy_remote.py stopped (exit status "
                                            "{status}); see its output.", status=rc))


def hub_on_usb() -> bool:
    """Whether a Harmony Hub is on USB: over USB HID (046D:C129; 046D:C132 is also a remote's, so it does not
    count), or the USB network of a Hub on Harmony-NG"""
    hid = harmony_hid.HarmonyHid(pid=harmony_hid.HUB_PID)
    if hid.open():
        hid.close()
        return True
    return usb_state.probe_tcp(HUB_USB_NETWORK, 22)


def driver_command(script: pathlib.PurePath, *script_args: str) -> str:
    """The PowerShell that runs script elevated and exits with its exit code (1 when the user refuses the
    administrator rights). The argument list is a single-quoted PowerShell string: a ' in the path
    (C:\\Users\\O'Neil) is doubled."""
    args = " ".join(["-NoProfile -ExecutionPolicy Bypass -File", f'"{script}"', "-NonInteractive", *script_args])
    args = args.replace("'", "''")
    return ("$ErrorActionPreference = 'Stop'; "
            f"$p = Start-Process powershell.exe -Verb RunAs -Wait -PassThru -ArgumentList '{args}'; exit $p.ExitCode")


def ping(source: str) -> bool:
    """Whether the remote answers a ping sent from this computer's address on its USB network. On Windows an
    "unreachable" reply exits with 0 too: only an echo reply has a TTL."""
    if install_core.WINDOWS:
        argv = ["ping", "-n", "2", "-w", "1000", "-S", source, REMOTE_IP]
    else:
        argv = ["ping", "-c", "2", "-S" if sys.platform == "darwin" else "-I", source, REMOTE_IP]
    try:
        res = subprocess.run(argv, stdin=subprocess.DEVNULL, capture_output=True, timeout=PING_TIMEOUT)
    except (OSError, subprocess.TimeoutExpired):
        return False
    return res.returncode == 0 and b"ttl=" in res.stdout.lower()


def answers(state: usb_state.UsbState) -> bool:
    """Whether the remote answers: in USB HID mode, or on its USB network over SSH or its stock web service"""
    return state.mode == usb_state.UsbMode.USB_HID or state.ssh_reachable or state.http_reachable


def release_version() -> str | None:
    try:
        return VERSION.read_text(encoding="utf-8").strip() or None
    except OSError:
        return None


def remote_name(state: usb_state.UsbState) -> str:
    """The remote's model, by the skin it reports over USB HID"""
    return harmony_firmware.SKIN_NAMES.get(state.fw_skin, "Harmony remote")


class Ui(install_core.Ui):
    def usb(self, hub: bool) -> None:
        """What --usb-state found: a usb event with --json"""
        if self.json:
            self.emit({"type": "usb", "hub": hub})
        else:
            self.human("A Harmony Hub is on USB." if hub else "No Harmony Hub on USB.")

    def result(self, status: str, remote: dict[str, Any] | None = None, backup: str | None = None,
               rollback: str | None = None, speed: dict[str, Any] | None = None,
               error: dict[str, Any] | None = None) -> None:
        """error: step, code, message and hint (Text or str); rollback "none" when a backup for a way back
        was skipped and none is on this computer; speed: the USB link's (tools/link_speed.py parse())"""
        self.finish(status, {"remote": remote, "backup": backup, "rollback": rollback, "speed": speed}, error,
                    lambda: "Harmony-NG is installed on the remote. For another remote, plug it in and run "
                            "install_remote.py again." + (" No backup of it exists: there is no way back to its "
                                                          "original firmware." if rollback == "none" else ""))


class Installer(ToolSteps):
    """The steps, in order. run_tool, ssh, usb_state, hub_on_usb, ping, install_driver, set_address and
    remote_ui_file are the only ways out (tests replace them)."""

    STEPS = STEPS
    QUESTIONS = QUESTIONS
    REPLY_SOURCE = "remote"

    def __init__(self, ui: Ui, args: argparse.Namespace):
        super().__init__(ui)
        self.args = args
        self.key = install_kernel6.find_key(args.key)
        self.method = ""   # hid or http (a stock remote, rooted by setup_remote.py), ssh (root logs in), or
        #                    network (its USB network is there but answers nothing yet)
        self.mode = ""     # install_remote_kernel6's STOCK or CURRENT once root logs in
        self.folder = pathlib.Path()   # setup_remote.py's backup folder, and its backups at the start (detect)
        self.backups_before: set[str] = set()
        self.backup: pathlib.Path | None = None
        self.kernel_write = False   # install_remote_kernel6.py has started
        self.speed: dict[str, Any] | None = None   # the USB link's, as a tool measured it (link_speed.parse)
        self.rollback: str | None = None   # "none": a backup for a way back was skipped, and none is here
        self.paired: bool | None = None   # the remote keeps a pairing with a Hub (verify)
        self.driver_exit: int | None = None   # setup_remote_driver.ps1's last exit status (DRIVER_MANUAL)

    # ---- ways out -------------------------------------------------------------------------
    def usb_state(self) -> usb_state.UsbState:
        """What is on USB: the remote's mode, and over USB HID its skin and firmware"""
        self.ui.debug("usb", f"USB HID {usb_state.HARMONY_VID:04x}:{usb_state.REMOTE_PID:04x}, "
                             f"{REMOTE_IP}:{usb_state.REMOTE_SSH_PORT} and :{usb_state.REMOTE_HTTP_PORT}")
        state = usb_state.detect_remote_usb_state(check_firmware=True, query_service=False)
        self.ui.debug("remote", f"{state.mode}: {state.description or '-'}, firmware {state.fw_version or '-'}, "
                                f"skin {state.fw_skin or '-'}, SSH {state.ssh_reachable}, web {state.http_reachable}"
                                + (f", {state.error_details}" if state.error_details else ""))
        return state

    def hub_on_usb(self) -> bool:
        self.ui.debug("usb", f"USB HID {usb_state.HARMONY_VID:04x}:{harmony_hid.HUB_PID:04x}, {HUB_USB_NETWORK}:22")
        found = hub_on_usb()
        self.ui.debug("usb", "a Harmony Hub is on USB" if found else "no Harmony Hub on USB")
        return found

    def ping(self, source: str) -> bool:
        self.ui.debug("usb", f"ping {REMOTE_IP} from {source}")
        found = ping(source)
        self.ui.debug("usb", "the remote answers the ping" if found else "no answer to the ping")
        return found

    def install_driver(self) -> bool:
        """Whether setup_remote_driver.ps1 installed the driver and set the network adapter up"""
        return self.run_driver_script()

    def set_address(self, adapter_guid: str) -> bool:
        """Whether setup_remote_driver.ps1 gave this network adapter, and no other, a static address"""
        return self.run_driver_script("-AdapterGuid", adapter_guid.strip("{}"))

    def run_driver_script(self, *script_args: str) -> bool:
        """Whether setup_remote_driver.ps1 ran elevated and succeeded (Windows asks the user for
        administrator rights)"""
        command = driver_command(DRIVER, *script_args)
        self.ui.debug("tool", f"$ powershell.exe -Command {command}")
        self.driver_exit = None
        try:
            res = subprocess.run(["powershell.exe", "-NoProfile", "-Command", command],
                                 stdin=subprocess.DEVNULL, capture_output=True, text=True, errors="replace")
        except OSError as e:
            self.ui.debug("tool", str(e))
            return False
        self.ui.debug("tool", (res.stdout + res.stderr).strip() or f"(exit status {res.returncode})")
        self.driver_exit = res.returncode
        return res.returncode == 0

    def remote_ui_file(self) -> pathlib.Path | None:
        """The remote_ui the deploy installs (bin/ next to deploy_remote.py)"""
        deploy = find_tool(DEPLOY)
        return deploy.parent / "bin" / "remote_ui" if deploy else None

    def ssh_command(self, command: str) -> list[str]:
        """install_remote_kernel6's ssh options: the remotes' own host keys (tools/ssh_hostkeys.py)"""
        return install_remote_kernel6.Remote(REMOTE_IP, self.key)._cmd(command)

    # ---- a tool that ended badly ----------------------------------------------------------
    def timed_out(self, name: str) -> Text:
        return text("stop.remote_timeout", "{tool} did not end its step within {seconds} s and was killed: "
                    "the remote may be half done", tool=name, seconds=self.stop_wait)

    def killed_half(self, name: str) -> Text:
        return text("stop.remote_killed_half", "{tool} was killed in the middle of its step: the remote may be "
                    "half done", tool=name)

    def run_again(self) -> str:
        return "run install_remote.py again"

    def rerun_hint(self) -> str | Text:
        if self.kernel_write and self.current == "kernel6":
            return self.ui.pick(f"Read the last lines of install_remote_kernel6.py: when it says the kernel write "
                                f"failed, do not restart the remote and {self.run_again()} at once.",
                                text("hint.remote_kernel_write", "Read the last lines of the log: when they say the "
                                     "kernel write failed, do not restart the remote and run the install again at "
                                     "once."))
        return self.ui.pick(f"{self.run_again().capitalize()}: it checks the remote and skips the steps already done.",
                            text("hint.remote_resume", "Run the install again: it checks the remote and skips the "
                                 "steps already done."))

    # ---- the remote ----------------------------------------------------------------------
    def probe(self) -> bool:
        """Whether root logs in over SSH; sets self.mode"""
        res = self.ssh(PROBE)
        if res.returncode != 0:
            return False
        release = (res.stdout.split() or ["(none)"])[0]
        try:
            self.mode = install_remote_kernel6.detect_mode(release)
        except SystemExit:
            raise StepFailed("unknown_kernel", text("error.remote_unknown_kernel", "The device at {ip} runs kernel "
                                                    "{release}: not a Harmony remote.", ip=REMOTE_IP,
                                                    release=release)) from None
        return True

    @property
    def stock(self) -> bool:
        return self.mode == install_remote_kernel6.STOCK

    def tool(self, candidates: tuple[pathlib.Path, ...]) -> pathlib.Path:
        found = find_tool(candidates)
        if found is None:
            raise StepFailed("tool_missing", text("error.remote_tool_missing", "{tool} was not found next to the "
                                                  "tools.", tool=candidates[0].name),
                             self.ui.pick("Run install_remote.py from the remote release bundle or the repository.",
                                          text("hint.deploy_missing", "Use the installer of a complete release "
                                               "bundle.")))
        return found

    def key_args(self) -> list[str]:
        return ["--key", self.key] if self.key else []

    def backup_args(self) -> list[str]:
        """--no-backup and the skip of a running backup, for the tools that take a backup"""
        a = self.args
        return [*(["--no-backup"] if a.no_backup else []),
                *(["--no-backup-without-rollback"] if a.no_backup_without_rollback else []),
                *(["--skip-file", str(a.skip_file)] if a.skip_file else [])]

    def run_tool(self, script: pathlib.Path, argv: list[str], env: dict[str, str] | None = None) -> tuple[int, str]:
        """ToolSteps.run_tool; once a tool measured the link, the later ones do not log in again for it
        (link_speed.CHECKED_ENV)"""
        checked = {link_speed.CHECKED_ENV: "1"} if self.speed else {}
        return super().run_tool(script, argv, {**checked, **(env or {})})

    def track(self, line: bytes) -> None:
        """ToolSteps.track; also the link's speed, whose warning must come before the slow backup it is
        about, and a backup skipped with none to go back to"""
        super().track(line)
        said = line.decode("utf-8", "replace").strip()
        if speed := link_speed.parse(said):
            self.speed = speed
            if self.current in self.ui.said:
                self.tool_progress(speed=speed)
            if speed["slow"]:
                self.ui.log("warn", link_speed.HINT.format(rate=min(speed["up_kbps"], speed["down_kbps"])))
        elif said == backup_skip.SKIPPED_NONE:
            self.rollback = "none"
        elif said.startswith(backup_skip.SKIPPED_KEPT):   # which one, for the user
            self.ui.log("info", said)

    def wait_for_remote(self) -> usb_state.UsbState:
        """The USB state once the remote answers (in USB HID mode, or on its USB network over SSH or its
        stock web service), or the last one after NETWORK_WAIT: a remote just plugged in needs a moment"""
        return self.wait_until(lambda state: answers(state) or state.mode == usb_state.UsbMode.DRIVER_ERROR,
                               NETWORK_WAIT)

    def wait_until(self, reached: Callable[[usb_state.UsbState], bool], seconds: int) -> usb_state.UsbState:
        """The first USB state that has reached what is waited for, or the last one after seconds"""
        deadline = time.monotonic() + seconds
        while not reached(state := self.usb_state()) and time.monotonic() < deadline:
            time.sleep(2)
        return state

    def driver(self) -> usb_state.UsbState:
        """Windows binds the remote with no network driver: install it when the user agrees, then the USB
        state once Windows has set the adapter up"""
        self.ui.step("network", "progress", text("network.remote_driver", "Windows needs the remote's USB network "
                                                 "driver"))
        hint = self.ui.pick("Run powershell -ExecutionPolicy Bypass -File tools/setup_remote_driver.ps1 as "
                            f"administrator, then {self.run_again()}.",
                            text("hint.remote_driver", "Install the driver (Windows asks for administrator rights), "
                                 "then run the install again."))
        failed = StepFailed("usb_driver", text("error.remote_driver", "The remote's USB network has no driver on "
                                               "this computer."), hint)
        if not self.ui.prompt("driver", "confirm",
                              text("prompt.remote_driver", "Install the USB network driver for the remote now? Windows "
                                   "asks for administrator rights."), default=True, when_yes=None):
            raise failed
        if not self.install_driver():
            if self.driver_exit == DRIVER_MANUAL:
                # Windows on ARM: the bundled driver is for x86/x64 only, and Windows' own RNDIS driver
                # could not be bound to the remote by the script
                raise StepFailed("usb_driver", failed.message, self.ui.pick(
                    "Bind Windows' own RNDIS driver by hand, then " + self.run_again() + ": in Device Manager, "
                    "right-click the remote (a USB serial device or COM port, or a device with a warning sign), "
                    "Update driver > Browse my computer for drivers > Let me pick from a list of available drivers "
                    "on my computer > Network adapters > Microsoft > Remote NDIS Compatible Device. When the list "
                    "has no Network adapters, use Have Disk and open C:\\Windows\\INF\\netrndis.inf.",
                    text("hint.remote_driver_manual", "Windows could not install the remote's USB network driver by "
                         "itself (Windows on ARM has none for it). In Device Manager, right-click the remote (a USB "
                         "serial device or COM port, or a device with a warning sign), then Update driver > Browse my "
                         "computer for drivers > Let me pick from a list of available drivers on my computer > "
                         "Network adapters > Microsoft > Remote NDIS Compatible Device, and confirm. When the list "
                         "has no Network adapters, use Have Disk and open C:\\Windows\\INF\\netrndis.inf. Then "
                         "run the install again.")))
            raise failed
        state = self.wait_until(lambda state: state.mode != usb_state.UsbMode.DRIVER_ERROR, DRIVER_WAIT)
        if state.mode == usb_state.UsbMode.DRIVER_ERROR:
            raise failed
        return state

    def address(self) -> usb_state.UsbState:
        """The remote's network adapter has only a self-assigned address: unless DHCP still gives it one, set a
        static one on it (Windows), then the USB state once the remote answers"""
        state = self.wait_until(answers, DHCP_WAIT)
        if answers(state) or not state.needs_address:
            return state
        error = text("error.remote_address", "The remote's USB network adapter has no address on the remote's "
                                             "network.")
        if not install_core.WINDOWS:
            raise StepFailed("usb_address", error,
                             text("hint.remote_address_command", "Give it one in a terminal, then run the install "
                                  "again: {command}", command=state.remediation_cmd))
        self.ui.step("network", "progress", text("network.remote_address", "Giving the remote's USB network adapter "
                                                 "an address (Windows asks for administrator rights)"))
        if not self.set_address(state.adapter_guid):
            raise StepFailed("usb_address", error,
                             text("hint.remote_address_windows", "Run the install again and allow the change when "
                                  "Windows asks for administrator rights: only this adapter gets an address."))
        return self.wait_until(answers, ADDRESS_WAIT)

    def no_answer(self, state: usb_state.UsbState) -> StepFailed:
        """Why the install stops: the remote's USB network is there, but neither SSH nor the web service answers"""
        if state.ip_valid and self.ping(state.ip_address):
            return StepFailed("no_answer", text("error.remote_ssh_silent", "The remote is there at {ip}, but its SSH "
                                                "does not answer.", ip=REMOTE_IP),
                              text("hint.remote_ssh_silent", "Restart the remote with the USB cable plugged in, then "
                                   "run the install again: with the original kernel, SSH over USB starts only when "
                                   "the remote starts with the cable plugged in."))
        restart = "Restart the remote with the USB cable plugged in (a remote set up with an older release may " \
                  "give this computer no address until then), "
        return StepFailed("no_answer", text("error.remote_no_answer", "The remote's USB network is there, but the "
                                            "remote does not answer at {ip}.", ip=REMOTE_IP),
                          self.ui.pick(restart + f"then {self.run_again()}." + (
                                       " On Windows, run tools/setup_remote_driver.ps1 as administrator: it gives "
                                       "the adapter an address." if install_core.WINDOWS else ""),
                                       text("hint.remote_no_answer_windows", restart + "then run the install again. "
                                            "If it still does not answer, install the remote's USB network driver "
                                            "again (tools/setup_remote_driver.ps1, as administrator): it gives the "
                                            "adapter an address.") if install_core.WINDOWS else
                                       text("hint.remote_no_answer", restart + "then run the install again.")))

    # ---- steps ----------------------------------------------------------------------------
    def answered(self, state: usb_state.UsbState) -> Text | None:
        """What answers on the remote's USB network (sets self.method): root over SSH (a key that does not
        log in stops), or the stock web service; None when nothing does"""
        if state.ssh_reachable:
            if not self.probe():
                raise StepFailed("no_ssh", text("error.remote_no_ssh", "The remote answers on SSH, but root does not "
                                                "log in with this computer's key."),
                                 self.ui.pick("Run install_remote.py on the computer that opened this remote, or give "
                                              "its key with --key.",
                                              text("hint.remote_no_ssh", "Run the install on the computer that opened "
                                                   "this remote: it has the remote's SSH key.")))
            self.method = "ssh"
            return (text("detect.remote_ssh_stock", "The remote answers over SSH (original kernel, already open)")
                    if self.stock else
                    text("detect.remote_ssh_system", "The remote answers over SSH (Linux 6.18 system)"))
        if state.http_reachable:
            self.method = "http"
            return text("detect.remote_http", "Remote on its USB network with the original firmware (not open yet)")
        return None

    def step_detect(self) -> None:
        self.ui.step("detect", "start", text("detect.remote_looking", "Looking for the remote on USB"))
        self.folder = load(self.tool(SETUP)).backup_folder()
        self.backups_before = dated_backups(self.folder, REMOTE_BACKUP)
        state = self.wait_for_remote()
        if state.mode == usb_state.UsbMode.USB_HID:
            self.method = "hid"
            self.ui.step("detect", "done", text("detect.remote_hid", "{model} on USB, original firmware {version}",
                                                model=remote_name(state), version=state.fw_version or "?"))
        elif found := self.answered(state):
            self.ui.step("detect", "done", found)
        elif state.mode in (usb_state.UsbMode.USB_ETHERNET, usb_state.UsbMode.DRIVER_ERROR):
            self.method = "network"
            self.ui.step("detect", "done", text("detect.remote_network", "Remote on USB; its USB network does not "
                                                "answer yet"))
        elif self.hub_on_usb():
            raise StepFailed("hub_on_usb", text("error.remote_hub_on_usb", "A Harmony Hub is on USB, not a remote."),
                             text("hint.remote_hub_on_usb", "Unplug the Hub's USB cable, plug in the remote with a USB "
                                  "data cable on its bottom port, then run the install again."))
        elif state.error_details:   # on USB, but this computer may not open it (Linux: the udev rule)
            raise StepFailed("usb_access", text("error.remote_usb_access", "{details}", details=state.error_details),
                             text("hint.remote_usb_access", "Give this computer access to the remote (on Linux, the "
                                  "udev rule of the remote guide), then run the install again."))
        else:
            raise StepFailed("no_remote", text("error.remote_none", "No remote was found on USB."),
                             text("hint.remote_plug", "Plug the remote in with a USB data cable on its bottom port "
                                  "(not the charging cradle), switch it on, then run the install again."))

    def step_network(self) -> None:
        if self.method == "hid":
            self.ui.step("network", "skipped", text("network.remote_after_root", "The remote's USB network comes up "
                                                    "once it is opened"))
            return
        up = text("network.remote_up", "The remote answers at {ip}", ip=REMOTE_IP)
        if self.method != "network":
            self.ui.step("network", "skipped", up)
            return
        self.ui.step("network", "start", text("network.remote_waiting", "Waiting for the remote's USB network"))
        state = self.usb_state()
        if state.mode == usb_state.UsbMode.DRIVER_ERROR:
            state = self.driver()
        found = self.answered(state)
        if not found and state.needs_address:
            state = self.address()
            found = self.answered(state)
        if not found:
            raise self.no_answer(state)
        self.ui.step("network", "done", up)

    def step_root(self) -> None:
        if self.method == "ssh":
            self.ui.step("root", "skipped", text("root.ssh_works", "Root SSH already works"))
            return
        self.ui.step("root", "start", text("root.remote_rooting", "Opening the remote (SSH access, backup of its "
                                           "original files)"))
        rc, _ = self.run_tool(self.tool(SETUP), [*self.key_args(), *self.backup_args(),
                                                 *(["--skip-fw-check"] if self.args.skip_fw_check else [])])
        if rc != 0:
            raise StepFailed("root_failed", text("error.remote_root_failed", "setup_remote.py stopped (exit status "
                                                 "{status}); see its output.", status=rc),
                             self.ui.pick(f"Fix the cause it names, then {self.run_again()}.",
                                          text("hint.root_failed", "Fix the cause it names, then run the install "
                                               "again.")))
        self.key = self.key or install_kernel6.find_key(None)   # the key setup_remote.py just made
        if not self.probe():
            raise StepFailed("no_ssh", text("error.remote_no_ssh_after_root", "The remote was opened, but root does "
                                            "not log in over SSH at {ip}.", ip=REMOTE_IP),
                             restart_hint())
        self.ui.step("root", "done", text("root.done", "Root SSH works at {ip}", ip=REMOTE_IP))

    def step_backup(self) -> None:
        if not self.stock:
            if not earlier_backup(self.folder, EARLIER_BACKUPS):
                self.ui.log("warn", f"No backup of a remote in {self.folder}: a return to the original firmware "
                                    "needs the one taken when the remote was opened.")
            self.ui.step("backup", "skipped", text("backup.remote_system", "The remote already runs the Linux 6.18 "
                                                   "system"))
            return
        # Every remote's backups share one folder, so one taken before may be another remote's: a stock
        # remote opened before gets a backup of its own now, before anything more is written to it
        self.ui.step("backup", "start", text("backup.remote_saving", "Backup of the remote's /data, /opt/luadraws "
                                             "and /etc"))
        self.backup = new_backup(self.folder, REMOTE_BACKUP, self.backups_before)
        if not self.backup and self.rollback is None:
            # with --no-backup it asks first (backup_skip), and a skip while it runs too
            self.run_tool(self.tool(SETUP), ["--backup", *self.key_args(), *self.backup_args()])
            self.backup = new_backup(self.folder, REMOTE_BACKUP, self.backups_before)
        if not self.backup and self.rollback == "none":
            self.ui.step("backup", "skipped", text("backup.skipped_none", "Skipped: no backup for a way back is on "
                                                   "this computer"))
            return
        if not self.backup:
            raise StepFailed("backup_failed", text("error.remote_backup_failed", "No checked backup of the remote: "
                                                   "nothing more is written to it."),
                             self.ui.pick(f"Fix the cause the backup names, then {self.run_again()}.",
                                          text("hint.backup_failed", "Fix the cause the backup names, then run the "
                                               "install again.")))
        self.ui.step("backup", "done", text("backup.saved", "Saved and checked: {path}", path=self.backup))

    def step_kernel6(self) -> None:
        if self.args.no_kernel6:
            if self.stock:
                raise StepFailed("kernel6_required", text("error.remote_kernel6_required", "This Harmony-NG needs the "
                                                          "Linux 6.18 system; the remote runs the original kernel."),
                                 self.ui.pick("Run install_remote.py again without --no-kernel6.",
                                              text("hint.kernel6_required", "Run the install again with the Linux "
                                                   "6.18 system.")))
            self.ui.step("kernel6", "skipped", text("kernel6.remote_kept", "--no-kernel6: the remote keeps its 6.18 "
                                                    "system"))
            return
        argv = [REMOTE_IP, *self.key_args(), *self.backup_args()]
        if self.stock:
            if not self.ui.prompt("switch", "confirm",
                                  text("prompt.remote_switch", "The remote restarts on the Linux 6.18 system. Keep it "
                                       "charged and on its USB cable until it is back (10 to 40 minutes with its "
                                       "backup). Continue?"), default=False):
                raise Cancelled("switch")
            self.ui.step("kernel6", "start", text("kernel6.remote_preparing", "Installing what the switch needs on "
                                                  "the original kernel"))
            rc, _ = self.run_tool(self.tool(DEPLOY), ["--ip", REMOTE_IP, *self.key_args()])
            if rc != 0:
                raise deploy_failed(rc)
            self.ui.step("kernel6", "progress", text("kernel6.switching", "Switching to the Linux 6.18 system"))
            argv.append("--yes")
        else:
            self.ui.step("kernel6", "start", text("kernel6.updating", "Updating the Linux 6.18 system"))
            argv += ["--force"] if self.args.force else []
        self.kernel_write = True
        rc, out = self.run_tool(self.tool(KERNEL6), argv)
        if rc != 0:
            raise StepFailed("kernel6_failed", text("error.remote_kernel6_failed", "install_remote_kernel6.py stopped "
                                                    "(exit status {status}); see its output.", status=rc))
        if install_remote_kernel6.SYSTEM_CURRENT in out:   # no kernel write, no restart
            self.ui.step("kernel6", "skipped", text("kernel6.remote_unchanged", "The remote already runs this "
                                                    "kernel and root file system"))
            return
        self.mode = install_remote_kernel6.CURRENT
        self.ui.step("kernel6", "done", text("kernel6.remote_done", "The remote runs the Linux 6.18 system"))

    def step_deploy(self) -> None:
        self.ui.step("deploy", "start", text("deploy.deploying", "Deploying Harmony-NG"))
        rc, _ = self.run_tool(self.tool(DEPLOY), ["--ip", REMOTE_IP, *self.key_args(),
                                                  *(["--no-screen"] if self.args.no_screen else [])])
        if rc != 0:
            raise deploy_failed(rc)
        self.ui.step("deploy", "done", text("deploy.done", "Harmony-NG deployed"))

    def step_verify(self) -> None:
        self.ui.step("verify", "start", text("verify.remote_checking", "Checking that remote_ui runs"))
        local = self.remote_ui_file()
        deadline = time.monotonic() + VERIFY_WAIT
        while True:   # the deploy restarts remote_ui, or the whole remote when an old process holds the watchdog
            res = self.ssh(REMOTE_UI)
            running = res.stdout.split()[:1] not in ([], ["pid="])
            if running or time.monotonic() >= deadline:
                break
            time.sleep(3)
        if res.returncode == 255:
            raise StepFailed("verify_failed", text("error.remote_verify_ssh", "SSH to the remote failed: remote_ui "
                                                   "could not be checked."), restart_hint())
        if not running:
            raise StepFailed("verify_failed", text("error.remote_verify_ui", "remote_ui is not running."),
                             restart_hint())
        if local and local.is_file() and install_kernel6.md5_file(local) not in res.stdout.split():
            raise StepFailed("verify_failed", text("error.remote_verify_version", "/data/remote_ui on the remote is "
                                                   "not the one of this release."))
        self.paired = "paired" in res.stdout.split()
        version = release_version() or "?"
        self.ui.step("verify", "done",
                     text("verify.remote_paired", "remote_ui {version} runs; the remote is paired with a Hub",
                          version=version) if self.paired else
                     text("verify.remote_unpaired", "remote_ui {version} runs; the remote is not paired with a Hub yet",
                          version=version))


def install(ui: Ui, installer: Installer) -> int:
    """Run every step and end with one result; the exit code (0 only when installed)"""
    try:
        installer.run()
    except BaseException as e:
        status, code, message = stop_result(ui, installer, e)
        ui.result(status, rollback=installer.rollback, speed=installer.speed, error={"step": installer.current, "code": code, "message": message,
                                 "hint": getattr(e, "hint", None) or installer.rerun_hint()})
        return 1 if status == "failed" else 2
    version = release_version()
    remote = {"address": REMOTE_IP, **({"version": version} if version else {}), "paired": installer.paired}
    ui.result("ok", remote=remote, backup=str(installer.backup) if installer.backup else None,
              rollback=installer.rollback, speed=installer.speed)
    return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Install Harmony-NG on a Harmony screen remote over USB (root, backup, "
                                            "6.18 system, deploy)")
    p.add_argument("--key", "-k", help="SSH private key (default: SSH_KEY, else the newest ~/.ssh/harmony_owner_*)")
    p.add_argument("--no-kernel6", action="store_true", help="do not update the 6.18 system of a remote that runs it")
    p.add_argument("--force", "-f", action="store_true",
                   help="write the 6.18 kernel and restart the remote even when it runs this release's system already")
    p.add_argument("--no-screen", action="store_true", help="passed to deploy_remote.py: a remote with a broken screen")
    p.add_argument("--skip-fw-check", action="store_true", help="no Logitech firmware check when the remote is opened")
    p.add_argument("--no-backup", action="store_true",
                   help="passed to the tools that back the remote up: they go without a backup when a complete one of "
                        "this remote is on this computer, and ask first otherwise (not with --yes)")
    backup_skip.add_options(p)
    p.add_argument("--yes", "-y", action="store_true",
                   help="answer the confirmations (the switch to 6.18 yes); the firmware and driver questions are "
                        "still asked")
    p.add_argument("--usb-state", action="store_true",
                   help="say whether a Harmony Hub is on USB (USB HID, or its USB network) and change nothing")
    p.add_argument("--json", action="store_true", help="JSON events on stdout (docs/INSTALL_HUB_EVENTS.md)")
    p.add_argument("--verbose", "-v", action="store_true", help="print the commands and the remote's answers to stderr")
    return p.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.json:   # the window's answers are UTF-8 whatever the locale
        sys.stdin.reconfigure(encoding="utf-8")
    ui = Ui(args.json, args.verbose, out=json_stdout() if args.json else None, assume_yes=args.yes)
    if args.usb_state:   # read-only, no SSH: nothing else to check
        ui.usb(hub_on_usb())
        return 0
    error = setup_error(ui, "install_remote.py")
    if error:
        ui.result("failed", error=error)
        return 1
    return install(ui, Installer(ui, args))


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    sys.exit(main())
