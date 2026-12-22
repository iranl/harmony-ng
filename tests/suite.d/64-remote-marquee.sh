# Local text scrolling: real framebuffer pixels and list renderers, with a fake monotonic clock.
. "$SCRIPT_DIR/remote_appearance_sources.sh"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_remote_marquee" "$SCRIPT_DIR/test_remote_marquee.c" \
    "${REMOTE_APPEARANCE_TEST_SRCS[@]}" -Wl,--wrap=get_monotonic_ms -lpthread -lm
MARQUEE_DIR=$(mktemp -d)
HARMONY_MOCK_DIR="$MARQUEE_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_marquee"
rm -rf "$MARQUEE_DIR"

# Cached rows must remain pixel-identical to complete draws, including RTL.
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -o "$BUILD_DIR/test_remote_marquee_fast" "$SCRIPT_DIR/test_remote_marquee_fast.c" \
    "${REMOTE_APPEARANCE_TEST_SRCS[@]}" -Wl,--wrap=get_monotonic_ms,--wrap=fb_text_visual -lpthread -lm
MARQUEE_FAST_DIR=$(mktemp -d)
HARMONY_MOCK_DIR="$MARQUEE_FAST_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_marquee_fast"
rm -rf "$MARQUEE_FAST_DIR"
