#!/usr/bin/env python3
"""Logitech Harmony Hub & Remote Firmware & Asset Utility.

Features:
1. Query Logitech SUS servers for latest official firmware versions & URLs.
2. Download official .hfw2 firmware bundles directly from Logitech CloudFront/S3.
3. Extract full remote UI icon set from firmware squashfs filesystem.
4. Install/flash firmware to connected Hub or remote over raw USB HID
   without Logitech software or cloud tools.

Usage:
    # Query latest firmware versions from Logitech SUS
    python tools/harmony_firmware.py check

    # Download latest firmware for Hub or remote
    python tools/harmony_firmware.py download --target hub
    python tools/harmony_firmware.py download --target remote

    # Extract all remote UI icons/assets
    python tools/harmony_firmware.py extract-icons [--firmware <path.hfw2>] [--out-dir data/remote_icons/extracted]

    # Flash firmware to connected Hub or remote over USB
    python tools/harmony_firmware.py flash --target remote [--firmware <path.hfw2>] [--yes]
    python tools/harmony_firmware.py flash --target hub [--firmware <path.hfw2>] [--yes]

    # Which CA store verifies Logitech's service; install root certificates for Python
    python tools/harmony_firmware.py check-certs
    python tools/harmony_firmware.py install-certs
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import pathlib
import re
import shutil
import ssl
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET
import zipfile
from typing import Any, Iterator, Optional

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
REPO_DIR = SCRIPT_DIR.parent

if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools.harmony_hid import (
    usb_open_failure_message,
    HarmonyHid,
    HARMONY_VID,
    HUB_PID,
    HUB_PRO_PID,
    REMOTE_PID,
    ALL_HUB_PIDS,
    encode_param_byte,
    encode_param_word_be,
    encode_param_dword_be,
    encode_param_string,
    build_primary_frames,
    build_data_frames,
)

# Logitech Software Update Service (SUS) endpoint and client key.
# SUS_API_KEY is not a secret of this project: it is the client key Logitech's own software (the
# MyHarmony desktop app and the Remote Recovery Tool) sends in the Logitech-SUS-Key header to the
# public firmware update service, and it has been documented publicly since 2021. The stock Hub
# firmware embeds its own key for the same service. It only allows fetching the official firmware
# bundles this tool downloads, so there is nothing to revoke or to remove from the history.
SUS_BASE_URL = "https://sus.dhg.myharmony.com/softwareupdatesplatform/softwareupdates/"
SUS_API_KEY = "UV6nr6k8ZqlLYksPWMOlv5qwNU2lo1j8Q57WgwE5"

# Known device skins
SKIN_NAMES = {
    97: "Harmony Hub",
    99: "Harmony Elite / Touch / Ultimate Remote",
    100: "Harmony Ultimate Remote (2013)",
    102: "Harmony Ultimate Remote",
    105: "Harmony Ultimate Home Remote",
    106: "Harmony Hub (Creemore)",
    108: "Harmony Smart Keyboard Remote",
    111: "Harmony Elite / Touch / Ultimate Remote",
    112: "Harmony 950 Remote",
    115: "Harmony Pro Hub (2400)",
    116: "Harmony Pro Remote (2400)",
}

DEFAULT_HUB_SKIN = 97
DEFAULT_ELITE_SKIN = 111
# Skins of the touchscreen remotes: one of them without a bundle of its own gets the bundle of
# another remote skin on purpose (DEFAULT_ELITE_SKIN, REMOTE_FALLBACK_SKINS)
REMOTE_SKINS = (99, 100, 102, 105, 108, 111, 112, 116)
REMOTE_FALLBACK_SKINS = [111, 112, 102, 105, 99]

# The newest firmware Logitech's update service offered per skin, as its "Id" (the short version the
# device reports in fw_ver, also the version in the downloaded file names, e.g.
# hub_97_4.15.600.hfw2), checked 2026-12. Skins 97 and 106 have separate images of the same version:
# image 4.15.600.440906 (skin 97) and image 4.15.600.2987731 (skin 106, #271), both Id 4.15.600;
# these long image builds are not the Id. Pro Hub 10.0.230, Pro Remote 10.0.215, and the remote
# bundle 4.15.330, whose Description.xml lists skins 99, 100, 102, 105, 108, 111 and 112 as
# intended devices.
# The bundles themselves are downloaded to firmware/, which is not in the repository.
# The service stopped answering in December 2026: a device that already runs one of these versions
# needs no query, and the tools do not wait for the service to time out.
_REMOTE_LATEST = "4.15.330"
KNOWN_LATEST_FIRMWARE = {
    97: "4.15.600",     # Harmony Hub
    106: "4.15.600",    # Harmony Hub (Creemore): its own image of the same version
    115: "10.0.230",    # Harmony Pro Hub (2400)
    116: "10.0.215",    # Harmony Pro Remote (2400)
    99: _REMOTE_LATEST,
    100: _REMOTE_LATEST,
    102: _REMOTE_LATEST,
    105: _REMOTE_LATEST,
    108: _REMOTE_LATEST,
    111: _REMOTE_LATEST,
    112: _REMOTE_LATEST,
}


def known_latest_firmware(skin_id: Optional[int], version: Optional[str]) -> Optional[str]:
    """The newest firmware known for skin_id when version is that firmware, else None (the update
    service has to be asked)."""
    latest = KNOWN_LATEST_FIRMWARE.get(skin_id) if skin_id is not None else None
    if latest and version and version.strip() == latest:
        return latest
    return None


def known_newest_firmware(skin_id: Optional[int]) -> Optional[str]:
    """The newest firmware Logitech published for skin_id, when known (whatever the device runs)."""
    return KNOWN_LATEST_FIRMWARE.get(skin_id) if skin_id is not None else None


# ==============================================================================
# Logitech SUS Client
# ==============================================================================

def is_cert_error(exc: object) -> bool:
    """Check if an exception is an SSL certificate verification failure."""
    if isinstance(exc, (ssl.SSLCertVerificationError, ssl.CertificateError)):
        return True
    if isinstance(exc, ssl.SSLError):
        reason = (getattr(exc, "reason", "") or "")
        target = f"{reason} {exc}".lower()
        if "certificate_verify_failed" in target or "certificate verify failed" in target:
            return True
    if isinstance(exc, urllib.error.URLError):
        reason = getattr(exc, "reason", None)
        if isinstance(reason, BaseException) and reason is not exc:
            if is_cert_error(reason):
                return True
        elif isinstance(reason, str):
            r_lower = reason.lower()
            if "certificate verify failed" in r_lower or "certificate_verify_failed" in r_lower:
                return True
        msg = str(exc).lower()
        if "certificate verify failed" in msg or "certificate_verify_failed" in msg:
            return True
    if isinstance(exc, str):
        exc_lower = exc.lower()
        if "certificate verify failed" in exc_lower or "certificate_verify_failed" in exc_lower:
            return True
    return False



def print_cert_tip(err: object) -> None:
    """Point to install-certs, only for the error a Python without root certificates gives
    ("unable to get local issuer certificate", e.g. a python.org macOS build). Installing roots
    does not help with an expired certificate, a wrong host name or clock, or a proxy that
    inspects TLS, so those get no tip."""
    text = f"{err} {getattr(err, 'reason', '')}".lower()
    if "unable to get local issuer certificate" in text:
        python = "python" if sys.platform == "win32" else "python3"
        print(f"[*] Tip: this Python has no root certificates. Run '{python} tools/harmony_firmware.py "
              f"install-certs' to install them.", file=sys.stderr)


def report_query_error(err: BaseException) -> None:
    """Say why a query of Logitech's update service failed."""
    if is_cert_error(err):
        print(f"[-] Failed to query Logitech update service due to SSL certificate error: {err}", file=sys.stderr)
        print_cert_tip(err)
    elif isinstance(err, urllib.error.HTTPError):
        print(f"[-] Logitech update service answered HTTP {err.code} ({err.reason}).", file=sys.stderr)
    elif isinstance(err, (urllib.error.URLError, OSError)):
        print(f"[-] Error connecting to Logitech update service: {err}", file=sys.stderr)
    else:
        print(f"[-] Unexpected answer from Logitech update service: {err}", file=sys.stderr)


