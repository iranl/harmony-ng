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

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

#include "../payload/source/ir_i2s.h"

#include "../payload/source/cJSON.h"
#include "../payload/source/cmd_class.h"
#include "../payload/source/config_sanitize.h"
#include "../payload/source/device_command.h"
#include "../payload/source/hub_events.h"
#include "../payload/source/hw_action.h"
#include "../payload/source/hw_macro.h"
#include "../payload/source/net_action.h"
#include "../payload/source/net_device.h"
#include "../payload/source/orchestrator.h"
#include "../payload/source/plugin_ipc.h"
#include "../payload/source/plugin_mgr.h"
#include "../payload/source/resource_cache.h"

int g_log_level = 3;
extern int g_dry_run;
int plugin_mgr_output_plugin_state(const char *plugin_id) { (void)plugin_id; return 0; }

/* Track dispatched commands chronologically */
typedef struct {
    char dev[32];
    char cmd[32];
    char action[16];
    char transport[16];
} disp_ev_t;

static disp_ev_t s_events[128];
static int s_ev_count = 0;
static int s_net_route = -1; /* the Home Assistant route of the last HTTP send, -1: no context */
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
int plugin_mgr_is_on_demand(const char *plugin_id) { (void)plugin_id; return 0; }
int plugin_mgr_send_on_demand(const char *plugin_id, const char *json_payload, plugin_drop_fn drop, const char *req_id, unsigned seq) { (void)plugin_id; (void)json_payload; (void)drop; (void)req_id; (void)seq; return -1; }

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
            "     {\"id\":\"m_plug_pow\",\"name\":\"PowerToggle\",\"transport\":\"plugin\",\"plugin\":\"roku-ecp\",\"keyCode\":\"PLUGIN:roku-ecp:PowerToggle\"},"
            "     {\"id\":\"m_bt\",\"name\":\"Home\",\"transport\":\"bt\",\"keyCode\":\"HID:KBD:HOME\"},"
            "     {\"id\":\"m_macro\",\"name\":\"MovieMacro\",\"transport\":\"macro\",\"macroSteps\":["
            "       {\"type\":\"command\",\"commandId\":\"m_ir\",\"command\":\"VolumeUp\",\"transport\":\"ir\",\"hold\":80},"
            "       {\"type\":\"delay\",\"delay\":60},"
            "       {\"type\":\"command\",\"commandId\":\"m_http\",\"command\":\"DimLights\",\"transport\":\"http\"},"
            "       {\"type\":\"command\",\"commandId\":\"m_bt\",\"command\":\"Home\",\"transport\":\"bt\"}"
            "     ]}"
            "   ]},"
            "  {\"id\":\"nohost\",\"name\":\"NoHost\",\"type\":\"Combined\",\"transports\":[\"bt\",\"http\",\"mqtt\"],"
            "   \"interDeviceDelay\":0,\"interKeyDelay\":0,\"holdInterKeyDelay\":0,"
            "   \"commands\":["
            "     {\"id\":\"n_bt\",\"name\":\"Home\",\"transport\":\"bt\",\"keyCode\":\"HID:KBD:HOME\"},"
            "     {\"id\":\"n_mqtt\",\"name\":\"Scene\",\"transport\":\"mqtt\"},"
            "     {\"id\":\"n_http\",\"name\":\"DimLights\",\"transport\":\"http\",\"httpMethod\":\"POST\",\"httpPath\":\"/dim\"}"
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
uint32_t ir_i2s_part_air_us(const ir_i2s_part_t *p) { (void)p; return 0; }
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

