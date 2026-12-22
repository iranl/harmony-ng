#!/usr/bin/env python3
"""tools/hub_discovery.py: the Hubs on the network, read-only.

- mDNS answers as the Hub's responder sends them (docs/API.md 1.11): every field, the fallbacks
  (instance name, packet source), another service, a query, a truncated packet, a pointer loop;
- SSDP replies: the Harmony Hub's device type only, and a stock Hub only when its local API answers;
- the search over loopback with fake responders: no answer, several Hubs (Harmony-NG first, one per
  address), a Harmony-NG Hub that answers SSDP too, a host that answers SSDP but is not a Hub, a
  malformed answer among good ones, the direct question to one address;
- every interface gets the questions, one that refuses them is left out.
The real responder of hub_daemon_test is checked by test_hub_discovery_daemon.py.
"""

from __future__ import annotations

import pathlib
import socket
import struct
import sys
import threading
import time
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))
sys.path.insert(0, str(REPO_DIR / "tests"))
import hub_discovery as hd  # noqa: E402
from mdns_client import encode_name  # noqa: E402

SERVICE = hd.SERVICE
INSTANCE = f"Living Room.{SERVICE}"
HOST = "harmony-ng-20140101120000-000001.local"
TXT = {"id": "20140101120000-000001", "ver": "4.1.0", "api": "2", "auth": "0", "name": "Living Room"}
WAIT = 0.4         # no answer expected: the whole wait passes
FOUND_WAIT = 2.0   # an answer expected: a loaded machine may schedule the responder thread late


def record(name: str, rtype: int, rdata: bytes) -> bytes:
    return encode_name(name) + struct.pack("!HHIH", rtype, 0x8001, 120, len(rdata)) + rdata


def txt(entries: dict[str, str] | list[str]) -> bytes:
    items = entries if isinstance(entries, list) else [f"{k}={v}" for k, v in entries.items()]
    return b"".join(bytes([len(i.encode())]) + i.encode() for i in items)


def answer(instance: str = INSTANCE, entries=None, address: str | None = "192.0.2.10", service: str = SERVICE,
           flags: int = 0x8400, qid: int = hd.QUERY_ID) -> bytes:
    """A DNS-SD answer as the Hub's responder sends it: the PTR, then SRV, TXT and A as additionals"""
    additional = [record(instance, hd.TYPE_SRV, struct.pack("!3H", 0, 0, 8089) + encode_name(HOST)),
                  record(instance, hd.TYPE_TXT, txt(TXT if entries is None else entries))]
    if address:
        additional.append(record(HOST, hd.TYPE_A, socket.inet_aton(address)))
    return (struct.pack("!6H", qid, flags, 0, 1, 0, len(additional))
            + record(service, hd.TYPE_PTR, encode_name(instance)) + b"".join(additional))


def ssdp_reply(st: str = hd.SSDP_URN, status: str = "HTTP/1.1 200 OK") -> bytes:
    return (f"{status}\r\nCACHE-CONTROL: max-age=1800\r\nLOCATION: http://192.0.2.20:8088/description\r\n"
            f"ST: {st}\r\nUSN: uuid:x::{st}\r\n\r\n").encode()