def describe_ca_source(source: str) -> str:
    if source == "bundled":
        return f"the bundled CA file ({bundled_cacert()})"
    return {"system": "the system CA store", "certifi": "the certifi package"}.get(source, source)


def check_python_certificates() -> tuple[bool, str, Optional[str]]:
    """Whether the tools can verify Logitech's update service, with the CA sources of
    verified_contexts() in the same order as the queries and downloads.

    Returns (ok, message, source): source is the store that verified ("system", "certifi" or
    "bundled"), None when none did or the service could not be reached."""
    req = urllib.request.Request("https://sus.dhg.myharmony.com", headers={"User-Agent": "Mozilla/5.0"})
    first_error: Optional[BaseException] = None
    for source, ctx in verified_contexts():
        try:
            with urllib.request.urlopen(req, timeout=5, context=ctx) as probe:
                probe.read(1)
        except urllib.error.HTTPError as e:
            # An HTTP status means the TLS handshake and the certificate check passed
            e.close()
        except Exception as e:
            if not is_cert_error(e):
                paths = ssl.get_default_verify_paths()
                has_ca = bool((paths.cafile and os.path.exists(paths.cafile)) or
                              (paths.capath and os.path.isdir(paths.capath)) or
                              (sys.platform == "win32"))
                if has_ca:
                    return True, f"CA certificates present (network probe skipped: {e})", None
                return False, f"No default CA certificates found in Python installation ({e})", None
            if first_error is None:
                first_error = e
            continue
        msg = f"verified with {describe_ca_source(source)}"
        if first_error is not None:
            msg += f"; the system CA store failed: {first_error}"
        return True, msg, source
    return False, f"Certificate verification failed: {first_error}", None


# The installers download from the network; a stalled run ends instead of hanging the tool
INSTALL_TIMEOUT_S = 300


def install_python_certificates(verbose: bool = True) -> bool:
    """Install or configure root certificates for Python (via certifi / macOS script).

    Only the explicit install-certs command calls this: it changes the Python installation of
    the user who runs it. The installers' output is shown as they run."""
    success = False

    # 1. On macOS, try the python.org Install Certificates.command script
    if sys.platform == "darwin":
        cmd_candidates = [
            pathlib.Path(sys.executable).parent / "Install Certificates.command",
            pathlib.Path(f"/Applications/Python {sys.version_info.major}.{sys.version_info.minor}/Install Certificates.command"),
        ]
        for script in cmd_candidates:
            if script.is_file():
                if verbose:
                    print(f"[*] Running macOS certificate installer: {script}")
                try:
                    res = subprocess.run(["/bin/sh", str(script)], timeout=INSTALL_TIMEOUT_S)
                    if res.returncode == 0:
                        if verbose:
                            print("[+] Successfully installed certificates via macOS script.")
                        success = True
                        break
                    elif verbose:
                        print(f"[-] Script failed (exit {res.returncode})", file=sys.stderr)
                except Exception as e:
                    if verbose:
                        print(f"[-] Failed to execute {script}: {e}", file=sys.stderr)

    # 2. Try pip install certifi across all platforms (the macOS script already did that)
    if not success:
        if verbose:
            print("[*] Installing/updating 'certifi' via pip...")
        try:
            res = subprocess.run([sys.executable, "-m", "pip", "install", "--upgrade", "certifi"],
                                 timeout=INSTALL_TIMEOUT_S)
            if res.returncode == 0:
                if verbose:
                    print("[+] Successfully installed 'certifi' package.")
                success = True
            elif verbose:
                print(f"[-] pip install failed (exit {res.returncode})", file=sys.stderr)
        except Exception as e:
            if verbose:
                print(f"[-] Failed to run pip: {e}", file=sys.stderr)

    # 3. On macOS, if certifi is now importable, symlink it to OpenSSL cafile if possible
    if sys.platform == "darwin":
        try:
            import certifi
            openssl_dir, openssl_cafile = os.path.split(ssl.get_default_verify_paths().openssl_cafile or "")
            if openssl_dir and openssl_cafile and os.path.isdir(openssl_dir):
                target = os.path.join(openssl_dir, openssl_cafile)
                if not os.path.exists(target):
                    try:
                        os.symlink(certifi.where(), target)
                        if verbose:
                            print(f"[+] Linked OpenSSL cafile {target} -> {certifi.where()}")
                    except OSError:
                        pass
        except ImportError:
            pass

    return success


def bundled_cacert() -> Optional[pathlib.Path]:
    """The CA file shipped with the tools: payload/config/cacert.pem in a repository checkout,
    config/cacert.pem in the Hub and remote release bundles (.github/workflows/release.yml)."""
    for path in (REPO_DIR / "payload" / "config" / "cacert.pem", REPO_DIR / "config" / "cacert.pem"):
        if path.is_file():
            return path
    return None


def get_ssl_context() -> ssl.SSLContext:
    """Normal certificate and host name checks with the system's CA store. Both the update service
    and the download host (CloudFront) have valid public certificates; with checks off, anyone on
    the path could hand the tool a firmware image to flash, together with its MD5 values."""
    return ssl.create_default_context()


def verified_contexts() -> Iterator[tuple[str, ssl.SSLContext]]:
    """The CA sources in the order they are tried, as (name, context):

    1. "system": the default store, as before (OS store, Linux ca-certificates, SSL_CERT_FILE)
    2. "certifi": the certifi package, when it is installed
    3. "bundled": the CA file shipped with the tools (bundled_cacert())

    Each source only changes which roots are trusted; every context keeps CERT_REQUIRED and the
    host name check (see get_ssl_context())."""
    yield "system", get_ssl_context()
    try:
        import certifi
        cafile = certifi.where()
    except ImportError:
        cafile = None
    for source, path in (("certifi", cafile), ("bundled", bundled_cacert())):
        if path and os.path.isfile(path):
            try:
                ctx = ssl.create_default_context(cafile=str(path))
            except (OSError, ssl.SSLError):
                continue
            yield source, ctx


