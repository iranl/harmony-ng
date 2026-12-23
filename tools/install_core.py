"""What the one-command installers share: tools/install_hub.py and tools/install_remote.py.

Their texts for the user (Text, with a message key a window translates them by), the plain-text and
--json output of docs/INSTALL_HUB_EVENTS.md (Ui), the redaction of secrets, and ToolSteps: the
steps run one after the other, each running an existing tool, whose questions become prompts and
which a stop lets end its step cleanly. Standard library only: the portable installer's Python has
no pip.
"""

from __future__ import annotations

import contextlib
import dataclasses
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
from collections.abc import Callable
from typing import IO, Any

import backup_skip
import progress
import ssh_hostkeys
import ssh_session
import uncut

REPLY_LIMIT = 2048   # bytes of one reply in a debug line
PARTIAL_WAIT = 0.2    # seconds before an unfinished line of a tool is shown (a question waits there)
STOP_WAIT = 60       # seconds a tool stopped in the middle of its step has for its own cleanup
WAIT_SLICE = 0.1     # seconds between two looks at a stopped tool
KILL_WAIT = 0.5      # seconds a tool killed at once (Windows) still gets, so that a part it started just before
                     # the stop, its line not read yet, is seen and not cut
WINDOWS = os.name == "nt"   # no SIGINT to send to a tool, and select() takes no pipes
SSH_CLIENT = ("ssh", "scp", "ssh-keygen")

# A tool's question as it waits on stdin: (the line, prompt id, kind, --yes answer, message key), see
# install_hub.QUESTIONS. These two are asked by the tools of both installers.
FIRMWARE_QUESTION = (r"Download and install latest official firmware \((?P<version>.*)\) first\? \(y/N\): $",
                     "firmware_update", "confirm", None, "prompt.firmware_update")
# any other yes/no question: no key, the window shows the tool's own words
TOOL_CONFIRM = (r"(?:\[[yY]/[nN]\]|\([yY]/[nN]\):) ?$", "tool_confirm", "confirm", None, None)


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


# the step's message while its tool runs a part a stop must not cut (tools/uncut.py), and after it when
# the step said nothing before
UNCUT_TEXT = text("stop.uncut", "Do not unplug: this part is never cut short, a stop waits for its end")
UNCUT_ENDED = text("stop.uncut_ended", "The part that is never cut short has ended")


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
        self.said: dict[str, Text] = {}   # the last message of each step, said again after an uncut part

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

    def step(self, sid: str, status: str, message: Text, percent: int | None = None, uncut: bool = False,
             counts: dict[str, int] | None = None, skippable: bool = False, speed: dict[str, Any] | None = None) -> None:
        """With progress only: uncut, the step's tool runs a part a stop must not cut, and skippable, a
        backup the user can skip, both until the step's next event; counts, done_bytes and total_bytes or
        elapsed_s and limit_s; speed, the USB link's (link_speed.parse)"""
        english = redact(str(message), self.secrets)
        if not uncut:
            self.said[sid] = message
        if self.json:
            moving = status == "progress"
            self.emit({"type": "step", "id": sid, "status": status, "message": english, **self.keyed(message),
                       **({"percent": percent} if percent is not None and moving else {}),
                       **(counts if counts and moving else {}),
                       **({"uncut": True} if uncut and moving else {}),
                       **({"skippable": True} if skippable and moving else {}),
                       **({"speed": speed} if speed and moving else {})})
        else:
            self.human(f"[{sid}] {status}: {english}")

    def log(self, level: str, message: str, source: str | None = None) -> None:
        """source: where a debug line comes from (tool, ssh, hub, remote, http, lan); none for the
        script's own lines"""
        message = redact(message, self.secrets)
        if self.json:
            self.emit({"type": "log", "level": level, **({"source": source} if source else {}), "message": message})
        elif level != "debug":
            self.human(f"[{level}] {message}")
        elif self.verbose:
            print(f"[debug:{source}] {message}", file=self.err, flush=True)

    def debug(self, source: str, message: str) -> None:
        self.log("debug", clip(message), source)

    def choice(self, value: str, label: Text) -> dict[str, Any]:
        """A choice of a prompt: its value, its English and the key and params a window translates it by"""
        return {"value": value, "label": redact(str(label), self.secrets), **self.keyed(label)}

    def finish(self, status: str, fields: dict[str, Any], error: dict[str, Any] | None,
               installed: Callable[[], str]) -> None:
        """The result: with --json one event of status, the fields that are not None and error
        (step, code, message and hint, Text or str); in plain text installed() when ok, else the error
        and its hint"""
        if self.json:
            if error:   # the English, then the fields a window translates the message and the hint by
                error = {**error, "message": str(error["message"]), "hint": str(error["hint"]),
                         **self.keyed(error["message"]), **self.keyed(error["hint"], "hint_")}
            fields = {**fields, "error": error}
            self.emit({"type": "result", "status": status, **{k: v for k, v in fields.items() if v is not None}})
        elif status == "ok":
            self.human(f"\n{installed()}")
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


