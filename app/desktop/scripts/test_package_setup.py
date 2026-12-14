"""Run directly with Python. No downloads or real devices."""
import hashlib
import io
from pathlib import Path
import tempfile
import unittest
import unittest.mock
from unittest.mock import patch
import zipfile

import build_remote_helper
import package_setup as setup
import sign_windows_test as local


class PackagingTests(unittest.TestCase):
    def test_windows_helper_identifies_setup_version(self):
        text = build_remote_helper.windows_version("1.23.4-beta.1+local")
        self.assertIn("filevers=(1, 23, 4, 0), prodvers=(1, 23, 4, 0)", text)
        for name, value in (("ProductName", "Harmony-NG"), ("ProductVersion", "1.23.4.0"),
                            ("FileVersion", "1.23.4.0"), ("OriginalFilename", "hng-remote.exe")):
            self.assertIn(f"StringStruct('{name}', '{value}')", text)
        for invalid in ("1.2", "1.2.65536", "1.2.x", "1.2.3.4"):
            with self.assertRaises(ValueError):
                build_remote_helper.windows_version(invalid)

    def test_digest_checked_before_extracting(self):
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                setup.unpack_hub(b"tampered", Path(tmp))
            self.assertEqual(list(Path(tmp).iterdir()), [])

    def test_reject_unsafe_or_unexpected_entries(self):
        for path in ("../escape", "tools/../../escape", "backups/private", "app/mcp", "C:/other"):
            with self.subTest(path=path), tempfile.TemporaryDirectory() as tmp:
                data = io.BytesIO()
                with zipfile.ZipFile(data, "w") as z:
                    z.writestr(path, b"test")
                digest = hashlib.sha256(data.getvalue()).hexdigest()
                with patch.object(setup, "HUB_SHA", digest), self.assertRaisesRegex(ValueError, "entry"):
                    setup.unpack_hub(data.getvalue(), Path(tmp) / "Hub files")

    def test_windows_build_only_copies_setup(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp) / "stage"
            folder.mkdir()
            for name in ("harmony-ng-setup.exe", "pair-example.txt", "atv_creds.txt", "hng-mcp.exe"):
                (Path(tmp) / name).write_bytes(b"test")
            with patch.object(setup, "RELEASE", Path(tmp)):
                setup.copy_app(folder, False)
            self.assertEqual(list(folder.iterdir()), [folder / setup.WIN_EXE])

    def test_mac_copy_app_includes_embedded_profile_only_when_present(self):
        with tempfile.TemporaryDirectory() as tmp:
            release = Path(tmp) / "release"
            app = release / (setup.APP + ".app")
            (app / "Contents/MacOS").mkdir(parents=True)
            (app / "Contents/Resources").mkdir(parents=True)
            (app / "Contents/_CodeSignature").mkdir(parents=True)
            (app / "Contents/MacOS/harmony-ng-setup").write_bytes(b"bin")
            (app / "Contents/Resources/AppIcon.icns").write_bytes(b"icns")
            (app / "Contents/_CodeSignature/CodeResources").write_bytes(b"sig")
            (app / "Contents/Info.plist").write_bytes(
                setup.plistlib.dumps({"CFBundleShortVersionString": setup.VERSION})
            )
            dest1 = Path(tmp) / "out1"
            dest1.mkdir()
            with patch.object(setup, "RELEASE", release):
                setup.copy_app(dest1, True)
            self.assertFalse((dest1 / setup.APP / "Contents/embedded.provisionprofile").exists())
            (app / "Contents/embedded.provisionprofile").write_bytes(b"profile")
            dest2 = Path(tmp) / "out2"
            dest2.mkdir()
            with patch.object(setup, "RELEASE", release):
                setup.copy_app(dest2, True)
            self.assertTrue((dest2 / (setup.APP + ".app/Contents/embedded.provisionprofile")).is_file())


class WindowsTestSigningTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name) / "bundle"
        self.root.mkdir()
        helper = self.root.parent / local.HELPER
        helper.write_bytes(b"reviewed")
        self.signer = local.TestSigner("signtool", "a" * 40, helper, local.digest(helper))

    def test_wrong_input_stops_before_signing(self):
        self.signer.source.write_bytes(b"different")
        with patch.object(local.subprocess, "run") as run, self.assertRaisesRegex(ValueError, "Wrong helper"):
            self.signer.build(self.root)
        run.assert_not_called()

    def test_sign_then_pin_and_detect_replacement(self):
        commands = []

        def run(args, **kwargs):
            if args[0] == "signtool":
                path = args[-1]
                commands.append(path.name)
                path.write_bytes(path.read_bytes() + b" signed")
            else:
                commands.append("cargo")
                env = kwargs["env"]
                self.assertEqual(env["HNG_EXISTING_REMOTES_ONLY"], "1")
                self.assertEqual(args[args.index("--features") + 1], "upgrade-only")
                self.assertEqual(env["HNG_REMOTE_SHA256"], hashlib.sha256(b"reviewed signed").hexdigest())
                release = Path(env["CARGO_TARGET_DIR"]) / "release"
                release.mkdir(parents=True)
                (release / "harmony-ng-setup.exe").write_bytes(b"app")

        with patch.object(local, "check_certificate") as cert, patch.object(local.subprocess, "run", run):
            self.signer.build(self.root)
            self.assertEqual(commands, [local.HELPER, "cargo", setup.WIN_EXE.name])
            self.signer.verify_bundle(self.root)
            self.assertEqual(cert.call_count, 2)
            for name in (local.HELPER, setup.WIN_EXE):
                path = self.root / name
                original = path.read_bytes()
                path.write_bytes(b"other")
                with self.assertRaisesRegex(ValueError, "changed"):
                    self.signer.verify_bundle(self.root)
                path.write_bytes(original)

    def test_signed_package_is_checked_as_upgrade_only_and_labelled(self):
        signer = unittest.mock.Mock()
        signer.build.side_effect = lambda root: (root / setup.WIN_EXE).write_bytes(b"app")
        seen = {}

        def smoke(archive, work, name, mac, signing, upgrade_only, owner_setup):
            seen.update(name=name, signing=signing, upgrade_only=upgrade_only, owner=owner_setup,
                        guide=(work / name / "Start Here.txt").read_text("utf8"))

        with tempfile.TemporaryDirectory() as tmp, \
                patch.object(setup.platform, "system", return_value="Windows"), \
                patch.object(setup.platform, "machine", return_value="AMD64"), \
                patch.object(setup, "unpack_hub", lambda data, folder: folder.mkdir(parents=True)), \
                patch.object(setup, "smoke_test", smoke), patch("builtins.print"):
            setup.package(Path(tmp), b"hub", signing=signer)
            self.assertTrue(any(p.name.endswith("-local-test.zip") for p in Path(tmp).iterdir()))
        self.assertIs(seen["signing"], signer)
        self.assertTrue(seen["upgrade_only"])
        self.assertFalse(seen["owner"])
        self.assertTrue(seen["guide"].startswith("LOCAL TEST ONLY."))
        self.assertIn("| Local test build", seen["guide"])
        self.assertIn("Only for existing Harmony-NG devices", seen["guide"])
        self.assertNotIn("Unsigned preview", seen["guide"])


if __name__ == "__main__":
    unittest.main()
