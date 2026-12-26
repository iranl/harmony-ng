# Mock hardware, name escaping, remote UI engine and the first half of the C unit tests
# (moved from tests/run_mock_suite.sh; the suite sources this file)

# 2. Run Mock Hardware Low-Level Verification Test
echo "[-] Compiling & running test_mock_hardware..."
build_test -Wall -O2 \
    "$SCRIPT_DIR/test_mock_hardware.c" \
    -o "$BUILD_DIR/test_mock_hardware"

HARMONY_MOCK_DIR="/tmp/harmony_mock" \
LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" \
    "$BUILD_DIR/test_mock_hardware"

# 2b. Names never become markup (web UI escaping; the sanitizer at load and save)
python3 "$SCRIPT_DIR/test_ui_escape_scan.py"
python3 "$SCRIPT_DIR/test_name_sanitize.py"
# 2c. Texts cut to a byte limit (names, request ids) never split a UTF-8 character
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_utf8_cut" "$SCRIPT_DIR/test_utf8_cut.c" && "$BUILD_DIR/test_utf8_cut"
python3 "$SCRIPT_DIR/test_utf8_cuts.py"

# 3. Run Headless Remote UI Engine Mock Test
echo "[-] Compiling & running test_remote_mock_ui..."
build_test -Wall -O2 \
    -I"$REPO_ROOT/payload/source" \
    -I"$REPO_ROOT/payload/source/remote" \
    "$SCRIPT_DIR/test_remote_mock_ui.c" \
    "$REPO_ROOT/payload/source/remote/remote_config.c" \
    "$REPO_ROOT/payload/source/remote/remote_fb.c" \
    "$REPO_ROOT/payload/source/remote/remote_i18n.c" \
    "$REPO_ROOT/payload/source/remote/remote_input.c" \
    "$REPO_ROOT/payload/source/remote/remote_power.c" \
    "$REPO_ROOT/payload/source/remote/remote_battery.c" \
    "$REPO_ROOT/payload/source/remote/remote_flightlog.c" \
    "$REPO_ROOT/payload/source/remote/remote_present.c" \
    "$REPO_ROOT/payload/source/remote/remote_rf.c" \
    "$REPO_ROOT/payload/source/remote/remote_rf_ota.c" \
    "$REPO_ROOT/payload/source/remote/remote_rf_sync.c" \
    "$REPO_ROOT/payload/source/remote/remote_ir.c" "$REPO_ROOT/payload/source/remote/remote_blob.c" "$REPO_ROOT/payload/source/remote/remote_ir_tx.c" \
    "$REPO_ROOT/payload/source/remote/remote_ir_rx.c" "$REPO_ROOT/payload/source/remote/remote_ir_codec.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_ir_learn.c" \
    "$REPO_ROOT/payload/source/remote/remote_ha.c" \
    "$REPO_ROOT/payload/source/remote/remote_state.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_activities.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_devices.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_numpad.c" "$REPO_ROOT/payload/source/remote/remote_ui_favorites.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_gestures.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_pairing.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_menu.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_help.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_sleep.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_steps.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_fixes.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_activity.c" \
    "$REPO_ROOT/payload/source/remote/remote_link.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_settings.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_settings_actions.c" \
    "$REPO_ROOT/payload/source/remote/remote_theme.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_scroll.c" \
    "$REPO_ROOT/payload/source/remote/remote_transition.c" \
    "$REPO_ROOT/payload/source/remote/remote_nav.c" \
    "$REPO_ROOT/payload/source/remote/remote_plugin.c" "$REPO_ROOT/payload/source/remote/remote_plugin_app.c" "$REPO_ROOT/payload/source/remote/remote_plugin_view.c" \
    "$REPO_ROOT/payload/source/remote_plugin_pkg.c" \
    "$REPO_ROOT/payload/source/remote_stock_icons.c" \
    "$REPO_ROOT/payload/source/cJSON.c" \
    "$REPO_ROOT/payload/source/sha256.c" \
    "$REPO_ROOT/payload/source/timezone_db.c" \
    -lpthread -lm \
    -o "$BUILD_DIR/test_remote_mock_ui"

HARMONY_MOCK_DIR="/tmp/harmony_mock" \
LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" \
    "$BUILD_DIR/test_remote_mock_ui"

