#!/usr/bin/env python3
"""Tests for build/kernel6_remote/usb_gadget.sh (dual RNDIS + CDC ECM configfs setup)."""

from __future__ import annotations

import os
import pathlib
import re
import stat
import subprocess
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_ROOT / "build" / "kernel6_remote" / "usb_gadget.sh"


class FakeRemote:
    """The script in a fake root: configfs, /proc and the programs it runs are stand-ins.

    udhcpd starts a fake process: a /proc/<pid> entry with comm, status and cmdline. A shell
    function replaces the kill builtin, so no real process gets a signal: it logs the call and
    ends the fake process, except that one with an "ignore_term" file stays on SIGTERM and one
    with an "ignore_kill" file stays on SIGKILL too. A shell function replaces sleep as well
    (an ash builtin on the remote's BusyBox, so a stub on PATH would not be used there)."""

    def __init__(self, root: pathlib.Path):
        self.root = root
        for p in ("sys/kernel/config/usb_gadget", "sys/class/udc", "proc/sys/net/ipv4/conf/all",
                  "proc/sys/net/ipv4/conf/usb0", "proc/sys/net/ipv4/conf/usb1", "tmp", "var/run", "bin"):
            (root / p).mkdir(parents=True, exist_ok=True)
        (root / "proc/mounts").write_text(f"none {root}/sys/kernel/config configfs rw 0 0\n")
        (root / "sys/class/udc/musb-hdrc.0").mkdir()
        self.log = root / "calls.log"
        self.log.write_text("")
        self.g = root / "sys/kernel/config/usb_gadget/remote"
        g_dir, udc_dir, proc, log = self.g, root / "sys/class/udc", root / "proc", self.log

        kill_shim = (
            "kill() {\n"
            f'    echo "kill $*" >> "{log}"\n'
            '    sig=TERM; [ "$1" = -9 ] && { sig=KILL; shift; }\n'
            f'    [ -d "{proc}/$1" ] || return 1\n'
            f'    [ $sig = TERM ] && [ -e "{proc}/$1/ignore_term" ] && return 0\n'
            f'    [ -e "{proc}/$1/ignore_kill" ] && return 0\n'
            f'    /bin/rm -rf "{proc}/$1"\n'
            "}\n"
            "sleep() {\n"
            f'    echo "sleep $*" >> "{log}"\n'
            "}\n"
        )
        # Rewrite absolute system paths in a copy so we execute the real shell logic safely
        text = re.sub(r"(?<![\w/.])(/sys/|/proc/|/tmp/|/var/)", rf"{root}\1", SCRIPT.read_text())
        shebang, rest = text.split("\n", 1)
        self.script = root / "usb_gadget.sh"
        self.script.write_text(f"{shebang}\n{kill_shim}{rest}")

        self.stub("ifconfig", f'echo "ifconfig $*" >> "{log}"')
        self.stub(
            "udhcpd",
            f'echo "udhcpd $*" >> "{log}"\n'
            f'n=$(cat "{root}/next_pid" 2>/dev/null || echo 1000); echo $((n + 1)) > "{root}/next_pid"\n'
            f'/bin/mkdir -p "{proc}/$n"; echo udhcpd > "{proc}/$n/comm"\n'
            f'printf "Name:\\tudhcpd\\nState:\\tS (sleeping)\\n" > "{proc}/$n/status"\n'
            f'printf "udhcpd\\000%s\\000" "$1" > "{proc}/$n/cmdline"\n'
            f'pidfile=$(awk \'/^pidfile /{{print $2}}\' "$1")\n'
            f'echo $n > "$pidfile"',
        )
        # Pre-seed kernel-created configfs subdirs when mkdir creates $G or rndis.usb0,
        # and remove them when rmdir removes rndis.usb0 or $G (matching kernel configfs).
        self.stub(
            "mkdir",
            f'/bin/mkdir "$@" || exit $?\n'
            f'[ -d "{g_dir}" ] && /bin/mkdir -p "{g_dir}/os_desc"\n'
            f'[ -d "{g_dir}/functions/rndis.usb0" ] && /bin/mkdir -p "{g_dir}/functions/rndis.usb0/os_desc/interface.rndis"\n'
            f'true',
        )
        self.stub(
            "rmdir",
            f'for d in "$@"; do\n'
            f'  case "$d" in\n'
            f'    */strings/0x409) /bin/rm -rf "$d"/* ;;\n'
            f'    */functions/rndis.usb0|*/functions/ecm.usb0) /bin/rm -rf "$d/os_desc" "$d/ifname" "$d/dev_addr" "$d/host_addr" ;;\n'
            f'    */configs/c.1|*/configs/c.2) /bin/rm -rf "$d/strings" "$d/MaxPower" ;;\n'
            f'    */usb_gadget/remote) /bin/rm -rf "$d/os_desc" "$d/configs" "$d/functions" "$d/strings" "$d/idVendor" "$d/idProduct" "$d/bcdUSB" "$d/bDeviceClass" "$d/UDC" ;;\n'
            f'  esac\n'
            f'  /bin/rmdir "$d" || exit $?\n'
            f'done',
        )
        # Simulate kernel creating ifname files when UDC is bound
        self.stub(
            "ls",
            f'if [ "$1" = "{udc_dir}" ]; then\n'
            f'  echo usb0 > "{g_dir}/functions/rndis.usb0/ifname"\n'
            f'  echo usb1 > "{g_dir}/functions/ecm.usb0/ifname"\n'
            f'  echo musb-hdrc.0\n'
            f'else\n'
            f'  /bin/ls "$@"\n'
            f'fi',
        )
        self.env = {**os.environ, "PATH": f"{root / 'bin'}:{os.environ['PATH']}"}

    def stub(self, name: str, body: str) -> None:
        p = self.root / "bin" / name
        p.write_text(f"#!/bin/sh\n{body}\n")
        p.chmod(p.stat().st_mode | stat.S_IXUSR)

    def run(self, action: str, case: unittest.TestCase) -> list[str]:
        """Runs start or stop; returns the calls it made"""
        self.log.write_text("")
        res = subprocess.run(["sh", str(self.script), action], env=self.env, capture_output=True, text=True)
        case.assertEqual(res.returncode, 0, res.stderr)
        return self.log.read_text().splitlines()

    def pid(self, iface: str) -> str:
        return (self.root / f"var/run/udhcpd.{iface}.pid").read_text().strip()

    def conf(self, iface: str) -> str:
        return f"{self.root}/tmp/udhcpd.{iface}.conf"

    def process(self, pid: str, comm: str = "udhcpd", state: str = "S (sleeping)", cmdline: str = "") -> None:
        d = self.root / "proc" / pid
        d.mkdir(parents=True, exist_ok=True)
        (d / "comm").write_text(comm + "\n")
        (d / "status").write_text(f"Name:\t{comm}\nState:\t{state}\n")
        (d / "cmdline").write_bytes(cmdline.replace(" ", "\0").encode() + b"\0")