class ParseMdns(unittest.TestCase):
    def test_every_field_of_the_hubs_answer(self):
        self.assertEqual(hd.parse_mdns(answer(), "198.51.100.1"),
                         [hd.FoundHub(hd.NG, "192.0.2.10", "Living Room", "4.1.0")])

    def test_an_empty_txt_name_shows_the_instance_name(self):
        hub, = hd.parse_mdns(answer(entries={**TXT, "name": ""}), "192.0.2.10")
        self.assertEqual(hub.name, "Living Room")

    def test_no_a_record_takes_the_packets_source(self):
        hub, = hd.parse_mdns(answer(address=None), "192.0.2.11")
        self.assertEqual(hub.address, "192.0.2.11")

    def test_no_version_is_none(self):
        hub, = hd.parse_mdns(answer(entries={"name": "Den"}), "192.0.2.10")
        self.assertEqual((hub.name, hub.version), ("Den", None))

    def test_txt_keys_ignore_case_and_the_first_counts(self):
        hub, = hd.parse_mdns(answer(entries=["NAME=Den", "name=Other", "Ver=4.2.0"]), "192.0.2.10")
        self.assertEqual((hub.name, hub.version), ("Den", "4.2.0"))

    def test_control_characters_and_direction_marks_are_replaced(self):
        hub, = hd.parse_mdns(answer(entries={"name": "Den\x1b[31m\u202e", "ver": "4.1.0\n"}), "192.0.2.10")
        self.assertEqual((hub.name, hub.version), ("Den\ufffd[31m\ufffd", "4.1.0\ufffd"))

    def test_another_service_is_not_a_hub(self):
        self.assertEqual(hd.parse_mdns(answer(service="_http._tcp.local"), "192.0.2.10"), [])

    def test_a_query_is_not_an_answer(self):
        self.assertEqual(hd.parse_mdns(answer(flags=0), "192.0.2.10"), [])

    def test_malformed_packets_find_nothing(self):
        good = answer()
        for packet in (good[:40], good[:-3], b"\x00" * 5, b""):
            with self.subTest(length=len(packet)):
                self.assertEqual(hd.parse_mdns(packet, "192.0.2.10"), [])

    def test_a_pointer_loop_finds_nothing(self):
        loop = struct.pack("!6H", 0, 0x8400, 0, 1, 0, 0) + b"\xc0\x0c" + struct.pack("!HHIH", 12, 1, 120, 2) + b"\xc0\x0c"
        self.assertEqual(hd.parse_mdns(loop, "192.0.2.10"), [])

    def test_the_query_asks_for_the_service(self):
        query = hd.mdns_query()
        qid, flags, questions = struct.unpack("!3H", query[:6])
        self.assertEqual((qid, flags, questions), (hd.QUERY_ID, 0, 1))
        self.assertEqual(hd.read_name(query, 12), (SERVICE, len(query) - 4))
        self.assertEqual(struct.unpack("!2H", query[-4:]), (hd.TYPE_PTR, 1))


class Ssdp(unittest.TestCase):
    def test_only_a_reply_for_the_harmony_device_type(self):
        self.assertTrue(hd.is_harmony_ssdp(ssdp_reply()))
        self.assertTrue(hd.is_harmony_ssdp(ssdp_reply(hd.SSDP_URN.upper())))
        self.assertFalse(hd.is_harmony_ssdp(ssdp_reply("upnp:rootdevice")))
        self.assertFalse(hd.is_harmony_ssdp(ssdp_reply(status="NOTIFY * HTTP/1.1")))
        self.assertFalse(hd.is_harmony_ssdp(b"\xff\xfe"))

    def test_the_search_names_the_device_type(self):
        self.assertIn(f"ST: {hd.SSDP_URN}\r\n".encode(), hd.ssdp_search())
        self.assertTrue(hd.ssdp_search().startswith(b"M-SEARCH * HTTP/1.1\r\n"))

    def test_a_stock_hub_gives_its_name_and_firmware(self):
        reply = {"code": 200, "data": {"hubName": "Den\x07", "hubSwVersion": "4.15.600"}}
        with mock.patch.object(hd.root_hub_usb, "provision_info", return_value=reply) as info:
            self.assertEqual(hd.stock_hub("192.0.2.20"), hd.FoundHub(hd.STOCK, "192.0.2.20", "Den\ufffd", "4.15.600"))
        info.assert_called_once_with("192.0.2.20", timeout_s=hd.PROVISION_WAIT)

    def test_a_hub_whose_engine_refuses_is_still_a_hub(self):
        for reply in ({"code": "417"}, {"code": 200, "data": "x"}, {"code": 200, "data": {"hubName": 5}}):
            with self.subTest(reply=reply), mock.patch.object(hd.root_hub_usb, "provision_info", return_value=reply):
                self.assertEqual(hd.stock_hub("192.0.2.20"), hd.FoundHub(hd.STOCK, "192.0.2.20", "Harmony Hub"))

    def test_no_local_api_is_not_a_hub(self):
        with mock.patch.object(hd.root_hub_usb, "provision_info", return_value=None):
            self.assertIsNone(hd.stock_hub("192.0.2.20"))


