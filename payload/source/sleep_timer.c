#include "sleep_timer.h"
#include "orchestrator.h"
#include "atomic_file.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_active = 0;
static int g_warned = 0;
static int g_minutes = 0;
static char g_activity[32] = "";
static uint64_t g_deadline_ms = 0;

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static uint64_t (*g_now_ms)(void) = monotonic_ms;
static const char *g_state_file = SLEEP_TIMER_STATE_FILE;

void sleep_timer_set_state_file(const char *path) {
    g_state_file = path;
}

void sleep_timer_set_clock(uint64_t (*now_ms)(void)) {
    g_now_ms = now_ms ? now_ms : monotonic_ms;
}

void sleep_timer_reset(void) {
    pthread_mutex_lock(&g_lock);
    g_active = g_warned = g_minutes = 0;
    g_activity[0] = '\0';
    g_deadline_ms = 0;
    pthread_mutex_unlock(&g_lock);
}

/* The state object; g_lock held */
static cJSON *state_locked(void) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddBoolToObject(o, "active", g_active);
    if (g_active) {
        uint64_t now = g_now_ms();
        long remaining = g_deadline_ms > now ? (long)((g_deadline_ms - now + 999) / 1000) : 0;
        cJSON_AddStringToObject(o, "activity", g_activity);
        cJSON_AddNumberToObject(o, "minutes", g_minutes);
        cJSON_AddNumberToObject(o, "endsAt", (double)(time(NULL) + remaining));
        cJSON_AddNumberToObject(o, "remainingS", remaining);
    } else {
        cJSON_AddNullToObject(o, "activity");
        cJSON_AddNullToObject(o, "minutes");
        cJSON_AddNullToObject(o, "endsAt");
        cJSON_AddNullToObject(o, "remainingS");
    }
    return o;
}

/* The state for hub_rf, which tells the remotes (their status bar icon): "<end> <activity>"
 * while a timer runs, no file while none does; the end is the monotonic deadline in seconds,
 * so a wall-clock step between this write and hub_rf's read does not move it; g_lock held */
static void write_state_file_locked(void) {
    if (!g_state_file) return;
    if (!g_active) {
        unlink(g_state_file);
        return;
    }
    char line[64];
    snprintf(line, sizeof(line), "%llu %s\n", (unsigned long long)((g_deadline_ms + 999) / 1000), g_activity);
    if (atomic_file_write_str(g_state_file, line) != 0) {
        fprintf(stderr, "[-] Sleep timer: could not write %s\n", g_state_file);
    }
}

/* Emits the state with its reason; g_lock held */
static void emit_locked(const char *reason) {
    write_state_file_locked();
    cJSON *o = state_locked();
    if (!o) return;
    cJSON_AddStringToObject(o, "reason", reason);
    hub_events_emit(HUB_EV_SLEEP_TIMER, o);
}

static cJSON *error_obj(const char *text) {
    cJSON *o = cJSON_CreateObject();
    if (o) cJSON_AddStringToObject(o, "error", text);
    return o;
}

/* The activity the Hub is in or going to: during a switch the orchestrator still names the
 * activity it leaves until the Switched step, so the target counts, not the current one. A
 * Help re-send targets the running activity; a power off targets "-1". */
static void where_going(orch_status_t *st, char *out, size_t len) {
    memset(st, 0, sizeof(*st));
    orch_get_status(st);
    snprintf(out, len, "%s", st->busy && st->target[0] ? st->target : st->activity);
}

int sleep_timer_start(int minutes, cJSON **resp) {
    return sleep_timer_start_for(minutes, NULL, resp);
}

int sleep_timer_start_for(int minutes, const char *activity, cJSON **resp) {
    if (resp) *resp = NULL;
    if (minutes < SLEEP_TIMER_MIN_MINUTES || minutes > SLEEP_TIMER_MAX_MINUTES) {
        if (resp) *resp = error_obj(SLEEP_TIMER_ERR_RANGE);
        return 400;
    }
    orch_status_t st;
    char where[32];
    where_going(&st, where, sizeof(where));
    if (!where[0] || strcmp(where, ORCH_POWEROFF_ID) == 0) {
        if (resp) *resp = error_obj("no activity running");
        return 409;
    }
    if (activity && activity[0] && strcmp(activity, where) != 0) {
        if (resp) *resp = error_obj(SLEEP_TIMER_ERR_OTHER_ACTIVITY);
        printf("[-] Sleep timer: asked for activity %s, the Hub is in %s\n", activity, where);
        return 409;
    }
    pthread_mutex_lock(&g_lock);
    g_active = 1;
    g_warned = 0;
    g_minutes = minutes;
    snprintf(g_activity, sizeof(g_activity), "%s", where);
    g_deadline_ms = g_now_ms() + (uint64_t)minutes * 60000ULL;
    emit_locked("started");
    if (resp) *resp = state_locked();
    pthread_mutex_unlock(&g_lock);
    printf("[*] Sleep timer: %d min for activity %s\n", minutes, where);
    return 200;
}

