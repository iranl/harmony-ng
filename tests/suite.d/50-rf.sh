# hub_rf protocol and the remote's RF decoders (sourced by tests/run_mock_suite.sh)

# All hub_rf sources as build/compile_all.sh lists them, main renamed (the test has its own)
RF50_SRCS=$(sed -n 's/^ *RF_SRCS="\(.*\)"$/\1/p' "$REPO_ROOT/build/compile_all.sh" | sed "s|payload/|$REPO_ROOT/payload/|g")
# A mock root of its own, so these tests do not share /tmp/harmony_mock with the rest of the suite
RF50_MOCK=$(mktemp -d /tmp/hng_rf50.XXXXXX)

# ACKed sends from several threads: each gets its own ACK, from the slot it sent to
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_ack_match" "$SCRIPT_DIR/test_rf_ack_match.c" \
    $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_ack_match"

# A remote system update (kernel + root file system) cut at any step, unconfirmed, refused
python3 "$SCRIPT_DIR/test_remote_system_update.py"
# The windowed sender: paced by the radio's delivery reports, a lost frame, more than 65535 chunks
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_window" "$SCRIPT_DIR/test_rf_window.c" \
    $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_window"

# Streamed config push: a remote that loses frames and ACKs still gets every frame once, in order
# hub_rf's remote plugin requests: control ACKs, the plugin list with the remote's free space, app state
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_plugin" "$SCRIPT_DIR/test_rf_plugin.c" \
    "$REPO_ROOT"/payload/source/{rf_plugin,sha256,cJSON}.c -lpthread -lm && "$BUILD_DIR/test_rf_plugin"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_push_stream" "$SCRIPT_DIR/test_rf_push_stream.c" \
    "$REPO_ROOT/payload/source/rf_push_queue.c" -lpthread && "$BUILD_DIR/test_rf_push_stream"

# What changed since the last push (sync_pending_changes): one per thing, gone only once pushed, kept over a restart
build_test -Wall -O2 -fsanitize=address -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_pending" "$SCRIPT_DIR/test_rf_pending.c" \
    $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
RF50_ASAN=$(ldd "$BUILD_DIR/test_rf_pending" 2>/dev/null | grep libasan | awk '{print $3}' || true)
mkdir -p "$RF50_MOCK/pending/data/harmony/config"
for run in "" restart format; do
    HARMONY_MOCK_DIR="$RF50_MOCK/pending" LD_PRELOAD="${RF50_ASAN:+$RF50_ASAN:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_pending" $run
done

# Frame fields: DEVICE_CMD_REQUEST layouts, escaped request bodies, slots above 6, slot name, update source
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_frame_fields" "$SCRIPT_DIR/test_rf_frame_fields.c" \
    -Wl,--wrap=enqueue_remote_device_cmd_slot -Wl,--wrap=handle_companion_packet -Wl,--wrap=http_post_local \
    -Wl,--wrap=is_slot_direct_mode \
    $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
    HARMONY_MOCK_DIR="$RF50_MOCK/frame_fields" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_frame_fields"

# Threads and radio I/O: no connect on the receive thread, read errors stop hub_rf, icon push off the API thread
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -DRF_API_PORT=9181 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_threads_io" "$SCRIPT_DIR/test_rf_threads_io.c" \
    -Wl,--wrap=connect -Wl,--wrap=write $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
    HARMONY_MOCK_DIR="$RF50_MOCK/threads_io" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_threads_io"

# RF API: exact routes, the slot from the query or the JSON body, 400 for any other slot
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -DRF_API_PORT=9183 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_api_params" "$SCRIPT_DIR/test_rf_api_params.c" \
    $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
    HARMONY_MOCK_DIR="$RF50_MOCK/api_params" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_api_params"

# Unpair from either side clears the slot; the remote's settings backup keeps noScreen and powerDebug
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_unpair_backup" "$SCRIPT_DIR/test_rf_unpair_backup.c" \
    $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
    HARMONY_MOCK_DIR="$RF50_MOCK/unpair_backup" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_unpair_backup"

# Pairing into a chosen slot: the CC2544 pipe and the slot are translated both ways and kept
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_slot_map" "$SCRIPT_DIR/test_rf_slot_map.c" \
    $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_slot_map"

