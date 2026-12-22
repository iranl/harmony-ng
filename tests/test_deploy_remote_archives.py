#!/usr/bin/env python3
"""Theme archives for remote/deploy_remote.py use Python's USTAR writer."""

from __future__ import annotations

import contextlib
import io
import os
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

from test_deploy_remote_failures import FakeRemote, load_tool


class DeployRemoteArchives(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.tmp.name)
        self.mod = load_tool()

    def tearDown(self):
        self.tmp.cleanup()

    def make_theme(self, name="theme with spaces") -> pathlib.Path:
        theme = self.base / name
        (theme / "nested dir").mkdir(parents=True)
        (theme / "empty directory").mkdir()
        (theme / "theme.json").write_text('{"name":"test"}\n')
        (theme / "nested dir" / "notes and spaces.txt").write_text("theme asset\n")
        (theme / ".hidden").write_bytes(b"hidden\x00asset")
        (theme / "nested dir" / "image.bin").write_bytes(bytes(range(256)))
        return theme

    def remote_probe(self, cmd, **kwargs):
        self.assertEqual(cmd[0], "ssh")
        output = (
            b"arch=armv5tejl\ntar=ok\ndf=\n"
            b"Filesystem 1K-blocks Used Available Use% Mounted on\n"
            b"/dev/root 100000 0 99900 1% /data\n"
        )
        return subprocess.CompletedProcess(cmd, 0, output, b"")

    def configure_preflight(self, theme: pathlib.Path) -> None:
        self.mod.BIN_DIR = self.base / "bin"
        self.mod.BIN_DIR.mkdir(exist_ok=True)
        self.mod.THEMES_DIR = theme.parent
        self.mod.REQUIRED_FILES = []
        self.mod.DEPLOY_FILES = []

    def test_archive_uses_python_ustar_without_external_tar(self):
        theme = self.make_theme()
        empty_path = self.base / "empty-path"
        empty_path.mkdir()
        original_gettarinfo = tarfile.TarFile.gettarinfo

        def set_host_metadata(archive, *args, **kwargs):
            info = original_gettarinfo(archive, *args, **kwargs)
            info.uid = info.gid = 1234567890
            info.uname = info.gname = "host-user"
            info.mode = 0o777 if info.isdir() else 0o666
            return info

        with mock.patch.dict(os.environ, {"PATH": str(empty_path)}), \
             mock.patch.object(self.mod.subprocess, "run", side_effect=AssertionError("external command used")), \
             mock.patch.object(tarfile.TarFile, "gettarinfo", set_host_metadata):
            data = self.mod.create_theme_archive(theme)

        self.assertEqual(data[257:263], b"ustar\0")
        self.assertEqual(data[263:265], b"00")
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:") as archive:
            members = {member.name: member for member in archive.getmembers()}
            self.assertIn(".", members)
            self.assertIn("./.hidden", members)
            self.assertIn("./empty directory", members)
            self.assertTrue(members["./empty directory"].isdir())
            self.assertIn("./nested dir/notes and spaces.txt", members)
            self.assertEqual((members["."].uid, members["."].gid), (0, 0))
            self.assertEqual((members["."].uname, members["."].gname), ("root", "root"))
            self.assertEqual(members["."].mode, 0o755)
            self.assertEqual((members["./.hidden"].uid, members["./.hidden"].gid), (0, 0))
            self.assertEqual((members["./.hidden"].uname, members["./.hidden"].gname), ("root", "root"))
            self.assertEqual(members["./.hidden"].mode, 0o644)
            self.assertEqual(members["./empty directory"].mode, 0o755)
            self.assertEqual(archive.extractfile("./.hidden").read(), b"hidden\x00asset")
            self.assertEqual(archive.extractfile("./nested dir/image.bin").read(), bytes(range(256)))

    def test_preflight_reports_theme_packaging_failures(self):
        theme = self.make_theme("problem-theme")
        self.configure_preflight(theme)
        failures = (OSError("file is unreadable"), tarfile.TarError("archive error"), ValueError("USTAR path limit"))

        for failure in failures:
            with self.subTest(failure=type(failure).__name__):
                archives: dict[pathlib.Path, bytes] = {}
                out = io.StringIO()
                with mock.patch.object(self.mod, "create_theme_archive", side_effect=failure), \
                     mock.patch.object(self.mod.subprocess, "run", side_effect=self.remote_probe), \
                     contextlib.redirect_stdout(out):
                    ready = self.mod.ready_to_go("root@remote", [], [], {}, archives)
                self.assertFalse(ready)
                self.assertIn("Could not create an archive for theme problem-theme", out.getvalue())
                self.assertIn(str(failure), out.getvalue())
                self.assertNotIn(theme, archives)

    def test_preflight_packaging_failure_stops_before_deploy_changes(self):
        theme = self.make_theme("preflight-failure")
        self.mod.THEMES_DIR = theme.parent
        self.mod.REQUIRED_FILES = []
        self.mod.BIN_DIR = self.base / "bin"
        self.mod.BIN_DIR.mkdir()
        local_files = []
        for name in ("remote_ui", "remote_sync", "init.sh"):
            path = self.base / name
            path.write_bytes(f"content of {name}\n".encode())
            local_files.append(path)
        self.mod.DEPLOY_FILES = local_files
        self.mod.RCS_LOCAL_FILE = self.base / "missing-rcS.local"
        self.mod.create_theme_archive = mock.Mock(side_effect=ValueError("USTAR path limit"))
        remote = FakeRemote()
        self.mod.run_cmd = remote.run_cmd
        output = io.StringIO()

        with mock.patch.object(self.mod.ssh_hostkeys, "require_known_hosts"), \
             mock.patch.object(self.mod.ssh_hostkeys, "scp_legacy_options", return_value=("-O",)), \
             mock.patch.object(self.mod.subprocess, "run", side_effect=self.remote_probe), \
             mock.patch.object(sys, "argv", ["deploy_remote.py", "--no-sync"]), \
             contextlib.redirect_stdout(output):
            with self.assertRaises(SystemExit) as result:
                self.mod.main()

        self.assertNotEqual(result.exception.code, 0)
        self.assertIn("Could not create an archive for theme preflight-failure", output.getvalue())
        self.assertEqual(remote.files, {}, "preflight failure must stop before uploading deployment files")
        self.assertFalse(any("stock_backup" in command or "codex" in command for command in remote.commands))
        self.assertFalse(remote.restarted)

    def test_deploy_reports_late_theme_packaging_failure(self):
        theme = self.make_theme("late-failure")
        self.mod.THEMES_DIR = theme.parent
        self.mod.REQUIRED_FILES = []
        self.mod.BIN_DIR = self.base / "bin"
        self.mod.BIN_DIR.mkdir()
        local_files = []
        for name in ("remote_ui", "remote_sync", "init.sh"):
            path = self.base / name
            path.write_bytes(f"content of {name}\n".encode())
            local_files.append(path)
        self.mod.DEPLOY_FILES = local_files
        self.mod.RCS_LOCAL_FILE = self.base / "missing-rcS.local"
        self.mod.ready_to_go = lambda *args, **kwargs: True
        self.mod.create_theme_archive = mock.Mock(side_effect=OSError("file changed during deploy"))
        remote = FakeRemote()
        self.mod.run_cmd = remote.run_cmd
        output = io.StringIO()

        with mock.patch.object(self.mod.ssh_hostkeys, "require_known_hosts"), \
             mock.patch.object(self.mod.ssh_hostkeys, "scp_legacy_options", return_value=("-O",)), \
             mock.patch.object(self.mod.subprocess, "run", side_effect=AssertionError("unexpected subprocess call")), \
             mock.patch.object(sys, "argv", ["deploy_remote.py", "--no-sync"]), \
             contextlib.redirect_stdout(output):
            with self.assertRaises(SystemExit) as result:
                self.mod.main()

        self.assertNotEqual(result.exception.code, 0)
        self.assertIn("Failed creating archive for theme late-failure", output.getvalue())
        self.assertIn("theme late-failure", output.getvalue())
        self.assertFalse(remote.restarted)

    def test_deploy_streams_archive_to_busybox_with_explicit_stdin_flag(self):
        theme = self.make_theme("streamed-theme")
        self.mod.THEMES_DIR = theme.parent
        self.mod.REQUIRED_FILES = []
        self.mod.BIN_DIR = self.base / "bin"
        self.mod.BIN_DIR.mkdir()
        local_files = []
        for name in ("remote_ui", "remote_sync", "init.sh"):
            path = self.base / name
            path.write_bytes(f"content of {name}\n".encode())
            local_files.append(path)
        self.mod.DEPLOY_FILES = local_files
        self.mod.RCS_LOCAL_FILE = self.base / "missing-rcS.local"
        remote = FakeRemote()
        self.mod.run_cmd = remote.run_cmd
        streamed: list[tuple[str, bytes]] = []

        def fake_subprocess_run(cmd, **kwargs):
            command = cmd[-1]
            if command.startswith("export PATH=/data:$PATH;"):
                return self.remote_probe(cmd, **kwargs)
            self.fail(f"unexpected subprocess call: {cmd}")

        def fake_run_with_input(cmd, data, timeout=120):
            command = cmd[-1]
            if "tar -xf - -C" in command:
                streamed.append((command, data))
                return subprocess.CompletedProcess(cmd, 0, b"", b"")
            self.fail(f"unexpected run_with_input call: {cmd}")

        output = io.StringIO()
        with mock.patch.object(self.mod.ssh_hostkeys, "require_known_hosts"), \
             mock.patch.object(self.mod.ssh_hostkeys, "scp_legacy_options", return_value=("-O",)), \
             mock.patch.object(self.mod.subprocess, "run", side_effect=fake_subprocess_run), \
             mock.patch.object(self.mod.ssh_hostkeys, "run_with_input", side_effect=fake_run_with_input), \
             mock.patch.object(sys, "argv", ["deploy_remote.py", "--no-sync"]), \
             contextlib.redirect_stdout(output):
            self.mod.main()

        self.assertEqual(len(streamed), 1, output.getvalue())
        command, archive_data = streamed[0]
        self.assertIn("/data/busybox tar -xf - -C /data/themes/.streamed-theme.new", command)
        with tarfile.open(fileobj=io.BytesIO(archive_data), mode="r:") as archive:
            self.assertIn("./nested dir/image.bin", archive.getnames())


if __name__ == "__main__":
    unittest.main(verbosity=2)
