#!/usr/bin/env python3
"""Tests for SSL certificate verification, fallback, and install in tools/harmony_firmware.py."""

import io
import os
import pathlib
import ssl
import sys
import tempfile
import unittest
import urllib.error
from unittest.mock import MagicMock, call, patch

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR))

from tools import harmony_firmware as fw  # noqa: E402


class TestFirmwareCertificates(unittest.TestCase):
    def test_ssl_context_security_properties(self):
        """Every context returned by get_ssl_context enforces CERT_REQUIRED and check_hostname."""
        system_ctx = fw.get_ssl_context(cafile=None)
        self.assertEqual(system_ctx.verify_mode, ssl.CERT_REQUIRED)
        self.assertTrue(system_ctx.check_hostname)

        bundled_ca = fw.get_bundled_ca_path()
        if bundled_ca:
            bundled_ctx = fw.get_ssl_context(cafile=bundled_ca)
            self.assertEqual(bundled_ctx.verify_mode, ssl.CERT_REQUIRED)
            self.assertTrue(bundled_ctx.check_hostname)

    def test_get_bundled_ca_path_layouts(self):
        """Resolves cacert.pem in both git repo (payload/config/) and release bundle (config/) layouts."""
        repo_ca = fw.get_bundled_ca_path()
        self.assertIsNotNone(repo_ca)
        self.assertTrue(pathlib.Path(repo_ca).is_file())

        with tempfile.TemporaryDirectory() as tmpdir:
            bundle_root = pathlib.Path(tmpdir)
            tools_dir = bundle_root / "tools"
            config_dir = bundle_root / "config"
            tools_dir.mkdir()
            config_dir.mkdir()
            fake_ca = config_dir / "cacert.pem"
            fake_ca.write_text("FAKECERT\n", encoding="ascii")
            fake_fw_script = tools_dir / "harmony_firmware.py"
            fake_fw_script.touch()

            with patch.object(fw, "__file__", str(fake_fw_script)):
                found = fw.get_bundled_ca_path()
                self.assertIsNotNone(found)
                self.assertEqual(found.resolve(), fake_ca.resolve())

    def test_is_cert_error_detection(self):
        """Cert verification errors are identified accurately."""
        self.assertTrue(fw.is_cert_error(ssl.SSLCertVerificationError("certificate verify failed")))
        self.assertTrue(fw.is_cert_error(ssl.SSLError("CERTIFICATE_VERIFY_FAILED: unable to get local issuer")))
        self.assertTrue(fw.is_cert_error(urllib.error.URLError(ssl.SSLCertVerificationError("failed"))))
        self.assertTrue(fw.is_cert_error(urllib.error.URLError("certificate verify failed")))
        http_err = urllib.error.HTTPError("http://x", 404, "Not Found", {}, io.BytesIO(b""))
        self.assertFalse(fw.is_cert_error(http_err))
        http_err.close()
        self.assertFalse(fw.is_cert_error(TimeoutError("timed out")))

    def test_is_missing_issuer_cert_error(self):
        """Missing issuer and untrusted root errors trigger certificate installation advice."""
        err_issuer = ssl.SSLCertVerificationError("certificate verify failed: unable to get local issuer certificate")
        self.assertTrue(fw.is_missing_issuer_cert_error(err_issuer))

        err_self_signed = ssl.SSLError("CERTIFICATE_VERIFY_FAILED: self signed certificate in certificate chain")
        self.assertTrue(fw.is_missing_issuer_cert_error(err_self_signed))

        err_url_wrapped = urllib.error.URLError(err_issuer)
        self.assertTrue(fw.is_missing_issuer_cert_error(err_url_wrapped))

        # Hostname mismatch or expired cert should not claim missing local issuer
        err_mismatch = ssl.SSLCertVerificationError("hostname 'example.com' doesn't match")
        self.assertFalse(fw.is_missing_issuer_cert_error(err_mismatch))

        err_http = urllib.error.HTTPError("http://x", 500, "Server Error", {}, io.BytesIO(b""))
        self.assertFalse(fw.is_missing_issuer_cert_error(err_http))
        err_http.close()

    def test_urlopen_verified_uses_system_first(self):
        """urlopen_verified tries default system context first without retrying if it succeeds."""
        mock_resp = MagicMock()
        mock_resp.read.return_value = b"OK"
        with patch("urllib.request.urlopen", return_value=mock_resp) as mock_urlopen:
            resp = fw.urlopen_verified("https://example.com/test", timeout=10)
            self.assertEqual(resp, mock_resp)
            self.assertEqual(mock_urlopen.call_count, 1)
            used_ctx = mock_urlopen.call_args[1].get("context")
            self.assertIsNotNone(used_ctx)
            self.assertEqual(used_ctx.verify_mode, ssl.CERT_REQUIRED)

    def test_urlopen_verified_fallback_on_cert_error(self):
        """urlopen_verified falls back to bundled CA when system context fails cert verification."""
        mock_resp = MagicMock()
        mock_resp.read.return_value = b"OK"

        calls = []

        def fake_urlopen(req, timeout, context):
            calls.append(context)
            if len(calls) == 1:
                raise urllib.error.URLError(ssl.SSLCertVerificationError("certificate verify failed"))
            return mock_resp

        with patch("urllib.request.urlopen", side_effect=fake_urlopen):
            resp = fw.urlopen_verified("https://example.com/test", timeout=10)
            self.assertEqual(resp, mock_resp)
            self.assertGreaterEqual(len(calls), 2)
            for ctx in calls:
                self.assertEqual(ctx.verify_mode, ssl.CERT_REQUIRED)
                self.assertTrue(ctx.check_hostname)

    def test_urlopen_verified_no_fallback_on_non_cert_error(self):
        """Non-certificate errors (e.g. 404, connection refused) do not trigger fallback retry."""
        with patch("urllib.request.urlopen", side_effect=urllib.error.URLError("Connection refused")) as mock_urlopen:
            with self.assertRaises(urllib.error.URLError):
                fw.urlopen_verified("https://example.com/test", timeout=10)
            self.assertEqual(mock_urlopen.call_count, 1)

    def test_check_python_certificates_mocked(self):
        """check_python_certificates tests verification against probe URL without live network calls."""
        mock_resp = MagicMock()
        mock_resp.read.return_value = b"pong"

        with patch("urllib.request.urlopen", return_value=mock_resp):
            ok, msg = fw.check_python_certificates()
            self.assertTrue(ok)
            self.assertIn("verified", msg.lower())

        with patch("urllib.request.urlopen", side_effect=ssl.SSLCertVerificationError("verify failed")):
            ok, msg = fw.check_python_certificates()
            self.assertFalse(ok)
            self.assertIn("failed", msg.lower())

    def test_install_python_certificates_macos_command(self):
        """On macOS, Install Certificates.command is preferred if present."""
        with patch("sys.platform", "darwin"), \
             patch.object(pathlib.Path, "is_file", autospec=True, side_effect=lambda self: "Install Certificates.command" in str(self)), \
             patch("subprocess.run") as mock_run:
            mock_run.return_value = MagicMock(returncode=0)

            result = fw.install_python_certificates(verbose=False)
            self.assertTrue(result)
            self.assertTrue(mock_run.called)
            cmd = mock_run.call_args[0][0]
            self.assertEqual(cmd[0], "/bin/sh")
            self.assertTrue(cmd[1].endswith("Install Certificates.command"))
            self.assertEqual(mock_run.call_args[1].get("timeout"), 30)

    def test_install_python_certificates_pip_fallback(self):
        """pip install is called with 30s timeout when Install Certificates.command is not present."""
        with patch("sys.platform", "linux"), \
             patch("subprocess.run") as mock_run:
            mock_run.return_value = MagicMock(returncode=0)

            result = fw.install_python_certificates(verbose=False)
            self.assertTrue(result)
            self.assertTrue(mock_run.called)
            cmd = mock_run.call_args[0][0]
            self.assertEqual(cmd[0], sys.executable)
            self.assertIn("pip", cmd)
            self.assertIn("install", cmd)
            self.assertEqual(mock_run.call_args[1].get("timeout"), 30)

    def test_query_latest_firmware_calls_urlopen_verified(self):
        """query_latest_firmware uses urlopen_verified for secure requests."""
        mock_resp = MagicMock()
        mock_resp.read.return_value = b'{"GetLatestImageUpdateResult": {"URI": "https://example.com/fw.hfw2"}}'
        mock_resp.__enter__.return_value = mock_resp
        mock_resp.__exit__.return_value = None

        with patch.object(fw, "urlopen_verified", return_value=mock_resp) as mock_verified:
            res = fw.query_latest_firmware(111, silent_on_empty=True)
            self.assertIsNotNone(res)
            self.assertEqual(res.get("URI"), "https://example.com/fw.hfw2")
            self.assertTrue(mock_verified.called)

    def test_query_latest_remote_firmware_reports_cert_error_advice(self):
        """When missing-issuer cert error occurs, advice to run install-certs is printed with sys.executable."""
        cert_err = ssl.SSLCertVerificationError("certificate verify failed: unable to get local issuer certificate")
        with patch.object(fw, "urlopen_verified", side_effect=cert_err):
            stderr = io.StringIO()
            with patch("sys.stderr", stderr):
                res, skin = fw.query_latest_remote_firmware(silent_on_empty=False)
            self.assertIsNone(res)
            out = stderr.getvalue()
            self.assertIn("install-certs", out)
    def test_install_certs_cli_action_idempotent(self):
        """When check_python_certificates passes, install-certs CLI exits 0 without installing."""
        with patch.object(fw, "check_python_certificates", return_value=(True, "already valid")), \
             patch.object(fw, "install_python_certificates") as mock_install, \
             patch.object(sys, "argv", ["harmony_firmware.py", "install-certs"]):
            with self.assertRaises(SystemExit) as cm:
                fw.main()
            self.assertEqual(cm.exception.code, 0)
            mock_install.assert_not_called()


if __name__ == "__main__":
    unittest.main()
