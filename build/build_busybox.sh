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
# date is for the applet pruning of the Linux 6.18 builds (BB_PRUNE_K6, the remote's pruning).
# Change it only together with BB_VER or the configuration of those builds; the busybox_stock ones
# (TOOLCHAIN_VER=2017.05) have their own: deploy_remote.py rewrites /data/busybox on a stock remote
# when the MD5 differs.
BB_BUILD_STAMP="2026-12-12 08:00:00 UTC"
[ "${TOOLCHAIN_VER:-}" != "2017.05" ] || BB_BUILD_STAMP="2026-11-30 08:00:00 UTC"

# One source folder for each toolchain version: build_rootfs6.sh takes the applet links from the
# folder of the 2026.08-1 build, and a busybox_stock build (more applets) after it must not replace
# them. (build_rootfs6_remote.sh takes them from the LINK=shared folder, build_arm.)
BB_DIR_SUFFIX=""
[ "${TOOLCHAIN_VER:-2026.08-1}" = "2026.08-1" ] || BB_DIR_SUFFIX="-$TOOLCHAIN_VER"

# pin_build_stamp: in an unpacked source tree (current directory), stop the build if it fails
pin_build_stamp() {
    sed -i "s/^#define BB_EXTRA_VERSION .*/#define BB_EXTRA_VERSION \" (${BB_BUILD_STAMP})\"/" libbb/messages.c
    if ! grep -qxF "#define BB_EXTRA_VERSION \" (${BB_BUILD_STAMP})\"" libbb/messages.c; then
        echo "[!] libbb/messages.c has no BB_EXTRA_VERSION line to pin the build date" >&2
        exit 1
    fi
}

# Applets switched off in the Hub builds (build_mips, all of them) and in the remote's Linux 6.18
# build (build_arm, but BB_KEEP_REMOTE)
BB_PRUNE=(
    CONFIG_BC CONFIG_DC CONFIG_DPKG CONFIG_DPKG_DEB CONFIG_RPM
    CONFIG_FDISK CONFIG_HTTPD CONFIG_TELNETD CONFIG_TFTP CONFIG_TFTPD
    CONFIG_FTPD CONFIG_LPD CONFIG_CHAT CONFIG_CONSPY CONFIG_UBIATTACH
    CONFIG_UBIDETACH CONFIG_UBIMKVOL CONFIG_UBIRMVOL CONFIG_UBIRSVOL
    CONFIG_UBIRENAME CONFIG_RX CONFIG_ZCIP
    CONFIG_MKFS_EXT2 CONFIG_MKFS_VFAT CONFIG_MKDOSFS CONFIG_FSCK_MINIX CONFIG_FSCK
    CONFIG_FDFORMAT CONFIG_FSTRIM CONFIG_PARTPROBE CONFIG_RAIDAUTORUN CONFIG_LSSCSI CONFIG_HDPARM
    CONFIG_SENDMAIL CONFIG_MAKEMIME CONFIG_REFORMIME CONFIG_POPMAILDIR CONFIG_LPQ CONFIG_LPR
    CONFIG_TELNET CONFIG_FTPGET CONFIG_FTPPUT CONFIG_INETD CONFIG_NTPD
    CONFIG_SLATTACH CONFIG_IFENSLAVE CONFIG_VCONFIG CONFIG_NAMEIF CONFIG_FAKEIDENTD CONFIG_DNSD CONFIG_ETHER_WAKE
    CONFIG_FBSPLASH CONFIG_FBSET CONFIG_DEALLOCVT CONFIG_LOADFONT CONFIG_SETFONT CONFIG_LOADKMAP CONFIG_DUMPKMAP
    CONFIG_KBD_MODE CONFIG_SHOWKEY CONFIG_TTYSIZE CONFIG_CTTYHACK
    CONFIG_ADDUSER CONFIG_DELUSER CONFIG_ADDGROUP CONFIG_DELGROUP CONFIG_PASSWD CONFIG_CRYPTPW CONFIG_CHPASSWD
    CONFIG_SU CONFIG_SULOGIN CONFIG_VLOCK CONFIG_LOGNAME
    CONFIG_POWERTOP CONFIG_FACTOR CONFIG_VOLNAME CONFIG_HEXEDIT CONFIG_MICROCOM CONFIG_RPM2CPIO CONFIG_CPIO
    CONFIG_RUNSV CONFIG_RUNSVDIR CONFIG_SV CONFIG_SVLOGD CONFIG_RUN_INIT CONFIG_PIVOT_ROOT CONFIG_LINUX32 CONFIG_LINUX64 CONFIG_LINUXRC
    CONFIG_FALLOCATE CONFIG_SHRED CONFIG_I2CGET CONFIG_I2CSET CONFIG_I2CDETECT CONFIG_I2CDUMP CONFIG_I2CTRANSFER CONFIG_DUMPLEASES
    CONFIG_TUNCTL CONFIG_IPRULE
    CONFIG_BEEP CONFIG_WALL CONFIG_MESG CONFIG_CAL
    CONFIG_ED CONFIG_MAN CONFIG_HUSH CONFIG_BZIP2 CONFIG_BUNZIP2 CONFIG_BZCAT
    CONFIG_UNXZ CONFIG_XZ CONFIG_XZCAT CONFIG_UNLZMA CONFIG_LZMA CONFIG_LZOP CONFIG_LZCAT
    CONFIG_TRACEROUTE CONFIG_TRACEROUTE6 CONFIG_PSCAN CONFIG_TCPSVD CONFIG_UDPSVD CONFIG_UBIUPDATEVOL
    CONFIG_OPENVT CONFIG_FGCONSOLE CONFIG_CHVT CONFIG_SETKEYCODES CONFIG_MKFS_MINIX CONFIG_MKE2FS
    CONFIG_FATATTR CONFIG_BLKDISCARD CONFIG_NANDDUMP CONFIG_NANDWRITE CONFIG_SSL_CLIENT
    CONFIG_ACPID CONFIG_BOOTCHARTD CONFIG_CHATTR CONFIG_LSATTR CONFIG_DIFF CONFIG_PATCH
    CONFIG_NBDCLIENT
    CONFIG_READPROFILE CONFIG_RTCWAKE CONFIG_SCRIPT CONFIG_SCRIPTREPLAY
)

