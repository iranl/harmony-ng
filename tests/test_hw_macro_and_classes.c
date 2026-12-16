#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../payload/source/ir_i2s.h"

#include "../payload/source/cJSON.h"
#include "../payload/source/cmd_class.h"
#include "../payload/source/config_sanitize.h"
#include "../payload/source/hub_events.h"
#include "../payload/source/hw_action.h"
#include "../payload/source/hw_macro.h"
#include "../payload/source/net_action.h"
#include "../payload/source/net_device.h"
#include "../payload/source/orchestrator.h"
#include "../payload/source/resource_cache.h"

int g_log_level = 3;
extern int g_dry_run;

/* Track dispatched commands chronologically */
typedef struct {
    char dev[32];
    char cmd[32];
    char action[16];
    char transport[16];
} disp_ev_t;

static disp_ev_t s_events[128];
static int s_ev_count = 0;
static pthread_mutex_t s_ev_lock = PTHREAD_MUTEX_INITIALIZER;

static void record_ev(const char *dev, const char *cmd, const char *act, const char *tr) {
    pthread_mutex_lock(&s_ev_lock);
    if (s_ev_count < 128) {
        snprintf(s_events[s_ev_count].dev, sizeof(s_events[0].dev), "%s", dev ? dev : "");
        snprintf(s_events[s_ev_count].cmd, sizeof(s_events[0].cmd), "%s", cmd ? cmd : "");
        snprintf(s_events[s_ev_count].action, sizeof(s_events[0].action), "%s", act ? act : "");
        snprintf(s_events[s_ev_count].transport, sizeof(s_events[0].transport), "%s", tr ? tr : "");
        s_ev_count++;
    }
    pthread_mutex_unlock(&s_ev_lock);
}

static cJSON *s_mock_devs = NULL;
static int s_list_held = 0;
static char s_list_handle;

orch_state_t orch_get_state(void) { return ORCH_STATE_RUNNING; }
const char *orch_get_current_activity(void) { return "1"; }
void hub_events_emit(hub_event_type_t type, cJSON *payload) { (void)type; cJSON_Delete(payload); }
int device_state_report(const cJSON *obj, int sender, cJSON **answer) {
    (void)obj; (void)sender;
    if (answer) *answer = NULL;
    return 200;
}

const cJSON *get_device_list_acquire(struct cfg_snap **snap) {
    if (!s_mock_devs) {
        s_mock_devs = cJSON_Parse(
            "{\"devices\":["
            "  {\"id\":\"tv_ir\",\"name\":\"TV\",\"interDeviceDelay\":0,\"interKeyDelay\":0,\"holdInterKeyDelay\":0,"
            "   \"commands\":["
            "     {\"id\":\"c1\",\"name\":\"PowerToggle\",\"raw\":\"0000 006d 0022 0002\",\"commandClass\":\"fire_once\"},"
            "     {\"id\":\"c2\",\"name\":\"VolUp\",\"raw\":\"0000 006d 0022 0003\"}"
            "   ]},"
            "  {\"id\":\"combo\",\"name\":\"ComboAV\",\"type\":\"Combined\",\"transports\":[\"ir\",\"bt\",\"http\",\"plugin\"],"
            "   \"bdaddr\":\"AA:BB:CC:DD:EE:01\",\"plugin\":\"roku-ecp\",\"interDeviceDelay\":0,\"interKeyDelay\":0,\"holdInterKeyDelay\":0,"
            "   \"commands\":["
            "     {\"id\":\"m_ir\",\"name\":\"VolumeUp\",\"transport\":\"ir\",\"raw\":\"0000 006d 0022 0004\"},"
            "     {\"id\":\"m_http\",\"name\":\"DimLights\",\"transport\":\"http\",\"httpMethod\":\"POST\",\"httpPath\":\"/dim\"},"
            "     {\"id\":\"m_http_rep\",\"name\":\"RampLight\",\"transport\":\"http\",\"commandClass\":\"repeatable\",\"httpMethod\":\"POST\",\"httpPath\":\"/ramp\"},"
            "     {\"id\":\"m_plug\",\"name\":\"Play\",\"transport\":\"plugin\",\"plugin\":\"roku-ecp\",\"keyCode\":\"PLUGIN:roku-ecp:Play\"},"
            "     {\"id\":\"m_bt\",\"name\":\"Home\",\"transport\":\"bt\",\"keyCode\":\"HID:KBD:HOME\"},"
            "     {\"id\":\"m_macro\",\"name\":\"MovieMacro\",\"transport\":\"macro\",\"macroSteps\":["
            "       {\"type\":\"command\",\"commandId\":\"m_ir\",\"command\":\"VolumeUp\",\"transport\":\"ir\",\"hold\":80},"
            "       {\"type\":\"delay\",\"delay\":60},"
            "       {\"type\":\"command\",\"commandId\":\"m_http\",\"command\":\"DimLights\",\"transport\":\"http\"},"
            "       {\"type\":\"command\",\"commandId\":\"m_bt\",\"command\":\"Home\",\"transport\":\"bt\"}"
            "     ]}"
            "   ]}"
            "]}");
    }
    *snap = (struct cfg_snap *)&s_list_handle;
    s_list_held++;
    return s_mock_devs;
}

