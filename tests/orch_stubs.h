/* Stand-ins for what orchestrator.c calls, for the C tests that include it (test_orch_thread.c and
 * later ones): plans the test writes itself, and a record of every send, event and frame with its
 * time. The test includes orchestrator.c first, then this file, and defines
 *   int stub_send(const char *device, const char *command, int action)
 * the send itself: how long it takes and its result. With ORCH_STUBS_BUILDER 0 the test brings the
 * plans, and the functions they need, itself (test_orch_takeover.c: orchestrator_queue.c). */
#ifndef ORCH_STUBS_H
#define ORCH_STUBS_H

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef ORCH_STUBS_BUILDER
#define ORCH_STUBS_BUILDER 1
#endif

int stub_send(const char *device, const char *command, int action);

int g_dry_run = 1; /* hub_send_btstack_cmd() prints, nothing goes to a socket or a file */
int g_log_level = 1;
__thread ha_send_ctx_t *g_ha_ctx;
__thread int g_macro_step;
__thread int g_timed_hold;

static cJSON *s_acts; /* the activities that exist (activity_lookup) */
const cJSON *config_store_activities_acquire(cfg_snap_t **snap) {
    *snap = NULL;
    return s_acts;
}
void config_store_release(cfg_snap_t **snap) { *snap = NULL; }
static void rec(const char *fmt, ...);
/* "input menu 2": the estimate moves; -1: unknown */
int config_input_position(const char *id, unsigned rev, int pos) { (void)rev; rec("input %s %d", id, pos); return 1; }
int config_sync_input(const char *id, const char *set, char current[64]) { (void)id; (void)set; (void)current; return 1; }
int hub_events_subscribe(hub_event_sink_fn fn, void *user) { (void)fn; (void)user; return 0; }
int hw_device_command_is_bt(const char *target, int match_mode, const char *command) {
    (void)target; (void)match_mode; (void)command;
    return 0;
}
int hw_device_command_transport_off_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                        const char *transport, const char *plugin_id) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    return 0;
}
static int s_unconfirmed; /* 1: nothing confirms a command, as for infrared */
int hw_device_command_unconfirmed_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                      const char *transport, const char *plugin_id) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    return s_unconfirmed;
}
int hw_device_command_ha_class_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id, char *cls, size_t cls_len) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    if (cls && cls_len) cls[0] = '\0';
    return 0;
}
int hw_device_command_ha_check_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    return 0;
}
int ha_command_bridge_connected(void) { return 0; }
int hw_device_command_never_ir(const char *target, int match_mode, const char *command_id, const char *command,
                               const char *transport, const char *plugin_id) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    return 1;
}
int hw_send_result_http(int rc, const char **text) { if (text) *text = NULL; return rc == 0 ? 200 : 0; }
int hw_ir_cancel(uint8_t ports) { (void)ports; return 0; }
void hw_ir_hold_next_press_for(uint32_t hold_ms) { (void)hold_ms; }
uint32_t hw_last_send_wait_ms(void) { return 0; }
int hw_ir_send_harmony_keycode(const char *keycode, uint8_t ports, int repeats) { (void)keycode; (void)ports; (void)repeats; return -1; }
int hw_ir_send_pronto(const char *pronto_hex, uint8_t ports, int repeats) { (void)pronto_hex; (void)ports; (void)repeats; return 0; }
int run_bt_saved_script(const char *type, const char *bdaddr, const char *script, int gap_ms, char *out, size_t outlen) {
    (void)type; (void)bdaddr; (void)script; (void)gap_ms; (void)out; (void)outlen;
    return 0;
}
#if ORCH_STUBS_BUILDER
int load_ir_inventory(struct ir_inventory *inv) { inv->device_count = 0; return 0; }
void free_ir_inventory(struct ir_inventory *inv) { (void)inv; }
int hw_device_bt_disconnect(const char *device_id) { (void)device_id; return 0; }
int hw_device_bt_host(const char *device_id, char *out, size_t outlen) { (void)device_id; (void)out; (void)outlen; return 0; }
int hw_device_bt_host_inst(const char *device_id, char *out, size_t outlen, char *inst) {
    if (inst) strcpy(inst, "default"); /* one adapter (bt_route.h) */
    return hw_device_bt_host(device_id, out, outlen);
}
int orch_build_input(const char *device_id, uint32_t key, const char *from, orch_step_t *steps, size_t max, size_t *count) {
    (void)device_id; (void)key; (void)from; (void)steps; (void)max;
    *count = 0;
    return -1;
}
int orch_step_power_on_kind(const struct ir_inventory *inv, const orch_step_t *s) {
    (void)inv; (void)s;
    return ORCH_POWER_NONE;
}
void orch_device_power_state(const char *device_id, char *out, size_t len) {
    (void)device_id;
    if (len) out[0] = '\0';
}
/* a power off while off has nothing to send again (#534) */
int orch_build_off_resend(orch_step_t *steps, size_t max, size_t *count_out) {
    (void)steps; (void)max;
    *count_out = 0;
    return 0;
}
#endif

