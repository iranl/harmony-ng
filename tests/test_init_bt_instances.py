#!/usr/bin/env python3
"""payload/scripts/init.sh: one hub_btstack per Bluetooth adapter (docs/API.md 6.10).

bt_named_tick starts the instance of an adapter other than "default" when it is not running, leaves
a running one alone, and starts one that exited again after its backoff (5 s, doubled up to 80 s,
back to 5 s after a minute of running). bt_default_alive tells the default instance from the
others by its pid file once there are others. The functions run in sh, taken from init.sh, with
/tmp moved to a temporary directory; a script that execs a copy of sleep plays hub_btstack.
"""

from __future__ import annotations

import json
import os
import pathlib
import re
import shutil
import subprocess
import tempfile
import time
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
INIT = REPO_DIR / "payload" / "scripts" / "init.sh"


def section(root: pathlib.Path) -> str:
    """The whole of section 6.3, one supervisor pass"""
    text = INIT.read_text()
    body = text[text.index("    # 6.3 BTstack Bluetooth Engine"):text.index("    # 6.4 CC2544 RF Daemon")]
    return re.sub(r"(?<![\w./$-])/(tmp/|sys/|data/|proc/uptime|proc/mtd|lib/firmware)",
                  lambda m: f"{root}{m.group(0)}", body)


def functions(root: pathlib.Path) -> str:
    text = INIT.read_text()
    start = text.index("    bt_default_alive() {")
    end = text.index("\n    }\n", text.index("    bt_named_tick() {")) + len("\n    }\n")
    body = text[start:end]
    return re.sub(r"(?<![\w./$-])/tmp/", f"{root}/tmp/", body)


