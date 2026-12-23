#!/usr/bin/env python3
"""Cross-platform USB device state, Windows driver, IP diagnostics, and firmware verification.

Supported OS: Windows, Linux, macOS.
"""

from __future__ import annotations

import json
import os
import pathlib
import platform
import re
import socket
import subprocess
import sys
import time
from dataclasses import dataclass
from typing import Optional, Tuple

REMOTE_IP = "192.168.2.1"
REMOTE_HTTP_PORT = 8088
REMOTE_SSH_PORT = 22

REMOTE_PID = 0xC12B
PRO_PID = 0xC132  # also listed as the Pro Hub (tools/harmony_hid.py HUB_PRO_PID): see the note there
HARMONY_VID = 0x046D

# RNDIS / Gadget USB IDs
RNDIS_VID_PIDS = [
    (0x0525, 0xA4A2),  # Linux USB Ethernet/RNDIS Gadget
    (0x050D, 0x010D),  # Belkin USB Ethernet Gadget
    (0x046D, 0xC12B),  # Logitech touchscreen remote in composite/gadget mode
    (0x046D, 0xC132),  # Logitech Pro in composite/gadget mode
]


class UsbMode:
    USB_HID = "USB_HID"
    USB_ETHERNET = "USB_ETHERNET"
    DRIVER_ERROR = "DRIVER_ERROR"
    DISCONNECTED = "DISCONNECTED"


@dataclass
class UsbState:
    mode: str
    vid: int = HARMONY_VID
    pid: Optional[int] = None
    description: str = ""
    adapter_name: Optional[str] = None
    adapter_desc: Optional[str] = None
    adapter_guid: Optional[str] = None   # Windows: the adapter's InterfaceGuid
    ip_address: Optional[str] = None
    ip_valid: bool = False
    # the remote's own adapter is up and has no address but a self-assigned one (169.254.x.x), or none:
    # a static one may be set on it
    needs_address: bool = False
    driver_ok: bool = True
    error_code: Optional[int] = None
    error_details: Optional[str] = None
    fw_version: Optional[str] = None
    fw_skin: Optional[int] = None
    fw_latest: Optional[str] = None
    fw_up_to_date: Optional[bool] = None
    http_reachable: bool = False
    ssh_reachable: bool = False
    remediation_cmd: Optional[str] = None


def _is_usb_network_ip(ip: str) -> bool:
    return ip.startswith("192.168.2.")


def _is_link_local_ip(ip: Optional[str]) -> bool:
    """An address the computer gave itself, when no DHCP server answered"""
    return (ip or "").startswith("169.254.")


def probe_tcp_route(ip: str, port: int, timeout_s: float = 0.5) -> tuple[bool, Optional[str]]:
    """Probe if TCP port is open; return (reachable_via_usb, non_usb_local_ip_if_routed_elsewhere)."""
    s = socket.socket()
    s.settimeout(timeout_s)
    try:
        s.connect((ip, port))
        local_ip = s.getsockname()[0]
        if _is_usb_network_ip(ip) and not _is_usb_network_ip(local_ip):
            return False, local_ip
        return True, None
    except Exception:
        return False, None
    finally:
        try:
            s.close()
        except Exception:
            pass


def probe_tcp(ip: str, port: int, timeout_s: float = 0.5) -> bool:
    """Probe if TCP port is open (and routed via USB network for 192.168.2.x targets)."""
    ok, _ = probe_tcp_route(ip, port, timeout_s=timeout_s)
    return ok


