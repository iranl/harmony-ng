"""build/deploy_hub.py: the stock-kernel refusal, and the comparison of the Hub's kernel and root
file system partitions with the local images (read from the flash every run)."""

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
        self.hub_marked = False
        self.rom_platform = ""
        self.rom_ssh_fails = False

        def fake_ssh(cmd: str) -> subprocess.CompletedProcess[str]:
            self.ssh_cmds.append(cmd)
            if cmd == "uname -m":
                return subprocess.CompletedProcess(cmd, 0, "mips\n", "")
            if cmd == "uname -r":
                return subprocess.CompletedProcess(cmd, 0, self.remote_release + "\n", "")
            if "sha256sum" in cmd:
                out = ("mark\n" if self.hub_marked else "") + f"{self.hub_k_sha}  -\n{self.hub_r_sha}  -\n"
                return subprocess.CompletedProcess(cmd, 0, out, "")
            if cmd.startswith("cat /rom/etc/harmony/platform"):
                if self.rom_ssh_fails:
                    return subprocess.CompletedProcess(cmd, 255, "", "ssh: connect to host hub.invalid: timed out")
                # as the Hub's shell answers: a root without the mark fails the cat (status 1),
                # and only "|| echo v4" turns that into v4 with status 0
                if self.rom_platform:
                    return subprocess.CompletedProcess(cmd, 0, self.rom_platform + "\n", "")
                if "|| echo v4" in cmd:
                    return subprocess.CompletedProcess(cmd, 0, "v4\n", "")
                return subprocess.CompletedProcess(cmd, 1, "", "")
            if cmd.startswith("pidof"):
                return subprocess.CompletedProcess(cmd, 0, "101 102\n", "")
            return subprocess.CompletedProcess(cmd, 0, "", "")

        d.run_ssh = fake_ssh
        # the binaries' platform (bin/platform): v4, as the Hub's missing /rom/etc/harmony/platform
        d.local_platform = lambda: "v4"
        d.finish_services = lambda: True
        d.deploy_file_if_changed = lambda *a, **k: True
        d.install_programs = lambda files: True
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

    def test_stock_kernel_refused_also_with_skip_check(self):
        # the binaries cannot start on 2.6.31: --skip-kernel-check only skips the comparison
        d = self.make_deployer(release="2.6.31-g89d565c", skip_kernel_check=True)
        ok, out = self.run_deploy(d)
        self.assertFalse(ok)
        self.assertIn("runs the stock kernel", out)
        self.assertNotIn("--skip-kernel-check", out)
        self.assertFalse(any(c.startswith("pidof") or "init.sh" in c for c in self.ssh_cmds), self.ssh_cmds)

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
        self.assertEqual(install_called[0][-2:], ["--key", "/nonexistent"])

    def test_stock_kernel_switch_refusals(self):
        """A failed install_kernel6.py, or a Hub still on the stock kernel after it: the deploy
        stops before the services"""
        for case, status, after in (("tool failed", 1, "6.18.65-harmony"),
                                    ("still stock", 0, "2.6.31-g89d565c")):
            with self.subTest(case=case):
                d = self.make_deployer(release="2.6.31-g89d565c")

                def fake_call(cmd: list[str]) -> int:
                    self.remote_release = after
                    return status

                with mock.patch.object(deploy_hub.subprocess, "call", side_effect=fake_call) as call:
                    ok, out = self.run_deploy(d, user_input="y")
                self.assertFalse(ok)
                call.assert_called_once()
                self.assertIn("install_kernel6.py failed" if status else "still runs stock kernel", out)
                self.assertFalse(any(c.startswith("pidof") or "init.sh" in c for c in self.ssh_cmds), self.ssh_cmds)

    def test_stock_kernel_switch_not_offered_with_web_ui_only(self):
        """--webui-only uploads only the web UI: after a switch the Hub would run 6.18 without
        Harmony-NG's programs"""
        d = self.make_deployer(release="2.6.31-g89d565c", webui_only=True)
        with mock.patch.object(deploy_hub.subprocess, "call", return_value=0) as call:
            ok, out = self.run_deploy(d, user_input="y")
        self.assertFalse(ok)
        call.assert_not_called()
        self.assertIn("runs the stock kernel", out)

    def test_stock_kernel_switch_waits_for_the_local_checks_and_the_build(self):
        """The switch to 6.18 takes minutes and changes the Hub: a missing binary, binaries that name
        no platform or a failed web UI build found after it would leave a Hub on 6.18 without
        Harmony-NG's programs"""
        for case in ("missing binary", "no platform", "failed build"):
            with self.subTest(case=case):
                d = self.make_deployer(release="2.6.31-g89d565c")
                if case == "missing binary":
                    d.bin_dir = self.tmp_path / "no-binaries"
                elif case == "no platform":
                    d.local_platform = lambda: ""
                else:
                    d.build_web = lambda: False
                with mock.patch.object(deploy_hub.subprocess, "call", return_value=0) as call:
                    ok, _ = self.run_deploy(d, user_input="y")
                self.assertFalse(ok)
                call.assert_not_called()

    def test_kernel6_matching_sha_proceeds_silently(self):
        d = self.make_deployer(release="6.18.65-harmony")
        ok, out = self.run_deploy(d)
        self.assertTrue(ok)
        self.assertNotIn("differs", out)
        self.assertEqual(sum("sha256sum" in c for c in self.ssh_cmds), 1, "one SSH call reads both partitions")

    def test_binaries_of_another_platform_refused(self):
        # time64 binaries on a Hub whose root file system is v4 (no /rom/etc/harmony/platform),
        # with the kernel check skipped: still refused, nothing deployed
        d = self.make_deployer(release="6.18.65-harmony", skip_kernel_check=True)
        d.local_platform = lambda: "v4-time64"
        ok, out = self.run_deploy(d)
        self.assertFalse(ok)
        self.assertIn("root file system is for platform v4, these programs are for v4-time64", out)

    def test_dry_run_reports_the_platform_refusal(self):
        # a dry run only reads: it reports what the real run would refuse, and goes on
        d = self.make_deployer(release="6.18.65-harmony", skip_kernel_check=True, dry_run=True)
        d.local_platform = lambda: "v4-time64"
        ok, out = self.run_deploy(d)
        self.assertTrue(ok, out)
        self.assertIn("[dry-run] The Hub's root file system is for platform v4, these programs are for v4-time64", out)

    def test_unreadable_hub_platform_refused(self):
        # an SSH failure is not taken as v4: the message says what happened
        d = self.make_deployer(release="6.18.65-harmony", skip_kernel_check=True)
        ssh = d.run_ssh
        d.run_ssh = lambda cmd: (subprocess.CompletedProcess(cmd, 255, "", "timeout") if "harmony/platform" in cmd
                                 else ssh(cmd))
        ok, out = self.run_deploy(d)
        self.assertFalse(ok)
        self.assertIn("platform could not be read", out)

    def test_binaries_without_a_platform_refused(self):
        d = self.make_deployer(release="6.18.65-harmony")
        d.local_platform = lambda: ""
        ok, out = self.run_deploy(d)
        self.assertFalse(ok)
        self.assertIn("name no platform", out)

    def test_kernel6_mismatched_kernel_sha_aborts_on_no(self):
        d = self.make_deployer(release="6.18.65-harmony")
        self.hub_k_sha = "0000000000000000000000000000000000000000000000000000000000000000"
        ok, out = self.run_deploy(d, user_input="n")
        self.assertFalse(ok)
        self.assertIn("The Hub's 6.18 system differs", out)
        self.assertIn(f"kernel: local {self.k_sha[:12]}, Hub 000000000000", out)
        self.assertNotIn("out of date", out)
        self.assertIn("Deployment cancelled", out)

    def test_kernel6_mismatched_rootfs_sha_aborts_on_no(self):
        d = self.make_deployer(release="6.18.65-harmony")
        self.hub_r_sha = "1111111111111111111111111111111111111111111111111111111111111111"
        ok, out = self.run_deploy(d, user_input="n")
        self.assertFalse(ok)
        self.assertIn("root file system: local", out)
        self.assertIn("Deployment cancelled", out)

    def test_kernel6_marked_kernel_write_differs(self):
        # a failed kernel write (update.sh, install_kernel6.py) left its mark: not the same system
        d = self.make_deployer(release="6.18.65-harmony")
        self.hub_marked = True
        ok, out = self.run_deploy(d, user_input="n")
        self.assertFalse(ok)
        self.assertIn("a kernel write mark is set", out)

    def test_kernel6_unreadable_partitions_deploy_with_a_note(self):
        d = self.make_deployer(release="6.18.65-harmony")
        empty = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"   # nothing read
        self.hub_k_sha = empty
        ok, out = self.run_deploy(d)
        self.assertTrue(ok)
        self.assertIn("could not be checked", out)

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
        # the images compared are the ones written
        self.assertEqual(install_called[0][install_called[0].index("--files") + 1], str(self.kernel_dir))

    def test_kernel6_mismatched_sha_skip_check_proceeds(self):
        d = self.make_deployer(release="6.18.65-harmony", skip_kernel_check=True)
        self.hub_k_sha = "0000000000000000000000000000000000000000000000000000000000000000"
        ok, out = self.run_deploy(d)
        self.assertTrue(ok)
        self.assertNotIn("differs", out)
        self.assertFalse(any("sha256sum" in c for c in self.ssh_cmds))

    def test_kernel6_dry_run_reports_mismatch_without_prompt(self):
        d = self.make_deployer(release="6.18.65-harmony", dry_run=True)
        self.hub_k_sha = "0000000000000000000000000000000000000000000000000000000000000000"
        ok, out = self.run_deploy(d)
        self.assertTrue(ok)
        self.assertIn("[dry-run] The Hub's 6.18 system differs", out)


    def test_root_of_another_platform_refused(self):
        """A Hub that crossed to v4-time64: v4 programs would make init.sh start nothing"""
        d = self.make_deployer(release="6.18.65-harmony", skip_kernel_check=True)
        self.rom_platform = "v4-time64"
        ok, out = self.run_deploy(d)
        self.assertFalse(ok)
        self.assertIn(f"root file system is for platform v4-time64, these programs are for v4", out)
        self.assertIn("Nothing was changed", out)
        writes = [c for c in self.ssh_cmds if not c.startswith("cat /rom/etc/harmony/platform")]
        self.assertFalse(any("init.sh" in c or "harmony/platform" in c and "echo" in c for c in writes), self.ssh_cmds)

    def test_root_platform_unreadable_refused(self):
        """A failed SSH call is no answer: it is not read as v4 (which would let v4 programs onto
        a Hub that crossed)"""
        d = self.make_deployer(release="6.18.65-harmony", skip_kernel_check=True)
        self.rom_ssh_fails = True
        ok, out = self.run_deploy(d)
        self.assertFalse(ok)
        self.assertIn("platform could not be read", out)
        self.assertFalse(any("init.sh" in c for c in self.ssh_cmds), self.ssh_cmds)

    def test_root_without_a_mark_is_v4(self):
        """Every v4 Hub: no /rom mark (cat fails), so the read must fall back to v4 in the shell"""
        d = self.make_deployer(release="6.18.65-harmony")
        ok, out = self.run_deploy(d)
        self.assertTrue(ok, out)  # the fixture's binaries are v4 (local_platform)
        self.assertNotIn("could not be read", out)

    def test_root_platform_unreadable_dry_run_reports(self):
        d = self.make_deployer(release="6.18.65-harmony", dry_run=True)
        self.rom_ssh_fails = True
        ok, out = self.run_deploy(d)
        self.assertTrue(ok, out)
        self.assertIn("[dry-run] The Hub's root file system platform could not be read", out)

    def test_refusal_without_images_names_the_layouts_folder(self):
        for bundle in (True, False):
            with self.subTest(bundle=bundle):
                d = self.make_deployer(release="6.18.65-harmony")
                d.find_kernel_images = lambda: (None, None)
                d.bundle_layout = bundle
                d.script_dir = self.tmp_path / "bundle"
                d.repo_root = self.tmp_path / "checkout"
                self.rom_platform = "v4-time64"
                ok, out = self.run_deploy(d)
                self.assertFalse(ok)
                want = (self.tmp_path / "bundle" / "kernel6") if bundle else (self.tmp_path / "checkout" / "build" / "output" / "kernel6")
                self.assertIn(f"--files {want})", out)

    def test_refusal_names_the_images_found(self):
        d = self.make_deployer(release="6.18.65-harmony")
        self.rom_platform = "v4-time64"
        ok, out = self.run_deploy(d)
        self.assertFalse(ok)
        self.assertIn(f"install_kernel6.py hub.invalid --files {self.kernel_dir}", out)

    def test_other_platform_root_is_first_offered_the_images(self):
        """The platform check comes after the system image step: a Hub that crossed is offered
        this tree's images (the way out the refusal names); once written, /rom is this platform"""
        d = self.make_deployer(release="6.18.65-harmony")
        self.rom_platform = "v4-time64"
        self.hub_k_sha = "0" * 64
        install_called = []

        def fake_call(cmd: list[str]) -> int:
            install_called.append(cmd)
            self.rom_platform = d.local_platform()   # the tree's root file system now
            return 0

        with mock.patch.object(deploy_hub.subprocess, "call", side_effect=fake_call):
            ok, out = self.run_deploy(d, user_input="y")
        self.assertEqual(len(install_called), 1, out)
        self.assertTrue(ok, out)
        self.assertNotIn("for platform", out)

    def test_root_of_the_same_platform_deploys(self):
        d = self.make_deployer(release="6.18.65-harmony")
        self.rom_platform = d.local_platform()
        ok, out = self.run_deploy(d)
        self.assertTrue(ok, out)
        self.assertNotIn("for platform", out)

    def test_root_of_another_platform_dry_run_reports(self):
        d = self.make_deployer(release="6.18.65-harmony", dry_run=True)
        self.rom_platform = "v4-time64"
        ok, out = self.run_deploy(d)
        self.assertTrue(ok)
        self.assertIn("[dry-run] The Hub's root file system is for platform v4-time64", out)

    def test_web_ui_only_deploys_on_any_platform(self):
        d = self.make_deployer(release="6.18.65-harmony", webui_only=True)
        self.rom_platform = "v4-time64"
        ok, out = self.run_deploy(d)
        self.assertNotIn("for platform", out)


