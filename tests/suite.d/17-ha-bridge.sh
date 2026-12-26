# Home Assistant bridge (docs/API.md 12): the catalog rules on cJSON trees, the bridge through its
# hooks (refusals, one catalog at a time, the stored instance, forget), then a fake bridge against
# hub_daemon_test
echo "[-] Running Home Assistant bridge tests..."
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ha_catalog" "$SCRIPT_DIR/test_ha_catalog.c" \
    "$REPO_ROOT"/payload/source/{ha_catalog,cJSON}.c -lm && "$BUILD_DIR/test_ha_catalog"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ha_bridge" "$SCRIPT_DIR/test_ha_bridge.c" \
    "$REPO_ROOT"/payload/source/{ha_bridge,ha_catalog,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_ha_bridge"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ha_bridge_wiring" "$SCRIPT_DIR/test_ha_bridge_wiring.c" \
    "$REPO_ROOT"/payload/source/{config_store,bt_route,bt_adapters,ha_bridge_daemon,ha_catalog,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_ha_bridge_wiring"
# Home Assistant commands (12.4): the frame, the results, the 2 s, the table, held keys, the waiters
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ha_command" "$SCRIPT_DIR/test_ha_command.c" \
    "$REPO_ROOT"/payload/source/{ha_command,device_command,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_ha_command"
# the same under AddressSanitizer/UBSan, and under ThreadSanitizer (waiters on several threads)
build_test -Wall -Wextra -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I"$REPO_ROOT/payload/source" \
    -o "$BUILD_DIR/test_ha_command_asan" "$SCRIPT_DIR/test_ha_command.c" \
    "$REPO_ROOT"/payload/source/{ha_command,device_command,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_ha_command_asan"
# (TSan needs ASLR off: setarch -R, as test_settings_threads_tsan.py; skipped without setarch, or
# where setarch -R is refused, as in a container that blocks personality())
if command -v setarch >/dev/null 2>&1 && setarch "$(uname -m)" -R true 2>/dev/null; then
    build_test -Wall -Wextra -O1 -g -fsanitize=thread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ha_command_tsan" \
        "$SCRIPT_DIR/test_ha_command.c" "$REPO_ROOT"/payload/source/{ha_command,device_command,cJSON}.c -lpthread -lm && \
        TSAN_OPTIONS=halt_on_error=1 setarch "$(uname -m)" -R "$BUILD_DIR/test_ha_command_tsan"
else
    echo "[*] SKIP: test_ha_command under TSan (setarch -R not available)"
fi
# the bridge's sends come from other threads: one that loses its client gets nothing through
build_test -Wall -Wextra -O2 -DTEST_HARNESS=1 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ws_send_gen" "$SCRIPT_DIR/test_ws_send_gen.c" \
    "$REPO_ROOT/payload/source/ws_server.c" -lpthread && "$BUILD_DIR/test_ws_send_gen"
python3 "$SCRIPT_DIR/test_ha_bridge_api.py"
# every sender and gate of 12.4 against a fake bridge
python3 "$SCRIPT_DIR/test_ha_transport.py"
# fixed values in bindings (12.4) and the activity rule of 12.1
python3 "$SCRIPT_DIR/test_ha_values.py"
# the points of the maintainers' reviews of #553: macros, held keys, waits, values, queued holds
python3 "$SCRIPT_DIR/test_ha_transport_review.py"
