#!/usr/bin/env python3
"""Install Harmony-NG on a Harmony Hub with one command.

Runs the existing tools one after the other, each as it runs on its own:
  detect   USB (standard Hub) or LAN (Pro 2400, or a Hub USB does not see); without an address the
           Hubs on the network are offered first (hub_discovery: a Harmony-NG Hub is updated over
           the network, a stock one installed at its address); a Hub whose address is known and
           that already answers over SSH is inspected, and the root is skipped. A Hub on USB that
           runs Harmony-NG goes the same way at the address of its USB network (192.168.7.1), else
           at the Wi-Fi address it reports over USB
  wifi     the Wi-Fi settings the USB root tool sends (asked here, never on the command line)
  root     tools/root_hub_usb.py, or tools/root_hub_lan.py <ip> --no-shell; for a Harmony-NG Hub on
           USB whose root does not log in yet, tools/set_wifi_usb.py --ssh-key <pubkey>
  backup   the stock backup of /cache and /data, checked (the root tools take it; --backup-only
           when it is missing). Nothing more is written to the Hub before this step is done.
  kernel6  tools/install_kernel6.py <ip> --no-deploy --yes (required on the stock kernel)
  deploy   deploy_hub.py <ip> --skip-kernel-check (the kernel6 step compared the system already)
  verify   hub_daemon runs and the web UI answers

With --json, stdout carries the events of docs/INSTALL_HUB_EVENTS.md (one JSON object per line),
prompts are answered on stdin, and everything else goes to stderr. The tools' own questions become
prompts too (QUESTIONS). Every text for the user stays English and carries a message key and its
params (Text), by which the window shows it in its own language.

Usage:
    python tools/install_hub.py
    python tools/install_hub.py --discover                # list the Hubs on the network, change nothing
    python tools/install_hub.py --hub-ip 192.168.1.50
    python tools/install_hub.py --wifi-ssid "MyNetwork"   # asks for the Wi-Fi password
"""

from __future__ import annotations

import argparse
import contextlib
import dataclasses
import importlib.util
import getpass
import json
import os
import pathlib
import re
import select
import shutil
import signal
import subprocess
import sys
import tarfile
import threading
import time
import traceback
import urllib.error
import urllib.request
from collections.abc import Sequence
from typing import IO, Any

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))
import hub_discovery  # noqa: E402
import install_kernel6  # noqa: E402
import root_hub_usb  # noqa: E402
import set_wifi_usb  # noqa: E402
import ssh_hostkeys  # noqa: E402

STEPS = ("detect", "wifi", "root", "backup", "kernel6", "deploy", "verify")
REPLY_LIMIT = 2048   # bytes of one reply in a debug line
WEB_UI_PORT = 8089
PARTIAL_WAIT = 0.2    # seconds before an unfinished line of a tool is shown (a question waits there)
STOP_WAIT = 60       # seconds a tool stopped in the middle of its step has for its own cleanup
USB_NETWORK_WAIT = 20   # seconds this computer has to set up the Hub's USB network (the Hub's DHCP answer)
WINDOWS = os.name == "nt"   # no SIGINT to send to a tool, and select() takes no pipes
SSH_CLIENT = ("ssh", "scp", "ssh-keygen")
# the kernel, Harmony-NG on the stock kernel (root_hub_usb's check) and the partitions, in one call
PROBE = root_hub_usb.HUB_STOCK_CHECK + "; cat /proc/mtd"

# The tools' questions, as they wait for an answer on stdin: (the line, prompt id, kind, --yes answer;
# None: asked all the same, message key; its named groups are the key's parameters). With --json each
# becomes a prompt and its answer goes to the tool. A key here is never one of a text() call: the
# tool's English is its own. A new tool question: add its pattern and key here (and to the window's
# texts); test_each_tool_question_gets_its_prompt_id fails until it is listed.
QUESTIONS = (
    (r"Download and install latest official firmware \((?P<version>.*)\) first\? \(y/N\): $", "firmware_update",
     "confirm", None, "prompt.firmware_update"),
    (r"Build (?P<file>\S*icons\S*) now .*\? \[Y/n\] $", "icons", "confirm", True, "prompt.icons"),
    (r"SSID cannot be empty\. Enter Wi-Fi SSID: $", "wifi_ssid", "text", None, "prompt.wifi_ssid_empty"),
    (r"Enter Wi-Fi SSID(?: \(2\.4 GHz\))?: $", "wifi_ssid", "text", None, "prompt.root_wifi_ssid"),
    (r"Enter Wi-Fi password for '(?P<ssid>.*)': $", "wifi_password", "secret", None,
     "prompt.root_wifi_password"),
    (r"Enter fallback Wi-Fi SSID .*: $", "fallback_wifi_ssid", "text", None, "prompt.fallback_wifi_ssid"),
    (r"Enter fallback Wi-Fi password .*: $", "fallback_wifi_password", "secret", None, "prompt.fallback_wifi_password"),
    # any other yes/no question: no key, the window shows the tool's own words
    (r"(?:\[[yY]/[nN]\]|\([yY]/[nN]\):) ?$", "tool_confirm", "confirm", None, None),
)


@dataclasses.dataclass(frozen=True)
class Text:
    """A text for the user: its English, and the message key and parameters a window translates it by
    (key None: the window shows the English, as for a tool's own question). A parameter can be a Text."""
    key: str | None
    english: str
    params: dict[str, Any] = dataclasses.field(default_factory=dict)

    def __str__(self) -> str:
        return self.english


def text(key: str, template: str, **params: Text | int | object) -> Text:
    """The Text of key, its English the template with its {name} fields filled. A parameter stays a
    Text or a number; anything else (a path, an error) becomes its text."""
    params = {k: v if isinstance(v, (Text, int)) else str(v) for k, v in params.items()}
    return Text(key, template.format(**{k: str(v) for k, v in params.items()}), params)


class Cancelled(Exception):
    """A prompt was cancelled, or the input ended"""


class StepFailed(Exception):
    def __init__(self, code: str, message: Text, hint: Text | str | None = None):   # None: run again
        super().__init__(str(message))
        self.code, self.message, self.hint = code, message, hint


# key = value, key: value and "key": "value" of a secret or an identifier: the value goes
_SECRET_FIELD = re.compile(
    r"""(?ix)(["']?\b(?:pass(?:word|wd|phrase)?|psk|wifi[_-]?pass|token|secret|api[_-]?key|
        unit[_ -]?id|serial(?:[_ -]?(?:number|no))?|hub[_-]?id|account[_-]?id)\b["']?\s*[:=]\s*)
        ("[^"]*"|'[^']*'|[^\s,;}&]+)""")
_KEY_BLOCK = re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----.*?(-----END [A-Z ]*PRIVATE KEY-----|\Z)", re.S)
_PUBKEY = re.compile(r"\b(ssh-(?:ed25519|rsa|dss)|ecdsa-sha2-nistp\d+) [A-Za-z0-9+/=]{16,}")
# a line of base64 alone: the body of a key whose BEGIN line came in an earlier line or chunk
_KEY_LINE = re.compile(r"(?m)^[A-Za-z0-9+/=]{20,}\r?$")


