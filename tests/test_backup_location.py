#!/usr/bin/env python3
"""Where the host tools keep their backups (tools/backup_location.py and its callers).

Run from a git checkout or an extracted release bundle, every tool keeps backups/ where it
is today. Installed elsewhere (a distro package, read-only), the tools use
$XDG_STATE_HOME/harmony-ng/backups. --backup-dir and HNG_BACKUP_DIR come first, in that
order. Each layout is staged in a temporary directory and the tools are loaded there in a
child Python, so the environment and sys.path of this test stay untouched. No network.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import pathlib
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import backup_location  # noqa: E402
from tools import restore_stock  # noqa: E402

WINDOWS = sys.platform == "win32"
# Tools that build a backups path from their own location, and remote/setup_remote.py
TOOLS = ("root_hub_usb", "root_hub_lan", "backup_hub", "restore_stock", "install_kernel6",
         "install_remote_kernel6", "rollback_kernel6", "rollback_remote_kernel6")

# Loads every tool from a staged tree and prints the backups folder each one would use
PROBE = r"""
import importlib.util, json, pathlib, sys
tools, setup = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
def load(name, path):
    spec = importlib.util.spec_from_file_location(name + "_probe", path)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod   # dataclasses look the module up there
    spec.loader.exec_module(mod)
    return mod
out = {}
for name in ("root_hub_usb", "root_hub_lan", "install_kernel6", "install_remote_kernel6",
             "rollback_kernel6", "rollback_remote_kernel6"):
    out[name] = str(load(name, tools / (name + ".py")).backup_folder())