class DeployHubImageFolders(unittest.TestCase):
    """Both images and the install tool come from one place: the bundle, or the checkout"""

    def layout(self, root: pathlib.Path, bundle: bool) -> deploy_hub.HubDeployer:
        d = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent")
        d.script_dir = root / ("bundle" if bundle else "repo/build")
        d.repo_root = d.script_dir.parent
        d.bundle_layout = bundle
        return d

    @staticmethod
    def images(folder: pathlib.Path, rootfs: bool = True) -> None:
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "harmony-hub-flash.uImage").write_bytes(b"K")
        if rootfs:
            (folder / "harmony-hub-rootfs.sqfs").write_bytes(b"R")

    def test_bundle_never_takes_the_folder_around_it(self):
        with tempfile.TemporaryDirectory() as t:
            root = pathlib.Path(t)
            d = self.layout(root, bundle=True)
            # the folder the bundle was unpacked in has a checkout's images and tools
            self.images(root / "build" / "output" / "kernel6")
            (root / "tools").mkdir()
            (root / "tools" / "install_kernel6.py").write_text("")
            self.assertEqual(d.find_kernel_images(), (None, None))
            self.assertIsNone(d.find_install_kernel_tool())
            self.images(d.script_dir / "kernel6")
            (d.script_dir / "tools").mkdir(parents=True)
            (d.script_dir / "tools" / "install_kernel6.py").write_text("")
            flash, rootfs = d.find_kernel_images()
            self.assertEqual(flash.parent, d.script_dir / "kernel6")
            self.assertEqual(rootfs.parent, d.script_dir / "kernel6")
            self.assertEqual(d.find_install_kernel_tool(), d.script_dir / "tools" / "install_kernel6.py")

    def test_checkout_takes_build_output_only_and_both_images(self):
        with tempfile.TemporaryDirectory() as t:
            root = pathlib.Path(t)
            d = self.layout(root, bundle=False)
            self.images(d.script_dir / "kernel6")
            self.images(d.repo_root / "build" / "output" / "kernel6", rootfs=False)
            self.assertEqual(d.find_kernel_images(), (None, None), "one image alone is not compared")
            self.images(d.repo_root / "build" / "output" / "kernel6")
            flash, rootfs = d.find_kernel_images()
            self.assertEqual(flash.parent, d.repo_root / "build" / "output" / "kernel6")
            self.assertEqual(rootfs.parent, flash.parent)


if __name__ == "__main__":
    unittest.main()
