# Second half of the C unit tests, IR receiver, reconnect queue, safe_reboot.sh, co-simulation and Bluetooth power links
# (moved from tests/run_mock_suite.sh; the suite sources this file)

build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_companion_timeout" "$SCRIPT_DIR/test_rf_companion_timeout.c" "$REPO_ROOT/payload/source/rf_keymap.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_companion_timeout"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_cmd_label_match" "$SCRIPT_DIR/test_rf_cmd_label_match.c" "$REPO_ROOT/payload/source/rf_keymap.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_cmd_label_match"
# A companion key press is never seen half stored (strncpy wrapped to widen the window)
build_test -Wall -O2 -fno-builtin-strncpy -Wl,--wrap=strncpy -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_companion_race" "$SCRIPT_DIR/test_rf_companion_race.c" "$REPO_ROOT/payload/source/rf_keymap.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_companion_race"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ir_capture" "$SCRIPT_DIR/test_ir_capture.c" "$REPO_ROOT/payload/source/ir_encoder.c" "$REPO_ROOT/payload/source/ir_i2s.c" -lpthread && "$BUILD_DIR/test_ir_capture" "$SCRIPT_DIR/fixtures/ir/samsung36_volume_up.i2s"
# Remote: an activity change reported right after a wake that follows a suspend
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_wake_catchup" "$SCRIPT_DIR/test_remote_wake_catchup.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && \
    HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_wake_catchup"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_action_lifecycle" "$SCRIPT_DIR/test_action_lifecycle.c" "$REPO_ROOT/payload/source/hw_action.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/device_command.c" "$REPO_ROOT/payload/source/hub_led_ack.c" "$REPO_ROOT/payload/source/bt_ack.c" "$REPO_ROOT/payload/source/plugin_ipc.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_action_lifecycle"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -DHARMONY_PLUGINS_RUN_DIR="\"$BUILD_DIR/macro_run\"" -o "$BUILD_DIR/test_hw_macro_and_classes" "$SCRIPT_DIR/test_hw_macro_and_classes.c" "$REPO_ROOT/payload/source/hw_action.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/device_command.c" "$REPO_ROOT/payload/source/hub_led_ack.c" "$REPO_ROOT/payload/source/bt_ack.c" "$REPO_ROOT/payload/source/hw_macro.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/config_sanitize.c" "$REPO_ROOT/payload/source/plugin_ipc.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_hw_macro_and_classes"
