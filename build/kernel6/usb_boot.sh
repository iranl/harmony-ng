#!/bin/sh
# Systems on a USB stick that U-Boot-NG boots (Linux 6.18 Hub system): the Hub's kernel, root file
# system, data and cache all on the stick, the flash untouched (U-Boot-NG passes it read-only).
# U-Boot-NG tries the stick on the first boot after a healthy one: /harmony/boot.env names the
# system (hng_system=<name>), /harmony/<name>/uImage boots with harmony.usb=<name>, and its init
# (build/kernel6/usb_root.sh) mounts the rest. Without the stick the flash boots as before.
#
#   usb_boot.sh format <dev> --yes      erase <dev> (/dev/sdX): one ext4 file system "HARMONYNG"
#   usb_boot.sh install <name> <uImage> <rootfs.sqfs> [--copy-data] [--replace]
#                                       put a system on the stick (harmony-hub-usb.uImage and the
#                                       root file system of the same kernel build), the Bluetooth
#                                       PSKEY files with it; --copy-data: the running system's data
#                                       and cache too (Harmony-NG, settings, Wi-Fi, SSH keys).
#                                       A system of that name is refused (update keeps its data),
#                                       --replace starts it anew; the old one stays until the new
#                                       one is complete
#   usb_boot.sh default <name>          the system U-Boot-NG boots from now on
#   usb_boot.sh off                     no system: U-Boot-NG boots the flash (the stick stays, and
#                                       so does this choice when another system is installed)
#   usb_boot.sh list                    the systems, the default one marked with *
#   usb_boot.sh update <name> <rootfs.sqfs> [<uImage>]
#                                       a new root file system (in place at the next boot: init
#                                       renames rootfs.sqfs.new) and kernel; its data stay
#
# Booted from the stick, it is /usb; booted from the flash, the port goes to host mode
# (usb_storage.sh scan: the USB device side goes until the next boot) and the stick is mounted on
# /tmp/usbboot. The drivers on a flash boot are the usb-storage kernel module package.
ME=usb_boot
MNT=
USB_STORAGE=${USB_BOOT_STORAGE_SH:-/usr/lib/kernel6/usb_storage.sh}
PSKEYS=${USB_BOOT_PSKEYS:-/lib/firmware}
# tests (tests/test_usb_boot.py): the mount table, kernel arguments, the stick of a stick boot
MOUNTS=${USB_BOOT_MOUNTS:-/proc/mounts}
CMDLINE=${USB_BOOT_CMDLINE:-/proc/cmdline}
USB=${USB_BOOT_USB:-/usb}
LOCK=${USB_BOOT_LOCK:-/tmp/ota_update.lock}

