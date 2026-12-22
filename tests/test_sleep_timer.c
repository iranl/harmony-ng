/*
 * Unit test of the activity sleep timer (payload/source/sleep_timer.c, issue #338):
 * the minutes range, no timer without a running activity, the state and its events (started,
 * warning once, expired, cancelled, activity_changed), the power off at expiry, a new start
 * replacing the deadline, the cancel when the activity stops or another one starts, and the
 * state file hub_rf reads for the remotes.
 * The orchestrator is stubbed and the clock is the test's.
 *
 * Build: gcc -Wall -Wextra -O2 -Ipayload/source tests/test_sleep_timer.c \
 *            payload/source/sleep_timer.c payload/source/hub_events.c payload/source/cJSON.c \
 *            -lpthread -lm
 */
#include "sleep_timer.h"
#include "orchestrator.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int g_failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        g_failures++; \
        printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
    } \
} while (0)

/* ── Orchestrator stub ── */
static char g_act[32] = "-1";
static char g_target[32] = "";   /* "" when no transition runs */
static char g_queued[32] = "";
static orch_state_t g_state = ORCH_STATE_IDLE;
static int g_poweroffs;

void orch_get_status(orch_status_t *st) {
    memset(st, 0, sizeof(*st));
    snprintf(st->activity, sizeof(st->activity), "%s", g_act);
    st->busy = g_target[0] != '\0';
    snprintf(st->target, sizeof(st->target), "%s", st->busy ? g_target : g_act);
    snprintf(st->queued, sizeof(st->queued), "%s", g_queued);
    st->state = g_state;
}

/* The orchestrator as a switch leaves it: the current activity (named until the Switched step),
 * the target of the running transition ("" when none) */
static void orch_set(const char *act, const char *target) {
    snprintf(g_act, sizeof(g_act), "%s", act);
    snprintf(g_target, sizeof(g_target), "%s", target);
    g_state = target[0] ? (strcmp(target, "-1") == 0 ? ORCH_STATE_STOPPING : ORCH_STATE_STARTING)
                        : (strcmp(act, "-1") == 0 ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
}

static int g_switch_at_poweroff; /* a switch to activity "9" begins just before the power off */
static int g_poweroffs_refused;

int orch_power_off_if_in(const char *act_id) {
    if (g_switch_at_poweroff) orch_set(g_act, "9");
    const char *where = g_target[0] ? g_target : g_act;
    if (strcmp(where, act_id) != 0 || (g_queued[0] && strcmp(g_queued, act_id) != 0)) {
        g_poweroffs_refused++;
        return -3;
    }
    g_poweroffs++;
    return 0;
}

/* ── Clock ── */
static uint64_t g_now = 1000000;
static uint64_t test_clock(void) { return g_now; }

/* ── Events: the reasons of the sleep_timer events, in order ── */
static char g_reasons[32][24];
static int g_nreasons;

static void sink(const hub_event_t *ev, void *user) {
    (void)user;
    if (ev->type != HUB_EV_SLEEP_TIMER) return;
    const cJSON *jr = cJSON_GetObjectItemCaseSensitive(ev->payload, "reason");
    if (g_nreasons < 32) snprintf(g_reasons[g_nreasons++], sizeof(g_reasons[0]), "%s", cJSON_IsString(jr) ? jr->valuestring : "?");
}

static void dispatch(void) {
    hub_events_dispatch();
}

static void reset(void) {
    sleep_timer_reset();
    dispatch();
    g_nreasons = 0;
    g_poweroffs = 0;
    g_poweroffs_refused = 0;
    g_switch_at_poweroff = 0;
    g_queued[0] = '\0';
    orch_set("1", "");
}

/* An activity_state event as the orchestrator emits it: the orchestrator is set first, the
 * event names its current activity */
static void activity_event(const char *act, const char *target) {
    orch_set(act, target);
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "activity", act);
    hub_events_emit(HUB_EV_ACTIVITY_STATE, p);
    dispatch();
}

static int active(void) {
    cJSON *st = sleep_timer_status();
    int a = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(st, "active"));
    cJSON_Delete(st);
    return a;
}

static double remaining(void) {
    cJSON *st = sleep_timer_status();
    const cJSON *r = cJSON_GetObjectItemCaseSensitive(st, "remainingS");
    double v = cJSON_IsNumber(r) ? r->valuedouble : -1;
    cJSON_Delete(st);
    return v;
}

static int start(int minutes) {
    cJSON *resp = NULL;
    int code = sleep_timer_start(minutes, &resp);
    cJSON_Delete(resp);
    dispatch();
    return code;
}

