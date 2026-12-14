"""Include Password AutoFill when signing Harmony-NG outside Xcode.

mac APP uses HNG_MAC_PROFILE and IDENTITY. ios PROFILE PLIST augments the
manual installer's entitlements before codesign. No account access is needed.
"""

from datetime import datetime, timezone
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile

DOMAIN = "com.apple.developer.associated-domains"
TEAM = "com.apple.developer.team-identifier"
MAC_ID = "com.apple.application-identifier"
REQUEST = plistlib.loads((Path(__file__).resolve().parent.parent / "AppleAutoFill.entitlements").read_bytes())


def profile_for(path, bundle, mac):
    profile = plistlib.loads(subprocess.check_output(["security", "cms", "-D", "-i", str(path)]))
    if profile["ExpirationDate"].replace(tzinfo=timezone.utc) <= datetime.now(timezone.utc):
        raise SystemExit("The signing profile has expired.")
    team = profile["TeamIdentifier"][0]
    app_id = f'{profile["ApplicationIdentifierPrefix"][0]}.{bundle}'
    allowed = profile["Entitlements"]
    identifier = allowed[MAC_ID if mac else "application-identifier"]
    if not mac and identifier == team + ".*":
        return None
    if identifier != app_id or allowed[TEAM] != team:
        raise SystemExit("The signing profile does not match this application.")
    domains = allowed.get(DOMAIN, [])
    if domains != "*" and ("*" not in domains and not set(REQUEST[DOMAIN]).issubset(domains)):
        return None
    return profile


def mac_app(app):
    contents = app / "Contents"
    bundle = plistlib.loads((contents / "Info.plist").read_bytes())["CFBundleIdentifier"]
    path = Path(os.environ["HNG_MAC_PROFILE"])
    profile = profile_for(path, bundle, True)
    if not profile:
        raise SystemExit("Select a Mac provisioning profile with Associated Domains.")
    entitlements = {key: profile["Entitlements"][key] for key in (MAC_ID, TEAM)}
    entitlements.update(REQUEST)
    with tempfile.TemporaryDirectory() as work:
        ent = Path(work) / "sign.plist"
        ent.write_bytes(plistlib.dumps(entitlements))
        shutil.copyfile(path, contents / "embedded.provisionprofile")
        subprocess.run(["codesign", "--force", "--options", "runtime", "--sign", os.environ["IDENTITY"],
                        "--timestamp", "--entitlements", str(ent), str(app)], check=True)
        subprocess.run(["codesign", "--verify", "--strict", str(app)], check=True)
        subprocess.run(["codesign", "-d", "--extract-certificates=" + work + "/cert", str(app)], check=True)
        if (Path(work) / "cert0").read_bytes() not in profile["DeveloperCertificates"]:
            raise SystemExit("The signing identity is not included in this Mac profile.")


def ios_entitlements(path, ent):
    values = plistlib.loads(ent.read_bytes())
    team, bundle = values["application-identifier"].split(".", 1)
    profile = profile_for(path, bundle, False)
    if profile is None:
        print("This profile lacks Associated Domains. Automatic website matching is unavailable.", file=sys.stderr)
        return
    if profile["TeamIdentifier"][0] != team:
        raise SystemExit("Choose a profile for the selected team.")
    values.update(REQUEST)
    ent.write_bytes(plistlib.dumps(values))


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "mac":
        mac_app(Path(sys.argv[2]))
    elif len(sys.argv) == 4 and sys.argv[1] == "ios":
        ios_entitlements(Path(sys.argv[2]), Path(sys.argv[3]))
    else:
        raise SystemExit(__doc__)