int net_action_send(const cJSON *dev, const cJSON *cmd, const char *dev_id, const char *dev_name, const char *command, int live_key, key_trace_t *trace) { (void)trace;
    (void)dev; (void)cmd; (void)dev_name; (void)live_key;
    s_net_route = g_ha_ctx ? g_ha_ctx->route : -1;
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

    /* HTTP/TCP: auto fires once on PRESS; repeatable fires on PRESS and REPEAT, ignores RELEASE */
    s_ev_count = 0;
    assert(hw_device_command_send_action("combo", 0, "DimLights", HW_BTN_ACTION_PRESS) == 0);
    assert(hw_device_command_send_action("combo", 0, "DimLights", HW_BTN_ACTION_REPEAT) == 0);
    assert(hw_device_command_send_action("combo", 0, "DimLights", HW_BTN_ACTION_RELEASE) == 0);
    assert(s_ev_count == 1);
    assert(strcmp(s_events[0].cmd, "DimLights") == 0);

    s_ev_count = 0;
    assert(hw_device_command_send_action("combo", 0, "RampLight", HW_BTN_ACTION_PRESS) == 0);
    assert(hw_device_command_send_action("combo", 0, "RampLight", HW_BTN_ACTION_REPEAT) == 0);
    assert(hw_device_command_send_action("combo", 0, "RampLight", HW_BTN_ACTION_RELEASE) == 0);
    assert(s_ev_count == 2);
    assert(strcmp(s_events[0].cmd, "RampLight") == 0);
    assert(strcmp(s_events[1].cmd, "RampLight") == 0);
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

/* On a device with one transport the stored commands name none: a step that does ("transport":
 * "plugin" in a plugin's manifest) still finds its command. On a Combined device it has to match. */
static void test_macro_step_transport(void) {
    cJSON *plain = cJSON_Parse("[{\"id\":\"c1\",\"name\":\"Check\",\"keyCode\":\"PLUGIN:p:Check\"}]");
    cJSON *combined = cJSON_Parse("[{\"id\":\"c1\",\"name\":\"Check\",\"transport\":\"ir\"},"
                                  " {\"id\":\"c2\",\"name\":\"Check\",\"transport\":\"plugin\",\"plugin\":\"p\"}]");
    cJSON *steps = cJSON_Parse("[{\"command\":\"Check\",\"transport\":\"plugin\",\"plugin\":\"p\"}]");
    cJSON *other = cJSON_Parse("[{\"command\":\"Check\",\"transport\":\"plugin\",\"plugin\":\"q\"}]");
    cJSON *out = cJSON_CreateArray();
    char err[128] = {0};

    assert(sanitize_macro_steps(plain, steps, out, NULL, err, sizeof(err)) == 1);
    assert(sanitize_macro_steps(combined, steps, out, NULL, err, sizeof(err)) == 1);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(out, 0), "commandId")), "c1") == 0);
    assert(strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(out, 1), "commandId")), "c2") == 0);
    assert(sanitize_macro_steps(combined, other, out, NULL, err, sizeof(err)) < 0);

    cJSON_Delete(plain);
    cJSON_Delete(combined);
    cJSON_Delete(steps);
    cJSON_Delete(other);
    cJSON_Delete(out);
    printf("[+] test_macro_step_transport passed.\n");
}

/* A stored step whose command is gone is left out; with stopOnError the steps after it go too, as
 * they would run without their guard */
static void test_macro_lost_guard(void) {
    cJSON *cmds = cJSON_Parse("[{\"id\":\"c1\",\"name\":\"Home\"},{\"id\":\"m1\",\"name\":\"M\",\"transport\":\"macro\"}]");
    static const struct { const char *steps; int want; } t[] = {
        { "[{\"command\":\"PortCheck\"},{\"command\":\"Home\"}]", 1 },
        { "[{\"command\":\"PortCheck\",\"stopOnError\":true},{\"command\":\"Home\"}]", 0 },
        { "[{\"command\":\"Home\"},{\"command\":\"PortCheck\",\"stopOnError\":true},{\"command\":\"Home\"}]", 1 },
        { "[{\"command\":\"M\",\"stopOnError\":true},{\"command\":\"Home\"}]", 0 },
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        cJSON *steps = cJSON_Parse(t[i].steps);
        cJSON *out = cJSON_CreateArray();
        assert(steps && sanitize_macro_steps(cmds, steps, out, NULL, NULL, 0) == t[i].want);
        assert(cJSON_GetArraySize(out) == t[i].want);
        cJSON_Delete(steps);
        cJSON_Delete(out);
    }
    cJSON_Delete(cmds);
    printf("[+] test_macro_lost_guard passed.\n");
}

#define PLUG_SOCK HARMONY_PLUGINS_RUN_DIR "/roku-ecp.sock"

static int plug_bind(void) {
    struct sockaddr_un a;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", PLUG_SOCK);
    unlink(PLUG_SOCK);
    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    assert(s >= 0 && bind(s, (struct sockaddr *)&a, sizeof(a)) == 0);
    return s;
}

static int s_plug_released; /* releases the plugin got during the last run_stop_macro() */

/* Runs a macro as the main loop does (tick, 10 ms, replies read) while this thread plays the
 * plugin: reply 1 ok, 0 refused, -1 none; sent delay_ms after the command. Returns whether the
 * step after Play (HTTP DimLights) went out; no tick may block. */