def redact(text: str, secrets: list[str]) -> str:
    """text without the given secrets, private keys, key material, passwords, tokens, unit ids
    and serials"""
    for s in sorted((s for s in secrets if s), key=len, reverse=True):
        text = text.replace(s, "***")
    text = _KEY_LINE.sub("***", _KEY_BLOCK.sub("[private key]", text))
    text = _PUBKEY.sub(lambda m: f"{m[1]} ***", text)
    return _SECRET_FIELD.sub(lambda m: m[1] + "***", text)


def clip(text: str, limit: int = REPLY_LIMIT) -> str:
    raw = text.encode("utf-8")
    if len(raw) <= limit:
        return text
    return raw[:limit].decode("utf-8", "ignore") + f" … (+{len(raw) - limit} bytes)"


class Ui:
    """Plain text (stdout, prompts on the terminal) or the JSON events of --json"""

    def __init__(self, json_mode: bool, verbose: bool = False, out: IO[str] | None = None,
                 err: IO[str] | None = None, inp: IO[str] | None = None, assume_yes: bool = False):
        self.json = json_mode
        self.verbose = verbose
        self.out = out or sys.stdout
        self.err = err or sys.stderr
        self.inp = inp or sys.stdin
        self.assume_yes = assume_yes
        self.secrets: list[str] = []

    def emit(self, obj: dict[str, Any]) -> None:
        self.out.write(json.dumps({"v": 1, **obj}, ensure_ascii=False) + "\n")
        self.out.flush()

    def pick(self, plain: str, window: Text) -> str | Text:
        """plain in plain-text mode; with --json the window's wording, which names no option (the
        window cannot take one)"""
        return window if self.json else plain

    def human(self, message: str) -> None:
        print(message, file=self.err if self.json else self.out, flush=True)

    def keyed(self, message: Text | str, prefix: str = "") -> dict[str, Any]:
        """The fields a window translates message by, redacted: key and params (named prefix + key and
        prefix + params); none for a text without a key"""
        if not isinstance(message, Text) or message.key is None:
            return {}
        params = {name: self.keyed(v) if isinstance(v, Text) else redact(v, self.secrets) if isinstance(v, str) else v
                  for name, v in message.params.items()}
        return {f"{prefix}key": message.key, **({f"{prefix}params": params} if params else {})}

    def step(self, sid: str, status: str, message: Text, percent: int | None = None) -> None:
        english = redact(str(message), self.secrets)
        if self.json:
            self.emit({"type": "step", "id": sid, "status": status, "message": english, **self.keyed(message),
                       **({"percent": percent} if percent is not None and status == "progress" else {})})
        else:
            self.human(f"[{sid}] {status}: {english}")

    def log(self, level: str, message: str, source: str | None = None) -> None:
        """source: where a debug line comes from (tool, ssh, hub, http, lan); none for the script's own lines"""
        message = redact(message, self.secrets)
        if self.json:
            self.emit({"type": "log", "level": level, **({"source": source} if source else {}), "message": message})
        elif level != "debug":
            self.human(f"[{level}] {message}")
        elif self.verbose:
            print(f"[debug:{source}] {message}", file=self.err, flush=True)

    def debug(self, source: str, message: str) -> None:
        self.log("debug", clip(message), source)

    def found(self, hubs: list[hub_discovery.FoundHub]) -> None:
        """The Hubs on the network, as --discover lists them: a hub event each with --json"""
        if not self.json:
            self.human("\n".join(map(hub_discovery.describe, hubs)) or "No Hub answered on the network.")
            return
        for hub in hubs:
            self.emit({"type": "hub", "kind": hub.kind, "address": hub.address, "name": hub.name,
                       **({"version": hub.version} if hub.version else {})})

    def choice(self, value: str, label: Text) -> dict[str, Any]:
        """A choice of a prompt: its value, its English and the key and params a window translates it by"""
        return {"value": value, "label": redact(str(label), self.secrets), **self.keyed(label)}

    def result(self, status: str, hub: dict[str, str] | None = None, backup: str | None = None,
               error: dict[str, Any] | None = None) -> None:
        """error: step, code, message and hint (Text or str)"""
        if self.json:
            if error:   # the English, then the fields a window translates the message and the hint by
                error = {**error, "message": str(error["message"]), "hint": str(error["hint"]),
                         **self.keyed(error["message"]), **self.keyed(error["hint"], "hint_")}
            fields = {"hub": hub, "backup": backup, "error": error}
            self.emit({"type": "result", "status": status, **{k: v for k, v in fields.items() if v is not None}})
        elif status == "ok":
            self.human(f"\nHarmony-NG is installed. Web UI: {hub['web_ui']}")
        else:
            self.human(f"\nInstall {status} at step {error['step']}: {redact(str(error['message']), self.secrets)}")
            self.human(f"Hint: {error['hint']}")

    def prompt(self, pid: str, kind: str, label: Text, choices: list[dict[str, str]] | None = None,
               default: Any = None, when_yes: Any = True) -> Any:
        """The answer; Cancelled when the user cancels or the input ends. With --yes a confirm is
        not asked: its answer is when_yes (None: asked all the same). A choice can carry a key."""
        if kind == "confirm" and self.assume_yes and when_yes is not None:
            return when_yes
        if kind == "secret":
            default = None   # never a default for a secret
        english = redact(str(label), self.secrets)
        if self.json:
            return self._json_prompt(pid, kind, english, self.keyed(label), choices, default)
        return self._text_prompt(kind, english, choices, default)

    def _json_prompt(self, pid, kind, label, keys, choices, default) -> Any:
        obj: dict[str, Any] = {"type": "prompt", "id": pid, "kind": kind, "label": label, **keys}
        if choices:
            obj["choices"] = choices
        if default is not None:
            obj["default"] = default
        self.emit(obj)
        while True:
            line = self.inp.readline()
            if not line:
                raise Cancelled("the input ended")
            try:
                ans = json.loads(line)
            except ValueError:
                self.log("warn", "Prompt answer is not JSON: ignored")
                continue
            if not isinstance(ans, dict) or ans.get("id") != pid:
                self.log("warn", f"Answer for another prompt than {pid}: ignored")
                continue
            if ans.get("cancel") is True:
                raise Cancelled(pid)
            value = ans.get("value")
            if kind == "confirm" and not isinstance(value, bool):
                self.log("warn", f"{pid}: the answer must be true or false")
                continue
            if kind == "choice" and value not in {c["value"] for c in choices}:
                self.log("warn", f"{pid}: not one of the choices")
                continue
            if kind in ("text", "secret") and not isinstance(value, str):
                self.log("warn", f"{pid}: the answer must be text")
                continue
            return value

    def _text_prompt(self, kind, label, choices, default) -> Any:
        try:
            if kind == "secret":
                return getpass.getpass(f"{label}: ")
            if kind == "confirm":
                ans = input(f"{label} [{'Y/n' if default else 'y/N'}] ").strip().lower()
                return bool(default) if not ans else ans in ("y", "yes")
            if kind == "choice":
                for i, c in enumerate(choices, 1):
                    self.human(f"  {i}. {c['label']}")
                while True:
                    ans = input(f"{label} [{default}] ").strip() or default
                    by_number = {str(i): c["value"] for i, c in enumerate(choices, 1)}
                    if ans in by_number.values() or ans in by_number:
                        return by_number.get(ans, ans)
            ans = input(f"{label}{f' [{default}]' if default else ''}: ").strip()
            return ans or default or ""
        except EOFError:
            raise Cancelled("the input ended") from None


