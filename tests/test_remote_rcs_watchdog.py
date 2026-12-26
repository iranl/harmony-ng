"""build/kernel6_remote/rcS: when it starts no remote_ui (the only feeder of the hardware watchdog),
BusyBox watchdog must feed /dev/watchdog, or the remote restarts about a minute after each boot."""
import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest

RCS = pathlib.Path(__file__).resolve().parent.parent / "build" / "kernel6_remote" / "rcS"
POWERSOURCE = "/sys/bus/i2c/devices/1-0048/tps6507x-juniper/powersource"


@unittest.skipUnless(shutil.which("sh"), "needs sh")
class UiStartAndWatchdog(unittest.TestCase):
    def run_tail(self, flags=(), init_sh=True, powersource=True, late=False):
        """The UI part of rcS (from the ui= line to the end), with /mnt/data, /data and the
        powersource file in a temporary folder and stand-ins for watchdog and init.sh. Returns
        what ran: "watchdog <args>" and/or "init.sh start". late: the powersource file comes
        with the first sleep (the PMIC cell probes after modprobe); sleep returns at once."""
        text = RCS.read_text(encoding="utf-8").replace("\r\n", "\n")
        tail = text[text.index("\nui=0\n") + 1:]
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            log = t / "ran"
            (t / "data" / "kernel6").mkdir(parents=True)
            (t / "bin").mkdir()
            for f in flags:
                (t / "data" / "kernel6" / f).touch()
            ps = t / "powersource"
            if powersource:
                ps.write_text("usb\n")
            init = t / "init.sh"
            if init_sh:
                init.write_text(f'#!/bin/sh\necho "init.sh $*" >> "{log.as_posix()}"\n', newline="\n")
                init.chmod(0o755)
            wd = t / "bin" / "watchdog"
            wd.write_text(f'#!/bin/sh\necho "watchdog $*" >> "{log.as_posix()}"\n', newline="\n")
            wd.chmod(0o755)
            sl = t / "bin" / "sleep"
            sl.write_text("#!/bin/sh\n" + (f'echo usb > "{ps.as_posix()}"\n' if late else "") + "exit 0\n",
                          newline="\n")
            sl.chmod(0o755)
            tail = (tail.replace("$D/", f"{t.as_posix()}/data/")
                    .replace(POWERSOURCE, ps.as_posix())
                    .replace("/data/init.sh", init.as_posix()))
            script = t / "tail.sh"
            script.write_text('up() { :; }\nlogo_at=\n' + tail + "\nwait\n", newline="\n")
            env = dict(os.environ, PATH=f"{(t / 'bin').as_posix()}{os.pathsep}{os.environ['PATH']}")
            subprocess.run(["sh", script.as_posix()], check=True, env=env, timeout=30)
            return log.read_text().split("\n")[:-1] if log.exists() else []

    def test_ui_started_no_feeder(self):
        self.assertEqual(self.run_tail(), ["init.sh start"])

    def test_upgrade_pending_feeds(self):
        self.assertEqual(self.run_tail(flags=("ui-upgrade-pending",)), ["watchdog -T 60 -t 5 /dev/watchdog"])

    def test_no_ui_feeds(self):
        self.assertEqual(self.run_tail(flags=("no-ui",)), ["watchdog -T 60 -t 5 /dev/watchdog"])

    def test_no_init_sh_feeds(self):
        self.assertEqual(self.run_tail(init_sh=False), ["watchdog -T 60 -t 5 /dev/watchdog"])

    def test_powersource_coming_late_starts_the_ui(self):
        self.assertEqual(self.run_tail(powersource=False, late=True), ["init.sh start"])

    def test_powersource_missing_feeds(self):
        self.assertEqual(self.run_tail(powersource=False), ["watchdog -T 60 -t 5 /dev/watchdog"])


if __name__ == "__main__":
    unittest.main()
