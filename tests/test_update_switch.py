#!/usr/bin/env python3
"""An update cut at any point never leaves new and old programs side by side (issue #917).

"update.sh apply" runs in the sandbox of tests/test_update_apply.py and is killed whole (kill -9 of
its process group, no trap runs: a power cut) half way through each copy and after each rename. Then the
Hub "starts": /tmp is empty and the installed init.sh runs, here only its block that calls
finish_install.sh and the one of the network, followed by a record of the programs it would start.
They must be all old or all new, with no *.new left, and the same update must then install.

Also: a rename that fails, a list that is damaged or half written, a new file that is damaged, and
an update killed without a restart since.
"""

from __future__ import annotations

import os
import pathlib
import shutil
import subprocess
import sys
import time
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import test_update_apply as tua  # noqa: E402

INIT = tua.SCRIPT.with_name("init.sh")

# cp or mv that kills the whole update at call $UPD_CUT (counted in <root>/calls): a cp half way
# through its file, a mv once it is done
CUT = """#!/bin/sh
for last; do :; done
for src; do break; done
case "$last" in @ROOT@/data/*|@ROOT@/cache/*|@ROOT@/etc/*) ;; *) exec /bin/@CMD@ "$@" ;; esac
n=$(( $(cat @ROOT@/calls 2>/dev/null || echo 0) + 1 ))
echo $n > @ROOT@/calls
if [ $n = "$UPD_CUT" ]; then
  if [ @CMD@ = mv ]; then /bin/mv "$@"
  elif [ -f "$src" ]; then head -c $(( $(wc -c < "$src") / 2 )) "$src" > "$last"
  fi
  kill -9 0
fi
exec /bin/@CMD@ "$@"
"""


def init_block() -> str:
    text = INIT.read_text()
    return text[text.index("# An update cut while its new files"):text.index('echo "$$" > /tmp/harmony_watchdog.pid')]


def network_block() -> str:
    """The network, up to the last point where init.sh starts no service"""
    text = INIT.read_text()
    return text[text.index("# 5.2 Network Manager"):text.index("# 6. Unified")]


