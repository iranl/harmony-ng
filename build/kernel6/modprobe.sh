#!/bin/sh
# /cache/kernel6/modprobe.sh: modprobe for the Linux 6.18 Hub system, installed as /sbin/modprobe
# and as the kernel's on-demand loader (/proc/sys/kernel/modprobe). The BusyBox on the Hubs has
# the small modprobe, which loads by trial and retry and does not follow a symlinked directory.
# This one uses modules.dep (dependencies, deepest first) and modules.alias (the kernel asks for
# aliases such as tty-ldisc-15 or net-pf-31).
# modules.dep also lists the modules of the kernel module packages (USB storage, USB Wi-Fi:
# docs/KERNEL_PACKAGES.md): such a module loads from its package when that is installed for this
# root file system's kernel build (/cache/kernel6/pkg/<build>/<package>/modules/<path>).
#
#   modprobe [-q] [-r] [--] <module or alias> [param=value ...]
#
# IPv6 is opt-in: it loads only when the marker $F exists (plugin_mgr.c writes it for a plugin whose
# manifest "needs" ipv6). Without it a request for ipv6 (net-pf-10: the kernel asks on every
# socket(AF_INET6), wpa_supplicant makes one at each Wi-Fi key) fails at once, before modules.dep is
# read, and a module that needs ipv6's symbols (bridge.ko on the Hub Pro 2400) gets it loaded with
# disable=1: the symbols, nothing registered, no addresses. That holds until the next boot, since
# bridge keeps it loaded. With the marker, ipv6_up below loads it.
D=${MODPROBE_DIR:-/lib/modules/$(uname -r)}  # MODPROBE_DIR: tests
P=${MODPROBE_LOADED:-/proc/modules}  # MODPROBE_LOADED: tests (the host has its own modules)
F=${MODPROBE_IPV6_FLAG:-/data/harmony/ipv6}  # the IPv6 marker; tests name another
S=${MODPROBE_SYS:-/sys/module}  # tests
C=${MODPROBE_SYSCTL:-/proc/sys/net/ipv6}  # tests
K=${MODPROBE_KPKG:-/usr/lib/kernel6}  # MODPROBE_KPKG: tests (kpkg.build, kpkg.index)
KP=${MODPROBE_PKGS:-/cache/kernel6/pkg}  # MODPROBE_PKGS: tests
B=$(cat "$K/kpkg.build" 2>/dev/null)
q=0
r=0
while [ $# -gt 0 ]; do
    case "$1" in
        -q) q=1 ;;
        -r) r=1 ;;
        -qr|-rq) q=1; r=1 ;;
        --) shift; break ;;
        -*) ;;
        *) break ;;
    esac
    shift
done
name=$1
[ -n "$name" ] || exit 1
shift
say() { [ $q = 1 ] || echo "modprobe: $*" >&2; }

if [ $r = 0 ]; then
    case "$name" in
        ipv6|net-pf-10|net-pf-10-*)
            [ -e "$F" ] || { say "ipv6 is off: no plugin needs it ($F)"; exit 1; }
            # loaded already, also with disable=1 (then IPv6 comes at the next boot)
            [ -d "$S/ipv6" ] && exit 0
            name=ipv6 ;;
    esac
fi

