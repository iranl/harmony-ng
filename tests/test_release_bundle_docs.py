#!/usr/bin/env python3
"""The release bundles: the packaging step of .github/workflows/release.yml runs here with fake
build outputs, then the archives are unpacked and checked.

- the Hub bundle has the tools its guide names, and they start from the unpacked bundle;
- each bundle has README.md, LICENSE and its guides;
- every relative link in those documents points to a file of the same bundle, every other link
  into the repository to a file at the packaged commit (scripts/pin_bundle_docs.py).
"""

from __future__ import annotations

import contextlib
import io
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import textwrap
import unittest
import zipfile
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "scripts"))
import pin_bundle_docs  # noqa: E402

VERSION = "9.8.7"
DOCS = {
    "hub": ("README.md", "LICENSE", "docs/FIRST_INSTALL_HUB.md"),
    "remote": ("README.md", "LICENSE", "docs/FIRST_INSTALL_REMOTE.md", "docs/FIRST_INSTALL_HUB.md",
               "docs/RNDIS_AND_NETWORK_SETUP.md"),
}


def packaging_step() -> str:
    """The shell script of the "Package Release Assets" step."""
    text = (REPO_DIR / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
    m = re.search(r"- name: Package Release Assets\n +run: \|\n((?: {10}.*\n|[ \t]*\n)+)", text)
    assert m, "release.yml has no Package Release Assets step"
    script = textwrap.dedent(re.sub(r"(?m)^[ \t]+$", "", m[1]))
    return script.replace("${{ needs.prepare-version.outputs.version }}", VERSION)


def packaged_commit() -> str:
    return subprocess.run(["git", "-C", str(REPO_DIR), "rev-parse", "HEAD"],
                          check=True, capture_output=True, text=True).stdout.strip()


class ReleaseBundles(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        top = pathlib.Path(tmp.name)
        work = top / "work"
        work.mkdir()
        for name in ("LICENSE", "README.md", "build", "docs", "drivers", "payload", "remote", "scripts", "tools"):
            (work / name).symlink_to(REPO_DIR / name)
        for name in ("hub-binaries/hub_daemon", "hub-binaries/hub_daemon.gz", "remote-binaries/remote_ui",
                     "remote-binaries/remote_ui.gz", "stock-tools/dropbearmulti_mips",
                     "kernel6-remote-images/harmony-remote.uImage"):
            path = work / "artifacts" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"fake")
        # "python" as on the runner; zip where the computer has none
        shims = top / "shims"
        shims.mkdir()
        (shims / "python").symlink_to(sys.executable)
        if not shutil.which("zip"):
            (shims / "zip").write_text(f'#!/bin/sh\nshift\nexec "{sys.executable}" -m zipfile -c "$1" *\n')
            (shims / "zip").chmod(0o755)
        # COPYFILE_DISABLE: no AppleDouble ._ files from the tar of macOS
        env = {**os.environ, "PATH": f"{shims}{os.pathsep}{os.environ['PATH']}", "COPYFILE_DISABLE": "1"}
        res = subprocess.run(["bash", "-eo", "pipefail", "-c", packaging_step()], cwd=work, env=env,
                             capture_output=True, text=True, timeout=300)
        if res.returncode:
            raise AssertionError(f"the packaging step failed ({res.returncode}):\n{res.stderr}")
        cls.bundle = {}
        cls.zipped = {}
        for kind in DOCS:
            name = work / "release_assets" / f"harmony-{kind}-v{VERSION}"
            cls.bundle[kind] = top / kind
            with tarfile.open(f"{name}.tar.gz") as tar:
                tar.extractall(top / kind, filter="data")
            with zipfile.ZipFile(f"{name}.zip") as z:
                cls.zipped[kind] = {n for n in z.namelist() if not n.endswith("/")}
        cls.installer = top / "installer"
        with tarfile.open(work / "installer-payload.tar") as tar:
            tar.extractall(cls.installer, filter="data")

    def test_documents_in_both_archives(self):
        for kind, names in DOCS.items():
            for name in names:
                with self.subTest(bundle=kind, file=name):
                    self.assertTrue((self.bundle[kind] / name).is_file())
                    self.assertIn(name, self.zipped[kind])

    def test_relative_links_stay_in_the_bundle(self):
        for kind, top in self.bundle.items():
            for doc in [top / "README.md", *(top / "docs").glob("*.md")]:
                text = doc.read_text(encoding="utf-8")
                for m in pin_bundle_docs.relative_links(text):
                    with self.subTest(bundle=kind, doc=doc.name, link=m["target"]):
                        self.assertTrue((doc.parent / m["target"].partition("#")[0]).exists())

    def test_pinned_links_name_files_of_the_release(self):
        # a page opens at blob/ or tree/, an image shows only from raw.githubusercontent.com
        commit = packaged_commit()
        page = re.compile(rf"https://github\.com/Harmony-NG/harmony-ng/(?:blob|tree)/{commit}/([^)\s\"'#]+)")
        image = re.compile(rf"https://raw\.githubusercontent\.com/Harmony-NG/harmony-ng/{commit}/([^)\s\"'#]+)")
        for kind, top in self.bundle.items():
            readme = (top / "README.md").read_text(encoding="utf-8")
            self.assertIn("docs/API.md", page.findall(readme))
            images = image.findall(readme)
            self.assertIn("docs/images/webapp_device.png", images)
            # srcset of the <picture> with the logo for a dark page
            self.assertIn("docs/images/logo_dark.png", images)
            for doc in [top / "README.md", *(top / "docs").glob("*.md")]:
                text = doc.read_text(encoding="utf-8")
                for path in page.findall(text) + image.findall(text):
                    with self.subTest(bundle=kind, doc=doc.name, path=path):
                        self.assertTrue((REPO_DIR / path).exists())

    def test_links_to_files_in_the_bundle_stay_relative(self):
        for doc, links in (("README.md", {"docs/FIRST_INSTALL_HUB.md"}),
                           ("docs/FIRST_INSTALL_HUB.md", {"../tools/root_hub_lan.py", "../tools/udev/60-harmony.rules"})):
            text = (self.bundle["hub"] / doc).read_text(encoding="utf-8")
            kept = {m["target"].partition("#")[0] for m in pin_bundle_docs.relative_links(text)}
            with self.subTest(doc=doc):
                self.assertLessEqual(links, kept)

    def test_a_missing_target_stops_the_step(self):
        """Under bash -e, as Actions runs it: the script fails, and nothing hides that."""
        calls = [line.strip() for line in packaging_step().splitlines() if "pin_bundle_docs.py" in line]
        self.assertEqual(calls, [f"python scripts/pin_bundle_docs.py staging_{kind}" for kind in DOCS])
        for link, want in (("docs/API.md", 0), ("docs/NO_SUCH.md", 1)):
            with self.subTest(link=link), tempfile.TemporaryDirectory() as tmp:
                (pathlib.Path(tmp) / "README.md").write_text(f"[a]({link})", encoding="utf-8")
                with mock.patch.object(sys, "argv", ["pin_bundle_docs.py", tmp]), \
                     contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(pin_bundle_docs.main(), want)
        with tempfile.TemporaryDirectory() as tmp:
            readme = pathlib.Path(tmp) / "README.md"
            readme.write_text("[a](docs/API.md)", encoding="utf-8")
            with mock.patch.object(sys, "argv", ["pin_bundle_docs.py", "--ref", "c0ffee", tmp]):
                self.assertEqual(pin_bundle_docs.main(), 0)
            self.assertEqual(readme.read_text(encoding="utf-8"),
                             "[a](https://github.com/Harmony-NG/harmony-ng/blob/c0ffee/docs/API.md)")
        with tempfile.TemporaryDirectory() as tmp:
            (pathlib.Path(tmp) / "README.md").write_text("[a](docs/API.md)", encoding="utf-8")
            err = io.StringIO()
            with mock.patch.object(sys, "argv", ["pin_bundle_docs.py", tmp]), \
                 mock.patch.object(pin_bundle_docs.subprocess, "run",
                                   side_effect=subprocess.CalledProcessError(128, ["git"])), \
                 contextlib.redirect_stderr(err):
                self.assertEqual(pin_bundle_docs.main(), 1)
            self.assertIn("--ref", err.getvalue())

    def test_installer_payload_is_both_bundles(self):
        """The portable installer's payload (scripts/package_installer.py): the Hub bundle at the
        top, the remote bundle in remote/, each as its own archive has it."""
        for kind, folder in (("hub", self.installer), ("remote", self.installer / "remote")):
            with self.subTest(bundle=kind):
                files = {p.relative_to(folder).as_posix() for p in folder.rglob("*") if p.is_file()}
                self.assertLessEqual(self.zipped[kind], files)
        for script in ("tools/install_hub.py", "remote/deploy_remote.py"):
            with self.subTest(script=script):
                res = subprocess.run([sys.executable, "-I", str(self.installer / script), "--help"],
                                     cwd=self.installer, capture_output=True, text=True, timeout=60)
                self.assertEqual(res.returncode, 0, res.stderr)

    def test_hub_tools_start_from_the_bundle(self):
        for tool in ("install_hub.py", "root_hub_usb.py", "root_hub_lan.py", "set_wifi_usb.py"):
            with self.subTest(tool=tool):
                self.assertIn(f"tools/{tool}", self.zipped["hub"])
                res = subprocess.run([sys.executable, "-I", str(self.bundle["hub"] / "tools" / tool), "--help"],
                                     cwd=self.bundle["hub"], capture_output=True, text=True, timeout=60)
                self.assertEqual(res.returncode, 0, res.stderr)


class PinLinks(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.staging = pathlib.Path(tmp.name)

    def pin(self, text):
        return pin_bundle_docs.pin(text, "docs", self.staging, "c0ffee")

    def test_anchor_and_title_kept(self):
        self.assertEqual(self.pin('[a](API.md#x "T")')[0],
                         '[a](https://github.com/Harmony-NG/harmony-ng/blob/c0ffee/docs/API.md#x "T")')

    def test_folder_and_parent(self):
        self.assertEqual(self.pin("[a](../tools/bin)")[0], "[a](https://github.com/Harmony-NG/harmony-ng/tree/c0ffee/tools/bin)")

    def test_code_and_external_links_untouched(self):
        for text in ("`[a](API.md)`", "```sh\n[a](API.md)\n```\n", "[a](https://example.com/API.md)", "[a](#here)"):
            with self.subTest(text=text):
                self.assertEqual(self.pin(text), (text, []))

    def test_unknown_target_is_reported(self):
        self.assertEqual(self.pin("[a](NO_SUCH.md) [b](../../outside.md)")[1], ["NO_SUCH.md", "../../outside.md"])

    def test_relative_reference_definition_is_reported(self):
        for text, want in (("[a][api]\n\n[api]: API.md\n", ["API.md"]),
                           ("> [api]: API.md\n", ["API.md"]),
                           ("    [api]: API.md\n", ["API.md"]),
                           ("[api]: https://example.com\n", []),
                           ("[^1]: a note\n", []), ("```\n[api]: API.md\n```\n", [])):
            with self.subTest(text=text):
                self.assertEqual(self.pin(text)[1], want)


if __name__ == "__main__":
    unittest.main(verbosity=2)