def urlopen_verified(req: urllib.request.Request, timeout: float) -> tuple[Any, str]:
    """urllib.request.urlopen with the CA sources of verified_contexts(), in order.

    Returns (response, source name). Only a certificate error moves on to the next source; any
    other error is raised at once. When every source fails, the system store's certificate
    error is raised: it describes the machine's own setup."""
    first_error: Optional[BaseException] = None
    for source, ctx in verified_contexts():
        if ctx.verify_mode != ssl.CERT_REQUIRED or not ctx.check_hostname:
            raise ssl.SSLError(f"refusing an SSL context without certificate checks ({source})")
        try:
            return urllib.request.urlopen(req, timeout=timeout, context=ctx), source
        except Exception as e:
            if not is_cert_error(e):
                raise
            if first_error is None:
                first_error = e
    raise first_error


# The error of the first query that could not reach the update service (a timeout, no route, a
# refused connection): later queries of this run fail at once with it instead of waiting again.
_service_unreachable: Optional[BaseException] = None


def is_unreachable_error(err: object) -> bool:
    """Whether err means the update service could not be reached at all (not an HTTP answer and not
    a certificate problem of this machine)."""
    if isinstance(err, urllib.error.HTTPError) or is_cert_error(err):
        return False
    return isinstance(err, (urllib.error.URLError, OSError))


def service_unreachable() -> Optional[BaseException]:
    """The error of an earlier query of this run that could not reach the update service."""
    return _service_unreachable


def confirm_continue_without_check(err: BaseException, what: str, skip_option: str = "--skip-fw-check",
                                   current: Optional[str] = None, skin_id: Optional[int] = None,
                                   error_shown: bool = False) -> bool:
    """Ask whether to go on without the firmware check after the update service could not be
    reached. True to go on; an answer of "n" is False. Without a terminal to ask on, the check is
    skipped (as before, a failed check never stopped the tools).

    current and skin_id: the device's firmware and skin, to name the newest firmware when it is
    known. error_shown: the query already printed err."""
    detail = "" if error_shown else f" ({err})"
    print(f"[!] Logitech's update service could not be reached{detail}: no network, or Logitech's "
          f"service is down.", file=sys.stderr)
    newest = known_newest_firmware(skin_id)
    if current and newest:
        print(f"    This {what} runs {current}; the newest official firmware is {newest}. Updating needs "
              f"Logitech's download, which could not be reached.", file=sys.stderr)
    else:
        print(f"    The check for newer official {what} firmware is not possible now.", file=sys.stderr)
    print(f"    ({skip_option} skips this check.)", file=sys.stderr)
    if not sys.stdin or not sys.stdin.isatty():
        print("[*] Continuing without the firmware check.")
        return True
    try:
        ans = input("[?] Continue without the firmware check? (Y/n): ")
    except EOFError:
        return True
    return ans.strip().lower() not in ("n", "no")


def query_latest_firmware(skin_id: int, silent_on_empty: bool = False,
                           record_error: Optional[list] = None) -> Optional[dict[str, Any]]:
    """Query Logitech SUS for the latest image update result for a given skin ID."""
    global _service_unreachable
    if _service_unreachable is not None:
        if record_error is not None:
            record_error.append(_service_unreachable)
        if not silent_on_empty:
            print(f"[-] Error querying skin {skin_id}: {_service_unreachable}", file=sys.stderr)
        return None
    url = f"{SUS_BASE_URL}product/{skin_id}/unit/0/image/latest?trigger=usb&channel=production"
    headers = {
        "User-Agent": "Mozilla/5.0 (Windows NT 10.0; WOW64)",
        "Logitech-SUS-Key": SUS_API_KEY,
    }
    req = urllib.request.Request(url, headers=headers)
    try:
        resp, _source = urlopen_verified(req, timeout=10)
        with resp:
            body = resp.read()
            # The service answers 204 with no body for products it no longer offers on that endpoint
            # (e.g. skin 99 retired in favor of skins 111/112).
            if not body.strip():
                if not silent_on_empty:
                    print(f"[-] Logitech's update service returned no firmware for skin {skin_id} "
                          f"(HTTP {resp.status}, empty reply).", file=sys.stderr)
                return None
            data = json.loads(body.decode("utf-8"))
            result = data.get("GetLatestImageUpdateResult")
            if result and result.get("URI"):
                return result
    except urllib.error.HTTPError as e:
        if e.code != 404:
            if record_error is not None:
                record_error.append(e)
            if not silent_on_empty:
                print(f"[-] HTTP Error {e.code} querying skin {skin_id}: {e.reason}", file=sys.stderr)
    except Exception as e:
        if is_unreachable_error(e):
            _service_unreachable = e
        if record_error is not None:
            record_error.append(e)
        if not silent_on_empty:
            print(f"[-] Error querying skin {skin_id}: {e}", file=sys.stderr)
    return None


def query_latest_remote_firmware(silent_on_empty: bool = False,
                                 record_error: Optional[list] = None) -> tuple[Optional[dict[str, Any]], int]:
    """Query Logitech SUS for latest remote firmware, falling back across compatible skins."""
    errors: list[Exception] = record_error if record_error is not None else []
    for skin in REMOTE_FALLBACK_SKINS:
        res = query_latest_firmware(skin, silent_on_empty=True, record_error=errors)
        if res and res.get("URI"):
            return res, skin
    if not silent_on_empty:
        if errors:
            report_query_error(errors[-1])
        else:
            print(f"[-] Logitech's update service returned no firmware for the remote skins ({REMOTE_FALLBACK_SKINS}).", file=sys.stderr)
    return None, DEFAULT_ELITE_SKIN


def download_file(url: str, dest_path: pathlib.Path, progress_desc: str = "Downloading") -> bool:
    """Download file with live progress indicator."""
    dest_path.parent.mkdir(parents=True, exist_ok=True)
    temp_path = dest_path.with_suffix(dest_path.suffix + ".part")

    headers = {"User-Agent": "Mozilla/5.0"}
    req = urllib.request.Request(url, headers=headers)

    try:
        resp, _source = urlopen_verified(req, timeout=60)
        with resp:
            total_size = int(resp.headers.get("Content-Length", 0))
            downloaded = 0
            block_size = 65536
            start_time = time.time()

            with open(temp_path, "wb") as f:
                while True:
                    chunk = resp.read(block_size)
                    if not chunk:
                        break
                    f.write(chunk)
                    downloaded += len(chunk)

                    elapsed = max(0.001, time.time() - start_time)
                    rate_kb = (downloaded / 1024.0) / elapsed
                    if total_size > 0:
                        pct = (downloaded / total_size) * 100.0
                        print(
                            f"\r[*] {progress_desc}: {downloaded}/{total_size} bytes ({pct:5.1f}%) "
                            f"[{rate_kb:6.1f} KB/s]",
                            end="",
                            flush=True,
                        )
                    else:
                        print(
                            f"\r[*] {progress_desc}: {downloaded} bytes [{rate_kb:6.1f} KB/s]",
                            end="",
                            flush=True,
                        )
            print()
        if temp_path.is_file():
            if dest_path.is_file():
                dest_path.unlink()
            temp_path.rename(dest_path)
            return True
    except Exception as e:
        if temp_path.is_file():
            temp_path.unlink()
        print(f"\n[-] Download failed: {e}", file=sys.stderr)
        print_cert_tip(e)
        return False
    return False


