"""Run offline. No tokens, publishing or hardware."""
from hashlib import sha256
import io
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import upgrade_runtime as runtime
import windows_release as release


class ReleaseTests(unittest.TestCase):
    def test_tag_must_match_app(self):
        ref = f"refs/tags/setup-v{release.setup.VERSION}-rc.1"
        self.assertIn("firmware", release.plan(ref))
        self.assertIn("firmware", release.plan("refs/heads/integration/fork-setup-v4"))
        for invalid in ("refs/tags/v4.0.2", "refs/tags/setup-v900.0.0-rc.1",
                        ref[:-1] + "0", ref + "/bad", ref + "\n", ref.split("-rc")[0]):
            with self.subTest(ref=invalid), self.assertRaises(ValueError):
                release.plan(invalid)

    def test_checked_runtime_is_exact_and_verified_before_writing(self):
        def remote_archive(ui=b"remote-ui"):
            buf = io.BytesIO()
            with zipfile.ZipFile(buf, "w") as z:
                z.writestr("bin/remote_ui", ui)
            return buf.getvalue()

        rem_bytes = remote_archive()

        def archive(hub=b"hub", remote=rem_bytes, extra=None):
            buf = io.BytesIO()
            with zipfile.ZipFile(buf, "w") as z:
                z.writestr("bin/hub_rf", hub)
                z.writestr("remote.zip", remote)
                if extra:
                    z.writestr(extra, b"bad")
            return buf.getvalue()

        with (tempfile.TemporaryDirectory() as tmp,
              patch.object(runtime, "pins", return_value={"bin/hub_rf": sha256(b"hub").hexdigest()}),
              patch.object(runtime, "remote_pins", return_value={"bin/remote_ui": sha256(b"remote-ui").hexdigest()}),
              patch.object(runtime, "REMOTE_SHA", sha256(rem_bytes).hexdigest())):
            folder = Path(tmp) / "hub"
            remote_folder = Path(tmp) / "remote"
            for bad in [archive(hub=b""), archive(remote=b"old"), archive(extra="../x"),
                        archive(extra="tools/host.py"), archive(extra="backups/private")]:
                with self.assertRaises(ValueError):
                    runtime.verify(bad, folder, remote_folder)
                self.assertFalse(folder.exists())
                self.assertFalse(remote_folder.exists())
            self.assertEqual(runtime.verify(archive(), folder, remote_folder), rem_bytes)
            self.assertEqual((folder / "bin/hub_rf").read_bytes(), b"hub")
            self.assertEqual((remote_folder / "bin/remote_ui").read_bytes(), b"remote-ui")
            self.assertFalse((folder / "remote.zip").exists())

    def test_inventory_keeps_deployed_binaries_no_python_tools(self):
        pins = runtime.pins()
        self.assertIn("bin/hub_rf", pins)
        self.assertIn("bin/hub_daemon", pins)
        self.assertIn("tools/bin/busybox", pins)
        self.assertFalse(any(key.endswith(".py") for key in pins))

    def test_photo_inputs_are_fixed_and_all_must_reach_the_executable(self):
        self.assertEqual(len(set(release.HANDSETS)), 8)
        with patch.object(release, "product_images", return_value={"a.png": b"aaa", "b.png": b"bbb"}):
            release.verify_photos(b"exe-aaabbb")
            with self.assertRaisesRegex(ValueError, "b.png"):
                release.verify_photos(b"exe-aaa")
        with patch.object(release.subprocess, "check_output", return_value=b"not png"):
            with self.assertRaisesRegex(ValueError, "Invalid product PNG"):
                release.product_images()

    def test_public_setup_rejects_development_features(self):
        for marker in (b"HNG_ROOT_CONFIRM", b"Convert and continue", b"Open the Hub for the install"):
            with self.assertRaisesRegex(ValueError, "developer features"):
                release.verify_public_setup(b"exe" + marker)

    def test_owner_requirements_are_at_the_top_and_require_filtered_runtime(self):
        intro = "\n".join(release.setup.owner_guide().splitlines()[:10])
        self.assertIn("owner key", intro)
        self.assertIn("untouched factory Hub cannot be converted", intro)
        self.assertIn("Unsigned preview", intro)
        with patch.object(release.setup.platform, "system", return_value="Windows"), \
                patch.object(release.setup.platform, "machine", return_value="AMD64"):
            with self.assertRaisesRegex(ValueError, "verified Windows runtime"):
                release.setup.package(None, b"", owner_setup=True)

    def test_owner_checkpoints_have_matching_actions_and_platform_guidance(self):
        for mac, show, absent in ((False, "Show in File Explorer", "Show in Finder"),
                                  (True, "Show in Finder", "Show in File Explorer")):
            guide = release.setup.owner_guide(mac=mac)
            self.assertIn(show, guide)
            self.assertNotIn(absent, guide)
            self.assertNotIn("Back up only", guide)
            self.assertNotIn("Start install", guide)
            for text in ("Back up settings", "owner key", "/cache", "/data", ".sha256", "Stop here",
                         "Continue installation", "never uploads", "trusted-hosts"):
                self.assertIn(text, guide)
            self.assertLess(guide.index("Stop here"), guide.index("Continue installation"))
        self.assertIn("Mac USB detection is unconfirmed", release.setup.owner_guide(mac=True))
        self.assertNotIn(".exe", release.setup.owner_guide(mac=True))
        intel_guide = release.setup.owner_guide(mac=True, target="macos-x86_64")
        self.assertIn("Intel Mac (x86_64)", intel_guide)
        self.assertIn("Show in Finder", intel_guide)
        self.assertNotIn(".exe", intel_guide)

    def test_shared_mac_owner_package_copies_only_filtered_input_and_remote_files(self):
        setup = release.setup
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            desktop = tree / "app/desktop"
            folder = tree / "out"
            (tree / "LICENSE").write_bytes(b"fixture")

            def copy_app(root, mac):
                self.assertTrue(mac)
                binary = root / setup.MAC_EXE
                binary.parent.mkdir(parents=True)
                binary.write_bytes(b"app fixture")

            def filtered(data, dest, remote_dest=None):
                self.assertEqual(data, b"checked input")
                dest.mkdir(parents=True)
                (dest / "VERSION").write_text("sample")
                if remote_dest is not None:
                    (remote_dest / "bin").mkdir(parents=True)
                    (remote_dest / "bin/remote_ui").write_bytes(b"arm-ui")

            with (patch.object(setup, "DESKTOP", desktop),
                  patch.object(setup.platform, "system", return_value="Darwin"),
                  patch.object(setup.platform, "machine", return_value="arm64"),
                  patch.object(setup, "copy_app", side_effect=copy_app),
                  patch.object(setup, "smoke_test") as smoke):
                with self.assertRaises(ValueError):
                    setup.package(folder, b"", upgrade_input=filtered)
                with self.assertRaises(ValueError):
                    setup.package(folder, b"", owner_setup=True)
                setup.package(folder, b"checked input", upgrade_input=filtered, owner_setup=True)
                smoke.assert_called_once()
                self.assertTrue(smoke.call_args.args[-1])
            name = f"Harmony-NG-Setup-{setup.VERSION}-macos-arm64"
            with zipfile.ZipFile(folder / (name + ".zip")) as archive:
                self.assertEqual(archive.read(f"{name}/Remote files/bin/remote_ui"), b"arm-ui")
                self.assertEqual(archive.read(f"{name}/Hub files/VERSION"), b"sample")
                self.assertIn(b"Show in Finder", archive.read(f"{name}/Start Here.txt"))
                self.assertFalse(any(n.endswith(".exe") for n in archive.namelist()))
            with (patch.object(setup, "DESKTOP", desktop),
                  patch.object(setup.platform, "system", return_value="Darwin"),
                  patch.object(setup.platform, "machine", return_value="arm64"),
                  patch.object(setup, "copy_app", side_effect=copy_app),
                  patch.object(setup, "smoke_test")):
                setup.package(folder, b"checked input", upgrade_input=filtered, owner_setup=True,
                              target_arch="x86_64")
            intel_name = f"Harmony-NG-Setup-{setup.VERSION}-macos-x86_64"
            with zipfile.ZipFile(folder / (intel_name + ".zip")) as archive:
                guide = archive.read(f"{intel_name}/Start Here.txt").decode("utf8")
                self.assertIn("Intel Mac (x86_64)", guide)

    def test_no_test_certificate_backup_or_wrong_checksum_can_ship(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            root = f"Harmony-NG-Setup-{release.setup.VERSION}-windows-x64"
            path = folder / (root + ".zip")
            checksum = folder / (path.name + ".sha256")

            def pack(extra=None, guide=None):
                with zipfile.ZipFile(path, "w") as z:
                    z.writestr(f"{root}/Start Here.txt", guide if guide is not None else release.setup.owner_guide())
                    z.writestr(f"{root}/LICENSE", (release.setup.DESKTOP.parents[1] / "LICENSE").read_bytes())
                    z.writestr(f"{root}/Harmony-NG Setup.exe", "Unsigned preview")
                    if extra:
                        z.writestr(root + "/" + extra, "private")
                checksum.write_bytes(f"{sha256(path.read_bytes()).hexdigest()}  {path.name}\n".encode())

            with (patch.object(runtime, "pins", return_value={}),
                  patch.object(runtime, "remote_pins", return_value={}),
                  patch.object(release, "verify_photos"),
                  patch.object(release, "verify_exes") as signatures):
                pack(guide="Unsigned preview")
                with self.assertRaisesRegex(ValueError, "owner key"):
                    release.check(folder)
                pack()
                self.assertEqual(release.check(folder)["archive"], path.name)
                signatures.assert_called_once()
                signatures.side_effect = ValueError("signed")
                with self.assertRaisesRegex(ValueError, "signed"):
                    release.check(folder)
                pack("Hub files/backups/stock")
                with self.assertRaisesRegex(ValueError, "ZIP"):
                    release.check(folder)
                checksum.write_bytes(b"invalid")
                with self.assertRaisesRegex(ValueError, "Checksum"):
                    release.check(folder)


if __name__ == "__main__":
    unittest.main()