static int run_stop_macro(int plug, int reply, int delay_ms, int hold_ms, int stop, uint64_t *took) {
    char json[400], id[64] = "";
    snprintf(json, sizeof(json),
             "{\"id\":\"m_stop\",\"name\":\"Stop\",\"transport\":\"macro\",\"macroSteps\":["
             "{\"commandId\":\"m_plug\",\"command\":\"Play\",\"hold\":%d%s},"
             "{\"commandId\":\"m_http\",\"command\":\"DimLights\"}]}", hold_ms, stop ? ",\"stopOnError\":true" : "");
    cJSON *m = cJSON_Parse(json);
    uint64_t t0 = hw_hold_now_ms(), sent_at = 0;
    s_ev_count = 0;
    s_net_route = -1;
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_LEGACY);
    ha_send_ctx_t *prev = ha_ctx_push(&ctx);
    assert(m && hw_macro_start("combo", m) == 0);
    ha_ctx_pop(prev);
    cJSON_Delete(m);

    while (hw_macro_active_count() > 0) {
        uint64_t a = hw_hold_now_ms();
        assert(a - t0 < 6000);
        hw_macro_tick();
        assert(hw_hold_now_ms() - a < 500);
        char buf[4096];
        ssize_t n = plug >= 0 && !id[0] ? recv(plug, buf, sizeof(buf), MSG_DONTWAIT) : -1;
        if (n > 0) {
            cJSON *j = cJSON_ParseWithLength(buf, (size_t)n);
            const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(j, "id"));
            assert(v);
            snprintf(id, sizeof(id), "%s", v);
            sent_at = hw_hold_now_ms();
            cJSON_Delete(j);
        }
        if (id[0] && sent_at && reply >= 0 && hw_hold_now_ms() - sent_at >= (uint64_t)delay_ms) {
            struct sockaddr_un hub;
            memset(&hub, 0, sizeof(hub));
            hub.sun_family = AF_UNIX;
            snprintf(hub.sun_path, sizeof(hub.sun_path), "%s/%s", HARMONY_PLUGINS_RUN_DIR, PLUGIN_IPC_SOCK_NAME);
            int l = snprintf(buf, sizeof(buf), "{\"id\":\"%s\",\"ok\":%s,\"reason\":\"off\"}", id, reply ? "true" : "false");
            assert(sendto(plug, buf, (size_t)l, 0, (struct sockaddr *)&hub, sizeof(hub)) == l);
            sent_at = 0;
        }
        usleep(10 * 1000);
        plugin_ipc_poll();
    }
    *took = hw_hold_now_ms() - t0;
    if (id[0]) assert(plugin_ipc_check_reply(id, NULL, NULL, 0) == -1); /* no request left behind */
    char drain[4096];
    ssize_t dn;
    s_plug_released = 0;
    while (plug >= 0 && (dn = recv(plug, drain, sizeof(drain) - 1, MSG_DONTWAIT)) > 0) {
        drain[dn] = '\0';
        if (strstr(drain, "\"release\"")) s_plug_released++;
    }
    usleep(120 * 1000); /* clear debounce */
    /* a step keeps the route of whoever started the macro, also after a stopOnError step */
    if (s_ev_count) assert(s_net_route == HA_ORIGIN_LEGACY);
    return s_ev_count;
}

/* Starts a macro that waits for the plugin's reply; its request id goes to id */
static void start_waiting_macro(int plug, char *id, size_t id_sz) {
    cJSON *m = cJSON_Parse("{\"id\":\"m_wait\",\"name\":\"Wait\",\"transport\":\"macro\",\"macroSteps\":["
                           "{\"commandId\":\"m_plug\",\"command\":\"Play\",\"stopOnError\":true}]}");
    char buf[4096];
    usleep(120 * 1000); /* clear debounce */
    assert(m && hw_macro_start("combo", m) == 0);
    cJSON_Delete(m);
    hw_macro_tick();
    ssize_t n = recv(plug, buf, sizeof(buf), MSG_DONTWAIT);
    assert(n > 0);
    cJSON *j = cJSON_ParseWithLength(buf, (size_t)n);
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(j, "id"));
    assert(v);
    snprintf(id, id_sz, "%s", v);
    cJSON_Delete(j);
    assert(plugin_ipc_check_reply(id, NULL, NULL, 0) == 1);
}

