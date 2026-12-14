"""Run the full test plan on one isolated GitHub-hosted simulator."""

import json
import os
from pathlib import Path
import subprocess
import sys

from run import simulator


def lost_test_service(summary):
    failures = summary.get("testFailures", [])
    if summary.get("failedTests") != 1 or len(failures) != 1:
        return False
    failure = failures[0]
    reason = failure.get("failureText", "")
    return (failure.get("testIdentifierString") == "HarmonyWatchUITests-Runner encountered an error"
            and "never finished bootstrapping" in reason and "Lost connection to testmanagerd" in reason)


def results(kind, path):
    return json.loads(subprocess.check_output(
        ["xcrun", "xcresulttool", "get", "test-results", kind, "--path", path]))


def check_suites(summary, tree):
    passed = {bundle["name"] for plan in tree["testNodes"] for bundle in plan["children"]
              if bundle["result"] == "Passed" and bundle.get("children")}
    if (summary["result"] != "Passed" or summary["failedTests"] or summary["skippedTests"]
            or not {"HarmonyWatchTests", "HarmonyWatchUITests"}.issubset(passed)):
        raise SystemExit("Both watchOS test bundles must run and pass without skips.")


def main():
    if os.getenv("GITHUB_ACTIONS") != "true":
        raise SystemExit("Use Tests/run.py for local testing.")
    size = os.environ["WATCH_SIZE"]
    folder = Path(os.environ["RUNNER_TEMP"]) / "watch-tests"
    folder.mkdir(exist_ok=True)
    devices = json.loads(subprocess.check_output(
        ["xcrun", "simctl", "list", "devices", "available", "-j"]))["devices"]
    udid = simulator(devices, size=size)["udid"]
    for attempt in (1, 2):
        subprocess.run(["xcrun", "simctl", "bootstatus", udid, "-b"], check=True, timeout=300)
        path = folder / f"Watch-{size}-{attempt}.xcresult"
        run = subprocess.run([sys.executable, "-B", Path(__file__).with_name("run.py"),
                              "-resultBundlePath", path], env=dict(os.environ, WATCH_ID=udid))
        if not path.exists():
            raise SystemExit(run.returncode or "Missing watchOS test result")
        summary = results("summary", path)
        if run.returncode and attempt == 1 and lost_test_service(summary):
            print("::warning::Xcode lost its test service before UI tests started. Restarting this simulator once.",
                  flush=True)
            subprocess.run(["xcrun", "simctl", "shutdown", udid], check=True, timeout=90)
            continue
        if run.returncode:
            raise SystemExit(run.returncode)
        check_suites(summary, results("tests", path))
        line = f"Apple Watch {size} mm passed all {summary['passedTests']} tests."
        print(line)
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as report:
            print(line, file=report)
        return


if __name__ == "__main__":
    main()