out["backup_hub"] = str(load("backup_hub", tools / "backup_hub.py").default_backup_dir())
out["restore_stock"] = str(load("restore_stock", tools / "restore_stock.py").BACKUP_DIR)
out["setup_remote"] = str(load("setup_remote", setup).backup_folder())
print(json.dumps(out))
"""


def clean_env(home: pathlib.Path, **extra: str) -> dict[str, str]:
    env = {k: v for k, v in os.environ.items() if k not in (backup_location.ENV_VAR, "XDG_STATE_HOME")}
    env["HOME"] = str(home)
    env["HARMONY_KNOWN_HOSTS"] = str(home / "known_hosts")
    env.update(extra)
    return env


class Layouts(unittest.TestCase):
    """The folder each tool picks, in a checkout, both release bundles and a system install."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.tmp.name)
        self.home = self.base / "home"
        self.home.mkdir()
        self.state = self.base / "state"

    def tearDown(self):
        self.tmp.cleanup()

    def stage(self, root: pathlib.Path, markers: tuple[str, ...], tools_bin: bool) -> tuple[pathlib.Path, pathlib.Path]:
        """tools/*.py and setup_remote.py in root/tools (as both bundles have them), plus markers."""
        tools = root / "tools"
        tools.mkdir(parents=True)
        for f in (REPO_DIR / "tools").glob("*.py"):
            shutil.copy(f, tools / f.name)
        shutil.copy(REPO_DIR / "remote" / "setup_remote.py", tools / "setup_remote.py")
        if tools_bin:
            (tools / "bin").mkdir()
        for name in markers:
            (root / name).write_text("")
        return tools, tools / "setup_remote.py"

    def probe(self, tools: pathlib.Path, setup: pathlib.Path, **env: str) -> dict[str, pathlib.Path]:
        res = subprocess.run([sys.executable, "-I", "-c", PROBE, str(tools), str(setup)], capture_output=True,
                             text=True, env=clean_env(self.home, **env), cwd=self.base, timeout=120)
        self.assertEqual(res.returncode, 0, res.stderr)
        return {k: pathlib.Path(v) for k, v in json.loads(res.stdout).items()}

    def assert_all(self, got: dict[str, pathlib.Path], backups: pathlib.Path, **exceptions: pathlib.Path):
        want = {name: backups for name in TOOLS}
        want["setup_remote"] = backups / "remote"
        want.update(exceptions)
        self.assertEqual(got, want)

    def test_checkout_keeps_backups_of_the_checkout(self):
        got = self.probe(REPO_DIR / "tools", REPO_DIR / "remote" / "setup_remote.py", XDG_STATE_HOME=str(self.state))
        self.assert_all(got, REPO_DIR / "backups")
        self.assertFalse(self.state.exists(), "a checkout run made the XDG state folder")

    def test_source_tree_without_git_is_a_checkout(self):
        root = self.base / "harmony-ng-main"
        tools, setup = self.stage(root, (), tools_bin=True)
        (root / "payload").mkdir()
        got = self.probe(tools, setup, XDG_STATE_HOME=str(self.state))
        self.assert_all(got, root / "backups")

    def test_hub_bundle_keeps_its_folders(self):
        root = self.base / "harmony-hub-v4.0.0"
        tools, setup = self.stage(root, ("deploy_hub.py", "VERSION"), tools_bin=True)
        got = self.probe(tools, setup, XDG_STATE_HOME=str(self.state))
        # backup_hub.py writes to tools/backups in the Hub bundle (tools/bin is there): as before
        self.assert_all(got, root / "backups", backup_hub=tools / "backups")
        self.assertFalse(self.state.exists())

    def test_remote_bundle_keeps_its_folders(self):
        root = self.base / "harmony-remote-v4.0.0"
        tools, setup = self.stage(root, ("deploy_remote.py", "rcS.local"), tools_bin=False)
        got = self.probe(tools, setup, XDG_STATE_HOME=str(self.state))
        self.assert_all(got, root / "backups")
        self.assertFalse(self.state.exists())

    def test_installer_app_archive_keeps_backups_out_of_it(self):
        """The installer app's archive: both bundles marked (scripts/package_installer.py), the
        remote one in remote/; every backup in the per-user folder, which outlives the download."""
        root = self.base / "harmony-ng-installer-v4.0.0-linux-x64"
        tools, setup = self.stage(root, ("deploy_hub.py", "VERSION", backup_location.PORTABLE_MARKER), tools_bin=True)
        self.assert_all(self.probe(tools, setup, XDG_STATE_HOME=str(self.state)), self.state / "harmony-ng" / "backups")
        remote_tools, remote_setup = self.stage(root / "remote", ("deploy_remote.py", backup_location.PORTABLE_MARKER),
                                                tools_bin=False)
        got = self.probe(remote_tools, remote_setup)
        self.assert_all(got, self.home / ".local" / "state" / "harmony-ng" / "backups")

    def test_system_install_uses_xdg_state_home(self):
        tools, setup = self.stage(self.base / "usr" / "share" / "harmony-ng", (), tools_bin=True)
        got = self.probe(tools, setup, XDG_STATE_HOME=str(self.state))
        self.assert_all(got, self.state / "harmony-ng" / "backups")

    def test_system_install_without_xdg_state_home(self):
        tools, setup = self.stage(self.base / "usr" / "share" / "harmony-ng", (), tools_bin=True)
        got = self.probe(tools, setup)
        self.assert_all(got, self.home / ".local" / "state" / "harmony-ng" / "backups")

    def test_relative_xdg_state_home_is_ignored(self):
        # The XDG base directory spec: a relative path is invalid and is ignored
        tools, setup = self.stage(self.base / "usr" / "share" / "harmony-ng", (), tools_bin=True)
        got = self.probe(tools, setup, XDG_STATE_HOME="relative/state")
        self.assert_all(got, self.home / ".local" / "state" / "harmony-ng" / "backups")

    def test_hng_backup_dir_wins_everywhere(self):
        chosen = self.base / "chosen"
        tools, setup = self.stage(self.base / "usr" / "share" / "harmony-ng", (), tools_bin=True)
        self.assert_all(self.probe(tools, setup, HNG_BACKUP_DIR=str(chosen), XDG_STATE_HOME=str(self.state)), chosen)
        got = self.probe(REPO_DIR / "tools", REPO_DIR / "remote" / "setup_remote.py", HNG_BACKUP_DIR=str(chosen))
        self.assert_all(got, chosen)

    def test_empty_hng_backup_dir_is_unset(self):
        got = self.probe(REPO_DIR / "tools", REPO_DIR / "remote" / "setup_remote.py", HNG_BACKUP_DIR="")
        self.assert_all(got, REPO_DIR / "backups")


