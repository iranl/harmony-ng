#!/usr/bin/env python3
"""All-in-one setup tool for Logitech Harmony touchscreen remotes (Elite / Ultimate / 950).

Transforms a stock/factory remote into a permanently rooted device with:
- Persistent USB Ethernet on every boot (no touchscreen needed)
- Hardware watchdog disabled (no kernel panic reboots)
- Dropbear SSH server on 192.168.2.1:22 with public-key authentication

Usage:
    python tools/setup_remote.py
    python tools/setup_remote.py --step 1   (USB HID debug unlock only)
    python tools/setup_remote.py --step 2   (Dropbear & persistence install only)
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import math
import os
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import tarfile
import time
import urllib.request

REMOTE_IP = "192.168.2.1"
REMOTE_PORT = 8088
REMOTE_USB_PID = 0xC12B
REMOTE_USB_VID = 0x046D

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
REPO_DIR = SCRIPT_DIR.parent

if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

# Shared SSH host key policy: tools/ssh_hostkeys.py (this file is in tools/ in a release bundle)
for _hk_dir in (SCRIPT_DIR, SCRIPT_DIR.parent / "tools"):
    if (_hk_dir / "ssh_hostkeys.py").is_file():
        if str(_hk_dir) not in sys.path:
            sys.path.append(str(_hk_dir))
        break
import backup_skip  # noqa: E402
import link_speed  # noqa: E402
import progress  # noqa: E402
import ssh_hostkeys  # noqa: E402
from tools import backup_location  # noqa: E402

from tools.usb_state import (
    detect_remote_usb_state,
    print_usb_state_banner,
    probe_tcp_route,
    require_firmware_or_exit,
    UsbMode,
    UsbState,
)


def find_candidate(candidates: list[pathlib.Path]) -> pathlib.Path:
    for c in candidates:
        if c.is_file():
            return c
    return candidates[0]


def find_dir_candidate(candidates: list[pathlib.Path]) -> pathlib.Path:
    for c in candidates:
        if c.is_dir():
            return c
    return candidates[0]


TINY_PATH = find_candidate([
    REPO_DIR / "bin" / "b64dec_tiny",
    REPO_DIR / "remote" / "bin" / "b64dec_tiny",
    REPO_DIR / "remote" / "b64dec_tiny",
    SCRIPT_DIR / "bin" / "b64dec_tiny",
    SCRIPT_DIR / "b64dec_tiny",
])

DROPBEAR_PATH = find_candidate([
    REPO_DIR / "bin" / "dropbearmulti_musl",
    REPO_DIR / "remote" / "bin" / "dropbearmulti_musl",
    SCRIPT_DIR / "bin" / "dropbearmulti_musl",
    SCRIPT_DIR / "dropbearmulti_musl",
])
DEFAULT_KEY_PATH = None

# Backup of the rooted remote, before the Harmony-NG runtime is installed: backups/remote of the
# checkout or release bundle (decided by where this file is)
RUNS_IN_PLACE = backup_location.runs_in_place(REPO_DIR)
BACKUP_PATHS = ["data", "opt/luadraws", "etc"]
# seconds without a byte of the backup stream: taken as dead
BACKUP_STALL = 120
# What going without the backup loses (tools/backup_skip.py): no backup of these files tells which
# remote it is, so it is always asked
NO_BACKUP_WHY = ("This remote's original files (/data, /opt/luadraws, /etc) are backed up only now, before "
                 "Harmony-NG changes them, and no backup on this computer can be told to be this remote's: "
                 "without one there is no way back to them.")
# --skip-file and --no-backup-without-rollback (main)
BACKUP_SKIP = backup_skip.SkipRequest(None)
BACKUP_UNATTENDED = False


def backup_folder() -> pathlib.Path:
    """remote/ in backups/ of the checkout or release bundle; installed elsewhere, or with
    HNG_BACKUP_DIR set, in the folder tools/backup_location.py picks"""
    return backup_location.resolve(REPO_DIR / "backups", in_place=RUNS_IN_PLACE) / "remote"


# BusyBox binaries on the remote that may have a tar applet (stock /bin/busybox has none)
REMOTE_BUSYBOX_CANDIDATES = ["/data/busybox", "/tmp/busybox", "/bin/busybox"]

LUA_DECODER_ONELINE = (
    "local c='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/' "
    "local lut={} for i=1,64 do lut[c:byte(i)]=i-1 end "
    "local function d(s) local o,n,l,i={},0,#s,1 while i<=l do "
    "local b1,b2,b3,b4=lut[s:byte(i)],lut[s:byte(i+1)],lut[s:byte(i+2)],lut[s:byte(i+3)] "
    "if not b1 or not b2 then break end "
    "n=n+1 o[n]=string.char((b1*4)+math.floor(b2/16)) "
    "if b3 then n=n+1 o[n]=string.char(((b2%16)*16)+math.floor(b3/4)) "
    "if b4 then n=n+1 o[n]=string.char(((b3%4)*64)+b4) end end "
    "i=i+4 end return table.concat(o) end "
    "local f,g,r=io.open(arg[1],'r'),io.open(arg[2],'wb'),'' "
    "while true do local k=f:read(16384) if not k then break end "
    "k=r..k:gsub('%s+','') local t=#k-(#k%4) if t>0 then g:write(d(k:sub(1,t))) "
    "r=k:sub(t+1) else r=k end end "
    "if #r>0 then g:write(d(r)) end f:close() g:close()"
)


# ==============================================================================
# Helper functions
# ==============================================================================

def rce(cmd: str, timeout: int = 15) -> None:
    """Execute arbitrary root command via unescaped rm -rf injection on port 8088."""
    body = {
        "id": 1,
        "cmd": "setup.firmware?packageremove",
        "params": {"name": "; " + cmd},
    }
    req = urllib.request.Request(
        f"http://{REMOTE_IP}:{REMOTE_PORT}/",
        data=json.dumps(body).encode("utf-8"),
        headers={
            "Content-Type": "application/json",
            "Origin": "http://sl.myharmony.com",
        },
    )
    with urllib.request.urlopen(req, timeout=timeout) as r:
        pass


def read_json_val(remote_file: str, key: str, timeout: int = 5) -> str:
    """Read a JSON key from a remote file via connect.jsonfiletransfer?get."""
    parts = remote_file.strip("/").split("/")
    folder = "../../" + "/".join(parts[:-1]) if len(parts) > 1 else "../.."
    filename = parts[-1]
    body = {
        "id": 2,
        "cmd": "connect.jsonfiletransfer?get",
        "params": {"path": folder, "file": filename},
    }
    req = urllib.request.Request(
        f"http://{REMOTE_IP}:{REMOTE_PORT}/",
        data=json.dumps(body).encode("utf-8"),
        headers={
            "Content-Type": "application/json",
            "Origin": "http://sl.myharmony.com",
        },
    )
    with urllib.request.urlopen(req, timeout=timeout) as r:
        res = json.loads(r.read().decode("utf-8"))
        return res.get("data", {}).get(key, "")


# Bytes printf may take as they are inside the single quotes of a command sent through the stock
# web service; every other byte (quotes, backslash, %, line breaks) goes as an octal escape
PRINTF_PLAIN = frozenset(b"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-./:=,+@#[]()<>|&;!?*~^{}$")


def printf_commands(data: bytes, dest: str, max_len: int = 3000) -> list[str]:
    """Shell commands that write data to dest with printf, each one line of at most about max_len
    characters (the first one creates the file, the others append)"""
    tokens = [chr(b) if b in PRINTF_PLAIN else f"\\{b:03o}" for b in data]
    chunks: list[str] = []
    cur = ""
    for tok in tokens:
        if len(cur) + len(tok) > max_len:
            chunks.append(cur)
            cur = ""
        cur += tok
    if cur or not chunks:
        chunks.append(cur)
    return [f"printf '{c}' {'>' if i == 0 else '>>'} {dest}" for i, c in enumerate(chunks)]


def probe_remote(ip: str = REMOTE_IP, port: int = REMOTE_PORT, timeout: float = 1.0) -> bool:
    """Check if remote HTTP port is reachable over the USB network."""
    return probe_tcp(ip, port, timeout_s=timeout)


BOOTSTRAP_SCRIPT_TEMPLATE = b"""#!/bin/sh
# Auto-generated by Harmony Remote USB Root Tool
# USB id 046D:C132 is also listed for the Harmony Pro Hub: change nothing on a MIPS Hub
case "$(uname -m 2>/dev/null)" in mips*) exit 0 ;; esac

# Phase 1: Start USB Ethernet gadget
killall -9 usbhid 2>/dev/null || true
chmod -x /usr/bin/usbhid 2>/dev/null || true
/usr/bin/usbeth start 2>/dev/null || true