def firmware_search_dirs(extra: Optional[str] = None) -> list[pathlib.Path]:
    """Folders searched for a saved firmware copy: firmware/ of this checkout or bundle, then the
    folder given with --firmware-dir or in $HARMONY_FIRMWARE_DIR."""
    dirs = [REPO_DIR / "firmware"]
    if extra:
        path = pathlib.Path(extra).expanduser()
        if path not in dirs:
            dirs.append(path)
    return dirs


def _version_key(version: str) -> tuple[int, ...]:
    return tuple(int(n) for n in re.findall(r"\d+", version))


def find_saved_firmware(target: str, skin: int, dirs: list[pathlib.Path]) -> Optional[pathlib.Path]:
    """The newest saved copy named <target>_<skin>_<version>.hfw2 (the name `download` gives it)
    in the folders given, or None."""
    found = []
    for folder in dirs:
        if folder.is_dir():
            found += [p for p in folder.glob(f"{target}_{skin}_*.hfw2") if p.is_file()]
    return max(found, key=lambda p: _version_key(p.stem.split("_", 2)[-1]), default=None)


def use_saved_firmware(target: str, skin: int, dirs: list[pathlib.Path], offline: bool) -> pathlib.Path:
    """Fall back to a saved copy when Logitech's service cannot be used, and say so. Exits when
    there is none; nothing has been written to the device at this point either way."""
    saved = find_saved_firmware(target, skin, dirs)
    why = "--offline was given" if offline else "Logitech's update service gave no usable firmware (reason above)"
    if saved is None:
        print(f"[-] No firmware to flash: {why}, and no saved copy named {target}_{skin}_<version>.hfw2 "
              "was found in:", file=sys.stderr)
        for folder in dirs:
            print(f"      {folder}", file=sys.stderr)
        print("    Nothing was changed on the device. Pass --firmware PATH.hfw2, put a saved copy in one of "
              "those folders (--firmware-dir adds one),", file=sys.stderr)
        print("    or save one now while the service still answers: "
              f"python tools/harmony_firmware.py download --target {target}", file=sys.stderr)
        sys.exit(1)
    version = saved.stem.split("_", 2)[-1]
    print(f"[!] {why[0].upper()}{why[1:]}: using the saved copy {saved} (version {version}).")
    print("    It was not compared with Logitech's current release. The bundle is still checked against "
          "the device's skin before anything is written.")
    return saved


# ==============================================================================
# Firmware Bundle Parser (.hfw2)
# ==============================================================================

class FirmwareImage:
    def __init__(
        self,
        name: str,
        remote_path: str,
        operation_type: str,
        size: int,
        checksum_type: str,
        checksum_expected: str,
        checksum_length: int,
        checksum_offset: int,
        checksum_seed: int,
        data: bytes,
    ):
        self.name = name
        self.remote_path = remote_path
        self.operation_type = operation_type
        self.size = size
        self.checksum_type = checksum_type
        self.checksum_expected = checksum_expected
        self.checksum_length = checksum_length
        self.checksum_offset = checksum_offset
        self.checksum_seed = checksum_seed
        self.data = data


class FirmwareBundle:
    def __init__(
        self,
        bundle_path: pathlib.Path,
        intended_skins: list[int],
        images: list[FirmwareImage],
        order_elements: list[dict[str, Any]],
    ):
        self.path = bundle_path
        self.intended_skins = intended_skins
        self.images = images
        self.order_elements = order_elements


def parse_hfw2_bundle(bundle_path: pathlib.Path) -> FirmwareBundle:
    """Parse .hfw2 zip archive and Description.xml."""
    if not bundle_path.is_file():
        raise FileNotFoundError(f"Firmware bundle not found: {bundle_path}")

    with zipfile.ZipFile(bundle_path, "r") as z:
        if "Description.xml" not in z.namelist():
            raise ValueError(f"Invalid bundle: Description.xml missing in {bundle_path.name}")

        desc_xml = z.read("Description.xml")
        root = ET.fromstring(desc_xml)

        intended_skins = []
        for skin in root.findall("./INTENDED/SKIN"):
            if skin.text and skin.text.strip():
                try:
                    intended_skins.append(int(skin.text.strip()))
                except ValueError:
                    pass

        files_node = {}
        for f in root.findall("./FILES/FILE"):
            name = (f.get("NAME") or "").strip()
            if name:
                files_node[name] = f

        order_elements = []
        for order in root.findall("./ORDER/ORDER_ELEMENT"):
            order_name = (order.get("NAME") or "").strip()
            reset_flag = (order.get("RESET") or "false").lower() == "true"
            order_elements.append({"name": order_name, "reset": reset_flag})

        images = []
        for elem in order_elements:
            img_name = elem["name"]
            if img_name not in files_node:
                continue
            f_node = files_node[img_name]
            remote_path = (f_node.get("PATH") or "").strip()
            op_type = (f_node.get("OPERATIONTYPE") or "firmwareupgrade").strip()
            data = z.read(img_name)

            cs_node = f_node.find("CHECKSUM")
            if cs_node is not None:
                cs_type = cs_node.get("TYPE", "MD5").strip()
                cs_expected = cs_node.get("EXPECTEDVALUE", "").strip()
                cs_len = int(cs_node.get("LENGTH", len(data)))
                cs_off = int(cs_node.get("OFFSET", 0))
                cs_seed = int(cs_node.get("SEED", 0))
            else:
                cs_type = "MD5"
                cs_expected = hashlib.md5(data).hexdigest()
                cs_len = len(data)
                cs_off = 0
                cs_seed = 0

            images.append(
                FirmwareImage(
                    name=img_name,
                    remote_path=remote_path,
                    operation_type=op_type,
                    size=len(data),
                    checksum_type=cs_type,
                    checksum_expected=cs_expected,
                    checksum_length=cs_len,
                    checksum_offset=cs_off,
                    checksum_seed=cs_seed,
                    data=data,
                )
            )

    return FirmwareBundle(bundle_path, intended_skins, images, order_elements)


# ==============================================================================
# Icon & Asset Extraction
# ==============================================================================

# The 7-Zip of the installer app's archive (scripts/package_installer.py), beside tools/
BUNDLED_7Z = pathlib.Path("7zip") / ("7z.exe" if os.name == "nt" else "7zz")


def find_7z_executable() -> Optional[str]:
    """Find 7z: the installer archive's own, then the system's."""
    if (REPO_DIR / BUNDLED_7Z).is_file():
        return str(REPO_DIR / BUNDLED_7Z)
    for name in ("7z", "7zz"):  # Homebrew's sevenzip installs as 7zz
        candidate = shutil.which(name)
        if candidate:
            return candidate
    for default_path in [
        r"C:\Program Files\7-Zip\7z.exe",
        r"C:\Program Files (x86)\7-Zip\7z.exe",
    ]:
        if os.path.isfile(default_path):
            return default_path
    return None


