#!/usr/bin/env python3
"""payload/scripts/safe_reboot.sh must stop the init.sh supervisor loops, run on the host.

The script runs with sh in a sandbox: every absolute device path is moved under a
temporary root, and killall, mount, sleep, sync and reboot are stubs first in PATH.
A stand-in supervisor loop (the shape of the init.sh loops: exit on /tmp/harmony_stop,
otherwise keep restarting the daemon) is started and its pid recorded in
/tmp/harmony_supervisors.pid, as init.sh does. When reboot -f runs, the loop must be
gone and the stop flag set; otherwise the loop starts hub_rf again inside the reboot
window. With /tmp/harmony_kernel_incomplete (a failed kernel write) it refuses and stops nothing,
unless --force. With a root file system staged for the restart it runs update.sh kpkg-sync first
(the kernel module packages of that system, docs/KERNEL_PACKAGES.md), before anything stops; when
that fails and the Hub's data are on a stick (or its Wi-Fi is a USB adapter), it does not restart.
"""

from __future__ import annotations

import os
import pathlib
import re
import subprocess
import tempfile
import time
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "safe_reboot.sh"

DEVICE_DIRS = "data|tmp|etc|cache"
STUBS = ("killall", "mount", "sleep", "sync")


def alive(pid: int) -> bool:
    try:
        stat = pathlib.Path(f"/proc/{pid}/stat").read_text()
    except OSError:
        return False
    return stat.rsplit(")", 1)[1].split()[0] != "Z"


