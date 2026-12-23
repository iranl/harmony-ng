#!/usr/bin/env python3
"""The stock Hub's setup (devices, activities, remote maps) from the stock partition backup.

A deploy brings in the stock setup while it is still on the Hub (build/deploy_hub.py reads
/data/resources over SSH). After the switch to Linux 6.18 it is gone from the Hub, but the switch
kept the stock data partition in its backup (backups/<hub>-<time>/data.bin). This tool reads
/data/resources from there (tools/stock_images.py) and runs the same migration as the deploy
(tools/migrate_hub_configs.py):

  show      lists the stock activities and devices the backup holds
  export    writes the migrated configuration to a folder (nothing on the Hub)
  apply     puts it on the Hub in place of its devices, activities and remote maps; the Hub's
            settings.json stays. The Hub's configuration is saved to the backups folder first, and
            a Hub that has activities of its own is refused without --replace.

The stock Bluetooth pairings are a separate step: tools/stock_bt_import.py.

Examples:
  python3 tools/stock_config_import.py show backups/10.234.234.97-20261222-152707
  python3 tools/stock_config_import.py apply backups/10.234.234.97-20261222-152707 --hub 192.168.1.20
"""

from __future__ import annotations

import argparse
import contextlib
import io
import json
import pathlib
import posixpath
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import backup_hub  # noqa: E402
import backup_location  # noqa: E402
import migrate_hub_configs  # noqa: E402
import stock_bt_import  # noqa: E402
import stock_images  # noqa: E402

STOCK_RESOURCES = "/data/resources"
HUB_DIR = "/data/harmony"
HUB_CONFIG = "/data/harmony/config"
# the marks build/deploy_hub.py uses: an import that did not finish, a setup left out on purpose
PARTIAL_MARK = "/data/harmony/config/.stock_import_unfinished"
LEFT_OUT_MARK = "/data/harmony/config/.stock_setup_left_out"


def extract_resources(system: stock_images.StockSystem, dest: pathlib.Path) -> int:
    """Copies /data/resources of the stock system to dest/resources; the number of files."""
    count = 0

    def walk(path: str, out: pathlib.Path) -> None:
        nonlocal count
        for name in system.listdir(path):
            if name in (".", "..") or "/" in name:
                continue
            child = posixpath.join(path, name)
            if system.isfile(child):
                out.mkdir(parents=True, exist_ok=True)
                (out / name).write_bytes(system.read(child))
                count += 1
            elif system.listdir(child):
                walk(child, out / name)

    walk(STOCK_RESOURCES, dest / "resources")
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
            entry = item.get("Device") if isinstance(item.get("Device"), dict) else item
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
        try:
            system = stock_images.StockSystem.from_folder(folder)
        except (stock_images.ImageError, OSError) as e:
            raise SystemExit(f"Error: the backup could not be read: {e}") from e
        if not system.data:
            raise SystemExit(f"Error: {folder} holds no data.bin, the stock data partition with the setup.")
        self.files = extract_resources(system, self.root)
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

    def close(self) -> None:
        self._tmp.cleanup()

    def uploads(self, keep_settings: bool) -> list[tuple[pathlib.Path, str]]:
        """(local, remote) as deploy_hub's push_migrated_config: config/*.json, then the remote
        maps; devices.json last (a Hub without it imports again)."""
        out = [(f, f"{HUB_CONFIG}/{f.name}") for f in sorted((self.out / "config").glob("*.json"))
               if not (keep_settings and f.name == "settings.json")]
        out += [(f, f"{HUB_DIR}/{f.name}") for f in sorted(self.out.glob("*.json"))]
        out.sort(key=lambda u: u[1] == f"{HUB_CONFIG}/devices.json")
        return out


def show(m: Migrated) -> None:
    print(f"Stock setup: {m.files} file(s) in /data/resources")
    print(f"Activities ({len(m.activities)}): " + (", ".join(m.activities) or "none"))
    print(f"Devices ({len(m.devices)}): " + (", ".join(m.devices) or "none"))
    print(f"Migrated: {m.stats.get('devices', 0)} device(s), {m.stats.get('activities', 0)} activities")
    for w in m.warnings:
        print(f"[!] {w}")