# ipv6_up <ipv6.ko>: IPv6 with addresses that do not carry the MAC. Loaded with IPv6 off on every
# interface; then each interface (and the default for later ones) gets random addresses
# (addr_gen_mode 3, not the EUI-64 of the MAC; the kernel draws a new secret per interface, so they
# change at each boot and when a USB adapter comes back); then IPv6 goes on. The sysctls exist only once the
# module is loaded, so nothing can come up between the two with the MAC's address.
ipv6_up() {
    insmod "$1" disable_ipv6=1 || return 1
    for c in "$C/conf/default" "$C"/conf/* "$C/conf/all"; do
        [ -f "$c/addr_gen_mode" ] && echo 3 2>/dev/null > "$c/addr_gen_mode"
    done
    for c in "$C/conf/default" "$C"/conf/* "$C/conf/all"; do
        [ -f "$c/disable_ipv6" ] && echo 0 2>/dev/null > "$c/disable_ipv6"
    done
    return 0
}

# the file of a module modules.dep names: the root file system's, else its installed package's
modfile() {
    if [ -f "$D/$1" ]; then echo "$D/$1"; return 0; fi
    [ -n "$B" ] || return 1
    _p=$(awk -v m="$1" '$2 == m { print $1; exit }' "$K/kpkg.index" 2>/dev/null)
    [ -n "$_p" ] && [ -f "$KP/$B/$_p/modules/$1" ] || return 1
    echo "$KP/$B/$_p/modules/$1"
}

# module file for a name (dashes and underscores are the same). One awk pass: the loop with tr
# and basename per line took 2.3 s for a name not there, and the kernel asks for those on
# every socket() of a family it lacks (net-pf-10, IPv6): each Wi-Fi key wpa_supplicant set
# waited for it, 20 s from association to the connection.
modpath() {
    awk -v n="$1" 'BEGIN { gsub("-", "_", n) }
        { f = $1; sub(":.*", "", f); sub(".*/", "", f); sub("\\.ko$", "", f); gsub("-", "_", f)
          if (f == n) { print; found = 1; exit } }
        END { exit !found }' "$D/modules.dep"
}

line=$(modpath "$name")
if [ -z "$line" ]; then
    # alias: modules.alias lines are "alias <glob> <module>". Only the lines starting with the
    # name's leading word (net, tty, usb, ...) go through the glob match: all ~700 took 0.5 s.
    pre=${name%%[!A-Za-z0-9_]*}
    mod=$(grep "^alias $pre" "$D/modules.alias" | while read -r a pat m; do
        case "$name" in $pat) echo "$m"; break ;; esac
    done)
    [ -n "$mod" ] && line=$(modpath "$mod")
fi
[ -n "$line" ] || { say "module '$name' not found"; exit 1; }

if [ $r = 1 ]; then
    rmmod "$(basename "${line%%:*}" .ko)" || exit $?
    # then its needs that nothing else uses any more, as modprobe -r does (after a USB Wi-Fi
    # adapter: rtw88_usb, rtw88_core, the mt76 modules). In the order modules.dep lists them,
    # each one's count read again from the loaded list: the ones before it may have used it.
    for m in ${line#*:}; do
        n=$(basename "$m" .ko | tr - _)
        awk -v n="$n" '$1 == n && $3 == 0 { f = 1 } END { exit !f }' "$P" 2>/dev/null && rmmod "$n" 2>/dev/null
    done
    exit 0
fi
# the module last, its needs first (modules.dep lists the deepest last)
deps=$(echo ${line#*:} | tr ' ' '\n' | awk '{a[NR]=$0} END {for (i=NR; i>0; i--) print a[i]}')
# every file first: a module of a package that is not installed loads nothing
for m in $deps "${line%%:*}"; do
    n=$(basename "$m" .ko | tr - _)
    grep -q "^$n " "$P" && continue
    modfile "$m" > /dev/null && continue
    _p=$(awk -v m="$m" '$2 == m { print $1; exit }' "$K/kpkg.index" 2>/dev/null)
    if [ -n "$_p" ]; then
        say "$name: in the $_p package, which is not installed (update.sh kpkg-install $_p)"
    else
        say "$m not found"
    fi
    exit 1
done
for m in $deps "${line%%:*}"; do
    n=$(basename "$m" .ko | tr - _)
    grep -q "^$n " "$P" && continue
    f=$(modfile "$m")
    if [ "$n" = ipv6 ]; then
        # the module asked for (the marker is there), or a need of another module
        if [ -e "$F" ]; then
            ipv6_up "$f"
        else
            insmod "$f" disable=1
        fi || { say "insmod $m failed"; exit 1; }
        continue
    fi
    if [ "$m" = "${line%%:*}" ]; then
        insmod "$f" "$@"
    else
        insmod "$f"
    fi || { say "insmod $m failed"; exit 1; }
done
exit 0
