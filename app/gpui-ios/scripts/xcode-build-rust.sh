#!/bin/sh
set -eu
cd "$SRCROOT/.."
export PATH="${CARGO_HOME:-$HOME/.cargo}/bin:/opt/homebrew/bin:$PATH"
case "$PLATFORM_NAME" in
  iphoneos) target=aarch64-apple-ios ;;
  iphonesimulator) target=aarch64-apple-ios-sim ;;
  *) echo "error: Unsupported platform $PLATFORM_NAME" >&2; exit 1 ;;
esac
export CARGO_TARGET_DIR="$PWD/target"
if [ "$CONFIGURATION" = Release ]; then
  export CARGO_PROFILE_RELEASE_DEBUG=line-tables-only
  export CARGO_PROFILE_RELEASE_STRIP=none
  export CARGO_PROFILE_RELEASE_SPLIT_DEBUGINFO=packed
  cargo build --locked --release --target "$target"
  binary="$CARGO_TARGET_DIR/$target/release/hng-gpui"
else
  cargo build --locked --target "$target"
  binary="$CARGO_TARGET_DIR/$target/debug/hng-gpui"
fi
exe="$TARGET_BUILD_DIR/$EXECUTABLE_PATH"
install -m755 "$binary" "$exe"
if [ "$CONFIGURATION" = Release ]; then
  # Rust's target directory can contain a symlink to a hashed build directory.
  dsym="$DWARF_DSYM_FOLDER_PATH/$DWARF_DSYM_FILE_NAME"
  ditto "$binary.dSYM/Contents" "$dsym/Contents"
  dwarf="$dsym/Contents/Resources/DWARF"
  mv "$dwarf/hng_gpui" "$dwarf/$EXECUTABLE_NAME"
  xcrun strip -S -x "$exe"
fi
