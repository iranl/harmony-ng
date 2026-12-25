#!/usr/bin/env python3
"""Deploy Harmony Hub Firmware, WebUI, and Configuration over SSH.

Unified cross-platform Python implementation based on build/deploy_hub.sh.

Usage:
    python build/deploy_hub.py <HUB_IP> [options]
"""

from __future__ import annotations

import argparse
import base64
import getpass
import gzip
import hashlib
import io
import json
import os
import pathlib
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
from collections.abc import Iterable
from typing import NamedTuple

# Shared SSH host key policy: tools/ssh_hostkeys.py (tools/ next to this script in a release bundle)
for _hk_dir in (pathlib.Path(__file__).resolve().parent, pathlib.Path(__file__).resolve().parent / "tools",
                pathlib.Path(__file__).resolve().parent.parent / "tools"):
    if (_hk_dir / "ssh_hostkeys.py").is_file():
        if str(_hk_dir) not in sys.path:
            sys.path.append(str(_hk_dir))
        break
import ssh_hostkeys  # noqa: E402
import ssh_session  # noqa: E402

# The new app's folder under the web root, served at /app/ (build_webui.APP_WWW; a release bundle
# has no build_webui.py)
APP_WWW = "app"
# The web root on the Hub, and the folder the web UI is unpacked in before its files are moved
# there: on the same file system (/cache), so each move is a rename, and outside the served folder
# The MD5 of an empty file: an icon archive of 0 bytes is no archive
EMPTY_MD5 = "d41d8cd98f00b204e9800998ecf8427e"
WWW_ROOT = "/cache/www"
WWW_STAGE = "/cache/.www-stage"
# The web UI's folders on the Hub, under /cache/www: their files' hashes are read before the upload
# and the folders are made readable after it
WWW_DIRS = ("", "assets", "assets/themes", APP_WWW, f"{APP_WWW}/assets")


def www_dir_paths(suffix: str = "") -> str:
    """The Hub's web UI folders (WWW_DIRS) as shell words, each followed by suffix"""
    return " ".join(f"{WWW_ROOT}/{d}".rstrip("/") + suffix for d in WWW_DIRS)


# Room kept free on the Hub's flash beyond the files an upload writes
FLASH_HEADROOM_KB = 32
# The BusyBox this tool deploys (bin/busybox)
HUB_BUSYBOX = "/cache/bin/busybox"
# The switch of payload/scripts/update.sh: the list of the new files, and the script that puts them
# in place together (the uploaded copy on a Hub that has none yet)
SWITCH_LIST = "/data/harmony/install_switch"
FIND_FINISH = 'f=/data/harmony/finish_install.sh; [ -f "$f" ] || f="$f.new"'
# Ends the trial of an update (payload/scripts/update_trial.sh), its list first: its watcher would go back
# to the previous version in the middle of the deploy, whose stopped services look like a failed update.
# The previous programs it keeps take room the deploy may need.
END_TRIAL = "rm -f /data/harmony/update_prev/list; rm -rf /data/harmony/update_prev"
# Renamed first, in this order (switch_list)
SWITCH_FIRST = ("/data/harmony/finish_install.sh", "/data/harmony/init.sh")


class ProgramFile(NamedTuple):
    """A file of the programs: they take their place on the Hub together (install_programs)"""
    src: pathlib.Path
    dst: str
    perm: str = "755"
    selftest: str = ""   # deploy_file_if_changed


def df_cmd(folder: str) -> str:
    """Shell printing "<free KB> <total KB>" of folder's file system, nothing when df fails: the
    Hub's BusyBox df, the one staged in RAM, then the system's (parse_space_reply reads it)"""
    return (f"({HUB_BUSYBOX} df -k '{folder}' 2>/dev/null || /tmp/busybox df -k '{folder}' 2>/dev/null || "
            f"df -k '{folder}' 2>/dev/null) | awk 'END {{ if (NR > 0 && NF >= 3) print $(NF-2), $(NF-4) }}'")


