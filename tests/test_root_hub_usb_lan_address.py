#!/usr/bin/env python3
"""tools/root_hub_usb.py (and tools/restore_stock.py, which imports these): finding the Hub's
LAN address.

A stock Hub can report Wi-Fi "connected" over USB with an empty ip_address. The tool reads the
status again for a while, then tries the address given with --hub-ip, but takes that address
only when a Hub answers there: it did not come from the Hub and can be stale. When the Hub does
not answer at its address, the subnet scan (ports 8088 and 22 together) takes only a host that
answers as a stock Hub on 8088: an open port 8088 alone also matched a TP-Link Omada controller
(8088 is its default HTTP port), and a host with only port 22 is a router or a Harmony-NG Hub,
not the stock Hub on USB. The Hub's own address is scanned again when its first connects
failed. Two Hubs found, on either port: none is taken. No USB or real network: the USB Hub is a
fake class, the HTTP servers are local fakes on 127.0.0.1, and the scan's network calls are
replaced.
"""

from __future__ import annotations

import contextlib
import http.server
import io
import os
import pathlib
import socket
import sys
import threading
import time
import unittest
import urllib.request

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import root_hub_usb  # noqa: E402


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Patch:
    """Replace module attributes of root_hub_usb for one test; put them back afterwards."""

    def __init__(self, test: unittest.TestCase, **attrs):
        for name, value in attrs.items():
            test.addCleanup(setattr, root_hub_usb, name, getattr(root_hub_usb, name))
            setattr(root_hub_usb, name, value)


# --- the address over USB ------------------------------------------------------------------

class UsbAddressTest(unittest.TestCase):
    def test_address_reported(self):
        status = {"connect_status": "connected", "ip_address": "192.168.5.123"}
        self.assertEqual(root_hub_usb.usb_wifi_address(status), "192.168.5.123")
        self.assertEqual(root_hub_usb.hub_lan_address(status, "10.0.0.9"), ("192.168.5.123", True))

    def test_connected_without_address_tries_hub_ip(self):
        for empty in ("", "0.0.0.0", "  "):
            with self.subTest(ip_address=empty):
                status = {"connect_status": "connected", "ip_address": empty}
                self.assertEqual(root_hub_usb.usb_wifi_address(status), "")
                self.assertEqual(root_hub_usb.hub_lan_address(status, "192.168.5.123"),
                                 ("192.168.5.123", False))

    def test_connected_without_address_and_no_hub_ip(self):
        status = {"connect_status": "connected", "ip_address": ""}
        self.assertEqual(root_hub_usb.hub_lan_address(status, None), ("", False))
        self.assertEqual(root_hub_usb.hub_lan_address(status, " "), ("", False))

    def test_not_connected_never_takes_hub_ip(self):
        for state in ("disconnected", "connecting", ""):
            with self.subTest(connect_status=state):
                status = {"connect_status": state, "ip_address": ""}
                self.assertEqual(root_hub_usb.hub_lan_address(status, "192.168.5.123"), ("", False))


class FakeHid:
    """The USB HID calls main() makes before the payload step."""

    def __init__(self, answers: list[dict[str, str]]):
        self.answers = list(answers)
        self.reads = 0
        self.provisioned: list[tuple] = []

    def open(self) -> bool:
        return True

    def close(self) -> None:
        pass

    def get_wifi_status(self) -> dict[str, str]:
        self.reads += 1
        return dict(self.answers.pop(0) if len(self.answers) > 1 else self.answers[0])

    refusal: Exception | None = None

    def provision_wifi(self, ssid, password, encryption="WPA2-PSK") -> bool:
        self.provisioned.append((ssid, encryption))
        if self.refusal:
            raise self.refusal
        return True


NO_ADDRESS = {"connect_status": "connected", "ssid": "net", "ip_address": ""}
ZERO_ADDRESS = {"connect_status": "connected", "ssid": "net", "ip_address": "0.0.0.0"}
WITH_ADDRESS = {"connect_status": "connected", "ssid": "net", "ip_address": "192.168.5.123"}


