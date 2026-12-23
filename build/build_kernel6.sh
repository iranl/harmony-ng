#!/bin/bash
# Build a modern (kernel.org LTS) kernel for the Harmony Hub (AR9330). Run in WSL/Linux.
#
# Output in $OUT_DIR (default build/output/kernel6):
#   harmony-hub-flash.uImage      kernel + DTB + build/kernel6/init.c as /init, for the stock
#                                 kernel+kernel2 partitions (0x10000-0x1F0000, 1.875 MB; the
#                                 build fails when it does not fit). Written by
#                                 hub_util flash-image; init then runs /cache/kernel6/rc.sh.
#   harmony-hub-initramfs.uImage  same kernel with a BusyBox shell in RAM, for a serial test
#                                 boot from U-Boot (loady/loadb to 0x81000000, bootm 0x81000000).
#   harmony-hub-recovery.uImage   same kernel with Dropbear SSH + USB NCM gadget in RAM, for
#                                 serial recovery (requires BUSYBOX; uses RECOVERY_DROPBEAR).
#   harmony-hub-usb.uImage        same kernel booted from a USB stick by U-Boot-NG (harmony.usb=):
#                                 init.c, BusyBox, the USB host and storage drivers and
#                                 build/kernel6/usb_root.sh in RAM (requires BUSYBOX;
#                                 tools/install_usb_boot.py puts it on the stick)
#   modules.tar.gz, config, System.map, Module.symvers
#   kernel6-modules.tgz           the modules of the Hub's root file system (build/kernel6/modules.list
#                                 + needs), with one modules.dep for them and the packages' modules
#                                 (build/build_rootfs6.sh)
#   kpkg/<name>-modules.tgz       the modules of each kernel module package (build/kernel6/packages.list
#                                 + needs the root file system lacks), modules/<path> (build_rootfs6.sh
#                                 makes the packages; docs/KERNEL_PACKAGES.md)
#   kpkg/index                    "<package> <module path>" for every packaged module
#   kbuild-id                     this kernel build (16 hex digits of the SHA-256 of its vmlinux.bin): a
#                                 package fits only the kernel build it came from
#
#   KERNEL_TARBALL  kernel.org linux-$KVER.tar.xz (default ~/kbuild6/linux-$KVER.tar.xz)
#   INITRAMFS_MODULES=1  put every module in the initramfs image too (about 1 MB more: each
#                   1 MB costs about 9 minutes with tools/uboot_mm_load.py)
#   INIT_CC         C compiler for init.c (default: the uClibc toolchain in build/toolchains)
#   BUSYBOX         static MIPS BusyBox for the initramfs and recovery images (RAM boot over
#                   serial); without it those images are not built
#   RECOVERY_DROPBEAR  multi-call Dropbear binary for harmony-hub-recovery.uImage (default:
#                   tools/bin/dropbearmulti_mips)
#   HOST_TOOLS      optional prefix with flex, bison, m4 and mkimage (usr/bin, usr/share/bison)
#                   for a build host without them installed (apt-get download + dpkg -x)
#   HOST_DEPMOD     depmod of the build host (default /sbin/depmod, from kmod)
#
# Host needs: mips-linux-gnu-gcc (gcc-mips-linux-gnu), flex, bison, bc, xz, mkimage (u-boot-tools).
set -euo pipefail

KVER="${KVER:-6.18.65}"
KSHA256="c92606f956f09dc50b5a0e2af9e86763fce27ada1647de97f8d1ac8cfc95801d"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
SRC="$REPO_ROOT/build/kernel6"
KERNEL_TARBALL="${KERNEL_TARBALL:-$HOME/kbuild6/linux-$KVER.tar.xz}"
BUSYBOX="${BUSYBOX:-}"
[ -z "$BUSYBOX" ] || BUSYBOX="$(realpath "$BUSYBOX")"
RECOVERY_DROPBEAR="${RECOVERY_DROPBEAR:-$REPO_ROOT/tools/bin/dropbearmulti_mips}"
RECOVERY_DROPBEAR="$(realpath "$RECOVERY_DROPBEAR")"
OUT_DIR="${OUT_DIR:-$REPO_ROOT/build/output/kernel6}"
WORK="${WORK:-$HOME/kbuild6/work}"

