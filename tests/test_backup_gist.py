#!/usr/bin/env python3
"""Encrypted gist backups end to end (docs/API.md 9.3): hub_daemon_test with the host hub_fetch
against a stand-in for GitHub on 127.0.0.1 (HARMONY_TEST_GITHUB_API, HARMONY_TEST_GIST_RAW).

The token is checked with GET /user; a manual backup creates the secret gist (POST), the next
PATCHes it; what goes up is a sealed envelope, never the bundle's text; restore downloads the file
and opens it with the stored passphrase, decrypt opens a file with the one given, a wrong one is
422; delete removes the file from the gist and the list; the settings file is mode 600 and
GET /api/backup/gist shows no token or passphrase. Port 9330.
"""

from __future__ import annotations

import json
import os
import stat
import sys
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

TOKEN = "ghp_testtoken0123456789abcdef"
PASS = "a long passphrase"


class FakeGitHub(BaseHTTPRequestHandler):
    gists: dict = {}
    calls: list = []
    made = 0
    no_write = False   # a token without the gist scope: writes answer 404, a read of a secret gist works
    no_read = False    # and its reads too, unlike one without a token
    refuse = False     # every PATCH answers 422
    expired = False    # the token is no longer taken: 401
    cut = False        # the connection breaks after the first file of a gist that is read

    def log_message(self, *a):
        pass

    def reply(self, code, obj=None, raw=None):
        body = raw if raw is not None else json.dumps(obj or {}).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return json.loads(self.rfile.read(n) or b"{}")

    def authorized(self):
        return not FakeGitHub.expired and self.headers.get("Authorization") == "Bearer " + TOKEN

    def do_GET(self):
        self.calls.append(("GET", self.path))
        if self.path == "/user":
            return self.reply(200, {"login": "octo", "id": 1}) if self.authorized() else self.reply(401, {"message": "Bad credentials"})
        parts = self.path.strip("/").split("/")   # raw: octo/<id>/raw/<name>
        if len(parts) == 2 and parts[0] == "gists" and parts[1] in self.gists and \
                not (self.no_read and self.authorized()):
            obj = {"id": parts[1], "files": {n: {"filename": n, "content": c}
                                             for n, c in self.gists[parts[1]].items()}}
            if self.cut:
                body = json.dumps(obj).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body[:body.index(b'"filename"', body.index(b'"filename"') + 1)])
                self.close_connection = True
                return None
            return self.reply(200, obj)
        if len(parts) == 4 and parts[2] == "raw" and parts[1] in self.gists and parts[3] in self.gists[parts[1]]:
            return self.reply(200, raw=self.gists[parts[1]][parts[3]].encode())
        self.reply(404, {"message": "Not Found"})

    def do_POST(self):
        self.calls.append(("POST", self.path))
        if self.path != "/gists" or not self.authorized():
            return self.reply(401, {"message": "Bad credentials"})
        b = self.body()
        FakeGitHub.made += 1
        gid = "g%d" % FakeGitHub.made
        self.gists[gid] = {n: f["content"] for n, f in b["files"].items()}
        self.__class__.last_create = b
        # the real answer: top-level fields, then files with their content, then the owner
        self.reply(201, {"url": "u", "id": gid, "html_url": "https://gist.github.com/" + gid,
                         "files": {n: {"content": c} for n, c in self.gists[gid].items()}, "owner": {"login": "octo", "id": 1}})

    def do_PATCH(self):
        self.calls.append(("PATCH", self.path))
        gid = self.path.rsplit("/", 1)[-1]
        if not self.authorized():
            return self.reply(401, {"message": "Bad credentials"})
        if gid not in self.gists or self.no_write:
            return self.reply(404, {"message": "Not Found"})
        files = self.body()["files"]
        if self.refuse:
            return self.reply(422, {"message": "Validation Failed"})
        if any(f is None and n not in self.gists[gid] for n, f in files.items()):
            return self.reply(422, {"message": "Validation Failed"})
        if not any(files.get(n, "") is not None for n in {*self.gists[gid], *files}):   # a gist is never empty
            return self.reply(422, {"message": "Validation Failed"})
        for n, f in files.items():
            if f is None:
                self.gists[gid].pop(n, None)
            else:
                self.gists[gid][n] = f["content"]
        self.reply(200, {"id": gid, "files": {}})

    def do_DELETE(self):
        self.calls.append(("DELETE", self.path))
        gid = self.path.rsplit("/", 1)[-1]
        if not self.authorized() or self.gists.pop(gid, None) is None:
            return self.reply(404, {"message": "Not Found"})
        self.send_response(204)
        self.end_headers()


class GistBackupTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.gh = ThreadingHTTPServer(("127.0.0.1", 0), FakeGitHub)
        threading.Thread(target=cls.gh.serve_forever, daemon=True).start()
        base = "http://127.0.0.1:%d" % cls.gh.server_address[1]
        cls.hub = HubHarness(port=9330, env={"HARMONY_TEST_GITHUB_API": base, "HARMONY_TEST_GIST_RAW": base})
        cls.hub.start()

    @classmethod
    def tearDownClass(cls):
        cls.hub.stop()
        cls.gh.shutdown()

    def status(self):
        st, body = self.hub.http_get("/api/backup/gist")
        self.assertEqual(st, 200, body)
        return body

    def wait_done(self):
        for _ in range(150):
            s = self.status()
            if not s["running"]:
                return s
            time.sleep(0.2)
        self.fail("the backup did not finish")

    def test_a_setup_backup_restore_delete(self):
        hub = self.hub
        st, body = hub.http_post("/api/backup/gist", {"token": "ghp_wrongtoken0123456789abcdef"}, timeout=30)
        self.assertEqual(st, 400, body)
        self.assertIn("token", body["error"])
        st, body = hub.http_post("/api/backup/gist", {"passphrase": "short"})
        self.assertEqual(st, 400)
        st, body = hub.http_post("/api/backup/gist", {"enabled": True})
        self.assertEqual(st, 400, "no token yet")
        st, body = hub.http_post("/api/backup/gist", {"token": TOKEN, "passphrase": PASS, "schedule": "weekly"}, timeout=30)
        self.assertEqual(st, 200, body)
        self.assertEqual((body["owner"], body["has_token"], body["has_passphrase"], body["schedule"]), ("octo", True, True, "weekly"))
        text = json.dumps(body)
        self.assertNotIn(TOKEN, text)
        self.assertNotIn(PASS, text)
        conf = os.path.join(hub.data_dir, "backup_gist.json")
        self.assertEqual(stat.S_IMODE(os.stat(conf).st_mode), 0o600)

        st, body = hub.http_post("/api/backup/gist/run", {"label": "before the party"})
        self.assertEqual(st, 202, body)
        s = self.wait_done()
        self.assertEqual(s["last_error"], "")
        self.assertEqual(len(s["files"]), 1)
        f = s["files"][0]
        self.assertTrue(f["manual"])
        self.assertEqual(f["label"], "before the party")
        self.assertTrue(f["name"].startswith("harmony-ng-manual-"))
        self.assertEqual(s["gist_id"], "g1")
        self.assertEqual(s["html_url"], "https://gist.github.com/g1")
        self.assertFalse(FakeGitHub.last_create["public"])
        uploaded = FakeGitHub.gists["g1"][f["name"]]
        env = json.loads(uploaded)
        self.assertEqual((env["format"], env["version"], env["kind"]), ("harmony-ng-backup", 1, "manual"))
        self.assertNotIn("devices", uploaded)   # sealed: no bundle text

        # a second one goes into the same gist
        self.assertEqual(hub.http_post("/api/backup/gist/run", {})[0], 202)
        s = self.wait_done()
        self.assertEqual(len(s["files"]), 2)
        self.assertIn(("PATCH", "/gists/g1"), FakeGitHub.calls)

        st, body = hub.http_post("/api/backup/gist/restore", {"name": f["name"]}, timeout=60)
        self.assertEqual(st, 200, body)
        self.assertIn("devices", body["bundle"])
        st, body = hub.http_post("/api/backup/gist/restore", {"name": f["name"], "passphrase": "another passphrase"}, timeout=60)
        self.assertEqual(st, 422, body)

        st, body = hub.http_post("/api/backup/decrypt", {"file": env, "passphrase": PASS}, timeout=60)
        self.assertEqual(st, 200, body)
        self.assertIn("activities", body["bundle"])
        st, body = hub.http_post("/api/backup/decrypt", {"text": uploaded, "passphrase": "not the one!"}, timeout=60)
        self.assertEqual(st, 422, body)
        st, body = hub.http_post("/api/backup/decrypt", {"file": {"devices": []}, "passphrase": PASS})
        self.assertEqual(st, 400, body)

        st, body = hub.http_post("/api/backup/gist/delete", {"name": f["name"]}, timeout=30)
        self.assertEqual(st, 200, body)
        self.assertNotIn(f["name"], FakeGitHub.gists["g1"])
        self.assertEqual(len(self.status()["files"]), 1)
        self.assertEqual(hub.http_post("/api/backup/gist/delete", {"name": "nope.json"})[0], 404)

        # a token without the gist scope: GitHub answers 404 to the write, but the gist is there;
        # the gist and its list stay
        FakeGitHub.no_write = True
        self.assertEqual(hub.http_post("/api/backup/gist/run", {})[0], 202)
        s = self.wait_done()
        FakeGitHub.no_write = False
        self.assertIn("404", s["last_error"])
        self.assertEqual((s["gist_id"], len(s["files"])), ("g1", 1))
        left = s["files"][0]["name"]
        FakeGitHub.no_write = True
        st, body = hub.http_post("/api/backup/gist/delete", {"name": left}, timeout=30)
        FakeGitHub.no_write = False
        self.assertEqual(st, 502, body)
        self.assertEqual(len(self.status()["files"]), 1)
        # one whose reads answer 404 too: a read without the token shows the gist is there
        FakeGitHub.no_write = FakeGitHub.no_read = True
        self.assertEqual(hub.http_post("/api/backup/gist/delete", {"name": left}, timeout=30)[0], 502)
        self.assertEqual(hub.http_post("/api/backup/gist/run", {})[0], 202)
        self.assertIn("404", self.wait_done()["last_error"])
        FakeGitHub.no_write = FakeGitHub.no_read = False
        s = self.status()
        self.assertEqual((s["gist_id"], len(s["files"])), ("g1", 1))
        # a file removed on GitHub by hand: delete drops it from the list (422)
        FakeGitHub.gists["g1"]["notes.txt"] = "the owner's"
        FakeGitHub.gists["g1"].pop(left)
        self.assertEqual(hub.http_post("/api/backup/gist/delete", {"name": left}, timeout=30)[0], 200)
        self.assertEqual(self.status()["files"], [])
        st, body = hub.http_post("/api/backup/decrypt", {"file": env, "passphrase": "x" * 300})
        self.assertEqual(st, 400, body)

        # the gist deleted on GitHub: the next backup makes a new one
        FakeGitHub.gists.pop("g1")
        self.assertEqual(hub.http_post("/api/backup/gist/run", {})[0], 202)
        s = self.wait_done()
        self.assertEqual(s["last_error"], "")
        self.assertEqual(s["gist_id"], "g2")
        self.assertEqual(len(s["files"]), 1)
        self.assertIn(("GET", "/gists/g1"), FakeGitHub.calls)

        # the last file: a gist cannot be empty, so the gist goes; the next backup makes a new one
        self.assertEqual(hub.http_post("/api/backup/gist/delete", {"name": s["files"][0]["name"]}, timeout=30)[0], 200)
        self.assertIn(("DELETE", "/gists/g2"), FakeGitHub.calls)
        s = self.status()
        self.assertEqual((s["gist_id"], s["html_url"], s["files"]), ("", "", []))
        self.assertEqual(hub.http_post("/api/backup/gist/run", {})[0], 202)
        s = self.wait_done()
        self.assertEqual((s["last_error"], s["gist_id"], len(s["files"])), ("", "g3", 1))

        # a refused removal deletes the gist only when a whole answer shows no other file in it ...
        name = s["files"][0]["name"]
        FakeGitHub.gists["g3"]["notes.txt"] = "the owner's"
        FakeGitHub.refuse = FakeGitHub.cut = True
        self.assertEqual(hub.http_post("/api/backup/gist/delete", {"name": name}, timeout=30)[0], 502)
        self.assertEqual(len(FakeGitHub.gists["g3"]), 2)
        FakeGitHub.refuse = FakeGitHub.cut = False
        # ... and the Hub's list has no other backup either
        self.assertEqual(hub.http_post("/api/backup/gist/run", {})[0], 202)
        self.assertEqual(len(self.wait_done()["files"]), 2)
        FakeGitHub.gists["g3"] = {name: FakeGitHub.gists["g3"][name]}
        self.assertEqual(hub.http_post("/api/backup/gist/delete", {"name": name}, timeout=30)[0], 502)
        self.assertIn("g3", FakeGitHub.gists)
        self.assertEqual(len(self.status()["files"]), 2)

        # an expired token: the status says why and the next automatic try is a day later, not every
        # hour; the token entered again ends that
        self.assertEqual(hub.http_post("/api/backup/gist", {"enabled": True})[0], 200)
        self.wait_done()
        FakeGitHub.expired = True
        self.assertEqual(hub.http_post("/api/backup/gist/run", {})[0], 202)
        s = self.wait_done()
        self.assertIn("refused the token", s["last_error"])
        self.assertEqual(s["next_auto"], s["last_try"] + 86400)
        FakeGitHub.expired = False
        st, body = hub.http_post("/api/backup/gist", {"token": TOKEN}, timeout=30)
        self.assertEqual((st, body["last_error"], body["next_auto"]), (200, "", body["last_try"] + 3600))

        st, body = hub.http_post("/api/backup/gist", {"forget": True})
        self.assertEqual(st, 200, body)
        self.assertEqual((body["has_token"], body["files"]), (False, []))


if __name__ == "__main__":
    unittest.main()