class Responder:
    """A UDP socket on loopback that sends replies(packet) back to each question it gets"""

    def __init__(self, test: unittest.TestCase, replies):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.settimeout(0.1)
        self.address = self.sock.getsockname()
        self.replies = replies
        self.asked: list[bytes] = []
        self.done = threading.Event()
        thread = threading.Thread(target=self.serve, daemon=True)
        thread.start()
        test.addCleanup(lambda: (self.done.set(), thread.join(), self.sock.close()))

    def serve(self):
        while not self.done.is_set():
            try:
                packet, sender = self.sock.recvfrom(9000)
            except OSError:
                continue
            self.asked.append(packet)
            for reply in self.replies(packet):
                self.sock.sendto(reply, sender)


class Search(unittest.TestCase):
    def search(self, mdns=(), ssdp=(), stock=None, **kwargs):
        """discover() against loopback responders that answer with the given packets; stock: the
        addresses identify() takes for a stock Hub"""
        self.mdns = Responder(self, lambda _: mdns)
        self.ssdp = Responder(self, lambda _: ssdp)
        self.identified: list[str] = []

        def identify(address):
            self.identified.append(address)
            return hd.FoundHub(hd.STOCK, address, "Annex", "4.15.600") if address in (stock or ()) else None

        wait = FOUND_WAIT if mdns or ssdp else WAIT
        return hd.discover(wait, mdns_to=self.mdns.address, ssdp_to=self.ssdp.address, sources=[None],
                           identify=identify, **kwargs)

    def test_no_answer_finds_nothing_after_the_wait(self):
        start = time.monotonic()
        self.assertEqual(self.search(), [])
        self.assertGreaterEqual(time.monotonic() - start, WAIT)
        self.assertEqual(self.mdns.asked, [hd.mdns_query()])
        self.assertEqual(self.ssdp.asked, [hd.ssdp_search()])

    def test_several_hubs_harmony_ng_first_then_by_name_whatever_its_case(self):
        found = self.search(mdns=[answer(f"b.{SERVICE}", {"name": "Bedroom"}, "192.0.2.12"),
                                  answer(f"a.{SERVICE}", {"name": "attic", "ver": "4.0.0"}, "192.0.2.11")],
                            ssdp=[ssdp_reply()], stock=["127.0.0.1"])
        self.assertEqual(found, [hd.FoundHub(hd.NG, "192.0.2.11", "attic", "4.0.0"),
                                 hd.FoundHub(hd.NG, "192.0.2.12", "Bedroom"),
                                 hd.FoundHub(hd.STOCK, "127.0.0.1", "Annex", "4.15.600")])

    def test_a_harmony_ng_hub_that_answers_ssdp_too_is_listed_once(self):
        found = self.search(mdns=[answer(address=None)], ssdp=[ssdp_reply()], stock=["127.0.0.1"])
        self.assertEqual(found, [hd.FoundHub(hd.NG, "127.0.0.1", "Living Room", "4.1.0")])
        self.assertEqual(self.identified, [], "its local API is not asked")

    def test_a_host_that_answers_ssdp_but_is_not_a_hub_is_left_out(self):
        self.assertEqual(self.search(ssdp=[ssdp_reply(), ssdp_reply()]), [])
        self.assertEqual(self.identified, ["127.0.0.1"], "asked once, however many replies it sent")

    def test_other_ssdp_replies_are_not_checked(self):
        self.assertEqual(self.search(ssdp=[ssdp_reply("upnp:rootdevice")], stock=["127.0.0.1"]), [])
        self.assertEqual(self.identified, [])

    def test_two_answers_for_one_address_are_one_hub(self):
        found = self.search(mdns=[answer(entries={"name": "Old"}), answer(entries={"name": "New"})])
        self.assertEqual(found, [hd.FoundHub(hd.NG, "192.0.2.10", "New")])

    def test_a_malformed_answer_does_not_hide_the_others(self):
        found = self.search(mdns=[b"\x00\x01garbage", answer()])
        self.assertEqual([hub.address for hub in found], ["192.0.2.10"])

    def test_one_protocol_alone(self):
        self.mdns = Responder(self, lambda _: [answer()])
        found = hd.discover(FOUND_WAIT, mdns_to=self.mdns.address, ssdp_to=None, sources=[None])
        self.assertEqual([hub.address for hub in found], ["192.0.2.10"])

    def test_the_sockets_are_closed(self):
        opened = []
        real = hd.udp_socket
        with mock.patch.object(hd, "udp_socket", side_effect=lambda ttl: opened.append(real(ttl)) or opened[-1]):
            self.search()
        self.assertEqual([sock.fileno() for sock in opened], [-1, -1])


