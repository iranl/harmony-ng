# Activity orchestrator, command dispatch and IR code handling (hub_daemon in --dry-run on its
# own mock root; ports 9125 and 9129)
echo "[-] Running test_orchestrator_tail.py..."
python3 "$SCRIPT_DIR/test_orchestrator_tail.py"
python3 "$SCRIPT_DIR/test_input_switching.py"
echo "[-] Running test_dispatch_commands.py..."
python3 "$SCRIPT_DIR/test_dispatch_commands.py"
# Power one device (POST /api/device-power, docs/API.md 4.4b; ports 9351 to 9354)
echo "[-] Running test_device_power.py..."
python3 "$SCRIPT_DIR/test_device_power.py"
# A device macro in a sequence goes out inline, before the next step (docs/API.md 4.3; port 9695)
echo "[-] Running test_activity_macro_steps.py..."
python3 "$SCRIPT_DIR/test_activity_macro_steps.py"
