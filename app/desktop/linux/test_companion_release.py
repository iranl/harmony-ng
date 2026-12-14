"""Offline regression tests. No account, GitHub token or Linux desktop required."""

import hashlib
import itertools
import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from xml.etree import ElementTree

import companion_release as release
import package_companion as package

SHA = "a" * 40
TAG = "linux-companion-preview-12"
REF = "refs/tags/" + TAG
PUSH = {"ref": REF, "created": True, "deleted": False, "forced": False}


class PlanningTests(unittest.TestCase):
    def test_staging_normalizes_launchers_only(self):
        with tempfile.TemporaryDirectory() as work:
            src = Path(work) / "sample"
            src.write_bytes(b"[Desktop Entry]\r\nName=Demo\r\n")
            launcher = Path(work) / "demo.desktop"
            binary = Path(work) / "demo"
            package.copy_file(src, launcher)
            package.copy_file(src, binary, executable=True)
            self.assertEqual(launcher.read_bytes(), b"[Desktop Entry]\nName=Demo\n")
            self.assertEqual(binary.read_bytes(), src.read_bytes())

    def test_only_new_numbered_tags(self):
        self.assertEqual(release.preview_number(REF, "push", PUSH), "12")
        for ref in ("refs/heads/main", "refs/pull/1/merge"):
            self.assertEqual(release.preview_number(ref, "push", PUSH), "")
        for tag in (
            "v4.0.0",
            "setup-v0.2.0-rc.1",
            "linux-preview-12",
            "linux-companion-preview-",
            "linux-companion-preview-0",
            TAG + "-rc",
            TAG + "/draft",
            "linux-companion-preview-02",
            TAG + "\n",
            TAG + "a",
        ):
            ref = "refs/tags/" + tag
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                release.preview_number(ref, "push", dict(PUSH, ref=ref))

    def test_reject_dispatch_updates_and_deletions(self):
        for changes in ({"created": False}, {"deleted": True}, {"forced": True}, {"ref": REF + "3"}):
            with self.assertRaises(ValueError):
                release.preview_number(REF, "push", dict(PUSH, **changes))
        with self.assertRaises(ValueError):
            release.preview_number(REF, "workflow_dispatch", PUSH)

    def test_versions_and_staged_metadata(self):
        version = package.VERSION
        self.assertEqual(package.versions(""), (version, version + "~dev"))
        cli, deb = package.versions("12")
        self.assertEqual((cli, deb), (version + "-preview.12", version + "~preview12"))
        for value in ["0", "01", "1-rc", " 2", "3\n"]:
            with self.assertRaises(ValueError):
                package.versions(value)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "app.metainfo.xml"
            shutil.copyfile(package.HERE / "companion" / (package.APP + ".metainfo.xml"), path)
            package.stage_metadata(path, cli, "1735689600")
            entry = ElementTree.parse(path).find("./releases/release")
            self.assertEqual((entry.get("version"), entry.get("date")), (cli, "2025-01-01"))
            with self.assertRaises(ValueError):
                package.stage_metadata(path, cli, None)

    @unittest.skipUnless(shutil.which("dpkg"), "dpkg required")
    def test_debian_upgrade_order(self):
        ordered = [package.versions(n)[1] for n in ("", "1", "2", "9", "10")] + [package.VERSION]
        for old, new in itertools.pairwise(ordered):
            subprocess.run(["dpkg", "--compare-versions", old, "lt", new], check=True)


class PublicationTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.hashes = {}
        for name in release.INSTALLERS:
            content = f"native test payload for {name}".encode()
            (self.folder / name).write_bytes(content)
            self.hashes[name] = hashlib.sha256(content).hexdigest()
        sums = "".join(f"{v}  {k}\n" for k, v in self.hashes.items()).encode()
        (self.folder / release.SUMS).write_bytes(sums)
        self.manifest = self.hashes[release.SUMS] = hashlib.sha256(sums).hexdigest()
        self.record = None
        self.writes = []
        self.commit = SHA
        self.status = "ahead"
        self.interrupt = False
        self.move = False
        self.corrupt = False
        mock = patch.object(release, "github", side_effect=self.gh)
        mock.start()
        self.addCleanup(mock.stop)
        self.enterContext(patch("builtins.print"))

    def gh(self, *cmd, data=None):
        if cmd[:2] == ("release", "upload"):
            self.assertEqual(cmd[2:5], (TAG, "--repo", release.REPO))
            self.assertTrue(self.record["draft"])
            for arg in cmd[5:]:
                path = Path(arg)
                digest = hashlib.sha256(path.read_bytes()).hexdigest()
                self.record["assets"].append(
                    {
                        "name": path.name,
                        "state": "uploaded",
                        "digest": "sha256:" + ("bad" if self.corrupt else digest),
                    }
                )
                self.writes.append(path.name)
                if self.interrupt:
                    raise ConnectionError("simulated upload failure")
            if self.move:
                self.commit = "b" * 40
            return ""
        self.assertEqual(cmd[0], "api")
        path = cmd[1].removeprefix(f"repos/{release.REPO}/")
        if path.startswith("releases?"):
            self.assertIn("--paginate", cmd)
            return "123" if self.record else ""
        method = cmd[3]
        if method == "GET":
            if path == f"commits/refs/tags/{TAG}":
                return json.dumps({"sha": self.commit})
            if path == f"compare/{SHA}...main":
                return json.dumps({"status": self.status})
            self.assertEqual(path, "releases/123")
        elif (path, method) == ("releases", "POST"):
            self.assertIsNone(self.record)
            self.assertTrue(data["draft"] and data["prerelease"])
            self.assertEqual(data["make_latest"], "false")
            self.record = dict(data, id=123, author={"login": "github-actions[bot]"}, assets=[])
            self.writes.append("create")
        elif (path, method) == ("releases/123", "PATCH"):
            self.assertTrue(self.record["draft"])
            self.assertEqual(len(self.record["assets"]), 5)
            self.assertEqual(data, {"draft": False, "prerelease": True, "make_latest": "false"})
            self.record.update(data)
            self.writes.append("publish")
        else:
            self.assertEqual((path, method), ("dispatches", "POST"))
            self.assertFalse(self.record["draft"])
            self.assertEqual(
                data, {"event_type": "linux-companion-released", "client_payload": {"tag": TAG}}
            )
            self.writes.append("pages")
            return ""
        return json.dumps(self.record)

    def publish(self):
        release.publish(self.folder, "12", SHA, "987", self.manifest)

    def test_verified_release_and_safe_retry(self):
        self.publish()
        self.assertEqual(self.writes, ["create", *sorted(self.hashes), "publish", "pages"])
        notes = self.record["body"]
        for name in self.hashes:
            self.assertIn(f"/releases/download/{TAG}/{name}", notes)
        self.assertIn(f"--source-digest {SHA} --source-ref {REF}", notes)
        self.assertIn("/actions/runs/987", notes)
        self.writes.clear()
        self.publish()
        self.assertEqual(self.writes, ["pages"])
        self.record["body"] = "A different release"
        with self.assertRaises(ValueError):
            self.publish()
        self.assertEqual(self.writes, ["pages"])

    def test_resume_only_missing_files(self):
        self.interrupt = True
        with self.assertRaises(ConnectionError):
            self.publish()
        self.assertTrue(self.record["draft"])
        self.interrupt = False
        self.publish()
        self.assertEqual(self.writes, ["create", *sorted(self.hashes), "publish", "pages"])

    def test_reject_changed_or_unrelated_source(self):
        for self.status, self.commit in [("diverged", SHA), ("behind", SHA), ("identical", "c" * 40)]:
            with self.assertRaises(ValueError):
                self.publish()
        self.assertEqual(self.writes, [])

    def test_moved_tag_and_corrupt_upload_never_publish(self):
        for self.move, self.corrupt in [(True, False), (False, True)]:
            self.record, self.commit = None, SHA
            with self.assertRaises(ValueError):
                self.publish()
            self.assertTrue(self.record["draft"])
        self.assertNotIn("publish", self.writes)
        self.assertNotIn("pages", self.writes)

    def test_reject_missing_extra_linked_or_modified_files(self):
        path = self.folder / release.INSTALLERS[0]
        original = path.read_bytes()
        extra = self.folder / "unexpected"
        extra.touch()
        with self.assertRaises(ValueError):
            self.publish()
        extra.unlink()
        path.unlink()
        with self.assertRaises(ValueError):
            self.publish()
        path.symlink_to(self.folder / release.SUMS)
        with self.assertRaises(ValueError):
            self.publish()
        path.unlink()
        for data in (b"", b"replacement"):
            path.write_bytes(data)
            with self.assertRaises(ValueError):
                self.publish()
        path.write_bytes(original)
        self.manifest = "0" * 64
        with self.assertRaises(ValueError):
            self.publish()
        self.assertEqual(self.writes, [])


if __name__ == "__main__":
    unittest.main()
