#!/bin/bash
# Build a modern (kernel.org LTS) kernel for the Harmony screen remotes (Elite/Ultimate/Touch,
# TI DA850 "Juniper"). Run in WSL/Linux.
#
# Output in $OUT_DIR (default build/output/kernel6_remote):
#   harmony-remote.uImage            kernel + appended DTB, no initramfs (size check against
#                                    the stock UBI "kernel" volume, 2158592 bytes)
#   harmony-remote-initramfs.uImage  same kernel with a BusyBox shell in RAM, for a serial test
#                                    boot from U-Boot (tools/uboot_loady_boot.py: loady to
#                                    0xc0700000, bootm). Built only when BUSYBOX is set.
#   modules.tar.gz, config, System.map, Module.symvers
#   kernel6-remote-modules.tgz      the modules the remote gets (build/kernel6_remote/modules.list
#                                    and what those need), own modules.dep
#
#   KERNEL_TARBALL  kernel.org linux-$KVER.tar.xz (default ~/kbuild6/linux-$KVER.tar.xz)
#   BUSYBOX         static ARM BusyBox (build/build_busybox.sh arm: remote/bin/busybox)
#   HOST_TOOLS      optional prefix with flex, bison, m4 and mkimage (usr/bin, usr/share/bison)
#   HOST_DEPMOD     depmod of the build host (default /sbin/depmod, from kmod)
#
# Host needs: arm-linux-gnueabi-gcc (gcc-arm-linux-gnueabi), flex, bison, bc, xz, mkimage.
set -euo pipefail

KVER="${KVER:-6.18.65}"
KSHA256="c92606f956f09dc50b5a0e2af9e86763fce27ada1647de97f8d1ac8cfc95801d"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
SRC="$REPO_ROOT/build/kernel6_remote"
KERNEL_TARBALL="${KERNEL_TARBALL:-$HOME/kbuild6/linux-$KVER.tar.xz}"
BUSYBOX="${BUSYBOX:-}"
OUT_DIR="${OUT_DIR:-$REPO_ROOT/build/output/kernel6_remote}"
WORK="${WORK:-$HOME/kbuild6r/work}"
DTS=da850-logitech-juniper
DTS_DIR=arch/arm/boot/dts/ti/davinci
LOADADDR=0xc0008000
KERNEL_VOL_SIZE=2158592  # stock UBI volume "kernel": 17 LEBs of 126976 bytes

if [ -n "${HOST_TOOLS:-}" ]; then
    export PATH="$HOST_TOOLS/usr/bin:$PATH"
    export BISON_PKGDATADIR="$HOST_TOOLS/usr/share/bison" M4="$HOST_TOOLS/usr/bin/m4"
fi
for t in arm-linux-gnueabi-gcc flex bison bc xz mkimage; do
    command -v "$t" >/dev/null || { echo "Error: $t not found" >&2; exit 1; }
done
for f in "$KERNEL_TARBALL" ${BUSYBOX:+"$BUSYBOX"}; do
    [ -e "$f" ] || { echo "Error: $f not found" >&2; exit 1; }
done
[ "$KVER" != 6.18.65 ] || echo "$KSHA256  $KERNEL_TARBALL" | sha256sum -c --quiet - \
    || { echo "Error: $KERNEL_TARBALL is not the expected file" >&2; exit 1; }

# Reproducible images, as build/build_kernel6.sh and build_rootfs6.sh: every time stamp is
# SOURCE_DATE_EPOCH (the caller may set it), else the time of the last commit that changed the
# remote system's sources. A rebuild of the same sources is then the same image, and
# tools/install_remote_kernel6.py skips what is already on the remote.
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH="$(git -C "$REPO_ROOT" log -1 --format=%ct -- build/kernel6_remote build/kernel6/drivers         build/build_kernel6_remote.sh build/build_rootfs6_remote.sh remote/boot-logo 2>/dev/null || true)"
    if [ -z "$SOURCE_DATE_EPOCH" ]; then
        SOURCE_DATE_EPOCH="$(date +%s)"
        echo "[!] git gave no commit time: the image time stamps are the build time" >&2
    fi
