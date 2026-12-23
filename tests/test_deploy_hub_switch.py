#!/usr/bin/env python3
"""A deploy cut at any point never leaves new and old programs side by side on the Hub (issue #917).

build/deploy_hub.py runs whole against a Hub that is a temporary folder: the commands that install the
programs run in a local sh with their paths moved into it, and scp is a copy. The other commands
(services, clean-up) are only recorded. The upload is cut at each file, damaged, or refused for
room; the switch is cut after each rename (kill -9, as a power cut). The Hub then "starts" as in
tests/test_update_switch.py: the installed init.sh runs, and its programs must be all old or all
new. Each case runs on a Hub that knows the switch (finish_install.sh) and on an older one.
"""

from __future__ import annotations

import contextlib
import functools
import hashlib
import io
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path[:0] = [str(REPO_DIR / "build"), str(REPO_DIR / "tests")]

import deploy_hub  # noqa: E402
import test_update_switch  # noqa: E402

FINISH = (REPO_DIR / "payload" / "scripts" / "finish_install.sh").read_text()
REAL_RUN = subprocess.run
# How the commands start that run for real; no other one may (the stop command kills by name)
RUN_FOR_REAL = ("s='/", "[ -e /data/harmony/install_switch ]", "f=/data/harmony/finish_install.sh;",
                "md5sum /data/", "mkdir -p /data/harmony/bin", "rm -f '/data/", deploy_hub.END_TRIAL)
# A mv that kills the whole switch once rename number $CUT is done
CUT_MV = """#!/bin/sh
/bin/mv "$@" || exit 1
n=$(( $(cat @ROOT@/renames 2>/dev/null || echo 0) + 1 ))
echo $n > @ROOT@/renames
[ $n != "$CUT" ] || kill -9 0
"""
DROPBEAR = "/data/harmony/bin/dropbearmulti"
DF_ROOMY = "9000 10000"


def on_each_hub(test):
    """Run test on a Hub that knows the switch, then on an older one"""
    @functools.wraps(test)
    def run(self):
        for older in (False, True):
            with self.subTest(older=older):
                self.new_hub(older)
                test(self, older)
    return run


