#!/usr/bin/env python3
"""An installed update that does not work goes back to the previous version by itself (roadmap 6.1).

"update.sh apply" runs in the sandbox of tests/test_update_apply.py with the real update_trial.sh and
finish_install.sh, and its limits in seconds instead of minutes. hub_daemon, hub_rf and hub_btstack
are real processes: one small C program, whose last line says how that version behaves (works,
crashes, hangs, starts slowly, keeps restarting) and which port it answers on. A small init.sh
supervises them. The new hub_daemon rewrites the settings when it starts, and adds one.

Power cuts kill every process of the sandbox and empty /tmp; a start runs the real block of
rcS.local, then the installed init.sh.
"""

from __future__ import annotations

import concurrent.futures
import os
import pathlib
import signal
import socket
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import test_update_apply as tua  # noqa: E402

TRIAL = tua.SCRIPT.with_name("update_trial.sh")
RCS = tua.SCRIPT.with_name("rcS.local")
SERVICES = ("hub_daemon", "hub_rf", "hub_btstack")
GOOD, LIMIT = 2, 7

SERVICE_C = r"""
#include <arpa/inet.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
/* the last line of the program file: "<version> <mode> <port> <config folder>" */
int main(int argc, char **argv) {
    char tail[600] = "", version[16], mode[16], dir[400], path[500];
    int port = 0, on = 1;
    FILE *f = fopen("/proc/self/exe", "r");
    fseek(f, -(long)(sizeof(tail) - 1), SEEK_END);
    fread(tail, 1, sizeof(tail) - 1, f);
    fclose(f);
    if (sscanf(tail + sizeof(tail) - 1 - 512, " %15s %15s %d %399s", version, mode, &port, dir) != 4) return 9;
    if (strstr(argv[0], "hub_daemon") && strcmp(version, "new") == 0) {
        snprintf(path, sizeof(path), "%s/devices.json", dir);
        f = fopen(path, "w");
        fputs("new format\n", f);
        fclose(f);
        snprintf(path, sizeof(path), "%s/activities.json", dir);
        unlink(path);
        snprintf(path, sizeof(path), "%s/tokens.json", dir);
        fclose(fopen(path, "w"));
    }
    if (strcmp(mode, "crash") == 0) return 1;
    if (strcmp(mode, "restart") == 0) { sleep(1); return 1; }
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    if (port && (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(s, 8) != 0)) return 2;
    if (!port || strcmp(mode, "hang") == 0) for (;;) pause();
    if (strcmp(mode, "slow") == 0) sleep(4);
    signal(SIGPIPE, SIG_IGN);
    for (;;) {
        char buf[1024];
        int c = accept(s, NULL, NULL);
        const char *r = "HTTP/1.0 200 OK\r\n\r\n{\"ok\": true, \"service\": \"hub_daemon\"}\n";
        read(c, buf, sizeof(buf));
        write(c, r, strlen(r));
        close(c);
    }
}
"""

INIT = """#!/bin/sh
# @TAG@ init.sh
stop() {
  touch @ROOT@/tmp/harmony_stop
  for p in $(cat @ROOT@/tmp/harmony_supervisors.pid 2>/dev/null); do kill -9 $p 2>/dev/null; done
  rm -f @ROOT@/tmp/harmony_supervisors.pid
  killall -9 hub_daemon hub_rf hub_btstack
}
case "$1" in
  stop) stop; exit 0 ;;
  restart) stop; sh "$0" start & exit 0 ;;
esac
rm -f @ROOT@/tmp/harmony_stop
echo @TAG@ >> @ROOT@/started
(
  while [ ! -f @ROOT@/tmp/harmony_stop ]; do
    for s in hub_daemon hub_rf hub_btstack; do
      eval "p=\\$pid_$s"
      [ -n "$p" ] && kill -0 $p 2>/dev/null && continue
      @ROOT@/data/harmony/bin/$s & eval "pid_$s=$!"
      [ $s = hub_btstack ] && echo $! > @ROOT@/tmp/hub_btstack.pid
    done
    sleep 0.3
  done
) > /dev/null 2>&1 &
echo $! > @ROOT@/tmp/harmony_supervisors.pid
"""

# only the processes of this sandbox
KILLALL = """#!/bin/sh
for p in /proc/[0-9]*; do
  case "$(readlink $p/exe 2>/dev/null)" in @ROOT@/data/harmony/bin/hub_*) kill -9 ${p#/proc/} 2>/dev/null ;; esac
done
exit 0
"""

# CMD that cuts the power once call number $UPD_CUT (counted in <root>/calls) is done
CUT = """#!/bin/sh
for last; do :; done
case "$last" in @ROOT@/data/*|@ROOT@/etc/*) ;; *) exec /bin/@CMD@ "$@" ;; esac
n=$(( $(cat @ROOT@/calls 2>/dev/null || echo 0) + 1 ))
echo $n > @ROOT@/calls
/bin/@CMD@ "$@"
rc=$?
[ $n = "$UPD_CUT" ] && kill -9 0
exit $rc
"""


def free_ports(count: int) -> list[int]:
    socks = [socket.socket() for _ in range(count)]
    for s in socks:
        s.bind(("127.0.0.1", 0))
    ports = [s.getsockname()[1] for s in socks]
    for s in socks:
        s.close()
    return ports


def boot_block() -> str:
    text = RCS.read_text()
    return text[text.index("# An update on trial"):text.index("# 1. Reboot counter")]


@unittest.skipUnless(os.path.isdir("/proc/self"), "needs /proc")
class BtstackInstances(unittest.TestCase):
    def test_the_default_instance_counts(self):
        """One hub_btstack per Bluetooth adapter: up takes the default one's pid file, not the first
        pid of the program, so another instance neither hides a crash nor counts as a restart"""
        text = TRIAL.read_text()
        func = text[text.index("up() {"):]
        func = func[:func.index("\n}\n") + 3]
        with tempfile.TemporaryDirectory() as tmp:
            for d in ("tmp", "data/harmony/bin"):
                (pathlib.Path(tmp) / d).mkdir(parents=True)
            prog = pathlib.Path(tmp) / "data/harmony/bin/hub_btstack"
            subprocess.run(["cp", "/bin/sleep", str(prog)], check=True)
            func = func.replace("/data/harmony", f"{tmp}/data/harmony").replace("/tmp/hub", f"{tmp}/tmp/hub")
            pid_file = pathlib.Path(tmp) / "tmp/hub_btstack.pid"
            procs = [subprocess.Popen([str(prog), "30"]) for _ in range(2)]
            other, default = (p.pid for p in procs)
            time.sleep(0.2)

            def up() -> str:
                return subprocess.run(["sh", "-c", f"pidof() {{ echo {other} {default}; }}\n{func}\nup hub_btstack"],
                                      capture_output=True, text=True, timeout=10).stdout.strip()
            try:
                self.assertEqual(up(), "", "no default instance yet")
                pid_file.write_text(f"{default}\n")
                self.assertEqual(up(), str(default))
                procs[1].kill()
                procs[1].wait()
                self.assertEqual(up(), "", "the default is gone, the other one runs")
            finally:
                for p in procs:
                    p.kill()
                    p.wait()