void release_device_list(struct cfg_snap **snap) {
    if (!*snap) return;
    *snap = NULL;
    s_list_held--;
}

int ir_encode_pronto(const char *pronto, uint8_t repeats, uint32_t gap, uint8_t **out_bin, size_t *out_len) {
    (void)pronto; (void)repeats; (void)gap;
    *out_bin = (uint8_t *)malloc(16);
    *out_len = 16;
    return 0;
}
int ir_encode_raw(uint32_t f, const uint32_t *t, size_t c, uint8_t r, uint8_t **b, size_t *l) {
    (void)f; (void)t; (void)c; (void)r; (void)b; (void)l;
    return 0;
}
int ir_encode_harmony_keycode(const char *k, uint8_t r, uint8_t **b, size_t *l) {
    (void)k; (void)r;
    *b = (uint8_t *)malloc(16);
    *l = 16;
    return 0;
}
int ir_keycode_has_toggle(const char *k) { (void)k; return 0; }
int ir_encode_harmony_keycode_toggle(const char *k, uint8_t r, int t, uint8_t **b, size_t *l) {
    (void)t;
    return ir_encode_harmony_keycode(k, r, b, l);
}
int ir_press_repeat_parts(const char *k, const uint8_t *b, size_t l, int p) { (void)k; (void)b; (void)l; (void)p; return 0; }
int ir_blob_has_finish_part(const uint8_t *b, size_t l) { (void)b; (void)l; return 0; }
int ir_blob_has_repeat_part(const uint8_t *b, size_t l) { (void)b; (void)l; return 1; }
int ir_press_waits_for_hold(const char *k, const uint8_t *b, size_t l, int p) { (void)k; (void)b; (void)l; (void)p; return 0; }

int ir_i2s_blast_blob(const uint8_t *blob, size_t len, uint8_t port_mask) {
    (void)blob; (void)len; (void)port_mask;
    record_ev("ir", "blast", "tap", "ir");
    return 0;
}
int ir_i2s_blast_blob_part(const uint8_t *blob, size_t len, int part, uint8_t port_mask) {
    (void)blob; (void)len; (void)port_mask;
    if (part == 2) return -2;
    record_ev("ir", "blast", part == 0 ? "press_start" : "repeat_frame", "ir");
    usleep(20 * 1000);
    return 0;
}
struct ir_i2s_part { int part; };
struct ir_i2s_tx { int dummy; };
int ir_i2s_part_encode(const uint8_t *blob, size_t len, int part, ir_i2s_part_t **out) {
    (void)blob; (void)len;
    if (part == IR_BLOB_FINISH) return -ENOENT;
    ir_i2s_part_t *p = (ir_i2s_part_t *)malloc(sizeof(*p));
    if (!p) return -2;
    p->part = part;
    *out = p;
    return 0;
}
void ir_i2s_part_free(ir_i2s_part_t *p) { free(p); }
int ir_i2s_tx_begin(ir_i2s_tx_t **out, uint8_t port_mask) {
    (void)port_mask;
    *out = (ir_i2s_tx_t *)calloc(1, sizeof(**out));
    return *out ? 0 : -2;
}
int ir_i2s_tx_queue(ir_i2s_tx_t *tx, const ir_i2s_part_t *p) {
    (void)tx;
    record_ev("ir", "blast", p->part == IR_BLOB_START ? "press_start" : "repeat_frame", "ir");
    usleep(20 * 1000);
    return 0;
}
int ir_i2s_tx_drain(ir_i2s_tx_t *tx) { (void)tx; return 0; }
void ir_i2s_tx_end(ir_i2s_tx_t *tx) { free(tx); }
void ir_i2s_tx_hold(int on) { (void)on; }
void ir_free_encoded(uint8_t *p) { free(p); }

