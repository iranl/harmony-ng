#!/usr/bin/env python3
"""Host tools check SSH host keys (tools/ssh_hostkeys.py).

Every host tool that runs ssh or scp records a device's key on first contact
(StrictHostKeyChecking=accept-new) in one project known_hosts file and refuses a changed
key. --reset-host-key forgets the recorded key of the target. A changed key gives a message
that names the option. The remotes' USB address (192.168.2.1) is the exception: its keys are
in a second file, and a changed key there is replaced, with a log line (every remote answers
there with its own key). setup_remote.py also forgets the remote's key when it installs SSH.

The tools run with a fake ssh first in PATH (no network); the known_hosts file is a private
temporary file ($HARMONY_KNOWN_HOSTS), never the user's.
"""

from __future__ import annotations

import base64
import contextlib
import hashlib
import hmac
import importlib.util
import io
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))

import ssh_hostkeys  # noqa: E402

# Every host tool that runs ssh or scp
TOOLS = ["build/deploy_hub.py", "remote/deploy_remote.py", "remote/setup_remote.py", "tools/backup_hub.py",
         "tools/capture_remote_fb.py", "tools/install_kernel6.py", "tools/factory_reset.py",
         "tools/restore_stock.py", "tools/root_hub_lan.py", "tools/root_hub_usb.py",
         "tools/remote_plugin.py"]
# tools/sync_remote_to_hub.py is removed by another change (#220, legacy leftovers): not covered here
# tools/rollback_kernel6.py runs ssh only through install_kernel6.Hub (the options are there)
# tools/ssh_hostkeys.py is the helper: its probe of the remote address is built from the same options
# tools/ssh_session.py and tools/link_speed.py run the ssh command line their caller gives (with the options)
# tools/diagnose.py connects through install_kernel6.Hub; the ssh it runs itself is only `ssh -V`
NOT_COVERED = {"tools/sync_remote_to_hub.py", "tools/rollback_kernel6.py", "tools/ssh_hostkeys.py",
               "tools/ssh_session.py", "tools/link_speed.py", "tools/diagnose.py"}

# What OpenSSH prints when the recorded key differs (BatchMode, StrictHostKeyChecking=accept-new)
CHANGED_BANNER = """@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@
@    WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED!     @
@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@
Host key for 192.168.1.20 has changed and you have requested strict checking.
Host key verification failed.
"""

FAKE_SSH = """#!/bin/sh
printf '%s\\n' "$*" >> "$FAKE_DIR/log"
case "$FAKE_MODE" in
  changed) cat "$FAKE_DIR/banner" >&2; exit 255 ;;
  # Another device: the key differs while one of $FAKE_HOST is recorded in $FAKE_KH
  recorded) if grep -q "^$FAKE_HOST " "$FAKE_KH" 2>/dev/null; then cat "$FAKE_DIR/banner" >&2; exit 255; fi
            echo "ssh: connect to host device port 22: Connection refused" >&2; exit 255 ;;
  *) echo "ssh: connect to host device port 22: Connection refused" >&2; exit 255 ;;
esac
"""

KEY = "AAAAC3NzaC1lZDI1NTE5AAAAIOTESTKEYxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"

WINDOWS = sys.platform == "win32"
IS_ROOT = hasattr(os, "geteuid") and os.geteuid() == 0
ROOT_WRITES = "root can write anywhere"
# The host tools also run on Windows (docs/FIRST_INSTALL_*.md); what Windows cannot do:
NO_FOLDER_MODES = "Windows ignores the mode bits of a folder (NTFS), so a folder cannot be made read-only"
NO_WRITE_ONLY = "Windows has no write-only file: chmod only sets or clears the read-only attribute"
NO_FAKE_SSH = ("the tools start ssh and scp by name, and Windows then starts only an .exe (CreateProcess adds "
               ".exe, never .cmd), so a fake ssh script cannot take the place of ssh.exe")


def remotes_file(kh: pathlib.Path) -> pathlib.Path:
    return kh.with_name(kh.name + "_remotes")


def used_known_hosts(call: str) -> str:
    """The UserKnownHostsFile of a logged fake ssh call (no spaces in the test paths)."""
    return re.search(r"UserKnownHostsFile=(\S+)", call).group(1)


def kh_option(path: pathlib.Path) -> str:
    """The UserKnownHostsFile option the tools must pass for path: with forward slashes on Windows,
    in double quotes when it contains whitespace."""
    text = path.as_posix() if WINDOWS else str(path)
    if any(c.isspace() for c in text):
        text = f'"{text}"'
    return f"UserKnownHostsFile={text}"


def locked_folder(test: unittest.TestCase, path: pathlib.Path) -> pathlib.Path:
    """A folder the known_hosts check cannot write in: mode 0555 on POSIX. Windows ignores the
    mode of a folder, so there it is a plain file: nothing can be made under it either."""
    if WINDOWS:
        path.write_text("")
    else:
        path.mkdir()
        path.chmod(0o555)
        test.addCleanup(lambda: path.exists() and path.chmod(0o755))
    return path


def symlink_or_skip(test: unittest.TestCase, link: pathlib.Path, target: pathlib.Path) -> None:
    try:
        link.symlink_to(target)
    except OSError as e:
        if WINDOWS:
            test.skipTest(f"this Windows account cannot make symbolic links (Developer Mode or an "
                          f"administrator is needed): {e}")
        raise


def hashed_name(name: str, salt: bytes = b"0123456789abcdefghij") -> str:
    mac = hmac.new(salt, name.encode(), hashlib.sha1).digest()
    return f"|1|{base64.b64encode(salt).decode()}|{base64.b64encode(mac).decode()}"


class ScpLegacyOptionsTests(unittest.TestCase):
    def setUp(self):
        ssh_hostkeys.scp_legacy_options.cache_clear()
        self.addCleanup(ssh_hostkeys.scp_legacy_options.cache_clear)

    def test_old_apple_openssh(self):
        result = subprocess.CompletedProcess(["scp", "-O"], 1, "",
            "/usr/bin/scp: illegal option -- O\nusage: scp [-346ABCpqrTv]\n")
        with mock.patch.object(ssh_hostkeys.subprocess, "run", return_value=result) as run:
            self.assertEqual(ssh_hostkeys.scp_legacy_options(), ())
            self.assertEqual(ssh_hostkeys.scp_legacy_options(), ())
        run.assert_called_once()
        self.assertEqual(run.call_args.args[0], ["scp", "-O"])
        self.assertEqual(run.call_args.kwargs["stdin"], subprocess.DEVNULL)
        self.assertEqual(run.call_args.kwargs["env"]["LC_ALL"], "C")
        self.assertEqual(run.call_args.kwargs["timeout"], 5)
        self.assertFalse(run.call_args.kwargs.get("shell", False))

    def test_modern_and_unrelated_errors_keep_legacy_flag(self):
        for message in ("usage: scp [-346ABCOpqRrsTv]", "unrecognized option -- other",
                        "scp: illegal option -- o", "Permission denied", ""):
            with self.subTest(message=message):
                ssh_hostkeys.scp_legacy_options.cache_clear()
                result = subprocess.CompletedProcess(["scp", "-O"], 1, "", message)
                with mock.patch.object(ssh_hostkeys.subprocess, "run", return_value=result):
                    self.assertEqual(ssh_hostkeys.scp_legacy_options(), ("-O",))

    def test_probe_failure_keeps_legacy_flag(self):
        for error in (FileNotFoundError(), subprocess.TimeoutExpired(["scp", "-O"], 5)):
            with self.subTest(error=error):
                ssh_hostkeys.scp_legacy_options.cache_clear()
                with mock.patch.object(ssh_hostkeys.subprocess, "run", side_effect=error):
                    self.assertEqual(ssh_hostkeys.scp_legacy_options(), ("-O",))


class HelperTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.kh = pathlib.Path(self.tmp.name) / "dir with space" / "known_hosts"
        env = mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(self.kh)})
        env.start()
        self.addCleanup(env.stop)
        probed = mock.patch.object(ssh_hostkeys, "_probed_remotes", set())
        probed.start()
        self.addCleanup(probed.stop)

    def tearDown(self):
        self.tmp.cleanup()

    def test_record_host_key_adds_a_missing_type_only(self):
        self.kh.parent.mkdir(parents=True)
        self.kh.write_bytes(b"other ssh-ed25519 AAAAx\n10.0.0.5 ssh-rsa AAAArsa")
        # The Ed25519 key goes next to the recorded RSA one (the file had no final newline)
        self.assertTrue(ssh_hostkeys.record_host_key("root@10.0.0.5", "ssh-ed25519 AAAAnew root@hub"))
        # A recorded key of that type is never replaced
        self.assertFalse(ssh_hostkeys.record_host_key("10.0.0.5", "ssh-ed25519 AAAAother"))
        self.assertFalse(ssh_hostkeys.record_host_key("10.0.0.5", "garbage"))
        self.assertEqual(self.kh.read_bytes(),
                         b"other ssh-ed25519 AAAAx\n10.0.0.5 ssh-rsa AAAArsa\n10.0.0.5 ssh-ed25519 AAAAnew\n")

    def test_options(self):
        opts = ssh_hostkeys.ssh_options("root@HarmonyHub.Local")
        self.assertIn("StrictHostKeyChecking=accept-new", opts)
        self.assertIn(kh_option(self.kh), opts)
        self.assertIn("HashKnownHosts=no", opts)
        # The key is recorded under the name the tool was given, in lower case
        self.assertIn("HostKeyAlias=harmonyhub.local", opts)
        self.assertIn("CheckHostIP=no", opts)
        self.assertTrue(self.kh.parent.is_dir(), "folder of the known_hosts file not created")
        self.assertEqual(ssh_hostkeys.format_ssh_path(pathlib.Path("/tmp/plain/key")), "/tmp/plain/key")
        self.assertEqual(ssh_hostkeys.format_ssh_path(pathlib.Path("/tmp/with space/key")), '"/tmp/with space/key"')

    @unittest.skipIf(IS_ROOT, ROOT_WRITES)
    def test_unwritable_file_stops_the_tool(self):
        locked = locked_folder(self, pathlib.Path(self.tmp.name) / "locked")
        for kh in (locked / "sub" / "known_hosts", locked / "known_hosts"):
            with self.subTest(file=str(kh)), mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(kh)}):
                with self.assertRaises(SystemExit) as cm:
                    ssh_hostkeys.ssh_options("192.168.1.20")
                self.assertIn(str(kh.parent), str(cm.exception.code))
                self.assertIn(ssh_hostkeys.KNOWN_HOSTS_ENV, str(cm.exception.code))
        # A file that exists but cannot be written
        ro = pathlib.Path(self.tmp.name) / "ro_known_hosts"
        ro.write_text("")
        ro.chmod(0o444)
        with mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(ro)}):
            with self.assertRaises(SystemExit) as cm:
                ssh_hostkeys.ssh_options("192.168.1.20")
            self.assertIn(str(ro), str(cm.exception.code))

    def test_openssh_reads_the_options(self):
        if not shutil.which("ssh"):
            self.skipTest("no ssh client")
        # A user ssh_config that names the host differently: the options still win
        conf = pathlib.Path(self.tmp.name) / "ssh_config"
        conf.write_text("Host myhub\n  HostName 192.168.1.20\n  Port 2222\n  CheckHostIP yes\n"
                        "  StrictHostKeyChecking no\n  UserKnownHostsFile /dev/null\n")
        # No input: Windows OpenSSH waits on an inherited pipe (a run over SSH hung there)
        res = subprocess.run(["ssh", "-G", "-F", str(conf), *ssh_hostkeys.ssh_options("MyHub"), "root@myhub"],
                             capture_output=True, text=True, stdin=subprocess.DEVNULL, timeout=60)
        self.assertEqual(res.returncode, 0, res.stderr)
        cfg = dict(line.split(" ", 1) for line in res.stdout.splitlines() if " " in line)
        self.assertEqual(cfg.get("stricthostkeychecking"), "accept-new")
        # The file the tools gave (ssh -G prints it without quotes; on Windows with forward slashes)
        self.assertEqual(pathlib.Path(cfg.get("userknownhostsfile", "")), self.kh)
        self.assertEqual(cfg.get("hostkeyalias"), "myhub")
        self.assertEqual(cfg.get("checkhostip"), "no")

    @unittest.skipIf(WINDOWS, NO_FOLDER_MODES)
    @unittest.skipIf(IS_ROOT, ROOT_WRITES)
    def test_writable_file_in_read_only_folder(self):
        # Writability is tried, not guessed: ssh can append to a writable file in a folder this
        # account cannot write, so no stop, and --reset-host-key rewrites such a file in place
        ro_dir = pathlib.Path(self.tmp.name) / "ro_dir"
        ro_dir.mkdir()
        (ro_dir / "known_hosts").write_text("")
        (ro_dir / "known_hosts_remotes").write_text("")
        ro_dir.chmod(0o555)
        self.addCleanup(lambda: ro_dir.exists() and ro_dir.chmod(0o755))
        with mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(ro_dir / "known_hosts")}):
            self.assertIn("StrictHostKeyChecking=accept-new", ssh_hostkeys.ssh_options("192.168.1.20"))
            (ro_dir / "known_hosts").write_bytes(b"192.168.1.20 ssh-ed25519 " + KEY.encode() + b"\r\n# keep\r\n")
            ssh_hostkeys.reset_host("192.168.1.20")
            self.assertEqual((ro_dir / "known_hosts").read_bytes(), b"# keep\r\n")

    def test_error_while_forgetting_is_a_clear_stop(self):
        # Any other error while forgetting: a clear stop, no traceback
        with self.assertRaises(SystemExit) as cm:
            with mock.patch.object(ssh_hostkeys, "forget_host", side_effect=PermissionError(13, "Permission denied")):
                ssh_hostkeys.reset_host("192.168.1.20")
        self.assertIn(ssh_hostkeys.RESET_OPTION, str(cm.exception.code))

    def test_link_into_missing_folder_stops(self):
        # A link to a file in a folder that does not exist: ssh could not write it
        base = pathlib.Path(self.tmp.name)
        link = base / "dangling_known_hosts"
        symlink_or_skip(self, link, base / "missing" / "known_hosts")
        with mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(link)}):
            with self.assertRaises(SystemExit) as cm:
                ssh_hostkeys.ssh_options("192.168.1.20")
            self.assertIn(str(link), str(cm.exception.code))

    def test_link_to_file_made_later_passes(self):
        # A link to a file not created yet, in a folder that exists: ssh would create it, so it passes
        base = pathlib.Path(self.tmp.name)
        made_later = base / "later"
        made_later.mkdir()
        link2 = base / "link_to_later"
        symlink_or_skip(self, link2, made_later / "known_hosts")
        with mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(link2)}):
            ssh_hostkeys.ssh_options("192.168.1.20")
        self.assertFalse((made_later / "known_hosts").exists(), "the check left the link target behind")

    @unittest.skipIf(WINDOWS, NO_WRITE_ONLY)
    @unittest.skipIf(IS_ROOT, ROOT_WRITES)
    def test_write_only_file_stops(self):
        # A file this account can write but not read: ssh could not check keys in it
        wo = pathlib.Path(self.tmp.name) / "write_only_known_hosts"
        wo.write_text("")
        wo.chmod(0o200)
        with mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(wo)}):
            with self.assertRaises(SystemExit):
                ssh_hostkeys.ssh_options("192.168.1.20")

    @unittest.skipUnless(hasattr(os, "mkfifo"), "no FIFOs here")
    def test_fifo_stops_without_hanging(self):
        fifo = pathlib.Path(self.tmp.name) / "fifo_known_hosts"
        os.mkfifo(fifo)
        with mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(fifo)}):
            with self.assertRaises(SystemExit) as cm:
                ssh_hostkeys.ssh_options("192.168.1.20")
            self.assertIn("not a regular file", str(cm.exception.code))

    def test_check_leaves_nothing_behind(self):
        fresh = pathlib.Path(self.tmp.name) / "fresh" / "known_hosts"
        with mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(fresh)}):
            ssh_hostkeys.ssh_options("192.168.1.20")
        self.assertEqual(list(fresh.parent.iterdir()), [])

    def test_forget_by_any_case(self):
        self.kh.parent.mkdir(parents=True)
        self.kh.write_text(f"localhost ssh-ed25519 {KEY}\nharmonyhub.local ssh-ed25519 {KEY}\n")
        self.assertEqual(ssh_hostkeys.forget_host("LocalHost"), 1)
        self.assertEqual(ssh_hostkeys.forget_host("root@HarmonyHub.LOCAL"), 1)
        self.assertEqual(self.kh.read_text(), "")

    def test_forget_keeps_bytes_and_line_ends(self):
        self.kh.parent.mkdir(parents=True)
        other = b"# caf\xe9 not utf-8\r\n10.0.0.10 ssh-ed25519 " + KEY.encode() + b"\r\n"
        self.kh.write_bytes(b"10.0.0.1 ssh-ed25519 " + KEY.encode() + b"\r\n" + other)
        self.assertEqual(ssh_hostkeys.forget_host("10.0.0.1"), 1)
        self.assertEqual(self.kh.read_bytes(), other)

    def test_forget_host(self):
        self.kh.parent.mkdir(parents=True)
        self.kh.write_text("\n".join([
            "# comment 10.0.0.1",
            f"10.0.0.1 ssh-ed25519 {KEY}",
            f"10.0.0.1 ssh-rsa {KEY}",
            f"192.168.1.20,10.0.0.1 ssh-ed25519 {KEY}",
            f"[10.0.0.1]:2222 ssh-ed25519 {KEY}",
            f"{hashed_name('10.0.0.1')} ssh-ed25519 {KEY}",
            f"{hashed_name('192.168.1.20')} ssh-ed25519 {KEY}",
            f"@revoked 10.0.0.1 ssh-ed25519 {KEY}",
            f"10.0.0.10 ssh-ed25519 {KEY}",
        ]) + "\n")
        self.assertEqual(ssh_hostkeys.forget_host("10.0.0.1"), 4)
        left = self.kh.read_text().splitlines()
        self.assertEqual(left, [
            "# comment 10.0.0.1",
            f"[10.0.0.1]:2222 ssh-ed25519 {KEY}",
            f"{hashed_name('192.168.1.20')} ssh-ed25519 {KEY}",
            f"@revoked 10.0.0.1 ssh-ed25519 {KEY}",
            f"10.0.0.10 ssh-ed25519 {KEY}",
        ])
        self.assertEqual(ssh_hostkeys.forget_host("10.0.0.1"), 0)

    def test_forget_without_file(self):
        self.assertEqual(ssh_hostkeys.forget_host("10.0.0.1"), 0)
        self.assertFalse(self.kh.exists())

    def test_failure_text(self):
        self.assertTrue(ssh_hostkeys.is_host_key_failure(CHANGED_BANNER))
        self.assertTrue(ssh_hostkeys.is_host_key_failure(CHANGED_BANNER.encode()))
        self.assertFalse(ssh_hostkeys.is_host_key_failure("ssh: connect to host x port 22: Connection refused"))
        self.assertFalse(ssh_hostkeys.is_host_key_failure(None))