@contextlib.contextmanager
def signal_wakeup():
    """A pipe that the C signal handler writes to (signal.set_wakeup_fd), for select(); None on
    Windows (select takes no pipes there) and outside the main thread"""
    if WINDOWS or threading.current_thread() is not threading.main_thread():
        yield None
        return
    r, w = os.pipe()
    for fd in (r, w):
        os.set_blocking(fd, False)
    old = signal.set_wakeup_fd(w, warn_on_full_buffer=False)
    try:
        yield r
    finally:
        signal.set_wakeup_fd(old)
        os.close(r)
        os.close(w)


def next_output(fd: int, wake: int | None, timeout: float | None = None) -> bytes | None:
    """The next piece of a tool's output (b"" at its end; None: none within timeout).

    Python runs a signal handler only between bytecodes: a SIGINT that lands just before a blocking
    read, or reaches another thread, would wait for the tool's next line, so a silent tool would not
    be stopped. The wake pipe ends the wait."""
    if wake is not None:
        while fd not in (ready := select.select([fd, wake], [], [], timeout)[0]):
            if not ready:
                return None
            with contextlib.suppress(BlockingIOError):
                os.read(wake, 512)   # woken by a signal: its handler (Ctrl+C: KeyboardInterrupt) runs here
    return os.read(fd, 4096)


def stock_backups(folder: pathlib.Path) -> set[str]:
    """The names of the dated stock backups in folder"""
    return {p.name for p in folder.glob("stock_hub_backup_*.tar") if p.name != "stock_hub_backup_latest.tar"}


def earlier_backup(folder: pathlib.Path) -> pathlib.Path | None:
    """A stock backup taken before (the one restore_stock.py takes first), or None"""
    for pattern in ("stock_hub_backup_latest.tar", "stock_hub_backup_*.tar", "golden_hub_backup*.tar"):
        found = sorted(folder.glob(pattern), key=lambda p: p.stat().st_mtime, reverse=True)
        if found:
            return found[0]
    return None


def new_stock_backup(folder: pathlib.Path, before: set[str]) -> pathlib.Path | None:
    """The newest stock_hub_backup_<date>.tar not in before (the names at the start) that opens as
    a tar with entries, or None. Names, not times: a coarse or FAT clock dates a new file earlier."""
    found = sorted((folder / n for n in stock_backups(folder) - before),
                   key=lambda p: p.stat().st_mtime, reverse=True)
    for p in found:
        try:
            with tarfile.open(p, "r:") as tar:
                if tar.next() is not None:
                    return p
        except (OSError, tarfile.TarError):
            continue
    return None