# Also off in the BusyBox of the Linux 6.18 systems (TOOLCHAIN_VER 2026.08-1: the Hub's root file
# system and rescue copy, the remote's root file system), not in the busybox_stock builds (2017.05,
# the stock systems' tools). No script of the Hub or the remote, no tool that runs commands on
# them and no document calls these applets; the debugging ones (vi, nc, netstat, nslookup, the
# text tools) stay. FEATURE_VERBOSE_USAGE: --help shows the short usage only.
BB_PRUNE_K6=(
    CONFIG_ADJTIMEX CONFIG_ARP CONFIG_ASCII CONFIG_BASE32 CONFIG_CHPST CONFIG_CHRT CONFIG_DHCPRELAY
    CONFIG_DOS2UNIX CONFIG_UNIX2DOS CONFIG_ENVDIR CONFIG_ENVUIDGID CONFIG_FDFLUSH CONFIG_FREERAMDISK
    CONFIG_FSFREEZE CONFIG_HOSTID CONFIG_IFPLUGD CONFIG_IONICE CONFIG_IOSTAT CONFIG_IPCALC
    CONFIG_IPCRM CONFIG_IPCS CONFIG_IPTUNNEL CONFIG_KILLALL5 CONFIG_MAKEDEVS CONFIG_MIM
    CONFIG_MPSTAT CONFIG_MT CONFIG_NMETER CONFIG_NSENTER CONFIG_PIPE_PROGRESS CONFIG_PMAP
    CONFIG_PSTREE CONFIG_PWDX CONFIG_RDATE CONFIG_RDEV CONFIG_READAHEAD CONFIG_REMOVE_SHELL
    CONFIG_ADD_SHELL CONFIG_RESIZE CONFIG_REV CONFIG_SETARCH CONFIG_SETCONSOLE CONFIG_SETFATTR
    CONFIG_SETLOGCONS CONFIG_SETPRIV CONFIG_SETSERIAL CONFIG_SETUIDGID CONFIG_SMEMCAP
    CONFIG_SOFTLIMIT CONFIG_SVC CONFIG_SVOK CONFIG_TSORT CONFIG_UEVENT CONFIG_UNSHARE
    CONFIG_UUDECODE CONFIG_UUENCODE CONFIG_WHOIS CONFIG_SHA3SUM CONFIG_RUNLEVEL CONFIG_EJECT
    CONFIG_CRC32 CONFIG_LSPCI CONFIG_DNSDOMAINNAME CONFIG_FEATURE_VERBOSE_USAGE
)
# The remote's BusyBox keeps these: cttyhack and pivot_root (build/kernel6_remote/init), ubiupdatevol
# (init, remote/factory_reset.sh, tools/install_remote_kernel6.py), and the other UBI and NAND
# tools, which no script calls, to look at and repair the remote's UBI flash by hand
BB_KEEP_REMOTE=(
    CONFIG_CTTYHACK CONFIG_PIVOT_ROOT
    CONFIG_UBIATTACH CONFIG_UBIDETACH CONFIG_UBIMKVOL CONFIG_UBIRMVOL CONFIG_UBIRSVOL
    CONFIG_UBIRENAME CONFIG_UBIUPDATEVOL CONFIG_NANDDUMP CONFIG_NANDWRITE
)

