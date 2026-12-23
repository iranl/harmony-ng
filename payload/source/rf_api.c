#define _GNU_SOURCE
#include "rf_api.h"
#include "rf_spi.h"
#include "rf_keymap.h"
#include "rf_ota.h"
#include "rf_sync.h"
#include "rf_pairing.h"
#include "rf_config_push.h"
#include "rf_ha.h"
#include "rf_plugin.h"
#include "atomic_file.h"
#include "hub_log.h"
#include "key_disambig.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <stdint.h>

/* One wake worker at a time: rf_send_frame_acked() waits on a single pending ACK */
static volatile int s_wake_in_progress = 0;

static void *rf_wake_worker(void *arg) {
    uint8_t slot = (uint8_t)(uintptr_t)arg;
    int woke = rf_wake_remote(slot, 15);
    if (woke)
        printf("[+] Remote in slot %d acknowledged the wake request (attempt %d)\n", slot, woke);
    else
        printf("[-] Remote in slot %d did not acknowledge the wake request\n", slot);
    s_wake_in_progress = 0;
    return NULL;
}

/* The request is method + path exactly ("GET /api/rf/pair"), followed by a query or the end of
 * the path: "GET /api/rf/pairing-state" is not "GET /api/rf/pair" */
static bool route_is(const char *buf, const char *method_path) {
    size_t n = strlen(method_path);
    return strncmp(buf, method_path, n) == 0 && (buf[n] == ' ' || buf[n] == '?');
}

/* A query parameter of the request line (not URL-decoded); 1 found, 0 not */
static int query_param(const char *buf, const char *key, char *out, size_t out_sz) {
    const char *line_end = strstr(buf, "\r\n");
    const char *sp = strchr(buf, ' ');
    if (!sp) return 0;
    const char *path_end = strchr(sp + 1, ' ');
    if (!path_end || (line_end && path_end > line_end)) return 0;
    const char *q = memchr(sp + 1, '?', (size_t)(path_end - sp - 1));
    if (!q) return 0;
    size_t klen = strlen(key);
    for (const char *p = q + 1; p < path_end;) {
        const char *amp = memchr(p, '&', (size_t)(path_end - p));
        const char *end = amp ? amp : path_end;
        if ((size_t)(end - p) > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t vlen = (size_t)(end - p) - klen - 1;
            if (vlen >= out_sz) vlen = out_sz - 1;
            memcpy(out, p + klen + 1, vlen);
            out[vlen] = '\0';
            return 1;
        }
        p = end + 1;
    }
    return 0;
}

#define REQ_SLOT_ABSENT (-2)
#define REQ_SLOT_BAD    (-1)
/* The slot of a request: from the query (slot=1 to MAX_PAIRED_REMOTES, or 0 / all for every
 * remote), else from a JSON body ("slot": 0 to MAX_PAIRED_REMOTES). The whole request used to be searched for "slot=2" and
 * "slot=1", so a slot in another form or a typing error meant "all remotes" for unpair. */
static int req_slot(const char *buf) {
    char v[16];
    if (query_param(buf, "slot", v, sizeof(v))) {
        if (v[0] >= '1' && v[0] <= '0' + MAX_PAIRED_REMOTES && v[1] == '\0') return v[0] - '0';
        if (strcmp(v, "0") == 0 || strcmp(v, "all") == 0) return 0;
        return REQ_SLOT_BAD;
    }
    const char *body = strstr(buf, "\r\n\r\n");
    if (!body || !body[4]) return REQ_SLOT_ABSENT;
    cJSON *root = cJSON_Parse(body + 4);
    if (!root) return REQ_SLOT_ABSENT;
    cJSON *js = cJSON_IsObject(root) ? cJSON_GetObjectItem(root, "slot") : NULL;
    int slot = REQ_SLOT_ABSENT;
    if (js) slot = (cJSON_IsNumber(js) && js->valuedouble >= 0 && js->valuedouble <= MAX_PAIRED_REMOTES &&
                    js->valuedouble == (double)js->valueint) ? js->valueint : REQ_SLOT_BAD;
    cJSON_Delete(root);
    return slot;
}

/* A parameter from the query, else from a JSON body (a string, a whole number, or true/false
 * as "1"/"0"), as req_slot() reads the slot; 1 found, 0 not */
static int req_param(const char *buf, const char *key, char *out, size_t out_sz) {
    if (query_param(buf, key, out, out_sz)) return 1;
    const char *body = strstr(buf, "\r\n\r\n");
    cJSON *root = (body && body[4]) ? cJSON_Parse(body + 4) : NULL;
    cJSON *j = cJSON_IsObject(root) ? cJSON_GetObjectItemCaseSensitive(root, key) : NULL;
    int found = 1;
    if (cJSON_IsString(j)) snprintf(out, out_sz, "%s", j->valuestring);
    else if (cJSON_IsBool(j)) snprintf(out, out_sz, "%s", cJSON_IsTrue(j) ? "1" : "0");
    else if (cJSON_IsNumber(j) && j->valuedouble == (double)j->valueint) snprintf(out, out_sz, "%d", j->valueint);
    else found = 0;
    cJSON_Delete(root);
    return found;
}

int rf_api_layer_post(const char *buf) {
    char ov[8] = "", nv[32] = "";
    int slot = req_slot(buf);
    int has_on = req_param(buf, "on", ov, sizeof(ov));
    int has_name = req_param(buf, "name", nv, sizeof(nv));
    if (slot < 1 || !has_on || (strcmp(ov, "0") != 0 && strcmp(ov, "1") != 0)) return 400;
    if (has_name && strlen(nv) >= sizeof(nv) - 1) return 400; /* cut: longer than any layer name */
    return rf_keymap_layer_set((uint8_t)slot, ov[0] == '1', nv) == 0 ? 0 : 400;
}

char *rf_api_layer_json(int ok) {
    cJSON *root = cJSON_CreateObject();
    if (root) cJSON_AddBoolToObject(root, "ok", ok ? 1 : 0);
    cJSON *slots = root ? cJSON_AddArrayToObject(root, "slots") : NULL;
    char *body = NULL;
    if (slots) {
        for (int ls = 1; ls <= MAX_PAIRED_REMOTES; ls++) {
            char la[32], ln[24];
            int lon = rf_keymap_layer_active((uint8_t)ls, la, sizeof(la), ln, sizeof(ln));
            cJSON *o = cJSON_CreateObject();
            if (!o) break;
            cJSON_AddItemToArray(slots, o);
            cJSON_AddNumberToObject(o, "slot", ls);
            cJSON_AddBoolToObject(o, "on", lon ? 1 : 0);
            cJSON_AddStringToObject(o, "activity", la);
            cJSON_AddStringToObject(o, "name", ln);
        }
        body = cJSON_PrintUnformatted(root);
    }
    cJSON_Delete(root);
    return body;
}

/* ---- Internal routes of hub_daemon's activity keys and favorites (docs/API.md 4.12, 4.13) ----
 * POST /api/rf/key-run {"slot", "button", "action"} or {"slot", "label"}: the key or favorite
 * looked up as the slot's remote's (rf_keymap_api_key(), rf_keymap_api_favorite()); what the
 * binding asks for is answered, not run: hub_daemon runs it. POST /api/rf/key-list {"slot",
 * "activity", "detail"} and POST /api/rf/favorite-list {"slot", "activity"}: the keys bound now
 * (with what each runs when "detail" is true), the favorites. Each
 * answers 200 with {"ok": false, "reason"} when it ran nothing. hub_daemon's /api/rf/ proxy does
 * not pass these on (http_api_remotes.c). */
static cJSON *rf_api_req_body(const char *buf) {
    const char *body = strstr(buf, "\r\n\r\n");
    cJSON *root = (body && body[4]) ? cJSON_Parse(body + 4) : NULL;
    if (root && !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        root = NULL;
    }
    return root;
}

static int rf_api_req_slot(const cJSON *req) {
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(req, "slot");
    return (cJSON_IsNumber(js) && js->valuedouble == (double)js->valueint) ? js->valueint : 0;
}

static const char *rf_api_req_str(const cJSON *req, const char *name) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(req, name);
    return cJSON_IsString(j) ? j->valuestring : NULL;
}

static cJSON *rf_api_refusal(rf_api_reason_t r) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddBoolToObject(o, "ok", 0);
    cJSON_AddStringToObject(o, "reason", rf_api_reason_str(r));
    return o;
}

cJSON *rf_api_key_run(const char *buf) {
    cJSON *req = rf_api_req_body(buf);
    int slot = req ? rf_api_req_slot(req) : 0;
    const char *label = req ? rf_api_req_str(req, "label") : NULL;
    const char *button = req ? rf_api_req_str(req, "button") : NULL;
    const char *action = req ? rf_api_req_str(req, "action") : NULL;
    rf_key_result_t res;
    rf_api_reason_t r;
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) {
        r = RF_API_INVALID_SLOT;
        memset(&res, 0, sizeof(res));
    } else if (label) {
        r = rf_keymap_api_favorite((uint8_t)slot, label, &res);
    } else {
        r = rf_keymap_api_key((uint8_t)slot, button, action ? action : "tap", &res);
    }
    cJSON_Delete(req);
    if (r != RF_API_OK) return rf_api_refusal(r);
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddBoolToObject(o, "ok", 1);
    cJSON_AddStringToObject(o, "kind", rf_key_kind_str(res.kind));
    if (res.kind == RF_KEY_COMMAND) {
        cJSON_AddStringToObject(o, "deviceId", res.dev);
        cJSON_AddStringToObject(o, "command", res.cmd);
        if (res.cmd_id[0]) cJSON_AddStringToObject(o, "commandId", res.cmd_id);
        if (res.tr[0]) cJSON_AddStringToObject(o, "transport", res.tr);
        if (res.plug[0]) cJSON_AddStringToObject(o, "plugin", res.plug);
        cJSON *v = res.value[0] ? cJSON_Parse(res.value) : NULL;
        if (v) cJSON_AddItemToObject(o, "value", v);
    } else if (res.kind == RF_KEY_ACTIVITY_START) {
        cJSON_AddStringToObject(o, "activity", res.activity);
    } else if (res.kind == RF_KEY_SLEEP_TIMER) {
        cJSON_AddNumberToObject(o, "minutes", res.sleep_minutes);
    }
    return o;
}

cJSON *rf_api_key_list(const char *buf, int favorites) {
    cJSON *req = rf_api_req_body(buf);
    int slot = req ? rf_api_req_slot(req) : 0;
    rf_api_reason_t r = RF_API_INVALID_SLOT;
    cJSON *o = NULL;
    if (slot >= 1 && slot <= MAX_PAIRED_REMOTES) {
        o = favorites ? rf_keymap_api_favorites((uint8_t)slot, rf_api_req_str(req, "activity"), &r)
                      : rf_keymap_api_keys_ex((uint8_t)slot, rf_api_req_str(req, "activity"),
                                              cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req, "detail")), &r);
    }
    cJSON_Delete(req);
    if (!o) return rf_api_refusal(r);
    cJSON_AddBoolToObject(o, "ok", 1);
    return o;
}

