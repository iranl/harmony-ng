#!/bin/sh
# Data and cache on a USB stick (Linux 6.18 Hub system): an ext4 stick, formatted by the Hub with
# the user's consent, holds the overlay's writable layer (data/upper, data/work) and /cache
# (cache/). The flash keeps the boot state: /cache/kernel6 (flags, a staged root file system,
# the rescue scripts) stays on flash, bound over the stick's cache/kernel6, and the flash data
# partition keeps the data as they were at the set-up.
#
#   usb_storage.sh status               mode=flash|usb|usb-missing, the stick and its space,
#                                       package=installed|missing|builtin
#   usb_storage.sh devices              the USB disks: device size_kb (host mode needed)
#   usb_storage.sh scan                 USB host mode (the USB device side goes), then devices
#   usb_storage.sh setup <dev> --yes    erase <dev>, copy data and cache to it, reboot onto it
#   usb_storage.sh disable              back to the flash at the next boot (its copy from the
#                                       set-up: what changed on the stick since is not on it)
#   usb_storage.sh boot <uuid>          init (build/kernel6/init.c) only, chrooted in the root
#                                       file system: USB host mode, drivers, the stick on /mnt
#
# Without the stick (or with a stick that does not mount) init boots the rescue: the flash data,
# no Harmony-NG, SSH over USB and Wi-Fi (rc.sh, flag usb-missing). The stick must stay in while
# the Hub runs: its data are the Hub's.
#
# The drivers (usb-storage, sd_mod, ext4) and mke2fs are the usb-storage kernel module package
# (docs/KERNEL_PACKAGES.md), on flash in /cache/kernel6/pkg/<build>/usb-storage: init binds the
# flash's /cache into the root file system for "boot". Without it the stick cannot mount: the
# rescue as without the stick, and the flag usb-pkg-missing names the cause.
FLAG=/cache/kernel6/usb-storage        # the stick's file system UUID (flash)
MISSING=/cache/kernel6/usb-missing     # init: the stick did not come at the last boot
PKG_MISSING=/cache/kernel6/usb-pkg-missing   # init: the package was not there at the last boot
ROLE=/sys/bus/platform/devices/1b000000.usb/ci_hdrc.0/role
KB=$(cat /usr/lib/kernel6/kpkg.build 2>/dev/null)
PKG=/cache/kernel6/pkg/$KB/usb-storage
USBDEV=/sys/bus/usb/devices

die() { echo "usb_storage: $*" >&2; exit 1; }

# builtin: the root file system has the drivers (no package of them); installed; missing
pkg_state() {
    if [ -z "$KB" ] || ! grep -q '^usb-storage ' /usr/lib/kernel6/kpkg.index 2>/dev/null; then
        echo builtin
    elif [ -f "$PKG/PACKAGE" ]; then
        echo installed
    else
        echo missing
    fi
}
# scan, setup: a missing package is installed first (from the update source, update.sh)
UPDATE_SH=${USB_STORAGE_UPDATE_SH:-/data/harmony/update.sh}
need_pkg() {
    [ "$(pkg_state)" != missing ] && return 0
    if [ -f "$UPDATE_SH" ] && grep -q kpkg-install "$UPDATE_SH" 2>/dev/null; then
        echo "usb_storage: installing the USB storage package"
        sh "$UPDATE_SH" kpkg-install usb-storage
        rc=$?
        [ "$(pkg_state)" != missing ] && return 0
        [ $rc = 4 ] && die "update_required: the USB storage package comes with the system the update source holds: update the Hub, then set up the stick"
    fi
    die "the USB storage package is not installed: install it first (web UI, or /data/harmony/update.sh kpkg-install usb-storage)"
}

host_mode() {
    modprobe phy-ath79-usb
    modprobe ci_hdrc_usb2
    i=0
    while [ ! -e $ROLE ] && [ $i -lt 10 ]; do sleep 1; i=$((i + 1)); done
    [ "$(cat $ROLE 2>/dev/null)" = host ] || echo host > $ROLE || return 1
    modprobe usb-storage
    modprobe sd_mod
    modprobe ext4
}