# A Home Assistant tap or press refused with 503 at the send does not count for the 90 ms duplicate filter (12.4)
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ha_refused_press" "$SCRIPT_DIR/test_ha_refused_press.c" "$REPO_ROOT/payload/source/hw_action.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/device_command.c" "$REPO_ROOT/payload/source/hub_led_ack.c" "$REPO_ROOT/payload/source/bt_ack.c" "$REPO_ROOT/payload/source/plugin_ipc.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_ha_refused_press"
build_test -Wall -O2 -Wl,--wrap=fopen -Wl,--wrap=http_post_local -Wl,--wrap=get_monotonic_ms -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_keymap_long_double" "$SCRIPT_DIR/test_rf_keymap_long_double.c" "$REPO_ROOT/payload/source/rf_keymap.c" "$REPO_ROOT/payload/source/rf_button_list.c" "$REPO_ROOT/payload/source/rf_state.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_keymap_long_double"
# GET /api/latency, hub_rf's side: a key event carries ts (the RF read), dts (the hand-over) and kd/kts (long or double press)
build_test -Wall -O2 -Wl,--wrap=fopen -Wl,--wrap=http_post_local -Wl,--wrap=get_monotonic_ms -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_key_latency_fields" "$SCRIPT_DIR/test_rf_key_latency_fields.c" "$REPO_ROOT/payload/source/rf_keymap.c" "$REPO_ROOT/payload/source/rf_button_list.c" "$REPO_ROOT/payload/source/rf_state.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_key_latency_fields"
# GET /api/latency, the statistics: phases, groups, p50/p95 over the window, reset
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_key_latency" "$SCRIPT_DIR/test_key_latency.c" "$REPO_ROOT/payload/source/key_latency.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_key_latency"
# what hub_rf sends for a Home Assistant command (12.4): slot, origin and fixed values, key channel and fallback
build_test -Wall -O2 -Wl,--wrap=fopen -Wl,--wrap=http_post_local -Wl,--wrap=get_monotonic_ms -I"$REPO_ROOT/payload/source" -DHUB_KEY_MAX_DGRAM=400 -o "$BUILD_DIR/test_rf_ha_values" "$SCRIPT_DIR/test_rf_ha_values.c" "$REPO_ROOT/payload/source/rf_keymap.c" "$REPO_ROOT/payload/source/rf_button_list.c" "$REPO_ROOT/payload/source/rf_state.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_ha_values"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_current_activity" "$SCRIPT_DIR/test_orch_current_activity.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_orch_current_activity"
# Keys held by sequence steps: one per device, a cancel releases them all (orchestrator.c)
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_holds" "$SCRIPT_DIR/test_orch_holds.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_orch_holds"
# What the orchestrator sends and when, on a simulated clock, against the recorded traces of
# tests/fixtures/orch_trace (orchestrator.c, orchestrator_queue.c)
mkdir -p "$BUILD_DIR/orch_trace/data"
build_test -Wall -O2 -Wl,--wrap=clock_gettime -Wl,--wrap=sendto -Wl,--wrap=run_bt_saved_script -Wl,--wrap=rename -Wl,--wrap=unlink -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_trace" "$SCRIPT_DIR/test_orch_trace.c" "$REPO_ROOT"/payload/source/{orchestrator,orchestrator_queue,hw_hold,hw_macro,config_store,config_sanitize,timezone_db,bt_route,bt_adapters,cJSON}.c -lpthread -lm
HARMONY_MOCK_DIR="$BUILD_DIR/orch_trace" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_orch_trace" "$SCRIPT_DIR/fixtures/orch_trace"
# The If steps of a sequence: conditions, waits, both branches and tracks, takeover, Help, the dry run (the same sources)
mkdir -p "$BUILD_DIR/orch_if/data"
build_test -Wall -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wl,--wrap=clock_gettime -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_if" "$SCRIPT_DIR/test_orch_if.c" "$REPO_ROOT"/payload/source/{orchestrator,orchestrator_queue,hw_hold,hw_macro,config_store,config_sanitize,timezone_db,bt_route,bt_adapters,cJSON}.c -lpthread -lm
ASAN_PRELOAD=$(ldd "$BUILD_DIR/test_orch_if" 2>/dev/null | grep libasan | awk '{print $3}' || true)
HARMONY_MOCK_DIR="$BUILD_DIR/orch_if" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_orch_if"
# Activity transitions: the order and timing of the steps on both tracks, requests during a transition, Help, cancel, restart, power off while off (orchestrator.c)
# (its memcpy() is the Hub's: gcc calls it for a copied struct on x86 only when told to)
STRUCT_MEMCPY=""
gcc -mmemcpy-strategy=libcall:-1:noalign -xc -c /dev/null -o /dev/null 2>/dev/null && STRUCT_MEMCPY=-mmemcpy-strategy=libcall:-1:noalign
build_test -Wall -O2 $STRUCT_MEMCPY -Wl,--wrap=clock_gettime -Wl,--wrap=memcpy -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_machine" "$SCRIPT_DIR/test_orch_machine.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_orch_machine"
# A power off while off (#534): the discrete power offs it sends again (orchestrator_queue.c)
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_off_resend" "$SCRIPT_DIR/test_orch_off_resend.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_orch_off_resend"
# A transition that takes over from another one, from a waiting tail or from a device-power job: the plan is built from the devices that are on (orchestrator.c with the real orchestrator_queue.c)
build_test -Wall -O2 -Wl,--wrap=clock_gettime -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_takeover" "$SCRIPT_DIR/test_orch_takeover.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_orch_takeover"
# The same with the discrete commands left out too when the state shows their result (orchestrator_queue.c)
build_test -Wall -O2 -DORCH_SKIP_DISCRETE=1 -Wl,--wrap=clock_gettime -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_takeover_skip" "$SCRIPT_DIR/test_orch_takeover.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_orch_takeover_skip"
# The activity machine's states, one move at a time: the main track's None, Due and Timed, the tail track's Anchor, Timed, Due and Sent (orchestrator.c)
build_test -Wall -O2 -Wl,--wrap=clock_gettime -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_states" "$SCRIPT_DIR/test_orch_states.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_orch_states"
# The machine on its own thread: requests, cancels and the shutdown while a command goes out, four threads at once; also under ThreadSanitizer (ASLR off, as tests/suite.d/17-ha-bridge.sh)
build_test -Wall -O2 -Wl,--wrap=clock_gettime -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_thread" "$SCRIPT_DIR/test_orch_thread.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_orch_thread"
if command -v setarch >/dev/null 2>&1 && setarch "$(uname -m)" -R true 2>/dev/null; then
    build_test -Wall -O1 -g -fsanitize=thread -Wl,--wrap=clock_gettime -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_thread_tsan" "$SCRIPT_DIR/test_orch_thread.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
        TSAN_OPTIONS=halt_on_error=1 setarch "$(uname -m)" -R "$BUILD_DIR/test_orch_thread_tsan"