class ReadUsbWifiTest(unittest.TestCase):
    def test_reads_again_until_the_address_comes(self):
        hid = FakeHid([NO_ADDRESS, NO_ADDRESS, WITH_ADDRESS])
        status = root_hub_usb.read_usb_wifi(hid, wait_s=5, interval_s=0.01)
        self.assertEqual(root_hub_usb.usb_wifi_address(status), "192.168.5.123")
        self.assertEqual(hid.reads, 3)

    def test_gives_up_after_the_wait(self):
        hid = FakeHid([NO_ADDRESS])
        t0 = time.time()
        status = root_hub_usb.read_usb_wifi(hid, wait_s=0.2, interval_s=0.05)
        self.assertLess(time.time() - t0, 2)
        self.assertEqual(status["ip_address"], "")

    def test_no_second_read_when_not_connected(self):
        hid = FakeHid([{"connect_status": "disconnected", "ip_address": ""}])
        root_hub_usb.read_usb_wifi(hid, wait_s=5, interval_s=0.01)
        self.assertEqual(hid.reads, 1)


# --- the HTTP check on 8088 ----------------------------------------------------------------

def serve(handler_cls) -> tuple[http.server.HTTPServer, int]:
    server = http.server.HTTPServer(("127.0.0.1", 0), handler_cls)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server, server.server_address[1]


def handler(status: int, body: bytes, content_type: str = "application/json", location: str | None = None):
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_POST(self):
            self.rfile.read(int(self.headers.get("Content-Length") or 0))
            self.send_response(status)
            if location:
                self.send_header("Location", location)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            page = b"<!DOCTYPE html><html><body>Omada Controller</body></html>"
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(page)))
            self.end_headers()
            self.wfile.write(page)

        def log_message(self, *args):
            pass

    return Handler


class StockHubHttpTest(unittest.TestCase):
    def check(self, handler_cls, **kwargs) -> bool:
        server, port = serve(handler_cls)
        try:
            return root_hub_usb.is_stock_hub_http("127.0.0.1", port, **kwargs)
        finally:
            server.shutdown()
            server.server_close()

    def test_command_the_engine_refuses(self):
        # what the stock Hub sends for a command it does not know: 200 with the code in the body
        self.assertTrue(self.check(handler(200, b'{"code":"417"}')))

    def test_request_the_http_server_refuses(self):
        # the stock server's own checks (Origin, Content-Type) put the code in the status line
        for status in (400, 417):
            with self.subTest(status=status):
                self.assertTrue(self.check(handler(status, b'{"code":"%d"}' % status)))

    def test_json_without_code(self):
        self.assertFalse(self.check(handler(200, b'{"status":"ok"}')))
        self.assertFalse(self.check(handler(200, b'["code"]')))

    def test_omada_controller_is_not_a_hub(self):
        self.assertFalse(self.check(handler(302, b"", "text/html", location="/login")))

    def test_html_error_page(self):
        self.assertFalse(self.check(handler(404, b"<html>404</html>", "text/html")))

    def test_closed_port(self):
        self.assertFalse(root_hub_usb.is_stock_hub_http("127.0.0.1", free_port(), timeout_s=1.0))

    def test_own_opener_not_the_shared_one(self):
        # urlopen() and the opener install_opener() sets take the proxy settings of the PC (on
        # Windows also the system proxy, which an environment test cannot set)
        def refuse(*args, **kwargs):
            raise AssertionError("urllib.request.urlopen() used")

        saved = urllib.request.urlopen
        self.addCleanup(setattr, urllib.request, "urlopen", saved)
        urllib.request.urlopen = refuse
        self.assertTrue(self.check(handler(200, b'{"code":"417"}')))

    def test_proxy_settings_are_not_used(self):
        saved = {k: os.environ.get(k) for k in ("http_proxy", "HTTP_PROXY", "no_proxy", "NO_PROXY")}
        self.addCleanup(lambda: [os.environ.pop(k, None) if v is None else os.environ.__setitem__(k, v)
                                 for k, v in saved.items()])
        for k in ("no_proxy", "NO_PROXY"):
            os.environ.pop(k, None)
        os.environ["http_proxy"] = os.environ["HTTP_PROXY"] = f"http://127.0.0.1:{free_port()}"
        self.assertTrue(self.check(handler(200, b'{"code":"417"}')))

    def test_waits_for_a_slow_hub(self):
        class Slow(handler(200, b'{"code":"417"}')):
            def do_POST(self):
                time.sleep(3.5)   # past the 3 s of before, 2.5 s short of HUB_HTTP_TIMEOUT_S for a slow machine
                super().do_POST()

        self.assertGreaterEqual(root_hub_usb.HUB_HTTP_TIMEOUT_S, 6)
        self.assertTrue(self.check(Slow))


