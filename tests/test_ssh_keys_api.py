#!/usr/bin/env python3
"""/api/ssh-keys on hub_daemon_test (docs/API.md 11.8, issue #931): who may list, add and remove
root's SSH keys.

1  an admin lists them with its login and with an admin access token
2  adding and removing need an admin logged in with an account: an admin access token gets 403
   (as POST /api/auth/tokens-reset), and the file is left alone
3  an admin session and Basic login add and remove keys; the file has mode 0600
4  an operator (role user) gets 403 on every method
5  while authentication is off, adding and removing answer 403
6  a first key that is not Ed25519 is refused with 409: it would end the password login, and the
   Hub's SSH server takes Ed25519 only
7  requests with no login, or with the Basic password of a user account, sent while authentication
   is turned on, never add a key (the credential and its role are checked again at the change:
   before, about half of such switches let a key in)

The file is a temporary one (HARMONY_AUTHORIZED_KEYS), never the host's.
"""

import base64
import json
import os
import shutil
import socket
import stat
import sys
import tempfile
import threading
import time
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

PORT = 9304
HOST = "127.0.0.2"
failed = 0

USERS = {
    "auth_enabled": True,
    "users": [
        {"username": "admin", "password": "secret123", "role": "admin"},
        {"username": "guest", "password": "guestpass", "role": "user"},
    ],
}
USERS_OFF = dict(USERS, auth_enabled=False)

# public test keys made with ssh-keygen for tests/test_ssh_keys.c
KEY1 = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOlxnKJUyEfORZgIsnWAFutSSY7yDZtKgfWhuslh2NHO first"
FP1 = "SHA256:/LJM77MPUAkXNWDuX7KyN6HF1UBUxLYxoHqGQ+7ac3I"
KEY2 = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAID8ANsRz0sa7zp2505InbtKU6qVC2i43tb+QQjGVxM5r second"
FP2 = "SHA256:hQ3AY11Ww5Smq4oIvxEBjpOGI62UgrEqOSFCzaiwDss"
RSA_KEY = (
    "ssh-rsa "
    "AAAAB3NzaC1yc2EAAAADAQABAAABAQDrCAwYoqBlTcDhOipl8nyaT685+m4v8PDYt5efhayrvSsd9gNpBNN4F6Qhd/QU5AbS"
    "MvtyG1m2ldiHgdY7LXqTYqHxJHesQTM5IAfXxE2uP2IUMopbyA1B2+7AzuXMnXGU3Lct3tYJzj79S7ryQ1lo7x459o2FR9x/"
    "JYZYZbfkhcWxU0MoTL28G3LYm0h+QgzajOJ0ZNMXGei42Wm2LOmHtIxKc3ZUG0LBSFRY1pajgMGJWlBYB/l1bqVmj+W1/8yo"
    "5gBT0/nGOM0sOcRNYvoN2E4ZatolgdwouI/P/N6Bb5c2tbcbVr3RCqSzkCZaynrn5zyrabqScg/sfIYdSaRn"
    " test-rsab2048"
)


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def call(method, path, body=None, headers=None):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind((HOST, 0))
    s.settimeout(4)
    s.connect((HOST, PORT))
    h = {"Host": "%s:%d" % (HOST, PORT)}
    data = b""
    if body is not None:
        data = json.dumps(body).encode()
        h["Content-Type"] = "application/json"
        h["Content-Length"] = str(len(data))
    h.update(headers or {})
    s.sendall(("%s %s HTTP/1.1\r\n" % (method, path) + "".join("%s: %s\r\n" % kv for kv in h.items())
               + "\r\n").encode() + data)
    out = b""
    try:
        while True:
            c = s.recv(65536)
            if not c:
                break
            out += c
    except (socket.timeout, ConnectionResetError):
        pass
    s.close()
    try:
        st = int(out.split(b" ", 2)[1])
    except (IndexError, ValueError):
        st = 0
    try:
        return st, json.loads(out.partition(b"\r\n\r\n")[2])
    except ValueError:
        return st, None


def login(user, pw):
    st, r = call("POST", "/api/auth/token", {"username": user, "password": pw})
    return r.get("access_token") if st == 200 and isinstance(r, dict) else None


def bearer(tok):
    return {"Authorization": "Bearer %s" % tok}


def basic(user, pw):
    return {"Authorization": "Basic " + base64.b64encode(("%s:%s" % (user, pw)).encode()).decode()}


def delete_path(fp):
    return "/api/ssh-keys?fingerprint=" + urllib.parse.quote(fp, safe="")


def read(path):
    with open(path) as f:
        return f.read()


