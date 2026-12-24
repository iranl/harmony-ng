#!/usr/bin/env python3
"""Deploy the Harmony remote custom runtime over SSH.

Deploys binaries, recovery boot script, and custom UI runtime to Logitech
Harmony remote at 192.168.2.1 (USB Ethernet).

Usage:
    python deploy_remote.py [--ip 192.168.2.1] [--key ~/.ssh/id_rsa]
"""

from __future__ import annotations

import argparse
import hashlib
import io
import os
import pathlib
import subprocess
import sys
import tarfile

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent

# Shared SSH host key policy: tools/ssh_hostkeys.py (tools/ next to this script in a release bundle)
for _hk_dir in (SCRIPT_DIR, SCRIPT_DIR / "tools", SCRIPT_DIR.parent / "tools"):
    if (_hk_dir / "ssh_hostkeys.py").is_file():
        if str(_hk_dir) not in sys.path:
            sys.path.append(str(_hk_dir))
        break
import ssh_hostkeys  # noqa: E402
import ssh_session  # noqa: E402
BIN_DIR = SCRIPT_DIR / "bin"
RCS_LOCAL_FILE = SCRIPT_DIR / "rcS.local"
THEMES_DIR = BIN_DIR / "themes"

# Uploaded in this order. busybox goes first: the theme sync unpacks with its tar, which
# stock BusyBox 1.13.4 lacks.
DEPLOY_FILES = [BIN_DIR / b for b in ("busybox", "remote_bidi_v1", "remote_fonts_v1.bin", "remote_ui", "remote_sync", "dropbear", "dropbearkey", "scp")] + \
               [SCRIPT_DIR / s for s in ("init.sh", "remote_watchdog.sh", "safe_reboot.sh", "factory_reset.sh")]
REQUIRED_FILES = [BIN_DIR / "remote_bidi_v1", BIN_DIR / "remote_fonts_v1.bin", BIN_DIR / "remote_ui", BIN_DIR / "remote_sync", BIN_DIR / "busybox"]
# Static BusyBox of the 2017.05 toolchain (32-bit time_t): runs on the stock 2.6.37 kernel, which
# has none of the 64-bit time system calls (statx, clock_gettime64) the build's binaries make.
# tools/install_remote_kernel6.py switches a stock remote with it (md5sum, dd, ubiupdatevol).
STOCK_BUSYBOX = BIN_DIR / "busybox_stock"
STOCK_ONLY = False   # main(): the remote's kernel cannot run this runtime


def runtime_platform() -> str:
    """The platform the remote binaries were built for (bin/platform, build/compile_all.sh)"""
    try:
        return (BIN_DIR / "platform").read_text(encoding="utf-8").strip()
    except OSError:
        return ""


def kernel_too_old(uname_r: str, platform: str) -> bool:
    """The remote's kernel (uname -r) cannot run binaries of `platform`: v4-time64 (64-bit time_t)
    needs release 5 or newer, and the stock 2.6.37 kernel has none of its system calls. A build
    without a platform file counts as v4-time64. An unknown release fails closed for non-v4."""
    if platform == "v4":
        return False
    try:
        major = int(uname_r.strip().split(".")[0])
    except ValueError:
        return True
    return major < 5


def remote_name(src: pathlib.Path) -> str:
    return "busybox" if src == STOCK_BUSYBOX else src.name

# Builds before the elite -> remote rename kept /data/elite_* (same steps as "init.sh migrate" and
# remote_migrate.c). Run before the upload: the running binary is then moved to remote_ui, and the
# upload replaces it with the new one. The old names stay as links for an older supervisor that is
# still running until the restart.
MIGRATE_LEGACY_SH = (
    "for p in elite_ui:remote_ui elite_sync:remote_sync; do o=/data/${p%%:*}; n=/data/${p##*:}; "
    "[ -f $o ] && [ ! -L $o ] && mv -f $o $n; done; "
    "for p in elite_watchdog.sh:remote_watchdog.sh elite_settings.conf:remote_settings.conf elite_ui.conf:remote_ui.conf "
    "elite_rf_config.json:remote_rf_config.json elite_activity_usage.conf:remote_activity_usage.conf elite_ui.bak:remote_ui.bak; do "
    "o=/data/${p%%:*}; n=/data/${p##*:}; [ -f $o ] && [ ! -L $o ] && [ ! -f $n ] && mv -f $o $n; done; "
    "[ -d /data/elite_conf_p ] && [ ! -d /data/remote_conf_p ] && mv -f /data/elite_conf_p /data/remote_conf_p; "
    "for p in elite_ui:remote_ui elite_sync:remote_sync elite_watchdog.sh:remote_watchdog.sh elite_settings.conf:remote_settings.conf "
    "elite_rf_config.json:remote_rf_config.json elite_activity_usage.conf:remote_activity_usage.conf; do "
    "o=/data/${p%%:*}; n=${p##*:}; [ -e /data/$n ] && [ ! -e $o ] && ln -s $n $o; done; true"
)
# Commands the deployment runs on the remote, other than through /data/busybox
REMOTE_COMMANDS = ("md5sum", "mkdir", "rm", "mv", "cp", "chmod", "ln", "grep", "touch", "scp")
# The local busybox, run from RAM by the check. BusyBox picks the applet from its own file name,
# so the staged copy must be called busybox: under any other name every applet call fails with
# "applet not found" and the check refuses a fresh install. Same path setup_remote.py stages for
# the backup; the check removes it when done.
CHECK_BUSYBOX = "/tmp/busybox"
FLASH_SLACK_KB = 32  # JFFS2/UBIFS need room beyond each file's own size