# Where a remote keeps the icons of its screen: the same folder extract_remote_icons() takes from
# a firmware bundle, so an archive built from either has the same files under the same names.
REMOTE_ICON_DIR = "opt/luadraws/appscommon/asset/"
# The stock set has about 1,350 icons. A backup with far fewer is a cut one: its archive would keep
# the deploy from ever offering the full set.
MIN_STOCK_ICONS = 1000


def remote_backup_candidates(base: Optional[pathlib.Path] = None) -> list[pathlib.Path]:
    """Backups of a rooted remote on this computer, newest first: backups/remote/*.tar in this
    folder, the configured backup location (HNG_BACKUP_DIR / backup_location), and in a remote
    release bundle next to it (harmony-remote-*). setup_remote.py writes them, with the remote's
    /opt/luadraws, which holds the stock icons."""
    base = base or REPO_DIR
    dirs = [base / "backups" / "remote"]
    try:
        from tools import backup_location  # type: ignore
    except ImportError:
        try:
            import backup_location  # type: ignore
        except ImportError:
            backup_location = None
    if backup_location is not None:
        try:
            resolved = backup_location.resolve(base / "backups", in_place=backup_location.runs_in_place(base))
            dirs.append(resolved / "remote")
        except Exception:
            pass
    dirs += sorted(base.parent.glob("harmony-remote-*/backups/remote"))
    found = {p.resolve() for d in dirs if d.is_dir() for p in d.glob("*.tar") if p.is_file()}
    return sorted(found, key=lambda p: p.stat().st_mtime, reverse=True)


def icons_from_remote_backup(backup: pathlib.Path, archive_path: pathlib.Path, minimum: int = 1) -> int:
    """Build the icon archive from a remote backup (a plain tar): its PNGs below
    opt/luadraws/appscommon/asset/, as icons/<path>, as extract_remote_icons() packs them. Needs
    neither 7-Zip nor the network. Returns the icons packed; 0 (and no archive) when the backup
    has fewer than minimum."""
    with tarfile.open(backup) as src:
        members = []
        for m in src.getmembers():
            name = m.name.lstrip("./")
            if not (m.isfile() and name.startswith(REMOTE_ICON_DIR) and name.lower().endswith(".png")):
                continue
            rel = name[len(REMOTE_ICON_DIR):]
            if rel and ".." not in pathlib.PurePosixPath(rel).parts:
                members.append((rel, m))
        if len(members) < minimum:
            return 0
        members.sort(key=lambda item: item[0])
        archive_path.parent.mkdir(parents=True, exist_ok=True)
        partial = archive_path.with_name(archive_path.name + ".part")
        try:
            with tarfile.open(partial, "w:gz") as out:
                for rel, m in members:
                    info = tarfile.TarInfo(f"icons/{rel}")
                    info.size = m.size
                    info.mtime = m.mtime
                    info.mode = 0o644
                    out.addfile(info, src.extractfile(m))
            os.replace(partial, archive_path)
        finally:
            if partial.exists():
                partial.unlink()
    return len(members)


