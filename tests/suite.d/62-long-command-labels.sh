# End-to-end long command names, independent of the text-appearance/scrolling PR.
(
set -euo pipefail
cd "$REPO_ROOT"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export TMPDIR="$work"
. "$SCRIPT_DIR/remote_test_srcs.sh"
gcc -O2 -shared -fPIC tests/mock_hardware/mock_hardware.c -ldl -o "$work/mock.so"
mkdir -p "$work/objects" "$work/hub/data/harmony/config" "$work/rem/data" "$work/exact/data"
for f in "${REMOTE_TEST_SRCS[@]}"; do
    gcc -O2 -Wall -Ipayload/source -Ipayload/source/remote -c "$f" -o "$work/objects/${f##*/}.o"
done
objects=("$work/objects/"*.o)
gcc -O2 -Ipayload/source -Ipayload/source/remote tests/test_remote_command_tail_exact.c "${objects[@]}" -lpthread -lm -o "$work/exact-test"
HARMONY_MOCK_DIR="$work/exact" LD_PRELOAD="$work/mock.so" "$work/exact-test"
rf_sources=$(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' build/compile_all.sh)
gcc -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -include sys/stat.h -include time.h -Dmain=hub_rf_main -Ipayload/source -o "$work/push" tests/test_rf_push_hebrew_labels.c $rf_sources payload/source/cJSON.c -lpthread -lm
HARMONY_MOCK_DIR="$work/hub" LD_PRELOAD="$(gcc -print-file-name=libasan.so):$work/mock.so" "$work/push" "$work/commands"
gcc -O2 -Ipayload/source -Ipayload/source/remote tests/test_long_command_remote.c "${objects[@]}" -Wl,--wrap=get_monotonic_ms,--wrap=rf_send_frame,--wrap=ui_label -lpthread -lm -o "$work/remote"
HARMONY_MOCK_DIR="$work/rem" LD_PRELOAD="$work/mock.so" "$work/remote" "$work/commands" "$work/taps"
gcc -O2 -ffunction-sections -fdata-sections -Ipayload/source tests/test_hub_command_utf8.c payload/source/cJSON.c -DCHECK_LONG_QUEUE tests/long_command_queue.c -Wl,--gc-sections,--wrap=rf_get_devices_cache,--wrap=rf_devices_cache_lock,--wrap=rf_devices_cache_unlock,--wrap=get_remote_device_screen_button_ref -lpthread -lm -o "$work/resolve"
"$work/resolve" --long "$work/taps"
)