# remote_ui reads its settings (no_screen among them) from this file (SETTINGS_CONFIG_FILE)
SETTINGS_CONF = "/data/remote_settings.conf"
NO_SCREEN_CMD = (f"touch {SETTINGS_CONF} && sed -i '/^no_screen=/d' {SETTINGS_CONF} && "
                 f"echo 'no_screen=1' >> {SETTINGS_CONF} && grep -q '^no_screen=1' {SETTINGS_CONF}")
ELF_MACHINE_ARM = 40


def wrong_arch_files() -> list[str]:
    """Local binaries in DEPLOY_FILES that are ELF files but not ARM (e.g. a Hub build)."""
    wrong = []
    for f in DEPLOY_FILES:
        try:
            with open(f, "rb") as fh:
                head = fh.read(20)
        except OSError:
            continue
        if len(head) == 20 and head[:4] == b"\x7fELF":
            machine = int.from_bytes(head[18:20], "little" if head[5] == 1 else "big")
            if machine != ELF_MACHINE_ARM:
                wrong.append(f.name)
    return wrong


def default_ssh_key() -> pathlib.Path | None:
    """The key the other tools use without --key: $SSH_KEY, else the newest
    ~/.ssh/harmony_owner_* (setup_remote.py creates harmony_owner_ed25519)."""
    env_key = os.environ.get("SSH_KEY")
    if env_key and os.path.isfile(env_key):
        return pathlib.Path(env_key)
    ssh_dir = pathlib.Path.home() / ".ssh"
    keys = sorted((k for k in ssh_dir.glob("harmony_owner_*") if k.is_file() and not k.name.endswith(".pub")),
                  key=lambda k: k.stat().st_mtime, reverse=True) if ssh_dir.is_dir() else []
    return keys[0] if keys else None


# The remote's USB link can reset for a moment (#1114): an ssh or scp that fails on the link is tried
# again for up to this many seconds (tools/ssh_session.py retry_link)
LINK_WAIT = 60
# The first contact: no link there may be no remote at all (a cable, a wrong --ip), so a short wait
# before the help
FIRST_LINK_WAIT = 10
# Set while the last ssh or scp still failed on the link after its wait: the link is gone, so the
# deploy stops (stop_if_link_lost) and nothing that follows waits again. Cleared by the next one that
# does not fail on the link.
link_lost = False


def retried(tool: str, attempt, retry: bool | str = True):
    """attempt()'s result: an ssh (exit status 255) or scp (any failure) result. retry True: one
    that the link broke runs again for up to LINK_WAIT, so its remote command must be safe to repeat
    (the link may have dropped after it ran); "first": the same for up to FIRST_LINK_WAIT; "connect":
    only an ssh whose connection never opened (nothing was sent); False: once."""
    global link_lost
    if not retry:
        return attempt()
    wait = FIRST_LINK_WAIT if retry == "first" else LINK_WAIT
    if retry == "connect":
        def failed(r) -> bool:
            err = r.stderr or ""
            return r.returncode == 255 and "connect to host" in (err.decode(errors="replace") if isinstance(err, bytes) else err)
    else:
        def failed(r) -> bool:
            return r.returncode != 0 and (tool == "scp" or r.returncode == 255)
    r = ssh_session.retry_link(attempt, 0 if link_lost else wait, tool, failed=failed)
    link_lost = bool(failed(r) and ssh_session.link_failure(r))
    return r


def run_cmd(cmd: list[str], retry: bool | str = True) -> subprocess.CompletedProcess[str]:
    """cmd's result; an ssh or scp is tried again as retried() says"""
    def attempt() -> subprocess.CompletedProcess[str]:
        return subprocess.run(cmd, capture_output=True, text=True)
    if cmd[0] not in ("ssh", "scp"):
        return attempt()
    return retried(cmd[0], attempt, retry)


def stop_if_link_lost(failed: list[str]) -> None:
    """Ends the deploy when the link is gone: each step left would wait and fail in turn"""
    if link_lost:
        print(f"[-] Deployment incomplete: the link to the remote is gone ({', '.join(failed) or 'no item'} failed).")
        print("    remote_ui was NOT restarted. Check the USB connection and run the deployment again: it "
              "uploads only what still differs.")
        sys.exit(1)


def get_file_md5(path: pathlib.Path) -> str:
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest().lower()


# Results of deploy_file_if_changed()
UNCHANGED, INSTALLED, FAILED = "unchanged", "installed", "failed"