def _query_windows_state() -> tuple[Optional[str], Optional[dict], list[dict], list[dict]]:
    """Query Windows PnP devices, network adapters, and IP addresses via PowerShell."""
    ps_script = """
$pnp = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object {
    $_.Class -ne 'HIDClass' -and (
        $_.FriendlyName -like '*RNDIS*' -or
        $_.FriendlyName -like '*Ethernet Gadget*' -or
        $_.FriendlyName -like '*Composite Gadget*' -or
        $_.InstanceId -like '*VID_046D&PID_C12B*' -or
        $_.InstanceId -like '*VID_046D&PID_C132*' -or
        $_.InstanceId -like '*VID_0525&PID_A4A2*' -or
        $_.InstanceId -like '*VID_050D&PID_010D*'
    )
} | Select-Object FriendlyName, InstanceId, Status, Class, Problem

$adapters = Get-NetAdapter -ErrorAction SilentlyContinue | Select-Object Name, InterfaceDescription, Status, MacAddress, PnPDeviceID, @{n='InterfaceGuid';e={[string]$_.InterfaceGuid}}
$ips = Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue | Select-Object InterfaceAlias, IPAddress, PrefixLength, @{n='AddressState';e={[string]$_.AddressState}}

@{
    Pnp = @($pnp)
    Adapters = @($adapters)
    IPs = @($ips)
} | ConvertTo-Json -Depth 3
"""
    try:
        res = subprocess.run(
            ["powershell", "-NoProfile", "-Command", ps_script],
            capture_output=True,
            text=True,
            timeout=8,
        )
        if res.returncode == 0 and res.stdout.strip():
            data = json.loads(res.stdout)
            pnp = data.get("Pnp", [])
            adapters = data.get("Adapters", [])
            ips = data.get("IPs", [])
            return None, pnp[0] if pnp else None, adapters, ips
    except Exception as e:
        return str(e), None, [], []
    return None, None, [], []


def _windows_static_ips(exclude_guid: Optional[str]) -> set[str]:
    """Static IPv4 addresses set on every Windows adapter except exclude_guid, hidden ones too
    (an unplugged remote's adapter keeps its address in the registry). Empty when the adapter's
    GUID is unknown, since its own address could not be told apart then."""
    if not exclude_guid:
        return set()
    try:
        import winreg
        path = r"SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Interfaces"
        used: set[str] = set()
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, path) as root:
            for i in range(winreg.QueryInfoKey(root)[0]):
                guid = winreg.EnumKey(root, i)
                if exclude_guid and guid.lower() == exclude_guid.lower():
                    continue
                with winreg.OpenKey(root, guid) as key:
                    try:
                        used.update(a for a in winreg.QueryValueEx(key, "IPAddress")[0] if a)
                    except OSError:
                        pass
        return used
    except (ImportError, OSError):
        return set()


def free_host_ip(used: set[str]) -> str:
    """First host address of the remote's network that no other adapter has: 192.168.2.2, .3, ..."""
    return next((f"192.168.2.{n}" for n in range(2, 255) if f"192.168.2.{n}" not in used), "192.168.2.2")


def _vid_pid(text: str) -> Optional[tuple[int, int]]:
    """(VID, PID) from a Windows instance id such as USB\\VID_0525&PID_A4A2&MI_00\\..."""
    m = re.search(r"VID_([0-9A-Fa-f]{4})&PID_([0-9A-Fa-f]{4})", text or "")
    return (int(m.group(1), 16), int(m.group(2), 16)) if m else None


def _match_windows_adapter(pnp_dev: Optional[dict], adapters: list[dict]) -> Optional[dict]:
    """The network adapter of the remote's USB device.

    Phones in USB tethering mode and LTE sticks are RNDIS adapters too ("Remote NDIS based
    Internet Sharing Device"): the adapter is taken by its PnPDeviceID (same VID/PID as the
    remote's device). Only when Windows reports no PnPDeviceID at all is the description used.
    Every remote gets its own adapter, so an adapter that is Up comes before a Disconnected one."""
    want = _vid_pid((pnp_dev or {}).get("InstanceId", ""))
    adapters = sorted(adapters, key=lambda ad: ad.get("Status") != "Up")
    with_ids = [ad for ad in adapters if ad.get("PnPDeviceID")]
    if with_ids:
        for ad in with_ids:
            got = _vid_pid(ad.get("PnPDeviceID", ""))
            if got and (got == want or (want is None and got in RNDIS_VID_PIDS)):
                return ad
        return None
    for ad in adapters:
        ad_lower = f"{ad.get('Name', '')} {ad.get('InterfaceDescription', '')}".lower()
        if "ndis" in ad_lower or "rndis" in ad_lower or "ethernet gadget" in ad_lower or "acer" in ad_lower:
            return ad
    for ad in adapters:
        ad_desc = ad.get("InterfaceDescription", "").lower()
        if "usb" in ad_desc or "gadget" in ad_desc:
            return ad
    return None