# Reproducible images: every time stamp in them is SOURCE_DATE_EPOCH (the caller may set it),
# else the time of the last commit that changed the Hub system's sources. Two builds of the same
# sources in the same build folder (WORK, STAGE) are then the same bytes, and install_kernel6.py /
# deploy_hub.py (which compare the Hub's partitions with these images) write nothing when only the
# build time would differ. Not reached: the same bytes from another folder or compiler (the vDSO's
# debug information and the modules hold the folder; the kernel banner the compiler version), and
# for the root image another build day (payload/bin/hub_util holds its build day,
# build/compile_all.sh HUB_BUILD_DATE_UTC).
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH="$(git -C "$REPO_ROOT" log -1 --format=%ct -- build/kernel6 build/build_kernel6.sh \
        build/build_rootfs6.sh 2>/dev/null || true)"
    if [ -z "$SOURCE_DATE_EPOCH" ]; then
        SOURCE_DATE_EPOCH="$(date +%s)"
        echo "[!] git gave no commit time: the image time stamps are the build time" >&2
    fi
    [ "$(git -C "$REPO_ROOT" rev-parse --is-shallow-repository 2>/dev/null)" != true ] ||
        echo "[!] Shallow clone: the image time stamps are HEAD's, not the sources' last change" >&2
fi
export SOURCE_DATE_EPOCH
# the kernel's own build stamp (uname -v, the initramfs file times) and the uImage header
# (mkimage reads SOURCE_DATE_EPOCH); user and host are fixed, the date in the C locale (as the
# kernel's own default, init/Makefile) so the builder's locale does not change it
export KBUILD_BUILD_TIMESTAMP="$(LC_ALL=C date -u -d "@$SOURCE_DATE_EPOCH")"
export KBUILD_BUILD_USER=harmony KBUILD_BUILD_HOST=harmony-ng KBUILD_BUILD_VERSION=1
DTS=ar9330_logitech_harmony-hub
LOADADDR=0x80060000
SLOT_SIZE=$((0x1E0000))  # stock kernel + kernel2
if [ -z "${INIT_CC:-}" ]; then
    # the toolchain of the release (no fallback: CI and the release build the same init)
    t="$REPO_ROOT/build/toolchains/mips32--uclibc--stable-2026.08-1"
    [ -x "$t/bin/mips-buildroot-linux-uclibc-gcc" ] && INIT_CC="$t/bin/mips-buildroot-linux-uclibc-gcc"
fi
: "${INIT_CC:?No mips32--uclibc--stable-2026.08-1 toolchain in build/toolchains for the static init}"

if [ -n "${HOST_TOOLS:-}" ]; then
    export PATH="$HOST_TOOLS/usr/bin:$PATH"
    export BISON_PKGDATADIR="$HOST_TOOLS/usr/share/bison" M4="$HOST_TOOLS/usr/bin/m4"
fi
for t in mips-linux-gnu-gcc flex bison bc xz mkimage; do
    command -v "$t" >/dev/null || { echo "Error: $t not found" >&2; exit 1; }
done
for f in "$KERNEL_TARBALL" ${BUSYBOX:+"$BUSYBOX"} "$INIT_CC"; do
    [ -e "$f" ] || { echo "Error: $f not found" >&2; exit 1; }
done
[ "$KVER" != 6.18.65 ] || echo "$KSHA256  $KERNEL_TARBALL" | sha256sum -c --quiet - \
    || { echo "Error: $KERNEL_TARBALL is not the expected file" >&2; exit 1; }

MAKE=(make -j"$(nproc)" ARCH=mips CROSS_COMPILE=mips-linux-gnu-)

