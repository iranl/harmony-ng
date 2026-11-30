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

#ifdef __cplusplus
}
#endif

#endif /* RF_SLEEP_H */
