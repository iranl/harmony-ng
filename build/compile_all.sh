#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)

SRC="$REPO_ROOT/payload/source"
BIN="$REPO_ROOT/payload/bin"
OUT="$SCRIPT_DIR/output"
# The binaries link the toolchain's shared uClibc-ng 1.0.59 (Bootlin 2026.08-1), the C library of
# the Linux 6.18 Hub root file system (build/build_rootfs6.sh); the stock kernel and its uClibc
# 0.9.30 are not supported. LINK=static builds static binaries (e.g. rescue hub_util for
# tools/install_kernel6.py and tools/rollback_kernel6.py; set TOOLCHAIN_VER=2017.05 for stock 2.6).
if [ "${LINK:-dynamic}" = static ]; then
    BIN="$SCRIPT_DIR/output/kernel6/static"
    OUT="$SCRIPT_DIR/output/kernel6/static/out"
fi
# The toolchain is picked from TOOLCHAIN_VER only (default 2026.08-1, uClibc-ng 1.0.59; 2017.05 is
# uClibc-ng 1.0.24 for the stock 2.6 rescue hub_util). Missing: stop (for a MIPS target). No
# unversioned fallback and no glibc fallback: either would silently build the wrong C-library ABI.
# The remote (ARM) and apk targets need no MIPS toolchain (build_remote picks the ARM one itself).
# host builds for a Linux host with glibc instead of a Hub (see below): no MIPS either. Its hub_rf
# needs a USB radio that gives the CC2544's frames (RF_SPI_DEV, docs/HARMONY_RF_PROTOCOL.md).
HOST_BUILD=0
case "${1:-all}" in
    remote|elite|apk) NEEDS_MIPS=0 ;;
    host) NEEDS_MIPS=0; HOST_BUILD=1 ;;
    *) NEEDS_MIPS=1 ;;
esac
TC_VER="${TOOLCHAIN_VER:-2026.08-1}"
if [ "$HOST_BUILD" = 1 ]; then
    TC_CANDIDATES=""
elif [ "$TC_VER" = "2017.05" ]; then
    TC_CANDIDATES="$SCRIPT_DIR/toolchains/mips32--uclibc--stable"
else
    TC_CANDIDATES="$SCRIPT_DIR/toolchains/mips32--uclibc--stable-$TC_VER"
fi
TC_ROOT=""
for t in $TC_CANDIDATES; do
    if [ -d "$t/bin" ]; then
        export PATH="$t/bin:$PATH"
        TC_ROOT="$t"
        break
    fi
done
if [ -z "$TC_ROOT" ] && [ "$NEEDS_MIPS" = 1 ]; then
    echo "[!] No MIPS uClibc toolchain for TOOLCHAIN_VER=$TC_VER in $SCRIPT_DIR/toolchains." >&2
    echo "    Install the Bootlin mips32 toolchain (default 2026.08-1; 2017.05 for the stock 2.6 rescue hub_util)." >&2
    exit 1
fi
[ -n "$TC_ROOT" ] && echo "[-] MIPS toolchain: $(basename "$TC_ROOT") (TOOLCHAIN_VER=$TC_VER)"

if [ -z "${CC:-}" ] && [ "$NEEDS_MIPS" = 1 ]; then
    CC="mips-buildroot-linux-uclibc-gcc"
    STRIP="mips-buildroot-linux-uclibc-strip"
    command -v "$CC" >/dev/null 2>&1 || { echo "[!] $CC not found in $TC_ROOT/bin" >&2; exit 1; }
fi
# host: hub_daemon, hub_fetch, hub_rf and hub_btstack for a Linux host with glibc, with the host gcc or the
# CC given (a cross compiler such as aarch64-linux-gnu-gcc). For projects that run the firmware on
# other hardware and supply their own parts, it takes:
#   IR_SRC        the IR backend, an implementation of ir_i2s.h (default: the Hub's ir_i2s.c)
#   HOST_OUT      the output folder (default: build/output/host)
#   EXTRA_CFLAGS  added to the hub_daemon flags
# payload/bin and payload/lib only ever hold the Hub's binaries.
LIBC_SO="libc.so.0"
IR_SRC_HUB="payload/source/ir_i2s.c"
if [ "$HOST_BUILD" = 1 ]; then
    CC="${CC:-gcc}"
    command -v "$CC" >/dev/null 2>&1 || { echo "[!] $CC not found" >&2; exit 1; }
    [ -z "${STRIP:-}" ] && STRIP="${CC%gcc}strip"
    LIBC_SO="libc.so.6"
    IR_SRC="${IR_SRC:-$IR_SRC_HUB}"
    OUT="${HOST_OUT:-$SCRIPT_DIR/output/host}"
    BIN="$OUT/bin"
    echo "[-] host: $CC ($("$CC" -dumpmachine)), IR backend $IR_SRC, output $OUT"
else
    IR_SRC="$IR_SRC_HUB"
fi
if [ -z "${STRIP:-}" ]; then
    STRIP="strip"
fi