#include "orch_state_stub.h"

/* ---- the record --------------------------------------------------------------------------- */
#define REC_MAX 1024
typedef struct {
    uint64_t ms;
    char text[200];
} rec_t;
static rec_t s_rec[REC_MAX];
static int s_nrec;
static pthread_mutex_t s_rec_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t s_t0;

static void rec(const char *fmt, ...) {
    char text[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&s_rec_lock);
    if (s_nrec < REC_MAX) {
        s_rec[s_nrec].ms = get_now_ms();
        snprintf(s_rec[s_nrec].text, sizeof(s_rec[s_nrec].text), "%s", text);
        s_nrec++;
    }
    pthread_mutex_unlock(&s_rec_lock);
}

static void rec_clear(void) {
    pthread_mutex_lock(&s_rec_lock);
    s_nrec = 0;
    s_t0 = get_now_ms();
    pthread_mutex_unlock(&s_rec_lock);
}

/* "send tv/PowerOn", "press tv/Up", "release tv/Up" when it goes out (a repeat is not recorded) */
int hw_device_command_send_ref(const char *target, int match_mode, const char *command_id, const char *command,
                               const char *transport, const char *plugin_id, int action, int value) {
    (void)match_mode; (void)command_id; (void)transport; (void)plugin_id; (void)value;
    if (action != HW_BTN_ACTION_REPEAT)
        rec("%s %s/%s", action == HW_BTN_ACTION_PRESS ? "press" : action == HW_BTN_ACTION_RELEASE ? "release" : "send",
            target, command);
    if (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS) stub_command(target, command);
    return stub_send(target, command, action);
}

/* "skipped tv/PowerOn: already on", "verdict verified", "verdict - (device state unknown)": the event of a
 * step that was left out, and what the event of a verified one waited for */
static void stub_skipped(const char *device, const char *command, const char *reason) {
    rec("skipped %s/%s: %s", device, command, reason);
}
static void stub_verdict(unsigned token, const char *result, const char *reason) {
    (void)token;
    rec("verdict %s%s%s%s", result ? result : "-", reason && reason[0] ? " (" : "", reason ? reason : "",
        reason && reason[0] ? ")" : "");
}

void hub_events_emit(hub_event_type_t type, cJSON *payload) {
    if (type == HUB_EV_ACTIVITY_STATE) {
        const cJSON *q = cJSON_GetObjectItemCaseSensitive(payload, "queued");
        rec("state %s %s busy=%d sending=%d queued=%s",
            cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(payload, "stateName")),
            cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(payload, "activity")),
            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(payload, "busy")),
            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(payload, "sending")),
            cJSON_IsString(q) ? q->valuestring : "null");
    }
    cJSON_Delete(payload);
}

#if ORCH_STUBS_BUILDER
/* ---- the plans ------------------------------------------------------------------------------ */
typedef struct {
    const char *from, *to;
    orch_step_t main[24];
    size_t nmain;
    orch_bg_step_t bg[24];
    size_t nbg;
} plan_t;
static plan_t s_plans[24];
static size_t s_nplans;

