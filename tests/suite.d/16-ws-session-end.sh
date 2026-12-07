# A WebSocket is authenticated at the upgrade only: the Hub closes it when its credential ends
# (logout, token deleted, account deleted, demoted or given a new password, authentication on)
echo "[-] Running WebSocket session end tests..."
python3 "$SCRIPT_DIR/test_ws_session_end.py"
