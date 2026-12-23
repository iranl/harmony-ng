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
import struct
import sys
import tempfile
import unittest
import zlib

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))

import stock_bt_import as sbi  # noqa: E402
import stock_images as si  # noqa: E402


# --- image builders ----------------------------------------------------------------------------

def jffs2(entries: list[tuple]) -> bytes:
    """Nodes, big endian: ("dir", pino, ino, name[, version]), ("file", pino, ino, name, data
    [, version]), ("gone", pino, name, version): a dirent of inode 0 deletes the name."""
    out = b""

    def node(kind: int, body: bytes) -> bytes:
        total = 12 + len(body)
        raw = struct.pack(">HHII", 0x1985, kind, total, 0) + body
        return raw + b"\xff" * (-len(raw) % 4)

    for e in entries:
        if e[0] in ("dir", "file", "gone"):
            if e[0] == "gone":
                _, pino, name, version = e
                ino, dtype = 0, 8
            else:
                pino, ino, name = e[1:4]
                version = e[5] if e[0] == "file" and len(e) > 5 else (e[4] if e[0] == "dir" and len(e) > 4 else 1)
                dtype = 4 if e[0] == "dir" else 8
            raw_name = name.encode()
            out += node(0xE001, struct.pack(">IIIIBBHII", pino, version, ino, 0, len(raw_name), dtype, 0, 0, 0)
                        + raw_name)
            if e[0] == "file":
                data = e[4]
                packed = zlib.compress(data)
                out += node(0xE002, struct.pack(">IIIHHIIIIIIIBBHII", ino, version, 0o100644, 0, 0, len(data),
                                                0, 0, 0, 0, len(packed), len(data), 6, 0, 0, 0, 0) + packed)
    return out + b"\xff" * 64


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


ADAPTER = "00:04:20:E8:C2:F0"
KEY_A = "00112233445566778899AABBCCDDEEFF"
LINKKEYS = f"AA:BB:CC:00:00:01 {KEY_A} 4 0\naa:bb:cc:00:00:02 {'01' * 16} 5 0\nbroken line\n" \
           f"AA:BB:CC:00:00:03 {'00' * 16} 4 0\n"
PSR = b"&01ef = 0001\n" * 900


