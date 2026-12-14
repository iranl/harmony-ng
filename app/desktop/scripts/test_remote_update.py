"""Simulated remote installation. No network, external processes or hardware."""
import hashlib
import io
import tarfile
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch, Mock

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / "remote"), str(ROOT / "tools"), str(ROOT)]
import remote_update as r


def factory(skin):
    def record(x):
        return len(x).to_bytes(4, "big") + x
    return bytes(0x9000) + b"harmony!" + b"".join(record(x) for x in (
        b"unitid", b"12345678901234-000000", b"skin", skin))


class Remote(unittest.TestCase):
    def test_models_and_malformed_records(self):
        for skin, name in [(b"0x64", "Ultimate"), (b"102", "Ultimate One"), (b"105", "Ultimate Home"),
                           (b"111", "Elite"), (b"112", "950"), (b"116", "Pro 2400"), (b"99", "Touch")]:
            self.assertEqual(r.identity(factory(skin))[0], name)
        for blob in (factory(b"106"), factory(b"115"), factory(b"100")[:-1], b"not a remote"):
            with self.assertRaises(r.Stop):
                r.identity(blob)

    def test_stock_driver_route_and_missing_owner(self):
        for state, code in [(r.UsbMode.USB_HID, "stock"), (r.UsbMode.DRIVER_ERROR, "driver"),
                            (r.UsbMode.DISCONNECTED, "usb"), (r.UsbMode.USB_ETHERNET, "route")]:
            fake = Mock(mode=state, adapter_name="USB", ip_valid=True, ip_address="192.168.2.2")
            with patch.object(r, "detect_remote_usb_state", return_value=fake), patch.object(r.socket, "socket") as sock:
                sock.return_value.__enter__.return_value.getsockname.return_value = ("127.0.0.1", 0)
                with self.assertRaisesRegex(r.Stop, code):
                    r.usb_link()

    def test_existing_remotes_only(self):
        with (patch.object(r, "check_files", return_value="4.0.2"),
              patch.object(r, "detect_remote_usb_state", return_value=Mock(mode=r.UsbMode.USB_HID)),
              patch.object(r, "run_deploy") as deploy):
            for action in ("first-install", "root", "unknown"):
                with self.assertRaisesRegex(r.Stop, "request"):
                    r.install(action, "")
            with self.assertRaisesRegex(r.Stop, "upgrade_only"):
                r.install("check", "")
            deploy.assert_not_called()

    def test_archive_must_include_real_files_and_end_markers(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "backup.tar"
            for roots in [("etc", "data"), ("etc", "data", "opt/luadraws")]:
                with tarfile.open(archive, "w") as out:
                    for root in roots:
                        item = tarfile.TarInfo(root + "/file")
                        item.size = 4
                        out.addfile(item, io.BytesIO(b"test"))
                if len(roots) == 2:
                    with self.assertRaisesRegex(r.Stop, "backup"):
                        r.verify_backup(archive)
            r.verify_backup(archive)
            archive.write_bytes(archive.read_bytes()[:3584])
            with self.assertRaisesRegex(r.Stop, "backup"):
                r.verify_backup(archive)

    def test_backup_rejects_a_damaged_final_entry_even_with_zero_padding(self):
        # A reader may return a partial index when it meets a bad header after valid files.
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "backup.tar"
            with tarfile.open(archive, "w") as out:
                for name in ("etc/conf", "data/file", "opt/luadraws/file", "data/more"):
                    item = tarfile.TarInfo(name)
                    item.size = 4
                    out.addfile(item, io.BytesIO(b"test"))
            r.verify_backup(archive)
            with tarfile.open(archive, "r:") as source:
                offset = source.getmember("data/more").offset
            original = archive.read_bytes()
            for header in (b"!" * 512, bytes(512)):
                archive.write_bytes(original[:offset] + header + original[offset+512:])
                with self.subTest(marker=header[:1]), self.assertRaisesRegex(r.Stop, "backup"):
                    r.verify_backup(archive)

    def test_backup_uses_busybox_dispatch_and_keeps_only_complete_archives(self):
        def transfer(command, **kwargs):
            if "stdout" not in kwargs:
                return
            self.assertIn("/busybox tar -cf - data opt/luadraws etc", command[-1])
            with tarfile.open(fileobj=kwargs["stdout"], mode="w") as out:
                for name in ("etc/conf", "data/file", "opt/luadraws/file"):
                    item = tarfile.TarInfo(name)
                    item.size = 4
                    out.addfile(item, io.BytesIO(b"test"))

        with (tempfile.TemporaryDirectory() as tmp,
              patch.object(r, "backup_folder", return_value=Path(tmp)),
              patch.object(r.ssh_hostkeys, "stage_busybox") as stage,
              patch.object(r.subprocess, "run", side_effect=transfer) as run):
            r.backup(["ssh"], "a"*64)
            path = stage.call_args.args[2]
            self.assertRegex(path, r"^/tmp/hng-backup-[a-f0-9]{16}/busybox$")
            self.assertIn(path, run.call_args_list[1].args[0][-1])
            self.assertIn("rm -f " + path, run.call_args.args[0][-1])
            saved, = Path(tmp).glob("*.tar")
            r.verify_backup(saved)
            run.side_effect = None  # transport succeeds but produces no bytes
            with self.assertRaisesRegex(r.Stop, "backup"):
                r.backup(["ssh"], "a"*64)
            self.assertEqual([saved], list(Path(tmp).iterdir()))
            run.side_effect = OSError("cannot create scratch directory")
            run.reset_mock()
            with self.assertRaisesRegex(r.Stop, "backup"):
                r.backup(["ssh"], "a"*64)
            run.assert_called_once()
            self.assertEqual([saved], list(Path(tmp).iterdir()))

    def test_runtime_classification(self):
        for reply, kind in [(b"first_install", "first_install"), (b"update", "update"), (b"", None)]:
            with patch.object(r, "read_ssh", return_value=reply):
                if kind:
                    self.assertEqual(r.runtime_state([]), kind)
                else:
                    with self.assertRaisesRegex(r.Stop, "preflight"):
                        r.runtime_state([])

    def test_only_verified_handset_can_install(self):
        unit = r.identity(factory(b"100"))
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "bin").mkdir()
            for name in ("remote_ui", "remote_sync"):
                (folder / "bin" / name).write_bytes(name.encode())
            hashes = b"\n".join(hashlib.md5(n).hexdigest().encode() + b"  /data/" + n
                                 for n in (b"remote_ui", b"remote_sync"))
            with (patch.object(r, "ROOT", folder), patch.object(r, "check_files", return_value="4.0.2"),
                  patch.object(r, "detect_remote_usb_state", return_value=Mock(mode=r.UsbMode.USB_ETHERNET)),
                  patch.object(r, "backup_folder", return_value=folder),
                  patch.object(r, "runtime_state", return_value="update") as mode,
                  patch.object(r, "usb_link"), patch.object(r.shutil, "which", return_value=True),
                  patch.object(r.deploy, "default_ssh_key", return_value="fake"),
                  patch.object(r.ssh_hostkeys, "ssh_options", return_value=[]),
                  patch.object(r, "inspect", return_value=unit) as inspect,
                  patch.object(r, "read_ssh", return_value=hashes) as read,
                  patch.object(r, "backup") as backup, patch.object(r, "run_deploy") as deploy,
                  patch.object(r.time, "sleep")):
                token = r.install("check", "")["token"]
                backup.assert_not_called()
                deploy.assert_called_once_with("fake", True)
                deploy.reset_mock()
                with self.assertRaisesRegex(r.Stop, "changed"):
                    r.install("install", "0"*64)
                deploy.assert_not_called()
                backup.side_effect = r.Stop("backup")
                with self.assertRaisesRegex(r.Stop, "backup"):
                    r.install("install", token)
                deploy.assert_called_once_with("fake", True)
                backup.side_effect = None
                inspect.side_effect = [unit, ("Elite", "0"*64)]
                with self.assertRaisesRegex(r.Stop, "changed"):
                    r.install("install", token)
                self.assertTrue(all(call.args[1] for call in deploy.call_args_list))
                inspect.side_effect = None
                self.assertEqual(r.install("install", token)["model"], "Ultimate")
                deploy.assert_called_with("fake", False)
                deploy.reset_mock()
                mode.return_value = "first_install"
                with self.assertRaisesRegex(r.Stop, "changed"):
                    r.install("check", "2"*64)
                deploy.assert_not_called()
                for action in ("check", "install"):
                    with self.assertRaisesRegex(r.Stop, "upgrade_only"):
                        r.install(action, token)
                deploy.assert_not_called()
                mode.return_value = "update"
                read.return_value = b""
                with self.assertRaisesRegex(r.Stop, "unconfirmed"):
                    r.install("install", token)

    def test_bundle_files_keeps_402_optional_only_when_both_text_assets_absent(self):
        with tempfile.TemporaryDirectory() as tmp:
            bin_dir = Path(tmp) / "bin"
            bin_dir.mkdir()
            with patch.object(r.deploy, "BIN_DIR", bin_dir):
                df, rf = r.bundle_files("4.0.2")
                self.assertFalse(any(p.name in r.TEXT_ASSETS for p in df))
                self.assertFalse(any(p.name in r.TEXT_ASSETS for p in rf))
                df_403, rf_403 = r.bundle_files("4.0.3")
                self.assertTrue(all(any(p.name == a for p in df_403) for a in r.TEXT_ASSETS))
                self.assertTrue(all(any(p.name == a for p in rf_403) for a in r.TEXT_ASSETS))
                (bin_dir / "remote_bidi_v1").write_bytes(b"x")
                df_partial, rf_partial = r.bundle_files("4.0.2")
                self.assertTrue(all(any(p.name == a for p in df_partial) for a in r.TEXT_ASSETS))
                self.assertTrue(all(any(p.name == a for p in rf_partial) for a in r.TEXT_ASSETS))


if __name__ == "__main__":
    unittest.main()