int main(void) {
    hub_events_init();
    hub_events_subscribe(sleep_timer_event_sink, NULL);
    hub_events_subscribe(sink, NULL);
    sleep_timer_set_clock(test_clock);
    char state_file[64];
    snprintf(state_file, sizeof(state_file), "/tmp/test_sleep_timer_state.%d", (int)getpid());
    unlink(state_file);
    sleep_timer_set_state_file(state_file);

    printf("[-] Sleep timer\n");

    /* Minutes outside 1..240 */
    reset();
    CHECK(start(0) == 400, "0 minutes is refused");
    CHECK(start(241) == 400, "241 minutes is refused");
    CHECK(start(-5) == 400, "negative minutes are refused");
    CHECK(!active() && g_nreasons == 0, "a refused start leaves no timer and no event");

    /* No running activity, or one being stopped */
    reset();
    orch_set("-1", "");
    CHECK(start(30) == 409, "no timer while off");
    orch_set("1", "-1");
    CHECK(start(30) == 409, "no timer while the activity is being stopped");
    CHECK(!active(), "no timer after the refusals");

    /* Start: the state and its event */
    reset();
    cJSON *resp = NULL;
    CHECK(sleep_timer_start(30, &resp) == 200, "30 minutes start");
    CHECK(resp && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(resp, "active")), "the answer is the active state");
    const cJSON *ja = resp ? cJSON_GetObjectItemCaseSensitive(resp, "activity") : NULL;
    CHECK(cJSON_IsString(ja) && strcmp(ja->valuestring, "1") == 0, "it belongs to the running activity");
    const cJSON *jm = resp ? cJSON_GetObjectItemCaseSensitive(resp, "minutes") : NULL;
    CHECK(cJSON_IsNumber(jm) && jm->valueint == 30, "minutes in the state");
    CHECK(cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(resp, "endsAt")), "endsAt in the state");
    cJSON_Delete(resp);
    dispatch();
    CHECK(g_nreasons == 1 && strcmp(g_reasons[0], "started") == 0, "a started event");
    CHECK(remaining() == 1800, "1800 s left at the start (got %.0f)", remaining());
    {
        FILE *sf = fopen(state_file, "r");
        long long ends = 0;
        char act[32] = "";
        int n = sf ? fscanf(sf, "%lld %31s", &ends, act) : 0;
        if (sf) fclose(sf);
        long long want = (long long)((g_now + 1800 * 1000ULL + 999) / 1000);
        CHECK(n == 2 && strcmp(act, "1") == 0 && ends == want,
              "the state file holds the monotonic end and the activity, not a wall-clock time (%d fields, %lld, %s)", n, ends, act);
    }

    /* A remote's stale screen: the activity it showed is not where the Hub is */
    resp = NULL;
    CHECK(sleep_timer_start_for(60, "7", &resp) == 409, "a pick for activity 7 while the Hub runs 1: refused");
    const cJSON *je = resp ? cJSON_GetObjectItemCaseSensitive(resp, "error") : NULL;
    CHECK(cJSON_IsString(je) && strcmp(je->valuestring, SLEEP_TIMER_ERR_OTHER_ACTIVITY) == 0, "with the activity-changed error");
    cJSON_Delete(resp);
    CHECK(remaining() == 1800, "the running timer is left as it was");
    CHECK(sleep_timer_start_for(30, "1", NULL) == 200, "a pick for the running activity is taken");
    dispatch();
    g_nreasons = 1; /* its "started" (same deadline) stands for the one above */

    /* Warning once, 60 s before the end; then the power off at expiry */
    g_now += 28 * 60000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_nreasons == 1, "no warning 2 minutes before the end");
    g_now += 61000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_nreasons == 2 && strcmp(g_reasons[1], "warning") == 0, "a warning 59 s before the end");
    sleep_timer_tick(); dispatch();
    CHECK(g_nreasons == 2, "the warning comes once");
    CHECK(g_poweroffs == 0 && active(), "still running before the end");
    g_now += 59000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_poweroffs == 1, "the activity is powered off at the end");
    CHECK(!active(), "the timer is off after it ran out");
    CHECK(g_nreasons == 3 && strcmp(g_reasons[2], "expired") == 0, "an expired event");
    CHECK(access(state_file, F_OK) != 0, "no state file once the timer ran out");
    /* the power off's own activity_state events find no timer */
    activity_event("1", "-1");
    CHECK(g_nreasons == 3, "no cancel event after the expiry");
    sleep_timer_tick(); dispatch();
    CHECK(g_poweroffs == 1, "powered off once");

    /* A 1 minute timer has no warning */
    reset();
    CHECK(start(1) == 200, "1 minute starts");
    sleep_timer_tick(); dispatch();
    CHECK(g_nreasons == 1, "no warning for a 1 minute timer");
    g_now += 60000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_poweroffs == 1 && g_nreasons == 2 && strcmp(g_reasons[1], "expired") == 0, "it runs out after 1 minute");

    /* A new start replaces the deadline */
    reset();
    CHECK(start(60) == 200, "60 minutes start");
    g_now += 50 * 60000ULL;
    CHECK(start(30) == 200, "30 minutes replace it");
    CHECK(remaining() == 1800, "1800 s left after the replace (got %.0f)", remaining());
    g_now += 20 * 60000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_poweroffs == 0 && active(), "the first deadline is gone");

    /* Cancel */
    reset();
    CHECK(sleep_timer_cancel() == 0, "nothing to cancel");
    CHECK(start(45) == 200, "45 minutes start");
    CHECK(sleep_timer_cancel() == 1, "a running timer is cancelled");
    dispatch();
    CHECK(!active() && g_nreasons == 2 && strcmp(g_reasons[1], "cancelled") == 0, "a cancelled event");
    CHECK(access(state_file, F_OK) != 0, "no state file after a cancel");
    g_now += 46 * 60000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_poweroffs == 0, "a cancelled timer powers off nothing");

    /* The activity changes */
    reset();
    CHECK(start(30) == 200, "30 minutes start");
    activity_event("1", "");
    CHECK(active(), "an event of the same running activity keeps it");
    activity_event("1", "1");
    CHECK(active(), "a Help re-send of the same activity keeps it");
    activity_event("1", "2");
    CHECK(!active(), "a switch to another activity ends it as soon as it begins");
    CHECK(g_nreasons == 2 && strcmp(g_reasons[1], "activity_changed") == 0, "an activity_changed event");

    reset();
    CHECK(start(30) == 200, "30 minutes start");
    activity_event("1", "-1");
    CHECK(!active(), "its activity being stopped ends it");

    reset();
    CHECK(start(30) == 200, "30 minutes start");
    activity_event("-1", "");
    CHECK(!active(), "off ends it");
    g_now += 31 * 60000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_poweroffs == 0, "nothing is powered off after the change");

    /* It runs out while the Hub switches to another activity, before the event is handled:
     * no power off (it would be queued behind the switch and stop the new activity) */
    reset();
    CHECK(start(30) == 200, "30 minutes start");
    orch_set("1", "2");
    g_now += 30 * 60000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_poweroffs == 0, "no power off while the Hub leaves the activity");
    CHECK(!active() && g_nreasons == 2 && strcmp(g_reasons[1], "activity_changed") == 0, "ended as activity_changed");

    /* It runs out with another activity queued behind a Help re-send: no power off either */
    reset();
    CHECK(start(30) == 200, "30 minutes start");
    orch_set("1", "1");
    snprintf(g_queued, sizeof(g_queued), "3");
    g_now += 30 * 60000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_poweroffs == 0 && !active(), "no power off with another activity queued");

    /* It runs out during a Help re-send of its own activity: the power off goes */
    reset();
    CHECK(start(30) == 200, "30 minutes start");
    orch_set("1", "1");
    g_now += 30 * 60000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_poweroffs == 1, "a Help re-send does not stop the power off");

    /* A switch that begins between the timer's check and the power off: the orchestrator's
     * own check, in the same step as the power off, refuses it */
    reset();
    CHECK(start(30) == 200, "30 minutes start");
    g_switch_at_poweroff = 1;
    g_now += 30 * 60000ULL;
    sleep_timer_tick(); dispatch();
    CHECK(g_poweroffs == 0 && g_poweroffs_refused == 1, "no power off queued behind a switch begun at that moment");
    CHECK(!active(), "the timer is off");

    /* Started during a switch: it belongs to the activity being started */
    reset();
    orch_set("1", "3");
    resp = NULL;
    CHECK(sleep_timer_start(30, &resp) == 200, "a start during a switch is taken");
    ja = resp ? cJSON_GetObjectItemCaseSensitive(resp, "activity") : NULL;
    CHECK(cJSON_IsString(ja) && strcmp(ja->valuestring, "3") == 0, "for the activity being started");
    cJSON_Delete(resp);
    activity_event("1", "3");
    activity_event("3", "3");
    activity_event("3", "");
    CHECK(active(), "the switch ending in that activity keeps it");

    /* State while none runs */
    reset();
    cJSON *st = sleep_timer_status();
    CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(st, "active")), "inactive");
    CHECK(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(st, "remainingS")), "remainingS null while none runs");
    CHECK(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(st, "activity")), "activity null while none runs");
    cJSON_Delete(st);

    /* sleep_timer_request(): the request of POST /api/sleep-timer and of the sleep_timer action */
    reset();
    struct { const char *body; int code; const char *error; } reqs[] = {
        { "{}", 400, SLEEP_TIMER_ERR_MINUTES },                         /* no minutes */
        { "{\"minutes\": null}", 400, SLEEP_TIMER_ERR_MINUTES },
        { "{\"minutes\": -1}", 400, SLEEP_TIMER_ERR_MINUTES },
        { "{\"minutes\": 1.5}", 400, SLEEP_TIMER_ERR_MINUTES },
        { "{\"minutes\": \"abc\"}", 400, SLEEP_TIMER_ERR_MINUTES },
        { "{\"minutes\": \"\"}", 400, SLEEP_TIMER_ERR_MINUTES },
        { "{\"minutes\": \"-1\"}", 400, SLEEP_TIMER_ERR_MINUTES },
        { "{\"minutes\": 241}", 400, SLEEP_TIMER_ERR_RANGE },          /* a whole number, out of range */
        { "{\"minutes\": 30, \"activity\": 1}", 400, SLEEP_TIMER_ERR_ACTIVITY }, /* not a string */
        { "{\"minutes\": 30, \"activity\": null}", 400, SLEEP_TIMER_ERR_ACTIVITY },
        { "{\"minutes\": 0, \"activity\": 1}", 400, SLEEP_TIMER_ERR_ACTIVITY },  /* also on a cancel */
        { "{\"minutes\": \"30\"}", 200, NULL },       /* text holding a whole number */
        { "{\"minutes\": 45, \"activity\": \"1\"}", 200, NULL },
        { "{\"minutes\": 45, \"activity\": \"2\"}", 409, SLEEP_TIMER_ERR_OTHER_ACTIVITY },
    };
    for (size_t i = 0; i < sizeof(reqs) / sizeof(reqs[0]); i++) {
        cJSON *rq = cJSON_Parse(reqs[i].body);
        resp = NULL;
        int code = sleep_timer_request(rq, &resp);
        CHECK(code == reqs[i].code, "request %s: %d, expected %d", reqs[i].body, code, reqs[i].code);
        if (code == 200) {
            CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(resp, "active")), "request %s: the state, active", reqs[i].body);
        } else {
            const cJSON *je = cJSON_GetObjectItemCaseSensitive(resp, "error");
            CHECK(cJSON_IsString(je) && strcmp(je->valuestring, reqs[i].error) == 0, "request %s: the error \"%s\", got \"%s\"",
                  reqs[i].body, reqs[i].error, cJSON_IsString(je) ? je->valuestring : "(none)");
        }
        cJSON_Delete(resp);
        cJSON_Delete(rq);
    }
    resp = NULL;
    CHECK(sleep_timer_request(NULL, &resp) == 400, "no request object: 400");
    {
        const cJSON *je = resp ? cJSON_GetObjectItemCaseSensitive(resp, "error") : NULL;
        CHECK(cJSON_IsString(je) && strcmp(je->valuestring, SLEEP_TIMER_ERR_MINUTES) == 0, "no request object: the minutes error");
    }
    cJSON_Delete(resp);
    CHECK(active() && remaining() == 45 * 60, "the last start that was taken runs: 45 minutes");
    {
        cJSON *rq = cJSON_Parse("{\"minutes\": 0, \"activity\": \"2\"}");
        resp = NULL;
        CHECK(sleep_timer_request(rq, &resp) == 200, "minutes 0 cancels, whatever the activity");
        CHECK(resp && cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(resp, "active")), "the answer is the state, inactive");
        cJSON_Delete(resp);
        cJSON_Delete(rq);
    }
    CHECK(!active(), "the timer is off");
    orch_set("-1", "");
    {
        cJSON *rq = cJSON_Parse("{\"minutes\": 30}");
        resp = NULL;
        CHECK(sleep_timer_request(rq, &resp) == 409, "a start with no activity running: 409");
        cJSON_Delete(resp);
        cJSON_Delete(rq);
    }

    if (g_failures) {
        printf("[-] %d sleep timer check(s) failed\n", g_failures);
        return 1;
    }
    printf("All sleep timer checks passed\n");
    return 0;
}