# --- which host counts as the Hub ------------------------------------------------------------

class AnswersAsStockHubTest(unittest.TestCase):
    def test_asks_the_local_api_on_8088(self):
        asked = []
        Patch(self, is_stock_hub_http=lambda ip, port=8088, timeout_s=0: asked.append((ip, port)) or True)
        self.assertTrue(root_hub_usb.answers_as_stock_hub("192.0.2.1"))
        self.assertEqual(asked, [("192.0.2.1", 8088)])


# --- the scan --------------------------------------------------------------------------------

class FindHubLanIpTest(unittest.TestCase):
    """Through the real answers_as_stock_hub(); only the network calls under it are fakes."""

    def setUp(self):
        self.open_hosts = {8088: ["192.168.5.123", "192.168.5.2", "192.168.5.40"], 22: []}
        self.http_hubs = {"192.168.5.123"}
        self.connect_fails: dict[str, int] = {}
        self.identified: list[str] = []
        self.scanned: list[tuple] = []

        def check(ip, port, timeout_s=1.0):
            if self.connect_fails.get(ip, 0) > 0:
                self.connect_fails[ip] -= 1
                return False
            return ip in self.open_hosts[port]

        def http(ip, port=8088, timeout_s=0):
            self.identified.append(ip)
            return port == 8088 and ip in self.http_hubs

        def scan(sub, port, timeout_s=0.25):
            self.scanned.append((port, timeout_s))
            # as_completed() gives the open hosts in any order
            return list(reversed(self.open_hosts[port]))

        Patch(self, get_local_subnets=lambda: ["192.168.5"], scan_subnet_for_port=scan,
              check_tcp_port=check, is_stock_hub_http=http)

    def find(self, **kwargs):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            return root_hub_usb.find_hub_lan_ip(**kwargs), out.getvalue()

    def test_skips_a_host_that_is_not_a_hub(self):
        found, out = self.find()
        self.assertEqual(found, "192.168.5.123")
        self.assertIn("192.168.5.2 has an open port but does not answer as a Harmony Hub: skipped", out)

    def test_scans_both_ports_with_the_scan_timeout(self):
        self.find()
        self.assertEqual(self.scanned, [(8088, root_hub_usb.SCAN_CONNECT_TIMEOUT_S),
                                        (22, root_hub_usb.SCAN_CONNECT_TIMEOUT_S)])
        self.assertGreaterEqual(root_hub_usb.SCAN_CONNECT_TIMEOUT_S, 1.0)

    def test_hosts_with_only_port_22_are_skipped(self):
        # an OpenWrt router, and a Harmony-NG Hub with its 8088 shim off
        self.open_hosts = {8088: [], 22: ["192.168.5.1", "192.168.5.50"]}
        found, out = self.find()
        self.assertIsNone(found)
        self.assertIn("192.168.5.1 has an open port but does not answer as a Harmony Hub", out)
        self.assertIn("192.168.5.50 has an open port but does not answer as a Harmony Hub", out)

    def test_hub_found_on_22_that_answers_on_8088(self):
        # a stock Hub rooted before, whose 8088 missed the scan's connect
        self.open_hosts = {8088: [], 22: ["192.168.5.1", "192.168.5.123"]}
        self.assertEqual(self.find()[0], "192.168.5.123")

    def test_two_hubs_take_none(self):
        self.http_hubs = {"192.168.5.123", "192.168.5.40"}
        found, out = self.find()
        self.assertIsNone(found)
        self.assertIn("More than one Harmony Hub answers: 192.168.5.40, 192.168.5.123", out)
        self.assertIn("--hub-ip", out)

    def test_two_hubs_on_different_ports_take_none(self):
        # the stock Hub on 8088, a Harmony-NG Hub (8088 shim on) found only on 22
        self.open_hosts = {8088: ["192.168.5.123"], 22: ["192.168.5.50"]}
        self.http_hubs = {"192.168.5.123", "192.168.5.50"}
        found, out = self.find()
        self.assertIsNone(found)
        self.assertIn("More than one Harmony Hub answers: 192.168.5.50, 192.168.5.123", out)

    def test_a_host_open_on_both_ports_counts_once(self):
        self.open_hosts = {8088: ["192.168.5.123"], 22: ["192.168.5.123"]}
        self.assertEqual(self.find()[0], "192.168.5.123")
        self.assertEqual(self.identified, ["192.168.5.123"])

    def test_two_hubs_and_hub_ip_names_one(self):
        self.http_hubs = {"192.168.5.123", "192.168.5.40"}
        found, out = self.find(preferred_ip="192.168.5.123")
        self.assertEqual(found, "192.168.5.123")
        self.assertNotIn("Scanning", out)

    def test_preferred_address_that_is_not_a_hub(self):
        found, out = self.find(preferred_ip="192.168.5.2")
        self.assertEqual(found, "192.168.5.123")
        self.assertIn("192.168.5.2 has port 8088 open but does not answer as a Harmony Hub.", out)
        # checked once, not again in the scan
        self.assertEqual(self.identified.count("192.168.5.2"), 1)

    def test_preferred_address_that_missed_its_first_connects(self):
        # a Hub busy on USB: its connects fail at first, then it answers during the scan
        self.connect_fails = {"192.168.5.123": 2}
        found, out = self.find(preferred_ip="192.168.5.123")
        self.assertEqual(found, "192.168.5.123")
        self.assertIn("Scanning", out)

    def test_preferred_address_that_missed_and_a_harmony_ng_hub_on_22(self):
        self.connect_fails = {"192.168.5.123": 2}
        self.open_hosts = {8088: ["192.168.5.123"], 22: ["192.168.5.50"]}
        self.assertEqual(self.find(preferred_ip="192.168.5.123")[0], "192.168.5.123")

    def test_no_open_host(self):
        self.open_hosts = {8088: [], 22: []}
        self.assertIsNone(self.find()[0])
        self.assertEqual(self.identified, [])