static void rf_api_write_json(int cli, cJSON *o) {
    char *body = o ? cJSON_PrintUnformatted(o) : NULL;
    const char *b = body ? body : "{\"ok\":false,\"error\":\"out of memory\"}";
    char hdr[160];
    int hl = snprintf(hdr, sizeof(hdr), "HTTP/1.1 %s\r\nContent-Type: application/json\r\nContent-Length: %u\r\n"
                      "Connection: close\r\n\r\n", body ? "200 OK" : "500 Internal Server Error", (unsigned)strlen(b));
    if (hl > 0 && write(cli, hdr, (size_t)hl) == hl) {
        size_t left = strlen(b);
        while (left > 0) {
            ssize_t w = write(cli, b, left);
            if (w <= 0) break;
            b += w;
            left -= (size_t)w;
        }
    }
    free(body);
}

/* Routes for which slot 0 (or none) means every remote */
static rf_api_ir_play_fn s_ir_play;

void rf_api_set_ir_play(rf_api_ir_play_fn fn) {
    s_ir_play = fn;
}

static bool route_takes_all_slots(const char *buf) {
    return route_is(buf, "GET /api/rf/pair") || route_is(buf, "POST /api/rf/pair") ||
           route_is(buf, "GET /api/rf/unpair") || route_is(buf, "POST /api/rf/unpair") ||
           route_is(buf, "GET /api/rf/sleep") || route_is(buf, "POST /api/rf/sleep") ||
           route_is(buf, "GET /api/rf/push-icon") || route_is(buf, "POST /api/rf/push-icon") ||
           route_is(buf, "POST /api/rf/ir-play") || /* 0: the remote that started the activity */
           route_is(buf, "GET /api/rf/plugin-status");
}

static void rf_api_send(int cli, int code, cJSON *o) {
    char *body = o ? cJSON_PrintUnformatted(o) : NULL;
    const char *b = body ? body : "{\"ok\":false,\"error\":\"out of memory\"}";
    if (!body) code = 500;
    const char *reason = code == 200 ? "OK" : code == 202 ? "Accepted" : code == 400 ? "Bad Request" :
                         code == 404 ? "Not Found" : code == 409 ? "Conflict" : code == 504 ? "Gateway Timeout" :
                         "Internal Server Error";
    char hdr[192];
    int hl = snprintf(hdr, sizeof(hdr), "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %u\r\n"
                      "Connection: close\r\n\r\n", code, reason, (unsigned)strlen(b));
    if (hl > 0 && write(cli, hdr, (size_t)hl) == hl) {
        size_t left = strlen(b);
        while (left > 0) {
            ssize_t w = write(cli, b, left);
            if (w <= 0) break;
            b += w;
            left -= (size_t)w;
        }
    }
    free(body);
}

static cJSON *rf_api_err(const char *status, const char *error) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", 0);
    if (status) cJSON_AddStringToObject(o, "status", status);
    cJSON_AddStringToObject(o, "error", error);
    return o;
}

/* Remote plugins (rf_plugin.c, docs/REMOTE_PLUGINS.md). hub_daemon's own routes call these on
 * loopback; its /api/rf/ proxy does not pass them on, since plugin-install takes a file path. */
static int rf_api_plugin_route(int cli, const char *buf, int qslot) {
    int slot = qslot > 0 ? qslot : 1;
    char id[32] = "", op[16] = "", arg[8] = "";
    cJSON *o = NULL;
    int code = 200;
    if (route_is(buf, "GET /api/rf/plugin-status")) {
        char body[1024];
        int n = rf_plugin_status_json(body, sizeof(body));
        o = n > 0 ? cJSON_Parse(body) : NULL;
        if (o) cJSON_AddBoolToObject(o, "ok", 1);
    } else if (route_is(buf, "POST /api/rf/plugin-install")) {
        char path[192] = "";
        query_param(buf, "path", path, sizeof(path));
        query_param(buf, "id", id, sizeof(id));
        int rc = rf_plugin_install_start(slot, path, id);
        if (rc == 0) {
            code = 202;
            o = cJSON_CreateObject();
            cJSON_AddBoolToObject(o, "ok", 1);
            cJSON_AddStringToObject(o, "status", "started");
            cJSON_AddNumberToObject(o, "slot", slot);
        } else if (rc == -1) {
            code = 409;
            o = rf_api_err("busy", "a package or IR transfer, a remote update or a config push runs");
        } else if (rc == -2) {
            code = 409;
            o = rf_api_err("unsupported", "this remote takes no plugins: Linux 6.18 remotes only, with a current remote_ui");
        } else {
            code = 400;
            o = rf_api_err("bad_path", "path: a package staged by hub_daemon");
        }
    } else if (route_is(buf, "POST /api/rf/plugin-ctrl")) {
        query_param(buf, "op", op, sizeof(op));
        query_param(buf, "id", id, sizeof(id));
        query_param(buf, "arg", arg, sizeof(arg));
        uint8_t opc = strcmp(op, "remove") == 0 ? RF_PLUGIN_OP_REMOVE : strcmp(op, "theme") == 0 ? RF_PLUGIN_OP_SET_THEME :
                      strcmp(op, "launch") == 0 ? RF_PLUGIN_OP_LAUNCH : strcmp(op, "stop") == 0 ? RF_PLUGIN_OP_STOP :
                      strcmp(op, "prompt") == 0 ? RF_PLUGIN_OP_PROMPT : 0;
        int a = atoi(arg);
        /* a theme by name may be a built-in one (classic, dark, ...): a-z 0-9 - as plugin ids */
        bool id_ok = opc == RF_PLUGIN_OP_STOP ? (!id[0] || rf_plugin_id_valid(id)) : rf_plugin_id_valid(id);
        if (!opc || !id_ok || a < 0 || a > 255) {
            code = 400;
            o = rf_api_err("bad_request", "op: remove, theme, launch, stop or prompt; id: 1..16 of a-z 0-9 -");
        } else if (rf_plugin_busy()) {
            code = 409;
            o = rf_api_err("busy", "a package transfer runs");
        } else {
            uint8_t st = 0;
            if (rf_plugin_ctrl(slot, opc, (uint8_t)a, id[0] ? id : NULL, &st) != 0) {
                code = 504;
                o = rf_api_err("no_answer", "the remote did not answer (asleep or out of range)");
            } else {
                o = cJSON_CreateObject();
                cJSON_AddBoolToObject(o, "ok", st == 0);
                cJSON_AddNumberToObject(o, "remote_error", st);
                if (st) code = 409;
            }
        }
    } else if (route_is(buf, "GET /api/rf/plugin-list")) {
        rf_plugin_entry_t *e = calloc(RF_PLUGIN_LIST_MAX, sizeof(*e));
        int n = (e && !rf_plugin_busy()) ? rf_plugin_list(slot, e, RF_PLUGIN_LIST_MAX, 3000) : -1;
        if (n < 0) {
            code = 504;
            o = rf_api_err("no_answer", "the remote did not send its plugin list");
        } else {
            o = cJSON_CreateObject();
            cJSON_AddBoolToObject(o, "ok", 1);
            cJSON_AddNumberToObject(o, "slot", slot);
            cJSON *arr = cJSON_AddArrayToObject(o, "plugins");
            for (int i = 0; i < n; i++) {
                cJSON *p = cJSON_CreateObject();
                char ver[16];
                snprintf(ver, sizeof(ver), "%u.%u.%u", e[i].ver[0], e[i].ver[1], e[i].ver[2]);
                cJSON_AddStringToObject(p, "id", e[i].id);
                cJSON_AddStringToObject(p, "type", e[i].type == RF_PLUGIN_TYPE_THEME ? "theme" : "app");
                cJSON_AddStringToObject(p, "version", ver);
                cJSON_AddBoolToObject(p, "active", (e[i].flags & RF_PLUGIN_FLAG_ACTIVE) != 0);
                if (e[i].type == RF_PLUGIN_TYPE_THEME) {
                    cJSON_AddBoolToObject(p, "day", (e[i].flags & RF_PLUGIN_FLAG_DAY) != 0);
                    cJSON_AddBoolToObject(p, "night", (e[i].flags & RF_PLUGIN_FLAG_NIGHT) != 0);
                }
                cJSON_AddItemToArray(arr, p);
            }
            rf_plugin_space_t sp;
            rf_plugin_space(slot, &sp);
            if (sp.data_free_kb || sp.tmp_free_kb) {
                cJSON *s2 = cJSON_AddObjectToObject(o, "space");
                cJSON_AddNumberToObject(s2, "data_free_kb", sp.data_free_kb);
                cJSON_AddNumberToObject(s2, "data_keep_kb", sp.data_keep_kb);
                cJSON_AddNumberToObject(s2, "tmp_free_kb", sp.tmp_free_kb);
                cJSON_AddNumberToObject(s2, "tmp_need_kb", sp.tmp_need_kb);
            }
            char app[RF_PLUGIN_ID_MAX + 1];
            int st = rf_plugin_app_state(slot, app, sizeof(app));
            if (app[0]) {
                cJSON *a2 = cJSON_AddObjectToObject(o, "app");
                cJSON_AddStringToObject(a2, "id", app);
                cJSON_AddStringToObject(a2, "state", st == RF_APP_STATE_RUNNING ? "running" : st == RF_APP_STATE_PAUSED ? "paused" :
                                                       st == RF_APP_STATE_CRASHED ? "crashed" : "stopped");
            }
        }
        free(e);
    } else if (route_is(buf, "POST /api/rf/plugin-send")) {
        /* {"plugin": id, "message": text}: a gateway answer or event for the app on the remote */
        const char *body = strstr(buf, "\r\n\r\n");
        cJSON *j = body ? cJSON_Parse(body + 4) : NULL;
        const cJSON *jp = cJSON_GetObjectItemCaseSensitive(j, "plugin");
        const cJSON *jm = cJSON_GetObjectItemCaseSensitive(j, "message");
        if (!cJSON_IsString(jp) || !rf_plugin_id_valid(jp->valuestring) || !cJSON_IsString(jm) ||
            strlen(jm->valuestring) > RF_PLUGIN_MSG_MAX) {
            code = 400;
            o = rf_api_err("bad_request", "plugin and message (at most 4 KB) required");
        } else {
            size_t il = strlen(jp->valuestring), ml = strlen(jm->valuestring);
            uint8_t *msg = malloc(il + 1 + ml);
            int rc = -1;
            if (msg) {
                memcpy(msg, jp->valuestring, il + 1);
                memcpy(msg + il + 1, jm->valuestring, ml);
                rc = rf_plugin_busy() ? -1 : rf_plugin_send_data(slot, msg, il + 1 + ml);
                free(msg);
            }
            if (rc != 0) {
                code = 504;
                o = rf_api_err("no_answer", "the remote did not take the message");
            } else {
                o = cJSON_CreateObject();
                cJSON_AddBoolToObject(o, "ok", 1);
            }
        }
        cJSON_Delete(j);
    } else {
        return 0;
    }
    rf_api_send(cli, code, o);
    cJSON_Delete(o);
    return 1;
}

