/* Shared command executor, see hub_cmd.h. Runs on the main loop (WebSocket) or on the MQTT
 * tick (also the main loop); the hub_rf calls go over its loopback HTTP API. */
#define _GNU_SOURCE
#include "hub_cmd.h"
#include "utf8_cut.h"
#include "ir_i2s.h"
#include "ir_encoder.h"
#include "hub_ws.h"
#include "orchestrator.h"
#include "hw_action.h"
#include "hw_macro.h"
#include "bt_script.h"
#include "http_auth.h"
#include "config_store.h"
#include "hub_events.h"
#include "resource_cache.h"
#include "http_api_ota.h"
#include "http_api_activities.h"
#include "hub_mqtt.h"
#include "ws_server.h"
#include "hub_info.h"
#include "bt_common.h"
#include "bt_route.h"
#include "remote_slots.h"
#include "device_state.h"
#include "ha_bridge.h"
#include "ha_command.h"
#include "http_api_remotes.h"
#include "sleep_timer.h"
#include <pthread.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* line to the key pipe of the hub_btstack of host tgt's adapter (bt_route.h): the device with that
 * address decides; no target: the HID host role's */
static int bt_pipe_to_host(const char *tgt, const char *line) {
    bt_inst_id_t inst;
    cfg_snap_t *snap = NULL;
    bt_route_addr(config_store_devices_acquire(&snap), tgt, BT_ROLE_HID_HOST, inst);
    config_store_release(&snap);
    return hub_bt_pipe_send_to(inst, tgt, line);
}

#define RF_API_PORT 8092

/* ------------------------------------------------------------------------------------------ */

static const char *json_str(const cJSON *o, const char *k1, const char *k2, const char *k3) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, k1);
    if (!j && k2) j = cJSON_GetObjectItemCaseSensitive(o, k2);
    if (!j && k3) j = cJSON_GetObjectItemCaseSensitive(o, k3);
    return (j && cJSON_IsString(j) && j->valuestring) ? j->valuestring : NULL;
}

/* True when id names a configured activity, or is PowerOff's "-1" */
static int activity_id_known(const char *id) {
    if (!id || !id[0]) return 0;
    if (strcmp(id, "-1") == 0) return 1;
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_activities_acquire(&snap);
    const cJSON *arr = root ? cJSON_GetObjectItemCaseSensitive(root, "activities") : NULL;
    const cJSON *a = NULL;
    int found = 0;
    cJSON_ArrayForEach(a, arr) {
        const cJSON *jid = cJSON_GetObjectItemCaseSensitive(a, "id");
        char buf[32];
        const char *aid = NULL;
        if (jid && cJSON_IsString(jid)) aid = jid->valuestring;
        else if (jid && cJSON_IsNumber(jid)) {
            snprintf(buf, sizeof(buf), "%ld", (long)jid->valuedouble);
            aid = buf;
        }
        if (aid && strcmp(aid, id) == 0) {
            found = 1;
            break;
        }
    }
    config_store_release(&snap);
    return found;
}

/* The device command of an activity key or a favorite (activity_key_run()) is sent by
 * send_command with a request built here: "_ackAction" names its acks after the client's action,
 * "_keyReply" adds what the key resolved to (and "reason" "failed" to a refusal), also to
 * the ack of a Home Assistant command that comes later (ha_send_done()). */
static const char *key_ack_action(const cJSON *req, const char *action) {
    const cJSON *aa = cJSON_GetObjectItemCaseSensitive(req, "_ackAction");
    if (cJSON_IsString(aa) && (strcmp(aa->valuestring, "activity_key") == 0 || strcmp(aa->valuestring, "favorite") == 0))
        return aa->valuestring;
    return action;
}

static cJSON *reply_base(const cJSON *req, const char *type, const char *action) {
    cJSON *r = cJSON_CreateObject();
    if (!r) return NULL;
    cJSON_AddStringToObject(r, "type", type);
    action = key_ack_action(req, action);
    if (action) cJSON_AddStringToObject(r, "action", action);
    const cJSON *mid = cJSON_GetObjectItemCaseSensitive(req, "msgId");
    if (mid && cJSON_IsNumber(mid) && mid->valueint) cJSON_AddNumberToObject(r, "msgId", mid->valueint);
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(req, "id");
    if (id && cJSON_IsString(id) && id->valuestring[0]) {
        char idbuf[65];
        utf8_copy(idbuf, sizeof(idbuf), id->valuestring);
        cJSON_AddStringToObject(r, "id", idbuf);
    }
    return r;
}

/* The context of a request's device commands: its route, the broker login of an MQTT one, and its
 * text "id" (14.2) */
static void cmd_ctx_init(ha_send_ctx_t *ctx, const cJSON *req, int origin) {
    int mqtt = origin == HUB_CMD_ORIGIN_MQTT;
    ha_ctx_init(ctx, mqtt ? HA_ORIGIN_MQTT : HA_ORIGIN_API);
    ctx->mqtt_login = mqtt && hub_mqtt_broker_has_login();
    ctx->request_id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req, "id"));
}

static cJSON *ack(const cJSON *req, const char *action, int ok, int code, const char *err) {
    cJSON *r = reply_base(req, "ack", action);
    if (!r) return NULL;
    cJSON_AddBoolToObject(r, "ok", ok ? 1 : 0);
    if (!ok) {
        cJSON_AddNumberToObject(r, "code", code);
        cJSON_AddStringToObject(r, "error", err ? err : "error");
    }
    const cJSON *kr = key_ack_action(req, NULL) ? cJSON_GetObjectItemCaseSensitive(req, "_keyReply") : NULL;
    if (cJSON_IsObject(kr)) {
        if (!ok) cJSON_AddStringToObject(r, "reason", "failed");
        const cJSON *it;
        cJSON_ArrayForEach(it, kr) {
            if (it->string && !cJSON_GetObjectItemCaseSensitive(r, it->string))
                cJSON_AddItemToObject(r, it->string, cJSON_Duplicate(it, 1));
        }
    }
    return r;
}

static int hub_rf_request_ms(const char *method, const char *path, const char *body, int timeout_ms);

/* Request to hub_rf on the loopback; returns the HTTP status or -1 (hub_rf not running) */
int hub_rf_request(const char *method, const char *path, const char *body) {
    return hub_rf_request_ms(method, path, body, 600);
}

/* A command bound to "RF remote" (IR_PORT_REMOTE), sent from a screen remote: hub_rf finds the
 * code in the IR config it pushed and asks the remote (POST /api/rf/ir-play, rf_ir_push.h). Up to
 * about 1.5 s when the remote has to be woken first. hw_set_remote_ir_handler(). */
int hub_cmd_remote_ir_send(int slot, const char *device_id, const char *command, const char *command_id, int action,
                           int toggle) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return -1;
    if (slot > 0) cJSON_AddNumberToObject(o, "slot", slot);
    cJSON_AddStringToObject(o, "deviceId", device_id ? device_id : "");
    if (command && command[0]) cJSON_AddStringToObject(o, "command", command);
    if (command_id && command_id[0]) cJSON_AddStringToObject(o, "commandId", command_id);
    cJSON_AddStringToObject(o, "action", action == HW_BTN_ACTION_PRESS ? "press"
                                         : action == HW_BTN_ACTION_RELEASE ? "release" : "tap");
    if (toggle >= 0) cJSON_AddNumberToObject(o, "toggle", toggle ? 1 : 0);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!body || strlen(body) > 400) {
        free(body);
        return -1;
    }
    int st = hub_rf_request_ms("POST", "/api/rf/ir-play", body, 2500);
    free(body);
    if (st != 200)
        printf("[!] IR from a remote: %s/%s not sent (hub_rf HTTP %d)\n", device_id ? device_id : "", command ? command : "", st);
    return st == 200 ? 0 : -1;
}

static int hub_rf_request_ms(const char *method, const char *path, const char *body, int timeout_ms) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct timeval tv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(RF_API_PORT);
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
        close(s);
        return -1;
    }
    char req[640];
    int blen = body ? (int)strlen(body) : 0;
    int n = snprintf(req, sizeof(req), "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nContent-Type: application/json\r\n"
                     "Content-Length: %d\r\nConnection: close\r\n\r\n", method, path, RF_API_PORT, blen);
    if (n <= 0 || send(s, req, (size_t)n, MSG_NOSIGNAL) != n || (blen && send(s, body, (size_t)blen, MSG_NOSIGNAL) != blen)) {
        close(s);
        return -1;
    }
    char resp[256] = {0};
    ssize_t r = recv(s, resp, sizeof(resp) - 1, 0);
    close(s);
    int status = -1;
    if (r > 0 && sscanf(resp, "HTTP/%*s %d", &status) == 1) return status;
    return -1;
}

/* ------------------------------------------------------------------------------------------ */
/* ir_capture (spec 3.14)                                                                     */

/* Capture thread: one learned signal -> ir_received on the bus (WebSocket clients, MQTT
 * <base>/ir/received). timings are signed microseconds (+ mark, - space) from the raw string,
 * modulation the measured carrier or null. */
static void ir_capture_emit(const char *raw, uint32_t measured_hz, void *user) {
    (void)user;
    int32_t *t = (int32_t *)malloc(IR_RAW_MAX_TIMINGS * sizeof(int32_t));
    if (!t) return;
    int n = ir_parse_harmony_raw(raw, NULL, t, IR_RAW_MAX_TIMINGS);
    if (n < 2) {
        free(t);
        return;
    }
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    if (!o || !arr) {
        cJSON_Delete(o);
        cJSON_Delete(arr);
        free(t);
        return;
    }
    if (measured_hz) cJSON_AddNumberToObject(o, "modulation", (double)measured_hz);
    else cJSON_AddNullToObject(o, "modulation");
    for (int i = 0; i < n; i++) cJSON_AddItemToArray(arr, cJSON_CreateNumber((double)t[i]));
    cJSON_AddItemToObject(o, "timings", arr);
    free(t);
    hub_events_emit(HUB_EV_IR_RECEIVED, o);
}