mkdir -p "$BIN" "$OUT"

cd "$REPO_ROOT"

# Sync version across components before compilation
PYTHON=""
if command -v python3 >/dev/null 2>&1; then
    PYTHON="python3"
elif command -v python >/dev/null 2>&1; then
    PYTHON="python"
fi
if [ -n "$PYTHON" ] && [ -f "$REPO_ROOT/scripts/bump_version.py" ]; then
    echo "[-] Syncing project version from VERSION..."
    "$PYTHON" "$REPO_ROOT/scripts/bump_version.py" --sync
fi

# Section GC: each function and object in its own section, the unreferenced ones dropped at link.
# -no-pie: gcc 15 defaults to PIE; the crash handler logs absolute pc/ra (addr2line needs a fixed
# load base), and PIE adds a 64 KB page-aligned RELRO gap. max-page-size=4096 drops that padding.
# Only for 2026.08-1: gcc 5.4 (2017.05, the rescue hub_util) builds non-PIE and knows neither.
NOPIE="-no-pie -Wl,-z,max-page-size=4096"
[ "$TC_VER" = "2017.05" ] && NOPIE=""
# A host build keeps the host's defaults: a 4 KB max page size would not load on a 16 KB-page
# kernel (Raspberry Pi 5)
[ "$HOST_BUILD" = 1 ] && NOPIE=""
CFLAGS="-Wall -Os -flto -s -DNDEBUG -ffunction-sections -fdata-sections -Wl,--gc-sections $NOPIE"
[ "${LINK:-dynamic}" = static ] && CFLAGS="$CFLAGS -static"
# The commit the Hub reports (/api/status and the OTA status said "dev" for every release)
GIT_COMMIT=$(git -C "$REPO_ROOT" rev-parse --short HEAD 2>/dev/null || echo dev)
CFLAGS="$CFLAGS -DHARMONY_COMMIT=\"$GIT_COMMIT\""
[ "$HOST_BUILD" = 1 ] && [ -n "${EXTRA_CFLAGS:-}" ] && CFLAGS="$CFLAGS $EXTRA_CFLAGS"
# Binaries newer than this stamp were built by this run (see "Copying binaries" below)
BUILD_STAMP="$OUT/.build_stamp"
: > "$BUILD_STAMP"
# Extra OTA release key for test builds only, e.g. OTA_KEY_CFLAGS=-DOTA_EXTRA_PUBKEY=0x12,0x34,... (32 bytes)
# (also -DOTA_EXTRA_DEV_PUBKEY=...: a development key; hub_daemon gets it too, so its answer to
# "is there a development channel" is the one of hub_util and hub_rf)
OTA_KEY_CFLAGS="${OTA_KEY_CFLAGS:-}"
# What kind of build this is, for GET /api/update-status "build" (harmony_version.h): set by the
# development build workflow (build/ci_build_all.sh), release otherwise. HARMONY_BUILD_KIND:
# release, nightly, pr or branch; HARMONY_BUILD_REF: the pull request number or the branch folder
# name. Anything else is not used (they end up in the binaries as strings).
case "${HARMONY_BUILD_KIND:-release}" in
    nightly|pr|branch)
        case "${HARMONY_BUILD_REF:-}" in
            *[!A-Za-z0-9._-]*) echo "[-] HARMONY_BUILD_REF not usable: ${HARMONY_BUILD_REF}" >&2; exit 1 ;;
        esac
        CFLAGS="$CFLAGS -DHARMONY_BUILD_KIND=\"$HARMONY_BUILD_KIND\" -DHARMONY_BUILD_REF=\"${HARMONY_BUILD_REF:-}\""
        ;;
    release) ;;
    *) echo "[-] HARMONY_BUILD_KIND not usable: ${HARMONY_BUILD_KIND}" >&2; exit 1 ;;
esac
COMPAT_SRC=""
# Build date in UTC (YYYYMMDD) for the time sync in hub_ntp.c: a clock before it is not set yet
CFLAGS="$CFLAGS -DHUB_BUILD_DATE_UTC=$(date -u +%Y%m%d)"
# hub_util is in the Hub's root file system too: there the day is the one of the image's time stamps
# (SOURCE_DATE_EPOCH, the same commits as build/build_rootfs6.sh), so that two releases with the same
# system sources carry the same image and update.sh need not write it again. The date is only the
# lowest clock value it accepts: an older one is safe.
UTIL_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$REPO_ROOT" log -1 --format=%ct -- build/kernel6 build/build_kernel6.sh \
    build/build_rootfs6.sh payload/scripts/update.sh 2>/dev/null || true)}"
UTIL_DATE=""
[ -z "$UTIL_EPOCH" ] || UTIL_DATE="$(date -u -d "@$UTIL_EPOCH" +%Y%m%d 2>/dev/null || true)"
UTIL_DATE="${UTIL_DATE:-$(date -u +%Y%m%d)}"

TARGET="${1:-all}"

