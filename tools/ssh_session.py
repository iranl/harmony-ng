"""One SSH login for the many short commands of a tool run (issue #805 section 8.6).

A login to a busy remote can take most of a minute, and the tools send dozens of small commands
(free space, a checksum, a rename). Windows' OpenSSH has no ControlMaster, so the session is kept
here: one `ssh <target> exec sh` whose stdin takes the commands one at a time and whose stdout
gives back each command's output, exit status and stderr between markers with a random token.

    with Session(["ssh", "-o", "BatchMode=yes", "root@192.168.2.1"]) as s:
        r = s.run("df -k /data")      # a subprocess.CompletedProcess[str], as ssh <target> <cmd> gives

Each command runs in its own `sh` (as `ssh <target> <cmd>` runs it), with stdin from /dev/null:
transfers that need stdin keep their own ssh. A session that drops (a restart, a cut cable) gives
exit status 255 like ssh, and the next command logs in again (a session that ended between two
commands is logged in again for the next one: nothing was sent to it). A target whose shell gives no session
back (it ends without the greeting, and not as a failed login) gets one ssh per command, as before;
HNG_SSH_SESSION=0 does the same. Standard library only: every bundle has this file next to the tools.
"""

from __future__ import annotations

import os
import secrets
import subprocess
import threading
import time

# What the session runs on the target: never a pattern the tests' fake ssh scripts take for a
# command they answer (they exit 0 on it, and the tool then gets one ssh per command)
SHELL = "exec sh"
# Bytes of the ssh client's own stderr kept for the error message
STDERR_KEEP = 8192


class Login:
    """An ssh process (the session's, or tools/link_speed.py's) and what it printed so far"""

    def __init__(self, cmd: list[str]):
        self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.out = bytearray()
        self.err = bytearray()
        self.ended = False
        self.cond = threading.Condition()
        self.readers = [threading.Thread(target=self._read, args=(stream, buf), daemon=True)
                        for stream, buf in ((self.proc.stdout, self.out), (self.proc.stderr, self.err))]
        for reader in self.readers:
            reader.start()

    def _read(self, stream, target: bytearray) -> None:
        try:
            while chunk := stream.read1(65536):
                with self.cond:
                    target.extend(chunk)
                    if target is self.err and len(target) > STDERR_KEEP:
                        del target[:-STDERR_KEEP]
                    self.cond.notify_all()
        except (OSError, ValueError):
            pass
        finally:
            stream.close()
            if target is self.out:
                with self.cond:
                    self.ended = True
                    self.cond.notify_all()

    def send(self, text: str) -> bool:
        try:
            self.proc.stdin.write(text.encode())
            self.proc.stdin.flush()
            return True
        except (OSError, ValueError):
            return False

    def find(self, marker: bytes, deadline: float | None) -> int | None:
        """Where marker starts in the output; -1 when the session ended first, None at the deadline"""
        with self.cond:
            while (at := self.out.find(marker)) < 0 and not self.ended:
                left = None if deadline is None else deadline - time.monotonic()
                if left is not None and left <= 0:
                    return None
                self.cond.wait(left)
            return at

    def wait_size(self, size: int, deadline: float) -> bool:
        """Whether the output reaches size bytes by the deadline"""
        with self.cond:
            while len(self.out) < size and not self.ended:
                left = deadline - time.monotonic()
                if left <= 0:
                    break
                self.cond.wait(left)
            return len(self.out) >= size

    def stderr(self) -> str:
        with self.cond:
            return bytes(self.err).decode(errors="replace")

    def close(self, kill: bool = False) -> int:
        """The exit status, once what it printed is read; the shell ends at the end of its input, or is
        killed (a command past its time)"""
        try:
            self.proc.stdin.close()
            if not kill:
                self.proc.wait(timeout=5)
        except (OSError, ValueError, subprocess.TimeoutExpired):
            pass
        if self.proc.poll() is None:
            self.proc.kill()
        rc = self.proc.wait()
        for reader in self.readers:   # a process left on the pipes never holds this up for long
            reader.join(2)
        return rc


