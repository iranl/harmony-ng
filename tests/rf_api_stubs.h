/* Link stubs for the parts of hub_rf that rf_state.c and rf_api.c call (shared by the unit tests
 * that link those two files: test_rf_status_json.c, test_rf_model.c, rf_status_sample.c) */
#ifndef RF_API_STUBS_H
#define RF_API_STUBS_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "../payload/source/rf_blob.h"
#include "rf_plugin_stubs.h"

bool is_ota_busy(void) { return false; }
bool is_slot_direct_mode(int slot) { (void)slot; return false; }
const char *get_current_activity(void) { return "-1"; }
void start_pairing_mode(int slot) { (void)slot; }
void stop_pairing_mode(void) {}
void unpair_device(int slot) { (void)slot; }
uint8_t g_tx_seq = 0;
static int g_radio_writes __attribute__((unused)) = 0;
void rf_write_cmd(const uint8_t *b, size_t l) { (void)b; (void)l; g_radio_writes++; }
int rf_send_frame(uint8_t pipe, uint8_t msg_type, uint8_t flags, const uint8_t *payload, size_t len) {
    (void)pipe; (void)msg_type; (void)flags; (void)payload; (void)len; return 0;
}
int rf_send_frame_acked(uint8_t pipe, uint8_t msg_type, uint8_t flags, const uint8_t *payload, size_t len, int retries) {
    (void)pipe; (void)msg_type; (void)flags; (void)payload; (void)len; (void)retries; return 0;
}
void rf_send_hub_activity_sync(void) {}
int is_activity_transitioning(void) { return 0; }
void rf_send_settings_push_slot(uint8_t slot, int bright, int timeout, int touch, int gyro,
                               int nav_key, int nav_mode, int confirm_act, int touch_sens,
                               int remote_mode, int btn_backlight,
                               int night_start, int night_end, int usbeth, int no_screen,
                               int cap_buttons, int power_debug, int language, int theme, int layout) {
    (void)slot; (void)bright; (void)timeout; (void)touch; (void)gyro;
    (void)nav_key; (void)nav_mode; (void)confirm_act; (void)touch_sens;
    (void)remote_mode; (void)btn_backlight;
    (void)night_start; (void)night_end; (void)usbeth; (void)no_screen;
    (void)cap_buttons; (void)power_debug; (void)language; (void)theme; (void)layout;
}
void rf_send_settings_push_slot_ex(uint8_t slot, int bright, int timeout, int touch, int gyro,
                                  int nav_key, int nav_mode, int confirm_act, int touch_sens,
                                  int remote_mode, int btn_backlight,
                                  int night_start, int night_end, int usbeth, int no_screen,
                                  int cap_buttons, int power_debug, int language, int theme, int layout,
                                  int physical_nav, int font_size, int numpad_enabled) {
    (void)slot; (void)bright; (void)timeout; (void)touch; (void)gyro;
    (void)nav_key; (void)nav_mode; (void)confirm_act; (void)touch_sens;
    (void)remote_mode; (void)btn_backlight;
    (void)night_start; (void)night_end; (void)usbeth; (void)no_screen;
    (void)cap_buttons; (void)power_debug; (void)language; (void)theme; (void)layout;
    (void)physical_nav; (void)font_size; (void)numpad_enabled;
}
void rf_notify_update_available(int slot) { (void)slot; }
void rf_push_custom_icon(const char *id, const char *type) { (void)id; (void)type; }
void record_config_diff(void) {}
/* rf_pending.c: nothing changed since the last push */
void rf_pending_settings_sent(uint8_t slot) { (void)slot; }
void rf_pending_settle(void) {}
int rf_pending_changes_json(char *out, size_t len, int *omitted) { (void)out; (void)len; (void)omitted; return 0; }
void rf_sync_cache_invalidate(void) {}
void rf_config_version_bump(void) { g_config_version++; }
int rf_wake_remote(uint8_t slot, int attempts) { (void)slot; (void)attempts; return 0; }
void *config_push_worker(void *arg) { (void)arg; return NULL; }
int rf_ha_bridge_set(int connected) { (void)connected; return 0; }
int rf_ha_states_set(const cJSON *devices, const cJSON *all) { (void)devices; (void)all; return 0; }
void rf_ha_icons_changed(void) {}
void *rf_ota_sender_worker(void *arg) { (void)arg; return NULL; }
void *rf_system_ota_worker(void *arg) { (void)arg; return NULL; }
rf_blob_result_t rf_blob_send(FILE *f, uint32_t size, uint8_t slot, uint8_t kind, uint8_t fmt,
                              void (*progress)(uint32_t sent, uint32_t total), const char *label,
                              uint8_t *status, uint8_t *detail, char *err, size_t err_sz) {
    (void)f; (void)size; (void)slot; (void)kind; (void)fmt; (void)progress; (void)label; (void)status; (void)detail;
    snprintf(err, err_sz, "stub");
    return RF_BLOB_LOCAL;
}
void rf_keymap_invalidate_devices_cache(void) {}
void rf_keymap_invalidate_activities_cache(void) {}
void rf_keymap_invalidate_map(uint8_t slot) { (void)slot; }
/* the key layer API (GET/POST /api/rf/layer): no layer is on, unless a test gives slot 2 the
 * activity its layer is on in */
char g_stub_layer_act2[32];
int rf_keymap_layer_active(uint8_t slot, char *act_out, size_t act_len, char *name_out, size_t name_len) {
    const char *act = slot == 2 ? g_stub_layer_act2 : "";
    if (act_out && act_len) snprintf(act_out, act_len, "%s", act);
    if (name_out && name_len) name_out[0] = '\0';
    return act[0] != '\0';
}
/* what the last call asked for; a name "refused" is refused, as the keymap would a bad one */
int g_stub_layer_slot = -1, g_stub_layer_on = -1, g_stub_layer_calls = 0;
char g_stub_layer_name[32];
int rf_keymap_layer_set(uint8_t slot, int on, const char *name) {
    g_stub_layer_slot = slot;
    g_stub_layer_on = on;
    g_stub_layer_calls++;
    snprintf(g_stub_layer_name, sizeof(g_stub_layer_name), "%s", name ? name : "");
    return (name && strcmp(name, "refused") == 0) ? -1 : 0;
}
/* a client acting as a remote slot (POST /api/rf/key-run, key-list, favorite-list): no slot has a
 * map. Loose types, as above: rf_api.c reads the result only when the reason is ok (0); 3 is
 * RF_API_NO_MAP (rf_keymap.h) */
const char *rf_api_reason_str(int r) { return r == 3 ? "no_map" : "invalid_slot"; }
const char *rf_key_kind_str(int k) { (void)k; return "none"; }
int rf_keymap_api_key(uint8_t slot, const char *button, const char *action, void *out) {
    (void)slot; (void)button; (void)action; (void)out;
    return 3;
}
int rf_keymap_api_favorite(uint8_t slot, const char *label, void *out) {
    (void)slot; (void)label; (void)out;
    return 3;
}
void *rf_keymap_api_favorites(uint8_t slot, const char *activity, int *reason) {
    (void)slot; (void)activity;
    *reason = 3;
    return NULL;
}
void *rf_keymap_api_keys(uint8_t slot, int *reason) {
    (void)slot;
    *reason = 3;
    return NULL;
}
void *rf_keymap_api_keys_ex(uint8_t slot, const char *activity, int detail, int *reason) {
    (void)slot; (void)activity; (void)detail;
    *reason = 3;
    return NULL;
}

#endif