# The USB devices on the port, hubs (class 09) left out: one interface class per line
usb_classes() {
    cat $USBDEV/*-[1-9]*:*/bInterfaceClass 2>/dev/null | grep -v '^09'
}

# A stick the kernel saw: a disk, or a mass storage interface (08) whose disk is not there yet
stick_seen() {
    [ -n "$(sh "$0" devices)" ] || usb_classes | grep -q '^08'
}

# The host controller taken down and started again, for a stick that did not enumerate (error
# -145, issue #469). The stick keeps its power (the Hub does not switch VBUS); it gets 2 s
# without a host. Everything on the port goes away for that time.
reset_host() {
    echo gadget > $ROLE 2>/dev/null
    rmmod ci_hdrc_usb2 2>/dev/null
    rmmod phy_ath79_usb 2>/dev/null
    sleep 2
    host_mode
}

# $dev: the file system with UUID $1, looked for up to $2 seconds
wait_uuid() {
    _w=0
    until dev=$(findfs "UUID=$1" 2>/dev/null); do
        [ $_w -ge "$2" ] && return 1
        sleep 1
        _w=$((_w + 1))
    done
}

case "$1" in
boot)
    [ -n "$2" ] || die "no UUID"
    if [ "$(pkg_state)" = missing ]; then
        echo "$KB" > $PKG_MISSING
        die "the USB storage package is not installed for this system (build $KB)"
    fi
    rm -f $PKG_MISSING
    host_mode || die "no USB host mode"
    if ! wait_uuid "$2" 6; then
        # a stick the kernel saw is only slow (a disk that spins up): no reset, 20 s in all
        more=14
        if ! stick_seen; then
            echo "usb_storage: no USB stick seen, starting the USB host controller again" >&2
            reset_host || die "no USB host mode"
            more=20
        fi
        wait_uuid "$2" $more || die "no stick with file system $2"
    fi
    mount -t ext4 -o noatime "$dev" /mnt || die "cannot mount $dev"
    if [ ! -d /mnt/data/upper ] || [ ! -d /mnt/data/work ] || [ ! -d /mnt/cache ]; then
        umount /mnt
        die "$dev holds no Hub data"
    fi
    ;;

scan)
    need_pkg
    echo host > /tmp/harmony_usb_port_mode   # init.sh: no USB device side from now on
    kill "$(cat /var/run/udhcpd.gadget0.pid 2>/dev/null)" "$(cat /var/run/usbhid.pid 2>/dev/null)" 2>/dev/null
    sh /usr/lib/kernel6/usb_gadget.sh down 2>/dev/null
    host_mode || die "no USB host mode"
    sleep 5   # the stick's disk shows up a few seconds after host mode
    # not with another device on the port: the Hub's network may run over it (USB Ethernet, Wi-Fi)
    if [ -z "$(sh "$0" devices)" ] && [ -z "$(usb_classes)" ] && [ ! -e /tmp/harmony_wifi_adapter ]; then
        reset_host || die "no USB host mode"
        sleep 5
    fi
    sh "$0" devices
    ;;

devices)
    for d in /sys/block/sd*; do
        [ -e "$d" ] || continue
        echo "/dev/${d##*/} $(( $(cat "$d/size") / 2 ))"
    done
    ;;

status)
    if [ -s $FLAG ] && grep -q ' /usb ' /proc/mounts; then
        echo mode=usb
        echo "uuid=$(cat $FLAG)"
        df -k /usb | awk 'NR == 2 { print "device=" $1; print "total_kb=" $2; print "free_kb=" $4 }'
    elif [ -s $FLAG ]; then
        echo mode=usb-missing
        echo "uuid=$(cat $FLAG)"
    else
        echo mode=flash
    fi
    echo "package=$(pkg_state)"
    ;;

