/*
 * A Home Assistant tap or press refused at the send with 503 (no bridge, too many waiting) does
 * not count for the 90 ms duplicate filter of hw_action.c (docs/API.md 5.1, 12.4): a retry
 * within 90 ms reaches the send again. A tap that went out still filters its duplicate, and a
 * refused slider value or hold beat leaves the record of the command before it.
 *
 * The bridge is the hooks of hw_action.h: connected answers 1, so the gates pass, and send answers
 * what each case needs (a connection that did not take the frame answers HA_CMD_NO_BRIDGE while
 * the bridge still counts as connected; a fifth REST waiter answers HA_CMD_TOO_MANY_WAITING).
 */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../payload/source/ir_i2s.h"

#include "../payload/source/cJSON.h"
#include "../payload/source/hub_events.h"
#include "../payload/source/hw_action.h"
#include "../payload/source/net_action.h"
#include "../payload/source/orchestrator.h"
#include "../payload/source/resource_cache.h"

int g_log_level = 3;

orch_state_t orch_get_state(void) { return ORCH_STATE_RUNNING; }
const char *orch_get_current_activity(void) { return "1"; }
void hub_events_emit(hub_event_type_t type, cJSON *payload) { (void)type; cJSON_Delete(payload); }
int net_action_send(const cJSON *dev, const cJSON *cmd, const char *dev_id, const char *dev_name, const char *command, int live_key, key_trace_t *trace) { (void)trace;
    (void)dev; (void)cmd; (void)dev_id; (void)dev_name; (void)command; (void)live_key;
    return 0;
}
int device_state_report(const cJSON *obj, int sender, cJSON **answer) {
    (void)obj; (void)sender;
    if (answer) *answer = NULL;
    return 200;
}
#include "../payload/source/plugin_mgr.h"
int plugin_mgr_is_on_demand(const char *plugin_id) { (void)plugin_id; return 0; }
int plugin_mgr_send_on_demand(const char *plugin_id, const char *json_payload, plugin_drop_fn drop, const char *req_id, unsigned seq) { (void)plugin_id; (void)json_payload; (void)drop; (void)req_id; (void)seq; return -1; }
int plugin_mgr_output_plugin_state(const char *plugin_id) { (void)plugin_id; return 0; }

/* one HomeAssistant device, no gaps between its commands */
static cJSON *s_devs = NULL;
static int s_list_held = 0;
static char s_list_handle;
const cJSON *get_device_list_acquire(struct cfg_snap **snap) {
    if (!s_devs) {
        s_devs = cJSON_Parse(
            "{\"devices\":["
            "  {\"id\":\"9\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"ha\":{\"key\":\"light.living\"},"
            "   \"interDeviceDelay\":0,\"interKeyDelay\":0,\"holdInterKeyDelay\":0,"
            "   \"commands\":["
            "     {\"id\":\"h1\",\"name\":\"Toggle\",\"kind\":\"button\",\"ha\":{\"key\":\"toggle\"}},"
            "     {\"id\":\"h2\",\"name\":\"BrightUp\",\"kind\":\"button\",\"ha\":{\"key\":\"up\"}},"
            "     {\"id\":\"h3\",\"name\":\"Brightness\",\"kind\":\"slider\",\"ha\":{\"key\":\"br\"}},"
            "     {\"id\":\"h4\",\"name\":\"Scene\",\"kind\":\"button\",\"ha\":{\"key\":\"scene\"}},"
            "     {\"id\":\"h5\",\"name\":\"Night\",\"kind\":\"button\",\"ha\":{\"key\":\"night\"}}"
            "   ]}"
            "]}");
    }
    *snap = (struct cfg_snap *)&s_list_handle;
    s_list_held++;
    return s_devs;
}
void release_device_list(struct cfg_snap **snap) {
    if (!*snap) return;
    *snap = NULL;
    s_list_held--;
}

