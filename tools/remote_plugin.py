#!/usr/bin/env python3
"""Remote plugins over USB, for developers (docs/REMOTE_PLUGINS.md "Developing over USB").

A screen remote on the Linux 6.18 system at 192.168.2.1 (USB Ethernet), as root over SSH:

    python tools/remote_plugin.py pack DIR [-o FILE]   a package from a folder (manifest.json first)
    python tools/remote_plugin.py install FILE|DIR     sends and installs it, without the Hub
    python tools/remote_plugin.py run ID               starts an app on the remote
    python tools/remote_plugin.py stop [ID]            stops the running app
    python tools/remote_plugin.py logs ID [-f]         the app's log (/tmp/rplugin-ID.log)
    python tools/remote_plugin.py remove ID            removes a theme or an app
    python tools/remote_plugin.py list                 the installed themes and apps
    python tools/remote_plugin.py put ID FILE          copies FILE into an installed app's data folder
                                                       (/data/plugin-data/ID): game data such as a
                                                       Doom IWAD, too large for a package

remote_ui takes these requests from trigger files in /tmp only when root made them, and
answers in /tmp/.rplugin/result. A package installed this way is not in the Hub's list, and an
app gets no gateway access until an admin accepts its permissions on the Hub.
"""

from __future__ import annotations

import argparse
import io
import json
import pathlib
import shlex
import subprocess
import sys
import tarfile
import time

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.append(str(SCRIPT_DIR))
import ssh_hostkeys  # noqa: E402

WORK_DIR = "/tmp/.rplugin"
RESULT = f"{WORK_DIR}/result"
MAX_BYTES = 4 * 1024 * 1024  # RF_PLUGIN_MAX_BYTES
DATA_RESERVE_KB = 4096  # what an install keeps free on /data (RPLUGIN_DATA_RESERVE)


def pack(folder: pathlib.Path) -> bytes:
    """A .tar.gz of folder: manifest.json first, plain files and folders only, no hidden names."""
    manifest = folder / "manifest.json"
    if not manifest.is_file():
        raise SystemExit(f"{manifest} missing")
    meta = json.loads(manifest.read_text())
    if meta.get("target") != "remote":
        raise SystemExit('manifest.json: "target" must be "remote"')
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz", format=tarfile.USTAR_FORMAT) as tar:
        def add(path: pathlib.Path) -> None:
            rel = path.relative_to(folder).as_posix()
            if any(part.startswith(".") for part in rel.split("/")):
                return
            if path.is_symlink():
                raise SystemExit(f"{rel}: links are not allowed in a package")
            info = tar.gettarinfo(str(path), arcname=rel)
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            if path.is_dir():
                info.mode = 0o755
                tar.addfile(info)
                for child in sorted(path.iterdir()):
                    add(child)
            elif path.is_file():
                info.mode = 0o755 if rel.startswith("bin/") else 0o644
                with path.open("rb") as f:
                    tar.addfile(info, f)
        add(manifest)
        for child in sorted(folder.iterdir()):
            if child.name != "manifest.json" and child.name not in ("src", "build", "tests") and \
                    not child.name.endswith((".tar.gz", ".tgz", ".sh")):
                add(child)
    data = buf.getvalue()
    if len(data) > MAX_BYTES:
        raise SystemExit(f"package is {len(data)} bytes, more than 4 MB")
    return data


class Remote:
    def __init__(self, ip: str, key: pathlib.Path | None) -> None:
        self.target = f"root@{ip}"
        self.opts = ["-o", "BatchMode=yes", *ssh_hostkeys.ssh_options(ip), "-o", "LogLevel=ERROR",
                     "-o", "ConnectTimeout=8", "-o", "ServerAliveInterval=5", "-o", "ServerAliveCountMax=3"]
        if key:
            self.opts += ["-i", str(key)]

    def run(self, cmd: str, data: bytes | None = None, check: bool = True, timeout: float = 120) -> str:
        res = subprocess.run(["ssh", *self.opts, self.target, cmd], input=data, capture_output=True, timeout=timeout)
        if check and res.returncode != 0:
            raise SystemExit(f"remote command failed: {res.stderr.decode(errors='replace').strip()}")
        return res.stdout.decode(errors="replace")

    def request(self, trigger: str, arg: str, timeout_s: float = 90) -> str:
        """Writes the trigger file (as root) and waits for remote_ui's answer."""
        self.run(f"mkdir -p {WORK_DIR} && chmod 700 {WORK_DIR} && rm -f {RESULT} && "
                 f"printf '%s\\n' {shlex.quote(arg)} > /tmp/.trigger_{trigger}.tmp && "
                 f"mv /tmp/.trigger_{trigger}.tmp /tmp/trigger_{trigger}")
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            out = self.run(f"cat {RESULT} 2>/dev/null", check=False).strip()
            if out:
                return out
            time.sleep(0.5)
        raise SystemExit("remote_ui did not answer (is it running, on the Linux 6.18 system, with plugins?)")


