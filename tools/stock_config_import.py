#!/usr/bin/env python3
"""The stock Hub's setup (devices, activities, remote maps) from the stock partition backup.

A deploy brings in the stock setup while it is still on the Hub (build/deploy_hub.py reads
/data/resources over SSH). After the switch to Linux 6.18 it is gone from the Hub, but the switch
kept the stock data partition in its backup (backups/<hub>-<time>/data.bin). This tool reads
/data/resources from there (tools/stock_images.py) and runs the same migration as the deploy
(tools/migrate_hub_configs.py):

  show      lists the stock activities and devices the backup holds
  export    writes the migrated configuration to a folder (nothing on the Hub)
  apply     puts it on the Hub in place of its devices, activities and remote maps (the maps of
            slots 1 to 6, the Elite's and the Bluetooth remote's that the import does not write are
            removed); the Hub's settings.json stays. The Hub's configuration is saved to the backups
            folder first, and a Hub with devices or activities of its own is refused without
            --replace. All files are copied as .new first, then moved in one step with the Hub's
            services stopped: an import that fails on the way changes nothing.

The stock Bluetooth pairings are a separate step: tools/stock_bt_import.py.

Examples:
  python3 tools/stock_config_import.py show backups/<HUB_IP>-20261222-152707
  python3 tools/stock_config_import.py apply backups/<HUB_IP>-20261222-152707 --hub <HUB_IP>
"""

from __future__ import annotations

import argparse
import contextlib
import io
import json
import pathlib
import lzma
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import backup_hub  # noqa: E402
import backup_location  # noqa: E402
import migrate_hub_configs  # noqa: E402
import stock_bt_import  # noqa: E402
import stock_images  # noqa: E402

STOCK_RESOURCES = "/data/resources"
# The stock files the migration reads (tools/migrate_hub_configs.py), from the data partition only
STOCK_FILES = ("DeviceList.json", "FunctionList.json", "ActivityList.json", "MapList.json", "Context.json")
# The remote maps a Hub may have; those the import does not write go (they name the old devices)
REMOTE_MAPS = migrate_hub_configs.SLOT_MAP_FILES + ("elite_remote_map.json", "bt_remote_map.json")
HUB_DIR = "/data/harmony"
HUB_CONFIG = "/data/harmony/config"
# the marks build/deploy_hub.py uses: an import that did not finish, a setup left out on purpose
PARTIAL_MARK = "/data/harmony/config/.stock_import_unfinished"
LEFT_OUT_MARK = "/data/harmony/config/.stock_setup_left_out"


def extract_resources(system: stock_images.StockSystem, dest: pathlib.Path) -> int:
    """Copies the stock files the migration reads from /data/resources of the data partition (the
    root has no setup) to dest/resources; the number of files."""
    out = dest / "resources"
    out.mkdir(parents=True, exist_ok=True)
    count = 0
    for name in STOCK_FILES:
        path = f"{STOCK_RESOURCES}/{name}"
        if system.data and system.data.isfile(path):
            try:
                (out / name).write_bytes(system.data.read(path))
            except (stock_images.ImageError, zlib.error, lzma.LZMAError, struct.error, IndexError) as e:
                raise SystemExit(f"Error: {path} in the backup's data.bin could not be read: {e}") from e
            count += 1
    return count


