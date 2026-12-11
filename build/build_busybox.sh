#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
TMP_DIR="$SCRIPT_DIR/tmp"
BB_VER="1.36.1"
BB_TAR="busybox-${BB_VER}.tar.bz2"
# The release tarball is kept in the repository (build/vendor/README.md): no download.
# BUSYBOX_FETCH=1 downloads it from BB_URL into build/tmp instead (to check or update the copy).
BB_VENDOR="$SCRIPT_DIR/vendor/${BB_TAR}"
BB_URL="https://busybox.net/downloads/${BB_TAR}"
# Published by busybox.net next to the tarball (${BB_URL}.sha256)
BB_SHA256="b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314"

mkdir -p "$TMP_DIR" "$REPO_ROOT/payload/bin" "$REPO_ROOT/remote/bin"

# The date in the banner ("BusyBox v1.36.1 (<date>)") was the only part of the binary that changed
# from one release build to the next, so every release shipped a "new" busybox. It is fixed here
# (SOURCE_DATE_EPOCH would not do: BusyBox's kconfig then prints the zone as GMT, not UTC). This
# date is for the v4.0.0 kernel 6 line (deterministic builds with applet pruning). Change it only
# together with BB_VER or the configuration.
BB_BUILD_STAMP="2026-11-30 08:00:00 UTC"

# pin_build_stamp: in an unpacked source tree (current directory), stop the build if it fails
pin_build_stamp() {
    sed -i "s/^#define BB_EXTRA_VERSION .*/#define BB_EXTRA_VERSION \" (${BB_BUILD_STAMP})\"/" libbb/messages.c
    if ! grep -qxF "#define BB_EXTRA_VERSION \" (${BB_BUILD_STAMP})\"" libbb/messages.c; then
        echo "[!] libbb/messages.c has no BB_EXTRA_VERSION line to pin the build date" >&2
        exit 1
    fi
}

TARGET="${1:-all}"

bb_tar_ok() {
    echo "$BB_SHA256  $1" | sha256sum -c - >/dev/null 2>&1
}

if [ "${BUSYBOX_FETCH:-0}" = "1" ]; then
    # Ensure archive downloaded and intact. A cached copy that does not match (an HTTP error page
    # saved under the tarball's name, a cut download) is fetched again; a download that does not
    # match stops the build. The file gets its name only after the check.
    BB_SRC="$TMP_DIR/$BB_TAR"
    if [ -f "$BB_SRC" ] && ! bb_tar_ok "$BB_SRC"; then
        echo "[!] Cached $BB_TAR does not match its SHA-256; downloading it again."
        rm -f "$BB_SRC"
    fi
    if [ ! -f "$BB_SRC" ]; then
        echo "[-] Downloading BusyBox ${BB_VER} (BUSYBOX_FETCH=1)..."
        curl -fsSL -o "$BB_SRC.part" "$BB_URL"
        if ! bb_tar_ok "$BB_SRC.part"; then
            rm -f "$BB_SRC.part"
            echo "[!] $BB_URL does not match SHA-256 $BB_SHA256" >&2
            exit 1
        fi
        mv -f "$BB_SRC.part" "$BB_SRC"
    fi
else
    BB_SRC="$BB_VENDOR"
    if [ ! -f "$BB_SRC" ]; then
        echo "[!] $BB_SRC is missing (build/vendor/README.md); BUSYBOX_FETCH=1 downloads it instead" >&2
        exit 1
    fi
    if ! bb_tar_ok "$BB_SRC"; then
        echo "[!] $BB_SRC does not match SHA-256 $BB_SHA256" >&2
        exit 1
    fi
fi

# The toolchain folder for TOOLCHAIN_VER (2017.05, or the default 2026.08-1), required: the output
# name (busybox_stock for 2017.05) follows TOOLCHAIN_VER, so a compiler found elsewhere on PATH
# would put a 64-bit time build under the name the stock-Hub tools trust. Stops when the folder is
# missing, as build/compile_all.sh does; CROSS is then that folder's compiler by full path.
use_toolchain() {  # <bootlin arch prefix, e.g. mips32 or armv5-eabi> <compiler prefix>
    local ver="${TOOLCHAIN_VER:-2026.08-1}"
    local dir="$REPO_ROOT/build/toolchains/$1--uclibc--stable-$ver"
    [ "$ver" = "2017.05" ] && dir="$REPO_ROOT/build/toolchains/$1--uclibc--stable"
    if [ ! -x "$dir/bin/${2}gcc" ]; then
        echo "[!] No $1 uClibc toolchain for TOOLCHAIN_VER=${TOOLCHAIN_VER:-2026.08-1}: $dir/bin/${2}gcc is missing." >&2
        echo "    Extract the Bootlin $1 uClibc toolchain of that version into build/toolchains/." >&2
        exit 1
    fi
    export PATH="$dir/bin:$PATH"
    CROSS="$dir/bin/$2"
    echo "[-] Toolchain: $(basename "$dir")"
}

