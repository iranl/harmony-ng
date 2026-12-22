#!/usr/bin/env python3
"""Every path that starts SSH on the Hub uses key-only logins (-s -g) whenever any valid SSH key
(Ed25519, RSA, ECDSA, SK) is present in authorized_keys, and falls back to Hub unitid password
via hub_util mfg set-root-pw when no key is configured.

The scripts run with sh in a sandbox: device paths are moved under a temporary root, the server
binaries are stand-ins that write the arguments they got (and whether SIGHUP is ignored) to a
file, and the commands with side effects are stubs first in PATH. The boot script runs with a
PATH that holds only applets of the stock Hub BusyBox (no readlink, no cmp).

- payload/scripts/hub_sshd finds the binary in the documented order and passes -s -g -K 300 -R, and
  -p 0.0.0.0:22 unless its caller names a -p (IPv4 only: Dropbear's default listens on [::] too)
  before the caller's own arguments; --binary only prints the binary; a script at
  /usr/sbin/dropbearmulti (the USB root tool's boot script) is never started; an empty host key
  file is removed before the server starts (it would exit on it)
- rcS.local copies it to /usr/sbin/dropbear (the stock boot script starts that path right after
  it), on a normal and an emergency boot, rewrites nothing on the next boot, and keeps SSH when the
  wrapper is missing, empty, or the old link dangles; an older build deployed over this one leaves
  a working /usr/sbin/dropbear
- init.sh copies it too and starts the server without its own ignored SIGHUP
- the USB root tool's boot script writes a key-only /usr/sbin/dropbear and starts the server with
  -s -g
"""

from __future__ import annotations

import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS = REPO_DIR / "payload" / "scripts"
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import root_hub_usb  # noqa: E402

DEVICE_DIRS = "data|tmp|etc|root|home|usr|sbin|bin|cache|proc|sys|opt|lib"
STUBS = ("killall", "reboot", "mount", "sleep", "sync", "load_modules", "udhcpc", "wlanconfig")
# Applets of the stock Hub BusyBox (v1.13.4) that the boot script may use; readlink is not one
STOCK_APPLETS = ("sh", "cat", "chmod", "cp", "cut", "date", "dirname", "echo", "expr", "grep", "ln", "ls",
                 "mkdir", "mv", "rm", "sed", "touch", "test", "tr", "[")
# What dropbear before this change found at /data/harmony/dropbear (older releases ship it)
OLD_WRAPPER = '#!/bin/sh\nBIN=/data/harmony/bin/dropbear\nexec "$BIN" -s -g -K 300 "$@"\n'
# The dropbear block of init.sh before this change: it only acts when a separate binary exists
OLD_INIT_BLOCK = '''_dropbear_bin=""
[ -x /data/harmony/bin/dropbear ] && _dropbear_bin=/data/harmony/bin/dropbear
if [ -n "$_dropbear_bin" ]; then
  printf '#!/bin/sh\\nexec %s -K 300 "$@"\\n' "$_dropbear_bin" > /usr/sbin/dropbear
  chmod 755 /usr/sbin/dropbear
fi
'''


