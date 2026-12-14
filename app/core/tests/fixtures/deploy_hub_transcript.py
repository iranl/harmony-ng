#!/usr/bin/env python3
"""Records what build/deploy_hub.py (and tools/backup_hub.py, which it runs) send to a Hub on the
6.18 system, for the Rust port (app/core/src/hub/deploy.rs, config_backup.rs) to send the same,
command for command.

    python app/core/tests/fixtures/deploy_hub_transcript.py > app/core/tests/fixtures/deploy_hub_transcript.json

The fake Hub answers as the one in deploy.rs's tests does (same rules, same files): run it again,
and commit the JSON, whenever deploy_hub.py or backup_hub.py changes what it sends. Each entry is
what goes over SSH: ["run", command], ["send", "cat > '<path>'", bytes] (an upload: scp for the
Python tool) or ["read", command] (output saved here). --deploy names another deploy_hub.py (the
tools/offline-icons branch's, until it is merged: its --start-fresh is what this records).
"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import importlib.util
import io
import json
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import time

REPO = pathlib.Path(__file__).resolve().parents[4]

ELF = b"\x7fELF\x01\x02\x01" + bytes(11) + b"\x00\x08" + bytes(44)
# the release the deploy sends, the same in the Rust test (deploy.rs, tests::release)
FILES = {
    "bin/hub_daemon": ELF + b"daemon",
    "bin/hub_rf": ELF + b"rf",
    "bin/hub_btstack": ELF + b"btstack",
    "bin/hub_util": ELF + b"util",
    "bin/hub_fetch": ELF + b"fetch",
    "bin/libbearssl.so.0": ELF + b"bearssl",
    "bin/platform": b"v4\n",
    "tools/bin/busybox": ELF + b"busybox",
    "scripts/init.sh": b"#!/bin/sh\n# init\n",
    "scripts/rcS.local": b"#!/bin/sh\n# rcS\n",
    "scripts/update.sh": b"#!/bin/sh\n# update\n",
    "config/cacert.pem": b"-----BEGIN CERTIFICATE-----\n",
    "VERSION": b"4.1.0\n",
    "www/index.html.gz": b"\x1f\x8b page",
    "www/favicon.png": b"\x89PNG",
    "www/assets/app.js": b"console.log(1)\n",
    "www/assets/themes/dark.css": b"body{}\n",
    # the header of a packed archive (tools/icon_pack.py is_packed): sent as it is
    "icons.tar.gz": b"\x1f\x8b\x08\x04" + bytes(8) + b"HI" + bytes(2) + b"\x01" + bytes(100),
    "kernel6/harmony-hub-flash.uImage": b"\x27\x05\x19\x56" + bytes(60),
    "kernel6/harmony-hub-rootfs.sqfs": b"hsqs" + bytes(60),
}
ACTIVITIES = json.dumps({"Activities": [
    {"Activity": {"Id": "123", "Name": "Watch TV", "ActivityOrder": 2}},
    {"Activity": {"Id": "-1", "Name": "PowerOff"}},
    {"Activity": {"Id": "456", "Name": "Listen to Music", "ActivityOrder": 1}},
]})
# What the Hub has already in the second scenario (MD5 the same: not sent)
ON_HUB = {
    "/data/harmony/VERSION": "VERSION",
    "/data/harmony/bin/hub_daemon": "bin/hub_daemon",
    "/cache/www/favicon.png": "www/favicon.png",
    "/cache/www/assets/themes/dark.css": "www/assets/themes/dark.css",
    "/cache/www/index.html.gz": "www/index.html.gz",
}


def md5(data: bytes) -> str:
    return hashlib.md5(data).hexdigest()


def tar_bytes() -> bytes:
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w", format=tarfile.GNU_FORMAT) as tf:
        info = tarfile.TarInfo("data/harmony/VERSION")
        data = b"4.0.0\n"
        info.size = len(data)
        tf.addfile(info, io.BytesIO(data))
    return out.getvalue()


class FakeHub:
    """A Hub on 6.18. again: a second deploy (Harmony-NG set up, some files there already, an old
    web asset, /cache short of room for app.js until the old assets go), else the first one
    after the switch (the stock setup on it, nothing of Harmony-NG)."""

    def __init__(self, again: bool):
        self.again = again
        self.restarted = False
        self.purged = False
        self.log: list[list] = []

    def answer(self, cmd: str) -> tuple[int, str]:
        f = FILES
        if cmd == "uname -m":
            return 0, "mips\n"
        if cmd == "uname -r":
            return 0, "6.18.65-harmony\n"
        if cmd.startswith("for f in /tmp/harmony_kernel_incomplete"):
            k = hashlib.sha256(f["kernel6/harmony-hub-flash.uImage"]).hexdigest()
            r = hashlib.sha256(f["kernel6/harmony-hub-rootfs.sqfs"]).hexdigest()
            return 0, f"{k}  -\n{r}  -\n"
        if cmd == "cat /rom/etc/harmony/platform 2>/dev/null || echo v4":
            return 0, "v4\n"
        if cmd.startswith("cat /sys/class/net/ath0/address"):
            return 0, "00:11:22:aa:bb:cc\n"
        if cmd.startswith("walk() {"):
            return 0, "" if self.again else "120 0123 /data/resources/DeviceList.json\n"
        if cmd == "[ -f /data/harmony/config/devices.json ] && echo 1 || echo 0":
            return 0, "1\n" if self.again else "0\n"
        if cmd == "[ -f /data/resources/DeviceList.json ] && echo 1 || echo 0":
            return 0, "1\n"
        if cmd == "cat /data/resources/ActivityList.json 2>/dev/null":
            return 0, ACTIVITIES
        if cmd.startswith("md5sum /data/harmony/bin/*"):
            if not self.again:
                return 0, ""
            return 0, "".join(f"{md5(f[src])}  {dst}\n" for dst, src in ON_HUB.items())
        if cmd.startswith("mkdir -p '"):
            if self.again and "/cache/www/assets/app.js" in cmd and not self.purged:
                return 0, "10 30000 0\n"
            return 0, "20000 30000 0\n"
        if cmd.startswith("s='"):
            return 0, "ok\n"
        if cmd.startswith("for f in /cache/www/assets/*"):
            return 0, "app.js\nold.js\n" if self.again else ""
        if cmd.startswith("rm -f '/cache/www/assets/"):
            self.purged = True
            return 0, ""
        if cmd.startswith("cur=$(cat /data/harmony/skin"):
            return 0, "15\n"
        if cmd == "pidof hub_daemon hub_rf hub_btstack 2>/dev/null || true":
            return 0, "201 202 203\n" if self.restarted else "101 102 103\n"
        if cmd.startswith("for f in /data/harmony/bin/* /data/harmony/*.sh"):
            self.restarted = True
            return 0, ""
        if cmd == "pidof hub_daemon 2>/dev/null || true":
            return 0, "201\n" if self.restarted else "101\n"
        return 0, ""

    def run_ssh(self, cmd: str) -> subprocess.CompletedProcess:
        self.log.append(["run", cmd])
        code, out = self.answer(cmd)
        return subprocess.CompletedProcess(["ssh", cmd], code, out, "")

    def subprocess_run(self, args, **kw):
        """ssh (backup_hub) and scp (uploads), as the Python tools call them"""
        if args[0] == "scp":
            src, dst = args[-2], args[-1]
            self.log.append(["send", f"cat > '{dst.split(':', 1)[1]}'", len(pathlib.Path(src).read_bytes())])
            return subprocess.CompletedProcess(args, 0, "", "")
        cmd = args[-1]
        out_file = kw.get("stdout")
        if out_file is not None and out_file is not subprocess.PIPE:
            self.log.append(["read", cmd])
            out_file.write(tar_bytes())
            return subprocess.CompletedProcess(args, 0, None, b"")
        self.log.append(["run", cmd])
        code, out = self.answer(cmd)
        text = kw.get("text")
        return subprocess.CompletedProcess(args, code, out if text else out.encode(), "" if text else b"")


def transcript(deploy_path: pathlib.Path, again: bool) -> list[list]:
    sys.path.insert(0, str(deploy_path.parent.parent / "tools"))
    spec = importlib.util.spec_from_file_location("deploy_hub", deploy_path)
    dh = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(dh)
    import backup_hub
    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp) / "release"
        for rel, data in FILES.items():
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
            (root / rel).write_bytes(data)
        hub = FakeHub(again)
        d = dh.HubDeployer("10.0.0.9", no_backup=again, skip_kernel_check=not again,
                           start_fresh=not again)
        # the release folder made here, as __init__ sets it for a bundle next to deploy_hub.py
        d.script_dir, d.repo_root, d.bundle_layout = root, root.parent, True
        d.bin_dir, d.www_dir, d.scripts_dir = root / "bin", root / "www", root / "scripts"
        d.config_dir, d.fw_tool = root / "config", root / "tools" / "harmony_firmware.py"
        d.icons_tar, d.version_file = root / "icons.tar.gz", root / "VERSION"
        d.run_ssh = hub.run_ssh
        saved = (subprocess.run, time.sleep, backup_hub.default_backup_dir)
        subprocess.run, time.sleep = hub.subprocess_run, (lambda s: None)
        backup_hub.default_backup_dir = lambda *a: pathlib.Path(tmp) / "backups"
        try:
            ok = d.deploy()
        finally:
            subprocess.run, time.sleep, backup_hub.default_backup_dir = saved
        assert ok, "the deploy failed"
    return hub.log


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--deploy", type=pathlib.Path, default=REPO / "build" / "deploy_hub.py")
    a = ap.parse_args()
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        result = {"fresh": transcript(a.deploy.resolve(), False), "again": transcript(a.deploy.resolve(), True)}
    json.dump(result, sys.stdout, indent=1)
    sys.stdout.write("\n")
