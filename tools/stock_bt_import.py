#!/usr/bin/env python3
"""Bluetooth pairings and chip patch files from the stock partition backup.

The 6.18 switch (tools/install_kernel6.py) keeps the stock partitions in backups/<hub>-<time>/.
The stock Hub ran BlueZ 4, which kept the link key of each paired host in
/var/lib/bluetooth/<adapter>/linkkeys of the data partition (data.bin); the CSR8811 PSKEY patch
files the Bluetooth chip needs are in /lib/firmware of the stock root (root.bin). This tool reads
both (tools/stock_images.py, no extra programs needed) and:

  show      lists the hosts the stock Hub was paired with and the patch files the backup holds
  apply     adds the link keys of the Hub's own adapter to the Hub's hub_btstack key store
            (btstack_keys.tlv), keeping the hosts Harmony-NG paired since, and copies a missing or
            different patch file to the 6.18 firmware folder
  export    writes btstack_keys.tlv and the patch files to a folder instead (nothing on the Hub)

A link key belongs to the pair of addresses: keys from another Hub's backup connect nothing. apply
reads the address of the Hub's own chip (the adapter hciconfig lists on the UART; a USB adapter may
be hci0) and takes only the keys of the backup's adapter of that address. When the address cannot be
read it leaves the keys out unless --force is given, and still copies the patch files.

What an imported host gets: its link key, and the keyboard page in bt_host_profiles. The stock Hub
described its media keys under other report ids than Harmony-NG, and a host keeps the description
it read when it paired: media keys reach such a host only as keyboard keys (or not at all) until it
pairs again. A host connects to the Hub by itself; for the Hub to connect to it, set the host's
address on the device.

Examples:
  python3 tools/stock_bt_import.py show backups/10.234.234.97-20261222-152707
  python3 tools/stock_bt_import.py apply backups/10.234.234.97-20261222-152707 --hub 192.168.1.20
"""

from __future__ import annotations

import argparse
import dataclasses
import hashlib
import lzma
import os
import pathlib
import re
import struct
import subprocess
import sys
import zlib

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
HUB_PROFILES = "/data/harmony/bt_host_profiles"   # "<addr> <paired pages> [<pages on>]" a line
HUB_FIRMWARE = "/kernel6/firmware"
BT_LOCK = "/tmp/hub_btstack.lock"      # init.sh starts no hub_btstack while it is there
LOCK_WAIT_S = 60                      # another tool's lock (ps5-wake) is waited for this long
SWAP_TRIES = 3                        # the store changed under us: read it again, this often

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
    adapters: dict[str, list[LinkKey]]  # the stock Hub's adapter address -> the keys kept there
    patches: dict[str, bytes]
    skipped: int = 0                    # damaged JFFS2 nodes left out of data.bin

    def warn_damage(self) -> None:
        if self.skipped:
            print(f"[!] {self.skipped} damaged node(s) in data.bin were left out: a link key or patch "
                  "file may be missing or an older version of itself.")

    @property
    def keys(self) -> list[LinkKey]:
        return [k for keys in self.adapters.values() for k in keys]

    def with_keys(self) -> list[str]:
        return [a for a, keys in self.adapters.items() if keys]


def read_backup(folder: pathlib.Path) -> StockBluetooth:
    system = stock_images.StockSystem.from_folder(folder)
    adapters: dict[str, list[LinkKey]] = {}
    for a in system.listdir(BLUEZ_DIR):
        if not ADDR.match(a.upper()):
            continue
        base = f"{BLUEZ_DIR}/{a}"
        names = parse_names(system.read(f"{base}/names").decode("utf-8", "replace")) \
            if system.isfile(f"{base}/names") else {}
        keys = parse_linkkeys(system.read(f"{base}/linkkeys").decode("utf-8", "replace"), names) \
            if system.isfile(f"{base}/linkkeys") else []
        adapters.setdefault(a.upper(), []).extend(keys)
    patches = {n: system.read(f"{FIRMWARE_DIR}/{n}") for n in PATCH_FILES
               if system.isfile(f"{FIRMWARE_DIR}/{n}")}
    return StockBluetooth(adapters, patches, system.data.skipped if system.data else 0)


