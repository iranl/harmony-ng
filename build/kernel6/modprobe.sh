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
D=${MODPROBE_DIR:-/lib/modules/$(uname -r)}  # MODPROBE_DIR: tests
P=${MODPROBE_LOADED:-/proc/modules}  # MODPROBE_LOADED: tests (the host has its own modules)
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
    if [ "$m" = "${line%%:*}" ]; then
        insmod "$f" "$@"
    else
        insmod "$f"
    fi || { say "insmod $m failed"; exit 1; }
done
exit 0
