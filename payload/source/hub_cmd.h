#ifndef HUB_CMD_H
#define HUB_CMD_H

/*
 * Command executor shared by the WebSocket actions (hub_ws.c) and the MQTT command channel
 * (hub_mqtt.c, spec 5.3): one request object in, one reply object out, same actions, fields,
 * codes and errors on both transports.
 */

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Executes req->action. role: enum http_role value (1 user, 2 admin); a user role is limited to
 * the actions its REST equivalents allow. Returns a new reply object: "type" is "pong",
 * "activity_state", "snapshot" or "ack"; an ack carries "action", "ok", and on failure "code"
 * (HTTP-style) and "error". The request's "msgId" (number) or "id" (string) is echoed. */
cJSON *hub_cmd_execute(const cJSON *req, int role);

/* Where a request came from, for a reply that comes later: HUB_CMD_ORIGIN_MQTT, a WebSocket
 * client's socket, or HUB_CMD_ORIGIN_NONE (the caller waits: slow actions run inline). */
#define HUB_CMD_ORIGIN_NONE  (-2)
#define HUB_CMD_ORIGIN_MQTT  (-1)

/* As hub_cmd_execute, but a slow action (update_check, which runs update.sh or a download for
 * seconds) runs on a thread and returns NULL: its reply is delivered by hub_cmd_poll() to the
 * origin. Only one update check runs at a time; another request meanwhile gets 409. */
cJSON *hub_cmd_execute_from(const cJSON *req, int role, int origin);

/* Main loop: delivers the replies of finished slow actions (MQTT <base>/cmd/response, or the
 * WebSocket client if it is still connected) */
void hub_cmd_poll(void);

/* Request to hub_rf's API on the loopback (POST /api/rf/...); returns the HTTP status or -1 when
 * hub_rf is not running */
int hub_rf_request(const char *method, const char *path, const char *body);
/* hw_remote_ir_handler_t: a command bound to "RF remote" sent from a screen remote over hub_rf */
int hub_cmd_remote_ir_send(int slot, const char *device_id, const char *command, const char *command_id, int action,
                           int toggle);

/* POST to hub_rf's API on the loopback with a JSON body (NULL: none); *out the answer's JSON
 * body, NULL when it has none (the caller frees it). Returns the HTTP status, -1 when hub_rf does
 * not answer. */
int hub_rf_call(const char *path, const cJSON *body, cJSON **out);

/* Activity keys and favorites (docs/API.md 4.12, 4.13). POST /api/activity-key (favorite 0) and
 * POST /api/favorite (favorite 1) with their JSON body: the WebSocket actions activity_key and
 * favorite (the body's "action" is the key's, cmdAction there). role: enum http_role. Returns
 * the HTTP code, *out the answer ({"ok", ...} with "reason" and "error" on a refusal). */
int hub_cmd_activity_key_rest(const cJSON *body, int favorite, int role, cJSON **out);
/* GET /api/activity-keys (favorites 0) and GET /api/favorites (favorites 1; activity NULL for the
 * running one; detail: the key list's "bindings", ignored for the favorites). Returns the HTTP
 * code, *out the answer. */
int hub_cmd_key_list(int slot, int favorites, const char *activity, int detail, cJSON **out);

/* POST /api/ir-raw body -> hw_ir_send_raw. Returns the HTTP code and the reply object in *reply. */
int hub_cmd_ir_raw(const cJSON *req, cJSON **reply);

/* POST /api/ir-capture body {"enabled": bool} -> the IR capture mode (spec 3.14): on, every
 * learned signal is emitted as an ir_received event. Returns the HTTP code and the reply. */
int hub_cmd_ir_capture(const cJSON *req, cJSON **reply);
/* ir_i2s capture-state listener: emits HUB_EV_IR_CAPTURE (registered by hub_daemon at start) */
void hub_cmd_ir_capture_state_changed(void *user);

#ifdef __cplusplus
}
#endif

#endif /* HUB_CMD_H */