# Phase 2: Install SSH authorized keys
mkdir -p /etc/dropbear /root/.ssh /home/root/.ssh
cat <<'EOF' > /etc/dropbear/authorized_keys
%PUBKEY%
EOF
cp /etc/dropbear/authorized_keys /root/.ssh/authorized_keys
cp /etc/dropbear/authorized_keys /home/root/.ssh/authorized_keys
chmod 700 /root /root/.ssh /home/root /home/root/.ssh
chmod 600 /etc/dropbear/authorized_keys /root/.ssh/authorized_keys /home/root/.ssh/authorized_keys

# Phase 3: Disable hardware watchdog
touch /etc/nowatchdog
chmod 644 /etc/nowatchdog

# Phase 4: Extract Dropbear multi-call binary using stock Lua
/usr/bin/lua -e 'local f=io.open("/usr/sbin/dropbear","rb") or io.open("/usr/sbin/dropbearmulti","rb") f:seek("set",%OFFSET%) local g=io.open("/data/dropbearmulti","wb") while true do local b=f:read(65536) if not b then break end g:write(b) end f:close() g:close()'

chmod 755 /data/dropbearmulti
ln -sf /data/dropbearmulti /data/dropbear
ln -sf /data/dropbearmulti /data/dropbearkey
ln -sf /data/dropbearmulti /data/dbclient
ln -sf /data/dropbearmulti /data/scp
ln -sf /data/dropbearmulti /usr/sbin/dropbear 2>/dev/null || true
ln -sf /data/dropbearmulti /usr/sbin/dropbearkey 2>/dev/null || true
ln -sf /data/dropbearmulti /usr/sbin/dbclient 2>/dev/null || true
ln -sf /data/dropbearmulti /usr/sbin/scp 2>/dev/null || true

# Phase 5: Ensure RSA host key exists
if [ ! -r /etc/dropbear/dropbear_rsa_host_key ]; then
    /data/dropbearmulti dropbearkey -t rsa -f /etc/dropbear/dropbear_rsa_host_key
fi

# Phase 6: Ensure boot persistence in /etc/init.d/rcS.local
killall -9 remote_ui remote_watchdog.sh watchdog hal luaworks luadraws 2>/dev/null || true
printf '#!/bin/sh\nkillall -9 usbhid 2>/dev/null\n/usr/bin/usbeth start &\nln -sf /data/dropbearmulti /usr/sbin/scp 2>/dev/null\n/data/dropbearmulti dropbear -R -p 0.0.0.0:22\nexit 0\n' > /etc/init.d/rcS.local
chmod 755 /etc/init.d/rcS.local
rm -f /data/remote_ui /data/remote_watchdog.sh 2>/dev/null || true

