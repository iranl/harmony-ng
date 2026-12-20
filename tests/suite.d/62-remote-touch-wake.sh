build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_touch_wake" "$SCRIPT_DIR/test_touch_wake.c"
"$BUILD_DIR/test_touch_wake"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_touch_wake_settings" "$SCRIPT_DIR/test_touch_wake_settings.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
WAKE_DIR=$(mktemp -d)
HARMONY_MOCK_DIR="$WAKE_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_touch_wake_settings"
rm -rf "$WAKE_DIR"