class Sandbox:
    def __init__(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        base = pathlib.Path(self.tmp.name)
        self.root = base / "root"
        self.stub = base / "stub"
        self.stub.mkdir()
        self.stock = base / "stockbin"
        self.stock.mkdir()
        for name in STOCK_APPLETS:
            path = shutil.which(name)
            if path:
                (self.stock / name).symlink_to(path)
        for d in ("data/harmony/bin", "tmp", "usr/sbin", "usr/bin", "etc", "cache/bin"):
            (self.root / d).mkdir(parents=True)
        for name in STUBS:
            self.write(self.stub / name, "#!/bin/sh\nexit 0\n")
        self.argv_file = base / "argv.txt"
        self.base = base
        self.usr_dropbear = self.root / "usr" / "sbin" / "dropbear"

    @staticmethod
    def write(path: pathlib.Path, text: str, mode: int = 0o755) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        path.chmod(mode)

    def sandboxed_text(self, text: str) -> str:
        return re.sub(r"(?<![\w./$!-])/(" + DEVICE_DIRS + r")/", lambda m: f"{self.root}/{m.group(1)}/", text)

    def fake_server(self, rel: str) -> None:
        """A stand-in server binary: records its name, arguments and ignored-signal mask"""
        self.write(self.root / rel,
                   f'#!/bin/sh\necho "$0 $*" >> "{self.argv_file}"\n'
                   f'grep SigIgn /proc/$$/status >> "{self.argv_file}.sig" 2>/dev/null\n')

    def install_wrapper(self, text: str | None = None) -> None:
        self.write(self.root / "data" / "harmony" / "hub_sshd",
                   self.sandboxed_text((SCRIPTS / "hub_sshd").read_text() if text is None else text))

    def run(self, script: pathlib.Path, *args: str, ps_out: str = "", stock_path: bool = False,
            prefix: str = "") -> subprocess.CompletedProcess[str]:
        self.write(self.stub / "ps", f"#!/bin/sh\necho '{ps_out}'\n")
        path = f"{self.stub}:{self.stock}" if stock_path else f"{self.stub}:/usr/bin:/bin"
        if prefix:
            cmd = ["sh", "-c", f'{prefix}\n. "{script}"', "sh", *args]
        else:
            cmd = ["sh", str(script), *args]
        return subprocess.run(cmd, env=dict(os.environ, PATH=path), capture_output=True, text=True, timeout=30)

    def started(self) -> list[str]:
        if not self.argv_file.exists():
            return []
        return [line.strip() for line in self.argv_file.read_text().splitlines() if line.strip()]

    def clear(self) -> None:
        for p in (self.argv_file, pathlib.Path(f"{self.argv_file}.sig")):
            if p.exists():
                p.unlink()

    def hup_ignored(self) -> bool:
        line = pathlib.Path(f"{self.argv_file}.sig").read_text().split()[-1]
        return bool(int(line, 16) & 1)

    def close(self) -> None:
        self.tmp.cleanup()


class Wrapper(unittest.TestCase):
    def setUp(self):
        self.s = Sandbox()
        self.s.install_wrapper()
        self.wrapper = self.s.root / "data" / "harmony" / "hub_sshd"

    def tearDown(self):
        self.s.close()

    def test_multicall_binary_gets_keys_only_flags(self):
        self.s.fake_server("data/dropbearmulti")
        res = self.s.run(self.wrapper, "-p", "22")
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(self.s.started(), [f"{self.s.root}/data/dropbearmulti dropbear -s -g -K 300 -R -p 22"])

    def test_separate_binary_is_preferred_and_gets_the_flags(self):
        self.s.fake_server("data/dropbearmulti")
        self.s.fake_server("data/harmony/bin/dropbear")
        self.s.run(self.wrapper)
        self.assertEqual(self.s.started(), [f"{self.s.root}/data/harmony/bin/dropbear -p 0.0.0.0:22 -s -g -K 300 -R"])

    def test_update_package_binary_comes_next(self):
        self.s.fake_server("data/harmony/bin/dropbearmulti")
        self.s.run(self.wrapper)
        self.assertEqual(self.s.started(), [f"{self.s.root}/data/harmony/bin/dropbearmulti dropbear -p 0.0.0.0:22 -s -g -K 300 -R"])

    def test_update_package_binary_preferred_over_usb_root_binary(self):
        self.s.fake_server("data/dropbearmulti")
        self.s.fake_server("data/harmony/bin/dropbearmulti")
        res = self.s.run(self.wrapper, "--binary")
        self.assertEqual(res.stdout.strip(), f"{self.s.root}/data/harmony/bin/dropbearmulti")
        self.s.run(self.wrapper)
        self.assertEqual(self.s.started(), [f"{self.s.root}/data/harmony/bin/dropbearmulti dropbear -p 0.0.0.0:22 -s -g -K 300 -R"])

    def test_serial_guide_binary_but_never_the_root_tools_boot_script(self):
        multi = self.s.root / "usr" / "sbin" / "dropbearmulti"
        self.s.write(multi, f'#!/bin/sh\necho "boot script ran" >> "{self.s.argv_file}"\n')
        res = self.s.run(self.wrapper)
        self.assertNotEqual(res.returncode, 0)
        self.assertEqual(self.s.started(), [], "the USB root tool's boot script is not a server")
        multi.write_bytes(b"\x7fELF\x01\x02\x01" + b"\x00" * 64)
        res = self.s.run(self.wrapper, "--binary")
        self.assertEqual(res.stdout.strip(), str(multi))

    def test_empty_binary_is_skipped(self):
        self.s.write(self.s.root / "data" / "dropbearmulti", "")
        self.s.fake_server("data/harmony/bin/dropbearmulti")
        res = self.s.run(self.wrapper, "--binary")
        self.assertEqual(res.stdout.strip(), f"{self.s.root}/data/harmony/bin/dropbearmulti")

    def test_binary_query_starts_nothing(self):
        self.s.fake_server("data/dropbearmulti")
        res = self.s.run(self.wrapper, "--binary")
        self.assertEqual(res.returncode, 0)
        self.assertEqual(res.stdout.strip(), f"{self.s.root}/data/dropbearmulti")
        self.assertEqual(self.s.started(), [])

    def test_no_binary_fails(self):
        self.assertNotEqual(self.s.run(self.wrapper).returncode, 0)
        self.assertNotEqual(self.s.run(self.wrapper, "--binary").returncode, 0)

    def test_empty_host_key_removed_before_start(self):
        """-R creates a missing host key, but the server exits on an empty file: the wrapper
        removes an empty one before it starts the server, keeps a good one, and --binary leaves
        both alone"""
        self.s.fake_server("data/dropbearmulti")
        keys = self.s.root / "etc" / "dropbear"
        empty = keys / "dropbear_ed25519_host_key"
        rsa_empty = keys / "dropbear_rsa_host_key"
        self.s.write(empty, "", 0o600)
        self.s.write(rsa_empty, "", 0o600)
        self.s.run(self.wrapper, "--binary")
        self.assertTrue(empty.exists() and rsa_empty.exists(), "--binary starts nothing and changes nothing")
        res = self.s.run(self.wrapper, stock_path=True)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertFalse(empty.exists())
        self.assertFalse(rsa_empty.exists())
        self.assertEqual(self.s.started(), [f"{self.s.root}/data/dropbearmulti dropbear -p 0.0.0.0:22 -s -g -K 300 -R"])
        self.s.write(empty, "good key\n", 0o600)
        self.s.run(self.wrapper, stock_path=True)
        self.assertEqual(empty.read_text(), "good key\n")

    def test_auth_decision_with_hub_util(self):
        """hub_sshd passes -s -g and clear-root-pw for any valid key type; drops -s -g only when none."""
        self.s.fake_server("data/dropbearmulti")
        hub_util_log = self.s.base / "hub_util.log"
        self.s.write(
            self.s.root / "data" / "harmony" / "bin" / "hub_util",
            f'#!/bin/sh\necho "$@" >> "{hub_util_log}"\nexit 0\n',
        )
        ak = self.s.root / "root" / ".ssh" / "authorized_keys"
        cases = [
            ("ed25519", "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIMockKeyData1234567890abcdefghijklmnopqrstu user@h\n", True),
            ("ed25519-crlf", "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIMockKeyData1234567890abcdefghijklmnopqrstu user@h\r\n", True),
            ("opts-ed25519", 'no-port-forwarding,from="10.0.0.1" ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIMockKeyData1234567890abcdefghijklmnopqrstu user@h\n', True),
            ("quoted-opts-ed25519", 'command="a b" ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIMockKeyData1234567890abcdefghijklmnopqrstu user@h\n', True),
            ("sk-ed25519", "sk-ssh-ed25519@openssh.com AAAAGnNrLXNzaC1lZDI1NTE5QG9wZW5zc2guY29tMockKeyData12345678 user@h\n", True),
            ("rsa", "ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABgQCMockRsaKeyBlob1234567890 user@h\n", True),
            ("ecdsa", "ecdsa-sha2-nistp256 AAAAE2VjZHNhLXNoYTItbmlzdHAyNTYAAAAIMockEcdsaKeyBlob12345 user@h\n", True),
            ("comment-only", "# ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIMockKeyData1234567890abcdefghijklmnopqrstu\n\n", False),
            ("empty", "", False),
        ]
        # Extract _dropbear_auth_flags() from rc.sh so both hub_sshd and rc.sh stay tested together
        rc_text = (REPO_DIR / "build" / "kernel6" / "rc.sh").read_text()
        m = re.search(r"_dropbear_auth_flags\(\) \{\n.*?\n\}", rc_text, re.DOTALL)
        self.assertIsNotNone(m, "_dropbear_auth_flags not found in rc.sh")
        rc_fn = self.s.sandboxed_text(m.group(0)).replace("$T/hub_util", f"{self.s.root}/data/harmony/bin/hub_util")
        rc_driver = self.s.base / "rc_auth_flags.sh"
        rc_driver.write_text(f"#!/bin/sh\n{rc_fn}\n_dropbear_auth_flags\n")
        rc_driver.chmod(0o755)
        for label, content, expect_key_only in cases:
            self.s.clear()
            hub_util_log.write_text("")
            self.s.write(ak, content, 0o600)
            res = self.s.run(self.wrapper, stock_path=True)
            self.assertEqual(res.returncode, 0, f"{label}: {res.stderr}")
            started = self.s.started()
            self.assertEqual(len(started), 1, label)
            util_calls = hub_util_log.read_text().strip().splitlines()
            if expect_key_only:
                self.assertIn(" -s -g ", started[0], label)
                self.assertEqual(util_calls, ["mfg clear-root-pw"], label)
            else:
                self.assertNotIn(" -s ", started[0], label)
                self.assertNotIn(" -g ", started[0], label)
                self.assertEqual(util_calls, ["mfg set-root-pw"], label)

            hub_util_log.write_text("")
            rc_res = self.s.run(rc_driver, stock_path=True)
            self.assertEqual(rc_res.returncode, 0, f"rc.sh {label}: {rc_res.stderr}")
            rc_calls = hub_util_log.read_text().strip().splitlines()
            if expect_key_only:
                self.assertEqual(rc_res.stdout.strip(), "-s -g", f"rc.sh {label}")
                self.assertEqual(rc_calls, ["mfg clear-root-pw"], f"rc.sh {label}")
            else:
                self.assertEqual(rc_res.stdout.strip(), "", f"rc.sh {label}")
                self.assertEqual(rc_calls, ["mfg set-root-pw"], f"rc.sh {label}")


class BootScripts(unittest.TestCase):
    def setUp(self):
        self.s = Sandbox()
        h = self.s.root / "data" / "harmony"
        self.s.write(h / "bt_disabled.conf", "1\n", 0o644)
        self.s.write(h / "init.sh", "#!/bin/sh\nexit 0\n")
        self.usr = self.s.usr_dropbear

    def tearDown(self):
        self.s.close()

    def boot(self) -> None:
        out = self.s.base / "rcS.local"
        out.write_text(self.s.sandboxed_text((SCRIPTS / "rcS.local").read_text()))
        self.s.run(out, stock_path=True)

    def stock_start(self) -> list[str]:
        """What the stock /etc/init.d/rcS does after rcS.local"""
        self.s.clear()
        r = subprocess.run(["sh", "-c", f'[ -x "{self.usr}" ] && "{self.usr}"; true'],
                           env=dict(os.environ, PATH=f"{self.s.stub}:/usr/bin:/bin"), capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        return self.s.started()

    def keys_only(self, passed: bool = False) -> list[str]:
        """IPv4 only: hub_sshd adds -p 0.0.0.0:22 (Dropbear's default listens on [::] too), or
        passes on the one its caller (rcS.local, init.sh) names, after its own flags"""
        if passed:
            return [f"{self.s.root}/data/dropbearmulti dropbear -s -g -K 300 -R -p 0.0.0.0:22"]
        return [f"{self.s.root}/data/dropbearmulti dropbear -p 0.0.0.0:22 -s -g -K 300 -R"]

    def rooted_hub(self) -> None:
        """As the USB root tool left a Hub before this change: /usr/sbin/dropbear -> the binary"""
        self.s.fake_server("data/dropbearmulti")
        self.usr.symlink_to(self.s.root / "data" / "dropbearmulti")

    def test_normal_boot_copies_the_wrapper(self):
        self.rooted_hub()
        self.s.install_wrapper()
        self.boot()
        self.assertFalse(self.usr.is_symlink())
        self.assertEqual(self.usr.read_text(), (self.s.root / "data" / "harmony" / "hub_sshd").read_text())
        self.assertEqual(self.stock_start(), self.keys_only())

    def test_second_boot_writes_nothing(self):
        self.rooted_hub()
        self.s.install_wrapper()
        self.boot()
        before = (os.lstat(self.usr).st_ino, os.lstat(self.usr).st_mtime_ns)
        time.sleep(0.05)
        self.boot()
        self.assertEqual((os.lstat(self.usr).st_ino, os.lstat(self.usr).st_mtime_ns), before)

    def test_older_build_deployed_over_it(self):
        self.rooted_hub()
        self.s.install_wrapper()
        self.boot()
        # an older bundle: its scripts/dropbear lands in /data/harmony, its init.sh block runs
        self.s.write(self.s.root / "data" / "harmony" / "dropbear", self.s.sandboxed_text(OLD_WRAPPER))
        old = self.s.base / "old_init_block.sh"
        old.write_text(self.s.sandboxed_text(OLD_INIT_BLOCK))
        self.s.run(old)
        self.assertEqual(self.stock_start(), self.keys_only())

    def test_dangling_link_and_no_wrapper_keep_ssh(self):
        self.s.fake_server("data/dropbearmulti")
        self.usr.symlink_to(self.s.root / "data" / "harmony" / "dropbear")  # target missing
        self.boot()
        self.assertEqual(self.stock_start(), self.keys_only())

    def test_empty_wrapper_is_not_installed(self):
        self.rooted_hub()
        self.s.install_wrapper("")
        self.boot()
        self.assertTrue(self.usr.is_symlink(), "/usr/sbin/dropbear left as it was")
        self.assertEqual(self.stock_start(), [str(self.usr)], "SSH still starts (as before, through the link)")

    def test_emergency_boot_starts_keys_only(self):
        self.rooted_hub()
        self.s.install_wrapper()
        (self.s.root / "data" / "harmony" / "reboot_counter").write_text("5\n")
        self.boot()
        self.assertTrue((self.s.root / "tmp" / "emergency_recovery.log").exists())
        self.assertEqual(self.s.started(), self.keys_only(passed=True))

    def test_emergency_boot_without_usable_dropbear_file(self):
        self.s.fake_server("data/dropbearmulti")
        self.s.write(self.usr, "")  # empty file, no wrapper to copy
        (self.s.root / "data" / "harmony" / "reboot_counter").write_text("5\n")
        self.boot()
        self.assertTrue((self.s.root / "tmp" / "emergency_recovery.log").exists())
        self.assertEqual(self.s.started(), self.keys_only(passed=True))

    def init_block(self) -> pathlib.Path:
        text = (SCRIPTS / "init.sh").read_text()
        helpers = text[text.index("write_if_changed() {"): text.index('echo "$(date) harmony init start')]
        body = text[text.index("# 3. Shell Profile"): text.index("# 5. Network Time Sync")]
        out = self.s.base / "init_block.sh"
        out.write_text(self.s.sandboxed_text(helpers + body))
        return out

    def test_init_copies_and_starts_without_ignored_hup(self):
        self.rooted_hub()
        self.s.install_wrapper()
        self.s.run(self.init_block(), ps_out="  1 root init", prefix="trap '' HUP")
        self.assertFalse(self.usr.is_symlink())
        self.assertEqual(self.s.started(), self.keys_only(passed=True))
        self.assertFalse(self.s.hup_ignored(), "SSH sessions must not inherit init.sh's ignored SIGHUP")

    def test_init_starts_the_wrapper_when_dropbear_cannot_be_written(self):
        self.s.fake_server("data/dropbearmulti")
        self.s.install_wrapper()
        sbin = self.s.root / "usr" / "sbin"
        sbin.chmod(0o555)  # /usr/sbin/dropbear cannot be written
        try:
            self.s.run(self.init_block(), ps_out="  1 root init")
        finally:
            sbin.chmod(0o755)
        self.assertFalse(self.usr.exists())
        self.assertEqual(self.s.started(), self.keys_only(passed=True))

    def test_init_does_not_start_a_second_server(self):
        self.rooted_hub()
        self.s.install_wrapper()
        self.s.run(self.init_block(), ps_out="  7 root /data/dropbearmulti dropbear")
        self.assertEqual(self.s.started(), [])

    def test_rcs_local_fallback_prefers_harmony_bin(self):
        self.s.fake_server("data/dropbearmulti")
        self.s.fake_server("data/harmony/bin/dropbearmulti")
        self.boot()
        self.assertTrue(self.usr.exists())
        self.assertIn("/data/harmony/bin/dropbearmulti", self.usr.read_text())
        self.assertEqual(self.stock_start(), [f"{self.s.root}/data/harmony/bin/dropbearmulti dropbear -p 0.0.0.0:22 -s -g -K 300 -R"])

    def test_rcs_local_fallback_uses_data_dropbearmulti_when_harmony_bin_absent(self):
        self.s.fake_server("data/dropbearmulti")
        self.boot()
        self.assertTrue(self.usr.exists())
        self.assertIn("/data/dropbearmulti", self.usr.read_text())
        self.assertEqual(self.stock_start(), [f"{self.s.root}/data/dropbearmulti dropbear -p 0.0.0.0:22 -s -g -K 300 -R"])


class RootToolBootScript(unittest.TestCase):
    def setUp(self):
        self.s = Sandbox()
        self.s.write(self.s.stub / "uname", "#!/bin/sh\necho mips\n")
        self.s.write(self.s.root / "etc" / "passwd", "root:x:0:0::/root:/bin/sh\n", 0o644)
        # a host key exists, so the script does not run dropbearkey (the stand-in would record it)
        self.s.write(self.s.root / "etc" / "dropbear" / "dropbear_ed25519_host_key", "key\n", 0o600)
        self.s.fake_server("data/dropbearmulti")

    def tearDown(self):
        self.s.close()

    def test_boot_script_is_keys_only(self):
        text = root_hub_usb.BOOTSTRAP_SCRIPT_TEMPLATE.decode("ascii")
        text = text.replace("%PUBKEY%", "ssh-ed25519 AAAA test").replace("%OFFSET%", "00000000")
        script = self.s.base / "boot.sh"
        script.write_text(self.s.sandboxed_text(text))
        self.s.run(script)
        # the server it starts now
        self.assertEqual(self.s.started(), [f"{self.s.root}/data/dropbearmulti dropbear -s -g -R -p 0.0.0.0:22"])
        # what the stock boot script starts at every later boot
        usr_dropbear = self.s.usr_dropbear
        self.assertFalse(usr_dropbear.is_symlink())
        self.assertEqual(usr_dropbear.stat().st_mode & 0o777, 0o755)
        self.s.clear()
        self.s.run(usr_dropbear)
        self.assertEqual(self.s.started(), [f"{self.s.root}/data/dropbearmulti dropbear -s -g"])


class EveryStartSiteIsIPv4Only(unittest.TestCase):
    """Dropbear's default listen address takes every getaddrinfo() result, [::] included, so once
    IPv6 is loaded (a plugin "needs" it) a start without -p would put SSH, and the password login
    of a Hub without a key, on the Hub's global IPv6 address. Every line of the boot scripts that
    starts the server names -p 0.0.0.0:22; the sites the tests above run (hub_sshd, the
    rcS.local wrapper, init.sh) are also checked by what they start. This catches the ones no
    other test runs: rc.sh's two starts, rcS.local's two fallbacks and the recovery image."""

    # a server start: "dropbear" as the command or the multi-call name, or the hub_sshd wrapper,
    # followed by its flags (not "[ -x /usr/sbin/dropbear ]", a path in mkdir/cp/mv,
    # hub_sshd --binary, or a comment)
    START = re.compile(r"\b(?:dropbear|hub_sshd)[ \t]+-(?!-)")
    SITES = {
        REPO_DIR / "build" / "kernel6" / "rc.sh": 2,
        SCRIPTS / "rcS.local": 3,
        SCRIPTS / "init.sh": 2,
        REPO_DIR / "build" / "kernel6" / "recovery_init": 1,
    }

    def starts(self, path: pathlib.Path) -> list[tuple[int, str]]:
        out = []
        for n, line in enumerate(path.read_text().splitlines(), 1):
            s = line.strip()
            # the rcS.local wrapper writes its starts with printf (run by the tests above)
            if s.startswith("#") or s.startswith("printf") or not self.START.search(s):
                continue
            out.append((n, s))
        return out

    def test_every_start_names_the_ipv4_address(self):
        for path, count in self.SITES.items():
            found = self.starts(path)
            # the count keeps the pattern honest: a start it stopped seeing would pass unchecked
            self.assertEqual(len(found), count, f"{path.name}: {found}")
            for n, s in found:
                self.assertIn("-p 0.0.0.0:22", s, f"{path.name}:{n} starts Dropbear without -p 0.0.0.0:22")


class DropbearkeyWrapper(unittest.TestCase):
    def setUp(self):
        self.s = Sandbox()
        self.script = self.s.base / "dropbearkey"
        self.script.write_text(self.s.sandboxed_text((SCRIPTS / "dropbearkey").read_text()))

    def tearDown(self):
        self.s.close()

    def test_prefers_harmony_bin_dropbearkey(self):
        self.s.fake_server("data/harmony/bin/dropbearkey")
        self.s.fake_server("data/harmony/bin/dropbearmulti")
        self.s.fake_server("data/dropbearmulti")
        res = self.s.run(self.script, "-t", "ed25519")
        self.assertEqual(res.returncode, 0)
        self.assertEqual(self.s.started(), [f"{self.s.root}/data/harmony/bin/dropbearkey -t ed25519"])

    def test_falls_back_to_harmony_bin_dropbearmulti(self):
        self.s.fake_server("data/harmony/bin/dropbearmulti")
        self.s.fake_server("data/dropbearmulti")
        res = self.s.run(self.script, "-t", "ed25519")
        self.assertEqual(res.returncode, 0)
        self.assertEqual(self.s.started(), [f"{self.s.root}/data/harmony/bin/dropbearmulti dropbearkey -t ed25519"])

    def test_falls_back_to_data_dropbearmulti(self):
        self.s.fake_server("data/dropbearmulti")
        res = self.s.run(self.script, "-t", "ed25519")
        self.assertEqual(res.returncode, 0)
        self.assertEqual(self.s.started(), [f"{self.s.root}/data/dropbearmulti dropbearkey -t ed25519"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
