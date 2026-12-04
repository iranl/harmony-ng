#ifndef RF_SLEEP_H
#define RF_SLEEP_H

#include "rf_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The remote's Sleep Timer screen (issue #338): an RF_MSG_SLEEP_REQUEST frame starts, cancels or
 * asks about the sleep timer through the daemon (/api/sleep-timer); the remote gets the state back
 * in RF_MSG_SLEEP_STATUS. */
void rf_sleep_request(const rf_frame_t *f);

/* The RF_MSG_SLEEP_STATUS code and the minutes left for the daemon's answer: HTTP status and body
 * of /api/sleep-timer (separate for the tests) */
uint8_t rf_sleep_status_from_http(int http_status, const char *body, uint16_t *minutes_left);

/* The remotes' status bar icon: the daemon's sleep_timer.h SLEEP_TIMER_STATE_FILE,
 * "<end> <activity>" while a timer runs, the end in CLOCK_MONOTONIC seconds */
#define RF_SLEEP_STATE_FILE "/tmp/sleep_timer"

/* From the activity sync loop: a change of the timer goes, unasked, to every remote that reports
 * RF_CAP_SLEEP_TIMER (RF_MSG_SLEEP_STATUS, acknowledged) */
void rf_sleep_poll(void);

/* A frame came from the slot (the remote is awake): what it did not acknowledge goes again.
 * restarted: its VERSION_REPORT, a remote that (re)started and shows no timer. */
void rf_sleep_remote_heard(uint8_t slot, int restarted);

/* The status code and minutes for a state file line; now: CLOCK_MONOTONIC seconds (separate for
 * the tests) */
uint8_t rf_sleep_status_from_state(const char *line, long long now, uint16_t *minutes_left);

/* The POST /api/sleep-timer body for a remote's pick: the minutes and the activity it showed
 * (dropped when it is not a plain id). Separate for the tests. */
void rf_sleep_request_body(uint16_t minutes, const char *activity, char *out, size_t len);

/* Tests: another state file, and everything sent forgotten */
void rf_sleep_set_state_file(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* RF_SLEEP_H */