def deploy_file_if_changed(src: pathlib.Path, remote_path: str, target: str, scp_opts: list[str], ssh_opts: list[str], remote_hashes: dict[str, str], perm: str = "755") -> str:
    if not src.is_file():
        return UNCHANGED
    local_md5 = get_file_md5(src)
    remote_md5 = remote_hashes.get(remote_path)
    if remote_md5 and remote_md5 == local_md5:
        print(f"    -> {src.name} (MD5 match: {local_md5} - skipped)")
        return UNCHANGED
    print(f"    -> Uploading {src.name} (local: {local_md5} != remote: {remote_md5 or 'missing'})...")
    tmp_path = f"{remote_path}.new"
    res = run_cmd(["scp"] + scp_opts + [str(src), f"{target}:{tmp_path}"])
    if res.returncode != 0:
        print(f"[-] Failed uploading {src.name}: {res.stderr.strip()}")
        return FAILED
    # Move it into place and read back what is installed under the final name. Safe to repeat (run_cmd
    # tries it again when the link drops): a .new already moved is not looked for again, the checksum
    # tells whether the file is in place.
    res = run_cmd(["ssh"] + ssh_opts + [target, f"{{ [ ! -e {tmp_path} ] || {{ chmod {perm} {tmp_path} && mv -f {tmp_path} {remote_path}; }}; }} && md5sum {remote_path}"])
    installed = res.stdout.split()[0].lower() if res.returncode == 0 and res.stdout.split() else ""
    if installed != local_md5:
        print(f"[-] Failed installing {src.name} as {remote_path} (MD5 after install: {installed or 'none'}): {res.stderr.strip()}")
        return FAILED
    return INSTALLED


def kb(n: int) -> int:
    return (n + 1023) // 1024


def theme_dirs() -> list[pathlib.Path]:
    if STOCK_ONLY:
        return []   # no remote_ui to show them
    if not THEMES_DIR.is_dir():
        return []
    return sorted(p for p in THEMES_DIR.iterdir() if (p / "theme.json").is_file())


def _theme_member(info: tarfile.TarInfo) -> tarfile.TarInfo:
    """Use stable owner and permissions on every host, within USTAR's numeric limits."""
    info.uid = info.gid = 0
    info.uname = info.gname = "root"
    info.mode = 0o755 if info.isdir() else 0o644
    return info


def probe_archive() -> bytes:
    """A one-file archive that a working tar lists as ready_to_go"""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as t:
        t.addfile(tarfile.TarInfo("ready_to_go"), io.BytesIO(b""))
    return buf.getvalue()


def create_theme_archive(theme: pathlib.Path) -> bytes:
    """Package a theme using the USTAR format supported by the remote BusyBox tar."""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        archive.add(theme, arcname=".", filter=_theme_member)
    return buf.getvalue()


