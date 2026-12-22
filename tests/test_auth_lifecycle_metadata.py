#!/usr/bin/env python3
"""Benign auth lifecycle checks through the real host daemon HTTP entry point.

Only disposable fixture accounts/data are used. Run in an isolated network namespace
(e.g. Docker --network none); the harness uses mocked hardware and --dry-run.
No household control, provisioning, radio, or firmware update requests are sent.
"""
import base64
import json
import time
import unittest

from hub_harness import HubHarness, _http

HOST = "127.0.0.2"
PORT = 8980
USERS = {
    "auth_enabled": True,
    "users": [
        {"username": "owner", "password": "fixture-owner", "role": "admin"},
        {"username": "operator", "password": "fixture-operator", "role": "user"},
    ],
}
# What this firmware does: a session lasts 24 hours from its creation (AUTH_SESSION_TTL), its
# life is not extended by use, and an access token has no expiry of its own.
LIFECYCLE = {
    "version": 1,
    "session_ttl_seconds": 86400,
    "session_sliding": False,
    "pat_expires": False,
}


def bearer(token):
    return {"Authorization": "Bearer " + token}


class LifecycleMetadata(unittest.TestCase):
    def setUp(self):
        self.hub = HubHarness(port=PORT, host=HOST,
                              extra_config_files={"users.json": USERS})
        self.hub.start()
        self.addCleanup(self.hub.stop)

    def login(self, username="owner"):
        status, reply = self.hub.http_post("/api/auth/token", {
            "username": username, "password": "fixture-" + username,
        })
        self.assertEqual(status, 200)
        self.assertEqual(reply["expires_in"], LIFECYCLE["session_ttl_seconds"])
        return bearer(reply["access_token"])

    def check_me(self, headers, username, role):
        status, reply = self.hub.http_get("/api/auth/me", headers=headers)
        self.assertEqual(status, 200)
        # Check the field set before comparing values. Unexpected credentials
        # must not get included in assertion diagnostics.
        self.assertEqual(set(reply), {
            "ok", "auth_enabled", "authenticated", "username", "role", "lifecycle",
        })
        self.assertIs(reply["ok"], True)
        self.assertIs(reply["auth_enabled"], True)
        self.assertIs(reply["authenticated"], True)
        self.assertEqual(reply["username"], username)
        self.assertEqual(reply["role"], role)
        policy = reply["lifecycle"]
        self.assertEqual(set(policy), set(LIFECYCLE))
        for key, expected in LIFECYCLE.items():
            self.assertIs(type(policy[key]), type(expected))
            self.assertEqual(policy[key], expected)
        return reply

    def test_session_roles_and_legacy_projection(self):
        for username, role in (("owner", "admin"), ("operator", "user")):
            with self.subTest(role=role):
                reply = self.check_me(self.login(username), username, role)
                legacy = {key: value for key, value in reply.items() if key != "lifecycle"}
                self.assertEqual(legacy, {
                    "ok": True, "auth_enabled": True, "authenticated": True,
                    "username": username, "role": role,
                })

    def test_existing_basic_account_flow(self):
        credential = base64.b64encode(b"operator:fixture-operator").decode()
        self.check_me({"Authorization": "Basic " + credential}, "operator", "user")

    def test_own_pat_creation_probe_and_revocation(self):
        account = self.login("operator")
        status, created = self.hub.http_post("/api/auth/tokens", {
            "name": "Lifecycle fixture", "role": "user",
        }, headers=account)
        self.assertEqual(status, 201)
        token = bearer(created["token"])
        self.check_me(token, "pat:Lifecycle fixture", "user")
        status, _ = _http(HOST, PORT, "DELETE",
                          "/api/auth/tokens?id=" + created["id"], None, account, 3)
        self.assertEqual(status, 200)
        status, reply = self.hub.http_get("/api/auth/me", headers=token)
        self.assertEqual(status, 401)
        self.assertNotIn("lifecycle", reply)
        self.check_me(account, "operator", "user")

    def test_logout_ends_session(self):
        session = self.login()
        self.check_me(session, "owner", "admin")
        status, _ = self.hub.http_post("/api/auth/logout", {}, headers=session)
        self.assertEqual(status, 200)
        status, reply = self.hub.http_get("/api/auth/me", headers=session)
        self.assertEqual(status, 401)
        self.assertNotIn("lifecycle", reply)

    def test_logout_is_local_to_one_session(self):
        first = self.login("operator")
        second = self.login("operator")
        status, created = self.hub.http_post("/api/auth/tokens", {
            "name": "Other client", "role": "user",
        }, headers=first)
        self.assertEqual(status, 201)
        remembered = bearer(created["token"])
        status, _ = self.hub.http_post("/api/auth/logout", {}, headers=first)
        self.assertEqual(status, 200)
        status, _ = self.hub.http_get("/api/auth/me", headers=first)
        self.assertEqual(status, 401)
        self.check_me(second, "operator", "user")
        self.check_me(remembered, "pat:Other client", "user")

    def test_missing_session_uses_existing_auth_guard(self):
        status, reply = self.hub.http_get("/api/auth/me")
        self.assertEqual(status, 401)
        self.assertNotIn("lifecycle", reply)

    def test_operator_management_refusal_preserves_session(self):
        session = self.login("operator")
        status, _ = self.hub.http_get("/api/users", headers=session)
        self.assertEqual(status, 403)
        self.check_me(session, "operator", "user")


class LifecycleModes(unittest.TestCase):
    def test_expected_session_expiry(self):
        # This is an existing TEST_HARNESS-only clock fixture, never a production setting.
        with HubHarness(port=PORT, host=HOST,
                        env={"HARMONY_TEST_SESSION_TTL_S": "1"},
                        extra_config_files={"users.json": USERS}) as hub:
            status, reply = hub.http_post("/api/auth/token", {
                "username": "operator", "password": "fixture-operator",
            })
            self.assertEqual(status, 200)
            session = bearer(reply["access_token"])
            status, me = hub.http_get("/api/auth/me", headers=session)
            self.assertEqual(status, 200)
            # Metadata is the production policy, not this test-only shortened lifetime.
            self.assertEqual(me["lifecycle"], LIFECYCLE)
            time.sleep(2.1)
            status, reply = hub.http_get("/api/auth/me", headers=session)
            self.assertEqual(status, 401)
            self.assertNotIn("lifecycle", reply)
            # Explicit sign-in after expiry, using a new temporary session.
            status, fresh = hub.http_post("/api/auth/token", {
                "username": "operator", "password": "fixture-operator",
            })
            self.assertEqual(status, 200)
            status, me = hub.http_get("/api/auth/me", headers=bearer(fresh["access_token"]))
            self.assertEqual(status, 200)
            self.assertEqual(me["role"], "user")

    def test_auth_disabled_preserves_existing_fields(self):
        users = dict(USERS, auth_enabled=False)
        with HubHarness(port=PORT, host=HOST,
                        extra_config_files={"users.json": users}) as hub:
            status, reply = hub.http_get("/api/auth/me")
            self.assertEqual(status, 200)
            self.assertEqual(reply, {
                "ok": True, "auth_enabled": False, "authenticated": True,
                "username": "admin", "role": "admin", "lifecycle": LIFECYCLE,
            })


if __name__ == "__main__":
    unittest.main(verbosity=2)
