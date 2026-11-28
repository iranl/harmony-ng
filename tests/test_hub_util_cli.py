#!/usr/bin/env python3
"""hub_util mknod and eth_fix report what they did (hub_util built for the host).

- mknod with a type other than c or b is refused; it used to create a regular file where the
  device node should be;
- eth_fix on an interface that does not exist exits 1 and does not print the success line; it
  printed "All ... offloads disabled successfully" whatever the ioctl calls returned;
- flash-image exits 3 when it stops before anything is erased or written (update.sh then keeps
  the old kernel and the Hub may restart), also while hub_rf runs, 2 on a usage error;
- the recovery access point helpers are gone: "portal" and "dhcpd" are unknown commands (usage,
  exit 1, nothing listens) and the usage text does not list them.
"""

from __future__ import annotations

import pathlib
import subprocess
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SRC = REPO_DIR / "payload" / "source"


def hub_util_sources() -> list[str]:
    """hub_util's sources as build/compile_all.sh lists them (the list may grow)"""
    for line in (REPO_DIR / "build" / "compile_all.sh").read_text().splitlines():
        if '-o "$BIN/hub_util"' in line:
            return [str(REPO_DIR / t) for t in line.split() if t.startswith("payload/source/") and t.endswith(".c")]
    raise RuntimeError("hub_util build line not found in build/compile_all.sh")


class HubUtilCli(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = pathlib.Path(cls.tmp.name) / "hub_util"
        srcs = hub_util_sources()
        subprocess.run(["gcc", "-Wall", "-O2", "-DTEST_HARNESS", f"-I{SRC}", "-o", str(cls.bin), *srcs, "-lm"], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_mknod_bad_type_refused(self):
        node = pathlib.Path(self.tmp.name) / "node"
        res = subprocess.run([str(self.bin), "mknod", str(node), "x", "1", "2"], capture_output=True, text=True)
        self.assertNotEqual(res.returncode, 0)
        self.assertFalse(node.exists(), "a regular file was created in place of a device node")

    def test_eth_fix_reports_failure(self):
        res = subprocess.run([str(self.bin), "eth_fix", "nosuchif0"], capture_output=True, text=True)
        self.assertNotEqual(res.returncode, 0)
        self.assertNotIn("successfully", res.stdout)


    def test_flash_image_nothing_written_is_exit_3(self):
        d = pathlib.Path(self.tmp.name)
        res = subprocess.run([str(self.bin), "flash-image", str(d / "missing.uImage"), "/dev/mtd1"],
                             capture_output=True, text=True, timeout=10)
        self.assertEqual(res.returncode, 3, res.stderr)
        bad = d / "bad.uImage"
        bad.write_bytes(b"not a uImage" * 100)
        res = subprocess.run([str(self.bin), "flash-image", str(bad), "/dev/mtd1"], capture_output=True, text=True, timeout=10)
        self.assertEqual(res.returncode, 3, res.stderr)
        res = subprocess.run([str(self.bin), "flash-image"], capture_output=True, text=True, timeout=10)
        self.assertEqual(res.returncode, 2, res.stderr)

    def test_flash_image_with_hub_rf_running_is_exit_3(self):
        """Refused while hub_rf runs (it shares the SPI bus): nothing written, exit 3. A process
        named hub_rf (a copy of sleep) in a PID namespace of its own (hub_util looks at pids under
        32768, as on the Hub)."""
        import shutil
        if not shutil.which("unshare"):
            self.skipTest("unshare not available")
        d = pathlib.Path(self.tmp.name)
        fake = d / "hub_rf"
        shutil.copy("/bin/sleep", fake)
        script = (f"'{fake}' 5 & sleep 0.3; '{self.bin}' flash-image '{d / 'missing.uImage'}' /dev/mtd1; "
                  "echo rc=$?; kill %1")
        res = subprocess.run(["unshare", "--user", "--map-root-user", "--pid", "--fork", "--mount-proc",
                              "sh", "-c", script], capture_output=True, text=True, timeout=20)
        if res.returncode != 0 and "rc=" not in res.stdout:
            self.skipTest(f"no PID namespace here: {res.stderr.strip()[:80]}")
        self.assertIn("rc=3", res.stdout, res.stderr)
        self.assertIn("stop hub_rf", res.stderr)

    def test_no_portal_or_dhcpd_command(self):
        for cmd in (["portal", "9141"], ["dhcpd", "lo", "127.0.0.1", "127.0.0.2", "127.0.0.3"]):
            res = subprocess.run([str(self.bin), *cmd], capture_output=True, text=True, timeout=10)
            self.assertEqual(res.returncode, 1, cmd)
            self.assertIn("Usage:", res.stderr)
        self.assertNotIn("portal", res.stderr)
        self.assertNotIn("dhcpd", res.stderr)

if __name__ == "__main__":
    unittest.main()
