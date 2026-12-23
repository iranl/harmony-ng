#!/usr/bin/env python3
"""Bluetooth pairings and chip patch files from the stock partition backup.

The 6.18 switch (tools/install_kernel6.py) keeps the stock partitions in backups/<hub>-<time>/.
The stock Hub ran BlueZ 4, which kept the link key of each paired host in
/var/lib/bluetooth/<adapter>/linkkeys of the data partition (data.bin); the CSR8811 PSKEY patch
files the Bluetooth chip needs are in /lib/firmware of the stock root (root.bin). This tool reads
both (tools/stock_images.py, no extra programs needed) and:

  show      lists the hosts the stock Hub was paired with and the patch files the backup holds
  apply     adds the link keys to the Hub's hub_btstack key store (btstack_keys.tlv), keeping the
            hosts Harmony-NG paired since, and copies a missing patch file to the 6.18 firmware
            folder; a host paired on the stock Hub then reconnects without a new pairing
  export    writes btstack_keys.tlv and the patch files to a folder instead (nothing on the Hub)

A link key belongs to the pair of addresses: keys from another Hub's backup connect nothing. apply
says so when the backup's adapter address is not the Hub's.

Examples:
  python3 tools/stock_bt_import.py show backups/10.234.234.97-20261222-152707
  python3 tools/stock_bt_import.py apply backups/10.234.234.97-20261222-152707 --hub 192.168.1.20
"""

from __future__ import annotations

import argparse
import dataclasses
import hashlib
import pathlib
import re
import struct
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import backup_hub  # noqa: E402
import backup_location  # noqa: E402
import ssh_hostkeys  # noqa: E402
import stock_images  # noqa: E402

BLUEZ_DIR = "/var/lib/bluetooth"
FIRMWARE_DIR = "/lib/firmware"
# The PSKEY files the 6.18 system loads (install_kernel6.py STOCK_FIRMWARE)
PATCH_FILES = ("csr8811-a06.psr", "csr8811-a08.psr", "csr8811-a08-pb1.psr")
HUB_KEYS = "/data/harmony/btstack_keys.tlv"
# the older name of the same store, which the Hub's backup still writes (http_api_backup.c)
HUB_KEYS_OLD = "/data/harmony/btstack_keys.bin"
HUB_FIRMWARE = "/kernel6/firmware"
BT_LOCK = "/tmp/hub_btstack.lock"      # init.sh starts no hub_btstack while it is there
BT_STATUS = "/tmp/bthid_status"

# BTstack: posix TLV file (platform/posix/btstack_tlv_posix.c) of link_key_nvm_t entries
# (src/classic/btstack_link_key_db_tlv.c), tag "BTL" + index, NVM_NUM_LINK_KEYS of them
TLV_MAGIC = b"BTstack\x00"
LINK_KEY_TAG = 0x42544C00
LINK_KEYS_MAX = 16                    # NVM_NUM_LINK_KEYS (hub_btstack/btstack_config.h)
ADDR = re.compile(r"^[0-9A-F]{2}(?::[0-9A-F]{2}){5}$")


@dataclasses.dataclass(frozen=True)
class LinkKey:
    addr: str            # "AA:BB:CC:DD:EE:FF"
    key: bytes           # 16 bytes, in the HCI event's order (as BlueZ and BTstack keep them)
    key_type: int        # the HCI link key type
    name: str = ""


def parse_linkkeys(text: str, names: dict[str, str] | None = None) -> list[LinkKey]:
    """BlueZ 4 linkkeys: "<addr> <32 hex digits> <type> <pin length>" a line."""
    out = []
    for line in text.splitlines():
        fields = line.split()
        if len(fields) < 3 or not ADDR.match(fields[0].upper()):
            continue
        try:
            key = bytes.fromhex(fields[1])
            key_type = int(fields[2])
        except ValueError:
            continue
        if len(key) != 16 or not any(key) or not 0 <= key_type <= 8:
            continue
        addr = fields[0].upper()
        out.append(LinkKey(addr, key, key_type, (names or {}).get(addr, "")))
    return out


