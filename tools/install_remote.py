#!/usr/bin/env python3
"""Install Harmony-NG on a Harmony screen remote (Elite, 950, Ultimate, Touch, Pro 2400 remote) with
one command, over its USB cable.

Runs the existing remote tools one after the other, each as it runs on its own:
  detect   what is on USB: a stock remote in USB HID mode, or on its USB network (192.168.2.1) with
           its stock web service, or a remote root already logs in to over SSH (its kernel: stock
           2.6.37 or the Linux 6.18 system). Windows without the remote's USB network driver: the
           driver is installed (setup_remote_driver.ps1, as administrator) when the user agrees
  root     remote/setup_remote.py (stock remote only): root SSH, and the backup of its original files
  backup   that backup, checked (setup_remote.py --backup when it is missing). Nothing more is written
           to the remote before this step is done
  kernel6  tools/install_remote_kernel6.py: the switch to the Linux 6.18 system on the stock kernel
           (deploy_remote.py first installs the BusyBox and scripts the switch needs there), the
           update on 6.18
  deploy   remote/deploy_remote.py: remote_ui, its programs and themes
  verify   remote_ui runs, and /data/remote_ui is the one of this release

With --json, stdout carries the events of docs/INSTALL_HUB_EVENTS.md (one JSON object per line; the
remote's own section there), prompts are answered on stdin, and everything else goes to stderr. The
tools' own questions become prompts too (QUESTIONS).

Every remote answers at 192.168.2.1: for another remote, plug it in and run this again.

Usage:
    python tools/install_remote.py
    python tools/install_remote.py --skip-fw-check
"""

from __future__ import annotations

import argparse
import importlib.util
import pathlib
import subprocess
import sys
import time
from typing import Any

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import harmony_firmware  # noqa: E402
import install_core  # noqa: E402
import install_kernel6  # noqa: E402
import install_remote_kernel6  # noqa: E402
import usb_state  # noqa: E402
from install_core import (  # noqa: E402
    FIRMWARE_QUESTION, TOOL_CONFIRM, Cancelled, StepFailed, Text, ToolSteps, dated_backups, earlier_backup,
    json_stdout, new_backup, setup_error, stop_result, text)

STEPS = ("detect", "root", "backup", "kernel6", "deploy", "verify")
REMOTE_IP = usb_state.REMOTE_IP
QUESTIONS = (FIRMWARE_QUESTION, TOOL_CONFIRM)   # the tools' questions, see install_hub.QUESTIONS
PROBE = "uname -r"
REMOTE_UI = "echo pid=$(pidof remote_ui); md5sum /data/remote_ui"   # whether remote_ui runs, and which
NETWORK_WAIT = 20   # seconds a remote just plugged in has to come up on USB
DRIVER_WAIT = 25    # seconds Windows has to set up the network adapter once the driver is installed
VERIFY_WAIT = 90    # seconds remote_ui has to run after the deploy (which may restart the remote)
REMOTE_BACKUP = "remote_backup"   # remote_backup_<date>.tar, from setup_remote.py
EARLIER_BACKUPS = ("remote_backup_*.tar", "golden_remote_backup.tar")
# where each tool is: the repository's layout (tools/, remote/), then the remote bundle's (tools/ and
# deploy_remote.py at its top), which the portable installer holds as it is in remote/
SETUP = (HERE / "setup_remote.py", HERE.parent / "remote" / "setup_remote.py")
KERNEL6 = (HERE / "install_remote_kernel6.py",)
DEPLOY = (HERE.parent / "deploy_remote.py", HERE.parent / "remote" / "deploy_remote.py")
DRIVER = HERE / "setup_remote_driver.ps1"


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


def remote_name(state: usb_state.UsbState) -> str:
    """The remote's model, by the skin it reports over USB HID"""
    return harmony_firmware.SKIN_NAMES.get(state.fw_skin, "Harmony remote")


class Ui(install_core.Ui):
    def result(self, status: str, remote: dict[str, str] | None = None, backup: str | None = None,
               error: dict[str, Any] | None = None) -> None:
        """error: step, code, message and hint (Text or str)"""
        self.finish(status, {"remote": remote, "backup": backup}, error,
                    lambda: "Harmony-NG is installed on the remote. For another remote, plug it in and run "
                            "install_remote.py again.")


