#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
mode=release
arch=$(uname -m)
unsigned=0
while [ "$#" -gt 0 ]; do
  case "$1" in
    debug|release) mode=$1; shift ;;
    --arch) arch=${2:?missing architecture}; shift 2 ;;
    --unsigned) unsigned=1; shift ;;
    *) echo "usage: $0 [debug|release] [--arch arm64|x86_64|universal] [--unsigned]" >&2; exit 2 ;;
  esac
done
case "$arch" in
  arm64|x86_64) slices=("$arch") ;;
  universal) slices=(arm64 x86_64) ;;
  *) echo "Unsupported architecture $arch" >&2; exit 2 ;;
esac
bins=()
for slice in "${slices[@]}"; do
  case "$slice" in
    arm64) target=aarch64-apple-darwin ;;
    x86_64) target=x86_64-apple-darwin ;;
  esac
  cargo build --locked --release --manifest-path ../input-editor/Cargo.toml --target "$target" --target-dir .build/input
  options=(-c "$mode" --arch "$slice" --scratch-path "$PWD/.build/mac-$slice")
  swift build "${options[@]}" -Xswiftc -DHNG_INPUT -Xswiftc -I -Xswiftc "$PWD/../input-editor/include" -Xlinker "$PWD/.build/input/$target/release/libhng_input_editor.a"
  bins+=("$(swift build "${options[@]}" --show-bin-path)/HarmonyMac")
done
app="$PWD/build/Harmony-NG Companion.app"
if [ "$unsigned" = 1 ]; then app="$PWD/build/unsigned/Harmony-NG Companion.app"; fi
res="$app/Contents/Resources"
mkdir -p "$app/Contents/MacOS" "$res"
exe="$app/Contents/MacOS/HarmonyMac"
if [ "${#bins[@]}" -eq 1 ]; then
  cp "${bins[0]}" "$exe"
else
  lipo -create "${bins[@]}" -output "$exe"
fi
actual=$(lipo -archs "$exe")
for slice in "${slices[@]}"; do
  case " $actual " in
    *" $slice "*) ;;
    *) echo "Missing $slice in $exe" >&2; exit 1 ;;
  esac
done
cp Info.plist "$app/Contents/"
cp ../../LICENSE ../gpui-ios/assets/products/*.png "$res/"
python3 photos.py > "$res/photos.json"
icons=.build/AppIcon.iconset
mkdir -p "$icons"
for size in 16 32 128 256 512; do
 for scale in 1 2; do
  suffix=""
  if [[ $scale == 2 ]]; then suffix=@2x; fi
  sips -Z $((size*scale)) ../gpui-ios/ios/Assets.xcassets/AppIcon.appiconset/Harmony-NG.png --out "$icons/icon_${size}x${size}$suffix.png" >/dev/null
 done
done
iconutil -c icns "$icons" -o "$res/AppIcon.icns"
# For website-matched AutoFill, specify a matching Mac profile and signing identity.
if [ "$unsigned" = 1 ]; then
  echo "$app"
  exit 0
elif [ -n "${HNG_MAC_PROFILE:-}" ]; then
  : "${IDENTITY:?Set IDENTITY to the certificate for HNG_MAC_PROFILE}"
  python3 ../apple-passwords/sign.py mac "$app"
else
  if [ -f "$app/Contents/embedded.provisionprofile" ]; then
    unlink "$app/Contents/embedded.provisionprofile"
  fi
  codesign --force --sign - "$app"
  codesign --verify --strict "$app"
fi
echo "$app"