def pick_adapter(stock: StockBluetooth, wanted: str | None) -> list[LinkKey]:
    """The keys of one adapter: the one named, else the only one with keys. SystemExit when the
    backup has several and none was named."""
    if wanted:
        wanted = wanted.upper()
        if wanted not in stock.adapters:
            raise SystemExit(f"Error: the backup has no adapter {wanted} (it has: "
                             f"{', '.join(stock.adapters) or 'none'})")
        return stock.adapters[wanted]
    found = stock.with_keys()
    if len(found) > 1:
        raise SystemExit(f"Error: the backup has keys of several adapters ({', '.join(found)}): name one "
                         "with --adapter")
    return stock.adapters[found[0]] if found else []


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
    its key: a pairing made with Harmony-NG is newer than the stock one. BTstack replaces the
    lowest seq_nr when the store is full, so the stock keys take the lowest numbers and the Hub's
    own follow in their order: a later pairing pushes out a stock host first. The store's other
    tags stay as they are."""
    tags = tlv_parse(current)
    entries = {tag: v for tag, v in tags.items() if tag & 0xFFFFFF00 == LINK_KEY_TAG}
    known = {entry_addr(v) for v in entries.values()}
    free = [LINK_KEY_TAG | i for i in range(LINK_KEYS_MAX) if LINK_KEY_TAG | i not in entries]
    added, kept, no_room, places = [], [], [], []
    for key in keys:
        if key.addr in known:
            kept.append(key.addr)
        elif not free:
            no_room.append(key)
        else:
            places.append(free.pop(0))
            known.add(key.addr)
            added.append(key)
    if added:
        seq = 0
        for tag, key in zip(places, added):
            seq += 1
            tags[tag] = entry_pack(key, seq)
        for tag in sorted(entries, key=lambda t: struct.unpack_from(">I", entries[t])[0] if len(entries[t]) >= 4 else 0):
            if len(entries[tag]) >= 4:
                seq += 1
                tags[tag] = struct.pack(">I", seq) + entries[tag][4:]
    return Merge(tlv_write(tags), added, kept, no_room)


# --- the Hub ----------------------------------------------------------------------------------

class Hub:
    def __init__(self, host: str, key: str | None):
        self.host = host
        self.base = backup_hub.get_ssh_cmd(host, key_path=key or backup_hub.find_default_ssh_key())

    def run(self, cmd: str) -> subprocess.CompletedProcess[bytes]:
        """No answer in time is a lost link: exit 255, as ssh's own failure. The command may have run."""
        try:
            return subprocess.run(self.base + [cmd], capture_output=True, timeout=120)
        except subprocess.TimeoutExpired:
            return subprocess.CompletedProcess(self.base + [cmd], 255, b"", b"the Hub did not answer in time")

    def text(self, cmd: str) -> str:
        r = self.run(cmd)
        if r.returncode != 0:
            raise SystemExit(f"Error: on the Hub, '{cmd}' failed: {r.stderr.decode(errors='replace').strip()}")
        return r.stdout.decode(errors="replace")

    def push(self, data: bytes, remote: str) -> None:
        try:
            r = ssh_hostkeys.run_with_input(self.base + [f"cat > '{remote}'"], data, timeout=300)
        except subprocess.TimeoutExpired:
            raise SystemExit(f"Error: copying to {remote}: the Hub stopped answering") from None
        if r.returncode != 0:
            raise SystemExit(f"Error: copying to {remote}: {r.stderr.decode(errors='replace').strip()}")
        if self.text(f"md5sum '{remote}'").split()[0] != hashlib.md5(data).hexdigest():
            raise SystemExit(f"Error: {remote} on the Hub does not match what was sent")

    def push_new(self, data: bytes, remote: str) -> None:
        """Copies data to remote.new and checks it; the .new goes again when that fails."""
        try:
            self.push(data, remote + ".new")
        except SystemExit:
            self.run(f"rm -f '{remote}.new'")
            raise

    def read_file(self, path: str) -> bytes | None:
        """A file's bytes, None when there is none. SystemExit when it cannot be read: a failed
        read must not count as an empty file."""
        r = self.run(f"if [ -e {path} ]; then printf E; cat {path}; else printf N; fi")
        if r.returncode != 0 or r.stdout[:1] not in (b"E", b"N"):
            raise SystemExit(f"Error: {path} on the Hub could not be read "
                             f"({r.stderr.decode(errors='replace').strip() or 'no answer'}): nothing was changed.")
        return r.stdout[1:] if r.stdout[:1] == b"E" else None


