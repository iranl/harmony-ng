# The device_command event (docs/API.md 14): its fields, cuts and heldMs, then every source and
# result against hub_daemon_test
echo "[-] Running device_command event tests..."
build_test -Wall -Wextra -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I"$REPO_ROOT/payload/source" \
    -o "$BUILD_DIR/test_device_command" "$SCRIPT_DIR/test_device_command.c" \
    "$REPO_ROOT"/payload/source/{device_command,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_device_command"
python3 "$SCRIPT_DIR/test_device_command.py"
# How a sequence step completes and what its failure does (docs/API.md 4.2): saves, and runs over HTTP, a plugin and Bluetooth
python3 "$SCRIPT_DIR/test_step_contract.py"