int net_action_send(const cJSON *dev, const cJSON *cmd, const char *dev_id, const char *dev_name, const char *command, int live_key) {
    (void)dev; (void)cmd; (void)dev_name; (void)live_key;
    record_ev(dev_id, command, "tap", "http");
    return 0;
}

static void test_command_class_matrix(void) {
    cJSON *d_ir = cJSON_Parse("{\"type\":\"IR\"}");
    cJSON *d_bt = cJSON_Parse("{\"type\":\"BT\"}");
    cJSON *d_http = cJSON_Parse("{\"type\":\"HTTP\"}");
    cJSON *d_plug = cJSON_Parse("{\"type\":\"plugin:roku\"}");
    cJSON *d_mqtt = cJSON_Parse("{\"type\":\"MQTT\"}");

    cJSON *ir_def = cJSON_Parse("{\"name\":\"V\",\"raw\":\"0000\"}");
    cJSON *ir_once = cJSON_Parse("{\"name\":\"P\",\"raw\":\"0000\",\"commandClass\":\"fire_once\"}");
    cJSON *http_def = cJSON_Parse("{\"name\":\"H\",\"transport\":\"http\"}");
    cJSON *http_rep = cJSON_Parse("{\"name\":\"R\",\"transport\":\"http\",\"commandClass\":\"repeatable\"}");
    cJSON *mac_def = cJSON_Parse("{\"name\":\"M\",\"transport\":\"macro\"}");
    cJSON *mac_rep = cJSON_Parse("{\"name\":\"MR\",\"transport\":\"macro\",\"commandClass\":\"repeatable\"}");

    assert(hw_command_is_repeatable(d_ir, ir_def) == 1);
    assert(hw_command_is_repeatable(d_ir, ir_once) == 0);
    assert(hw_command_is_repeatable(d_bt, NULL) == 1);
    assert(hw_command_is_repeatable(d_http, http_def) == 0);
    assert(hw_command_is_repeatable(d_http, http_rep) == 1);
    assert(hw_command_is_repeatable(d_plug, NULL) == 1);
    assert(hw_command_is_repeatable(d_mqtt, NULL) == 0);
    assert(hw_command_is_repeatable(d_ir, mac_def) == 0);
    assert(hw_command_is_repeatable(d_ir, mac_rep) == 1);

    /* A Home Assistant command (a HomeAssistant device's, or a Combined device's "ha" command):
     * its held key goes to ha_command_send(), whose class decides (only a "step" command ticks),
     * so the same command steps on both devices; an explicit commandClass still counts */
    cJSON *d_ha = cJSON_Parse("{\"type\":\"HomeAssistant\",\"ha\":{\"key\":\"light.living\"}}");
    cJSON *d_combo = cJSON_Parse("{\"type\":\"Combined\",\"transports\":[\"ir\",\"ha\"]}");
    cJSON *ha_up = cJSON_Parse("{\"name\":\"BrightUp\",\"ha\":{\"key\":\"up\"}}");
    cJSON *ha_power = cJSON_Parse("{\"name\":\"PowerOn\",\"ha\":{\"key\":\"on\"}}");
    cJSON *ha_once = cJSON_Parse("{\"name\":\"BrightUp\",\"commandClass\":\"fire_once\",\"ha\":{\"key\":\"up\"}}");
    cJSON *combo_up = cJSON_Parse("{\"name\":\"LampUp\",\"transport\":\"ha\",\"ha\":{\"device\":\"3\",\"key\":\"up\"}}");
    cJSON *combo_input = cJSON_Parse("{\"name\":\"InputHdmi\",\"transport\":\"ha\",\"ha\":{\"device\":\"3\",\"key\":\"in\"}}");
    cJSON *combo_once = cJSON_Parse("{\"name\":\"LampUp\",\"transport\":\"ha\",\"commandClass\":\"fire_once\","
                                    "\"ha\":{\"device\":\"3\",\"key\":\"up\"}}");
    cJSON *combo_ir = cJSON_Parse("{\"name\":\"PowerOn\",\"transport\":\"ir\",\"raw\":\"0000\"}");
    assert(hw_command_is_repeatable(d_ha, ha_up) == 1);
    assert(hw_command_is_repeatable(d_ha, ha_power) == 1);
    assert(hw_command_is_repeatable(d_ha, ha_once) == 0);
    assert(hw_command_is_repeatable(d_combo, combo_up) == 1);
    assert(hw_command_is_repeatable(d_combo, combo_input) == 1);
    assert(hw_command_is_repeatable(d_combo, combo_once) == 0);
    assert(hw_command_is_repeatable(d_combo, combo_ir) == 0); /* the name rule, as before */
    cJSON_Delete(d_ha);
    cJSON_Delete(d_combo);
    cJSON_Delete(ha_up);
    cJSON_Delete(ha_power);
    cJSON_Delete(ha_once);
    cJSON_Delete(combo_up);
    cJSON_Delete(combo_input);
    cJSON_Delete(combo_once);
    cJSON_Delete(combo_ir);

    cJSON_Delete(d_ir);
    cJSON_Delete(d_bt);
    cJSON_Delete(d_http);
    cJSON_Delete(d_plug);
    cJSON_Delete(d_mqtt);
    cJSON_Delete(ir_def);
    cJSON_Delete(ir_once);
    cJSON_Delete(http_def);
    cJSON_Delete(http_rep);
    cJSON_Delete(mac_def);
    cJSON_Delete(mac_rep);

    /* fire_once on IR: PRESS converts to single TAP, REPEAT and RELEASE send nothing */
    s_ev_count = 0;
    assert(hw_device_command_send_action("tv_ir", 0, "PowerToggle", HW_BTN_ACTION_PRESS) == 0);
    usleep(50 * 1000);
    assert(hw_device_command_send_action("tv_ir", 0, "PowerToggle", HW_BTN_ACTION_REPEAT) == 0);
    assert(hw_device_command_send_action("tv_ir", 0, "PowerToggle", HW_BTN_ACTION_RELEASE) == 0);
    usleep(50 * 1000);
    assert(s_ev_count == 1);
    assert(strcmp(s_events[0].action, "tap") == 0);
    printf("[+] test_command_class_matrix: auto/repeatable/fire_once enforced across protocols.\n");
}

