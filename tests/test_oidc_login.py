#!/usr/bin/env python3
"""
OpenID Connect login (payload/source/http_oidc.c) against hub_daemon_test with authentication on
and a small provider on 127.0.0.1 (plain HTTP, which only the test build accepts). The browser's
part (following redirects, sending the fragment to the web UI) is done by hand.

 1  not offered while unset (GET /api/auth/providers); GET/PUT /api/auth/oidc/config is admin only, the secret is never
    returned, bad settings are refused
 2  a full login: login -> provider (PKCE S256, Basic client secret checked there) -> callback ->
    handoff -> a session token that /api/auth/me knows as oidc:<name>, admin by its group
 3  the handoff code is good once, and the session token is never in a URL
 4  an operator by its realm role: user role, no access tokens for an OIDC session
 5  refused logins: unknown state, the state used twice, access_denied, a wrong nonce from the
    provider, no role, wrong issuer in the discovery document
 6  the callback is let through the cross-site check, other routes are not
 7  changing the settings ends the sessions of the old ones; switching authentication off hides it
 8  a callback longer than the 255 bytes http_server.c keeps of the request target: Keycloak's
    state, session_state, iss and a code of about 100 characters, and a code of 700
 9  a slow or failing provider cannot hold the HTTP workers: a failed discovery is not tried
    again for 30 s, and while one runs the other logins fail at once instead of waiting
10  the callback needs the cookie /login set in the same browser (login CSRF): without it, or
    with another login's, it fails and the login stays usable; the callback clears it
"""

import base64
import hashlib
import json
import os
import socket
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness  # noqa: E402

PORT = 8951
HOST = "127.0.0.2"
CLIENT_ID = "harmony-hub"
CLIENT_SECRET = "s3cr3t:with&chars"
failed = 0

USERS = {
    "auth_enabled": True,
    "users": [
        {"username": "admin", "password": "secret123", "role": "admin"},
    ],
}


def check(cond, name, detail=""):
    global failed
    if cond:
        print("  PASS %s" % name)
    else:
        failed += 1
        print("  FAIL %s %s" % (name, detail))


def b64url(data):
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode()


class Provider:
    """Discovery, authorization (codes handed out by the test) and token endpoint"""

    def __init__(self):
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), self._handler())
        self.port = self.server.server_address[1]
        self.issuer = "http://127.0.0.1:%d/realms/home" % self.port
        self.discovery_issuer = None   # set to answer with another issuer
        self.codes = {}                # code -> dict(challenge, nonce, claims, redirect_uri)
        self.token_requests = []
        self.nonce_override = None
        self.discovery_count = 0
        self.discovery_status = 200
        self.discovery_delay = 0
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def stop(self):
        self.server.shutdown()

    def issue_code(self, auth_url, claims, code=None):
        q = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(auth_url).query))
        code = code or b64url(os.urandom(18))
        self.codes[code] = {"challenge": q.get("code_challenge"), "method": q.get("code_challenge_method"),
                            "nonce": q.get("nonce"), "redirect_uri": q.get("redirect_uri"), "claims": claims,
                            "client_id": q.get("client_id"), "scope": q.get("scope")}
        return code, q

    def _handler(self):
        prov = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def _json(self, code, obj):
                data = json.dumps(obj).encode()
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_GET(self):
                if self.path == "/realms/home/.well-known/openid-configuration":
                    prov.discovery_count += 1
                    time.sleep(prov.discovery_delay)
                    if prov.discovery_status != 200:
                        return self._json(prov.discovery_status, {})
                    base = "http://127.0.0.1:%d/realms/home/protocol/openid-connect" % prov.port
                    self._json(200, {"issuer": prov.discovery_issuer or prov.issuer,
                                     "authorization_endpoint": base + "/auth",
                                     "token_endpoint": base + "/token"})
                else:
                    self._json(404, {})

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length", "0"))).decode()
                form = dict(urllib.parse.parse_qsl(body))
                prov.token_requests.append({"form": form, "auth": self.headers.get("Authorization", "")})
                expect = "Basic " + base64.b64encode(
                    ("%s:%s" % (urllib.parse.quote(CLIENT_ID, safe=""),
                                urllib.parse.quote(CLIENT_SECRET, safe=""))).encode()).decode()
                if self.headers.get("Authorization") != expect:
                    return self._json(401, {"error": "invalid_client"})
                entry = prov.codes.pop(form.get("code", ""), None)
                if not entry or form.get("grant_type") != "authorization_code":
                    return self._json(400, {"error": "invalid_grant"})
                verifier = form.get("code_verifier", "")
                if entry["method"] != "S256" or b64url(hashlib.sha256(verifier.encode()).digest()) != entry["challenge"]:
                    return self._json(400, {"error": "invalid_grant", "error_description": "PKCE"})
                if form.get("redirect_uri") != entry["redirect_uri"]:
                    return self._json(400, {"error": "invalid_grant", "error_description": "redirect_uri"})
                now = int(time.time())
                claims = {"iss": prov.issuer, "aud": CLIENT_ID, "sub": "0b1c-77", "exp": now + 300, "iat": now,
                          "nonce": prov.nonce_override or entry["nonce"]}
                claims.update(entry["claims"])
                header = b64url(json.dumps({"alg": "RS256", "kid": "k"}).encode())
                payload = b64url(json.dumps(claims).encode())
                self._json(200, {"access_token": "at", "token_type": "Bearer",
                                 "id_token": "%s.%s.%s" % (header, payload, b64url(b"sig"))})

        return H


