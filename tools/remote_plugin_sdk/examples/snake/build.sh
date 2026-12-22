#!/bin/sh
# Builds Snake for the remote (default) or the host emulator, and packs it.
#   ./build.sh            bin/snake for the remote, snake-1.0.0.tar.gz
#   ./build.sh host       build/snake-host, for ../../hng_emu
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$HERE/../../../.."
INC="-I$REPO/payload/source/remote -I$HERE/../.."
cd "$HERE"
if [ "${1:-}" = "host" ]; then
    mkdir -p build
    ${CC:-cc} -O2 -Wall -Wextra $INC src/snake.c -o build/snake-host
    echo "$HERE/build/snake-host"
    exit 0
fi
CC="${CC:-arm-buildroot-linux-uclibcgnueabi-gcc}"
mkdir -p bin
$CC -static -Os -Wall -Wextra $INC src/snake.c -o bin/snake
${STRIP:-${CC%gcc}strip} bin/snake 2>/dev/null || true
tar -czf snake-1.0.0.tar.gz manifest.json bin/snake
echo "$HERE/snake-1.0.0.tar.gz"
