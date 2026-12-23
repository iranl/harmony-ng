#!/bin/sh
# Systems on a USB stick that U-Boot-NG boots (Linux 6.18 Hub system): the Hub's kernel, root file
# system, data and cache all on the stick, the flash untouched (U-Boot-NG passes it read-only).
# U-Boot-NG tries the stick on the first boot after a healthy one: /harmony/boot.env names the
# system (hng_system=<name>), /harmony/<name>/uImage boots with harmony.usb=<name>, and its init
# (build/kernel6/usb_root.sh) mounts the rest. Without the stick the flash boots as before.
#
#   usb_boot.sh format <dev> --yes      erase <dev> (/dev/sdX): one ext4 file system "HARMONYNG"
#   usb_boot.sh install <name> <uImage> <rootfs.sqfs> [--copy-data]
#                                       put a system on the stick (harmony-hub-usb.uImage and the
#                                       root file system of the same kernel build), the Bluetooth
#                                       PSKEY files with it; --copy-data: the running system's data
#                                       and cache too (Harmony-NG, settings, Wi-Fi, SSH keys)
#   usb_boot.sh default <name>          the system U-Boot-NG boots from now on
#   usb_boot.sh off                     no system: U-Boot-NG boots the flash (the stick stays)
#   usb_boot.sh list                    the systems, the default one marked with *
#   usb_boot.sh update <name> <rootfs.sqfs> [<uImage>]
#                                       a new root file system (in place at the next boot: init
#                                       renames rootfs.sqfs.new) and kernel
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

die() { echo "$ME: $*" >&2; [ "$MNT" = /tmp/usbboot ] && umount /tmp/usbboot 2>/dev/null; exit 1; }
name_ok() { case "$1" in "" | *[!A-Za-z0-9._-]*) die "bad system name '$1' (letters, digits, . _ -)" ;; esac; }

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
    [ -f "$3" ] && [ -f "$4" ] || die "usage: install <name> <uImage> <rootfs.sqfs> [--copy-data]"
    stick
    S=$MNT/harmony/$2
    [ "$MNT" = "$USB" ] && grep -q "harmony.usb=$2\( \|$\)" "$CMDLINE" && die "$2 is the running system: use update"
    need=$(( ($(wc -c < "$3") + $(wc -c < "$4")) / 1024 + 1024 ))
    free=$(df -k "$MNT" | awk 'NR == 2 { print $4 }')
    [ "$free" -gt "$need" ] || die "not enough room on the stick ($free KB free, $need KB needed)"
    rm -rf "$S"
    mkdir -p "$S/data/upper/kernel6/firmware" "$S/data/work" "$S/cache/kernel6"
    cp "$3" "$S/uImage.new" && mv "$S/uImage.new" "$S/uImage" || die "cannot copy the kernel"
    cp "$4" "$S/rootfs.sqfs.new" && mv "$S/rootfs.sqfs.new" "$S/rootfs.sqfs" || die "cannot copy the root file system"
    if [ "$5" = --copy-data ]; then
        echo "$ME: copying this system's data and cache"
        upper=/overlay/upper
        [ "$MNT" = "$USB" ] && upper=$(sed -n 's/.*upperdir=\([^,]*\).*/\1/p' "$MOUNTS" | head -n 1)
        # overlayfs xattrs (opaque directories) are not copied by BusyBox cp; whiteouts are
        cp -a "$upper/." "$S/data/upper/" || die "data copy failed"
        cp -a /cache/. "$S/cache/" || die "cache copy failed"
        rm -rf "$S/cache/kernel6" "$S/data/upper/usb" "$S/data/upper/flash"
        mkdir -p "$S/cache/kernel6"
    fi
    # the stock firmware's Bluetooth PSKEY files are in no image: without them the chip never starts
    for f in "$PSKEYS"/csr8811-*.psr; do
        [ -f "$f" ] && cp "$f" "$S/data/upper/kernel6/firmware/"
    done
    [ -f "$MNT/harmony/boot.env" ] || set_default "$2"
    sync
    echo "$ME: $2 installed ($(du -sk "$S" | cut -f1) KB)"
    ;;

update)
    name_ok "$2"
    [ -f "$3" ] || die "usage: update <name> <rootfs.sqfs> [<uImage>]"
    stick
    S=$MNT/harmony/$2
    [ -d "$S" ] || die "no system $2"
    cp "$3" "$S/rootfs.sqfs.tmp" && mv -f "$S/rootfs.sqfs.tmp" "$S/rootfs.sqfs.new" || die "cannot copy the root file system"
    if [ -n "$4" ]; then
        cp "$4" "$S/uImage.new" && mv -f "$S/uImage.new" "$S/uImage" || die "cannot copy the kernel"
    fi
    sync
    echo "$ME: $2 updated: in place at its next boot"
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
    rm -f "$MNT/harmony/boot.env"
    sync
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
    sed -n '7,20p' "$0" >&2
    exit 2
    ;;
esac
[ "$MNT" = /tmp/usbboot ] && umount /tmp/usbboot
exit 0
