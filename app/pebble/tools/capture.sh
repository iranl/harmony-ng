#!/bin/sh
# Use the same PBW a user installs. All inputs go through Pebble's QEMU button interface.
set -eu
export PEBBLE_EMULATOR="$1" SDL_VIDEODRIVER=dummy
mkdir -p store/screenshots
button() {
    pebble emu-button click "$1"
    sleep 0.45
}
shot() {
    pebble screenshot --no-open "store/screenshots/${PEBBLE_EMULATOR}_$1.png"
}
pebble install --emulator "$1"
sleep 3
button down
button select
shot activities
button select
shot remote
button select
shot volume
button back
button down
button select
button down
button select
shot playback
button back
button back
button down
button select
shot navigate
pebble emu-button click --duration 610 down
pebble screenshot --no-open "build/${PEBBLE_EMULATOR}_hold.png"