class Installer:
    """The steps, in order. run_tool, ssh, web_ui_answers, find_hubs, ng_hub, usb_status and
    ssh_port_answers are the only ways out (tests replace them)."""

    def __init__(self, ui: Ui, args: argparse.Namespace):
        self.ui = ui
        self.args = args
        self.ip: str | None = args.hub_ip
        self.own_key = args.key or os.environ.get("SSH_KEY")   # the root tools authorize its .pub
        self.key = install_kernel6.find_key(args.key)
        self.method = ""                 # usb, lan, ssh (the Hub already answers over SSH), or usb_ng (a
        #                                  Harmony-NG Hub on USB whose root does not log in yet)
        self.mode = ""                   # install_kernel6's STOCK, OLD_LAYOUT or CURRENT once SSH answers
        self.not_stock = None            # why a stock-kernel Hub is no longer stock (Harmony-NG 3.x)
        self.wifi_ssid = args.wifi_ssid
        self.wifi_pass: str | None = None
        self.folder = root_hub_usb.backup_folder()
        self.backups_before = stock_backups(self.folder)
        self.backup: pathlib.Path | None = None
        self.current = STEPS[0]
        self.kernel_write = False        # install_kernel6.py has started: a stop there must not restart
        self.tool_stop: Text | None = None   # how a tool stopped in the middle of its step ended, for the result

    # ---- ways out -------------------------------------------------------------------------
    def run_tool(self, script: pathlib.Path, argv: list[str], env: dict[str, str] | None = None) -> tuple[int, str]:
        """Run a tool; its output is shown as it comes and returned. Its questions go to the terminal,
        or with --json become prompts (its stdin then carries only their answers). A stop (Ctrl+C, a
        cancelled question) lets the tool end its step cleanly first (stop_tool)."""
        self.ui.debug("tool", "$ " + " ".join([script.name, *argv]))
        full_env = {**os.environ, "PYTHONUNBUFFERED": "1", "PYTHONIOENCODING": "utf-8", **(env or {})}
        bridge = self.ui.json
        # --json: in a session of its own, so that a stop reaches install_hub.py alone, which passes it on
        proc = subprocess.Popen([sys.executable, str(script), *argv], env=full_env,
                                stdin=subprocess.PIPE if bridge else None, start_new_session=bridge,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        chunks: list[bytes] = []
        pending = b""
        try:
            with signal_wakeup() as wake:
                shown = 0   # bytes of the unfinished last line shown already (up to its last \r, or all
                #             of it once the tool waits)
                while (data := next_output(proc.stdout.fileno(), wake,
                                           PARTIAL_WAIT if len(pending) > shown else None)) != b"":
                    if data is not None:
                        chunks.append(data)
                        *lines, rest = (pending + data).split(b"\n")
                        if lines:   # redacted line by line: a secret split over two reads is still found
                            self.show(b"".join(ln + b"\n" for ln in lines)[shown:])
                            pending, shown = rest, 0
                        else:
                            pending = rest
                        cr = pending.rfind(b"\r") + 1   # a progress line ends at \r: shown as it moves
                        if cr > shown:
                            self.show(pending[shown:cr])
                            shown = cr
                        for ln in lines:
                            self.ui.debug("tool", ln.decode("utf-8", "replace").rstrip("\r"))
                    if data is None or wake is None:   # the tool waits (Windows: no wait to tell)
                        self.show(pending[shown:])
                        shown = len(pending)
                    answer = self.answer(pending.decode("utf-8", "replace")) if bridge and pending else None
                    if answer is not None:
                        self.ui.debug("tool", pending.decode("utf-8", "replace"))
                        self.show(pending[shown:])
                        pending, shown = b"", 0
                        try:
                            proc.stdin.write(answer.encode("utf-8") + b"\n")
                            proc.stdin.flush()
                        except OSError:   # the tool ended meanwhile
                            pass
        except BaseException as e:
            # without --json the terminal's Ctrl+C reached the tool too: it is not sent a second one
            self.show(pending[shown:])
            self.stop_tool(proc, script, chunks, interrupted=not bridge and isinstance(e, KeyboardInterrupt))
            raise
        finally:
            rc = proc.wait()
            for f in (proc.stdout, proc.stdin):
                if f:
                    f.close()
        if pending:
            self.show(pending[shown:])
            self.ui.debug("tool", pending.decode("utf-8", "replace"))
        return rc, b"".join(chunks).decode("utf-8", "replace")

    def show(self, data: bytes) -> None:
        """tool output, redacted, on stdout (stderr with --json)"""
        if not data:
            return
        sink = self.ui.err if self.ui.json else self.ui.out
        sink.write(redact(data.decode("utf-8", "replace"), self.ui.secrets))
        sink.flush()

    def stop_tool(self, proc: subprocess.Popen, script: pathlib.Path, chunks: list[bytes], interrupted: bool) -> None:
        """Stop a tool in the middle of its step so that its own cleanup runs (deploy_hub.py starts the
        Hub's services again): its questions get no more answers, it gets one Ctrl+C (SIGINT) unless it
        had it already, and is killed only after STOP_WAIT. install_kernel6.py is left to end its step: a
        stop while it writes the kernel is the worst moment. Windows has no SIGINT to send, and the tools
        read the end of their input as an answer, not a stop: there the tool is killed at once."""
        name = script.name
        if proc.poll() is not None:
            return
        kernel = name == "install_kernel6.py"
        stop = not interrupted and not kernel
        if stop and WINDOWS:
            proc.kill()
        elif stop:
            proc.send_signal(signal.SIGINT)   # before the end of its input: a Ctrl+C right after an EOF can be lost
        if proc.stdin:
            with contextlib.suppress(OSError):
                proc.stdin.close()
        if stop and WINDOWS:
            proc.wait()
            if name != "deploy_hub.py":
                self.tool_stop = text("stop.killed", "{tool} was killed in the middle of its step", tool=name)
            elif self.restart_services(script):
                self.tool_stop = text("stop.killed_restarted", "{tool} was killed in the middle of its step; the "
                                      "Hub's services were started again", tool=name)
            else:
                self.tool_stop = text("stop.killed_not_restarted", "{tool} was killed in the middle of its step; the "
                                      "Hub's services could not be started again: run /data/harmony/init.sh start "
                                      "on {ip}", tool=name, ip=self.ip)
            return
        def drain() -> None:   # its last output (the cleanup's) is still shown, and the pipe never fills
            try:
                while data := os.read(proc.stdout.fileno(), 4096):
                    chunks.append(data)
                    self.show(data)
            except (OSError, ValueError):   # closed once the tool is gone
                pass

        reader = threading.Thread(target=drain, daemon=True)
        reader.start()
        self.ui.human(f"Waiting for {name} to end its step" + ("" if kernel else f" (at most {STOP_WAIT} s)") + "...")
        try:
            proc.wait(None if kernel else STOP_WAIT)
            self.tool_stop = text("stop.ended", "{tool} was stopped in the middle of its step and ended it", tool=name)
        except subprocess.TimeoutExpired:
            proc.kill()
            self.tool_stop = text("stop.timeout", "{tool} did not end its step within {seconds} s and was killed: "
                                  "the Hub may be half done", tool=name, seconds=STOP_WAIT)
        except KeyboardInterrupt:   # a second Ctrl+C: no more waiting
            proc.kill()
            self.tool_stop = text("stop.killed_half", "{tool} was killed in the middle of its step: the Hub may be "
                                  "half done", tool=name)
            raise
        finally:
            reader.join(5)

    def restart_services(self, deploy: pathlib.Path) -> bool:
        """Whether the Hub's services started again with the deploy's own command (the deploy was killed
        before its cleanup could do it)"""
        spec = importlib.util.spec_from_file_location("deploy_hub", deploy)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return self.ssh(module.HubDeployer.RESTART_CMD).returncode == 0

    def answer(self, line: str) -> str | None:
        """What to send to a tool whose last line is one of QUESTIONS (asked as a prompt), else None"""
        for pattern, pid, kind, when_yes, key in QUESTIONS:
            if m := re.search(pattern, line):
                value = self.ui.prompt(pid, kind, Text(key, line.strip(), m.groupdict()),
                                       default="Y/n" in line if kind == "confirm" else None, when_yes=when_yes)
                if kind == "secret":
                    self.ui.secrets.append(value)
                return ("y" if value else "n") if kind == "confirm" else value
        return None

    def ssh(self, command: str) -> subprocess.CompletedProcess[str]:
        """command run as root on the Hub, with install_kernel6's ssh options (the shared host key
        policy included); the exit status and stderr are kept for the host key check"""
        cmd = install_kernel6.Hub(self.ip, self.key)._cmd(command)
        self.ui.debug("ssh", f"$ {command}")
        try:
            res = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=30)
        except subprocess.TimeoutExpired:
            res = subprocess.CompletedProcess(cmd, 255, "", "timed out after 30 s")
        self.ui.debug("hub", (res.stdout + res.stderr).strip() or f"(exit status {res.returncode})")
        return res

    def web_ui_answers(self) -> bool:
        url = f"http://{self.ip}:{WEB_UI_PORT}/app/"
        self.ui.debug("http", f"GET {url}")
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        try:
            with opener.open(url, timeout=10) as resp:   # an error status raises HTTPError
                self.ui.debug("hub", f"HTTP {resp.status}")
                return True
        except urllib.error.HTTPError as e:
            with e:
                self.ui.debug("hub", f"HTTP {e.code}")
            return False
        except (urllib.error.URLError, OSError) as e:
            self.ui.debug("hub", str(e))
            return False

    def find_hubs(self) -> list[hub_discovery.FoundHub]:
        self.ui.debug("lan", f"mDNS {hub_discovery.SERVICE}, SSDP {hub_discovery.SSDP_URN}")
        hubs = hub_discovery.discover()
        self.ui.debug("hub", "\n".join(map(hub_discovery.describe, hubs)) or "(no answer)")
        return hubs

    def ng_hub(self) -> hub_discovery.FoundHub | None:
        """The Harmony-NG Hub at self.ip (asked over mDNS), or None"""
        self.ui.debug("lan", f"mDNS {hub_discovery.SERVICE} at {self.ip}")
        hub = hub_discovery.ng_hub_at(self.ip)
        self.ui.debug("hub", hub_discovery.describe(hub) if hub else "(no answer)")
        return hub

    def usb_status(self) -> dict[str, str]:
        """The Wi-Fi status of the Hub on USB, read over USB HID as set_wifi_usb.py reads it; {} when no
        Hub answers there"""
        self.ui.debug("usb", "read /sys/wifi/connect")
        try:
            hid = set_wifi_usb.connect()
        except set_wifi_usb.UsbAccessError as e:
            self.ui.debug("usb", str(e))
            return {}
        if hid is None:
            self.ui.debug("usb", "no Hub on USB")
            return {}
        current: set_wifi_usb.HarmonyHid | None = hid
        try:
            current, status = set_wifi_usb.read_status(hid)
        finally:
            if current is not None:
                current.close()
        self.ui.debug("hub", ", ".join(f"{k}={v}" for k, v in status.items() if k != "password") or "(no answer)")
        return status

    def ssh_port_answers(self, ip: str, wait: float) -> bool:
        """Whether the SSH port of ip answers within wait seconds"""
        self.ui.debug("ssh", f"connect {ip}:22")
        deadline = time.monotonic() + wait
        while not root_hub_usb.check_tcp_port(ip, 22):
            if time.monotonic() >= deadline:
                self.ui.debug("hub", f"{ip}:22 does not answer")
                return False
            time.sleep(1)
        return True

    # ---- Hub state ------------------------------------------------------------------------
    def probe(self) -> bool:
        """Whether root logs in over SSH; sets self.mode and self.not_stock. A changed host key stops
        until the user decides."""
        while True:
            res = self.ssh(PROBE)
            if res.returncode == 0:
                break
            if not ssh_hostkeys.is_host_key_failure(res.stderr):
                return False
            if not self.ui.prompt("host_key", "confirm",
                                  text("prompt.host_key", "The SSH host key of {ip} changed (Hub rooted again, reset "
                                       "or replaced?). Forget the old key and trust the new one?", ip=self.ip),
                                  default=False, when_yes=None):
                raise StepFailed("host_key_changed", text("error.host_key_changed", "The SSH host key of {ip} changed.",
                                                          ip=self.ip),
                                 self.ui.pick(f"Check that {self.ip} is your Hub, then {self.run_again()} and accept "
                                              "the new key (or forget it with tools/backup_hub.py --reset-host-key).",
                                              text("hint.host_key_changed", "Check that {ip} is your Hub, then run "
                                                   "the install again and accept the new key.", ip=self.ip)))
            ssh_hostkeys.reset_host(self.ip)
        rel = (res.stdout.split() or ["(none)"])[0]
        try:
            self.mode = install_kernel6.detect_mode(rel, res.stdout)
        except SystemExit:
            raise StepFailed("unknown_kernel", text("error.unknown_kernel", "{ip} runs kernel {release}: not a "
                                                    "Harmony Hub.", ip=self.ip, release=rel),
                             self.ui.pick("Check the address (--hub-ip).",
                                          text("hint.check_address", "Check the Hub's address."))) from None
        self.not_stock = root_hub_usb.hub_not_stock_reason(res.stdout) if self.stock else None
        return True

    @property
    def stock(self) -> bool:
        return self.mode == install_kernel6.STOCK

    @property
    def rooted_earlier(self) -> bool:
        """Whether root SSH was set up before this run (on stock, by an earlier root)"""
        return self.method in ("ssh", "usb_ng")

    def usb_ng_address(self) -> str | None:
        """Where SSH reaches the Hub on USB when it runs Harmony-NG: its USB network (Linux 6.18), else
        the Wi-Fi address it reports over USB (Harmony-NG 3.x has no USB network). None when the Hub on
        USB is not Harmony-NG or does not answer: the root tool takes it, as for a stock Hub."""
        status = self.usb_status()
        if not root_hub_usb.runs_harmony_ng(status):
            return None
        usb = root_hub_usb.USB_NETWORK_HUB
        if self.ssh_port_answers(usb, USB_NETWORK_WAIT):
            return usb
        wifi = root_hub_usb.usb_wifi_address(status)
        if wifi and self.ssh_port_answers(wifi, 0):
            return wifi
        replug = ("Unplug the USB cable, plug it in again and wait a minute: this computer must set up a network "
                  "adapter for the Hub (address 192.168.7.2). Then ")
        raise StepFailed("usb_network", text("error.usb_network", "The Hub on USB runs Harmony-NG, but SSH answers "
                                             "neither on its USB network ({ip}) nor over Wi-Fi.", ip=usb),
                         self.ui.pick(replug + f"{self.run_again()}, or give its Wi-Fi address with --hub-ip.",
                                      text("hint.usb_network", replug + "run the install again.")))

    def command(self) -> str:
        """install_hub.py with the address once it is known: a new run cannot inspect a Hub on USB
        without it (with --json the window adds it itself, from result.hub)"""
        return f"install_hub.py{f' --hub-ip {self.ip}' if self.ip else ''}"

    def run_again(self) -> str:
        """How a plain-text hint says to run again (with --json the hints say "run the install again")"""
        return f"run {self.command()} again"

    def rerun_hint(self) -> str | Text:
        if self.kernel_write and self.current == "kernel6":
            return self.ui.pick(f"Read the last lines of install_kernel6.py: when it says the kernel write failed, do "
                                f"not restart the Hub and {self.run_again()} at once.",
                                text("hint.kernel_write", "Read the last lines of the log: when it says the kernel "
                                     "write failed, do not restart the Hub and run the install again at once."))
        if self.ip:
            return self.ui.pick(f"{self.run_again().capitalize()}: it checks the Hub and skips the steps already done.",
                                text("hint.resume", "Run the install again: it checks the Hub and skips the steps "
                                     "already done."))
        return self.ui.pick(f"{self.run_again().capitalize()}.", text("hint.run_again", "Run the install again."))

    def password_stdin(self) -> list[str]:
        """--json has no console: a tool asks its passwords on stdin, where the answers go"""
        return ["--password-stdin"] if self.ui.json else []

    def pubkey(self) -> list[str]:
        """--pubkey for the root tools when a key was chosen (--key, SSH_KEY): they authorize it"""
        return ["--pubkey", f"{self.own_key}.pub"] if self.own_key else []

    # ---- steps ----------------------------------------------------------------------------
    def run(self) -> None:
        for sid in STEPS:
            self.current = sid
            getattr(self, f"step_{sid}")()

    def need_ip(self) -> str:
        if not self.ip:
            self.ip = self.ui.prompt("hub_ip", "text",
                                     text("prompt.hub_ip", "The Hub's IP address on your network")).strip()
            if not self.ip:
                raise StepFailed("no_address", text("error.no_address", "No Hub address was given."),
                                 self.ui.pick("Give it with --hub-ip.",
                                              text("hint.enter_address", "Enter the Hub's address.")))
        return self.ip

    def choose_method(self, found: Sequence[hub_discovery.FoundHub] = ()) -> str:
        """usb or lan, or "" with self.ip set when the user picks one of the Hubs found. A Harmony-NG
        Hub is the answer offered only when it is the one Hub that answered: with another Hub there
        (a stock one to root over USB, say), Enter keeps meaning USB."""
        hubs = {f"hub:{hub.address}": hub for hub in found}
        only = next(iter(hubs), None) if len(hubs) == 1 else None
        choices = [self.ui.choice(value, text("prompt.method_update", "Update {name} at {address} over the network "
                                              "(Harmony-NG)", name=hub.name, address=hub.address)
                                  if hub.kind == hub_discovery.NG else
                                  text("prompt.method_install", "Install on {name} at {address} (stock firmware)",
                                       name=hub.name, address=hub.address)) for value, hub in hubs.items()]
        self.method = self.args.method or self.ui.prompt(
            "method", "choice", text("prompt.method", "How is the Hub connected?"),
            default=only if only and hubs[only].kind == hub_discovery.NG else "usb",
            choices=[*choices, self.ui.choice("usb", text("prompt.method_usb", "USB cable (Harmony Hub)")),
                     self.ui.choice("lan", text("prompt.method_lan", "Network only (Harmony Pro 2400, or a Hub "
                                                "USB does not see)"))])
        if self.method in hubs:
            self.ip, self.method = hubs[self.method].address, ""
        return self.method

    def step_detect(self) -> None:
        self.ui.step("detect", "start", text("detect.looking", "Looking for the Hub"))
        found: list[hub_discovery.FoundHub] = []
        if not self.ip and not self.args.method:
            self.ui.step("detect", "progress", text("detect.searching", "Looking for Hubs on the network"))
            found = self.find_hubs()
        if not self.ip and self.choose_method(found) == "lan":
            self.need_ip()
        if self.ip and self.probe():
            self.detected_ssh()
            return
        if self.ip and (hub := self.ng_hub()):   # the root tools refuse a Harmony-NG Hub: no other way in
            raise StepFailed("ng_no_ssh", text("error.ng_no_ssh", "{name} at {ip} runs Harmony-NG, but root does not "
                                               "log in over SSH from this computer.", name=hub.name, ip=self.ip),
                             self.ui.pick(f"Run {self.command()} on the computer that installed Harmony-NG on this "
                                          "Hub, or give its SSH key with --key. If the Hub has just restarted, wait a "
                                          "minute and try again.",
                                          text("hint.ng_no_ssh", "Run the install on the computer that installed "
                                               "Harmony-NG on this Hub: it has the Hub's SSH key. If the Hub has just "
                                               "restarted, wait a minute and try again.")))
        if not self.method:
            self.choose_method()
        if self.method == "lan":
            self.ui.step("detect", "done", text("detect.lan", "Hub on the network at {ip} (not rooted yet)", ip=self.ip))
        elif usb_ip := self.usb_ng_address():
            self.ip = usb_ip
            if self.probe():
                self.detected_ssh()
                return
            self.method = "usb_ng"
            self.ui.step("detect", "done", text("detect.usb_ng", "Hub on USB runs Harmony-NG; root does not log in "
                                                "over SSH at {ip} yet", ip=self.ip))
        else:
            self.ui.step("detect", "done", text("detect.usb", "Hub on USB (the root tool finds it)"))

    def detected_ssh(self) -> None:
        self.method = "ssh"
        self.ui.step("detect", "done",
                     text("detect.ssh_system", "Hub at {ip} answers over SSH (Linux 6.18 system)", ip=self.ip)
                     if not self.stock else
                     text("detect.ssh_ng3", "Hub at {ip} answers over SSH (stock kernel, Harmony-NG 3.x)",
                          ip=self.ip) if self.not_stock else
                     text("detect.ssh_rooted", "Hub at {ip} answers over SSH (stock system, rooted)", ip=self.ip))

    def step_wifi(self) -> None:
        if self.method != "usb":
            self.ui.step("wifi", "skipped", text("wifi.rooted", "Already rooted") if self.method == "ssh" else
                         text("wifi.harmony_ng", "Harmony-NG already runs on the Hub") if self.method == "usb_ng" else
                         text("wifi.on_network", "The Hub is already on the network"))
            return
        self.ui.step("wifi", "start", text("wifi.settings", "Wi-Fi settings"))
        if not self.wifi_ssid and self.ui.prompt(
                "wifi_setup", "confirm", text("prompt.wifi_setup", "Set the Hub's Wi-Fi now? (No: it is already on "
                                              "your 2.4 GHz network)"),
                default=False, when_yes=False):
            self.wifi_ssid = self.ui.prompt("wifi_ssid", "text",
                                            text("prompt.wifi_ssid", "Wi-Fi network name (2.4 GHz)")).strip()
        if not self.wifi_ssid:
            self.ui.step("wifi", "skipped", text("wifi.kept", "The Hub keeps its Wi-Fi (the root tool checks that it "
                                                 "is connected)"))
            return
        self.wifi_pass = self.ui.prompt("wifi_password", "secret",
                                        text("prompt.wifi_password", "Wi-Fi password for '{ssid}'", ssid=self.wifi_ssid))
        self.ui.secrets.append(self.wifi_pass)
        self.ui.step("wifi", "done", text("wifi.set", "The root step sends the settings for '{ssid}' over USB",
                                          ssid=self.wifi_ssid))

    def step_root(self) -> None:
        if self.method == "ssh":
            self.ui.step("root", "skipped", text("root.ssh_works", "Root SSH already works"))
            return
        if self.method == "usb_ng":
            self.ui.step("root", "start", text("root.usb_key", "Installing your SSH key over USB"))
            self.install_usb_key()
            if not self.probe():
                raise StepFailed("no_ssh", text("error.no_ssh_usb_key", "The SSH key was installed over USB, but root "
                                                "does not log in over SSH at {ip}.", ip=self.ip))
        else:
            self.root()
        self.ui.step("root", "done", text("root.done", "Root SSH works at {ip}", ip=self.ip))

    def root(self) -> None:
        """Root a stock Hub with the root tool of its method; root logs in over SSH afterwards"""
        self.ui.step("root", "start", text("root.rooting", "Rooting the Hub (SSH access, stock backup)"))
        if self.method == "usb":
            argv = [*(["--hub-ip", self.ip] if self.ip else []), *(["--wifi-ssid", self.wifi_ssid] if self.wifi_ssid else []),
                    *self.pubkey(), *(["--skip-fw-check"] if self.args.skip_fw_check else []), *self.password_stdin()]
            env = {root_hub_usb.WIFI_PASS_ENV: self.wifi_pass} if self.wifi_pass is not None else None
            rc, out = self.run_tool(HERE / "root_hub_usb.py", argv, env)
        else:
            rc, out = self.run_tool(HERE / "root_hub_lan.py", [self.ip, "--no-shell", *self.pubkey()])
        if rc != 0:
            raise StepFailed("root_failed", text("error.root_failed", "The root tool stopped (exit status {status}); "
                                                 "see its output.", status=rc),
                             self.ui.pick(f"Fix the cause it names, then {self.run_again()}.",
                                          text("hint.root_failed", "Fix the cause it names, then run the install "
                                               "again.")))
        found = re.findall(r"root@(\d{1,3}(?:\.\d{1,3}){3})", out)
        self.ip = found[-1] if found else self.ip
        self.need_ip()
        self.key = self.key or install_kernel6.find_key(None)   # the key the root tool just made
        if not self.probe():
            raise StepFailed("no_ssh", text("error.no_ssh", "The Hub was rooted, but root does not log in over SSH at "
                                            "{ip}.", ip=self.ip),
                             self.ui.pick(f"Check that {self.ip} is the Hub's address, then {self.run_again()}.",
                                          text("hint.no_ssh", "Check that {ip} is the Hub's address, then run the "
                                               "install again.", ip=self.ip)))

    def install_usb_key(self) -> None:
        """Install the chosen key (--key, SSH_KEY, else the newest owner key, made when there is none) over
        USB with set_wifi_usb.py, which the Hub takes when it has no key yet; ssh then logs in with it"""
        try:
            pub, _ = root_hub_usb.resolve_ssh_key(f"{self.own_key}.pub" if self.own_key else None)
        except (OSError, ValueError, subprocess.CalledProcessError) as e:
            raise StepFailed("ssh_key", text("error.ssh_key", "No SSH key to install over USB: {error}", error=e),
                             self.ui.pick(f"Give an Ed25519 key with --key, then {self.run_again()}.",
                                          text("hint.ssh_key", "Fix the key it names, then run the install "
                                               "again."))) from None
        rc, _ = self.run_tool(HERE / "set_wifi_usb.py", ["--ssh-key", str(pub)])
        if rc != 0:
            raise StepFailed("usb_key_failed", text("error.usb_key_failed", "The Hub took no SSH key over USB (exit "
                                                    "status {status}); see its output.", status=rc),
                             self.ui.pick(f"When it says the Hub has a key already, or the Hub runs Harmony-NG 3.x "
                                          f"(which takes no key over USB), {self.run_again()} with the key the Hub was "
                                          "rooted with (--key <private key>).",
                                          text("hint.usb_key_failed", "When the log says the Hub has a key already, "
                                               "or the Hub runs Harmony-NG 3.x (which takes no key over USB), copy "
                                               "the key the Hub was rooted with (the harmony_owner_ files in the .ssh "
                                               "folder of the computer that rooted it) to this computer's .ssh "
                                               "folder, then run the install again.")))
        self.key = str(root_hub_usb.private_key_path(pub))

    def step_backup(self) -> None:
        earlier = earlier_backup(self.folder)
        if not self.stock or self.not_stock:
            if not earlier:
                self.ui.log("warn", f"No stock backup in {self.folder}: a return to stock needs the one taken at "
                                    "the first install.")
            # a stock kernel that is not stock any more has Harmony-NG 3.x in /data (detect_mode: 2.6.31 only)
            self.ui.step("backup", "skipped",
                         text("backup.ng3", "The Hub is no longer stock: {reason}", reason=self.not_stock)
                         if self.not_stock else
                         text("backup.system", "The Hub is no longer stock: it runs the Linux 6.18 system"))
            return
        if self.rooted_earlier and earlier:   # a backup now may not be stock any more
            self.backup = earlier
            self.ui.log("warn", f"Rooted earlier: no new stock backup; the one kept is {earlier}")
            self.ui.step("backup", "skipped", text("backup.earlier", "Taken before: {path}", path=earlier))
            return
        self.ui.step("backup", "start", text("backup.saving", "Stock backup of /cache and /data"))
        self.backup = new_stock_backup(self.folder, self.backups_before)
        if not self.backup:
            tool = ("root_hub_lan.py", [self.ip, "--backup-only"]) if self.method == "lan" else \
                   ("root_hub_usb.py", ["--backup-only", "--hub-ip", self.ip])
            self.run_tool(HERE / tool[0], [*tool[1], *self.pubkey()])
            self.backup = new_stock_backup(self.folder, self.backups_before)
        if not self.backup:
            raise StepFailed("backup_failed", text("error.backup_failed", "No verified stock backup: nothing more is "
                                                   "written to the Hub."),
                             self.ui.pick(f"Fix the cause the backup names, then {self.run_again()}.",
                                          text("hint.backup_failed", "Fix the cause the backup names, then run the "
                                               "install again.")))
        self.ui.step("backup", "done", text("backup.saved", "Saved and checked: {path}", path=self.backup))

    def step_kernel6(self) -> None:
        if self.args.no_kernel6:
            if self.stock:
                raise StepFailed("kernel6_required", text("error.kernel6_required", "This Harmony-NG needs the Linux "
                                                          "6.18 system; the Hub runs the stock kernel."),
                                 self.ui.pick(f"Run {self.command()} again without --no-kernel6.",
                                              text("hint.kernel6_required", "Run the install again with the Linux "
                                                   "6.18 system.")))
            self.ui.step("kernel6", "skipped", text("kernel6.kept", "--no-kernel6: the Hub keeps its 6.18 system"))
            return
        battery = ("Is the Hub powered from a battery-backed source (power bank, laptop)? A power cut while the "
                   "kernel is written can brick it.")
        note = install_kernel6.cache_note(self.mode)   # what goes from /cache, by what the Hub runs
        label = (text("prompt.battery_stock", battery + " {note}", note=note) if self.mode == install_kernel6.STOCK
                 else text("prompt.battery_old_layout", battery + " {note}", note=note)
                 if self.mode == install_kernel6.OLD_LAYOUT else text("prompt.battery", battery))
        if not self.ui.prompt("battery", "confirm", label, default=False):
            raise Cancelled("battery")
        self.ui.step("kernel6", "start", text("kernel6.switching", "Switching to the Linux 6.18 system") if self.stock
                     else text("kernel6.updating", "Updating the Linux 6.18 system"))
        self.kernel_write = True
        rc, out = self.run_tool(HERE / "install_kernel6.py",
                                [self.ip, "--no-deploy", "--yes", *(["--key", self.key] if self.key else [])])
        if rc != 0:
            raise StepFailed("kernel6_failed", text("error.kernel6_failed", "install_kernel6.py stopped (exit status "
                                                    "{status}); see its output.", status=rc))
        self.mode = install_kernel6.CURRENT
        if "nothing to write" in out:
            self.ui.step("kernel6", "skipped", text("kernel6.unchanged", "The Hub already holds this kernel and root "
                                                    "file system"))
        else:
            self.ui.step("kernel6", "done", text("kernel6.done", "The Hub runs the Linux 6.18 system"))

    def step_deploy(self) -> None:
        self.ui.step("deploy", "start", text("deploy.deploying", "Deploying Harmony-NG"))
        tool = install_kernel6.find_deploy_tool()
        if not tool:
            raise StepFailed("deploy_missing", text("error.deploy_missing", "deploy_hub.py was not found next to the "
                                                    "tools."),
                             self.ui.pick(f"Run {self.command()} from the release bundle or the repository.",
                                          text("hint.deploy_missing", "Use the installer of a complete release "
                                               "bundle.")))
        rc, _ = self.run_tool(tool, [self.ip, "--skip-kernel-check", *(["--key", self.key] if self.key else []),
                                     *(["--start-fresh"] if self.args.start_fresh else []), *self.password_stdin()])
        if rc != 0:
            raise StepFailed("deploy_failed", text("error.deploy_failed", "deploy_hub.py stopped (exit status "
                                                   "{status}); see its output.", status=rc))
        self.ui.step("deploy", "done", text("deploy.done", "Harmony-NG deployed"))

    def step_verify(self) -> None:
        self.ui.step("verify", "start", text("verify.checking", "Checking the services and the web UI"))
        res = self.ssh("pidof hub_daemon")
        if res.returncode == 255:
            raise StepFailed("verify_failed", text("error.verify_ssh", "SSH to {ip} failed: the services could not be "
                                                   "checked.", ip=self.ip),
                             text("hint.verify_ssh", "Wait for the Hub to come back, then open the web UI in a "
                                  "browser."))
        if not res.stdout.strip():
            raise StepFailed("verify_failed", text("error.verify_daemon", "hub_daemon is not running."),
                             text("hint.verify_daemon", "Check /tmp/harmony-init.log on the Hub."))
        if not self.web_ui_answers():
            raise StepFailed("verify_failed", text("error.verify_web", "The web UI does not answer on {ip}:{port}.",
                                                   ip=self.ip, port=WEB_UI_PORT),
                             text("hint.verify_web", "Wait a minute and open it in a browser; check "
                                  "/tmp/harmony-init.log on the Hub."))
        self.ui.step("verify", "done", text("verify.done", "Services run and the web UI answers"))