else
    echo "[*] SKIP: test_orch_thread under TSan (setarch -R not available)"
fi
# The step contract: waiting for an acknowledgement, the second send, the question, a failed transition, with a transport on another thread (orchestrator.c); also under ThreadSanitizer
build_test -Wall -O2 -Wl,--wrap=clock_gettime -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_contract" "$SCRIPT_DIR/test_orch_contract.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_orch_contract"
if command -v setarch >/dev/null 2>&1 && setarch "$(uname -m)" -R true 2>/dev/null; then
    build_test -Wall -O1 -g -fsanitize=thread -Wl,--wrap=clock_gettime -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_orch_contract_tsan" "$SCRIPT_DIR/test_orch_contract.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
        TSAN_OPTIONS=halt_on_error=1 setarch "$(uname -m)" -R "$BUILD_DIR/test_orch_contract_tsan"
else
    echo "[*] SKIP: test_orch_contract under TSan (setarch -R not available)"
fi
# A timed hold (hw_hold.c): press, a hold every 300 ms, release; the same for MQTT, sequence steps and Test Live
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_hw_hold" "$SCRIPT_DIR/test_hw_hold.c" "$REPO_ROOT/payload/source/hw_hold.c" && "$BUILD_DIR/test_hw_hold"
# Hub init.sh log cap in a host sandbox (every log in /tmp is capped)
python3 "$SCRIPT_DIR/test_init_log_cap.py"
# Log levels (hub_log.h): which lines each level prints, the level file and the debug flag
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_hub_log" "$SCRIPT_DIR/test_hub_log.c" && "$BUILD_DIR/test_hub_log"
# The log_level action of POST /system: values, names, refusals, the saved file
python3 "$SCRIPT_DIR/test_log_levels_api.py"
python3 "$SCRIPT_DIR/test_init_bt_reattach.py"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_bt_state_migrate" "$SCRIPT_DIR/test_bt_state_migrate.c" "$REPO_ROOT/payload/source/bt_migrate.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_bt_state_migrate"
# hub_daemon's start: a remote map or layout over REMOTE_MAP_FILE_MAX that fits compact is rewritten compact
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_remote_map_compact" "$SCRIPT_DIR/test_remote_map_compact.c" "$REPO_ROOT/payload/source/remote_map_compact.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_remote_map_compact"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source/hub_btstack" -o "$BUILD_DIR/test_bt_hid_hex" "$SCRIPT_DIR/test_bt_hid_hex.c" && "$BUILD_DIR/test_bt_hid_hex"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_mfg" "$SCRIPT_DIR/test_mfg.c" "$REPO_ROOT/payload/source/mfg_id.c" && "$BUILD_DIR/test_mfg"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ws_read_frame" "$SCRIPT_DIR/test_ws_read_frame.c" "$REPO_ROOT/payload/source/ws_server.c" -lpthread && "$BUILD_DIR/test_ws_read_frame"
# Remote: windowed OTA data frames that arrive outside OTA mode (real RF receive thread)
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_stray_ota_data" "$SCRIPT_DIR/test_remote_stray_ota_data.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && \
    HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_stray_ota_data"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_mdns_packet" "$SCRIPT_DIR/test_mdns_packet.c" "$REPO_ROOT/payload/source/hub_mdns.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_mdns_packet"
build_test -Wall -Wextra -O2 -Wl,--wrap=clock_gettime -Wl,--wrap=bind -Wl,--wrap=setsockopt -Wl,--wrap=sendto -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ssdp_address" \
    "$SCRIPT_DIR/test_ssdp_address.c" "$REPO_ROOT"/payload/source/{hub_ssdp,ws_server}.c -lpthread && "$BUILD_DIR/test_ssdp_address"
# hub_rf config push targets (all hub_rf sources as build/compile_all.sh lists them, main renamed; /dev/rfspi is a socket pair)
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_push_targets" "$SCRIPT_DIR/test_rf_push_targets.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
ASAN_PRELOAD=$(ldd "$BUILD_DIR/test_rf_push_targets" 2>/dev/null | grep libasan | awk '{print $3}' || true)
HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_push_targets"
# hub_rf config push step list: device warmup step, leading delay step, default steps (own mock folder)
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_push_steps" "$SCRIPT_DIR/test_rf_push_steps.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
PUSH_STEPS_DIR="$(mktemp -d /tmp/hng_push_steps.XXXXXX)"
mkdir -p "$PUSH_STEPS_DIR/data/harmony/config"
HARMONY_MOCK_DIR="$PUSH_STEPS_DIR" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_push_steps" \
    || { rm -rf "$PUSH_STEPS_DIR"; exit 1; }