# prune_config <option>...: switch the options off in ./.config (BB_KEEP: options to leave on)
prune_config() {
    local opt keep
    for opt in "$@"; do
        for keep in ${BB_KEEP[@]+"${BB_KEEP[@]}"}; do
            [ "$opt" != "$keep" ] || continue 2
        done
        sed -i "s/^${opt}=y/# ${opt} is not set/" .config
    done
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
    MIPS_BUILD="$TMP_DIR/busybox-${BB_VER}-mips$BB_DIR_SUFFIX"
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
    # IPv4 only: IPv6 is off unless a plugin needs it (build/kernel6/modprobe.sh), and every name
    # lookup also asked for AAAA records (wget, ping, nslookup) and waited for an answer it could
    # rarely use
    sed -i 's/^CONFIG_FEATURE_IPV6=y/# CONFIG_FEATURE_IPV6 is not set/' .config

    # Enable built-in TLS & HTTPS for wget
    sed -i 's/.*CONFIG_TLS.*/CONFIG_TLS=y/' .config
    sed -i 's/.*CONFIG_FEATURE_WGET_HTTPS.*/CONFIG_FEATURE_WGET_HTTPS=y/' .config

    # Prune unused bulky applets to keep binary size compact (BB_PRUNE above). Text tools (od,
    # split, tac, paste, nl, comm, fold, cksum, sum, truncate, expand, unexpand, shuf) stay: about
    # 20 KB together, and plugin shell scripts may use them.
    BB_KEEP=()
    prune_config "${BB_PRUNE[@]}"
    [ "${TOOLCHAIN_VER:-}" = "2017.05" ] || prune_config "${BB_PRUNE_K6[@]}"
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
    ARM_BUILD="$TMP_DIR/busybox-${BB_VER}-arm$BB_DIR_SUFFIX"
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
    # The Linux 6.18 system's copy (remote/bin/busybox, in its root file system): the Hub's pruning
    # without what the remote's scripts call. busybox_stock (2017.05) stays the full defconfig.
    if [ "${TOOLCHAIN_VER:-}" != "2017.05" ]; then
        BB_KEEP=("${BB_KEEP_REMOTE[@]}")
        prune_config "${BB_PRUNE[@]}" "${BB_PRUNE_K6[@]}"
        # Use full modprobe (reads modules.dep) instead of modprobe-small (trial-and-retry,
        # which logs Unknown symbol errors and can fail on module dependencies)
        sed -i 's/^CONFIG_MODPROBE_SMALL=y/# CONFIG_MODPROBE_SMALL is not set/' .config
    fi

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
