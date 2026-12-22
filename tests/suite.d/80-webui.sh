# Web UIs (legacy android-app/ and new frontend/): Node tests with a stand-in DOM and a stubbed
# fetch, no browser and no Hub. Skipped when node is not installed.
webui_node_test() {
    if command -v node >/dev/null 2>&1; then
        node "$SCRIPT_DIR/$1"
    else
        echo "    (node not found, $1 skipped)"
    fi
}
echo "[-] Running web UI tests..."
webui_node_test test_frontend_auth.mjs
webui_node_test test_frontend_connection.mjs
webui_node_test test_webui_keymap_load.mjs
webui_node_test test_webui_numpad.mjs
webui_node_test test_webui_gestures.mjs
webui_node_test test_webui_command_port.mjs
webui_node_test test_webui_test_blast_repeats.mjs
webui_node_test test_webui_blaster_assignment.mjs
webui_node_test test_webui_combined_device.mjs
webui_node_test test_webui_device_templates.mjs
# RF remote page: auto-map wiring and aliases, no device scope for a remote without a screen
webui_node_test test_webui_remote_slots.mjs
# Both UIs draw the home control keys where the remote sends them: Light 2 is Ha2 (#825)
webui_node_test test_webui_home_keys.mjs
# Legacy UI: a key binding keeps the command slot it names (commandId, transport, plugin)
webui_node_test test_webui_binding_slots.mjs
# Legacy UI: RF button fallback display and explicit none override (#387)
webui_node_test test_webui_legacy_fallback.mjs
# Sleep timer next to Power Off: durations, time left, cancel, the sleep_timer event (issue #338)
webui_node_test test_webui_sleep_timer.mjs
webui_node_test test_webui_idle_activities.mjs
# Legacy UI: the header links to the Hub's new app (/app/)
webui_node_test test_webui_new_app_link.mjs
# Neither web UI loads the Hub's root, which opens the new app (/app/)
python3 "$SCRIPT_DIR/test_webui_root_links.py"
webui_node_test test_frontend_b25.mjs
webui_node_test test_webui_dead_routes.mjs
# Every Hub path the two UIs call has a handler in payload/source
python3 "$SCRIPT_DIR/test_webui_routes.py"
webui_node_test test_webui_form_limits.mjs
# The MQTT command preview shows the topic the Hub publishes on (#637)
webui_node_test test_webui_mqtt_topic.mjs
# Rows do not hide their input fields (#620)
webui_node_test test_webui_row_fields.mjs
# Renderer import versions and Android backup flags of both UIs (static checks)
python3 "$SCRIPT_DIR/test_webui_packaging.py"
webui_node_test test_webui_i18n.mjs
# The Wi-Fi setup over USB switch keeps the Ethernet settings in both UIs
webui_node_test test_webui_usb_wifi_toggle.mjs
webui_node_test test_webui_kernel_packages.mjs
# Legacy UI follows a Hub update to its real end: failure, restart, version
webui_node_test test_webui_hub_update_state.mjs
# The update banner button starts the Hub update
webui_node_test test_webui_update_banner.mjs
# Plugin devices: boolean config fields are checkboxes, default commands keep irKeyCode / irWhen
webui_node_test test_webui_plugin_fields.mjs
# Device setup page: the Bluetooth pairing poll follows pairing mode, the PIN prompt asks again on a bad entry
webui_node_test test_webui_bt_pair_poll.mjs
# Virtual remote editor: drag a button onto another slot to swap or move it
webui_node_test test_webui_remote_drag.mjs
# Visual & functional RF remote improvements: font size, numpad/favorites settings, copy slot, widths, confirm
webui_node_test test_webui_rf_visual_improvements.mjs
# Legacy UI: an activity's remote uses the activity's devices, also where the old default was saved (#473)
webui_node_test test_webui_activity_scope.mjs
webui_node_test test_webui_phase2_editors.mjs
webui_node_test test_webui_binding_values.mjs
# Legacy UI: compressed RAM (zram) on the System page
webui_node_test test_webui_zram.mjs