def ready_to_go(target: str, ssh_opts: list[str], scp_opts: list[str], remote_hashes: dict[str, str],
                theme_archives: dict[pathlib.Path, bytes] | None = None) -> bool:
    """Checks, before anything on the remote changes, that the deployment can finish: the local
    files, theme archives, the remote's commands, a BusyBox with tar, and the space on /data."""
    problems: list[tuple[str, str]] = []  # what is wrong, what to do about it
    themes = theme_dirs()
    if theme_archives is not None:
        theme_archives.clear()

    for theme in themes:
        try:
            archive = create_theme_archive(theme)
        except (OSError, tarfile.TarError, ValueError) as e:
            problems.append((f"Could not create an archive for theme {theme.name}: {e}",
                             "Check that the theme files are readable and have paths supported by USTAR"))
        else:
            if theme_archives is not None:
                theme_archives[theme] = archive

    for f in REQUIRED_FILES:
        if not f.is_file():
            problems.append((f"{f} is missing", "Build it with ./build/compile_all.sh remote"))

    # The BusyBox whose tar unpacks the themes: the local one when it will replace /data/busybox,
    # run from RAM so the check changes nothing on /data
    local_bb = STOCK_BUSYBOX if STOCK_ONLY else BIN_DIR / "busybox"
    staged = local_bb.is_file() and remote_hashes.get("/data/busybox") != get_file_md5(local_bb)
    stage_failed = False
    if staged:
        try:
            # a new copy to /tmp each time: safe to repeat
            res = retried("ssh", lambda: ssh_hostkeys.stage_busybox(["ssh", *ssh_opts, target], local_bb,
                                                                   CHECK_BUSYBOX, timeout=120))
            if res.returncode != 0:
                stage_failed = True
                problems.append((f"Copying {local_bb.name} to the remote's /tmp failed: {res.stderr.decode(errors='replace').strip()}",
                                 "Check the USB connection and free space on /tmp"))
        except (OSError, subprocess.TimeoutExpired) as e:
            stage_failed = True
            problems.append((f"Copying {local_bb.name} to the remote's /tmp failed: {e}",
                             "Check the USB connection and free space on /tmp"))
    if staged and not stage_failed:
        bb = CHECK_BUSYBOX
    elif "/data/busybox" in remote_hashes or not staged:
        bb = "/data/busybox"
    else:
        bb = ""

    # tar lists the probe archive from stdin; df's output follows its marker line
    probe = (
        "export PATH=/data:$PATH; " +
        (f"chmod 755 {bb} 2>/dev/null; " if (staged and not stage_failed) else "") +
        "echo arch=$(uname -m); "
        f"for c in {' '.join(REMOTE_COMMANDS)}; do type $c >/dev/null 2>&1 || echo missing=$c; done; "
        + (f"[ -x {bb} ] && {bb} tar -t 2>/dev/null | grep -q ready_to_go && echo tar=ok; " if bb else "")
        + "echo df=; "
        + (f"{bb} df -k /data 2>/dev/null || " if bb else "")
        + "df -k /data 2>/dev/null"
    )
    try:
        # only reads (the /tmp copy goes after the answer): safe to repeat
        res = retried("ssh", lambda: subprocess.run(["ssh"] + ssh_opts + [target, probe], input=probe_archive(),
                                                    capture_output=True, timeout=30))
        if staged:   # also a part left by a failed copy
            retried("ssh", lambda: subprocess.run(["ssh"] + ssh_opts + [target, f"rm -f {CHECK_BUSYBOX}"],
                                                  capture_output=True, timeout=30))
    except (OSError, subprocess.TimeoutExpired) as e:
        problems.append((f"The check could not connect to the remote: {e}",
                         "Check the USB connection and SSH key, then run the deployment again"))
        print("[-] Not ready to go; nothing on the remote was changed:")
        for what, fix in problems:
            print(f"    - {what}")
            print(f"      Fix: {fix}")
        return False
    facts: dict[str, list[str]] = {}
    out = res.stdout.decode(errors="replace").splitlines()
    for i, line in enumerate(out):
        key, _, value = line.partition("=")
        if key == "df":
            facts["df"] = [" ".join(out[i + 1:])]
            break
        facts.setdefault(key.strip(), []).append(value.strip())

    arch = (facts.get("arch") or [""])[0]
    if res.returncode != 0 and not arch:
        problems.append((f"The check could not run on the remote: {res.stderr.decode(errors='replace').strip()}",
                         "Check the USB connection and SSH key, then run the deployment again"))
    elif not arch.startswith("arm"):
        problems.append((f"{target} is not a Harmony remote (uname -m: {arch or 'unknown'})",
                         "Pass the remote's address with --ip (the remote is 192.168.2.1 over USB)"))
    for c in facts.get("missing", []):
        hint = ("Install dropbear and its scp with remote/setup_remote.py" if c == "scp" else
                "The remote's firmware lacks a command the deployment uses; report this with the remote's model")
        problems.append((f"The remote has no {c} command", hint))
    if themes and "tar" not in facts and not stage_failed:
        if local_bb.is_file():
            problems.append((f"{local_bb} has no working tar applet; the themes cannot be unpacked",
                             "Rebuild it with ./build/build_busybox.sh arm"))
        else:
            problems.append(("The remote has no BusyBox with tar (stock BusyBox lacks it), and there is none to install",
                             "Build one with ./build/build_busybox.sh arm, which writes remote/bin/busybox"))

    # Each changed file and each theme is written beside the old copy before it replaces it
    need_kb = 0
    for f in DEPLOY_FILES:
        if f.is_file() and remote_hashes.get(f"/data/{remote_name(f)}") != get_file_md5(f):
            need_kb += kb(f.stat().st_size) + FLASH_SLACK_KB
    for theme in themes:
        need_kb += sum(kb(p.stat().st_size) for p in theme.rglob("*") if p.is_file()) + FLASH_SLACK_KB
    # "Filesystem 1K-blocks Used Available Use% Mounted on", then one row, which may wrap
    df = (facts.get("df") or [""])[0].split()
    avail_kb = int(df[-3]) if len(df) >= 10 and df[-3].isdigit() else None
    if avail_kb is None:
        if not stage_failed:
            problems.append(("The free space on the remote's /data cannot be measured (stock BusyBox lacks df)",
                             "Build BusyBox with ./build/build_busybox.sh arm, which writes remote/bin/busybox"))
    elif avail_kb < need_kb:
        problems.append((f"The remote's /data has {avail_kb} KB free and the deployment needs {need_kb} KB",
                         "Free space on /data, for example by removing themes from /data/themes that you do not use"))

    print("[*] Ready-to-go check:")
    print(f"    Remote: {arch or 'unknown'}, /data {avail_kb if avail_kb is not None else 'unknown'} KB free, "
          f"{need_kb} KB needed; themes: {len(themes)}, unpacked with {'the new ' if (staged and not stage_failed) else ''}/data/busybox tar")
    if not problems:
        print("[+] Ready to go")
        return True
    print("[-] Not ready to go; nothing on the remote was changed:")
    for what, fix in problems:
        print(f"    - {what}")
        print(f"      Fix: {fix}")
    return False


def theme_sync_command(name: str, themes: str = "/data/themes", tar: str = "/data/busybox tar") -> str:
    """The remote shell command that takes a theme's tar on stdin into themes/<name>: unpacked
    beside the old version (a dot name, which the theme list skips) and swapped in, as remote_ui
    may be drawing from it. A bundled theme the user removed (themes/.<name>.removed), or replaced
    with a package (a manifest.json without "bundled"), stays as it is and the command prints KEPT
    (docs/REMOTE_PLUGINS.md 2; remote_plugin.h RPLUGIN_OTA_THEME_SYNC_SH does the same over RF)."""
    d, tmp = f"{themes}/{name}", f"{themes}/.{name}.new"
    return (f"if [ -e {themes}/.{name}.removed ] || {{ [ -f {d}/manifest.json ] && "
            f"! grep -q '\"bundled\": *true' {d}/manifest.json; }}; then cat >/dev/null; echo KEPT; else "
            f"mkdir -p {themes} && rm -rf {tmp} && mkdir {tmp} && "
            f"{tar} -xf - -C {tmp} && "
            f"rm -rf {d} && mv {tmp} {d}; fi")