/* The mode turned on or off or its receiver problem changed -> ir_capture on the bus (WebSocket
 * clients; the MQTT sink republishes <base>/hub). Same fields as /api/status. */
void hub_cmd_ir_capture_state_changed(void *user) {
    (void)user;
    cJSON *o = cJSON_CreateObject();
    if (!o) return;
    hub_info_add_ir_capture(o);
    hub_events_emit(HUB_EV_IR_CAPTURE, o);
}

int hub_cmd_ir_capture(const cJSON *req, cJSON **reply) {
    *reply = cJSON_CreateObject();
    const cJSON *je = req ? cJSON_GetObjectItemCaseSensitive(req, "enabled") : NULL;
    if (!je || !cJSON_IsBool(je)) {
        cJSON_AddBoolToObject(*reply, "ok", 0);
        cJSON_AddStringToObject(*reply, "error", "enabled: boolean required");
        return 400;
    }
    int enable = cJSON_IsTrue(je);
    char err[160] = {0};
    int rc = ir_i2s_capture_mode_set(enable, ir_capture_emit, NULL, err, sizeof(err));
    int code = 200;
    if (rc == -2 || rc == -3 || rc == -7) code = 503;
    else if (rc != 0) code = 500;
    cJSON_AddBoolToObject(*reply, "ok", code == 200);
    cJSON_AddBoolToObject(*reply, "ir_capture", ir_i2s_capture_mode_enabled());
    if (code != 200) cJSON_AddStringToObject(*reply, "error", err[0] ? err : "IR capture could not start");
    else printf("[*] IR capture mode %s\n", enable ? "on" : "off");
    return code;
}

/* ------------------------------------------------------------------------------------------ */
/* ir_raw                                                                                      */

int hub_cmd_ir_raw(const cJSON *req, cJSON **reply) {
    *reply = NULL;
    if (!req || !cJSON_IsObject(req)) {
        *reply = cJSON_CreateObject();
        cJSON_AddBoolToObject(*reply, "ok", 0);
        cJSON_AddStringToObject(*reply, "error", "body: JSON object required");
        return 400;
    }
    const char *err = NULL;
    uint32_t freq = 38000;
    int port = 7, repeats = 1;
    const cJSON *jf = cJSON_GetObjectItemCaseSensitive(req, "frequency");
    if (jf) {
        if (!cJSON_IsNumber(jf) || jf->valuedouble < 0 || jf->valuedouble != (double)(long)jf->valuedouble) err = "frequency: integer Hz required";
        else if (jf->valuedouble != 0 && (jf->valuedouble < 20000 || jf->valuedouble > 60000)) err = "frequency: 0 or 20000 to 60000 Hz";
        /* 0 is the default carrier: the blaster has no unmodulated output (0 was documented as
         * unmodulated and went out at 38 kHz anyway) */
        else if (jf->valuedouble != 0) freq = (uint32_t)jf->valuedouble;
    }
    const cJSON *jp = cJSON_GetObjectItemCaseSensitive(req, "port");
    if (!err && jp) {
        if (!cJSON_IsNumber(jp) || jp->valueint < 1 || jp->valueint > 0x7f) err = "port: bitmask 1 to 127";
        else port = jp->valueint;
    }
    const cJSON *jr = cJSON_GetObjectItemCaseSensitive(req, "repeats");
    if (!err && jr) {
        if (!cJSON_IsNumber(jr) || jr->valueint < 1 || jr->valueint > 10) err = "repeats: 1 to 10";
        else repeats = jr->valueint;
    }
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(req, "timings");
    size_t count = 0;
    uint32_t *timings = NULL;
    if (!err) {
        if (!jt || !cJSON_IsArray(jt)) err = "timings: array required";
        else {
            int n = cJSON_GetArraySize(jt);
            if (n < 2 || n > 2048) err = "timings: 2 to 2048 values";
            else {
                timings = (uint32_t *)calloc((size_t)n, sizeof(uint32_t));
                if (!timings) err = "timings: out of memory";
                int signed_form = 0, i = 0;
                const cJSON *it = NULL;
                cJSON_ArrayForEach(it, jt) {
                    if (err) break;
                    if (!cJSON_IsNumber(it) || it->valuedouble != (double)(long)it->valuedouble) { err = "timings: integers required"; break; }
                    long v = (long)it->valuedouble;
                    if (i == 0) {
                        if (v <= 0) { err = "timings: first value must be a positive mark"; break; }
                    } else if (i == 1) {
                        signed_form = (v < 0);
                    }
                    if (signed_form) {
                        if ((i % 2 == 0 && v <= 0) || (i % 2 == 1 && v >= 0)) { err = "timings: signed form must alternate mark (+) and space (-)"; break; }
                    } else if (v <= 0) {
                        err = "timings: values must be positive (or use the signed form)";
                        break;
                    }
                    long a = v < 0 ? -v : v;
                    if (a > 65535) { err = "timings: each value 1 to 65535 us"; break; }
                    timings[i++] = (uint32_t)a;
                }
                count = (size_t)n;
            }
        }
    }
    if (err) {
        free(timings);
        *reply = cJSON_CreateObject();
        cJSON_AddBoolToObject(*reply, "ok", 0);
        cJSON_AddStringToObject(*reply, "error", err);
        return 400;
    }
    uint64_t sum_us = 0;
    for (size_t i = 0; i < count; i++) sum_us += timings[i];
    int rc = hw_ir_send_raw(freq, timings, count, (uint8_t)port, (uint8_t)repeats);
    free(timings);
    *reply = cJSON_CreateObject();
    if (rc == -EBUSY) {
        cJSON_AddBoolToObject(*reply, "ok", 0);
        cJSON_AddStringToObject(*reply, "error", "busy");
        return 409;
    }
    if (rc != 0) {
        cJSON_AddBoolToObject(*reply, "ok", 0);
        cJSON_AddStringToObject(*reply, "error", "IR transmit failed");
        return 500;
    }
    cJSON_AddBoolToObject(*reply, "ok", 1);
    cJSON_AddNumberToObject(*reply, "count", (double)count);
    cJSON_AddNumberToObject(*reply, "frequency", (double)freq);
    /* hw_ir_send_raw() plays the start frame plus (repeats - 1) repeat frames. */
    cJSON_AddNumberToObject(*reply, "duration_ms", (double)((sum_us * (uint64_t)repeats + 999) / 1000));
    return 200;
}

/* ------------------------------------------------------------------------------------------ */

static int btn_action_from(const char *s) {
    if (!s) return HW_BTN_ACTION_TAP;
    if (strcasecmp(s, "press") == 0 || strcasecmp(s, "down") == 0) return HW_BTN_ACTION_PRESS;
    if (strcasecmp(s, "hold") == 0 || strcasecmp(s, "repeat") == 0) return HW_BTN_ACTION_REPEAT;
    if (strcasecmp(s, "release") == 0 || strcasecmp(s, "up") == 0) return HW_BTN_ACTION_RELEASE;
    return HW_BTN_ACTION_TAP;
}

/* An ack carrying the fields of a REST reply (minus its own ok/success flag) */
static cJSON *ack_with(const cJSON *req, const char *action, int code, const cJSON *rest) {
    int ok = (code >= 200 && code < 300);
    const char *err = NULL;
    if (!ok && rest) {
        const cJSON *e = cJSON_GetObjectItemCaseSensitive(rest, "error");
        if (e && cJSON_IsString(e)) err = e->valuestring;
    }
    cJSON *r = ack(req, action, ok, code, err);
    if (!r || !ok || !rest) return r;
    const cJSON *it;
    cJSON_ArrayForEach(it, rest) {
        if (!it->string || strcmp(it->string, "ok") == 0 || strcmp(it->string, "success") == 0) continue;
        if (cJSON_GetObjectItemCaseSensitive(r, it->string)) continue;
        cJSON_AddItemToObject(r, it->string, cJSON_Duplicate(it, 1));
    }
    return r;
}

/* An ack carrying every field of a REST answer, a refusal's too (its last_seq, last_session or
 * retry_after): ack_with() keeps only the error of a refusal */
static cJSON *ack_all(const cJSON *req, const char *action, int code, const cJSON *rest) {
    int ok = (code >= 200 && code < 300);
    const cJSON *e = rest ? cJSON_GetObjectItemCaseSensitive(rest, "error") : NULL;
    cJSON *r = ack(req, action, ok, code, cJSON_IsString(e) ? e->valuestring : NULL);
    if (!r || !rest) return r;
    const cJSON *it;
    cJSON_ArrayForEach(it, rest) {
        if (!it->string || strcmp(it->string, "ok") == 0 || strcmp(it->string, "success") == 0) continue;
        if (cJSON_GetObjectItemCaseSensitive(r, it->string)) continue;
        cJSON_AddItemToObject(r, it->string, cJSON_Duplicate(it, 1));
    }
    return r;
}