def flash_bytes(path: pathlib.Path) -> int:
    """What path takes on the Hub's compressed flash: the estimate of update.sh's flash_bytes()"""
    packed = len(gzip.compress(path.read_bytes(), 6))
    return min(path.stat().st_size, packed + packed // 4 + 128)


def flash_reserve_kb(mtd: str) -> int:
    """The room a write must leave, from /proc/mtd: update.sh's flash_reserve_kb()"""
    block = re.search(r'^mtd\d+: [0-9a-f]+ ([0-9a-f]+) "data"$', mtd, re.M | re.I)
    return int(block[1], 16) * 4 // 1024 if block else 256


def switch_list(files: Iterable[tuple[str, str]]) -> str:
    """The text of SWITCH_LIST for (MD5, file on the Hub) pairs. finish_install.sh, then init.sh, come
    first: a Hub from before them has an init.sh that does not know the list. Cut before init.sh is
    renamed, it starts its old programs, all of them; cut after, the new init.sh finishes the switch."""
    rank = {dst: i for i, dst in enumerate(SWITCH_FIRST)}
    ordered = sorted(files, key=lambda f: rank.get(f[1], len(rank)))
    return "".join(f"{md5} {dst}\n" for md5, dst in ordered) + "end\n"


def is_webui_page(rel: str) -> bool:
    """rel (relative to the web root) is the legacy UI's page or the new app's (index.html*): each
    names a bundle that must be on the Hub before it"""
    folder, _, name = rel.rpartition("/")
    return folder in ("", APP_WWW) and name.startswith("index.html")


def obsolete_webui_assets(remote_paths: Iterable[str], local_rels: set[str]) -> list[str]:
    """The Hub's web UI assets (the files of assets/ and app/assets/, not their subfolders) that the
    web UI being deployed, whose files relative to the web root are local_rels, no longer has"""
    folders = {f"{WWW_ROOT}/assets", f"{WWW_ROOT}/{APP_WWW}/assets"}
    return sorted(p for p in remote_paths
                  if p.rpartition("/")[0] in folders and p[len(WWW_ROOT) + 1:] not in local_rels)


def webui_moves_script(rels: list[str], obsolete: list[str]) -> str:
    """The shell the Hub runs in the stage folder once every file there (www/<rel>) passed its MD5
    check: the files of each folder moved into the web root in one mv, the assets first and the
    pages last, then the obsolete assets removed. The first failed move ends it (status 1): the
    pages after it and the old assets stay, so each web UI keeps a page whose bundle is there."""
    lines = []
    for pages in (False, True):
        folders: dict[str, list[str]] = {}
        for rel in rels:
            if is_webui_page(rel) == pages:
                folders.setdefault(rel.rpartition("/")[0], []).append(shlex.quote(f"www/{rel}"))
        for folder, staged in folders.items():
            dst = shlex.quote(f"{WWW_ROOT}/{folder}".rstrip("/"))
            files = " ".join(staged)
            lines.append(f"mkdir -p {dst} && mv -f {files} {dst}/ || exit 1")
    if obsolete:
        lines.append(f"rm -f {' '.join(map(shlex.quote, obsolete))} || true")
    return "".join(f"{line}\n" for line in lines)


def webui_install_cmd() -> str:
    """The Hub's side of the one-transfer web UI deploy: unpack the tar read from stdin (md5: the
    MD5 list of the files, moves: webui_moves_script, www/: the files) into WWW_STAGE, check every
    file, then run moves. Prints one status word: ok, or stage-failed, unpack-failed or
    staged-mismatch (nothing moved: the stage is removed), or move-failed (webui_moves_script)."""
    return (f"S='{WWW_STAGE}'; rm -rf \"$S\"; mkdir -p \"$S\" && cd \"$S\" || {{ echo stage-failed; exit; }}; "
            # tar in the PATH (the 6.18 root file system), else the one of the BusyBox deployed
            f"T=tar; command -v tar >/dev/null 2>&1 || T='{HUB_BUSYBOX} tar'; "
            "if ! $T -xf - >/dev/null 2>&1; then cd /; rm -rf \"$S\"; echo unpack-failed; exit; fi; "
            # an empty list (only obsolete assets to remove) has nothing to check
            "if [ -s md5 ] && ! md5sum -c md5 >/dev/null 2>&1; then cd /; rm -rf \"$S\"; echo staged-mismatch; exit; fi; "
            "sh moves >/dev/null 2>&1 && r=ok || r=move-failed; cd /; rm -rf \"$S\"; echo $r")


def find_default_ssh_key() -> str | None:
    """Find newest harmony_owner key or standard SSH key."""
    env_key = os.environ.get("SSH_KEY")
    if env_key and os.path.isfile(env_key):
        return env_key

    home = pathlib.Path.home()
    ssh_dir = home / ".ssh"
    if ssh_dir.is_dir():
        owner_keys = sorted(
            [p for p in ssh_dir.glob("harmony_owner_*") if not p.name.endswith(".pub")],
            key=lambda p: p.stat().st_mtime,
            reverse=True,
        )
        if owner_keys:
            return str(owner_keys[0])

        for std in ("id_ed25519",):  # the Hub server takes Ed25519 keys only
            cand = ssh_dir / std
            if cand.is_file():
                return str(cand)

    return None


ELF_MACHINE_MIPS = 8

# The core binaries a deploy needs (a deploy without hub_rf left the Hub without its RF daemon)
REQUIRED_HUB_BINARIES = ("hub_daemon", "hub_rf", "hub_btstack", "hub_util")


def elf_machine(path: pathlib.Path) -> int | None:
    """The ELF e_machine of a file, or None when it is not an ELF file."""
    try:
        with open(path, "rb") as f:
            head = f.read(20)
    except OSError:
        return None
    if len(head) < 20 or head[:4] != b"\x7fELF":
        return None
    order = "little" if head[5] == 1 else "big"
    return int.from_bytes(head[18:20], order)


def get_file_md5(path: pathlib.Path) -> str:
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest().lower()


def get_file_sha256(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest().lower()


def parse_space_reply(reply: str) -> tuple[int | None, int]:
    """Parse the "<avail> <total> <old>" reply of the free space check.

    Returns (free KB or None when unknown, KB the old copy frees). A filesystem
    reporting 0 KB in total (a tmpfs mounted without size= on the Hub's 2.6.31
    kernel, e.g. /tmp) has no usable figure, so its free space is unknown.
    """
    parts = reply.strip().split()
    if len(parts) < 3 or parts[0] == "unknown" or not parts[0].isdigit():
        old_kb = int(parts[-1]) if parts and parts[-1].isdigit() else 0
        return None, old_kb
    avail_kb = int(parts[0])
    total_kb = int(parts[1]) if parts[1].isdigit() else None
    old_kb = int(parts[2]) if len(parts) > 2 and parts[2].isdigit() else 0
    if total_kb == 0:
        avail_kb = None
    return avail_kb, old_kb


# The Hub has no recovery access point any more. On a Hub deployed with an older release this
# stops one still running (portal loop, DHCP server, hostapd, ath1) and removes its script, its
# settings, its log and the hub_util links it used (hub_portal, hub_dhcpd).
# The Hub's dropbearmulti takes Ed25519 user keys only: root's authorized_keys (dropbear reads
# the one in root's home) must hold one before it is installed, or the next reboot locks root out
# An Ed25519 key line in the shape dropbear reads: the key type at the very start, or after one
# options field (names not checked) and one blank, then one space, the whole 68-character key blob,
# a space or the end of the line. A line whose first word is another key type is skipped first.
# The same patterns, the same decision: has_ed25519_user_key() in payload/scripts/update.sh (stock
# BusyBox 1.13.4 grep).
ED25519_KEY_SKIP = r"^[[:blank:]]*\(ssh-\|ecdsa-\|sk-\)[^[:blank:]]*[[:blank:]]ssh-ed25519 "
ED25519_KEY_LINE = (r'^\([[:blank:]]*\([^[:blank:]"]\|"[^"]*"\)\{1,\}[[:blank:]]\)\{0,1\}'
                    r"ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI[A-Za-z0-9+/]\{43\}\( \|$\)")
ED25519_USER_KEY_CHECK = (
    "h=$(awk -F: '$1==\"root\"{print $6}' /etc/passwd 2>/dev/null); f=\"${h:-/home/root}/.ssh/authorized_keys\"; "
    "[ -f \"$f\" ] && grep -v '^[[:blank:]]*#' \"$f\" | grep -v '" + ED25519_KEY_SKIP + "' | "
    "grep -q '" + ED25519_KEY_LINE + "' && echo yes || echo no"
)

# Run on the uploaded dropbearmulti ($s) before it replaces the old one: a build that cannot start
# or whose scp crashes (seen with -mno-abicalls) would leave the Hub with a broken scp
DROPBEAR_SELFTEST = (
    'p=/tmp/.scp_probe.$$; echo x > "$p"; '
    '"$s" dropbear -V >/dev/null 2>&1 && printf "\\0\\0\\0" | "$s" scp -f "$p" >/dev/null 2>&1; t=$?; rm -f "$p"; '
    'if [ "$t" != 0 ]; then rm -f "$s"; echo selftest-failed; exit; fi; '
)

# Written when a deploy leaves the Logitech setup on the Hub out (--start-fresh), so a later deploy
# does not bring it in after all (stock_setup_step)
STOCK_LEFT_OUT_MARK = "/data/harmony/config/.stock_setup_left_out"
# On the Hub while a stock import is uploading: activities found with it are the import's own.
STOCK_PARTIAL_MARK = "/data/harmony/config/.stock_import_unfinished"

RECOVERY_AP_CLEANUP = (
    "if [ -f /var/run/hub-recovery-ap.pid ]; then "
    "_l=$(cat /var/run/hub-recovery-ap.pid 2>/dev/null); [ -n \"$_l\" ] && kill -9 \"$_l\" 2>/dev/null; "
    "rm -f /var/run/hub-recovery-ap.pid /tmp/hostapd-recovery.conf; "
    "killall -9 hub_portal hub_dhcpd hostapd 2>/dev/null; "
    "ifconfig ath1 down 2>/dev/null; wlanconfig ath1 destroy 2>/dev/null; "
    "fi; "
    "rm -f /data/harmony/recovery_ap.sh /data/harmony/scripts/recovery_ap.sh /data/harmony/bin/recovery_ap.sh "
    "/data/harmony/recovery_ap.conf /data/harmony/bin/hub_portal /data/harmony/bin/hub_dhcpd "
    "/tmp/harmony-recovery.log 2>/dev/null || true"
)


class HubDeployer:
    # remote_ui.version and an earlier install's /etc/harmony_version follow /data/harmony/VERSION.
    # /etc/harmony_version is rewritten only when it is there, as update.sh's stage_drop() does
    # (get_local_version() reads VERSION first; issue #805)
    VERSION_SYNC_CMD = (
        "cmp -s /data/harmony/VERSION /data/harmony/remote_ui.version || "
        "cp -f /data/harmony/VERSION /data/harmony/remote_ui.version 2>/dev/null; "
        "if [ -f /etc/harmony_version ] && [ -s /data/harmony/VERSION ]; then "
        "cmp -s /data/harmony/VERSION /etc/harmony_version || "
        "cat /data/harmony/VERSION > /etc/harmony_version; fi 2>/dev/null; true")

    def __init__(
        self,
        hub_host: str,
        hub_user: str = "root",
        ssh_key: str | None = None,
        ui_choice: str = "legacy",
        webui_only: bool = False,
        reboot_hub: bool = False,
        dry_run: bool = False,
        no_backup: bool = False,
        stage_remote_ota: bool = False,
        dev_btstack: bool = False,
        skip_kernel_check: bool = False,
        wifi_ssid: str | None = None,
        wifi_pass: str | None = None,
        password_stdin: bool = False,
        start_fresh: bool = False,
        import_stock_setup: bool = False,
        no_icons: bool = False,
        icon_archive: bool = False,
    ):
        self.hub_host = hub_host
        self.hub_user = hub_user
        self.ssh_key = ssh_key or find_default_ssh_key()
        self.session: ssh_session.Session | None = None   # run_ssh's one login (tools/ssh_session.py)
        self.ui_choice = "legacy" if ui_choice in ("legacy", "old", "android-app") else "new"
        self.webui_only = webui_only
        self.reboot_hub = reboot_hub
        self.dry_run = dry_run
        self.no_backup = no_backup
        self.start_fresh = start_fresh
        self.import_stock_setup = import_stock_setup
        self.no_icons = no_icons
        self.icon_archive = icon_archive
        self.stage_remote_ota = stage_remote_ota
        self.dev_btstack = dev_btstack
        self.skip_kernel_check = skip_kernel_check
        self.wifi_ssid = wifi_ssid
        self.wifi_pass = wifi_pass
        self.password_stdin = password_stdin   # an asked password is one line of stdin (no console)

        self.deploy_failures: list[str] = []
        # the last wait_for_services() ended with polls that found no SSH connection
        self.hub_unreachable = False
        self.remote_hashes: dict[str, str] = {}
        self.staged_ram_bb = False
        # Set once the Hub's services were stopped, cleared when the last step started them again
        self.services_stopped = False
        # The programs being uploaded as <file>.new (install_programs): dropped when it ends early
        self.pending: list[str] = []
        # What the services run when they start again after an early end (install_programs)
        self.programs_now = "the programs they had"

        # Resolve paths
        self.script_dir = pathlib.Path(__file__).resolve().parent
        self.repo_root = self.script_dir.parent
        self.bundle_layout = (self.script_dir / "bin").is_dir()
        # Dev BTstack build with info logs (build/build_btstack.sh), only in the repository layout
        self.dev_btstack_bin = self.script_dir / "output" / "hub_btstack_dev"

        if self.bundle_layout:
            # Release bundle layout
            self.bin_dir = self.script_dir / "bin"
            self.www_dir = self.script_dir / "www"
            self.scripts_dir = self.script_dir / "scripts"
            self.config_dir = self.script_dir / "config"
            self.fw_tool = self.script_dir / "tools" / "harmony_firmware.py"
            self.icons_tar = self.script_dir / "icons.tar.gz"
            # The bundle is self-contained: never take files from the folder it was unpacked in
            self.version_file = self.script_dir / "VERSION"
        else:
            # Repository layout
            self.bin_dir = self.repo_root / "payload" / "bin"
            self.www_dir = self.repo_root / "payload" / "www"
            self.scripts_dir = self.repo_root / "payload" / "scripts"
            self.config_dir = self.repo_root / "payload" / "config"
            self.fw_tool = self.repo_root / "tools" / "harmony_firmware.py"
            self.icons_tar = self.repo_root / "build" / "icons.tar.gz"
            self.version_file = self.repo_root / "VERSION"
            if not self.icons_tar.is_file() and (self.script_dir / "icons.tar.gz").is_file():
                self.icons_tar = self.script_dir / "icons.tar.gz"

    def wrong_arch_binaries(self) -> list[str]:
        """Local binaries this tool would install that are not built for the Hub (MIPS)."""
        wrong = []
        if self.bin_dir.is_dir():
            for f in sorted(self.bin_dir.iterdir()):
                m = elf_machine(f) if f.is_file() else None
                if m is not None and m != ELF_MACHINE_MIPS:
                    wrong.append(f.name)
        return wrong

    def find_kernel_images(self) -> tuple[pathlib.Path | None, pathlib.Path | None]:
        """The local kernel (harmony-hub-flash.uImage) and root file system (harmony-hub-rootfs.sqfs),
        both from one folder: kernel6/ of a release bundle, build/output/kernel6 of a checkout."""
        folder = self.script_dir / "kernel6" if self.bundle_layout else self.repo_root / "build" / "output" / "kernel6"
        flash_img, rootfs_img = folder / "harmony-hub-flash.uImage", folder / "harmony-hub-rootfs.sqfs"
        return (flash_img, rootfs_img) if flash_img.is_file() and rootfs_img.is_file() else (None, None)

    def find_install_kernel_tool(self) -> pathlib.Path | None:
        """tools/install_kernel6.py of the bundle or of the checkout"""
        tool = (self.script_dir if self.bundle_layout else self.repo_root) / "tools" / "install_kernel6.py"
        return tool if tool.is_file() else None

    def hub_system_differs(self, flash_img: pathlib.Path, rootfs_img: pathlib.Path) -> list[str] | None:
        """What of the Hub's 6.18 system differs from the local images, read from the flash
        partitions (install_kernel6.hub_images_cmd); None when it could not be read."""
        import install_kernel6  # tools/ is on sys.path (ssh_hostkeys)
        out = self.run_ssh(install_kernel6.hub_images_cmd(flash_img.stat().st_size, rootfs_img.stat().st_size)).stdout
        marked, hub_k, hub_r = install_kernel6.parse_hub_images(out)
        if not hub_k or not hub_r:
            return None
        local_k, local_r = get_file_sha256(flash_img), get_file_sha256(rootfs_img)
        differs = []
        if marked:
            differs.append("a kernel write mark is set (a write did not finish, or one is to be retried)")
        if hub_k != local_k:
            differs.append(f"kernel: local {local_k[:12]}, Hub {hub_k[:12]}")
        if hub_r != local_r:
            differs.append(f"root file system: local {local_r[:12]}, Hub {hub_r[:12]}")
        return differs

    def platform_file(self) -> pathlib.Path:
        """The platform mark of the binaries being deployed: bin/platform of a release bundle,
        build/output/platform of a checkout (build/compile_all.sh writes both)"""
        return self.bin_dir / "platform" if self.bundle_layout else self.repo_root / "build" / "output" / "platform"

    def local_platform(self) -> str:
        """The platform (payload/source/ota_source.h) of the binaries being deployed. Empty when
        there is none: not taken as v4, a v4-time64 build would pass."""
        try:
            return self.platform_file().read_text(encoding="utf-8").strip()
        except OSError:
            return ""

    def ssh_base(self) -> list[str]:
        """The ssh command line up to and including the Hub (user@host)"""
        cmd = [
            "ssh",
            "-o", "BatchMode=yes",
            *ssh_hostkeys.ssh_options(self.hub_host),
            "-o", "ConnectTimeout=5",
            # ConnectTimeout covers the connection and the banner only: a Hub that freezes in the
            # middle of a call ends it after 10 s (exit 255) instead of leaving ssh waiting
            "-o", "ServerAliveInterval=5", "-o", "ServerAliveCountMax=2",
        ]
        if self.ssh_key and os.path.isfile(self.ssh_key):
            cmd.extend(["-i", self.ssh_key])
        cmd.append(f"{self.hub_user}@{self.hub_host}")
        return cmd

    def get_ssh_cmd(self, cmd_str: str) -> list[str]:
        return [*self.ssh_base(), cmd_str]

    def ask_secret(self, prompt: str) -> str:
        """An asked password: from the console, or with --password-stdin one line of stdin"""
        if not self.password_stdin:
            return getpass.getpass(prompt).rstrip("\r\n")
        print(prompt, end="", flush=True)
        return sys.stdin.readline().rstrip("\r\n")

    def run_ssh(self, cmd_str: str) -> subprocess.CompletedProcess[str]:
        """cmd_str on the Hub; the deploy's commands share one login (issue #805 section 8.6)"""
        if self.session is None:
            self.session = ssh_session.Session(self.ssh_base())
        return self.session.run(cmd_str, timeout=None)

    # The Hub keeps only the icons of the archive its configuration uses (payload/source/icon_trim.c):
    # the archive goes up once, when the Hub has neither it nor the kept icons and its configuration
    # names icons (a stock import, or the Linux 6.18 installer removed it for room), or with
    # --icon-archive, which keeps all of it (the mark /data/harmony/icons_keep)
    # A name that came after the last trim (stock_icons/names.txt; not an uploaded icon's) needs it again
    ICONS_NEEDED_CHECK = (
        "if [ -e /data/harmony/icons_keep ]; then echo keep; "
        "elif [ -f /data/harmony/stock_icons/names.txt ] && ! cat /data/harmony/config/*.json /data/harmony/*.json "
        "2>/dev/null | grep -o -i '[^\"/]*[.]png[\"?#]' | tr 'A-Z' 'a-z' "
        "| sed 's/[.]png.$//;s/_smallon$//;t;s/_small$//;t;s/_on$//;t;s/_off$//' "
        "| grep -v -e '^device_' -e '^activity_' -e '^custom_' "
        "| grep -v -x -F -f /data/harmony/stock_icons/names.txt | grep -q .; then echo kept; "
        "elif cat /data/harmony/config/*.json /data/harmony/*.json 2>/dev/null | grep -q -i '[.]png\"'; "
        "then echo needed; else echo none; fi"
    )

    def icons_needed(self) -> str:
        """What the Hub says about its icons (ICONS_NEEDED_CHECK): keep, kept, needed or none"""
        res = self.run_ssh(self.ICONS_NEEDED_CHECK)
        answer = (res.stdout or "").strip()
        return answer if answer in ("keep", "kept", "needed", "none") else "none"

    def deploy_icon_archive(self) -> None:
        """The icon archive: with --icon-archive, or once when the Hub's configuration names icons
        it has no copy of (icons_needed); the Hub then keeps the icons in use and removes it"""
        if not self.icon_archive:
            if self.hub_has_icons():
                print(f"[*] {self.icons_tar.name}: the Hub has its icon archive: left as it is (it keeps the icons in use unless "
                      "--icon-archive marked it to keep all of it)")
                return
            need = self.icons_needed()
            if need == "keep":
                self.icon_archive = True  # the Hub keeps the whole archive: put it back
            elif need != "needed":
                print("[*] Icon archive: not needed (the Hub has the icons its configuration uses; new ones "
                      "come from the online catalog). --icon-archive installs the whole archive.")
                return
            else:
                print("[*] The Hub's configuration names icons it has no copy of: the icon archive goes up "
                      "once, and the Hub keeps the icons in use and removes it.")
        if not self.icons_tar.is_file() and self.hub_has_icons():
            # A release bundle has no icon archive: the Hub's own stays (building one would replace
            # it with icons from a remote backup or Logitech's firmware, issue #805)
            print(f"[*] {self.icons_tar.name} not found on host; the Hub has its icon archive: left as it is")
        elif not self.icons_tar.is_file() and self.no_icons:
            # no question and no download of Logitech's remote firmware: for scripts and installers
            # (an icons.tar.gz that exists is still deployed, below)
            print(f"    {'[dry-run] ' if self.dry_run else ''}--no-icons: {self.icons_tar.name} is not built; "
                  "Hub icons left as-is")
        elif not self.icons_tar.is_file() and self.dry_run:
            print(f"    [dry-run] {self.icons_tar.name} not found: deployment would offer to build it; Hub icons left as-is")
        elif not self.icons_tar.is_file() and self.fw_tool.is_file():
            print(f"\n[?] {self.icons_tar.name} not found on host.")
            question = (f"Build {self.icons_tar.name} now (about 1,350 device and activity icons: from a "
                        "remote backup on this computer when there is one, else from Logitech's remote "
                        "firmware)? [Y/n] ")
            try:
                reply = input(question)
            except EOFError:
                reply = "y"
            if not reply.strip() or reply.strip().lower().startswith("y"):
                print(f"[*] Building {self.icons_tar.name}...")
                subprocess.run([sys.executable, str(self.fw_tool), "extract-icons", "--archive", str(self.icons_tar)])

            if not self.icons_tar.is_file():
                print("[!] No icon archive: Hub icons left as-is. Harmony-NG works without them (the web "
                      "UI shows plain icons). To add them later, put a remote .hfw2 bundle in firmware/ or "
                      "keep a rooted remote's backup in backups/remote/, then deploy again: only the "
                      "icons are uploaded.")

        if self.icons_tar.is_file():
            # The Hub reads single icons from a packed archive (tools/icon_pack.py) instead of
            # unpacking about 6 MB of them into RAM; it is still a plain tar.gz for every reader
            try:
                import icon_pack
            except ImportError as e:
                # a bundle put together by hand, or an older tools/ folder: deploy as it is
                icon_pack = None
                print(f"    [!] tools/icon_pack.py not found ({e}): {self.icons_tar.name} deployed as it is, "
                      "the Hub unpacks it into RAM as before")
            icons_src = self.icons_tar
            packed_tmp = None
            if icon_pack and not icon_pack.is_packed(self.icons_tar):
                try:
                    if self.dry_run:
                        # pack into a temporary folder, under the archive's own name (the dry run
                        # prints it): its md5 is what the real run would upload
                        packed_tmp = tempfile.mkdtemp(prefix="icon_pack.")
                        packed_path = pathlib.Path(packed_tmp) / self.icons_tar.name
                        icon_pack.pack(self.icons_tar, packed_path)
                        icons_src = packed_path
                        print(f"    [dry-run] would repack {self.icons_tar.name} so the Hub reads icons from flash")
                    else:
                        print(f"[*] Repacking {self.icons_tar.name} so the Hub reads icons from flash (not RAM)...")
                        icon_pack.pack(self.icons_tar, self.icons_tar)
                except (OSError, ValueError, tarfile.TarError) as e:
                    print(f"    [!] Could not repack {self.icons_tar.name} ({e}): deployed as it is, "
                          "the Hub unpacks it into RAM as before")
            try:
                self.deploy_file_if_changed(icons_src, "/cache/icons.tar.gz", "644")
            finally:
                if packed_tmp:
                    shutil.rmtree(packed_tmp, ignore_errors=True)
            if not self.dry_run:
                self.run_ssh(
                    "if [ -f /data/harmony/icons.tar.gz ] && [ ! -L /data/harmony/icons.tar.gz ]; then rm -f /data/harmony/icons.tar.gz 2>/dev/null; fi; "
                    "[ -L /data/harmony/icons.tar.gz ] || ln -sf /cache/icons.tar.gz /data/harmony/icons.tar.gz 2>/dev/null"
                )
        if self.icon_archive and not self.dry_run:
            # the whole archive stays (payload/source/icon_trim.c): when it is there now
            self.run_ssh("[ -s /cache/icons.tar.gz ] && echo 1 > /data/harmony/icons_keep; true")

    def hub_has_icons(self) -> bool:
        """The Hub holds an icon archive (/cache/icons.tar.gz, not empty): from the MD5s the deploy
        read from the Hub (query_remote_hashes), in the dry run too"""
        md5 = self.remote_hashes.get("/cache/icons.tar.gz")
        return bool(md5) and md5 != EMPTY_MD5

    def kernel_incomplete(self) -> bool:
        """The Hub's last update left the kernel partition without a bootable kernel (update.sh)"""
        res = self.run_ssh("[ -e /tmp/harmony_kernel_incomplete ] && echo incomplete")
        return res.stdout.strip() == "incomplete"

    def ed25519_login_problem(self) -> str | None:
        """Why the Ed25519-only server would lock this PC out, or None. root's authorized_keys must
        hold an Ed25519 key, and this PC must log in with one (an Ed25519 line of another PC lets
        the deploy in over RSA, and this PC out after the restart)."""
        res = self.run_ssh(ED25519_USER_KEY_CHECK)
        answer = res.stdout.strip()
        if res.returncode != 0 or answer not in ("yes", "no"):
            return f"the Hub's authorized_keys could not be checked ({res.stderr.strip() or 'no answer'})."
        if answer == "no":
            return ("root's authorized_keys on the Hub has no Ed25519 key line the new SSH server takes\n"
                    "    (Ed25519 keys only: the next restart would lock you out). Add one, e.g.\n"
                    "    ssh-keygen -t ed25519 -f ~/.ssh/harmony_owner_ed25519, append the .pub line to\n"
                    "    /home/root/.ssh/authorized_keys on the Hub (docs/FIRST_INSTALL_HUB.md, \"Root's\n"
                    "    Ed25519 key\"), then deploy again with --key ~/.ssh/harmony_owner_ed25519.")
        cmd = self.get_ssh_cmd("true")
        # A new connection: over a shared one (ControlMaster in ~/.ssh/config) opened by an earlier
        # call with an RSA key, the test would pass without any Ed25519 login (#267)
        cmd[1:1] = ["-o", "PubkeyAcceptedKeyTypes=ssh-ed25519", "-o", "ControlMaster=no", "-o", "ControlPath=none"]
        try:
            probe = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
        except (OSError, subprocess.SubprocessError) as e:
            return f"the Ed25519 login test did not run ({e})."
        if probe.returncode != 0:
            return ("this PC cannot log in to the Hub with an Ed25519 key (the Hub holds another PC's),\n"
                    "    and the new SSH server takes Ed25519 keys only. Pass --key with this PC's Ed25519\n"
                    "    key, or add its .pub line to /home/root/.ssh/authorized_keys, then deploy again.")
        return None

    def ensure_ed25519_host_key(self) -> None:
        """The server loads only an Ed25519 host key. Create a missing one now (not at the first
        login with -R) and record it next to the key this connection was checked against, so a
        client that knows only the Hub's RSA key sees no changed key."""
        res = self.run_ssh(
            "k=/etc/dropbear/dropbear_ed25519_host_key; "
            # an empty file: dropbearkey answers "File exists" and the server exits on it
            "[ -f \"$k\" ] && [ ! -s \"$k\" ] && rm -f \"$k\"; "
            "[ -s \"$k\" ] || /data/harmony/bin/dropbearmulti dropbearkey -t ed25519 -f \"$k\" >/dev/null 2>&1; "
            "/data/harmony/bin/dropbearmulti dropbearkey -y -f \"$k\" 2>/dev/null | grep '^ssh-ed25519 '"
        )
        line = res.stdout.strip().splitlines()[0] if res.stdout.strip() else ""
        if not line:
            print("[!] Could not read the Hub's Ed25519 host key: the server creates it at the first login.")
            return
        try:
            if ssh_hostkeys.record_host_key(self.hub_host, line):
                print(f"[*] Recorded the Hub's Ed25519 host key in {ssh_hostkeys.known_hosts_file(self.hub_host)}.")
        except OSError as e:
            print(f"[!] Could not record the Hub's Ed25519 host key: {e}")

    def stock_activity_names(self) -> list[str] | None:
        """The activities of the Logitech setup on the Hub (not PowerOff), in the stock order, to
        show what is brought in or left out. Returns None when the list cannot be read."""
        res = self.run_ssh("cat /data/resources/ActivityList.json 2>/dev/null")
        if res.returncode != 0 or not (res.stdout or "").strip():
            return None
        try:
            stock = json.loads(res.stdout)
        except ValueError:
            return None
        if not isinstance(stock, (dict, list)):
            return None
        arr = stock.get("Activities") if isinstance(stock, dict) else stock
        if not isinstance(arr, list):
            return None
        found = []
        for entry in arr:
            a = entry.get("Activity") if isinstance(entry, dict) and "Activity" in entry else entry
            if not isinstance(a, dict) or str(a.get("Id-") or a.get("Id") or "").strip() in ("", "0", "-1"):
                continue
            order = a.get("ActivityOrder") or a.get("Order") or 0
            try:
                order = int(order)
            except (TypeError, ValueError):
                order = 0
            found.append((order, len(found), str(a.get("Name") or "Activity")))
        return [name for _, _, name in sorted(found)]

    def _devices_json_is_empty(self) -> bool:
        """True when /data/harmony/config/devices.json parses as an explicit empty device list."""
        res = self.run_ssh("cat /data/harmony/config/devices.json 2>/dev/null")
        if res.returncode != 0 or not (res.stdout or "").strip():
            return False
        try:
            data = json.loads(res.stdout)
        except ValueError:
            return False
        if isinstance(data, list):
            return len(data) == 0
        if isinstance(data, dict) and isinstance(data.get("devices"), list):
            return len(data["devices"]) == 0
        return False

    def _has_own_activities(self) -> bool:
        """True when /data/harmony/config/activities.json exists and has at least one activity
        (or cannot be parsed as an empty list)."""
        has_act = self.run_ssh("[ -f /data/harmony/config/activities.json ] && echo 1 || echo 0").stdout.strip() == "1"
        if not has_act:
            return False
        res = self.run_ssh("cat /data/harmony/config/activities.json 2>/dev/null")
        if res.returncode != 0 or not (res.stdout or "").strip():
            return True
        try:
            data = json.loads(res.stdout)
        except ValueError:
            return True
        if isinstance(data, list):
            return len(data) > 0
        if isinstance(data, dict) and isinstance(data.get("activities"), list):
            return len(data["activities"]) > 0
        return True

    def _stock_import_unfinished(self) -> bool:
        return self.run_ssh(f"[ -f {STOCK_PARTIAL_MARK} ] && echo 1 || echo 0").stdout.strip() == "1"

    def _stock_retry_hint(self) -> str:
        if self.import_stock_setup:
            return "Run again with --import-stock-setup to retry."
        return "The next deploy imports it again."

    def _stock_import_failure(self) -> str:
        if self.import_stock_setup:
            return "stock configuration (not imported: run again with --import-stock-setup to retry)"
        return self.STOCK_IMPORT_FAILED

    def stock_setup_step(self) -> None:
        """Bring the Logitech setup already on the Hub (its devices and activities) into Harmony-NG,
        or, with --start-fresh, leave it out: a second-hand Hub carries its previous owner's setup
        (on 2026-12-10 one brought another home's Watch TV and Apple TV into the smart-home app).
        Only a Hub without a Harmony-NG setup yet: one that has one keeps it either way. Leaving it
        out writes STOCK_LEFT_OUT_MARK, so a later deploy does not bring it in after all;
        --import-stock-setup does. The stock files stay where they are (a restore to stock uses
        them)."""
        has_dev = self.run_ssh("[ -f /data/harmony/config/devices.json ] && echo 1 || echo 0").stdout.strip() == "1"
        if has_dev:
            if self.import_stock_setup and self._devices_json_is_empty():
                has_dev = False
        # devices.json goes up last, so a failed import can leave the stock activities behind:
        # those must not stop the retry.
        own_activities = (not has_dev and self.import_stock_setup and not self._stock_import_unfinished()
                          and self._has_own_activities())
        if has_dev or own_activities:
            if self.start_fresh:
                print("[*] This Hub already has a Harmony-NG setup: --start-fresh changes nothing "
                      "(remove devices and activities in the web UI)")
            elif self.import_stock_setup:
                print("[*] This Hub already has a Harmony-NG setup: --import-stock-setup changes nothing "
                      "(only runs while the Hub has no devices or activities of its own yet).")
            elif self.dry_run:
                print("    [dry-run] /data/harmony/config/devices.json exists: stock config would not be imported")
            return
        has_stock = self.run_ssh("[ -f /data/resources/DeviceList.json ] && echo 1 || echo 0").stdout.strip() == "1"
        if not has_stock:
            if self.import_stock_setup:
                print("[*] No stock Logitech setup found on this Hub: --import-stock-setup has nothing to import.")
            return
        names = self.stock_activity_names()
        if names is None:
            shown = "could not be read"
        elif names:
            shown = ", ".join(names)
        else:
            shown = "none"
        if self.start_fresh:
            if self.dry_skip(f"mark the stock setup as left out ({STOCK_LEFT_OUT_MARK})"):
                print(f"[*] Starting fresh: the setup already on this Hub is left out (activities: {shown}).")
                print("    To bring it in later, deploy again with --import-stock-setup.")
                return
            mark_res = self.run_ssh(f"mkdir -p /data/harmony/config && : > {STOCK_LEFT_OUT_MARK}")
            if mark_res.returncode != 0:
                err = (mark_res.stderr or "").strip() or f"ssh exit {mark_res.returncode}"
                print(f"[-] Could not mark the stock setup as left out ({STOCK_LEFT_OUT_MARK}): {err}",
                      file=sys.stderr)
                self.deploy_failures.append(f"could not write {STOCK_LEFT_OUT_MARK}")
                return
            print(f"[*] Starting fresh: the setup already on this Hub is left out (activities: {shown}).")
            print("    To bring it in later, deploy again with --import-stock-setup.")
            if self._has_own_activities():
                print("[!] Activities are already on this Hub, perhaps from an import that did not finish: "
                      "remove them in the web UI if they are not yours.")
            return
        left_out = self.run_ssh(f"[ -f {STOCK_LEFT_OUT_MARK} ] && echo 1 || echo 0").stdout.strip() == "1"
        if left_out and not self.import_stock_setup:
            print("[*] The setup already on this Hub is left out: an earlier deploy started it fresh "
                  "(--import-stock-setup brings it in).")
            return
        print(f"[*] Bringing in the setup already on this Hub (activities: {shown}).")
        print("    Not yours (a second-hand Hub)? Deploy with --start-fresh instead.")
        mig_script = None
        for cand in ((self.script_dir if self.bundle_layout else self.repo_root) / "tools" / "migrate_hub_configs.py",):
            if cand.is_file():
                mig_script = cand
                break

        if not mig_script:
            print("[-] Stock configuration found but migrate_hub_configs.py missing: configs NOT migrated.",
                  file=sys.stderr)
            self.deploy_failures.append(self._stock_import_failure())
        elif self.dry_run:
            print("    [dry-run] would migrate stock configuration and upload")
        else:
            print("[*] Migrating stock Logitech configurations to canonical v2.0 format...")
            with tempfile.TemporaryDirectory() as tmp_dir:
                tmp_p = pathlib.Path(tmp_dir)
                # Pull /data/resources
                scp_pull = ["scp", *ssh_hostkeys.scp_legacy_options(), "-q", "-r", "-o", "BatchMode=yes", *ssh_hostkeys.ssh_options(self.hub_host)]
                if self.ssh_key and os.path.isfile(self.ssh_key):
                    scp_pull.extend(["-i", self.ssh_key])
                scp_pull.extend([f"{self.hub_user}@{self.hub_host}:/data/resources", str(tmp_p / "resources")])
                pull_res = subprocess.run(scp_pull, capture_output=True, text=True)

                out_dir = tmp_p / "out"
                if pull_res.returncode != 0:
                    print("[-] Stock configuration not imported: copying /data/resources from the Hub failed "
                          f"({pull_res.stderr.strip() or f'scp exit {pull_res.returncode}'}). "
                          f"{self._stock_retry_hint()}", file=sys.stderr)
                    self.deploy_failures.append(self._stock_import_failure())
                else:
                    mig_res = subprocess.run([sys.executable, str(mig_script), "--src", str(tmp_p / "resources"), "--dest", str(out_dir)], capture_output=True, text=True)
                    if (out_dir / "config" / "devices.json").is_file():
                        self.keep_migration_report(out_dir, mig_res.stdout or "")
                        if self.push_migrated_config(out_dir):
                            print("[+] Stock configurations converted and uploaded successfully.")
                            self.run_ssh(f"rm -f {STOCK_LEFT_OUT_MARK}")
                    else:
                        print(f"[-] Stock configuration conversion failed: {mig_res.stderr.strip() or 'devices.json missing'}. "
                              f"{self._stock_retry_hint()}", file=sys.stderr)
                        self.deploy_failures.append(self._stock_import_failure())

    def keep_migration_report(self, out_dir: pathlib.Path, mig_stdout: str) -> None:
        """Show the migration's warnings and keep its report/ folder (the stock commands it left out,
        for a recovery by hand) in the local backups folder, next to the stock backup: out_dir is a
        temporary folder that goes when the import ends, and report/ is not uploaded to the Hub."""
        warnings = [ln[4:] for ln in mig_stdout.splitlines() if ln.startswith("[!] ")]
        if warnings:
            print(f"[!] The migration of the stock configuration gave {len(warnings)} warnings:")
            for w in warnings:
                print(f"    - {w}")
        report = out_dir / "report"
        if not report.is_dir():
            return
        import backup_hub  # tools/, found with ssh_hostkeys: where the pre-deploy backup went
        import backup_location
        dropped_file = report / "migration_dropped.json"
        try:
            dropped = len(json.loads(dropped_file.read_text(encoding="utf-8")).get("commands", []))
        except (OSError, ValueError, AttributeError):
            dropped = None
        tag = backup_hub.hub_mac(self.run_ssh) or re.sub(r"[^A-Za-z0-9.-]", "_", self.hub_host) or "hub"
        kept = backup_hub.default_backup_dir() / f"migration_report_{tag}_{time.strftime('%Y%m%d_%H%M%S')}"
        try:
            backup_location.mkdir(kept.parent)
            shutil.copytree(report, kept)
        except OSError as e:
            print(f"[!] The migration report could not be kept in {kept}: {e}", file=sys.stderr)
            if dropped:
                print(f"[!] Stock commands left out: {dropped} (the list is lost with the temporary folder)")
            return
        if dropped is not None:
            print(f"[!] Stock commands left out: {dropped}, listed in {kept / dropped_file.name}")
        else:
            print(f"[*] Migration report kept in {kept}")

    def dry_skip(self, msg: str) -> bool:
        if self.dry_run:
            print(f"    [dry-run] would {msg}")
            return True
        return False

    def rescue_busybox(self) -> pathlib.Path | None:
        """The static BusyBox for /cache/kernel6: bin/ of a checkout (payload/bin, the LINK=static
        build), tools/bin of a release bundle (where release.yml puts it, next to the stock-Hub
        tools)."""
        base = self.script_dir if self.bundle_layout else self.repo_root
        return next((p for p in (self.bin_dir / "busybox", base / "tools" / "bin" / "busybox") if p.is_file()), None)

    def purge_obsolete_assets(self) -> None:
        """Remove the Hub's web UI assets, the legacy UI's and the new app's, that the build being
        deployed no longer has."""
        for assets in ("assets", f"{APP_WWW}/assets"):
            remote_assets_res = self.run_ssh(
                f"for f in /cache/www/{assets}/*; do [ -f \"$f\" ] && echo \"${{f##*/}}\"; done; true")
            for r_file in remote_assets_res.stdout.splitlines():
                r_file = r_file.strip()
                if r_file and not (self.www_dir / assets / r_file).is_file():
                    if self.dry_run:
                        print(f"    -> Would purge obsolete asset: {assets}/{r_file}")
                    else:
                        print(f"    [-] Purging obsolete asset: {assets}/{r_file}")
                        self.run_ssh(f"rm -f '/cache/www/{assets}/{r_file}' 2>/dev/null || true")

    def build_web(self) -> bool:
        """In the source repository, build the web UI into payload/www before anything on the Hub
        changes: a failed build stops the deploy with the Hub as it was, its services running. The
        new app (www/app) only warns when it fails: a web UI deployed without the app removes the
        Hub's (deploy_webui_files), and the Hub then serves the legacy web UI at / again. False when the web UI
        build failed."""
        if self.www_dir != self.repo_root / "payload" / "www" or not (self.repo_root / "frontend").is_dir():
            return True
        if self.dry_run:
            print(f"    [dry-run] would build web UI ({self.ui_choice}) first; comparison below uses files currently in payload/www")
            return True
        ui_src_dir = self.repo_root / ("android-app" if self.ui_choice == "legacy" else "frontend")
        # One copy of the build steps for build_webui.py and this tool (same folder)
        sys.path.insert(0, str(self.script_dir))
        import build_webui
        if not build_webui.build_ui(ui_src_dir, self.www_dir, self.repo_root):
            print("[-] WebUI build failed. Nothing was changed on the Hub.", file=sys.stderr)
            return False
        if not build_webui.build_app(self.www_dir, self.repo_root):
            print("[!] The new app (app/ui) was not built (see above): the web UI is deployed without it, "
                  "and the Hub's /app/ is removed.", file=sys.stderr)
        return True

    def switch_to_kernel6(self, install_tool: pathlib.Path) -> bool:
        """Switch a stock-kernel Hub to the Linux 6.18 system (install_kernel6.py --no-deploy: this
        deploy goes on after it). False when the tool failed or the Hub still runs the stock kernel."""
        cmd = [sys.executable, str(install_tool), self.hub_host, "--no-deploy"]
        if self.ssh_key:
            cmd.extend(["--key", self.ssh_key])
        print(f"[*] Running {install_tool.name}...")
        if subprocess.call(cmd) != 0:
            print("[-] install_kernel6.py failed.", file=sys.stderr)
            return False
        if "harmony" not in self.run_ssh("uname -r").stdout.strip():
            print(f"[-] {self.hub_host} still runs stock kernel after install.", file=sys.stderr)
            return False
        return True

    def deploy_webui_files(self) -> bool:
        """Upload the web UI, the legacy UI and the new app: the assets, then the pages
        (index.html*), then the purge of the old assets. With --webui-only the services keep
        running, and a page loaded during the upload still finds the bundle its index.html names.
        The changed files go in one transfer (send_webui_archive), or file by file
        (deploy_webui_per_file) when the Hub cannot take them that way. False when the web UI was
        not deployed whole."""
        if not (self.www_dir / APP_WWW).is_dir():
            # the app comes whole with the web UI (update.sh's step E too): a web UI without it, an
            # older build or a failed app build, leaves no app older or newer than it at /app/
            if self.dry_run:
                print(f"    -> Would remove the new app (/cache/www/{APP_WWW}): this web UI has none")
            else:
                print(f"    [-] Removing the new app (/cache/www/{APP_WWW}): this web UI has none")
                self.run_ssh(f"rm -rf /cache/www/{APP_WWW} 2>/dev/null || true")
        files = sorted(
            (pathlib.Path(root) / f for root, _, names in os.walk(self.www_dir) for f in names),
            key=lambda w: w.relative_to(self.www_dir).as_posix())
        sent = self.send_webui_archive(files)
        return self.deploy_webui_per_file(files) if sent is None else sent

    def webui_changes(self, files: list[pathlib.Path]) -> list[tuple[pathlib.Path, str, str]]:
        """(file, name relative to the web root, MD5) of the web UI files whose MD5 differs from
        the Hub's copy (self.remote_hashes), or that the Hub has not"""
        changes = []
        for f in files:
            rel, md5 = f.relative_to(self.www_dir).as_posix(), get_file_md5(f)
            if self.remote_hashes.get(f"{WWW_ROOT}/{rel}") != md5:
                changes.append((f, rel, md5))
        return changes

    # The Hub answered and nothing was moved: the files can still go one by one
    WEBUI_UNPACK_FAILURES = ("stage-failed", "unpack-failed", "staged-mismatch")

    def send_webui_archive(self, files: list[pathlib.Path]) -> bool | None:
        """Send the changed web UI files in one tar, over one SSH connection, to webui_install_cmd:
        unpacked into WWW_STAGE, checked, then moved into the web root, the pages last, and the
        obsolete assets removed. A connection per file is what made the web UI the slowest step
        (three per changed file). True when done (or nothing changed), False when it failed, None
        when the Hub cannot take it this way and nothing was changed: too little room on /cache to
        stage the files, or no tar, or a file that did not unpack whole."""
        changes = self.webui_changes(files)
        obsolete = obsolete_webui_assets(self.remote_hashes, {f.relative_to(self.www_dir).as_posix() for f in files})
        if not changes and not obsolete:
            print("    -> Web UI unchanged (MD5 match): nothing sent")
            return True
        size_kb = sum((f.stat().st_size + 1023) // 1024 for f, _, _ in changes)
        summary = f"{len(changes)} changed files ({size_kb} KB) in one transfer, {len(obsolete)} obsolete assets to remove"
        if self.dry_run:
            for _, rel, _ in changes:
                print(f"    -> Would upload {rel}")
            for path in obsolete:
                print(f"    -> Would purge obsolete asset: {path[len(WWW_ROOT) + 1:]}")
            print(f"    [dry-run] would send {summary}")
            return True
        # a stage left by a cut connection goes first: its room counts
        reply = self.run_ssh(f"rm -rf '{WWW_STAGE}'; a=$( {df_cmd(WWW_ROOT)} ); echo \"${{a:-unknown unknown}} 0\"")
        if reply.returncode == self.SSH_FAILED:
            print("    [-] Web UI: the Hub did not answer, nothing was sent: the Hub keeps its old web UI. "
                  "Deploy again.", file=sys.stderr)
            self.deploy_failures.append(f"{WWW_ROOT}/ (no answer)")
            return False
        avail_kb, _ = parse_space_reply(reply.stdout)
        need_kb = size_kb + FLASH_HEADROOM_KB
        if avail_kb is not None and avail_kb < need_kb:
            print(f"       /cache has {avail_kb} KB free and staging the web UI needs {need_kb} KB: "
                  "sending it file by file instead.")
            return None
        print(f"    -> Sending {summary}...")
        status = self.stream_webui_archive(changes, webui_moves_script([rel for _, rel, _ in changes], obsolete))
        if status == "ok":
            return True
        if status in self.WEBUI_UNPACK_FAILURES:
            print(f"       The Hub could not unpack the web UI ({status}): sending it file by file instead.")
            return None
        if status == "move-failed":
            print("    [-] Web UI: a file could not be moved into place, so the pages after it and the old assets "
                  "were left alone: the Hub keeps a web UI whose bundle is there. Deploy again.", file=sys.stderr)
        else:
            status = "transfer cut"
            print("    [-] Web UI: the connection was lost while it was sent. The Hub keeps its old web UI, or the "
                  "files moved before the cut, the pages last. Deploy again.", file=sys.stderr)
        self.deploy_failures.append(f"{WWW_ROOT}/ ({status})")
        return False

    def stream_webui_archive(self, changes: list[tuple[pathlib.Path, str, str]], moves: str) -> str:
        """Run webui_install_cmd on the Hub with a tar of the changes (webui_changes) and of moves
        written straight into its stdin: nothing held in memory here, and the Hub unpacks it as it
        comes. Returns the Hub's status word, the last line it printed (a shell start file may
        print before it), "" when there is none (the connection was lost)."""
        # the time of the upload, as an scp copy has: the Hub's web server sees a new page by it
        mtime = int(time.time())

        def member(name: str, size: int) -> tarfile.TarInfo:
            info = tarfile.TarInfo(name)
            info.size, info.mtime = size, mtime   # TarInfo's mode: 0644, as the files had (chmod 644)
            return info

        manifest = "".join(f"{md5}  www/{rel}\n" for _, rel, md5 in changes).encode()
        proc = subprocess.Popen(self.get_ssh_cmd(webui_install_cmd()), stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        try:
            with tarfile.open(fileobj=proc.stdin, mode="w|", format=tarfile.GNU_FORMAT) as tar:
                for name, data in (("md5", manifest), ("moves", moves.encode())):
                    tar.addfile(member(name, len(data)), io.BytesIO(data))
                for path, rel, _ in changes:
                    with path.open("rb") as f:
                        tar.addfile(member(f"www/{rel}", path.stat().st_size), f)
        except OSError:
            pass   # the Hub stopped reading (or the connection was lost): its answer says which
        out = proc.communicate()[0]
        lines = out.decode(errors="replace").strip().splitlines()
        return lines[-1].strip() if lines else ""

    def deploy_webui_per_file(self, files: list[pathlib.Path]) -> bool:
        """Upload the web UI file by file: the assets, then the pages, then the purge of the old
        assets. A page goes up only once every asset is there, and the old assets go only once the
        page is there: a failed upload leaves the Hub with its whole old web UI. An asset refused
        for room on /cache purges the old assets first and is tried once more (the room the old
        bundle held, as before this order); after that the old page has no bundle until a deploy
        gets through, and the output says so."""
        is_page = lambda w: is_webui_page(w.relative_to(self.www_dir).as_posix())
        remote = lambda w: f"{WWW_ROOT}/{w.relative_to(self.www_dir).as_posix()}"
        purged = False
        for wfile in [w for w in files if not is_page(w)]:
            dst = remote(wfile)
            failures = len(self.deploy_failures)
            if self.deploy_file_if_changed(wfile, dst, "644"):
                continue
            if purged or self.deploy_failures[failures:] != [f"{dst} (no space)"]:
                continue
            print("       Purging the old web UI assets to make room, then trying again.")
            self.purge_obsolete_assets()
            purged = True
            del self.deploy_failures[failures:]
            self.deploy_file_if_changed(wfile, dst, "644")

        www_failed = any(f.startswith("/cache/www/") for f in self.deploy_failures)
        if www_failed:
            if purged:
                print("    [-] Web UI: the old assets were purged for room and the new ones are not all there: "
                      "the web UI does not load until a deploy gets through. Free space on /cache and deploy again.",
                      file=sys.stderr)
            else:
                print("    [-] Web UI: an asset was not deployed, so the page and the old assets were left alone: "
                      "the Hub keeps its whole old web UI.", file=sys.stderr)
            return False

        for wfile in [w for w in files if is_page(w)]:
            self.deploy_file_if_changed(wfile, remote(wfile), "644")
        if any(f.startswith("/cache/www/") for f in self.deploy_failures):
            print("    [-] Web UI: the page was not deployed"
                  + (" after the old assets were purged for room: the web UI does not load until a deploy "
                     "gets through. Free space on /cache and deploy again." if purged else
                     ", so the old assets were left alone: the Hub keeps its old web UI."), file=sys.stderr)
            return False
        if not purged:
            self.purge_obsolete_assets()
        return True

    STOCK_IMPORT_FAILED = "stock configuration (not imported: the next deploy imports it again)"

    def push_migrated_config(self, out_dir: pathlib.Path) -> bool:
        """Upload the stock configuration that migrate_hub_configs.py wrote to out_dir: config/*.json
        to /data/harmony/config/ and the remote maps (*.json) to /data/harmony/. Each copy is given
        its full name on the Hub: scp into a folder names the copy after the local path, and the
        Windows scp sends the whole path (C:\\...\\out\\config\\devices.json), so the Hub found no
        devices.json. Each file goes through deploy_file_if_changed(): staged as <dst>.new, MD5
        checked, then renamed, so a cut copy leaves no empty devices.json that would skip the next
        import. config/devices.json goes last and the first failed copy ends the upload: a Hub
        without it imports again on the next deploy. False when a copy failed."""
        has_settings = self.run_ssh("[ -f /data/harmony/config/settings.json ] && echo 1 || echo 0").stdout.strip() == "1"
        if has_settings:
            print("[*] Keeping existing /data/harmony/config/settings.json on the Hub.")
        uploads = [
            (f, f"/data/harmony/config/{f.name}")
            for f in sorted((out_dir / "config").glob("*.json"))
            if not (has_settings and f.name == "settings.json")
        ]
        uploads += [(f, f"/data/harmony/{f.name}") for f in sorted(out_dir.glob("*.json"))]
        uploads.sort(key=lambda u: u[1] == "/data/harmony/config/devices.json")
        if self.run_ssh(f"mkdir -p /data/harmony/config && : > {STOCK_PARTIAL_MARK}").returncode != 0:
            print(f"[-] Stock configuration not imported: {STOCK_PARTIAL_MARK} could not be written. "
                  f"{self._stock_retry_hint()}", file=sys.stderr)
            self.deploy_failures.append(self._stock_import_failure())
            return False
        for src, dst in uploads:
            if not self.deploy_file_if_changed(src, dst, "644"):
                print(f"[-] Stock configuration not imported: {dst} was not uploaded. {self._stock_retry_hint()}",
                      file=sys.stderr)
                self.deploy_failures.append(self._stock_import_failure())
                return False
        self.run_ssh(f"rm -f {STOCK_PARTIAL_MARK}")
        return True

    def local_libc_versions(self) -> tuple[str, str]:
        """The C library version of the local Hub binaries and of the shared-library remote_ui, as
        build/compile_all.sh wrote them; "" when there is none."""
        versions = []
        for path in (self.repo_root / "build" / "output" / "libc",
                     self.repo_root / "remote" / "bin" / "shared" / "libc"):
            versions.append(path.read_text(encoding="utf-8").strip() if path.is_file() else "")
        return versions[0], versions[1]

    def stage_remote_ota_images(self) -> None:
        """Local remote OTA images into the Hub's /tmp (RAM only, no flash wear) with
        --stage-remote-ota: the static one and, when built (build/compile_all.sh
        remote/bin/shared), the shared-library one that hub_rf sends to remotes whose root file
        system has its C library (rf_ota.h). A staged image wins over a download, so a shared one
        not built here is removed: an older staged one would go to those remotes instead. The same
        for one that links another C library version than the Hub binaries (publish_ota.py stops a
        release for that): hub_rf would send it to remotes that report the Hub's version. Both
        together take about 1.5 MB of the Hub's RAM (with themes) until hub_rf ages them out
        (2 hours). Without --stage-remote-ota, staged images are removed."""
        if not self.stage_remote_ota:
            if not self.dry_run:
                self.run_ssh("rm -f /tmp/remote_ui.ota.gz /tmp/remote_ui-shared.ota.gz /tmp/remote_manifest.json 2>/dev/null || true")
            return
        for image in ("remote_ui.ota.gz", "remote_ui-shared.ota.gz"):
            candidates = [
                self.repo_root / "remote" / "bin" / image,
                self.bin_dir / image,
                self.repo_root / "remote" / image,
            ]
            staged = False
            if image == "remote_ui-shared.ota.gz" and not self.bundle_layout and any(c.is_file() for c in candidates):
                hub_libc, image_libc = self.local_libc_versions()
                if not hub_libc or hub_libc != image_libc:
                    print(f"[-] Warning: {image} not staged: it links uClibc-ng {image_libc or 'unknown'}, the Hub "
                          f"binaries were built with {hub_libc or 'unknown'} (build/compile_all.sh, the same "
                          "toolchain version for both). Remotes get the static image.", file=sys.stderr)
                    candidates = []
            for cand in candidates:
                if cand.is_file():
                    print(f"[*] Staging local {cand} to Hub /tmp/{image} (RAM tmpfs)...")
                    if not self.dry_run:
                        self.deploy_file_if_changed(cand, f"/tmp/{image}", "644")
                        self.run_ssh("rm -f /tmp/remote_manifest.json 2>/dev/null || true")
                    staged = True
                    break
            if not staged and image == "remote_ui.ota.gz":
                print("[-] Warning: --stage-remote-ota requested but no remote_ui.ota.gz found locally", file=sys.stderr)
            elif not staged and not self.dry_run:
                self.run_ssh(f"rm -f /tmp/{image} 2>/dev/null || true")

    def upload(self, src: pathlib.Path, stage: str, dst: str) -> bool:
        """scp src to stage, the new copy of dst; a failed one is removed and recorded"""
        scp_cmd = ["scp", *ssh_hostkeys.scp_legacy_options(), "-q", "-o", "BatchMode=yes", *ssh_hostkeys.ssh_options(self.hub_host)]
        if self.ssh_key and os.path.isfile(self.ssh_key):
            scp_cmd.extend(["-i", self.ssh_key])
        scp_cmd.extend([str(src), f"{self.hub_user}@{self.hub_host}:{stage}"])

        upload_res = subprocess.run(scp_cmd, capture_output=True, text=True, errors="replace")
        if upload_res.returncode != 0:
            self.run_ssh(f"rm -f '{stage}' 2>/dev/null")
            detail = upload_res.stderr.strip()
            # Remote diagnostics are untrusted: escape control characters and bound the log line.
            reason = ascii(detail[:500]) if detail else f"scp exit {upload_res.returncode}"
            print(f"    [-] {src.name}: upload failed ({reason}); "
                  "Hub keeps old copy.", file=sys.stderr)
            self.deploy_failures.append(f"{dst} (upload failed)")
            return False
        return True

    @staticmethod
    def staged_check(stage: str, md5: str, perm: str, selftest: str) -> str:
        """Shell that checks the uploaded copy stage ($s) by its MD5 and its self-test; a bad one is
        removed and ends the script with its status word (install_failed)"""
        return (
            f"s='{stage}'; m=$(md5sum \"$s\" 2>/dev/null | cut -d' ' -f1); "
            f'if [ "$m" != "{md5}" ]; then rm -f "$s"; echo staged-mismatch; exit; fi; '
            f"chmod {perm} \"$s\" 2>/dev/null; "
            f"{selftest}"
        )

    def install_failed(self, fname: str, dst: str, status: str, stage: str) -> None:
        """Print and record why the uploaded copy stage did not take dst's place"""
        if status == "staged-mismatch":
            print(f"    [-] {fname}: uploaded copy MD5 mismatch; Hub keeps old copy.", file=sys.stderr)
        elif status == "selftest-failed":
            print(f"    [-] {fname}: the uploaded copy failed its self-test on the Hub; Hub keeps old copy.", file=sys.stderr)
        elif status == "copy-failed":
            print(f"    [-] {fname}: writing {dst} failed and old copy gone. Temp copy in {stage}.", file=sys.stderr)
        else:
            print(f"    [-] {fname}: replacing {dst} failed ({status or 'no reply'}).", file=sys.stderr)

        self.deploy_failures.append(f"{dst} ({status or 'no reply'})")

    def deploy_file_if_changed(self, src: pathlib.Path, dst: str, perm: str = "755", selftest: str = "") -> bool:
        """Upload src to dst when the MD5 differs. selftest: shell run on the uploaded copy ($s) before
        it replaces dst; it ends the install with "selftest-failed"."""
        if not src.is_file():
            return False

        fname = src.name
        local_md5 = get_file_md5(src)
        remote_md5 = self.remote_hashes.get(dst)

        if remote_md5 and remote_md5 == local_md5:
            print(f"    -> {fname} (MD5 match: {local_md5} - skipped)")
            return True

        if self.dry_run:
            print(f"    -> Would upload {fname} to {dst} (local: {local_md5} != remote: {remote_md5 or 'missing'})")
            return True

        print(f"    -> Uploading {fname} (local: {local_md5} != remote: {remote_md5 or 'missing'})...")
        ddir = str(pathlib.PurePosixPath(dst).parent)

        # Check flash free space on Hub
        size_kb = (src.stat().st_size + 1023) // 1024
        space_check = (
            f"mkdir -p '{ddir}' 2>/dev/null; rm -f '{dst}.new' 2>/dev/null; "
            f"a=$( {df_cmd(ddir)} ); o=0; "
            f"[ -f '{dst}' ] && o=$(ls -l '{dst}' 2>/dev/null | awk '{{print int(($5+1023)/1024)}}'); "
            f'echo "${{a:-unknown unknown}} ${{o:-0}}"'
        )
        res = self.run_ssh(space_check)
        avail_kb, old_kb = parse_space_reply(res.stdout)

        need_kb = size_kb + FLASH_HEADROOM_KB
        if avail_kb is None or avail_kb >= need_kb:
            stage = f"{dst}.new"
        elif (avail_kb + old_kb) >= need_kb:
            stage = f"/tmp/deploy.{fname}"
            print(f"       Not enough space for both copies ({avail_kb} KB free, {size_kb} KB needed); replacing in place.")
        else:
            print(
                f"    [-] {fname}: {ddir} has {avail_kb} KB free and old copy frees {old_kb} KB, but {need_kb} KB needed. "
                "Free space on Hub and deploy again.",
                file=sys.stderr,
            )
            self.deploy_failures.append(f"{dst} (no space)")
            return False

        if not self.upload(src, stage, dst):
            return False

        # Remote verify and atomic install
        install_script = (
            f"d='{dst}'; {self.staged_check(stage, local_md5, perm, selftest)}"
            f'if [ "$s" = "$d.new" ]; then mv -f "$s" "$d" && echo ok || echo move-failed; exit; fi; '
            f'rm -f "$d"; cp "$s" "$d" 2>/dev/null; m=$(md5sum "$d" 2>/dev/null | cut -d\' \' -f1); '
            f'if [ "$m" = "{local_md5}" ]; then chmod {perm} "$d" 2>/dev/null; rm -f "$s"; echo ok; else rm -f "$d"; echo copy-failed; fi'
        )
        res = self.run_ssh(install_script)
        status = res.stdout.strip()
        if status == "ok":
            return True
        self.install_failed(fname, dst, status, stage)
        return False

    def program_files(self, dropbear: pathlib.Path | None) -> list[ProgramFile]:
        """The programs, scripts, VERSION, config files and libraries of this deploy. The rescue
        BusyBox, the web UI and the icon archive are not among them: each goes up on its own, after."""
        files = [ProgramFile(dropbear, "/data/harmony/bin/dropbearmulti", selftest=DROPBEAR_SELFTEST)] if dropbear else []
        for b in ("hub_util", "hub_daemon", "hub_fetch", "hub_rf", "hub_btstack"):
            src = self.dev_btstack_bin if b == "hub_btstack" and self.dev_btstack else self.bin_dir / b
            files.append(ProgramFile(src, f"/data/harmony/bin/{b}"))
        if self.scripts_dir.is_dir():
            # scripts/platform of a release is for older updaters (update.sh's install_bundle)
            files += [ProgramFile(f, f"/data/harmony/{f.name}") for f in sorted(self.scripts_dir.iterdir())
                      if f.name != "platform"]
            files.append(ProgramFile(self.scripts_dir / "rcS.local", "/etc/init.d/rcS.local"))
        files.append(ProgramFile(self.version_file, "/data/harmony/VERSION", "644"))
        # init.sh starts no program on a root file system of another platform (/rom/etc/harmony/platform)
        files.append(ProgramFile(self.platform_file(), "/data/harmony/platform", "644"))
        if self.config_dir.is_dir():
            files += [ProgramFile(f, f"/data/harmony/config/{f.name}", "644") for f in sorted(self.config_dir.iterdir())]
        # Shared libraries for plugins (libbearssl.so.0): payload/lib in a checkout; a release bundle
        # has them in bin/ (release.yml)
        libs = self.bin_dir.glob("lib*.so*") if self.bundle_layout else (self.repo_root / "payload" / "lib").glob("*")
        files += [ProgramFile(f, f"/data/harmony/lib/{f.name}") for f in sorted(libs)]
        return [f for f in files if f.src.is_file()]

    def install_programs(self, files: list[ProgramFile]) -> bool:
        """Put the changed files in place together, as update.sh does (issue #917): each one is
        uploaded as <file>.new beside the installed one and checked, and only when all of them are
        there finish_install.sh renames them. The first failure ends it, with the installed programs
        untouched; deploy() then removes the new files."""
        changed: list[tuple[ProgramFile, str]] = []
        for f in files:
            md5, remote_md5 = get_file_md5(f.src), self.remote_hashes.get(f.dst)
            if md5 == remote_md5:
                print(f"    -> {f.src.name} (MD5 match: {md5} - skipped)")
                continue
            if self.dry_run:
                print(f"    -> Would upload {f.src.name} to {f.dst} (local: {md5} != remote: {remote_md5 or 'missing'})")
            changed.append((f, md5))
        if not changed:
            return True
        short = self.programs_shortage([f for f, _ in changed])
        if self.dry_run:
            if short:
                print(f"    [dry-run] the deploy would stop here: {short}")
            return True
        if short:
            print(f"[-] {short}", file=sys.stderr)
            self.deploy_failures.append("the programs (no space)")
            return False

        folders = sorted({str(pathlib.PurePosixPath(f.dst).parent) for f, _ in changed})
        self.run_ssh(f"mkdir -p {' '.join(folders)} 2>/dev/null")
        for f, md5 in changed:
            print(f"    -> Uploading {f.src.name} (local: {md5} != remote: {self.remote_hashes.get(f.dst) or 'missing'})...")
            stage = f"{f.dst}.new"
            self.pending.append(f.dst)
            if not self.upload(f.src, stage, f.dst):
                return False
            status = self.run_ssh(self.staged_check(stage, md5, f.perm, f.selftest) + "echo ok").stdout.strip()
            if status != "ok":
                self.install_failed(f.src.name, f.dst, status, stage)
                return False
        return self.switch_programs(switch_list((md5, f.dst) for f, md5 in changed))

    def programs_shortage(self, files: list[ProgramFile]) -> str:
        """Why the new copy of every file does not fit on flash beside the installed ones, with the
        margins of update.sh's install_room_check(); "" when it does, or when the Hub cannot tell."""
        # not /data/harmony, on the same partition: a first deploy has not made it yet
        df = self.run_ssh(df_cmd("/data")).stdout.strip()
        free_kb, _ = parse_space_reply(f"{df} 0")
        if free_kb is None:
            print("[!] Free space on the Hub's flash unknown: not checked.")
            return ""
        need_kb = (sum(flash_bytes(f.src) for f in files) // 1024 + 64
                   + flash_reserve_kb(self.run_ssh("cat /proc/mtd 2>/dev/null").stdout))
        if free_kb >= need_kb:
            return ""
        return (f"the new programs need about {need_kb} KB on the Hub's flash and {free_kb} KB are free. "
                f"The installed programs stay: free at least {need_kb - free_kb} KB and deploy again.")

    def switch_programs(self, listing: str) -> bool:
        """Write the list of the checked new files to flash, whole (a rename), then rename them all.
        From then on a cut is finished by finish_install.sh at the Hub's next start."""
        print("[*] Putting the new programs in place together...")
        new = f"{SWITCH_LIST}.new"
        md5 = hashlib.md5(listing.encode()).hexdigest()
        status = self.run_ssh(
            f'{FIND_FINISH}; [ -f "$f" ] || {{ echo no-finish-script; exit; }}; '
            f"printf %s {shlex.quote(listing)} > {new}; "
            f"[ \"$(md5sum {new} 2>/dev/null | cut -d' ' -f1)\" = {md5} ] || {{ echo list-failed; exit; }}; "
            f"{self.FLUSH_CMD}; mv -f {new} {SWITCH_LIST} || {{ echo list-failed; exit; }}; "
            'sh "$f" >/dev/null 2>&1; echo "finish-$?"').stdout.strip()
        if status == "finish-0":
            self.pending = []
            self.programs_now = "the files deployed so far"
            return True
        if status == "finish-2":
            # a start now could run new and old programs side by side
            self.services_stopped = False
            why = ("not every new file could be renamed. The Hub services stay stopped: restart the Hub, "
                   "which finishes it, then deploy again.")
        elif status in ("no-finish-script", "list-failed", "finish-1"):
            why = "the installed programs were not changed. Deploy again."
        else:
            # the answer was lost: the Hub may have finished the switch
            self.programs_now = "all their old or all the new programs (not known which)"
            why = "not known whether the Hub did it: it has all its old or all the new programs. Deploy again."
        print(f"[-] Putting the new programs in place failed ({status or 'no reply'}): {why}", file=sys.stderr)
        self.deploy_failures.append(f"the programs ({status or 'no reply'})")
        return False

    def drop_pending(self) -> None:
        """Remove the new files of an install that ended before its switch. Not once the list is on
        flash: some may be in place already, and finish_install.sh puts the rest there."""
        new_files = " ".join(f"{dst}.new" for dst in [*self.pending, SWITCH_LIST])
        self.run_ssh(f"[ -e {SWITCH_LIST} ] || rm -f {new_files} 2>/dev/null")

    def update_running(self) -> bool:
        """An update (update.sh apply) or the restart after it runs on the Hub, as
        tools/install_kernel6.py looks for it. The deploy would delete the files the update has staged
        and start hub_rf again while it writes the kernel."""
        n = (self.run_ssh("ps | grep -c -e '[u]pdate.sh apply' -e '[s]afe_reboot.sh'; true").stdout or "").strip()
        if not n.isdigit() or int(n) == 0:
            return False
        print("[-] An update or a restart runs on the Hub: nothing was deployed. Run the deploy again when it "
              "has ended.", file=sys.stderr)
        return True

    def finish_last_switch(self) -> bool:
        """An update or a deploy cut during its switch, and no restart since: finished before the
        clean-up below removes its new files. False when the Hub cannot finish it."""
        res = self.run_ssh(f'[ -e {SWITCH_LIST} ] || exit 0; {FIND_FINISH}; sh "$f" 2>&1; '
                           f"[ ! -e {SWITCH_LIST} ]")
        if res.returncode == self.SSH_FAILED:
            print(f"[-] No SSH connection to {self.hub_host}: nothing was deployed. Deploy again.", file=sys.stderr)
        elif res.returncode != 0:
            print("[-] The files of the last update could not all be put in place. Nothing was deployed: restart the "
                  "Hub, which finishes it, then deploy again.", file=sys.stderr)
            print(res.stdout.strip(), file=sys.stderr)   # which file, and why
        return res.returncode == 0

    def query_remote_hashes(self, pattern: str) -> None:
        res = self.run_ssh(f"md5sum {pattern} 2>/dev/null || true")
        self.remote_hashes = {}
        for line in res.stdout.splitlines():
            parts = line.strip().split()
            if len(parts) >= 2:
                self.remote_hashes[parts[1]] = parts[0].lower()

    def deploy(self) -> bool:
        """Run the deployment. Whatever ends it early after the services were stopped (a failed
        upload, Ctrl+C, an exception), the services are started again."""
        try:
            return self._deploy()
        finally:
            if self.staged_ram_bb and not self.dry_run:
                self.run_ssh("rm -f /tmp/busybox 2>/dev/null || true")
            if self.pending:
                self.drop_pending()
            if self.services_stopped:
                print("[!] Deployment ended early: starting the Hub services again...", file=sys.stderr)
                self.run_ssh(self.RESTART_CMD)
                procs = self.wait_for_services()
                if procs:
                    print(f"[!] Hub services running again (PIDs: {procs}), with "
                          f"{self.programs_now}.", file=sys.stderr)
                elif self.hub_unreachable:
                    print(f"[-] Hub services not confirmed: {self.services_not_back()}", file=sys.stderr)
                else:
                    print(f"[-] Hub services are NOT running. Start them with: ssh {self.hub_user}@{self.hub_host} /data/harmony/init.sh start", file=sys.stderr)

    SERVICES = "hub_daemon hub_rf hub_btstack"

    def service_pids(self) -> set[str]:
        """PIDs of the Hub daemons running now"""
        out = self.run_ssh(f"pidof {self.SERVICES} 2>/dev/null || true").stdout
        return set(out.split())

    # ssh's own exit status: no connection (the command itself always ends with "|| true")
    SSH_FAILED = 255

    def wait_for_services(self, old: frozenset[str] = frozenset(), timeout: float = 60) -> str:
        """PIDs of the Hub daemons once hub_daemon runs as a new process (not one of old, the PIDs
        from before the restart), or "" once timeout seconds have passed. "init.sh restart" stops
        the old ones first (up to about 10 s: plugins get 5 s to end) and the start takes a few
        more seconds: a check after 11 s found none on a healthy Hub, or found the old ones.
        The limit is time, not a count of polls: a poll of a Hub that no longer answers takes the
        SSH connect timeout. self.hub_unreachable tells afterwards whether the last polls found
        no SSH connection."""
        self.hub_unreachable = False
        end = time.monotonic() + timeout
        time.sleep(3)
        failed = 0
        while True:
            res = self.run_ssh("pidof hub_daemon 2>/dev/null || true")
            failed = failed + 1 if res.returncode == self.SSH_FAILED else 0
            if res.returncode == 0 and any(p not in old for p in res.stdout.split()):
                return " ".join(sorted(self.service_pids(), key=int))
            if time.monotonic() + 2 >= end:
                break
            time.sleep(2)
        self.hub_unreachable = failed >= 2
        return ""

    def services_not_back(self) -> str:
        """Why wait_for_services() found no new hub_daemon"""
        if self.hub_unreachable:
            return (f"the Hub no longer answers over SSH ({self.hub_host}). Check that it is powered and on the "
                    "network; if it stays unreachable, unplug it and plug it in again.")
        return "hub_daemon did not start again within 60 s of the restart. Check /tmp/harmony-init.log on the Hub."

    FLUSH_CMD = "(/cache/bin/sync || /cache/bin/busybox sync || sync) 2>/dev/null || true"

    # chmod skips links: busybox and dropbearmulti in bin/ link into the 6.18 root file system,
    # and a chmod through them copies the whole program into the overlay's upper layer (1 MB of
    # flash until init.c removes it at the next boot)
    RESTART_CMD = (
        "for f in /data/harmony/bin/* /data/harmony/*.sh; do [ -L \"$f\" ] || chmod +x \"$f\" 2>/dev/null; done; "
        "mkdir -p /data/harmony/scripts 2>/dev/null || true; "
        "ln -sf /data/harmony/init.sh /data/harmony/scripts/init.sh 2>/dev/null || true; "
        "rm -f /data/harmony/bin/hub_sync /data/harmony/bin/sync /cache/bin/sync /data/harmony/bin/mknod /data/harmony/bin/register_ehci /data/harmony/bin/eth_fix 2>/dev/null || true; "
        "/cache/bin/sync 2>/dev/null || sync 2>/dev/null || true; "
        "rm -f /tmp/harmony_stop 2>/dev/null || true; "
        "if [ -x /data/harmony/init.sh ]; then /data/harmony/init.sh restart >/dev/null 2>&1 & fi"
    )

    def finish_services(self) -> bool:
        """Step 5: reboot, hot restart, or (web UI only) just flush the flash. False when the
        services did not come back after a restart."""
        # Safe reboot OR hot service restart (none for the web UI alone: hub_daemon keeps the
        # files of /cache/www in a cache that looks at each file's size and time at most every
        # 2 s, so the new ones are served within 2 s). Not a reboot while the Hub's last update
        # left the kernel partition incomplete (update.sh, /tmp/harmony_kernel_incomplete):
        # safe_reboot.sh refuses then, and the services would stay stopped
        reboot = self.reboot_hub
        if reboot and not self.dry_run and self.kernel_incomplete():
            instead = ("the services keep running (web UI only)" if self.webui_only
                       else "the services restart instead")
            print("[!] The Hub's last update could not write the kernel: the kernel partition is incomplete and a "
                  f"restart would not come back. No reboot: {instead}. Run the update again "
                  "(web UI: Install Update), or tools/install_kernel6.py from a PC.", file=sys.stderr)
            reboot = False
        if self.dry_run:
            if self.reboot_hub:
                action = "reboot the Hub (safe_reboot.sh)"
            elif self.webui_only:
                action = "flush the NOR flash buffers (web UI only: no service restart)"
            else:
                action = "restart hub services (init.sh restart)"
            print(f"[5/5] [dry-run] would {action}")
            print(f"=== Dry run for {self.hub_host} complete: nothing was changed. ===")
        elif self.webui_only and not reboot:
            print("[5/5] Flushing NOR flash buffers (web UI only: services keep running)...")
            self.run_ssh(self.FLUSH_CMD)
            procs = " ".join(sorted(self.service_pids(), key=int))
            if procs:
                print(f"=== Web UI deployed to {self.hub_host}: served within 2 s, no restart (PIDs: {procs}). ===")
            else:
                print(f"[!] Web UI deployed to {self.hub_host}, but no Hub service is running: start them with "
                      f"ssh {self.hub_user}@{self.hub_host} /data/harmony/init.sh start", file=sys.stderr)
        elif reboot:
            print("[5/5] Verifying system shell and flushing NOR flash buffers (rebooting)...")
            reboot_cmd = (
                'if ! /bin/sh -c "true" 2>/dev/null; then echo "[-] CRITICAL: /bin/sh verification failed. Aborting reboot!"; exit 1; fi; '
                "chmod +x /data/harmony/safe_reboot.sh 2>/dev/null || true; "
                "ln -sf /data/harmony/safe_reboot.sh /data/harmony/bin/safe_reboot.sh 2>/dev/null || true; "
                "(sleep 2 && /data/harmony/safe_reboot.sh) >/dev/null 2>&1 &"
            )
            self.services_stopped = False
            self.run_ssh(reboot_cmd)
            if self.deploy_failures:
                print(f"[-] Deployment to {self.hub_host} incomplete; Hub is rebooting safely.", file=sys.stderr)
            else:
                print(f"=== Deployment to {self.hub_host} Complete! Hub is rebooting safely. ===")
        else:
            print("[5/5] Flushing NOR flash buffers and hot-restarting services (no reboot)...")
            old = frozenset(self.service_pids())
            self.services_stopped = False
            self.run_ssh(self.RESTART_CMD)
            procs = self.wait_for_services(old)
            if procs:
                if self.deploy_failures:
                    print(f"[-] Deployment to {self.hub_host} incomplete; Hub services running (PIDs: {procs}).", file=sys.stderr)
                else:
                    print(f"=== Deployment to {self.hub_host} Complete! Hub services running (PIDs: {procs}). ===")
            else:
                print(f"[-] Deployment to {self.hub_host}: files copied, but {self.services_not_back()}", file=sys.stderr)
                return False
        return True

    def _deploy(self) -> bool:
        print("=== Harmony Hub Firmware Deployment ===")
        print(f"Target Hub: {self.hub_host}")
        print(f"SSH key: {self.ssh_key or '(ssh defaults)'}")
        print("Mode: Extended BusyBox & Harmony Runtime")
        if self.dev_btstack:
            if not self.dev_btstack_bin.is_file() or elf_machine(self.dev_btstack_bin) != ELF_MACHINE_MIPS:
                hint = ("a release bundle has no dev build: take hub_btstack_dev from the release's "
                        "hub_btstack_dev_v<version>.tar.gz into output/" if self.bundle_layout
                        else "Run build/compile_all.sh btstack first.")
                print(f"[-] --dev-btstack: {self.dev_btstack_bin} is missing or not a MIPS binary. {hint}",
                      file=sys.stderr)
                return False
            print(f"hub_btstack: dev build with info logs ({self.dev_btstack_bin})")

        # Connection check
        if self.dry_run:
            print("Dry run: Hub is only read, nothing is changed")
        probe = self.run_ssh("uname -m")
        if probe.returncode != 0:
            if not ssh_hostkeys.report_failure(probe.stderr, self.hub_host):
                print(f"[-] Cannot reach {self.hub_user}@{self.hub_host} over SSH.", file=sys.stderr)
            return False
        # The Hub is a MIPS board. The remote (ARM) answers at 192.168.2.1 with the same key:
        # the Hub's boot script and binaries would leave it without a UI and without SSH.
        machine = probe.stdout.strip()
        if not machine.startswith("mips"):
            print(f"[-] {self.hub_host} is not a Harmony Hub (uname -m: {machine or 'no answer'}). Nothing was changed. "
                  "For the remote use remote/deploy_remote.py.", file=sys.stderr)
            return False
        # These binaries need the Linux 6.18 system (shared uClibc-ng): on the stock kernel they
        # cannot start. tools/install_kernel6.py switches a Hub (and deploys after it).
        rel = self.run_ssh("uname -r").stdout.strip()
        # set when the user agrees to switch a stock-kernel Hub: the switch runs once the local
        # checks and the web UI build passed, so a refusal there leaves the Hub as it was
        kernel6_tool: pathlib.Path | None = None
        if "harmony" not in rel:
            # always refused (also with --skip-kernel-check): these binaries do not start on it
            install_tool = self.find_install_kernel_tool()
            # not offered with --webui-only: the switch would leave the Hub on 6.18 with only the
            # web UI uploaded (install_kernel6.py deploys everything when run on its own)
            if install_tool and not self.dry_run and not self.webui_only:
                try:
                    reply = input(f"[?] {self.hub_host} runs the stock kernel ({rel or 'no answer'}). "
                                  "Run install_kernel6.py now? [y/N] ")
                    if reply.strip().lower() in ("y", "yes"):
                        kernel6_tool = install_tool
                except (EOFError, OSError):
                    pass
            if not kernel6_tool:
                print(f"[-] {self.hub_host} runs the stock kernel ({rel or 'no answer'}): this Harmony-NG needs the "
                      "Linux 6.18 system. Nothing was changed. Switch the Hub with: python tools/install_kernel6.py "
                      f"{self.hub_host}", file=sys.stderr)
                return False
        # A deploy without one of them reported success and left the Hub without it
        missing = [] if self.webui_only else [b for b in REQUIRED_HUB_BINARIES if not (self.bin_dir / b).is_file()]
        if missing:
            how = ("The release bundle is incomplete: download it again." if self.bundle_layout
                   else "Build the Hub binaries with ./build/compile_all.sh first.")
            print(f"[-] Hub binaries missing in {self.bin_dir}: {', '.join(missing)}. Nothing was changed. {how}",
                  file=sys.stderr)
            return False
        wrong = [] if self.webui_only else self.wrong_arch_binaries()
        if wrong:
            print(f"[-] Not built for the Hub (MIPS) in {self.bin_dir}: {', '.join(wrong)}. Nothing was changed.",
                  file=sys.stderr)
            return False
        local_pf = "" if self.webui_only else self.local_platform()
        if not self.webui_only and not local_pf:
            print("[-] The binaries here name no platform (bin/platform, or build/output/platform from "
                  "build/compile_all.sh): rebuild them. Nothing was changed.", file=sys.stderr)
            return False

        if not self.build_web():
            return False
        if kernel6_tool and not self.switch_to_kernel6(kernel6_tool):
            return False

        # The Hub's 6.18 system against the local images (same build or not; neither is called newer)
        flash_img, rootfs_img = (None, None) if self.skip_kernel_check or self.webui_only else self.find_kernel_images()
        if flash_img and rootfs_img:
            mismatches = self.hub_system_differs(flash_img, rootfs_img)
            if mismatches is None:
                print("[!] The Hub's kernel and root file system could not be checked against "
                      f"{flash_img.parent}: deploying without the check.")
            elif mismatches:
                if self.dry_run:
                    print(f"    [dry-run] The Hub's 6.18 system differs from {flash_img.parent}: {'; '.join(mismatches)}")
                else:
                    print(f"[!] The Hub's 6.18 system differs from {flash_img.parent}: {'; '.join(mismatches)}")
                    install_tool = self.find_install_kernel_tool()
                    run_install = False
                    if install_tool:
                        mtd_res = self.run_ssh("cat /proc/mtd")
                        mtd_txt = (getattr(mtd_res, "stdout", "") or "") if getattr(mtd_res, "returncode", 1) == 0 else ""
                        cache_note = ("Everything in /cache except the boot flags goes (deploy puts Harmony-NG's files back).\n"
                                      if '"cache"' in mtd_txt else "")
                        try:
                            reply = input(
                                "[!] WARNING: Powering off or disconnecting the Hub during kernel installation "
                                "can soft-brick it (use battery-backed power).\n"
                                f"{cache_note}"
                                f"[?] Write these local images over the Hub's with {install_tool.name} "
                                "(the Hub restarts)? [y/N] "
                            )
                            run_install = reply.strip().lower() in ("y", "yes")
                        except (EOFError, OSError):
                            run_install = False
                    if run_install and install_tool:
                        cmd = [sys.executable, str(install_tool), self.hub_host, "--no-deploy", "--yes",
                               "--files", str(flash_img.parent)]
                        if self.ssh_key:
                            cmd.extend(["--key", self.ssh_key])
                        print(f"[*] Running {install_tool.name}...")
                        ret = subprocess.call(cmd)
                        if ret != 0:
                            print("[-] install_kernel6.py failed.", file=sys.stderr)
                            return False
                    else:
                        tool_path = str(install_tool) if install_tool else "tools/install_kernel6.py"
                        print(f"[-] Deployment cancelled: nothing was changed. To write the local images: python "
                              f"{tool_path} {self.hub_host} --files {flash_img.parent}. To deploy on the Hub's "
                              "system as it is: --skip-kernel-check.", file=sys.stderr)
                        return False

        # The programs' platform against the Hub's root file system (/rom: the 6.18 root's own
        # mark, none before the time64 platform: v4). On another one init.sh would start nothing.
        # Runs after the system image step above: a Hub whose root is another platform is first
        # offered this tree's images, the way out this refusal names. Only exit status 0 is an
        # answer (no mark prints v4): a failed SSH call is not read as v4.
        if not self.webui_only:
            rom = self.run_ssh("cat /rom/etc/harmony/platform 2>/dev/null || echo v4")
            if getattr(rom, "returncode", 1) != 0:
                msg = "The Hub's root file system platform could not be read (SSH failed)."
                if self.dry_run:
                    print(f"    [dry-run] {msg}")
                else:
                    print(f"[-] {msg} Nothing was changed. Run the deploy again.", file=sys.stderr)
                    return False
            rom_platform = (getattr(rom, "stdout", "") or "").strip() or "v4"
            if getattr(rom, "returncode", 1) == 0 and rom_platform != local_pf:
                msg = (f"The Hub's root file system is for platform {rom_platform}, these programs are for "
                       f"{local_pf}: their C library differs and the Hub would start no Harmony-NG "
                       "service (init.sh).")
                if self.dry_run:
                    print(f"    [dry-run] {msg}")
                else:
                    # the images this deploy found, or where they would be (bundle or checkout)
                    folder = flash_img.parent if flash_img else (
                        self.script_dir / "kernel6" if self.bundle_layout else self.repo_root / "build" / "output" / "kernel6")
                    print(f"[-] {msg} Nothing was changed. Deploy a build for {rom_platform}, or write this "
                          f"build's system images first (tools/install_kernel6.py {self.hub_host} --files {folder}).",
                          file=sys.stderr)
                    return False

        if not self.dry_run and self.update_running():
            return False

        # If stock BusyBox lacks df, stage local BusyBox in RAM (/tmp)
        # so free space checks and tools work before /cache/bin/busybox is deployed.
        has_df = self.run_ssh("test -x /cache/bin/busybox && /cache/bin/busybox df -k / >/dev/null 2>&1 || type df >/dev/null 2>&1")
        if has_df.returncode != 0 and not self.dry_run:
            local_bb = self.bin_dir / "busybox"
            if local_bb.is_file():
                try:
                    stage_res = ssh_hostkeys.stage_busybox(
                        self.ssh_base(),
                        local_bb,
                        "/tmp/busybox",
                        timeout=120,
                    )
                    if stage_res.returncode == 0:
                        self.staged_ram_bb = True
                except Exception as e:
                    print(f"[!] Warning during RAM BusyBox staging: {e}", file=sys.stderr)

        if not self.webui_only:
            # 1. Run automated backup first
            if not self.no_backup:
                print("[1/5] Running pre-deployment backup...")
                if not self.dry_skip(f"run backup_hub {self.hub_host}"):
                    try:
                        # Import and run backup_hub directly
                        # Release bundle: tools/ next to this script; repository: <repo>/tools
                        tools_dir = (self.script_dir if self.bundle_layout else self.repo_root) / "tools"
                        sys.path.insert(0, str(tools_dir))
                        import backup_hub as bkp_mod
                        backed_up = bkp_mod.backup_hub(hub_host=self.hub_host, hub_user=self.hub_user, ssh_key=self.ssh_key)
                    except Exception as e:  # noqa: BLE001
                        print(f"[-] Backup failed: {type(e).__name__}: {e}", file=sys.stderr)
                        backed_up = False
                    # Nothing on the Hub has been changed yet: stop here rather than deploy without a backup
                    if not backed_up:
                        print("[-] No backup of the Hub was made, so nothing was deployed. Fix the cause above, or "
                              "deploy without a backup with --no-backup.", file=sys.stderr)
                        return False
                    # the backup takes minutes
                    if self.update_running():
                        return False
            else:
                print("[!] --no-backup: deploying without a backup of the Hub.")

            # Keep stock startup script
            if not self.dry_skip("save stock /etc/init.d/rcS.local to /data/stock_backup (if not saved yet)"):
                self.run_ssh(
                    "mkdir -p /data/stock_backup; "
                    "if [ -f /etc/init.d/rcS.local ] && [ ! -f /data/stock_backup/rcS.local.orig ]; then "
                    "  if ! grep -q 'elite' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'remote_' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'codex' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'harmony' /etc/init.d/rcS.local 2>/dev/null; then "
                    "    cp -f /etc/init.d/rcS.local /data/stock_backup/rcS.local.orig; "
                    "    echo '[+] Saved /etc/init.d/rcS.local to /data/stock_backup/rcS.local.orig'; "
                    "  fi; "
                    "fi"
                )

            if not self.dry_run and not self.finish_last_switch():
                return False

            # 2. Stop existing processes cleanly
            print("[2/5] Stopping old hub processes cleanly...")
            stop_cmd = (
                "touch /tmp/harmony_stop 2>/dev/null || true; "
                "if [ -x /data/harmony/init.sh ]; then /data/harmony/init.sh stop; "
                "elif [ -x /data/harmony/scripts/init.sh ]; then /data/harmony/scripts/init.sh stop; "
                "else killall -15 hub_rf 2>/dev/null || true; sleep 1; "
                "killall -9 hub_rf hub_daemon hub_btstack hal luaworks luadraws lua 2>/dev/null || true; fi; "
                "for _p in $(ps | grep '/data/codex/' | sed 's/^[ ]*//' | cut -d' ' -f1 2>/dev/null); do [ -n \"$_p\" ] && [ \"$_p\" != \"$$\" ] && kill -9 \"$_p\" 2>/dev/null || true; done; "
                "for _p in $(ps | grep 'init\\.sh' | sed 's/^[ ]*//' | cut -d' ' -f1 2>/dev/null); do [ -n \"$_p\" ] && [ \"$_p\" != \"$$\" ] && kill -9 \"$_p\" 2>/dev/null || true; done; "
                "/cache/bin/sync 2>/dev/null || sync 2>/dev/null || true; "
                # the light (docs/HUB_LED.md): red and green alternating fast while files are
                # written; the restarted hub_daemon shows the led_mode colour again
                "echo 10 > /sys/class/input/input0/led 2>/dev/null || true"
            )
            if not self.dry_skip("stop hub services (init.sh stop)"):
                self.services_stopped = True
                self.run_ssh(stop_cmd)
                self.run_ssh(END_TRIAL)

            # 3. Migrate legacy codex paths
            print("[3/5] Migrating legacy codex paths and querying remote checksums...")
            mig_paths_cmd = (
                "if [ -d /data/codex ] && [ ! -L /data/codex ]; then "
                "  if [ ! -d /data/harmony ]; then mv /data/codex /data/harmony 2>/dev/null || true; "
                "  else cp -rn /data/codex/* /data/harmony/ 2>/dev/null || true; rm -rf /data/codex 2>/dev/null || true; fi; fi; "
                "rm -f /data/codex /data/codex_p 2>/dev/null || true; "
                "[ -f /data/harmony/mqtt_config.json ] && [ ! -f /data/harmony/mqtt.json ] && mv -f /data/harmony/mqtt_config.json /data/harmony/mqtt.json 2>/dev/null || true; "
                "[ -f /data/harmony/elite_remote_map.json ] && [ ! -f /data/harmony/remote_slot1_map.json ] && mv -f /data/harmony/elite_remote_map.json /data/harmony/remote_slot1_map.json 2>/dev/null || true; "
                "[ -f /data/harmony/bt_devices.json ] && [ ! -f /data/harmony/bt-devices.json ] && mv -f /data/harmony/bt_devices.json /data/harmony/bt-devices.json 2>/dev/null || true; "
                "rm -rf /data/codex-backups /data/codexmqtt /data/harmony-backups /cache/crashlog-*.json 2>/dev/null; "
                "rm -f /data/harmony/mqtt_config.json /data/harmony/elite_remote_map.json /data/harmony/bt_devices.json /data/devices.json /data/activities.json /data/harmony/devices.json /data/harmony/config/.imported /data/remote_ui.ota.gz /data/remote_ui.version 2>/dev/null || true; "
                "rm -f /cache/codex_*.ota.gz /cache/codex_*.ota /cache/*.new /cache/*/*.new /data/harmony/*.new /data/harmony/*/*.new /data/rf_pair_test /data/test_hub_tx /data/codex_rf /data/hub_rf /data/harmony/bin/codex_* /cache/bin/codex_* /var/run/codex_* 2>/dev/null || true; "
                "mkdir -p /data/harmony/bin /data/harmony/www/assets /data/harmony/config /data/harmony/custom_icons; "
                "if [ -x /data/dropbearmulti ] && [ ! -s /data/harmony/bin/dropbearmulti ]; then cp -p /data/dropbearmulti /data/harmony/bin/dropbearmulti 2>/dev/null || true; fi; "
                "_dbm=\"\"; [ -s /data/harmony/bin/dropbearmulti ] && [ -x /data/harmony/bin/dropbearmulti ] && _dbm=/data/harmony/bin/dropbearmulti; "
                "[ -z \"$_dbm\" ] && [ -s /data/dropbearmulti ] && [ -x /data/dropbearmulti ] && _dbm=/data/dropbearmulti; "
                "if [ -n \"$_dbm\" ]; then "
                "  if [ \"$_dbm\" = \"/data/harmony/bin/dropbearmulti\" ]; then "
                "    _harm_m=$(md5sum /data/harmony/bin/dropbearmulti 2>/dev/null | awk '{print $1}'); _data_m=$(md5sum /data/dropbearmulti 2>/dev/null | awk '{print $1}'); "
                "    if [ -n \"$_harm_m\" ] && [ \"$_harm_m\" = \"$_data_m\" ]; then rm -f /data/dropbearmulti /usr/sbin/dropbearmulti 2>/dev/null || true; fi; "
                "    for _a in dropbear dropbearkey scp; do [ -f /data/harmony/bin/$_a ] && [ ! -L /data/harmony/bin/$_a ] && rm -f /data/harmony/bin/$_a 2>/dev/null; ln -sf /data/harmony/bin/dropbearmulti /data/harmony/bin/$_a 2>/dev/null || true; done; "
                "  fi; "
                "  for _a in dropbearkey scp; do ln -sf \"$_dbm\" /usr/sbin/$_a 2>/dev/null || true; done; "
                "fi"
            )
            if not self.dry_skip("move legacy /data/codex files to /data/harmony and remove obsolete files"):
                self.run_ssh(mig_paths_cmd)

            if not self.dry_skip("remove the recovery access point files (recovery_ap.sh, recovery_ap.conf, hub_portal and hub_dhcpd links)"):
                self.run_ssh(RECOVERY_AP_CLEANUP)

            self.stock_setup_step()

            # Query remote hashes for core binaries and configs
            self.query_remote_hashes(
                "/data/harmony/bin/* /data/harmony/lib/* /data/harmony/* /data/harmony/config/* "
                f"{www_dir_paths('/*')} /cache/modules/* /cache/kernel6/busybox "
                "/cache/icons.tar.gz /etc/init.d/rcS.local"
            )

            # Dropbear SSH server. The Linux 6.18 root file system has its own
            # (build/build_rootfs6.sh): only a dropbearmulti put in the binaries directory by hand
            # is deployed.
            dropbear_src = None
            if (self.bin_dir / "dropbearmulti").is_file():
                dropbear_src = self.bin_dir / "dropbearmulti"

            key_problem = self.ed25519_login_problem() if dropbear_src else None
            if key_problem:
                print(f"[!] dropbearmulti NOT updated: {key_problem}")
                self.deploy_failures.append("/data/harmony/bin/dropbearmulti (no Ed25519 login)")
                dropbear_src = None
            print("[*] Syncing programs, scripts, libraries and config files to /data/harmony/...")
            if not self.install_programs(self.program_files(dropbear_src)):
                return self.deployed_whole()
            if dropbear_src:
                dropbear_md5 = get_file_md5(dropbear_src)
                dropbear_links = (
                    "for _a in dropbear dropbearkey scp; do "
                    "  [ -f /data/harmony/bin/$_a ] && [ ! -L /data/harmony/bin/$_a ] && rm -f /data/harmony/bin/$_a 2>/dev/null; "
                    "  ln -sf /data/harmony/bin/dropbearmulti /data/harmony/bin/$_a 2>/dev/null || true; "
                    "done; "
                    "for _a in dropbearkey scp; do "
                    "  ln -sf /data/harmony/bin/dropbearmulti /usr/sbin/$_a 2>/dev/null || true; "
                    "done; "
                    # the server has no client: drop the dbclient links of older installs
                    "for _l in /data/harmony/bin/dbclient /usr/sbin/dbclient; do [ -L $_l ] && rm -f $_l; done; "
                    # the release binary is in place (MD5 checked): the old copies of the USB root
                    # tool and of the serial guide go
                    "_harm_m=$(md5sum /data/harmony/bin/dropbearmulti 2>/dev/null | awk '{print $1}'); "
                    f"if [ \"$_harm_m\" = \"{dropbear_md5}\" ]; then "
                    "  rm -f /data/dropbearmulti /usr/sbin/dropbearmulti 2>/dev/null || true; "
                    "fi"
                )
                if not self.dry_skip("create dropbear multicall symlinks and safely deduplicate"):
                    self.run_ssh(dropbear_links)
                    self.ensure_ed25519_host_key()

            util_setup = (
                "for _app in hub_sntp hub_usbwifi; do "
                "  [ -f /data/harmony/bin/$_app ] && [ ! -L /data/harmony/bin/$_app ] && rm -f /data/harmony/bin/$_app 2>/dev/null; "
                "  ln -sf /data/harmony/bin/hub_util /data/harmony/bin/$_app 2>/dev/null || true; "
                "done; "
                "rm -f /data/harmony/bin/hub_sync /data/harmony/bin/sync /cache/bin/sync /data/harmony/bin/mknod /data/harmony/bin/register_ehci /data/harmony/bin/eth_fix 2>/dev/null || true"
            )
            if not self.dry_skip("create hub_util symlinks and purge legacy standalone binaries"):
                self.run_ssh(util_setup)

            # The static BusyBox (LINK=static build/build_busybox.sh) is the fallback boot's rescue
            # copy (build/kernel6/init.c, rc.sh); /cache/bin/busybox links to the root file
            # system's own
            local_bb = self.rescue_busybox()
            if local_bb:
                print("[*] Syncing the rescue BusyBox to /cache/kernel6/...")
                if not self.dry_run:
                    self.run_ssh("mkdir -p /cache/kernel6 2>/dev/null")
                self.deploy_file_if_changed(local_bb, "/cache/kernel6/busybox", "755")
                bb_setup = (
                    "ln -sf /cache/bin/busybox /data/harmony/bin/busybox 2>/dev/null; "
                    # readlink by path: the stock BusyBox has none, and /usr/bin/readlink is one of
                    # the links removed here. /cache/bin is cleaned too (links of removed applets).
                    "bb=/cache/bin/busybox; "
                    "for _l in /usr/bin/* /cache/bin/*; do [ -L \"$_l\" ] && [ \"$($bb readlink \"$_l\" 2>/dev/null)\" = \"$bb\" ] && rm -f \"$_l\" 2>/dev/null || true; done; "
                    "$bb --install -s /cache/bin 2>/dev/null || true; "
                    "mkdir -p /etc/profile.d 2>/dev/null; echo 'export PATH=/cache/bin:/data/harmony/bin:$PATH' > /etc/profile.d/00-harmony.sh 2>/dev/null; chmod 644 /etc/profile.d/00-harmony.sh 2>/dev/null || true"
                )
                if not self.dry_skip("install BusyBox applet links and /etc/profile.d/00-harmony.sh"):
                    self.run_ssh(bb_setup)

            # Ensure root profiles
            prof_cmd = (
                "for prof in /root/.profile /home/root/.profile; do mkdir -p \"$(dirname \"$prof\")\" 2>/dev/null; "
                'printf "BB_PATH=\\"\\"\n[ -x /cache/bin/busybox ] && BB_PATH=/cache/bin/busybox\n'
                "[ -x /cache/busybox ] && BB_PATH=/cache/busybox\n"
                'if [ -t 0 ] && [ -n \\"\\$BB_PATH\\" ] && [ -z \\"\\$BB_EXTENDED\\" ]; then\n'
                "  export BB_EXTENDED=1\n  export PATH=/cache/bin:/data/harmony/bin:\\$PATH\n"
                '  exec \\"\\$BB_PATH\\" sh -l\nfi\nexport PATH=/cache/bin:/data/harmony/bin:\\$PATH\n" > "$prof"; '
                'chmod 644 "$prof" 2>/dev/null || true; done'
            )
            if not self.dry_skip("rewrite /root/.profile and /home/root/.profile"):
                self.run_ssh(prof_cmd)

            # What the Linux 6.18 system no longer uses (update.sh cleanup)
            if self.scripts_dir.is_dir() and not self.dry_run:
                self.run_ssh("sh /data/harmony/update.sh cleanup >/dev/null 2>&1 || true")

            # Persist factory skin ID to /data/harmony/skin (only when missing or changed) and offer Wi-Fi fallback on Pro 2400 (115)
            if not self.dry_run:
                skin_res = self.run_ssh(
                    "cur=$(cat /data/harmony/skin 2>/dev/null); "
                    "skin=$(/data/harmony/bin/hub_util mfg skin 2>/dev/null); "
                    "[ -n \"$skin\" ] || skin=$(/usr/lib/kernel6/bin/hub_util mfg skin 2>/dev/null); "
                    "[ -n \"$skin\" ] || skin=$cur; "
                    "if [ -n \"$skin\" ] && [ \"$cur\" != \"$skin\" ]; then echo \"$skin\" > /data/harmony/skin; fi; "
                    "echo \"$skin\""
                )
                hub_skin = skin_res.stdout.strip().splitlines()[-1].strip() if skin_res.stdout.strip() else ""
                if hub_skin == "115":
                    wpa_ok_res = self.run_ssh(
                        "grep -q '^[[:space:]]*network={' /etc/wpa_supplicant.conf 2>/dev/null && echo 1 || echo 0"
                    )
                    if wpa_ok_res.stdout.strip() != "1":
                        ssid = (self.wifi_ssid or "").rstrip("\r\n")
                        psk = (self.wifi_pass or "").rstrip("\r\n")
                        if not ssid:
                            print("\n[!] Harmony Pro 2400 (skin 115) has no Wi-Fi fallback in /etc/wpa_supplicant.conf.")
                            try:
                                ssid = input("    Enter fallback Wi-Fi SSID (leave blank to skip for Ethernet-only): ").rstrip("\r\n")
                                if ssid and not psk:
                                    psk = self.ask_secret("    Enter fallback Wi-Fi password (blank for open network): ")
                            except EOFError:
                                print("    [!] No interactive terminal; skipping Wi-Fi fallback prompt (pass --wifi-ssid/--wifi-pass).")
                                ssid = ""
                        if ssid:
                            is_hex_psk = bool(re.fullmatch(r"[0-9a-fA-F]{64}", psk))
                            psk_line = f"    psk={psk}\n" if is_hex_psk else (f'    psk="{psk}"\n' if psk else "    key_mgmt=NONE\n")
                            wpa_conf = (
                                "ctrl_interface=/var/run/wpa_supplicant\n"
                                "ap_scan=1\n\n"
                                "network={\n"
                                f'    ssid="{ssid}"\n'
                                f"{psk_line}"
                                "}\n"
                            )
                            b64_wpa = base64.b64encode(wpa_conf.encode("utf-8")).decode("ascii")
                            wr_res = self.run_ssh(
                                f"echo '{b64_wpa}' | /cache/bin/busybox base64 -d > /etc/wpa_supplicant.conf.new && "
                                "chmod 600 /etc/wpa_supplicant.conf.new && "
                                "mv -f /etc/wpa_supplicant.conf.new /etc/wpa_supplicant.conf && echo OK"
                            )
                            if "OK" in wr_res.stdout:
                                print("[+] Saved fallback Wi-Fi credentials to /etc/wpa_supplicant.conf.")
                            else:
                                print("[-] Warning: failed to write /etc/wpa_supplicant.conf.", file=sys.stderr)

            # Remote OTA: Do not deploy remote_ui.ota.gz to flash storage on Hub.
            # Only record remote version metadata and clean up any legacy flash OTA binaries.
            print("[*] Recording remote version metadata and cleaning flash OTA cache...")
            if not self.dry_skip("clean flash OTA images, sync remote_ui.version and /etc/harmony_version"):
                self.run_ssh("rm -f /data/harmony/remote_ui.ota.gz /cache/remote_ui.ota.gz "
                             "/data/harmony/elite_ui.ota.gz /cache/elite_ui.ota.gz /data/harmony/elite_ui.version 2>/dev/null || true; "
                             + self.VERSION_SYNC_CMD)

            self.stage_remote_ota_images()

            if (self.config_dir / "cacert.pem").is_file() and not self.dry_run:
                self.run_ssh("ln -sf /data/harmony/config/cacert.pem /data/harmony/cacert.pem 2>/dev/null || true")
        else:
            print("[*] WebUI-only deployment mode active (--webui-only).")
            self.query_remote_hashes(f"{www_dir_paths('/*')} /cache/icons.tar.gz")

        # 4. Deploy WebUI to /cache/www/ (built before the Hub was touched: build_web)
        print(f"[4/5] Syncing WebUI ({self.ui_choice}) to /cache/www/ (MD5 check)...")
        if not self.dry_run:
            self.run_ssh(
                "mkdir -p /cache/www/assets 2>/dev/null; rm -rf /cache/www/assets/icons 2>/dev/null; "
                "if [ -d /data/harmony/www ] && [ ! -L /data/harmony/www ]; then rm -rf /data/harmony/www 2>/dev/null; fi; "
                "mkdir -p /data/harmony 2>/dev/null; [ -L /data/harmony/www ] || ln -sfn /cache/www /data/harmony/www 2>/dev/null"
            )

        if self.dry_run and not self.www_dir.is_dir():
            print(f"    [dry-run] {self.www_dir} does not exist: web UI files not compared")
        else:
            self.deploy_webui_files()

        self.deploy_icon_archive()

        if not self.dry_run:
            self.run_ssh(f"chmod 755 {www_dir_paths()} 2>/dev/null || true")

        # 5. Reboot, hot restart, or nothing to restart (web UI only)
        if not self.finish_services():
            return False

        return self.deployed_whole()

    def deployed_whole(self) -> bool:
        """The closing list of what was not deployed; True when there is none"""
        if self.deploy_failures:
            print("[-] These files were not deployed (the Hub keeps its old copies, except as said above):",
                  file=sys.stderr)
            for f in self.deploy_failures:
                print(f"    {f}", file=sys.stderr)
        return not self.deploy_failures


def main() -> None:
    # progress (stdout) and errors (stderr) in the order they happen, also through a pipe or a log
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)
    parser = argparse.ArgumentParser(description="Deploy firmware, WebUI, and configuration to Logitech Harmony Hub")
    parser.add_argument("host", nargs="?", help="Harmony Hub IP or hostname")
    parser.add_argument("--host", "-H", dest="flag_host", help="Harmony Hub IP or hostname (alternative)")
    parser.add_argument("--user", default="root", help="SSH username (default: root)")
    parser.add_argument("--key", "-k", help="Path to SSH private key")
    parser.add_argument(
        "--ui",
        choices=["legacy", "new", "v3", "frontend", "old", "android-app"],
        default="legacy",
        help="Choice of Web UI: 'legacy' (android-app) or 'new' (frontend v3) (default: legacy)",
    )
    parser.add_argument("--ui-legacy", "--legacy-ui", "--old-ui", action="store_true", help="Alias for --ui=legacy")
    parser.add_argument("--ui-new", "--new-ui", action="store_true", help="Alias for --ui=new")
    parser.add_argument("--webui-only", "--ui-only", action="store_true", help="Deploy Web UI assets only to /cache/www (no service restart: served at once)")
    parser.add_argument("--reboot", action="store_true", help="Reboot Hub safely after deployment (default: hot restart)")
    parser.add_argument("--dry-run", "-n", action="store_true", help="Read Hub state and report changes without modifying Hub")
    parser.add_argument("--no-backup", action="store_true", help="Skip pre-deployment backup")
    parser.add_argument("--stage-remote-ota", action="store_true", help="Stage local remote_ui.ota.gz into Hub /tmp/remote_ui.ota.gz (RAM tmpfs) for offline testing")
    parser.add_argument("--dev-btstack", action="store_true", help="Install the hub_btstack dev build with BTstack info logs (build/output/hub_btstack_dev) instead of the release build")
    parser.add_argument("--skip-kernel-check", action="store_true",
                        help="Do not compare the Hub's kernel and root file system with the local images "
                             "(a stock-kernel Hub is still refused)")
    parser.add_argument("--icon-archive", action="store_true",
                        help="Install the whole Logitech icon archive (about 2 MB of flash: built from a remote's "
                             "backup or Logitech's remote firmware) and keep it, for the Logitech tab of the icon "
                             "picker. Without it the Hub keeps only the icons its configuration uses "
                             "(docs/API.md 1.8)")
    parser.add_argument("--no-icons", action="store_true",
                        help="Do not offer to build icons.tar.gz (the build takes the icons from a remote's backup on this "
                             "computer, else from a .hfw2 in firmware/, else it downloads Logitech's remote "
                             "firmware, about 13 MB, and needs 7-Zip): Hub icons are left as they are. An "
                             "icons.tar.gz that already exists is still deployed. For scripts, which have no one "
                             "to answer the question")
    stock = parser.add_mutually_exclusive_group()
    stock.add_argument("--start-fresh", action="store_true",
                       help="Leave out the Logitech setup already on the Hub (a second-hand Hub's devices and "
                            "activities); later deploys leave it out too. Default: bring it in")
    stock.add_argument("--import-stock-setup", action="store_true",
                       help="Bring in the Logitech setup already on the Hub after an earlier --start-fresh "
                            "(only while the Hub has no Harmony-NG setup)")
    parser.add_argument("--wifi-ssid", help="Fallback Wi-Fi SSID to configure if missing (Pro 2400)")
    parser.add_argument("--wifi-pass", help="Fallback Wi-Fi password to configure if missing (Pro 2400)")
    parser.add_argument("--password-stdin", action="store_true",
                        help="read an asked password as one line of stdin, not from the console "
                             "(tools/install_hub.py --json: no console)")
    ssh_hostkeys.add_reset_option(parser, "the Hub")
    import backup_location  # tools/, found with ssh_hostkeys: where backup_hub.py saves the backup
    backup_location.add_option(parser)

    args = parser.parse_args()
    backup_location.use_option(args.backup_dir)
    target_host = args.flag_host or args.host
    if not target_host:
        parser.error("HUB_ADDRESS is required (pass as first argument or --host=IP)")
    if args.dev_btstack and args.webui_only:
        parser.error("--dev-btstack installs a binary: it cannot be combined with --webui-only")
    # Before any USB or device work: a stop here leaves the device untouched
    ssh_hostkeys.require_known_hosts()
    if args.reset_host_key:
        ssh_hostkeys.reset_host(target_host)

    ui_choice = "legacy"
    if args.ui_new:
        ui_choice = "new"
    elif args.ui_legacy:
        ui_choice = "legacy"
    else:
        ui_choice = args.ui

    deployer = HubDeployer(
        hub_host=target_host,
        hub_user=args.user,
        ssh_key=args.key,
        ui_choice=ui_choice,
        webui_only=args.webui_only,
        reboot_hub=args.reboot,
        dry_run=args.dry_run,
        no_backup=args.no_backup,
        stage_remote_ota=args.stage_remote_ota,
        dev_btstack=args.dev_btstack,
        skip_kernel_check=args.skip_kernel_check,
        wifi_ssid=args.wifi_ssid,
        wifi_pass=args.wifi_pass,
        password_stdin=args.password_stdin,
        start_fresh=args.start_fresh,
        import_stock_setup=args.import_stock_setup,
        no_icons=args.no_icons,
        icon_archive=args.icon_archive,
    )
    success = deployer.deploy()
    sys.exit(0 if success else 1)


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    main()
