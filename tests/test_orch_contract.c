/*
 * The step contract (docs/ACTIVITY_FSM_DESIGN.md 4, 5.3 and 6, orchestrator.c): a step that waits for its
 * acknowledgement or for the device state, one the device state leaves out, the second send, the question, the end of a transition by a failed step, and
 * what happens to each when a stop, a switch or a cancel comes. The machine runs on its own thread
 * and the acknowledgements come from another one, as in hub_daemon (also under ThreadSanitizer,
 * tests/suite.d/26-unit-tests-b.sh).
 */
/* Real time: the waits a check tells apart lie some 300 ms or more apart, as a CI machine can stand
 * still for a while */
#define ORCH_ACK_MAX_MS 1000
#define ORCH_RETRY_PAUSE_MS 300
#define ORCH_ASK_MAX_MS 1000
#define STATE_RULE_ASIDE_MS 600
#include "orch_sandbox.h"

#include "../payload/source/orchestrator.c"
#include "orch_stubs.h"
#include "../payload/source/step_contract.h"

/* ---- the transport: what each command gets, and when ------------------------------------------- */
typedef struct {
    const char *command;
    int nth;            /* the send it is for, from 1; 0: every one */
    int rc;             /* what the send returns */
    int ms;             /* the result comes this long after the send; -1: before it returns */
    const char *result; /* NULL: never */
    const char *reason;
    int power;          /* not a result: what the state source of "tv" says then */
    const char *input;
} script_t;
static script_t s_script[16];
static int s_nscript;
static struct { char command[64]; int n; } s_sent[32];
static int s_nsent;
static struct { unsigned token; uint64_t at; const script_t *s; } s_due[32];
static int s_ndue, s_stop;
static pthread_mutex_t s_tr_lock = PTHREAD_MUTEX_INITIALIZER;

int stub_send(const char *device, const char *command, int action) {
    (void)device;
    if (action != HW_BTN_ACTION_TAP && action != HW_BTN_ACTION_PRESS) return 0;
    const script_t *hit = NULL;
    pthread_mutex_lock(&s_tr_lock);
    int k = 0;
    while (k < s_nsent && strcmp(s_sent[k].command, command) != 0) k++;
    if (k == s_nsent && s_nsent < 32) {
        snprintf(s_sent[k].command, sizeof(s_sent[k].command), "%s", command);
        s_sent[k].n = 0;
        s_nsent++;
    }
    int nth = ++s_sent[k].n;
    unsigned token = g_ha_ctx->step_token;
    for (int i = 0; i < s_nscript; i++) {
        const script_t *s = &s_script[i];
        if (strcmp(s->command, command) != 0 || (s->nth && s->nth != nth) || (!s->input && hit)) continue;
        if (!s->input) hit = s;
        if (s->ms < 0 || s_ndue == 32) continue;
        s_due[s_ndue].token = token;
        s_due[s_ndue].at = get_now_ms() + (uint64_t)s->ms;
        s_due[s_ndue++].s = s;
    }
    pthread_mutex_unlock(&s_tr_lock);
    if (!hit) return 0; /* a command without an event */
    if (token) g_ha_ctx->step_begun = 1;
    if (hit->ms < 0) orch_step_result(token, hit->result, hit->reason);
    if (strcmp(command, "SlowSend") == 0) usleep(30000);
    return hit->rc;
}

static void *transport(void *arg) {
    (void)arg;
    for (;;) {
        unsigned token = 0;
        const script_t *s = NULL;
        pthread_mutex_lock(&s_tr_lock);
        int stop = s_stop;
        for (int i = 0; i < s_ndue && !s; i++) {
            if (get_now_ms() < s_due[i].at) continue;
            token = s_due[i].token;
            s = s_due[i].s;
            s_due[i] = s_due[--s_ndue];
        }
        pthread_mutex_unlock(&s_tr_lock);
        if (stop) return NULL;
        if (s && s->input) dev_says("tv", s->power, s->input);
        else if (s && s->result) orch_step_result(token, s->result, s->reason);
        else if (!s) usleep(500);
    }
}

static void on(const char *command, int nth, int rc, int ms, const char *result, const char *reason) {
    pthread_mutex_lock(&s_tr_lock);
    s_script[s_nscript++] = (script_t){command, nth, rc, ms, result, reason, 0, NULL};
    pthread_mutex_unlock(&s_tr_lock);
}
/* the state source of "tv" says this, ms after the send */
static void says(const char *command, int nth, int ms, int power, const char *input) {
    pthread_mutex_lock(&s_tr_lock);
    s_script[s_nscript++] = (script_t){command, nth, 0, ms, NULL, NULL, power, input};
    pthread_mutex_unlock(&s_tr_lock);
}

/* ---- frames --------------------------------------------------------------------------------------- */
/* "frame 1 waiting", "frame 1 failed (no link) error=-1", "end Transition completed failed=0" */
static uint32_t s_elapsed; /* of the last frame */
static void on_progress(const char *act, orch_state_t st, int step, int total, const char *desc, int err, int failed,
                        void *user) {
    (void)act; (void)st; (void)total; (void)user;
    const orch_frame_t *f = orch_progress_frame();
    if (f) {
        s_elapsed = f->elapsed_ms;
        char e[24] = "";
        if (err) snprintf(e, sizeof(e), " error=%d", err);
        rec("frame %d%s %s%s%s%s%s%s", step, f->tail ? "/tail" : "", f->result ? f->result : "-",
            f->reason[0] ? " (" : "", f->reason, f->reason[0] ? ")" : "", e, f->ask_ms ? " ask" : "");
    } else if (failed >= 0) {
        rec("end %s failed=%d", desc, failed);
    }
}