/* update_check: the check, then the GET /api/update-status fields (spec 5.3) */
static cJSON *update_check_reply(const cJSON *req) {
    cJSON *chk = ota_update_check(req);
    if (chk && ota_reply_code(chk, 200, 200) == 403) {
        /* a development channel while authentication is off */
        cJSON *r = ack_with(req, "update_check", 403, chk);
        cJSON_Delete(chk);
        return r;
    }
    cJSON *st = ota_update_status();
    if (st && chk) {
        const cJSON *msg = cJSON_GetObjectItemCaseSensitive(chk, "message");
        if (msg && cJSON_IsString(msg)) cJSON_AddStringToObject(st, "message", msg->valuestring);
    }
    cJSON *r = ack_with(req, "update_check", st ? 200 : 500, st);
    cJSON_Delete(chk);
    cJSON_Delete(st);
    return r;
}

/* Replies of slow actions, produced on a thread, delivered by hub_cmd_poll on the main loop */
typedef struct deferred {
    int origin;
    unsigned int origin_gen; /* WebSocket client generation (ws_client_gen) when it asked */
    cJSON *req;
    cJSON *reply;
    struct deferred *next;
} deferred_t;
static pthread_mutex_t g_deferred_lock = PTHREAD_MUTEX_INITIALIZER;
static deferred_t *g_deferred_head;
static int g_update_check_running;

static void *update_check_thread(void *arg) {
    deferred_t *d = (deferred_t *)arg;
    d->reply = update_check_reply(d->req);
    pthread_mutex_lock(&g_deferred_lock);
    d->next = g_deferred_head;
    g_deferred_head = d;
    g_update_check_running = 0;
    pthread_mutex_unlock(&g_deferred_lock);
    return NULL;
}

void hub_cmd_poll(void) {
    pthread_mutex_lock(&g_deferred_lock);
    deferred_t *list = g_deferred_head;
    g_deferred_head = NULL;
    pthread_mutex_unlock(&g_deferred_lock);
    while (list) {
        deferred_t *d = list;
        list = list->next;
        if (d->reply) {
            if (d->origin == HUB_CMD_ORIGIN_MQTT) {
                hub_mqtt_deliver_reply(d->req, d->reply);
            } else if (d->origin >= 0 && d->origin_gen != 0 && ws_client_gen(d->origin) == d->origin_gen) {
                char *txt = cJSON_PrintUnformatted(d->reply);
                if (txt) {
                    if (ws_send_text(d->origin, txt) != 0) ws_remove_client(d->origin);
                    free(txt);
                }
            }
        }
        cJSON_Delete(d->reply);
        cJSON_Delete(d->req);
        free(d);
    }
}

/* The result of a single Home Assistant command sent by send_command (12.4): its ack is a reply
 * that comes later, delivered by hub_cmd_poll as update_check's is. Called on the main loop. */
static void ha_send_done(void *arg, int code, const char *error) {
    deferred_t *d = (deferred_t *)arg;
    const char *action = json_str(d->req, "action", NULL, NULL);
    d->reply = code == 200 ? ack(d->req, action, 1, 200, NULL)
                           : ack(d->req, action, 0, code, code == 503 ? HW_ERR_HA_NO_BRIDGE_TEXT :
                                                          code == 504 ? "Home Assistant did not answer" : error);
    pthread_mutex_lock(&g_deferred_lock);
    d->next = g_deferred_head;
    g_deferred_head = d;
    pthread_mutex_unlock(&g_deferred_lock);
}

/* ------------------------------------------------------------------------------------------ */
/* Activity keys and favorites (docs/API.md 4.12, 4.13): hub_rf looks the key up as the slot's    */
/* remote's and runs what is not a device command; the device command comes back and goes out     */
/* through send_command, as an API command.                                                       */

static cJSON *execute(const cJSON *req, int role, int origin);

static int rf_call_port(void) {
#ifdef TEST_HARNESS
    const char *p = getenv("HARMONY_TEST_RF_PORT"); /* a fake hub_rf in host tests */
    if (p && atoi(p) > 0) return atoi(p);
#endif
    return RF_API_PORT;
}

/* POST path to hub_rf with a JSON body; *out the answer's JSON body (the caller frees it). Returns
 * the HTTP status, -1 when hub_rf does not answer. */
int hub_rf_call(const char *path, const cJSON *body, cJSON **out) {
    if (out) *out = NULL;
    int port = rf_call_port();
    char *txt = body ? cJSON_PrintUnformatted(body) : NULL;
    int blen = txt ? (int)strlen(txt) : 0;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        free(txt);
        return -1;
    }
    /* hub_rf answers one request at a time: a wake or a sleep before this one takes up to 1 s */
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons((uint16_t)port);
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    char hdr[256];
    int n = snprintf(hdr, sizeof(hdr), "POST %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nContent-Type: application/json\r\n"
                     "Content-Length: %d\r\nConnection: close\r\n\r\n", path, port, blen);
    if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) != 0 || n <= 0 || n >= (int)sizeof(hdr) ||
        send(s, hdr, (size_t)n, MSG_NOSIGNAL) != n || (blen && send(s, txt, (size_t)blen, MSG_NOSIGNAL) != blen)) {
        close(s);
        free(txt);
        return -1;
    }
    free(txt);
    size_t cap = 32768, got = 0;
    char *resp = (char *)malloc(cap);
    if (!resp) {
        close(s);
        return -1;
    }
    for (;;) {
        if (got >= cap - 1) {
            /* a key list with its bindings (GET /api/activity-keys?detail=1) can pass 32 KB; one
             * larger than 256 KB is cut and does not parse */
            char *bigger = cap < 262144 ? (char *)realloc(resp, cap * 2) : NULL;
            if (!bigger) break;
            resp = bigger;
            cap *= 2;
        }
        ssize_t r = recv(s, resp + got, cap - 1 - got, 0);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(s);
    resp[got] = '\0';
    int status = -1;
    if (got == 0 || sscanf(resp, "HTTP/%*s %d", &status) != 1) status = -1;
    const char *b = strstr(resp, "\r\n\r\n");
    if (status > 0 && out && b) *out = cJSON_Parse(b + 4);
    free(resp);
    return status;
}

/* The HTTP status and text of a reason hub_rf gave */
static int key_reason_code(const char *reason, const char **text) {
    static const struct { const char *reason; int code; const char *text; } k[] = {
        { "invalid_slot", 400, "slot: 1 to 6" },
        { "bad_request", 400, "a key name (letters, digits, '_' and '-') and an action tap, press, hold or release" },
        { "no_map", 404, "the slot has no button map" },
        { "unknown_favorite", 404, "the running activity has no favorite with that label" },
        { "no_activity", 409, "no activity is running" },
        { "unbound", 409, "nothing is bound to it in the running activity: nothing was sent" },
    };
    for (size_t i = 0; reason && i < sizeof(k) / sizeof(k[0]); i++) {
        if (strcmp(reason, k[i].reason) == 0) {
            if (text) *text = k[i].text;
            return k[i].code;
        }
    }
    if (text) *text = "hub_rf refused";
    return 500;
}

static cJSON *key_refusal(const cJSON *req, const char *action, int code, const char *reason, const char *text) {
    cJSON *r = ack(req, action, 0, code, text);
    if (r) cJSON_AddStringToObject(r, "reason", reason);
    return r;
}

/* The key's action, tap by default; NULL for one that is not allowed */
static const char *key_action_norm(const char *a) {
    if (!a || !a[0] || strcasecmp(a, "tap") == 0) return "tap";
    if (strcasecmp(a, "press") == 0 || strcasecmp(a, "down") == 0) return "press";
    if (strcasecmp(a, "hold") == 0 || strcasecmp(a, "repeat") == 0) return "hold";
    if (strcasecmp(a, "release") == 0 || strcasecmp(a, "up") == 0) return "release";
    return NULL;
}

static void key_copy(cJSON *dst, const cJSON *src, const char *name) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(src, name);
    if (j) cJSON_AddItemToObject(dst, name, cJSON_Duplicate(j, 1));
}

