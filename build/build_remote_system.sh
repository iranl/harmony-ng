#!/bin/bash
# The system bundle a Hub sends to a Linux 6.18 screen remote over RF: the kernel and the root file
# system built for each other, /kernel6/init and the script that installs them.
#
#   build/build_remote_system.sh [output.tar]
#
# Needs build/build_kernel6_remote.sh and build/build_rootfs6_remote.sh first (KERNEL_DIR: their
# output). Not compressed: the uImage and the squashfs already are.
set -euo pipefail
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$REPO_ROOT/build/kernel6_remote"
KERNEL_DIR="${KERNEL_DIR:-$REPO_ROOT/build/output/kernel6_remote}"
OUT="${1:-$REPO_ROOT/build/output/remote/remote_system.tar}"
MAX=$((16 * 1024 * 1024))  # RF_BLOB_MAX_BYTES
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
cp "$KERNEL_DIR/harmony-remote.uImage" "$T/uImage"
cp "$KERNEL_DIR/harmony-remote-rootfs.sqfs" "$T/rootfs.sqfs"
for f in init usb_gadget.sh layout.sh; do
    [ ! -f "$SRC/$f" ] || tr -d '\r' < "$SRC/$f" > "$T/$f"
done
tr -d '\r' < "$SRC/system_install.sh" > "$T/install.sh"
(cd "$T" && md5sum * > MD5SUMS)
mkdir -p "$(dirname "$OUT")"
# install.sh and MD5SUMS first, for a reader of the tar; the remote unpacks it all at once
(cd "$T" && tar --format=ustar --owner=0 --group=0 --numeric-owner --mode=755 \
    --mtime="@${SOURCE_DATE_EPOCH:-0}" -cf "$OUT" install.sh MD5SUMS $(ls | grep -vxE 'install.sh|MD5SUMS'))
size=$(stat -c %s "$OUT")
echo "$OUT: $size bytes"
[ "$size" -le "$MAX" ] || { echo "Error: larger than a remote takes over RF" >&2; exit 1; }