def stock_data() -> bytes:
    return jffs2([
        ("dir", 1, 2, "var"), ("dir", 2, 3, "lib"), ("dir", 3, 4, "bluetooth"), ("dir", 4, 5, ADAPTER),
        ("file", 5, 6, "linkkeys", b"stale", 1),
        ("file", 5, 6, "linkkeys", LINKKEYS.encode(), 2),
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

    def test_data_over_root_with_whiteouts(self):
        system = si.StockSystem(si.Jffs2(stock_data()), si.SquashFs(stock_root()))
        self.assertEqual(system.listdir("/lib/firmware"), ["cc2544.bin", "csr8811-a08.psr"])
        self.assertFalse(system.isfile("/lib/firmware/csr8811-a06.psr"))
        self.assertEqual(system.read("/lib/firmware/csr8811-a08.psr"), PSR)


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
        self.assertEqual(stock.adapter, ADAPTER)
        self.assertEqual([(k.addr, k.key_type, k.name) for k in stock.keys],
                         [("AA:BB:CC:00:00:01", 4, "Fire TV"), ("AA:BB:CC:00:00:02", 5, "")])
        self.assertEqual(stock.keys[0].key, bytes.fromhex(KEY_A))
        self.assertEqual(list(stock.patches), ["csr8811-a08.psr"])   # a06 is hidden by its whiteout

    def test_export_writes_a_store_hub_btstack_reads(self):
        out = self.folder / "out"
        with contextlib.redirect_stdout(io.StringIO()):
            sbi.main(["export", str(self.folder), "--out", str(out)])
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
        self.assertEqual(tags[0x42544C03], own)
        self.assertEqual(tags[0x42544C00][:4], struct.pack(">I", 8))       # after the highest seq_nr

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


class FakeHub(sbi.Hub):
    def __init__(self, files: dict[str, bytes], bt_addr: str = ADAPTER, kernel: str = "6.18.1"):
        self.files = files
        self.bt_addr = bt_addr
        self.kernel = kernel
        self.commands: list[str] = []

    def run(self, cmd):
        import subprocess
        self.commands.append(cmd)
        out = b""
        if cmd.startswith("cat /data/harmony/btstack_keys.tlv"):
            out = self.files.get(sbi.HUB_KEYS, b"")
        elif cmd.startswith(f"cat {sbi.BT_STATUS}"):
            out = f'{{"addr": "{self.bt_addr}"}}'.encode()
        elif cmd.startswith("[ -d /data/harmony ]"):
            out = b"ok\n"
        elif cmd == "uname -r":
            out = self.kernel.encode()
        elif cmd.startswith(f"ls {sbi.HUB_FIRMWARE}"):
            out = "\n".join(p.rsplit("/", 1)[1] for p in self.files if p.startswith(sbi.HUB_FIRMWARE)).encode()
        elif cmd.startswith("touch /tmp/hub_btstack.lock"):
            self.files[sbi.HUB_KEYS] = self.files[sbi.HUB_KEYS_OLD] = self.files.pop("/tmp/stock_bt_keys.tlv")
        return subprocess.CompletedProcess(cmd, 0, out, b"")

    def push(self, data, remote):
        self.files[remote] = data


class ApplyTest(unittest.TestCase):
    def stock(self) -> sbi.StockBluetooth:
        with tempfile.TemporaryDirectory() as tmp:
            folder = pathlib.Path(tmp)
            (folder / "data.bin").write_bytes(stock_data())
            (folder / "root.bin").write_bytes(stock_root())
            return sbi.read_backup(folder)

    def apply(self, hub: FakeHub, dry_run: bool = False) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = sbi.apply(self.stock(), hub, dry_run)
        return code, out.getvalue()

    def test_adds_keys_and_patch_files_with_hub_btstack_stopped(self):
        hub = FakeHub({})
        code, said = self.apply(hub)
        self.assertEqual(code, 0)
        self.assertIn("2 host(s) added", said)
        self.assertEqual(len([t for t in sbi.tlv_parse(hub.files[sbi.HUB_KEYS])]), 2)
        self.assertEqual(hub.files[sbi.HUB_KEYS], hub.files[sbi.HUB_KEYS_OLD])
        self.assertEqual(hub.files[f"{sbi.HUB_FIRMWARE}/csr8811-a08.psr"], PSR)
        swap = next(c for c in hub.commands if c.startswith("touch /tmp/hub_btstack.lock"))
        self.assertIn("killall -9 hub_btstack", swap)
        self.assertIn("rm -f /tmp/hub_btstack.lock", swap)

    def test_refuses_another_hub_s_backup(self):
        hub = FakeHub({}, bt_addr="11:22:33:44:55:66")
        code, said = self.apply(hub)
        self.assertEqual(code, 1)
        self.assertIn("connect nothing", said)
        self.assertNotIn(sbi.HUB_KEYS, hub.files)

    def test_dry_run_and_nothing_new_change_nothing(self):
        hub = FakeHub({})
        self.assertEqual(self.apply(hub, dry_run=True)[0], 0)
        self.assertEqual(hub.files, {})
        self.apply(hub)
        before = dict(hub.files)
        code, said = self.apply(hub)
        self.assertIn("Nothing to add", said)
        self.assertEqual(hub.files, before)

    def test_no_patch_files_on_the_stock_kernel(self):
        hub = FakeHub({}, kernel="2.6.31-g89d565c")
        self.apply(hub)
        self.assertFalse(any(p.startswith(sbi.HUB_FIRMWARE) for p in hub.files))


if __name__ == "__main__":
    unittest.main()
