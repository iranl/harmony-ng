#!/usr/bin/env python3
"""Tests for SSL certificate checks, auto-install, and fallback in tools/harmony_firmware.py."""

import io
import pathlib
import ssl
import sys
import unittest
import urllib.error
from unittest.mock import MagicMock, patch

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR))

from tools import harmony_firmware as fw  # noqa: E402


class TestFirmwareCertificates(unittest.TestCase):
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

    def test_check_python_certificates(self):
        """check_python_certificates returns a boolean and description."""
        ok, msg = fw.check_python_certificates()
        self.assertIsInstance(ok, bool)
        self.assertIsInstance(msg, str)
        self.assertTrue(ok, f"Expected certificate check to pass on test machine: {msg}")

    def test_repo_cacert_fallback_on_cert_error(self):
        """When default SSL context fails verification, query_latest_firmware retries with repo CA bundle."""
        repo_ca = REPO_DIR / "payload" / "config" / "cacert.pem"
        self.assertTrue(repo_ca.is_file(), "payload/config/cacert.pem must exist in repository")

        # Mock urlopen: first call fails with cert verification error, second call succeeds
        mock_resp = MagicMock()
        mock_resp.read.return_value = b'{"GetLatestImageUpdateResult": {"URI": "https://example.com/fw.hfw2"}}'
        mock_resp.__enter__.return_value = mock_resp
        mock_resp.__exit__.return_value = None

        calls = []

        def side_effect(req, timeout, context):
            calls.append(context)
            if len(calls) == 1:
                raise urllib.error.URLError(ssl.SSLCertVerificationError("certificate verify failed"))
            return mock_resp

        with patch("urllib.request.urlopen", side_effect=side_effect):
            res = fw.query_latest_firmware(111, silent_on_empty=True)
            self.assertIsNotNone(res)
            self.assertEqual(res.get("URI"), "https://example.com/fw.hfw2")
            self.assertEqual(len(calls), 2, "Expected retry with fallback context")

    def test_query_latest_remote_firmware_reports_real_error(self):
        """When network or SSL fails, query_latest_remote_firmware reports the real failure instead of 'no firmware'."""
        with patch("urllib.request.urlopen", side_effect=urllib.error.URLError("Connection refused")):
            stderr = io.StringIO()
            with patch("sys.stderr", stderr):
                res, skin = fw.query_latest_remote_firmware(silent_on_empty=False)
            self.assertIsNone(res)
            out = stderr.getvalue()
            self.assertIn("Error connecting to Logitech update service", out)
            self.assertNotIn("Logitech's update service returned no firmware", out)

    def test_query_latest_remote_firmware_reports_cert_error_advice(self):
        """When SSL cert error occurs, advice to run install-certs is printed."""
        with patch("urllib.request.urlopen", side_effect=ssl.SSLCertVerificationError("certificate verify failed")):
            with patch.object(fw, "is_cert_error", return_value=True):
                # Also make fallback fail
                stderr = io.StringIO()
                with patch("sys.stderr", stderr):
                    res, skin = fw.query_latest_remote_firmware(silent_on_empty=False)
                self.assertIsNone(res)
                out = stderr.getvalue()
                self.assertIn("install-certs", out)


if __name__ == "__main__":
    unittest.main()
