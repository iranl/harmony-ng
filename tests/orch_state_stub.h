/* device_state.c, and what goes with it, for the C tests that include orchestrator.c: a table of the
 * devices whose state source the test speaks for (dev_says()), with the real rule on old states
 * (state_rule.h). The test's stand-in for the send calls stub_command() before it "sends", as
 * hw_action.c does: PowerOn, PowerOff, PowerToggle and Power by their names, "Hdmi..." and "Input..."
 * select the input of that name, any other command does what the step says (ha_send_ctx_t.does), which
 * also says which way a toggle goes and where a menu walk or a macro ends.
 * A test that includes orchestrator.c includes this after it.
 * ORCH_STUB_IFS: what else the If steps need (config_store.c, config_sanitize.c, orchestrator_queue.c), for a
 * test whose activities have none; 0: the test has the real files, or its own. */
#ifndef ORCH_STATE_STUB_H
#define ORCH_STATE_STUB_H

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "../payload/source/device_command.h"
#include "../payload/source/device_state.h"
#include "../payload/source/ha_command.h"
#include "../payload/source/hw_action.h"
#include "../payload/source/orchestrator.h"

#ifndef ORCH_STUB_IFS
#define ORCH_STUB_IFS 1
#endif

static struct {
    char id[32];
    int source; /* 0: the device has no state source */
    sr_state_t s;
    char input[64];
    state_rule_t rule;
} s_dev[8];
static int s_ndev;
static unsigned s_dev_seq;
static sr_last_on_t s_last_on;
static pthread_mutex_t s_dev_lock = PTHREAD_MUTEX_INITIALIZER; /* as device_state.c's, under orch_state_changed() too */