class UpdateTrial(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory()
        src = pathlib.Path(cls.build.name) / "service.c"
        src.write_text(SERVICE_C)
        subprocess.run(["gcc", "-w", "-o", str(src.with_suffix("")), str(src)], check=True)
        cls.elf = src.with_suffix("").read_bytes()

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def setUp(self):
        u = self.u = tua.UpdateApply("run_apply")
        u.setUp()
        self.root, self.data = u.root, u.data
        self.prev = self.data / "update_prev"
        self.ports = dict(zip(SERVICES, [*free_ports(2), 0]))
        fb = self.root / "fakebin"
        (fb / "sleep").unlink()
        u.write(fb / "killall", KILLALL.replace("@ROOT@", str(self.root)), 0o755)
        u.write(self.root / "cache/bin/busybox", self.busybox(), 0o755)
        u.new_files["bin/busybox"] = self.busybox() + "# new\n"
        u.script.write_text(self.sandboxed(tua.SCRIPT.read_text()))
        trial = self.sandboxed(TRIAL.read_text()).replace("-lt 60 ]", "-lt 3 ]")
        u.write(self.data / "update_trial.sh", trial, 0o755)
        u.new_files["scripts/update_trial.sh"] = trial + "# new\n"
        for tag in ("old", "new"):
            text = INIT.replace("@ROOT@", str(self.root)).replace("@TAG@", tag)
            if tag == "old":
                u.write(self.data / "init.sh", text, 0o755)
            else:
                u.new_files["scripts/init.sh"] = text
        for name in SERVICES:
            self.service(name, "old", "works")
            self.service(name, "new", "works")
        self.settings = {"config/devices.json": "old devices\n", "config/activities.json": "old activities\n",
                         "mqtt.json": "secret\n", "bthid_host_target": "aa:bb\n"}
        for rel, text in self.settings.items():
            u.write(self.data / rel, text, 0o600)
        u.write(self.data / "remote_ui.version", tua.OLD_VER + "\n")
        u.write(self.root / "etc/harmony_version", tua.OLD_VER + "\n")
        self.build_id = f"version={tua.OLD_VER}\nchannel=dev\nsha={'a' * 40}\n"
        u.write(self.data / "installed_build", self.build_id)

    def tearDown(self):
        self.kill_all()
        self.u.tearDown()

    def save(self) -> pathlib.Path:
        """The Hub's flash as it is now, for restore()"""
        self.kill_all()
        kept = self.root / "serve/flash"
        kept.mkdir()
        subprocess.run(["cp", "-a", *(str(self.root / d) for d in ("data", "etc", "cache")), str(kept)], check=True)
        return kept

    def restore(self, kept: pathlib.Path):
        self.power_cut()
        for d in ("data", "etc", "cache"):
            subprocess.run(["rm", "-rf", str(self.root / d)], check=True)
            subprocess.run(["cp", "-a", str(kept / d), str(self.root / d)], check=True)

    def busybox(self) -> str:
        return tua.FAKE_BUSYBOX.replace("  wget)\n    shift\n", "  wget)\n    shift\n"
                                        '    case "$*" in *http://127.0.0.1:*) exec wget -t 1 "$@" ;; esac\n')

    def sandboxed(self, text: str) -> str:
        return (self.u.sandboxed(text).replace("127.0.0.1:8089", f"127.0.0.1:{self.ports['hub_daemon']}")
                .replace("127.0.0.1:8092", f"127.0.0.1:{self.ports['hub_rf']}"))

    def service(self, name: str, version: str, mode: str):
        tail = f" {version} {mode} {self.ports[name]} {self.data}/config "
        body = self.elf + tail.encode().ljust(512)
        if version == "new":
            self.u.new_files[f"bin/{name}"] = body
        else:
            path = self.data / "bin" / name
            path.unlink(missing_ok=True)
            path.write_bytes(body)
            path.chmod(0o755)

    # --- the Hub ---

    def env(self, **more: str) -> dict[str, str]:
        return {"PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin", "UPD_SERVE": str(self.root / "serve"),
                "UPDATE_TRIAL_GOOD_SECS": str(GOOD), "UPDATE_TRIAL_LIMIT_SECS": str(LIMIT),
                "UPDATE_TRIAL_POLL_SECS": "1", "UPDATE_ACTIVITY_FAIL_SECS": "1", **more}

    def kill_all(self):
        """Every process of the sandbox, those that others start meanwhile too. A program that has no
        path of the sandbox among its arguments (sleep 1, tar -x) has it in its PATH (env())"""
        root, clean, deadline = str(self.root).encode(), 0, time.monotonic() + 10
        while clean < 3:   # one look can miss a child whose parent ended while /proc was read
            self.assertLess(time.monotonic(), deadline, "processes of the sandbox are still there")
            found = False
            for p in pathlib.Path("/proc").glob("[0-9]*"):
                try:
                    if int(p.name) == os.getpid() or (p / "stat").read_text().rsplit(")", 1)[1].split()[0] in "ZX":
                        continue
                    if root in (p / "cmdline").read_bytes() or root in (p / "environ").read_bytes():
                        found = True
                        os.kill(int(p.name), signal.SIGKILL)
                except OSError:   # it ended, or it is another user's
                    continue
            clean = 0 if found else clean + 1
            time.sleep(0.02 if found else 0.005)

    def power_cut(self):
        self.kill_all()
        subprocess.run(["rm", "-rf", str(self.root / "tmp")], check=True)
        (self.root / "tmp").mkdir()

    def boot_trial(self, **env: str) -> int:
        """What rcS.local runs before init.sh; its exit code (-9: the power was cut)"""
        script = self.root / "boot.sh"
        script.write_text("#!/bin/sh\n" + self.sandboxed(boot_block()))
        return subprocess.run(["sh", str(script)], timeout=60, env=self.env(**env), start_new_session=True,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode

    def start_services(self):
        subprocess.run(["sh", str(self.data / "init.sh"), "start"], timeout=60, env=self.env(),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)

    def boot(self):
        self.assertEqual(self.boot_trial(), 0)
        self.start_services()

    def update(self, **env: str) -> subprocess.CompletedProcess[str]:
        self.u.serve_bundle()
        with open(self.root / "apply.log", "w+") as log:   # not a pipe: what it starts would keep it open
            r = subprocess.run(["sh", str(self.u.script), "apply", tua.REPO], stdout=log, stderr=log, timeout=90,
                               env=self.env(**env), start_new_session=True)
            log.seek(0)
            return subprocess.CompletedProcess(r.args, r.returncode, log.read(), "")

    def updated(self, **env: str) -> str:
        """The old version runs, then the update installs; its output"""
        self.start_services()
        self.wait(self.answers, 10, "the old services start")
        r = self.update(**env)
        self.assertEqual(r.returncode, 0, r.stdout)
        return r.stdout

    def answers(self) -> bool:
        try:
            with socket.create_connection(("127.0.0.1", self.ports["hub_daemon"]), 1) as s:
                s.settimeout(1)
                s.sendall(b"GET /health HTTP/1.0\r\n\r\n")
                return b"hub_daemon" in s.recv(1000)
        except OSError:
            return False

    def wait(self, cond, seconds: float, what: str):
        end = time.monotonic() + seconds
        while not cond():
            self.assertLess(time.monotonic(), end, f"{what}\n{self.log()}")
            time.sleep(0.1)

    def running(self, script: str) -> int:
        """How many processes run this script of the sandbox"""
        count = 0
        for p in pathlib.Path("/proc").glob("[0-9]*/cmdline"):
            try:
                count += str(self.data / script).encode() in p.read_bytes().split(b"\0")
            except OSError:
                continue
        return count

    def kernel_result(self):
        """$UPD_K6: what the kernel step returns (2: not written, the old kernel is whole)"""
        text = self.u.script.read_text()
        step = "  K6_REBOOT=0\n  apply_kernel6\n"
        self.assertEqual(text.count(step), 1)
        self.u.script.write_text(text.replace(step, '  K6_REBOOT=0\n  (exit "${UPD_K6:-1}")\n'))

    def serve_version(self, version: str):
        self.u.write(self.root / "serve/manifest.json", f'{{"version": "{version}", "files": {{}}}}\n')
        tag = "new network_manager.sh" if version == tua.NEW_VER else version
        self.u.new_files["scripts/network_manager.sh"] = f"#!/bin/sh\n# {tag}\n"

    def fake(self, cmd: str, body: str):
        """cmd does body first ($last: its last argument), then the real one"""
        self.u.write(self.root / "fakebin" / cmd, f'#!/bin/sh\nfor last; do :; done\n{body}\nexec /bin/{cmd} "$@"\n', 0o755)

    def log(self) -> str:
        path = self.root / "tmp/harmony-init.log"
        return path.read_text() if path.exists() else ""

    def trial_ends(self):
        self.wait(lambda: not self.prev.exists(), LIMIT + 25, "the trial does not end")

    # --- what is installed ---

    def program_set(self) -> str:
        new = []
        for key, body in self.u.new_files.items():
            if not key.startswith(("bin/hub_", "scripts/", "config/")):
                continue
            path = self.data / (key if key.startswith("bin/") else key.split("/")[1])
            new.append(path.read_bytes() == (body if isinstance(body, bytes) else body.encode()))
        return "new" if all(new) else "mixed" if any(new) else "old"

    def assert_old_is_back(self):
        self.assertEqual(self.program_set(), "old")
        self.assertEqual((self.root / "etc/init.d/rcS.local").read_text(), "#!/bin/sh\n# old rcS.local\n")
        for rel, text in self.settings.items():
            self.assertEqual((self.data / rel).read_text(), text, rel)
            self.assertEqual((self.data / rel).stat().st_mode & 0o777, 0o600, rel)
        self.assertFalse((self.data / "config/tokens.json").exists(), "a setting that came during the trial goes")
        self.assertEqual((self.data / "installed_build").read_text(), self.build_id)
        for path in (self.data / "VERSION", self.data / "remote_ui.version", self.root / "etc/harmony_version"):
            self.assertEqual(path.read_text().strip(), tua.OLD_VER, path.name)
        self.assertFalse(self.prev.exists(), "the copy of the settings goes")
        self.assertEqual([p for p in self.u.leftovers() if not p.startswith("serve/")], [])   # (save)
        self.assertEqual(list(self.data.glob("config/*.new")), [])

    def rolled_back(self) -> dict[str, str]:
        path = self.data / "update_rolled_back"
        return dict(line.split("=", 1) for line in path.read_text().splitlines()) if path.exists() else {}

    def assert_goes_back(self, *reasons: str, **env: str):
        self.updated(**env)
        self.assert_is_going_back(*reasons)

    def assert_is_going_back(self, *reasons: str):
        self.wait(lambda: self.rolled_back() and not self.prev.exists(), LIMIT + 25, "it does not go back")
        self.assert_old_is_back()
        got = self.rolled_back()
        self.assertIn(got.pop("reason"), reasons)
        self.assertEqual(got, {"version": tua.NEW_VER, "to": tua.OLD_VER})
        self.wait(self.answers, 10, "the old hub_daemon starts")
        time.sleep(1)
        self.assertEqual((self.root / "started").read_text().split()[-1], "old")
        self.assertFalse(self.prev.exists(), "what came back is not on trial")

    # --- tests ---

    def test_a_good_update_stays(self):
        self.updated()
        self.wait(lambda: (self.prev / "settings").exists(), 5, "the settings are kept")
        self.assertEqual(self.prev.stat().st_mode & 0o777, 0o700)
        self.assertEqual((self.prev / f"files{self.data}/mqtt.json").stat().st_mode & 0o777, 0o600)
        one = self.prev / f"files{self.data}/bin/hub_daemon"
        self.assertEqual(one.stat().st_nlink, 1, "the installed file under a second name, not a copy")
        self.trial_ends()
        self.assertEqual(self.program_set(), "new")
        self.assertEqual((self.data / "config/devices.json").read_text(), "new format\n")
        self.assertEqual(self.rolled_back(), {})
        self.assertEqual(self.u.version(), tua.NEW_VER)
        # nothing is judged any more: a hub_daemon that stops later is init.sh's business
        self.power_cut()
        self.boot()
        self.assertFalse(self.prev.exists())
        self.assertEqual(self.program_set(), "new")

    def test_the_kept_programs_take_no_room(self):
        """Hard links: the previous program on flash is the one that was installed"""
        inode = (self.data / "bin/hub_daemon").stat().st_ino
        self.service("hub_daemon", "new", "hang")
        self.updated()
        self.assertEqual((self.prev / f"files{self.data}/bin/hub_daemon").stat().st_ino, inode)
        self.trial_ends()
        self.assertEqual((self.data / "bin/hub_daemon").stat().st_ino, inode)

    def test_hub_daemon_that_crashes(self):
        self.service("hub_daemon", "new", "crash")
        self.assert_goes_back("hub_daemon")

    def test_hub_daemon_that_hangs(self):
        self.service("hub_daemon", "new", "hang")
        self.assert_goes_back("hub_daemon")

    def test_hub_rf_that_hangs(self):
        self.service("hub_rf", "new", "hang")
        self.assert_goes_back("hub_rf")

    def test_hub_btstack_that_crashes(self):
        self.service("hub_btstack", "new", "crash")
        self.assert_goes_back("hub_btstack")

    def test_an_init_sh_that_hangs(self):
        self.u.new_files["scripts/init.sh"] = "#!/bin/sh\nexec sleep 1000\n"
        self.assert_goes_back("hub_daemon")

    def test_a_service_that_keeps_restarting(self):
        """Up at nearly every look, but never the same process for the good time"""
        self.service("hub_btstack", "new", "restart")
        self.assert_goes_back("restarts", "hub_btstack")   # (the last look may fall between two of them)

    def test_an_init_sh_whose_stop_hangs(self):
        """The services and their supervisor still run: they end before the old ones come"""
        text = self.u.new_files["scripts/init.sh"]
        self.u.new_files["scripts/init.sh"] = text.replace("  stop) stop; exit 0 ;;", "  stop) exec sleep 1000 ;;")
        self.service("hub_rf", "new", "hang")
        self.assert_goes_back("hub_rf")
        self.assertEqual(self.running("init.sh"), 1, "one supervisor: the old one's")

    def test_a_kernel_that_was_not_written(self):
        """The update fails, but its programs are in place and run: they are on trial"""
        self.kernel_result()
        self.service("hub_daemon", "new", "crash")
        self.start_services()
        self.wait(self.answers, 10, "the old services start")
        r = self.update(UPD_K6="2")
        self.assertEqual(r.returncode, 1)
        self.assert_is_going_back("hub_daemon")

    def test_the_trial_waits_while_an_update_runs(self):
        self.service("hub_daemon", "new", "crash")
        self.updated()
        lock = self.root / "tmp/ota_update.lock/pid"
        self.u.write(lock, f"{os.getpid()}\n")
        time.sleep(LIMIT + 3)
        self.assertTrue((self.prev / "list").exists(), "still on trial")
        self.assertFalse((self.prev / "back").exists())
        lock.unlink()
        self.assert_is_going_back("hub_daemon")

    def test_an_update_that_ends_after_the_limit(self):
        """It has just stopped the services for the restart: the trial begins again"""
        limit = 10
        self.updated(UPDATE_TRIAL_GOOD_SECS="3", UPDATE_TRIAL_LIMIT_SECS=str(limit))
        lock = self.root / "tmp/ota_update.lock/pid"
        self.u.write(lock, f"{os.getpid()}\n")
        time.sleep(limit + 2)
        subprocess.run([str(self.data / "init.sh"), "stop"], env=self.env(), timeout=30)
        lock.unlink()
        time.sleep(3)
        self.start_services()
        self.trial_ends()
        self.assertEqual(self.program_set(), "new")
        self.assertEqual(self.rolled_back(), {})

    def test_an_update_while_the_files_go_back(self):
        """Half renamed, they are not another install: the update is refused, and going back ends"""
        hold = self.root / "hold"
        self.fake("mv", f'case "$last" in */bin/hub_rf) while [ -f {hold} ] && [ -f {self.prev}/back ]; do '
                        f'touch {hold}ing; sleep 0.1; done ;; esac')
        hold.touch()
        self.service("hub_daemon", "new", "crash")
        self.updated()
        self.wait((self.root / "holding").exists, LIMIT + 10, "it does not go back")
        self.assertEqual(self.program_set(), "mixed")
        r = self.update()
        self.assertEqual(r.returncode, 1)
        self.assertIn(f"going back from v{tua.NEW_VER}", r.stdout)
        hold.unlink()
        self.assert_is_going_back("hub_daemon")

    def test_an_update_that_starts_while_the_watcher_looks(self):
        """After its first look at the lock: it does not go back under the running update"""
        self.service("hub_daemon", "new", "crash")
        lock = self.root / "tmp/ota_update.lock/pid"
        updates = self.root / "updates"
        # each round of the watcher finds no update when it begins, and one after it looked for the
        # services (before the update: a shell remembers where it found sleep)
        self.fake("sleep", f'[ "$last" = 1 ] && [ -f {updates} ] && rm -f {lock}')
        self.fake("pidof", f"[ -f {updates} ] && echo {os.getpid()} > {lock}")
        self.updated()
        lock.parent.mkdir()
        updates.touch()
        time.sleep(LIMIT + 4)
        self.assertTrue((self.prev / "list").exists(), "still on trial")
        self.assertEqual(self.program_set(), "new")
        updates.unlink()
        lock.unlink(missing_ok=True)
        self.assert_is_going_back("hub_daemon")

    def test_another_build_of_the_version_on_trial(self):
        """Its kernel was not written: what is kept stays the version that worked"""
        self.updated(UPDATE_TRIAL_GOOD_SECS="60", UPDATE_TRIAL_LIMIT_SECS="60")
        self.u.write(self.data / "kernel_retry", tua.NEW_VER + "\n")
        self.service("hub_daemon", "new", "crash")
        self.u.new_files["scripts/network_manager.sh"] = "#!/bin/sh\n# another build\n"
        r = self.update()
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertNotIn("cannot go back", r.stdout)
        self.assert_is_going_back("hub_daemon")

    def test_one_watcher(self):
        self.updated(UPDATE_TRIAL_GOOD_SECS="60", UPDATE_TRIAL_LIMIT_SECS="60")
        for _ in range(2):
            subprocess.run(["sh", str(self.data / "update_trial.sh"), "start"], env=self.env(), timeout=30)
        self.assertEqual(self.running("update_trial.sh"), 1)

    def test_a_slow_start_stays(self):
        """hub_daemon answers late, and the good time ends after the limit"""
        self.service("hub_daemon", "new", "slow")
        self.updated(UPDATE_TRIAL_GOOD_SECS=str(LIMIT))
        self.trial_ends()
        self.assertEqual(self.program_set(), "new")
        self.assertEqual(self.rolled_back(), {})

    def test_a_service_that_did_not_work_before_or_is_off_does_not_count(self):
        for broken, off in (("hub_btstack", "rf"), ("hub_rf", "bt")):
            with self.subTest(broken=broken, off=off):
                self.tearDown()
                self.setUp()
                self.not_counted(broken, off)

    def not_counted(self, broken: str, off: str):
        self.service(broken, "old", "crash")
        for name in ("hub_btstack", "hub_rf"):
            self.service(name, "new", "crash")
        self.start_services()
        self.wait(self.answers, 10, "the old services start")
        self.u.write(self.data / f"{off}_disabled.conf", "")
        r = self.update()
        self.assertEqual(r.returncode, 0, r.stdout)
        self.trial_ends()
        self.assertEqual(self.program_set(), "new")

    def test_three_starts_without_success(self):
        """A Hub unplugged again and again: the fourth start brings the old version back before
        anything of the new one runs"""
        self.updated()
        for n in range(1, 4):
            self.power_cut()
            self.boot()
            self.assertEqual(self.starts_left(), 3 - n)
        self.power_cut()
        self.assertEqual(self.boot_trial(), 0)
        self.assert_old_is_back()
        self.assertEqual(self.rolled_back()["reason"], "starts")

    def test_a_cut_during_the_trial_starts_it_again(self):
        self.updated()
        self.power_cut()
        self.boot()
        self.trial_ends()
        self.assertEqual(self.program_set(), "new")

    def at_the_fourth_start(self):
        self.updated()
        self.wait(lambda: (self.data / "config/devices.json").read_text() == "new format\n", 10, "the new hub_daemon runs")
        self.power_cut()
        self.no_start_left()

    def starts_left(self) -> int:
        return len(list(self.prev.glob("start.*")))

    def no_start_left(self):
        for path in self.prev.glob("start.*"):
            path.unlink()

    # --- state is not a setting ---

    def test_the_running_activity_and_the_remotes_number_do_not_go_back(self):
        self.u.write(self.data / "current_activity", "-1\n")
        self.u.write(self.data / "config_version", "7\n")
        self.u.write(self.data / "remote_plugins.json", "no app\n")
        self.u.write(self.data / "ethernet.conf", "address 1\n")
        self.at_the_fourth_start()
        self.u.write(self.data / "current_activity", "tv\n")
        self.u.write(self.data / "config_version", "255\n")
        self.u.write(self.data / "remote_plugins.json", "one app\n")
        self.u.write(self.data / "ethernet.conf", "address 2\n")
        self.u.write(self.data / "ethernet.conf.prev", "address 1\n")
        images = [self.root / "tmp" / name for name in (
            "remote_ui.ota.gz", "remote_manifest.json", "remote_manifest.json.sig", "remote_ui.ota.channel",
            "remote_ui-shared.ota.gz", "remote_ui-shared.ota.channel")]
        for image in images:
            self.u.write(image, "the new version's\n")
        self.assertEqual(self.boot_trial(), 0)
        self.assert_old_is_back()
        self.assertEqual((self.data / "current_activity").read_text(), "tv\n")
        self.assertEqual((self.data / "config_version").read_text(), "1\n", "one that no remote has")
        self.assertEqual((self.data / "remote_plugins.json").read_text(), "one app\n")
        self.assertEqual((self.data / "ethernet.conf").read_text(), "address 2\n")
        self.assertTrue((self.data / "ethernet.conf.prev").exists())
        self.assertEqual([i.name for i in images if i.exists()], [], "the old hub_rf would send them")

    # --- a going back that does not finish ---

    def test_no_room_to_go_back(self):
        """The new version stays, for good: a later try would replace the settings changed since"""
        self.at_the_fourth_start()
        self.fake("ln", "exit 1")
        self.assertEqual(self.boot_trial(), 0)
        (self.root / "fakebin/ln").unlink()
        self.assertIn("no room to put it back", self.log())
        self.u.write(self.data / "mqtt.json", "changed later\n", 0o600)
        self.power_cut()
        self.assertEqual(self.boot_trial(), 0)
        self.assertEqual(self.program_set(), "new")
        self.assertEqual((self.data / "mqtt.json").read_text(), "changed later\n")
        self.assertTrue((self.data / "config/tokens.json").exists())
        self.assertEqual(self.u.leftovers(), [])
        self.serve_version("2.9.10")
        r = self.update()
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_room_is_kept_for_going_back(self):
        """The new version filled the flash: the reason and the links take the room that was kept"""
        self.at_the_fourth_start()
        room = self.prev / "room"
        self.assertEqual(room.stat().st_size, 64 * 1024)
        self.fake("ln", f"[ -e {room} ] && exit 1")
        (self.prev / "back").symlink_to(self.prev / "freed/back")   # cannot be written until then
        self.fake("rm", f'[ "$last" != {room} ] || mkdir {self.prev}/freed')
        self.assertEqual(self.boot_trial(), 0)
        self.assert_old_is_back()
        self.assertEqual(self.rolled_back()["reason"], "starts")

    def test_an_install_from_a_pc_before_going_back_ended(self):
        self.at_the_fourth_start()
        (self.prev / "back").write_text("starts\n")
        path = self.data / "bin/hub_rf"
        path.unlink()
        path.write_text("deployed\n")
        self.assertEqual(self.boot_trial(), 0)
        self.assertEqual(path.read_text(), "deployed\n")
        self.assertFalse(self.prev.exists())

    def test_damaged_kept_settings_remove_none(self):
        self.at_the_fourth_start()
        (self.prev / "settings").write_text("")
        self.assertEqual(self.boot_trial(), 0)
        for rel in ("mqtt.json", "bthid_host_target", "config/devices.json", "config/tokens.json"):
            self.assertTrue((self.data / rel).exists(), rel)
        self.assertEqual(self.program_set(), "new")
        self.assertFalse(self.prev.exists())

    def test_a_rename_that_fails_once(self):
        """The second try ends it before the old services start, the version and the notice too"""
        self.at_the_fourth_start()
        once = self.root / "failed"
        self.fake("mv", f'case "$last" in */devices.json) [ -f {once} ] || {{ touch {once}; exit 1; }} ;; esac')
        self.assertEqual(self.boot_trial(), 0)
        self.assertTrue(once.exists())
        self.assert_old_is_back()
        self.assertEqual(self.rolled_back()["reason"], "starts")

    def test_a_rename_that_fails_while_going_back(self):
        """init.sh finishes the switch; the settings changed since then stay at the next start"""
        self.at_the_fourth_start()
        self.fake("mv", 'case "$last" in */devices.json) exit 1 ;; esac')
        self.assertEqual(self.boot_trial(), 0)
        (self.root / "fakebin/mv").unlink()
        subprocess.run(["sh", str(self.data / "finish_install.sh")], env=self.env(), timeout=60)
        self.assertEqual(self.program_set(), "old")
        self.settings["mqtt.json"] = "changed later\n"
        self.u.write(self.data / "mqtt.json", "changed later\n", 0o600)
        self.u.write(self.data / "config/later.json", "new later\n")
        self.power_cut()
        self.assertEqual(self.boot_trial(), 0)
        self.assert_old_is_back()
        self.assertEqual((self.data / "config/later.json").read_text(), "new later\n")
        self.assertEqual(self.rolled_back()["reason"], "starts")

    def test_a_rename_that_fails_until_the_next_start(self):
        """The services run meanwhile and write settings: the next start still ends it, and these stay"""
        self.at_the_fourth_start()
        self.fake("mv", 'case "$last" in */bin/hub_rf) exit 1 ;; esac')
        self.assertEqual(self.boot_trial(), 0)
        (self.root / "fakebin/mv").unlink()
        self.assertEqual(self.program_set(), "mixed")
        self.settings["mqtt.json"] = "changed later\n"
        self.u.write(self.data / "mqtt.json", "changed later\n", 0o600)
        self.u.write(self.data / "config/later.json", "new later\n")
        self.power_cut()
        self.assertEqual(self.boot_trial(), 0)
        self.assert_old_is_back()
        self.assertEqual((self.data / "config/later.json").read_text(), "new later\n")
        self.assertEqual(self.rolled_back()["reason"], "starts")

    # --- an update whose files cannot all take their place ---

    def switch_that_stays_cut(self) -> str:
        """An update that could not rename hub_rf, then the power is cut; the body of an mv that never can"""
        self.start_services()
        self.wait(self.answers, 10, "the old services start")
        never = 'case "$last" in */bin/hub_rf) exit 1 ;; esac'
        self.fake("mv", never)
        r = self.update()
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn("restart the Hub, which finishes it", r.stdout)
        self.assertEqual(self.program_set(), "mixed")
        self.power_cut()
        return never

    def test_a_switch_that_cannot_be_finished_goes_back(self):
        """The file that cannot be renamed is still the old one: only the others have to go back"""
        self.switch_that_stays_cut()
        self.boot()
        self.assert_is_going_back("files")

    def test_a_switch_that_the_next_start_finishes_is_on_trial(self):
        self.switch_that_stays_cut()
        (self.root / "fakebin/mv").unlink()
        self.boot()
        self.assertEqual(self.program_set(), "new")
        self.trial_ends()
        self.assertEqual(self.rolled_back(), {})

    def test_a_switch_that_can_neither_be_finished_nor_undone(self):
        """What going back needs stays, with the reason that keeps init.sh from starting the services"""
        self.switch_that_stays_cut()
        self.fake("ln", "exit 1")
        for _ in range(2):
            self.assertEqual(self.boot_trial(), 0)
            self.assertEqual(self.program_set(), "mixed")
            self.assertEqual((self.prev / "back").read_text(), "files\n")
            self.assertTrue((self.prev / "list").exists())
            self.power_cut()
        (self.root / "fakebin/ln").unlink()
        self.boot()
        self.assert_is_going_back("files")

    def test_a_damaged_new_file_after_others_took_their_place(self):
        """The switch is dropped, and the Hub goes back"""
        self.switch_that_stays_cut()
        (self.data / "bin/hub_rf.new").write_text("cut")
        self.boot()
        self.assert_is_going_back("files")

    def test_a_damaged_kept_file_leaves_the_switch(self):
        """Nothing is given up: the start that can rename the file finishes the update"""
        self.switch_that_stays_cut()
        path = self.prev / f"files{self.data}/bin/hub_daemon"
        path.unlink()
        path.write_text("damaged\n")
        self.assertEqual(self.boot_trial(), 0)
        self.assertEqual(self.program_set(), "mixed")
        self.assertFalse((self.prev / "back").exists())
        (self.root / "fakebin/mv").unlink()
        self.assertEqual(self.boot_trial(), 0)
        self.assertEqual(self.program_set(), "new")

    def test_no_room_for_the_settings_until_the_new_files_go(self):
        self.switch_that_stays_cut()
        self.fake("cp", f'case "$*" in "-p "*) [ ! -e {self.data}/bin/hub_rf.new ] || exit 1 ;; esac')
        self.boot()
        self.assert_is_going_back("files")

    def test_no_room_for_the_settings_at_all(self):
        """They are kept once there is room"""
        self.switch_that_stays_cut()
        self.fake("cp", 'case "$*" in "-p "*) exit 1 ;; esac')
        self.assertEqual(self.boot_trial(), 0)
        self.assertEqual(self.program_set(), "mixed")
        self.assertEqual((self.prev / "back").read_text(), "files\n")
        (self.root / "fakebin/cp").unlink()
        self.power_cut()
        self.boot()
        self.assert_is_going_back("files")

    def test_only_a_start_of_the_hub_undoes_a_switch(self):
        self.switch_that_stays_cut()
        subprocess.run(["sh", str(self.data / "update_trial.sh"), "start"], env=self.env(), timeout=60)
        self.assertEqual(self.program_set(), "mixed")
        self.assertFalse((self.prev / "back").exists())

    def test_a_list_that_cannot_be_removed(self):
        """Every new file is in place: nothing to undo"""
        self.switch_that_stays_cut()
        (self.root / "fakebin/mv").unlink()
        self.fake("rm", 'case "$last" in */install_switch) exit 1 ;; esac')
        self.assertEqual(self.boot_trial(), 0)
        self.assertEqual(self.program_set(), "new")
        self.assertFalse((self.prev / "back").exists())

    def test_going_back_that_fails_twice_keeps_its_reason(self):
        self.at_the_fourth_start()
        self.fake("mv", 'case "$last" in */bin/hub_rf) exit 1 ;; esac')
        for _ in range(2):
            self.assertEqual(self.boot_trial(), 0)
            self.assertEqual(self.program_set(), "mixed")
            self.assertEqual((self.prev / "back").read_text(), "starts\n")
            self.power_cut()
        (self.root / "fakebin/mv").unlink()
        self.boot()
        self.assert_is_going_back("starts")

    def test_an_update_during_the_trial_is_not_undone(self):
        """Some files are of neither version of its list: only a later start finishes it"""
        self.updated(UPDATE_TRIAL_GOOD_SECS="60", UPDATE_TRIAL_LIMIT_SECS="60")
        self.wait(lambda: (self.prev / "settings").exists(), 5, "the settings are kept")
        self.kill_all()
        self.serve_version("2.9.10")
        self.service("hub_rf", "new", "slow")
        (self.root / "tmp/harmony_kernel_incomplete").touch()   # what lets another version in
        self.fake("mv", 'case "$last" in */bin/hub_rf) exit 1 ;; esac')
        self.assertEqual(self.update().returncode, 1)
        self.assertTrue((self.prev / "list.before").exists())
        self.power_cut()
        self.assertEqual(self.boot_trial(), 0)
        self.assertFalse((self.prev / "back").exists())
        self.assertTrue((self.data / "install_switch").exists())
        (self.root / "fakebin/mv").unlink()
        self.assertEqual(self.boot_trial(), 0)
        self.assertEqual(self.program_set(), "new")
        self.assertEqual((self.prev / "version").read_text().strip(), "2.9.10")

    def test_a_cut_at_each_rename_of_undoing_a_switch(self):
        never = self.switch_that_stays_cut()
        kept = self.save()
        call = 0
        while True:
            call += 1
            self.restore(kept)
            self.cutting("mv")
            cut = self.root / "fakebin/mv"
            cut.write_text(cut.read_text().replace("\nn=", f"\n{never}\nn=", 1))
            rc = self.boot_trial(UPD_CUT=str(call))
            self.fake("mv", never)
            if rc == 0:
                break
            with self.subTest(call=call):
                self.assertEqual(rc, -9)
                self.power_cut()
                self.assertEqual(self.boot_trial(), 0)
                self.assert_old_is_back()
                self.assertEqual(self.rolled_back()["reason"], "files")
        self.assertGreater(call, 3)

    def test_new_settings_without_a_list_go(self):
        self.u.write(self.data / "config/devices.json.new", "x\n")
        subprocess.run(["sh", str(self.data / "finish_install.sh")], env=self.env(), timeout=60)
        self.assertEqual(self.u.leftovers(), [])

    def cutting(self, cmd: str):
        """cmd cuts the power at call $UPD_CUT"""
        (self.root / "calls").unlink(missing_ok=True)
        self.u.write(self.root / "fakebin" / cmd, CUT.replace("@ROOT@", str(self.root)).replace("@CMD@", cmd), 0o755)

    def cut_each_step_of_going_back(self, cmd: str):
        self.at_the_fourth_start()
        kept = self.save()
        call = 0
        while True:
            call += 1
            self.restore(kept)
            self.cutting(cmd)
            rc = self.boot_trial(UPD_CUT=str(call))
            (self.root / "fakebin" / cmd).unlink()
            if rc == 0:
                break
            with self.subTest(call=call):
                self.assertEqual(rc, -9)
                self.power_cut()
                self.assertEqual(self.boot_trial(), 0)
                self.assert_old_is_back()
                self.assertEqual(self.rolled_back()["reason"], "starts")
        self.assertGreater(call, 3)

    def test_a_cut_at_each_link_of_going_back(self):
        self.cut_each_step_of_going_back("ln")

    def test_a_cut_at_each_rename_of_going_back(self):
        self.cut_each_step_of_going_back("mv")

    def test_a_cut_at_each_removal_of_going_back(self):
        self.cut_each_step_of_going_back("rm")

    def cut_each_step_of_the_update(self, cmd: str) -> set[str]:
        """The Hub starts with the old version and no trial, or with the new one on trial"""
        seen = set()
        kept = self.save()
        call = 0
        while True:
            call += 1
            self.restore(kept)
            self.u.write(self.root / "fakebin/sleep", tua.NOOP, 0o755)
            self.cutting(cmd)
            rc = self.update(UPD_CUT=str(call)).returncode
            (self.root / "fakebin" / cmd).unlink()
            (self.root / "fakebin/sleep").unlink()
            if rc == 0:
                return seen
            with self.subTest(call=call):
                self.assertEqual(rc, -9)
                self.power_cut()
                self.assertEqual(self.boot_trial(), 0)
                subprocess.run(["sh", str(self.data / "finish_install.sh")], env=self.env(), timeout=60)
                state = self.program_set()
                seen.add(state)
                self.assertEqual(self.prev.exists(), state == "new")
                self.assertEqual(self.u.leftovers(), [])
                if state == "new":
                    self.assertEqual((self.prev / "prev_version").read_text().strip(), tua.OLD_VER)

    def test_a_cut_at_each_link_of_the_update(self):
        self.assertIn("old", self.cut_each_step_of_the_update("ln"))

    def test_a_cut_at_each_rename_of_the_update(self):
        self.assertEqual(self.cut_each_step_of_the_update("mv"), {"old", "new"})

    def test_a_cut_at_each_rename_of_an_update_during_the_trial(self):
        """The version that is in place is on trial, under its own name, and can still go back"""
        self.updated(UPDATE_TRIAL_GOOD_SECS="60", UPDATE_TRIAL_LIMIT_SECS="60")
        self.wait(lambda: (self.prev / "settings").exists(), 5, "the settings are kept")
        kept = self.save()
        self.serve_version("2.9.10")
        self.u.write(self.root / "fakebin/sleep", tua.NOOP, 0o755)
        seen = set()
        call = 0
        rc = -9
        while rc != 0:
            self.restore(kept)
            (self.root / "tmp/harmony_kernel_incomplete").touch()   # what lets another version in
            if call == 0:   # first a cut right before the switch, where all of the trial names the new version
                self.fake("rm", f'[ "$last" != {self.prev}/back ] || kill -9 0')
            else:
                self.cutting("mv")
            rc = self.update(UPD_CUT=str(call)).returncode
            (self.root / "fakebin" / ("mv" if call else "rm")).unlink()
            with self.subTest(call=call):
                self.assertIn(rc, (0, -9) if call else (-9,))
                call += 1
                self.power_cut()
                self.assertEqual(self.boot_trial(), 0)
                self.kill_all()
                version = "2.9.10" if "2.9.10" in (self.data / "network_manager.sh").read_text() else tua.NEW_VER
                seen.add(version)
                self.assertEqual((self.prev / "version").read_text().strip(), version)
                self.assertEqual((self.prev / "prev_version").read_text().strip(), tua.OLD_VER)
        self.assertEqual(seen, {tua.NEW_VER, "2.9.10"})

    def test_no_room_for_the_settings(self):
        self.service("hub_daemon", "new", "crash")
        self.fake("cp", 'case "$*" in "-p "*) exit 1 ;; esac')
        self.no_way_back()

    def test_a_setting_that_is_not_copied_whole(self):
        self.fake("cp", 'case "$*" in "-p "*/mqtt.json\\ *) echo half > "$last"; exit 0 ;; esac')
        self.no_way_back()

    def test_a_setting_that_is_written_during_its_copy(self):
        """The third try has it whole"""
        tries = self.root / "tries"
        self.fake("cp", f'case "$*" in "-p "*/mqtt.json\\ *) echo >> {tries}; [ $(wc -l < {tries}) -lt 3 ] && '
                        '{ echo half > "$last"; exit 0; } ;; esac')
        self.updated(UPDATE_TRIAL_GOOD_SECS="60", UPDATE_TRIAL_LIMIT_SECS="60")
        self.assertEqual((self.prev / f"files{self.data}/mqtt.json").read_text(), "secret\n")

    def no_way_back(self):
        self.updated()
        self.assertFalse(self.prev.exists())
        self.assertIn("no room to keep the settings", self.log())
        self.assertEqual(self.program_set(), "new")

    def test_a_temporary_file_of_a_running_service(self):
        """It is not a setting, and a file that goes before its copy does not end the trial"""
        self.u.write(self.data / "config/devices.json.tmp.12.34", "half")
        self.fake("cp", 'case "$*" in "-p "*/mqtt.json\\ *) rm "$2"; exit 1 ;; esac')
        self.updated(UPDATE_TRIAL_GOOD_SECS="60", UPDATE_TRIAL_LIMIT_SECS="60")
        kept = (self.prev / "settings").read_text()
        self.assertIn("/config/devices.json\n", kept)
        self.assertNotIn(".tmp.", kept)
        self.assertNotIn("mqtt.json", kept)

    def test_an_update_that_keeps_nothing(self):
        """To another platform (the old programs would not run), and with plugins that wait in RAM"""
        text = self.u.script.read_text()
        function = text[text.index("keep_previous() {"):]
        function = function[:function.index("\n}\n") + 3]
        for name, stage, mark, calls in (("kept", "", "none", "keep 2.9.9 pending\n"), ("platform", "stage", "none", ""),
                                         ("plugins", "", "mark", "")):
            with self.subTest(name):
                self.u.write(self.root / "mark", "")
                self.u.write(self.root / "trial", 'echo "$*"\n')
                script = (f"cd {self.root}; STAGE={stage}; PLUGIN_MARK={mark}; TRIAL=trial; TRIAL_PREV=prev; NEW_VER=2.9.9\n"
                          f"PENDING=pending\n{function}keep_previous")
                r = subprocess.run(["sh", "-c", script], capture_output=True, text=True, check=True)
                self.assertEqual("".join(line + "\n" for line in r.stdout.splitlines() if line.startswith("keep")), calls)
                self.assertEqual("cannot go back" in r.stdout, name == "plugins")

    def test_a_link_is_not_kept(self):
        """The Linux 6.18 root file system sets its links again at each start"""
        path = self.data / "safe_reboot.sh"
        path.unlink()
        path.symlink_to(self.data / "network_manager.sh")
        self.updated(UPDATE_TRIAL_GOOD_SECS="60", UPDATE_TRIAL_LIMIT_SECS="60")
        self.assertNotIn("/safe_reboot.sh", (self.prev / "list").read_text())
        self.assertIn("/network_manager.sh", (self.prev / "list").read_text())

    def test_the_installed_version_again(self):
        """Its kernel was not written and its trial ended: no program changes, so nothing is missing"""
        self.updated()
        self.trial_ends()
        self.u.write(self.data / "kernel_retry", tua.NEW_VER + "\n")
        r = self.update()
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertNotIn("cannot go back", r.stdout)
        self.assertFalse(self.prev.exists())

    def test_programs_that_cannot_be_kept(self):
        self.fake("ln", '[ "$1" = "${1#-}" ] && exit 1')
        out = self.updated()
        self.assertIn("cannot go back to it by itself", out)
        self.assertFalse(self.prev.exists())
        self.assertEqual(self.program_set(), "new")

    def test_a_damaged_previous_file_changes_nothing(self):
        self.at_the_fourth_start()
        path = self.prev / f"files{self.data}/bin/hub_rf"
        path.unlink()
        path.write_text("damaged\n")
        self.assertEqual(self.boot_trial(), 0)
        self.assertEqual(self.program_set(), "new")
        self.assertFalse(self.prev.exists())
        self.assertEqual(self.u.leftovers(), [])

    def test_another_install_during_the_trial_ends_it(self):
        """build/deploy_hub.py put other programs there: they are neither judged nor replaced"""
        self.updated()
        path = self.data / "bin/hub_rf"
        path.unlink()
        path.write_text("deployed\n")
        self.trial_ends()
        self.assertEqual(path.read_text(), "deployed\n")
        self.assertEqual(self.rolled_back(), {})

    def test_another_update_waits_for_the_end_of_the_trial(self):
        self.updated(UPDATE_TRIAL_GOOD_SECS="60", UPDATE_TRIAL_LIMIT_SECS="60")
        before = (self.prev / "list").read_text()
        # an unwritten kernel lets only the version on trial in
        (self.data / "kernel_retry").write_text(tua.NEW_VER + "\n")
        self.serve_version("2.9.10")
        r = self.update()
        self.assertEqual(r.returncode, 1)
        self.assertIn(f"still checks that v{tua.NEW_VER} works", r.stdout)
        self.assertIn("state=failed", (self.root / "tmp/hub_update.state").read_text())
        self.assertEqual((self.prev / "list").read_text(), before)
        # the same version goes on, and what is kept is still the old version
        self.serve_version(tua.NEW_VER)
        (self.data / "kernel_retry").unlink()
        self.assertIn(f"still checks that v{tua.NEW_VER} works", self.update().stdout, "its kernel is written")
        (self.data / "kernel_retry").write_text(tua.NEW_VER + "\n")
        r = self.update()
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual((self.prev / "list").read_text(), before)
        self.assertEqual((self.prev / "prev_version").read_text().strip(), tua.OLD_VER)
        # and with half a kernel, which must not wait for the end of the trial
        (self.data / "kernel_retry").unlink(missing_ok=True)
        (self.root / "tmp/harmony_kernel_incomplete").touch()
        self.assertEqual(self.running("update_trial.sh"), 1)
        r = self.update()
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_an_update_killed_before_it_started_the_services(self):
        """No watcher runs. The same version finishes the update, another one waits for a restart"""
        reboot = (self.data / "safe_reboot.sh").read_text()
        self.updated()
        self.kill_all()
        self.serve_version("2.9.10")
        r = self.update()
        self.assertEqual(r.returncode, 1)
        self.assertIn("restart the Hub to finish it", r.stdout)
        # with half a kernel the Hub must not restart: any version may help, and what is kept stays
        kept = self.save()
        (self.root / "tmp/harmony_kernel_incomplete").touch()
        (self.prev / "start.1").unlink()
        (self.prev / "back").write_text("starts\n")   # a going back that a cut ended before it began
        del self.u.new_files["scripts/safe_reboot.sh"]   # this version does not bring it, the first one did
        r = self.update()
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual((self.prev / "version").read_text().strip(), "2.9.10")
        self.assertEqual(self.starts_left(), 3, "it has three starts of its own")
        self.assertFalse((self.prev / "back").exists(), "it is judged itself")
        self.kill_all()
        self.no_start_left()
        self.assertEqual(self.boot_trial(), 0)
        self.assert_old_is_back()
        self.assertEqual((self.data / "safe_reboot.sh").read_text(), reboot)
        self.restore(kept)
        self.u.write(self.data / "VERSION", tua.OLD_VER + "\n")
        self.serve_version(tua.NEW_VER)
        r = self.update()
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual((self.prev / "prev_version").read_text().strip(), tua.OLD_VER)

    def test_an_update_killed_around_its_switch_can_run_again(self):
        """Killed without a restart since: what it kept does not hold the next one up, which can still
        go back to the version from before both"""
        kept = self.save()
        call = 0
        for reached in (self.prev / "list", self.data / "install_switch"):
            with self.subTest(reached=reached.name):
                self.restore(kept)
                while not reached.exists():
                    call += 1
                    self.restore(kept)
                    self.cutting("mv")
                    self.assertEqual(self.update(UPD_CUT=str(call)).returncode, -9)
                (self.root / "fakebin/mv").unlink()
                self.assertEqual(self.program_set(), "old")
                r = self.update()
                self.assertEqual(r.returncode, 0, r.stdout)
                self.assertEqual(self.program_set(), "new")
                self.assertEqual((self.prev / "prev_version").read_text().strip(), tua.OLD_VER)

    def test_a_script_with_a_syntax_error_is_not_installed(self):
        self.u.new_files["scripts/rcS.local"] = "#!/bin/sh\nif true; then\n"
        r = self.update()
        self.assertEqual(r.returncode, 1)
        self.assertRegex(r.stdout, r"\[-\] \S+/rcS\.local of this version is damaged")
        self.assertEqual(self.program_set(), "old")
        self.assertEqual(self.u.leftovers(), [])
        self.assertFalse(self.prev.exists())

    def test_the_next_good_update_ends_the_notice(self):
        self.u.write(self.data / "update_rolled_back", f"version={tua.NEW_VER}\nto={tua.OLD_VER}\nreason=starts\n")
        self.updated()
        self.assertEqual(self.rolled_back(), {})


def run_one(name: str) -> tuple[str, int, str]:
    r = subprocess.run([sys.executable, __file__, f"UpdateTrial.{name}"], capture_output=True, text=True, timeout=600)
    return name, r.returncode, r.stdout + r.stderr


if __name__ == "__main__":
    if len(sys.argv) > 1:
        unittest.main(verbosity=2)
    # each test waits for real seconds in a sandbox of its own: a few at a time
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        for test, code, output in pool.map(run_one, unittest.TestLoader().getTestCaseNames(UpdateTrial)):
            print(f"{'ok' if code == 0 else 'FAIL'} {test}" + ("" if code == 0 else f"\n{output}"), flush=True)
            bad += code != 0
    sys.exit(1 if bad else 0)