class RemoteAddressKeys(unittest.TestCase):
    """The remotes' USB address: its own file, and a changed key replaced with a log line; every
    other address (the Hub's) stays strict. ssh is replaced by a fake subprocess.run here."""

    REMOTE = "192.168.2.1"
    HUB = "192.168.1.20"
    DENIED = "root@192.168.2.1: Permission denied (publickey).\n"
    REFUSED = "ssh: connect to host 192.168.2.1 port 22: Connection refused\n"

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.kh = pathlib.Path(self.tmp.name) / "kh" / "known_hosts"
        self.remotes = remotes_file(self.kh)
        self.kh.parent.mkdir()
        for patch in (mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(self.kh)}),
                      mock.patch.object(ssh_hostkeys, "_probed_remotes", set())):
            patch.start()
            self.addCleanup(patch.stop)
        self.probes: list[list[str]] = []

    def answer(self, returncode: int, stderr: str):
        def run(cmd, *a, **k):
            self.probes.append(list(cmd))
            return subprocess.CompletedProcess(cmd, returncode, "", stderr)
        return mock.patch.object(ssh_hostkeys.subprocess, "run", run)

    def options(self, host: str) -> tuple[list[str], str]:
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            opts = ssh_hostkeys.ssh_options(host)
        return opts, err.getvalue()

    def test_file_by_address(self):
        for host in ("192.168.2.1", "root@192.168.2.1", " 192.168.2.1 "):
            self.assertEqual(ssh_hostkeys.known_hosts_file(host), self.remotes, host)
        # Not a remote USB address: the Hub on USB (192.168.7.1), a neighbour, a name
        for host in ("192.168.7.1", "192.168.2.10", "192.168.2.11", "192.168.1.20", "harmonyhub.local", None):
            self.assertEqual(ssh_hostkeys.known_hosts_file(host), self.kh, host)
        with self.answer(255, self.REFUSED):
            self.assertIn(kh_option(self.remotes), self.options(self.REMOTE)[0])
            self.assertIn(kh_option(self.kh), self.options(self.HUB)[0])
        self.assertEqual(self.probes, [], "probed with no key recorded")

    def test_second_remote_replaces_the_key_with_a_log_line(self):
        self.remotes.write_text(f"{self.REMOTE} ssh-ed25519 {KEY}\n# kept\n")
        self.kh.write_text(f"{self.REMOTE} ssh-ed25519 {KEY}\n{self.HUB} ssh-ed25519 {KEY}\n")
        with self.answer(255, CHANGED_BANNER):
            opts, log = self.options("root@192.168.2.1")
            # Once per run: the next connections are not probed again
            self.options(self.REMOTE)
        self.assertEqual(len(self.probes), 1)
        self.assertEqual(self.remotes.read_text(), "# kept\n")
        self.assertIn("The SSH host key of the device at 192.168.2.1 changed (usually a different remote, "
                      "or the same one reinstalled)", log)
        self.assertIn(str(self.remotes), log)
        self.assertIn("StrictHostKeyChecking=accept-new", opts)
        # The main file is never touched for the remote address
        self.assertEqual(self.kh.read_text(), f"{self.REMOTE} ssh-ed25519 {KEY}\n{self.HUB} ssh-ed25519 {KEY}\n")

    def test_same_remote_keeps_the_key(self):
        self.remotes.write_text(f"{self.REMOTE} ssh-ed25519 {KEY}\n")
        for code, err in ((255, self.DENIED), (0, "")):
            with self.subTest(code=code), mock.patch.object(ssh_hostkeys, "_probed_remotes", set()), \
                    self.answer(code, err):
                self.probes.clear()
                _, log = self.options(self.REMOTE)
                self.options(self.REMOTE)
                self.assertEqual(len(self.probes), 1, "the probe of a current key is repeated")
                self.assertEqual(log, "")
                self.assertEqual(self.remotes.read_text(), f"{self.REMOTE} ssh-ed25519 {KEY}\n")

    def test_remote_not_answering_is_probed_again(self):
        self.remotes.write_text(f"{self.REMOTE} ssh-ed25519 {KEY}\n")
        with self.answer(255, self.REFUSED):
            self.options(self.REMOTE)
            self.options(self.REMOTE)
        self.assertEqual(len(self.probes), 2)
        self.assertEqual(self.remotes.read_text(), f"{self.REMOTE} ssh-ed25519 {KEY}\n")
        for error in (FileNotFoundError(2, "No such file", "ssh"), subprocess.TimeoutExpired(["ssh"], 20)):
            def fail(*a, _e=error, **k):
                raise _e
            with self.subTest(error=type(error).__name__), mock.patch.object(ssh_hostkeys.subprocess, "run", fail):
                self.assertFalse(ssh_hostkeys.refresh_remote_key(self.REMOTE))
        self.assertEqual(self.remotes.read_text(), f"{self.REMOTE} ssh-ed25519 {KEY}\n")

    def test_hub_address_stays_strict(self):
        self.kh.write_text(f"{self.HUB} ssh-ed25519 {KEY}\n192.168.7.1 ssh-ed25519 {KEY}\n")
        with self.answer(255, CHANGED_BANNER):
            for host in (self.HUB, "192.168.7.1"):
                opts, log = self.options(host)
                self.assertEqual(log, "")
                self.assertIn("StrictHostKeyChecking=accept-new", opts)
            self.assertFalse(ssh_hostkeys.refresh_remote_key(self.REMOTE), "nothing recorded: no probe")
        self.assertEqual(self.probes, [])
        self.assertEqual(self.kh.read_text(), f"{self.HUB} ssh-ed25519 {KEY}\n192.168.7.1 ssh-ed25519 {KEY}\n")

    def test_probe_command(self):
        cmd = ssh_hostkeys.probe_command("Root@192.168.2.1", 2222)
        # The first -o of an option wins: the probe never records a key
        self.assertLess(cmd.index("StrictHostKeyChecking=yes"), cmd.index("StrictHostKeyChecking=accept-new"))
        for opt in ("PreferredAuthentications=none", "BatchMode=yes", kh_option(self.remotes),
                    "HostKeyAlias=192.168.2.1"):
            self.assertIn(opt, cmd)
        self.assertEqual(cmd[cmd.index("-p") + 1], "2222")
        self.assertEqual(cmd[-2:], ["root@192.168.2.1", "true"])

    def test_forget_error_leaves_the_strict_stop(self):
        self.remotes.write_text(f"{self.REMOTE} ssh-ed25519 {KEY}\n")
        err = io.StringIO()
        with self.answer(255, CHANGED_BANNER), contextlib.redirect_stderr(err), \
                mock.patch.object(ssh_hostkeys, "forget_host", side_effect=PermissionError(13, "Permission denied")):
            self.assertFalse(ssh_hostkeys.refresh_remote_key(self.REMOTE))
            self.assertFalse(ssh_hostkeys.refresh_remote_key(self.REMOTE))
        self.assertEqual(len(self.probes), 2, "a failed replacement must not count as checked")
        self.assertIn("cannot be removed", err.getvalue())

    def test_corrupt_file(self):
        # Bytes that are not text, a line with no key, the remote's entry among them
        self.remotes.write_bytes(b"\xff\xfe garbage\n\n192.168.2.1\n@cert-authority * x\n"
                                 b"192.168.2.1 ssh-ed25519 " + KEY.encode() + b"\n")
        self.assertTrue(ssh_hostkeys.is_recorded(self.REMOTE))
        with self.answer(255, CHANGED_BANNER), contextlib.redirect_stderr(io.StringIO()):
            self.assertTrue(ssh_hostkeys.refresh_remote_key(self.REMOTE))
        # The bare name line counts as the host's too (as OpenSSH would skip it): both go
        self.assertEqual(self.remotes.read_bytes(), b"\xff\xfe garbage\n\n@cert-authority * x\n")
        self.remotes.write_bytes(b"\xff\xfe garbage\n")
        self.assertFalse(ssh_hostkeys.is_recorded(self.REMOTE))

    def test_missing_file(self):
        self.assertFalse(ssh_hostkeys.is_recorded(self.REMOTE))
        with self.answer(255, CHANGED_BANNER):
            self.assertFalse(ssh_hostkeys.refresh_remote_key(self.REMOTE))
        self.assertEqual(self.probes, [])
        self.assertFalse(self.remotes.exists(), "the check left a file behind")

    @unittest.skipIf(IS_ROOT, ROOT_WRITES)
    @unittest.skipIf(WINDOWS, NO_WRITE_ONLY)
    def test_unwritable_remotes_file_stops(self):
        # The main file is fine, the remotes' file is read-only: stop before any connection
        self.remotes.write_text("")
        self.remotes.chmod(0o444)
        with mock.patch.object(ssh_hostkeys, "_checked_files", set()), self.answer(255, CHANGED_BANNER):
            for host in (self.HUB, self.REMOTE):
                with self.subTest(host=host), self.assertRaises(SystemExit) as cm:
                    ssh_hostkeys.ssh_options(host)
                self.assertIn(str(self.remotes), str(cm.exception.code))
        self.assertEqual(self.probes, [])

    @unittest.skipIf(WINDOWS, NO_FOLDER_MODES)
    def test_folder_is_private(self):
        fresh = pathlib.Path(self.tmp.name) / "fresh" / "known_hosts"
        with mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(fresh)}), self.answer(0, ""):
            self.options(self.REMOTE)
        self.assertEqual(stat.S_IMODE(fresh.parent.stat().st_mode) & 0o077, 0)

    def test_reset_uses_the_remotes_file(self):
        self.remotes.write_text(f"{self.REMOTE} ssh-ed25519 {KEY}\n{self.HUB} ssh-ed25519 {KEY}\n")
        self.kh.write_text(f"{self.HUB} ssh-ed25519 {KEY}\n")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            ssh_hostkeys.reset_host("root@192.168.2.1")
        self.assertEqual(self.remotes.read_text(), f"{self.HUB} ssh-ed25519 {KEY}\n")
        self.assertEqual(self.kh.read_text(), f"{self.HUB} ssh-ed25519 {KEY}\n")
        self.assertIn(str(self.remotes), out.getvalue())
        self.assertIn(str(self.remotes), ssh_hostkeys.host_key_help(self.REMOTE))


