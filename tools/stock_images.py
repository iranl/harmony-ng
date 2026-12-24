#!/usr/bin/env python3
"""Read files from the stock Hub's partition images, with the standard library only.

The 6.18 switch (tools/install_kernel6.py) keeps the stock partitions in backups/<hub>-<time>/:
root.bin is the stock root file system, SquashFS 4.0 with LZMA, and data.bin the stock data
partition, JFFS2 (big endian, zlib). The stock system mounts the data partition over the root
as a union: data.bin holds what the stock software wrote (/var/lib/bluetooth, /data/resources),
the root what came with the firmware (/lib/firmware). StockSystem reads a path from data.bin
first, then from root.bin.

The SquashFS of the stock firmware compresses with LZMA as the old squashfs-lzma patches did: each
block is the 5 LZMA property bytes, then the raw stream (no size field), which neither
unsquashfs nor 7-Zip builds without that patch always read.
"""

from __future__ import annotations

import lzma
import pathlib
import posixpath
import struct
import zlib


class ImageError(ValueError):
    """An image that cannot be read: not of its kind, cut, or compressed in a way not supported."""


def _parts(path: str) -> list[str]:
    return [p for p in posixpath.normpath("/" + path).split("/") if p]


# --- SquashFS 4.0 -----------------------------------------------------------------------------

_SQ_MAGIC = 0x73717368            # "hsqs", little endian
_SQ_DIR, _SQ_FILE, _SQ_LINK = 1, 2, 3
_SQ_LDIR, _SQ_LFILE, _SQ_LLINK = 8, 9, 10
_SQ_NO_FRAGMENT = 0xFFFFFFFF


def _lzma_block(data: bytes, size: int) -> bytes:
    """A block of the stock image (props + raw stream), else the .lzma (alone) format."""
    try:
        props = lzma._decode_filter_properties(lzma.FILTER_LZMA1, data[:5])  # type: ignore[attr-defined]
        out = lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=[props]).decompress(data[5:], size)
        if out:
            return out
    except lzma.LZMAError:
        pass
    try:
        return lzma.LZMADecompressor(lzma.FORMAT_ALONE).decompress(data, size)
    except lzma.LZMAError as e:
        raise ImageError(f"an LZMA block could not be read: {e}") from e