def extract_remote_icons(
    firmware_path: pathlib.Path,
    output_dir: pathlib.Path,
    archive_path: Optional[pathlib.Path] = None,
    android_sync: bool = False,
) -> int:
    """Extract all icons from a remote .hfw2 -> ota-update.EzHex -> squashfs -> opt/luadraws."""
    seven_zip = find_7z_executable()
    if not seven_zip:
        raise RuntimeError(
            "7-Zip is required to unpack squashfs. Install 7-Zip (Windows), p7zip (Linux), "
            "or 'brew install sevenzip' (macOS)."
        )

    print(f"[*] Opening firmware bundle: {firmware_path.name}")
    with zipfile.ZipFile(firmware_path, "r") as z_outer:
        if "ota-update.EzHex" not in z_outer.namelist():
            raise ValueError(f"Bundle {firmware_path.name} does not contain ota-update.EzHex")
        ezhex_data = z_outer.read("ota-update.EzHex")

    print("[*] Extracting inner squashfs filesystem from ota-update.EzHex...")
    with zipfile.ZipFile(io.BytesIO(ezhex_data), "r") as z_inner:
        if "harmony-image.squashfs" not in z_inner.namelist():
            raise ValueError("ota-update.EzHex does not contain harmony-image.squashfs")
        squash_data = z_inner.read("harmony-image.squashfs")

    temp_squash = output_dir / ".harmony-image.squashfs.tmp"
    output_dir.mkdir(parents=True, exist_ok=True)
    try:
        temp_squash.write_bytes(squash_data)

        print("[*] Unpacking opt/luadraws/ from squashfs archive...")
        cmd = [
            seven_zip,
            "x",
            f"-o{output_dir}",
            str(temp_squash),
            # Outside Windows, 7-Zip only splits filter paths on "/", so build the filter with the host separator
            os.path.join("opt", "luadraws", "appscommon", "asset", "*"),
            "-r",
            "-y",
        ]
        res = subprocess.run(cmd, capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(f"7z extraction failed: {res.stderr}")

        # Flatten / consolidate icons into a convenient layout
        asset_root = output_dir / "opt" / "luadraws" / "appscommon" / "asset"
        consolidated_icons_dir = output_dir / "icons"
        consolidated_icons_dir.mkdir(parents=True, exist_ok=True)

        extracted_count = 0
        if asset_root.is_dir():
            for png_file in asset_root.rglob("*.png"):
                dest = consolidated_icons_dir / png_file.name
                shutil.copy2(png_file, dest)
                extracted_count += 1

        if extracted_count == 0:
            raise RuntimeError(f"7-Zip extracted no icons from opt/luadraws/appscommon/asset in {firmware_path.name}")
        print(f"[+] Successfully extracted {extracted_count} icons to: {consolidated_icons_dir}")

        if archive_path:
            archive_path.parent.mkdir(parents=True, exist_ok=True)
            print(f"[*] Packaging icons archive into {archive_path}...")
            import tarfile
            # Keep the firmware's directories: 359 file names have different images in
            # different directories, and the remote screen preview needs the ones the remote
            # uses. The Hub links every file into one flat directory when it unpacks.
            with tarfile.open(archive_path, "w:gz") as tar:
                for png_file in sorted(asset_root.rglob("*.png")):
                    tar.add(png_file, arcname=f"icons/{png_file.relative_to(asset_root).as_posix()}")
            print(f"[+] Successfully built: {archive_path} ({archive_path.stat().st_size:,} bytes)")

        if android_sync:
            android_icons_dir = REPO_DIR / "android-app" / "public" / "assets" / "icons"
            android_icons_dir.mkdir(parents=True, exist_ok=True)
            copied = 0
            for png_file in consolidated_icons_dir.glob("*.png"):
                shutil.copy2(png_file, android_icons_dir / png_file.name)
                copied += 1
            print(f"[+] Synced {copied} icons directly to Android app assets: {android_icons_dir}")

        return extracted_count
    finally:
        if temp_squash.is_file():
            temp_squash.unlink()


# ==============================================================================
# Firmware USB Flasher (Clean-room Implementation)
# ==============================================================================

def read_device_skin(hid: HarmonyHid) -> Optional[int]:
    """Skin id the connected device reports in /sys/sysinfo ("0x6F" or "111"), None if unknown."""
    try:
        value = str(hid.get_sysinfo().get("skin", "")).strip()
    except Exception:
        return None
    try:
        return int(value, 16) if value.lower().startswith("0x") else int(value, 10)
    except ValueError:
        return None


def bundle_skin_mismatch(bundle: FirmwareBundle, device_skin: Optional[int]) -> Optional[str]:
    """Why the bundle is not meant for a device of this skin, or None when its skin list has it."""
    if device_skin is None:
        return "the device did not report its skin"
    if not bundle.intended_skins:
        return "the bundle lists no intended skins"
    if device_skin not in bundle.intended_skins:
        name = SKIN_NAMES.get(device_skin, "unknown model")
        return f"device skin {device_skin} ({name}) is not in the bundle's intended skins {bundle.intended_skins}"
    return None


def fallback_bundle_allowed(bundle: FirmwareBundle, device_skin: Optional[int], fallback_skin: Optional[int]) -> bool:
    """A remote bundle chosen on purpose as the fallback for a remote without one of its own."""
    return (
        fallback_skin is not None
        and device_skin in REMOTE_SKINS
        and fallback_skin in REMOTE_SKINS
        and fallback_skin in bundle.intended_skins
    )


def flash_firmware(
    bundle: FirmwareBundle,
    target_device: str = "auto",
    dry_run: bool = False,
    skip_confirm: bool = False,
    force: bool = False,
    fallback_skin: Optional[int] = None,
) -> bool:
    """Flash firmware bundle directly to connected Hub or remote over USB HID.

    The bundle must list the skin the connected device reports (the USB id alone does not tell
    the model: 046D:C132 is listed both for a Pro Hub and for a remote); force=True flashes anyway.
    fallback_skin: the caller chose the bundle of this remote skin on purpose for a remote without
    a bundle of its own; it is accepted for a remote device when the bundle lists that skin.
    """
    # 1. Determine target PID
    if target_device.lower() == "hub":
        target_pids = [HUB_PID, HUB_PRO_PID]
    elif target_device.lower() in ("remote", "elite"):  # elite: the name before the rename
        target_pids = [REMOTE_PID]
    else:
        target_pids = [REMOTE_PID, HUB_PID, HUB_PRO_PID]

    print("[*] Probing USB HID for connected Harmony device...")
    hid: Optional[HarmonyHid] = None
    connected_pid = None

    tried = []
    for pid in target_pids:
        candidate = HarmonyHid(pid=pid)
        if candidate.open():
            hid = candidate
            connected_pid = pid
            break
        tried.append(candidate)

    if not hid or not connected_pid:
        failure = usb_open_failure_message(tried)
        if failure:
            print("[-] " + failure.replace("\n", "\n    "), file=sys.stderr)
        else:
            print("[-] No compatible Harmony device detected over USB HID.", file=sys.stderr)
            print("    Ensure device is plugged into USB and powered on.", file=sys.stderr)
        return False

    if connected_pid == REMOTE_PID:
        dev_name = "Harmony touchscreen remote (Elite / Ultimate / Touch / 950)"
    elif connected_pid == HUB_PRO_PID:
        dev_name = "Harmony Pro Hub (2400)"
    else:
        dev_name = "Harmony Hub"
    print(f"[+] Connected to {dev_name} (USB {HARMONY_VID:04X}:{connected_pid:04X})")

    # 2. The bundle must be meant for this device: its intended skins must list the device's skin
    device_skin = read_device_skin(hid)
    print(f"[*] Device skin: {device_skin if device_skin is not None else 'not reported'}; "
          f"bundle intended skins: {bundle.intended_skins or 'none listed'}")
    mismatch = bundle_skin_mismatch(bundle, device_skin)
    if mismatch and fallback_bundle_allowed(bundle, device_skin, fallback_skin):
        print(f"[*] {mismatch}: using it as the fallback bundle of skin {fallback_skin} "
              f"for a remote without a bundle of its own.")
        mismatch = None
    if mismatch and not force:
        print(f"[-] Refusing to flash {bundle.path.name}: {mismatch}. Pass --force to flash anyway.", file=sys.stderr)
        hid.close()
        return False
    if mismatch:
        print(f"[!] --force: flashing although {mismatch}.")

    # 3. Dry-run or confirmation
    for img in bundle.images:
        print(f"[*] Staged Image: {img.name} -> {img.remote_path} ({img.size} bytes, {img.checksum_type}={img.checksum_expected})")

    if dry_run:
        print("[+] Dry-run requested: Bundle validated, skipping actual flash write.")
        hid.close()
        return True

    if not skip_confirm:
        ans = input(f"\n[?] Flash {bundle.path.name} to {dev_name}? Device will reboot into bootloader updater! (y/N): ")
        if ans.strip().lower() != "y":
            print("[-] Cancelled by user.")
            hid.close()
            return False
            hid.disconnect()
            return False

    try:
        # 4. Reset USB filesystem on device
        print("[*] Resetting device USB filesystem state...")
        if not hid.reset_filesystem():
            print("[-] Reset filesystem returned unexpected response, continuing...")

        # 5. Flash each image
        for img in bundle.images:
            print(f"\n[*] Flashing {img.name} to {img.remote_path} ({img.size} bytes)...")
            handle_id = hid.open_file_write(img.remote_path, size=img.size)
            print(f"[*] Open write succeeded. Allocated handle ID: {handle_id}")

            start_t = time.time()

            def progress_cb(written: int, total: int):
                pct = (written / total) * 100.0 if total > 0 else 0
                elapsed = max(0.001, time.time() - start_t)
                rate = (written / 1024.0) / elapsed
                print(
                    f"\r[*] Writing payload: {written}/{total} bytes ({pct:5.1f}%) [{rate:6.1f} KB/s]",
                    end="",
                    flush=True,
                )

            # Stream chunk burst (burst size 5 packets of 62 bytes each = 310 bytes per burst)
            written = hid.write_file_chunks(handle_id, img.data, packets_per_chunk=5, progress_callback=progress_cb)
            print()
            if not written:
                # Never hand a partly written image to the device's updater
                print(f"[-] Writing {img.name} failed; device not reset, its current firmware stays.", file=sys.stderr)
                hid.close_file(handle_id)
                return False

            # Verify checksum on handle
            print(f"[*] Verifying checksum ({img.checksum_type}: {img.checksum_expected})...")
            cs_ok, cs_result = hid.verify_checksum(
                handle_id=handle_id,
                expected_md5=img.checksum_expected,
                length=img.checksum_length,
                offset=img.checksum_offset,
                seed=img.checksum_seed,
                checksum_type=img.checksum_type,
            )
            print(f"[*] Checksum result: {cs_result} (accepted={cs_ok})")
            if not cs_ok:
                # The device did not accept the image: never hand it to the updater
                print(f"[-] Checksum check of {img.name} failed ({cs_result}); device not reset, its current firmware stays.", file=sys.stderr)
                hid.close_file(handle_id)
                return False

            # Close handle
            print("[*] Closing file handle...")
            hid.close_file(handle_id)

        # 6. Check if order element requires reset / bootloader handoff
        needs_reset = any(elem.get("reset", False) for elem in bundle.order_elements)
        if needs_reset:
            print("\n[*] Triggering device bootloader flasher and reboot...")
            hid.finalize_reset()
            print("[+] Reset signal sent! Device is now rebooting and executing internal flash updater.")
            print("[+] Keep device connected until LED turns solid green / remote screen boots up.")

        return True
    finally:
        if hid:
            hid.close()


# ==============================================================================
# CLI Entry Point
# ==============================================================================

def main():
    parser = argparse.ArgumentParser(
        description="Logitech Harmony Hub & Remote Official Firmware & Icon Utility",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    subparsers = parser.add_subparsers(dest="action", required=True)

    # 1. check
    sub_check = subparsers.add_parser("check", help="Check latest firmware available on Logitech SUS servers")
    sub_check.add_argument("--all-skins", action="store_true", help="Scan all known skins (Hub, remotes, Pro, etc.)")

    # 2. download
    sub_dl = subparsers.add_parser("download", help="Download official firmware bundle from Logitech servers")
    sub_dl.add_argument("--target", choices=["hub", "remote", "elite"], default="remote",
                        help="Target device (default: remote; elite is accepted as before)")
    sub_dl.add_argument("--skin", type=int, help="Explicit skin ID to download")
    sub_dl.add_argument("--out-dir", default=str(REPO_DIR / "firmware"), help="Directory to save downloaded bundle")
    sub_dl.add_argument("--extract-ezhex", action="store_true", help="Extract inner ota-update.EzHex after download")

    # 3. extract-icons
    sub_icons = subparsers.add_parser("extract-icons", help="Extract UI icon set from remote firmware")
    sub_icons.add_argument("--firmware", help="Path to local .hfw2 bundle (auto-downloads latest if omitted)")
    sub_icons.add_argument(
        "--from-backup",
        help="Build --archive from a rooted remote's backup (backups/remote/*.tar) instead of firmware. "
             "Without --firmware or --from-backup, with --archive: a remote backup on this computer is "
             "used when there is one, before any download",
    )
    sub_icons.add_argument(
        "--out-dir",
        default=None,
        help="Output directory for extracted icons (default: data/remote_icons/extracted)",
    )
    sub_icons.add_argument(
        "--archive",
        help="Optional destination path to generate compressed icons.tar.gz archive directly",
    )
    sub_icons.add_argument(
        "--android",
        action="store_true",
        help="Also sync extracted icons directly to android-app/public/assets/icons/",
    )

    # 4. flash / install
    sub_flash = subparsers.add_parser("flash", aliases=["install"], help="Flash firmware bundle directly over USB HID")
    sub_flash.add_argument("--target", choices=["auto", "hub", "remote", "elite"], default="auto",
                           help="Target device (default: auto; elite = remote)")
    sub_flash.add_argument("--firmware", help="Path to .hfw2 bundle (auto-downloads latest if omitted)")
    sub_flash.add_argument("--offline", action="store_true",
                           help="Do not contact Logitech's update service: flash the newest saved copy for the device")
    sub_flash.add_argument("--firmware-dir", default=os.environ.get("HARMONY_FIRMWARE_DIR"),
                           help="Folder to look in for a saved firmware copy, besides firmware/ "
                                "(default: $HARMONY_FIRMWARE_DIR). Used when Logitech's service cannot be used, or with --offline")
    sub_flash.add_argument("--dry-run", action="store_true", help="Validate bundle and intended skins without writing")
    sub_flash.add_argument("--yes", "-y", action="store_true", help="Skip confirmation prompt")
    sub_flash.add_argument("--force", action="store_true",
                           help="Flash even if the bundle's intended skins do not list the skin the device reports")

    # 5. check-certs
    subparsers.add_parser("check-certs", help="Check Python SSL root certificate installation")

    # 6. install-certs
    subparsers.add_parser("install-certs", help="Install or update Python SSL certificates (via certifi / macOS installer)")

    args = parser.parse_args()

    # ACTION: check-certs
    if args.action == "check-certs":
        ok, msg, _source = check_python_certificates()
        if ok:
            print(f"[+] SSL Certificate Check: PASS ({msg})")
            sys.exit(0)
        else:
            print(f"[-] SSL Certificate Check: FAIL ({msg})", file=sys.stderr)
            print_cert_tip(msg)
            sys.exit(1)

    # ACTION: install-certs
    elif args.action == "install-certs":
        ok, msg, source = check_python_certificates()
        if source == "system":
            print(f"[+] Nothing to do: the certificate check passes ({msg}).")
            sys.exit(0)
        if ok and source:
            print(f"[*] The firmware tools already work ({msg}); installing root certificates for Python anyway.")
        print("[*] Installing Python SSL root certificates...")
        if install_python_certificates(verbose=True):
            ok, msg, _source = check_python_certificates()
            if ok:
                print(f"[+] Certificates successfully verified: {msg}")
                sys.exit(0)
            else:
                print(f"[-] Installed certificates, but verification failed: {msg}", file=sys.stderr)
                sys.exit(1)
        else:
            print("[-] Certificate installation failed.", file=sys.stderr)
            sys.exit(1)

    # ACTION: check
    elif args.action == "check":
        skins_to_check = SKIN_NAMES.keys() if args.all_skins else [DEFAULT_HUB_SKIN, DEFAULT_ELITE_SKIN]
        print(f"[*] Querying Logitech SUS Platform for latest firmware:\n")
        print(f"{'Skin':<5} {'Device Name':<42} {'Version':<12} {'Size (B)':<10} {'URL'}")
        print("-" * 110)
        for skin in sorted(skins_to_check):
            name = SKIN_NAMES.get(skin, f"Skin {skin}")
            res = query_latest_firmware(skin)
            if res:
                ver = res.get("Id", "unknown")
                sz = res.get("Size", 0)
                uri = res.get("URI", "")
                print(f"{skin:<5} {name:<42} {ver:<12} {sz:<10} {uri}")
            else:
                print(f"{skin:<5} {name:<42} {'Not Found':<12}")
        print()

    # ACTION: download
    elif args.action == "download":
        if args.target in ("remote", "elite") and not args.skin:
            res, skin = query_latest_remote_firmware()
        else:
            skin = args.skin or (DEFAULT_HUB_SKIN if args.target == "hub" else DEFAULT_ELITE_SKIN)
            res = query_latest_firmware(skin)
        target_name = SKIN_NAMES.get(skin, f"Skin {skin}")
        print(f"[*] Resolving latest firmware for {target_name} (Skin {skin})...")
        if not res or not res.get("URI"):
            print(f"[-] Could not retrieve download URL for skin {skin}", file=sys.stderr)
            sys.exit(1)

        url = res["URI"]
        ver = res.get("Id", "latest")
        filename = f"{args.target}_{skin}_{ver}.hfw2"
        out_path = pathlib.Path(args.out_dir) / filename

        print(f"[*] Found firmware version: {ver} ({res.get('Size', 0)} bytes)")
        print(f"[*] Download URL: {url}")
        if not download_file(url, out_path, progress_desc=f"Downloading {filename}"):
            sys.exit(1)

        print(f"[+] Download complete: {out_path}")
        if args.extract_ezhex:
            with zipfile.ZipFile(out_path, "r") as z:
                if "ota-update.EzHex" in z.namelist():
                    ezhex_path = out_path.with_suffix(".EzHex")
                    ezhex_path.write_bytes(z.read("ota-update.EzHex"))
                    print(f"[+] Extracted: {ezhex_path}")

    # ACTION: extract-icons
    elif args.action == "extract-icons":
        fw_path = None
        backups: list[pathlib.Path] = []
        if args.from_backup:
            if args.out_dir is not None or args.android:
                print("[-] --from-backup builds --archive only (cannot be combined with --out-dir or --android).",
                      file=sys.stderr)
                sys.exit(2)
            backups = [pathlib.Path(args.from_backup)]
        elif args.archive and not args.firmware and args.out_dir is None and not args.android:
            backups = remote_backup_candidates()
        if backups and not args.archive:
            print("[-] --from-backup builds an archive: pass --archive PATH too.", file=sys.stderr)
            sys.exit(2)
        for backup in backups:
            print(f"[*] Taking the stock icons from a remote backup on this computer: {backup}")
            try:
                # a backup named by the user is taken as it is
                count = icons_from_remote_backup(backup, pathlib.Path(args.archive),
                                                 1 if args.from_backup else MIN_STOCK_ICONS)
            except (OSError, tarfile.TarError) as e:
                print(f"    [!] Could not read it ({e})")
                continue
            if count:
                print(f"[+] {count} icons packed into {args.archive} (no download needed)")
                return
            print("    [!] It has no icons (no opt/luadraws/appscommon/asset in it)" if args.from_backup else
                  f"    [!] It does not have the stock icon set (fewer than {MIN_STOCK_ICONS} icons)")
        if args.from_backup:
            sys.exit(1)
        if args.firmware:
            fw_path = pathlib.Path(args.firmware)
        else:
            # Check local firmware folder first
            firmware_dir = REPO_DIR / "firmware"
            candidates = sorted(list(firmware_dir.glob("*remote*.hfw2")) + list(firmware_dir.glob("*elite*.hfw2")),
                                key=lambda p: p.stat().st_mtime, reverse=True)
            if candidates:
                fw_path = candidates[0]
                print(f"[*] Using local remote firmware bundle: {fw_path}")
            else:
                print("[*] No local remote firmware specified. Downloading latest from Logitech...")
                res, skin = query_latest_remote_firmware()
                if not res or not res.get("URI"):
                    print("[-] Failed to query latest remote firmware URL. Pass --firmware PATH.hfw2, "
                          f"or put a remote .hfw2 bundle in {firmware_dir}. A rooted Harmony touchscreen "
                          "remote's backup has the same icons: --from-backup backups/remote/<file>.tar "
                          "(setup_remote.py writes it).", file=sys.stderr)
                    sys.exit(1)
                ver = res.get("Id", "latest")
                fw_path = firmware_dir / f"remote_{skin}_{ver}.hfw2"
                if not download_file(res["URI"], fw_path, progress_desc="Downloading remote firmware"):
                    sys.exit(1)

        out_dir = pathlib.Path(args.out_dir) if args.out_dir else (REPO_DIR / "data" / "remote_icons" / "extracted")
        arc_path = pathlib.Path(args.archive) if args.archive else None
        extract_remote_icons(fw_path, out_dir, archive_path=arc_path, android_sync=args.android)

    # ACTION: flash / install
    elif args.action in ["flash", "install"]:
        fw_path = None
        if args.firmware:
            fw_path = pathlib.Path(args.firmware)
        else:
            # Auto-detect for connected Harmony USB device
            print("[*] Auto-detecting connected Harmony USB device...")
            connected_pid = None
            # Pick the bundle for the device class that flash_firmware() will open below
            if args.target == "hub":
                probe_pids = [HUB_PID, HUB_PRO_PID]
            elif args.target in ("remote", "elite"):
                probe_pids = [REMOTE_PID]
            else:
                probe_pids = [REMOTE_PID, HUB_PID, HUB_PRO_PID]
            tried = []
            for pid in probe_pids:
                test_hid = HarmonyHid(pid=pid)
                if test_hid.open():
                    connected_pid = pid
                    test_hid.close()
                    break
                tried.append(test_hid)

            if not connected_pid:
                failure = usb_open_failure_message(tried)
                if failure:
                    print("[-] " + failure.replace("\n", "\n    "), file=sys.stderr)
                else:
                    print("[-] No Harmony device detected over USB. Specify --firmware manually or connect device.", file=sys.stderr)
                sys.exit(1)

            if connected_pid == REMOTE_PID:
                target = "remote"
                skin = DEFAULT_ELITE_SKIN
            elif connected_pid == HUB_PRO_PID:
                target = "hub"
                skin = 115
            else:
                target = "hub"
                skin = DEFAULT_HUB_SKIN
            res = None
            if args.offline:
                print("[*] --offline: Logitech's update service is not contacted.")
            elif target == "remote":
                res, skin = query_latest_remote_firmware()
            else:
                res = query_latest_firmware(skin)
            fw_path = None
            if res and res.get("URI"):
                print(f"[+] Detected {target.upper()} (Skin {skin}). Downloading latest official firmware...")
                ver = res.get("Id", "latest")
                candidate = REPO_DIR / "firmware" / f"{target}_{skin}_{ver}.hfw2"
                if candidate.is_file():
                    print(f"[*] Using cached firmware: {candidate}")
                    fw_path = candidate
                elif download_file(res["URI"], candidate, progress_desc=f"Downloading {candidate.name}"):
                    fw_path = candidate
                else:
                    print("[-] The download did not complete.", file=sys.stderr)
            if fw_path is None:
                print(f"[*] Detected {target.upper()} (Skin {skin}); looking for a saved firmware copy...")
                fw_path = use_saved_firmware(target, skin, firmware_search_dirs(args.firmware_dir), args.offline)

        bundle = parse_hfw2_bundle(fw_path)
        ok = flash_firmware(
            bundle=bundle,
            # the device detected above, so flash_firmware does not probe again
            target_device=args.target if args.firmware else target,
            dry_run=args.dry_run,
            skip_confirm=args.yes,
            force=args.force,
            # a remote gets the latest remote bundle (REMOTE_FALLBACK_SKINS), not one of its own skin
            fallback_skin=skin if not args.firmware and target == "remote" else None,
        )
        if not ok:
            sys.exit(1)


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    main()