def _windows_needs_address(adapter: dict, adapters: list[dict], own_ips: list[dict]) -> bool:
    """Whether a static address may be set on the adapter: it is up, its USB ids are the remote's, no other
    adapter that is up has such ids (which one is the remote's is not known then), and it has nothing but a
    self-assigned address, or no IPv4 address at all (#986: Windows with automatic addressing turned off
    gives itself none; the installer waits DHCP_WAIT for a DHCP address first)."""
    up = [ad for ad in adapters if ad.get("Status") == "Up" and _vid_pid(ad.get("PnPDeviceID", "")) in RNDIS_VID_PIDS]
    return (up == [adapter] and bool(adapter.get("InterfaceGuid"))
            and all(_is_link_local_ip(e.get("IPAddress")) for e in own_ips))


def _linux_usb_ids(if_path: pathlib.Path) -> Optional[tuple[int, int]]:
    """USB (VID, PID) of a network interface, from sysfs, or None when it has none."""
    dev = if_path / "device"
    for base in (dev, dev / ".."):
        try:
            vid = int((base / "idVendor").read_text().strip(), 16)
            pid = int((base / "idProduct").read_text().strip(), 16)
            return vid, pid
        except (OSError, ValueError):
            continue
    return None


def _query_linux_network(net_dir: pathlib.Path = pathlib.Path("/sys/class/net")) -> tuple[Optional[str], Optional[str], bool]:
    """Query Linux network interfaces for the remote's USB Ethernet adapter and 192.168.2.x IP.

    An interface with USB ids is the remote's only when the ids are a gadget's (RNDIS_VID_PIDS):
    a USB Ethernet dongle or dock (enx...) is not. Interfaces without readable ids fall back to
    the name and driver."""
    if not net_dir.is_dir():
        return None, None, False

    found_if: Optional[str] = None
    found_ip: Optional[str] = None
    found_by_id = False

    for if_path in sorted(net_dir.iterdir()):
        ifname = if_path.name
        if ifname == "lo":
            continue

        ids = _linux_usb_ids(if_path)
        if ids is not None:
            is_rndis = ids in RNDIS_VID_PIDS
        else:
            device_driver = if_path / "device" / "driver"
            driver_name = ""
            if device_driver.is_symlink() or device_driver.exists():
                driver_name = device_driver.resolve().name.lower()
            is_rndis = ("rndis" in driver_name or "cdc" in driver_name or
                        ifname.startswith("usb") or ifname.startswith("enx"))
        # An interface matched by its ids wins over one matched by its name
        if is_rndis and found_by_id and ids is None:
            continue

        if is_rndis:
            if ids is not None and not found_by_id:
                found_by_id = True
                found_ip = None
            found_if = ifname
            try:
                res = subprocess.run(["ip", "-j", "addr", "show", ifname], capture_output=True, text=True, timeout=3)
                if res.returncode == 0:
                    data = json.loads(res.stdout)
                    for if_info in data:
                        for addr_info in if_info.get("addr_info", []):
                            if addr_info.get("family") == "inet":
                                ip = addr_info.get("local", "")
                                if ip.startswith("192.168.2."):
                                    return ifname, ip, True
                                elif not found_ip:
                                    found_ip = ip
            except Exception:
                pass

    return found_if, found_ip, (found_ip is not None and found_ip.startswith("192.168.2."))


MACOS_NETWORK_SERVICES = ("RNDIS/Ethernet Gadget", "Harmony Remote")


def _query_macos_network() -> tuple[Optional[str], Optional[str], bool]:
    """Query macOS for the remote's USB network service and IP."""
    try:
        res = subprocess.run(["networksetup", "-listallnetworkservices"], capture_output=True, text=True, timeout=3)
        services = {line.strip() for line in res.stdout.splitlines()}
        fallback: Optional[tuple[str, Optional[str], bool]] = None
        for service in MACOS_NETWORK_SERVICES:
            if service in services:
                info_res = subprocess.run(
                    ["networksetup", "-getinfo", service],
                    capture_output=True,
                    text=True,
                    timeout=3,
                )
                ip_match = re.search(r"^IP address:\s*([0-9.]+)", info_res.stdout, re.MULTILINE)
                ip = ip_match.group(1) if ip_match else None
                is_valid = bool(ip and ip.startswith("192.168.2."))
                if is_valid:
                    return service, ip, True
                if fallback is None:
                    fallback = (service, ip, False)
        if fallback is not None:
            return fallback
    except Exception:
        pass
    return None, None, False


