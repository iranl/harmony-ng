#!/usr/bin/env python3
"""A stand-in for tools/install_hub.py --json that plays scripted scenarios.

It speaks the script's contract (docs/INSTALL_HUB_EVENTS.md: one JSON object per line on stdout,
answers on stdin) with the script's own prompt ids, value types and message keys, and touches
nothing: the installer app's tests and screenshots run against it, never against a Hub.

    fake_install_hub.py --json [--scenario NAME] [--hub-ip ADDRESS] [--start-fresh] [--uboot-ng]
    fake_install_hub.py --discover --json [--discovery NAME]

The scenario can also come from FAKE_INSTALL_HUB_SCENARIO, the Hubs --discover names from
FAKE_INSTALL_HUB_DISCOVERY (DISCOVERIES; none by default); FAKE_INSTALL_HUB_DELAY waits that many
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
    "network_choice",
    "ng_no_ssh",
)
# The Hubs on the network, as --discover names them: Harmony-NG first, then by name.
LIVING_ROOM = {"kind": "ng", "address": "192.0.2.10", "name": "Living Room", "version": "4.1.0"}
BEDROOM = {"kind": "ng", "address": "192.0.2.11", "name": "Bedroom", "version": "4.0.0"}
STOCK = {"kind": "stock", "address": "192.0.2.20", "name": "Harmony Hub", "version": "4.15.600"}
DISCOVERIES = {
    "none": [],
    "ng": [LIVING_ROOM],
    "stock": [STOCK],
    "several": [BEDROOM, LIVING_ROOM, STOCK],
    "no_version": [{**LIVING_ROOM, "version": None}, {**STOCK, "version": None}],
    "bad_lines": [LIVING_ROOM],   # after lines that are not hub events
    "hang": [LIVING_ROOM],        # then never ends
}
# How long a stopped tool takes to end its step: install_kernel6.py's kernel write past the tests'
# grace period, deploy_hub.py within it.
KERNEL_STOP_SECONDS = 4
DEPLOY_STOP_SECONDS = 1
# What the script keeps of a long Hub reply, then " … (+N bytes)".
REPLY_LIMIT = 2048
HUB = "192.0.2.10"
DELAY = float(os.environ.get("FAKE_INSTALL_HUB_DELAY", "0"))


class Cancelled(Exception):
    """A prompt was cancelled."""


class Failed(Exception):
    def __init__(self, error):
        super().__init__(error["message"])
        self.error = error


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


def keyed(key, params=None):
    """A message key and its params, as install_hub.py sends them with a text"""
    return {"key": key, **({"params": params} if params else {})}


def step(step_id, status, message, key=None, params=None, **extra):
    """key None: a text without its key, which the window shows in English"""
    global current
    current = step_id
    send("step", id=step_id, status=status, message=message, **(keyed(key, params) if key else {}), **extra)


def error(code, message, key, hint, hint_key, params=None):
    """The error of a result at the current step, with the keys install_hub.py sends (None: none)"""
    return {"step": current, "code": code, "message": message, **(keyed(key, params) if key else {}),
            "hint": hint, **({"hint_key": hint_key} if hint_key else {})}


def ask(prompt_id, kind, label, key=None, params=None, blocking=False, **extra):
    """key None: a tool's question install_hub.py does not know, shown in the tool's words"""
    send("prompt", id=prompt_id, kind=kind, label=label, **(keyed(key, params) if key else {}), **extra)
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


BACKUP = "/home/user/harmony-ng-backups/hub-stock.tar"
# A step done on this Hub already, as install_hub.py skips it
SKIPPED = {
    "wifi": ("Already rooted", "wifi.rooted"),
    "root": ("Root SSH already works", "root.ssh_works"),
    "backup": (f"Taken before: {BACKUP}", "backup.earlier", {"path": BACKUP}),
    "kernel6": ("The Hub already holds this kernel and root file system", "kernel6.unchanged"),
}


def skip_done(steps):
    for step_id in steps:
        step(step_id, "skipped", *SKIPPED[step_id])


METHODS = [
    {"value": "usb", "label": "USB cable (Harmony Hub)", "key": "prompt.method_usb"},
    {"value": "lan", "label": "Network only (Harmony Pro 2400, or a Hub USB does not see)", "key": "prompt.method_lan"},
]


def hub_choice(hub):
    """A Hub found on the network as install_hub.py offers it at the method prompt"""
    params = {"name": hub["name"], "address": hub["address"]}
    if hub["kind"] == "ng":
        label, key = f"Update {hub['name']} at {hub['address']} over the network (Harmony-NG)", "prompt.method_update"
    else:
        label, key = f"Install on {hub['name']} at {hub['address']} (stock firmware)", "prompt.method_install"
    return {"value": f"hub:{hub['address']}", "label": label, "key": key, "params": params}


def detect():
    step("detect", "start", "Looking for the Hub", "detect.looking")
    debug("usb", "HID 046d:c129 → GET_REPORT 0x01")
    reply("0x01 0x10 harmony hub 4.15.250")
    method = ask("method", "choice", "How is the Hub connected?", "prompt.method", default="usb", choices=METHODS)
    if method == "lan":
        know(HUB)
        step("detect", "done", f"Hub on the network at {HUB} (not rooted yet)", "detect.lan", {"ip": HUB})
    else:
        step("detect", "done", "Hub on USB (the root tool finds it)", "detect.usb")


def wifi():
    step("wifi", "start", "Wi-Fi settings", "wifi.settings")
    if not ask("wifi_setup", "confirm", "Set the Hub's Wi-Fi now? (No: it is already on your 2.4 GHz network)",
               "prompt.wifi_setup", default=False):
        step("wifi", "skipped", "The Hub keeps its Wi-Fi (the root tool checks that it is connected)", "wifi.kept")
        return
    ssid = ask("wifi_ssid", "text", "Wi-Fi network name (2.4 GHz)", "prompt.wifi_ssid")
    password = ask("wifi_password", "secret", f"Wi-Fi password for '{ssid}'", "prompt.wifi_password", {"ssid": ssid})
    send("log", level="info", message=f"Wi-Fi {ssid}: password of {len(password)} characters")
    step("wifi", "done", f"The root step sends the settings for '{ssid}' over USB", "wifi.set", {"ssid": ssid})


def root_and_backup():
    step("root", "start", "Rooting the Hub (SSH access, stock backup)", "root.rooting")
    debug("tool", "root_hub_usb.py: loading the root image")
    debug("ssh", "$ cat /etc/version")
    reply("4.15.250")
    # A Hub rooted over USB joins the network: from here the script knows its address.
    know(HUB)
    step("root", "done", f"Root SSH works at {HUB}", "root.done", {"ip": HUB})
    step("backup", "start", "Stock backup of /cache and /data", "backup.saving")
    debug("ssh", "$ cat /proc/mtd")
    # A long reply, which the script cuts.
    reply("\n".join(f'mtd{n}: 00800000 00020000 "part{n}"' for n in range(120)))
    # the counts of a transfer, as install_core.py sends a tool's [progress] lines
    total = 8 * 1024 * 1024
    for percent in (25, 50, 75, 100):
        step("backup", "progress", "Stock backup of /cache and /data", "backup.saving", percent=percent,
             done_bytes=total * percent // 100, total_bytes=total)
    step("backup", "done", f"Saved and checked: {BACKUP}", "backup.saved", {"path": BACKUP})


def kernel6_deploy_verify():
    if not ask(
        "battery",
        "confirm",
        "Is the Hub powered from a battery-backed source (power bank, laptop)? A power cut while the kernel "
        "is written can brick it. Everything in /cache goes (the 6.18 system makes a new one; the deploy "
        "afterwards puts Harmony-NG's files back).",
        "prompt.battery_stock",
        {"note": "Everything in /cache goes (the 6.18 system makes a new one; the deploy afterwards puts "
                 "Harmony-NG's files back)."},
        default=False,
    ):
        raise Cancelled("battery")
    step("kernel6", "start", "Switching to the Linux 6.18 system", "kernel6.switching")
    debug("tool", "install_kernel6.py --no-deploy --yes")
    step("kernel6", "progress", "Switching to the Linux 6.18 system", "kernel6.switching", percent=40)
    # the first boot: its time against its limit
    step("kernel6", "progress", "Switching to the Linux 6.18 system", "kernel6.switching", elapsed_s=42,
         limit_s=600)
    step("kernel6", "done", "The Hub runs the Linux 6.18 system", "kernel6.done")
    step("deploy", "start", "Deploying Harmony-NG", "deploy.deploying")
    step("deploy", "progress", "Deploying Harmony-NG", "deploy.deploying", percent=60)
    step("deploy", "done", "Harmony-NG deployed", "deploy.done")
    step("verify", "start", "Checking the services and the web UI", "verify.checking")
    debug("http", f"GET http://{HUB}/app/")
    reply("HTTP 200")
    step("verify", "done", "Services run and the web UI answers", "verify.done")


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
         error=error("interrupted", "Stopped once the tool had ended its step.", None, *rerun_hint()))
    sys.exit(2)


def play(scenario, hub_ip):
    know(hub_ip)
    if scenario == "ok":
        detect()
        wifi()
        root_and_backup()
        kernel6_deploy_verify()
    elif scenario == "fail_root":
        step("detect", "done", "Hub on USB (the root tool finds it)", "detect.usb")
        step("wifi", "skipped", "The Hub keeps its Wi-Fi (the root tool checks that it is connected)", "wifi.kept")
        step("root", "start", "Rooting the Hub (SSH access, stock backup)", "root.rooting")
        send("log", level="error", source="usb", message="The Hub did not answer on USB")
        raise Failed(error("root_failed", "The root tool stopped (exit status 1); see its output.", "error.root_failed",
                           "Fix the cause it names, then run the install again.", "hint.root_failed", {"status": 1}))
    elif scenario == "cancel_wifi":
        step("detect", "done", "Hub on USB")
        wifi()
    elif scenario == "resume":
        # A run that names the Hub (--hub-ip) finds what is done on it already.
        where = f"Hub at {hub_ip} answers over SSH" if hub_ip else "Hub on the network"
        step("detect", "done", where)
        skip_done(["wifi", "root", "backup"])
        kernel6_deploy_verify()
    elif scenario == "network_choice":
        # No address: the Hubs on the network come first; a stock Hub there too keeps USB offered
        step("detect", "start", "Looking for the Hub", "detect.looking")
        step("detect", "progress", "Looking for Hubs on the network", "detect.searching")
        debug("lan", "mDNS _harmony-ng._tcp.local, SSDP urn:myharmony-com:device:harmony:1")
        reply(f"Living Room at {LIVING_ROOM['address']} (Harmony-NG 4.1.0)")
        method = ask("method", "choice", "How is the Hub connected?", "prompt.method",
                     default="usb",
                     choices=[hub_choice(LIVING_ROOM), hub_choice(STOCK), *METHODS])
        address = method.removeprefix("hub:") if method.startswith("hub:") else HUB
        know(address)
        step("detect", "done", f"Hub at {address} answers over SSH (Linux 6.18 system)", "detect.ssh_system",
             {"ip": address})
        skip_done(["wifi", "root", "backup"])
        kernel6_deploy_verify()
    elif scenario == "ng_no_ssh":
        step("detect", "start", "Looking for the Hub", "detect.looking")
        debug("ssh", "$ uname -r")
        reply("Permission denied (publickey).")
        raise Failed(error("ng_no_ssh", f"Living Room at {hub_ip} runs Harmony-NG, but root does not log in over SSH "
                           "from this computer.", "error.ng_no_ssh",
                           "Run the install on the computer that installed Harmony-NG on this Hub: it has the Hub's "
                           "SSH key. If the Hub has just restarted, wait a minute and try again.", "hint.ng_no_ssh", {"name": "Living Room", "ip": hub_ip}))
    elif scenario == "kernel6_required":
        know(HUB)
        step("detect", "done", f"Hub at {HUB} answers over SSH (stock system, rooted)", "detect.ssh_rooted",
             {"ip": HUB})
        skip_done(["wifi", "root", "backup"])
        global current
        current = "kernel6"   # as install_hub.py: the check fails before the step starts
        raise Failed(error("kernel6_required", "This Harmony-NG needs the Linux 6.18 system; the Hub runs the stock "
                           "kernel.", "error.kernel6_required", "Run the install again with the Linux 6.18 system.",
                           "hint.kernel6_required"))
    elif scenario == "tool_confirm":
        # A yes/no question a tool asked, relayed by the script: one it does not know has no key.
        step("detect", "done", "Hub on USB (the root tool finds it)", "detect.usb")
        step("backup", "start", "Stock backup of /cache and /data", "backup.saving")
        debug("tool", "backup_hub.py: a backup of this Hub already exists")
        keep = ask(
            "tool_confirm",
            "confirm",
            "A backup of this Hub exists. Keep it and skip this step? [Y/n]",
            default=True,
        )
        send("log", level="info", message=f"tool_confirm answered {'yes' if keep else 'no'}")
        step("backup", "skipped", f"Taken before: {BACKUP}", "backup.earlier", {"path": BACKUP}) if keep else \
            step("backup", "done", f"Saved and checked: {BACKUP}", "backup.saved", {"path": BACKUP})
    elif scenario == "fallback_wifi":
        step("wifi", "start", "Wi-Fi settings")
        ssid = ask("fallback_wifi_ssid", "text", "Fallback Wi-Fi network name")
        password = ask("fallback_wifi_password", "secret", "Fallback Wi-Fi password")
        send("log", level="info", message=f"fallback Wi-Fi {ssid}: password of {len(password)} characters")
        step("wifi", "done", f"Fallback network {ssid} set")
    elif scenario == "no_ssh_client":
        step("detect", "start", "Looking for the Hub")
        send("log", level="error", source="tool", message="ssh: command not found")
        # without keys: the window shows the English, as for a newer script's texts
        raise Failed(error("no_ssh_client", "This computer has no SSH client.", None,
                           "Install OpenSSH, then run the install again.", None))
    elif scenario == "interrupted":
        know(HUB)
        step("detect", "done", f"Hub at {HUB} answers over SSH")
        skip_done(["wifi", "root", "backup"])
        step("kernel6", "start", "Switching to the Linux 6.18 system")
        idle(60)
    elif scenario == "kernel6_slow_stop":
        # As install_hub.py while install_kernel6.py writes the kernel (a part a stop must not cut):
        # the part ends however long it takes, then the stop ends the run (on Windows, the kill).
        stop = catch_sigint()
        skip_done(["wifi", "root", "backup"])
        step("kernel6", "start", "Switching to the Linux 6.18 system")
        step("kernel6", "progress", "Do not unplug: this part is never cut short, a stop waits for its end",
             "stop.uncut", uncut=True)
        idle(KERNEL_STOP_SECONDS)
        debug("tool", "install_kernel6.py: kernel written")
        step("kernel6", "progress", "Switching to the Linux 6.18 system")
        slow_stop(stop, "install_kernel6.py: ending its step", 0, "done")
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
    """How to go on, as install_hub.py --json words it, and its key: no command, the skip only with an
    address."""
    if current == "kernel6":
        return ("Read the last lines of the log: when it says the kernel write failed, do not restart the Hub "
                "and run the install again at once.", "hint.kernel_write")
    if known:
        return "Run the install again: it checks the Hub and skips the steps already done.", "hint.resume"
    return "Run the install again.", "hint.run_again"


def named():
    """The Hub of a failed or cancelled result: its address alone, once known."""
    return {"hub": {"address": known}} if known else {}


def discover(name):
    """--discover: a hub event per Hub, no result; bad_lines sends other lines first, hang never ends"""
    if name == "bad_lines":
        debug("lan", "mDNS _harmony-ng._tcp.local")
        print("not JSON", flush=True)
        send("hub", kind="pro", address="192.0.2.30", name="Unknown kind")
    for hub in DISCOVERIES[name]:
        send("hub", **{k: v for k, v in hub.items() if v is not None})
    if name == "hang":
        idle(3600)
    return 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--json", action="store_true", required=True)
    parser.add_argument("--discover", action="store_true")
    parser.add_argument("--discovery", choices=DISCOVERIES,
                        default=os.environ.get("FAKE_INSTALL_HUB_DISCOVERY", "none"))
    parser.add_argument(
        "--scenario",
        choices=SCENARIOS,
        default=os.environ.get("FAKE_INSTALL_HUB_SCENARIO", "ok"),
    )
    parser.add_argument("--hub-ip")
    parser.add_argument("--start-fresh", action="store_true")
    parser.add_argument("--uboot-ng", action="store_true")
    parser.add_argument("--no-backup", action="store_true")
    args = parser.parse_args()
    if args.discover:
        return discover(args.discovery)
    print(f"fake install_hub: scenario {args.scenario}, hub-ip {args.hub_ip}, start-fresh {args.start_fresh}, uboot-ng {args.uboot_ng}",
          file=sys.stderr)
    try:
        play(args.scenario, args.hub_ip)
    except Failed as failed:
        step(current, "failed", failed.error["message"], failed.error.get("key"), failed.error.get("params"))
        send("result", status="failed", **named(), error=failed.error)
        return 1
    except Cancelled as reason:
        print(f"fake install_hub: cancelled ({reason})", file=sys.stderr)
        send("result", status="cancelled", **named(),
             error=error("cancelled", "Cancelled: nothing more was done.", "error.cancelled", *rerun_hint()))
        return 2
    except KeyboardInterrupt:
        step(current, "failed", "Interrupted", "error.interrupted_step")
        # After a stdout write, so a test that finds this line knows the script could still write.
        print("fake install_hub: interrupted (SIGINT)", file=sys.stderr)
        send("result", status="cancelled", **named(),
             error=error("interrupted", "Interrupted.", "error.interrupted", *rerun_hint()))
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
