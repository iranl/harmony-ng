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
#   sh layout.sh ubootng   the U-Boot-NG volumes (cache small, "linux" and "ngboot" made, root shrunk:
#                          shrinkroot); nothing is written to "kernel" here. Done again after a cut, it
#                          goes on where it stopped; /kernel6/init does it at each start under U-Boot-NG,
#                          so a cache that grew back on a way back to stock shrinks again.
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
#   sh layout.sh shrinkroot  "root" down to the LEBs its stock squashfs uses (bytes_used): the stock
#                          image is 11.4 MB in a 31.5 MB volume on the Elite, about 20 MB freed. The
#                          squashfs is not touched, so the stock system, Menu + Off and the stock
#                          assets of the 6.18 system work as before. Only while nothing has it open
#                          (/kernel6/init does it at a 6.18 boot under U-Boot-NG, before remote_ui
#                          mounts the assets); the size it had is kept in stock_root.lebs.
#   sh layout.sh growroot  "root" back to that size (as far as the free space allows); the ways back
#                          to stock (stock, ngstock, back) do it first, before the cache grows
#   sh layout.sh growdata  "data" grown by all the free space and formatted anew, then the files
#                          /kernel6/init put in RAM (kernel6/, the SSH keys) put back on it. Run only
#                          by /kernel6/init, from its RAM root ($LAYOUT_RAM/old: the old root, the data
#                          volume, unmounted here; $LAYOUT_RAM/keep: the files), when
#                          tools/install_remote_kernel6.py asked for it (kernel6/growdata) once it had
#                          a copy of the whole volume, which it puts back afterwards (kernel6/
#                          restore.pending until then). UBIFS format 4 and LZO: the stock kernel
#                          (2.6.37) mounts it as before. Exit code 0: done; 1: nothing changed (the
#                          volume is as it was); 2: the volume was wiped, then a step failed.
# Sourced by /kernel6/init with LAYOUT_LIB=1: the functions only.
#
# Exit code 0 when the layout is there, 1 when a step failed (the message says which).

