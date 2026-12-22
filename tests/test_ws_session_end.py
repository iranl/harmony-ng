#!/usr/bin/env python3
"""
A WebSocket on port 8089 is authenticated once, at the upgrade. When the credential it was
opened with ends (logout, access token deleted, account deleted, demoted or given a new
password, authentication turned on), the Hub has to close it: the role stored with the socket
must not outlive the credential.

Each case opens a socket, ends its credential over REST, then sends a command on the socket at
once: the command must not be answered and the socket must be closed. Sockets whose credential
did not end (another account, a token of an account whose password changed, loopback) must keep
working. Clients use 127.0.0.2, which http_auth does not trust as loopback.
"""

import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, WsClient, WsHandshakeError, _http  # noqa: E402

PORT = 8957
HUB_USER_SH = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "payload", "scripts", "hub_user.sh")
HOST = "127.0.0.2"
USERS = {
    "auth_enabled": True,
    "users": [
        {"username": "admin", "password": "secret123", "role": "admin"},
        {"username": "guest", "password": "guestpass", "role": "user"},
        {"username": "boss", "password": "bosspass1", "role": "admin"},
        {"username": "carol", "password": "carolpass", "role": "admin"},
    ],
}
failed = 0


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def call(method, path, body=None, headers=None):
    hdrs = {"Content-Type": "application/json"}
    hdrs.update(headers or {})
    data = json.dumps(body).encode("utf-8") if body is not None else None
    return _http(HOST, PORT, method, path, data, hdrs, 5.0)


def bearer(tok):
    return {"Authorization": "Bearer %s" % tok}


def login(user, password):
    st, r = call("POST", "/api/auth/token", {"username": user, "password": password})
    tok = r.get("access_token") if isinstance(r, dict) else None
    check(st == 200 and tok, "login %s" % user, "%s %s" % (st, r))
    return tok


def make_pat(session, name, role="admin"):
    st, r = call("POST", "/api/auth/tokens", {"name": name, "role": role}, bearer(session))
    ok = st in (200, 201) and isinstance(r, dict) and r.get("token")
    check(ok, "token %s created" % name, "%s %s" % (st, r))
    return (r.get("token"), r.get("id")) if ok else (None, None)


def open_ws(tok=None, host=HOST, headers=None):
    path = "/ws?token=%s" % tok if tok else "/ws"
    try:
        c = WsClient(host, PORT, path, headers=headers, timeout=3.0)
    except WsHandshakeError as e:
        check(False, "upgrade (%s)" % e.status)
        return None
    c.drain(0.3)  # the snapshot
    return c


_msg_id = [100]


def answer(c, action, timeout=2.0):
    """Sends an action on c at once and returns its reply, "closed" when the Hub closed the
    socket instead of answering, or None when nothing came in time."""
    if c is None:
        return None
    _msg_id[0] += 1
    mid = _msg_id[0]
    try:
        c.send_json({"action": action, "msgId": mid})
    except OSError:
        return "closed"
    deadline = time.time() + timeout
    try:
        while time.time() < deadline:
            msg = c.recv_json(deadline - time.time())
            if msg is None:
                return None
            if msg.get("msgId") == mid:
                return msg
    except (ConnectionError, OSError):
        return "closed"
    return None


def works(c):
    r = answer(c, "ping")
    return isinstance(r, dict) and r.get("type") == "pong"


def closed(c):
    """True when the next command gets no answer and the socket is closed (within 2 s)."""
    r = answer(c, "ping")
    if r == "closed":
        return True
    if isinstance(r, dict):
        return False
    # no answer: closed only if the socket ends too
    try:
        c.sock.settimeout(2.0)
        return c.sock.recv(1) == b""
    except socket.timeout:
        return False
    except OSError:  # reset: closed as well
        return True


def close_code(c):
    """Sends a ping and reads until the close frame: its status code, None when the ping is
    answered or nothing comes, 0 when the socket ends without a close frame."""
    try:
        c.send_json({"action": "ping", "msgId": 1})
        deadline = time.time() + 2.0
        while time.time() < deadline:
            fr = c.recv_frame(deadline - time.time())
            if fr is None:
                return None
            op, data = fr
            if op == 0x8:
                return int.from_bytes(data[:2], "big") if len(data) >= 2 else 0
            if op == 0x1:
                return None
    except (ConnectionError, OSError):
        return 0
    return None


