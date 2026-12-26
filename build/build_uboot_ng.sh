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
# The screen remotes (Elite, Ultimate, Touch: TI DA850), BOARDS=remote: U-Boot-NG as an
# uncompressed uImage at 0xc2000000 that the stock U-Boot 2010.12 boots from the UBI "kernel"
# volume (its bootcmd "ubi read 0xc0700000 kernel; bootm"), in the place of the 6.18 kernel, which
# U-Boot-NG then starts from the volume kernelvol; the stock boot area of the NAND is never written.
# Fastboot over USB with OK + Mute held, after "layout.sh fastboot" (the UBI volume "ngboot") or
# without a kernel to start; "fastboot flash <UBI volume>". Installed by tools/install_remote_kernel6.py
# --uboot-ng, which moves the 6.18 kernel to the volume "linux" (build/kernel6_remote/layout.sh).
#
#   BOARDS     what to build: hub, remote or "hub remote" (default hub)
#   UBOOT_SRC  a U-Boot git clone that has the v2026.10 commit (default: a shallow clone into WORK)
#   WORK       build folder (default ~/kbuild6/uboot-ng)
#   OUT_DIR    output folder (default build/output/uboot_ng): u-boot-ng-hub.uImage,
#              u-boot-ng-remote.uImage
#
# Host needs: git, make, flex, bison, python3, xz, mkimage (u-boot-tools), and mips-linux-gnu-gcc
# (gcc-mips-linux-gnu) for the Hub, arm-linux-gnueabi-gcc (gcc-arm-linux-gnueabi) for the remote.
set -euo pipefail

UBOOT_TAG=v2026.10
UBOOT_COMMIT=5508406582f6f7120dce0c4b3059819a41788db2
UBOOT_URL=https://source.denx.de/u-boot/u-boot.git
# the GitHub mirror, when denx.de does not answer: the same commit (checked below)
UBOOT_MIRROR=https://github.com/u-boot/u-boot.git
SLOT_SIZE=$((0x50000))  # 0x10000-0x60000; the env block follows
LOADADDR=0x80100000     # CONFIG_TEXT_BASE of harmony_hub_defconfig
REMOTE_LOADADDR=0xc2000000  # CONFIG_TEXT_BASE of harmony_remote_defconfig
BOARDS="${BOARDS:-hub}"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
PATCHES="$REPO_ROOT/build/uboot_ng/patches"
WORK="${WORK:-$HOME/kbuild6/uboot-ng}"
OUT_DIR="${OUT_DIR:-$REPO_ROOT/build/output/uboot_ng}"

tools=(git make flex bison python3 xz mkimage)
for b in $BOARDS; do
    case "$b" in
        hub) tools+=(mips-linux-gnu-gcc) ;;
        remote) tools+=(arm-linux-gnueabi-gcc) ;;
        *) echo "Error: unknown board $b (BOARDS: hub, remote)" >&2; exit 1 ;;
    esac
done
for t in "${tools[@]}"; do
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

build_hub() {
    echo "=== Building (Hub) ==="
    local obj="$WORK/hub" bin size
    local make=(make -C "$TREE" O="$obj" -j"$(nproc)" CROSS_COMPILE=mips-linux-gnu-)
    "${make[@]}" harmony_hub_defconfig > /dev/null
    "${make[@]}" > "$WORK/build-hub.log" 2>&1 || { grep -n -m 20 -i "error" "$WORK/build-hub.log" >&2; exit 1; }

    # LZMA with the size in the header and lc=1,lp=2,pb=2, as the kernel image (build_kernel6.sh):
    # the stock U-Boot's decoder reads the size from the header. Type "Linux kernel": the stock
    # bootm boots nothing else.
    echo "=== Packing (Hub) ==="
    bin="$obj/u-boot.bin"
    xz --format=lzma --lzma1=preset=9e,dict=8MiB,lc=1,lp=2,pb=2 -c "$bin" > "$WORK/u-boot.lzma"
    python3 - "$bin" "$WORK/u-boot.lzma" <<'PY'
import os, struct, sys
with open(sys.argv[2], 'r+b') as f:
    f.seek(5)
    f.write(struct.pack('<Q', os.path.getsize(sys.argv[1])))
PY
    mkimage -A mips -O linux -T kernel -C lzma -a "$LOADADDR" -e "$LOADADDR" \
        -n "U-Boot-NG $UBOOT_TAG hub" -d "$WORK/u-boot.lzma" "$OUT_DIR/u-boot-ng-hub.uImage" > /dev/null
    size=$(stat -c %s "$OUT_DIR/u-boot-ng-hub.uImage")
    if [ "$size" -gt "$SLOT_SIZE" ]; then
        echo "Error: u-boot-ng-hub.uImage is $size bytes, the slot holds $SLOT_SIZE" >&2
        exit 1
    fi
    echo "u-boot-ng-hub.uImage: $size bytes (u-boot.bin $(stat -c %s "$bin"))"
}

build_remote() {
    echo "=== Building (remote) ==="
    local obj="$WORK/remote" bin
    local make=(make -C "$TREE" O="$obj" -j"$(nproc)" CROSS_COMPILE=arm-linux-gnueabi-)
    "${make[@]}" harmony_remote_defconfig > /dev/null
    "${make[@]}" > "$WORK/build-remote.log" 2>&1 || { grep -n -m 20 -i "error" "$WORK/build-remote.log" >&2; exit 1; }

    # Uncompressed (a fraction of the volume; the stock bootm copies it to the load address).
    # Type "Linux kernel": the stock bootm boots nothing else.
    echo "=== Packing (remote) ==="
    bin="$obj/u-boot.bin"
    mkimage -A arm -O linux -T kernel -C none -a "$REMOTE_LOADADDR" -e "$REMOTE_LOADADDR" \
        -n "U-Boot-NG $UBOOT_TAG remote" -d "$bin" "$OUT_DIR/u-boot-ng-remote.uImage" > /dev/null
    # the stock U-Boot reads it from the UBI volume "kernel": 17 LEBs of 126976 bytes
    local size vol=$((17 * 126976))
    size=$(stat -c %s "$OUT_DIR/u-boot-ng-remote.uImage")
    if [ "$size" -gt "$vol" ]; then
        echo "Error: u-boot-ng-remote.uImage is $size bytes, the \"kernel\" volume holds $vol" >&2
        exit 1
    fi
    echo "u-boot-ng-remote.uImage: $size bytes"
}

for b in $BOARDS; do
    "build_$b"
done