class VerifyHubAddressTest(unittest.TestCase):
    def setUp(self):
        self.open = {("192.168.5.2", 8088), ("192.168.5.2", 22), ("192.168.5.123", 8088),
                     ("192.168.5.50", 22)}
        self.asked: list[str] = []
        Patch(self,
              check_tcp_port=lambda ip, port, timeout_s=1.0: (ip, port) in self.open,
              is_stock_hub_http=lambda ip, port=8088, timeout_s=0:
                  self.asked.append(ip) or (port == 8088 and ip == "192.168.5.123"))

    def verify(self, ip, from_hub):
        with contextlib.redirect_stdout(io.StringIO()):
            return root_hub_usb.verify_hub_address(ip, from_hub)

    def test_address_from_the_hub_needs_an_open_port(self):
        self.assertEqual(self.verify("192.168.5.2", True), 8088)
        self.assertEqual(self.verify("192.168.5.50", True), 22)
        self.assertEqual(self.asked, [])

    def test_address_not_from_the_hub_must_answer_as_one(self):
        self.assertIsNone(self.verify("192.168.5.2", False))
        self.assertEqual(self.verify("192.168.5.123", False), 8088)

    def test_address_not_from_the_hub_with_only_port_22(self):
        # a Harmony-NG Hub with Dropbear and no 8088: not the stock Hub on USB
        self.assertIsNone(self.verify("192.168.5.50", False))

    def test_nothing_open(self):
        self.assertIsNone(self.verify("192.0.2.9", True))


# --- main(): the Wi-Fi and LAN steps, stopped before the payload ----------------------------