def install(ui: Ui, installer: Installer) -> int:
    """Run every step and end with one result; the exit code (0 only when installed)"""
    try:
        installer.run()
    except BaseException as e:
        status, code, message = stop_result(ui, installer, e)
        # the address once known: the window retries with --hub-ip, which a USB-rooted Hub needs
        ui.result(status, hub={"address": installer.ip} if installer.ip else None,
                  error={"step": installer.current, "code": code, "message": message,
                         "hint": getattr(e, "hint", None) or installer.rerun_hint()})
        return 1 if status == "failed" else 2
    ip = installer.ip
    ui.result("ok", hub={"address": ip, "web_ui": f"http://{ip}:{WEB_UI_PORT}/app/"},
              backup=str(installer.backup) if installer.backup else None)
    return 0


def stop_result(ui: Ui, installer: Installer, e: BaseException) -> tuple[str, str, Text]:
    """(status, code, message) of a run that stopped on e; anything else than a stop is raised again"""
    if isinstance(e, StepFailed):
        ui.step(installer.current, "failed", e.message)
        return "failed", e.code, e.message
    stop = installer.tool_stop
    if isinstance(e, Cancelled):
        return "cancelled", "cancelled", (text("error.cancelled_stop", "Cancelled: {stop}.", stop=stop) if stop else
                                          text("error.cancelled", "Cancelled: nothing more was done."))
    if isinstance(e, KeyboardInterrupt):
        ui.step(installer.current, "failed", text("error.interrupted_step", "Interrupted"))
        return "cancelled", "interrupted", (text("error.interrupted_stop", "Interrupted. {stop}.", stop=stop) if stop
                                            else text("error.interrupted", "Interrupted."))
    if not isinstance(e, Exception):   # SystemExit and the like
        raise e
    traceback.print_exc(file=ui.err)   # a bug or an unforeseen error: the result is still the last line
    message = text("error.internal", "Unexpected error: {error}", error=e)
    ui.step(installer.current, "failed", message)
    return "failed", "internal_error", message


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Install Harmony-NG on a Harmony Hub (root, backup, 6.18 system, deploy)")
    p.add_argument("--hub-ip", help="the Hub's LAN address (needed for a Hub on the network only)")
    p.add_argument("--method", choices=("usb", "lan"), help="how the Hub is connected (asked when not given)")
    p.add_argument("--wifi-ssid", help="Wi-Fi network to set over USB (the password is asked, never taken here)")
    p.add_argument("--key", "-k", help="SSH private key (default: SSH_KEY, else the newest ~/.ssh/harmony_owner_*)")
    p.add_argument("--no-kernel6", action="store_true", help="do not update the 6.18 system of a Hub that runs it")
    p.add_argument("--start-fresh", action="store_true",
                   help="passed to deploy_hub.py: leave out the Logitech setup already on the Hub (a second-hand "
                        "Hub's devices and activities)")
    p.add_argument("--skip-fw-check", action="store_true", help="no Logitech firmware check in the USB root step")
    p.add_argument("--yes", "-y", action="store_true",
                   help="answer the confirmations (battery power yes, Wi-Fi kept, icons built); the host key and "
                        "firmware questions are still asked")
    p.add_argument("--discover", action="store_true",
                   help="list the Hubs on the network (Harmony-NG over mDNS, stock over SSDP) and change nothing")
    p.add_argument("--json", action="store_true", help="JSON events on stdout (docs/INSTALL_HUB_EVENTS.md)")
    p.add_argument("--verbose", "-v", action="store_true", help="print the commands and the Hub's answers to stderr")
    return p.parse_args(argv)


