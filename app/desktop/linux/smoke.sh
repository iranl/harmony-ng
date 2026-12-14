#!/usr/bin/env bash
# Dedicated software-rendered X11 and native Wayland desktops. No real USB devices.
set -euo pipefail
cd "$(dirname "$0")"
root=$(realpath "$1")
out=$(realpath -m "$2")
standalone=${3:-}
case "$standalone" in
    '') programs=(harmony-ng-setup harmony-ng-companion); companion=harmony-ng-companion ;;
    --standalone) programs=(harmony-ng-companion-app); companion=harmony-ng-companion-app ;;
    *) echo "Unexpected test mode" >&2; exit 2 ;;
esac
mkdir -p "$out"
unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET
export LIBGL_ALWAYS_SOFTWARE=1
export XDG_RUNTIME_DIR
XDG_RUNTIME_DIR=$(mktemp -d)
compositor=''
app=''
cleanup() {
    local status=$?
    if ((status != 0)); then
        tail -n 40 "$XDG_RUNTIME_DIR"/*.log >&2 || true
    fi
    for pid in "$app" "$compositor"; do
        if [[ -n "$pid" ]]; then
            kill "$pid" 2>/dev/null || true
            wait "$pid" 2>/dev/null || true
        fi
    done
    rm -rf "$XDG_RUNTIME_DIR"
}
trap cleanup EXIT

validate_image() {
    /usr/bin/python3 - "$1" <<'PY'
from PIL import Image
import sys
image = Image.open(sys.argv[1]).convert("RGB")
assert min(image.size) >= 430, image.size
pixels = list(image.resize((320, 220)).getdata())
assert sum(b > 150 and g > 90 and r < 120 for r, g, b in pixels) >= 8, "no blue controls"
assert sum(min(pixel)>135 for pixel in pixels) >= 8, "no text"
PY
}
for program in "${programs[@]}"; do
    xvfb-run -a -s '-screen 0 1440x950x24' bash -ec '
        "$1" --preview >"$XDG_RUNTIME_DIR/x11.log" 2>&1 &
        pid=$!
        trap "kill $pid 2>/dev/null || true" EXIT
        win=$(timeout 25s xdotool search --sync --onlyvisible --name Harmony-NG | head -1)
        if [[ -n $3 ]]; then
            xprop -id "$win" WM_CLASS | grep -Fq "io.github.avias8.harmonyng.companion"
        fi
        test -n "$win"
        xdotool mousemove 4 4
        sleep 2
        kill -0 "$pid"
        import -window "$win" "$2"
    ' -- "$root/$program" "$out/$program-x11.png" "$standalone"
    validate_image "$out/$program-x11.png"
done
if [[ -z $standalone ]]; then
    HNG_ISOLATED_DISPLAY=1 xvfb-run -a -s '-screen 0 1440x950x24' \
        python3 -B test_setup.py "$root/harmony-ng-setup" "$out/walkthrough"
fi
HNG_ISOLATED_DISPLAY=1 xvfb-run -a -s '-screen 0 1440x950x24' \
    python3 -B test_companion.py "$root/$companion" "$out/loopback"

printf 'xwayland disable\noutput HEADLESS-1 resolution 1280x820\n' > "$XDG_RUNTIME_DIR/sway.conf"
WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman \
    sway -c "$XDG_RUNTIME_DIR/sway.conf" >"$XDG_RUNTIME_DIR/sway.log" 2>&1 &
compositor=$!
for attempt in {1..100}; do
    for socket in "$XDG_RUNTIME_DIR"/wayland-*; do
        if [[ -S "$socket" ]]; then
            export WAYLAND_DISPLAY
            WAYLAND_DISPLAY=$(basename "$socket")
            break 2
        fi
    done
    kill -0 "$compositor"
    sleep .1
done
test -n "$WAYLAND_DISPLAY"
for program in "${programs[@]}"; do
    "$root/$program" --preview >"$XDG_RUNTIME_DIR/wayland.log" 2>&1 &
    app=$!
    for attempt in {1..12}; do
        sleep 1
        kill -0 "$app"
        grim "$out/$program-wayland.png"
        if validate_image "$out/$program-wayland.png" 2>/dev/null; then
            break
        fi
    done
    validate_image "$out/$program-wayland.png"
    if [[ -n $standalone ]]; then
        swaymsg -s "$(find "$XDG_RUNTIME_DIR" -name 'sway-ipc.*.sock' -print -quit)" -t get_tree \
            | grep -F 'io.github.avias8.harmonyng.companion' >/dev/null
    fi
    kill "$app"
    wait "$app" || true
    app=''
    sleep .3
done