/* A macro replaced or cancelled while it waits gives its tracked request back */
static void test_macro_waiting_request_freed(int plug) {
    char first[64], second[64];
    start_waiting_macro(plug, first, sizeof(first));
    start_waiting_macro(plug, second, sizeof(second)); /* replaces it */
    assert(hw_macro_active_count() == 1);
    assert(plugin_ipc_check_reply(first, NULL, NULL, 0) == -1);
    hw_macro_cancel_all();
    assert(plugin_ipc_check_reply(second, NULL, NULL, 0) == -1);
    usleep(120 * 1000);
}

/* A guard step right after the same command was sent by someone else: the duplicate filter must not
 * drop it, or the steps it guards run without its reply */
static void test_macro_guard_after_tap(int plug) {
    uint64_t took = 0;
    char buf[4096];
    assert(hw_device_command_send("combo", "Play") == 0);
    assert(recv(plug, buf, sizeof(buf), MSG_DONTWAIT) > 0);
    assert(run_stop_macro(plug, 0, 0, 0, 1, &took) == 0);
    /* the filter still works for other callers: a second send within 90 ms goes nowhere. Both
     * arrivals lie between t0 and the end of the second send, so a pair that took 90 ms or more
     * (a busy machine) proves nothing: both may go out, and it is tried again */
    int checked = 0;
    for (int i = 0; i < 20 && !checked; i++) {
        uint64_t t0 = hw_hold_now_ms();
        assert(hw_device_command_send("combo", "Play") == 0 && hw_device_command_send("combo", "Play") == 0);
        checked = hw_hold_now_ms() - t0 < 90;
        int got = 0;
        while (recv(plug, buf, sizeof(buf), MSG_DONTWAIT) > 0) got++;
        assert(got == 1 || (!checked && got == 2));
        usleep(120 * 1000);
    }
    assert(checked);
}

static int s_mqtt_rc;
static int mqtt_button(const char *device_id, const char *dev_name, const char *command) {
    (void)device_id; (void)dev_name; (void)command;
    return s_mqtt_rc;
}

/* Runs one step (stopOnError as given), then HTTP DimLights; returns whether DimLights went out */
static int run_unsent(const char *step_id, int stop) {
    char json[300];
    snprintf(json, sizeof(json), "{\"id\":\"m_u\",\"name\":\"U\",\"transport\":\"macro\",\"macroSteps\":["
             "{\"commandId\":\"%s\"%s},{\"commandId\":\"n_http\"}]}", step_id, stop ? ",\"stopOnError\":true" : "");
    cJSON *m = cJSON_Parse(json);
    s_ev_count = 0;
    assert(m && hw_macro_start("nohost", m) == 0);
    cJSON_Delete(m);
    for (int i = 0; i < 50 && hw_macro_active_count() > 0; i++) hw_macro_tick();
    assert(hw_macro_active_count() == 0);
    return s_ev_count;
}

/* Sends that are skipped without an error for other callers end the sequence at stopOnError */
static void test_macro_skipped_sends(void) {
    hw_set_mqtt_button_handler(mqtt_button);
    assert(run_unsent("n_bt", 1) == 0); /* no host paired */
    assert(run_unsent("n_bt", 0) == 1);
    s_mqtt_rc = -1; /* no broker */
    assert(run_unsent("n_mqtt", 1) == 0);
    assert(run_unsent("n_mqtt", 0) == 1);
    s_mqtt_rc = 0;
    assert(run_unsent("n_mqtt", 1) == 1);
    /* an activity step or key press still skips them without an error */
    s_mqtt_rc = -1;
    assert(hw_device_command_send("nohost", "Home") == 0);
    assert(hw_device_command_send("nohost", "Scene") == 0);
    hw_set_mqtt_button_handler(NULL);
    printf("[+] test_macro_skipped_sends: no Bluetooth host and no broker count as not sent.\n");
}

static int s_mqtt_pulses;
static int mqtt_count(const char *device_id, const char *dev_name, const char *command) {
    (void)device_id; (void)dev_name; (void)command;
    s_mqtt_pulses++;
    return 0;
}

static int s_macro_runs;
static int macro_count(const char *device_id, const cJSON *macro_cmd) {
    (void)device_id; (void)macro_cmd;
    s_macro_runs++;
    return 0;
}

