# USB font assets, live preview and browser geometry with the real bidi worker.
. "$SCRIPT_DIR/remote_appearance_sources.sh"
FONT_TEST_DIR=$(mktemp -d)
mkdir -p "$FONT_TEST_DIR/mock/data/themes/light/fonts"
cp "$REPO_ROOT"/remote/font-choices/*.faa "$FONT_TEST_DIR/mock/data/"
cp "$REPO_ROOT/remote/themes/light/theme.json" "$FONT_TEST_DIR/mock/data/themes/light/"
for font in "$REPO_ROOT"/remote/font-choices/remote_font_inter_*.faa; do
    role=${font##*remote_font_inter_}
    cp "$font" "$FONT_TEST_DIR/mock/data/themes/light/fonts/$role"
done
build_test -Os -I"$REPO_ROOT/payload/source" "$REPO_ROOT/tools/hebrew/export_font.c" -o "$FONT_TEST_DIR/export_font"
"$FONT_TEST_DIR/export_font" "$FONT_TEST_DIR/regular.bin"
build_test -Os -I"$REPO_ROOT/payload/source" "$REPO_ROOT/payload/source/remote_text_support/remote_bidi_v1.c" -o "$FONT_TEST_DIR/bidi"
FONT_TEST_FLAGS=(-DHARMONY_EXTERNAL_TEXT
    "-DREMOTE_FONT_PATH=\"$FONT_TEST_DIR/regular.bin\""
    "-DREMOTE_BOLD_FONT_PATH=\"$REPO_ROOT/remote/font-choices/remote_fonts_bold_v1.bin\""
    "-DREMOTE_BIDI_PATH=\"$FONT_TEST_DIR/bidi\"")
for name in test_remote_font_preview test_remote_browser_layout; do
    wraps=-Wl,--wrap=fb_draw_text_aa,--wrap=fb_draw_text_aa_window
    [ "$name" != test_remote_browser_layout ] || wraps=-Wl,--wrap=fb_draw_text_aa,--wrap=resolve_button_icon
    build_test -Wall -O2 "${FONT_TEST_FLAGS[@]}" -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
        "$SCRIPT_DIR/$name.c" "${REMOTE_APPEARANCE_TEST_SRCS[@]}" "$wraps" -lpthread -lm -o "$BUILD_DIR/$name"
    HARMONY_MOCK_DIR="$FONT_TEST_DIR/mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/$name"
done
rm -rf "$FONT_TEST_DIR"
