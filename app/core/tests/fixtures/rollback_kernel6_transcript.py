#!/usr/bin/env python3
"""Records what tools/rollback_kernel6.py sends to a Hub on the 6.18 system, for the Rust port
(app/core/src/hub/rollback.rs) to send the same, command for command.

    python app/core/tests/fixtures/rollback_kernel6_transcript.py [--tools DIR] > app/core/tests/fixtures/rollback_kernel6_transcript.json

--tools: the folder with rollback_kernel6.py and install_kernel6.py (default: tools/ of this
checkout). The fake Hub answers as the one in rollback.rs's tests does (same rules, same
scripts): run it again, and commit the JSON, whenever tools/rollback_kernel6.py changes what it
sends. Each entry is what goes over SSH: ["run", command] or ["send", command, bytes] (input on
stdin); ["sleep", seconds] is a wait of the tool. A reachability check is ["run", "true"].

Two runs: "backup" (data.bin and cache.bin in the backup: writing, written, the restart, the stock
kernel) and "factory_fresh" (no data.bin/cache.bin, --factory-fresh: an empty answer, a poll that
times out, the Hub away twice, then the stock kernel).
"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import io
import json
import pathlib
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parents[4]

STOCK_PART = 0x500000
# the backup, the same in the Rust test (rollback.rs, tests::backup)
KERNEL = b"\x27\x05\x19\x56" + bytes(1996)
KERNEL2 = b"kernel2" * 100
ROOT = b"hsqs" + bytes(3000)
DATA = b"\xd0" * STOCK_PART
CACHE = b"\xca" * STOCK_PART
MFG = b"mfg" * 100
HUB_UTIL = b"\x7fELF\x01\x02\x01" + bytes(11) + b"\x00\x08" + bytes(44)

PID = "1234"
BOOT = "6f1c2b9e-0d4a-4c1e-9b7a-3e5f2d8c1a40"
LAUNCH = (f"pid={PID}\nboot={BOOT}\n"
          "restore: kernels 2700, root 3004, data + cache 10485760 bytes: valid\n"
          "restore: writing the kernels\n")
DRY_RUN = "restore: kernels 2700, root 3004, data + cache 10485760 bytes: valid\n"


def poll(state: str, rel: str, wrote: int, last: str, err: str = "") -> str:
    return f"state={state}\nrel={rel}\nwrote={wrote}\nlast={last}\nerr={err}\n"


ON_618 = "6.18.65-harmony"
STOCK = "state=gone\nrel=2.6.31\nnolog=1\n"
# what the Hub answers to each reachability check + poll, in order: ("answer", output), ("down",)
# (the check fails) or ("timeout",) (the poll does not answer)
SCRIPTS = {
    "backup": [
        ("answer", poll("run", ON_618, 1, "restore: writing the kernels")),
        ("answer", poll("run", ON_618, 3, "restore: writing data + cache (the longest part)")),
        ("answer", poll("run", ON_618, 3, "restore: written, restarting")),
        ("down",),
        ("answer", STOCK),
    ],
    "factory_fresh": [
        ("answer", poll("run", ON_618, 2, "restore: writing root")),
        ("answer", ""),
        ("timeout",),
        ("answer", poll("gone", ON_618, 3, "restore: written, restarting")),
        ("down",),
        ("down",),
        ("answer", STOCK),
    ],
}


def run_tool(tools: pathlib.Path, name: str) -> list[list]:
    sys.path.insert(0, str(tools))
    import install_kernel6 as k  # noqa: E402
    import rollback_kernel6 as rb  # noqa: E402

    log: list[list] = []
    clock = [0.0]
    script = list(SCRIPTS[name])

    class FakeHub(k.Hub):
        def __init__(self, host: str):
            super().__init__(host, None)
            self.sent: dict[str, bytes] = {}

        def run(self, remote: str, check: bool = True, timeout: int = 600) -> str:
            log.append(["run", remote])
            if remote == "uname -r":
                return ON_618 + "\n"
            if remote.startswith("md5sum '"):
                path = remote[len("md5sum '"):remote.index("'", len("md5sum '"))]
                return f"{hashlib.md5(self.sent[path]).hexdigest()}  {path}\n" if path in self.sent else ""
            if remote.startswith("chmod 755 /tmp/rb/hub_util && /tmp/rb/hub_util restore --dry-run"):
                return DRY_RUN
            if remote.startswith("touch /tmp/harmony_stop;"):
                return LAUNCH
            if remote.startswith("if "):
                step = script.pop(0)
                if step[0] == "timeout":
                    raise subprocess.TimeoutExpired(remote, timeout)
                return step[1]
            return ""

        def reachable(self) -> bool:
            log.append(["run", "true"])
            if script and script[0][0] == "down":
                script.pop(0)
                return False
            return True

        def push(self, local, remote: str) -> None:
            data = local if isinstance(local, bytes) else local.read_bytes()
            log.append(["send", f"cat > '{remote}'", len(data)])
            self.sent[remote] = data
            if self.run(f"md5sum '{remote}'").split()[0] != hashlib.md5(data).hexdigest():
                raise SystemExit(f"Error: {remote} does not match")

    def sleep(secs: float) -> None:
        log.append(["sleep", secs])
        clock[0] += secs

    rb.Hub = lambda host, key: FakeHub(host)
    rb.find_key = lambda key: None
    rb.wait_restore.__defaults__ = (sleep, lambda: clock[0])

    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        bk = tmp / "backups" / "10.0.0.9-20261211-090000"
        bk.mkdir(parents=True)
        files = {"kernel.bin": KERNEL, "kernel2.bin": KERNEL2, "root.bin": ROOT, "mfg.bin": MFG}
        if name == "backup":
            files.update({"data.bin": DATA, "cache.bin": CACHE})
        for f, data in files.items():
            (bk / f).write_bytes(data)
        hub_util = tmp / "hub_util"
        hub_util.write_bytes(HUB_UTIL)
        sys.argv = ["rollback_kernel6.py", "10.0.0.9", str(bk), "--hub-util", str(hub_util), "--yes"]
        if name == "factory_fresh":
            sys.argv.append("--factory-fresh")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rb.main()
    assert not script, f"{name}: {script} left"
    assert out.getvalue().splitlines()[-1].startswith("Done: the Hub runs the stock kernel 2.6.31"), out.getvalue()
    return log


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--tools", type=pathlib.Path, default=REPO / "tools")
    a = ap.parse_args()
    result = {name: run_tool(a.tools.resolve(), name) for name in SCRIPTS}
    json.dump(result, sys.stdout, indent=1)
    sys.stdout.write("\n")


if __name__ == "__main__":
    main()
