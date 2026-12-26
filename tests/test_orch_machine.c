/*
 * The activity transition (orchestrator.c, roadmap 3.2): the order and the timing of the steps on
 * both tracks, and what clients see of them. Written against the timer queue that came before the
 * state machine of docs/ACTIVITY_FSM_DESIGN.md 3: one transition alone, Help, a cancel and a
 * device-power job must still send the same commands, in the same order, at the same times, with the
 * same events. Only what a second request changes (3 to 5, 8) is new with the machine.
 *
 *  1. a start from PowerOff: the main steps one after the other, each after the delay of the one
 *     before it (from the end of its send), a step that cannot be sent (error, failedSteps), the
 *     Switched point (the current activity changes there, /tmp/activity_target goes), the start
 *     tail anchored on it, the activity_state events and activity_progress frames
 *  2. a switch with a stop tail: its steps run on their own timeline from the stop's Switched
 *     marker, beside the main steps
 *  3. a request during a transition: it takes over at the step boundary, the wait ends, the steps
 *     not sent yet are dropped; the running target changes nothing, an unknown id is refused, a dry
 *     run is refused while busy (what the new plan holds: test_orch_takeover.c; a request during a
 *     send: test_orch_thread.c)
 *  4. a power off during a start takes over the same way
 *  5. a new switch while the start tail of the last one still waits: the tail is dropped; the same
 *     activity again is no new transition and keeps it
 *  6. Help (a repair of the running activity): the waiting tail first, then the start sequence as
 *     from PowerOff, a toggle without a known state left out and asked about
 *  7. a cancel during a start, and during a power off
 *  8. a device-power job, and an activity switch asked before its command went out: queued, and
 *     started once the job's commands are out (it takes the warm-up over)
 *  9. one pass at a time: the stop's Switched marker sends nothing in its own pass (its tail step
 *     due at once goes out at the next one); a tail step and a main step due in the same pass: the
 *     tail step first, then the main step; a command without a delay waits 50 ms
 * 10. a restart of the running activity (#534): its start sequence as from PowerOff without a stop,
 *     the toggle without a known state left out, the discrete power on sent; no switch (the count
 *     and /tmp/activity_target stay), the activity stays; refused for another activity and while
 *     busy
 * 11. a power off while off (#534): without the request, the empty transition as before; asked
 *     (orch_power_off_ex), the discrete power offs go out again, stopping then idle, no switch
 *     counted; with none to send, the empty transition
 *
 * 12. no step is copied onto itself (Help and a restart shorten their lists in place): memcpy() does here
 *     what the one on the Hub does with such a copy, it loses the middle of the step (__wrap_memcpy)
 *
 * The test includes orchestrator.c to reach its queue. The plans come from a stand-in for
 * orch_build_steps() (orchestrator_queue.c builds them from the configuration; other tests check
 * that), the sends are recorded with their time. The scenarios run twice: on the machine's own thread
 * (orch_thread_start()), as hub_daemon runs it, and driven by passes of orch_tick_locked() a
 * millisecond apart. The passes run on a simulated clock (orch_sandbox.h), so their times are exact
 * and a machine that stalls changes nothing; on the thread, in real time, no step may be early.
 */
#include "orch_sandbox.h"

#include "../payload/source/orchestrator.c"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* ---- stand-ins for what orchestrator.c calls ---------------------------------------------- */
int g_dry_run = 1; /* hub_send_btstack_cmd() prints, nothing goes to a socket or a file */
int g_log_level = 1;
__thread ha_send_ctx_t *g_ha_ctx;
__thread int g_macro_step;
__thread int g_timed_hold;

/* The memcpy() of the Hub's uClibc clears the cache lines 128 to 191 bytes ahead of its writes, while 288 bytes
 * or more are left. With the source at the same place it has not read them yet. The suite links this one, and
 * has gcc call it for a large struct too (tests/suite.d/26-unit-tests-b.sh). */
static int s_self_copies;
void *__real_memcpy(void *dst, const void *src, size_t n);
void *__wrap_memcpy(void *dst, const void *src, size_t n);
void *__wrap_memcpy(void *dst, const void *src, size_t n) {
    if (dst != src || n < 288) return __real_memcpy(dst, src, n);
    __atomic_add_fetch(&s_self_copies, 1, __ATOMIC_RELAXED);
    memset((char *)dst + 128, 0, n - 128 - 96);
    return dst;
}

/* the activities that exist (activity_lookup) */
static cJSON *s_acts;
const cJSON *config_store_activities_acquire(cfg_snap_t **snap) {
    *snap = NULL;
    return s_acts;
}
void config_store_release(cfg_snap_t **snap) { *snap = NULL; }
int config_input_position(const char *id, unsigned rev, int pos) { (void)id; (void)rev; (void)pos; return 1; }
int config_sync_input(const char *id, const char *set, char current[64]) { (void)id; (void)set; (void)current; return 1; }
#define ORCH_STATE_STUB_QUIET
#include "orch_state_stub.h"
int load_ir_inventory(struct ir_inventory *inv) { inv->device_count = 0; return 0; }
void free_ir_inventory(struct ir_inventory *inv) { (void)inv; }
int hub_events_subscribe(hub_event_sink_fn fn, void *user) { (void)fn; (void)user; return 0; }
int hw_device_bt_disconnect(const char *device_id) { (void)device_id; return 0; }
int hw_device_bt_host(const char *device_id, char *out, size_t outlen) { (void)device_id; (void)out; (void)outlen; return 0; }
int hw_device_bt_host_inst(const char *device_id, char *out, size_t outlen, char *inst) {
    if (inst) strcpy(inst, "default"); /* one adapter (bt_route.h) */
    return hw_device_bt_host(device_id, out, outlen);
}
int hw_device_command_is_bt(const char *target, int match_mode, const char *command) {
    (void)target; (void)match_mode; (void)command;
    return 0;
}
int hw_device_command_transport_off_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                        const char *transport, const char *plugin_id) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    return 0;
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
/* run inside a cancel, while it has let go of the queue lock (scenario 10) */
static void (*s_in_cancel)(void);
int hw_ir_cancel(uint8_t ports) {
    (void)ports;
    if (s_in_cancel) s_in_cancel();
    return 0;
}
void hw_ir_hold_next_press_for(uint32_t hold_ms) { (void)hold_ms; }
uint32_t hw_last_send_wait_ms(void) { return 0; }
int hw_ir_send_harmony_keycode(const char *keycode, uint8_t ports, int repeats) { (void)keycode; (void)ports; (void)repeats; return -1; }
int hw_ir_send_pronto(const char *pronto_hex, uint8_t ports, int repeats) { (void)pronto_hex; (void)ports; (void)repeats; return 0; }
int run_bt_saved_script(const char *type, const char *bdaddr, const char *script, int gap_ms, char *out, size_t outlen) {
    (void)type; (void)bdaddr; (void)script; (void)gap_ms; (void)out; (void)outlen;
    return 0;
}
/* Help: "av" powers on with a toggle, "tv" with a discrete PowerOn; no device has a state source */
int orch_step_power_on_kind(const struct ir_inventory *inv, const orch_step_t *s) {
    (void)inv;
    if (s->type != STEP_ACT_DEVICE_CMD || strcmp(s->command_name, "PowerOn") != 0) return ORCH_POWER_NONE;
    return strcmp(s->device_id, "av") == 0 ? ORCH_POWER_TOGGLE : ORCH_POWER_ON;
}
void orch_device_power_state(const char *device_id, char *out, size_t len) {
    (void)device_id;
    if (len) out[0] = '\0';
}