/* activity_key {"slot", "button", "cmdAction"} and favorite {"slot", "label"} */
static cJSON *activity_key_run(const cJSON *req, const char *action, int role, int origin) {
    int is_fav = strcmp(action, "favorite") == 0;
    int slot = 1;
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(req, "slot");
    if (js) {
        if (!cJSON_IsNumber(js) || js->valuedouble != (double)js->valueint || js->valueint < 1 || js->valueint > REMOTE_SLOT_MAX)
            return key_refusal(req, action, 400, "invalid_slot", "slot: 1 to 6");
        slot = js->valueint;
    }
    const char *name = json_str(req, is_fav ? "label" : "button", NULL, NULL);
    const char *ka = "tap";
    if (!is_fav) {
        /* a cmdAction that is not text (a number, null) is refused on every transport, not a tap */
        const cJSON *jka = cJSON_GetObjectItemCaseSensitive(req, "cmdAction");
        ka = (jka && !cJSON_IsString(jka)) ? NULL : key_action_norm(json_str(req, "cmdAction", NULL, NULL));
    }
    if (!name || !name[0] || !ka)
        return key_refusal(req, action, 400, "bad_request",
                           is_fav ? "label required" : "button required; cmdAction tap, press, hold or release");

    cJSON *body = cJSON_CreateObject();
    cJSON *res = NULL;
    int st = -1;
    if (body) {
        cJSON_AddNumberToObject(body, "slot", slot);
        cJSON_AddStringToObject(body, is_fav ? "label" : "button", name);
        if (!is_fav) cJSON_AddStringToObject(body, "action", ka);
        st = hub_rf_call("/api/rf/key-run", body, &res);
        cJSON_Delete(body);
    }
    if (st != 200 || !cJSON_IsObject(res)) {
        cJSON_Delete(res);
        return key_refusal(req, action, 503, "rf_unavailable", st < 0 ? "hub_rf not running" : "hub_rf did not answer");
    }
    if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(res, "ok"))) {
        const char *reason = json_str(res, "reason", NULL, NULL);
        const char *text = NULL;
        int code = key_reason_code(reason, &text);
        cJSON *r = key_refusal(req, action, code, reason ? reason : "bad_request", text);
        cJSON_Delete(res);
        return r;
    }

    const char *kind = json_str(res, "kind", NULL, NULL);
    cJSON *keyrep = cJSON_CreateObject();
    if (keyrep) {
        cJSON_AddNumberToObject(keyrep, "slot", slot);
        cJSON_AddStringToObject(keyrep, is_fav ? "label" : "button", name);
        cJSON_AddStringToObject(keyrep, "kind", kind ? kind : "none");
        key_copy(keyrep, res, "deviceId");
        key_copy(keyrep, res, "command");
        key_copy(keyrep, res, "activity");
        key_copy(keyrep, res, "minutes");
    }
    cJSON *r = NULL;
    int sent = 1;
    /* hub_rf runs nothing but a layer toggle (rf_keymap.h): what the binding asks for runs here,
     * through the action that does it for a client (an activity's or Help's ack, or the command's
     * ack later for a Home Assistant command), named after the client's action and carrying the
     * key's fields. A binding is the remote's: it runs whatever the token's role, as the remote's
     * key does (Help is an admin action otherwise). */
    const char *run = NULL;
    if (kind && strcmp(kind, "command") == 0) run = "send_command";
    else if (kind && strcmp(kind, "activity_start") == 0) run = "start_activity";
    else if (kind && strcmp(kind, "activity_stop") == 0) run = "stop_activity";
    else if (kind && strcmp(kind, "help") == 0) run = "activity_help";
    if (run) {
        cJSON *sreq = cJSON_CreateObject();
        if (sreq) {
            cJSON_AddStringToObject(sreq, "action", run);
            cJSON_AddStringToObject(sreq, "_ackAction", action);
            key_copy(sreq, req, "msgId");
            key_copy(sreq, req, "id");
            if (strcmp(run, "send_command") == 0) {
                /* the command goes out as send_command's single command with this action (10.3) */
                key_copy(sreq, res, "deviceId");
                key_copy(sreq, res, "command");
                key_copy(sreq, res, "commandId");
                key_copy(sreq, res, "transport");
                key_copy(sreq, res, "plugin");
                key_copy(sreq, res, "value");
                key_copy(sreq, res, "by");
                cJSON_AddStringToObject(sreq, "cmdAction", ka);
            } else if (strcmp(run, "start_activity") == 0) {
                key_copy(sreq, res, "activity");
            }
            if (keyrep) cJSON_AddItemToObject(sreq, "_keyReply", cJSON_Duplicate(keyrep, 1));
            r = execute(sreq, strcmp(run, "send_command") == 0 ? role : (int)ROLE_ADMIN, origin);
            cJSON_Delete(sreq);
            /* NULL: a Home Assistant command, whose ack comes later (ha_send_done()) */
            sent = !r || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "ok"));
        } else {
            r = ack(req, action, 0, 500, "out of memory");
            sent = 0;
        }
    } else if (kind && strcmp(kind, "sleep_timer") == 0) {
        const cJSON *jm = cJSON_GetObjectItemCaseSensitive(res, "minutes");
        int minutes = cJSON_IsNumber(jm) ? jm->valueint : -1;
        cJSON *st = NULL;
        int code = 400;
        if (minutes == 0) {
            sleep_timer_cancel();
            st = sleep_timer_status();
            code = 200;
        } else if (minutes > 0) {
            code = sleep_timer_start(minutes, &st);
        }
        r = ack_with(req, action, code, st);
        cJSON_Delete(st);
        sent = code == 200;
    } else {
        /* a layer turned, a hold or release with nothing held, or a layer key during an activity
         * switch (kind none: bound, but nothing turned yet) */
        r = ack(req, action, 1, 200, NULL);
    }
    if (r && keyrep) {
        if (!sent && !cJSON_GetObjectItemCaseSensitive(r, "reason")) cJSON_AddStringToObject(r, "reason", "failed");
        const cJSON *it;
        cJSON_ArrayForEach(it, keyrep) {
            if (it->string && !cJSON_GetObjectItemCaseSensitive(r, it->string))
                cJSON_AddItemToObject(r, it->string, cJSON_Duplicate(it, 1));
        }
    }
    /* the button event of the key, as a remote's key gives (10.13): not for a hold, nor for a
     * favorite (a remote's favorites give none) */
    if (sent && !is_fav && strcmp(ka, "hold") != 0) {
        http_api_remotes_button_event(slot, name, ka, "activity_key", json_str(res, "deviceId", NULL, NULL),
                                      json_str(res, "command", NULL, NULL));
    }
    cJSON_Delete(keyrep);
    cJSON_Delete(res);
    return r;
}

/* POST /api/activity-key and POST /api/favorite: the body as the WebSocket action's request
 * ("action" of the body is the key's action, cmdAction on the WebSocket). Returns the HTTP code,
 * *out the answer. */
int hub_cmd_activity_key_rest(const cJSON *body, int favorite, int role, cJSON **out) {
    cJSON *req = cJSON_CreateObject();
    *out = NULL;
    if (!req) return 500;
    cJSON_AddStringToObject(req, "action", favorite ? "favorite" : "activity_key");
    if (cJSON_IsObject(body)) {
        key_copy(req, body, "slot");
        key_copy(req, body, favorite ? "label" : "button");
        if (!favorite) {
            const cJSON *a = cJSON_GetObjectItemCaseSensitive(body, "action");
            if (a) cJSON_AddItemToObject(req, "cmdAction", cJSON_Duplicate(a, 1));
        }
    }
    cJSON *r = activity_key_run(req, favorite ? "favorite" : "activity_key", role, HUB_CMD_ORIGIN_NONE);
    cJSON_Delete(req);
    if (!r) return 500;
    int ok = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "ok"));
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(r, "code");
    int code = ok ? 200 : (cJSON_IsNumber(jc) ? jc->valueint : 500);
    cJSON_DeleteItemFromObject(r, "type");
    cJSON_DeleteItemFromObject(r, "action");
    cJSON_DeleteItemFromObject(r, "code");
    *out = r;
    return code;
}

/* GET /api/activity-keys (favorites 0) and GET /api/favorites (favorites 1); activity optional,
 * detail for the key list only */
int hub_cmd_key_list(int slot, int favorites, const char *activity, int detail, cJSON **out) {
    *out = NULL;
    const char *text = NULL;
    const char *reason = NULL;
    int code = 200;
    cJSON *res = NULL;
    if (slot < 1 || slot > REMOTE_SLOT_MAX) {
        reason = "invalid_slot";
        code = key_reason_code(reason, &text);
    } else {
        cJSON *body = cJSON_CreateObject();
        int st = -1;
        if (body) {
            cJSON_AddNumberToObject(body, "slot", slot);
            if (activity && activity[0]) cJSON_AddStringToObject(body, "activity", activity);
            if (!favorites && detail) cJSON_AddBoolToObject(body, "detail", 1);
            st = hub_rf_call(favorites ? "/api/rf/favorite-list" : "/api/rf/key-list", body, &res);
            cJSON_Delete(body);
        }
        if (st != 200 || !cJSON_IsObject(res)) {
            reason = "rf_unavailable";
            text = st < 0 ? "hub_rf not running" : "hub_rf did not answer";
            code = 503;
        } else if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(res, "ok"))) {
            reason = json_str(res, "reason", NULL, NULL);
            code = key_reason_code(reason, &text);
            if (!reason) reason = "bad_request";
        }
    }
    if (code == 200) {
        *out = res;
        return 200;
    }
    cJSON *o = cJSON_CreateObject();
    if (o) {
        cJSON_AddBoolToObject(o, "ok", 0);
        cJSON_AddStringToObject(o, "reason", reason);
        cJSON_AddStringToObject(o, "error", text);
    }
    cJSON_Delete(res);  /* after the copy: reason can point into it */
    *out = o;
    return code;
}

cJSON *hub_cmd_execute(const cJSON *req, int role) {
    return hub_cmd_execute_from(req, role, HUB_CMD_ORIGIN_NONE);
}

/* "_ackAction" and "_keyReply" are set by activity_key_run() only: a client's request that
 * carries them is refused, so no client renames its ack or adds fields to it */
cJSON *hub_cmd_execute_from(const cJSON *req, int role, int origin) {
    if (!req || !cJSON_IsObject(req)) return NULL;
    if (cJSON_GetObjectItemCaseSensitive(req, "_ackAction") || cJSON_GetObjectItemCaseSensitive(req, "_keyReply")) {
        const char *a = json_str(req, "action", NULL, NULL);
        cJSON *bare = cJSON_CreateObject();
        if (!bare) return NULL;
        key_copy(bare, req, "msgId");
        key_copy(bare, req, "id");
        cJSON *r = ack(bare, a && a[0] ? a : "unknown", 0, 400, "_ackAction and _keyReply are internal fields");
        cJSON_Delete(bare);
        return r;
    }
    return execute(req, role, origin);
}

