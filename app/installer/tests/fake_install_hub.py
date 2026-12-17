#!/usr/bin/env python3
"""A stand-in for tools/install_hub.py --json that plays scripted scenarios.

It speaks contract version 1 (one JSON object per line on stdout, answers on stdin) and touches
nothing: the installer app's tests and screenshots run against it, never against a Hub.

    fake_install_hub.py --json [--scenario NAME]

The scenario can also come from FAKE_INSTALL_HUB_SCENARIO; FAKE_INSTALL_HUB_DELAY waits that many
seconds between events, for screenshots.
"""

import argparse
import json
import os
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
)
# What the script keeps of a long Hub reply, then " … (+N bytes)".
REPLY_LIMIT = 2048
DELAY = float(os.environ.get("FAKE_INSTALL_HUB_DELAY", "0"))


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
    send("step", id=step_id, status=status, message=message, **extra)


def ask(prompt_id, kind, label, **extra):
    send("prompt", id=prompt_id, kind=kind, label=label, **extra)
    line = sys.stdin.readline()
    if not line:
        sys.exit("stdin closed")
    reply = json.loads(line)
    if reply.get("id") != prompt_id:
        sys.exit(f"answer for {reply.get('id')!r}, expected {prompt_id!r}")
    if reply.get("cancel"):
        send("result", status="cancelled")
        sys.exit(1)
    return reply["value"]


def detect():
    step("detect", "start", "Looking for a Hub on USB and on the network")
    debug("usb", "HID 046d:c129 → GET_REPORT 0x01")
    reply("0x01 0x10 harmony hub 4.15.250")
    link = ask(
        "link",
        "choice",
        "How is the Hub connected?",
        choices=[
            {"value": "usb", "label": "USB cable"},
            {"value": "lan", "label": "Network (LAN)"},
        ],
        default="usb",
    )
    step("detect", "done", f"Harmony Hub found ({link.upper()})")


def wifi():
    step("wifi", "start", "Wi-Fi details for the Hub")
    ssid = ask("wifi_ssid", "text", "Wi-Fi network name", default="Home")
    password = ask("wifi_password", "secret", "Wi-Fi password")
    send("log", level="info", message=f"Wi-Fi {ssid}: password of {len(password)} characters")
    step("wifi", "done", f"Hub joins {ssid}")


