# Plugins: BLE advertising payload, plugin manager (install checks, manifest validation, lifecycle) and
# device save over the API, IR alternative of a plugin command
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ble_adv_payload" "$SCRIPT_DIR/test_ble_adv_payload.c" && "$BUILD_DIR/test_ble_adv_payload"
# plugin sockets in a short folder of this checkout (a socket path has 108 bytes); a 3 s
# SIGTERM grace keeps the test short
PLUGIN_TEST_RUN="/tmp/hhp-$(printf '%s' "$BUILD_DIR" | sha1sum | cut -c1-8)-t"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -DOTA_EXTRA_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_pubkey.txt")" -DHARMONY_PLUGIN_ROOT="\"$BUILD_DIR/plugin_root\"" -DHARMONY_PLUGINS_RUN_DIR="\"$PLUGIN_TEST_RUN\"" -DHARMONY_DEFAULT_REPO_URL="\"http://127.0.0.1:9988/repository.json\"" -DHARMONY_OLD_REPO_URL="\"http://127.0.0.1:9988/old/repository.json\"" -DPLUGIN_UPDATE_TESTS -Wl,--wrap=statvfs,--wrap=statfs,--wrap=link,--wrap=rename,--wrap=fork -DPLUGIN_MOUNTINFO_PATH="\"$BUILD_DIR/plugin_mountinfo\"" -DPLUGIN_TERM_GRACE_S=3 -DPLUGIN_ON_DEMAND_MAX_RUN_S=2 -DOD_QUEUE_MAX_AGE_MS=4000 -DPLUGIN_TMP_STATFS_PATH="\"/proc\"" -DPLUGIN_MEMINFO_PATH="\"$BUILD_DIR/plugin_meminfo\"" -DHARMONY_MODPROBE="\"$BUILD_DIR/plugin_root/modprobe\"" -DHARMONY_MODULES_DEP="\"$BUILD_DIR/plugin_root/modules.dep\"" -DHARMONY_IPV6_PROC="\"$BUILD_DIR/plugin_root/no_if_inet6\"" -o "$BUILD_DIR/test_plugin_mgr" "$SCRIPT_DIR/test_plugin_mgr.c" "$REPO_ROOT/payload/source/plugin_mgr.c" "$REPO_ROOT/payload/source/http_util.c" "$REPO_ROOT/payload/source/sha256.c" "$REPO_ROOT/payload/source/ota_verify.c" "$REPO_ROOT/payload/source/tweetnacl.c" "$REPO_ROOT/payload/source/cJSON.c" -lm -lpthread && "$BUILD_DIR/test_plugin_mgr"
# a plugin command with an infrared alternative (irKeyCode, irWhen) goes out as IR while the
# device's config switch is on
python3 "$SCRIPT_DIR/test_plugin_ir_commands.py"
python3 "$SCRIPT_DIR/test_plugin_device_save.py"
python3 "$SCRIPT_DIR/test_plugin_pair_listen.py"
python3 "$SCRIPT_DIR/test_plugin_hub_name.py"
python3 "$SCRIPT_DIR/test_plugin_datagrams.py"
# the events a manifest names reach the plugin (command_sent, device_state, activity_state, config_changed), the links between devices
python3 "$SCRIPT_DIR/test_plugin_events.py"
# their sender: the longest event, a burst to a plugin that reads, one that does not read
build_test -Wall -Wextra -O1 -g -fsanitize=address,undefined -I"$REPO_ROOT/payload/source" -DHARMONY_PLUGINS_RUN_DIR="\"${PLUGIN_TEST_RUN}e\"" -o "$BUILD_DIR/test_plugin_events" "$SCRIPT_DIR/test_plugin_events.c" "$REPO_ROOT"/payload/source/{plugin_events,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_plugin_events"
# who is told of a plugin's reply: once, also without a reply, with its slot taken, taken back or at the shutdown
build_test -Wall -Wextra -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I"$REPO_ROOT/payload/source" -DHARMONY_PLUGINS_RUN_DIR="\"$PLUGIN_TEST_RUN\"" -DPLUGIN_IPC_REPLY_MAX_MS=100 -o "$BUILD_DIR/test_plugin_reply" "$SCRIPT_DIR/test_plugin_reply.c" "$REPO_ROOT"/payload/source/{plugin_ipc,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_plugin_reply"
