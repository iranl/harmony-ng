#!/usr/bin/env python3
"""Find the Harmony Hubs on the local network, read-only, in a few seconds.

Two questions go out at once, on every IPv4 interface, and the answers are read for WAIT seconds:
  mDNS   a Hub on Harmony-NG answers the DNS-SD query for _harmony-ng._tcp.local. (docs/API.md
         1.11) with its TXT record: name, firmware version (ver). The query is a "legacy unicast"
         one (RFC 6762 6.7, sent from a port other than 5353): the Hub answers this computer
         alone, with the PTR, SRV, TXT and A records in one packet.
  SSDP   a stock Hub answers an M-SEARCH for urn:myharmony-com:device:harmony:1, as Home
         Assistant's core integration finds it. Its local API on 8088 then gives its name and
         firmware (root_hub_usb.provision_info); an SSDP answer without that API is not a Hub.
Harmony-NG's Logitech shim (docs/API.md 1.12) answers SSDP too: an address that answered mDNS is
a Harmony-NG Hub. IPv4 only: the Hub has no IPv6 address records.

install_hub.py runs it (--discover, and the detect step when no address is given).
"""

from __future__ import annotations

import concurrent.futures
import dataclasses
import select
import socket
import struct
import time
import unicodedata
from collections.abc import Callable, Iterable

import root_hub_usb

SERVICE = "_harmony-ng._tcp.local"
MDNS = ("224.0.0.251", 5353)
SSDP = ("239.255.255.250", 1900)
SSDP_URN = "urn:myharmony-com:device:harmony:1"
WAIT = 2.0              # seconds the answers are read for: the Hub answers within a few ms
PROVISION_WAIT = 3.0    # seconds a stock Hub's local API has to give its name and firmware
QUERY_ID = 0x4E47       # a legacy unicast answer carries the query's id back
TYPE_A, TYPE_PTR, TYPE_TXT, TYPE_SRV = 1, 12, 16, 33
NG, STOCK = "ng", "stock"


@dataclasses.dataclass(frozen=True)
class FoundHub:
    """A Hub that answered: ng (Harmony-NG, by mDNS) or stock (by SSDP), its IPv4 address, the name
    it gives and its firmware version (None when it gives none). Its unit id is not kept: it is
    never shown or logged."""
    kind: str
    address: str
    name: str
    version: str | None = None


def shown(value: str) -> str:
    """value from the network with its control and format characters (escape sequences, direction
    marks) replaced by U+FFFD, trimmed: it is printed on a terminal and shown in the window"""
    return "".join("\ufffd" if unicodedata.category(c) in ("Cc", "Cf") else c for c in value).strip()


# ---- mDNS -------------------------------------------------------------------------------------
def mdns_query() -> bytes:
    """The legacy unicast DNS-SD query for SERVICE: one PTR question, class IN"""
    name = b"".join(bytes([len(label)]) + label.encode() for label in SERVICE.split(".")) + b"\0"
    return struct.pack("!6H", QUERY_ID, 0, 1, 0, 0, 0) + name + struct.pack("!2H", TYPE_PTR, 1)


def read_name(packet: bytes, pos: int) -> tuple[str, int]:
    """The DNS name at pos (compression pointers followed) and the position after it; ValueError on
    a loop, IndexError past the end"""
    labels: list[str] = []
    end = None
    for _ in range(128):   # a name has at most 127 labels: more is a pointer loop
        length = packet[pos]
        if length & 0xC0 == 0xC0:
            end = pos + 2 if end is None else end
            pos = (length & 0x3F) << 8 | packet[pos + 1]
            continue
        if length == 0:
            return ".".join(labels), pos + 1 if end is None else end
        labels.append(packet[pos + 1:pos + 1 + length].decode("utf-8", "replace"))
        pos += 1 + length
    raise ValueError("DNS name pointer loop")


