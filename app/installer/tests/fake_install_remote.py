#!/usr/bin/env python3
"""A stand-in for tools/install_remote.py --json that plays scripted scenarios.

It speaks the remote's events (docs/INSTALL_HUB_EVENTS.md, "What install_remote.py sends") with the
script's own prompt ids and message keys, and touches nothing: the installer app's tests and
screenshots run against it, never against a remote. It shares the helpers of fake_install_hub.py.

    fake_install_remote.py --json [--scenario NAME]
    fake_install_remote.py --usb-state --json

The scenario can also come from FAKE_INSTALL_REMOTE_SCENARIO; --usb-state says a Hub is on USB when
FAKE_INSTALL_REMOTE_HUB is 1; FAKE_INSTALL_HUB_DELAY waits that many seconds between events, for
screenshots. A SIGINT ends the run with a `cancelled` result of code
`interrupted`.
"""

import argparse
import os
import pathlib
import sys

# beside fake_install_hub.py, also when started through a link in a bundle-like folder
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from fake_install_hub import Cancelled, Failed, debug, error, idle, send, step  # noqa: E402
import fake_install_hub as hub  # noqa: E402

SCENARIOS = ("ok", "update", "no_answer", "driver", "kernel6_fail", "interrupted", "unpaired", "slow_backup")
VERSION = "4.1.0"
IP = "192.168.2.1"
BACKUP = "/home/user/harmony-ng-backups/remote/remote_backup_20261218_101500.tar"


def ask(prompt_id, label, key, default):
    return hub.ask(prompt_id, "confirm", label, key, default=default)


def reply(text):
    debug("remote", text)


def detect_stock():
    step("detect", "start", "Looking for the remote on USB", "detect.remote_looking")
    debug("usb", f"USB HID 046d:c12b, {IP}:22 and :8088")
    reply("USB_HID: Harmony Remote (046D:C12B), firmware 4.15.330, skin 111, SSH False, web False")
    step("detect", "done", "Harmony Elite on USB, original firmware 4.15.330", "detect.remote_hid",
         {"model": "Harmony Elite", "version": "4.15.330"})
    step("network", "skipped", "The remote's USB network comes up once it is opened", "network.remote_after_root")


def root_and_backup():
    step("root", "start", "Opening the remote (SSH access, backup of its original files)", "root.remote_rooting")
    debug("tool", "$ setup_remote.py --key /home/user/.ssh/harmony_owner_ed25519")
    hub.ask("firmware_update", "confirm",
            "[?] Download and install latest official firmware (4.15.330) first? (y/N):", "prompt.firmware_update",
            {"version": "4.15.330"}, default=False)
    debug("tool", "[+] SUCCESS: Dropbear SSH is ONLINE at 192.168.2.1:22!")
    step("root", "done", f"Root SSH works at {IP}", "root.done", {"ip": IP})
    step("backup", "start", "Backup of the remote's /data, /opt/luadraws and /etc", "backup.remote_saving")
    step("backup", "done", f"Saved and checked: {BACKUP}", "backup.saved", {"path": BACKUP})


def switch():
    if not ask("switch", "The remote restarts on the Linux 6.18 system. Keep it charged and on its USB cable until it "
               "is back (10 to 40 minutes with its backup). Continue?", "prompt.remote_switch", False):
        raise Cancelled("switch")
    step("kernel6", "start", "Installing what the switch needs on the original kernel", "kernel6.remote_preparing")
    debug("tool", "$ deploy_remote.py --ip 192.168.2.1")
    step("kernel6", "progress", "Switching to the Linux 6.18 system", "kernel6.switching")
    debug("tool", "$ install_remote_kernel6.py 192.168.2.1 --yes")
    idle(0.2)
    step("kernel6", "done", "The remote runs the Linux 6.18 system", "kernel6.remote_done")


def network_up():
    step("network", "skipped", f"The remote answers at {IP}", "network.remote_up", {"ip": IP})


def deploy_verify(paired=True):
    step("deploy", "start", "Deploying Harmony-NG", "deploy.deploying")
    debug("tool", "$ deploy_remote.py --ip 192.168.2.1")
    step("deploy", "done", "Harmony-NG deployed", "deploy.done")
    step("verify", "start", "Checking that remote_ui runs", "verify.remote_checking")
    debug("ssh", "$ echo pid=$(pidof remote_ui); md5sum /data/remote_ui")
    reply("pid=412\n3f2a…  /data/remote_ui" + ("\npaired" if paired else ""))
    if paired:
        step("verify", "done", f"remote_ui {VERSION} runs; the remote is paired with a Hub", "verify.remote_paired",
             {"version": VERSION})
    else:
        step("verify", "done", f"remote_ui {VERSION} runs; the remote is not paired with a Hub yet",
             "verify.remote_unpaired", {"version": VERSION})
    return paired


def slow_backup(skip_file):
    """A backup over a slow USB link, until it is skipped; there is no other one"""
    detect_stock()
    message = "Opening the remote (SSH access, backup of its original files)", "root.remote_rooting"
    step("root", "start", *message)
    debug("tool", "$ setup_remote.py --key /home/user/.ssh/harmony_owner_ed25519")
    step("root", "progress", *message, speed={"up_kbps": 24, "down_kbps": 21, "slow": True})
    send("log", level="warn", message="The USB link is slow (21 KB/s).")
    step("root", "progress", *message, skippable=True)
    done = 0
    while not (skip_file and os.path.exists(skip_file)):
        done += 21 * 1024
        step("root", "progress", *message, skippable=True, done_bytes=done)
        idle(1 if hub.DELAY else 0.05)
    os.remove(skip_file)
    if not hub.ask("tool_confirm", "confirm", "[!] This remote's original files (/data, /opt/luadraws, /etc) are backed "
                   "up only now, before Harmony-NG changes them, and no backup on this computer can be told to be this "
                   "remote's: without one there is no way back to them. Go on without a backup? [y/N]", None,
                   default=False):
        raise Cancelled("tool_confirm")
    step("root", "progress", *message)
    step("root", "done", f"Root SSH works at {IP}", "root.done", {"ip": IP})
    step("backup", "skipped", "Skipped: no backup for a way back is on this computer", "backup.skipped_none")


