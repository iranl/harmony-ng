#!/bin/sh
# /kernel6/layout.sh on the remote's data volume: the UBI volume layouts of the screen remote.
#
#   stock     Logitech's: kernel (the kernel the stock U-Boot boots), kernel2 (its fallback), root,
#             data, cache (281 LEBs), mfg, log
#   U-Boot-NG kernel holds U-Boot-NG (the stock U-Boot boots it as its kernel; build/build_uboot_ng.sh
#             BOARDS=remote), which boots the 6.18 kernel from the new volume "linux"; cache is
#             small (it only carries the factory reset flag to the stock system). The rest of the
#             old cache stays free. kernel2 keeps the stock kernel: a cut U-Boot-NG write still
#             starts the stock system, with USB network and SSH. "ngboot" (1 LEB) carries
#             Linux's request for fastboot to U-Boot-NG (the stock U-Boot clears the MSP430's
#             boot command before U-Boot-NG could read it).
#
# The stock U-Boot reads "kernel" and "kernel2" by name and the stock system mounts the others by
# name, so names stay and volume IDs do not matter. mfg is never touched.
#
#   sh layout.sh ubootng   the U-Boot-NG volumes (cache small, "linux" and "ngboot" made); nothing is written
#                          to "kernel" here. Done again after a cut, it goes on where it stopped.
#   sh layout.sh stock     the stock volumes again: "ngboot" and "linux" removed, cache as large as the free
#                          space allows (at most the stock size), empty. Only once "kernel" holds
#                          the stock kernel again: without "linux" U-Boot-NG has no Linux to start.
#   sh layout.sh show      "ubootng" or "stock"
#   sh layout.sh fastboot  the next start of U-Boot-NG waits in fastboot (once; restart afterwards)
# Sourced by /kernel6/init with LAYOUT_LIB=1: the functions only.
#
# Exit code 0 when the layout is there, 1 when a step failed (the message says which).

LAYOUT_UBI=${LAYOUT_UBI:-/dev/ubi0}
LAYOUT_SYS=${LAYOUT_SYS:-/sys/class/ubi}
LAYOUT_DEV=${LAYOUT_DEV:-/dev}
LAYOUT_MOUNTS=${LAYOUT_MOUNTS:-/proc/mounts}
LAYOUT_BB=${LAYOUT_BB:-}   # "/data/busybox " on the stock system, whose BusyBox lacks the UBI applets
LEB=126976              # the remotes' NAND: 128 KiB erase blocks, 2 KiB pages
STOCK_CACHE_LEBS=281    # Logitech's cache volume
NG_CACHE_LEBS=40        # under U-Boot-NG: 4.8 MiB, for the factory reset flag
LINUX_LEBS=24           # the 6.18 kernel: 2.9 MiB (the stock "kernel" volume has 17)
NGBOOT_LEBS=1           # "fastboot" at its start: U-Boot-NG (env ngboot) reads and clears it

# the UBI volume directory under $LAYOUT_SYS of the volume named $1 (empty when there is none)
layout_vol() {
    for v in "$LAYOUT_SYS"/ubi0_*; do
        [ "$(cat "$v/name" 2>/dev/null)" = "$1" ] && { echo "$v"; return 0; }
    done
    return 1
}

# its device node
layout_dev() {
    v=$(layout_vol "$1") || return 1
    echo "$LAYOUT_DEV/${v##*/}"
}

# its size in LEBs (0 when there is none)
layout_lebs() {
    v=$(layout_vol "$1") && cat "$v/reserved_ebs" 2>/dev/null || echo 0
}

layout_free() {
    cat "$LAYOUT_SYS/ubi0/avail_eraseblocks" 2>/dev/null || echo 0
}

layout_show() {
    if layout_vol linux >/dev/null; then echo ubootng; else echo stock; fi
}

layout_say() {
    echo "layout: $*"
}

