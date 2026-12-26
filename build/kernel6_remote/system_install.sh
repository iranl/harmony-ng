#!/bin/sh
# install.sh of a remote system bundle (build/build_remote_system.sh): the matched Linux 6.18 kernel
# and root file system, received over RF by remote_ui (payload/source/remote/remote_system.c).
# It travels in the bundle, so a newer release brings its own rules.
#
#   sh install.sh check <dir>   can this bundle go on this remote? Changes nothing. 0, else the
#                               reason (RF_SYS_ERR_*, rf_proto.h) as exit status
#   sh install.sh apply <dir>   installs it and restarts the remote
#
# The order keeps kernel and root file system together over a cut at any point: the root file
# system waits as rootfs.sqfs.staged with the MD5 of its kernel, the kernel is written, then the
# staged image becomes rootfs.sqfs.new. /kernel6/init takes a staged image only when its kernel is
# in place. The previous kernel stays as kernel.old: init writes it back together with
# rootfs.sqfs.old when nobody confirmed the new system (remote_ui does, on the Hub's first frame).
K="${SYS_K:-/mnt/data/kernel6}"
UBI="${SYS_UBI:-/sys/class/ubi}"
DEV="${SYS_DEV:-/dev}"
B="${SYS_BUSYBOX:-$K/busybox}"
REBOOT="${SYS_REBOOT:-reboot}"
D="$2"
PATH="$PATH:/data"

ERR_BUNDLE=1 ERR_SYSTEM=2 ERR_UBOOTNG=3 ERR_UNCONFIRMED=4 ERR_VOLUME=5 ERR_SPACE=6

say() { echo "system: $*"; }
refuse() { say "$2"; exit "$1"; }
md5() { $B md5sum < "$1" | $B cut -d' ' -f1; }
size_of() { $B wc -c < "$1" | $B tr -d ' '; }
# device of a UBI volume by name, and the bytes it holds
vol() {
    for v in "$UBI"/ubi0_*; do
        [ "$($B cat "$v/name" 2>/dev/null)" = "$1" ] && echo "${v##*/}" && return
    done
}
uimage_name() { $B dd if="$1" bs=64 count=1 2>/dev/null | $B dd bs=1 skip=32 count=32 2>/dev/null | $B tr -d '\000'; }

# Where the 6.18 kernel lives: "linux" when "kernel" holds U-Boot-NG, else "kernel"
KV=$(vol kernel)
[ -n "$KV" ] || refuse $ERR_VOLUME "no \"kernel\" volume"
case "$(uimage_name "$DEV/$KV")" in
U-Boot-NG*) NG=1; KV=$(vol linux); [ -n "$KV" ] || refuse $ERR_VOLUME "U-Boot-NG without a \"linux\" volume" ;;
*) NG=0 ;;
esac

check() {
    for f in uImage rootfs.sqfs init usb_gadget.sh MD5SUMS; do
        [ -s "$D/$f" ] || refuse $ERR_BUNDLE "$f is missing"
    done
    (cd "$D" && $B md5sum -c MD5SUMS >/dev/null 2>&1) || refuse $ERR_BUNDLE "a file is damaged"
    case "$(uimage_name "$D/uImage")" in Linux-6.*) ;; *) refuse $ERR_BUNDLE "uImage is not a Linux 6 kernel" ;; esac
    [ -f "$K/init" ] && [ -f "$K/rootfs.sqfs" ] || refuse $ERR_SYSTEM "not a Linux 6.18 remote"
    # an init that does not know the U-Boot-NG volumes would write the stock kernel over U-Boot-NG
    if [ $NG = 1 ] && { [ ! -s "$D/layout.sh" ] || ! $B grep -q ubootng "$D/init"; }; then
        refuse $ERR_UBOOTNG "this remote has U-Boot-NG, the bundle does not support it"
    fi
    [ ! -f "$K/rootfs.unconfirmed" ] || refuse $ERR_UNCONFIRMED "the running system is not confirmed yet"
    [ "$(size_of "$D/uImage")" -le "$($B cat "$UBI/$KV/data_bytes")" ] || refuse $ERR_VOLUME "the kernel is larger than its volume"
    # the staged root file system, the old kernel and some room for the settings
    need=$(( ($(size_of "$D/rootfs.sqfs") + $($B cat "$UBI/$KV/data_bytes")) / 1024 + 2048 ))
    free=$($B df -Pk "$K" | $B tail -n 1 | $B awk '{print $4}')
    [ "$free" -ge "$need" ] || refuse $ERR_SPACE "$free KB free, $need KB needed"
}

