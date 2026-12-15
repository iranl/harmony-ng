#!/usr/bin/env bash
# Verify what a user downloads, outside any checkout. Mutations affect only the extracted copies.
set -euo pipefail
out=$(realpath "$1")
src=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
tar -xzf "$out/Harmony-NG-Linux-$(uname -m).tar.gz"
deb="$out/harmony-ng-desktop-$(dpkg --print-architecture).deb"
dpkg-deb --extract "$deb" deb
test "$(dpkg-deb --field "$deb" Architecture)" = "$(dpkg --print-architecture)"
depends=$(dpkg-deb --field "$deb" Depends)
if grep -Eq 'openssh-client|iproute2|python' <<<"$depends"; then
    echo "Unexpected external tool dependency in $depends" >&2
    exit 1
fi
desktop-file-validate deb/usr/share/applications/*.desktop
udevadm verify deb/usr/lib/udev/rules.d/70-harmony-ng.rules
cmp Harmony-NG/70-harmony-ng.rules deb/usr/lib/udev/rules.d/70-harmony-ng.rules
cmp Harmony-NG/LINUX.md deb/usr/share/doc/harmony-ng-desktop/LINUX.md
for app in harmony-ng-setup harmony-ng-companion; do
    test -x "deb/usr/bin/$app"
    test -s "deb/usr/share/icons/hicolor/scalable/apps/$app.svg"
    cmp "Harmony-NG/$app" "deb/usr/bin/$app"
    "deb/usr/bin/$app" --version
done
diff -qr 'Harmony-NG/Remote files' 'deb/usr/lib/harmony-ng/Remote files'
diff -qr 'Harmony-NG/Hub files' 'deb/usr/lib/harmony-ng/Hub files'
check=(--check-bundle --require-stock-hub --require-stock-remote)
deb/usr/bin/harmony-ng-setup "${check[@]}"
setup=Harmony-NG/harmony-ng-setup
"$setup" "${check[@]}"
reject() {
    local rc=0
    "$setup" "${check[@]}" || rc=$?
    test "$rc" = 1
}
for item in 'Hub files/bin/hub_rf' 'Hub files/tools/bin/busybox' 'Hub files/kernel6/harmony-hub-rootfs.sqfs' 'Remote files/bin/remote_ui'; do
    path="Harmony-NG/$item"
    cp -p "$path" original
    printf 'invalid' >> "$path"
    reject
    mv original "$path"
done
touch 'Harmony-NG/Hub files/www/extra.js'
reject
rm 'Harmony-NG/Hub files/www/extra.js'
touch 'Harmony-NG/Remote files/bin/extra'
reject
rm 'Harmony-NG/Remote files/bin/extra'
mv 'Harmony-NG/Hub files/VERSION' original
reject
mv original 'Harmony-NG/Hub files/VERSION'
"$setup" "${check[@]}"
for mode in --check-usb --check-remote-usb; do
    rc=0
    "$setup" --preview "$mode" || rc=$?
    test "$rc" = 2
done
dbus-run-session -- "$src/smoke.sh" "$work/Harmony-NG" "$out/screens"
