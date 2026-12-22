#!/usr/bin/env python3
"""tools/harmony_firmware.py: certificate checks towards Logitech's update service and download host.

A firmware image and its MD5 values come over these connections, so every SSL context the tool
hands to urlopen must keep CERT_REQUIRED and the host name check, also on a retry. The tests
record the contexts with urllib.request.urlopen replaced; no test opens a network connection
(a guard fails the test if one tries).
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import os
import pathlib
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import types
import unittest
import urllib.error
from unittest.mock import patch

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR))

from tools import harmony_firmware as fw  # noqa: E402

BUNDLED_CA = REPO_DIR / "payload" / "config" / "cacert.pem"
SUS_BODY = b'{"GetLatestImageUpdateResult": {"URI": "https://example.invalid/fw.hfw2", "Id": "4.15.600"}}'


def local_issuer_error() -> urllib.error.URLError:
    """What urlopen raises on a Python without root certificates (python.org macOS build)."""
    return urllib.error.URLError(ssl.SSLCertVerificationError(
        1, "[SSL: CERTIFICATE_VERIFY_FAILED] certificate verify failed: "
           "unable to get local issuer certificate (_ssl.c:1035)"))


class FakeResponse:
    def __init__(self, body: bytes):
        self._body = io.BytesIO(body)
        self.headers = {"Content-Length": str(len(body))}
        self.status = 200

    def read(self, n: int = -1) -> bytes:
        return self._body.read(n)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return False


class Urlopen:
    """Stand-in for urllib.request.urlopen: records each context, fails the first calls."""

    def __init__(self, body: bytes = SUS_BODY, fail_first: int = 0, error=local_issuer_error):
        self.body = body
        self.fail_first = fail_first
        self.error = error
        self.contexts: list[ssl.SSLContext] = []

    def __call__(self, req, timeout=None, context=None):
        self.contexts.append(context)
        if len(self.contexts) <= self.fail_first:
            raise self.error()
        return FakeResponse(self.body)


def ca_set(ctx: ssl.SSLContext) -> set[bytes]:
    return set(ctx.get_ca_certs(binary_form=True))


def bundled_ca_set() -> set[bytes]:
    return ca_set(ssl.create_default_context(cafile=str(BUNDLED_CA)))


def no_network(*args, **kwargs):
    raise AssertionError("test tried to open a network connection")


class FirmwareCertificates(unittest.TestCase):
    def setUp(self):
        for target in ("socket.create_connection", "socket.socket.connect"):
            guard = patch(target, side_effect=no_network)
            guard.start()
            self.addCleanup(guard.stop)
        # The machine may or may not have certifi; tests that need it install a fake one
        hide = patch.dict(sys.modules, {"certifi": None})
        hide.start()
        self.addCleanup(hide.stop)
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        # A run remembers an update service it could not reach: each test starts without that
        forget = patch.object(fw, "_service_unreachable", None)
        forget.start()
        self.addCleanup(forget.stop)

    def assert_verified(self, ctx: ssl.SSLContext):
        self.assertIsInstance(ctx, ssl.SSLContext)
        self.assertEqual(ctx.verify_mode, ssl.CERT_REQUIRED)
        self.assertTrue(ctx.check_hostname)

    def call_quiet(self, func, *args, **kwargs):
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            result = func(*args, **kwargs)
        return result, err.getvalue()

    def test_is_cert_error(self):
        self.assertTrue(fw.is_cert_error(ssl.SSLCertVerificationError("certificate verify failed")))
        self.assertTrue(fw.is_cert_error(ssl.SSLError("CERTIFICATE_VERIFY_FAILED: unable to get local issuer")))
        self.assertTrue(fw.is_cert_error(local_issuer_error()))
        self.assertTrue(fw.is_cert_error(urllib.error.URLError("certificate verify failed")))
        http_err = urllib.error.HTTPError("http://x", 404, "Not Found", {}, io.BytesIO(b""))
        self.assertFalse(fw.is_cert_error(http_err))
        http_err.close()
        self.assertFalse(fw.is_cert_error(TimeoutError("timed out")))
        self.assertFalse(fw.is_cert_error(urllib.error.URLError(ConnectionRefusedError(111, "refused"))))

    def test_bundled_ca_file(self):
        self.assertTrue(BUNDLED_CA.is_file())
        count = BUNDLED_CA.read_text().count("-----BEGIN CERTIFICATE-----")
        self.assertGreater(count, 0)
        self.assertEqual(len(bundled_ca_set()), count)

    def test_query_context_verified(self):
        opener = Urlopen()
        with patch("urllib.request.urlopen", side_effect=opener):
            res, _ = self.call_quiet(fw.query_latest_firmware, 111)
        self.assertEqual(res["Id"], "4.15.600")
        self.assertEqual(len(opener.contexts), 1)
        self.assert_verified(opener.contexts[0])

    def test_query_retry_verified_with_bundled_roots(self):
        opener = Urlopen(fail_first=1)
        with patch("urllib.request.urlopen", side_effect=opener):
            res, _ = self.call_quiet(fw.query_latest_firmware, 111)
        self.assertEqual(res["Id"], "4.15.600")
        self.assertEqual(len(opener.contexts), 2)
        for ctx in opener.contexts:
            self.assert_verified(ctx)
        self.assertEqual(ca_set(opener.contexts[-1]), bundled_ca_set())

    def test_download_retry_verified_with_bundled_roots(self):
        dest = pathlib.Path(self.tmp.name) / "fw.hfw2"
        opener = Urlopen(body=b"firmware", fail_first=1)
        with patch("urllib.request.urlopen", side_effect=opener):
            ok, _ = self.call_quiet(fw.download_file, "https://example.invalid/fw.hfw2", dest)
        self.assertTrue(ok)
        self.assertEqual(dest.read_bytes(), b"firmware")
        self.assertEqual(len(opener.contexts), 2)
        for ctx in opener.contexts:
            self.assert_verified(ctx)
        self.assertEqual(ca_set(opener.contexts[-1]), bundled_ca_set())

    def test_no_retry_on_other_errors(self):
        dest = pathlib.Path(self.tmp.name) / "fw.hfw2"
        opener = Urlopen(fail_first=9, error=lambda: urllib.error.URLError(TimeoutError("timed out")))
        with patch("urllib.request.urlopen", side_effect=opener):
            ok, _ = self.call_quiet(fw.download_file, "https://example.invalid/fw.hfw2", dest)
            res, _ = self.call_quiet(fw.query_latest_firmware, 111)
        self.assertFalse(ok)
        self.assertFalse(dest.exists())
        self.assertIsNone(res)
        self.assertEqual(len(opener.contexts), 2, "one try each, no retry for a timeout")

    def test_download_fails_when_every_source_fails(self):
        dest = pathlib.Path(self.tmp.name) / "fw.hfw2"
        opener = Urlopen(fail_first=99)
        with patch("urllib.request.urlopen", side_effect=opener):
            ok, err = self.call_quiet(fw.download_file, "https://example.invalid/fw.hfw2", dest)
        self.assertFalse(ok)
        self.assertFalse(dest.exists())
        self.assertIn("certificate verify failed", err)
        for ctx in opener.contexts:
            self.assert_verified(ctx)

    def load_release_copy(self, bundle: str) -> object:
        """The tool as the release bundles ship it: tools/harmony_firmware.py, CA file in config/."""
        root = pathlib.Path(self.tmp.name) / bundle
        (root / "tools").mkdir(parents=True)
        (root / "config").mkdir()
        for name in ("harmony_firmware.py", "harmony_hid.py"):
            shutil.copy(REPO_DIR / "tools" / name, root / "tools" / name)
        shutil.copy(BUNDLED_CA, root / "config" / "cacert.pem")
        spec = importlib.util.spec_from_file_location(f"harmony_firmware_{bundle}", root / "tools" / "harmony_firmware.py")
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        self.assertEqual(mod.REPO_DIR, root)
        return mod

    def test_release_bundle_retry_uses_config_cacert(self):
        mod = self.load_release_copy("harmony-hub-v3.1.1")
        opener = Urlopen(fail_first=1)
        with patch("urllib.request.urlopen", side_effect=opener):
            res, _ = self.call_quiet(mod.query_latest_firmware, 111)
        self.assertIsNotNone(res, "no retry in the release layout")
        self.assertEqual(len(opener.contexts), 2)
        self.assert_verified(opener.contexts[-1])
        self.assertEqual(ca_set(opener.contexts[-1]), bundled_ca_set())

        dest = pathlib.Path(self.tmp.name) / "fw.hfw2"
        opener = Urlopen(body=b"firmware", fail_first=1)
        with patch("urllib.request.urlopen", side_effect=opener):
            ok, _ = self.call_quiet(mod.download_file, "https://example.invalid/fw.hfw2", dest)
        self.assertTrue(ok)
        self.assertEqual(ca_set(opener.contexts[-1]), bundled_ca_set())

    def test_release_bundles_ship_the_ca_file(self):
        text = (REPO_DIR / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
        for staging in ("staging_hub", "staging_remote"):
            with self.subTest(staging=staging):
                self.assertRegex(text, rf"cp -[rf]+ payload/config/(\*|cacert\.pem) {staging}/config/")

    @contextlib.contextmanager
    def macos_without_roots(self):
        """A python.org macOS build before 'Install Certificates.command' ran: no CA file or folder.
        Records subprocess.run and os.symlink instead of running them."""
        paths = type(ssl.get_default_verify_paths())(
            None, None, "SSL_CERT_FILE", "/nonexistent/etc/openssl/cert.pem", "SSL_CERT_DIR", "/nonexistent/etc/openssl/certs")
        self.runs: list[tuple[list, dict]] = []
        self.symlinks: list[tuple] = []

        def fake_run(cmd, *args, **kwargs):
            self.runs.append((cmd, kwargs))
            return subprocess.CompletedProcess(cmd, getattr(self, "run_rc", 1), "", "")

        with patch.object(sys, "platform", "darwin"), \
                patch("ssl.get_default_verify_paths", return_value=paths), \
                patch("subprocess.run", side_effect=fake_run), \
                patch("os.symlink", side_effect=lambda *a: self.symlinks.append(a)):
            yield

    def test_queries_and_downloads_never_install(self):
        dest = pathlib.Path(self.tmp.name) / "fw.hfw2"
        with self.macos_without_roots():
            opener = Urlopen(fail_first=99)
            with patch("urllib.request.urlopen", side_effect=opener):
                # What the status query of tools/usb_state.py runs
                (res, _skin), err = self.call_quiet(fw.query_latest_remote_firmware, silent_on_empty=True)
                self.call_quiet(fw.query_latest_firmware, 111)
                self.call_quiet(fw.download_file, "https://example.invalid/fw.hfw2", dest)
                self.call_quiet(fw.get_ssl_context)
        self.assertIsNone(res)
        self.assertEqual(err, "", "the silent status query printed something")
        self.assertEqual(self.runs, [], "a query or download ran an installer")
        self.assertEqual(self.symlinks, [])
        self.assertGreater(len(opener.contexts), 0)
        for ctx in opener.contexts:
            self.assert_verified(ctx)

    def test_install_runs_have_a_timeout(self):
        script_dir = pathlib.Path(self.tmp.name) / "Python 3.13" / "bin"
        script_dir.mkdir(parents=True)
        (script_dir / "Install Certificates.command").write_text("exit 1\n")
        with self.macos_without_roots(), patch.object(sys, "executable", str(script_dir / "python3")):
            self.call_quiet(fw.install_python_certificates, verbose=True)
        commands = [" ".join(map(str, cmd)) for cmd, _ in self.runs]
        self.assertEqual(len(self.runs), 2, commands)
        self.assertIn("Install Certificates.command", commands[0])
        self.assertIn("-m pip install --upgrade certifi", commands[1])
        for cmd, kwargs in self.runs:
            timeout = kwargs.get("timeout")
            self.assertIsNotNone(timeout, f"no timeout: {cmd}")
            self.assertGreater(timeout, 0)

    @contextlib.contextmanager
    def system_and_certifi_stores(self):
        """System store = SSL_CERT_FILE with two of the bundled roots (no CA folder), certifi = a
        fake package whose file holds a third one. Yields the three expected CA sets."""
        pems = re.findall(r"-----BEGIN CERTIFICATE-----.+?-----END CERTIFICATE-----\n",
                          BUNDLED_CA.read_text(), re.S)
        base = pathlib.Path(self.tmp.name)
        (base / "system.pem").write_text("".join(pems[:2]))
        (base / "certifi.pem").write_text(pems[2])
        (base / "no-ca-dir").mkdir()
        certifi = types.ModuleType("certifi")
        certifi.where = lambda: str(base / "certifi.pem")
        with patch.dict(os.environ, {"SSL_CERT_FILE": str(base / "system.pem"),
                                     "SSL_CERT_DIR": str(base / "no-ca-dir")}), \
                patch.dict(sys.modules, {"certifi": certifi}):
            system = ca_set(ssl.create_default_context())
            yield system, ca_set(ssl.create_default_context(cafile=str(base / "certifi.pem"))), bundled_ca_set()
        self.assertEqual(len(system), 2)

    def test_system_store_first_also_with_certifi(self):
        with self.system_and_certifi_stores() as (system, _certifi, _bundled):
            opener = Urlopen()
            with patch("urllib.request.urlopen", side_effect=opener):
                res, _ = self.call_quiet(fw.query_latest_firmware, 111)
        self.assertIsNotNone(res)
        self.assertEqual(len(opener.contexts), 1)
        self.assert_verified(opener.contexts[0])
        self.assertEqual(ca_set(opener.contexts[0]), system, "certifi was used before the system store")

    def test_retry_order_system_certifi_bundled(self):
        dest = pathlib.Path(self.tmp.name) / "fw.hfw2"
        with self.system_and_certifi_stores() as expected:
            for name, call in (("query", lambda: fw.query_latest_firmware(111)),
                               ("download", lambda: fw.download_file("https://example.invalid/fw.hfw2", dest))):
                with self.subTest(name):
                    opener = Urlopen(fail_first=99)
                    with patch("urllib.request.urlopen", side_effect=opener):
                        self.call_quiet(call)
                    self.assertEqual([ca_set(c) for c in opener.contexts], list(expected))
                    for ctx in opener.contexts:
                        self.assert_verified(ctx)
            opener = Urlopen(fail_first=1)
            with patch("urllib.request.urlopen", side_effect=opener):
                res, _ = self.call_quiet(fw.query_latest_firmware, 111)
            self.assertIsNotNone(res)
            self.assertEqual([ca_set(c) for c in opener.contexts], list(expected[:2]),
                             "a certificate error on the system store retries with certifi")

    def run_main(self, *argv: str) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with patch.object(sys, "argv", ["harmony_firmware.py", *argv]), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                fw.main()
                code = 0
            except SystemExit as e:
                code = e.code or 0
        return code, out.getvalue(), err.getvalue()

    def test_check_certs_names_the_source(self):
        http_404 = lambda: urllib.error.HTTPError("https://sus.dhg.myharmony.com", 404, "Not Found", {}, io.BytesIO(b""))
        cases = [("system", Urlopen()), ("system", Urlopen(fail_first=1, error=http_404)),
                 ("bundled", Urlopen(fail_first=1)), (None, Urlopen(fail_first=99))]
        for want, opener in cases:
            with self.subTest(want=want), patch("urllib.request.urlopen", side_effect=opener):
                ok, msg, source = fw.check_python_certificates()
                self.assertEqual(source, want, msg)
                self.assertEqual(ok, want is not None)
                for ctx in opener.contexts:
                    self.assert_verified(ctx)
        with self.system_and_certifi_stores(), patch("urllib.request.urlopen", side_effect=Urlopen(fail_first=1)):
            self.assertEqual(fw.check_python_certificates()[2], "certifi")
        with patch("urllib.request.urlopen", side_effect=Urlopen(fail_first=1)):
            code, out, _err = self.run_main("check-certs")
        self.assertEqual(code, 0)
        self.assertIn("PASS (verified with the bundled CA file", out)
        self.assertIn("the system CA store failed", out)

    def test_install_certs_nothing_to_do_when_the_check_passes(self):
        runs = []
        with patch("urllib.request.urlopen", side_effect=Urlopen()), \
                patch("subprocess.run", side_effect=lambda cmd, *a, **k: runs.append(cmd)):
            code, out, err = self.run_main("install-certs")
        self.assertEqual(code, 0, err)
        self.assertIn("Nothing to do", out)
        self.assertEqual(runs, [], "install-certs ran an installer although the check passes")

    def test_install_skips_pip_after_the_macos_script(self):
        script_dir = pathlib.Path(self.tmp.name) / "Python 3.13"
        script_dir.mkdir()
        (script_dir / "Install Certificates.command").write_text("exit 0\n")
        self.run_rc = 0
        with self.macos_without_roots(), patch.object(sys, "executable", str(script_dir / "python3")):
            ok, _ = self.call_quiet(fw.install_python_certificates, verbose=True)
        self.assertTrue(ok)
        self.assertEqual(len(self.runs), 1, [cmd for cmd, _ in self.runs])
        self.assertIn("Install Certificates.command", " ".join(self.runs[0][0]))

    def test_install_tip_only_without_root_certificates(self):
        expired = lambda: urllib.error.URLError(ssl.SSLCertVerificationError(
            1, "[SSL: CERTIFICATE_VERIFY_FAILED] certificate verify failed: certificate has expired (_ssl.c:1035)"))
        dest = pathlib.Path(self.tmp.name) / "fw.hfw2"
        with patch.object(sys, "platform", "darwin"), patch("urllib.request.urlopen", side_effect=Urlopen(fail_first=99)):
            _, err = self.call_quiet(fw.download_file, "https://example.invalid/fw.hfw2", dest)
            self.assertIn("Run 'python3 tools/harmony_firmware.py install-certs'", err)
            (_res, _skin), err = self.call_quiet(fw.query_latest_remote_firmware)
            self.assertIn("Run 'python3 tools/harmony_firmware.py install-certs'", err)
        # On Windows the command is "python" (patched only around the message: ssl reads sys.platform)
        with patch.object(sys, "platform", "win32"):
            _, err = self.call_quiet(fw.print_cert_tip, local_issuer_error())
        self.assertIn("Run 'python tools/harmony_firmware.py install-certs'", err)
        with patch("urllib.request.urlopen", side_effect=Urlopen(fail_first=99, error=expired)):
            _, err = self.call_quiet(fw.download_file, "https://example.invalid/fw.hfw2", dest)
            self.assertIn("certificate has expired", err)
            self.assertNotIn("install-certs", err)
            (_res, _skin), err = self.call_quiet(fw.query_latest_remote_firmware)
            self.assertIn("SSL certificate error", err)
            self.assertNotIn("install-certs", err)
            code, _out, err = self.run_main("check-certs")
            self.assertEqual(code, 1)
            self.assertIn("FAIL", err)
            self.assertNotIn("install-certs", err)
        with patch("urllib.request.urlopen", side_effect=Urlopen(fail_first=99)):
            code, _out, err = self.run_main("check-certs")
        self.assertEqual(code, 1)
        self.assertIn("install-certs", err)

    def test_remote_query_names_the_kind_of_error(self):
        http_500 = lambda: urllib.error.HTTPError("https://x", 500, "Internal Server Error", {}, io.BytesIO(b""))
        cases = [(Urlopen(fail_first=99, error=http_500), "answered HTTP 500"),
                 (Urlopen(body=b"<html>maintenance</html>"), "Unexpected answer"),
                 (Urlopen(fail_first=99, error=lambda: urllib.error.URLError(TimeoutError("timed out"))),
                  "Error connecting")]
        for opener, want in cases:
            with self.subTest(want=want), patch("urllib.request.urlopen", side_effect=opener):
                (res, _skin), err = self.call_quiet(fw.query_latest_remote_firmware)
                self.assertIsNone(res)
                self.assertIn(want, err)
                if want != "Error connecting":
                    self.assertNotIn("Error connecting", err)

    def test_setup_remote_reports_a_failed_firmware_query(self):
        """Skin 111 has no skin fallback, so the silent query used to skip the check without a word."""
        spec = importlib.util.spec_from_file_location("setup_remote_cert_test", REPO_DIR / "remote" / "setup_remote.py")
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        out = io.StringIO()
        with patch("tools.harmony_hid.HarmonyHid.open", return_value=True), \
                patch("tools.harmony_hid.HarmonyHid.close"), \
                patch.object(mod, "require_firmware_or_exit", return_value=("4.15.260", 111)), \
                patch.object(mod, "build_payload", side_effect=RuntimeError("stop after the firmware check")), \
                patch.object(mod.time, "sleep"), \
                patch("urllib.request.urlopen", side_effect=Urlopen(fail_first=99)), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            self.assertFalse(mod.step1_enable_usb_debug("ssh-ed25519 AAAAtest test"))
        text = out.getvalue()
        self.assertIn("SSL certificate error", text)
        self.assertIn("install-certs", text)
        self.assertIn("Firmware update check failed", text)

    def test_usb_state_reports_a_failed_firmware_query(self):
        from tools import usb_state
        with patch.object(usb_state, "probe_tcp", return_value=False), \
                patch("tools.harmony_hid.HarmonyHid.open", return_value=True), \
                patch("tools.harmony_hid.HarmonyHid.close"), \
                patch("tools.harmony_hid.HarmonyHid.get_sysinfo", return_value={"fw_ver": "4.15.260", "skin": "111"}), \
                patch("urllib.request.urlopen", side_effect=Urlopen(fail_first=99)):
            state, err = self.call_quiet(usb_state.detect_remote_usb_state, check_firmware=True)
        self.assertEqual(err, "")
        self.assertEqual((state.fw_latest, state.fw_up_to_date), ("4.15.330", False))  # from the table
        self.assertIn("certificate verify failed", self.banner_details(state))

    def test_usb_state_banner_shows_the_failed_check_of_an_unlisted_skin(self):
        """No newest version is known, so there is no status line: the reason is all the user gets."""
        from tools import usb_state
        opener = Urlopen(fail_first=99, error=lambda: urllib.error.URLError(TimeoutError("timed out")))
        with patch.object(usb_state, "probe_tcp", return_value=False), \
                patch("tools.harmony_hid.HarmonyHid.open", return_value=True), \
                patch("tools.harmony_hid.HarmonyHid.close"), \
                patch("tools.harmony_hid.HarmonyHid.get_sysinfo", return_value={"fw_ver": "4.15.260", "skin": "98"}), \
                patch("urllib.request.urlopen", side_effect=opener):
            state, _err = self.call_quiet(usb_state.detect_remote_usb_state, check_firmware=True)
        self.assertFalse(state.fw_latest)
        self.assertIn("could not be reached", self.banner_details(state))

    def banner_details(self, state):
        """The text of the one Details line of the start banner."""
        from tools import usb_state
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            usb_state.print_usb_state_banner(state)
        details = [line for line in out.getvalue().splitlines() if line.startswith(" Details:")]
        self.assertEqual(len(details), 1, out.getvalue())
        return details[0]

    def load_setup_remote(self):
        spec = importlib.util.spec_from_file_location("setup_remote_cert_test", REPO_DIR / "remote" / "setup_remote.py")
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod

    def run_step1(self, mod, firmware, opener, answer=None):
        """step1_enable_usb_debug up to the payload build; returns (result, output, built, asked).

        answer None: no terminal; EOFError: the terminal closes at the prompt. result is "exit"
        when the step stopped the tool."""
        out = io.StringIO()
        built = []
        asked = []

        def stop(*_args):
            built.append(True)
            raise RuntimeError("stop after the firmware check")

        def ask(prompt=""):
            asked.append(prompt)
            if answer is EOFError:
                raise EOFError
            return answer

        with patch("tools.harmony_hid.HarmonyHid.open", return_value=True), \
                patch("tools.harmony_hid.HarmonyHid.close"), \
                patch.object(mod, "require_firmware_or_exit", return_value=firmware), \
                patch.object(mod, "build_payload", side_effect=stop), \
                patch.object(mod.time, "sleep"), \
                patch("urllib.request.urlopen", side_effect=opener), \
                patch("sys.stdin", types.SimpleNamespace(isatty=lambda: answer is not None)), \
                patch("builtins.input", side_effect=ask), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            try:
                result = mod.step1_enable_usb_debug("ssh-ed25519 AAAAtest test")
            except SystemExit as e:
                self.assertEqual(e.code, 1)
                result = "exit"
        return result, out.getvalue(), bool(built), asked

    def test_known_latest_firmware(self):
        self.assertEqual(fw.known_latest_firmware(97, "4.15.600"), "4.15.600")
        self.assertEqual(fw.known_latest_firmware(106, "4.15.600"), "4.15.600")
        self.assertEqual(fw.known_latest_firmware(115, "10.0.230"), "10.0.230")
        self.assertEqual(fw.known_latest_firmware(116, "10.0.215"), "10.0.215")
        # every skin the 4.15.330 remote bundle lists as an intended device
        for skin in (99, 100, 102, 105, 108, 111, 112):
            self.assertEqual(fw.known_latest_firmware(skin, "4.15.330 "), "4.15.330")
        self.assertIsNone(fw.known_latest_firmware(97, "4.15.330"))
        self.assertIsNone(fw.known_latest_firmware(111, "4.15.260"))
        self.assertIsNone(fw.known_latest_firmware(98, "4.15.330"))
        self.assertIsNone(fw.known_latest_firmware(None, "4.15.330"))
        self.assertIsNone(fw.known_latest_firmware(111, None))

    def test_unreachable_service_is_asked_once(self):
        """Each query used to wait for its own timeout: with 6 queries, minutes (issue #428)."""
        timeout = lambda: urllib.error.URLError(TimeoutError("timed out"))
        opener = Urlopen(fail_first=99, error=timeout)
        with patch("urllib.request.urlopen", side_effect=opener):
            errors: list = []
            self.call_quiet(fw.query_latest_firmware, 100, silent_on_empty=True, record_error=errors)
            (res, _skin), err = self.call_quiet(fw.query_latest_remote_firmware, record_error=errors)
        self.assertIsNone(res)
        self.assertEqual(len(opener.contexts), 1, "one connection attempt, then the remembered error")
        self.assertTrue(errors and all(fw.is_unreachable_error(e) for e in errors))
        self.assertIn("Error connecting", err)

    def test_http_and_certificate_errors_are_not_unreachable(self):
        http_500 = urllib.error.HTTPError("https://x", 500, "Internal Server Error", {}, io.BytesIO(b""))
        self.assertFalse(fw.is_unreachable_error(http_500))
        self.assertFalse(fw.is_unreachable_error(local_issuer_error()))
        self.assertTrue(fw.is_unreachable_error(urllib.error.URLError(TimeoutError("timed out"))))
        self.assertTrue(fw.is_unreachable_error(TimeoutError("timed out")))
        self.assertTrue(fw.is_unreachable_error(urllib.error.URLError(ConnectionRefusedError(111, "refused"))))
        opener = Urlopen(fail_first=99)
        with patch("urllib.request.urlopen", side_effect=opener):
            self.call_quiet(fw.query_latest_firmware, 111, silent_on_empty=True)
        self.assertIsNone(fw.service_unreachable())

    def test_usb_state_skips_the_query_for_the_latest_firmware(self):
        from tools import usb_state
        with patch.object(usb_state, "probe_tcp", return_value=False), \
                patch("tools.harmony_hid.HarmonyHid.open", return_value=True), \
                patch("tools.harmony_hid.HarmonyHid.close"), \
                patch("tools.harmony_hid.HarmonyHid.get_sysinfo", return_value={"fw_ver": "4.15.330", "skin": "100"}), \
                patch("urllib.request.urlopen", side_effect=AssertionError("asked the update service")):
            state, err = self.call_quiet(usb_state.detect_remote_usb_state, check_firmware=True)
        self.assertEqual(err, "")
        self.assertEqual(state.fw_latest, "4.15.330")
        self.assertTrue(state.fw_up_to_date)
        self.assertIsNone(state.error_details)

    def test_usb_state_reports_an_unreachable_service(self):
        from tools import usb_state
        opener = Urlopen(fail_first=99, error=lambda: urllib.error.URLError(TimeoutError("timed out")))
        with patch.object(usb_state, "probe_tcp", return_value=False), \
                patch("tools.harmony_hid.HarmonyHid.open", return_value=True), \
                patch("tools.harmony_hid.HarmonyHid.close"), \
                patch("tools.harmony_hid.HarmonyHid.get_sysinfo", return_value={"fw_ver": "4.15.260", "skin": "100"}), \
                patch("urllib.request.urlopen", side_effect=opener):
            state, err = self.call_quiet(usb_state.detect_remote_usb_state, check_firmware=True)
        self.assertEqual(len(opener.contexts), 1)
        # the newest firmware is known without the service
        self.assertEqual((state.fw_latest, state.fw_up_to_date), ("4.15.330", False))
        self.assertIn("could not be reached", state.error_details or "")
        self.assertIn("newest official firmware 4.15.330", state.error_details or "")
        details = self.banner_details(state)
        self.assertIn("could not be reached", details)
        self.assertIn("newest official firmware 4.15.330", details)

    def test_setup_remote_skips_the_query_for_the_latest_firmware(self):
        mod = self.load_setup_remote()
        result, text, built, asked = self.run_step1(mod, ("4.15.330", 100), AssertionError("asked the update service"))
        self.assertFalse(result)
        self.assertTrue(built, "went on to the payload")
        self.assertEqual(asked, [])
        self.assertIn("latest official firmware (4.15.330)", text)

    def test_setup_remote_asks_to_go_on_when_the_service_does_not_answer(self):
        timeout = lambda: urllib.error.URLError(TimeoutError("timed out"))
        for answer, goes_on in (("", True), ("y", True), ("n", False), (None, True), (EOFError, True)):
            with self.subTest(answer=answer):
                fw._service_unreachable = None
                mod = self.load_setup_remote()
                opener = Urlopen(fail_first=99, error=timeout)
                result, text, built, asked = self.run_step1(mod, ("4.15.260", 100), opener, answer)
                self.assertEqual(result, False if goes_on else "exit")
                self.assertEqual(built, goes_on)
                self.assertEqual(len(asked), 0 if answer is None else 1)
                self.assertEqual(len(opener.contexts), 1, "no fallback query after a timeout")
                self.assertIn("could not be reached (<urlopen error timed out>)", text)
                # the version check still works without the service
                self.assertIn("This remote runs 4.15.260; the newest official firmware is 4.15.330", text)
                self.assertNotIn("No firmware listed", text)
                if not goes_on:
                    self.assertIn("Stopped before any change to the remote", text)

    def test_unknown_newest_firmware_says_the_check_is_not_possible(self):
        err = urllib.error.URLError(TimeoutError("timed out"))
        with patch("sys.stdin", None):
            ok, text = self.call_quiet(fw.confirm_continue_without_check, err, "remote",
                                       current="4.15.260", skin_id=98)
        self.assertTrue(ok)
        self.assertIn("not possible now", text)
        self.assertNotIn("newest official firmware is", text)

    def test_remembered_error_is_printed_unless_silent(self):
        """harmony_firmware.py check: a later skin must not read as "Logitech has no firmware"."""
        opener = Urlopen(fail_first=99, error=lambda: urllib.error.URLError(TimeoutError("timed out")))
        with patch("urllib.request.urlopen", side_effect=opener):
            _, first = self.call_quiet(fw.query_latest_firmware, 97)
            _, second = self.call_quiet(fw.query_latest_firmware, 111)
            _, silent = self.call_quiet(fw.query_latest_firmware, 112, silent_on_empty=True)
        self.assertEqual(len(opener.contexts), 1)
        self.assertIn("Error querying skin 97: <urlopen error timed out>", first)
        self.assertIn("Error querying skin 111: <urlopen error timed out>", second)
        self.assertEqual(silent, "")

    def test_usb_state_reads_the_version_without_the_query(self):
        """--skip-fw-check skips only the service query: the banner still shows skin and version."""
        from tools import usb_state
        for version, status in (("4.15.330", "[+] Up to date"), ("4.15.260", "[!] OUTDATED (Latest: 4.15.330)")):
            with self.subTest(version=version), \
                    patch.object(usb_state, "probe_tcp", return_value=False), \
                    patch("tools.harmony_hid.HarmonyHid.open", return_value=True), \
                    patch("tools.harmony_hid.HarmonyHid.close"), \
                    patch("tools.harmony_hid.HarmonyHid.get_sysinfo",
                          return_value={"fw_ver": version, "skin": "100"}), \
                    patch("urllib.request.urlopen", side_effect=AssertionError("asked the update service")):
                state, err = self.call_quiet(usb_state.detect_remote_usb_state, check_firmware=True,
                                             query_service=False)
                self.assertEqual(err, "")
                self.assertEqual((state.fw_version, state.fw_skin, state.fw_latest), (version, 100, "4.15.330"))
                self.assertIsNone(state.error_details)
                out = io.StringIO()
                with contextlib.redirect_stdout(out):
                    usb_state.print_usb_state_banner(state)
                self.assertIn("Harmony Ultimate Remote (2013) (ID: 100)", out.getvalue())
                self.assertIn(f"Firmware Version: {version}", out.getvalue())
                self.assertNotIn("NOT RETRIEVED", out.getvalue())
                self.assertIn(f"Firmware Status:  {status}", out.getvalue())
                self.assertNotIn("Details:", out.getvalue())

    def test_usb_state_unlisted_skin_has_no_status_without_the_query(self):
        from tools import usb_state
        with patch.object(usb_state, "probe_tcp", return_value=False), \
                patch("tools.harmony_hid.HarmonyHid.open", return_value=True), \
                patch("tools.harmony_hid.HarmonyHid.close"), \
                patch("tools.harmony_hid.HarmonyHid.get_sysinfo", return_value={"fw_ver": "4.15.260", "skin": "98"}), \
                patch("urllib.request.urlopen", side_effect=AssertionError("asked the update service")):
            state, _ = self.call_quiet(usb_state.detect_remote_usb_state, check_firmware=True, query_service=False)
        self.assertEqual((state.fw_version, state.fw_latest), ("4.15.260", None))

    def test_setup_remote_fallback_timeout_prints_the_error_once(self):
        """Own skin answers empty, the skin 111 fallback then times out: it prints the error itself."""
        class EmptyThenTimeout(Urlopen):
            def __call__(self, req, timeout=None, context=None):
                self.contexts.append(context)
                if len(self.contexts) == 1:
                    return FakeResponse(b"")
                raise urllib.error.URLError(TimeoutError("timed out"))

        mod = self.load_setup_remote()
        opener = EmptyThenTimeout()
        result, text, built, asked = self.run_step1(mod, ("4.15.260", 100), opener, "")
        self.assertTrue(built)
        self.assertEqual(len(opener.contexts), 2)
        self.assertIn("checking skin 111", text)
        self.assertEqual(text.count("timed out"), 1, text)
        self.assertIn("This remote runs 4.15.260; the newest official firmware is 4.15.330", text)

    def test_setup_remote_skip_fw_check_keeps_the_banner_version(self):
        mod = self.load_setup_remote()
        calls = []

        def detect(**kwargs):
            calls.append(kwargs)
            raise RuntimeError("stop after the banner state")

        for args, query in (([], True), (["--skip-fw-check"], False)):
            calls.clear()
            with self.subTest(args=args), \
                    patch.object(sys, "argv", ["setup_remote.py", "--check-usb", *args]), \
                    patch.object(mod, "detect_remote_usb_state", detect), \
                    self.assertRaises(RuntimeError):
                mod.main()
            self.assertEqual(calls, [{"check_firmware": True, "query_service": query}])

    def test_remote_query_reports_connection_error(self):
        opener = Urlopen(fail_first=99, error=lambda: urllib.error.URLError("Connection refused"))
        with patch("urllib.request.urlopen", side_effect=opener):
            (res, _skin), err = self.call_quiet(fw.query_latest_remote_firmware, silent_on_empty=False)
        self.assertIsNone(res)
        self.assertIn("Error connecting to Logitech update service", err)
        self.assertNotIn("returned no firmware", err)

    def test_remote_query_reports_certificate_error(self):
        opener = Urlopen(fail_first=99)
        with patch("urllib.request.urlopen", side_effect=opener):
            (res, _skin), err = self.call_quiet(fw.query_latest_remote_firmware, silent_on_empty=False)
        self.assertIsNone(res)
        self.assertIn("certificate", err)
        self.assertIn("install-certs", err)
        self.assertNotIn("returned no firmware", err)
        for ctx in opener.contexts:
            self.assert_verified(ctx)


if __name__ == "__main__":
    unittest.main(verbosity=2)