# Release of a key held over RF while an overlay is up
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    "$SCRIPT_DIR/test_remote_key_release.c" \
    "$REPO_ROOT/payload/source/remote/remote_config.c" \
    "$REPO_ROOT/payload/source/remote/remote_fb.c" \
    "$REPO_ROOT/payload/source/remote/remote_i18n.c" \
    "$REPO_ROOT/payload/source/remote/remote_input.c" \
    "$REPO_ROOT/payload/source/remote/remote_power.c" \
    "$REPO_ROOT/payload/source/remote/remote_battery.c" \
    "$REPO_ROOT/payload/source/remote/remote_flightlog.c" \
    "$REPO_ROOT/payload/source/remote/remote_present.c" \
    "$REPO_ROOT/payload/source/remote/remote_rf.c" \
    "$REPO_ROOT/payload/source/remote/remote_rf_ota.c" \
    "$REPO_ROOT/payload/source/remote/remote_rf_sync.c" \
    "$REPO_ROOT/payload/source/remote/remote_ir.c" "$REPO_ROOT/payload/source/remote/remote_blob.c" "$REPO_ROOT/payload/source/remote/remote_ir_tx.c" \
    "$REPO_ROOT/payload/source/remote/remote_ir_rx.c" "$REPO_ROOT/payload/source/remote/remote_ir_codec.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_ir_learn.c" \
    "$REPO_ROOT/payload/source/remote/remote_ha.c" \
    "$REPO_ROOT/payload/source/remote/remote_state.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_activities.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_devices.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_numpad.c" "$REPO_ROOT/payload/source/remote/remote_ui_favorites.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_gestures.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_pairing.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_menu.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_help.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_sleep.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_steps.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_fixes.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_activity.c" \
    "$REPO_ROOT/payload/source/remote/remote_link.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_settings.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_settings_actions.c" \
    "$REPO_ROOT/payload/source/remote/remote_theme.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_scroll.c" \
    "$REPO_ROOT/payload/source/remote/remote_transition.c" \
    "$REPO_ROOT/payload/source/remote/remote_nav.c" \
    "$REPO_ROOT/payload/source/remote/remote_plugin.c" "$REPO_ROOT/payload/source/remote/remote_plugin_app.c" "$REPO_ROOT/payload/source/remote/remote_plugin_view.c" \
    "$REPO_ROOT/payload/source/remote_plugin_pkg.c" \
    "$REPO_ROOT/payload/source/remote_stock_icons.c" \
    "$REPO_ROOT/payload/source/cJSON.c" \
    "$REPO_ROOT/payload/source/sha256.c" \
    "$REPO_ROOT/payload/source/timezone_db.c" \
    -lpthread -lm -o "$BUILD_DIR/test_remote_key_release" && "$BUILD_DIR/test_remote_key_release"
# Remote: key event counter in every key frame (payload[19], 1..255 then 1), in the order written
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_key_counter" "$SCRIPT_DIR/test_remote_key_counter.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && "$BUILD_DIR/test_remote_key_counter"
# Remote: the number pad page (2.7), its navigation and the keys it sends
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_numpad" "$SCRIPT_DIR/test_remote_numpad.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && "$BUILD_DIR/test_remote_numpad"
# Remote: the physical navigation keys per activity (RF_ACT_FLAG_NAV_KEYS), their fallback and the confirm prompt
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_nav_keys" "$SCRIPT_DIR/test_remote_nav_keys.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && "$BUILD_DIR/test_remote_nav_keys"
# Remote: the gesture screen (2.6), its handles, the keys it sends and how it follows the Hub
build_test -Wall -O2 -Wl,--wrap=uname -Wl,--wrap=remote_haptic_tap -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_gestures" "$SCRIPT_DIR/test_remote_gestures.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && "$BUILD_DIR/test_remote_gestures"
# Remote plugin packages: manifest, ids, reserved theme names, file checks (docs/REMOTE_PLUGINS.md)
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_remote_plugin_pkg" "$SCRIPT_DIR/test_remote_plugin_pkg.c" \
    "$REPO_ROOT/payload/source/remote_plugin_pkg.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_remote_plugin_pkg"