class HarmonyNgTest(unittest.TestCase):
    def test_runs_harmony_ng(self):
        for firmware, ng in (("harmony-ng", True), (" Harmony-NG ", True), ("", False), ("4.15.600", False)):
            with self.subTest(firmware=firmware):
                self.assertEqual(root_hub_usb.runs_harmony_ng({"firmware": firmware}), ng)
        self.assertFalse(root_hub_usb.runs_harmony_ng({}), "stock gives no firmware line")


class StopBeforePayload(Exception):
    pass


def lan_fakes(test, open_ports, http_hubs, scan, connect_fails=None):
    """The network calls under the LAN steps. scan: (ip, port) pairs the subnet scan finds.
    input() is refused: a test that reaches a prompt fails instead of waiting for stdin."""
    fails = dict(connect_fails or {})

    def no_input(prompt=""):
        raise AssertionError(f"input() asked: {prompt!r}")

    import builtins
    test.addCleanup(setattr, builtins, "input", builtins.input)
    builtins.input = no_input

    def check(ip, port, timeout_s=1.0):
        if fails.get(ip, 0) > 0:
            fails[ip] -= 1
            return False
        return (ip, port) in open_ports

    Patch(test,
          check_tcp_port=check,
          is_stock_hub_http=lambda ip, port=8088, timeout_s=0: port == 8088 and ip in http_hubs,
          get_local_subnets=lambda: ["192.168.5"],
          scan_subnet_for_port=lambda sub, port, timeout_s=0.25: [ip for ip, p in scan if p == port])


