#!/bin/sh
# Builds Snake for the remote (default) or the host emulator, and packs it.
#   ./build.sh            bin/bt-pair for the remote, bt-pair-0.1.0.tar.gz
#   ./build.sh host       build/bt-pair-host, for ../../hng_emu
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$HERE/../../../.."
INC="-I$REPO/payload/source/remote -I$HERE/../.."
cd "$HERE"
if [ "${1:-}" = "host" ]; then
    mkdir -p build
    ${CC:-cc} -O2 -Wall -Wextra $INC src/bt_pair.c -o build/bt-pair-host
    echo "$HERE/build/bt-pair-host"
    exit 0
fi
CC="${CC:-arm-buildroot-linux-uclibcgnueabi-gcc}"
mkdir -p bin
$CC -static -Os -Wall -Wextra $INC src/bt_pair.c -o bin/bt-pair
${STRIP:-${CC%gcc}strip} bin/bt-pair 2>/dev/null || true
tar -czf bt-pair-0.1.0.tar.gz manifest.json bin/bt-pair locale
echo "$HERE/bt-pair-0.1.0.tar.gz"