# BearSSL (build/fetch_bearssl.sh pins the commit; sources in build/vendor/bearssl, no download)
# is on the Hub once: payload/lib/libbearssl.so.0,
# trimmed to the functions in build/bearssl_exports.txt. hub_fetch (the Hub's only TLS client) and
# the plugins link it (-l:libbearssl.so.0, found through LD_LIBRARY_PATH=/data/harmony/lib). The
# core binaries carry no TLS (hub_daemon runs hub_fetch).
BEARSSL_DIR="${BEARSSL_DIR:-$SCRIPT_DIR/tmp/bearssl}"
BEARSSL_OUT="$SCRIPT_DIR/tmp/bearssl_mips"
BEARSSL_SONAME="libbearssl.so.0"
BEARSSL_EXPORTS="$SCRIPT_DIR/bearssl_exports.txt"
LIB="$REPO_ROOT/payload/lib"
if [ "$HOST_BUILD" = 1 ]; then
    BEARSSL_OUT="$SCRIPT_DIR/tmp/bearssl_host"
    LIB="$OUT/lib"
fi
# The platform (payload/source/ota_source.h) a compiler builds for: v4-time64 when its C library
# has 64-bit time_t (uClibc-ng 1.0.59), else v4. The publish scripts put it in the signed manifest.
platform_of() {
    if printf '#include <features.h>\n' | "$1" -dM -E -x c - 2>/dev/null | grep -q '__UCLIBC_USE_TIME64__'; then
        echo v4-time64
    else
        echo v4
    fi
}
# The uClibc-ng version a compiler links (1.0.59), from its features.h
uclibc_version_of() {
    printf '#include <features.h>\n' | "$1" -dM -E -x c - 2>/dev/null |
        awk '$2 == "__UCLIBC_MAJOR__" { a = $3 } $2 == "__UCLIBC_MINOR__" { b = $3 } $2 == "__UCLIBC_SUBLEVEL__" { c = $3 }
             END { if (a != "") print a "." b "." c }'
}
# The MIPS build's platform ($OUT/platform), for every toolchain: a 2017.05 build into
# build/output must not leave a v4-time64 there (deploy_hub.py trusts it). The static rescue
# hub_util has its own $OUT. Not for a host build: no Hub platform, no OTA manifest.
if [ -n "${CC:-}" ] && [ "$HOST_BUILD" = 0 ]; then
    platform_of "$CC" > "$OUT/platform"
    # the uClibc-ng version, HARMONY_REMOTE_LIBC_ID of these binaries (ota_source.h): the remote's
    # shared-library image must link the same one (scripts/publish_ota.py check_shared_libc)
    uclibc_version_of "$CC" > "$OUT/libc"
    echo "[-] Platform: $(cat "$OUT/platform")"
fi
# Only the MIPS path sets CC and calls check_needed; the remote (ARM) path picks its own toolchain
READELF=""
[ -n "${CC:-}" ] && READELF="${CC%gcc}readelf"

# fails when a binary or library needs other libraries than the listed ones
check_needed() {
    needed=$("$READELF" -d "$1" | grep NEEDED | sed 's/.*\[\(.*\)\]/\1/' | tr '\n' ' ')
    case "$needed" in
        "$2"|"$2""ld-uClibc.so.1 ") ;;
        # a host build: glibc before 2.40 (e.g. Ubuntu 24.04) also links its dynamic loader
        "$2"ld-linux-*.so.[0-9]" ") [ "$HOST_BUILD" = 1 ] || { echo "[!] $1 needs '$needed', not '$2'" >&2; exit 1; } ;;
        *)
            echo "[!] $1 needs '$needed', not '$2'" >&2
            exit 1
            ;;
    esac
}

