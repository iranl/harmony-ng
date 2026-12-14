"""Regression checks for watchOS build inputs and packaging. No Apple account required."""

from contextlib import closing
from http.client import HTTPConnection
from pathlib import Path
from socket import create_connection
from threading import Thread
import json
import plistlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.release import CONTAINER, project_settings, verify_bundle, versions
from Tests.ci import check_suites, lost_test_service
from Tests.run import simulator
from fixture import server


class FixtureTests(unittest.TestCase):
    def test_idle_connection_does_not_block_power_off_or_polling(self):
        with server(0, False) as hub:
            worker = Thread(target=hub.serve_forever, daemon=True)
            worker.start()
            try:
                # A simulator can open a connection before it has a request to send.
                # Keep it idle while a second connection stops and checks the activity.
                with create_connection(hub.server_address, timeout=2), \
                     closing(HTTPConnection(*hub.server_address, timeout=2)) as client:
                    client.request("POST", "/api/poweroff", body=b"{}")
                    reply = client.getresponse()
                    self.assertEqual(reply.status, 200)
                    reply.read()
                    client.request("GET", "/api/activity")
                    status = client.getresponse()
                    self.assertEqual(status.status, 200)
                    current = json.load(status)
                    self.assertEqual(current["activity"], "-1")
                    self.assertIn(current["state"], (3, 0))
            finally:
                hub.shutdown()
                worker.join()


class ReleaseTests(unittest.TestCase):
    defaults = {"MARKETING_VERSION": "1.2.0", "CURRENT_PROJECT_VERSION": "1"}

    def test_local_build_uses_project_versions(self):
        settings = project_settings()
        self.assertEqual(versions(settings, {}), (settings["MARKETING_VERSION"], settings["CURRENT_PROJECT_VERSION"]))

    def test_branch_and_rerun_keep_marketing_version(self):
        env = {"GITHUB_REF_TYPE": "branch", "GITHUB_REF_NAME": "watchos-v8.9.0", "GITHUB_RUN_NUMBER": "42"}
        self.assertEqual(versions(self.defaults, env), ("1.2.0", "42.1"))
        self.assertEqual(versions(self.defaults, dict(env, GITHUB_RUN_ATTEMPT="2")), ("1.2.0", "42.2"))

    def test_watch_tags_set_the_version(self):
        env = {"GITHUB_REF_TYPE": "tag", "GITHUB_REF_NAME": "watchos-v2.3.4", "GITHUB_RUN_NUMBER": "43"}
        self.assertEqual(versions(self.defaults, env), ("2.3.4", "43.1"))
        for tag in ("v4.0.2", "setup-v1.0.0", "watchos-v1.2", "watchos-v1.2.3-beta", "watchos-v1.2.3/extra"):
            with self.subTest(tag=tag), self.assertRaises(SystemExit):
                versions(self.defaults, dict(env, GITHUB_REF_NAME=tag))

    def test_reject_wrong_container_or_profile(self):
        with tempfile.TemporaryDirectory() as folder:
            bundle = Path(folder)
            binary = bundle / "HarmonyWatchContainer"
            binary.write_bytes(b"test")
            binary.chmod(0o755)
            info = dict(CFBundleIdentifier=CONTAINER, DTPlatformName="iphoneos",
                        CFBundleShortVersionString="1.2.0", CFBundleVersion="42.1",
                        ITSWatchOnlyContainer=True, CFBundleExecutable=binary.name)
            (bundle / "Info.plist").write_bytes(plistlib.dumps(info))
            self.assertEqual(verify_bundle(bundle, CONTAINER, "iphoneos", "1.2.0", "42.1"), binary)
            with self.assertRaises(SystemExit):
                verify_bundle(bundle, CONTAINER, "iphoneos", "1.2.0", "42.2")
            (bundle / "embedded.mobileprovision").touch()
            with self.assertRaises(SystemExit):
                verify_bundle(bundle, CONTAINER, "iphoneos", "1.2.0", "42.1")

    def test_only_a_test_manager_launch_failure_can_restart_the_simulator(self):
        disconnect = {"testIdentifierString": "HarmonyWatchUITests-Runner encountered an error",
                      "failureText": "Early unexpected exit, operation never finished bootstrapping - "
                                     "no restart will be attempted. (Underlying Error: Lost connection to testmanagerd)"}
        assertion = {"testIdentifierString": "RemoteTests/testActivityAndPower()",
                     "failureText": "XCTAssertTrue failed"}
        self.assertTrue(lost_test_service({"failedTests": 1, "testFailures": [disconnect]}))
        self.assertFalse(lost_test_service({"failedTests": 1, "testFailures": [assertion]}))
        self.assertFalse(lost_test_service({"failedTests": 2, "testFailures": [disconnect, assertion]}))
        self.assertFalse(lost_test_service({"failedTests": 1, "testFailures": [
            dict(disconnect, failureText="The application crashed")]}))

    def test_packaging_requires_both_suites_and_no_skips(self):
        summary = dict(result="Passed", passedTests=21, failedTests=0, skippedTests=0)
        bundles = [{"name": name, "result": "Passed", "children": [{"result": "Passed"}]}
                   for name in ("HarmonyWatchTests", "HarmonyWatchUITests")]
        tree = {"testNodes": [{"children": bundles}]}
        check_suites(summary, tree)
        with self.assertRaises(SystemExit):
            check_suites(dict(summary, skippedTests=1), tree)
        with self.assertRaises(SystemExit):
            check_suites(dict(summary, failedTests=1), tree)
        with self.assertRaises(SystemExit):
            check_suites(summary, {"testNodes": [{"children": bundles[:1]}]})

    def test_watch_selection_prefers_newest_matching_runtime(self):
        devices = {
            "sim.watchOS-26-2": [{"name": "Apple Watch SE (40mm)", "udid": "old", "state": "Booted"}],
            "sim.watchOS-26-10": [{"name": "Apple Watch SE 3 (40mm)", "udid": "new", "state": "Shutdown"},
                                  {"name": "Apple Watch Series 11 (46mm)", "udid": "big", "state": "Shutdown"}],
            "sim.iOS-27": [{"name": "Other (40mm)", "udid": "other", "state": "Booted"}],
        }
        self.assertEqual(simulator(devices)["udid"], "old")
        self.assertEqual(simulator(devices, size="40")["udid"], "new")
        self.assertEqual(simulator(devices, size="46")["udid"], "big")
        self.assertEqual(simulator(devices, udid="old")["udid"], "old")
        with self.assertRaises(SystemExit):
            simulator(devices, size="45")


if __name__ == "__main__":
    unittest.main()
