#!/usr/bin/env python3
"""Neither web UI sends the user to the Hub's root on purpose.

The Hub sends / to the new app (/app/) when it has it (payload/source/http_server.c), so a legacy
web UI page that loads "/" (a link, location = "/", a fetch of "/") would drop its user into the
new app, and the new app would leave its own folder. The legacy web UI names its page,
/index.html, and the new app its folder, /app/; both route by #hash. Checked in android-app/
(index.html and src/) and app/ui/ (index.html and src/, tests left out).
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
# a navigation, a link or a request whose target is the root: "/", "./", ".", maybe with a #route
# or a ?query
ROOT_TARGET = re.compile(
    r"""(?:location(?:\.href)?\s*=|location\.(?:assign|replace)\(|href\s*=|window\.open\(|"""
    r"""request\(|fetch\()\s*\\?(["'`])(?:\./?|/)(?:[#?][^"'`\\]*)?\\?\1""")
SOURCES = {"android-app": (".js", ".html"), "app/ui": (".ts", ".svelte", ".html")}


def root_targets(text):
    return [m.group(0) for m in ROOT_TARGET.finditer(text)]


def files(ui, suffixes):
    base = ROOT / ui
    yield base / "index.html"
    for path in sorted((base / "src").rglob("*")):
        if path.suffix in suffixes and ".test." not in path.name and "/test/" not in path.as_posix():
            yield path


def main():
    print("[-] Web UI links to the Hub's root")
    for sample in ("location.href = '/'", 'href="./"', "window.location.assign('/#devices')",
                   "this.request('/')", "fetch(`/?x=1`)", 'href=\\"/\\"'):
        assert root_targets(sample), "the check misses " + sample
    for sample in ("href=\"#devices\"", "this.request('/index.html')", "href=\"/app/\"",
                   "split('/')", "location.href = './index.html'"):
        assert not root_targets(sample), "the check flags " + sample
    found = [f"{path.relative_to(ROOT)}: {hit}" for ui, suffixes in SOURCES.items()
             for path in files(ui, suffixes) for hit in root_targets(path.read_text(errors="replace"))]
    for line in found:
        print("  FAIL " + line)
    if found:
        sys.exit(1)
    print("  PASS no page of the two web UIs targets /")


if __name__ == "__main__":
    main()
