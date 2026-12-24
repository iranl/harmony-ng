# hub_daemon_test on the mock root (2 of 3): caching, WebSocket auth and keepalive, SNTP, mDNS, auth
# (moved from tests/run_mock_suite.sh; the suite sources this file)

python3 "$SCRIPT_DIR/test_static_cache_key.py"
python3 "$SCRIPT_DIR/test_static_cache_ram.py"
python3 "$SCRIPT_DIR/test_ws_auth.py"
python3 "$SCRIPT_DIR/test_ws_slow_frame.py"
python3 "$SCRIPT_DIR/test_lan_request_guards.py"
python3 "$SCRIPT_DIR/test_ws_keepalive.py"
python3 "$SCRIPT_DIR/test_ws_slow_reader.py"
python3 "$SCRIPT_DIR/test_sntp_nonblocking.py"
python3 "$SCRIPT_DIR/test_ir_raw.py"
# #260: a saved command's port and repeats from a form post, used by a send; activities in Display Order
python3 "$SCRIPT_DIR/test_command_port_order.py"
python3 "$SCRIPT_DIR/test_request_body_limit.py"
python3 "$SCRIPT_DIR/test_activity_help_answer.py"
# 3.8: Help asks only about toggles whose power state is unknown
python3 "$SCRIPT_DIR/test_activity_help_state.py"
# 3.8: Help's list of single fixes and one device's fix
python3 "$SCRIPT_DIR/test_activity_help_fix.py"
# If steps in a sequence: save, import, start, Help, a restart, what a condition names (tests/test_orch_if.c has the machine's cases)
python3 "$SCRIPT_DIR/test_activity_conditions.py"
python3 "$SCRIPT_DIR/test_mdns.py"
# tools/hub_discovery.py against the daemon's own mDNS and SSDP responders
python3 "$SCRIPT_DIR/test_hub_discovery_daemon.py"
python3 "$SCRIPT_DIR/test_import_validate.py"
python3 "$SCRIPT_DIR/test_auth_hardening.py"
python3 "$SCRIPT_DIR/test_no_lan_responders.py"