def names_of(path: pathlib.Path, key: str) -> list[str]:
    """The names in a stock DeviceList ({"DevicesWithFeatures": [{"Device": {"Name"}}]}) or
    ActivityList ({"Activities": [{"Name"}]})."""
    try:
        data = json.loads(path.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        return []
    items = data.get(key) if isinstance(data, dict) else None
    out = []
    for item in items if isinstance(items, list) else []:
        if isinstance(item, dict):
            # {"Device": {...}} or {"Activity": {...}}, both forms the migration reads
            inner = item.get("Device", item.get("Activity"))
            entry = inner if isinstance(inner, dict) else item
            out.append(str(entry.get("Name") or "?"))
    return out


class Migrated:
    """The backup's stock setup, migrated in a temporary folder."""

    def __init__(self, folder: pathlib.Path):
        self._tmp = tempfile.TemporaryDirectory(prefix="stock-config-")
        self.root = pathlib.Path(self._tmp.name)
        try:
            self._load(folder)
        except BaseException:
            self._tmp.cleanup()
            raise

    def _load(self, folder: pathlib.Path) -> None:
        # the setup is on the data partition only: root.bin is not read, so a damaged one does not matter
        data_bin = folder / "data.bin"
        if not data_bin.is_file():
            raise SystemExit(f"Error: {folder} holds no data.bin, the stock data partition with the setup.")
        try:
            system = stock_images.StockSystem(stock_images.Jffs2(data_bin.read_bytes()), None)
        except (stock_images.ImageError, OSError) as e:
            raise SystemExit(f"Error: the backup's data.bin could not be read: {e}") from e
        self.files = extract_resources(system, self.root)
        # nodes with a bad CRC: an older version of a file may have been read in their place
        self.skipped = system.data.skipped
        res = self.root / "resources"
        if not (res / "DeviceList.json").is_file():
            raise SystemExit("Error: the backup's data partition holds no stock setup (/data/resources/"
                             "DeviceList.json): the Hub had none, or Harmony-NG had replaced it before the switch.")
        self.devices = names_of(res / "DeviceList.json", "DevicesWithFeatures")
        self.activities = names_of(res / "ActivityList.json", "Activities")
        self.out = self.root / "out"
        log = io.StringIO()
        try:
            with contextlib.redirect_stdout(log):
                self.stats = migrate_hub_configs.migrate(str(res), str(self.out))
        except Exception as e:  # the migration's own errors, as deploy_hub reports them
            raise SystemExit(f"Error: the migration failed: {type(e).__name__}: {e}") from e
        self.warnings = list(self.stats.get("warnings") or [])
        self.migration_log = log.getvalue()
        # no ActivityList.json: an empty list, so the Hub's own activities do not stay with the
        # stock devices
        activities = self.out / "config" / "activities.json"
        if not activities.is_file():
            activities.parent.mkdir(parents=True, exist_ok=True)
            activities.write_text('{"activities": []}\n', encoding="utf-8")

    def close(self) -> None:
        self._tmp.cleanup()

    def uploads(self, keep_settings: bool) -> list[tuple[pathlib.Path, str]]:
        """(local, remote) as deploy_hub's push_migrated_config: config/*.json, then the remote
        maps; devices.json last."""
        out = [(f, f"{HUB_CONFIG}/{f.name}") for f in sorted((self.out / "config").glob("*.json"))
               if not (keep_settings and f.name == "settings.json")]
        out += [(f, f"{HUB_DIR}/{f.name}") for f in sorted(self.out.glob("*.json"))]
        out.sort(key=lambda u: u[1] == f"{HUB_CONFIG}/devices.json")
        return out

    def maps(self) -> list[str]:
        """The remote maps the import writes."""
        return sorted(f.name for f in self.out.glob("*.json") if f.name in REMOTE_MAPS)


def show(m: Migrated) -> None:
    print(f"Stock setup: {m.files} file(s) in /data/resources")
    print(f"Activities ({len(m.activities)}): " + (", ".join(m.activities) or "none"))
    print(f"Devices ({len(m.devices)}): " + (", ".join(m.devices) or "none"))
    print(f"Migrated: {m.stats.get('devices', 0)} device(s), {m.stats.get('activities', 0)} activities")
    if m.skipped:
        print(f"[!] {m.skipped} damaged node(s) in data.bin were left out: a file may be an older "
              "version of itself. Check the lists above.")
    for w in m.warnings:
        print(f"[!] {w}")


def export(m: Migrated, out: pathlib.Path) -> None:
    out.mkdir(parents=True, exist_ok=True)
    for src in sorted(p for p in m.out.rglob("*") if p.is_file()):
        dst = out / src.relative_to(m.out)
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(src.read_bytes())
    show(m)
    print(f"Wrote the migrated configuration to {out}.")


def _count(data: bytes | None, key: str) -> int | None:
    """The entries of a devices.json or activities.json (a list, or {key: [...]}); None for a
    file that cannot be read as one: it counts as a setup of its own."""
    if data is None or not data.strip():
        return 0
    try:
        parsed = json.loads(data)
    except ValueError:
        return None
    items = parsed if isinstance(parsed, list) else parsed.get(key) if isinstance(parsed, dict) else None
    return len(items) if isinstance(items, list) else None


def hub_own_setup(hub: stock_bt_import.Hub, unfinished: bool = False) -> str:
    """What the Hub has of a setup of its own, '' for none. SystemExit when it cannot be read.
    unfinished: an earlier import left its mark, so the activities are its own; devices go up
    last (here and in a deploy) and still count."""
    found = []
    for name, key in (("devices", "devices"), ("activities", "activities")):
        if unfinished and name == "activities":
            continue
        n = _count(hub.read_file(f"{HUB_CONFIG}/{name}.json"), key)
        if n is None:
            found.append(f"a {name}.json that cannot be read")
        elif n:
            found.append(f"{n} {name}")
    return " and ".join(found)


def host_tag(host: str) -> str:
    """The Hub's address as a file name takes it (no ':' of an IPv6 address on Windows)."""
    return re.sub(r"[^A-Za-z0-9.-]", "_", host) or "hub"


def write_private(path: pathlib.Path, data: bytes) -> None:
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(data)
    os.chmod(path, 0o600)


def save_hub_config(hub: stock_bt_import.Hub, backups: pathlib.Path) -> pathlib.Path:
    """The Hub's configuration files (config/ and the remote maps) as a tar, before they change."""
    stamp = time.strftime("%Y%m%d-%H%M%S")
    target = backups / f"{host_tag(hub.host)}-config-before-stock-import-{stamp}.tar.gz"
    r = hub.run(f"cd {HUB_DIR} && tar czf - config $(ls *.json 2>/dev/null)")
    if r.returncode != 0 or len(r.stdout) < 64:
        raise SystemExit("Error: the Hub's configuration could not be saved first: nothing was changed. "
                         f"{r.stderr.decode(errors='replace').strip()}")
    backup_location.mkdir(backups)
    write_private(target, r.stdout)
    return target


def keep_report(m: Migrated, backups: pathlib.Path, hub: stock_bt_import.Hub) -> None:
    """Keeps the migration's report/ (the stock commands it left out, with their codes) in the
    backups folder, as a deploy does: the temporary folder goes when the tool ends."""
    report = m.out / "report"
    if not report.is_dir():
        return
    try:
        dropped = len(json.loads((report / "migration_dropped.json").read_text(encoding="utf-8")).get("commands", []))
    except (OSError, ValueError, AttributeError):
        dropped = None
    kept = backups / f"migration_report_{host_tag(hub.host)}_{time.strftime('%Y%m%d_%H%M%S')}"
    try:
        backup_location.mkdir(backups)
        shutil.copytree(report, kept)
    except OSError as e:
        print(f"[!] The migration report could not be kept in {kept}: {e}")
        return
    if dropped:
        print(f"[!] Stock commands left out: {dropped}, listed in {kept / 'migration_dropped.json'}")


def set_mark(hub: stock_bt_import.Hub, way_back: pathlib.Path) -> bool:
    """The mark of an unfinished import, before anything is moved: without it nothing was moved, or
    everything. It names the copy to go back to; a mark that is there already keeps its text (the
    copy from before the first import that did not finish, or nothing: a deploy's mark)."""
    return hub.run(f"[ -f {PARTIAL_MARK} ] || echo {shlex.quote(way_back.name)} > {PARTIAL_MARK} && sync").returncode == 0


def swap_command(uploads: list[str], remove: list[str]) -> str:
    """One command: the services stopped, every .new moved into place, the maps the import does not
    write removed (their names printed), the marks gone (set_mark() set the one of this import), the services started. Exit 5: there is no
    init.sh to start them."""
    moves = " && ".join(f"mv '{dst}.new' '{dst}'" for dst in uploads)
    gone = " ".join(f"'{p}'" for p in remove)
    leftovers = " ".join(f"'{dst}.new'" for dst in uploads)
    clear = f"{{ ls -1 {gone} 2>/dev/null; true; }} && rm -f {gone} && " if remove else ""
    return (f"if [ -x {HUB_DIR}/init.sh ]; then {HUB_DIR}/init.sh stop >/dev/null 2>&1; fi; "
            "killall -9 hub_daemon 2>/dev/null; "
            f"{moves} && {clear}rm -f {PARTIAL_MARK} {LEFT_OUT_MARK} && sync; "
            f"r=$?; rm -f {leftovers}; "
            f"if [ -x {HUB_DIR}/init.sh ]; then ({HUB_DIR}/init.sh start >/dev/null 2>&1 </dev/null &); "
            "elif [ $r = 0 ]; then r=5; fi; exit $r")


def undo_command(hub: stock_bt_import.Hub, uploads: list[str], saved: pathlib.Path) -> str:
    """The way back, to run on this computer: the services stopped, every file the import wrote
    removed (a Hub that had none keeps none), the saved copy unpacked, the services started."""
    remote = (f"if [ -x {HUB_DIR}/init.sh ]; then {HUB_DIR}/init.sh stop >/dev/null 2>&1; fi; "
              "killall -9 hub_daemon 2>/dev/null; "
              f"rm -f {' '.join(uploads)} && tar xzf - -C {HUB_DIR}; r=$?; "
              f"if [ -x {HUB_DIR}/init.sh ]; then ({HUB_DIR}/init.sh start >/dev/null 2>&1 </dev/null &); fi; exit $r")
    return f"{shlex.join([*hub.base, remote])} < {shlex.quote(str(saved))}"


def apply(m: Migrated, hub: stock_bt_import.Hub, replace: bool, dry_run: bool, backups: pathlib.Path) -> int:
    if hub.text(f"[ -d {HUB_DIR} ] && echo ok; true").strip() != "ok":
        raise SystemExit("Error: the Hub runs no Harmony-NG (/data/harmony is missing): install it first.")
    show(m)
    if not m.stats.get("devices"):
        print("[!] The migration gave no devices: the stock setup in the backup is empty or damaged. "
              "Nothing was changed.")
        return 1
    mark = hub.read_file(PARTIAL_MARK)
    unfinished = mark is not None
    own = hub_own_setup(hub, unfinished)
    if unfinished:
        print("  An earlier import left the Hub unfinished: its activities are replaced.")
    if own and not replace:
        print(f"[!] The Hub has {own} of its own. The stock setup takes the place of its devices, "
              "activities and remote maps: run again with --replace to do that. Nothing was changed.")
        return 1
    keep_settings = hub.read_file(f"{HUB_CONFIG}/settings.json") is not None
    uploads = m.uploads(keep_settings)
    writes = m.maps()
    remove = [f"{HUB_DIR}/{name}" for name in REMOTE_MAPS if name not in writes]
    for name in writes:
        slot = re.fullmatch(r"remote_slot(\d)_map\.json", name)
        print(f"  {name}: the map of " + (f"remote slot {slot.group(1)}" if slot else name.split("_")[0] + " remote"))
    if dry_run:
        for _, dst in uploads:
            print(f"  would write {dst}")
        for path in remove:
            print(f"  would remove {path} (if there)")
        print("Dry run: nothing was changed.")
        return 0
    # after an unfinished import the copy saved now holds its mixed setup: the way back is the
    # copy saved before it, which the mark names (set_mark())
    saved = save_hub_config(hub, backups)
    print(f"The Hub's configuration was saved to {saved}")
    way_back = saved
    if mark is not None:
        first = mark.decode(errors="replace").strip()
        if first and "/" not in first and "\\" not in first and (backups / first).is_file():
            way_back = backups / first
            print(f"  It holds what the unfinished import left; the setup before that import is in {way_back}")
        else:
            print("  It holds what the unfinished import left; the setup before that import is "
                  + (f"in {first}, which is not in {backups}" if first else "in no copy this tool knows of"))
    keep_report(m, backups, hub)
    hub.text(f"mkdir -p {HUB_CONFIG}")
    try:
        for src, dst in uploads:
            hub.push(src.read_bytes(), f"{dst}.new")
        if not set_mark(hub, way_back):
            raise SystemExit(f"Error: {PARTIAL_MARK} could not be written.")
    except SystemExit:
        hub.run("rm -f " + " ".join(f"'{dst}.new'" for _, dst in uploads) + ("" if unfinished else f" {PARTIAL_MARK}"))
        print("[!] A copy to the Hub failed: nothing was changed.")
        raise
    r = hub.run(swap_command([dst for _, dst in uploads], remove))
    if r.returncode == 255:
        # ssh's own failure: the swap may have finished, or stopped halfway
        raise SystemExit("Error: the link to the Hub was lost while the files were moved into place: the "
                         f"result is unknown. When {PARTIAL_MARK} is on the Hub, run the import again; when "
                         f"not, it is complete. The Hub's configuration before it is in {way_back}.")
    if r.returncode not in (0, 5):
        raise SystemExit(f"Error: the files could not be moved into place "
                         f"({r.stderr.decode(errors='replace').strip() or f'exit {r.returncode}'}). "
                         f"{PARTIAL_MARK} marks the import as unfinished: run it again. "
                         f"The Hub's configuration before it is in {way_back}.")
    removed = [line.rsplit("/", 1)[-1] for line in r.stdout.decode(errors="replace").splitlines() if line.strip()]
    if removed:
        print("  Removed (they named the old devices; in the saved copy): " + ", ".join(removed))
    if "bt_remote_map.json" in removed:
        print("[!] The Bluetooth remote's keys do nothing until it is set up again in the app.")
    print(f"Stock setup imported ({m.stats.get('devices', 0)} device(s), {m.stats.get('activities', 0)} "
          "activities).")
    if r.returncode == 5:
        print(f"[!] {HUB_DIR}/init.sh is missing, so the services were not started: restart the Hub "
              "(/data/harmony/safe_reboot.sh).")
    else:
        print("The Hub's services start again now; push the configuration to the remotes in the app.")
    print("To undo, put the saved files back (this removes what the import wrote; in a Linux or macOS "
          "terminal, on Windows in WSL):")
    print(f"  {undo_command(hub, [dst for _, dst in uploads], way_back)}")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    parser.add_argument("action", choices=("show", "apply", "export"))
    parser.add_argument("backup", type=pathlib.Path, help="folder of the stock partition backup")
    parser.add_argument("--hub", help="the Hub's address (apply)")
    parser.add_argument("--key", help="SSH private key (default: the newest ~/.ssh/harmony_owner_*)")
    parser.add_argument("--out", type=pathlib.Path, help="folder to write to (export)")
    parser.add_argument("--replace", action="store_true",
                        help="apply: also on a Hub that has devices or activities of its own (they are replaced)")
    parser.add_argument("--dry-run", action="store_true", help="apply: say what would change, change nothing")
    backup_location.add_option(parser)
    args = parser.parse_args(argv)
    # a name such as テレビ in a file or pipe on Windows (cp1252) must not end the tool
    with contextlib.suppress(AttributeError, ValueError):
        sys.stdout.reconfigure(errors="replace")
    backup_location.use_option(args.backup_dir)
    if args.action == "apply" and not args.hub:
        parser.error("apply needs --hub")
    if args.action == "export" and not args.out:
        parser.error("export needs --out")
    folder = stock_bt_import.backup_folder(args.backup)
    try:
        m = Migrated(folder)
    except (stock_images.ImageError, OSError, zlib.error, lzma.LZMAError, struct.error) as e:
        raise SystemExit(f"Error: the backup could not be read: {e}") from e
    try:
        if args.action == "show":
            show(m)
            return 0
        if args.action == "export":
            export(m, args.out)
            return 0
        in_place = HERE.parent / "backups"
        backups = backup_location.resolve(in_place, in_place=backup_hub.RUNS_IN_PLACE)
        return apply(m, stock_bt_import.Hub(args.hub, args.key), args.replace, args.dry_run, backups)
    finally:
        m.close()


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    sys.exit(main())