def detect_remote_usb_state(check_firmware: bool = True, query_service: bool = True) -> UsbState:
    """Detect remote connection state across Windows, Linux, and macOS.

    Returns a UsbState object describing USB mode, network, drivers, and firmware.
    check_firmware: read the skin and firmware version in USB HID mode. query_service: also ask
    Logitech's update service for the newest firmware (--skip-fw-check turns only this off).
    """
    state = UsbState(mode=UsbMode.DISCONNECTED)

    # 1. Quick probe for active network reachability (Ethernet mode already running)
    state.http_reachable = probe_tcp(REMOTE_IP, REMOTE_HTTP_PORT, timeout_s=0.3)
    state.ssh_reachable = probe_tcp(REMOTE_IP, REMOTE_SSH_PORT, timeout_s=0.3)

    # 2. Check for USB HID mode
    repo_dir = pathlib.Path(__file__).resolve().parent.parent
    if str(repo_dir) not in sys.path:
        sys.path.insert(0, str(repo_dir))

    hid_instance = None
    try:
        from tools.harmony_hid import HarmonyHid, usb_open_failure_message
        tried = []
        for candidate_pid in (REMOTE_PID, PRO_PID):
            try:
                h = HarmonyHid(pid=candidate_pid)
                tried.append(h)
                if h.open():
                    hid_instance = h
                    state.mode = UsbMode.USB_HID
                    state.pid = candidate_pid
                    state.description = (
                        "Logitech Harmony touchscreen remote (USB HID)"
                        if candidate_pid == REMOTE_PID
                        else "Logitech Harmony Pro 2400 (USB HID)"
                    )
                    break
            except Exception:
                continue
        if not hid_instance:
            # on USB but not openable (Linux: permissions, device in use): say why
            state.error_details = usb_open_failure_message(tried)
    except Exception:
        pass

    # If in USB HID mode, check firmware if requested
    if hid_instance and state.mode == UsbMode.USB_HID:
        if check_firmware:
            try:
                sysinfo = hid_instance.get_sysinfo()
                sw_version = (
                    sysinfo.get("fw_ver")
                    or sysinfo.get("sw_version")
                    or sysinfo.get("fw_version")
                    or sysinfo.get("version")
                    or ""
                ).strip()
                skin_str = str(sysinfo.get("skin", "111")).strip()
                if skin_str.startswith("0x") or skin_str.startswith("0X"):
                    try:
                        skin_id = int(skin_str, 16)
                    except ValueError:
                        skin_id = 111
                elif skin_str.isdigit():
                    skin_id = int(skin_str)
                else:
                    skin_id = 111

                state.fw_version = sw_version if sw_version else None
                state.fw_skin = skin_id

                from tools.harmony_firmware import (
                    is_unreachable_error,
                    known_latest_firmware,
                    known_newest_firmware,
                    query_latest_firmware,
                    query_latest_remote_firmware,
                )
                newest = known_newest_firmware(skin_id)
                known = known_latest_firmware(skin_id, state.fw_version)
                if known:
                    # already the newest firmware Logitech published: no need to ask its service
                    state.fw_latest = known
                    state.fw_up_to_date = True
                elif state.fw_version and query_service:
                    query_errors: list = []
                    latest_res = query_latest_firmware(skin_id, silent_on_empty=True, record_error=query_errors)
                    if not latest_res or not latest_res.get("Id"):
                        latest_res, _ = query_latest_remote_firmware(silent_on_empty=True, record_error=query_errors)
                    if latest_res and latest_res.get("Id"):
                        state.fw_latest = latest_res["Id"]
                        state.fw_up_to_date = (state.fw_version == state.fw_latest)
                    elif query_errors and is_unreachable_error(query_errors[-1]):
                        state.error_details = (f"Logitech's update service could not be reached ({query_errors[-1]}); "
                                               + (f"newest official firmware {newest}" if newest
                                                  else "newest firmware unknown"))
                    elif query_errors:
                        state.error_details = f"Firmware query error: {query_errors[-1]}"
                if state.fw_version and not state.fw_latest and newest:
                    # Not asked (--skip-fw-check) or no answer: the newest firmware Logitech published
                    # for this skin is known, and this remote does not run it
                    state.fw_latest = newest
                    state.fw_up_to_date = False
            except Exception as e:
                state.error_details = f"Firmware query error: {e}"
        hid_instance.close()
        return state

    # 3. Not in USB HID -> Check USB Ethernet / Drivers per OS
    cur_os = sys.platform

    if cur_os == "win32":
        err, pnp_dev, adapters, ips = _query_windows_state()
        if pnp_dev:
            name = pnp_dev.get("FriendlyName") or pnp_dev.get("InstanceId") or "RNDIS Gadget"
            problem = pnp_dev.get("Problem")
            dev_class = pnp_dev.get("Class") or ""

            # Check if device is bound to serial driver or in PnP problem state
            is_serial = (dev_class == "Ports" or "serial" in name.lower())
            has_problem = (problem and problem != "CM_PROB_NONE")

            if is_serial or has_problem:
                state.mode = UsbMode.DRIVER_ERROR
                state.driver_ok = False
                state.description = name
                state.error_code = 28
                if is_serial:
                    state.error_details = (
                        f"Remote ({name}) is bound to Windows USB Serial driver (COM port) instead of "
                        f"an RNDIS network adapter. Run tools/setup_remote_driver.ps1 to install RNDIS driver."
                    )
                else:
                    state.error_details = (
                        f"RNDIS hardware detected ({name}), but Windows driver failed to bind "
                        f"(Problem: {problem}). Exclamation mark in Device Manager."
                    )
                state.remediation_cmd = "powershell -ExecutionPolicy Bypass -File tools/setup_remote_driver.ps1"
                return state

            # Find matching network adapter
            matching_adapter = _match_windows_adapter(pnp_dev, adapters)

            if not matching_adapter:
                if not (state.http_reachable or state.ssh_reachable):
                    state.mode = UsbMode.DRIVER_ERROR
                    state.driver_ok = False
                    state.description = name
                    state.error_code = 28
                    state.error_details = (
                        f"RNDIS hardware detected ({name}), but no matching network adapter found in Windows. "
                        f"Run tools/setup_remote_driver.ps1 to install driver."
                    )
                    state.remediation_cmd = "powershell -ExecutionPolicy Bypass -File tools/setup_remote_driver.ps1"
                    return state

            state.mode = UsbMode.USB_ETHERNET
            state.driver_ok = True
            state.description = name

            if matching_adapter:
                state.adapter_name = matching_adapter.get("Name")
                state.adapter_desc = matching_adapter.get("InterfaceDescription")
                state.adapter_guid = matching_adapter.get("InterfaceGuid")

            # Windows can make a new adapter for each remote (or USB port), and the adapter of a
            # remote set up before keeps its address while hidden. Addresses held by other
            # adapters (static ones in the registry, live ones of any kind) are not offered again.
            used = _windows_static_ips((matching_adapter or {}).get("InterfaceGuid"))
            used |= {e.get("IPAddress", "") for e in ips
                     if e.get("InterfaceAlias") != (matching_adapter or {}).get("Name")}

            if matching_adapter:
                own_ips = [e for e in ips if e.get("InterfaceAlias") == state.adapter_name]
                state.needs_address = _windows_needs_address(matching_adapter, adapters, own_ips)
                for ip_entry in own_ips:
                    assigned_ip = ip_entry.get("IPAddress", "")
                    # a 192.168.2.x that is no good is the one to report and remove, not a 169.254.x.x beside it
                    if not state.ip_address or assigned_ip.startswith("192.168.2."):
                        state.ip_address = assigned_ip
                    # Bad when Windows marks it Duplicate or Invalid, or when another adapter
                    # holds it and the remote does not answer. A working address is kept.
                    if assigned_ip.startswith("192.168.2.") and assigned_ip != "192.168.2.1" and \
                            ip_entry.get("AddressState") not in ("Duplicate", "Invalid") and \
                            (assigned_ip not in used or state.http_reachable or state.ssh_reachable):
                        state.ip_valid = True
                        break

            if not state.ip_valid:
                target_alias = state.adapter_name or "Remote NDIS Compatible Device"
                remove = ""
                if (state.ip_address or "").startswith("192.168.2."):
                    remove = (f'Remove-NetIPAddress -InterfaceAlias "{target_alias}" '
                              f'-IPAddress {state.ip_address} -Confirm:$false; ')
                state.remediation_cmd = remove + (
                    f'New-NetIPAddress -InterfaceAlias "{target_alias}" '
                    f'-IPAddress {free_host_ip(used)} -PrefixLength 24'
                )
            return state

        # If no explicit PnP RNDIS device found, but HTTP/SSH reachable, mark USB Ethernet
        if state.http_reachable or state.ssh_reachable:
            state.mode = UsbMode.USB_ETHERNET
            state.driver_ok = True
            state.ip_valid = True
            state.ip_address = "192.168.2.2"
            state.description = "Active USB Ethernet Gadget"
            return state

    elif cur_os == "darwin":
        if_name, if_ip, ip_ok = _query_macos_network()
        if if_name:
            state.mode = UsbMode.USB_ETHERNET
            state.adapter_name = if_name
            state.ip_address = if_ip
            state.ip_valid = ip_ok
            # no address at all: the service is listed while the remote is unplugged too
            state.needs_address = _is_link_local_ip(if_ip)
            if not ip_ok:
                state.remediation_cmd = (
                    f'sudo networksetup -setmanual "{if_name}" 192.168.2.2 255.255.255.0'
                )
            return state

        if state.http_reachable or state.ssh_reachable:
            state.mode = UsbMode.USB_ETHERNET
            state.ip_valid = True
            state.ip_address = "192.168.2.2"
            state.description = "Active USB Ethernet Gadget"
            return state

    else:  # Linux / other
        if_name, if_ip, ip_ok = _query_linux_network()
        if if_name:
            state.mode = UsbMode.USB_ETHERNET
            state.adapter_name = if_name
            state.ip_address = if_ip
            state.ip_valid = ip_ok
            state.needs_address = not if_ip or _is_link_local_ip(if_ip)   # many systems assign themselves none
            if not ip_ok:
                state.remediation_cmd = (
                    f"sudo ip addr add 192.168.2.2/24 dev {if_name} && sudo ip link set {if_name} up"
                )
            return state

        if state.http_reachable or state.ssh_reachable:
            state.mode = UsbMode.USB_ETHERNET
            state.ip_valid = True
            state.ip_address = "192.168.2.2"
            state.description = "Active USB Ethernet Gadget"
            return state

    return state


