#!/usr/bin/env python3
"""tools/root_hub_usb.py: finding the Hub's LAN address.

A stock Hub can report Wi-Fi "connected" over USB with an empty ip_address: the address given
with --hub-ip is taken then, instead of asking for the Wi-Fi settings again. When the Hub does
not answer at its address, the subnet scan takes only a host that answers as a Hub: an open
port 8088 alone also matched a TP-Link Omada controller (8088 is its default HTTP port), and
the tool then waited for the rooted Hub's SSH on the controller. No USB or real network: the
servers are local fakes on 127.0.0.1.
"""

from __future__ import annotations

import contextlib
import http.server
import io
import pathlib
import socket
import sys
import threading
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_DIR) not in sys.path:
    sys.path.insert(0, str(REPO_DIR))

from tools import root_hub_usb  # noqa: E402


class UsbWifiAddressTest(unittest.TestCase):
    def test_address_reported(self):
        status = {"connect_status": "connected", "ip_address": "192.168.5.123"}
        self.assertEqual(root_hub_usb.usb_wifi_address(status, "10.0.0.9"), "192.168.5.123")

    def test_connected_without_address_takes_hub_ip(self):
        for empty in ("", "0.0.0.0", "  "):
            with self.subTest(ip_address=empty):
                status = {"connect_status": "connected", "ip_address": empty}
                self.assertEqual(root_hub_usb.usb_wifi_address(status, "192.168.5.123"), "192.168.5.123")

    def test_connected_without_address_and_no_hub_ip(self):
        status = {"connect_status": "connected", "ip_address": ""}
        self.assertEqual(root_hub_usb.usb_wifi_address(status, None), "")

    def test_not_connected_never_takes_hub_ip(self):
        for state in ("disconnected", "connecting", ""):
            with self.subTest(connect_status=state):
                status = {"connect_status": state, "ip_address": ""}
                self.assertEqual(root_hub_usb.usb_wifi_address(status, "192.168.5.123"), "")


def serve(handler_cls) -> tuple[http.server.HTTPServer, int]:
    server = http.server.HTTPServer(("127.0.0.1", 0), handler_cls)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server, server.server_address[1]


class StockHubHandler(http.server.BaseHTTPRequestHandler):
    """Answers as the stock Hub's luaworks does: JSON, also for a command it refuses."""

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        body = b'{"code":"417"}'
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class OmadaHandler(http.server.BaseHTTPRequestHandler):
    """Answers as an Omada controller on 8088: a redirect to an HTML login page."""

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self.send_response(302)
        self.send_header("Location", "/login")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_GET(self):
        body = b"<!DOCTYPE html><html><body>Omada Controller</body></html>"
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class StockHubHttpTest(unittest.TestCase):
    def test_stock_hub_answer(self):
        server, port = serve(StockHubHandler)
        try:
            self.assertTrue(root_hub_usb.is_stock_hub_http("127.0.0.1", port))
        finally:
            server.shutdown()
            server.server_close()

    def test_omada_controller_is_not_a_hub(self):
        server, port = serve(OmadaHandler)
        try:
            self.assertFalse(root_hub_usb.is_stock_hub_http("127.0.0.1", port))
        finally:
            server.shutdown()
            server.server_close()

    def test_closed_port(self):
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        self.assertFalse(root_hub_usb.is_stock_hub_http("127.0.0.1", port, timeout_s=1.0))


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


class DropbearTest(unittest.TestCase):
    def check(self, banner: bytes) -> bool:
        srv, port = banner_server(banner)
        try:
            return root_hub_usb.is_dropbear_ssh("127.0.0.1", port)
        finally:
            srv.close()

    def test_rooted_hub(self):
        self.assertTrue(self.check(b"SSH-2.0-dropbear_2026.94\r\n\x00\x00\x00\xfc"))

    def test_openssh_is_not_a_hub(self):
        self.assertFalse(self.check(b"SSH-2.0-OpenSSH_10.2p1 Ubuntu-2ubuntu3.8\r\n"))

    def test_not_ssh(self):
        self.assertFalse(self.check(b"HTTP/1.1 400 Bad Request\r\n\r\ndropbear"))


class FindHubLanIpTest(unittest.TestCase):
    def setUp(self):
        self.saved = (root_hub_usb.get_local_subnets, root_hub_usb.scan_subnet_for_port,
                      root_hub_usb.check_tcp_port)
        root_hub_usb.get_local_subnets = lambda: ["192.168.5"]
        # as_completed() gives the open hosts in any order
        root_hub_usb.scan_subnet_for_port = lambda sub, port: [f"{sub}.123", f"{sub}.2", f"{sub}.40"]
        root_hub_usb.check_tcp_port = lambda ip, port, timeout_s=1.0: False

    def tearDown(self):
        (root_hub_usb.get_local_subnets, root_hub_usb.scan_subnet_for_port,
         root_hub_usb.check_tcp_port) = self.saved

    def find(self, **kwargs):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            return root_hub_usb.find_hub_lan_ip(**kwargs), out.getvalue()

    def test_skips_a_host_that_is_not_a_hub(self):
        asked = []

        def identify(ip, port):
            asked.append(ip)
            return ip == "192.168.5.123"

        found, out = self.find(preferred_ip="192.168.5.123", port=8088, identify=identify)
        self.assertEqual(found, "192.168.5.123")
        self.assertEqual(asked, ["192.168.5.2", "192.168.5.40", "192.168.5.123"])
        self.assertIn("192.168.5.2 has port 8088 open but does not answer as a Harmony Hub", out)

    def test_no_hub_found(self):
        found, _ = self.find(port=22, identify=lambda ip, port: False)
        self.assertIsNone(found)

    def test_preferred_address_that_answers(self):
        root_hub_usb.check_tcp_port = lambda ip, port, timeout_s=1.0: ip == "192.168.5.123"
        found, out = self.find(preferred_ip="192.168.5.123", identify=lambda ip, port: False)
        self.assertEqual(found, "192.168.5.123")
        self.assertNotIn("Scanning", out)


if __name__ == "__main__":
    unittest.main(verbosity=2)
