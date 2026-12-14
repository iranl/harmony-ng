#!/usr/bin/env python3
"""Records what tools/restore_stock.py sends to a rooted stock Hub over SSH (its steps 2 to 5,
`restore_stock_configuration`), for the Rust port (app/core/src/hub/restore_stock.rs) to send the
same, command for command.

    python app/core/tests/fixtures/restore_stock_transcript.py > app/core/tests/fixtures/restore_stock_transcript.json

--tools names the tools folder to record (default: the harmony-ng-tools checkout next to this
one when there is one, else tools/ of this checkout). The fake Hub answers as the one in
restore_stock.rs's tests does (same rules, same files): run it again, and commit the JSON,
whenever restore_stock.py (or the BusyBox staging of root_hub_usb.py) changes what it sends.
Each entry is what goes over SSH: ["run", command] or ["send", command, bytes] (input on stdin:
the BusyBox, or an archive for tar). The USB root (step 1) is not recorded: the Rust port leaves
it to hub::root and hub::wifi. No real Hub, no network: every ssh call is answered here.
"""

from __future__ import annotations

import argparse
import contextlib
import io
import json
import os
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import time

REPO = pathlib.Path(__file__).resolve().parents[4]

# The files, the same in the Rust test (restore_stock.rs, tests::files)
BUSYBOX = b"\x7fELF\x01\x02\x01" + bytes(11) + b"\x00\x08" + bytes(4000)
STOCK_BACKUP = [
    ("cache/log.txt", b"cache\n" * 50),
    ("data/resources/ui/home.png", b"\x89PNG" + bytes(3000)),
    ("data/resources/strings.lua", b"return {}\n"),
    ("data/hub.db", bytes(5000)),
]
# a stock backup taken after the stock files were removed: no data/resources
EMPTIED_BACKUP = [
    ("cache/log.txt", b"cache\n" * 50),
    ("data/hub.db", bytes(5000)),
]
STOCK_COPY = [
    ("data/resources/ui/home.png", b"\x89PNG" + bytes(3000)),
    ("data/resources/strings.lua", b"return {}\n"),
]
# named like a copy of the Hub's stock files, but holds none
NOT_A_COPY = [("data/other.txt", b"other\n")]
MAC = "00:11:22:33:44:55"


def tar_bytes(files: list[tuple[str, bytes]]) -> bytes:
    """A GNU tar of files ending right after its two end blocks (as the tar crate writes it:
    tarfile pads to a 10 KiB record, which would change the sizes sent)."""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.GNU_FORMAT) as tf:
        for name, data in files:
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mode = 0o644
            tf.addfile(info, io.BytesIO(data))
        end = tf.offset
    return buf.getvalue()[:end + 1024]


SCENARIOS = {
    # the Hub's /cache/bin/busybox works: copied to /tmp for the extraction
    "normal": dict(backup=STOCK_BACKUP, pure=False, explicit=False, hub_bb="/cache/bin/busybox",
                   hub_bb_runs=True, cp_works=True, hub_resources=True),
    # no BusyBox on the Hub: this computer's is staged; Dropbear removed at the end
    "pure_stock": dict(backup=STOCK_BACKUP, pure=True, explicit=False, hub_bb="",
                       hub_bb_runs=False, cp_works=True, hub_resources=True),
    # --stock-resources named; a wrong /tmp/busybox from an earlier run is replaced
    "stock_resources": dict(backup=EMPTIED_BACKUP, pure=False, explicit=True, hub_bb="/tmp/busybox",
                            hub_bb_runs=False, cp_works=True, hub_resources=False),
    # the copy found by the Hub's MAC (the newest that holds data/resources); the Hub's BusyBox
    # works but cannot be copied to /tmp, so this computer's is staged
    "stock_resources_found": dict(backup=EMPTIED_BACKUP, pure=False, explicit=False,
                                  hub_bb="/cache/bin/busybox", hub_bb_runs=True, cp_works=False,
                                  hub_resources=False),
}


