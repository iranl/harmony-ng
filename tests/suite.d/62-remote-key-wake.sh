build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_key_screen_wake" "$SCRIPT_DIR/test_key_screen_wake.c" "${REMOTE_TEST_SRCS[@]}" -lpthread -lm
WAKE_DIR=$(mktemp -d)
HARMONY_MOCK_DIR="$WAKE_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_key_screen_wake"
rm -rf "$WAKE_DIR"