build_bearssl() {
    BEARSSL_DIR="$BEARSSL_DIR" sh "$SCRIPT_DIR/fetch_bearssl.sh"
    bearssl_commit=$(cat "$BEARSSL_DIR/.bearssl_commit")
    cc_ver=$("$CC" -dumpversion 2>/dev/null || echo unknown)
    stamp="$bearssl_commit $CC $cc_ver $BEARSSL_SONAME $(md5sum < "$BEARSSL_EXPORTS" | cut -c1-32) 2"
    if [ -f "$LIB/$BEARSSL_SONAME" ] && [ "$(cat "$BEARSSL_OUT/stamp" 2>/dev/null)" = "$stamp" ]; then
        return 0
    fi
    echo "[-] Building BearSSL..."
    mkdir -p "$BEARSSL_OUT/pic" "$LIB"
    # the objects only depend on the commit and compiler (one gcc call: far faster than one per file)
    if [ "$(cat "$BEARSSL_OUT/pic/stamp" 2>/dev/null)" != "$bearssl_commit $CC $cc_ver" ]; then
        rm -f "$BEARSSL_OUT"/pic/*
        C_FILES=$(cd "$BEARSSL_DIR" && find src -name '*.c' ! -name 'brssl.c' ! -name 'test_*.c' | sort | sed "s|^|$BEARSSL_DIR/|")
        (cd "$BEARSSL_OUT/pic" && "$CC" -Os -Wall -fPIC -ffunction-sections -fdata-sections \
            -I"$BEARSSL_DIR/inc" -I"$BEARSSL_DIR/src" -c $C_FILES)
        echo "$bearssl_commit $CC $cc_ver" > "$BEARSSL_OUT/pic/stamp"
    fi
    # only the listed names are exported; what they do not reach is dropped
    { echo "{ global:"; grep -v '^#' "$BEARSSL_EXPORTS" | sed '/^$/d; s/$/;/'; echo "local: *; };"; } > "$BEARSSL_OUT/exports.map"
    "$CC" -shared -s -Wl,--gc-sections -Wl,--version-script="$BEARSSL_OUT/exports.map" \
        -Wl,-soname,"$BEARSSL_SONAME" -o "$LIB/$BEARSSL_SONAME" "$BEARSSL_OUT"/pic/*.o
    check_needed "$LIB/$BEARSSL_SONAME" "$LIBC_SO "
    echo "$stamp" > "$BEARSSL_OUT/stamp"
    echo "[+] $BEARSSL_SONAME: $(wc -c < "$LIB/$BEARSSL_SONAME") bytes"
}

# hub_fetch: libc + libbearssl.so.0
build_fetch() {
    build_bearssl
    echo "[-] Building hub_fetch..."
    "$CC" -Wall -Os -s -DNDEBUG -DHUB_BUILD_DATE_UTC=$(date -u +%Y%m%d) -ffunction-sections -fdata-sections \
        -Wl,--gc-sections $NOPIE -Ipayload/source -I"$BEARSSL_DIR/inc" -o "$BIN/hub_fetch" \
        payload/source/hub_fetch.c payload/source/backup_seal.c payload/source/tls_client.c payload/source/http_client.c \
        -L"$LIB" -l:"$BEARSSL_SONAME"
    check_needed "$BIN/hub_fetch" "$BEARSSL_SONAME $LIBC_SO "
}

build_util() {
    echo "[-] Building hub_util..."
    # unused functions are left out (the Wi-Fi code shares http_util.c with hub_daemon).
    # Static so hub_util in hub_ota.tar.gz also runs on an older rootfs (uClibc-ng 1.0.24)
    # during pre-reboot OTA (update.sh apply_kernel6) before rebooting into 1.0.59.
    "$CC" $CFLAGS -UHUB_BUILD_DATE_UTC -DHUB_BUILD_DATE_UTC=$UTIL_DATE -static $OTA_KEY_CFLAGS -Ipayload/source -o "$BIN/hub_util" payload/source/hub_util.c payload/source/flash_image.c payload/source/mfg_id.c payload/source/usb_hid_relay.c payload/source/hub_ntp.c payload/source/ota_verify.c payload/source/tweetnacl.c payload/source/sha256.c payload/source/cJSON.c payload/source/usb_wifi.c payload/source/wifi_config.c payload/source/http_util.c $COMPAT_SRC -lm -lcrypt
    rm -f "$BIN/hub_sync" "$BIN/sync" "$BIN/mknod" "$BIN/register_ehci" "$BIN/eth_fix" \
          "$OUT/hub_sync" "$OUT/sync" "$OUT/mknod" "$OUT/register_ehci" "$OUT/eth_fix" 2>/dev/null || true
    for app in hub_sntp hub_usbwifi; do
        ln -sf hub_util "$BIN/$app"
    done
}

build_sntp() {
    build_util
}

build_daemon() {
    echo "[-] Building hub_daemon..."
    # -DNET_NO_TLS: plain HTTP/TCP in process, TLS through hub_fetch (no BearSSL in here)
    "$CC" $CFLAGS $OTA_KEY_CFLAGS -DNET_NO_TLS -Ipayload/source -o "$BIN/hub_daemon" \
        payload/source/hub_daemon.c \
        payload/source/http_server.c \
        payload/source/http_util.c \
        payload/source/http_auth.c \
        payload/source/http_api_auth.c \
        payload/source/http_oidc.c \
        payload/source/oidc_claims.c \
        payload/source/http_api_activities.c \
        payload/source/http_api_devices.c \
        payload/source/http_api_device_combine.c \
        payload/source/device_combine.c \
        payload/source/http_api_commands.c \
        payload/source/http_api_custom_icons.c \
        payload/source/icon_pack.c \
        payload/source/http_api_network.c \
        payload/source/hub_network_util.c \
        payload/source/wifi_config.c \
        payload/source/http_api_remotes.c \
        payload/source/http_api_ota.c \
        payload/source/http_api_backup.c \
        payload/source/backup_secrets.c \
        payload/source/http_api_system.c \
        payload/source/http_api_ssh_keys.c \
        payload/source/ssh_keys.c \
        payload/source/http_api_plugins.c \
        payload/source/http_api_remote_plugins.c \
        payload/source/remote_plugin_pkg.c \
        payload/source/remote_plugin_catalog.c \
        payload/source/remote_plugin_gateway.c \
        payload/source/plugin_mgr.c \
        payload/source/plugin_ipc.c \
        payload/source/config_store.c \
        payload/source/bt_migrate.c \
        payload/source/remote_map_compact.c \
        payload/source/config_sanitize.c \
        payload/source/orchestrator.c \
        payload/source/orchestrator_queue.c \
        payload/source/sleep_timer.c \
        payload/source/activity_step_file.c \
        payload/source/hub_mqtt.c \
        payload/source/hub_mqtt_topics.c \
        payload/source/hub_mqtt_ha.c \
        payload/source/hub_ws.c \
        payload/source/hub_ntp.c \
        payload/source/resource_cache.c \
        payload/source/cJSON.c \
        payload/source/ir_encoder.c \
        $IR_SRC \
        payload/source/hw_action.c \
        payload/source/device_command.c \
        payload/source/hub_led_ack.c \
        payload/source/hub_led_night.c \
        payload/source/hw_hold.c \
        payload/source/hw_macro.c \
        payload/source/bt_script.c \
        payload/source/ws_server.c \
        payload/source/state_watch.c \
        payload/source/device_state.c \
        payload/source/bt_ack.c \
        payload/source/hub_events.c \
        payload/source/hub_info.c \
        payload/source/hub_mdns.c \
        payload/source/hub_ssdp.c \
        payload/source/hbus_config.c \
        payload/source/hbus_server.c \
        payload/source/hub_cmd.c \
        payload/source/mfg_id.c \
        payload/source/mqtt_client.c \
        payload/source/sha256.c \
        payload/source/ota_verify.c \
        payload/source/tweetnacl.c \
        payload/source/timezone_db.c \
        payload/source/uclibc_static_locks.c \
        payload/source/tls_client.c \
        payload/source/http_client.c \
        payload/source/net_action.c \
        payload/source/key_latency.c \
        payload/source/ha_catalog.c \
        payload/source/ha_bridge.c \
        payload/source/ha_bridge_daemon.c \
        payload/source/ha_command.c \
        payload/source/ha_command_daemon.c \
        payload/source/ota_autocheck.c \
        payload/source/ota_autocheck_daemon.c \
        payload/source/backup_gist.c \
        payload/source/backup_gist_daemon.c \
        payload/source/http_api_backup_gist.c \
        $COMPAT_SRC -lpthread -lm
}




build_btstack() {
    echo "[-] Building hub_btstack..."
    if [ "$HOST_BUILD" = 1 ]; then
        CC="$CC" STRIP="$STRIP" HOST_OUT="$OUT" sh "$SCRIPT_DIR/build_btstack.sh" host
    else
        sh "$SCRIPT_DIR/build_btstack.sh"
    fi
}

build_sync() {
    build_util
}

build_rf() {
    echo "[-] Building hub_rf..."
    RF_SRCS="payload/source/rf_state.c payload/source/rf_spi.c payload/source/rf_keymap.c payload/source/rf_ota.c payload/source/rf_sync.c payload/source/rf_pairing.c payload/source/rf_config_push.c payload/source/rf_button_list.c payload/source/rf_push_queue.c payload/source/rf_pending.c payload/source/rf_help.c payload/source/rf_sleep.c payload/source/rf_step_state.c payload/source/rf_fix.c payload/source/rf_ha.c payload/source/rf_ha_page.c payload/source/rf_ir_push.c payload/source/rf_blob.c payload/source/rf_plugin.c payload/source/ir_tables.c payload/source/ir_tables_builtin.c payload/source/rf_api.c payload/source/rf_main.c payload/source/remote_stock_icons.c payload/source/custom_icon_registry.c payload/source/icon_pack.c payload/source/timezone_db.c payload/source/sha256.c payload/source/ota_verify.c payload/source/tweetnacl.c"
    "$CC" $CFLAGS $OTA_KEY_CFLAGS -Ipayload/source -o "$BIN/hub_rf" $RF_SRCS payload/source/cJSON.c payload/source/uclibc_static_locks.c $COMPAT_SRC -lpthread -lm
}

build_remote() {
    echo "[-] Building remote_ui (ARM)..."
    ARM_CC=""
    ARM_TC_VER="${TOOLCHAIN_VER:-2026.08-1}"
    if [ "$ARM_TC_VER" = "2017.05" ]; then
        ARM_CANDIDATES="$SCRIPT_DIR/toolchains/armv5-eabi--uclibc--stable"
    else
        ARM_CANDIDATES="$SCRIPT_DIR/toolchains/armv5-eabi--uclibc--stable-$ARM_TC_VER"
    fi
    ARM_TC_ROOT=""
    for t in $ARM_CANDIDATES; do
        if [ -d "$t/bin" ]; then
            export PATH="$t/bin:$PATH"
            ARM_TC_ROOT="$t"
            break
        fi
    done
    if [ -z "$ARM_TC_ROOT" ]; then
        echo "[!] No ARM uClibc toolchain for TOOLCHAIN_VER=$ARM_TC_VER in $SCRIPT_DIR/toolchains." >&2
        exit 1
    fi
    echo "[-] ARM toolchain: $(basename "$ARM_TC_ROOT") (TOOLCHAIN_VER=$ARM_TC_VER)"
    ARM_CC="arm-buildroot-linux-uclibcgnueabi-gcc"
    command -v "$ARM_CC" >/dev/null 2>&1 || { echo "[!] $ARM_CC not found in $ARM_TC_ROOT/bin" >&2; exit 1; }
    # the remote image's platform (scripts/publish_ota.py refuses a Hub and remote that disagree)
    mkdir -p "$OUT/remote"
    platform_of "$ARM_CC" > "$OUT/remote/platform"
    # next to the binaries for remote/deploy_remote.py and setup_remote.py (a release bundle has
    # it in bin/ with the rest of build/output/remote)
    mkdir -p "$REPO_ROOT/remote/bin"
    cp -f "$OUT/remote/platform" "$REPO_ROOT/remote/bin/platform"

    mkdir -p "$REPO_ROOT/remote/bin" "$REPO_ROOT/build/output/remote"
    if [ ! -f "$REPO_ROOT/remote/bin/busybox" ]; then
        echo "[-] Building ARM BusyBox for remote deployment..."
        bash "$SCRIPT_DIR/build_busybox.sh" arm
    fi
    echo "[-] Building USB-only text support (excluded from OTA)..."
    "$ARM_CC" -static $NOPIE -Os -s -ffunction-sections -fdata-sections -Wl,--gc-sections -Ipayload/source payload/source/remote_text_support/remote_bidi_v1.c -o "$REPO_ROOT/remote/bin/remote_bidi_v1"
    ${HOSTCC:-cc} -Os -Ipayload/source tools/hebrew/export_font.c -o "$OUT/remote/export_font"
    "$OUT/remote/export_font" "$REPO_ROOT/remote/bin/remote_fonts_v1.bin"
    cp -f "$REPO_ROOT/remote/bin/remote_bidi_v1" "$REPO_ROOT/remote/bin/remote_fonts_v1.bin" "$REPO_ROOT/build/output/remote/"
    echo "[-] Building remote_ui (ARM)..."
    "$ARM_CC" -static $NOPIE -Os -s -Wall -DHARMONY_EXTERNAL_TEXT -ffunction-sections -fdata-sections -Wl,--gc-sections -Ipayload/source -Ipayload/source/remote payload/source/remote/*.c payload/source/remote_stock_icons.c payload/source/mfg_id.c payload/source/timezone_db.c payload/source/cJSON.c payload/source/remote_plugin_pkg.c payload/source/sha256.c payload/source/uclibc_static_locks.c -o "$REPO_ROOT/remote/bin/remote_ui" -lpthread -lm
    echo "[-] Building remote_sync (ARM)..."
    "$ARM_CC" -static $NOPIE -Os -s -Wall payload/source/remote_sync.c -o "$REPO_ROOT/remote/bin/remote_sync"
    # The shared-library builds (remote/bin/shared): they link the uClibc-ng that the remote's
    # Linux 6.18 root file system ships (build/build_rootfs6_remote.sh, from the same
    # TOOLCHAIN_VER), so the RF update is about 90 KB smaller. The Hub sends them only to remotes
    # whose root file system reports that very library version (VERSION_REPORT payload[6],
    # rf_proto.h RF_LIBC_ID; the Hub's own is HARMONY_REMOTE_LIBC_ID, from its toolchain of the
    # same TOOLCHAIN_VER); the static builds above stay for every other remote and for
    # remote/deploy_remote.py. Not with 2017.05: no root file system has its C library.
    # -z now: every symbol is resolved at start, so the remote's installer proves with one start
    # (remote_ui --check) that the library has all of them (it has no symbol versions).
    # remote_sync is not checked by the installer: its callers fall back to sync when it does not
    # start, so a missing library costs nothing there.
    rm -rf "$REPO_ROOT/remote/bin/shared"
    if [ "$ARM_TC_VER" != "2017.05" ]; then
        echo "[-] Building remote_ui and remote_sync (ARM, shared C library)..."
        mkdir -p "$REPO_ROOT/remote/bin/shared"
        # the library version, which the Hub compares with the remote's (RF_LIBC_ID). The Hub's
        # own is in build/output/libc: scripts/publish_ota.py stops when the two differ (the
        # release builds the Hub and the remote in separate jobs)
        uclibc_version_of "$ARM_CC" > "$REPO_ROOT/remote/bin/shared/libc"
        echo "[-] Shared C library of the remote image: uClibc-ng $(cat "$REPO_ROOT/remote/bin/shared/libc")"
        ARM_SHARED_FLAGS="$NOPIE -Os -s -Wall -DHARMONY_EXTERNAL_TEXT -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,--hash-style=sysv -Wl,-z,now"
        "$ARM_CC" $ARM_SHARED_FLAGS -Ipayload/source -Ipayload/source/remote payload/source/remote/*.c payload/source/remote_stock_icons.c payload/source/mfg_id.c payload/source/timezone_db.c payload/source/cJSON.c payload/source/remote_plugin_pkg.c payload/source/sha256.c -o "$REPO_ROOT/remote/bin/shared/remote_ui" -lpthread -lm
        "$ARM_CC" $ARM_SHARED_FLAGS payload/source/remote_sync.c -o "$REPO_ROOT/remote/bin/shared/remote_sync"
        # nothing beyond what the root file system has (its NEEDED check covers the same list)
        for b in remote_ui remote_sync; do
            needed=$(arm-buildroot-linux-uclibcgnueabi-readelf -d "$REPO_ROOT/remote/bin/shared/$b" | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p' | sort | tr '\n' ' ')
            case "$needed" in
                "ld-uClibc.so.1 libc.so.0 "|"libc.so.0 ") ;;
                *) echo "[!] shared $b needs '$needed', more than the remote root file system has" >&2; exit 1 ;;
            esac
        done
    fi
    echo "[-] Packaging remote_ui.ota.gz (binary + scripts)..."
    rm -rf "$REPO_ROOT/build/tmp/remote_ota_pkg"
    mkdir -p "$REPO_ROOT/build/tmp/remote_ota_pkg"
    cp -f "$REPO_ROOT/remote/bin/remote_ui" "$REPO_ROOT/remote/bin/remote_sync" "$REPO_ROOT/build/tmp/remote_ota_pkg/"
    # The scripts are part of the package: a missing one stops the build (the remote's installer
    # would otherwise keep its old copy next to the new remote_ui, with no error anywhere)
    cp -f "$REPO_ROOT/remote/rcS.local" "$REPO_ROOT/remote/init.sh" "$REPO_ROOT/remote/remote_watchdog.sh" "$REPO_ROOT/remote/factory_reset.sh" "$REPO_ROOT/remote/safe_reboot.sh" "$REPO_ROOT/build/tmp/remote_ota_pkg/"
    sed -i 's/\r$//' "$REPO_ROOT/build/tmp/remote_ota_pkg"/*.sh "$REPO_ROOT/build/tmp/remote_ota_pkg"/rcS.local
    # Theme packages. Building them needs a host C compiler and the fonts and icons kept in
    # build/vendor/theme-sources (no download); without them, themes built earlier into
    # build/tmp/remote-themes are used on a developer machine.
    # In CI (CI=true) or with REQUIRE_THEMES=1 a failed theme build stops the build.
    echo "[-] Building remote themes..."
    if ! python3 "$REPO_ROOT/tools/remote_render/build_theme.py" >/dev/null; then
        if [ "${CI:-}" = "true" ] || [ "${REQUIRE_THEMES:-0}" = "1" ]; then
            echo "[!] Theme build failed." >&2
            exit 1
        fi
        echo "[!] Theme build failed; packaging themes from an earlier build, if any (they may not match this build)." >&2
    fi
    # Only the firmware's themes go into the update: a theme without manifest.json (Colourful,
    # Original) or with "bundled": true (their colour variants). A theme whose manifest.json has
    # no "bundled" (Dark, Light) is a plugin only, installed from the remote plugin catalog; it
    # is still built for the screen preview and the simulator. A remote keeps the copy an older
    # update installed (RPLUGIN_OTA_THEME_SYNC_SH only touches the themes of the package).
    rm -rf "$REPO_ROOT/remote/bin/themes"
    if [ -d "$REPO_ROOT/build/tmp/remote-themes" ]; then
        mkdir -p "$REPO_ROOT/remote/bin/themes"
        for theme in "$REPO_ROOT/build/tmp/remote-themes"/*/; do
            [ -d "$theme" ] || continue
            if [ -f "$theme/manifest.json" ] && ! grep -q '"bundled": *true' "$theme/manifest.json"; then
                echo "[-] Theme $(basename "$theme") is a plugin only: not in the remote update"
                continue
            fi
            cp -R "${theme%/}" "$REPO_ROOT/remote/bin/themes/"
        done
        cp -R "$REPO_ROOT/remote/bin/themes" "$REPO_ROOT/build/tmp/remote_ota_pkg/themes"
    fi
    tar -czf "$REPO_ROOT/remote/bin/remote_ui.ota.gz" -C "$REPO_ROOT/build/tmp/remote_ota_pkg" .
    check_remote_ota_size "$REPO_ROOT/remote/bin/remote_ui.ota.gz"
    cp -f "$REPO_ROOT/remote/bin/remote_ui.ota.gz" "$REPO_ROOT/remote/bin/remote_ui" "$REPO_ROOT/remote/bin/remote_sync" "$REPO_ROOT/build/output/remote/"
    # the same package with the shared-library builds (build/deploy_hub.py --stage-remote-ota)
    rm -rf "$REPO_ROOT/build/output/remote/shared"
    rm -f "$REPO_ROOT/remote/bin/remote_ui-shared.ota.gz" "$REPO_ROOT/build/output/remote/remote_ui-shared.ota.gz"
    if [ -d "$REPO_ROOT/remote/bin/shared" ]; then
        cp -f "$REPO_ROOT/remote/bin/shared/remote_ui" "$REPO_ROOT/remote/bin/shared/remote_sync" "$REPO_ROOT/build/tmp/remote_ota_pkg/"
        tar -czf "$REPO_ROOT/remote/bin/remote_ui-shared.ota.gz" -C "$REPO_ROOT/build/tmp/remote_ota_pkg" .
        check_remote_ota_size "$REPO_ROOT/remote/bin/remote_ui-shared.ota.gz"
        cp -f "$REPO_ROOT/remote/bin/remote_ui-shared.ota.gz" "$REPO_ROOT/build/output/remote/"
        cp -R "$REPO_ROOT/remote/bin/shared" "$REPO_ROOT/build/output/remote/shared"
    fi
    rm -rf "$REPO_ROOT/build/output/remote/themes"
    [ -d "$REPO_ROOT/remote/bin/themes" ] && cp -R "$REPO_ROOT/remote/bin/themes" "$REPO_ROOT/build/output/remote/themes"
    rm -rf "$REPO_ROOT/build/tmp/remote_ota_pkg"
}

