"""Simulated remote installation. No network, external processes or hardware."""
import hashlib
import io
import os
import tarfile
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch, Mock

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / "remote"), str(ROOT / "tools"), str(ROOT)]
import remote_install as r


def factory(skin):
    def record(x):
        return len(x).to_bytes(4, "big") + x
    return bytes(0x9000) + b"harmony!" + b"".join(record(x) for x in (
        b"unitid", b"12345678901234-000000", b"skin", skin))


class LinuxUSB(unittest.TestCase):
    def test_multiple_handsets_block_detection_but_hub_is_ignored(self):
        with tempfile.TemporaryDirectory() as tmp:
            bus = Path(tmp)
            for name, vid, pid in (("hub", "046d", "c129"), ("touch", "046d", "c12b"),
                                   ("gadget", "0525", "a4a2")):
                device = bus / name
                device.mkdir()
                (device / "idVendor").write_text(vid)
                (device / "idProduct").write_text(pid)
                if name != "gadget":
                    r.linux_single_remote(bus)
            with self.assertRaisesRegex(r.Stop, "multiple"):
                r.linux_single_remote(bus)


class Remote(unittest.TestCase):
    def setUp(self):
        # Never inspect host USB devices, keys, network adapters or real backups.
        for patcher in (patch.object(r, "linux_single_remote"), patch.object(r.shutil, "which", return_value="mock")):
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_linux_gadget_identity_and_direct_route(self):
        with (tempfile.TemporaryDirectory() as tmp, patch.object(r.shutil, "which", return_value="/sbin/ip"),
              patch.object(r.subprocess, "run") as query):
            net = Path(tmp)
            def add(name, vid, pid):
                dev = net / name / "device"
                dev.mkdir(parents=True)
                (dev / "idVendor").write_text(vid)
                (dev / "idProduct").write_text(pid)
            add("enx123", "0001", "0002")
            with self.assertRaisesRegex(r.Stop, "driver"):
                r.linux_adapter("enx123", net)
            query.assert_not_called()
            add("usb0", "0525", "a4a2")
            for reply in ('[]', '[{"dev":"eth0"}]', '[{"dev":"usb0","gateway":"192.168.2.3"}]'):
                query.return_value = Mock(returncode=0, stdout=reply)
                with self.assertRaisesRegex(r.Stop, "route"):
                    r.linux_adapter("usb0", net)
            query.return_value = Mock(returncode=0, stdout='[{"dev":"usb0"}]')
            r.linux_adapter("usb0", net)
            add("usb1", "046d", "c12b")
            with self.assertRaisesRegex(r.Stop, "identity"):
                r.linux_adapter("usb0", net)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux state directories")
    def test_linux_backups_survive_package_replacement(self):
        with (tempfile.TemporaryDirectory() as tmp, patch.dict(r.os.environ, {"XDG_STATE_HOME": tmp}),
              patch.object(r.shutil, "disk_usage", return_value=Mock(free=1024**3))):
            base = Path(tmp) / "harmony-ng/backups"
            self.assertEqual(r.backup_folder("a"*64), base / "remotes" / ("a"*64))
            self.assertEqual(base.stat().st_mode & 0o777, 0o700)
            base.chmod(0o755)
            with self.assertRaisesRegex(r.Stop, "backup"):
                r.backup_folder("a"*64)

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

    def test_stock_hid_is_identified_offline_without_writes(self):
        state = Mock(mode=r.UsbMode.USB_HID, pid=r.REMOTE_PID)
        info = dict(skin="0x64", serial_number="12345678901234-000000", fw_ver="4.15.330")
        with (patch.object(r, "check_files", return_value="4.0.2"),
              patch.object(r, "detect_remote_usb_state", return_value=state) as detect,
              patch.object(r, "HarmonyHid") as hid, patch.object(r, "run_deploy") as deploy,
              patch.object(r, "usb_link") as link, patch.object(r, "backup") as backup):
            hid.return_value.open.return_value = True
            hid.return_value.get_sysinfo.return_value = info
            result = r.install("check", "")
            detect.assert_called_once_with(check_firmware=False, probe_services=False)
            self.assertEqual(result["state"], "stock")
            self.assertEqual(r.install("usb-check", ""), result)
            self.assertEqual(result["model"], "Ultimate")
            self.assertEqual(result["stock_version"], "4.15.330")
            self.assertNotIn(info["serial_number"], str(result))
            self.assertEqual(result["token"], r.identity(factory(b"100"))[1])
            self.assertEqual(hid.return_value.close.call_count, 2)
            with self.assertRaisesRegex(r.Stop, "changed"):
                r.install("check", "2" * 64)
            for action in ("install", "first-install"):
                with self.assertRaisesRegex(r.Stop, "changed"):
                    r.install(action, result["token"])
            for override in [dict(skin="97"), dict(skin=""), dict(serial_number=""), dict(fw_ver="bad")]:
                hid.return_value.get_sysinfo.return_value = info | override
                with self.assertRaises(r.Stop):
                    r.install("check", "")
            deploy.assert_not_called()
            link.assert_not_called()
            backup.assert_not_called()

    def test_usb_diagnostic_never_opens_ssh_or_runs_deploy(self):
        with (patch.object(r, "check_files", return_value="4.0.2"),
              patch.object(r, "detect_remote_usb_state", return_value=Mock(mode=r.UsbMode.USB_ETHERNET)),
              patch.object(r, "usb_link") as link, patch.object(r, "run_deploy") as deploy):
            with self.assertRaisesRegex(r.Stop, "network"):
                r.install("usb-check", "")
            link.assert_not_called()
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
                self.assertEqual(r.install("check", "")["state"], "first_install")
                with self.assertRaisesRegex(r.Stop, "changed"):
                    r.install("install", token)
                backup.side_effect = r.Stop("backup")
                with self.assertRaisesRegex(r.Stop, "backup"):
                    r.install("first-install", token)
                backup.side_effect = None
                inspect.side_effect = [unit, unit, ("Elite", "0"*64)]
                with self.assertRaisesRegex(r.Stop, "changed"):
                    r.install("first-install", token)
                inspect.side_effect = None
                self.assertTrue(all(call.args[1] for call in deploy.call_args_list))
                mode.side_effect = ["first_install", "update"]
                with self.assertRaisesRegex(r.Stop, "changed"):
                    r.install("first-install", token)
                mode.side_effect = None
                self.assertTrue(all(call.args[1] for call in deploy.call_args_list))
                self.assertEqual(r.install("first-install", token)["state"], "installed")
                deploy.assert_called_with("fake", False)
                mode.return_value = "update"
                read.return_value = b""
                with self.assertRaisesRegex(r.Stop, "unconfirmed"):
                    r.install("install", token)


    def test_converting_a_stock_remote_is_gated_confirmed_and_takes_no_backup(self):
        token = "1" * 64
        stock = {"model": "Ultimate", "token": token, "state": "stock", "stock_version": "4.15.330"}
        hid = Mock(mode=r.UsbMode.USB_HID, pid=r.REMOTE_PID)
        eth = Mock(mode=r.UsbMode.USB_ETHERNET, adapter_name="USB", ip_valid=True, ip_address="192.168.2.2")

        fake_backups = patch.object(r, "backup_folder")
        fake_backups.start()
        self.addCleanup(fake_backups.stop)
        # A plain check never converts, even with a matching unit.
        with (patch.object(r, "check_files", return_value="4.0.2"),
              patch.object(r, "detect_remote_usb_state", return_value=hid),
              patch.object(r, "stock_info", return_value=dict(stock)),
              patch.object(r, "root_stock") as root):
            self.assertEqual(r.install("check", token)["state"], "stock")
            root.assert_not_called()

        # root requires explicit confirmation that matches the identified unit.
        for env in ({}, {"HNG_ROOT_CONFIRM": "2" * 64}):
            with (patch.object(r, "check_files", return_value="4.0.2"),
                  patch.object(r, "detect_remote_usb_state", return_value=hid),
                  patch.object(r, "stock_info", return_value=dict(stock)),
                  patch.object(r, "root_stock") as root,
                  patch.dict(os.environ, env, clear=False)):
                os.environ.pop("HNG_ROOT_CONFIRM", None)
                os.environ.update(env)
                with self.assertRaisesRegex(r.Stop, "owner"):
                    r.install("root", token)
                root.assert_not_called()

        # A different unit than the one confirmed is refused before any conversion.
        with (patch.object(r, "check_files", return_value="4.0.2"),
              patch.object(r, "detect_remote_usb_state", return_value=hid),
              patch.object(r, "stock_info", return_value=dict(stock)),
              patch.object(r, "root_stock") as root,
              patch.dict(os.environ, {"HNG_ROOT_CONFIRM": "2" * 64})):
            with self.assertRaisesRegex(r.Stop, "changed"):
                r.install("root", "2" * 64)
            root.assert_not_called()

        # root on an already-networked remote is past this step.
        with (patch.object(r, "check_files", return_value="4.0.2"),
              patch.object(r, "detect_remote_usb_state", return_value=eth),
              patch.object(r, "usb_link"), patch.object(r, "root_stock") as root,
              patch.dict(os.environ, {"HNG_ROOT_CONFIRM": token})):
            with self.assertRaisesRegex(r.Stop, "changed"):
                r.install("root", token)
            root.assert_not_called()

        # Confirmed conversion: roots once, then re-identifies as the same unit in first-install,
        # without taking a backup or deploying anything (that is the separate install step).
        with (patch.object(r, "check_files", return_value="4.0.2"),
              patch.object(r, "detect_remote_usb_state", side_effect=[hid, eth]),
              patch.object(r, "stock_info", return_value=dict(stock)),
              patch.object(r, "root_stock") as root,
              patch.object(r, "usb_link"), patch.object(r.shutil, "which", return_value=True),
              patch.object(r.deploy, "default_ssh_key", return_value="fake"),
              patch.object(r.ssh_hostkeys, "ssh_options", return_value=[]),
              patch.object(r, "inspect", return_value=("Ultimate", token)),
              patch.object(r, "runtime_state", return_value="first_install"),
              patch.object(r, "backup_folder", return_value=Path(".")),
              patch.object(r, "backup") as backup, patch.object(r, "run_deploy") as deploy,
              patch.dict(os.environ, {"HNG_ROOT_CONFIRM": token})):
            result = r.install("root", token)
            self.assertEqual(result["state"], "first_install")
            self.assertEqual(result["model"], "Ultimate")
            root.assert_called_once_with(token)
            backup.assert_not_called()
            self.assertEqual(deploy.call_args_list, [((("fake", True)),)])


if __name__ == "__main__":
    unittest.main()
