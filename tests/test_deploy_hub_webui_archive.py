#!/usr/bin/env python3
"""build/deploy_hub.py: the web UI sent in one transfer (send_webui_archive).

The Hub's side (webui_install_cmd, webui_moves_script) runs in a local sh, with the web root and
the stage folder inside a temporary folder: what an SSH connection would run on the Hub runs
here, fed the same tar on its stdin. No network.
"""

from __future__ import annotations

import hashlib
import os
import pathlib
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "build"))

import deploy_hub  # noqa: E402

# An ssh that runs its command with the local sh, as the Hub's dropbear does, and writes it to FAKE_LOG;
# with FAKE_DOWN set, a Hub that does not answer
FAKE_SSH = """#!/bin/sh
for last; do :; done
printf '%s\\0' "$last" >> "$FAKE_LOG"
[ -n "$FAKE_DOWN" ] && { echo "ssh: connect to host hub.invalid port 22: Connection refused" >&2; exit 255; }
exec sh -c "$last"
"""

OLD_TIME = 1_000_000_000

LOCAL_FILES = {
    "index.html": b"<script src=assets/index-new.js>",
    "index.html.gz": b"gz page",
    "assets/index-new.js": b"new legacy bundle",
    "assets/themes/dark.css": b"theme",
    "app/index.html": b"<script src=assets/app-new.js>",
    "app/assets/app-new.js": b"new app bundle",
}


def md5(data: bytes) -> str:
    return hashlib.md5(data).hexdigest()