echo "=== Unpacking linux-$KVER to $WORK ==="
rm -rf "$WORK"
mkdir -p "$WORK" "$OUT_DIR"
tar -xJf "$KERNEL_TARBALL" -C "$WORK" --strip-components=1
cd "$WORK"
for p in "$SRC"/patches/*.patch; do
    tr -d '\r' < "$p" | patch -p1 --forward --quiet || { echo "Error: $p does not apply" >&2; exit 1; }
done
tr -d '\r' < "$SRC/$DTS.dts" > "arch/mips/boot/dts/qca/$DTS.dts"  # a Windows checkout has CRLF
echo "dtb-\$(CONFIG_ATH79) += $DTS.dtb" >> arch/mips/boot/dts/qca/Makefile

echo "=== Configuring (ath79_defconfig + harmony_hub.config) ==="
tr -d '\r' < "$SRC/harmony_hub.config" > harmony_hub.config
# CONFIG_UNUSED_KSYMS_WHITELIST of the fragment, relative to the kernel source
tr -d '\r' < "$SRC/ksyms_whitelist" > harmony_ksyms_whitelist
"${MAKE[@]}" ath79_defconfig > /dev/null
scripts/kconfig/merge_config.sh -m .config harmony_hub.config > merge.log
"${MAKE[@]}" olddefconfig > /dev/null
# every option of the fragment must survive olddefconfig (a typo or a missing dependency drops it)
missing=0
while IFS= read -r line; do
    case "$line" in
        CONFIG_*=*) grep -qxF "$line" .config || { echo "Error: $line not in .config" >&2; missing=1; } ;;
        "# CONFIG_"*" is not set") opt="${line#\# }"; opt="${opt%% *}"
            if grep -q "^$opt=" .config; then echo "Error: $opt is still on" >&2; missing=1; fi ;;
    esac
done < harmony_hub.config
[ "$missing" = 0 ] || exit 1

# vmlinux.bin + DTB, LZMA with the stock image's header layout (8 MB dictionary, known size: the
# Atheros U-Boot 1.1.4 decoder reads the size from the header), then a uImage. lc=1,lp=2,pb=2
# (props 0x6d; stock and xz's default 0x5d is lc=3,lp=0) fit MIPS code, 4-byte instructions:
# about 19 KB smaller, the same decoder memory (lc + lp = 3), as OpenWrt's ath79 images.
make_uimage() {  # $1 output, $2 name
    cat arch/mips/boot/vmlinux.bin "arch/mips/boot/dts/qca/$DTS.dtb" > kernel-dtb.bin
    xz --format=lzma --lzma1=preset=9e,dict=8MiB,lc=1,lp=2,pb=2 -c kernel-dtb.bin > kernel-dtb.lzma
    python3 - kernel-dtb.bin kernel-dtb.lzma <<'EOF'
import os, struct, sys
size = os.path.getsize(sys.argv[1])
with open(sys.argv[2], 'r+b') as f:
    f.seek(5)
    f.write(struct.pack('<Q', size))
EOF
    local entry
    entry="0x$(awk '$3 == "kernel_entry" { print $1 }' System.map)"
    mkimage -A mips -O linux -T kernel -C lzma -a "$LOADADDR" -e "$entry" -n "$2" \
        -d kernel-dtb.lzma "$1" > /dev/null
}

echo "=== Building kernel, modules, DTB ==="
"${MAKE[@]}" vmlinux.bin modules dtbs > build.log 2>&1 || { grep -n -m 20 -i "error" build.log >&2; exit 1; }
cp .config "$OUT_DIR/config"
cp System.map "$OUT_DIR/System.map"
cp Module.symvers "$OUT_DIR/Module.symvers"  # the exports, for build/check_fallback_modules.py
rm -rf modroot
rm -rf harmony_drivers && mkdir harmony_drivers
for f in "$SRC"/drivers/*.c "$SRC"/drivers/Makefile; do tr -d '\r' < "$f" > "harmony_drivers/${f##*/}"; done
"${MAKE[@]}" M="$WORK/harmony_drivers" modules > build-drivers.log 2>&1 || {
    grep -n -m 20 -i "error\|warning" build-drivers.log >&2
    ! grep -q 'undefined!' build-drivers.log ||
        echo "A driver uses a kernel symbol not in build/kernel6/ksyms_whitelist: add it there" >&2
    exit 1
}
"${MAKE[@]}" INSTALL_MOD_PATH="$WORK/modroot" INSTALL_MOD_STRIP=1 DEPMOD=true modules_install > /dev/null
"${MAKE[@]}" M="$WORK/harmony_drivers" INSTALL_MOD_PATH="$WORK/modroot" INSTALL_MOD_STRIP=1 DEPMOD=true modules_install > /dev/null
"${HOST_DEPMOD:-/sbin/depmod}" -b "$WORK/modroot" "$(cat include/config/kernel.release)"
tar -czf "$OUT_DIR/modules.tar.gz" -C modroot lib