build_mips() {
    echo "=== Building BusyBox ${BB_VER} for Hub (MIPS big-endian) ==="
    MIPS_BUILD="$TMP_DIR/busybox-${BB_VER}-mips"
    rm -rf "$MIPS_BUILD"
    mkdir -p "$MIPS_BUILD"
    tar -xjf "$BB_SRC" -C "$MIPS_BUILD" --strip-components=1

    cd "$MIPS_BUILD"
    pin_build_stamp
    use_toolchain mips32 mips-buildroot-linux-uclibc-

    make defconfig
    # LINK=static: no C library from the system. With TOOLCHAIN_VER=2017.05 (32-bit time) the stock
    # Hub's copy, busybox_stock: tools/root_hub_usb.py, root_hub_lan.py, backup_hub.py and
    # restore_stock.py stage it on a stock Hub, whose 2.6.31 kernel has none of the 64-bit time
    # calls (statx, clock_gettime64) a 2026.08-1 build makes. Otherwise the rescue BusyBox of the
    # Linux 6.18 system (payload/bin/busybox: build_kernel6.sh, deploy_hub.py /cache/kernel6/busybox).
    if [ "${LINK:-dynamic}" = static ]; then
        sed -i 's/.*CONFIG_STATIC.*/CONFIG_STATIC=y/' .config
        sed -i 's/.*CONFIG_STATIC_LIBGCC.*/CONFIG_STATIC_LIBGCC=y/' .config
    fi
    # disable tc (requires linux kernel headers) and seedrng (requires getrandom syscall)
    sed -i 's/CONFIG_TC=y/# CONFIG_TC is not set/' .config
    sed -i 's/CONFIG_FEATURE_TC_INGRESS=y/# CONFIG_FEATURE_TC_INGRESS is not set/' .config
    sed -i 's/CONFIG_SEEDRNG=y/# CONFIG_SEEDRNG is not set/' .config
    # no modprobe or depmod applet: the system's /sbin/modprobe (build/kernel6/modprobe.sh) follows
    # modules.dep, and Harmony-NG's "busybox --install -s /cache/bin" (first in PATH) must not hide it
    sed -i 's/^CONFIG_MODPROBE=y/# CONFIG_MODPROBE is not set/; s/^CONFIG_DEPMOD=y/# CONFIG_DEPMOD is not set/' .config
    # IPv4 only: the Hub kernel has no IPv6, and every name lookup also asked for AAAA records
    # (wget, ping, nslookup) and waited for an answer it could never use
    sed -i 's/^CONFIG_FEATURE_IPV6=y/# CONFIG_FEATURE_IPV6 is not set/' .config

    # Enable built-in TLS & HTTPS for wget
    sed -i 's/.*CONFIG_TLS.*/CONFIG_TLS=y/' .config
    sed -i 's/.*CONFIG_FEATURE_WGET_HTTPS.*/CONFIG_FEATURE_WGET_HTTPS=y/' .config

    # Prune unused bulky applets to keep binary size compact
    for opt in CONFIG_BC CONFIG_DC CONFIG_DPKG CONFIG_DPKG_DEB CONFIG_RPM \
               CONFIG_FDISK CONFIG_HTTPD CONFIG_TELNETD CONFIG_TFTP CONFIG_TFTPD \
               CONFIG_FTPD CONFIG_LPD CONFIG_CHAT CONFIG_CONSPY CONFIG_UBIATTACH \
               CONFIG_UBIDETACH CONFIG_UBIMKVOL CONFIG_UBIRMVOL CONFIG_UBIRSVOL \
               CONFIG_UBIRENAME CONFIG_RX CONFIG_ZCIP \
               CONFIG_MKFS_EXT2 CONFIG_MKFS_VFAT CONFIG_MKDOSFS CONFIG_FSCK_MINIX CONFIG_FSCK \
               CONFIG_FDFORMAT CONFIG_FSTRIM CONFIG_PARTPROBE CONFIG_RAIDAUTORUN CONFIG_LSSCSI CONFIG_HDPARM \
               CONFIG_SENDMAIL CONFIG_MAKEMIME CONFIG_REFORMIME CONFIG_POPMAILDIR CONFIG_LPQ CONFIG_LPR \
               CONFIG_TELNET CONFIG_FTPGET CONFIG_FTPPUT CONFIG_INETD CONFIG_NTPD \
               CONFIG_SLATTACH CONFIG_IFENSLAVE CONFIG_VCONFIG CONFIG_NAMEIF CONFIG_FAKEIDENTD CONFIG_DNSD CONFIG_ETHER_WAKE \
               CONFIG_FBSPLASH CONFIG_FBSET CONFIG_DEALLOCVT CONFIG_LOADFONT CONFIG_SETFONT CONFIG_LOADKMAP CONFIG_DUMPKMAP \
               CONFIG_KBD_MODE CONFIG_SHOWKEY CONFIG_TTYSIZE CONFIG_CTTYHACK \
               CONFIG_ADDUSER CONFIG_DELUSER CONFIG_ADDGROUP CONFIG_DELGROUP CONFIG_PASSWD CONFIG_CRYPTPW CONFIG_CHPASSWD \
               CONFIG_SU CONFIG_SULOGIN CONFIG_VLOCK CONFIG_LOGNAME \
               CONFIG_POWERTOP CONFIG_FACTOR CONFIG_VOLNAME CONFIG_HEXEDIT CONFIG_MICROCOM CONFIG_RPM2CPIO CONFIG_CPIO \
               CONFIG_RUNSV CONFIG_RUNSVDIR CONFIG_SV CONFIG_SVLOGD CONFIG_RUN_INIT CONFIG_PIVOT_ROOT CONFIG_LINUX32 CONFIG_LINUX64 CONFIG_LINUXRC \
               CONFIG_FALLOCATE CONFIG_SHRED CONFIG_I2CGET CONFIG_I2CSET CONFIG_I2CDETECT CONFIG_I2CDUMP CONFIG_I2CTRANSFER CONFIG_DUMPLEASES \
               CONFIG_TUNCTL CONFIG_IPRULE \
               CONFIG_BEEP CONFIG_WALL CONFIG_MESG CONFIG_CAL \
               CONFIG_ED CONFIG_MAN CONFIG_HUSH CONFIG_BZIP2 CONFIG_BUNZIP2 CONFIG_BZCAT \
               CONFIG_UNXZ CONFIG_XZ CONFIG_XZCAT CONFIG_UNLZMA CONFIG_LZMA CONFIG_LZOP CONFIG_LZCAT \
               CONFIG_TRACEROUTE CONFIG_TRACEROUTE6 CONFIG_PSCAN CONFIG_TCPSVD CONFIG_UDPSVD CONFIG_UBIUPDATEVOL \
               CONFIG_OPENVT CONFIG_FGCONSOLE CONFIG_CHVT CONFIG_SETKEYCODES CONFIG_MKFS_MINIX CONFIG_MKE2FS \
               CONFIG_FATATTR CONFIG_BLKDISCARD CONFIG_NANDDUMP CONFIG_NANDWRITE CONFIG_SSL_CLIENT \
               CONFIG_ACPID CONFIG_BOOTCHARTD CONFIG_CHATTR CONFIG_LSATTR CONFIG_DIFF CONFIG_PATCH \
               CONFIG_NBDCLIENT \
               CONFIG_READPROFILE CONFIG_RTCWAKE CONFIG_SCRIPT CONFIG_SCRIPTREPLAY; do
        # Text tools (od, split, tac, paste, nl, comm, fold, cksum, sum, truncate, expand,
        # unexpand, shuf) stay: about 20 KB together, and plugin shell scripts may use them.
        sed -i "s/^${opt}=y/# ${opt} is not set/" .config
    done
    sed -i 's/.*CONFIG_SH_IS_ASH.*/CONFIG_SH_IS_ASH=y/' .config
    sed -i 's/.*CONFIG_BASH_IS_NONE.*/CONFIG_BASH_IS_NONE=y/' .config
    scripts/kconfig/conf -D .config Config.in < /dev/null

    make -j"$(nproc)" CROSS_COMPILE="$CROSS" busybox
    "${CROSS}strip" busybox

    # shared uClibc-ng, for the Linux 6.18 root file system (build/build_rootfs6.sh); static: the
    # 6.18 rescue copy, or with 2017.05 the stock Hub's (above)
    dest="$REPO_ROOT/build/output/kernel6/bin/busybox"
    if [ "${LINK:-dynamic}" = static ]; then
        dest="$REPO_ROOT/payload/bin/busybox"
        [ "${TOOLCHAIN_VER:-}" = "2017.05" ] && dest="$REPO_ROOT/payload/bin/busybox_stock"
    fi
    mkdir -p "$(dirname "$dest")"
    cp busybox "$dest"
    echo "[+] MIPS BusyBox built: $dest ($(ls -lh "$dest" | awk '{print $5}'))"
}