class MainTest(unittest.TestCase):
    def run_main(self, answers, argv, open_ports, http_hubs, scan=(), usb_wait=0.0, connect_fails=None):
        hid = FakeHid(answers)

        def stop(*args, **kwargs):
            raise StopBeforePayload()

        Patch(self,
              HarmonyHid=lambda pid=None: hid,
              resolve_ssh_key=stop,
              USB_ADDRESS_WAIT_S=usb_wait,
              WIFI_CONNECT_WAIT_S=0.05)
        lan_fakes(self, open_ports, http_hubs, scan, connect_fails)
        self.addCleanup(setattr, sys, "argv", sys.argv)
        self.addCleanup(setattr, time, "sleep", time.sleep)
        time.sleep = lambda s: None
        sys.argv = ["root_hub_usb.py", "--skip-fw-check", *argv]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            try:
                root_hub_usb.main()
                end = "returned"
            except StopBeforePayload:
                end = "payload"
            except SystemExit as exc:
                end = f"exit {exc.code}"
        return end, out.getvalue(), hid

    def test_hub_ip_taken_when_a_hub_answers_there(self):
        end, out, hid = self.run_main([NO_ADDRESS], ["--hub-ip", "192.168.5.123"],
                                      open_ports={("192.168.5.123", 8088)}, http_hubs={"192.168.5.123"})
        self.assertEqual(end, "payload", out)
        self.assertIn("no address over USB; trying --hub-ip 192.168.5.123", out)
        self.assertIn("Hub verified on LAN at 192.168.5.123:8088", out)
        self.assertEqual(hid.provisioned, [])

    def test_stale_hub_ip_on_an_omada_controller(self):
        end, out, _ = self.run_main([NO_ADDRESS], ["--hub-ip", "192.168.5.2"],
                                    open_ports={("192.168.5.2", 8088)}, http_hubs=set(),
                                    scan=[("192.168.5.2", 8088)])
        self.assertEqual(end, "exit 1", out)
        self.assertNotIn("Hub verified on LAN at 192.168.5.2", out)
        self.assertIn("ROOTING ABORTED", out)
        # the messages do not call --hub-ip the Hub's own address
        self.assertIn("SSID='net', no address over USB", out)
        self.assertIn("No Hub answers at --hub-ip 192.168.5.2", out)
        self.assertIn("Hub gives no address over USB", out)
        self.assertNotIn("IP=192.168.5.2", out)
        self.assertNotIn("Direct probe", out)
        self.assertNotIn("Hub Wi-Fi reports IP", out)

    def test_stale_hub_ip_and_the_hub_found_by_the_scan(self):
        end, out, _ = self.run_main([NO_ADDRESS], ["--hub-ip", "192.168.5.2"],
                                    open_ports={("192.168.5.2", 8088), ("192.168.5.123", 8088)},
                                    http_hubs={"192.168.5.123"},
                                    scan=[("192.168.5.2", 8088), ("192.168.5.123", 8088)])
        self.assertEqual(end, "payload", out)
        self.assertIn("Discovered Hub on LAN at 192.168.5.123", out)

    def test_harmony_ng_hub_is_not_rooted(self):
        end, out, hid = self.run_main([{**WITH_ADDRESS, "firmware": "harmony-ng"}], [], open_ports=set(),
                                      http_hubs=set())
        self.assertEqual(end, "exit 1", out)
        self.assertIn("already running Harmony-NG", out)
        self.assertIn("tools/install_hub.py installs it over SSH", out)
        self.assertIn("SSH on 192.168.7.1", out)
        self.assertEqual(hid.provisioned, [])

    def test_address_from_usb_needs_no_hub_ip(self):
        end, out, _ = self.run_main([WITH_ADDRESS], [], open_ports={("192.168.5.123", 8088)},
                                    http_hubs=set())
        self.assertEqual(end, "payload", out)
        self.assertNotIn("--hub-ip", out)
        self.assertIn("Verifying LAN reachability on the Hub's address 192.168.5.123", out)

    def test_address_comes_on_a_later_usb_read(self):
        end, out, hid = self.run_main([NO_ADDRESS, NO_ADDRESS, WITH_ADDRESS], [], usb_wait=5.0,
                                      open_ports={("192.168.5.123", 8088)}, http_hubs=set())
        self.assertEqual(end, "payload", out)
        self.assertEqual(hid.reads, 3)
        self.assertIn("IP=192.168.5.123", out)

    def test_hub_address_missed_its_first_connects(self):
        # finding 1 of the second review: the Hub, busy on USB, misses the direct probes and
        # the preferred connect, and answers during the scan; a Harmony-NG Hub sits on 22
        end, out, _ = self.run_main([WITH_ADDRESS], [],
                                    open_ports={("192.168.5.123", 8088), ("192.168.5.50", 22)},
                                    http_hubs={"192.168.5.123"},
                                    scan=[("192.168.5.123", 8088), ("192.168.5.50", 22)],
                                    connect_fails={"192.168.5.123": 4})
        self.assertEqual(end, "payload", out)
        self.assertIn("Discovered Hub on LAN at 192.168.5.123", out)

    def test_two_hubs_on_different_ports(self):
        # finding 2 of the second review: a stock Hub on 8088 and a Harmony-NG Hub (shim on,
        # Dropbear on 22); the address the Hub reported does not answer
        end, out, _ = self.run_main([dict(WITH_ADDRESS, ip_address="192.168.5.99")], [],
                                    open_ports={("192.168.5.123", 8088), ("192.168.5.50", 8088),
                                                ("192.168.5.50", 22)},
                                    http_hubs={"192.168.5.123", "192.168.5.50"},
                                    scan=[("192.168.5.123", 8088), ("192.168.5.50", 8088),
                                          ("192.168.5.50", 22)])
        self.assertEqual(end, "exit 1", out)
        self.assertIn("More than one Harmony Hub answers", out)
        self.assertNotIn("Discovered Hub", out)

    def test_two_hubs_and_hub_ip_that_missed_the_direct_probe(self):
        # --hub-ip names one of two Hubs; it misses the direct probe and answers a moment later
        end, out, _ = self.run_main([NO_ADDRESS], ["--hub-ip", "192.168.5.123"],
                                    open_ports={("192.168.5.123", 8088), ("192.168.5.40", 8088)},
                                    http_hubs={"192.168.5.123", "192.168.5.40"},
                                    scan=[("192.168.5.123", 8088), ("192.168.5.40", 8088)],
                                    connect_fails={"192.168.5.123": 2})
        self.assertEqual(end, "payload", out)
        self.assertIn("Discovered Hub on LAN at 192.168.5.123", out)

    def test_only_a_harmony_ng_hub_on_22(self):
        end, out, _ = self.run_main([dict(WITH_ADDRESS, ip_address="192.168.5.99")], [],
                                    open_ports={("192.168.5.50", 22)}, http_hubs=set(),
                                    scan=[("192.168.5.50", 22)])
        self.assertEqual(end, "exit 1", out)
        self.assertNotIn("Discovered Hub", out)
        self.assertIn("Hub Wi-Fi reports IP 192.168.5.99", out)

    def test_after_provisioning_connected_without_address(self):
        for answer in (NO_ADDRESS, ZERO_ADDRESS):
            with self.subTest(ip_address=answer["ip_address"]):
                end, out, hid = self.run_main([answer], ["--hub-ip", "192.168.5.123", "--wifi-ssid", "net",
                                                         "--wifi-pass", "secret"],
                                              open_ports={("192.168.5.123", 8088)},
                                              http_hubs={"192.168.5.123"})
                self.assertEqual(hid.provisioned, [("net", "WPA2-PSK")])
                self.assertEqual(end, "payload", out)
                self.assertNotIn("failed to connect to Wi-Fi", out)
                self.assertNotIn("Wi-Fi connected!", out)
                self.assertIn("trying --hub-ip 192.168.5.123", out)