def read_txt(rdata: bytes) -> dict[str, str]:
    """The key=value strings of a TXT record, keys lower case; the first of two equal keys counts
    (RFC 6763 6.4)"""
    entries: dict[str, str] = {}
    pos = 0
    while pos < len(rdata):
        item = rdata[pos + 1:pos + 1 + rdata[pos]].decode("utf-8", "replace")
        pos += 1 + rdata[pos]
        key, _, value = item.partition("=")
        entries.setdefault(key.lower(), value)
    return entries


def read_records(packet: bytes) -> list[tuple[str, int, bytes, int]]:
    """Every resource record of a DNS answer: (name, type, rdata, position of rdata)"""
    _, flags, questions, *counts = struct.unpack("!6H", packet[:12])
    if not flags & 0x8000:
        return []   # a query (another computer's), not an answer
    pos = 12
    for _ in range(questions):
        pos = read_name(packet, pos)[1] + 4
    records = []
    for _ in range(sum(counts)):
        name, pos = read_name(packet, pos)
        rtype, _, _, length = struct.unpack("!HHIH", packet[pos:pos + 10])
        pos += 10
        if pos + length > len(packet):
            raise IndexError("record past the end of the packet")
        records.append((name.lower(), rtype, packet[pos:pos + length], pos))
        pos += length
    return records


def parse_mdns(packet: bytes, source: str) -> list[FoundHub]:
    """The Harmony-NG Hubs a DNS-SD answer names; [] for anything else or a malformed packet. The
    address is the A record of the SRV host, else the packet's source; the name is TXT name, else
    the instance name."""
    try:
        records = read_records(packet)
        instances = [read_name(packet, pos)[0] for name, rtype, _, pos in records
                     if rtype == TYPE_PTR and name == SERVICE.lower()]
        hosts = {name: read_name(packet, pos + 6)[0].lower() for name, rtype, rdata, pos in records
                 if rtype == TYPE_SRV and len(rdata) > 6}
        txts = {name: read_txt(rdata) for name, rtype, rdata, _ in records if rtype == TYPE_TXT}
        addresses = {name: socket.inet_ntoa(rdata) for name, rtype, rdata, _ in records
                     if rtype == TYPE_A and len(rdata) == 4}
    except (IndexError, ValueError, struct.error):
        return []
    hubs = []
    for instance in dict.fromkeys(instances):
        txt = txts.get(instance.lower(), {})
        address = addresses.get(hosts.get(instance.lower(), ""), source)
        label = instance[:-len(SERVICE) - 1] if instance.lower().endswith("." + SERVICE.lower()) else instance
        name = shown(txt.get("name", "")) or shown(label)
        hubs.append(FoundHub(NG, address, name, shown(txt.get("ver", "")) or None))
    return hubs


# ---- SSDP -------------------------------------------------------------------------------------
def ssdp_search() -> bytes:
    return (f"M-SEARCH * HTTP/1.1\r\nHOST: {SSDP[0]}:{SSDP[1]}\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\n"
            f"ST: {SSDP_URN}\r\n\r\n").encode()


def is_harmony_ssdp(packet: bytes) -> bool:
    """Whether packet is an M-SEARCH reply (HTTP 200) for the Harmony Hub's device type"""
    lines = packet.decode("utf-8", "replace").split("\r\n")
    if not lines[0].upper().startswith("HTTP/1.1 200"):
        return False
    headers = {k.strip().upper(): v.strip() for k, _, v in (ln.partition(":") for ln in lines[1:])}
    return headers.get("ST", "").lower() == SSDP_URN


def stock_hub(address: str, wait: float = PROVISION_WAIT) -> FoundHub | None:
    """The stock Hub at address, by its local API's provisioning answer; None when the API does not
    answer there (another device that answered SSDP)"""
    answer = root_hub_usb.provision_info(address, timeout_s=wait)
    if answer is None:
        return None
    data = answer.get("data") if isinstance(answer.get("data"), dict) else {}
    name, version = (data.get(k) if isinstance(data.get(k), str) else "" for k in ("hubName", "hubSwVersion"))
    return FoundHub(STOCK, address, shown(name) or "Harmony Hub", shown(version) or None)


