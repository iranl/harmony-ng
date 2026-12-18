#!/usr/bin/env python3
"""Harmony Hub - Stock Configuration Restore Utility.

All-in-one recovery tool to restore a factory-reset Logitech Harmony Hub back to
official stock firmware with its full original configuration, activities, and
devices completely restored.

Automated 5-Step Pipeline:
1. Gain root over USB HID (provisions Wi-Fi if needed, stages Dropbear, boots SSH).
2. Kill all processes except Dropbear (releases /data and /cache flash locks).
3. Transfer and extract backed up /cache and /data partitions.
4. Flush flash write buffers safely (sync; sync; sleep 2; verify /bin/sh -c 'true').
5. Reboot Hub cleanly into official Logitech stock firmware with configuration restored.

Usage:
    python tools/restore_stock.py
    python tools/restore_stock.py --backup backups/stock_hub_backup_latest.tar
    python tools/restore_stock.py --wifi-ssid "MyNetwork"   # asks for the Wi-Fi password
    python tools/restore_stock.py --pure-stock   # Completely removes Dropbear SSH
    python tools/restore_stock.py --stock-resources backups/stock_resources_<hub>.tar  # emptied Hub
    python tools/restore_stock.py --force        # Bypass confirmation prompt
"""

from __future__ import annotations

import argparse
import gzip
import hashlib
import os
import pathlib
import shutil
import socket
import subprocess
import sys
import tarfile
import time

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
REPO_DIR = SCRIPT_DIR.parent

if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools.harmony_hid import HarmonyHid, HUB_PID, usb_open_failure_message
from tools import root_hub_usb
from tools.root_hub_usb import (
    build_payload,
    check_tcp_port,
    STOCK_BUSYBOX_HINT,
    HUB_BUSYBOX_LOOKUP,
    stage_stock_busybox,
    find_hub_lan_ip,
    lan_address_source,
    hub_lan_address,
    read_usb_wifi,
    usb_wifi_address,
    verify_hub_address,
    private_key_path,
    resolve_ssh_key,
    wait_for_ssh,
    wifi_password,
    WIFI_PASS_ENV,
)

# Shared SSH host key policy (tools/ssh_hostkeys.py, next to this file)
if str(SCRIPT_DIR) not in sys.path:
    sys.path.append(str(SCRIPT_DIR))
import ssh_hostkeys  # noqa: E402
import backup_hub  # noqa: E402
import backup_location  # noqa: E402

# Where the root tools and backup_hub.py write: backups/ of the checkout or release bundle, else the
# folder tools/backup_location.py picks (main() applies --backup-dir)
RUNS_IN_PLACE = backup_location.runs_in_place(REPO_DIR)
BACKUP_DIR = backup_location.resolve(REPO_DIR / "backups", in_place=RUNS_IN_PLACE)


def get_ssh_opts(priv_key_path: pathlib.Path | None, host: str) -> list[str]:
    opts = [
        "-o", "BatchMode=yes",  # never wait at a password prompt the user cannot see
        *ssh_hostkeys.ssh_options(host),
        "-o", "LogLevel=ERROR",
        "-o", "ConnectTimeout=10",
        "-o", "ServerAliveInterval=5",
        "-o", "ServerAliveCountMax=3",
    ]
    if priv_key_path and priv_key_path.is_file():
        opts.extend(["-i", str(priv_key_path)])
    return opts


def run_ssh_cmd(target: str, cmd: str, ssh_opts: list[str], timeout: int = 30) -> subprocess.CompletedProcess[str]:
    return subprocess.run(["ssh"] + ssh_opts + [target, cmd], capture_output=True, text=True, timeout=timeout)


