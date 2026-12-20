# hub_daemon_test on the mock root (1 of 3): WebSocket events, status, HTTP worker timeouts
# (moved from tests/run_mock_suite.sh; the suite sources this file)

# 5b. WebSocket event bus tests against hub_daemon_test on the mock root
python3 "$SCRIPT_DIR/test_poweroff_activity.py"
# the dry runs of a start, a power off and Help list a large plan whole (not "steps": [])
python3 "$SCRIPT_DIR/test_activity_dry_run_size.py"
echo "[-] Running WebSocket event tests..."
python3 "$SCRIPT_DIR/test_activity_repeat_request.py"
python3 "$SCRIPT_DIR/test_ws_events.py"
python3 "$SCRIPT_DIR/test_reentrant_libc.py"
python3 "$SCRIPT_DIR/test_status.py"
python3 "$SCRIPT_DIR/test_pro_ports.py"
python3 "$SCRIPT_DIR/test_auth_lifecycle_metadata.py"
python3 "$SCRIPT_DIR/test_http_worker_timeouts.py"
