#include "orchestrator.h"
#include "hub_events.h"
#include "utf8_cut.h"
#include "orchestrator_queue.h"
#include "hw_action.h"
#include "ha_command.h"
#include "step_value.h"
#include "cJSON.h"
#include "config_store.h"
#include "atomic_file.h"
#include "resource_cache.h"
#include "bt_common.h"
#include "hub_log.h"
#include "mono_cond.h"

#define ORCH_LOG(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_DEFAULT || g_dry_run) { \
        printf("[*] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>

#define PRIMARY_CURRENT_ACT_FILE "/data/harmony/current_activity"

static int activity_known(const char *id);

static orch_state_t g_state = ORCH_STATE_IDLE;
static char g_current_act[32] = ORCH_POWEROFF_ID;
static char g_target_act[32] = ORCH_POWEROFF_ID;
static pthread_mutex_t g_act_lock = PTHREAD_MUTEX_INITIALIZER;

/* Values one thread writes under a lock and others read without it (orch_is_busy(),
 * orch_is_sending(): a request thread's quick look) */
#define AT_GET(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define AT_SET(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

/* The step queues (g_queue, g_bg_queue and their counters) are run by the machine (orch_tick, on
 * its own thread in hub_daemon) and replaced by requests from the main loop, HTTP workers and shim
 * clients. Without one lock over both, two requests at the same moment could both pass the busy
 * check and build their transitions into the same queue, and a request could rewrite the queue the
 * machine was running. Recursive: the machine starts a queued request from inside its pass. Always
 * taken before g_act_lock.
 *
 * It is never held while a command is sent (send_begin(), send_end()): a send can take as long as
 * its signal and take other locks (the MQTT client's, which the main loop holds while a message
 * asks for a switch and so takes this lock). */
static pthread_mutex_t g_queue_lock;
static pthread_once_t g_queue_lock_once = PTHREAD_ONCE_INIT;
/* What the machine's thread sleeps on: a request, or the end of a cancel's sends, counts one up
 * and signals. A lock of its own, taken last and held for nothing else. */
static pthread_mutex_t g_wake_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_wake_cond; /* CLOCK_MONOTONIC (mono_cond.h) */
static unsigned g_wake_seq;
static void queue_lock_init(void) {
    mono_cond_init(&g_wake_cond);
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_queue_lock, &a);
    pthread_mutexattr_destroy(&a);
}
static void queue_lock(void) {
    pthread_once(&g_queue_lock_once, queue_lock_init);
    pthread_mutex_lock(&g_queue_lock);
}
static void queue_unlock(void) {
    pthread_mutex_unlock(&g_queue_lock);
}
static void orch_wake(void) {
    pthread_mutex_lock(&g_wake_lock);
    g_wake_seq++;
    pthread_cond_signal(&g_wake_cond);
    pthread_mutex_unlock(&g_wake_lock);
}
/* The end of a request: the machine looks at once at what it changed */
static void queue_unlock_wake(void) {
    queue_unlock();
    orch_wake();
}

/* Who sends now, with the queue lock released (written under it). One thread at a time: the
 * machine for its steps and held keys, or a cancel for the release of the held keys. Meanwhile a
 * request changes what comes next (the queues, g_queued_act), never the keys held (g_held), which
 * belong to the thread that sends. */
enum { SENDER_NONE = 0, SENDER_MACHINE, SENDER_CANCEL };
static int g_sender;
/* Counts the times the queues were replaced or emptied: a send that ends under another number has
 * nothing to do with them any more. Queue lock. */
static unsigned g_gen;
/* The held keys are released before anything else goes out: a new sequence, or a cancel during a
 * send, asks for it. Queue lock. */
static int g_release_held;

/* The queue lock is held once on entry and on return of send_end(), and not between them */
static void send_begin(int who) {
    AT_SET(g_sender, who);
    queue_unlock();
}
static void send_end(void) {
    queue_lock();
    AT_SET(g_sender, SENDER_NONE);
}

/* A start or power off asked while a transition runs: it starts when that one has completed.
 * One slot, the latest request wins (the user's last word), the running target is never queued. */
static char g_queued_act[32];

/* A device-power job (POST /api/device-power, orch_power_device): the device whose power steps
 * the main queue runs, "" when the queue runs an activity's (or nothing). It runs in the activity
 * the Hub is in and changes neither the activity nor the state: an activity switch asked while
 * it runs waits behind it (g_queued_act), Help and another device-power job are refused. No
 * activity_progress frames for its steps (they would name an activity that is not switching).
 * Written and read under the queue lock. */
static char g_device_job[32];
static int g_device_job_on;
/* the running job's id (g_job_seq counts the jobs started since the daemon started) */
static uint32_t g_job_id;
static uint32_t g_job_seq;
/* the queue index of the running job's own warm-up step (SIZE_MAX: none) and its length: when
 * that step begins, the device's ready time is known exactly */
static size_t g_job_warm_idx = SIZE_MAX;
static uint32_t g_job_warm_ms;
/* the queue index of the running job's first warm-up step (its own warm-up, or the wait added for
 * the warm-up of a job it took over); the steps before it are the job's own commands and their
 * waits (a power off's closing Delay), which are not a warm-up. g_queue_len: none. */
static size_t g_job_warm_from;
/* the queue index past the running job's power-sequence steps, and whether one of its power
 * commands (power_cmd: a failed input does not count) could not be sent: then its
 * device is not counted as powered (no "running" answer, not in g_warm) */
static size_t g_job_cmd_end;
static int g_job_failed;
/* what g_warm had for the running job's device before this job (a job it took over powered it):
 * put back when its power command could not be sent, so the device keeps what the chain counted
 * (a power off that failed during the warm-up of its power on leaves it counted as on) */
static int g_job_prev_had;
static int g_job_prev_on;
static uint64_t g_job_prev_ready;
/* The devices the running job and the jobs it took over have powered, and which way: on (ready_ms:
 * the end of its warm-up, 0 without one) or off. The job is in its warm-up while a device's
 * warm-up is not over and only warm-up delays are left. A request for another device, or an
 * activity switch, takes over a job in its warm-up; the switch that takes the job over (in its
 * warm-up, or queued behind it, at its end) counts these devices as on or off, so their power
 * steps are not sent again. Only a job that sends some of its device's power steps lists it (not
 * one that only closes the Bluetooth link). Cleared when the job ends, is cancelled or is taken
 * over by a switch.
 * Room for every device (ORCH_WARM_MAX): a device is listed once and none is dropped. Queue lock. */
static struct {
    char id[32];
    uint64_t ready_ms;
    int on;
} g_warm[ORCH_WARM_MAX];
static size_t g_warm_n;
static int job_in_warmup(uint32_t *left_ms);
static int warm_find(const char *id);
static void warm_set(const char *id, int on, uint64_t ready_ms);
static void warm_remove(const char *id);
static size_t warm_hint(orch_warm_t *hint);
static size_t job_hand_over(const char *activity_id, orch_warm_t *hint);

/*
 * The activity transition as a state machine (docs/ACTIVITY_FSM_DESIGN.md 3). The activity's
 * state is g_state: Idle and Running between transitions, Starting or Stopping (by the target)
 * while one runs. A transition runs on two tracks, each one step at a time, both driven by the
 * passes of orch_tick_locked() on the machine's thread (orch_thread()):
 *
 *   main track (g_queue, step i = g_current_step):
 *     None ──orch_enqueue_steps()──> Due(0)
 *     Due(i), command or delay ──sent──> Timed(i+1) ──hold and delay of step i over──> Due(i+1)
 *       (i moves on when the step goes out, past the steps that go with it: the rest of a macro
 *       that stopped, or of an input menu walk that failed)
 *     Due(i), Switched marker ──anchors its tail──> Due(i+1) at the next pass
 *       (the start's marker also changes the activity; the stop's only anchors its tail)
 *     Due(past the last step) ──the transition ends (Running or Idle)──> None,
 *       or Due(0) of the queued request when one starts
 *     any ──cancel──> None
 *
 *   tail track (g_bg_queue, the steps after the two Switched markers, each on its own):
 *     Anchor ──its marker is reached──> Timed ──its time──> Due ──sent──> Sent
 *     Anchor, Timed ──a new transition takes it (orch_take_pending_tail)──> Sent
 *
 * Part 2 of roadmap 3.2 adds WaitAck after a send, Repair and Failed; roadmap 3.6 adds WaitState.
 */
typedef enum {
    ORCH_STEP_NONE,  /* no sequence (g_queue_len 0) */
    ORCH_STEP_DUE,   /* step g_current_step goes out at the next pass; past the last step: the end */
    ORCH_STEP_TIMED, /* a step went out: its hold and delay run to g_next_deadline_ms, then step
                      * g_current_step, already the next one, is Due */
} orch_step_state_t;

typedef enum {
    ORCH_TAIL_ANCHOR, /* its Switched marker is not reached yet: no time */
    ORCH_TAIL_TIMED,  /* waits for its time */
    ORCH_TAIL_DUE,    /* its time has come */
    ORCH_TAIL_SENT,   /* gone out, or taken by the next transition, or dropped with its macro */
} orch_tail_state_t;

static orch_step_t g_queue[ORCH_MAX_STEPS];
static size_t g_queue_len = 0;
static size_t g_current_step = 0;
static orch_step_state_t g_step_state = ORCH_STEP_NONE;
static uint64_t g_next_deadline_ms = 0;

static orch_bg_step_t g_bg_queue[ORCH_MAX_STEPS];
/* The key a step holds (see hold_press() below) */
static void hold_release(void);
static int hold_active(void);
static size_t g_bg_len = 0;
/* A background step is claimed (marked executed) under this lock before it is sent: a new
 * transition, which may start on a request thread, takes the steps still waiting into its own
 * queue (orch_take_pending_tail), and no step may go out twice */
static pthread_mutex_t g_bg_lock = PTHREAD_MUTEX_INITIALIZER;

/* The main track's moves (queue lock held): a new sequence, its end or cancel, the next step due
 * (after a Switched marker), the wait after a step that went out. orch_tick_locked() itself makes
 * the other changes: it moves g_current_step on after a send, and Timed to Due when the wait is over. */
static void main_track_start(size_t count) {
    g_gen++;
    AT_SET(g_queue_len, count);
    g_current_step = 0;
    g_step_state = count ? ORCH_STEP_DUE : ORCH_STEP_NONE;
}

static void main_track_clear(void) {
    AT_SET(g_queue_len, 0);
    g_current_step = 0;
    g_step_state = ORCH_STEP_NONE;
}

static void main_track_next(void) {
    g_current_step++;
    g_step_state = ORCH_STEP_DUE;
}

static void main_track_wait(uint64_t until_ms) {
    g_next_deadline_ms = until_ms;
    g_step_state = ORCH_STEP_TIMED;
}

/* A tail step's state at now (g_bg_lock held) */
static orch_tail_state_t tail_state(const orch_bg_step_t *b, uint64_t now) {
    if (b->executed) return ORCH_TAIL_SENT;
    if (!b->target_time_ms) return ORCH_TAIL_ANCHOR;
    return now >= b->target_time_ms ? ORCH_TAIL_DUE : ORCH_TAIL_TIMED;
}

/* A Switched marker is reached at now: the tail steps anchored on it (1: the stop's, 4: the
 * start's) get their times */
static void tail_anchor(int anchor, uint64_t now) {
    pthread_mutex_lock(&g_bg_lock);
    for (size_t b = 0; b < g_bg_len; b++) {
        if (g_bg_queue[b].anchor_step == anchor) g_bg_queue[b].target_time_ms = now + g_bg_queue[b].relative_offset_ms;
    }
    pthread_mutex_unlock(&g_bg_lock);
}

/* Steps of the running transition whose command could not be sent */
static int g_failed_steps = 0;

static orch_progress_cb g_progress_cb = NULL;
static void *g_cb_user_data = NULL;

static uint64_t get_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static char s_last_persisted_act[64] = "";

static void save_current_activity(const char *act_id) {
    if (!act_id || !act_id[0]) return;
    /* Mirror to /tmp in RAM for atomic zero-contention reads */
    FILE *ft = fopen("/tmp/current_activity", "w");
    if (ft) {
        fprintf(ft, "%s\n", act_id);
        fclose(ft);
    }
    if (strcmp(s_last_persisted_act, act_id) == 0) return;

    char line[72];
    snprintf(line, sizeof(line), "%s\n", act_id);
    if (atomic_file_write_str(PRIMARY_CURRENT_ACT_FILE, line) != 0) return; /* retried at the next save */
    strncpy(s_last_persisted_act, act_id, sizeof(s_last_persisted_act) - 1);
}

/* Mirror active activity to /tmp/current_activity in RAM for atomic zero-contention
 * reads. Updates when activity actually switches (STEP_ACT_SWITCHED) or reaches idle;
 * in-flight target during switch is tracked in /tmp/activity_target. */
/* These files are written whole (temporary file, then rename): hub_rf reads them at any time,
   and a read of a truncated file would give it no activity or no switch */
static void write_activity_mirror(const char *act_id) {
    if (!act_id || !act_id[0]) return;
    char line[40];
    snprintf(line, sizeof(line), "%s\n", act_id);
    (void)atomic_file_write_str("/tmp/current_activity", line);
}