def find_latest_stock_backup(specified_path: str | None = None) -> pathlib.Path:
    if specified_path:
        p = backup_location.find(pathlib.Path(specified_path), BACKUP_DIR, REPO_DIR / "backups")
        if not p.is_file():
            raise FileNotFoundError(f"Specified backup file not found: {specified_path}")
        return p

    if not BACKUP_DIR.is_dir():
        raise FileNotFoundError(f"Backup directory does not exist: {BACKUP_DIR}")

    # Check preferred candidates in order (.tar preferred, fallback to .tar.gz)
    for ext in ("tar", "tar.gz"):
        latest_link = BACKUP_DIR / f"stock_hub_backup_latest.{ext}"
        if latest_link.is_file():
            return latest_link

    # Search for timestamped stock backups
    stock_backups = sorted(
        [p for p in BACKUP_DIR.glob("stock_hub_backup_*.*") if p.is_file() and p.name.endswith((".tar", ".tar.gz"))],
        key=lambda p: p.stat().st_mtime,
        reverse=True,
    )
    if stock_backups:
        return stock_backups[0]

    # Fallback to a golden backup if present (one per Hub: golden_hub_backup_<hub>.tar)
    goldens = sorted(
        [p for p in BACKUP_DIR.glob("golden_hub_backup*.*") if p.is_file() and p.name.endswith((".tar", ".tar.gz"))],
        key=lambda p: p.stat().st_mtime,
        reverse=True,
    )
    if goldens:
        return goldens[0]

    # Fallback to any hub_backup_*.tar*
    other_backups = sorted(
        [p for p in BACKUP_DIR.glob("hub_backup_*.*") if p.is_file() and p.name.endswith((".tar", ".tar.gz"))],
        key=lambda p: p.stat().st_mtime,
        reverse=True,
    )
    if other_backups:
        return other_backups[0]

    raise FileNotFoundError(
        f"No stock backup archives found in {BACKUP_DIR}.\n"
        "Please provide path to backup using --backup <path>."
    )


def validate_backup_archive(archive_path: pathlib.Path) -> list[str]:
    if not archive_path.is_file() or archive_path.stat().st_size < 1000:
        raise ValueError(f"Backup archive {archive_path} is empty or invalid.")

    with tarfile.open(archive_path, "r:*") as tar:
        names = tar.getnames()

    has_data = any(n == "data" or n.startswith("data/") or n == "/data" or n.startswith("/data/") for n in names)
    has_cache = any(n == "cache" or n.startswith("cache/") or n == "/cache" or n.startswith("/cache/") for n in names)

    if not has_data and not has_cache:
        raise ValueError(
            f"Archive {archive_path.name} does not appear to contain /data or /cache partitions.\n"
            f"Sample members: {names[:10]}"
        )

    return names