/* infrared: never reached here (every command is a Home Assistant one) */
int ir_encode_pronto(const char *p, uint8_t r, uint32_t g, uint8_t **b, size_t *l) { (void)p; (void)r; (void)g; (void)b; (void)l; return -1; }
int ir_encode_raw(uint32_t f, const uint32_t *t, size_t c, uint8_t r, uint8_t **b, size_t *l) { (void)f; (void)t; (void)c; (void)r; (void)b; (void)l; return -1; }
int ir_encode_harmony_keycode(const char *k, uint8_t r, uint8_t **b, size_t *l) { (void)k; (void)r; (void)b; (void)l; return -1; }
int ir_keycode_has_toggle(const char *k) { (void)k; return 0; }
int ir_encode_harmony_keycode_toggle(const char *k, uint8_t r, int t, uint8_t **b, size_t *l) { (void)t; return ir_encode_harmony_keycode(k, r, b, l); }
int ir_press_repeat_parts(const char *k, const uint8_t *b, size_t l, int p) { (void)k; (void)b; (void)l; (void)p; return 0; }
int ir_blob_has_finish_part(const uint8_t *b, size_t l) { (void)b; (void)l; return 0; }
int ir_blob_has_repeat_part(const uint8_t *b, size_t l) { (void)b; (void)l; return 0; }
int ir_press_waits_for_hold(const char *k, const uint8_t *b, size_t l, int p) { (void)k; (void)b; (void)l; (void)p; return 0; }
int ir_i2s_blast_blob(const uint8_t *b, size_t l, uint8_t m) { (void)b; (void)l; (void)m; return -1; }
int ir_i2s_blast_blob_part(const uint8_t *b, size_t l, int p, uint8_t m) { (void)b; (void)l; (void)p; (void)m; return -1; }
struct ir_i2s_part { int part; };
struct ir_i2s_tx { int dummy; };
int ir_i2s_part_encode(const uint8_t *b, size_t l, int p, ir_i2s_part_t **o) { (void)b; (void)l; (void)p; (void)o; return -ENOENT; }
void ir_i2s_part_free(ir_i2s_part_t *p) { free(p); }
uint32_t ir_i2s_part_air_us(const ir_i2s_part_t *p) { (void)p; return 0; }
int ir_i2s_tx_begin(ir_i2s_tx_t **o, uint8_t m) { (void)m; *o = NULL; return -2; }
int ir_i2s_tx_queue(ir_i2s_tx_t *t, const ir_i2s_part_t *p) { (void)t; (void)p; return -1; }
int ir_i2s_tx_drain(ir_i2s_tx_t *t) { (void)t; return 0; }
void ir_i2s_tx_end(ir_i2s_tx_t *t) { (void)t; }
void ir_i2s_tx_hold(int on) { (void)on; }
void ir_free_encoded(uint8_t *b) { free(b); }

/* the bridge: what the next send answers, and what reached it */
static int s_answer = 0;
static int s_sends = 0;
static char s_last_cmd[64];
static int s_last_action = -1;
static int mock_send(const ha_cmd_t *cmd, int action) {
    s_sends++;
    snprintf(s_last_cmd, sizeof(s_last_cmd), "%s", cmd->command);
    s_last_action = action;
    return s_answer;
}
static int mock_connected(void) { return 1; }

static int s_fail = 0;
#define CHECK(cond, what)                                                      \
    do {                                                                       \
        if (cond) printf("[+] PASS: %s\n", what);                              \
        else { printf("[-] FAIL: %s (line %d)\n", what, __LINE__); s_fail++; } \
    } while (0)

/* past the 90 ms window of the case before */
static void next_case(void) { usleep(150 * 1000); }

static int send_as(const char *cmd, int action, int answer) {
    s_answer = answer;
    return hw_device_command_send_action("9", 0, cmd, action);
}

/* a slider value, as a REST or WebSocket caller gives it */
static int send_value(const char *cmd, double v, int answer) {
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_API);
    cJSON *jv = cJSON_CreateNumber(v);
    ctx.value = jv;
    g_ha_ctx = &ctx;
    int rc = send_as(cmd, HW_BTN_ACTION_TAP, answer);
    g_ha_ctx = NULL;
    cJSON_Delete(jv);
    return rc;
}

/* P1: a tap refused with no bridge; the retry within 90 ms reaches the send again */
static void p1_tap_no_bridge(void) {
    next_case();
    s_sends = 0;
    int a = send_as("Toggle", HW_BTN_ACTION_TAP, HA_CMD_NO_BRIDGE);
    int b = send_as("Toggle", HW_BTN_ACTION_TAP, HA_CMD_NO_BRIDGE);
    CHECK(a == HW_ERR_HA_NO_BRIDGE && b == HW_ERR_HA_NO_BRIDGE && s_sends == 2,
          "P1 a tap refused with no bridge: the retry within 90 ms reaches the send again");
}

/* P2: a tap refused because four REST requests wait; the retry reaches the send again */
static void p2_tap_too_many(void) {
    next_case();
    s_sends = 0;
    int a = send_as("Toggle", HW_BTN_ACTION_TAP, HA_CMD_TOO_MANY_WAITING);
    int b = send_as("Toggle", HW_BTN_ACTION_TAP, HA_CMD_TOO_MANY_WAITING);
    CHECK(a == HW_ERR_HA_TOO_MANY && b == HW_ERR_HA_TOO_MANY && s_sends == 2,
          "P2 a tap refused with too many waiting: the retry within 90 ms reaches the send again");
}

/* P3: a press never waits (ha_command.c), so it is refused at the send only with no bridge */
static void p3_press_no_bridge(void) {
    next_case();
    s_sends = 0;
    int a = send_as("BrightUp", HW_BTN_ACTION_PRESS, HA_CMD_NO_BRIDGE);
    int b = send_as("BrightUp", HW_BTN_ACTION_PRESS, HA_CMD_NO_BRIDGE);
    CHECK(a == HW_ERR_HA_NO_BRIDGE && b == HW_ERR_HA_NO_BRIDGE && s_sends == 2 && s_last_action == HW_BTN_ACTION_PRESS,
          "P3 a press refused with no bridge: the retry within 90 ms reaches the send again");
    send_as("BrightUp", HW_BTN_ACTION_RELEASE, HA_CMD_NO_BRIDGE);
}

