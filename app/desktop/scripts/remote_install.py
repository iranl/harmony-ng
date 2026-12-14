"""Owner-authorized touchscreen install through the remote's USB network adapter."""
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tarfile
import tempfile
import time

import deploy_remote as deploy
import ssh_hostkeys
from tools.harmony_hid import HarmonyHid
from tools.usb_state import (detect_remote_usb_state, UsbMode, REMOTE_IP, REMOTE_PID, PRO_PID,
                             RNDIS_VID_PIDS, _linux_usb_ids)

MODELS = {99: "Touch", 100: "Ultimate", 102: "Ultimate One", 105: "Ultimate Home",
          108: "Ultimate Home", 111: "Elite", 112: "950", 116: "Pro 2400"}
ROOT = Path(deploy.__file__).resolve().parent


class Stop(Exception):
    pass


TEXT_ASSETS = {"remote_bidi_v1", "remote_fonts_v1.bin"}


def bundle_files(version):
    """4.0.3+ bundles include external bidi/font assets; pinned 4.0.2 bundles omit both."""
    if version == "4.0.2" and not any((deploy.BIN_DIR / name).exists() for name in TEXT_ASSETS):
        return (
            [p for p in deploy.DEPLOY_FILES if p.name not in TEXT_ASSETS],
            [p for p in deploy.REQUIRED_FILES if p.name not in TEXT_ASSETS],
        )
    return deploy.DEPLOY_FILES, deploy.REQUIRED_FILES


def check_files():
    version = (ROOT / "VERSION").read_text().strip()
    deploy.DEPLOY_FILES, deploy.REQUIRED_FILES = bundle_files(version)
    if deploy.runtime_platform() != "v4" or deploy.wrong_arch_files() or not deploy.theme_dirs():
        raise Stop("bundle")
    for path in [*deploy.DEPLOY_FILES, deploy.RCS_LOCAL_FILE]:
        if not path.is_file() or not path.stat().st_size:
            raise Stop("bundle")
    return version


def identity(blob):
    # Same length-prefixed records as payload/source/mfg_id.c.
    pos = 0x9000 if blob[0x9000:0x9008] == b"harmony!" else 0
    if blob[pos:pos+8] != b"harmony!":
        raise Stop("identity")
    pos += 8

    def record():
        nonlocal pos
        n = int.from_bytes(blob[pos:pos+4], "big")
        pos += 4
        if n > 4096 or pos+n > len(blob):
            raise Stop("identity")
        pos += n
        return blob[pos-n:pos].strip(b"\0 \r\n\t")

    fields = {}
    while pos + 8 <= len(blob):
        name = record()
        if not name:
            break
        value = record()
        if name in (b"skin", b"unitid"):
            fields[name] = value
        if len(fields) == 2:
            break
    unit = fields.get(b"unitid", b"")
    raw = fields.get(b"skin", b"").lower()
    if not re.fullmatch(rb"[0-9]{14}-[0-9]{6}", unit) or not re.fullmatch(rb"(?:0x[0-9a-f]+|[0-9]+)", raw):
        raise Stop("identity")
    skin = int(raw, 16 if raw.startswith(b"0x") else 10)
    if skin not in MODELS:
        raise Stop("unsupported")
    return MODELS[skin], hashlib.sha256(unit).hexdigest()


def stock_info(pid):
    # Read the product information only. C132 can also be a Hub. Never guess a skin.
    if pid not in (REMOTE_PID, PRO_PID):
        raise Stop("identity")
    device = HarmonyHid(pid=pid)
    if not device.open():
        raise Stop("usb")
    try:
        info = device.get_sysinfo()
    finally:
        device.close()
    skin = info.get("skin", "").strip().lower()
    if not re.fullmatch(r"0x[0-9a-f]{1,4}|[0-9]{1,5}", skin):
        raise Stop("identity")
    model = MODELS.get(int(skin, 16 if skin.startswith("0x") else 10))
    if not model:
        raise Stop("unsupported")
    serial = info.get("serial_number", "").strip()
    version = next((info[k].strip() for k in ("fw_ver", "sw_version", "fw_version", "version")
                    if info.get(k)), "")
    if not re.fullmatch(r"[0-9]{14}-[0-9]{6}", serial) or not re.fullmatch(r"[0-9]{1,5}(?:\.[0-9]{1,5}){2,3}", version):
        raise Stop("stock_identity")
    return {"model": model, "token": hashlib.sha256(serial.encode("ascii")).hexdigest(),
            "state": "stock", "stock_version": version}