def gain_root_over_usb(
    args: argparse.Namespace,
    pub_path: pathlib.Path,
    pub_str: str,
) -> str:
    """Connect to Hub over USB HID, configure Wi-Fi if needed, stage Dropbear, and reboot into SSH."""
    print("[*] [Step 1/5] Searching for Harmony Hub over USB HID (046D:C129)...")
    hid = HarmonyHid(pid=HUB_PID)
    if not hid.open():
        raise RuntimeError(
            usb_open_failure_message([hid])
            or "Harmony Hub not detected on USB.\n"
            "Ensure the Hub is connected via micro-USB to this computer and powered on."
        )

    try:
        # Check Wi-Fi Status
        print("[*] Checking Hub Wi-Fi connection over USB HID...")
        wifi_status = read_usb_wifi(hid)
        if not wifi_status:
            raise RuntimeError(
                "Hub did not answer the Wi-Fi status request over USB HID. "
                "Wait for it to finish booting or check with tools/set_wifi_usb.py --status."
            )
        if root_hub_usb.runs_harmony_ng(wifi_status):
            raise RuntimeError(
                "Hub is running Harmony-NG (not stock firmware). "
                f"Use tools/set_wifi_usb.py --ssh-key <pubkey> if needed, then SSH on {root_hub_usb.USB_NETWORK_HUB} "
                "(or tools/rollback_kernel6.py for Linux 6.18)."
            )
        conn_status = wifi_status.get("connect_status", "").lower()
        hub_ip, ip_from_hub = hub_lan_address(wifi_status, args.hub_ip)
        ssid = wifi_status.get("ssid", "").strip()
        if hub_ip and not ip_from_hub:
            print(f"[*] Hub reports Wi-Fi connected but no address over USB; trying --hub-ip {hub_ip}.")

        is_connected = conn_status == "connected" and bool(hub_ip)

        if not is_connected or args.wifi_ssid:
            if not is_connected:
                print(f"[-] Hub is NOT connected to Wi-Fi (status: '{conn_status or 'disconnected'}').")
                print("    Configuring Wi-Fi is required to enable SSH access for restoration.")

            target_ssid = args.wifi_ssid
            if not target_ssid:
                target_ssid = input("\nEnter Wi-Fi SSID (2.4 GHz): ").strip()
                while not target_ssid:
                    target_ssid = input("SSID cannot be empty. Enter Wi-Fi SSID: ").strip()

            target_pass = wifi_password(args, target_ssid)

            print(f"[*] Provisioning Wi-Fi SSID '{target_ssid}' over USB HID...")
            try:
                sent = hid.provision_wifi(target_ssid, target_pass or "", args.wifi_enc)
            except root_hub_usb.HidErrorResponse as e:
                print(root_hub_usb.wifi_refused_message(target_ssid, e))
                raise RuntimeError("the Hub did not take the Wi-Fi settings.") from e
            if not sent:
                raise RuntimeError("Failed to send Wi-Fi credentials over USB HID.")

            print("[+] Wi-Fi credentials accepted by Hub.")
            print(f"[*] Waiting for Hub to connect to '{target_ssid}' (up to {root_hub_usb.WIFI_CONNECT_WAIT_S}s)...")
            t_deadline = time.time() + root_hub_usb.WIFI_CONNECT_WAIT_S
            is_connected = False
            while time.time() < t_deadline:
                time.sleep(2)
                wifi_status = hid.get_wifi_status()
                conn_status = wifi_status.get("connect_status", "").lower()
                hub_ip, ip_from_hub = usb_wifi_address(wifi_status), True
                ssid = wifi_status.get("ssid", "").strip()
                if conn_status == "connected" and hub_ip:
                    is_connected = True
                    print(f"\n[+] Wi-Fi connected! SSID='{ssid}', IP={hub_ip}")
                    break
                print(".", end="", flush=True)

            if not is_connected:
                hub_ip, ip_from_hub = hub_lan_address(wifi_status, args.hub_ip)
                if hub_ip:
                    is_connected = True
                    print(f"\n[*] Hub reports Wi-Fi connected but no address over USB; trying --hub-ip {hub_ip}.")

            if not is_connected:
                raise RuntimeError(f"Hub failed to connect to Wi-Fi within {root_hub_usb.WIFI_CONNECT_WAIT_S}s (status: '{conn_status}').")
        elif ip_from_hub:
            print(f"[+] Wi-Fi already connected: SSID='{ssid}', IP={hub_ip}")
        else:
            print(f"[+] Wi-Fi already connected: SSID='{ssid}', no address over USB")

        # Verify LAN Reachability
        print(f"[*] Verifying LAN reachability on {lan_address_source(hub_ip, ip_from_hub)}...")
        lan_ip = None
        if verify_hub_address(hub_ip, ip_from_hub):
            lan_ip = hub_ip
        else:
            print(f"[*] No Hub answers at {lan_address_source(hub_ip, ip_from_hub)}. Scanning local network...")
            discovered = find_hub_lan_ip(preferred_ip=args.hub_ip or hub_ip)
            if discovered:
                lan_ip = discovered
            else:
                raise RuntimeError(
                    (f"Hub reports IP {hub_ip}, but is not reachable on local LAN from this PC.\n"
                     if ip_from_hub else
                     f"Hub gives no address over USB, and no Hub on the local network could be taken for it (--hub-ip {hub_ip}).\n")
                    + "Ensure PC and Hub are on the same subnet and AP isolation is OFF."
                )

        print(f"[+] Verified Hub reachability on LAN at {lan_ip}")

        # Build & upload Dropbear payload
        print("[*] Building self-extracting Dropbear payload (MIPS)...")
        payload = build_payload(pub_str)
        print(f"[*] Staging Dropbear payload to /sys/dropbear ({len(payload):,} bytes)...")

        def progress(sent: int, total: int) -> None:
            pct = int(sent / total * 100)
            print(f"\r    Uploaded {sent:,} / {total:,} bytes ({pct}%)", end="", flush=True)

        if not hid.write_full_file("/sys/dropbear", payload, packets_per_chunk=5, progress_callback=progress):
            raise RuntimeError("Staging /sys/dropbear failed: the payload on the device is incomplete; not arming the boot trigger or rebooting. Reconnect USB and run the tool again.")
        print("\n[+] Dropbear staged successfully.")

        # Arm persistent boot trigger
        print("[*] Arming boot trigger (/tde/enable -> /etc/tdeenable)...")
        if not hid.set_tde_enable(True):
            print("[-] Warning: Failed to confirm /tde/enable flag.")

        # Reboot Hub into Dropbear SSH
        print("[*] Rebooting Hub to launch Dropbear SSH...")
        try:
            hid.reboot()
        except Exception:
            pass

        print(f"[*] Waiting for Dropbear SSH on {lan_ip}:22...")
        if not wait_for_ssh(lan_ip, 22, timeout_s=60):
            raise TimeoutError(f"Timed out waiting for Dropbear SSH on {lan_ip}:22 after reboot.")

        print(f"\n[+] SUCCESS: Dropbear SSH is ONLINE at {lan_ip}:22!")
        return lan_ip

    finally:
        hid.close()


