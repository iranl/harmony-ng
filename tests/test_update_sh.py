#!/usr/bin/env python3
"""payload/scripts/update.sh on the host, with its /data, /cache and /tmp paths moved into a
temporary directory and busybox replaced by a stub whose wget records its arguments and fails.

- a token is sent as one header argument ("Authorization: token <value>"); it used to be split
  into separate words, so wget got the token as an extra URL and every download failed;
- one apply at a time: with the lock held by a running update.sh, a second apply stops before
  it touches anything; a lock left by a run that no longer exists, or whose pid now belongs
  to another process (other start time), is taken over and removed at the end;
- a failed apply records state=failed with the uptime, and an apply killed with -9 (no EXIT
  trap) still removes the flag and records failed with a last "[-]" line;
- a failure is recorded before the flag goes (a failed run, one stopped with TERM, one killed
  with -9): hub_daemon reads "running" without the flag as "idle" and pushes it, and a client
  would take that idle for the end of a good update. A stub rm writes down the state file each
  time the flag is removed;
- every state of an apply carries one run id (run=, update_run): the one hub_daemon passes in
  HARMONY_UPDATE_RUN, also in the failure the parent shell records after a kill -9, else (none
  passed, or not a valid id) a new one per apply, so two applies that fail the same way in the
  same second still differ.
"""

from __future__ import annotations

import os
import pathlib
import subprocess
import tempfile
import time
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "update.sh"
RUN = "0f3c6a2e-run-1"