# Stop-and-wait RF OTA indexes 22-byte chunks with uint16_t (RF_OTA_MAX_BYTES in rf_proto.h).
check_remote_ota_size() {
    local ota="$1"
    local max_bytes=1441770
    local bytes chunks
    bytes=$(wc -c < "$ota" | tr -d '[:space:]')
    chunks=$(( (bytes + 21) / 22 ))
    echo "[-] $(basename "$ota"): $bytes bytes ($chunks / 65535 chunks @ 22 B)"
    if [ "$bytes" -gt "$max_bytes" ]; then
        echo "[!] $(basename "$ota") exceeds the 65535-chunk RF OTA limit ($max_bytes bytes); trim bundled assets or share theme assets via palette_of." >&2
        exit 1
    fi
}


case "$TARGET" in
    remote|elite)
        build_remote
        rm -f "$BUILD_STAMP"
        exit 0
        ;;
    daemon)
        build_daemon
        ;;
    bearssl)
        build_bearssl
        ;;
    fetch|hub_fetch)
        build_fetch
        ;;
    util|hub_util)
        build_util
        ;;
    sntp)
        build_sntp
        ;;
    btstack)
        build_btstack
        ;;
    rf)
        build_rf
        ;;
    apk)
        echo "[-] Building Android APK..."
        cd "$REPO_ROOT/android-app"
        npm run build
        npx cap sync android
        cd android && ./gradlew assembleDebug
        mkdir -p "$OUT"
        cp -f app/build/outputs/apk/debug/app-debug.apk "$OUT/app-debug.apk"
        echo "[+] APK copied to $OUT/app-debug.apk"
        rm -f "$BUILD_STAMP"
        exit 0
        ;;
    hub)
        build_util
        build_daemon
        build_fetch
        build_rf
        ;;
    host)
        build_daemon
        build_fetch
        build_rf
        build_btstack
        ;;
    all)
        build_util
        build_daemon
        build_fetch
        build_rf
        build_btstack
        ;;
    *)
        echo "Unknown target: $TARGET"
        echo "Usage: $0 [all|hub|daemon|util|fetch|bearssl|sntp|btstack|rf|remote|apk|host] (elite = remote)"
        exit 1
        ;;
