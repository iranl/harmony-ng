#ifndef HARMONY_STATE_WATCH_H
#define HARMONY_STATE_WATCH_H

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start the thread that emits bt_status, rf_status, config_changed and update_state events on
 * the bus when that state changes. Returns 0 on success. */
int state_watch_start(void);

/* Offer an RF status object (the GET /api/rf/status object, ownership passes): emits rf_status
 * when it differs from the last one (link counters and battery voltage ignored). Any thread.
 * Returns 1 when an event was emitted. */
int state_watch_offer_rf_status(cJSON *obj);

/* GET /api/rf/status from hub_rf (at most 1.5 s in all): the parsed object, or NULL without a 200
 * answer. Any thread. */
cJSON *state_watch_fetch_rf_status(void);

/* hub_btstack's status file carries hosts[] (addr, name, connected, paired), host and state, but
 * no top-level ok, running, connected or pairing. Adds them when missing: running = hub_btstack's
 * pid is alive (true without a pid), connected = host.connected or any hosts[].connected,
 * pairing = host.pairing. Used for GET /api/bt-status and the bt_status event. */
void bt_status_normalize(cJSON *bt);

/* Takes each host's link_end and link_ms out of hub_btstack's status file: they are for the
 * device state, not the API. bt_status_normalize does it too; every other route that sends the
 * file (GET /api/remote-status, GET /api/remote-pair-status) calls this. */
void bt_status_strip_link(cJSON *bt);

/* New object {"devices": mtime, "activities": mtime, "settings": mtime, "remote_map": mtime,
 * "remote_layouts": mtime} (Unix seconds, 0 when a file is missing; remote_map = the newest slot
 * map) for the snapshot */
cJSON *state_watch_config_mtimes(void);
void state_watch_notify_config_changed(const char *name);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_STATE_WATCH_H */