static orch_step_t mk(step_action_type_t type, const char *dev, const char *cmd, uint32_t delay) {
    orch_step_t s;
    memset(&s, 0, sizeof(s));
    s.type = type;
    if (dev) snprintf(s.device_id, sizeof(s.device_id), "%s", dev);
    if (cmd) snprintf(s.command_name, sizeof(s.command_name), "%s", cmd);
    s.delay_ms = delay;
    if (type == STEP_ACT_SWITCHED) snprintf(s.description, sizeof(s.description), "Activity switched");
    else if (type == STEP_ACT_STOP_SWITCHED) snprintf(s.description, sizeof(s.description), "Stop activity switched");
    else if (type == STEP_ACT_DELAY) snprintf(s.description, sizeof(s.description), "Delay %u", delay);
    else snprintf(s.description, sizeof(s.description), "%s %s", dev, cmd);
    return s;
}

static plan_t *plan(const char *from, const char *to) {
    plan_t *p = &s_plans[s_nplans++];
    memset(p, 0, sizeof(*p));
    p->from = from;
    p->to = to;
    return p;
}
static orch_step_t *main_step(plan_t *p, step_action_type_t type, const char *dev, const char *cmd, uint32_t delay) {
    p->main[p->nmain] = mk(type, dev, cmd, delay);
    return &p->main[p->nmain++];
}
static orch_step_t *tail_step(plan_t *p, int anchor, uint32_t offset, const char *dev, const char *cmd, uint32_t delay) {
    orch_bg_step_t *b = &p->bg[p->nbg++];
    memset(b, 0, sizeof(*b));
    b->step = mk(STEP_ACT_DEVICE_CMD, dev, cmd, delay);
    b->anchor_step = anchor;
    b->relative_offset_ms = offset;
    return &b->step;
}

/* what the last plan was built from: "from B stop 2 tv=1 av=0" ("-" without a takeover) */
static char s_built_from[256];
static size_t s_built_warm;
void orch_build_set_warm(orch_warm_t *warm, size_t n) {
    s_built_warm = warm ? n : 0;
    if (!warm) return;
    s_built_from[0] = '\0';
    for (size_t i = 0; i < n; i++) {
        size_t l = strlen(s_built_from);
        snprintf(s_built_from + l, sizeof(s_built_from) - l, " %s=%d", warm[i].device_id, !warm[i].off);
    }
}
void orch_build_set_early(const orch_warm_t *early, size_t n) { (void)early; (void)n; }
size_t orch_build_warm_count(void) { return s_built_warm; }
int orch_build_cut(void) { return 0; }
void orch_build_set_takeover(const orch_takeover_t *t) {
    if (!t) return;
    char devices[sizeof(s_built_from)];
    snprintf(devices, sizeof(devices), "%s", s_built_from);
    snprintf(s_built_from, sizeof(s_built_from), "from %.31s stop %d%.180s", t->interrupted ? t->interrupted : "-",
             t->stop_done, devices);
}
int orch_build_steps(const char *current_id, const char *target_id, orch_step_t *main_steps, size_t max_main,
                     size_t *main_count_out, orch_bg_step_t *bg_steps, size_t max_bg, size_t *bg_count_out,
                     uint32_t *switched_at_ms, uint32_t *true_end_ms) {
    for (size_t i = 0; i < s_nplans; i++) {
        const plan_t *p = &s_plans[i];
        if (strcmp(p->from, current_id) != 0 || strcmp(p->to, target_id) != 0) continue;
        if (p->nmain > max_main || p->nbg > max_bg) return -1;
        memcpy(main_steps, p->main, p->nmain * sizeof(orch_step_t));
        if (bg_steps) memcpy(bg_steps, p->bg, p->nbg * sizeof(orch_bg_step_t));
        *main_count_out = p->nmain;
        if (bg_count_out) *bg_count_out = p->nbg;
        *switched_at_ms = 0;
        *true_end_ms = 0;
        return 0;
    }
    return -1;
}
/* a device-power job's plan: the power command (with this contract), then a warm-up of 50 ms */
static int s_job_complete, s_job_on_fail;
int orch_build_device_power(const char *device_id, int on, orch_step_t *steps, size_t max, size_t *count_out,
                            orch_device_power_info_t *info, int use_state) {
    (void)use_state;
    if (max < 2) return -1;
    memset(info, 0, sizeof(*info));
    steps[0] = mk(STEP_ACT_DEVICE_CMD, device_id, on ? "PowerOn" : "PowerOff", 10);
    steps[0].power_cmd = 1;
    steps[0].complete = (uint8_t)s_job_complete;
    steps[0].on_fail = (uint8_t)s_job_on_fail;
    steps[0].retry = ORCH_RETRY_YES;
    steps[0].verify = on ? STEP_VERIFY_ON : STEP_VERIFY_OFF;
    steps[0].verify_ms = 4000;
    steps[1] = mk(STEP_ACT_DELAY, NULL, NULL, 50);
    *count_out = 2;
    info->power_steps = 1;
    info->warmup_ms = on ? 50 : 0;
    info->duration_ms = 60;
    return 0;
}
#endif

