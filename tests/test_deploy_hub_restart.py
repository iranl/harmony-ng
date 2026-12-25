#!/usr/bin/env python3
"""build/deploy_hub.py must start the Hub services again when it ends after stopping them.

The deployer runs in-process with its ssh commands recorded (no network), uploads
reported as done, and npm replaced: a failed web UI build and a missing npm both end
the deployment before the services are stopped; a failed build of the new app only warns.
Whatever else ends it after the stop, the services must be started again.
When pidof finds no service at the end, the run must not report success. After the stop,
the files of the removed recovery access point are deleted and no hub_portal or hub_dhcpd
link is made. With --reboot and the Hub's incomplete-kernel mark the services restart instead.
A --webui-only deploy restarts nothing (hub_daemon's file cache looks at /cache/www at most
every 2 s): a restart there took the Hub off the network; with --reboot and the incomplete-kernel
mark it says the services keep running. While an update runs on the Hub nothing is deployed. After a restart only a new hub_daemon (a PID not running
before it) counts as the services being back; the wait ends on time (simulated clock), also when
each poll takes the SSH connect timeout, and a Hub that no longer answers over SSH is reported as
such. The web UI's index.html is uploaded after the other files and the old assets are purged
after the upload; the Hub's hashes are read, and its folders made readable, for every web UI folder,
the new app's included. A web UI without the new app removes the Hub's.
"""

from __future__ import annotations

import contextlib
import io
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "build"))

import deploy_hub  # noqa: E402


class FakeClock:
    """time.monotonic() that only time.sleep() (and a slow ssh) moves"""

    def __init__(self):
        self.now = 1000.0

    def monotonic(self) -> float:
        return self.now

    def sleep(self, s: float) -> None:
        self.now += s