static void write_activity_target(const char *act_id) {
    if (!act_id || !act_id[0]) return;
    char line[40];
    snprintf(line, sizeof(line), "%s\n", act_id);
    (void)atomic_file_write_str("/tmp/activity_target", line);
}

static void clear_activity_target(void) {
    unlink("/tmp/activity_target");
}

/* One more switch has begun: its number goes to /tmp/activity_switches, after the state file
 * says "starting" or "stopping" and /tmp/activity_target names the activity. hub_rf keeps a
 * remote's key layer (rf_keymap.h) only for the run of the activity it was turned on in, and
 * the files above do not show it a switch that is over before it looks, or one that ends in the
 * activity it began in. The count goes on from the file's, so it does not start again under a
 * hub_rf that outlives this process. */
static void note_activity_switch(void) {
    static unsigned long s_switches;
    static int s_loaded;
    if (!s_loaded) {
        FILE *f = fopen("/tmp/activity_switches", "r");
        if (f) {
            if (fscanf(f, "%lu", &s_switches) != 1) s_switches = 0;
            fclose(f);
        }
        s_loaded = 1;
    }
    char line[24];
    snprintf(line, sizeof(line), "%lu\n", ++s_switches);
    (void)atomic_file_write_str("/tmp/activity_switches", line);
}

static void load_current_activity(void) {
    const char *path = PRIMARY_CURRENT_ACT_FILE;
    FILE *f = fopen(path, "r");
    if (f) {
        char buf[32] = {0};
        if (fscanf(f, "%31s", buf) == 1 && buf[0]) {
            strncpy(g_current_act, buf, sizeof(g_current_act) - 1);
            g_current_act[sizeof(g_current_act) - 1] = '\0';
            strncpy(s_last_persisted_act, g_current_act, sizeof(s_last_persisted_act) - 1);
        }
        fclose(f);
    }
}

/* Activity state event (spec 3.2): one HUB_EV_ACTIVITY_STATE per change of state, activity,
 * queued request or sending flag, same shape as the WebSocket get_state reply and GET
 * /api/activity. The first call (from orch_init) always emits, so sinks have a baseline. Callers
 * may hold g_act_lock; the queue paths call set_state(g_state) under it to publish a queue or
 * sending change alone. */
static int g_last_emitted_state = -1;
static char g_last_emitted_act[32] = "";
static char g_last_emitted_queued[32] = "";
static int g_last_emitted_sending = -1;

static const char *orch_state_name(orch_state_t st) {
    switch (st) {
        case ORCH_STATE_STARTING: return "starting";
        case ORCH_STATE_RUNNING: return "running";
        case ORCH_STATE_STOPPING: return "stopping";
        default: return "idle";
    }
}

/* emit 0: the state changes without an event, for a transition whose steps are not queued yet
 * (its event follows once they are, so it carries the right sending flag) */
static void set_state_ex(orch_state_t st, int emit) {
    AT_SET(g_state, st);
    char line[16];
    snprintf(line, sizeof(line), "%s\n", orch_state_name(st));
    (void)atomic_file_write_str("/tmp/activity_state", line);
    if (!emit) return;
    int sending = orch_is_sending(); /* a held key too, as GET /api/activity */
    if ((int)st == g_last_emitted_state && strcmp(g_current_act, g_last_emitted_act) == 0 &&
        strcmp(g_queued_act, g_last_emitted_queued) == 0 && sending == g_last_emitted_sending) return;
    g_last_emitted_state = (int)st;
    g_last_emitted_sending = sending;
    strncpy(g_last_emitted_act, g_current_act, sizeof(g_last_emitted_act) - 1);
    g_last_emitted_act[sizeof(g_last_emitted_act) - 1] = '\0';
    strncpy(g_last_emitted_queued, g_queued_act, sizeof(g_last_emitted_queued) - 1);
    g_last_emitted_queued[sizeof(g_last_emitted_queued) - 1] = '\0';
    cJSON *p = cJSON_CreateObject();
    if (!p) return;
    cJSON_AddStringToObject(p, "activity", g_current_act[0] ? g_current_act : ORCH_POWEROFF_ID);
    cJSON_AddNumberToObject(p, "state", (int)st);
    cJSON_AddStringToObject(p, "stateName", orch_state_name(st));
    cJSON_AddBoolToObject(p, "busy", (st == ORCH_STATE_STARTING || st == ORCH_STATE_STOPPING) ? 1 : 0);
    cJSON_AddBoolToObject(p, "sending", sending);
    /* the request queued behind the running transition, null when none (spec 3.2, #105) */
    if (g_queued_act[0]) cJSON_AddStringToObject(p, "queued", g_queued_act);
    else cJSON_AddNullToObject(p, "queued");
    hub_events_emit(HUB_EV_ACTIVITY_STATE, p);
}

static void set_state(orch_state_t st) {
    set_state_ex(st, 1);
}

/* The activity file changed (a restore, an import, a reload): the activity the Hub reports as
 * running may be gone. Staying "running" in it until the next restart left a power off with
 * nothing to send. Event bus sink, main loop. */
static int g_recheck_current = 0; /* the file changed during a transition: check at its end (queue lock) */

static void orch_check_current_known(void) {
    char cur[32];
    pthread_mutex_lock(&g_act_lock);
    snprintf(cur, sizeof(cur), "%s", g_current_act);
    pthread_mutex_unlock(&g_act_lock);
    if (strcmp(cur, ORCH_POWEROFF_ID) == 0 || activity_known(cur)) return;
    pthread_mutex_lock(&g_act_lock);
    if (!orch_is_busy() && strcmp(g_current_act, cur) == 0) {
        HUB_LOG_WARN("Orch: activity %s is no longer configured, now PowerOff", cur);
        snprintf(g_current_act, sizeof(g_current_act), "%s", ORCH_POWEROFF_ID);
        save_current_activity(g_current_act); /* writes /tmp/current_activity too */
        set_state(ORCH_STATE_IDLE);
    }
    pthread_mutex_unlock(&g_act_lock);
}

static void orch_config_sink(const hub_event_t *ev, void *user) {
    (void)user;
    if (!ev || ev->type != HUB_EV_CONFIG_CHANGED) return;
    const cJSON *files = cJSON_GetObjectItemCaseSensitive(ev->payload, "files");
    const cJSON *f = NULL;
    int activities = 0;
    cJSON_ArrayForEach(f, files) {
        if (cJSON_IsString(f) && strcmp(f->valuestring, "activities") == 0) activities = 1;
    }
    if (!activities) return;
    queue_lock();
    if (orch_is_busy() || orch_is_sending()) g_recheck_current = 1;
    else orch_check_current_known();
    queue_unlock();
}

