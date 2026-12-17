#!/usr/bin/env python3
"""A stand-in for tools/install_hub.py --json that plays scripted scenarios.

It speaks the script's contract (docs/INSTALL_HUB_EVENTS.md: one JSON object per line on stdout,
answers on stdin) with the script's own prompt ids and value types, and touches nothing: the
installer app's tests and screenshots run against it, never against a Hub.

    fake_install_hub.py --json [--scenario NAME] [--hub-ip ADDRESS] [--start-fresh]

The scenario can also come from FAKE_INSTALL_HUB_SCENARIO; FAKE_INSTALL_HUB_DELAY waits that many
seconds between events, for screenshots. Like install_hub.py, a SIGINT ends the run with a
`cancelled` result of code `interrupted`.
"""

import argparse
import json
import os
import select
import signal
import sys
import time

SCENARIOS = (
    "ok",
    "fail_root",
    "cancel_wifi",
    "resume",
    "invalid_line",
    "unknown_version",
    "no_result",
    "hang",
    "kernel6_required",
    "tool_confirm",
    "fallback_wifi",
    "no_ssh_client",
    "interrupted",
    "deaf",
    "bad_line_in_deploy",
    "deaf_bad_line",
    "kernel6_slow_stop",
    "deploy_slow_stop",
    "prompt_misses_sigint",
)
# How long a stopped tool takes to end its step: install_kernel6.py past the tests' grace period,
# deploy_hub.py within it.
KERNEL_STOP_SECONDS = 4
DEPLOY_STOP_SECONDS = 1
# What the script keeps of a long Hub reply, then " … (+N bytes)".
REPLY_LIMIT = 2048
HUB = "192.0.2.10"
DELAY = float(os.environ.get("FAKE_INSTALL_HUB_DELAY", "0"))


class Cancelled(Exception):
    """A prompt was cancelled."""


class Failed(Exception):
    def __init__(self, code, message, hint):
        super().__init__(message)
        self.code, self.message, self.hint = code, message, hint


current = "detect"
# The Hub's address once the run knows it: install_hub.py names it in every result from then on.
known = None


# A long sleep or read is done in short slices: CPython runs a signal's handler only between two
# bytecodes, so a SIGINT that lands just before a long blocking call would wait for its end. The
# runner sends one right after a line it refuses, which is just that moment.
SLICE = 0.05