# Remote plugins on the remote: theme and app installs, bundled themes and their removal mark, the
# room check and the plugin list with the free space, the archive checks before root unpacks, file
# modes, the owner of the work folder and of a USB request, a blob that starts during the main
# loop's idle check (the plugin folders in a test folder)
RPT="$BUILD_DIR/rplugin_root"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -DTEST_ROOT="\"$RPT\"" -DRPLUGIN_THEME_DIR="\"$RPT/themes\"" -DRPLUGIN_APP_DIR="\"$RPT/plugins\"" -DRPLUGIN_DATA_DIR="\"$RPT/plugin-data\"" -DRPLUGIN_OTA_PKG_THEMES="\"$RPT/ota/themes\"" \
    -DRPLUGIN_WORK_DIR="\"$RPT/work\"" -DRPLUGIN_TRIGGER_DIR="\"$RPT\"" \
    -Wl,--wrap=statvfs,--wrap=uname,--wrap=rf_send_frame,--wrap=get_monotonic_ms,--wrap=remote_plugin_app_install_check,--wrap=remote_plugin_app_running,--wrap=remote_plugin_app_prepare_data,--wrap=lstat \
    -o "$BUILD_DIR/test_remote_plugin" "$SCRIPT_DIR/test_remote_plugin.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && "$BUILD_DIR/test_remote_plugin"
# The app runtime with a real app (the test binary itself): start, fds and environment, keys by
# class, touch, pause on screen off, stop, crash and exit, a child that left the app's group, a uid
# per app, the free space while it runs; the uid switch, the free space and RLIMIT_NPROC are wrapped
RPA="$BUILD_DIR/rplugin_app_root"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    -DTEST_ROOT="\"$RPA\"" -DRPLUGIN_THEME_DIR="\"$RPA/themes\"" -DRPLUGIN_APP_DIR="\"$RPA/plugins\"" -DRPLUGIN_DATA_DIR="\"$RPA/plugin-data\"" -DRPLUGIN_APP_TMP_DIR="\"$RPA/tmp\"" \
    -Wl,--wrap=uname,--wrap=rf_send_frame,--wrap=setgroups,--wrap=setgid,--wrap=setuid,--wrap=getuid,--wrap=geteuid,--wrap=fchown,--wrap=chown,--wrap=statvfs,--wrap=setrlimit,--wrap=lstat,--wrap=lchown,--wrap=nftw \
    -o "$BUILD_DIR/test_remote_plugin_app" "$SCRIPT_DIR/test_remote_plugin_app.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && "$BUILD_DIR/test_remote_plugin_app"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_remote_plugin_gateway" "$SCRIPT_DIR/test_remote_plugin_gateway.c" \
    "$REPO_ROOT/payload/source/cJSON.c" "$REPO_ROOT/payload/source/mqtt_client.c" "$REPO_ROOT/payload/source/hub_mqtt_topics.c" -lpthread -lm && "$BUILD_DIR/test_remote_plugin_gateway"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_cjson_nesting" "$SCRIPT_DIR/test_cjson_nesting.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_cjson_nesting"

# The remote's main loop (the real remote_main.c) on the mock: a hard key pressed with the screen
# off is sent before the screen is lit
KEY_WAKE_SRCS=()
for f in "$REPO_ROOT"/payload/source/remote/*.c; do
    [ "${f##*/}" = "remote_main.c" ] || KEY_WAKE_SRCS+=("$f")
done
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    "$SCRIPT_DIR/test_remote_key_wake.c" "${KEY_WAKE_SRCS[@]}" \
    "$REPO_ROOT/payload/source/remote_stock_icons.c" \
    "$REPO_ROOT/payload/source/mfg_id.c" \
    "$REPO_ROOT/payload/source/cJSON.c" \
    "$REPO_ROOT/payload/source/sha256.c" \
    "$REPO_ROOT/payload/source/timezone_db.c" \
    "$REPO_ROOT/payload/source/remote_plugin_pkg.c" \
    -Wl,--wrap=system,--wrap=open,--wrap=settimeofday,--wrap=write,--wrap=ioctl,--wrap=render_screen,--wrap=pthread_create,--wrap=handle_navigation_key,--wrap=ui_menu_handle_key,--wrap=ui_sleep_handle_key,--wrap=ui_help_active,--wrap=ui_help_handle_key,--wrap=ui_apps_handle_key,--wrap=remote_plugin_app_key,--wrap=remote_plugin_app_foreground \
    -lpthread -lm -o "$BUILD_DIR/test_remote_key_wake"