/* Runs a sequence of one step that holds its command for hold_ms */
static void run_held_step(const char *dev, const char *step_id, int hold_ms) {
    char json[200];
    snprintf(json, sizeof(json), "{\"id\":\"m_h\",\"name\":\"H\",\"transport\":\"macro\",\"macroSteps\":["
             "{\"commandId\":\"%s\",\"hold\":%d}]}", step_id, hold_ms);
    cJSON *m = cJSON_Parse(json);
    s_ev_count = 0;
    assert(m && hw_macro_start(dev, m) == 0);
    cJSON_Delete(m);
    for (int i = 0; i < 200 && hw_macro_active_count() > 0; i++) {
        hw_macro_tick();
        usleep(10 * 1000);
    }
    assert(hw_macro_active_count() == 0);
    usleep(120 * 1000); /* the last frame, and the duplicate filter */
}

/* A timed hold is a hold whatever the command's class where a key can be down (infrared, plugin;
 * Bluetooth: test_bt_key_handoff.c), and one send where it cannot */
static void test_timed_hold_and_classes(int plug) {
    /* infrared, commandClass fire_once: frames for the 700 ms of the hold (20 ms each here) */
    run_held_step("tv_ir", "c1", 700);
    assert(s_ev_count >= 20 && strcmp(s_events[0].action, "press_start") == 0);
    for (int i = 1; i < s_ev_count; i++) assert(strcmp(s_events[i].action, "repeat_frame") == 0);
    /* the same key kept pressed on a remote, after it: still one tap */
    s_ev_count = 0;
    assert(hw_device_command_send_action("tv_ir", 0, "PowerToggle", HW_BTN_ACTION_PRESS) == 0);
    assert(hw_device_command_send_action("tv_ir", 0, "PowerToggle", HW_BTN_ACTION_REPEAT) == 0);
    assert(hw_device_command_send_action("tv_ir", 0, "PowerToggle", HW_BTN_ACTION_RELEASE) == 0);
    usleep(120 * 1000);
    assert(s_ev_count == 1 && strcmp(s_events[0].action, "tap") == 0);

    /* a plugin gets the press, two beats and the release */
    static const char *const want[] = { "press", "repeat", "repeat", "release" };
    run_held_step("combo", "m_plug_pow", 700);
    for (int i = 0; i < 4; i++) {
        char buf[4096];
        ssize_t n = recv(plug, buf, sizeof(buf), MSG_DONTWAIT);
        assert(n > 0);
        cJSON *j = cJSON_ParseWithLength(buf, (size_t)n);
        const char *act = cJSON_GetStringValue(cJSON_GetObjectItem(j, "action"));
        assert(act && strcmp(act, want[i]) == 0);
        cJSON_Delete(j);
    }

    /* no key down: one request, one pulse, one run */
    run_held_step("combo", "m_http", 700);
    assert(s_ev_count == 1);
    hw_set_mqtt_button_handler(mqtt_count);
    run_held_step("nohost", "n_mqtt", 700);
    assert(s_mqtt_pulses == 1);
    hw_set_mqtt_button_handler(NULL);
    /* a macro cannot be a macro's step: held as an activity step holds it */
    hw_hold_t h = { 0 };
    hw_set_macro_handler(macro_count);
    assert(hw_hold_press(&h, "combo", 0, "MovieMacro", 700, 0) == 0);
    assert(hw_hold_tick(&h, h.next_beat_ms) == 1);
    hw_hold_release(&h);
    hw_set_macro_handler(hw_macro_start);
    assert(s_macro_runs == 1);
    printf("[+] test_timed_hold_and_classes: held on infrared and plugins, sent once on HTTP, MQTT and macros.\n");
}