def print_usb_state_banner(state: UsbState, label: str = "USB DEVICE & NETWORK STATE") -> None:
    """Print structured, clear status banner before/after setup steps."""
    box_w = 70
    print("\n" + "=" * box_w)
    print(f" [{label}]")
    print("=" * box_w)

    os_desc = f"{platform.system()} ({platform.release()})"
    print(f" Host OS:          {os_desc}")

    if state.mode == UsbMode.USB_HID:
        print(f" Connection Mode:  [+] USB HID (Logitech 046D:{state.pid:04X})")
        print(f" Device Model:     {state.description}")
        if state.fw_version:
            from tools.harmony_firmware import SKIN_NAMES
            skin_name = SKIN_NAMES.get(state.fw_skin, f"Harmony Remote (Skin {state.fw_skin})")
            print(f" Hardware Skin:    {skin_name} (ID: {state.fw_skin})")
            print(f" Firmware Version: {state.fw_version}")
            if state.fw_latest:
                status_str = "[+] Up to date" if state.fw_up_to_date else f"[!] OUTDATED (Latest: {state.fw_latest})"
                print(f" Firmware Status:  {status_str}")
        else:
            print(" Firmware Version: [-] NOT RETRIEVED (Device did not return sysinfo)")
        if state.error_details:
            # e.g. Logitech's update service could not be reached
            print(f" Details:          {state.error_details}")

    elif state.mode == UsbMode.USB_ETHERNET:
        print(" Connection Mode:  [+] USB Ethernet (RNDIS Gadget)")
        if state.description:
            print(f" Device:           {state.description}")
        if state.adapter_name:
            print(f" Host Adapter:     {state.adapter_name}")
            if state.adapter_desc:
                print(f" Description:      {state.adapter_desc}")
        if state.ip_address:
            if state.ip_valid:
                ip_status = "[+] Correct (192.168.2.x)"
            elif state.ip_address.startswith("192.168.2."):
                ip_status = "[-] INCORRECT (duplicate, or held by another adapter and the remote does not answer)"
            else:
                ip_status = f"[-] INCORRECT (Found {state.ip_address})"
            print(f" Host IPv4:        {state.ip_address} -> {ip_status}")
        else:
            print(" Host IPv4:        [-] Not Assigned (Requires a static IP in 192.168.2.0/24)")

        http_str = "[+] Online" if state.http_reachable else "[-] Offline"
        ssh_str = "[+] Online (Port 22)" if state.ssh_reachable else "[-] Offline"
        print(f" Remote HTTP 8088: {http_str}")
        print(f" Remote SSH:       {ssh_str}")

        if not state.ip_valid and state.remediation_cmd:
            print("-" * box_w)
            print(" [!] ACTION REQUIRED: CONFIGURE STATIC IP:")
            print(f"     {state.remediation_cmd}")

    elif state.mode == UsbMode.DRIVER_ERROR:
        print(" Connection Mode:  [-] DRIVER ERROR / MISSING DRIVER")
        print(f" Device:           {state.description}")
        if state.error_details:
            print(f" Details:          {state.error_details}")
        print("-" * box_w)
        print(" [!] ACTION REQUIRED (WINDOWS RNDIS DRIVER):")
        print("     Run the automated setup tool (elevated):")
        print("         powershell -ExecutionPolicy Bypass -File tools/setup_remote_driver.ps1")
        print("     Or let setup_remote.py trigger driver installation automatically.")

    else:
        print(" Connection Mode:  [-] DISCONNECTED")
        if state.error_details:
            for line in state.error_details.splitlines():
                print(f" {line}")
        else:
            print(" Remote is not detected on USB bus.")
            print(" Ensure remote is plugged directly via Micro-USB (not charging dock).")

    print("=" * box_w + "\n")