def hub_bt_addr(hub: Hub) -> str:
    """The address of the Hub's own Bluetooth chip (the adapter on Bus: UART, "Type: UART" before
    BlueZ 4.62; with a USB adapter plugged in, hci0 may be that one), from hciconfig (stock and 6.18
    have it); '' when unknown."""
    r = hub.run("hciconfig 2>/dev/null")
    if r.returncode != 0:
        return ""
    for block in re.split(r"\n(?=\S)", r.stdout.decode(errors="replace")):
        m = re.search(r"BD Address:\s*([0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2}){5})", block)
        if re.search(r"\b(?:Bus|Type): UART\b", block) and m and m.group(1) != "00:00:00:00:00:00":
            return m.group(1).upper()
    return ""


def read_store(hub: Hub) -> bytes | None:
    """The Hub's key store, None when there is none. SystemExit for one that is not a store."""
    data = hub.read_file(HUB_KEYS)
    if data and not data.startswith(TLV_MAGIC):
        raise SystemExit(f"Error: {HUB_KEYS} on the Hub is not a BTstack key store: nothing was changed.")
    return data


def profiles_with(current: bytes | None, added: list[LinkKey]) -> bytes | None:
    """bt_host_profiles with a keyboard line for each added host that has none; None: unchanged."""
    text = (current or b"").decode("utf-8", "replace")
    have = {line.split()[0].upper() for line in text.splitlines() if line.split()}
    lines = [f"{k.addr} kbd\n" for k in added if k.addr not in have]
    if not lines:
        return None
    return (text + ("" if not text or text.endswith("\n") else "\n") + "".join(lines)).encode()


def swap_command(store_md5: str | None, profiles: bool) -> str:
    """The shell command that puts the new store (and profiles) in place with hub_btstack stopped.
    Exit 3: the store changed since it was read (a pairing in between), nothing was changed.
    Exit 4: another tool's lock stayed. The .new files and our lock go in every case."""
    tmp_keys, tmp_prof = "/tmp/stock_bt_keys.tlv", "/tmp/stock_bt_profiles"
    stage = f"cp {tmp_keys} {HUB_KEYS}.new && cp {tmp_keys} {HUB_KEYS_OLD}.new"
    move = f"mv {HUB_KEYS}.new {HUB_KEYS} && mv {HUB_KEYS_OLD}.new {HUB_KEYS_OLD}"
    if profiles:
        stage += f" && cp {tmp_prof} {HUB_PROFILES}.new"
        move += f" && mv {HUB_PROFILES}.new {HUB_PROFILES}"
    want = store_md5 or "none"
    return (f"i=0; while [ -e {BT_LOCK} ] && [ $i -lt {LOCK_WAIT_S} ]; do sleep 1; i=$((i+1)); done; "
            f"if [ -e {BT_LOCK} ]; then rm -f {tmp_keys} {tmp_prof}; exit 4; fi; "
            f"touch {BT_LOCK}; killall -9 hub_btstack 2>/dev/null; sleep 1; "
            f"if [ -e {HUB_KEYS} ]; then set -- $(md5sum {HUB_KEYS}); m=$1; else m=none; fi; "
            f"if [ \"$m\" != {want} ]; then r=3; else {stage} && {move} && sync; r=$?; fi; "
            f"rm -f {HUB_KEYS}.new {HUB_KEYS_OLD}.new {HUB_PROFILES}.new {BT_LOCK} {tmp_keys} {tmp_prof}; exit $r")