KEY_WAKE_DIR="$(mktemp -d /tmp/hng_keywake.XXXXXX)"
HARMONY_MOCK_DIR="$KEY_WAKE_DIR" HARMONY_MOCK_ROLE=remote LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_key_wake"
rm -rf "$KEY_WAKE_DIR"

# 4. Run Core Component Unit Tests
echo "[-] Running core component unit tests..."
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_activity_icons" "$SCRIPT_DIR/test_activity_icons.c" && "$BUILD_DIR/test_activity_icons"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_remote_i18n" "$SCRIPT_DIR/test_remote_i18n.c" "$REPO_ROOT/payload/source/remote/remote_i18n.c" && "$BUILD_DIR/test_remote_i18n"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" \
    "$SCRIPT_DIR/test_remote_wdt_race.c" \
    "$REPO_ROOT/payload/source/remote/remote_config.c" \
    "$REPO_ROOT/payload/source/remote/remote_fb.c" \
    "$REPO_ROOT/payload/source/remote/remote_i18n.c" \
    "$REPO_ROOT/payload/source/remote/remote_input.c" \
    "$REPO_ROOT/payload/source/remote/remote_power.c" \
    "$REPO_ROOT/payload/source/remote/remote_battery.c" \
    "$REPO_ROOT/payload/source/remote/remote_flightlog.c" \
    "$REPO_ROOT/payload/source/remote/remote_present.c" \
    "$REPO_ROOT/payload/source/remote/remote_rf.c" \
    "$REPO_ROOT/payload/source/remote/remote_rf_ota.c" \
    "$REPO_ROOT/payload/source/remote/remote_rf_sync.c" \
    "$REPO_ROOT/payload/source/remote/remote_ir.c" "$REPO_ROOT/payload/source/remote/remote_blob.c" "$REPO_ROOT/payload/source/remote/remote_ir_tx.c" \
    "$REPO_ROOT/payload/source/remote/remote_ir_rx.c" "$REPO_ROOT/payload/source/remote/remote_ir_codec.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_ir_learn.c" \
    "$REPO_ROOT/payload/source/remote/remote_ha.c" \
    "$REPO_ROOT/payload/source/remote/remote_state.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_activities.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_devices.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_numpad.c" "$REPO_ROOT/payload/source/remote/remote_ui_favorites.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_gestures.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_pairing.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_menu.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_help.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_sleep.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_steps.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_fixes.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_activity.c" \
    "$REPO_ROOT/payload/source/remote/remote_link.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_settings.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_settings_actions.c" \
    "$REPO_ROOT/payload/source/remote/remote_theme.c" \
    "$REPO_ROOT/payload/source/remote/remote_ui_scroll.c" \
    "$REPO_ROOT/payload/source/remote/remote_transition.c" \
    "$REPO_ROOT/payload/source/remote/remote_nav.c" \
    "$REPO_ROOT/payload/source/remote/remote_plugin.c" "$REPO_ROOT/payload/source/remote/remote_plugin_app.c" "$REPO_ROOT/payload/source/remote/remote_plugin_view.c" \
    "$REPO_ROOT/payload/source/remote_plugin_pkg.c" \
    "$REPO_ROOT/payload/source/remote_stock_icons.c" \
    "$REPO_ROOT/payload/source/cJSON.c" \
    "$REPO_ROOT/payload/source/sha256.c" \
    "$REPO_ROOT/payload/source/timezone_db.c" \
    -ldl -lpthread -lm -o "$BUILD_DIR/test_remote_wdt_race" && "$BUILD_DIR/test_remote_wdt_race"
sh "$SCRIPT_DIR/test_remote_migrate.sh"
# Remote Help: a state stamp from the RF thread newer than the main loop's now_ms
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_help_clock" "$SCRIPT_DIR/test_remote_help_clock.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && \
    HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_help_clock"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_migrate" "$SCRIPT_DIR/test_remote_migrate.c" "$REPO_ROOT/payload/source/remote/remote_migrate.c" && "$BUILD_DIR/test_remote_migrate"
