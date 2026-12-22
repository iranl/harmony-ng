#!/usr/bin/env python3
"""hub_daemon's remote plugin routes (payload/source/http_api_remote_plugins.c) against a fake
hub_rf (HARMONY_TEST_RF_PORT):

 1  GET /api/remote-plugins: the remote's abilities from hub_rf's status; live=1 passes the
    remote's own list, its running app and its free space ("space") on
 2  a slot out of range, and hub_rf's own plugin routes from outside: refused
 3  an install: the sha256 is checked, a remote without a screen or without theme support is
    refused, a package the remote has no room for is refused with 507 before anything is sent; an
    archive with a symbolic or hard link, a "../" or an absolute name is refused by the listing
    check before the Hub unpacks it, and nothing lands outside
 4  an install that fits: staged in hub_rf's folder and handed over; when hub_rf reports it done
    the Hub records it, and the progress says so
 5  an app needs authentication on the Hub (an app reaches the Hub through its permissions)
 6  remove, theme, launch and stop are passed to hub_rf with the remote's answer; a removal
    drops the record also when the remote had it no more
 7  repository changes need authentication
 8  a catalog install: an entry of an added repository installs only the package it names (an
    entry "foo" carrying "tide" is refused), and never an official id, also while the official
    catalog cannot be read (the downloads go to a fake hub_fetch)
"""

import atexit
import hashlib
import http.server
import io
import json
import os
import shutil as _shutil
import stat
import sys
import tarfile
import tempfile
import threading
import time
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

PORT = 9871
RF_PORT = 9872
STAGE_DIR = "/tmp/rplugin_hub"
REMOTE_ID = "UNIT1234"

failures = []


def work_dir(prefix):
    """A folder in /tmp for this run, removed when the test ends"""
    d = tempfile.mkdtemp(prefix=prefix)
    atexit.register(_shutil.rmtree, d, True)
    return d


def check(cond, name, detail=""):
    if cond:
        print("  PASS %s" % name)
    else:
        print("  FAIL %s %s" % (name, detail))
        failures.append(name)


class Rf:
    """What the fake hub_rf answers, and what it was asked"""
    slot = {"slot": 1, "active": True, "has_screen": True, "plugin_api": 1, "theme_api": 1, "libc": 1,
            "remote_id": REMOTE_ID, "model": "Harmony Elite"}
    plugins = [{"id": "dusk", "type": "theme", "version": "1.0.1", "active": False}]
    space = {"data_free_kb": 32028, "data_keep_kb": 4096, "tmp_free_kb": 29356, "tmp_need_kb": 5120}
    app = None
    install_state = "done"
    ctrl_status = 200
    ctrl_answer = {"ok": True, "remote_status": 0}
    installs = []
    ctrls = []
    lock = threading.Lock()


class FakeRf(http.server.BaseHTTPRequestHandler):
    def answer(self, code, obj):
        raw = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        if u.path == "/api/rf/status":
            self.answer(200, {"slots": [Rf.slot]})
        elif u.path == "/api/rf/plugin-list":
            o = {"ok": True, "plugins": Rf.plugins}
            if Rf.space:
                o["space"] = Rf.space
            if Rf.app:
                o["app"] = Rf.app
            self.answer(200, o)
        elif u.path == "/api/rf/plugin-status":
            self.answer(200, {"state": Rf.install_state, "remote_error": 0, "error": ""})
        else:
            self.answer(404, {"error": "not found"})

    def do_POST(self):
        u = urllib.parse.urlparse(self.path)
        q = dict(urllib.parse.parse_qsl(u.query))
        n = int(self.headers.get("Content-Length") or 0)
        if n:
            self.rfile.read(n)
        if u.path == "/api/rf/plugin-install":
            path = q.get("path", "")
            data = open(path, "rb").read() if os.path.isfile(path) else b""
            with Rf.lock:
                Rf.installs.append({"query": q, "bytes": data})
            self.answer(202, {"ok": True})
        elif u.path == "/api/rf/plugin-ctrl":
            with Rf.lock:
                Rf.ctrls.append(q)
            self.answer(Rf.ctrl_status, dict(Rf.ctrl_answer))
        else:
            self.answer(404, {"error": "not found"})

    def log_message(self, *args):
        pass


def package(files):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tar:
        for name, data in files.items():
            raw = data.encode() if isinstance(data, str) else data
            info = tarfile.TarInfo(name)
            info.size = len(raw)
            info.mode = 0o755 if name.startswith("bin/") else 0o644
            tar.addfile(info, io.BytesIO(raw))
    return buf.getvalue()