def data_file_name(path: pathlib.Path) -> str:
    """The name FILE gets in the app's folder: its own, of plain characters, not hidden."""
    name = path.name
    if not name or name.startswith(".") or len(name) > 64 or \
            not all(c.isascii() and (c.isalnum() or c in "._-") for c in name):
        raise SystemExit(f"{name}: a data file name is 1 to 64 of A-Z a-z 0-9 . _ -, not starting with a dot")
    return name


def put_command(app_id: str, name: str, size: int, data: str = "/data") -> str:
    """The remote shell command that takes the file on stdin into the app's data folder: only for
    an installed app, only with room for it beside what an install keeps free, written under a
    dot name and moved in whole (exit 3, 4 and 5 for these)."""
    d = f"{data}/plugin-data/{app_id}"
    need_kb = (size + 1023) // 1024 + DATA_RESERVE_KB
    return (f"[ -f {data}/plugins/{app_id}/manifest.json ] || {{ echo 'no app {app_id} installed' >&2; exit 3; }}; "
            f"free=$(df -k {data} | tail -1 | awk '{{print $4}}'); "
            f"[ \"$free\" -ge {need_kb} ] || {{ echo \"$free KB free on /data, {need_kb} KB needed\" >&2; exit 4; }}; "
            f"mkdir -p {d} && chmod 700 {d} && cat > {d}/.{name}.part && "
            f"[ $(wc -c < {d}/.{name}.part) -eq {size} ] && chmod 644 {d}/.{name}.part && "
            f"mv -f {d}/.{name}.part {d}/{name} && sync || {{ rm -f {d}/.{name}.part; exit 5; }}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ip", default="192.168.2.1", help="the remote's address (default 192.168.2.1, USB)")
    parser.add_argument("--key", type=pathlib.Path, help="SSH key")
    ssh_hostkeys.add_reset_option(parser, "the remote", "192.168.2.1")
    sub = parser.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("pack")
    p.add_argument("folder", type=pathlib.Path)
    p.add_argument("-o", "--out", type=pathlib.Path)
    p = sub.add_parser("install")
    p.add_argument("package", type=pathlib.Path)
    for name in ("run", "remove"):
        sub.add_parser(name).add_argument("id")
    sub.add_parser("stop").add_argument("id", nargs="?", default="")
    p = sub.add_parser("logs")
    p.add_argument("id")
    p.add_argument("-f", "--follow", action="store_true")
    sub.add_parser("list")
    p = sub.add_parser("put")
    p.add_argument("id")
    p.add_argument("file", type=pathlib.Path)
    args = parser.parse_args()

    if args.cmd == "pack":
        data = pack(args.folder)
        meta = json.loads((args.folder / "manifest.json").read_text())
        out = args.out or pathlib.Path(f"{meta.get('id', 'plugin')}-{meta.get('version', '0.0.0')}.tar.gz")
        out.write_bytes(data)
        print(f"{out} ({len(data)} bytes)")
        return 0

    for part in (getattr(args, "id", "") or "",):
        if part and not all(c.isalnum() and c.islower() or c.isdigit() or c == "-" for c in part):
            raise SystemExit("an id is 1 to 16 of a-z 0-9 -")
    ssh_hostkeys.require_known_hosts()
    if args.reset_host_key:
        ssh_hostkeys.reset_host(args.ip)
    remote = Remote(args.ip, args.key)

    if args.cmd == "install":
        data = pack(args.package) if args.package.is_dir() else args.package.read_bytes()
        if len(data) > MAX_BYTES:
            raise SystemExit("package larger than 4 MB")
        dest = f"{WORK_DIR}/usb.tar.gz"
        remote.run(f"mkdir -p {WORK_DIR} && chmod 700 {WORK_DIR} && cat > {dest}", data=data)
        answer = remote.request("plugin_install", dest)
    elif args.cmd == "run":
        answer = remote.request("plugin_run", args.id, 15)
    elif args.cmd == "stop":
        answer = remote.request("plugin_stop", args.id, 15)
    elif args.cmd == "remove":
        answer = remote.request("plugin_remove", args.id, 30)
    elif args.cmd == "put":
        name = data_file_name(args.file)
        data = args.file.read_bytes()
        remote.run(put_command(args.id, name, len(data)), data=data, timeout=600)
        print(f"{name} ({len(data)} bytes) -> /data/plugin-data/{args.id}/")
        return 0
    elif args.cmd == "logs":
        log = f"/tmp/rplugin-{args.id}.log"
        if args.follow:
            return subprocess.call(["ssh", *remote.opts, remote.target, f"tail -f {log}"])
        print(remote.run(f"cat {log} 2>/dev/null", check=False), end="")
        return 0
    else:  # list
        out = remote.run("for d in /data/themes/*/manifest.json /data/plugins/*/manifest.json; do "
                         "[ -f \"$d\" ] && echo \"$d\" && cat \"$d\" && echo; done", check=False)
        for block in out.split("/data/")[1:]:
            path, _, body = block.partition("\n")
            try:
                meta = json.loads(body)
            except ValueError:
                continue
            print(f"{meta.get('type', '?'):6} {meta.get('id', '?'):17} {meta.get('version', '?'):9} {meta.get('name', '')}")
        return 0
    print(answer)
    return 0 if answer == "ok" else 1


if __name__ == "__main__":
    sys.exit(main())
