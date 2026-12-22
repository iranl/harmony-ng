#!/usr/bin/env python3
"""Build the remote's theme packages from remote/themes/<name>/.

    python3 tools/remote_render/build_theme.py [NAME ...] [-o OUT] [--tar DIR]

Each theme directory holds theme.json (copied as it is) and sources.json, which names where
the theme's fonts and icons come from (sources in icon_sets.json, at pinned versions). The
package OUT/<name>/ is what the remote reads from /data/themes/<name>/:

  theme.json                  palette, fonts, layout, wallpaper
  fonts/<role>.faa            fonts converted by the host renderer ("font")
  icons/<keyword>_small.png   activity icons, 40 px (list); <keyword>.png 70 px (activity screen)
  controls/<command>.png      optional transport and navigation symbols (40 px)
  settings/<symbol>.png       optional row symbols (20 px)
  categories/<name>.png       optional full-colour Settings categories (28 px)
  stock/<path>                replacements for stock assets (status bar, menu and settings glyphs)
  LICENSES.md                 licences of the fonts and icon sets used

--tar DIR also writes each package as DIR/<name>.tar and the list of themes as DIR/index.json,
for the web UI's screen preview (tools/remote_render/web/remote_preview.js, loadTheme).

The fonts, icons and licence texts the themes use are kept in build/vendor/theme-sources/, one
file per URL (<host>/<path>, the URL carries the pinned version; build/vendor/README.md), so the
build never downloads: a CI build failed on a TLS handshake timeout with jsdelivr (2026-11-29).
A file that is not there stops the build, unless THEME_FETCH=1: then it is downloaded and
cached under build/tmp/remote-render/svg, keyed by its URL (a version change in icon_sets.json
fetches the new file), to be added to the vendor folder. Building every theme also removes
packages of themes that are no longer in remote/themes from the output folder.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import tarfile
import urllib.parse
import urllib.request
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
THEMES = os.path.join(REPO, "remote", "themes")
VENDOR = os.path.join(REPO, "build", "vendor", "theme-sources")

LIST_ICON, HERO_ICON = 40, 70  # remote_ui_activities.c, HERO_ICON in remote_ui_activity.c


def url_key(url):
    """A short name part that changes with the URL (and so with a pinned version)"""
    return hashlib.sha256(url.encode("utf-8")).hexdigest()[:16]


def vendored(url):
    """The copy of url in build/vendor/theme-sources (<host>/<path>), or None"""
    if "//" not in url:
        return None
    rel = url.split("//", 1)[1]
    path = os.path.normpath(os.path.join(VENDOR, rel))
    if not path.startswith(VENDOR + os.sep) or not os.path.isfile(path):
        return None
    return path


def fetch(url, cache):
    """The vendored copy of url; else, with THEME_FETCH=1, url downloaded to the cache path once.
    Returns (path, None) or (None, error)."""
    path = vendored(url)
    if path:
        return path, None
    if os.environ.get("THEME_FETCH") != "1":
        return None, ("not in build/vendor/theme-sources (THEME_FETCH=1 downloads it; then add it "
                      "there, see build/vendor/README.md)")
    if not os.path.exists(cache):
        os.makedirs(os.path.dirname(cache), exist_ok=True)
        try:
            data = urllib.request.urlopen(urllib.parse.quote(url, safe=":/@"), timeout=30).read()
        except Exception as e:  # noqa: BLE001 - report and continue with the other icons
            return None, str(e)
        with open(cache, "wb") as f:
            f.write(data)
    return cache, None


def solid_png(path, w, h, colour):
    """A w x h PNG of one colour (#RRGGBB)"""
    rgb = bytes.fromhex(colour.lstrip("#"))
    raw = b"".join(b"\x00" + rgb * w for _ in range(h))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


class Builder:
    def __init__(self, cfg, work, renderer):
        self.cfg, self.work, self.renderer = cfg, work, renderer
        self.used = set()

    def download(self, src_id, name):
        src = self.cfg["sources"][src_id]
        if "path" in src:  # drawn for the project, kept in the repository
            self.used.add(src_id)
            return os.path.join(REPO, src["path"].format(name=name)), src.get("pad", 0.0)
        url = src["url"].format(name=name)
        path, err = fetch(url, os.path.join(self.work, "svg", src_id, f"{url_key(url)}_{name.replace('/', '_')}"))
        if not path:
            raise SystemExit(f"[-] {url}: {err}")
        self.used.add(src_id)
        return path, src.get("pad", 0.0)

    def icon(self, src_id, name, size, colour, out):
        svg, pad = self.download(src_id, name)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        cmd = [self.renderer, "rasterize", "--svg", svg, "--size", str(size), "--pad", str(pad), "-o", out]
        if colour:
            cmd += ["--color", colour]
        subprocess.run(cmd, check=True)

    def licences(self, out):
        lines = ["# Licences", "", "This theme package contains files made from these works.", ""]
        by_url = {}
        for src_id in sorted(self.used):
            src = self.cfg["sources"][src_id]
            by_url.setdefault(src.get("licence_url") or src["licence_file"], (src.get("title", src_id), src["licence"]))
        for url, (title, licence) in by_url.items():
            if "//" not in url:
                text, err = os.path.join(REPO, url), None
            else:
                text, err = fetch(url, os.path.join(self.work, "svg", "licences", url.split("//", 1)[1].replace("/", "_")))
            if not text:
                raise SystemExit(f"[-] {url}: {err}")
            with open(text, encoding="utf-8") as src:
                lines += [f"## {title} ({licence})", "", src.read().strip(), ""]
        with open(out, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(lines))


def build(name, cfg, out_root, builder, themes=THEMES, packages=()):
    src_dir = os.path.join(themes, name)
    with open(os.path.join(src_dir, "sources.json"), encoding="utf-8") as src:
        sources = json.load(src)
    out = os.path.join(out_root, name)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    wallpaper = os.path.join(src_dir, "wallpaper.png")
    if os.path.isfile(wallpaper):
        shutil.copy(wallpaper, out)
    # A bundled theme's manifest.json ("bundled": true) makes it a plugin theme on the remote:
    # a package of the same id updates it, and it can be removed (docs/REMOTE_PLUGINS.md 2)
    manifest_json = os.path.join(src_dir, "manifest.json")
    if os.path.isfile(manifest_json):
        shutil.copy(manifest_json, out)
    builder.used = set()
    parent = sources.get("palette_of")
    if parent is None:
        shutil.copy(os.path.join(src_dir, "theme.json"), out)
    else:
        # A colour variant inherits layout, fonts, icons and stock glyphs from a full sibling.
        # Any wallpaper.png inside the variant's folder is kept above and preferred at runtime.
        if not isinstance(parent, str) or not re.fullmatch(r"[A-Za-z0-9_-]{1,31}", parent) or parent == name:
            raise SystemExit(f"[-] {name}: invalid palette_of")
        base = os.path.join(themes, parent)
        with open(os.path.join(base, "sources.json"), encoding="utf-8") as src:
            sources = json.load(src)
        if "palette_of" in sources:
            raise SystemExit(f"[-] {name}: palette_of must name a full theme")
        with open(os.path.join(base, "theme.json"), encoding="utf-8") as src:
            manifest = json.load(src)
        with open(os.path.join(src_dir, "theme.json"), encoding="utf-8") as src:
            variant = json.load(src)
        if set(variant) != {"name", "palette"}:
            raise SystemExit(f"[-] {name}: a palette can only set name and palette")
        manifest["name"] = variant["name"]
        manifest.setdefault("palette", {}).update(variant["palette"])
        if parent in packages:
            manifest["assets"] = parent
        with open(os.path.join(out, "theme.json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(manifest, f, indent=2)
            f.write("\n")
        if parent in packages:
            print(out)
            return
        # A single-package export must work without its parent installed.

    for role, f in sources.get("fonts", {}).items():
        ttf, _ = builder.download(f["source"], role)
        os.makedirs(os.path.join(out, "fonts"), exist_ok=True)
        subset = ["--chars", f["chars"]] if f.get("chars") else []
        subprocess.run([builder.renderer, "font", "--ttf", ttf, "--px", str(f["px"]), "--height", str(f["height"]),
                        "--baseline", str(f["baseline"]), *subset, "-o", os.path.join(out, "fonts", f"{role}.faa")], check=True)

    kw = sources.get("keywords")
    if kw:
        for keyword in cfg["keywords"]:
            own = cfg["generic"][kw["map"]].get(keyword)
            if own:
                src_id, icon = kw["set"], own
            else:  # a theme can draw a brand keyword from another source ("brands" in sources.json)
                src_id, icon = kw.get("brands", {}).get(keyword) or cfg["brands"][keyword]
            # "tint" colours each keyword with its own colour from icon_sets.json
            colour = cfg["tint"][keyword] if kw.get("color") == "tint" else kw.get("color")
            # A palette designed for a light surface can override individual marks.
            colour = kw.get("colors", {}).get(keyword, colour)
            for size, suffix in ((LIST_ICON, "_small"), (HERO_ICON, "")):
                builder.icon(src_id, icon, size, colour, os.path.join(out, "icons", f"{keyword}{suffix}.png"))

    glyphs = sources.get("glyphs", {})
    for path, (src_id, icon, size) in glyphs.get("icons", {}).items():
        builder.icon(src_id, icon, size, glyphs.get("color"), os.path.join(out, "stock", path))
    # The settings symbols are drawn at 20 px. Transport keys use a
    # 2x master for the larger, icon-only layout as well as the 20 px grid.
    for group, size in (("controls", 40), ("settings", 20), ("categories", 28)):
        if not glyphs.get(group):
            continue
        for svg in sorted(os.listdir(os.path.join(THEMES, "icons", group))):
            if svg.endswith(".svg"):
                stem = svg[:-4]
                # Category artwork carries its own colours and highlights.
                tint = None if group == "categories" else glyphs.get("color")
                builder.icon("custom", group + "/" + stem, size, tint,
                             os.path.join(out, group, stem + ".png"))
    for path, (w, h, colour) in sources.get("solid", {}).items():
        os.makedirs(os.path.dirname(os.path.join(out, "stock", path)), exist_ok=True)
        solid_png(os.path.join(out, "stock", path), w, h, colour)

    builder.licences(os.path.join(out, "LICENSES.md"))
    print(out)


def remove_stale_packages(out_root, names):
    """Remove packages of themes that are not built any more. compile_all.sh packs the whole
    output folder into the remote's update, so a theme deleted from remote/themes stayed in it."""
    if not os.path.isdir(out_root):
        return
    for old in os.listdir(out_root):
        if old not in names and os.path.isdir(os.path.join(out_root, old)):
            shutil.rmtree(os.path.join(out_root, old))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("names", nargs="*", help="themes to build (default: every theme in remote/themes)")
    ap.add_argument("--work", default=os.path.join(REPO, "build", "tmp", "remote-render"), help="build directory")
    ap.add_argument("-o", "--out", default=os.path.join(REPO, "build", "tmp", "remote-themes"))
    ap.add_argument("--tar", help="also write <name>.tar and index.json here")
    ap.add_argument("--themes", default=THEMES, help="directory of theme sources (default: remote/themes)")
    args = ap.parse_args()

    with open(os.path.join(HERE, "icon_sets.json"), encoding="utf-8") as src:
        cfg = json.load(src)
    renderer = os.path.join(args.work, "remote_render")
    if subprocess.run([os.path.join(HERE, "build.sh"), renderer], stdout=subprocess.DEVNULL).returncode != 0:
        raise SystemExit("[-] Cannot build the host renderer (needs a C compiler)")
    builder = Builder(cfg, args.work, renderer)
    names = args.names or sorted(d for d in os.listdir(args.themes) if os.path.isfile(os.path.join(args.themes, d, "sources.json")))
    if not args.names:
        remove_stale_packages(args.out, names)
    for name in names:
        build(name, cfg, args.out, builder, args.themes, names)
    if args.tar:
        os.makedirs(args.tar, exist_ok=True)
        index = [{"id": "classic", "name": "Classic"}]
        for name in names:
            with tarfile.open(os.path.join(args.tar, f"{name}.tar"), "w", format=tarfile.USTAR_FORMAT) as t:
                for entry in sorted(os.listdir(os.path.join(args.out, name))):
                    t.add(os.path.join(args.out, name, entry), arcname=entry)
            with open(os.path.join(args.out, name, "theme.json"), encoding="utf-8") as src:
                index.append({"id": name, "name": json.load(src).get("name", name)})
        with open(os.path.join(args.tar, "index.json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(index, f)


if __name__ == "__main__":
    main()