static void test_macro_stop_on_error(void) {
    int dry = g_dry_run;
    uint64_t took = 0;
    g_dry_run = 0;
    mkdir(HARMONY_PLUGINS_RUN_DIR, 0755);
    assert(plugin_ipc_init() == 0);
    int plug = plug_bind();

    assert(run_stop_macro(plug, 0, 0, 0, 1, &took) == 0);   /* refused at once */
    assert(run_stop_macro(plug, 0, 300, 0, 1, &took) == 0); /* refused later: waited for */
    assert(took >= 300 && took < 1500);
    assert(run_stop_macro(plug, 1, 300, 0, 1, &took) == 1); /* accepted: goes on once it is known */
    assert(took >= 300 && took < 1500);
    assert(run_stop_macro(plug, -1, 0, 0, 1, &took) == 1);  /* no reply is no error, after 2 s */
    assert(took >= 2000 && took < 3500);
    assert(run_stop_macro(plug, 0, 100, 3000, 1, &took) == 0); /* held: a refusal releases it early */
    assert(took >= 100 && took < 1500 && s_plug_released == 1);
    assert(run_stop_macro(plug, 0, 400, 200, 1, &took) == 0); /* refused after the release */
    assert(took >= 400 && took < 1500 && s_plug_released == 1);
    assert(run_stop_macro(plug, 1, 0, 300, 1, &took) == 1); /* accepted: held to its end */
    assert(took >= 300 && took < 1500 && s_plug_released == 1);
    assert(run_stop_macro(plug, 0, 0, 0, 0, &took) == 1);   /* without the flag nothing stops it */

    test_macro_waiting_request_freed(plug);
    test_macro_guard_after_tap(plug);
    test_macro_skipped_sends();
    test_timed_hold_and_classes(plug);

    /* the plugin does not run: the send fails */
    close(plug);
    unlink(PLUG_SOCK);
    for (int hold = 0; hold <= 200; hold += 200) {
        char id[64];
        assert(run_stop_macro(-1, -1, 0, hold, 1, &took) == 0);
        hw_plugin_last_req_id(id, sizeof(id)); /* the failed send's request is not kept */
        assert(id[0] && plugin_ipc_check_reply(id, NULL, NULL, 0) == -1);
    }
    assert(run_stop_macro(-1, -1, 0, 0, 0, &took) == 1);

    plugin_ipc_shutdown();
    g_dry_run = dry;
    printf("[+] test_macro_stop_on_error: refusal, late reply, no reply, hold, failed send.\n");
}

/* The commands that switch a device's power or its input are noted before they go out, for the rule
 * on old device states (state_rule.h): "tv 1" is a power on of tv (SR_CMD_*), "av(9) 4 HDMI 1" one of
 * a Combined device through the HomeAssistant device 9 that selects its input HDMI 1 */
static char s_noted[96];
static unsigned s_noted_seq, s_undone_seq, s_noted_macro;
static unsigned note_sent(const char *device, const char *ha_device, sr_kind_t kind, uint32_t input, unsigned macro) {
    s_noted_macro = macro;
    snprintf(s_noted, sizeof(s_noted), "%s%s%s%s %d%s", device, ha_device ? "(" : "", ha_device ? ha_device : "",
             ha_device ? ")" : "", (int)kind,
             !input ? "" : input == sr_input_key("HDMI 1") ? " HDMI 1" : input == sr_input_key("Tuner") ? " Tuner" : " ?");
    return ++s_noted_seq;
}
static void note_undone(unsigned seq) { s_undone_seq = seq; }
static int s_ha_answer;
static int note_ha_send(const ha_cmd_t *cmd, int action) { (void)cmd; (void)action; return s_ha_answer; }
static int note_ha_connected(void) { return 1; }
static int no_macro(const char *device_id, const cJSON *macro_cmd) { (void)device_id; (void)macro_cmd; return -1; }

/* what one send notes; does, input: what the step that sends it says */
static const char *noted(const char *dev, const char *command, int action, const char *value, int does, const char *input) {
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_ACTIVITY);
    cJSON *v = value ? cJSON_CreateString(value) : NULL;
    ctx.value = v;
    ctx.does = does;
    ctx.does_input = sr_input_key(input);
    ctx.macro_seq = 42;
    s_noted[0] = '\0';
    ha_send_ctx_t *prev = ha_ctx_push(&ctx);
    hw_device_command_send_action(dev, 0, command, action);
    ha_ctx_pop(prev);
    if (s_noted[0]) assert(ctx.cmd_seq == s_noted_seq && s_noted_macro == 42);
    else assert(ctx.cmd_seq == 0);
    cJSON_Delete(v);
    usleep(100 * 1000); /* the duplicate filter */
    return s_noted;
}