class SquashFs:
    """A SquashFS 4.0 image in memory: read(path), listdir(path), isfile(path)."""

    def __init__(self, data: bytes):
        if len(data) < 96 or struct.unpack_from("<I", data)[0] != _SQ_MAGIC:
            raise ImageError("not a SquashFS image (little endian)")
        (_, _, _, self.block_size, _, self.compression, _, _, _, major, _, root, used, _, _,
         self.inode_table, self.dir_table, self.frag_table, _) = struct.unpack_from("<5I6H8Q", data)
        if major != 4:
            raise ImageError(f"SquashFS {major}.x, only 4.0 is read")
        if self.block_size == 0:
            raise ImageError("the SquashFS header is damaged (block size 0)")
        if used > len(data):
            raise ImageError(f"the image is cut: {len(data)} of {used} bytes")
        self.data = data
        self.root = root
        self._fragments: list[tuple[int, int]] | None = None

    def _uncompress(self, block: bytes, size: int) -> bytes:
        if self.compression == 1:
            return zlib.decompress(block)
        if self.compression == 2:
            return _lzma_block(block, size)
        if self.compression == 4:
            return lzma.decompress(block, lzma.FORMAT_XZ)
        raise ImageError(f"SquashFS compression {self.compression} is not supported (gzip, lzma, xz are)")

    def _meta(self, start: int, block: int, offset: int, length: int) -> bytes:
        """length bytes of a metadata table, from the block at start + block, at offset."""
        out = b""
        pos = start + block
        while len(out) < offset + length:
            if pos + 2 > len(self.data):
                raise ImageError("a metadata block lies past the image")
            header = struct.unpack_from("<H", self.data, pos)[0]
            size = header & 0x7FFF
            raw = self.data[pos + 2:pos + 2 + size]
            out += raw if header & 0x8000 else self._uncompress(raw, 8192)
            pos += 2 + size
        return out[offset:offset + length]

    def _inode(self, ref: int) -> dict:
        block, offset = ref >> 16, ref & 0xFFFF
        # an inode is at most a few hundred bytes plus its block list: read generously
        head = self._meta(self.inode_table, block, offset, 64)
        kind = struct.unpack_from("<H", head)[0]
        if kind == _SQ_DIR:
            start, _, size, off, _ = struct.unpack_from("<IIHHI", head, 16)
            return {"kind": "dir", "start": start, "size": size, "offset": off}
        if kind == _SQ_LDIR:
            _, size, start, _, _, off = struct.unpack_from("<IIIIHH", head, 16)
            return {"kind": "dir", "start": start, "size": size, "offset": off}
        if kind in (_SQ_FILE, _SQ_LFILE):
            if kind == _SQ_FILE:
                blocks, frag, frag_off, size = struct.unpack_from("<4I", head, 16)
                list_at = 32
            else:
                blocks, size, _, _, frag, frag_off, _ = struct.unpack_from("<QQQ4I", head, 16)
                list_at = 56
            count = size // self.block_size
            if frag == _SQ_NO_FRAGMENT and size % self.block_size:
                count += 1
            full = self._meta(self.inode_table, block, offset, list_at + 4 * count)
            sizes = struct.unpack_from(f"<{count}I", full, list_at)
            return {"kind": "file", "blocks": blocks, "size": size, "frag": frag,
                    "frag_offset": frag_off, "sizes": sizes}
        if kind in (_SQ_LINK, _SQ_LLINK):
            _, length = struct.unpack_from("<II", head, 16)
            target = self._meta(self.inode_table, block, offset, 24 + length)[24:]
            return {"kind": "link", "target": target.decode("utf-8", "replace")}
        return {"kind": "other"}

    def _entries(self, inode: dict) -> dict[str, int]:
        """A directory's entries: name -> inode reference."""
        size = inode["size"] - 3          # the size counts "." and ".."
        if size <= 0:
            return {}
        raw = self._meta(self.dir_table, inode["start"], inode["offset"], size)
        out: dict[str, int] = {}
        pos = 0
        while pos + 12 <= len(raw):
            count, start, _ = struct.unpack_from("<III", raw, pos)
            pos += 12
            for _ in range(count + 1):
                off, _, _, name_size = struct.unpack_from("<HhHH", raw, pos)
                name = raw[pos + 8:pos + 9 + name_size].decode("utf-8", "replace")
                out[name] = (start << 16) | off
                pos += 9 + name_size
        return out

    def _lookup(self, path: str) -> dict | None:
        inode = self._inode(self.root)
        for depth, name in enumerate(parts := _parts(path)):
            if inode["kind"] != "dir":
                return None
            ref = self._entries(inode).get(name)
            if ref is None:
                return None
            inode = self._inode(ref)
            if inode["kind"] == "link" and depth < len(parts) - 1:
                return None             # links inside a path are not followed
        return inode

    def _fragment(self, index: int) -> tuple[int, int]:
        if self._fragments is None:
            self._fragments = []
        while len(self._fragments) <= index:
            n = len(self._fragments)
            table_block = struct.unpack_from("<Q", self.data, self.frag_table + 8 * (n // 512))[0]
            entry = self._meta(table_block, 0, 16 * (n % 512), 16)
            start, size, _ = struct.unpack_from("<QII", entry)
            self._fragments.append((start, size))
        return self._fragments[index]

    def _data_block(self, start: int, word: int, size: int) -> bytes:
        length = word & 0xFFFFFF
        raw = self.data[start:start + length]
        return raw if word & (1 << 24) else self._uncompress(raw, size)

    def isfile(self, path: str) -> bool:
        inode = self._lookup(path)
        return bool(inode and inode["kind"] == "file")

    def listdir(self, path: str) -> list[str]:
        inode = self._lookup(path)
        return sorted(self._entries(inode)) if inode and inode["kind"] == "dir" else []

    def read(self, path: str) -> bytes:
        inode = self._lookup(path)
        if not inode or inode["kind"] != "file":
            raise FileNotFoundError(path)
        out = bytearray()
        pos = inode["blocks"]
        for word in inode["sizes"]:
            want = min(self.block_size, inode["size"] - len(out))
            if word == 0:
                out += bytes(want)          # a sparse block
            else:
                out += self._data_block(pos, word, self.block_size)[:want]
                pos += word & 0xFFFFFF
        if inode["frag"] != _SQ_NO_FRAGMENT:
            start, word = self._fragment(inode["frag"])
            block = self._data_block(start, word, self.block_size)
            out += block[inode["frag_offset"]:inode["frag_offset"] + inode["size"] - len(out)]
        if len(out) != inode["size"]:
            raise ImageError(f"{path}: {len(out)} of {inode['size']} bytes read")
        return bytes(out)


# --- JFFS2 ------------------------------------------------------------------------------------

_J_MAGIC = 0x1985
_J_DIRENT, _J_INODE = 0xE001, 0xE002
_J_ACCURATE = 0x2000
_J_DT_DIR = 4


def _rtime(data: bytes, size: int) -> bytes:
    out = bytearray()
    positions = [0] * 256
    pos = 0
    while len(out) < size and pos + 1 < len(data):
        value, repeat = data[pos], data[pos + 1]
        pos += 2
        out.append(value)
        back = positions[value]
        positions[value] = len(out)
        for i in range(repeat):
            out.append(out[back + i])
    return bytes(out[:size])


def _crc(data: bytes) -> int:
    """JFFS2's CRC32: the kernel's crc32(0, ...), without zlib's inversions."""
    return zlib.crc32(data, 0xFFFFFFFF) ^ 0xFFFFFFFF


# The stock data partition is erased in blocks of 64 KiB: a whole image is a multiple of that
_J_ERASE = 0x10000


class Jffs2:
    """A JFFS2 image in memory (either byte order): read(path), listdir(path), isfile(path).
    The newest version of each name and of each byte wins, as the kernel reads it. A node whose
    header, node, name or data CRC fails is skipped, as the kernel skips it: a node half written
    when the power went leaves the older version in place."""

    def __init__(self, data: bytes):
        if not data or len(data) % _J_ERASE:
            raise ImageError(f"the JFFS2 image is cut: {len(data)} bytes is not a whole number of "
                             f"{_J_ERASE // 1024} KiB erase blocks")
        self.dirents: dict[tuple[int, str], tuple[int, int, int]] = {}   # (pino, name) -> (version, ino, type)
        self.inodes: dict[int, list[tuple]] = {}
        self.skipped = 0                  # nodes left out for a failed CRC (not obsolete ones)
        endian = None
        pos = 0
        while pos + 12 <= len(data):
            head = data[pos:pos + 2]
            e = ">" if head == b"\x19\x85" else "<" if head == b"\x85\x19" else None
            if e is None:
                pos += 4
                continue
            _, kind, total, hdr_crc = struct.unpack_from(e + "HHII", data, pos)
            if (not kind & _J_ACCURATE and 12 <= total and pos + total <= len(data) and _crc(
                    data[pos:pos + 2] + struct.pack(e + "H", kind | _J_ACCURATE) + data[pos + 4:pos + 8]) == hdr_crc):
                # obsolete: the kernel cleared the accurate bit in place, so the header CRC no
                # longer matches; normal, not damage
                pos += (total + 3) & ~3
                continue
            if _crc(data[pos:pos + 8]) != hdr_crc or total < 12 or pos + total > len(data):
                self.skipped += 1
                pos += 4
                continue
            endian = endian or e
            if kind & _J_ACCURATE:
                if kind == _J_DIRENT and total >= 40:
                    self._dirent(data, pos, e)
                elif kind == _J_INODE and total >= 68:
                    self._inode(data, pos, e)
            pos += (total + 3) & ~3
        if endian is None:
            raise ImageError("not a JFFS2 image: no node found")

    def _dirent(self, data: bytes, pos: int, e: str) -> None:
        pino, version, ino, _, nsize, dtype, _, node_crc, name_crc = struct.unpack_from(
            e + "IIIIBBHII", data, pos + 12)
        raw = data[pos + 40:pos + 40 + nsize]
        if _crc(data[pos:pos + 32]) != node_crc or len(raw) != nsize or _crc(raw) != name_crc:
            self.skipped += 1
            return
        name = raw.decode("utf-8", "replace")
        old = self.dirents.get((pino, name))
        if old is None or version > old[0]:
            self.dirents[(pino, name)] = (version, ino, dtype)

    def _inode(self, data: bytes, pos: int, e: str) -> None:
        (ino, version, _, _, _, isize, _, _, _, offset, csize, dsize, compr, _, _, data_crc, node_crc
         ) = struct.unpack_from(e + "IIIHHIIIIIIIBBHII", data, pos + 12)
        raw = data[pos + 68:pos + 68 + csize]
        if _crc(data[pos:pos + 60]) != node_crc or len(raw) != csize or _crc(raw) != data_crc:
            self.skipped += 1
            return
        self.inodes.setdefault(ino, []).append((version, offset, dsize, compr, isize, raw))

    def _children(self, ino: int) -> dict[str, tuple[int, int]]:
        return {name: (child, dtype) for (pino, name), (_, child, dtype) in self.dirents.items()
                if pino == ino and child != 0}

    def _lookup(self, path: str) -> tuple[int, int] | None:
        ino, dtype = 1, _J_DT_DIR
        for name in _parts(path):
            found = self._children(ino).get(name) if dtype == _J_DT_DIR else None
            if found is None:
                return None
            ino, dtype = found
        return ino, dtype

    def isfile(self, path: str) -> bool:
        found = self._lookup(path)
        return bool(found and found[1] == 8 and found[0] in self.inodes)

    def listdir(self, path: str) -> list[str]:
        found = self._lookup(path)
        return sorted(self._children(found[0])) if found and found[1] == _J_DT_DIR else []

    def read(self, path: str) -> bytes:
        found = self._lookup(path)
        if not found or found[1] != 8:
            raise FileNotFoundError(path)
        nodes = sorted(self.inodes.get(found[0], []), key=lambda n: n[0])
        if not nodes:
            return b""
        size = nodes[-1][4]
        out = bytearray(size)
        for _, offset, dsize, compr, _, raw in nodes:
            if compr == 0:
                chunk = raw
            elif compr == 1:
                chunk = bytes(dsize)
            elif compr == 2:
                chunk = _rtime(raw, dsize)
            elif compr == 6:
                try:
                    chunk = zlib.decompress(raw)
                except zlib.error as e:
                    raise ImageError(f"{path}: a zlib node could not be read: {e}") from e
            else:
                raise ImageError(f"{path}: JFFS2 compression {compr} is not supported (zlib, rtime are)")
            end = min(offset + dsize, size)
            if offset < end:
                out[offset:end] = chunk[:end - offset]
        return bytes(out)


# --- the stock system: data over root ---------------------------------------------------------

WHITEOUT = ".wh."


class StockSystem:
    """The stock Hub's files from a 6.18 switch backup: data.bin (the union's upper layer) over
    root.bin. Either may be missing; a whiteout (.wh.<name>) in data hides the root's file."""

    def __init__(self, data: Jffs2 | None, root: SquashFs | None):
        if data is None and root is None:
            raise ImageError("neither data.bin nor root.bin")
        self.data, self.root = data, root

    @classmethod
    def from_folder(cls, folder: pathlib.Path) -> StockSystem:
        data_bin, root_bin = folder / "data.bin", folder / "root.bin"
        data = Jffs2(data_bin.read_bytes()) if data_bin.is_file() else None
        root = SquashFs(root_bin.read_bytes()) if root_bin.is_file() else None
        return cls(data, root)

    def _hidden(self, path: str) -> bool:
        """Whether data.bin hides the root's path: a whiteout of the path or of a folder on the way
        to it (/.wh.lib hides /lib/firmware/x), or an opaque folder on the way (none of the root's
        files below it show)."""
        if not self.data:
            return False
        parts = _parts(path)
        for depth, name in enumerate(parts):
            parent = "/" + "/".join(parts[:depth])
            names = self.data.listdir(parent)
            if WHITEOUT + name in names or self._opaque(parent, names):
                return True
        return False

    @staticmethod
    def _opaque(folder: str, names: list[str]) -> bool:
        return WHITEOUT + ".wh..opq" in names or WHITEOUT + "__dir_opaque" in names

    def isfile(self, path: str) -> bool:
        if self.data and self.data.isfile(path):
            return True
        return bool(self.root and not self._hidden(path) and self.root.isfile(path))

    def listdir(self, path: str) -> list[str]:
        own = self.data.listdir(path) if self.data else []
        names = set(own)
        if self.root and not self._hidden(path) and not self._opaque(path, own):
            names |= {n for n in self.root.listdir(path) if WHITEOUT + n not in names}
        return sorted(n for n in names if not n.startswith(WHITEOUT))

    def read(self, path: str) -> bytes:
        if self.data and self.data.isfile(path):
            return self.data.read(path)
        if self.root and not self._hidden(path):
            try:
                return self.root.read(path)
            except (zlib.error, lzma.LZMAError, struct.error) as e:
                raise ImageError(f"{path}: {e}") from e
        raise FileNotFoundError(path)
