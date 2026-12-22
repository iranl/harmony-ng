# Settings marquee: only label pixels may move; values and badges must stay fixed.
. "$SCRIPT_DIR/remote_appearance_sources.sh"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_remote_settings_marquee" "$SCRIPT_DIR/test_remote_settings_marquee.c" \
    "${REMOTE_APPEARANCE_TEST_SRCS[@]}" -Wl,--wrap=get_monotonic_ms,--wrap=fb_draw_text_aa_window,--wrap=fb_draw_text_aa -lpthread -lm
SETTINGS_MARQUEE_DIR=$(mktemp -d)
HARMONY_MOCK_DIR="$SETTINGS_MARQUEE_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_settings_marquee"
rm -rf "$SETTINGS_MARQUEE_DIR"