def apply(stock: StockBluetooth, hub: Hub, dry_run: bool, force: bool = False,
          adapter: str | None = None) -> int:
    if hub.text("[ -d /data/harmony ] && echo ok; true").strip() != "ok":
        raise SystemExit("Error: the Hub runs no Harmony-NG (/data/harmony is missing): install it first.")
    keys: list[LinkKey] = []
    unchecked = False   # keys left out: the Hub's address could not be read
    stock.warn_damage()
    if stock.with_keys():
        own = hub_bt_addr(hub)
        if own:
            keys = stock.adapters.get(own, [])
            if not keys:
                print(f"[!] The backup has keys of {', '.join(stock.with_keys())}, this Hub is {own}: link "
                      "keys work only on the Hub that made them, so these would connect nothing. Nothing "
                      "was changed.")
                return 1
        elif not force:
            print("[!] The Hub's Bluetooth address could not be read (hciconfig, the adapter on UART), so "
                  "the backup cannot be checked to be of this Hub: its keys are left out (the patch files "
                  "are still checked). Run again with --force to add the keys anyway.")
            unchecked = True
        else:
            keys = pick_adapter(stock, adapter)

    missing: list[str] = []
    if hub.text("uname -r").startswith("6."):
        have = {}
        for line in hub.text(f"cd {HUB_FIRMWARE} 2>/dev/null && md5sum * 2>/dev/null; true").splitlines():
            fields = line.split()
            if len(fields) == 2:
                have[fields[1].lstrip("*")] = fields[0]
        missing = [n for n, data in stock.patches.items() if have.get(n) != hashlib.md5(data).hexdigest()]
        for name in PATCH_FILES:
            if name not in have and name not in stock.patches:
                print(f"[!] {name} is neither on the Hub nor in the backup: Bluetooth runs without the "
                      "chip's patches")
        for name in missing:
            print(f"  {name}: patch file {'replaced' if name in have else 'added'} in {HUB_FIRMWARE}")

    added: list[LinkKey] = []
    for attempt in range(SWAP_TRIES):
        current = read_store(hub)
        merge = merge_keys(current or b"", keys)
        if attempt == 0:
            for addr in merge.kept:
                print(f"  {addr}: paired with Harmony-NG already, its key stays")
            for key in merge.added:
                print(f"  {key.addr}{' (' + key.name + ')' if key.name else ''}: link key added")
            for key in merge.no_room:
                print(f"[!] {key.addr}: no room (the Hub keeps {LINK_KEYS_MAX} hosts): pair it again after "
                      "forgetting one")
            if dry_run:
                print("Dry run: nothing was changed.")
                return 1 if unchecked else 0
            if not merge.added and not missing:
                print("Nothing to add: the Hub has these keys and patch files already."
                      if not unchecked else "No patch file to add.")
                return 1 if unchecked else 0
            for name in missing:
                hub.text(f"mkdir -p {HUB_FIRMWARE}")
                hub.push_new(stock.patches[name], f"{HUB_FIRMWARE}/{name}")
                hub.text(f"mv '{HUB_FIRMWARE}/{name}.new' '{HUB_FIRMWARE}/{name}' && sync")
        if not merge.added:
            break
        profiles = profiles_with(hub.read_file(HUB_PROFILES), merge.added)
        try:
            hub.push(merge.data, "/tmp/stock_bt_keys.tlv")
            if profiles is not None:
                hub.push(profiles, "/tmp/stock_bt_profiles")
        except SystemExit:
            # the keys do not stay in /tmp
            if hub.run("rm -f /tmp/stock_bt_keys.tlv /tmp/stock_bt_profiles").returncode != 0:
                print("[!] The Hub does not answer: /tmp/stock_bt_keys.tlv may hold the link keys there until "
                      "the Hub restarts.")
            raise
        # hub_btstack keeps the store in memory and rewrites it: stopped while the file changes,
        # started again by init.sh within seconds once the lock goes
        r = hub.run(swap_command(hashlib.md5(current).hexdigest() if current is not None else None,
                                 profiles is not None))
        if r.returncode == 0:
            added = merge.added
            break
        if r.returncode == 4:
            raise SystemExit(f"Error: {BT_LOCK} stayed for {LOCK_WAIT_S} s (another tool uses Bluetooth): "
                             "nothing was changed in the key store; run again later.")
        if r.returncode == 255:
            raise SystemExit("Error: the link to the Hub was lost while the key store was replaced: the new "
                             "store may be in place already. Run the import again to check.")
        if r.returncode != 3:
            raise SystemExit(f"Error: the key store could not be replaced "
                             f"({r.stderr.decode(errors='replace').strip() or f'exit {r.returncode}'}): "
                             "the Hub keeps the store it had.")
        print("  The Hub's key store changed meanwhile (a pairing?): reading it again")
    else:
        raise SystemExit("Error: the Hub's key store kept changing: nothing was changed in it; run again.")

    if added:
        print(f"{len(added)} host(s) added. hub_btstack starts again in a few seconds: the hosts reconnect "
              "when they wake. Media keys reach them only after they pair again; set a host's address on "
              "its device for the Hub to connect to it.")
    if missing:
        print("Patch files added: restart the Hub (/data/harmony/safe_reboot.sh) for Bluetooth to use them.")
    return 1 if unchecked else 0