def listen_frames(c, timeout=1.0):
    """Reads without sending: (number of text frames, close code) within timeout; the close code
    is None when no close frame came, 0 when the socket ended without one."""
    texts = 0
    deadline = time.time() + timeout
    try:
        while time.time() < deadline:
            fr = c.recv_frame(deadline - time.time())
            if fr is None:
                return texts, None
            op, data = fr
            if op == 0x1:
                texts += 1
            elif op == 0x8:
                return texts, (int.from_bytes(data[:2], "big") if len(data) >= 2 else 0)
    except (ConnectionError, OSError):
        return texts, 0
    return texts, None


def listen_close_code(c, timeout=1.0):
    """Reads without sending anything (a client that only listens for events): the status code
    of the close frame that comes within timeout, None when none comes, 0 when the socket ends
    without one. Event frames on the way are skipped."""
    deadline = time.time() + timeout
    try:
        while time.time() < deadline:
            fr = c.recv_frame(deadline - time.time())
            if fr is None:
                return None
            op, data = fr
            if op == 0x8:
                return int.from_bytes(data[:2], "big") if len(data) >= 2 else 0
    except (ConnectionError, OSError):
        return 0
    return None


def hub_user(hub, *args):
    """payload/scripts/hub_user.sh on the daemon's mock root (its /data and /tmp paths moved
    there, as tests/test_hub_user_sh.py does), run with the host's sh."""
    root = os.path.dirname(os.path.dirname(hub.data_dir))
    tmp = os.path.join(root, "hub_user_tmp")
    os.makedirs(tmp, exist_ok=True)
    text = open(HUB_USER_SH).read()
    text = text.replace('"/tmp/', '"%s/' % tmp)
    text = text.replace("/data/harmony", hub.data_dir)
    script = os.path.join(root, "hub_user.sh")
    with open(script, "w") as f:
        f.write(text)
    return subprocess.run(["sh", script] + list(args), capture_output=True, text=True, timeout=30)


