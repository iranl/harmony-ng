#!/usr/bin/env python3
"""Records what tools/install_kernel6.py sends to a Hub, for the Rust port
(app/core/src/hub/system.rs) to send the same, command for command: the switch of a stock Hub
(roomy, tight), the update of a Hub on the 6.18 system (update: kernel and root differ, a PSKEY
file comes from the stock root folder; update-root: only the root differs; update-same: both the
same, nothing written; update-marked: both the same but a failed kernel write is marked) and the
switch of the old flash layout (old-layout: the running overlay root; old-layout-usb: data on a
USB stick, the data partition mounted here and short of room).

    python app/core/tests/fixtures/install_kernel6_transcript.py > app/core/tests/fixtures/install_kernel6_transcript.json

The fake Hub answers as the one in system.rs's tests does (same rules, same numbers): run it
again, and commit the JSON, whenever tools/install_kernel6.py changes what it sends. Each entry
is what goes over SSH: ["run", command], ["send", command, bytes] (input on stdin) or
["read", command] (output saved here). The backup folder's date is written as <date>.
"""

from __future__ import annotations

import hashlib
import importlib.util
import json
import os
import pathlib
import re
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parents[4]
sys.path.insert(0, str(REPO / "tools"))
import install_kernel6 as k  # noqa: E402

# Only tools/install_kernel6.py of this checkout is read; harmony-ng-tools has the same modes (its
# copy differs in a deploy option only). INSTALL_KERNEL6 names another copy to record from.
if os.environ.get("INSTALL_KERNEL6"):
    spec = importlib.util.spec_from_file_location("install_kernel6", os.environ["INSTALL_KERNEL6"])
    k = importlib.util.module_from_spec(spec)
    sys.path.insert(0, str(pathlib.Path(os.environ["INSTALL_KERNEL6"]).resolve().parent))
    spec.loader.exec_module(k)

KB = 1024
# the files, the same in the Rust test (system.rs, tests::files)
FLASH = b"\x27\x05\x19\x56" + bytes(1996)
ROOTFS = b"hsqs" + bytes(3_760_124)
HUB_UTIL = b"\x7fELF\x01\x02\x01" + bytes(11) + b"\x00\x08" + bytes(44)
BUSYBOX = b"\x7fELF\x01\x02\x01" + bytes(11) + b"\x00\x08" + bytes(1_138_120)
SCRIPTS = {s: f"#!/bin/sh\r\n# {s}\r\nexit 0\r\n".encode() for s in k.RESCUE_SCRIPTS}
MTD = {"kernel": "mtd1", "kernel2": "mtd2", "root": "mtd3", "mfg": "mtd4", "data": "mtd5", "cache": "mtd6"}
# a PSKEY file of the stock root folder (update)
PSKEY = b"&0001 = 0000\n"
HARMONY = "6.18.65-harmony"
MOUNTS = {
    "overlay": "overlay / overlay rw 0 0\n/dev/mtdblock5 /overlay jffs2 rw 0 0\n"
               "/dev/mtdblock6 /cache jffs2 rw 0 0\n",
    "usb": "overlay / overlay rw 0 0\n/dev/sda1 /cache vfat rw 0 0\n",
}


def partition(name: str) -> bytes:
    return name.encode() * 1000


class FakeHub(k.Hub):
    """A stock Hub just rooted, or (kernel HARMONY) a Hub on the 6.18 system, on the old flash
    layout when old_layout (mounts: a key of MOUNTS). tight: the data partition is short of room
    (3000 KB free; each file a deploy puts back frees 1500 KB), else roomy (20000 KB free).
    kernel_same, root_same: the 6.18 Hub's partitions hold these images; marked: a failed kernel
    write is marked; firmware: the PSKEY files it has."""

    def __init__(self, tight: bool, kernel: str = "2.6.31", old_layout: bool = False, mounts: str = "",
                 kernel_same: bool = False, root_same: bool = False, marked: bool = False,
                 firmware: tuple[str, ...] = k.STOCK_FIRMWARE):
        super().__init__("10.0.0.9", None)
        self.tight = tight
        self.kernel = kernel
        self.old_layout = old_layout
        self.mounts = mounts
        self.kernel_same = kernel_same
        self.root_same = root_same
        self.marked = marked
        self.firmware = firmware
        self.sent: dict[str, bytes] = {}
        self.removed = 0
        self.log: list[list] = []

    def free(self) -> int:
        free = (3000 + 1500 * self.removed) if self.tight else 20000
        for path, data in self.sent.items():
            if "cache-import/" in path or path.startswith("/cache/kernel6/"):
                free -= len(data) // KB
        return free

    def run(self, remote: str, check: bool = True, timeout: int = 600) -> str:
        self.log.append(["run", remote])
        return answer(self, remote)

    def push(self, local, remote: str) -> None:
        data = local if isinstance(local, bytes) else local.read_bytes()
        self.log.append(["send", f"cat > '{remote}'", len(data)])
        self.sent[remote] = data
        if self.run(f"md5sum '{remote}'").split()[0] != hashlib.md5(data).hexdigest():
            raise SystemExit(f"Error: {remote} does not match")

    def pull(self, remote: str, local: pathlib.Path) -> None:
        self.log.append(["read", f"cat '{remote}'"])
        local.write_bytes(partition(next(n for n, m in MTD.items() if remote == f"/dev/{m}")))
        if self.run(f"md5sum '{remote}'").split()[0] != k.md5_file(local):
            raise SystemExit("Error: the copy does not match")