def parse_names(text: str) -> dict[str, str]:
    """BlueZ 4 names: "<addr> <name>" a line."""
    out = {}
    for line in text.splitlines():
        addr, _, name = line.partition(" ")
        if ADDR.match(addr.upper()):
            out[addr.upper()] = name.strip()
    return out


@dataclasses.dataclass
class StockBluetooth:
    adapter: str                      # the stock Hub's Bluetooth address
    keys: list[LinkKey]
    patches: dict[str, bytes]


def read_backup(folder: pathlib.Path) -> StockBluetooth:
    system = stock_images.StockSystem.from_folder(folder)
    adapters = [a for a in system.listdir(BLUEZ_DIR) if ADDR.match(a.upper())]
    adapter, keys = "", []
    for a in adapters:
        base = f"{BLUEZ_DIR}/{a}"
        names = parse_names(system.read(f"{base}/names").decode("utf-8", "replace")) \
            if system.isfile(f"{base}/names") else {}
        if system.isfile(f"{base}/linkkeys"):
            keys += parse_linkkeys(system.read(f"{base}/linkkeys").decode("utf-8", "replace"), names)
        adapter = adapter or a.upper()
    patches = {n: system.read(f"{FIRMWARE_DIR}/{n}") for n in PATCH_FILES
               if system.isfile(f"{FIRMWARE_DIR}/{n}")}
    return StockBluetooth(adapter, keys, patches)


# --- the BTstack key store --------------------------------------------------------------------

def tlv_parse(data: bytes) -> dict[int, bytes]:
    """The tags of a BTstack TLV file, as BTstack reads it: a later tag replaces an earlier one,
    an empty one deletes it. A file without the header holds nothing."""
    tags: dict[int, bytes] = {}
    if not data.startswith(TLV_MAGIC):
        return tags
    pos = len(TLV_MAGIC)
    while pos + 8 <= len(data):
        tag, size = struct.unpack_from(">II", data, pos)
        value = data[pos + 8:pos + 8 + size]
        if len(value) < size:
            break
        if size:
            tags[tag] = value
        else:
            tags.pop(tag, None)
        pos += 8 + size
    return tags


def tlv_write(tags: dict[int, bytes]) -> bytes:
    return TLV_MAGIC + b"".join(struct.pack(">II", tag, len(v)) + v for tag, v in tags.items())


def entry_pack(key: LinkKey, seq: int) -> bytes:
    """link_key_nvm_t as the Hub (MIPS, big endian) stores it: seq_nr, bd_addr, link_key, two
    bytes of padding, link_key_type (an enum, 4 bytes)."""
    return (struct.pack(">I", seq) + bytes.fromhex(key.addr.replace(":", "")) + key.key
            + b"\x00\x00" + struct.pack(">I", key.key_type))


def entry_addr(value: bytes) -> str:
    return ":".join(f"{b:02X}" for b in value[4:10]) if len(value) >= 10 else ""


@dataclasses.dataclass
class Merge:
    data: bytes
    added: list[LinkKey]
    kept: list[str]                   # hosts the Hub has already (their key stays)
    no_room: list[LinkKey]


def merge_keys(current: bytes, keys: list[LinkKey]) -> Merge:
    """The key store with the stock keys added in free places. A host the store has already keeps
    its key: a pairing made with Harmony-NG is newer than the stock one. The store's other tags
    stay as they are."""
    tags = tlv_parse(current)
    entries = {tag: v for tag, v in tags.items() if tag & 0xFFFFFF00 == LINK_KEY_TAG}
    known = {entry_addr(v) for v in entries.values()}
    seq = max((struct.unpack_from(">I", v)[0] for v in entries.values() if len(v) >= 4), default=0)
    free = [LINK_KEY_TAG | i for i in range(LINK_KEYS_MAX) if LINK_KEY_TAG | i not in entries]
    added, kept, no_room = [], [], []
    for key in keys:
        if key.addr in known:
            kept.append(key.addr)
        elif not free:
            no_room.append(key)
        else:
            seq += 1
            tags[free.pop(0)] = entry_pack(key, seq)
            known.add(key.addr)
            added.append(key)
    return Merge(tlv_write(tags), added, kept, no_room)


