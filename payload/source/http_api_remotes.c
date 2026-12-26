#include "hub_events.h"
#include "state_watch.h"
#include "http_api_remotes.h"
#include "http_util.h"
#include "ha_bridge.h"
#include "config_store.h"
#include "bt_common.h"
#include "bt_route.h"
#include "hub_mqtt.h"
#include "cJSON.h"
#include "remote_slots.h"
#include "plugin_mgr.h"

#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <sys/stat.h>

/* Slot number 1 to REMOTE_SLOT_MAX from a query parameter, else def */
static int query_slot(const char *query, const char *name, int def) {
    char v[8];
    http_query_param(query, name, v, sizeof(v));
    if (v[0] >= '1' && v[0] <= '0' + REMOTE_SLOT_MAX && v[1] == '\0') return v[0] - '0';
    return def;
}

#include "hw_action.h"

/* The key map and layout saves store the body itself as the file. Their readers load at most
 * REMOTE_MAP_FILE_MAX - 1 bytes of valid JSON (GET answers 500 for a larger stored file), so a
 * body they would not load is refused: NULL when the body is fine, else the error (*code). */
#define REMOTE_MAP_FILE_MAX (256 * 1024) /* = the HTTP limit of these routes (http_server.c) */
/* the refusal text of map_body_problem(), per worker thread */
static __thread char t_map_why[256];
static const char *map_body_problem(const char *body, int *code) {
    *code = 400;
    if (!body || !body[0]) return "Request body required";
    if (strlen(body) >= REMOTE_MAP_FILE_MAX) {
        *code = 413;
        return "Mapping too large";
    }
    cJSON *j = cJSON_ParseWithOpts(body, NULL, 1);
    int ok = cJSON_IsObject(j);
    /* a key, screen button or favourite (any stage or layer) on a Home Assistant slider or select
     * carries a fixed value the command takes (12.4 "Fixed values in bindings") */
    const char *problem = ok ? NULL : "Body must be a JSON object";
    if (ok && hw_bindings_value_check(j, t_map_why, sizeof(t_map_why)) != 0) problem = t_map_why;
    cJSON_Delete(j);
    return problem;
}
#include <sys/un.h>
#include <signal.h>
#include <errno.h>
#include "hub_key_channel.h"
#include "key_latency.h"
#include "utf8_cut.h"
#include "ha_command.h"
#include "hub_cmd.h"
#include "atomic_file.h"

static int ir_learned_route(int client_fd, const char *method, const char *clean_path, const char *body);

/* Tell hub_rf and the UIs that a slot's saved mappings differ from what the remote has */
static void mark_rf_sync_pending(int slot, const char *diff) {
    char details[256], ts[32];
    snprintf(details, sizeof(details), "{\"slot\":%d,\"diff\":\"%s\"}\n", slot, diff);
    snprintf(ts, sizeof(ts), "%ld\n", (long)time(NULL));
    if (write_file_atomic("/data/harmony/rf_sync_pending_details.json", details) != 0 ||
        write_file_atomic("/data/harmony/rf_sync_pending.flag", ts) != 0) {
        fprintf(stderr, "[-] Could not mark slot %d as waiting for a push (flash full?)\n", slot);
    }
}

/* The hub_btstack instance (bt_route.h) of the device with id dev_id: its "btAdapter", else the
 * role's */
static void device_bt_inst(const char *dev_id, bt_role_t role, bt_inst_id_t out) {
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    const cJSON *dev = NULL, *found = NULL;
    const cJSON *list = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    cJSON_ArrayForEach(dev, list) {
        const cJSON *jid = cJSON_GetObjectItemCaseSensitive(dev, "id");
        char id[32];
        if (cJSON_IsString(jid)) snprintf(id, sizeof(id), "%s", jid->valuestring);
        else if (cJSON_IsNumber(jid)) snprintf(id, sizeof(id), "%ld", (long)jid->valuedouble);
        else continue;
        if (dev_id && dev_id[0] && strcmp(id, dev_id) == 0) {
            found = dev;
            break;
        }
    }
    bt_route_device(found, role, out);
    config_store_release(&snap);
}

/* The hub_btstack instance of a Bluetooth host: the device with that "bdaddr" decides, else the
 * HID host role (bt_route_addr) */
static void host_bt_inst(const char *bdaddr, bt_inst_id_t out) {
    cfg_snap_t *snap = NULL;
    bt_route_addr(config_store_devices_acquire(&snap), bdaddr, BT_ROLE_HID_HOST, out);
    config_store_release(&snap);
}

/* The status file of the instance with the Bluetooth LE remote (a fixed buffer cut a long one,
 * and a cut file does not parse). NULL: no file, empty, too big or not JSON */
static cJSON *read_bt_status_json(void) {
    bt_inst_id_t inst;
    bt_route_role(BT_ROLE_BLE_REMOTE, inst);
    return bt_route_status_of(inst, NULL);
}

/* The instance whose pin.state is "waiting" in inst: 1 found, 0 none waits, -1 unknown (no status
 * file, or a hub_btstack without PIN support; inst is then the HID host role's) */
static int bt_pin_waiting_inst(bt_inst_id_t inst) {
    bt_inst_id_t ids[BT_ADAPTERS_MAX];
    int n = bt_route_instances(ids), known = 0;
    for (int i = 0; i < n; i++) {
        cJSON *j = bt_route_status_of(ids[i], NULL);
        cJSON *ps = cJSON_GetObjectItem(cJSON_GetObjectItem(j, "pin"), "state");
        int waiting = cJSON_IsString(ps) && strcmp(ps->valuestring, "waiting") == 0;
        known |= cJSON_IsString(ps);
        cJSON_Delete(j);
        if (waiting) {
            snprintf(inst, sizeof(bt_inst_id_t), "%s", ids[i]);
            return 1;
        }
    }
    bt_route_role(BT_ROLE_HID_HOST, inst);
    return known ? 0 : -1;
}

/* "pages": ["keyboard", "media", "mouse"] (the HID pages a keyboard-profile Bluetooth host
 * gets) as hub_btstack's "kbd+media+mouse": 0 absent, 1 set (*bits: 1 keyboard, 2 media,
 * 4 mouse; 7 = every page), -1 not a non-empty array of those names */
static int bt_pages_param(cJSON *params, char *out, size_t n, int *bits_out) {
    cJSON *jp = params ? cJSON_GetObjectItem(params, "pages") : NULL;
    out[0] = 0;
    *bits_out = 7;
    if (!jp) return 0;
    if (!cJSON_IsArray(jp)) return -1;
    int bits = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, jp) {
        if (!cJSON_IsString(it)) return -1;
        if (strcasecmp(it->valuestring, "keyboard") == 0) bits |= 1;
        else if (strcasecmp(it->valuestring, "media") == 0) bits |= 2;
        else if (strcasecmp(it->valuestring, "mouse") == 0) bits |= 4;
        else return -1;
    }
    if (!bits) return -1;
    snprintf(out, n, "%s%s%s%s%s", (bits & 1) ? "kbd" : "",
             (bits & 1) && (bits & 6) ? "+" : "", (bits & 2) ? "media" : "",
             (bits & 2) && (bits & 4) ? "+" : "", (bits & 4) ? "mouse" : "");
    *bits_out = bits;
    return 1;
}

/* A key map save (API.md 12.1, 12.3): refused at once while a Home Assistant catalog is applied
 * (it may drop the last reference to a device or command that left the export), and that device
 * or command removed with it. 0: refused (the 409 is sent). */
static int map_save_begin(int client_fd) {
    if (config_store_lock_for_write() == 0) return 1;
    send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
    close(client_fd);
    return 0;
}

static void map_save_end(int saved) {
    if (saved) ha_bridge_prune_after_save();
    config_store_unlock();
    ha_bridge_drop_pages();
}

/* REMOTE_MAP_FILE_MAX is defined again above, as in remote_slots.h: the build fails when the two
 * values differ (a different definition alone only warns) */
_Static_assert(REMOTE_MAP_FILE_MAX == REMOTE_MAP_FILE_MAX_HEADER, "REMOTE_MAP_FILE_MAX must be the one of remote_slots.h");

static uint64_t key_monotonic_ms(void);

/* An error answer of the Bluetooth pairing functions: {"error": msg}, as send_json_error() */
static int bt_err(cJSON **out, int code, const char *msg) {
    *out = cJSON_CreateObject();
    if (*out) {
        cJSON_AddBoolToObject(*out, "ok", 0);
        cJSON_AddStringToObject(*out, "error", msg);
    }
    return code;
}

/* POST /api/bt-pairing (the route's comment), also for the remote plugin gateway (bt.pair.*).
 * Returns the HTTP code, *out the answer. */
int bt_pairing_request(const cJSON *in, cJSON **out) {
    *out = NULL;
    cJSON *params = in ? cJSON_Duplicate(in, 1) : NULL;
    int enable = 0;
    char name[64] = "Harmony Keyboard";
    char target_dev[64] = {0};
    const char *profile = "keyboard";
    int bad_profile = 0;
    char pages[24] = "";
    int pages_bits = 7;
    int pages_rc = 0;
    if (params) {
        pages_rc = bt_pages_param(params, pages, sizeof(pages), &pages_bits);
        cJSON *jp = cJSON_GetObjectItem(params, "profile");
        if (jp && cJSON_IsString(jp) && jp->valuestring[0]) {
            if (strcasecmp(jp->valuestring, "ps3") == 0) profile = "ps3";
            else if (strcasecmp(jp->valuestring, "keyboard") != 0) bad_profile = 1;
        }
        cJSON *je = cJSON_GetObjectItem(params, "enable");
        if (je) {
            if (cJSON_IsBool(je)) enable = cJSON_IsTrue(je);
            else if (cJSON_IsNumber(je)) enable = je->valueint;
            else if (cJSON_IsString(je)) enable = (atoi(je->valuestring) != 0 || strcmp(je->valuestring, "true") == 0 || strcmp(je->valuestring, "1") == 0);
        }
        cJSON *jn = cJSON_GetObjectItem(params, "name");
        if (jn && cJSON_IsString(jn) && jn->valuestring[0]) {
            strncpy(name, jn->valuestring, sizeof(name) - 1);
        }
        cJSON *jt = cJSON_GetObjectItem(params, "targetDev");
        if (!jt) jt = cJSON_GetObjectItem(params, "deviceId");
        if (jt) {
            if (cJSON_IsString(jt) && jt->valuestring[0]) strncpy(target_dev, jt->valuestring, sizeof(target_dev) - 1);
            else if (cJSON_IsNumber(jt)) snprintf(target_dev, sizeof(target_dev), "%ld", (long)jt->valuedouble);
        }
        cJSON_Delete(params);
    }
    if (bad_profile) {
        return bt_err(out, 400, "profile must be \"keyboard\" or \"ps3\"");
    }
    if (pages_rc < 0) {
        return bt_err(out, 400, "pages must be a non-empty array of \"keyboard\", \"media\", \"mouse\"");
    }
    /* one line on hub_btstack's pipe: a line break in the name made a second command */
    for (char *c = name; *c; c++) {
        if ((unsigned char)*c < 0x20) *c = ' ';
    }
    if (enable && !target_dev[0]) {
        return bt_err(out, 400, "Target device is required for Bluetooth pairing");
    }
    /* the hub_btstack of the device's adapter pairs it (its "btAdapter", else the HID host role) */
    bt_inst_id_t inst;
    device_bt_inst(target_dev, BT_ROLE_HID_HOST, inst);
    char pend[108];
    if (enable && target_dev[0]) {
        FILE *pf = bt_instance_path(pend, sizeof(pend), inst, "/tmp/bt_pending_pair_device") == 0 ? fopen(pend, "w") : NULL;
        if (pf) {
            fprintf(pf, "%s\n", target_dev);
            fclose(pf);
        }
    } else if (!enable) {
        bt_inst_id_t ids[BT_ADAPTERS_MAX];
        int n = bt_route_instances(ids);
        for (int i = 0; i < n; i++) {
            if (bt_instance_path(pend, sizeof(pend), ids[i], "/tmp/bt_pending_pair_device") == 0) unlink(pend);
        }
    }
    char pipe_cmd[160];
    /* hub_btstack reads each option once before the name: a name that starts like one
     * ("pages=x TV") gets both options named first, so it stays whole. Otherwise the keyboard
     * with every page keeps the old line (an older hub_btstack takes "profile=" for the name). */
    int opt_name = strncasecmp(name, "pages=", 6) == 0 || strncasecmp(name, "profile=", 8) == 0;
    if (enable && opt_name) snprintf(pipe_cmd, sizeof(pipe_cmd), "pair_host_on profile=%s pages=%s %s\n", profile,
                                     pages_rc > 0 ? pages : "kbd+media+mouse", name);
    else if (enable && strcmp(profile, "ps3") == 0) snprintf(pipe_cmd, sizeof(pipe_cmd), "pair_host_on profile=ps3 %s\n", name);
    else if (enable && pages_rc > 0 && pages_bits != 7) snprintf(pipe_cmd, sizeof(pipe_cmd), "pair_host_on pages=%s %s\n", pages, name);
    else if (enable) snprintf(pipe_cmd, sizeof(pipe_cmd), "pair_host_on %s\n", name);
    else snprintf(pipe_cmd, sizeof(pipe_cmd), "pair_host_off\n");
    /* off: every adapter's, as any may pair */
    if (enable) hub_send_btstack_cmd_to(inst, pipe_cmd);
    else bt_route_send_all(pipe_cmd);
    cJSON *st = cJSON_CreateObject();
    cJSON_AddBoolToObject(st, "ok", 1);
    cJSON_AddBoolToObject(st, "pairing", enable);
    if (enable) cJSON_AddStringToObject(st, "profile", profile);
    if (enable && bt_route_multi()) cJSON_AddStringToObject(st, "adapter", inst);
    if (enable && strcmp(profile, "ps3") != 0) {
        /* the shape of /api/bt-status hosts[].pages and of the request */
        cJSON *pa = cJSON_AddArrayToObject(st, "pages");
        if (pages_bits & 1) cJSON_AddItemToArray(pa, cJSON_CreateString("keyboard"));
        if (pages_bits & 2) cJSON_AddItemToArray(pa, cJSON_CreateString("media"));
        if (pages_bits & 4) cJSON_AddItemToArray(pa, cJSON_CreateString("mouse"));
    }
    *out = st;
    return 200;
}