static long long stub_now_ms(void) { /* the simulated clock when the test has one */
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* the device's place; s_dev_lock held */
static int dev_at(const char *id) {
    int i = 0;
    while (i < s_ndev && strcmp(s_dev[i].id, id) != 0) i++;
    if (i < s_ndev) return i;
    if (s_ndev == (int)(sizeof(s_dev) / sizeof(s_dev[0]))) return s_ndev - 1;
    memset(&s_dev[i], 0, sizeof(s_dev[i]));
    snprintf(s_dev[i].id, sizeof(s_dev[i].id), "%s", id);
    s_dev[i].s.power = -1;
    s_ndev++;
    return i;
}

/* the source says power (1 on, 0 off, -1 unknown) and input ("" unknown), read at read_ms; link: it is a
 * Bluetooth link (power -1: down) */
static __attribute__((unused)) void dev_says_at(const char *id, int power, const char *input, long long read_ms, int link) {
    pthread_mutex_lock(&s_dev_lock);
    int i = dev_at(id);
    s_dev[i].source = 1;
    s_dev[i].s = (sr_state_t){.power = power, .input = sr_input_key(input), .read_ms = read_ms, .link = link};
    snprintf(s_dev[i].input, sizeof(s_dev[i].input), "%s", input);
    sr_seen(&s_dev[i].rule, &s_dev[i].s);
    orch_state_changed();
    pthread_mutex_unlock(&s_dev_lock);
}
static __attribute__((unused)) void dev_says(const char *id, int power, const char *input) {
    dev_says_at(id, power, input, stub_now_ms(), 0);
}

/* no device has a state source any more; what the Hub sent them stays known */
static __attribute__((unused)) void dev_silent(void) {
    pthread_mutex_lock(&s_dev_lock);
    for (int i = 0; i < s_ndev; i++) {
        s_dev[i].source = 0;
        s_dev[i].input[0] = '\0';
        s_dev[i].s = (sr_state_t){.power = -1};
    }
    pthread_mutex_unlock(&s_dev_lock);
}
static __attribute__((unused)) void dev_forget(void) {
    pthread_mutex_lock(&s_dev_lock);
    s_ndev = 0;
    s_last_on.ms = 0;
    pthread_mutex_unlock(&s_dev_lock);
}

void device_state_view(const char *device, device_view_t *v) {
    memset(v, 0, sizeof(*v));
    v->power = v->shown_power = -1;
    pthread_mutex_lock(&s_dev_lock);
    int i = dev_at(device);
    if (s_dev[i].source) {
        uint32_t input;
        v->known_source = 1;
        v->link = s_dev[i].s.link;
        v->available = s_dev[i].s.power >= 0;
        v->read_ms = s_dev[i].s.read_ms;
        v->shown_power = s_dev[i].s.power;
        snprintf(v->shown_input, sizeof(v->shown_input), "%s", s_dev[i].input);
        v->power = sr_usable(&s_dev[i].rule, &s_dev[i].s, stub_now_ms(), &input, &v->until_ms);
        v->on_ms = sr_on_ms(&s_dev[i].rule);
        v->power_ms = s_dev[i].rule.power.ms;
        v->input_ms = s_dev[i].rule.input.ms;
        v->power_late = s_dev[i].rule.power.late;
        if (input) snprintf(v->input, sizeof(v->input), "%s", s_dev[i].input);
    }
    pthread_mutex_unlock(&s_dev_lock);
}

/* a test's device has its own id as the address of its Bluetooth host */
static int s_bt_down; /* hub_btstack is not running */
int device_state_link(const char *bdaddr) {
    pthread_mutex_lock(&s_dev_lock);
    int i = dev_at(bdaddr), up = s_bt_down ? -1 : s_dev[i].s.link && s_dev[i].s.power == 1;
    pthread_mutex_unlock(&s_dev_lock);
    return up;
}

#if ORCH_STUB_IFS
int config_activity_problem(const cJSON *activity, char *why, size_t why_len) { (void)activity; (void)why; (void)why_len; return 0; }
void config_input_note(const char *id, uint32_t key) { (void)id; (void)key; }
int config_input_lost(const char *id, uint32_t key) { (void)id; (void)key; return 0; }
void config_input_estimate(const char *id, char name[64]) { (void)id; name[0] = '\0'; }
int load_activity_inventory(struct activity_inventory *inv) { (void)inv; return -1; }
void free_activity_inventory(struct activity_inventory *inv) { (void)inv; }
void orch_plan_times(const orch_step_t *steps, size_t count, const orch_bg_step_t *bg, size_t bg_count, uint32_t *switched_at_ms,
                     uint32_t *true_end_ms) {
    (void)steps; (void)count; (void)bg; (void)bg_count; (void)switched_at_ms; (void)true_end_ms;
}
#endif

unsigned device_state_command(const char *device, const char *ha_device, sr_kind_t kind, uint32_t input, unsigned macro) {
    (void)ha_device;
    pthread_mutex_lock(&s_dev_lock);
    int i = dev_at(device);
    unsigned seq = s_dev_seq + 1;
    int counts = sr_command(&s_dev[i].rule, kind, input, &s_dev[i].s, stub_now_ms(), seq, macro);
    int kept = s_dev[i].source && s_dev[i].rule.power.kept; /* a power on to a device that was on is none */
    int on = (kind == SR_CMD_ON && !kept) || (kind == SR_CMD_TOGGLE && !(s_dev[i].source && s_dev[i].rule.power.want == SR_OFF));
    if (on) sr_last_on(&s_last_on, stub_now_ms(), counts ? seq : 0);
    if (counts) s_dev_seq = seq;
    pthread_mutex_unlock(&s_dev_lock);
    return counts ? seq : 0;
}

void device_state_command_failed(unsigned seq) {
    pthread_mutex_lock(&s_dev_lock);
    for (int i = 0; i < s_ndev; i++) sr_undo(&s_dev[i].rule, seq, &s_dev[i].s);
    sr_last_on_undo(&s_last_on, seq);
    pthread_mutex_unlock(&s_dev_lock);
}

long long device_state_last_on_ms(void) {
    pthread_mutex_lock(&s_dev_lock);
    long long ms = s_last_on.ms;
    pthread_mutex_unlock(&s_dev_lock);
    return ms;
}

static __attribute__((unused)) void stub_command(const char *device, const char *command) {
    sr_kind_t kind = strcasecmp(command, "PowerOn") == 0    ? SR_CMD_ON
                     : strcasecmp(command, "PowerOff") == 0 ? SR_CMD_OFF
                     : strcasecmp(command, "PowerToggle") == 0 || strcasecmp(command, "Power") == 0 ? SR_CMD_TOGGLE
                     : strncasecmp(command, "Hdmi", 4) == 0 || strncasecmp(command, "Input", 5) == 0 ? SR_CMD_INPUT
                                                                                                     : SR_CMD_NONE;
    uint32_t input = kind == SR_CMD_INPUT ? sr_input_key(command) : 0;
    int does = g_ha_ctx ? g_ha_ctx->does : SR_CMD_NONE;
    if (kind == SR_CMD_TOGGLE && (does == SR_CMD_ON || does == SR_CMD_OFF)) kind = (sr_kind_t)does;
    if (kind == SR_CMD_NONE) kind = (sr_kind_t)does;
    if (kind == SR_CMD_INPUT && does == SR_CMD_INPUT && g_ha_ctx->does_input) input = g_ha_ctx->does_input;
    if (kind == SR_CMD_NONE) return;
    unsigned seq = device_state_command(device, NULL, kind, input, g_ha_ctx ? g_ha_ctx->macro_seq : 0);
    if (g_ha_ctx) g_ha_ctx->cmd_seq = seq;
}

/* what the machine says about the events: the test looks at them through these two */
static void stub_skipped(const char *device, const char *command, const char *reason);
static void stub_verdict(unsigned token, const char *result, const char *reason);
void hw_device_command_skipped_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id, int action, const char *reason) {
    (void)match_mode; (void)command_id; (void)transport; (void)plugin_id; (void)action;
    stub_skipped(target, command, reason);
}
void dcmd_step_verdict(unsigned token, const char *result, const char *reason) { stub_verdict(token, result, reason); }

/* the test does not look */
#ifdef ORCH_STATE_STUB_QUIET
static void stub_skipped(const char *device, const char *command, const char *reason) { (void)device; (void)command; (void)reason; }
static void stub_verdict(unsigned token, const char *result, const char *reason) { (void)token; (void)result; (void)reason; }
#endif

#endif