def unsafe_theme(kind, mark):
    """A valid theme plus one unsafe entry; mark names the file it would write outside"""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tar:
        for name, data in (("manifest.json", json.dumps({"target": "remote", "type": "theme", "api": 1, "id": "evil",
                                                          "name": "E", "version": "1.0.0", "theme_api": 1})),
                           ("theme.json", "{}")):
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data.encode()))
        info = tarfile.TarInfo({"symlink": "look", "hardlink": "same", "dotdot": "../" + os.path.basename(mark),
                                "absolute": mark}[kind])
        if kind == "symlink":
            info.type, info.linkname = tarfile.SYMTYPE, mark
        elif kind == "hardlink":
            info.type, info.linkname = tarfile.LNKTYPE, "theme.json"
        if kind in ("dotdot", "absolute"):
            info.size = 1
        tar.addfile(info, io.BytesIO(b"x") if kind in ("dotdot", "absolute") else None)
    return buf.getvalue()


def busybox_tar():
    """A "tar" first in the daemon's PATH. While the returned flag file exists, its verbose listing
    is the one of BusyBox tar (the Hub's and the remote's): a hard link is a plain file,
    "-rw-r--r-- ... same -> theme.json". Otherwise, and for everything else, the real tar.
    Returns (env, flag)."""
    import shutil
    real = shutil.which("tar")
    work = work_dir("rplugin_busybox_")
    flag = os.path.join(work, "on")
    script = os.path.join(work, "tar")
    with open(script, "w") as f:
        f.write("#!/bin/sh\n"
                "if [ -e '%s' ]; then case \" $* \" in *\" -tvzf \"*)\n"
                "  '%s' \"$@\" | sed -e 's/^h/-/' -e 's/ link to / -> /'; exit 0 ;; esac; fi\n"
                "exec '%s' \"$@\"\n" % (flag, real, real))
    os.chmod(script, 0o755)
    return {"PATH": work + os.pathsep + os.environ.get("PATH", "/usr/bin:/bin")}, flag


def theme(tid="neon", version="1.0.0", extra=b""):
    manifest = {"target": "remote", "type": "theme", "api": 1, "id": tid, "name": "Neon", "version": version,
                "theme_api": 1}
    files = {"manifest.json": json.dumps(manifest), "theme.json": "{}"}
    if extra:
        files["big.bin"] = extra
    return package(files)


def app():
    manifest = {"target": "remote", "type": "app", "api": 1, "id": "game", "name": "Game", "version": "1.0.0",
                "platform": "v4-time64", "libc": "static", "entrypoint": "bin/game", "draw": "canvas",
                "entries": ["apps"], "keys": ["back"], "memory_kb": 1024, "permissions": []}
    return package({"manifest.json": json.dumps(manifest), "bin/game": b"\x7fELF" + bytes(60)})


def b64(data):
    import base64
    return base64.b64encode(data).decode()


def install_body(data, **kw):
    body = {"slot": 1, "archive_base64": b64(data), "sha256": hashlib.sha256(data).hexdigest()}
    body.update(kw)
    return body


# A stand-in for hub_fetch: "-T t --max n --ca file -o out url"; serves the files named in
# FAKE_FETCH_MAP (a JSON object url -> file), fails for any other address
FAKE_FETCH = """#!/usr/bin/env python3
import json, os, shutil, sys
a = sys.argv[1:]
out, url = a[a.index("-o") + 1], a[-1]
files = json.load(open(os.environ["FAKE_FETCH_MAP"]))
if url not in files:
    sys.exit(1)
shutil.copy(files[url], out)
"""


def fake_fetch(work, served):
    """served: url -> bytes. Returns the env that makes the daemon fetch through the fake."""
    files = {}
    for i, (url, data) in enumerate(served.items()):
        path = os.path.join(work, "served%d" % i)
        with open(path, "wb") as f:
            f.write(data)
        files[url] = path
    with open(os.path.join(work, "map.json"), "w") as f:
        json.dump(files, f)
    script = os.path.join(work, "fake_fetch.py")
    with open(script, "w") as f:
        f.write(FAKE_FETCH)
    os.chmod(script, os.stat(script).st_mode | stat.S_IXUSR)
    return {"HARMONY_HUB_FETCH": script, "FAKE_FETCH_MAP": os.path.join(work, "map.json")}


