#!/usr/bin/env python3
"""payload/scripts/hub_user.sh on the host.

The script's /data and /tmp paths are moved into a temporary directory and the
copy runs with the host's sh. Checks that turning auth off and on again keeps
the accounts, that enable-auth refuses without an account, and that accounts
written by hub_daemon (users.json only, conf "# auth disabled") survive.
"""

from __future__ import annotations

import json
import pathlib
import subprocess
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = REPO_DIR / "payload" / "scripts" / "hub_user.sh"
# hub_rf's retained remote images (both, rf_ota.h), their manifest and channel records
RETAINED_REMOTE = ("remote_ui.ota.gz", "remote_manifest.json", "remote_manifest.json.sig", "remote_ui.ota.channel",
                   "remote_ui-shared.ota.gz", "remote_ui-shared.ota.channel")

HA1_ADMIN = "a" * 64
HA1_GUEST = "b" * 64

# Same layout as cJSON_Print() in save_user_accounts() (hub_daemon)
DAEMON_USERS_JSON = (
    '{\n\t"auth_enabled":\tfalse,\n\t"realm":\t"Harmony Hub",\n\t"users":\t[{\n'
    f'\t\t\t"username":\t"admin",\n\t\t\t"ha1":\t"{HA1_ADMIN}",\n\t\t\t"role":\t"admin"\n'
    "\t\t}, {\n"
    f'\t\t\t"username":\t"guest",\n\t\t\t"ha1":\t"{HA1_GUEST}",\n\t\t\t"role":\t"user"\n'
    "\t\t}]\n}"
)