static void check_frames(const char *want, const char *what) {
    char got[2048] = "";
    pthread_mutex_lock(&s_rec_lock);
    for (int i = 0; i < s_nrec; i++) {
        const char *t = s_rec[i].text;
        if (strncmp(t, "frame ", 6) != 0 && strncmp(t, "end ", 4) != 0) continue;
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

/* ---- the scenarios' frame --------------------------------------------------------------------------- */
static int at_rest(void) {
    orch_status_t st;
    queue_lock();
    orch_get_status(&st);
    queue_unlock();
    return !st.busy && !st.sending && !st.queued[0];
}
static int wait_for(const char *text, long ms) {
    uint64_t end = get_now_ms() + (uint64_t)ms;
    while (get_now_ms() < end) {
        if (text ? count(text) > 0 : at_rest()) return 1;
        usleep(500);
    }
    return 0;
}
static int problem(orch_problem_t *p) {
    orch_status_t st;
    orch_get_status(&st);
    if (p) *p = st.problem;
    return (int)st.problem.kind;
}
/* at rest no step is waited for, and the machine's thread sleeps */
static void check_rest(void) {
    if (!wait_for(NULL, 5000)) return; /* the scenario ends in the middle of something */
    usleep(2000);
    int waited = 0;
    queue_lock();
    for (int i = 0; i < ORCH_FLIGHT_MAX; i++) waited += g_flight[i].token && g_flight[i].waited;
    uint64_t next = next_move_ms(get_now_ms());
    queue_unlock();
    if (waited || next) check(0, "at rest nothing is waited for");
}

/* How long this process stood still since the scenario began: a machine that runs the tests may pause
 * it for half a second. Only that is added to a limit, not a step that is late by itself. */
static _Atomic long s_still_ms;
static void *still_watch(void *arg) {
    (void)arg;
    for (;;) {
        struct timespec a, b;
        __real_clock_gettime(CLOCK_MONOTONIC, &a);
        usleep(2000);
        __real_clock_gettime(CLOCK_MONOTONIC, &b);
        long ms = (long)(b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
        if (ms > 30) s_still_ms += ms;
    }
    return NULL;
}
/* text came, less than ms after the scenario began */
static int soon(const char *text, long ms) {
    long t = at(text);
    if (t < 0 || t < ms) return t >= 0;
    usleep(10000); /* the watch may not have counted the last one yet */
    return t < ms + s_still_ms;
}

/* the script and the plans may change: nothing runs */
static void begin(const char *title, const char *act) {
    check_rest();
    printf("[-] %s\n", title);
    orch_cancel();
    wait_for(NULL, 5000);
    pthread_mutex_lock(&s_tr_lock);
    s_nscript = s_nsent = s_ndue = 0;
    pthread_mutex_unlock(&s_tr_lock);
    queue_lock();
    s_nplans = 0;
    forget();
    pthread_mutex_lock(&g_act_lock);
    snprintf(g_current_act, sizeof(g_current_act), "%s", act);
    set_state(strcmp(act, ORCH_POWEROFF_ID) == 0 ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
    pthread_mutex_unlock(&g_act_lock);
    queue_unlock();
    s_still_ms = 0;
    rec_clear();
}
static orch_step_t *cmd(plan_t *p, const char *dev, const char *name, int complete, int on_fail, int retry) {
    orch_step_t *s = main_step(p, STEP_ACT_DEVICE_CMD, dev, name, 20);
    s->complete = (uint8_t)complete;
    s->on_fail = (uint8_t)on_fail;
    s->retry = (uint8_t)retry;
    return s;
}
static void powers(orch_step_t *s, int dir) {
    snprintf(s->power_dev, sizeof(s->power_dev), "%s", s->device_id);
    s->power_dir = (uint8_t)dir;
}
static void go(const char *to) {
    int rc = orch_switch_activity(to, 0, NULL, 0);
    check(rc == 0 || rc == 1, "the request is accepted"); /* 1: it waits for the command that is going out */
}
#define ACKED STEP_COMPLETE_ACKED
#define SENT STEP_COMPLETE_SENT
#define NONE 0

/* A plan -1 -> A: First (as given), then tv/Next */
static orch_step_t *two_steps(int complete, int on_fail, int retry) {
    plan_t *p = plan("-1", "A");
    orch_step_t *s = cmd(p, "tv", "First", complete, on_fail, retry);
    cmd(p, "tv", "Next", NONE, NONE, 0);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    return s;
}

static void test_wait_ack(void) {
    begin("a step waits for its acknowledgement", "-1");
    two_steps(ACKED, NONE, 0);
    on("First", 0, 0, 150, "acked", NULL);
    go("A");
    check(wait_for(NULL, 5000), "it ends");
    check(at("send tv/Next") >= 150 && at("send tv/Next") < ORCH_ACK_MAX_MS, "the next step goes out when it came, not after the delay alone");
    check_frames("frame 1 waiting | frame 1 acked | frame 2 sent | end Transition completed failed=0", "its frames");

    begin("the acknowledgement comes before the delay is over", "-1");
    two_steps(ACKED, NONE, 0)->delay_ms = 500;
    on("First", 0, 0, 10, "acked", NULL);
    go("A");
    wait_for(NULL, 5000);
    check(at("send tv/Next") >= 500, "the delay still runs, from the end of the send");
    check(soon("frame 1 acked", 500), "the frame does not wait for it");

    begin("no answer", "-1");
    two_steps(ACKED, STEP_ON_FAIL_RETRY, ORCH_RETRY_YES);
    on("First", 0, 0, 0, NULL, NULL);
    go("A");
    wait_for(NULL, 5000);
    check(at("send tv/Next") >= ORCH_ACK_MAX_MS, "the wait is bounded");
    check_sends("send tv/First | send tv/Next", "unknown is not failed: not sent again, it may arrive twice");
    check_frames("frame 1 waiting | frame 1 sent (no acknowledgement) | frame 2 sent | end Transition completed failed=0",
                 "and not counted as failed");

    begin("a transport that confirms nothing", "-1");
    two_steps(ACKED, STEP_ON_FAIL_RETRY, ORCH_RETRY_YES);
    on("First", 0, 0, -1, "sent", NULL);
    go("A");
    wait_for(NULL, 5000);
    check_frames("frame 1 sent | frame 2 sent | end Transition completed failed=0", "no wait");

    begin("a held key", "-1");
    two_steps(ACKED, NONE, 0)->hold_ms = 120;
    on("First", 0, 0, 10, "acked", NULL);
    go("A");
    wait_for(NULL, 5000);
    check_sends("press tv/First | release tv/First | send tv/Next", "press, release, next");
    check(at("send tv/Next") >= 140, "the delay runs from the release");
}

static void test_not_waited(void) {
    begin("a step that is only sent fails later", "-1");
    two_steps(NONE, STEP_ON_FAIL_RETRY, ORCH_RETRY_YES)->delay_ms = 400;
    on("First", 0, 0, 20, "failed", "timed out");
    go("A");
    wait_for(NULL, 5000);
    check_sends("send tv/First | send tv/Next", "no wait and no second send");
    check(at("send tv/Next") >= 400 && at("send tv/Next") < ORCH_ACK_MAX_MS, "the delay as before");
    check_frames("frame 1 sent | frame 2 sent | end Transition completed failed=1", "the failure is counted");

    begin("its host is not connected", "-1");
    two_steps(NONE, NONE, 0);
    on("First", 0, 0, 5, "skipped", "no link");
    go("A");
    wait_for(NULL, 5000);
    check_frames("frame 1 sent | frame 2 sent | end Transition completed failed=0", "as before: skipped is no failure");
}

static void test_retry(void) {
    begin("refused, then taken", "-1");
    two_steps(ACKED, STEP_ON_FAIL_RETRY, ORCH_RETRY_YES);
    on("First", 1, 0, 20, "failed", "link closed");
    on("First", 2, 0, 20, "acked", NULL);
    go("A");
    wait_for(NULL, 5000);
    check_sends("send tv/First | send tv/First | send tv/Next", "sent again");
    check(at("send tv/Next") >= 20 + ORCH_RETRY_PAUSE_MS + 20, "after a pause");
    check_frames("frame 1 waiting | frame 1 waiting (link closed) | frame 1 waiting | frame 1 acked | frame 2 sent | "
                 "end Transition completed failed=0", "not counted as failed");

    begin("refused twice", "-1");
    two_steps(ACKED, STEP_ON_FAIL_RETRY, ORCH_RETRY_YES);
    on("First", 0, 0, 5, "failed", "link closed");
    go("A");
    wait_for(NULL, 5000);
    check_sends("send tv/First | send tv/First | send tv/Next", "once more, not twice more");
    check(count("frame 1 failed (link closed) error=-1") == 1 && count("end Transition completed failed=1") == 1,
          "reported once, and the sequence goes on");

    begin("a send that fails at once, without acked", "-1");
    two_steps(NONE, STEP_ON_FAIL_RETRY, ORCH_RETRY_YES);
    on("First", 1, -1, -1, "failed", "plugin not running");
    go("A");
    wait_for(NULL, 5000);
    check_sends("send tv/First | send tv/First | send tv/Next", "sent again");

    begin("its host is not connected, and it had to be acknowledged", "-1");
    two_steps(ACKED, STEP_ON_FAIL_RETRY, ORCH_RETRY_YES);
    on("First", 1, 0, 5, "skipped", "no link");
    on("First", 2, 0, 5, "acked", NULL);
    go("A");
    wait_for(NULL, 5000);
    check_sends("send tv/First | send tv/First | send tv/Next", "an explicit no: sent again");

    begin("the command's class forbids it", "-1");
    two_steps(ACKED, STEP_ON_FAIL_RETRY, ORCH_RETRY_NO);
    on("First", 0, 0, 5, "failed", "link closed");
    go("A");
    wait_for(NULL, 5000);
    check_sends("send tv/First | send tv/Next", "one send");
    check(count("end Transition completed failed=1") == 1, "reported");

    static const struct { int state; int old; const char *result; const char *sends; const char *what; } toggles[] = {
        {-1, 0, "failed", "send tv/First | send tv/Next", "a toggle, the state unknown: one send"},
        {1, 0, "failed", "send tv/First | send tv/Next", "a toggle, the state says it switched: one send"},
        {0, 0, "failed", "send tv/First | send tv/Next", "a toggle that may have arrived, an off right after it: one send"},
        {0, 0, "skipped", "send tv/First | send tv/First | send tv/Next", "a toggle that never went out, still off: sent again"},
        {0, 1, "skipped", "send tv/First | send tv/Next", "a toggle, a state from before it says off: one send"},
        {-1, 0, "skipped", "send tv/First | send tv/Next", "a toggle that never went out, no state source: one send"},
    };
    for (size_t i = 0; i < sizeof(toggles) / sizeof(toggles[0]); i++) {
        begin("a power toggle", "-1");
        powers(two_steps(ACKED, STEP_ON_FAIL_RETRY, ORCH_RETRY_STATE), ORCH_DIR_ON);
        if (toggles[i].old) dev_says("tv", toggles[i].state, "");
        else if (toggles[i].state >= 0) says("First", 0, 2, toggles[i].state, "");
        on("First", 0, 0, 5, toggles[i].result, "link closed");
        go("A");
        wait_for(NULL, 5000);
        check_sends(toggles[i].sends, toggles[i].what);
    }
}

static void test_ask(void) {
    orch_problem_t p;
    begin("the user is asked: again", "-1");
    two_steps(ACKED, STEP_ON_FAIL_ASK, ORCH_RETRY_NO);
    on("First", 1, 0, 5, "failed", "link closed");
    on("First", 2, 0, 5, "acked", NULL);
    go("A");
    check(wait_for("frame 1 waiting (link closed) ask", 1000), "a frame asks");
    check(problem(&p) == ORCH_PROBLEM_ASK && p.step == 1 && strcmp(p.device, "tv") == 0 &&
          strcmp(p.command, "First") == 0 && strcmp(p.activity, "A") == 0 && strcmp(p.reason, "link closed") == 0,
          "the state says which step, and why");
    check(orch_get_state() == ORCH_STATE_STARTING, "it is still starting");
    check(orch_step_answer(NULL, 2, ORCH_ANSWER_RETRY) == -3 && orch_step_answer("A", 0, ORCH_ANSWER_RETRY) == -3,
          "an answer for another step is refused, or without one");
    check(orch_step_answer("B", 1, ORCH_ANSWER_RETRY) == -3, "one about another transition too");
    usleep(60000);
    check(orch_step_answer("A", 1, ORCH_ANSWER_RETRY) == 0, "the answer is taken");
    check(wait_for("frame 1 acked", 1000) && s_elapsed >= 60, "its elapsedMs runs from the first send");
    check(problem(NULL) == ORCH_PROBLEM_NONE, "the question is gone");
    wait_for(NULL, 5000);
    check_sends("send tv/First | send tv/First | send tv/Next", "sent again, whatever its class");
    check(orch_step_answer(NULL, 1, ORCH_ANSWER_RETRY) == -3, "nothing waits any more");

    begin("the user is asked: go on", "-1");
    two_steps(ACKED, STEP_ON_FAIL_ASK, ORCH_RETRY_NO);
    on("First", 0, 0, 5, "failed", "link closed");
    go("A");
    wait_for("frame 1 waiting (link closed) ask", 1000);
    check(orch_step_answer(NULL, 1, ORCH_ANSWER_SKIP) == 0, "the answer is taken");
    wait_for(NULL, 5000);
    check_sends("send tv/First | send tv/Next", "the next step");
    check(count("end Transition completed failed=1") == 1, "reported");

    begin("the user is asked: stop here", "-1");
    two_steps(ACKED, STEP_ON_FAIL_ASK, ORCH_RETRY_NO);
    on("First", 0, 0, 5, "failed", "link closed");
    go("A");
    wait_for("frame 1 waiting (link closed) ask", 1000);
    check(orch_step_answer(NULL, 1, ORCH_ANSWER_ABORT) == 0, "the answer is taken");
    check(wait_for(NULL, 1000) && problem(NULL) == ORCH_PROBLEM_FAILED, "the transition failed");
    check_sends("send tv/First", "nothing follows");

    begin("nobody answers", "-1");
    two_steps(ACKED, STEP_ON_FAIL_ASK, ORCH_RETRY_NO);
    on("First", 0, 0, 5, "failed", "link closed");
    go("A");
    check(wait_for("end Transition completed failed=1", 5000) && at("send tv/Next") >= ORCH_ASK_MAX_MS,
          "the sequence goes on after a while");
    check(problem(NULL) == ORCH_PROBLEM_NONE, "the question is gone");
}

static void test_left_out(void) {
    begin("a toggle whose device is that way already", "-1");
    plan_t *a = plan("-1", "A"), *b = plan("-1", "B");
    orch_step_t *s = cmd(a, "amp", "Flip", NONE, NONE, 0);
    powers(s, ORCH_DIR_ON);
    s->power_toggle = 1;
    s->delay_ms = 1000;
    cmd(b, "tv", "First", NONE, NONE, 0)->delay_ms = 400; /* amp/Flip fails before it is over */
    s = cmd(b, "amp", "Off", ACKED, STEP_ON_FAIL_ABORT, 0);
    powers(s, ORCH_DIR_OFF);
    s->power_toggle = 1;
    s->delay_ms = 80;
    cmd(b, "tv", "Next", NONE, NONE, 0);
    main_step(b, STEP_ACT_SWITCHED, NULL, NULL, 0);
    on("Flip", 0, 0, 20, "failed", "timed out");
    go("A");
    wait_for("send amp/Flip", 1000);
    go("B");
    wait_for(NULL, 5000);
    check_sends("send amp/Flip | send tv/First | send tv/Next", "its first toggle did nothing: the one that switches it off is left out");
    check_frames("frame 1 sent | frame 1 sent | frame 2 skipped (already off) | frame 3 sent | end Transition completed failed=0",
                 "its frame says so; no failure, although it had to be acknowledged");
    check(at("send tv/Next") - at("send tv/First") >= 300, "the steps after it keep their time");
}

static void test_answer_during_send(void) {
    begin("a Help answer while a step goes out", "-1");
    plan_t *p = plan("-1", "A");
    cmd(p, "tv", "SlowSend", ACKED, NONE, 0);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    on("SlowSend", 0, 0, -1, "failed", "link closed");
    on("PowerToggle", 0, 0, -1, "acked", NULL);
    go("A");
    wait_for("send tv/SlowSend", 1000);
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_REPAIR);
    ha_send_ctx_t *prev = ha_ctx_push(&ctx);
    check(orch_help_answer("amp", "PowerToggle", 0) == 0, "its toggle goes out at once");
    ha_ctx_pop(prev);
    wait_for(NULL, 5000);
    check_frames("frame 1 failed (link closed) error=-1 | end Transition completed failed=1", "the step still gets its own result");
}

/* -1 -> A: the TV comes on, the amp fails, the box never gets its command; a tail */
static void abort_plan(void) {
    plan_t *p = plan("-1", "A");
    powers(cmd(p, "tv", "PowerOn", NONE, NONE, 0), ORCH_DIR_ON);
    powers(cmd(p, "amp", "Flip", ACKED, STEP_ON_FAIL_ABORT, 0), ORCH_DIR_ON);
    powers(cmd(p, "box", "Wake", NONE, NONE, 0), ORCH_DIR_ON);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    tail_step(p, 4, 10, "tv", "Tail", 20);
    on("Flip", 1, 0, 10, "failed", "link closed");
}

static void test_abort(void) {
    orch_problem_t p;
    begin("a step ends the start", "-1");
    abort_plan();
    go("A");
    check(wait_for("end Transition failed failed=1", 1000), "a frame says so");
    check(wait_for(NULL, 500) && orch_get_state() == ORCH_STATE_IDLE && strcmp(orch_get_current_activity(), "-1") == 0,
          "the Hub is where it was");
    check(problem(&p) == ORCH_PROBLEM_FAILED && p.step == 2 && strcmp(p.device, "amp") == 0 && strcmp(p.activity, "A") == 0,
          "the state says which step ended it");
    check(access("/tmp/activity_target", F_OK) != 0, "no target any more");
    usleep(80000);
    check_sends("send tv/PowerOn | send amp/Flip", "nothing follows, the tail neither");

    /* a retry: a takeover from the failed one, with the devices as they are */
    rec_clear();
    go("A");
    check(strcmp(s_built_from, "from A stop 0 tv=1 amp=0 box=0") == 0, "asked again: built from what is on");
    if (strcmp(s_built_from, "from A stop 0 tv=1 amp=0 box=0") != 0) printf("      %s\n", s_built_from);
    check(problem(NULL) == ORCH_PROBLEM_NONE, "the failure is over with the new request");
    wait_for(NULL, 5000);

    begin("a power off after a failed start", "-1");
    abort_plan();
    plan_t *off = plan("-1", "-1");
    cmd(off, "tv", "PowerOff", NONE, NONE, 0);
    go("A");
    wait_for("end Transition failed failed=1", 1000);
    go("-1");
    wait_for(NULL, 5000);
    check_sends("send tv/PowerOn | send amp/Flip | send tv/PowerOff", "it runs, though the Hub counts as off");

    begin("a cancel after a failed start", "-1");
    abort_plan();
    go("A");
    wait_for("end Transition failed failed=1", 1000);
    orch_cancel();
    check(problem(NULL) == ORCH_PROBLEM_NONE, "the failure is gone from the state");
    go("A");
    check(strcmp(s_built_from, "from A stop 0 tv=1 amp=0 box=0") == 0, "what is on stays known");
    wait_for(NULL, 5000);

    begin("a device-power job after a failed start", "-1");
    abort_plan();
    go("A");
    wait_for("end Transition failed failed=1", 1000);
    wait_for(NULL, 500);
    orch_device_power_info_t info;
    check(orch_power_device("lamp", 1, 0, &info, NULL) == 0 && wait_for(NULL, 1000), "it runs");
    go("A");
    /* not the lamp: its PowerOn is no toggle, and can be sent again */
    check(strcmp(s_built_from, "from A stop 0 tv=1 amp=0 box=0") == 0, "what the start switched stays known");
    if (strcmp(s_built_from, "from A stop 0 tv=1 amp=0 box=0") != 0) printf("      %s\n", s_built_from);
    wait_for(NULL, 5000);

    begin("a step ends the switch while a tail step holds a key", "B");
    plan_t *hold = plan("B", "A");
    main_step(hold, STEP_ACT_STOP_SWITCHED, NULL, NULL, 0);
    cmd(hold, "tv", "First", ACKED, STEP_ON_FAIL_ABORT, 0);
    main_step(hold, STEP_ACT_SWITCHED, NULL, NULL, 0);
    tail_step(hold, 1, 0, "amp", "Up", 20)->hold_ms = 1000;
    on("First", 0, 0, 60, "failed", "link closed");
    go("A");
    check(wait_for("end Transition failed failed=1", 1000) && wait_for(NULL, 300), "it ends");
    check_sends("press amp/Up | send tv/First | release amp/Up", "the key is released with it");

    begin("a step ends a power off", "A");
    plan_t *stop = plan("A", "-1");
    cmd(stop, "tv", "Mute", NONE, NONE, 0)->stop_idx = 1;
    powers(cmd(stop, "tv", "PowerOff", ACKED, STEP_ON_FAIL_ABORT, 0), ORCH_DIR_OFF);
    main_step(stop, STEP_ACT_SWITCHED, NULL, NULL, 0);
    on("PowerOff", 0, 0, 5, "failed", "link closed");
    go("-1");
    wait_for("end Transition failed failed=1", 1000);
    check(orch_get_state() == ORCH_STATE_RUNNING && strcmp(orch_get_current_activity(), "A") == 0, "A goes on running");
    go("-1");
    check(strcmp(s_built_from, "from -1 stop 1 tv=1") == 0, "asked again: the stop sequence goes on where it was");
    if (strcmp(s_built_from, "from -1 stop 1 tv=1") != 0) printf("      %s\n", s_built_from);
}

/* The queues are replaced while an "acked" step's command goes out: nobody waits for it, and the
 * machine's thread sleeps once all is done (check_rest()) */
static void test_replaced(void) {
    for (int how = 0; how < 3; how++) {
        begin(how == 0 ? "Help while an acked tail step goes out" : how == 1 ? "abort while an acked tail step goes out"
                                                                             : "a cancel while an acked step goes out", how ? "B" : "-1");
        plan_t *p = plan(how ? "B" : "-1", "A");
        if (how == 1) {
            main_step(p, STEP_ACT_STOP_SWITCHED, NULL, NULL, 0);
            cmd(p, "tv", "First", ACKED, STEP_ON_FAIL_ASK, 0);
            on("First", 0, 0, 1, "failed", "link closed");
        }
        if (how == 2) cmd(p, "amp", "SlowSend", ACKED, NONE, 0);
        main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
        if (how != 2) tail_step(p, how ? 1 : 4, how ? 100 : 0, "amp", "SlowSend", 20)->complete = ACKED;
        on("SlowSend", 0, 0, 60, "acked", NULL);
        go("A");
        check(wait_for("send amp/SlowSend", 1000), "it goes out");
        if (how == 0) {
            orch_toggle_t tg[2];
            size_t n = 0;
            check(orch_repair_activity("A", 0, tg, 2, &n, NULL, 0, NULL, NULL, 0) == 0, "Help starts");
        } else if (how == 1) {
            check(orch_step_answer("A", 2, ORCH_ANSWER_ABORT) == 0, "the answer ends the switch");
        } else {
            orch_cancel();
        }
        check(wait_for(NULL, 5000), "it ends");
        usleep(100000);
        queue_lock();
        check(next_move_ms(get_now_ms()) == 0, "the thread has nothing left to do");
        queue_unlock();
    }
}

static void test_requests(void) {
    static const char *const waits[] = {"an acknowledgement", "the pause before the second send", "an answer"};
    for (int w = 0; w < 3; w++) {
        for (int cancel = 0; cancel < 2; cancel++) {
            char title[96];
            snprintf(title, sizeof(title), "%s while a step waits for %s", cancel ? "a cancel" : "a power off", waits[w]);
            begin(title, "-1");
            powers(two_steps(ACKED, w == 1 ? STEP_ON_FAIL_RETRY : w == 2 ? STEP_ON_FAIL_ASK : NONE, ORCH_RETRY_YES), ORCH_DIR_ON);
            plan_t *off = plan("-1", "-1");
            cmd(off, "tv", "PowerOff", NONE, NONE, 0);
            if (w == 0) on("First", 0, 0, cancel ? 300 : 900, "acked", NULL);
            else on("First", 0, 0, 1, "failed", "link closed");
            go("A");
            wait_for(w == 0 ? "frame 1 waiting" : w == 1 ? "frame 1 waiting (link closed)" : "frame 1 waiting (link closed) ask", 1000);
            uint64_t t = get_now_ms();
            if (cancel) {
                orch_cancel();
                check(at_rest() && problem(NULL) == ORCH_PROBLEM_NONE, "it ends at once");
                usleep(350000); /* the acknowledgement comes: nobody waits for it */
                check_sends("send tv/First", "nothing follows");
            } else {
                go("-1");
                check(problem(NULL) == ORCH_PROBLEM_NONE, "no question is left");
                /* before what the step waits for (the pause before a second send: check_sends() below) */
                check(wait_for("send tv/PowerOff", 2000) && get_now_ms() - t < 800, "it takes over at once");
                wait_for(NULL, 5000);
                check_sends("send tv/First | send tv/PowerOff", "the step is not sent again");
                check(strcmp(s_built_from, w == 0 ? "from A stop 0 tv=1" : "from A stop 0 tv=0") == 0,
                      w == 0 ? "what was sent counts as on" : "what failed counts as off");
            }
        }
    }

    begin("a failure after a power off took over", "-1");
    two_steps(NONE, NONE, 0)->delay_ms = 200;
    plan_t *off = plan("-1", "-1");
    cmd(off, "tv", "PowerOff", NONE, NONE, 0);
    cmd(off, "tv", "Close", NONE, NONE, 0)->delay_ms = 100;
    on("First", 0, 0, 60, "failed", "timed out");
    go("A");
    wait_for("send tv/First", 1000);
    go("-1");
    wait_for(NULL, 5000);
    check(count("end Transition completed failed=0") == 1, "it is not counted for the new transition");
}

static void test_tail(void) {
    begin("the tails wait on their own", "A");
    plan_t *p = plan("A", "B");
    main_step(p, STEP_ACT_STOP_SWITCHED, NULL, NULL, 0);
    cmd(p, "tv", "Main", NONE, NONE, 0);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    orch_step_t *t = tail_step(p, 1, 0, "amp", "Slow", 20);
    t->complete = ACKED;
    tail_step(p, 1, 20, "amp", "After", 20);
    tail_step(p, 1, 320, "amp", "Last", 20);
    tail_step(p, 4, 10, "tv", "Other", 20);
    on("Slow", 0, 0, 600, "acked", NULL);
    go("B");
    wait_for("send tv/Other", 1000);
    usleep(10000); /* amp/After is due, and waits for amp/Slow */
    queue_lock();
    uint64_t now = get_now_ms(), next = next_move_ms(now);
    queue_unlock();
    check(count("send amp/After") == 0 && next > now + 50, "the thread sleeps while a due step waits behind it");
    wait_for(NULL, 5000);
    check(at("send amp/After") >= 600 && at("send amp/After") < ORCH_ACK_MAX_MS, "the next step of the same tail waits for the acknowledgement");
    check(at("send amp/Last") - at("send amp/After") >= 150 && at("send amp/Last") >= 600 + 300 - 2, "the later ones move by the same amount");
    check(soon("send tv/Main", 600) && soon("send tv/Other", 600), "the main steps and the other tail do not wait");

    begin("a tail step is sent again", "-1");
    p = plan("-1", "A");
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    t = tail_step(p, 4, 0, "amp", "Slow", 20);
    t->complete = ACKED;
    t->on_fail = STEP_ON_FAIL_RETRY;
    t->retry = ORCH_RETRY_YES;
    tail_step(p, 4, 20, "amp", "After", 20);
    on("Slow", 0, 0, 5, "failed", "link closed");
    go("A");
    wait_for(NULL, 5000);
    check_sends("send amp/Slow | send amp/Slow | send amp/After", "once more, then the next one");
    check_frames("frame 2/tail waiting | end Transition completed failed=0 | frame 2/tail waiting (link closed) | "
                 "frame 2/tail waiting | frame 2/tail failed (link closed) error=-1 | frame 3/tail sent",
                 "its frames, numbered after the main steps");
    check(at("send amp/After") >= ORCH_RETRY_PAUSE_MS + 25, "after it");

    begin("a tail step ends its tail", "A");
    p = plan("A", "B");
    main_step(p, STEP_ACT_STOP_SWITCHED, NULL, NULL, 0);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    t = tail_step(p, 1, 0, "amp", "Slow", 20);
    t->complete = ACKED;
    t->on_fail = STEP_ON_FAIL_ABORT;
    tail_step(p, 1, 60, "amp", "After", 20);
    tail_step(p, 4, 80, "tv", "Other", 20);
    on("Slow", 0, 0, 5, "failed", "link closed");
    go("B");
    wait_for(NULL, 5000);
    check_sends("send amp/Slow | send tv/Other", "the rest of it is dropped, the other tail goes on");
    check(count("frame 3/tail failed (link closed) error=-1") == 1 && count("frame 5/tail sent") == 1,
          "a tail step keeps its number");
    check(problem(NULL) == ORCH_PROBLEM_NONE && strcmp(orch_get_current_activity(), "B") == 0, "B runs");

    begin("a new transition while a tail step waits", "-1");
    p = plan("-1", "A");
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    tail_step(p, 4, 0, "amp", "Slow", 20)->complete = ACKED;
    tail_step(p, 4, 20, "amp", "After", 20);
    cmd(plan("A", "-1"), "tv", "PowerOff", NONE, NONE, 0);
    on("Slow", 0, 0, 200, "acked", NULL);
    go("A");
    wait_for("send amp/Slow", 1000);
    go("-1");
    wait_for(NULL, 5000);
    check_sends("send amp/Slow | send tv/PowerOff", "the tail is dropped");
}

static void test_job(void) {
    orch_device_power_info_t info;
    begin("a device-power job whose command is refused", "-1");
    s_job_complete = ACKED;
    s_job_on_fail = STEP_ON_FAIL_RETRY;
    on("PowerOn", 1, 0, 10, "failed", "link closed");
    on("PowerOn", 2, 0, 10, "acked", NULL);
    main_step(plan("-1", "A"), STEP_ACT_SWITCHED, NULL, NULL, 0);
    check(orch_power_device("tv", 1, 0, &info, NULL) == 0, "it starts");
    wait_for("send tv/PowerOn", 500);
    usleep(30000);
    check(orch_switch_activity("A", 0, NULL, 0) == 1, "a switch during the pause waits: the command is still to be sent");
    wait_for(NULL, 5000);
    check_sends("send tv/PowerOn | send tv/PowerOn", "sent again");
    check(strcmp(s_built_from, " tv=1") == 0, "the switch counts the device as on");

    begin("a device-power job: refused twice", "-1");
    on("PowerOn", 0, 0, 5, "failed", "link closed");
    check(orch_power_device("tv", 1, 0, &info, NULL) == 0, "it starts");
    wait_for(NULL, 5000);
    check_sends("send tv/PowerOn | send tv/PowerOn", "once more");

    begin("a device-power job: the user is not asked", "-1");
    s_job_on_fail = STEP_ON_FAIL_ASK;
    on("PowerOn", 0, 0, 5, "failed", "link closed");
    check(orch_power_device("tv", 1, 0, &info, NULL) == 0, "it starts");
    wait_for("send tv/PowerOn", 500);
    usleep(30000);
    check(problem(NULL) == ORCH_PROBLEM_NONE, "no question");
    wait_for(NULL, 5000);

    begin("a device-power job: abort", "-1");
    s_job_on_fail = STEP_ON_FAIL_ABORT;
    on("PowerOn", 0, 0, 5, "failed", "link closed");
    check(orch_power_device("tv", 1, 0, &info, NULL) == 0, "it starts");
    wait_for(NULL, 5000);
    check(problem(NULL) == ORCH_PROBLEM_NONE, "the job ends, no transition failed");
    s_job_complete = s_job_on_fail = 0;
}

/* A plan -1 -> A whose first step, tv/PowerOn, has to be seen in the device state within ms; then tv/Next */
static orch_step_t *verified(int verify, uint32_t ms, int on_fail, int retry) {
    orch_step_t *s = two_steps(STEP_COMPLETE_VERIFIED, on_fail, retry);
    snprintf(s->command_name, sizeof(s->command_name), "PowerOn");
    powers(s, ORCH_DIR_ON);
    s->verify = (uint8_t)verify;
    s->verify_ms = ms;
    return s;
}
static void run_verified(void) {
    go("A");
    check(wait_for(NULL, 8000), "it ends");
}
#define DONE " | frame 2 sent | end Transition completed failed="

static void test_verified(void) {
    begin("a verified step: the device state shows it", "-1");
    verified(STEP_VERIFY_ON, 4000, NONE, 0);
    dev_says("tv", 0, "");
    on("PowerOn", 0, 0, 5, "acked", NULL);
    says("PowerOn", 0, 150, 1, "");
    run_verified();
    check(at("send tv/Next") >= 150 && at("send tv/Next") < 1500, "the state wakes the machine: no wait for the timeout");
    check_frames("frame 1 waiting | frame 1 verified" DONE "0", "its frames");
    check(count("verdict verified") == 1, "its command's event says verified");

    begin("the state is there before the acknowledgement", "-1");
    verified(STEP_VERIFY_ON, 4000, NONE, 0);
    dev_says("tv", 0, "");
    on("PowerOn", 0, 0, 900, "acked", NULL);
    says("PowerOn", 0, 20, 1, "");
    run_verified();
    check(soon("send tv/Next", 700) && count("frame 1 verified") == 1, "nobody waits for the acknowledgement");

    begin("the old state goes on after the command", "-1");
    verified(STEP_VERIFY_ON, 300, NONE, 0);
    dev_says("tv", 0, "");
    says("PowerOn", 0, 50, 0, "");
    run_verified();
    check(at("send tv/Next") >= 300, "it waits up to its timeout");
    check_frames("frame 1 waiting | frame 1 failed (the device state says off) error=-1" DONE "1", "then it has failed");
    check(count("verdict failed (the device state says off)") == 1, "its event says so");

    begin("only a state from before the command says that it is on", "-1");
    verified(STEP_VERIFY_ON, 300, NONE, 0);
    dev_says_at("tv", -1, "", 1, 0);
    on("PowerOn", 0, 0, 5, "acked", NULL);
    says("PowerOn", 0, 20, -1, "");
    run_verified();
    check_frames("frame 1 waiting | frame 1 acked (device state unknown)" DONE "0", "unknown is not failed, and not verified");
    check(count("verdict acked (device state unknown)") == 1, "nor for its event");

    begin("no state source any more", "-1");
    verified(STEP_VERIFY_ON, 4000, STEP_ON_FAIL_ABORT, 0);
    run_verified();
    check_frames("frame 1 sent (no state source)" DONE "0", "no wait");

    begin("a power toggle whose device has no state source", "-1");
    powers(verified(STEP_VERIFY_ON, 300, STEP_ON_FAIL_RETRY, ORCH_RETRY_STATE), ORCH_DIR_ON);
    run_verified();
    check_frames("frame 1 sent (no state source)" DONE "0", "where the Hub thinks it leads does not verify it");
    check(count("send tv/PowerOn") == 1, "and it is not sent again");

    begin("the state source goes away while the step waits", "-1");
    verified(STEP_VERIFY_ON, 4000, NONE, 0);
    dev_says("tv", 0, "");
    go("A");
    wait_for("frame 1 waiting", 1000);
    dev_silent();
    orch_state_changed();
    wait_for(NULL, 2000);
    check_frames("frame 1 waiting | frame 1 sent (no state source)" DONE "0", "the wait ends");

    begin("the command does not reach the device", "-1");
    verified(STEP_VERIFY_ON, 4000, NONE, 0);
    dev_says("tv", 0, "");
    on("PowerOn", 0, 0, 100, "failed", "link closed");
    run_verified();
    check(at("send tv/Next") < 1500, "the wait ends with it");
    check_frames("frame 1 waiting | frame 1 failed (link closed) error=-1" DONE "1", "failed, with the transport's reason");

    begin("a value from before the command is no failure", "-1");
    verified(STEP_VERIFY_ON, 300, STEP_ON_FAIL_ABORT, 0);
    dev_says("tv", 0, "");
    on("PowerOn", 0, 0, 5, "acked", NULL);
    run_verified();
    check_frames("frame 1 waiting | frame 1 acked (device state unknown)" DONE "0", "the source has not looked since: unknown");

    begin("its transport says no after its time was over", "-1");
    verified(STEP_VERIFY_ON, 100, NONE, 0)->delay_ms = 1000;
    dev_says("tv", -1, "");
    on("PowerOn", 0, 0, 500, "failed", "link closed");
    run_verified();
    check_frames("frame 1 waiting | frame 1 sent (device state unknown)" DONE "1", "it still counts as failed");

    begin("the send itself fails", "-1");
    verified(STEP_VERIFY_ON, 4000, NONE, 0);
    dev_says("tv", 0, "");
    on("PowerOn", 0, -1, 0, NULL, NULL);
    run_verified();
    check(count("frame 1 failed error=-1") == 1 && count("verdict -") == 1, "no wait, and its event does not wait either");

    begin("a cancel while it goes out", "-1");
    orch_step_t *s = verified(STEP_VERIFY_ON, 4000, NONE, 0);
    snprintf(s->command_name, sizeof(s->command_name), "SlowSend");
    dev_says("tv", 0, "");
    on("SlowSend", 0, 0, -1, "sent", NULL);
    go("A");
    wait_for("send tv/SlowSend", 1000);
    orch_cancel();
    wait_for(NULL, 2000);
    check(count("verdict -") == 1 && count("send tv/Next") == 0, "its event goes out as its transport says");

    begin("a toggle: the state was not known before it", "-1");
    s = verified(STEP_VERIFY_ON, 4000, NONE, 0);
    snprintf(s->command_name, sizeof(s->command_name), "PowerToggle");
    s->power_toggle = 1;
    dev_says("tv", -1, "");
    says("PowerToggle", 0, 50, 1, "");
    run_verified();
    check(at("frame 1 verified") >= 50 && at("frame 1 verified") < STATE_RULE_ASIDE_MS,
          "the machine knows which way it goes: an on right after it counts");

    begin("an input nobody knows by its command", "-1");
    s = verified(STEP_VERIFY_INPUT, 4000, NONE, 0);
    snprintf(s->command_name, sizeof(s->command_name), "NextSource");
    s->power_dir = 0;
    s->power_dev[0] = '\0';
    s->input_part = 1;
    s->verify_input = sr_input_key("HDMI 2");
    dev_says("tv", 1, "");
    says("NextSource", 0, 50, 1, "HDMI 2");
    run_verified();
    check(at("frame 1 verified") >= STATE_RULE_ASIDE_MS && at("frame 1 verified") < 2500,
          "a value right after it can be the old one: it counts later, and the machine looks again by itself");

    begin("failed, sent again, then seen", "-1");
    verified(STEP_VERIFY_ON, 200, STEP_ON_FAIL_RETRY, ORCH_RETRY_YES);
    dev_says("tv", 0, "");
    says("PowerOn", 1, 20, 0, "");
    says("PowerOn", 2, 60, 1, "");
    run_verified();
    check_sends("send tv/PowerOn | send tv/PowerOn | send tv/Next", "once more");
    check_frames("frame 1 waiting | frame 1 waiting (the device state says off) | frame 1 waiting | frame 1 verified" DONE "0",
                 "its frames");

    begin("it comes on during the pause before the second send", "-1");
    verified(STEP_VERIFY_ON, 200, STEP_ON_FAIL_RETRY, ORCH_RETRY_YES)->skip = ORCH_SKIP_ON;
    dev_says("tv", 0, "");
    says("PowerOn", 1, 20, 0, "");
    says("PowerOn", 1, 350, 1, "");
    run_verified();
    check_sends("send tv/PowerOn | send tv/Next", "it is not sent again");
    check(count("frame 1 skipped (already on)") == 1, "the state leaves it out");

    begin("failed, the user is asked", "-1");
    verified(STEP_VERIFY_ON, 200, STEP_ON_FAIL_ASK, ORCH_RETRY_YES);
    dev_says("tv", 0, "");
    says("PowerOn", 0, 20, 0, "");
    go("A");
    check(wait_for("frame 1 waiting (the device state says off) ask", 2000), "the question says why");
    orch_step_answer("A", 1, ORCH_ANSWER_SKIP);
    wait_for(NULL, 5000);

    begin("failed, the start ends", "-1");
    verified(STEP_VERIFY_ON, 200, STEP_ON_FAIL_ABORT, 0);
    dev_says("tv", 0, "");
    says("PowerOn", 0, 20, 0, "");
    go("A");
    check(wait_for("end Transition failed failed=1", 2000) && wait_for(NULL, 500), "as an acknowledged step");
    check_sends("send tv/PowerOn", "nothing follows");

    static const struct { int verify; int power; const char *input; const char *frame; } looks[] = {
        {STEP_VERIFY_INPUT, 1, "HDMI 2", "frame 1 verified"},
        {STEP_VERIFY_INPUT, -1, "HDMI 2", "frame 1 verified"},
        {STEP_VERIFY_INPUT, 1, "Tuner", "frame 1 failed (the device state says Tuner) error=-1"},
        {STEP_VERIFY_INPUT, 1, "", "frame 1 sent (device state unknown)"},
        {STEP_VERIFY_INPUT, 0, "", "frame 1 failed (the device state says off) error=-1"},
    };
    for (size_t i = 0; i < sizeof(looks) / sizeof(looks[0]); i++) {
        begin("a verified input", "-1");
        s = verified(looks[i].verify, 200, NONE, 0);
        snprintf(s->command_name, sizeof(s->command_name), "HDMI 2");
        s->power_dir = 0;
        s->power_dev[0] = '\0';
        s->verify_input = sr_input_key("HDMI 2");
        dev_says("tv", 1, "");
        says("HDMI 2", 0, 30, looks[i].power, looks[i].input);
        run_verified();
        check(count(looks[i].frame) == 1, looks[i].frame);
        if (!count(looks[i].frame)) dump();
    }
    for (int up = 0; up < 2; up++) {
        begin("a verified link", "-1");
        s = verified(STEP_VERIFY_LINK, up ? 4000 : 200, NONE, 0);
        dev_says_at("tv", -1, "", 1, 1);
        go("A");
        wait_for("frame 1 waiting", 1000);
        if (up) dev_says_at("tv", 1, "", 1, 1);
        wait_for(NULL, 5000);
        check(count(up ? "frame 1 verified" : "frame 1 failed (no Bluetooth link) error=-1") == 1,
              up ? "up: verified" : "down: failed");
    }
    begin("a link that was up before the wake key", "-1");
    verified(STEP_VERIFY_LINK, 4000, NONE, 0);
    dev_says_at("tv", 1, "", 1, 1);
    run_verified();
    check_frames("frame 1 verified" DONE "0", "a link is live: verified at once");
    for (int k = 0; k < 2; k++) {
        begin(k ? "a link that comes up after a toggle: on" : "a link that comes up after a toggle: link_up", "-1");
        s = verified(k ? STEP_VERIFY_ON : STEP_VERIFY_LINK, 4000, NONE, 0);
        snprintf(s->command_name, sizeof(s->command_name), "PowerToggle");
        s->power_toggle = 1;
        dev_says_at("tv", -1, "", 1, 1);
        go("A");
        wait_for("frame 1 waiting", 1000);
        dev_says_at("tv", 1, "", 1, 1);
        wait_for(NULL, 5000);
        check(at("frame 1 verified") >= 0 && at("frame 1 verified") < STATE_RULE_ASIDE_MS, "it was down before: verified at once");
    }
    begin("a link that is still up from before a power off", "-1");
    verified(STEP_VERIFY_LINK, 4000, NONE, 0);
    snprintf(s_plans[0].main[0].command_name, sizeof(s_plans[0].main[0].command_name), "Wake");
    s_plans[0].main[0].power_dev[0] = '\0';
    dev_says_at("tv", 1, "", 1, 1);
    device_state_command("tv", NULL, SR_CMD_OFF, 0, 0);
    run_verified();
    check_frames("frame 1 verified" DONE "0", "link_up reads the link itself");

    begin("the delay of a verified step", "-1");
    verified(STEP_VERIFY_ON, 4000, NONE, 0)->delay_ms = 400;
    dev_says("tv", 0, "");
    says("PowerOn", 0, 20, 1, "");
    run_verified();
    check(soon("frame 1 verified", 350) && at("send tv/Next") >= 400, "still runs, from the end of the send");

    /* a request ends the wait */
    for (int cancel = 0; cancel < 2; cancel++) {
        begin(cancel ? "a cancel while a step waits for the state" : "a power off while a step waits for the state", "-1");
        verified(STEP_VERIFY_ON, 4000, NONE, 0);
        cmd(plan("-1", "-1"), "tv", "PowerOff", NONE, NONE, 0);
        dev_says("tv", 0, "");
        go("A");
        wait_for("frame 1 waiting", 1000);
        uint64_t t = get_now_ms();
        if (cancel) {
            orch_cancel();
            check(at_rest(), "it ends at once");
        } else {
            go("-1");
            check(wait_for("send tv/PowerOff", 2000) && get_now_ms() - t < 1500, "it takes over at once");
        }
        wait_for(NULL, 5000);
        check(count("verdict -") == 1, "the command's event goes out as its transport says");
        check(count("send tv/Next") == 0, "nothing of the start follows");
    }

    begin("a verified tail step", "-1");
    plan_t *p = plan("-1", "A");
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    s = tail_step(p, 4, 0, "tv", "PowerOn", 20);
    s->complete = STEP_COMPLETE_VERIFIED;
    s->verify = STEP_VERIFY_ON;
    s->verify_ms = 4000;
    tail_step(p, 4, 20, "tv", "After", 20);
    dev_says("tv", 0, "");
    says("PowerOn", 0, 200, 1, "");
    go("A");
    wait_for(NULL, 5000);
    check(at("send tv/After") >= 200 && at("send tv/After") < 1500, "the next one of its tail waits for the state");
    check_frames("frame 2/tail waiting | end Transition completed failed=0 | frame 2/tail verified | frame 3/tail sent",
                 "its frames");

    begin("a switch while a tail step waits for the state", "-1");
    p = plan("-1", "A");
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    s = tail_step(p, 4, 0, "tv", "PowerOn", 20);
    s->complete = STEP_COMPLETE_VERIFIED;
    s->verify = STEP_VERIFY_ON;
    s->verify_ms = 4000;
    cmd(plan("A", "-1"), "tv", "PowerOff", NONE, NONE, 0);
    dev_says("tv", 0, "");
    go("A");
    wait_for("frame 2/tail waiting", 1000);
    go("-1");
    wait_for(NULL, 5000);
    check(count("verdict -") == 1, "the command's event goes out as its transport says");

    orch_device_power_info_t info;
    for (int queued = 0; queued < 2; queued++) {
        begin(queued ? "a switch while a device-power job waits for the state" : "a device-power job whose command is verified", "-1");
        s_job_complete = STEP_COMPLETE_VERIFIED;
        dev_says("tv", 0, "");
        if (!queued) says("PowerOn", 0, 150, 1, "");
        cmd(plan("-1", "A"), "tv", "Next", NONE, NONE, 0);
        check(orch_power_device("tv", 1, 0, &info, NULL) == 0, "it starts");
        wait_for("frame 1 waiting", 1000);
        if (queued) {
            orch_switch_activity("A", 0, NULL, 0);
            check(wait_for("send tv/Next", 1500), "the switch does not wait for it");
        }
        wait_for(NULL, 5000);
        check(count(queued ? "verdict -" : "verdict verified") == 1, queued ? "the event says what the transport says" : "verified");
        s_job_complete = 0;
    }
}

/* What a stored step says, also one that a save would have refused */
static void test_loaded(void) {
    static const struct { const char *json; int verify; uint32_t ms; } steps[] = {
        {"{\"complete\":\"verified\",\"verify\":{\"condition\":\"on\"}}", STEP_VERIFY_ON, 15000},
        {"{\"complete\":\"verified\",\"verify\":{\"condition\":\"on\",\"timeout_ms\":2500}}", STEP_VERIFY_ON, 2500},
        {"{\"complete\":\"verified\",\"verify\":{\"condition\":\"on\",\"timeout_ms\":5}}", STEP_VERIFY_ON, 1000},
        {"{\"complete\":\"verified\",\"verify\":{\"condition\":\"on\",\"timeout_ms\":-1}}", STEP_VERIFY_ON, 1000},
        {"{\"complete\":\"verified\",\"verify\":{\"condition\":\"link_up\",\"timeout_ms\":1e12}}", STEP_VERIFY_LINK, 120000},
        {"{\"complete\":\"acked\",\"verify\":{\"condition\":\"on\"}}", STEP_VERIFY_NONE, 0},
    };
    printf("[-] the time limit of a stored verified step\n");
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        cJSON *st = cJSON_Parse(steps[i].json);
        uint32_t input, ms;
        int v = step_verify_load(st, &input, &ms);
        check(v == steps[i].verify && ms == steps[i].ms, steps[i].json);
        cJSON_Delete(st);
    }
}

/* The skip table of the design, 5.3, with each state */
static void test_state_leaves_out(void) {
    static const struct { const char *cmd; int skip; int power; const char *input; const char *skipped; } rows[] = {
        {"PowerOn", ORCH_SKIP_ON, 1, "", "already on"},
        {"PowerOn", ORCH_SKIP_ON, 0, "", NULL},
        {"PowerOn", ORCH_SKIP_ON, -1, "", NULL},
        {"PowerOff", ORCH_SKIP_NEVER, 0, "", NULL},
        {"PowerToggle", ORCH_SKIP_ON, 1, "", "already on"},
        {"PowerToggle", ORCH_SKIP_ON, 0, "", NULL},
        {"PowerToggle", ORCH_SKIP_TOGGLE_OFF, 0, "", "already off"},
        {"PowerToggle", ORCH_SKIP_TOGGLE_OFF, 1, "", NULL},
        {"PowerToggle", ORCH_SKIP_TOGGLE_OFF, -1, "", NULL},
        {"Hdmi2", ORCH_SKIP_INPUT, 1, "Hdmi2", "already on Hdmi2"},
        {"Hdmi2", ORCH_SKIP_INPUT, 1, "Hdmi1", NULL},
        {"Hdmi2", ORCH_SKIP_INPUT, 1, "", NULL},
        {"Hdmi2", ORCH_SKIP_INPUT, -1, "Hdmi2", NULL}, /* nobody knows that it is on */
        {"Mute", ORCH_SKIP_NO, 1, "", NULL},
    };
    begin("the device state leaves steps out", "-1");
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        begin(rows[i].cmd, "-1");
        orch_step_t *s = two_steps(NONE, NONE, 0);
        snprintf(s->command_name, sizeof(s->command_name), "%s", rows[i].cmd);
        s->skip = (uint8_t)rows[i].skip;
        s->input_key = sr_input_key("Hdmi2");
        dev_says("tv", rows[i].power, rows[i].input);
        go("A");
        wait_for(NULL, 5000);
        char want[96], sent[96];
        snprintf(sent, sizeof(sent), "send tv/%s", rows[i].cmd);
        snprintf(want, sizeof(want), "skipped tv/%s: %s", rows[i].cmd, rows[i].skipped ? rows[i].skipped : "");
        int ok = rows[i].skipped ? count(want) == 1 && count(sent) == 0 : count("skipped *") == 0 && count(sent) == 1;
        check(ok && count("send tv/Next") == 1, rows[i].skipped ? want : sent);
        if (!ok) dump();
    }

    begin("the delays after it go with it", "-1");
    plan_t *p = plan("-1", "A");
    cmd(p, "tv", "PowerOn", ACKED, STEP_ON_FAIL_ABORT, 0)->skip = ORCH_SKIP_ON;
    p->main[0].delay_ms = 700;
    main_step(p, STEP_ACT_DELAY, NULL, NULL, 700);
    main_step(p, STEP_ACT_DELAY, NULL, NULL, 700);
    cmd(p, "tv", "Next", NONE, NONE, 0)->delay_ms = 300;
    main_step(p, STEP_ACT_DELAY, NULL, NULL, 200);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    dev_says("tv", 1, "");
    go("A");
    wait_for(NULL, 5000);
    check(soon("send tv/Next", 500), "and its own: the next command goes out at once");
    check(at("end Transition completed failed=0") >= 500, "a delay after a step that was sent stays");
    check_frames("frame 1 skipped (already on) | frame 4 sent | frame 5 - | end Transition completed failed=0",
                 "one frame, the delays have none, the numbers stay");

    begin("a macro sent inline", "-1");
    p = plan("-1", "A");
    for (int i = 0; i < 2; i++) {
        orch_step_t *s = cmd(p, "tv", i ? "Ok" : "PowerOn", NONE, NONE, 0);
        s->macro_group = 7;
        if (!i) s->skip = ORCH_SKIP_ON;
    }
    cmd(p, "tv", "Next", NONE, NONE, 0);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    dev_says("tv", 1, "");
    go("A");
    wait_for(NULL, 5000);
    check_sends("send tv/Next", "is left out as a whole");

    begin("the warm-up", "-1");
    p = plan("-1", "A");
    orch_step_t *a = cmd(p, "tv", "PowerOn", NONE, NONE, 0), *b = cmd(p, "amp", "PowerOn", NONE, NONE, 0);
    a->skip = b->skip = ORCH_SKIP_ON;
    a->warm_ms = 900;
    b->warm_ms = 300;
    powers(a, ORCH_DIR_ON);
    powers(b, ORCH_DIR_ON);
    main_step(p, STEP_ACT_DELAY, NULL, NULL, 900)->warmup = 1;
    cmd(p, "tv", "Next", NONE, NONE, 0);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    plan_t two = *p;
    dev_says("tv", 1, "");
    go("A");
    wait_for(NULL, 5000);
    check(at("send tv/Next") >= 300 && soon("send tv/Next", 850), "is that of the devices that were off");
    begin("nobody warms up", "-1");
    *plan("-1", "A") = two;
    dev_says("tv", 1, "");
    dev_says("amp", 1, "");
    go("A");
    wait_for(NULL, 5000);
    check(soon("send tv/Next", 250), "no wait when every device was on");

    begin("the state is read at the send", "-1");
    p = plan("-1", "A");
    cmd(p, "amp", "Long", NONE, NONE, 0)->delay_ms = 300;
    cmd(p, "tv", "PowerOn", NONE, NONE, 0)->skip = ORCH_SKIP_ON;
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    dev_says("tv", 0, "");
    says("Long", 0, 100, 1, "");
    go("A");
    wait_for(NULL, 5000);
    check_sends("send amp/Long", "somebody switched the TV on meanwhile");

    begin("a device used twice", "-1");
    p = plan("-1", "A");
    cmd(p, "tv", "PowerOff", NONE, NONE, 0);
    cmd(p, "tv", "PowerOn", NONE, NONE, 0)->skip = ORCH_SKIP_ON;
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    dev_says("tv", 1, "");
    says("PowerOff", 0, 5, 1, "");
    go("A");
    wait_for(NULL, 5000);
    check_sends("send tv/PowerOff | send tv/PowerOn", "the on from before the power off, and its echo, leave nothing out");

    begin("a verified step that the state shows already", "-1");
    verified(STEP_VERIFY_ON, 4000, NONE, 0)->skip = ORCH_SKIP_ON;
    dev_says("tv", 1, "");
    go("A");
    wait_for(NULL, 5000);
    check_frames("frame 1 skipped (already on)" DONE "0", "is left out");
    begin("one whose condition is another", "-1");
    orch_step_t *s = verified(STEP_VERIFY_INPUT, 200, NONE, 0);
    s->skip = ORCH_SKIP_ON;
    s->verify_input = sr_input_key("HDMI 2");
    dev_says("tv", 1, "Tuner");
    go("A");
    wait_for(NULL, 5000);
    check(count("send tv/PowerOn") == 1 && count("skipped *") == 0, "goes out, though the device is on");

    begin("a tail", "A");
    p = plan("A", "B");
    main_step(p, STEP_ACT_STOP_SWITCHED, NULL, NULL, 0);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    s = tail_step(p, 1, 0, "tv", "PowerToggle", 20);
    s->skip = ORCH_SKIP_TOGGLE_OFF;
    tail_step(p, 1, 900, "tv", "After", 20);
    tail_step(p, 1, 1100, "tv", "Last", 20);
    dev_says("tv", 0, "");
    go("B");
    wait_for(NULL, 5000);
    check_sends("send tv/After | send tv/Last", "the step is left out");
    check(soon("send tv/After", 500) && at("send tv/Last") - at("send tv/After") >= 195, "the next one is due, the gaps after it stay");
    check(count("frame 3/tail skipped (already off)") == 1, "its frame");

    begin("a request that waits", "-1");
    p = plan("-1", "A");
    cmd(p, "amp", "SlowSend", NONE, NONE, 0);
    cmd(p, "tv", "PowerOn", NONE, NONE, 0)->skip = ORCH_SKIP_ON;
    cmd(p, "tv", "Next", NONE, NONE, 0);
    main_step(p, STEP_ACT_SWITCHED, NULL, NULL, 0);
    cmd(plan("-1", "-1"), "tv", "PowerOff", NONE, NONE, 0);
    on("SlowSend", 0, 0, -1, "sent", NULL);
    dev_says("tv", 1, "");
    go("A");
    wait_for("send amp/SlowSend", 1000);
    orch_switch_activity("-1", 0, NULL, 0);
    wait_for(NULL, 5000);
    check_sends("send amp/SlowSend | send tv/PowerOff", "everything off always sends");
}

int main(void) {
    pthread_t watch;
    if (pthread_create(&watch, NULL, still_watch, NULL) == 0) pthread_detach(watch);
    s_real_clock = 1;
    sandbox_make();
    if (!s_acts) s_acts = cJSON_Parse("[{\"id\":\"A\"},{\"id\":\"B\"}]");
    orch_set_progress_callback(on_progress, NULL);
    orch_init();
    pthread_t t;
    if (orch_thread_start(NULL) != 0 || pthread_create(&t, NULL, transport, NULL) != 0) return 1;
    test_wait_ack();
    test_not_waited();
    test_retry();
    test_ask();
    test_left_out();
    test_answer_during_send();
    test_abort();
    test_replaced();
    test_requests();
    test_tail();
    test_job();
    test_loaded();
    test_verified();
    test_state_leaves_out();
    check_rest();
    orch_thread_stop();
    pthread_mutex_lock(&s_tr_lock);
    s_stop = 1;
    pthread_mutex_unlock(&s_tr_lock);
    pthread_join(t, NULL);
    check(sandbox_remove(), "every file the orchestrator wrote was in the test's own folder, under a known name");
    cJSON_Delete(s_acts);
    printf("%s\n", g_fails ? "FAILED" : "PASS");
    return g_fails ? 1 : 0;
}
