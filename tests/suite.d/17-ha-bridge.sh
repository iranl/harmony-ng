# Home Assistant bridge (docs/API.md 12): the catalog rules on cJSON trees, the bridge through its
# hooks (refusals, one catalog at a time, the stored instance, forget), then a fake bridge against
# hub_daemon_test
echo "[-] Running Home Assistant bridge tests..."
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ha_catalog" "$SCRIPT_DIR/test_ha_catalog.c" \
    "$REPO_ROOT"/payload/source/{ha_catalog,cJSON}.c -lm && "$BUILD_DIR/test_ha_catalog"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ha_bridge" "$SCRIPT_DIR/test_ha_bridge.c" \
    "$REPO_ROOT"/payload/source/{ha_bridge,ha_catalog,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_ha_bridge"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ha_bridge_wiring" "$SCRIPT_DIR/test_ha_bridge_wiring.c" \
    "$REPO_ROOT"/payload/source/{config_store,ha_bridge_daemon,ha_catalog,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_ha_bridge_wiring"
# Home Assistant commands (12.4): the frame, the results, the 2 s, the table, held keys, the waiters
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ha_command" "$SCRIPT_DIR/test_ha_command.c" \
    "$REPO_ROOT"/payload/source/{ha_command,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_ha_command"
python3 "$SCRIPT_DIR/test_ha_bridge_api.py"
# every sender and gate of 12.4 against a fake bridge
python3 "$SCRIPT_DIR/test_ha_transport.py"