/* the devices are as the activity says: what the last scenario switched is forgotten, which a cancel
 * does not do */
static __attribute__((unused)) void forget(void) {
    queue_lock();
    left_set("", 0);
    g_warm_n = 0;
    g_stop_done = 0;
    memset(g_flight, 0, sizeof(g_flight));
    queue_unlock();
    dev_forget();
}

/* ---- checks ----------------------------------------------------------------------------------- */
static int g_fails;
static void check(int cond, const char *what) {
    printf("  %s %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) g_fails++;
}

static __attribute__((unused)) void dump(void) {
    pthread_mutex_lock(&s_rec_lock);
    for (int i = 0; i < s_nrec; i++) printf("      %5lld %s\n", (long long)(s_rec[i].ms - s_t0), s_rec[i].text);
    pthread_mutex_unlock(&s_rec_lock);
}

/* the records that are text, or start with it when it ends in a star */
static int count(const char *text) {
    size_t l = strlen(text);
    int star = l && text[l - 1] == '*', n = 0;
    pthread_mutex_lock(&s_rec_lock);
    for (int i = 0; i < s_nrec; i++)
        n += star ? strncmp(s_rec[i].text, text, l - 1) == 0 : strcmp(s_rec[i].text, text) == 0;
    pthread_mutex_unlock(&s_rec_lock);
    return n;
}

/* the time (ms from the scenario's start) of the first record that is text, -1 when none */
static __attribute__((unused)) long at(const char *text) {
    long r = -1;
    pthread_mutex_lock(&s_rec_lock);
    for (int i = 0; i < s_nrec && r < 0; i++) {
        if (strcmp(s_rec[i].text, text) == 0) r = (long)(s_rec[i].ms - s_t0);
    }
    pthread_mutex_unlock(&s_rec_lock);
    return r;
}

/* the sends, presses and releases, in order */
static __attribute__((unused)) void check_sends(const char *want, const char *what) {
    char got[4096] = "";
    pthread_mutex_lock(&s_rec_lock);
    for (int i = 0; i < s_nrec; i++) {
        const char *t = s_rec[i].text;
        if (strncmp(t, "send ", 5) != 0 && strncmp(t, "press ", 6) != 0 && strncmp(t, "release ", 8) != 0) continue;
        size_t l = strlen(got);
        snprintf(got + l, sizeof(got) - l, "%s%s", l ? " | " : "", t);
    }
    pthread_mutex_unlock(&s_rec_lock);
    int ok = strcmp(got, want) == 0;
    check(ok, what);
    if (!ok) {
        printf("      want: %s\n      got:  %s\n", want, got);
        dump();
    }
}

#endif