static void test_state_hooks(void) {
    cJSON *keep = s_mock_devs;
    s_mock_devs = cJSON_Parse(
        "{\"devices\":["
        "{\"id\":\"tv\",\"name\":\"TV\",\"interDeviceDelay\":0,\"interKeyDelay\":0,"
        " \"inputs\":[{\"name\":\"HDMI 1\",\"command\":\"Aux\"}],"
        " \"powerOnSequence\":[{\"type\":\"Command\",\"command\":\"Flip\"},{\"type\":\"Command\",\"command\":\"Extra\"}],"
        " \"powerOffSequence\":[{\"type\":\"Command\",\"command\":\"Flip\"}],"
        " \"commands\":[{\"id\":\"1\",\"name\":\"PowerOn\",\"raw\":\"0000\"},{\"id\":\"2\",\"name\":\"PowerOff\",\"raw\":\"0000\"},"
        "  {\"id\":\"3\",\"name\":\"Power\",\"raw\":\"0000\"},{\"id\":\"4\",\"name\":\"Flip\",\"raw\":\"0000\"},"
        "  {\"id\":\"5\",\"name\":\"Extra\",\"raw\":\"0000\"},{\"id\":\"6\",\"name\":\"Aux\",\"raw\":\"0000\"},"
        "  {\"id\":\"7\",\"name\":\"InputHdmi2\",\"raw\":\"0000\"},{\"id\":\"8\",\"name\":\"VolumeUp\",\"raw\":\"0000\"},"
        "  {\"id\":\"9\",\"name\":\"Night\",\"class\":\"power_off\",\"raw\":\"0000\"},"
        "  {\"id\":\"10\",\"name\":\"PowerToggle\",\"transport\":\"macro\",\"macroSteps\":[{\"commandId\":\"1\"}]}]},"
        "{\"id\":\"scan\",\"name\":\"Scan\",\"interDeviceDelay\":0,\"interKeyDelay\":0,"
        " \"powerOnSequence\":[{\"type\":\"Command\",\"command\":\"CheckPower\"},{\"type\":\"Command\",\"command\":\"PowerOn\"}],"
        " \"powerOffSequence\":[{\"type\":\"Command\",\"command\":\"CheckPower\"},{\"type\":\"Command\",\"command\":\"Night\"}],"
        " \"commands\":[{\"id\":\"1\",\"name\":\"CheckPower\",\"raw\":\"0000\"},{\"id\":\"2\",\"name\":\"PowerOn\",\"raw\":\"0000\"},"
        "  {\"id\":\"3\",\"name\":\"Night\",\"class\":\"power_off\",\"raw\":\"0000\"}]},"
        "{\"id\":\"9\",\"name\":\"Player\",\"type\":\"HomeAssistant\",\"ha\":{\"key\":\"media_player.x\"},"
        " \"interDeviceDelay\":0,\"interKeyDelay\":0,"
        " \"commands\":[{\"id\":\"h1\",\"name\":\"PowerOn\",\"kind\":\"button\",\"class\":\"power_on\",\"ha\":{\"key\":\"on\"}},"
        "  {\"id\":\"h2\",\"name\":\"Source\",\"kind\":\"select\",\"class\":\"input\",\"options\":[\"HDMI 1\",\"Tuner\"],\"ha\":{\"key\":\"src\"}}]},"
        "{\"id\":\"av\",\"name\":\"AV\",\"type\":\"Combined\",\"transports\":[\"ir\",\"ha\"],\"interDeviceDelay\":0,\"interKeyDelay\":0,"
        " \"commands\":[{\"id\":\"a1\",\"name\":\"PowerOn\",\"transport\":\"ha\",\"ha\":{\"device\":\"9\",\"key\":\"on\"}}]}"
        "]}");
    assert(s_mock_devs);
    hw_state_hooks_t hooks = { .sent = note_sent, .undone = note_undone };
    hw_ha_hooks_t ha = { .send = note_ha_send, .connected = note_ha_connected };
    hw_set_state_hooks(&hooks);
    hw_set_ha_hooks(&ha);
    dcmd_set_undone_listener(note_undone);
    const int tap = HW_BTN_ACTION_TAP;
    assert(strcmp(noted("tv", "PowerOn", tap, NULL, 0, NULL), "tv 1") == 0);
    assert(strcmp(noted("tv", "PowerOff", tap, NULL, 0, NULL), "tv 2") == 0);
    assert(strcmp(noted("tv", "Power", tap, NULL, 0, NULL), "tv 3") == 0);
    /* by its class, whatever its name; by both power sequences */
    assert(strcmp(noted("tv", "Night", tap, NULL, 0, NULL), "tv 2") == 0);
    assert(strcmp(noted("tv", "Flip", tap, NULL, 0, NULL), "tv 3") == 0);
    /* not beside a discrete power on and off, by name or class */
    assert(strcmp(noted("scan", "CheckPower", tap, NULL, 0, NULL), "") == 0);
    assert(strcmp(noted("scan", "PowerOn", tap, NULL, 0, NULL), "scan 1") == 0);
    assert(strcmp(noted("scan", "Night", tap, NULL, 0, NULL), "scan 2") == 0);
    /* one power sequence alone does not make it a power command, the step that sends it does */
    assert(strcmp(noted("tv", "Extra", tap, NULL, 0, NULL), "") == 0);
    assert(strcmp(noted("tv", "Extra", tap, NULL, SR_CMD_ON, NULL), "tv 1") == 0);
    /* an input: the entry of "inputs" says which one, a name "Input..." that it is one */
    assert(strcmp(noted("tv", "Aux", tap, NULL, 0, NULL), "tv 4 HDMI 1") == 0);
    assert(strcmp(noted("tv", "InputHdmi2", tap, NULL, 0, NULL), "tv 4") == 0);
    assert(strcmp(noted("tv", "VolumeUp", tap, NULL, 0, NULL), "") == 0);
    assert(strcmp(noted("tv", "VolumeUp", tap, NULL, SR_CMD_INPUT, "Tuner"), "tv 4 Tuner") == 0); /* a menu's last key */
    assert(strcmp(noted("tv", "VolumeUp", tap, NULL, SR_CMD_INPUT, NULL), "tv 4") == 0);
    /* the step knows where its menu walk ends, also when the last key is an input command itself, and
     * which way its toggle goes; not what a discrete power command does */
    assert(strcmp(noted("tv", "InputHdmi2", tap, NULL, SR_CMD_INPUT, "Tuner"), "tv 4 Tuner") == 0);
    assert(strcmp(noted("tv", "InputHdmi2", tap, NULL, SR_CMD_INPUT, NULL), "tv 4") == 0);
    assert(strcmp(noted("tv", "Power", tap, NULL, SR_CMD_ON, NULL), "tv 1") == 0);
    assert(strcmp(noted("tv", "Flip", tap, NULL, SR_CMD_OFF, NULL), "tv 2") == 0);
    assert(strcmp(noted("tv", "Power", tap, NULL, SR_CMD_INPUT, "Tuner"), "tv 3") == 0);
    assert(strcmp(noted("tv", "PowerOn", tap, NULL, SR_CMD_OFF, NULL), "tv 1") == 0);
    /* a press counts, the beats and the release of the key do not */
    assert(strcmp(noted("tv", "PowerOn", HW_BTN_ACTION_PRESS, NULL, 0, NULL), "tv 1") == 0);
    assert(strcmp(noted("tv", "PowerOn", HW_BTN_ACTION_REPEAT, NULL, 0, NULL), "") == 0);
    assert(strcmp(noted("tv", "PowerOn", HW_BTN_ACTION_RELEASE, NULL, 0, NULL), "") == 0);
    /* Home Assistant: a select's value is the input; a Combined device's command goes to both */
    assert(strcmp(noted("9", "Source", tap, "Tuner", 0, NULL), "9 4 Tuner") == 0);
    assert(strcmp(noted("9", "PowerOn", tap, NULL, 0, NULL), "9 1") == 0);
    assert(strcmp(noted("av", "PowerOn", tap, NULL, 0, NULL), "av(9) 1") == 0 && s_undone_seq == 0);
    /* a command the device state leaves out has an event and is no command to the device */
    s_noted[0] = '\0';
    hw_device_command_skipped_ref("tv", 0, NULL, "PowerOn", NULL, NULL, tap, "already on");
    assert(!s_noted[0]);
    /* one that did not reach the device is taken back */
    s_ha_answer = HA_CMD_NO_BRIDGE;
    noted("9", "PowerOn", tap, NULL, 0, NULL);
    assert(s_undone_seq == s_noted_seq);
    hw_set_macro_handler(no_macro);
    s_undone_seq = 0;
    assert(strcmp(noted("tv", "PowerToggle", tap, NULL, 0, NULL), "tv 3") == 0 && s_undone_seq == s_noted_seq);
    hw_set_macro_handler(hw_macro_start);
    dcmd_set_undone_listener(NULL);
    hw_set_state_hooks(NULL);
    hw_set_ha_hooks(NULL);
    assert(strcmp(noted("tv", "PowerOn", tap, NULL, 0, NULL), "") == 0);
    cJSON_Delete(s_mock_devs);
    s_mock_devs = keep;
    printf("[+] test_state_hooks: every power and input command is noted, and taken back when it did not go out.\n");
}

int main(void) {
    test_state_hooks();
    test_command_class_matrix();
    test_macro_sanitize_rejects_recursion();
    test_macro_stop_on_error_flag_preserved();
    test_macro_step_transport();
    test_macro_lost_guard();
    test_macro_stop_on_error();
    test_multi_transport_macro_execution_and_cancel();
    assert(s_list_held == 0);
    if (s_mock_devs) cJSON_Delete(s_mock_devs);
    printf("[+] ALL hw_macro & commandClass TESTS PASSED!\n");
    return 0;
}
