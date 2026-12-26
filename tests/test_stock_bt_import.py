#!/usr/bin/env python3
"""Bluetooth pairings and patch files from the stock partition backup (tools/stock_images.py,
tools/stock_bt_import.py).

The images are built here, small: a JFFS2 data partition (big endian, zlib, as the stock Hub's)
and a SquashFS 4.0 root compressed as the stock firmware is (5 LZMA property bytes, then the raw
stream). No network: the Hub of `apply` is a stand-in that keeps its files in a dict.
"""

from __future__ import annotations

import contextlib
import io
import lzma
import pathlib
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))

import stock_bt_import as sbi  # noqa: E402
import stock_images as si  # noqa: E402


# --- image builders ----------------------------------------------------------------------------

def crc(data: bytes) -> int:
    return zlib.crc32(data, 0xFFFFFFFF) ^ 0xFFFFFFFF


def jffs2_node(kind: int, body: bytes) -> bytes:
    """A node, big endian, with its header CRC; body is what follows the 12-byte header."""
    head = struct.pack(">HHI", 0x1985, kind, 12 + len(body))
    raw = head + struct.pack(">I", crc(head)) + body
    return raw + b"\xff" * (-len(raw) % 4)


def jffs2_dirent(pino: int, ino: int, name: str, version: int, dtype: int) -> bytes:
    raw_name = name.encode()
    fields = struct.pack(">IIIIBBH", pino, version, ino, 0, len(raw_name), dtype, 0)
    head = struct.pack(">HHI", 0x1985, 0xE001, 40 + len(raw_name))
    node_crc = crc(head + struct.pack(">I", crc(head)) + fields)
    return jffs2_node(0xE001, fields + struct.pack(">II", node_crc, crc(raw_name)) + raw_name)


def jffs2_inode(ino: int, data: bytes, version: int, offset: int = 0, isize: int | None = None,
                compr: int = 6) -> bytes:
    packed = zlib.compress(data) if compr == 6 else data
    fields = struct.pack(">IIIHHIIIIIIIBBH", ino, version, 0o100644, 0, 0,
                         len(data) + offset if isize is None else isize, 0, 0, 0, offset, len(packed),
                         len(data), compr, 0, 0)
    head = struct.pack(">HHI", 0x1985, 0xE002, 68 + len(packed))
    node_crc = crc(head + struct.pack(">I", crc(head)) + fields)
    return jffs2_node(0xE002, fields + struct.pack(">II", crc(packed), node_crc) + packed)


def jffs2(entries: list[tuple]) -> bytes:
    """Nodes, big endian: ("dir", pino, ino, name[, version]), ("file", pino, ino, name, data
    [, version]), ("gone", pino, name, version): a dirent of inode 0 deletes the name; raw bytes
    are taken as they are. Padded to whole 64 KiB erase blocks."""
    out = b""
    for e in entries:
        if isinstance(e, bytes):
            out += e
        elif e[0] == "gone":
            _, pino, name, version = e
            out += jffs2_dirent(pino, 0, name, version, 8)
        elif e[0] == "dir":
            out += jffs2_dirent(e[1], e[2], e[3], e[4] if len(e) > 4 else 1, 4)
        else:
            version = e[5] if len(e) > 5 else 1
            out += jffs2_dirent(e[1], e[2], e[3], version, 8) + jffs2_inode(e[2], e[4], version)
    return out + b"\xff" * (-len(out) % 0x10000 or 0x10000)


def lzma_block(data: bytes) -> bytes:
    filters = [{"id": lzma.FILTER_LZMA1, "dict_size": 1 << 16}]
    props = lzma._encode_filter_properties(filters[0])  # type: ignore[attr-defined]
    return props + lzma.compress(data, format=lzma.FORMAT_RAW, filters=filters)