/* POST /api/bt-pairing-pin, also for the remote plugin gateway */
int bt_pairing_pin_request(const cJSON *in, cJSON **out) {
    *out = NULL;
    cJSON *params = in ? cJSON_Duplicate(in, 1) : NULL;
    char pin[24] = {0};
    int cancel = 0;
    if (params) {
        cJSON *jc = cJSON_GetObjectItem(params, "cancel");
        cancel = cJSON_IsTrue(jc);
        cJSON *jp = cJSON_GetObjectItem(params, "pin");
        if (jp && cJSON_IsString(jp)) snprintf(pin, sizeof(pin), "%s", jp->valuestring);
        else if (jp && cJSON_IsNumber(jp)) cancel = -1; /* a number loses leading zeros */
        cJSON_Delete(params);
    }
    size_t plen = strlen(pin);
    int digits = plen >= 1 && plen <= 16;
    for (size_t i = 0; i < plen && digits; i++) digits = pin[i] >= '0' && pin[i] <= '9';
    if (cancel < 0 || (!cancel && !digits)) {
        return bt_err(out, 400, "pin must be a string of 1 to 16 digits (or send {\"cancel\": true})");
    }
    if (!is_proc_running("hub_btstack")) {
        return bt_err(out, 503, "Bluetooth is off");
    }
    bt_inst_id_t inst;
    if (bt_pin_waiting_inst(inst) == 0 && !cancel) {
        /* hub_btstack would ignore it: no host waits for a code (any more) */
        return bt_err(out, 409, "No PIN request is waiting");
    }
    char pipe_cmd[48];
    if (cancel) snprintf(pipe_cmd, sizeof(pipe_cmd), "pin_cancel\n");
    else snprintf(pipe_cmd, sizeof(pipe_cmd), "pin_reply %s\n", pin);
    if (hub_send_btstack_cmd_live_to(inst, pipe_cmd) != 0) {
        return bt_err(out, 500, "Could not reach hub_btstack");
    }
    cJSON *st = cJSON_CreateObject();
    cJSON_AddBoolToObject(st, "ok", 1);
    cJSON_AddBoolToObject(st, "cancelled", cancel ? 1 : 0);
    *out = st;
    return 200;
}

