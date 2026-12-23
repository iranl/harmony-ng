#!/usr/bin/env bash
# U-Boot-NG for the Harmony Hub: U-Boot v2026.10 with build/uboot_ng/patches, as the LZMA uImage
# that the stock U-Boot 1.1.4 boots from 0x9f010000 (its bootcmd, "bootm 0x9f010000"). The stock
# U-Boot in the first 64 KB is never written; U-Boot-NG takes the 320 KB after it (the first part
# of the stock "kernel" partition) and starts Linux from 0x70000, or fastboot over USB for
# recovery (Pair held at power on, no bootable kernel, seven boots without a healthy one,
# "reboot fastboot"). Layout and boot state: build/kernel6/ar9330_logitech_harmony-hub.dts,
# build/kernel6/drivers/harmony_bootstate.c; installed by hub_util ubootng-install. The way back to
# stock keeps it (hub_util restore): a stock kernel at 0x70000 boots as the stock U-Boot starts
# it (its bootargs, the flash size in a3), uncounted (patch 0009).
#
#   UBOOT_SRC  a U-Boot git clone that has the v2026.10 commit (default: a shallow clone into WORK)
#   WORK       build folder (default ~/kbuild6/uboot-ng)
#   OUT_DIR    output folder (default build/output/uboot_ng): u-boot-ng-hub.uImage
#
# Host needs: git, mips-linux-gnu-gcc (gcc-mips-linux-gnu), make, flex, bison, python3, xz, mkimage
# (u-boot-tools).
set -euo pipefail

UBOOT_TAG=v2026.10
UBOOT_COMMIT=5508406582f6f7120dce0c4b3059819a41788db2
UBOOT_URL=https://source.denx.de/u-boot/u-boot.git
# the GitHub mirror, when denx.de does not answer: the same commit (checked below)
UBOOT_MIRROR=https://github.com/u-boot/u-boot.git
SLOT_SIZE=$((0x50000))  # 0x10000-0x60000; the env block follows
LOADADDR=0x80100000     # CONFIG_TEXT_BASE of harmony_hub_defconfig

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
PATCHES="$REPO_ROOT/build/uboot_ng/patches"
WORK="${WORK:-$HOME/kbuild6/uboot-ng}"
OUT_DIR="${OUT_DIR:-$REPO_ROOT/build/output/uboot_ng}"

for t in git mips-linux-gnu-gcc make flex bison python3 xz mkimage; do
    command -v "$t" >/dev/null || { echo "Error: $t not found" >&2; exit 1; }
done

# Reproducible: the image time stamps are the last commit that changed these sources
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH="$(git -C "$REPO_ROOT" log -1 --format=%ct -- build/uboot_ng build/build_uboot_ng.sh \
        2>/dev/null || true)"
    [ -n "$SOURCE_DATE_EPOCH" ] || SOURCE_DATE_EPOCH="$(date +%s)"
fi
export SOURCE_DATE_EPOCH

mkdir -p "$WORK" "$OUT_DIR"
SRC="${UBOOT_SRC:-$WORK/src}"
if ! git -C "$SRC" cat-file -e "$UBOOT_COMMIT^{commit}" 2>/dev/null; then
    [ -z "${UBOOT_SRC:-}" ] || { echo "Error: $UBOOT_SRC has no commit $UBOOT_COMMIT ($UBOOT_TAG)" >&2; exit 1; }
    echo "=== Fetching U-Boot $UBOOT_TAG ==="
    rm -rf "$SRC"
    git clone -q --depth 1 --branch "$UBOOT_TAG" "$UBOOT_URL" "$SRC" || {
        echo "=== $UBOOT_URL failed: the mirror $UBOOT_MIRROR ==="
        rm -rf "$SRC"
        git clone -q --depth 1 --branch "$UBOOT_TAG" "$UBOOT_MIRROR" "$SRC"
    }
fi
[ "$(git -C "$SRC" rev-parse "$UBOOT_TAG^{commit}" 2>/dev/null || git -C "$SRC" rev-parse "$UBOOT_COMMIT")" = "$UBOOT_COMMIT" ] \
    || { echo "Error: $UBOOT_TAG is not commit $UBOOT_COMMIT in $SRC" >&2; exit 1; }

echo "=== Unpacking and patching ==="
TREE="$WORK/tree"
rm -rf "$TREE" && mkdir -p "$TREE"
git -C "$SRC" archive "$UBOOT_COMMIT" | tar -x -C "$TREE"
for p in "$PATCHES"/*.patch; do
    patch -s -p1 -d "$TREE" < "$p" || { echo "Error: $(basename "$p") does not apply" >&2; exit 1; }
done

echo "=== Building ==="
MAKE=(make -C "$TREE" -j"$(nproc)" CROSS_COMPILE=mips-linux-gnu-)
"${MAKE[@]}" harmony_hub_defconfig > /dev/null
"${MAKE[@]}" > "$WORK/build.log" 2>&1 || { grep -n -m 20 -i "error" "$WORK/build.log" >&2; exit 1; }

# LZMA with the size in the header and lc=1,lp=2,pb=2, as the kernel image (build_kernel6.sh):
# the stock U-Boot's decoder reads the size from the header. Type "Linux kernel": the stock
# bootm boots nothing else.
echo "=== Packing ==="
bin="$TREE/u-boot.bin"
xz --format=lzma --lzma1=preset=9e,dict=8MiB,lc=1,lp=2,pb=2 -c "$bin" > "$WORK/u-boot.lzma"
python3 - "$bin" "$WORK/u-boot.lzma" <<'EOF'
import os, struct, sys
with open(sys.argv[2], 'r+b') as f:
    f.seek(5)
    f.write(struct.pack('<Q', os.path.getsize(sys.argv[1])))
EOF
mkimage -A mips -O linux -T kernel -C lzma -a "$LOADADDR" -e "$LOADADDR" \
    -n "U-Boot-NG $UBOOT_TAG hub" -d "$WORK/u-boot.lzma" "$OUT_DIR/u-boot-ng-hub.uImage" > /dev/null
size=$(stat -c %s "$OUT_DIR/u-boot-ng-hub.uImage")
if [ "$size" -gt "$SLOT_SIZE" ]; then
    echo "Error: u-boot-ng-hub.uImage is $size bytes, the slot holds $SLOT_SIZE" >&2
    exit 1
fi
echo "u-boot-ng-hub.uImage: $size bytes (u-boot.bin $(stat -c %s "$bin"))"
