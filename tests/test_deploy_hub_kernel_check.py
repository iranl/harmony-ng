"""Unit tests for kernel and rootfs freshness check in build/deploy_hub.py."""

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
sys.path.insert(0, str(REPO_DIR / "tools"))

import deploy_hub  # noqa: E402


def elf_header(machine: int = 8) -> bytes:
    return b"\x7fELF\x01\x02\x01" + bytes(11) + machine.to_bytes(2, "big") + bytes(32)


class FakeClock:
    def __init__(self):
        self.now = 1000.0

    def monotonic(self) -> float:
        return self.now

    def sleep(self, s: float) -> None:
        self.now += s


class DeployHubKernelFreshnessCheck(unittest.TestCase):
    def setUp(self):
        self.clock = FakeClock()
        self.tmp = tempfile.TemporaryDirectory()
        self.tmp_path = pathlib.Path(self.tmp.name)
        # Create minimal required binaries so deploy check passes binary check
        self.bin_dir = self.tmp_path / "bin"
        self.bin_dir.mkdir(parents=True)
        for b in deploy_hub.REQUIRED_HUB_BINARIES:
            (self.bin_dir / b).write_bytes(elf_header(8))

        # Create dummy kernel output dir
        self.kernel_dir = self.tmp_path / "kernel6"
        self.kernel_dir.mkdir(parents=True)
        self.flash_file = self.kernel_dir / "harmony-hub-flash.uImage"
        self.flash_file.write_bytes(b"KERNEL-IMAGE-DATA-12345")
        self.rootfs_file = self.kernel_dir / "harmony-hub-rootfs.sqfs"
        self.rootfs_file.write_bytes(b"ROOTFS-IMAGE-DATA-67890")

        self.k_sha = deploy_hub.get_file_sha256(self.flash_file)
        self.r_sha = deploy_hub.get_file_sha256(self.rootfs_file)

    def tearDown(self):
        self.tmp.cleanup()

    def make_deployer(
        self,
        release: str = "6.18.65-harmony",
        skip_kernel_check: bool = False,
        dry_run: bool = False,
        webui_only: bool = False,
    ) -> deploy_hub.HubDeployer:
        d = deploy_hub.HubDeployer(
            hub_host="hub.invalid",
            ssh_key="/nonexistent",
            no_backup=True,
            skip_kernel_check=skip_kernel_check,
            dry_run=dry_run,
            webui_only=webui_only,
        )
        d.bin_dir = self.bin_dir
        d.www_dir = self.tmp_path / "www"
        d.www_dir.mkdir(parents=True, exist_ok=True)
        d.find_kernel_images = lambda: (self.flash_file, self.rootfs_file)
        d.find_install_kernel_tool = lambda: self.tmp_path / "install_kernel6.py"
        d.ed25519_login_problem = lambda: None
        d.ensure_ed25519_host_key = lambda: None

        # Mock SSH commands
        self.ssh_cmds: list[str] = []
        self.remote_release = release
        self.hub_k_sha = self.k_sha
        self.hub_r_sha = self.r_sha

        def fake_ssh(cmd: str) -> subprocess.CompletedProcess[str]:
            self.ssh_cmds.append(cmd)
            if cmd == "uname -m":
                return subprocess.CompletedProcess(cmd, 0, "mips\n", "")
            if cmd == "uname -r":
                return subprocess.CompletedProcess(cmd, 0, self.remote_release + "\n", "")
            if "kernel.sha256" in cmd:
                return subprocess.CompletedProcess(cmd, 0, self.hub_k_sha + "\n", "")
            if "rootfs.sha256" in cmd:
                return subprocess.CompletedProcess(cmd, 0, self.hub_r_sha + "\n", "")
            if cmd.startswith("pidof"):
                return subprocess.CompletedProcess(cmd, 0, "101 102\n", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.run_ssh = fake_ssh
        d.finish_services = lambda: True
        d.deploy_file_if_changed = lambda *a, **k: True
        return d

    def run_deploy(self, d: deploy_hub.HubDeployer, user_input: str = "n") -> tuple[bool, str]:
        def fake_run(cmd, *args, **kwargs):
            if cmd and cmd[0] in ("scp", "ssh"):
                return subprocess.CompletedProcess(cmd, 0, "", "")
            return subprocess.CompletedProcess(cmd, 1, "", "")

        out = io.StringIO()
        with mock.patch.object(deploy_hub.subprocess, "run", side_effect=fake_run), \
             mock.patch.object(deploy_hub.shutil, "which", return_value=None), \
             mock.patch.object(deploy_hub.time, "sleep", self.clock.sleep), \
             mock.patch.object(deploy_hub.time, "monotonic", self.clock.monotonic), \
             mock.patch("builtins.input", return_value=user_input), \
             contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            res = d.deploy()
        return res, out.getvalue()

    def test_stock_kernel_prompt_no_aborts(self):
        d = self.make_deployer(release="2.6.31-g89d565c")
        ok, out = self.run_deploy(d, user_input="n")
        self.assertFalse(ok)
        self.assertIn("runs the stock kernel", out)

    def test_stock_kernel_skip_check_proceeds(self):
        d = self.make_deployer(release="2.6.31-g89d565c", skip_kernel_check=True)
        ok, out = self.run_deploy(d)
        self.assertTrue(ok)
        self.assertIn("--skip-kernel-check is set", out)

    def test_stock_kernel_prompt_yes_runs_install(self):
        d = self.make_deployer(release="2.6.31-g89d565c")
        install_called = []

        def fake_call(cmd: list[str]) -> int:
            install_called.append(cmd)
            self.remote_release = "6.18.65-harmony"
            return 0

        with mock.patch.object(deploy_hub.subprocess, "call", side_effect=fake_call):
            ok, out = self.run_deploy(d, user_input="y")
        self.assertTrue(ok)
        self.assertEqual(len(install_called), 1)
        self.assertIn("--no-deploy", install_called[0])

    def test_kernel6_matching_sha_proceeds_silently(self):
        d = self.make_deployer(release="6.18.65-harmony")
        ok, out = self.run_deploy(d)
        self.assertTrue(ok)
        self.assertNotIn("out of date", out)
        self.assertNotIn("Kernel differs", out)

    def test_kernel6_mismatched_kernel_sha_aborts_on_no(self):
        d = self.make_deployer(release="6.18.65-harmony")
        self.hub_k_sha = "0000000000000000000000000000000000000000000000000000000000000000"
        ok, out = self.run_deploy(d, user_input="n")
        self.assertFalse(ok)
        self.assertIn("Hub kernel/rootfs is out of date", out)
        self.assertIn("Kernel differs", out)
        self.assertIn("Deployment cancelled", out)

    def test_kernel6_mismatched_rootfs_sha_aborts_on_no(self):
        d = self.make_deployer(release="6.18.65-harmony")
        self.hub_r_sha = "1111111111111111111111111111111111111111111111111111111111111111"
        ok, out = self.run_deploy(d, user_input="n")
        self.assertFalse(ok)
        self.assertIn("Hub kernel/rootfs is out of date", out)
        self.assertIn("Rootfs differs", out)
        self.assertIn("Deployment cancelled", out)

    def test_kernel6_mismatched_sha_updates_on_yes(self):
        d = self.make_deployer(release="6.18.65-harmony")
        self.hub_k_sha = "0000000000000000000000000000000000000000000000000000000000000000"
        install_called = []

        def fake_call(cmd: list[str]) -> int:
            install_called.append(cmd)
            return 0

        with mock.patch.object(deploy_hub.subprocess, "call", side_effect=fake_call):
            ok, out = self.run_deploy(d, user_input="y")
        self.assertTrue(ok)
        self.assertEqual(len(install_called), 1)
        self.assertIn("--no-deploy", install_called[0])

    def test_kernel6_mismatched_sha_skip_check_proceeds(self):
        d = self.make_deployer(release="6.18.65-harmony", skip_kernel_check=True)
        self.hub_k_sha = "0000000000000000000000000000000000000000000000000000000000000000"
        ok, out = self.run_deploy(d)
        self.assertTrue(ok)
        self.assertNotIn("out of date", out)

    def test_kernel6_dry_run_reports_mismatch_without_prompt(self):
        d = self.make_deployer(release="6.18.65-harmony", dry_run=True)
        self.hub_k_sha = "0000000000000000000000000000000000000000000000000000000000000000"
        ok, out = self.run_deploy(d)
        self.assertTrue(ok)
        self.assertIn("[dry-run] Hub kernel/rootfs out of date: Kernel differs", out)


class DeployHubKernelShaHelpers(unittest.TestCase):
    def test_hub_kernel_sha256_cached(self):
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent")
        sha = "a" * 64
        d.run_ssh = lambda cmd: subprocess.CompletedProcess(cmd, 0, f"{sha}\n", "")
        self.assertEqual(d.hub_kernel_sha256(100), sha)

    def test_hub_kernel_sha256_flash_fallback(self):
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent")
        sha = "b" * 64

        def fake_ssh(cmd: str) -> subprocess.CompletedProcess[str]:
            if "kernel.sha256" in cmd:
                return subprocess.CompletedProcess(cmd, 1, "", "")
            if "/proc/mtd" in cmd:
                return subprocess.CompletedProcess(cmd, 0, "mtd1\n", "")
            if "head -c" in cmd:
                return subprocess.CompletedProcess(cmd, 0, f"{sha}  -\n", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.run_ssh = fake_ssh
        self.assertEqual(d.hub_kernel_sha256(100), sha)

    def test_hub_rootfs_sha256_cached(self):
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent")
        sha = "c" * 64
        d.run_ssh = lambda cmd: subprocess.CompletedProcess(cmd, 0, f"{sha}\n", "")
        self.assertEqual(d.hub_rootfs_sha256(100), sha)

    def test_hub_rootfs_sha256_flash_fallback(self):
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent")
        sha = "d" * 64

        def fake_ssh(cmd: str) -> subprocess.CompletedProcess[str]:
            if "rootfs.sha256" in cmd:
                return subprocess.CompletedProcess(cmd, 1, "", "")
            if "/proc/mtd" in cmd:
                return subprocess.CompletedProcess(cmd, 0, "mtd3\n", "")
            if "head -c" in cmd:
                return subprocess.CompletedProcess(cmd, 0, f"{sha}  -\n", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.run_ssh = fake_ssh
        self.assertEqual(d.hub_rootfs_sha256(100), sha)


if __name__ == "__main__":
    unittest.main()