build_arm() {
    echo "=== Building BusyBox ${BB_VER} for the remote (ARM little-endian) ==="
    # LINK=shared: the copy of the remote's Linux 6.18 root file system, which links the C library
    # that system ships (build/build_rootfs6_remote.sh takes it and its applet list from this
    # build folder). Otherwise static: the /data/busybox that remote/deploy_remote.py installs.
    ARM_SHARED=0
    [ "${LINK:-static}" = shared ] && ARM_SHARED=1
    if [ "$ARM_SHARED" = 1 ] && [ "${TOOLCHAIN_VER:-}" = "2017.05" ]; then
        echo "[!] LINK=shared is for the Linux 6.18 root file system: its C library comes from the default toolchain" >&2
        exit 1
    fi
    ARM_BUILD="$TMP_DIR/busybox-${BB_VER}-arm"
    [ "$ARM_SHARED" = 1 ] && ARM_BUILD="$TMP_DIR/busybox-${BB_VER}-arm-shared"
    rm -rf "$ARM_BUILD"
    mkdir -p "$ARM_BUILD"
    tar -xjf "$BB_SRC" -C "$ARM_BUILD" --strip-components=1

    cd "$ARM_BUILD"
    pin_build_stamp
    use_toolchain armv5-eabi arm-buildroot-linux-uclibcgnueabi-

    make defconfig
    # Static unless LINK=shared; tc and seedrng disabled
    if [ "$ARM_SHARED" = 0 ]; then
        sed -i 's/.*CONFIG_STATIC.*/CONFIG_STATIC=y/' .config
        sed -i 's/.*CONFIG_STATIC_LIBGCC.*/CONFIG_STATIC_LIBGCC=y/' .config
    fi
    sed -i 's/CONFIG_TC=y/# CONFIG_TC is not set/' .config
    sed -i 's/CONFIG_FEATURE_TC_INGRESS=y/# CONFIG_FEATURE_TC_INGRESS is not set/' .config
    sed -i 's/CONFIG_SEEDRNG=y/# CONFIG_SEEDRNG is not set/' .config

    # The remote runs Linux 2.6.37. A static glibc BusyBox breaks there (tar -c,
    # find and du fail), so only the uClibc toolchain is accepted.
    scripts/kconfig/conf -D .config Config.in
    make -j"$(nproc)" CROSS_COMPILE="$CROSS" busybox
    "${CROSS}strip" busybox

    # TOOLCHAIN_VER=2017.05 (32-bit time): busybox_stock, the one that runs on the stock 2.6.37
    # kernel (deploy_remote.py and setup_remote.py install it as /data/busybox there, for
    # tools/install_remote_kernel6.py). The 2026.08-1 build (64-bit time) needs Linux 6.18.
    dest="$REPO_ROOT/remote/bin/busybox"
    [ "${TOOLCHAIN_VER:-}" = "2017.05" ] && dest="$REPO_ROOT/remote/bin/busybox_stock"
    [ "$ARM_SHARED" = 1 ] && dest="$REPO_ROOT/build/output/kernel6_remote/bin/busybox"
    mkdir -p "$(dirname "$dest")"
    cp busybox "$dest"
    echo "[+] ARM BusyBox built: $dest ($(ls -lh "$dest" | awk '{print $5}'))"
}

case "$TARGET" in
    mips|hub)
        build_mips
        ;;
    arm|remote|elite)
        build_arm
        ;;
    all)
        build_mips
        build_arm
        ;;
    *)
        echo "Usage: $0 [mips|arm|all]"
        exit 1
        ;;
esac

echo "[+] BusyBox compilation complete!"