class Installer(ToolSteps):
    """The steps, in order. run_tool, ssh, usb_state, install_driver and remote_ui_file are the only ways
    out (tests replace them)."""

    STEPS = STEPS
    QUESTIONS = QUESTIONS
    UNCUT = "install_remote_kernel6.py"
    REPLY_SOURCE = "remote"

    def __init__(self, ui: Ui, args: argparse.Namespace):
        super().__init__(ui)
        self.args = args
        self.key = install_kernel6.find_key(args.key)
        self.method = ""   # hid or http (a stock remote, rooted by setup_remote.py), or ssh (root logs in)
        self.mode = ""     # install_remote_kernel6's STOCK or CURRENT once root logs in
        self.folder = pathlib.Path()   # setup_remote.py's backup folder, and its backups at the start (detect)
        self.backups_before: set[str] = set()
        self.backup: pathlib.Path | None = None
        self.kernel_write = False   # install_remote_kernel6.py has started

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

    def install_driver(self) -> bool:
        """Whether setup_remote_driver.ps1 ran, elevated (Windows asks the user for administrator rights)"""
        command = (f"Start-Process powershell.exe -Verb RunAs -Wait -ArgumentList "
                   f"'-NoProfile -ExecutionPolicy Bypass -File \"{DRIVER}\" -NonInteractive'")
        self.ui.debug("tool", f"$ powershell.exe -Command {command}")
        try:
            res = subprocess.run(["powershell.exe", "-NoProfile", "-Command", command],
                                 stdin=subprocess.DEVNULL, capture_output=True, text=True)
        except OSError as e:
            self.ui.debug("tool", str(e))
            return False
        self.ui.debug("tool", (res.stdout + res.stderr).strip() or f"(exit status {res.returncode})")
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

    def wait_for_remote(self) -> usb_state.UsbState:
        """The USB state once the remote answers (in USB HID mode, or on its USB network over SSH or its
        stock web service), or the last one after NETWORK_WAIT: a remote just plugged in needs a moment"""
        deadline = time.monotonic() + NETWORK_WAIT
        while True:
            state = self.usb_state()
            answers = state.mode == usb_state.UsbMode.USB_HID or state.ssh_reachable or state.http_reachable
            if answers or state.mode == usb_state.UsbMode.DRIVER_ERROR or time.monotonic() >= deadline:
                return state
            time.sleep(2)

    def driver(self) -> usb_state.UsbState:
        """Windows binds the remote with no network driver: install it when the user agrees, then the USB
        state once Windows has set the adapter up"""
        self.ui.step("detect", "progress", text("detect.remote_driver", "Windows needs the remote's USB network "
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
            raise failed
        deadline = time.monotonic() + DRIVER_WAIT
        while (state := self.usb_state()).mode == usb_state.UsbMode.DRIVER_ERROR:
            if time.monotonic() >= deadline:
                raise failed
            time.sleep(2)
        return state

    # ---- steps ----------------------------------------------------------------------------
    def step_detect(self) -> None:
        self.ui.step("detect", "start", text("detect.remote_looking", "Looking for the remote on USB"))
        self.folder = load(self.tool(SETUP)).backup_folder()
        self.backups_before = dated_backups(self.folder, REMOTE_BACKUP)
        state = self.wait_for_remote()
        if state.mode == usb_state.UsbMode.DRIVER_ERROR:
            state = self.driver()
        if state.ssh_reachable and self.probe():
            self.method = "ssh"
            self.ui.step("detect", "done",
                         text("detect.remote_ssh_stock", "The remote answers over SSH (original kernel, already open)")
                         if self.stock else
                         text("detect.remote_ssh_system", "The remote answers over SSH (Linux 6.18 system)"))
        elif state.ssh_reachable:
            raise StepFailed("no_ssh", text("error.remote_no_ssh", "The remote answers on SSH, but root does not log "
                                            "in with this computer's key."),
                             self.ui.pick("Run install_remote.py on the computer that opened this remote, or give "
                                          "its key with --key.",
                                          text("hint.remote_no_ssh", "Run the install on the computer that opened this "
                                               "remote: it has the remote's SSH key.")))
        elif state.mode == usb_state.UsbMode.USB_HID:
            self.method = "hid"
            self.ui.step("detect", "done", text("detect.remote_hid", "{model} on USB, original firmware {version}",
                                                model=remote_name(state), version=state.fw_version or "?"))
        elif state.http_reachable:
            self.method = "http"
            self.ui.step("detect", "done", text("detect.remote_http", "Remote on its USB network with the original "
                                                "firmware (not open yet)"))
        elif state.mode == usb_state.UsbMode.USB_ETHERNET:
            restart = "Restart the remote with the USB cable plugged in (a remote set up with an older release may " \
                      "give this computer no address until then), "
            raise StepFailed("no_answer", text("error.remote_no_answer", "The remote's USB network is there, but the "
                                               "remote does not answer at {ip}.", ip=REMOTE_IP),
                             self.ui.pick(restart + f"then {self.run_again()}." + (
                                          " On Windows, run tools/setup_remote_driver.ps1 as administrator: it gives "
                                          "the adapter an address." if install_core.WINDOWS else ""),
                                          text("hint.remote_no_answer_windows", restart + "then run the install again. "
                                               "If it still does not answer, install the remote's USB network driver "
                                               "again (tools/setup_remote_driver.ps1, as administrator): it gives the "
                                               "adapter an address.") if install_core.WINDOWS else
                                          text("hint.remote_no_answer", restart + "then run the install again.")))
        elif state.error_details:   # on USB, but this computer may not open it (Linux: the udev rule)
            raise StepFailed("usb_access", text("error.remote_usb_access", "{details}", details=state.error_details),
                             text("hint.remote_usb_access", "Give this computer access to the remote (on Linux, the "
                                  "udev rule of the remote guide), then run the install again."))
        else:
            raise StepFailed("no_remote", text("error.remote_none", "No remote was found on USB."),
                             text("hint.remote_plug", "Plug the remote in with a USB data cable on its bottom port "
                                  "(not the charging cradle), switch it on, then run the install again."))

    def step_root(self) -> None:
        if self.method == "ssh":
            self.ui.step("root", "skipped", text("root.ssh_works", "Root SSH already works"))
            return
        self.ui.step("root", "start", text("root.remote_rooting", "Opening the remote (SSH access, backup of its "
                                           "original files)"))
        rc, _ = self.run_tool(self.tool(SETUP), [*self.key_args(),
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
        earlier = earlier_backup(self.folder, EARLIER_BACKUPS)
        if not self.stock:
            if not earlier:
                self.ui.log("warn", f"No backup of a remote in {self.folder}: a return to the original firmware "
                                    "needs the one taken when the remote was opened.")
            self.ui.step("backup", "skipped", text("backup.remote_system", "The remote already runs the Linux 6.18 "
                                                   "system"))
            return
        if self.method == "ssh" and earlier:   # opened before: its files may not be original any more
            self.backup = earlier
            self.ui.step("backup", "skipped", text("backup.earlier", "Taken before: {path}", path=earlier))
            return
        self.ui.step("backup", "start", text("backup.remote_saving", "Backup of the remote's /data, /opt/luadraws "
                                             "and /etc"))
        self.backup = new_backup(self.folder, REMOTE_BACKUP, self.backups_before)
        if not self.backup:
            self.run_tool(self.tool(SETUP), ["--backup", *self.key_args()])
            self.backup = new_backup(self.folder, REMOTE_BACKUP, self.backups_before)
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
        argv = [REMOTE_IP, *self.key_args()]
        if self.stock:
            if not self.ui.prompt("switch", "confirm",
                                  text("prompt.remote_switch", "The remote restarts on the Linux 6.18 system. Keep it "
                                       "charged and on its USB cable until it is back (about 20 minutes with its "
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
        self.kernel_write = True
        rc, _ = self.run_tool(self.tool(KERNEL6), argv)
        if rc != 0:
            raise StepFailed("kernel6_failed", text("error.remote_kernel6_failed", "install_remote_kernel6.py stopped "
                                                    "(exit status {status}); see its output.", status=rc))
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
        self.ui.step("verify", "done", text("verify.remote_done", "remote_ui runs"))


def install(ui: Ui, installer: Installer) -> int:
    """Run every step and end with one result; the exit code (0 only when installed)"""
    try:
        installer.run()
    except BaseException as e:
        status, code, message = stop_result(ui, installer, e)
        ui.result(status, error={"step": installer.current, "code": code, "message": message,
                                 "hint": getattr(e, "hint", None) or installer.rerun_hint()})
        return 1 if status == "failed" else 2
    ui.result("ok", remote={"address": REMOTE_IP}, backup=str(installer.backup) if installer.backup else None)
    return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Install Harmony-NG on a Harmony screen remote over USB (root, backup, "
                                            "6.18 system, deploy)")
    p.add_argument("--key", "-k", help="SSH private key (default: SSH_KEY, else the newest ~/.ssh/harmony_owner_*)")
    p.add_argument("--no-kernel6", action="store_true", help="do not update the 6.18 system of a remote that runs it")
    p.add_argument("--no-screen", action="store_true", help="passed to deploy_remote.py: a remote with a broken screen")
    p.add_argument("--skip-fw-check", action="store_true", help="no Logitech firmware check when the remote is opened")
    p.add_argument("--yes", "-y", action="store_true",
                   help="answer the confirmations (the switch to 6.18 yes); the firmware and driver questions are "
                        "still asked")
    p.add_argument("--json", action="store_true", help="JSON events on stdout (docs/INSTALL_HUB_EVENTS.md)")
    p.add_argument("--verbose", "-v", action="store_true", help="print the commands and the remote's answers to stderr")
    return p.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.json:   # the window's answers are UTF-8 whatever the locale
        sys.stdin.reconfigure(encoding="utf-8")
    ui = Ui(args.json, args.verbose, out=json_stdout() if args.json else None, assume_yes=args.yes)
    error = setup_error(ui, "install_remote.py")
    if error:
        ui.result("failed", error=error)
        return 1
    return install(ui, Installer(ui, args))


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    sys.exit(main())