esac

echo "Copying binaries to build/output..."
# Only what this run built (dropbear and BusyBox are the Linux 6.18 root file system's): a binary
# that an earlier build left in payload/bin is not copied, and its old copy in build/output goes,
# so build/output and MANIFEST.txt describe one build
BUILT=""
for f in hub_util hub_fetch hub_btstack hub_daemon hub_sntp hub_rf hub_usbwifi; do
    if [ -e "$BIN/$f" ] && { [ "$BIN/$f" -nt "$BUILD_STAMP" ] || \
            { [ -L "$BIN/$f" ] && [ "$BIN/$(readlink "$BIN/$f")" -nt "$BUILD_STAMP" ]; }; }; then
        cp -a "$BIN/$f" "$OUT/" 2>/dev/null || cp -f "$BIN/$f" "$OUT/"
        BUILT="$BUILT $f"
    else
        rm -f "$OUT/$f"
    fi
done
rm -f "$BUILD_STAMP"

echo "Updating MANIFEST.txt and FILES..."
cd "$BIN"
if [ -n "$BUILT" ]; then
    if command -v file >/dev/null 2>&1; then
        file $BUILT > FILES
    fi
    ls -l $BUILT | sed -E 's/ [a-zA-Z0-9_-]+ [a-zA-Z0-9_-]+ / root root /' > MANIFEST.txt
    md5sum $BUILT >> MANIFEST.txt
fi

echo "=== Build finished successfully! ==="
ls -lh "$BIN"/hub_* 2>/dev/null || true