fi
export SOURCE_DATE_EPOCH
# the kernel's build stamp (uname -v) and the uImage header (mkimage reads SOURCE_DATE_EPOCH)
export KBUILD_BUILD_TIMESTAMP="$(LC_ALL=C date -u -d "@$SOURCE_DATE_EPOCH")"
export KBUILD_BUILD_USER=harmony KBUILD_BUILD_HOST=harmony-ng KBUILD_BUILD_VERSION=1

MAKE=(make -j"$(nproc)" ARCH=arm CROSS_COMPILE=arm-linux-gnueabi-)

echo "=== Unpacking linux-$KVER to $WORK ==="
rm -rf "$WORK"
mkdir -p "$WORK" "$OUT_DIR"
tar -xJf "$KERNEL_TARBALL" -C "$WORK" --strip-components=1
cd "$WORK"
for p in "$SRC"/patches/*.patch; do
    [ -e "$p" ] || continue
    tr -d '\r' < "$p" | patch -p1 --forward --quiet || { echo "Error: $p does not apply" >&2; exit 1; }
done
tr -d '\r' < "$SRC/$DTS.dts" > "$DTS_DIR/$DTS.dts"  # a Windows checkout has CRLF
echo "dtb-\$(CONFIG_ARCH_DAVINCI) += $DTS.dtb" >> "$DTS_DIR/Makefile"

echo "=== Configuring (davinci_all_defconfig + harmony_remote.config) ==="
tr -d '\r' < "$SRC/harmony_remote.config" > harmony_remote.config
# CONFIG_UNUSED_KSYMS_WHITELIST of the fragment, relative to the kernel source
tr -d '\r' < "$SRC/ksyms_whitelist" > harmony_ksyms_whitelist
"${MAKE[@]}" davinci_all_defconfig > /dev/null
scripts/kconfig/merge_config.sh -m .config harmony_remote.config > merge.log
"${MAKE[@]}" olddefconfig > /dev/null
# every option of the fragment must survive olddefconfig (a typo or a missing dependency drops it)
missing=0
while IFS= read -r line; do
    case "$line" in
        CONFIG_*=*) grep -qxF "$line" .config || { echo "Error: $line not in .config" >&2; missing=1; } ;;
        "# CONFIG_"*" is not set") opt="${line#\# }"; opt="${opt%% *}"
            if grep -q "^$opt=" .config; then echo "Error: $opt is still on" >&2; missing=1; fi ;;
    esac
done < harmony_remote.config
[ "$missing" = 0 ] || exit 1

# zImage + DTB in a uImage (no U-Boot compression: the zImage unpacks itself)
make_uimage() {  # $1 output, $2 name
    cat arch/arm/boot/zImage "$DTS_DIR/$DTS.dtb" > zImage-dtb
    mkimage -A arm -O linux -T kernel -C none -a "$LOADADDR" -e "$LOADADDR" -n "$2" \
        -d zImage-dtb "$1" > /dev/null
}

echo "=== Building kernel, modules, DTB ==="
"${MAKE[@]}" zImage modules dtbs > build.log 2>&1 || { grep -n -m 20 -i "error" build.log >&2; exit 1; }
cp .config "$OUT_DIR/config"
cp System.map "$OUT_DIR/System.map"
cp Module.symvers "$OUT_DIR/Module.symvers"  # the exports, for build/check_fallback_modules.py
rm -rf modroot
rm -rf harmony_drivers && mkdir harmony_drivers
for f in "$SRC"/drivers/*.c "$SRC"/drivers/Makefile "$REPO_ROOT/build/kernel6/drivers/harmony_cc2544.c"; do
    tr -d '\r' < "$f" > "harmony_drivers/${f##*/}"
