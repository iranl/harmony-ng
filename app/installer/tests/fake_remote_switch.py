#!/usr/bin/env python3
"""The switch of a stock remote to the Linux 6.18 system against a fake remote, for the runner's
Cancel test (issue #805): the real tools/install_remote.py runs its kernel6 step, which runs the real
tools/install_remote_kernel6.py; only the remote is fake, its files in memory
(tests/test_install_remote_kernel6.py's FakeRemote), and every volume it backs up is read by a child
process of the tool, as ssh is, slowly. Three processes, as on a real switch.

    fake_remote_switch.py --json --remote DIR    the installer (the runner starts it)

The installer starts this file again as each tool: deploy_remote.py (ends at once) and
install_remote_kernel6.py (DIR in FAKE_REMOTE_DIR). What the test reads in DIR:

    beat-tool, beat-ssh   a byte every BEAT seconds while that process runs
    kernel-written        made when anything is written to the remote's "kernel" volume
    backups/              the tool's backup folder
"""

from __future__ import annotations

import os
import pathlib
import subprocess
import sys
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent.parent.parent
sys.path[:0] = [str(REPO / "tools"), str(REPO / "tests")]
import install_core  # noqa: E402
import install_remote  # noqa: E402
import install_remote_kernel6 as irk  # noqa: E402
from test_install_remote_kernel6 import FakeRemote, uimage  # noqa: E402

DIR_ENV = "FAKE_REMOTE_DIR"
BEAT = 0.05
# the "ssh" that reads a volume: a byte of it every BEAT seconds to stdout, and a beat each time
SLOW_CAT = ("import pathlib, sys, time\n"
            "data, beat = pathlib.Path(sys.argv[1]).read_bytes(), open(sys.argv[2], 'ab', buffering=0)\n"
            "for i in range(len(data)):\n"
            "    sys.stdout.buffer.write(data[i:i + 1]); sys.stdout.flush(); beat.write(b'.'); time.sleep(float(sys.argv[3]))\n")
STOCK_KERNEL = uimage("Linux-2.6.37-ge384483", pad=1000)   # 1164 bytes: about a minute to read


def beat(path: pathlib.Path) -> None:
    """A byte to path every BEAT seconds, for as long as this process runs"""
    def run() -> None:
        with open(path, "ab", buffering=0) as f:
            while True:
                f.write(b".")
                time.sleep(BEAT)
    threading.Thread(target=run, daemon=True).start()


class FolderRemote(FakeRemote):
    """FakeRemote whose volumes are read by a child process, and that says in its folder when its
    "kernel" volume is written"""

    def __init__(self, host: str, key: str | None):
        super().__init__({"/data/init.sh": b"factory_reset_pending", "/dev/ubi0_0": STOCK_KERNEL,
                          irk.AUTHORIZED_KEYS: b"ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI" + b"A" * 43 + b"\n"})
        self.host, self.dir = host, pathlib.Path(os.environ[DIR_ENV])

    def run(self, cmd: str, check: bool = True, timeout: int = 600) -> str:
        if "ubiupdatevol /dev/ubi0_0 " in cmd:
            (self.dir / "kernel-written").touch()
        return super().run(cmd, check, timeout)

    def pull(self, remote: str, local: pathlib.Path, size: int | None = None) -> None:
        source = self.dir / "volume"
        source.write_bytes(self.files[remote])
        with open(local, "wb") as f:   # as Hub.pull runs ssh
            subprocess.run([sys.executable, "-c", SLOW_CAT, str(source), str(self.dir / "beat-ssh"), str(BEAT)],
                           stdout=f, check=True, timeout=900)

    def pull_volumes(self, parts, stop=lambda: False, bb=""):
        """As Hub.pull_volumes, each volume by a slow child process"""
        for dev, _, local in parts:
            self.pull(dev, local)
        return []


def bundle(folder: pathlib.Path) -> pathlib.Path:
    """A remote release bundle's tools/ in folder: the 6.18 files install_remote_kernel6.py checks"""
    (folder / "kernel6").mkdir(parents=True)
    (folder / "bin").mkdir()
    (folder / "kernel6" / "harmony-remote.uImage").write_bytes(uimage("Linux-6.18.65-harmony"))
    for name in ("harmony-remote-rootfs.sqfs", "init", "usb_gadget.sh", "layout.sh"):
        (folder / "kernel6" / name).write_bytes(name.encode())
    for name in ("busybox", "dropbearmulti_musl"):
        (folder / "bin" / name).write_bytes(name.encode())
    (folder / "factory_reset.sh").write_bytes(b"#!/bin/sh\n")
    return folder / "tools"


def kernel6_tool(argv: list[str]) -> None:
    """install_remote_kernel6.py's own main(), on a FolderRemote and a bundle in FAKE_REMOTE_DIR"""
    folder = pathlib.Path(os.environ[DIR_ENV])
    beat(folder / "beat-tool")
    irk.Remote = FolderRemote
    irk.HERE = bundle(folder / "bundle")
    sys.argv = [irk.__file__, *argv]
    irk.main()


class Switch(install_remote.Installer):
    """install_remote.py's kernel6 step on a stock remote, its tools this file"""

    STEPS = ("kernel6",)

    def __init__(self, ui: install_remote.Ui):
        super().__init__(ui, install_remote.parse_args(["--json"]))
        self.mode = irk.STOCK

    def tool(self, candidates: tuple[pathlib.Path, ...]) -> pathlib.Path:
        return pathlib.Path(__file__)


def main() -> int:
    if sys.argv[1:2] != ["--json"]:   # started as a tool
        if sys.argv[1:2] != ["--ip"]:   # deploy_remote.py --ip ...: nothing to do
            kernel6_tool(sys.argv[1:])
        return 0
    folder = pathlib.Path(sys.argv[sys.argv.index("--remote") + 1])
    os.environ |= {DIR_ENV: str(folder), "HNG_BACKUP_DIR": str(folder / "backups"),
                   "HARMONY_KNOWN_HOSTS": str(folder / "known_hosts")}
    sys.stdin.reconfigure(encoding="utf-8")
    ui = install_remote.Ui(True, out=install_core.json_stdout())
    return install_remote.install(ui, Switch(ui))


if __name__ == "__main__":
    sys.exit(main())
