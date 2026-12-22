# Update state for the integration: update_status on the WebSocket and MQTT command channels, the
# update fields of the hub object and their push on a change (ports 9148, 9149)
python3 "$SCRIPT_DIR/test_update_state_push.py"

# The Hub's own update check: its plan on a fake clock (start check, daily time, back-off, setting
# off), what the check found pushed and its time in RAM (port 9158), and update.sh check writing
# the flash only when its result changes
build_test -Wall -Wextra -Werror -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ota_autocheck" \
    "$SCRIPT_DIR/test_ota_autocheck.c" "$REPO_ROOT/payload/source/ota_autocheck.c" && "$BUILD_DIR/test_ota_autocheck"
python3 "$SCRIPT_DIR/test_update_autocheck_api.py"
python3 "$SCRIPT_DIR/test_update_check_writes.py"