/* An icon transfer takes from a second (a remote asleep) to half a minute (a 16 KB icon): it runs
 * on its own thread, so the RF API answers other requests meanwhile */
typedef struct { int slot; char type[32]; char id[32]; } icon_push_job_t;

static void *icon_push_worker(void *arg) {
    icon_push_job_t *job = arg;
    int pushed = 0, tried = 0;
    for (int s = 1; s <= MAX_PAIRED_REMOTES; s++) {
        if (job->slot != 0 && job->slot != s) continue;
        if (job->slot == 0 && !g_paired_remotes[s - 1].active) continue;
        tried++;
        if (rf_push_custom_icon(s, job->type, job->id) == 0) pushed++;
    }
    printf("[*] Icon %s pushed to %d of %d remote(s)\n", job->id, pushed, tried);
    free(job);
    return NULL;
}

/* The GET /api/rf/status object. RF_STATUS_QUERY_RADIO asks the CC2544 for the Hub address when
 * it is not known yet (API thread only); RF_STATUS_STABLE_ONLY leaves the link counters and the
 * battery voltage out, giving a string that changes only when the status changed. */
int rf_build_status_json(char *body, size_t len, unsigned flags) {
    bool is_comp[MAX_PAIRED_REMOTES];
    bool no_screen[MAX_PAIRED_REMOTES];
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        is_comp[i] = is_companion_slot((uint8_t)(i + 1));
        no_screen[i] = is_comp[i] ||
            g_paired_remotes[i].model == REMOTE_MODEL_USB_DONGLE ||
            g_paired_remotes[i].equad_id == RF_EQUAD_USB_DONGLE;
    }

    if ((flags & RF_STATUS_QUERY_RADIO) &&
        (g_hub_rf_addr[0] | g_hub_rf_addr[1] | g_hub_rf_addr[2] | g_hub_rf_addr[3]) == 0) {
        uint8_t q[7] = {0x10, 0xFF, 0x83, 0xB5, 0x03, 0x00, 0x00};
        rf_write_cmd(q, sizeof(q));
        usleep(30000);
    }

    char hub_rf_str[16] = "None";
    if (g_hub_rf_addr[0] || g_hub_rf_addr[1] || g_hub_rf_addr[2] || g_hub_rf_addr[3]) {
        snprintf(hub_rf_str, sizeof(hub_rf_str), "%02X%02X%02X%02X",
                 g_hub_rf_addr[0], g_hub_rf_addr[1], g_hub_rf_addr[2], g_hub_rf_addr[3]);
    }

    bool sync_pending = (access("/data/harmony/rf_sync_pending.flag", F_OK) == 0);
    char pending_diff[256] = "Hub configuration changed. Push settings to sync.";
    int pending_slot = rf_sync_pending_slot(pending_diff, sizeof(pending_diff));

    bool any_active = false, any_screen_active = false, any_ha_active = false;
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        if (!g_paired_remotes[i].active) continue;
        any_active = true;
        if (!no_screen[i]) any_screen_active = true;
        if (!no_screen[i] && (g_remote_versions[i].caps & RF_CAP_HA_DEVICES)) any_ha_active = true;
    }
    if (sync_pending) {
        if (pending_slot >= 1 && pending_slot <= MAX_PAIRED_REMOTES && no_screen[pending_slot - 1]) sync_pending = false;
        if (!any_screen_active) sync_pending = false;
        /* only HomeAssistant devices changed: only a remote that takes them needs the push */
        if (!any_ha_active && rf_sync_pending_ha_only()) sync_pending = false;
    }

    pthread_mutex_lock(&g_ota_lock);
    bool ota_in_prog = g_rf_ota.in_progress;
    int ota_slot = g_rf_ota.target_slot;
    int ota_status = g_rf_ota.status_code;
    uint32_t ota_sent_b = g_rf_ota.sent_bytes;
    uint32_t ota_tot_b = g_rf_ota.total_bytes;
    uint16_t ota_sent_c = g_rf_ota.sent_chunks;
    uint16_t ota_tot_c = g_rf_ota.total_chunks;
    char ota_err[sizeof(g_rf_ota.error_msg)];
    snprintf(ota_err, sizeof(ota_err), "%s", g_rf_ota.error_msg);
    char ota_img[sizeof(g_rf_ota.image)];
    snprintf(ota_img, sizeof(ota_img), "%s", g_rf_ota.image);
    pthread_mutex_unlock(&g_ota_lock);

    int blen = snprintf(body, len,
        "{\"running\":true,\"ok\":true,\"fw_version\":\"v%d.00\",\"paired\":%s,\"rf_address\":\"%s\",\"hub_rf_address\":\"%s\",\"pairing_active\":%s,"
        "\"sync_pending\":%s,\"sync_pending_slot\":%d,\"sync_pending_diff\":\"%s\",\"hub_config_version\":%d,"
        "\"ota\":{\"in_progress\":%s,\"slot\":%d,\"status\":%d,\"sent_bytes\":%u,\"total_bytes\":%u,\"sent_chunks\":%u,\"total_chunks\":%u,\"error\":\"%s\",\"image\":\"%s\"},"
        "\"slots\":[",
        g_fw_version, (g_has_paired_device || any_active) ? "true" : "false",
        hub_rf_str, hub_rf_str,
        g_pairing_mode ? "true" : "false",
        sync_pending ? "true" : "false",
        pending_slot, pending_diff, g_config_version,
        ota_in_prog ? "true" : "false", ota_slot, ota_status, ota_sent_b, ota_tot_b, ota_sent_c, ota_tot_c, ota_err, ota_img);
    if (blen < 0 || (size_t)blen >= len) return -1;

    uint32_t now_s = (uint32_t)(get_monotonic_ms() / 1000);
    int stable = (flags & RF_STATUS_STABLE_ONLY) != 0;
    int listed = 0;
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        const paired_remote_t *r = &g_paired_remotes[i];
        int slot = i + 1;
        bool has_addr = r->rf_addr[0] || r->rf_addr[1] || r->rf_addr[2] || r->rf_addr[3];
        char addr_str[16] = "None";
        if (has_addr) {
            snprintf(addr_str, sizeof(addr_str), "%02X%02X%02X%02X",
                     r->rf_addr[0], r->rf_addr[1], r->rf_addr[2], r->rf_addr[3]);
        }
        /* The product: Juniper (touchscreen) remotes by their skin id, Sprite remotes by the
         * EquadID; "unknown" until known, never a guess */
        const char *model = rf_slot_model_id((uint8_t)slot);
        const char *mname = rf_slot_model_name((uint8_t)slot);
        /* "<product> (Slot N)"; while the product is unknown the CC2544 slot name, if any */
        char name[48];
        if (strcmp(model, "unknown") == 0 && r->name[0]) {
            snprintf(name, sizeof(name), "%s (Slot %d)", r->name, slot);
        } else {
            snprintf(name, sizeof(name), "%s (Slot %d)", mname ? mname : "Harmony Remote", slot);
        }
        /* model_name: a string, null when the product is unknown; skin and equad_id: integers,
         * null when not known */
        char skin_s[8] = "null", equad_s[8] = "null", mname_s[40] = "null";
        if (mname) snprintf(mname_s, sizeof(mname_s), "\"%s\"", mname);
        if (g_remote_versions[i].skin) snprintf(skin_s, sizeof(skin_s), "%u", (unsigned)g_remote_versions[i].skin);
        if (r->equad_id) snprintf(equad_s, sizeof(equad_s), "%u", (unsigned)r->equad_id);

        bool in_sync = no_screen[i] ? true : (g_remote_versions[i].config_version == g_config_version && r->active);
        /* remote_id is present only once the remote reported it since pairing */
        char rid_json[48] = "";
        if (g_remote_versions[i].remote_id[0]) {
            snprintf(rid_json, sizeof(rid_json), ",\"remote_id\":\"%s\"", g_remote_versions[i].remote_id);
        }
        const char *ver_str = (no_screen[i] && strcmp(g_remote_versions[i].sw_version, "unknown") == 0)
                              ? "N/A" : g_remote_versions[i].sw_version;

        /* Link counters; last_seen_s is -1 before the first frame. Left out of the
         * change-detection form, like the battery voltage: they change on every frame, and the
         * key event counters on every key. */
        char link_json[320];
        const remote_link_stats_t *ls = &g_remote_link[i];
        /* Read once: a frame can come meanwhile, and be newer than now_s */
        uint32_t seen_s = __atomic_load_n(&r->last_seen_mono_s, __ATOMIC_RELAXED);
        long seen = !seen_s ? -1 : now_s > seen_s ? (long)(now_s - seen_s) : 0;
        if (stable) {
            snprintf(link_json, sizeof(link_json), "{}");
        } else {
            snprintf(link_json, sizeof(link_json),
                     "{\"frames_rx\":%u,\"acked_sent\":%u,\"acked_ok\":%u,\"retries\":%u,\"naks\":%u,"
                     "\"key_events\":%u,\"key_events_lost\":%u,\"key_lost_press\":%u,\"key_lost_release\":%u,"
                     "\"key_lost_other\":%u,\"last_seen_s\":%ld}",
                     ls->frames_rx, ls->acked_sent, ls->acked_ok, ls->retries, ls->naks,
                     ls->key_events, ls->key_events_lost, ls->key_lost_press, ls->key_lost_release,
                     ls->key_lost_other, seen);
        }
        /* battery.reported_at: Unix time of the report, null before the first one or while the
         * clock was not set; part of the stable key, so every report is a change */
        char reported_json[24] = "null";
        if (g_remote_batteries[i].reported_at > 0)
            snprintf(reported_json, sizeof(reported_json), "%lld", (long long)g_remote_batteries[i].reported_at);

        /* ota_available: the Hub's remote image is offered to this remote (rf_sync.c: newer, or
         * different when either side is a development build); ota_sent: the full version the
         * last RF update sent while the remote's three-field report matches it, else null */
        bool ota_avail = !no_screen[i] && rf_remote_ota_available((uint8_t)slot);
        /* needs_usb: older than RF_REMOTE_OTA_MIN_VERSION, updated once over USB */
        bool needs_usb = !no_screen[i] && rf_remote_needs_usb_update((uint8_t)slot);
        /* needs_kernel6: v4-time64 image and the remote does not report RF_CAP_TIME64_KERNEL */
        bool needs_kernel6 = !no_screen[i] && !rf_remote_can_run_image((uint8_t)slot);
        char sent_json[48] = "null";
        if (!no_screen[i] && strcmp(rf_state_remote_version_full(slot), g_remote_versions[i].sw_version) != 0)
            snprintf(sent_json, sizeof(sent_json), "\"%s\"", rf_state_remote_version_full(slot));
        int n = snprintf(body + blen, len - (size_t)blen,
            "%s{\"slot\":%d,\"name\":\"%s\",\"model\":\"%s\",\"model_name\":%s,\"skin\":%s,\"equad_id\":%s,"
            "\"has_screen\":%s,\"gestures\":%s,\"ir_tx\":%s,\"ir_rx\":%s,\"device_icons\":%s,\"supports_ota\":%s,\"active\":%s,\"in_sync\":%s,\"address\":\"%s\",\"rf_address\":\"%s\","
            "\"sw_version\":\"%s\"%s,\"ota_sent\":%s,\"ota_available\":%s,\"needs_usb\":%s,\"needs_kernel6\":%s,\"config_version\":%d,"
            "\"plugin_api\":%u,\"theme_api\":%u,\"libc\":%u,"
            "\"battery\":{\"percent\":%d,\"charging\":%s,\"voltage_mv\":%d,\"reported_at\":%s,\"restored\":%s},\"link\":%s}",
            listed ? "," : "", slot, name, model, mname_s, skin_s, equad_s,
            no_screen[i] ? "false" : "true",
            (!no_screen[i] && (g_remote_versions[i].caps & RF_CAP_GESTURES)) ? "true" : "false",
            /* sends and learns IR itself */
            (!no_screen[i] && (g_remote_versions[i].caps & RF_CAP_IR_TX)) ? "true" : "false",
            (!no_screen[i] && (g_remote_versions[i].caps & RF_CAP_IR_RX)) ? "true" : "false",
            (!no_screen[i] && (g_remote_versions[i].caps9 & RF_CAP9_DEVICE_ICONS)) ? "true" : "false",
            no_screen[i] ? "false" : "true",
            r->active ? "true" : "false", in_sync ? "true" : "false", addr_str, addr_str,
            ver_str, rid_json, sent_json, ota_avail ? "true" : "false", needs_usb ? "true" : "false", needs_kernel6 ? "true" : "false", no_screen[i] ? 0 : g_remote_versions[i].config_version,
            no_screen[i] ? 0u : (unsigned)g_remote_versions[i].plugin_api, no_screen[i] ? 0u : (unsigned)g_remote_versions[i].theme_api,
            no_screen[i] ? 0u : (unsigned)g_remote_versions[i].libc,
            g_remote_batteries[i].percent, g_remote_batteries[i].charging ? "true" : "false",
            stable ? 0 : g_remote_batteries[i].voltage_mv,
            reported_json, g_remote_batteries[i].restored ? "true" : "false", link_json);
        if (n < 0 || (size_t)n >= len - (size_t)blen) return -1;
        blen += n;
        listed++;
    }
    int n = snprintf(body + blen, len - (size_t)blen, "]}");
    if (n < 0 || (size_t)n >= len - (size_t)blen) return -1;
    return blen + n;
}