def refuse_wifi(test, code: int) -> None:
    """Every FakeHid answers the write of the Wi-Fi settings (command 0x03) with this code."""
    test.addCleanup(setattr, FakeHid, "refusal", None)
    FakeHid.refusal = root_hub_usb.HidErrorResponse(f"Write refused, code 0x{code:02X}", 0x03, code)


class WifiRefusedTest(unittest.TestCase):
    """main() ends with a message and exit code 1, not a traceback, when the Hub refuses the
    Wi-Fi settings; only code 0x00 is blamed on the network."""

    run_main = MainTest.run_main

    def refused(self, code):
        refuse_wifi(self, code)
        end, out, _ = self.run_main([NO_ADDRESS], ["--wifi-ssid", "net", "--wifi-pass", "secret"],
                                    open_ports=set(), http_hubs=set())
        self.assertEqual(end, "exit 1", out)
        return out

    def test_could_not_join(self):
        out = self.refused(0x00)
        self.assertIn("could not join 'net'", out)
        self.assertIn("--wifi-enc", out)

    def test_other_codes_do_not_blame_the_password(self):
        for code in (0x04, 0x0C):
            with self.subTest(code=code):
                out = self.refused(code)
                self.assertIn("refused the Wi-Fi setup", out)
                self.assertNotIn("usual cause is the password", out)