# ---- the search -------------------------------------------------------------------------------
def interfaces() -> list[str | None]:
    """The local IPv4 addresses to send from (one per interface), or [None] for the default one"""
    return root_hub_usb.local_ipv4_addresses() or [None]


def send_all(sock: socket.socket, packet: bytes, to: tuple[str, int], sources: Iterable[str | None]) -> None:
    """packet to `to`, out of each interface (IP_MULTICAST_IF); an interface that refuses it is
    left out"""
    for source in sources:
        try:
            if source:
                sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(source))
            sock.sendto(packet, to)
        except OSError:
            continue


def udp_socket(ttl: int) -> socket.socket:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, ttl)
    sock.bind(("", 0))
    return sock


def answers(socks: dict[socket.socket, str], wait: float) -> Iterable[tuple[str, bytes, str]]:
    """(protocol, packet, source address) of every answer until wait has passed"""
    deadline = time.monotonic() + wait
    while (left := deadline - time.monotonic()) > 0:
        for sock in select.select(list(socks), [], [], left)[0]:
            try:
                packet, (source, _) = sock.recvfrom(9000)
            except OSError:   # an ICMP error from an earlier send
                continue
            yield socks[sock], packet, source


def discover(wait: float = WAIT, mdns_to: tuple[str, int] | None = MDNS, ssdp_to: tuple[str, int] | None = SSDP,
             sources: Iterable[str | None] | None = None,
             identify: Callable[[str], FoundHub | None] = stock_hub) -> list[FoundHub]:
    """The Hubs that answered within wait (then up to PROVISION_WAIT for the stock Hubs' API),
    Harmony-NG first, then by name and address; one per address. mdns_to / ssdp_to: where the
    questions go (None: not asked); identify: the check of an SSDP answer."""
    sources = list(interfaces() if sources is None else sources)
    socks: dict[socket.socket, str] = {}
    ng: dict[str, FoundHub] = {}
    ssdp: list[str] = []
    try:
        for protocol, to, packet, ttl in (("mdns", mdns_to, mdns_query(), 255), ("ssdp", ssdp_to, ssdp_search(), 2)):
            if to:
                sock = udp_socket(ttl)
                socks[sock] = protocol
                send_all(sock, packet, to, sources)
        for protocol, packet, source in answers(socks, wait):
            if protocol == "mdns":
                ng.update((hub.address, hub) for hub in parse_mdns(packet, source))
            elif is_harmony_ssdp(packet) and source not in ssdp:
                ssdp.append(source)
    finally:
        for sock in socks:
            sock.close()
    candidates = [address for address in ssdp if address not in ng]
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(8, len(candidates)))) as pool:
        stock = [hub for hub in pool.map(identify, candidates) if hub and hub.address not in ng]
    return sorted([*ng.values(), *stock], key=lambda hub: (hub.kind != NG, hub.name.casefold(), hub.address))


def ng_hub_at(host: str, wait: float = 1.5, port: int = MDNS[1]) -> FoundHub | None:
    """The Harmony-NG Hub at host (an address or a name such as harmony-ng.local), asked directly
    (a unicast mDNS query to its port 5353), or None when no Harmony-NG Hub answers there or the
    name does not resolve"""
    try:
        address = socket.gethostbyname(host)
    except OSError:
        return None
    return next((hub for hub in discover(wait, mdns_to=(address, port), ssdp_to=None, sources=[None])
                 if hub.address == address), None)


def describe(hub: FoundHub) -> str:
    """One line for the command line"""
    firmware = f"Harmony-NG {hub.version or ''}" if hub.kind == NG else f"stock firmware {hub.version or ''}"
    return f"{hub.name} at {hub.address} ({firmware.strip()})"