done
"${MAKE[@]}" M="$WORK/harmony_drivers" modules > build-drivers.log 2>&1 || {
    grep -n -m 20 -i "error\|warning" build-drivers.log >&2
    ! grep -q 'undefined!' build-drivers.log ||
        echo "A driver uses a kernel symbol not in build/kernel6_remote/ksyms_whitelist: add it there" >&2
    exit 1
}
! grep -n -i "warning" build-drivers.log >&2 || { echo "Error: driver warnings" >&2; exit 1; }
"${MAKE[@]}" INSTALL_MOD_PATH="$WORK/modroot" INSTALL_MOD_STRIP=1 DEPMOD=true modules_install > /dev/null
"${MAKE[@]}" M="$WORK/harmony_drivers" INSTALL_MOD_PATH="$WORK/modroot" INSTALL_MOD_STRIP=1 DEPMOD=true modules_install > /dev/null
KREL="$(cat include/config/kernel.release)"
"${HOST_DEPMOD:-/sbin/depmod}" -b "$WORK/modroot" "$KREL"
tar -czf "$OUT_DIR/modules.tar.gz" -C modroot lib

# the remote's subset (modules.list and what those need), own modules.dep
rm -rf modset && mkdir -p "modset/lib/modules/$KREL"
(cd "modroot/lib/modules/$KREL" && \
    tr -d '\r' < "$SRC/modules.list" | grep -v '^#' | grep . | while read -r m; do
        [ -f "$m" ] || { echo "Error: $m not built" >&2; exit 1; }
        echo "$m"
        grep "^$m:" modules.dep | cut -d: -f2 | tr ' ' '\n' | grep . || true
    done | sort -u | while read -r m; do
        mkdir -p "$WORK/modset/lib/modules/$KREL/$(dirname "$m")" && cp "$m" "$WORK/modset/lib/modules/$KREL/$m"
    done)
cp "modroot/lib/modules/$KREL"/modules.builtin* "modset/lib/modules/$KREL/"
"${HOST_DEPMOD:-/sbin/depmod}" -b "$WORK/modset" "$KREL"
tar -czf "$OUT_DIR/kernel6-remote-modules.tgz" -C modset/lib/modules "$KREL"
echo "kernel6-remote-modules.tgz: $(find modset -name '*.ko' | wc -l) modules, $(du -sk modset | cut -f1) KB"

make_uimage "$OUT_DIR/harmony-remote.uImage" "Linux-$KVER-harmony"
size=$(stat -c %s "$OUT_DIR/harmony-remote.uImage")
echo "harmony-remote.uImage: $size bytes, $((KERNEL_VOL_SIZE - size)) of the $KERNEL_VOL_SIZE byte volume free"
[ "$size" -le "$KERNEL_VOL_SIZE" ] || { echo "Error: larger than the stock kernel volume" >&2; exit 1; }
[ -n "$BUSYBOX" ] || exit 0

echo "=== Building the initramfs test image ==="
{
    for d in /bin /dev /proc /sys /tmp /lib /lib/modules; do echo "dir $d 755 0 0"; done
    echo "nod /dev/console 600 0 0 c 5 1"
    echo "file /bin/busybox $BUSYBOX 755 0 0"
    echo "slink /bin/sh busybox 777 0 0"
    echo "file /init $WORK/initramfs-init 755 0 0"
    echo "file /bin/usb_gadget.sh $WORK/usb_gadget.sh 755 0 0"
    (cd modset && find lib -mindepth 2 -type d | sort | sed 's|^|dir /|; s|$| 755 0 0|')
    (cd modset && find lib -type f | sort | sed "s|.*|file /& $WORK/modset/& 644 0 0|")
} > initramfs.list
tr -d '\r' < "$SRC/initramfs_init" > initramfs-init
tr -d '\r' < "$SRC/usb_gadget.sh" > usb_gadget.sh
./scripts/config --set-str INITRAMFS_SOURCE "$WORK/initramfs.list" -e INITRAMFS_COMPRESSION_XZ
"${MAKE[@]}" olddefconfig > /dev/null
"${MAKE[@]}" zImage dtbs > build-initramfs.log 2>&1 || { grep -n -m 20 -i "error" build-initramfs.log >&2; exit 1; }
make_uimage "$OUT_DIR/harmony-remote-initramfs.uImage" "Linux-$KVER-harmony-initramfs"
echo "harmony-remote-initramfs.uImage: $(stat -c %s "$OUT_DIR/harmony-remote-initramfs.uImage") bytes (RAM boot only)"
