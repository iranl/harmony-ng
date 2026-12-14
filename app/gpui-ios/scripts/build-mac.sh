#!/bin/sh
# Builds the GPUI experiment as a macOS app bundle, target/release/HNG GPUI.app, and opens it.
#
#   scripts/build-mac.sh            release build, signed ad hoc (runs on this Mac)
#   scripts/build-mac.sh --no-open  build only
#   IDENTITY=<sha1> scripts/build-mac.sh   sign with that certificate instead (still not notarized)
#
# Nothing is uploaded and nothing is created on the Apple developer account.
set -eu
cd "$(dirname "$0")/.."
export MACOSX_DEPLOYMENT_TARGET=12.0

cargo build --release
app="target/release/HNG GPUI.app"
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp target/release/hng-gpui "$app/Contents/MacOS/hng-gpui"
cp macos/Info.plist "$app/Contents/Info.plist"
cp ../shell/icons/icon.icns "$app/Contents/Resources/AppIcon.icns"
# For website-matched AutoFill, specify a matching Mac profile and signing identity.
if [ -n "${HNG_MAC_PROFILE:-}" ]; then
  : "${IDENTITY:?Set IDENTITY to the certificate for HNG_MAC_PROFILE}"
  python3 ../apple-passwords/sign.py mac "$app"
else
  if [ -f "$app/Contents/embedded.provisionprofile" ]; then
    unlink "$app/Contents/embedded.provisionprofile"
  fi
  codesign --force --options runtime --sign "${IDENTITY:--}" --timestamp=none "$app"
  codesign --verify --strict "$app"
fi
echo "Built $app"
[ "${1:-}" = --no-open ] || open "$app"
