#ifndef RF_API_H
#define RF_API_H

#include "rf_state.h"

#include "rf_pending.h"

#ifdef __cplusplus
extern "C" {
#endif

void *api_server_worker(void *arg);

/* POST /api/rf/ir-play's handler (rf_ir_play_api() in rf_ir_push.c), set by hub_rf's main before
 * the API thread starts; unset (the tests that link the API alone) the route answers 501 */
typedef int (*rf_api_ir_play_fn)(const char *body, char **out);
void rf_api_set_ir_play(rf_api_ir_play_fn fn);

/* The first n bytes of a request in a buffer of cap bytes: 0 when its body (Content-Length) is
 * complete or it has none, 413 when the body does not fit the buffer, 400 when it stopped early */
int rf_api_body_status(const char *buf, size_t n, size_t cap);
/* POST /api/rf/layer?slot=N&on=0|1[&name=]: sets the slot's key layer (rf_keymap_layer_set()).
 * 0 when set; 400 for no slot or one outside 1 to MAX_PAIRED_REMOTES, no "on" or one other
 * than 0 or 1, or a name rf_keymap_layer_set() refuses. buf is the whole request. */
int rf_api_layer_post(const char *buf);
/* The body of GET and POST /api/rf/layer: {"ok", "slots": [{"slot", "on", "activity", "name"}]},
 * one entry per slot. The activity id is read from a file hub_daemon writes: it goes out as a
 * JSON string, whatever it holds. The caller frees it; NULL without memory. */
char *rf_api_layer_json(int ok);

/* POST /api/rf/key-run (internal, hub_daemon's activity keys and favorites): the answer for the
 * whole request buf, {"ok", "kind", "deviceId", "command", ...} or {"ok": false, "reason"}; the
 * caller frees it */
cJSON *rf_api_key_run(const char *buf);
/* POST /api/rf/key-list (favorites 0) and POST /api/rf/favorite-list (favorites 1) */
cJSON *rf_api_key_list(const char *buf, int favorites);

#define RF_STATUS_QUERY_RADIO  0x1
#define RF_STATUS_STABLE_ONLY  0x2
#define RF_STATUS_JSON_MAX (8192 + RF_PENDING_JSON_MAX) /* 6 slots and the changes to push */
/* Writes the GET /api/rf/status object to body; returns its length or -1 */
int rf_build_status_json(char *body, size_t len, unsigned flags);

#ifdef __cplusplus
}
#endif

#endif /* RF_API_H */