class DeployHubRestart(unittest.TestCase):
    def setUp(self):
        self.clock = FakeClock()

    def make(self, pidof: str = "101 102 103", ui: str = "new", reboot: bool = False, incomplete: bool = False):
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent", ui_choice=ui, no_backup=True,
                                   reboot_hub=reboot)
        self.ssh: list[str] = []

        def fake_ssh(cmd: str) -> subprocess.CompletedProcess[str]:
            self.ssh.append(cmd)
            if cmd == "uname -m":
                return subprocess.CompletedProcess(cmd, 0, "mips\n", "")
            if cmd == "uname -r":
                return subprocess.CompletedProcess(cmd, 0, "6.18.65-harmony\n", "")
            if cmd.startswith("pidof"):
                return subprocess.CompletedProcess(cmd, 0, pidof, "")
            if "devices.json ] && echo 1" in cmd:
                return subprocess.CompletedProcess(cmd, 0, "1\n", "")
            if "harmony_kernel_incomplete" in cmd:
                return subprocess.CompletedProcess(cmd, 0 if incomplete else 1, "incomplete\n" if incomplete else "", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.run_ssh = fake_ssh
        d.local_platform = lambda: "v4"   # as the Hub's missing /rom/etc/harmony/platform
        d.deploy_file_if_changed = lambda *a, **k: True
        d.install_programs = lambda files: True
        # The web UI file by file, as a Hub that cannot take it in one transfer: the one-transfer
        # path has its own tests (test_deploy_hub_webui_archive.py)
        d.send_webui_archive = lambda files: None
        # Repository layout with the web UI built from frontend/
        d.www_dir = d.repo_root / "payload" / "www"
        # The core binaries a deploy needs (payload/bin is empty in a clean checkout)
        bins = tempfile.TemporaryDirectory()
        self.addCleanup(bins.cleanup)
        d.bin_dir = pathlib.Path(bins.name)
        for b in deploy_hub.REQUIRED_HUB_BINARIES:
            (d.bin_dir / b).write_bytes(b"")
        return d

    def stopped_then_started(self) -> tuple[bool, bool]:
        stop = next((i for i, c in enumerate(self.ssh) if "init.sh stop" in c and "touch /tmp/harmony_stop" in c), None)
        start = next((i for i, c in enumerate(self.ssh) if "rm -f /tmp/harmony_stop" in c and "init.sh restart" in c), None)
        return stop is not None, start is not None and stop is not None and start > stop

    def run_deploy(self, d, npm) -> tuple[object, str]:
        def fake_run(cmd, *args, **kwargs):
            if cmd and cmd[0] in ("npm", "npm.cmd"):
                return npm(cmd)
            if cmd and cmd[0] in ("scp", "ssh"):
                return subprocess.CompletedProcess(cmd, 0, "", "")
            # nothing else runs for real (no firmware download, no theme build)
            return subprocess.CompletedProcess(cmd, 1, "", "not run in this test")

        out = io.StringIO()
        result: object = None
        with mock.patch.object(deploy_hub.subprocess, "run", side_effect=fake_run), \
             mock.patch.object(deploy_hub.shutil, "which", return_value=None), \
             mock.patch.object(deploy_hub.time, "sleep", self.clock.sleep), \
             mock.patch.object(deploy_hub.time, "monotonic", self.clock.monotonic), \
             mock.patch("builtins.input", return_value="n"), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            try:
                result = d.deploy()
            except Exception as e:  # noqa: BLE001
                result = e
        return result, out.getvalue()

    def test_webui_build_fails_before_the_services_stop(self):
        d = self.make()
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 1, "", ""))
        self.assertFalse(result is True, out)
        self.assertEqual(self.stopped_then_started(), (False, False), "the Hub was touched before the build")

    def test_refused_while_an_update_runs(self):
        # the deploy would delete the staged files of the update and start hub_rf during its kernel write
        import build_webui
        for when in ("before the deploy", "during the backup"):
            with self.subTest(when), mock.patch.object(build_webui, "build_ui", return_value=True), \
                 mock.patch.object(build_webui, "build_app", return_value=True):
                d = self.make(ui="legacy")
                updating = when == "before the deploy"
                hub = d.run_ssh

                def ssh(cmd):
                    if cmd.startswith("ps |"):
                        self.ssh.append(cmd)
                        return subprocess.CompletedProcess(cmd, 0, "1\n" if updating else "0\n", "")
                    return hub(cmd)

                def backup_hub(**_):
                    nonlocal updating
                    updating = True
                    return True

                d.run_ssh, d.no_backup = ssh, False
                with mock.patch.dict(sys.modules, {"backup_hub": mock.Mock(backup_hub=backup_hub)}):
                    result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
                self.assertIs(result, False, out)
                self.assertIn("An update or a restart runs on the Hub", out)
                self.assertEqual(self.stopped_then_started(), (False, False))
                self.assertFalse([c for c in self.ssh if "rm -f" in c], "files of the update were removed")

    def test_npm_missing(self):
        d = self.make()

        def no_npm(cmd):
            raise FileNotFoundError(2, "No such file or directory", "npm")

        result, out = self.run_deploy(d, no_npm)
        self.assertFalse(result is True, out)
        self.assertEqual(self.stopped_then_started(), (False, False), "the Hub was touched before the build")

    def test_failed_new_app_build_only_warns(self):
        import build_webui
        d = self.make(ui="legacy")
        err = io.StringIO()
        with mock.patch.object(build_webui, "build_ui", return_value=True), \
             mock.patch.object(build_webui, "build_app", return_value=False), \
             contextlib.redirect_stderr(err):
            self.assertTrue(d.build_web())
        self.assertIn("/app/ is removed", err.getvalue())

    def test_dry_run_builds_nothing(self):
        """A dry run only reads the Hub: no npm, no build of the web UI or the app"""
        d = self.make(ui="legacy")
        d.dry_run = True
        builder = mock.Mock()
        with mock.patch.dict(sys.modules, {"build_webui": builder}), \
             mock.patch.object(deploy_hub.subprocess, "run") as run, \
             contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(d.build_web())
        builder.build_ui.assert_not_called()
        builder.build_app.assert_not_called()
        run.assert_not_called()

    def test_web_ui_folders_hashed_and_made_readable(self):
        """Without the new app's folders in the hash query every deploy uploads all its files
        again; the chmod covers the same folders"""
        www = tempfile.TemporaryDirectory()
        self.addCleanup(www.cleanup)
        w = pathlib.Path(www.name)
        for sub in ("assets/themes", "app/assets"):
            (w / sub).mkdir(parents=True)
        dirs = {"/cache/www"} | {f"/cache/www/{p.relative_to(w).as_posix()}" for p in w.rglob("*") if p.is_dir()}
        for webui_only in (False, True):
            with self.subTest(webui_only=webui_only):
                d = self.make(ui="legacy")
                d.webui_only = webui_only
                d.www_dir = w
                self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
                md5 = next(c for c in self.ssh if c.startswith("md5sum ")).split()
                chmod = next(c for c in self.ssh if c.startswith("chmod 755 /cache/www")).split()
                for folder in dirs:
                    self.assertIn(f"{folder}/*", md5)
                    self.assertIn(folder, chmod)

    def test_no_service_running_is_not_success(self):
        d = self.make(pidof="", ui="legacy")
        d.www_dir = REPO_DIR / "nonexistent_www"  # no web UI build or upload in this case
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertIsNot(result, True, out)
        self.assertNotIn("Services started", out)


    def test_reboot_with_an_incomplete_kernel_restarts_the_services(self):
        """--reboot while the Hub's last update left the kernel partition incomplete: safe_reboot.sh
        would refuse with the services stopped; the deploy says why and restarts them"""
        d = self.make(ui="legacy", reboot=True, incomplete=True)
        d.www_dir = REPO_DIR / "nonexistent_www"
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertFalse(any("safe_reboot.sh) " in c or "&& /data/harmony/safe_reboot.sh" in c for c in self.ssh), self.ssh)
        self.assertTrue(self.stopped_then_started()[1], "the services were not started again")
        self.assertIn("kernel partition is incomplete", out)
        self.assertNotIn("rebooting safely", out)
        # without the mark --reboot reboots as before
        d = self.make(ui="legacy", reboot=True, incomplete=False)
        d.www_dir = REPO_DIR / "nonexistent_www"
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertTrue(any("&& /data/harmony/safe_reboot.sh" in c for c in self.ssh), self.ssh)

    def test_missing_core_binary_refused(self):
        """A deploy without hub_rf (or another core binary) changes nothing; --webui-only needs none"""
        for dry in (False, True):
            d = self.make()
            d.dry_run = dry
            (d.bin_dir / "hub_rf").unlink()
            result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
            self.assertIs(result, False, out)
            self.assertIn("hub_rf", out)
            self.assertFalse(self.stopped_then_started()[0], "nothing may be stopped")
        d = self.make()
        d.webui_only = True
        for b in deploy_hub.REQUIRED_HUB_BINARIES:
            (d.bin_dir / b).unlink()
        _, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertNotIn("Hub binaries missing", out)

    def test_bundle_rescue_busybox_from_tools_bin(self):
        """A release bundle has the static BusyBox in tools/bin only (release.yml): the deploy
        puts it in /cache/kernel6 from there"""
        d = self.make(ui="legacy")
        d.www_dir = REPO_DIR / "nonexistent_www"
        bundle = tempfile.TemporaryDirectory()
        self.addCleanup(bundle.cleanup)
        d.bundle_layout = True
        d.script_dir = pathlib.Path(bundle.name)
        (d.script_dir / "tools" / "bin").mkdir(parents=True)
        bb = d.script_dir / "tools" / "bin" / "busybox"
        bb.write_bytes(b"static")
        pushed = []
        d.deploy_file_if_changed = lambda src, dst, *a, **k: pushed.append((pathlib.Path(src), dst)) or True
        self.assertFalse((d.bin_dir / "busybox").exists(), "precondition: bin/ has no busybox")
        self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertIn((bb, "/cache/kernel6/busybox"), pushed)

    def test_recovery_ap_leftovers_removed_after_the_stop(self):
        d = self.make(ui="legacy")
        d.www_dir = REPO_DIR / "nonexistent_www"
        self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        stop = next((i for i, c in enumerate(self.ssh) if "init.sh stop" in c and "touch /tmp/harmony_stop" in c), None)
        clean = next((i for i, c in enumerate(self.ssh) if c == deploy_hub.RECOVERY_AP_CLEANUP), None)
        self.assertIsNotNone(stop, "precondition: the services were stopped")
        self.assertIsNotNone(clean, "the recovery access point files of an older release were not removed")
        self.assertGreater(clean, stop)
        links = [c for c in self.ssh if "ln -sf /data/harmony/bin/hub_util" in c]
        self.assertTrue(links, "precondition: the hub_util links were made")
        for c in links:
            self.assertNotIn("hub_portal", c)
            self.assertNotIn("hub_dhcpd", c)

    def test_webui_only_restarts_nothing(self):
        d = self.make(ui="legacy")
        d.webui_only = True
        d.www_dir = REPO_DIR / "nonexistent_www"
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertIs(result, True, out)
        for c in self.ssh:
            self.assertNotIn("init.sh restart", c, "a web UI deploy restarted the services")
            self.assertNotIn("init.sh stop", c, "a web UI deploy stopped the services")
            self.assertNotIn("safe_reboot", c)
        self.assertIn(deploy_hub.HubDeployer.FLUSH_CMD, self.ssh, "the flash was not flushed")
        self.assertIn("no restart", out)

    def test_webui_only_dry_run_says_no_restart(self):
        d = self.make(ui="legacy")
        d.webui_only = True
        d.dry_run = True
        d.www_dir = REPO_DIR / "nonexistent_www"
        _, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertIn("no service restart", out)
        self.assertNotIn("restart hub services", out)

    def test_old_daemon_pids_do_not_count_as_restarted(self):
        """pidof still showing the PIDs from before the restart is not a restart"""
        d = self.make()
        seq = iter(["5 6 7", "5", "5", "", "", "42", "42 43 44"])

        def fake_ssh(cmd):
            self.ssh.append(cmd)
            return subprocess.CompletedProcess(cmd, 0, next(seq) if cmd.startswith("pidof") else "", "")

        d.run_ssh = fake_ssh
        d.services_stopped = True  # a full deploy stopped them; the old PIDs are read anyway
        with mock.patch.object(deploy_hub.time, "sleep", self.clock.sleep), \
             mock.patch.object(deploy_hub.time, "monotonic", self.clock.monotonic), \
             contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertTrue(d.finish_services())
        self.assertIn("42 43 44", out.getvalue())
        polls = [c for c in self.ssh if c == "pidof hub_daemon 2>/dev/null || true"]
        self.assertEqual(len(polls), 5, "returned before a new hub_daemon ran")

    def test_restart_waits_long_enough(self):
        """A restart takes 10-20 s on the Hub; the wait covers at least 45 s, and ends at 60 s"""
        d = self.make(pidof="")
        start = self.clock.now
        with mock.patch.object(deploy_hub.time, "sleep", self.clock.sleep), \
             mock.patch.object(deploy_hub.time, "monotonic", self.clock.monotonic):
            self.assertEqual(d.wait_for_services(), "")
        self.assertGreaterEqual(self.clock.now - start, 45)
        self.assertLessEqual(self.clock.now - start, 61)
        self.assertFalse(d.hub_unreachable, "a Hub that answered was reported unreachable")

    def dead_hub_ssh(self, d, connect_s: float = 5):
        """Every ssh call takes the connect timeout and fails as ssh does (exit 255)"""
        def fake_ssh(cmd):
            self.ssh.append(cmd)
            self.clock.now += connect_s
            return subprocess.CompletedProcess(cmd, 255, "", "ssh: connect to host hub.invalid port 22: Operation timed out")
        d.run_ssh = fake_ssh

    def test_dead_hub_wait_ends_on_time(self):
        """Polls of a Hub that is gone take the 5 s connect timeout each: the wait still ends
        about 60 s after the restart (it was 3.5 minutes with a count of polls), and the deploy
        says the Hub no longer answers instead of pointing at a log nobody can read then"""
        d = self.make()
        d.services_stopped = True
        old = frozenset({"5", "6"})
        self.dead_hub_ssh(d)
        start = self.clock.now
        with mock.patch.object(deploy_hub.time, "sleep", self.clock.sleep), \
             mock.patch.object(deploy_hub.time, "monotonic", self.clock.monotonic):
            self.assertEqual(d.wait_for_services(old), "")
        self.assertLessEqual(self.clock.now - start, 60 + 5, "the wait went on past its 60 s")
        self.assertTrue(d.hub_unreachable)
        # the whole step 5 with the Hub gone after the restart command
        d = self.make(pidof="5 6")
        answered = {"n": 0}
        real = d.run_ssh

        def dies_after_restart(cmd):
            if answered["n"]:
                self.ssh.append(cmd)
                self.clock.now += 5
                return subprocess.CompletedProcess(cmd, 255, "", "timed out")
            if "init.sh restart" in cmd:
                answered["n"] = 1
            return real(cmd)

        d.run_ssh = dies_after_restart
        err = io.StringIO()
        with mock.patch.object(deploy_hub.time, "sleep", self.clock.sleep), \
             mock.patch.object(deploy_hub.time, "monotonic", self.clock.monotonic), \
             contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
            self.assertFalse(d.finish_services())
        self.assertIn("no longer answers over SSH", err.getvalue())
        self.assertNotIn("harmony-init.log", err.getvalue())

    def test_daemon_not_back_points_at_the_log(self):
        d = self.make(pidof="5 6")
        err = io.StringIO()
        with mock.patch.object(deploy_hub.time, "sleep", self.clock.sleep), \
             mock.patch.object(deploy_hub.time, "monotonic", self.clock.monotonic), \
             contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
            self.assertFalse(d.finish_services())
        self.assertIn("did not start again within 60 s", err.getvalue())
        self.assertIn("harmony-init.log", err.getvalue())

    def test_webui_only_reboot_with_an_incomplete_kernel_says_services_keep_running(self):
        d = self.make(ui="legacy", reboot=True, incomplete=True)
        d.webui_only = True
        d.www_dir = REPO_DIR / "nonexistent_www"
        result, out = self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        self.assertIs(result, True, out)
        self.assertIn("No reboot: the services keep running", out)
        self.assertNotIn("restart instead", out)
        for c in self.ssh:
            self.assertNotIn("init.sh restart", c)
            self.assertNotIn("safe_reboot", c)

    def test_webui_index_uploaded_last_and_old_assets_purged_after(self):
        """A page loaded during a --webui-only upload must not get an index.html whose bundle
        is not there yet"""
        www = tempfile.TemporaryDirectory()
        self.addCleanup(www.cleanup)
        w = pathlib.Path(www.name)
        (w / "assets").mkdir()
        for name in ("index.html.gz", "index.html", "favicon.ico", "assets/index-new.js.gz", "assets/z.css.gz"):
            (w / name).write_bytes(b"x")
        d = self.make(ui="legacy")
        d.webui_only = True
        d.www_dir = w
        order: list[str] = []
        d.deploy_file_if_changed = lambda src, dst, *a, **k: order.append(dst) or True
        real = d.run_ssh

        def ssh(cmd):
            if cmd.startswith("for f in /cache/www/assets/*"):
                order.append("list-assets")
                return subprocess.CompletedProcess(cmd, 0, "index-old.js.gz\nindex-new.js.gz\n", "")
            if cmd.startswith("rm -f '/cache/www/assets/"):
                order.append(cmd)
            return real(cmd)

        d.run_ssh = ssh
        self.run_deploy(d, lambda cmd: subprocess.CompletedProcess(cmd, 0, "", ""))
        www_up = [o for o in order if o.startswith("/cache/www/")]
        self.assertEqual(set(www_up[-2:]), {"/cache/www/index.html", "/cache/www/index.html.gz"}, order)
        self.assertEqual(len(www_up), 5, order)
        purge = [i for i, o in enumerate(order) if o.startswith("rm -f '/cache/www/assets/index-old.js.gz'")]
        self.assertEqual(len(purge), 1, order)
        self.assertGreater(purge[0], order.index("/cache/www/index.html.gz"), "old assets purged before the upload")
        self.assertFalse(any("index-new" in o and o.startswith("rm") for o in order), order)


    def test_app_page_uploaded_after_its_assets_and_old_app_assets_purged_after(self):
        """The new app (www/app, served at /app/) is deployed as the legacy web UI is: its page
        after its bundle, its old bundles purged after its page"""
        www = tempfile.TemporaryDirectory()
        self.addCleanup(www.cleanup)
        w = pathlib.Path(www.name)
        (w / "assets").mkdir()
        (w / "app" / "assets").mkdir(parents=True)
        for name in ("index.html.gz", "assets/index-new.js.gz", "app/index.html.gz", "app/assets/index-app2.js.gz"):
            (w / name).write_bytes(b"x")
        d = self.make(ui="legacy")
        d.www_dir = w
        order: list[str] = []
        d.deploy_file_if_changed = lambda src, dst, *a, **k: order.append(dst) or True

        def ssh(cmd):
            if cmd.startswith("for f in /cache/www/app/assets/*"):
                return subprocess.CompletedProcess(cmd, 0, "index-app1.js.gz\nindex-app2.js.gz\n", "")
            if cmd.startswith("rm -f '/cache/www/"):
                order.append(cmd.split("'")[1])
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.run_ssh = ssh
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertTrue(d.deploy_webui_files())
        self.assertEqual(order[:2], ["/cache/www/app/assets/index-app2.js.gz", "/cache/www/assets/index-new.js.gz"])
        self.assertEqual(set(order[2:4]), {"/cache/www/app/index.html.gz", "/cache/www/index.html.gz"}, order)
        self.assertEqual(order[4:], ["/cache/www/app/assets/index-app1.js.gz"], order)

    def test_web_ui_without_the_new_app_removes_the_hubs(self):
        """An older build, or one whose app failed, must not leave an app of another version at
        /app/; it goes before the upload, which then has its room"""
        for has_app in (True, False):
            with self.subTest(has_app=has_app):
                www = tempfile.TemporaryDirectory()
                self.addCleanup(www.cleanup)
                w = pathlib.Path(www.name)
                (w / "assets").mkdir()
                (w / "index.html.gz").write_bytes(b"x")
                if has_app:
                    (w / "app").mkdir()
                    (w / "app" / "index.html.gz").write_bytes(b"x")
                d = self.make(ui="legacy")
                d.www_dir = w
                order: list[str] = []
                d.deploy_file_if_changed = lambda src, dst, *a, **k: order.append(dst) or True
                d.run_ssh = lambda cmd: order.append(cmd) or subprocess.CompletedProcess(cmd, 0, "", "")
                with contextlib.redirect_stdout(io.StringIO()):
                    self.assertTrue(d.deploy_webui_files())
                removed = [i for i, o in enumerate(order) if o.startswith("rm -rf /cache/www/app ")]
                self.assertEqual(removed, [] if has_app else [0], order)

    def run_webui_upload(self, refuse):
        """The web UI step with the upload of each file answered by refuse(dst): None for a
        success, else the reason deploy_file_if_changed() records ("no space", "upload failed").
        Returns the order of uploads (dst), purges ("purge <name>") and the stderr."""
        www = tempfile.TemporaryDirectory()
        self.addCleanup(www.cleanup)
        w = pathlib.Path(www.name)
        (w / "assets").mkdir()
        for name in ("index.html.gz", "index.html", "favicon.ico", "assets/index-new.js.gz", "assets/z.css.gz"):
            (w / name).write_bytes(b"x")
        d = self.make(ui="legacy")
        d.www_dir = w
        order: list[str] = []
        remote = {"index-old.js.gz", "z.css.gz"}

        def upload(src, dst, *a, **k):
            order.append(dst)
            why = refuse(dst, order)
            if why:
                d.deploy_failures.append(f"{dst} ({why})")
                return False
            if dst.startswith("/cache/www/assets/"):
                remote.add(dst.rsplit("/", 1)[1])
            return True

        def ssh(cmd):
            if cmd.startswith("for f in /cache/www/assets/*"):
                return subprocess.CompletedProcess(cmd, 0, "".join(f"{f}\n" for f in sorted(remote)), "")
            if cmd.startswith("rm -f '/cache/www/assets/"):
                name = cmd.split("'")[1].rsplit("/", 1)[1]
                order.append(f"purge {name}")
                remote.discard(name)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.deploy_file_if_changed = upload
        d.run_ssh = ssh
        err = io.StringIO()
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
            ok = d.deploy_webui_files()
        return ok, order, err.getvalue()

    def test_webui_asset_refused_leaves_the_whole_old_web_ui(self):
        ok, order, err = self.run_webui_upload(
            lambda dst, _: "upload failed" if dst.endswith("index-new.js.gz") else None)
        self.assertFalse(ok)
        self.assertFalse([o for o in order if "index.html" in o], f"page uploaded without its bundle: {order}")
        self.assertFalse([o for o in order if o.startswith("purge")], f"old assets purged: {order}")
        self.assertIn("keeps its whole old web UI", err)

    def test_webui_asset_refused_for_room_purges_and_tries_once_more(self):
        ok, order, err = self.run_webui_upload(
            lambda dst, o: "no space" if dst.endswith("index-new.js.gz") and "purge index-old.js.gz" not in o else None)
        self.assertTrue(ok, err)
        bundle = [i for i, o in enumerate(order) if o.endswith("index-new.js.gz")]
        self.assertEqual(len(bundle), 2, order)
        self.assertLess(bundle[0], order.index("purge index-old.js.gz"), order)
        self.assertLess(order.index("purge index-old.js.gz"), bundle[1], order)
        self.assertGreater(order.index("/cache/www/index.html.gz"), bundle[1], order)
        self.assertEqual(sum(o.startswith("purge") for o in order), 1, order)

    def test_webui_asset_refused_for_room_twice_says_the_web_ui_does_not_load(self):
        ok, order, err = self.run_webui_upload(lambda dst, _: "no space" if dst.endswith("index-new.js.gz") else None)
        self.assertFalse(ok)
        self.assertEqual(sum(o.endswith("index-new.js.gz") for o in order), 2, order)
        self.assertFalse([o for o in order if "index.html" in o], order)
        self.assertIn("does not load until a deploy gets through", err)

    def test_webui_page_refused_keeps_the_old_assets(self):
        ok, order, err = self.run_webui_upload(lambda dst, _: "no space" if dst.endswith("index.html.gz") else None)
        self.assertFalse(ok)
        self.assertFalse([o for o in order if o.startswith("purge")], f"old assets purged: {order}")
        self.assertIn("keeps its old web UI", err)

    def test_ssh_calls_end_when_the_hub_goes_silent(self):
        cmd = self.make().get_ssh_cmd("true")
        joined = " ".join(cmd)
        self.assertIn("ServerAliveInterval=5", joined)
        self.assertIn("ServerAliveCountMax=2", joined)