# --- the Hub ----------------------------------------------------------------------------------

class Hub:
    def __init__(self, host: str, key: str | None):
        self.host = host
        self.base = backup_hub.get_ssh_cmd(host, key_path=key or backup_hub.find_default_ssh_key())

    def run(self, cmd: str) -> subprocess.CompletedProcess[bytes]:
        return subprocess.run(self.base + [cmd], capture_output=True, timeout=120)

    def text(self, cmd: str) -> str:
        r = self.run(cmd)
        if r.returncode != 0:
            raise SystemExit(f"Error: on the Hub, '{cmd}' failed: {r.stderr.decode(errors='replace').strip()}")
        return r.stdout.decode(errors="replace")

    def push(self, data: bytes, remote: str) -> None:
        r = ssh_hostkeys.run_with_input(self.base + [f"cat > '{remote}'"], data, timeout=300)
        if r.returncode != 0:
            raise SystemExit(f"Error: copying to {remote}: {r.stderr.decode(errors='replace').strip()}")
        if self.text(f"md5sum '{remote}'").split()[0] != hashlib.md5(data).hexdigest():
            raise SystemExit(f"Error: {remote} on the Hub does not match what was sent")


def hub_bt_addr(hub: Hub) -> str:
    m = re.search(r'"addr"\s*:\s*"([0-9A-Fa-f:]{17})"', hub.text(f"cat {BT_STATUS} 2>/dev/null; true"))
    return m.group(1).upper() if m else ""


def apply(stock: StockBluetooth, hub: Hub, dry_run: bool) -> int:
    if hub.text("[ -d /data/harmony ] && echo ok; true").strip() != "ok":
        raise SystemExit("Error: the Hub runs no Harmony-NG (/data/harmony is missing): install it first.")
    own = hub_bt_addr(hub)
    if stock.keys and own and stock.adapter and own != stock.adapter:
        print(f"[!] The backup is of the Bluetooth address {stock.adapter}, this Hub is {own}: link keys "
              "work only on the Hub that made them, so these would connect nothing. Nothing was changed.")
        return 1
    if stock.keys and not own:
        print("[!] The Hub did not say its Bluetooth address (hub_btstack not running?): the backup "
              "cannot be checked to be of this Hub.")

    current = hub.run(f"cat {HUB_KEYS} 2>/dev/null").stdout
    merge = merge_keys(current, stock.keys)
    for addr in merge.kept:
        print(f"  {addr}: paired with Harmony-NG already, its key stays")
    for key in merge.added:
        print(f"  {key.addr}{' (' + key.name + ')' if key.name else ''}: link key added")
    for key in merge.no_room:
        print(f"[!] {key.addr}: no room (the Hub keeps {LINK_KEYS_MAX} hosts): pair it again after "
              "forgetting one")

    missing: list[str] = []
    six = hub.text("uname -r").startswith("6.")
    if six:
        have = hub.text(f"ls {HUB_FIRMWARE} 2>/dev/null; true").split()
        missing = [n for n in stock.patches if n not in have]
        for name in PATCH_FILES:
            if name not in have and name not in stock.patches:
                print(f"[!] {name} is neither on the Hub nor in the backup: Bluetooth may not start")
        for name in missing:
            print(f"  {name}: patch file added to {HUB_FIRMWARE}")
    if dry_run:
        print("Dry run: nothing was changed.")
        return 0
    if not merge.added and not missing:
        print("Nothing to add: the Hub has these keys and patch files already.")
        return 0

    for name in missing:
        hub.run(f"mkdir -p {HUB_FIRMWARE}")
        hub.push(stock.patches[name], f"{HUB_FIRMWARE}/{name}")
    if merge.added:
        hub.push(merge.data, "/tmp/stock_bt_keys.tlv")
        # hub_btstack keeps the store in memory and rewrites it: stopped while the file changes,
        # started again by init.sh within seconds once the lock goes
        hub.text(f"touch {BT_LOCK}; killall -9 hub_btstack 2>/dev/null; sleep 1; "
                 f"cp /tmp/stock_bt_keys.tlv {HUB_KEYS}.new && cp /tmp/stock_bt_keys.tlv {HUB_KEYS_OLD}.new && "
                 f"mv {HUB_KEYS}.new {HUB_KEYS} && mv {HUB_KEYS_OLD}.new {HUB_KEYS_OLD} && sync; "
                 f"r=$?; rm -f {BT_LOCK} /tmp/stock_bt_keys.tlv; exit $r")
        print(f"{len(merge.added)} host(s) added. hub_btstack starts again in a few seconds: the hosts "
              "reconnect when they wake.")
    if missing and not merge.added:
        print("Patch files added: restart the Hub (/data/harmony/safe_reboot.sh) for Bluetooth to use them.")
    return 0