int http_api_remotes_handle(int client_fd, const char *method, const char *clean_path,
                            const char *query, const char *body, const char *req) {
    (void)query;
    (void)req;

    if (strcmp(method, "POST") == 0 && (strcmp(clean_path, "/api/remote-mapping-save") == 0 ||
                                        strcmp(clean_path, "/api/rf-mapping-save") == 0 ||
                                        strcmp(clean_path, "/api/ui-remote-layout") == 0)) {
        int code = 400;
        const char *problem = map_body_problem(body, &code);
        if (problem) {
            send_json_error(client_fd, code, problem);
            close(client_fd);
            return 1;
        }
    }

    /* Route: GET /api/latency (the latency of the keys of RF remotes, key_latency.h) and DELETE
     * /api/latency (starts the counts again). In hub_daemon, not in GET /api/rf/status: the times
     * end here, at the first frame on air, and hub_rf pushes its status object to every client
     * when it changes, which every key would do. */
    if (strcmp(clean_path, "/api/latency") == 0) {
        if (strcmp(method, "GET") == 0 || strcmp(method, "DELETE") == 0) {
            if (strcmp(method, "DELETE") == 0) key_latency_reset();
            cJSON *resp = key_latency_json(key_monotonic_ms());
            if (resp) send_cjson_resp(client_fd, 200, resp);
            else send_json_error(client_fd, 500, "out of memory");
            cJSON_Delete(resp);
        } else {
            send_json_error(client_fd, 405, "Method not allowed");
        }
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/remote-mapping */
    if (strcmp(clean_path, "/api/remote-mapping") == 0 && strcmp(method, "GET") == 0) {
        FILE *f = fopen(config_store_path("bt_remote_map.json"), "r");
        if (f) {
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (sz >= REMOTE_MAP_FILE_MAX) {
                /* hub_btstack does not load it either: the empty default map here would invite
                 * the editor to save over it */
                fclose(f);
                char msg[224];
                snprintf(msg, sizeof(msg), "The stored Bluetooth remote map is %ld bytes: the Hub reads maps below %d bytes "
                         "(export a backup, make that part smaller and restore it)",
                         sz, REMOTE_MAP_FILE_MAX);
                send_json_error(client_fd, 500, msg);
                close(client_fd);
                return 1;
            }
            if (sz > 0) {
                char *buf = (char *)malloc((size_t)sz + 1);
                if (buf) {
                    size_t nr = fread(buf, 1, (size_t)sz, f);
                    buf[nr] = '\0';
                    cJSON *mj = cJSON_Parse(buf);
                    free(buf);
                    if (mj) {
                        send_cjson_resp(client_fd, 200, mj);
                        cJSON_Delete(mj);
                        fclose(f);
                        close(client_fd);
                        return 1;
                    }
                }
            }
            fclose(f);
        }
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        cJSON *rem = cJSON_CreateObject();
        cJSON_AddStringToObject(rem, "name", "Homatics B25");
        cJSON_AddStringToObject(rem, "bdaddr", "");
        cJSON_AddItemToObject(st, "remote", rem);
        cJSON_AddItemToObject(st, "activities", cJSON_CreateObject());
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/rf-mapping */
    if (strcmp(clean_path, "/api/rf-mapping") == 0 && strcmp(method, "GET") == 0) {
        int slot = query_slot(query, "slot", 1);
        char fname[64];
        snprintf(fname, sizeof(fname), "remote_slot%d_map.json", slot);
        const char *path = config_store_path(fname);
        FILE *f = fopen(path, "r");
        if (f) {
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (sz >= REMOTE_MAP_FILE_MAX) {
                /* hub_rf does not load it either: an empty map here would invite an editor to
                 * save over it */
                fclose(f);
                char msg[224];
                snprintf(msg, sizeof(msg), "The stored map of slot %d is %ld bytes: the Hub reads maps below %d bytes "
                         "(export a backup, make that part smaller and restore it)",
                         slot, sz, REMOTE_MAP_FILE_MAX);
                send_json_error(client_fd, 500, msg);
                close(client_fd);
                return 1;
            }
            if (sz > 0) {
                char *buf = (char *)malloc((size_t)sz + 1);
                if (buf) {
                    size_t nr = fread(buf, 1, (size_t)sz, f);
                    buf[nr] = '\0';
                    cJSON *mj = cJSON_Parse(buf);
                    free(buf);
                    if (mj) {
                        send_cjson_resp(client_fd, 200, mj);
                        cJSON_Delete(mj);
                        fclose(f);
                        close(client_fd);
                        return 1;
                    }
                }
            }
            fclose(f);
        }
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        cJSON_AddArrayToObject(st, "mappings");
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/remote-status or GET /api/remote-pair-status */
    if ((strcmp(clean_path, "/api/remote-status") == 0 || strcmp(clean_path, "/api/remote-pair-status") == 0) &&
        strcmp(method, "GET") == 0) {
        cJSON *st = read_bt_status_json();
        if (!st) {
            st = cJSON_CreateObject();
            cJSON_AddStringToObject(st, "state", "idle");
        }
        bt_status_strip_link(st);
        cJSON_AddBoolToObject(st, "ok", 1);

        int running = is_proc_running("hub_btstack"); /* the pid file stays after a kill -9 */
        cJSON_AddBoolToObject(st, "running", running);

        bt_inst_id_t scan_inst;
        char scan_path[108];
        bt_route_role(BT_ROLE_BLE_REMOTE, scan_inst);
        FILE *sf = bt_instance_path(scan_path, sizeof(scan_path), scan_inst, "/tmp/hub_btstack_scan.json") == 0
                       ? fopen(scan_path, "r") : NULL;
        if (sf) {
            char sbuf[4096] = {0};
            size_t srn = fread(sbuf, 1, sizeof(sbuf) - 1, sf);
            fclose(sf);
            if (srn > 0) {
                sbuf[srn] = '\0';
                cJSON *sj = cJSON_Parse(sbuf);
                if (sj) {
                    cJSON *sc = cJSON_GetObjectItemCaseSensitive(sj, "scanning");
                    if (sc) cJSON_AddBoolToObject(st, "scanning", cJSON_IsTrue(sc));
                    cJSON *devs = cJSON_DetachItemFromObject(sj, "devices");
                    if (devs) cJSON_AddItemToObject(st, "devices", devs);
                    cJSON_Delete(sj);
                }
            }
        }

        cJSON *tgt = cJSON_GetObjectItemCaseSensitive(st, "target");
        if (tgt && cJSON_IsString(tgt) && tgt->valuestring[0] && strcmp(tgt->valuestring, "00:00:00:00:00:00") != 0) {
            if (!cJSON_GetObjectItemCaseSensitive(st, "bdaddr")) {
                cJSON_AddStringToObject(st, "bdaddr", tgt->valuestring);
            }
        }

        if (!cJSON_GetObjectItemCaseSensitive(st, "bdaddr")) {
            char *mbuf = read_file_text_alloc(config_store_path("bt_remote_map.json"), REMOTE_MAP_FILE_MAX - 1, NULL);
            if (mbuf) {
                cJSON *mj = cJSON_Parse(mbuf);
                free(mbuf);
                if (mj) {
                    cJSON *rem = cJSON_GetObjectItemCaseSensitive(mj, "remote");
                    cJSON *addr = rem ? cJSON_GetObjectItemCaseSensitive(rem, "bdaddr") : cJSON_GetObjectItemCaseSensitive(mj, "bdaddr");
                    if (addr && cJSON_IsString(addr) && addr->valuestring[0]) {
                        cJSON_AddStringToObject(st, "bdaddr", addr->valuestring);
                        cJSON_AddStringToObject(st, "name", "Homatics B25");
                        cJSON_AddBoolToObject(st, "connected", running);
                    }
                    cJSON_Delete(mj);
                }
            }
        }
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/remote-scan */
    if (strcmp(clean_path, "/api/remote-scan") == 0 && strcmp(method, "POST") == 0) {
        bt_inst_id_t inst;
        bt_route_role(BT_ROLE_BLE_REMOTE, inst); /* the adapter with the Bluetooth LE remote */
        hub_send_btstack_cmd_to(inst, "SCAN");
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "state", "scanning");
        cJSON_AddStringToObject(resp, "message", "Bluetooth remote scan started");
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/remote-scan-stop */
    if (strcmp(clean_path, "/api/remote-scan-stop") == 0 && strcmp(method, "POST") == 0) {
        bt_inst_id_t inst;
        bt_route_role(BT_ROLE_BLE_REMOTE, inst);
        hub_send_btstack_cmd_to(inst, "stop_scan");
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "state", "idle");
        cJSON_AddStringToObject(resp, "message", "Bluetooth remote scan stopped");
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/remote-pair */
    if (strcmp(clean_path, "/api/remote-pair") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        char bdaddr[32] = {0};
        if (params) {
            cJSON *ja = cJSON_GetObjectItemCaseSensitive(params, "bdaddr");
            if (ja && cJSON_IsString(ja)) strncpy(bdaddr, ja->valuestring, sizeof(bdaddr) - 1);
            cJSON_Delete(params);
        }
        /* The address goes into a hub_btstack command line and into bt_remote_map.json */
        if (bdaddr[0] && !hub_valid_bdaddr(bdaddr)) {
            send_json_error(client_fd, 400, "bdaddr must be a Bluetooth address (XX:XX:XX:XX:XX:XX)");
            close(client_fd);
            return 1;
        }
        if (bdaddr[0]) {
            char pair_cmd[48];
            snprintf(pair_cmd, sizeof(pair_cmd), "PAIR %s", bdaddr);
            bt_inst_id_t inst;
            bt_route_role(BT_ROLE_BLE_REMOTE, inst);
            hub_send_btstack_cmd_to(inst, pair_cmd);
            FILE *mf = fopen(config_store_path("bt_remote_map.json"), "r");
            if (mf) {
                fseek(mf, 0, SEEK_END);
                long sz = ftell(mf);
                fseek(mf, 0, SEEK_SET);
                if (sz > 0 && sz < REMOTE_MAP_FILE_MAX) {
                    char *b = (char *)malloc((size_t)sz + 1);
                    if (b) {
                        size_t nr = fread(b, 1, (size_t)sz, mf);
                        b[nr] = '\0';
                        cJSON *mj = cJSON_Parse(b);
                        free(b);
                        if (mj) {
                            cJSON *rem = cJSON_GetObjectItemCaseSensitive(mj, "remote");
                            if (!rem) {
                                rem = cJSON_CreateObject();
                                cJSON_AddItemToObject(mj, "remote", rem);
                            }
                            cJSON_DeleteItemFromObject(rem, "bdaddr");
                            cJSON_AddStringToObject(rem, "bdaddr", bdaddr);
                            /* compact, as the editor saves it: the readers load less than REMOTE_MAP_FILE_MAX */
                            char *up = cJSON_PrintUnformatted(mj);
                            if (up && strlen(up) >= REMOTE_MAP_FILE_MAX) {
                                /* with the address the map would be one the Hub does not read: kept
                                 * as it is (hub_btstack keeps the address in its own target file) */
                                fprintf(stderr, "[!] bt_remote_map.json kept without the new address: with it the map "
                                        "would be %zu bytes, the Hub reads maps below %d bytes\n",
                                        strlen(up), REMOTE_MAP_FILE_MAX);
                            } else if (up) {
                                if (write_file_atomic(config_store_path("bt_remote_map.json"), up) != 0) {
                                    fprintf(stderr, "[-] Could not save bt_remote_map.json (flash full?)\n");
                                }
                            }
                            free(up);
                            cJSON_Delete(mj);
                        }
                    }
                }
                fclose(mf);
            }
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "message", "Pair command issued to BTstack");
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/remote-unpair: forget the pinned Bluetooth LE remote (its address in
     * bt_remote_map.json, then hub_btstack's target file, LE bond and HOGD record). The map is
     * cleared first: hub_btstack falls back to it when its target file is gone. */
    if (strcmp(clean_path, "/api/remote-unpair") == 0 && strcmp(method, "POST") == 0) {
        int map_cleared = 0;
        FILE *mf = fopen(config_store_path("bt_remote_map.json"), "r");
        if (mf) {
            char *b = NULL;
            long sz = 0;
            if (fseek(mf, 0, SEEK_END) == 0) sz = ftell(mf);
            fseek(mf, 0, SEEK_SET);
            if (sz > 0 && sz < REMOTE_MAP_FILE_MAX) b = (char *)malloc((size_t)sz + 1);
            if (b) {
                size_t nr = fread(b, 1, (size_t)sz, mf);
                b[nr] = '\0';
            }
            fclose(mf);
            cJSON *mj = b ? cJSON_Parse(b) : NULL;
            free(b);
            cJSON *rem = mj ? cJSON_GetObjectItemCaseSensitive(mj, "remote") : NULL;
            if (rem && cJSON_GetObjectItemCaseSensitive(rem, "bdaddr")) {
                cJSON_DeleteItemFromObject(rem, "bdaddr");
                char *up = cJSON_PrintUnformatted(mj); /* compact, as the editor saves it */
                if (up && strlen(up) >= REMOTE_MAP_FILE_MAX) /* printed larger (numbers): not written */
                    fprintf(stderr, "[!] bt_remote_map.json kept: without the address it would be %zu bytes, "
                            "the Hub reads maps below %d bytes\n", strlen(up), REMOTE_MAP_FILE_MAX);
                else if (up)
                    map_cleared = (write_file_atomic(config_store_path("bt_remote_map.json"), up) == 0);
                free(up);
            }
            cJSON_Delete(mj);
        }
        bt_inst_id_t inst;
        bt_route_role(BT_ROLE_BLE_REMOTE, inst);
        hub_send_btstack_cmd_to(inst, "FORGET");
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "state", "standby");
        cJSON_AddBoolToObject(resp, "map_cleared", map_cleared);
        cJSON_AddStringToObject(resp, "message", "Bluetooth remote forgotten");
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Routes: /api/ir-learned, codes a screen remote learned (Settings > System > Learn infrared).
     * POST is hub_rf's (loopback): it adds one; GET lists them, newest first;
     * DELETE /api/ir-learned/<id> takes one out. Admin only (not on the user role's list). */
    if (strncmp(clean_path, "/api/ir-learned", 15) == 0 &&
        (clean_path[15] == '\0' || clean_path[15] == '/')) {
        int rc = ir_learned_route(client_fd, method, clean_path, body);
        close(client_fd);
        return rc;
    }

    /* Route: POST /api/rf/status-changed (internal): hub_rf pushes its GET /api/rf/status object
     * whenever it changed. Loopback only; loopback callers are admin in http_auth, so hub_rf
     * needs no token (same rule as its button-press posts). */
    if (strcmp(clean_path, "/api/rf/status-changed") == 0 && strcmp(method, "POST") == 0) {
        char cip[64] = {0};
        get_client_ip(client_fd, cip, sizeof(cip));
        if (strcmp(cip, "127.0.0.1") != 0 && strcmp(cip, "::1") != 0 && strcmp(cip, "::ffff:127.0.0.1") != 0) {
            send_json_error(client_fd, 403, "loopback only");
            close(client_fd);
            return 1;
        }
        cJSON *st = (body && body[0]) ? cJSON_Parse(body) : NULL;
        static int s_rejecting; /* log a rejected push once per streak, not every second */
        if (!st || !cJSON_IsObject(st)) {
            cJSON_Delete(st);
            if (!s_rejecting) {
                fprintf(stderr, "[-] /api/rf/status-changed: body is not a status object (%zu bytes), rf_status not emitted\n",
                        body ? strlen(body) : (size_t)0);
            }
            s_rejecting = 1;
            send_json_error(client_fd, 400, "status object required");
            close(client_fd);
            return 1;
        }
        if (s_rejecting) fprintf(stderr, "[+] /api/rf/status-changed: status objects accepted again\n");
        s_rejecting = 0;
        int emitted = state_watch_offer_rf_status(st); /* takes ownership */
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddBoolToObject(resp, "changed", emitted ? 1 : 0);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Routes: POST /api/activity-key, POST /api/favorite (docs/API.md 4.12, 4.13): a key or a
     * favorite of the running activity, as a remote slot's; the WebSocket actions activity_key
     * and favorite (hub_cmd.c) */
    if ((strcmp(clean_path, "/api/activity-key") == 0 || strcmp(clean_path, "/api/favorite") == 0) &&
        strcmp(method, "POST") == 0) {
        cJSON *bj = (body && body[0]) ? cJSON_Parse(body) : NULL;
        cJSON *resp = NULL;
        int code;
        if (!cJSON_IsObject(bj)) {
            code = 400;
            resp = cJSON_CreateObject();
            if (resp) {
                cJSON_AddBoolToObject(resp, "ok", 0);
                cJSON_AddStringToObject(resp, "reason", "bad_request");
                cJSON_AddStringToObject(resp, "error", "the body must be a JSON object");
            }
        } else {
            /* the route's role was checked before (11.5): the send runs as the admin's */
            code = hub_cmd_activity_key_rest(bj, strcmp(clean_path, "/api/favorite") == 0, 2 /* ROLE_ADMIN */, &resp);
        }
        cJSON_Delete(bj);
        if (resp) send_cjson_resp(client_fd, code, resp);
        else send_json_error(client_fd, 500, "out of memory");
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Routes: GET /api/activity-keys?slot=N[&activity=ID][&detail=1], GET /api/favorites?slot=N[&activity=ID] */
    if ((strcmp(clean_path, "/api/activity-keys") == 0 || strcmp(clean_path, "/api/favorites") == 0) &&
        strcmp(method, "GET") == 0) {
        char sv[8] = "", act[64] = "", dv[8] = "";
        http_query_param(query, "slot", sv, sizeof(sv));
        int slot = !sv[0] ? 1 : (sv[0] >= '1' && sv[0] <= '0' + REMOTE_SLOT_MAX && sv[1] == '\0') ? sv[0] - '0' : 0;
        int favs = strcmp(clean_path, "/api/favorites") == 0;
        http_query_param(query, "activity", act, sizeof(act));
        if (!favs) http_query_param(query, "detail", dv, sizeof(dv));
        int detail = strcmp(dv, "1") == 0 || strcmp(dv, "true") == 0;
        cJSON *resp = NULL;
        int code = hub_cmd_key_list(slot, favs, act[0] ? act : NULL, detail, &resp);
        if (resp) send_cjson_resp(client_fd, code, resp);
        else send_json_error(client_fd, 500, "out of memory");
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* hub_rf's internal routes of the activity keys and favorites: hub_rf runs the key and hands
     * the device command back unsent, for hub_daemon to send (hub_cmd.c); and the Home Assistant
     * bridge's and its devices' states, which only hub_daemon tells hub_rf (ha_bridge_daemon.c).
     * Not passed on. */
    if (strcmp(clean_path, "/api/rf/key-run") == 0 || strcmp(clean_path, "/api/rf/key-list") == 0 ||
        strcmp(clean_path, "/api/rf/favorite-list") == 0 || strcmp(clean_path, "/api/rf/ha-bridge") == 0 ||
        strcmp(clean_path, "/api/rf/ha-state") == 0 || strcmp(clean_path, "/api/rf/ha-icons") == 0) {
        send_json_error(client_fd, 404, "Not found");
        close(client_fd);
        return 1;
    }

    /* Route: /api/rf/... proxy to RF daemon (127.0.0.1:8092) */
    if (strcmp(clean_path, "/api/rf") == 0 || strncmp(clean_path, "/api/rf/", 8) == 0) {
        int rfsock = socket(AF_INET, SOCK_STREAM, 0);
        if (rfsock >= 0) {
            struct sockaddr_in sin;
            memset(&sin, 0, sizeof(sin));
            sin.sin_family = AF_INET;
            sin.sin_port = htons(8092);
            sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

            struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
            setsockopt(rfsock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(rfsock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

            if (connect(rfsock, (struct sockaddr *)&sin, sizeof(sin)) == 0) {
                char target_url[256];
                if (query && *query) {
                    snprintf(target_url, sizeof(target_url), "%s?%s", clean_path, query);
                } else {
                    snprintf(target_url, sizeof(target_url), "%s", clean_path);
                }

                char proxy_req[512];
                int body_len = (body && *body) ? (int)strlen(body) : 0;
                if (body_len > 0) {
                    int prlen = snprintf(proxy_req, sizeof(proxy_req),
                        "%s %s HTTP/1.1\r\nHost: 127.0.0.1:8092\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                        method, target_url, body_len);
                    if (prlen > 0) write(rfsock, proxy_req, (size_t)prlen);
                    write(rfsock, body, (size_t)body_len);
                } else {
                    int prlen = snprintf(proxy_req, sizeof(proxy_req),
                        "%s %s HTTP/1.1\r\nHost: 127.0.0.1:8092\r\nConnection: close\r\n\r\n",
                        method, target_url);
                    if (prlen > 0) write(rfsock, proxy_req, (size_t)prlen);
                }

                char resp_buf[1024];
                ssize_t rn;
                while ((rn = read(rfsock, resp_buf, sizeof(resp_buf))) > 0) {
                    if (http_send_all(client_fd, resp_buf, (size_t)rn) != 0) break;
                }
                close(rfsock);
                close(client_fd);
                return 1;
            }
            close(rfsock);
        }
        cJSON *err = cJSON_CreateObject();
        cJSON_AddBoolToObject(err, "ok", 1);
        cJSON_AddBoolToObject(err, "running", 0);
        cJSON_AddStringToObject(err, "state", "stopped");
        cJSON_AddBoolToObject(err, "connected", 0);
        cJSON_AddBoolToObject(err, "pairing_active", 0);
        cJSON_AddBoolToObject(err, "paired", 0);
        cJSON_AddStringToObject(err, "rf_address", "None");
        cJSON_AddStringToObject(err, "hub_rf_address", "None");
        cJSON *slots = cJSON_AddArrayToObject(err, "slots");
        for (int n = 1; n <= REMOTE_SLOT_MAX; n++) {
            cJSON *s = cJSON_CreateObject();
            cJSON_AddNumberToObject(s, "slot", n);
            cJSON_AddBoolToObject(s, "active", 0);
            cJSON_AddStringToObject(s, "address", "None");
            cJSON_AddStringToObject(s, "rf_address", "None");
            cJSON_AddItemToArray(slots, s);
        }
        send_cjson_resp(client_fd, 200, err);
        cJSON_Delete(err);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/button-press or POST /api/mqtt-publish */
    if ((strcmp(clean_path, "/api/button-press") == 0 || strcmp(clean_path, "/api/mqtt-publish") == 0) &&
        strcmp(method, "POST") == 0) {
        char dev_id[64] = {0};
        char dev_name[128] = {0};
        char cmd_name[128] = {0};     /* key name for the MQTT mirror (button, else command) */
        char mapped_cmd[128] = {0};   /* device command the key is mapped to (hub_rf, "command" next to "button") */
        char req_source[32] = {0};
        char req_action[32] = {0};
        int req_pulse_ms = 0;
        char req_topic[256] = {0};
        int req_slot = 1;
        int has_slot = 0;

        cJSON *req_j = body ? cJSON_Parse(body) : NULL;
        if (req_j) {
            cJSON *jid = cJSON_GetObjectItemCaseSensitive(req_j, "deviceId");
            if (!jid) jid = cJSON_GetObjectItemCaseSensitive(req_j, "id");
            if (jid && cJSON_IsString(jid) && jid->valuestring) strncpy(dev_id, jid->valuestring, sizeof(dev_id) - 1);
            else if (jid && cJSON_IsNumber(jid)) snprintf(dev_id, sizeof(dev_id), "%ld", (long)jid->valuedouble);

            cJSON *jdev = cJSON_GetObjectItemCaseSensitive(req_j, "device");
            if (jdev && cJSON_IsString(jdev) && jdev->valuestring) strncpy(dev_name, jdev->valuestring, sizeof(dev_name) - 1);

            /* hub_rf posts the physical key as "button" and, when it sent a device command, the
             * target as "deviceId"/"command". Older callers post the key as "command". */
            cJSON *jbtn = cJSON_GetObjectItemCaseSensitive(req_j, "button");
            cJSON *jcmd = cJSON_GetObjectItemCaseSensitive(req_j, "command");
            if (jbtn && cJSON_IsString(jbtn) && jbtn->valuestring && jbtn->valuestring[0]) {
                strncpy(cmd_name, jbtn->valuestring, sizeof(cmd_name) - 1);
                if (jcmd && cJSON_IsString(jcmd) && jcmd->valuestring) strncpy(mapped_cmd, jcmd->valuestring, sizeof(mapped_cmd) - 1);
            } else if (jcmd && cJSON_IsString(jcmd) && jcmd->valuestring) {
                strncpy(cmd_name, jcmd->valuestring, sizeof(cmd_name) - 1);
            }

            cJSON *jsrc = cJSON_GetObjectItemCaseSensitive(req_j, "source");
            if (jsrc && cJSON_IsString(jsrc) && jsrc->valuestring) strncpy(req_source, jsrc->valuestring, sizeof(req_source) - 1);

            cJSON *jact = cJSON_GetObjectItemCaseSensitive(req_j, "action");
            if (jact && cJSON_IsString(jact) && jact->valuestring) strncpy(req_action, jact->valuestring, sizeof(req_action) - 1);

            cJSON *jtop = cJSON_GetObjectItemCaseSensitive(req_j, "topic");
            if (!jtop) jtop = cJSON_GetObjectItemCaseSensitive(req_j, "mqttTopic");
            if (jtop && cJSON_IsString(jtop) && jtop->valuestring[0]) strncpy(req_topic, jtop->valuestring, sizeof(req_topic) - 1);

            cJSON *jp = cJSON_GetObjectItemCaseSensitive(req_j, "pulseMs");
            if (!jp) jp = cJSON_GetObjectItemCaseSensitive(req_j, "pulse_ms");
            cJSON *js = cJSON_GetObjectItemCaseSensitive(req_j, "slot");
            if (js && cJSON_IsNumber(js) && js->valueint >= 1 && js->valueint <= REMOTE_SLOT_MAX) {
                req_slot = js->valueint;
                has_slot = 1;
            }
            cJSON_Delete(req_j);
        }

        if (!cmd_name[0]) {
            send_json_error(client_fd, 400, "Missing command parameter");
            close(client_fd);
            return 1;
        }

        /* Button event on the bus, before any MQTT work: the first press and the release of a
         * key (hub_rf reports a held key as "hold" repeats, which are not events) */
        if (!req_action[0] || strcmp(req_action, "press") == 0 || strcmp(req_action, "release") == 0) {
            const char *ev_cmd = mapped_cmd[0] ? mapped_cmd : ((dev_id[0] && !req_source[0]) ? cmd_name : "");
            /* Only a request that names a slot is an RF remote key: the Bluetooth remote (source
             * "bt_remote") and other callers have none, and their keys used to be published as
             * keys of RF remote slot 1 */
            http_api_remotes_button_event(has_slot ? req_slot : 0, cmd_name,
                                          req_action[0] ? req_action : "press",
                                          req_source[0] ? req_source : "api", dev_id, ev_cmd);
        }

        /* The MQTT mirror of the old layer is gone: the bus event above reaches MQTT through
         * the v2 sink (<base>/remote/<slot>/button) */
        (void)req_pulse_ms;
        (void)req_topic;
        (void)dev_name;
        cJSON *resp_j = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp_j, "ok", 1);
        cJSON_AddStringToObject(resp_j, "button", cmd_name);
        send_cjson_resp(client_fd, 200, resp_j);
        cJSON_Delete(resp_j);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/remote-mapping-save (Homatics B25 BT remote) */
    if (strcmp(clean_path, "/api/remote-mapping-save") == 0 && strcmp(method, "POST") == 0) {
        if (!map_save_begin(client_fd)) return 1;
        if (body && body[0]) {
            system("mkdir -p /data/harmony 2>/dev/null");
            if (write_file_atomic(config_store_path("bt_remote_map.json"), body) != 0) {
                send_json_error(client_fd, 500, "Could not save the remote mapping (flash full?)");
                map_save_end(0);
                close(client_fd);
                return 1;
            }
            bt_route_send_all("reload_map");
        }
        /* the removals of 12.3 before the answer: a client that reads the devices next sees them */
        map_save_end(1);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/rf-mapping-save */
    if (strcmp(clean_path, "/api/rf-mapping-save") == 0 && strcmp(method, "POST") == 0) {
        if (!map_save_begin(client_fd)) return 1;
        if (body && body[0]) {
            int slot = query_slot(query, "slot", 1);
            cJSON *bj = cJSON_Parse(body);
            if (bj) {
                cJSON *js = cJSON_GetObjectItemCaseSensitive(bj, "slot");
                if (js && cJSON_IsNumber(js) && js->valueint >= 2 && js->valueint <= REMOTE_SLOT_MAX) slot = js->valueint;
                cJSON_Delete(bj);
            }
            char fname[64];
            snprintf(fname, sizeof(fname), "remote_slot%d_map.json", slot);
            system("mkdir -p /data/harmony 2>/dev/null");
            if (write_file_atomic(config_store_path(fname), body) != 0) {
                send_json_error(client_fd, 500, "Could not save the button mappings (flash full?)");
                map_save_end(0);
                close(client_fd);
                return 1;
            }
            char diff[128];
            snprintf(diff, sizeof(diff), "Remote Slot %d button mappings updated. Push settings to sync.", slot);
            mark_rf_sync_pending(slot, diff);
        }
        /* the removals of 12.3 before the answer: a client that reads the devices next sees them */
        map_save_end(1);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/rf-mapping-copy */
    if (strcmp(clean_path, "/api/rf-mapping-copy") == 0 && strcmp(method, "POST") == 0) {
        int from_slot = 1;
        int to_slot = 2;
        int copy_mappings = 1;
        int copy_settings = 0;
        int target_has_screen = -1; /* -1 = ask hub_rf (GET /api/rf/status "slots"[].has_screen) */
        from_slot = query_slot(query, "from", from_slot);
        to_slot = query_slot(query, "to", to_slot);
        if (body && body[0]) {
            cJSON *bj = cJSON_Parse(body);
            if (bj) {
                cJSON *jf = cJSON_GetObjectItemCaseSensitive(bj, "from");
                cJSON *jt = cJSON_GetObjectItemCaseSensitive(bj, "to");
                cJSON *jcm = cJSON_GetObjectItemCaseSensitive(bj, "copyMappings");
                cJSON *jcs = cJSON_GetObjectItemCaseSensitive(bj, "copySettings");
                cJSON *jts = cJSON_GetObjectItemCaseSensitive(bj, "targetHasScreen");
                if (jf && cJSON_IsNumber(jf) && jf->valueint >= 1 && jf->valueint <= REMOTE_SLOT_MAX) from_slot = jf->valueint;
                if (jt && cJSON_IsNumber(jt) && jt->valueint >= 1 && jt->valueint <= REMOTE_SLOT_MAX) to_slot = jt->valueint;
                if (jcm) copy_mappings = cJSON_IsTrue(jcm) || (cJSON_IsNumber(jcm) && jcm->valueint != 0);
                if (jcs) copy_settings = cJSON_IsTrue(jcs) || (cJSON_IsNumber(jcs) && jcs->valueint != 0);
                if (jts && cJSON_IsBool(jts)) target_has_screen = cJSON_IsTrue(jts) ? 1 : 0;
                cJSON_Delete(bj);
            }
        }
        if (target_has_screen < 0) {
            /* hub_rf knows the slot's remote: a Companion or Smart Control has no screen. A slot
             * it does not list (or no answer) counts as a screen remote. */
            target_has_screen = 1;
            cJSON *st = state_watch_fetch_rf_status();
            const cJSON *slots = st ? cJSON_GetObjectItemCaseSensitive(st, "slots") : NULL;
            const cJSON *sl;
            cJSON_ArrayForEach(sl, slots) {
                const cJSON *jn = cJSON_GetObjectItemCaseSensitive(sl, "slot");
                if (cJSON_IsNumber(jn) && jn->valueint == to_slot &&
                    cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(sl, "has_screen"))) target_has_screen = 0;
            }
            cJSON_Delete(st);
        }
        if (!copy_mappings && !copy_settings) {
            send_json_error(client_fd, 400, "Nothing selected to copy");
            close(client_fd);
            return 1;
        }
        /* the settings are those of a screen remote: a slot without a screen takes none */
        if (!copy_mappings && !target_has_screen) {
            send_json_error(client_fd, 400, "A remote without a screen has no settings to copy");
            close(client_fd);
            return 1;
        }
        /* the source's settings: a slot without any (empty, or a remote without a screen) has
         * none to copy, and defaults would overwrite the target's own */
        cJSON *src_cfg = NULL;
        if (copy_settings && target_has_screen) {
            char csrc[64];
            snprintf(csrc, sizeof(csrc), "remote_slot%d_config.json", from_slot);
            size_t clen = 0;
            char *ctext = read_file_text_alloc(config_store_path(csrc), 32768, &clen);
            src_cfg = ctext ? cJSON_Parse(ctext) : NULL;
            free(ctext);
            if (!src_cfg && !copy_mappings) {
                send_json_error(client_fd, 400, "The source slot has no remote settings to copy");
                close(client_fd);
                return 1;
            }
        }
        /* Take the write lock only after all input checks and the RF status fetch (up to 1.5 s),
         * right before writing the target slot files, and release it on every exit below. */
        if (!map_save_begin(client_fd)) {
            cJSON_Delete(src_cfg);
            return 1;
        }
        system("mkdir -p /data/harmony 2>/dev/null");
        int sanitized_screenless = 0;
        int copied_mappings = 0;
        int copied_settings = 0;
        if (copy_mappings) {
            char src_name[64], dst_name[64];
            snprintf(src_name, sizeof(src_name), "remote_slot%d_map.json", from_slot);
            snprintf(dst_name, sizeof(dst_name), "remote_slot%d_map.json", to_slot);
            size_t flen = 0;
            /* a source map the Hub does not load is not copied as an empty one */
            struct stat src_st;
            if (stat(config_store_path(src_name), &src_st) == 0 && src_st.st_size >= REMOTE_MAP_FILE_MAX) {
                cJSON_Delete(src_cfg);
                map_save_end(0);
                send_json_error(client_fd, 500, "The source slot's map is too large for the Hub to read");
                close(client_fd);
                return 1;
            }
            char *content = read_file_text_alloc(config_store_path(src_name), REMOTE_MAP_FILE_MAX - 1, &flen);
            if (!content && from_slot == 1) {
                content = read_file_text_alloc(config_store_path("elite_remote_map.json"), REMOTE_MAP_FILE_MAX - 1, &flen);
                if (!content && stat(config_store_path("elite_remote_map.json"), &src_st) == 0) {
                    /* there but not read (too large): not copied as an empty map either */
                    cJSON_Delete(src_cfg);
                    map_save_end(0);
                    send_json_error(client_fd, 500, "The source slot's map is too large for the Hub to read");
                    close(client_fd);
                    return 1;
                }
            }
            if (!content) {
                content = strdup("{\"activities\":{},\"devices\":{}}");
            }
            if (!content) {
                cJSON_Delete(src_cfg);
                map_save_end(0);
                send_json_error(client_fd, 500, "Failed to copy slot mapping");
                close(client_fd);
                return 1;
            }
            if (!target_has_screen) {
                cJSON *mj = cJSON_Parse(content);
                if (mj) {
                    static const char *const screen_only_act_keys[] = {
                        "screen_buttons", "favorites", "favoritesEnabled", "favoritesIconOnly", "numpadFirst", "startPage",
                        "deviceOrder", "navKeys", "SwipeUp", "SwipeDown", "SwipeLeft", "SwipeRight", "Tap", "icon", NULL
                    };
                    cJSON *acts = cJSON_GetObjectItemCaseSensitive(mj, "activities");
                    if (acts && cJSON_IsObject(acts)) {
                        cJSON *a = NULL;
                        cJSON_ArrayForEach(a, acts) {
                            if (!cJSON_IsObject(a)) continue;
                            for (int k = 0; screen_only_act_keys[k]; k++) {
                                cJSON_DeleteItemFromObjectCaseSensitive(a, screen_only_act_keys[k]);
                            }
                        }
                    }
                    cJSON_DeleteItemFromObjectCaseSensitive(mj, "devices");
                    cJSON_DeleteItemFromObjectCaseSensitive(mj, "deviceOrder"); /* the device list's order */
                    char *clean = cJSON_PrintUnformatted(mj);
                    cJSON_Delete(mj);
                    if (clean) {
                        free(content);
                        content = clean;
                        sanitized_screenless = 1;
                    }
                }
            }
            /* the copy without the screen keys is printed again (compact): a number written short in
             * the source (1e9) can come out longer */
            int too_big = strlen(content) >= REMOTE_MAP_FILE_MAX;
            int wrc = too_big ? -1 : write_file_atomic(config_store_path(dst_name), content);
            free(content);
            if (wrc != 0) {
                cJSON_Delete(src_cfg);
                map_save_end(0);
                if (too_big) send_json_error(client_fd, 413, "Mapping too large");
                else send_json_error(client_fd, 500, "Could not save the button mappings (flash full?)");
                close(client_fd);
                return 1;
            }
            copied_mappings = 1;
        }
        if (src_cfg) {
            char cdst[64];
            snprintf(cdst, sizeof(cdst), "remote_slot%d_config.json", to_slot);
            cJSON_DeleteItemFromObjectCaseSensitive(src_cfg, "slot");
            cJSON_AddNumberToObject(src_cfg, "slot", to_slot);
            char *out_cfg = cJSON_Print(src_cfg);
            cJSON_Delete(src_cfg);
            if (out_cfg) {
                int wrc = write_file_atomic(config_store_path(cdst), out_cfg);
                free(out_cfg);
                if (wrc != 0) {
                    map_save_end(copied_mappings);
                    send_json_error(client_fd, 500, "Could not save the remote settings (flash full?)");
                    close(client_fd);
                    return 1;
                }
                copied_settings = 1;
            }
        }
        char diff[160];
        snprintf(diff, sizeof(diff), "Remote Slot %d %s copied from Slot %d. Push settings to sync.",
                 to_slot,
                 (copied_mappings && copied_settings) ? "mappings and settings"
                     : (copied_settings ? "settings" : "button mappings"),
                 from_slot);
        mark_rf_sync_pending(to_slot, diff);
        /* the removals of 12.3 before the answer (only if mappings were overwritten) */
        map_save_end(copied_mappings);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddNumberToObject(resp, "from", from_slot);
        cJSON_AddNumberToObject(resp, "to", to_slot);
        cJSON_AddBoolToObject(resp, "copiedMappings", copied_mappings);
        cJSON_AddBoolToObject(resp, "copiedSettings", copied_settings);
        cJSON_AddBoolToObject(resp, "sanitizedForScreenless", sanitized_screenless);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/ui-remote-layout and POST /api/ui-remote-layout */
    if (strcmp(clean_path, "/api/ui-remote-layout") == 0) {
        if (strcmp(method, "POST") == 0) {
            if (body && body[0]) {
                system("mkdir -p /data/harmony 2>/dev/null");
                if (write_file_atomic(config_store_path("web_remote_layouts.json"), body) != 0) {
                    send_json_error(client_fd, 500, "Could not save the remote layouts (flash full?)");
                    close(client_fd);
                    return 1;
                }
            }
            cJSON *resp = cJSON_CreateObject();
            cJSON_AddBoolToObject(resp, "ok", 1);
            send_cjson_resp(client_fd, 200, resp);
            cJSON_Delete(resp);
            close(client_fd);
            return 1;
        } else if (strcmp(method, "GET") == 0) {
            size_t flen = 0;
            char *buf = read_file_text_alloc(config_store_path("web_remote_layouts.json"), REMOTE_MAP_FILE_MAX - 1, &flen);
            struct stat lst;
            if (!buf && stat(config_store_path("web_remote_layouts.json"), &lst) == 0 && lst.st_size >= REMOTE_MAP_FILE_MAX) {
                /* the size a save and a restore refuse: not served, and not the empty default
                 * either (a save of it would drop every layout) */
                char msg[224];
                snprintf(msg, sizeof(msg), "The stored remote layouts are %ld bytes: the Hub reads them below %d bytes "
                         "(export a backup, make that part smaller and restore it)",
                         (long)lst.st_size, REMOTE_MAP_FILE_MAX);
                send_json_error(client_fd, 500, msg);
                close(client_fd);
                return 1;
            }
            if (buf) {
                cJSON *mj = cJSON_Parse(buf);
                free(buf);
                if (mj) {
                    send_cjson_resp(client_fd, 200, mj);
                    cJSON_Delete(mj);
                    close(client_fd);
                    return 1;
                }
            }
            cJSON *def = cJSON_CreateObject();
            cJSON_AddBoolToObject(def, "ok", 1);
            cJSON_AddItemToObject(def, "layouts", cJSON_CreateObject());
            send_cjson_resp(client_fd, 200, def);
            cJSON_Delete(def);
            close(client_fd);
            return 1;
        }
    }

    /* Route: GET /api/bt-status */
    if (strcmp(clean_path, "/api/bt-status") == 0 && strcmp(method, "GET") == 0) {
        /* every adapter's hub_btstack in one object (bt_route_status_merged, docs/API.md 6.10) */
        cJSON *bj = bt_route_status_merged(NULL);
        if (bj) {
            bt_status_normalize(bj);
            send_cjson_resp(client_fd, 200, bj);
            cJSON_Delete(bj);
            close(client_fd);
            return 1;
        }
        int bt_running = is_proc_running("hub_btstack"); /* the pid file stays after a kill -9 */
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        cJSON_AddBoolToObject(st, "running", bt_running);
        cJSON_AddStringToObject(st, "state", bt_running ? "running" : "stopped");
        cJSON_AddBoolToObject(st, "connected", 0);
        cJSON_AddBoolToObject(st, "pairing", 0);
        cJSON_AddItemToObject(st, "hosts", cJSON_CreateArray());
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/bt/adapters (docs/API.md 6.10): the configured Bluetooth adapters with their
     * roles and the state of their hub_btstack, and the hciN the kernel has */
    if (strcmp(clean_path, "/api/bt/adapters") == 0 && strcmp(method, "GET") == 0) {
        bt_adapters_t cfg;
        bt_route_get(&cfg);
        cJSON *st = bt_adapters_to_json(&cfg);
        if (!st) {
            send_json_error(client_fd, 500, "out of memory");
            close(client_fd);
            return 1;
        }
        cJSON_AddBoolToObject(st, "ok", 1);
        cJSON_AddBoolToObject(st, "multi", bt_adapters_multi(&cfg));
        cJSON_AddBoolToObject(st, "configured", access(bt_route_file(), F_OK) == 0);
        cJSON *a = NULL;
        int i = 0;
        cJSON_ArrayForEach(a, cJSON_GetObjectItemCaseSensitive(st, "adapters")) {
            if (i >= cfg.n) break;
            cJSON *roles = cJSON_AddArrayToObject(a, "roles");
            for (int r = 0; r < BT_ROLE_COUNT; r++) {
                if (strcmp(bt_adapters_role_id(&cfg, (bt_role_t)r), cfg.a[i].id) == 0)
                    cJSON_AddItemToArray(roles, cJSON_CreateString(bt_role_name((bt_role_t)r)));
            }
            cJSON *bs = bt_route_status_of(cfg.a[i].id, NULL);
            const cJSON *pid = cJSON_GetObjectItemCaseSensitive(bs, "pid");
            int running = cJSON_IsNumber(pid) && pid->valueint > 0 && (kill((pid_t)pid->valueint, 0) == 0 || errno == EPERM);
            cJSON_AddBoolToObject(a, "running", running);
            static const char *const live[] = { "state", "manufacturer", NULL };
            for (int k = 0; live[k]; k++) {
                const cJSON *v = cJSON_GetObjectItemCaseSensitive(bs, live[k]);
                if (v) cJSON_AddItemToObject(a, live[k], cJSON_Duplicate(v, 1));
            }
            /* the controller's own address: "addr" of the status file, the configured one here */
            const cJSON *la = cJSON_GetObjectItemCaseSensitive(bs, "addr");
            if (la) cJSON_AddItemToObject(a, "local_addr", cJSON_Duplicate(la, 1));
            const cJSON *hci = cJSON_GetObjectItemCaseSensitive(bs, "hci");
            if (hci) cJSON_AddItemToObject(a, "hci_in_use", cJSON_Duplicate(hci, 1));
            cJSON_Delete(bs);
            i++;
        }
        /* what the kernel has: every hciN, with the adapter it is (by address, else by hciN) */
        cJSON *present = cJSON_AddArrayToObject(st, "present");
        /* a default adapter without addr and hci is the UART controller with other adapters, as
         * hub_btstack picks it (bt_instance.c), else hci0 */
        int implicit_dev = 0;
        if (bt_adapters_multi(&cfg)) {
            for (int dev = 0; dev < BT_HCI_DEV_MAX; dev++) {
                int bus = 0;
                if (bt_adapters_hci_info(dev, NULL, &bus, NULL) == 0 && bus == 3) {
                    implicit_dev = dev;
                    break;
                }
            }
        }
        for (int dev = 0; dev < BT_HCI_DEV_MAX; dev++) {
            char addr[18];
            int bus = 0, up = 0;
            if (bt_adapters_hci_info(dev, addr, &bus, &up) != 0) continue;
            cJSON *h = cJSON_CreateObject();
            char name[8];
            snprintf(name, sizeof(name), "hci%d", dev);
            cJSON_AddStringToObject(h, "hci", name);
            cJSON_AddStringToObject(h, "addr", addr);
            cJSON_AddStringToObject(h, "bus", bt_adapters_bus_name(bus));
            cJSON_AddBoolToObject(h, "up", up);
            const char *owner = NULL;
            for (int k = 0; k < cfg.n && !owner; k++) {
                int hci = cfg.a[k].hci_implicit ? implicit_dev : cfg.a[k].hci;
                if (cfg.a[k].addr[0] ? strcmp(cfg.a[k].addr, addr) == 0 : hci == dev) owner = cfg.a[k].id;
            }
            if (owner) cJSON_AddStringToObject(h, "adapter", owner);
            else cJSON_AddNullToObject(h, "adapter");
            cJSON_AddItemToArray(present, h);
        }
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/bt/adapters (docs/API.md 6.10, admin): saves bt_adapters.json. The
     * supervisor starts and stops each adapter's hub_btstack on the change; hub_daemon routes
     * by the new file at once. */
    if (strcmp(clean_path, "/api/bt/adapters") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        bt_adapters_t cfg;
        char err[160] = "";
        int bad = !cJSON_IsObject(params) || bt_adapters_parse(params, &cfg, err, sizeof(err)) != 0;
        cJSON_Delete(params);
        if (bad) {
            send_json_error(client_fd, 400, err[0] ? err : "the body must be the object of bt_adapters.json");
            close(client_fd);
            return 1;
        }
        cJSON *o = bt_adapters_to_json(&cfg);
        char *txt = o ? cJSON_Print(o) : NULL;
        int rc = txt ? write_file_atomic(bt_route_file(), txt) : -1;
        free(txt);
        if (rc != 0) {
            cJSON_Delete(o);
            send_json_error(client_fd, 500, "Could not save bt_adapters.json (flash full?)");
            close(client_fd);
            return 1;
        }
        printf("[*] Bluetooth adapters saved: %d adapter(s)\n", cfg.n);
        bt_route_reload();
        cJSON_AddBoolToObject(o, "ok", 1);
        send_cjson_resp(client_fd, 200, o);
        cJSON_Delete(o);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/services */
    if (strcmp(clean_path, "/api/services") == 0 && strcmp(method, "GET") == 0) {
        int rf_disabled = (access(config_store_path("rf_disabled.conf"), F_OK) == 0);
        int rf_running = is_proc_running("hub_rf");
        int bt_running = is_proc_running("hub_btstack"); /* the pid file stays after a kill -9 */

        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        cJSON_AddBoolToObject(st, "rf_enabled", !rf_disabled);
        cJSON_AddBoolToObject(st, "rf_running", rf_running);
        cJSON_AddBoolToObject(st, "bt_enabled", access(config_store_path("bt_disabled.conf"), F_OK) != 0);
        cJSON_AddBoolToObject(st, "bt_running", bt_running);
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/services/rf-toggle */
    if ((strcmp(clean_path, "/api/services/rf-toggle") == 0 || strcmp(clean_path, "/api/rf-toggle") == 0) && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        int enable = 0;
        if (params) {
            cJSON *item = cJSON_GetObjectItem(params, "enable");
            if (item) {
                if (cJSON_IsBool(item)) enable = cJSON_IsTrue(item);
                else if (cJSON_IsNumber(item)) enable = item->valueint;
                else if (cJSON_IsString(item)) enable = (atoi(item->valuestring) != 0 || strcmp(item->valuestring, "true") == 0 || strcmp(item->valuestring, "1") == 0);
            }
            cJSON_Delete(params);
        }
        if (enable) {
            unlink(config_store_path("rf_disabled.conf"));
            system("killall -9 hub_rf 2>/dev/null; /data/harmony/bin/hub_rf &");
        } else {
            if (write_file_content(config_store_path("rf_disabled.conf"), "1\n") != 0) {
                send_json_error(client_fd, 500, "Could not save the RF setting (flash full?)");
                close(client_fd);
                return 1;
            }
            system("killall -9 hub_rf 2>/dev/null");
        }
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        cJSON_AddBoolToObject(st, "rf_enabled", enable);
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/services/bt-toggle */
    if ((strcmp(clean_path, "/api/services/bt-toggle") == 0 || strcmp(clean_path, "/api/bt-toggle") == 0) && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        int enable = 0;
        if (params) {
            cJSON *item = cJSON_GetObjectItem(params, "enable");
            if (item) {
                if (cJSON_IsBool(item)) enable = cJSON_IsTrue(item);
                else if (cJSON_IsNumber(item)) enable = item->valueint;
                else if (cJSON_IsString(item)) enable = (atoi(item->valuestring) != 0 || strcmp(item->valuestring, "true") == 0 || strcmp(item->valuestring, "1") == 0);
            }
            cJSON_Delete(params);
        }
        /* The flag tells the init.sh supervisor to keep hub_btstack stopped. Without it the
         * supervisor started hub_btstack again 5 s after it was killed, so "off" never lasted;
         * "on" started a second copy outside the supervisor. Now the supervisor starts it. */
        if (enable) {
            unlink(config_store_path("bt_disabled.conf"));
        } else {
            if (write_file_content(config_store_path("bt_disabled.conf"), "1\n") != 0) {
                send_json_error(client_fd, 500, "Could not save the Bluetooth setting");
                close(client_fd);
                return 1;
            }
            system("killall -9 hub_btstack 2>/dev/null");
        }
        /* bt_running is the process now, not the request: after "on" the supervisor starts
         * hub_btstack within about 5 s, so it is usually still false here */
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        cJSON_AddBoolToObject(st, "bt_enabled", enable);
        cJSON_AddBoolToObject(st, "bt_running", enable ? is_proc_running("hub_btstack") : 0);
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/bt-classic-input {"action": "pair"} or {"action": "forget"}: a Classic HID
     * remote control as a Hub input (hub_btstack bt_classic_input.c). "pair" needs a running
     * classic-hid-input-v1 remote input plugin and runs an inquiry using the plugin's pairing
     * metadata. GET /api/bt-status shows it as "classic_input". Admin only, like /api/bt-pairing. */
    if (strcmp(clean_path, "/api/bt-classic-input") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        cJSON *ja = params ? cJSON_GetObjectItem(params, "action") : NULL;
        const char *cmd = NULL;
        if (cJSON_IsString(ja) && strcmp(ja->valuestring, "pair") == 0) cmd = "classic_input_pair\n";
        else if (cJSON_IsString(ja) && strcmp(ja->valuestring, "forget") == 0) cmd = "classic_input_forget\n";
        int forget = cmd && strcmp(cmd, "classic_input_forget\n") == 0;
        cJSON_Delete(params);
        if (!cmd) {
            send_json_error(client_fd, 400, "action must be \"pair\" or \"forget\"");
            close(client_fd);
            return 1;
        }
        if (!is_proc_running("hub_btstack")) {
            send_json_error(client_fd, 503, "Bluetooth is off");
            close(client_fd);
            return 1;
        }
        char input_plugin[64];
        if (!forget && !plugin_mgr_classic_input(input_plugin, sizeof(input_plugin))) {
            send_json_error(client_fd, 409, "Install and turn on a Classic HID remote input plugin before pairing");
            close(client_fd);
            return 1;
        }
        /* pair on the hid_host adapter (Classic Bluetooth); forget on every one (docs/API.md 6.10) */
        int took = 0;
        bt_inst_id_t ids[BT_ADAPTERS_MAX];
        if (forget) {
            int n_inst = bt_route_instances(ids);
            for (int i = 0; i < n_inst; i++) took += hub_send_btstack_cmd_live_to(ids[i], cmd) == 0;
        } else {
            bt_route_role(BT_ROLE_HID_HOST, ids[0]);
            took = hub_send_btstack_cmd_live_to(ids[0], cmd) == 0;
        }
        if (!took) {
            send_json_error(client_fd, 500, "Could not reach hub_btstack");
            close(client_fd);
            return 1;
        }
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        cJSON_AddStringToObject(st, "action", forget ? "forget" : "pair");
        cJSON_AddStringToObject(st, "message", forget ? "Classic HID input forgotten"
                                : "Looking for a remote in pairing mode for about 10 s");
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/bt-pairing {"enable", "name", "deviceId", "profile", "pages"}: profile
     * "keyboard" (default) or "ps3" (the Hub pairs as Sony's BD Remote Control, for a PlayStation
     * 3); pages: what a keyboard host gets, of "keyboard", "media", "mouse" (default all) */
    if (strcmp(clean_path, "/api/bt-pairing") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body), *out = NULL;
        int code = bt_pairing_request(params, &out);
        cJSON_Delete(params);
        send_cjson_resp(client_fd, code, out);
        cJSON_Delete(out);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/bt-pairing-pin {"pin": "842631"} or {"cancel": true}: the code a host shows
     * while it pairs the Hub (legacy PIN pairing, e.g. a PlayStation 3 registering a keyboard).
     * hub_btstack answers a host's first PIN request with 0000; a host that refuses it is asked
     * again on its next try, and GET /api/bt-status then shows pin.state "waiting" until this
     * route answers, cancels, or 25 s pass. Admin only, like /api/bt-pairing. */
    if (strcmp(clean_path, "/api/bt-pairing-pin") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body), *out = NULL;
        int code = bt_pairing_pin_request(params, &out);
        cJSON_Delete(params);
        send_cjson_resp(client_fd, code, out);
        cJSON_Delete(out);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/bt-connect {"bdaddr", "pages"}: pages (bt_pages_param) sets what that
     * keyboard-profile host gets from now on */
    if (strcmp(clean_path, "/api/bt-connect") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        char bdaddr[32] = {0};
        char pages[24] = "";
        int pages_bits = 7, pages_rc = 0;
        if (params) {
            cJSON *ja = cJSON_GetObjectItem(params, "bdaddr");
            if (ja && cJSON_IsString(ja)) strncpy(bdaddr, ja->valuestring, sizeof(bdaddr) - 1);
            pages_rc = bt_pages_param(params, pages, sizeof(pages), &pages_bits);
            cJSON_Delete(params);
        }
        if (pages_rc < 0) {
            send_json_error(client_fd, 400, "pages must be a non-empty array of \"keyboard\", \"media\", \"mouse\"");
            close(client_fd);
            return 1;
        }
        if (pages_rc > 0 && !bdaddr[0]) {
            send_json_error(client_fd, 400, "pages needs bdaddr");
            close(client_fd);
            return 1;
        }
        if (bdaddr[0] && !hub_valid_bdaddr(bdaddr)) {
            /* hub_btstack took an address it could not read as "every host" */
            send_json_error(client_fd, 400, "bdaddr must be a Bluetooth address (XX:XX:XX:XX:XX:XX)");
            close(client_fd);
            return 1;
        }
        char pipe_cmd[128];
        if (bdaddr[0] && pages_rc > 0) snprintf(pipe_cmd, sizeof(pipe_cmd), "connect_host %s pages=%s\n", bdaddr, pages);
        else if (bdaddr[0]) snprintf(pipe_cmd, sizeof(pipe_cmd), "connect_host %s\n", bdaddr);
        else snprintf(pipe_cmd, sizeof(pipe_cmd), "connect_host\n");
        if (bdaddr[0]) {
            bt_inst_id_t inst;
            host_bt_inst(bdaddr, inst);
            hub_send_btstack_cmd_to(inst, pipe_cmd);
        } else {
            bt_route_send_all(pipe_cmd); /* every host of every adapter */
        }
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/bt-disconnect */
    if (strcmp(clean_path, "/api/bt-disconnect") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        char bdaddr[32] = {0};
        if (params) {
            cJSON *ja = cJSON_GetObjectItem(params, "bdaddr");
            if (ja && cJSON_IsString(ja)) strncpy(bdaddr, ja->valuestring, sizeof(bdaddr) - 1);
            cJSON_Delete(params);
        }
        if (bdaddr[0] && !hub_valid_bdaddr(bdaddr)) {
            /* hub_btstack took an address it could not read as "every host" */
            send_json_error(client_fd, 400, "bdaddr must be a Bluetooth address (XX:XX:XX:XX:XX:XX)");
            close(client_fd);
            return 1;
        }
        char pipe_cmd[128];
        if (bdaddr[0]) snprintf(pipe_cmd, sizeof(pipe_cmd), "disconnect_host %s\n", bdaddr);
        else snprintf(pipe_cmd, sizeof(pipe_cmd), "disconnect_host\n");
        if (bdaddr[0]) {
            bt_inst_id_t inst;
            host_bt_inst(bdaddr, inst);
            hub_send_btstack_cmd_to(inst, pipe_cmd);
        } else {
            bt_route_send_all(pipe_cmd);
        }
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/bt-forget-host {"addr": "XX:XX:XX:XX:XX:XX"}: remove a paired Bluetooth host
     * for good. The devices linked to it lose their link (devices.json, through the store), the
     * default host file goes when it names it, then hub_btstack drops its link key, closes its
     * link and forgets it (host_forget). Admin only: not in the user role's list. */
    if (strcmp(clean_path, "/api/bt-forget-host") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        char addr[32] = {0};
        if (params) {
            cJSON *ja = cJSON_GetObjectItem(params, "addr");
            if (!ja) ja = cJSON_GetObjectItem(params, "bdaddr");
            if (ja && cJSON_IsString(ja)) strncpy(addr, ja->valuestring, sizeof(addr) - 1);
            cJSON_Delete(params);
        }
        if (!hub_valid_bdaddr(addr) || strcmp(addr, "00:00:00:00:00:00") == 0) {
            send_json_error(client_fd, 400, "addr must be a Bluetooth address (XX:XX:XX:XX:XX:XX)");
            close(client_fd);
            return 1;
        }
        for (char *c = addr; *c; c++) *c = (char)toupper((unsigned char)*c);
        /* the link key lives in hub_btstack: without it the host would stay paired, so nothing
         * is changed while it is not running */
        if (!is_proc_running("hub_btstack")) {
            send_json_error(client_fd, 503, "Bluetooth is off: turn it on to forget a host");
            close(client_fd);
            return 1;
        }
        int cleared = 0, save_failed = 0;
        if (config_store_lock_for_write() != 0) {
            /* a Home Assistant catalog is being applied (API.md 12.1) */
            send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
            close(client_fd);
            return 1;
        }
        cJSON *root = config_store_devices_copy();
        cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
        cJSON *dev_item = NULL;
        if (devs && cJSON_IsArray(devs)) {
            cJSON_ArrayForEach(dev_item, devs) {
                int linked = 0;
                const char *keys[] = {"bdaddr", "btHost"};
                for (int k = 0; k < 2; k++) {
                    cJSON *ja = cJSON_GetObjectItemCaseSensitive(dev_item, keys[k]);
                    if (ja && cJSON_IsString(ja) && strcasecmp(ja->valuestring, addr) == 0) linked = 1;
                }
                if (linked) {
                    cJSON_DeleteItemFromObjectCaseSensitive(dev_item, "bdaddr");
                    cJSON_DeleteItemFromObjectCaseSensitive(dev_item, "btHost");
                    cleared++;
                }
            }
        }
        if (cleared > 0) {
            if ((save_failed = config_store_save_devices(root)) == 0) root = NULL;
        }
        cJSON_Delete(root); /* NULL once the store took it */
        config_store_unlock();
        if (save_failed) {
            char msg[192];
            snprintf(msg, sizeof(msg), "%s Host not forgotten.", config_store_save_error(save_failed, "devices"));
            send_json_error(client_fd, config_store_save_http_code(save_failed), msg);
            close(client_fd);
            return 1;
        }
        /* bthid_host_target: "bdaddr=XX:..." (hub_btstack's), the default host of devices
         * without their own */
        /* one per adapter (bt_route.h): the host may be paired with any of them */
        bt_inst_id_t ids[BT_ADAPTERS_MAX];
        int n_inst = bt_route_instances(ids);
        int default_cleared = 0;
        for (int i = 0; i < n_inst; i++) {
            char host_path[256];
            if (bt_instance_is_default(ids[i])) snprintf(host_path, sizeof(host_path), "%s", config_store_path("bthid_host_target"));
            else if (bt_instance_path(host_path, sizeof(host_path), ids[i], "/data/harmony/bthid_host_target") != 0) continue;
            FILE *hf = fopen(host_path, "r");
            if (!hf) continue;
            char line[128];
            int match = 0;
            while (fgets(line, sizeof(line), hf)) {
                const char *v = strncmp(line, "bdaddr=", 7) == 0 ? line + 7 : line;
                if (strncasecmp(v, addr, 17) == 0) match = 1;
            }
            fclose(hf);
            if (match && unlink(host_path) == 0) default_cleared = 1;
        }
        /* Straight to each running hub_btstack: the file fallback of hub_send_btstack_cmd() is
         * dropped when hub_btstack starts more than 10 s later, and the key would stay. */
        char pipe_cmd[64];
        snprintf(pipe_cmd, sizeof(pipe_cmd), "host_forget %s\n", addr);
        int took = 0;
        for (int i = 0; i < n_inst; i++) took += hub_send_btstack_cmd_live_to(ids[i], pipe_cmd) == 0;
        if (!took) {
            send_json_error(client_fd, 500, "hub_btstack did not take the command: the link key is kept, try again");
            close(client_fd);
            return 1;
        }
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", 1);
        cJSON_AddStringToObject(st, "addr", addr);
        cJSON_AddNumberToObject(st, "devices_cleared", cleared);
        cJSON_AddBoolToObject(st, "default_host_cleared", default_cleared);
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/bt-link-device */
    if (strcmp(clean_path, "/api/bt-link-device") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        char dev_id[64] = {0};
        char bdaddr[32] = {0};
        if (params) {
            cJSON *jd = cJSON_GetObjectItem(params, "deviceId");
            if (!jd) jd = cJSON_GetObjectItem(params, "id");
            if (jd) {
                if (cJSON_IsString(jd)) strncpy(dev_id, jd->valuestring, sizeof(dev_id) - 1);
                else if (cJSON_IsNumber(jd)) snprintf(dev_id, sizeof(dev_id), "%ld", (long)jd->valuedouble);
            }
            cJSON *ja = cJSON_GetObjectItem(params, "bdaddr");
            if (ja && cJSON_IsString(ja)) strncpy(bdaddr, ja->valuestring, sizeof(bdaddr) - 1);
            cJSON_Delete(params);
        }
        if (bdaddr[0] && !hub_valid_bdaddr(bdaddr)) {
            /* stored in devices.json and put in front of every key of the device */
            send_json_error(client_fd, 400, "bdaddr must be a Bluetooth address (XX:XX:XX:XX:XX:XX)");
            close(client_fd);
            return 1;
        }
        if (!dev_id[0]) {
            send_json_error(client_fd, 400, "deviceId required");
            close(client_fd);
            return 1;
        }
        /* found: no such device is 404, a failed save 500 (413: devices.json would be too large).
         * hub_btstack sends a link again after any answer but 200 and 404/400/413: it used to see
         * {"ok":false} for both. */
        int success = 0, found = 0, save_rc = 0;
        {
            if (config_store_lock_for_write() != 0) {
                /* a Home Assistant catalog is being applied (API.md 12.1): hub_btstack sends the
                 * link again */
                send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
                close(client_fd);
                return 1;
            }
            cJSON *root = config_store_devices_copy();
            if (root) {
                cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
                if (devs && cJSON_IsArray(devs)) {
                    cJSON *dev_item = NULL;
                    cJSON_ArrayForEach(dev_item, devs) {
                        cJSON *jid = cJSON_GetObjectItemCaseSensitive(dev_item, "id");
                        char d_id_str[32] = {0};
                        if (jid && cJSON_IsNumber(jid)) snprintf(d_id_str, sizeof(d_id_str), "%ld", (long)jid->valuedouble);
                        else if (jid && cJSON_IsString(jid)) strncpy(d_id_str, jid->valuestring, sizeof(d_id_str) - 1);
                        if (strcmp(d_id_str, dev_id) == 0) {
                            cJSON_DeleteItemFromObjectCaseSensitive(dev_item, "btHost");
                            cJSON_DeleteItemFromObjectCaseSensitive(dev_item, "bdaddr");
                            if (bdaddr[0]) {
                                cJSON_AddStringToObject(dev_item, "bdaddr", bdaddr);
                            }
                            found = 1;
                            if ((save_rc = config_store_save_devices(root)) == 0) {
                                root = NULL;
                                success = 1;
                            }
                            break;
                        }
                    }
                }
                cJSON_Delete(root); /* NULL once the store took it */
            }
            config_store_unlock();
        }
        if (!found || !success) {
            send_json_error(client_fd, found ? config_store_save_http_code(save_rc) : 404,
                            found ? config_store_save_error(save_rc, "devices") : "no device with that id");
            close(client_fd);
            return 1;
        }
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", success);
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/bt-mouse or /api/v1/bt/mouse */
    if ((strcmp(clean_path, "/api/bt-mouse") == 0 || strcmp(clean_path, "/api/v1/bt/mouse") == 0) && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        int dx = 0, dy = 0, buttons = 0, wheel = 0;
        char action[32] = {0};
        char button[32] = {0};
        char target[32] = {0};
        if (params) {
            cJSON *j_dx = cJSON_GetObjectItem(params, "dx");
            if (j_dx && cJSON_IsNumber(j_dx)) dx = j_dx->valueint;
            cJSON *j_dy = cJSON_GetObjectItem(params, "dy");
            if (j_dy && cJSON_IsNumber(j_dy)) dy = j_dy->valueint;
            cJSON *j_btn = cJSON_GetObjectItem(params, "buttons");
            if (j_btn && cJSON_IsNumber(j_btn)) buttons = j_btn->valueint;
            cJSON *j_wh = cJSON_GetObjectItem(params, "wheel");
            if (j_wh && cJSON_IsNumber(j_wh)) wheel = j_wh->valueint;
            cJSON *j_act = cJSON_GetObjectItem(params, "action");
            if (j_act && cJSON_IsString(j_act)) strncpy(action, j_act->valuestring, sizeof(action) - 1);
            cJSON *j_bname = cJSON_GetObjectItem(params, "button");
            if (j_bname && cJSON_IsString(j_bname)) strncpy(button, j_bname->valuestring, sizeof(button) - 1);
            cJSON *j_tgt = cJSON_GetObjectItem(params, "target");
            if (j_tgt && cJSON_IsString(j_tgt)) strncpy(target, j_tgt->valuestring, sizeof(target) - 1);
            cJSON_Delete(params);
        }
        /* target and button go into the hub_btstack command channel, one command per line:
         * only a Bluetooth address and a plain button name are accepted */
        int bad = (target[0] && !hub_valid_bdaddr(target));
        for (const char *c = button; *c && !bad; c++) {
            if (!isalpha((unsigned char)*c)) bad = 1;
        }
        if (bad) {
            send_json_error(client_fd, 400, "target must be a Bluetooth address and button a name");
            close(client_fd);
            return 1;
        }
        char pipe_cmd[128];
        if (strcasecmp(action, "click") == 0) {
            const char *b = button[0] ? button : "left";
            snprintf(pipe_cmd, sizeof(pipe_cmd), "MOUSE_CLICK %s\n", b);
        } else if (strcasecmp(action, "down") == 0) {
            const char *b = button[0] ? button : "left";
            snprintf(pipe_cmd, sizeof(pipe_cmd), "MOUSE_DOWN %s\n", b);
        } else if (strcasecmp(action, "up") == 0) {
            const char *b = button[0] ? button : "left";
            snprintf(pipe_cmd, sizeof(pipe_cmd), "MOUSE_UP %s\n", b);
        } else if (strcasecmp(action, "wheel") == 0) {
            snprintf(pipe_cmd, sizeof(pipe_cmd), "MOUSE_WHEEL %d\n", wheel);
        } else {
            snprintf(pipe_cmd, sizeof(pipe_cmd), "MOUSE %d %d %d %d\n", buttons, dx, dy, wheel);
        }
        bt_inst_id_t inst;
        host_bt_inst(target, inst);
        int ok = hub_bt_pipe_send_to(inst, target, pipe_cmd);
        cJSON *st = cJSON_CreateObject();
        cJSON_AddBoolToObject(st, "ok", ok);
        send_cjson_resp(client_fd, 200, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/bt/reconnect or POST /bt/reconnect */
    if ((strcmp(clean_path, "/api/bt/reconnect") == 0 || strcmp(clean_path, "/bt/reconnect") == 0) && strcmp(method, "POST") == 0) {
        cJSON *p = body ? parse_request_params(body) : NULL;
        char tgt[64] = {0};
        int dur = 30;
        int dly = 0;
        if (p) {
            cJSON *jt = cJSON_GetObjectItemCaseSensitive(p, "target");
            if (!jt) jt = cJSON_GetObjectItemCaseSensitive(p, "bdaddr");
            if (!jt) jt = cJSON_GetObjectItemCaseSensitive(p, "deviceId");
            if (jt && cJSON_IsString(jt) && jt->valuestring) strncpy(tgt, jt->valuestring, sizeof(tgt) - 1);

            cJSON *jdur = cJSON_GetObjectItemCaseSensitive(p, "duration");
            if (jdur && cJSON_IsNumber(jdur) && jdur->valueint > 0) dur = jdur->valueint;

            cJSON *jdly = cJSON_GetObjectItemCaseSensitive(p, "delay");
            if (jdly && cJSON_IsNumber(jdly) && jdly->valueint >= 0) dly = jdly->valueint;
            cJSON_Delete(p);
        }
        /* target goes into a shell command line and into the hub_btstack command channel:
         * only a Bluetooth address (XX:XX:XX:XX:XX:XX) or nothing is accepted. */
        if (tgt[0] && !hub_valid_bdaddr(tgt)) {
            send_json_error(client_fd, 400, "target must be a Bluetooth address (XX:XX:XX:XX:XX:XX)");
            close(client_fd);
            return 1;
        }
        if (dur > 3600) dur = 3600;
        if (dly > 3600) dly = 3600;
        /* the hub_btstack of the host's adapter; no target: the HID host role's default host */
        bt_inst_id_t inst;
        if (tgt[0]) host_bt_inst(tgt, inst);
        else bt_route_role(BT_ROLE_HID_HOST, inst);
        char sh_cmd[256];
        if (tgt[0]) {
            snprintf(sh_cmd, sizeof(sh_cmd), "/data/harmony/bt_reconnect.sh %s %d %d %s >/dev/null 2>&1 &",
                     tgt, dur, dly, inst);
        } else {
            snprintf(sh_cmd, sizeof(sh_cmd), "/data/harmony/bt_reconnect.sh \"\" %d %d %s >/dev/null 2>&1 &",
                     dur, dly, inst);
        }
        system(sh_cmd);
        if (dly == 0) {
            char cmd[128];
            if (tgt[0]) snprintf(cmd, sizeof(cmd), "connect_host %s %d\n", tgt, dur);
            else snprintf(cmd, sizeof(cmd), "connect_host %d\n", dur);
            hub_send_btstack_cmd_to(inst, cmd);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "message", "Bluetooth reconnect triggered");
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    return 0;
}

void http_api_remotes_button_event(int slot, const char *button, const char *action, const char *source,
                                   const char *device_id, const char *command) {
    cJSON *ev = cJSON_CreateObject();
    if (!ev) return;
    if (slot > 0) cJSON_AddNumberToObject(ev, "slot", slot);
    cJSON_AddStringToObject(ev, "button", button);
    cJSON_AddStringToObject(ev, "action", action);
    cJSON_AddStringToObject(ev, "source", source);
    if (device_id && device_id[0]) cJSON_AddStringToObject(ev, "deviceId", device_id);
    if (command && command[0]) cJSON_AddStringToObject(ev, "command", command);
    hub_events_emit(HUB_EV_BUTTON, ev);
}

/* ---- Key channel from hub_rf (hub_key_channel.h) ----
 * One thread reads the datagrams in the order hub_rf sent them and runs each to the end before
 * the next: a release can no longer pass its press, and a stall of the main loop or a full HTTP
 * worker pool no longer loses or delays keys. */
static int s_key_fd = -1;

static uint64_t key_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void key_copy_str(cJSON *o, const char *name, char *out, size_t len) {
    cJSON *j = cJSON_GetObjectItemCaseSensitive(o, name);
    if (j && cJSON_IsString(j) && j->valuestring) snprintf(out, len, "%s", j->valuestring);
}

/* ---- the inbox of codes learned on screen remotes ---- */

#define IR_LEARNED_FILE "/data/harmony/learned_ir.json"
#define IR_LEARNED_MAX 20          /* the newest ones are kept */
#define IR_LEARNED_CODE_MAX 16384  /* hub_rf's limit too (rf_ir_push.c) */

static pthread_mutex_t s_ir_learned_lock = PTHREAD_MUTEX_INITIALIZER;

/* The inbox, an array (newest first); an empty one when the file is missing or broken */
static cJSON *ir_learned_load(void) {
    cJSON *a = NULL;
    FILE *f = fopen(IR_LEARNED_FILE, "r");
    if (f) {
        /* sized by the file, at most the newest IR_LEARNED_MAX codes of the longest kind */
        struct stat st;
        size_t cap = IR_LEARNED_MAX * (IR_LEARNED_CODE_MAX + 256);
        size_t want = fstat(fileno(f), &st) == 0 && st.st_size > 0 && (size_t)st.st_size < cap ? (size_t)st.st_size : cap;
        char *buf = malloc(want + 1);
        if (buf) {
            size_t n = fread(buf, 1, want, f);
            buf[n] = '\0';
            a = cJSON_Parse(buf);
            free(buf);
        }
        fclose(f);
    }
    if (!cJSON_IsArray(a)) {
        cJSON_Delete(a);
        a = cJSON_CreateArray();
    }
    return a;
}

static int ir_learned_save(const cJSON *a) {
    char *txt = cJSON_PrintUnformatted(a);
    if (!txt) return -1;
    int rc = atomic_file_write_str(IR_LEARNED_FILE, txt);
    free(txt);
    return rc;
}

/* A learned raw code: F<carrier hex> then P<hex> and S<hex> parts, nothing else */
static int ir_learned_code_ok(const char *c) {
    if (!c || (c[0] != 'F' && c[0] != 'f')) return 0;
    size_t len = strlen(c);
    if (len < 4 || len > IR_LEARNED_CODE_MAX) return 0;
    int parts = 0;
    for (size_t i = 1; i < len; i++) {
        char ch = c[i];
        if (ch == 'P' || ch == 'p' || ch == 'S' || ch == 's') parts++;
        else if (!isxdigit((unsigned char)ch)) return 0;
    }
    return parts >= 2;
}

static int ir_learned_route(int client_fd, const char *method, const char *clean_path, const char *body) {
    if (strcmp(method, "POST") == 0 && clean_path[15] == '\0') {
        char cip[64] = {0};
        get_client_ip(client_fd, cip, sizeof(cip));
        if (strcmp(cip, "127.0.0.1") != 0 && strcmp(cip, "::1") != 0 && strcmp(cip, "::ffff:127.0.0.1") != 0) {
            send_json_error(client_fd, 403, "loopback only");
            return 1;
        }
        cJSON *bj = (body && body[0]) ? cJSON_Parse(body) : NULL;
        const cJSON *jc = cJSON_GetObjectItemCaseSensitive(bj, "code");
        const cJSON *js = cJSON_GetObjectItemCaseSensitive(bj, "slot");
        if (!cJSON_IsString(jc) || !ir_learned_code_ok(jc->valuestring) || !cJSON_IsNumber(js) ||
            js->valueint < 1 || js->valueint > REMOTE_SLOT_MAX) {
            cJSON_Delete(bj);
            send_json_error(client_fd, 400, "slot 1..6 and a learned raw code required");
            return 1;
        }
        struct timeval tv;
        gettimeofday(&tv, NULL);
        char id[32];
        snprintf(id, sizeof(id), "l%llx", (unsigned long long)tv.tv_sec * 1000ULL + (unsigned long long)(tv.tv_usec / 1000));
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "id", id);
        int slot = js->valueint;
        cJSON_AddNumberToObject(e, "slot", slot);
        cJSON_AddNumberToObject(e, "learnedAt", (double)tv.tv_sec);
        cJSON_AddStringToObject(e, "code", jc->valuestring);
        cJSON_Delete(bj);
        pthread_mutex_lock(&s_ir_learned_lock);
        cJSON *a = ir_learned_load();
        cJSON_InsertItemInArray(a, 0, e);
        while (cJSON_GetArraySize(a) > IR_LEARNED_MAX) cJSON_DeleteItemFromArray(a, cJSON_GetArraySize(a) - 1);
        int rc = ir_learned_save(a);
        cJSON_Delete(a);
        pthread_mutex_unlock(&s_ir_learned_lock);
        if (rc != 0) {
            send_json_error(client_fd, 500, "could not save the learned code");
            return 1;
        }
        /* the event carries the id and slot, not the code: GET /api/ir-learned has it */
        cJSON *ev = cJSON_CreateObject();
        if (ev) {
            cJSON_AddStringToObject(ev, "id", id);
            cJSON_AddNumberToObject(ev, "slot", slot);
        }
        if (ev) hub_events_emit(HUB_EV_IR_LEARNED, ev);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddStringToObject(resp, "id", id);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        return 1;
    }
    if (strcmp(method, "GET") == 0 && clean_path[15] == '\0') {
        pthread_mutex_lock(&s_ir_learned_lock);
        cJSON *a = ir_learned_load();
        pthread_mutex_unlock(&s_ir_learned_lock);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddItemToObject(resp, "codes", a);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        return 1;
    }
    if (strcmp(method, "DELETE") == 0 && clean_path[15] == '/' && clean_path[16]) {
        const char *id = clean_path + 16;
        pthread_mutex_lock(&s_ir_learned_lock);
        cJSON *a = ir_learned_load();
        int found = 0;
        for (int i = cJSON_GetArraySize(a) - 1; i >= 0; i--) {
            const cJSON *jid = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(a, i), "id");
            if (cJSON_IsString(jid) && strcmp(jid->valuestring, id) == 0) {
                cJSON_DeleteItemFromArray(a, i);
                found = 1;
            }
        }
        int rc = found ? ir_learned_save(a) : 0;
        cJSON_Delete(a);
        pthread_mutex_unlock(&s_ir_learned_lock);
        if (!found) send_json_error(client_fd, 404, "no learned code with this id");
        else if (rc != 0) send_json_error(client_fd, 500, "could not save the inbox");
        else {
            cJSON *resp = cJSON_CreateObject();
            cJSON_AddBoolToObject(resp, "ok", 1);
            send_cjson_resp(client_fd, 200, resp);
            cJSON_Delete(resp);
        }
        return 1;
    }
    send_json_error(client_fd, 405, "GET /api/ir-learned, DELETE /api/ir-learned/<id>");
    return 1;
}

static void key_channel_handle(const char *msg) {
    static uint32_t s_last_seq = 0;
    cJSON *o = cJSON_Parse(msg);
    if (!o) return;
    char button[64] = {0}, action[16] = {0}, dev[64] = {0}, cmd[128] = {0}, cmd_id[32] = {0}, tr[16] = {0}, plug[64] = {0}, press_type[16] = {0};
    key_copy_str(o, "button", button, sizeof(button));
    key_copy_str(o, "action", action, sizeof(action));
    key_copy_str(o, "deviceId", dev, sizeof(dev));
    key_copy_str(o, "command", cmd, sizeof(cmd));
    key_copy_str(o, "commandId", cmd_id, sizeof(cmd_id));
    key_copy_str(o, "transport", tr, sizeof(tr));
    key_copy_str(o, "plugin", plug, sizeof(plug));
    key_copy_str(o, "pressType", press_type, sizeof(press_type));
    cJSON *j = cJSON_GetObjectItemCaseSensitive(o, "seq");
    uint32_t seq = (j && cJSON_IsNumber(j)) ? (uint32_t)j->valuedouble : 0;
    j = cJSON_GetObjectItemCaseSensitive(o, "ts");
    uint64_t ts = (j && cJSON_IsNumber(j) && j->valuedouble > 0) ? (uint64_t)j->valuedouble : 0;
    j = cJSON_GetObjectItemCaseSensitive(o, "dts");
    uint64_t dts = (j && cJSON_IsNumber(j) && j->valuedouble > 0) ? (uint64_t)j->valuedouble : 0;
    j = cJSON_GetObjectItemCaseSensitive(o, "kts");
    uint64_t kts = (j && cJSON_IsNumber(j) && j->valuedouble > 0) ? (uint64_t)j->valuedouble : 0;
    j = cJSON_GetObjectItemCaseSensitive(o, "kd");
    int disambig = (j && (cJSON_IsTrue(j) || (cJSON_IsNumber(j) && j->valueint != 0))) ? 1 : 0;
    j = cJSON_GetObjectItemCaseSensitive(o, "slot");
    int slot = (j && cJSON_IsNumber(j) && j->valueint >= 1 && j->valueint <= REMOTE_SLOT_MAX) ? j->valueint : 1;
    /* the remote sent the key's IR code itself (RF_FLAG_IR_SENT): "RF remote" is done, the Hub's
     * outputs follow its toggle bit */
    j = cJSON_GetObjectItemCaseSensitive(o, "irSent");
    int ir_sent = cJSON_IsTrue(j) ? 1 : 0;
    j = cJSON_GetObjectItemCaseSensitive(o, "irToggle");
    int ir_toggle = (ir_sent && cJSON_IsNumber(j)) ? (j->valueint ? 1 : 0) : -1;
    j = cJSON_GetObjectItemCaseSensitive(o, "buttonEvent");
    int btn_event = (j && (cJSON_IsTrue(j) || (cJSON_IsNumber(j) && j->valueint != 0))) ? 1 : 0;
    j = cJSON_GetObjectItemCaseSensitive(o, "screenButton");
    int screen_btn = (j && cJSON_IsNumber(j) && j->valueint >= 0) ? j->valueint : -1;
    /* the binding's fixed value of a Home Assistant slider or select (12.4): a number or a text,
     * kept until the send is done */
    j = cJSON_GetObjectItemCaseSensitive(o, "value");
    cJSON *key_value = (j && (cJSON_IsNumber(j) || cJSON_IsString(j))) ? cJSON_Duplicate(j, 1) : NULL;
    /* or how much the binding changes a slider */
    j = cJSON_GetObjectItemCaseSensitive(o, "by");
    cJSON key_by;
    memset(&key_by, 0, sizeof(key_by));
    key_by.type = cJSON_Number;
    int has_by = cJSON_IsNumber(j);
    if (has_by) key_by.valuedouble = j->valuedouble;
    cJSON_Delete(o);
    if (!button[0] || !action[0]) {
        cJSON_Delete(key_value);
        return;
    }

    if (s_last_seq && seq > s_last_seq + 1) {
        printf("[!] Key channel: %u key event(s) before #%u never arrived\n", seq - s_last_seq - 1, seq);
    }
    s_last_seq = seq;

    int is_release = (strcmp(action, "release") == 0);
    uint64_t now = key_monotonic_ms();
    uint64_t age = (ts && now > ts) ? now - ts : 0;
    int starts = (strcmp(action, "press") == 0 || strcmp(action, "tap") == 0);
    /* origin remote with its slot and key; the key never waits for a result (12.4, 14.2) */
    ha_send_ctx_t hctx;
    ha_ctx_init(&hctx, HA_ORIGIN_REMOTE);
    hctx.slot = slot;
    hctx.button = button;
    hctx.value = key_value;
    hctx.by = has_by ? &key_by : NULL;
    if (!is_release && age > HUB_KEY_STALE_MS) {
        printf("[*] Key channel: #%u %s %s skipped, %llu ms old\n", seq, button, action, (unsigned long long)age);
        if (starts) key_latency_note_stale();
        if (starts && dev[0] && (cmd_id[0] || cmd[0])) {
            ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
            hw_device_command_skipped_ref(dev, 0, cmd_id[0] ? cmd_id : NULL, cmd[0] ? cmd : NULL, tr[0] ? tr : NULL,
                                          plug[0] ? plug : NULL,
                                          strcmp(action, "press") == 0 ? HW_BTN_ACTION_PRESS : HW_BTN_ACTION_TAP, "late");
            ha_ctx_pop(hprev);
        }
        cJSON_Delete(key_value);
        return;
    }

    /* The device command, as POST /api/ir-send with this action */
    if (dev[0] && (cmd_id[0] || cmd[0])) {
        int btn_action = HW_BTN_ACTION_TAP;
        if (strcmp(action, "press") == 0) btn_action = HW_BTN_ACTION_PRESS;
        else if (strcmp(action, "hold") == 0) btn_action = HW_BTN_ACTION_REPEAT;
        else if (is_release) btn_action = HW_BTN_ACTION_RELEASE;
        g_live_remote_key = 1; /* no interKeyDelay / interDeviceDelay before a key from a remote */
        /* key trace (hw_action.h): the Bluetooth debug trace, and GET /api/latency for a press
         * or tap (a hold or a release starts nothing) */
        memset(&g_key_trace, 0, sizeof(g_key_trace));
        g_key_trace.rx_ms = ts;
        g_key_trace.disp_ms = dts;
        /* a long or double press: its latency counts from the key-down it decided */
        if (kts && ts && kts < ts && starts) g_key_trace.rx_ms = kts;
        g_key_trace.daemon_ms = now;
        g_key_trace.path = disambig ? KEY_PATH_DISAMBIG : KEY_PATH_FAST;
        utf8_copy(g_key_trace.button, sizeof(g_key_trace.button), button);
        ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
        g_key_slot = slot;
        g_key_ir_sent = ir_sent;
        g_key_ir_toggle = ir_toggle;
        int rc = hw_device_command_send_ref(dev, 0,
                                            cmd_id[0] ? cmd_id : NULL,
                                            cmd[0] ? cmd : NULL,
                                            tr[0] ? tr : NULL,
                                            plug[0] ? plug : NULL, btn_action, HW_VALUE_NONE);
        g_key_slot = 0;
        g_key_ir_sent = 0;
        g_key_ir_toggle = -1;
        ha_ctx_pop(hprev);
        cJSON_Delete(key_value);
        key_value = NULL;
        memset(&g_key_trace, 0, sizeof(g_key_trace));
        g_live_remote_key = 0;
        /* No command of the device matches (a map naming a plugin the device no longer has, or
         * a deleted command): one line per key, not per hold or release, so the key that does
         * nothing shows up in the log */
        if (rc == -6 && (btn_action == HW_BTN_ACTION_TAP || btn_action == HW_BTN_ACTION_PRESS)) {
            printf("[!] Key channel: #%u %s: device %s has no command '%s'%s%s%s%s, nothing sent\n", seq, button,
                   dev, cmd[0] ? cmd : cmd_id, tr[0] ? ", transport " : "", tr, plug[0] ? ", plugin " : "", plug);
        }
    }
    /* The button event, as POST /api/button-press: the first press, release, or disambiguated physical tap */
    if (strcmp(action, "press") == 0 || is_release || btn_event) {
        cJSON *ev = cJSON_CreateObject();
        if (ev) {
            if (slot > 0) cJSON_AddNumberToObject(ev, "slot", slot);
            cJSON_AddStringToObject(ev, "button", button);
            cJSON_AddStringToObject(ev, "action", action);
            cJSON_AddStringToObject(ev, "source", "remote_rf");
            if (screen_btn >= 0) cJSON_AddNumberToObject(ev, "screenButton", screen_btn);
            if (dev[0]) cJSON_AddStringToObject(ev, "deviceId", dev);
            if (cmd[0]) cJSON_AddStringToObject(ev, "command", cmd);
            if (press_type[0]) cJSON_AddStringToObject(ev, "pressType", press_type);
            hub_events_emit(HUB_EV_BUTTON, ev);
        }
    }
    cJSON_Delete(key_value); /* NULL once the send above took it */
}

static void *key_channel_thread(void *arg) {
    (void)arg;
    char buf[HUB_KEY_MAX_DGRAM + 1];
    for (;;) {
        ssize_t n = recv(s_key_fd, buf, HUB_KEY_MAX_DGRAM, 0);
        if (n < 0) {
            if (errno != EINTR) usleep(100000);
            continue;
        }
        buf[n] = '\0';
        key_channel_handle(buf);
    }
    return NULL;
}

int http_api_remotes_key_channel_start(const char *path) {
    if (!path || !path[0] || strlen(path) >= sizeof(((struct sockaddr_un *)0)->sun_path)) return -1;
    unlink(path);
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", path);
    if (bind(fd, (struct sockaddr *)&sun, sizeof(sun)) < 0) {
        fprintf(stderr, "[-] Key channel: cannot bind %s: %s\n", path, strerror(errno));
        close(fd);
        return -1;
    }
    chmod(path, 0600);
    s_key_fd = fd;

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 512 * 1024); /* runs the same send path as an HTTP worker */
    int rc = pthread_create(&th, &attr, key_channel_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        close(fd);
        unlink(path);
        s_key_fd = -1;
        return -1;
    }
    printf("[+] Key channel from hub_rf on %s\n", path);
    return 0;
}