/* P4: a tap that went out still filters its duplicate */
static void p4_sent_tap_filters(void) {
    next_case();
    s_sends = 0;
    int a = send_as("Toggle", HW_BTN_ACTION_TAP, 0);
    int b = send_as("Toggle", HW_BTN_ACTION_TAP, 0);
    CHECK(a == 0 && b == 0 && s_sends == 1, "P4 a tap that went out: its duplicate within 90 ms is not sent");
}

/* P5: a refused slider value never set the record, so it does not clear the one before it */
static void p5_refused_value_keeps_record(void) {
    next_case();
    s_sends = 0;
    int a = send_as("Scene", HW_BTN_ACTION_TAP, 0);
    int v = send_value("Brightness", 0.5, HA_CMD_NO_BRIDGE);
    int b = send_as("Scene", HW_BTN_ACTION_TAP, 0);
    CHECK(a == 0 && v == HW_ERR_HA_NO_BRIDGE && b == 0 && s_sends == 2 && strcmp(s_last_cmd, "Brightness") == 0,
          "P5 a refused slider value leaves the record of the tap before it");
}

/* P6: a refused hold beat never set the record either */
static void p6_refused_hold_keeps_record(void) {
    next_case();
    s_sends = 0;
    int a = send_as("Night", HW_BTN_ACTION_TAP, 0);
    int h = send_as("BrightUp", HW_BTN_ACTION_REPEAT, HA_CMD_NO_BRIDGE);
    int b = send_as("Night", HW_BTN_ACTION_TAP, 0);
    CHECK(a == 0 && h == HW_ERR_HA_NO_BRIDGE && b == 0 && s_sends == 2 && s_last_action == HW_BTN_ACTION_REPEAT,
          "P6 a refused hold beat leaves the record of the tap before it");
}

/* a step of a command sequence (hw_macro.c sets g_macro_step around it) */
static int send_step(const char *cmd, int answer) {
    g_macro_step = 1;
    int rc = send_as(cmd, HW_BTN_ACTION_TAP, answer);
    g_macro_step = 0;
    return rc;
}

/* P7: a sequence step never set the record (it skips the filter), so a refused one does not
 * clear the record of another sender's tap */
static void p7_refused_step_keeps_record(void) {
    next_case();
    s_sends = 0;
    int a = send_as("Night", HW_BTN_ACTION_TAP, 0);
    int st = send_step("Toggle", HA_CMD_NO_BRIDGE);
    int b = send_as("Night", HW_BTN_ACTION_TAP, 0);
    CHECK(a == 0 && st == HW_ERR_HA_NO_BRIDGE && b == 0 && s_sends == 2 && strcmp(s_last_cmd, "Toggle") == 0,
          "P7 a refused sequence step leaves the record of another sender's tap");
}

/* P8: a sequence step that went out leaves the record too */
static void p8_sent_step_keeps_record(void) {
    next_case();
    s_sends = 0;
    int a = send_as("Night", HW_BTN_ACTION_TAP, 0);
    int st = send_step("Toggle", 0);
    int b = send_as("Night", HW_BTN_ACTION_TAP, 0);
    CHECK(a == 0 && st == 0 && b == 0 && s_sends == 2 && strcmp(s_last_cmd, "Toggle") == 0,
          "P8 a sequence step that went out leaves the record of another sender's tap");
}

/* P9: two equal steps of an activity's sequence, one right after the other: both go out (the
 * machine runs on its own thread and is on time, the filter would take the second for a pulse) */
static void p9_equal_steps(void) {
    next_case();
    s_sends = 0;
    ha_send_ctx_t c;
    ha_ctx_init(&c, HA_ORIGIN_ACTIVITY);
    c.seq_step = 1;
    ha_send_ctx_t *prev = ha_ctx_push(&c);
    int a = send_as("Night", HW_BTN_ACTION_TAP, 0);
    int b = send_as("Night", HW_BTN_ACTION_TAP, 0);
    ha_ctx_pop(prev);
    CHECK(a == 0 && b == 0 && s_sends == 2, "P9 two equal steps of a sequence both go out");
}

int main(void) {
    hw_ha_hooks_t hooks = {.send = mock_send, .connected = mock_connected, .auth_enabled = NULL};
    hw_set_ha_hooks(&hooks);
    p1_tap_no_bridge();
    p2_tap_too_many();
    p3_press_no_bridge();
    p4_sent_tap_filters();
    p5_refused_value_keeps_record();
    p6_refused_hold_keeps_record();
    p7_refused_step_keeps_record();
    p8_sent_step_keeps_record();
    p9_equal_steps();
    CHECK(s_list_held == 0, "every device list acquired was released");
    if (s_devs) cJSON_Delete(s_devs);
    if (s_fail) {
        printf("[-] test_ha_refused_press: %d FAILED\n", s_fail);
        return 1;
    }
    printf("[+] test_ha_refused_press: all passed\n");
    return 0;
}