def dated_backups(folder: pathlib.Path, prefix: str) -> set[str]:
    """The names of the dated backups <prefix>_<date>.tar in folder"""
    return {p.name for p in folder.glob(f"{prefix}_*.tar") if p.name != f"{prefix}_latest.tar"}


def earlier_backup(folder: pathlib.Path, patterns: tuple[str, ...]) -> pathlib.Path | None:
    """The newest backup in folder of the first of patterns that has one, or None"""
    for pattern in patterns:
        found = sorted(folder.glob(pattern), key=lambda p: p.stat().st_mtime, reverse=True)
        if found:
            return found[0]
    return None


def new_backup(folder: pathlib.Path, prefix: str, before: set[str]) -> pathlib.Path | None:
    """The newest <prefix>_<date>.tar not in before (the names at the start) that opens as a tar with
    entries, or None. Names, not times: a coarse or FAT clock dates a new file earlier."""
    found = sorted((folder / n for n in dated_backups(folder, prefix) - before),
                   key=lambda p: p.stat().st_mtime, reverse=True)
    for p in found:
        try:
            with tarfile.open(p, "r:") as tar:
                if tar.next() is not None:
                    return p
        except (OSError, tarfile.TarError):
            continue
    return None


class ToolSteps:
    """The steps of an installer, run in order (step_<id> for each of STEPS), and the tools they run.

    A subclass sets STEPS, QUESTIONS (the tools' questions it answers, see install_hub.QUESTIONS),
    REPLY_SOURCE (the source of the device's replies in the debug log), and gives ssh_command, the
    texts of a stop that ends a tool badly (timed_out, killed_half; killed for more than the default)
    and rerun_hint. run_tool and ssh are its ways out to tools and to the device (tests replace them).
    A part of a tool that a stop must not cut (tools/uncut.py: a kernel write) is never killed, and
    the step's event says so to the window."""

    STEPS: tuple[str, ...] = ()
    QUESTIONS: tuple[tuple[str, str, str, bool | None, str | None], ...] = ()
    REPLY_SOURCE = ""
    stop_wait: float = STOP_WAIT
    windows: bool = WINDOWS
    clock = staticmethod(time.monotonic)   # when a count was sent (tests give their own)

    def __init__(self, ui: Ui):
        self.ui = ui
        self.current = self.STEPS[0]
        self.tool_stop: Text | None = None   # how a tool stopped in the middle of its step ended, for the result
        self.tool_uncut = False   # the running tool is in a part a stop must not cut (track)
        self.session: ssh_session.Session | None = None   # ssh's one login while the target stays the same
        self.tool_skippable = False   # the running tool takes a backup the user can skip (track)
        self.counted: tuple[str, float] | None = None   # the step and the time of the last count sent

    def run(self) -> None:
        try:
            for sid in self.STEPS:
                self.current = sid
                getattr(self, f"step_{sid}")()
        finally:
            if self.session is not None:
                self.session.close()

    # ---- what a subclass gives ------------------------------------------------------------
    def ssh_command(self, command: str) -> list[str]:
        """The ssh command line that runs command as root on the device"""
        raise NotImplementedError

    def killed(self, script: pathlib.Path) -> Text:
        """How a tool that Windows killed at once (no SIGINT there) ended"""
        return text("stop.killed", "{tool} was killed in the middle of its step", tool=script.name)

    def timed_out(self, name: str) -> Text:
        """How a tool that did not end its step within stop_wait ended (killed)"""
        raise NotImplementedError

    def killed_half(self, name: str) -> Text:
        """How a tool killed by a second Ctrl+C ended"""
        raise NotImplementedError

    def rerun_hint(self) -> str | Text:
        raise NotImplementedError

    # ---- ways out -------------------------------------------------------------------------
    def run_tool(self, script: pathlib.Path, argv: list[str], env: dict[str, str] | None = None) -> tuple[int, str]:
        """Run a tool; its output is shown as it comes and returned. Its questions go to the terminal,
        or with --json become prompts (its stdin then carries only their answers). A stop (Ctrl+C, a
        cancelled question) lets the tool end its step cleanly first (stop_tool)."""
        self.ui.debug("tool", "$ " + " ".join([script.name, *argv]))
        full_env = {**os.environ, "PYTHONUNBUFFERED": "1", "PYTHONIOENCODING": "utf-8", **(env or {})}
        bridge = self.ui.json
        # --json: in a session of its own, so that a stop reaches the installer alone, which passes it on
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
                            self.track(ln)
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
            self.stop_tool(proc, script, chunks, interrupted=not bridge and isinstance(e, KeyboardInterrupt),
                           pending=pending)
            raise
        finally:
            rc = proc.wait()
            for f in (proc.stdout, proc.stdin):
                if f:
                    f.close()
            if self.tool_uncut:   # it ended inside such a part (an error, a kill): the window can stop again
                self.track(uncut.END.encode())
            if self.tool_skippable:
                self.track(backup_skip.SKIPPABLE_END.encode())
        if pending:
            self.show(pending[shown:])
            self.track(pending)
        return rc, b"".join(chunks).decode("utf-8", "replace")

    def track(self, line: bytes) -> None:
        """A whole line of the running tool: to the debug log, and where it marks the start or the end of
        a part a stop must not cut (tools/uncut.py), a step event that says so"""
        text_line = line.decode("utf-8", "replace").rstrip("\r")
        if (count := progress.parse(text_line)) is not None:   # an event, not a debug line
            self.count(*count)
            return
        self.ui.debug("tool", text_line)
        if text_line.startswith(uncut.START) and not self.tool_uncut:
            self.tool_uncut = True
            self.tool_progress()
        elif text_line == uncut.END and self.tool_uncut:
            self.tool_uncut = False
            self.tool_progress()
        elif text_line in (backup_skip.SKIPPABLE, backup_skip.SKIPPABLE_END) and self.current in self.ui.said:
            self.tool_skippable = text_line == backup_skip.SKIPPABLE
            self.tool_progress()

    def tool_progress(self, **fields: Any) -> None:
        """A progress event of the running tool's step, with its last message. Each one says again
        what the tool is in, uncut and skippable: without them the window takes them as ended"""
        self.ui.step(self.current, "progress",
                     UNCUT_TEXT if self.tool_uncut else self.ui.said.get(self.current, UNCUT_ENDED),
                     uncut=self.tool_uncut, skippable=self.tool_skippable, **fields)

    def count(self, unit: str, done: int, total: int | None) -> None:
        """A count of the running tool (tools/progress.py) as a progress event of its step, with the
        step's last message: at most one a second, and the end of a transfer always"""
        now = self.clock()
        if not self.tool_uncut and self.current not in self.ui.said:
            return
        total = total or None   # an empty transfer has no total to count against
        if unit == progress.BYTES:
            done = min(done, total) if total else done
            last = done == total
            counts = {"done_bytes": done, **({"total_bytes": total} if total else {})}
        else:
            last = False
            counts = {"elapsed_s": done, **({"limit_s": total} if total else {})}
        if not last and self.counted and self.counted[0] == self.current and now - self.counted[1] < progress.INTERVAL:
            return
        self.counted = (self.current, now)
        self.tool_progress(counts=counts, percent=done * 100 // total if unit == progress.BYTES and total else None)

    def show(self, data: bytes) -> None:
        """tool output, redacted, on stdout (stderr with --json)"""
        if not data:
            return
        sink = self.ui.err if self.ui.json else self.ui.out
        sink.write(redact(data.decode("utf-8", "replace"), self.ui.secrets))
        sink.flush()

    def stop_tool(self, proc: subprocess.Popen, script: pathlib.Path, chunks: list[bytes], interrupted: bool,
                  pending: bytes = b"") -> None:
        """Stop a tool in the middle of its step so that its own cleanup runs (a deploy starts the
        device's services again): its questions get no more answers, it gets one Ctrl+C (SIGINT) unless
        it had it already, and is killed only after stop_wait. A part of it that a stop must not cut
        (tools/uncut.py: it holds the SIGINT until that part ends) is never killed: the time limit
        starts again at its end. Windows has no SIGINT to send, and the tools read the end of their
        input as an answer, not a stop: there the tool is killed at once, or at the end of that part.
        pending: the start of its next line, read already."""
        name = script.name
        if proc.poll() is not None:
            return
        if not interrupted and not self.windows:
            proc.send_signal(signal.SIGINT)   # before the end of its input: a Ctrl+C right after an EOF can be lost
        if proc.stdin:
            with contextlib.suppress(OSError):
                proc.stdin.close()

        def drain(rest: bytes) -> None:   # its last output (the cleanup's) is shown and tracked; the pipe never fills
            try:
                while data := os.read(proc.stdout.fileno(), 4096):
                    chunks.append(data)
                    self.show(data)
                    *lines, rest = (rest + data).split(b"\n")
                    for ln in lines:
                        self.track(ln)
            except (OSError, ValueError):   # closed once the tool is gone
                pass

        reader = threading.Thread(target=drain, args=(pending,), daemon=True)
        reader.start()
        at_once = not interrupted and self.windows
        if not at_once:
            self.ui.human(f"Waiting for {name} to end its step (at most {self.stop_wait} s, longer while it "
                          "writes the system)...")
        try:
            if self.wait_tool(proc, KILL_WAIT if at_once else self.stop_wait):
                self.tool_stop = text("stop.ended", "{tool} was stopped in the middle of its step and ended it",
                                      tool=name)
            else:
                proc.kill()
                proc.wait()
                self.tool_stop = self.killed(script) if at_once else self.timed_out(name)
        except KeyboardInterrupt:   # a second Ctrl+C: no more waiting
            proc.kill()
            self.tool_stop = self.killed_half(name)
            raise
        finally:
            reader.join(5)

    def wait_tool(self, proc: subprocess.Popen, limit: float) -> bool:
        """Whether proc ended within limit seconds of the end of its last part a stop must not cut
        (tool_uncut); it is never given up on inside one. Counted in waits, not read from a clock."""
        waited = 0.0
        while True:
            try:
                proc.wait(WAIT_SLICE)
                return True
            except subprocess.TimeoutExpired:
                waited = 0.0 if self.tool_uncut else waited + WAIT_SLICE
                if waited >= limit and not self.tool_uncut:
                    return False

    def answer(self, line: str) -> str | None:
        """What to send to a tool whose last line is one of QUESTIONS (asked as a prompt), else None"""
        for pattern, pid, kind, when_yes, key in self.QUESTIONS:
            if m := re.search(pattern, line):
                value = self.ui.prompt(pid, kind, Text(key, line.strip(), m.groupdict()),
                                       default="Y/n" in line if kind == "confirm" else None, when_yes=when_yes)
                if kind == "secret":
                    self.ui.secrets.append(value)
                return ("y" if value else "n") if kind == "confirm" else value
        return None

    def ssh(self, command: str, timeout: int = 30) -> subprocess.CompletedProcess[str]:
        """command run as root on the device (ssh_command); the exit status and stderr are kept for the
        host key check. The commands share one login (tools/ssh_session.py, issue #805 section 8.6)."""
        cmd = self.ssh_command(command)
        self.ui.debug("ssh", f"$ {command}")
        if self.session is None or self.session.ssh_base != cmd[:-1]:   # a new address or key: a new login
            if self.session is not None:
                self.session.close()
            self.session = ssh_session.Session(cmd[:-1])
        try:
            res = self.session.run(command, timeout=timeout)
        except subprocess.TimeoutExpired:
            res = subprocess.CompletedProcess(cmd, 255, "", f"timed out after {timeout} s")
        self.ui.debug(self.REPLY_SOURCE, (res.stdout + res.stderr).strip() or f"(exit status {res.returncode})")
        return res


def stop_result(ui: Ui, steps: ToolSteps, e: BaseException) -> tuple[str, str, Text]:
    """(status, code, message) of a run that stopped on e; anything else than a stop is raised again"""
    if isinstance(e, StepFailed):
        ui.step(steps.current, "failed", e.message)
        return "failed", e.code, e.message
    stop = steps.tool_stop
    if isinstance(e, Cancelled):
        return "cancelled", "cancelled", (text("error.cancelled_stop", "Cancelled: {stop}.", stop=stop) if stop else
                                          text("error.cancelled", "Cancelled: nothing more was done."))
    if isinstance(e, KeyboardInterrupt):
        ui.step(steps.current, "failed", text("error.interrupted_step", "Interrupted"))
        return "cancelled", "interrupted", (text("error.interrupted_stop", "Interrupted. {stop}.", stop=stop) if stop
                                            else text("error.interrupted", "Interrupted."))
    if not isinstance(e, Exception):   # SystemExit and the like
        raise e
    traceback.print_exc(file=ui.err)   # a bug or an unforeseen error: the result is still the last line
    message = text("error.internal", "Unexpected error: {error}", error=e)
    ui.step(steps.current, "failed", message)
    return "failed", "internal_error", message


def setup_error(ui: Ui, script: str) -> dict[str, Any] | None:
    """The error that stops a run before its first step (no OpenSSH client, a known_hosts file the
    tools cannot use), or None. script: the installer, which a plain-text hint says to run again."""
    missing = [t for t in SSH_CLIENT if not shutil.which(t)]
    if missing:
        client = "Install the OpenSSH client (Windows: Settings > Optional features > OpenSSH Client), then "
        return {"step": "detect", "code": "no_ssh_client",
                "message": text("error.no_ssh_client", "OpenSSH client not found: {missing}.", missing=", ".join(missing)),
                "hint": ui.pick(client + f"run {script} again.",
                                text("hint.no_ssh_client", client + "run the install again."))}
    problem = ssh_hostkeys.known_hosts_problem()
    if problem:
        return {"step": "detect", "code": "known_hosts", "message": text("error.known_hosts", "{problem}", problem=problem),
                "hint": ui.pick("Fix the file's owner, or set HARMONY_KNOWN_HOSTS.",
                                text("hint.known_hosts", "Fix the owner of the file it names."))}
    return None


def json_stdout() -> IO[str]:
    """The events' own copy of stdout; stdout itself (fd 1, the tools and ssh included) goes to stderr"""
    out = os.fdopen(os.dup(1), "w", encoding="utf-8", buffering=1)
    os.dup2(2, 1)
    return out
