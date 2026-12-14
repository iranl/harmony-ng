#!/bin/bash
# Use only booted iOS simulator UDIDs. This is a standalone fictional Hub.
set -eu
out="$PWD"
cd "$(dirname "$0")"
if [ "$#" -eq 0 ]; then echo "Provide a booted iOS simulator UDID"; exit 2; fi
target=aarch64-apple-ios-sim
cargo build --locked --offline --target $target
app=target/MapperPreview.app
mkdir -p "$app"
cp fixture.json "$app/"
cat >"$app/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>local.harmony.fixture.mapper</string>
<key>CFBundleExecutable</key><string>MapperPreview</string>
<key>CFBundleName</key><string>Mapper Preview</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleVersion</key><string>1</string>
<key>CFBundleShortVersionString</key><string>1.0</string>
<key>UIDeviceFamily</key><array><integer>1</integer><integer>2</integer></array>
<key>UILaunchScreen</key><dict/></dict></plist>
PLIST
xcrun --sdk iphonesimulator swiftc -I include -target arm64-apple-ios17.0-simulator -sdk "$(xcrun --sdk iphonesimulator --show-sdk-path)" -parse-as-library ../device-library/Sources/*.swift Fixture.swift target/$target/debug/libhng_input_editor.a -o "$app/MapperPreview"
codesign --force -s - "$app"
for dev in "$@"; do
xcrun simctl install "$dev" "$app"
xcrun simctl launch "$dev" local.harmony.fixture.mapper
sleep 3
xcrun simctl io "$dev" screenshot "$out/Mapper-$dev.png"
xcrun simctl uninstall "$dev" local.harmony.fixture.mapper
done