# The pairing window: 30 s, its timer, the refusals and the Hub's button
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -DRF_API_PORT=9185 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_pairing_window" "$SCRIPT_DIR/test_rf_pairing_window.c" \
    -Wl,--wrap=sleep -Wl,--wrap=pthread_create $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
    HARMONY_MOCK_DIR="$RF50_MOCK/pairing_window" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_pairing_window"

# RF_MSG_IR_PLAY names the code the asked remote holds, also when the command list changed
mkdir -p "$RF50_MOCK/ir_push/data/harmony/config"
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_ir_push" "$SCRIPT_DIR/test_rf_ir_push.c" \
    -Wl,--wrap=rf_blob_send_buf -Wl,--wrap=rf_send_frame_acked -Wl,--wrap=rf_get_activities_cache $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
    HARMONY_MOCK_DIR="$RF50_MOCK/ir_push" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_ir_push"

# #935: the CC2544's reports for a pipe it took out do not bring the slot back as an empty remote
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_released_slot" "$SCRIPT_DIR/test_rf_released_slot.c" \
    $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_released_slot"

# Sender retries: OTA_END sent again, a complete checkpoint gets only OTA_END, RF_CAP_DEVICE_CMDS
mkdir -p "$RF50_MOCK/sender_tmp"
build_test -Wall -O2 -include sys/stat.h -include time.h -Dmain=hub_rf_main -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_sender_retries" "$SCRIPT_DIR/test_rf_sender_retries.c" \
    -Wl,--wrap=fopen -Wl,--wrap=access -Wl,--wrap=unlink $RF50_SRCS "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && \
    RF_TEST_TMP="$RF50_MOCK/sender_tmp" HARMONY_MOCK_DIR="$RF50_MOCK/sender" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_sender_retries"

# Remote: config version compare, chunks sent again, OTA receiver input checks, screen timeout, capability bit
mkdir -p "$RF50_MOCK/remote_tmp"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_rf_decoders" "$SCRIPT_DIR/test_remote_rf_decoders.c" \
    -Wl,--wrap=fopen,--wrap=open,--wrap=unlink,--wrap=stat,--wrap=statvfs,--wrap=system,--wrap=remote_blob_handle_frame,--wrap=remote_plugin_handle_frame,--wrap=remote_blob_active,--wrap=remote_plugin_blob_active \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && \
    RF_TEST_TMP="$RF50_MOCK/remote_tmp" HARMONY_MOCK_DIR="$RF50_MOCK/remote" HARMONY_MOCK_ROLE=remote LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_rf_decoders"

rm -rf "$RF50_MOCK"

# The remote's Sleep Timer screen on the Hub side: RF_MSG_SLEEP_REQUEST to /api/sleep-timer and the
# RF_MSG_SLEEP_STATUS answer (issue #338)
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_sleep" "$SCRIPT_DIR/test_rf_sleep.c" \
    "$REPO_ROOT/payload/source/rf_sleep.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_rf_sleep"

# The reported state of commands on the remotes' buttons (RF_MSG_UI_STATE): the daemon's state
# file to the buttons and device rows of each remote's config, acknowledged, again when heard
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_cmdstate" "$SCRIPT_DIR/test_rf_cmdstate.c" \
    "$REPO_ROOT/payload/source/rf_cmdstate.c" -lpthread && "$BUILD_DIR/test_rf_cmdstate"
# The step of a running switch for the remotes' switch screen: hub_daemon's file, and the
# RF_MSG_STEP_STATE frames hub_rf makes of it (who gets one, when, and what it says)
build_test -Wall -Wextra -O2 -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_step_state" \
    "$SCRIPT_DIR/test_rf_step_state.c" "$REPO_ROOT"/payload/source/{activity_step_file,rf_step_state}.c -lpthread && "$BUILD_DIR/test_rf_step_state"
# The single fixes of Help for the remotes: RF_MSG_FIX_REQUEST to /api/activity/help(/fix), and the answers
build_test -Wall -Wextra -O2 -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_fix" \
    "$SCRIPT_DIR/test_rf_fix.c" "$REPO_ROOT"/payload/source/{rf_fix,cJSON}.c -lpthread -lm && timeout 60 "$BUILD_DIR/test_rf_fix"