def main():
    tmp = tempfile.mkdtemp(prefix="hh_ssh_keys_")
    keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
    os.makedirs(os.path.dirname(keys))
    with open(keys, "w") as f:
        f.write(KEY1 + "\n")
    env = {"HARMONY_AUTHORIZED_KEYS": keys}
    try:
        with HubHarness(port=PORT, host=HOST, env=env, extra_config_files={"users.json": USERS}):
            sess = login("admin", "secret123")
            check(sess is not None, "admin logs in")
            A = bearer(sess)
            st, r = call("POST", "/api/auth/tokens", {"name": "script", "role": "admin"}, A)
            pat = (r or {}).get("token") if isinstance(r, dict) else None
            check(st == 201 and pat and pat.startswith("pat_"), "admin access token made", str(st))
            P = bearer(pat)

            print("[-] 1  list")
            for name, hdr in (("session", A), ("token", P)):
                st, r = call("GET", "/api/ssh-keys", headers=hdr)
                fps = [k.get("fingerprint") for k in (r or {}).get("keys", [])] if isinstance(r, dict) else []
                check(st == 200 and fps == [FP1] and r.get("auth_enabled") is True and r["keys"][0].get("usable") is True,
                      "1  listed with the admin %s, usable by the SSH server" % name, "%s %s" % (st, r))

            print("[-] 2  no changes with an access token")
            st, r = call("POST", "/api/ssh-keys", {"key": KEY2}, P)
            check(st == 403 and "not a token" in str((r or {}).get("error", "")), "2  add refused with a token",
                  "%s %s" % (st, r))
            st, r = call("DELETE", delete_path(FP1), headers=P)
            check(st == 403 and "not a token" in str((r or {}).get("error", "")), "2  remove refused with a token",
                  "%s %s" % (st, r))
            # the token in another header's value: the auth layer takes it, so it counts as a token
            D = {"X-Note": "Authorization: Bearer %s" % pat}
            st, r = call("POST", "/api/ssh-keys", {"key": KEY2}, D)
            check(st == 403 and "not a token" in str((r or {}).get("error", "")),
                  "2  add refused with the token in another header", "%s %s" % (st, r))
            st, r = call("DELETE", delete_path(FP1), headers=D)
            check(st == 403 and "not a token" in str((r or {}).get("error", "")),
                  "2  remove refused with the token in another header", "%s %s" % (st, r))
            check(read(keys) == KEY1 + "\n", "2  the file is left alone")

            print("[-] 3  changes with an account login")
            st, r = call("POST", "/api/ssh-keys", {"key": KEY2}, A)
            check(st == 201 and (r or {}).get("key", {}).get("fingerprint") == FP2 and r["key"].get("usable") is True,
                  "3  added with the session, usable",
                  "%s %s" % (st, r))
            check(read(keys) == KEY1 + "\n" + KEY2 + "\n", "3  appended to the file")
            check(stat.S_IMODE(os.stat(keys).st_mode) == 0o600, "3  the file has mode 0600")
            st, r = call("POST", "/api/ssh-keys", {"key": KEY2}, A)
            check(st == 409, "3  the same key again is 409", str(st))
            st, r = call("DELETE", delete_path(FP1), headers=basic("admin", "secret123"))
            check(st == 200 and (r or {}).get("fingerprint") == FP1, "3  removed with Basic login", "%s %s" % (st, r))
            st, r = call("DELETE", delete_path(FP2), headers=A)
            check(st == 409, "3  the last key stays", str(st))
            check(read(keys) == KEY2 + "\n", "3  the file holds the second key")

            print("[-] 4  operator")
            G = bearer(login("guest", "guestpass"))
            st, _ = call("GET", "/api/ssh-keys", headers=G)
            check(st == 403, "4  an operator cannot list", str(st))
            st, _ = call("POST", "/api/ssh-keys", {"key": KEY1}, G)
            check(st == 403, "4  an operator cannot add", str(st))

            print("[-] 6  no RSA or ECDSA key first")
            with open(keys, "w") as f:
                f.write("# no key yet\n")
            st, r = call("POST", "/api/ssh-keys", {"key": RSA_KEY}, A)
            check(st == 409 and "Ed25519 key first" in str((r or {}).get("error", "")),
                  "6  an RSA key into a file without an Ed25519 key is 409", "%s %s" % (st, r))
            check(read(keys) == "# no key yet\n", "6  the file is left alone")
            with open(keys, "w") as f:
                f.write(KEY2 + "\n")

        print("[-] 5  authentication off")
        with HubHarness(port=PORT, host=HOST, env=env, extra_config_files={"users.json": USERS_OFF}) as h:
            st, r = call("GET", "/api/ssh-keys")
            check(st == 200 and r.get("auth_enabled") is False, "5  listed", "%s %s" % (st, r))
            st, r = call("POST", "/api/ssh-keys", {"key": KEY1})
            check(st == 403 and "Enable authentication" in str((r or {}).get("error", "")), "5  add refused",
                  "%s %s" % (st, r))
            check(read(keys) == KEY2 + "\n", "5  the file is left alone")

            print("[-] 7  authentication turned on while requests with no admin login arrive")
            users = os.path.join(h.data_dir, "config", "users.json")
            written = 0
            for i in range(20):
                hdr = basic("guest", "guestpass") if i % 2 else {}
                with open(users, "w") as f:
                    json.dump(USERS_OFF, f)
                time.sleep(0.3)
                stop = threading.Event()

                def send():
                    while not stop.is_set():
                        try:
                            call("POST", "/api/ssh-keys", {"key": KEY1}, hdr)
                        except OSError:
                            pass

                senders = [threading.Thread(target=send) for _ in range(4)]
                for t in senders:
                    t.start()
                time.sleep(0.1)
                with open(users, "w") as f:
                    json.dump(USERS, f)
                time.sleep(0.3)
                stop.set()
                for t in senders:
                    t.join()
                written += KEY1 in read(keys)
            check(written == 0, "7  no key added in 20 switches (10 with no login, 10 as a user account)", "added in %d" % written)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    if failed:
        print("[-] %d check(s) failed" % failed)
        sys.exit(1)
    print("[+] all checks passed")


if __name__ == "__main__":
    main()
