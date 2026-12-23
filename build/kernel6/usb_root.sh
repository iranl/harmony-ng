#!/bin/sh
# /usb_root.sh <system>: the USB boot image's helper (build/build_kernel6.sh, harmony-hub-usb.uImage).
# init (build/kernel6/init.c) runs it with the image's static BusyBox when U-Boot-NG booted a
# system from a USB stick (kernel argument harmony.usb=<system>, U-Boot-NG's boot_usb).
#
# The stick (ext4, the whole disk or a partition; tools/install_usb_boot.py prepares it):
#   /harmony/boot.env             hng_system=<system>: the one U-Boot-NG boots
#   /harmony/<system>/uImage      this image (kernel, its drivers and this helper)
#   /harmony/<system>/rootfs.sqfs the root file system of the same kernel build
#   /harmony/<system>/rootfs.sqfs.new  an update: it replaces rootfs.sqfs at the next boot
#   /harmony/<system>/data/       the overlay's writable layer (upper/, work/)
#   /harmony/<system>/cache/      /cache
#
# It loads the USB host and storage drivers, sets the port to host mode, finds the stick and
# mounts it on /usb, then the root file system on /rom (squashfs over a loop device). A factory
# reset (cache/kernel6/factory-reset, set by rc.sh) empties data/ first, keeping the Bluetooth
# chip's PSKEY files. Exit 0: /usb and /rom are mounted. The flash is not touched.
SYS="$1"
R=/sys/bus/platform/devices/1b000000.usb/ci_hdrc.0/role
export PATH=/bin:/sbin
/bin/busybox --install -s /bin
echo /sbin/modprobe > /proc/sys/kernel/modprobe

say() { echo "usb_root: $*" > /dev/kmsg; echo "usb_root: $*"; }
die() { say "$*"; exit 1; }

case "$SYS" in "" | *[!A-Za-z0-9._-]*) die "bad system name '$SYS'" ;; esac
for m in phy-ath79-usb ci_hdrc_usb2 usb-storage sd_mod ext4 loop; do
    modprobe "$m" || say "$m did not load"
done
n=0
while [ ! -e $R ] && [ $n -lt 50 ]; do sleep 0.1; n=$((n + 1)); done
[ "$(cat $R 2>/dev/null)" = host ] || echo host > $R || die "no USB host mode"

# the stick: the first ext4 file system (whole disk, then partitions) that holds the system;
# up to 20 s (a stick shows up a few seconds after host mode)
mkdir -p /usb /rom
found=
n=0
while [ -z "$found" ] && [ $n -lt 40 ]; do
    for dev in /dev/sd[a-z] /dev/sd[a-z][1-9]; do
        [ -b "$dev" ] || continue
        mount -t ext4 -o noatime "$dev" /usb 2>/dev/null || continue
        if [ -f "/usb/harmony/$SYS/rootfs.sqfs" ] || [ -f "/usb/harmony/$SYS/rootfs.sqfs.new" ]; then
            found=$dev
            break
        fi
        umount /usb
    done
    [ -n "$found" ] && break
    sleep 0.5
    n=$((n + 1))
done
[ -n "$found" ] || die "no USB stick with /harmony/$SYS"
say "$SYS on $found"

S=/usb/harmony/$SYS
if [ -f "$S/rootfs.sqfs.new" ]; then
    mv -f "$S/rootfs.sqfs.new" "$S/rootfs.sqfs" && say "the new root file system is in place"
    sync
fi
if [ -f "$S/cache/kernel6/factory-reset" ]; then
    say "factory reset: emptying data/"
    rm -rf "$S/pskeys-keep"
    [ -d "$S/data/upper/kernel6/firmware" ] && mv "$S/data/upper/kernel6/firmware" "$S/pskeys-keep"
    rm -rf "$S/data"
    rm -f "$S/cache/kernel6/factory-reset"
    if [ -d "$S/pskeys-keep" ]; then
        mkdir -p "$S/data/upper/kernel6"
        mv "$S/pskeys-keep" "$S/data/upper/kernel6/firmware"
    fi
    sync
fi
mkdir -p "$S/data/upper" "$S/data/work" "$S/cache/kernel6"
mount -t squashfs -o loop,ro "$S/rootfs.sqfs" /rom || { umount /usb; die "cannot mount $S/rootfs.sqfs"; }
exit 0