def catalog_install(rf_port):
    """8: a Hub of its own, with an added repository and the official catalog unreadable"""
    repo = "https://x.invalid/r.json"
    tide = theme(tid="tide")
    listing = {"catalog": "remote-plugins", "plugins": [
        {"id": "foo", "type": "theme", "version": "1.0.0", "url": "https://x.invalid/foo.tar.gz",
         "sha256": hashlib.sha256(tide).hexdigest(), "theme_api": 1},
        {"id": "tide", "type": "theme", "version": "9.0.0", "url": "https://x.invalid/tide.tar.gz",
         "sha256": hashlib.sha256(tide).hexdigest(), "theme_api": 1}]}
    work = work_dir("rplugin_fetch_")
    env = fake_fetch(work, {repo: json.dumps(listing).encode(), "https://x.invalid/foo.tar.gz": tide,
                            "https://x.invalid/tide.tar.gz": tide})
    env["HARMONY_TEST_RF_PORT"] = str(rf_port)
    if os.path.exists("/tmp/remote_plugin_catalog.json"):
        os.unlink("/tmp/remote_plugin_catalog.json")  # the daemon's cache from another run
    with HubHarness(port=PORT, env=env) as hub:
        for name, content in (("cacert.pem", "test\n"), ("remote_plugin_repos.json", json.dumps([repo])),
                              ("remote_plugin_official_ids.json", json.dumps(["tide", "neon"]))):
            with open(os.path.join(hub.data_dir, name), "w") as f:
                f.write(content)
        Rf.installs.clear()
        st, r = hub.http_post("/api/remote-plugins/install", {"slot": 1, "catalog_id": "foo"})
        check(st == 409 and "the package is tide, not the catalog's foo" in str(r) and not Rf.installs,
              "8 an entry \"foo\" whose package is \"tide\" is refused", str(r))
        st, r = hub.http_post("/api/remote-plugins/install", {"slot": 1, "catalog_id": "tide"})
        check(st == 409 and "official id" in str(r) and not Rf.installs,
              "8 an official id from an added repository is refused while the official catalog is unread", str(r))
    if os.path.exists("/tmp/remote_plugin_catalog.json"):
        os.unlink("/tmp/remote_plugin_catalog.json")


def wait_progress(hub, state, seconds=8):
    deadline = time.monotonic() + seconds
    r = None
    while time.monotonic() < deadline:
        st, r = hub.http_get("/api/remote-plugins/progress")
        res = (r or {}).get("result") or {} if isinstance(r, dict) else {}
        if res.get("state") == state:
            return r
        time.sleep(0.3)
    return r


