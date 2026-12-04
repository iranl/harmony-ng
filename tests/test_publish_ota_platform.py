"""scripts/publish_ota.py build_platform(): the release manifest's platform comes from the
build's platform files, and every doubt stops the publish (a v4-time64 build named v4 would
reach every 32-bit Hub)."""

import pathlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "scripts"))
import publish_ota  # noqa: E402


class BuildPlatform(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        d = pathlib.Path(self.tmp.name)
        self.hub, self.remote = d / "hub", d / "remote"
        self.hub.mkdir()
        self.remote.mkdir()
        for name, paths in (("MIPS_SEARCH_PATHS", [self.hub]), ("ARM_SEARCH_PATHS", [self.remote, d / "none"])):
            p = mock.patch.object(publish_ota, name, paths)
            p.start()
            self.addCleanup(p.stop)

    def write(self, hub, remote):
        if hub is not None:
            (self.hub / "platform").write_text(hub + "\n")
        if remote is not None:
            (self.remote / "platform").write_text(remote + "\n")

    def test_same_known_value(self):
        self.write("v4-time64", "v4-time64")
        self.assertEqual(publish_ota.build_platform(), "v4-time64")

    def test_refusals(self):
        for hub, remote, why in ((None, "v4", "Hub"), ("v4", None, "remote"), ("v4", "v4-time64", "same toolchain"),
                                 ("v5", "v5", "unknown platform")):
            for f in (self.hub / "platform", self.remote / "platform"):
                f.unlink(missing_ok=True)
            self.write(hub, remote)
            with self.assertRaises(SystemExit) as cm:
                publish_ota.build_platform()
            self.assertIn(why, str(cm.exception.code))


if __name__ == "__main__":
    unittest.main()
