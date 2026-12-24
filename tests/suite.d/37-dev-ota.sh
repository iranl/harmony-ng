# Development builds over OTA (docs/DEV_BUILDS.md): the update channel, the development keys and
# the offer rule (ota_channel.h, ota_verify.c), built with the test release key and once with,
# once without the test development key
build_test -Wall -Wextra -O2 -DTEST_HARNESS -I"$REPO_ROOT/payload/source" -DOTA_EXTRA_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_pubkey.txt")" \
    -DOTA_EXTRA_DEV_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_dev_pubkey.txt")" -o "$BUILD_DIR/test_ota_channel" "$SCRIPT_DIR/test_ota_channel.c" \
    "$REPO_ROOT/payload/source/ota_verify.c" "$REPO_ROOT/payload/source/tweetnacl.c" "$REPO_ROOT/payload/source/sha256.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && \
    "$BUILD_DIR/test_ota_channel"
build_test -Wall -Wextra -O2 -DTEST_HARNESS -I"$REPO_ROOT/payload/source" -DOTA_EXTRA_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_pubkey.txt")" \
    -DOTA_NO_BUILTIN_DEV_KEYS -o "$BUILD_DIR/test_ota_channel_nodev" "$SCRIPT_DIR/test_ota_channel.c" \
    "$REPO_ROOT/payload/source/ota_verify.c" "$REPO_ROOT/payload/source/tweetnacl.c" "$REPO_ROOT/payload/source/sha256.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && \
    "$BUILD_DIR/test_ota_channel_nodev" nodev
# update.sh on a development channel with the real signature check (hub_util built for the host
# with the test keys): the channel's own build, never another's, the marker, the way back to stable
python3 "$SCRIPT_DIR/test_update_dev_channel.py"
# hub_rf: the full version an RF update sent, the image offered to a remote (differs when a side is
# a development build), the remote image's source and manifest per channel (own mock directory:
# it writes the channel file)
mkdir -p /tmp/harmony_mock_devota
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -DOTA_EXTRA_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_pubkey.txt")" \
    -DOTA_EXTRA_DEV_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_dev_pubkey.txt")" -o "$BUILD_DIR/test_rf_ota_dev" "$SCRIPT_DIR/test_rf_ota_dev.c" \
    "$REPO_ROOT/payload/source/rf_state.c" "$REPO_ROOT/payload/source/rf_sync.c" "$REPO_ROOT/payload/source/rf_sleep.c" "$REPO_ROOT/payload/source/rf_receiver.c" "$REPO_ROOT/payload/source/rf_step_state.c" "$REPO_ROOT/payload/source/rf_ota.c" \
    "$REPO_ROOT/payload/source/ota_verify.c" "$REPO_ROOT/payload/source/tweetnacl.c" "$REPO_ROOT/payload/source/sha256.c" \
    "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
    HARMONY_MOCK_DIR="/tmp/harmony_mock_devota" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_ota_dev"
# The update API on development channels: refused while authentication is off, the channel route
# and the update_channel action, the build list checked field by field, the offer rule (ports 9150-9153)
python3 "$SCRIPT_DIR/test_update_dev_api.py"
# .github/workflows/dev-ota.yml keeps its security model (read as YAML: PyYAML, which the firmware
# suite's CI job installs)
python3 "$SCRIPT_DIR/test_dev_ota_workflow.py"
# Legacy web UI: the channel options, the build picker (titles as text), the Hub's answer on a
# development channel or build
if command -v node >/dev/null 2>&1; then node "$SCRIPT_DIR/test_webui_dev_channel.mjs"; else echo "    (node not found, test_webui_dev_channel.mjs skipped)"; fi