int orch_init(void) {
    main_track_clear();
    g_next_deadline_ms = 0;
    g_bg_len = 0;
    memset(g_bg_queue, 0, sizeof(g_bg_queue));
    pthread_mutex_lock(&g_act_lock);
    load_current_activity();
    /* The saved activity may no longer exist (deleted, or a restored configuration without it):
     * staying "running" in it left a power off with nothing to send */
    if (!activity_known(g_current_act)) {
        HUB_LOG_WARN("Orch: saved activity %s is not configured, starting as PowerOff", g_current_act);
        snprintf(g_current_act, sizeof(g_current_act), "%s", ORCH_POWEROFF_ID);
    }
    write_activity_mirror(g_current_act);
    clear_activity_target();
    /* Emits the baseline activity_state event */
    set_state((strcmp(g_current_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
    pthread_mutex_unlock(&g_act_lock);
    if (hub_events_subscribe(orch_config_sink, NULL) != 0) {
        fprintf(stderr, "[-] Orch: could not subscribe to configuration changes\n");
    }
    return 0;
}

void orch_set_progress_callback(orch_progress_cb cb, void *user_data) {
    g_progress_cb = cb;
    g_cb_user_data = user_data;
}

int orch_is_busy(void) {
    orch_state_t st = AT_GET(g_state);
    return (st == ORCH_STATE_STARTING || st == ORCH_STATE_STOPPING);
}

int orch_get_queued_activity(char *buf, size_t len) {
    if (!buf || len == 0) return 0;
    pthread_mutex_lock(&g_act_lock);
    snprintf(buf, len, "%s", g_queued_act);
    pthread_mutex_unlock(&g_act_lock);
    return buf[0] != '\0';
}

void orch_get_status(orch_status_t *st) {
    if (!st) return;
    pthread_mutex_lock(&g_act_lock);
    snprintf(st->activity, sizeof(st->activity), "%s", g_current_act);
    st->busy = orch_is_busy();
    snprintf(st->target, sizeof(st->target), "%s", st->busy ? g_target_act : g_current_act);
    if (st->busy) st->state = (strcmp(g_target_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_STOPPING : ORCH_STATE_STARTING;
    else st->state = (strcmp(g_current_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING;
    st->sending = orch_is_sending();
    snprintf(st->queued, sizeof(st->queued), "%s", g_queued_act);
    pthread_mutex_unlock(&g_act_lock);
}

/* 1 when id names a configured activity (PowerOff's "-1" included), 0 when it does not, -1 when
 * the activities could not be loaded */
static int activity_lookup(const char *id) {
    if (strcmp(id, ORCH_POWEROFF_ID) == 0) return 1;
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_activities_acquire(&snap);
    if (!root) {
        config_store_release(&snap);
        return -1;
    }
    const cJSON *list = cJSON_IsArray(root) ? root : cJSON_GetObjectItemCaseSensitive(root, "activities");
    const cJSON *a = NULL;
    int found = 0;
    cJSON_ArrayForEach(a, list) {
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(a, "id");
        char aid[32] = "";
        if (j && cJSON_IsString(j) && j->valuestring) snprintf(aid, sizeof(aid), "%s", j->valuestring);
        else if (j && cJSON_IsNumber(j)) snprintf(aid, sizeof(aid), "%ld", (long)j->valuedouble);
        if (strcmp(aid, id) == 0) {
            found = 1;
            break;
        }
    }
    config_store_release(&snap);
    return found;
}

static int activity_known(const char *id) {
    return activity_lookup(id) == 1;
}

/* g_current_act copied under g_act_lock, for code that reads it without holding the lock: the
 * machine and request threads both write it (switch, cancel, check of the saved activity) */
static void current_act_copy(char *buf, size_t len) {
    pthread_mutex_lock(&g_act_lock);
    snprintf(buf, len, "%s", g_current_act);
    pthread_mutex_unlock(&g_act_lock);
}

/* After a transition completed: start the queued request, if any */
static void orch_start_queued(void) {
    char next[32];
    pthread_mutex_lock(&g_act_lock);
    if (!g_queued_act[0]) {
        pthread_mutex_unlock(&g_act_lock);
        return;
    }
    strncpy(next, g_queued_act, sizeof(next) - 1);
    next[sizeof(next) - 1] = '\0';
    /* The queued id stays until the switch below is busy: switch_activity_locked() empties the
     * queue in the same hold of g_act_lock that makes the state starting (or stopping). Emptied
     * here, a reader between the two saw nothing running, nothing queued and nothing being sent,
     * and an update was let through just before the queued switch began (CI, 2026-11-28). The
     * queue cannot change meanwhile: requests take the queue lock, which this pass holds. */
    char cur[sizeof(g_current_act)];
    snprintf(cur, sizeof(cur), "%s", g_current_act);
    pthread_mutex_unlock(&g_act_lock);
    if (strcmp(next, cur) == 0) {
        ORCH_LOG("Orch: queued request %s is the activity reached, nothing to do", next);
        pthread_mutex_lock(&g_act_lock);
        g_queued_act[0] = '\0';
        set_state(g_state); /* publishes the emptied queue */
        pthread_mutex_unlock(&g_act_lock);
        return;
    }
    ORCH_LOG("Orch: starting the queued request %s", next);
#ifdef TEST_HARNESS
    /* widens the hand-off, so test_update_activity_guard.py sees a reader inside it */
    const char *d = getenv("HARMONY_TEST_HANDOFF_DELAY_MS");
    if (d && *d) usleep((useconds_t)strtoul(d, NULL, 10) * 1000);
#endif
    if (orch_switch_activity(next, 0, NULL, 0) < 0) {
        /* deleted since it was queued (its id is still in the queue), or its transition cannot
         * be built (the queue was emptied, not published yet) */
        pthread_mutex_lock(&g_act_lock);
        g_queued_act[0] = '\0';
        set_state(g_state);
        pthread_mutex_unlock(&g_act_lock);
    }
}

int orch_is_sending(void) {
    return AT_GET(g_queue_len) > 0 || AT_GET(g_bg_len) > 0 || AT_GET(g_sender) != SENDER_NONE || hold_active();
}

/* Returns a copy taken under the lock, one buffer per thread (as config_store.c does): a caller
 * on an HTTP worker reads it while the machine may be switching the activity. The copy stays
 * valid until the same thread calls again. */
const char *orch_get_current_activity(void) {
    static __thread char s_copy[sizeof(g_current_act)];
    current_act_copy(s_copy, sizeof(s_copy));
    return s_copy;
}

orch_state_t orch_get_state(void) {
    pthread_mutex_lock(&g_act_lock);
    if (orch_is_busy()) {
        orch_state_t st = (strcmp(g_target_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_STOPPING : ORCH_STATE_STARTING;
        pthread_mutex_unlock(&g_act_lock);
        return st;
    }
    orch_state_t st = (strcmp(g_current_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING;
    pthread_mutex_unlock(&g_act_lock);
    return st;
}

int orch_input_position(const char *id, const char *set, char current[64]) {
    queue_lock();
    int status = set && (g_queue_len || orch_is_sending()) ? 409 :
                 config_sync_input(id, set, current) ? 200 : 400;
    queue_unlock();
    return status;
}

/* The steps end at once, whatever is being sent: the command that is going out is the last one.
 * The held keys are released here, or by the thread that sends when its send ends. */
void orch_cancel(void) {
    queue_lock();
    g_gen++;
    /* empty the queues first, so the state event below says nothing is being sent */
    main_track_clear();
    g_device_job[0] = '\0';
    g_warm_n = 0;
    pthread_mutex_lock(&g_bg_lock);
    AT_SET(g_bg_len, 0);
    memset(g_bg_queue, 0, sizeof(g_bg_queue));
    pthread_mutex_unlock(&g_bg_lock);
    pthread_mutex_lock(&g_act_lock);
    g_queued_act[0] = '\0'; /* a cancel is the user's last word too */
    pthread_mutex_unlock(&g_act_lock);
    if (g_sender == SENDER_NONE) {
        /* a switch asked from here on is queued behind this cancel (switch_activity_locked) */
        send_begin(SENDER_CANCEL);
        hold_release();
        hw_ir_cancel(IR_PORT_ALL);
        send_end();
        g_release_held = 0;
    } else {
        g_release_held = 1;
        hw_ir_cancel(IR_PORT_ALL); /* ends the burst going out; takes the player's own lock only */
    }
    clear_activity_target();
    pthread_mutex_lock(&g_act_lock);
    /* Only a power off in progress ends as PowerOff. g_target_act is "-1" by default and stays so
     * when the activity was restored from flash and never switched in this run: a clean stop of
     * the daemon (SIGTERM at a reboot) used to take that for a power off and saved "-1", so every
     * reboot forgot the running activity. */
    if (g_state == ORCH_STATE_STOPPING) {
        strncpy(g_current_act, ORCH_POWEROFF_ID, sizeof(g_current_act) - 1);
        save_current_activity(g_current_act);
        set_state(ORCH_STATE_IDLE);
    } else {
        set_state((strcmp(g_current_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
        write_activity_mirror(g_current_act); /* a cancelled start: back to the activity the Hub is in */
    }
    /* what the progress event reports, taken in the same hold of the lock */
    char cur[sizeof(g_current_act)];
    snprintf(cur, sizeof(cur), "%s", g_current_act);
    orch_state_t st = g_state;
    pthread_mutex_unlock(&g_act_lock);
    if (g_progress_cb) g_progress_cb(cur, st, 0, 0, "Sequence cancelled", 0, -1, g_cb_user_data);
    queue_unlock_wake();
}

int orch_enqueue_steps(const orch_step_t *steps, size_t count) {
    if (count > ORCH_MAX_STEPS) return -1;
    queue_lock();
    g_release_held = 1; /* a key a step of the transition before still holds: before the first step */
    memcpy(g_queue, steps, count * sizeof(orch_step_t));
    main_track_start(count);
    queue_unlock_wake();
    return 0;
}

static void orch_enqueue_bg_steps(const orch_bg_step_t *bg_steps, size_t count) {
    if (count > ORCH_MAX_STEPS) count = ORCH_MAX_STEPS;
    pthread_mutex_lock(&g_bg_lock);
    if (bg_steps && count > 0) {
        memcpy(g_bg_queue, bg_steps, count * sizeof(orch_bg_step_t));
        AT_SET(g_bg_len, count);
    } else {
        AT_SET(g_bg_len, 0);
    }
    pthread_mutex_unlock(&g_bg_lock);
}

/*
 * The background steps of the last transition that have not gone out yet (the commands after its
 * Switched markers: the input a start selects, the devices a stop tail switches off), as main
 * steps for the front of the next transition, in the order they were due and with the same gaps
 * (a leading delay when the first one is not due yet). A new request used to drop them. The
 * steps taken are marked sent, so the machine does not send them as well. Returns the count.
 */
static size_t orch_take_pending_tail(orch_step_t *out, size_t max) {
    size_t n = 0;
    if (!out || max < 2) return 0;
    pthread_mutex_lock(&g_bg_lock);
    size_t idx[ORCH_MAX_STEPS];
    size_t cnt = 0;
    for (size_t b = 0; b < g_bg_len && cnt < ORCH_MAX_STEPS; b++) {
        if (!g_bg_queue[b].executed) idx[cnt++] = b;
    }
    /* by due time; a step whose marker was not reached yet (no time) keeps its place after them */
    for (size_t i = 1; i < cnt; i++) {
        size_t v = idx[i];
        uint64_t tv = g_bg_queue[v].target_time_ms ? g_bg_queue[v].target_time_ms : UINT64_MAX;
        size_t j = i;
        while (j > 0) {
            uint64_t tp = g_bg_queue[idx[j - 1]].target_time_ms ? g_bg_queue[idx[j - 1]].target_time_ms : UINT64_MAX;
            if (tp <= tv) break;
            idx[j] = idx[j - 1];
            j--;
        }
        idx[j] = v;
    }
    uint64_t now = get_now_ms();
    if (cnt > 0 && g_bg_queue[idx[0]].target_time_ms > now) {
        orch_step_t *d = &out[n++];
        memset(d, 0, sizeof(*d));
        d->type = STEP_ACT_DELAY;
        d->delay_ms = (uint32_t)(g_bg_queue[idx[0]].target_time_ms - now);
        snprintf(d->description, sizeof(d->description), "Tail of the last switch: Delay %ums", d->delay_ms);
    }
    for (size_t i = 0; i < cnt && n < max; i++) {
        orch_bg_step_t *b = &g_bg_queue[idx[i]];
        orch_step_t *s = &out[n++];
        *s = b->step;
        /* the gap to the next one as it was planned; the step's own delay after the last. The gap
         * runs from the press and already holds the step's hold, which orch_tick_locked() adds
         * to the delay again: it is taken off here. */
        if (i + 1 < cnt && b->target_time_ms && g_bg_queue[idx[i + 1]].target_time_ms > b->target_time_ms) {
            uint32_t gap = (uint32_t)(g_bg_queue[idx[i + 1]].target_time_ms - b->target_time_ms);
            uint32_t hold = (s->type == STEP_ACT_DEVICE_CMD) ? hw_hold_clamp_ms((long)s->hold_ms) : 0;
            s->delay_ms = gap > hold ? gap - hold : 1; /* 0 would be the default gap of 50 ms */
        }
        snprintf(s->description, sizeof(s->description), "Tail of the last switch: %.100s", b->step.description);
        b->executed = 1;
    }
    for (size_t i = 0; i < cnt; i++) {
        if (!g_bg_queue[idx[i]].executed) {
            HUB_LOG_WARN("Orch: no room for the tail step '%s' of the last switch, dropped",
                     g_bg_queue[idx[i]].step.description);
            g_bg_queue[idx[i]].executed = 1;
        }
    }
    pthread_mutex_unlock(&g_bg_lock);
    if (n > 0) {
        ORCH_LOG("Orch: %zu tail step(s) of the last switch go out before the new one", n);
    }
    return n;
}

/* The keys steps hold (hold_ms > 0): pressed by execute_step(), kept down and released by
 * hold_service() with the timing of hw_hold.c. One per device: a step that holds a key of a
 * device releases the key that device still holds, while a background step after Switched may
 * hold a key of another device at the same time. A cancel or a new transition releases them all.
 * Infrared has one transmitter: a held infrared key also ends when another infrared command
 * goes out (hw_action.h). Read and written by the thread that sends (g_sender), or under the queue
 * lock while none does. */
#define ORCH_MAX_HOLDS 8
static hw_hold_t g_held[ORCH_MAX_HOLDS];
static int g_held_n; /* how many are active, for orch_is_sending() on any thread */
/* the hold came from Help: its ticks go out with origin repair, as its press (12.4); from a
 * device-power job: with its caller */
static uint8_t g_held_repair[ORCH_MAX_HOLDS];
static orch_caller_t g_held_caller[ORCH_MAX_HOLDS];
/* the activity and step number its press went out with (docs/API.md 14.2) */
static char g_held_act[ORCH_MAX_HOLDS][32];
static int g_held_step[ORCH_MAX_HOLDS];
/* the "id" of the request of the running device-power job, "" for none. Queue lock. */
#define ORCH_REQUEST_ID_SIZE 65
static char g_job_request_id[ORCH_REQUEST_ID_SIZE];
static char g_held_request_id[ORCH_MAX_HOLDS][ORCH_REQUEST_ID_SIZE];

static void held_count(void) {
    int n = 0;
    for (int i = 0; i < ORCH_MAX_HOLDS; i++) n += g_held[i].active ? 1 : 0;
    AT_SET(g_held_n, n);
}

static int (*s_mqtt_login)(void);

void orch_set_mqtt_login(int (*fn)(void)) {
    s_mqtt_login = fn;
}

/* The context a step's Home Assistant command goes out with (12.4 origin, 12.1 refusals): a
 * device-power job's step with its caller's origin and route (over MQTT the broker login counts
 * now, as for a queued MQTT job), a Help step with origin repair, any other with origin activity.
 * act and nr, for the device_command event: the activity and the number of the step's
 * activity_progress frame (0: it has none); request_id: that of the job */
static void step_ctx_init(ha_send_ctx_t *c, uint8_t repair, const orch_caller_t *caller, const char *act, int nr,
                          const char *request_id) {
    if (caller && caller->set) {
        ha_ctx_init(c, caller->origin);
        c->route = caller->route;
        c->mqtt_login = caller->route == HA_ORIGIN_MQTT && (s_mqtt_login ? s_mqtt_login() : caller->mqtt_login);
        c->request_id = request_id;
    } else {
        ha_ctx_init(c, repair ? HA_ORIGIN_REPAIR : HA_ORIGIN_ACTIVITY);
        c->activity = act;
        c->step = nr;
    }
    c->seq_step = 1; /* two equal steps in a row both go out, however short the delay between them */
}

/* The context a held key's press went out with, for its ticks and its release; pop it after */
static ha_send_ctx_t *held_ctx_push(int i, ha_send_ctx_t *c) {
    step_ctx_init(c, g_held_repair[i], &g_held_caller[i], g_held_act[i], g_held_step[i], g_held_request_id[i]);
    return ha_ctx_push(c);
}

static void held_release(int i) {
    ha_send_ctx_t hctx;
    ha_send_ctx_t *hprev = held_ctx_push(i, &hctx);
    hw_hold_release(&g_held[i]);
    ha_ctx_pop(hprev);
    held_count();
}

/* By the thread that sends */
static void hold_release(void) {
    for (int i = 0; i < ORCH_MAX_HOLDS; i++) {
        if (!g_held[i].active) continue;
        ORCH_LOG("Orch: release held '%s' (device '%s')", g_held[i].command, g_held[i].target);
        held_release(i);
    }
}

/* hub_btstack keeps one pressed key for all its hosts, and every key ends the one before. A
 * Bluetooth hold releases the other Bluetooth holds first, so their release, later, does not end
 * the new key. Asked per command, as the sender decides (an infrared device that names a
 * Bluetooth host stays infrared, a combined device by its command's transport); the device by
 * id or name, as the step names it. */
static void hold_release_other_bt(const orch_step_t *step) {
    if (!hw_device_command_is_bt(step->device_id, 0, step->command_name)) return;
    for (int i = 0; i < ORCH_MAX_HOLDS; i++) {
        if (!g_held[i].active || strcmp(g_held[i].target, step->device_id) == 0 ||
            !hw_device_command_is_bt(g_held[i].target, g_held[i].match_mode, g_held[i].command)) continue;
        ORCH_LOG("Orch: release held '%s' (device '%s'): Bluetooth holds one key", g_held[i].command,
               g_held[i].target);
        held_release(i);
    }
}

static int hold_press(const orch_step_t *step) {
    hold_release_other_bt(step);
    hw_hold_t *slot = NULL;
    for (int i = 0; i < ORCH_MAX_HOLDS && !slot; i++) {
        if (g_held[i].active && strcmp(g_held[i].target, step->device_id) == 0) slot = &g_held[i];
    }
    for (int i = 0; i < ORCH_MAX_HOLDS && !slot; i++) {
        if (!g_held[i].active) slot = &g_held[i];
    }
    if (!slot) { /* every slot holds a key: the one released soonest makes room */
        slot = &g_held[0];
        for (int i = 1; i < ORCH_MAX_HOLDS; i++) {
            if (g_held[i].release_ms < slot->release_ms) slot = &g_held[i];
        }
    }
    uint32_t hold = hw_hold_clamp_ms((long)step->hold_ms);
    int i = (int)(slot - g_held);
    if (slot->active) held_release(i); /* as the step that pressed it */
    g_held_repair[i] = step->repair;
    g_held_caller[i] = step->caller;
    const ha_send_ctx_t *x = g_ha_ctx;
    snprintf(g_held_act[i], sizeof(g_held_act[i]), "%s", x && x->activity ? x->activity : "");
    g_held_step[i] = x ? x->step : 0;
    snprintf(g_held_request_id[i], sizeof(g_held_request_id[i]), "%s", x && x->request_id ? x->request_id : "");
    ORCH_LOG("Orch: hold '%s' (device '%s') for %u ms", step->command_name, step->device_id, hold);
    int rc = hw_hold_press_ref(slot, step->device_id, 0,
                               step->command_id[0] ? step->command_id : NULL,
                               step->command_name,
                               step->transport[0] ? step->transport : NULL,
                               step->plugin[0] ? step->plugin : NULL,
                               hold, get_now_ms()); /* id or name, as a tap */
    held_count();
    return rc;
}

static int hold_active(void) {
    return AT_GET(g_held_n) > 0;
}

/* Nothing is left to send (queue lock held): publishes sending false, and runs the check an
 * activities change left for then */
static void publish_at_rest(void) {
    if (orch_is_sending()) return;
    pthread_mutex_lock(&g_act_lock);
    set_state(g_state);
    pthread_mutex_unlock(&g_act_lock);
    if (g_recheck_current && !orch_is_busy()) {
        g_recheck_current = 0;
        orch_check_current_known();
    }
}

/* Keeps the held keys down, and releases each when its time is up, or all of them when a new
 * sequence or a cancel asked for it (g_release_held); 1 while a key is held. The release of the
 * last key, with nothing left to send, publishes sending false (a held key counts as sending,
 * orch_is_sending()) and runs the check an activities change left for then. Queue lock held once,
 * released for each send. */
static int hold_service(uint64_t now) {
    int holding = 0, released = 0;
    for (int i = 0; i < ORCH_MAX_HOLDS; i++) {
        if (g_release_held) { /* also when asked during one of the sends below: from the first key */
            g_release_held = 0;
            holding = 0;
            i = -1;
            if (!hold_active()) break;
            released = 1;
            send_begin(SENDER_MACHINE);
            hold_release();
            send_end();
            continue;
        }
        if (!g_held[i].active) continue;
        if (now < hw_hold_next_ms(&g_held[i])) {
            holding = 1;
            continue;
        }
        char cmd[sizeof(g_held[i].command)], dev[sizeof(g_held[i].target)];
        snprintf(cmd, sizeof(cmd), "%s", g_held[i].command);
        snprintf(dev, sizeof(dev), "%s", g_held[i].target);
        send_begin(SENDER_MACHINE);
        ha_send_ctx_t hctx;
        ha_send_ctx_t *hprev = held_ctx_push(i, &hctx);
        int still = hw_hold_tick(&g_held[i], now);
        ha_ctx_pop(hprev);
        held_count();
        send_end();
        if (still) {
            holding = 1;
        } else {
            released = 1;
            ORCH_LOG("Orch: release held '%s' (device '%s')", cmd, dev);
        }
    }
    if (released && !holding) publish_at_rest();
    return holding;
}

/* What a step goes out with besides its own fields, copied while the queue lock is held: the
 * activity its device_command event names (a transition's steps where it goes, Help's the activity
 * that runs, 14.2), the number of its frame (0: none), its job's request id */
typedef struct {
    char act[sizeof(g_current_act)];
    int nr;
    char request_id[ORCH_REQUEST_ID_SIZE];
} step_from_t;

/* Sends one step, on the thread that sends, without the queue lock; returns 0, or the negative
 * result of the send (the command did not go out). A Home Assistant step without a bridge is 503
 * (12.4: the frame's "error": 503). */
static int execute_step(const orch_step_t *step, const step_from_t *from) {
    int rc = 0;
    ha_send_ctx_t hctx;
    step_ctx_init(&hctx, step->repair, &step->caller, from->act, from->nr, from->request_id);
    /* the step's fixed value of a Home Assistant slider or select (12.4) */
    cJSON *step_val = step_value_load(step->value);
    hctx.value = step_val;
    ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
    /* a step of a macro sent inline goes out as the macro runner sends its steps (hw_action.h) */
    g_macro_step = step->macro_group ? 1 : 0;
    switch (step->type) {
    case STEP_ACT_IR_PRONTO:
        if (step->pronto_hex[0]) {
            rc = hw_ir_send_pronto(step->pronto_hex, step->ir_ports, step->ir_repeats ? step->ir_repeats : -1);
        }
        break;
    case STEP_ACT_DEVICE_CMD:
        if (step->device_id[0] && (step->command_id[0] || step->command_name[0]) && step->hold_ms > 0) {
            rc = hold_press(step); /* hold_service() releases it */
        } else if (step->device_id[0] && (step->command_id[0] || step->command_name[0])) {
            rc = hw_device_command_send_ref(step->device_id, step->input_revision ? 1 : 0,
                                            step->command_id[0] ? step->command_id : NULL,
                                            step->command_name[0] ? step->command_name : NULL,
                                            step->transport[0] ? step->transport : NULL,
                                            step->plugin[0] ? step->plugin : NULL,
                                            HW_BTN_ACTION_TAP, HW_VALUE_NONE);
            /* a command name that is itself a code goes out as infrared (also a stored command
             * of that name without a code: its name is the code); never a refused Home
             * Assistant command, nor any command of a HomeAssistant device (an unknown one too)
             * or a Combined device's "ha" command whose target is gone (12.4: those never go
             * out as infrared), nor a generated input step */
            int sent_rc = rc;
            if (rc != 0 && !step->input_revision && (hw_send_result_http(rc, NULL) == 0 || rc == HW_ERR_NO_CODE) &&
                (strncmp(step->command_name, "0000 ", 5) == 0 ||
                 step->command_name[0] == 'F' || step->command_name[0] == 'f') &&
                !hw_device_command_never_ir(step->device_id, 0,
                                            step->command_id[0] ? step->command_id : NULL,
                                            step->command_name[0] ? step->command_name : NULL,
                                            step->transport[0] ? step->transport : NULL,
                                            step->plugin[0] ? step->plugin : NULL)) {
                rc = hw_ir_send_harmony_keycode(step->command_name, IR_PORT_ALL, 3);
                /* a name that is no code after all: the step keeps "no code" (409), not -2 */
                if (rc != 0 && sent_rc == HW_ERR_NO_CODE) rc = sent_rc;
            }
        }
        break;
    case STEP_ACT_BTHID:
        if (step->command_name[0]) {
            if (strcasecmp(step->command_name, "CONNECT") == 0 ||
                strcasecmp(step->command_name, "RECONNECT") == 0 ||
                strcasecmp(step->command_name, "bt_connect") == 0) {
                /* hub_btstack's commands are connect_host / disconnect_host [<bdaddr>]; it has no
                   CONNECT or DISCONNECT and dropped them */
                char addr[32];
                if (step->device_id[0] && strncmp(step->device_id, "bt_", 3) != 0 &&
                    hw_device_bt_host(step->device_id, addr, sizeof(addr))) {
                    char cmd[64];
                    snprintf(cmd, sizeof(cmd), "connect_host %s", addr);
                    rc = hub_send_btstack_cmd(cmd);
                } else {
                    rc = hub_send_btstack_cmd("connect_host");
                }
            } else if (strcasecmp(step->command_name, "DISCONNECT") == 0) {
                /* With a device: close that device's host link (power off, see orchestrator_queue.c) */
                char addr[32];
                if (step->device_id[0] && strncmp(step->device_id, "bt_", 3) != 0 &&
                    hw_device_bt_host(step->device_id, addr, sizeof(addr))) {
                    rc = hw_device_bt_disconnect(step->device_id);
                } else {
                    rc = hub_send_btstack_cmd("disconnect_host");
                }
            } else {
                /* To the host of the step's device. Without it the key went to whichever host
                 * the last key had addressed. */
                char addr[32] = "";
                if (!step->device_id[0] || strncmp(step->device_id, "bt_", 3) == 0 ||
                    !hw_device_bt_host(step->device_id, addr, sizeof(addr))) {
                    addr[0] = '\0';
                }
                char bt_reply[256];
                rc = run_bt_saved_script("btkeyboard", addr, step->command_name, 50, bt_reply, sizeof(bt_reply));
            }
        }
        break;
    case STEP_ACT_DELAY:
    default:
        break;
    }
    g_macro_step = 0;
    if (rc == HW_ERR_QUEUE_FULL) {
        HUB_LOG_WARN("Orch: activity '%s' step '%s' lost: the HTTP/TCP send queue is full (device '%s', command '%s')",
                 from->act, step->description, step->device_id, step->command_name);
    } else if (rc != 0) {
        HUB_LOG_WARN("Orch: step '%s' not sent (device '%s', command '%s', result %d)", step->description,
                 step->device_id, step->command_name, rc);
        if (rc > 0) rc = -rc;
        /* a refused Home Assistant command carries the code its REST send answers (10.9):
         * 503 no bridge, 409 not exported, 403 authentication off, 400 value required or out
         * of range (an option a later catalog dropped) */
        int http = hw_send_result_http(rc, NULL);
        if (http) rc = http;
    }
    ha_ctx_pop(hprev);
    cJSON_Delete(step_val);
    return rc;
}

/* A main step as it goes out: execute_step(), with the checks of a generated input step. A partial
 * menu operation (including cancel) has no known destination, and a rejected arrow must never be
 * followed by a blind OK press. */
static int send_main_step(const orch_step_t *step, const step_from_t *from) {
    if (step->type == STEP_ACT_INPUT_UNAVAILABLE) return -1;
    if (!step->input_revision || g_dry_run) return execute_step(step, from);
    if (!config_input_position(step->device_id, step->input_revision, -1) ||
        hw_device_command_transport_off_ref(step->device_id, 1, NULL, step->command_name, NULL, NULL) ||
        execute_step(step, from) != 0)
        return -1;
    if (step->input_end && !config_input_position(step->device_id, step->input_revision, step->input_end - 1)) return -1;
    return 0;
}

/* Sends step (a copy: a request may rewrite the queues meanwhile) with the queue lock released;
 * nr: the number of its frame, 0 for a tail step. Queue lock held once. Returns 1 when the queues
 * are still those the step came from; 0 when a cancel or a new sequence replaced them: the step's
 * result is nobody's, and the keys held are released. *rc: the result of the send. */
static int send_step(const orch_step_t *step, int nr, int *rc) {
    step_from_t from;
    if (step->repair) current_act_copy(from.act, sizeof(from.act));
    else snprintf(from.act, sizeof(from.act), "%s", g_target_act);
    from.nr = nr;
    snprintf(from.request_id, sizeof(from.request_id), "%s", g_job_request_id);
    unsigned gen = g_gen;
    send_begin(SENDER_MACHINE);
    *rc = nr ? send_main_step(step, &from) : execute_step(step, &from);
    send_end();
    if (gen == g_gen) return 1;
    hold_service(get_now_ms()); /* the key this step may have pressed goes too (g_release_held) */
    publish_at_rest();
    return 0;
}

static int orch_tick_locked(void);

int orch_tick(void) {
    /* the holds of held steps (hold_service) are activity sends too (12.4 origin) */
    ha_send_ctx_t hctx;
    ha_ctx_init(&hctx, HA_ORIGIN_ACTIVITY);
    ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
    queue_lock();
    int r = orch_tick_locked();
    queue_unlock();
    ha_ctx_pop(hprev);
    return r;
}

/* Every step gives a device_command event: more than this in one pass could fill the bus' ring
 * before the main loop empties it (docs/API.md 14.6; also ORCH_BUS_WAITING_MAX) */
#define ORCH_BG_STEPS_PER_PASS 16

/* Moves the background steps planned after step pos (same anchor, not yet sent) by ms */
static void bg_shift_after(size_t pos, uint32_t ms) {
    pthread_mutex_lock(&g_bg_lock);
    int anchor = pos < g_bg_len ? g_bg_queue[pos].anchor_step : 0;
    for (size_t b = pos + 1; b < g_bg_len; b++) {
        if (g_bg_queue[b].executed || g_bg_queue[b].anchor_step != anchor) continue;
        g_bg_queue[b].relative_offset_ms += ms;
        if (g_bg_queue[b].target_time_ms > 0) g_bg_queue[b].target_time_ms += ms;
    }
    pthread_mutex_unlock(&g_bg_lock);
}

/* A stopOnError step of a macro sent inline could not be sent: the rest of its macro is not sent,
 * as the macro runner stops (hw_macro.c) */
static void bg_end_macro(uint16_t group) {
    pthread_mutex_lock(&g_bg_lock);
    for (size_t b = 0; b < g_bg_len; b++) {
        if (!g_bg_queue[b].executed && g_bg_queue[b].step.macro_group == group) {
            g_bg_queue[b].executed = 1;
            HUB_LOG_WARN("Orch: step '%s' not sent: its macro stopped at an earlier step", g_bg_queue[b].step.description);
        }
    }
    pthread_mutex_unlock(&g_bg_lock);
}

/* The tail track: the tail steps that are due (at most ORCH_BG_STEPS_PER_PASS, the rest at the
 * next pass) are claimed under g_bg_lock, then sent, in queue order. When none is left the track
 * ends (sending false, if the main track has ended too). */
static void tail_track_run(uint64_t now) {
    if (g_bg_len > 0) {
        /* static: one pass at a time, and the steps stay off the thread's stack */
        static orch_step_t due;
        int any_pending = 0;
        /* the rest goes out in the next pass, after the events of these left the bus */
        for (int sent = 0;; sent++) {
            uint64_t due_target = 0;
            size_t pos = 0, len = 0;
            int found = 0;
            any_pending = 0;
            pthread_mutex_lock(&g_bg_lock);
            len = g_bg_len;
            for (size_t b = 0; b < g_bg_len; b++) {
                orch_tail_state_t ts = tail_state(&g_bg_queue[b], now);
                if (ts == ORCH_TAIL_SENT) continue;
                if (!found && sent < ORCH_BG_STEPS_PER_PASS && ts == ORCH_TAIL_DUE) {
                    due = g_bg_queue[b].step;
                    due_target = g_bg_queue[b].target_time_ms;
                    g_bg_queue[b].executed = 1;
                    pos = b;
                    found = 1;
                } else {
                    any_pending = 1;
                }
            }
            pthread_mutex_unlock(&g_bg_lock);
            if (!found) break;
            ORCH_LOG("Orch bg step %zu/%zu: %s (type=%d)", pos + 1, len, due.description, due.type);
            uint64_t start = get_now_ms();
            int due_rc = 0;
            if (!send_step(&due, 0, &due_rc)) return; /* cancelled, or a new transition took over */
            if (due_rc != 0 && due.macro_stop && due.macro_group) bg_end_macro(due.macro_group);
            /* A held step's key goes down later than planned by how late the loop reached the step
             * (another send waited its gap in this loop) and by the gap its own press waited, and
             * hw_hold.c counts the hold from key down: the steps planned after it move by both, or
             * the next one would go out before the release and end the held key (same transport). */
            if (due_rc == 0 && due.type == STEP_ACT_DEVICE_CMD && due.hold_ms > 0) {
                uint64_t late = start > due_target ? start - due_target : 0;
                uint64_t shift = late + hw_last_send_wait_ms();
                if (shift > 0) bg_shift_after(pos, shift > UINT32_MAX ? UINT32_MAX : (uint32_t)shift);
            }
        }
        if (!any_pending) {
            pthread_mutex_lock(&g_bg_lock);
            AT_SET(g_bg_len, 0);
            pthread_mutex_unlock(&g_bg_lock);
            if (g_step_state == ORCH_STEP_NONE) {
                /* the last background step went out: publish sending false */
                pthread_mutex_lock(&g_act_lock);
                set_state(g_state);
                pthread_mutex_unlock(&g_act_lock);
                if (g_recheck_current && !orch_is_busy()) {
                    g_recheck_current = 0;
                    orch_check_current_known();
                }
            }
        }
    }
}

/* Due(i), a Switched marker (the stop's: STEP_ACT_STOP_SWITCHED, or the start's): its tail steps
 * get their times; at the start's, the target becomes the current activity, Running or Idle. The
 * next step is due at the next pass. */
static void step_marker(const orch_step_t *step, uint64_t now) {
    if (step->type == STEP_ACT_STOP_SWITCHED) {
        tail_anchor(1, now);
        main_track_next();
        return;
    }
    tail_anchor(4, now);
    pthread_mutex_lock(&g_act_lock);
    strncpy(g_current_act, g_target_act, sizeof(g_current_act) - 1);
    save_current_activity(g_current_act);
    clear_activity_target();
    set_state((strcmp(g_current_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
    pthread_mutex_unlock(&g_act_lock);

    if (g_progress_cb) {
        g_progress_cb(g_target_act, g_state, (int)g_current_step + 1,
                      (int)g_queue_len, "Activity switched", 0, -1, g_cb_user_data);
    }
    main_track_next();
}

/* Due past the last step: the main track ends. An activity transition ends in its target
 * (Running or Idle, "Transition completed"), a device-power job in the activity it ran in; then
 * the request queued behind it starts. Returns 1 while something is still to be sent. */
static int sequence_end(void) {
    /* the main queue is done: empty it before the state event, so the event says whether
     * background steps are still to be sent */
    main_track_clear();
    if (g_device_job[0]) {
        /* a device-power job: no activity changed, so no "Transition completed" frame; the state
         * event below says nothing is being sent any more */
        ORCH_LOG("Orch: device %s powered %s, %d step(s) not sent", g_device_job, g_device_job_on ? "on" : "off",
                 g_failed_steps);
        if (g_failed_steps > 0) {
            HUB_LOG_WARN("Orch: %d power step(s) of device %s could not be sent", g_failed_steps, g_device_job);
        }
        g_device_job[0] = '\0';
        pthread_mutex_lock(&g_act_lock);
        set_state(g_state);
        pthread_mutex_unlock(&g_act_lock);
        if (g_recheck_current && g_bg_len == 0) {
            g_recheck_current = 0;
            orch_check_current_known();
        }
        /* a switch queued behind the job takes over the devices it powered (g_warm, kept until
         * here: switch_activity_locked() counts them as on or off), then the list ends */
        orch_start_queued();
        g_warm_n = 0;
        return (g_bg_len > 0 || g_queue_len > 0) ? 1 : 0;
    }
    pthread_mutex_lock(&g_act_lock);
    if (g_state != ORCH_STATE_RUNNING && g_state != ORCH_STATE_IDLE) {
        strncpy(g_current_act, g_target_act, sizeof(g_current_act) - 1);
        save_current_activity(g_current_act);
        set_state((strcmp(g_current_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
    } else {
        set_state(g_state); /* after a Switched marker: publishes sending false when nothing is left */
    }
    char reached[sizeof(g_current_act)];
    snprintf(reached, sizeof(reached), "%s", g_current_act);
    orch_state_t reached_state = g_state;
    pthread_mutex_unlock(&g_act_lock);
    clear_activity_target();

    if (g_progress_cb) {
        g_progress_cb(reached, reached_state, 0, 0, "Transition completed", 0, g_failed_steps, g_cb_user_data);
    }
    if (g_failed_steps > 0) {
        HUB_LOG_WARN("Orch: %d step(s) of the switch to %s could not be sent", g_failed_steps, reached);
    }
    if (g_recheck_current && g_bg_len == 0) {
        g_recheck_current = 0;
        orch_check_current_known();
    }
    orch_start_queued();
    return (g_bg_len > 0 || g_queue_len > 0) ? 1 : 0;
}

/* One pass of the machine (queue lock held once; released for each send): the held keys, then the
 * tail track, then at most one move of the main track: at Due(i) a Switched marker, or a command or
 * a delay that goes out (then Timed for its hold and delay); at Due past the last step, the end.
 * One caller at a time (the machine's thread, or a test). Returns 1 while something is still to be
 * sent. */
static int orch_tick_locked(void) {
    if (g_sender != SENDER_NONE) return 1; /* a cancel releases the held keys: it wakes the machine */
    uint64_t now = get_now_ms();
    int holding = hold_service(now);

    tail_track_run(now);

    if (g_step_state == ORCH_STEP_NONE) {
        /* a switch asked during a send while no transition ran */
        if (g_queued_act[0] && !orch_is_busy() && !g_device_job[0]) orch_start_queued();
        return (g_bg_len > 0 || g_queue_len > 0 || holding) ? 1 : 0;
    }

    if (g_step_state == ORCH_STEP_TIMED) {
        if (now < g_next_deadline_ms) return 1;
        g_step_state = ORCH_STEP_DUE; /* the hold and delay are over */
    }

    if (g_current_step < g_queue_len) {
        const orch_step_t *step = &g_queue[g_current_step];
        if (step->type == STEP_ACT_STOP_SWITCHED || step->type == STEP_ACT_SWITCHED) {
            step_marker(step, now);
            return 1;
        }
        ORCH_LOG("Orch step %zu/%zu: %s (type=%d, delay=%ums)",
               g_current_step + 1, g_queue_len, step->description, step->type, step->delay_ms);
        static orch_step_t out; /* one pass at a time (see tail_track_run()) */
        out = *step;
        int step_rc = 0;
        if (!send_step(&out, (int)g_current_step + 1, &step_rc)) return 1; /* cancelled */
        if (step_rc != 0) g_failed_steps++;
        /* a power command of a device-power job could not be sent: its device is not counted as
         * powered (a retry is not answered "running", a switch sends its power on). Only a power
         * command counts (power_cmd, set by orch_build_device_power(): by name, and for a
         * HomeAssistant device by class): a failed input after the toggle leaves the device
         * counted (the toggle went out, sending it again would switch the device back). */
        if (step_rc != 0 && g_device_job[0] && g_current_step < g_job_cmd_end && !g_job_failed &&
            step->power_cmd) {
            g_job_failed = 1;
            if (g_job_prev_had) warm_set(g_device_job, g_job_prev_on, g_job_prev_ready);
            else warm_remove(g_device_job);
            g_job_warm_idx = SIZE_MAX;
        }

        /* The delay runs from the end of the step: a send blocks for the length of its signal,
         * and counting from before it shortened the gap to the next step (two equal commands
         * then fell under the dispatcher's same-button filter and the second was dropped). */
        uint32_t delay = step->delay_ms ? step->delay_ms : 50;
        /* a stopOnError step of a macro sent inline could not be sent: the rest of the macro is
         * not sent (the macro runner stops there too), and the gap after the macro follows */
        if (step_rc != 0 && step->macro_stop && step->macro_group) {
            size_t end = g_current_step + 1;
            while (end < g_queue_len && g_queue[end].macro_group == step->macro_group) {
                HUB_LOG_WARN("Orch: step '%s' not sent: its macro stopped at an earlier step", g_queue[end].description);
                end++;
            }
            if (end > g_current_step + 1) {
                delay = g_queue[end - 1].delay_ms ? g_queue[end - 1].delay_ms : 50;
                g_current_step = end - 1;
            }
        }
        /* a held key: the delay runs from its release */
        if (step_rc == 0 && step->type == STEP_ACT_DEVICE_CMD && step->hold_ms > 0)
            delay += hw_hold_clamp_ms((long)step->hold_ms);
        main_track_wait(get_now_ms() + delay);

        if (g_progress_cb && !g_device_job[0]) {
            g_progress_cb(g_target_act, g_state, (int)g_current_step + 1,
                          (int)g_queue_len, step->description, step_rc, -1, g_cb_user_data);
        }
        /* the job's own warm-up begins: its device is ready when the warm-up ends (the commands
         * before it may have taken longer than their gaps) */
        if (g_device_job[0] && g_current_step == g_job_warm_idx) warm_set(g_device_job, 1, get_now_ms() + g_job_warm_ms);
        if (step_rc && step->input_revision) {
            while (!g_queue[g_current_step].input_end && g_current_step + 1 < g_queue_len &&
                   g_queue[g_current_step + 1].input_revision == step->input_revision)
                g_current_step++;
        }
        g_current_step++;
        /* a device-power job whose commands are out and whose warm-up has begun: an activity
         * switch queued behind it starts now and takes over the warm-up (design 0.8: a new
         * transition takes over at the next step boundary) */
        if (g_device_job[0] && g_queued_act[0]) {
            uint32_t left = 0;
            if (job_in_warmup(&left)) orch_start_queued();
        }
        return 1;
    }
    return sequence_end();
}

static int orch_compile_transition(const char *target_id) {
    orch_step_t *main_steps = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
    orch_bg_step_t *bg_steps = (orch_bg_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_bg_step_t));
    if (!main_steps || !bg_steps) {
        free(main_steps);
        free(bg_steps);
        return -1;
    }
    size_t main_count = 0, bg_count = 0;
    uint32_t sw_ms = 0, end_ms = 0;
    char cur[sizeof(g_current_act)];
    current_act_copy(cur, sizeof(cur));
    if (orch_build_steps(cur, target_id, main_steps, ORCH_MAX_STEPS, &main_count,
                         bg_steps, ORCH_MAX_STEPS, &bg_count, &sw_ms, &end_ms) != 0) {
        free(main_steps);
        free(bg_steps);
        return -1;
    }
    /* The tail of the last transition still waiting goes out first (see orch_take_pending_tail) */
    orch_step_t *all = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
    if (!all) {
        free(main_steps);
        free(bg_steps);
        return -1;
    }
    size_t tail = orch_take_pending_tail(all, ORCH_MAX_STEPS - main_count);
    memcpy(all + tail, main_steps, main_count * sizeof(orch_step_t));
    g_failed_steps = 0;
    int rc = orch_enqueue_steps(all, tail + main_count);
    if (rc == 0) {
        orch_enqueue_bg_steps(bg_steps, bg_count);
    }
    free(all);
    free(main_steps);
    free(bg_steps);
    return rc;
}

/* 1 when the run will skip the step: its command (looked up as the run does, by commandId, then
 * by name within the step's transport and plugin) names a transport or plugin the combined
 * device no longer lists */
static int step_transport_off(const orch_step_t *step) {
    if (!step->device_id[0] || !step->command_name[0]) return 0;
    return hw_device_command_transport_off_ref(step->device_id, 0,
                                               step->command_id[0] ? step->command_id : NULL,
                                               step->command_name[0] ? step->command_name : NULL,
                                               step->transport[0] ? step->transport : NULL,
                                               step->plugin[0] ? step->plugin : NULL);
}

/* 1 when the step is a Home Assistant command and no bridge is connected: the run does not send
 * it (12.4: a dry run marks it "notSent") */
static int step_ha_unconnected(const orch_step_t *step) {
    if (step->type != STEP_ACT_DEVICE_CMD || !step->device_id[0] || (!step->command_id[0] && !step->command_name[0]))
        return 0;
    if (!hw_device_command_ha_class_ref(step->device_id, 0, step->command_id[0] ? step->command_id : NULL,
                                        step->command_name[0] ? step->command_name : NULL,
                                        step->transport[0] ? step->transport : NULL,
                                        step->plugin[0] ? step->plugin : NULL, NULL, 0))
        return 0;
    return !ha_command_bridge_connected();
}

/* One step of a plan as the dry runs list it (4.3, 4.11, 4.4b); switched: name the Switched
 * markers (main steps only) */
static cJSON *step_json(const orch_step_t *step, int switched) {
    cJSON *st = cJSON_CreateObject();
    if (!st) return NULL;
    cJSON_AddStringToObject(st, "description", step->description);
    cJSON_AddNumberToObject(st, "type", (int)step->type);
    if (switched && (step->type == STEP_ACT_SWITCHED || step->type == STEP_ACT_STOP_SWITCHED)) {
        cJSON_AddStringToObject(st, "stepType", "Switched");
    }
    if (step->device_id[0]) cJSON_AddStringToObject(st, "deviceId", step->device_id);
    if (step->command_name[0]) cJSON_AddStringToObject(st, "command", step->command_name);
    /* a combined device's command whose transport is off its list: the run skips it */
    if (step->type == STEP_ACT_INPUT_UNAVAILABLE)
        cJSON_AddStringToObject(st, "notSent", step->description);
    else if (step_transport_off(step))
        cJSON_AddStringToObject(st, "notSent", "transport off");
    else if (step_ha_unconnected(step))
        cJSON_AddStringToObject(st, "notSent", HW_ERR_HA_NO_BRIDGE_TEXT);
    cJSON_AddNumberToObject(st, "delayMs", step->delay_ms);
    /* the key held before the delay runs; trueEndMs counts it */
    if (step->hold_ms > 0) cJSON_AddNumberToObject(st, "holdMs", hw_hold_clamp_ms((long)step->hold_ms));
    return st;
}

static void orch_format_preview_json(const char *target_id,
                                     const orch_step_t *steps, size_t count,
                                     const orch_bg_step_t *bg_steps, size_t bg_count,
                                     uint32_t switched_at_ms, uint32_t true_end_ms,
                                     char *preview_json, size_t preview_len) {
    if (!preview_json || preview_len == 0) return;
    cJSON *pj = cJSON_CreateObject();
    cJSON_AddStringToObject(pj, "target", target_id ? target_id : ORCH_POWEROFF_ID);
    cJSON_AddNumberToObject(pj, "switchedDurationMs", switched_at_ms);
    cJSON_AddNumberToObject(pj, "trueEndMs", true_end_ms);

    cJSON *arr = cJSON_CreateArray();
    for (size_t i = 0; i < count; i++) {
        cJSON_AddItemToArray(arr, step_json(&steps[i], 1));
    }
    cJSON_AddItemToObject(pj, "steps", arr);

    cJSON *bg_arr = cJSON_CreateArray();
    for (size_t i = 0; i < bg_count; i++) {
        cJSON *st = step_json(&bg_steps[i].step, 0);
        cJSON_AddNumberToObject(st, "relativeOffsetMs", bg_steps[i].relative_offset_ms);
        cJSON_AddNumberToObject(st, "anchorStep", bg_steps[i].anchor_step);
        cJSON_AddItemToArray(bg_arr, st);
    }
    cJSON_AddItemToObject(pj, "backgroundSteps", bg_arr);

    char *pstr = cJSON_PrintUnformatted(pj);
    if (pstr) {
        snprintf(preview_json, preview_len, "%s", pstr);
        free(pstr);
    }
    cJSON_Delete(pj);
}

static int switch_activity_locked(const char *target_activity_id, int dry_run,
                                  char *preview_json, size_t preview_len);

int orch_switch_activity(const char *target_activity_id, int dry_run,
                         char *preview_json, size_t preview_len) {
    queue_lock();
    int rc = switch_activity_locked(target_activity_id, dry_run, preview_json, preview_len);
    queue_unlock_wake();
    return rc;
}

static int switch_activity_locked(const char *target_activity_id, int dry_run,
                                  char *preview_json, size_t preview_len) {
    if (!target_activity_id || !target_activity_id[0]) return -1;
    /* an unknown id fails here, whether it would run now or be queued (a dry run keeps its
     * empty preview) */
    int known = dry_run ? 1 : activity_lookup(target_activity_id);
    if (known != 1) return known == 0 ? ORCH_ERR_UNKNOWN_ACTIVITY : -1;
    /* the queue is read and cleared by the machine (orch_start_queued) and written from the
     * request threads: the busy check and the queue update are one step under the lock */
    pthread_mutex_lock(&g_act_lock);
    /* A command goes out while no transition runs (a tail step, a held key), or a cancel releases
     * the held keys: the switch starts when that send has ended, a few ms later. A request for the
     * activity that runs changes nothing and is answered below. */
    if (!dry_run && (g_sender == SENDER_CANCEL ||
                     (g_sender == SENDER_MACHINE && !orch_is_busy() && !g_device_job[0] &&
                      strcmp(target_activity_id, g_current_act) != 0))) {
        snprintf(g_queued_act, sizeof(g_queued_act), "%s", target_activity_id);
        set_state(g_state);
        pthread_mutex_unlock(&g_act_lock);
        return 1;
    }
    if (orch_is_busy()) {
        if (dry_run) {
            pthread_mutex_unlock(&g_act_lock);
            return -2;
        }
        if (strcmp(target_activity_id, g_target_act) == 0) {
            g_queued_act[0] = '\0'; /* the running transition already goes there */
            set_state(g_state);     /* publishes the emptied queue (no event when it was empty) */
            pthread_mutex_unlock(&g_act_lock);
            return 0;
        }
        int changed = (strcmp(g_queued_act, target_activity_id) != 0);
        if (changed) {
            strncpy(g_queued_act, target_activity_id, sizeof(g_queued_act) - 1);
            g_queued_act[sizeof(g_queued_act) - 1] = '\0';
            set_state(g_state); /* same state and activity: the event carries the new queued id */
        }
        char running[32];
        snprintf(running, sizeof(running), "%s", g_target_act);
        pthread_mutex_unlock(&g_act_lock);
        if (changed) {
            printf("[*] Orch: %s requested while switching to %s, queued\n", target_activity_id, running);
            fflush(stdout);
        }
        return 1;
    }
    /* The activity the Hub is already in, and no transition runs: nothing to do. Going on cleared
     * the background queue below, so a second press right after the Switched marker dropped the
     * tail of the sequence that had just run (the input selection after a start, the devices the
     * stop tail switches off), and a power off while off sent stop_reconnect again. */
    if (!dry_run && strcmp(target_activity_id, g_current_act) == 0) {
        /* the latest request wins: a switch queued behind a device-power job is dropped */
        g_queued_act[0] = '\0';
        /* The events stay those of an empty transition (starting or stopping, then running or
         * idle): the Logitech shim answers a runactivity on them. */
        int off = (strcmp(target_activity_id, ORCH_POWEROFF_ID) == 0);
        set_state(off ? ORCH_STATE_STOPPING : ORCH_STATE_STARTING);
        write_activity_target(target_activity_id); /* a switch, as below: no Help re-send */
        /* not counted as a switch: nothing changes, so a remote's key layer stays on when a
         * client asks again for the activity that runs (an automation, a second tap) */
        clear_activity_target();
        set_state(off ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
        pthread_mutex_unlock(&g_act_lock);
        ORCH_LOG("Orch: %s is the current activity, nothing to do", target_activity_id);
        if (g_progress_cb) {
            g_progress_cb(target_activity_id, g_state, 0, 0, "Transition completed", 0, 0, g_cb_user_data);
        }
        return 0;
    }
    /* A device-power job in its warm-up: the switch takes it over now (design 0.8: a new
     * transition takes over at the next step boundary), as a request for another device does;
     * a switch queued behind a job that has just ended takes it over too. The devices the job
     * powered count as on or off: their power commands are not sent again, and the switch waits
     * the rest of a warm-up when the activity uses the device. A dry run lists what such a
     * switch sends, and touches nothing. */
    /* static: room for every device, under the queue lock (not on a request thread's stack) */
    static orch_warm_t hint[ORCH_WARM_MAX];
    size_t hint_n = 0;
    uint32_t job_left = 0;
    if (g_device_job[0] && job_in_warmup(&job_left)) {
        hint_n = dry_run ? warm_hint(hint) : job_hand_over(target_activity_id, hint);
    } else if (!dry_run && !g_device_job[0] && g_warm_n > 0) {
        /* the switch queued behind a job that has just ended (orch_tick_locked) */
        hint_n = job_hand_over(target_activity_id, hint);
    }
    /* A device-power job sends its commands: the switch waits behind it, as behind a transition
     * (the latest request wins), so the two never send at the same time and the job's steps are
     * not dropped; it starts when the job's warm-up begins (orch_tick_locked). A dry run does not
     * touch the queue. */
    if (!dry_run && g_device_job[0]) {
        int changed = (strcmp(g_queued_act, target_activity_id) != 0);
        if (changed) {
            snprintf(g_queued_act, sizeof(g_queued_act), "%s", target_activity_id);
            set_state(g_state); /* the event carries the queued id */
        }
        char job[sizeof(g_device_job)];
        snprintf(job, sizeof(job), "%s", g_device_job);
        pthread_mutex_unlock(&g_act_lock);
        if (changed) {
            printf("[*] Orch: %s requested while device %s is being powered, queued\n", target_activity_id, job);
            fflush(stdout);
        }
        return 1;
    }
    pthread_mutex_unlock(&g_act_lock);

    if (dry_run) {
        if (preview_json && preview_len > 0) {
            orch_step_t *main_steps = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
            orch_bg_step_t *bg_steps = (orch_bg_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_bg_step_t));
            if (main_steps && bg_steps) {
                size_t main_count = 0, bg_count = 0;
                uint32_t sw_ms = 0, end_ms = 0;
                char cur[sizeof(g_current_act)];
                current_act_copy(cur, sizeof(cur));
                orch_build_set_warm(hint, hint_n);
                orch_build_steps(cur, target_activity_id, main_steps, ORCH_MAX_STEPS, &main_count,
                                 bg_steps, ORCH_MAX_STEPS, &bg_count, &sw_ms, &end_ms);
                orch_build_set_warm(NULL, 0);
                orch_format_preview_json(target_activity_id, main_steps, main_count,
                                         bg_steps, bg_count, sw_ms, end_ms,
                                         preview_json, preview_len);
                /* Every switch built to another activity has its Switched marker: a plan without
                 * it could not be built (no memory for the inventories). No plan then, not an
                 * empty one (the caller answers an error). */
                if (main_count == 0 && strcmp(cur[0] ? cur : ORCH_POWEROFF_ID, target_activity_id) != 0)
                    preview_json[0] = '\0';
            }
            free(main_steps);
            free(bg_steps);
        }
        return 0;
    }

    /* busy from here on; the event follows once the steps are queued. A request queued behind
     * the transition that just ended is this one (orch_start_queued): it leaves the queue in the
     * same hold of the lock, so no reader sees the Hub between the two with nothing to do. */
    pthread_mutex_lock(&g_act_lock);
    strncpy(g_target_act, target_activity_id, sizeof(g_target_act) - 1);
    set_state_ex((strcmp(target_activity_id, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_STOPPING : ORCH_STATE_STARTING, 0);
    g_queued_act[0] = '\0';
    pthread_mutex_unlock(&g_act_lock);
    /* the target before the count: hub_rf that sees the new count and a starting state with no
     * target takes it for a Help re-send, and lets a layer come on (rf_keymap.c) */
    write_activity_target(target_activity_id);
    note_activity_switch();
    if (strcmp(target_activity_id, ORCH_POWEROFF_ID) == 0) {
        hub_send_btstack_cmd("stop_reconnect\n");
    }

    orch_build_set_warm(hint, hint_n);
    int rc = orch_compile_transition(target_activity_id);
    orch_build_set_warm(NULL, 0);
    if (rc != 0) {
        clear_activity_target();
        pthread_mutex_lock(&g_act_lock);
        set_state((strcmp(g_current_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
        write_activity_mirror(g_current_act);
        pthread_mutex_unlock(&g_act_lock);
        return -1;
    }

    if (g_queue_len == 0) {
        pthread_mutex_lock(&g_act_lock);
        /* nothing to send: still publish starting (or stopping) before running (or idle), so a
         * client waiting for the end of the transition sees it, as for any other request */
        set_state(g_state);
        strncpy(g_current_act, g_target_act, sizeof(g_current_act) - 1);
        save_current_activity(g_current_act);
        clear_activity_target();
        set_state((strcmp(g_current_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
        pthread_mutex_unlock(&g_act_lock);

        if (g_progress_cb) {
            g_progress_cb(g_target_act, g_state, 0, 0, "Transition completed", 0, 0, g_cb_user_data);
        }
        return 0;
    }

    pthread_mutex_lock(&g_act_lock);
    set_state(g_state); /* starting or stopping, with sending true */
    pthread_mutex_unlock(&g_act_lock);

    if (g_progress_cb) {
        g_progress_cb(g_target_act, g_state, 0, (int)g_queue_len, "Starting switch...", 0, -1, g_cb_user_data);
    }
    return 0;
}

int orch_power_off(int dry_run, char *preview_json, size_t preview_len) {
    return orch_switch_activity(ORCH_POWEROFF_ID, dry_run, preview_json, preview_len);
}

int orch_power_off_if_in(const char *act_id) {
    if (!act_id || !act_id[0] || strcmp(act_id, ORCH_POWEROFF_ID) == 0) return -3;
    /* The queue lock serializes every switch: no other can start between the check and the
     * power off */
    queue_lock();
    pthread_mutex_lock(&g_act_lock);
    const char *where = orch_is_busy() ? g_target_act : g_current_act;
    int here = strcmp(where, act_id) == 0 && (!g_queued_act[0] || strcmp(g_queued_act, act_id) == 0);
    pthread_mutex_unlock(&g_act_lock);
    int rc = here ? switch_activity_locked(ORCH_POWEROFF_ID, 0, NULL, 0) : -3;
    queue_unlock_wake();
    return rc;
}

/* The latest end of a warm-up still running, of a device other than skip (NULL: any); 0: none.
 * An entry stays until the list ends, also once its warm-up is over (a switch that takes the job
 * over still counts the device as on), and the ready time of the running job's own device is set
 * again when its warm-up begins (the commands can take longer than planned). Queue lock held. */
static uint64_t warm_last_ready(uint64_t now, const char *skip) {
    uint64_t last = 0;
    for (size_t i = 0; i < g_warm_n; i++) {
        if (g_warm[i].on && g_warm[i].ready_ms > now && g_warm[i].ready_ms > last &&
            !(skip && strcmp(g_warm[i].id, skip) == 0))
            last = g_warm[i].ready_ms;
    }
    return last;
}

static int warm_find(const char *id) {
    for (size_t i = 0; i < g_warm_n; i++) {
        if (strcmp(g_warm[i].id, id) == 0) return (int)i;
    }
    return -1;
}

static void warm_remove(const char *id) {
    int i = warm_find(id);
    if (i < 0) return;
    g_warm[i] = g_warm[--g_warm_n];
}

static void warm_set(const char *id, int on, uint64_t ready_ms) {
    int i = warm_find(id);
    if (i < 0 && g_warm_n < ORCH_WARM_MAX) i = (int)g_warm_n++;
    if (i < 0) return;
    snprintf(g_warm[i].id, sizeof(g_warm[i].id), "%s", id);
    g_warm[i].on = on;
    g_warm[i].ready_ms = on ? ready_ms : 0;
}

/* The time the running job still runs: what is left of the step that runs, and every step after
 * it. Queue lock held. */
static uint32_t job_left_ms(void) {
    uint64_t left = 0, now = get_now_ms();
    if (g_step_state == ORCH_STEP_TIMED && g_next_deadline_ms > now) left += g_next_deadline_ms - now;
    for (size_t i = g_current_step; i < g_queue_len; i++) {
        left += (g_queue[i].delay_ms ? g_queue[i].delay_ms : 50) + g_queue[i].hold_ms;
    }
    return left > UINT32_MAX ? UINT32_MAX : (uint32_t)left;
}

/* The running device-power job has sent its commands and only waits the warm-up of a device it
 * (or a job it took over) powered on: the step that runs is a warm-up step and every step after it
 * is a delay, and a device's warm-up is not over. A job that waits out its own sequence's delay (a
 * power off ending with a Delay) is not in a warm-up, also while another device warms up.
 * *left_ms: the time the job still runs. Queue lock held. */
static int job_in_warmup(uint32_t *left_ms) {
    if (!g_device_job[0] || g_current_step == 0 || g_current_step > g_queue_len) return 0;
    /* the step that runs is one of the job's own steps (a closing Delay included) */
    if (g_current_step - 1 < g_job_warm_from) return 0;
    for (size_t i = g_current_step - 1; i < g_queue_len; i++) {
        if (g_queue[i].type != STEP_ACT_DELAY) return 0;
    }
    if (!warm_last_ready(get_now_ms(), NULL)) return 0;
    *left_ms = job_left_ms();
    return 1;
}

/* A switch takes over the running job in its warm-up (the job ends now: its remaining delays are
 * dropped when the switch's steps are queued), or the job that has just ended: the switch counts
 * the devices the job (and the jobs it took over) powered as on, with the rest of their warm-up,
 * or as off. Fills hint (the builder's list). Queue lock held. */
static size_t warm_hint(orch_warm_t *hint) {
    uint64_t now = get_now_ms();
    size_t n = 0;
    for (size_t i = 0; i < g_warm_n && n < ORCH_WARM_MAX; i++, n++) {
        snprintf(hint[n].device_id, sizeof(hint[n].device_id), "%.31s", g_warm[i].id);
        hint[n].off = !g_warm[i].on;
        hint[n].rest_ms = g_warm[i].on && g_warm[i].ready_ms > now ? (uint32_t)(g_warm[i].ready_ms - now) : 0;
    }
    return n;
}

/* The caller of a device-power request: the calling thread's context (none: the API) */
static void caller_take(orch_caller_t *c) {
    const ha_send_ctx_t *x = g_ha_ctx;
    c->set = 1;
    c->origin = (uint8_t)(x ? x->origin : HA_ORIGIN_API);
    c->route = (uint8_t)(x ? x->route : HA_ORIGIN_API);
    c->mqtt_login = (uint8_t)(x && x->mqtt_login);
}

/* The first Home Assistant step of a device-power job that the caller (the calling thread's
 * context) may not send, as a direct command from its route would be refused (12.1: port 8088,
 * authentication off, MQTT without a broker login): its result, else 0. The other refusals (no
 * bridge, not exported, a value) are the run's, as for an activity's step: the job sends its other
 * steps and counts that one as not sent. */
static int caller_refusal(const orch_step_t *steps, size_t n) {
    for (size_t i = 0; i < n; i++) {
        const orch_step_t *s = &steps[i];
        if (s->type != STEP_ACT_DEVICE_CMD || !s->device_id[0] || (!s->command_id[0] && !s->command_name[0])) continue;
        int rc = hw_device_command_ha_check_ref(s->device_id, 0, s->command_id[0] ? s->command_id : NULL,
                                                s->command_name[0] ? s->command_name : NULL,
                                                s->transport[0] ? s->transport : NULL, s->plugin[0] ? s->plugin : NULL);
        if (rc == HW_ERR_HA_AUTH_OFF || rc == HW_ERR_HA_MQTT_LOGIN || rc == HW_ERR_HA_LEGACY) return rc;
    }
    return 0;
}

static size_t job_hand_over(const char *activity_id, orch_warm_t *hint) {
    size_t n = warm_hint(hint);
    if (g_device_job[0]) {
        ORCH_LOG("Orch: device %s powered %s, %d step(s) not sent; activity %s takes over its warm-up",
                 g_device_job, g_device_job_on ? "on" : "off", g_failed_steps, activity_id);
    } else {
        ORCH_LOG("Orch: activity %s takes over the devices the device-power job powered", activity_id);
    }
    for (size_t i = 0; i < n; i++) {
        if (hint[i].off) ORCH_LOG("Orch: device %s counted as off", hint[i].device_id);
        else ORCH_LOG("Orch: device %s counted as on, %u ms of its warm-up left", hint[i].device_id, hint[i].rest_ms);
    }
    g_device_job[0] = '\0';
    g_job_id = 0;
    g_warm_n = 0;
    return n;
}

int orch_power_device(const char *device_id, int on, int dry_run, orch_device_power_info_t *info,
                      cJSON **steps_out) {
    return orch_power_device_ex(device_id, on, dry_run, info, steps_out, 1);
}

int orch_power_device_ex(const char *device_id, int on, int dry_run, orch_device_power_info_t *info,
                         cJSON **steps_out, int use_state) {
    if (steps_out) *steps_out = NULL;
    if (!info) return -1;
    memset(info, 0, sizeof(*info));
    if (!device_id || !device_id[0]) return -1;
    orch_step_t *steps = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
    if (!steps) return -1;
    queue_lock();
    size_t n = 0;
    /* The device of the running job, or one that job (or a job it took over) powered: the state
     * can still show what was before the job's commands (a probe lags 10 to 20 s), so it leaves
     * nothing out here; the rules below decide (running, 409, takeover). */
    int in_job = g_device_job[0] && (strcmp(g_device_job, device_id) == 0 || warm_find(device_id) >= 0);
    int rc = orch_build_device_power(device_id, on, steps, ORCH_MAX_STEPS, &n, info, use_state && !in_job);
    if (rc == 0) info->step_count = n;
    /* the job's Home Assistant steps go out with the request's origin and route (12.4), and the
     * request is refused where a direct command from there would be (12.1); a dry run sends
     * nothing and answers at any time */
    orch_caller_t caller;
    caller_take(&caller);
    for (size_t i = 0; rc == 0 && i < n; i++) steps[i].caller = caller;
    if (rc == 0 && !dry_run && n > 0) {
        info->refused = caller_refusal(steps, n);
        if (info->refused) {
            ORCH_LOG("Orch: power %s device %s refused: a Home Assistant step its caller may not send (%d)",
                     on ? "on" : "off", device_id, info->refused);
            rc = -6;
        }
    }
    /* the device's own steps and warm-up, before a wait for another device's warm-up is added */
    uint32_t own_duration = info->duration_ms;
    size_t own_steps = n;
    uint32_t takeover_ms = 0;
    char prev_job[sizeof(g_device_job)] = "";
    int prev_on = 0;
    /* A request that sends nothing answers at any time, as a dry run does */
    if (rc == 0 && !dry_run && n > 0) {
        pthread_mutex_lock(&g_act_lock);
        uint64_t now = get_now_ms();
        int wi = g_device_job[0] ? warm_find(device_id) : -1;
        int full = wi < 0 && g_warm_n >= ORCH_WARM_MAX;
        /* the running job's own device, which the job does not count (it sends none of the
         * device's power steps: an always-on device's link close) */
        int own_same = wi < 0 && g_device_job[0] && strcmp(g_device_job, device_id) == 0 && g_device_job_on == on &&
                       !g_job_failed;
        if ((wi >= 0 && g_warm[wi].on == on) || own_same) {
            /* The device already goes that way in the running job, or a job it took over powered
             * it that way (a power command that could not be sent does not count): nothing is
             * sent again, a second toggle would switch it back. The answer names that job. */
            info->running = 1;
            info->job_id = g_job_id;
            info->step_count = 0;
            info->duration_ms = job_left_ms();
            info->reason[0] = '\0';
        } else if (g_device_job[0] && !g_queued_act[0] && !full && job_in_warmup(&takeover_ms)) {
            /* Refused, not queued, while something else sends: the job would interleave with a
             * switch's or Help's commands, and a second job would drop the first one's steps. A
             * job in its warm-up gives way: the new job's commands go out at once and it lasts as
             * long as the warm-up still has to run, as an activity sends every device's power
             * commands and then waits for the longest warm-up. The job's own device asked the
             * other way (off during its warm-up) takes it over too: its warm-up is no longer
             * waited for. Not while an activity switch waits behind the job: that switch goes
             * next (the machine starts it as soon as the warm-up begins). */
            snprintf(prev_job, sizeof(prev_job), "%s", g_device_job);
            prev_on = g_device_job_on;
            uint64_t ready = warm_last_ready(now, device_id);
            takeover_ms = ready > now ? (uint32_t)(ready - now) : 0;
        } else if (g_device_job[0]) {
            snprintf(info->busy, sizeof(info->busy), "device_power");
            snprintf(info->busy_id, sizeof(info->busy_id), "%s", g_device_job);
            rc = -2;
        } else if (orch_is_busy() || orch_is_sending()) {
            snprintf(info->busy, sizeof(info->busy), "activity_switch");
            snprintf(info->busy_id, sizeof(info->busy_id), "%s", orch_is_busy() ? g_target_act : g_current_act);
            rc = -2;
        }
        pthread_mutex_unlock(&g_act_lock);
        if (rc == 0 && prev_job[0]) {
            ORCH_LOG("Orch: device %s powered %s, %d step(s) not sent; device %s takes over its warm-up (%u ms left)",
                     prev_job, prev_on ? "on" : "off", g_failed_steps, device_id, takeover_ms);
            /* the new job lasts no shorter than the warm-up still to run: its own warm-up is
             * lengthened, or a wait for that warm-up is added after its steps */
            uint32_t own_warm = info->warmup_ms;
            uint32_t before = info->duration_ms - own_warm;
            uint32_t need = takeover_ms > before ? takeover_ms - before : 0;
            if (own_warm && need > own_warm) {
                orch_step_t *last = &steps[n - 1];
                info->duration_ms += need - own_warm;
                last->delay_ms = need;
                snprintf(last->description, sizeof(last->description), "Warmup delay %ums", need);
            } else if (!own_warm && need > 0 && n < ORCH_MAX_STEPS) {
                memset(&steps[n], 0, sizeof(steps[n]));
                steps[n].type = STEP_ACT_DELAY;
                steps[n].delay_ms = need;
                snprintf(steps[n].description, sizeof(steps[n].description),
                         "Wait for the warm-up of the devices powered on before: %ums", need);
                info->duration_ms += need;
                n++;
                info->step_count = n;
            }
        }
        if (rc == 0 && !info->running) {
            g_failed_steps = 0;
            orch_enqueue_steps(steps, n);
            utf8_copy(g_job_request_id, sizeof(g_job_request_id), g_ha_ctx ? g_ha_ctx->request_id : NULL);
            snprintf(g_device_job, sizeof(g_device_job), "%s", device_id);
            g_device_job_on = on;
            g_job_id = ++g_job_seq;
            if (g_job_id == 0) g_job_id = ++g_job_seq;
            info->job_id = g_job_id;
            /* its own warm-up ends with its own steps (before any wait added for another's); the
             * machine sets the exact time when the warm-up step begins */
            g_job_warm_idx = SIZE_MAX;
            g_job_warm_ms = 0;
            g_job_warm_from = (on && info->warmup_ms) ? own_steps - 1 : own_steps;
            g_job_cmd_end = info->power_steps;
            g_job_failed = 0;
            int pi = warm_find(device_id);
            g_job_prev_had = pi >= 0;
            g_job_prev_on = pi >= 0 ? g_warm[pi].on : 0;
            g_job_prev_ready = pi >= 0 ? g_warm[pi].ready_ms : 0;
            /* the device goes this way in the job; a power on's ready time is planned from the gaps
             * and set again when its warm-up begins. Only when the job sends some of the device's
             * power steps: a job that only closes the Bluetooth link (an always-on device) does
             * not count it as off, and a switch still sends its power off. */
            if (info->power_steps > 0)
                warm_set(device_id, on, on && info->warmup_ms ? get_now_ms() + own_duration : 0);
            if (on && info->warmup_ms) {
                g_job_warm_idx = own_steps - 1;
                g_job_warm_ms = info->warmup_ms;
            }
            ORCH_LOG("Orch: power %s device %s, %zu step(s), %u ms (job %u)", on ? "on" : "off", device_id, n,
                     info->duration_ms, g_job_id);
            pthread_mutex_lock(&g_act_lock);
            set_state(g_state); /* same activity and state: the event carries sending true */
            pthread_mutex_unlock(&g_act_lock);
        }
    }
    queue_unlock_wake();
    if (rc == 0 && steps_out) {
        cJSON *arr = cJSON_CreateArray();
        for (size_t i = 0; arr && !info->running && i < n; i++) cJSON_AddItemToArray(arr, step_json(&steps[i], 1));
        *steps_out = arr;
    }
    free(steps);
    return rc;
}

static void note_toggle(const orch_step_t *s, orch_toggle_t *toggles, size_t max, size_t *n) {
    for (size_t i = 0; i < *n; i++) {
        if (strcmp(toggles[i].device_id, s->device_id) == 0) return;
    }
    if (*n >= max) return;
    snprintf(toggles[*n].device_id, sizeof(toggles[*n].device_id), "%s", s->device_id);
    snprintf(toggles[*n].command, sizeof(toggles[*n].command), "%s", s->command_name);
    (*n)++;
}

/* What Help does with one step (docs/ACTIVITY_FSM_DESIGN.md 10 and 5.3): 1 keep it, 0 leave it
 * out. A power-on step follows the device state; the first one of each device is listed in
 * devices with that state and the action. */
static int help_keep_step(const struct ir_inventory *inv, const orch_step_t *s, orch_toggle_t *toggles,
                          size_t max_toggles, size_t *toggle_count, orch_help_device_t *devices,
                          size_t max_devices, size_t *device_count) {
    int kind = orch_step_power_on_kind(inv, s);
    if (kind == ORCH_POWER_NONE) return 1;
    char state[8];
    orch_device_power_state(s->device_id, state, sizeof(state));
    orch_help_action_t action;
    if (strcmp(state, "on") == 0) action = ORCH_HELP_SKIPPED;
    else if (kind == ORCH_POWER_TOGGLE && strcmp(state, "off") != 0) action = ORCH_HELP_ASK;
    else action = ORCH_HELP_SENT;
    if (action == ORCH_HELP_ASK) note_toggle(s, toggles, max_toggles, toggle_count);
    if (action == ORCH_HELP_SKIPPED)
        printf("[*] Orch: Help leaves out %s of device %s: its state says on\n", s->command_name, s->device_id);
    size_t i = 0;
    while (devices && i < *device_count && strcmp(devices[i].device_id, s->device_id) != 0) i++;
    if (devices && i == *device_count && i < max_devices) {
        orch_help_device_t *d = &devices[i];
        memset(d, 0, sizeof(*d));
        snprintf(d->device_id, sizeof(d->device_id), "%s", s->device_id);
        snprintf(d->command, sizeof(d->command), "%s", s->command_name);
        snprintf(d->power, sizeof(d->power), "%s", state);
        d->action = action;
        (*device_count)++;
    }
    return action == ORCH_HELP_SENT;
}

static int repair_activity_locked(const char *act_id, int dry_run, orch_toggle_t *toggles, size_t max_toggles,
                                  size_t *toggle_count, orch_help_device_t *devices, size_t max_devices,
                                  size_t *device_count, char *preview_json, size_t preview_len);

int orch_repair_activity(const char *act_id, int dry_run, orch_toggle_t *toggles, size_t max_toggles,
                         size_t *toggle_count, orch_help_device_t *devices, size_t max_devices,
                         size_t *device_count, char *preview_json, size_t preview_len) {
    queue_lock();
    int rc = repair_activity_locked(act_id, dry_run, toggles, max_toggles, toggle_count, devices, max_devices,
                                    device_count, preview_json, preview_len);
    queue_unlock_wake();
    return rc;
}

static int repair_activity_locked(const char *act_id, int dry_run, orch_toggle_t *toggles, size_t max_toggles,
                                  size_t *toggle_count, orch_help_device_t *devices, size_t max_devices,
                                  size_t *device_count, char *preview_json, size_t preview_len) {
    *toggle_count = 0;
    if (device_count) *device_count = 0;
    if (!device_count) max_devices = 0;
    size_t dummy_devices = 0;
    if (!device_count) device_count = &dummy_devices;
    if (!act_id || !act_id[0] || strcmp(act_id, ORCH_POWEROFF_ID) == 0) return -3;
    if (!dry_run) {
        if (orch_is_busy() || g_device_job[0] || g_sender == SENDER_CANCEL) return -2;
        pthread_mutex_lock(&g_act_lock);
        int running = (strcmp(g_current_act, act_id) == 0);
        pthread_mutex_unlock(&g_act_lock);
        if (!running) return -3;
    }

    orch_step_t *main_steps = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
    orch_bg_step_t *bg_steps = (orch_bg_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_bg_step_t));
    size_t main_count = 0, bg_count = 0;
    uint32_t sw_ms = 0, end_ms = 0;
    if (!main_steps || !bg_steps ||
        orch_build_steps(ORCH_POWEROFF_ID, act_id, main_steps, ORCH_MAX_STEPS, &main_count,
                         bg_steps, ORCH_MAX_STEPS, &bg_count, &sw_ms, &end_ms) != 0) {
        free(main_steps);
        free(bg_steps);
        return -1;
    }

    /* the devices, for their power commands (a toggle is known by its power sequences too) */
    struct ir_inventory *inv = (struct ir_inventory *)calloc(1, sizeof(*inv));
    if (!inv) {
        free(main_steps);
        free(bg_steps);
        return -1;
    }
    int has_inv = (load_ir_inventory(inv) == 0);
    const struct ir_inventory *pinv = has_inv ? inv : NULL;
    size_t m = 0, b = 0;
    /* Help's steps: a Home Assistant command goes out with origin repair (12.4) */
    for (size_t i = 0; i < main_count; i++) main_steps[i].repair = 1;
    for (size_t i = 0; i < bg_count; i++) bg_steps[i].step.repair = 1;
    for (size_t i = 0; i < main_count; i++) {
        if (help_keep_step(pinv, &main_steps[i], toggles, max_toggles, toggle_count, devices, max_devices,
                           device_count))
            main_steps[m++] = main_steps[i];
    }
    for (size_t i = 0; i < bg_count; i++) {
        if (help_keep_step(pinv, &bg_steps[i].step, toggles, max_toggles, toggle_count, devices, max_devices,
                           device_count))
            bg_steps[b++] = bg_steps[i];
    }
    if (has_inv) free_ir_inventory(inv);
    free(inv);

    if (dry_run) {
        orch_format_preview_json(act_id, main_steps, m, bg_steps, b, sw_ms, end_ms, preview_json, preview_len);
    } else if (m > 0 || b > 0) {
        /* the tail of the last transition still waiting goes out first, as for a switch */
        orch_step_t *all = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
        size_t tail = all ? orch_take_pending_tail(all, ORCH_MAX_STEPS - m) : 0;
        if (all) memcpy(all + tail, main_steps, m * sizeof(orch_step_t));
        m += tail;
        strncpy(g_target_act, act_id, sizeof(g_target_act) - 1);
        g_failed_steps = 0;
        orch_enqueue_steps(all ? all : main_steps, m);
        orch_enqueue_bg_steps(bg_steps, b);
        free(all);
        /* The queue returns to RUNNING after its last main step; with none, stay RUNNING. Set
         * after the steps are queued, so the event carries sending true. */
        set_state(m > 0 ? ORCH_STATE_STARTING : g_state);
        if (g_progress_cb) {
            g_progress_cb(g_target_act, g_state, 0, (int)m, "Help: re-sending the activity's commands", 0, -1, g_cb_user_data);
        }
    }
    free(main_steps);
    free(bg_steps);
    return 0;
}

/* ---- the machine's thread ---------------------------------------------------------------------- */

/* The deepest paths take about 60 KB: the build of a queued switch (its step lists are on the heap)
 * and the encoder of an infrared command */
#define ORCH_THREAD_STACK (128 * 1024)
/* The events of a pass (at most ORCH_BG_STEPS_PER_PASS tail steps and one main step) must fit in
 * the bus' ring with what waits there: with more than this waiting, the machine lets the main loop
 * empty it first (docs/API.md 14.6) */
#define ORCH_BUS_WAITING_MAX 16
#define ORCH_BUS_WAIT_MS 10

static pthread_t g_thread;
static int g_thread_on;   /* started (the thread that starts and stops it) */
static int g_thread_stop; /* g_wake_lock */
static unsigned (*g_bus_waiting)(void);

/* The time of the machine's next move, 0 when it has none (queue lock held) */
static uint64_t next_move_ms(uint64_t now) {
    uint64_t next = 0;
#define ORCH_SOONER(t) do { uint64_t t_ = (t); if (!next || t_ < next) next = t_; } while (0)
    if (g_sender != SENDER_NONE) return 0; /* the end of a cancel's sends wakes it */
    if (g_release_held && hold_active()) return now;
    for (int i = 0; i < ORCH_MAX_HOLDS; i++) {
        if (g_held[i].active) ORCH_SOONER(hw_hold_next_ms(&g_held[i]));
    }
    pthread_mutex_lock(&g_bg_lock);
    for (size_t b = 0; b < g_bg_len; b++) {
        if (!g_bg_queue[b].executed && g_bg_queue[b].target_time_ms) ORCH_SOONER(g_bg_queue[b].target_time_ms);
    }
    pthread_mutex_unlock(&g_bg_lock);
    if (g_step_state == ORCH_STEP_DUE) ORCH_SOONER(now);
    if (g_step_state == ORCH_STEP_TIMED) ORCH_SOONER(g_next_deadline_ms);
#undef ORCH_SOONER
    return next;
}

static void *orch_thread(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_wake_lock);
        unsigned seen = g_wake_seq;
        int stop = g_thread_stop;
        pthread_mutex_unlock(&g_wake_lock);
        if (stop) break;
        uint64_t next;
        if (g_bus_waiting && g_bus_waiting() > ORCH_BUS_WAITING_MAX) {
            next = get_now_ms() + ORCH_BUS_WAIT_MS;
        } else {
            orch_tick();
            queue_lock();
            next = next_move_ms(get_now_ms());
            queue_unlock();
        }
        /* to the next move, or to the next request: one that came since "seen" counts */
        struct timespec until;
        until.tv_sec = (time_t)(next / 1000);
        until.tv_nsec = (long)(next % 1000) * 1000000L;
        pthread_mutex_lock(&g_wake_lock);
        while (g_wake_seq == seen && !g_thread_stop) {
            if (!next) pthread_cond_wait(&g_wake_cond, &g_wake_lock);
            else if (pthread_cond_timedwait(&g_wake_cond, &g_wake_lock, &until) != 0) break;
        }
        pthread_mutex_unlock(&g_wake_lock);
    }
    return NULL;
}

int orch_thread_start(unsigned (*bus_waiting)(void)) {
    if (g_thread_on) return 0;
    queue_lock(); /* the condition variable exists from here on */
    queue_unlock();
    g_bus_waiting = bus_waiting;
    g_thread_stop = 0;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, ORCH_THREAD_STACK);
    int rc = pthread_create(&g_thread, &attr, orch_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0) return -1;
    g_thread_on = 1;
    return 0;
}

void orch_thread_stop(void) {
    if (!g_thread_on) return;
    pthread_mutex_lock(&g_wake_lock);
    g_thread_stop = 1;
    pthread_cond_signal(&g_wake_cond);
    pthread_mutex_unlock(&g_wake_lock);
    pthread_join(g_thread, NULL);
    g_thread_on = 0;
    /* the keys a cancel left to the thread's last send */
    queue_lock();
    hold_service(get_now_ms());
    queue_unlock();
}
