# Development builds over OTA (docs/DEV_BUILDS.md): the update channel, the development keys and
# the offer rule (ota_channel.h, ota_verify.c), built with the test release key and once with,
# once without the test development key
build_test -Wall -Wextra -O2 -DTEST_HARNESS -I"$REPO_ROOT/payload/source" -DOTA_EXTRA_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_pubkey.txt")" \
    -DOTA_EXTRA_DEV_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_dev_pubkey.txt")" -o "$BUILD_DIR/test_ota_channel" "$SCRIPT_DIR/test_ota_channel.c" \
    "$REPO_ROOT/payload/source/ota_verify.c" "$REPO_ROOT/payload/source/tweetnacl.c" "$REPO_ROOT/payload/source/sha256.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && \
    "$BUILD_DIR/test_ota_channel"
build_test -Wall -Wextra -O2 -DTEST_HARNESS -I"$REPO_ROOT/payload/source" -DOTA_EXTRA_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_pubkey.txt")" \
    -o "$BUILD_DIR/test_ota_channel_nodev" "$SCRIPT_DIR/test_ota_channel.c" \
    "$REPO_ROOT/payload/source/ota_verify.c" "$REPO_ROOT/payload/source/tweetnacl.c" "$REPO_ROOT/payload/source/sha256.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && \
    "$BUILD_DIR/test_ota_channel_nodev" nodev
# update.sh on a development channel with the real signature check (hub_util built for the host
# with the test keys): the channel's own build, never another's, the marker, the way back to stable
python3 "$SCRIPT_DIR/test_update_dev_channel.py"