int sleep_timer_request(const cJSON *req, cJSON **resp) {
    if (resp) *resp = NULL;
    const cJSON *jm = cJSON_IsObject(req) ? cJSON_GetObjectItemCaseSensitive(req, "minutes") : NULL;
    const cJSON *ja = cJSON_IsObject(req) ? cJSON_GetObjectItemCaseSensitive(req, "activity") : NULL;
    int minutes = -1;
    if (cJSON_IsNumber(jm) && jm->valuedouble >= 0 && jm->valuedouble <= 100000 &&
        jm->valuedouble == (double)(int)jm->valuedouble) {
        minutes = (int)jm->valuedouble;
    } else if (cJSON_IsString(jm) && jm->valuestring[0]) {
        char *end = NULL;
        long v = strtol(jm->valuestring, &end, 10);
        if (end && *end == '\0' && v >= 0 && v <= 100000) minutes = (int)v;
    }
    if (minutes < 0) {
        if (resp) *resp = error_obj(SLEEP_TIMER_ERR_MINUTES);
        return 400;
    }
    if (ja && !cJSON_IsString(ja)) {
        /* a number would be ignored and time whatever runs: refused, also on a cancel */
        if (resp) *resp = error_obj(SLEEP_TIMER_ERR_ACTIVITY);
        return 400;
    }
    if (minutes == 0) {
        sleep_timer_cancel();
        if (resp) *resp = sleep_timer_status();
        return 200;
    }
    char want[32] = "";
    if (cJSON_IsString(ja)) snprintf(want, sizeof(want), "%s", ja->valuestring);
    return sleep_timer_start_for(minutes, want, resp);
}

/* Turns the running timer off and emits the reason; g_lock held, g_active set */
static void stop_locked(const char *reason) {
    g_active = 0;
    emit_locked(reason);
    g_activity[0] = '\0';
    g_minutes = 0;
    g_deadline_ms = 0;
}

int sleep_timer_cancel(void) {
    pthread_mutex_lock(&g_lock);
    int was = g_active;
    if (was) stop_locked("cancelled");
    pthread_mutex_unlock(&g_lock);
    if (was) printf("[*] Sleep timer: cancelled\n");
    return was;
}

cJSON *sleep_timer_status(void) {
    pthread_mutex_lock(&g_lock);
    cJSON *o = state_locked();
    pthread_mutex_unlock(&g_lock);
    return o;
}

void sleep_timer_tick(void) {
    int due = 0;
    pthread_mutex_lock(&g_lock);
    if (g_active) {
        uint64_t now = g_now_ms();
        if (now >= g_deadline_ms) {
            due = 1;
        } else if (!g_warned && (uint64_t)g_minutes * 60000ULL > SLEEP_TIMER_WARN_S * 1000ULL &&
                   g_deadline_ms - now <= SLEEP_TIMER_WARN_S * 1000ULL) {
            g_warned = 1;
            emit_locked("warning");
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (!due) return;

    /* Read where the Hub goes outside g_lock, then decide under it */
    orch_status_t st;
    char where[32];
    where_going(&st, where, sizeof(where));
    int expire = 0, left = 0;
    char act[32] = "";
    pthread_mutex_lock(&g_lock);
    if (g_active && g_now_ms() >= g_deadline_ms) {
        snprintf(act, sizeof(act), "%s", g_activity);
        /* The Hub is leaving the timer's activity, or another activity is queued: the switch
         * ends the timer anyway, and a power off now would only be queued behind it (and stop
         * the activity just started) or replace the queued request */
        if (strcmp(where, g_activity) != 0 || (st.queued[0] && strcmp(st.queued, g_activity) != 0)) {
            stop_locked("activity_changed");
            left = 1;
        } else {
            stop_locked("expired");
            expire = 1;
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (left) printf("[*] Sleep timer: ran out while the Hub was leaving its activity (to %s): no power off\n", where);
    if (expire) {
        /* the timer is already off, so the activity_state events of this power off find none.
         * The orchestrator checks again where the Hub goes, in the same step as the power off:
         * a switch that began since the check above gets none queued behind it. */
        printf("[*] Sleep timer: expired, powering off activity %s\n", act);
        int rc = orch_power_off_if_in(act);
        if (rc == -3) printf("[*] Sleep timer: the Hub left activity %s at that moment: no power off\n", act);
        else if (rc < 0) fprintf(stderr, "[-] Sleep timer: power off failed\n");
    }
}

void sleep_timer_event_sink(const hub_event_t *ev, void *user) {
    (void)user;
    if (!ev || ev->type != HUB_EV_ACTIVITY_STATE) return;
    /* The event says something changed; where the Hub goes comes from the orchestrator, since
     * the event still names the activity being left while a switch runs */
    orch_status_t st;
    char where[32];
    where_going(&st, where, sizeof(where));
    /* Checked and stopped in one hold of the lock, so a timer started meanwhile is not taken */
    pthread_mutex_lock(&g_lock);
    int ends = g_active && strcmp(where, g_activity) != 0;
    if (ends) stop_locked("activity_changed");
    pthread_mutex_unlock(&g_lock);
    if (ends) printf("[*] Sleep timer: cancelled, the Hub goes to %s\n", where);
}
