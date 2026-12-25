/*
 * The states of the activity transition's machine (orchestrator.c, docs/ACTIVITY_FSM_DESIGN.md 3,
 * roadmap 3.2 part 1): the main track's None, Due and Timed with the moves between them, the tail
 * track's Anchor, Timed, Due and Sent, and what each state does at a pass of orch_tick_locked().
 * test_orch_machine.c pins the order and timing of whole transitions; this test checks each move
 * on its own, with the wait of a Timed step cut short instead of waited out.
 *
 *  1. a sequence queued: Due(0); an empty one: None
 *  2. Due(i), a command: it goes out, Timed(i) until the end of its delay (50 ms without one)
 *  3. Timed(i) before its time: nothing goes out, the step stays
 *  4. a delay step: nothing goes out, Timed for its delay
 *  5. a held key: Timed for its hold and its delay
 *  6. the stop's Switched marker: its tail steps get their times, the activity does not change,
 *     the next step is Due at the next pass
 *  7. the start's Switched marker: the target becomes the current activity (running), its tail
 *     steps get their times
 *  8. Due past the last step: the end (None, "Transition completed")
 *  9. a stopOnError step of an inline macro that fails: the rest of its macro is passed over, and
 *     the wait is the macro's last step's
 * 10. tail steps: Anchor, Timed, Due, Sent; a pass sends the due ones and the track ends with the
 *     last
 * 11. a cancel in Timed: None
 * 12. the time a device-power job still runs counts the step's wait only while Timed
 */
#include "orch_sandbox.h"

#include "../payload/source/orchestrator.c"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* ---- stand-ins for what orchestrator.c calls ---------------------------------------------- */
int g_dry_run = 1;
int g_log_level = 1;
__thread ha_send_ctx_t *g_ha_ctx;
__thread int g_macro_step;
__thread int g_timed_hold;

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
int hw_ir_cancel(uint8_t ports) { (void)ports; return 0; }
void hw_ir_hold_next_press_for(uint32_t hold_ms) { (void)hold_ms; }
uint32_t hw_last_send_wait_ms(void) { return 0; }
int hw_ir_send_harmony_keycode(const char *keycode, uint8_t ports, int repeats) { (void)keycode; (void)ports; (void)repeats; return -1; }
int hw_ir_send_pronto(const char *pronto_hex, uint8_t ports, int repeats) { (void)pronto_hex; (void)ports; (void)repeats; return 0; }
int run_bt_saved_script(const char *type, const char *bdaddr, const char *script, int gap_ms, char *out, size_t outlen) {
    (void)type; (void)bdaddr; (void)script; (void)gap_ms; (void)out; (void)outlen;
    return 0;
}
int orch_step_power_on_kind(const struct ir_inventory *inv, const orch_step_t *s) { (void)inv; (void)s; return ORCH_POWER_NONE; }
void orch_device_power_state(const char *device_id, char *out, size_t len) {
    (void)device_id;
    if (len) out[0] = '\0';
}
void orch_build_set_early(const orch_warm_t *early, size_t n) { (void)early; (void)n; }
void orch_build_set_warm(orch_warm_t *warm, size_t n) { (void)warm; (void)n; }
size_t orch_build_warm_count(void) { return 0; }
int orch_build_cut(void) { return 0; }
int orch_build_input(const char *device_id, uint32_t key, const char *from, orch_step_t *steps, size_t max, size_t *count) {
    (void)device_id; (void)key; (void)from; (void)steps; (void)max;
    *count = 0;
    return -1;
}
void orch_build_set_takeover(const orch_takeover_t *t) { (void)t; }
int orch_build_steps(const char *current_id, const char *target_id, orch_step_t *main_steps, size_t max_main,
                     size_t *main_count_out, orch_bg_step_t *bg_steps, size_t max_bg, size_t *bg_count_out,
                     uint32_t *switched_at_ms, uint32_t *true_end_ms) {
    (void)current_id; (void)target_id; (void)main_steps; (void)max_main; (void)main_count_out; (void)bg_steps;
    (void)max_bg; (void)bg_count_out; (void)switched_at_ms; (void)true_end_ms;
    return -1;
}
int orch_build_device_power(const char *device_id, int on, orch_step_t *steps, size_t max, size_t *count_out,
                            orch_device_power_info_t *info, int use_state) {
    (void)device_id; (void)on; (void)steps; (void)max; (void)count_out; (void)info; (void)use_state;
    return -1;
}
/* a stop while off (#534): nothing to send again here */
int orch_build_off_resend(orch_step_t *steps, size_t max, size_t *count_out) {
    (void)steps; (void)max;
    *count_out = 0;
    return 0;
}