class DeploySwitch(unittest.TestCase):
    def setUp(self):
        self.new_hub(older=False)

    def new_hub(self, older: bool) -> None:
        """A Hub with the old programs, and what a checkout deploys. older: from before the switch"""
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = pathlib.Path(tmp.name).resolve()
        self.ssh: list[str] = []
        self.scp: list[str] = []
        self.cut_scp = self.damaged_scp = self.cut_rename = 0
        self.connected = True
        self.lost_reply = self.short_list = False
        self.df, self.mtd = DF_ROOMY, 'mtd5: 00a00000 00010000 "data"\n'
        self.at_restart: str | None = None

        local = self.root / "local"
        names = {f"bin/{b}": f"/data/harmony/bin/{b}" for b in (*deploy_hub.REQUIRED_HUB_BINARIES, "hub_fetch")}
        names |= {f"scripts/{s}": f"/data/harmony/{s}" for s in ("a_script.sh", "finish_install.sh", "init.sh", "rcS.local")}
        names |= {"config/cacert.pem": "/data/harmony/config/cacert.pem", "VERSION": "/data/harmony/VERSION",
                  "build/output/platform": "/data/harmony/platform", "bin/dropbearmulti": DROPBEAR,
                  "payload/lib/libbearssl.so.0": "/data/harmony/lib/libbearssl.so.0"}
        self.new: dict[str, str] = {}
        self.old: dict[str, str] = {}
        for name, dst in names.items():
            for tag, texts in (("old", self.old), ("new", self.new)):
                text = f"# {tag} {name}\n"
                if name == "scripts/finish_install.sh":
                    text = self.sandboxed(FINISH) + text
                elif name == "scripts/init.sh":
                    block = "" if older and tag == "old" else self.sandboxed(test_update_switch.init_block())
                    text += f"LOG={self.root}/init.log\n{block}echo {tag} >> {self.root}/started\n"
                elif name == "bin/dropbearmulti":
                    text = "#!/bin/sh\n" + text   # its self-test runs it
                elif name == "build/output/platform":
                    text = {"old": "v4\n", "new": "v4-time64\n"}[tag]
                texts[dst] = text
            self.write(local / name, self.new[dst])
            self.write(self.hub(dst), self.old[dst])
        for texts in (self.old, self.new):
            texts["/etc/init.d/rcS.local"] = texts["/data/harmony/rcS.local"]
        self.write(self.hub("/etc/init.d/rcS.local"), self.old["/etc/init.d/rcS.local"])
        if older:
            del self.old["/data/harmony/finish_install.sh"]
            self.hub("/data/harmony/finish_install.sh").unlink()
        (self.root / "tmp").mkdir()
        # the flush (FLUSH_CMD) records which of the list's names is there
        lists = " ".join(str(self.hub(deploy_hub.SWITCH_LIST + s)) for s in (".new", ""))
        self.write(self.root / "cache/bin/sync", f"#!/bin/sh\nls {lists} 2>/dev/null >> {self.root}/flushed\n", 0o755)
        self.write(self.root / "stub" / "mv", CUT_MV.replace("@ROOT@", str(self.root)), 0o755)

    def sandboxed(self, text: str) -> str:
        return re.sub(r"(?<![\w./])/(data|cache|etc|tmp)/", lambda m: f"{self.root}/{m[1]}/", text)

    def hub(self, path: str) -> pathlib.Path:
        return self.root / path.lstrip("/")

    @staticmethod
    def write(path: pathlib.Path, text: str, mode: int = 0o644) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        path.chmod(mode)

    # --- the Hub's side

    def fake_ssh(self, cmd: str) -> subprocess.CompletedProcess[str]:
        def reply(out: str = "", rc: int = 0) -> subprocess.CompletedProcess[str]:
            return subprocess.CompletedProcess(cmd, rc, out, "")

        if not self.connected:
            return reply(rc=255)
        self.ssh.append(cmd)
        if "init.sh restart" in cmd:
            self.at_restart = self.installed()
        if "/data/harmony/*.new" in cmd:   # the clean-up of the migration step
            for f in self.leftovers():
                self.hub(f).unlink()
        if cmd.startswith(RUN_FOR_REAL):
            env = dict(os.environ, PATH=f"{self.root / 'stub'}:/usr/bin:/bin:/sbin", CUT=str(self.cut_rename))
            script = self.sandboxed(cmd)
            if listing := re.search(r"printf %s '([^']*)'", cmd):   # its paths moved, so has its MD5
                script = script.replace(hashlib.md5(listing[1].encode()).hexdigest(),
                                        hashlib.md5(self.sandboxed(listing[1]).encode()).hexdigest())
                if self.short_list:   # flash full in the middle of the list
                    script = script.replace("printf %s", "printf %.60s", 1)
            r = REAL_RUN(["sh", "-c", script], capture_output=True, text=True, env=env,
                         start_new_session=True, timeout=60)
            if r.returncode == -9:
                self.connected = False
                return reply(rc=255)
            if listing and self.lost_reply:
                return reply(rc=255)
            return subprocess.CompletedProcess(cmd, r.returncode, r.stdout.replace(str(self.root), ""), r.stderr)
        if cmd.startswith("cat /rom/etc/harmony/platform"):
            return reply("v4-time64\n")
        answers = {"uname -m": "mips\n", "uname -r": "6.18.65-harmony\n", "cat /proc/mtd 2>/dev/null": self.mtd}
        for folder in ("/data", "/data/harmony"):
            if cmd == deploy_hub.df_cmd(folder):   # nothing for a folder that is not there
                return reply(self.df if self.hub(folder).is_dir() else "")
        return reply("1 2 3" if cmd.startswith("pidof") else answers.get(cmd, ""))

    def fake_run(self, cmd, *_args, **_kwargs) -> subprocess.CompletedProcess[str]:
        self.assertEqual(cmd[0], "scp", cmd)
        if cmd == ["scp", "-O"]:   # ssh_hostkeys looks whether scp has the option
            return subprocess.CompletedProcess(cmd, 1, "", "usage: scp [-O] source target")
        dst = cmd[-1].partition(":")[2]
        self.scp.append(dst)
        data, stage = pathlib.Path(cmd[-2]).read_bytes(), self.hub(dst)
        if len(self.scp) == self.cut_scp:
            stage.write_bytes(data[:len(data) // 2])
            self.connected = False
            return subprocess.CompletedProcess(cmd, 1, "", "lost connection")
        stage.write_bytes(data[:-1] + b"!" if len(self.scp) == self.damaged_scp else data)
        return subprocess.CompletedProcess(cmd, 0, "", "")

    def installed(self) -> str:
        """old, new, or the names of the new files among old ones"""
        now = {dst: self.hub(dst).read_text() if self.hub(dst).exists() else None for dst in self.new}
        if now == self.new:
            return "new"
        fresh = [dst for dst in now if now[dst] != self.old.get(dst)]
        return f"mixed: {fresh}" if fresh else "old"

    def leftovers(self) -> list[str]:
        return sorted(str(p.relative_to(self.root)) for d in ("data", "etc") for p in (self.root / d).rglob("*")
                      if p.name.endswith(".new") or p.name == "install_switch")

    def start(self) -> str:
        """The Hub starts after a power cut: which init.sh got as far as the programs"""
        started = self.root / "started"
        started.unlink(missing_ok=True)
        REAL_RUN(["sh", str(self.hub("/data/harmony/init.sh")), "start"], check=True, timeout=60)
        self.connected = True
        return started.read_text().strip()

    # --- the computer's side

    def deploy(self, **options) -> tuple[bool, str]:
        self.scp, self.ssh, self.at_restart = [], [], None
        (self.root / "renames").unlink(missing_ok=True)
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", no_backup=True, **options)
        local = self.root / "local"
        d.bin_dir, d.scripts_dir, d.config_dir = local / "bin", local / "scripts", local / "config"
        d.version_file, d.repo_root, d.www_dir = local / "VERSION", local, local / "www"
        d.run_ssh = self.fake_ssh
        d.ed25519_login_problem = lambda: None
        d.ensure_ed25519_host_key = lambda: None
        out = io.StringIO()
        clock = iter(range(0, 100000, 30))
        skipped = {n: mock.Mock(return_value=True) for n in ("build_web", "deploy_webui_files", "deploy_icon_archive",
                                                           "wrong_arch_binaries", "stock_setup_step")}
        skipped["wrong_arch_binaries"].return_value = []
        self.webui = skipped["deploy_webui_files"]
        with mock.patch.multiple(d, **skipped), \
             mock.patch.object(d, "wait_for_services", return_value="7 8 9"), \
             mock.patch.object(deploy_hub.subprocess, "run", side_effect=self.fake_run), \
             mock.patch.object(deploy_hub.time, "sleep"), \
             mock.patch.object(deploy_hub.time, "monotonic", side_effect=lambda: next(clock)), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            return d.deploy(), out.getvalue()

    def assert_deploys(self) -> None:
        self.cut_scp = self.damaged_scp = self.cut_rename = 0
        ok, out = self.deploy()
        self.assertTrue(ok, out)
        self.assertEqual((self.installed(), self.leftovers()), ("new", []))

    @on_each_hub
    def test_all_files_go_up_before_any_is_replaced(self, _older):
        seen = []
        run = self.fake_run
        with mock.patch.object(self, "fake_run", side_effect=lambda *a, **k: (seen.append(self.installed()), run(*a, **k))[1]):
            ok, out = self.deploy()
        self.assertTrue(ok, out)
        self.assertEqual(set(seen), {"old"})
        self.assertEqual(sorted(self.scp), sorted(f"{dst}.new" for dst in self.new))
        self.assertEqual((self.at_restart, self.leftovers()), ("new", []))
        self.assertTrue(self.hub("/data/harmony/bin/hub_rf").stat().st_mode & 0o100)
        # a second deploy has nothing to do
        ok, out = self.deploy()
        self.assertTrue(ok, out)
        self.assertEqual(self.scp, [])

    def test_the_trial_of_an_update_ends_before_the_uploads(self):
        """Its watcher would go back to the previous version while the services are stopped"""
        trial = self.hub("/data/harmony/update_prev")
        for name in ("list", "files/data/harmony/bin/hub_rf"):
            self.write(trial / name, "")
        self.assertTrue(self.deploy(dry_run=True)[0])
        self.assertTrue((trial / "list").exists())
        self.cut_scp = 1
        self.assertFalse(self.deploy()[0])
        self.assertFalse(trial.exists())
        stop = next(i for i, c in enumerate(self.ssh) if "init.sh stop" in c)
        self.assertEqual(self.ssh[stop + 1], deploy_hub.END_TRIAL)

    @on_each_hub
    def test_upload_cut(self, older):
        for n in (1, len(self.new) // 2, len(self.new)):   # the first, a middle and the last file
            self.new_hub(older)
            self.cut_scp = n
            ok, out = self.deploy()
            self.assertFalse(ok, out)
            self.assertEqual(len(self.scp), n, "the deploy went on after the cut")
            self.assertEqual(self.installed(), "old")
            self.webui.assert_not_called()
            self.assertEqual(self.start(), "old")
            if not older:
                # init.sh drops the new files, but config/'s: the next deploy does
                self.assertLessEqual(set(self.leftovers()), {"data/harmony/config/cacert.pem.new"})
        self.assert_deploys()

    @on_each_hub
    def test_wrong_checksum(self, _older):
        self.damaged_scp = 3
        ok, out = self.deploy()
        self.assertFalse(ok, out)
        self.assertIn("MD5 mismatch", out)
        self.assertEqual(len(self.scp), 3)
        self.assertEqual((self.at_restart, self.leftovers()), ("old", []), "the services start with the old programs")
        self.assertIn("with the programs they had", out)
        self.webui.assert_not_called()
        self.assert_deploys()

    @on_each_hub
    def test_ssh_server_that_fails_its_self_test(self, _older):
        (self.root / "local/bin/dropbearmulti").write_text("#!/bin/sh\nexit 1\n")
        ok, out = self.deploy()
        self.assertFalse(ok, out)
        self.assertIn("failed its self-test", out)
        self.assertEqual((self.at_restart, self.leftovers()), ("old", []))

    @on_each_hub
    def test_list_that_cannot_be_written_whole(self, _older):
        self.short_list = True
        ok, out = self.deploy()
        self.assertFalse(ok, out)
        self.assertIn("list-failed", out)
        self.assertEqual((self.at_restart, self.leftovers()), ("old", []))

    def test_the_new_files_are_flushed_before_the_list_takes_its_name(self):
        ok, out = self.deploy()
        self.assertTrue(ok, out)
        first = (self.root / "flushed").read_text().split()[0]
        self.assertEqual(first, str(self.hub(deploy_hub.SWITCH_LIST + ".new")))

    @on_each_hub
    def test_lost_answer_to_the_switch(self, _older):
        """The Hub finished the switch, and the tool does not say that it runs its old programs"""
        self.lost_reply = True
        ok, out = self.deploy()
        self.assertFalse(ok, out)
        self.assertEqual((self.at_restart, self.leftovers()), ("new", []))
        self.assertIn("not known which", out)
        self.assertNotIn("the programs they had", out)

    def test_no_connection_is_not_an_unfinished_switch(self):
        def ssh(cmd):
            if cmd.startswith("[ -e /data/harmony/install_switch ]"):
                self.connected = False
            return fake_ssh(cmd)
        fake_ssh = self.fake_ssh
        with mock.patch.object(self, "fake_ssh", ssh):
            ok, out = self.deploy()
        self.assertFalse(ok, out)
        self.assertIn("No SSH connection", out)
        self.assertNotIn("last update", out)

    @on_each_hub
    def test_no_room(self, _older):
        self.df = "320 10000"   # the reserve (4 blocks of 64 KB) and 64 KB, and nothing for the files
        ok, out = self.deploy()
        self.assertFalse(ok, out)
        self.assertIn("320 KB are free", out)
        self.assertIn("with the programs they had", out)
        self.assertEqual((self.scp, self.at_restart, self.leftovers()), ([], "old", []))
        self.df = "330 10000"
        self.assert_deploys()

    def test_no_room_for_a_first_deploy(self):
        shutil.rmtree(self.hub("/data/harmony"))
        self.df = "320 10000"
        ok, out = self.deploy()
        self.assertFalse(ok, out)
        self.assertIn("320 KB are free", out)
        self.assertEqual(self.scp, [])

    def test_room_unknown_is_not_checked(self):
        self.df = ""
        ok, out = self.deploy()
        self.assertTrue(ok, out)
        self.assertIn("not checked", out)

    @on_each_hub
    def test_switch_cut_after_each_rename(self, older):
        seen = []
        while True:
            self.new_hub(older)
            self.cut_rename = len(seen) + 1
            ok, _ = self.deploy()
            if ok:
                break
            started = self.start()
            seen.append(started)
            if started == "new":
                self.assertEqual((self.installed(), self.leftovers()), ("new", []))
            else:   # an older Hub may hold the new finish_install.sh, which its init.sh does not run
                self.assertIn(self.installed(), ("old", "mixed: ['/data/harmony/finish_install.sh']"))
                self.assert_deploys()
        # the list's own rename, then every file
        self.assertEqual(len(seen), len(self.new) + 1)
        self.assertEqual(seen, ["old"] * (2 if older else 0) + ["new"] * (len(seen) - (2 if older else 0)))

    @on_each_hub
    def test_unfinished_switch_is_finished_before_the_clean_up(self, _older):
        """No restart since the cut: the clean-up of the next deploy removes every *.new"""
        self.cut_rename = 5
        self.assertFalse(self.deploy()[0])
        self.assertTrue(self.installed().startswith("mixed"))
        self.connected, self.cut_scp, self.cut_rename = True, 1, 0
        (self.root / "local/VERSION").write_text("a later version\n")
        self.assertFalse(self.deploy()[0])
        self.assertEqual(self.installed(), "new")

    def test_file_that_cannot_be_renamed(self):
        """The services do not start on a mix; the Hub's restart finishes the switch"""
        self.write(self.root / "stub" / "mv", '#!/bin/sh\ncase "$*" in *hub_rf*) echo "mv: hub_rf: no" >&2; exit 1 ;; esac\nexec /bin/mv "$@"\n', 0o755)
        ok, out = self.deploy()
        self.assertFalse(ok, out)
        self.assertIsNone(self.at_restart)
        self.assertIn("restart the Hub", out)
        # while it still cannot be renamed, a new deploy stops before it touches anything
        ok, out = self.deploy()
        self.assertFalse(ok, out)
        self.assertIn("mv: hub_rf: no", out)
        self.assertEqual((self.scp, any("init.sh stop" in c for c in self.ssh)), ([], False))
        self.assertEqual(self.start(), "new")
        self.assertEqual((self.installed(), self.leftovers()), ("new", []))

    def test_no_script_to_finish_the_switch(self):
        self.new_hub(older=True)
        (self.root / "local/scripts/finish_install.sh").unlink()
        ok, out = self.deploy()
        self.assertFalse(ok, out)
        self.assertEqual((self.at_restart, self.leftovers()), ("old", []))

    @on_each_hub
    def test_dry_run_changes_nothing(self, _older):
        self.df = "320 10000"
        ok, out = self.deploy(dry_run=True)
        self.assertTrue(ok, out)
        self.assertIn("Would upload hub_rf to /data/harmony/bin/hub_rf", out)
        self.assertIn("the deploy would stop here", out)
        self.assertEqual((self.scp, self.installed(), self.leftovers()), ([], "old", []))
        self.assertFalse(any("install_switch" in c or c.startswith(("mkdir", "rm")) for c in self.ssh), self.ssh)

    def test_flash_reserve(self):
        self.assertEqual(deploy_hub.flash_reserve_kb('mtd5: 00a00000 00020000 "data"\n'), 512)
        self.assertEqual(deploy_hub.flash_reserve_kb(""), 256)


if __name__ == "__main__":
    unittest.main(verbosity=2)