static void test_macro_sanitize_rejects_recursion(void) {
    cJSON *cmds = cJSON_Parse(
        "[{\"id\":\"c1\",\"name\":\"One\",\"transport\":\"ir\",\"raw\":\"0000\"},"
        " {\"id\":\"m1\",\"name\":\"M1\",\"transport\":\"macro\",\"macroSteps\":[{\"type\":\"command\",\"command\":\"One\"}]},"
        " {\"id\":\"m2\",\"name\":\"M2\",\"transport\":\"macro\"}]");
    cJSON *bad_self = cJSON_Parse("[{\"type\":\"command\",\"commandId\":\"m2\",\"command\":\"M2\"}]");
    cJSON *bad_other = cJSON_Parse("[{\"type\":\"command\",\"commandId\":\"m1\",\"command\":\"M1\"}]");
    cJSON *good = cJSON_Parse(
        "[{\"type\":\"command\",\"commandId\":\"c1\",\"command\":\"One\",\"hold\":120},"
        " {\"type\":\"delay\",\"delay\":250}]");
    cJSON *out = cJSON_CreateArray();
    char err[128] = {0};

    assert(sanitize_macro_steps(cmds, bad_self, out, "m2", err, sizeof(err)) < 0);
    assert(strstr(err, "macro") != NULL);
    assert(sanitize_macro_steps(cmds, bad_other, out, "m2", err, sizeof(err)) < 0);
    assert(sanitize_macro_steps(cmds, good, out, "m2", err, sizeof(err)) == 2);

    cJSON_Delete(cmds);
    cJSON_Delete(bad_self);
    cJSON_Delete(bad_other);
    cJSON_Delete(good);
    cJSON_Delete(out);
    printf("[+] test_macro_sanitize_rejects_recursion: self & cross macro calls rejected.\n");
}