def squashfs(tree: dict, block_size: int = 4096) -> bytes:
    """tree: name -> bytes (a file) or dict (a directory). Data blocks LZMA as the stock image's;
    metadata stored uncompressed."""
    data = bytearray(b"\0" * 96)
    inodes = bytearray()
    dirs = bytearray()
    counter = [0]

    def add_inode(raw: bytes) -> int:
        ref = len(inodes)
        inodes.extend(raw)
        return ref

    def build(node: dict, parent: int) -> tuple[int, int]:
        entries = []
        for name in sorted(node):
            child = node[name]
            counter[0] += 1
            number = counter[0]
            if isinstance(child, dict):
                ref, _ = build(child, number)
                entries.append((name, ref, 1, number))
            else:
                start = len(data)
                sizes = []
                for i in range(0, len(child), block_size):
                    block = lzma_block(child[i:i + block_size])
                    data.extend(block)
                    sizes.append(len(block))
                head = struct.pack("<HHHHII", 2, 0o644, 0, 0, 0, number)
                ref = add_inode(head + struct.pack("<4I", start, 0xFFFFFFFF, 0, len(child))
                                + struct.pack(f"<{len(sizes)}I", *sizes))
                entries.append((name, ref, 2, number))
        listing = b""
        if entries:
            listing = struct.pack("<III", len(entries) - 1, 0, entries[0][3])
            for name, ref, kind, number in entries:
                listing += struct.pack("<HhHH", ref, number - entries[0][3], kind, len(name) - 1) + name.encode()
        offset = len(dirs)
        dirs.extend(listing)
        counter[0] += 1
        head = struct.pack("<HHHHII", 1, 0o755, 0, 0, 0, counter[0])
        return add_inode(head + struct.pack("<IIHHI", 0, 2, len(listing) + 3, offset, parent)), offset

    root, _ = build(tree, 0)
    assert len(inodes) < 8192 and len(dirs) < 8192
    inode_table = len(data)
    data.extend(struct.pack("<H", 0x8000 | len(inodes)) + inodes)
    dir_table = len(data)
    data.extend(struct.pack("<H", 0x8000 | len(dirs)) + dirs)
    end = len(data)
    struct.pack_into("<5I6H8Q", data, 0, 0x73717368, counter[0], 0, block_size, 0, 2, 12, 0, 1, 4, 0,
                     root, end, end, 0xFFFFFFFFFFFFFFFF, inode_table, dir_table, end, 0xFFFFFFFFFFFFFFFF)
    return bytes(data)


ADAPTER = "00:11:22:33:44:55"           # made up
OTHER_ADAPTER = "00:11:22:33:44:66"
KEY_A = "00112233445566778899AABBCCDDEEFF"
LINKKEYS = f"AA:BB:CC:00:00:01 {KEY_A} 4 0\naa:bb:cc:00:00:02 {'01' * 16} 5 0\nbroken line\n" \
           f"AA:BB:CC:00:00:03 {'00' * 16} 4 0\n"
PSR = b"&01ef = 0001\n" * 900


def stock_data() -> bytes:
    # the newer linkkeys node first, the older one last: the version decides, not the order
    return jffs2([
        ("dir", 1, 2, "var"), ("dir", 2, 3, "lib"), ("dir", 3, 4, "bluetooth"), ("dir", 4, 5, ADAPTER),
        ("file", 5, 6, "linkkeys", LINKKEYS.encode(), 2),
        ("file", 5, 6, "linkkeys", b"stale", 1),
        ("file", 5, 7, "names", b"AA:BB:CC:00:00:01 Fire TV\n"),
        ("file", 5, 8, "lastused", b"x"),
        ("gone", 5, "lastused", 2),
        ("dir", 1, 9, "lib"), ("dir", 9, 10, "firmware"),
        ("file", 10, 11, ".wh.csr8811-a06.psr", b""),
    ])


def stock_root() -> bytes:
    return squashfs({"lib": {"firmware": {"csr8811-a06.psr": b"old", "csr8811-a08.psr": PSR,
                                          "cc2544.bin": b"rf"}},
                     "etc": {"bluetooth": {"main.conf": b"[General]\n"}}})