# Phase 7: Start Dropbear SSH daemon and terminate parent rcS
/data/dropbearmulti dropbear -R -p 0.0.0.0:22 "$@"
kill -9 $PPID 2>/dev/null || true
exit 0
"""


def build_payload(pubkey_str: str) -> bytes:
    dropbear_path = find_candidate([
        REPO_DIR / "bin" / "dropbearmulti_musl",
        REPO_DIR / "remote" / "bin" / "dropbearmulti_musl",
        SCRIPT_DIR / "bin" / "dropbearmulti_musl",
        SCRIPT_DIR / "dropbearmulti_musl",
    ])
    if not dropbear_path.is_file():
        raise FileNotFoundError(f"ARM Dropbear binary missing at {dropbear_path}")

    arm_binary = dropbear_path.read_bytes()
    dummy_offset = b"00000000"
    base_script = BOOTSTRAP_SCRIPT_TEMPLATE.replace(b"%PUBKEY%", pubkey_str.strip().encode("ascii"))
    template = base_script.replace(b"%OFFSET%", dummy_offset)
    actual_offset = len(template)

    final_offset_str = f"{actual_offset:08d}".encode("ascii")
    script = base_script.replace(b"%OFFSET%", final_offset_str)
    assert len(script) == actual_offset, f"Script length mismatch: {len(script)} vs {actual_offset}"

    return script + arm_binary


def _is_usb_network_ip(ip: str) -> bool:
    return ip.startswith("192.168.2.")


def probe_tcp(ip: str, port: int, timeout_s: float = 1.0) -> bool:
    ok, wrong_local_ip = probe_tcp_route(ip, port, timeout_s=timeout_s)
    if wrong_local_ip:
        print(
            f"[!] TCP connection to {ip}:{port} used local address {wrong_local_ip} "
            f"(not the USB network 192.168.2.0/24); ignoring."
        )
    return ok


def wait_for_ssh(ip: str = REMOTE_IP, port: int = 22, timeout_s: int = 60) -> bool:
    t_end = time.time() + timeout_s
    warned_wrong_route = False
    while time.time() < t_end:
        ok, wrong_local_ip = probe_tcp_route(ip, port, timeout_s=1.0)
        if ok:
            return True
        if wrong_local_ip and not warned_wrong_route:
            print(
                f"\n[!] TCP connection to {ip}:{port} used local address {wrong_local_ip} "
                f"(not the USB network 192.168.2.0/24); ignoring."
            )
            warned_wrong_route = True
        time.sleep(1.0)
        print(".", end="", flush=True)
    return False


# ==============================================================================
# Backup (stock BusyBox has no tar: stage the project's own BusyBox in RAM)
# ==============================================================================

def remote_ssh_cmd(priv_path: pathlib.Path, ip: str = REMOTE_IP) -> list[str]:
    return [
        "ssh",
        *ssh_hostkeys.ssh_options(ip),
        "-o", "BatchMode=yes",
        "-o", "ConnectTimeout=10",
        "-o", "LogLevel=ERROR",
        "-i", str(priv_path),
        f"root@{ip}",
    ]


def forget_remote_host_key() -> None:
    """Rooting a remote and installing SSH on it gives it a new host key, and every remote
    answers at the same address: forget the recorded key, so the next connection records
    the key of the remote that is on the USB cable now."""
    try:
        removed = ssh_hostkeys.forget_host(REMOTE_IP)
    except OSError as e:
        # Never end the setup here: the next connection names --reset-host-key if the old key stays
        print(f"[!] Could not forget the recorded SSH host key of {REMOTE_IP}: {e.strerror or e}")
        return
    if removed:
        print(f"[*] Forgot the recorded SSH host key of {REMOTE_IP} (SSH was just installed on this remote).")


def find_local_arm_busybox() -> pathlib.Path | None:
    """The project's static ARM BusyBox: build/build_busybox.sh arm, or bin/ of the remote release bundle.
    busybox_stock (2017.05, 32-bit time) first: it runs on the stock 2.6.37 kernel, the build's
    busybox (64-bit time) does not."""
    for cand in (
        REPO_DIR / "remote" / "bin" / "busybox_stock",
        REPO_DIR / "bin" / "busybox_stock",
        SCRIPT_DIR / "bin" / "busybox_stock",
        REPO_DIR / "remote" / "bin" / "busybox",
        REPO_DIR / "bin" / "busybox",
        SCRIPT_DIR / "bin" / "busybox",
    ):
        try:
            with open(cand, "rb") as f:
                head = f.read(20)
        except OSError:
            continue
        # 32-bit little-endian ELF for ARM (e_machine 0x28): never stage the Hub's MIPS build
        if head[:4] == b"\x7fELF" and head[4] == 1 and head[5] == 1 and head[18:20] == b"\x28\x00":
            return cand
    return None


def find_remote_tar_busybox(ssh: list[str], candidates: list[str] | None = None) -> str:
    """Return the first BusyBox on the remote that has the tar applet, or ''."""
    cands = " ".join(candidates or REMOTE_BUSYBOX_CANDIDATES)
    probe = (
        f"for b in {cands}; do "
        # stock BusyBox grep has no -x
        '[ -x "$b" ] && "$b" --list 2>/dev/null | grep -q "^tar$" && { echo "$b"; exit 0; }; '
        "done; true"
    )
    res = subprocess.run(ssh + [probe], capture_output=True, text=True, timeout=30, check=False)
    return res.stdout.strip()


def stage_busybox(ssh: list[str], local_bb: pathlib.Path) -> str:
    """Copy local_bb to /tmp/busybox (tmpfs, gone after a reboot); return its path or '' on failure."""
    print(f"[*] Staging the project's BusyBox ({local_bb.stat().st_size:,} bytes) as /tmp/busybox (RAM)...")
    try:
        res = ssh_hostkeys.stage_busybox(ssh, local_bb, "/tmp/busybox", timeout=120)
    except (OSError, subprocess.TimeoutExpired) as e:
        print(f"[-] Could not stage /tmp/busybox on the remote: {e}")
        return ""
    if res.returncode != 0:
        err = res.stderr.decode(errors="replace").strip()
        msg = f": {err}" if err else "."
        print(f"[-] Could not stage /tmp/busybox on the remote{msg}")
        return ""
    if find_remote_tar_busybox(ssh, ["/tmp/busybox"]) != "/tmp/busybox":
        print("[-] Could not stage /tmp/busybox on the remote.")
        subprocess.run(ssh + ["rm -f /tmp/busybox"], capture_output=True, timeout=30, check=False)
        return ""
    return "/tmp/busybox"


def backup_remote(priv_path: pathlib.Path, ip: str = REMOTE_IP) -> pathlib.Path | None:
    """Stream /data, /opt/luadraws and /etc of the remote to backups/remote/ (plain tar)."""
    print("\n" + "=" * 70)
    print(" [*] BACKING UP THE REMOTE (/data, /opt/luadraws, /etc)")
    print("=" * 70)
    ssh = remote_ssh_cmd(priv_path, ip)
    staged = False
    try:
        reach = subprocess.run(ssh + ["true"], capture_output=True, text=True, timeout=30, check=False)
        if reach.returncode != 0:
            if not ssh_hostkeys.report_failure(reach.stderr, ip):
                print(f"[-] Cannot log in to the remote over SSH: {(reach.stderr or '').strip()}")
            print("[-] Backup skipped.")
            return None
        link_speed.check(ssh, ip)
        bb = find_remote_tar_busybox(ssh)
        if not bb:
            local_bb = find_local_arm_busybox()
            if not local_bb:
                print("[-] The remote's BusyBox has no tar, and no ARM BusyBox was found locally")
                print("    (build it with ./build/build_busybox.sh arm). Backup skipped.")
                return None
            bb = stage_busybox(ssh, local_bb)
            if not bb:
                return None
            staged = True
        else:
            print(f"[*] Using {bb} on the remote.")

        backup_dir = backup_folder()
        backup_location.mkdir(backup_dir.parent)
        backup_dir.mkdir(parents=True, exist_ok=True)
        out = backup_dir / f"remote_backup_{time.strftime('%Y%m%d_%H%M%S')}.tar"
        # read into .partial, named once checked: a stopped, cut or skipped backup never looks like one
        part = out.with_name(out.name + ".partial")
        tar_cmd = (
            f"cd / && p=''; for d in {' '.join(BACKUP_PATHS)}; do [ -e \"$d\" ] && p=\"$p $d\"; done; "
            f"{bb} tar -cf - $p 2>/dev/null"
        )
        t0 = time.time()
        try:
            with open(part, "wb") as f, backup_skip.skippable(BACKUP_SKIP):
                rc = follow_stream(subprocess.Popen(ssh + [tar_cmd], stdin=subprocess.DEVNULL, stdout=f,
                                                    stderr=subprocess.DEVNULL), part)
            if rc is None:
                part.unlink()
                print(backup_skip.SKIPPED_NONE, flush=True)
                return None
            with tarfile.open(part, "r:") as t:
                entries = len(t.getnames())
        except tarfile.TarError as e:
            print(f"[-] Backup is not a valid tar archive ({e}); removed.")
            part.unlink(missing_ok=True)
            return None
        except OSError as e:
            print(f"[-] Backup failed ({e}); removed.")
            part.unlink(missing_ok=True)
            return None
        except BaseException:
            part.unlink(missing_ok=True)
            raise
        if entries == 0:
            print("[-] Backup is empty; removed.")
            part.unlink(missing_ok=True)
            return None
        os.replace(part, out)
        size_mb = out.stat().st_size / (1024 * 1024)
        note = "" if rc == 0 else f", tar exit code {rc}: some files could not be read"
        print(f"[+] Backup saved: {out} ({size_mb:.1f} MB, {entries} entries, {time.time() - t0:.0f} s{note})")
        golden = backup_dir / "golden_remote_backup.tar"
        if not golden.exists():
            shutil.copyfile(out, golden)
            print(f"[+] First backup also kept as {golden.name}")
        return out
    except (OSError, subprocess.SubprocessError) as e:
        print(f"[-] Backup failed: {e}")
        return None
    finally:
        if staged:
            subprocess.run(ssh + ["rm -f /tmp/busybox"], capture_output=True, timeout=30, check=False)


def follow_stream(proc: subprocess.Popen, part: pathlib.Path) -> int | None:
    """The exit status of the backup stream proc that writes part; None when a skip was asked
    (--skip-file) and allowed. A stall of BACKUP_STALL seconds ends it with an error (OSError)."""
    size, moved = 0, time.monotonic()
    meter = progress.Meter(None)   # a tar of files: its size is known once it ends
    try:
        while True:
            try:
                rc = proc.wait(0.5)
                meter.update(part.stat().st_size)
                meter.end()
                return rc
            except subprocess.TimeoutExpired:
                pass
            if BACKUP_SKIP():
                BACKUP_SKIP.clear()
                print("[*] Skipping the backup was asked.", flush=True)
                if backup_skip.confirmed(NO_BACKUP_WHY, BACKUP_UNATTENDED):
                    return None
            if (now_size := part.stat().st_size) != size:
                size, moved = now_size, time.monotonic()
                meter.update(size)
            elif time.monotonic() - moved > BACKUP_STALL:
                raise OSError(f"the stream stalled at {size} bytes")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()


# ==============================================================================
# STEP 1: Stage Dropbear & Enable Debug Mode over USB HID
# ==============================================================================

def step1_enable_usb_debug(pubkey_str: str, skip_fw_check: bool = False) -> bool:
    print("\n" + "=" * 70)
    print(" [STEP 1/2] STAGING DROPBEAR SSH OVER USB HID")
    print("=" * 70)

    # Import clean-room Harmony HID driver
    if str(REPO_DIR) not in sys.path:
        sys.path.insert(0, str(REPO_DIR))

    try:
        from tools.harmony_hid import HarmonyHid, REMOTE_PID, usb_open_failure_message
    except ImportError as e:
        print(f"[-] Error: Could not import tools.harmony_hid: {e}")
        return False

    print("[*] Connecting to Harmony Remote over USB HID...")
    time.sleep(0.3)
    hid = None
    tried = []

    for pid in (REMOTE_PID, 0xC132):
        h = HarmonyHid(pid=pid)
        if h.open():
            hid = h
            print(f"[+] Connected to Harmony Remote over USB HID (046D:{pid:04X})")
            break
        tried.append(h)

    if not hid:
        failure = usb_open_failure_message(tried)
        if failure:
            print("[-] " + failure.replace("\n", "\n    "))
        else:
            print("[-] USB connection failed.")
            print("    Ensure remote is plugged in via USB and powered ON.")
        return False

    try:
        if not skip_fw_check:
            # 1. Mandatory firmware version check & display over USB HID
            current_fw, target_skin = require_firmware_or_exit(hid)
            from tools.harmony_firmware import SKIN_NAMES
            skin_name = SKIN_NAMES.get(target_skin, f"Harmony Remote (Skin {target_skin})")
            print(f"[*] Detected Remote Hardware: {skin_name}")
            print(f"[*] Current Firmware Version: {current_fw}")
            from tools.harmony_firmware import (
                DEFAULT_ELITE_SKIN,
                confirm_continue_without_check,
                is_unreachable_error,
                known_latest_firmware,
                query_latest_firmware,
                download_file,
                parse_hfw2_bundle,
                flash_firmware,
                report_query_error,
            )
            res = None
            fallback_skin = None
            query_errors: list = []
            known = known_latest_firmware(target_skin, current_fw)
            if known:
                # The newest firmware Logitech published: no need to wait for its update service
                print(f"[+] Remote is running the latest official firmware ({known}).")
            else:
                print("[*] Checking official Logitech SUS update servers...")
                res = query_latest_firmware(target_skin, silent_on_empty=True, record_error=query_errors)
                if ((not res or not res.get("Id")) and target_skin != DEFAULT_ELITE_SKIN
                        and not (query_errors and is_unreachable_error(query_errors[-1]))):
                    # Some skins (e.g. 100, Harmony Ultimate 2013) have no entry of their own;
                    # the remote bundle published for skin 111 lists them as intended devices
                    print(f"[*] No firmware listed for skin {target_skin}, checking skin {DEFAULT_ELITE_SKIN} "
                          f"(same remote firmware bundle)")
                    res = query_latest_firmware(DEFAULT_ELITE_SKIN, record_error=query_errors)
                    fallback_skin = DEFAULT_ELITE_SKIN
            unreachable = bool(query_errors) and is_unreachable_error(query_errors[-1])
            if res and res.get("Id"):
                latest_fw = res["Id"]
                if current_fw != latest_fw:
                    print(f"\n[!] Remote firmware is {current_fw}, but latest official firmware is {latest_fw}.")
                    ans = input(f"[?] Download and install latest official firmware ({latest_fw}) first? (y/N): ")
                    if ans.strip().lower() == "y":
                        fw_dir = REPO_DIR / "firmware"
                        fw_file = fw_dir / f"remote_{target_skin}_{latest_fw}.hfw2"
                        if not fw_file.is_file():
                            if not download_file(res["URI"], fw_file, progress_desc=f"Downloading {fw_file.name}"):
                                print("[-] Firmware download failed. Proceeding with current firmware...")
                        if fw_file.is_file():
                            bundle = parse_hfw2_bundle(fw_file)
                            print("[*] Installing latest firmware over USB HID...")
                            hid.close()
                            if flash_firmware(bundle, target_device="remote", skip_confirm=True,
                                              fallback_skin=fallback_skin):
                                print("[*] Waiting 30s for Remote to complete reboot and flash...")
                                time.sleep(15)
                                t_reconnect = time.time() + 60
                                hid = HarmonyHid(pid=REMOTE_PID)
                                while time.time() < t_reconnect:
                                    if hid.open():
                                        print("\n[+] Remote re-enumerated on USB after firmware upgrade!")
                                        break
                                    time.sleep(2)
                                    print(".", end="", flush=True)
                                else:
                                    print("\n[-] Timed out waiting for Remote to re-enumerate on USB after upgrade.")
                                    sys.exit(1)
                else:
                    print(f"[+] Remote is running the latest official firmware ({latest_fw}).")
            elif unreachable:
                # Only the fallback query of this step prints its error
                if not confirm_continue_without_check(query_errors[-1], "remote", current=current_fw,
                                                      skin_id=target_skin,
                                                      error_shown=fallback_skin is not None):
                    print("[-] Stopped before any change to the remote.")
                    sys.exit(1)
            elif query_errors and fallback_skin is None:
                # The query above is silent (the fallback query prints its own error)
                report_query_error(query_errors[-1])
                print("[!] Firmware update check failed; continuing with the current firmware.")

        payload = build_payload(pubkey_str)
        print(f"[+] Self-extracting ARM Dropbear payload built: {len(payload):,} bytes")
        print(f"[*] Staging Dropbear payload to /sys/dropbear ({len(payload):,} bytes)...")
        t0 = time.time()
        meter = progress.Meter(len(payload))
        staged = hid.write_full_file("/sys/dropbear", payload, packets_per_chunk=5,
                                     progress_callback=lambda sent, _total: meter.update(sent))
        meter.end()
        if not staged:
            print("[-] Staging /sys/dropbear failed: the payload on the device is incomplete; not arming the boot trigger or rebooting. Reconnect USB and run the tool again.")
            return False
        print(f"[+] Dropbear staging complete in {time.time() - t0:.1f}s.")

        print("[*] Arming boot trigger (/tde/enable -> /etc/tdeenable)...")
        if hid.set_tde_enable(True):
            print("[+] SUCCESS: /etc/tdeenable created on remote.")
        else:
            print("[-] Warning: Failed to confirm /tde/enable.")

        print("[*] Waiting 3s for remote filesystem buffers to flush to flash...")
        time.sleep(3)

        print("[*] Sending reboot command to /sys/reboot...")
        try:
            hid.reboot()
            print("[+] Remote is rebooting into rooted firmware multi-user mode!")
        except Exception as e:
            print(f"[-] Reboot exception (expected if device disconnects): {e}")
        forget_remote_host_key()
        return True
    except Exception as e:
        print(f"[-] Error over USB HID: {e}")
        return False
    finally:
        hid.close()


def check_and_fix_windows_driver() -> bool:
    """If running on Windows and RNDIS driver or IP is missing, launch setup_remote_driver.ps1 elevated."""
    if sys.platform != "win32":
        return False
    usb_st = detect_remote_usb_state(check_firmware=False)
    if usb_st.mode == UsbMode.DRIVER_ERROR or (usb_st.mode == UsbMode.USB_ETHERNET and not usb_st.ip_valid):
        print(f"\n[!] Windows driver or network configuration needed ({usb_st.description or 'RNDIS Gadget'}).")
        print("[*] Requesting Administrator elevation to install RNDIS driver & configure static IP...")
        ps_script = REPO_DIR / "tools" / "setup_remote_driver.ps1"
        if ps_script.is_file():
            try:
                subprocess.run([
                    "powershell.exe", "-NoProfile", "-Command",
                    f"Start-Process powershell.exe -Verb RunAs -ArgumentList '-NoProfile -ExecutionPolicy Bypass -File \"{ps_script}\" -NonInteractive' -Wait"
                ])
                time.sleep(2)
                return True
            except Exception as e:
                print(f"[-] Failed to launch setup_remote_driver.ps1: {e}")
        else:
            print(f"[-] Could not find {ps_script}")
    return False


def print_step1_instructions() -> None:
    print("\n" + "=" * 70)
    print(" CONFIGURE STATIC IP ON PC:")
    print("=" * 70)
    if sys.platform == "win32":
        print("   - Run the automated setup tool (elevated):")
        print("        powershell -ExecutionPolicy Bypass -File tools/setup_remote_driver.ps1")
        print("   - Or manually configure Network Connections (Win+R -> ncpa.cpl):")
        print("        Right-click 'Remote NDIS / Ethernet Gadget' -> Properties -> IPv4:")
        print("        IP Address:      192.168.2.2")
        print("        Subnet Mask:     255.255.255.0")
        print("        Default Gateway: (leave blank)")
    elif sys.platform == "darwin":
        print("   - macOS adds a network service named 'RNDIS/Ethernet Gadget' (no driver needed).")
        print("   - Give it a static address (no router, so your internet route is unchanged):")
        print('        sudo networksetup -setmanual "RNDIS/Ethernet Gadget" 192.168.2.2 255.255.255.0')
        print("   - To undo later:")
        print('        sudo networksetup -setdhcp "RNDIS/Ethernet Gadget"')
    else:
        print("   - A USB Ethernet interface (e.g. usb0 or enx...) will appear; find it with: ip link")
        print("   - Give it a static address:")
        print("        sudo ip addr add 192.168.2.2/24 dev <interface>")
        print("        sudo ip link set <interface> up")
    print("=" * 70)


def wait_for_ethernet() -> bool:
    print(f"\n[*] Probing remote at http://{REMOTE_IP}:{REMOTE_PORT}/...")
    print("    (Waiting for USB Ethernet connection to become active. Press Ctrl+C to cancel)")
    driver_checked = False
    for i in range(120):
        if probe_remote():
            print(f"\n[+] Connected! Remote HTTP service detected at {REMOTE_IP}:{REMOTE_PORT}")
            return True
        if sys.platform == "win32" and not driver_checked and i >= 5:
            driver_checked = True
            check_and_fix_windows_driver()
        time.sleep(1)
        print(".", end="", flush=True)
    print("\n[-] Timeout waiting for remote network interface.")
    return False


# ==============================================================================
# SSH Key Management
# ==============================================================================

def resolve_default_key_path() -> pathlib.Path:
    """Find most recently modified harmony_owner_* key in ~/.ssh or default to harmony_owner_ed25519."""
    ssh_dir = pathlib.Path.home() / ".ssh"
    if ssh_dir.is_dir():
        keys = [
            p
            for p in ssh_dir.glob("harmony_owner_*")
            if p.is_file() and not p.name.endswith(".pub")
        ]
        if keys:
            return sorted(keys, key=lambda p: p.stat().st_mtime, reverse=True)[0]
    return ssh_dir / "harmony_owner_ed25519"


def ensure_ssh_key(key_path: pathlib.Path | None = None) -> pathlib.Path:
    """Resolve existing harmony_owner key or generate a new ED25519 keypair."""
    if key_path is None:
        key_path = resolve_default_key_path()

    # <key>.pub, as ssh-keygen names it (with_suffix would turn "hub.key" into "hub.pub")
    pub_path = key_path.with_name(key_path.name + ".pub")
    if key_path.exists():
        if not pub_path.exists():
            # Never run ssh-keygen -f on an existing private key: it asks whether to overwrite it
            print(f"[*] Deriving the missing public key {pub_path.name} from {key_path}...")
            try:
                res = subprocess.run(["ssh-keygen", "-y", "-f", str(key_path)], capture_output=True, text=True)
            except FileNotFoundError:
                print("[-] Error: ssh-keygen not found in system PATH.")
                sys.exit(1)
            if res.returncode != 0 or not res.stdout.strip():
                print(f"[-] Error: cannot read the public key from {key_path}: {res.stderr.strip()}")
                sys.exit(1)
            pub_path.write_text(res.stdout.strip() + "\n")
        print(f"[*] Reusing existing Harmony owner key: {key_path}")
        return pub_path

    print(f"[*] No existing key found. Generating new Harmony owner keypair at {key_path}...")
    key_path.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        "ssh-keygen",
        "-t", "ed25519",
        "-f", str(key_path),
        "-N", "",
        "-C", "harmony-owner",
    ]
    try:
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except FileNotFoundError:
        print("[-] Error: ssh-keygen not found in system PATH.")
        sys.exit(1)

    print(f"[+] Keypair created: {pub_path.name}")
    return pub_path



def _repair_unquoted_ssh_paths(config_text: str) -> str:
    """Quote an unquoted IdentityFile path with spaces in the REMOTE_IP Host block, as older
    versions of this tool wrote it (#482).

    IdentityFile takes one path, so ssh refuses such a line and with it the whole file. Lines ssh
    can read stay as they are: a quoted path, escaped spaces, a comment after the path, and
    UserKnownHostsFile, which takes a list of files."""
    lines = config_text.splitlines(keepends=True)
    out: list[str] = []
    in_remote_block = False
    for line in lines:
        stripped = line.strip()
        if stripped.lower().startswith("host ") or stripped.lower().startswith("match "):
            tokens = stripped.split()[1:]
            in_remote_block = REMOTE_IP in tokens
        elif in_remote_block:
            m = re.match(r'^(\s*)(IdentityFile)(\s+)(.+?)(\r?\n?)$', line, re.IGNORECASE)
            if m:
                val = m.group(4).rstrip()
                readable = '"' in val or "\\ " in val or val.startswith("=") or re.search(r"\s#", val)
                if not readable and any(c.isspace() for c in val):
                    line = f'{m.group(1)}{m.group(2)}{m.group(3)}"{val}"{m.group(5)}'
        out.append(line)
    return "".join(out)


def update_ssh_config(key_path: pathlib.Path, write: bool = False) -> None:
    """Offer a Host entry for ~/.ssh/config; write it only when asked (--ssh-config).

    The entry uses the host key file of the project's tools for the remote's address (the
    remotes' file, tools/ssh_hostkeys.py): the key is recorded and checked. Every remote
    answers at the same address with its own key; any run of a remote tool replaces a
    changed key of that address, and a plain ssh with this entry refuses one until then
    (or until --reset-host-key)."""
    config_path = pathlib.Path.home() / ".ssh" / "config"
    kh_val = ssh_hostkeys.known_hosts_value(REMOTE_IP)
    id_val = ssh_hostkeys.format_ssh_path(key_path)
    config_entry = (
        f"\nHost {REMOTE_IP} harmony-remote\n"
        f"    HostName {REMOTE_IP}\n"
        f"    User root\n"
        f"    IdentityFile {id_val}\n"
        f"    StrictHostKeyChecking accept-new\n"
        f"    UserKnownHostsFile {kh_val}\n"
        f"    HostKeyAlias {ssh_hostkeys.entry_name(REMOTE_IP)}\n"
        f"    CheckHostIP no\n"
    )
    try:
        existing = config_path.read_text(encoding="utf-8") if config_path.exists() else ""
        if REMOTE_IP in existing:
            repaired = _repair_unquoted_ssh_paths(existing)
            if repaired != existing:
                if write:
                    config_path.write_text(repaired, encoding="utf-8")
                    print(f"[+] Quoted whitespace in '{REMOTE_IP}' entry in {config_path}")
                else:
                    print(f"[!] {config_path} has an unquoted path with spaces for '{REMOTE_IP}'. "
                          f"Run with --ssh-config to fix it, or quote the path:")
                    old_lines = set(existing.splitlines())
                    for line in repaired.splitlines():
                        if line not in old_lines:
                            print(f"    {line.strip()}")
            return
        if not write:
            print(f"[*] To log in with 'ssh harmony-remote', add this to {config_path} (or run with --ssh-config):"
                  + config_entry.replace("\n", "\n    "))
            return
        config_path.parent.mkdir(parents=True, exist_ok=True)
        with open(config_path, "a", encoding="utf-8") as f:
            f.write(config_entry)
        print(f"[+] Added '{REMOTE_IP}' to {config_path}")
    except Exception as e:
        print(f"[*] Note: Could not update {config_path}: {e}")


SETTINGS_CONF = "/data/remote_settings.conf"
STOCK_KERNEL = False   # step2_install_permanent_ssh(): the remote runs the stock kernel (2.6.37)
NO_SCREEN_CMD = (f"touch {SETTINGS_CONF} && sed -i '/^no_screen=/d' {SETTINGS_CONF} && "
                 f"echo 'no_screen=1' >> {SETTINGS_CONF} && grep -q '^no_screen=1' {SETTINGS_CONF}")


def write_no_screen(priv_path: pathlib.Path) -> bool:
    """Set no-screen mode in the file remote_ui reads its settings from (SETTINGS_CONFIG_FILE).
    remote_ui reads it at start; the runtime installed later (deploy_remote.py) keeps it."""
    print(f"[*] Configuring No-Screen mode in {SETTINGS_CONF}...")
    res = subprocess.run(remote_ssh_cmd(priv_path) + [NO_SCREEN_CMD], stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    if res.returncode != 0:
        print(f"[-] Warning: could not write no_screen=1 to {SETTINGS_CONF}; remote_ui starts in normal screen mode.")
        return False
    return True


# ==============================================================================
# STEP 2: Install Dropbear & Persistence
# ==============================================================================

def step2_install_permanent_ssh(pub_path: pathlib.Path, no_screen: bool = False, no_backup: bool = False) -> bool:
    print("\n" + "=" * 70)
    print(" [STEP 2/2] INSTALLING PERSISTENT DROPBEAR SSH & USB ETHERNET")
    print("=" * 70)

    if not TINY_PATH.exists():
        print(f"[-] Error: Native ARM decoder missing at {TINY_PATH}")
        return False
    if not DROPBEAR_PATH.exists():
        print(f"[-] Error: musl Dropbear binary missing at {DROPBEAR_PATH}")
        return False

    # 1. Disable hardware watchdog permanently
    print("[*] Disabling hardware watchdog (/etc/nowatchdog)...")
    rce("touch /etc/nowatchdog; chmod 644 /etc/nowatchdog")

    # 2. Stage native ARM base64 decoder
    tiny_bytes = TINY_PATH.read_bytes()
    tiny_b64 = base64.b64encode(tiny_bytes).decode("ascii")
    print(f"[*] Staging native ARM base64 decoder ({len(tiny_bytes)} bytes)...")
    rce(f'echo "{LUA_DECODER_ONELINE}" > /tmp/bootstrap.lua')
    rce(f'echo "{tiny_b64}" > /tmp/tiny.b64')
    rce("/usr/bin/lua /tmp/bootstrap.lua /tmp/tiny.b64 /tmp/b64dec_tiny")
    rce("chmod 755 /tmp/b64dec_tiny; rm -f /tmp/bootstrap.lua /tmp/tiny.b64")

    # Verify b64dec_tiny
    rce('sz=$(ls -l /tmp/b64dec_tiny 2>/dev/null | awk "{print \\$5}"); echo "{\\"sz\\": \\"$sz\\"}" > /tmp/tinysz.json')
    actual_tiny_sz = read_json_val("/tmp/tinysz.json", "sz")
    if actual_tiny_sz != str(len(tiny_bytes)):
        print(f"[-] Decoder staging failed (got {actual_tiny_sz}, expected {len(tiny_bytes)})")
        return False
    print("[+] Native ARM decoder verified.")

    # 3. Stream Dropbear binary in chunks
    dropbear_bytes = DROPBEAR_PATH.read_bytes()
    expected_sz = len(dropbear_bytes)
    db_b64 = base64.b64encode(dropbear_bytes).decode("ascii")
    chunk_sz = 8192
    total_chunks = math.ceil(len(db_b64) / chunk_sz)

    print(f"[*] Uploading musl Dropbear binary ({expected_sz:,} bytes in {total_chunks} chunks)...")
    rce("rm -f /tmp/dropbear.b64 /data/dropbearmulti")
    t0 = time.time()
    meter = progress.Meter(len(db_b64))   # the base64 text sent, which the remote decodes
    for i in range(total_chunks):
        chunk = db_b64[i * chunk_sz : (i + 1) * chunk_sz]
        rce(f"echo -n '{chunk}' >> /tmp/dropbear.b64")
        meter.add(len(chunk))
    meter.end()

    # 4. Decode binary on device in milliseconds
    print("[*] Decoding binary with native ARM decoder...")
    rce("/tmp/b64dec_tiny /tmp/dropbear.b64 /data/dropbearmulti")
    rce("rm -f /tmp/dropbear.b64 /tmp/b64dec_tiny")

    # Verify Dropbear binary size
    rce('sz=$(ls -l /data/dropbearmulti 2>/dev/null | awk "{print \\$5}"); echo "{\\"sz\\": \\"$sz\\"}" > /tmp/dbsz.json')
    actual_db_sz = read_json_val("/tmp/dbsz.json", "sz")
    if actual_db_sz != str(expected_sz):
        print(f"[-] Dropbear size mismatch (got {actual_db_sz}, expected {expected_sz})")
        return False
    print(f"[+] Dropbear multi-call binary verified ({actual_db_sz} bytes).")

    # 5. Create symlinks and directories
    print("[*] Configuring symlinks and hostkeys...")
    setup_cmds = [
        "chmod 755 /data/dropbearmulti",
        "mkdir -p /data/bin /etc/dropbear /home/root/.ssh /root/.ssh",
        "ln -sf /data/dropbearmulti /data/bin/dropbear",
        "ln -sf /data/dropbearmulti /data/bin/dropbearkey",
        "ln -sf /data/dropbearmulti /usr/sbin/dropbear",
        "ln -sf /data/dropbearmulti /usr/sbin/dropbearkey",
        "ln -sf /data/dropbearmulti /usr/sbin/dbclient",
        "ln -sf /data/dropbearmulti /usr/sbin/scp",
        "[ -f /etc/dropbear/dropbear_rsa_host_key ] || /usr/sbin/dropbearkey -t rsa -f /etc/dropbear/dropbear_rsa_host_key",
        "[ -f /etc/dropbear/dropbear_ed25519_host_key ] || /usr/sbin/dropbearkey -t ed25519 -f /etc/dropbear/dropbear_ed25519_host_key",
        "chmod 700 /home/root /home/root/.ssh /root /root/.ssh",
    ]
    rce("; ".join(setup_cmds))

    # 6. Install public key
    pubkey = pub_path.read_text("utf-8").strip()
    print(f"[*] Installing public key ({pubkey.split()[-1]})...")
    key_cmds = [
        f"echo '{pubkey}' > /home/root/.ssh/authorized_keys",
        f"echo '{pubkey}' > /root/.ssh/authorized_keys",
        f"echo '{pubkey}' > /etc/dropbear/authorized_keys",
        "chmod 600 /home/root/.ssh/authorized_keys /root/.ssh/authorized_keys /etc/dropbear/authorized_keys",
    ]
    rce("; ".join(key_cmds))

    # 7. Make persistent in /etc/init.d/rcS.local
    print("[*] Preserving stock configuration backup...")
    rce("mkdir -p /data/stock_backup; if [ -f /etc/init.d/rcS.local ] && [ ! -f /data/stock_backup/rcS.local.orig ]; then if ! grep -q 'elite' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'remote_ui' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'usbeth' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'dropbear' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'exit 0' /etc/init.d/rcS.local 2>/dev/null; then cp -f /etc/init.d/rcS.local /data/stock_backup/rcS.local.orig; fi; fi")
    print("[*] Installing boot persistence (/etc/init.d/rcS.local)...")
    rcs = "#!/bin/sh\\n/usr/bin/usbeth start &\\n/usr/sbin/dropbear -R -p 0.0.0.0:22\\n"
    rce(f"echo -e '{rcs}' > /etc/init.d/rcS.local; chmod 755 /etc/init.d/rcS.local")

    # 8. Start Dropbear daemon
    print("[*] Launching Dropbear SSH daemon on port 22...")
    rce("killall -9 dropbearmulti dropbear 2>/dev/null; /usr/sbin/dropbear -R -p 0.0.0.0:22")
    time.sleep(1)

    # 9. Verify SSH connection (the first connection records the remote's host key)
    forget_remote_host_key()
    print("[*] Verifying SSH connectivity...")
    test_cmd = [
        "ssh",
        *ssh_hostkeys.ssh_options(REMOTE_IP),
        "-o", "BatchMode=yes",
        "-o", "ConnectTimeout=5",
        "-i", str(pub_path.with_suffix("")),
        f"root@{REMOTE_IP}",
        "uname -a; id",
    ]
    try:
        res = subprocess.run(test_cmd, capture_output=True, text=True, check=True)
        print(f"[+] Remote response:\n    {res.stdout.strip()}")
    except subprocess.CalledProcessError as e:
        if not ssh_hostkeys.report_failure(e.stderr, REMOTE_IP):
            print(f"[-] SSH verification error: {e.stderr.strip()}")
        return False

    # Back up the remote before the Harmony-NG runtime changes /data
    backed_up = False
    if not no_backup:
        backed_up = backup_remote(pub_path.with_suffix("")) is not None

    # 10. Deploy remote payload binaries & rcS.local (from deploy_remote.py)
    print("\n" + "=" * 70)
    print(" [*] DEPLOYING REMOTE RUNTIME & RECOVERY RCS.LOCAL")
    print("=" * 70)
    priv_path = pub_path.with_suffix("")
    ssh_opts = [
        *ssh_hostkeys.ssh_options(REMOTE_IP),
        "-o", "BatchMode=yes",
        "-i", str(priv_path),
    ]
    scp_opts = [*ssh_hostkeys.scp_legacy_options(), *ssh_opts]
    target = f"root@{REMOTE_IP}"

    # Upload ARM binaries to /data/
    bin_dir = find_dir_candidate([
        REPO_DIR / "bin",
        REPO_DIR / "remote" / "bin",
        SCRIPT_DIR / "bin",
    ])
    binaries = ["remote_ui", "remote_sync", "scp", "dropbearkey"]
    # remote_ui and remote_sync built for 64-bit time (platform v4-time64, or no platform file) do
    # not run on the stock 2.6.37 kernel: then only what the switch to the Linux 6.18 system needs
    # (tools/install_remote_kernel6.py), with a BusyBox for this kernel as /data/busybox
    try:
        platform = (bin_dir / "platform").read_text(encoding="utf-8").strip()
    except OSError:
        platform = ""
    release = subprocess.run(["ssh"] + ssh_opts + [target, "uname -r"], capture_output=True, text=True).stdout.strip()
    major = release.split(".")[0]
    stock_only = (not major.isdigit() or int(major) < 5) and platform != "v4"
    global STOCK_KERNEL
    STOCK_KERNEL = stock_only
    if stock_only:
        binaries = ["scp", "dropbearkey"]
        print(f"[!] The remote runs the stock kernel ({release or 'unknown'}): this runtime is built for the Linux 6.18 system and "
              "cannot run there. remote_ui and remote_sync are not installed; run tools/install_remote_kernel6.py "
              "next, then remote/deploy_remote.py.")
        stock_bb = bin_dir / "busybox_stock"
        if not stock_bb.is_file():
            print(f"[-] {stock_bb} not found (TOOLCHAIN_VER=2017.05 ./build/build_busybox.sh arm): "
                  "tools/install_remote_kernel6.py needs it as /data/busybox. The SSH setup "
                  f"{'and the backup are' if backed_up else 'is'} done; the runtime was not installed. "
                  "Build busybox_stock and run this step again.")
            return False
        print("    -> busybox (for the stock kernel)")
        bb_res = subprocess.run(["scp"] + scp_opts + [str(stock_bb), f"{target}:/data/busybox"],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
        if bb_res.returncode != 0:
            print("[-] Failed to upload busybox_stock to /data/busybox.")
            return False
    print("[*] Uploading ARM runtime binaries to /data/...")
    for b in binaries:
        src = bin_dir / b
        if src.is_file():
            print(f"    -> {b}")
            subprocess.run(["scp"] + scp_opts + [str(src), f"{target}:/data/{b}"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    # Upload remote_watchdog.sh supervisor script. In the release bundle this tool is
    # tools/setup_remote.py and the scripts are in the bundle root (REPO_DIR)
    watchdog_src = find_candidate([
        REPO_DIR / "remote" / "remote_watchdog.sh",
        REPO_DIR / "remote_watchdog.sh",
        SCRIPT_DIR / "remote_watchdog.sh",
    ])
    if watchdog_src.is_file():
        print(f"[*] Uploading /data/{watchdog_src.name} supervisor script...")
        subprocess.run(["scp"] + scp_opts + [str(watchdog_src), f"{target}:/data/{watchdog_src.name}"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        print(f"[-] Warning: remote_watchdog.sh not found (looked for {watchdog_src}); not uploaded.")

    init_src = find_candidate([
        REPO_DIR / "remote" / "init.sh",
        REPO_DIR / "init.sh",
        SCRIPT_DIR / "init.sh",
    ])
    if init_src.is_file():
        print(f"[*] Uploading /data/{init_src.name} supervisor script...")
        subprocess.run(["scp"] + scp_opts + [str(init_src), f"{target}:/data/{init_src.name}"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        print(f"[-] Warning: init.sh not found (looked for {init_src}); remote_ui will run without its supervisor.")

    # The reset that Settings > Factory Reset runs (deploy_remote.py uploads it too)
    reset_src = find_candidate([
        REPO_DIR / "remote" / "factory_reset.sh",
        REPO_DIR / "factory_reset.sh",
        SCRIPT_DIR / "factory_reset.sh",
    ])
    if reset_src.is_file():
        print("[*] Uploading /data/factory_reset.sh...")
        subprocess.run(["scp"] + scp_opts + [str(reset_src), f"{target}:/data/factory_reset.sh"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    else:
        print(f"[-] Warning: factory_reset.sh not found (looked for {reset_src}); Settings > Factory Reset will not work.")

    # Upload rcS.local recovery script
    rcs_file = find_candidate([
        REPO_DIR / "rcS.local",
        REPO_DIR / "remote" / "rcS.local",
        SCRIPT_DIR / "rcS.local",
    ])
    if rcs_file.is_file():
        print("[*] Uploading /etc/init.d/rcS.local (reboot counter & force USB Ethernet)...")
        subprocess.run(["scp"] + scp_opts + [str(rcs_file), f"{target}:/etc/init.d/rcS.local"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    if no_screen:
        write_no_screen(priv_path)

    # Finalize permissions, symlinks, and launch runtime (via watchdog if present)
    print("[*] Finalizing permissions and starting remote supervisor...")
    pf_val = platform or "v4-time64"
    pf_cmd = "" if stock_only else f"printf '%s\\n' '{pf_val}' > /data/platform 2>/dev/null || true; "
    post_cmds = (
        "sed -i 's/\r$//' /etc/init.d/rcS.local /data/*.sh 2>/dev/null || true; "
        "chmod 755 /data/remote_* /data/init.sh /data/safe_reboot.sh /data/dropbear* /data/scp /data/busybox /etc/init.d/rcS.local 2>/dev/null || true; "
        + pf_cmd
        + "chmod -x /usr/bin/usbhid /usr/bin/watchdog 2>/dev/null || true; "
        "ln -sf /data/remote_sync /data/sync 2>/dev/null || true; "
        "ln -sf /data/remote_sync /usr/bin/sync 2>/dev/null || true; "
        "ln -sf /data/dropbearmulti /data/dropbear 2>/dev/null || true; "
        "ln -sf /data/dropbearmulti /usr/sbin/dropbear 2>/dev/null || true; "
        "killall -9 init.sh remote_watchdog.sh remote_ui 2>/dev/null || true; "
        "touch /data/force_sync 2>/dev/null || true; "
        "if [ -x /data/init.sh ]; then /data/init.sh start > /dev/null 2>&1 & elif [ -x /data/remote_watchdog.sh ]; then /data/remote_watchdog.sh > /dev/null 2>&1 & elif [ -x /data/remote_ui ]; then /data/remote_ui > /tmp/remote_ui.log 2>&1 & fi; "
        "sleep 1; pidof remote_ui || echo 'offline'"
    )
    res = subprocess.run(["ssh"] + ssh_opts + [target, post_cmds], capture_output=True, text=True)
    out = res.stdout.strip()
    print(f"[+] Remote status: {out}")
    return True


# ==============================================================================
# Main Orchestrator
# ==============================================================================

def verify_ssh_login(priv_path: pathlib.Path, ip: str = REMOTE_IP) -> bool:
    """Verify that SSH login to the remote succeeds with the owner key."""
    ssh = remote_ssh_cmd(priv_path, ip)
    try:
        res = subprocess.run(ssh + ["true"], capture_output=True, text=True, timeout=30, check=False)
    except (OSError, subprocess.SubprocessError) as e:
        print(f"[-] SSH login verification failed: {e}")
        return False
    if res.returncode != 0:
        if not ssh_hostkeys.report_failure(res.stderr, ip):
            print(f"[-] Cannot log in to the remote over SSH: {(res.stderr or '').strip()}")
            print(f"    (Another device on your network may use {ip}.)")
        return False
    return True


def _print_driver_error() -> None:
    print("[-] Windows RNDIS driver error detected (remote bound as COM/serial or missing driver).")
    print("    Install the RNDIS driver before continuing:")
    print("        powershell -ExecutionPolicy Bypass -File tools/setup_remote_driver.ps1")


def _print_driver_error_and_exit() -> None:
    _print_driver_error()
    sys.exit(1)


def _poll_driver_settle(initial: UsbState, timeout_s: float = 25.0) -> UsbState:
    """Poll USB state while Windows finishes setting up the RNDIS adapter."""
    st = initial
    deadline = time.time() + timeout_s
    while st.mode == UsbMode.DRIVER_ERROR and time.time() < deadline:
        time.sleep(2)
        st = detect_remote_usb_state(check_firmware=False)
    return st


def wait_for_usb_transition() -> bool:
    """Wait for the remote to reboot into USB Ethernet; offer Windows driver install if needed.

    Returns False if the device ends in DRIVER_ERROR (caller should stop before SSH wait/backup).
    """
    print("[*] Monitoring device reboot and USB Ethernet enumeration...")
    t_end = time.time() + 60
    trans_state = None
    while time.time() < t_end:
        st = detect_remote_usb_state(check_firmware=False)
        if st.mode in (UsbMode.USB_ETHERNET, UsbMode.DRIVER_ERROR):
            if st.mode == UsbMode.DRIVER_ERROR:
                st = _poll_driver_settle(st, timeout_s=25.0)
            trans_state = st
            print_usb_state_banner(trans_state, label="DEVICE TRANSITION DETECTED")
            if sys.platform == "win32" and (trans_state.mode == UsbMode.DRIVER_ERROR or not trans_state.ip_valid):
                if check_and_fix_windows_driver():
                    trans_state = _poll_driver_settle(detect_remote_usb_state(check_firmware=False), timeout_s=25.0)
            break
        time.sleep(2)
        print(".", end="", flush=True)

    if trans_state is not None and trans_state.mode == UsbMode.DRIVER_ERROR:
        print()
        _print_driver_error()
        return False
    return True


def _finish_ssh_setup(priv_path: pathlib.Path, no_backup: bool, no_screen: bool) -> bool:
    if not verify_ssh_login(priv_path):
        print("[-] SSH login to the remote failed; setup is NOT complete.")
        return False
    if not no_backup:
        backup_remote(priv_path)
    if no_screen:
        write_no_screen(priv_path)
    post_state = detect_remote_usb_state(check_firmware=False)
    print_usb_state_banner(post_state, label="POST-INSTALL USB & NETWORK STATE")
    print_success(priv_path)
    return True


def main():
    parser = argparse.ArgumentParser(description="Logitech Harmony remote all-in-one setup tool.")
    parser.add_argument("--step", type=int, choices=[1, 2], help="Run step 1 or 2 individually.")
    parser.add_argument("--key", type=pathlib.Path, default=DEFAULT_KEY_PATH, help="Path to SSH key.")
    parser.add_argument("--skip-fw-check", action="store_true", help="Skip checking for latest official Logitech firmware.")
    parser.add_argument("--check-usb", "--status", dest="check_usb", action="store_true", help="Check and display USB HID / Ethernet / driver state and exit.")
    parser.add_argument("--factory-reset", action="store_true", help="Revert the Harmony remote to official stock firmware with factory_reset.sh (deletes its settings, logs and SSH access).")
    parser.add_argument("--no-screen", action="store_true", help="Install in no-screen mode (for remotes with broken screens).")
    parser.add_argument("--backup", action="store_true", help="Only back up the rooted remote over SSH to backups/remote/ and exit.")
    parser.add_argument("--no-backup", action="store_true",
                        help="Do not back up the remote after SSH comes up (asked first, not with --yes: there is "
                             "then no way back to its original files).")
    backup_skip.add_options(parser)
    parser.add_argument("--ssh-config", action="store_true",
                        help="Add a 'harmony-remote' entry to ~/.ssh/config (otherwise it is only printed).")
    ssh_hostkeys.add_reset_option(parser, f"the remote ({REMOTE_IP})", REMOTE_IP)
    backup_location.add_option(parser)
    args = parser.parse_args()
    backup_location.use_option(args.backup_dir)

    # Pre-execution USB & Network State Detection
    pre_state = detect_remote_usb_state(check_firmware=True, query_service=not args.skip_fw_check)
    print_usb_state_banner(pre_state, label="CURRENT USB DEVICE & NETWORK STATE")

    if args.check_usb:
        sys.exit(0)

    print("=" * 70)
    print(" LOGITECH HARMONY REMOTE (ELITE / ULTIMATE / 950) - ALL-IN-ONE SETUP")
    if args.factory_reset:
        print(" MODE: FACTORY RESET & STOCK RESTORATION")
    if args.no_screen:
        print(" MODE: NO-SCREEN HEADLESS (PHYSICAL BUTTON FORWARDING)")
    print("=" * 70)

    if args.factory_reset:
        conf = input("\nType 'FACTORY-RESET' to confirm reverting the remote to stock: ").strip()
        if conf != "FACTORY-RESET":
            print("[-] Confirmation mismatch. Aborting reset.")
            sys.exit(1)
        if not probe_remote():
            print(f"[-] Cannot reach remote at {REMOTE_IP}:{REMOTE_PORT}. Ensure USB Ethernet is active.")
            sys.exit(1)
        print("[*] Reverting remote to stock configuration (factory_reset.sh)...")
        # The remote's one reset script (the same that Settings > Factory Reset and
        # deploy_remote.py --factory-reset run), written to /tmp through the stock web service in
        # one-line printf pieces, checked by its MD5, then run in the background (it reboots the
        # remote at its end)
        reset_script = find_candidate([
            SCRIPT_DIR / "factory_reset.sh",
            REPO_DIR / "remote" / "factory_reset.sh",
            REPO_DIR / "factory_reset.sh",
        ])
        if not reset_script.is_file():
            print(f"[-] factory_reset.sh not found (looked for {reset_script}); nothing was changed.")
            sys.exit(1)
        data = reset_script.read_bytes()
        for cmd in printf_commands(data, "/tmp/factory_reset.sh"):
            rce(cmd)
        rce('m=$(md5sum /tmp/factory_reset.sh 2>/dev/null | awk "{print \\$1}"); echo "{\\"md5\\": \\"$m\\"}" > /tmp/frmd5.json')
        try:
            got = read_json_val("/tmp/frmd5.json", "md5")
        except (OSError, ValueError) as e:  # no answer, or not JSON
            got = f"no answer ({e})"
        if got != hashlib.md5(data).hexdigest():
            print(f"[-] The reset script did not arrive intact on the remote (MD5 {got}); nothing was changed.")
            sys.exit(1)
        rce("(sh /tmp/factory_reset.sh --confirm > /tmp/factory_reset.log 2>&1 &)")
        print("[+] The reset script arrived intact and runs now: the remote reboots into the official")
        print("    stock firmware when it is done.")
        sys.exit(0)

    # Before step 1 or 2 change the remote: a stop here leaves it untouched
    global BACKUP_SKIP, BACKUP_UNATTENDED
    BACKUP_SKIP, BACKUP_UNATTENDED = backup_skip.SkipRequest(args.skip_file), args.no_backup_without_rollback
    if args.no_backup:
        backup_skip.refuse_or_skip(NO_BACKUP_WHY, BACKUP_UNATTENDED, args.backup)
    ssh_hostkeys.require_known_hosts()
    if args.reset_host_key:
        ssh_hostkeys.reset_host(REMOTE_IP)

    pub_path = ensure_ssh_key(args.key)
    priv_path = pub_path.with_suffix("")
    update_ssh_config(priv_path, write=args.ssh_config)

    pub_str = pub_path.read_text(encoding="utf-8").strip()

    if args.backup:
        if pre_state.mode == UsbMode.DRIVER_ERROR:
            _print_driver_error_and_exit()
        if not probe_tcp(REMOTE_IP, 22, timeout_s=2.0):
            print(f"[-] No SSH on {REMOTE_IP}:22. Root the remote first (setup_remote.py), then retry.")
            sys.exit(1)
        sys.exit(0 if backup_remote(priv_path) else 1)

    if args.step == 1:
        if pre_state.mode != UsbMode.USB_HID and pre_state.mode != UsbMode.DISCONNECTED:
            print(f"[!] Note: Device currently in {pre_state.mode} mode, Step 1 will attempt USB HID staging.")
        if not step1_enable_usb_debug(pub_str, skip_fw_check=args.skip_fw_check):
            sys.exit(1)
        if not wait_for_usb_transition():
            sys.exit(1)
        print(f"[*] Waiting for Dropbear SSH on {REMOTE_IP}:22...")
        if wait_for_ssh(REMOTE_IP, 22, timeout_s=60):
            print(f"\n[+] SUCCESS: Dropbear SSH is ONLINE at {REMOTE_IP}:22!")
            if not _finish_ssh_setup(priv_path, no_backup=args.no_backup, no_screen=args.no_screen):
                sys.exit(1)
        else:
            print(f"\n[-] Timed out waiting for Dropbear SSH on {REMOTE_IP}:22.")
            print_step1_instructions()
            sys.exit(1)
        return

    if args.step == 2:
        if pre_state.mode == UsbMode.DRIVER_ERROR:
            _print_driver_error_and_exit()
        if not probe_remote():
            print(f"[-] Cannot reach {REMOTE_IP}:{REMOTE_PORT}. Ensure USB Ethernet is enabled.")
            if pre_state.remediation_cmd:
                print(f"    Remediation: {pre_state.remediation_cmd}")
            sys.exit(1)
        if not step2_install_permanent_ssh(pub_path, no_screen=args.no_screen, no_backup=args.no_backup):
            sys.exit(1)
        post_state = detect_remote_usb_state(check_firmware=False)
        print_usb_state_banner(post_state, label="POST-INSTALL USB & NETWORK STATE")
        print_success(priv_path)
        return

    # Dynamic Automated Execution based on USB State
    if pre_state.mode == UsbMode.DISCONNECTED:
        # error_details: on USB but not openable (Linux); the banner above already said why
        if not pre_state.error_details:
            print("[-] Remote is not detected on USB bus.")
            print("    Ensure remote is plugged in via direct Micro-USB cable (bottom port) and powered ON.")
        sys.exit(1)

    if pre_state.mode == UsbMode.DRIVER_ERROR:
        _print_driver_error_and_exit()

    if pre_state.mode == UsbMode.USB_ETHERNET:
        if not pre_state.ip_valid and pre_state.remediation_cmd:
            print("[!] Warning: Host network adapter lacks a static IP in 192.168.2.0/24 that no other adapter has.")
            print(f"    Action required: {pre_state.remediation_cmd}")

        if probe_tcp(REMOTE_IP, 22, timeout_s=0.5):
            print(f"[+] Remote is ALREADY online with SSH active at {REMOTE_IP}:22!")
            if not _finish_ssh_setup(priv_path, no_backup=True, no_screen=args.no_screen):
                sys.exit(1)
            return

        if probe_remote():
            print(f"[+] Remote USB Ethernet active at {REMOTE_IP}:{REMOTE_PORT}. Running Step 2 directly...")
            if not step2_install_permanent_ssh(pub_path, no_screen=args.no_screen, no_backup=args.no_backup):
                print("[-] Step 2 failed.")
                sys.exit(1)
            post_state = detect_remote_usb_state(check_firmware=False)
            print_usb_state_banner(post_state, label="POST-INSTALL USB & NETWORK STATE")
            print_success(priv_path)
            return

    # In USB HID mode -> Stage Dropbear directly over USB HID and reboot
    if not step1_enable_usb_debug(pub_str, skip_fw_check=args.skip_fw_check):
        print("[-] USB HID staging failed. Aborting.")
        sys.exit(1)

    if not wait_for_usb_transition():
        sys.exit(1)

    print(f"\n[*] Waiting for Dropbear SSH on {REMOTE_IP}:22 (up to 60s)...")
    if wait_for_ssh(REMOTE_IP, 22, timeout_s=60):
        print(f"\n[+] SUCCESS: Dropbear SSH is ONLINE at {REMOTE_IP}:22!")
        if not _finish_ssh_setup(priv_path, no_backup=args.no_backup, no_screen=args.no_screen):
            sys.exit(1)
        return

    print(f"\n[-] Timed out waiting for SSH. Network adapter may need static IP.")
    print_step1_instructions()
    print("[*] Re-checking for SSH connection (press Ctrl+C to cancel)...")
    if wait_for_ssh(REMOTE_IP, 22, timeout_s=60):
        print(f"\n[+] SUCCESS: Dropbear SSH is ONLINE at {REMOTE_IP}:22!")
        if not _finish_ssh_setup(priv_path, no_backup=args.no_backup, no_screen=args.no_screen):
            sys.exit(1)
        return
    sys.exit(1)


def print_success(priv_path: pathlib.Path):
    print("\n" + "=" * 70)
    print(" [+] INSTALLATION COMPLETE! REMOTE IS PERMANENTLY ROOTED")
    print("=" * 70)
    print(" Features enabled:")
    print("  + Hardware watchdog disabled (/etc/nowatchdog)")
    print("  + Dropbear SSH daemon installed on NAND (/data/dropbearmulti)")
    print("  + USB Ethernet & Dropbear auto-start on boot (/etc/init.d/rcS.local)")
    print()
    print(" Connect to your remote anytime over USB:")
    priv_q = ssh_hostkeys.format_ssh_path(priv_path)
    print(f"    ssh -i {priv_q} root@{REMOTE_IP}")
    print(" or simply:")
    print(f"    ssh root@{REMOTE_IP}")
    print()
    if STOCK_KERNEL:
        print(" The stock UI starts at the next boot (restart the remote if it shows no UI).")
        print(" Next Step: switch the remote to the Linux 6.18 system, then install the UI:")
        print("    python tools/install_remote_kernel6.py")
        print(f"    python remote/deploy_remote.py --key {priv_q}")
    else:
        print(" Next Step: Install Harmony-NG Custom Firmware & UI:")
        print(f"    python remote/deploy_remote.py --key {priv_q}")
    print("=" * 70 + "\n")



if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    main()
