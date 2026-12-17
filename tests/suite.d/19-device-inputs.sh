# Device inputs (docs/API.md 3.2, design section 5): the rules without a daemon (checks, the
# loader, the import form, renames, HomeAssistant devices), then hub_daemon_test (save, rename,
# delete, import, loader, read views, MQTT inventory)
echo "[-] Running device inputs tests..."
build_test -Wall -Wextra -O1 -g -DTEST_HARNESS=1 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_device_inputs" \
    "$SCRIPT_DIR/test_device_inputs.c" "$REPO_ROOT"/payload/source/{config_sanitize,timezone_db,cJSON}.c -lm -lpthread \
    && "$BUILD_DIR/test_device_inputs"
python3 "$SCRIPT_DIR/test_device_inputs_hub.py"