class HubUserScript(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        (self.root / "tmp").mkdir()
        text = SCRIPT.read_text()
        # /tmp first: the temporary root itself may be under /tmp
        text = text.replace('"/tmp/', f'"{self.root}/tmp/')
        text = text.replace("/data/harmony", str(self.root / "data" / "harmony"))
        self.script = self.root / "hub_user.sh"
        self.script.write_text(text)
        self.users_json = self.root / "data" / "harmony" / "config" / "users.json"
        self.auth_conf = self.root / "data" / "harmony" / "webui_auth.conf"

    def tearDown(self):
        self.tmp.cleanup()

    def run_cmd(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(["sh", str(self.script), *args], capture_output=True, text=True, timeout=30)

    def users(self) -> dict:
        return json.loads(self.users_json.read_text())

    def names(self) -> list[str]:
        return [u["username"] for u in self.users()["users"]]

    def test_disable_then_enable_keeps_accounts(self):
        self.assertEqual(self.run_cmd("set-admin", "admin", "secret").returncode, 0)
        self.assertEqual(self.run_cmd("add-user", "guest", "pw").returncode, 0)
        ha1_before = {u["username"]: u["ha1"] for u in self.users()["users"]}

        r = self.run_cmd("disable-auth")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertFalse(self.users()["auth_enabled"])
        self.assertEqual(self.names(), ["admin", "guest"])

        r = self.run_cmd("list")
        self.assertIn("Username: admin", r.stdout)
        self.assertIn("Authentication is DISABLED", r.stdout)

        r = self.run_cmd("enable-auth")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertTrue(self.users()["auth_enabled"])
        self.assertEqual({u["username"]: u["ha1"] for u in self.users()["users"]}, ha1_before)
        self.assertIn("admin:" + ha1_before["admin"] + ":admin", self.auth_conf.read_text())

    def _dev_channel(self, value: str) -> None:
        d = self.root / "data" / "harmony"
        (d / "config").mkdir(parents=True, exist_ok=True)
        for name, text in (("update_channel", value + "\n"), ("update_channel_switch", value + "\n"),
                           ("latest_version", "4.0.0.58\n"), ("update_available.flag", ""),
                           ("update_state.conf", "source=x\n")):
            (d / name).write_text(text)
        for name in RETAINED_REMOTE:
            (self.root / "tmp" / name).write_text("x")

    def _dev_left(self) -> list[str]:
        d = self.root / "data" / "harmony"
        names = [n for n in ("update_channel", "update_channel_switch", "latest_version", "update_available.flag",
                             "update_state.conf") if (d / n).exists()]
        return names + [n for n in RETAINED_REMOTE if (self.root / "tmp" / n).exists()]

    def test_disable_auth_drops_a_development_channel(self):
        """With authentication off every LAN client is an admin: a development update channel goes
        back to stable, as hub_daemon does (channel, marker, last check, retained remote image)"""
        self.assertEqual(self.run_cmd("set-admin", "admin", "secret").returncode, 0)
        self._dev_channel("pr:317")
        r = self.run_cmd("disable-auth")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual(self._dev_left(), [], r.stdout)
        self.assertIn("update channel pr:317 set back to stable", r.stdout)

    def test_disable_auth_on_stable_says_nothing(self):
        """No channel file (stable): disable-auth prints no shell error"""
        self.assertEqual(self.run_cmd("set-admin", "admin", "secret").returncode, 0)
        r = self.run_cmd("disable-auth")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual(r.stderr, "")
        self.assertNotIn("update channel", r.stdout)

    def test_disable_auth_keeps_beta(self):
        self.assertEqual(self.run_cmd("set-admin", "admin", "secret").returncode, 0)
        ch = self.root / "data" / "harmony" / "update_channel"
        ch.write_text("beta\n")
        self.assertEqual(self.run_cmd("disable-auth").returncode, 0)
        self.assertEqual(ch.read_text(), "beta\n")

    def test_auth_on_keeps_a_development_channel(self):
        self._dev_channel("nightly")
        self.assertEqual(self.run_cmd("set-admin", "admin", "secret").returncode, 0)
        self.assertEqual(self.run_cmd("add-user", "guest", "pw").returncode, 0)
        self.assertEqual(len(self._dev_left()), 5 + len(RETAINED_REMOTE))

    def test_deleting_the_last_account_drops_a_development_channel(self):
        (self.root / "data" / "harmony").mkdir(parents=True, exist_ok=True)
        self.auth_conf.write_text("guest:" + HA1_GUEST + ":user\n")
        self._dev_channel("branch:fix-x")
        r = self.run_cmd("delete", "guest")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertFalse(self.users()["auth_enabled"])
        self.assertEqual(self._dev_left(), [], r.stdout)

    def test_disable_twice_keeps_accounts(self):
        self.run_cmd("set-admin", "admin", "secret")
        self.run_cmd("disable-auth")
        self.run_cmd("disable-auth")
        self.assertEqual(self.names(), ["admin"])

    def test_enable_without_accounts_refused(self):
        r = self.run_cmd("enable-auth")
        self.assertNotEqual(r.returncode, 0)
        self.assertNotIn("ENABLED", r.stdout)
        # Comment-only conf, as left by hub_daemon with auth off and no accounts
        self.auth_conf.parent.mkdir(parents=True, exist_ok=True)
        self.auth_conf.write_text("# auth disabled\n")
        r = self.run_cmd("enable-auth")
        self.assertNotEqual(r.returncode, 0)
        self.assertNotIn("ENABLED", r.stdout)
        if self.users_json.exists():
            self.assertFalse(self.users()["auth_enabled"] and not self.users()["users"])

    def test_accounts_written_by_daemon(self):
        self.users_json.parent.mkdir(parents=True, exist_ok=True)
        self.users_json.write_text(DAEMON_USERS_JSON)
        self.auth_conf.write_text("# auth disabled\n")

        r = self.run_cmd("enable-auth")
        self.assertEqual(r.returncode, 0, r.stdout)
        u = self.users()
        self.assertTrue(u["auth_enabled"])
        self.assertEqual(
            [(x["username"], x["ha1"], x["role"]) for x in u["users"]],
            [("admin", HA1_ADMIN, "admin"), ("guest", HA1_GUEST, "user")],
        )

    def test_add_user_while_disabled_keeps_others(self):
        self.users_json.parent.mkdir(parents=True, exist_ok=True)
        self.users_json.write_text(DAEMON_USERS_JSON)
        self.auth_conf.write_text("# auth disabled\n")
        self.assertEqual(self.run_cmd("add-user", "kid", "pw").returncode, 0)
        self.assertEqual(self.names(), ["admin", "guest", "kid"])

    def test_missing_hash_tool_refused(self):
        # a PATH with the tools the script needs, but no sha256sum
        import os
        import shutil
        bindir = self.root / "bin"
        bindir.mkdir()
        for tool in ("awk", "mv", "rm", "cp", "grep", "cat", "mkdir", "tr"):
            path = shutil.which(tool)
            if path:
                (bindir / tool).symlink_to(path)
        r = subprocess.run(["/bin/sh", str(self.script), "set-admin", "admin", "secret"],
                           capture_output=True, text=True, timeout=30, env=dict(os.environ, PATH=str(bindir)))
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertNotIn("configured", r.stdout)
        self.assertFalse(self.users_json.exists())
        self.assertFalse(self.auth_conf.exists() and self.auth_conf.read_text().strip())

    def test_delete_last_account(self):
        self.auth_conf.parent.mkdir(parents=True, exist_ok=True)
        self.auth_conf.write_text(f"guest:{HA1_GUEST}:user\n")
        r = self.run_cmd("delete", "guest")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertNotIn("guest", self.auth_conf.read_text())
        self.assertEqual(self.users()["users"], [])
        self.assertFalse(self.users()["auth_enabled"], "no account left: authentication off")

    def test_set_admin_keeps_other_admins(self):
        self.auth_conf.parent.mkdir(parents=True, exist_ok=True)
        self.auth_conf.write_text(f"a1:{HA1_ADMIN}:admin\na2:{HA1_GUEST}:admin\n")
        self.assertEqual(self.run_cmd("set-admin", "bob", "secret").returncode, 0)
        self.assertEqual(self.names(), ["a1", "a2", "bob"])
        self.assertEqual(self.run_cmd("set-admin", "a2", "newpw").returncode, 0)
        users = {u["username"]: u for u in self.users()["users"]}
        self.assertEqual(sorted(users), ["a1", "a2", "bob"])
        self.assertNotEqual(users["a2"]["ha1"], HA1_GUEST, "the password of a2 changed")

    def test_email_user_names_accepted(self):
        for name in ("user@example.com", "user+home@example.com", "x" * 63):
            r = self.run_cmd("add-user", name, "pw")
            self.assertEqual(r.returncode, 0, f"{name}: {r.stdout} {r.stderr}")
            self.assertIn(name, self.names())

    def test_bad_user_names_refused(self):
        for name in ('bad"name', "a:b", "has space", "x" * 64):
            r = self.run_cmd("add-user", name, "pw")
            self.assertNotEqual(r.returncode, 0, name)
        self.assertFalse(self.users_json.exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