rm -rf "$PUSH_STEPS_DIR"
# hub_rf navigation keys: RF_MSG_ACT_FLAGS keys, SETTINGS_PUSH mode, legacy backup and RF API (own mock folder)
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -DRF_API_PORT=9197 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_nav_keys_push" "$SCRIPT_DIR/test_rf_nav_keys_push.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
NAV_PUSH_DIR="$(mktemp -d /tmp/hng_nav_push.XXXXXX)"
mkdir -p "$NAV_PUSH_DIR/data/harmony/config"
HARMONY_MOCK_DIR="$NAV_PUSH_DIR" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_nav_keys_push" \
    || { rm -rf "$NAV_PUSH_DIR"; exit 1; }
rm -rf "$NAV_PUSH_DIR"
# hub_rf config push: the icons of on-screen buttons, only for remotes that report RF_CAP_BUTTON_ICONS (own mock folder)
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_push_button_icons" "$SCRIPT_DIR/test_rf_push_button_icons.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
PUSH_ICONS_DIR="$(mktemp -d /tmp/hng_push_icons.XXXXXX)"
mkdir -p "$PUSH_ICONS_DIR/data/harmony/config"
HARMONY_MOCK_DIR="$PUSH_ICONS_DIR" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_push_button_icons" \
    || { rm -rf "$PUSH_ICONS_DIR"; exit 1; }
rm -rf "$PUSH_ICONS_DIR"
# hub_rf config push: RF_CAP_ACT_UI_OPTS / RF_CAP_BUTTON_LAYOUT frames, 26 devices to a new and an older remote (own mock folder)
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_push_ui_opts" "$SCRIPT_DIR/test_rf_push_ui_opts.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
PUSH_UI_DIR="$(mktemp -d /tmp/hng_push_ui.XXXXXX)"
mkdir -p "$PUSH_UI_DIR/data/harmony/config"
HARMONY_MOCK_DIR="$PUSH_UI_DIR" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_push_ui_opts" \
    || { rm -rf "$PUSH_UI_DIR"; exit 1; }
rm -rf "$PUSH_UI_DIR"
# hub_rf config push: a remote's own device order and an activity's (deviceOrder in the slot map), new and older remote (own mock folder)
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_push_device_scopes" "$SCRIPT_DIR/test_rf_push_device_scopes.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
PUSH_ORDER_DIR="$(mktemp -d /tmp/hng_push_order.XXXXXX)"
mkdir -p "$PUSH_ORDER_DIR/data/harmony/config"
HARMONY_MOCK_DIR="$PUSH_ORDER_DIR" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_push_device_scopes" \
    || { rm -rf "$PUSH_ORDER_DIR"; exit 1; }
rm -rf "$PUSH_ORDER_DIR"
# hub_rf config push: device-page icons and flags (RF_MSG_DEVICE_CMD_ICONS) to a remote with RF_CAP9_DEVICE_ICONS only,
# the command icon an activity button without its own takes, and caps9 of the version report (#741)
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_push_device_icons" "$SCRIPT_DIR/test_rf_push_device_icons.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
PUSH_ICONS_DIR="$(mktemp -d /tmp/hng_push_icons.XXXXXX)"
mkdir -p "$PUSH_ICONS_DIR/data/harmony/config"
HARMONY_MOCK_DIR="$PUSH_ICONS_DIR" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_push_device_icons" \
    || { rm -rf "$PUSH_ICONS_DIR"; exit 1; }
rm -rf "$PUSH_ICONS_DIR"

# hub_rf: Home Assistant devices to a remote with RF_CAP_HA_DEVICES, the 255 text frame budget, RF_MSG_HA_VALUE (own mock folder)
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -Wl,--wrap=enqueue_remote_device_cmd_slot -Wl,--wrap=http_request_local -Wl,--wrap=custom_icon_registry_sync_remote -Wl,--wrap=custom_icon_registry_has_uploaded_file -Wl,--wrap=rf_plugin_busy -Wl,--wrap=rf_blob_busy -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_push_ha" "$SCRIPT_DIR/test_rf_push_ha.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
PUSH_HA_DIR="$(mktemp -d /tmp/hng_push_ha.XXXXXX)"
mkdir -p "$PUSH_HA_DIR/data/harmony/config"
HARMONY_MOCK_DIR="$PUSH_HA_DIR" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_push_ha" \
    || { rm -rf "$PUSH_HA_DIR"; exit 1; }