class ImagesTest(unittest.TestCase):
    def test_jffs2_newest_version_and_deleted_names(self):
        image = si.Jffs2(stock_data())
        base = f"/var/lib/bluetooth/{ADAPTER}"
        self.assertEqual(image.read(f"{base}/linkkeys"), LINKKEYS.encode())
        self.assertEqual(image.listdir(base), ["linkkeys", "names"])
        self.assertFalse(image.isfile(f"{base}/lastused"))
        with self.assertRaises(FileNotFoundError):
            image.read("/nothing")

    def test_jffs2_skips_a_node_whose_crc_fails(self):
        base = [("dir", 1, 2, "f")]
        newest = jffs2_inode(3, b"new data", 2)
        half = newest[:-8] + b"\xff" * 8          # written only half when the power went
        image = si.Jffs2(jffs2(base + [("file", 2, 3, "k", b"old data", 1), half]))
        self.assertEqual(image.read("/f/k"), b"old data")
        self.assertEqual(image.skipped, 1)
        # one bit flipped in a zlib node: skipped, not a traceback; in an uncompressed one: skipped,
        # not read as wrong data
        for compr in (6, 0):
            node = bytearray(jffs2_inode(3, b"abcdefgh" * 8, 2, compr=compr))
            node[80] ^= 0x10
            image = si.Jffs2(jffs2(base + [("file", 2, 3, "k", b"old data", 1), bytes(node)]))
            self.assertEqual(image.read("/f/k"), b"old data")
        # a damaged name or dirent
        dirent = bytearray(jffs2_dirent(2, 4, "gone", 1, 8))
        dirent[-1] ^= 1
        self.assertFalse(si.Jffs2(jffs2(base + [bytes(dirent), jffs2_inode(4, b"x", 1)])).isfile("/f/gone"))

    def test_jffs2_reads_offsets_holes_and_rtime(self):
        image = si.Jffs2(jffs2([("dir", 1, 2, "f"), jffs2_dirent(2, 3, "k", 1, 8),
                                jffs2_inode(3, b"tail", 2, offset=6),
                                jffs2_inode(3, b"", 3, isize=12, compr=1),
                                jffs2_inode(3, b"he", 1)]))
        self.assertEqual(image.read("/f/k"), b"he\0\0\0\0tail\0\0")
        self.assertEqual(si._rtime(bytes([ord("a"), 0, ord("b"), 0, ord("a"), 2]), 5), b"ababa")

    def test_jffs2_refuses_a_cut_image(self):
        with self.assertRaises(si.ImageError):
            si.Jffs2(stock_data()[:5000])
        with self.assertRaises(si.ImageError):
            si.Jffs2(b"\xff" * 0x10000)

    def test_squashfs_stock_lzma(self):
        image = si.SquashFs(stock_root())
        self.assertEqual(image.listdir("/lib/firmware"), ["cc2544.bin", "csr8811-a06.psr", "csr8811-a08.psr"])
        self.assertEqual(image.read("/lib/firmware/csr8811-a08.psr"), PSR)   # several blocks
        self.assertEqual(image.read("/etc/bluetooth/main.conf"), b"[General]\n")
        self.assertFalse(image.isfile("/lib/firmware"))

    def test_squashfs_refuses_a_cut_image(self):
        with self.assertRaises(si.ImageError):
            si.SquashFs(stock_root()[:200])
        with self.assertRaises(si.ImageError):
            si.SquashFs(b"\0" * 200)
        with self.assertRaises(si.ImageError):   # block size 0: a damaged header
            si.SquashFs(stock_root()[:12] + b"\0" * 4 + stock_root()[16:])

    def test_data_over_root_with_whiteouts(self):
        system = si.StockSystem(si.Jffs2(stock_data()), si.SquashFs(stock_root()))
        self.assertEqual(system.listdir("/lib/firmware"), ["cc2544.bin", "csr8811-a08.psr"])
        self.assertFalse(system.isfile("/lib/firmware/csr8811-a06.psr"))
        self.assertEqual(system.read("/lib/firmware/csr8811-a08.psr"), PSR)

    def test_whiteouts_and_opaque_folders_on_the_way(self):
        root = si.SquashFs(stock_root())
        for hiding in ([("file", 1, 2, ".wh.lib", b"")],
                       [("dir", 1, 2, "lib"), ("file", 2, 3, ".wh.firmware", b"")],
                       [("dir", 1, 2, "lib"), ("file", 2, 3, ".wh..wh..opq", b"")],
                       [("dir", 1, 2, "lib"), ("dir", 2, 3, "firmware"), ("file", 3, 4, ".wh..wh..opq", b"")]):
            system = si.StockSystem(si.Jffs2(jffs2(hiding)), root)
            self.assertFalse(system.isfile("/lib/firmware/csr8811-a08.psr"), hiding)
            self.assertEqual(system.listdir("/lib/firmware"), [], hiding)
            with self.assertRaises(FileNotFoundError):
                system.read("/lib/firmware/csr8811-a08.psr")
        system = si.StockSystem(si.Jffs2(jffs2([("file", 1, 2, ".wh.etc", b"")])), root)
        self.assertTrue(system.isfile("/lib/firmware/csr8811-a08.psr"))


class BackupTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.folder = pathlib.Path(self.tmp.name)
        (self.folder / "data.bin").write_bytes(stock_data())
        (self.folder / "root.bin").write_bytes(stock_root())

    def tearDown(self):
        self.tmp.cleanup()

    def test_reads_keys_names_and_patches(self):
        stock = sbi.read_backup(self.folder)
        self.assertEqual(list(stock.adapters), [ADAPTER])
        self.assertEqual([(k.addr, k.key_type, k.name) for k in stock.keys],
                         [("AA:BB:CC:00:00:01", 4, "Fire TV"), ("AA:BB:CC:00:00:02", 5, "")])
        self.assertEqual(stock.keys[0].key, bytes.fromhex(KEY_A))
        self.assertEqual(list(stock.patches), ["csr8811-a08.psr"])   # a06 is hidden by its whiteout

    def test_export_writes_a_store_hub_btstack_reads(self):
        out = self.folder / "out"
        with contextlib.redirect_stdout(io.StringIO()):
            sbi.main(["export", str(self.folder), "--out", str(out)])
        self.assertEqual((out / "btstack_keys.tlv").stat().st_mode & 0o777, 0o600)
        tags = sbi.tlv_parse((out / "btstack_keys.tlv").read_bytes())
        self.assertEqual(sorted(tags), [0x42544C00, 0x42544C01])
        entry = tags[0x42544C00]
        self.assertEqual(len(entry), 32)
        self.assertEqual(entry[:4], b"\0\0\0\x01")                         # seq_nr
        self.assertEqual(entry[4:10].hex().upper(), "AABBCC000001")        # bd_addr
        self.assertEqual(entry[10:26], bytes.fromhex(KEY_A))               # link key
        self.assertEqual(entry[28:], b"\0\0\0\x04")                        # link key type
        self.assertEqual((out / "csr8811-a08.psr").read_bytes(), PSR)


class MergeTest(unittest.TestCase):
    def key(self, n: int) -> sbi.LinkKey:
        return sbi.LinkKey(f"AA:BB:CC:00:00:{n:02X}", bytes([n]) * 16, 4)

    def test_keeps_the_hub_s_own_keys_and_tags(self):
        own = sbi.entry_pack(self.key(1), 7)
        store = sbi.tlv_write({0x534D4552: b"x" * 16, 0x42544C03: own})
        merge = sbi.merge_keys(store, [self.key(1), self.key(2)])
        self.assertEqual(merge.kept, ["AA:BB:CC:00:00:01"])
        self.assertEqual([k.addr for k in merge.added], ["AA:BB:CC:00:00:02"])
        tags = sbi.tlv_parse(merge.data)
        self.assertEqual(tags[0x534D4552], b"x" * 16)
        # the stock key first, the Hub's own after it: a later pairing pushes out the stock one
        self.assertEqual(tags[0x42544C00][:4], struct.pack(">I", 1))
        self.assertEqual(tags[0x42544C03], struct.pack(">I", 2) + own[4:])

    def test_a_full_store_pushes_out_a_stock_host_first(self):
        own = {0x42544C00 | i: sbi.entry_pack(self.key(100 + i), 50 + i) for i in range(2)}
        merge = sbi.merge_keys(sbi.tlv_write(own), [self.key(n) for n in range(14)])
        self.assertEqual(len(merge.added), 14)
        entries = {sbi.entry_addr(v): struct.unpack_from(">I", v)[0] for v in sbi.tlv_parse(merge.data).values()}
        lowest = min(entries, key=entries.get)   # what BTstack replaces at the next pairing
        self.assertEqual(lowest, "AA:BB:CC:00:00:00")
        self.assertEqual(sorted(entries.values())[-2:], [15, 16])
        self.assertEqual(entries["AA:BB:CC:00:00:64"], 15)
        self.assertEqual(entries["AA:BB:CC:00:00:65"], 16)

    def test_reads_tlv_as_btstack_does(self):
        raw = (sbi.TLV_MAGIC + struct.pack(">II", 0x42544C00, 3) + b"abc" + struct.pack(">II", 0x42544C00, 0)
               + struct.pack(">II", 0x42544C01, 2) + b"de")
        self.assertEqual(sbi.tlv_parse(raw), {0x42544C01: b"de"})
        self.assertEqual(sbi.tlv_parse(b"garbage"), {})

    def test_no_room_past_sixteen_hosts(self):
        store = sbi.tlv_write({0x42544C00 | i: sbi.entry_pack(self.key(100 + i), i) for i in range(16)})
        merge = sbi.merge_keys(store, [self.key(1)])
        self.assertEqual([k.addr for k in merge.no_room], ["AA:BB:CC:00:00:01"])
        self.assertEqual(merge.added, [])


