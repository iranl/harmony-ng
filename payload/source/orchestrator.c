#include "orchestrator.h"
#include "hub_events.h"
#include "utf8_cut.h"
#include "orchestrator_queue.h"
#include "hw_action.h"
#include "ha_command.h"
#include "step_value.h"
#include "step_contract.h"
#include "device_state.h"
#include "device_command.h"
#include "cJSON.h"
#include "config_store.h"
#include "config_sanitize.h" /* DEVICE_INPUTS_MAX */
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
static int switch_activity_locked(const char *target_activity_id, int dry_run, char *preview_json, size_t preview_len);

static orch_state_t g_state = ORCH_STATE_IDLE;
static char g_current_act[32] = ORCH_POWEROFF_ID;
static char g_target_act[32] = ORCH_POWEROFF_ID;
static pthread_mutex_t g_act_lock = PTHREAD_MUTEX_INITIALIZER;

/* Activities side by side (orch_set_parallel()). g_side: the one that runs beside the current one, ""
 * none; g_act_lock, as g_current_act. The rest is of the transition that runs, or that ended on the way
 * (transition_left()), queue lock: */
static int g_parallel;
static char g_side[32];
static int g_beside;       /* it starts its target beside the current activity, whose devices it leaves alone */
static int g_side_ends;    /* the activity beside ends with it too */
static int g_queued_after; /* the queued request waits for its end, and for its tail */
static int g_queued_all;   /* ... and is a power off of all */
static int g_off_all;      /* orch_power_off_all(), for its own call */
/* What a request means while activities can run side by side (side_look()) */
typedef struct {
    int after;     /* wait for the end of the transition that runs, and of its tail */
    int done;      /* nothing to do: what runs ends there already */
    int go;        /* not the request that runs already, though its target is the same (a power off of all) */
    int swap;      /* the activity beside becomes the current one first */
    int select;    /* and that is all */
    int beside;    /* g_beside, g_side_ends of the new transition */
    int side_ends;
} side_t;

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
/* g_wake_cond exists, for a thread that signals it without the queue lock */
static void queue_lock_ready(void) {
    pthread_once(&g_queue_lock_once, queue_lock_init);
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

/* A start or power off asked while a command goes out, or in the middle of an input menu walk or of
 * a device-power job's commands: it takes over at the next step boundary (at_boundary()), a few ms
 * later for one command. One slot, the latest request wins (the user's last word), the running
 * target is never queued. */
static char g_queued_act[32];

/* A device-power job (POST /api/device-power, orch_power_device): the device whose power steps
 * the main queue runs, "" when the queue runs an activity's (or nothing). It runs in the activity
 * the Hub is in and changes neither the activity nor the state: an activity switch asked while
 * it sends its commands waits behind them (g_queued_act), one asked during its closing wait takes
 * over, Help and another device-power job are refused. No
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
static int g_job_sent; /* a power command of it went out */
static int g_job_again; /* it only sends a device's input command again (early_start()) */
/* what g_warm had for the running job's device before this job (a job it took over powered it):
 * put back when its power command could not be sent, so the device keeps what the chain counted
 * (a power off that failed during the warm-up of its power on leaves it counted as on) */
static int g_job_prev_had;
static int g_job_prev_on;
static uint64_t g_job_prev_ready;
static int g_job_prev_discrete;
static int g_job_prev_old;
static int g_job_prev_asked;
/* how the running job's device counts once its commands are out: as asked, but for a toggle to a device
 * that already counted that way (orch_power_device_ex()) */
static int g_job_leaves;
static uint32_t g_job_up; /* the warm-up its power command begins when the device is on after it, 0: none */
static int g_job_toggles; /* a power toggle is among its commands (orch_device_power_info_t) */
/* The devices the Hub knows to be on or off, whatever the current activity says: those the running
 * device-power job and the jobs it took over have powered, and those the running transition (or
 * its waiting tail) switches. On (ready_ms: the end of its warm-up, 0 without one) or off (ready_ms:
 * its power off went out during the warm-up, which ends then; a device can ignore it while it
 * starts, so it is sent once more, orch_step_t.off_again, and ready_ms stays until that is out; it
 * also stays after one that is confirmed, which is not sent again: the builder looks at that).
 * A job is in its warm-up while a device's warm-up is not over and only warm-up delays are left. A
 * request for another device takes over a job in its warm-up; the switch that takes a job over
 * counts these devices as on or off, so their power steps are not sent again. Only a job that sends
 * some of its device's power steps lists it (not one that only closes the Bluetooth link).
 * A transition lists every device it switches (seq): as it was when the transition began (a device
 * to be switched on is off, one to be switched off is on), and the other way once its power
 * command went out; link: its Bluetooth link is still to be closed. So a transition that takes over
 * is built from the devices that are on. Cleared when nothing is left to send, unless the transition
 * ended on the way or a device-power job ended (g_left_act). learned: found out after the plan that
 * runs was built, by a refusal (power_undo()) or a Help answer: a toggle of that plan can be one too
 * many (toggle_left_out()).
 * by_state: known from the device state alone, no command of the Hub made it so (orch_warm_t).
 * job_state: a device-power job left out its warm-up because the state said on, which can be late: a
 * switch does not take that for granted (warm_hint()).
 * old: from before the running job, or the job ended by itself (not a cancelled one). discrete: a device-power job switched it
 * without a toggle. Both: hours can have passed, and the command does no harm, so a switch sends it
 * again (warm_hint()).
 * asked: the way (ORCH_ASKED()) a device-power job asked it to go, 0: not known from one. on is the other
 * way after a job whose toggle went to a device that an earlier job had switched that way already. up_ms: the
 * end of the warm-up that the last job (job, its id) began if the device is on after it, also while it counts
 * as off: the refusal of an older toggle can still say that it is on (power_undo()).
 * Room for every device (ORCH_WARM_MAX): a device is listed once and none is dropped. Queue lock. */
static struct {
    char id[32];
    uint64_t ready_ms;
    int on;
    uint8_t seq;
    uint8_t link;
    uint8_t learned;
    uint8_t by_state;
    uint8_t job_state;
    uint8_t old;
    uint8_t discrete;
    uint8_t asked;
    uint32_t job;
    uint64_t up_ms;
} g_warm[ORCH_WARM_MAX];
#define ORCH_ASKED(on) ((uint8_t)((on) ? 1 : 2))
static size_t g_warm_n;
/* The Hub's last power command to each device: when it went out (CLOCK_MONOTONIC). Kept across
 * transitions, in RAM. Only the steps of activities, Help and device-power jobs; which device state
 * counts after a command, whoever sent it, is device_state_view()'s matter. Queue lock. */
static struct {
    char id[32];
    uint64_t ms;
    unsigned fixed; /* the step token of the last discrete one, or of what else said how the device is
                     * (power_known()): the failure of an older command changes nothing (power_undo()) */
} g_power_cmd[ORCH_WARM_MAX];
static size_t g_power_cmd_n;
/* How many steps of the current activity's stop sequence the running transition, and those it took
 * over, sent (ORCH_STOP_ALL: its Switched marker was reached, the rest is the tail) */
static int g_stop_done;
/* The last transition ended on the way, by a failed step or a cancel: where it went, "" when none did.
 * Also after a device-power job, cancelled or not: the activity it ran in.
 * What it switched stays known (g_warm, g_stop_done), and the next request is built as a takeover
 * from it: no power toggle twice, and a power off reaches what is on. g_left_tail: it was only its
 * tail, or Help, or such a job: the Hub is in that activity, and asking for it again has nothing to do.
 * Queue lock. */
static char g_left_act[32];
static int g_left_tail;
static uint64_t g_left_ms; /* when */
static uint64_t get_now_ms(void);
static void left_set(const char *activity_id, int tail) {
    g_left_ms = get_now_ms();
    snprintf(g_left_act, sizeof(g_left_act), "%s", activity_id);
    g_left_tail = tail;
}
static int transition_left(void) { return g_left_act[0] && !g_left_tail; }
static int job_in_warmup(uint32_t *left_ms);
static void job_power_failed(void);
static int tail_waiting(void);
static int job_commands_out(void);
static void job_count(const char *dev, uint32_t job, uint64_t up_ms);
static void job_warm_exact(void);
static int at_boundary(void);
static int other_runs(void);
static void running_json(int parallel, const char *cur, const char *side, cJSON *to);
static void side_copy(char *buf, size_t len);
static int warm_find(const char *id);
static int warm_set(const char *id, int on, uint64_t ready_ms);
static void warm_remove(const char *id);
static void warm_learn(const char *id, int on, uint64_t ready_ms);
static size_t warm_hint(orch_warm_t *hint);
static void job_hand_over(const char *activity_id);
static void step_power_sent(const orch_step_t *step, unsigned token, uint32_t job);
static void power_known(const char *dev);
static void warm_end(void);
static void warm_old(void);
static void if_start_drop(void);
static void if_forget(void);
static int early_waits(uint64_t *next);
static void early_steps_drop(void);
static void early_look(uint64_t now);
static int early_start(void);

/*
 * The activity transition as a state machine (docs/ACTIVITY_FSM_DESIGN.md 3). The activity's
 * state is g_state: Idle and Running between transitions, Starting or Stopping (by the target)
 * while one runs. A transition runs on two tracks, each one step at a time, both driven by the
 * passes of orch_tick_locked() on the machine's thread (orch_thread()):
 *
 *   main track (g_queue, step i). Once step i went out, g_current_step is already the next one, past
 *   the steps that go with it (the rest of a macro that stopped, or of an input menu walk that
 *   failed); WaitAck, WaitState and Repair keep i in g_wait.i:
 *     None ──orch_enqueue_steps()──> Due(0)
 *     Due(i), command or delay ──sent──> Timed(i) ──hold and delay over──> Due(i+1)
 *     Due(i), "acked" step ──sent──> WaitAck(i) ──acknowledged, or no answer──> Timed(i)
 *     Due(i), "verified" step ──sent──> WaitState(i) ──the device state shows it, or its time is
 *                                                      over──> Timed(i)
 *     Due(i), the device state shows its result already ──left out──> Due(k), past the delays that
 *                                                      go with it, or Timed(i) for what stays of
 *                                                      them (step_left_out(), steps_left())
 *     Due(i), WaitAck(i), WaitState(i) ──failed, on_fail retry or ask──> Repair(i) ──again──> Due(i)
 *                                                               ──goes on──> Timed(i)
 *     Due(i), WaitAck(i), WaitState(i), Repair(i) ──failed, on_fail abort──> None, the transition
 *                                                      has failed
 *     Due(i), If step ──its condition is decided, at once or in WaitState(i)──> Due(k), the first step of
 *                                                      the branch that runs, or the one after both; the
 *                                                      steps of the other branch are passed (not_taken)
 *     Due(i), Switched marker ──anchors its tail──> Due(i+1) at the next pass
 *       (the start's marker also changes the activity; the stop's only anchors its tail)
 *     Due(past the last step) ──the transition ends (Running or Idle)──> None
 *     Due(i), Timed(i), WaitAck(i), WaitState(i), Repair(i) ──a new transition takes over──> Due(0)
 *                                                      of its own steps
 *     any ──cancel──> None
 *
 *   tail track (g_bg_queue, the steps after the two Switched markers, each on its own):
 *     Anchor ──its marker is reached──> Timed ──its time──> Due ──sent──> Sent
 *     Sent, an "acked" or "verified" step: the later steps of the same tail wait for its end
 *       (g_tail_wait); failed with on_fail retry ──> Timed once more
 *     Due, an If step ──its condition is decided──> Sent, and so are the steps of the branch that does not
 *       run; the later ones move by its wait and by the branch that runs (tail_if())
 *     Anchor, Timed ──Help takes it (orch_take_pending_tail)──> Sent
 *     any ──a new transition──> dropped
 *
 * A new transition (a start, a switch, a power off) takes over at a step boundary (at_boundary()):
 * the command that goes out is the last one, and every wait ends at once. Its steps are built from
 * the devices that are on (g_warm, orch_build_set_takeover()).
 *
 * A transition that failed leaves the Hub in the activity it was in (g_problem, FAILED), and so does
 * a cancel. What it switched stays known (g_left_act, g_warm), so the next request is built as a
 * takeover: a retry sends what is missing, a stop switches off what is on.
 *
 * The device state (design 5) is read in one way, device_state_view(): a state from before the Hub's
 * last command to the device, or one that contradicts it for some time, is unknown there. A state that
 * is unknown leaves nothing out and proves nothing.
 */
typedef enum {
    ORCH_STEP_NONE,  /* no sequence (g_queue_len 0) */
    ORCH_STEP_DUE,   /* step g_current_step goes out at the next pass; past the last step: the end */
    ORCH_STEP_TIMED, /* a step went out: its hold and delay run to g_next_deadline_ms, then step
                      * g_current_step, already the next one, is Due */
    ORCH_STEP_ACK,   /* WaitAck: a step went out and its acknowledgement is awaited (g_wait) */
    ORCH_STEP_STATE, /* WaitState: a step went out and the device state has to show it (g_wait) */
    ORCH_STEP_REPAIR /* a step failed: it is sent again at g_wait.until, or the user is asked until then */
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

/* The step contract (design 4). An acknowledgement is waited for at most ORCH_ACK_MAX_MS: every
 * transport answers earlier or gives up itself (hub_btstack within 13 s, for a host that wakes up).
 * No answer means unknown, not failed: the command may have arrived. */
#ifndef ORCH_ACK_MAX_MS /* (tests/test_orch_contract.c has shorter ones) */
#define ORCH_ACK_MAX_MS 20000
#define ORCH_RETRY_PAUSE_MS 1000 /* before a step is sent again */
#define ORCH_ASK_MAX_MS 60000    /* a question without an answer: the sequence goes on */
#endif
#define ORCH_REASON_MAX 96

/* What came of a step's command */
typedef enum { RES_NONE = 0, RES_SENT, RES_ACKED, RES_SKIPPED, RES_FAILED, RES_VERIFIED } step_res_t;

/* The results the transports report (orch_step_result(), any thread), until the machine takes them
 * (results_take()). Under g_wake_lock, which is taken last. */
#define ORCH_RESULTS_MAX 32
static struct {
    unsigned token;
    step_res_t res;
    char reason[ORCH_REASON_MAX];
} g_results[ORCH_RESULTS_MAX];
static size_t g_nresults;

/* The steps whose command went out and whose result is not known yet: one that is waited for, or
 * one that is only looked at if it fails (step_late_failure()). token 0: free. Queue lock. */
#define ORCH_FLIGHT_MAX 24
typedef struct {
    unsigned token;
    int waited;
    step_res_t res; /* of a waited one */
    char reason[ORCH_REASON_MAX];
    unsigned gen;
    uint32_t job;      /* the device-power job it belongs to, 0 none */
    uint8_t power_cmd; /* a power command of that job */
    char power_dev[32];
    uint8_t power_dir;
    uint8_t power_toggle;
    /* it changed what is known of power_dev (step_power_sent()), which was: -1 nothing, 0 off, 1 on */
    uint8_t power_noted;
    int8_t power_was;
    uint64_t was_ready_ms;
    char input_dev[32]; /* it selected the input input_key of this device (estimate_input()) */
    uint32_t input_key;
    int tail;
    unsigned cmd_seq; /* its number for device_state_command_failed() */
    char description[128];
} orch_flight_t;
static orch_flight_t g_flight[ORCH_FLIGHT_MAX];
static unsigned g_step_token;

/* How a step ended */
typedef struct {
    step_res_t res;
    int rc;         /* the send's result, 0 or negative */
    unsigned token; /* its place in g_flight while its transport has not answered */
    int left_out;   /* RES_SKIPPED: by the machine, its device is that way already */
    uint64_t on_ms; /* left out by the device state: when the Hub last sent the device a power on, 0 never */
    uint64_t sent_ms; /* its command began to go out */
    unsigned held;   /* a verified step: its event waits for the verdict (dcmd_step_verdict()) */
    step_res_t said; /* a verified step: what its transport answered, RES_NONE: nothing yet */
    char reason[ORCH_REASON_MAX];
} step_end_t;

/* The main track's step in WaitAck, WaitState or Repair. Queue lock. */
static struct {
    size_t i;       /* its index; g_current_step is past it */
    uint64_t until; /* the wait ends */
    uint64_t next;  /* WaitState: when to look again without a change of the state, at the latest until */
    int ask;        /* Repair: the user is asked; else the step is sent again */
    step_end_t end; /* WaitAck, WaitState: its token; Repair: how it failed */
} g_wait;
static uint64_t g_step_began_ms; /* the main step's command began to go out (first send) */

/* The two tails' steps (0 the stop's, 1 the start's) that wait for their acknowledgement or for the
 * device state: the later steps of the same tail wait too. 2: a held power off in the start's
 * (orch_step_t.held), which also goes out while an If step waits there. Queue lock. */
#define TAIL_WAITS 3
static struct {
    int on; /* 0: none */
    int state; /* for the device state */
    size_t pos;
    uint64_t until, next; /* as in g_wait */
    step_end_t end;
} g_tail_wait[TAIL_WAITS];

/* A verified step waits, on either track: only then a change of the device states wakes the machine
 * (orch_state_changed(), which has no lock to look at the above). Set before the first look. */
static int g_state_waits;

/* The event of a verified step goes out with what the machine found; result NULL: as its transport
 * says */
static void verdict(step_end_t *end, const char *result, const char *reason) {
    if (end->held) dcmd_step_verdict(end->held, result, reason);
    end->held = 0;
}

#define TAIL_OF(anchor) ((anchor) == 1 ? 0 : 1)
#define TAIL_HELD 2 /* its place in g_tail_wait */
/* The number of tail step pos in its frames and events: after the main steps of its transition */
static size_t g_tail_first;
#define TAIL_NR(pos) ((int)(g_tail_first + (pos)) + 1)

static orch_bg_step_t g_bg_queue[ORCH_MAX_STEPS];
/* The key a step holds (see hold_press() below) */
static void hold_release(void);
static int hold_active(void);
static size_t g_bg_len = 0;
/* A background step is claimed (marked executed) under this lock before it is sent: a new
 * transition, which may start on a request thread, takes the steps still waiting into its own
 * queue (orch_take_pending_tail), and no step may go out twice */
static pthread_mutex_t g_bg_lock = PTHREAD_MUTEX_INITIALIZER;

/* Nobody waits for the steps of the main track (tail 0) or of the tails (1) any more; one that turns
 * out as failed is still looked at (step_late_failure()) */
static void flight_abandon(int tail) {
    if (tail == 0) verdict(&g_wait.end, NULL, NULL);
    for (int a = 0; tail == 1 && a < TAIL_WAITS; a++) verdict(&g_tail_wait[a].end, NULL, NULL);
    for (int i = 0; i < ORCH_FLIGHT_MAX; i++) {
        orch_flight_t *f = &g_flight[i];
        if (!f->token || !f->waited || f->tail != tail) continue;
        if (f->res) memset(f, 0, sizeof(*f));
        else f->waited = 0;
    }
}

/* The step that waits for an answer, or that ended the last transition: written with both the queue
 * lock and g_act_lock held, read with either. g_problem_seq: the state event has to say it. */
static orch_problem_t g_problem;
static unsigned g_problem_seq;

static void problem_clear(int kind) {
    if (g_problem.kind != ORCH_PROBLEM_NONE && (int)g_problem.kind == kind) {
        pthread_mutex_lock(&g_act_lock);
        memset(&g_problem, 0, sizeof(g_problem));
        g_problem_seq++;
        pthread_mutex_unlock(&g_act_lock);
    }
}

/* The main track's moves (queue lock held): a new sequence, its end or cancel, the next step due
 * (after a Switched marker), the wait after a step that went out. The other changes are made where
 * they happen: a send moves g_current_step on, its result or the answer to a question may move it
 * back for a repeat, and orch_tick_locked() makes Timed Due when the wait is over. */
static void main_track_start(size_t count) {
    g_gen++;
    flight_abandon(0);
    problem_clear(ORCH_PROBLEM_ASK);
    AT_SET(g_queue_len, count);
    g_current_step = 0;
    g_step_state = count ? ORCH_STEP_DUE : ORCH_STEP_NONE;
}

static void main_track_clear(void) {
    flight_abandon(0);
    problem_clear(ORCH_PROBLEM_ASK);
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
        if (g_bg_queue[b].anchor_step != anchor) continue;
        g_bg_queue[b].plan_offset_ms = g_bg_queue[b].relative_offset_ms;
        g_bg_queue[b].target_time_ms = now + g_bg_queue[b].relative_offset_ms;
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
    char line[72];
    snprintf(line, sizeof(line), "%s\n", act_id);
    /* Mirror to /tmp in RAM for atomic zero-contention reads, whole as in write_activity_mirror() */
    (void)atomic_file_write_str("/tmp/current_activity", line);
    if (strcmp(s_last_persisted_act, act_id) == 0) return;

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

/* The activity beside the current one: in RAM for hub_rf, on flash for a restart */
#define SIDE_FILE "/tmp/activity_beside"
#define SIDE_FILE_KEPT "/data/harmony/activity_beside"
static void save_side(void) {
    static char s_kept[sizeof(g_side)] = "?";
    char line[40];
    if (strcmp(s_kept, g_side) == 0) return;
    snprintf(line, sizeof(line), "%s\n", g_side);
    int ok = 1;
    if (g_side[0]) {
        (void)atomic_file_write_str(SIDE_FILE, line);
        ok = atomic_file_write_str(SIDE_FILE_KEPT, line) == 0;
    } else {
        unlink(SIDE_FILE);
        unlink(SIDE_FILE_KEPT);
    }
    snprintf(s_kept, sizeof(s_kept), "%s", ok ? g_side : "?");
}

/* The transition is in its target: which activity is current now, and which runs beside it (queue lock
 * and g_act_lock held). A power off leaves the Hub in the other one, when that goes on. */
static void reach_target(void) {
    const int off = strcmp(g_target_act, ORCH_POWEROFF_ID) == 0;
    if (off && g_beside) {
        /* what was starting beside the current activity is off again */
    } else if (off && g_side[0] && !g_side_ends) {
        snprintf(g_current_act, sizeof(g_current_act), "%s", g_side);
        g_side[0] = '\0';
    } else {
        if (g_side_ends || strcmp(g_side, g_target_act) == 0) g_side[0] = '\0';
        else if (g_beside && strcmp(g_current_act, g_target_act) != 0) snprintf(g_side, sizeof(g_side), "%s", g_current_act);
        snprintf(g_current_act, sizeof(g_current_act), "%s", g_target_act);
    }
    g_beside = g_side_ends = 0;
    save_current_activity(g_current_act);
    save_side();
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

/* After load_current_activity(): the other one of two that ran, when both are still configured */
static void load_side(void) {
    g_side[0] = '\0';
    FILE *f = fopen(SIDE_FILE_KEPT, "r");
    if (f) {
        if (fscanf(f, "%31s", g_side) != 1) g_side[0] = '\0';
        fclose(f);
    }
    if (g_side[0] && (strcmp(g_side, ORCH_POWEROFF_ID) == 0 || strcmp(g_side, g_current_act) == 0 ||
                      strcmp(g_current_act, ORCH_POWEROFF_ID) == 0 || !activity_known(g_side))) g_side[0] = '\0';
    save_side();
}

/* Activity state event (spec 3.2): one HUB_EV_ACTIVITY_STATE per change of state, activity,
 * queued request or sending flag, same shape as the WebSocket get_state reply and GET
 * /api/activity. The first call (from orch_init) always emits, so sinks have a baseline. Callers
 * may hold g_act_lock; the queue paths call set_state(g_state) under it to publish a queue or
 * sending change alone. */
static int g_last_emitted_state = -1;
static char g_last_emitted_act[32] = "";
static char g_last_emitted_queued[32] = "";
static char g_last_emitted_side[32] = "";
static int g_last_emitted_parallel;
static int g_last_emitted_sending = -1;
static unsigned g_last_emitted_problem;

static const char *orch_state_name(orch_state_t st) {
    switch (st) {
        case ORCH_STATE_STARTING: return "starting";
        case ORCH_STATE_RUNNING: return "running";
        case ORCH_STATE_STOPPING: return "stopping";
        default: return "idle";
    }
}

void orch_problem_json(const orch_problem_t *pr, cJSON *to) {
    if (pr->kind == ORCH_PROBLEM_NONE) return;
    cJSON *o = cJSON_AddObjectToObject(to, pr->kind == ORCH_PROBLEM_ASK ? "ask" : "failed");
    if (!o) return;
    cJSON_AddStringToObject(o, "activity", pr->activity);
    cJSON_AddNumberToObject(o, "step", pr->step);
    cJSON_AddStringToObject(o, "device", pr->device);
    cJSON_AddStringToObject(o, "command", pr->command);
    cJSON_AddStringToObject(o, "reason", pr->reason);
}

static void running_json(int parallel, const char *cur, const char *side, cJSON *to) {
    if (!parallel && !side[0]) return;
    cJSON *a = cJSON_AddArrayToObject(to, "running");
    if (!a) return;
    if (cur[0] && strcmp(cur, ORCH_POWEROFF_ID) != 0) cJSON_AddItemToArray(a, cJSON_CreateString(cur));
    if (side[0]) cJSON_AddItemToArray(a, cJSON_CreateString(side));
}

void orch_running_json(const orch_status_t *st, cJSON *to) {
    running_json(st->parallel, st->activity, st->beside, to);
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
        strcmp(g_queued_act, g_last_emitted_queued) == 0 && sending == g_last_emitted_sending &&
        g_problem_seq == g_last_emitted_problem && strcmp(g_side, g_last_emitted_side) == 0 &&
        g_parallel == g_last_emitted_parallel) return;
    snprintf(g_last_emitted_side, sizeof(g_last_emitted_side), "%s", g_side);
    g_last_emitted_parallel = g_parallel;
    g_last_emitted_problem = g_problem_seq;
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
    running_json(g_parallel, g_current_act, g_side, p);
    orch_problem_json(&g_problem, p);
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
    char side[32];
    snprintf(side, sizeof(side), "%s", g_side);
    pthread_mutex_unlock(&g_act_lock);
    if (side[0] && !activity_known(side)) {
        HUB_LOG_WARN("Orch: activity %s, which ran beside, is no longer configured", side);
        pthread_mutex_lock(&g_act_lock);
        if (!orch_is_busy() && strcmp(g_side, side) == 0) {
            g_side[0] = '\0';
            save_side();
            set_state(g_state);
        }
        pthread_mutex_unlock(&g_act_lock);
    }
    if (strcmp(cur, ORCH_POWEROFF_ID) == 0 || activity_known(cur)) return;
    pthread_mutex_lock(&g_act_lock);
    if (!orch_is_busy() && strcmp(g_current_act, cur) == 0) {
        HUB_LOG_WARN("Orch: activity %s is no longer configured, now %s", cur, g_side[0] ? g_side : "PowerOff");
        snprintf(g_current_act, sizeof(g_current_act), "%s", g_side[0] ? g_side : ORCH_POWEROFF_ID);
        g_side[0] = '\0';
        save_current_activity(g_current_act); /* writes /tmp/current_activity too */
        save_side();
        set_state(strcmp(g_current_act, ORCH_POWEROFF_ID) == 0 ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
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
    problem_clear(ORCH_PROBLEM_FAILED);
    left_set("", 0);
    g_warm_n = 0;
    if_forget();
    memset(g_flight, 0, sizeof(g_flight));
    memset(g_tail_wait, 0, sizeof(g_tail_wait));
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
    g_beside = g_side_ends = g_queued_after = g_queued_all = 0;
    load_side();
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
    st->problem = g_problem;
    st->parallel = g_parallel;
    snprintf(st->beside, sizeof(st->beside), "%s", g_side);
    pthread_mutex_unlock(&g_act_lock);
}

/* The activity with that id in activities.json, NULL when there is none */
static const cJSON *activity_node(const cJSON *root, const char *id) {
    const cJSON *list = cJSON_IsArray(root) ? root : cJSON_GetObjectItemCaseSensitive(root, "activities");
    const cJSON *a = NULL;
    cJSON_ArrayForEach(a, list) {
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(a, "id");
        char aid[32] = "";
        if (j && cJSON_IsString(j) && j->valuestring) snprintf(aid, sizeof(aid), "%s", j->valuestring);
        else if (j && cJSON_IsNumber(j)) snprintf(aid, sizeof(aid), "%ld", (long)j->valuedouble);
        if (strcmp(aid, id) == 0) return a;
    }
    return NULL;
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
    int found = activity_node(root, id) != NULL;
    config_store_release(&snap);
    return found;
}

void orch_sequence_problem(const char *id, char *why, size_t len) {
    cfg_snap_t *snap = NULL;
    const cJSON *a = activity_node(config_store_activities_acquire(&snap), id);
    if (!a || config_activity_problem(a, why, len) == 0) why[0] = '\0';
    config_store_release(&snap);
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

static void side_copy(char *buf, size_t len) {
    pthread_mutex_lock(&g_act_lock);
    snprintf(buf, len, "%s", g_side);
    pthread_mutex_unlock(&g_act_lock);
}

/* At a step boundary: start the queued request, if any */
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
    if (strcmp(next, cur) == 0 && !orch_is_busy() && !transition_left()) {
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
    g_off_all = g_queued_all;
    int rc = switch_activity_locked(next, 0, NULL, 0);
    g_off_all = 0;
    if (rc < 0) {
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

/* Help runs: its steps, or the tail they follow (queue lock held) */
static int help_runs(void) {
    int help = 0;
    for (size_t i = 0; i < g_queue_len && !help; i++) help = g_queue[i].repair;
    pthread_mutex_lock(&g_bg_lock);
    for (size_t b = 0; b < g_bg_len && !help; b++) help = g_bg_queue[b].step.repair;
    pthread_mutex_unlock(&g_bg_lock);
    return help;
}

/* A restart or an Off re-send (#534) is being sent: like Help, not a switch. Queue lock. */
static int rerun_runs(void) {
    int rerun = 0;
    for (size_t i = 0; i < g_queue_len && !rerun; i++) rerun = g_queue[i].rerun;
    pthread_mutex_lock(&g_bg_lock);
    for (size_t b = 0; b < g_bg_len && !rerun; b++) rerun = g_bg_queue[b].step.rerun;
    pthread_mutex_unlock(&g_bg_lock);
    return rerun;
}

/* The steps end at once, whatever is being sent: the command that is going out is the last one.
 * The held keys are released here, or by the thread that sends when its send ends. What a transition
 * or a device-power job had switched stays known (g_left_act): the next switch sends no toggle twice. */
void orch_cancel(void) {
    queue_lock();
    g_gen++;
    if (g_device_job[0]) {
        /* its device counts from the start of the job: not when no power command went out. One that is
         * going out now counts when its send ends (step_power_sent()). */
        if (!g_job_sent) job_power_failed();
        /* the activity did not change; nothing switched: nothing to remember */
        if (!g_left_act[0] && (g_warm_n || g_sender == SENDER_MACHINE)) left_set(g_current_act, 1);
    } else if (help_runs() || rerun_runs()) {
        if (!g_left_act[0]) left_set(g_target_act, 1);
    } else if (orch_is_busy()) {
        left_set(g_target_act, 0);
        /* the Hub ends in PowerOff: the stop sequence is that of the activity it was in */
        if (g_state == ORCH_STATE_STOPPING) g_stop_done = 0;
    } else if (tail_waiting() && !g_left_act[0]) {
        /* a power off asked again after its tail was cut has something to do */
        left_set(g_target_act, strcmp(g_target_act, ORCH_POWEROFF_ID) != 0);
    }
    /* empty the queues first, so the state event below says nothing is being sent */
    main_track_clear();
    g_device_job[0] = '\0';
    g_job_again = 0;
    early_steps_drop(); /* no input is sent again; a power off still counts with the warm-ups */
    problem_clear(ORCH_PROBLEM_FAILED);
    flight_abandon(1);
    memset(g_tail_wait, 0, sizeof(g_tail_wait));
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
        reach_target();
        set_state((strcmp(g_current_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
    } else {
        set_state((strcmp(g_current_act, ORCH_POWEROFF_ID) == 0) ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
        write_activity_mirror(g_current_act); /* a cancelled start: back to the activity the Hub is in */
    }
    /* what the progress event reports, taken in the same hold of the lock */
    char cur[sizeof(g_current_act)];
    snprintf(cur, sizeof(cur), "%s", g_current_act);
    orch_state_t st = g_state;
    pthread_mutex_unlock(&g_act_lock);
    warm_end();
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

/* first: the main steps before them (TAIL_NR) */
static void orch_enqueue_bg_steps(const orch_bg_step_t *bg_steps, size_t count, size_t first) {
    g_tail_first = first;
    flight_abandon(1);
    memset(g_tail_wait, 0, sizeof(g_tail_wait));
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

/* A pause of ms after the steps in out, at a level and in the branch of the step like */
static void tail_take_pause(uint32_t ms, const orch_step_t *like, int level, orch_step_t *out, size_t *n, size_t max) {
    if (!ms || *n >= max) return;
    orch_step_t *d = &out[(*n)++];
    memset(d, 0, sizeof(*d));
    d->type = STEP_ACT_DELAY;
    d->delay_ms = ms;
    d->level = (uint8_t)level;
    d->branch = like->branch;
    snprintf(d->description, sizeof(d->description), "Tail of the last switch: Delay %ums", ms);
}

/* The branches of the If step at pos of the tail queue as main steps after it, their times from it as
 * pauses; how long each one takes to its end (branch_ms) too. g_bg_lock held. */
static void tail_take_branches(size_t pos, orch_step_t *out, size_t *n, size_t max) {
    const orch_bg_step_t *in[STEP_IF_LEVELS + 1] = {&g_bg_queue[pos]}; /* the If step around each level */
    uint32_t at[STEP_IF_LEVELS + 1] = {0};                             /* how far its branch is, from that If step */
    const orch_bg_step_t *last[STEP_IF_LEVELS + 1] = {0};              /* and the last step of it, NULL none yet */
    int level = 0;
    for (size_t b = pos + 1;; b++) {
        orch_bg_step_t *s = b < g_bg_len && g_bg_queue[b].step.level ? &g_bg_queue[b] : NULL;
        const int to = s ? s->step.level : 0;
        /* the branches that end before s */
        for (; level > to || (s && level == to && last[to] && last[to]->step.branch != s->step.branch); level--) {
            const uint32_t all = in[level - 1]->step.branch_ms[last[level]->step.branch - 1];
            if (all > at[level]) tail_take_pause(all - at[level], &last[level]->step, level, out, n, max);
            last[level] = NULL;
        }
        if (!s) return;
        if (level < to || !last[to]) at[to] = 0;
        level = to;
        const uint32_t due = s->relative_offset_ms - in[to - 1]->relative_offset_ms;
        if (due > at[to]) tail_take_pause(due - at[to], &s->step, to, out, n, max);
        s->executed = 1;
        if (*n >= max) return;
        orch_step_t *o = &out[(*n)++];
        *o = s->step;
        snprintf(o->description, sizeof(o->description), "Tail of the last switch: %.100s", s->step.description);
        at[to] = due + s->step.delay_ms + s->step.hold_ms;
        last[to] = s;
        if (s->step.type != STEP_ACT_IF) continue;
        o->start_part = s->anchor_step == 4;
        in[to] = s;
    }
}

/*
 * The background steps of the last transition that have not gone out yet (the commands after its
 * Switched markers: the input a start selects, the devices a stop tail switches off), as main
 * steps for the front of Help's, in the order they were due and with the same gaps (a leading delay
 * when the first one is not due yet): Help repairs the activity they belong to. The steps taken are
 * marked sent, so the machine does not send them as well. Returns the count.
 */
static size_t orch_take_pending_tail(orch_step_t *out, size_t max) {
    size_t n = 0;
    if (!out || max < 2) return 0;
    pthread_mutex_lock(&g_bg_lock);
    size_t idx[ORCH_MAX_STEPS];
    size_t cnt = 0;
    for (int a = 0; a < TAIL_WAITS; a++) /* an If step that waits has sent nothing: it is looked at again */
        if (g_tail_wait[a].on && g_bg_queue[g_tail_wait[a].pos].step.type == STEP_ACT_IF) g_bg_queue[g_tail_wait[a].pos].executed = 0;
    for (size_t b = 0; b < g_bg_len && cnt < ORCH_MAX_STEPS; b++) { /* those in a branch go with their If step */
        if (!g_bg_queue[b].executed && !g_bg_queue[b].step.level) idx[cnt++] = b;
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
        if (s->type != STEP_ACT_IF) continue;
        s->start_part = b->anchor_step == 4;
        tail_take_branches(idx[i], out, &n, max);
        if (i + 1 < cnt && b->target_time_ms && g_bg_queue[idx[i + 1]].target_time_ms > b->target_time_ms)
            tail_take_pause((uint32_t)(g_bg_queue[idx[i + 1]].target_time_ms - b->target_time_ms), &b->step, 0, out, &n, max);
    }
    for (size_t b = 0; b < g_bg_len; b++) {
        if (g_bg_queue[b].executed) continue;
        HUB_LOG_WARN("Orch: no room for the tail step '%s' of the last switch, dropped", g_bg_queue[b].step.description);
        g_bg_queue[b].executed = 1;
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
    unsigned token; /* what its result comes back with (orch_step_result()) */
} step_from_t;

/* What a send leaves behind: begun: the step's result comes with its token; cmd_seq: its number for
 * device_state_command_failed() */
typedef struct {
    int begun;
    unsigned cmd_seq;
} step_sent_t;

/* What the step does to its device, when the class of its command does not say it: a key that wakes
 * it, the keys of an input menu walk or of a macro that selects an input, which way a toggle goes */
static void ctx_does(ha_send_ctx_t *c, const orch_step_t *step) {
    if (step->input_revision || step->input_part) {
        c->does = SR_CMD_INPUT;
        c->does_input = step->input_end || step->input_part == 2 ? step->input_key : 0;
    } else if (step->power_dev[0] && step->power_dir != ORCH_DIR_LINK) {
        c->does = step->power_dir == ORCH_DIR_ON ? SR_CMD_ON : SR_CMD_OFF;
    }
}

/* A power step that does not go out as a command of its device (a raw Bluetooth script, a name that is
 * a code): counted here, any other where every command goes out (hw_action.c) */
static void raw_power_noted(ha_send_ctx_t *c, const orch_step_t *step) {
    if (c->does && step->power_dev[0])
        c->cmd_seq = device_state_command(step->power_dev, NULL, (sr_kind_t)c->does, 0, c->macro_seq);
}

/* The number of the first command of a macro sent inline that counts for its device's state (ha_send_ctx_t
 * macro_seq): the macro is one command, its later keys do not make the state old again. A macro that is
 * sent again (retried) counts from its new first command. Room for the macros of the main track and of
 * both tails; only the thread that sends, without a lock. */
static struct {
    uint16_t group;
    uint8_t retried;
    unsigned seq;
} g_macro_seq[8];
#define MACRO_SEQ(group_) (&g_macro_seq[(group_) % (sizeof(g_macro_seq) / sizeof(g_macro_seq[0]))])

static unsigned macro_seq_of(const orch_step_t *step) {
    uint16_t group = step->macro_group;
    return group && MACRO_SEQ(group)->group == group && MACRO_SEQ(group)->retried == step->retried ? MACRO_SEQ(group)->seq : 0;
}
static void macro_seq_note(const orch_step_t *step, unsigned seq) {
    uint16_t group = step->macro_group;
    if (!group || !seq || macro_seq_of(step)) return;
    MACRO_SEQ(group)->group = group;
    MACRO_SEQ(group)->retried = step->retried;
    MACRO_SEQ(group)->seq = seq;
}

/* Sends one step, on the thread that sends, without the queue lock; returns 0, or the negative
 * result of the send (the command did not go out). A Home Assistant step without a bridge is 503
 * (12.4: the frame's "error": 503). */
static int execute_step(const orch_step_t *step, const step_from_t *from, step_sent_t *sent) {
    int rc = 0;
    ha_send_ctx_t hctx;
    step_ctx_init(&hctx, step->repair, &step->caller, from->act, from->nr, from->request_id);
    /* the step's fixed value of a Home Assistant slider or select (12.4) */
    cJSON *step_val = step_value_load(step->value);
    hctx.value = step_val;
    hctx.step_token = from->token;
    hctx.hold_event = step->complete == STEP_COMPLETE_VERIFIED;
    hctx.want_reply = step->complete == STEP_COMPLETE_ACKED || hctx.hold_event;
    ctx_does(&hctx, step);
    hctx.macro_seq = macro_seq_of(step);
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
                raw_power_noted(&hctx, step);
                rc = hw_ir_send_harmony_keycode(step->command_name, IR_PORT_ALL, 3);
                if (rc == 0) hctx.step_begun = 0; /* the failed lookup's result is not the step's */
                /* a name that is no code after all: the step keeps "no code" (409), not -2 */
                if (rc != 0 && sent_rc == HW_ERR_NO_CODE) rc = sent_rc;
            }
        }
        break;
    case STEP_ACT_BTHID:
        if (step->command_name[0]) {
            raw_power_noted(&hctx, step);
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
    sent->begun = hctx.step_begun;
    sent->cmd_seq = hctx.cmd_seq;
    if (rc != 0) device_state_command_failed(hctx.cmd_seq);
    else macro_seq_note(step, hctx.cmd_seq);
    ha_ctx_pop(hprev);
    cJSON_Delete(step_val);
    return rc;
}

/* A main step as it goes out: execute_step(), with the checks of a generated input step. A partial
 * menu operation (including cancel) has no known destination, and a rejected arrow must never be
 * followed by a blind OK press. */
static int send_main_step(const orch_step_t *step, const step_from_t *from, step_sent_t *sent) {
    if (step->type == STEP_ACT_INPUT_UNAVAILABLE) return -1;
    if (!step->input_revision || g_dry_run) return execute_step(step, from, sent);
    if (!config_input_position(step->device_id, step->input_revision, -1) ||
        hw_device_command_transport_off_ref(step->device_id, 1, NULL, step->command_name, NULL, NULL) ||
        execute_step(step, from, sent) != 0)
        return -1;
    if (step->input_end && !config_input_position(step->device_id, step->input_revision, step->input_end - 1)) return -1;
    return 0;
}

/* ---- what came of the steps' commands ------------------------------------------------------- */

/* With the device states' table locked: takes g_wake_lock only, which is taken last */
void orch_state_changed(void) {
    if (!AT_GET(g_state_waits)) return;
    queue_lock_ready();
    orch_wake();
}

void orch_step_result(unsigned token, const char *result, const char *reason) {
    step_res_t res = !result                         ? RES_SENT /* no result will come */
                     : strcmp(result, "acked") == 0   ? RES_ACKED
                     : strcmp(result, "skipped") == 0 ? RES_SKIPPED
                     : strcmp(result, "failed") == 0  ? RES_FAILED
                                                      : RES_SENT;
    queue_lock_ready();
    pthread_mutex_lock(&g_wake_lock);
    if (g_nresults == ORCH_RESULTS_MAX) { /* the oldest one's step ends as without an answer */
        memmove(&g_results[0], &g_results[1], (ORCH_RESULTS_MAX - 1) * sizeof(g_results[0]));
        g_nresults--;
    }
    g_results[g_nresults].token = token;
    g_results[g_nresults].res = res;
    utf8_copy(g_results[g_nresults].reason, ORCH_REASON_MAX, reason);
    g_nresults++;
    g_wake_seq++;
    pthread_cond_signal(&g_wake_cond);
    pthread_mutex_unlock(&g_wake_lock);
}

static orch_flight_t *flight_find(unsigned token) {
    for (int i = 0; token && i < ORCH_FLIGHT_MAX; i++)
        if (g_flight[i].token == token) return &g_flight[i];
    return NULL;
}

/* A place for the step that went out (gen, job: those it was sent in): a free one, else that of the
 * oldest nobody waits for */
static orch_flight_t *flight_add(const orch_step_t *step, unsigned token, int tail, unsigned gen, uint32_t job) {
    orch_flight_t *f = NULL;
    for (int i = 0; i < ORCH_FLIGHT_MAX; i++) {
        orch_flight_t *c = &g_flight[i];
        if (c->token && c->waited) continue;
        if (!f || (f->token && (!c->token || (int)(c->token - f->token) < 0))) f = c;
    }
    if (!f) return NULL; /* cannot be: at most three steps are waited for */
    memset(f, 0, sizeof(*f));
    f->token = token;
    f->waited = 1;
    f->gen = gen;
    f->job = job;
    f->power_cmd = step->power_cmd && !tail;
    memcpy(f->power_dev, step->power_dev, sizeof(f->power_dev));
    f->power_dir = step->power_dir;
    f->power_toggle = step->power_toggle;
    memcpy(f->input_dev, step->device_id, sizeof(f->input_dev));
    f->input_key = step->input_key;
    f->tail = tail;
    memcpy(f->description, step->description, sizeof(f->description));
    return f;
}

/* The running device-power job's device as it was known before the job. Queue lock held. */
static void job_unlist(void) {
    if (g_job_prev_had) {
        int i = warm_set(g_device_job, g_job_prev_on, g_job_prev_ready);
        if (i >= 0) g_warm[i].discrete = (uint8_t)g_job_prev_discrete;
        if (i >= 0) g_warm[i].old = (uint8_t)g_job_prev_old;
        if (i >= 0) g_warm[i].asked = (uint8_t)g_job_prev_asked;
    } else {
        warm_remove(g_device_job);
    }
}

/* The running device-power job's commands are out and it ends, or another job takes it over: how it
 * switched its device. Not after a power command that failed (job_unlist()). Queue lock held. */
static void job_note_kind(void) {
    int i = g_job_failed ? -1 : warm_find(g_device_job);
    if (i >= 0) g_warm[i].discrete = !g_job_toggles;
}

/* A power command of the running device-power job did not reach its device: it is not counted as
 * powered (a retry is not answered "running", a switch sends its power on). Only a power command
 * counts (power_cmd, set by orch_build_device_power(): by class): a failed input after the toggle
 * leaves the device counted (the toggle went out, sending it again would switch the device back).
 * Queue lock held. */
static void job_power_failed(void) {
    if (g_job_failed) return;
    g_job_failed = 1;
    job_unlist();
    g_job_warm_idx = SIZE_MAX;
}

/* The place of the Hub's last power command to the device, g_power_cmd_n when there is none */
static size_t power_cmd_find(const char *dev) {
    size_t i = 0;
    while (i < g_power_cmd_n && strcmp(g_power_cmd[i].id, dev) != 0) i++;
    return i;
}

/* How the device is now is known from something newer than the commands sent so far */
static void power_known(const char *dev) {
    size_t i = power_cmd_find(dev);
    if (i < g_power_cmd_n) g_power_cmd[i].fixed = g_step_token + 1;
}

/* A power command that went out did not reach its device after all: what is known of the device is
 * put right. A discrete command sent since (or what power_known() was told) decided how it is: then
 * nothing changes. A toggle that did nothing leaves it the other way round than it was counted, also
 * when more toggles went out since. The plan of a transition that runs was built from a toggle of a
 * device-power job: it goes on, and what the Hub knows is kept past its end, where the activity would
 * say it wrong (the next power off would switch the device on). Queue lock held. */
static void power_undo(const orch_flight_t *f) {
    int i = f->power_noted ? warm_find(f->power_dev) : -1;
    if (i < 0) return;
    size_t p = power_cmd_find(f->power_dev);
    if (p < g_power_cmd_n && (int)(g_power_cmd[p].fixed - f->token) > 0) return;
    int on = f->power_dir == ORCH_DIR_ON;
    if (f->power_was < 0 && g_warm[i].on == on) warm_remove(f->power_dev); /* the activity says it, as before */
    else if (f->power_toggle || (f->power_was >= 0 && f->power_was != on)) {
        /* a job after it sent its own toggle: that one began a warm-up */
        const int later = g_warm[i].up_ms && g_warm[i].job != f->job;
        warm_learn(f->power_dev, !g_warm[i].on, !later ? f->was_ready_ms : g_warm[i].on ? 0 : g_warm[i].up_ms);
        /* the running job counted from it: its own toggle leads the other way too */
        if (g_device_job[0] && strcmp(g_device_job, f->power_dev) == 0 && g_job_leaves != g_device_job_on) {
            g_job_leaves = g_device_job_on;
            g_job_prev_on = !g_job_prev_on;
            g_job_prev_asked = 0;
        }
    }
    if (f->job && f->power_toggle && orch_is_busy()) left_set(g_target_act, 1);
}

/* A command that went out to select this input failed. It may have arrived all the same, so the device is on
 * that input or on the one before: unknown, unless another input was selected since. An input menu walk that
 * was planned from it and has not begun is worked out again at its step (input_walk_again()). Queue lock held. */
static void input_lost(const char *dev, uint32_t key) {
    if (!key || g_dry_run || !config_input_lost(dev, key)) return;
    for (size_t i = g_current_step; i < g_queue_len; i++) {
        orch_step_t *s = &g_queue[i];
        if (!s->input_revision || s->always || s->late_input || strcmp(s->device_id, dev) != 0) continue;
        if (i > 0 && g_queue[i - 1].input_revision == s->input_revision && !g_queue[i - 1].input_end) continue;
        s->late_input = s->input_key;
        s->late_from = 0;
    }
}

static int job_runs(uint32_t job) {
    return job && g_device_job[0] && job == g_job_id;
}

/* A step the machine did not wait for turns out as failed: reported, and the sequence goes on. A
 * skipped one (a Bluetooth host without a link) is no failure for a step that is only "sent". */
static void step_late_failure(const orch_flight_t *f, step_res_t res, const char *reason) {
    if (job_runs(f->job) && f->power_cmd) job_power_failed();
    if (res != RES_FAILED) return;
    HUB_LOG_WARN("Orch: step '%s' failed after it was sent: %s", f->description, reason[0] ? reason : "no reason given");
    if (f->gen == g_gen && !f->tail) g_failed_steps++;
}

/* Gives the results that came in to their steps. Queue lock held. */
static void results_take(void) {
    for (;;) {
        unsigned token = 0;
        step_res_t res = RES_NONE;
        char reason[ORCH_REASON_MAX];
        pthread_mutex_lock(&g_wake_lock);
        if (g_nresults) {
            token = g_results[0].token;
            res = g_results[0].res;
            memcpy(reason, g_results[0].reason, sizeof(reason));
            memmove(&g_results[0], &g_results[1], (--g_nresults) * sizeof(g_results[0]));
        }
        pthread_mutex_unlock(&g_wake_lock);
        if (!token) return;
        orch_flight_t *f = flight_find(token);
        if (!f) continue; /* its place was taken */
        /* its device did not get the power command, also when it was skipped; the running job puts its
         * device right when it does not send it again (main_step_end()) */
        int bad = res == RES_FAILED || res == RES_SKIPPED;
        /* a failed one may have arrived all the same (dcmd_never_sent()) */
        if (res == RES_SKIPPED) device_state_command_failed(f->cmd_seq);
        if (bad && !job_runs(f->job)) {
            power_undo(f);
            f->power_noted = 0;
        }
        if (bad) input_lost(f->input_dev, f->input_key);
        if (f->waited) {
            f->res = res;
            memcpy(f->reason, reason, sizeof(f->reason));
            continue;
        }
        orch_flight_t late = *f;
        memset(f, 0, sizeof(*f));
        if (bad) step_late_failure(&late, res, reason);
    }
}

/* The waited step's end, once it is known or its time is over: 1, and it leaves the table */
static int flight_end(step_end_t *end, uint64_t until, uint64_t now) {
    orch_flight_t *f = flight_find(end->token);
    if (f && !f->res && now < until) return 0;
    end->res = f && f->res ? f->res : RES_SENT;
    if (f && f->res) memcpy(end->reason, f->reason, sizeof(end->reason));
    else snprintf(end->reason, sizeof(end->reason), "no acknowledgement");
    end->token = 0;
    if (f) memset(f, 0, sizeof(*f));
    return 1;
}

/* A step that must be acknowledged or verified has failed also when its command was left out for its
 * host (hub_btstack: no link) */
static int step_has_failed(const orch_step_t *step, const step_end_t *end) {
    return end->res == RES_FAILED ||
           (end->res == RES_SKIPPED && !end->left_out &&
            (step->complete == STEP_COMPLETE_ACKED || step->complete == STEP_COMPLETE_VERIFIED));
}

/* What the device state says of a verified step's condition */
typedef enum {
    SEEN_NOTHING = 0, /* nothing, or a value that can be from before the command */
    SEEN_OTHER,       /* another value (why), read after the command: also one that is set aside (state_rule.h) */
    SEEN_IT
} seen_t;

static seen_t verify_look(const orch_step_t *step, const device_view_t *v, uint64_t sent_ms, char *why, size_t len) {
    int fresh = v->link || v->read_ms > (long long)sent_ms;
    const char *shown = v->shown_power == 1 ? "on" : v->shown_power == 0 ? "off" : "";
    why[0] = '\0';
    switch (step->verify) {
    case STEP_VERIFY_LINK:
        if (v->shown_power == 1) return SEEN_IT; /* live, never older than the command */
        snprintf(why, len, "no Bluetooth link");
        return SEEN_OTHER;
    case STEP_VERIFY_INPUT:
        if (v->input[0] && sr_input_key(v->input) == step->verify_input) return SEEN_IT;
        if (v->shown_input[0] && sr_input_key(v->shown_input) != step->verify_input) shown = v->shown_input;
        else if (v->shown_input[0] || v->shown_power != 0) return SEEN_NOTHING;
        break;
    default:
        if (v->power == (step->verify == STEP_VERIFY_ON)) return SEEN_IT;
        if (v->shown_power != (step->verify != STEP_VERIFY_ON)) return SEEN_NOTHING;
        break;
    }
    if (!fresh) return SEEN_NOTHING;
    snprintf(why, len, "the device state says %s", shown);
    return SEEN_OTHER;
}

/* WaitState: 1 when the verified step is over, *end says how: the state shows it; its command did not
 * reach the device; or its time is over: failed when the state read since then shows something else, else
 * its result is the transport's, since nobody knows. *next: when to look again if nothing wakes the machine. */
static int state_wait_over(const orch_step_t *step, step_end_t *end, uint64_t until, uint64_t now, uint64_t *next) {
    orch_flight_t *f = flight_find(end->token);
    if (f && f->res) {
        end->said = f->res;
        memcpy(end->reason, f->reason, sizeof(end->reason));
        memset(f, 0, sizeof(*f));
        f = NULL;
        end->token = 0;
    }
    if (end->said == RES_FAILED || end->said == RES_SKIPPED) {
        end->res = end->said;
        verdict(end, NULL, NULL); /* it has its event already */
        return 1;
    }
    device_view_t v;
    char why[ORCH_REASON_MAX];
    device_state_view(step->device_id, &v);
    seen_t seen = verify_look(step, &v, end->sent_ms, why, sizeof(why));
    *next = v.until_ms > (long long)now && (uint64_t)v.until_ms < until ? (uint64_t)v.until_ms : until;
    if (seen != SEEN_IT && v.known_source && now < until) return 0;
    if (seen != SEEN_NOTHING && v.known_source) {
        end->res = seen == SEEN_IT ? RES_VERIFIED : RES_FAILED;
        if (seen != SEEN_IT) input_lost(step->device_id, step->input_key);
        memcpy(end->reason, why, sizeof(end->reason));
        verdict(end, seen == SEEN_IT ? DCMD_VERIFIED : DCMD_FAILED, why);
        if (f) memset(f, 0, sizeof(*f)); /* whatever the transport still says */
    } else {
        end->res = end->said ? end->said : RES_SENT;
        snprintf(end->reason, sizeof(end->reason), v.known_source ? "device state unknown" : "no state source");
        verdict(end, end->said == RES_ACKED ? DCMD_ACKED : end->said ? DCMD_SENT : NULL, end->reason);
        if (f) f->waited = 0; /* a refusal still counts when it comes (step_late_failure()) */
    }
    end->token = 0;
    return 1;
}

/* The wait begins, with the first look: 1 when it is over at once */
static int state_wait_begin(const orch_step_t *step, step_end_t *end, uint64_t now, uint64_t *until, uint64_t *next) {
    AT_SET(g_state_waits, 1);
    end->said = end->res;
    end->res = RES_NONE;
    *until = now + step->verify_ms;
    return state_wait_over(step, end, *until, now, next);
}

/* What is left at now of a wait of ms for a device that the Hub switched on at on_ms (0: long ago) */
static uint32_t wait_rest(uint64_t on_ms, uint32_t ms, uint64_t now) {
    return on_ms && on_ms + ms > now ? (uint32_t)(on_ms + ms - now) : 0;
}

/* The skip table (design 5.3): the device state shows the step's result already. why: "already ...".
 * A verified step only when the state shows its condition too. *on_ms: when the Hub last sent the device
 * a power on. */
static int state_leaves_out(const orch_step_t *step, char *why, size_t len, uint64_t *on_ms) {
    device_view_t v;
    char other[ORCH_REASON_MAX];
    if (step->skip == ORCH_SKIP_NO || step->skip == ORCH_SKIP_NEVER) return 0;
    device_state_view(step->device_id, &v);
    if (v.power != (step->skip != ORCH_SKIP_TOGGLE_OFF)) return 0;
    if (step->skip == ORCH_SKIP_INPUT && (!v.input[0] || sr_input_key(v.input) != step->input_key)) return 0;
    if (step->complete == STEP_COMPLETE_VERIFIED && verify_look(step, &v, 0, other, sizeof(other)) != SEEN_IT) return 0;
    *on_ms = step->power_dev[0] && step->power_dir == ORCH_DIR_ON && v.on_ms > 0 ? (uint64_t)v.on_ms : 0;
    snprintf(why, len, "already %s%s%s", step->skip == ORCH_SKIP_TOGGLE_OFF ? "off" : "on",
             step->skip == ORCH_SKIP_INPUT ? " " : "", step->skip == ORCH_SKIP_INPUT ? v.input : "");
    return 1;
}

/* A discrete power on goes out whatever the state says, which can be late. When the state shows the
 * device on, its warm-up goes (warmup_ms()), but for what is left since the Hub switched it on. */
static void step_already_on(orch_step_t *step, uint64_t now) {
    char why[ORCH_REASON_MAX];
    if (!step->always || step->skip != ORCH_SKIP_ON || step->retried || step->repair || g_device_job[0]) return;
    if (!state_leaves_out(step, why, sizeof(why), &step->on_ms)) return;
    step->was_on = 1;
    step->ready_ms = wait_rest(step->on_ms, step->ready_ms, now);
}

/* The device_command event of a step the machine leaves out (nr: the number of its frame) */
static void left_out_end(const orch_step_t *step, int nr, step_end_t *end) {
    end->res = RES_SKIPPED;
    end->left_out = 1;
    char act[sizeof(g_target_act)];
    snprintf(act, sizeof(act), "%s", g_target_act);
    ha_send_ctx_t c;
    step_ctx_init(&c, step->repair, &step->caller, act, nr, "");
    ha_send_ctx_t *prev = ha_ctx_push(&c);
    hw_device_command_skipped_ref(step->device_id, step->input_revision ? 1 : 0,
                                  step->command_id[0] ? step->command_id : NULL,
                                  step->command_name[0] ? step->command_name : NULL,
                                  step->transport[0] ? step->transport : NULL,
                                  step->plugin[0] ? step->plugin : NULL, HW_BTN_ACTION_TAP, end->reason);
    ha_ctx_pop(prev);
    ORCH_LOG("Orch: step '%s' left out: device %s is %s", step->description, step->device_id, end->reason);
}

/* A step whose result the device state shows already: 1, not sent, *end says why; its waits may go with
 * it (steps_left()). Not a step of Help or of a device-power job: their plans have looked at the
 * state themselves, and what is left the user asked for. */
static int step_left_out(const orch_step_t *step, int nr, step_end_t *end) {
    memset(end, 0, sizeof(*end));
    if (step->always || step->repair || g_device_job[0] || !state_leaves_out(step, end->reason, sizeof(end->reason), &end->on_ms)) return 0;
    left_out_end(step, nr, end);
    if (step->power_dev[0] && step->power_dir != ORCH_DIR_LINK) {
        int on = step->power_dir == ORCH_DIR_ON;
        /* the Hub has just switched it on (a key of a remote): it is still starting */
        warm_learn(step->power_dev, on, end->on_ms ? end->on_ms + step->ready_ms : 0);
        int i = warm_find(step->power_dev);
        if (i >= 0) g_warm[i].seq = g_warm[i].by_state = 1;
    }
    return 1;
}

/* A power toggle whose device is already as the step wants it, which the Hub found out after it had
 * built the plan (a refused command, a Help answer): not sent, it would switch the device the wrong
 * way. For a device whose state is not known (step_left_out() has looked). 1: *end says so, and the
 * step's hold and delay follow as if it had gone out: the device may just have been switched on. Not a
 * step of Help or of a device-power job, which the user asked for now, nor one inside a macro. */
static int toggle_left_out(const orch_step_t *step, int nr, step_end_t *end) {
    if (!step->power_toggle || step->repair || step->macro_group || g_device_job[0]) return 0;
    int i = warm_find(step->power_dev);
    int on = step->power_dir == ORCH_DIR_ON;
    if (i < 0 || !g_warm[i].learned || g_warm[i].on != on) return 0;
    device_view_t v;
    device_state_view(step->power_dev, &v);
    if (v.power == !on) return 0; /* its state knows better */
    memset(end, 0, sizeof(*end));
    snprintf(end->reason, sizeof(end->reason), "already %s", on ? "on" : "off");
    left_out_end(step, nr, end);
    return 1;
}

/* Whether the step, sent at sent_ms, may be sent again: its command's class allows it, and a power
 * toggle only when a device state from after it says that it did not switch. A Bluetooth link is live,
 * but takes its time to drop. */
static int retry_allowed(const orch_step_t *step, uint64_t sent_ms) {
    if (step->retry != ORCH_RETRY_STATE) return step->retry == ORCH_RETRY_YES;
    if (!step->power_dev[0] || step->power_dir == ORCH_DIR_LINK) return 0;
    device_view_t v;
    device_state_view(step->power_dev, &v);
    return v.power == !(step->power_dir == ORCH_DIR_ON) &&
           (v.read_ms > (long long)sent_ms || (v.link && get_now_ms() - sent_ms >= STATE_RULE_ASIDE_MS));
}

/* The Hub's estimate of a device's input (design 5) follows the command steps that went out, and those left out
 * because the device is on that input. One that was refused or skipped changes nothing, one that went out and
 * failed may have arrived: unknown, also when it fails later (input_lost()). A menu walk has its own
 * (config_input_position()); nobody knows where the keys of a macro lead before its last one. */
static void estimate_input(const orch_step_t *step, const step_end_t *end) {
    if (!step->input_key || step->input_revision || g_dry_run) return;
    if (end->left_out) config_input_note(step->device_id, step->input_key);
    else if (end->rc == 0 && end->res != RES_SKIPPED)
        config_input_note(step->device_id, step->input_part == 1 || end->res == RES_FAILED ? 0 : step->input_key);
}

/* Sends step (a copy: a request may rewrite the queues meanwhile) with the queue lock released;
 * nr: the number of its frame. Queue lock held once. Returns 1 when the queues
 * are still those the step came from; 0 when a cancel or a new sequence replaced them: the step's
 * result is nobody's, and the keys held are released. *end: what came of it; res RES_NONE only for
 * an "acked" or "verified" step whose transport has not answered (its token is in g_flight). */
static int send_step(const orch_step_t *step, int nr, int tail, step_end_t *end) {
    memset(end, 0, sizeof(*end));
    step_sent_t sent = {0, 0};
    step_from_t from;
    from.token = ++g_step_token ? g_step_token : ++g_step_token;
    if (step->repair) current_act_copy(from.act, sizeof(from.act));
    else snprintf(from.act, sizeof(from.act), "%s", g_target_act);
    from.nr = nr;
    snprintf(from.request_id, sizeof(from.request_id), "%s", g_job_request_id);
    unsigned gen = g_gen;
    uint32_t job = g_device_job[0] ? g_job_id : 0;
    int waits = step->complete == STEP_COMPLETE_ACKED || step->complete == STEP_COMPLETE_VERIFIED;
    send_begin(SENDER_MACHINE);
    end->sent_ms = get_now_ms();
    end->rc = tail ? execute_step(step, &from, &sent) : send_main_step(step, &from, &sent);
    send_end();
    /* most results are known by now; the listener has given them */
    orch_flight_t *f = sent.begun ? flight_add(step, from.token, tail, gen, job) : NULL;
    if (f) f->cmd_seq = sent.cmd_seq;
    results_take();
    if (step->complete == STEP_COMPLETE_VERIFIED) end->held = from.token;
    if (f && (f->res || end->rc)) {
        end->res = f->res;
        memcpy(end->reason, f->reason, sizeof(end->reason));
        memset(f, 0, sizeof(*f));
    } else if (f && waits && gen == g_gen) {
        end->token = from.token;
    } else {
        /* looked at only if it fails: nobody waits for a step that is only "sent", nor for one whose
         * queues were replaced or emptied while it went out */
        if (f) f->waited = 0;
        end->res = RES_SENT;
    }
    if (end->rc) end->res = RES_FAILED;
    if (end->res != RES_FAILED && end->res != RES_SKIPPED) {
        if (job && step->power_cmd) g_job_sent = 1;
        step_power_sent(step, from.token, job);
    }
    estimate_input(step, end);
    if (gen != g_gen || step_has_failed(step, end)) verdict(end, NULL, NULL);
    if (gen == g_gen) return 1;
    warm_end();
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

/* The start's tail has an If step (g_bg_lock held). When the steps behind that one go out is known only when it is
 * decided, so a held power off and the other steps of such a tail are two parts: neither waits for the other,
 * moves it or ends it. */
static int tail_has_if(void) {
    for (size_t b = 0; b < g_bg_len; b++)
        if (g_bg_queue[b].step.type == STEP_ACT_IF && g_bg_queue[b].anchor_step != 1) return 1;
    return 0;
}

/* Steps b and pos of a tail are of different parts of it */
static int bg_apart(size_t b, size_t pos) {
    return g_bg_queue[pos].step.held != g_bg_queue[b].step.held && tail_has_if();
}

/* Moves the background steps planned after step pos (same anchor, not yet sent) by ms */
static void bg_shift_after(size_t pos, uint32_t ms) {
    pthread_mutex_lock(&g_bg_lock);
    int anchor = pos < g_bg_len ? g_bg_queue[pos].anchor_step : 0;
    for (size_t b = pos + 1; b < g_bg_len; b++) {
        if (g_bg_queue[b].executed || g_bg_queue[b].anchor_step != anchor || bg_apart(b, pos)) continue;
        g_bg_queue[b].relative_offset_ms += ms;
        if (g_bg_queue[b].target_time_ms > 0) g_bg_queue[b].target_time_ms += ms;
    }
    pthread_mutex_unlock(&g_bg_lock);
}

/* The steps after step pos of its tail go out at not_before at the earliest: the next one then, the
 * later ones after it with their gaps. */
static void bg_not_before(size_t pos, uint64_t not_before) {
    uint64_t next = 0;
    pthread_mutex_lock(&g_bg_lock);
    int anchor = pos < g_bg_len ? g_bg_queue[pos].anchor_step : 0;
    for (size_t b = pos + 1; b < g_bg_len; b++) {
        uint64_t t = g_bg_queue[b].target_time_ms;
        if (!g_bg_queue[b].executed && g_bg_queue[b].anchor_step == anchor && !bg_apart(b, pos) && t && (!next || t < next)) next = t;
    }
    pthread_mutex_unlock(&g_bg_lock);
    if (next && next < not_before) bg_shift_after(pos, (uint32_t)(not_before - next));
}

/* The steps after pos of its tail move forward: the next one is due at now, the later ones after it with
 * their gaps */
static void bg_next_at(size_t pos, uint64_t now) {
    uint64_t next = 0;
    pthread_mutex_lock(&g_bg_lock);
    int anchor = pos < g_bg_len ? g_bg_queue[pos].anchor_step : 0;
    for (int move = 0; move < 2; move++) {
        for (size_t b = pos + 1; b < g_bg_len && (!move || next > now); b++) {
            orch_bg_step_t *s = &g_bg_queue[b];
            if (s->executed || s->anchor_step != anchor || bg_apart(b, pos)) continue;
            if (!move && (!next || s->target_time_ms < next)) next = s->target_time_ms;
            if (move) s->target_time_ms -= next - now;
        }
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

/* The tail step (g_bg_lock held) switches a device's power, or belongs to a macro that does */
static int bg_powers(size_t b) {
    uint16_t group = g_bg_queue[b].step.macro_group;
    int powers = g_bg_queue[b].step.power_dev[0] != 0;
    for (size_t k = 0; group && k < g_bg_len && !powers; k++)
        powers = g_bg_queue[k].step.macro_group == group && g_bg_queue[k].step.power_dev[0];
    return powers;
}

/* on_fail abort on a tail: the rest of that tail is not sent, but for the steps that switch a
 * device: nothing else would power off what the activity left does not leave on. The activity has
 * changed already (or the main steps go on), so the transition does not fail. */
static void bg_end_tail(size_t pos) {
    pthread_mutex_lock(&g_bg_lock);
    int anchor = pos < g_bg_len ? g_bg_queue[pos].anchor_step : 0;
    for (size_t b = pos + 1; b < g_bg_len; b++) {
        if (g_bg_queue[b].executed || g_bg_queue[b].anchor_step != anchor || bg_powers(b) || bg_apart(b, pos)) continue;
        g_bg_queue[b].executed = 1;
        HUB_LOG_WARN("Orch: step '%s' not sent: a step before it failed", g_bg_queue[b].step.description);
    }
    pthread_mutex_unlock(&g_bg_lock);
}

static __thread const orch_frame_t *t_frame;

const orch_frame_t *orch_progress_frame(void) {
    return t_frame;
}

static void frame_out(const orch_step_t *step, int nr, int total, orch_frame_t *f, uint64_t began, int err);

/* The frame of step number nr of total: how it ended, or that it waits (RES_NONE: "waiting", ask_ms
 * for a question) */
static void frame_send(const orch_step_t *step, int nr, int total, int tail, const step_end_t *end, uint64_t began,
                       uint32_t ask_ms) {
    static const char *const names[] = {"waiting", "sent", "acked", "skipped", "failed", "verified"};
    if (!g_progress_cb) return;
    orch_frame_t f = {.result = step->type != STEP_ACT_DELAY ? names[end->res] : NULL, .reason = end->reason,
                      .ask_ms = ask_ms, .tail = tail};
    frame_out(step, nr, total, &f, began, !step_has_failed(step, end) ? 0 : end->rc ? end->rc : -1);
}

static void tail_frame(size_t pos, const step_end_t *end) {
    frame_send(&g_bg_queue[pos].step, TAIL_NR(pos), TAIL_NR(g_bg_len) - 1, 1, end, g_bg_queue[pos].began_ms, 0);
}

/* The first command of the macro that the verified step pos of a queue stands for: sent again, the whole
 * macro is, since one of its keys alone does something else. Its steps have been sent as often as it
 * then (retried). */
static size_t macro_begin(orch_step_t *(*at)(size_t), size_t pos) {
    size_t first = pos;
    uint16_t group = at(pos)->macro_group;
    if (!group || at(pos)->complete != STEP_COMPLETE_VERIFIED) return pos;
    while (first > 0 && at(first - 1)->macro_group == group) first--;
    for (size_t k = first; k <= pos; k++) at(k)->retried = at(pos)->retried;
    return first;
}
static void step_again(orch_step_t *step) {
    if (!++step->retried) step->retried = 1;
}
static orch_step_t *main_at(size_t i) { return &g_queue[i]; }
static orch_step_t *tail_at(size_t b) { return &g_bg_queue[b].step; }

/* The tail step pos has ended. Failed: once more after a pause (on_fail retry), or reported; ask is
 * for the steps the user waits for, so on a tail the sequence goes on. The later steps of its tail
 * keep their times, or move when it took longer than planned. */
static void tail_step_end(size_t pos, const step_end_t *end) {
    orch_step_t *step = &g_bg_queue[pos].step;
    uint64_t now = get_now_ms();
    if (!step_has_failed(step, end)) {
        tail_frame(pos, end);
        bg_not_before(pos, now);
        return;
    }
    HUB_LOG_WARN("Orch: tail step '%s' failed: %s", step->description, end->reason[0] ? end->reason : "not sent");
    if (step->on_fail == STEP_ON_FAIL_RETRY && !step->retried && retry_allowed(step, end->sent_ms)) {
        pthread_mutex_lock(&g_bg_lock);
        step_again(step);
        size_t first = macro_begin(tail_at, pos);
        uint64_t again = now + ORCH_RETRY_PAUSE_MS;
        for (size_t b = first; b <= pos; b++) { /* with the gaps they had */
            if (b > first) again += g_bg_queue[b].relative_offset_ms - g_bg_queue[b - 1].relative_offset_ms;
            g_bg_queue[b].target_time_ms = again;
            g_bg_queue[b].executed = 0;
        }
        pthread_mutex_unlock(&g_bg_lock);
        bg_not_before(pos, again + step->delay_ms + hw_hold_clamp_ms((long)step->hold_ms));
        step_end_t waiting = *end;
        waiting.res = RES_NONE;
        tail_frame(pos, &waiting);
        return;
    }
    tail_frame(pos, end);
    if (step->macro_stop && step->macro_group) bg_end_macro(step->macro_group);
    if (step->on_fail == STEP_ON_FAIL_ABORT) bg_end_tail(pos);
    bg_not_before(pos, now);
}

/* A plan has two parts, each a sequence with waits of its own: the stop part (the stop sequence of the
 * activity being left, its tail, the power offs) and the start part (the power ons, the warm-up, the
 * start sequence, its tail). A step that the device state leaves out saves time only while nothing of its
 * part has gone out: a wait can be there for any device that the steps before it reached. */
typedef struct {
    uint64_t began_ms; /* its first step was due, 0 not yet */
    uint64_t up_ms;    /* warm_up_ms(), also of the devices its power steps were left out for */
    int out;           /* a step of it has gone out, or was left out as one too many (toggle_left_out()) */
    uint32_t since_ms, planned_ms; /* seq_waits() of its Switched marker, where its tail begins */
} orch_seq_t;
static orch_seq_t g_seq[2]; /* the stop part, the start part; queue lock */
#define SEQ_OF(anchor) (&g_seq[(anchor) == 1 ? 0 : 1])

static orch_seq_t *seq_begins(orch_seq_t *s, uint64_t now) {
    if (!s->began_ms) s->began_ms = now;
    return s;
}

/* When the devices that are on are ready, by the warm-ups the Hub knows of (g_warm); 0: long ago */
static uint64_t warm_up_ms(void) {
    uint64_t ms = 0;
    for (size_t i = 0; i < g_warm_n; i++)
        if (g_warm[i].on && g_warm[i].ready_ms > ms) ms = g_warm[i].ready_ms;
    return ms;
}

/* The planned waits before the step n of a queue: *since_ms all of them but the warm-up, *planned_ms those
 * of its part */
static void seq_waits(const orch_step_t *q, size_t n, int part, uint32_t *since_ms, uint32_t *planned_ms) {
    *since_ms = *planned_ms = 0;
    for (size_t k = 0; k < n; k++) {
        if (q[k].not_taken) continue;
        if (!q[k].warmup) *since_ms += q[k].plan_ms;
        if (q[k].start_part == part) *planned_ms += q[k].plan_ms;
    }
}

/* When the step with these waits before it may go out, while nothing of its part s has: a device that the
 * Hub switched on shortly before gets all of them after that, whatever device they are for. Not later than
 * the plan has it, not before now. */
static uint64_t seq_due(const orch_seq_t *s, uint32_t since_ms, uint32_t planned_ms, uint64_t now) {
    uint64_t on = (uint64_t)device_state_last_on_ms();
    if (s->up_ms > on) on = s->up_ms;
    uint64_t due = on ? on + since_ms : 0;
    if (due > s->began_ms + planned_ms) due = s->began_ms + planned_ms;
    return due > now ? due : now;
}

/* ---- a state that was late -------------------------------------------------------------------- */

/* A device whose warm-up a start left out because its state said on (step_already_on()). The state can be
 * late: when the source says off after the power on went out, and on again before the warm-up it would
 * have had is over, the device was off, and an input command sent meanwhile was lost. It is sent again
 * when that time is over and nothing else is being sent: not when somebody has switched the device or its
 * input meanwhile. Kept across a switch, for a device that the next activity uses too; its input is then
 * that activity's. Queue lock. */
typedef struct {
    char dev[32];
    uint64_t ready_ms;            /* the end of the warm-up */
    long long power_ms, input_ms; /* the Hub's last commands to it (device_view_t) */
    int again;                    /* the time is over, and that is what happened */
    orch_step_t *steps;           /* its last input command: one, a macro's, or a menu walk's */
    size_t n;
} orch_early_t;
static orch_early_t g_early[ORCH_WARM_MAX];
#define ORCH_INPUT_STEPS_MAX (DEVICE_INPUTS_MAX + 2) /* of a menu walk: open, the moves, confirm */
static size_t g_early_n;

static orch_early_t *early_find(const char *dev) {
    for (size_t i = 0; i < g_early_n; i++)
        if (strcmp(g_early[i].dev, dev) == 0) return &g_early[i];
    return NULL;
}

static void early_input_drop(orch_early_t *e) {
    free(e->steps);
    e->steps = NULL;
    e->n = 0;
}

static void early_drop(orch_early_t *e) {
    early_input_drop(e);
    *e = g_early[--g_early_n];
    memset(&g_early[g_early_n], 0, sizeof(g_early[0]));
}

static void early_steps_drop(void) {
    for (size_t i = 0; i < g_early_n; i++) early_input_drop(&g_early[i]);
}

/* A power on of a transition went out (not one of Help, nor of a device-power job: they wait the warm-up) */
static void early_note_power(const orch_step_t *step, const step_end_t *end) {
    if (!step->power_dev[0] || step->power_dir != ORCH_DIR_ON || step->repair || g_device_job[0] ||
        end->res == RES_FAILED || end->res == RES_SKIPPED) return;
    orch_early_t *e = early_find(step->power_dev);
    device_view_t v;
    device_state_view(step->power_dev, &v);
    if (!e && step->was_on && step->warm_ms && g_early_n < ORCH_WARM_MAX) {
        e = &g_early[g_early_n++];
        memset(e, 0, sizeof(*e));
        snprintf(e->dev, sizeof(e->dev), "%s", step->power_dev);
    }
    if (!e) return;
    if (step->was_on && step->warm_ms) {
        early_input_drop(e);
        e->ready_ms = end->sent_ms + step->warm_ms;
        e->again = 0;
    }
    e->power_ms = v.power_ms; /* also of the later commands of its power sequence */
}

/* A step went out at ms, or was left out: when it selects an input of a device listed here, it is the
 * device's last input command. One that comes after the warm-up needs no second send. */
static void early_note_input(const orch_step_t *step, uint64_t ms) {
    orch_early_t *e = g_early_n && !g_device_job[0] ? early_find(step->device_id) : NULL;
    if (step->type == STEP_ACT_DELAY && step->macro_group) { /* a macro's own delay */
        for (size_t i = 0; i < g_early_n && !e; i++)
            if (g_early[i].n && g_early[i].steps[g_early[i].n - 1].macro_group == step->macro_group) e = &g_early[i];
    }
    if (!e) return;
    const orch_step_t *last = e->n ? &e->steps[e->n - 1] : NULL;
    int goes_on = last && step->retried == last->retried &&
                  (step->macro_group ? step->macro_group == last->macro_group
                                     : step->input_revision && !last->input_end && step->input_revision == last->input_revision);
    if (!goes_on) {
        if (step->type != STEP_ACT_DEVICE_CMD || !step->input_key) return;
        early_input_drop(e);
        if (ms >= e->ready_ms) return;
    }
    orch_step_t *more = (orch_step_t *)realloc(e->steps, (e->n + 1) * sizeof(orch_step_t));
    if (!more) {
        early_input_drop(e);
        return;
    }
    e->steps = more;
    e->steps[e->n++] = *step;
    device_view_t v;
    device_state_view(e->dev, &v);
    e->input_ms = v.input_ms;
}

/* The devices whose warm-up time is over: was the state late? */
static void early_look(uint64_t now) {
    for (size_t i = g_early_n; i-- > 0;) {
        orch_early_t *e = &g_early[i];
        if (now < e->ready_ms) continue;
        device_view_t v;
        device_state_view(e->dev, &v);
        int same = e->n && v.power_ms == e->power_ms && v.input_ms == e->input_ms;
        if (!e->again) e->again = v.power_late && v.power == 1;
        if (!same || !e->again) early_drop(e);
    }
}

/* Nothing is being sent, nor asked for */
static int early_idle(void) {
    return !g_queue_len && !g_bg_len && !g_device_job[0] && !g_queued_act[0] && !orch_is_busy() && !orch_is_sending();
}

/* When the machine has something to do for these devices: 0 no */
static int early_waits(uint64_t *next) {
    *next = 0;
    for (size_t i = 0; i < g_early_n; i++) {
        if (g_early[i].again && !early_idle()) continue;
        uint64_t t = g_early[i].again ? 1 : g_early[i].ready_ms;
        if (!*next || t < *next) *next = t;
    }
    return *next != 0;
}

/* The input command of a device whose state was late goes out again, as a device-power job (g_device_job):
 * the activity and its state stay, a switch waits until the commands are out. 1: it begins. */
static int early_start(void) {
    if (!early_idle()) return 0;
    size_t i = 0;
    while (i < g_early_n && !g_early[i].again) i++;
    if (i == g_early_n) return 0;
    orch_early_t *e = &g_early[i];
    if (e->steps[0].input_revision && e->steps[0].skip == ORCH_SKIP_INPUT && !e->steps[0].always) {
        /* a menu walk: from the input the device came up on, which its source has said with the "on" */
        device_view_t v;
        device_state_view(e->dev, &v);
        size_t n = 0;
        orch_step_t *walk = v.shown_input[0] ? (orch_step_t *)calloc(ORCH_INPUT_STEPS_MAX, sizeof(orch_step_t)) : NULL;
        if (walk && orch_build_input(e->dev, e->steps[0].input_key, v.shown_input, walk, ORCH_INPUT_STEPS_MAX, &n) == 0 &&
            (!n || walk[0].type == STEP_ACT_DEVICE_CMD)) {
            free(e->steps);
            e->steps = walk;
            e->n = n;
        } else {
            free(walk);
        }
    }
    if (e->n) {
        for (size_t k = 0; k < e->n; k++) {
            orch_step_t *s = &e->steps[k];
            s->left_out = s->retried = s->repair = 0;
            s->complete = s->on_fail = s->retry = s->verify = 0;
            s->stop_idx = 0;
            s->start_part = 1;
        }
        HUB_LOG_INFO("Orch: device %s was off though its state said on: its input command goes out again", e->dev);
        g_failed_steps = 0;
        orch_enqueue_steps(e->steps, e->n);
        g_job_request_id[0] = '\0';
        snprintf(g_device_job, sizeof(g_device_job), "%s", e->dev);
        g_device_job_on = g_job_leaves = g_job_again = 1;
        g_job_id = ++g_job_seq;
        if (g_job_id == 0) g_job_id = ++g_job_seq;
        g_job_warm_idx = SIZE_MAX;
        g_job_warm_ms = 0;
        g_job_warm_from = e->n;
        g_job_cmd_end = 0;
        g_job_failed = 0;
        g_job_sent = 1;
        g_job_prev_had = 0;
        pthread_mutex_lock(&g_act_lock);
        set_state(g_state); /* the event carries sending true */
        pthread_mutex_unlock(&g_act_lock);
    }
    early_drop(e);
    return g_device_job[0] != '\0';
}

/* ---- If steps (docs/API.md 4.6c, design 4.1) ------------------------------------------------- */

/* The devices that a condition reads "at start", as they were when the transition began (if_start_take()):
 * their state and the Hub's estimate. Kept while a transition takes over from another one, and for the next one
 * when it failed or was cancelled at most IF_START_KEPT_MS ago; dropped with g_warm (warm_end()). Queue lock. */
#define IF_START_KEPT_MS (5 * 60 * 1000)
typedef struct {
    char id[32];
    cond_read_t state, guess;
} if_start_t;
static if_start_t *g_if_start;
static size_t g_if_start_n;

/* The branches that the If steps of a start sequence took, by their place in it (orch_step_t.if_nr), with
 * step_cond_key() of the condition: an edited one is decided again. Of the running activity, for Help and a restart, and
 * of the start that runs, which become the first at its Switched marker. RAM only. Queue lock. */
typedef struct {
    uint32_t key; /* 0: not decided */
    int8_t result;
    uint8_t branch;
} if_kept_t;
typedef struct {
    char activity[32];
    if_kept_t at[MAX_ACTIVITY_STEPS];
} if_book_t;
static if_book_t g_if_run, g_if_new;
/* The same of the current activity's stop sequence, for a transition that takes over in the middle of it */
static uint8_t g_if_stop[MAX_ACTIVITY_STEPS];

/* When the wait of the If step that a track is at began (IF_MAIN, IF_TAIL()), 0 not yet: it waits behind a
 * step of the same device on another track (if_behind()) */
static uint64_t g_if_began[3];
#define IF_MAIN 0
#define IF_TAIL(a) (1 + (a))

/* How a condition is looked at */
typedef enum {
    IF_LOOK_STEP,   /* the machine is at the step: it may wait */
    IF_LOOK_REPAIR, /* at a step of Help or a restart: no start of a transition to look back to */
    IF_LOOK_HELP,   /* Help's list and dry run, a restart's dry run: the same, and it does not wait */
    IF_LOOK_PLAN    /* a dry run: everything as it is now */
} if_look_t;
#define IF_WAITS (-2) /* no result yet */

/* What a condition was decided by, and how */
typedef struct {
    int result;                      /* COND_* */
    int branch;                      /* STEP_BRANCH_* */
    int kept;                        /* decided before: by nothing now */
    int waits;                       /* IF_WAITS: the first leaf that is waited for, from 1 */
    cond_read_t read[STEP_COND_LEAVES];
    uint8_t guess[STEP_COND_LEAVES]; /* the Hub's estimate */
} if_end_t;

static void cond_unknown(cond_read_t *r) {
    memset(r, 0, sizeof(*r));
    r->available = r->power = r->link = COND_UNKNOWN;
}

/* A device as it is now, by the one rule which state counts (device_state_view()). *again: when a value that
 * is set aside counts, 0 none is */
static void cond_state(const char *dev, cond_read_t *r, uint64_t *again) {
    device_view_t v;
    char host[32];
    cond_unknown(r);
    device_state_view(dev, &v);
    if (v.known_source) r->available = v.available != 0;
    r->power = (int8_t)v.power;
    snprintf(r->input, sizeof(r->input), "%s", v.input);
    if (hw_device_bt_host(dev, host, sizeof(host))) r->link = (int8_t)device_state_link(host);
    *again = v.until_ms > 0 ? (uint64_t)v.until_ms : 0;
}

static int act_uses(const struct activity_inventory *acts, const char *act, const char *dev) {
    for (int i = 0; i < acts->count; i++) {
        const struct activity_item *a = &acts->items[i];
        for (int d = 0; strcmp(a->id, act) == 0 && d < a->device_count; d++)
            if (strcmp(a->device_ids[d], dev) == 0) return 1;
    }
    return 0;
}

/* The Hub's estimate (design 5), as a switch is built from it: on are the devices of the current activity,
 * with what a transition or a device-power job has changed since; the input is the last one a command
 * selected. */
static void cond_guess(const struct activity_inventory *acts, const char *dev, cond_read_t *r) {
    char cur[sizeof(g_current_act)];
    int w = warm_find(dev);
    cond_unknown(r);
    current_act_copy(cur, sizeof(cur));
    char side[sizeof(g_side)];
    side_copy(side, sizeof(side));
    config_input_estimate(dev, r->input);
    if (w >= 0) r->power = (int8_t)g_warm[w].on;
    else if (strcmp(cur, ORCH_POWEROFF_ID) != 0 && act_uses(acts, cur, dev)) r->power = COND_TRUE;
    else if (side[0] && act_uses(acts, side, dev)) r->power = COND_TRUE;
    else /* a transition that has nothing to switch at a device of its target: it is on already */
        r->power = orch_is_busy() && strcmp(g_target_act, ORCH_POWEROFF_ID) != 0 && act_uses(acts, g_target_act, dev)
                       ? COND_TRUE : COND_FALSE;
}

static struct activity_inventory *acts_load(void) {
    struct activity_inventory *acts = (struct activity_inventory *)calloc(1, sizeof(*acts));
    if (acts && load_activity_inventory(acts) == 0) return acts;
    free(acts);
    return NULL;
}
static void acts_free(struct activity_inventory *acts) {
    if (acts) free_activity_inventory(acts);
    free(acts);
}

static void if_start_drop(void) {
    free(g_if_start);
    g_if_start = NULL;
    g_if_start_n = 0;
}

/* The daemon starts: nothing is known of what ran before */
static void if_forget(void) {
    if_start_drop();
    memset(&g_if_run, 0, sizeof(g_if_run));
    memset(&g_if_new, 0, sizeof(g_if_new));
}

static int if_start_leaf(const cJSON *leaf, void *user) {
    (void)user;
    char id[32];
    size_t i = 0;
    if (!cJSON_GetObjectItemCaseSensitive(leaf, "at")) return 0;
    cond_device_id(cJSON_GetObjectItemCaseSensitive(leaf, "deviceId"), id, sizeof(id));
    while (i < g_if_start_n && strcmp(g_if_start[i].id, id) != 0) i++;
    if (i < g_if_start_n || i >= ORCH_WARM_MAX) return 0;
    if_start_t *more = (if_start_t *)realloc(g_if_start, (i + 1) * sizeof(*more));
    if (!more) return 0; /* unknown then */
    g_if_start = more;
    memset(&more[i], 0, sizeof(more[i]));
    snprintf(more[i].id, sizeof(more[i].id), "%s", id);
    g_if_start_n++;
    return 0;
}

static int if_start_list(cJSON *steps, const char *name, void *user) {
    (void)name;
    const cJSON *st;
    cJSON_ArrayForEach(st, steps)
        if (step_is_if(st)) cond_leaves_each(cJSON_GetObjectItemCaseSensitive(st, "when"), 1, if_start_leaf, user);
    return 0;
}

/* A transition begins: the devices that any activity asks for "at start" (a switch may take over from this
 * one, and keeps what is taken here). Before anything of the plan is noted in g_warm. */
static void if_start_take(void) {
    static const char *const seqs[] = {"startSequence", "stopSequence"};
    cfg_snap_t *snap = NULL;
    const cJSON *a = NULL, *root = config_store_activities_acquire(&snap);
    const cJSON *list = cJSON_IsArray(root) ? root : cJSON_GetObjectItemCaseSensitive(root, "activities");
    if_start_drop();
    cJSON_ArrayForEach(a, list)
        for (int s = 0; s < 2; s++)
            step_lists_each(cJSON_GetObjectItemCaseSensitive(a, seqs[s]), seqs[s], if_start_list, NULL);
    config_store_release(&snap);
    if (!g_if_start_n) return;
    struct activity_inventory *acts = acts_load();
    for (size_t i = 0; i < g_if_start_n; i++) {
        uint64_t again;
        cond_state(g_if_start[i].id, &g_if_start[i].state, &again);
        if (acts) cond_guess(acts, g_if_start[i].id, &g_if_start[i].guess);
        else cond_unknown(&g_if_start[i].guess);
    }
    acts_free(acts);
}

/* A leaf of the condition may wait, and another track (not slot) waits for a step of its device: what that
 * one leads to is not known yet */
static int if_behind(const step_cond_t *c, int slot) {
    for (int t = IF_MAIN; t <= IF_TAIL(TAIL_HELD); t++) {
        const orch_step_t *s = NULL;
        if (t == slot) continue;
        if (t == IF_MAIN) {
            if (g_step_state == ORCH_STEP_ACK || g_step_state == ORCH_STEP_STATE || g_step_state == ORCH_STEP_REPAIR)
                s = &g_queue[g_wait.i];
        } else if (g_tail_wait[t - 1].on) {
            s = &g_bg_queue[g_tail_wait[t - 1].pos].step;
        }
        for (int i = 0; s && s->type != STEP_ACT_IF && i < c->nleaves; i++)
            if (c->leaf[i].wait_ms && strcmp(c->leaf[i].device_id, s->device_id) == 0) return 1;
    }
    return 0;
}

/* Reads the leaves and gives the condition's result, or IF_WAITS while an unknown one may still become known
 * and matters (then *next: when to look again without a change of the state). A leaf that waits takes the
 * Hub's estimate only when its wait is over. given: the activities, for the estimate, NULL: loaded when needed. */
static int if_look(const step_cond_t *c, if_look_t how, int slot, uint64_t now, const struct activity_inventory *given,
                   if_end_t *e, uint64_t *next) {
    int8_t v[STEP_COND_LEAVES];
    const int stands = how == IF_LOOK_STEP || how == IF_LOOK_REPAIR;
    struct activity_inventory *acts = NULL;
    memset(v, COND_UNKNOWN, sizeof(v));
    memset(e, 0, sizeof(*e));
    *next = UINT64_MAX;
    if (stands && !g_if_began[slot] && !if_behind(c, slot)) g_if_began[slot] = now;
    for (int i = 0; i < c->nleaves; i++) {
        const step_leaf_t *l = &c->leaf[i];
        cond_read_t *r = &e->read[i];
        const if_start_t *was = NULL;
        uint64_t again = 0;
        int start = l->at_start && how != IF_LOOK_PLAN;
        for (size_t k = 0; start && how == IF_LOOK_STEP && k < g_if_start_n; k++)
            if (strcmp(g_if_start[k].id, l->device_id) == 0) was = &g_if_start[k];
        if (!start) cond_state(l->device_id, r, &again);
        else if (was) *r = was->state;
        else cond_unknown(r);
        v[i] = (int8_t)cond_leaf_value(l, r);
        if (v[i] != COND_UNKNOWN) continue;
        uint64_t end = !stands ? 0 : g_if_began[slot] ? g_if_began[slot] + l->wait_ms : UINT64_MAX;
        if (l->wait_ms && now < end) {
            if (!e->waits) e->waits = i + 1;
            if (end < *next) *next = end;
            if (again > now && again < *next) *next = again;
            continue;
        }
        if (!l->assumed || (start && !was)) continue;
        cond_read_t guess;
        cond_unknown(&guess);
        if (was) guess = was->guess;
        else if (given || acts || (acts = acts_load())) cond_guess(given ? given : acts, l->device_id, &guess);
        if (r->power == COND_UNKNOWN) r->power = guess.power;
        if (!r->input[0]) memcpy(r->input, guess.input, sizeof(r->input));
        e->guess[i] = 1;
        v[i] = (int8_t)cond_leaf_value(l, r);
    }
    acts_free(acts);
    e->result = step_cond_value(c, v);
    e->branch = step_cond_branch(c, e->result);
    return e->result == COND_UNKNOWN && e->waits ? IF_WAITS : e->result;
}

/* What the running activity's start decided for the If step at place nr, NULL: not known, or the condition is
 * another one now */
static const if_kept_t *if_kept(const char *activity, int nr, const step_cond_t *c) {
    if (nr < 1 || nr > MAX_ACTIVITY_STEPS || strcmp(g_if_run.activity, activity) != 0) return NULL;
    const if_kept_t *k = &g_if_run.at[nr - 1];
    return k->key && k->key == step_cond_key(c) ? k : NULL;
}

static void if_keep(const orch_step_t *step, int of_start, const if_end_t *e) {
    if (step->stop_idx && step->stop_idx <= MAX_ACTIVITY_STEPS) g_if_stop[step->stop_idx - 1] = (uint8_t)e->branch;
    if (!of_start || step->if_nr < 1 || step->if_nr > MAX_ACTIVITY_STEPS) return;
    const if_kept_t k = {.key = step_cond_key(&step->cond), .result = (int8_t)e->result, .branch = (uint8_t)e->branch};
    char cur[sizeof(g_current_act)];
    current_act_copy(cur, sizeof(cur));
    if (strcmp(g_if_new.activity, g_target_act) == 0) g_if_new.at[step->if_nr - 1] = k;
    if (strcmp(cur, g_target_act) != 0) return;
    if (strcmp(g_if_run.activity, cur) != 0) { /* the Hub has restarted since that activity began */
        memset(&g_if_run, 0, sizeof(g_if_run));
        snprintf(g_if_run.activity, sizeof(g_if_run.activity), "%s", cur);
    }
    g_if_run.at[step->if_nr - 1] = k;
}

/* The condition of an If step the machine is at: 1 when it is decided, 0 while it waits. Help puts the
 * activity back as it is, and a restart runs its start again: with the branch that the start took. */
static int if_decide(const orch_step_t *step, int slot, int of_start, uint64_t now, if_end_t *e, uint64_t *next) {
    const if_kept_t *k = step->if_again ? if_kept(g_target_act, step->if_nr, &step->cond) : NULL;
    if (k) {
        memset(e, 0, sizeof(*e));
        e->result = k->result;
        e->branch = k->branch;
        e->kept = 1;
    } else if (if_look(&step->cond, step->if_again ? IF_LOOK_REPAIR : IF_LOOK_STEP, slot, now, NULL, e, next) == IF_WAITS) {
        return 0;
    }
    if_keep(step, of_start, e);
    ORCH_LOG("Orch: step '%s': %s%s, %s", step->description, cond_result_name(e->result),
             k ? " (as at the start)" : "", step_branch_name(e->branch));
    return 1;
}

/* The steps of a queue: the main one's, or the tails' (orch_bg_step_t begins with its step) */
#define STEP_OF(base, size, k) ((orch_step_t *)((char *)(base) + (size) * (k)))

/* The branch that runs moves up to the level of its If step at i, the steps of the other one are left out
 * (*first to *last, 0: there are none). Returns the place after both. */
static size_t if_take(void *base, size_t size, size_t n, size_t i, int branch, size_t *first, size_t *last) {
    const int level = STEP_OF(base, size, i)->level;
    int b = STEP_BRANCH_NONE;
    size_t k = i + 1;
    *first = *last = 0;
    for (; k < n && STEP_OF(base, size, k)->level > level; k++) {
        orch_step_t *s = STEP_OF(base, size, k);
        if (s->level == level + 1) b = s->branch;
        if (b == branch) {
            s->level--;
            continue;
        }
        s->level = (uint8_t)level;
        s->not_taken = 1;
        if (!*first) *first = k;
        *last = k;
    }
    return k;
}

/* What the devices of the condition were read as, for its frame and the dry run (docs/API.md 10.9) */
static cJSON *if_read_json(const step_cond_t *c, const if_end_t *e) {
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; arr && !e->kept && i < c->nleaves; i++) {
        const step_leaf_t *l = &c->leaf[i];
        const cond_read_t *r = &e->read[i];
        int before = 0; /* the same reading for an earlier leaf */
        for (int k = 0; k < i && !before; k++)
            before = strcmp(c->leaf[k].device_id, l->device_id) == 0 && c->leaf[k].at_start == l->at_start &&
                     e->guess[k] == e->guess[i] && (c->leaf[k].is == COND_IS_LINK) == (l->is == COND_IS_LINK);
        cJSON *o = before ? NULL : cJSON_CreateObject();
        if (!o) continue;
        cJSON_AddStringToObject(o, "deviceId", l->device_id);
        cJSON_AddStringToObject(o, "from", e->guess[i] ? "estimate" : "state");
        if (l->at_start) cJSON_AddStringToObject(o, "at", "start");
        if (l->is == COND_IS_LINK) {
            if (r->link != COND_UNKNOWN) cJSON_AddBoolToObject(o, "link_up", r->link);
        } else {
            if (r->available != COND_UNKNOWN) cJSON_AddBoolToObject(o, "available", r->available);
            cJSON_AddStringToObject(o, "power", r->power == 1 ? "on" : r->power == 0 ? "off" : "unknown");
            if (r->input[0]) cJSON_AddStringToObject(o, "input", r->input);
            else cJSON_AddNullToObject(o, "input");
        }
        cJSON_AddItemToArray(arr, o);
    }
    return arr;
}

static void frame_out(const orch_step_t *step, int nr, int total, orch_frame_t *f, uint64_t began, int err) {
    f->complete = step_complete_name(step->complete);
    f->elapsed_ms = (uint32_t)(get_now_ms() - began);
    f->device = step->type == STEP_ACT_IF ? step->cond.leaf[step->if_leaf].device_id : step->device_id;
    f->command = step->command_name;
    t_frame = f;
    g_progress_cb(g_target_act, g_state, nr, total, step->description, err, -1, g_cb_user_data);
    t_frame = NULL;
}

/* The frames of a decided If step, number nr: what it decided, and the numbers first to last of the steps that
 * do not run (0: none) */
static void if_frames(const orch_step_t *step, int nr, int total, int tail, const if_end_t *e, uint64_t began,
                      int first, int last) {
    if (!g_progress_cb) return;
    cJSON *read = if_read_json(&step->cond, e);
    orch_frame_t f = {.result = "decided", .reason = "", .tail = tail, .branch = step_branch_name(e->branch),
                      .condition = cond_result_name(e->result), .read = read};
    frame_out(step, nr, total, &f, began, 0);
    cJSON_Delete(read);
    if (!first) return;
    orch_frame_t left = {.result = "not_taken", .reason = "", .tail = tail, .last_step = last,
                         .branch = step_branch_name(e->branch == STEP_BRANCH_THEN ? STEP_BRANCH_ELSE : STEP_BRANCH_THEN)};
    frame_out(step, first, total, &left, began, 0);
}

static void step_frame(size_t i, int nr, const step_end_t *end, uint32_t ask_ms);

/* The main track is at the If step i, or still waits there: decided, the first step of its branch, or the one
 * after both, is due */
static void main_if(size_t i, int begins) {
    orch_step_t *step = &g_queue[i];
    uint64_t now = get_now_ms(), next;
    if (begins) {
        AT_SET(g_state_waits, 1); /* before the first look */
        g_if_began[IF_MAIN] = 0;
        g_step_began_ms = now;
        memset(&g_wait, 0, sizeof(g_wait));
        g_wait.i = i;
        g_current_step = i + 1;
        g_next_deadline_ms = now;
    }
    if_end_t e;
    if (!if_decide(step, IF_MAIN, step->start_part, now, &e, &next)) {
        g_wait.next = next;
        g_step_state = ORCH_STEP_STATE;
        step->if_leaf = (uint8_t)(e.waits - 1);
        if (begins) step_frame(i, (int)i + 1, &(step_end_t){.res = RES_NONE}, 0);
        return;
    }
    size_t first, last;
    if_take(g_queue, sizeof(g_queue[0]), g_queue_len, i, e.branch, &first, &last);
    if (step->stop_idx > g_stop_done) g_stop_done = step->stop_idx;
    g_step_state = ORCH_STEP_DUE;
    if_frames(step, (int)i + 1, (int)g_queue_len, 0, &e, g_step_began_ms, first ? (int)first + 1 : 0, (int)last + 1);
}

/* The same for the tail step pos. The later steps of its tail move by its wait, those after its branches also
 * by the time the one that runs takes; not a power off that waits for the end of its device's warm-up. */
static void tail_if(size_t pos, int begins) {
    const int anchor = g_bg_queue[pos].anchor_step, a = TAIL_OF(anchor);
    orch_step_t *step = &g_bg_queue[pos].step;
    uint64_t now = get_now_ms(), next;
    if (begins) {
        AT_SET(g_state_waits, 1);
        g_if_began[IF_TAIL(a)] = 0;
        memset(&g_tail_wait[a], 0, sizeof(g_tail_wait[a]));
        g_tail_wait[a].pos = pos;
    }
    if_end_t e;
    if (!if_decide(step, IF_TAIL(a), step->start_part || anchor == 4, now, &e, &next)) {
        g_tail_wait[a].next = next;
        g_tail_wait[a].on = g_tail_wait[a].state = 1;
        step->if_leaf = (uint8_t)(e.waits - 1);
        if (begins) tail_frame(pos, &(step_end_t){.res = RES_NONE});
        return;
    }
    g_tail_wait[a].on = 0;
    size_t first, last;
    pthread_mutex_lock(&g_bg_lock);
    const uint32_t waited = (uint32_t)(now - g_bg_queue[pos].began_ms), ran = step->branch_ms[e.branch - 1];
    const size_t end = if_take(g_bg_queue, sizeof(g_bg_queue[0]), g_bg_len, pos, e.branch, &first, &last);
    for (size_t b = pos + 1; b < g_bg_len; b++) {
        orch_bg_step_t *s = &g_bg_queue[b];
        if (s->step.not_taken) s->executed = 1;
        if (s->executed || s->anchor_step != anchor || s->step.held) continue;
        const uint32_t plan = b < end ? 0 : ran;
        s->plan_offset_ms += plan;
        s->relative_offset_ms += plan + waited;
        s->target_time_ms += plan + waited;
    }
    pthread_mutex_unlock(&g_bg_lock);
    if_frames(step, TAIL_NR(pos), TAIL_NR(g_bg_len) - 1, 1, &e, g_bg_queue[pos].began_ms, first ? TAIL_NR(first) : 0, TAIL_NR(last));
}

static int tail_slot(const orch_bg_step_t *s) { return s->step.held ? TAIL_HELD : TAIL_OF(s->anchor_step); }

/* A tail step whose time has come goes behind the one its tail waits for (g_bg_lock held); on a tail of two
 * parts (tail_has_if()) behind the one of its own part */
static int tail_behind(size_t b) {
    const int a = TAIL_OF(g_bg_queue[b].anchor_step), held = a == TAIL_OF(4) && g_tail_wait[TAIL_HELD].on;
    if (!held && !g_tail_wait[a].on) return 0;
    if (a != TAIL_OF(4) || !tail_has_if()) return 1;
    return g_bg_queue[b].step.held ? held : g_tail_wait[a].on;
}

/* When a track that waits at an If step looks again */
static uint64_t if_next_ms(const orch_step_t *step, int slot, uint64_t next, uint64_t now) {
    return step->type == STEP_ACT_IF && !g_if_began[slot] && !if_behind(&step->cond, slot) ? now : next;
}

int orch_branch_of(const struct activity_inventory *acts, const char *activity_id, int nr, const step_cond_t *cond, int *kept) {
    queue_lock();
    const if_kept_t *k = if_kept(activity_id, nr, cond);
    int branch = k ? k->branch : STEP_BRANCH_NONE;
    if (!k) {
        if_end_t e;
        uint64_t next;
        if_look(cond, IF_LOOK_HELP, IF_MAIN, get_now_ms(), acts, &e, &next);
        branch = e.branch;
    }
    queue_unlock();
    *kept = k != NULL;
    return branch;
}

/* The input walk at a step with late_input begins where it was planned from: the input that the state shows, else
 * the Hub's estimate, as the builder takes it */
static int input_walk_holds(const orch_step_t *step) {
    device_view_t v;
    char now[64];
    device_state_view(step->device_id, &v);
    if (v.input[0]) snprintf(now, sizeof(now), "%s", v.input);
    else config_input_estimate(step->device_id, now);
    return step->late_from && sr_input_key(now) == step->late_from;
}

/* The input walk that begins at main step i was planned from an input its device is not on: a step before it
 * failed, or is in a branch. Worked out again now. A shorter one leaves places empty (not_taken), so the
 * numbers of the other steps stay; a longer one moves them. */
static void input_walk_again(size_t i) {
    orch_step_t *was = &g_queue[i];
    size_t n = 0, len = 1;
    const uint32_t key = was->late_input;
    was->late_input = 0;
    while (was->input_revision && !g_queue[i + len - 1].input_end && i + len < g_queue_len &&
           g_queue[i + len].input_revision == was->input_revision) len++;
    orch_step_t *walk = (orch_step_t *)calloc(ORCH_INPUT_STEPS_MAX, sizeof(*walk));
    int ok = walk && orch_build_input(was->device_id, key, NULL, walk, ORCH_INPUT_STEPS_MAX, &n) == 0 &&
             (n <= len || g_queue_len + n - len <= ORCH_MAX_STEPS);
    if (!ok) { /* the walk that was planned could end on any input */
        HUB_LOG_WARN("Orch: step '%s' cannot be worked out again, not sent", was->description);
        was->type = STEP_ACT_INPUT_UNAVAILABLE;
        was->input_revision = 0;
        was->input_end = 0;
        n = 1;
    } else if (n > len) {
        memmove(&g_queue[i + n], &g_queue[i + len], (g_queue_len - i - len) * sizeof(*walk));
        g_tail_first += n - len;
        AT_SET(g_queue_len, g_queue_len + n - len);
    }
    for (size_t k = 0; ok && k < n; k++) {
        walk[k].start_part = 1;
        walk[k].repair = g_queue[i].repair;
        walk[k].rerun = g_queue[i].rerun;
        walk[k].plan_ms = walk[k].delay_ms ? walk[k].delay_ms : 50;
    }
    if (ok) memcpy(&g_queue[i], walk, n * sizeof(*walk));
    free(walk);
    for (size_t k = n; k < len; k++) g_queue[i + k].not_taken = 1;
}

/* The device state leaves the tail step pos out: the rest of its macro too. The later steps of its tail
 * move forward while nothing of its part has gone out (seq_due()), else they keep their times. */
static void tail_step_left(size_t pos, const step_end_t *end, uint64_t now) {
    uint16_t group = g_bg_queue[pos].step.macro_group;
    int anchor = g_bg_queue[pos].anchor_step;
    uint64_t due = 0;
    pthread_mutex_lock(&g_bg_lock);
    size_t next = pos + 1;
    g_bg_queue[pos].step.left_out = 1;
    for (; group && next < g_bg_len && g_bg_queue[next].step.macro_group == group; next++)
        g_bg_queue[next].executed = g_bg_queue[next].step.left_out = 1;
    while (next < g_bg_len && (g_bg_queue[next].anchor_step != anchor || g_bg_queue[next].step.not_taken || bg_apart(next, pos))) next++;
    if (next < g_bg_len && !SEQ_OF(anchor)->out)
        due = seq_due(SEQ_OF(anchor), SEQ_OF(anchor)->since_ms + g_bg_queue[next].plan_offset_ms,
                      SEQ_OF(anchor)->planned_ms + g_bg_queue[next].plan_offset_ms, now);
    pthread_mutex_unlock(&g_bg_lock);
    tail_frame(pos, end);
    if (!due) return;
    bg_next_at(pos, due);
    bg_not_before(pos, due);
}

/* The tail track: the tail steps that are due (at most ORCH_BG_STEPS_PER_PASS, the rest at the
 * next pass) are claimed under g_bg_lock, then sent, in queue order. A step that must be
 * acknowledged or verified holds up the later ones of its own tail. When none is left the track
 * ends (sending false, if the main track has ended too). */
static void tail_track_run(uint64_t now) {
    if (g_bg_len > 0) {
        for (int a = 0; a < TAIL_WAITS; a++) {
            if (!g_tail_wait[a].on) continue;
            if (g_bg_queue[g_tail_wait[a].pos].step.type == STEP_ACT_IF) {
                tail_if(g_tail_wait[a].pos, 0);
                continue;
            }
            if (!(g_tail_wait[a].state ? state_wait_over(&g_bg_queue[g_tail_wait[a].pos].step, &g_tail_wait[a].end,
                                                         g_tail_wait[a].until, now, &g_tail_wait[a].next)
                                       : flight_end(&g_tail_wait[a].end, g_tail_wait[a].until, now))) continue;
            g_tail_wait[a].on = 0;
            step_end_t end = g_tail_wait[a].end;
            tail_step_end(g_tail_wait[a].pos, &end);
        }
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
                if (!found && sent < ORCH_BG_STEPS_PER_PASS && ts == ORCH_TAIL_DUE && !tail_behind(b)) {
                    due = g_bg_queue[b].step;
                    due_target = g_bg_queue[b].target_time_ms;
                    g_bg_queue[b].executed = 1;
                    if (!due.retried) g_bg_queue[b].began_ms = get_now_ms();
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
            step_end_t end;
            if (due.type == STEP_ACT_IF) {
                tail_if(pos, 1);
                continue;
            }
            if (step_left_out(&due, TAIL_NR(pos), &end)) {
                estimate_input(&due, &end);
                tail_step_left(pos, &end, start);
                now = start;
                continue;
            }
            SEQ_OF(g_bg_queue[pos].anchor_step)->out = 1;
            if (toggle_left_out(&due, TAIL_NR(pos), &end)) {
                tail_frame(pos, &end); /* the later ones keep their times */
                continue;
            }
            if (!send_step(&due, TAIL_NR(pos), 1, &end)) return; /* cancelled, or a new transition took over */
            early_note_power(&due, &end);
            early_note_input(&due, end.sent_ms);
            /* A held step's key goes down later than planned by how late the loop reached the step
             * (another send waited its gap in this loop) and by the gap its own press waited, and
             * hw_hold.c counts the hold from key down: the steps planned after it move by both, or
             * the next one would go out before the release and end the held key (same transport). */
            if (end.rc == 0 && due.type == STEP_ACT_DEVICE_CMD && due.hold_ms > 0) {
                uint64_t late = start > due_target ? start - due_target : 0;
                uint64_t shift = late + hw_last_send_wait_ms();
                if (shift > 0) bg_shift_after(pos, shift > UINT32_MAX ? UINT32_MAX : (uint32_t)shift);
            }
            int state = due.complete == STEP_COMPLETE_VERIFIED && !step_has_failed(&due, &end);
            if (state || end.token) {
                int a = tail_slot(&g_bg_queue[pos]);
                uint64_t t = get_now_ms();
                g_tail_wait[a].pos = pos;
                g_tail_wait[a].state = state;
                g_tail_wait[a].until = t + ORCH_ACK_MAX_MS;
                g_tail_wait[a].on = !state || !state_wait_begin(&due, &end, t, &g_tail_wait[a].until, &g_tail_wait[a].next);
                g_tail_wait[a].end = end;
                if (g_tail_wait[a].on) tail_frame(pos, &end);
                else tail_step_end(pos, &end);
            } else if (step_has_failed(&due, &end)) {
                tail_step_end(pos, &end);
            } else {
                tail_frame(pos, &end); /* the later ones keep their times */
            }
        }
        if (!any_pending && !g_tail_wait[0].on && !g_tail_wait[1].on && !g_tail_wait[TAIL_HELD].on) {
            pthread_mutex_lock(&g_bg_lock);
            AT_SET(g_bg_len, 0);
            pthread_mutex_unlock(&g_bg_lock);
            if (g_step_state == ORCH_STEP_NONE) {
                /* the last background step went out: publish sending false */
                warm_end();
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
    orch_seq_t *seq = seq_begins(&g_seq[step->start_part], now);
    seq_waits(g_queue, g_current_step, step->start_part, &seq->since_ms, &seq->planned_ms);
    if (step->type == STEP_ACT_STOP_SWITCHED) {
        tail_anchor(1, now);
        g_stop_done = ORCH_STOP_ALL;
        main_track_next();
        return;
    }
    tail_anchor(4, now);
    if (!step->if_again) g_if_run = g_if_new;
    pthread_mutex_lock(&g_act_lock);
    reach_target();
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
 * (Running or Idle, "Transition completed"), a device-power job in the activity it ran in.
 * Returns 1 while something is still to be sent. */
static int sequence_end(void) {
    /* the main queue is done: empty it before the state event, so the event says whether
     * background steps are still to be sent */
    main_track_clear();
    if (g_device_job[0]) {
        /* a device-power job: no activity changed, so no "Transition completed" frame; the state
         * event below says nothing is being sent any more */
        if (g_job_again)
            ORCH_LOG("Orch: device %s got its input command again, %d step(s) not sent", g_device_job, g_failed_steps);
        else
            ORCH_LOG("Orch: device %s powered %s, %d step(s) not sent", g_device_job, g_device_job_on ? "on" : "off",
                     g_failed_steps);
        if (!g_job_again) {
            /* what it switched stays known until the next switch, as after a cancel: no activity
             * says that the device is on, and a second toggle would switch it back */
            job_note_kind();
            warm_old();
            if (!g_left_act[0] && g_warm_n) left_set(g_current_act, 1);
        }
        g_job_again = 0;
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
        warm_end();
        return (g_bg_len > 0 || g_queue_len > 0) ? 1 : 0;
    }
    pthread_mutex_lock(&g_act_lock);
    if (g_state != ORCH_STATE_RUNNING && g_state != ORCH_STATE_IDLE) {
        reach_target();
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
    warm_end();
    return (g_bg_len > 0 || g_queue_len > 0) ? 1 : 0;
}

/* The frame of main step i, with the number nr (frame_send()). None for a device-power job. */
static void step_frame(size_t i, int nr, const step_end_t *end, uint32_t ask_ms) {
    if (!g_device_job[0]) frame_send(&g_queue[i], nr, (int)g_queue_len, 0, end, g_step_began_ms, ask_ms);
}

/* The problem of main step i, for the state event that follows. Queue lock held. */
static void problem_set(int kind, size_t i, const step_end_t *end) {
    const orch_step_t *step = &g_queue[i];
    pthread_mutex_lock(&g_act_lock);
    memset(&g_problem, 0, sizeof(g_problem));
    if (kind == ORCH_PROBLEM_ASK) g_problem.kind = ORCH_PROBLEM_ASK;
    else g_problem.kind = ORCH_PROBLEM_FAILED;
    snprintf(g_problem.activity, sizeof(g_problem.activity), "%s", g_target_act);
    g_problem.step = (int)i + 1;
    snprintf(g_problem.device, sizeof(g_problem.device), "%s", step->device_id);
    snprintf(g_problem.command, sizeof(g_problem.command), "%s", step->command_name);
    snprintf(g_problem.reason, sizeof(g_problem.reason), "%s", end->reason[0] ? end->reason : "not sent");
    g_problem_seq++;
    pthread_mutex_unlock(&g_act_lock);
}

/* on_fail abort: the transition ends in the activity the Hub is in, its tails with it. The devices
 * it switched stay listed (g_warm), and so does how far the stop sequence got: the next request is
 * a takeover, so a retry sends no power toggle twice and a stop switches off what is on. Help that
 * fails just ends: its activity goes on running. */
static void transition_fail(size_t i, const step_end_t *end) {
    int help = help_runs();
    int rerun = !help && rerun_runs(); /* a restart or an Off re-send: no switch either */
    HUB_LOG_WARN("Orch: %s to %s ends at step %zu '%s': %s",
                 help ? "Help" : rerun ? "the restart or re-send" : "the switch", g_target_act, i + 1,
                 g_queue[i].description, end->reason[0] ? end->reason : "not sent");
    if (!help) problem_set(ORCH_PROBLEM_FAILED, i, end);
    if (!(help || rerun) || !g_left_act[0]) left_set(g_target_act, help || rerun);
    int failed = g_failed_steps;
    early_steps_drop(); /* as after a cancel */
    main_track_clear();
    g_gen++;
    if (hold_active()) g_release_held = 1;
    orch_enqueue_bg_steps(NULL, 0, 0);
    clear_activity_target();
    pthread_mutex_lock(&g_act_lock);
    set_state(strcmp(g_current_act, ORCH_POWEROFF_ID) == 0 ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
    write_activity_mirror(g_current_act);
    char cur[sizeof(g_current_act)];
    snprintf(cur, sizeof(cur), "%s", g_current_act);
    orch_state_t st = g_state;
    pthread_mutex_unlock(&g_act_lock);
    if (g_progress_cb) g_progress_cb(cur, st, 0, 0, "Transition failed", 0, failed, g_cb_user_data);
    if (g_recheck_current && !hold_active()) {
        g_recheck_current = 0;
        orch_check_current_known();
    }
}

static void main_step_end(size_t i, const step_end_t *end);

static void repair_start(size_t i, const step_end_t *end, int ask) {
    g_wait.i = i;
    g_wait.ask = ask;
    g_wait.end = *end;
    g_wait.until = get_now_ms() + (ask ? ORCH_ASK_MAX_MS : ORCH_RETRY_PAUSE_MS);
    g_step_state = ORCH_STEP_REPAIR;
    if (ask) {
        problem_set(ORCH_PROBLEM_ASK, i, end);
        pthread_mutex_lock(&g_act_lock);
        set_state(g_state);
        pthread_mutex_unlock(&g_act_lock);
    }
    step_end_t waiting = *end;
    waiting.res = RES_NONE;
    step_frame(i, (int)i + 1, &waiting, ask ? ORCH_ASK_MAX_MS : 0);
}

/* The question ends without a second send: the step has failed, and the sequence goes on (or fails,
 * when the answer was to abort) */
static void repair_go_on(void) {
    step_end_t end = g_wait.end;
    if (g_queue[g_wait.i].on_fail == STEP_ON_FAIL_ASK) g_queue[g_wait.i].on_fail = STEP_ON_FAIL_NONE;
    problem_clear(ORCH_PROBLEM_ASK);
    pthread_mutex_lock(&g_act_lock);
    set_state(g_state);
    pthread_mutex_unlock(&g_act_lock);
    main_step_end(g_wait.i, &end);
}

int orch_step_answer(const char *activity, int step, orch_answer_t answer) {
    queue_lock();
    int rc = -3;
    if (g_step_state == ORCH_STEP_REPAIR && g_wait.ask && step == (int)g_wait.i + 1 &&
        (!activity || strcmp(activity, g_target_act) == 0)) {
        rc = 0;
        ORCH_LOG("Orch: step %zu '%s': %s", g_wait.i + 1, g_queue[g_wait.i].description,
                 answer == ORCH_ANSWER_RETRY ? "sent again" : answer == ORCH_ANSWER_SKIP ? "goes on without it" : "stop");
        if (answer == ORCH_ANSWER_RETRY) {
            problem_clear(ORCH_PROBLEM_ASK);
            pthread_mutex_lock(&g_act_lock);
            set_state(g_state);
            pthread_mutex_unlock(&g_act_lock);
            step_again(&g_queue[g_wait.i]); /* elapsedMs goes on from the first send */
            g_current_step = macro_begin(main_at, g_wait.i);
            g_step_state = ORCH_STEP_DUE;
        } else {
            if (answer == ORCH_ANSWER_ABORT) g_queue[g_wait.i].on_fail = STEP_ON_FAIL_ABORT;
            repair_go_on();
        }
    }
    queue_unlock_wake();
    return rc;
}

/* Main step i has ended (end->res known): its failure is repaired (Repair), or it is over: counted,
 * reported, and the next step is due after its delay */
static void main_step_end(size_t i, const step_end_t *end) {
    orch_step_t *step = &g_queue[i];
    int failed = step_has_failed(step, end);
    int job_power = g_device_job[0] && i < g_job_cmd_end && step->power_cmd;
    /* a request that waits takes over: nothing is repaired for it */
    if (failed && !(g_queued_act[0] && at_boundary())) {
        if (step->on_fail == STEP_ON_FAIL_RETRY && !step->retried && retry_allowed(step, end->sent_ms)) {
            step_again(step);
            repair_start(i, end, 0);
            return;
        }
        /* the user is not asked about a device-power job: its caller has the answer already */
        if (step->on_fail == STEP_ON_FAIL_ASK && !g_device_job[0]) {
            repair_start(i, end, 1);
            return;
        }
    }
    if (failed) g_failed_steps++;
    if (step->stop_idx > g_stop_done) g_stop_done = step->stop_idx;
    if (failed && job_power) job_power_failed();

    /* a stopOnError step of a macro sent inline failed: the rest of the macro is not sent (the macro
     * runner stops there too), and the gap after the macro follows */
    if (failed && step->macro_stop && step->macro_group) {
        size_t last = i;
        while (last + 1 < g_queue_len && g_queue[last + 1].macro_group == step->macro_group) {
            last++;
            HUB_LOG_WARN("Orch: step '%s' not sent: its macro stopped at an earlier step", g_queue[last].description);
        }
        if (last > i) {
            g_next_deadline_ms = get_now_ms() + (g_queue[last].delay_ms ? g_queue[last].delay_ms : 50);
            g_current_step = last + 1;
        }
    }
    main_track_wait(g_next_deadline_ms);

    step_frame(i, (int)g_current_step, end, 0); /* a macro that stopped: with its last step's number */
    if (failed && step->input_revision) {
        while (!g_queue[g_current_step - 1].input_end && g_current_step < g_queue_len &&
               g_queue[g_current_step].input_revision == step->input_revision)
            g_current_step++;
    }
    /* the step boundary: a request that waited for it takes over now, without the delay */
    if (g_queued_act[0] && at_boundary()) {
        orch_start_queued();
        return;
    }
    if (!failed || step->on_fail != STEP_ON_FAIL_ABORT) return;
    if (g_device_job[0]) {
        if (!g_job_sent) job_power_failed(); /* its power command does not go out: the device stays as it was */
        HUB_LOG_WARN("Orch: the other steps of device %s are not sent: '%s' failed", g_device_job, step->description);
        g_current_step = g_queue_len;
        g_step_state = ORCH_STEP_DUE;
    } else {
        transition_fail(i, end);
    }
}

/* The device state leaves step i of a queue of n out, and with it the rest of its macro or of its input
 * menu walk (*walk: the step after them). Once something of its part s has gone out, their hold and delay
 * stay (*wait). Before that they go, with the Delay steps after them, but for what is left for a device
 * that was switched on just now (seq_due()): the last Delay step takes as much of it as they had, *wait
 * the rest. The steps of a branch that was not taken are not there. Returns the step that is due after
 * *wait. */
static size_t steps_left(orch_step_t *q, size_t n, size_t i, const orch_seq_t *s, uint64_t now, size_t *walk, uint32_t *wait) {
    size_t next = i + 1;
    uint32_t delays = 0, since, planned;
    q[i].left_out = 1;
    *wait = q[i].plan_ms;
    while (next < n && ((q[i].macro_group && q[next].macro_group == q[i].macro_group) ||
                        (q[i].input_revision && !q[next - 1].input_end && q[next].input_revision == q[i].input_revision))) {
        *wait += q[next].plan_ms;
        q[next++].left_out = 1;
    }
    *walk = next;
    if (s->out) return next;
    for (size_t k = next; k < n; k++) {
        if (q[k].not_taken) continue;
        if (q[k].type != STEP_ACT_DELAY || q[k].warmup || q[k].macro_group || q[k].start_part != q[i].start_part) break;
        delays += q[k].plan_ms;
        q[k].left_out = 1;
        next = k + 1;
    }
    seq_waits(q, next, q[i].start_part, &since, &planned);
    *wait = (uint32_t)(seq_due(s, since, planned, now) - now);
    if (!*wait || !delays) return next;
    orch_step_t *last = &q[next - 1];
    char *text = strstr(last->description, "Delay ");
    last->left_out = 0;
    last->delay_ms = *wait < delays ? *wait : delays;
    *wait -= last->delay_ms;
    if (text) snprintf(text, sizeof(last->description) - (size_t)(text - last->description), "Delay %ums", last->delay_ms);
    return next - 1;
}

/* The device state leaves main step i out: one frame for all that goes with it. The next step is due, now
 * or after the wait that stays. */
static void main_step_left(size_t i, const step_end_t *end) {
    orch_step_t *step = &g_queue[i];
    size_t walk;
    uint32_t wait;
    uint64_t now = get_now_ms();
    step->on_ms = end->on_ms;
    size_t next = steps_left(g_queue, g_queue_len, i, &g_seq[step->start_part], now, &walk, &wait);
    if (step->input_revision && g_queue[walk - 1].input_end && !g_dry_run) /* where the menu stands now */
        config_input_position(step->device_id, step->input_revision, g_queue[walk - 1].input_end - 1);
    for (size_t k = i; k < next; k++)
        if (g_queue[k].stop_idx > g_stop_done) g_stop_done = g_queue[k].stop_idx;
    for (size_t k = i; k < walk; k++) early_note_input(&g_queue[k], now);
    estimate_input(step, end);
    step_frame(i, (int)i + 1, end, 0);
    g_current_step = next;
    if (wait) main_track_wait(now + wait);
    else g_step_state = ORCH_STEP_DUE;
    if (g_queued_act[0] && at_boundary()) orch_start_queued();
}

/* The length of the warm-up step i of a queue: when a device was on (its power step was left out, or
 * step_already_on()), that of the others, and what is left of its own (and of the waits between its step
 * and this one) when the Hub has just switched it on. s: its part; the steps after this one that are left
 * out know of it by up_ms. */
static uint32_t warmup_ms(const orch_step_t *q, size_t i, orch_seq_t *s, uint64_t now) {
    uint32_t ms = q[i].warm_ms, waits = 0;
    int less = 0; /* else as planned: Help takes power steps out of its plan and keeps the whole warm-up */
    for (size_t k = i; k-- > 0 && q[k].start_part == q[i].start_part;) {
        waits += q[k].plan_ms;
        if (!q[k].warm_ms) continue;
        int on = q[k].left_out || q[k].was_on;
        uint32_t own = on ? wait_rest(q[k].on_ms, q[k].warm_ms + waits, now) : q[k].warm_ms;
        if (on) less = 1;
        if (on && q[k].on_ms && q[k].on_ms + q[k].warm_ms > s->up_ms) s->up_ms = q[k].on_ms + q[k].warm_ms;
        if (own > ms) ms = own;
    }
    return less ? ms : q[i].delay_ms;
}

/* Sets it: 0 when every device was on */
static uint32_t warmup_set(orch_step_t *q, size_t i, orch_seq_t *s, uint64_t now) {
    uint32_t ms = warmup_ms(q, i, s, now);
    if (ms != q[i].delay_ms) snprintf(q[i].description, sizeof(q[i].description), "Warmup delay %ums", ms);
    return q[i].delay_ms = ms;
}

/* Due(i): its command goes out. The delay runs from the end of the send, which blocks for the length
 * of its signal (counted from before it, the gap to the next step got shorter), and for a held key
 * from its release. A step that must be acknowledged or verified is over when it is and its delay has
 * passed, whichever comes last. */
static void main_step_send(size_t i) {
    static orch_step_t out; /* one pass at a time (see tail_track_run()) */
    if (g_queue[i].type == STEP_ACT_IF) {
        main_if(i, 1);
        return;
    }
    if (g_queue[i].late_input && !input_walk_holds(&g_queue[i])) input_walk_again(i);
    if (g_queue[i].type == STEP_ACT_INPUT_STAYS || g_queue[i].not_taken) { /* it is on that input */
        main_track_next();
        return;
    }
    orch_seq_t *seq = seq_begins(&g_seq[g_queue[i].start_part], get_now_ms());
    if (g_queue[i].warmup && !warmup_set(g_queue, i, seq, get_now_ms())) {
        main_track_next();
        return;
    }
    step_already_on(&g_queue[i], get_now_ms());
    out = g_queue[i];
    if (!out.retried) g_step_began_ms = get_now_ms();
    step_end_t end;
    if (step_left_out(&out, (int)i + 1, &end)) {
        main_step_left(i, &end);
        return;
    }
    if (out.type != STEP_ACT_DELAY && !g_device_job[0]) seq->out = 1;
    if (!toggle_left_out(&out, (int)i + 1, &end)) {
        if (!send_step(&out, (int)i + 1, 0, &end)) return; /* cancelled */
        early_note_power(&out, &end);
        early_note_input(&out, end.sent_ms);
    }
    uint32_t delay = out.delay_ms ? out.delay_ms : 50;
    if (end.rc == 0 && out.type == STEP_ACT_DEVICE_CMD && out.hold_ms > 0) delay += hw_hold_clamp_ms((long)out.hold_ms);
    g_next_deadline_ms = get_now_ms() + delay;
    g_current_step = i + 1;
    /* the job's own warm-up begins: its device is ready when the warm-up ends (the commands
     * before it may have taken longer than their gaps) */
    if (g_device_job[0] && i == g_job_warm_idx) job_count(g_device_job, g_job_id, get_now_ms() + g_job_warm_ms);
    int state = out.complete == STEP_COMPLETE_VERIFIED && !end.left_out && !step_has_failed(&out, &end);
    uint64_t now = get_now_ms();
    g_wait.until = now + ORCH_ACK_MAX_MS;
    if (state ? state_wait_begin(&out, &end, now, &g_wait.until, &g_wait.next) : !end.token) {
        main_step_end(i, &end);
        return;
    }
    g_wait.i = i;
    g_wait.ask = 0;
    g_wait.end = end;
    g_step_state = state ? ORCH_STEP_STATE : ORCH_STEP_ACK;
    step_frame(i, (int)i + 1, &end, 0);
    if (g_queued_act[0] && at_boundary()) orch_start_queued();
}

/* One pass of the machine (queue lock held once; released for each send): the held keys, then the
 * tail track, then the start of a queued request, or at most one move of the main track: at Due(i) a
 * Switched marker, or a command or a delay that goes out (then WaitAck(i), WaitState(i), Repair(i) or
 * Timed(i) for its hold and delay), or one that is left out; at WaitAck(i) its result; at WaitState(i)
 * the device state; at Due past the last step, the end.
 * One caller at a time (the machine's thread, or a test). Returns 1 while something is still to be
 * sent. */
static int orch_tick_locked(void) {
    if (g_sender != SENDER_NONE) return 1; /* a cancel releases the held keys: it wakes the machine */
    results_take();
    int state_waits = g_step_state == ORCH_STEP_STATE;
    for (int a = 0; a < TAIL_WAITS; a++) state_waits |= g_tail_wait[a].on && g_tail_wait[a].state;
    AT_SET(g_state_waits, state_waits);
    uint64_t now = get_now_ms();
    int holding = hold_service(now);

    tail_track_run(now);
    early_look(now);

    /* asked during a send of this pass, or of the last one */
    if (g_queued_act[0] && at_boundary()) {
        orch_start_queued();
        return (g_bg_len > 0 || g_queue_len > 0 || holding) ? 1 : 0;
    }
    if (g_step_state == ORCH_STEP_NONE) return (g_bg_len > 0 || holding || early_start()) ? 1 : 0;

    if (g_step_state == ORCH_STEP_ACK) {
        /* a request behind a device-power job waits for its commands, not for their acknowledgements;
         * a refusal still counts when it comes (step_late_failure()) */
        orch_flight_t *f = g_device_job[0] && g_queued_act[0] ? flight_find(g_wait.end.token) : NULL;
        if (f && !f->res) {
            f->waited = 0;
            step_end_t end = {.res = RES_SENT};
            main_step_end(g_wait.i, &end);
            return 1;
        }
        if (flight_end(&g_wait.end, g_wait.until, now)) {
            step_end_t end = g_wait.end;
            main_step_end(g_wait.i, &end);
        }
        return 1;
    }
    if (g_step_state == ORCH_STEP_STATE && g_queue[g_wait.i].type == STEP_ACT_IF) {
        main_if(g_wait.i, 0);
        return 1;
    }
    if (g_step_state == ORCH_STEP_STATE) {
        int over = 0;
        if (g_device_job[0] && g_queued_act[0]) { /* as for an acknowledgement */
            orch_flight_t *f = flight_find(g_wait.end.token);
            if (f && !f->res) f->waited = 0;
            else if (f) memset(f, 0, sizeof(*f));
            verdict(&g_wait.end, NULL, NULL);
            g_wait.end.res = g_wait.end.said ? g_wait.end.said : RES_SENT;
            over = 1;
        } else {
            over = state_wait_over(&g_queue[g_wait.i], &g_wait.end, g_wait.until, now, &g_wait.next);
        }
        if (over) {
            step_end_t end = g_wait.end;
            main_step_end(g_wait.i, &end);
        }
        return 1;
    }
    if (g_step_state == ORCH_STEP_REPAIR) {
        if (now < g_wait.until) return 1;
        if (g_wait.ask) { /* nobody answered */
            repair_go_on();
            return 1;
        }
        g_current_step = macro_begin(main_at, g_wait.i);
        g_step_state = ORCH_STEP_DUE; /* once more */
    }
    if (g_step_state == ORCH_STEP_TIMED) {
        if (now < g_next_deadline_ms) return 1;
        g_step_state = ORCH_STEP_DUE; /* the hold and delay are over */
    }

    while (g_current_step < g_queue_len && g_queue[g_current_step].not_taken) g_current_step++;
    if (g_current_step < g_queue_len) {
        const orch_step_t *step = &g_queue[g_current_step];
        if (step->type == STEP_ACT_STOP_SWITCHED || step->type == STEP_ACT_SWITCHED) {
            step_marker(step, now);
            return 1;
        }
        ORCH_LOG("Orch step %zu/%zu: %s (type=%d, delay=%ums)",
               g_current_step + 1, g_queue_len, step->description, step->type, step->delay_ms);
        main_step_send(g_current_step);
        return 1;
    }
    return sequence_end();
}

/* A transition's steps: built whole before anything changes, so a plan that cannot be built leaves
 * what runs as it is */
typedef struct {
    orch_step_t *main;
    orch_bg_step_t *bg;
    size_t nmain, nbg;
    uint32_t switched_ms, end_ms;
    int cut; /* it did not fit (orch_build_cut()) */
} orch_plan_t;
/* The devices the last plan was built from (g_warm then). Static: room for every device, not on a
 * request thread's stack. Queue lock. */
static orch_warm_t g_hint[ORCH_WARM_MAX];
static size_t g_hint_n;     /* those g_warm had */
static size_t g_hint_built; /* and those the builder added */

static void plan_free(orch_plan_t *p) {
    free(p->main);
    free(p->bg);
    memset(p, 0, sizeof(*p));
}

/* Tail steps of the last transition still wait */
static int tail_waiting(void) {
    int waiting = 0;
    pthread_mutex_lock(&g_bg_lock);
    for (size_t b = 0; b < g_bg_len && !waiting; b++) waiting = !g_bg_queue[b].executed;
    pthread_mutex_unlock(&g_bg_lock);
    return waiting;
}

/* The devices whose warm-up was left out and would still last, for the builder (orch_build_set_early()).
 * Queue lock held. */
static size_t early_hint(orch_warm_t *hint) {
    uint64_t now = get_now_ms();
    size_t n = 0;
    for (size_t i = 0; i < g_early_n; i++) {
        if (g_early[i].ready_ms <= now) continue;
        memset(&hint[n], 0, sizeof(hint[n]));
        snprintf(hint[n].device_id, sizeof(hint[n].device_id), "%s", g_early[i].dev);
        hint[n++].rest_ms = (uint32_t)(g_early[i].ready_ms - now);
    }
    return n;
}

/* The plan just built holds not all of its steps. It runs all the same, an activity can always be left, and
 * the transition ends with a failed step (g_failed_steps). */
static int plan_cut(const char *target_id) {
    if (!orch_build_cut()) return 0;
    HUB_LOG_WARN("Orch: the plan for %s has more than %d steps, the rest is not sent", target_id, ORCH_MAX_STEPS);
    return 1;
}

/* The hints without the devices of the two activities, "" none */
static size_t hints_without(orch_warm_t *hint, size_t n, char acts[2][sizeof(g_side)]) {
    if (!n || (!acts[0][0] && !acts[1][0])) return n;
    struct activity_inventory *inv = acts_load();
    size_t kept = 0;
    for (size_t i = 0; inv && i < n; i++) {
        if ((acts[0][0] && act_uses(inv, acts[0], hint[i].device_id)) ||
            (acts[1][0] && act_uses(inv, acts[1], hint[i].device_id))) continue;
        if (kept != i) hint[kept] = hint[i];
        kept++;
    }
    int loaded = inv != NULL;
    acts_free(inv);
    return loaded ? kept : 0; /* the plan cannot be built without the activities either */
}

/* Something runs that a request about the other activity has to wait for: a transition, its tail, or a
 * device-power job (queue lock held) */
static int other_runs(void) {
    return orch_is_busy() || tail_waiting() || g_device_job[0];
}

/* The two activities have a device in common. 1 when that cannot be told: a switch then, as without
 * activities side by side. */
static int acts_share(const struct activity_inventory *inv, const char *a, const char *b) {
    if (!inv) return 1;
    for (int i = 0; i < inv->count; i++) {
        const struct activity_item *x = &inv->items[i];
        for (int d = 0; strcmp(x->id, a) == 0 && d < x->device_count; d++)
            if (act_uses(inv, b, x->device_ids[d])) return 1;
    }
    return 0;
}

/* What the request for target means now (orch_set_parallel()). Queue lock held, g_act_lock not. */
static void side_look(const char *target, side_t *z) {
    memset(z, 0, sizeof(*z));
    char cur[sizeof(g_current_act)], side[sizeof(g_side)], going[sizeof(g_target_act)];
    current_act_copy(cur, sizeof(cur));
    side_copy(side, sizeof(side));
    snprintf(going, sizeof(going), "%s", g_target_act);
    if (!g_parallel && !side[0] && !g_beside) return;
    const int busy = orch_is_busy(), left = !busy && transition_left();
    const int off = strcmp(target, ORCH_POWEROFF_ID) == 0;
    const int stopping = busy && strcmp(going, ORCH_POWEROFF_ID) == 0;
    const int beside = (busy || left) && g_beside;
    const int ends = busy && g_side_ends;
    if (!g_parallel || (off && g_off_all)) { /* one activity, or none, is left after this */
        z->side_ends = side[0] != 0;
        z->go = busy && strcmp(target, going) == 0 && (g_beside || (side[0] && !g_side_ends));
        return;
    }
    if (off) {
        /* once more while it runs: the other one too */
        z->go = stopping && (beside || (side[0] && !ends));
        z->beside = beside && !z->go;
        z->side_ends = ends || (z->go && side[0]);
        return;
    }
    if (busy && strcmp(target, going) == 0) { /* it goes there already */
        z->beside = beside;
        z->side_ends = ends;
        return;
    }
    if (strcmp(target, cur) == 0) {
        if (!busy || !beside) z->side_ends = ends; /* nothing to do, or back from the switch that runs */
        else if (stopping) z->done = 1;             /* the Hub ends there */
        else z->after = 1;                          /* then it is the one beside */
        return;
    }
    if (strcmp(target, side) == 0 && !ends) {
        if (stopping) z->done = 1;
        else {
            z->after = 1;
            z->swap = z->select = !busy;
        }
        return;
    }
    struct activity_inventory *inv = acts_load();
    const int with_cur = strcmp(cur, ORCH_POWEROFF_ID) != 0 && acts_share(inv, target, cur);
    const int with_side = side[0] && acts_share(inv, target, side);
    const int with_going = busy && acts_share(inv, target, going);
    acts_free(inv);
    if (beside) { /* it takes the place of what was starting beside, or of both */
        z->beside = !with_cur;
    } else if (busy) {
        z->side_ends = ends || with_side;
        z->after = !stopping && !side[0] && !with_going;
    } else if (strcmp(cur, ORCH_POWEROFF_ID) == 0) {
        /* the first one */
    } else if (!side[0]) {
        z->beside = z->after = !with_cur;
    } else if (with_cur && with_side) {
        z->side_ends = 1;
    } else if (with_side) {
        z->swap = z->after = 1;
    } else {
        z->after = strcmp(going, cur) != 0; /* the tail that waits is the other one's */
    }
}

/* Builds the plan from the activity the Hub is in to target_id, with the devices known to be on or
 * off; it takes over a transition that runs, and drops a tail that waits (queue lock held) */
static int plan_build(const char *target_id, const side_t *z, orch_plan_t *p) {
    memset(p, 0, sizeof(*p));
    p->main = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
    p->bg = (orch_bg_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_bg_step_t));
    if (!p->main || !p->bg) {
        plan_free(p);
        return -1;
    }
    char cur[sizeof(g_current_act)], side[sizeof(g_side)];
    if (z->swap) {
        side_copy(cur, sizeof(cur));
        current_act_copy(side, sizeof(side));
    } else {
        current_act_copy(cur, sizeof(cur));
        side_copy(side, sizeof(side));
    }
    /* beside the current activity the plan goes from a Hub that is off, and never sees the devices of
     * what goes on running: neither what is known of them, nor a warm-up of theirs */
    char stays[2][sizeof(g_side)];
    snprintf(stays[0], sizeof(stays[0]), "%s", z->beside ? cur : "");
    snprintf(stays[1], sizeof(stays[1]), "%s", side[0] && !z->side_ends ? side : "");
    if (z->beside) snprintf(cur, sizeof(cur), "%s", ORCH_POWEROFF_ID);
    /* a transition that ended on the way is taken over as one that runs */
    int busy = orch_is_busy() || transition_left();
    const char *cut = orch_is_busy() ? g_target_act : g_left_act;
    orch_takeover_t take = {.interrupted = busy && strcmp(cut, cur) != 0 ? cut : NULL,
                            .stop_done = busy ? g_stop_done : 0, .stop_branch = g_if_stop};
    g_hint_n = hints_without(g_hint, warm_hint(g_hint), stays);
    orch_build_set_warm(g_hint, g_hint_n);
    static orch_warm_t early[ORCH_WARM_MAX]; /* queue lock; not on a request thread's stack */
    orch_build_set_early(early, hints_without(early, early_hint(early), stays));
    orch_build_set_beside(z->side_ends && side[0] ? side : NULL, stays[0][0] || stays[1][0]);
    if (busy || (z->side_ends && side[0]) || (strcmp(cur, target_id) != 0 && (tail_waiting() || g_left_tail))) orch_build_set_takeover(&take);
    int rc = orch_build_steps(cur, target_id, p->main, ORCH_MAX_STEPS, &p->nmain,
                              p->bg, ORCH_MAX_STEPS, &p->nbg, &p->switched_ms, &p->end_ms);
    p->cut = plan_cut(target_id);
    orch_build_set_takeover(NULL);
    orch_build_set_beside(NULL, 0);
    g_hint_built = orch_build_warm_count();
    orch_build_set_warm(NULL, 0);
    orch_build_set_early(NULL, 0);
    if (rc != 0) plan_free(p);
    return rc != 0 ? -1 : 0;
}

/* The device in g_warm as its state says it is (the builder's by_state) */
static int warm_from_state(const orch_warm_t *h) {
    int i = warm_find(h->device_id);
    if (i >= 0 && g_warm[i].on == h->off) power_known(h->device_id); /* newer than the commands so far */
    i = warm_set(h->device_id, !h->off, i >= 0 && !h->off && g_warm[i].on ? g_warm[i].ready_ms : 0);
    if (i >= 0) g_warm[i].by_state = 1;
    return i;
}

/* The devices the plan switches, as they are now (g_warm): one it switches on is off until its
 * command goes out, one it switches off is on; else as the device state says */
static void plan_note_power(const orch_step_t *s) {
    if (!s->power_dev[0] || s->off_again) return;
    int i = warm_find(s->power_dev);
    for (size_t k = 0; i < 0 && k < g_hint_built; k++)
        if (g_hint[k].by_state && strcmp(g_hint[k].device_id, s->power_dev) == 0) i = warm_from_state(&g_hint[k]);
    if (s->power_dir == ORCH_DIR_LINK) {
        if (i < 0) i = warm_set(s->power_dev, 1, 0);
        if (i >= 0) g_warm[i].link = 1;
    } else {
        int on = s->power_dir == ORCH_DIR_OFF;
        if (i < 0 || (g_warm[i].on != on && !g_warm[i].by_state)) i = warm_set(s->power_dev, on, 0);
    }
    if (i >= 0) g_warm[i].seq = 1;
}

static const orch_step_t *plan_step(const orch_plan_t *p, size_t i) {
    return i < p->nmain ? &p->main[i] : &p->bg[i - p->nmain].step;
}

/* All the devices the plan switches. One it switches off and on again (the start sequence of an
 * activity that does not list it) is on now: only a device that is on has a step that switches it
 * off. */
static void plan_note_devices(const orch_plan_t *p) {
    size_t n = p->nmain + p->nbg;
    for (size_t i = 0; i < n; i++) {
        const orch_step_t *s = plan_step(p, i);
        int also_off = 0;
        for (size_t k = 0; s->power_dir == ORCH_DIR_ON && k < n && !also_off; k++)
            also_off = plan_step(p, k)->power_dir == ORCH_DIR_OFF && strcmp(plan_step(p, k)->power_dev, s->power_dev) == 0;
        if (!also_off) plan_note_power(s);
    }
}

/* A power command from before the plan, sent while only the activity said how its device was: what
 * that was, before another activity is the current one. Its refusal then puts the device right in the
 * list (power_undo()). */
static void flight_settle(void) {
    for (int i = 0; i < ORCH_FLIGHT_MAX; i++) {
        orch_flight_t *f = &g_flight[i];
        if (!f->token || !f->power_noted || f->power_was >= 0) continue;
        for (size_t k = 0; k < g_hint_n; k++)
            if (strcmp(g_hint[k].device_id, f->power_dev) == 0) f->power_was = (int8_t)g_hint[k].used;
    }
}

/* The plan becomes what runs: the steps of the transition it takes over, and a waiting tail, are
 * dropped */
static int plan_start(const orch_plan_t *p) {
    if (tail_waiting()) ORCH_LOG("Orch: the steps of the last switch not sent yet are dropped");
    flight_settle();
    early_steps_drop(); /* the inputs of the last switch; this one's are noted as they go out */
    memset(g_seq, 0, sizeof(g_seq));
    g_seq[0].up_ms = g_seq[1].up_ms = warm_up_ms();
    for (size_t i = 0; i < g_warm_n; i++) g_warm[i].learned = 0; /* the plan was built from it */
    for (size_t k = 0; k < g_hint_built; k++)
        if (g_hint[k].by_state && (g_hint[k].off || warm_find(g_hint[k].device_id) >= 0)) warm_from_state(&g_hint[k]);
    plan_note_devices(p);
    g_failed_steps = p->cut;
    if (orch_enqueue_steps(p->main, p->nmain) != 0) return -1;
    orch_enqueue_bg_steps(p->bg, p->nbg, p->nmain);
    return 0;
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
 * markers (main steps only); left_out: why the device state leaves it out now, NULL when it does not */
static cJSON *step_json(const orch_step_t *step, int switched, const char *left_out) {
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
    else if (left_out)
        cJSON_AddStringToObject(st, "notSent", left_out);
    if (step->complete) cJSON_AddStringToObject(st, "complete", step_complete_name(step->complete));
    if (step->on_fail) cJSON_AddStringToObject(st, "on_fail", step_on_fail_name(step->on_fail));
    if (step->type == STEP_ACT_IF) cJSON_AddStringToObject(st, "stepType", "If");
    cJSON_AddNumberToObject(st, "delayMs", step->delay_ms);
    /* the key held before the delay runs; trueEndMs counts it */
    if (step->hold_ms > 0) cJSON_AddNumberToObject(st, "holdMs", hw_hold_clamp_ms((long)step->hold_ms));
    return st;
}

/* What the device state would leave out of a plan now, for the dry runs. Only as long as no step before it
 * changes the device. */
typedef struct {
    orch_seq_t seq[2];
    char why[ORCH_REASON_MAX]; /* of the last step left out, also for what goes with it */
    char switched[ORCH_WARM_MAX][32]; /* the devices a step before it switches */
    size_t n;
} plan_left_t;

/* Whether step would be left out itself. One that is sent all the same changes nothing then: what follows
 * it is judged as before it. */
static int plan_left_out(plan_left_t *left, orch_step_t *step) {
    if (step->skip == ORCH_SKIP_NO && !step->power_dev[0]) return 0;
    size_t i = 0;
    while (i < left->n && strcmp(left->switched[i], step->device_id) != 0) i++;
    if (i < left->n) return 0;
    if (!step->repair && state_leaves_out(step, left->why, sizeof(left->why), &step->on_ms)) {
        step->was_on = step->always && step->skip == ORCH_SKIP_ON;
        return !step->always;
    }
    if (left->n < ORCH_WARM_MAX) snprintf(left->switched[left->n++], sizeof(left->switched[0]), "%s", step->device_id);
    return 0;
}

/* The number of the If step around each step of a queue, 0 none: before any of them is decided. size: as
 * STEP_OF(); first: the number of the first step */
static void plan_parents(void *base, size_t size, size_t n, int first, uint8_t *parent) {
    int in[STEP_IF_LEVELS + 1] = {0};
    for (size_t i = 0; i < n; i++) {
        const orch_step_t *s = STEP_OF(base, size, i);
        parent[i] = (uint8_t)(s->level ? in[s->level - 1] : 0);
        if (s->type == STEP_ACT_IF) in[s->level] = first + (int)i;
    }
}

/* The If step at i of a plan as the dry run lists it: the branch it would take now, whose steps are marked as
 * the run does it (if_take()). Help's and a restart's own takes the one the start took. *end: the place after its branches. */
static cJSON *plan_if(const char *target_id, void *base, size_t size, size_t n, size_t i, int *branch, size_t *end) {
    const orch_step_t *step = STEP_OF(base, size, i);
    const if_kept_t *k = step->if_again ? if_kept(target_id, step->if_nr, &step->cond) : NULL;
    cJSON *st = step_json(step, 1, NULL);
    if_end_t e;
    uint64_t next;
    size_t first, last;
    if (k) {
        memset(&e, 0, sizeof(e));
        e.kept = 1;
        e.result = k->result;
        e.branch = k->branch;
    } else {
        if_look(&step->cond, step->if_again ? IF_LOOK_HELP : IF_LOOK_PLAN, IF_MAIN, 0, NULL, &e, &next);
    }
    cJSON_AddStringToObject(st, "condition", cond_result_name(e.result));
    cJSON_AddStringToObject(st, "takes", step_branch_name(e.branch));
    cJSON_AddBoolToObject(st, "decided", k != NULL); /* else when the step is reached */
    cJSON_AddItemToObject(st, "read", if_read_json(&step->cond, &e));
    *branch = e.branch;
    *end = if_take(base, size, n, i, e.branch, &first, &last);
    return st;
}

/* Where the step is in the If steps (docs/API.md 4.3) */
static void plan_place(cJSON *st, const orch_step_t *step, int parent) {
    if (!parent) return;
    cJSON_AddNumberToObject(st, "parent", parent);
    cJSON_AddStringToObject(st, "branch", step_branch_name(step->branch));
}

/* The plan as a dry run lists it. A step that would be left out now has "notSent", and what goes with it
 * too: marked in steps as the run does it (steps_left(), warmup_set(), if_take()). */
static void orch_format_preview_json(const char *target_id,
                                     orch_step_t *steps, size_t count,
                                     orch_bg_step_t *bg_steps, size_t bg_count,
                                     uint32_t switched_at_ms, uint32_t true_end_ms,
                                     char *preview_json, size_t preview_len) {
    if (!preview_json || preview_len == 0) return;
    cJSON *pj = cJSON_CreateObject();
    cJSON_AddStringToObject(pj, "target", target_id ? target_id : ORCH_POWEROFF_ID);
    cJSON *took[2] = {cJSON_AddNumberToObject(pj, "switchedDurationMs", switched_at_ms),
                      cJSON_AddNumberToObject(pj, "trueEndMs", true_end_ms)};

    static plan_left_t left; /* queue lock */
    static uint8_t parent[2][ORCH_MAX_STEPS];
    static const char not_taken[] = "branch not taken";
    static cJSON *ifs[2][ORCH_MAX_STEPS]; /* the If steps, decided before the rest is looked at */
    int branch, any = 0;
    size_t end;
    memset(ifs, 0, sizeof(ifs));
    memset(&left, 0, sizeof(left));
    plan_parents(steps, sizeof(steps[0]), count, 1, parent[0]);
    plan_parents(bg_steps, sizeof(bg_steps[0]), bg_count, (int)count + 1, parent[1]);
    for (size_t i = 0; i < count; i++) {
        if (steps[i].type != STEP_ACT_IF || steps[i].not_taken) continue;
        ifs[0][i] = plan_if(target_id, steps, sizeof(steps[0]), count, i, &branch, &end);
        any = 1;
    }
    for (size_t i = 0; i < bg_count; i++) {
        if (bg_steps[i].step.type != STEP_ACT_IF || bg_steps[i].step.not_taken) continue;
        ifs[1][i] = plan_if(target_id, bg_steps, sizeof(bg_steps[0]), bg_count, i, &branch, &end);
        any = 1;
        for (size_t b = end; b < bg_count; b++) /* they come after the branch (tail_if()) */
            if (bg_steps[b].anchor_step == bg_steps[i].anchor_step && !bg_steps[b].step.held)
                bg_steps[b].relative_offset_ms += bg_steps[i].step.branch_ms[branch - 1];
    }
    if (any) {
        orch_plan_times(steps, count, bg_steps, bg_count, &switched_at_ms, &true_end_ms);
        cJSON_SetNumberValue(took[0], switched_at_ms);
        cJSON_SetNumberValue(took[1], true_end_ms);
    }
    cJSON *arr = cJSON_CreateArray();
    uint64_t now = get_now_ms(); /* and when step i would be due */
    left.seq[0].up_ms = left.seq[1].up_ms = warm_up_ms();
    for (size_t i = 0; i < count; i++) {
        orch_step_t *step = &steps[i];
        if (step->type == STEP_ACT_IF || step->type == STEP_ACT_INPUT_STAYS || step->not_taken) {
            cJSON *st = ifs[0][i] ? ifs[0][i] : step_json(step, 1, step->not_taken ? not_taken : "already on that input");
            plan_place(st, step, parent[0][i]);
            cJSON_AddItemToArray(arr, st);
            continue;
        }
        orch_seq_t *seq = seq_begins(&left.seq[step->start_part], now);
        size_t walk;
        uint32_t wait = 0;
        if (step->warmup) step->left_out = !warmup_set(steps, i, seq, now);
        if (!step->left_out && plan_left_out(&left, step)) steps_left(steps, count, i, seq, now, &walk, &wait);
        else if (!step->left_out && step->plan_ms) wait = step->type == STEP_ACT_DELAY ? step->delay_ms : step->plan_ms;
        if (!step->left_out && step->plan_ms && step->type != STEP_ACT_DELAY) seq->out = 1;
        now += wait;
        cJSON *st = step_json(step, 1, step->left_out ? left.why : NULL);
        plan_place(st, step, parent[0][i]);
        cJSON_AddItemToArray(arr, st);
    }
    cJSON_AddItemToObject(pj, "steps", arr);

    cJSON *bg_arr = cJSON_CreateArray();
    uint16_t group = 0; /* of the macro left out last */
    for (size_t i = 0; i < bg_count; i++) {
        orch_step_t *step = &bg_steps[i].step;
        int out = !step->not_taken && ((group && step->macro_group == group) || plan_left_out(&left, step));
        if (out) group = step->macro_group;
        cJSON *st = ifs[1][i] ? ifs[1][i] : step_json(step, 0, step->not_taken ? not_taken : out ? left.why : NULL);
        plan_place(st, step, parent[1][i]);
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

/* A stop while the Hub is already off and nothing runs (queue lock held, g_act_lock not): the
 * discrete power offs again (orch_build_off_resend), as a re-send like Help's, not a switch. The
 * state goes stopping and back to idle with the steps, the activity stays PowerOff, the switch
 * count and /tmp/activity_target are not touched, and no Bluetooth link is closed. Returns 0 when
 * steps are queued, 1 when there is nothing to send (or they could not be built): the caller
 * then answers as for any request for the activity that runs. */
/* set by orch_power_off_ex() for its own call, under the queue lock */
static int g_resend_off;

static int power_off_resend_locked(void) {
    orch_step_t *steps = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
    size_t n = 0;
    if (!steps || orch_build_off_resend(steps, ORCH_MAX_STEPS, &n) != 0 || n == 0) {
        free(steps);
        ORCH_LOG("Orch: power off while off: no discrete power off to send again");
        return 1;
    }
    /* the tail of the last stop still waiting goes out first, as for a switch */
    orch_step_t *all = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
    size_t tail = all ? orch_take_pending_tail(all, ORCH_MAX_STEPS - n) : 0;
    if (all) memcpy(all + tail, steps, n * sizeof(orch_step_t));
    size_t m = n + tail;
    pthread_mutex_lock(&g_act_lock);
    g_queued_act[0] = '\0';
    snprintf(g_target_act, sizeof(g_target_act), "%s", ORCH_POWEROFF_ID);
    pthread_mutex_unlock(&g_act_lock);
    for (size_t k = 0; k < m; k++) (all ? all : steps)[k].rerun = 1;
    g_failed_steps = 0;
    g_stop_done = 0;
    problem_clear(ORCH_PROBLEM_FAILED); /* an earlier re-send's problem: this one starts anew */
    early_steps_drop();
    orch_enqueue_steps(all ? all : steps, m);
    free(all);
    free(steps);
    /* after the steps are queued, so the event carries sending true; the end of the queue
     * (sequence_end) brings idle back */
    pthread_mutex_lock(&g_act_lock);
    set_state(ORCH_STATE_STOPPING);
    pthread_mutex_unlock(&g_act_lock);
    printf("[*] Orch: power off while off: %zu step(s) of discrete power offs sent again\n", m);
    fflush(stdout);
    if (g_progress_cb) {
        g_progress_cb(ORCH_POWEROFF_ID, ORCH_STATE_STOPPING, 0, (int)m, "Power off again: re-sending the discrete power offs",
                      0, -1, g_cb_user_data);
    }
    return 0;
}

/* The two running activities change places. Queue lock and g_act_lock held. */
static void side_swap(void) {
    char was[sizeof(g_current_act)];
    snprintf(was, sizeof(was), "%s", g_current_act);
    snprintf(g_current_act, sizeof(g_current_act), "%s", g_side);
    snprintf(g_side, sizeof(g_side), "%s", was);
    save_current_activity(g_current_act);
    save_side();
}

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
    /* one with a step the Hub cannot run is not started; a power off runs the steps it knows */
    if (strcmp(target_activity_id, ORCH_POWEROFF_ID) != 0) {
        char why[ORCH_SEQUENCE_WHY];
        orch_sequence_problem(target_activity_id, why, sizeof(why));
        if (why[0]) {
            HUB_LOG_WARN("Orch: activity %s is not started: %s", target_activity_id, why);
            return ORCH_ERR_SEQUENCE;
        }
    }
    side_t z;
    side_look(target_activity_id, &z);
    const int wait_other = z.after && other_runs();
    /* the queue is read and cleared by the machine (orch_start_queued) and written from the
     * request threads: the busy check and the queue update are one step under the lock */
    pthread_mutex_lock(&g_act_lock);
    int busy = orch_is_busy();
    if (busy && dry_run) {
        pthread_mutex_unlock(&g_act_lock);
        return -2;
    }
    /* Help or a restart in the activity a switch from it did not get out of: asked again, that
     * activity still has to put right what the switch changed */
    int help_after_left = busy && transition_left() && (help_runs() || rerun_runs());
    if (busy && (z.done || (!z.go && strcmp(target_activity_id, g_target_act) == 0)) && g_sender != SENDER_CANCEL &&
        !help_after_left) {
        g_queued_act[0] = '\0'; /* the running transition already goes there */
        set_state(g_state);     /* publishes the emptied queue (no event when it was empty) */
        pthread_mutex_unlock(&g_act_lock);
        return 0;
    }
    int same = !busy && !transition_left() && g_sender != SENDER_CANCEL &&
               (strcmp(target_activity_id, g_current_act) == 0 || (z.select && !wait_other)) && !z.go;
    /* It takes over at the next step boundary: now, or when the command that goes out has gone, the
     * input menu walk has ended, or the device-power job has sent its commands (so the two never
     * send at the same time). The latest request wins. */
    if (!dry_run) g_queued_after = 0; /* at_boundary(): this request, not the last one */
    if (!dry_run && !same && (wait_other || !at_boundary())) {
        int changed = (strcmp(g_queued_act, target_activity_id) != 0);
        g_queued_after = wait_other;
        g_queued_all = g_off_all;
        if (changed) {
            snprintf(g_queued_act, sizeof(g_queued_act), "%s", target_activity_id);
            set_state(g_state); /* same state and activity: the event carries the new queued id */
        }
        char what[64] = "a command goes out";
        if (g_device_job[0]) snprintf(what, sizeof(what), "device %s is being powered", g_device_job);
        else if (busy) snprintf(what, sizeof(what), "switching to %s", g_target_act);
        pthread_mutex_unlock(&g_act_lock);
        if (changed) {
            printf("[*] Orch: %s requested while %s, queued\n", target_activity_id, what);
            fflush(stdout);
        }
        return 1;
    }
    /* The activity the Hub is already in, and no transition runs: nothing to do, and no transition.
     * The tail of the sequence that has just run (the input selection after a start, the devices
     * the stop tail switches off) still belongs to it and goes on. */
    if (!dry_run && same) {
        int off = (strcmp(target_activity_id, ORCH_POWEROFF_ID) == 0);
        /* A stop while off asked to send the power offs again (orch_power_off_ex, #534): a
         * missed infrared power off can be retried with a confirmed Off. No switch either; not
         * behind a device-power job. Without the request: nothing, as before. */
        if (off && g_resend_off && !g_device_job[0]) {
            pthread_mutex_unlock(&g_act_lock);
            if (power_off_resend_locked() == 0) return 0;
            pthread_mutex_lock(&g_act_lock);
        }
        /* the latest request wins: a switch queued behind a device-power job is dropped */
        g_queued_act[0] = '\0';
        if (z.select) { /* the activity beside: selected, nothing is sent */
            side_swap();
            pthread_mutex_unlock(&g_act_lock);
            ORCH_LOG("Orch: %s runs already, now it is the current activity", target_activity_id);
            write_activity_target(target_activity_id);
            note_activity_switch();
            pthread_mutex_lock(&g_act_lock);
        }
        /* The events stay those of an empty transition (starting or stopping, then running or
         * idle): the Logitech shim answers a runactivity on them. */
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
    pthread_mutex_unlock(&g_act_lock);

    if (dry_run) {
        if (preview_json && preview_len > 0) {
            /* The steps the switch would send now. A device-power job that still sends its
             * commands: as if it had not begun. */
            static unsigned char warm[sizeof(g_warm)]; /* queue lock; not on a request thread's stack */
            size_t warm_n = g_warm_n;
            memcpy(warm, g_warm, sizeof(g_warm));
            if (g_device_job[0] && !job_commands_out()) job_unlist();
            orch_plan_t plan;
            int built = plan_build(target_activity_id, &z, &plan) == 0;
            memcpy(g_warm, warm, sizeof(g_warm));
            g_warm_n = warm_n;
            char cur[sizeof(g_current_act)];
            current_act_copy(cur, sizeof(cur));
            orch_format_preview_json(target_activity_id, plan.main, plan.nmain, plan.bg, plan.nbg,
                                     plan.switched_ms, plan.end_ms, preview_json, preview_len);
            /* Every switch built to another activity has its Switched marker: a plan without it
             * could not be built (no memory for the inventories). No plan then, not an empty one
             * (the caller answers an error). */
            if (plan.nmain == 0 && !z.select && strcmp(cur[0] ? cur : ORCH_POWEROFF_ID, target_activity_id) != 0)
                preview_json[0] = '\0';
            if (built) plan_free(&plan);
        }
        return 0;
    }

    /* The switch takes over: from a transition that runs, from the waiting tail of the last one, or
     * from a device-power job whose commands are out. The devices those switched count as on or off:
     * their power commands are not sent again, and the switch waits the rest of a warm-up when the
     * activity uses the device. */
    job_warm_exact();
    orch_plan_t plan;
    if (plan_build(target_activity_id, &z, &plan) != 0) return -1; /* what runs goes on */
    if (z.swap) {
        pthread_mutex_lock(&g_act_lock);
        side_swap();
        pthread_mutex_unlock(&g_act_lock);
    }
    g_beside = z.beside;
    g_side_ends = z.side_ends;
    if (g_device_job[0]) job_hand_over(target_activity_id);
    if (busy || transition_left()) {
        ORCH_LOG("Orch: %s takes over the switch to %s%s", target_activity_id,
                 busy ? g_target_act : g_left_act, busy ? "" : ", which ended on the way");
        /* back in the activity whose stop sequence had begun: a later stop runs it whole */
        char cur[sizeof(g_current_act)];
        current_act_copy(cur, sizeof(cur));
        if (strcmp(cur, target_activity_id) == 0) g_stop_done = 0;
    } else {
        g_stop_done = 0;
    }

    /* else what was taken when that transition began stays */
    if (!busy && (!transition_left() || get_now_ms() - g_left_ms > IF_START_KEPT_MS)) if_start_take();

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
    if (strcmp(target_activity_id, ORCH_POWEROFF_ID) == 0 && !g_beside && (!g_side[0] || g_side_ends)) {
        hub_send_btstack_cmd("stop_reconnect\n"); /* the Hub is off after it */
    }

    memset(&g_if_new, 0, sizeof(g_if_new));
    snprintf(g_if_new.activity, sizeof(g_if_new.activity), "%s", target_activity_id);
    problem_clear(ORCH_PROBLEM_FAILED);
    left_set("", 0);
    plan_start(&plan);
    plan_free(&plan);

    if (g_queue_len == 0) {
        pthread_mutex_lock(&g_act_lock);
        /* nothing to send: still publish starting (or stopping) before running (or idle), so a
         * client waiting for the end of the transition sees it, as for any other request */
        set_state(g_state);
        reach_target();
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

int orch_power_off_all(void) {
    queue_lock();
    g_off_all = 1;
    int rc = switch_activity_locked(ORCH_POWEROFF_ID, 0, NULL, 0);
    g_off_all = 0;
    queue_unlock_wake();
    return rc;
}

void orch_set_parallel(int on) {
    queue_lock();
    pthread_mutex_lock(&g_act_lock);
    if (g_parallel != (on != 0)) {
        g_parallel = on != 0;
        set_state(g_state); /* the state event has "running" now, or no longer */
    }
    pthread_mutex_unlock(&g_act_lock);
    queue_unlock();
}

int orch_power_off_ex(int dry_run, int resend_off, char *preview_json, size_t preview_len) {
    queue_lock();
    g_resend_off = resend_off && !dry_run;
    int rc = switch_activity_locked(ORCH_POWEROFF_ID, dry_run, preview_json, preview_len);
    g_resend_off = 0;
    queue_unlock_wake();
    return rc;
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

/* Returns the entry, -1 when there is no room */
static int warm_set(const char *id, int on, uint64_t ready_ms) {
    int i = warm_find(id);
    if (i < 0 && g_warm_n < ORCH_WARM_MAX) {
        i = (int)g_warm_n++;
        memset(&g_warm[i], 0, sizeof(g_warm[i]));
    }
    if (i < 0) return -1;
    snprintf(g_warm[i].id, sizeof(g_warm[i].id), "%s", id);
    g_warm[i].on = on;
    g_warm[i].ready_ms = ready_ms;
    g_warm[i].learned = 0;
    g_warm[i].by_state = 0;
    g_warm[i].job_state = 0;
    g_warm[i].old = 0;
    g_warm[i].discrete = 0;
    g_warm[i].asked = 0;
    g_warm[i].job = 0;
    g_warm[i].up_ms = 0;
    return i;
}

/* No running job switched any of the devices listed now */
static void warm_old(void) {
    for (size_t i = 0; i < g_warm_n; i++) g_warm[i].old = 1;
}

/* How the device is was found out just now: a plan that was built before did not know it. A device-power
 * job that asked for it stands. */
static void warm_learn(const char *id, int on, uint64_t ready_ms) {
    int i = warm_find(id);
    int asked = i >= 0 && g_warm[i].asked == ORCH_ASKED(on);
    i = warm_set(id, on, ready_ms);
    if (i < 0) return;
    g_warm[i].learned = 1;
    if (asked) g_warm[i].asked = ORCH_ASKED(on);
}

/* The device of a device-power job (the running one, or one that a cancel has just ended), as the job
 * leaves it. up_ms: the end of its warm-up if it is on after it. Queue lock held. */
static void job_count(const char *dev, uint32_t job, uint64_t up_ms) {
    int i = warm_set(dev, g_job_leaves, g_job_leaves ? up_ms : 0);
    if (i < 0) return;
    g_warm[i].asked = ORCH_ASKED(g_device_job_on);
    g_warm[i].job = job;
    g_warm[i].up_ms = up_ms;
}

/* Nothing is left to send: from here on the activity says which devices are on, as before; not after
 * a transition that ended on the way, nor after a device-power job (g_left_act). Else a job no longer
 * counts, so neither does a refusal of its command, nor that of a command that did not change what the
 * activity says. */
static void warm_end(void) {
    if (g_queue_len || g_bg_len || g_device_job[0] || orch_is_busy() || g_queued_act[0] || g_left_act[0]) return;
    g_warm_n = 0;
    if_start_drop();
    for (int i = 0; i < ORCH_FLIGHT_MAX; i++)
        if (g_flight[i].job || g_flight[i].power_was < 0) g_flight[i].power_noted = 0;
}

/* The step went out: what it changed at its device. A device-power job (job: its id) keeps its own
 * list (its device counts from the start of the job, a command that fails takes it off). Queue lock
 * held. */
static void step_power_sent(const orch_step_t *step, unsigned token, uint32_t job) {
    if (!step->power_dev[0]) return;
    uint64_t now = get_now_ms();
    int on = step->power_dir == ORCH_DIR_ON;
    if (step->power_dir != ORCH_DIR_LINK) {
        size_t i = power_cmd_find(step->power_dev);
        if (i == g_power_cmd_n) { /* a device that is not listed takes a new place, or the oldest one's */
            if (g_power_cmd_n < ORCH_WARM_MAX) g_power_cmd_n++;
            else for (size_t k = i = 0; k < ORCH_WARM_MAX; k++) if (g_power_cmd[k].ms < g_power_cmd[i].ms) i = k;
        }
        snprintf(g_power_cmd[i].id, sizeof(g_power_cmd[i].id), "%s", step->power_dev);
        g_power_cmd[i].ms = now;
        if (!step->power_toggle) g_power_cmd[i].fixed = token;
        int w = warm_find(step->power_dev);
        orch_flight_t *f = flight_find(token);
        if (f) { /* its result can still say that it did not arrive (power_undo()) */
            f->power_noted = 1;
            f->power_was = (int8_t)(job ? (g_job_prev_had ? g_job_prev_on : -1)
                                    : w >= 0 ? g_warm[w].on
                                    : step->repair && step->power_toggle ? !on /* Help sends one the state asks for */ : -1);
            f->was_ready_ms = job ? g_job_prev_ready : w >= 0 ? g_warm[w].ready_ms : 0;
        }
    }
    if (job) {
        /* a running job's device is listed from its start; a cancel took it off while this went out. A power
         * off that leaves it on has no warm-up step: its warm-up begins here */
        if (step->power_dir != ORCH_DIR_LINK && (!job_runs(job) || (!on && g_job_up && !g_job_failed)))
            job_count(step->power_dev, job, g_job_up ? now + g_job_up : 0);
        return;
    }
    int i = warm_find(step->power_dev);
    if (step->power_dir != ORCH_DIR_LINK) {
        uint64_t ready = on && step->ready_ms ? now + step->ready_ms : 0;
        /* off during its warm-up: it may not have heard it */
        if (!on && !step->off_again && i >= 0 && g_warm[i].ready_ms > now) ready = g_warm[i].ready_ms;
        const orch_early_t *e = !on && !step->off_again ? early_find(step->power_dev) : NULL;
        if (e && e->ready_ms > now && e->ready_ms > ready) ready = e->ready_ms;
        i = warm_set(step->power_dev, on, ready);
    }
    if (i < 0) return;
    if (step->power_dir == ORCH_DIR_LINK) g_warm[i].link = 0;
    else g_warm[i].seq = 1;
}

/* The delay of the step before g_current_step runs (also while its acknowledgement or the device
 * state is awaited) */
static int delay_runs(void) {
    return g_step_state == ORCH_STEP_TIMED || g_step_state == ORCH_STEP_ACK || g_step_state == ORCH_STEP_STATE;
}

/* The time the running job still runs: what is left of the step that runs, and every step after
 * it. Queue lock held. */
static uint32_t job_left_ms(void) {
    uint64_t left = 0, now = get_now_ms();
    if (delay_runs() && g_next_deadline_ms > now) left += g_next_deadline_ms - now;
    for (size_t i = g_current_step; i < g_queue_len; i++) {
        left += (g_queue[i].delay_ms ? g_queue[i].delay_ms : 50) + g_queue[i].hold_ms;
    }
    return left > UINT32_MAX ? UINT32_MAX : (uint32_t)left;
}

/* The running device-power job has sent its commands and only waits the warm-up of a device it
 * (or a job it took over) powered on: the step that runs is a warm-up step and every step after it
 * is a delay, and a device's warm-up is not over. A job that waits out its own sequence's delay (a
 * power off ending with a Delay) is not in a warm-up, also while another device warms up. The warm-up of
 * a job whose toggle was one too many (g_job_leaves) gives way as any other.
 * *left_ms: the time the job still runs. Queue lock held. */
static int job_in_warmup(uint32_t *left_ms) {
    if (!g_device_job[0] || g_current_step == 0 || g_current_step > g_queue_len) return 0;
    /* the step that runs is one of the job's own steps (a closing Delay included) */
    if (g_current_step - 1 < g_job_warm_from) return 0;
    for (size_t i = g_current_step - 1; i < g_queue_len; i++) {
        if (g_queue[i].type != STEP_ACT_DELAY) return 0;
    }
    int one_too_many = g_job_warm_ms && !g_job_leaves && !g_job_failed;
    if (!one_too_many && !warm_last_ready(get_now_ms(), NULL)) return 0;
    *left_ms = job_left_ms();
    return 1;
}

/* The running device-power job has sent its commands: only waits are left, its warm-up or the closing
 * Delay of its sequence. Queue lock held. */
static int job_commands_out(void) {
    if (!g_device_job[0] || g_current_step == 0 || g_current_step > g_queue_len) return 0;
    for (size_t i = g_current_step; i < g_queue_len; i++) {
        if (g_queue[i].type != STEP_ACT_DELAY) return 0;
    }
    return 1;
}

/* A new transition can take over now: no command is going out, and nothing runs that is never cut
 * (design 3): an input menu walk, or the commands of a device-power job. A wait, for an
 * acknowledgement or the device state too, ends at once. Queue lock held. */
static int at_boundary(void) {
    if (g_sender != SENDER_NONE) return 0;
    if (g_queued_after && g_queued_act[0] && other_runs()) return 0;
    if (g_device_job[0]) return job_commands_out() && g_step_state != ORCH_STEP_REPAIR; /* it is sent again */
    if (g_current_step == 0 || g_current_step >= g_queue_len) return 1;
    const orch_step_t *last = &g_queue[g_current_step - 1];
    return !(last->input_revision && !last->input_end &&
             g_queue[g_current_step].input_revision == last->input_revision);
}

/* The device's ready time when the job is taken over before its own warm-up step began: after the
 * waits before that step. Queue lock held. */
static void job_warm_exact(void) {
    if (!g_device_job[0] || g_job_failed || g_job_warm_idx == SIZE_MAX || g_current_step > g_job_warm_idx) return;
    uint64_t now = get_now_ms(), ready = now + g_job_warm_ms;
    if (delay_runs() && g_next_deadline_ms > now) ready += g_next_deadline_ms - now;
    for (size_t i = g_current_step; i < g_job_warm_idx; i++) ready += g_queue[i].delay_ms ? g_queue[i].delay_ms : 50;
    job_count(g_device_job, g_job_id, ready);
}

/* The devices known to be on, with the rest of their warm-up, or off, for the builder. Not one that a
 * device-power job took for on by its state: the switch looks at the state itself, sends its power on
 * again (it does no harm) and, when the state was late, its input too (early_look()). Nor one that a job
 * which has ended switched on without a toggle: it may be off by now, and is sent its power on again; its
 * power off after such a job too (again). Queue lock held. */
static size_t warm_hint(orch_warm_t *hint) {
    uint64_t now = get_now_ms();
    size_t n = 0;
    for (size_t i = 0; i < g_warm_n && n < ORCH_WARM_MAX; i++) {
        const int again = g_warm[i].old && g_warm[i].discrete;
        if (g_warm[i].on && (g_warm[i].job_state || again)) continue;
        memset(&hint[n], 0, sizeof(hint[n]));
        snprintf(hint[n].device_id, sizeof(hint[n].device_id), "%.31s", g_warm[i].id);
        hint[n].seq = g_warm[i].seq;
        hint[n].link = g_warm[i].link;
        hint[n].off = !g_warm[i].on;
        hint[n].by_state = g_warm[i].by_state;
        hint[n].again = (uint8_t)again;
        /* off with a ready_ms that has passed: its second power off has not gone out, it is due now */
        hint[n].rest_ms = g_warm[i].ready_ms > now ? (uint32_t)(g_warm[i].ready_ms - now) : !g_warm[i].on && g_warm[i].ready_ms;
        n++;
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

/* A switch takes over the running job, whose commands are out: the job ends now (its delays are
 * dropped when the switch's steps are queued). The devices it powered stay listed. */
static void job_hand_over(const char *activity_id) {
    uint64_t now = get_now_ms();
    uint32_t left = 0;
    ORCH_LOG("Orch: device %s powered %s, %d step(s) not sent; activity %s takes over its %s",
             g_device_job, g_device_job_on ? "on" : "off", g_failed_steps, activity_id,
             job_in_warmup(&left) || warm_last_ready(now, NULL) ? "warm-up" : "wait");
    for (size_t i = 0; i < g_warm_n; i++) {
        if (!g_warm[i].on) ORCH_LOG("Orch: device %s counted as off", g_warm[i].id);
        else ORCH_LOG("Orch: device %s counted as on, %u ms of its warm-up left", g_warm[i].id,
                      g_warm[i].ready_ms > now ? (unsigned)(g_warm[i].ready_ms - now) : 0);
    }
    g_device_job[0] = '\0';
    g_job_id = 0;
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
    int listed = warm_find(device_id);
    int in_job = g_device_job[0] && (strcmp(g_device_job, device_id) == 0 || (listed >= 0 && !g_warm[listed].old));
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
        int wi = g_device_job[0] && listed >= 0 && !g_warm[listed].old ? listed : -1;
        int full = listed < 0 && g_warm_n >= ORCH_WARM_MAX;
        /* the running job's own device, which the job does not count (it sends none of the
         * device's power steps: an always-on device's link close) */
        int own_same = wi < 0 && g_device_job[0] && strcmp(g_device_job, device_id) == 0 && g_device_job_on == on &&
                       !g_job_failed;
        int same = wi >= 0 && (g_warm[wi].asked ? g_warm[wi].asked == ORCH_ASKED(on) : g_warm[wi].on == on);
        if (same || own_same) {
            /* The device was already asked to go that way by the running job, or a job it took over
             * powered it that way (a power command that could not be sent does not count): nothing is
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
            if (prev_job[0]) job_note_kind();
            else warm_old();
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
            g_job_sent = 0;
            g_job_again = 0;
            int pi = warm_find(device_id);
            g_job_prev_had = pi >= 0;
            g_job_prev_on = pi >= 0 ? g_warm[pi].on : 0;
            g_job_prev_ready = pi >= 0 ? g_warm[pi].ready_ms : 0;
            g_job_prev_discrete = pi >= 0 && g_warm[pi].discrete;
            g_job_prev_old = pi >= 0 && g_warm[pi].old;
            g_job_prev_asked = pi >= 0 ? g_warm[pi].asked : 0;
            g_job_toggles = info->toggles;
            /* A toggle to a device that an earlier job has already switched that way turns it the other way
             * round, and so it counts. Not when its state says that it is not that way, nor when the user
             * does (use_state 0: Help). */
            int flips = pi >= 0 && g_warm[pi].asked && g_warm[pi].on == on && info->toggles && !info->discrete &&
                        use_state && !info->state_other;
            g_job_leaves = flips ? !on : on;
            /* the device goes this way in the job; a power on's ready time is planned from the gaps
             * and set again when its warm-up begins. Only when the job sends some of the device's
             * power steps: a job that only closes the Bluetooth link (an always-on device) does
             * not count it as off, and a switch still sends its power off. */
            if (info->power_steps > 0) {
                /* whatever becomes of the commands before it; one that flips counts from them */
                if (!flips) power_known(device_id);
                g_job_up = on ? info->warmup_ms : flips ? info->power_on_delay : 0;
                job_count(device_id, g_job_id, g_job_up ? get_now_ms() + own_duration + (on ? 0 : g_job_up) : 0);
                pi = warm_find(device_id);
                if (pi >= 0) g_warm[pi].job_state = strcmp(info->reason, "already_on") == 0;
            }
            if (on && info->warmup_ms) {
                g_job_warm_idx = own_steps - 1;
                g_job_warm_ms = info->warmup_ms;
            }
            ORCH_LOG("Orch: power %s device %s, %zu step(s), %u ms (job %u)", on ? "on" : "off", device_id, n,
                     info->duration_ms, g_job_id);
            if (flips) ORCH_LOG("Orch: device %s was %s already, its toggle switches it %s", device_id,
                                on ? "on" : "off", on ? "off" : "on");
            pthread_mutex_lock(&g_act_lock);
            set_state(g_state); /* same activity and state: the event carries sending true */
            pthread_mutex_unlock(&g_act_lock);
        }
    }
    queue_unlock_wake();
    if (rc == 0 && steps_out) {
        cJSON *arr = cJSON_CreateArray();
        for (size_t i = 0; arr && !info->running && i < n; i++) cJSON_AddItemToArray(arr, step_json(&steps[i], 1, NULL));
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

/* Entry i of a list that is made shorter in place moves to its end *n. An entry that stays where it is
 * must not be copied: the memcpy() of the Hub's uClibc clears the cache lines ahead of its writes (MIPS
 * "pref 30"), which are the ones it still has to read when both are the same. */
static void list_keep(void *list, size_t size, size_t *n, size_t i) {
    if (*n != i) memcpy((char *)list + *n * size, (const char *)list + i * size, size);
    (*n)++;
}

/* What Help does with one step (docs/ACTIVITY_FSM_DESIGN.md 10 and 5.3): 1 keep it, 0 leave it
 * out. A power toggle follows the device state; a discrete power on always goes out: it does no harm,
 * and who asks for Help may do so because the state is wrong. The first power-on step of each device is
 * listed in devices with that state and the action. */
static int help_keep_step(const struct ir_inventory *inv, const orch_step_t *s, orch_toggle_t *toggles,
                          size_t max_toggles, size_t *toggle_count, orch_help_device_t *devices,
                          size_t max_devices, size_t *device_count) {
    int kind = orch_step_power_on_kind(inv, s);
    if (kind == ORCH_POWER_NONE) return 1;
    device_view_t v;
    device_state_view(s->device_id, &v);
    const char *state = !v.known_source ? "" : v.power == 1 ? "on" : v.power == 0 ? "off" : "unknown";
    orch_help_action_t action;
    if (kind != ORCH_POWER_TOGGLE || strcmp(state, "off") == 0) action = ORCH_HELP_SENT;
    else action = strcmp(state, "on") == 0 ? ORCH_HELP_SKIPPED : ORCH_HELP_ASK;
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

/* The flight of an answer's toggle: no sequence waits for it or drops it (flight_abandon()) */
#define ORCH_FLIGHT_ANSWER 2

int orch_help_answer(const char *device_id, const char *command, int on) {
    queue_lock();
    /* the user has just looked: whatever was sent before, and what becomes of it, is older */
    int i = warm_find(device_id);
    if (i >= 0) warm_learn(device_id, on, on ? g_warm[i].ready_ms : 0); /* off: no warm-up runs */
    power_known(device_id);
    if (on) {
        queue_unlock_wake();
        return 0;
    }
    orch_step_t step;
    memset(&step, 0, sizeof(step));
    step.repair = 1;
    snprintf(step.description, sizeof(step.description), "Help answer: %.31s %.63s", device_id, command);
    snprintf(step.power_dev, sizeof(step.power_dev), "%s", device_id);
    step.power_dir = ORCH_DIR_ON;
    step.power_toggle = 1;
    unsigned token = ++g_step_token ? g_step_token : ++g_step_token;
    /* before the send: the machine may take the result while this thread still sends */
    orch_flight_t *f = flight_add(&step, token, ORCH_FLIGHT_ANSWER, g_gen, 0);
    queue_unlock();
    if (g_ha_ctx) g_ha_ctx->step_token = token;
    int rc = hw_device_command_send_ref(device_id, 0, NULL, command, NULL, NULL, HW_BTN_ACTION_TAP, HW_VALUE_NONE);
    queue_lock();
    /* not while the machine sends: the result of its step can be there before the step's flight. It takes
     * this one too then (power_undo()). */
    if (g_sender == SENDER_NONE) results_take();
    if (f && g_ha_ctx) f->cmd_seq = g_ha_ctx->cmd_seq;
    int bad = rc != 0 || (f && (f->res == RES_FAILED || f->res == RES_SKIPPED));
    if (!bad) {
        step_power_sent(&step, token, 0);
        i = warm_find(device_id);
        if (i >= 0) g_warm[i].learned = 1; /* a toggle still planned for it is one too many */
    }
    if (f && !bad && !f->res && g_ha_ctx && g_ha_ctx->step_begun) f->waited = 0; /* a refusal can still come */
    else if (f) memset(f, 0, sizeof(*f));
    warm_end();
    queue_unlock_wake();
    return rc;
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
    for (size_t i = 0; i < main_count; i++) main_steps[i].repair = main_steps[i].if_again = 1;
    for (size_t i = 0; i < bg_count; i++) bg_steps[i].step.repair = bg_steps[i].step.if_again = 1;
    for (size_t i = 0; i < main_count; i++) {
        if (help_keep_step(pinv, &main_steps[i], toggles, max_toggles, toggle_count, devices, max_devices,
                           device_count))
            list_keep(main_steps, sizeof(*main_steps), &m, i);
    }
    for (size_t i = 0; i < bg_count; i++) {
        if (help_keep_step(pinv, &bg_steps[i].step, toggles, max_toggles, toggle_count, devices, max_devices,
                           device_count))
            list_keep(bg_steps, sizeof(*bg_steps), &b, i);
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
        g_failed_steps = plan_cut(act_id);
        g_stop_done = 0;
        early_steps_drop();
        orch_enqueue_steps(all ? all : main_steps, m);
        orch_enqueue_bg_steps(bg_steps, b, m);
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

/* What a restart does with one step (#534): 1 keep it, 0 leave it out. Every step of the start
 * sequence stays but a power toggle, which would switch a device that is on off: only a toggle
 * the device state shows off goes out. A discrete power on always goes out. */
static int restart_keep_step(const struct ir_inventory *inv, const orch_step_t *s) {
    if (orch_step_power_on_kind(inv, s) != ORCH_POWER_TOGGLE) return 1;
    /* as Help reads it: a state from before the Hub's own last command is unknown, not off */
    device_view_t v;
    device_state_view(s->device_id, &v);
    if (v.known_source && v.power == 0) return 1;
    printf("[*] Orch: restart leaves out %s of device %s: a power toggle\n", s->command_name, s->device_id);
    return 0;
}

static int restart_activity_locked(const char *act_id, int dry_run, char *preview_json, size_t preview_len) {
    if (!act_id || !act_id[0] || strcmp(act_id, ORCH_POWEROFF_ID) == 0) return -3;
    if (!dry_run) {
        /* also in the middle of a cancel, which releases the queue lock while it stops the sends */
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
    /* the start sequence as from PowerOff: the power ons, the warm-up, the inputs, the steps */
    if (!main_steps || !bg_steps ||
        orch_build_steps(ORCH_POWEROFF_ID, act_id, main_steps, ORCH_MAX_STEPS, &main_count,
                         bg_steps, ORCH_MAX_STEPS, &bg_count, &sw_ms, &end_ms) != 0) {
        free(main_steps);
        free(bg_steps);
        return -1;
    }
    struct ir_inventory *inv = (struct ir_inventory *)calloc(1, sizeof(*inv));
    if (!inv) {
        free(main_steps);
        free(bg_steps);
        return -1;
    }
    int has_inv = (load_ir_inventory(inv) == 0);
    const struct ir_inventory *pinv = has_inv ? inv : NULL;
    size_t m = 0, b = 0;
    for (size_t i = 0; i < main_count; i++) {
        main_steps[i].if_again = 1; /* not the steps of a tail that is taken below: those are decided for the first time */
        if (restart_keep_step(pinv, &main_steps[i])) list_keep(main_steps, sizeof(*main_steps), &m, i);
    }
    for (size_t i = 0; i < bg_count; i++) {
        bg_steps[i].step.if_again = 1;
        if (restart_keep_step(pinv, &bg_steps[i].step)) list_keep(bg_steps, sizeof(*bg_steps), &b, i);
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
        for (size_t k = 0; k < m; k++) (all ? all : main_steps)[k].rerun = 1;
        for (size_t k = 0; k < b; k++) bg_steps[k].step.rerun = 1;
        pthread_mutex_lock(&g_act_lock);
        snprintf(g_target_act, sizeof(g_target_act), "%s", act_id);
        pthread_mutex_unlock(&g_act_lock);
        g_failed_steps = plan_cut(act_id);
        g_stop_done = 0;
        problem_clear(ORCH_PROBLEM_FAILED); /* an earlier restart's problem: this one starts anew */
        early_steps_drop();
        orch_enqueue_steps(all ? all : main_steps, m);
        orch_enqueue_bg_steps(bg_steps, b, m);
        free(all);
        /* Not a switch: no stop sequence, the activity stays, the switch count and
         * /tmp/activity_target are not touched (a remote's key layer stays on, as for Help). The
         * queue returns to running at its Switched marker or its last step; set after the steps
         * are queued, so the event carries sending true. */
        pthread_mutex_lock(&g_act_lock);
        set_state(m > 0 ? ORCH_STATE_STARTING : g_state);
        pthread_mutex_unlock(&g_act_lock);
        printf("[*] Orch: restart of %s: %zu step(s), %zu after Switched\n", act_id, m, b);
        fflush(stdout);
        if (g_progress_cb) {
            g_progress_cb(act_id, g_state, 0, (int)m, "Restart: re-running the activity's start sequence", 0, -1,
                          g_cb_user_data);
        }
    }
    free(main_steps);
    free(bg_steps);
    return 0;
}

int orch_restart_activity(const char *act_id, int dry_run, char *preview_json, size_t preview_len) {
    queue_lock();
    int rc = restart_activity_locked(act_id, dry_run, preview_json, preview_len);
    queue_unlock_wake();
    return rc;
}

/* ---- the machine's thread ---------------------------------------------------------------------- */

/* The deepest paths take about 60 KB: the build of a queued switch (its step lists are on the heap)
 * and the encoder of an infrared command */
#define ORCH_THREAD_STACK (128 * 1024)
/* The events of a pass (at most ORCH_BG_STEPS_PER_PASS tail steps and one main step, each with up to
 * three: the command, the frame, the "button" of an MQTT-type device) must fit in
 * the bus' ring with what waits there: with more than this waiting, the machine lets the main loop
 * empty it first (docs/API.md 14.6) */
#define ORCH_BUS_WAITING_MAX 8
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
        if (g_bg_queue[b].executed || !g_bg_queue[b].target_time_ms) continue;
        if (tail_behind(b)) continue; /* behind the step its tail waits for */
        ORCH_SOONER(g_bg_queue[b].target_time_ms);
    }
    pthread_mutex_unlock(&g_bg_lock);
    if (g_step_state == ORCH_STEP_DUE || (g_queued_act[0] && at_boundary())) ORCH_SOONER(now);
    if (g_step_state == ORCH_STEP_TIMED) ORCH_SOONER(g_next_deadline_ms);
    if (g_step_state == ORCH_STEP_ACK || g_step_state == ORCH_STEP_REPAIR) ORCH_SOONER(g_wait.until);
    if (g_step_state == ORCH_STEP_STATE) ORCH_SOONER(if_next_ms(&g_queue[g_wait.i], IF_MAIN, g_wait.next, now));
    if ((g_step_state == ORCH_STEP_ACK || g_step_state == ORCH_STEP_STATE) && g_device_job[0] && g_queued_act[0])
        ORCH_SOONER(now); /* nor that wait */
    for (int a = 0; a < TAIL_WAITS; a++) {
        if (!g_tail_wait[a].on) continue;
        ORCH_SOONER(g_tail_wait[a].state ? if_next_ms(&g_bg_queue[g_tail_wait[a].pos].step, IF_TAIL(a), g_tail_wait[a].next, now)
                                         : g_tail_wait[a].until);
    }
    for (int i = 0; i < ORCH_FLIGHT_MAX; i++) { /* a result came in during the pass */
        if (g_flight[i].token && g_flight[i].waited && g_flight[i].res && g_flight[i].tail != ORCH_FLIGHT_ANSWER)
            ORCH_SOONER(now);
    }
    uint64_t early = 0;
    if (early_waits(&early)) ORCH_SOONER(early > now ? early : now);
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