class RestartChmodSkipsLinks(unittest.TestCase):
    """The restart's chmod makes the programs executable without following a link: busybox and
    dropbearmulti in /data/harmony/bin link into the 6.18 root file system, and a chmod through
    them copied each program into the overlay's upper layer (1 MB of flash)."""

    def test_links_left_alone(self):
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            (root / "data/harmony/bin").mkdir(parents=True)
            (root / "rom").mkdir()
            rom = root / "rom/busybox"
            rom.write_text("x")
            rom.chmod(0o644)
            (root / "data/harmony/bin/busybox").symlink_to(rom)
            prog = root / "data/harmony/bin/hub_daemon"
            prog.write_text("x")
            prog.chmod(0o644)
            script = root / "data/harmony/init.sh"
            script.write_text("x")
            script.chmod(0o644)
            chmod = deploy_hub.HubDeployer.RESTART_CMD.split("; mkdir ")[0].replace("/data/", f"{root}/data/")
            subprocess.run(["sh", "-c", chmod], check=True)
            self.assertEqual(rom.stat().st_mode & 0o777, 0o644)
            self.assertTrue(prog.stat().st_mode & 0o100)
            self.assertTrue(script.stat().st_mode & 0o100)


if __name__ == "__main__":
    unittest.main(verbosity=2)
