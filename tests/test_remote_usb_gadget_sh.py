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


class TestRemoteUsbGadgetSh(unittest.TestCase):
    def test_posix_shell_syntax(self):
        res = subprocess.run(["sh", "-n", str(SCRIPT)], capture_output=True, text=True)
        self.assertEqual(res.returncode, 0, res.stderr)

    def test_start_and_stop_creates_dual_configs_and_tears_down_cleanly(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            for p in (
                root / "sys/kernel/config/usb_gadget",
                root / "sys/class/udc",
                root / "proc/sys/net/ipv4/conf/all",
                root / "proc/sys/net/ipv4/conf/usb0",
                root / "proc/sys/net/ipv4/conf/usb1",
                root / "tmp",
                root / "var/run",
                root / "bin",
            ):
                p.mkdir(parents=True, exist_ok=True)

            (root / "proc/mounts").write_text(f"none {root}/sys/kernel/config configfs rw 0 0\n")
            (root / "sys/class/udc/musb-hdrc.0").mkdir()

            # Rewrite absolute system paths in a copy so we execute the real shell logic safely
            text = re.sub(r"(?<![\w/.])(/sys/|/proc/|/tmp/|/var/)", rf"{root}\1", SCRIPT.read_text())
            test_script = root / "usb_gadget.sh"
            test_script.write_text(text)

            log = root / "calls.log"
            bin_dir = root / "bin"

            def make_stub(name: str, body: str) -> None:
                p = bin_dir / name
                p.write_text(f"#!/bin/sh\n{body}\n")
                p.chmod(p.stat().st_mode | stat.S_IXUSR)

            # Simulate kernel creating ifname files when UDC is bound
            make_stub("ifconfig", f'echo "ifconfig $*" >> "{log}"')
            make_stub(
                "udhcpd",
                f'echo "udhcpd $*" >> "{log}"\n'
                f'pidfile=$(awk \'/^pidfile /{{print $2}}\' "$1")\n'
                f'echo 9999 > "$pidfile"',
            )

            # Pre-seed kernel-created configfs subdirs when mkdir creates $G or rndis.usb0,
            # and remove them when rmdir removes rndis.usb0 or $G (matching kernel configfs).
            udc_dir = f"{root}/sys/class/udc"
            g_dir = f"{root}/sys/kernel/config/usb_gadget/remote"
            make_stub(
                "mkdir",
                f'/bin/mkdir "$@" || exit $?\n'
                f'[ -d "{g_dir}" ] && /bin/mkdir -p "{g_dir}/os_desc"\n'
                f'[ -d "{g_dir}/functions/rndis.usb0" ] && /bin/mkdir -p "{g_dir}/functions/rndis.usb0/os_desc/interface.rndis"\n'
                f'true',
            )
            make_stub(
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
            make_stub(
                "ls",
                f'if [ "$1" = "{udc_dir}" ]; then\n'
                f'  echo usb0 > "{g_dir}/functions/rndis.usb0/ifname"\n'
                f'  echo usb1 > "{g_dir}/functions/ecm.usb0/ifname"\n'
                f'  echo musb-hdrc.0\n'
                f'else\n'
                f'  /bin/ls "$@"\n'
                f'fi',
            )

            env = {**os.environ, "PATH": f"{bin_dir}:{os.environ['PATH']}"}
            res = subprocess.run(["sh", str(test_script), "start"], env=env, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)

            g = pathlib.Path(g_dir)
            self.assertTrue((g / "configs/c.1/rndis.usb0").is_symlink())
            self.assertTrue((g / "configs/c.2/ecm.usb0").is_symlink())
            self.assertTrue((g / "os_desc/c.1").is_symlink())
            self.assertEqual((g / "configs/c.2/strings/0x409/configuration").read_text().strip(), "CDC Ethernet (ECM)")
            self.assertEqual((g / "functions/rndis.usb0/dev_addr").read_text().strip(), "02:4c:6f:67:69:01")
            self.assertEqual((g / "functions/rndis.usb0/host_addr").read_text().strip(), "02:4c:6f:67:69:02")
            self.assertEqual((g / "functions/ecm.usb0/dev_addr").read_text().strip(), "02:4c:6f:67:69:03")
            self.assertEqual((g / "functions/ecm.usb0/host_addr").read_text().strip(), "02:4c:6f:67:69:04")

            for scope in ("all", "usb0", "usb1"):
                self.assertEqual((root / f"proc/sys/net/ipv4/conf/{scope}/ignore_routes_with_linkdown").read_text().strip(), "1")

            calls = log.read_text()
            self.assertIn("ifconfig usb0 192.168.2.1 netmask 255.255.255.0 up", calls)
            self.assertIn("ifconfig usb1 192.168.2.1 netmask 255.255.255.0 up", calls)
            self.assertIn(f"udhcpd {root}/tmp/udhcpd.usb0.conf", calls)
            self.assertIn(f"udhcpd {root}/tmp/udhcpd.usb1.conf", calls)
            self.assertIn("interface usb0", (root / "tmp/udhcpd.usb0.conf").read_text())
            self.assertIn("interface usb1", (root / "tmp/udhcpd.usb1.conf").read_text())

            # Re-running start while UDC is already bound should succeed without rebinding
            res_restart = subprocess.run(["sh", str(test_script), "start"], env=env, capture_output=True, text=True)
            self.assertEqual(res_restart.returncode, 0, res_restart.stderr)

            res_stop = subprocess.run(["sh", str(test_script), "stop"], env=env, capture_output=True, text=True)
            self.assertEqual(res_stop.returncode, 0, res_stop.stderr)
            self.assertFalse(g.exists(), "stop should remove the configfs gadget directory")

            # Cable plugged again after an unplug (remote_ui runs start): the DHCP servers come back
            log.write_text("")
            res_replug = subprocess.run(["sh", str(test_script), "start"], env=env, capture_output=True, text=True)
            self.assertEqual(res_replug.returncode, 0, res_replug.stderr)
            calls = log.read_text()
            self.assertIn(f"udhcpd {root}/tmp/udhcpd.usb0.conf", calls)
            self.assertIn(f"udhcpd {root}/tmp/udhcpd.usb1.conf", calls)

            # start again while bound and a udhcpd still serves usb0: that one stays, usb1's
            # pid file names no udhcpd, so usb1 gets a new one
            (root / "proc/9999").mkdir()
            (root / "proc/9999/comm").write_text("udhcpd\n")
            (root / "var/run/udhcpd.usb1.pid").write_text("1\n")
            log.write_text("")
            res_again = subprocess.run(["sh", str(test_script), "start"], env=env, capture_output=True, text=True)
            self.assertEqual(res_again.returncode, 0, res_again.stderr)
            calls = log.read_text()
            self.assertNotIn("udhcpd.usb0.conf", calls)
            self.assertIn(f"udhcpd {root}/tmp/udhcpd.usb1.conf", calls)

            # usb0's udhcpd was killed and is an unreaped zombie: a new one starts
            (root / "proc/9999/status").write_text("Name:\tudhcpd\nState:\tZ (zombie)\n")
            log.write_text("")
            res_zombie = subprocess.run(["sh", str(test_script), "start"], env=env, capture_output=True, text=True)
            self.assertEqual(res_zombie.returncode, 0, res_zombie.stderr)
            self.assertIn(f"udhcpd {root}/tmp/udhcpd.usb0.conf", log.read_text())


if __name__ == "__main__":
    unittest.main()