def linux_single_remote(bus=Path("/sys/bus/usb/devices")):
    # Before asking the platform HID helper to choose a device, rule out
    # two stock handsets, two gadgets or a mixture. A standard Hub may stay.
    candidates = []
    for item in bus.iterdir():
        try:
            ids = tuple(int((item / key).read_text().strip(), 16) for key in ("idVendor", "idProduct"))
        except FileNotFoundError:
            continue  # a USB interface, not a device
        if ids in RNDIS_VID_PIDS:
            candidates.append(item)
    if len(candidates) > 1:
        raise Stop("multiple")


def linux_adapter(name, net=Path("/sys/class/net")):
    # Discovery also accepts name-only matches. A firmware update needs exactly
    # one known USB gadget, on the chosen route, before even contacting SSH.
    matches = [item.name for item in net.iterdir() if _linux_usb_ids(item) in RNDIS_VID_PIDS]
    if len(matches) > 1:
        raise Stop("identity")
    if matches != [name]:
        raise Stop("driver")
    if not shutil.which("ip"):
        raise Stop("tools")
    routes = subprocess.run(["ip", "-j", "route", "get", REMOTE_IP],
                            capture_output=True, timeout=4, text=True)
    if routes.returncode:
        raise Stop("route")
    rows = json.loads(routes.stdout)
    if len(rows) != 1 or rows[0].get("dev") != name or rows[0].get("gateway"):
        raise Stop("route")


def usb_link(state=None):
    state = state or detect_remote_usb_state(check_firmware=False, probe_services=False)
    if state.mode == UsbMode.USB_HID:
        raise Stop("stock")
    if state.mode == UsbMode.DRIVER_ERROR:
        raise Stop("driver")
    if state.mode != UsbMode.USB_ETHERNET or not state.adapter_name or not state.ip_valid:
        raise Stop("usb")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.connect((REMOTE_IP, 22))
        if sock.getsockname()[0] != state.ip_address:
            raise Stop("route")
    if sys.platform.startswith("linux"):
        linux_single_remote()
        linux_adapter(state.adapter_name)
    # The authenticated owner connection is checked in inspect(), after this route check.


def read_ssh(ssh, cmd):
    result = subprocess.run([*ssh, cmd], capture_output=True, timeout=20)
    if result.returncode:
        raise Stop("owner")
    return result.stdout


def inspect(ssh):
    usb_link()
    if not read_ssh(ssh, "uname -m").strip().startswith(b"arm"):
        raise Stop("identity")
    blob = read_ssh(ssh, """for n in /sys/class/ubi/ubi*_*; do
        if [ "$(cat "$n/name" 2>/dev/null)" = mfg ]; then dd if="/dev/$(basename "$n")" bs=4096 count=11 2>/dev/null; exit; fi
        done
        d=$(awk '/"mfg"/ {sub(":","",$1); print $1; exit}' /proc/mtd)
        [ -n "$d" ] && dd if="/dev/$d" bs=4096 count=11 2>/dev/null""")
    return identity(blob)


def runtime_state(ssh):
    # Existing and legacy installs must never be mistaken for a first install.
    result = read_ssh(ssh, """if [ -e /data/remote_ui ] || [ -e /data/elite_ui ] || [ -e /data/codex_elite ]; then
        echo update
    elif [ -d /opt/luadraws ] && [ -d /data ] && [ -d /etc ]; then
        echo first_install
    fi""").strip()
    if result not in (b"first_install", b"update"):
        raise Stop("preflight")
    return result.decode("ascii")