def json_stdout() -> IO[str]:
    """The events' own copy of stdout; stdout itself (fd 1, the tools and ssh included) goes to stderr"""
    out = os.fdopen(os.dup(1), "w", encoding="utf-8", buffering=1)
    os.dup2(2, 1)
    return out


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.json:   # the window's answers are UTF-8 whatever the locale (a Windows code page would garble an SSID)
        sys.stdin.reconfigure(encoding="utf-8")
    ui = Ui(args.json, args.verbose, out=json_stdout() if args.json else None, assume_yes=args.yes)
    if args.discover:   # read-only, no SSH: nothing else to check
        ui.found(hub_discovery.discover())
        return 0
    hub = {"address": args.hub_ip} if args.hub_ip else None   # as in every result: the address given
    missing = [t for t in SSH_CLIENT if not shutil.which(t)]
    if missing:
        client = "Install the OpenSSH client (Windows: Settings > Optional features > OpenSSH Client), then "
        ui.result("failed", hub=hub, error={
            "step": "detect", "code": "no_ssh_client",
            "message": text("error.no_ssh_client", "OpenSSH client not found: {missing}.", missing=", ".join(missing)),
            "hint": ui.pick(client + "run install_hub.py again.",
                            text("hint.no_ssh_client", client + "run the install again."))})
        return 1
    problem = ssh_hostkeys.known_hosts_problem()
    if problem:
        ui.result("failed", hub=hub, error={
            "step": "detect", "code": "known_hosts", "message": text("error.known_hosts", "{problem}", problem=problem),
            "hint": ui.pick("Fix the file's owner, or set HARMONY_KNOWN_HOSTS.",
                            text("hint.known_hosts", "Fix the owner of the file it names."))})
        return 1
    return install(ui, Installer(ui, args))


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    sys.exit(main())
