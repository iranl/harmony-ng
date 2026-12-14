"""Run against two loopback Hubs on a watchOS simulator. Pass xcodebuild test filters as arguments."""

import json
import os
from pathlib import Path
import re
import subprocess
import sys
from threading import Thread

from fixture import server


def simulator(devices, udid=None, size=None):
    # Hosted runners keep several runtimes installed. Use the newest matching
    # watch without hardcoding a Series name or a simulator identifier.
    runtimes = sorted(devices, key=lambda key: tuple(map(int, re.findall(r"\d+", key))), reverse=True)
    watches = [device for runtime in runtimes if ".watchOS-" in runtime
               for device in devices[runtime] if (not udid or device["udid"] == udid)
               and (not size or f"({size}mm)" in device["name"])]
    if not watches:
        raise SystemExit("Install a watchOS simulator in Xcode or check WATCH_ID and WATCH_SIZE.")
    if size:
        return watches[0]
    return next((watch for watch in watches if watch["state"] == "Booted"), watches[0])


if __name__ == "__main__":
    devices = json.loads(subprocess.check_output(
        ["xcrun", "simctl", "list", "devices", "available", "-j"]))["devices"]
    watch = simulator(devices, os.getenv("WATCH_ID"), os.getenv("WATCH_SIZE"))
    print(f"Testing on {watch['name']} ({watch['udid']})", flush=True)
    with server(18289, False) as public, server(18290, True) as protected:
        for hub in (public, protected):
            Thread(target=hub.serve_forever, daemon=True).start()
        result = subprocess.run([
            "xcodebuild", "-project", "HarmonyWatch.xcodeproj", "-scheme", "HarmonyWatch",
            "-destination", f"platform=watchOS Simulator,id={watch['udid']}",
            "-parallel-testing-enabled", "NO", "-derivedDataPath",
            os.getenv("WATCH_DERIVED_DATA", ".build/Simulator"), *sys.argv[1:], "test",
        ], cwd=Path(__file__).resolve().parents[1])
        sys.exit(result.returncode)