def backup_folder(token):
    if not re.fullmatch("[0-9a-f]{64}", token):
        raise Stop("identity")
    if sys.platform.startswith("linux"):
        root = Path(os.environ.get("XDG_STATE_HOME", ""))
        if not root.is_absolute():
            root = Path.home() / ".local/state"
        base = root / "harmony-ng/backups"
        base.mkdir(parents=True, exist_ok=True, mode=0o700)
        if base.is_symlink() or base.stat().st_mode & 0o077:
            raise Stop("backup")
        directory = base / "remotes" / token
    else:
        local = os.environ.get("LOCALAPPDATA")
        root = Path(local) if local else Path.home() / "Library/Application Support"
        directory = root / "Harmony-NG/Backups/Remotes" / token
    directory.mkdir(parents=True, exist_ok=True, mode=0o700)
    if sys.platform.startswith("linux") and (directory.parent.is_symlink() or directory.is_symlink()
                                             or directory.stat().st_mode & 0o077):
        raise Stop("backup")
    if shutil.disk_usage(directory).free < 512 * 1024**2:
        raise Stop("space")
    return directory


def verify_backup(path):
    # An interrupted stream can still have a readable tar index.
    size = path.stat().st_size
    if size < 2048 or size % 512:
        raise Stop("backup")
    with tarfile.open(path, "r:") as archive:
        names = [m.name for m in archive if m.isfile() and m.size > 0]
        # tarfile can silently stop at a malformed later header. Check both
        # end blocks and all padding from the last parsed entry, not just EOF.
        remaining = size - archive.offset
        if remaining < 1024:
            raise Stop("backup")
        archive.fileobj.seek(archive.offset)
        while remaining:
            chunk = archive.fileobj.read(min(remaining, 65536))
            if not chunk or chunk.strip(b"\x00"):
                raise Stop("backup")
            remaining -= len(chunk)
        if not all(any(n.startswith(prefix) for n in names) for prefix in ("data/", "opt/luadraws/", "etc/")):
            raise Stop("backup")


def backup(ssh, token):
    directory = backup_folder(token)
    # BusyBox dispatches by executable name. Randomize the directory, not argv[0].
    scratch = "/tmp/hng-backup-" + os.urandom(8).hex()
    tmp = scratch + "/busybox"
    created = False
    fd, name = tempfile.mkstemp(dir=directory, suffix=".partial")
    path = Path(name)
    try:
        with os.fdopen(fd, "wb") as archive:
            subprocess.run([*ssh, "mkdir -m 700 " + scratch], capture_output=True, timeout=20, check=True)
            created = True
            ssh_hostkeys.stage_busybox(ssh, ROOT / "bin/busybox", tmp, check=True)
            subprocess.run([*ssh, f"cd / && {tmp} tar -cf - data opt/luadraws etc"],
                           stdout=archive, stderr=subprocess.PIPE, timeout=900, check=True)
            archive.flush()
            os.fsync(archive.fileno())
        verify_backup(path)
        path.rename(path.with_suffix(".tar"))
    except (OSError, RuntimeError, subprocess.SubprocessError, tarfile.TarError) as error:
        raise Stop("backup") from error
    finally:
        path.unlink(missing_ok=True)
        if created:
            with contextlib.suppress(OSError, subprocess.SubprocessError):
                subprocess.run([*ssh, f"rm -f {tmp} && rmdir {scratch}"], capture_output=True, timeout=20)


def root_stock(expected):
    """Convert a factory-stock remote (USB HID) to owner-authorized USB network access.

    Runs the project's existing step-1 rooting over USB HID, then waits for the remote's
    USB network interface to come up. This performs no install and takes no backup: it only
    establishes authorized access. The caller re-verifies the unit identity afterwards and
    the normal first-install path (with its mandatory, verified backup) runs separately.
    """
    sys.path[:0] = [str(ROOT), str(ROOT.parent)]
    import setup_remote
    priv = setup_remote.resolve_default_key_path()
    try:
        pub = setup_remote.ensure_ssh_key(priv)
        # skip_fw_check=True keeps step 1 non-interactive (its firmware prompt uses input()).
        ok = setup_remote.step1_enable_usb_debug(pub.read_text("utf-8"), skip_fw_check=True)
    except SystemExit as exit:
        raise Stop("root") from exit
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        raise Stop("root") from error
    if not ok or not setup_remote.wait_for_ethernet():
        raise Stop("root")


def run_deploy(key, check):
    sys.argv = ["deploy_remote.py", "--key", str(key)] + (["--check"] if check else [])
    try:
        deploy.main()
    except SystemExit as result:
        if result.code:
            raise Stop("preflight" if check else "deploy") from result


