#!/bin/bash
# Build the root file system of the Linux 6.18 remote system (Elite/Ultimate/Touch, DA850
# "Juniper"): an XZ squashfs that /kernel6/init on the UBIFS data volume loop-mounts as the lower
# layer of an overlay (build/kernel6_remote/init). Run in WSL/Linux after:
#
#   LINK=shared bash build/build_busybox.sh arm   build/output/kernel6_remote/bin/busybox
#   bash build/build_minimal_dropbear.sh arm      build/output/kernel6_remote/bin/dropbearmulti
#   bash build/build_kernel6_remote.sh            build/output/kernel6_remote/kernel6-remote-modules.tgz
#
# The image ships the shared uClibc-ng of the Bootlin ARM toolchain of TOOLCHAIN_VER (default
# 2026.08-1) in /lib: BusyBox and dropbear link it, and so does the shared-library remote_ui
# (build/compile_all.sh remote/bin/shared), which the Hub sends over RF to a remote that reports
# that library version (VERSION_REPORT payload[6]). remote_ui
# and its scripts stay in the data volume's data/ (/data), where the stock system has them.
#
# Output: $OUT/harmony-remote-rootfs.sqfs. Installed by tools/install_remote_kernel6.py.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
SRC="$REPO_ROOT/build/kernel6_remote"
OUT="${OUT:-$REPO_ROOT/build/output/kernel6_remote}"
BUSYBOX="$OUT/bin/busybox"
DROPBEAR="$OUT/bin/dropbearmulti"
BB_BUILD="$REPO_ROOT/build/tmp/busybox-1.36.1-arm-shared"
# the C library: the one remote_ui, BusyBox and dropbear were linked with. TOOLCHAIN_VER, as
# build/compile_all.sh (the shared-library remote_ui), build_busybox.sh and
# build_minimal_dropbear.sh take it: one variable for all of them. 2017.05 has no 64-bit time.
TC_VER="${TOOLCHAIN_VER:-2026.08-1}"
if [ "$TC_VER" = "2017.05" ]; then
    echo "Error: the Linux 6.18 root file system needs the 64-bit time C library (TOOLCHAIN_VER 2026.08-1 or newer)" >&2
    exit 1
fi
TC="$REPO_ROOT/build/toolchains/armv5-eabi--uclibc--stable-$TC_VER"
SYSROOT="$TC/arm-buildroot-linux-uclibcgnueabi/sysroot"
READELF="$TC/bin/arm-buildroot-linux-uclibcgnueabi-readelf"
STAGE="${STAGE:-$HOME/kbuild6r/rootfs}"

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
# mksquashfs (squashfs-tools 4.4 and later) takes the file and image times from it; the modes of
# the files made here do not depend on the builder's umask
umask 022

if [ -n "${HOST_TOOLS:-}" ]; then
    export PATH="$HOST_TOOLS/usr/bin:$PATH"
fi
command -v mksquashfs >/dev/null || { echo "Error: mksquashfs not found (squashfs-tools)" >&2; exit 1; }
for f in "$BUSYBOX" "$DROPBEAR" "$BB_BUILD/.config" "$OUT/kernel6-remote-modules.tgz" "$READELF" \
         "$SYSROOT/lib/libc.so.0" "$SYSROOT/lib/ld-uClibc.so.0"; do
    [ -f "$f" ] || { echo "Error: $f missing (see the header)" >&2; exit 1; }
done

echo "=== Staging in $STAGE ==="
rm -rf "$STAGE"
mkdir -p "$STAGE"
cd "$STAGE"
mkdir -p bin sbin usr/bin usr/sbin etc/init.d proc sys dev tmp mnt/data data home root \
    var/volatile lib/modules
chmod 1777 tmp
chmod 700 root
for d in run log lock tmp; do ln -s volatile/$d var/$d; done

# C library: the loader (ld-uClibc.so.0, which programs name; uClibc-ng 1.0.59 programs also
# need it as ld-uClibc.so.1) and libc. remote_ui (payload/source/remote/remote_rf.c
# rf_rootfs_libc_id) reports the version named by the link libc.so.0 -> libuClibc-<version>.so
# when the three are in /lib, and the Hub sends the shared-library remote_ui only when it equals
# the one that build links: the link is kept as a link.
mkdir -p lib
cp -a "$SYSROOT"/lib/ld-uClibc* "$SYSROOT"/lib/libuClibc-*.so "$SYSROOT"/lib/libc.so.0 "$SYSROOT"/lib/libc.so.1 lib/
for l in libc.so.0 ld-uClibc.so.0 ld-uClibc.so.1; do
    [ -e "lib/$l" ] || { echo "Error: the toolchain has no $l" >&2; exit 1; }
