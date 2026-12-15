# A reviewed v4 touchscreen update only. This runs after the owner check,
# backup verification and hash validation of the complete staging tree.
# Do not stop the current UI or feed a partial installation to the launcher.
set -e
umask 077
base=/data/.hng-update
old=$base/previous
bb=/data/busybox
cd "$base"
test ! -L "$base"
test -f rcS.local
test ! -L rcS.local
test -f remote_ui
test -f /etc/init.d/rcS.local
test -d /data/themes
test ! -L /data/themes
test ! -L /etc/init.d
test ! -L /etc/init.d/rcS.local
test ! -e /etc/init.d/.hng-rcS.new
test ! -L /etc/init.d/.hng-rcS.new
test ! -e /etc/init.d/.hng-rcS.old
test ! -L /etc/init.d/.hng-rcS.old
"$bb" mkdir -m 700 "$old"
"$bb" mkdir -m 700 "$old/themes"
files="remote_watchdog.sh safe_reboot.sh factory_reset.sh init.sh dropbear dropbearkey scp remote_sync remote_ui busybox"
# The reviewed 4.0.2 ZIP has neither file. Newer builds need both before
# the UI can start. Include both in the same rollback as the other files.
if [ -e remote_bidi_v1 ] || [ -e remote_fonts_v1.bin ]; then
    files="remote_fonts_v1.bin remote_bidi_v1 $files"
fi
themes="themes/colourful themes/dark themes/light"
rollback() {
    trap - EXIT
    # Continue with the other originals even if one restoration fails.
    set +e
    if [ -f /etc/init.d/.hng-rcS.old ]; then
        if [ -f /etc/init.d/.hng-rcS.new ]; then
            "$bb" rm -f /etc/init.d/.hng-rcS.old
        else
            "$bb" mv -f /etc/init.d/.hng-rcS.old /etc/init.d/rcS.local
        fi
    fi
    "$bb" rm -f /etc/init.d/.hng-rcS.new
    for name in $files; do
        # Only roll back a completed rename. Until then the original name
        # and the saved link may refer to the very same inode.
        if [ ! -e "$name" ]; then
            if [ -f "$old/$name" ]; then
                "$bb" mv -f "$old/$name" "/data/$name"
            else
                "$bb" mv "/data/$name" "$name"
            fi
        fi
    done
    for name in $themes; do
        if [ ! -e "$base/$name" ] && [ -d "/data/$name" ]; then
            "$bb" mv "/data/$name" "$base/$name"
        fi
        if [ -d "$old/$name" ]; then
            if [ ! -e "/data/$name" ]; then "$bb" mv "$old/$name" "/data/$name"; fi
        fi
    done
    "$bb" sync
    exit 1
}
# Validate the complete inventory before the first rename. Capture old
# inodes with exclusive hard links, never from partially copied data.
for name in $files; do
    test -f "$name"
    test ! -L "$name"
    test ! -L "/data/$name"
    if [ -e "/data/$name" ]; then
        test -f "/data/$name"
        "$bb" ln "/data/$name" "$old/$name"
    fi
    if [ "$name" = remote_fonts_v1.bin ]; then
        "$bb" chmod 644 "$name"
    else
        "$bb" chmod 755 "$name"
    fi
done
for name in $themes; do
    test -d "$name"
    test ! -L "$name"
    test ! -L "/data/$name"
    if [ -e "/data/$name" ]; then test -d "/data/$name"; fi
done
# Use the known working BusyBox even after its replacement is installed.
# A separate link is needed while the original binary is rolled back.
"$bb" mkdir -m 700 "$old/tools"
"$bb" ln /data/busybox "$old/tools/busybox"
bb=$old/tools/busybox
trap '' HUP
trap rollback EXIT
"$bb" cp rcS.local /etc/init.d/.hng-rcS.new
"$bb" chmod 755 /etc/init.d/.hng-rcS.new
"$bb" ln /etc/init.d/rcS.local /etc/init.d/.hng-rcS.old
for name in $themes; do
    if [ -d "/data/$name" ]; then "$bb" mv "/data/$name" "$old/$name"; fi
    "$bb" mv "$name" "/data/$name"
done
for name in $files; do "$bb" mv -f "$name" "/data/$name"; done
"$bb" mv -f /etc/init.d/.hng-rcS.new /etc/init.d/rcS.local
"$bb" sha256sum -c - >/dev/null
/bin/sh -n /etc/init.d/rcS.local
/bin/sh -n /data/safe_reboot.sh
/data/busybox true
"$bb" sync
"$bb" touch committed
trap - EXIT
"$bb" rm -f /etc/init.d/.hng-rcS.old
"$bb" sync
