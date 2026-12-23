#!/usr/bin/env python3
"""scripts/package_installer.py: the portable installer archives, with a fake Python archive and a
fake app (no download, no build).

- the pinned Python archive is refused when its SHA-256 differs;
- python/ loses what TRIM names and keeps the interpreter, its links and its licence;
- the payload and python/ sit beside the app, or in the macOS app's Contents/Resources/harmony-ng;
- an archive unpacks to one folder with modes and links kept, and check starts both scripts with
  the bundled Python.
"""

from __future__ import annotations

import contextlib
import dataclasses
import fnmatch
import hashlib
import io
import os
import pathlib
import shutil
import stat
import sys
import tarfile
import tempfile
import unittest
import urllib.error
import zipfile
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "scripts"))
import package_installer as pi  # noqa: E402

LINUX = pi.TARGETS["linux-x64"]
WINDOWS = pi.TARGETS["windows-x64"]
MACOS = pi.TARGETS["macos-arm64"]

# python-build-standalone's layouts, with one file of each kind TRIM removes or keeps
UNIX_PYTHON = {
    "python/bin/python3.13": "#!/bin/sh\n", "python/bin/pip3": "", "python/bin/idle3.13": "",
    "python/bin/python3.13-config": "", "python/include/python3.13/Python.h": "", "python/share/man/python3.1": "",
    "python/lib/libpython3.13.so": "", "python/lib/libtcl9.0.so": "", "python/lib/tcl9.0/init.tcl": "",
    "python/lib/python3.13/os.py": "", "python/lib/python3.13/LICENSE.txt": "PSF",
    "python/lib/python3.13/json/__init__.py": "", "python/lib/python3.13/idlelib/idle.py": "",
    "python/lib/python3.13/tkinter/__init__.py": "", "python/lib/python3.13/test/test_os.py": "",
    "python/lib/python3.13/ensurepip/__init__.py": "", "python/lib/python3.13/site-packages/pip/__init__.py": "",
    "python/lib/python3.13/site-packages/README.txt": "",
    "python/lib/python3.13/config-3.13-x86_64-linux-gnu/libpython3.13.a": "",
    "python/lib/python3.13/lib-dynload/_ssl.so": "", "python/lib/python3.13/lib-dynload/_tkinter.so": "",
}
UNIX_LINKS = {"python/bin/python3": "python3.13", "python/bin/pip": "pip3"}
WINDOWS_PYTHON = {
    "python/python.exe": "", "python/python313.dll": "", "python/LICENSE.txt": "PSF", "python/Lib/os.py": "",
    "python/Lib/threading.py": "", "python/Lib/tkinter/__init__.py": "",
    "python/Lib/site-packages/pip/__init__.py": "", "python/DLLs/_ssl.pyd": "",
    "python/DLLs/tk86t.dll": "", "python/DLLs/_testcapi.pyd": "", "python/Scripts/pip.exe": "",
    "python/tcl/tcl8.6/init.tcl": "", "python/libs/python313.lib": "", "python/include/Python.h": "",
}


def fake_python_archive(folder: pathlib.Path, files: dict[str, str], links: dict[str, str]) -> pathlib.Path:
    path = folder / "python.tar.gz"
    with tarfile.open(path, "w:gz") as tar:
        for name, text in files.items():
            info = tarfile.TarInfo(name)
            data = text.encode()
            info.size, info.mode = len(data), 0o755 if "/bin/" in name else 0o644
            tar.addfile(info, io.BytesIO(data))
        for name, target in links.items():
            info = tarfile.TarInfo(name)
            info.type, info.linkname = tarfile.SYMTYPE, target
            tar.addfile(info)
    return path


def files_under(folder: pathlib.Path) -> set[str]:
    return {p.relative_to(folder).as_posix() for p in folder.rglob("*") if not p.is_dir()}