int rf_api_body_status(const char *buf, size_t n, size_t cap) {
    const char *hdr_end = strstr(buf, "\r\n\r\n");
    if (!hdr_end) return 0;
    const char *cl = strcasestr(buf, "Content-Length:");
    if (!cl || cl > hdr_end) return 0;
    /* A negative or non-numeric Content-Length is not a body length: answer 400 rather than
     * handling the request as if it had no body. */
    const char *num = cl + 15;
    char *end = NULL;
    errno = 0;
    long want = strtol(num, &end, 10);
    if (end == num || errno == ERANGE || want < 0) return 400;
    while (*end == ' ' || *end == '\t') end++;
    if (*end != '\r') return 400;
    size_t hdr_len = (size_t)(hdr_end + 4 - buf);
    if (want == 0 || hdr_len + (size_t)want <= n) return 0;
    return (hdr_len + (size_t)want > cap) ? 413 : 400;
}

void *api_server_worker(void *arg) {
    (void)arg;
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return NULL;

    fcntl(srv, F_SETFD, FD_CLOEXEC);

    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(RF_API_PORT);
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (bind(srv, (struct sockaddr *)&sin, sizeof(sin)) < 0) {
        close(srv);
        return NULL;
    }
    listen(srv, 4);

    while (g_running) {
        int cli = accept(srv, NULL, NULL);
        if (cli < 0) {
            if (errno == EINTR) continue;
            break;
        }
        fcntl(cli, F_SETFD, FD_CLOEXEC);

        /* hub_daemon's proxy writes the headers and the body separately, so
         * keep reading until the Content-Length body has arrived. */
        struct timeval rtv = { .tv_sec = 1, .tv_usec = 0 };
        setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
        char buf[4096];
        ssize_t n = read(cli, buf, sizeof(buf) - 1);
        while (n > 0 && (size_t)n < sizeof(buf) - 1) {
            buf[n] = '\0';
            char *hdr_end = strstr(buf, "\r\n\r\n");
            char *cl = strcasestr(buf, "Content-Length:");
            if (hdr_end && (!cl || cl > hdr_end)) break;
            if (hdr_end && (hdr_end + 4 - buf) + atol(cl + 15) <= n) break;
            ssize_t more = read(cli, buf + n, sizeof(buf) - 1 - (size_t)n);
            if (more <= 0) break;
            n += more;
        }
        /* A body that did not arrive whole (larger than buf, or the sender stopped) was handled
         * as it was, and POST /api/rf/remote-direct-buttons saved it cut */
        int body_status = 0;
        if (n > 0) {
            buf[n] = '\0';
            body_status = rf_api_body_status(buf, (size_t)n, sizeof(buf) - 1);
        }
        if (body_status) {
            const char *res = (body_status == 413)
                ? "HTTP/1.1 413 Content Too Large\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"ok\":false,\"error\":\"Request body too large\"}"
                : "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"ok\":false,\"error\":\"Request body incomplete\"}";
            write(cli, res, strlen(res));
            close(cli);
            continue;
        }
        if (n > 0) {
            buf[n] = '\0';
            int qslot = req_slot(buf);
            /* the key layer route checks its own slot, and answers a bad one with the layers' body */
            int layer_route = route_is(buf, "GET /api/rf/layer") || route_is(buf, "POST /api/rf/layer");
            if (!layer_route && (qslot == REQ_SLOT_BAD || (qslot == 0 && !route_takes_all_slots(buf)))) {
                const char *res = "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
                                  "{\"error\":\"slot: 1 to 6 (0 or all for every remote where the route allows it)\",\"ok\":false}";
                write(cli, res, strlen(res));
            } else if (route_is(buf, "GET /api/rf/pair") || route_is(buf, "POST /api/rf/pair")) {
                if (is_ota_busy()) {
                    const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"RF OTA in progress\",\"ok\":false}";
                    write(cli, res, strlen(res));
                } else if (qslot > 0 && g_paired_remotes[qslot - 1].active && rf_slot_pipe_known_empty((uint8_t)qslot)) {
                    /* active, but the CC2544's table shows its pipe empty: nothing to unpair first */
                    printf("[*] Slot %d is active with an empty pipe: released for the pairing\n", qslot);
                    rf_slot_release((uint8_t)qslot);
                    start_pairing_mode(qslot);
                    const char *res = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"pairing_started\"}";
                    write(cli, res, strlen(res));
                } else if (qslot > 0 && g_paired_remotes[qslot - 1].active) {
                    const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
                                      "{\"error\":\"The slot holds a remote: unpair it first\",\"ok\":false}";
                    write(cli, res, strlen(res));
                } else {
                    int slot = qslot > 0 ? qslot : 0;
                    start_pairing_mode(slot);
                    const char *res = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"pairing_started\"}";
                    write(cli, res, strlen(res));
                }
            } else if (route_is(buf, "POST /api/rf/ir-play")) {
                /* a command bound to "RF remote" sent from a remote's own emitter (rf_ir_push.h),
                 * hub_daemon's send path. Waits for the remote's ACK (about 1 s at most). */
                const char *b = strstr(buf, "\r\n\r\n");
                char *out = NULL;
                int st = s_ir_play ? s_ir_play(b ? b + 4 : NULL, &out) : 501;
                char hdr[160];
                const char *txt = st == 200 ? "OK" : st == 400 ? "Bad Request" : st == 404 ? "Not Found"
                                : st == 409 ? "Conflict" : st == 502 ? "Bad Gateway" : st == 504 ? "Gateway Timeout"
                                : st == 501 ? "Not Implemented" : "Internal Server Error";
                int hl = snprintf(hdr, sizeof(hdr), "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n",
                                  st, txt);
                write(cli, hdr, (size_t)hl);
                if (out) write(cli, out, strlen(out));
                free(out);
            } else if (route_is(buf, "GET /api/rf/stop-pair") || route_is(buf, "POST /api/rf/stop-pair")) {
                /* both web UIs send POST: it got the status object and the pairing went on */
                stop_pairing_mode();
                const char *res = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"pairing_stopped\"}";
                write(cli, res, strlen(res));
            } else if (route_is(buf, "GET /api/rf/unpair") || route_is(buf, "POST /api/rf/unpair")) {
                if (is_ota_busy()) {
                    const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"RF OTA in progress\",\"ok\":false}";
                    write(cli, res, strlen(res));
                } else {
                    int slot = qslot > 0 ? qslot : 0;
                    unpair_device(slot);
                    const char *res = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"unpaired\",\"ok\":true}";
                    write(cli, res, strlen(res));
                }
            } else if (route_is(buf, "POST /api/rf/restart")) {
                /* hub_daemon after a backup import with the slot table (rf_slot_map): a table
                 * changed under a running hub_rf leaves its slot state on the wrong pipes, so
                 * hub_rf starts again and reads it all, once no push, update or pairing runs */
                g_restart_requested = true;
                const char *res = "HTTP/1.1 202 Accepted\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"ok\":true,\"status\":\"restart_scheduled\"}";
                write(cli, res, strlen(res));
            } else if (route_is(buf, "GET /api/rf/pull-config") || route_is(buf, "POST /api/rf/pull-config")) {
                if (is_ota_busy()) {
                    const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"RF OTA in progress\",\"ok\":false}";
                    write(cli, res, strlen(res));
                } else {
                    int slot = qslot > 0 ? qslot : 1;
                    if (is_companion_slot((uint8_t)slot)) {
                        const char *res = "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"Companion remotes do not support config pull\",\"ok\":false}";
                        write(cli, res, strlen(res));
                    } else {
                        rf_frame_t pull_frame;
                    memset(&pull_frame, 0, sizeof(pull_frame));
                    pull_frame.report_id = 0x20;
                    pull_frame.sub_id = 0x12;
                    pull_frame.dev_slot = (uint8_t)slot;
                    pull_frame.seq = g_tx_seq++;
                    pull_frame.hdr_flag = 0x50 | (pull_frame.seq & 0x0F);
                    pull_frame.msg_type = RF_MSG_CONFIG_PULL_REQ;
                    rf_send_frame(&pull_frame);
                        char res[128];
                        int rlen = snprintf(res, sizeof(res),
                            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"pull_requested\",\"slot\":%d,\"ok\":true}", slot);
                        write(cli, res, rlen);
                    }
                }
            } else if (route_is(buf, "POST /api/rf/ha-state")) {
                /* hub_daemon: Home Assistant devices whose state changed (HARMONY_RF_PROTOCOL.md
                 * 5.3, RF_MSG_HA_STATE): {"devices": [...]} as GET /api/device-state lists them,
                 * with "all": [ids] when it starts to give every one of them */
                char *body_start = strstr(buf, "\r\n\r\n");
                cJSON *root = body_start ? cJSON_Parse(body_start + 4) : NULL;
                int changed = rf_ha_states_set(cJSON_GetObjectItemCaseSensitive(root, "devices"),
                                               cJSON_GetObjectItemCaseSensitive(root, "all"));
                cJSON_Delete(root);
                char res[160];
                int rlen = changed < 0
                    ? snprintf(res, sizeof(res), "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"devices must be a list\",\"ok\":false}")
                    : snprintf(res, sizeof(res), "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"changed\":%d,\"ok\":true}", changed);
                write(cli, res, rlen);
            } else if (route_is(buf, "POST /api/rf/ha-icons")) {
                /* hub_daemon: a Home Assistant level's custom icon came or went (5.3) */
                rf_ha_icons_changed();
                const char *res = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"ok\":true}";
                write(cli, res, strlen(res));
            } else if (route_is(buf, "POST /api/rf/ha-bridge")) {
                /* hub_daemon: the Home Assistant bridge came or went (HARMONY_RF_PROTOCOL.md 5.3) */
                char *body_start = strstr(buf, "\r\n\r\n");
                cJSON *root = body_start ? cJSON_Parse(body_start + 4) : NULL;
                const cJSON *jc = cJSON_GetObjectItemCaseSensitive(root, "connected");
                if (cJSON_IsBool(jc)) {
                    int changed = rf_ha_bridge_set(cJSON_IsTrue(jc));
                    char res[160];
                    int rlen = snprintf(res, sizeof(res),
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"changed\":%s,\"ok\":true}",
                        changed ? "true" : "false");
                    write(cli, res, rlen);
                } else {
                    const char *res = "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"connected must be true or false\",\"ok\":false}";
                    write(cli, res, strlen(res));
                }
                cJSON_Delete(root);
            } else if (route_is(buf, "GET /api/rf/sleep") || route_is(buf, "POST /api/rf/sleep")) {
                if (is_ota_busy()) {
                    const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"RF OTA in progress\",\"ok\":false}";
                    write(cli, res, strlen(res));
                } else {
                    int slot = qslot > 0 ? qslot : 0;
                    int sent_count = 0;
                    for (int s = 1; s <= MAX_PAIRED_REMOTES; s++) {
                        if (slot != 0 && slot != s) continue;
                        if (slot == 0 && !g_paired_remotes[s - 1].active) continue;
                        if (is_companion_slot((uint8_t)s)) continue;
                        rf_frame_t f;
                        memset(&f, 0, sizeof(f));
                        f.report_id = 0x20;
                        f.sub_id = 0x12;
                        f.dev_slot = (uint8_t)s;
                        f.seq = g_tx_seq++;
                        f.hdr_flag = 0x50 | (f.seq & 0x0F);
                        f.msg_type = RF_MSG_SLEEP_REQ;
                        printf("[*] API: Sending SLEEP_REQ to remote slot %d (seq=%d)\n", s, f.seq);
                        rf_send_frame_acked(&f, 500);
                        sent_count++;
                    }
                    char res[160];
                    int rlen = snprintf(res, sizeof(res),
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"sleep_dispatched\",\"slot\":%d,\"sent\":%d,\"ok\":true}",
                        slot, sent_count);
                    write(cli, res, rlen);
                }
            } else if (route_is(buf, "GET /api/rf/log-level") || route_is(buf, "POST /api/rf/log-level")) {
                /* POST applies a level until hub_rf restarts; hub_daemon saves the level (hub_log.h) */
                char lv[16];
                int bad = 0;
                if (route_is(buf, "POST /api/rf/log-level") && query_param(buf, "level", lv, sizeof(lv))) {
                    int lvl = hub_log_parse_level(lv);
                    if (lvl >= 0) {
                        g_log_level = lvl;
                        g_debug_logging = (g_log_level >= LOG_LEVEL_DEBUG);
                    } else {
                        bad = 1;
                    }
                }
                char res[160];
                int rlen = snprintf(res, sizeof(res),
                    "HTTP/1.1 %s\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"log_level\":%d,\"ok\":%s}",
                    bad ? "400 Bad Request" : "200 OK", g_log_level, bad ? "false" : "true");
                write(cli, res, rlen);
            } else if (route_is(buf, "POST /api/rf/key-run")) {
                cJSON *o = rf_api_key_run(buf);
                rf_api_write_json(cli, o);
                cJSON_Delete(o);
            } else if (route_is(buf, "POST /api/rf/key-list") || route_is(buf, "POST /api/rf/favorite-list")) {
                cJSON *o = rf_api_key_list(buf, route_is(buf, "POST /api/rf/favorite-list"));
                rf_api_write_json(cli, o);
                cJSON_Delete(o);
            } else if (route_is(buf, "POST /api/rf/now-playing")) {
                const char *hdr_end = strstr(buf, "\r\n\r\n");
                cJSON *j = (hdr_end && hdr_end[4]) ? cJSON_Parse(hdr_end + 4) : NULL;
                if (!j || !cJSON_IsObject(j)) {
                    cJSON_Delete(j);
                    const char *res = "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"ok\":false,\"error\":\"invalid json\"}";
                    write(cli, res, strlen(res));
                } else {
                    cJSON *jst = cJSON_GetObjectItem(j, "state");
                    cJSON *jdev = cJSON_GetObjectItem(j, "device_id");
                    cJSON *jtitle = cJSON_GetObjectItem(j, "title");
                    cJSON *jartist = cJSON_GetObjectItem(j, "artist");
                    cJSON *japp = cJSON_GetObjectItem(j, "app");
                    cJSON *jel = cJSON_GetObjectItem(j, "elapsed");
                    cJSON *jdur = cJSON_GetObjectItem(j, "duration");
                    cJSON *jto = cJSON_GetObjectItem(j, "time_only");
                    int st = cJSON_IsNumber(jst) ? jst->valueint : 0;
                    if (st < 0 || st > RF_NP_PAUSED) st = RF_NP_STOPPED;
                    uint32_t el = (cJSON_IsNumber(jel) && jel->valuedouble >= 0) ? (uint32_t)jel->valuedouble : 0;
                    uint32_t dur = (cJSON_IsNumber(jdur) && jdur->valuedouble >= 0) ? (uint32_t)jdur->valuedouble : 0;
                    int to = cJSON_IsBool(jto) ? cJSON_IsTrue(jto) : (cJSON_IsNumber(jto) && jto->valueint != 0);
                    rf_send_now_playing((uint8_t)st,
                                        cJSON_IsString(jdev) ? jdev->valuestring : "",
                                        cJSON_IsString(jtitle) ? jtitle->valuestring : "",
                                        cJSON_IsString(jartist) ? jartist->valuestring : "",
                                        cJSON_IsString(japp) ? japp->valuestring : "",
                                        el, dur, to);
                    cJSON_Delete(j);
                    const char *res = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"ok\":true}";
                    write(cli, res, strlen(res));
                }
            } else if (layer_route) {
                /* The key layers (rf_keymap.h): POST ?slot=N&on=0|1[&name=] turns one off, or on in
                 * the running activity (the activity's own, or the named one), without sending
                 * anything; both answer every slot's state. 400 for a POST without one slot
                 * (1 to MAX_PAIRED_REMOTES), with an "on" other than 0 or 1, or a name that is
                 * not allowed or not in the slot's map. */
                int bad = route_is(buf, "POST /api/rf/layer") && rf_api_layer_post(buf) != 0;
                char *body = rf_api_layer_json(!bad);
                /* six slots, an activity id of 31 characters with each one escaped, a name of 23 */
                char res[256 + MAX_PAIRED_REMOTES * 320];
                int rlen = snprintf(res, sizeof(res),
                    "HTTP/1.1 %s\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n%s",
                    bad ? "400 Bad Request" : "200 OK", body ? body : "{\"ok\":false,\"slots\":[]}");
                free(body);
                if (rlen >= (int)sizeof(res)) rlen = (int)sizeof(res) - 1;
                write(cli, res, rlen);
            } else if (strstr(buf, "GET /api/rf/send?hex=") == buf) {
                if (is_ota_busy()) {
                    const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"RF OTA in progress\",\"ok\":false}";
                    write(cli, res, strlen(res));
                } else {
                    char *hex = strstr(buf, "hex=") + 4;
                    char *end = strchr(hex, ' ');
                    if (end) *end = '\0';
                    uint8_t raw[64] = {0};
                    size_t raw_len = 0;
                    /* both digits checked: sscanf and strtoul also take "1g" and "-1" */
                    while (raw_len < sizeof(raw) && isxdigit((unsigned char)hex[0]) && isxdigit((unsigned char)hex[1])) {
                        char hex_byte[3] = { hex[0], hex[1], '\0' };
                        raw[raw_len++] = (uint8_t)strtoul(hex_byte, NULL, 16);
                        hex += 2;
                    }
                    if (raw_len > 0) {
                        printf("[*] API RF TX (%zu bytes): ", raw_len);
                        for (size_t i = 0; i < raw_len; i++) printf("%02X ", raw[i]);
                        printf("\n");
                        rf_write_cmd(raw, raw_len);
                    }
                    const char *res = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"sent\"}";
                    write(cli, res, strlen(res));
                }
            } else if (route_is(buf, "GET /api/rf/push-icon") || route_is(buf, "POST /api/rf/push-icon")) {
                if (is_ota_busy()) {
                    const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"RF OTA in progress\",\"ok\":false}";
                    write(cli, res, strlen(res));
                } else {
                    char id_str[32] = {0}, type_str[32] = "activity";
                    /* from the query only (an "id=" in a header or in another parameter's value
                     * was taken too) */
                    query_param(buf, "id", id_str, sizeof(id_str));
                    query_param(buf, "type", type_str, sizeof(type_str));
                    if (!rf_icon_id_valid(id_str) || !rf_icon_id_valid(type_str)) {
                        const char *res = "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
                                          "{\"error\":\"id and type: only A-Z a-z 0-9 _ -, 1..19 characters\",\"ok\":false}";
                        write(cli, res, strlen(res));
                    } else {
                        int slot = qslot > 0 ? qslot : 0;
                        icon_push_job_t *job = calloc(1, sizeof(*job));
                        int started = 0;
                        if (job) {
                            job->slot = slot;
                            snprintf(job->type, sizeof(job->type), "%s", type_str);
                            snprintf(job->id, sizeof(job->id), "%s", id_str);
                            pthread_t ith;
                            if (rf_create_thread(&ith, 128 * 1024, icon_push_worker, job) == 0) {
                                pthread_detach(ith);
                                started = 1;
                            } else {
                                free(job);
                            }
                        }
                        char res[192];
                        int rlen = started
                            ? snprintf(res, sizeof(res),
                                "HTTP/1.1 202 Accepted\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"icon_push_started\",\"id\":\"%s\",\"slot\":%d,\"ok\":true}",
                                id_str, slot)
                            : snprintf(res, sizeof(res),
                                "HTTP/1.1 500 Internal Server Error\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"icon push not started\",\"ok\":false}");
                        write(cli, res, rlen);
                    }
                }
            } else if (route_is(buf, "GET /api/rf/push-config") || route_is(buf, "POST /api/rf/push-config")) {
                if (is_ota_busy()) {
                    const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"RF OTA in progress\",\"ok\":false}";
                    write(cli, res, strlen(res));
                } else {
                    rf_sync_cache_invalidate();
                    rf_keymap_invalidate_devices_cache();
                    rf_keymap_invalidate_activities_cache();
                    for (uint8_t s = 1; s <= MAX_PAIRED_REMOTES; s++) rf_keymap_invalidate_map(s);
                    rf_config_version_bump();
                    pthread_t push_th;
                    int push_ok = (rf_create_thread(&push_th, 128 * 1024, config_push_worker, NULL) == 0);
                    if (push_ok) pthread_detach(push_th);
                    for (uint8_t s = 1; s <= MAX_PAIRED_REMOTES; s++) {
                        if (g_paired_remotes[s - 1].active && !is_companion_slot(s)) rf_notify_update_available(s);
                    }
                    const char *res = push_ok
                        ? "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"push_started\"}"
                        : "HTTP/1.1 500 Internal Server Error\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"config push not started\",\"ok\":false}";
                    write(cli, res, strlen(res));
                }
            } else if (route_is(buf, "GET /api/rf/sync")) {
                if (is_ota_busy()) {
                    const char *res = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"ota_in_progress\",\"ok\":true}";
                    write(cli, res, strlen(res));
                } else {
                    rf_sync_cache_invalidate();
                    char cur[32] = "-1";
                    get_current_activity(cur, sizeof(cur));
                    /* Mid-switch this would end the remotes' switch screen: the end notice follows */
                    if (!is_activity_transitioning()) rf_send_hub_activity_sync(cur);
                    const char *res = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"synced\"}";
                    write(cli, res, strlen(res));
                }
            } else if (route_is(buf, "GET /api/rf/remote-config")) {
                int slot = qslot > 0 ? qslot : 1;
                char res_body[4096] = {0};
                if (is_companion_slot((uint8_t)slot)) {
                    snprintf(res_body, sizeof(res_body),
                        "{\"slot\":%d,\"model\":\"companion\",\"has_screen\":false,\"supports_ota\":false,\"in_sync\":true}",
                        slot);
                } else {
                    char path[64];
                    snprintf(path, sizeof(path), "/data/harmony/remote_slot%d_config.json", slot);
                    FILE *f = fopen(path, "r");
                    if (f) {
                        size_t rn = fread(res_body, 1, sizeof(res_body) - 1, f);
                        res_body[rn] = '\0';
                        fclose(f);
                    } else {
                        snprintf(res_body, sizeof(res_body),
                            "{\"slot\":%d,\"brightness\":2,\"timeout\":10,\"touchEnabled\":true,\"touch\":1,\"capButtonsEnabled\":true,\"cap_buttons\":1,\"gyroEnabled\":true,\"gyro\":1,\"btnBacklight\":2,\"btn_backlight\":2,\"nightStart\":22,\"night_start\":22,\"nightEnd\":7,\"night_end\":7,\"navToggleKey\":139,\"nav_key\":139,\"navToggleMode\":1,\"nav_mode\":1,\"usbEth\":false,\"usbeth\":0,\"confirmActivity\":true,\"confirm_act\":1,\"touchSensitivity\":2,\"touch_sensitivity\":2,\"remoteMode\":0,\"remote_mode\":0,\"noScreen\":false,\"no_screen\":0,\"debugLogging\":false,\"debug_logging\":0,\"powerDebug\":false,\"power_debug\":0,\"language\":\"en\",\"language_id\":0,\"fontSize\":\"normal\",\"font_size\":0,\"numpadEnabled\":true}",
                            slot);
                    }
                    /* navKeysActive: the slot's map has navigation keys (navKeys), so the remote's
                     * home layout is the list */
                    cJSON *cj = cJSON_Parse(res_body);
                    if (cJSON_IsObject(cj)) {
                        cJSON_DeleteItemFromObjectCaseSensitive(cj, "navKeysActive");
                        cJSON_AddBoolToObject(cj, "navKeysActive", rf_remote_nav_mode(slot) != RF_NAV_KEYS_NONE);
                        char *out = cJSON_PrintUnformatted(cj);
                        if (out && strlen(out) < sizeof(res_body)) snprintf(res_body, sizeof(res_body), "%s", out);
                        free(out);
                    }
                    cJSON_Delete(cj);
                }
                char header[256];
                int hlen = snprintf(header, sizeof(header),
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", (int)strlen(res_body));
                write(cli, header, hlen);
                write(cli, res_body, strlen(res_body));
            } else if (route_is(buf, "POST /api/rf/remote-config")) {
                if (is_ota_busy()) {
                    const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"RF OTA in progress\",\"ok\":false}";
                    write(cli, res, strlen(res));
                } else {
                    int slot = qslot > 0 ? qslot : 1;
                    if (is_companion_slot((uint8_t)slot)) {
                        const char *res = "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"Companion remotes do not have screen or motion configuration\",\"ok\":false}";
                        write(cli, res, strlen(res));
                    } else {
                        int cfg_save_failed = 0;
                        char *body_start = strstr(buf, "\r\n\r\n");
                    if (body_start) {
                        body_start += 4;
                        cJSON *root = cJSON_Parse(body_start);
                        if (root) {
                            cJSON *jslot = cJSON_GetObjectItem(root, "slot");
                            if (jslot && cJSON_IsNumber(jslot) && (jslot->valueint >= 1 && jslot->valueint <= MAX_PAIRED_REMOTES)) {
                                slot = jslot->valueint;
                            }
                            cJSON *jb = cJSON_GetObjectItem(root, "brightness");
                            cJSON *jt = cJSON_GetObjectItem(root, "timeout");
                            cJSON *jtouch = cJSON_GetObjectItem(root, "touchEnabled");
                            if (!jtouch) jtouch = cJSON_GetObjectItem(root, "touch");
                            cJSON *jgyro = cJSON_GetObjectItem(root, "gyroEnabled");
                            if (!jgyro) jgyro = cJSON_GetObjectItem(root, "gyro");
                            cJSON *jnk = cJSON_GetObjectItem(root, "navToggleKey");
                            if (!jnk) jnk = cJSON_GetObjectItem(root, "nav_key");
                            cJSON *jnm = cJSON_GetObjectItem(root, "navToggleMode");
                            if (!jnm) jnm = cJSON_GetObjectItem(root, "nav_mode");
                            cJSON *jca = cJSON_GetObjectItem(root, "confirmActivity");
                            if (!jca) jca = cJSON_GetObjectItem(root, "confirm_act");
                            cJSON *jts = cJSON_GetObjectItem(root, "touchSensitivity");
                            if (!jts) jts = cJSON_GetObjectItem(root, "touch_sensitivity");
                            cJSON *jrm = cJSON_GetObjectItem(root, "remoteMode");
                            if (!jrm) jrm = cJSON_GetObjectItem(root, "remote_mode");
                            cJSON *jbb = cJSON_GetObjectItem(root, "btnBacklight");
                            if (!jbb) jbb = cJSON_GetObjectItem(root, "btn_backlight");
                            cJSON *jns = cJSON_GetObjectItem(root, "nightStart");
                            if (!jns) jns = cJSON_GetObjectItem(root, "night_start");
                            cJSON *jne = cJSON_GetObjectItem(root, "nightEnd");
                            if (!jne) jne = cJSON_GetObjectItem(root, "night_end");
                            cJSON *jue = cJSON_GetObjectItem(root, "usbEth");
                            if (!jue) jue = cJSON_GetObjectItem(root, "usbeth");
                            cJSON *jpd = cJSON_GetObjectItem(root, "debugLogging");
                            if (!jpd) jpd = cJSON_GetObjectItem(root, "debug_logging");
                            if (!jpd) jpd = cJSON_GetObjectItem(root, "powerDebug");
                            if (!jpd) jpd = cJSON_GetObjectItem(root, "power_debug");
                            cJSON *jnscreen = cJSON_GetObjectItem(root, "noScreen");
                            if (!jnscreen) jnscreen = cJSON_GetObjectItem(root, "no_screen");
                            cJSON *jcap = cJSON_GetObjectItem(root, "capButtonsEnabled");
                            if (!jcap) jcap = cJSON_GetObjectItem(root, "cap_buttons");
                            cJSON *jlang = cJSON_GetObjectItem(root, "language");
                            if (!jlang) jlang = cJSON_GetObjectItem(root, "language_id");
                            cJSON *jtheme = cJSON_GetObjectItem(root, "theme");
                            int theme = cJSON_IsString(jtheme) ? rf_theme_id(jtheme->valuestring) : 0;
                            cJSON *jlayout = cJSON_GetObjectItem(root, "layout");
                            int layout = cJSON_IsString(jlayout) ? rf_layout_id(jlayout->valuestring) : 0;
                            /* The old Physical Button Nav switch, from an older client: turned on, it gives
                             * every activity its keys when the map has no navigation keys yet. It is not
                             * stored: the navigation keys are the map's (navKeys) */
                            cJSON *jpn = cJSON_GetObjectItem(root, "physicalNavEnabled");
                            if (!jpn) jpn = cJSON_GetObjectItem(root, "physical_nav");
                            if (!jpn) jpn = cJSON_GetObjectItem(root, "screen_nav_mode");
                            int legacy_rc = 0;
                            if (jpn && (cJSON_IsTrue(jpn) || (cJSON_IsNumber(jpn) && jpn->valueint != 0)))
                                legacy_rc = rf_nav_keys_apply_legacy(slot);
                            if (legacy_rc > 0) rf_config_version_bump();
                            int physical_nav = rf_remote_nav_mode(slot);
                            if (physical_nav) layout = rf_layout_id("list");
                            cJSON *jfs = cJSON_GetObjectItem(root, "fontSize");
                            if (!jfs) jfs = cJSON_GetObjectItem(root, "font_size");
                            int font_size = RF_FONT_NORMAL;
                            if (jfs) {
                                if (cJSON_IsNumber(jfs)) {
                                    font_size = jfs->valueint;
                                } else if (cJSON_IsString(jfs)) {
                                    if (strcasecmp(jfs->valuestring, "large") == 0) font_size = RF_FONT_LARGE;
                                    else if (strcasecmp(jfs->valuestring, "xlarge") == 0 || strcasecmp(jfs->valuestring, "extra-large") == 0) font_size = RF_FONT_XLARGE;
                                }
                            }
                            if (font_size < RF_FONT_NORMAL || font_size > RF_FONT_XLARGE) font_size = RF_FONT_NORMAL;
                            const char *font_str = (font_size == RF_FONT_LARGE) ? "large" : (font_size == RF_FONT_XLARGE ? "xlarge" : "normal");
                            cJSON *jnp = cJSON_GetObjectItem(root, "numpadEnabled");
                            int numpad_enabled = (jnp && (cJSON_IsFalse(jnp) || (cJSON_IsNumber(jnp) && jnp->valueint == 0))) ? 0 : 1;
                            cJSON *jka = cJSON_GetObjectItem(root, "keyAckEnabled");
                            if (!jka) jka = cJSON_GetObjectItem(root, "key_ack_enabled");
                            int key_ack = (jka && (cJSON_IsTrue(jka) || (cJSON_IsNumber(jka) && jka->valueint != 0))) ? 1 : 0;
                            if (slot >= 1 && slot <= MAX_PAIRED_REMOTES) g_slot_key_ack[slot - 1] = key_ack;
                            cJSON *jlpm = cJSON_GetObjectItem(root, "longPressMs");
                            cJSON *jdpm = cJSON_GetObjectItem(root, "doublePressMs");
                            uint32_t long_press_ms = (jlpm && cJSON_IsNumber(jlpm)) ? kd_clamp_long_ms(jlpm->valueint) : KD_DEFAULT_LONG_MS;
                            uint32_t double_press_ms = (jdpm && cJSON_IsNumber(jdpm)) ? kd_clamp_double_ms(jdpm->valueint) : KD_DEFAULT_DOUBLE_MS;

                            int bright = jb ? jb->valueint : 2;
                            int timeout = jt ? rf_clamp_screen_timeout(jt->valueint) : 10;
                            int touch = (jtouch && (cJSON_IsTrue(jtouch) || (cJSON_IsNumber(jtouch) && jtouch->valueint != 0))) ? 1 : 0;
                            int gyro = (jgyro && (cJSON_IsTrue(jgyro) || (cJSON_IsNumber(jgyro) && jgyro->valueint != 0))) ? 1 : (jgyro ? 0 : 1);
                            int nav_key = jnk ? jnk->valueint : 139;
                            int nav_mode = jnm ? jnm->valueint : 1;
                            int confirm_act = (jca && (cJSON_IsTrue(jca) || (cJSON_IsNumber(jca) && jca->valueint != 0))) ? 1 : 0;
                            int touch_sens = (jts && jts->valueint >= 1 && jts->valueint <= 3) ? jts->valueint : 2;
                            int remote_mode = 0;
                            int btn_backlight = (jbb && jbb->valueint >= 0 && jbb->valueint <= 2) ? jbb->valueint : 2;
                            int night_start = (jns && jns->valueint >= 0 && jns->valueint <= 23) ? jns->valueint : 22;
                            int night_end = (jne && jne->valueint >= 0 && jne->valueint <= 23) ? jne->valueint : 7;
                            int usbeth = (jue && (cJSON_IsTrue(jue) || (cJSON_IsNumber(jue) && jue->valueint != 0))) ? 1 : 0;
                            int power_debug = (jpd && (cJSON_IsTrue(jpd) || (cJSON_IsNumber(jpd) && jpd->valueint != 0))) ? 1 : 0;
                            int no_screen = (jnscreen && (cJSON_IsTrue(jnscreen) || (cJSON_IsNumber(jnscreen) && jnscreen->valueint != 0))) ? 1 : 0;
                            int cap_buttons = (jcap && (cJSON_IsFalse(jcap) || (cJSON_IsNumber(jcap) && jcap->valueint == 0))) ? 0 : 1;
                            int lang_id = 0;
                            const char *lang_str = "en";
                            if (jlang) {
                                if (cJSON_IsNumber(jlang)) {
                                    lang_id = jlang->valueint;
                                } else if (cJSON_IsString(jlang)) {
                                    if (strcmp(jlang->valuestring, "de") == 0) lang_id = 1;
                                    else if (strcmp(jlang->valuestring, "fr") == 0) lang_id = 2;
                                    else if (strcmp(jlang->valuestring, "nl") == 0) lang_id = 3;
                                    else if (strcmp(jlang->valuestring, "es") == 0) lang_id = 4;
                                    else if (strcmp(jlang->valuestring, "it") == 0) lang_id = 5;
                                    else if (strcmp(jlang->valuestring, "he") == 0) lang_id = 6;
                                    else lang_id = 0;
                                }
                            }
                            if (lang_id < 0 || lang_id > 6) lang_id = 0;
                            if (lang_id == 1) lang_str = "de";
                            else if (lang_id == 2) lang_str = "fr";
                            else if (lang_id == 3) lang_str = "nl";
                            else if (lang_id == 4) lang_str = "es";
                            else if (lang_id == 5) lang_str = "it";
                            else if (lang_id == 6) lang_str = "he";

                            /* Create normalized JSON root saving all fields */
                            cJSON *norm = cJSON_CreateObject();
                            cJSON_AddNumberToObject(norm, "slot", slot);
                            cJSON_AddNumberToObject(norm, "brightness", bright);
                            cJSON_AddNumberToObject(norm, "timeout", timeout);
                            cJSON_AddBoolToObject(norm, "touchEnabled", touch != 0);
                            cJSON_AddNumberToObject(norm, "touch", touch);
                            cJSON_AddBoolToObject(norm, "capButtonsEnabled", cap_buttons != 0);
                            cJSON_AddNumberToObject(norm, "cap_buttons", cap_buttons);
                            cJSON_AddBoolToObject(norm, "gyroEnabled", gyro != 0);
                            cJSON_AddNumberToObject(norm, "gyro", gyro);
                            cJSON_AddNumberToObject(norm, "navToggleKey", nav_key);
                            cJSON_AddNumberToObject(norm, "nav_key", nav_key);
                            cJSON_AddNumberToObject(norm, "navToggleMode", nav_mode);
                            cJSON_AddNumberToObject(norm, "nav_mode", nav_mode);
                            cJSON_AddBoolToObject(norm, "confirmActivity", confirm_act != 0);
                            cJSON_AddNumberToObject(norm, "confirm_act", confirm_act);
                            cJSON_AddNumberToObject(norm, "touchSensitivity", touch_sens);
                            cJSON_AddNumberToObject(norm, "touch_sensitivity", touch_sens);
                            cJSON_AddNumberToObject(norm, "remoteMode", remote_mode);
                            cJSON_AddNumberToObject(norm, "remote_mode", remote_mode);
                            cJSON_AddNumberToObject(norm, "btnBacklight", btn_backlight);
                            cJSON_AddNumberToObject(norm, "btn_backlight", btn_backlight);
                            cJSON_AddNumberToObject(norm, "nightStart", night_start);
                            cJSON_AddNumberToObject(norm, "night_start", night_start);
                            cJSON_AddNumberToObject(norm, "nightEnd", night_end);
                            cJSON_AddNumberToObject(norm, "night_end", night_end);
                            cJSON_AddBoolToObject(norm, "usbEth", usbeth != 0);
                            cJSON_AddNumberToObject(norm, "usbeth", usbeth);
                            cJSON_AddBoolToObject(norm, "debugLogging", power_debug != 0);
                            cJSON_AddNumberToObject(norm, "debug_logging", power_debug);
                            cJSON_AddBoolToObject(norm, "powerDebug", power_debug != 0);
                            cJSON_AddNumberToObject(norm, "power_debug", power_debug);
                            cJSON_AddBoolToObject(norm, "noScreen", no_screen != 0);
                            cJSON_AddNumberToObject(norm, "no_screen", no_screen);
                            cJSON_AddStringToObject(norm, "language", lang_str);
                            cJSON_AddNumberToObject(norm, "language_id", lang_id);
                            if (theme) cJSON_AddStringToObject(norm, "theme", rf_theme_name((uint8_t)theme));
                            if (layout) cJSON_AddStringToObject(norm, "layout", rf_layout_name((uint8_t)layout));
                            cJSON_AddStringToObject(norm, "fontSize", font_str);
                            cJSON_AddNumberToObject(norm, "font_size", font_size);
                            cJSON_AddBoolToObject(norm, "numpadEnabled", numpad_enabled != 0);
                            cJSON_AddBoolToObject(norm, "keyAckEnabled", key_ack != 0);
                            cJSON_AddNumberToObject(norm, "longPressMs", (double)long_press_ms);
                            cJSON_AddNumberToObject(norm, "doublePressMs", (double)double_press_ms);
                            /* the old switch stays stored while its keys are not in the map: one the
                             * start's migration kept, or one posted now whose map could not be saved */
                            if (legacy_rc < 0) cJSON_AddBoolToObject(norm, "physicalNavEnabled", 1);
                            /* a request that names the switch decided it: false turns a kept one off */
                            if (!jpn) rf_nav_keep_legacy_switch(slot, norm);

                            char path[64];
                            snprintf(path, sizeof(path), "/data/harmony/remote_slot%d_config.json", slot);

                            /* Read existing config to compute diff for pending push banner if push fails */
                            char old_cfg[4096] = {0};
                            FILE *cur_f = fopen(path, "r");
                            if (cur_f) {
                                size_t cr = fread(old_cfg, 1, sizeof(old_cfg) - 1, cur_f);
                                old_cfg[cr] = '\0';
                                fclose(cur_f);
                            }

                            char *norm_str = cJSON_Print(norm);
                            if (norm_str) {
                                if (strcmp(old_cfg, norm_str) != 0 && atomic_file_write_str(path, norm_str) != 0) {
                                    fprintf(stderr, "[-] Could not save %s (flash full?)\n", path);
                                    cfg_save_failed = 1;
                                }
                                free(norm_str);
                            }

                            int push_res = rf_send_settings_push_slot_ex((uint8_t)slot, bright, timeout, touch, gyro, nav_key, nav_mode,
                                                       confirm_act, touch_sens, remote_mode,
                                                       btn_backlight, night_start, night_end, usbeth, no_screen,
                                                       cap_buttons, power_debug, lang_id, theme, layout, physical_nav,
                                                       font_size, numpad_enabled);
                            if (push_res == 0) {
                                /* Successfully pushed and ACKed by remote: clear pending flag if it was for this slot */
                                int cur_pending_slot = -1;
                                FILE *pdf = fopen("/data/harmony/rf_sync_pending_details.json", "r");
                                if (pdf) {
                                    char dline[512] = {0};
                                    if (fread(dline, 1, sizeof(dline) - 1, pdf) > 0) {
                                        cJSON *pj = cJSON_Parse(dline);
                                        if (pj) {
                                            cJSON *ps = cJSON_GetObjectItem(pj, "slot");
                                            if (ps) cur_pending_slot = ps->valueint;
                                            cJSON_Delete(pj);
                                        }
                                    }
                                    fclose(pdf);
                                }
                                if (cur_pending_slot == slot || cur_pending_slot == -1) {
                                    unlink("/data/harmony/rf_sync_pending.flag");
                                    unlink("/data/harmony/rf_sync_pending_details.json");
                                }
                            } else {
                                /* Remote did not ACK (asleep or offline): record diff so banner notifies user */
                                record_config_diff(slot, old_cfg, norm);
                            }
                            cJSON_Delete(norm);
                            cJSON_Delete(root);
                        }
                    }
                    const char *res = cfg_save_failed
                        ? "HTTP/1.1 500 Internal Server Error\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"Settings sent to the remote but not saved on the Hub (flash full?)\",\"ok\":false}"
                        : "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"saved_and_pushed\",\"ok\":true}";
                    write(cli, res, strlen(res));
                    }
                }
            } else if (route_is(buf, "GET /api/rf/remote-direct-buttons")) {
                int slot = qslot > 0 ? qslot : 1;
                char path[64];
                snprintf(path, sizeof(path), "/data/harmony/remote_slot%d_direct_buttons.json", slot);
                char res_body[4096] = {0};
                FILE *f = fopen(path, "r");
                if (f) {
                    size_t rn = fread(res_body, 1, sizeof(res_body) - 1, f);
                    res_body[rn] = '\0';
                    fclose(f);
                } else {
                    snprintf(res_body, sizeof(res_body), "{\"page1\":[],\"page2\":[],\"buttons\":{}}");
                }
                char header[256];
                int hlen = snprintf(header, sizeof(header),
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", (int)strlen(res_body));
                write(cli, header, hlen);
                write(cli, res_body, strlen(res_body));
            } else if (route_is(buf, "POST /api/rf/remote-direct-buttons")) {
                if (is_ota_busy()) {
                    const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"RF OTA in progress\",\"ok\":false}";
                    write(cli, res, strlen(res));
                } else {
                    int slot = qslot > 0 ? qslot : 1;
                    int saved = 1;
                    char *body_start = strstr(buf, "\r\n\r\n");
                    if (body_start) {
                        body_start += 4;
                        char path[64];
                        snprintf(path, sizeof(path), "/data/harmony/remote_slot%d_direct_buttons.json", slot);
                        if (atomic_file_write_str(path, body_start) != 0) {
                            fprintf(stderr, "[-] Could not save %s (flash full?)\n", path);
                            saved = 0;
                        } else if (is_slot_direct_mode(slot)) {
                            pthread_t push_th;
                            if (rf_create_thread(&push_th, 128 * 1024, config_push_worker, NULL) == 0) pthread_detach(push_th);
                        }
                    }
                    const char *res = saved
                        ? "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"saved\",\"ok\":true}"
                        : "HTTP/1.1 500 Internal Server Error\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"Could not save the direct buttons (flash full?)\",\"ok\":false}";
                    write(cli, res, strlen(res));
                }
            } else if (route_is(buf, "GET /api/rf/ota-status")) {
                pthread_mutex_lock(&g_ota_lock);
                char res_body[512];
                snprintf(res_body, sizeof(res_body),
                    "{\"in_progress\":%s,\"slot\":%d,\"status\":%d,\"sent_bytes\":%u,\"total_bytes\":%u,\"sent_chunks\":%u,\"total_chunks\":%u,\"error\":\"%s\",\"image\":\"%s\"}",
                    g_rf_ota.in_progress ? "true" : "false",
                    g_rf_ota.target_slot,
                    g_rf_ota.status_code,
                    g_rf_ota.sent_bytes,
                    g_rf_ota.total_bytes,
                    g_rf_ota.sent_chunks,
                    g_rf_ota.total_chunks,
                    g_rf_ota.error_msg,
                    g_rf_ota.image);
                pthread_mutex_unlock(&g_ota_lock);
                char header[256];
                int hlen = snprintf(header, sizeof(header),
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", (int)strlen(res_body));
                write(cli, header, hlen);
                write(cli, res_body, strlen(res_body));
            } else if (rf_api_plugin_route(cli, buf, qslot)) {
                /* answered */
            } else if (route_is(buf, "POST /api/rf/wake")) {
                /* Turn a remote's screen on; tries for about 10 s in the background */
                int slot = qslot > 0 ? qslot : 1;
                char res[192];
                int rlen;
                if (is_ota_busy()) {
                    /* the OTA start wakes the remote itself; a wake now would take the OTA's ACKs */
                    rlen = snprintf(res, sizeof(res),
                        "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"RF OTA in progress\",\"slot\":%d,\"ok\":false}", slot);
                } else if (is_companion_slot((uint8_t)slot)) {
                    rlen = snprintf(res, sizeof(res),
                        "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"error\":\"Companion remote has no screen\",\"slot\":%d,\"ok\":false}", slot);
                } else if (s_wake_in_progress) {
                    rlen = snprintf(res, sizeof(res),
                        "HTTP/1.1 202 Accepted\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"already_waking\",\"slot\":%d,\"ok\":true}", slot);
                } else {
                    s_wake_in_progress = 1;
                    pthread_t wth;
                    int ok = (rf_create_thread(&wth, 64 * 1024, rf_wake_worker, (void *)(uintptr_t)slot) == 0);
                    if (ok) pthread_detach(wth);
                    else s_wake_in_progress = 0;
                    rlen = snprintf(res, sizeof(res),
                        "HTTP/1.1 %s\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"%s\",\"slot\":%d,\"ok\":%s}",
                        ok ? "202 Accepted" : "500 Internal Server Error", ok ? "waking" : "error", slot, ok ? "true" : "false");
                }
                write(cli, res, rlen);
            } else if (route_is(buf, "POST /api/rf/ota-start")) {
                int slot = qslot > 0 ? qslot : 1;
                if (is_companion_slot((uint8_t)slot)) {
                    char res[256];
                    int rlen = snprintf(res, sizeof(res),
                        "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"unsupported\",\"slot\":%d,\"error\":\"Companion remotes do not support OTA\",\"ok\":false}", slot);
                    write(cli, res, rlen);
                } else if (slot >= 1 && slot <= MAX_PAIRED_REMOTES && !rf_remote_can_run_image((uint8_t)slot)) {
                    /* A "v4-time64" remote_ui (uClibc-ng 1.0.59, 64-bit time_t) on a remote still on
                     * the stock 2.6.37 kernel is a binary its kernel cannot run: the remote would be
                     * left without its UI. Refused until the remote reports RF_CAP_TIME64_KERNEL
                     * (migrate it over USB first with tools/install_remote_kernel6.py). A remote
                     * switched before its remote_ui reported the bit needs one deploy over USB. */
                    char res[448];
                    int rlen = snprintf(res, sizeof(res),
                        "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"needs_kernel6\",\"slot\":%d,\"error\":\"This remote does not report the Linux 6.18 system: switch it over USB first (tools/install_remote_kernel6.py). A remote already on 6.18 needs one install over USB (remote/deploy_remote.py), then it can be updated over RF\",\"ok\":false}", slot);
                    write(cli, res, rlen);
                } else if (rf_remote_needs_usb_update((uint8_t)slot)) {
                    char res[384];
                    int rlen = snprintf(res, sizeof(res),
                        "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"needs_usb\",\"slot\":%d,\"error\":\"This remote runs a version older than %s, which cannot install an update over RF: update it once over USB (remote/deploy_remote.py), then RF updates work\",\"ok\":false}",
                        slot, RF_REMOTE_OTA_MIN_VERSION);
                    write(cli, res, rlen);
                } else {
                    int started = 0;
                    int busy_slot = 0;
                    int pushing = g_config_push_running;
                    pthread_mutex_lock(&g_ota_lock);
                    if (pushing) {
                        busy_slot = -1;
                    } else if (!g_rf_ota.in_progress && g_rf_ota.status_code != 3) {
                        g_rf_ota.in_progress = false;
                        g_rf_ota.target_slot = slot;
                        g_rf_ota.status_code = 3;
                        snprintf(g_rf_ota.error_msg, sizeof(g_rf_ota.error_msg), "Preparing OTA update...");
                        pthread_t ota_th;
                        if (rf_create_thread(&ota_th, 64 * 1024, rf_ota_sender_worker, (void *)(uintptr_t)slot) == 0) {
                            pthread_detach(ota_th);
                            started = 1;
                        } else {
                            g_rf_ota.status_code = -1;
                        }
                    } else {
                        busy_slot = g_rf_ota.target_slot;
                    }
                    pthread_mutex_unlock(&g_ota_lock);
                    if (started) {
                        char res[128];
                        int rlen = snprintf(res, sizeof(res),
                            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"started\",\"slot\":%d,\"ok\":true}", slot);
                        write(cli, res, rlen);
                    } else if (busy_slot < 0) {
                        const char *res = "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
                                          "{\"status\":\"config_push_running\",\"error\":\"A config push is running: start the update when it ends\",\"ok\":false}";
                        write(cli, res, strlen(res));
                    } else {
                        char res[256];
                        int rlen = snprintf(res, sizeof(res),
                            "HTTP/1.1 409 Conflict\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"status\":\"already_in_progress\",\"slot\":%d,\"error\":\"RF OTA already in progress on slot %d\",\"ok\":false}", busy_slot, busy_slot);
                        write(cli, res, rlen);
                    }
                }
            } else {
                /* Status endpoint */
                char body[8192]; /* 6 slots */
                int blen = rf_build_status_json(body, sizeof(body), RF_STATUS_QUERY_RADIO);
                if (blen < 0) blen = snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"status too large\"}");
                char header[256];
                int hlen = snprintf(header, sizeof(header),
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", blen);
                write(cli, header, hlen);
                write(cli, body, blen);
            }
        }
        close(cli);
    }
    close(srv);
    return NULL;
}
