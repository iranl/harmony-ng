# Remote: Home Assistant devices from the Hub (docs/HARMONY_RF_PROTOCOL.md 5.3): the capability
# byte, the push's kinds and texts, save and reload, the device page's sliders and selects, the
# bridge away
. "$SCRIPT_DIR/remote_test_srcs.sh"
build_test -Wall -O2 -fsanitize=address -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_remote_ha" "$SCRIPT_DIR/test_remote_ha.c" \
    "${REMOTE_TEST_SRCS[@]}" -Wl,--wrap=rf_send_frame,--wrap=fb_draw_text_aa,--wrap=resolve_button_icon,--wrap=blit_png_file,--wrap=blit_png_file_faded,--wrap=fb_can_animate -lpthread -lm
REMOTE_HA_DIR=$(mktemp -d)
ASAN_PRELOAD=$(ldd "$BUILD_DIR/test_remote_ha" 2>/dev/null | grep libasan | awk '{print $3}' || true)
HARMONY_MOCK_DIR="$REMOTE_HA_DIR" ASAN_OPTIONS=detect_leaks=0 LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_ha" \
    || { rm -rf "$REMOTE_HA_DIR"; exit 1; }
rm -rf "$REMOTE_HA_DIR"
