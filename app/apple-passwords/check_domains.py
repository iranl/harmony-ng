"""Check the Apple app variants in this checkout, optionally against the live association."""

import argparse
import json
from pathlib import Path
import plistlib
from urllib.request import urlopen

APP = Path(__file__).resolve().parent.parent
HOST = "harmony-ng.downwithmusk.ca"
SITE = f"https://{HOST}/"
DOMAIN = f"webcredentials:{HOST}"
IDS = {
    "ZAKNS6KQRV." + bundle
    for bundle in (
        "com.avias8.harmonyng",
        "com.avias8.harmonyng.watchkitapp",
        "com.avias8.harmonyng.watch.watchkitapp",
        "com.harmony.hubcontrol.gpui",
        "com.harmony.hubcontrol",
        "org.harmony-ng.MacCompanion",
        "org.harmony-ng.setup",
    )
}


def check_checkout():
    files = [APP / "AppleAutoFill.entitlements"]
    sources = [APP / "apple-passwords/src/lib.rs"]
    if (APP / "apple-shared").is_dir():
        files.extend([
            APP / "gpui-ios/ios/simulator.entitlements",
            APP / "shell/gen/apple/hng-app_iOS/hng-app_iOS.entitlements",
        ])
        sources.append(APP / "apple-shared/Sources/AppleHubKit/HubPasswordButton.swift")
        for project in ("tvos", "visionos", "gpui-ios/ios"):
            spec = APP / project / "project.yml"
            if "AppleAutoFill.entitlements" not in spec.read_text():
                raise SystemExit(f"{spec} must use the shared entitlements")
        if DOMAIN not in (APP / "shell/gen/apple/project.yml").read_text():
            raise SystemExit("Regenerating the shell would change its AutoFill domain")
    watch = APP / "watchos/project.yml"
    if watch.exists() and "AppleAutoFill.entitlements" not in watch.read_text():
        raise SystemExit("The Watch target must use the shared entitlements")
    for file in files:
        if plistlib.loads(file.read_bytes()).get("com.apple.developer.associated-domains") != [DOMAIN]:
            raise SystemExit(f"Unexpected domain in {file}")
    for source in sources:
        if SITE not in source.read_text():
            raise SystemExit(f"Unexpected password manager help URL in {source}")
    print(f"Verified AutoFill configuration for {HOST}")


def check_live():
    for url in (SITE + ".well-known/apple-app-site-association",
                f"https://app-site-association.cdn-apple.com/a/v1/{HOST}"):
        with urlopen(url, timeout=20) as response:
            if response.status != 200 or response.url != url:
                raise SystemExit(f"Expected a direct HTTPS response from {url}")
            data = json.load(response)
        actual = set(data["webcredentials"]["apps"])
        if actual != IDS:
            raise SystemExit(f"AutoFill IDs at {url} differ. Missing {sorted(IDS - actual)}, "
                             f"unexpected {sorted(actual - IDS)}")
        print(f"Verified {len(IDS)} AutoFill IDs at {url}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--live", action="store_true", help="check the public origin and Apple CDN")
    args = parser.parse_args()
    check_checkout()
    if args.live:
        check_live()