class NgHubAt(unittest.TestCase):
    def ask(self, replies):
        responder = Responder(self, lambda _: replies)
        return hd.ng_hub_at("127.0.0.1", FOUND_WAIT if replies else WAIT, port=responder.address[1]), responder

    def test_the_hub_at_that_address(self):
        hub, responder = self.ask([answer(address="127.0.0.1")])
        self.assertEqual(hub, hd.FoundHub(hd.NG, "127.0.0.1", "Living Room", "4.1.0"))
        self.assertEqual(responder.asked, [hd.mdns_query()])

    def test_an_answer_for_another_address_is_not_that_hub(self):
        self.assertIsNone(self.ask([answer(address="192.0.2.99")])[0])

    def test_no_answer(self):
        self.assertIsNone(self.ask([])[0])

    def test_a_host_name_is_asked_at_its_address(self):
        responder = Responder(self, lambda _: [answer(address="127.0.0.1")])
        hub = hd.ng_hub_at("localhost", FOUND_WAIT, port=responder.address[1])
        self.assertEqual(hub, hd.FoundHub(hd.NG, "127.0.0.1", "Living Room", "4.1.0"))

    def test_a_name_that_does_not_resolve_asks_nothing(self):
        with mock.patch.object(hd, "discover") as discover:
            self.assertIsNone(hd.ng_hub_at("no-such-hub.invalid"))
        discover.assert_not_called()

    def test_it_asks_port_5353_of_the_address_and_no_ssdp(self):
        with mock.patch.object(hd, "discover", return_value=[]) as discover:
            hd.ng_hub_at("192.0.2.10")
        discover.assert_called_once_with(1.5, mdns_to=("192.0.2.10", 5353), ssdp_to=None, sources=[None])


class Interfaces(unittest.TestCase):
    def test_each_interface_gets_the_question_and_a_refusal_is_left_out(self):
        sock = mock.Mock()
        sock.setsockopt.side_effect = [None, OSError("no such interface"), None]
        hd.send_all(sock, b"q", ("224.0.0.251", 5353), ["192.0.2.1", "198.51.100.1", "203.0.113.1", None])
        self.assertEqual([c.args[2] for c in sock.setsockopt.call_args_list],
                         [socket.inet_aton(a) for a in ("192.0.2.1", "198.51.100.1", "203.0.113.1")])
        self.assertEqual(sock.sendto.call_count, 3, "all but the refused one; None: the default interface")

    def test_a_send_that_fails_does_not_stop_the_others(self):
        sock = mock.Mock()
        sock.sendto.side_effect = [OSError("unreachable"), None]
        hd.send_all(sock, b"q", ("224.0.0.251", 5353), ["192.0.2.1", "198.51.100.1"])
        self.assertEqual(sock.sendto.call_count, 2)

    def test_no_address_means_the_default_interface(self):
        with mock.patch.object(hd.root_hub_usb, "local_ipv4_addresses", return_value=[]):
            self.assertEqual(hd.interfaces(), [None])
        with mock.patch.object(hd.root_hub_usb, "local_ipv4_addresses", return_value=["192.0.2.1"]):
            self.assertEqual(hd.interfaces(), ["192.0.2.1"])

    def test_local_addresses_leave_out_loopback_and_link_local(self):
        with mock.patch.object(socket, "gethostbyname_ex",
                               return_value=("h", [], ["127.0.0.1", "169.254.3.4", "192.0.2.1", "198.51.100.7"])), \
                mock.patch.object(socket, "socket") as sock:
            sock.return_value.getsockname.return_value = ("192.0.2.1", 1)
            self.assertEqual(hd.root_hub_usb.local_ipv4_addresses(), ["192.0.2.1", "198.51.100.7"])


class Describe(unittest.TestCase):
    def test_one_line_per_kind(self):
        self.assertEqual(hd.describe(hd.FoundHub(hd.NG, "192.0.2.10", "Den", "4.1.0")),
                         "Den at 192.0.2.10 (Harmony-NG 4.1.0)")
        self.assertEqual(hd.describe(hd.FoundHub(hd.STOCK, "192.0.2.20", "Harmony Hub")),
                         "Harmony Hub at 192.0.2.20 (stock firmware)")


if __name__ == "__main__":
    unittest.main()
