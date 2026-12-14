#!/usr/bin/env bash
# Run on a test account, with the Freedesktop Platform installed for this user.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
out=$(realpath "$1")
native=$(realpath "$2")
arch=$(uname -m)
app=io.github.avias8.harmonyng.companion
command=harmony-ng-companion-app
deb="$out/harmony-ng-companion-$(dpkg --print-architecture).deb"
bundle="$out/Harmony-NG-Companion-$arch.flatpak"
test "$(dpkg-deb --field "$deb" Architecture)" = "$(dpkg --print-architecture)"
test "$(dpkg-deb --field "$deb" Package)" = harmony-ng-companion
versions=$(cd "$src" && python3 -B -c 'import os, package_companion as c
print(*c.versions(os.getenv("HNG_COMPANION_PREVIEW")))')
read -r version deb_version <<<"$versions"
test "$(dpkg-deb --field "$deb" Version)" = "$deb_version"
if [[ -n ${HNG_COMPANION_PREVIEW:-} ]]; then
    dpkg --compare-versions "$deb_version" gt "${deb_version%~*}~preview$((HNG_COMPANION_PREVIEW - 1))"
    dpkg --compare-versions "$deb_version" lt "${deb_version%~*}"
fi
depends=$(dpkg-deb --field "$deb" Depends)
if grep -Eq 'udev|iproute2|openssh|python|harmony-ng-desktop' <<<"$depends"; then
    echo "Unexpected Setup dependency in $depends" >&2
    exit 1
fi
work=$(mktemp -d)
installed=0
cleanup() {
    if ((installed)); then
        flatpak --user uninstall --noninteractive -y "$app//beta"
    fi
    rm -rf "$work"
}
trap cleanup EXIT
cd "$work"
dpkg-deb --extract "$deb" deb
dpkg-deb --control "$deb" control
test -z "$(find control -type f ! -name control ! -name md5sums -print)"
# The standalone Debian payload has no maintainer scripts or Setup components.
printf '%s\n' "bin/$command" "share/applications/$app.desktop" \
    "share/doc/harmony-ng-companion/copyright" \
    "share/icons/hicolor/"{64x64,128x128}"/apps/$app.png" \
    "share/icons/hicolor/scalable/apps/$app.svg" \
    "share/metainfo/$app.metainfo.xml" | sort >expected
(cd deb/usr && find . ! -type d -printf '%P\n' | sort) | diff -u expected -
test -z "$(find deb -mindepth 1 -maxdepth 1 ! -name usr -print)"
cmp "$native" "deb/usr/bin/$command"
test "$("deb/usr/bin/$command" --version)" = "Harmony-NG Companion $version"
grep -Fq "version=\"$version\"" "deb/usr/share/metainfo/$app.metainfo.xml"
"deb/usr/bin/$command" --help | grep -F "$command"
desktop-file-validate "deb/usr/share/applications/$app.desktop"
appstreamcli validate --strict --no-net "deb/usr/share/metainfo/$app.metainfo.xml"
dbus-run-session -- "$src/smoke.sh" "$work/deb/usr/bin" "$out/screens/deb" --standalone

# Keep the caller's installed apps untouched. The Flatpak test also runs with a
# fresh HOME in the HTTP fixture, so preserve its user installation path.
export FLATPAK_USER_DIR="${FLATPAK_USER_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/flatpak}"
if flatpak --user info "$app//beta" >/dev/null 2>&1; then
    echo "Use a disposable test account without an installed Companion beta." >&2
    exit 1
fi
flatpak --user install --noninteractive -y "$bundle"
installed=1
location=$(flatpak --user info --show-location "$app//beta")
cmp "$native" "$location/files/bin/$command"
cmp "deb/usr/share/metainfo/$app.metainfo.xml" "$location/files/share/metainfo/$app.metainfo.xml"
test -s "$location/files/share/app-info/xmls/$app.xml.gz"
test -z "$(find "$location/files/bin" ! -type d ! -name "$command" -print)"
flatpak --user info --show-permissions "$app//beta" > permissions
cat permissions
python3 - <<'PY'
from configparser import ConfigParser
cfg = ConfigParser(interpolation=None)
cfg.read("permissions")
assert cfg.sections() == ["Context"]
expected = {"shared": {"network", "ipc"}, "sockets": {"wayland", "fallback-x11"}, "devices": {"dri"}}
actual = {key: set(value.strip(";").split(";")) for key, value in cfg["Context"].items()}
# Older Flatpak includes the implied X11 flag with fallback-x11.
if "fallback-x11" in actual["sockets"]:
    actual["sockets"].discard("x11")
assert actual == expected, actual
PY
mkdir launcher
printf '#!/bin/bash\nexec flatpak run --die-with-parent --user --branch=beta %s "$@"\n' "$app" > "launcher/$command"
chmod +x "launcher/$command"
test "$("launcher/$command" --version)" = "Harmony-NG Companion $version"
"launcher/$command" --help | grep -F "$command"
dbus-run-session -- "$src/smoke.sh" "$work/launcher" "$out/screens/flatpak" --standalone
