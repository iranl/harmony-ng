# Preserve command identity through RF while displaying whole UTF-8 characters.
. "$SCRIPT_DIR/remote_appearance_sources.sh"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_remote_command_utf8" "$SCRIPT_DIR/test_remote_command_utf8.c" \
    "${REMOTE_APPEARANCE_TEST_SRCS[@]}" -Wl,--wrap=rf_send_frame,--wrap=fb_draw_text_aa,--wrap=resolve_button_icon -lpthread -lm
COMMAND_DIR=$(mktemp -d)
HARMONY_MOCK_DIR="$COMMAND_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" \
    "$BUILD_DIR/test_remote_command_utf8" "$COMMAND_DIR/frames.bin"
build_test -Wall -O2 -ffunction-sections -fdata-sections -I"$REPO_ROOT/payload/source" \
    "$SCRIPT_DIR/test_hub_command_utf8.c" "$REPO_ROOT/payload/source/cJSON.c" \
    "$REPO_ROOT/payload/source/rf_keymap.c" -Wl,--gc-sections,--wrap=rf_get_devices_cache,--wrap=rf_devices_cache_lock,--wrap=rf_devices_cache_unlock,--wrap=get_remote_device_screen_button_ref,--wrap=enqueue_remote_device_cmd_action -lpthread -lm \
    -o "$BUILD_DIR/test_hub_command_utf8"
"$BUILD_DIR/test_hub_command_utf8" "$COMMAND_DIR/frames.bin"
rm -rf "$COMMAND_DIR"