def export(m: Migrated, out: pathlib.Path) -> None:
    out.mkdir(parents=True, exist_ok=True)
    for src in sorted(p for p in m.out.rglob("*") if p.is_file()):
        dst = out / src.relative_to(m.out)
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(src.read_bytes())
    show(m)
    print(f"Wrote the migrated configuration to {out}. It can hold the Wi-Fi passphrase: keep it private.")


def hub_activity_count(hub: stock_bt_import.Hub) -> int:
    r = hub.run(f"cat {HUB_CONFIG}/activities.json 2>/dev/null")
    try:
        return len(json.loads(r.stdout or b"{}").get("activities") or [])
    except ValueError:
        return 0


def save_hub_config(hub: stock_bt_import.Hub, backups: pathlib.Path) -> pathlib.Path:
    """The Hub's configuration files (config/ and the remote maps) as a tar, before they change."""
    stamp = time.strftime("%Y%m%d-%H%M%S")
    target = backups / f"{hub.host}-config-before-stock-import-{stamp}.tar.gz"
    r = hub.run(f"cd {HUB_DIR} && tar czf - config $(ls *.json 2>/dev/null)")
    if r.returncode != 0 or len(r.stdout) < 64:
        raise SystemExit("Error: the Hub's configuration could not be saved first: nothing was changed. "
                         f"{r.stderr.decode(errors='replace').strip()}")
    backups.mkdir(parents=True, exist_ok=True)
    target.write_bytes(r.stdout)
    target.chmod(0o600)
    return target


def apply(m: Migrated, hub: stock_bt_import.Hub, replace: bool, dry_run: bool, backups: pathlib.Path) -> int:
    if hub.text(f"[ -d {HUB_DIR} ] && echo ok; true").strip() != "ok":
        raise SystemExit("Error: the Hub runs no Harmony-NG (/data/harmony is missing): install it first.")
    own = hub_activity_count(hub)
    show(m)
    if own and not replace:
        print(f"[!] The Hub has {own} activities of its own. The stock setup takes the place of its devices, "
              "activities and remote maps: run again with --replace to do that. Nothing was changed.")
        return 1
    keep_settings = hub.text(f"[ -f {HUB_CONFIG}/settings.json ] && echo 1; true").strip() == "1"
    uploads = m.uploads(keep_settings)
    if dry_run:
        for _, dst in uploads:
            print(f"  would write {dst}")
        print("Dry run: nothing was changed.")
        return 0
    saved = save_hub_config(hub, backups)
    print(f"The Hub's configuration was saved to {saved}")
    hub.text(f"mkdir -p {HUB_CONFIG} && : > {PARTIAL_MARK}")
    for src, dst in uploads:
        hub.push(src.read_bytes(), f"{dst}.new")
        hub.text(f"mv '{dst}.new' '{dst}'")
    hub.text(f"rm -f {PARTIAL_MARK} {LEFT_OUT_MARK}")
    # hub_daemon reads the configuration when it starts
    hub.run(f"if [ -x {HUB_DIR}/init.sh ]; then {HUB_DIR}/init.sh restart >/dev/null 2>&1 & fi")
    print(f"Stock setup imported ({m.stats.get('devices', 0)} device(s), {m.stats.get('activities', 0)} "
          "activities). The Hub's services restart now; push the configuration to the remotes in the app.")
    print(f"To undo: copy the files in {saved.name} back to {HUB_DIR} and restart the Hub.")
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
                        help="apply: also on a Hub that has activities of its own (they are replaced)")
    parser.add_argument("--dry-run", action="store_true", help="apply: say what would change, change nothing")
    backup_location.add_option(parser)
    args = parser.parse_args(argv)
    backup_location.use_option(args.backup_dir)
    if args.action == "apply" and not args.hub:
        parser.error("apply needs --hub")
    if args.action == "export" and not args.out:
        parser.error("export needs --out")
    folder = stock_bt_import.backup_folder(args.backup)
    m = Migrated(folder)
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