def install(start_at="root"):
    order = ["root", "backup", "kernel6", "deploy", "verify"]
    for step_id in order[: order.index(start_at)]:
        step(step_id, "skipped", "Already done on this Hub")
    if start_at == "root":
        step("root", "start", "Opening a root shell")
        debug("tool", "root_hub_usb.py: loading the root image")
        debug("ssh", "$ cat /etc/version")
        reply("4.15.250")
        step("root", "done", "Root shell open")
        step("backup", "start", "Saving the stock firmware")
        debug("ssh", "$ cat /proc/mtd")
        # A long reply, which the script cuts.
        reply("\n".join(f"mtd{n}: 00800000 00020000 \"part{n}\"" for n in range(120)))
        for percent in (25, 50, 75, 100):
            step("backup", "progress", "Saving the stock firmware", percent=percent)
        step("backup", "done", "Stock backup verified")
    if start_at in ("root", "backup", "kernel6"):
        if not ask("deploy", "confirm", "Install Harmony-NG on this Hub now?", default="true"):
            send("result", status="cancelled")
            sys.exit(1)
        step("kernel6", "start", "Writing the Linux 6.18 system")
        debug("tool", "install_kernel6.py --no-deploy")
        step("kernel6", "progress", "Writing the Linux 6.18 system", percent=40)
        step("kernel6", "done", "Linux 6.18 written")
    if start_at in ("root", "backup", "kernel6", "deploy"):
        step("deploy", "start", "Copying Harmony-NG to the Hub")
        step("deploy", "progress", "Copying Harmony-NG to the Hub", percent=60)
        step("deploy", "done", "Harmony-NG installed")
    step("verify", "start", "Waiting for the Hub's services")
    debug("http", "GET http://192.0.2.10/app/")
    reply("200 OK (1532 bytes)")
    step("verify", "done", "The web UI answers")
    send(
        "result",
        status="ok",
        hub={"address": "192.0.2.10", "web_ui": "http://192.0.2.10/app/"},
        backup="/home/user/harmony-ng-backups/hub-stock.tar",
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--json", action="store_true", required=True)
    parser.add_argument(
        "--scenario",
        choices=SCENARIOS,
        default=os.environ.get("FAKE_INSTALL_HUB_SCENARIO", "ok"),
    )
    scenario = parser.parse_args().scenario
    print(f"fake install_hub: scenario {scenario}", file=sys.stderr)

    if scenario == "ok":
        detect()
        wifi()
        install()
    elif scenario == "fail_root":
        step("detect", "start", "Looking for a Hub")
        step("detect", "done", "Harmony Hub found (USB)")
        step("wifi", "skipped", "Wi-Fi already set")
        step("root", "start", "Opening a root shell")
        send("log", level="error", message="The Hub did not answer on USB")
        step("root", "failed", "The Hub did not answer")
        send(
            "result",
            status="failed",
            error={
                "step": "root",
                "code": "usb_timeout",
                "message": "The Hub did not answer on USB.",
                "hint": "Unplug the Hub, wait 10 seconds, plug it in again and retry.",
            },
        )
        sys.exit(1)
    elif scenario == "cancel_wifi":
        step("detect", "start", "Looking for a Hub")
        step("detect", "done", "Harmony Hub found (USB)")
        wifi()
    elif scenario == "resume":
        step("detect", "start", "Looking for a Hub")
        step("detect", "done", "Harmony Hub found (LAN)")
        step("wifi", "skipped", "Already done on this Hub")
        if not ask("deploy", "confirm", "Install Harmony-NG on this Hub now?", default="true"):
            send("result", status="cancelled")
            sys.exit(1)
        install(start_at="deploy")
    elif scenario == "tool_confirm":
        # A yes/no question a tool asked, relayed by the script.
        step("detect", "done", "Harmony Hub found (USB)")
        step("backup", "start", "Saving the stock firmware")
        debug("tool", "backup_hub.py: a backup of this Hub already exists")
        keep = ask("tool_confirm", "confirm", "A backup of this Hub exists. Keep it and skip this step?")
        send("log", level="info", message=f"tool_confirm answered {'yes' if keep else 'no'}")
        step("backup", "skipped" if keep else "done", "Stock backup kept" if keep else "Stock backup verified")
        send("result", status="ok", hub={"address": "192.0.2.10", "web_ui": "http://192.0.2.10/app/"})
    elif scenario == "fallback_wifi":
        step("wifi", "start", "Wi-Fi details for the Hub")
        ssid = ask("fallback_wifi_ssid", "text", "Fallback Wi-Fi network name")
        password = ask("fallback_wifi_password", "secret", "Fallback Wi-Fi password")
        send("log", level="info", message=f"fallback Wi-Fi {ssid}: password of {len(password)} characters")
        step("wifi", "done", f"Fallback network {ssid} set")
        send("result", status="ok", hub={"address": "192.0.2.10", "web_ui": "http://192.0.2.10/app/"})
    elif scenario == "no_ssh_client":
        step("detect", "start", "Looking for a Hub")
        send("log", level="error", source="tool", message="ssh: command not found")
        step("detect", "failed", "No SSH client on this computer")
        send(
            "result",
            status="failed",
            error={
                "step": "detect",
                "code": "no_ssh_client",
                "message": "This computer has no SSH client.",
                "hint": "Install OpenSSH, then run the install again.",
            },
        )
        sys.exit(1)
    elif scenario == "kernel6_required":
        step("detect", "done", "Harmony Hub found (USB)")
        for step_id in ("wifi", "root", "backup"):
            step(step_id, "skipped", "Already done on this Hub")
        step("kernel6", "failed", "This Hub runs the stock kernel")
        send(
            "result",
            status="failed",
            error={
                "step": "kernel6",
                "code": "kernel6_required",
                "message": "Harmony-NG needs the Linux 6.18 system on this Hub.",
                "hint": "Run the install again without --no-kernel6.",
            },
        )
        sys.exit(1)
    elif scenario == "invalid_line":
        step("detect", "start", "Looking for a Hub")
        print("Rooting the Hub...", flush=True)
        time.sleep(30)
    elif scenario == "unknown_version":
        print(json.dumps({"v": 2, "type": "step", "id": "detect", "status": "start"}), flush=True)
        time.sleep(30)
    elif scenario == "no_result":
        step("detect", "start", "Looking for a Hub")
        sys.exit(3)
    elif scenario == "hang":
        step("detect", "start", "Looking for a Hub")
        time.sleep(60)


if __name__ == "__main__":
    main()