class NamedInstances(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        (self.root / "tmp").mkdir()
        self.real = self.root / "hub_btstack_real"  # its name has hub_btstack: init.sh greps cmdline
        shutil.copy(shutil.which("sleep"), self.real)
        self.bin = self.root / "hub_btstack"
        self.starts = self.root / "starts"
        self.mode = self.root / "mode"  # "run" or "exit"
        self.mode.write_text("run")
        self.bin.write_text(
            "#!/bin/sh\n"
            f'echo "$*" >> "{self.starts}"\n'
            f'[ "$(cat "{self.mode}")" = exit ] && exit 3\n'
            f'echo $$ > "{self.root}/tmp/hub_btstack-$2.pid"\n'
            f'exec "{self.real}" 30\n')
        self.bin.chmod(0o755)
        self.log = self.root / "log"
        self.state = self.root / "state"
        self.pids: list[int] = []

    def tearDown(self):
        for p in self.root.glob("tmp/*.pid"):
            try:
                os.kill(int(p.read_text().strip()), 9)
            except (ValueError, ProcessLookupError):
                pass
        self.tmp.cleanup()

    def tick(self, now: int) -> dict[str, str]:
        """One bt_named_tick usb1 at uptime now, with the state of the last call"""
        script = (
            f'LOG="{self.log}"; _bt_bin="{self.bin}"; _now={now}\n'
            f'[ -f "{self.state}" ] && . "{self.state}"\n'
            + functions(self.root) +
            "bt_named_tick usb1\n"
            f'echo "_pid_bt_usb1=\'$_pid_bt_usb1\'; _started_bt_usb1=$_started_bt_usb1; '
            f'_delay_bt_usb1=$_delay_bt_usb1; _backoff_bt_usb1=$_backoff_bt_usb1" > "{self.state}"\n')
        subprocess.run(["sh", "-c", script], check=True, timeout=10)
        time.sleep(0.3)  # the started script writes its pid file
        st = {}
        for part in self.state.read_text().strip().split("; "):
            k, v = part.split("=", 1)
            st[k] = v.strip("'")
        return st

    def start_count(self) -> int:
        return len(self.starts.read_text().splitlines()) if self.starts.exists() else 0

    def kill_instance(self):
        pid = int((self.root / "tmp" / "hub_btstack-usb1.pid").read_text())
        os.kill(pid, 9)
        time.sleep(0.2)

    def test_start_keep_restart(self):
        st = self.tick(100)
        self.assertEqual(self.start_count(), 1, "not running: started")
        self.assertEqual(self.starts.read_text().strip(), "--instance usb1")
        self.assertTrue(st["_pid_bt_usb1"])
        self.tick(105)
        self.assertEqual(self.start_count(), 1, "running: left alone")
        self.kill_instance()
        st = self.tick(110)
        self.assertEqual(self.start_count(), 1, "it exited: not again before the backoff")
        self.assertEqual(st["_delay_bt_usb1"], "115")
        self.assertEqual(st["_backoff_bt_usb1"], "10", "the backoff doubles")
        self.assertIn("BTstack (usb1) exited, retry in 5s", self.log.read_text())
        self.tick(114)
        self.assertEqual(self.start_count(), 1)
        self.tick(115)
        self.assertEqual(self.start_count(), 2, "started again after the backoff")
        self.tick(200)  # a minute and more of running
        self.kill_instance()
        st = self.tick(201)
        self.assertEqual(st["_delay_bt_usb1"], "206", "after a minute of running the backoff is 5 s again")

    def test_adapter_missing_backoff_grows(self):
        self.mode.write_text("exit")  # the instance exits at once (code 3: adapter not plugged in)
        now = 100
        delays = []
        for _ in range(12):
            st = self.tick(now)
            if st["_delay_bt_usb1"] != "0":
                delays.append(int(st["_delay_bt_usb1"]) - now)
                now = int(st["_delay_bt_usb1"])
            else:
                now += 1
        self.assertEqual(delays[:5], [5, 10, 20, 40, 80], delays)
        self.assertTrue(all(d <= 80 for d in delays), delays)

    def test_default_alive_by_pid_file(self):
        proc = subprocess.Popen([str(self.real), "30"])
        try:
            (self.root / "tmp" / "hub_btstack.pid").write_text(f"{proc.pid}\n")
            base = f'_bt_named="usb1"\n' + functions(self.root)
            r = subprocess.run(["sh", "-c", base + "bt_default_alive"], timeout=10)
            self.assertEqual(r.returncode, 0, "the default's pid file names a hub_btstack: running")
            (self.root / "tmp" / "hub_btstack.pid").write_text("999999\n")
            r = subprocess.run(["sh", "-c", base + "bt_default_alive"], timeout=10)
            self.assertNotEqual(r.returncode, 0, "a stale pid: not running")
        finally:
            proc.kill()
            proc.wait()


class UartHci(unittest.TestCase):
    """bt_uart_hci: the hciN of the Hub's own radio, the one on the UART"""

    def run_in(self, links: dict[str, str] | None) -> str:
        """links None: no /sys/class/bluetooth at all"""
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            cls = root / "sys" / "class" / "bluetooth"
            (root / "sys" / "class").mkdir(parents=True)
            if links is not None:
                cls.mkdir()
            for hci, dev in (links or {}).items():
                (cls / hci).mkdir()
                if dev:
                    target = root / dev.lstrip("/")
                    target.mkdir(parents=True)
                    os.symlink(target, cls / hci / "device")
            text = INIT.read_text()
            start = text.index("    bt_uart_hci() {")
            body = text[start:text.index("\n    }\n", start) + len("\n    }\n")]
            body = re.sub(r"(?<![\w./$-])/sys/", f"{root}/sys/", body)
            return subprocess.run(["sh", "-c", "_bt_named=usb1\n" + body + "bt_uart_hci\n"], capture_output=True, text=True,
                                  check=True, timeout=10).stdout.strip()

    def test_usb_first(self):
        """A dongle at boot is hci0, the CSR chip on the UART hci1: hci1"""
        self.assertEqual(self.run_in({
            "hci0": "/sys/devices/platform/ahb/1b000000.usb/ci_hdrc.0/usb1/1-1/1-1:1.0",
            "hci1": "/sys/devices/platform/ahb/ahb:apb/18020000.serial/18020000.serial:0/tty/ttyATH0"}), "hci1")

    def test_uart_not_attached(self):
        """Only the dongle: the radio is not attached, hci0 is not taken for it"""
        self.assertEqual(self.run_in({"hci0": "/sys/devices/platform/ahb/1b000000.usb/usb1/1-1/1-1:1.0"}), "hci99")

    def test_none_yet(self):
        """The class folder without any hciN (hciattach not done): not attached, not hci0"""
        self.assertEqual(self.run_in({}), "hci99")

    def test_nothing_says(self):
        """No device links (no class folder, or a test's): hci0, as before"""
        self.assertEqual(self.run_in({"hci0": ""}), "hci0")
        self.assertEqual(self.run_in(None), "hci0")


# hciconfig of BlueZ 5.55 reads the id with atoi(name + 3): a name without a number is hci0
HCICONFIG = """#!/bin/sh
n=$(echo "${1#hci}" | sed 's/^\\([0-9]*\\).*/\\1/')
echo "$*" >> "@ROOT@/hciconfig_calls"
[ -e "@ROOT@/sys/class/bluetooth/hci${n:-0}" ] || exit 1
echo UP
"""
# hciattach: the radio on the UART becomes the next hciN
HCIATTACH = """#!/bin/sh
echo attach >> "@ROOT@/attached"
mkdir -p "@ROOT@/sys/devices/serial0" "@ROOT@/sys/class/bluetooth/hci1"
ln -sfn "@ROOT@/sys/devices/serial0" "@ROOT@/sys/class/bluetooth/hci1/device"
"""
# killall of this sandbox's hub_btstack; one named in @ROOT@/deaf takes only -9
KILLALL = """#!/bin/sh
sig=TERM; [ "$1" = -9 ] && { sig=KILL; shift; }
[ "$1" = hub_btstack ] || exit 0
found=1
for f in "@ROOT@"/tmp/hub_btstack*.pid; do
  p=$(cat "$f" 2>/dev/null); [ -n "$p" ] && kill -0 "$p" 2>/dev/null || continue
  found=0
  [ $sig = TERM ] && [ "$(cat "@ROOT@/deaf" 2>/dev/null)" = "$f" ] && continue
  kill -9 "$p"
done
exit $found
"""
PIDOF = """#!/bin/sh
[ "$1" = hciattach ] && { [ -e "@ROOT@/sys/class/bluetooth/hci1" ]; exit $?; }
[ "$1" = hub_btstack ] || exit 1
for f in "@ROOT@"/tmp/hub_btstack*.pid; do
  p=$(cat "$f" 2>/dev/null); [ -n "$p" ] && kill -0 "$p" 2>/dev/null && { echo "$p"; exit 0; }
done
exit 1
"""
BTSTACK = """#!/bin/sh
if [ "$1" = --list-instances ]; then
  [ -e "@ROOT@/list_fails" ] && exit 1
  cat "@ROOT@/ids"; exit 0
fi
echo "${2:-default}" >> "@ROOT@/starts"
[ -n "$2" ] && [ -e "@ROOT@/no_dongle" ] && { echo "adapter not found"; exit 3; }
echo $$ > "@ROOT@/tmp/hub_btstack${2:+-$2}.pid"
exec "@ROOT@/hub_btstack_real" 60
"""


class Section(unittest.TestCase):
    """Section 6.3 of init.sh as a whole, in simulated time: a pass every 5 s"""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        r = self.root = pathlib.Path(self.tmp.name)
        for d in ("tmp", "proc", "bin", "data/harmony/bin", "data/harmony/config", "sys/class/bluetooth"):
            (r / d).mkdir(parents=True)
        shutil.copy(shutil.which("sleep"), r / "hub_btstack_real")
        self.program(r / "data/harmony/bin/hub_btstack", BTSTACK)
        for name, text in (("hciconfig", HCICONFIG), ("hciattach", HCIATTACH), ("killall", KILLALL), ("pidof", PIDOF),
                           ("bccmd", "#!/bin/sh\nexit 0\n"), ("sleep", "#!/bin/sh\nexit 0\n")):
            self.program(r / "bin" / name, text)
        (r / "tmp/pskeys.psr").write_text("x")
        (r / "proc/mtd").write_text("")

    def program(self, path: pathlib.Path, text: str):
        path.write_text(text.replace("@ROOT@", str(self.root)))
        path.chmod(0o755)

    def tearDown(self):
        for p in self.root.glob("tmp/*.pid"):
            try:
                os.kill(int(p.read_text().strip()), 9)
            except (ValueError, ProcessLookupError):
                pass
        self.tmp.cleanup()

    def adapters(self, *ids: str):
        (self.root / "data/harmony/config/bt_adapters.json").write_text(json.dumps({"adapters": [{"id": i} for i in ids]}))
        (self.root / "ids").write_text("".join(f"{i}\n" for i in ids))

    def radio(self):
        subprocess.run([str(self.root / "bin/hciattach")], check=True)
        (self.root / "attached").unlink()

    def dongle(self):
        (self.root / "sys/devices/usb1").mkdir(parents=True)
        (self.root / "sys/class/bluetooth/hci0").mkdir()
        (self.root / "sys/class/bluetooth/hci0/device").symlink_to(self.root / "sys/devices/usb1")

    def run_steps(self, script: str):
        """script: shell, with "pass <uptime>" for a pass of the supervisor"""
        r = self.root
        text = (f'LOG="{r}/log"; _pid_btstack=""; _started_btstack=0; _delay_btstack=0; _backoff_btstack=5; _lock_wait=0\n'
                f'pass() {{\n_now=$1; echo "$1.00 1.00" > "{r}/proc/uptime"\n{section(r)}\n/bin/sleep 0.15\n}}\n'
                f'cd "{r}"\n{script}\n')
        res = subprocess.run(["sh", "-c", text], capture_output=True, text=True, timeout=50,
                             env=dict(os.environ, PATH=f"{r}/bin:{os.environ['PATH']}"))
        self.assertEqual(res.returncode, 0, res.stderr)
        return res.stdout.split()

    def starts(self) -> list[str]:
        f = self.root / "starts"
        return f.read_text().split() if f.exists() else []

    def test_one_adapter(self):
        self.radio()
        (self.root / "sys/class/bluetooth/hci1").rename(self.root / "sys/class/bluetooth/hci0")
        self.run_steps("pass 100; pass 105")
        self.assertEqual(self.starts(), ["default"])

    def test_dongle_first_radio_not_attached(self):
        """The dongle is hci0: it is never taken for the radio, which is attached again"""
        self.adapters("default", "usb1")
        self.dongle()
        self.run_steps("pass 20; pass 25; pass 30")
        self.assertEqual(self.starts(), ["usb1"], "at boot the default waits for its radio")
        self.assertNotIn("BTstack exited", (self.root / "log").read_text())
        self.run_steps("pass 100; pass 105")
        self.assertTrue((self.root / "attached").exists(), "hciattach was not run")
        self.assertEqual(self.starts().count("default"), 1)
        self.assertNotIn("hci0 up", (self.root / "hciconfig_calls").read_text())

    def test_reattach_leaves_the_other_instance(self):
        """hciattach and the default gone: only the default is started again"""
        self.adapters("default", "usb1")
        self.dongle()
        self.radio()
        out = self.run_steps("pass 100; cat tmp/hub_btstack-usb1.pid; kill -9 $(cat tmp/hub_btstack.pid); /bin/sleep 0.1\n"
                             "rm -rf sys/class/bluetooth/hci1; pass 105; pass 110; pass 115; cat tmp/hub_btstack-usb1.pid")
        self.assertEqual(out[0], out[1])
        self.assertTrue((self.root / "attached").exists())
        self.assertEqual(sorted(self.starts()), ["default", "default", "usb1"])

    def test_file_changed_restarts_all(self):
        self.adapters("default", "usb1")
        self.dongle()
        self.radio()
        self.run_steps("pass 100; pass 105; pass 110")
        self.assertEqual(sorted(self.starts()), ["default", "usb1"], "one start each, and the file is read once")
        self.adapters("default", "usb1", "usb2")
        # a new shell: init.sh started again adopts what runs, then the file changes
        self.run_steps("pass 200; echo '{}' > data/harmony/config/bt_adapters.json; pass 205; pass 210; pass 215")
        self.assertEqual(self.starts().count("default"), 2)
        self.assertEqual(self.starts().count("usb1"), 2)
        self.assertEqual(self.starts().count("usb2"), 2)

    def test_deaf_instance_does_not_stay(self):
        """Back to one adapter while usb1 ignores SIGTERM"""
        self.adapters("default", "usb1")
        self.dongle()
        self.radio()
        (self.root / "deaf").write_text(f"{self.root}/tmp/hub_btstack-usb1.pid")
        out = self.run_steps("pass 100; u=$(cat tmp/hub_btstack-usb1.pid); rm data/harmony/config/bt_adapters.json\n"
                             "pass 105; pass 110; pass 115; kill -0 $u 2>/dev/null && echo STILL; true")
        self.assertEqual(out, [])
        self.assertEqual(self.starts().count("default"), 2)
        self.assertEqual(self.starts().count("usb1"), 1)

    def test_list_that_fails_is_asked_again(self):
        self.adapters("default", "usb1")
        self.dongle()
        self.radio()
        self.run_steps("touch list_fails; pass 100; pass 105; rm list_fails; pass 110")
        self.assertIn("usb1", self.starts())

    def test_unplugged_dongle_logged_once(self):
        self.adapters("default", "usb1")
        self.radio()
        (self.root / "no_dongle").touch()
        n = "; ".join(f"pass {t}" for t in range(100, 260, 5))
        self.run_steps(f"{n}; rm no_dongle; pass 400; pass 405; kill -9 $(cat tmp/hub_btstack-usb1.pid); /bin/sleep 0.1; pass 410")
        self.assertGreaterEqual(self.starts().count("usb1"), 5)
        log = (self.root / "log").read_text()
        self.assertEqual(log.count("not plugged in"), 1, log)
        self.assertEqual(log.count("adapter not found"), 1, log)
        self.assertEqual(log.count("BTstack (usb1) exited"), 1, "a crash later is logged: " + log)

    def test_bluetooth_off_and_on(self):
        self.adapters("default", "usb1")
        self.dongle()
        self.radio()
        self.run_steps("pass 100; pass 105; touch data/harmony/bt_disabled.conf; pass 110; pass 115\n"
                       "rm data/harmony/bt_disabled.conf; pass 120")
        self.assertEqual(sorted(self.starts()), ["default", "default", "usb1", "usb1"], "both at once when it is on again")


if __name__ == "__main__":
    unittest.main()
