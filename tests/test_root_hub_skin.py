#!/usr/bin/env python3
"""tools/root_hub_usb.py: the Hub's skin id is read as it reports it, and the firmware check
asks for that skin first.

The Hub reports its skin in /sys/sysinfo in hex ("0x6A" on the Creemore Hub). A plain int()
refused it, so every Hub was checked as skin 97, although the update service has a separate
image for skin 106. No USB or network: the update service is a fake.
"""

from __future__ import annotations

import contextlib
import io
import pathlib
import sys
import unittest
from unittest.mock import patch

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import root_hub_usb  # noqa: E402


class FakeService:
    """query_latest_firmware stand-in: answers only for the skins it lists."""

    def __init__(self, *skins: int):
        self.skins = skins
        self.calls: list[int] = []

    def __call__(self, skin: int, silent_on_empty: bool = False):
        self.calls.append(skin)
        if skin in self.skins:
            return {"Id": "4.15.600", "URI": f"https://example.invalid/{skin}.hfw2"}
        return None


class ParseSkinTest(unittest.TestCase):
    def test_hex_as_the_hub_reports_it(self):
        self.assertEqual(root_hub_usb.parse_skin_id("0x6A"), 106)
        self.assertEqual(root_hub_usb.parse_skin_id("0x6a"), 106)
        self.assertEqual(root_hub_usb.parse_skin_id(" 0X61 "), 97)

    def test_decimal(self):
        self.assertEqual(root_hub_usb.parse_skin_id("106"), 106)
        self.assertEqual(root_hub_usb.parse_skin_id(97), 97)

    def test_missing_or_unreadable(self):
        for value in (None, "", "  ", "skin", "0x", "6A"):
            with self.subTest(value=value):
                self.assertIsNone(root_hub_usb.parse_skin_id(value))


class LatestFirmwareTest(unittest.TestCase):
    def run_quiet(self, *args):
        with contextlib.redirect_stdout(io.StringIO()):
            return root_hub_usb.latest_firmware_for_skin(*args)

    def test_reported_skin_first(self):
        service = FakeService(97, 106)
        skin, res = self.run_quiet(106, 97, service)
        self.assertEqual((skin, service.calls), (106, [106]))
        self.assertIn("/106.", res["URI"])

    def test_default_skin_when_the_reported_one_has_none(self):
        service = FakeService(97)
        skin, res = self.run_quiet(106, 97, service)
        self.assertEqual((skin, service.calls), (97, [106, 97]))
        self.assertIn("/97.", res["URI"])

    def test_default_skin_asked_once(self):
        service = FakeService()
        skin, res = self.run_quiet(97, 97, service)
        self.assertEqual((skin, res, service.calls), (97, None, [97]))

    def test_no_default_skin_query_when_the_service_does_not_answer(self):
        from tools import harmony_firmware
        service = FakeService(97)
        with patch.object(harmony_firmware, "_service_unreachable", TimeoutError("timed out")):
            skin, res = self.run_quiet(106, 97, service)
        self.assertEqual((skin, res, service.calls), (106, None, [106]))


class StopAfterFirmwareStep(Exception):
    """Raised by the stand-in Hub's Wi-Fi status request: main() got past the firmware step."""


class MainFirmwareStepTest(unittest.TestCase):
    """root_hub_usb.main() up to the Wi-Fi status request, with a stand-in Hub on USB."""

    def setUp(self):
        from tools import harmony_firmware
        forget = patch.object(harmony_firmware, "_service_unreachable", None)
        forget.start()
        self.addCleanup(forget.stop)

    def run_main(self, skin: str, version: str, answer=None, *args: str):
        """Returns (output, service connection attempts, prompts asked, got past the firmware step).

        answer None: no terminal; EOFError: the terminal closes at the prompt."""
        import urllib.error
        attempts = []
        asked = []
        reached_wifi = []

        def urlopen(*_a, **_k):
            attempts.append(True)
            raise urllib.error.URLError(TimeoutError("timed out"))

        def ask(prompt=""):
            asked.append(prompt)
            if answer is EOFError:
                raise EOFError
            return answer

        def wifi_status(_self):
            reached_wifi.append(True)
            raise StopAfterFirmwareStep

        out = io.StringIO()
        with patch.object(sys, "argv", ["root_hub_usb.py", *args]), \
                patch.object(root_hub_usb.ssh_hostkeys, "require_known_hosts"), \
                patch.object(root_hub_usb.HarmonyHid, "open", return_value=True), \
                patch.object(root_hub_usb.HarmonyHid, "get_sysinfo",
                             return_value={"fw_ver": version, "skin": skin}), \
                patch.object(root_hub_usb.HarmonyHid, "get_wifi_status", wifi_status), \
                patch("urllib.request.urlopen", side_effect=urlopen), \
                patch("sys.stdin", None if answer is None else type("Tty", (), {"isatty": lambda self: True})()), \
                patch("builtins.input", side_effect=ask), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            try:
                root_hub_usb.main()
            except StopAfterFirmwareStep:
                pass
            except SystemExit as e:
                self.assertEqual(e.code, 1)
        return out.getvalue(), len(attempts), asked, bool(reached_wifi)

    def test_latest_firmware_is_not_checked_with_logitech(self):
        for skin in ("0x61", "0x6A"):  # Harmony Hub, Harmony Hub (Creemore)
            with self.subTest(skin=skin):
                text, attempts, asked, went_on = self.run_main(skin, "4.15.600", "")
                self.assertEqual((attempts, asked, went_on), (0, [], True))
                self.assertIn("latest official firmware (4.15.600)", text)

    def test_unreachable_service_asks_to_go_on(self):
        for skin in ("0x61", "0x6A"):
            for answer, goes_on in (("n", False), ("no", False), ("", True), ("y", True),
                                    (None, True), (EOFError, True)):
                with self.subTest(skin=skin, answer=answer):
                    from tools import harmony_firmware
                    harmony_firmware._service_unreachable = None
                    text, attempts, asked, went_on = self.run_main(skin, "4.15.250", answer)
                    self.assertEqual(attempts, 1, "one connection attempt, no default-skin query")
                    self.assertEqual(len(asked), 0 if answer is None else 1)
                    self.assertEqual(went_on, goes_on)
                    self.assertIn("This Hub runs 4.15.250; the newest official firmware is 4.15.600", text)
                    # the error is printed once
                    self.assertEqual(text.count("timed out"), 1, text)
                    if not goes_on:
                        self.assertIn("Stopped before any change to the Hub", text)

    def test_unlisted_skin_is_not_told_another_skins_newest_firmware(self):
        text, attempts, asked, went_on = self.run_main("0x62", "4.15.250", "")
        self.assertEqual((attempts, len(asked), went_on), (1, 1, True))
        self.assertIn("The check for newer official Hub firmware is not possible now", text)
        self.assertNotIn("newest official firmware is", text)
        self.assertEqual(text.count("timed out"), 1, text)

    def test_skip_fw_check_reads_nothing(self):
        text, attempts, asked, went_on = self.run_main("0x61", "4.15.250", "n", "--skip-fw-check")
        self.assertEqual((attempts, asked, went_on), (0, [], True))


if __name__ == "__main__":
    unittest.main(verbosity=1)