class ToolSources(unittest.TestCase):
    def test_no_tool_turns_checking_off(self):
        for rel in TOOLS:
            text = (REPO_DIR / rel).read_text(encoding="utf-8")
            with self.subTest(tool=rel):
                self.assertNotIn("StrictHostKeyChecking=no", text)
                self.assertNotIn("UserKnownHostsFile=/dev/null", text)
                self.assertNotRegex(text, r'UserKnownHostsFile=" \+')
                self.assertIn("ssh_hostkeys.ssh_options(", text)
                self.assertIn("ssh_hostkeys.add_reset_option(", text)

    def test_every_ssh_tool_is_listed(self):
        found = set()
        for top in ("build", "remote", "tools", "scripts"):
            for path in sorted((REPO_DIR / top).rglob("*.py")):
                rel = path.relative_to(REPO_DIR).as_posix()
                if "/node_modules/" in rel or "/toolchains/" in rel:
                    continue
                text = path.read_text(encoding="utf-8", errors="replace")
                if re.search(r'\[\s*"(ssh|scp)"', text):
                    found.add(rel)
        self.assertEqual(found - set(TOOLS) - NOT_COVERED, set(), "a tool runs ssh without the shared host key options")

    def test_release_bundles_ship_the_helper(self):
        text = (REPO_DIR / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
        for staging in ("staging_hub/tools/", "staging_remote/tools/"):
            line = next(ln for ln in text.splitlines() if ln.rstrip().endswith(staging) and "cp -f" in ln)
            self.assertIn("tools/ssh_hostkeys.py", line, staging)


@unittest.skipIf(WINDOWS, NO_FAKE_SSH)
class ToolRuns(unittest.TestCase):
    """The tools against a fake ssh: options used, changed key reported, reset option."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.tmp.name)
        fake = self.base / "bin"
        fake.mkdir()
        for name in ("ssh", "scp"):
            (fake / name).write_text(FAKE_SSH)
            (fake / name).chmod(0o755)
        (self.base / "banner").write_text(CHANGED_BANNER)
        self.kh = self.base / "kh" / "known_hosts"
        self.env = dict(os.environ, PATH=f"{fake}{os.pathsep}{os.environ['PATH']}", FAKE_DIR=str(self.base),
                        HOME=str(self.base), SSH_KEY="", HUB_IP="",
                        **{ssh_hostkeys.KNOWN_HOSTS_ENV: str(self.kh)})

    def tearDown(self):
        self.tmp.cleanup()

    def run_tool(self, args, mode="changed"):
        env = dict(self.env, FAKE_MODE=mode)
        return subprocess.run([sys.executable] + args, capture_output=True, text=True, env=env, timeout=60,
                              cwd=str(self.base), stdin=subprocess.DEVNULL)

    def calls(self):
        log = self.base / "log"
        return log.read_text().splitlines() if log.exists() else []

    CASES = {
        "deploy_hub": (["build/deploy_hub.py", "192.168.1.20"], "192.168.1.20"),
        "backup_hub": (["tools/backup_hub.py", "192.168.1.20", "--backup-dir", "BASE/backups"], "192.168.1.20"),
        "factory_reset hub": (["tools/factory_reset.py", "--target", "hub", "--hub-ip", "192.168.1.20", "--force"],
                              "192.168.1.20"),
        "factory_reset remote": (["tools/factory_reset.py", "--target", "remote", "--force"], "192.168.2.1"),
        "restore_stock": (["tools/restore_stock.py", "--backup", "BASE/stock.tar", "--force", "--skip-usb-root",
                           "--hub-ip", "192.168.1.20", "--pubkey", "BASE/owner.pub"], "192.168.1.20"),
        "deploy_remote": (["remote/deploy_remote.py", "--check"], "192.168.2.1"),
        "capture_remote_fb": (["tools/capture_remote_fb.py", "-o", "BASE/shot.png"], "192.168.2.1"),
    }

    def prepare(self, args):
        out = []
        for a in args:
            a = a.replace("BASE", str(self.base))
            out.append(str(REPO_DIR / a) if a.endswith(".py") and not a.startswith(str(self.base)) else a)
        # restore_stock: a valid (small) backup archive and an owner key
        import tarfile
        with tarfile.open(self.base / "stock.tar", "w") as t:
            for name in ("cache/x", "data/resources/DeviceList.json"):
                info = tarfile.TarInfo(name)
                info.size = 0
                t.addfile(info, io.BytesIO(b""))
        (self.base / "owner.pub").write_text("ssh-ed25519 AAAAtest owner\n")
        (self.base / "owner").write_text("private\n")
        return out

    def test_changed_key_is_reported(self):
        for name, (args, host) in self.CASES.items():
            with self.subTest(tool=name):
                (self.base / "log").unlink(missing_ok=True)
                res = self.run_tool(self.prepare(args))
                text = res.stdout + res.stderr
                self.assertNotEqual(res.returncode, 0, text)
                self.assertIn(ssh_hostkeys.RESET_OPTION, text, f"{name} did not name the reset option:\n{text}")
                self.assertIn(f"SSH host key of {host}", text)
                calls = self.calls()
                self.assertTrue(calls, f"{name} ran no ssh")
                for c in calls:
                    self.assertIn("StrictHostKeyChecking=accept-new", c)
                    self.assertIn(f"HostKeyAlias={host}", c)
                    self.assertEqual(used_known_hosts(c), str(self.file_of(host)))

    def file_of(self, host: str) -> pathlib.Path:
        return remotes_file(self.kh) if host == "192.168.2.1" else self.kh

    def test_reset_option_forgets_the_target_only(self):
        for name, (args, host) in self.CASES.items():
            with self.subTest(tool=name):
                kh = self.file_of(host)
                kh.parent.mkdir(parents=True, exist_ok=True)
                kh.write_text(f"{host} ssh-ed25519 {KEY}\n192.168.9.9 ssh-ed25519 {KEY}\n")
                res = self.run_tool(self.prepare(args) + [ssh_hostkeys.RESET_OPTION], mode="down")
                left = kh.read_text()
                self.assertNotIn(f"{host} ssh", left, f"{name}: {res.stdout}{res.stderr}")
                self.assertIn("192.168.9.9 ssh", left)

    def test_other_remote_is_accepted_hub_is_not(self):
        """A key of the address recorded, another device there: the remote tools replace it (one
        probe, a log line, no stop on the key); the Hub tools stop on it and keep it."""
        for name, (args, host) in self.CASES.items():
            with self.subTest(tool=name):
                (self.base / "log").unlink(missing_ok=True)
                kh = self.file_of(host)
                kh.parent.mkdir(parents=True, exist_ok=True)
                kh.write_text(f"{host} ssh-ed25519 {KEY}\n192.168.9.9 ssh-ed25519 {KEY}\n")
                env = dict(self.env, FAKE_MODE="recorded", FAKE_HOST=host, FAKE_KH=str(kh))
                res = subprocess.run([sys.executable, *self.prepare(args)], capture_output=True, text=True,
                                     env=env, timeout=60, cwd=str(self.base), stdin=subprocess.DEVNULL)
                text = res.stdout + res.stderr
                calls = self.calls()
                if host == "192.168.2.1":
                    self.assertIn("The SSH host key of the device at 192.168.2.1 changed", text)
                    self.assertNotIn(ssh_hostkeys.RESET_OPTION, text)
                    self.assertEqual(kh.read_text(), f"192.168.9.9 ssh-ed25519 {KEY}\n")
                    self.assertIn("PreferredAuthentications=none", calls[0])
                    self.assertEqual(sum("PreferredAuthentications=none" in c for c in calls), 1, calls)
                else:
                    self.assertIn(ssh_hostkeys.RESET_OPTION, text)
                    self.assertNotIn("of the device at", text)
                    self.assertIn(f"{host} ssh-ed25519", kh.read_text())
                    self.assertFalse(any("PreferredAuthentications=none" in c for c in calls), calls)
                kh.unlink()

    def test_reset_with_other_case(self):
        self.kh.parent.mkdir(parents=True, exist_ok=True)
        self.kh.write_text(f"harmonyhub.local ssh-ed25519 {KEY}\n")
        self.run_tool([str(REPO_DIR / "build" / "deploy_hub.py"), "HarmonyHub.Local", ssh_hostkeys.RESET_OPTION],
                      mode="down")
        self.assertEqual(self.kh.read_text(), "")
        self.assertIn("HostKeyAlias=harmonyhub.local", self.calls()[0])

    @unittest.skipIf(IS_ROOT, ROOT_WRITES)
    def test_unwritable_known_hosts_stops_before_ssh(self):
        locked = locked_folder(self, self.base / "locked")
        env = dict(self.env, FAKE_MODE="down", **{ssh_hostkeys.KNOWN_HOSTS_ENV: str(locked / "kh" / "known_hosts")})
        res = subprocess.run([sys.executable, str(REPO_DIR / "build" / "deploy_hub.py"), "192.168.1.20"],
                             capture_output=True, text=True, env=env, timeout=60, cwd=str(self.base))
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("SSH host keys cannot be recorded", res.stderr)
        self.assertIn(ssh_hostkeys.KNOWN_HOSTS_ENV, res.stderr)
        self.assertEqual(self.calls(), [], "ssh ran although no key could be recorded")

    def test_unreachable_is_not_called_a_key_change(self):
        res = self.run_tool(self.prepare(self.CASES["deploy_hub"][0]), mode="down")
        self.assertNotEqual(res.returncode, 0)
        self.assertNotIn(ssh_hostkeys.RESET_OPTION, res.stdout + res.stderr)


SSHD = "/usr/sbin/sshd"
SSHD_PORTS = range(9281, 9300)  # this test group's port range


def free_port() -> int | None:
    """A port of SSHD_PORTS nothing listens on now, or None."""
    import socket
    for port in SSHD_PORTS:
        with socket.socket() as s:
            try:
                s.bind(("127.0.0.1", port))
            except OSError:
                continue
            return port
    return None


@unittest.skipUnless(os.path.isfile(SSHD) and shutil.which("ssh") and shutil.which("ssh-keygen")
                     and sys.platform != "win32", "needs OpenSSH sshd, ssh and ssh-keygen")
class RealOpenSsh(unittest.TestCase):
    """The options against a real OpenSSH server on 127.0.0.1 (no network): the first key is
    recorded under the given name, a changed key is refused with the text the tools look for,
    and forgetting by any case or by an ssh_config alias lets the next connection in."""

    def setUp(self):
        self.port = free_port()
        if self.port is None:
            self.skipTest("no free port in this test's range")
        self.tmp = tempfile.TemporaryDirectory()
        self.d = pathlib.Path(self.tmp.name)
        for name in ("hostkey", "hostkey2", "userkey"):
            subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-f", str(self.d / name)], check=True)
        shutil.copy(self.d / "userkey.pub", self.d / "auth")
        self.kh = self.d / "known_hosts"
        env = mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(self.kh)})
        env.start()
        self.addCleanup(env.stop)
        self.proc = None
        self.addCleanup(self.stop)

    def tearDown(self):
        self.tmp.cleanup()

    def start(self, hostkey: str) -> None:
        self.stop()
        conf = self.d / "sshd_config"
        conf.write_text(f"Port {self.port}\nListenAddress 127.0.0.1\nHostKey {self.d / hostkey}\n"
                        f"AuthorizedKeysFile {self.d / 'auth'}\nStrictModes no\nUsePAM no\n"
                        f"PasswordAuthentication no\nPidFile {self.d / 'pid'}\n")
        self.proc = subprocess.Popen([SSHD, "-D", "-e", "-f", str(conf)], stdout=subprocess.DEVNULL,
                                     stderr=subprocess.PIPE, text=True)
        import socket
        import time
        deadline = time.monotonic() + 20   # a loaded machine: a skip here would test nothing
        while time.monotonic() < deadline:
            # Our sshd first: a listener of someone else must not be taken for it
            if self.proc.poll() is not None:
                self.skipTest(f"sshd does not start here: {self.proc.stderr.read()[:200]}")
            with socket.socket() as s:
                if s.connect_ex(("127.0.0.1", self.port)) == 0:
                    self.check_own_server(hostkey)
                    return
            time.sleep(0.1)
        self.skipTest("sshd did not listen")

    def check_own_server(self, hostkey: str) -> None:
        """Another run may have started its server on the same port first: the server must
        show this test's own host key, else skip."""
        if not shutil.which("ssh-keyscan"):
            return
        res = subprocess.run(["ssh-keyscan", "-p", str(self.port), "-t", "ed25519", "127.0.0.1"],
                             capture_output=True, text=True, timeout=30)
        own = (self.d / f"{hostkey}.pub").read_text().split()[1]
        if own not in res.stdout:
            self.skipTest("another server answers on this test's port")

    def stop(self) -> None:
        if self.proc:
            if self.proc.poll() is None:
                self.proc.kill()
                self.proc.wait()
            self.proc.stderr.close()
            self.proc = None

    def ssh(self, host: str, *extra: str) -> subprocess.CompletedProcess:
        return subprocess.run(["ssh", *extra, "-o", "BatchMode=yes", "-o", "LogLevel=ERROR", "-p", str(self.port),
                               "-i", str(self.d / "userkey"), *ssh_hostkeys.ssh_options(host), host, "true"],
                              capture_output=True, text=True, timeout=30)

    def test_record_refuse_reset(self):
        self.start("hostkey")
        self.assertEqual(self.ssh("LocalHost").returncode, 0)
        self.assertTrue(self.kh.read_text().startswith("localhost ssh-ed25519 "), self.kh.read_text())
        self.start("hostkey2")
        res = self.ssh("localhost")
        self.assertNotEqual(res.returncode, 0)
        self.assertTrue(ssh_hostkeys.is_host_key_failure(res.stderr), res.stderr)
        self.assertEqual(ssh_hostkeys.forget_host("LOCALHOST"), 1)
        self.assertEqual(self.ssh("localhost").returncode, 0)

    def test_remote_probe_replaces_a_changed_key(self):
        with mock.patch.object(ssh_hostkeys, "REMOTE_USB_ADDRESSES", frozenset({"localhost"})), \
             mock.patch.object(ssh_hostkeys, "_probed_remotes", set()):
            remotes = remotes_file(self.kh)
            self.start("hostkey")
            self.assertEqual(self.ssh("localhost").returncode, 0)
            recorded = remotes.read_text()
            self.assertTrue(recorded.startswith("localhost ssh-ed25519 "), recorded)
            # The same device: the probe is refused at the login, the key stays
            self.assertFalse(ssh_hostkeys.refresh_remote_key("localhost", self.port))
            self.assertEqual(remotes.read_text(), recorded)
            # Another device at the address: replaced, and the next connection records its key
            ssh_hostkeys._probed_remotes.clear()
            self.start("hostkey2")
            with contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertTrue(ssh_hostkeys.refresh_remote_key("localhost", self.port))
            self.assertIn("The SSH host key of the device at localhost changed", err.getvalue())
            self.assertEqual(self.ssh("localhost").returncode, 0)
            new = (self.d / "hostkey2.pub").read_text().split()[1]
            self.assertIn(new, remotes.read_text())
            self.assertFalse(self.kh.exists(), "the main file was written for the remote address")

    def test_ssh_config_alias(self):
        conf = self.d / "ssh_config"
        conf.write_text(f"Host myhub\n  HostName 127.0.0.1\n  Port {self.port}\n")
        self.start("hostkey")
        self.assertEqual(self.ssh("myhub", "-F", str(conf)).returncode, 0)
        self.start("hostkey2")
        self.assertNotEqual(self.ssh("myhub", "-F", str(conf)).returncode, 0)
        self.assertEqual(ssh_hostkeys.forget_host("myhub"), 1)
        self.assertEqual(self.ssh("myhub", "-F", str(conf)).returncode, 0)


class SetupRemoteForgetsOnInstall(unittest.TestCase):
    """setup_remote.py step 2 installs SSH (a new key): the old key of 192.168.2.1 is forgotten
    before its first connection, which then records the new one."""

    def test_step2(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = pathlib.Path(tmp)
            kh = base / "known_hosts"
            remotes = remotes_file(kh)
            remotes.write_text(f"192.168.2.1 ssh-ed25519 {KEY}\n192.168.1.20 ssh-ed25519 {KEY}\n")
            pub = base / "key.pub"
            pub.write_text("ssh-ed25519 AAAAtest user@test\n")
            spec = importlib.util.spec_from_file_location("setup_remote_hostkeys", REPO_DIR / "remote" / "setup_remote.py")
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            sizes = {"/tmp/tinysz.json": str(len(mod.TINY_PATH.read_bytes())),
                     "/tmp/dbsz.json": str(len(mod.DROPBEAR_PATH.read_bytes()))}
            seen: list[list[str]] = []

            def fake_run(cmd, *a, **k):
                if cmd and cmd[0] == "ssh" and not seen:
                    seen.append(list(cmd))
                    # The first connection must not meet the old key
                    self.assertNotIn("192.168.2.1 ssh", remotes.read_text())
                return subprocess.CompletedProcess(cmd, 0, "Linux juniper armv5tejl\n" if k.get("text") else b"", "")

            with mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(kh)}), \
                 mock.patch.object(mod.ssh_hostkeys, "_probed_remotes", set()), \
                 mock.patch.object(mod, "rce", lambda *a, **k: None), \
                 mock.patch.object(mod, "read_json_val", lambda f, key, timeout=5: sizes[f]), \
                 mock.patch.object(mod.time, "sleep", lambda s: None), \
                 mock.patch.object(mod.subprocess, "run", fake_run), \
                 contextlib.redirect_stdout(io.StringIO()):
                mod.step2_install_permanent_ssh(pub, no_backup=True)
            self.assertTrue(seen, "no ssh call")
            self.assertIn("StrictHostKeyChecking=accept-new", seen[0])
            self.assertEqual(remotes.read_text(), f"192.168.1.20 ssh-ed25519 {KEY}\n")