class Helper(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.tmp.name)
        env = mock.patch.dict(os.environ, {"XDG_STATE_HOME": str(self.base / "state")})
        env.start()
        self.addCleanup(env.stop)
        os.environ.pop(backup_location.ENV_VAR, None)

    def tearDown(self):
        self.tmp.cleanup()

    def test_markers(self):
        for marker, is_dir in ((".git", True), (".git", False), ("payload", True), ("deploy_hub.py", False),
                               ("deploy_remote.py", False)):
            with self.subTest(marker=marker, is_dir=is_dir):
                root = pathlib.Path(tempfile.mkdtemp(dir=self.base))
                (root / marker).mkdir() if is_dir else (root / marker).write_text("")
                self.assertTrue(backup_location.runs_in_place(root))
        self.assertFalse(backup_location.runs_in_place(pathlib.Path(tempfile.mkdtemp(dir=self.base))))
        portable = pathlib.Path(tempfile.mkdtemp(dir=self.base))
        for name in ("deploy_hub.py", backup_location.PORTABLE_MARKER):
            (portable / name).write_text("")
        self.assertFalse(backup_location.runs_in_place(portable))

    def test_option_reaches_child_tools_as_an_absolute_path(self):
        cwd = os.getcwd()
        os.chdir(self.base)
        self.addCleanup(os.chdir, cwd)
        backup_location.use_option(None)
        self.assertNotIn(backup_location.ENV_VAR, os.environ)
        backup_location.use_option(pathlib.Path("mine"))
        self.assertEqual(os.environ[backup_location.ENV_VAR], str(self.base.resolve() / "mine"))
        self.assertEqual(backup_location.resolve(self.base / "backups", in_place=True), self.base.resolve() / "mine")

    @unittest.skipIf(WINDOWS, "POSIX modes")
    def test_xdg_default_is_made_private(self):
        target = backup_location.state_backup_dir()
        self.assertEqual(target, self.base / "state" / "harmony-ng" / "backups")
        old = os.umask(0o022)
        try:
            backup_location.mkdir(target)
        finally:
            os.umask(old)
        for p in (self.base / "state", self.base / "state" / "harmony-ng", target):
            self.assertEqual(stat.S_IMODE(p.stat().st_mode), 0o700, p)
        backup_location.mkdir(target)   # exists: no error

    @unittest.skipIf(WINDOWS, "POSIX modes")
    def test_other_folders_are_made_as_before(self):
        target = self.base / "checkout" / "backups"
        old = os.umask(0o022)
        try:
            backup_location.mkdir(target)
        finally:
            os.umask(old)
        self.assertEqual(stat.S_IMODE(target.stat().st_mode), 0o755)
        self.assertEqual(stat.S_IMODE(target.parent.stat().st_mode), 0o755)

    def test_find(self):
        in_place = self.base / "checkout" / "backups"
        elsewhere = self.base / "state" / "harmony-ng" / "backups"
        (elsewhere / "hub-20260101-120000").mkdir(parents=True)
        cwd = os.getcwd()
        os.chdir(self.base)
        self.addCleanup(os.chdir, cwd)
        find = backup_location.find
        # outside the tree: the docs' backups/<name>, or the bare name, is looked up in the folder
        for typed in ("backups/hub-20260101-120000", "hub-20260101-120000"):
            self.assertEqual(find(pathlib.Path(typed), elsewhere, in_place), elsewhere / "hub-20260101-120000")
        # a path that exists, an absolute one, a missing one: as given
        (self.base / "backups" / "local").mkdir(parents=True)
        self.assertEqual(find(pathlib.Path("backups/local"), elsewhere, in_place), pathlib.Path("backups/local"))
        self.assertEqual(find(self.base / "nope", elsewhere, in_place), self.base / "nope")
        self.assertEqual(find(pathlib.Path("backups/nope"), elsewhere, in_place), pathlib.Path("backups/nope"))
        # backups/ of the checkout or bundle: the path is taken as given, as before
        self.assertEqual(find(pathlib.Path("hub-20260101-120000"), in_place, in_place),
                         pathlib.Path("hub-20260101-120000"))