def play(scenario, skip_file=None):
    """(backup, paired) of a run that ends well"""
    if scenario == "slow_backup":
        slow_backup(skip_file)
        switch()
        return None, deploy_verify()
    if scenario in ("ok", "unpaired"):
        detect_stock()
        root_and_backup()
        switch()
        return BACKUP, deploy_verify(paired=scenario == "ok")
    if scenario == "update":
        step("detect", "start", "Looking for the remote on USB", "detect.remote_looking")
        debug("ssh", "$ uname -r")
        reply("6.18.2-harmony")
        step("detect", "done", "The remote answers over SSH (Linux 6.18 system)", "detect.remote_ssh_system")
        network_up()
        step("root", "skipped", "Root SSH already works", "root.ssh_works")
        step("backup", "skipped", "The remote already runs the Linux 6.18 system", "backup.remote_system")
        step("kernel6", "start", "Updating the Linux 6.18 system", "kernel6.updating")
        step("kernel6", "done", "The remote runs the Linux 6.18 system", "kernel6.remote_done")
        return None, deploy_verify()
    if scenario == "no_answer":
        step("detect", "start", "Looking for the remote on USB", "detect.remote_looking")
        reply("USB_ETHERNET: RNDIS/Ethernet Gadget, SSH False, web False")
        step("detect", "done", "Remote on USB; its USB network does not answer yet", "detect.remote_network")
        step("network", "start", "Waiting for the remote's USB network", "network.remote_waiting")
        restart = ("Restart the remote with the USB cable plugged in (a remote set up with an older release may give "
                   "this computer no address until then), then run the install again.")
        raise Failed(error("no_answer", f"The remote's USB network is there, but the remote does not answer at {IP}.",
                           "error.remote_no_answer", restart, "hint.remote_no_answer", {"ip": IP}))
    if scenario == "driver":
        step("detect", "start", "Looking for the remote on USB", "detect.remote_looking")
        step("detect", "done", "Remote on USB; its USB network does not answer yet", "detect.remote_network")
        step("network", "start", "Waiting for the remote's USB network", "network.remote_waiting")
        step("network", "progress", "Windows needs the remote's USB network driver", "network.remote_driver")
        if not ask("driver", "Install the USB network driver for the remote now? Windows asks for administrator "
                   "rights.", "prompt.remote_driver", True):
            raise Failed(error("usb_driver", "The remote's USB network has no driver on this computer.",
                               "error.remote_driver", "Install the driver (Windows asks for administrator rights), "
                               "then run the install again.", "hint.remote_driver"))
        step("network", "done", f"The remote answers at {IP}", "network.remote_up", {"ip": IP})
        root_and_backup()
        switch()
        return BACKUP, deploy_verify()
    if scenario == "kernel6_fail":
        detect_stock()
        root_and_backup()
        ask("switch", "The remote restarts on the Linux 6.18 system. Continue?", "prompt.remote_switch", False)
        step("kernel6", "start", "Installing what the switch needs on the original kernel", "kernel6.remote_preparing")
        step("kernel6", "progress", "Switching to the Linux 6.18 system", "kernel6.switching")
        raise Failed(error("kernel6_failed", "install_remote_kernel6.py stopped (exit status 1); see its output.",
                           "error.remote_kernel6_failed", "Read the last lines of the log: when they say the kernel "
                           "write failed, do not restart the remote and run the install again at once.",
                           "hint.remote_kernel_write", {"status": 1}))
    detect_stock()   # interrupted: waits in the root step for the stop
    step("root", "start", "Opening the remote (SSH access, backup of its original files)", "root.remote_rooting")
    idle(30)
    return None, False


def resume_hint():
    return "Run the install again: it checks the remote and skips the steps already done.", "hint.remote_resume"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--json", action="store_true", required=True)
    parser.add_argument("--usb-state", action="store_true")
    parser.add_argument("--scenario", choices=SCENARIOS, default=os.environ.get("FAKE_INSTALL_REMOTE_SCENARIO", "ok"))
    parser.add_argument("--skip-file")
    parser.add_argument("--no-backup", action="store_true")
    args = parser.parse_args()
    if args.usb_state:
        send("usb", hub=os.environ.get("FAKE_INSTALL_REMOTE_HUB") == "1")
        return 0
    print(f"fake install_remote: scenario {args.scenario}", file=sys.stderr)
    try:
        backup, paired = play(args.scenario, args.skip_file)
    except Failed as failed:
        step(hub.current, "failed", failed.error["message"], failed.error.get("key"), failed.error.get("params"))
        send("result", status="failed", error=failed.error)
        return 1
    except Cancelled:
        send("result", status="cancelled",
             error=error("cancelled", "Cancelled: nothing more was done.", "error.cancelled", *resume_hint()))
        return 2
    except KeyboardInterrupt:
        step(hub.current, "failed", "Interrupted", "error.interrupted_step")
        send("result", status="cancelled",
             error=error("interrupted", "Interrupted.", "error.interrupted", *resume_hint()))
        return 2
    send("result", status="ok", remote={"address": IP, "version": VERSION, "paired": paired},
         **({"backup": backup} if backup else {}), **({"rollback": "none"} if args.scenario == "slow_backup" else {}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