/* the sends ("Missing" cannot be sent), the last progress frame */
static char s_sent[512];
static int s_nsent;
int hw_device_command_send_ref(const char *target, int match_mode, const char *command_id, const char *command,
                               const char *transport, const char *plugin_id, int action, int value) {
    (void)match_mode; (void)command_id; (void)transport; (void)plugin_id; (void)value;
    /* a held key's repeats and release (hw_hold.c) are not new sends */
    if (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS) {
        size_t l = strlen(s_sent);
        snprintf(s_sent + l, sizeof(s_sent) - l, "%s%s/%s", l ? " " : "", target, command);
        s_nsent++;
    }
    return strcmp(command, "Missing") == 0 ? -6 : 0;
}
void hub_events_emit(hub_event_type_t type, cJSON *payload) {
    (void)type;
    cJSON_Delete(payload);
}
static char s_progress[128];
static void on_progress(const char *activity_id, orch_state_t state, int current_step, int total_steps,
                        const char *step_desc, int step_error, int failed_steps, void *user_data) {
    (void)state; (void)step_error; (void)failed_steps; (void)user_data;
    snprintf(s_progress, sizeof(s_progress), "%s %d/%d %s", activity_id, current_step, total_steps, step_desc);
}

/* ---- helpers ---------------------------------------------------------------------------------- */
static int g_fails;
static void check(int cond, const char *what) {
    printf("  %s %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) g_fails++;
}

static orch_step_t mk(step_action_type_t type, const char *dev, const char *cmd, uint32_t delay) {
    orch_step_t s;
    memset(&s, 0, sizeof(s));
    s.type = type;
    if (dev) snprintf(s.device_id, sizeof(s.device_id), "%s", dev);
    if (cmd) snprintf(s.command_name, sizeof(s.command_name), "%s", cmd);
    s.delay_ms = delay;
    snprintf(s.description, sizeof(s.description), "%s %s", dev ? dev : "-", cmd ? cmd : "-");
    return s;
}

static orch_bg_step_t tail(int anchor, uint32_t offset, const char *dev, const char *cmd) {
    orch_bg_step_t b;
    memset(&b, 0, sizeof(b));
    b.step = mk(STEP_ACT_DEVICE_CMD, dev, cmd, 50);
    b.anchor_step = anchor;
    b.relative_offset_ms = offset;
    return b;
}

static void pass(void) {
    queue_lock();
    orch_tick_locked();
    queue_unlock();
}

/* the wait of the step in Timed is over */
static void wait_over(void) {
    g_next_deadline_ms = get_now_ms() - 1;
}

static void sends_clear(void) {
    s_sent[0] = '\0';
    s_nsent = 0;
}

/* a transition from current to target with these steps and tails, as switch_activity_locked()
 * leaves it */
static void begin(const char *current, const char *target, const orch_step_t *steps, size_t n,
                  const orch_bg_step_t *tails, size_t nt) {
    orch_cancel();
    pthread_mutex_lock(&g_act_lock);
    snprintf(g_current_act, sizeof(g_current_act), "%s", current);
    snprintf(g_target_act, sizeof(g_target_act), "%s", target);
    set_state(strcmp(target, ORCH_POWEROFF_ID) == 0 ? ORCH_STATE_STOPPING : ORCH_STATE_STARTING);
    pthread_mutex_unlock(&g_act_lock);
    g_failed_steps = 0;
    orch_enqueue_bg_steps(tails, nt, n);
    orch_enqueue_steps(steps, n);
    sends_clear();
    s_progress[0] = '\0';
}

/* got is ms after the last pass (the clock is simulated and stands still: orch_sandbox.h) */
static int in_pass(uint64_t got, uint64_t ms) {
    return got == s_now_ms + ms;
}

/* ---- the states ------------------------------------------------------------------------------- */
static void test_main_track(void) {
    printf("[*] the main track\n");
    orch_step_t none[1] = {0};
    begin("-1", "A", none, 0, NULL, 0);
    check(g_step_state == ORCH_STEP_NONE && g_queue_len == 0, "1. an empty sequence: None");

    orch_step_t steps[] = {
        mk(STEP_ACT_DEVICE_CMD, "av", "Stop", 120),
        mk(STEP_ACT_STOP_SWITCHED, NULL, NULL, 0),
        mk(STEP_ACT_DEVICE_CMD, "tv", "PowerOn", 0),
        mk(STEP_ACT_DELAY, NULL, NULL, 400),
        mk(STEP_ACT_DEVICE_CMD, "tv", "Ok", 100),
        mk(STEP_ACT_SWITCHED, NULL, NULL, 0),
    };
    steps[4].hold_ms = 300;
    orch_bg_step_t tails[] = {tail(1, 5000, "av", "PowerOff"), tail(4, 0, "tv", "Input")};
    begin("B", "A", steps, 6, tails, 2);
    check(g_step_state == ORCH_STEP_DUE && g_current_step == 0 && g_queue_len == 6, "1. a sequence queued: Due(0)");

    pass();
    check(strcmp(s_sent, "av/Stop") == 0, "2. Due(0), a command: it goes out");
    check(g_step_state == ORCH_STEP_TIMED && g_current_step == 1 && in_pass(g_next_deadline_ms, 120),
          "2. then Timed until the end of its delay");
    check(strcmp(s_progress, "A 1/6 av Stop") == 0, "2. its progress frame");

    pass();
    check(s_nsent == 1 && g_step_state == ORCH_STEP_TIMED && g_current_step == 1,
          "3. Timed before its time: nothing goes out, the step stays");

    wait_over();
    pass();
    uint64_t t = s_now_ms;
    check(g_step_state == ORCH_STEP_DUE && g_current_step == 2 && s_nsent == 1,
          "6. the stop's Switched marker: the next step is Due, nothing goes out");
    check(in_pass(g_bg_queue[0].target_time_ms, 5000) && tail_state(&g_bg_queue[0], t) == ORCH_TAIL_TIMED,
          "6. its tail step has its time (Timed)");
    check(tail_state(&g_bg_queue[1], t) == ORCH_TAIL_ANCHOR, "6. the start's tail step still waits for its marker");
    check(strcmp(g_current_act, "B") == 0 && g_state == ORCH_STATE_STARTING, "6. the activity does not change");

    pass();
    check(strcmp(s_sent, "av/Stop tv/PowerOn") == 0 && g_step_state == ORCH_STEP_TIMED &&
              in_pass(g_next_deadline_ms, 50),
          "2. a command without a delay: Timed for 50 ms");

    wait_over();
    pass();
    check(s_nsent == 2 && g_step_state == ORCH_STEP_TIMED && g_current_step == 4 && in_pass(g_next_deadline_ms, 400),
          "4. a delay step: nothing goes out, Timed for its delay");

    wait_over();
    pass();
    check(strcmp(s_sent, "av/Stop tv/PowerOn tv/Ok") == 0 && g_step_state == ORCH_STEP_TIMED &&
              in_pass(g_next_deadline_ms, 300 + 100),
          "5. a held key: Timed for its hold and its delay");

    wait_over();
    pass();
    check(g_step_state == ORCH_STEP_DUE && g_current_step == 6, "7. the start's Switched marker: Due (past the last step)");
    check(strcmp(g_current_act, "A") == 0 && g_state == ORCH_STATE_RUNNING && strcmp(s_progress, "A 6/6 Activity switched") == 0,
          "7. the target is the current activity, running");
    check(in_pass(g_bg_queue[1].target_time_ms, 0), "7. its tail step has its time");

    pass();
    check(g_step_state == ORCH_STEP_NONE && g_queue_len == 0 && strcmp(s_progress, "A 0/0 Transition completed") == 0,
          "8. Due past the last step: the end, None");
    check(strstr(s_sent, "tv/Input") != NULL, "10. the start's tail step went out at its time");
    orch_cancel();
}

static void test_macro_stop(void) {
    printf("[*] a stopOnError step of an inline macro\n");
    orch_step_t steps[] = {
        mk(STEP_ACT_DEVICE_CMD, "tv", "Missing", 70),
        mk(STEP_ACT_DEVICE_CMD, "tv", "Two", 80),
        mk(STEP_ACT_DEVICE_CMD, "tv", "Three", 900),
        mk(STEP_ACT_DEVICE_CMD, "tv", "After", 50),
    };
    for (int i = 0; i < 3; i++) steps[i].macro_group = 7;
    steps[0].macro_stop = 1;
    begin("-1", "A", steps, 4, NULL, 0);
    pass();
    check(s_nsent == 1 && g_failed_steps == 1, "9. the failed step counts");
    check(g_step_state == ORCH_STEP_TIMED && g_current_step == 3 && in_pass(g_next_deadline_ms, 900),
          "9. the rest of the macro is passed over, the wait is its last step's");
    wait_over();
    pass();
    check(strcmp(s_sent, "tv/Missing tv/After") == 0, "9. the step after the macro goes out next");
    orch_cancel();
}

static void test_tail_track(void) {
    printf("[*] the tail track\n");
    orch_bg_step_t b;
    memset(&b, 0, sizeof(b));
    uint64_t now = get_now_ms();
    check(tail_state(&b, now) == ORCH_TAIL_ANCHOR, "10. no time: Anchor");
    b.target_time_ms = now + 100;
    check(tail_state(&b, now) == ORCH_TAIL_TIMED, "10. before its time: Timed");
    check(tail_state(&b, now + 100) == ORCH_TAIL_DUE, "10. at its time: Due");
    b.executed = 1;
    check(tail_state(&b, now + 100) == ORCH_TAIL_SENT, "10. gone out: Sent");

    orch_step_t none[1] = {0};
    orch_bg_step_t tails[] = {tail(1, 0, "tv", "PowerOff"), tail(1, 0, "av", "PowerOff"), tail(1, 5000, "box", "PowerOff")};
    begin("A", "-1", none, 0, tails, 3);
    tail_anchor(1, get_now_ms());
    pass();
    check(strcmp(s_sent, "tv/PowerOff av/PowerOff") == 0, "10. a pass sends every due tail step, in order");
    check(g_bg_len == 3 && tail_state(&g_bg_queue[2], get_now_ms()) == ORCH_TAIL_TIMED, "10. the one not due waits");
    g_bg_queue[2].target_time_ms = get_now_ms() - 1;
    pass();
    check(s_nsent == 3 && g_bg_len == 0, "10. the last one sent: the track ends");
    orch_cancel();
}

static void test_cancel_and_job(void) {
    printf("[*] cancel, and a device-power job's time left\n");
    orch_step_t steps[] = {mk(STEP_ACT_DEVICE_CMD, "tv", "PowerOn", 300), mk(STEP_ACT_DELAY, NULL, NULL, 200)};
    begin("-1", "A", steps, 2, NULL, 0);
    pass();
    check(g_step_state == ORCH_STEP_TIMED, "11. Timed after the first step");
    orch_cancel();
    check(g_step_state == ORCH_STEP_NONE && g_queue_len == 0 && g_state == ORCH_STATE_IDLE, "11. a cancel: None");

    /* a queue that has just been replaced is Due: an older wait (of the job it took over) does
     * not count */
    begin("-1", "A", steps, 2, NULL, 0);
    g_next_deadline_ms = get_now_ms() + 5000;
    queue_lock();
    uint32_t left = job_left_ms();
    queue_unlock();
    check(left == 500, "12. Due: the steps left, not an older wait");
    pass();
    queue_lock();
    left = job_left_ms();
    queue_unlock();
    check(left == 500, "12. Timed: what is left of the step's wait, and the steps after it");
    orch_cancel();
}

int main(void) {
    sandbox_make();
    s_acts = cJSON_Parse("{\"activities\":[{\"id\":\"A\"},{\"id\":\"B\"}]}");
    orch_set_progress_callback(on_progress, NULL);
    test_main_track();
    test_macro_stop();
    test_tail_track();
    test_cancel_and_job();
    check(sandbox_remove(), "every file the orchestrator wrote was in the test's own folder, under a known name");
    cJSON_Delete(s_acts);
    if (g_fails) {
        printf("[!] %d check(s) failed\n", g_fails);
        return 1;
    }
    printf("[+] Activity machine states: all checks passed\n");
    return 0;
}