static cJSON *execute(const cJSON *req, int role, int origin) {
    const char *action = json_str(req, "action", NULL, NULL);
    if (!action) action = "";

    /* A user-role token follows the permission table of the REST equivalents; ping and the
     * state queries are always allowed */
    if (role == (int)ROLE_USER) {
        const char *rest_path = NULL;
        if (strcmp(action, "send_command") == 0 || strcmp(action, "ir_send") == 0 ||
            strcmp(action, "cancel_commands") == 0) rest_path = "/api/ir-send";
        else if (strcmp(action, "start_activity") == 0) rest_path = "/api/activity";
        else if (strcmp(action, "restart_activity") == 0) rest_path = "/api/activity-restart";
        else if (strcmp(action, "stop_activity") == 0 || strcmp(action, "power_off") == 0) rest_path = "/api/poweroff";
        else if (strcmp(action, "cancel_activity") == 0 || strcmp(action, "reset_interlock") == 0) rest_path = "/api/activity-cancel";
        else if (strcmp(action, "bt_key") == 0) rest_path = "/api/bt-key";
        else if (strcmp(action, "bt_text") == 0) rest_path = "/api/bt-text";
        else if (strcmp(action, "bt_mouse") == 0) rest_path = "/api/bt-mouse";
        else if (strcmp(action, "ir_raw") == 0) rest_path = "/api/ir-raw";
        else if (strcmp(action, "ir_capture") == 0) rest_path = "/api/ir-capture";
        else if (strcmp(action, "rf_wake") == 0) rest_path = "/api/rf/wake";
        else if (strcmp(action, "activity_key") == 0) rest_path = "/api/activity-key";
        else if (strcmp(action, "favorite") == 0) rest_path = "/api/favorite";
        else if (strcmp(action, "rf_sleep") == 0) rest_path = "/api/rf/sleep";
        else if (strcmp(action, "sync") == 0) rest_path = "/api/sync";
        else if (strcmp(action, "update_check") == 0) rest_path = "/api/update-check";
        else if (strcmp(action, "update_apply") == 0) rest_path = "/api/update-apply";
        else if (strcmp(action, "update_channel") == 0) rest_path = "/api/update-channel";
        else if (strcmp(action, "activity_help") == 0) rest_path = "/api/activity/help";
        else if (strcmp(action, "activity_help_answer") == 0) rest_path = "/api/activity/help/answer";
        else if (strcmp(action, "device_state") == 0) rest_path = "/api/device-state"; /* admin only */
        else if (strcmp(action, "device_power") == 0) rest_path = "/api/device-power";
        else if (strcmp(action, "sleep_timer") == 0) rest_path = "/api/sleep-timer";
        else if (strcmp(action, "activity_help_fix") == 0) rest_path = "/api/activity/help/fix";
        else if (strcmp(action, "activity_step_answer") == 0) rest_path = "/api/activity/step-answer";
        if (rest_path && !http_auth_is_user_role_permitted("POST", rest_path)) {
            return ack(req, action, 0, 403, "Forbidden: Admin access required");
        }
        if (strcmp(action, "get_sleep_timer") == 0 && !http_auth_is_user_role_permitted("GET", "/api/sleep-timer")) {
            return ack(req, action, 0, 403, "Forbidden: Admin access required");
        }
        if (strcmp(action, "update_status") == 0 && !http_auth_is_user_role_permitted("GET", "/api/update-status")) {
            return ack(req, action, 0, 403, "Forbidden: Admin access required");
        }
        if (strcmp(action, "activity_help_list") == 0 && !http_auth_is_user_role_permitted("GET", "/api/activity/help")) {
            return ack(req, action, 0, 403, "Forbidden: Admin access required");
        }
    }

    /* The integration's answer to an ha_command (12.4): taken only from the bridge's connection,
     * and never answered (the one action without an ack) */
    if (strcmp(action, "ha_command_result") == 0) {
        if (origin >= 0) ha_command_result(req, origin, ws_client_gen(origin));
        return NULL;
    }
    if (strcmp(action, "ping") == 0) {
        cJSON *r = reply_base(req, "pong", NULL);
        cJSON_AddStringToObject(r, "activity", orch_get_current_activity());
        cJSON_AddNumberToObject(r, "state", (int)orch_get_state());
        return r;
    }
    if (strcmp(action, "get_state") == 0) {
        cJSON *r = reply_base(req, "activity_state", NULL);
        orch_status_t os; /* one reading (orchestrator.h) */
        orch_get_status(&os);
        orch_state_t st = os.state;
        cJSON_AddStringToObject(r, "activity", os.activity);
        cJSON_AddNumberToObject(r, "state", (int)st);
        cJSON_AddStringToObject(r, "stateName", st == ORCH_STATE_STARTING ? "starting" : st == ORCH_STATE_RUNNING ? "running" :
                                                st == ORCH_STATE_STOPPING ? "stopping" : "idle");
        cJSON_AddBoolToObject(r, "busy", os.busy ? 1 : 0);
        cJSON_AddBoolToObject(r, "sending", os.sending ? 1 : 0);
        if (os.queued[0]) cJSON_AddStringToObject(r, "queued", os.queued);
        else cJSON_AddNullToObject(r, "queued");
        if (os.state == ORCH_STATE_STARTING || os.state == ORCH_STATE_STOPPING) cJSON_AddStringToObject(r, "target", os.target);
        orch_problem_json(&os.problem, r);
        return r;
    }
    if (strcmp(action, "get_snapshot") == 0) {
        const cJSON *mid = cJSON_GetObjectItemCaseSensitive(req, "msgId");
        cJSON *snap = hub_ws_snapshot_object((mid && cJSON_IsNumber(mid)) ? mid->valueint : 0);
        if (!snap) return ack(req, action, 0, 500, "snapshot failed");
        const char *id = json_str(req, "id", NULL, NULL);
        if (id && id[0]) { /* cut as reply_base() cuts it */
            char idbuf[65];
            utf8_copy(idbuf, sizeof(idbuf), id);
            cJSON_AddStringToObject(snap, "id", idbuf);
        }
        return snap;
    }
    if (strcmp(action, "device_state") == 0) {
        /* a device state report (docs/API.md 13.4): the request is the report object itself */
        cJSON *ans = NULL;
        int code = device_state_report(req, origin, &ans);
        cJSON *r = ack_all(req, action, code, ans);
        cJSON_Delete(ans);
        return r;
    }
    if (strcmp(action, "send_command") == 0 || strcmp(action, "ir_send") == 0) {
        char dev_buf[64] = {0};
        const cJSON *dev_j = cJSON_GetObjectItemCaseSensitive(req, "deviceId");
        if (!dev_j) dev_j = cJSON_GetObjectItemCaseSensitive(req, "device_id");
        if (!dev_j) dev_j = cJSON_GetObjectItemCaseSensitive(req, "device");
        if (!dev_j) dev_j = cJSON_GetObjectItemCaseSensitive(req, "dev");
        if (dev_j) {
            if (cJSON_IsString(dev_j) && dev_j->valuestring) snprintf(dev_buf, sizeof(dev_buf), "%s", dev_j->valuestring);
            else if (cJSON_IsNumber(dev_j)) snprintf(dev_buf, sizeof(dev_buf), "%ld", (long)dev_j->valuedouble);
        }
        char cmd_list[32][64];
        int cmd_count = 0;
        const cJSON *j_cmd = cJSON_GetObjectItemCaseSensitive(req, "command");
        if (!j_cmd) j_cmd = cJSON_GetObjectItemCaseSensitive(req, "commands");
        if (j_cmd) {
            if (cJSON_IsString(j_cmd) && j_cmd->valuestring && j_cmd->valuestring[0]) {
                utf8_copy(cmd_list[cmd_count++], 64, j_cmd->valuestring);
            } else if (cJSON_IsArray(j_cmd)) {
                const cJSON *item = NULL;
                cJSON_ArrayForEach(item, j_cmd) {
                    if (cmd_count >= 32) break;
                    if (cJSON_IsString(item) && item->valuestring && item->valuestring[0]) {
                        utf8_copy(cmd_list[cmd_count++], 64, item->valuestring);
                    }
                }
            }
        }
        const char *req_cmd_id = json_str(req, "commandId", NULL, NULL);
        const char *req_tr = json_str(req, "transport", NULL, NULL);
        const char *req_plug = json_str(req, "plugin", NULL, NULL);
        if (cmd_count == 0 && req_cmd_id && req_cmd_id[0]) {
            cmd_list[0][0] = '\0';
            cmd_count = 1;
        }
        if (!dev_buf[0] || cmd_count == 0) return ack(req, action, 0, 400, "deviceId and command required");
        int btn_action = btn_action_from(json_str(req, "cmdAction", "status", "action_type"));
        if (btn_action == HW_BTN_ACTION_TAP) btn_action = btn_action_from(json_str(req, "btnAction", NULL, NULL));
        const cJSON *j_rep = cJSON_GetObjectItemCaseSensitive(req, "num_repeats");
        if (!j_rep) j_rep = cJSON_GetObjectItemCaseSensitive(req, "repeat");
        if (!j_rep) j_rep = cJSON_GetObjectItemCaseSensitive(req, "repeats");
        int num_repeats = (j_rep && cJSON_IsNumber(j_rep)) ? (int)j_rep->valuedouble : 1;
        const cJSON *j_delay = cJSON_GetObjectItemCaseSensitive(req, "delay_secs");
        if (!j_delay) j_delay = cJSON_GetObjectItemCaseSensitive(req, "delay");
        double delay_secs = (j_delay && cJSON_IsNumber(j_delay)) ? j_delay->valuedouble : -1.0;
        const cJSON *j_hold = cJSON_GetObjectItemCaseSensitive(req, "hold_secs");
        if (!j_hold) j_hold = cJSON_GetObjectItemCaseSensitive(req, "hold");
        double hold_secs = (j_hold && cJSON_IsNumber(j_hold)) ? j_hold->valuedouble : 0.0;

        /* "value": the number for a plugin command (one with a range needs it), or a Home
         * Assistant slider's number or select's option (12.4); one command only. A value that is
         * not an integer is refused by the sender unless the command is a Home Assistant one. */
        const cJSON *j_val = cJSON_GetObjectItemCaseSensitive(req, "value");
        if (j_val && cJSON_IsNull(j_val)) j_val = NULL;
        int val_int = j_val && cJSON_IsNumber(j_val) && j_val->valuedouble == (double)(int)j_val->valuedouble &&
                      j_val->valueint != HW_VALUE_NONE;
        if (j_val && (cmd_count != 1 || num_repeats > 1 || hold_secs > 0.0))
            return ack(req, action, 0, 400, val_int ? "value takes a single command" : "value must be an integer");
        /* "by" (12.4): how much a Home Assistant slider changes, instead of a value; one command too */
        const cJSON *j_by = cJSON_GetObjectItemCaseSensitive(req, "by");
        if (j_by && cJSON_IsNull(j_by)) j_by = NULL;
        if (j_by && (cmd_count != 1 || num_repeats > 1 || hold_secs > 0.0))
            return ack(req, action, 0, 400, "by takes a single command");

        /* a Home Assistant command learns its origin and the broker login from the context */
        ha_send_ctx_t hctx;
        cmd_ctx_init(&hctx, req, origin);
        int is_live = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req, "live"));
        /* a hold beat of a Home Assistant command is never queued behind a running job (12.4:
         * nothing is queued that could keep stepping after the release): queued, it went out
         * later as a tap, outside ha_command_send()'s limits. It goes there now, as a hold: it
         * ticks only a held step command, one in flight, at most every 300 ms */
        int ha_hold = btn_action == HW_BTN_ACTION_REPEAT && cmd_count == 1 && num_repeats <= 1 && hold_secs <= 0.0 &&
                      hw_device_command_ha_class_ref(dev_buf, 0, req_cmd_id, cmd_list[0][0] ? cmd_list[0] : NULL, req_tr,
                                                     req_plug, NULL, 0);
        if (cmd_count == 1 && num_repeats <= 1 && hold_secs <= 0.0 && (j_val || j_by || ha_hold || !hub_mqtt_queue_busy())) {
            /* a single tap waits for the integration's result (12.4), delivered later by the main
             * loop as update_check's reply is; a press, a live tap or a caller that waits inline
             * (HUB_CMD_ORIGIN_NONE) is answered when the command is handed over. The caller's own
             * action counts: a press of a command that fires once is sent as a tap (cmd_class.h)
             * and is still answered at once (5.1) */
            deferred_t *d = NULL;
            if (!is_live && btn_action == HW_BTN_ACTION_TAP && (origin >= 0 || origin == HUB_CMD_ORIGIN_MQTT) &&
                hw_device_command_ha_class_ref(dev_buf, 0, req_cmd_id, cmd_list[0][0] ? cmd_list[0] : NULL, req_tr,
                                               req_plug, NULL, 0)) {
                /* only a Home Assistant command answers later: the reply's copy is for it */
                d = (deferred_t *)calloc(1, sizeof(*d));
                if (d) {
                    d->origin = origin;
                    d->origin_gen = origin >= 0 ? ws_client_gen(origin) : 0;
                    d->req = cJSON_Duplicate(req, 1);
                    if (!d->req) {
                        free(d);
                        d = NULL;
                    }
                }
            }
            hctx.value = j_val;
            hctx.by = j_by;
            hctx.value_not_int = j_val && !val_int;
            if (d) {
                hctx.wait = HA_WAIT_CALLBACK;
                hctx.done = ha_send_done;
                hctx.done_arg = d;
            }
            ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
            /* "live": true, a person's press (a remote view): sent like POST /api/ir-send with live */
            g_live_remote_key = is_live;
            int rc = is_live
                ? hw_device_command_send_ref(dev_buf, 0, req_cmd_id,
                                             cmd_list[0][0] ? cmd_list[0] : NULL,
                                             req_tr, req_plug,
                                             btn_action, val_int ? j_val->valueint : HW_VALUE_NONE)
                : hw_device_command_send_api_ref(dev_buf, 0, req_cmd_id,
                                                 cmd_list[0][0] ? cmd_list[0] : NULL,
                                                 req_tr, req_plug,
                                                 btn_action, val_int ? j_val->valueint : HW_VALUE_NONE);
            g_live_remote_key = 0;
            ha_ctx_pop(hprev);
            if (rc == 0 && hctx.waiting) return NULL; /* ha_send_done replies */
            if (d) {
                cJSON_Delete(d->req);
                free(d);
            }
            const char *ha_text = NULL;
            int ha_code = hw_send_result_http(rc, &ha_text);
            if (rc != 0 && ha_text) return ack(req, action, 0, ha_code, ha_text);
            /* a value a Home Assistant slider or select does not take (1.5, an unknown option),
             * also when it is not an integer: as POST /api/ir-send answers */
            if (rc == HW_ERR_VALUE_RANGE) return ack(req, action, 0, 400, "value out of range");
            /* a value that is not an integer, sent to no Home Assistant command (an unknown device
             * or command too): 400 as before 12.4, nothing went out */
            if (rc != 0 && hctx.value_not_int) return ack(req, action, 0, 400, "value must be an integer");
            if (rc == -5) return ack(req, action, 0, 404, "Device not found");
            if (rc == -6) return ack(req, action, 0, 404, "Command not found");
            if (rc == HW_ERR_VALUE_MISSING) return ack(req, action, 0, 400, "value required (the command has a range)");
            if (rc == HW_ERR_QUEUE_FULL) return ack(req, action, 0, 503, "send queue full");
            if (rc == HW_ERR_NO_CODE) return ack(req, action, 0, 409, HW_ERR_NO_CODE_TEXT);
            if (rc == HW_ERR_TRANSPORT_OFF) return ack(req, action, 0, 409, "the command's transport is not on the device's list");
            if (rc == HW_ERR_AMBIGUOUS_CMD) return ack(req, action, 0, 409, "Multiple commands match that name; specify commandId or transport");
            return (rc == 0) ? ack(req, action, 1, 200, NULL) : ack(req, action, 0, 500, "IR transmit failed");
        }
        /* queued commands carry no value: a ranged plugin command among them is refused now,
         * not acked and dropped later with a log line. A release sends no value (12.4): it is
         * never refused for one, queued or not */
        for (int ci = 0; ci < cmd_count && btn_action != HW_BTN_ACTION_RELEASE; ci++) {
            int nv = hw_device_command_needs_value_ref(dev_buf, 0, req_cmd_id, cmd_list[ci], req_tr, req_plug);
            if (nv) return ack(req, action, 0, 400, nv == 2 ? "value required" : "value required (the command has a range)");
        }
        /* the gates of a Home Assistant command (12.1, 12.4) are checked now: a queued command is
         * answered at once, so a refusal later would only be a log line */
        ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
        for (int ci = 0; ci < cmd_count; ci++) {
            int hrc = hw_device_command_ha_check_ref(dev_buf, 0, req_cmd_id, cmd_list[ci], req_tr, req_plug);
            /* a release skips the value and the bridge check (12.4): it sends nothing */
            if (btn_action == HW_BTN_ACTION_RELEASE && (hrc == HW_ERR_HA_VALUE_REQUIRED || hrc == HW_ERR_HA_NO_BRIDGE))
                hrc = 0;
            const char *ha_text = NULL;
            int ha_code = hw_send_result_http(hrc, &ha_text);
            if (hrc != 0) {
                ha_ctx_pop(hprev);
                if (hrc == -6) return ack(req, action, 0, 404, "Command not found");
                if (hrc == HW_ERR_VALUE_RANGE) return ack(req, action, 0, 400, "value out of range");
                return ack(req, action, 0, ha_code ? ha_code : 500, ha_text ? ha_text : "not sent");
            }
        }
        int waiting = hub_mqtt_queue_busy();
        int live_single = is_live && cmd_count == 1 && num_repeats <= 1 && hold_secs <= 0.0;
        /* the job keeps the origin of this context (api or mqtt) for its sends */
        int rc = hub_mqtt_queue_commands_ref(dev_buf, 0, cmd_list, cmd_count, req_cmd_id, req_tr, req_plug,
                                             num_repeats, btn_action, delay_secs, hold_secs, 0, live_single);
        ha_ctx_pop(hprev);
        if (rc == -5) return ack(req, action, 0, 404, "Device not found");
        if (rc == -6) return ack(req, action, 0, 404, "Command not found");
        if (rc == -7) return ack(req, action, 0, 409, "the command's transport is not on the device's list");
        if (rc == -8) return ack(req, action, 0, 409, "Multiple commands match that name; specify commandId or transport");
        if (rc == -2) return ack(req, action, 0, 409, "Command queue full");
        if (rc == -3) return ack(req, action, 0, 400, "Command sequence too long (more than 300 s)");
        if (rc != 0) return ack(req, action, 0, 500, "Failed to queue command sequence");
        /* behind another job, the command waits: the ack says so */
        cJSON *r = ack(req, action, 1, 200, NULL);
        if (r) cJSON_AddStringToObject(r, "state", waiting ? "queued" : "started");
        return r;
    }
    if (strcmp(action, "start_activity") == 0) {
        /* "activity" names the activity. The web UI sends it as "id" (its request id is msgId),
         * but on MQTT and in the WebSocket API "id" is the request id: "id" counts only when no
         * "activity" is given and it names a configured activity. */
        const char *target = json_str(req, "activity", NULL, NULL);
        if (!target) {
            const char *id = json_str(req, "id", NULL, NULL);
            if (activity_id_known(id)) target = id;
        }
        if (!target || !target[0]) return ack(req, action, 0, 400, "activity required");
        int rc = orch_switch_activity(target, 0, NULL, 0);
        if (rc == ORCH_ERR_UNKNOWN_ACTIVITY) return ack(req, action, 0, 404, "Activity not found");
        if (rc == ORCH_ERR_SEQUENCE) {
            char why[ORCH_SEQUENCE_WHY];
            orch_sequence_problem(target, why, sizeof(why));
            return ack(req, action, 0, 409, why);
        }
        if (rc < 0) return ack(req, action, 0, 500, "could not build the transition");
        cJSON *r = ack(req, action, 1, 200, NULL);
        if (r) cJSON_AddStringToObject(r, "state", rc == 1 ? "queued" : "starting");
        return r;
    }
    if (strcmp(action, "stop_activity") == 0 || strcmp(action, "power_off") == 0) {
        /* resendOff true: while off, the discrete power offs again (4.4, #534) */
        int rc = orch_power_off_ex(0, cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req, "resendOff")), NULL, 0);
        if (rc < 0) return ack(req, action, 0, 500, "could not build the transition");
        cJSON *r = ack(req, action, 1, 200, NULL);
        if (r) cJSON_AddStringToObject(r, "state", rc == 1 ? "queued" : "stopping");
        return r;
    }
    if (strcmp(action, "cancel_activity") == 0 || strcmp(action, "reset_interlock") == 0 ||
        strcmp(action, "cancel_commands") == 0) {
        /* cancel_activity stops the command jobs too: nothing else could stop a long one */
        if (strcmp(action, "cancel_commands") != 0) orch_cancel();
        hw_macro_cancel_all();
        bt_script_cancel(NULL);
        int dropped = hub_mqtt_queue_clear();
        cJSON *r = ack(req, action, 1, 200, NULL);
        if (r) cJSON_AddNumberToObject(r, "commandsCancelled", dropped);
        return r;
    }
    if (strcmp(action, "bt_key") == 0) {
        const char *k = json_str(req, "key", NULL, NULL);
        const char *ka = json_str(req, "keyAction", NULL, NULL);
        const char *tgt = json_str(req, "target", "bdaddr", NULL);
        if (!k || !k[0]) return ack(req, action, 0, 400, "key required");
        /* key and target become lines of the hub_btstack pipe: a line break in them ran any
         * hub_btstack command (pairing mode, disconnect) */
        if (!hub_bt_pipe_value_ok(k) || strlen(k) > 64) return ack(req, action, 0, 400, "key: a key name");
        if (tgt && tgt[0] && !hub_valid_bdaddr(tgt)) return ack(req, action, 0, 400, "target: a Bluetooth address");
        if (!ka) ka = "tap";
        char line[160];
        if (strcasecmp(k, "release_all") == 0 || strcasecmp(ka, "release_all") == 0 ||
            strcasecmp(ka, "up") == 0 || strcasecmp(ka, "release") == 0) {
            /* keyAction "release_all" (documented) used to fall through to a tap of the key */
            if (strcasecmp(k, "release_all") == 0 || strcasecmp(ka, "release_all") == 0) snprintf(line, sizeof(line), "RELEASE\n");
            else snprintf(line, sizeof(line), "KEYUP %s\n", k);
        } else if (strcasecmp(ka, "down") == 0 || strcasecmp(ka, "press") == 0) {
            snprintf(line, sizeof(line), "KEYDOWN %s\n", k);
        } else {
            snprintf(line, sizeof(line), "KEY %s\n", k);
        }
        int ok = bt_pipe_to_host(tgt, line);
        return ok ? ack(req, action, 1, 200, NULL) : ack(req, action, 0, 503, "Bluetooth stack not running");
    }
    if (strcmp(action, "bt_text") == 0) {
        const char *t = json_str(req, "text", NULL, NULL);
        const char *tgt = json_str(req, "target", "bdaddr", NULL);
        if (!t || !t[0]) return ack(req, action, 0, 400, "text required");
        if (strlen(t) > HUB_BT_TEXT_MAX) return ack(req, action, 0, 400, "text: too long");
        if (tgt && tgt[0] && !hub_valid_bdaddr(tgt)) return ack(req, action, 0, 400, "target: a Bluetooth address");
        char *line = (char *)malloc(strlen(t) + 8);
        if (!line) return ack(req, action, 0, 500, "out of memory");
        sprintf(line, "TEXT %s\n", t);
        /* one pipe line per command: a line break in the text would start another command */
        for (char *c = line + 5; *c && c[1]; c++) if (*c == '\n' || *c == '\r') *c = ' ';
        int ok = bt_pipe_to_host(tgt, line);
        free(line);
        return ok ? ack(req, action, 1, 200, NULL) : ack(req, action, 0, 503, "Bluetooth stack not running");
    }
    if (strcmp(action, "bt_mouse") == 0) {
        const cJSON *dx_j = cJSON_GetObjectItemCaseSensitive(req, "dx");
        const cJSON *dy_j = cJSON_GetObjectItemCaseSensitive(req, "dy");
        const cJSON *btn_j = cJSON_GetObjectItemCaseSensitive(req, "buttons");
        const cJSON *wh_j = cJSON_GetObjectItemCaseSensitive(req, "wheel");
        const char *act = json_str(req, "mouseAction", NULL, NULL);
        const char *bname = json_str(req, "button", NULL, NULL);
        const char *tgt = json_str(req, "target", "bdaddr", NULL);
        int dx = (dx_j && cJSON_IsNumber(dx_j)) ? dx_j->valueint : 0;
        int dy = (dy_j && cJSON_IsNumber(dy_j)) ? dy_j->valueint : 0;
        int buttons = (btn_j && cJSON_IsNumber(btn_j)) ? btn_j->valueint : 0;
        int wheel = (wh_j && cJSON_IsNumber(wh_j)) ? wh_j->valueint : 0;
        if (!act) act = "";
        if (!bname || !bname[0]) bname = "left";
        if (!hub_bt_pipe_value_ok(bname) || strlen(bname) > 16) return ack(req, action, 0, 400, "button: a button name");
        if (tgt && tgt[0] && !hub_valid_bdaddr(tgt)) return ack(req, action, 0, 400, "target: a Bluetooth address");
        char pipe_cmd[128];
        if (strcasecmp(act, "click") == 0) snprintf(pipe_cmd, sizeof(pipe_cmd), "MOUSE_CLICK %s\n", bname);
        else if (strcasecmp(act, "down") == 0) snprintf(pipe_cmd, sizeof(pipe_cmd), "MOUSE_DOWN %s\n", bname);
        else if (strcasecmp(act, "up") == 0) snprintf(pipe_cmd, sizeof(pipe_cmd), "MOUSE_UP %s\n", bname);
        else if (strcasecmp(act, "wheel") == 0) snprintf(pipe_cmd, sizeof(pipe_cmd), "MOUSE_WHEEL %d\n", wheel);
        else snprintf(pipe_cmd, sizeof(pipe_cmd), "MOUSE %d %d %d %d\n", buttons, dx, dy, wheel);
        int ok = bt_pipe_to_host(tgt, pipe_cmd);
        return ok ? ack(req, action, 1, 200, NULL) : ack(req, action, 0, 503, "Bluetooth stack not running");
    }
    if (strcmp(action, "activity_key") == 0 || strcmp(action, "favorite") == 0)
        return activity_key_run(req, action, role, origin);
    if (strcmp(action, "rf_wake") == 0 || strcmp(action, "rf_sleep") == 0) {
        const cJSON *js = cJSON_GetObjectItemCaseSensitive(req, "slot");
        int slot = (js && cJSON_IsNumber(js)) ? js->valueint : 1;
        if (slot < 1 || slot > REMOTE_SLOT_MAX) return ack(req, action, 0, 400, "slot: 1 to 6");
        char path[64];
        snprintf(path, sizeof(path), "/api/rf/%s?slot=%d", strcmp(action, "rf_wake") == 0 ? "wake" : "sleep", slot);
        int st = hub_rf_request("POST", path, "{}");
        if (st < 0) return ack(req, action, 0, 503, "hub_rf not running");
        if (st >= 200 && st < 300) return ack(req, action, 1, 200, NULL);
        return ack(req, action, 0, st, st == 409 ? "busy" : "hub_rf refused");
    }
    if (strcmp(action, "sync") == 0) {
        invalidate_device_list_cache();
        config_store_init();
        notify_rf_push_config();
        return ack(req, action, 1, 200, NULL);
    }
    if (strcmp(action, "ir_raw") == 0) {
        cJSON *body = NULL;
        int code = hub_cmd_ir_raw(req, &body);
        cJSON *r = ack(req, action, code == 200, code, NULL);
        if (body) {
            if (code == 200) {
                cJSON *c = cJSON_GetObjectItemCaseSensitive(body, "count");
                cJSON *d = cJSON_GetObjectItemCaseSensitive(body, "duration_ms");
                if (c) cJSON_AddNumberToObject(r, "count", c->valuedouble);
                if (d) cJSON_AddNumberToObject(r, "duration_ms", d->valuedouble);
            } else {
                cJSON *e = cJSON_GetObjectItemCaseSensitive(body, "error");
                cJSON_DeleteItemFromObjectCaseSensitive(r, "error");
                cJSON_AddStringToObject(r, "error", (e && cJSON_IsString(e)) ? e->valuestring : "error");
            }
            cJSON_Delete(body);
        }
        return r;
    }
    if (strcmp(action, "ir_capture") == 0) {
        cJSON *body = NULL;
        int code = hub_cmd_ir_capture(req, &body);
        cJSON *r = ack(req, action, code == 200, code, NULL);
        if (body) {
            cJSON *on = cJSON_GetObjectItemCaseSensitive(body, "ir_capture");
            cJSON_AddBoolToObject(r, "enabled", on && cJSON_IsTrue(on));
            if (code != 200) {
                cJSON *e = cJSON_GetObjectItemCaseSensitive(body, "error");
                cJSON_DeleteItemFromObjectCaseSensitive(r, "error");
                cJSON_AddStringToObject(r, "error", (e && cJSON_IsString(e)) ? e->valuestring : "error");
            }
            cJSON_Delete(body);
        }
        return r;
    }
    if (strcmp(action, "update_check") == 0) {
        if (origin == HUB_CMD_ORIGIN_NONE) return update_check_reply(req);
        pthread_mutex_lock(&g_deferred_lock);
        int busy = g_update_check_running;
        if (!busy) g_update_check_running = 1;
        pthread_mutex_unlock(&g_deferred_lock);
        if (busy) return ack(req, action, 0, 409, "an update check is already running");
        deferred_t *d = (deferred_t *)calloc(1, sizeof(*d));
        pthread_t tid;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        int started = 0;
        if (d) {
            d->origin = origin;
            d->origin_gen = origin >= 0 ? ws_client_gen(origin) : 0;
            d->req = cJSON_Duplicate(req, 1);
            started = d->req && pthread_create(&tid, &attr, update_check_thread, d) == 0;
        }
        pthread_attr_destroy(&attr);
        if (!started) {
            if (d) cJSON_Delete(d->req);
            free(d);
            pthread_mutex_lock(&g_deferred_lock);
            g_update_check_running = 0;
            pthread_mutex_unlock(&g_deferred_lock);
            return ack(req, action, 0, 500, "could not start the update check");
        }
        return NULL; /* hub_cmd_poll delivers the reply */
    }
    if (strcmp(action, "update_status") == 0) {
        /* GET /api/update-status: reads the state, runs nothing */
        cJSON *st = ota_update_status();
        cJSON *r = ack_with(req, action, st ? 200 : 500, st);
        cJSON_Delete(st);
        return r;
    }
    if (strcmp(action, "update_apply") == 0) {
        cJSON *blocked = ota_update_apply_blocked();
        if (blocked) {
            cJSON *rb = ack_with(req, action, 409, blocked);
            /* ack_with copies the reply's fields only on success: these tell this 409 apart */
            static const char *const keep[] = { "status", "busy", "sending", "queued" };
            for (size_t k = 0; rb && k < sizeof(keep) / sizeof(keep[0]); k++) {
                const cJSON *v = cJSON_GetObjectItemCaseSensitive(blocked, keep[k]);
                if (v && !cJSON_GetObjectItemCaseSensitive(rb, keep[k])) cJSON_AddItemToObject(rb, keep[k], cJSON_Duplicate(v, 1));
            }
            cJSON_Delete(blocked);
            return rb;
        }

        cJSON *rest = ota_update_apply(req);
        int code = ota_reply_code(rest, 200, 409);
        cJSON *r = ack_with(req, action, code, rest);
        cJSON_Delete(rest);
        return r;
    }
    if (strcmp(action, "update_channel") == 0) {
        /* POST /api/update-channel: the same code (admin; development channels refused while
         * authentication is off). Over MQTT the Hub's accounts do not count (the broker is
         * trusted): a broker without accounts is a LAN without accounts, so a development channel
         * also needs the Hub to log in to the broker. Back to stable or beta always works. */
        int code = 200;
        const char *mqtt_refusal = NULL;
        if (origin == HUB_CMD_ORIGIN_MQTT && !hub_mqtt_broker_has_login())
            mqtt_refusal = "A development build channel is chosen over MQTT only when the Hub logs in to the broker with a user name and "
                           "password (MQTT settings): with an open broker every device on the network could choose one";
        cJSON *rest = ota_update_channel_set_unless(req, &code, mqtt_refusal);
        cJSON *r = ack_with(req, action, code, rest);
        cJSON_Delete(rest);
        return r;
    }
    if (strcmp(action, "restart_activity") == 0) {
        /* POST /api/activity-restart (4.3b): the running activity's start sequence again, no
         * switch. Its Home Assistant steps go out as an activity's (origin activity, 12.4). */
        cJSON *rest = NULL;
        int code = activity_restart_request(req, &rest);
        cJSON *r = ack_with(req, action, code, rest);
        cJSON_Delete(rest);
        return r;
    }
    if (strcmp(action, "activity_help") == 0 || strcmp(action, "activity_help_answer") == 0) {
        cJSON *rest = NULL;
        /* Help's answer sends a power toggle with origin repair but on this route: over MQTT it
         * needs the broker login like any device command (12.1) */
        ha_send_ctx_t hctx;
        cmd_ctx_init(&hctx, req, origin);
        ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
        int code = strcmp(action, "activity_help") == 0 ? activity_help_start(req, &rest) : activity_help_answer(req, &rest);
        ha_ctx_pop(hprev);
        cJSON *r = ack_with(req, action, code, rest);
        cJSON_Delete(rest);
        return r;
    }
    if (strcmp(action, "activity_step_answer") == 0) {
        /* POST /api/activity/step-answer (4.3a) */
        cJSON *rest = NULL;
        int code = activity_step_answer(req, &rest);
        cJSON *r = ack_with(req, action, code, rest);
        cJSON_Delete(rest);
        return r;
    }
    if (strcmp(action, "activity_help_list") == 0) {
        /* GET /api/activity/help (4.11): the reply's fields on success */
        cJSON *rest = NULL;
        int code = activity_help_list(req, &rest);
        cJSON *r = ack_with(req, action, code, rest);
        cJSON_Delete(rest);
        return r;
    }
    if (strcmp(action, "activity_help_fix") == 0) {
        /* POST /api/activity/help/fix (4.11): Home Assistant steps with this route's origin and
         * refusals, as device_power's */
        cJSON *rest = NULL;
        ha_send_ctx_t hctx;
        cmd_ctx_init(&hctx, req, origin);
        ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
        int code = activity_help_fix(req, &rest);
        ha_ctx_pop(hprev);
        cJSON *r = ack_with(req, action, code, rest);
        if (r && code == 409 && rest) {
            const cJSON *b = cJSON_GetObjectItemCaseSensitive(rest, "busy");
            const cJSON *bi = cJSON_GetObjectItemCaseSensitive(rest, "busyId");
            if (cJSON_IsString(b)) cJSON_AddStringToObject(r, "busy", b->valuestring);
            if (cJSON_IsString(bi)) cJSON_AddStringToObject(r, "busyId", bi->valuestring);
        }
        cJSON_Delete(rest);
        return r;
    }
    if (strcmp(action, "device_power") == 0) {
        /* POST /api/device-power (4.4b): the reply's fields on success; on a 409 the running job
         * as well (ack_with keeps only the error of a failure) */
        cJSON *rest = NULL;
        /* the job's Home Assistant steps go out with this route's origin (WebSocket api, MQTT
         * mqtt) and are refused where a direct command from here would be: over MQTT they need
         * the broker login (12.1, 12.4) */
        ha_send_ctx_t hctx;
        cmd_ctx_init(&hctx, req, origin);
        ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
        int code = device_power_request(req, &rest);
        ha_ctx_pop(hprev);
        cJSON *r = ack_with(req, action, code, rest);
        if (r && code == 409 && rest) {
            const cJSON *b = cJSON_GetObjectItemCaseSensitive(rest, "busy");
            const cJSON *bi = cJSON_GetObjectItemCaseSensitive(rest, "busyId");
            if (cJSON_IsString(b)) cJSON_AddStringToObject(r, "busy", b->valuestring);
            if (cJSON_IsString(bi)) cJSON_AddStringToObject(r, "busyId", bi->valuestring);
        }
        cJSON_Delete(rest);
        return r;
    }
    /* The sleep timer (4.4a): get_sleep_timer is GET /api/sleep-timer, sleep_timer is its POST
     * ("minutes" 0..240, 0 cancels; optional "activity"). The ack carries the timer's state. */
    if (strcmp(action, "get_sleep_timer") == 0 || strcmp(action, "sleep_timer") == 0) {
        cJSON *st = NULL;
        int code = 200;
        if (strcmp(action, "sleep_timer") == 0) code = sleep_timer_request(req, &st);
        else st = sleep_timer_status();
        if (code == 200 && !st) return ack(req, action, 0, 500, "out of memory");
        cJSON *r = ack_with(req, action, code, st);
        cJSON_Delete(st);
        return r;
    }
    /* The Home Assistant bridge's catalog (API.md 12.2): WebSocket only, never MQTT. Applied on
     * a thread of its own; the ack comes from ha_bridge_tick() once applied. */
    if (strcmp(action, "ha_catalog") == 0 && origin >= 0) {
        int may = role == (int)ROLE_ADMIN && (ws_client_flags(origin) & WS_FLAG_ADMIN_TOKEN);
        return ha_bridge_catalog(req, origin, ws_client_gen(origin), may);
    }
    return ack(req, action[0] ? action : "unknown", 0, 400, "unknown action");
}
