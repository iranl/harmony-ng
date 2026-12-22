#ifndef HARMONY_SLEEP_TIMER_H
#define HARMONY_SLEEP_TIMER_H

/*
 * Activity sleep timer (issue #338): the Hub powers off the running activity when the timer runs
 * out, as the stock Logitech firmware's Sleep did.
 *
 * One timer per Hub, in RAM only: a reboot or a daemon restart clears it. It belongs to the
 * activity that runs when it is set (during a switch, the activity being started), and is
 * cancelled when that activity is stopped or another one is started by anyone (remote, web UI,
 * MQTT, API), as soon as the switch begins. At expiry it runs the same path as POST /api/poweroff
 * (orch_power_off), unless the Hub is just leaving the activity or has another one queued.
 *
 * Every change is a HUB_EV_SLEEP_TIMER event ("sleep_timer" on the WebSocket and MQTT) carrying
 * the state below and a "reason": started, cancelled, activity_changed, warning (once,
 * SLEEP_TIMER_WARN_S before the end) or expired.
 *
 * Start and cancel may come from any thread (HTTP workers, the MQTT handler, the key channel);
 * sleep_timer_tick() and the event sink run on the main loop.
 */

#include <stdint.h>
#include "cJSON.h"
#include "hub_events.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SLEEP_TIMER_MIN_MINUTES 1
#define SLEEP_TIMER_MAX_MINUTES 240
#define SLEEP_TIMER_WARN_S 60

/* Starts the timer, or replaces the deadline of the one that runs. Returns 200 (*resp: the state),
 * 400 (minutes out of range) or 409 (no activity running, or one being stopped); *resp then
 * holds {"error": "..."}. The caller frees *resp. */
int sleep_timer_start(int minutes, cJSON **resp);

/* sleep_timer_start for the activity the caller showed (a remote's Sleep Timer screen): 409 when
 * the Hub is no longer in, or going to, that activity, so a stale screen never times another
 * one. NULL or "" checks nothing. */
int sleep_timer_start_for(int minutes, const char *activity, cJSON **resp);
#define SLEEP_TIMER_ERR_OTHER_ACTIVITY "that activity is no longer running"

/* A request as POST /api/sleep-timer takes it, also the WebSocket and MQTT command channel's
 * sleep_timer action: "minutes" a whole number 0..240 or a string holding one, 0 cancels; an
 * optional "activity", a string as for sleep_timer_start_for(). Returns 200 (*resp: the state;
 * NULL when out of memory), 400 (minutes missing or not a whole number, or an "activity" that is
 * not a string) or a code of sleep_timer_start_for(); *resp then holds
 * {"error": "..."}. The caller frees *resp. */
int sleep_timer_request(const cJSON *req, cJSON **resp);
#define SLEEP_TIMER_ERR_MINUTES "minutes must be 1 to 240, or 0 to cancel"
#define SLEEP_TIMER_ERR_RANGE "minutes must be 1 to 240"
#define SLEEP_TIMER_ERR_ACTIVITY "activity must be a string"

/* Cancels the timer. Returns 1 when one was running, 0 when none was. */
int sleep_timer_cancel(void);

/* {"active", "activity", "minutes", "endsAt", "remainingS"}: the last four are null while no
 * timer runs. endsAt is a Unix time in seconds. The caller frees it. */
cJSON *sleep_timer_status(void);

/* Main loop, once per iteration: the warning and the expiry */
void sleep_timer_tick(void);

/* Event bus sink: cancels the timer when its activity stops or another one starts */
void sleep_timer_event_sink(const hub_event_t *ev, void *user);

/* The file hub_rf reads to tell the remotes: "<endsAt> <activity>\n" while a timer runs (endsAt
 * in Unix seconds), removed when none runs. Tests point it elsewhere (NULL: no file). */
/* "<end> <activity>" while a timer runs, the end in CLOCK_MONOTONIC seconds (the clock every
 * process shares, which a wall-clock step such as the first SNTP sync does not move) */
#define SLEEP_TIMER_STATE_FILE "/tmp/sleep_timer"
void sleep_timer_set_state_file(const char *path);

/* Tests: the clock in milliseconds (NULL restores CLOCK_MONOTONIC) and a reset of the state */
void sleep_timer_set_clock(uint64_t (*now_ms)(void));
void sleep_timer_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_SLEEP_TIMER_H */