die() { echo "$ME: $*" >&2; [ "$MNT" = /tmp/usbboot ] && umount /tmp/usbboot 2>/dev/null; exit 1; }
# a system name: 1 to 32 letters, digits, . _ -, not starting with a dot (no . or .., and the
# folders install builds in); the Hub daemon's rule (http_api_network.c usb_boot_name_ok)
name_ok() {
    case "$1" in "" | .* | *[!A-Za-z0-9._-]*) die "bad system name '$1' (letters, digits, . _ -; not starting with .)" ;; esac
    [ ${#1} -le 32 ] || die "bad system name '$1' (at most 32 characters)"
}

# room on the stick for files $@, with 1 MB to spare
room_for() {
    need=1024
    for f in "$@"; do need=$((need + $(wc -c < "$f") / 1024)); done
    free=$(df -k "$MNT" | awk 'NR == 2 { print $4 }')
    [ "${free:-0}" -gt "$need" ] || die "not enough room on the stick (${free:-0} KB free, $need KB needed)"
}

# the stick's file system on $MNT
stick() {
    if grep -q " $USB " "$MOUNTS" && [ -d "$USB/harmony" ]; then
        MNT=$USB
        return
    fi
    if grep -q ' /tmp/usbboot ' "$MOUNTS"; then
        MNT=/tmp/usbboot
        return
    fi
    [ -n "$(sh "$USB_STORAGE" devices 2>/dev/null)" ] || sh "$USB_STORAGE" scan > /dev/null || die "no USB host mode"
    mkdir -p /tmp/usbboot
    for dev in $(sh "$USB_STORAGE" devices | cut -d' ' -f1) /dev/sd[a-z][1-9]; do
        [ -b "$dev" ] || continue
        if mount -t ext4 -o noatime "$dev" /tmp/usbboot 2>/dev/null; then
            if [ -d /tmp/usbboot/harmony ]; then
                MNT=/tmp/usbboot
                return
            fi
            umount /tmp/usbboot
        fi
    done
    die "no stick with /harmony (format one first)"
}

set_default() {
    printf 'hng_system=%s\n' "$1" > "$MNT/harmony/boot.env.new" && mv -f "$MNT/harmony/boot.env.new" "$MNT/harmony/boot.env" ||
        die "cannot write boot.env"
    sync
}

# the kernel tag of the uImage $1: the data CRC of its header, as 8 hex digits
kernel_tag() { od -An -tx1 -j24 -N4 "$1" | tr -d ' \n'; }

# A root file system that waits in the folder $1 for its next boot, settled now as usb_root.sh does
# then (new_root): in place under the kernel of its tag, else dropped. Then uImage and rootfs.sqfs
# are a pair, and another update that fails leaves that pair.
settle() {
    if [ -f "$1/rootfs.sqfs.new" ]; then
        if [ ! -f "$1/rootfs.sqfs.new.kernel" ] ||
           { tag=$(head -c 8 "$1/rootfs.sqfs.new.kernel"); [ ${#tag} = 8 ] && [ "$tag" = "$(kernel_tag "$1/uImage")" ]; }; then
            mv -f "$1/rootfs.sqfs.new" "$1/rootfs.sqfs" || die "cannot finish the last update of $1"
        else
            rm -f "$1/rootfs.sqfs.new"
        fi
        sync
    fi
    rm -f "$1/rootfs.sqfs.new.kernel"
}

# update.sh's lock (apply_locked), held until this script ends: its "apply" puts its own copies in the
# same folder (kernel6_stick), so neither starts while the other runs. Same rules as there: the
# owner's pid and start time, a lock whose owner is gone is taken over.
proc_start() { sed 's/.*) //' "/proc/$1/stat" 2>/dev/null | awk '{print $20}'; }
lock_owner_runs() {
    n=0
    while [ ! -s "$LOCK/pid" ] && [ -d "$LOCK" ] && [ $n -lt 3 ]; do sleep 1; n=$((n + 1)); done
    owner=$(cat "$LOCK/pid" 2>/dev/null)
    start=$(cat "$LOCK/start" 2>/dev/null)
    [ -n "$owner" ] && [ -d "/proc/$owner" ] || return 1
    if [ -n "$start" ]; then
        [ "$(proc_start "$owner")" = "$start" ]
    else
        grep -q 'update.sh' "/proc/$owner/cmdline" 2>/dev/null
    fi
}
take_lock() {
    if ! mkdir "$LOCK" 2>/dev/null; then
        lock_owner_runs && die "an update runs on the Hub: run this again when it has ended (nothing was changed)"
        rm -rf "$LOCK"
        mkdir "$LOCK" 2>/dev/null || die "an update starts on the Hub: run this again when it has ended (nothing was changed)"
    fi
    trap 'rm -rf "$LOCK"' EXIT
    echo "$$" > "$LOCK/pid"
    proc_start $$ > "$LOCK/start"
}

case "$1" in
format)
    dev="$2"
    [ "$3" = --yes ] || die "format erases $dev: run it with --yes"
    case "$dev" in /dev/sd[a-z]) ;; *) die "$dev is not a USB disk (/dev/sdX)" ;; esac
    grep -q " $USB " "$MOUNTS" && die "booted from a USB stick: format from the flash system"
    [ -n "$(sh "$USB_STORAGE" devices 2>/dev/null)" ] || sh "$USB_STORAGE" scan > /dev/null || die "no USB host mode"
    [ -b "$dev" ] || die "$dev not found"
    for m in $(grep "^$dev" "$MOUNTS" | cut -d' ' -f2); do umount "$m" || die "$m busy"; done
    MKFS=$(ls /cache/kernel6/pkg/*/usb-storage/bin/mke2fs 2>/dev/null | head -n 1)
    [ -x "$MKFS" ] || MKFS=$(command -v mkfs.ext4) || die "mke2fs missing (the usb-storage package)"
    # the old partition table and file system signatures go: U-Boot-NG reads the whole disk
    dd if=/dev/zero of="$dev" bs=1024 count=1024 2>/dev/null
    echo "$ME: formatting $dev (ext4, HARMONYNG)"
    "$MKFS" -F -q -t ext4 -L HARMONYNG -m 0 "$dev" || die "mke2fs failed"
    mkdir -p /tmp/usbboot
    mount -t ext4 -o noatime "$dev" /tmp/usbboot || die "cannot mount $dev"
    MNT=/tmp/usbboot
    mkdir -p /tmp/usbboot/harmony
    sync
    echo "$ME: $dev is ready for systems (usb_boot.sh install)"
    ;;

install)
    name_ok "$2"
    [ -f "$3" ] && [ -f "$4" ] || die "usage: install <name> <uImage> <rootfs.sqfs> [--copy-data] [--replace]"
    copy=
    replace=
    for o in "$5" "$6"; do
        case "$o" in
        --copy-data) copy=1 ;;
        --replace) replace=1 ;;
        "") ;;
        *) die "usage: install <name> <uImage> <rootfs.sqfs> [--copy-data] [--replace]" ;;
        esac
    done
    stick
    S=$MNT/harmony/$2
    T=$MNT/harmony/.$2.new
    [ "$MNT" = "$USB" ] && grep -q "harmony.usb=$2\( \|$\)" "$CMDLINE" && die "$2 is the running system: use update"
    [ -e "$S" ] && [ -z "$replace" ] &&
        die "$2 is on the stick already: update keeps its data (usb_boot.sh update), install --replace starts it anew"
    rm -rf "$T"
    room_for "$3" "$4"
    # built aside: a copy that fails leaves the old system as it was
    mkdir -p "$T/data/upper/kernel6/firmware" "$T/data/work" "$T/cache/kernel6"
    cp "$3" "$T/uImage" || { rm -rf "$T"; die "cannot copy the kernel"; }
    cp "$4" "$T/rootfs.sqfs" || { rm -rf "$T"; die "cannot copy the root file system"; }
    if [ -n "$copy" ]; then
        echo "$ME: copying this system's data and cache"
        upper=/overlay/upper
        [ "$MNT" = "$USB" ] && upper=$(sed -n 's/.*upperdir=\([^,]*\).*/\1/p' "$MOUNTS" | head -n 1)
        # overlayfs xattrs (opaque directories) are not copied by BusyBox cp; whiteouts are
        cp -a "$upper/." "$T/data/upper/" || { rm -rf "$T"; die "data copy failed"; }
        cp -a /cache/. "$T/cache/" || { rm -rf "$T"; die "cache copy failed"; }
        rm -rf "$T/cache/kernel6" "$T/data/upper/usb" "$T/data/upper/flash"
        mkdir -p "$T/cache/kernel6"
    else
        echo "$ME: $2 starts without this system's data: no Wi-Fi, no SSH keys (--copy-data copies them)"
    fi
    # the stock firmware's Bluetooth PSKEY files are in no image: without them the chip never starts
    for f in "$PSKEYS"/csr8811-*.psr; do
        [ -f "$f" ] && { cp "$f" "$T/data/upper/kernel6/firmware/" || { rm -rf "$T"; die "cannot copy $f"; }; }
    done
    sync
    if [ -e "$S" ]; then
        rm -rf "$MNT/harmony/.$2.old"
        mv "$S" "$MNT/harmony/.$2.old" || { rm -rf "$T"; die "cannot replace $2"; }
    fi
    mv "$T" "$S" || die "cannot put $2 in place (the old one: $MNT/harmony/.$2.old)"
    rm -rf "$MNT/harmony/.$2.old"
    # the first system boots by default; after off, the choice stays
    [ -f "$MNT/harmony/boot.env" ] || set_default "$2"
    sync
    echo "$ME: $2 installed ($(du -sk "$S" | cut -f1) KB)"
    ;;

update)
    name_ok "$2"
    [ -f "$3" ] || die "usage: update <name> <rootfs.sqfs> [<uImage>]"
    [ -z "$4" ] || [ -f "$4" ] || die "$4 not found"
    take_lock
    stick
    S=$MNT/harmony/$2
    [ -d "$S" ] || die "no system $2"
    rm -f "$S/rootfs.sqfs.tmp" "$S/uImage.tmp"
    settle "$S"
    room_for "$3" ${4:+"$4"}
    # both copied first under temporary names: a copy that fails changes nothing
    cp "$3" "$S/rootfs.sqfs.tmp" || { rm -f "$S/rootfs.sqfs.tmp"; die "cannot copy the root file system"; }
    if [ -n "$4" ]; then
        cp "$4" "$S/uImage.tmp" || { rm -f "$S/rootfs.sqfs.tmp" "$S/uImage.tmp"; die "cannot copy the kernel"; }
    fi
    sync
    # in place in the order of update.sh (kernel6_stick): the tag of the kernel the new root goes
    # with, the root, the kernel last. usb_root.sh puts the root in place only under that kernel, so
    # a cut in between boots the old kernel with the old root.
    if [ -n "$4" ]; then k=$S/uImage.tmp; else k=$S/uImage; fi
    if ! { kernel_tag "$k"; echo; } > "$S/rootfs.sqfs.new.kernel" || ! sync ||
       ! mv -f "$S/rootfs.sqfs.tmp" "$S/rootfs.sqfs.new" || ! sync ||
       { [ -n "$4" ] && ! mv -f "$S/uImage.tmp" "$S/uImage"; }; then
        rm -f "$S/rootfs.sqfs.tmp" "$S/uImage.tmp" "$S/rootfs.sqfs.new" "$S/rootfs.sqfs.new.kernel"
        sync
        die "cannot put the new system in place: $2 stays as it was"
    fi
    sync
    echo "$ME: $2 updated: in place at its next boot (its data stay)"
    ;;

default)
    name_ok "$2"
    stick
    [ -f "$MNT/harmony/$2/uImage" ] || die "no system $2"
    set_default "$2"
    echo "$ME: U-Boot-NG boots $2 from the stick"
    ;;

off)
    stick
    # an empty name (U-Boot-NG boots the flash), not no file: install then keeps this choice
    set_default ""
    echo "$ME: U-Boot-NG boots the flash (the systems stay on the stick)"
    ;;

list)
    stick
    def=$(sed -n 's/^hng_system=//p' "$MNT/harmony/boot.env" 2>/dev/null)
    for d in "$MNT"/harmony/*/; do
        [ -f "$d/uImage" ] || continue
        n=$(basename "$d")
        mark=" "
        [ "$n" = "$def" ] && mark="*"
        echo "$mark $n $(du -sk "$d" | cut -f1)"
    done
    ;;

*)
    sed -n '8,23p' "$0" >&2
    exit 2
    ;;
esac
[ "$MNT" = /tmp/usbboot ] && umount /tmp/usbboot
exit 0