def main():
    global PORT
    print("[-] WebSockets whose credential ended (client %s)" % HOST)
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS}) as hub:
        adm = login("admin", "secret123")
        A = bearer(adm)
        # control sockets: an admin token nobody touches, and the trusted loopback
        keep_tok, _ = make_pat(adm, "Keep")
        keep = open_ws(keep_tok)
        loop = open_ws(host="127.0.0.1")
        check(works(keep) and works(loop), "control sockets work")

        print("[-] 1 session logout")
        s1 = login("admin", "secret123")
        c = open_ws(s1)
        c_listen = open_ws(s1)
        check(works(c), "session socket works before the logout")
        st, _ = call("POST", "/api/auth/logout", None, bearer(s1))
        check(st == 200, "logout (%s)" % st)
        code = listen_close_code(c_listen)
        check(code == 1008, "a socket of that session that only listens gets the 1008 close within 1 s (%s)" % code)
        check(closed(c), "socket of a logged out session is closed, the next command not run")
        check(works(keep), "an unrelated token socket keeps working")

        print("[-] 2 access token deleted")
        tok, tid = make_pat(adm, "HA")
        c = open_ws(tok)
        c_listen = open_ws(tok)
        check(works(c), "token socket works before the delete")
        st, _ = call("DELETE", "/api/auth/tokens?id=%s" % tid, None, A)
        check(st == 200, "token deleted (%s)" % st)
        code = listen_close_code(c_listen)
        check(code == 1008, "a socket of that token that only listens gets the 1008 close within 1 s (%s)" % code)
        code = close_code(c)
        check(code == 1008, "socket of a deleted token is closed with code 1008 (%s)" % code)

        print("[-] 3 account deleted")
        gs = login("guest", "guestpass")
        gtok, _ = make_pat(gs, "guest app", "user")
        c_sess = open_ws(gs)
        c_pat = open_ws(gtok)
        c_basic = open_ws(headers={"Authorization": "Basic Z3Vlc3Q6Z3Vlc3RwYXNz"})  # guest:guestpass
        check(works(c_sess) and works(c_pat) and works(c_basic), "guest sockets work before the delete")
        st, _ = call("DELETE", "/api/users", {"username": "guest"}, A)
        check(st == 200, "guest deleted (%s)" % st)
        check(closed(c_sess), "session socket of a deleted account is closed")
        check(closed(c_pat), "token socket of a deleted account is closed")
        check(closed(c_basic), "password (Basic) socket of a deleted account is closed")

        print("[-] 4 account demoted (admin -> user)")
        bs = login("boss", "bosspass1")
        btok, _ = make_pat(bs, "boss token")
        c_sess = open_ws(bs)
        c_pat = open_ws(btok)
        c_basic = open_ws(headers={"Authorization": "Basic Ym9zczpib3NzcGFzczE="})  # boss:bosspass1
        r = answer(c_pat, "update_status")
        check(isinstance(r, dict) and r.get("code") != 403, "admin token may run an admin action before", str(r))
        r = answer(c_basic, "update_status")
        check(isinstance(r, dict) and r.get("code") != 403, "admin Basic socket may run an admin action before", str(r))
        st, _ = call("POST", "/api/users", {"username": "boss", "role": "user"}, A)
        check(st == 200, "boss demoted (%s)" % st)
        check(closed(c_sess), "session socket of a demoted account is closed (the session ended)")
        r = answer(c_pat, "update_status")
        check(isinstance(r, dict) and r.get("code") == 403,
              "token socket of a demoted account loses the admin action, as over REST", str(r))
        check(works(c_pat), "and keeps the user rights (the token is still valid over REST)")
        r = answer(c_basic, "update_status")
        check(isinstance(r, dict) and r.get("code") == 403,
              "Basic socket of a demoted account loses the admin action (the password is still valid)", str(r))
        check(works(c_basic), "and keeps the user rights")
        st, _ = call("POST", "/api/users", {"username": "boss", "role": "admin"}, A)
        check(st == 200, "boss promoted again (%s)" % st)
        r = answer(c_pat, "update_status")
        check(isinstance(r, dict) and r.get("code") == 403,
              "the token socket is not raised in place after the promotion", str(r))
        r = answer(c_basic, "update_status")
        check(isinstance(r, dict) and r.get("code") == 403,
              "the Basic socket is not raised in place after the promotion", str(r))
        st, _ = call("POST", "/api/users", {"username": "boss", "role": "user"}, A)
        check(st == 200, "boss demoted again for the next cases (%s)" % st)

        print("[-] 5 new password")
        cs = login("carol", "carolpass")
        ctok, _ = make_pat(cs, "carol token")
        c_sess = open_ws(cs)
        c_pat = open_ws(ctok)
        c_basic = open_ws(headers={"Authorization": "Basic Y2Fyb2w6Y2Fyb2xwYXNz"})  # carol:carolpass
        st, _ = call("POST", "/api/users", {"username": "carol", "password": "newpass99"}, A)
        check(st == 200, "carol has a new password (%s)" % st)
        check(closed(c_sess), "session socket of an account with a new password is closed")
        check(closed(c_basic), "Basic socket with the old password is closed")
        check(works(c_pat), "token socket of that account keeps working (tokens survive a password change)")

        print("[-] 6 authentication off, then on")
        s6 = login("admin", "secret123")
        c_sess = open_ws(s6)
        a6_tok, _ = make_pat(adm, "admin app 6")
        u6_tok, _ = make_pat(adm, "user app 6", "user")
        u_before = open_ws(u6_tok)
        st, _ = call("POST", "/api/users", {"username": "admin", "auth_enabled": False}, A)
        check(st == 200, "authentication off (%s)" % st)
        check(works(c_sess), "with authentication off the socket stays (every client is admin now)")
        r = answer(u_before, "update_status")
        check(isinstance(r, dict) and r.get("code") == 403,
              "a user token socket opened before is not raised to admin while it is off", str(r))
        anon = open_ws()
        check(works(anon), "a socket opened while authentication is off works")
        # valid credentials sent while it is off are kept with the socket (not "authentication off")
        off_pat_q = open_ws(a6_tok)
        off_pat_h = open_ws(headers={"Authorization": "Bearer %s" % u6_tok})
        off_basic = open_ws(headers={"Authorization": "Basic YWRtaW46c2VjcmV0MTIz"})  # admin:secret123
        off_bad = open_ws(headers={"Authorization": "Bearer pat_00000000000000000000000000000000"})
        off_sess = open_ws(login("admin", "any password while off"))
        check(works(off_pat_q) and works(off_pat_h) and works(off_basic) and works(off_bad) and works(off_sess),
              "sockets opened while it is off work")
        st, _ = call("POST", "/api/users", {"username": "admin", "auth_enabled": True})
        check(st == 200, "authentication on again (%s)" % st)
        check(closed(c_sess), "socket of a session ended by the switch is closed")
        check(closed(anon), "socket opened without credentials while it was off is closed")
        check(works(off_pat_q), "socket opened while off with a valid token in ?token= keeps working")
        check(works(off_basic), "socket opened while off with a valid Basic password keeps working")
        check(works(off_pat_h), "socket opened while off with a valid user token header keeps working")
        r = answer(off_pat_h, "update_status")
        check(isinstance(r, dict) and r.get("code") == 403,
              "and has the token's own user role now (admin action refused)", str(r))
        check(closed(off_bad), "socket opened while off with a token that is not valid is closed")
        check(closed(off_sess), "socket of a session made while it was off is closed")
        check(works(loop), "the loopback socket keeps working")
        check(works(keep), "the token socket keeps working through the switches")

        print("[-] 7 unreadable token file moved aside")
        adm = login("admin", "secret123")
        A = bearer(adm)
        tok, _ = make_pat(adm, "doomed")
        c = open_ws(tok)
        check(works(c), "token socket works before")
        with open(os.path.join(hub.data_dir, "config", "tokens.json"), "w") as f:
            f.write("{ cut")
        st, r = call("POST", "/api/auth/tokens-reset", {"confirm": True}, A)
        check(st == 200, "token file reset (%s)" % st, str(r))
        check(closed(c), "socket of a token lost with the file is closed")
        check(closed(keep), "the other token socket is closed too")
        check(works(loop), "the loopback socket keeps working")

        print("[-] 8 session replaced (all %d session slots taken by newer logins)" % 32)
        old_s = login("admin", "secret123")
        c = open_ws(old_s)
        check(works(c), "session socket works before")
        time.sleep(1.1)  # a login replaces the oldest session seen before the current second
        for _ in range(33):
            st, _ = call("POST", "/api/auth/token", {"username": "admin", "password": "secret123"})
        st, _ = call("GET", "/api/status", None, bearer(old_s))
        check(st == 401, "the oldest session no longer works over REST (%s)" % st)
        check(closed(c), "its socket is closed")

        print("[-] 9 admin password changed with the system action")
        s9 = login("admin", "secret123")
        c = open_ws(s9)
        check(works(c), "session socket works before")
        st, r = call("POST", "/api/system-action", {"action": "auth", "authPassword": "secret456"}, bearer(s9))
        check(st == 200, "admin password changed (%s)" % st, str(r))
        check(closed(c), "session socket of the admin is closed")
        check(works(loop), "the loopback socket keeps working")

        print("[-] 12 a session used only over its WebSocket counts as used")
        # A login replaces the session used least recently (whole seconds, older than the current
        # one; case 9 set the admin password secret456): fill all 32 slots in one second, then A (socket only), B (REST only), a frame on
        # A, and 31 more logins: the 30 fills go, then the one used least recently
        time.sleep(1.1)
        for _ in range(32):
            call("POST", "/api/auth/token", {"username": "admin", "password": "secret456"})
        time.sleep(1.1)
        sa = login("admin", "secret456")
        ca = open_ws(sa)
        time.sleep(1.1)
        sb = login("admin", "secret456")
        time.sleep(1.1)
        check(works(ca), "socket of A works (a frame on it, its only use)")
        time.sleep(1.1)
        for _ in range(31):
            call("POST", "/api/auth/token", {"username": "admin", "password": "secret456"})
        st, _ = call("GET", "/api/status", None, bearer(sb))
        check(st == 401, "B, used last over REST before A's frame, is the one replaced (%s)" % st)
        check(works(ca), "A's socket keeps working: its frame counted as use of its session")

    print("[-] 10 account removed outside the API (users.json edited by hand)")
    PORT = 8959
    log10 = tempfile.NamedTemporaryFile(prefix="ws_session_end_", suffix=".log", delete=False).name
    with HubHarness(port=PORT, host=HOST, log_path=log10, extra_config_files={"users.json": USERS}) as hub:
        gs = login("guest", "guestpass")
        gtok, _ = make_pat(gs, "guest app", "user")
        c = open_ws(gtok)
        other = open_ws(login("admin", "secret123"))
        b_sess = login("boss", "bosspass1")
        c_boss = open_ws(b_sess)
        check(works(c) and works(other) and works(c_boss), "sockets work before")
        path = os.path.join(hub.data_dir, "config", "users.json")
        with open(path) as f:
            cur = json.load(f)
        # the file as the daemon wrote it (digests only): reading it back changes nothing, so
        # only the daemon noticing the outside change closes the socket within the minute; boss
        # is demoted in the same edit (the API would end boss's sessions)
        cur["users"] = [u for u in cur["users"] if u.get("username") != "guest"]
        for u in cur["users"]:
            if u.get("username") == "boss":
                u["role"] = "user"
        check(all("password" not in u for u in cur["users"]), "users.json holds digests only")
        with open(path + ".tmp", "w") as f:
            json.dump(cur, f)
        os.rename(path + ".tmp", path)
        code = listen_close_code(c)
        check(code == 1008, "token socket of an account removed from the file is closed at once (%s)" % code)
        check(works(other), "a session socket of another account keeps working")
        st, _ = call("GET", "/api/status", None, bearer(gtok))
        check(st == 401, "the token of the removed account is refused over REST (%s)" % st)
        check(closed(c_boss), "the session socket of the account demoted in the file is closed")
        st, _ = call("GET", "/api/status", None, bearer(b_sess))
        check(st == 401, "and that session is refused over REST, as after a demotion over the API (%s)" % st)

        print("[-] 16 accounts replaced by an import (POST /import, a bundle with a users section)")
        a16 = login("admin", "secret123")
        c_admin = open_ws(a16)
        c_carol = open_ws(headers={"Authorization": "Basic Y2Fyb2w6Y2Fyb2xwYXNz"})  # carol:carolpass
        c_boss_b = open_ws(headers={"Authorization": "Basic Ym9zczpib3NzcGFzczE="})  # boss:bosspass1
        check(works(c_admin) and works(c_carol) and works(c_boss_b), "sockets work before the import")
        with open(path) as f:
            cur = json.load(f)
        kept = [u for u in cur["users"] if u.get("username") in ("admin", "carol")]  # boss is not in the bundle
        bundle = {"users": {"auth_enabled": True, "users": kept}}
        st, r = call("POST", "/import", {"target": "all", "payload": bundle}, bearer(a16))
        check(st == 200, "bundle imported (%s)" % st, str(r))
        check(closed(c_admin), "a session socket is closed (an import ends every session)")
        st, _ = call("GET", "/api/status", None, bearer(a16))
        check(st == 401, "that session is refused over REST (%s)" % st)
        check(closed(c_boss_b), "the Basic socket of an account the import removed is closed")
        check(works(c_carol), "the Basic socket of an account the import kept with its password keeps working")
    with open(log10) as f:
        log_text = f.read()
    os.unlink(log10)
    check("its access token ended" in log_text and "its session ended" in log_text
          and "its password of account boss ended" in log_text,
          "the log says which credential of each closed client ended")
    check("hht_" not in log_text and "pat_" not in log_text, "and has no token in it")

    print("[-] 14 the periodic check alone (sessions of 1 s, every client checked every 2 s)")
    PORT = 8965
    with HubHarness(port=PORT, host=HOST, env={"HARMONY_TEST_SESSION_TTL_S": "1", "HARMONY_TEST_WS_RECHECK_S": "2"},
                    extra_config_files={"users.json": USERS}):
        c = open_ws(login("admin", "secret123"))
        # nothing moves the generation (no frame, no login, no file write): only the pass that
        # checks every client every period sees the session ran out
        code = listen_close_code(c, 4.5)
        check(code == 1008, "a socket that only listens is closed by the periodic check once its session ran out (%s)" % code)

    print("[-] 15 hub_user.sh run while the daemon runs (authentication off, then on from the shell)")
    PORT = 8967
    users_off = dict(USERS, auth_enabled=False)
    with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": users_off}) as hub:
        call("GET", "/api/status")  # the daemon reads the accounts (and stores them as digests)
        # while it is off any name and password give a session: here under an existing name
        s_off = login("admin", "not the password")
        c_off = open_ws(s_off)
        c_basic = open_ws(headers={"Authorization": "Basic YWRtaW46c2VjcmV0MTIz"})  # admin:secret123
        check(works(c_off) and works(c_basic), "sockets opened while authentication is off work")
        r = hub_user(hub, "enable-auth")
        check(r.returncode == 0, "hub_user.sh enable-auth", r.stdout + r.stderr)
        code = listen_close_code(c_off)
        check(code == 1008, "the socket of a session made while it was off is closed at once (%s)" % code)
        st, _ = call("GET", "/api/status", None, bearer(s_off))
        check(st == 401, "that session is refused over REST too (%s)" % st)
        check(works(c_basic), "a socket opened while off with a valid password keeps working")
        # a new password from the shell ends the account's sessions, as the API does
        s_on = login("admin", "secret123")
        c_on = open_ws(s_on)
        check(works(c_on), "a session made while it is on works")
        r = hub_user(hub, "set-admin", "admin", "newsecret1")
        check(r.returncode == 0, "hub_user.sh set-admin with a new password", r.stdout + r.stderr)
        code = listen_close_code(c_on)
        check(code == 1008, "its socket is closed at once (%s)" % code)
        st, _ = call("GET", "/api/status", None, bearer(s_on))
        check(st == 401, "and the session is refused over REST (%s)" % st)
        check(closed(c_basic), "the Basic socket with the old password is closed")

    print("[-] 11 credential ended while the upgrade is under way (test build waits 1 s in it)")
    PORT = 8961
    with HubHarness(port=PORT, host=HOST, env={"HARMONY_TEST_WS_UPGRADE_DELAY_MS": "1000"},
                    extra_config_files={"users.json": USERS}):
        s11 = login("admin", "secret123")
        res = {}

        def upgrade():
            try:
                res["c"] = WsClient(HOST, PORT, "/ws?token=%s" % s11, timeout=3.0)
            except (WsHandshakeError, OSError) as e:
                res["e"] = e

        th = threading.Thread(target=upgrade)
        th.start()
        time.sleep(0.15)  # inside the wait: the role was given, the client is not registered yet
        st, _ = call("POST", "/api/auth/logout", None, bearer(s11))
        check(st == 200, "logout during the upgrade (%s)" % st)
        th.join(5.0)
        c = res.get("c")
        check(c is not None, "the upgrade was answered (the check had passed)", str(res.get("e")))
        if c is not None:
            texts, code = listen_frames(c, 1.5)
            check(texts == 0, "no snapshot and no event for it (%d text frame(s))" % texts)
            check(code == 1008, "it is closed with 1008 right after the registration (%s)" % code)
        ok = open_ws(login("admin", "secret123"))
        check(works(ok), "an upgrade whose credential stays valid works")

    print("[-] 13 sessions that run out (test build: sessions last 1 s)")
    PORT = 8963
    # expiry is checked in whole seconds: a 1 s session has run out at most 2 s after the login
    with HubHarness(port=PORT, host=HOST, env={"HARMONY_TEST_SESSION_TTL_S": "1"},
                    extra_config_files={"users.json": USERS}):
        # the first login of this daemon takes slot 0; once it ran out the next login reuses it
        s_old = login("admin", "secret123")
        c_old = open_ws(s_old)
        time.sleep(2.2)
        login("admin", "secret123")
        code = listen_close_code(c_old)
        check(code == 1008, "a socket that only listens is closed when its expired session's slot is reused (%s)" % code)
        s13 = login("admin", "secret123")
        c = open_ws(s13)
        check(works(c), "session socket works while the session runs")
        time.sleep(2.2)
        # no REST call with it first: that would end the session and move the generation
        check(closed(c), "a command after the session ran out is not run and the socket closes")

    print("\n%s" % ("%d check(s) failed" % failed if failed else "all WebSocket session end checks passed"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