class Readers(unittest.TestCase):
    """Restore and rollback find a backup where the tools wrote it."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.tmp.name)
        self.state = self.base / "state" / "harmony-ng" / "backups"
        self.state.mkdir(parents=True)
        self.cwd = self.base / "elsewhere"
        self.cwd.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def test_restore_stock_takes_the_docs_path_from_the_backup_folder(self):
        archive = self.state / "stock_hub_backup_latest.tar"
        archive.write_bytes(b"")
        cwd = os.getcwd()
        os.chdir(self.cwd)
        self.addCleanup(os.chdir, cwd)
        with mock.patch.object(restore_stock, "BACKUP_DIR", self.state):
            self.assertEqual(restore_stock.find_latest_stock_backup("backups/stock_hub_backup_latest.tar"), archive)
        # in a checkout (the folder is backups/ of the tree) a missing file is an error, as before
        with mock.patch.object(restore_stock, "BACKUP_DIR", restore_stock.REPO_DIR / "backups"), \
             self.assertRaises(FileNotFoundError):
            restore_stock.find_latest_stock_backup("no_such_backup_here.tar")

    def test_restore_stock_backup_dir_option(self):
        empty = self.base / "empty"
        empty.mkdir()
        res = subprocess.run([sys.executable, str(REPO_DIR / "tools" / "restore_stock.py"), "--backup-dir", "../empty",
                              "--force"], capture_output=True, text=True, cwd=self.cwd, timeout=60,
                             env=clean_env(self.base, XDG_STATE_HOME=str(self.base / "unused")))
        self.assertEqual(res.returncode, 1, res.stdout + res.stderr)
        self.assertIn(f"No stock backup archives found in {empty.resolve()}", res.stdout)
        self.assertFalse((self.base / "unused").exists())

    def test_rollback_kernel6_reads_the_backup_folder(self):
        (self.state / "hub-20260101-120000").mkdir()
        tools = self.base / "usr" / "share" / "harmony-ng" / "tools"
        tools.mkdir(parents=True)
        for f in (REPO_DIR / "tools").glob("*.py"):
            shutil.copy(f, tools / f.name)
        for rollback, args in (("rollback_kernel6.py", ["192.0.2.1", "backups/hub-20260101-120000"]),
                               ("rollback_remote_kernel6.py", ["192.0.2.1", "--backup", "hub-20260101-120000"])):
            with self.subTest(tool=rollback):
                res = subprocess.run([sys.executable, str(tools / rollback), *args], capture_output=True, text=True,
                                     cwd=self.cwd, timeout=60,
                                     env=clean_env(self.base, XDG_STATE_HOME=str(self.base / "state")))
                self.assertNotEqual(res.returncode, 0)
                # it looked in the backup folder, not in the current directory
                self.assertIn(str(self.state / "hub-20260101-120000"), res.stderr)


class Options(unittest.TestCase):
    def test_every_tool_has_backup_dir(self):
        for path in [*(REPO_DIR / "tools" / f"{t}.py" for t in TOOLS), REPO_DIR / "tools" / "factory_reset.py",
                     REPO_DIR / "remote" / "setup_remote.py", REPO_DIR / "build" / "deploy_hub.py"]:
            with self.subTest(tool=path.name):
                res = subprocess.run([sys.executable, str(path), "--help"], capture_output=True, text=True, timeout=60)
                self.assertEqual(res.returncode, 0, res.stderr)
                self.assertIn("--backup-dir", res.stdout)

    def test_both_bundles_ship_the_helper(self):
        text = (REPO_DIR / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
        for staging in ("staging_hub/tools/", "staging_remote/tools/"):
            lines = [ln for ln in text.splitlines() if ln.rstrip().endswith(staging) and "cp -f" in ln]
            self.assertTrue(any("tools/backup_location.py" in ln for ln in lines), staging)


if __name__ == "__main__":
    unittest.main(verbosity=2)
