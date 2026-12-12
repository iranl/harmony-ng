#!/usr/bin/env python3
"""tools/root_hub_usb.py (and tools/restore_stock.py, which imports these): finding the Hub's
LAN address.

A stock Hub can report Wi-Fi "connected" over USB with an empty ip_address. The tool reads the
status again for a while, then tries the address given with --hub-ip, but takes that address
only when a Hub answers there: it did not come from the Hub and can be stale. When the Hub does
not answer at its address, the subnet scan takes only a host that answers as a Hub: an open port
8088 alone also matched a TP-Link Omada controller (8088 is its default HTTP port), and a
Dropbear banner alone matches an OpenWrt router. Two Hubs found: none is taken. No USB or real
network: the USB Hub is a fake class, the servers are local fakes on 127.0.0.1, and the port 22
rule is checked with the banner and HTTP checks replaced (port 22 needs root to bind).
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

    def provision_wifi(self, ssid, password, encryption="WPA2-PSK") -> bool:
        self.provisioned.append((ssid, encryption))
        return True


NO_ADDRESS = {"connect_status": "connected", "ssid": "net", "ip_address": ""}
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
                time.sleep(4)
                super().do_POST()

        self.assertGreaterEqual(root_hub_usb.HUB_HTTP_TIMEOUT_S, 6)
        self.assertTrue(self.check(Slow))


# --- the SSH banner and the port 22 rule --------------------------------------------------

def banner_server(banner: bytes) -> tuple[socket.socket, int]:
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(4)

    def run():
        while True:
            try:
                conn, _ = srv.accept()
            except OSError:
                return
            with conn:
                conn.sendall(banner)

    threading.Thread(target=run, daemon=True).start()
    return srv, srv.getsockname()[1]


class SshBannerTest(unittest.TestCase):
    def banner(self, data: bytes) -> bytes:
        srv, port = banner_server(data)
        try:
            return root_hub_usb.ssh_banner("127.0.0.1", port)
        finally:
            srv.close()

    def test_first_line_only(self):
        self.assertEqual(self.banner(b"SSH-2.0-dropbear_2026.94\r\n\x00\x00\x00\xfc"), b"SSH-2.0-dropbear_2026.94")

    def test_closed_port(self):
        self.assertEqual(root_hub_usb.ssh_banner("127.0.0.1", free_port()), b"")

    def test_shipped_banner_read_from_the_binary(self):
        if not root_hub_usb.DROPBEAR_MIPS_PATH.is_file():
            self.skipTest("tools/bin/dropbearmulti_mips not in this checkout")
        shipped = root_hub_usb.shipped_dropbear_banner()
        self.assertIsNotNone(shipped)
        self.assertRegex(shipped.decode(), r"^SSH-2\.0-dropbear_\d{4}\.\d+$")


class Port22RuleTest(unittest.TestCase):
    """looks_like_hub(ip, 22): a Dropbear banner alone is not a Hub."""

    SHIPPED = b"SSH-2.0-dropbear_2026.94"

    def rule(self, banner: bytes, http_hub: bool) -> tuple[bool, list]:
        asked = []

        def http(ip, port=8088, timeout_s=0):
            asked.append(port)
            return http_hub

        Patch(self, ssh_banner=lambda ip, port=22, timeout_s=2.0: banner,
              shipped_dropbear_banner=lambda: self.SHIPPED, is_stock_hub_http=http)
        return root_hub_usb.looks_like_hub("192.0.2.1", 22), asked

    def test_shipped_dropbear(self):
        self.assertEqual(self.rule(self.SHIPPED, http_hub=False), (True, []))

    def test_other_dropbear_without_the_hub_api(self):
        # an OpenWrt router
        self.assertEqual(self.rule(b"SSH-2.0-dropbear_2022.83", http_hub=False), (False, [8088]))

    def test_other_dropbear_with_the_hub_api(self):
        # a Hub rooted with an older Dropbear
        self.assertEqual(self.rule(b"SSH-2.0-dropbear_2024.85", http_hub=True), (True, [8088]))

    def test_openssh(self):
        self.assertEqual(self.rule(b"SSH-2.0-OpenSSH_10.2p1 Ubuntu-2ubuntu3.8", http_hub=True), (False, []))

    def test_dropbear_without_ssh_prefix(self):
        self.assertEqual(self.rule(b"dropbear_2026.94", http_hub=True), (False, []))
        self.assertEqual(self.rule(b"", http_hub=True), (False, []))

    def test_port_8088_uses_the_http_check(self):
        asked = []
        Patch(self, ssh_banner=lambda *a, **k: self.fail("8088 must not read an SSH banner"),
              is_stock_hub_http=lambda ip, port=8088, timeout_s=0: asked.append(port) or True)
        self.assertTrue(root_hub_usb.looks_like_hub("192.0.2.1", 8088))
        self.assertEqual(asked, [8088])


# --- the scan --------------------------------------------------------------------------------

class FindHubLanIpTest(unittest.TestCase):
    """Through the real looks_like_hub(); only the network calls under it are fakes."""

    def setUp(self):
        self.open_hosts = {8088: ["192.168.5.123", "192.168.5.2", "192.168.5.40"], 22: []}
        self.http_hubs = {"192.168.5.123"}
        self.banners: dict[str, bytes] = {}
        Patch(self,
              get_local_subnets=lambda: ["192.168.5"],
              # as_completed() gives the open hosts in any order
              scan_subnet_for_port=lambda sub, port, timeout_s=0.25: list(self.open_hosts[port]),
              check_tcp_port=lambda ip, port, timeout_s=1.0: ip in self.open_hosts[port],
              is_stock_hub_http=lambda ip, port=8088, timeout_s=0: ip in self.http_hubs,
              ssh_banner=lambda ip, port=22, timeout_s=2.0: self.banners.get(ip, b""),
              shipped_dropbear_banner=lambda: b"SSH-2.0-dropbear_2026.94")

    def find(self, **kwargs):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            return root_hub_usb.find_hub_lan_ip(**kwargs), out.getvalue()

    def test_skips_a_host_that_is_not_a_hub(self):
        found, out = self.find(port=8088)
        self.assertEqual(found, "192.168.5.123")
        self.assertIn("192.168.5.2 has port 8088 open but does not answer as a Harmony Hub: skipped", out)

    def test_scan_connect_timeout(self):
        timeouts = []
        Patch(self, scan_subnet_for_port=lambda sub, port, timeout_s=0.25: timeouts.append(timeout_s) or [])
        self.find(port=8088)
        self.assertEqual(timeouts, [root_hub_usb.SCAN_CONNECT_TIMEOUT_S])
        self.assertGreaterEqual(root_hub_usb.SCAN_CONNECT_TIMEOUT_S, 1.0)

    def test_port_22_scan_skips_a_router_with_dropbear(self):
        self.open_hosts[22] = ["192.168.5.1", "192.168.5.2"]
        self.banners = {"192.168.5.1": b"SSH-2.0-dropbear_2022.83",
                        "192.168.5.2": b"SSH-2.0-OpenSSH_10.2p1"}
        found, out = self.find(port=22)
        self.assertIsNone(found)
        self.assertIn("192.168.5.1 has port 22 open but does not answer as a Harmony Hub", out)

    def test_port_22_scan_takes_a_rooted_hub(self):
        self.open_hosts[22] = ["192.168.5.1", "192.168.5.123"]
        self.banners = {"192.168.5.1": b"SSH-2.0-dropbear_2022.83",
                        "192.168.5.123": b"SSH-2.0-dropbear_2026.94"}
        self.assertEqual(self.find(port=22)[0], "192.168.5.123")

    def test_two_hubs_take_none(self):
        self.http_hubs = {"192.168.5.123", "192.168.5.40"}
        found, out = self.find(port=8088)
        self.assertIsNone(found)
        self.assertIn("More than one Harmony Hub answers on port 8088: 192.168.5.40, 192.168.5.123", out)
        self.assertIn("--hub-ip", out)

    def test_two_hubs_and_hub_ip_names_one(self):
        self.http_hubs = {"192.168.5.123", "192.168.5.40"}
        found, out = self.find(preferred_ip="192.168.5.123", port=8088)
        self.assertEqual(found, "192.168.5.123")
        self.assertNotIn("Scanning", out)

    def test_preferred_address_that_is_not_a_hub(self):
        found, out = self.find(preferred_ip="192.168.5.2", port=8088)
        self.assertEqual(found, "192.168.5.123")
        self.assertIn("192.168.5.2 has port 8088 open but does not answer as a Harmony Hub.", out)

    def test_no_open_host(self):
        self.open_hosts[8088] = []
        self.assertIsNone(self.find(port=8088)[0])


class VerifyHubAddressTest(unittest.TestCase):
    def setUp(self):
        self.open = {("192.168.5.2", 8088), ("192.168.5.2", 22), ("192.168.5.123", 8088)}
        Patch(self,
              check_tcp_port=lambda ip, port, timeout_s=1.0: (ip, port) in self.open,
              is_stock_hub_http=lambda ip, port=8088, timeout_s=0: ip == "192.168.5.123",
              ssh_banner=lambda ip, port=22, timeout_s=2.0: b"SSH-2.0-OpenSSH_10.2p1",
              shipped_dropbear_banner=lambda: b"SSH-2.0-dropbear_2026.94")

    def verify(self, ip, from_hub):
        with contextlib.redirect_stdout(io.StringIO()):
            return root_hub_usb.verify_hub_address(ip, from_hub)

    def test_address_from_the_hub_needs_an_open_port(self):
        self.assertEqual(self.verify("192.168.5.2", True), 8088)

    def test_address_not_from_the_hub_must_answer_as_one(self):
        self.assertIsNone(self.verify("192.168.5.2", False))
        self.assertEqual(self.verify("192.168.5.123", False), 8088)

    def test_nothing_open(self):
        self.assertIsNone(self.verify("192.0.2.9", True))


# --- main(): the Wi-Fi and LAN steps, stopped before the payload ----------------------------

class StopBeforePayload(Exception):
    pass


class MainTest(unittest.TestCase):
    def run_main(self, answers, argv, open_ports, http_hubs, scan=()):
        hid = FakeHid(answers)
        state = {"lan_ip": None}

        def stop(*args, **kwargs):
            raise StopBeforePayload()

        Patch(self,
              HarmonyHid=lambda pid=None: hid,
              resolve_ssh_key=stop,
              USB_ADDRESS_WAIT_S=0.0,
              WIFI_CONNECT_WAIT_S=0.05,
              check_tcp_port=lambda ip, port, timeout_s=1.0: (ip, port) in open_ports,
              is_stock_hub_http=lambda ip, port=8088, timeout_s=0: ip in http_hubs,
              ssh_banner=lambda ip, port=22, timeout_s=2.0: b"",
              get_local_subnets=lambda: ["192.168.5"],
              scan_subnet_for_port=lambda sub, port, timeout_s=0.25: [ip for ip, p in scan if p == port])
        self.addCleanup(setattr, sys, "argv", sys.argv)
        self.addCleanup(setattr, time, "sleep", time.sleep)
        time.sleep = lambda s: None
        sys.argv = ["root_hub_usb.py", "--skip-fw-check", *argv]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            try:
                root_hub_usb.main()
                state["end"] = "returned"
            except StopBeforePayload:
                state["end"] = "payload"
            except SystemExit as exc:
                state["end"] = f"exit {exc.code}"
        return state["end"], out.getvalue(), hid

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

    def test_stale_hub_ip_and_the_hub_found_by_the_scan(self):
        end, out, _ = self.run_main([NO_ADDRESS], ["--hub-ip", "192.168.5.2"],
                                    open_ports={("192.168.5.2", 8088), ("192.168.5.123", 8088)},
                                    http_hubs={"192.168.5.123"},
                                    scan=[("192.168.5.2", 8088), ("192.168.5.123", 8088)])
        self.assertEqual(end, "payload", out)
        self.assertIn("Discovered Hub on LAN at 192.168.5.123", out)

    def test_address_from_usb_needs_no_hub_ip(self):
        end, out, _ = self.run_main([WITH_ADDRESS], [], open_ports={("192.168.5.123", 8088)},
                                    http_hubs=set())
        self.assertEqual(end, "payload", out)
        self.assertNotIn("--hub-ip", out)

    def test_after_provisioning_connected_without_address(self):
        end, out, hid = self.run_main([NO_ADDRESS], ["--hub-ip", "192.168.5.123", "--wifi-ssid", "net",
                                                     "--wifi-pass", "secret"],
                                      open_ports={("192.168.5.123", 8088)}, http_hubs={"192.168.5.123"})
        self.assertEqual(hid.provisioned, [("net", "WPA2-PSK")])
        self.assertEqual(end, "payload", out)
        self.assertNotIn("failed to connect to Wi-Fi", out)


class RestoreStockTest(unittest.TestCase):
    """tools/restore_stock.py gain_root_over_usb(): the same address rules, stopped at the payload."""

    def run_restore(self, answers, hub_ip, open_ports, http_hubs, scan=(), wifi_ssid=None):
        from tools import restore_stock
        import argparse

        hid = FakeHid(answers)

        def stop(*args, **kwargs):
            raise StopBeforePayload()

        Patch(self,
              USB_ADDRESS_WAIT_S=0.0,
              check_tcp_port=lambda ip, port, timeout_s=1.0: (ip, port) in open_ports,
              is_stock_hub_http=lambda ip, port=8088, timeout_s=0: ip in http_hubs,
              ssh_banner=lambda ip, port=22, timeout_s=2.0: b"",
              get_local_subnets=lambda: ["192.168.5"],
              scan_subnet_for_port=lambda sub, port, timeout_s=0.25: [ip for ip, p in scan if p == port])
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
        return end, out.getvalue()

    def test_hub_ip_taken_when_a_hub_answers_there(self):
        end, out = self.run_restore([NO_ADDRESS], "192.168.5.123", {("192.168.5.123", 8088)}, {"192.168.5.123"})
        self.assertEqual(end, "payload", out)
        self.assertIn("trying --hub-ip 192.168.5.123", out)
        self.assertIn("Verified Hub reachability on LAN at 192.168.5.123", out)

    def test_stale_hub_ip_on_an_omada_controller(self):
        end, out = self.run_restore([NO_ADDRESS], "192.168.5.2", {("192.168.5.2", 8088)}, set(),
                                    scan=[("192.168.5.2", 8088)])
        self.assertTrue(end.startswith("error: "), end)
        self.assertNotIn("Verified Hub reachability", out)

    def test_after_provisioning_connected_without_address(self):
        Patch(self, WIFI_CONNECT_WAIT_S=0.05)
        end, out = self.run_restore([NO_ADDRESS], "192.168.5.123", {("192.168.5.123", 8088)},
                                    {"192.168.5.123"}, wifi_ssid="net")
        self.assertEqual(end, "payload", out)


if __name__ == "__main__":
    unittest.main(verbosity=2)
