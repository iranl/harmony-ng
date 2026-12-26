#!/bin/sh
# /usb_root.sh <system>: the USB boot image's helper (build/build_kernel6.sh, harmony-hub-usb.uImage).
# init (build/kernel6/init.c) runs it with the image's static BusyBox when U-Boot-NG booted a
# system from a USB stick (kernel argument harmony.usb=<system>, U-Boot-NG's boot_usb).
#
# The stick (ext4, the whole disk or a partition; tools/install_usb_boot.py prepares it):
#   /harmony/boot.env             hng_system=<system>: the one U-Boot-NG boots
#   /harmony/<system>/uImage      this image (kernel, its drivers and this helper)
#   /harmony/<system>/rootfs.sqfs the root file system of the same kernel build
#   /harmony/<system>/rootfs.sqfs.new  an update: it replaces rootfs.sqfs at the next boot, under
#                                 the kernel of rootfs.sqfs.new.kernel (when there is one)
#   /harmony/<system>/data/       the overlay's writable layer (upper/, work/)
#   /harmony/<system>/cache/      /cache
#
# It loads the USB host and storage drivers, sets the port to host mode, finds the stick and
# mounts it on /usb, then the root file system on /rom (squashfs over a loop device). A factory
# reset empties data/ first, keeping the Bluetooth chip's PSKEY files: on the stick system,
# touch /cache/kernel6/factory-reset and restart (rc.sh does not set it on a stick boot: the
# software reset there is the flash system's). Exit 0: /usb and /rom are mounted. The flash is
# not touched.
#
#   usb_root.sh --reset <dir>   only the factory reset of the system in <dir>
#   usb_root.sh --new <dir>     only the new root file system of the system in <dir> put in place
#                               (both: tests/test_usb_root_reset.py)
SYS="$1"
R=/sys/bus/platform/devices/1b000000.usb/ci_hdrc.0/role

say() { echo "usb_root: $*" > /dev/kmsg 2>/dev/null; echo "usb_root: $*"; }
die() { say "$*"; exit 1; }

# The factory reset of the system in $1 (its cache/kernel6/factory-reset): data/ emptied but for
# the PSKEY files, which no image has. Again after a cut, at any point: pskeys-keep holds them
# while data/ goes, and is replaced only by a firmware/ folder that is there; the flag goes last.
factory_reset() {
    [ -f "$1/cache/kernel6/factory-reset" ] || return 0
    say "factory reset: emptying data/"
    if [ -d "$1/data/upper/kernel6/firmware" ]; then
        rm -rf "$1/pskeys-keep"
        mv "$1/data/upper/kernel6/firmware" "$1/pskeys-keep" || die "factory reset: cannot keep the PSKEY files"
    fi
    rm -rf "$1/data"
    if [ -d "$1/pskeys-keep" ]; then
        mkdir -p "$1/data/upper/kernel6" && mv "$1/pskeys-keep" "$1/data/upper/kernel6/firmware" ||
            die "factory reset: cannot put the PSKEY files back"
    fi
    sync
    rm -f "$1/cache/kernel6/factory-reset"
    sync
}

# The new root file system of the system in $1 (an update: update.sh kernel6_stick, usb_boot.sh
# update), in place of rootfs.sqfs. With its kernel tag (rootfs.sqfs.new.kernel: the data CRC of
# the uImage header it goes with), only under that kernel, as init.c does for the flash: an update
# cut between its two renames left the old kernel, and the new root is dropped.
new_root() {
    [ -f "$1/rootfs.sqfs.new" ] || { rm -f "$1/rootfs.sqfs.new.kernel"; return 0; }
    if [ -f "$1/rootfs.sqfs.new.kernel" ]; then
        tag=$(head -c 8 "$1/rootfs.sqfs.new.kernel")
        have=$(od -An -tx1 -j24 -N4 "$1/uImage" 2>/dev/null | tr -d ' \n')
        # also a tag file a power cut left empty or short: it names no kernel
        if [ ${#tag} != 8 ] || [ "$tag" != "$have" ]; then
            say "the new root file system is not of the kernel $1/uImage: dropped"
            rm -f "$1/rootfs.sqfs.new" "$1/rootfs.sqfs.new.kernel"
            sync
            return 0
        fi
    fi
    mv -f "$1/rootfs.sqfs.new" "$1/rootfs.sqfs" && say "the new root file system is in place"
    rm -f "$1/rootfs.sqfs.new.kernel"
    sync
}

case "$1" in
--reset) factory_reset "$2"; exit ;;
--new) new_root "$2"; exit ;;
esac
export PATH=/bin:/sbin
/bin/busybox --install -s /bin
echo /sbin/modprobe > /proc/sys/kernel/modprobe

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
new_root "$S"
factory_reset "$S"
mkdir -p "$S/data/upper" "$S/data/work" "$S/cache/kernel6"
mount -t squashfs -o loop,ro "$S/rootfs.sqfs" /rom || { umount /usb; die "cannot mount $S/rootfs.sqfs"; }
exit 0