def write_private(path: pathlib.Path, data: bytes) -> None:
    """Writes a file that only its owner can read, from the start."""
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(data)
    os.chmod(path, 0o600)


def export(stock: StockBluetooth, out: pathlib.Path, adapter: str | None) -> None:
    out.mkdir(parents=True, exist_ok=True)
    stock.warn_damage()
    merge = merge_keys(b"", pick_adapter(stock, adapter))
    write_private(out / "btstack_keys.tlv", merge.data)
    for name, data in stock.patches.items():
        (out / name).write_bytes(data)
    print(f"Wrote btstack_keys.tlv ({len(merge.added)} host(s)) and {len(stock.patches)} patch file(s) to {out}")
    print("The file holds the link keys: keep it private.")


def show(stock: StockBluetooth) -> None:
    if not stock.adapters:
        print("Stock Bluetooth address: unknown")
    for adapter, keys in stock.adapters.items():
        print(f"Stock Bluetooth address: {adapter}")
        if keys:
            print("Paired hosts:")
            for key in keys:
                print(f"  {key.addr}  {key.name or '(no name)'}  (key type {key.key_type})")
        else:
            print("Paired hosts: none (the stock Hub kept no link key)")
    print("Patch files: " + (", ".join(stock.patches) if stock.patches else "none"))
    stock.warn_damage()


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
    parser.add_argument("--force", action="store_true",
                        help="apply: add the keys although the Hub's Bluetooth address cannot be read")
    parser.add_argument("--adapter", help="the stock adapter whose keys to take, when the backup has "
                                          "several (export, apply --force)")
    backup_location.add_option(parser)
    args = parser.parse_args(argv)
    backup_location.use_option(args.backup_dir)
    if args.action == "apply" and not args.hub:
        parser.error("apply needs --hub")
    if args.action == "export" and not args.out:
        parser.error("export needs --out")
    try:
        stock = read_backup(backup_folder(args.backup))
    except (stock_images.ImageError, OSError, zlib.error, lzma.LZMAError, struct.error) as e:
        raise SystemExit(f"Error: the backup could not be read: {e}") from e
    if args.action == "show":
        show(stock)
        return 0
    if args.action == "export":
        export(stock, args.out, args.adapter)
        return 0
    return apply(stock, Hub(args.hub, args.key), args.dry_run, args.force, args.adapter)


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    sys.exit(main())