def call(method, path, body=None, headers=None):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind((HOST, 0))
    s.settimeout(15)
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
    head, _, body_txt = out.partition(b"\r\n\r\n")
    lines = head.decode("latin-1").split("\r\n")
    try:
        st = int(lines[0].split(" ", 2)[1])
    except (IndexError, ValueError):
        st = 0
    hdrs = {}
    for line in lines[1:]:
        k, _, v = line.partition(":")
        hdrs[k.strip().lower()] = v.strip()
    try:
        parsed = json.loads(body_txt)
    except ValueError:
        parsed = body_txt.decode("utf-8", "replace")
    return st, parsed, hdrs


def admin_token():
    st, r, _ = call("POST", "/api/auth/token", {"username": "admin", "password": "secret123"})
    return r["access_token"]


def bearer(tok):
    return {"Authorization": "Bearer %s" % tok}


def settings(prov, **over):
    s = {"enabled": True, "issuer": prov.issuer, "client_id": CLIENT_ID, "client_secret": CLIENT_SECRET,
         "redirect_uri": "http://%s:%d/api/auth/oidc/callback" % (HOST, PORT),
         "role_claim": "groups", "admin_values": ["hub-admins"], "user_values": ["family"]}
    s.update(over)
    return s


# the browser's cookies for the Hub, as /login and the callback set them
JAR = {}


def keep_cookie(h):
    sc = h.get("set-cookie", "")
    if sc:
        name, _, rest = sc.partition("=")
        value = rest.split(";", 1)[0]
        if "max-age=0" in sc.lower():
            JAR.pop(name, None)
        else:
            JAR[name] = value
    return sc


def start_login():
    st, _, h = call("GET", "/api/auth/oidc/login", headers={"Sec-Fetch-Site": "same-origin"})
    keep_cookie(h)
    return st, h.get("location", "")


def callback(query, cookie=None):
    # the provider's page sends the browser here: a cross-site top-level navigation. cookie: the
    # Cookie header to send instead of the jar's ("" for none)
    if cookie is None:
        cookie = "; ".join("%s=%s" % kv for kv in JAR.items())
    headers = {"Sec-Fetch-Site": "cross-site"}
    if cookie:
        headers["Cookie"] = cookie
    st, _, h = call("GET", "/api/auth/oidc/callback?" + query, headers=headers)
    keep_cookie(h)
    return st, h.get("location", "")


def full_login(prov, claims):
    st, loc = start_login()
    code, q = prov.issue_code(loc, claims)
    st2, back = callback(urllib.parse.urlencode({"code": code, "state": q.get("state", "")}))
    return loc, q, back


def handoff(back):
    code = back.split("oidc_handoff=", 1)[1] if "oidc_handoff=" in back else ""
    return call("POST", "/api/auth/oidc/handoff", {"code": code})