def two_adapters() -> bytes:
    return jffs2([
        ("dir", 1, 2, "var"), ("dir", 2, 3, "lib"), ("dir", 3, 4, "bluetooth"),
        ("dir", 4, 5, ADAPTER), ("file", 5, 6, "linkkeys", f"AA:BB:CC:00:00:01 {KEY_A} 4 0\n".encode()),
        ("dir", 4, 7, OTHER_ADAPTER), ("file", 7, 8, "linkkeys", f"AA:BB:CC:00:00:09 {KEY_A} 4 0\n".encode()),
    ])


class ShHub(sbi.Hub):
    """A stand-in Hub that runs the tool's commands with sh, its /data, /tmp and /kernel6 in a
    temporary folder; hciconfig, killall, uname, sleep and sync are stubs."""

    def __init__(self, root: pathlib.Path, bt_addr: str | None = ADAPTER, kernel: str = "6.18.1"):
        self.root = root
        self.commands: list[str] = []
        self.fail_reads: set[str] = set()       # paths whose read answers as a lost link
        self.cut_pushes: set[str] = set()       # paths a copy to stops halfway
        self.before_kill = None                 # runs once just before the swap command
        for d in ("data/harmony", "tmp", "kernel6", "bin"):
            (root / d).mkdir(parents=True, exist_ok=True)
        hci = f'echo "hci0:  Type: Primary  Bus: UART"; echo "  BD Address: {bt_addr}  ACL MTU: 1021:8"' \
            if bt_addr else "exit 1"
        stubs = {"hciconfig": hci, "killall": f'echo "$@" >> "{root}/killall.log"',
                 "uname": f"echo {kernel}", "sleep": "true", "sync": "true"}
        for name, body in stubs.items():
            stub = root / "bin" / name
            stub.write_text(f"#!/bin/sh\n{body}\n")
            stub.chmod(0o755)

    def path(self, hub_path: str) -> pathlib.Path:
        return self.root / hub_path.lstrip("/")

    def map(self, cmd: str) -> str:
        return re.sub(r"(?<![\w.])/(data|tmp|kernel6)(?=/)", lambda m: f"{self.root}/{m.group(1)}", cmd)

    def run(self, cmd):
        self.commands.append(cmd)
        if any(f"cat {p}" in cmd for p in self.fail_reads):
            return subprocess.CompletedProcess(cmd, 255, b"", b"Connection reset")
        if "killall" in cmd and self.before_kill:
            hook, self.before_kill = self.before_kill, None
            hook()
        env = {"PATH": f"{self.root}/bin:/usr/bin:/bin"}
        return subprocess.run(["sh", "-c", self.map(cmd)], capture_output=True, env=env, timeout=60)

    def push(self, data, remote):
        target = self.path(remote)
        if remote in self.cut_pushes:
            target.write_bytes(data[:len(data) // 2])
            raise SystemExit(f"Error: copying to {remote}: broken pipe")
        target.write_bytes(data)


class ApplyTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def stock(self, data: bytes | None = None) -> sbi.StockBluetooth:
        with tempfile.TemporaryDirectory() as tmp:
            folder = pathlib.Path(tmp)
            (folder / "data.bin").write_bytes(data or stock_data())
            (folder / "root.bin").write_bytes(stock_root())
            return sbi.read_backup(folder)

    def hub(self, **kw) -> ShHub:
        return ShHub(self.root / "hub", **kw)

    def apply(self, hub: ShHub, dry_run: bool = False, data: bytes | None = None, **kw) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = sbi.apply(self.stock(data), hub, dry_run, **kw)
        return code, out.getvalue()

    def store(self, hub: ShHub) -> dict[str, bytes]:
        tags = sbi.tlv_parse(hub.path(sbi.HUB_KEYS).read_bytes())
        return {sbi.entry_addr(v): v for v in tags.values()}

    def leftovers(self, hub: ShHub) -> list[str]:
        return sorted(str(p.relative_to(hub.root)) for p in hub.root.rglob("*")
                      if p.name.endswith(".new") or p.name.startswith("stock_bt_") or p.name == "hub_btstack.lock")

    def test_adds_keys_profiles_and_patch_files_with_hub_btstack_stopped(self):
        hub = self.hub()
        own = sbi.LinkKey("AA:BB:CC:00:00:07", b"\x07" * 16, 4)
        hub.path(sbi.HUB_KEYS).write_bytes(sbi.tlv_write({0x42544C00: sbi.entry_pack(own, 3)}))
        hub.path(sbi.HUB_PROFILES).write_text("AA:BB:CC:00:00:07 kbd+media\naa:bb:cc:00:00:02 kbd+media\n")
        code, said = self.apply(hub)
        self.assertEqual(code, 0, said)
        self.assertIn("2 host(s) added", said)
        self.assertIn("restart the Hub", said)               # keys and patch files together
        self.assertEqual(sorted(self.store(hub)), ["AA:BB:CC:00:00:01", "AA:BB:CC:00:00:02", "AA:BB:CC:00:00:07"])
        self.assertEqual(hub.path(sbi.HUB_KEYS).read_bytes(), hub.path(sbi.HUB_KEYS_OLD).read_bytes())
        # a keyboard line for a host that has none; a line the Hub has stays
        self.assertEqual(hub.path(sbi.HUB_PROFILES).read_text(),
                         "AA:BB:CC:00:00:07 kbd+media\naa:bb:cc:00:00:02 kbd+media\nAA:BB:CC:00:00:01 kbd\n")
        self.assertEqual(hub.path(f"{sbi.HUB_FIRMWARE}/csr8811-a08.psr").read_bytes(), PSR)
        self.assertEqual((hub.root / "killall.log").read_text(), "-9 hub_btstack\n")
        self.assertEqual(self.leftovers(hub), [])

    def test_refuses_another_hub_s_backup(self):
        hub = self.hub(bt_addr="11:22:33:44:55:66")
        code, said = self.apply(hub)
        self.assertEqual(code, 1)
        self.assertIn("connect nothing", said)
        self.assertFalse(hub.path(sbi.HUB_KEYS).exists())

    def test_unknown_address_needs_force(self):
        hub = self.hub(bt_addr=None)
        code, said = self.apply(hub)
        self.assertEqual(code, 1)
        self.assertIn("--force", said)
        self.assertFalse(hub.path(sbi.HUB_KEYS).exists())
        # the patch files do not depend on the address: they are still copied
        self.assertEqual(hub.path(f"{sbi.HUB_FIRMWARE}/csr8811-a08.psr").read_bytes(), PSR)
        code, said = self.apply(hub, force=True)
        self.assertEqual(code, 0, said)
        self.assertEqual(len(self.store(hub)), 2)

    def test_the_address_of_the_uart_adapter(self):
        # a USB adapter plugged in may be hci0: the Hub's own chip is the one on UART
        hub = self.hub()
        (hub.root / "bin" / "hciconfig").write_text(
            "#!/bin/sh\necho 'hci0:\tType: Primary  Bus: USB'\necho '\tBD Address: 11:22:33:44:55:66  ACL MTU: 310:10'\n"
            f"echo 'hci1:\tType: Primary  Bus: UART'\necho '\tBD Address: {ADAPTER}  ACL MTU: 1021:8'\n")
        self.assertEqual(sbi.hub_bt_addr(hub), ADAPTER)
        code, said = self.apply(hub)
        self.assertEqual(code, 0, said)
        self.assertEqual(len(self.store(hub)), 2)
        # hciconfig before BlueZ 4.62: no "Bus:"
        (hub.root / "bin" / "hciconfig").write_text(
            f"#!/bin/sh\necho 'hci0:\tType: UART'\necho '\tBD Address: {ADAPTER}  ACL MTU: 1021:8'\n")
        self.assertEqual(sbi.hub_bt_addr(hub), ADAPTER)

    def test_no_answer_in_time_is_a_lost_link(self):
        hub = sbi.Hub.__new__(sbi.Hub)
        hub.base = ["ssh", "hub"]
        hung = subprocess.TimeoutExpired("ssh", 120)
        with mock.patch.object(sbi.subprocess, "run", side_effect=hung):
            self.assertEqual(hub.run("true").returncode, 255)
            with self.assertRaises(SystemExit):
                hub.text("true")
        with mock.patch.object(sbi.ssh_hostkeys, "run_with_input", side_effect=hung), self.assertRaises(SystemExit):
            hub.push(b"x", "/tmp/x")

    def test_a_hung_copy_leaves_no_keys_and_a_hung_swap_says_unknown(self):
        hub = self.hub()

        def push(data, remote):
            """The real push over sh; the second copy hangs"""
            if remote == "/tmp/stock_bt_profiles":
                raise subprocess.TimeoutExpired("ssh", 300)
            hub.path(remote).write_bytes(data)
            return subprocess.CompletedProcess("cat", 0, b"", b"")

        hub.base = []
        with mock.patch.object(sbi.ssh_hostkeys, "run_with_input",
                               side_effect=lambda cmd, data, timeout: push(data, cmd[-1].split("'")[1])), \
             mock.patch.object(ShHub, "push", sbi.Hub.push), \
             contextlib.redirect_stdout(io.StringIO()), self.assertRaises(SystemExit):
            sbi.apply(self.stock(), hub, False)
        self.assertFalse(hub.path("/tmp/stock_bt_keys.tlv").exists())
        self.assertFalse(hub.path(sbi.HUB_KEYS).exists())

        run = hub.run
        hub.run = lambda cmd: subprocess.CompletedProcess(cmd, 255, b"", b"") if "killall" in cmd else run(cmd)
        with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(SystemExit) as e:
            sbi.apply(self.stock(), hub, False)
        self.assertIn("may be in place already", str(e.exception))

    def test_damaged_nodes_are_reported_and_obsolete_ones_are_not(self):
        self.assertEqual(si.Jffs2(stock_data()).skipped, 0)
        image = bytearray(stock_data())
        # an obsolete node: the accurate bit cleared in place, so its header CRC no longer matches
        pos = image.index(b"\x19\x85\xe0\x01")            # the first dirent
        image[pos + 2] &= ~0x20                               # accurate bit (0x2000) cleared
        self.assertEqual(si.Jffs2(bytes(image)).skipped, 0)
        damaged = bytearray(stock_data())
        damaged[damaged.index(b"\x19\x85\xe0\x02") + 80] ^= 1   # a bit in the first inode's data
        stock = self.stock(bytes(damaged))
        self.assertEqual(stock.skipped, 1)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            sbi.show(stock)
        self.assertIn("damaged node", out.getvalue())

    def test_a_failed_profiles_copy_leaves_no_keys_in_tmp(self):
        hub = self.hub()
        hub.cut_pushes.add("/tmp/stock_bt_profiles")
        with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(SystemExit):
            sbi.apply(self.stock(), hub, False)
        self.assertFalse(hub.path("/tmp/stock_bt_keys.tlv").exists())
        self.assertFalse(hub.path(sbi.HUB_KEYS).exists())

    def test_takes_only_the_keys_of_the_hub_s_adapter(self):
        hub = self.hub()
        code, said = self.apply(hub, data=two_adapters())
        self.assertEqual(code, 0, said)
        self.assertEqual(list(self.store(hub)), ["AA:BB:CC:00:00:01"])
        with self.assertRaises(SystemExit):
            self.apply(self.hub(bt_addr=None), data=two_adapters(), force=True)

    def test_a_failed_read_changes_nothing(self):
        hub = self.hub()
        own = sbi.tlv_write({0x42544C00: sbi.entry_pack(sbi.LinkKey("AA:BB:CC:00:00:07", b"\x07" * 16, 4), 1)})
        hub.path(sbi.HUB_KEYS).write_bytes(own)
        hub.fail_reads.add(sbi.HUB_KEYS)
        with self.assertRaises(SystemExit):
            self.apply(hub)
        self.assertEqual(hub.path(sbi.HUB_KEYS).read_bytes(), own)
        self.assertFalse(hub.path(sbi.HUB_KEYS_OLD).exists())
        hub.fail_reads.clear()
        hub.path(sbi.HUB_KEYS).write_bytes(b"not a store")
        with self.assertRaises(SystemExit):
            self.apply(hub)
        self.assertEqual(hub.path(sbi.HUB_KEYS).read_bytes(), b"not a store")

    def test_a_pairing_during_the_import_is_kept(self):
        hub = self.hub()
        paired = sbi.LinkKey("AA:BB:CC:00:00:08", b"\x08" * 16, 4)
        hub.before_kill = lambda: hub.path(sbi.HUB_KEYS).write_bytes(
            sbi.tlv_write({0x42544C00: sbi.entry_pack(paired, 1)}))
        code, said = self.apply(hub)
        self.assertEqual(code, 0, said)
        self.assertIn("reading it again", said)
        self.assertEqual(sorted(self.store(hub)), ["AA:BB:CC:00:00:01", "AA:BB:CC:00:00:02", "AA:BB:CC:00:00:08"])
        self.assertEqual(self.leftovers(hub), [])

    def test_waits_for_another_tool_s_lock_and_leaves_it(self):
        hub = self.hub()
        hub.path(sbi.BT_LOCK).write_text("ps5-wake")
        with mock.patch.object(sbi, "LOCK_WAIT_S", 2), self.assertRaises(SystemExit):
            self.apply(hub)
        self.assertEqual(hub.path(sbi.BT_LOCK).read_text(), "ps5-wake")
        self.assertFalse(hub.path(sbi.HUB_KEYS).exists())

    def test_a_cut_patch_file_is_replaced_and_a_failed_copy_leaves_nothing(self):
        hub = self.hub()
        firmware = hub.path(f"{sbi.HUB_FIRMWARE}/csr8811-a08.psr")
        firmware.parent.mkdir(parents=True)
        firmware.write_bytes(PSR[:len(PSR) // 2])
        hub.cut_pushes.add(f"{sbi.HUB_FIRMWARE}/csr8811-a08.psr.new")
        with self.assertRaises(SystemExit):
            self.apply(hub)
        self.assertEqual(firmware.read_bytes(), PSR[:len(PSR) // 2])
        self.assertEqual(self.leftovers(hub), [])
        hub.cut_pushes.clear()
        code, said = self.apply(hub)
        self.assertEqual(code, 0, said)
        self.assertIn("replaced", said)
        self.assertEqual(firmware.read_bytes(), PSR)

    def test_dry_run_and_nothing_new_change_nothing(self):
        hub = self.hub()
        self.assertEqual(self.apply(hub, dry_run=True)[0], 0)
        self.assertFalse(hub.path(sbi.HUB_KEYS).exists())
        self.assertEqual(self.leftovers(hub), [])
        self.apply(hub)
        before = hub.path(sbi.HUB_KEYS).read_bytes()
        code, said = self.apply(hub)
        self.assertIn("Nothing to add", said)
        self.assertEqual(hub.path(sbi.HUB_KEYS).read_bytes(), before)

    def test_no_patch_files_on_the_stock_kernel(self):
        hub = self.hub(kernel="2.6.31-g89d565c")
        code, said = self.apply(hub)
        self.assertEqual(code, 0, said)
        self.assertFalse(hub.path(sbi.HUB_FIRMWARE).exists())
        self.assertEqual(len(self.store(hub)), 2)


if __name__ == "__main__":
    unittest.main()