def require_firmware_or_exit(hid, skin_default: int = 111) -> tuple[str, int]:
    """Retrieve firmware version over USB HID. Hard abort if retrieval fails."""
    try:
        sysinfo = hid.get_sysinfo()
        sw_version = (
            sysinfo.get("fw_ver")
            or sysinfo.get("sw_version")
            or sysinfo.get("fw_version")
            or sysinfo.get("version")
            or ""
        ).strip()
        skin_str = str(sysinfo.get("skin", str(skin_default))).strip()
        if skin_str.startswith("0x") or skin_str.startswith("0X"):
            try:
                skin_id = int(skin_str, 16)
            except ValueError:
                skin_id = skin_default
        elif skin_str.isdigit():
            skin_id = int(skin_str)
        else:
            skin_id = skin_default

        if not sw_version:
            # Fallback direct read attempt
            raw = hid.read_file("/sys/sysinfo")
            if raw:
                text = raw.decode("utf-8", errors="replace")
                for line in text.splitlines():
                    lower_line = line.lower()
                    if "fw_ver" in lower_line or "sw_version" in lower_line or "version" in lower_line:
                        parts = line.split(",", 1) if "," in line else (line.split("=", 1) if "=" in line else line.split(" ", 1))
                        if len(parts) == 2:
                            val = parts[1].strip()
                            if any(c.isdigit() for c in val):
                                sw_version = val
                                break

        if not sw_version:
            print("\n" + "!" * 70)
            print(" [-] CRITICAL ERROR: FAILED TO RETRIEVE FIRMWARE VERSION OVER USB HID")
            print("!" * 70)
            print(" Remote responded on USB HID, but refused or failed to return /sys/sysinfo.")
            print(" Execution cannot safely continue. Verify cable connection and remote state.")
            print("!" * 70 + "\n")
            sys.exit(1)

        return sw_version, skin_id
    except Exception as e:
        print("\n" + "!" * 70)
        print(f" [-] CRITICAL EXCEPTION: FIRMWARE RETRIEVAL FAILED OVER USB HID: {e}")
        print("!" * 70)
        sys.exit(1)