# remote_ui records its platform in /data/platform: only from /data/, only when it differs
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_platform" "$SCRIPT_DIR/test_remote_platform.c" "$REPO_ROOT/payload/source/remote/remote_platform.c" && "$BUILD_DIR/test_remote_platform"
sh "$SCRIPT_DIR/test_remote_supervisor.sh"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_battery" "$SCRIPT_DIR/test_remote_battery.c" "$REPO_ROOT/payload/source/remote/remote_battery.c" && "$BUILD_DIR/test_remote_battery"
# Remote ACTIVITY_SYNC decoder: the name stays inside its field (frames at the end of a heap block)
build_test -Wall -O2 -fsanitize=address -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_activity_sync" "$SCRIPT_DIR/test_remote_activity_sync.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm
ASAN_PRELOAD=$(ldd "$BUILD_DIR/test_remote_activity_sync" 2>/dev/null | grep libasan | awk '{print $3}' || true)
HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_activity_sync"
build_test -Wall -O2 -pthread -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_flightlog" "$SCRIPT_DIR/test_remote_flightlog.c" "$REPO_ROOT/payload/source/remote/remote_flightlog.c" && "$BUILD_DIR/test_remote_flightlog"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_custom_icon_registry" "$SCRIPT_DIR/test_custom_icon_registry.c" "$REPO_ROOT/payload/source/custom_icon_registry.c" "$REPO_ROOT/payload/source/icon_pack.c" "$REPO_ROOT/payload/source/cJSON.c" "$REPO_ROOT/payload/source/sha256.c" -lpthread -lm && LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_custom_icon_registry"
# Stock icons read one at a time from the packed icon archive (tools/icon_pack.py), byte for byte
python3 "$SCRIPT_DIR/test_icon_pack.py"
python3 "$SCRIPT_DIR/test_icon_pack.py" --fixture "$BUILD_DIR/icon_pack" && \
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -DICON_PACK_ARCHIVES="{\"$BUILD_DIR/icon_pack/icons.tar.gz\"}" -o "$BUILD_DIR/test_icon_pack" "$SCRIPT_DIR/test_icon_pack.c" "$REPO_ROOT/payload/source/icon_pack.c" -lpthread && "$BUILD_DIR/test_icon_pack" "$BUILD_DIR/icon_pack"
# hub_rf: a stock icon only in the pack reaches the RF sender through a /tmp file, removed after
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -DICON_PACK_ARCHIVES="{\"$BUILD_DIR/icon_pack/icons.tar.gz\"}" -o "$BUILD_DIR/test_custom_icon_registry_pack" "$SCRIPT_DIR/test_custom_icon_registry.c" "$REPO_ROOT/payload/source/custom_icon_registry.c" "$REPO_ROOT/payload/source/icon_pack.c" "$REPO_ROOT/payload/source/cJSON.c" "$REPO_ROOT/payload/source/sha256.c" -lpthread -lm && LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_custom_icon_registry_pack" "$BUILD_DIR/icon_pack"
# Config files replaced through a synced temporary file; a full flash keeps the old file
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_atomic_file" "$SCRIPT_DIR/test_atomic_file.c" && "$BUILD_DIR/test_atomic_file"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_flash_image" "$SCRIPT_DIR/test_flash_image.c" "$REPO_ROOT/payload/source/flash_image.c" && "$BUILD_DIR/test_flash_image"
build_test -Wall -Wextra -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ubootng" "$SCRIPT_DIR/test_ubootng.c" "$REPO_ROOT/payload/source/ubootng.c" "$REPO_ROOT/payload/source/flash_image.c" && "$BUILD_DIR/test_ubootng"
# Remote: custom icon updates free and reuse their PNG cache slots
build_test -Wall -O2 -fsanitize=address -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_png_cache" "$SCRIPT_DIR/test_remote_png_cache.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm
ASAN_PRELOAD=$(ldd "$BUILD_DIR/test_remote_png_cache" 2>/dev/null | grep libasan | awk '{print $3}' || true)
HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_png_cache"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_sanitize_activity_steps" "$SCRIPT_DIR/test_sanitize_activity_steps.c" "$REPO_ROOT/payload/source/config_sanitize.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_sanitize_activity_steps"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_sha256" "$SCRIPT_DIR/test_sha256.c" "$REPO_ROOT/payload/source/sha256.c" && "$BUILD_DIR/test_sha256"
build_test -Wall -Wextra -O2 -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_sntp_reply" "$SCRIPT_DIR/test_sntp_reply.c" "$REPO_ROOT/payload/source/hub_ntp.c" && "$BUILD_DIR/test_sntp_reply"
build_test -Wall -O2 -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_mqtt_connect_flags" "$SCRIPT_DIR/test_mqtt_connect_flags.c" "$REPO_ROOT/payload/source/mqtt_client.c" && "$BUILD_DIR/test_mqtt_connect_flags"
build_test -Wall -O2 -pthread -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ir_encoder" "$SCRIPT_DIR/test_ir_encoder.c" "$REPO_ROOT/payload/source/ir_encoder.c" "$REPO_ROOT/payload/source/ir_i2s.c" && "$BUILD_DIR/test_ir_encoder"
# The IR protocol table as a file for the screen remotes: packs, loads and encodes the same
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_ir_tables" "$SCRIPT_DIR/test_ir_tables.c" "$REPO_ROOT/payload/source/ir_encoder.c" "$REPO_ROOT/payload/source/ir_tables.c" && "$BUILD_DIR/test_ir_tables"
# Blob from a remote to the Hub (rf_blob.c): a learned IR code, resume, repeated and stray END, damage
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_blob_rx" "$SCRIPT_DIR/test_rf_blob_rx.c" "$REPO_ROOT/payload/source/rf_blob.c" "$REPO_ROOT/payload/source/sha256.c" -lpthread && "$BUILD_DIR/test_rf_blob_rx"
# Remote: images too large in pixels are refused before they are decoded
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_png_pixel_limit" "$SCRIPT_DIR/test_remote_png_pixel_limit.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && \
    HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_png_pixel_limit"
