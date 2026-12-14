#!/bin/sh
# Builds the Harmony-NG iOS app bundle, then installs and launches it.
#
#   scripts/build-ios.sh sim [SIMULATOR_UDID]      simulator (default: the booted one), debug build
#   TEAM=ABCDE12345 PROFILE=<path>.mobileprovision IDENTITY=<sha1> DEVICE=<udid> \
#     scripts/build-ios.sh device                  a connected iPhone or iPad, release build
#
# The device build is signed the way app/shell/scripts/ios-device-install.sh signs the Tauri app:
# with an existing development profile that covers the bundle id (a wildcard `TEAM.*` profile
# does) and lists the device. Nothing is created on the Apple developer account.
set -eu
cd "$(dirname "$0")/.."
# Keep development installs separate from the TestFlight app.
BUNDLE_ID=com.harmony.hubcontrol.gpui
mode=${1:-sim}
export IPHONEOS_DEPLOYMENT_TARGET=15.0

case "$mode" in
  sim)
    target=aarch64-apple-ios-sim; platform=iphonesimulator; profile=debug; flags= ;;
  device)
    : "${TEAM:?}" "${PROFILE:?}" "${IDENTITY:?}" "${DEVICE:?}"
    target=aarch64-apple-ios; platform=iphoneos; profile=release; flags=--release ;;
  *) echo "usage: $0 sim [udid] | device" >&2; exit 2 ;;
esac

cargo build --locked --target "$target" $flags
app="target/$target/$profile/Harmony-NG.app"
rm -rf "$app"
mkdir -p "$app"
cp "target/$target/$profile/hng-gpui" "$app/hng-gpui"
cp ios/Info.plist "$app/Info.plist"
cp ios/PrivacyInfo.xcprivacy "$app/"
cp ../../LICENSE "$app/LICENSE.txt"

# The development installer doesn't use Xcode's Info.plist build phase.
plutil -replace CFBundleIdentifier -string "$BUNDLE_ID" "$app/Info.plist"
plutil -replace CFBundleExecutable -string hng-gpui "$app/Info.plist"
plutil -replace CFBundleShortVersionString -string 1.0.0 "$app/Info.plist"
plutil -replace CFBundleVersion -string 7 "$app/Info.plist"
plutil -insert MinimumOSVersion -string "$IPHONEOS_DEPLOYMENT_TARGET" "$app/Info.plist"
plutil -insert UIDeviceFamily -json '[1,2]' "$app/Info.plist"
plutil -insert CFBundleSupportedPlatforms -json '["iPhoneOS"]' "$app/Info.plist"

# Compile the iPhone, iPad and marketing icons before signing. actool supplies
# the platform-specific CFBundleIcons dictionaries for the finished bundle.
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
xcrun actool --compile "$PWD/$app" --platform "$platform" \
  --minimum-deployment-target "$IPHONEOS_DEPLOYMENT_TARGET" \
  --target-device iphone --target-device ipad --app-icon AppIcon \
  --output-partial-info-plist "$work/assets.plist" \
  --output-format human-readable-text --warnings --notices "$PWD/ios/Assets.xcassets"
/usr/libexec/PlistBuddy -c "Merge '$work/assets.plist'" "$app/Info.plist"

if [ "$mode" = sim ]; then
  sim=${2:-booted}
  # The Keychain entitlement is linked into the binary (build.rs), as Xcode does.
  codesign --force --sign - "$app"
  xcrun simctl install "$sim" "$app"
  xcrun simctl launch "$sim" "$BUNDLE_ID"
  echo "Installed $app on simulator $sim"
  exit 0
fi

cat > "$work/ent.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>application-identifier</key><string>$TEAM.$BUNDLE_ID</string>
  <key>com.apple.developer.team-identifier</key><string>$TEAM</string>
  <key>get-task-allow</key><true/>
  <key>keychain-access-groups</key><array><string>$TEAM.$BUNDLE_ID</string></array>
</dict></plist>
PLIST
python3 ../apple-passwords/sign.py ios "$PROFILE" "$work/ent.plist"
cp "$PROFILE" "$app/embedded.mobileprovision"
codesign --force --sign "$IDENTITY" --entitlements "$work/ent.plist" --timestamp=none "$app"
codesign --verify --strict "$app"
for attempt in 1 2 3; do
  xcrun devicectl device install app --device "$DEVICE" "$app" && break
  [ "$attempt" = 3 ] && exit 1
  sleep 5
done
xcrun devicectl device process launch --device "$DEVICE" "$BUNDLE_ID"