class WebuiArchive(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = pathlib.Path(self.tmp.name)
        self.www = root / "local"
        self.hub = root / "hub" / "www"
        self.stage = root / "hub" / ".www-stage"
        self.stubs = root / "stubs"
        for d in (self.hub, self.stubs):
            d.mkdir(parents=True)
        for rel, data in LOCAL_FILES.items():
            self.write(self.www / rel, data)
        for name, value in (("WWW_ROOT", str(self.hub)), ("WWW_STAGE", str(self.stage)),
                            ("HUB_BUSYBOX", str(self.stubs / "no-busybox"))):
            p = patch.object(deploy_hub, name, value)
            p.start()
            self.addCleanup(p.stop)
        self.deployer = deploy_hub.HubDeployer(hub_host="hub.invalid", ssh_key="/nonexistent")
        self.deployer.www_dir = self.www
        self.log = root / "connections"
        self.fake_ssh = root / "ssh"
        self.fake_ssh.write_text(FAKE_SSH)
        self.fake_ssh.chmod(0o755)
        self.env = dict(os.environ)
        self.hub_down = False
        self.deployer.ssh_base = self.ssh_base
        self.per_file: list[list[pathlib.Path]] = []
        self.deployer.deploy_webui_per_file = lambda files: self.per_file.append(files) or True

    def tearDown(self):
        self.tmp.cleanup()

    @staticmethod
    def write(path: pathlib.Path, data: bytes) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def ssh_base(self) -> list[str]:
        """The SSH command line up to the command: FAKE_SSH with the test's PATH"""
        return ["env", f"PATH={self.env['PATH']}", f"FAKE_LOG={self.log}", *(["FAKE_DOWN=1"] if self.hub_down else []),
                str(self.fake_ssh)]

    def hub_shell(self, cmd: str) -> list[str]:
        return [*self.ssh_base(), cmd]

    @property
    def commands(self) -> list[str]:
        """What each connection to the Hub was opened with (the run_ssh commands share one: tools/ssh_session.py)"""
        return self.log.read_text().split("\0")[:-1] if self.log.exists() else []

    def stub(self, name: str, body: str) -> None:
        f = self.stubs / name
        f.write_text("#!/bin/sh\n" + body + "\n")
        f.chmod(0o755)
        self.env["PATH"] = f"{self.stubs}:{os.environ['PATH']}"

    def hub_state(self, rel: str, data: bytes) -> None:
        """A file already on the Hub, known to the deployer as query_remote_hashes would read it"""
        path = self.hub / rel
        self.write(path, data)
        os.utime(path, (OLD_TIME, OLD_TIME))
        self.deployer.remote_hashes[str(path)] = md5(data)

    def deploy(self) -> bool:
        return self.deployer.deploy_webui_files()

    def hub_files(self) -> dict[str, bytes]:
        return {p.relative_to(self.hub).as_posix(): p.read_bytes() for p in self.hub.rglob("*") if p.is_file()}

    def assert_hub_untouched(self, before: dict[str, bytes]) -> None:
        self.assertEqual(self.hub_files(), before)
        self.assertFalse(self.stage.exists(), "the stage folder is removed")

    # --- the whole path

    def test_first_deploy_sends_every_file_in_one_connection(self):
        self.assertTrue(self.deploy(), self.deployer.deploy_failures)
        self.assertEqual(self.hub_files(), LOCAL_FILES)
        # the room check, then the transfer: two connections for the whole web UI
        self.assertEqual(len(self.commands), 2)
        self.assertFalse(self.stage.exists())
        self.assertEqual(self.per_file, [])
        self.assertEqual(self.deployer.deploy_failures, [])

    def test_update_sends_only_changed_files_and_purges_obsolete_assets(self):
        self.hub_state("assets/themes/dark.css", LOCAL_FILES["assets/themes/dark.css"])
        self.hub_state("index.html", b"old page")
        self.hub_state("assets/index-old.js", b"old legacy bundle")
        self.hub_state("app/assets/app-old.js", b"old app bundle")
        self.hub_state("assets/themes/old.css", b"a theme subfolder: not purged")
        self.assertTrue(self.deploy(), self.deployer.deploy_failures)
        files = self.hub_files()
        self.assertEqual(files["index.html"], LOCAL_FILES["index.html"])
        self.assertNotIn("assets/index-old.js", files)
        self.assertNotIn("app/assets/app-old.js", files)
        self.assertIn("assets/themes/old.css", files)
        # the unchanged file was not written again (flash wear as before)
        self.assertEqual((self.hub / "assets/themes/dark.css").stat().st_mtime, OLD_TIME)

    def test_sent_files_get_the_upload_time_and_mode_644(self):
        page = self.www / "index.html"
        os.utime(page, (OLD_TIME, OLD_TIME))
        page.chmod(0o600)
        self.assertTrue(self.deploy(), self.deployer.deploy_failures)
        st = (self.hub / "index.html").stat()
        # the Hub's web server sees a new page by its time, as with an scp copy
        self.assertLess(abs(st.st_mtime - time.time()), 120)
        self.assertEqual(st.st_mode & 0o777, 0o644)

    def test_unchanged_web_ui_opens_no_connection(self):
        for rel, data in LOCAL_FILES.items():
            self.hub_state(rel, data)
        self.assertTrue(self.deploy())
        self.assertEqual(self.commands, [])

    def test_only_obsolete_assets_left_are_removed(self):
        for rel, data in LOCAL_FILES.items():
            self.hub_state(rel, data)
        self.hub_state("app/assets/app-old.js", b"old")
        self.assertTrue(self.deploy(), self.deployer.deploy_failures)
        self.assertEqual(self.hub_files(), LOCAL_FILES)
        self.assertEqual(self.per_file, [])

    def test_dry_run_opens_no_connection(self):
        self.deployer.dry_run = True
        self.hub_state("assets/index-old.js", b"old")
        self.assertTrue(self.deploy())
        self.assertEqual(self.commands, [])
        self.assertEqual(self.hub_files(), {"assets/index-old.js": b"old"})

    def test_busybox_tar_when_the_path_has_none(self):
        bin_dir = self.stubs / "bin"
        bin_dir.mkdir()
        for tool in ("sh", "env", "mkdir", "rm", "mv", "md5sum", "awk", "df", "cat"):
            found = next((pathlib.Path(d) / tool for d in os.environ["PATH"].split(os.pathsep)
                          if (pathlib.Path(d) / tool).is_file()), None)
            if found:
                (bin_dir / tool).symlink_to(found)
        tar = next(pathlib.Path(d) / "tar" for d in os.environ["PATH"].split(os.pathsep)
                   if (pathlib.Path(d) / "tar").is_file())
        self.stub("no-busybox", f'[ "$1" = tar ] && shift && exec {tar} "$@"; exit 1')
        self.env["PATH"] = str(bin_dir)
        self.assertTrue(self.deploy(), self.deployer.deploy_failures)
        self.assertEqual(self.hub_files(), LOCAL_FILES)
        self.assertEqual(self.per_file, [])

    # --- pages last

    def test_failed_asset_move_leaves_the_old_page_and_assets(self):
        self.hub_state("index.html", b"old page")
        self.hub_state("app/index.html", b"old app page")
        self.hub_state("app/assets/app-old.js", b"old app bundle")
        # app/assets/ cannot take the new bundle: a file stands where the folder goes
        (self.hub / "app/assets/app-new.js").mkdir()
        self.assertFalse(self.deploy())
        files = self.hub_files()
        self.assertEqual(files["index.html"], b"old page")
        self.assertEqual(files["app/index.html"], b"old app page")
        self.assertEqual(files["app/assets/app-old.js"], b"old app bundle")
        self.assertFalse(self.stage.exists())
        self.assertEqual(self.deployer.deploy_failures, [f"{self.hub}/ (move-failed)"])
        self.assertEqual(self.per_file, [], "files already moved: no second try file by file")

    def test_moves_script_puts_pages_after_every_asset(self):
        script = deploy_hub.webui_moves_script(sorted(LOCAL_FILES), ["/x/assets/old.js"]).splitlines()
        pages = [i for i, line in enumerate(script) if "index.html" in line]
        assets = [i for i, line in enumerate(script) if "assets/" in line and line.startswith("mkdir")]
        self.assertTrue(pages and assets)
        self.assertLess(max(assets), min(pages))
        self.assertTrue(script[-1].startswith("rm -f "), "the old assets go after the pages")
        # one mv per folder, each ending the script when it fails
        self.assertEqual(len(script), len({rel.rpartition("/")[0] for rel in LOCAL_FILES}) + 1)
        self.assertTrue(all(line.endswith("|| exit 1") for line in script[:-1]))

    # --- falling back to the file by file upload

    def test_unpack_failure_falls_back_with_the_hub_untouched(self):
        self.hub_state("index.html", b"old page")
        before = self.hub_files()
        self.stub("tar", "cat >/dev/null; exit 1")
        self.assertIsNone(self.deployer.send_webui_archive(self.local_files()))
        self.assert_hub_untouched(before)
        self.assertEqual(self.deployer.deploy_failures, [])

    def test_unpack_failure_runs_the_file_by_file_upload(self):
        self.stub("tar", "exit 1")
        self.assertTrue(self.deploy())
        self.assertEqual(self.per_file, [self.local_files()])

    def test_stage_folder_not_made_falls_back_with_the_hub_untouched(self):
        blocker = self.stage.parent / "a-file"
        blocker.write_bytes(b"x")
        self.hub_state("index.html", b"old page")
        before = self.hub_files()
        with patch.object(deploy_hub, "WWW_STAGE", str(blocker / "stage")):
            self.assertTrue(self.deploy())
        self.assertEqual(self.hub_files(), before)
        self.assertEqual(len(self.per_file), 1)

    def test_md5_mismatch_falls_back_with_the_hub_untouched(self):
        self.hub_state("index.html", b"old page")
        before = self.hub_files()
        real = deploy_hub.get_file_md5
        with patch.object(deploy_hub, "get_file_md5",
                          side_effect=lambda p: "0" * 32 if p.name == "app-new.js" else real(p)):
            self.assertTrue(self.deploy())
        self.assert_hub_untouched(before)
        self.assertEqual(len(self.per_file), 1)

    def test_too_little_room_falls_back_without_sending(self):
        (self.stage / "left-by-a-cut").parent.mkdir(parents=True)
        (self.stage / "left-by-a-cut").write_bytes(b"x")
        self.stub("df", "echo 'Filesystem 1K-blocks Used Available Use% Mounted on'; "
                        "echo '/dev/mtdblock4 7680 7670 10 100% /cache'")
        self.assertTrue(self.deploy())
        self.assertEqual(len(self.commands), 1, "the room check only")
        self.assertEqual(len(self.per_file), 1)
        self.assertFalse(self.stage.exists(), "a stage left by a cut connection is removed")

    def test_room_just_enough_is_sent(self):
        size_kb = sum((len(d) + 1023) // 1024 for d in LOCAL_FILES.values())
        need = size_kb + deploy_hub.FLASH_HEADROOM_KB
        self.stub("df", "echo 'Filesystem 1K-blocks Used Available Use% Mounted on'; "
                        f"echo '/dev/mtdblock4 7680 100 {need} 2% /cache'")
        self.assertTrue(self.deploy(), self.deployer.deploy_failures)
        self.assertEqual(self.per_file, [])
        self.stub("df", "echo 'Filesystem 1K-blocks Used Available Use% Mounted on'; "
                        f"echo '/dev/mtdblock4 7680 100 {need - 1} 2% /cache'")
        (self.hub / "index.html").write_bytes(b"changed on the Hub")
        self.deployer.remote_hashes = {}
        self.assertTrue(self.deploy())
        self.assertEqual(len(self.per_file), 1)

    # --- a lost connection

    def test_cut_transfer_is_a_failure_without_fallback(self):
        real = self.hub_shell
        self.deployer.get_ssh_cmd = lambda cmd: (
            real("head -c 600 >/dev/null; exit 255") if cmd == deploy_hub.webui_install_cmd() else real(cmd))
        # more than a pipe holds: writing to the closed connection fails here, not on the Hub
        self.write(self.www / "assets/big.js", os.urandom(1 << 20))
        self.hub_state("index.html", b"old page")
        before = self.hub_files()
        self.assertFalse(self.deploy())
        self.assertEqual(self.hub_files(), before)
        self.assertEqual(self.deployer.deploy_failures, [f"{self.hub}/ (transfer cut)"])
        self.assertEqual(self.per_file, [], "a Hub that dropped the connection is not sent 3 connections a file")

    def test_hub_not_answering_sends_nothing_and_does_not_fall_back(self):
        self.hub_down = True
        self.assertFalse(self.deploy())
        self.assertEqual(len(self.commands), 1, "the room check only")
        self.assertEqual(self.deployer.deploy_failures, [f"{self.hub}/ (no answer)"])
        self.assertEqual(self.per_file, [])

    def test_status_is_the_last_line_printed(self):
        real = self.hub_shell
        self.deployer.get_ssh_cmd = lambda cmd: real(
            "echo a banner; " + cmd if cmd == deploy_hub.webui_install_cmd() else cmd)
        self.assertTrue(self.deploy(), self.deployer.deploy_failures)
        self.assertEqual(self.hub_files(), LOCAL_FILES)

    def local_files(self) -> list[pathlib.Path]:
        return sorted((p for p in self.www.rglob("*") if p.is_file()),
                      key=lambda p: p.relative_to(self.www).as_posix())


class Helpers(unittest.TestCase):
    def test_pages(self):
        for rel in ("index.html", "index.html.gz", "app/index.html", "app/index.html.gz"):
            self.assertTrue(deploy_hub.is_webui_page(rel), rel)
        for rel in ("assets/index-a.js", "app/assets/index.html", "other/index.html", "app.html"):
            self.assertFalse(deploy_hub.is_webui_page(rel), rel)

    def test_obsolete_assets(self):
        root = deploy_hub.WWW_ROOT
        remote = [f"{root}/assets/old.js", f"{root}/assets/kept.js", f"{root}/app/assets/old.js",
                  f"{root}/assets/themes/old.css", f"{root}/gone.html", f"{root}/app/gone.html"]
        self.assertEqual(deploy_hub.obsolete_webui_assets(remote, {"assets/kept.js"}),
                         [f"{root}/app/assets/old.js", f"{root}/assets/old.js"])


if __name__ == "__main__":
    unittest.main()