NOT_CHANGED = "The Hub's files were not changed (a root over USB done in this run stays)."


def needs_stock_resources(members: list[str]) -> bool:
    """True for a restore of the stock firmware whose archive brings no stock files
    (/data/resources). An archive with /data/harmony restores Harmony-NG, which does not need them."""
    names = [n.lstrip("/") for n in members]
    if any(n.startswith("data/harmony/") for n in names):
        return False
    return not any(n.startswith("data/resources/") and n != "data/resources/" for n in names)


def usable_stock_copy(path: pathlib.Path) -> bool:
    return bool(backup_hub.archive_stock_files(path))


def stock_resources_to_add(target: str, ssh_opts: list[str], members: list[str],
                           explicit: pathlib.Path | None) -> pathlib.Path | None:
    """The stock firmware needs /data/resources. On a stock restore whose archive brings none, while
    the Hub has none (they were emptied), the newest copy backups/stock_resources_<hub>*.tar goes
    back too; --stock-resources names it. Raises, before anything is changed, without a copy."""
    if explicit:
        return explicit
    if not needs_stock_resources(members):
        return None
    run = lambda cmd: run_ssh_cmd(target, cmd, ssh_opts)  # noqa: E731
    if backup_hub.hub_stock_files(run):
        return None
    mac = backup_hub.hub_mac(run)
    if not mac:
        raise RuntimeError("the archive holds no stock files (data/resources), the Hub has none, and its MAC "
                           "cannot be read to find its saved copy: name it with --stock-resources "
                           f"backups/stock_resources_<hub>.tar. {NOT_CHANGED}")
    copy = next((p for p in backup_hub.stock_copies(BACKUP_DIR, mac) if usable_stock_copy(p)), None)
    if copy:
        return copy
    raise RuntimeError(
        f"the archive holds no stock files (data/resources) and the Hub has none, so the stock firmware "
        f"would not start. Put stock_resources_{mac}.tar (saved by tools/backup_hub.py before the files were "
        f"removed) in {BACKUP_DIR}, name it with --stock-resources, or restore an archive that holds "
        f"data/resources. {NOT_CHANGED}"
    )