def idle(seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        time.sleep(SLICE)


def wait_for_input():
    if os.name != "nt":  # select() cannot wait on a pipe on Windows, which has no SIGINT here
        while not select.select([sys.stdin], [], [], SLICE)[0]:
            pass


def send(event_type, **fields):
    print(json.dumps({"v": 1, "type": event_type, **fields}), flush=True)
    time.sleep(DELAY)


def debug(source, message):
    send("log", level="debug", source=source, message=message)


def reply(text):
    """A Hub reply as the script sends it: cut to about 2 KiB."""
    data = text.encode()
    if len(data) > REPLY_LIMIT:
        cut = data[:REPLY_LIMIT].decode(errors="ignore")
        text = f"{cut} … (+{len(data) - REPLY_LIMIT} bytes)"
    debug("hub", text)


def step(step_id, status, message, **extra):
    global current
    current = step_id
    send("step", id=step_id, status=status, message=message, **extra)


def ask(prompt_id, kind, label, blocking=False, **extra):
    send("prompt", id=prompt_id, kind=kind, label=label, **extra)
    if not blocking:
        wait_for_input()
    line = sys.stdin.readline()
    if not line:
        raise Cancelled("the input ended")
    answer = json.loads(line)
    if answer.get("id") != prompt_id:
        sys.exit(f"answer for {answer.get('id')!r}, expected {prompt_id!r}")
    if answer.get("cancel"):
        raise Cancelled(prompt_id)
    return answer["value"]


def know(address):
    global known
    known = address


def skip_done(steps):
    for step_id in steps:
        step(step_id, "skipped", "Already done on this Hub")


def detect():
    step("detect", "start", "Looking for the Hub")
    debug("usb", "HID 046d:c129 → GET_REPORT 0x01")
    reply("0x01 0x10 harmony hub 4.15.250")
    method = ask(
        "method",
        "choice",
        "How is the Hub connected?",
        default="usb",
        choices=[
            {"value": "usb", "label": "USB cable (Harmony Hub)"},
            {"value": "lan", "label": "Network only (Harmony Pro 2400)"},
        ],
    )
    if method == "lan":
        know(HUB)
    step("detect", "done", "Hub on USB" if method == "usb" else f"Hub on the network at {HUB}")


def wifi():
    step("wifi", "start", "Wi-Fi settings")
    if not ask("wifi_setup", "confirm", "Set the Hub's Wi-Fi now?", default=False):
        step("wifi", "skipped", "The Hub keeps its Wi-Fi")
        return
    ssid = ask("wifi_ssid", "text", "Wi-Fi network name (2.4 GHz)")
    password = ask("wifi_password", "secret", f"Wi-Fi password for '{ssid}'")
    send("log", level="info", message=f"Wi-Fi {ssid}: password of {len(password)} characters")
    step("wifi", "done", f"The root step sends the settings for '{ssid}' over USB")


def root_and_backup():
    step("root", "start", "Opening a root shell")
    debug("tool", "root_hub_usb.py: loading the root image")
    debug("ssh", "$ cat /etc/version")
    reply("4.15.250")
    # A Hub rooted over USB joins the network: from here the script knows its address.
    know(HUB)
    step("root", "done", "Root shell open")
    step("backup", "start", "Saving the stock firmware")
    debug("ssh", "$ cat /proc/mtd")
    # A long reply, which the script cuts.
    reply("\n".join(f'mtd{n}: 00800000 00020000 "part{n}"' for n in range(120)))
    for percent in (25, 50, 75, 100):
        step("backup", "progress", "Saving the stock firmware", percent=percent)
    step("backup", "done", "Saved and checked: /home/user/harmony-ng-backups/hub-stock.tar")


def kernel6_deploy_verify():
    if not ask(
        "battery",
        "confirm",
        "Is the Hub powered from a battery-backed source? A power cut while the kernel is written "
        "can brick it.",
        default=False,
    ):
        raise Cancelled("battery")
    step("kernel6", "start", "Switching to the Linux 6.18 system")
    debug("tool", "install_kernel6.py --no-deploy --yes")
    step("kernel6", "progress", "Switching to the Linux 6.18 system", percent=40)
    step("kernel6", "done", "Linux 6.18 written")
    step("deploy", "start", "Copying Harmony-NG to the Hub")
    step("deploy", "progress", "Copying Harmony-NG to the Hub", percent=60)
    step("deploy", "done", "Harmony-NG installed")
    step("verify", "start", "Waiting for the Hub's services")
    debug("http", f"GET http://{HUB}/app/")
    reply("HTTP 200")
    step("verify", "done", "Services run and the web UI answers")


def catch_sigint():
    """A SIGINT from now on only sets the returned flag: one sent before the step's events are
    read must not end the run early. A plain flag, not a threading.Event: the handler runs in the
    main thread, which may hold the Event's lock at that moment."""
    stop = []
    signal.signal(signal.SIGINT, lambda *_: stop.append(True))
    return stop


def slow_stop(stop, cleanup, seconds, status):
    """Runs until SIGINT, then ends the step after the tool's cleanup and says the run stopped."""
    know(HUB)
    end = time.monotonic() + 60
    while not stop and time.monotonic() < end:
        time.sleep(SLICE)
    debug("tool", cleanup)
    time.sleep(seconds)
    step(current, status, "Ended its step" if status == "done" else "Stopped")
    send("result", status="cancelled", **named(),
         error={"step": current, "code": "interrupted",
                "message": "Stopped once the tool had ended its step.", "hint": rerun_hint()})
    sys.exit(2)


def play(scenario, hub_ip):
    know(hub_ip)
    if scenario == "ok":
        detect()
        wifi()
        root_and_backup()
        kernel6_deploy_verify()
    elif scenario == "fail_root":
        step("detect", "done", "Hub on USB")
        step("wifi", "skipped", "The Hub keeps its Wi-Fi")
        step("root", "start", "Opening a root shell")
        send("log", level="error", source="usb", message="The Hub did not answer on USB")
        raise Failed(
            "root_failed",
            "The Hub did not answer on USB.",
            "Unplug the Hub, wait 10 seconds, plug it in again and retry.",
        )
    elif scenario == "cancel_wifi":
        step("detect", "done", "Hub on USB")
        wifi()
    elif scenario == "resume":
        # A run that names the Hub (--hub-ip) finds what is done on it already.
        where = f"Hub at {hub_ip} answers over SSH" if hub_ip else "Hub on the network"
        step("detect", "done", where)
        skip_done(["wifi", "root", "backup"])
        kernel6_deploy_verify()
    elif scenario == "kernel6_required":
        know(HUB)
        step("detect", "done", f"Hub at {HUB} answers over SSH")
        skip_done(["wifi", "root", "backup"])
        step("kernel6", "start", "Checking the kernel")
        raise Failed(
            "kernel6_required",
            "This Harmony-NG needs the Linux 6.18 system; the Hub runs the stock kernel.",
            "Run the install again with the Linux 6.18 system.",
        )
    elif scenario == "tool_confirm":
        # A yes/no question a tool asked, relayed by the script.
        step("detect", "done", "Hub on USB")
        step("backup", "start", "Saving the stock firmware")
        debug("tool", "backup_hub.py: a backup of this Hub already exists")
        keep = ask(
            "tool_confirm",
            "confirm",
            "A backup of this Hub exists. Keep it and skip this step? [Y/n]",
            default=True,
        )
        send("log", level="info", message=f"tool_confirm answered {'yes' if keep else 'no'}")
        step("backup", "skipped" if keep else "done", "Kept" if keep else "Saved and checked")
    elif scenario == "fallback_wifi":
        step("wifi", "start", "Wi-Fi settings")
        ssid = ask("fallback_wifi_ssid", "text", "Fallback Wi-Fi network name")
        password = ask("fallback_wifi_password", "secret", "Fallback Wi-Fi password")
        send("log", level="info", message=f"fallback Wi-Fi {ssid}: password of {len(password)} characters")
        step("wifi", "done", f"Fallback network {ssid} set")
    elif scenario == "no_ssh_client":
        step("detect", "start", "Looking for the Hub")
        send("log", level="error", source="tool", message="ssh: command not found")
        raise Failed("no_ssh_client", "This computer has no SSH client.", "Install OpenSSH, then run the install again.")
    elif scenario == "interrupted":
        know(HUB)
        step("detect", "done", f"Hub at {HUB} answers over SSH")
        skip_done(["wifi", "root", "backup"])
        step("kernel6", "start", "Switching to the Linux 6.18 system")
        idle(60)
    elif scenario == "kernel6_slow_stop":
        # As install_hub.py: install_kernel6.py gets no SIGINT and is waited for until it ends its
        # step, however long that takes.
        stop = catch_sigint()
        skip_done(["wifi", "root", "backup"])
        step("kernel6", "start", "Switching to the Linux 6.18 system")
        step("kernel6", "progress", "Switching to the Linux 6.18 system", percent=40)
        slow_stop(stop, "install_kernel6.py: finishing the kernel write", KERNEL_STOP_SECONDS, "done")
    elif scenario == "deploy_slow_stop":
        # As install_hub.py: the deploy gets one SIGINT and a moment to start the services again.
        stop = catch_sigint()
        skip_done(["wifi", "root", "backup", "kernel6"])
        step("deploy", "start", "Copying Harmony-NG to the Hub")
        slow_stop(stop, "deploy_hub.py: starting the Hub's services again", DEPLOY_STOP_SECONDS, "failed")
    elif scenario == "prompt_misses_sigint":
        # As install_hub.py when a SIGINT lands just before it reads an answer: the read goes on
        # until a line comes or the input ends.
        catch_sigint()
        step("detect", "start", "Looking for the Hub")
        method = ask("method", "choice", "How is the Hub connected?", blocking=True,
                     choices=[{"value": "usb", "label": "USB"}, {"value": "lan", "label": "Network"}])
        if method == "lan":
            # Busy a moment before the next prompt: a stop meanwhile finds no prompt open.
            time.sleep(1)
            ask("hub_ip", "text", "The Hub's IP address on your network", blocking=True)
    elif scenario == "deaf":
        # A script that ignores SIGINT: only the kill after the grace period ends it.
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        step("detect", "start", "Looking for the Hub")
        idle(60)
    elif scenario == "bad_line_in_deploy":
        know(HUB)
        step("detect", "done", f"Hub at {HUB} answers over SSH")
        skip_done(["wifi", "root", "backup", "kernel6"])
        step("deploy", "start", "Copying Harmony-NG to the Hub")
        # A default of the wrong type for a confirm: the app refuses the line.
        ask("icons", "confirm", "Download the icon pack?", default="yes")
    elif scenario == "deaf_bad_line":
        # A bad line from a script that ignores SIGINT: the kill after the grace period ends it.
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        step("detect", "start", "Looking for the Hub")
        print("Rooting the Hub...", flush=True)
        idle(60)
    elif scenario == "invalid_line":
        step("detect", "start", "Looking for the Hub")
        # Longer than the part of a refused line the app logs.
        print("Rooting the Hub" + "." * 400, flush=True)
        idle(30)
    elif scenario == "unknown_version":
        print(json.dumps({"v": 2, "type": "step", "id": "detect", "status": "start"}), flush=True)
        idle(30)
    elif scenario == "no_result":
        step("detect", "start", "Looking for the Hub")
        sys.exit(3)
    elif scenario == "hang":
        step("detect", "start", "Looking for the Hub")
        idle(60)


def rerun_hint():
    """How to go on, as install_hub.py --json words it: no command, the skip only with an address."""
    if current == "kernel6":
        return ("Read the last lines of the log: when it says the kernel write failed, do not restart the Hub "
                "and run the install again at once.")
    return "Run the install again: it checks the Hub and skips the steps already done." if known else "Run the install again."


def named():
    """The Hub of a failed or cancelled result: its address alone, once known."""
    return {"hub": {"address": known}} if known else {}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--json", action="store_true", required=True)
    parser.add_argument(
        "--scenario",
        choices=SCENARIOS,
        default=os.environ.get("FAKE_INSTALL_HUB_SCENARIO", "ok"),
    )
    parser.add_argument("--hub-ip")
    parser.add_argument("--start-fresh", action="store_true")
    args = parser.parse_args()
    print(f"fake install_hub: scenario {args.scenario}, hub-ip {args.hub_ip}, start-fresh {args.start_fresh}",
          file=sys.stderr)
    try:
        play(args.scenario, args.hub_ip)
    except Failed as error:
        step(current, "failed", error.message)
        send("result", status="failed", **named(),
             error={"step": current, "code": error.code, "message": error.message, "hint": error.hint})
        return 1
    except Cancelled as reason:
        print(f"fake install_hub: cancelled ({reason})", file=sys.stderr)
        send("result", status="cancelled", **named(),
             error={"step": current, "code": "cancelled", "message": "Cancelled: nothing more was done.", "hint": rerun_hint()})
        return 2
    except KeyboardInterrupt:
        step(current, "failed", "Interrupted")
        # After a stdout write, so a test that finds this line knows the script could still write.
        print("fake install_hub: interrupted (SIGINT)", file=sys.stderr)
        send("result", status="cancelled", **named(),
             error={"step": current, "code": "interrupted", "message": "Interrupted.", "hint": rerun_hint()})
        return 2
    send(
        "result",
        status="ok",
        hub={"address": HUB, "web_ui": f"http://{HUB}/app/"},
        backup="/home/user/harmony-ng-backups/hub-stock.tar",
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
