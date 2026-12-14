#!/bin/sh
# Build, sign, optionally notarize, and package macOS Setup owner releases (arm64 and x86_64).
#
# Usage:
#   sh app/desktop/scripts/release-mac.sh [options]
#     --arch <both|arm64|x86_64>   Target macOS architectures (default: both)
#     --output <dir>               Destination directory for ZIP + .sha256 (default: app/desktop/dist)
#     --runtime <dir>              Directory holding setup-runtime-v<HUB_VERSION>.zip
#                                  (default: download from setup-runtime-v<HUB_VERSION> release via gh)
#     --notarize <profile>         Submit each ZIP to xcrun notarytool with this keychain profile
#
# Environment variables:
#   IDENTITY          Developer ID Application cert SHA-1 / name (default: "-" ad-hoc)
#   HNG_MAC_PROFILE   Optional Mac provisioning profile with Associated Domains (for AutoFill)
#   PYTHON_X86_64     Python 3 executable containing x86_64 slice (for PyInstaller hng-remote)
set -eu

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
DESKTOP_DIR=$(cd "$SCRIPT_DIR/.." && pwd)
REPO_ROOT=$(cd "$DESKTOP_DIR/../.." && pwd)

ARCH_MODE=both
OUT_DIR="$DESKTOP_DIR/dist"
RUNTIME_DIR=
NOTARY_PROFILE=

while [ $# -gt 0 ]; do
  case "$1" in
    --arch) ARCH_MODE=${2:?missing --arch value}; shift 2 ;;
    --output) OUT_DIR=${2:?missing --output value}; shift 2 ;;
    --runtime) RUNTIME_DIR=${2:?missing --runtime value}; shift 2 ;;
    --notarize) NOTARY_PROFILE=${2:?missing --notarize profile}; shift 2 ;;
    -h|--help)
      sed -n '2,18p' "$0"
      exit 0
      ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$ARCH_MODE" in
  both) ARCHS="arm64 x86_64" ;;
  arm64|x86_64) ARCHS="$ARCH_MODE" ;;
  *) echo "Unsupported --arch '$ARCH_MODE' (expected both, arm64, or x86_64)" >&2; exit 2 ;;
esac

if [ "$(uname -s)" != "Darwin" ]; then
  echo "release-mac.sh must run on macOS." >&2
  exit 1
fi

VERSION=$(python3 -c 'import tomllib, pathlib; print(tomllib.loads(pathlib.Path(r"'"$DESKTOP_DIR/Cargo.toml"'").read_text("utf8"))["package"]["version"])')
HUB_VERSION=$(tr -d '[:space:]' < "$DESKTOP_DIR/assets/hub-version.txt")
RUNTIME_ZIP="setup-runtime-v${HUB_VERSION}.zip"

if [ -z "$RUNTIME_DIR" ]; then
  RUNTIME_DIR="$DESKTOP_DIR/target/runtime-inputs"
  mkdir -p "$RUNTIME_DIR"
  if [ ! -f "$RUNTIME_DIR/$RUNTIME_ZIP" ]; then
    echo "==> Downloading $RUNTIME_ZIP from avias8/harmony-ng release setup-runtime-v${HUB_VERSION}..."
    gh release download "setup-runtime-v${HUB_VERSION}" \
      --repo avias8/harmony-ng \
      --pattern "$RUNTIME_ZIP" \
      --dir "$RUNTIME_DIR"
  fi
fi
[ -f "$RUNTIME_DIR/$RUNTIME_ZIP" ] || { echo "Missing $RUNTIME_DIR/$RUNTIME_ZIP" >&2; exit 1; }

if [ -z "${HNG_REMOTE_PHOTOS:-}" ]; then
  PHOTOS_DIR="$DESKTOP_DIR/target/remote-photos"
  if python3 -B "$SCRIPT_DIR/windows_release.py" photos --folder "$PHOTOS_DIR" 2>/dev/null; then
    export HNG_REMOTE_PHOTOS="$PHOTOS_DIR"
  elif [ -d "$REPO_ROOT/app/gpui-ios/assets/products" ]; then
    export HNG_REMOTE_PHOTOS="$REPO_ROOT/app/gpui-ios/assets/products"
  fi
fi

mkdir -p "$OUT_DIR"

python_for_arch() {
  req_arch="$1"
  if [ "$req_arch" = "x86_64" ] && [ -n "${PYTHON_X86_64:-}" ]; then
    echo "$PYTHON_X86_64"
    return
  fi
  py_bin=$(command -v python3)
  real_py=$(python3 -c 'import sys; print(sys.executable)')
  if [ "$req_arch" = "x86_64" ] && [ "$(uname -m)" = "arm64" ]; then
    slices=$(lipo -archs "$real_py" 2>/dev/null || echo "$(uname -m)")
    case " $slices " in
      *" x86_64 "*) ;;
      *)
        echo "Warning: $real_py only has architecture(s): $slices." >&2
        echo "Install a universal2 Python 3.14 from python.org or pass PYTHON_X86_64=/path/to/x86_64-python3" >&2
        echo "if PyInstaller fails building the Intel (x86_64) hng-remote helper." >&2
        ;;
    esac
  fi
  echo "$py_bin"
}

for arch in $ARCHS; do
  case "$arch" in
    arm64) rust_target="aarch64-apple-darwin" ;;
    x86_64) rust_target="x86_64-apple-darwin" ;;
  esac

  echo ""
  echo "================================================================"
  echo " Building Harmony-NG Setup $VERSION for macOS ($arch)"
  echo "================================================================"

  rustup target add "$rust_target"

  PY_BIN=$(python_for_arch "$arch")
  "$PY_BIN" -B "$SCRIPT_DIR/upgrade_runtime.py" helper --source "$RUNTIME_DIR" --arch "$arch"

  HELPER="$DESKTOP_DIR/target/upgrade-helper/hng-remote"
  if [ -n "${IDENTITY:-}" ] && [ "${IDENTITY}" != "-" ]; then
    echo "==> Signing hng-remote ($arch) with Developer ID..."
    codesign --force --options runtime --sign "$IDENTITY" --timestamp "$HELPER"
    codesign --verify --strict "$HELPER"
    HELPER_HASH=$(shasum -a 256 "$HELPER" | awk '{print $1}')
    printf '%s' "$HELPER_HASH" > "$DESKTOP_DIR/target/upgrade-helper/sha256"
  else
    HELPER_HASH=$(tr -d '[:space:]' < "$DESKTOP_DIR/target/upgrade-helper/sha256")
  fi

  export HNG_REMOTE_SHA256="$HELPER_HASH"
  sh "$SCRIPT_DIR/build-mac.sh" --owner-setup --arch "$arch"

  python3 -B "$SCRIPT_DIR/upgrade_runtime.py" package \
    --owner-setup --source "$RUNTIME_DIR" --output "$OUT_DIR" --arch "$arch"

  ZIP_PATH="$OUT_DIR/Harmony-NG-Setup-${VERSION}-macos-${arch}.zip"
  if [ -n "$NOTARY_PROFILE" ]; then
    echo "==> Submitting $ZIP_PATH to Apple notarization ($NOTARY_PROFILE)..."
    xcrun notarytool submit "$ZIP_PATH" --keychain-profile "$NOTARY_PROFILE" --wait
  fi
done

echo ""
echo "==> Packaged macOS Setup artifacts in $OUT_DIR:"
ls -lh "$OUT_DIR"/Harmony-NG-Setup-"${VERSION}"-macos-*.zip*
