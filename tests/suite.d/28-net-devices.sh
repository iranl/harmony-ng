# HTTP(S) and TCP devices, and hub_fetch (BearSSL: hub_fetch.c, tls_client.c, http_client.c,
# net_action.c). Both build a host libbearssl.a first (tests/build_bearssl_host.sh).
python3 "$SCRIPT_DIR/test_tls_fetch.py"
python3 "$SCRIPT_DIR/test_net_device_command.py"
# a TCP device's close delay (tcpCloseDelayMs, harmony-ng#884), port 9705
python3 "$SCRIPT_DIR/test_net_tcp_close_delay.py"
python3 "$SCRIPT_DIR/test_combined_device.py"
# combining devices into a new Combined device (docs/API.md 3.11): the rules, then end to end (port 9334)
build_test -Wall -Wextra -I"$REPO_ROOT/payload/source" "$SCRIPT_DIR/test_device_combine.c" \
    "$REPO_ROOT/payload/source/device_combine.c" "$REPO_ROOT/payload/source/cJSON.c" -o "$BUILD_DIR/test_device_combine"
"$BUILD_DIR/test_device_combine"
python3 "$SCRIPT_DIR/test_device_combine_hub.py"