# The Hub's modules: build/kernel6/modules.list (root file system) and build/kernel6/packages.list
# (kernel module packages), each with what it needs. One modules.dep and modules.alias for all of
# them in the root file system: modprobe.sh finds a packaged module in its installed package
# (docs/KERNEL_PACKAGES.md), rc.sh the USB Wi-Fi driver of an adapter by its alias. A module the
# root file system's modules need stays there; so does one that two packages need.
KREL_SET="$(cat include/config/kernel.release)"
# the kernel build a package fits: no MODVERSIONS, and the exported symbols depend on the modules
# built with it (TRIM_UNUSED_KSYMS): a package only loads into the kernel of its own build
sha256sum arch/mips/boot/vmlinux.bin | cut -c1-16 > "$OUT_DIR/kbuild-id"
rm -rf modset modset-root "$OUT_DIR/kpkg" && mkdir -p "modset/$KREL_SET" "$OUT_DIR/kpkg"
python3 - "$SRC/modules.list" "$SRC/packages.list" "modroot/lib/modules/$KREL_SET/modules.dep" > modset.owners <<'EOF'
import sys
def entries(path):
    with open(path, newline="") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if line:
                yield line.split()
dep = {}
with open(sys.argv[3]) as f:
    for line in f:
        mod, _, needs = line.partition(":")
        dep[mod.strip()] = needs.split()
def closure(mods):
    out = set()
    for m in mods:
        if m not in dep:
            sys.exit(f"Error: {m} not built")
        out.add(m)
        out.update(dep[m])   # modules.dep lists every need, also the needs' needs
    return out
base = closure(e[0] for e in entries(sys.argv[1]))
pkgs = {}
for e in entries(sys.argv[2]):
    if len(e) != 2:
        sys.exit(f"Error: packages.list: '{' '.join(e)}' is not '<package> <module>'")
    pkgs.setdefault(e[0], []).append(e[1])
owner = {m: "-" for m in base}
for name in sorted(pkgs):
    for m in sorted(closure(pkgs[name]) - base):
        if owner.get(m, name) != name:
            print(f"[!] {m}: needed by packages {owner[m]} and {name}, kept in the root file system", file=sys.stderr)
            owner[m] = "-"
        elif m not in owner:
            owner[m] = name
for m in sorted(owner):
    print(owner[m], m)
EOF
while read -r owner m; do
    mkdir -p "modset/$KREL_SET/$(dirname "$m")" && cp "modroot/lib/modules/$KREL_SET/$m" "modset/$KREL_SET/$m"
done < modset.owners
cp "modroot/lib/modules/$KREL_SET"/modules.builtin* "modset/$KREL_SET/"
mkdir -p modset-root/lib/modules && cp -a "modset/$KREL_SET" modset-root/lib/modules/
"${HOST_DEPMOD:-/sbin/depmod}" -b "$WORK/modset-root" "$KREL_SET"
# the packaged modules out of the root file system's tree, into their packages
awk '$1 != "-"' modset.owners > "$OUT_DIR/kpkg/index"
for name in $(cut -d' ' -f1 "$OUT_DIR/kpkg/index" | sort -u); do
    rm -rf "kpkg-$name" && mkdir -p "kpkg-$name/modules"
    awk -v n="$name" '$1 == n { print $2 }' "$OUT_DIR/kpkg/index" | while read -r m; do
        mkdir -p "kpkg-$name/modules/$(dirname "$m")"
        mv "modset-root/lib/modules/$KREL_SET/$m" "kpkg-$name/modules/$m"
    done
    tar -czf "$OUT_DIR/kpkg/$name-modules.tgz" -C "kpkg-$name" modules
    echo "kpkg/$name-modules.tgz: $(find "kpkg-$name" -name '*.ko' | wc -l) modules, $(du -sk "kpkg-$name" | cut -f1) KB"
done
find modset-root -type d -empty -delete
tar -czf "$OUT_DIR/kernel6-modules.tgz" -C modset-root/lib/modules "$KREL_SET"
echo "kernel6-modules.tgz: $(find modset-root -name '*.ko' | wc -l) modules, $(du -sk modset-root | cut -f1) KB"

# $1 initramfs list, $2 output, $3 image name, $4 initramfs compression (default XZ; NONE for
# the flash image, which make_uimage compresses as a whole: XZ inside LZMA is about 5 KB more)
build_with_initramfs() {
    ./scripts/config --set-str INITRAMFS_SOURCE "$1" -d INITRAMFS_COMPRESSION_XZ \
        -d INITRAMFS_COMPRESSION_NONE -e "INITRAMFS_COMPRESSION_${4:-XZ}"
    "${MAKE[@]}" olddefconfig > /dev/null
    "${MAKE[@]}" vmlinux.bin > build-initramfs.log 2>&1 || { grep -n -m 20 -i "error" build-initramfs.log >&2; exit 1; }
    make_uimage "$2" "$3"
}

