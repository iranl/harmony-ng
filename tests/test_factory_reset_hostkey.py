#!/usr/bin/env python3
"""tools/factory_reset.py: every ssh login of a Hub reset uses the shared host key policy.

The login that sends the reset script had no host key options, so ssh used the default
known_hosts, where the device is not recorded, and BatchMode (which the tool always passes)
refused it ("Host key verification failed"): the reset never started, for a Hub and for a remote.
The tool runs as a subprocess with a fake ssh first in PATH that logs every argument it was given
(no network, nothing reset).
"""

from __future__ import annotations

import os
import pathlib
import subprocess
import sys
import tempfile
import unittest

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
TOOL = REPO_DIR / "tools" / "factory_reset.py"
HUB = "10.9.9.9"
REMOTE = "10.9.9.8"

FAKE_SSH = """#!/bin/sh
printf '%s\\n' "$*" >> "$FAKE_DIR/calls"
for last; do :; done
case "$last" in
  "uname -m") echo "$FAKE_MACHINE" ;;
  "uname -m; uname -r") printf '%s\n2.6.31\n' "$FAKE_MACHINE" ;;
  *factory-reset-steps-done*|*factory_reset.sh*)
    cat > /dev/null
    echo "factory-reset-steps-done" ;;
esac
exit 0
"""


class FactoryResetHostKeys(unittest.TestCase):
    def check_every_login(self, args: list[str], device: str, machine: str) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = pathlib.Path(tmp)
            (base / "bin").mkdir()
            ssh = base / "bin" / "ssh"
            ssh.write_text(FAKE_SSH)
            ssh.chmod(0o755)
            env = dict(os.environ, PATH=f"{base / 'bin'}:{os.environ['PATH']}", FAKE_DIR=str(base),
                       FAKE_MACHINE=machine, HOME=str(base))
            env.pop("HUB_IP", None)
            res = subprocess.run([sys.executable, str(TOOL), *args, "--force"], env=env,
                                 capture_output=True, text=True, timeout=60)
            calls = (base / "calls").read_text().splitlines()
            self.assertGreaterEqual(len(calls), 2, f"{res.stdout}\n{res.stderr}")
            for call in calls:
                self.assertIn(f"HostKeyAlias={device}", call, f"login without the host key options: {call[:200]}")
                self.assertIn("UserKnownHostsFile=", call, call[:200])
                self.assertIn("StrictHostKeyChecking=accept-new", call, call[:200])
            self.assertTrue(any("factory-reset-steps-done" in c or "factory_reset.sh" in c for c in calls),
                            "the reset login was not made")

    def test_every_login_of_a_hub_has_the_host_key_options(self):
        self.check_every_login(["--target", "hub", "--hub-ip", HUB, "--no-backup"], HUB, "mips")

    def test_every_login_of_a_remote_has_the_host_key_options(self):
        self.check_every_login(["--target", "remote", "--remote-ip", REMOTE], REMOTE, "armv7l")


if __name__ == "__main__":
    unittest.main()
