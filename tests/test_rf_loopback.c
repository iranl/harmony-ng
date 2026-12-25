#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <assert.h>

#include "../payload/source/rf_blob.h"
#include "rf_state.h"
#include "rf_api.h"
#include "rf_plugin_stubs.h"

uint8_t g_tx_seq = 0;

/* Minimal mock function stubs required by rf_api.c */
bool is_ota_busy(void) { return false; }
bool is_slot_direct_mode(int slot) { (void)slot; return false; }
const char *get_current_activity(void) { return "-1"; }
void start_pairing_mode(int slot) { (void)slot; }
void stop_pairing_mode(void) {}
void unpair_device(int slot) { (void)slot; }
void rf_write_cmd(const uint8_t *b, size_t l) { (void)b; (void)l; }
int rf_send_frame(uint8_t pipe, uint8_t msg_type, uint8_t flags, const uint8_t *payload, size_t len) {
    (void)pipe; (void)msg_type; (void)flags; (void)payload; (void)len; return 0;
}
int rf_send_frame_acked(uint8_t pipe, uint8_t msg_type, uint8_t flags, const uint8_t *payload, size_t len, int retries) {
    (void)pipe; (void)msg_type; (void)flags; (void)payload; (void)len; (void)retries; return 0;
}
void rf_send_hub_activity_sync(void) {}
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
                                  int font_size, int numpad_enabled) {
    (void)font_size; (void)numpad_enabled;
    rf_send_settings_push_slot(slot, bright, timeout, touch, gyro, nav_key, nav_mode, confirm_act,
                               touch_sens, remote_mode, btn_backlight, night_start, night_end,
                               usbeth, no_screen, cap_buttons, power_debug, language, theme, layout);
}
void rf_notify_update_available(int slot) { (void)slot; }
void rf_push_custom_icon(const char *id, const char *type) { (void)id; (void)type; }
void record_config_diff(void) {}
void rf_sync_cache_invalidate(void) {}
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
void rf_config_version_bump(void) {}
void rf_pending_settings_sent(uint8_t slot) { (void)slot; }
void rf_pending_settle(void) {}
int rf_pending_changes_json(char *out, size_t len, int *omitted) { (void)out; (void)len; (void)omitted; return 0; }
int is_activity_transitioning(void) { return 0; }
/* the key layer API (GET/POST /api/rf/layer): no layer here */
int rf_keymap_layer_active(uint8_t slot, char *act_out, size_t act_len, char *name_out, size_t name_len) {
    (void)slot;
    if (act_out && act_len) act_out[0] = '\0';
    if (name_out && name_len) name_out[0] = '\0';
    return 0;
}
int rf_keymap_layer_set(uint8_t slot, int on, const char *name) { (void)slot; (void)on; (void)name; return 0; }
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

int main(void) {
    pthread_t th;
    printf("[-] Starting api_server_worker thread...\n");
    if (pthread_create(&th, NULL, api_server_worker, NULL) != 0) {
        perror("pthread_create");
        return 1;
    }

    usleep(100000); /* 100ms for server to bind and listen */

    /* 1. Verify loopback connection (127.0.0.1:8092) succeeds */
    int s_loop = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sin_loop;
    memset(&sin_loop, 0, sizeof(sin_loop));
    sin_loop.sin_family = AF_INET;
    sin_loop.sin_port = htons(RF_API_PORT);
    sin_loop.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int rc = connect(s_loop, (struct sockaddr *)&sin_loop, sizeof(sin_loop));
    if (rc != 0) {
        fprintf(stderr, "FAIL: Unable to connect to loopback 127.0.0.1:%d: %s\n", RF_API_PORT, strerror(errno));
        return 1;
    }
    printf("[+] PASS: Successfully connected to 127.0.0.1:%d\n", RF_API_PORT);
    close(s_loop);

    /* 2. Verify binding to another IP on port 8092 succeeds because 8092 is NOT bound to INADDR_ANY (0.0.0.0) */
    int s_bind_test = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sin_bind;
    memset(&sin_bind, 0, sizeof(sin_bind));
    sin_bind.sin_family = AF_INET;
    sin_bind.sin_port = htons(RF_API_PORT);
    inet_pton(AF_INET, "127.0.0.2", &sin_bind.sin_addr);

    int bind_rc = bind(s_bind_test, (struct sockaddr *)&sin_bind, sizeof(sin_bind));
    if (bind_rc != 0) {
        fprintf(stderr, "FAIL: Port 8092 is bound to wildcard INADDR_ANY (bind to 127.0.0.2 failed: %s)\n", strerror(errno));
        return 1;
    }
    printf("[+] PASS: Successfully verified 8092 is NOT bound to INADDR_ANY (127.0.0.2 bind succeeded)\n");
    close(s_bind_test);

    g_running = false;
    pthread_cancel(th);
    pthread_join(th, NULL);

    printf("[+] All RF loopback binding checks passed!\n");
    return 0;
}