rm -rf "$PUSH_HA_DIR"
# hub_rf switch start notice only to remotes that report RF_CAP_SWITCH_START
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_switch_notice" "$SCRIPT_DIR/test_rf_switch_notice.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -Wl,--wrap=usleep -lpthread -lm
HARMONY_MOCK_DIR="/tmp/harmony_mock" HARMONY_MOCK_ACTIVITY_FILES=1 LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_switch_notice"
build_test -Wall -Wextra -O2 -pthread -Wl,--wrap=clock_gettime -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_mqtt_client_io" "$SCRIPT_DIR/test_mqtt_client_io.c" "$REPO_ROOT/payload/source/mqtt_client.c" && "$BUILD_DIR/test_mqtt_client_io"
python3 "$SCRIPT_DIR/test_switched_marker.py"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_hbus_config" "$SCRIPT_DIR/test_hbus_config.c" "$REPO_ROOT/payload/source/hbus_config.c" "$REPO_ROOT/payload/source/sha256.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_hbus_config" "$SCRIPT_DIR/fixtures/ha/sample_config"
# Configuration trees shared by readers: a save never frees a tree a reader still holds (AddressSanitizer + LeakSanitizer)
build_test -Wall -Wextra -O1 -g -fsanitize=address -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_config_snap" "$SCRIPT_DIR/test_config_snap.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_config_snap"
# Key presses read the shared device list without copying it
build_test -Wall -O1 -g -fsanitize=address -pthread -DNET_NO_TLS -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_config_keypath" "$SCRIPT_DIR/test_config_keypath.c" \
    "$REPO_ROOT"/payload/source/{config_store,resource_cache,hw_action,device_command,hub_led_ack,bt_ack,bt_route,bt_adapters,bt_migrate,config_sanitize,plugin_mgr,plugin_ipc,http_util,sha256,ota_verify,tweetnacl,cJSON,net_action,tls_client,http_client}.c -lm
ASAN_PRELOAD=$(ldd "$BUILD_DIR/test_config_keypath" 2>/dev/null | grep libasan | awk '{print $3}' || true)
LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_config_keypath"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_hub_events" "$SCRIPT_DIR/test_hub_events.c" "$REPO_ROOT/payload/source/hub_events.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_hub_events"
# Activity sleep timer: range, events, warning, expiry power off, cancel on an activity change (issue #338)
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_sleep_timer" "$SCRIPT_DIR/test_sleep_timer.c" "$REPO_ROOT/payload/source/sleep_timer.c" "$REPO_ROOT/payload/source/hub_events.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_sleep_timer"
# and its WebSocket actions get_sleep_timer and sleep_timer on the daemon: acks, events, roles (port 9655)
python3 "$SCRIPT_DIR/test_sleep_timer_ws.py"
# hub_rf frame handler on a DEVICE_CMD_REQUEST with no screen button (all hub_rf sources as build/compile_all.sh lists them, main renamed)
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_device_cmd_frame" "$SCRIPT_DIR/test_rf_device_cmd_frame.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
ASAN_PRELOAD=$(ldd "$BUILD_DIR/test_rf_device_cmd_frame" 2>/dev/null | grep libasan | awk '{print $3}' || true)
HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_device_cmd_frame"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_status_json" "$SCRIPT_DIR/test_rf_status_json.c" "$REPO_ROOT/payload/source/rf_state.c" "$REPO_ROOT/payload/source/rf_api.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_status_json"
# hub_rf: key frames lost between the remote and the Hub, counted from the key event counter (all hub_rf sources as build/compile_all.sh lists them, main renamed)
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_key_counter" "$SCRIPT_DIR/test_rf_key_counter.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
    HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_key_counter"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_model" "$SCRIPT_DIR/test_rf_model.c" "$REPO_ROOT/payload/source/rf_state.c" "$REPO_ROOT/payload/source/rf_api.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_model"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_battery" "$SCRIPT_DIR/test_rf_battery.c" "$REPO_ROOT/payload/source/rf_state.c" "$REPO_ROOT/payload/source/rf_api.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_battery"
# Remote: home selection and pending confirmation across a config push that rebuilds the list
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_selection_rebuild" "$SCRIPT_DIR/test_remote_selection_rebuild.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && \
    HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_selection_rebuild"