def main():
    prov = Provider()
    try:
        with HubHarness(port=PORT, host=HOST, extra_config_files={"users.json": USERS}):
            adm = admin_token()

            # 1
            st, r, _ = call("GET", "/api/auth/providers")
            check(st == 200 and r.get("providers") == [], "1 not offered while unset", r)
            st, loc = start_login()
            check(st == 302 and loc == "/app/#oidc_error=disabled", "1 login while unset refused", loc)
            st, r, _ = call("GET", "/api/auth/oidc/config")
            check(st == 401, "1 config needs a login", st)
            st, r, _ = call("PUT", "/api/auth/oidc/config", settings(prov, issuer="ftp://x"), bearer(adm))
            check(st == 400 and "issuer" in r.get("error", ""), "1 non-https issuer refused", r)
            st, r, _ = call("PUT", "/api/auth/oidc/config",
                            settings(prov, redirect_uri="http://hub/elsewhere"), bearer(adm))
            check(st == 400 and "redirect_uri" in r.get("error", ""), "1 redirect URI must end in the callback", r)
            st, r, _ = call("PUT", "/api/auth/oidc/config",
                            settings(prov, admin_values=[], user_values=[]), bearer(adm))
            check(st == 400, "1 enabled without any role value refused", r)
            st, r, _ = call("PUT", "/api/auth/oidc/config", settings(prov), bearer(adm))
            check(st == 200 and r.get("usable") is True and r.get("has_client_secret") is True
                  and "client_secret" not in r
                  and r.get("redirect_uri_hint") == "http://%s:%d/api/auth/oidc/callback" % (HOST, PORT),
                  "1 settings saved, secret not returned, the same answer as GET", r)
            st, r, _ = call("GET", "/api/auth/oidc/config", headers=bearer(adm))
            check(st == 200 and "client_secret" not in r and CLIENT_SECRET not in json.dumps(r)
                  and r.get("redirect_uri_hint") == "http://%s:%d/api/auth/oidc/callback" % (HOST, PORT),
                  "1 GET config without the secret, with the redirect URI hint", r)
            st, r, _ = call("PUT", "/api/auth/oidc/config", {"label": "Keycloak"}, bearer(adm))
            check(st == 200 and r.get("has_client_secret") is True and r.get("label") == "Keycloak",
                  "1 a partial change keeps the secret", r)
            st, r, _ = call("GET", "/api/auth/providers")
            check(st == 200 and r.get("providers") == [{"id": "oidc", "label": "Keycloak",
                                                        "login_url": "/api/auth/oidc/login"}],
                  "1 offered once set", r)

            # 2
            loc, q, back = full_login(prov, {"preferred_username": "alice", "groups": ["family", "hub-admins"]})
            check(loc.startswith(prov.issuer + "/protocol/openid-connect/auth?") and q.get("response_type") == "code"
                  and q.get("client_id") == CLIENT_ID and q.get("code_challenge_method") == "S256"
                  and len(q.get("code_challenge", "")) == 43 and q.get("scope") == "openid profile"
                  and len(q.get("state", "")) == 32 and len(q.get("nonce", "")) == 32,
                  "2 authorization request (PKCE S256, state, nonce, scope)", loc)
            req = prov.token_requests[-1] if prov.token_requests else {}
            check(req.get("form", {}).get("code_verifier") and "client_secret" not in req.get("form", {}),
                  "2 token request with verifier, secret only in the Basic header", req)
            check(back.startswith("/app/#oidc_handoff=") and len(back) == len("/app/#oidc_handoff=") + 32,
                  "2 callback redirects with a handoff code", back)
            st, r, _ = handoff(back)
            tok = r.get("access_token", "") if isinstance(r, dict) else ""
            check(st == 200 and tok.startswith("hht_") and r.get("username") == "oidc:alice" and r.get("role") == "admin",
                  "2 handoff gives an admin session", r)
            st, r, _ = call("GET", "/api/auth/me", headers=bearer(tok))
            check(st == 200 and r.get("username") == "oidc:alice" and r.get("role") == "admin", "2 /api/auth/me", r)
            st, r, _ = call("GET", "/api/users", headers=bearer(tok))
            check(st == 200, "2 the OIDC admin reaches an admin route", st)

            # 3
            st, r, _ = handoff(back)
            check(st == 401, "3 handoff code good once", st)
            check(tok not in back and tok not in loc, "3 session token never in a URL")

            # 8
            for n in (98, 700):
                st, loc = start_login()
                long_code = (b64url(os.urandom(n)) * 2)[:n]
                code, q = prov.issue_code(loc, {"preferred_username": "alice", "groups": ["hub-admins"]}, code=long_code)
                qs = urllib.parse.urlencode({"state": q["state"], "session_state": "s" * 24, "iss": prov.issuer,
                                             "code": code})
                st, back = callback(qs)
                st2, r, _ = handoff(back)
                check(st2 == 200 and r.get("username") == "oidc:alice",
                      "8 callback of %d bytes with a %d-character code" % (len(qs), n), back)

            # 4
            st, r, _ = call("PUT", "/api/auth/oidc/config",
                            {"role_claim": "realm_access.roles", "admin_values": ["hub-admin"],
                             "user_values": ["hub-operator"]}, bearer(adm))
            check(st == 200, "4 roles from realm_access.roles", r)
            _, _, back = full_login(prov, {"preferred_username": "kid", "realm_access": {"roles": ["hub-operator"]}})
            st, r, _ = handoff(back)
            utok = r.get("access_token", "") if isinstance(r, dict) else ""
            check(st == 200 and r.get("role") == "user" and r.get("username") == "oidc:kid", "4 operator session", r)
            st, r, _ = call("POST", "/api/auth/tokens", {"name": "x", "role": "user"}, bearer(utok))
            check(st == 409, "4 no access token for an OIDC session", r)
            st, r, _ = call("PUT", "/api/auth/oidc/config", {"label": "x"}, bearer(utok))
            check(st == 403, "4 operator cannot change the settings", st)

            # 5
            st, back = callback("code=abc&state=" + "0" * 32)
            check(back.endswith("#oidc_error=state"), "5 unknown state refused", back)
            st, loc = start_login()
            code, q = prov.issue_code(loc, {"preferred_username": "kid", "realm_access": {"roles": ["hub-operator"]}})
            qs = urllib.parse.urlencode({"code": code, "state": q["state"]})
            callback(qs)
            st, back = callback(qs)
            check(back.endswith("#oidc_error=state"), "5 state good for one callback", back)
            st, loc = start_login()
            q = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(loc).query))
            st, back = callback(urllib.parse.urlencode({"error": "access_denied", "state": q["state"]}))
            check(back.endswith("#oidc_error=denied"), "5 access_denied", back)
            prov.nonce_override = "replayed"
            _, _, back = full_login(prov, {"preferred_username": "kid", "realm_access": {"roles": ["hub-operator"]}})
            prov.nonce_override = None
            check(back.endswith("#oidc_error=id_token"), "5 wrong nonce refused", back)
            _, _, back = full_login(prov, {"preferred_username": "guest", "realm_access": {"roles": ["other"]}})
            check(back.endswith("#oidc_error=no_role"), "5 no role refused", back)
            # a new issuer setting drops the cached discovery; the document then names another
            call("PUT", "/api/auth/oidc/config", {"scopes": "profile email"}, bearer(adm))
            prov.discovery_issuer = "http://127.0.0.1:1/evil"
            st, loc = start_login()
            prov.discovery_issuer = None
            check(loc.endswith("#oidc_error=provider"), "5 discovery with another issuer refused", loc)
            # a failed discovery is not tried again for 30 s (9); saving the settings forgets it
            call("PUT", "/api/auth/oidc/config", {"scopes": "openid profile"}, bearer(adm))

            # 6
            st, r, _ = call("GET", "/api/auth/me", headers=dict(bearer(adm), **{"Sec-Fetch-Site": "cross-site"}))
            check(st == 403, "6 other routes still refuse cross-site requests", st)

            # 7
            _, _, back = full_login(prov, {"preferred_username": "kid", "realm_access": {"roles": ["hub-operator"]}})
            st, r, _ = handoff(back)
            t7 = r.get("access_token", "") if isinstance(r, dict) else ""
            check(call("GET", "/api/auth/me", headers=bearer(t7))[1].get("authenticated") is True,
                  "7 session works before the change")
            time.sleep(1.1)  # a new mtime for the settings file
            call("PUT", "/api/auth/oidc/config", {"user_values": ["family"]}, bearer(adm))
            st, r, _ = call("GET", "/api/auth/me", headers=bearer(t7))
            check(st == 401, "7 session ends with changed settings", r)
            st, r, _ = call("GET", "/api/auth/me", headers=bearer(adm))
            check(r.get("authenticated") is True, "7 password sessions are not affected", r)

            # 9
            call("PUT", "/api/auth/oidc/config", {"scopes": "openid"}, bearer(adm))
            prov.discovery_status = 500
            n0 = prov.discovery_count
            st, loc = start_login()
            check(loc.endswith("#oidc_error=provider") and prov.discovery_count == n0 + 1,
                  "9 discovery fails", (loc, prov.discovery_count - n0))
            prov.discovery_status = 200
            t0 = time.time()
            st, loc = start_login()
            check(loc.endswith("#oidc_error=provider") and prov.discovery_count == n0 + 1 and time.time() - t0 < 2,
                  "9 a failed discovery is not tried again at once", (loc, prov.discovery_count - n0))
            call("PUT", "/api/auth/oidc/config", {"scopes": "openid profile"}, bearer(adm))
            prov.discovery_delay = 3
            n0 = prov.discovery_count
            first = {}
            th = threading.Thread(target=lambda: first.update(loc=start_login()[1]))
            th.start()
            time.sleep(1)
            t0 = time.time()
            st, loc = start_login()
            waited = time.time() - t0
            th.join()
            prov.discovery_delay = 0
            check(loc.endswith("#oidc_error=provider") and waited < 1.5,
                  "9 a login during a running discovery fails at once", (loc, waited))
            check(first.get("loc", "").startswith(prov.issuer + "/protocol/openid-connect/auth?")
                  and prov.discovery_count == n0 + 1, "9 the running discovery ends normally, one fetch",
                  (first, prov.discovery_count - n0))
            st, loc = start_login()
            check(loc.startswith(prov.issuer + "/protocol/openid-connect/auth?"), "9 the next login uses the cache", loc)

            # 10
            st, _, h = call("GET", "/api/auth/oidc/login", headers={"Sec-Fetch-Site": "same-origin"})
            q = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(h.get("location", "")).query))
            sc = keep_cookie(h)
            want = "hng_oidc=" + hashlib.sha256(q.get("state", "").encode()).hexdigest()
            check(sc.startswith(want + ";") and "HttpOnly" in sc and "SameSite=Lax" in sc
                  and "Path=/api/auth/oidc" in sc and "Max-Age=600" in sc, "10 /login sets the cookie", sc)
            code, q = prov.issue_code(h.get("location", ""), {"preferred_username": "alice", "realm_access": {"roles": ["hub-admin"]}})
            qs = urllib.parse.urlencode({"code": code, "state": q["state"]})
            st, back = callback(qs, cookie="")
            check(back == "/app/#oidc_error=state", "10 a callback without the cookie fails", back)
            JAR["hng_oidc"] = want.split("=", 1)[1]
            _, other = start_login()  # another login in another browser: its cookie
            other_cookie = JAR.get("hng_oidc", "")
            JAR["hng_oidc"] = want.split("=", 1)[1]
            st, back2 = callback(qs, cookie="theme=dark; hng_oidc=" + other_cookie)
            check(back2 == "/app/#oidc_error=state", "10 a callback with another login's cookie fails", back2)
            # those two came from other browsers: the one that started the login still has its cookie
            JAR["hng_oidc"] = want.split("=", 1)[1]
            st, back3 = callback(qs)
            st, r, _ = handoff(back3)
            check(back3.startswith("/app/#oidc_handoff=") and st == 200, "10 the right browser still logs in", (back3, r))
            check("hng_oidc" not in JAR, "10 the callback clears the cookie", JAR)


            st, r, _ = call("PUT", "/api/auth/oidc/config", {"enabled": False}, bearer(adm))
            st, r, _ = call("GET", "/api/auth/providers")
            check(r.get("providers") == [], "7 switched off: not offered", r)
    finally:
        prov.stop()

    if failed:
        print("FAIL: %d failure(s)" % failed)
        sys.exit(1)
    print("PASS: 0 failure(s)")


if __name__ == "__main__":
    main()
