#!/usr/bin/env python3
"""The host tools of remote plugins (docs/REMOTE_PLUGINS.md):

- tools/remote_plugin.py: pack (the package layout), put (a data file into an app's folder over
  USB: its name, and the remote shell command run here against a folder);
- remote/deploy_remote.py: the theme command of a USB deploy, run here against a folder (bundled
  themes are refreshed, removed or replaced ones kept);
- tools/remote_render/build_theme.py: a bundled theme's manifest.json reaches the built theme.
"""

from __future__ import annotations

import importlib.util
import io
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest

REPO = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools"))


def load(name: str, path: pathlib.Path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


rp = load("remote_plugin_under_test", REPO / "tools" / "remote_plugin.py")
deploy = load("deploy_remote_under_test", REPO / "remote" / "deploy_remote.py")


def sh(cmd: str, data: bytes = b"") -> subprocess.CompletedProcess:
    return subprocess.run(["sh", "-c", cmd], input=data, capture_output=True, timeout=60)


def tar_of(files: dict[str, str]) -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as tar:
        for name, text in files.items():
            raw = text.encode()
            info = tarfile.TarInfo(name)
            info.size = len(raw)
            tar.addfile(info, io.BytesIO(raw))
    return buf.getvalue()


class Pack(unittest.TestCase):
    def test_layout(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            d = pathlib.Path(tmp) / "game"
            (d / "bin").mkdir(parents=True)
            (d / "src").mkdir()
            (d / "manifest.json").write_text(json.dumps({"target": "remote", "type": "app", "id": "game"}))
            (d / "bin" / "game").write_bytes(b"\x7fELF" + b"\0" * 60)
            (d / "build.sh").write_text("#!/bin/sh\n")
            (d / "src" / "game.c").write_text("int main(void){return 0;}\n")
            (d / ".hidden").write_text("x")
            with tarfile.open(fileobj=io.BytesIO(rp.pack(d))) as tar:
                names = tar.getnames()
                self.assertEqual(names[0], "manifest.json", "manifest.json first")
                self.assertEqual(sorted(names), ["bin", "bin/game", "manifest.json"],
                                 "no source, script or hidden file")
                self.assertEqual(tar.getmember("bin/game").mode, 0o755)
                self.assertEqual(tar.getmember("manifest.json").uid, 0)

    def test_refused(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            d = pathlib.Path(tmp)
            with self.assertRaises(SystemExit):
                rp.pack(d)  # no manifest.json
            (d / "manifest.json").write_text(json.dumps({"target": "hub", "id": "x"}))
            with self.assertRaises(SystemExit):
                rp.pack(d)  # a Hub plugin
            (d / "manifest.json").write_text(json.dumps({"target": "remote", "id": "x"}))
            (d / "bin").mkdir()
            os.symlink("/etc/passwd", d / "bin" / "link")
            with self.assertRaises(SystemExit):
                rp.pack(d)  # a link


class Put(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.data = pathlib.Path(self.tmp.name)
        (self.data / "plugins" / "doom").mkdir(parents=True)
        (self.data / "plugins" / "doom" / "manifest.json").write_text("{}")

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def test_names(self) -> None:
        self.assertEqual(rp.data_file_name(pathlib.Path("/x/DOOM.WAD")), "DOOM.WAD")
        self.assertEqual(rp.data_file_name(pathlib.Path("freedoom-1_9.wad")), "freedoom-1_9.wad")
        for bad in (".hidden", "a b.wad", "x;rm.wad", "é.wad", "x" * 65):
            with self.subTest(name=bad), self.assertRaises(SystemExit):
                rp.data_file_name(pathlib.Path(bad))

    def test_copies_into_the_app_folder(self) -> None:
        payload = b"IWAD" + bytes(1000)
        res = sh(rp.put_command("doom", "DOOM.WAD", len(payload), str(self.data)), payload)
        self.assertEqual(res.returncode, 0, res.stderr)
        f = self.data / "plugin-data" / "doom" / "DOOM.WAD"
        self.assertEqual(f.read_bytes(), payload)
        self.assertEqual(f.stat().st_mode & 0o777, 0o644, "readable by the app's uid")
        self.assertEqual((f.parent.stat().st_mode & 0o777), 0o700)
        self.assertEqual([p.name for p in f.parent.iterdir()], ["DOOM.WAD"], "no part file left")

    def test_refusals(self) -> None:
        res = sh(rp.put_command("snake", "a.dat", 10, str(self.data)), b"0123456789")
        self.assertEqual(res.returncode, 3, "an app that is not installed")
        res = sh(rp.put_command("doom", "a.dat", 10**15, str(self.data)), b"")
        self.assertEqual(res.returncode, 4, "no room for it")
        self.assertIn(b"KB needed", res.stderr)
        res = sh(rp.put_command("doom", "a.dat", 50, str(self.data)), b"short")
        self.assertEqual(res.returncode, 5, "a cut transfer")
        d = self.data / "plugin-data" / "doom"
        self.assertFalse((d / "a.dat").exists())
        self.assertFalse((d / ".a.dat.part").exists(), "the part file is removed")


class DeployThemes(unittest.TestCase):
    def setUp(self) -> None:
        if not shutil.which("tar"):
            self.skipTest("no tar")
        self.tmp = tempfile.TemporaryDirectory()
        self.themes = pathlib.Path(self.tmp.name) / "themes"
        self.themes.mkdir()

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def sync(self, name: str, version: str) -> subprocess.CompletedProcess:
        manifest = json.dumps({"id": name, "version": version, "bundled": True})
        archive = tar_of({"manifest.json": manifest, "theme.json": "{}"})
        return sh(deploy.theme_sync_command(name, str(self.themes), "tar"), archive)

    def version(self, name: str) -> str:
        return json.loads((self.themes / name / "manifest.json").read_text())["version"]

    def test_new_and_bundled_themes_are_replaced(self) -> None:
        res = self.sync("aurora", "1.0.0")
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(self.version("aurora"), "1.0.0")
        res = self.sync("aurora", "1.0.1")
        self.assertNotIn(b"KEPT", res.stdout)
        self.assertEqual(self.version("aurora"), "1.0.1")
        self.assertFalse((self.themes / ".aurora.new").exists())

    def test_built_in_theme_without_manifest_is_replaced(self) -> None:
        (self.themes / "dark").mkdir()
        (self.themes / "dark" / "old.png").write_text("x")
        self.assertEqual(self.sync("dark", "2.0.0").returncode, 0)
        self.assertFalse((self.themes / "dark" / "old.png").exists())

    def test_package_and_removed_themes_are_kept(self) -> None:
        (self.themes / "dusk").mkdir()
        (self.themes / "dusk" / "manifest.json").write_text(json.dumps({"id": "dusk", "version": "3.0.0"}))
        res = self.sync("dusk", "1.0.1")
        self.assertIn(b"KEPT", res.stdout)
        self.assertEqual(self.version("dusk"), "3.0.0", "a theme from a package stays")
        (self.themes / ".tide.removed").write_text("")
        res = self.sync("tide", "1.0.1")
        self.assertIn(b"KEPT", res.stdout)
        self.assertFalse((self.themes / "tide").exists(), "a removed theme does not come back")


class BuildTheme(unittest.TestCase):
    def test_bundled_manifest_reaches_the_built_theme(self) -> None:
        for name in ("aurora", "dusk", "tide", "original-aurora", "original-dusk", "original-tide"):
            with self.subTest(theme=name):
                meta = json.loads((REPO / "remote" / "themes" / name / "manifest.json").read_text())
                self.assertEqual(meta["id"], name)
                self.assertIs(meta["bundled"], True)
                self.assertEqual(meta["target"], "remote")
                self.assertEqual(meta["type"], "theme")
        src = (REPO / "tools" / "remote_render" / "build_theme.py").read_text()
        self.assertIn('"manifest.json"', src, "build_theme.py copies manifest.json")


if __name__ == "__main__":
    unittest.main()