build_test -Wall -O2 -Wl,--wrap=link -Wl,--wrap=execl -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_rf_ota_resume" "$SCRIPT_DIR/test_rf_ota_resume.c" "$REPO_ROOT/payload/source/remote/remote_rf_ota.c" "$REPO_ROOT/payload/source/sha256.c" && "$BUILD_DIR/test_rf_ota_resume"
python3 "$SCRIPT_DIR/test_inventory_string_ids.py"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_migrate" "$SCRIPT_DIR/test_rf_migrate.c" "$REPO_ROOT/payload/source/rf_state.c" "$REPO_ROOT/payload/source/rf_api.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_migrate"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_nav_keys" "$SCRIPT_DIR/test_rf_nav_keys.c" "$REPO_ROOT/payload/source/rf_state.c" "$REPO_ROOT/payload/source/rf_api.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_nav_keys"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -DOTA_EXTRA_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_pubkey.txt")" -o "$BUILD_DIR/test_rf_ota_lifecycle" "$SCRIPT_DIR/test_rf_ota_lifecycle.c" "$REPO_ROOT/payload/source/rf_state.c" "$REPO_ROOT/payload/source/rf_sync.c" "$REPO_ROOT/payload/source/rf_sleep.c" "$REPO_ROOT/payload/source/rf_cmdstate.c" "$REPO_ROOT/payload/source/rf_step_state.c" "$REPO_ROOT/payload/source/rf_ota.c" "$REPO_ROOT/payload/source/ota_verify.c" "$REPO_ROOT/payload/source/tweetnacl.c" "$REPO_ROOT/payload/source/sha256.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_ota_lifecycle"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -DOTA_EXTRA_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_pubkey.txt")" -DOTA_EXTRA_CATALOG_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_catalog_pubkey.txt")" -o "$BUILD_DIR/test_ota_verify" "$SCRIPT_DIR/test_ota_verify.c" "$REPO_ROOT/payload/source/ota_verify.c" "$REPO_ROOT/payload/source/tweetnacl.c" "$REPO_ROOT/payload/source/sha256.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_ota_verify"
# The remote plugin catalog: the catalog key or a release key signs it, the remote-plugins mark,
# the entries kept, added repositories (unverified, never shadowing an official id, also with the
# official catalog unread), the download
RPC="$BUILD_DIR/rplugin_catalog"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -DOTA_EXTRA_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_pubkey.txt")" \
    -DOTA_EXTRA_CATALOG_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_catalog_pubkey.txt")" -DTEST_DIR="\"$RPC\"" \
    -DOTA_EXTRA_DEV_PUBKEY="$(cat "$SCRIPT_DIR/ota_test_dev_pubkey.txt")" \
    -DREMOTE_PLUGIN_REPOS_FILE="\"$RPC/repos.json\"" -DREMOTE_PLUGIN_CATALOG_CACHE="\"$RPC/cache.json\"" -DREMOTE_PLUGIN_OFFICIAL_IDS="\"$RPC/official_ids.json\"" \
    -o "$BUILD_DIR/test_remote_plugin_catalog" "$SCRIPT_DIR/test_remote_plugin_catalog.c" \
    "$REPO_ROOT"/payload/source/{remote_plugin_catalog,remote_plugin_pkg,ota_verify,tweetnacl,sha256,cJSON}.c -lpthread -lm \
    && "$BUILD_DIR/test_remote_plugin_catalog"

# hub_rf: frames from a CC2544 slot that holds no remote (all hub_rf sources as build/compile_all.sh lists them, main renamed)
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_foreign_slot" "$SCRIPT_DIR/test_rf_foreign_slot.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
    HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_foreign_slot"
# 4b. IR receiver: decoding a real recording, and a send while a stalled receiver is closing
build_test -Wall -O2 -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ir_rx_decode" "$SCRIPT_DIR/test_ir_rx_decode.c" "$REPO_ROOT/payload/source/ir_i2s.c" && "$BUILD_DIR/test_ir_rx_decode" "$SCRIPT_DIR/fixtures/ir/samsung36_volume_up.i2s"
build_test -Wall -O1 -g -fsanitize=address -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ir_blob" "$SCRIPT_DIR/test_ir_blob.c" "$REPO_ROOT/payload/source/ir_i2s.c" && "$BUILD_DIR/test_ir_blob"
# platform.h: the Hub's answers, and a header given with HARMONY_PLATFORM_OVERRIDE replacing them
build_test -Wall -Wextra -O1 -g -fsanitize=address,undefined -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_platform_hub" "$SCRIPT_DIR/test_platform.c" && "$BUILD_DIR/test_platform_hub"
build_test -Wall -Wextra -O1 -g -fsanitize=address,undefined "-DHARMONY_PLATFORM_OVERRIDE=\"$SCRIPT_DIR/fixtures/platform/override.h\"" -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_platform_override" "$SCRIPT_DIR/test_platform.c" && "$BUILD_DIR/test_platform_override"
build_test -Wall -Wextra -O1 -g -fsanitize=address,undefined "-DHARMONY_PLATFORM_OVERRIDE=\"$SCRIPT_DIR/fixtures/platform/override_ota.h\"" -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_platform_override_ota" "$SCRIPT_DIR/test_platform.c" && "$BUILD_DIR/test_platform_override_ota"
build_test -Wall -O2 -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ir_tx_stall" "$SCRIPT_DIR/test_ir_tx_stall.c" "$REPO_ROOT/payload/source/ir_i2s.c" && HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_ir_tx_stall"
build_test -Wall -O2 -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ir_capture_mode_race" "$SCRIPT_DIR/test_ir_capture_mode_race.c" "$REPO_ROOT/payload/source/ir_i2s.c" && HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_ir_capture_mode_race"
# Learning a press through the receiver thread, also while the capture mode is on
build_test -Wall -Wextra -O2 -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ir_learn_capture" "$SCRIPT_DIR/test_ir_learn_capture.c" "$REPO_ROOT/payload/source/ir_i2s.c" -lm && HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_ir_learn_capture"
# ... and a learn result crossing the waiter's limit (it gives up right at the deadline here): no write after it gave up
build_test -Wall -Wextra -O1 -g -fsanitize=address -pthread -DIR_LEARN_GRACE_MS=0 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ir_learn_capture_race" "$SCRIPT_DIR/test_ir_learn_capture.c" "$REPO_ROOT/payload/source/ir_i2s.c" -lm
ASAN_PRELOAD=$(ldd "$BUILD_DIR/test_ir_learn_capture_race" 2>/dev/null | grep libasan | awk '{print $3}' || true)
HARMONY_MOCK_DIR="/tmp/harmony_mock" ASAN_OPTIONS=detect_leaks=0 LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_ir_learn_capture_race" race