def install(action, expected):
    version = check_files()
    if action == "bundle":
        if sys.platform.startswith("linux"):
            # Verify the frozen first-install entry point imports offline.
            import setup_remote
            if not callable(setup_remote.wait_for_ethernet):
                raise Stop("bundle")
        return {"version": version, "first_install": True}
    if action not in ("check", "usb-check", "install", "first-install", "root"):
        raise Stop("request")
    linux = sys.platform.startswith("linux")
    if linux:
        linux_single_remote()
    state = detect_remote_usb_state(check_firmware=False, probe_services=False)
    if linux and state.mode == UsbMode.DISCONNECTED and getattr(state, "error_details", ""):
        raise Stop("access")
    if action == "usb-check" and state.mode != UsbMode.USB_HID:
        raise Stop("network" if state.mode == UsbMode.USB_ETHERNET else "usb")
    if linux and action != "usb-check" and (action == "root" or state.mode == UsbMode.USB_ETHERNET):
        if not all(shutil.which(cmd) for cmd in ("ssh", "scp", "ssh-keygen", "ip")):
            raise Stop("tools")
    if state.mode == UsbMode.USB_HID:
        info = stock_info(state.pid)
        if expected and info["token"] != expected:
            raise Stop("changed")
        if action in ("check", "usb-check"):
            return {"version": version, **info}
        if action != "root":
            # A stock remote is read-only here; converting it is a separate, confirmed action.
            raise Stop("changed")
        # Convert this exact, owner-identified unit only, and only on explicit confirmation.
        if not expected or os.environ.get("HNG_ROOT_CONFIRM", "") != expected:
            raise Stop("owner")
        if linux:
            # Refuse before conversion if backups cannot be stored.
            backup_folder(expected)
        root_stock(expected)
        # The remote reboots into USB network mode; re-read it below as a fresh check.
        state = detect_remote_usb_state(check_firmware=False, probe_services=False)
        if state.mode == UsbMode.USB_HID:
            raise Stop("interrupted")
        action = "check"
    elif action == "root" and state.mode == UsbMode.USB_ETHERNET:
        # Only a factory-stock HID remote is converted; a networked remote is past this step.
        # A driver error or disconnect falls through to usb_link() for a precise diagnostic.
        raise Stop("changed")
    usb_link(state)
    if not all(shutil.which(cmd) for cmd in ("ssh", "scp")):
        raise Stop("tools")
    key = deploy.default_ssh_key()
    if not key:
        raise Stop("owner")
    ssh = ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=6",
           *ssh_hostkeys.ssh_options(REMOTE_IP), "-i", str(key), "root@" + REMOTE_IP]
    model, token = inspect(ssh)
    if (expected or action != "check") and expected != token:
        raise Stop("changed")
    mode = runtime_state(ssh)
    if action != "check" and action != ("first-install" if mode == "first_install" else "install"):
        raise Stop("changed")
    backup_folder(token)
    run_deploy(key, True)
    if action != "check":
        if inspect(ssh) != (model, token):
            raise Stop("changed")
        backup(ssh, token)
        if inspect(ssh) != (model, token) or runtime_state(ssh) != mode:
            raise Stop("changed")
        run_deploy(key, False)
        for _ in range(20):
            time.sleep(3)
            try:
                if inspect(ssh) != (model, token):
                    raise Stop("changed")
                hashes = read_ssh(ssh, "pidof remote_ui >/dev/null && md5sum /data/remote_ui /data/remote_sync")
                by_path = {parts[1]: parts[0] for line in hashes.splitlines()
                           if len(parts := line.split()) == 2}
                if all(hashlib.md5((ROOT / "bin" / name).read_bytes()).hexdigest().encode()
                       == by_path.get(b"/data/" + name.encode()) for name in ("remote_ui", "remote_sync")):
                    break
            except (OSError, subprocess.SubprocessError, Stop) as err:
                if isinstance(err, Stop) and str(err) == "changed":
                    raise
        else:
            raise Stop("unconfirmed")
        mode = "installed"
    return {"version": version, "model": model, "token": token, "state": mode}


if __name__ == "__main__":
    try:
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            result = install(sys.argv[1], os.environ.pop("HNG_HANDSET_EXPECTED", ""))
    except Stop as error:
        result = {"error": str(error)}
    except (Exception, SystemExit):
        result = {"error": "interrupted"}
    print(json.dumps(result))
    sys.exit(int("error" in result))