class UpdateSwitch(unittest.TestCase):
    def setUp(self):
        u = self.u = tua.UpdateApply("run_apply")
        u.setUp()
        self.root = u.root
        self.list = u.data / "install_switch"
        # init.sh: the blocks, then what it would start; "restart" (the end of an update) does nothing
        for tag in ("old", "new"):
            text = (f"#!/bin/sh\n# {tag} init.sh\n[ \"$1\" = start ] || exit 0\nLOG={self.root}/init.log\n"
                    + u.sandboxed(init_block() + network_block()) + f"echo {tag} >> {self.root}/started\n")
            if tag == "old":
                u.write(u.data / "init.sh", text, 0o755)
            else:
                u.new_files["scripts/init.sh"] = text
            manager = f"#!/bin/sh\n# {tag}\necho $1 >> {self.root}/network\n"
            if tag == "old":
                u.write(u.data / "network_manager.sh", manager, 0o755)
            else:
                u.new_files["scripts/network_manager.sh"] = manager
        u.serve_bundle()
        self.programs = {**u.targets(), "bin/busybox": self.root / "cache/bin/busybox"}
        self.etc_rcs = self.root / "etc/init.d/rcS.local"
        self.old = {k: p.read_text() for k, p in self.programs.items()}

    def tearDown(self):
        self.u.tearDown()

    def fresh(self):
        self.tearDown()
        self.setUp()

    def cut(self, cmd: str, call: int) -> int:
        """The update with cmd's call number `call` cut; its exit code (-9: it was)"""
        (self.root / "calls").unlink(missing_ok=True)
        fake = self.root / "fakebin" / cmd
        keep = fake.read_text() if fake.exists() else None
        self.u.write(fake, CUT.replace("@ROOT@", str(self.root)).replace("@CMD@", cmd), 0o755)
        env = {"PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin", "UPD_SERVE": str(self.root / "serve"),
               "UPD_CUT": str(call)}
        rc = subprocess.run(["sh", str(self.u.script), "apply", tua.REPO], capture_output=True, timeout=60,
                            env=env, start_new_session=True).returncode
        if keep is None:
            fake.unlink()
        else:
            fake.write_text(keep)
        return rc

    def start(self) -> str:
        """The Hub starts after a power cut; which init.sh got as far as the services ("": none did)"""
        shutil.rmtree(self.root / "tmp")
        (self.root / "tmp").mkdir()
        for name in ("started", "network"):
            (self.root / name).unlink(missing_ok=True)
        r = subprocess.run(["sh", str(self.u.data / "init.sh"), "start"], capture_output=True, text=True, timeout=60,
                           env={"PATH": f"{self.root / 'fakebin'}:/usr/bin:/bin"})
        self.assertEqual(r.returncode, 0, r.stderr)
        end = time.monotonic() + 10
        while not (self.root / "network").exists():   # in the background
            self.assertLess(time.monotonic(), end, "the network does not start")
            time.sleep(0.02)
        started = self.root / "started"
        lines = started.read_text().split() if started.exists() else [""]
        self.assertEqual(len(lines), 1, "the services start once")
        return lines[0]

    def installed_set(self) -> str:
        """old, new, or the names of the new ones among old ones"""
        now = {k: p.read_text() for k, p in self.programs.items()}
        new = [k for k in now if now[k] == self.u.new_files[k]]
        self.assertEqual({k: v for k, v in now.items() if k not in new},
                         {k: v for k, v in self.old.items() if k not in new}, "a file is cut")
        rcs_new = self.etc_rcs.read_text() == self.u.new_files["scripts/rcS.local"]
        if len(new) == len(now) and rcs_new:
            return "new"
        return "old" if not new and not rcs_new else f"mixed: {new}"

    def assert_updates(self):
        r = self.u.run_apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.installed_set(), "new")
        self.assertEqual(self.u.version(), tua.NEW_VER)
        self.assertEqual(self.u.leftovers(), [])

    def cut_everywhere(self, cmd: str) -> list[str]:
        """The set the Hub starts with after a cut at each call of cmd"""
        seen: list[str] = []
        while True:
            self.fresh()
            rc = self.cut(cmd, len(seen) + 1)
            if rc == 0:
                return seen
            self.assertEqual(rc, -9)
            init = self.start()
            state = self.installed_set()
            seen.append(state)
            with self.subTest(cmd=cmd, call=len(seen)):
                self.assertIn(state, ("old", "new"))
                self.assertEqual(init, state, "the services are started by the init.sh of the same version")
                self.assertEqual(self.u.leftovers(), [])
                self.assertFalse(self.list.exists())
                if state != seen[-2:][0] or len(seen) == 1:
                    self.assert_updates()   # once for each state: the same update then installs

    def test_cut_at_each_copy_keeps_the_old_programs(self):
        seen = self.cut_everywhere("cp")
        self.assertGreater(len(seen), len(self.programs))
        self.assertEqual(set(seen), {"old"})

    def test_cut_at_each_rename_starts_one_version(self):
        """Before the list is on flash the old programs start, after it the new ones: also when
        init.sh is one of the files still to rename, or was just renamed"""
        seen = self.cut_everywhere("mv")
        self.assertGreater(len(seen), len(self.programs))
        self.assertEqual(set(seen), {"old", "new"})

    def cut_in_the_switch(self):
        """Cut after the third rename of the switch: the list and some new files are on flash"""
        self.whole_switch_on_flash()
        call = int((self.root / "calls").read_text())
        self.fresh()
        self.assertEqual(self.cut("mv", call + 3), -9)
        self.assertTrue(self.list.exists())
        self.assertIn("mixed", self.installed_set())

    def test_init_sh_is_the_last_in_the_list(self):
        self.cut_in_the_switch()
        lines = self.list.read_text().splitlines()
        self.assertEqual(lines[-1], "end")
        self.assertTrue(lines[-2].endswith("/data/harmony/init.sh"), lines[-2])

    def test_killed_without_a_restart_is_finished_by_the_next_update(self):
        self.cut_in_the_switch()
        self.assert_updates()

    def test_new_files_of_a_killed_update_go_with_the_next_one(self):
        self.cut("cp", 6)
        self.assertNotEqual(self.u.leftovers(), [])
        r = self.u.run_apply(fail_cp="hub_util")
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(self.u.leftovers(), [])
        self.assertEqual(self.installed_set(), "old")

    def whole_switch_on_flash(self) -> str:
        """Every new file and the list on flash, nothing renamed yet; the list"""
        call = 1
        while not self.list.exists():
            self.fresh()
            self.assertEqual(self.cut("mv", call), -9)
            call += 1
        self.assertEqual(self.installed_set(), "old")
        return self.list.read_text()

    def test_damaged_list_changes_nothing(self):
        text = self.whole_switch_on_flash()
        lines = text.splitlines(keepends=True)
        for name, bad in (("empty", ""), ("half", text[:len(text) // 2]), ("no end", "".join(lines[:-1])),
                          ("a line cut", "".join([lines[0][:20] + "\n", *lines[1:]])), ("not text", "\0\xff" * 200)):
            with self.subTest(name):
                self.fresh()
                self.whole_switch_on_flash()
                self.list.write_text(bad)
                self.assertEqual(self.start(), "old")
                self.assertEqual(self.installed_set(), "old")
                self.assertEqual(self.u.leftovers(), [])
                self.assertFalse(self.list.exists())
        self.assert_updates()

    def test_damaged_new_file_changes_nothing(self):
        self.whole_switch_on_flash()
        new = self.u.data / "bin/hub_rf.new"
        new.write_text(new.read_text()[:100])
        self.assertEqual(self.start(), "old")
        self.assertEqual(self.installed_set(), "old")
        self.assertEqual(self.u.leftovers(), [])
        self.assert_updates()

    def test_rename_that_fails_is_finished_at_the_next_start(self):
        """hub_rf cannot be renamed: the update fails, the list stays, another update is refused, no
        service starts, and the first start that can rename it finishes the switch"""
        fake = self.root / "fakebin/mv"
        self.u.write(fake, '#!/bin/sh\nfor last; do :; done\n[ "${last##*/}" = hub_rf ] && exit 1\nexec /bin/mv "$@"\n', 0o755)
        for _ in range(2):
            r = self.u.run_apply()
            self.assertNotEqual(r.returncode, 0, r.stdout)
            self.assertIn("restart the Hub, which finishes it", r.stdout)
            self.assertIn("state=failed", (self.root / "tmp/hub_update.state").read_text())
            self.assertEqual(self.u.version(), tua.OLD_VER)
            self.assertTrue(self.list.exists())
        # not at this start either: the network starts, no service does on new and old programs
        self.assertEqual(self.start(), "")
        self.assertIn("mixed", self.installed_set())
        self.assertTrue(self.list.exists())
        fake.unlink()
        self.assertEqual(self.start(), "new")
        self.assertEqual(self.installed_set(), "new")
        self.assertFalse(self.list.exists())
        self.assert_updates()

    def test_no_service_starts_while_going_back_has_not_ended(self):
        """update_trial.sh boot could not put every previous file back: there may be no list then"""
        for name in ("list", "back"):
            self.u.write(self.u.data / "update_prev" / name, "files\n")
        self.assertEqual(self.start(), "")
        (self.u.data / "update_prev/list").unlink()   # ended, or a deploy from a PC
        self.assertEqual(self.start(), "old")

    def test_whole_old_or_new_programs_start(self):
        """Nothing could be renamed, or everything was and only the list cannot be removed"""
        never = '#!/bin/sh\nfor last; do :; done\ncase "$last" in %s) exit 1 ;; esac\nexec /bin/%s "$@"\n'
        self.u.new_files["scripts/network_manager.sh"] = (self.u.data / "network_manager.sh").read_text()   # unchanged
        self.u.serve_bundle()
        files = f"{self.u.data}/*|{self.root}/cache/bin/*|{self.root}/etc/*"
        self.u.write(self.root / "fakebin/mv", never % (f'*/install_switch) ;; {files}', "mv"), 0o755)
        self.assertIn("restart the Hub, which finishes it", self.u.run_apply().stdout)
        self.assertEqual(self.start(), "old")
        self.assertTrue(self.list.exists())
        (self.root / "fakebin/mv").unlink()
        self.u.write(self.root / "fakebin/rm", never % ("*/install_switch", "rm"), 0o755)
        self.assertEqual(self.start(), "old", "init.sh starts over only once the list is gone")
        self.assertEqual(self.installed_set(), "new")
        self.assertTrue(self.list.exists())

    def test_start_during_an_update_leaves_its_new_files(self):
        new = self.u.data / "bin/hub_rf.new"
        self.u.write(new, "being written\n")
        self.u.write(self.root / "tmp/ota_update.lock/pid", f"{os.getpid()}\n")
        subprocess.run(["sh", str(self.u.data / "finish_install.sh")], timeout=60)
        self.assertTrue(new.exists())
        (self.root / "tmp/ota_update.lock/pid").write_text("999999999\n")   # its owner is gone
        subprocess.run(["sh", str(self.u.data / "finish_install.sh")], timeout=60)
        self.assertFalse(new.exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