def answer(hub: FakeHub, cmd: str) -> str:
    """The fake Hub's answers; system.rs's FakeHub::answer has the same rules."""
    if cmd == "uname -r":
        return hub.kernel + "\n"
    if cmd == "cat /proc/mtd":
        # the 6.18 layout has one data partition
        return "dev:    size   erasesize  name\n" + "".join(
            f'{m}: 00100000 00010000 "{n}"\n' for n, m in MTD.items()
            if n != "cache" or "harmony" not in hub.kernel or hub.old_layout)
    if cmd == "cat /proc/mounts":
        return MOUNTS.get(hub.mounts, "")
    if cmd.startswith("for f in /tmp/harmony_kernel_incomplete"):
        # hub_images_cmd: the marks, then what the kernel and root partitions hold
        kernel = FLASH if hub.kernel_same else b"an older kernel"
        root = ROOTFS if hub.root_same else b"an older root"
        return ("mark\n" if hub.marked else "") + "".join(
            f"{hashlib.sha256(b).hexdigest()}  -\n" for b in (kernel, root))
    m = re.fullmatch(r"ls '([^']+/kernel6/firmware)' 2>/dev/null; true", cmd)
    if m:
        return "".join(f"{n}\n" for n in hub.firmware)
    if cmd.startswith("ps | grep -c"):
        return "0\n"
    if cmd.startswith("ls /lib/firmware/csr8811"):
        return "ok\n"
    m = re.fullmatch(r"grep '\"(\w+)\"' /proc/mtd \| cut -d: -f1", cmd)
    if m:
        return MTD[m.group(1)] + "\n"
    m = re.match(r"md5sum '([^']+)'", cmd)
    if m:
        path = m.group(1)
        if path in hub.sent:
            return f"{hashlib.md5(hub.sent[path]).hexdigest()}  {path}\n"
        dev = next((n for n, mm in MTD.items() if path == f"/dev/{mm}"), None)
        if dev:
            return f"{hashlib.md5(partition(dev)).hexdigest()}  {path}\n"
        return ""
    if cmd.startswith("for f in '") and "/rootfs.sqfs.new'" in cmd:
        return "0\n"
    if cmd.startswith("(/cache/bin/busybox df -k"):
        return f"{hub.free()}\n"
    if cmd.startswith("walk() {"):
        return "3000\n" if hub.tight else "500\n"
    if re.match(r"rm -rf '[^']*/data/harmony/(www|icons\.tar\.gz|remote_ui\.ota\.gz|bin)'", cmd):
        hub.removed += 1
        return ""
    if cmd.startswith("chmod 755 /tmp/k6_hub_util; killall"):
        return "flash-image: wrote 2000 bytes\nrc=0\n"
    return ""


# the cases of the 6.18 Hub (the same in the Rust test: system.rs, tests::case)
CASES = {
    "update": dict(kernel=HARMONY, firmware=k.STOCK_FIRMWARE[:2]),
    "update-root": dict(kernel=HARMONY, kernel_same=True),
    "update-same": dict(kernel=HARMONY, kernel_same=True, root_same=True),
    "update-marked": dict(kernel=HARMONY, kernel_same=True, root_same=True, marked=True),
    "old-layout": dict(kernel=HARMONY, old_layout=True, mounts="overlay"),
    "old-layout-usb": dict(kernel=HARMONY, old_layout=True, mounts="usb", tight=True),
}


def transcript(tight: bool, case: str = "") -> list[list]:
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        files = tmp / "kernel6"
        (files / "static").mkdir(parents=True)
        (files / "harmony-hub-flash.uImage").write_bytes(FLASH)
        (files / "harmony-hub-rootfs.sqfs").write_bytes(ROOTFS)
        (files / "static" / "hub_util").write_bytes(HUB_UTIL)
        for name, data in SCRIPTS.items():
            (files / name).write_bytes(data)
        # the stock root folder of the update case: the PSKEY file the Hub lacks
        stock_root = None
        if case == "update":
            stock_root = tmp / "stock"
            (stock_root / "lib" / "firmware").mkdir(parents=True)
            (stock_root / "lib" / "firmware" / k.STOCK_FIRMWARE[2]).write_bytes(PSKEY)
        args = dict(CASES.get(case, {}))
        hub = FakeHub(args.pop("tight", tight), **args)
        inst = k.Installer(hub, files, files, stock_root, tmp / "backups")
        inst.rescue_bb = tmp / "busybox"
        inst.rescue_bb.write_bytes(BUSYBOX)
        # main(): what the Hub runs, an update running, then the mode
        mode = k.detect_mode(hub.run("uname -r"), hub.run("cat /proc/mtd"))
        inst.refuse_during_update()
        if mode == k.STOCK:
            inst.from_stock()
        elif mode == k.OLD_LAYOUT:
            inst.from_old_layout()
        else:
            changed = inst.update()
    log = hub.log
    if mode == k.OLD_LAYOUT:
        log = log + [["changed", True]]
    elif mode == k.CURRENT:
        log = log + [["changed", changed]]
    log = log + [["busybox_later", inst.busybox_later]]
    out = []
    for entry in log:
        entry = [re.sub(r"10\.0\.0\.9-\d{8}-\d{6}", "10.0.0.9-<date>", str(x)) if isinstance(x, str) else x
                 for x in entry]
        out.append(entry)
    return out


if __name__ == "__main__":
    import contextlib
    import io
    with contextlib.redirect_stdout(io.StringIO()):
        result = {"roomy": transcript(False), "tight": transcript(True)}
        for name in CASES:
            result[name] = transcript(False, name)
    json.dump(result, sys.stdout, indent=1)
    sys.stdout.write("\n")