layout_mkvol() {   # name, LEBs
    ${LAYOUT_BB}ubimkvol "$LAYOUT_UBI" -N "$1" -s $(($2 * LEB)) >/dev/null ||
        { layout_say "making the volume $1 ($2 LEBs) failed"; return 1; }
}

layout_rmvol() {
    ${LAYOUT_BB}ubirmvol "$LAYOUT_UBI" -N "$1" >/dev/null || { layout_say "removing the volume $1 failed"; return 1; }
}

# cache emptied and made $1 LEBs (at most what is free once the old one is gone); an empty volume
# is formatted by the first UBIFS mount
layout_cache() {
    if grep -q "^ubi0:cache " "$LAYOUT_MOUNTS" 2>/dev/null; then
        layout_say "cache is mounted: not changed"
        return 1
    fi
    if layout_vol cache >/dev/null; then
        layout_rmvol cache || return 1
    fi
    n=$(layout_free)
    [ "$n" -gt "$1" ] && n=$1
    [ "$n" -gt 0 ] || { layout_say "no free space for cache"; return 1; }
    layout_mkvol cache "$n"
}

layout_ubootng() {
    for need in kernel kernel2 data mfg; do
        layout_vol $need >/dev/null || { layout_say "no volume $need: not a remote's layout"; return 1; }
    done
    if layout_vol linux >/dev/null && layout_vol ngboot >/dev/null && [ "$(layout_lebs cache)" -gt 0 ]; then
        return 0
    fi
    # cache first: the space for "linux" comes from it. A cut here leaves no cache, or no
    # "linux": both are made by the next run (the 6.18 system needs neither to start)
    if [ "$(layout_lebs cache)" -eq 0 ] || [ "$(layout_lebs cache)" -gt $NG_CACHE_LEBS ]; then
        layout_cache $NG_CACHE_LEBS || return 1
    fi
    if ! layout_vol linux >/dev/null; then
        [ "$(layout_free)" -ge $LINUX_LEBS ] || { layout_say "no room for the linux volume"; return 1; }
        layout_mkvol linux $LINUX_LEBS || return 1
    fi
    if ! layout_vol ngboot >/dev/null; then
        layout_mkvol ngboot $NGBOOT_LEBS || return 1
    fi
    layout_say "U-Boot-NG volumes: cache $(layout_lebs cache) LEBs, linux $(layout_lebs linux) LEBs, $(layout_free) free"
}

layout_stock() {
    # cache first, while "linux" is still there: a cut leaves at worst a cache of the free space
    if [ "$(layout_lebs cache)" -lt $STOCK_CACHE_LEBS ]; then
        layout_cache $STOCK_CACHE_LEBS || return 1
    fi
    if layout_vol ngboot >/dev/null; then
        layout_rmvol ngboot || return 1
    fi
    if layout_vol linux >/dev/null; then
        layout_rmvol linux || return 1
    fi
    layout_say "stock volumes: cache $(layout_lebs cache) LEBs, $(layout_free) free"
}

# the next start of U-Boot-NG offers fastboot: "fastboot" written to "ngboot"
layout_fastboot() {
    d=$(layout_dev ngboot) || { layout_say "no volume ngboot: U-Boot-NG is not installed"; return 1; }
    t=${TMPDIR:-/tmp}/ngboot.$$
    printf fastboot > "$t" &&
        ${LAYOUT_BB}ubiupdatevol "$d" "$t" >/dev/null || { rm -f "$t"; layout_say "writing ngboot failed"; return 1; }
    rm -f "$t"
    layout_say "the next start waits in fastboot"
}

if [ -z "$LAYOUT_LIB" ]; then
    case "$1" in
    ubootng) layout_ubootng ;;
    stock) layout_stock ;;
    show) layout_show ;;
    fastboot) layout_fastboot ;;
    *) echo "usage: layout.sh ubootng|stock|show|fastboot" >&2; exit 2 ;;
    esac
fi