def main():
    rf = http.server.ThreadingHTTPServer(("127.0.0.1", RF_PORT), FakeRf)
    rf.daemon_threads = True
    threading.Thread(target=rf.serve_forever, daemon=True).start()
    bb_env, bb_flag = busybox_tar()
    with HubHarness(port=PORT, env=dict(bb_env, HARMONY_TEST_RF_PORT=str(RF_PORT))) as hub:
        # 1 the remote's abilities and its own list
        st, r = hub.http_get("/api/remote-plugins?slot=1")
        rem = (r or {}).get("remote", {})
        check(st == 200 and rem.get("found") and rem.get("themes") and rem.get("apps")
              and rem.get("remote_id") == REMOTE_ID and "on_remote" not in r,
              "1 the remote's abilities, no radio round trip without live", str(r))
        Rf.app = {"id": "snake", "state": "running"}
        st, r = hub.http_get("/api/remote-plugins?slot=1&live=1")
        check(st == 200 and r.get("on_remote") == Rf.plugins and r.get("space") == Rf.space
              and (r.get("app") or {}).get("id") == "snake",
              "1 live: the remote's list, its app and its free space", str(r))
        Rf.app = None
        Rf.slot = dict(Rf.slot, theme_api=0, plugin_api=0)
        st, r = hub.http_get("/api/remote-plugins?slot=1&live=1")
        check(st == 200 and not r["remote"]["themes"] and r["remote"].get("reason") and "on_remote" not in r,
              "1 an older remote: why not, and no list asked", str(r))
        Rf.slot = dict(Rf.slot, theme_api=1, plugin_api=1)

        # 2 refusals
        st, _ = hub.http_get("/api/remote-plugins?slot=7")
        check(st == 400, "2 slot 7 is refused", str(st))
        st, _ = hub.http_post("/api/rf/plugin-install?slot=1&id=x&path=/etc/passwd", {})
        check(st == 404 and not Rf.installs, "2 hub_rf's install route is not reachable from outside", str(st))

        # 3 install refusals
        pkg = theme()
        st, r = hub.http_post("/api/remote-plugins/install", install_body(pkg, sha256="0" * 64))
        check(st == 400 and "sha256" in str(r), "3 a wrong sha256 is refused", str(r))
        st, r = hub.http_post("/api/remote-plugins/install", {"slot": 1, "archive_base64": b64(pkg)})
        check(st == 400 and "dev" in str(r), "3 no sha256 and no dev: refused", str(r))
        Rf.slot = dict(Rf.slot, has_screen=False)
        st, r = hub.http_post("/api/remote-plugins/install", install_body(pkg))
        check(st == 409 and "screen" in str(r), "3 a remote without a screen is refused", str(r))
        Rf.slot = dict(Rf.slot, has_screen=True, theme_api=0)
        st, r = hub.http_post("/api/remote-plugins/install", install_body(pkg))
        check(st == 409, "3 a remote without theme support is refused", str(r))
        Rf.slot = dict(Rf.slot, theme_api=1)
        for kind in ("symlink", "hardlink", "dotdot", "absolute"):
            mark = "/tmp/rplugin_escape_%d_%s" % (os.getpid(), kind)
            if os.path.exists(mark):
                os.unlink(mark)
            bad = unsafe_theme(kind, mark)
            st, r = hub.http_post("/api/remote-plugins/install", install_body(bad))
            check(st == 400 and "not a package archive" in str(r) and not Rf.installs and not os.path.lexists(mark),
                  "3 an archive with a %s entry is refused before it is unpacked" % kind, str(r))
        # BusyBox tar lists a hard link as a plain file: the " -> " check refuses it
        open(bb_flag, "w").close()
        try:
            st, r = hub.http_post("/api/remote-plugins/install", install_body(unsafe_theme("hardlink", "/nonexistent")))
        finally:
            os.unlink(bb_flag)
        check(st == 400 and "not a package archive" in str(r) and not Rf.installs,
              "3 a hard link in BusyBox tar's listing is refused before it is unpacked", str(r))
        Rf.space = {"data_free_kb": 4200, "data_keep_kb": 4096, "tmp_free_kb": 29356, "tmp_need_kb": 5120}
        big = theme(extra=os.urandom(200 * 1024))
        st, r = hub.http_post("/api/remote-plugins/install", install_body(big))
        check(st == 507 and "not enough room on the remote" in str(r) and not Rf.installs,
              "3 no room on /data: 507 before anything is sent", str(r))
        Rf.space = {"data_free_kb": 32028, "data_keep_kb": 4096, "tmp_free_kb": 5200, "tmp_need_kb": 5120}
        st, r = hub.http_post("/api/remote-plugins/install", install_body(big))
        check(st == 507 and not Rf.installs, "3 no room in the remote's /tmp: 507", str(r))
        Rf.space = None
        Rf.install_state = "sending"
        st, r = hub.http_post("/api/remote-plugins/install", install_body(big))
        check(st == 202, "3 a remote that reports no room is let through (it checks itself)", str(r))
        wait_progress(hub, "running", 3)
        st, r2 = hub.http_post("/api/remote-plugins/install", install_body(pkg))
        check(st == 409, "3 one transfer at a time", str(r2))
        Rf.install_state = "failed"
        wait_progress(hub, "failed")
        Rf.installs.clear()

        # 4 an install that fits
        Rf.space = {"data_free_kb": 32028, "data_keep_kb": 4096, "tmp_free_kb": 29356, "tmp_need_kb": 5120}
        Rf.install_state = "sending"
        st, r = hub.http_post("/api/remote-plugins/install", install_body(pkg))
        check(st == 202 and r.get("id") == "neon" and r.get("type") == "theme" and r.get("version") == "1.0.0",
              "4 a package that fits is handed to hub_rf", str(r))
        got = Rf.installs[0] if Rf.installs else {}
        q = got.get("query", {})
        check(q.get("id") == "neon" and q.get("path", "").startswith(STAGE_DIR + "/") and got.get("bytes") == pkg,
              "4 staged in hub_rf's folder, the same bytes", str(q))
        Rf.install_state = "done"
        r = wait_progress(hub, "done")
        check(((r or {}).get("result") or {}).get("id") == "neon", "4 the progress says done", str(r))
        st, r = hub.http_get("/api/remote-plugins?slot=1")
        inst = {e.get("id"): e for e in (r or {}).get("installed", [])}
        check("neon" in inst and inst["neon"].get("version") == "1.0.0"
              and inst["neon"].get("sha256") == hashlib.sha256(pkg).hexdigest(),
              "4 the Hub records what it installed", str(r))
        rec = json.load(open(os.path.join(hub.data_dir, "remote_plugins.json")))
        check(REMOTE_ID in rec.get("remotes", {}), "4 recorded under the remote's unit id", str(rec))

        # 5 an app needs authentication
        Rf.installs.clear()
        st, r = hub.http_post("/api/remote-plugins/install", install_body(app()))
        check(st == 403 and "authentication" in str(r) and not Rf.installs, "5 an app needs authentication", str(r))

        # 6 controls
        st, r = hub.http_post("/api/remote-plugins/theme", {"slot": 1, "id": "neon", "for": "night"})
        c = Rf.ctrls[-1] if Rf.ctrls else {}
        check(st == 200 and c.get("op") == "theme" and c.get("id") == "neon" and c.get("arg") == "2",
              "6 theme for the night", "%s %s" % (r, c))
        st, _ = hub.http_post("/api/remote-plugins/theme", {"slot": 1, "id": "neon", "for": "noon"})
        check(st == 400, "6 an unknown time of day is refused", str(st))
        st, r = hub.http_post("/api/remote-plugins/launch", {"slot": 1, "id": "snake"})
        c = Rf.ctrls[-1]
        check(st == 200 and c.get("op") == "launch" and r.get("message") == "started", "6 launch", str(r))
        st, r = hub.http_post("/api/remote-plugins/stop", {"slot": 1})
        check(st == 200 and Rf.ctrls[-1].get("op") == "stop", "6 stop", str(r))
        Rf.ctrl_status, Rf.ctrl_answer = 409, {"ok": False, "remote_error": 0x0B}
        st, r = hub.http_post("/api/remote-plugins/launch", {"slot": 1, "id": "snake"})
        check(st == 409 and r.get("error"), "6 the remote's refusal is passed on with its text", str(r))
        # what an app kept on the Hub goes with it; another app's storage stays
        sdir = os.path.join(hub.data_dir, "remote_plugin_storage")
        os.makedirs(sdir, exist_ok=True)
        for pid in ("snake", "other"):
            with open(os.path.join(sdir, "%s_%s.json" % (REMOTE_ID, pid)), "w") as f:
                f.write('{"best":3}')
        Rf.ctrl_status, Rf.ctrl_answer = 200, {"ok": True, "remote_status": 0}
        st, r = hub.http_post("/api/remote-plugins/remove", {"slot": 1, "id": "snake"})
        check(st == 200 and Rf.ctrls[-1].get("op") == "remove"
              and not os.path.exists(os.path.join(sdir, "%s_snake.json" % REMOTE_ID))
              and os.path.exists(os.path.join(sdir, "%s_other.json" % REMOTE_ID)),
              "6 /remove drops the app's storage on the Hub, not another app's", "%s %s" % (r, os.listdir(sdir)))
        Rf.ctrl_status, Rf.ctrl_answer = 409, {"ok": False, "remote_error": 0x0B}
        st, r = hub.http_post("/api/remote-plugins/remove", {"slot": 1, "id": "other"})
        check(st == 409 and os.path.exists(os.path.join(sdir, "%s_other.json" % REMOTE_ID)),
              "6 a removal the remote refuses keeps the storage", str(r))
        Rf.ctrl_status, Rf.ctrl_answer = 404, {"ok": False, "remote_error": 0x0A}
        st, r = hub.http_post("/api/remote-plugins/remove", {"slot": 1, "id": "neon"})
        st2, r2 = hub.http_get("/api/remote-plugins?slot=1")
        check(Rf.ctrls[-1].get("op") == "remove" and not any(e.get("id") == "neon" for e in r2.get("installed", [])),
              "6 a removal drops the record also when the remote had it no more", "%s %s" % (r, r2))
        Rf.ctrl_status, Rf.ctrl_answer = 200, {"ok": True, "remote_status": 0}
        st, _ = hub.http_post("/api/remote-plugins/remove", {"slot": 1, "id": "../x"})
        check(st == 400, "6 a bad id is refused", str(st))

        # 7 repositories
        st, r = hub.http_post("/api/remote-plugins/repositories", {"action": "add", "url": "https://x.invalid/r.json"})
        check(st == 403, "7 repositories need authentication", str(r))

    # 8 catalog installs
    catalog_install(RF_PORT)
    rf.shutdown()

    if failures:
        print("[-] test_remote_plugins_api: %d FAILED" % len(failures))
        sys.exit(1)
    print("[+] test_remote_plugins_api: all checks passed")


if __name__ == "__main__":
    main()