LAYOUT_UBI=${LAYOUT_UBI:-/dev/ubi0}
LAYOUT_SYS=${LAYOUT_SYS:-/sys/class/ubi}
LAYOUT_DEV=${LAYOUT_DEV:-/dev}
LAYOUT_MOUNTS=${LAYOUT_MOUNTS:-/proc/mounts}
LAYOUT_BB=${LAYOUT_BB:-}   # "/data/busybox " on the stock system, whose BusyBox lacks the UBI applets
LAYOUT_DIR=${LAYOUT_DIR:-${0%/*}}   # kernel6/ on the data volume: stock_root.lebs (also when sourced by init)
LEB=126976              # the remotes' NAND: 128 KiB erase blocks, 2 KiB pages
STOCK_CACHE_LEBS=281    # Logitech's cache volume
NG_CACHE_LEBS=40        # under U-Boot-NG: 4.8 MiB, for the factory reset flag
LINUX_LEBS=24           # the 6.18 kernel: 2.9 MiB (the stock "kernel" volume has 17)
NGBOOT_LEBS=1           # "fastboot" at its start: U-Boot-NG (env ngboot) reads and clears it
STOCK_ROOT_LEBS=248     # Logitech's root volume (the Elite's), when stock_root.lebs is gone
LAYOUT_RAM=${LAYOUT_RAM:-}   # growdata: the RAM root /kernel6/init pivoted to ("" is /)
LAYOUT_UBIFS_VER=${LAYOUT_UBIFS_VER:-/sys/module/ubifs/parameters/default_version}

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
    [ -z "$LAYOUT_LOG" ] || echo "layout: $*" >> "$LAYOUT_LOG"   # growdata: no console to read on every remote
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

# the stock squashfs in "root": its bytes_used (superblock offset 40, 64-bit little endian), or
# nothing when the volume holds no squashfs
layout_root_used() {
    d=$(layout_dev root) || return 1
    hdr=$(${LAYOUT_BB}dd if="$d" bs=64 count=1 2>/dev/null | ${LAYOUT_BB}od -An -tu4 -v)
    set -- $hdr
    # hsqs: 0x73717368; bytes_used: the 11th and 12th 32-bit words
    [ "$1" = 1936814952 ] && [ "${12}" = 0 ] && [ -n "${11}" ] || return 1
    echo "${11}"
}

# 0 when something has "root" open: a mount of it (ubiblock, gluebi mtdblock, UBIFS)
layout_root_busy() {
    v=$(layout_vol root) || return 1
    id=${v##*_}
    grep -q -e "^/dev/ubiblock0_$id " -e "^ubi0:root " -e "^ubi0_$id " -e "^/dev/mtdblock" "$LAYOUT_MOUNTS" 2>/dev/null
}

layout_rsvol() {   # name, LEBs
    v=$(layout_vol "$1") || return 1
    ${LAYOUT_BB}ubirsvol "$LAYOUT_UBI" -n "${v##*_}" -s $(($2 * LEB)) >/dev/null ||
        { layout_say "resizing the volume $1 to $2 LEBs failed"; return 1; }
}

# "root" down to the LEBs its squashfs uses; its size before kept in stock_root.lebs. Nothing to do
# (no squashfs, already small, in use) is not a failure: the space is only a bonus.
layout_root_shrink() {
    used=$(layout_root_used) || { layout_say "root holds no stock squashfs: not shrunk"; return 0; }
    have=$(layout_lebs root)
    need=$(((used + LEB - 1) / LEB))
    [ "$have" -gt "$need" ] || return 0
    if layout_root_busy; then
        layout_say "root is in use: not shrunk"
        return 0
    fi
    # the size to go back to: kept from the first shrink on
    [ -s "$LAYOUT_DIR/stock_root.lebs" ] || { echo "$have" > "$LAYOUT_DIR/stock_root.lebs" && sync; } ||
        { layout_say "cannot keep the root size: not shrunk"; return 1; }
    layout_rsvol root "$need" || return 1
    [ "$(layout_root_used)" = "$used" ] || { layout_say "root does not read back after the resize"; return 1; }
    layout_say "root: $have -> $need LEBs (its squashfs is $used bytes), $(layout_free) free"
}

# "root" back to the size it had (stock_root.lebs, else the stock size), as far as the free space
# allows; first on the ways back to stock, before the cache takes the free space
layout_root_grow() {
    layout_vol root >/dev/null || return 0
    want=$(cat "$LAYOUT_DIR/stock_root.lebs" 2>/dev/null)
    [ -n "$want" ] || want=$STOCK_ROOT_LEBS
    have=$(layout_lebs root)
    [ "$have" -lt "$want" ] || { rm -f "$LAYOUT_DIR/stock_root.lebs"; return 0; }
    # in use (remote_ui's stock assets, the stock system's root): the stock system runs on the
    # smaller volume all the same; the free space stays for a later growroot
    if layout_root_busy; then
        layout_say "root is in use: not grown back ($have of $want LEBs)"
        return 0
    fi
    n=$((have + $(layout_free)))
    [ "$n" -gt "$want" ] && n=$want
    [ "$n" -gt "$have" ] || { layout_say "no free space to grow root back"; return 0; }
    layout_rsvol root "$n" || return 1
    [ "$n" = "$want" ] && rm -f "$LAYOUT_DIR/stock_root.lebs"
    layout_say "root back to $n LEBs"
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
    # all there and small: only root may still shrink (a cache that grew back on a way back to
    # stock, then a switch to 6.18 again, shrinks below)
    c=$(layout_lebs cache)
    if layout_vol linux >/dev/null && layout_vol ngboot >/dev/null && [ "$c" -gt 0 ] && [ "$c" -le $NG_CACHE_LEBS ]; then
        layout_root_shrink
        return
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
    layout_root_shrink
}

layout_stock() {
    # root first: the stock system's own size for it (a Logitech update may write a larger root)
    layout_root_grow || return 1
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
    layout_root_grow || return 1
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

# the data volume grown and formatted anew (growdata in the header); its exit code says how far
layout_data_grow() {
    r=$LAYOUT_RAM
    # first the console and sysfs into the RAM root (the console stays open on the old root's
    # /dev; until sysfs is there, no UBI volume shows)
    mount --move "$r/old/dev" "$r/dev" 2>/dev/null
    mount --move "$r/old/sys" "$r/sys" 2>/dev/null
    layout_vol data >/dev/null || { layout_say "no volume data"; return 1; }
    have=$(layout_lebs data)
    add=$(layout_free)
    [ "$add" -gt 0 ] || { layout_say "data: no free space to grow by"; return 1; }
    # then, while nothing changed: the format the stock kernel reads (6.18 makes version 5 by
    # default, whose directory hashes 2.6.37 does not know)
    echo 4 > "$LAYOUT_UBIFS_VER" || { layout_say "data: cannot make UBIFS format 4: not changed"; return 1; }
    umount "$r/old" || { layout_say "data: still in use: not changed"; return 1; }
    n=$((have + add))
    layout_rsvol data $n || { layout_say "data: resizing to $n LEBs failed: not changed"; return 1; }
    # an empty volume: the first mount formats it, as large as the volume
    ${LAYOUT_BB}ubiupdatevol "$(layout_dev data)" -t || { layout_say "data: wiping failed"; return 2; }
    mkdir -p "$r/new"
    mount -t ubifs -o compr=lzo ubi0:data "$r/new" || { layout_say "data: formatting failed"; return 2; }
    # dev/: the kernel mounts devtmpfs there before /kernel6/init (without it: no loop device for
    # the root file system image)
    mkdir -p "$r/new/dev" && cp -a "$r/keep/." "$r/new/" ||
        { layout_say "data: putting kernel6/ back failed"; umount "$r/new"; return 2; }
    layout_say "data: $have -> $n LEBs, formatted anew; its files come back from install_remote_kernel6.py"
    [ -z "$LAYOUT_LOG" ] || cp "$LAYOUT_LOG" "$r/new/kernel6/growdata.log"
    sync
    umount "$r/new"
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
    shrinkroot) layout_root_shrink ;;
    growroot) layout_root_grow ;;
    growdata) layout_data_grow ;;
    *) echo "usage: layout.sh ubootng|stock|ngstock|stockdev|back|show|fastboot|shrinkroot|growroot|growdata" >&2
       exit 2 ;;
    esac
fi
