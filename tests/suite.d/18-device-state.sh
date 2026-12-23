# Device state (docs/API.md section 13): the rules on a fake clock (state table, bt_link, probe
# results, lookups, entries and events, save checks, reports), then hub_daemon_test with local listeners
echo "[-] Running device state tests..."
# Which state the activity machine may use after a command of the Hub (state_rule.h), on a simulated clock
build_test -Wall -Wextra -O1 -g -o "$BUILD_DIR/test_state_rule" "$SCRIPT_DIR/test_state_rule.c" && "$BUILD_DIR/test_state_rule"
build_test -Wall -Wextra -O1 -g -DTEST_HARNESS=1 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_device_state" \
    "$SCRIPT_DIR/test_device_state.c" "$REPO_ROOT"/payload/source/{config_sanitize,timezone_db,cJSON}.c -lm -lpthread \
    && "$BUILD_DIR/test_device_state"
python3 "$SCRIPT_DIR/test_device_state_hub.py"
# Reports (13.4): the three ways in, their answers, admin only, size limits
python3 "$SCRIPT_DIR/test_device_state_reports.py"