# $1 image: into the kernel volume, read back; three tries
write_kernel() {
    want=$(md5 "$1") size=$(size_of "$1") i=0
    while [ $i -lt 3 ]; do
        if $B ubiupdatevol "$DEV/$KV" "$1" &&
           [ "$($B head -c "$size" "$DEV/$KV" | $B md5sum | $B cut -d' ' -f1)" = "$want" ]; then return 0; fi
        i=$((i + 1))
    done
    return 1
}

# kernel.old only when this run saved it: one kept by an earlier failed kernel write is the last
# good kernel on the remote
undo() {
    rm -f "$K/rootfs.sqfs.staged" "$K/rootfs.staged.kernel" "$K/system.rf"
    [ "$saved" = 1 ] && rm -f "$K/kernel.old" "$K/kernel.old.md5"
    rm -rf "$D"
    sync
}

apply() {
    (check) || { rc=$?; rm -rf "$D"; exit $rc; }
    rm -f "$K/rootfs.sqfs.new" "$K/rootfs.sqfs.failed" "$K/system.rf"
    saved=0
    if [ -s "$K/kernel.old" ] && [ "$(md5 "$K/kernel.old")" = "$($B cat "$K/kernel.old.md5" 2>/dev/null)" ] &&
       ! $B head -c 64 "$DEV/$KV" >/dev/null 2>&1; then
        # UBI does not read a volume whose update was cut: the kernel kept by that failure stays
        say "the kernel volume cannot be read: the kept kernel.old stays"
    else
        # the whole running kernel volume (a kernel and what an update left behind it)
        saved=1
        $B cat "$DEV/$KV" > "$K/kernel.old" && md5 "$K/kernel.old" > "$K/kernel.old.md5" ||
            { undo; refuse $ERR_SPACE "the running kernel was not saved"; }
    fi
    # init first: the new one runs with the old kernel too, and it is what takes a staged image.
    # All copies flushed before the first rename: UBIFS does not write a file's data out on a
    # rename, and a cut could leave an empty /kernel6/init
    names=
    for f in usb_gadget.sh layout.sh init; do
        [ -s "$D/$f" ] || continue
        { cp "$D/$f" "$K/$f.tmp" && chmod 755 "$K/$f.tmp"; } || { undo; refuse $ERR_SPACE "$f was not written"; }
        names="$names $f"
    done
    sync
    for f in $names; do
        mv -f "$K/$f.tmp" "$K/$f" || { undo; refuse $ERR_SPACE "$f was not written"; }
    done
    { mv -f "$D/rootfs.sqfs" "$K/rootfs.sqfs.staged" &&
      echo "$(md5 "$D/uImage") $(size_of "$D/uImage")" > "$K/rootfs.staged.kernel"; } ||
        { undo; refuse $ERR_SPACE "the root file system was not staged"; }
    sync
    if ! write_kernel "$D/uImage"; then
        say "the kernel was not written, the old one goes back"
        # a failure here too: keep kernel.old, /kernel6/init and the USB installer can use it
        write_kernel "$K/kernel.old" && undo
        exit $ERR_VOLUME
    fi
    : > "$K/system.rf"
    mv -f "$K/rootfs.sqfs.staged" "$K/rootfs.sqfs.new"
    rm -f "$K/rootfs.staged.kernel"
    rm -rf "$D"
    sync
    say "installed, restarting"
    $REBOOT
}

case "$1" in
check) check ;;
apply) apply ;;
*) echo "usage: install.sh check|apply <dir>" >&2; exit 64 ;;
esac