class Case(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = pathlib.Path(tmp.name)
        self.payload = self.tmp / "payload"
        for name in ("tools/install_hub.py", "tools/diagnose.py", "remote/tools/install_remote.py",
                     "remote/deploy_remote.py"):
            (self.payload / name).parent.mkdir(parents=True, exist_ok=True)
            (self.payload / name).write_text(f"import sys\nprint('usage: {name}')\n", encoding="utf-8")
        # backup_folder() as the tools have it: in the archive unless FAKE_BACKUPS names another folder
        backups = ("import os, pathlib\n"
                   "def backup_folder():\n"
                   "    return os.environ.get('FAKE_BACKUPS') or pathlib.Path(__file__).parent / 'backups'\n")
        for name in ("tools/root_hub_usb.py", "remote/tools/setup_remote.py"):
            (self.payload / name).parent.mkdir(parents=True, exist_ok=True)
            (self.payload / name).write_text(backups, encoding="utf-8")
        (self.payload / "tools" / "udev").mkdir()
        (self.payload / "tools" / "udev" / "60-harmony.rules").write_text("SUBSYSTEM==\"usb\"\n", encoding="utf-8")
        (self.payload / "bin").mkdir()
        (self.payload / "bin" / "hub_daemon").write_bytes(b"mips")
        self.out = self.tmp / "out"
        self.out.mkdir()

    def app(self, target: pi.Target) -> pathlib.Path:
        if target.macos:
            app = self.tmp / "build" / "Harmony-NG Installer.app"
            (app / "Contents" / "MacOS").mkdir(parents=True)
            (app / "Contents" / "MacOS" / "hng-installer").write_bytes(b"app")
            return app
        app = self.tmp / "build" / ("hng-installer.exe" if target.windows else "Harmony-NG Installer_4.0.0_amd64.AppImage")
        app.parent.mkdir(parents=True, exist_ok=True)
        app.write_bytes(b"app")
        app.chmod(0o755)
        return app

    def stage(self, target: pi.Target, files=UNIX_PYTHON, links=UNIX_LINKS) -> pathlib.Path:
        archive = fake_python_archive(self.tmp, files, links)
        return pi.stage(target, "v9.8.7", self.app(target), self.payload, archive, self.out)


class PinnedPython(Case):
    def test_every_target_is_pinned(self):
        for name, target in pi.TARGETS.items():
            with self.subTest(target=name):
                self.assertEqual(target.name, name)
                self.assertRegex(target.python_sha256, r"^[0-9a-f]{64}$")
                url = pi.python_download(target).url
                self.assertTrue(url.startswith("https://github.com/astral-sh/python-build-standalone/releases/download/"))
                self.assertIn(f"-{target.triple}-install_only_stripped.tar.gz", url)

    def test_an_archive_with_another_digest_is_refused(self):
        path = self.tmp / "python.tar.gz"
        path.write_bytes(b"not the pinned archive")
        with self.assertRaises(SystemExit) as cm:
            pi.verify(path, LINUX.python_sha256)
        self.assertIn("SHA-256", str(cm.exception))
        pi.verify(path, pi.sha256(path))

    def test_a_cached_archive_is_checked_too(self):
        cache = self.tmp / "cache"
        cache.mkdir()
        download = pi.python_download(LINUX)
        self.assertEqual(download.file_name, f"cpython-{pi.PYTHON_VERSION}+{pi.PYTHON_RELEASE}-{LINUX.triple}"
                                             "-install_only_stripped.tar.gz")
        (cache / download.file_name).write_bytes(b"tampered")
        with self.assertRaises(SystemExit):
            pi.fetch(download, cache)


class Fetch(Case):
    """A download cut by the network is tried again; a refusal by the server is not"""

    def fetch(self, answers: list) -> tuple[list[float], pathlib.Path | BaseException]:
        """fetch() against urlopen answering each try with the next of answers (an exception, or the
        bytes it sends); the pauses it made, and what it returned or raised"""
        pauses = []
        download = pi.Download("https://example.invalid/a.tar.gz", hashlib.sha256(b"the archive").hexdigest())

        def urlopen(url, timeout):
            answer = answers.pop(0)
            if isinstance(answer, BaseException):
                raise answer
            return io.BytesIO(answer)

        with mock.patch.object(pi.urllib.request, "urlopen", urlopen), \
                mock.patch.object(pi.time, "sleep", pauses.append), contextlib.redirect_stderr(io.StringIO()):
            try:
                return pauses, pi.fetch(download, self.tmp / "cache")
            except BaseException as e:   # noqa: BLE001 - what it raised is checked
                return pauses, e

    def test_a_refused_connection_is_tried_again(self):
        pauses, got = self.fetch([urllib.error.URLError(ConnectionRefusedError(10061, "refused")),
                                  TimeoutError("timed out"), b"the archive"])
        self.assertEqual(pauses, [pi.FETCH_PAUSE, 2 * pi.FETCH_PAUSE])
        self.assertEqual(got.read_bytes(), b"the archive")

    def test_a_server_error_is_tried_again_up_to_the_limit(self):
        errors = [urllib.error.HTTPError("u", 502, "Bad Gateway", {}, None) for _ in range(pi.FETCH_TRIES)]
        pauses, got = self.fetch(errors)
        self.assertEqual(len(pauses), pi.FETCH_TRIES - 1)
        self.assertIsInstance(got, urllib.error.HTTPError)
        self.assertFalse((self.tmp / "cache" / "a.tar.gz").exists())

    def test_a_missing_file_stops_at_once(self):
        pauses, got = self.fetch([urllib.error.HTTPError("u", 404, "Not Found", {}, None), b"never asked"])
        self.assertEqual(pauses, [])
        self.assertEqual(getattr(got, "code", None), 404)


class Layout(Case):
    def test_unix_python_is_trimmed(self):
        top = self.stage(LINUX)
        kept = files_under(top / "python")
        self.assertEqual(kept, {
            "bin/python3.13", "bin/python3", "lib/libpython3.13.so", "lib/python3.13/os.py",
            "lib/python3.13/LICENSE.txt", "lib/python3.13/json/__init__.py", "lib/python3.13/site-packages/README.txt",
            "lib/python3.13/lib-dynload/_ssl.so", "SOURCE.txt",
        })
        self.assertTrue((top / "python" / "bin" / "python3").is_symlink())
        self.assertTrue(os.access(top / "python" / "bin" / "python3.13", os.X_OK))
        note = (top / "python" / "SOURCE.txt").read_text(encoding="utf-8")
        self.assertIn(pi.python_download(LINUX).url, note)
        self.assertIn(pi.PYTHON_VERSION, note)

    def test_windows_python_is_trimmed(self):
        top = self.stage(WINDOWS, WINDOWS_PYTHON, {})
        self.assertEqual(files_under(top / "python"), {
            "python.exe", "python313.dll", "LICENSE.txt", "Lib/os.py", "Lib/threading.py", "DLLs/_ssl.pyd", "SOURCE.txt",
        })

    def test_trim_keeps_the_same_files_without_case(self):
        """Windows' file system ignores case: no pattern may take a kept file there either."""
        for files in (UNIX_PYTHON, WINDOWS_PYTHON):
            top = self.stage(LINUX if files is UNIX_PYTHON else WINDOWS, files, {})
            for kept in files_under(top / "python") - {"SOURCE.txt"}:
                for pattern in pi.TRIM:
                    with self.subTest(kept=kept, pattern=pattern):
                        self.assertFalse(fnmatch.fnmatch(kept.lower(), pattern.lower())
                                         or any(fnmatch.fnmatch(part.lower(), pattern.lower())
                                                for part in map(str, pathlib.PurePosixPath(kept).parents)))
            self.out = self.tmp / "out2"

    def test_payload_and_python_beside_the_app(self):
        for target, files, links in ((LINUX, UNIX_PYTHON, UNIX_LINKS), (WINDOWS, WINDOWS_PYTHON, {})):
            with self.subTest(target=target.name):
                top = self.stage(target, files, links)
                self.assertEqual(top.name, f"harmony-ng-installer-v9.8.7-{target.name}")
                names = files_under(top)
                self.assertLessEqual({target.app_name, "tools/install_hub.py", "remote/deploy_remote.py",
                                      "bin/hub_daemon", "python/SOURCE.txt"}, names)
                self.assertTrue(pi.bundled_python(top, target).is_file())
                for root in (top, top / "remote"):
                    self.assertIn("~/.local/state/harmony-ng/backups",
                                  (root / pi.PORTABLE_MARKER).read_text(encoding="utf-8"))

    def test_macos_bundle_inside_the_app(self):
        top = self.stage(MACOS)
        self.assertEqual({p.name for p in top.iterdir()}, {"Harmony-NG Installer.app"})
        bundle = top / "Harmony-NG Installer.app" / "Contents" / "Resources" / "harmony-ng"
        self.assertEqual(pi.bundle_dir(top, MACOS, top / "Harmony-NG Installer.app"), bundle)
        self.assertLessEqual({"tools/install_hub.py", "remote/deploy_remote.py", "python/bin/python3",
                              "PORTABLE", "remote/PORTABLE"}, files_under(bundle))
        self.assertTrue((top / "Harmony-NG Installer.app" / "Contents" / "MacOS" / "hng-installer").is_file())

    def test_refuses_what_is_not_a_bundle(self):
        (self.payload / "tools" / "install_hub.py").unlink()
        with self.assertRaises(SystemExit) as cm:
            self.stage(LINUX)
        self.assertIn("install_hub.py", str(cm.exception))

    def test_refuses_a_wrong_app(self):
        archive = fake_python_archive(self.tmp, UNIX_PYTHON, {})
        with self.assertRaises(SystemExit):
            pi.stage(MACOS, "v1", self.tmp / "missing.app", self.payload, archive, self.out)
        with self.assertRaises(SystemExit):
            pi.stage(LINUX, "v1", self.tmp / "missing.AppImage", self.payload, archive, self.out)

    def test_refuses_to_stage_over_a_folder(self):
        self.stage(LINUX)
        with self.assertRaises(SystemExit):
            pi.stage(LINUX, "v9.8.7", self.tmp / "build" / "Harmony-NG Installer_4.0.0_amd64.AppImage",
                     self.payload, fake_python_archive(self.tmp, UNIX_PYTHON, {}), self.out)


@unittest.skipIf(os.name == "nt", "a POSIX Python stands in for the bundled one")
class PackAndCheck(Case):
    def setUp(self):
        super().setUp()
        patch = mock.patch.dict(pi.COMPONENTS, {name: () for name in pi.TARGETS})
        patch.start()
        self.addCleanup(patch.stop)

    def bundle_with_real_python(self, target: pi.Target) -> pathlib.Path:
        """A staged folder whose python/bin/python3 starts the Python running the tests (a link
        outside the archive would not unpack)."""
        top = self.stage(target, {"python/lib/python3.13/LICENSE.txt": "PSF"}, {})
        python = pi.bundled_python(pi.bundle_dir(top, target, next(top.iterdir())), target)
        python.parent.mkdir(parents=True)
        python.write_text(f'#!/bin/sh\nexec "{sys.executable}" "$@"\n', encoding="utf-8")
        python.chmod(0o755)
        return top

    def test_tar_keeps_modes_and_links(self):
        top = self.stage(LINUX)
        archive = pi.pack(top, LINUX)
        self.assertEqual(archive.name, "harmony-ng-installer-v9.8.7-linux-x64.tar.gz")
        unpacked = pi.unpack(archive, LINUX, self.tmp / "unpacked")
        self.assertEqual(unpacked.name, top.name)
        self.assertTrue(stat.S_IMODE((unpacked / LINUX.app_name).stat().st_mode) & 0o100)
        self.assertEqual(os.readlink(unpacked / "python" / "bin" / "python3"), "python3.13")

    def test_windows_zip_holds_one_folder(self):
        top = self.stage(WINDOWS, WINDOWS_PYTHON, {})
        archive = pi.pack(top, WINDOWS)
        unpacked = pi.unpack(archive, WINDOWS, self.tmp / "unpacked")
        self.assertEqual(files_under(unpacked), files_under(top))

    def test_unpack_refuses_loose_files(self):
        archive = self.tmp / "loose.tar.gz"
        with tarfile.open(archive, "w:gz") as tar:
            tar.add(self.payload / "bin" / "hub_daemon", "hub_daemon")
        with self.assertRaises(SystemExit):
            pi.unpack(archive, LINUX, self.tmp / "unpacked")

    def test_check_starts_the_scripts(self):
        archive = pi.pack(self.bundle_with_real_python(LINUX), LINUX)
        home = self.tmp / "home" / ".local" / "state" / "harmony-ng" / "backups"
        with mock.patch.dict(os.environ, {"FAKE_BACKUPS": str(home)}), \
             contextlib.redirect_stdout(io.StringIO()) as out:
            pi.check(archive, LINUX)
        self.assertIn("remote/deploy_remote.py starts with python/bin/python3", out.getvalue())
        self.assertIn("remote/tools/install_remote.py starts with python/bin/python3", out.getvalue())
        self.assertIn("tools/diagnose.py starts with python/bin/python3", out.getvalue())

    def test_check_starts_the_remote_installer_of_the_repository_layout(self):
        """A pull request packs the repository: install_remote.py is in tools/, beside install_hub.py"""
        (self.payload / "remote" / "tools" / "install_remote.py").rename(self.payload / "tools" / "install_remote.py")
        archive = pi.pack(self.bundle_with_real_python(LINUX), LINUX)
        home = self.tmp / "home" / ".local" / "state" / "harmony-ng" / "backups"
        with mock.patch.dict(os.environ, {"FAKE_BACKUPS": str(home)}), \
             contextlib.redirect_stdout(io.StringIO()) as out:
            pi.check(archive, LINUX)
        self.assertIn("tools/install_remote.py starts with python/bin/python3", out.getvalue())
        self.assertNotIn("remote/tools/install_remote.py", out.getvalue())
        self.assertIn(f"remote/tools/setup_remote.py keeps its backups in {home}", out.getvalue())

    def test_check_fails_when_backups_stay_in_the_archive(self):
        archive = pi.pack(self.bundle_with_real_python(LINUX), LINUX)
        with self.assertRaises(SystemExit) as cm, contextlib.redirect_stdout(io.StringIO()):
            pi.check(archive, LINUX)
        self.assertIn("tools/root_hub_usb.py keeps its backups in the archive", str(cm.exception))

    def test_check_needs_a_hub_and_a_remote_tool(self):
        (self.payload / "remote" / "tools" / "setup_remote.py").unlink()
        archive = pi.pack(self.bundle_with_real_python(LINUX), LINUX)
        with self.assertRaises(SystemExit) as cm, contextlib.redirect_stdout(io.StringIO()):
            pi.check(archive, LINUX)
        self.assertIn("expected a Hub and a remote tool", str(cm.exception))

    def test_check_fails_without_the_diagnostics(self):
        (self.payload / "tools" / "diagnose.py").unlink()
        archive = pi.pack(self.bundle_with_real_python(LINUX), LINUX)
        with self.assertRaises(SystemExit) as cm, contextlib.redirect_stdout(io.StringIO()):
            pi.check(archive, LINUX)
        self.assertIn("tools/diagnose.py", str(cm.exception))

    def test_check_fails_when_a_script_does_not_start(self):
        (self.payload / "remote" / "deploy_remote.py").write_text("raise SystemExit(2)\n", encoding="utf-8")
        archive = pi.pack(self.bundle_with_real_python(LINUX), LINUX)
        with self.assertRaises(SystemExit) as cm, contextlib.redirect_stdout(io.StringIO()):
            pi.check(archive, LINUX)
        self.assertIn("remote/deploy_remote.py", str(cm.exception))

    def test_check_fails_when_a_module_is_missing(self):
        archive = pi.pack(self.bundle_with_real_python(LINUX), LINUX)
        with mock.patch.object(pi, "LATE_IMPORTS", "import ssl, no_such_module"), \
             self.assertRaises(SystemExit) as cm, contextlib.redirect_stdout(io.StringIO()):
            pi.check(archive, LINUX)
        self.assertIn("no_such_module", str(cm.exception))

    @unittest.skipUnless(sys.platform == "darwin", "ditto and codesign are macOS tools")
    def test_macos_zip_and_check(self):
        archive = pi.pack(self.bundle_with_real_python(MACOS), MACOS)
        self.assertEqual(archive.name, "harmony-ng-installer-v9.8.7-macos-arm64.zip")
        with mock.patch.dict(os.environ, {"FAKE_BACKUPS": str(self.tmp / "backups")}), \
             contextlib.redirect_stdout(io.StringIO()) as out:
            pi.check(archive, MACOS)
        self.assertIn("Contents/Resources/harmony-ng/python/bin/python3", out.getvalue())


class Components(Case):
    def fake(self, kind: str, probe_output: str = "Formats: SquashFS") -> tuple[pi.Component, pathlib.Path]:
        """A component whose download holds a program printing probe_output and a licence."""
        program = f"#!/bin/sh\necho '{probe_output}'\n"
        archive = self.tmp / f"tool.{kind}"
        if kind == "zip":
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr("Tool/tool", program)
                z.writestr("Tool/LICENSE.txt", "licence")
        else:
            with tarfile.open(archive, "w:xz") as tar:
                for name, text, mode in (("Tool/tool", program, 0o755), ("Tool/LICENSE.txt", "licence", 0o644)):
                    info = tarfile.TarInfo(name)
                    info.size, info.mode = len(text), mode
                    tar.addfile(info, io.BytesIO(text.encode()))
        component = pi.Component("tool", "Tool 1.0", "MIT (LICENSE.txt)",
                                 pi.Download(f"https://example.invalid/{archive.name}", pi.sha256(archive)),
                                 (("Tool/tool", "tool"), ("Tool/LICENSE.txt", "LICENSE.txt")),
                                 ("tool", "-V"), "SquashFS", "for the test")
        return component, archive

    def test_every_component_is_pinned_with_its_licence(self):
        for name in pi.TARGETS:
            with self.subTest(target=name):
                folders = [c.folder for c in pi.COMPONENTS[name]]
                self.assertEqual(folders, ["7zip", "openssh"] if name == "windows-x64" else ["7zip"])
                for component in (*pi.COMPONENTS[name], *(c.via for c in pi.COMPONENTS[name] if c.via)):
                    download = component.download if isinstance(component, pi.Component) else component
                    self.assertRegex(download.sha256, r"^[0-9a-f]{64}$")
                    self.assertTrue(download.url.startswith("https://github.com/"))
                for component in pi.COMPONENTS[name]:
                    self.assertTrue(any("licen" in kept.lower() for _, kept in component.files), component.title)
                    self.assertIn(component.probe[0], [kept for _, kept in component.files])

    def test_the_bundled_7z_is_where_the_tools_look(self):
        """tools/harmony_firmware.py's BUNDLED_7Z, for each system."""
        for name, target in pi.TARGETS.items():
            with self.subTest(target=name):
                seven = next(c for c in pi.COMPONENTS[name] if c.folder == "7zip")
                self.assertIn("7z.exe" if target.windows else "7zz", [kept for _, kept in seven.files])

    def test_unpacks_the_files_with_modes_and_a_source_note(self):
        for kind in ("tar.xz", "zip"):
            with self.subTest(kind=kind):
                component, archive = self.fake(kind)
                bundle = self.tmp / f"bundle-{kind}"
                bundle.mkdir()
                folder = pi.unpack_component(component, archive, None, bundle)
                self.assertEqual(files_under(folder), {"tool", "LICENSE.txt", "SOURCE.txt"})
                note = (folder / "SOURCE.txt").read_text(encoding="utf-8")
                for part in ("Tool 1.0", component.download.url, component.download.sha256, "MIT (LICENSE.txt)"):
                    self.assertIn(part, note)
                if kind == "tar.xz":
                    self.assertTrue(os.access(folder / "tool", os.X_OK))

    def test_a_missing_file_stops_the_build(self):
        component, archive = self.fake("zip")
        broken = dataclasses.replace(component, files=(("Tool/nothing", "nothing"),))
        with self.assertRaises(FileNotFoundError):
            pi.unpack_component(broken, archive, None, self.tmp)

    def test_stage_adds_the_components(self):
        component, archive = self.fake("tar.xz")
        top = pi.stage(LINUX, "v1", self.app(LINUX), self.payload, fake_python_archive(self.tmp, UNIX_PYTHON, {}),
                       self.out, ((component, archive, None),))
        self.assertTrue((top / "tool" / "tool").is_file())

    @unittest.skipIf(os.name == "nt", "the fake program is a shell script")
    def test_check_runs_each_component(self):
        component, archive = self.fake("tar.xz")
        pi.unpack_component(component, archive, None, self.tmp)
        with mock.patch.dict(pi.COMPONENTS, {"linux-x64": (component,)}), \
             contextlib.redirect_stdout(io.StringIO()) as out:
            pi.check_components(LINUX, self.tmp)
        self.assertIn("Tool 1.0 runs from tool/", out.getvalue())
        (self.tmp / "tool" / "tool").write_text("#!/bin/sh\necho 'no such format'\n", encoding="utf-8")
        with mock.patch.dict(pi.COMPONENTS, {"linux-x64": (component,)}), self.assertRaises(SystemExit) as cm:
            pi.check_components(LINUX, self.tmp)
        self.assertIn("printed no SquashFS", str(cm.exception))

    def test_system_files_beside_their_script(self):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            pi.check_system_files(LINUX, self.payload)
        self.assertIn("tools/install_hub.py finds udev/60-harmony.rules", out.getvalue())
        windows = self.payload / "remote" / "tools" / "setup_remote_driver.ps1"
        windows.write_text("", encoding="utf-8")
        with self.assertRaises(SystemExit):
            pi.check_system_files(WINDOWS, self.payload)
        driver = self.payload / "remote" / "drivers" / "windows" / "rndis" / "rndis.inf"
        driver.parent.mkdir(parents=True)
        driver.write_text("", encoding="utf-8")
        with contextlib.redirect_stdout(io.StringIO()):
            pi.check_system_files(WINDOWS, self.payload)
        shutil.rmtree(self.payload / "tools" / "udev")
        with self.assertRaises(SystemExit):
            pi.check_system_files(LINUX, self.payload)
        pi.check_system_files(MACOS, self.payload)  # nothing of the kind on macOS


if __name__ == "__main__":
    unittest.main()