static void test_multi_transport_macro_execution_and_cancel(void) {
    hw_set_macro_handler(hw_macro_start);
    s_ev_count = 0;

    /* Run MovieMacro: IR VolumeUp held 80ms -> delay 60ms -> HTTP DimLights -> BT Home */
    assert(hw_device_command_send_action("combo", 0, "MovieMacro", HW_BTN_ACTION_TAP) == 0);
    assert(hw_macro_active_count() == 1);

    for (int i = 0; i < 30 && hw_macro_active_count() > 0; i++) {
        hw_macro_tick();
        usleep(20 * 1000);
    }
    assert(hw_macro_active_count() == 0);
    /* Must have started IR hold (press_start), sent HTTP DimLights after IR hold & delay */
    int saw_ir_press = 0, saw_http = 0;
    for (int i = 0; i < s_ev_count; i++) {
        if (strcmp(s_events[i].transport, "ir") == 0 && strcmp(s_events[i].action, "press_start") == 0)
            saw_ir_press = 1;
        if (strcmp(s_events[i].transport, "http") == 0 && strcmp(s_events[i].cmd, "DimLights") == 0)
            saw_http = 1;
    }
    assert(saw_ir_press == 1 && saw_http == 1);
    usleep(120 * 1000); /* clear debounce */

    /* Start again and immediately cancel mid-flight */
    assert(hw_device_command_send_action("combo", 0, "MovieMacro", HW_BTN_ACTION_TAP) == 0);
    assert(hw_macro_active_count() == 1);
    hw_macro_cancel_all();
    assert(hw_macro_active_count() == 0);
    printf("[+] test_multi_transport_macro_execution_and_cancel passed.\n");
}

static void test_macro_stop_on_error_flag_preserved(void) {
    cJSON *cmds = cJSON_Parse(
        "[{\"id\":\"p1\",\"name\":\"PortCheck\",\"transport\":\"plugin\",\"plugin\":\"ps5-remote\"},"
        " {\"id\":\"c1\",\"name\":\"Home\",\"transport\":\"plugin\",\"plugin\":\"ps5-remote\"}]");
    cJSON *steps = cJSON_Parse(
        "[{\"type\":\"command\",\"command\":\"PortCheck\",\"stopOnError\":true},"
        " {\"type\":\"command\",\"command\":\"Home\"}]");
    cJSON *out = cJSON_CreateArray();
    char err[128] = {0};

    assert(sanitize_macro_steps(cmds, steps, out, "m1", err, sizeof(err)) == 2);
    cJSON *s0 = cJSON_GetArrayItem(out, 0);
    cJSON *s1 = cJSON_GetArrayItem(out, 1);
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s0, "stopOnError")));
    assert(cJSON_GetObjectItemCaseSensitive(s1, "stopOnError") == NULL);

    cJSON_Delete(cmds);
    cJSON_Delete(steps);
    cJSON_Delete(out);
    printf("[+] test_macro_stop_on_error_flag_preserved passed.\n");
}

int main(void) {
    test_command_class_matrix();
    test_macro_sanitize_rejects_recursion();
    test_macro_stop_on_error_flag_preserved();
    test_multi_transport_macro_execution_and_cancel();
    assert(s_list_held == 0);
    if (s_mock_devs) cJSON_Delete(s_mock_devs);
    printf("[+] ALL hw_macro & commandClass TESTS PASSED!\n");
    return 0;
}