def export(stock: StockBluetooth, out: pathlib.Path) -> None:
    out.mkdir(parents=True, exist_ok=True)
    merge = merge_keys(b"", stock.keys)
    (out / "btstack_keys.tlv").write_bytes(merge.data)
    for name, data in stock.patches.items():
        (out / name).write_bytes(data)
    print(f"Wrote btstack_keys.tlv ({len(merge.added)} host(s)) and {len(stock.patches)} patch file(s) to {out}")
    print("The file holds the link keys: keep it private.")


def show(stock: StockBluetooth) -> None:
    print(f"Stock Bluetooth address: {stock.adapter or 'unknown'}")
    if stock.keys:
        print("Paired hosts:")
        for key in stock.keys:
            print(f"  {key.addr}  {key.name or '(no name)'}  (key type {key.key_type})")
    else:
        print("Paired hosts: none (the stock Hub kept no link key)")
    print("Patch files: " + (", ".join(stock.patches) if stock.patches else "none"))


def backup_folder(arg: pathlib.Path) -> pathlib.Path:
    in_place = HERE.parent / "backups"
    folder = backup_location.find(arg, backup_location.resolve(in_place, in_place=backup_hub.RUNS_IN_PLACE),
                                  in_place)
    if folder.is_file():
        folder = folder.parent
    if not (folder / "data.bin").is_file() and not (folder / "root.bin").is_file():
        raise SystemExit(f"Error: {folder} holds no data.bin or root.bin: give the folder of a 6.18 switch "
                         "backup (backups/<hub>-<time>/).")
    return folder


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    parser.add_argument("action", choices=("show", "apply", "export"))
    parser.add_argument("backup", type=pathlib.Path, help="folder of the stock partition backup")
    parser.add_argument("--hub", help="the Hub's address (apply)")
    parser.add_argument("--key", help="SSH private key (default: the newest ~/.ssh/harmony_owner_*)")
    parser.add_argument("--out", type=pathlib.Path, help="folder to write to (export)")
    parser.add_argument("--dry-run", action="store_true", help="apply: say what would change, change nothing")
    backup_location.add_option(parser)
    args = parser.parse_args(argv)
    backup_location.use_option(args.backup_dir)
    if args.action == "apply" and not args.hub:
        parser.error("apply needs --hub")
    if args.action == "export" and not args.out:
        parser.error("export needs --out")
    try:
        stock = read_backup(backup_folder(args.backup))
    except (stock_images.ImageError, OSError) as e:
        raise SystemExit(f"Error: the backup could not be read: {e}") from e
    if args.action == "show":
        show(stock)
        return 0
    if args.action == "export":
        export(stock, args.out)
        return 0
    return apply(stock, Hub(args.hub, args.key), args.dry_run)


if __name__ == "__main__":
    sys.exit(main())