/* ---- the record: every send, event and frame, with its time --------------------------------- */
#define REC_MAX 256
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
    pthread_mutex_unlock(&s_rec_lock);
    s_t0 = get_now_ms();
}

/* a send: "send <device>/<command>" ("Missing" cannot be sent: -6); Help's steps go out with
 * origin repair ("send repair <device>/<command>") */
int hw_device_command_send_ref(const char *target, int match_mode, const char *command_id, const char *command,
                               const char *transport, const char *plugin_id, int action, int value) {
    (void)match_mode; (void)command_id; (void)transport; (void)plugin_id; (void)action; (void)value;
    rec("send %s%s/%s", g_ha_ctx && g_ha_ctx->origin == HA_ORIGIN_REPAIR ? "repair " : "", target, command);
    return strcmp(command, "Missing") == 0 ? -6 : 0;
}

void hub_events_emit(hub_event_type_t type, cJSON *payload) {
    if (type == HUB_EV_ACTIVITY_STATE) {
        const cJSON *q = cJSON_GetObjectItemCaseSensitive(payload, "queued");
        const char *to = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(payload, "target"));
        rec("state %s %s busy=%d sending=%d queued=%s%s%s",
            cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(payload, "stateName")),
            cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(payload, "activity")),
            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(payload, "busy")),
            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(payload, "sending")),
            cJSON_IsString(q) ? q->valuestring : "null", to ? " to=" : "", to ? to : "");
    }
    cJSON_Delete(payload);
}

static void on_progress(const char *activity_id, orch_state_t state, int current_step, int total_steps,
                        const char *step_desc, int step_error, int failed_steps, void *user_data) {
    (void)user_data;
    rec("progress %s %s %d/%d '%s' error=%d failed=%d", activity_id, orch_state_name(state), current_step,
        total_steps, step_desc, step_error, failed_steps);
}

/* the warm-up hint a switch that takes over a device-power job builds with */
static int s_rec_warm;
void orch_build_set_takeover(const orch_takeover_t *t) { (void)t; }
size_t orch_build_warm_count(void) { return 0; }
int orch_build_cut(void) { return 0; }
int orch_build_input(const char *device_id, uint32_t key, const char *from, orch_step_t *steps, size_t max, size_t *count) {
    (void)device_id; (void)key; (void)from; (void)steps; (void)max;
    *count = 0;
    return -1;
}
void orch_build_set_early(const orch_warm_t *early, size_t n) { (void)early; (void)n; }
void orch_build_set_warm(orch_warm_t *warm, size_t n) {
    if (n && s_rec_warm) rec("warm %s %s rest>0=%d", warm[0].device_id, warm[0].off ? "off" : "on", warm[0].rest_ms > 0);
}

/* ---- the plans (what orch_build_steps() would build from a configuration) ------------------- */
typedef struct {
    const char *from, *to;
    orch_step_t main[16];
    size_t nmain;
    orch_bg_step_t bg[8];
    size_t nbg;
} plan_t;
static plan_t s_plans[10];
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
static void main_step(plan_t *p, step_action_type_t type, const char *dev, const char *cmd, uint32_t delay) {
    p->main[p->nmain++] = mk(type, dev, cmd, delay);
}
static void tail_step(plan_t *p, int anchor, uint32_t offset, const char *dev, const char *cmd, uint32_t delay) {
    orch_bg_step_t *b = &p->bg[p->nbg++];
    memset(b, 0, sizeof(*b));
    b->step = mk(STEP_ACT_DEVICE_CMD, dev, cmd, delay);
    b->anchor_step = anchor;
    b->relative_offset_ms = offset;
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
    printf("  (no plan from %s to %s)\n", current_id, target_id);
    return -1;
}

/* a device-power job's plan: the power on, then the warm-up */
int orch_build_device_power(const char *device_id, int on, orch_step_t *steps, size_t max, size_t *count_out,
                            orch_device_power_info_t *info, int use_state) {
    (void)use_state;
    if (max < 2) return -1;
    memset(info, 0, sizeof(*info));
    snprintf(info->name, sizeof(info->name), "%s", device_id);
    steps[0] = mk(STEP_ACT_DEVICE_CMD, device_id, on ? "PowerOn" : "PowerOff", 100);
    steps[0].power_cmd = 1;
    if (!on) {
        *count_out = 1;
        info->power_steps = 1;
        info->duration_ms = 100;
        return 0;
    }
    steps[1] = mk(STEP_ACT_DELAY, NULL, NULL, 600);
    snprintf(steps[1].description, sizeof(steps[1].description), "Warmup delay 600ms");
    *count_out = 2;
    info->power_steps = 1;
    info->warmup_ms = 600;
    info->duration_ms = 700;
    return 0;
}