build_test -Wall -O2 -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_button_list" "$SCRIPT_DIR/test_rf_button_list.c" "$REPO_ROOT/payload/source/rf_button_list.c" "$REPO_ROOT/payload/source/cJSON.c" -lm && "$BUILD_DIR/test_rf_button_list"
build_test -Wall -O2 -fsanitize=address -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_rf_keymap_lock" "$SCRIPT_DIR/test_rf_keymap_lock.c" "$REPO_ROOT/payload/source/rf_keymap.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm
# Remote: a redraw requested while a frame is drawn (fb_present wrapped by the test)
build_test -Wall -O2 -Wl,--wrap=fb_present -I"$REPO_ROOT/payload/source" -I"$REPO_ROOT/payload/source/remote" -o "$BUILD_DIR/test_remote_redraw_request" "$SCRIPT_DIR/test_remote_redraw_request.c" \
    "$REPO_ROOT"/payload/source/remote/{remote_config,remote_fb,remote_i18n,remote_input,remote_power,remote_battery,remote_flightlog,remote_present,remote_rf,remote_rf_ota,remote_rf_sync,remote_ha,remote_ir,remote_blob,remote_ir_tx,remote_ir_rx,remote_ir_codec,remote_ui_ir_learn,remote_state,remote_ui,remote_ui_activities,remote_ui_devices,remote_ui_numpad,remote_ui_favorites,remote_ui_gestures,remote_ui_pairing,remote_ui_menu,remote_ui_help,remote_ui_sleep,remote_ui_steps,remote_ui_fixes,remote_ui_activity,remote_link,remote_ui_settings,remote_ui_settings_actions,remote_theme,remote_ui_scroll,remote_transition,remote_nav,remote_plugin,remote_plugin_app,remote_plugin_view,../remote_plugin_pkg}.c \
    "$REPO_ROOT"/payload/source/{remote_stock_icons,cJSON,sha256,timezone_db}.c -lpthread -lm && \
    HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_remote_redraw_request"
ASAN_PRELOAD=$(ldd "$BUILD_DIR/test_rf_keymap_lock" 2>/dev/null | grep libasan | awk '{print $3}' || true)
HARMONY_MOCK_DIR="/tmp/harmony_mock" LD_PRELOAD="${ASAN_PRELOAD:+$ASAN_PRELOAD:}$BUILD_DIR/libmock_hardware.so" "$BUILD_DIR/test_rf_keymap_lock"
# The icon archive kept for the icons in use: one stem for every variant of a name (icon_trim.c)
build_test -Wall -Wextra -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I"$REPO_ROOT/payload/source" -o "$BUILD_DIR/test_icon_trim_stem" "$SCRIPT_DIR/test_icon_trim_stem.c" "$REPO_ROOT/payload/source/icon_trim.c" "$REPO_ROOT/payload/source/icon_pack.c" "$REPO_ROOT/payload/source/cJSON.c" -lpthread -lm && "$BUILD_DIR/test_icon_trim_stem"
