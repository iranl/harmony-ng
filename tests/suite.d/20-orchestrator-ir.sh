# Activity orchestrator, command dispatch and IR code handling (hub_daemon in --dry-run on its
# own mock root; ports 9125 and 9129)
echo "[-] Running test_orchestrator_tail.py..."
python3 "$SCRIPT_DIR/test_orchestrator_tail.py"
python3 "$SCRIPT_DIR/test_input_switching.py"
echo "[-] Running test_dispatch_commands.py..."
python3 "$SCRIPT_DIR/test_dispatch_commands.py"
# POST /api/ir-send: 404 for an unknown device or command, 400 for a code that is no code, "ok" next to
# "success" (docs/API.md 5.1; port 9131)
echo "[-] Running test_ir_send_status.py..."
python3 "$SCRIPT_DIR/test_ir_send_status.py"
# Power one device (POST /api/device-power, docs/API.md 4.4b; ports 9351 to 9354)
echo "[-] Running test_device_power.py..."
python3 "$SCRIPT_DIR/test_device_power.py"
# A device macro in a sequence goes out inline, before the next step (docs/API.md 4.3; port 9695)
echo "[-] Running test_activity_macro_steps.py..."
python3 "$SCRIPT_DIR/test_activity_macro_steps.py"
# Activity starts, switches and stops against simulated devices that acknowledge and show their
# state (tests/sim_devices.py, roadmap 3.12; port 9700)
echo "[-] Running test_activity_sim_devices.py..."
python3 "$SCRIPT_DIR/test_activity_sim_devices.py"