/* a power off while off (#534): the steps orch_build_off_resend() would build, set by the
 * scenario (none by default) */
static orch_step_t s_resend[4];
static size_t s_resend_n;
int orch_build_off_resend(orch_step_t *steps, size_t max, size_t *count_out) {
    if (s_resend_n > max) return -1;
    memcpy(steps, s_resend, s_resend_n * sizeof(orch_step_t));
    *count_out = s_resend_n;
    return 0;
}

/* ---- checks ----------------------------------------------------------------------------------- */
static int g_fails;
static void check(int cond, const char *what) {
    printf("  %s %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) g_fails++;
}

static void dump(void) {
    pthread_mutex_lock(&s_rec_lock);
    for (int i = 0; i < s_nrec; i++) printf("      %5lld %s\n", (long long)(s_rec[i].ms - s_t0), s_rec[i].text);
    pthread_mutex_unlock(&s_rec_lock);
}

/* the records that start with prefix, in order, joined with " | " */
static void joined(const char *prefix, char *out, size_t len) {
    out[0] = '\0';
    pthread_mutex_lock(&s_rec_lock);
    for (int i = 0; i < s_nrec; i++) {
        if (strncmp(s_rec[i].text, prefix, strlen(prefix)) != 0) continue;
        size_t l = strlen(out);
        snprintf(out + l, len - l, "%s%s", l ? " | " : "", s_rec[i].text);
    }
    pthread_mutex_unlock(&s_rec_lock);
}

static int count_prefix(const char *prefix) {
    int n = 0;
    pthread_mutex_lock(&s_rec_lock);
    for (int i = 0; i < s_nrec; i++) n += strncmp(s_rec[i].text, prefix, strlen(prefix)) == 0;
    pthread_mutex_unlock(&s_rec_lock);
    return n;
}

static void check_seq(const char *prefix, const char *want, const char *what) {
    char got[4096];
    joined(prefix, got, sizeof(got));
    int ok = strcmp(got, want) == 0;
    check(ok, what);
    if (!ok) {
        printf("      want: %s\n      got:  %s\n", want, got);
        dump();
    }
}

/* the time (ms from the scenario's start) of the first record that is text, -1 when none */
static long at(const char *text) {
    long r = -1;
    pthread_mutex_lock(&s_rec_lock);
    for (int i = 0; i < s_nrec && r < 0; i++) {
        if (strcmp(s_rec[i].text, text) == 0) r = (long)(s_rec[i].ms - s_t0);
    }
    pthread_mutex_unlock(&s_rec_lock);
    return r;
}

/* how late a step may be: on the simulated clock only by the passes that the Switched markers on the
 * way take (one each, a millisecond; no plan here has more than two), in real time much more (a CI
 * machine can stand still for a few hundred ms) */
static long late_ms(void) { return s_real_clock ? 1000 : 2; }

/* text went out planned ms after the start: never before, and at most late_ms() late */
static void check_at(const char *text, long planned) {
    long t = at(text);
    char what[256];
    snprintf(what, sizeof(what), "'%s' at %ld ms (planned %ld)", text, t, planned);
    check(t >= planned && t <= planned + late_ms(), what);
}

/* then went out gap ms after first, as planned. In real time the first of a tail can be late and the
 * next one still on time: there only the order and the upper limit count */
static void check_gap(const char *first, const char *then, long gap) {
    long a = at(first), b = at(then);
    char what[300];
    snprintf(what, sizeof(what), "'%s' %ld ms after '%s' (planned %ld)", then, b - a, first, gap);
    check(a >= 0 && b >= 0 && b - a >= (s_real_clock ? 0 : gap) && b - a <= gap + late_ms(), what);
}

/* ---- driving the machine ---------------------------------------------------------------------- */
/* one pass of the machine (none when its thread makes them), then a millisecond */
static void pump_once(void) {
    if (s_real_clock) {
        usleep(1000);
        return;
    }
    queue_lock();
    orch_tick_locked();
    queue_unlock();
    s_now_ms++;
}

/* under the queue lock: a pass on the thread has made its event and frame, too */
static int idle_now(void) {
    orch_status_t st;
    queue_lock();
    orch_get_status(&st);
    queue_unlock();
    return !st.busy && !st.sending && !st.queued[0];
}

static int has(const char *text) { return at(text) >= 0; }

/* passes until cond (or text recorded), at most ms */
static int pump_until(int (*cond)(void), const char *text, long ms) {
    uint64_t end = get_now_ms() + (uint64_t)ms;
    while (get_now_ms() < end) {
        if (cond && cond()) return 1;
        if (text && has(text)) return 1;
        pump_once();
    }
    return 0;
}

static void pump_for(long ms) { pump_until(NULL, NULL, ms); }

/* the Hub in act, nothing queued or being sent, the record empty */
static void reset_to(const char *act) {
    orch_cancel();
    queue_lock();
    pthread_mutex_lock(&g_act_lock);
    snprintf(g_current_act, sizeof(g_current_act), "%s", act);
    snprintf(g_target_act, sizeof(g_target_act), "%s", act);
    set_state(strcmp(act, ORCH_POWEROFF_ID) == 0 ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
    pthread_mutex_unlock(&g_act_lock);
    queue_unlock();
    rec_clear();
}

static int file_has(const char *path, const char *want) {
    char buf[64] = "";
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(buf, sizeof(buf), f)) buf[0] = '\0';
    fclose(f);
    buf[strcspn(buf, "\n")] = '\0';
    return strcmp(buf, want) == 0;
}

static int s_flag_target_seen_at_switched;
static int s_flag_current_before_switched;

/* ---- the scenarios ---------------------------------------------------------------------------- */

/* 1. a start from PowerOff */
static void scenario_start(void) {
    printf("[-] 1. a start from PowerOff: main steps, Switched, start tail\n");
    reset_to("-1");
    check(orch_switch_activity("A", 0, NULL, 0) == 0, "the start is accepted");
    check(file_has("/tmp/activity_target", "A"), "/tmp/activity_target names the target from the first step");
    check(strcmp(orch_get_current_activity(), "-1") == 0 && orch_is_busy(), "busy, still in PowerOff");
    /* the current activity stays until the Switched marker */
    s_flag_current_before_switched = 1;
    while (!has("progress A running 6/6 'Activity switched' error=0 failed=-1") && get_now_ms() < s_t0 + 3000) {
        if (!has("send tv/Missing")) {
            if (strcmp(orch_get_current_activity(), "-1") != 0) s_flag_current_before_switched = 0;
            s_flag_target_seen_at_switched = file_has("/tmp/activity_target", "A");
        }
        pump_once();
    }
    check(s_flag_current_before_switched, "the current activity is PowerOff until the Switched marker");
    check(s_flag_target_seen_at_switched, "/tmp/activity_target stays during the main steps");
    pump_until(idle_now, NULL, 3000);
    check(strcmp(orch_get_current_activity(), "A") == 0 && !orch_is_busy(), "A is running");
    check(access("/tmp/activity_target", F_OK) != 0, "/tmp/activity_target is gone");
    check(file_has("/tmp/current_activity", "A"), "/tmp/current_activity names A");
    check_seq("send",
              "send tv/PowerOn | send av/PowerOn | send tv/InputHdmi1 | send tv/Missing | send av/Input | send tv/Menu",
              "the commands, in order (the start tail after the main steps)");
    check_seq("state",
              "state starting -1 busy=1 sending=1 queued=null to=A | state running A busy=0 sending=1 queued=null | "
              "state running A busy=0 sending=0 queued=null",
              "activity_state: starting, running at the Switched point (tail still to send), then sending false");
    check_seq("progress",
              "progress A starting 0/6 'Starting switch...' error=0 failed=-1 | "
              "progress A starting 1/6 'tv PowerOn' error=0 failed=-1 | "
              "progress A starting 2/6 'av PowerOn' error=0 failed=-1 | "
              "progress A starting 3/6 'Delay 200' error=0 failed=-1 | "
              "progress A starting 4/6 'tv InputHdmi1' error=0 failed=-1 | "
              "progress A starting 5/6 'tv Missing' error=-6 failed=-1 | "
              "progress A running 6/6 'Activity switched' error=0 failed=-1 | "
              "progress A running 7/8 'av Input' error=0 failed=-1 | "
              "progress A running 0/0 'Transition completed' error=0 failed=1 | "
              "progress A running 8/8 'tv Menu' error=0 failed=-1",
              "activity_progress: one frame per step, the tail's after the main ones, the failed step's error, "
              "failedSteps at the end");
    /* the delays: each from the end of the step before (sends are instant here) */
    check_at("send tv/PowerOn", 0);
    check_at("send av/PowerOn", 100);
    check_at("send tv/InputHdmi1", 450);
    check_at("send tv/Missing", 500);
    check_at("progress A running 6/6 'Activity switched' error=0 failed=-1", 560);
    /* the start tail: from the Switched point */
    check_gap("progress A running 6/6 'Activity switched' error=0 failed=-1", "send av/Input", 0);
    check_gap("progress A running 6/6 'Activity switched' error=0 failed=-1", "send tv/Menu", 300);
    /* the order at the Switched point: the frame, the first tail step, then the end of the main track */
    check_seq("progress A running 6/6", "progress A running 6/6 'Activity switched' error=0 failed=-1", "Switched frame once");
    long sw = at("progress A running 6/6 'Activity switched' error=0 failed=-1");
    long tail0 = at("send av/Input");
    long done = at("progress A running 0/0 'Transition completed' error=0 failed=1");
    check(sw >= 0 && tail0 >= sw && done >= tail0, "Switched frame, then the first tail step, then Transition completed");
}

/* 2. a switch with a stop tail */
static void scenario_stop_tail(void) {
    printf("[-] 2. A to B: the stop tail runs from the stop's Switched marker, beside the main steps\n");
    reset_to("A");
    check(orch_switch_activity("B", 0, NULL, 0) == 0, "the switch is accepted");
    pump_until(idle_now, NULL, 3000);
    check_seq("send", "send av/Stop | send box/PowerOn | send tv/PowerOff | send av/PowerOff | send box/Home | send box/Input",
              "the commands, in order: the stop tail between the main steps");
    check_at("send av/Stop", 0);
    check_at("send box/PowerOn", 100);
    check_at("send tv/PowerOff", 150);
    check_at("send av/PowerOff", 250);
    check_at("send box/Home", 400);
    check_at("send box/Input", 500);
    check_seq("state",
              "state starting A busy=1 sending=1 queued=null to=B | state running B busy=0 sending=1 queued=null | "
              "state running B busy=0 sending=0 queued=null",
              "activity_state: starting, running at Switched, sending false after the tail");
    check(strcmp(orch_get_current_activity(), "B") == 0, "B is running");
}

/* 3. requests during a transition */
static void scenario_takeover(void) {
    printf("[-] 3. a switch during a transition takes over at the step boundary\n");
    reset_to("B");
    check(orch_switch_activity("C", 0, NULL, 0) == 0, "B to C is accepted");
    pump_until(NULL, "send box/Off", 1000);
    pump_for(100); /* inside the 600 ms delay */
    char preview[256] = "x";
    check(orch_switch_activity("A", 1, preview, sizeof(preview)) == -2, "a dry run while busy: -2");
    check(orch_switch_activity("Z", 0, NULL, 0) == ORCH_ERR_UNKNOWN_ACTIVITY, "an unknown activity: refused");
    check(orch_switch_activity("C", 0, NULL, 0) == 0, "the running target: nothing changes (0)");
    char q[32];
    check(orch_get_queued_activity(q, sizeof(q)) == 0, "nothing queued");
    check(orch_switch_activity("A", 0, NULL, 0) == 0, "A during the delay: started (0)");
    check(file_has("/tmp/activity_target", "A"), "/tmp/activity_target names the new target");
    pump_until(NULL, "send tv/Start", 3000);
    pump_until(idle_now, NULL, 3000);
    check(strcmp(orch_get_current_activity(), "A") == 0, "A is running");
    check_seq("send", "send box/Off | send tv/Start", "C's command that went out, then A's: the rest of C is dropped");
    check_seq("state",
              "state starting B busy=1 sending=1 queued=null to=C | state starting B busy=1 sending=1 queued=null to=A | "
              "state running A busy=0 sending=1 queued=null | state running A busy=0 sending=0 queued=null",
              "activity_state: the start again with the new target, then A runs");
    check_seq("progress C running", "", "C never completes");
    check_seq("progress A starting 0/", "progress A starting 0/2 'Starting switch...' error=0 failed=-1",
              "A's first frame, counted from its own steps");
    check_gap("progress A starting 0/2 'Starting switch...' error=0 failed=-1", "send tv/Start", 0);
    long cut = at("send tv/Start") - at("send box/Off");
    check(cut >= 98 && cut < 600, "the 600 ms delay ends at the request");
}

/* 4. a power off during a start */
static void scenario_power_off_during_start(void) {
    printf("[-] 4. a power off during a start: it takes over, what the start had not sent is not sent\n");
    reset_to("A");
    check(orch_switch_activity("B", 0, NULL, 0) == 0, "A to B is accepted");
    pump_until(NULL, "progress B starting 3/5 'box PowerOn' error=0 failed=-1", 1000);
    check(orch_power_off(0, NULL, 0) == 0, "power off during the start: started (0)");
    check(file_has("/tmp/activity_target", "-1"), "/tmp/activity_target says -1 during the power off");
    check(orch_get_state() == ORCH_STATE_STOPPING, "stopping");
    pump_until(idle_now, NULL, 3000);
    check(strcmp(orch_get_current_activity(), "-1") == 0 && orch_get_state() == ORCH_STATE_IDLE, "PowerOff, idle");
    check_seq("send", "send av/Stop | send box/PowerOn | send box/PowerOff",
              "B's start ends where it was (its stop tail too), then the power off");
    check_seq("state",
              "state starting A busy=1 sending=1 queued=null to=B | state stopping A busy=1 sending=1 queued=null to=-1 | "
              "state idle -1 busy=0 sending=1 queued=null | state idle -1 busy=0 sending=0 queued=null",
              "activity_state: starting, stopping, idle");
    check_gap("send box/PowerOn", "send box/PowerOff", 0);
    check_gap("send box/PowerOff", "progress -1 idle 2/2 'Activity switched' error=0 failed=-1", 300);
}

/* 5. a new switch while the start tail of the last one waits */
static void scenario_tail_dropped(void) {
    printf("[-] 5. a switch while the last start tail waits: the tail is dropped\n");
    reset_to("-1");
    check(orch_switch_activity("A", 0, NULL, 0) == 0, "the start is accepted");
    pump_until(NULL, "send av/Input", 3000);
    pump_until(NULL, "progress A running 0/0 'Transition completed' error=0 failed=1", 1000);
    check(orch_switch_activity("A", 0, NULL, 0) == 0, "A again while tv/Menu still waits: nothing to do");
    check(orch_is_sending(), "its tail still waits");
    check(orch_switch_activity("B", 0, NULL, 0) == 0, "A to B while tv/Menu still waits");
    pump_until(idle_now, NULL, 3000);
    check_seq("send", "send tv/PowerOn | send av/PowerOn | send tv/InputHdmi1 | send tv/Missing | send av/Input | "
                      "send av/Stop | send box/PowerOn | send tv/PowerOff | send av/PowerOff | "
                      "send box/Home | send box/Input",
              "A's tail step (tv/Menu) is not sent, B's steps go out at once");
    check_seq("progress B starting 0/", "progress B starting 0/5 'Starting switch...' error=0 failed=-1",
              "B's frames count its own steps");
    check_gap("progress B starting 0/5 'Starting switch...' error=0 failed=-1", "send av/Stop", 0);
}

/* 6. Help */
static void scenario_help(void) {
    printf("[-] 6. Help: the waiting tail first, then the start sequence as from PowerOff\n");
    reset_to("-1");
    check(orch_switch_activity("A", 0, NULL, 0) == 0, "the start is accepted");
    pump_until(NULL, "send av/Input", 3000);
    pump_until(NULL, "progress A running 0/0 'Transition completed' error=0 failed=1", 1000);
    orch_toggle_t toggles[4];
    orch_help_device_t devs[4];
    size_t nt = 0, nd = 0;
    check(orch_repair_activity("B", 0, toggles, 4, &nt, devs, 4, &nd, NULL, 0) == -3, "Help for another activity: -3");
    rec_clear();
    check(orch_repair_activity("A", 0, toggles, 4, &nt, devs, 4, &nd, NULL, 0) == 0, "Help for A is accepted");
    check(nt == 1 && strcmp(toggles[0].device_id, "av") == 0, "the toggle without a state is asked about, not sent");
    check(nd == 2 && devs[0].action == ORCH_HELP_SENT && devs[1].action == ORCH_HELP_ASK, "the devices and what was done");
    check(orch_repair_activity("A", 0, toggles, 4, &nt, devs, 4, &nd, NULL, 0) == -2, "Help while Help runs: -2");
    pump_until(idle_now, NULL, 3000);
    check_seq("send", "send tv/Menu | send repair tv/PowerOn | send repair tv/InputHdmi1 | send repair tv/Missing | "
                      "send repair av/Input | send repair tv/Menu",
              "the waiting tail (tv/Menu) first, then Help's steps with origin repair, the toggle left out");
    check_seq("state", "state starting A busy=1 sending=1 queued=null to=A | state running A busy=0 sending=1 queued=null | "
                       "state running A busy=0 sending=0 queued=null",
              "activity_state: starting, running at Switched, sending false");
    check_seq("progress A starting 0/", "progress A starting 0/7 'Help: re-sending the activity's commands' error=0 failed=-1",
              "Help's first frame counts the tail and its own steps");
    check_gap("send repair tv/PowerOn", "send repair tv/InputHdmi1", 100 + 200);
    check(strcmp(orch_get_current_activity(), "A") == 0, "still A");
}

/* 7. cancel */
static void scenario_cancel(void) {
    printf("[-] 7. a cancel during a start and during a power off\n");
    reset_to("-1");
    orch_switch_activity("A", 0, NULL, 0);
    pump_until(NULL, "send av/PowerOn", 1000);
    orch_cancel();
    pump_for(700);
    check(strcmp(orch_get_current_activity(), "-1") == 0 && orch_get_state() == ORCH_STATE_IDLE && !orch_is_sending(),
          "a cancelled start: back in PowerOff, nothing sent any more");
    check_seq("send", "send tv/PowerOn | send av/PowerOn", "nothing after the cancel");
    check(access("/tmp/activity_target", F_OK) != 0, "/tmp/activity_target is gone");
    check_seq("progress -1", "progress -1 idle 0/0 'Sequence cancelled' error=0 failed=-1", "the cancel frame");

    reset_to("B");
    orch_power_off(0, NULL, 0);
    pump_until(NULL, "send box/PowerOff", 1000);
    orch_cancel();
    check(strcmp(orch_get_current_activity(), "-1") == 0 && orch_get_state() == ORCH_STATE_IDLE,
          "a cancelled power off ends as PowerOff");
}

/* 8. a device-power job, and a switch asked during it */
static void scenario_device_job(void) {
    printf("[-] 8. a device-power job; a switch asked during it starts when its command is out\n");
    reset_to("-1");
    s_rec_warm = 1;
    orch_device_power_info_t info;
    check(orch_power_device("tv", 1, 0, &info, NULL) == 0 && info.job_id > 0 && info.step_count == 2,
          "the job is accepted");
    check(orch_get_state() == ORCH_STATE_IDLE && orch_is_sending(), "the state stays idle; sending");
    /* on the thread the command may be out already */
    int rc = orch_switch_activity("A", 0, NULL, 0);
    check(rc == 1 || (s_real_clock && rc == 0), "a switch before the job's command is out: queued");
    pump_until(NULL, "send tv/PowerOn", 1000);
    pump_until(idle_now, NULL, 3000);
    check_seq("send", "send tv/PowerOn | send tv/PowerOn | send av/PowerOn | send tv/InputHdmi1 | send tv/Missing | "
                      "send av/Input | send tv/Menu",
              "the job's command, then A's start (the stand-in plan does not read the warm-up hint)");
    check_seq("warm", "warm tv on rest>0=1", "the switch counts tv as on, with the rest of its warm-up");
    check_at("warm tv on rest>0=1", 0);
    check_gap("warm tv on rest>0=1", "progress A starting 0/6 'Starting switch...' error=0 failed=-1", 0);
    check_seq("progress A starting 0/", "progress A starting 0/6 'Starting switch...' error=0 failed=-1",
              "no frames for the job; the switch's frames start when it takes over");
    if (rc == 1)
        check_seq("state", "state idle -1 busy=0 sending=1 queued=null | state idle -1 busy=0 sending=1 queued=A | "
                       "state starting -1 busy=1 sending=1 queued=null to=A | state running A busy=0 sending=1 queued=null | "
                       "state running A busy=0 sending=0 queued=null",
              "activity_state: sending for the job, the queued switch, then the switch");
    s_rec_warm = 0;
}

/* 9. one pass at a time */
/* one pass, the clock stays; the sends it made, joined with " | " */
static void one_pass(char *sent, size_t len) {
    int before = count_prefix("send");
    queue_lock();
    orch_tick_locked();
    queue_unlock();
    sent[0] = '\0';
    pthread_mutex_lock(&s_rec_lock);
    for (int i = 0, n = 0; i < s_nrec; i++) {
        if (strncmp(s_rec[i].text, "send", 4) != 0 || n++ < before) continue;
        size_t l = strlen(sent);
        snprintf(sent + l, len - l, "%s%s", l ? " | " : "", s_rec[i].text);
    }
    pthread_mutex_unlock(&s_rec_lock);
}

/* the main step's wait is over (it is cut short, not waited out) */
static void main_wait_over(void) {
    queue_lock();
    g_next_deadline_ms = get_now_ms() - 1;
    queue_unlock();
}

static void scenario_same_pass(void) {
    printf("[-] 9. one pass at a time: the tail track first, then the main track\n");
    char sent[512], what[160];
    reset_to("A");
    check(orch_switch_activity("C", 0, NULL, 0) == 0, "A to C is accepted");
    one_pass(sent, sizeof(sent));
    check(strcmp(sent, "send av/Stop") == 0, "the first pass sends the first step");
    main_wait_over();
    one_pass(sent, sizeof(sent));
    check(sent[0] == '\0', "the stop's Switched marker: nothing goes out in its pass, its tail step due at once included");
    one_pass(sent, sizeof(sent));
    check(strcmp(sent, "send tv/PowerOff | send box/PowerOn") == 0,
          "the next pass: the tail step due at the marker, then the main step after the marker");
    /* a command without a delay: the next step waits 50 ms from the end of its send */
    snprintf(what, sizeof(what), "a command without a delay: the next step in 50 ms (%lld after the pass began)",
             (long long)(g_next_deadline_ms - s_now_ms));
    check(g_next_deadline_ms == s_now_ms + 50, what);
    /* both tracks due in the same pass: the waiting tail step (planned 10 s on) and the main step */
    queue_lock();
    for (size_t b = 0; b < g_bg_len; b++) {
        if (strcmp(g_bg_queue[b].step.command_name, "Light") == 0) g_bg_queue[b].target_time_ms = get_now_ms() - 1;
    }
    g_next_deadline_ms = get_now_ms() - 1;
    queue_unlock();
    one_pass(sent, sizeof(sent));
    check(strcmp(sent, "send lamp/Light | send box/Home") == 0,
          "a tail step and a main step due in the same pass: the tail step first");
    pump_until(idle_now, NULL, 3000);
    check_seq("send", "send av/Stop | send tv/PowerOff | send box/PowerOn | send lamp/Light | send box/Home | send box/Input",
              "the commands, in order");
    check(strcmp(orch_get_current_activity(), "C") == 0, "C is running");
}

/* the switches the daemon has begun (/tmp/activity_switches), 0 before the first */
static unsigned long switches(void) {
    unsigned long n = 0;
    FILE *f = fopen("/tmp/activity_switches", "r");
    if (!f) return 0;
    if (fscanf(f, "%lu", &n) != 1) n = 0;
    fclose(f);
    return n;
}

static int s_restart_in_cancel;
static void restart_in_cancel(void) { s_restart_in_cancel = orch_restart_activity("A", 0, NULL, 0); }

/* 10. restart */
static void scenario_restart(void) {
    printf("[-] 10. a restart: the start sequence again, without a stop, and no switch\n");
    reset_to("-1");
    check(orch_switch_activity("A", 0, NULL, 0) == 0, "the start is accepted");
    pump_until(idle_now, NULL, 3000);
    unsigned long before = switches();
    check(orch_restart_activity("B", 0, NULL, 0) == -3, "a restart of another activity: -3");
    check(orch_restart_activity(ORCH_POWEROFF_ID, 0, NULL, 0) == -3, "a restart of PowerOff: -3");
    rec_clear();
    check(orch_restart_activity("A", 0, NULL, 0) == 0, "a restart of A is accepted");
    check(orch_restart_activity("A", 0, NULL, 0) == -2, "a restart while one runs: -2");
    /* a switch to another activity takes over at the step boundary, as during a start (3.) */
    check(orch_switch_activity("A", 0, NULL, 0) == 0, "asking for A during the restart: it goes there already");
    check(access("/tmp/activity_target", F_OK) != 0, "/tmp/activity_target is not written");
    pump_until(idle_now, NULL, 3000);
    check_seq("send", "send tv/PowerOn | send tv/InputHdmi1 | send tv/Missing | send av/Input | send tv/Menu",
              "no stop step; the discrete power on goes out, the toggle without a state does not");
    check_seq("state", "state starting A busy=1 sending=1 queued=null to=A | state running A busy=0 sending=1 queued=null | "
                       "state running A busy=0 sending=0 queued=null",
              "activity_state: starting A, running at Switched, sending false");
    check_seq("progress A starting 0/",
              "progress A starting 0/5 'Restart: re-running the activity's start sequence' error=0 failed=-1",
              "the restart's first frame");
    check(switches() == before, "the switch count stays");
    check(strcmp(orch_get_current_activity(), "A") == 0 && orch_get_state() == ORCH_STATE_RUNNING, "still A, running");

    char *preview = (char *)malloc(65536);
    preview[0] = '\0';
    check(orch_restart_activity("A", 1, preview, 65536) == 0 && strstr(preview, "\"target\"") != NULL &&
              strstr(preview, "av PowerOn") == NULL && strstr(preview, "tv PowerOn") != NULL,
          "a dry run lists the plan without the toggle");
    free(preview);

    /* in the middle of a cancel a restart is busy, as Help is */
    s_in_cancel = restart_in_cancel;
    s_restart_in_cancel = 99;
    orch_cancel();
    s_in_cancel = NULL;
    check(s_restart_in_cancel == -2, "a restart asked during a cancel: -2");
    pump_until(idle_now, NULL, 3000);

    /* a cancelled restart is no switch: asking for A afterwards sends nothing and counts nothing */
    before = switches();
    check(orch_restart_activity("A", 0, NULL, 0) == 0, "a second restart is accepted");
    orch_cancel();
    pump_until(idle_now, NULL, 3000);
    rec_clear();
    check(orch_switch_activity("A", 0, NULL, 0) == 0, "asking for A after the cancelled restart");
    pump_until(idle_now, NULL, 3000);
    check(count_prefix("send") == 0, "nothing goes out");
    check(switches() == before, "and no switch is counted");
}

/* 11. power off while off */
static void scenario_off_resend(void) {
    printf("[-] 11. a power off while off: nothing, unless asked; asked, the discrete power offs again, no switch\n");
    reset_to("-1");
    unsigned long before = switches();
    s_resend[0] = mk(STEP_ACT_DEVICE_CMD, "tv", "PowerOff", 100);
    s_resend[1] = mk(STEP_ACT_DELAY, NULL, NULL, 200);
    s_resend[2] = mk(STEP_ACT_DEVICE_CMD, "box", "PowerOff", 50);
    s_resend_n = 3;
    check(orch_power_off(0, NULL, 0) == 0, "a plain power off while off is accepted");
    pump_for(500);
    check(count_prefix("send") == 0, "without the request nothing is sent");
    check_seq("state", "state stopping -1 busy=1 sending=0 queued=null to=-1 | state idle -1 busy=0 sending=0 queued=null",
              "the empty transition's events, as before");
    check(switches() == before, "the switch count stays");
    rec_clear();
    check(orch_power_off_ex(0, 1, NULL, 0) == 0, "the power off asking to send again is accepted");
    check(access("/tmp/activity_target", F_OK) != 0, "/tmp/activity_target is not written");
    pump_until(idle_now, NULL, 3000);
    check_seq("send", "send tv/PowerOff | send box/PowerOff", "the discrete power offs go out again");
    check_gap("send tv/PowerOff", "send box/PowerOff", 100 + 200);
    check_seq("state", "state stopping -1 busy=1 sending=1 queued=null to=-1 | state idle -1 busy=0 sending=0 queued=null",
              "activity_state: stopping, then idle");
    check_seq("progress", "progress -1 stopping 0/3 'Power off again: re-sending the discrete power offs' error=0 failed=-1 | "
                          "progress -1 stopping 1/3 'tv PowerOff' error=0 failed=-1 | "
                          "progress -1 stopping 2/3 'Delay 200' error=0 failed=-1 | "
                          "progress -1 stopping 3/3 'box PowerOff' error=0 failed=-1 | "
                          "progress -1 idle 0/0 'Transition completed' error=0 failed=0",
              "its frames, then Transition completed");
    check(switches() == before, "the switch count stays");
    check(strcmp(orch_get_current_activity(), "-1") == 0 && orch_get_state() == ORCH_STATE_IDLE, "still PowerOff, idle");

    rec_clear();
    s_resend_n = 0;
    check(orch_power_off_ex(0, 1, NULL, 0) == 0, "asked, with nothing to send again the power off is accepted");
    pump_for(500);
    check(count_prefix("send") == 0, "nothing is sent");
    check_seq("state", "state stopping -1 busy=1 sending=0 queued=null to=-1 | state idle -1 busy=0 sending=0 queued=null",
              "the empty transition's events, as before");
    check(switches() == before, "the switch count stays");

    /* a cancelled re-send is no switch: the next one sends the power offs again */
    s_resend_n = 3;
    check(orch_power_off_ex(0, 1, NULL, 0) == 0, "a re-send is accepted");
    orch_cancel();
    pump_until(idle_now, NULL, 3000);
    rec_clear();
    check(orch_power_off_ex(0, 1, NULL, 0) == 0, "asked again after the cancelled re-send");
    pump_until(idle_now, NULL, 3000);
    check(count_prefix("send tv/PowerOff") == 1 && count_prefix("send box/PowerOff") == 1,
          "the power offs go out again");
    check(switches() == before, "the switch count stays");

    /* a power off from an activity is still a switch */
    reset_to("B");
    s_resend_n = 3;
    orch_power_off_ex(0, 1, NULL, 0);
    pump_until(idle_now, NULL, 3000);
    check(switches() == before + 1, "a power off from B counts as a switch");
    check(count_prefix("send tv/PowerOff") == 0, "and sends B's stop, not the re-send");
    s_resend_n = 0;
}

static void run_all(void) {
    printf("[-] The machine %s\n", s_real_clock ? "on its own thread" : "driven by passes");
    scenario_start();
    scenario_stop_tail();
    scenario_takeover();
    scenario_power_off_during_start();
    scenario_tail_dropped();
    scenario_help();
    scenario_cancel();
    scenario_device_job();
    if (!s_real_clock) scenario_same_pass(); /* makes its passes itself */
    /* their event lists count on the passes' order (a switch queued behind the restart) */
    if (!s_real_clock) scenario_restart();
    if (!s_real_clock) scenario_off_resend();
}

int main(void) {
    sandbox_make();
    s_acts = cJSON_Parse("{\"activities\":[{\"id\":\"A\"},{\"id\":\"B\"},{\"id\":\"C\"}]}");
    orch_set_progress_callback(on_progress, NULL);

    plan_t *p = plan("-1", "A");
    main_step(p, STEP_ACT_DEVICE_CMD, "tv", "PowerOn", 100);
    main_step(p, STEP_ACT_DEVICE_CMD, "av", "PowerOn", 150);
    main_step(p, STEP_ACT_DELAY, NULL, NULL, 200);
    main_step(p, STEP_ACT_DEVICE_CMD, "tv", "InputHdmi1", 50);
    main_step(p, STEP_ACT_DEVICE_CMD, "tv", "Missing", 60);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    tail_step(p, 4, 0, "av", "Input", 80);
    tail_step(p, 4, 300, "tv", "Menu", 50);

    p = plan("A", "B");
    main_step(p, STEP_ACT_DEVICE_CMD, "av", "Stop", 100);
    main_step(p, STEP_ACT_STOP_SWITCHED, NULL, NULL, 0);
    main_step(p, STEP_ACT_DEVICE_CMD, "box", "PowerOn", 300);
    main_step(p, STEP_ACT_DEVICE_CMD, "box", "Home", 100);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    tail_step(p, 1, 50, "tv", "PowerOff", 100);
    tail_step(p, 1, 150, "av", "PowerOff", 100);
    tail_step(p, 4, 0, "box", "Input", 100);

    p = plan("B", "C");
    main_step(p, STEP_ACT_DEVICE_CMD, "box", "Off", 100);
    main_step(p, STEP_ACT_DELAY, NULL, NULL, 600);
    main_step(p, STEP_ACT_DEVICE_CMD, "tv", "PowerOn", 100);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);

    p = plan("B", "A");
    main_step(p, STEP_ACT_DEVICE_CMD, "tv", "Start", 100);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);

    p = plan("A", "C");
    main_step(p, STEP_ACT_DEVICE_CMD, "av", "Stop", 100);
    main_step(p, STEP_ACT_STOP_SWITCHED, NULL, NULL, 0);
    main_step(p, STEP_ACT_DEVICE_CMD, "box", "PowerOn", 0);
    main_step(p, STEP_ACT_DEVICE_CMD, "box", "Home", 100);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    tail_step(p, 1, 0, "tv", "PowerOff", 100);
    tail_step(p, 1, 10000, "lamp", "Light", 100);
    tail_step(p, 4, 0, "box", "Input", 100);

    p = plan("A", "-1"); /* what the builder makes of B's start: box is on */
    main_step(p, STEP_ACT_DEVICE_CMD, "box", "PowerOff", 300);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);

    p = plan("B", "-1");
    main_step(p, STEP_ACT_DEVICE_CMD, "box", "PowerOff", 300);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);

    s_real_clock = 1;
    check(orch_thread_start(NULL) == 0, "the machine's thread starts");
    run_all();
    reset_to("-1");
    orch_thread_stop();
    s_now_ms = get_now_ms(); /* the simulated clock goes on from the real one */
    s_real_clock = 0;
    run_all();
    reset_to("-1");
    check(s_self_copies == 0, "no step is copied onto itself");
    static orch_step_t one;
    orch_step_t *volatile to = &one, *volatile from = &one;
    *to = *from;
    check(s_self_copies == 1, "and such a copy would have been seen");
    check(sandbox_remove(), "every file the orchestrator wrote was in the test's own folder, under a known name");
    cJSON_Delete(s_acts);
    if (g_fails) {
        printf("[!] %d check(s) failed\n", g_fails);
        return 1;
    }
    printf("[+] Activity transitions, order and timing: all checks passed\n");
    return 0;
}