# 4c. hub_btstack reconnect queue and connected-hosts file
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source/hub_btstack" -o "$BUILD_DIR/test_bt_release_timers" "$SCRIPT_DIR/test_bt_release_timers.c" && "$BUILD_DIR/test_bt_release_timers"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source/hub_btstack" -o "$BUILD_DIR/test_bt_reconnect_queue" "$SCRIPT_DIR/test_bt_reconnect_queue.c" "$REPO_ROOT/payload/source/hub_btstack/bt_reconnect_queue.c" && "$BUILD_DIR/test_bt_reconnect_queue"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source/hub_btstack" -o "$BUILD_DIR/test_bt_le_pair_window" "$SCRIPT_DIR/test_bt_le_pair_window.c" "$REPO_ROOT/payload/source/hub_btstack/bt_le_pair_window.c" && "$BUILD_DIR/test_bt_le_pair_window"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source/hub_btstack" -o "$BUILD_DIR/test_bt_hid_queue" "$SCRIPT_DIR/test_bt_hid_queue.c" "$REPO_ROOT/payload/source/hub_btstack/bt_hid_queue.c" && "$BUILD_DIR/test_bt_hid_queue"
# The key pipe: hub_btstack's reader (bt_cmd.c with stubs), and hub_daemon's hand-off in one checked write
build_test -Wall -Wextra -Wno-format-truncation -Wno-stringop-truncation -O2 -I"$REPO_ROOT/payload/source/hub_btstack" -o "$BUILD_DIR/test_bt_key_pipe" "$SCRIPT_DIR/test_bt_key_pipe.c" && "$BUILD_DIR/test_bt_key_pipe"
# Saved Bluetooth scripts (bt_script.c), without hub_btstack
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_bt_script" "$SCRIPT_DIR/test_bt_script.c" -lpthread && "$BUILD_DIR/test_bt_script"
# The PSKEY files a factory reset keeps (build/kernel6/init.c)
build_test -Wall -Wextra -Wno-format-truncation -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_init_keep_pskeys" "$SCRIPT_DIR/test_init_keep_pskeys.c" "$REPO_ROOT/payload/source/flash_image.c" && "$BUILD_DIR/test_init_keep_pskeys"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -Wl,--wrap=open -o "$BUILD_DIR/test_bt_key_handoff" "$SCRIPT_DIR/test_bt_key_handoff.c" "$REPO_ROOT/payload/source/hw_action.c" "$REPO_ROOT/payload/source/bt_route.c" "$REPO_ROOT/payload/source/bt_adapters.c" "$REPO_ROOT/payload/source/device_command.c" "$REPO_ROOT/payload/source/hw_hold.c" "$REPO_ROOT/payload/source/hub_led_ack.c" "$REPO_ROOT/payload/source/bt_ack.c" "$REPO_ROOT/payload/source/plugin_ipc.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_bt_key_handoff"
# hub_rf's key queue: a quick tap keeps its press, a queued key is sent at once, the idle worker sleeps
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_key_queue" "$SCRIPT_DIR/test_rf_key_queue.c" "$REPO_ROOT/payload/source/rf_keymap.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_key_queue"
# hub_daemon: a key from a remote goes out without the gaps between commands (daemon in --dry-run, mock key pipe)
python3 "$SCRIPT_DIR/test_live_key_gaps.py"
# Key trace (debug logging): the TS line from hub_daemon, and hub_btstack's line per key
python3 "$SCRIPT_DIR/test_key_trace.py"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source/hub_btstack" -o "$BUILD_DIR/test_bt_key_trace" "$SCRIPT_DIR/test_bt_key_trace.c" && "$BUILD_DIR/test_bt_key_trace"