class SafeReboot(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = pathlib.Path(self.tmp.name)
        self.root = base / "root"
        self.stub = base / "stub"
        self.stub.mkdir()
        (self.root / "tmp").mkdir(parents=True)
        for name in STUBS:
            p = self.stub / name
            p.write_text("#!/bin/sh\nexit 0\n")
            p.chmod(0o755)
        self.at_reboot = base / "at_reboot"
        reboot = self.stub / "reboot"
        reboot.write_text(
            "#!/bin/sh\n"
            f"ls '{self.root}/tmp' > '{self.at_reboot}'\n"
            "exit 0\n"
        )
        reboot.chmod(0o755)
        self.pids: list[int] = []

    def tearDown(self):
        for pid in self.pids:
            try:
                os.kill(pid, 9)
            except OSError:
                pass
        self.tmp.cleanup()

    def start_supervisor(self) -> int:
        """Start a detached loop shaped like the init.sh supervisors and record its pid."""
        tmp = self.root / "tmp"
        loop = (
            "while true; do "
            f"[ -f '{tmp}/harmony_stop' ] && exit 0; "
            f"echo restart >> '{tmp}/restarts'; "
            "/bin/sleep 0.2; "
            "done"
        )
        out = subprocess.run(
            ["sh", "-c", f"sh -c \"{loop}\" >/dev/null 2>&1 & echo $!"],
            capture_output=True, text=True, check=True, timeout=10,
        )
        pid = int(out.stdout.strip())
        self.pids.append(pid)
        with open(tmp / "harmony_supervisors.pid", "a") as f:
            f.write(f"{pid}\n")
        return pid

    def run_script(self, *args: str) -> int:
        text = SCRIPT.read_text()
        text = re.sub(r"(?<![\w./$-])/(" + DEVICE_DIRS + r")/", lambda m: f"{self.root}/{m.group(1)}/", text)
        script = pathlib.Path(self.tmp.name) / "safe_reboot.sh"
        script.write_text(text)
        env = dict(os.environ, PATH=f"{self.stub}:/usr/bin:/bin")
        return subprocess.run(["sh", str(script), *args], env=env, capture_output=True, text=True, timeout=30).returncode

    def test_supervisors_stopped_before_reboot(self):
        pid = self.start_supervisor()
        time.sleep(0.3)
        self.assertTrue(alive(pid), "stand-in supervisor did not start")
        self.run_script()
        self.assertTrue(self.at_reboot.exists(), "reboot -f was not reached")
        self.assertIn("harmony_stop", self.at_reboot.read_text().split(),
                      "stop flag must be set before reboot -f")
        deadline = time.time() + 2
        while alive(pid) and time.time() < deadline:
            time.sleep(0.05)
        self.assertFalse(alive(pid), "a supervisor loop survived safe_reboot.sh and keeps restarting daemons")
        self.assertFalse((self.root / "tmp" / "harmony_supervisors.pid").exists())

    def test_runs_without_supervisors(self):
        self.run_script()
        self.assertTrue(self.at_reboot.exists(), "reboot -f must still run when no supervisor pid file exists")

    def test_refused_while_the_kernel_is_incomplete(self):
        # /tmp/harmony_kernel_incomplete (update.sh): no bootable kernel, a restart would not come
        # back; nothing is stopped either. --force restarts anyway.
        (self.root / "tmp" / "harmony_kernel_incomplete").write_text("")
        pid = self.start_supervisor()
        time.sleep(0.3)
        rc = self.run_script()
        # 0: the API routes run "safe_reboot.sh || ... reboot -f", any other code starts that fallback
        self.assertEqual(rc, 0, "a refusal must exit 0")
        self.assertFalse(self.at_reboot.exists(), "reboot -f ran with the kernel partition incomplete")
        self.assertFalse((self.root / "tmp" / "harmony_stop").exists())
        self.assertTrue(alive(pid), "the services were stopped although nothing restarts")
        self.run_script("--force")
        self.assertTrue(self.at_reboot.exists(), "--force must restart")


    def fake_update(self) -> pathlib.Path:
        log = pathlib.Path(self.tmp.name) / "update_calls"
        u = self.root / "data/harmony/update.sh"
        u.parent.mkdir(parents=True)
        # the stop flag must not be there yet: the sync runs while the services still run
        u.write_text(f"#!/bin/sh\n# kpkg-sync\nstop=no; [ -e '{self.root}/tmp/harmony_stop' ] && stop=yes\n"
                     f"echo \"$* stop=$stop\" >> '{log}'\nexit 1\n")
        u.chmod(0o755)
        return log

    def test_packages_of_a_staged_system_first(self):
        log = self.fake_update()
        (self.root / "cache/kernel6").mkdir(parents=True)
        (self.root / "cache/kernel6/rootfs.sqfs").write_text("R")
        self.run_script()
        self.assertEqual(log.read_text().split("\n")[:1], ["kpkg-sync stop=no"])
        self.assertTrue(self.at_reboot.exists(), "the Hub can do without the package: it restarts")

    def test_no_restart_into_a_system_that_cannot_reach_the_stick(self):
        for flag in ("cache/kernel6/usb-storage", "tmp/harmony_wifi_adapter"):
            with self.subTest(flag=flag):
                self.tearDown()
                self.setUp()
                self.fake_update()
                u = self.root / "data/harmony/update.sh"
                u.write_text(u.read_text().replace("exit 1\n", "echo '[*] x'\necho '[-] no network'\nexit 1\n"))
                (self.root / "cache/kernel6").mkdir(parents=True)
                (self.root / "cache/kernel6/rootfs.sqfs").write_text("R")
                (self.root / flag).write_text("1234-abcd\n")
                # the state the update left: services stopped for the kernel write, "restarting"
                (self.root / "tmp/harmony_stop").write_text("")
                (self.root / "tmp/hub_update.state").write_text("state=restarting\nversion=4.1.0\nrun=abc-1\n")
                (self.root / "tmp/update_apply.log").write_text("[+] Update applied\n")
                init = self.root / "data/harmony/init.sh"
                init.write_text(f"#!/bin/sh\necho \"$*\" > '{self.root}/init_calls'\n")
                init.chmod(0o755)
                self.assertEqual(self.run_script(), 0, "any other code starts the API routes' own reboot")
                self.assertFalse(self.at_reboot.exists())
                for _ in range(50):
                    if (self.root / "init_calls").exists():
                        break
                    time.sleep(0.05)
                self.assertEqual((self.root / "init_calls").read_text().strip(), "restart", "the services run again")
                self.assertFalse((self.root / "tmp/harmony_stop").exists())
                self.assertEqual((self.root / "tmp/hub_update.state").read_text(), "state=failed\nrun=abc-1\n")
                shown = (self.root / "tmp/update_apply.log").read_text()
                self.assertTrue(shown.startswith("[-] Not restarted"), shown)
                self.assertIn("no network", shown)
                self.run_script("--force")
                self.assertTrue(self.at_reboot.exists(), "--force restarts")

    def test_no_sync_without_a_staged_system(self):
        log = self.fake_update()
        self.run_script()
        self.assertFalse(log.exists())
        self.assertTrue(self.at_reboot.exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
