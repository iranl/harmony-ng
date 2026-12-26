# Test coverage map

Which features have an automated test that proves them, how strong that proof is, and which have
none. Roadmap task 0.5. The rows come from the documents that describe the features
([API.md](API.md), [REMOTE.md](REMOTE.md), [HARMONY_RF_PROTOCOL.md](HARMONY_RF_PROTOCOL.md), the
install guides), not from the list of tests, so a feature without a test shows.

The web apps are not repeated here: [PARITY_REPORT.md](PARITY_REPORT.md) has the proof per function
of the new app, [UI_INVENTORY.md](UI_INVENTORY.md) the functions of the legacy one.

## How to read and keep it

- **asserted**: a test checks the result the feature promises, refusals included.
- **partly**: a test checks a part; the last column says what is not checked.
- **none**: no test.
- "Asserted" is about the code on a computer: daemons built for the host, scripts in a sandbox, a
  socket pair for the radio, fake devices for the tools. What only hardware shows is in
  [section 5](#5-what-a-machine-cannot-prove).

`tests/test_coverage_map.py` fails when a test named here is gone, when a section of API.md has no
row, and when a test file is run by no suite. So: rename or remove a test, change its name here;
add a section to API.md, add a row (`none` is a valid answer); close a gap, change its row.
Nothing checks that "asserted" is still true: a review of a test change does.

### How it was made

Audited on `main` at `64a31a99b` (2026-12-22, 0.153), with 11.7 added after it. The opening comment of every test file was
read, and the checks themselves for the updates, backup, network, accounts and pairing rows. The
other rows rest on what the tests say they check, so a proof there may be weaker than it reads.

**Mutations.** 33 changes that remove a guard were made one at a time, each run against the test
named for it. 18 were in what the three new tests cover (roles, imports, pairing window), 15 in the
older tests of updates, recovery, accounts, Wi-Fi, RF and held infrared keys. Four of those 15
guards had no test at all, and got one here:

- the digest of a downloaded Hub package, against the signed manifest (`test_update_apply.py`);
- the digest of the image a remote receives over RF (`test_remote_rf_decoders.c`);
- deleting the last admin account (`test_auth_hardening.py`);
- a factory reset without the word RESET (`test_kernel_incomplete_gates.py`).

With these, each of the 33 makes a test fail. Rows without a mutation are likely to hide more.

**Coverage run.** The firmware suite run with gcov, on the tree before the last tests were added,
executed 88 % of the lines of the Hub's C code and 76 % of the remote's (own code, without the
bundled libraries). It was used only to look for gaps. The figures are a floor, since a process that
a signal kills writes no counts, and an executed line is not a checked one: the four guards above
are the example.

## 1. Hub: HTTP, WebSocket and MQTT API

The number is the section of API.md.

| Feature | Tests | Proof | Missing |
|---|---|---|---|
| 1.1 Health check | `test_http_server_replies.py` | asserted | |
| 1.2 Status | `test_status.py`, `test_boot_time.py`, `test_openapi.py` | asserted | |
| 1.3 System information | `test_status.py`, `test_log_levels_api.py` | partly | memory, load and flash figures are not compared with a source |
| 1.4 Disk space | `test_hub_route_checks.py` | partly | the figures |
| 1.5 Network status, USB storage, kernel packages | `test_network_status_limit.py`, `test_usb_storage.py`, `test_kernel_packages.py` | asserted | |
| 1.6 Background services | `test_bt_api_checks.py` | partly | turning the RF service off and on (`/api/services/rf-toggle`) |
| 1.7 Logs | `test_log_levels_api.py`, `test_hub_log.c`, `test_init_log_cap.py` | asserted | |
| 1.8 Icons and assets | `test_hub_route_checks.py`, `test_icon_pack.c`, `test_icon_pack_verify.c`, `test_icon_proxy_limits.py`, `test_icon_trim.py`, `test_icon_trim_stem.c` | asserted | |
| 1.9 Settings | `test_config_safe_writes.py`, `test_update_repo_setting.py`, `test_log_levels_api.py`, `test_settings_threads_tsan.py`, `test_hub_led_settings.py`, `test_hub_led_night.c`, `test_icon_trim.py` | partly | not every setting is saved and read back |
| 1.10 Reboot and factory reset, with their refusals | `test_kernel_incomplete_gates.py`, `test_update_api_once.py`, `test_safe_reboot.py`, `test_factory_reset_sh.py`, `test_factory_reset_wipe.py` | asserted | |
| 1.11 Discovery (mDNS) | `test_mdns.py`, `test_mdns_packet.c`, `test_no_lan_responders.py` | asserted | |
| 1.12 Logitech protocol | `test_hbus.py`, `test_hbus_aioharmony.py`, `test_hbus_config.c`, `test_hbus_pending.py`, `test_ssdp.py`, `test_ssdp_address.c` | asserted | |
| 1.13 Key latency | `test_key_latency.c`, `test_key_latency_api.py`, `test_rf_key_latency_fields.c` | asserted | |
| 2.1 Update status | `test_update_api_once.py`, `test_update_state_push.py` | asserted | |
| 2.2 Check for updates, channels | `test_update_channel_notice.py`, `test_update_api_once.py`, `test_ota_channel.c` | asserted | |
| 2.3 Apply an update: signature, digests, full flash, power cut | `test_update_apply.py`, `test_ota_verify.c`, `test_update_downloads.py`, `test_update_sh.py` | asserted | |
| 2.3 Apply an update: kernel and root file system | `test_update_kernel6.py`, `test_flash_image.c`, `test_kernel_incomplete_gates.py` | asserted | |
| 2.3 Apply an update: goes back when the new version does not work or cannot be put in place | `test_update_trial.py`, `test_update_state_push.py` | asserted | |
| 2.3 Apply an update: not during an activity switch | `test_update_activity_guard.py`, `test_update_reboot_waits.py` | asserted | |
| 2.4 Development builds | `test_update_dev_api.py`, `test_update_dev_channel.py`, `test_dev_ota_workflow.py`, `test_publish_dev_ota.py` | asserted | |
| 2.5 Crossing to the 64-bit time platform | `test_update_time64_crossing.py`, `test_update_platform_guard.py` | asserted | |
| 3.1 Inventory | `test_inventory_string_ids.py`, `test_combined_device.py`, `test_device_inputs_hub.py` | asserted | |
| 3.2 Save a device | `test_save_json_types.py`, `test_device_save_ranges.py`, `test_device_inputs_hub.py`, `test_devices_reorder.py`, `test_name_sanitize.py` | asserted | |
| 3.3 Delete a device | `test_device_delete_in_use.py` | asserted | |
| 3.4 Commands of a device | `test_config_cache_race.py` | partly | the content of the answer |
| 3.5 Save a command | `test_command_api_edge_cases.py`, `test_command_port_order.py`, `test_command_icons.py` | asserted | |
| 3.6 Batch import of commands | `test_combined_device.py`, `test_command_api_edge_cases.py` | asserted | |
| 3.7 Delete a command | `test_command_api_edge_cases.py` | partly | the `/ir/` and `/bt/` aliases |
| 3.8 Device MQTT test | `test_mqtt_v2.py` | asserted | |
| 3.9 HTTP and TCP devices | `test_net_device_command.py`, `test_net_tcp_close_delay.py`, `test_net_resolve_once.c`, `test_net_queue_full.py`, `test_net_live_sends.py`, `test_tls_fetch.py` | asserted | |
| 3.10 Combined devices | `test_combined_device.py` | asserted | |
| 3.11 Combine devices: the new device, renamed commands, every reference moved, a failed map write puts all back | `test_device_combine.c`, `test_device_combine_hub.py` | partly | refused while an activity runs; a map saved by an editor meanwhile |
| 3.12 Linked devices | `test_plugin_events.py`, `test_device_combine.c` | asserted | |
| 4.1, 4.2, 4.3 Activities, state, start | `test_activity_queue.py`, `test_activity_double_start.py`, `test_activity_switch_timing.py`, `test_activity_restore.py`, `test_orchestrator_tail.py`, `test_orch_trace.c`, `test_activity_sim_devices.py`, `test_orch_machine.c`, `test_orch_states.c`, `test_orch_thread.c`, `test_orch_takeover.c` | asserted | |
| 4.3a A step that failed: ask, abort, the answer | `test_orch_contract.c`, `test_step_contract.py`, `test_cmd_actions.py` (MQTT) | asserted | |
| 4.3b Restart the running activity | `test_orch_machine.c`, `test_route_roles.py`, `test_remote_numpad.c` | asserted | `POST /api/activity-restart` over HTTP (the orchestrator and the role are tested, the route's 409 and 400 answers only by reading) |
| 4.4 Stop, power off | `test_poweroff_activity.py`, `test_activity_queue.py`, `test_co_simulation.py`, `test_orch_trace.c`, `test_activity_sim_devices.py`, `test_orch_machine.c`, `test_orch_takeover.c` | asserted | |
| 4.4a Sleep timer | `test_sleep_timer.c`, `test_sleep_timer_ws.py` | asserted | |
| 4.4b Power one device | `test_device_power.py`, `test_orch_trace.c`, `test_orch_takeover.c` | asserted | |
| 4.5 Cancel, reset the interlock | `test_activity_queue.py`, `test_openapi.py`, `test_orch_trace.c`, `test_orch_machine.c`, `test_orch_thread.c`, `test_orch_takeover.c` | asserted | |
| 4.6 Save an activity | `test_activity_save_match.py`, `test_save_json_types.py`, `test_sanitize_activity_steps.c`; `complete`, `verify`, `on_fail`: `test_orch_contract.c`, `test_step_contract.py` | asserted | |
| 4.6a Activity inputs | `test_input_switching.py`, `test_device_inputs_hub.py` | asserted | |
| 4.6b What the device state leaves out, which state counts | `test_state_rule.c`, `test_device_state.c`, `test_orch_contract.c`, `test_orch_takeover.c`, `test_activity_sim_devices.py` | asserted | |
| 4.6c Conditions and branches | `test_orch_if.c`, `test_activity_conditions.py`, `test_sanitize_activity_steps.c`, `test_device_state.c`; what else reads steps: `test_rf_push_steps.c`, `test_rf_step_state.c`, `test_hbus_config.c`, `test_ha_catalog.c`, `test_migrate_keep_transport.py`, `test_webui_binding_values.mjs` | asserted | |
| 4.7 Delete an activity | `test_orchestrator_tail.py`, `test_activity_queue.py`, `test_device_delete_in_use.py` | asserted | |
| 4.8 Test a sequence | `test_activity_test_sequence.py` | asserted | |
| 4.9 Progress webhook | `test_ws_events.py`, `test_auth_hardening.py` | asserted | |
| 4.10 Reload, sync | `test_config_cache_race.py`, `test_orchestrator_tail.py` | partly | that a file changed by hand is used after a reload |
| 4.11 Help | `test_activity_help_answer.py`, `test_activity_help_fix.py`, `test_activity_help_state.py`, `test_orch_trace.c`, `test_activity_sim_devices.py`, `test_orch_machine.c`, `test_orch_takeover.c` | asserted | |
| 4.12, 4.13 Activity keys, favorites | `test_activity_keys_api.py`, `test_rf_keymap_api.c`, `test_rf_api_keys.c` | asserted | |
| 5.1, 5.2 Send infrared, Pronto | `test_ir_send_status.py`, `test_dispatch_commands.py`, `test_ir_encoder.c`, `test_ir_press_frames.py`, `test_ir_hold.py` | asserted | |
| 5.2a Learn infrared | `test_ir_learn_capture.c`, `test_ir_rx_decode.c` | asserted | |
| 5.2b Infrared from a screen remote | `test_rf_blob_rx.c`, `test_rf_ir_push.c`, `test_ir_tables.c`, `test_remote_rf_decoders.c` | partly | the learned code from a remote, the code and the remote `RF_MSG_IR_PLAY` names, the IR protocol table and the blob routing are checked; the "RF remote" output (`0x80`), the body and answers of `POST /api/rf/ir-play`, `/api/ir-learned` and its event, and the remote's own emitter and receiver are not |
| 5.3 Button press, MQTT | `test_mqtt_device_command.py`, `test_route_alias_role.py` | asserted | |
| 5.4 Raw infrared | `test_ir_raw.py` | asserted | |
| 5.5 Capture mode | `test_ir_capture_mode_race.c`, `test_ir_rx_wait_cpu.c`, `test_ws_events.py` | asserted | |
| 6.1 Bluetooth status | `test_ws_events.py`, `test_device_state_hub.py` | asserted | |
| 6.2, 6.2a Host pairing, PIN | `test_bt_pairing_pin_api.py`, `test_bt_ps3_pin.c`, `test_bt_hub_btstack.c` | asserted | |
| 6.2b Classic HID remote as an input | `test_bt_classic_input.c`, `test_plugin_device_save.py`, `test_route_alias_role.py` | asserted | |
| 6.2c Classic HID remote passed through | `test_bt_remote_live.c`, `test_bt_classic_input.c` | asserted | |
| 6.3, 6.4, 6.5 Connect, disconnect, link a device | `test_bt_api_checks.py`, `test_bt_connect_commands.py`, `test_bt_link_retry.c` | asserted | |
| 6.5a Forget a host | `test_bt_forget_host.py`, `test_bt_forget_host_cmd.c` | asserted | |
| 6.6 Bluetooth remote: scan and pairing | `test_bt_le_pair_window.c`, `test_hub_route_checks.py`, `test_bt_api_checks.py` | partly | starting and stopping a scan, and pairing the remote found |
| 6.7 Bluetooth remote: keys | `test_bt_remote_layer.c`, `test_bt_remote_hold.c`, `test_bt_remote_live.c`, `test_hub_route_checks.py` | asserted | |
| 6.8 Bluetooth mouse | `test_auth_hardening.py` | partly | the movement that reaches the host |
| 6.9 Bluetooth replies | `test_bt_ack.py`, `test_bt_ack_e2e.c`, `test_bt_reply.c` | asserted | |
| 6.10 Bluetooth adapters | `test_bt_adapters.c`, `test_bt_route.c`, `test_bt_ack_multi.c`, `test_bt_adapters_api.py` | partly | two radios at once on hardware |
| 7.1 RF status | `test_rf_status_json.c`, `test_rf_status_push.py`, `test_rf_battery.c`, `test_rf_radio_silent.py` | asserted | |
| 7.2 RF pairing window, button, refusals | `test_rf_pairing_window.c`, `test_rf_api_params.c`, `test_rf_slot_map.c` | asserted | |
| 7.2 RF unpairing | `test_rf_unpair_backup.c`, `test_rf_released_slot.c`, `test_rf_pairing_window.c` | asserted | |
| 7.3 Raw RF frame | `test_rf_api_params.c`, `test_route_roles.py` | asserted | |
| 7.4 Remote settings, configuration push | `test_rf_push_stream.c`, `test_rf_push_again.c`, `test_rf_push_targets.c`, `test_rf_push_ui_opts.c`, `test_rf_restart_state.py` | partly | the routes that start a push, a pull, a sync and a sleep |
| 7.5 Direct buttons, update of a remote over RF | `test_rf_ota_lifecycle.c`, `test_rf_ota_dev.c`, `test_rf_sender_retries.c`, `test_rf_api_params.c`, `test_rf_api_body.c` | partly | `/api/rf/ota-status` |
| 7.6 Key maps, layers, copy | `test_hub_route_checks.py`, `test_rf_mapping_copy.py`, `test_rf_keymap_layer.c`, `test_rf_keymap_long_double.c`, `test_rf_keymap_fallback.c` | asserted | |
| 7.7 Remote plugins: install, update, remove, the remote's room, records, controls | `test_remote_plugins_api.py`, `test_rf_plugin.c`, `test_remote_plugin.c`, `test_remote_plugin_pkg.c` | partly | an install end to end: the routes run against a fake hub_rf, hub_rf and the remote are tested apart |
| 7.7 Remote plugin marketplace: signed catalog, added repositories, download | `test_remote_plugin_catalog.c`, `test_remote_plugins_api.py` | asserted | |
| 7.7 Remote apps: runtime, keys, the gateway to the Hub | `test_remote_plugin_app.c`, `test_remote_plugin_gateway.c` | asserted | |
| 8.1 MQTT | `test_mqtt_v2.py`, `test_mqtt_client_io.c`, `test_mqtt_sequencer_sends.py`, `test_mqtt_ha_template.py` | asserted | |
| 8.2 Wi-Fi: test, fall back, forget, country | `test_wifi_test_recover.py`, `test_network_settings_api.py`, `test_wpa_conf.c`, `test_usb_wifi.py` | asserted | |
| 8.2 Wi-Fi: scan | `test_wpa_conf.c`, `test_route_roles.py` | asserted | |
| 8.3 Ethernet | `test_network_settings_api.py`, `test_ethernet_apply.py`, `test_network_manager_sh.py`, `test_usb_eth_ifname.c` | asserted | |
| 9.1 Export | `test_backup_bundle_all.py`, `test_backup_busy_release.py`, `test_backup_secrets.py` | asserted | |
| 9.2 Import: every part checked, all or nothing | `test_import_validate.py`, `test_backup_bundle_all.py`, `test_import_slot_map.py`, `test_request_body_limit.py` | asserted | |
| 9.2 Import: secrets left out are kept, and never go to another address | `test_backup_secrets.py` | asserted | |
| 9.2 Import: does not lock the owner out (network, accounts) | `test_import_lockout.py` | partly | an `auth` text section with only a `user` account |
| 9.3 Encrypted gist backups: sealing (PBKDF2 vectors, the AES-GCM file of Python's cryptography), the rules (10 automatic, 10 manual, unchanged skipped, schedule), setup, upload, restore, decrypt, delete, a gist gone on GitHub | `test_backup_seal.c`, `test_tls_fetch.py`, `test_backup_gist.c`, `test_backup_gist.py` | partly | the automatic run from the timer (the rules are unit-tested), GitHub over TLS |
| 10 WebSocket messages and events | `test_ws_events.py`, `test_ws_keepalive.py`, `test_cmd_actions.py`, `test_hub_events.c`, `test_step_contract.py` | asserted | |
| 11.1 Accounts, Basic authentication | `test_auth_hardening.py`, `test_auth_switch_on_list.py`, `test_auth_lifecycle_metadata.py` | asserted | |
| 11.2, 11.3 Sessions, access tokens | `test_app_token.py`, `test_auth_hardening.py` | asserted | |
| 11.4 WebSocket authentication | `test_ws_auth.py`, `test_http_auth_recheck.c`, `test_hub_ws_tick_gen.c` | asserted | |
| 11.5 Roles, every route and WebSocket action | `test_route_roles.py`, `test_route_alias_role.py` | asserted | |
| 11.6 Account and token routes | `test_app_token.py`, `test_auth_hardening.py` | asserted | |
| 11.7 OpenID Connect login | `test_oidc_login.py`, `test_oidc_claims.c`, `test_route_roles.py` | asserted | |
| 11.8 SSH authorized keys | `test_ssh_keys_api.py`, `test_ssh_keys.c` | asserted | |
| 11 Requests from other web sites and broken requests | `test_lan_request_guards.py`, `test_malformed_input.py`, `test_http_worker_timeouts.py` | asserted | |
| 12.1, 12.2, 12.3, 12.6 Home Assistant bridge, catalog, devices | `test_ha_bridge.c`, `test_ha_bridge_api.py`, `test_ha_catalog.c`, `test_ha_bridge_wiring.c` | asserted | |
| 12.4 Home Assistant commands | `test_ha_command.c`, `test_ha_transport.py`, `test_ha_values.py`, `test_ha_refused_press.c` | asserted | |
| 12.5, 12.7 Home Assistant state, changed sections | `test_ha_bridge_api.py`, `test_device_state_reports.py` | asserted | |
| 13.1, 13.2, 13.3, 13.4, 13.5, 13.6 Device state | `test_device_state.c`, `test_rf_cmdstate.c`, `test_device_state_hub.py`, `test_device_state_reports.py`, `test_activity_sim_devices.py` | asserted | |
| 14.1, 14.2, 14.3, 14.4, 14.5, 14.6, 14.7 Device command events | `test_device_command.py`, `test_device_command.c`, `test_bt_ack_e2e.c`, `test_ha_command.c`, `test_orch_holds.c`, `test_plugin_reply.c`, `test_step_contract.py` | asserted | |

Not in API.md:

| Feature | Tests | Proof | Missing |
|---|---|---|---|
| Start, emergency boot after six failed starts | `test_hub_boot_counter.py`, `test_init_network_once.py`, `test_init_flash_writes.py`, `test_rc_fallback_serial.py`, `test_rc_no_ng_pro_ethernet.py` | asserted | |
| Network scripts, USB network | `test_network_manager_sh.py`, `test_start_usb_eth_kernel6.py` | partly | `stop_usb_eth.sh` |
| SSH on the Hub, keys only | `test_hub_ssh_keys_only.py`, `test_ssh_ed25519_checks.py` | asserted | |
| Accounts from the console (`hub_user.sh`) | `test_hub_user_sh.py`, `test_hub_user_tokens.py` | asserted | |
| Clock and time zones | `test_sntp_agreement.c`, `test_sntp_reply.c`, `test_timezone_db.c` | asserted | |
| Configuration files on a full flash or cut | `test_config_safe_writes.py`, `test_config_unreadable.py`, `test_atomic_file.c`, `test_config_snap.c` | asserted | |
| Macros, command classes, timed holds | `test_hw_macro_and_classes.c`, `test_hw_hold.c`, `test_orch_holds.c`, `test_step_hold.py` | asserted | |
| Plugins: install, signature, run, stop | `test_plugin_mgr.c`, `test_plugin_datagrams.py`, `test_plugin_device_save.py`, `test_plugin_pair_listen.py` | asserted | |
| Plugins: events from the Hub (`plugin_events`) | `test_plugin_events.py`, `test_plugin_events.c`, `test_device_command.c`, `test_device_state.c`, `test_ha_command.c`, `test_hub_events.c`, `test_plugin_mgr.c` | asserted | |

## 2. Remotes

Touchscreen remotes unless named; the sections are those of REMOTE.md.

| Feature | Tests | Proof | Missing |
|---|---|---|---|
| Serial bootstrap | `test_bootstrap_serial.py` | asserted | |
| USB network and SSH | `test_remote_usb_gadget_sh.py`, `test_remote_usb_start_cmd.py` | asserted | |
| Recovery when `remote_ui` does not start | `test_remote_supervisor.sh`, `test_remote_rcs_watchdog.py`, `test_remote_crash_handler.c` | asserted | |
| Update received over RF: digest, resume, full flash, backup | `test_rf_ota_resume.c`, `test_remote_rf_decoders.c`, `test_remote_stray_ota_data.c` | asserted | |
| Files of older builds | `test_remote_migrate.c`, `test_remote_migrate.sh` | asserted | |
| Flight recorder, logs | `test_remote_flightlog.c`, `test_remote_log.c` | asserted | |
| Sleep, wake, watchdog | `test_remote_power_paths.c`, `test_remote_key_wake.c`, `test_remote_wdt_race.c` | asserted | |
| Battery level | `test_remote_battery.c` | asserted | |
| Status bar, clock | `test_remote_battery_header.c`, `test_remote_clock_format.c`, `test_remote_send_indicator.c` | asserted | |
| Keys: press, hold, release, layers, long press | `test_remote_key_release.c`, `test_remote_key_counter.c`, `test_remote_key_wake.c` | asserted | |
| Screens: activities, devices, gestures, number pad, Help | `test_remote_mock_ui.c`, `test_remote_gestures.c`, `test_remote_numpad.c`, `test_remote_activity_follow.c` | asserted | |
| Step of a switch, single fixes of Help | `test_remote_steps.c` (with hub_rf's senders), `test_remote_help_clock.c`, `test_remote_key_wake.c` (OK held, OK on a dark screen) | asserted | |
| Settings menu | `test_remote_settings_screens.c`, `test_remote_settings_files.c` | partly | that every setting acts, not only that it is drawn and saved |
| Factory reset and reboot from the menu | `test_factory_reset_wipe.py`, `test_remote_power_paths.c`, `test_remote_settings_screens.c` | partly | the menu: the confirmation before the script runs |
| Settings synced with the Hub | `test_rf_unpair_backup.c`, `test_remote_hebrew_sync.c` | partly | each field in both directions |
| Pairing screen | `test_remote_pairing_entry.c` | partly | a pairing from start to end between the two real programs |
| Themes, languages | `test_remote_theme_font.c`, `test_remote_theme_schedule.c`, `test_remote_i18n.c`, `test_remote_hebrew.c`, `test_remote_text_usb.py` | asserted | |
| Companion and Smart Control: keys, releases, long press | `test_rf_companion_timeout.c`, `test_rf_companion_race.c`, `test_rf_keymap_long_double.c` | asserted | |
| Icons from the stock firmware | `test_harmony_firmware_flash.py`, `test_harmony_firmware_7z.py`, `test_icons_offline.py` | asserted | |

## 3. RF protocol

The sections are those of HARMONY_RF_PROTOCOL.md.

| Feature | Tests | Proof | Missing |
|---|---|---|---|
| 3 Frames, foreign slots, broken frames | `test_rf_frame_fields.c`, `test_rf_frame_fuzz.c`, `test_rf_foreign_slot.c` | asserted | |
| 4.2 Power modes | | none | the frames of `rf_set_power_mode()` |
| 4.3 Table of paired devices | `test_rf_slot_map.c`, `test_rf_released_slot.c` | asserted | |
| 4.4 Pairing state machine | `test_rf_pairing_window.c`, `test_rf_slot_map.c` | asserted | |
| 5.1 Messages, acknowledgements | `test_rf_ack_match.c`, `test_rf_ack_wait.c`, `test_remote_rf_decoders.c` | asserted | |
| 5.2 Keys: counter, order, queue | `test_rf_key_counter.c`, `test_rf_key_channel.py`, `test_rf_key_queue.c` | asserted | |
| 5.2 Icons, labels, device lists | `test_rf_push_button_icons.c`, `test_rf_push_device_icons.c`, `test_rf_push_hebrew_labels.c`, `test_device_icons.c` | asserted | |
| 5.2 Step of a switch, single fixes of Help | `test_rf_step_state.c`, `test_rf_fix.c`, `test_rf_switch_notice.c`, `test_remote_steps.c`, `test_step_contract.py` | asserted | |
| 5.3 Home Assistant devices | `test_rf_ha_values.c`, `test_remote_shared_state.c` | partly | the remote's side of a slider value |
| 7.4.1 A USB radio on a Linux host | `test_rf_restart_state.py` | partly | the serial link of a real USB radio |

## 4. Installation and tools

| Feature | Tests | Proof | Missing |
|---|---|---|---|
| Install a Hub (one command, resume, order) | `test_install_hub.py` | asserted | |
| Root over USB, over the LAN | `test_root_hub_usb_lan_address.py`, `test_root_hub_skin.py`, `test_root_hub_lan.py`, `test_root_boot_scripts.py`, `test_hid_usbfs.py` | asserted | |
| Stock backup before anything is written | `test_root_hub_stock_backup.py`, `test_backup_hub_check.py`, `test_hub_tools_target.py` | asserted | |
| Deploy a Hub | `test_deploy_hub_restart.py`, `test_deploy_hub_kernel_check.py`, `test_deploy_hub_space.py`, `test_deploy_hub_switch.py`, `test_deploy_hub_ssh_guard.py`, `test_deploy_hub_webui_archive.py` | asserted | |
| Linux 6.18 on a Hub, and back | `test_install_kernel6.py`, `test_check_fallback_modules.py`, `test_modprobe_sh.py`, `test_init_keep_pskeys.c` | asserted | |
| Install a remote, root it, deploy it | `test_install_remote.py`, `test_deploy_remote_failures.py`, `test_setup_remote_issue_483.py`, `test_usb_state.py`, `test_usb_state_adapter.py` | asserted | |
| Linux 6.18 on a remote, and back | `test_install_remote_kernel6.py` | asserted | |
| Return to stock, factory reset tool | `test_restore_stock.py`, `test_factory_reset_tool.py`, `test_factory_reset_wipe.py` | asserted | |
| Import the Logitech setup | `test_migrate_stock_config.py`, `test_migrate_multi_transport.py`, `test_migrate_companion_maps.py`, `test_deploy_hub_stock_import.py` | asserted | |
| Wi-Fi over USB | `test_set_wifi_usb.py`, `test_usb_wifi.py`, `test_usb_wifi_scripts.py` | asserted | |
| Find Hubs on the network | `test_hub_discovery.py`, `test_hub_discovery_daemon.py` | asserted | |
| Recover from U-Boot: load a kernel | `test_uboot_loady_boot.py`, `test_uboot_mm_load.py`, `test_serve_dropbear.py` | asserted | |
| Recover from U-Boot: stop the boot, send files over serial | | none | `tools/uboot_catch.py`, `tools/serial_push.py` |
| Release: manifest, platform, bundles, installer archives, notes | `test_publish_ota_platform.py`, `test_release_bundle_docs.py`, `test_package_installer.py`, `test_release_notes_length.py`, `test_bump_version.py` | asserted | |
| Builds of the downloaded programs | `test_build_downloads.sh`, `test_build_btstack_patch.sh` | partly | the scripts for BlueZ, e2fsprogs, wpa_supplicant and the plugins |

## 5. What a machine cannot prove

For the hardware checklist of a release (roadmap 0.8). The tests above pass with all of these broken:

- **Flash and boot**: an update written to the real flash and started, with the power cut once
  while it writes; the fallback boot and the emergency boot; a factory reset and the return to
  stock, on Linux 6.18 and on the stock kernel.
- **Radio**: pairing and unpairing each family of remote; range and lost frames; an RF update from
  start to end; a push to two remotes; a Hub that restarts between two keys.
- **Infrared**: that a device obeys each emitter (built in, jack 1, jack 2, the Pro's outputs), a
  held key, and a code learned from a real remote.
- **Bluetooth**: pairing, reconnection and wake of a real television, console and computer; the
  Bluetooth remote's scan and pairing.
- **Network**: joining a real Wi-Fi network, a wrong password that falls back, a restored network,
  USB Ethernet adapters, two bands, a router that restarts, a wrong fixed address that goes back.
- **Remote**: battery life, sleep and wake on the cradle and off it, the touch panel, the vibration,
  what the screen looks like.
- **USB**: the root and deploy tools on Windows, macOS and Linux with a real device in each mode.

## 6. Gaps, worst first

1. **A whole pairing** between the real `hub_rf` and the real `remote_ui`: each side is tested
   against a script, never against the other (7.2, section 2).
2. **Bluetooth remote**: the scan and the pairing it leads to (6.6).
3. **The remote's own factory reset**: the confirmation in its menu (section 2).
4. **An `auth` text section with only a `user` account**, imported on a Hub without `users.json`,
   turns authentication on without an admin (9.2).
5. **RF routes without a test**: push, pull, sync, sleep, update status, and turning the service off
   (1.6, 7.4, 7.5).
6. **Recovery tools** `uboot_catch.py` and `serial_push.py`, used when nothing else works
   (section 4).
7. **Settings read back one by one**, on the Hub and between the Hub and a remote (1.9, section 2).
8. **Smaller**: `stop_usb_eth.sh`, `rf_set_power_mode()`.