echo "=== Building the flash image ==="
"$INIT_CC" -Os -static -Wall -Wextra -I"$REPO_ROOT/payload/source" -o flash-init "$SRC/init.c" \
    "$REPO_ROOT/payload/source/flash_image.c"
"${INIT_CC%gcc}strip" flash-init
{
    for d in /dev /proc /sys /tmp /cache /mnt /mnt/data; do echo "dir $d 755 0 0"; done
    echo "nod /dev/console 600 0 0 c 5 1"
    echo "file /init $WORK/flash-init 755 0 0"
} > flash.list
# " mtdparts" ends the name of a kernel that takes U-Boot-NG's mtdparts= (UBOOTNG_KERNEL_MARK of
# payload/source/ubootng.h): hub_util flash-image writes no other one while U-Boot-NG is installed
build_with_initramfs "$WORK/flash.list" "$OUT_DIR/harmony-hub-flash.uImage" "Linux-$KVER-harmony mtdparts" NONE
size=$(stat -c %s "$OUT_DIR/harmony-hub-flash.uImage")
if [ "$size" -gt "$SLOT_SIZE" ]; then
    echo "Error: harmony-hub-flash.uImage is $size bytes, the slot holds $SLOT_SIZE" >&2
    exit 1
fi
# U-Boot-NG: ubootng-install and the stock system under U-Boot-NG keep the kernel between 0x70000
# and the stock root at 0x1f0000 (UBOOTNG_KERNEL_MAX of payload/source/ubootng.h)
UBOOTNG_KERNEL_MAX=$((0x1f0000 - 0x70000))
if [ "$size" -gt "$UBOOTNG_KERNEL_MAX" ]; then
    echo "Error: harmony-hub-flash.uImage is $size bytes, over $UBOOTNG_KERNEL_MAX: U-Boot-NG could not be installed" >&2
    exit 1
fi

echo "=== Result ==="
echo "harmony-hub-flash.uImage: $size bytes, $((SLOT_SIZE - size)) of the $SLOT_SIZE byte slot free"
[ -n "$BUSYBOX" ] || exit 0

echo "=== Building the initramfs test image ==="
KREL="$(cat include/config/kernel.release)"
{
    for d in /bin /dev /proc /sys /tmp /lib /lib/modules; do echo "dir $d 755 0 0"; done
    echo "nod /dev/console 600 0 0 c 5 1"
    echo "file /bin/busybox $BUSYBOX 755 0 0"
    echo "slink /bin/sh busybox 777 0 0"
    echo "file /init $WORK/initramfs-init 755 0 0"
    if [ "${INITRAMFS_MODULES:-0}" = 1 ]; then
        (cd modroot && find "lib/modules/$KREL" -type d | sort | sed 's|^|dir /|; s|$| 755 0 0|')
        (cd modroot && find "lib/modules/$KREL" -type f | sort | sed "s|.*|file /& $WORK/modroot/& 644 0 0|")
    fi
} > initramfs.list
tr -d '\r' < "$SRC/initramfs_init" > initramfs-init
build_with_initramfs "$WORK/initramfs.list" "$OUT_DIR/harmony-hub-initramfs.uImage" "Linux-$KVER-harmony-initramfs"

echo "harmony-hub-initramfs.uImage: $(stat -c %s "$OUT_DIR/harmony-hub-initramfs.uImage") bytes (RAM boot only)"

echo "=== Building the USB boot image ==="
# The drivers of usb_root.sh with what they need (modules.dep), as the recovery image does
rm -rf usbmod && mkdir -p "usbmod/lib/modules/$KREL"
(cd "modroot/lib/modules/$KREL" && \
    for name in phy-ath79-usb ci_hdrc_usb2 usb-storage sd_mod ext4 loop; do
        line=$(grep "/${name}\.ko:" modules.dep) || { echo "Error: ${name}.ko not in modules.dep" >&2; exit 1; }
        echo "${line%%:*}"
        echo "${line#*:}" | tr ' ' '\n' | grep . || true
    done | sort -u | while read -r m; do
        mkdir -p "$WORK/usbmod/lib/modules/$KREL/$(dirname "$m")"
        cp "$m" "$WORK/usbmod/lib/modules/$KREL/$m"
    done)
cp "modroot/lib/modules/$KREL/modules.dep" "modroot/lib/modules/$KREL"/modules.builtin* \
    "modroot/lib/modules/$KREL/modules.alias" "usbmod/lib/modules/$KREL/"
