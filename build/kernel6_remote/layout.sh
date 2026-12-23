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
#             Linux's request for fastboot to U-Boot-NG.
#   stock under U-Boot-NG
#             the way back to stock keeps U-Boot-NG (and so USB recovery): the stock kernel goes to
#             "linux", which U-Boot-NG starts as it starts the 6.18 kernel, and cache grows back to
#             what the free space allows (at most the stock size) for the stock system.
#
# The stock U-Boot reads "kernel" and "kernel2" by name and the stock system mounts the others by
# name, so names stay and volume IDs do not matter. mfg is never touched.
#
#   sh layout.sh ubootng   the U-Boot-NG volumes (cache small, "linux" and "ngboot" made); nothing is written
#                          to "kernel" here. Done again after a cut, it goes on where it stopped.
#   sh layout.sh stock     the stock volumes again: "ngboot" and "linux" removed, cache as large as the free
#                          space allows (at most the stock size), empty. Only once "kernel" holds
#                          the stock kernel again: without "linux" U-Boot-NG has no Linux to start.
#   sh layout.sh ngstock   stock under U-Boot-NG: cache as large as the free space allows (at most the
#                          stock size), empty; "linux" and "ngboot" stay. Once "linux" holds the stock kernel.
#   sh layout.sh stockdev  the device the stock kernel goes to on the way back: "linux" when "kernel"
#                          holds U-Boot-NG, else "kernel"
#   sh layout.sh back      after the stock kernel was written there: ngstock under U-Boot-NG, else stock
#                          (when the U-Boot-NG volumes are there)
#   sh layout.sh show      "ubootng" or "stock" (stock under U-Boot-NG shows "ubootng": "linux" is there)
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

# 0 when the "kernel" volume holds U-Boot-NG (its uImage name)
layout_has_ubootng() {
    d=$(layout_dev kernel) || return 1
    case "$(${LAYOUT_BB}dd if="$d" bs=64 count=1 2>/dev/null | ${LAYOUT_BB}dd bs=1 skip=32 count=9 2>/dev/null)" in
    U-Boot-NG) return 0 ;;
    esac
    return 1
}

# the device the stock kernel goes to on the way back to stock: "linux" under U-Boot-NG, which
# stays in "kernel" and starts it from there; else "kernel"
layout_stock_dev() {
    if layout_has_ubootng && layout_vol linux >/dev/null; then
        layout_dev linux
    else
        layout_dev kernel
    fi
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

# stock under U-Boot-NG: the stock system's cache back, as large as the free space allows (at
# most the stock size); "linux" (now the stock kernel) and "ngboot" stay
layout_ngstock() {
    layout_vol linux >/dev/null || { layout_say "no volume linux: not the U-Boot-NG layout"; return 1; }
    # only when it can grow: a new cache is an empty one
    if [ "$(layout_lebs cache)" -lt $STOCK_CACHE_LEBS ] && [ "$(layout_free)" -gt 0 ]; then
        layout_cache $STOCK_CACHE_LEBS || return 1
    fi
    layout_say "stock under U-Boot-NG: cache $(layout_lebs cache) LEBs, linux $(layout_lebs linux) LEBs, $(layout_free) free"
}

# after the stock kernel went back (to layout_stock_dev): the volumes that go with it
layout_back() {
    if layout_has_ubootng; then
        layout_ngstock
    elif layout_vol linux >/dev/null; then
        layout_stock
    fi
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
    ngstock) layout_ngstock ;;
    stockdev) layout_stock_dev ;;
    back) layout_back ;;
    show) layout_show ;;
    fastboot) layout_fastboot ;;
    *) echo "usage: layout.sh ubootng|stock|ngstock|stockdev|back|show|fastboot" >&2; exit 2 ;;
    esac
fi