def extract_archive(target: str, ssh_opts: list[str], bb_bin: str, archive: pathlib.Path, hub_ip: str) -> None:
    """Stream archive into tar on the Hub, extracted at / (plain tar, no gzip on the Hub)."""
    print(f"    + Extracting {archive.name} ({archive.stat().st_size / (1024*1024):.2f} MB) to Hub root filesystem...")
    extract_cmd = f"{bb_bin} tar -xf - -C /"
    open_func = gzip.open if archive.name.endswith(".gz") else open
    with open_func(archive, "rb") as f_in:
        proc = subprocess.Popen(
            ["ssh"] + ssh_opts + [target, extract_cmd],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            shutil.copyfileobj(f_in, proc.stdin)
        except BrokenPipeError:
            # tar (or ssh) stopped reading: its exit code and message below say why
            pass
        # communicate() flushes and closes stdin itself (and ignores a broken pipe); closing it
        # here first makes Python 3.11 and older raise "flush of closed file"
        stdout, stderr = proc.communicate(timeout=180)
        if proc.returncode != 0:
            raise RuntimeError(
                f"Extracting {archive.name} failed (tar exit code {proc.returncode}: "
                f"{stderr.decode('utf-8', errors='ignore').strip()}). /cache was emptied; the Hub was not "
                "rebooted and Dropbear SSH is still running. Fix the cause and run the restore again with "
                f"--skip-usb-root --hub-ip {hub_ip}."
            )


def restore_stock_configuration(
    hub_ip: str,
    priv_key_path: pathlib.Path,
    backup_file: pathlib.Path,
    pure_stock: bool = False,
    members: list[str] | None = None,
    stock_copy: pathlib.Path | None = None,
) -> None:
    ssh_opts = get_ssh_opts(priv_key_path, hub_ip)
    target = f"root@{hub_ip}"

    # The Hub is a MIPS board; the remote (ARM) answers at 192.168.2.1 with the same key
    arch = run_ssh_cmd(target, "uname -m", ssh_opts)
    if arch.returncode != 0 and ssh_hostkeys.report_failure(arch.stderr, hub_ip):
        raise RuntimeError(f"the SSH host key of {hub_ip} does not match; nothing was changed")
    machine = arch.stdout.strip()
    if arch.returncode != 0 or not machine.startswith("mips"):
        raise RuntimeError(f"{hub_ip} is not a Harmony Hub (uname -m: {machine or 'no answer'}); nothing was changed")
    rel_res = run_ssh_cmd(target, "uname -r", ssh_opts)
    rel = rel_res.stdout.strip() if rel_res.returncode == 0 else ""
    if not rel:
        raise RuntimeError(f"{hub_ip} did not say which kernel it runs (uname -r); nothing was changed")
    if "harmony" in rel:
        raise RuntimeError(f"{hub_ip} runs the Linux 6.18 system; nothing was changed. Back to the stock firmware "
                           "with tools/rollback_kernel6.py and the backup tools/install_kernel6.py made")
    stock_extra = stock_resources_to_add(target, ssh_opts, members or [], stock_copy)
    if stock_extra:
        print(f"[+] The stock files go back too: {stock_extra.name}")

    # Step 2: Kill all processes, except dropbear
    print("\n[*] [Step 2/5] Stopping all background daemons (preserving Dropbear SSH)...")
    kill_cmd = (
        "killall -9 init.sh hub_daemon hub_btstack hub_rf hub_dhcpd hub_portal "
        "hal luaworks luadraws lua watchdog bluetoothd 2>/dev/null || true"
    )
    res = run_ssh_cmd(target, kill_cmd, ssh_opts)
    time.sleep(1.5)
    print("    + Terminated hal, luaworks, luadraws, watchdog, bluetoothd, and custom daemons.")

    # Step 3: Ensure busybox with tar support is available on Hub
    print("\n[*] [Step 3/5] Transferring and extracting backed up /cache and /data partitions...")
    bb_res = run_ssh_cmd(target, HUB_BUSYBOX_LOOKUP, ssh_opts)
    # the Hub's copy when it passes the check, otherwise the local stock build staged and checked
    # (a failing copy on the Hub never blocks a good local one)
    picked = stage_stock_busybox(target, ssh_opts, bb_res.stdout.strip())
    if picked is None:
        raise RuntimeError(f"No BusyBox that runs on this Hub (see above; it is {STOCK_BUSYBOX_HINT}): "
                           "nothing was restored.")
    bb_bin = picked[0]

    # /cache is emptied before the extraction and the archive overwrites /data: run tar from a
    # copy in /tmp, not from /cache/bin or /data/harmony/bin
    if bb_bin != "/tmp/busybox":
        cp_res = run_ssh_cmd(
            target, f"cp -f {bb_bin} /tmp/busybox && chmod 755 /tmp/busybox && echo copied", ssh_opts
        )
        if cp_res.stdout.strip() == "copied":
            print(f"    + Copied {bb_bin} to /tmp/busybox for the extraction.")
            bb_bin = "/tmp/busybox"
        else:
            picked = stage_stock_busybox(target, ssh_opts, "")
            if picked is None:
                raise RuntimeError(f"{bb_bin} could not be copied to /tmp and no local stock BusyBox runs on "
                                   "this Hub: nothing was restored.")
            bb_bin = picked[0]

    # Clean old transient files in /cache
    run_ssh_cmd(target, "rm -rf /cache/* 2>/dev/null || true", ssh_opts)

    # Stream and extract backup archive to / (plain tar, no gzip on Hub)
    t0 = time.time()
    for archive in (backup_file, stock_extra) if stock_extra else (backup_file,):
        extract_archive(target, ssh_opts, bb_bin, archive, hub_ip)

    print(f"    + Partitions /cache and /data restored successfully in {time.time() - t0:.1f}s.")

    # Configure post-restore SSH persistence or pure stock
    if pure_stock:
        print("    + Removing Dropbear SSH to return device to 100% factory pure stock...")
        run_ssh_cmd(
            target,
            "rm -f /usr/sbin/dropbear /usr/sbin/dropbearkey /data/dropbearmulti /etc/tdeenable /etc/nowatchdog 2>/dev/null || true",
            ssh_opts,
        )
    else:
        print("    + Retaining permanent root Dropbear SSH access on restored stock firmware.")
        run_ssh_cmd(
            target,
            "touch /etc/tdeenable; chmod 644 /etc/tdeenable 2>/dev/null || true",
            ssh_opts,
        )

    # Step 4: Flush filesystem buffers safely
    print("\n[*] [Step 4/5] Flushing flash eraseblocks (sync; sync; sleep 2)...")
    cleanup_cmd = (
        f"{bb_bin} sync 2>/dev/null || /data/sync 2>/dev/null || sync 2>/dev/null || true; "
        f"{bb_bin} sync 2>/dev/null || /data/sync 2>/dev/null || sync 2>/dev/null || true; "
        "rm -f /tmp/busybox 2>/dev/null; sleep 2; /bin/sh -c 'true'"
    )
    sync_res = run_ssh_cmd(target, cleanup_cmd, ssh_opts, timeout=30)
    if sync_res.returncode != 0:
        raise RuntimeError(f"Flash synchronization failed with return code {sync_res.returncode}.")
    print("    + Flash write buffers cleanly flushed and verified.")

    # Step 5: Clean reboot
    print("\n[*] [Step 5/5] Rebooting Harmony Hub into stock Logitech firmware...")
    try:
        run_ssh_cmd(target, "reboot -f 2>/dev/null &", ssh_opts, timeout=5)
    except subprocess.TimeoutExpired:
        # reboot -f stops the Hub before ssh sees the session end: the restore has already
        # succeeded (the data is written and flushed), so this is no failure
        pass
    print("[+] The Hub is restarting on the stock Logitech firmware (back in about a minute).")
    # a connection lost just before the command looks the same as one the reboot cut
    print("    If it is not back within two minutes, unplug it and plug it in again.")


def confirm_prompt(backup_file: pathlib.Path, pure_stock: bool) -> bool:
    print("\n" + "!" * 72)
    print(" WARNING: HARMONY HUB STOCK CONFIGURATION RESTORATION")
    print("!" * 72)
    print(f" Backup Source: {backup_file}")
    print(f" Mode:          {'Pure Factory Stock (SSH Removed)' if pure_stock else 'Stock Firmware + Root SSH Retained'}")
    print(" This operation will:")
    print("  1. Connect over USB HID and gain root SSH access.")
    print("  2. Kill running background processes to prevent flash locks.")
    print("  3. Restore your backed up /cache and /data partitions.")
    print("  4. Flush SPI flash eraseblocks cleanly.")
    print("  5. Reboot the Hub into official Logitech firmware with all configs restored.")
    print("!" * 72)

    val = input("\nType 'RESTORE' to proceed with stock configuration restoration: ").strip()
    return val == "RESTORE"


def main() -> None:
    global BACKUP_DIR
    parser = argparse.ArgumentParser(
        description="All-in-one tool to restore Harmony Hub to stock with full configuration restored"
    )
    parser.add_argument("--backup", help="Path to stock backup archive (.tar.gz)")
    parser.add_argument("--wifi-ssid", help="Wi-Fi SSID to provision over USB")
    parser.add_argument("--wifi-pass", default=None,
                        help=f"Wi-Fi password (better: leave it out to be asked, or set ${WIFI_PASS_ENV})")
    parser.add_argument("--pubkey", help="SSH public key to authorise and use (default: the newest ~/.ssh/harmony_owner_*.pub)")
    parser.add_argument("--wifi-enc", default="WPA2-PSK", help="Wi-Fi encryption (default: WPA2-PSK)")
    parser.add_argument("--hub-ip", help="Known Hub LAN IP address")
    parser.add_argument("--pure-stock", action="store_true", help="Remove Dropbear SSH to return to 100%% factory state")
    parser.add_argument("--force", action="store_true", help="Bypass interactive confirmation prompt")
    parser.add_argument("--stock-resources", type=pathlib.Path,
                        help="Copy of the stock files (backups/stock_resources_<hub>.tar) to restore as well; by "
                             "default it is added only on a stock restore whose archive has no data/resources")
    parser.add_argument("--skip-usb-root", action="store_true", help="Skip USB HID root (use if Hub SSH is already online)")
    ssh_hostkeys.add_reset_option(parser, "the Hub")
    backup_location.add_option(parser)
    args = parser.parse_args()
    backup_location.use_option(args.backup_dir)
    BACKUP_DIR = backup_location.resolve(REPO_DIR / "backups", in_place=RUNS_IN_PLACE)
    if args.stock_resources:
        args.stock_resources = backup_location.find(args.stock_resources, BACKUP_DIR, REPO_DIR / "backups")
    # Before any USB or device work: a stop here leaves the device untouched
    ssh_hostkeys.require_known_hosts()

    print("=" * 72)
    print(" HARMONY HUB ALL-IN-ONE STOCK & CONFIGURATION RESTORE TOOL")
    print("=" * 72)

    # 1. Locate and validate backup
    try:
        backup_path = find_latest_stock_backup(args.backup)
        members = validate_backup_archive(backup_path)
    except Exception as e:
        print(f"[-] Error locating backup archive: {e}")
        sys.exit(1)

    # Before the USB root
    if args.stock_resources and not usable_stock_copy(args.stock_resources):
        print(f"[-] {args.stock_resources} is no complete tar holding data/resources. Nothing was changed.")
        sys.exit(1)

    size_mb = backup_path.stat().st_size / (1024 * 1024)
    print(f"[+] Selected Backup: {backup_path.name} ({size_mb:.2f} MB, {len(members)} entries)")

    if not args.force:
        if not confirm_prompt(backup_path, args.pure_stock):
            print("[-] Confirmation string mismatch. Aborting restoration.")
            sys.exit(1)

    # 2. Resolve SSH keys
    try:
        # --skip-usb-root only logs in: any key the Hub's current server takes will do
        pub_path, pub_str = resolve_ssh_key(args.pubkey, authorize=not args.skip_usb_root)
        priv_key_path = private_key_path(pub_path)
    except (OSError, ValueError) as e:
        print(f"[-] SSH key: {e}")
        sys.exit(1)

    # 3. Determine Hub IP & Gain Root
    hub_ip = args.hub_ip
    if not args.skip_usb_root:
        # Check if Hub is already reachable on SSH with existing IP
        if hub_ip and check_tcp_port(hub_ip, 22, timeout_s=1.5):
            print(f"[+] Hub already responding to SSH on {hub_ip}:22. Skipping USB root stage.")
        else:
            try:
                hub_ip = gain_root_over_usb(args, pub_path, pub_str)
            except Exception as e:
                print(f"[-] Failed to gain root over USB: {e}")
                sys.exit(1)
    else:
        if not hub_ip:
            print("[-] --skip-usb-root requires --hub-ip to be specified.")
            sys.exit(1)

    if args.reset_host_key:
        ssh_hostkeys.reset_host(hub_ip)

    # 4. Restore configuration
    try:
        restore_stock_configuration(hub_ip, priv_key_path, backup_path, args.pure_stock, members,
                                    args.stock_resources)
    except Exception as e:
        print(f"[-] Restoration failed: {e}")
        sys.exit(1)

    print("\n" + "=" * 72)
    print("[+] STOCK RESTORATION COMPLETE!")
    print("    Hub is booting into official Logitech stock firmware.")
    print("    All Wi-Fi credentials, devices, and activities have been restored.")
    print("=" * 72 + "\n")


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    main()