tr -d '\r' < "$SRC/usb_root.sh" > usb-root-sh
tr -d '\r' < "$SRC/modprobe.sh" > usb-modprobe
{
    for d in /bin /sbin /dev /proc /sys /tmp /usb /rom /cache /newroot /lib /lib/modules; do echo "dir $d 755 0 0"; done
    echo "nod /dev/console 600 0 0 c 5 1"
    echo "file /init $WORK/flash-init 755 0 0"
    echo "file /usb_root.sh $WORK/usb-root-sh 755 0 0"
    echo "file /bin/busybox $BUSYBOX 755 0 0"
    echo "slink /bin/sh busybox 777 0 0"
    echo "file /sbin/modprobe $WORK/usb-modprobe 755 0 0"
    (cd usbmod && find "lib/modules/$KREL" -type d | sort | sed 's|^|dir /|; s|$| 755 0 0|')
    (cd usbmod && find "lib/modules/$KREL" -type f | sort | sed "s|.*|file /& $WORK/usbmod/& 644 0 0|")
} > usb.list
build_with_initramfs "$WORK/usb.list" "$OUT_DIR/harmony-hub-usb.uImage" "Linux-$KVER-harmony-usb"
echo "harmony-hub-usb.uImage: $(stat -c %s "$OUT_DIR/harmony-hub-usb.uImage") bytes (USB stick boot)"

if [ -f "$RECOVERY_DROPBEAR" ]; then
    echo "=== Building the emergency recovery image ==="
    "$INIT_CC" -Os -static -Wall -Wextra -DHARMONY_RECOVERY_RAM -I"$REPO_ROOT/payload/source" -o recovery-init "$SRC/init.c" \
        "$REPO_ROOT/payload/source/flash_image.c"
    "${INIT_CC%gcc}strip" recovery-init
    tr -d '\r' < "$SRC/recovery_init" > recovery-sh
    tr -d '\r' < "$SRC/modprobe.sh" > rec-modprobe

    rm -rf recmod && mkdir -p "recmod/lib/modules/$KREL"
    (cd "modroot/lib/modules/$KREL" && \
        for name in phy-ath79-usb ci_hdrc_usb2 usb_f_ncm; do
            line=$(grep "/${name}\.ko:" modules.dep) || { echo "Error: ${name}.ko not in modules.dep" >&2; exit 1; }
            echo "${line%%:*}"
            echo "${line#*:}" | tr ' ' '\n' | grep . || true
        done | sort -u | while read -r m; do
            mkdir -p "$WORK/recmod/lib/modules/$KREL/$(dirname "$m")"
            cp "$m" "$WORK/recmod/lib/modules/$KREL/$m"
        done)
    cp "modroot/lib/modules/$KREL/modules.dep" "modroot/lib/modules/$KREL"/modules.builtin* "recmod/lib/modules/$KREL/"

    {
        for d in /bin /sbin /dev /proc /sys /tmp /mnt /mnt/data /overlay /cache /etc /etc/dropbear \
                 /home /home/root /home/root/.ssh /root /root/.ssh /var /var/run /var/log /lib /lib/modules \
                 /usr /usr/bin /usr/sbin; do
            echo "dir $d 755 0 0"
        done
        echo "nod /dev/console 600 0 0 c 5 1"
        echo "file /init $WORK/recovery-init 755 0 0"
        echo "file /recovery.sh $WORK/recovery-sh 755 0 0"
        echo "file /bin/busybox $BUSYBOX 755 0 0"
        echo "slink /bin/sh busybox 777 0 0"
        echo "file /sbin/modprobe $WORK/rec-modprobe 755 0 0"
        echo "file /usr/sbin/dropbearmulti $RECOVERY_DROPBEAR 755 0 0"
        for a in dropbear dropbearkey scp; do
            echo "slink /usr/sbin/$a dropbearmulti 777 0 0"
        done
        (cd recmod && find "lib/modules/$KREL" -type d | sort | sed 's|^|dir /|; s|$| 755 0 0|')
        (cd recmod && find "lib/modules/$KREL" -type f | sort | sed "s|.*|file /& $WORK/recmod/& 644 0 0|")
    } > recovery.list
    build_with_initramfs "$WORK/recovery.list" "$OUT_DIR/harmony-hub-recovery.uImage" "Linux-$KVER-harmony-recovery"
    echo "harmony-hub-recovery.uImage: $(stat -c %s "$OUT_DIR/harmony-hub-recovery.uImage") bytes (RAM recovery)"
fi