done
case "$(readlink lib/libc.so.0)" in
    libuClibc-1.0.*.so) echo "C library: $(readlink lib/libc.so.0)" ;;
    *) echo "Error: lib/libc.so.0 is not a link to libuClibc-1.0.<n>.so: remote_ui could not report its version" >&2; exit 1 ;;
esac

# BusyBox and its applets (paths from its build)
install -m 755 "$BUSYBOX" bin/busybox
(cd "$BB_BUILD" && make -s busybox.links > /dev/null 2>&1 || true)
while read -r a; do
    [ -n "$a" ] && [ "$a" != /bin/busybox ] || continue
    rel=$(echo "${a#/}" | sed 's|[^/]*/|../|g; s|[^/]*$||')
    ln -sf "${rel}bin/busybox" "${a#/}"
done < "$BB_BUILD/busybox.links"
[ -e bin/sh ] || ln -s busybox bin/sh
[ -e sbin/init ] || { echo "Error: BusyBox has no init applet" >&2; exit 1; }

# dropbear (shared C library); host key and root's authorized_keys stay on the data volume, where the stock
# system keeps them: the SSH fingerprint does not change with the kernel
install -m 755 "$DROPBEAR" usr/sbin/dropbearmulti   # 644 in a git checkout
for a in dropbear dropbearkey scp; do ln -s dropbearmulti usr/sbin/$a; done
ln -s /mnt/data/etc/dropbear etc/dropbear
ln -s /mnt/data/home/root home/root

# accounts, init, boot scripts
printf 'root::0:0:root:/home/root:/bin/sh\n' > etc/passwd
printf 'root:x:0:\n' > etc/group
echo harmony-remote > etc/hostname
printf '/bin/sh\n' > etc/shells
cat > etc/inittab <<'EOF'
::sysinit:/etc/init.d/rcS
ttyS2::respawn:/sbin/getty -n -l /bin/sh -L 115200 ttyS2 vt100
::ctrlaltdel:/sbin/reboot
::shutdown:/bin/umount -a -r
EOF
tr -d '\r' < "$SRC/rcS" > etc/init.d/rcS
tr -d '\r' < "$SRC/usb_gadget.sh" > etc/usb_gadget.sh
chmod 755 etc/init.d/rcS etc/usb_gadget.sh
# remote_ui stops and restarts the USB network on cable unplug and plug with the stock usbeth
ln -s ../../etc/usb_gadget.sh usr/bin/usbeth
# start-up logos (rcS picks one, /mnt/data/kernel6/boot-logo)
mkdir -p usr/share/boot-logo
for l in wordmark mark; do
    cp "$REPO_ROOT/remote/boot-logo/harmony-ng-boot-$l.rgb565" usr/share/boot-logo/$l.rgb565
done

# kernel modules
tar -xzf "$OUT/kernel6-remote-modules.tgz" -C lib/modules

# every program finds the libraries it needs in the image (remote_ui and remote_sync in /data
# too: build/compile_all.sh allows them only libc.so.0 and ld-uClibc.so.1)
echo "=== Checking the binaries' libraries ==="
for f in bin/busybox usr/sbin/dropbearmulti; do
    for lib in $("$READELF" -d "$f" | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p'); do
        [ -e "lib/$lib" ] || { echo "Error: $f needs $lib, not in the image" >&2; exit 1; }
    done
done

# every program must be executable (a Windows-mounted tree shows all files as executable and
# hides a missing bit; a release builds from a checkout)
bad=$(find . -type f ! -name '*.ko' ! -perm -u+x -exec sh -c 'head -c 4 "$1" | grep -q "ELF" && echo "$1"' _ {} \;)
[ -z "$bad" ] || { echo "Error: not executable: $bad" >&2; exit 1; }

# XZ with the ARM branch filter (-Xbcj arm: the kernel's XZ decoder has it, CONFIG_XZ_DEC_ARM in
# harmony_remote.config): about 37 KB smaller, no RAM cost. The block size stays 128 KB: 256 KB
# would save 33 KB more but double squashfs's read caches and the XZ dictionary in RAM.
# Not for the Hub: the kernel's XZ decoder has no MIPS filter.
mksquashfs "$STAGE" "$OUT/harmony-remote-rootfs.sqfs" -noappend -comp xz -Xbcj arm \
    -all-root -no-xattrs -quiet
echo "harmony-remote-rootfs.sqfs: $(stat -c %s "$OUT/harmony-remote-rootfs.sqfs") bytes"