class RestoreStockTest(unittest.TestCase):
    """tools/restore_stock.py gain_root_over_usb(): the same address rules, stopped at the payload."""

    def run_restore(self, answers, hub_ip, open_ports, http_hubs, scan=(), wifi_ssid=None,
                    usb_wait=0.0, connect_fails=None):
        from tools import restore_stock
        import argparse

        hid = FakeHid(answers)

        def stop(*args, **kwargs):
            raise StopBeforePayload()

        Patch(self, USB_ADDRESS_WAIT_S=usb_wait)
        lan_fakes(self, open_ports, http_hubs, scan, connect_fails)
        for name, value in (("HarmonyHid", lambda pid=None: hid), ("build_payload", stop)):
            self.addCleanup(setattr, restore_stock, name, getattr(restore_stock, name))
            setattr(restore_stock, name, value)
        self.addCleanup(setattr, time, "sleep", time.sleep)
        time.sleep = lambda s: None
        args = argparse.Namespace(hub_ip=hub_ip, wifi_ssid=wifi_ssid, wifi_pass="secret",
                                  wifi_enc="WPA2-PSK")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            try:
                restore_stock.gain_root_over_usb(args, pathlib.Path("key.pub"), "ssh-ed25519 AAAA test")
                end = "returned"
            except StopBeforePayload:
                end = "payload"
            except RuntimeError as exc:
                end = f"error: {exc}"
        return end, out.getvalue(), hid

    def test_hub_ip_taken_when_a_hub_answers_there(self):
        end, out, _ = self.run_restore([NO_ADDRESS], "192.168.5.123", {("192.168.5.123", 8088)}, {"192.168.5.123"})
        self.assertEqual(end, "payload", out)
        self.assertIn("trying --hub-ip 192.168.5.123", out)
        self.assertIn("Verified Hub reachability on LAN at 192.168.5.123", out)

    def test_refused_wifi_settings(self):
        refuse_wifi(self, 0x00)
        end, out, _ = self.run_restore([NO_ADDRESS], None, set(), set(), wifi_ssid="net")
        self.assertEqual(end, "error: the Hub did not take the Wi-Fi settings.")
        self.assertIn("could not join 'net'", out)

    def test_stale_hub_ip_on_an_omada_controller(self):
        end, out, _ = self.run_restore([NO_ADDRESS], "192.168.5.2", {("192.168.5.2", 8088)}, set(),
                                       scan=[("192.168.5.2", 8088)])
        self.assertTrue(end.startswith("error: Hub gives no address over USB"), end)
        self.assertNotIn("Verified Hub reachability", out)
        self.assertIn("No Hub answers at --hub-ip 192.168.5.2", out)
        self.assertNotIn("IP=192.168.5.2", out)

    def test_address_comes_on_a_later_usb_read(self):
        end, out, hid = self.run_restore([NO_ADDRESS, WITH_ADDRESS], None, {("192.168.5.123", 8088)}, set(),
                                         usb_wait=5.0)
        self.assertEqual(end, "payload", out)
        self.assertEqual(hid.reads, 2)
        self.assertIn("Verified Hub reachability on LAN at 192.168.5.123", out)

    def test_hub_address_missed_its_first_connects(self):
        end, out, _ = self.run_restore([WITH_ADDRESS], None,
                                       {("192.168.5.123", 8088), ("192.168.5.50", 22)}, {"192.168.5.123"},
                                       scan=[("192.168.5.123", 8088), ("192.168.5.50", 22)],
                                       connect_fails={"192.168.5.123": 4})
        self.assertEqual(end, "payload", out)
        self.assertIn("Verified Hub reachability on LAN at 192.168.5.123", out)

    def test_two_hubs_on_different_ports(self):
        end, out, _ = self.run_restore([dict(WITH_ADDRESS, ip_address="192.168.5.99")], None,
                                       {("192.168.5.123", 8088), ("192.168.5.50", 22)},
                                       {"192.168.5.123", "192.168.5.50"},
                                       scan=[("192.168.5.123", 8088), ("192.168.5.50", 22)])
        self.assertTrue(end.startswith("error: Hub reports IP 192.168.5.99"), end)
        self.assertIn("More than one Harmony Hub answers", out)

    def test_two_hubs_and_hub_ip_that_missed_the_direct_probe(self):
        end, out, _ = self.run_restore([NO_ADDRESS], "192.168.5.123",
                                       {("192.168.5.123", 8088), ("192.168.5.40", 8088)},
                                       {"192.168.5.123", "192.168.5.40"},
                                       scan=[("192.168.5.123", 8088), ("192.168.5.40", 8088)],
                                       connect_fails={"192.168.5.123": 2})
        self.assertEqual(end, "payload", out)
        self.assertIn("Verified Hub reachability on LAN at 192.168.5.123", out)

    def test_after_provisioning_connected_without_address(self):
        Patch(self, WIFI_CONNECT_WAIT_S=0.05)
        for answer in (NO_ADDRESS, ZERO_ADDRESS):
            with self.subTest(ip_address=answer["ip_address"]):
                end, out, _ = self.run_restore([answer], "192.168.5.123", {("192.168.5.123", 8088)},
                                               {"192.168.5.123"}, wifi_ssid="net")
                self.assertEqual(end, "payload", out)
                self.assertNotIn("Wi-Fi connected!", out)
                self.assertIn("trying --hub-ip 192.168.5.123", out)


if __name__ == "__main__":
    unittest.main(verbosity=2)