class FakeHub:
    """A rooted stock Hub, answering as restore_stock.rs's tests::FakeHub."""

    def __init__(self, sc: dict, stock_files_cmd: str, lookup: str, probe: str):
        self.sc = sc
        self.stock_files_cmd = stock_files_cmd
        self.lookup = lookup
        self.probe = probe
        self.staged = False
        self.log: list[list] = []

    def answer(self, cmd: str) -> tuple[int, str]:
        sc = self.sc
        if cmd == "uname -m":
            return 0, "mips\n"
        if cmd == "uname -r":
            return 0, "2.6.31\n"
        if cmd == self.lookup:
            return 0, sc["hub_bb"] + "\n"
        if cmd.endswith(" " + self.probe):
            bb = cmd[: -len(self.probe) - 1]
            works = (self.staged and bb == "/tmp/busybox") or (
                bb == sc["hub_bb"] and sc["hub_bb_runs"] and not (bb == "/tmp/busybox"))
            return (0 if works else 1), ""
        if cmd.startswith("cp -f "):
            return (0, "copied\n") if sc["cp_works"] else (1, "")
        if cmd == self.stock_files_cmd:
            return 0, ("13 0123456789abcdef0123456789abcdef /data/resources/strings.lua\n"
                       if sc["hub_resources"] else "")
        if cmd == "cat /sys/class/net/ath0/address 2>/dev/null":
            return 0, MAC + "\n"
        if cmd == "rm -f /tmp/busybox":
            self.staged = False
        return 0, ""

    def run(self, args, **kwargs):
        cmd = args[-1]
        self.log.append(["run", cmd])
        rc, out = self.answer(cmd)
        if kwargs.get("text"):
            return subprocess.CompletedProcess(args, rc, out, "")
        return subprocess.CompletedProcess(args, rc, out.encode(), b"")

    def send(self, cmd: str, data: bytes) -> int:
        self.log.append(["send", cmd, len(data)])
        if cmd == "cat > /tmp/busybox && chmod 755 /tmp/busybox":
            self.staged = True
        return 0


class FakePopen:
    """extract_archive's ssh with the archive on stdin."""

    hub: FakeHub

    def __init__(self, args, **kwargs):
        self.cmd = args[-1]
        self.stdin = io.BytesIO()
        self.returncode = None

    def communicate(self, timeout=None):
        self.returncode = FakePopen.hub.send(self.cmd, self.stdin.getvalue())
        return b"", b""


def transcript(tools: pathlib.Path, name: str) -> list[list]:
    sc = SCENARIOS[name]
    sys.path.insert(0, str(tools.parent))
    sys.path.insert(0, str(tools))
    import restore_stock as rs  # noqa: E402
    import backup_hub  # noqa: E402
    import ssh_hostkeys  # noqa: E402
    usb = sys.modules["tools.root_hub_usb"]

    hub = FakeHub(sc, backup_hub.STOCK_FILES_CMD, usb.HUB_BUSYBOX_LOOKUP, usb.STOCK_BUSYBOX_PROBE)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        backups = tmp / "backups"
        backups.mkdir()
        backup = backups / "stock_hub_backup_20261201_100000.tar"
        backup.write_bytes(tar_bytes(sc["backup"]))
        busybox = tmp / "busybox"
        busybox.write_bytes(BUSYBOX)
        explicit = None
        if sc["explicit"]:
            explicit = tmp / "elsewhere.tar"
            explicit.write_bytes(tar_bytes(STOCK_COPY))
        else:
            older = backups / "stock_resources_001122334455.tar"
            older.write_bytes(tar_bytes(STOCK_COPY))
            newer = backups / "stock_resources_001122334455_20261101.tar"
            newer.write_bytes(tar_bytes(NOT_A_COPY))
            os.utime(older, (1_700_000_000, 1_700_000_000))
            os.utime(newer, (1_800_000_000, 1_800_000_000))

        FakePopen.hub = hub
        saved = (subprocess.run, subprocess.Popen, time.sleep, ssh_hostkeys.ssh_options,
                 ssh_hostkeys.run_with_input, usb.find_busybox_binary, rs.BACKUP_DIR)
        subprocess.run = hub.run
        subprocess.Popen = FakePopen
        time.sleep = lambda s: None
        ssh_hostkeys.ssh_options = lambda host: []
        ssh_hostkeys.run_with_input = lambda cmd, data, timeout=120: subprocess.CompletedProcess(
            cmd, hub.send(cmd[-1], data), b"", b"")
        usb.find_busybox_binary = lambda: busybox
        rs.BACKUP_DIR = backups
        try:
            # main(): the checks before the root, then the restore over SSH
            members = rs.validate_backup_archive(backup)
            if explicit:
                assert rs.usable_stock_copy(explicit)
            rs.restore_stock_configuration("10.0.0.9", tmp / "no_key", backup, sc["pure"], members,
                                           explicit)
        finally:
            (subprocess.run, subprocess.Popen, time.sleep, ssh_hostkeys.ssh_options,
             ssh_hostkeys.run_with_input, usb.find_busybox_binary, rs.BACKUP_DIR) = saved
    return hub.log


def main() -> None:
    sibling = REPO.parent / "harmony-ng-tools" / "tools"
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--tools", type=pathlib.Path,
                        default=sibling if (sibling / "restore_stock.py").is_file() else REPO / "tools")
    args = parser.parse_args()
    with contextlib.redirect_stdout(io.StringIO()):
        result = {name: transcript(args.tools.resolve(), name) for name in SCENARIOS}
    json.dump(result, sys.stdout, indent=1)
    sys.stdout.write("\n")


if __name__ == "__main__":
    main()