# 4d. safe_reboot.sh in a host sandbox (supervisor loops stopped before reboot -f)
python3 "$SCRIPT_DIR/test_safe_reboot.py"
# update.sh apply in a host sandbox (a failed copy changes no installed file and no version)
python3 "$SCRIPT_DIR/test_update_apply.py"
# cut at each copy and each rename: the Hub starts with all old or all new programs (finish_install.sh)
python3 "$SCRIPT_DIR/test_update_switch.py"
python3 "$SCRIPT_DIR/test_update_kernel6.py"
# usb_boot.sh (the systems on a USB stick U-Boot-NG boots) and /api/usb-boot in a host sandbox
python3 "$SCRIPT_DIR/test_usb_boot.py"
# usb_root.sh's factory reset of a stick system, again after a cut at each step
python3 "$SCRIPT_DIR/test_usb_root_reset.py"
# tools/install_usb_boot.py against a fake Hub: install, --update, --replace, names, bundle layout
python3 "$SCRIPT_DIR/test_install_usb_boot.py"
python3 "$SCRIPT_DIR/test_update_platform_guard.py"
python3 "$SCRIPT_DIR/test_update_time64_crossing.py"

# 5. Run Hub & Remote Full Co-Simulation
python3 "$SCRIPT_DIR/test_bt_connect_commands.py"
echo "[-] Launching Full Hub & Remote Co-Simulation..."
python3 "$SCRIPT_DIR/test_config_unreadable.py"
python3 "$SCRIPT_DIR/test_co_simulation.py"


# 5a. Bluetooth links around activity power on and off (orchestrator, daemon in --dry-run)
python3 "$SCRIPT_DIR/test_activity_test_sequence.py"
python3 "$SCRIPT_DIR/test_bt_power_link.py"
# A sequence step that holds its key ("hold"), released before the next step
python3 "$SCRIPT_DIR/test_step_hold.py"
# Test Live from both web UIs: the steps as JSON text, holds kept, a timeout for the whole sequence
if command -v node >/dev/null 2>&1; then node "$SCRIPT_DIR/test_test_live_client.mjs"; else echo "    (node not found, test_test_live_client.mjs skipped)"; fi
# Legacy web UI modules import the functions they call (no build step reports a missing import)
python3 "$SCRIPT_DIR/test_ui_imports.py"
python3 "$SCRIPT_DIR/test_activity_queue.py"
# Every switch the daemon begins is counted for hub_rf (a remote's key layer ends with it)
python3 "$SCRIPT_DIR/test_activity_switches.py"
python3 "$SCRIPT_DIR/test_activity_restore.py"
python3 "$SCRIPT_DIR/test_activity_switch_timing.py"
python3 "$SCRIPT_DIR/test_activity_save_match.py"
python3 "$SCRIPT_DIR/test_config_cache_race.py"
python3 "$SCRIPT_DIR/test_config_safe_writes.py"
python3 "$SCRIPT_DIR/test_update_repo_setting.py"

# Hub boot scripts in a host sandbox (reboot counter, emergency recovery mode)
python3 "$SCRIPT_DIR/test_hub_boot_counter.py"
python3 "$SCRIPT_DIR/test_harmony_i2s_dma_uaf.py"

# UTF-8 label fragments, capability gating and language settings on the real Hub push path.
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_push_hebrew_labels" "$SCRIPT_DIR/test_rf_push_hebrew_labels.c" \
    $(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g") "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
PUSH_HEBREW_DIR="$(mktemp -d /tmp/hng_push_hebrew.XXXXXX)"
mkdir -p "$PUSH_HEBREW_DIR/data/harmony/config"
HARMONY_MOCK_DIR="$PUSH_HEBREW_DIR" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_push_hebrew_labels" \
    || { rm -rf "$PUSH_HEBREW_DIR"; exit 1; }
rm -rf "$PUSH_HEBREW_DIR"
# Time zones: IANA name to POSIX text and the remote's prefix; stock icon ids in a device list frame
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_timezone_db" "$SCRIPT_DIR/test_timezone_db.c" && "$BUILD_DIR/test_timezone_db"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_device_icons" "$SCRIPT_DIR/test_device_icons.c" "$REPO_ROOT/payload/source/remote_stock_icons.c" && "$BUILD_DIR/test_device_icons"
# The front light's night window: HH:MM and windows over midnight (hub_led.h)
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_hub_led_night" "$SCRIPT_DIR/test_hub_led_night.c" && "$BUILD_DIR/test_hub_led_night"