def main() -> None:
    parser = argparse.ArgumentParser(description="Deploy remote_ui and recovery scripts to a Harmony remote")
    parser.add_argument("--ip", default="192.168.2.1", help="Remote IP address (default 192.168.2.1)")
    parser.add_argument("--user", default="root", help="SSH username (default root)")
    parser.add_argument("--key", type=pathlib.Path, help="SSH private key path")
    parser.add_argument("--factory-reset", action="store_true",
                        help="Revert the Harmony remote to stock firmware with remote/factory_reset.sh (deletes its settings, logs and SSH access)")
    parser.add_argument("--reboot", action="store_true",
                        help="Reboot the remote instead of hot-restarting remote_ui (it also reboots when an old process still holds the watchdog)")
    parser.add_argument("--no-sync", action="store_true",
                        help="Skip forcing full configuration sync from Hub after deployment (default: False)")
    parser.add_argument("--check", action="store_true",
                        help="Run only the ready-to-go check, which changes nothing on the remote")
    parser.add_argument("--no-screen", action="store_true",
                        help="Run remote_ui in no-screen mode (for remotes with a broken screen)")
    ssh_hostkeys.add_reset_option(parser, "the remote", "192.168.2.1")
    args = parser.parse_args()
    # Before any USB or device work: a stop here leaves the device untouched
    ssh_hostkeys.require_known_hosts()
    if args.reset_host_key:
        ssh_hostkeys.reset_host(args.ip)

    if not args.factory_reset:
        wrong = wrong_arch_files()
        if wrong:
            print(f"[-] Not built for the remote (ARM): {', '.join(wrong)}. Nothing was changed.")
            sys.exit(1)

    target = f"{args.user}@{args.ip}"
    # The keepalive ends a command within 15 s if the remote resets, rather than waiting forever
    ssh_opts = ["-o", "BatchMode=yes", *ssh_hostkeys.ssh_options(args.ip), "-o", "LogLevel=ERROR",
                "-o", "ConnectTimeout=8", "-o", "ServerAliveInterval=5", "-o", "ServerAliveCountMax=3"]
    key = args.key if args.key and args.key.is_file() else default_ssh_key()
    if key:
        ssh_opts.extend(["-i", str(key)])

    print("=" * 60)
    print("  Harmony Remote Custom Runtime Deployment")
    print(f"  Target: {target}")
    if args.factory_reset:
        print("  Mode: FACTORY RESET & STOCK RESTORATION")
    else:
        print("  Mode: Extended BusyBox & Remote Runtime")
    print("=" * 60)

    # 1. Test SSH connectivity
    print("[*] Testing SSH connection...")
    probe = run_cmd(["ssh"] + ssh_opts + [target, "uname -a"], retry="first")
    if probe.returncode != 0:
        if not ssh_hostkeys.report_failure(probe.stderr, args.ip):
            print(f"[-] Cannot connect to {target} over SSH: {probe.stderr.strip()}")
            print("    Verify USB cable is connected and PC interface has an address in 192.168.2.0/24.")
            if sys.platform == "win32":
                print("    Windows makes a new adapter for each remote: run (elevated)")
                print("        powershell -ExecutionPolicy Bypass -File tools/setup_remote_driver.ps1")
                print("    It gives this adapter an address no other adapter has.")
        sys.exit(1)
    print(f"[+] Remote system online: {probe.stdout.strip()}")

    if not args.factory_reset:
        global DEPLOY_FILES, REQUIRED_FILES, STOCK_ONLY
        release = run_cmd(["ssh"] + ssh_opts + [target, "uname -r"]).stdout.strip()
        if not release:
            parts = probe.stdout.strip().split()
            if len(parts) >= 3:
                release = parts[2]
        if kernel_too_old(release, runtime_platform()):
            # remote_ui and remote_sync of this build would not run: install what the switch to
            # the Linux 6.18 system needs (SSH tools, scripts, a BusyBox for this kernel)
            if not STOCK_BUSYBOX.is_file():
                print(f"[-] The remote runs kernel {release}, and this runtime (platform "
                      f"{runtime_platform() or 'unknown'}) needs the Linux 6.18 system. {STOCK_BUSYBOX} is "
                      "missing (TOOLCHAIN_VER=2017.05 ./build/build_busybox.sh arm). Nothing was changed.")
                sys.exit(1)
            STOCK_ONLY = True
            skip = {"remote_ui", "remote_sync", "busybox", "remote_bidi_v1", "remote_fonts_v1.bin"}
            DEPLOY_FILES = [STOCK_BUSYBOX] + [f for f in DEPLOY_FILES if f.name not in skip]
            REQUIRED_FILES = [STOCK_BUSYBOX]
            print(f"[!] The remote runs the stock kernel {release}: this runtime is built for the Linux 6.18 "
                  "system (64-bit time) and cannot run there. Installing the SSH tools, the scripts and a "
                  "BusyBox for this kernel only (no remote_ui, remote_sync or themes).")

    if args.factory_reset:
        print("\n" + "!" * 60)
        print("  WARNING: REVERTING REMOTE TO FACTORY STOCK")
        print("!" * 60)
        conf = input("Type 'RESET' to confirm reverting the remote to stock: ").strip()
        if conf != "RESET":
            print("[-] Confirmation mismatch. Aborting reset.")
            sys.exit(1)
        print("[*] Performing stock revert (factory_reset.sh)...")
        # The remote's one reset script (the same that Settings > Factory Reset runs), sent on the
        # standard input of ONE login that saves it, runs it without its own reboot and then
        # reboots: the script deletes the SSH keys, so a second login would be refused. Run with
        # HUP and PIPE ignored and its output in a file, so a cut login does not stop it half way
        reset_script = SCRIPT_DIR / "factory_reset.sh"
        if not reset_script.is_file() or reset_script.stat().st_size == 0:
            print(f"[-] {reset_script} is missing or empty; nothing on the remote was changed.")
            sys.exit(1)
        data = reset_script.read_bytes()
        # the script runs only when it arrived complete (MD5 checked on the remote)
        login_cmd = ("rm -f /tmp/factory_reset.log; cat > /tmp/factory_reset.sh; "
                     f"if [ \"$(md5sum < /tmp/factory_reset.sh | cut -c1-32)\" != {hashlib.md5(data).hexdigest()} ]; then "
                     "echo '[-] The reset script did not arrive complete; nothing was changed.'; exit 1; fi; "
                     "(trap '' HUP PIPE; sh /tmp/factory_reset.sh --confirm --no-reboot > /tmp/factory_reset.log 2>&1 && "
                     "echo factory-reset-steps-done >> /tmp/factory_reset.log && "
                     "{ (sleep 1; reboot -f) </dev/null >/dev/null 2>&1 & }); "
                     "cat /tmp/factory_reset.log; grep -q '^factory-reset-steps-done$' /tmp/factory_reset.log")
        try:
            res = ssh_hostkeys.run_with_input(["ssh", *ssh_opts, target, login_cmd], data, timeout=120)
        except subprocess.TimeoutExpired as e:
            err = (e.stderr or b"").decode(errors="replace").strip()
            suffix = f": {err}" if err else ""
            print(f"[-] The factory reset timed out after {e.timeout}s{suffix}")
            print(f"    No answer within {e.timeout}s; the tool stopped waiting. The reset may still have finished: the remote then reboots by itself.")
            print("    If it does not come back with the stock firmware and SSH refuses the key, power-cycle it.")
            sys.exit(1)
        out = res.stdout.decode(errors="replace")
        for line in out.splitlines():
            if line.strip() and line.strip() != "factory-reset-steps-done":
                print(line)
        if "factory-reset-steps-done" not in out.split():
            # with the mark the reset is done, whatever the exit code (the reboot may cut it)
            print(f"[-] The factory reset was not confirmed (exit code {res.returncode}): {res.stderr.decode(errors='replace').strip()}")
            if res.returncode == 255:
                print("    The connection was lost. The reset may still have finished: the remote then reboots by itself.")
                print("    If it does not come back with the stock firmware and SSH refuses the key, power-cycle it.")
            else:
                print("    The remote was not rebooted. Run it again; if SSH refuses the key (the reset got as far as")
                print("    removing it), power-cycle the remote.")
            sys.exit(1)
        print("[+] The remote is rebooting into official Logitech firmware.")
        sys.exit(0)

    # Query remote MD5 hashes, then check that the deployment can finish before changing anything
    print("[*] Querying remote checksums (md5sum)...")
    remote_hashes = {}
    md5_res = run_cmd(["ssh"] + ssh_opts + [target, "md5sum /data/remote_bidi_v1 /data/remote_fonts_v1.bin /data/remote_ui /data/remote_sync /data/init.sh /data/remote_watchdog.sh /data/safe_reboot.sh /data/factory_reset.sh /data/dropbear /data/dropbearkey /data/scp /data/mknod /data/busybox /etc/init.d/rcS.local 2>/dev/null || true"])
    if md5_res.returncode == 0 and md5_res.stdout:
        for line in md5_res.stdout.strip().splitlines():
            parts = line.strip().split()
            if len(parts) >= 2:
                remote_hashes[parts[1].strip()] = parts[0].strip().lower()

    scp_opts = [*ssh_hostkeys.scp_legacy_options(), *ssh_opts]
    theme_archives: dict[pathlib.Path, bytes] = {}
    if not ready_to_go(target, ssh_opts, scp_opts, remote_hashes, theme_archives):
        sys.exit(1)
    if args.check:
        sys.exit(0)

    # Preserve stock rcS.local backup before installing (ensure not corrupted/custom)
    run_cmd(["ssh"] + ssh_opts + [target, "mkdir -p /data/stock_backup; if [ -f /etc/init.d/rcS.local ] && [ ! -f /data/stock_backup/rcS.local.orig ]; then if ! grep -q 'codex' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'elite' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'remote_' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'usbeth' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'dropbear' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'exit 0' /etc/init.d/rcS.local 2>/dev/null; then cp -f /etc/init.d/rcS.local /data/stock_backup/rcS.local.orig; fi; fi"])

    # 1. remote_ui keeps running while files are uploaded. It feeds the hardware watchdog, whose
    # heartbeat is 10 s and which cannot be stopped once armed, so stopping remote_ui for longer
    # than that resets the remote, possibly while it is writing flash. Each file is uploaded
    # beside the old one and moved into place, which is safe for a running binary, and the
    # remote reboots into the new files at the end.

    # One-way migration: move old configs (Hub config, then settings such as usbeth) and remove old codex binaries
    migration_cmd = (
        MIGRATE_LEGACY_SH + "; "
        "if [ -f /data/codex_elite_config.json ] && [ ! -f /data/remote_rf_config.json ]; then mv /data/codex_elite_config.json /data/remote_rf_config.json 2>/dev/null || true; fi; "
        "if [ -f /data/codex_elite.conf ] && [ ! -f /data/remote_settings.conf ]; then mv /data/codex_elite.conf /data/remote_settings.conf 2>/dev/null || true; fi; "
        "if [ -f /data/remote_ui.conf ] && [ ! -f /data/remote_settings.conf ]; then mv /data/remote_ui.conf /data/remote_settings.conf 2>/dev/null || true; fi; "
        "rm -f /data/codex_elite /data/codex_elite.new /data/codex_sync /data/codex_watchdog.sh /data/codex_elite.conf /data/codex_elite_config.json /data/remote_ui.conf /data/resources/ActivityList.json /tmp/codex_elite.log /data/codex_crash.log 2>/dev/null || true"
    )
    run_cmd(["ssh"] + ssh_opts + [target, migration_cmd])

    # 3. Upload binaries and scripts (only when MD5 differs)
    print("[*] Syncing binaries and scripts to /data/ (MD5 check)...")
    failed: list[str] = []
    for src in DEPLOY_FILES:
        if deploy_file_if_changed(src, f"/data/{remote_name(src)}", target, scp_opts, ssh_opts, remote_hashes, perm="644" if src.name == "remote_fonts_v1.bin" else "755") == FAILED:
            failed.append(src.name)
            stop_if_link_lost(failed)
            if src.name in ("remote_bidi_v1", "remote_fonts_v1.bin"):
                print("[-] USB text support install failed; stopping before remote_ui is replaced.")
                sys.exit(1)
        if remote_name(src) == "busybox" and theme_dirs():
            # The check found a working tar; stop here, before any other file changes, if the upload lost it
            ok = retried("ssh", lambda: subprocess.run(["ssh"] + ssh_opts + [target, "/data/busybox tar -t 2>/dev/null | grep -q ready_to_go && echo ok"],
                                                       input=probe_archive(), capture_output=True))
            if ok.stdout.strip() != b"ok":
                stop_if_link_lost(failed or ["the tar check"])
                print("[-] /data/busybox has no working tar after the upload; stopping before the other files change.")
                sys.exit(1)

    # Theme packages: each built-in theme replaces its older version; other themes stay. Each is
    # unpacked beside the old one and swapped in, since remote_ui may be drawing from it.
    for theme in theme_dirs():
        print(f"[*] Syncing theme /data/themes/{theme.name}...")
        try:
            archive = theme_archives.get(theme)
            if archive is None:
                archive = create_theme_archive(theme)
        except (OSError, tarfile.TarError, ValueError) as e:
            print(f"[-] Failed creating archive for theme {theme.name}: {e}")
            failed.append(f"theme {theme.name}")
            continue
        try:
            # unpacked into a fresh folder each time: safe to repeat
            res = retried("ssh", lambda: ssh_hostkeys.run_with_input(
                ["ssh", *ssh_opts, target, theme_sync_command(theme.name)],
                archive,
                timeout=300,
            ))
        except subprocess.TimeoutExpired as e:
            print(f"[-] Failed syncing theme {theme.name}: timed out after {e.timeout}s")
            failed.append(f"theme {theme.name}")
            continue
        if res.returncode != 0:
            print(f"[-] Failed syncing theme {theme.name}: {res.stderr.decode(errors='replace').strip()}")
            failed.append(f"theme {theme.name}")
            stop_if_link_lost(failed)
        elif b"KEPT" in (res.stdout or b""):
            print(f"    -> kept: removed on the remote, or replaced with a theme package")

    # 4. Upload recovery boot script (only when MD5 differs)
    if RCS_LOCAL_FILE.is_file():
        print("[*] Syncing /etc/init.d/rcS.local (MD5 check)...")
        if deploy_file_if_changed(RCS_LOCAL_FILE, "/etc/init.d/rcS.local", target, scp_opts, ssh_opts, remote_hashes, perm="755") == FAILED:
            failed.append("rcS.local")

    # Do not restart on a partial install: the running remote_ui keeps the remote working and
    # feeds the watchdog; a second run uploads only what still differs
    if failed:
        print(f"[-] Deployment incomplete, {len(failed)} item(s) failed: {', '.join(failed)}")
        print("    remote_ui was NOT restarted. Fix the cause (USB link, free space on /data) and run the deployment again.")
        sys.exit(1)

    # The static remote_ui an RF update with a shared-library build keeps as /data/remote_ui.static
    # (init.sh starts it where the C library is missing) is not needed next to a static
    # remote_ui, and an older one there would be started in its place
    if any(remote_name(f) == "remote_ui" for f in DEPLOY_FILES):
        run_cmd(["ssh"] + ssh_opts + [target, "rm -f /data/remote_ui.static 2>/dev/null || true"])

    # 5. Set permissions and finalize
    print("[*] Verifying permissions and flushing NAND flash buffers...")
    # Stock-only: the stock programs' modes stay as they are. rcS.local makes them executable at a
    # stock boot without a compatible remote_ui; a remote that runs an older remote_ui keeps them off.
    stock_neuter = (
        "" if STOCK_ONLY else
        "chmod -x /usr/bin/watchdog /usr/bin/usbhid /usr/bin/hal /opt/luaworks/luaworks /opt/luadraws/luadraws 2>/dev/null || true; "
    )
    pf_val = runtime_platform() or "v4-time64"
    pf_cmd = "" if STOCK_ONLY else f"printf '%s\\n' '{pf_val}' > /data/platform 2>/dev/null || true; "
    post = (
        "sed -i 's/\r$//' /etc/init.d/rcS.local /data/*.sh 2>/dev/null || true; "
        "chmod 755 /data/remote_* /data/init.sh /data/safe_reboot.sh /data/dropbear* /data/scp /etc/init.d/rcS.local 2>/dev/null || true; "
        + stock_neuter
        + pf_cmd
        + "[ -e /data/sync ] || ln -sf /data/remote_sync /data/sync 2>/dev/null || true; "
        "[ -e /usr/bin/sync ] || ln -sf /data/remote_sync /usr/bin/sync 2>/dev/null || true; "
        "[ -L /usr/sbin/dropbear ] || ln -sf /data/dropbear /usr/sbin/dropbear 2>/dev/null || true; "
        "rm -f /cache/crashlog-*.json 2>/dev/null || true; "
        "/data/remote_sync 2>/dev/null || sync 2>/dev/null || true"
    )
    final_res = run_cmd(["ssh"] + ssh_opts + [target, post])
    if final_res.returncode != 0:
        print("[-] Could not finalize permissions and platform; runtime was NOT restarted. Run deployment again.")
        sys.exit(1)
    if final_res.stdout.strip():
        print(f"    {final_res.stdout.strip()}")

    if STOCK_ONLY:
        # the runtime that runs now (stock UI, or an older remote_ui) stays: no restart
        print("[+] Ready for the switch: run python tools/install_remote_kernel6.py, then this tool again "
              "for remote_ui (docs/FIRST_INSTALL_REMOTE.md).")
        print("    If the remote shows no UI now, restart it: the stock UI starts at the next boot.")
        return

    if args.no_screen:
        print(f"[*] Configuring No-Screen mode in {SETTINGS_CONF}...")
        if run_cmd(["ssh"] + ssh_opts + [target, NO_SCREEN_CMD]).returncode != 0:
            print(f"[-] Could not write no_screen=1 to {SETTINGS_CONF}; remote_ui was NOT restarted. Run the deployment again.")
            sys.exit(1)

    if not args.no_sync:
        print("[*] Requesting automatic Hub config sync after startup (touch /data/force_sync)...")
        run_cmd(["ssh"] + ssh_opts + [target, "touch /data/force_sync 2>/dev/null || true"])

    # A first kernel migration holds the old runtime off: its stock sysfs paths
    # make it stop USB and SSH on 6.18. The uploads above were all verified, so
    # this boot and later boots may now use the new UI. Keep an owner's no-ui
    # marker separate and untouched.
    release_hold = run_cmd(["ssh"] + ssh_opts + [target,
        "rm -f /mnt/data/kernel6/ui-upgrade-pending && sync"])
    if release_hold.returncode != 0:
        print("[-] Could not release the kernel migration UI hold; runtime was NOT restarted. Run deployment again.")
        sys.exit(1)

    # The new files are in place and flushed while remote_ui still feeds the hardware watchdog
    # (DaVinci: 10 s on the stock kernel, 60 s on 6.18; cannot be stopped once armed). Stop the runtime and start the new one in one
    # short command, so the watchdog goes unfed for a few seconds only. An remote_ui that opened
    # /dev/watchdog without O_CLOEXEC let dropbear inherit it: if anything still holds it after
    # the stop, a restarted remote_ui cannot open it and the board would reset a few seconds
    # later, so reboot cleanly instead.
    stop_cmd = (
        # killall watchdog: the BusyBox feeder rcS starts on 6.18 while no remote_ui runs
        "if [ -x /data/init.sh ]; then /data/init.sh stop 2>/dev/null || true; killall -9 watchdog 2>/dev/null || true; "
        "else killall -9 remote_watchdog.sh elite_watchdog.sh codex_watchdog.sh remote_ui elite_ui codex_elite hal luaworks luadraws lua luajit luajit-2.0.0-beta10 watchdog usbhid 2>/dev/null || true; fi; "
        "sleep 1; "
    )
    restart = (
        "WDT_HELD=0; for p in /proc/[0-9]*; do ls -l $p/fd 2>/dev/null | grep -q watchdog && WDT_HELD=1; done; "
        + ("REBOOT=1; " if args.reboot else "REBOOT=$WDT_HELD; ")
        + "if [ $REBOOT = 1 ]; then echo REBOOTING; "
        "if /bin/sh -c true 2>/dev/null; then (/data/safe_reboot.sh >/dev/null 2>&1 &); else echo '[-] CRITICAL: /bin/sh verification failed. Not rebooting!'; fi; "
        "else echo RESTARTING; rm -f /tmp/remote_stop /tmp/elite_stop 2>/dev/null || true; (/data/init.sh start >/dev/null 2>&1 &); fi"
    )
    print("[*] Restarting the remote runtime (watchdog-aware)...")
    # not again once it may have run: a second stop and start of a runtime that the first already
    # restarted. A connection that never opened sent nothing, so that one is tried again.
    res = run_cmd(["ssh"] + ssh_opts + [target, stop_cmd + restart], retry="connect")
    out = res.stdout.strip()
    for line in out.splitlines():
        if line not in ("REBOOTING", "RESTARTING"):
            print(f"    {line}")
    print()
    if "CRITICAL" in out:
        print(f"[-] Reboot aborted: {(res.stdout + res.stderr).strip()}")
        sys.exit(1)
    if "REBOOTING" in out:
        if args.reboot:
            print("[+] Deployment complete! The remote is rebooting safely.")
        else:
            print("[+] Deployment complete! The watchdog was still held by an old process, so the remote is rebooting safely instead of hot-restarting.")
    elif "RESTARTING" in out:
        print("[+] Deployment complete! remote_ui hot-restarted (no reboot).")
    else:
        print(f"[-] Restart step did not report back (exit {res.returncode}): {res.stderr.strip()}")
        sys.exit(1)


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    main()
