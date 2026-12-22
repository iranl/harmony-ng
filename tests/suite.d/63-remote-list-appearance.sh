# List font/color overrides, including the Original interface's flat rows.
. "$SCRIPT_DIR/remote_appearance_sources.sh"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_remote_list_appearance" "$SCRIPT_DIR/test_remote_list_appearance.c" \
    "${REMOTE_APPEARANCE_TEST_SRCS[@]}" -Wl,--wrap=malloc,--wrap=fb_draw_text_aa,--wrap=resolve_button_icon -lpthread -lm
APPEARANCE_DIR=$(mktemp -d)
HARMONY_MOCK_DIR="$APPEARANCE_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_list_appearance"
rm -rf "$APPEARANCE_DIR"
