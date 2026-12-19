#!/usr/bin/env python3
"""payload/scripts/update.sh apply on the host, with a full flash.

The script's /data, /cache, /etc and /tmp paths are moved into a temporary root. wget, tar and the
signature check are fakes that serve a local package; cp fails on one chosen file, or past a byte
budget for /data, to stand in for a full flash. Checks that a failed copy leaves every installed
file whole (old or new, never cut) and VERSION old, with no leftover and no restart, so a later run
installs everything; that a /data with room for one changed file but not for all of them still
installs; that a web UI copy failure does not record the new version; and that the modular
fallback installs only when every binary the release lists was downloaded.
"""

from __future__ import annotations

import hashlib
import os
import io
import pathlib
import re
import subprocess
import tarfile
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "update.sh"

# A whole Ed25519 public key line (the Hub's key check wants the full 68-character blob)
ED_KEY = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIAiiACbtw7zFBaJ9uICKf3GGoYrHCkZPnK1d7B0o4saR owner"
OLD_VER = "2.4.2"
NEW_VER = "2.9.9"
REPO = "http://pkg.invalid/ota"

# busybox stand-in: wget serves files from $UPD_SERVE, tar is the host's tar
FAKE_BUSYBOX = """#!/bin/sh
case "$1" in
  wget)
    shift
    out=""; url=""
    while [ $# -gt 0 ]; do
      case "$1" in
        -O) out="$2"; shift 2 ;;
        -T|--header) shift 2 ;;
        -*) shift ;;
        *) url="$1"; shift ;;
      esac
    done
    rel="${url%%\\?*}"; rel="${rel#*/ota/}"
    [ -f "$UPD_SERVE/$rel" ] || exit 1
    exec /bin/cp "$UPD_SERVE/$rel" "$out" ;;
  tar) shift; exec tar "$@" ;;
  --install) exit 0 ;;
esac
exit 1
"""

# hub_util stand-in: "ota-verify manifest sig" prints the version, with files it accepts them
FAKE_HUB_UTIL = """#!/bin/sh
[ "$1" = "ota-verify" ] || exit 1
if [ $# -eq 3 ]; then
  sed -n 's/.*"version": *"\\([^"]*\\)".*/\\1/p' "$2"
fi
exit 0
"""

# cp that stands in for a full flash: it writes half of the file and fails when the target is
# $UPD_FAIL_CP (with or without .new), or when a copy into $UPD_DATA_DIR would take the files there
# past $UPD_DATA_BUDGET bytes (the target's old content does not count: cp truncates it first), or
# a copy into $UPD_CACHE_DIR past $UPD_CACHE_BUDGET bytes
FAKE_CP = """#!/bin/sh
for last; do :; done
for src; do break; done
name="${last%/}"; name="${name##*/}"; name="${name%.new}"
full=0
if [ -n "$UPD_FAIL_CP" ] && [ "$name" = "$UPD_FAIL_CP" ]; then
  full=1
fi
case "$last" in
  "$UPD_CACHE_DIR"/*)
    # every source counts (cp -rf DIR/* /cache/www/ as well), an overwritten file twice
    if [ -n "$UPD_CACHE_BUDGET" ]; then
      add=0
      for a; do
        [ "$a" = "$last" ] && break
        case "$a" in -*) continue ;; esac
        add=$((add + $(du -sb "$a" | cut -f1)))
      done
      used=$(find "$UPD_CACHE_DIR" -type f ! -path "$last" -printf '%s\\n' | awk '{s += $1} END {print s + 0}')
      [ $((used + add)) -gt "$UPD_CACHE_BUDGET" ] && full=1
    fi ;;
  "$UPD_DATA_DIR"/*)
    if [ -n "$UPD_DATA_BUDGET" ] && [ -f "$src" ]; then
      used=$(find "$UPD_DATA_DIR" -type f ! -path "$last" -printf '%s\\n' | awk '{s += $1} END {print s + 0}')
      [ $((used + $(wc -c < "$src"))) -gt "$UPD_DATA_BUDGET" ] && full=1
    fi ;;
esac
if [ "$full" = 1 ]; then
  if [ -f "$src" ]; then
    n=$(( $(wc -c < "$src") / 2 ))
    head -c "$n" "$src" > "$last"
  fi
  echo "cp: write error: No space left on device" >&2
  exit 1
fi
exec /bin/cp "$@"
"""

NOOP = "#!/bin/sh\nexit 0\n"

# The fake flash (the byte budgets of FAKE_CP and FAKE_DF) stores raw bytes: update.sh's
# flash_bytes, which counts a compressed size for JFFS2, gets its fallback (gzip failed: the raw
# size). Any other gzip call (tar -z) runs the real one.
NO_GZIP_C = """#!/bin/sh
[ "$1" = -c ] && [ $# -eq 2 ] && exit 1
exec /bin/gzip "$@"
"""

# df for the two stock partitions: <root>/data and <root>/cache, each with the byte budget of the
# fake cp ($UPD_DATA_BUDGET, $UPD_CACHE_BUDGET); no budget: no answer (as the stock BusyBox,
# which has no df). $UPD_DF_DEV names both devices; as BusyBox (coreutils/df.c), a name longer
# than 20 characters goes on a line of its own unless -P is given
FAKE_DF = """#!/bin/sh
posix=""
for a; do case "$a" in -P*) posix=1 ;; esac; done
for d; do :; done
case "$d" in
  "$UPD_CACHE_DIR"|"$UPD_CACHE_DIR"/*) dir=$UPD_CACHE_DIR; b=$UPD_CACHE_BUDGET; fs=/dev/mtdblock5 ;;
  "$UPD_DATA_DIR"|"$UPD_DATA_DIR"/*) dir=$UPD_DATA_DIR; b=$UPD_DATA_BUDGET; fs=/dev/mtdblock4 ;;
  *) exit 1 ;;
esac
[ -n "$b" ] || exit 1
[ -n "$UPD_DF_DEV" ] && fs=$UPD_DF_DEV
used=$(find "$dir" -type f -printf '%s\\n' | awk '{s += $1} END {print s + 0}')
echo "Filesystem 1K-blocks Used Available Use% Mounted on"
if [ -z "$posix" ] && [ ${#fs} -gt 20 ]; then
  echo "$fs"
  fs="                    "
fi
echo "$fs 5120 0 $(( (b - used) / 1024 )) 0% $dir"
"""

BINS = ["hub_util", "hub_daemon", "hub_rf", "hub_btstack", "dropbearmulti"]
SCRIPTS = ["init.sh", "rcS.local", "update.sh", "network_manager.sh"]


def md5(path: pathlib.Path) -> str:
    return hashlib.md5(path.read_bytes()).hexdigest()


