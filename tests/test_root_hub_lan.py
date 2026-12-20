#!/usr/bin/env python3
"""Tests for tools/root_hub_lan.py (LAN XMPP/WebSocket root tool)."""

from __future__ import annotations

import base64
import contextlib
import inspect
import io
import json
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import root_hub_lan


class RootHubLanTest(unittest.TestCase):
    def test_traversal_paths(self):
        self.assertEqual(root_hub_lan.cache_traversal_path("/pkg/test"), "../pkg/test")
        self.assertEqual(root_hub_lan.data_traversal_path("/data/test"), "../../data/test")

    def test_elf_machine_mips(self):
        # Create minimal 20-byte MIPS ELF header
        # e_ident: \x7fELF, 32-bit (1), MSB big-endian (2), version (1)
        # e_machine at offset 18: 0x0008 (MIPS)
        header = b"\x7fELF\x01\x02\x01\x00" + b"\x00" * 10 + b"\x00\x08"
        with tempfile.NamedTemporaryFile(delete=False) as f:
            f.write(header)
            f.flush()
            tmp_path = pathlib.Path(f.name)
        try:
            res = root_hub_lan.elf_machine(tmp_path)
            self.assertIsNotNone(res)
            self.assertEqual(res[0], 8)
            self.assertEqual(res[1], "MIPS")
        finally:
            tmp_path.unlink(missing_ok=True)

    def test_elf_machine_invalid(self):
        with tempfile.NamedTemporaryFile(delete=False) as f:
            f.write(b"NOT_AN_ELF_HEADER_AT_ALL")
            f.flush()
            tmp_path = pathlib.Path(f.name)
        try:
            self.assertIsNone(root_hub_lan.elf_machine(tmp_path))
        finally:
            tmp_path.unlink(missing_ok=True)

    def test_extract_numeric_ids(self):
        text = '{"remoteId": "123456", "activeRemoteId": 987654, "cloudAuth": "svcs.myharmony.com;11111;22222;token"}'
        ids = root_hub_lan.extract_numeric_ids(text)
        self.assertIn("123456", ids)
        self.assertIn("987654", ids)
        self.assertIn("22222", ids)
        self.assertIn("11111", ids)

    def test_build_payload_and_chunks(self):
        with tempfile.NamedTemporaryFile(delete=False) as f:
            f.write(b"MIPS_DROPBEAR_DUMMY_BINARY_DATA" * 50)
            f.flush()
            dummy_bin = pathlib.Path(f.name)

        pubkey = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIGOwnerKey harmony-owner"
        try:
            manifest, chunks = root_hub_lan.build_payload(dummy_bin, pubkey, chunk_size=256)
            self.assertEqual(manifest["version"], "harmony-ng-lan-root")
            paths = [file_entry["path"] for file_entry in manifest["files"]]
            self.assertIn("/data/dropbearmulti", paths)
            self.assertIn("/usr/sbin/dropbear", paths)
            self.assertIn("/etc/dropbear/authorized_keys", paths)
            self.assertIn("/etc/tdeenable", paths)

            # Check that hex chunks reassemble into the original binary
            db_chunks = [chunks[f"f1.{i}"] for i in range(1, manifest["files"][0]["chunks"] + 1)]
            reassembled = bytes.fromhex("".join(db_chunks))
            self.assertEqual(reassembled, dummy_bin.read_bytes())

            # Check standalone Lua manifest serializer
            lua_manifest = root_hub_lan.build_manifest_lua(manifest)
            self.assertIn("return {", lua_manifest)
            self.assertIn('"/data/dropbearmulti"', lua_manifest)
            self.assertIn("optional=true", lua_manifest)

            # Check manifest commands
            cmds_str = " ".join(manifest["commands"])
            self.assertIn("dropbearmulti", cmds_str)
            self.assertIn("-D /data/dropbear", cmds_str)
            self.assertIn("/usr/sbin/dropbear", cmds_str)
            self.assertIn("/etc/dropbear/authorized_keys", cmds_str)
            self.assertIn("/etc/nowatchdog", cmds_str)
        finally:
            dummy_bin.unlink(missing_ok=True)

    def test_loader_and_stager_lua(self):
        stager = root_hub_lan.build_stager_lua("/data/my_stage")
        self.assertIn('local STAGE = "/data/my_stage"', stager)
        self.assertIn("hexdecode", stager)
        self.assertNotIn('require("json")', stager)
        self.assertIn("manifest.lua", stager)
        self.assertIn("discover", stager)

        loader = root_hub_lan.build_loader_lua("/data/my_stage")
        self.assertIn('local S="/data/my_stage"', loader)
        self.assertIn("loader.count", loader)
        self.assertIn("instance", loader)
        self.assertIn("discover", loader)

    def test_http_post_transport_init(self):
        t = root_hub_lan.HttpPostTransport("10.0.0.10")
        self.assertEqual(t.host, "10.0.0.10")
        self.assertEqual(t.port, 8088)

    def test_persistence_summary(self):
        self.assertIn("persistence_summary(", inspect.getsource(root_hub_lan.main))
        for rc, out, want in ((0, "CHECKED\n", None), (0, "MISSING:/etc/tdeenable\nCHECKED\n", "SESSION-ONLY"),
                              (255, "", "NOT VERIFIED"), (0, "", "NOT VERIFIED")):
            with self.subTest(rc=rc, out=out), \
                 mock.patch.object(root_hub_lan.subprocess, "run", return_value=mock.Mock(returncode=rc, stdout=out)):
                lines = "\n".join(root_hub_lan.persistence_summary("10.0.0.10", [], False))
                self.assertIn(want, lines) if want else self.assertEqual(lines, "")
                self.assertIn("SESSION-ONLY", "\n".join(root_hub_lan.persistence_summary("10.0.0.10", [], True)))

    def test_open_root_shell_prints_exit_hint(self):
        buf = io.StringIO()
        with mock.patch.object(root_hub_lan.subprocess, "call", return_value=0) as call_mock, \
             contextlib.redirect_stdout(buf):
            rc = root_hub_lan.open_root_shell("192.168.1.128", pathlib.Path("/tmp/key"))
        self.assertEqual(rc, 0)
        call_mock.assert_called_once()
        out = buf.getvalue()
        self.assertIn("root@192.168.1.128", out)
        self.assertIn("exit", out)
        self.assertIn("computer's terminal", out)
        self.assertIn("does not restart", out)


if __name__ == "__main__":
    unittest.main()
