# A WebSocket is authenticated at the upgrade only: the Hub closes it when its credential ends
# (logout, token deleted, account deleted, demoted or given a new password, authentication on)
echo "[-] Running WebSocket session end tests..."
python3 "$SCRIPT_DIR/test_ws_session_end.py"
# http_auth.c as the recheck uses it: one read of each file per pass, the generation hooks (own mock folder)
build_test -Wall -Wextra -Wno-format-truncation -O2 -DTEST_HARNESS=1 -Wl,--wrap=read_file_text_alloc -Wl,--wrap=write_file_atomic_sized -Wl,--wrap=stat -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_http_auth_recheck" \
    "$SCRIPT_DIR/test_http_auth_recheck.c" "$REPO_ROOT"/payload/source/{http_auth,http_util,sha256,cJSON}.c -lpthread -lm
AUTH_RECHECK_DIR="$(mktemp -d /tmp/hng_auth_recheck.XXXXXX)"
HARMONY_MOCK_DIR="$AUTH_RECHECK_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_http_auth_recheck" \
    || { rm -rf "$AUTH_RECHECK_DIR"; exit 1; }
rm -rf "$AUTH_RECHECK_DIR"
# ws_server.c recheck on socket pairs: generation per client, close 1008, roles only lowered, a late upgrade waits for a check
build_test -Wall -Wextra -O2 -DTEST_HARNESS=1 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ws_recheck_clients" "$SCRIPT_DIR/test_ws_recheck_clients.c" "$REPO_ROOT/payload/source/ws_server.c" -lpthread && "$BUILD_DIR/test_ws_recheck_clients"
# hub_ws_tick(): a credential that ends between the recheck pass and the pending clients sends no snapshot
build_test -Wall -Wextra -O2 -DTEST_HARNESS=1 -Wl,--wrap=ws_recheck_clients -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_hub_ws_tick_gen" "$SCRIPT_DIR/test_hub_ws_tick_gen.c" \
    "$REPO_ROOT"/payload/source/{hub_ws,ws_server,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_hub_ws_tick_gen"