class UpdateApply(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        self.df_dev = ""  # FAKE_DF: the device name it prints ("" = /dev/mtdblock4, 5)
        for d in ("tmp", "data/harmony/bin", "cache/bin", "cache/www/assets", "etc/init.d", "serve/bin/mips", "fakebin", "usr/sbin"):
            (self.root / d).mkdir(parents=True)
        text = SCRIPT.read_text()
        text = re.sub(r"(?<![\w./])/(data|cache|etc|tmp|usr)/", lambda m: f"{self.root}/{m.group(1)}/", text)
        self.script = self.root / "update.sh"
        self.script.write_text(text)

        fb = self.root / "fakebin"
        for name, body in (("cp", FAKE_CP), ("sleep", NOOP), ("killall", NOOP), ("reboot", NOOP), ("mount", NOOP), ("sync", NOOP),
                           ("gzip", NO_GZIP_C)):
            (fb / name).write_text(body)
            (fb / name).chmod(0o755)

        # Installed system: old version of every file
        self.data = self.root / "data" / "harmony"
        self.write(self.data / "VERSION", OLD_VER + "\n")
        self.write(self.root / "cache/bin/busybox", FAKE_BUSYBOX, 0o755)
        self.write(self.data / "bin/hub_util", FAKE_HUB_UTIL, 0o755)
        for b in BINS[1:]:
            self.write(self.data / "bin" / b, f"old {b}\n" * 5000, 0o755)
        for s in SCRIPTS:
            self.write(self.data / s, f"#!/bin/sh\n# old {s}\n", 0o755)
        self.write(self.root / "etc/init.d/rcS.local", "#!/bin/sh\n# old rcS.local\n", 0o755)
        self.write(self.data / "cacert.pem", "old ca\n")
        self.write(self.root / "cache/icons.tar.gz", "old icons\n")
        self.write(self.root / "cache/www/index.html.gz", "old index\n")
        self.write(self.data / "safe_reboot.sh", self.restart_script(), 0o755)
        # the end of a good update: init.sh restart (old and new init.sh record the call)
        self.write(self.data / "init.sh", self.restart_script(), 0o755)

        # root's home is inside the sandbox and holds an Ed25519 key: the package's SSH server
        # (Ed25519 user keys only) may be installed. Without this the guard read the host's
        # /home/root and the result depended on the machine.
        self.auth_keys = self.root / "home/root/.ssh/authorized_keys"
        self.write(self.root / "etc/passwd", f"root:x:0:0:root:{self.root}/home/root:/bin/sh\n")
        self.write(self.auth_keys, ED_KEY + "\n", 0o600)

        # New release in the served directory
        serve = self.root / "serve"
        self.write(serve / "manifest.json", f'{{"version": "{NEW_VER}", "files": {{}}}}\n')
        self.write(serve / "manifest.json.sig", "00" * 64 + "\n")
        self.new_files = {
            "bin/hub_util": FAKE_HUB_UTIL + "# new\n",
            "bin/busybox": FAKE_BUSYBOX + "# new\n",
            "config/cacert.pem": "new ca\n",
            "icons.tar.gz": "new icons\n",
            "www/index.html.gz": "new index\n",
            "www/assets/index-new.js.gz": "new js\n",
            "scripts/safe_reboot.sh": self.restart_script(),
        }
        for b in BINS[1:]:
            self.new_files[f"bin/{b}"] = f"new {b}\n" * 6000
        for s in SCRIPTS:
            self.new_files[f"scripts/{s}"] = f"#!/bin/sh\n# new {s}\n"
        self.new_files["scripts/init.sh"] = self.restart_script("new ")

    def tearDown(self):
        self.tmp.cleanup()

    def restart_script(self, tag: str = "") -> str:
        return f"#!/bin/sh\necho \"{tag}$0 $*\" > {self.root}/tmp/restarted\n"

    def restarted(self) -> str:
        """What ended the update (it runs in the background), or '' when nothing did"""
        for _ in range(50):
            if (self.root / "tmp" / "restarted").exists():
                return (self.root / "tmp" / "restarted").read_text().strip()
            subprocess.run(["sleep", "0.1"])
        return ""

    @staticmethod
    def write(path: pathlib.Path, text: str, mode: int = 0o644) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        path.chmod(mode)

    def serve_bundle(self, server_name: str = "bin/dropbearmulti_ed25519") -> None:
        """The package as publish_ota.py builds it: the SSH server as bin/dropbearmulti_ed25519,
        a name the update.sh of v2.5.3 and older does not install"""
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w:gz") as tar:
            for name, body in self.new_files.items():
                data = body if isinstance(body, bytes) else body.encode()   # bytes: as is (random data)
                info = tarfile.TarInfo(server_name if name == "bin/dropbearmulti" else name)
                info.size = len(data)
                info.mode = 0o755
                tar.addfile(info, io.BytesIO(data))
        (self.root / "serve" / "hub_ota.tar.gz").write_bytes(buf.getvalue())

    def serve_modular(self, bins: list[str], listed: list[str]) -> None:
        files = ", ".join(f'"bin/mips/{b}": {{}}' for b in listed)
        self.write(self.root / "serve" / "manifest.json", f'{{"version": "{NEW_VER}", "files": {{{files}}}}}\n')
        for b in bins:
            self.write(self.root / "serve" / "bin" / "mips" / b, self.new_files[f"bin/{b}"])

    def installed(self) -> dict[str, str]:
        out = {}
        for p in sorted(self.root.rglob("*")):
            rel = p.relative_to(self.root).as_posix()
            if p.is_file() and not rel.startswith(("serve/", "fakebin/", "tmp/")) and rel != "update.sh":
                out[rel] = md5(p)
        return out

    def run_apply(self, fail_cp: str = "", data_budget: int = 0, cache_budget: int = 0,
                  extra_env: dict | None = None) -> subprocess.CompletedProcess[str]:
        env = {
            "PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin",
            "UPD_SERVE": str(self.root / "serve"),
            "UPD_FAIL_CP": fail_cp,
            "UPD_DATA_DIR": str(self.root / "data"),
            "UPD_DATA_BUDGET": str(data_budget) if data_budget else "",
            "UPD_CACHE_DIR": str(self.root / "cache"),
            "UPD_CACHE_BUDGET": str(cache_budget) if cache_budget else "",
            "UPD_DF_DEV": self.df_dev,
            **(extra_env or {}),
        }
        return subprocess.run(["sh", str(self.script), "apply", REPO], capture_output=True, text=True, timeout=60, env=env)

    def version(self) -> str:
        return (self.data / "VERSION").read_text().strip()

    def leftovers(self) -> list[str]:
        return sorted(p.relative_to(self.root).as_posix() for p in self.root.rglob("*.new"))

    def assert_new_installed(self) -> None:
        for b in BINS:
            self.assertEqual((self.data / "bin" / b).read_text(), self.new_files[f"bin/{b}"], b)
        for s in SCRIPTS:
            self.assertEqual((self.data / s).read_text(), self.new_files[f"scripts/{s}"], s)
        self.assertEqual((self.root / "etc/init.d/rcS.local").read_text(), self.new_files["scripts/rcS.local"])
        self.assertEqual((self.root / "cache/bin/busybox").read_text(), self.new_files["bin/busybox"])
        self.assertEqual((self.data / "cacert.pem").read_text(), "new ca\n")
        self.assertEqual((self.root / "cache/icons.tar.gz").read_text(), "new icons\n")

    def test_usb_setup_uses_only_transferred_files(self):
        self.serve_bundle()
        cache = self.root / "tmp/setup-files.123ABC"
        (self.root / "serve").rename(cache)
        result = self.run_apply(extra_env={"HNG_SETUP_CACHE": str(cache), "HNG_SETUP_SOURCE": REPO})
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assert_new_installed()
        self.assertFalse((cache / "hub_ota.tar.gz").exists())

    def test_usb_setup_missing_files_never_fall_back_to_network(self):
        self.serve_bundle()
        cache = self.root / "tmp/empty"
        cache.mkdir()
        result = self.run_apply(extra_env={"HNG_SETUP_CACHE": str(cache), "HNG_SETUP_SOURCE": REPO})
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.version(), OLD_VER)

    def test_bundle_installs_everything(self):
        self.serve_bundle()
        # what a reboot cleared: old extracted icons and a kept remote image of the old version
        stale = ["tmp/www/assets/icons/tv.png", "tmp/remote_ui.ota.gz", "tmp/remote_manifest.json",
                 "tmp/remote_manifest.json.sig", "tmp/remote_ui-shared.ota.gz", "tmp/remote_ui-shared.ota.channel"]
        for rel in stale + ["tmp/www/index.html"]:
            self.write(self.root / rel, "old\n")
        # the state file each time the flag is removed: running -> restarting, nothing between
        seen = self.root / "flag_removed.log"
        self.write(self.root / "fakebin" / "rm",
                   "#!/bin/sh\n"
                   'for a in "$@"; do case "$a" in */hub_updating.flag) [ -e "$a" ] && '
                   f"sed -n 1p '{self.root}/tmp/hub_update.state' >> '{seen}' ;; esac; done\n"
                   'exec /bin/rm "$@"\n', 0o755)
        # the run id hub_daemon passes: in restarting as in running, and not handed to the services
        self.new_files["scripts/init.sh"] = self.restart_script("new ").replace(
            "#!/bin/sh\n", f"#!/bin/sh\necho \"run:$HARMONY_UPDATE_RUN\" > {self.root}/tmp/restart_env\n", 1)
        self.serve_bundle()
        r = self.run_apply(extra_env={"HARMONY_UPDATE_RUN": "5d1e9b70-run-a"})
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_new_installed()
        self.assertEqual((self.root / "cache/www/index.html.gz").read_text(), "new index\n")
        self.assertEqual(self.version(), NEW_VER)
        # services restarted with the new init.sh, no reboot
        self.assertEqual(self.restarted(), f"new {self.data}/init.sh restart")
        for rel in stale:
            self.assertFalse((self.root / rel).exists(), rel)
        self.assertFalse((self.root / "tmp/www/assets/icons").exists())
        self.assertTrue((self.root / "tmp/www/index.html").exists(), "the rest of /tmp/www stays")
        self.assertIn("Restarting Hub services", r.stdout)
        self.assertRegex((self.root / "tmp" / "hub_update.state").read_text(), f"^state=restarting\nversion={re.escape(NEW_VER)}\nrun=5d1e9b70-run-a\nsince=[0-9]+\n$")
        self.assertEqual(seen.read_text().splitlines(), ["state=restarting"], "the flag goes after restarting is recorded")
        self.assertEqual((self.root / "tmp" / "restart_env").read_text().strip(), "run:", "the id stays with update.sh")
        self.assertFalse((self.root / "tmp" / "hub_updating.flag").exists())
        self.assertTrue((self.data / "bin" / "hub_sntp").is_symlink())
        self.assertTrue((self.data / "bin" / "dropbear").is_symlink())
        self.assertTrue((self.data / "bin" / "dropbearkey").is_symlink())
        self.assertTrue((self.root / "usr" / "sbin" / "dropbearkey").is_symlink())
        self.assertTrue((self.root / "usr" / "sbin" / "scp").is_symlink())
        self.assertEqual(self.leftovers(), [])

    def test_link_dropbear_deduplicates_when_hashes_match(self):
        data_dropbear = self.root / "data" / "dropbearmulti"
        usr_dropbear = self.root / "usr" / "sbin" / "dropbearmulti"
        self.write(data_dropbear, self.new_files["bin/dropbearmulti"], 0o755)
        self.write(usr_dropbear, self.new_files["bin/dropbearmulti"], 0o755)
        self.serve_bundle()
        r = self.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertFalse(data_dropbear.exists(), "/data/dropbearmulti should be removed when matching")
        self.assertFalse(usr_dropbear.exists(), "/usr/sbin/dropbearmulti should be removed when matching")
        self.assertTrue((self.data / "bin" / "dropbear").is_symlink())
        self.assertTrue((self.root / "usr" / "sbin" / "scp").is_symlink())

    def test_link_dropbear_removes_old_copies_once_the_package_server_is_installed(self):
        """A Hub not deduped yet: the copies of the USB root tool differ from the package's server"""
        data_dropbear = self.root / "data" / "dropbearmulti"
        usr_dropbear = self.root / "usr" / "sbin" / "dropbearmulti"
        self.write(data_dropbear, "server of an older release\n", 0o755)
        self.write(usr_dropbear, "#!/bin/sh\n# boot script + server of an older release\n", 0o755)
        self.serve_bundle()
        r = self.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((self.data / "bin" / "dropbearmulti").read_text(), self.new_files["bin/dropbearmulti"])
        self.assertFalse(data_dropbear.exists(), "/data/dropbearmulti stays next to the installed package server")
        self.assertFalse(usr_dropbear.exists())

    def test_older_package_name_still_installed(self):
        """A package that carries bin/dropbearmulti (an older release's layout) installs as before"""
        self.serve_bundle(server_name="bin/dropbearmulti")
        r = self.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((self.data / "bin" / "dropbearmulti").read_text(), self.new_files["bin/dropbearmulti"])

    def test_no_ed25519_user_key_keeps_the_ssh_server(self):
        """The package's server takes Ed25519 user keys only: without one the current server and
        its copies stay, the rest of the release is installed. A comment or another key's comment
        with the word ssh-ed25519 does not count."""
        cases = (("no file", None),
                 ("rsa only", "ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQfake owner\n"),
                 ("commented out", "ssh-rsa AAAAB3Nfake owner\n# ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIFake old\n"),
                 ("word in a comment", "ssh-rsa AAAAB3Nfake replaces ssh-ed25519 key of old pc\n"),
                 # lines that hold an Ed25519 key but that dropbear does not take for it
                 ("Ed25519 key as an RSA key's comment", f"ssh-rsa AAAAB3Nfake {ED_KEY}\n"),
                 ("RSA and Ed25519 lines joined", f"ssh-rsa AAAAB3Nfake owner {ED_KEY}\n"),
                 ("key cut after the prefix", "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI owner\n"))
        for label, keys in cases:
            with self.subTest(keys=label):
                self.tearDown()
                self.setUp()
                if keys is None:
                    self.auth_keys.unlink()
                else:
                    self.auth_keys.write_text(keys)
                old_server = (self.data / "bin" / "dropbearmulti").read_text()
                data_dropbear = self.root / "data" / "dropbearmulti"
                self.write(data_dropbear, "server of an older release\n", 0o755)
                self.serve_bundle()
                r = self.run_apply()
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertEqual((self.data / "bin" / "dropbearmulti").read_text(), old_server)
                self.assertTrue(data_dropbear.exists(), "the old copy must stay while the old server does")
                self.assertIn("dropbearmulti not updated", r.stdout)
                self.assertEqual((self.data / "bin" / "hub_daemon").read_text(), self.new_files["bin/hub_daemon"])
                self.assertEqual(self.version(), NEW_VER)
                # The restart runs in the background. Finish it before the
                # next subtest removes this Hub's temporary directory.
                self.assertTrue(self.restarted().endswith("restart"))
                self.assertEqual(self.leftovers(), [])

    def test_key_with_options_counts(self):
        self.auth_keys.write_text(f'no-port-forwarding {ED_KEY}\n')
        self.serve_bundle()
        r = self.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((self.data / "bin" / "dropbearmulti").read_text(), self.new_files["bin/dropbearmulti"])

    def data_used(self) -> int:
        return sum(p.stat().st_size for p in (self.root / "data").rglob("*") if p.is_file())

    def whole_file_pairs(self) -> dict:
        """installed path -> (old content, new content)"""
        pairs = {self.data / "bin" / b: f"bin/{b}" for b in BINS}
        pairs.update({self.data / s: f"scripts/{s}" for s in SCRIPTS})
        pairs[self.root / "cache/bin/busybox"] = "bin/busybox"
        return {p: (p.read_text(), self.new_files[k]) for p, k in pairs.items()}

    def test_failed_copy_leaves_whole_files_and_old_version(self):
        for failing in ("hub_btstack", "dropbearmulti", "update.sh", "busybox"):
            with self.subTest(failing=failing):
                # each case from the old installation
                self.tearDown()
                self.setUp()
                self.serve_bundle()
                pairs = self.whole_file_pairs()
                r = self.run_apply(fail_cp=failing)
                self.assertNotEqual(r.returncode, 0, r.stdout)
                self.assertNotIn("applied successfully", r.stdout)
                self.assertIn("run the update again", r.stdout)
                self.assertEqual(self.version(), OLD_VER)
                for path, (old, new) in pairs.items():
                    self.assertIn(path.read_text(), (old, new), f"{path.name} cut")
                self.assertEqual(self.leftovers(), [])
                self.assertFalse((self.root / "tmp" / "restarted").exists())
                # Space freed: the same update can be run again and installs everything
                r = self.run_apply()
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assert_new_installed()
                self.assertEqual(self.version(), NEW_VER)

    def test_room_for_one_file_not_all(self):
        """/data has room for one changed file next to the old one, not for all of them"""
        self.serve_bundle()
        # /data files of the package and their installed copies
        targets = {f"bin/{b}": self.data / "bin" / b for b in BINS}
        targets.update({f"scripts/{s}": self.data / s for s in SCRIPTS + ["safe_reboot.sh"]})
        targets["config/cacert.pem"] = self.data / "cacert.pem"
        growth = sum(len(self.new_files[k]) - (p.stat().st_size if p.exists() else 0) for k, p in targets.items())
        largest = max(len(self.new_files[k]) for k in targets)
        # room for the largest new file next to the old ones, after the release is in place
        budget = self.data_used() + growth + largest + 4096
        all_at_once = self.data_used() + sum(len(self.new_files[k]) for k in targets)
        self.assertGreater(all_at_once, budget, "budget must not fit every new file next to the old ones")
        r = self.run_apply(data_budget=budget)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_new_installed()
        self.assertEqual(self.version(), NEW_VER)
        self.assertEqual(self.leftovers(), [])

    # /cache (mtdblock5, 5120 KB) of a Hub on v3.1.0 measured on 2026-11-28: the packed icon
    # archive, BusyBox, the web UI and the modules, 828 KB free
    CACHE_SIZES = {"icons.tar.gz": 1653377, "bin/busybox": 1305656, "modules/all.ko": 361472,
                   "www/assets/index-old.js.gz": 413696, "www/assets/remote_render.wasm.gz": 98304,
                   "www/index.html.gz": 57344, "www/assets/rest.gz": 36864}
    CACHE_FREE = 828 * 1024
    # what update.sh keeps free on flash beyond its estimate (flash_reserve_kb: four 64 KB erase
    # blocks of the fake /proc/mtd, or its default)
    RESERVE = 256 * 1024

    def stock_layout(self) -> None:
        """/data and /cache as two partitions (the stock flash has a "cache" partition in
        /proc/mtd), each with the free space of its byte budget (FAKE_DF)"""
        self.write(self.root / "fakebin/df", FAKE_DF, 0o755)
        self.write(self.root / "proc/mtd", 'dev:    size   erasesize  name\nmtd4: 00500000 00010000 "data"\n'
                                            'mtd5: 00500000 00010000 "cache"\n')
        self.script.write_text(self.script.read_text().replace("/proc/mtd", f"{self.root}/proc/mtd"))

    def full_cache(self, icons: bool = True) -> int:
        """The measured /cache: returns the byte budget that leaves CACHE_FREE free. BusyBox is
        the harness's own stand-in, padded to the real size (update.sh runs it). icons=False: no
        icon archive (nothing update.sh may remove for room)."""
        for rel, size in self.CACHE_SIZES.items():
            if rel == "icons.tar.gz" and not icons:
                continue
            path = self.root / "cache" / rel
            if rel == "bin/busybox":
                self.write(path, FAKE_BUSYBOX + "#" * (size - len(FAKE_BUSYBOX) - 1) + "\n", 0o755)
            else:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"o" * size)
        used = sum(p.stat().st_size for p in (self.root / "cache").rglob("*") if p.is_file())
        # the release's web UI: about the size of the old one, new hashed names
        del self.new_files["www/assets/index-new.js.gz"]
        for rel, size in (("www/assets/index-new.js.gz", 413696), ("www/assets/remote_render.wasm.gz", 98304),
                          ("www/index.html.gz", 57344), ("www/assets/rest.gz", 36864)):
            self.new_files[rel] = "n" * size
        del self.new_files["icons.tar.gz"]  # the OTA package has no icon archive
        return used + self.CACHE_FREE

    def test_full_cache_refused_before_anything_is_written(self):
        """v3.1.0 to v3.1.1: a bin/busybox that differs (only in its banner date) needs a whole
        busybox.new beside the old one, which the full /cache does not have. Before, the
        binaries on /data were installed and the update stopped at busybox.new; now the room
        check refuses it first, names /cache, and nothing changes. No icon archive here: with one,
        the update removes it (test_full_cache_gives_up_the_icon_archive)"""
        budget = self.full_cache(icons=False)
        self.stock_layout()
        self.new_files["bin/busybox"] = FAKE_BUSYBOX + "#" * (self.CACHE_SIZES["bin/busybox"] - len(FAKE_BUSYBOX) - 2) + "x\n"
        self.serve_bundle()
        before = self.installed()
        r = self.run_apply(cache_budget=budget, data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertNotIn("Could not write", r.stdout)
        self.assertRegex(r.stdout, r"\[-\] The update needs about [0-9]+ KB on /cache and 828 KB are free\. "
                                   r"Nothing was changed: free at least [0-9]+ KB on /cache and run the update again\.")
        # /cache holds only the firmware's own files: none of them is offered for removal
        self.assertNotIn("icons.tar.gz", r.stdout)
        self.assertNotIn("you can remove", r.stdout)
        self.assertEqual(self.installed(), before)
        self.assertEqual(self.version(), OLD_VER)
        self.assertEqual(self.leftovers(), [])
        self.assertFalse((self.root / "tmp" / "restarted").exists())

    def test_long_device_name_is_still_checked(self):
        """A device name longer than 20 characters: BusyBox df wraps it onto a line of its own
        unless -P is given. Before, line 2 held no numbers, the check said "not checked" and the
        install stopped at busybox.new; with df -P the full /cache is refused before anything is
        written"""
        budget = self.full_cache(icons=False)
        self.stock_layout()
        self.df_dev = "/dev/mapper/harmony-cache-volume"
        self.new_files["bin/busybox"] = FAKE_BUSYBOX + "#" * (self.CACHE_SIZES["bin/busybox"] - len(FAKE_BUSYBOX) - 2) + "x\n"
        self.serve_bundle()
        before = self.installed()
        r = self.run_apply(cache_budget=budget, data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertNotIn("not checked", r.stdout)
        self.assertNotIn("Could not write", r.stdout)
        self.assertIn("KB on /cache and 828 KB are free", r.stdout)
        self.assertEqual(self.installed(), before)
        self.assertEqual(self.version(), OLD_VER)

    def test_full_cache_gives_up_the_icon_archive(self):
        """The same full /cache with the icon archive: the archive is the last thing that goes
        for room. It is removed only because that makes the update fit, the update installs, and
        the output says how to get it back (build/deploy_hub.py: no update source publishes it)"""
        budget = self.full_cache()
        self.stock_layout()
        self.new_files["bin/busybox"] = FAKE_BUSYBOX + "#" * (self.CACHE_SIZES["bin/busybox"] - len(FAKE_BUSYBOX) - 2) + "x\n"
        self.serve_bundle()
        r = self.run_apply(cache_budget=budget, data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("the icon archive", r.stdout)
        self.assertIn("build/deploy_hub.py", r.stdout)
        self.assertFalse((self.root / "cache/icons.tar.gz").exists())
        self.assertEqual(self.version(), NEW_VER)
        self.assertNotIn("Could not write", r.stdout)

    def test_refusal_names_what_a_user_can_remove(self):
        """The refusal lists the largest entries a user may remove (stock leftovers in /data,
        plugins), not the firmware's own (/data/harmony/bin, the configuration, the copies a factory
        reset restores, the stock Logitech files in /data/resources, the SSH server of the USB root
        tool) nor anything under 64 KB. Before, it listed /data/harmony/* by size: the binaries
        first"""
        self.stock_layout()
        self.serve_bundle()
        big = {"data/resources/DeviceList.json": 300, "data/harmony/plugins/samsung-tv/bin/samsung_tv": 200,
               "data/harmony/plugin-data/samsung-tv/token": 1, "data/loggly/old.log": 100,
               "data/stock_backup/rcS.local.orig": 500, "data/dropbearmulti": 400, "data/luaworks/prefs": 90,
               "data/harmony/config/devices.json": 150, "data/discovery/x": 10}
        for rel, kb in big.items():
            self.write(self.root / rel, "z" * kb * 1024)
        r = self.run_apply(data_budget=self.data_used() + 32 * 1024, cache_budget=64 * 1024 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        line = next(l for l in r.stdout.splitlines() if l.startswith("[-] The update needs"))
        listed = re.search(r"\(largest you can remove: (.*)\) and run", line).group(1)
        names = [e.rsplit(" ", 2)[0].replace(str(self.root), "") for e in listed.split(", ")]
        self.assertEqual(names, ["/data/harmony/plugins/samsung-tv", "/data/loggly"])
        self.assertNotIn("/data/resources", line.replace(str(self.root), ""))

    # A plugin program that waits in RAM during the update (plugins_to_ram), and the Hub light

    def plugin_setup(self, kb: int = 400) -> bytes:
        """One plugin with a kb KB program and its state; the Hub light and meminfo as files"""
        self.stock_layout()
        prog = bytes((i * 37 + 11) % 251 for i in range(kb * 1024))
        self.write(self.data / "plugins/big/manifest.json", '{"id": "big"}\n')
        (self.data / "plugins/big/bin").mkdir(parents=True)
        (self.data / "plugins/big/bin/run").write_bytes(prog)
        self.write(self.data / "plugin-data/big/kv", "fabric keys\n")
        self.write(self.data / "config/settings.json", '{"hub_name": "Hub", "led_mode": "red"}\n')
        self.write(self.root / "sys_led", "4\n")
        self.write(self.root / "proc_meminfo", "MemTotal: 61440 kB\nMemAvailable: 40000 kB\n")
        text = self.script.read_text().replace("/sys/class/input/input0/led", f"{self.root}/sys_led")
        self.script.write_text(text.replace("/proc/meminfo", f"{self.root}/proc_meminfo"))
        self.serve_bundle()
        return prog

    def need_kb(self) -> int:
        """The KB the update needs on /data (a refused run, which changes nothing)"""
        r = self.run_apply(data_budget=self.data_used() + 8 * 1024, cache_budget=64 * 1024 * 1024)
        return int(re.search(r"needs about ([0-9]+) KB on /data", r.stdout).group(1))

    def test_plugin_waits_in_ram_when_that_makes_the_update_fit(self):
        """/data 200 KB short and a 400 KB plugin program: the program waits in RAM, the update
        installs, and the program comes back whole; its state never moves"""
        prog = self.plugin_setup()
        need = self.need_kb()
        self.assertEqual((self.data / "plugins/big/bin/run").read_bytes(), prog, "the probe changed nothing")
        r = self.run_apply(data_budget=self.data_used() + (need - 200) * 1024, cache_budget=64 * 1024 * 1024)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertNotIn("[-]", r.stdout)
        self.assertIn("the program of plugin big waits in RAM", r.stdout)
        self.assertIn("[+] Plugin big is back on flash.", r.stdout)
        self.assert_new_installed()
        self.assertEqual(self.version(), NEW_VER)
        self.assertEqual((self.data / "plugins/big/bin/run").read_bytes(), prog)
        self.assertEqual((self.data / "plugin-data/big/kv").read_text(), "fabric keys\n")
        self.assertFalse((self.data / "ota_plugins_moved").exists())
        self.assertFalse((self.root / "tmp/ota_plugins").exists())
        # put back with the services stopped, then restarted
        for _ in range(50):
            if self.restarted().endswith("restart"):
                break
            subprocess.run(["sleep", "0.1"])
        self.assertEqual(self.restarted(), f"new {self.data}/init.sh restart")
        # blinking until the restarted hub_daemon sets the light again
        self.assertEqual((self.root / "sys_led").read_text().strip(), "10")

    def test_bridge_flash_shortfall_with_matter_sized_program(self):
        """Reproduce a 4.0.5 Hub after rootfs staging. Only the room estimate is fixed."""
        prog = self.plugin_setup(kb=2120)
        text = self.script.read_text()
        self.assertIn("room_need_kb() {", text)
        self.script.write_text(text.replace(
            "room_need_kb() {", 'room_need_kb() {\n  if [ "$2" = data ]; then echo 1944; return 0; fi', 1))
        result = self.run_apply(data_budget=self.data_used() + 1288 * 1024, cache_budget=64 * 1024 * 1024)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("the program of plugin big waits in RAM", result.stdout)
        self.assert_new_installed()
        self.assertEqual((self.data / "plugins/big/bin/run").read_bytes(), prog)
        self.assertEqual((self.data / "plugin-data/big/kv").read_text(), "fabric keys\n")
        self.assertFalse((self.data / "ota_plugins_moved").exists())

    def test_plugin_stays_when_ram_is_short(self):
        """Too little RAM to hold the program: nothing moves, the refusal names the plugin, and the
        light goes back to the led_mode colour (red)"""
        prog = self.plugin_setup()
        need = self.need_kb()
        self.write(self.root / "proc_meminfo", "MemTotal: 30720 kB\nMemAvailable: 6000 kB\n")
        before = self.installed()
        r = self.run_apply(data_budget=self.data_used() + (need - 200) * 1024, cache_budget=64 * 1024 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertNotIn("waits in RAM", r.stdout)
        self.assertIn("largest you can remove: " + str(self.data / "plugins/big"), r.stdout)
        self.assertEqual(self.installed(), before)
        self.assertEqual((self.data / "plugins/big/bin/run").read_bytes(), prog)
        self.assertEqual((self.root / "sys_led").read_text().strip(), "1")

    def test_plugin_not_moved_when_it_would_not_fit_anyway(self):
        """/data short by more than the plugin frees: refused with nothing moved"""
        prog = self.plugin_setup(kb=100)
        need = self.need_kb()
        before = self.installed()
        r = self.run_apply(data_budget=self.data_used() + (need - 200) * 1024, cache_budget=64 * 1024 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertNotIn("waits in RAM", r.stdout)
        self.assertRegex(r.stdout, r"\[-\] The update needs about [0-9]+ KB on /data")
        self.assertEqual(self.installed(), before)
        self.assertEqual((self.data / "plugins/big/bin/run").read_bytes(), prog)

    def test_plugin_left_in_ram_by_a_killed_run_comes_back(self):
        """A run killed while a program waited in RAM: the next run puts it back first; a program
        whose RAM copy a restart took is reported, its state kept"""
        prog = self.plugin_setup()
        (self.root / "tmp/ota_plugins").mkdir(parents=True)
        (self.data / "plugins/big").rename(self.root / "tmp/ota_plugins/big")
        self.write(self.data / "plugin-data/gone/kv", "other keys\n")
        self.write(self.data / "ota_plugins_moved", "big 0\ngone 1\n")
        r = self.run_apply(cache_budget=64 * 1024 * 1024, data_budget=self.data_used() + 16 * 1024 * 1024)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((self.data / "plugins/big/bin/run").read_bytes(), prog)
        self.assertIn("Plugin gone was not put back", r.stdout)
        self.assertEqual((self.data / "plugin-data/gone/kv").read_text(), "other keys\n")
        self.assertFalse((self.data / "ota_plugins_moved").exists())

    def test_full_data_refused_names_data(self):
        """/data without room for the new binaries: refused before anything is written, the
        message names /data"""
        self.stock_layout()
        self.serve_bundle()
        before = self.installed()
        r = self.run_apply(data_budget=self.data_used() + 32 * 1024, cache_budget=64 * 1024 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertRegex(r.stdout, r"\[-\] The update needs about [0-9]+ KB on /data and [0-9]+ KB are free\. Nothing was changed")
        self.assertEqual(self.installed(), before)

    def test_stopped_part_way_finishes_when_the_rest_fits(self):
        """A Hub that stopped part way through the same release (its binaries new, VERSION old)
        with 10 KB left on /data: the files already installed need no room, so the check
        passes and the rerun completes"""
        budget = self.full_cache()
        self.stock_layout()
        del self.new_files["bin/busybox"]
        for b in BINS:
            self.write(self.data / "bin" / b, self.new_files[f"bin/{b}"], 0o755)
        for s in SCRIPTS:
            self.write(self.data / s, self.new_files[f"scripts/{s}"], 0o755)
        self.write(self.data / "safe_reboot.sh", self.new_files["scripts/safe_reboot.sh"], 0o755)
        self.write(self.root / "etc/init.d/rcS.local", self.new_files["scripts/rcS.local"], 0o755)
        self.write(self.data / "cacert.pem", self.new_files["config/cacert.pem"])
        self.serve_bundle()
        # less than the 64 KB margin: nothing goes to /data, so it needs nothing there
        r = self.run_apply(cache_budget=budget, data_budget=self.data_used() + 10 * 1024)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.version(), NEW_VER)
        self.assertEqual(self.leftovers(), [])

    def test_old_bundles_and_styles_are_replaced(self):
        """Step E removes the installed hashed bundles (index-*.js, web-*.js, among them the
        language chunk web-languages-*.js) and style sheets (index-*.css: before, old ones stayed)
        before it copies the package's web UI"""
        old = ("index-old.js.gz", "web-old.js.gz", "web-languages-old.js.gz", "index-old.css.gz")
        for name in old:
            self.write(self.root / "cache/www/assets" / name, "old\n")
        self.new_files["www/assets/index-new.css.gz"] = "new css\n"
        self.new_files["www/assets/web-languages-new.js.gz"] = "new languages\n"
        self.serve_bundle()
        r = self.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        for name in old:
            self.assertFalse((self.root / "cache/www/assets" / name).exists(), name)
        for name in ("index-new.js.gz", "index-new.css.gz", "web-languages-new.js.gz"):
            self.assertTrue((self.root / "cache/www/assets" / name).exists(), name)

    def test_full_cache_package_without_busybox(self):
        """A package without bin/busybox (the v4 package, scripts/publish_ota.py): the room check
        passes on both partitions, the installed BusyBox and icon archive stay untouched, the web
        UI fits, the update completes"""
        budget = self.full_cache()
        self.stock_layout()
        del self.new_files["bin/busybox"]
        self.serve_bundle()
        bb = (self.root / "cache/bin/busybox").read_bytes()
        icons = md5(self.root / "cache/icons.tar.gz")
        r = self.run_apply(cache_budget=budget, data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertNotIn("not checked", r.stdout)
        self.assertEqual((self.root / "cache/bin/busybox").read_bytes(), bb)
        self.assertEqual(md5(self.root / "cache/icons.tar.gz"), icons)
        self.assertEqual((self.root / "cache/www/assets/index-new.js.gz").read_text(), self.new_files["www/assets/index-new.js.gz"])
        self.assertFalse((self.root / "cache/www/assets/index-old.js.gz").exists())
        self.assertEqual((self.data / "bin/hub_daemon").read_text(), self.new_files["bin/hub_daemon"])
        self.assertEqual(self.version(), NEW_VER)
        self.assertEqual(self.leftovers(), [])

    # the web UI of the published ota4 package (2026-11-28): 11 files, 603056 bytes
    OTA4_WWW = {"index.html.gz": 55564, "favicon.png": 8674, "assets/index-CkvtkMDy.js.gz": 396919,
                "assets/index-vFdYY64e.css.gz": 10966, "assets/web-C_i6qeyM.js.gz": 540,
                "assets/web-BZiN7ClM.js.gz": 456, "assets/favicon-CEo-G7Yu.png": 8674,
                "assets/remote_render.wasm.gz": 98134, "assets/remote_preview.js.gz": 5212,
                "assets/remote_render.js.gz": 17758, "assets/icons/switch.png": 159}
    # du as on the Hub: 4 KB pages for a file in /tmp (RAM), 512-byte blocks on JFFS2
    FAKE_DU = """#!/bin/sh
for p; do
  case "$p" in -*) continue ;; esac
  case "$p" in "$UPD_TMP_DIR"/*) b=4096 ;; *) b=512 ;; esac
  kb=$(find "$p" -type f -printf '%s\\n' | awk -v b=$b '{ s += int(($1 + b - 1) / b) * b } END { print int((s + 1023) / 1024) }')
  printf '%s\\t%s\\n' "$kb" "$p"
done
"""

    def test_unchanged_web_ui_needs_no_room(self):
        """The release's web UI equals the installed one (the published ota4 files): nothing is
        written, so /cache needs nothing. Before, du compared 4 KB pages in /tmp with 512-byte
        blocks on JFFS2: 616 against 592 KB, 24 KB of "growth", and a /cache with 40 KB free was
        refused (88 KB needed)"""
        self.full_cache()
        self.stock_layout()
        self.write(self.root / "fakebin/du", self.FAKE_DU, 0o755)
        for rel in [r for r in self.new_files if r.startswith("www/")]:
            del self.new_files[rel]
        for f in (self.root / "cache/www").rglob("*"):
            if f.is_file():
                f.unlink()
        for rel, size in self.OTA4_WWW.items():
            body = "".join(chr(97 + (i * 7 + len(rel)) % 26) for i in range(size))
            self.new_files["www/" + rel] = body
            self.write(self.root / "cache/www" / rel, body)
        del self.new_files["bin/busybox"]
        self.serve_bundle()
        used = sum(f.stat().st_size for f in (self.root / "cache").rglob("*") if f.is_file())
        budget = used + 40 * 1024
        r = self.run_apply(cache_budget=budget, data_budget=self.data_used() + 4 * 1024 * 1024,
                           extra_env={"UPD_TMP_DIR": str(self.root / "tmp")})
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertNotIn("on /cache", r.stdout)
        self.assertEqual(self.version(), NEW_VER)

    def test_new_app_replaced_whole(self):
        """The new app (www/app, served at /app/) replaces the installed one whole: its old hashed
        bundle goes, and counts as freed in the room check (/cache has no room for both)"""
        self.stock_layout()
        self.write(self.root / "cache/www/app/index.html.gz", "old app\n")
        self.write(self.root / "cache/www/app/assets/index-old-app.js.gz", "o" * 300 * 1024)
        self.new_files["www/app/index.html.gz"] = "new app\n"
        self.new_files["www/app/assets/index-new-app.js.gz"] = "n" * 300 * 1024
        del self.new_files["bin/busybox"]
        self.serve_bundle()
        used = sum(f.stat().st_size for f in (self.root / "cache").rglob("*") if f.is_file())
        r = self.run_apply(cache_budget=used + 100 * 1024 + self.RESERVE, data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((self.root / "cache/www/app/index.html.gz").read_text(), "new app\n")
        self.assertTrue((self.root / "cache/www/app/assets/index-new-app.js.gz").exists())
        self.assertFalse((self.root / "cache/www/app/assets/index-old-app.js.gz").exists())
        self.assertEqual((self.root / "cache/www/index.html.gz").read_text(), "new index\n")
        self.assertEqual(self.version(), NEW_VER)

    def test_web_ui_without_the_new_app_removes_it(self):
        """A web UI without the app (an older version) leaves no app newer than itself at /app/,
        and the app's files count as freed in the room check"""
        self.stock_layout()
        self.write(self.root / "cache/www/app/index.html.gz", "old app\n")
        self.write(self.root / "cache/www/app/assets/index-old-app.js.gz", "o" * 300 * 1024)
        self.new_files["www/assets/index-big.js.gz"] = "n" * 300 * 1024
        del self.new_files["bin/busybox"]
        self.serve_bundle()
        used = sum(f.stat().st_size for f in (self.root / "cache").rglob("*") if f.is_file())
        r = self.run_apply(cache_budget=used + 100 * 1024 + self.RESERVE, data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertFalse((self.root / "cache/www/app").exists())
        self.assertEqual((self.root / "cache/www/index.html.gz").read_text(), "new index\n")
        self.assertEqual(self.version(), NEW_VER)

    def test_room_check_follows_the_peak(self):
        """The check asks for the highest point of the one-at-a-time install (plus 64 KB), not
        for every new file at once: /data with room for the largest new file beside the others
        and the margin passes; 60 KB less is refused before anything is written"""
        self.stock_layout()
        self.serve_bundle()
        targets = {f"bin/{b}": self.data / "bin" / b for b in BINS}
        targets.update({f"scripts/{s}": self.data / s for s in SCRIPTS + ["safe_reboot.sh"]})
        targets["config/cacert.pem"] = self.data / "cacert.pem"
        growth = sum(len(self.new_files[k]) - (p.stat().st_size if p.exists() else 0) for k, p in targets.items())
        largest = max(len(self.new_files[k]) for k in targets)
        fits = self.data_used() + growth + largest + 68 * 1024 + self.RESERVE
        all_at_once = self.data_used() + sum(len(self.new_files[k]) for k in targets)
        self.assertGreater(all_at_once, fits - self.RESERVE)
        before = self.installed()
        r = self.run_apply(data_budget=fits - 60 * 1024, cache_budget=64 * 1024 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("on /data", r.stdout)
        self.assertEqual(self.installed(), before)
        r = self.run_apply(data_budget=fits, cache_budget=64 * 1024 * 1024)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_new_installed()
        self.assertEqual(self.version(), NEW_VER)

    APPLETS = ("hub_sntp",)

    def published_applets(self, size: int = 188824) -> None:
        """The binaries as every published package carries them: hub_sntp
        is a byte-identical copy of hub_util"""
        util = FAKE_HUB_UTIL + "# new\n"
        util += "#" * (size - len(util) - 1) + "\n"
        self.new_files["bin/hub_util"] = util
        for a in self.APPLETS:
            self.new_files[f"bin/{a}"] = util

    def test_applet_links_need_no_room_and_stay_links(self):
        """An installed Hub: the three applets are links to hub_util (link_hub_util). The package's
        copies of hub_util are not written over them and need no room. Before, each counted as a
        full copy (553 KB on /data on every update) and was written, only to become a link again:
        a /data with room for the release but not for the three copies was refused"""
        self.stock_layout()
        self.published_applets()
        for a in self.APPLETS:
            (self.data / "bin" / a).symlink_to(self.data / "bin/hub_util")
        self.serve_bundle()
        targets = {f"bin/{b}": self.data / "bin" / b for b in BINS}
        targets.update({f"scripts/{s}": self.data / s for s in SCRIPTS + ["safe_reboot.sh"]})
        targets["config/cacert.pem"] = self.data / "cacert.pem"
        growth = sum(len(self.new_files[k]) - (p.stat().st_size if p.exists() else 0) for k, p in targets.items())
        largest = max(len(self.new_files[k]) for k in targets)
        fits = self.data_used() + growth + largest + 68 * 1024 + self.RESERVE
        self.assertGreater(3 * len(self.new_files["bin/hub_util"]), 68 * 1024 * 4)
        r = self.run_apply(data_budget=fits, cache_budget=64 * 1024 * 1024)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertNotIn("on /data", r.stdout)
        self.assertEqual((self.data / "bin/hub_util").read_text(), self.new_files["bin/hub_util"])
        for a in self.APPLETS:
            self.assertTrue((self.data / "bin" / a).is_symlink(), a)
            self.assertEqual((self.data / "bin" / a).read_text(), self.new_files["bin/hub_util"], a)
        self.assertEqual(self.version(), NEW_VER)
        self.assertEqual(self.leftovers(), [])

    def test_applets_as_files_still_installed(self):
        """A first install (the applet is a regular file, no link yet): link_hub_util makes it a link"""
        self.published_applets(size=4096)
        self.write(self.data / "bin/hub_sntp", "old hub_sntp\n", 0o755)
        self.serve_bundle()
        r = self.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        for a in self.APPLETS:
            self.assertTrue((self.data / "bin" / a).is_symlink(), a)
        self.assertEqual(self.version(), NEW_VER)

    def test_dropbear_link_to_the_same_server_stays(self):
        """The Linux 6.18 layout: /data/harmony/bin/dropbearmulti is a link to the root file
        system's /usr/sbin/dropbearmulti (build/kernel6/rc.sh). When that is the package's server,
        the link stays and its target is not removed as a duplicate (before: the link became a
        300 KB copy and link_dropbear deleted the target). A link to another build (the root file
        system's dynamic dropbear, today) still gets the package's copy, as before."""
        for same in (True, False):
            with self.subTest(same=same):
                self.tearDown()
                self.setUp()
                usr = self.root / "usr/sbin/dropbearmulti"
                dest = self.data / "bin/dropbearmulti"
                self.write(usr, self.new_files["bin/dropbearmulti"] if same else "dynamic dropbear\n", 0o755)
                dest.unlink()
                dest.symlink_to(usr)
                self.serve_bundle()
                r = self.run_apply()
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertEqual(dest.read_text(), self.new_files["bin/dropbearmulti"])
                if same:
                    self.assertTrue(dest.is_symlink())
                    self.assertTrue(usr.exists(), "the link's own target was removed")
                else:
                    self.assertFalse(dest.is_symlink())
                self.assertTrue((self.data / "bin" / "dropbear").is_symlink())
                self.assertEqual(self.version(), NEW_VER)

    def test_usb_web_retry_keeps_identical_assets_and_repairs_partial_files(self):
        self.serve_bundle()
        asset = self.root / "cache/www/assets/index-new.js.gz"
        self.write(asset, self.new_files["www/assets/index-new.js.gz"])
        os.utime(asset, (100, 100))
        self.write(self.root / "cache/www/index.html.gz", "partial")
        cache = self.root / "tmp/setup-files.123ABC"
        (self.root / "serve").rename(cache)
        result = self.run_apply(extra_env={"HNG_SETUP_CACHE": str(cache), "HNG_SETUP_SOURCE": REPO})
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(asset.stat().st_mtime, 100)
        self.assertEqual((self.root / "cache/www/index.html.gz").read_text(), "new index\n")

    def test_usb_retry_after_partial_web_copy_on_shared_flash(self):
        """2,912 KiB free, signed root still in RAM, stock icons on the same partition."""
        del self.new_files["icons.tar.gz"]
        self.serve_bundle()
        archive = self.root / "cache/icons.tar.gz"
        archive.write_bytes(b"i" * (2048 * 1024))
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        self.write(self.root / "fakebin/df", f"""#!/bin/sh
free=2912
[ -f '{archive}' ] || free=4960
echo 'Filesystem 1K-blocks Used Available Use% Mounted on'
echo "/dev/mtdblock4 10176 0 $free 0% /overlay"
""", 0o755)
        # Simulate the kernel download and handoff, keeping the real combined
        # room check. No image is flashed by this harness.
        script = self.script.read_text().replace(
            "if ! kernel6_fetch; then", "K6=1; K6_DEFER_KB=2780; if false; then", 1
        ).replace("kernel6_store() {", "kernel6_store() { K6=0; return 0;", 1)
        self.script.write_text(script)
        cache = self.root / "tmp/setup-files.123ABC"
        (self.root / "serve").rename(cache)
        result = self.run_apply(extra_env={
            "HNG_SETUP_CACHE": str(cache), "HNG_SETUP_SOURCE": REPO, "HNG_SETUP_ICONS": digest,
        })
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Setup saved the icon archive", result.stdout)
        self.assertEqual(self.version(), NEW_VER)
        self.assertTrue(self.restarted().endswith("restart"))

    def test_usb_space_recovery_requires_the_exact_saved_icons(self):
        budget = self.full_cache()
        self.stock_layout()
        self.new_files["bin/busybox"] = FAKE_BUSYBOX + "#" * (self.CACHE_SIZES["bin/busybox"] - len(FAKE_BUSYBOX) - 2) + "x\n"
        self.serve_bundle()
        archive = self.root / "cache/icons.tar.gz"
        link = self.data / "icons.tar.gz"
        link.symlink_to(archive)
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        cache = self.root / "tmp/setup-files.123ABC"
        (self.root / "serve").rename(cache)
        bundle = (cache / "hub_ota.tar.gz").read_bytes()
        for pin in ("", "0" * 64, digest):
            env = {"HNG_SETUP_CACHE": str(cache), "HNG_SETUP_SOURCE": REPO, "HNG_SETUP_ICONS": pin}
            result = self.run_apply(cache_budget=budget, data_budget=self.data_used() + 4 * 1024 * 1024, extra_env=env)
            if pin != digest:
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertEqual(hashlib.sha256(archive.read_bytes()).hexdigest(), digest)
                self.assertEqual(self.version(), OLD_VER)
                (cache / "hub_ota.tar.gz").write_bytes(bundle)
            else:
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertFalse(archive.exists())
                self.assertTrue(link.is_symlink())
                self.assertEqual(self.version(), NEW_VER)

    def test_web_ui_failure_keeps_version(self):
        self.serve_bundle()
        r = self.run_apply(fail_cp="www")
        self.assertIn("WebUI bundle could not be copied: no space left.", r.stdout)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertEqual(self.version(), OLD_VER)
        self.assertFalse((self.root / "tmp" / "restarted").exists())
        self.assertEqual(self.leftovers(), [])
        # The retry is not refused as "not newer"
        r = self.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.version(), NEW_VER)

    def test_modular_fallback(self):
        listed = ["hub_util", "hub_daemon", "hub_rf", "hub_btstack"]
        before = self.installed()
        # hub_rf listed by the release but not downloadable: nothing installed
        self.serve_modular(["hub_util", "hub_daemon", "hub_btstack"], listed)
        r = self.run_apply()
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertEqual(self.installed(), before)
        self.assertEqual(self.version(), OLD_VER)
        # All there, but the flash fills up on hub_rf: stopped there, every file whole, old version
        self.serve_modular(listed, listed)
        r = self.run_apply(fail_cp="hub_rf")
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertEqual((self.data / "bin" / "hub_rf").read_text(), "old hub_rf\n" * 5000)
        self.assertEqual(self.version(), OLD_VER)
        self.assertEqual(self.leftovers(), [])
        # Retry with space: all four installed
        r = self.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        for b in listed:
            self.assertEqual((self.data / "bin" / b).read_text(), self.new_files[f"bin/{b}"], b)
        self.assertEqual(self.version(), NEW_VER)

    def test_modular_fallback_checks_the_room_first(self):
        """No package: the binaries one by one (bin/mips/*, still published on ota, ota4 and
        ota-beta). /data without room for them is refused before anything is written, as for the
        package; before, the fallback installed binaries until the flash was full and stopped
        half way"""
        self.stock_layout()
        listed = ["hub_util", "hub_daemon", "hub_rf", "hub_btstack"]
        self.serve_modular(listed, listed)
        before = self.installed()
        r = self.run_apply(data_budget=self.data_used() + 40 * 1024, cache_budget=64 * 1024 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("Falling back to modular", r.stdout)
        self.assertNotIn("Could not write", r.stdout)
        self.assertRegex(r.stdout, r"\[-\] The update needs about [0-9]+ KB on /data and [0-9]+ KB are free\. Nothing was changed")
        self.assertEqual(self.installed(), before)
        self.assertEqual(self.version(), OLD_VER)
        self.assertEqual(self.leftovers(), [])

    def test_modular_fallback_checks_room_before_replacing_web_assets(self):
        """Preflight reserves the new bundle without relying on stale files being removed.
        A refusal leaves the installed UI intact. Success replaces old chunks and the preview."""
        self.stock_layout()
        listed = ["hub_util", "hub_daemon"]
        self.serve_modular(listed, listed)
        self.write(self.root / "cache/www/assets/index-old.js.gz", "o" * 300 * 1024)
        self.write(self.root / "cache/www/app/index.html.gz", "old app\n")
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w:gz") as tar:
            data = b"n" * (300 * 1024)
            info = tarfile.TarInfo("assets/index-new.js.gz")
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
        (self.root / "serve/www.tar.gz").write_bytes(buf.getvalue())
        used = sum(f.stat().st_size for f in (self.root / "cache").rglob("*") if f.is_file())
        before = self.installed()
        r = self.run_apply(data_budget=self.data_used() + 4 * 1024 * 1024, cache_budget=used + 200 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("KB on /cache", r.stdout)
        self.assertEqual(self.installed(), before)
        self.assertTrue((self.root / "cache/www/app/index.html.gz").exists())
        self.assertEqual((self.root / "cache/www/assets/index-old.js.gz").read_bytes(), b"o" * (300 * 1024))
        self.assertFalse((self.root / "cache/www/assets/index-new.js.gz").exists())
        # With room, the new root app supersedes both the hashed bundle and the /app/ preview.
        r = self.run_apply(data_budget=self.data_used() + 4 * 1024 * 1024, cache_budget=used + 400 * 1024 + self.RESERVE)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((self.root / "cache/www/assets/index-new.js.gz").read_bytes(), data)
        self.assertFalse((self.root / "cache/www/assets/index-old.js.gz").exists())
        self.assertFalse((self.root / "cache/www/app").exists())
        self.assertEqual(self.version(), NEW_VER)

    def test_modular_fallback_keeps_old_chunks_when_unpack_fails(self):
        """A web UI archive that cannot be unpacked leaves the installed chunks in place, so the
        old index.html still loads"""
        self.stock_layout()
        listed = ["hub_util", "hub_daemon"]
        self.serve_modular(listed, listed)
        self.write(self.root / "cache/www/assets/index-old.js.gz", "old\n")
        self.write(self.root / "cache/www/app/index.html.gz", "old app\n")
        (self.root / "serve/www.tar.gz").write_bytes(b"\x1f\x8b not a whole archive")
        r = self.run_apply(data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertIn("could not be unpacked", r.stdout)
        self.assertEqual((self.root / "cache/www/assets/index-old.js.gz").read_text(), "old\n")
        self.assertTrue((self.root / "cache/www/app/index.html.gz").exists())

    def test_modular_fallback_keeps_the_web_ui_when_it_cannot_be_unpacked(self):
        """The new app is the Hub's web page: a www.tar.gz that does not unpack leaves it there"""
        self.stock_layout()
        listed = ["hub_util", "hub_daemon"]
        self.serve_modular(listed, listed)
        self.write(self.root / "cache/www/app/index.html.gz", "old app\n")
        self.write(self.root / "cache/www/app/assets/index-old-app.js.gz", "old chunk\n")
        (self.root / "serve/www.tar.gz").write_bytes(b"\x1f\x8b not a whole archive")
        r = self.run_apply(data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertIn("could not be unpacked", r.stdout)
        self.assertEqual((self.root / "cache/www/app/index.html.gz").read_text(), "old app\n")
        self.assertTrue((self.root / "cache/www/app/assets/index-old-app.js.gz").exists())
        self.assertNotEqual(self.version(), NEW_VER)

    def test_modular_fallback_writes_the_start_pages_last(self):
        """The flash fills up at a file of the new app: the start pages are still the old ones and so
        is every file they name, and the same update installs everything once there is room"""
        self.stock_layout()
        listed = ["hub_util", "hub_daemon"]
        self.serve_modular(listed, listed)
        new = self.root / "www-new"
        www = self.root / "cache/www"
        files = {"index.html.gz": "new\n", "app/index.html.gz": "new app\n",
                 "app/assets/shared.js.gz": "shared chunk\n", "app/assets/index-new-app.js.gz": "new chunk\n"}
        for rel, text in files.items():
            self.write(new / rel, text)
        # the order of scripts/publish_ota.py: a folder's own files before its subfolders
        subprocess.run(["tar", "-czf", str(self.root / "serve/www.tar.gz"), "-C", str(new), *files], check=True)
        old = {"index.html.gz": "old\n", "app/index.html.gz": "old app\n",
               "app/assets/shared.js.gz": "shared chunk\n", "app/assets/index-old-app.js.gz": "old chunk\n"}
        for rel, text in old.items():
            self.write(www / rel, text)
        budget = self.data_used() + 4 * 1024 * 1024
        for failing in ("index-new-app.js.gz", "index.html.gz"):
            with self.subTest(failing=failing):
                r = self.run_apply(fail_cp=failing, data_budget=budget)
                self.assertIn("could not be unpacked", r.stdout)
                for rel, text in old.items():
                    self.assertEqual((www / rel).read_text(), text, rel)
                self.assertEqual(self.leftovers(), [])
                self.assertNotEqual(self.version(), NEW_VER)
        r = self.run_apply(data_budget=budget)
        self.assertIn("WebUI bundle updated", r.stdout)
        for rel, text in files.items():
            self.assertEqual((www / rel).read_text(), text, rel)
        self.assertFalse((www / "app/assets/index-old-app.js.gz").exists())

    def test_modular_fallback_replaces_the_new_app(self):
        """Once unpacked, the files of the old app that the new one does not have are gone"""
        self.stock_layout()
        listed = ["hub_util", "hub_daemon"]
        self.serve_modular(listed, listed)
        new = self.root / "www-new"
        self.write(new / "index.html.gz", "new\n")
        self.write(new / "app/index.html.gz", "new app\n")
        self.write(new / "app/assets/index-new-app.js.gz", "new chunk\n")
        subprocess.run(["tar", "-czf", str(self.root / "serve/www.tar.gz"), "-C", str(new), "."], check=True)
        self.write(self.root / "cache/www/app/index.html.gz", "old app\n")
        self.write(self.root / "cache/www/app/assets/index-old-app.js.gz", "old chunk\n")
        r = self.run_apply(data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertIn("WebUI bundle updated", r.stdout)
        self.assertEqual((self.root / "cache/www/app/index.html.gz").read_text(), "new app\n")
        self.assertTrue((self.root / "cache/www/app/assets/index-new-app.js.gz").exists())
        self.assertFalse((self.root / "cache/www/app/assets/index-old-app.js.gz").exists())

    def test_modular_fallback_keeps_the_applet_links(self):
        """The fallback downloads hub_sntp too (copy of hub_util):
        over its link it is not written and needs no room"""
        self.published_applets()
        for a in self.APPLETS:
            (self.data / "bin" / a).symlink_to(self.data / "bin/hub_util")
        listed = ["hub_util", "hub_daemon", *self.APPLETS]
        self.serve_modular(listed, listed)
        calls = self.root / "tmp/cp_calls"
        self.write(self.root / "fakebin/cp", FAKE_CP.replace("#!/bin/sh\n", f"#!/bin/sh\necho \"$*\" >> {calls}\n", 1), 0o755)
        r = self.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        log = calls.read_text()
        self.assertIn("/bin/hub_util.new", log)
        for a in self.APPLETS:
            self.assertNotIn(f"/bin/{a}.new", log, a)
            self.assertTrue((self.data / "bin" / a).is_symlink(), a)
        self.assertEqual(self.version(), NEW_VER)

    def test_bundle_only_release_is_refused(self):
        """A signed "ota_installable": false (publish_ota.py --install-tool-only) and another
        major version: refused after the signature check, nothing installed"""
        self.serve_bundle()
        before = self.installed()
        for manifest in (f'{{"version": "{NEW_VER}", "ota_installable": false, "files": {{}}}}\n',
                         '{"version": "4.0.0", "files": {}}\n'):
            self.write(self.root / "serve" / "manifest.json", manifest)
            r = self.run_apply()
            self.assertNotEqual(r.returncode, 0, r.stdout)
            self.assertIn("release bundle", r.stdout)
            self.assertIn("Nothing was changed", r.stdout)
            self.assertEqual(self.installed(), before)
            self.assertEqual(self.version(), OLD_VER)

    def test_archive_removed_before_room_check(self):
        """hub_ota.tar.gz is removed from tmpfs right after tar -xzf, before install_room_check"""
        self.serve_bundle()
        seen = self.root / "tmp" / "tarball_during_df"
        df_wrap = self.root / "fakebin" / "df"
        df_wrap.write_text(
            f"#!/bin/sh\n"
            f"if [ -e '{self.root}/tmp/ota_update/hub_ota.tar.gz' ]; then echo present; else echo gone; fi >> '{seen}'\n"
            f"exec /bin/df \"$@\"\n"
        )
        df_wrap.chmod(0o755)
        r = self.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        lines = seen.read_text().splitlines()
        self.assertTrue(lines, "df was not called")
        self.assertTrue(all(l == "gone" for l in lines), lines)

    def test_room_measure_failure_refused(self):
        """An OOM-killed install_room_kb or flash_reserve_kb is refused cleanly in both layouts"""
        for fn in ("install_room_kb", "flash_reserve_kb"):
            for stock in (False, True):
                with self.subTest(fn=fn, stock=stock):
                    self.tearDown()
                    self.setUp()
                    if stock:
                        self.stock_layout()
                    self.serve_bundle()
                    before = self.installed()
                    text = self.script.read_text()
                    self.script.write_text(text.replace(f"{fn}() {{\n", f"{fn}() {{\n  return 137\n", 1))
                    r = self.run_apply(
                        data_budget=self.data_used() + 4 * 1024 * 1024,
                        cache_budget=64 * 1024 * 1024,
                    )
                    self.assertNotEqual(r.returncode, 0, r.stdout)
                    self.assertIn(
                        "[-] Could not measure the flash space the update needs. Nothing was changed: restart the Hub and run the update again.",
                        r.stdout,
                    )
                    self.assertEqual(r.stderr, "")
                    self.assertEqual(self.installed(), before)
                    self.assertEqual(self.version(), OLD_VER)

    def test_room_measure_failure_in_drop_icons_keeps_archive(self):
        """If ICONS_GONE=1 room_need_kb answers nothing, drop_icons refuses and keeps the archive"""
        budget = self.full_cache()
        self.stock_layout()
        self.new_files["bin/busybox"] = FAKE_BUSYBOX + "#" * (self.CACHE_SIZES["bin/busybox"] - len(FAKE_BUSYBOX) - 2) + "x\n"
        self.serve_bundle()
        before = self.installed()
        text = self.script.read_text()
        self.script.write_text(
            text.replace(
                "install_room_kb() {\n",
                'install_room_kb() {\n  [ -n "$ICONS_GONE" ] && return 137\n',
                1,
            )
        )
        r = self.run_apply(cache_budget=budget, data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertEqual(r.stderr, "")
        self.assertTrue((self.root / "cache/icons.tar.gz").exists())
        self.assertEqual(self.installed(), before)
        self.assertEqual(self.version(), OLD_VER)

    def test_room_measure_failure_after_drop_icons(self):
        """If install_room_kb fails after drop_icons removed the icon archive, say so"""
        budget = self.full_cache()
        self.stock_layout()
        self.new_files["bin/busybox"] = FAKE_BUSYBOX + "#" * (self.CACHE_SIZES["bin/busybox"] - len(FAKE_BUSYBOX) - 2) + "x\n"
        self.serve_bundle()
        before = self.installed()
        text = self.script.read_text()
        self.script.write_text(
            text.replace(
                "install_room_kb() {\n",
                f"install_room_kb() {{\n  [ ! -e '{self.root}/cache/icons.tar.gz' ] && [ -z \"$ICONS_GONE\" ] && return 137\n",
                1,
            )
        )
        r = self.run_apply(cache_budget=budget, data_budget=self.data_used() + 4 * 1024 * 1024)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertEqual(r.stderr, "")
        self.assertFalse((self.root / "cache/icons.tar.gz").exists())
        self.assertIn(
            "[-] Could not measure the flash space the update needs. The icon archive was removed (see above); nothing else was changed. Restart the Hub and run the update again.",
            r.stdout,
        )
        self.assertNotIn("Nothing was changed", r.stdout)
        before.pop("cache/icons.tar.gz", None)
        self.assertEqual(self.installed(), before)
        self.assertEqual(self.version(), OLD_VER)

    def run_repair(self) -> subprocess.CompletedProcess[str]:
        env = {"PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin", "UPD_SERVE": str(self.root / "serve")}
        return subprocess.run(["sh", str(self.script), "repair-tls", REPO], capture_output=True, text=True,
                              timeout=60, env=env)

    def serve_repair(self, lib: bool = True, listed: bool = True) -> None:
        """The installed release (OLD_VER) with hub_fetch and the library as files of their own"""
        files = '"bin/mips/hub_fetch": {}' + (', "lib/libbearssl.so.0": {}' if listed else "")
        self.write(self.root / "serve" / "manifest.json", f'{{"version": "{OLD_VER}", "files": {{{files}}}}}\n')
        self.write(self.root / "serve" / "bin" / "mips" / "hub_fetch", "fetch\n")
        if lib:
            self.write(self.root / "serve" / "lib" / "libbearssl.so.0", "lib\n")

    def test_repair_tls_installs_both(self):
        self.serve_repair()
        r = self.run_repair()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((self.data / "bin" / "hub_fetch").read_text(), "fetch\n")
        self.assertEqual((self.data / "lib" / "libbearssl.so.0").read_text(), "lib\n")

    def test_repair_tls_not_done_with_a_file_missing(self):
        """hub_fetch without the library does no TLS: the repair is tried again"""
        for lib, listed in ((False, True), (True, False)):
            with self.subTest(lib=lib, listed=listed):
                self.tearDown()
                self.setUp()
                self.serve_repair(lib=lib, listed=listed)
                r = self.run_repair()
                self.assertNotEqual(r.returncode, 0, r.stdout)
                self.assertIn("still missing", r.stdout)

    def test_repair_tls_takes_over_a_stale_lock(self):
        lock = self.root / "tmp" / "ota_update.lock"
        lock.mkdir()
        (lock / "pid").write_text("999999\n")
        self.serve_repair()
        r = self.run_repair()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertFalse(lock.exists())

    def test_repair_tls_newer_release_installs_nothing(self):
        self.serve_repair()
        self.write(self.root / "serve" / "manifest.json", f'{{"version": "{NEW_VER}", "files": {{}}}}\n')
        r = self.run_repair()
        self.assertFalse((self.data / "bin" / "hub_fetch").exists())

if __name__ == "__main__":
    unittest.main(verbosity=2)