setup)
    dev="$2"
    [ "$3" = --yes ] || die "setup erases $dev: run it with --yes"
    case "$dev" in /dev/sd[a-z] | /dev/sd[a-z][0-9]) ;; *) die "$dev is not a USB disk" ;; esac
    [ -b "$dev" ] || die "$dev not found"
    grep -q '^overlay / overlay' /proc/mounts && [ -d /overlay/upper ] ||
        die "only on a root file system boot from the flash"
    [ -s $FLAG ] && die "already set up (disable first)"
    need_pkg
    MKFS=$PKG/bin/mke2fs
    [ -x "$MKFS" ] || MKFS=$(command -v mkfs.ext4) || die "mkfs.ext4 missing"
    # the stick may be mounted (USB Storage card): it goes
    for m in $(grep "^${dev%[0-9]}" /proc/mounts | cut -d' ' -f2); do umount "$m" || die "$m busy"; done
    used=$(du -sk /overlay/upper /cache | awk '{ s += $1 } END { print s }')
    size=$(( $(cat /sys/block/$(basename "${dev%[0-9]}")/size) / 2 ))
    [ "$size" -gt $((used * 2 + 65536)) ] || die "$dev is too small ($size KB, data and cache use $used KB)"

    # after the services stop, every failure starts them again: the web UI shows the error
    fail() {
        grep -q ' /tmp/usbsetup ' /proc/mounts && umount /tmp/usbsetup
        rm -f /tmp/harmony_stop $FLAG.new
        /data/harmony/init.sh restart >/dev/null 2>&1 &
        die "$*"
    }
    echo "usb_storage: stopping the Hub services"
    touch /tmp/harmony_stop
    killall -15 hub_rf hub_btstack hub_daemon 2>/dev/null
    sleep 2
    killall -9 hub_rf hub_btstack hub_daemon 2>/dev/null

    echo "usb_storage: formatting $dev (ext4)"
    "$MKFS" -F -q -t ext4 -L harmonyhub -m 0 "$dev" || fail "mke2fs failed"
    uuid=$(blkid "$dev" | sed -n 's/.* UUID="\([^"]*\)".*/\1/p')
    [ -n "$uuid" ] || fail "no UUID on $dev"
    mkdir -p /tmp/usbsetup
    mount -t ext4 -o noatime "$dev" /tmp/usbsetup || fail "cannot mount $dev"
    mkdir -p /tmp/usbsetup/data/upper /tmp/usbsetup/data/work /tmp/usbsetup/cache
    echo "usb_storage: copying data and cache"
    # overlayfs xattrs (opaque directories) are not copied by BusyBox cp; whiteouts are
    if ! cp -a /overlay/upper/. /tmp/usbsetup/data/upper/ || ! cp -a /cache/. /tmp/usbsetup/cache/; then
        fail "copy failed: the Hub keeps the flash"
    fi
    rm -rf /tmp/usbsetup/cache/kernel6   # the flash's, bound over it at boot
    mkdir /tmp/usbsetup/cache/kernel6
    sync
    umount /tmp/usbsetup || fail "cannot unmount $dev"
    rm -f $MISSING
    echo "$uuid" > $FLAG.new && mv -f $FLAG.new $FLAG || fail "cannot write $FLAG"
    sync
    echo "usb_storage: $dev ($uuid) holds data and cache from the next boot: rebooting"
    killall -9 hub_rf hub_btstack 2>/dev/null
    sleep 1
    echo b > /proc/sysrq-trigger
    ;;

disable)
    [ -s $FLAG ] || die "not set up"
    rm -f $FLAG $MISSING $PKG_MISSING
    if [ -f /cache/kernel6/kpkg-wanted ]; then
        grep -vx usb-storage /cache/kernel6/kpkg-wanted > /cache/kernel6/kpkg-wanted.new 2>/dev/null
        if [ -s /cache/kernel6/kpkg-wanted.new ]; then
            mv -f /cache/kernel6/kpkg-wanted.new /cache/kernel6/kpkg-wanted
        else
            rm -f /cache/kernel6/kpkg-wanted.new /cache/kernel6/kpkg-wanted
        fi
    fi
    sync
    echo "usb_storage: the flash holds data and cache from the next boot (as at the set-up)"
    ;;

*)
    sed -n '8,16p' "$0" >&2
    exit 2
    ;;
esac