class RootHubBackupHint(unittest.TestCase):
    """root_hub_usb.py has rooted the Hub when its stock backup meets a changed key: the hint
    names the short way (backup_hub.py --reset-host-key), not only a new USB run."""

    def test_hint(self):
        sys.path.insert(0, str(REPO_DIR))
        spec = importlib.util.spec_from_file_location("root_hub_usb_hint", REPO_DIR / "tools" / "root_hub_usb.py")
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        with tempfile.TemporaryDirectory() as tmp:
            def changed(cmd, *a, **k):
                return subprocess.CompletedProcess(cmd, 255, "", CHANGED_BANNER)
            err = io.StringIO()
            with mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(pathlib.Path(tmp) / "kh")}), \
                 mock.patch.object(mod, "REPO_DIR", pathlib.Path(tmp)), \
                 mock.patch.object(mod.subprocess, "run", changed), \
                 contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
                self.assertIsNone(mod.backup_stock_partitions("192.168.1.20", pathlib.Path(tmp) / "key"))
        self.assertIn(f"tools/backup_hub.py 192.168.1.20 {ssh_hostkeys.RESET_OPTION}", err.getvalue())


@unittest.skipIf(IS_ROOT, ROOT_WRITES)
class StopBeforeDeviceWork(unittest.TestCase):
    """With a known_hosts file that cannot be written, every tool stops in main() before its
    first USB or device action, so "Nothing was changed" is true."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        locked = locked_folder(self, pathlib.Path(self.tmp.name) / "locked")
        env = mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(locked / "sub" / "known_hosts")})
        env.start()
        self.addCleanup(env.stop)

    def load(self, rel: str, name: str):
        sys.path.insert(0, str(REPO_DIR))
        spec = importlib.util.spec_from_file_location(name, REPO_DIR / rel)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod

    def device_touched(self, *a, **k):
        raise AssertionError("device work started before the known_hosts check")

    def run_main(self, mod, argv):
        with mock.patch.object(sys, "argv", argv), contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaises(SystemExit) as cm:
                mod.main()
        self.assertIn("SSH host keys cannot be recorded", str(cm.exception.code))

    def test_root_hub_usb(self):
        mod = self.load("tools/root_hub_usb.py", "root_hub_usb_stop")
        with mock.patch.object(mod, "HarmonyHid", self.device_touched):
            self.run_main(mod, ["root_hub_usb.py"])

    def test_restore_stock(self):
        mod = self.load("tools/restore_stock.py", "restore_stock_stop")
        with mock.patch.object(mod, "gain_root_over_usb", self.device_touched), \
             mock.patch.object(mod, "HarmonyHid", self.device_touched), \
             mock.patch.object(mod, "find_latest_stock_backup", self.device_touched):
            self.run_main(mod, ["restore_stock.py", "--force"])

    def test_setup_remote(self):
        mod = self.load("remote/setup_remote.py", "setup_remote_stop")

        class State:
            mode = None
            remediation_cmd = ""
        for step in ([], ["--step", "1"], ["--step", "2"]):
            with self.subTest(step=step), \
                 mock.patch.object(mod, "detect_remote_usb_state", lambda **k: State()), \
                 mock.patch.object(mod, "print_usb_state_banner", lambda *a, **k: None), \
                 mock.patch.object(mod, "step1_enable_usb_debug", self.device_touched), \
                 mock.patch.object(mod, "step2_install_permanent_ssh", self.device_touched), \
                 mock.patch.object(mod, "probe_remote", self.device_touched), \
                 mock.patch.object(mod, "rce", self.device_touched), \
                 mock.patch.object(mod, "ensure_ssh_key", self.device_touched):
                self.run_main(mod, ["setup_remote.py", *step])


class SetupRemoteForgetErrors(unittest.TestCase):
    """setup_remote.py forgets the remote's key after rooting it: an error there must not end
    the setup half-way (the next connection names --reset-host-key if the old key stays)."""

    def test_forget_error_is_reported(self):
        spec = importlib.util.spec_from_file_location("setup_remote_forget", REPO_DIR / "remote" / "setup_remote.py")
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        out = io.StringIO()
        with mock.patch.object(mod.ssh_hostkeys, "forget_host", side_effect=PermissionError(13, "Permission denied")), \
             contextlib.redirect_stdout(out):
            mod.forget_remote_host_key()
        self.assertIn("Could not forget", out.getvalue())


class SetupRemoteBackupErrors(unittest.TestCase):
    """The login check before the remote backup ends in "Backup failed", not a traceback,
    when there is no ssh client or the login hangs."""

    def test_no_ssh_or_timeout(self):
        spec = importlib.util.spec_from_file_location("setup_remote_backup", REPO_DIR / "remote" / "setup_remote.py")
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        errors = [FileNotFoundError(2, "No such file or directory", "ssh"),
                  subprocess.TimeoutExpired(["ssh"], 30)]
        with tempfile.TemporaryDirectory() as tmp:
            for err in errors:
                def fail(*a, _err=err, **k):
                    raise _err
                out = io.StringIO()
                with self.subTest(error=type(err).__name__), \
                     mock.patch.dict(os.environ, {ssh_hostkeys.KNOWN_HOSTS_ENV: str(pathlib.Path(tmp) / "kh")}), \
                    mock.patch.object(mod.subprocess, "run", fail), contextlib.redirect_stdout(out):
                    self.assertIsNone(mod.backup_remote(pathlib.Path(tmp) / "key"))
                    self.assertIn("Backup failed", out.getvalue())


class RunWithInputAndStageBusybox(unittest.TestCase):
    """ssh_hostkeys.run_with_input enforces timeout during stdin writes on large payloads."""

    def test_transfers_payload_larger_than_pipe_buffer(self):
        payload = b"0123456789abcdef" * 100_000  # 1.6 MB (> OS pipe buffer)
        script = "import hashlib, sys; d = sys.stdin.buffer.read(); print(len(d), hashlib.md5(d).hexdigest())"
        res = ssh_hostkeys.run_with_input([sys.executable, "-c", script], payload, timeout=10)
        self.assertEqual(res.returncode, 0)
        self.assertEqual(
            res.stdout.decode().strip(),
            f"{len(payload)} {hashlib.md5(payload).hexdigest()}",
        )

    def test_sent_is_told_every_piece_written(self):
        payload = b"x" * 200_000
        pieces: list[int] = []
        script = "import sys; print(len(sys.stdin.buffer.read()))"
        res = ssh_hostkeys.run_with_input([sys.executable, "-c", script], payload, timeout=10, sent=pieces.append)
        self.assertEqual(res.stdout.decode().strip(), str(len(payload)))
        self.assertEqual((sum(pieces), max(pieces)), (len(payload), 65536))

    def test_timeout_applies_while_reader_never_drains_stdin(self):
        payload = b"x" * 1_600_000  # > pipe buffer so write blocks if done synchronously
        t0 = time.monotonic()
        with self.assertRaises(subprocess.TimeoutExpired):
            ssh_hostkeys.run_with_input(
                [sys.executable, "-c", "import time; time.sleep(30)"],
                payload,
                timeout=0.4,
            )
        elapsed = time.monotonic() - t0
        self.assertLess(elapsed, 3.0)

    def test_early_exit_does_not_hang_writer(self):
        payload = b"y" * 1_600_000
        res = ssh_hostkeys.run_with_input(
            [sys.executable, "-c", "import sys; sys.stderr.write('boom'); sys.exit(2)"],
            payload,
            timeout=5,
        )
        self.assertEqual(res.returncode, 2)
        self.assertIn(b"boom", res.stderr)

    def test_timeout_enforced_when_grandchild_holds_pipe_open(self):
        script = "import subprocess, sys; subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(8)']); sys.exit(0)"
        t0 = time.monotonic()
        with self.assertRaises(subprocess.TimeoutExpired):
            ssh_hostkeys.run_with_input([sys.executable, "-c", script], b"hello", timeout=0.5)
        self.assertLess(time.monotonic() - t0, 3.0)

    def test_base_exception_kills_child(self):
        real_popen = subprocess.Popen
        spawned = []

        def interrupting_popen(*args, **kwargs):
            proc = real_popen(*args, **kwargs)
            orig_wait = proc.wait

            def fake_wait(*w_args, **w_kwargs):
                if not spawned:
                    spawned.append(proc)
                    raise KeyboardInterrupt("user cancel")
                return orig_wait(*w_args, **w_kwargs)

            proc.wait = fake_wait
            return proc

        with mock.patch.object(ssh_hostkeys.subprocess, "Popen", side_effect=interrupting_popen), \
             self.assertRaises(KeyboardInterrupt):
            ssh_hostkeys.run_with_input([sys.executable, "-c", "import time; time.sleep(30)"], b"hi", timeout=10)

        self.assertEqual(len(spawned), 1)
        self.assertIsNotNone(spawned[0].poll())

    def test_stage_busybox_cleans_up_on_failure_and_timeout(self):
        with tempfile.TemporaryDirectory() as tmp:
            bb = pathlib.Path(tmp) / "busybox"
            bb.write_bytes(b"bb-bytes")
            cleanups = []

            def fake_run(cmd, **kwargs):
                cleanups.append(cmd)
                return subprocess.CompletedProcess(cmd, 0, b"", b"")

            with mock.patch.object(ssh_hostkeys, "run_with_input", return_value=subprocess.CompletedProcess(["ssh"], 1, b"", b"No space left on device")), \
                 mock.patch.object(ssh_hostkeys.subprocess, "run", side_effect=fake_run):
                res = ssh_hostkeys.stage_busybox(["ssh", "root@192.168.2.1"], bb)
            self.assertEqual(res.returncode, 1)
            self.assertEqual(cleanups[-1], ["ssh", "root@192.168.2.1", "rm -f /tmp/busybox"])

            cleanups.clear()
            with mock.patch.object(ssh_hostkeys, "run_with_input", return_value=subprocess.CompletedProcess(["ssh"], 1, b"", b"No space left on device")), \
                 mock.patch.object(ssh_hostkeys.subprocess, "run", side_effect=fake_run), \
                 self.assertRaises(RuntimeError) as ctx:
                ssh_hostkeys.stage_busybox(["ssh", "root@192.168.2.1"], bb, check=True)
            self.assertIn("No space left on device", str(ctx.exception))
            self.assertEqual(cleanups[-1], ["ssh", "root@192.168.2.1", "rm -f /tmp/busybox"])

            cleanups.clear()
            with mock.patch.object(ssh_hostkeys, "run_with_input", side_effect=subprocess.TimeoutExpired(["ssh"], 120)), \
                 mock.patch.object(ssh_hostkeys.subprocess, "run", side_effect=fake_run), \
                 self.assertRaises(subprocess.TimeoutExpired):
                ssh_hostkeys.stage_busybox(["ssh", "root@192.168.2.1"], bb)
            self.assertEqual(cleanups[-1], ["ssh", "root@192.168.2.1", "rm -f /tmp/busybox"])


class PinnedKeysAndRelocation(unittest.TestCase):
    def test_pinned_keys_include_sibling_and_ignore_markers(self):
        with tempfile.TemporaryDirectory() as d:
            hng = pathlib.Path(d) / "harmony_ng_known_hosts"
            ssh = pathlib.Path(d) / "known_hosts"
            hng.write_text(
                "# comment\n"
                "@revoked 192.168.1.128 ssh-ed25519 AAAAREVOKED\n"
                "@cert-authority 192.168.1.128 ssh-ed25519 AAAACA\n"
                "192.168.1.128 ssh-ed25519 AAAAPRIMARY comment\n"
                "192.168.1.50 ssh-ed25519 AAAAOTHER\n",
                encoding="utf-8",
            )
            ssh.write_text(
                "[192.168.1.128]:22 ssh-rsa AAAASIBLING\n"
                "192.168.1.128 ssh-ed25519 AAAAPRIMARY dup\n",
                encoding="utf-8",
            )
            self.assertEqual(
                ssh_hostkeys.pinned_keys_for_host("192.168.1.128", path=hng),
                ["ssh-ed25519 AAAAPRIMARY", "ssh-rsa AAAASIBLING"],
            )
            pin = ssh_hostkeys.write_temp_known_hosts("192.168.1.127", ["ssh-ed25519 AAAAPRIMARY"])
            try:
                self.assertEqual(pin.read_text(encoding="utf-8"), "192.168.1.127 ssh-ed25519 AAAAPRIMARY\n")
            finally:
                pin.unlink()

    def test_nearby_lan_ips_order_and_guard(self):
        ips = ssh_hostkeys.nearby_lan_ips("192.168.1.128")
        self.assertEqual(ips[:4], ["192.168.1.127", "192.168.1.129", "192.168.1.126", "192.168.1.130"])
        self.assertNotIn("192.168.1.128", ips)
        self.assertEqual(len(ips), 253)
        for bad in ("127.0.0.1", "169.254.1.1", "8.8.8.8", "hub.local"):
            self.assertEqual(ssh_hostkeys.nearby_lan_ips(bad), [], bad)


if __name__ == "__main__":
    unittest.main(verbosity=2)
