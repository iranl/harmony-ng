"""Build and verify unsigned watchOS and runnable simulator artifacts without an Apple account."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT / "HarmonyWatch.xcodeproj"
CONTAINER = "com.avias8.harmonyng.watch"
APP = CONTAINER + ".watchkitapp"


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def versions(settings, env):
    version = settings["MARKETING_VERSION"]
    number = settings["CURRENT_PROJECT_VERSION"]
    if env.get("GITHUB_REF_TYPE") == "tag":
        tag = env["GITHUB_REF_NAME"]
        require(tag.startswith("watchos-v"), "Only watchos-vX.Y.Z tags are supported.")
        version = tag[len("watchos-v"):]
    if env.get("GITHUB_RUN_NUMBER"):
        number = env["GITHUB_RUN_NUMBER"] + "." + env.get("GITHUB_RUN_ATTEMPT", "1")
    require(re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version), "Expected a version like 1.2.3.")
    require(re.fullmatch(r"[1-9][0-9]*(?:\.[0-9]+){0,2}", number), "Invalid build number.")
    return version, number


def project_settings():
    project = json.loads(subprocess.check_output(
        ["plutil", "-convert", "json", "-o", "-", PROJECT / "project.pbxproj"]))
    objects = project["objects"]
    configs = objects[objects[project["rootObject"]]["buildConfigurationList"]]
    return next(objects[key]["buildSettings"] for key in configs["buildConfigurations"]
                if objects[key]["name"] == "Release")


def verify_bundle(bundle, identifier, platform, version, number):
    info = plistlib.loads((bundle / "Info.plist").read_bytes())
    for key, expected in {
        "CFBundleIdentifier": identifier, "DTPlatformName": platform,
        "CFBundleShortVersionString": version, "CFBundleVersion": number,
    }.items():
        require(info.get(key) == expected, f"Unexpected {key} in {bundle}, expected {expected}")
    binary = bundle / info["CFBundleExecutable"]
    require(os.access(binary, os.X_OK) and binary.stat().st_size, f"Missing executable in {bundle}")
    require(not (bundle / "embedded.mobileprovision").exists(), "Unexpected provisioning profile")
    if identifier == CONTAINER:
        require(info.get("ITSWatchOnlyContainer"), "Expected a watch-only archive container")
    else:
        require(info.get("WKWatchOnly") and info.get("WKApplication"), "Expected a standalone watch app")
        require((bundle / "Assets.car").stat().st_size, "Missing app artwork")
        require((bundle / "LICENSE").read_bytes() == (ROOT / "../../LICENSE").read_bytes(), "License mismatch")
        require(not (bundle / "PlugIns").exists(), "Unexpected plug-ins or embedded tests in release")
        subprocess.run(["plutil", "-lint", bundle / "PrivacyInfo.xcprivacy"], check=True)
    return binary


def uuids(path):
    output = subprocess.check_output(["xcrun", "dwarfdump", "--uuid", path], text=True)
    return set(re.findall(r"^UUID: (\S+) \(([^)]+)\)", output, re.MULTILINE))


def package(source, target):
    # Keep executable bits and the enclosing .app or .xcarchive when Actions zips the download.
    subprocess.run(["ditto", "-c", "-k", "--keepParent", source, target], check=True)
    subprocess.run(["unzip", "-tq", target], check=True)


def build(output):
    version, number = versions(project_settings(), os.environ)
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    xcode = subprocess.check_output(["xcodebuild", "-version"], text=True).strip()
    name = f"HarmonyWatch-{version}-{number}-{commit[:12]}"
    print(f"Building {name} with {xcode}", flush=True)
    output.mkdir(parents=True, exist_ok=True)
    require(not any(output.iterdir()), f"Expected an empty output folder at {output}")
    with tempfile.TemporaryDirectory(prefix="HarmonyWatch-") as scratch:
        work = Path(scratch)
        archive = work / "HarmonyWatch.xcarchive"
        command = ["xcodebuild", "-quiet", "-project", PROJECT, "-scheme", "HarmonyWatch",
                   "-configuration", "Release", "-derivedDataPath", work / "DerivedData",
                   f"MARKETING_VERSION={version}", f"CURRENT_PROJECT_VERSION={number}"]
        subprocess.run(command + ["-destination", "generic/platform=watchOS", "-archivePath", archive,
                                  "CODE_SIGNING_ALLOWED=NO", "archive"], check=True)
        container = archive / "Products/Applications/HarmonyWatchContainer.app"
        verify_bundle(container, CONTAINER, "iphoneos", version, number)
        binary = verify_bundle(container / "Watch/HarmonyWatch.app", APP, "watchos", version, number)
        ids = uuids(binary)
        require(ids and ids == uuids(archive / "dSYMs/HarmonyWatch.app.dSYM"),
                "Device binary and crash symbols do not match")
        subprocess.run(command + ["-destination", "generic/platform=watchOS Simulator", "build"], check=True)
        simulator = work / "DerivedData/Build/Products/Release-watchsimulator/HarmonyWatch.app"
        verify_bundle(simulator, APP, "watchsimulator", version, number)
        subprocess.run(["codesign", "--verify", "--strict", simulator], check=True)
        package(archive, output / f"{name}-unsigned.xcarchive.zip")
        package(simulator, output / f"{name}-simulator.app.zip")

    metadata = dict(commit=commit, version=version, build=number, xcode=xcode, bundle=APP)
    (output / "build.json").write_text(json.dumps(metadata, indent=2) + "\n")
    checksums = [f"{hashlib.sha256(item.read_bytes()).hexdigest()}  {item.name}\n"
                 for item in sorted(output.iterdir())]
    (output / "SHA256SUMS").write_text("".join(checksums))
    subprocess.run(["shasum", "-a", "256", "-c", "SHA256SUMS"], cwd=output, check=True)
    print(f"Verified {output}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, help="Empty output directory. Defaults to a fresh local build.")
    args = parser.parse_args()
    if args.output is None:
        folder = ROOT / ".build"
        folder.mkdir(exist_ok=True)
        args.output = Path(tempfile.mkdtemp(prefix="packages-", dir=folder))
    build(args.output.resolve())