class Session:
    def __init__(self, ssh_base: list[str]):
        """ssh_base: the ssh command line up to and including the target (user@host)"""
        self.ssh_base = ssh_base
        self.per_command = os.environ.get("HNG_SSH_SESSION") == "0"
        self.logins = 0
        self.login: Login | None = None
        self.token = ""

    def __enter__(self) -> Session:
        return self

    def __exit__(self, *_exc: object) -> None:
        self.close()

    def close(self, kill: bool = False) -> None:
        login, self.login = self.login, None
        if login is not None:
            login.close(kill)

    def _start(self, command: str, timeout: float | None,
               deadline: float | None) -> subprocess.CompletedProcess[str] | None:
        """Logs in. None once the session greets (or, with per_command set, when the target ended
        it without a greeting); the failed login (exit status 255) otherwise."""
        self.token = "HNG" + secrets.token_hex(16)
        self.logins += 1
        login = Login(self.ssh_base + [SHELL])
        # the command file and its stderr, in the target's /tmp, removed when the session ends; a /tmp it
        # cannot write, or no cat, ends the session without the greeting (then one ssh per command). Shell
        # builtins and cat only: the stock BusyBox of the Hub and the remotes lacks many applets.
        login.send(f"F=/tmp/.{self.token}; trap 'rm -f \"$F\" \"$F.err\"' 0; "
                   f"echo x | cat > \"$F\" 2>/dev/null && [ -s \"$F\" ] || exit 0; echo {self.token}\n")
        at = login.find(self.token.encode() + b"\n", deadline)
        if at is None:
            login.close(kill=True)
            raise subprocess.TimeoutExpired(command, timeout or 0)
        if at >= 0:
            with login.cond:
                del login.out[:at + len(self.token) + 1]
            self.login = login
            return None
        if login.close() == 255:   # as ssh gives a failed login: what it printed, exit status 255
            with login.cond:
                out = bytes(login.out).decode(errors="replace")
            return subprocess.CompletedProcess(command, 255, out, login.stderr())
        self.per_command = True
        return None

    def run(self, command: str, timeout: float | None = 600) -> subprocess.CompletedProcess[str]:
        """command on the target, as subprocess.run(ssh_base + [command], capture_output=True,
        text=True, timeout=timeout) gives it"""
        deadline = None if timeout is None else time.monotonic() + timeout
        if self.login is not None and self.login.proc.poll() is not None:
            self.close()   # it ended while idle (the target restarted): nothing was sent, log in again
        if self.login is None and not self.per_command:
            failed = self._start(command, timeout, deadline)
            if failed is not None:
                return failed
        if self.per_command:
            self.logins += 1
            return subprocess.run(self.ssh_base + [command], stdin=subprocess.DEVNULL, capture_output=True,
                                  text=True, timeout=timeout)
        login, t = self.login, self.token
        assert login is not None
        status_mark, end_mark = f"\n{t} ".encode(), f"\n{t}.\n".encode()
        # the command as written, in its own sh; the heredoc's end word is the token, never in it
        sent = login.send(f"cat > \"$F\" <<'{t}'\n{command}\n{t}\nsh \"$F\" </dev/null 2>\"$F.err\"; "
                          f"r=$?; echo; echo \"{t} $r\"; cat \"$F.err\"; echo; echo \"{t}.\"\n")
        end = login.find(end_mark, deadline) if sent else -1
        if end is None:
            self.close(kill=True)
            raise subprocess.TimeoutExpired(command, timeout or 0)
        if end < 0:
            # the session ended in the middle (a restart, a cut cable): as ssh, exit status 255
            self.close()
            with login.cond:
                out = bytes(login.out).partition(status_mark)[0]
            return subprocess.CompletedProcess(command, 255, out.decode(errors="replace"), login.stderr())
        with login.cond:
            block = bytes(login.out[:end])
            del login.out[:end + len(end_mark)]
        out, _, rest = block.partition(status_mark)
        status, _, err = rest.partition(b"\n")
        return subprocess.CompletedProcess(command, int(status), out.decode(errors="replace"),
                                           err.decode(errors="replace"))