class TestRemoteUsbGadgetSh(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.r = FakeRemote(pathlib.Path(tmp.name))

    def kills(self, calls: list[str]) -> list[str]:
        return [c for c in calls if c.startswith("kill")]

    def test_posix_shell_syntax(self):
        res = subprocess.run(["sh", "-n", str(SCRIPT)], capture_output=True, text=True)
        self.assertEqual(res.returncode, 0, res.stderr)

    def test_start_and_stop_creates_dual_configs_and_tears_down_cleanly(self):
        r = self.r
        calls = r.run("start", self)
        g = r.g
        self.assertTrue((g / "configs/c.1/rndis.usb0").is_symlink())
        self.assertTrue((g / "configs/c.2/ecm.usb0").is_symlink())
        self.assertTrue((g / "os_desc/c.1").is_symlink())
        self.assertEqual((g / "configs/c.2/strings/0x409/configuration").read_text().strip(), "CDC Ethernet (ECM)")
        self.assertEqual((g / "functions/rndis.usb0/dev_addr").read_text().strip(), "02:4c:6f:67:69:01")
        self.assertEqual((g / "functions/rndis.usb0/host_addr").read_text().strip(), "02:4c:6f:67:69:02")
        self.assertEqual((g / "functions/ecm.usb0/dev_addr").read_text().strip(), "02:4c:6f:67:69:03")
        self.assertEqual((g / "functions/ecm.usb0/host_addr").read_text().strip(), "02:4c:6f:67:69:04")
        for scope in ("all", "usb0", "usb1"):
            self.assertEqual((r.root / f"proc/sys/net/ipv4/conf/{scope}/ignore_routes_with_linkdown").read_text().strip(), "1")
        self.assertIn("ifconfig usb0 192.168.2.1 netmask 255.255.255.0 up", calls)
        self.assertIn("ifconfig usb1 192.168.2.1 netmask 255.255.255.0 up", calls)
        self.assertIn(f"udhcpd {r.conf('usb0')}", calls)
        self.assertIn(f"udhcpd {r.conf('usb1')}", calls)
        self.assertIn("interface usb0", (r.root / "tmp/udhcpd.usb0.conf").read_text())
        self.assertIn("interface usb1", (r.root / "tmp/udhcpd.usb1.conf").read_text())

        r.run("stop", self)
        self.assertFalse(g.exists(), "stop should remove the configfs gadget directory")

    def test_start_while_bound_keeps_a_running_udhcpd(self):
        r = self.r
        r.run("start", self)
        pids = r.pid("usb0"), r.pid("usb1")
        calls = r.run("start", self)
        self.assertFalse([c for c in calls if c.startswith(("udhcpd", "kill"))], calls)
        self.assertEqual((r.pid("usb0"), r.pid("usb1")), pids)

    def test_start_while_bound_replaces_a_zombie_or_another_interfaces_udhcpd(self):
        r = self.r
        r.run("start", self)
        usb0 = r.pid("usb0")
        # usb0's udhcpd is a zombie, and usb1's pid file names it: both get a new one, and the
        # zombie gets no signal
        r.process(usb0, state="Z (zombie)", cmdline=f"udhcpd {r.conf('usb0')}")
        (r.root / "var/run/udhcpd.usb1.pid").write_text(usb0 + "\n")
        calls = r.run("start", self)
        self.assertIn(f"udhcpd {r.conf('usb0')}", calls)
        self.assertIn(f"udhcpd {r.conf('usb1')}", calls)
        self.assertEqual(self.kills(calls), [])

    def test_start_while_bound_leaves_a_program_that_took_the_pid(self):
        r = self.r
        r.run("start", self)
        r.process("77", comm="sh", cmdline="sh")
        (r.root / "var/run/udhcpd.usb0.pid").write_text("77\n")
        calls = r.run("start", self)
        self.assertIn(f"udhcpd {r.conf('usb0')}", calls)
        self.assertNotIn(f"udhcpd {r.conf('usb1')}", calls)
        self.assertEqual(self.kills(calls), [])
        self.assertTrue((r.root / "proc/77").is_dir())

    def test_start_while_bound_gives_an_interface_its_own_udhcpd(self):
        r = self.r
        r.run("start", self)
        usb0 = r.pid("usb0")
        # usb1's pid file names usb0's running udhcpd (a stale file, its pid taken again)
        (r.root / "var/run/udhcpd.usb1.pid").write_text(usb0 + "\n")
        calls = r.run("start", self)
        self.assertEqual([c for c in calls if c.startswith("udhcpd")], [f"udhcpd {r.conf('usb1')}"])
        self.assertEqual(self.kills(calls), [])
        self.assertTrue((r.root / "proc" / usb0).is_dir())

    def test_a_program_naming_the_config_is_no_udhcpd(self):
        r = self.r
        r.run("start", self)
        r.process("78", comm="cat", cmdline=f"cat {r.conf('usb0')}")
        (r.root / "var/run/udhcpd.usb0.pid").write_text("78\n")
        calls = r.run("start", self)
        self.assertIn(f"udhcpd {r.conf('usb0')}", calls)
        self.assertEqual(self.kills(calls), [])

    def test_cable_plugged_again_brings_back_both_dhcp_servers(self):
        r = self.r
        r.run("start", self)
        r.run("stop", self)
        calls = r.run("start", self)
        self.assertIn(f"udhcpd {r.conf('usb0')}", calls)
        self.assertIn(f"udhcpd {r.conf('usb1')}", calls)

    def test_new_interfaces_stop_the_old_udhcpd_before_the_new_one_starts(self):
        r = self.r
        r.run("start", self)
        r.run("stop", self)
        # a udhcpd still running from before the stop (its SIGTERM not handled yet)
        r.process("500", cmdline=f"udhcpd {r.conf('usb0')}")
        (r.root / "var/run/udhcpd.usb0.pid").write_text("500\n")
        calls = r.run("start", self)
        self.assertEqual(self.kills(calls), ["kill 500"])
        self.assertLess(calls.index("kill 500"), calls.index(f"udhcpd {r.conf('usb0')}"))
        self.assertFalse((r.root / "proc/500").exists())
        self.assertNotIn("sleep 0.2", calls)

    def test_an_old_udhcpd_that_ignores_sigterm_gets_sigkill(self):
        r = self.r
        r.run("start", self)
        r.run("stop", self)
        r.process("500", cmdline=f"udhcpd {r.conf('usb0')}")
        (r.root / "proc/500/ignore_term").touch()
        (r.root / "var/run/udhcpd.usb0.pid").write_text("500\n")
        calls = r.run("start", self)
        self.assertEqual(self.kills(calls), ["kill 500", "kill -9 500"])
        self.assertLess(calls.index("kill -9 500"), calls.index(f"udhcpd {r.conf('usb0')}"))
        self.assertEqual(calls.count("sleep 0.2"), 6)

    def test_start_goes_on_when_an_old_udhcpd_survives_sigkill(self):
        r = self.r
        r.run("start", self)
        r.run("stop", self)
        # stuck in the kernel: neither signal ends it; start must not wait for it forever
        r.process("500", cmdline=f"udhcpd {r.conf('usb0')}")
        (r.root / "proc/500/ignore_term").touch()
        (r.root / "proc/500/ignore_kill").touch()
        (r.root / "var/run/udhcpd.usb0.pid").write_text("500\n")
        calls = r.run("start", self)
        self.assertEqual(self.kills(calls), ["kill 500", "kill -9 500"])
        self.assertEqual(calls.count("sleep 0.2"), 10)
        self.assertLess(calls.index("sleep 0.2"), calls.index(f"udhcpd {r.conf('usb0')}"))
        self.assertIn(f"udhcpd {r.conf('usb1')}", calls)

    def test_stop_signals_only_live_udhcpd_of_the_interface(self):
        r = self.r
        r.run("start", self)
        usb0 = r.pid("usb0")
        # usb1's pid file names a zombie, a third one another program
        r.process("600", state="Z (zombie)", cmdline=f"udhcpd {r.conf('usb1')}")
        (r.root / "var/run/udhcpd.usb1.pid").write_text("600\n")
        r.process("77", comm="sh", cmdline="sh")
        (r.root / "var/run/udhcpd.usb9.pid").write_text("77\n")
        calls = r.run("stop", self)
        self.assertEqual(self.kills(calls), [f"kill {usb0}"])
        self.assertTrue((r.root / "proc/77").is_dir())


if __name__ == "__main__":
    unittest.main()
