#ifndef HUB_WS_H
#define HUB_WS_H

#ifdef __cplusplus
extern "C" {
#endif

#include "orchestrator.h"
#include "hub_events.h"

/* Event bus sink that broadcasts every event to the WebSocket clients */
void hub_ws_event_sink(const hub_event_t *ev, void *user);
/* Closes the WebSocket clients whose credential ended (main loop, before the events of the pass
 * go out, so such a client gets none of them) */
void hub_ws_auth_check(void);
/* Main loop, once per iteration after hub_events_dispatch(): sends the snapshot to clients that
 * upgraded since the last call (their first frame) */
void hub_ws_tick(void);
/* The snapshot object (spec 3.9) with msgId when non-zero; also the MQTT get_snapshot reply */
cJSON *hub_ws_snapshot_object(int msg_id);

void on_orch_progress(const char *activity_id, orch_state_t state,
                      int current_step, int total_steps,
                      const char *step_desc, int step_error, int failed_steps, void *user_data);
void handle_ws_client_message(int cfd);

#ifdef __cplusplus
}
#endif

#endif /* HUB_WS_H */
