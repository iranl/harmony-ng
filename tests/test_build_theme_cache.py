#!/usr/bin/env python3
"""tools/remote_render/build_theme.py: the themes build from the vendored files, with no network.

Every font, icon and licence text the themes in remote/themes use is in
build/vendor/theme-sources (a CI build failed on a TLS handshake timeout with jsdelivr), matches
its SHA-256 in SHA256SUMS, and is read from there without a download; a file that is not there
stops the build unless THEME_FETCH=1. The opt-in download cache follows the pinned version: it
was keyed by source id and icon name, so after a version bump in icon_sets.json a machine with a
cache kept building with the old files while a clean CI machine used the new ones. urlopen is
replaced (no network). Also: packages of themes that are no longer in remote/themes are removed
from the output folder when every theme is built.
"""

from __future__ import annotations

import hashlib
import importlib.util
import io
import json
import os
import pathlib
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent


def load_tool():
    spec = importlib.util.spec_from_file_location("build_theme", REPO_DIR / "tools" / "remote_render" / "build_theme.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class BuildThemeCache(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.work = pathlib.Path(self.tmp.name)
        self.mod = load_tool()
        self.fetched: list[str] = []

    def tearDown(self):
        self.tmp.cleanup()

    def fake_urlopen(self, url, timeout=30):
        self.fetched.append(url)
        return io.BytesIO(f"<svg><!-- {url} --></svg>".encode())

    def download(self, version: str) -> str:
        cfg = {"sources": {"set": {"url": f"https://cdn.example/icons@{version}/{{name}}.svg"}}}
        builder = self.mod.Builder(cfg, str(self.work), "unused")
        with mock.patch.object(self.mod.urllib.request, "urlopen", self.fake_urlopen), \
                mock.patch.dict(os.environ, {"THEME_FETCH": "1"}):
            path, _ = builder.download("set", "television")
        return pathlib.Path(path).read_text()

    def theme_urls(self) -> set[str]:
        """Every URL a build of the themes in remote/themes fetches (renderer not run)"""
        urls = set()

        def record(url, cache):
            urls.add(url)
            os.makedirs(os.path.dirname(cache), exist_ok=True)
            pathlib.Path(cache).write_text("x")
            return cache, None

        cfg = json.loads((REPO_DIR / "tools" / "remote_render" / "icon_sets.json").read_text(encoding="utf-8"))
        builder = self.mod.Builder(cfg, str(self.work), "unused")
        themes = REPO_DIR / "remote" / "themes"
        with mock.patch.object(self.mod, "fetch", record), mock.patch.object(self.mod.subprocess, "run"):
            for d in sorted(themes.iterdir()):
                if (d / "sources.json").is_file():
                    self.mod.build(d.name, cfg, str(self.work / "out"), builder, str(themes))
        return urls

    def test_every_theme_file_is_vendored_and_matches(self):
        vendor = REPO_DIR / "build" / "vendor" / "theme-sources"
        listed = {}
        for line in (vendor / "SHA256SUMS").read_text(encoding="utf-8").splitlines():
            digest, rel = line.split("  ", 1)
            listed[rel] = digest
        for rel, digest in listed.items():
            self.assertEqual(hashlib.sha256((vendor / rel).read_bytes()).hexdigest(), digest, f"{rel} changed")
        present = {p.relative_to(vendor).as_posix() for p in vendor.rglob("*") if p.is_file()} - {"SHA256SUMS"}
        self.assertEqual(present, set(listed), "files in the vendor folder and SHA256SUMS differ")
        needed = {u.split("//", 1)[1] for u in self.theme_urls()}
        self.assertEqual(sorted(needed - present), [], "files the themes need that are not vendored")
        self.assertEqual(sorted(present - needed), [], "vendored files no theme uses")

    def test_palette_variants_share_artwork_but_export_standalone(self):
        cfg = json.loads((REPO_DIR / "tools" / "remote_render" / "icon_sets.json").read_text(encoding="utf-8"))
        builder = self.mod.Builder(cfg, str(self.work), "unused")
        themes = REPO_DIR / "remote" / "themes"
        out = self.work / "out"
        base = json.loads((themes / "original" / "theme.json").read_text(encoding="utf-8"))
        for name in ("original-aurora", "original-dusk", "original-tide"):
            with self.subTest(theme=name), mock.patch.object(self.mod.subprocess, "run") as run:
                variant = json.loads((themes / name / "theme.json").read_text(encoding="utf-8"))
                self.mod.build(name, cfg, str(out), builder, str(themes), packages=[name, "original"])
                run.assert_not_called()
                pkg = out / name
                self.assertEqual(sorted(p.name for p in pkg.iterdir()), ["theme.json", "wallpaper.png"])
                self.assertEqual((pkg / "wallpaper.png").read_bytes(), (themes / name / "wallpaper.png").read_bytes())
                shared = json.loads((pkg / "theme.json").read_text(encoding="utf-8"))
                self.assertEqual(shared.pop("assets"), "original")
                self.assertEqual(shared["name"], variant["name"])
                for key in ("layout", "navigation", "rows", "keypad", "wallpaper"):
                    self.assertEqual(shared[key], base[key], key)
                expected_palette = dict(base["palette"], **variant["palette"])
                self.assertEqual(shared["palette"], expected_palette)

                self.mod.build(name, cfg, str(out), builder, str(themes), packages=[name])
                standalone = json.loads((pkg / "theme.json").read_text(encoding="utf-8"))
                self.assertNotIn("assets", standalone)
                self.assertEqual(standalone, shared)
                self.assertTrue((pkg / "LICENSES.md").is_file())
                self.assertEqual((pkg / "wallpaper.png").read_bytes(), (themes / name / "wallpaper.png").read_bytes())
                run.assert_called()
                out_paths = {pathlib.Path(c.args[0][c.args[0].index("-o") + 1]) for c in run.call_args_list}
                self.assertTrue(any(p.is_relative_to(pkg / "icons") for p in out_paths))
                self.assertTrue(any(p.is_relative_to(pkg / "stock") for p in out_paths))

    def test_palette_source_is_a_single_sibling(self):
        themes = self.work / "src"
        for name in ("a", "b"):
            (themes / name).mkdir(parents=True)
        (themes / "b" / "sources.json").write_text('{"palette_of": "a"}', encoding="utf-8")
        for source in ("a", "b", "../b", "/b", "b\\c", "", "b" * 32):
            with self.subTest(parent=source), self.assertRaisesRegex(SystemExit, "palette_of"):
                (themes / "a" / "sources.json").write_text(json.dumps({"palette_of": source}), encoding="utf-8")
                self.mod.build("a", {}, str(self.work / "out"), mock.Mock(), str(themes))

    def test_vendored_file_used_without_network(self):
        with mock.patch.object(self.mod.urllib.request, "urlopen", self.fake_urlopen), \
                mock.patch.dict(os.environ, {"THEME_FETCH": "1"}):
            url = "https://cdn.jsdelivr.net/npm/@phosphor-icons/core@2.1.1/assets/duotone/speaker-hifi-duotone.svg"
            path, err = self.mod.fetch(url, str(self.work / "cache" / "x"))
        self.assertIsNone(err)
        self.assertTrue(path.startswith(str(REPO_DIR / "build" / "vendor" / "theme-sources")), path)
        self.assertEqual(self.fetched, [], "a vendored file was downloaded")

    def test_missing_file_not_downloaded_without_theme_fetch(self):
        env = {k: v for k, v in os.environ.items() if k != "THEME_FETCH"}
        with mock.patch.object(self.mod.urllib.request, "urlopen", self.fake_urlopen), \
                mock.patch.dict(os.environ, env, clear=True):
            path, err = self.mod.fetch("https://cdn.example/icons@9.9.9/none.svg", str(self.work / "cache" / "y"))
        self.assertIsNone(path)
        self.assertIn("THEME_FETCH=1", err)
        self.assertEqual(self.fetched, [])

    def test_version_bump_fetches_the_new_file(self):
        self.assertIn("icons@2.1.1", self.download("2.1.1"))
        self.assertIn("icons@2.2.0", self.download("2.2.0"), "the old version's file was used after the bump")
        self.assertEqual(len(self.fetched), 2)
        self.download("2.2.0")
        self.assertEqual(len(self.fetched), 2, "a cached file was downloaded again")

    def test_removed_theme_leaves_the_output(self):
        out = self.work / "out"
        for name in ("dark", "gone"):
            (out / name).mkdir(parents=True)
        self.mod.remove_stale_packages(str(out), ["dark"])
        self.assertEqual(sorted(p.name for p in out.iterdir()), ["dark"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