class UpdateScript(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        for d in ("tmp", "data/harmony", "cache", "stub"):
            (self.root / d).mkdir(parents=True)
        text = SCRIPT.read_text()
        text = text.replace("/tmp/", f"{self.root}/tmp/")
        text = text.replace("/data/", f"{self.root}/data/")
        text = text.replace("/cache/", f"{self.root}/cache/")
        text = text.replace("/etc/", f"{self.root}/etc/")
        self.script = self.root / "update.sh"
        self.script.write_text(text)
        self.wget_log = self.root / "wget.log"
        stub = self.root / "stub" / "busybox"
        stub.write_text(
            "#!/bin/sh\n"
            f'if [ "$1" = wget ]; then [ -z "$UPD_WGET_SLEEP" ] || sleep "$UPD_WGET_SLEEP"; shift; for a in "$@"; do echo "[$a]"; done >> \'{self.wget_log}\'; '
            f"echo END >> '{self.wget_log}'; exit 1; fi\n"
            'exec "$@"\n')
        stub.chmod(0o755)
        (self.root / "uptime").write_text("1234.56 99.0\n")
        # the run id hub_daemon passes with the apply (update_run): recorded as it is
        self.env = dict(os.environ, PATH=f"{self.root}/stub:/usr/bin:/bin", UPDATE_UPTIME_FILE=str(self.root / "uptime"),
                        HARMONY_UPDATE_RUN=RUN)
        self.lock = self.root / "tmp" / "ota_update.lock"
        self.holder = None

    def tearDown(self):
        if self.holder and self.holder.poll() is None:
            self.holder.kill()
            self.holder.wait()
        self.tmp.cleanup()

    def observe_flag_removal(self) -> pathlib.Path:
        """A stub rm that appends the state file (one line) each time it removes the flag"""
        seen = self.root / "flag_removed.log"
        state = self.root / "tmp" / "hub_update.state"
        rm = self.root / "stub" / "rm"
        rm.write_text(
            "#!/bin/sh\n"
            'for a in "$@"; do case "$a" in */hub_updating.flag) [ -e "$a" ] && '
            f"{{ tr '\\n' ' ' < '{state}' 2>/dev/null; echo; }} >> '{seen}' ;; esac; done\n"
            'exec /bin/rm "$@"\n')
        rm.chmod(0o755)
        return seen

    def assert_failed_before_flag_went(self, seen: pathlib.Path, out: str, code: int):
        self.assertTrue(seen.exists(), "the flag was removed")
        self.assertEqual(seen.read_text().splitlines(), [f"state=failed run={RUN} since=1234 "],
                         "the state file said failed whenever the flag was removed (never running = idle)")
        self.assertEqual(out.count("[-] The software update ended with exit code"), 1, out)
        self.assertIn("[-] The software update ended with exit code %d." % code, out)

    def run_update(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(["sh", str(self.script), *args], env=self.env, capture_output=True,
                              text=True, timeout=120)

    def test_token_is_one_header_argument(self):
        self.run_update("check", "https://example.invalid/ota", "tok123")
        args = self.wget_log.read_text().splitlines()
        self.assertIn("[Authorization: token tok123]", args)
        self.assertNotIn("[tok123]", args)
        self.assertNotIn("[Authorization:]", args)

    def test_no_token_to_a_source_without_tls(self):
        # an http:// mirror (from the update_repo setting, say) never gets the token in clear
        self.run_update("check", "http://example.invalid/ota", "tok123")
        args = self.wget_log.read_text().splitlines()
        self.assertTrue(any(a.startswith("[http://example.invalid/ota/") for a in args), args)
        self.assertNotIn("[Authorization: token tok123]", args)

    def test_no_token_no_header(self):
        self.run_update("check", "https://example.invalid/ota")
        self.assertNotIn("[--header]", self.wget_log.read_text().splitlines())

    def set_update_repo(self, value: str):
        conf = self.root / "data" / "harmony" / "config"
        conf.mkdir(parents=True, exist_ok=True)
        (conf / "settings.json").write_text('{\n\t"hub_name":\t"Hub",\n\t"update_repo":\t"%s"\n}\n' % value)

    def urls(self) -> list[str]:
        return [a[1:-1] for a in self.wget_log.read_text().splitlines() if a.startswith("[http")]

    def test_setting_is_the_source_without_argument(self):
        self.set_update_repo("https://example.invalid/fork")
        self.run_update("check")
        self.assertTrue(self.urls())
        self.assertTrue(all(u.startswith("https://example.invalid/fork/") for u in self.urls()), self.urls())

    def test_argument_beats_setting(self):
        self.set_update_repo("https://example.invalid/fork")
        self.run_update("check", "https://example.invalid/arg")
        self.assertTrue(all(u.startswith("https://example.invalid/arg/") for u in self.urls()), self.urls())

    def test_unsafe_setting_ignored(self):
        self.set_update_repo("https://example.invalid/x;reboot")
        self.run_update("check")
        self.assertTrue(self.urls()[0].startswith("https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4/"))

    def test_releases_fallback_follows_github_source(self):
        self.set_update_repo("https://raw.githubusercontent.com/someone/fork/ota")
        self.run_update("check")
        self.assertIn("https://api.github.com/repos/someone/fork/releases/latest", self.urls())
        self.assertFalse(any("iranl" in u for u in self.urls()), self.urls())

    def test_no_releases_fallback_for_other_mirror(self):
        self.run_update("check", "https://mirror.example.invalid/ota")
        self.assertFalse(any("api.github.com" in u for u in self.urls()), self.urls())

    def _stub_hub_fetch(self) -> pathlib.Path:
        """hub_fetch stub: "--probe" succeeds (with the library path set), other calls record
        their arguments and fail."""
        log = self.root / "fetch.log"
        hub_fetch = self.root / "data" / "harmony" / "bin" / "hub_fetch"
        hub_fetch.parent.mkdir(parents=True, exist_ok=True)
        hub_fetch.write_text(
            "#!/bin/sh\n"
            f'[ "$LD_LIBRARY_PATH" = \'{self.root}/data/harmony/lib\' ] || exit 127\n'
            '[ "$1" = --probe ] && exit 0\n'
            f'for a in "$@"; do echo "[$a]"; done >> \'{log}\'; echo END >> \'{log}\'; exit 1\n')
        hub_fetch.chmod(0o755)
        return log

    def test_hub_fetch_used_when_installed(self):
        log = self._stub_hub_fetch()
        (self.root / "data" / "harmony" / "cacert.pem").write_text("x\n")
        self.run_update("check", "https://example.invalid/ota", "tok123")
        args = log.read_text().splitlines()
        self.assertIn("[--ca]", args)
        self.assertIn(f"[{self.root}/data/harmony/cacert.pem]", args)
        self.assertIn("[--max]", args)
        # the token is in a header file, not on the command line (ps shows that)
        self.assertIn("[--header-file]", args)
        self.assertFalse(any("tok123" in a for a in args), args)
        self.assertFalse(self.wget_log.exists(), "wget is not used when hub_util has fetch")

    def test_certificate_failure_retried_without_the_check(self):
        """The signature decides for update files: a certificate the bundle does not know (or a
        clock not set yet) must not block the update that brings a new bundle. Only a signed
        file is fetched that way (the manifest here); test_update_downloads.py has the rest."""
        log = self.root / "fetch.log"
        hub_fetch = self.root / "data" / "harmony" / "bin" / "hub_fetch"
        hub_fetch.parent.mkdir(parents=True, exist_ok=True)
        hub_fetch.write_text(
            "#!/bin/sh\n"
            '[ "$1" = --probe ] && exit 0\n'
            f'echo "$*" >> \'{log}\'\n'
            'out=""; prev=""; for a in "$@"; do [ "$prev" = -o ] && out="$a"; prev="$a"; done\n'
            'case " $* " in *" --insecure "*) echo 9.9.9 > "$out"; exit 0 ;; esac\n'
            'echo "hub_fetch: x: TLS: certificate not trusted (no CA in the bundle)" >&2; exit 1\n')
        hub_fetch.chmod(0o755)
        (self.root / "data" / "harmony" / "cacert.pem").write_text("x\n")
        res = self.run_update("repair-tls", "https://example.invalid/ota")
        calls = log.read_text().splitlines()
        self.assertIn("--ca", calls[0])
        self.assertIn("manifest.json", calls[0])
        self.assertIn("--insecure", calls[1])
        self.assertIn("the release signature decides", res.stdout + res.stderr)
        self.assertFalse(self.wget_log.exists())

    def test_wget_used_without_ca_bundle(self):
        log = self._stub_hub_fetch()
        self.run_update("check", "https://example.invalid/ota")
        self.assertFalse(log.exists())
        self.assertTrue(self.wget_log.exists(), "no CA bundle: busybox wget")

    def test_second_apply_refused_while_one_runs(self):
        self.holder = subprocess.Popen(["sh", "-c", "sleep 30; :", "update.sh"])
        time.sleep(0.2)
        self.lock.mkdir()
        (self.lock / "pid").write_text(f"{self.holder.pid}\n")
        res = self.run_update("apply")
        self.assertIn("Another software update is running", res.stdout)
        self.assertNotIn("Starting software update", res.stdout)
        self.assertFalse((self.root / "tmp" / "hub_updating.flag").exists())
        self.assertFalse((self.root / "tmp" / "hub_update.state").exists(),
                         "a refused run leaves the state of the running one alone")
        self.assertTrue(self.lock.exists(), "the running update keeps its lock")

    def test_failed_apply_records_failed_state(self):
        # wget always fails: no signed manifest, nothing installed
        seen = self.observe_flag_removal()
        res = self.run_update("apply")
        self.assertIn("Update refused", res.stdout)
        self.assertEqual((self.root / "tmp" / "hub_update.state").read_text(), f"state=failed\nrun={RUN}\nsince=1234\n")
        self.assertFalse((self.root / "tmp" / "hub_updating.flag").exists())
        self.assert_failed_before_flag_went(seen, res.stdout, 1)

    def test_state_file_replaced_not_rewritten(self):
        # hub_daemon polls the state file: update.sh writes a new file and renames it over the old
        # one, so a reader never sees it empty or half written (a new inode, no temporary left)
        # The old file is held open: its inode cannot be reused for the new one, and a rename
        # leaves its content alone, while a rewrite in place changes what the open file reads.
        state = self.root / "tmp" / "hub_update.state"
        old_text = "state=failed\nsince=1\n"
        state.write_text(old_text)
        with open(state) as held:
            self.run_update("apply")
            self.assertEqual(state.read_text(), f"state=failed\nrun={RUN}\nsince=1234\n")
            self.assertEqual(held.read(), old_text, "the old file is left whole: replaced by a rename")
            self.assertNotEqual(os.fstat(held.fileno()).st_ino, state.stat().st_ino,
                                "the state file is a new file")
        self.assertFalse((self.root / "tmp" / "hub_update.state.tmp").exists())

    def stop_apply(self, sig: int) -> tuple[subprocess.Popen, str]:
        """Starts an apply whose download hangs, sends sig to the apply subshell (then kills what
        runs below it, so the shell gets to its traps), returns the process and its output"""
        env = dict(self.env, UPD_WGET_SLEEP="30")
        out_path = self.root / "apply.out"
        with open(out_path, "w") as out_f:
            proc = subprocess.Popen(["sh", str(self.script), "apply"], env=env, stdout=out_f, text=True)
        flag = self.root / "tmp" / "hub_updating.flag"
        for _ in range(100):
            if flag.exists():
                break
            time.sleep(0.05)
        self.assertTrue(flag.exists())
        time.sleep(0.3)
        kids = self.children_of(proc.pid)
        self.assertTrue(kids, "the apply subshell runs")
        below = [d for k in kids for d in self.descendants_of(k)]
        for pid in kids:
            os.kill(pid, sig)
        for pid in below:
            try:
                os.kill(pid, 9)
            except ProcessLookupError:
                pass
        proc.wait(timeout=30)
        return proc, out_path.read_text()

    def test_stopped_apply_records_failed_before_the_flag_goes(self):
        # TERM: the subshell's trap exits 1 and its EXIT trap records the failure
        seen = self.observe_flag_removal()
        proc, out = self.stop_apply(15)
        self.assertNotEqual(proc.returncode, 0)
        self.assertFalse((self.root / "tmp" / "hub_updating.flag").exists())
        self.assertEqual((self.root / "tmp" / "hub_update.state").read_text(), f"state=failed\nrun={RUN}\nsince=1234\n")
        self.assert_failed_before_flag_went(seen, out, 1)

    def test_killed_apply_records_failed_before_the_flag_goes(self):
        # kill -9: no EXIT trap; apply_locked records the failure, then removes the flag
        seen = self.observe_flag_removal()
        proc, out = self.stop_apply(9)
        self.assertNotEqual(proc.returncode, 0)
        self.assert_failed_before_flag_went(seen, out, 137)

    def test_killed_apply_removes_the_flag(self):
        # kill -9 of the ( do_apply ) subshell skips its EXIT trap; the parent cleans up
        env = dict(self.env, UPD_WGET_SLEEP="30")
        out_path = self.root / "apply.out"
        with open(out_path, "w") as out_f:
            proc = subprocess.Popen(["sh", str(self.script), "apply"], env=env, stdout=out_f, text=True)
        flag = self.root / "tmp" / "hub_updating.flag"
        for _ in range(100):
            if flag.exists():
                break
            time.sleep(0.05)
        self.assertTrue(flag.exists())
        time.sleep(0.3)
        kids = self.children_of(proc.pid)
        self.assertTrue(kids, "the apply subshell runs")
        below = [d for k in kids for d in self.descendants_of(k)]
        for pid in kids:
            os.kill(pid, 9)
        proc.wait(timeout=30)
        for pid in below:
            try:
                os.kill(pid, 9)
            except ProcessLookupError:
                pass
        out = out_path.read_text()
        self.assertNotEqual(proc.returncode, 0)
        self.assertFalse(flag.exists(), "the flag of the killed run is gone")
        self.assertFalse((self.root / "tmp" / "ota_update").exists(), "its work directory in RAM is gone")
        self.assertEqual((self.root / "tmp" / "hub_update.state").read_text(), f"state=failed\nrun={RUN}\nsince=1234\n")
        self.assertIn("[-] The software update ended with exit code 137.", out)

    def state_run(self) -> str:
        for line in (self.root / "tmp" / "hub_update.state").read_text().splitlines():
            if line.startswith("run="):
                return line[4:]
        return ""

    def test_apply_without_a_passed_id_makes_one_per_apply(self):
        # started on the Hub (no hub_daemon): each apply its own id, the same in running and failed
        env = dict(self.env)
        del env["HARMONY_UPDATE_RUN"]
        seen = self.root / "states.log"
        stub = self.root / "stub" / "busybox"
        stub.write_text(stub.read_text().replace(
            'if [ "$1" = wget ]; then',
            f'if [ "$1" = wget ]; then tr "\\n" " " < "{self.root}/tmp/hub_update.state" >> "{seen}"; echo >> "{seen}";', 1))
        runs = []
        for _ in range(2):
            res = subprocess.run(["sh", str(self.script), "apply"], env=env, capture_output=True, text=True, timeout=120)
            self.assertIn("Update refused", res.stdout)
            runs.append(self.state_run())
        self.assertTrue(all(runs), runs)
        self.assertRegex(runs[0], r"^[0-9A-Za-z-]{1,40}$")
        self.assertNotEqual(runs[0], runs[1], "two applies in the same second (fixed uptime) get two ids")
        during = [line for line in seen.read_text().splitlines() if line]
        self.assertTrue(during, "the state file while the apply downloads")
        self.assertEqual({line.split("run=")[1].split()[0] for line in during}, set(runs),
                         "running carries the id that failed records")

    def test_invalid_passed_id_is_replaced(self):
        env = dict(self.env, HARMONY_UPDATE_RUN="x;rm -rf /")
        subprocess.run(["sh", str(self.script), "apply"], env=env, capture_output=True, text=True, timeout=120)
        run = self.state_run()
        self.assertRegex(run, r"^[0-9A-Za-z-]{1,40}$")
        self.assertNotIn(";", (self.root / "tmp" / "hub_update.state").read_text())

    def children_of(self, pid: int) -> list[int]:
        return [int(p.name) for p in pathlib.Path("/proc").iterdir() if p.name.isdigit() and self.ppid_of(int(p.name)) == pid]

    def descendants_of(self, pid: int) -> list[int]:
        out = []
        for k in self.children_of(pid):
            out += [k] + self.descendants_of(k)
        return out

    @staticmethod
    def ppid_of(pid: int) -> int:
        try:
            return int(pathlib.Path(f"/proc/{pid}/stat").read_text().rsplit(") ", 1)[1].split()[1])
        except (OSError, IndexError, ValueError):
            return -1

    def start_of(self, pid: int) -> str:
        return pathlib.Path(f"/proc/{pid}/stat").read_text().split(") ")[1].split()[19]

    def test_owner_with_its_start_time_keeps_the_lock(self):
        self.holder = subprocess.Popen(["sh", "-c", "sleep 30; :"])
        time.sleep(0.2)
        self.lock.mkdir()
        (self.lock / "pid").write_text(f"{self.holder.pid}\n")
        (self.lock / "start").write_text(self.start_of(self.holder.pid) + "\n")
        res = self.run_update("apply")
        self.assertIn("Another software update is running", res.stdout)

    def test_pid_reused_by_another_process_taken_over(self):
        # the pid is alive and its command line names update.sh (an editor on the file), but it
        # started at another time than the run that wrote the lock
        self.holder = subprocess.Popen(["sh", "-c", "sleep 30; :", "vi", "update.sh"])
        time.sleep(0.2)
        self.lock.mkdir()
        (self.lock / "pid").write_text(f"{self.holder.pid}\n")
        (self.lock / "start").write_text("1\n")
        res = self.run_update("apply")
        self.assertIn("Starting software update", res.stdout)

    def test_lock_records_the_start_time(self):
        text = self.script.read_text().replace("( do_apply )", "( cat \"$APPLY_LOCK/pid\" \"$APPLY_LOCK/start\" )")
        self.script.write_text(text)
        res = self.run_update("apply")
        pid, start = res.stdout.split()[:2]
        self.assertTrue(pid.isdigit() and start.isdigit(), res.stdout)

    def test_stale_lock_taken_over(self):
        self.lock.mkdir()
        (self.lock / "pid").write_text("999999\n")
        res = self.run_update("apply")
        self.assertIn("Starting software update", res.stdout)
        self.assertFalse(self.lock.exists(), "the lock is removed when the run ends")


if __name__ == "__main__":
    unittest.main()
