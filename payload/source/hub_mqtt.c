/*
 * MQTT v2 (spec section 5): one bus sink publishes activity_state, activity_progress, bt_status,
 * rf_status and button; retained topics are republished on (re)connect from the bus's last
 * payloads, never on a timer; config_changed rebuilds the config and inventory topics; the
 * command channel <base>/cmd mirrors the WebSocket actions through hub_cmd_execute.
 *
 * Topics (<base> = baseTopic, default harmony/hub):
 *   status (LWT online/offline), hub, activity_state, progress, bt, rf, config, ha_bridge, device_state,
 *   inventory/index, inventory/<deviceId>, remote/<slot>/button (button, no slot: <base>/button),
 *   cmd (in), cmd/response (out), ir/raw (in), ir/received (out, while the IR capture mode is on).
 *
 * Kept from the first MQTT layer: the Home Assistant discovery entities (hub_mqtt_ha.c, on the
 * v2 topics), the inbound command topics activity/set, send_command, command/<dev>/<cmd>, sync,
 * remote/<n>/sleep and harmony/ir/pronto, and the pulse of MQTT-type devices on their own topic.
 */
#define _GNU_SOURCE
#include "hub_mqtt.h"
#include "hub_mqtt_topics.h"
#include "config_sanitize.h"
#include "hub_events.h"
#include "hub_cmd.h"
#include "hub_ws.h"
#include "sleep_timer.h"
#include "config_store.h"
#include "state_watch.h"
#include "mqtt_client.h"
#include "sha256.h"
#include "hub_mqtt_ha.h"
#include "hub_info.h"
#include "device_state.h"
#include "hw_action.h"
#include "ha_command.h"
#include "cJSON.h"
#include "remote_slots.h"
#include "hub_log.h"
#include "ha_bridge.h"
#include "utf8_cut.h"
#include "hub_led.h"
#include "http_api_system.h"

static void publish_ha_bridge_state(void);

#define MQTT_SEQ_LOG(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_DEV || g_dry_run) { \
        printf("[*] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)
#include <stdint.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <sys/stat.h>

#define MQTT_V2_MARKER "/data/harmony/mqtt_v2_migrated"
#define MAX_INVENTORY_DEVICES 64
/* A device's topic without its "inputs" is kept under this (split by command names), so it fits
 * the client's 4 KB packet buffer with the topic and headers. "inputs" goes on top, whole, in the
 * device's topic or its part 1: at most 32 entries of a 63-byte name and a 127-byte command name,
 * about 6.9 KB (twice that if every character were a quote or a backslash). Such a topic is over
 * 4 KB: mqtt_client.c then builds the packet in a malloc'd buffer, up to MQTT_MAX_PACKET (64 KB). */
#define CHUNK_MAX_BYTES 3800

/* MQTT configuration */
static char g_mqtt_host[128] = "";
static int  g_mqtt_port = 1883;
char g_mqtt_base_topic[128] = "harmony/hub";
static char g_mqtt_cid[64] = HUB_MQTT_LEGACY_CLIENT_ID;
static char g_mqtt_user[256] = "";
static char g_mqtt_pass[256] = "";
static char g_mqtt_discovery_prefix[64] = "homeassistant";
static int  g_mqtt_ha_discovery = 1;
static int  g_mqtt_enabled = 0;
static char g_status_topic[160] = "harmony/hub/status";

/* Inventory chunks published so far (to clear removed devices) and their content hashes */
static struct {
    char id[32];
    char hash[17];
    /* what the broker may hold for the device: widened at every attempt, narrowed (and the hash
     * stored) only when every publish and clear of it went out */
    int whole;                /* inventory/<id> may be retained */
    int parts;                /* inventory/<id>/1..parts may be retained */
} g_inv_pub[MAX_INVENTORY_DEVICES];
static int g_inv_pub_count;
static char g_inventory_version[9] = "";
static char g_last_config_payload[512] = "";

static time_t g_last_mqtt_retry = 0;
static int g_last_mqtt_connected = 0;
static int g_mqtt_retry_interval = 5;
static int g_cleared_old = 0;
/* A connection lost this soon after it was made does not reset the reconnect backoff: when the
 * broker keeps dropping it (most often another client connecting with the same client id),
 * reconnecting at once only takes the connection back from that client every few seconds. */
#define MQTT_SHORT_SESSION_MS 30000
static long long g_mqtt_connected_at_ms;
static int g_mqtt_short_sessions;

/* The short-session threshold; a test build takes another from HARMONY_TEST_MQTT_SHORT_SESSION_MS */
static long long short_session_ms(void) {
#ifdef TEST_HARNESS
    const char *v = getenv("HARMONY_TEST_MQTT_SHORT_SESSION_MS");
    if (v && atoll(v) > 0) return atoll(v);
#endif
    return MQTT_SHORT_SESSION_MS;
}

/* ------------------------------------------------------------------------------------------ */

void daemon_get_mqtt_info(char *host, size_t hlen, int *port, char *base, size_t blen, int *connected) {
    if (host && hlen > 0) {
        strncpy(host, g_mqtt_enabled ? g_mqtt_host : "", hlen - 1);
        host[hlen - 1] = '\0';
    }
    if (port) *port = g_mqtt_port;
    if (base && blen > 0) {
        strncpy(base, g_mqtt_base_topic, blen - 1);
        base[blen - 1] = '\0';
    }
    if (connected) *connected = mqtt_is_connected();
}

static void set_str(char *dst, size_t cap, const cJSON *j, const char *dflt) {
    if (j && cJSON_IsString(j) && j->valuestring && j->valuestring[0]) snprintf(dst, cap, "%s", j->valuestring);
    else snprintf(dst, cap, "%s", dflt ? dflt : "");
}

void hub_mqtt_default_client_id(char *out, size_t cap) {
    mqtt_client_id_for_hub(hub_info_id(), out, cap);
}

/* Whether the Hub logs in to the broker with a user name and a password. Read on the main loop,
 * where the configuration is (re)loaded and the commands are handled. */
int hub_mqtt_broker_has_login(void) {
    return g_mqtt_user[0] != '\0' && g_mqtt_pass[0] != '\0';
}

/* enabled, host, port, username, password, baseTopic, clientId, discoveryPrefix, haDiscovery.
 * Returns 1 when MQTT is enabled and has a host. */
static int load_mqtt_config(void) {
    /* It holds the broker password: readable by root only (also a file saved by an older
     * firmware, at the next start) */
    chmod(HARMONY_MQTT_FILE, 0600);
    cJSON *root = config_store_get_mqtt_json();
    if (!root) return 0;
    cJSON *en = cJSON_GetObjectItemCaseSensitive(root, "enabled");
    cJSON *h = cJSON_GetObjectItemCaseSensitive(root, "host");
    if (!en || !cJSON_IsTrue(en) || !h || !cJSON_IsString(h) || !h->valuestring || !h->valuestring[0]) {
        cJSON_Delete(root);
        return 0;
    }
    set_str(g_mqtt_host, sizeof(g_mqtt_host), h, "");
    cJSON *p = cJSON_GetObjectItemCaseSensitive(root, "port");
    g_mqtt_port = (p && cJSON_IsNumber(p) && p->valueint > 0) ? p->valueint : 1883;
    set_str(g_mqtt_cid, sizeof(g_mqtt_cid), cJSON_GetObjectItemCaseSensitive(root, "clientId"), HUB_MQTT_LEGACY_CLIENT_ID);
    set_str(g_mqtt_user, sizeof(g_mqtt_user), cJSON_GetObjectItemCaseSensitive(root, "username"), "");
    set_str(g_mqtt_pass, sizeof(g_mqtt_pass), cJSON_GetObjectItemCaseSensitive(root, "password"), "");
    set_str(g_mqtt_base_topic, sizeof(g_mqtt_base_topic), cJSON_GetObjectItemCaseSensitive(root, "baseTopic"), "harmony/hub");
    size_t blen = strlen(g_mqtt_base_topic);
    while (blen > 0 && g_mqtt_base_topic[blen - 1] == '/') g_mqtt_base_topic[--blen] = '\0';
    if (!g_mqtt_base_topic[0]) snprintf(g_mqtt_base_topic, sizeof(g_mqtt_base_topic), "harmony/hub");
    set_str(g_mqtt_discovery_prefix, sizeof(g_mqtt_discovery_prefix), cJSON_GetObjectItemCaseSensitive(root, "discoveryPrefix"), "homeassistant");
    cJSON *ha = cJSON_GetObjectItemCaseSensitive(root, "haDiscovery");
    g_mqtt_ha_discovery = (ha && cJSON_IsBool(ha)) ? (cJSON_IsTrue(ha) ? 1 : 0) : 1;
    snprintf(g_status_topic, sizeof(g_status_topic), "%s/status", g_mqtt_base_topic);
    cJSON_Delete(root);
    return 1;
}

/* ------------------------------------------------------------------------------------------ */
/* Publishing helpers                                                                          */

static int pub_json(const char *suffix, const cJSON *obj, int retain, int qos) {
    if (!mqtt_is_connected() && mqtt_publishing_live()) return -1;
    char topic[256];
    snprintf(topic, sizeof(topic), "%s/%s", g_mqtt_base_topic, suffix);
    char *txt = cJSON_PrintUnformatted(obj);
    if (!txt) return -1;
    int rc = mqtt_publish_ex(topic, txt, strlen(txt), qos, retain);
    free(txt);
    return rc;
}

static int pub_clear(const char *full_topic) {
    return mqtt_publish_ex(full_topic, "", 0, 1, 1);
}

int hub_mqtt_publish_plain(const char *topic, const char *payload) {
    if (!g_mqtt_enabled || !topic || !topic[0]) return -1;
    return mqtt_publish_ex(topic, payload ? payload : "", payload ? strlen(payload) : 0, 0, 0);
}

/* ------------------------------------------------------------------------------------------ */
/* Inventory                                                                                   */

static char *read_text(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > 1024 * 1024) {
        fclose(f);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = '\0';
    if (len_out) *len_out = n;
    return buf;
}

static void short_hash(const char *txt, size_t len, char out[17], int digits) {
    char hex[65];
    sha256_hex((const uint8_t *)txt, len, hex);
    snprintf(out, 17, "%.*s", digits, hex);
}

static const char *obj_str(const cJSON *o, const char *k) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, k);
    return (j && cJSON_IsString(j) && j->valuestring) ? j->valuestring : "";
}

static void id_of(const cJSON *d, char *out, size_t cap) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(d, "id");
    if (j && cJSON_IsString(j) && j->valuestring) snprintf(out, cap, "%s", j->valuestring);
    else if (j && cJSON_IsNumber(j)) snprintf(out, cap, "%ld", (long)j->valuedouble);
    else out[0] = '\0';
}

static int inv_pub_find(const char *id) {
    for (int i = 0; i < g_inv_pub_count; i++) if (strcmp(g_inv_pub[i].id, id) == 0) return i;
    return -1;
}

/* Clears the retained inventory/<id>/<n> parts from..to (a device published whole, or in fewer
 * parts, than before). 0: every clear went out. */
static int clear_device_parts(const char *id, int from, int to) {
    char topic[256];
    int rc = 0;
    for (int part = from; part <= to; part++) {
        snprintf(topic, sizeof(topic), "%s/inventory/%s/%d", g_mqtt_base_topic, id, part);
        if (pub_clear(topic) != 0) rc = -1;
    }
    return rc;
}

/* Publishes one device as inventory/<id>, or split into parts when its command names do not fit
 * the packet. The split counts the command names only: "inputs" (at most 32 entries) goes whole,
 * in part 1, so a device with few commands and a long input list stays one topic. The retained
 * topics the device may have in its other form are cleared: *whole (inventory/<id> may be
 * retained) and *parts (inventory/<id>/1..*parts may be). Both are widened by this attempt and
 * narrowed to the new form only when every publish and clear went out; a failed one (a send error)
 * leaves them wide, so the next republish (a reconnect, a sync) clears what this one could not.
 * Returns 0 when everything went out. */
static int publish_device_chunk(const char *id, cJSON *chunk, int *whole, int *parts_io) {
    char suffix[80];
    int rc = 0;
    cJSON *inputs = cJSON_DetachItemFromObjectCaseSensitive(chunk, "inputs");
    char *txt = cJSON_PrintUnformatted(chunk);
    if (!txt) {
        if (inputs) cJSON_AddItemToObject(chunk, "inputs", inputs);
        return -1;
    }
    size_t len = strlen(txt);
    free(txt);
    if (len <= CHUNK_MAX_BYTES) {
        if (inputs) cJSON_AddItemToObject(chunk, "inputs", inputs);
        snprintf(suffix, sizeof(suffix), "inventory/%s", id);
        *whole = 1;
        if (pub_json(suffix, chunk, 1, 1) != 0) rc = -1;
        if (*parts_io > 0 && clear_device_parts(id, 1, *parts_io) != 0) rc = -1;
        if (rc == 0) *parts_io = 0;
        return rc;
    }
    /* Split the command names over several parts */
    cJSON *cmds = cJSON_DetachItemFromObjectCaseSensitive(chunk, "commands");
    int ncmd = cmds ? cJSON_GetArraySize(cmds) : 0;
    int per_part = 120;
    int parts = (ncmd + per_part - 1) / per_part;
    if (parts < 1) parts = 1;
    for (int part = 1; part <= parts; part++) {
        cJSON *pc = cJSON_Duplicate(chunk, 1);
        cJSON *arr = cJSON_AddArrayToObject(pc, "commands");
        for (int i = (part - 1) * per_part; i < part * per_part && i < ncmd; i++) {
            cJSON_AddItemToArray(arr, cJSON_Duplicate(cJSON_GetArrayItem(cmds, i), 1));
        }
        if (part == 1 && inputs) cJSON_AddItemToObject(pc, "inputs", cJSON_Duplicate(inputs, 1));
        cJSON_AddNumberToObject(pc, "part", part);
        cJSON_AddNumberToObject(pc, "parts", parts);
        snprintf(suffix, sizeof(suffix), "inventory/%s/%d", id, part);
        if (pub_json(suffix, pc, 1, 1) != 0) rc = -1;
        cJSON_Delete(pc);
    }
    if (cmds) cJSON_AddItemToObject(chunk, "commands", cmds);
    if (inputs) cJSON_AddItemToObject(chunk, "inputs", inputs);
    int prev_parts = *parts_io;
    if (parts > *parts_io) *parts_io = parts;
    if (*whole) {
        char topic[256];
        snprintf(topic, sizeof(topic), "%s/inventory/%s", g_mqtt_base_topic, id);
        if (pub_clear(topic) != 0) rc = -1;
    }
    if (prev_parts > parts && clear_device_parts(id, parts + 1, prev_parts) != 0) rc = -1;
    if (rc == 0) {
        *whole = 0;
        *parts_io = parts;
    }
    return rc;
}

/* Rebuilds config and inventory. force: republish every chunk (a reconnect). */
static void publish_inventory(int force) {
    size_t dlen = 0, alen = 0;
    char *dtxt = read_text(HARMONY_DEVICES_FILE, &dlen);
    char *atxt = read_text(HARMONY_ACTIVITIES_FILE, &alen);
    /* inventory_version: first 8 hex of SHA-256 over both files */
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    if (dtxt) sha256_update(&ctx, (const uint8_t *)dtxt, dlen);
    if (atxt) sha256_update(&ctx, (const uint8_t *)atxt, alen);
    uint8_t digest[32];
    sha256_final(digest, &ctx);
    char version[9];
    snprintf(version, sizeof(version), "%02x%02x%02x%02x", digest[0], digest[1], digest[2], digest[3]);
    int version_changed = strcmp(version, g_inventory_version) != 0;
    snprintf(g_inventory_version, sizeof(g_inventory_version), "%s", version);

    cJSON *droot = dtxt ? cJSON_Parse(dtxt) : NULL;
    cJSON *aroot = atxt ? cJSON_Parse(atxt) : NULL;
    free(dtxt);
    free(atxt);
    cJSON *devs = droot ? (cJSON_IsArray(droot) ? droot : cJSON_GetObjectItemCaseSensitive(droot, "devices")) : NULL;
    cJSON *acts = aroot ? (cJSON_IsArray(aroot) ? aroot : cJSON_GetObjectItemCaseSensitive(aroot, "activities")) : NULL;

    /* Device chunks: republished only when their own content changed */
    char seen[MAX_INVENTORY_DEVICES][32];
    int nseen = 0;
    cJSON *index = cJSON_CreateObject();
    cJSON_AddStringToObject(index, "type", "inventory_index");
    cJSON_AddStringToObject(index, "inventory_version", version);
    cJSON *idx_devs = cJSON_AddArrayToObject(index, "devices");
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) {
        char id[32];
        id_of(d, id, sizeof(id));
        if (!id[0] || nseen >= MAX_INVENTORY_DEVICES) continue;
        snprintf(seen[nseen++], 32, "%s", id);
        cJSON *entry = cJSON_CreateObject();
        cJSON_AddStringToObject(entry, "id", id);
        cJSON_AddStringToObject(entry, "name", obj_str(d, "name"));
        cJSON_AddStringToObject(entry, "deviceType", obj_str(d, "type"));
        cJSON_AddStringToObject(entry, "manufacturer", obj_str(d, "manufacturer"));
        cJSON_AddStringToObject(entry, "model", obj_str(d, "model"));
        cJSON_AddItemToArray(idx_devs, entry);

        /* the device's own "type" (Television, ...) goes under deviceType: "type" is the
         * message type on every topic */
        cJSON *chunk = cJSON_CreateObject();
        cJSON_AddStringToObject(chunk, "type", "inventory_device");
        cJSON_AddStringToObject(chunk, "id", id);
        cJSON_AddStringToObject(chunk, "name", obj_str(d, "name"));
        cJSON_AddStringToObject(chunk, "deviceType", obj_str(d, "type"));
        cJSON_AddStringToObject(chunk, "manufacturer", obj_str(d, "manufacturer"));
        cJSON_AddStringToObject(chunk, "model", obj_str(d, "model"));
        const cJSON *cp = cJSON_GetObjectItemCaseSensitive(d, "controlPort");
        cJSON_AddNumberToObject(chunk, "controlPort", (cp && cJSON_IsNumber(cp)) ? cp->valueint : 0);
        cJSON *cmds = cJSON_AddArrayToObject(chunk, "commands");
        const cJSON *c = NULL;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(d, "commands")) {
            const char *nm = cJSON_IsString(c) ? c->valuestring : obj_str(c, "name");
            if (nm && nm[0]) cJSON_AddItemToArray(cmds, cJSON_CreateString(nm));
        }
        /* the device's inputs (docs/API.md 3.1): stored, or a HomeAssistant device's input select */
        cJSON *inputs = device_inputs_view(d);
        if (inputs) cJSON_AddItemToObject(chunk, "inputs", inputs);
        char *txt = cJSON_PrintUnformatted(chunk);
        char h[17] = "";
        if (txt) short_hash(txt, strlen(txt), h, 16);
        free(txt);
        int k = inv_pub_find(id);
        if (force || k < 0 || strcmp(g_inv_pub[k].hash, h) != 0) {
            /* a device not published by this run may have its whole topic from an earlier one */
            int whole = k >= 0 ? g_inv_pub[k].whole : 1;
            int parts = k >= 0 ? g_inv_pub[k].parts : 0;
            int rc = publish_device_chunk(id, chunk, &whole, &parts);
            if (k < 0 && g_inv_pub_count < MAX_INVENTORY_DEVICES) {
                k = g_inv_pub_count++;
                snprintf(g_inv_pub[k].id, sizeof(g_inv_pub[k].id), "%s", id);
                g_inv_pub[k].hash[0] = '\0';
            }
            if (k >= 0) {
                g_inv_pub[k].whole = whole;
                g_inv_pub[k].parts = parts;
                /* the hash only when it all went out; a failed pass clears it, so the next change
                 * of config republishes the device even when it goes back to what it was */
                if (rc == 0) snprintf(g_inv_pub[k].hash, sizeof(g_inv_pub[k].hash), "%s", h);
                else g_inv_pub[k].hash[0] = '\0';
            }
        }
        cJSON_Delete(chunk);
    }
    /* Removed devices: clear their retained chunk */
    for (int i = 0; i < g_inv_pub_count; i++) {
        int still = 0;
        for (int j = 0; j < nseen; j++) if (strcmp(seen[j], g_inv_pub[i].id) == 0) still = 1;
        if (!still) {
            char topic[256];
            snprintf(topic, sizeof(topic), "%s/inventory/%s", g_mqtt_base_topic, g_inv_pub[i].id);
            int rc = pub_clear(topic);
            if (clear_device_parts(g_inv_pub[i].id, 1, g_inv_pub[i].parts) != 0) rc = -1;
            if (rc != 0) {
                /* kept: the next republish clears it again. Some of its topics may be gone: a
                 * device restored unchanged meanwhile must not match the old hash and stay
                 * unpublished */
                g_inv_pub[i].hash[0] = '\0';
                continue;
            }
            g_inv_pub[i] = g_inv_pub[g_inv_pub_count - 1];
            g_inv_pub_count--;
            i--;
        }
    }
    /* index last, so a consumer that waits for it sees complete chunks */
    cJSON *idx_acts = cJSON_AddArrayToObject(index, "activities");
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, acts) {
        char id[32];
        id_of(a, id, sizeof(id));
        if (!id[0]) continue;
        cJSON *entry = cJSON_CreateObject();
        cJSON_AddStringToObject(entry, "id", id);
        cJSON_AddStringToObject(entry, "name", obj_str(a, "name"));
        cJSON_AddStringToObject(entry, "activityType", obj_str(a, "type"));
        const cJSON *ord = cJSON_GetObjectItemCaseSensitive(a, "order");
        cJSON_AddNumberToObject(entry, "order", (ord && cJSON_IsNumber(ord)) ? ord->valueint : 0);
        cJSON_AddItemToArray(idx_acts, entry);
    }
    if (force || version_changed) pub_json("inventory/index", index, 1, 1);
    cJSON_Delete(index);
    cJSON_Delete(droot);
    cJSON_Delete(aroot);

    /* config: the watcher's mtimes plus the inventory version */
    cJSON *cfg = cJSON_CreateObject();
    cJSON_AddStringToObject(cfg, "type", "config");
    cJSON *files = state_watch_config_mtimes();
    if (files) cJSON_AddItemToObject(cfg, "files", files);
    cJSON_AddStringToObject(cfg, "inventory_version", version);
    cJSON_AddNumberToObject(cfg, "ts", (double)time(NULL));
    char *ctxt = cJSON_PrintUnformatted(cfg);
    if (ctxt) {
        /* the ts changes every time: compare without it */
        char *cut = strstr(ctxt, ",\"ts\":");
        size_t cmp_len = cut ? (size_t)(cut - ctxt) : strlen(ctxt);
        if (force || strncmp(ctxt, g_last_config_payload, cmp_len) != 0 || g_last_config_payload[cmp_len] != '\0') {
            pub_json("config", cfg, 1, 1);
            snprintf(g_last_config_payload, sizeof(g_last_config_payload), "%.*s", (int)cmp_len, ctxt);
        }
        free(ctxt);
    }
    cJSON_Delete(cfg);
}

/* ------------------------------------------------------------------------------------------ */
/* Old state topics of the previous MQTT layer: cleared once                                    */

static void clear_old_topics(void) {
    if (g_cleared_old) return;
    g_cleared_old = 1;
    if (access(MQTT_V2_MARKER, F_OK) == 0) return;
    static const char *const old_state[] = { "state", "activity", "current_activity", "activity_id", "activity/status", NULL };
    char topic[256];
    for (int i = 0; old_state[i]; i++) {
        snprintf(topic, sizeof(topic), "%s/%s", g_mqtt_base_topic, old_state[i]);
        pub_clear(topic);
    }
    HUB_LOG_DEV("MQTT: cleared the old state topics (%s/{state,activity,current_activity,activity_id})", g_mqtt_base_topic);
    FILE *f = fopen(MQTT_V2_MARKER, "w");
    if (f) {
        fprintf(f, "%ld\n", (long)time(NULL));
        fclose(f);
    }
}

/* ------------------------------------------------------------------------------------------ */
/* Command channel                                                                             */

static void publish_cmd_response(cJSON *resp) {
    if (!resp) return;
    pub_json("cmd/response", resp, 0, 1);
}

/* Recovers "id":"..." from a payload that failed to parse */
static int recover_id(const char *payload, char *out, size_t cap) {
    const char *p = payload ? strstr(payload, "\"id\"") : NULL;
    if (!p) return 0;
    p = strchr(p + 4, '"');
    if (!p) return 0;
    p++;
    size_t n = 0;
    while (p[n] && p[n] != '"' && n + 1 < cap && n < 64) {
        out[n] = p[n];
        n++;
    }
    if (p[n] && p[n] != '"') n = utf8_cut_len(out, n);
    out[n] = '\0';
    return n > 0;
}

static void on_cmd(const char *topic, const char *payload, size_t len, void *ud) {
    (void)ud;
    (void)len;
    int is_ir_raw = strstr(topic, "/ir/raw") != NULL;
    cJSON *req = (payload && payload[0]) ? cJSON_Parse(payload) : NULL;
    if (!req || !cJSON_IsObject(req)) {
        cJSON_Delete(req);
        char id[65];
        if (recover_id(payload, id, sizeof(id))) {
            cJSON *resp = cJSON_CreateObject();
            cJSON_AddStringToObject(resp, "type", "cmd_response");
            cJSON_AddStringToObject(resp, "id", id);
            cJSON_AddStringToObject(resp, "action", is_ir_raw ? "ir_raw" : "");
            cJSON_AddBoolToObject(resp, "ok", 0);
            cJSON_AddNumberToObject(resp, "code", 400);
            cJSON_AddStringToObject(resp, "error", "malformed JSON");
            publish_cmd_response(resp);
            cJSON_Delete(resp);
        } else {
            HUB_LOG_WARN("MQTT: malformed request on %s", topic);
        }
        return;
    }
    if (is_ir_raw) {
        cJSON_DeleteItemFromObjectCaseSensitive(req, "action");
        cJSON_AddStringToObject(req, "action", "ir_raw");
    }
    const char *act = obj_str(req, "action");
    if (act && strcmp(act, "device_state") == 0 && mqtt_message_retained()) {
        /* as on <base>/device_state/report: a replayed report would show an old state as fresh */
        HUB_LOG_WARN("MQTT cmd device_state: a retained report is ignored (publish reports without retain)");
        cJSON_Delete(req);
        return;
    }
    /* NULL: the reply comes later (update_check), through hub_mqtt_deliver_reply */
    cJSON *reply = hub_cmd_execute_from(req, 2 /* ROLE_ADMIN: the broker is trusted */, HUB_CMD_ORIGIN_MQTT);
    if (reply) hub_mqtt_deliver_reply(req, reply);
    cJSON_Delete(reply);
    cJSON_Delete(req);
}

void hub_mqtt_deliver_reply(const cJSON *req, const cJSON *reply) {
    const cJSON *jid = req ? cJSON_GetObjectItemCaseSensitive(req, "id") : NULL;
    if (!reply || !jid || !cJSON_IsString(jid) || !jid->valuestring[0]) return; /* no id: no answer */
    const char *rtype = obj_str(reply, "type");
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "type", "cmd_response");
    cJSON_AddStringToObject(resp, "id", jid->valuestring);
    /* the device command of an activity key or favorite is a send_command named after the
     * client's action (hub_cmd.c activity_key_run()); its Home Assistant result comes here later */
    const char *ka = obj_str(req, "_ackAction");
    int key_ack = strcmp(ka, "activity_key") == 0 || strcmp(ka, "favorite") == 0;
    cJSON_AddStringToObject(resp, "action", key_ack ? ka : obj_str(req, "action"));
    if (strcmp(rtype, "ack") == 0) {
        const cJSON *ok = cJSON_GetObjectItemCaseSensitive(reply, "ok");
        int okv = ok && cJSON_IsTrue(ok);
        cJSON_AddBoolToObject(resp, "ok", okv);
        if (!okv) {
            const cJSON *code = cJSON_GetObjectItemCaseSensitive(reply, "code");
            cJSON_AddNumberToObject(resp, "code", code && cJSON_IsNumber(code) ? code->valueint : 500);
            cJSON_AddStringToObject(resp, "error", obj_str(reply, "error"));
        }
        /* every other field of the ack (count, duration_ms, the update and Help fields) */
        static const char *const own[] = { "type", "action", "id", "msgId", "ok", "code", "error", NULL };
        const cJSON *it;
        cJSON_ArrayForEach(it, reply) {
            int skip = 0;
            for (int i = 0; own[i]; i++) if (it->string && strcmp(it->string, own[i]) == 0) skip = 1;
            if (!skip && it->string) cJSON_AddItemToObject(resp, it->string, cJSON_Duplicate(it, 1));
        }
    } else {
        /* pong, activity_state, snapshot: the object itself under its type name */
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON *copy = cJSON_Duplicate(reply, 1);
        cJSON_DeleteItemFromObjectCaseSensitive(copy, "id");
        cJSON_AddItemToObject(resp, strcmp(rtype, "pong") == 0 ? "pong" : rtype, copy);
    }
    publish_cmd_response(resp);
    cJSON_Delete(resp);
}

/* ------------------------------------------------------------------------------------------ */
/* Inbound topics of the first MQTT layer, kept as aliases of the command channel               */

static void publish_hub_object(void);
static long g_published_boot_time = 0; /* boot_time in the last hub object published, 0 = null */
static void publish_last(hub_event_type_t type, const char *suffix);
static void publish_sleep_timer_state(void);
static void publish_led_state(void);
static void handle_led_set(const char *payload);
static void publish_device_state(void);

static void publish_discovery(void) {
    if (g_mqtt_ha_discovery) {
        struct hub_settings st;
        config_store_get_settings(&st);
        publish_ha_discovery(g_mqtt_cid, st.hub_name, hub_info_id(), g_mqtt_base_topic, g_mqtt_discovery_prefix,
                             g_status_topic, g_mqtt_host, 1);
    } else {
        clear_ha_discovery(g_mqtt_cid, g_mqtt_discovery_prefix);
    }
}

static void run_simple_action(const char *action, const char *key, const char *value, int slot) {
    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "action", action);
    if (key && value) cJSON_AddStringToObject(req, key, value);
    if (slot > 0) cJSON_AddNumberToObject(req, "slot", slot);
    cJSON *reply = hub_cmd_execute(req, 2 /* ROLE_ADMIN: the broker is trusted */);
    const cJSON *ok = reply ? cJSON_GetObjectItemCaseSensitive(reply, "ok") : NULL;
    if (reply && ok && !cJSON_IsTrue(ok)) HUB_LOG_ERROR("MQTT %s: %s", action, obj_str(reply, "error"));
    cJSON_Delete(reply);
    cJSON_Delete(req);
}

/* <base>/activity/set: an activity name, an id, or PowerOff / -1 */
static void handle_activity_set(const char *payload) {
    if (!payload) return;
    char trimmed[256];
    snprintf(trimmed, sizeof(trimmed), "%s", payload);
    char *start = trimmed;
    while (*start && isspace((unsigned char)*start)) start++;
    char *end = start + strlen(start);
    while (end > start && isspace((unsigned char)*(end - 1))) end--;
    *end = '\0';
    if (!*start) return;
    if (strcasecmp(start, "poweroff") == 0 || strcmp(start, "-1") == 0) {
        HUB_LOG_INFO("MQTT activity/set: PowerOff");
        run_simple_action("stop_activity", NULL, NULL, 0);
        return;
    }
    struct daemon_activity_list acts;
    load_daemon_activities(&acts);
    const char *id = NULL;
    for (int i = 0; i < acts.count && !id; i++) if (strcmp(start, acts.items[i].id) == 0) id = acts.items[i].id;
    for (int i = 0; i < acts.count && !id; i++) if (strcasecmp(start, acts.items[i].name) == 0) id = acts.items[i].id;
    if (!id) {
        HUB_LOG_ERROR("MQTT activity/set: activity '%s' not found", start);
        return;
    }
    HUB_LOG_INFO("MQTT activity/set: start activity %s", id);
    run_simple_action("start_activity", "activity", id, 0);
}

/* <base>/send_command: {"device"|"deviceId", "command"|"commands"|"cmd" (string or list),
 * "repeats", "delay"/"delay_ms", "hold"/"hold_ms", "action"}; a list, repeats or a hold run
 * from the sequencer in hub_mqtt_tick() */
#define MQTT_SEQ_QUEUE_MAX 16
#define MQTT_SEQ_MAX_JOB_SECS 300 /* longest job: commands x repeats x (gap + hold) */

typedef struct {
    char dev[128];
    int dev_is_id;
    char cmd_list[32][64];
    int cmd_count;
    char cmd_id[32];
    char transport[16];
    char plugin[64];
    int num_repeats;
    int cur_repeat;
    int cur_cmd;
    int btn_action;
    uint32_t hold_ms;
    uint32_t delay_ms;
    uint64_t next_exec_ms;
    hw_hold_t hold; /* the held command (hold_ms > 0) until its release */
    int ha_origin;  /* who queued it (HA_ORIGIN_API for the WebSocket, HA_ORIGIN_MQTT): 12.4 */
    char request_id[65]; /* its request's "id" (14.2) */
} mqtt_cmd_seq_t;

static mqtt_cmd_seq_t g_mqtt_queue[MQTT_SEQ_QUEUE_MAX];
static int g_mqtt_q_head = 0;
static int g_mqtt_q_count = 0;

int hub_mqtt_queue_busy(void) {
    return g_mqtt_q_count > 0;
}

static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void seq_send(const mqtt_cmd_seq_t *q, const char *cmd, int action) {
    if (!q || ((!cmd || !cmd[0]) && !q->cmd_id[0])) return;
    hw_device_command_send_ref(q->dev, q->dev_is_id ? 1 : 0,
                               q->cmd_id[0] ? q->cmd_id : NULL,
                               (cmd && cmd[0]) ? cmd : NULL,
                               q->transport[0] ? q->transport : NULL,
                               q->plugin[0] ? q->plugin : NULL,
                               action, HW_VALUE_NONE);
}

/* The job's sends carry its origin; over MQTT the broker login counts now, not when queued.
 * Give the returned context back with ha_ctx_pop(). */
static ha_send_ctx_t *seq_ctx_push(const mqtt_cmd_seq_t *q, ha_send_ctx_t *ctx) {
    ha_ctx_init(ctx, q->ha_origin);
    ctx->mqtt_login = q->ha_origin == HA_ORIGIN_MQTT && hub_mqtt_broker_has_login();
    ctx->request_id = q->request_id;
    return ha_ctx_push(ctx);
}

static void seq_tick_job(mqtt_cmd_seq_t *q, uint64_t now);

static void seq_tick(void) {
    if (g_mqtt_q_count <= 0) return;
    mqtt_cmd_seq_t *q = &g_mqtt_queue[g_mqtt_q_head];
    uint64_t now = mono_ms();
    if (now < q->next_exec_ms) return;
    ha_send_ctx_t hctx;
    ha_send_ctx_t *hprev = seq_ctx_push(q, &hctx);
    seq_tick_job(q, now);
    ha_ctx_pop(hprev);
}

static void seq_tick_job(mqtt_cmd_seq_t *q, uint64_t now) {

    const char *cmd = q->cmd_list[q->cur_cmd];

    if (q->hold_ms > 0) {
        /* press, a hold every HW_HOLD_BEAT_MS, release (hw_hold.c) */
        if (!q->hold.active) {
            MQTT_SEQ_LOG("MQTT seq [%d/%d] (repeat %d/%d): dev='%s' (%s) cmd='%s' [PRESS]",
                   q->cur_cmd + 1, q->cmd_count,
                   q->cur_repeat + 1, q->num_repeats,
                   q->dev, q->dev_is_id ? "by ID" : "by Name",
                   cmd);
            if (hw_hold_press_ref(&q->hold, q->dev, q->dev_is_id ? 1 : 0,
                                  q->cmd_id[0] ? q->cmd_id : NULL,
                                  (cmd && cmd[0]) ? cmd : NULL,
                                  q->transport[0] ? q->transport : NULL,
                                  q->plugin[0] ? q->plugin : NULL,
                                  q->hold_ms, now) == 0) {
                q->next_exec_ms = hw_hold_next_ms(&q->hold);
                return;
            }
        } else if (hw_hold_tick(&q->hold, now)) {
            q->next_exec_ms = hw_hold_next_ms(&q->hold);
            return;
        } else {
            MQTT_SEQ_LOG("MQTT seq [%d/%d] (repeat %d/%d): dev='%s' (%s) cmd='%s' [RELEASE]",
                   q->cur_cmd + 1, q->cmd_count,
                   q->cur_repeat + 1, q->num_repeats,
                   q->dev, q->dev_is_id ? "by ID" : "by Name",
                   cmd);
        }
    } else {
        int action = q->btn_action;
        if (action == HW_BTN_ACTION_REPEAT) action = HW_BTN_ACTION_TAP;
        if ((q->cmd_count > 1 || q->num_repeats > 1) && action == HW_BTN_ACTION_PRESS) action = HW_BTN_ACTION_TAP;
        MQTT_SEQ_LOG("MQTT seq [%d/%d] (repeat %d/%d): dev='%s' (%s) cmd='%s'",
               q->cur_cmd + 1, q->cmd_count,
               q->cur_repeat + 1, q->num_repeats,
               q->dev, q->dev_is_id ? "by ID" : "by Name",
               cmd);
        seq_send(q, cmd, action);
    }

    q->cur_cmd++;
    if (q->cur_cmd >= q->cmd_count) {
        q->cur_cmd = 0;
        q->cur_repeat++;
    }
    if (q->cur_repeat >= q->num_repeats) {
        g_mqtt_q_head = (g_mqtt_q_head + 1) % MQTT_SEQ_QUEUE_MAX;
        g_mqtt_q_count--;
        if (g_mqtt_q_count > 0) {
            g_mqtt_queue[g_mqtt_q_head].next_exec_ms = mono_ms() + 100;
        }
    } else {
        uint32_t wait_ms = q->delay_ms;
        if (wait_ms < 100) wait_ms = 100;
        q->next_exec_ms = mono_ms() + wait_ms;
    }
}

int hub_mqtt_queue_clear(void) {
    int dropped = g_mqtt_q_count;
    if (dropped > 0) {
        mqtt_cmd_seq_t *q = &g_mqtt_queue[g_mqtt_q_head];
        /* a held command is released, so no key stays down */
        ha_send_ctx_t hctx;
        ha_send_ctx_t *hprev = seq_ctx_push(q, &hctx);
        hw_hold_release(&q->hold);
        ha_ctx_pop(hprev);
        HUB_LOG_DEV("MQTT send_command: %d queued job(s) cancelled", dropped);
    }
    g_mqtt_q_head = 0;
    g_mqtt_q_count = 0;
    return dropped;
}

static double num_of(const cJSON *root, const char *k1, const char *k2, const char *k3, double dflt) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(root, k1);
    if (!j && k2) j = cJSON_GetObjectItemCaseSensitive(root, k2);
    if (!j && k3) j = cJSON_GetObjectItemCaseSensitive(root, k3);
    return (j && cJSON_IsNumber(j)) ? j->valuedouble : dflt;
}

int hub_mqtt_queue_commands_ref(const char *dev, int is_id, const char cmd_list[32][64], int cmd_count,
                                const char *cmd_id, const char *transport, const char *plugin_id,
                                int num_repeats, int btn_action, double delay_secs, double hold_secs,
                                int hold_by_class, int allow_ambiguous) {
    if (!dev || !dev[0] || cmd_count <= 0) return -1;
    if (!hw_device_exists(dev, is_id ? 1 : 0)) {
        HUB_LOG_ERROR("MQTT send_command: device '%s' not found", dev);
        return -5;
    }
    const char *use_cid = (cmd_count == 1 && cmd_id && cmd_id[0]) ? cmd_id : NULL;
    const char *use_tr = (cmd_count == 1 && transport && transport[0]) ? transport : NULL;
    const char *use_plug = (cmd_count == 1 && plugin_id && plugin_id[0]) ? plugin_id : NULL;
    for (int i = 0; i < cmd_count; i++) {
        if (!hw_device_command_exists_ref(dev, is_id ? 1 : 0, use_cid, cmd_list[i], use_tr, use_plug)) {
            HUB_LOG_ERROR("MQTT send_command: command '%s' not found for device '%s'", cmd_list[i], dev);
            return -6;
        }
        /* refused now, not acked and skipped with a log line when its turn comes */
        if (hw_device_command_transport_off_ref(dev, is_id ? 1 : 0, use_cid, cmd_list[i], use_tr, use_plug)) {
            HUB_LOG_ERROR("MQTT send_command: command '%s' of device '%s': its transport is not on the device's list",
                   cmd_list[i], dev);
            return -7;
        }
        if (!allow_ambiguous &&
            hw_device_command_ambiguous_ref(dev, is_id ? 1 : 0, use_cid, cmd_list[i], use_tr, use_plug)) {
            HUB_LOG_ERROR("MQTT send_command: command '%s' of device '%s' is ambiguous", cmd_list[i], dev);
            return -8;
        }
        /* a Home Assistant command the gates refuse (12.1, 12.4), with the caller's context */
        int hrc = hw_device_command_ha_check_ref(dev, is_id ? 1 : 0, use_cid, cmd_list[i], use_tr, use_plug);
        /* a release skips the value and the bridge check (12.4): it sends nothing */
        if (btn_action == HW_BTN_ACTION_RELEASE && (hrc == HW_ERR_HA_VALUE_REQUIRED || hrc == HW_ERR_HA_NO_BRIDGE))
            hrc = 0;
        if (hrc != 0) {
            const char *t = NULL;
            hw_send_result_http(hrc, &t);
            HUB_LOG_ERROR("MQTT send_command: command '%s' of device '%s' not sent: %s", cmd_list[i], dev,
                          t ? t : hrc == HW_ERR_VALUE_RANGE ? "value out of range" : "refused");
            return -9;
        }
    }
    /* A hold beat of a Home Assistant command is never queued (12.4: nothing is queued that could
     * keep stepping after the release). Queued, it went out as a tap (seq_tick_job), outside
     * ha_command_send()'s one-in-flight and 300 ms limits, and after the release when a job ran
     * before it. It goes there now, as a hold, with the caller's context: it ticks only a held
     * step command. (send_command of hub_cmd.c sends such a beat itself, not through here.) */
    if (cmd_count == 1 && num_repeats <= 1 && hold_secs <= 0.0 && btn_action == HW_BTN_ACTION_REPEAT &&
        hw_device_command_ha_class_ref(dev, is_id ? 1 : 0, use_cid, cmd_list[0], use_tr, use_plug, NULL, 0)) {
        hw_device_command_send_ref(dev, is_id ? 1 : 0, use_cid, cmd_list[0], use_tr, use_plug, HW_BTN_ACTION_REPEAT,
                                   HW_VALUE_NONE);
        return 0;
    }
    if (g_mqtt_q_count >= MQTT_SEQ_QUEUE_MAX) {
        HUB_LOG_ERROR("MQTT send_command: sequence queue full (%d jobs), rejecting", g_mqtt_q_count);
        return -2;
    }
    if (num_repeats < 1) num_repeats = 1;
    if (num_repeats > 50) num_repeats = 50;
    int is_multi = (cmd_count > 1) || (num_repeats > 1);
    if (is_multi && hold_secs <= 0.0) {
        if (btn_action == HW_BTN_ACTION_PRESS || btn_action == HW_BTN_ACTION_REPEAT) {
            btn_action = HW_BTN_ACTION_TAP;
        }
    }
    if (delay_secs < 0) delay_secs = is_multi ? 0.25 : 0.0;
    if (delay_secs > 60.0) delay_secs = 60.0;
    if (hold_secs > HW_HOLD_MAX_MS / 1000.0) hold_secs = HW_HOLD_MAX_MS / 1000.0;
    if (hold_secs < 0.0) hold_secs = 0.0;
    /* Each factor alone was capped, not the whole job: 32 commands, 50 repeats and 60 s apart
     * held the sequencer for more than a day, and every later command waited behind it */
    double gap = delay_secs < 0.1 ? 0.1 : delay_secs;
    double total = (double)cmd_count * (double)num_repeats * (gap + hold_secs);
    if (total > MQTT_SEQ_MAX_JOB_SECS) {
        HUB_LOG_ERROR("MQTT send_command: job of about %.0f s refused (limit %d s)", total, MQTT_SEQ_MAX_JOB_SECS);
        return -3;
    }

    int slot = (g_mqtt_q_head + g_mqtt_q_count) % MQTT_SEQ_QUEUE_MAX;
    mqtt_cmd_seq_t *q = &g_mqtt_queue[slot];
    memset(q, 0, sizeof(*q));
    snprintf(q->dev, sizeof(q->dev), "%s", dev);
    q->dev_is_id = is_id;
    q->cmd_count = cmd_count;
    for (int i = 0; i < cmd_count; i++) snprintf(q->cmd_list[i], 64, "%.63s", cmd_list[i]);
    if (use_cid) snprintf(q->cmd_id, sizeof(q->cmd_id), "%.31s", use_cid);
    if (use_tr) snprintf(q->transport, sizeof(q->transport), "%.15s", use_tr);
    if (use_plug) snprintf(q->plugin, sizeof(q->plugin), "%.63s", use_plug);
    q->num_repeats = num_repeats;
    q->cur_repeat = 0;
    q->cur_cmd = 0;
    q->btn_action = btn_action;
    q->hold_ms = (uint32_t)(hold_secs * 1000.0);
    q->hold.by_class = hold_by_class;
    q->delay_ms = (uint32_t)(delay_secs * 1000.0);
    q->next_exec_ms = 0;
    q->ha_origin = g_ha_ctx ? g_ha_ctx->origin : HA_ORIGIN_API;
    utf8_copy(q->request_id, sizeof(q->request_id), g_ha_ctx ? g_ha_ctx->request_id : NULL);

    HUB_LOG_DEV("MQTT send_command (job %d/%d): dev='%s' (%s) cmds=%d repeats=%d action=%d delay=%.2fs hold=%.2fs",
           g_mqtt_q_count + 1, MQTT_SEQ_QUEUE_MAX, dev, is_id ? "by ID" : "by Name", cmd_count, num_repeats, btn_action, delay_secs, hold_secs);

    g_mqtt_q_count++;
    if (g_mqtt_q_count == 1) {
        seq_tick();
    }
    return 0;
}

int hub_mqtt_queue_commands(const char *dev, int is_id, const char cmd_list[32][64], int cmd_count,
                            int num_repeats, int btn_action, double delay_secs, double hold_secs,
                            int hold_by_class) {
    return hub_mqtt_queue_commands_ref(dev, is_id, cmd_list, cmd_count, NULL, NULL, NULL,
                                       num_repeats, btn_action, delay_secs, hold_secs, hold_by_class, 0);
}

static void handle_send_command(const char *payload) {
    if (!payload || !payload[0]) return;
    cJSON *root = cJSON_Parse(payload);
    if (!root) {
        HUB_LOG_ERROR("MQTT send_command: invalid JSON payload");
        return;
    }
    const cJSON *j_dev_id = cJSON_GetObjectItemCaseSensitive(root, "deviceId");
    if (!j_dev_id) j_dev_id = cJSON_GetObjectItemCaseSensitive(root, "device_id");
    const cJSON *j_dev_name = cJSON_GetObjectItemCaseSensitive(root, "device");
    if (!j_dev_name) j_dev_name = cJSON_GetObjectItemCaseSensitive(root, "dev");
    char dev[128] = {0};
    int is_id = 0;
    const cJSON *j_dev = j_dev_id ? j_dev_id : j_dev_name;
    if (j_dev) {
        if (cJSON_IsString(j_dev) && j_dev->valuestring) snprintf(dev, sizeof(dev), "%s", j_dev->valuestring);
        else if (cJSON_IsNumber(j_dev)) snprintf(dev, sizeof(dev), "%ld", (long)j_dev->valuedouble);
    }
    if (!dev[0]) {
        HUB_LOG_ERROR("MQTT send_command: missing device_id or device in payload");
        cJSON_Delete(root);
        return;
    }
    char cmd_list[32][64];
    int cmd_count = 0;
    const cJSON *j_cmd = cJSON_GetObjectItemCaseSensitive(root, "command");
    if (!j_cmd) j_cmd = cJSON_GetObjectItemCaseSensitive(root, "commands");
    if (!j_cmd) j_cmd = cJSON_GetObjectItemCaseSensitive(root, "cmd");
    if (j_cmd && cJSON_IsArray(j_cmd)) {
        const cJSON *elem;
        cJSON_ArrayForEach(elem, j_cmd) {
            if (cmd_count >= 32) break;
            if (cJSON_IsString(elem) && elem->valuestring && elem->valuestring[0]) utf8_copy(cmd_list[cmd_count++], 64, elem->valuestring);
            else if (cJSON_IsNumber(elem)) snprintf(cmd_list[cmd_count++], 64, "%ld", (long)elem->valuedouble);
        }
    } else if (j_cmd && cJSON_IsString(j_cmd) && j_cmd->valuestring && j_cmd->valuestring[0]) {
        utf8_copy(cmd_list[0], 64, j_cmd->valuestring);
        cmd_count = 1;
    } else if (j_cmd && cJSON_IsNumber(j_cmd)) {
        snprintf(cmd_list[0], 64, "%ld", (long)j_cmd->valuedouble);
        cmd_count = 1;
    }
    if (cmd_count == 0) {
        HUB_LOG_ERROR("MQTT send_command: no commands parsed for device '%s'", dev);
        cJSON_Delete(root);
        return;
    }
    char action_str[32] = "tap";
    const cJSON *act_j = cJSON_GetObjectItemCaseSensitive(root, "action");
    if (act_j && cJSON_IsString(act_j) && act_j->valuestring && act_j->valuestring[0]) {
        snprintf(action_str, sizeof(action_str), "%s", act_j->valuestring);
    }
    double delay_secs = num_of(root, "delay_secs", "delaySecs", "delay", -1.0);
    if (delay_secs < 0) {
        double ms = num_of(root, "delay_ms", "delayMs", NULL, -1.0);
        if (ms >= 0) delay_secs = ms / 1000.0;
    }
    double hold_secs = num_of(root, "hold_secs", "holdSecs", "hold", -1.0);
    if (hold_secs < 0) {
        double ms = num_of(root, "hold_ms", "holdMs", NULL, -1.0);
        hold_secs = ms >= 0 ? ms / 1000.0 : 0.0;
    }
    int hold_default = strcasecmp(action_str, "hold") == 0 && hold_secs <= 0.001;
    if (hold_default) hold_secs = 0.5;
    int num_repeats = (int)num_of(root, "num_repeats", "numRepeats", "repeats", 1);
    cJSON_Delete(root);
    ha_send_ctx_t hctx;
    ha_ctx_init(&hctx, HA_ORIGIN_MQTT);
    hctx.mqtt_login = hub_mqtt_broker_has_login();
    ha_send_ctx_t *hprev = ha_ctx_push(&hctx);

    int btn_action = HW_BTN_ACTION_TAP;
    if (strcasecmp(action_str, "press") == 0 || strcasecmp(action_str, "down") == 0) btn_action = HW_BTN_ACTION_PRESS;
    else if (strcasecmp(action_str, "hold") == 0 || strcasecmp(action_str, "repeat") == 0) btn_action = HW_BTN_ACTION_REPEAT;
    else if (strcasecmp(action_str, "release") == 0 || strcasecmp(action_str, "up") == 0) btn_action = HW_BTN_ACTION_RELEASE;

    hub_mqtt_queue_commands(dev, is_id, (const char (*)[64])cmd_list, cmd_count, num_repeats, btn_action, delay_secs, hold_secs,
                            hold_default);
    ha_ctx_pop(hprev);
}

/* <base>/command/<device>/<command> */
static void handle_command_topic(const char *topic, const char *payload) {
    const char *p = strstr(topic, "/command/");
    if (!p) return;
    p += 9;
    const char *slash = strchr(p, '/');
    if (!slash) return;
    char dev[64] = {0};
    size_t dev_len = (size_t)(slash - p);
    if (dev_len >= sizeof(dev)) dev_len = sizeof(dev) - 1;
    memcpy(dev, p, dev_len);
    const char *cmd = slash + 1;
    if (!dev[0] || !cmd[0]) return;
    HUB_LOG_INFO("MQTT command/%s/%s (payload %s)", dev, cmd, payload ? payload : "");
    /* A payload that is a plain integer is the command's value (a plugin slider, a level) */
    char *end = NULL;
    long v = (payload && payload[0]) ? strtol(payload, &end, 10) : 0;
    /* a Home Assistant command: origin mqtt, refused without a broker login (12.1), logged. For a
     * slider or select the payload is its value (12.4): a number for a slider, the option's text
     * for a select (a number-looking option too, "1080"); another command takes none, so a text
     * payload such as discovery's "PRESS" is not a value */
    char kind[16] = "";
    cJSON *hv = NULL;
    if (payload && payload[0] && hw_device_command_ha_kind(dev, 0, cmd, kind, sizeof(kind))) {
        if (strcmp(kind, "slider") == 0) {
            cJSON *pv = cJSON_ParseWithOpts(payload, NULL, 1); /* whole, no trailing text */
            hv = cJSON_IsNumber(pv) ? pv : cJSON_CreateString(payload); /* text: out of range */
            if (hv != pv) cJSON_Delete(pv);
        } else if (strcmp(kind, "select") == 0) {
            cJSON *pv = cJSON_ParseWithOpts(payload, NULL, 1); /* whole, no trailing text */
            hv = cJSON_CreateString(cJSON_IsString(pv) ? pv->valuestring : payload); /* "HDMI 2" quoted or not */
            cJSON_Delete(pv);
        }
    }
    ha_send_ctx_t hctx;
    ha_ctx_init(&hctx, HA_ORIGIN_MQTT);
    hctx.mqtt_login = hub_mqtt_broker_has_login();
    hctx.value = hv;
    ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
    if (!hv && end && end != payload && *end == '\0')
        hw_device_command_send_value(dev, 0, cmd, HW_BTN_ACTION_TAP, (int)v);
    else
        hw_device_command_send(dev, cmd);
    ha_ctx_pop(hprev);
    cJSON_Delete(hv);
}

/* <base>/sleep_timer/set: minutes 1..240 start the sleep timer for the running activity (or
 * replace its deadline), 0 cancels it (issue #338). The state follows on <base>/sleep_timer. */
static void handle_sleep_timer_set(const char *payload) {
    if (!payload) return;
    char *end = NULL;
    long v = strtol(payload, &end, 10);
    while (end && *end && isspace((unsigned char)*end)) end++;
    if (end == payload || (end && *end) || v < 0 || v > SLEEP_TIMER_MAX_MINUTES) {
        printf("[-] MQTT sleep_timer/set: not a number of minutes 0..%d\n", SLEEP_TIMER_MAX_MINUTES);
        return;
    }
    if (v == 0) {
        sleep_timer_cancel();
        return;
    }
    cJSON *resp = NULL;
    int code = sleep_timer_start((int)v, &resp);
    if (code != 200) {
        const cJSON *je = resp ? cJSON_GetObjectItemCaseSensitive(resp, "error") : NULL;
        printf("[-] MQTT sleep_timer/set: %s\n", cJSON_IsString(je) ? je->valuestring : "refused");
    }
    cJSON_Delete(resp);
}

static void on_alias(const char *topic, const char *payload, size_t len, void *ud) {
    (void)len;
    (void)ud;
    size_t blen = strlen(g_mqtt_base_topic);
    const char *sub = (strncmp(topic, g_mqtt_base_topic, blen) == 0 && topic[blen] == '/') ? topic + blen + 1 : NULL;
    char birth[160];
    snprintf(birth, sizeof(birth), "%s/status", g_mqtt_discovery_prefix);
    if (strcmp(topic, birth) == 0) {
        if (payload && strcmp(payload, "online") == 0) {
            HUB_LOG_DEV("MQTT: Home Assistant birth message, republishing the discovery entities");
            publish_discovery();
        }
    } else if (strcmp(topic, "harmony/ir/pronto") == 0) {
        if (payload && payload[0]) {
            HUB_LOG_DEV("MQTT: Pronto code received");
            hw_ir_send_pronto(payload, IR_PORT_ALL, -1); /* one press, N 3 */
        }
    } else if (!sub) {
        return;
    } else if (strcmp(sub, "activity/set") == 0) {
        handle_activity_set(payload);
    } else if (strcmp(sub, "send_command") == 0) {
        handle_send_command(payload);
    } else if (strcmp(sub, "sleep_timer/set") == 0) {
        handle_sleep_timer_set(payload);
    } else if (strcmp(sub, "led/set") == 0) {
        handle_led_set(payload);
    } else if (strcmp(sub, "sync") == 0) {
        HUB_LOG_DEV("MQTT sync: republishing the retained state");
        publish_hub_object();
        publish_last(HUB_EV_ACTIVITY_STATE, "activity_state");
        publish_last(HUB_EV_BT_STATUS, "bt");
        publish_last(HUB_EV_RF_STATUS, "rf");
        publish_sleep_timer_state();
        publish_led_state();
        publish_ha_bridge_state();
        publish_device_state();
        publish_inventory(1);
        publish_discovery();
    } else if (strcmp(sub, "remote/sleep") == 0) {
        run_simple_action("rf_sleep", NULL, NULL, 1);
    } else if (strncmp(sub, "remote/", 7) == 0 && sub[7] >= '1' && sub[7] <= '0' + REMOTE_SLOT_MAX &&
               strcmp(sub + 8, "/sleep") == 0) {
        run_simple_action("rf_sleep", NULL, NULL, sub[7] - '0');
    } else if (strncmp(sub, "command/", 8) == 0) {
        handle_command_topic(topic, payload);
    }
}

/* <base>/device_state/report (docs/API.md 13.4): a device state report. The broker is trusted as
 * admin (8.1). No reply: a refusal is logged, as a warning at most once a minute per code, at the
 * developer level otherwise (a reporter stuck on a 409, or two reporters on one broker taking turns,
 * must not fill the log in RAM) */
static void on_device_state_report(const char *topic, const char *payload, size_t len, void *ud) {
    (void)topic;
    (void)len;
    (void)ud;
    /* the time of the last warning for each refusal code (400, 403, 409, 429, 500) */
    static struct {
        int code;
        uint64_t ms;
    } warned[8];
    if (mqtt_message_retained()) {
        /* a retained report is replayed by the broker at every subscribe: after a Hub restart it
         * would show an old state as fresh with no reporter there (13.4 rules 3 and 5) */
        HUB_LOG_WARN("MQTT device_state/report: a retained report is ignored (publish reports without retain)");
        return;
    }
    cJSON *req = (payload && payload[0]) ? cJSON_Parse(payload) : NULL;
    cJSON *ans = NULL;
    int code = device_state_report(req, DEVICE_STATE_SENDER_MQTT, &ans);
    cJSON_Delete(req);
    if (code != 200) {
        const cJSON *je = ans ? cJSON_GetObjectItemCaseSensitive(ans, "error") : NULL;
        const char *why = cJSON_IsString(je) ? je->valuestring : "refused";
        uint64_t now = mono_ms();
        int k = 0;
        for (int i = 0; i < 8; i++) {
            if (warned[i].code == code) {
                k = i;
                break;
            }
            if (warned[i].ms < warned[k].ms) k = i; /* else the free or the oldest slot */
        }
        if (warned[k].code != code || !warned[k].ms || now - warned[k].ms >= 60000) {
            HUB_LOG_WARN("MQTT device_state/report refused (%d): %s", code, why);
            warned[k].code = code;
            warned[k].ms = now ? now : 1;
        } else {
            HUB_LOG_DEV("MQTT device_state/report refused (%d): %s", code, why);
        }
    } else {
        /* an input outside a device's list is dropped, the entry applied with input null (13.4):
         * this topic has no reply, so the log says it, a warning at most once a minute */
        static uint64_t drop_warned_ms;
        const cJSON *drop = ans ? cJSON_GetObjectItemCaseSensitive(ans, "inputs_dropped") : NULL;
        if (cJSON_IsArray(drop) && cJSON_GetArraySize(drop) > 0) {
            const cJSON *first = cJSON_GetArrayItem(drop, 0);
            const char *dev = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "device"));
            const char *why = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "error"));
            uint64_t now = mono_ms();
            if (!drop_warned_ms || now - drop_warned_ms >= 60000) {
                HUB_LOG_WARN("MQTT device_state/report: input of %d device(s) dropped, input null (first %s: %s)",
                             cJSON_GetArraySize(drop), dev ? dev : "?", why ? why : "?");
                drop_warned_ms = now ? now : 1;
            } else {
                HUB_LOG_DEV("MQTT device_state/report: input of %d device(s) dropped, input null (first %s: %s)",
                            cJSON_GetArraySize(drop), dev ? dev : "?", why ? why : "?");
            }
        }
        /* command names left out, the entry applied without them: the same */
        static uint64_t cmd_drop_warned_ms;
        const cJSON *cdrop = ans ? cJSON_GetObjectItemCaseSensitive(ans, "commands_dropped") : NULL;
        if (cJSON_IsArray(cdrop) && cJSON_GetArraySize(cdrop) > 0) {
            const cJSON *first = cJSON_GetArrayItem(cdrop, 0);
            const char *dev = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "device"));
            const char *why = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "error"));
            uint64_t now = mono_ms();
            if (!cmd_drop_warned_ms || now - cmd_drop_warned_ms >= 60000) {
                HUB_LOG_WARN("MQTT device_state/report: commands of %d device(s) dropped (first %s: %s)",
                             cJSON_GetArraySize(cdrop), dev ? dev : "?", why ? why : "?");
                cmd_drop_warned_ms = now ? now : 1;
            } else {
                HUB_LOG_DEV("MQTT device_state/report: commands of %d device(s) dropped (first %s: %s)",
                            cJSON_GetArraySize(cdrop), dev ? dev : "?", why ? why : "?");
            }
        }
    }
    cJSON_Delete(ans);
}

static void subscribe_cmd_topics(void) {
    hub_mqtt_subscribe_own_topics(g_mqtt_base_topic, g_mqtt_discovery_prefix, on_cmd, on_device_state_report, on_alias);
}

/* ------------------------------------------------------------------------------------------ */
/* MQTT-type devices: a pulse ("1", then "0" after mqttPulseMs) on the device's topic template  */

struct mqtt_pulse_entry {
    char topic[256];
    uint64_t off_deadline_ms;
    int active;
};
static struct mqtt_pulse_entry g_pulse_queue[16];
/* Filled by the thread of the button press (an HTTP worker), emptied by the main loop: two
 * presses at once took the same slot and one release was never published */
static pthread_mutex_t g_pulse_lock = PTHREAD_MUTEX_INITIALIZER;

static void queue_pulse_off(const char *topic, int pulse_ms) {
    uint64_t deadline = mono_ms() + (pulse_ms > 0 ? (uint64_t)pulse_ms : 50ULL);
    pthread_mutex_lock(&g_pulse_lock);
    for (int i = 0; i < 16; i++) {
        if (!g_pulse_queue[i].active) {
            snprintf(g_pulse_queue[i].topic, sizeof(g_pulse_queue[i].topic), "%s", topic);
            g_pulse_queue[i].off_deadline_ms = deadline;
            g_pulse_queue[i].active = 1;
            pthread_mutex_unlock(&g_pulse_lock);
            return;
        }
    }
    pthread_mutex_unlock(&g_pulse_lock);
    mqtt_publish_ex(topic, "0", 1, 0, 0); /* queue full: release at once */
}

static void pulse_tick(void) {
    uint64_t now = mono_ms();
    for (int i = 0; i < 16; i++) {
        char topic[sizeof(g_pulse_queue[0].topic)];
        int due = 0;
        pthread_mutex_lock(&g_pulse_lock);
        if (g_pulse_queue[i].active && now >= g_pulse_queue[i].off_deadline_ms) {
            memcpy(topic, g_pulse_queue[i].topic, sizeof(topic));
            g_pulse_queue[i].active = 0;
            due = 1;
        }
        pthread_mutex_unlock(&g_pulse_lock);
        if (due) mqtt_publish_ex(topic, "0", 1, 0, 0);
    }
}

/* Replaces one {placeholder} (any of the given spellings) by value */
static void replace_token(char *buf, size_t cap, const char *const *names, const char *value) {
    for (int i = 0; names[i]; i++) {
        char *pos = strstr(buf, names[i]);
        if (!pos) continue;
        char tmp[256];
        size_t pre = (size_t)(pos - buf);
        snprintf(tmp, sizeof(tmp), "%.*s%s%s", (int)pre, buf, value, pos + strlen(names[i]));
        snprintf(buf, cap, "%.*s", (int)(cap - 1), tmp);
        return;
    }
}

int mqtt_dispatch_button_pulse_topic(const char *dev_id, const char *dev_name_in, const char *cmd_name,
                                     const char *topic_in, int req_pulse_ms,
                                     char *out_topic, size_t out_topic_len, int *out_pulse_ms) {
    if (!cmd_name || !cmd_name[0]) return -1;
    char dev_name[128] = {0};
    char topic_pattern[256] = "{root}/button/{device}/{command}";
    int pulse_ms = 1000;
    if (dev_name_in && dev_name_in[0]) snprintf(dev_name, sizeof(dev_name), "%s", dev_name_in);
    else if (dev_id && dev_id[0]) snprintf(dev_name, sizeof(dev_name), "%s", dev_id);
    else snprintf(dev_name, sizeof(dev_name), "device");

    if (topic_in && topic_in[0]) {
        snprintf(topic_pattern, sizeof(topic_pattern), "%s", topic_in);
    } else if (dev_id && dev_id[0]) {
        cfg_snap_t *dsnap = NULL;
        const cJSON *droot = config_store_devices_acquire(&dsnap);
        cJSON *darr = droot ? cJSON_GetObjectItemCaseSensitive(droot, "devices") : NULL;
        const cJSON *di;
        if (darr) cJSON_ArrayForEach(di, darr) {
            char d_id[64];
            id_of(di, d_id, sizeof(d_id));
            const char *d_name = obj_str(di, "name");
            if (strcmp(d_id, dev_id) == 0 || (d_name[0] && strcmp(d_name, dev_id) == 0)) {
                if (!dev_name_in || !dev_name_in[0]) snprintf(dev_name, sizeof(dev_name), "%s", d_name[0] ? d_name : dev_id);
                const cJSON *jtop = cJSON_GetObjectItemCaseSensitive(di, "mqttTopic");
                if (jtop && cJSON_IsString(jtop) && jtop->valuestring && jtop->valuestring[0]) snprintf(topic_pattern, sizeof(topic_pattern), "%s", jtop->valuestring);
                const cJSON *jp = cJSON_GetObjectItemCaseSensitive(di, "mqttPulseMs");
                if (jp && cJSON_IsNumber(jp) && jp->valueint > 0) pulse_ms = jp->valueint;
                break;
            }
        }
        config_store_release(&dsnap);
    }
    if (req_pulse_ms > 0) pulse_ms = req_pulse_ms;

    char topic[256];
    snprintf(topic, sizeof(topic), "%s", topic_pattern);
    static const char *const base_names[] = { "{base_topic}", "{baseTopic}", "{base}", "{root}", NULL };
    static const char *const dev_names[] = { "{device_id}", "{deviceId}", "{device}", "{deviceName}", NULL };
    static const char *const cmd_names[] = { "{command}", "{button}", NULL };
    if (strstr(topic, "{base_topic}") || strstr(topic, "{baseTopic}") || strstr(topic, "{base}") || strstr(topic, "{root}")) {
        replace_token(topic, sizeof(topic), base_names, g_mqtt_base_topic);
    } else if (topic[0] == '/') {
        char tmp[256];
        snprintf(tmp, sizeof(tmp), "%s%.120s", g_mqtt_base_topic, topic);
        snprintf(topic, sizeof(topic), "%.255s", tmp);
    }
    replace_token(topic, sizeof(topic), dev_names, dev_name);
    replace_token(topic, sizeof(topic), cmd_names, cmd_name);

    if (out_topic && out_topic_len > 0) snprintf(out_topic, out_topic_len, "%s", topic);
    if (out_pulse_ms) *out_pulse_ms = pulse_ms;
    if (!g_mqtt_enabled || (!mqtt_is_connected() && mqtt_publishing_live())) return -1;
    mqtt_publish_ex(topic, "1", 1, 0, 0);
    queue_pulse_off(topic, pulse_ms);
    return 0;
}

int daemon_mqtt_button_handler(const char *device_id, const char *dev_name, const char *command) {
    return mqtt_dispatch_button_pulse_topic(device_id, dev_name, command, NULL, 0, NULL, 0, NULL);
}

/* ------------------------------------------------------------------------------------------ */
/* Bus sink and (re)connect                                                                    */

static void publish_hub_object(void) {
    cJSON *snap = hub_ws_snapshot_object(0);
    if (!snap) return;
    cJSON *hub = cJSON_DetachItemFromObjectCaseSensitive(snap, "hub");
    cJSON_Delete(snap);
    if (!hub) return;
    cJSON_DeleteItemFromObjectCaseSensitive(hub, "type");
    cJSON *typed = cJSON_CreateObject();
    cJSON_AddStringToObject(typed, "type", "hub");
    cJSON *child;
    while ((child = hub->child) != NULL) {
        cJSON_DetachItemViaPointer(hub, child);
        cJSON_AddItemToObject(typed, child->string, child);
    }
    cJSON_Delete(hub);
    char ip[64] = {0};
    get_local_ip(g_mqtt_host, ip, sizeof(ip));
    cJSON_AddStringToObject(typed, "ip", ip);
    int dev_count = 0, cmd_count = 0;
    get_device_and_command_counts(&dev_count, &cmd_count);
    cJSON_AddNumberToObject(typed, "device_count", dev_count);
    cJSON_AddNumberToObject(typed, "command_count", cmd_count);
    /* whether this Hub also publishes Home Assistant discovery entities, and where: a client on
     * MQTT alone can tell the two layers apart (a settings save reconnects, so this is current) */
    cJSON_AddBoolToObject(typed, "ha_discovery", g_mqtt_ha_discovery);
    cJSON_AddStringToObject(typed, "discovery_prefix", g_mqtt_discovery_prefix);
    cJSON_AddNumberToObject(typed, "ts", (double)time(NULL));
    const cJSON *bt = cJSON_GetObjectItemCaseSensitive(typed, "boot_time");
    g_published_boot_time = cJSON_IsNumber(bt) ? (long)bt->valuedouble : 0;
    pub_json("hub", typed, 1, 1);
    cJSON_Delete(typed);
}

/* The retained hub object carries uptime_sec and ts as of its publish, and boot_time. Published
 * before hub_sntp set the clock, its ts is from 1970 and boot_time is null; republish it once the
 * clock is set (or jumps), so a client reading the retained copy later gets a usable boot time. */
static void republish_hub_on_clock_change(void) {
    static time_t last_check = 0;
    time_t now = time(NULL);
    if (now - last_check < 5 && now >= last_check) return;
    last_check = now;
    long boot = hub_info_boot_time();
    int was_set = g_published_boot_time > 0, is_set = boot > 0;
    long diff = boot - g_published_boot_time;
    if (diff < 0) diff = -diff;
    if (was_set != is_set || (is_set && diff > 30)) {
        HUB_LOG_DEV("MQTT: clock %s, republishing the hub object (boot_time %ld)",
               was_set ? "changed" : "set", boot);
        publish_hub_object();
    }
}

static void publish_last(hub_event_type_t type, const char *suffix) {
    const cJSON *last = hub_events_last(type);
    if (!last) return;
    pub_json(suffix, last, 1, 1);
}

/* The front light, retained on <base>/led (docs/HUB_LED.md): the led_mode setting, whether the
 * night window keeps it off now, and the light it shows when nothing else uses it */
static int g_led_dirty = 0; /* __atomic: set by any thread */

void hub_mqtt_publish_led(void) {
    __atomic_store_n(&g_led_dirty, 1, __ATOMIC_SEQ_CST); /* published from hub_mqtt_tick() */
}

static void publish_led_state(void) {
    __atomic_store_n(&g_led_dirty, 0, __ATOMIC_SEQ_CST);
    struct hub_settings s;
    config_store_get_settings(&s);
    cJSON *st = cJSON_CreateObject();
    if (!st) return;
    cJSON_AddStringToObject(st, "type", "led");
    cJSON_AddStringToObject(st, "mode", hub_led_mode_name(s.led_mode));
    cJSON_AddBoolToObject(st, "night", hub_led_night_now());
    int v = hub_led_steady_read();
    cJSON_AddNumberToObject(st, "value", v >= 0 ? v : hub_led_mode_value(s.led_mode));
    pub_json("led", st, 1, 1);
    cJSON_Delete(st);
}

/* <base>/led/set: green, amber, red or off, saved as the led_mode setting. Not a retained one: the
 * broker replays it at every connect, over a colour chosen since. */
static void handle_led_set(const char *payload) {
    if (mqtt_message_retained()) {
        HUB_LOG_WARN("MQTT led/set: a retained message is ignored (publish it without retain)");
        return;
    }
    char mode[16] = { 0 };
    size_t n = 0;
    for (const char *p = payload ? payload : ""; *p && n + 1 < sizeof(mode); p++) {
        if (!isspace((unsigned char)*p)) mode[n++] = (char)tolower((unsigned char)*p);
    }
    if (strcmp(mode, "green") != 0 && strcmp(mode, "amber") != 0 && strcmp(mode, "red") != 0 &&
        strcmp(mode, "off") != 0) {
        printf("[-] MQTT led/set: green, amber, red or off\n");
        return;
    }
    struct hub_settings s;
    config_store_settings_lock();
    config_store_get_settings(&s);
    if (strcmp(s.led_mode, mode) != 0) { /* a repeated colour is not written to flash again */
        snprintf(s.led_mode, sizeof(s.led_mode), "%s", mode);
        if (config_store_save_settings(&s) != 0) {
            config_store_settings_unlock();
            printf("[-] MQTT led/set: the settings could not be saved\n");
            return;
        }
        apply_hub_settings(&s);
    }
    config_store_settings_unlock();
    hub_mqtt_publish_led();
}

/* The sleep timer's state as it is now, retained: also when no sleep_timer event came since the
 * start (the timer is in RAM, so after a restart the broker would keep an old "active": true) */
static void publish_sleep_timer_state(void) {
    cJSON *st = sleep_timer_status();
    if (!st) return;
    cJSON_AddStringToObject(st, "type", "sleep_timer"); /* as the event carries it */
    pub_json("sleep_timer", st, 1, 1);
    cJSON_Delete(st);
}

/* The Home Assistant bridge's status as it is now, retained on <base>/ha_bridge (API.md 12.6) */
static void publish_ha_bridge_state(void) {
    cJSON *st = ha_bridge_status(NULL);
    if (!st) return;
    cJSON_AddStringToObject(st, "type", "ha_bridge"); /* as the event carries it */
    pub_json("ha_bridge", st, 1, 1);
    cJSON_Delete(st);
}

/* <base>/device_state (docs/API.md 13.5): the whole list, retained, rebuilt from the table each
 * time (never the last partial event); at most once a second, at every connect and sync */
static int g_ds_dirty;
static long long g_ds_last_pub_ms;
static long g_ds_published_boot_time; /* hub_info_boot_time() at the last publish; 0: clock not set */

static long long mqtt_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void publish_device_state(void) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return;
    /* read before the entries: a clock set in between gives one publish too many, never none */
    g_ds_published_boot_time = hub_info_boot_time();
    cJSON_AddStringToObject(o, "type", "device_state_list");
    cJSON_AddNumberToObject(o, "ts", (double)time(NULL));
    cJSON *arr = device_state_entries(NULL);
    if (arr) cJSON_AddItemToObject(o, "devices", arr);
    else cJSON_AddArrayToObject(o, "devices");
    pub_json("device_state", o, 1, 1);
    cJSON_Delete(o);
    g_ds_dirty = 0;
    g_ds_last_pub_ms = mqtt_mono_ms();
}

/* "since" is null in every entry while the Hub clock is not set (13.5), and it goes from null to a
 * time (or moves with a clock step) without a device_state event. So the retained list is marked
 * for a new publish once the clock is set or steps after it went out, else it could keep null for
 * hours. Its own record, not the hub object's: another publish of that object must not hide it. */
static void ds_republish_on_clock_change(void) {
    static time_t last_check = 0;
    time_t now = time(NULL);
    if (now - last_check < 5 && now >= last_check) return;
    last_check = now;
    long boot = hub_info_boot_time();
    int was_set = g_ds_published_boot_time > 0, is_set = boot > 0;
    long diff = boot - g_ds_published_boot_time;
    if (diff < 0) diff = -diff;
    if (was_set != is_set || (is_set && diff > 30)) {
        if (!g_ds_dirty)
            HUB_LOG_DEV("MQTT: clock %s, republishing <base>/device_state", was_set ? "changed" : "set");
        g_ds_dirty = 1;
    }
}

static void on_connected(void) {
    /* The command topics were registered before connecting (subscribe_cmd_topics) and are
     * subscribed by mqtt_connect() before it publishes "online" */
    clear_old_topics();
    publish_hub_object();
    publish_last(HUB_EV_ACTIVITY_STATE, "activity_state");
    publish_last(HUB_EV_BT_STATUS, "bt");
    publish_last(HUB_EV_RF_STATUS, "rf");
    publish_sleep_timer_state();
    publish_led_state();
    publish_ha_bridge_state();
    publish_device_state();
    publish_inventory(1);
    publish_discovery();
}

static void mqtt_event_sink(const hub_event_t *ev, void *user) {
    (void)user;
    if (!g_mqtt_enabled || !ev || !ev->payload) return;
    if (!mqtt_is_connected() && mqtt_publishing_live()) return; /* dropped while the broker is down */
    switch (ev->type) {
        case HUB_EV_ACTIVITY_STATE: pub_json("activity_state", ev->payload, 1, 1); break;
        case HUB_EV_ACTIVITY_PROGRESS: pub_json("progress", ev->payload, 0, 0); break;
        case HUB_EV_BT_STATUS: pub_json("bt", ev->payload, 1, 1); break;
        case HUB_EV_RF_STATUS: pub_json("rf", ev->payload, 1, 1); break;
        case HUB_EV_SLEEP_TIMER: pub_json("sleep_timer", ev->payload, 1, 1); break;
        case HUB_EV_HA_BRIDGE: pub_json("ha_bridge", ev->payload, 1, 1); break;
        case HUB_EV_DEVICE_STATE: g_ds_dirty = 1; break; /* the list goes out from hub_mqtt_tick */
        case HUB_EV_DEVICE_COMMAND: pub_json("device_command", ev->payload, 0, 1); break;
        case HUB_EV_IR_RECEIVED: pub_json("ir/received", ev->payload, 0, 0); break;
        case HUB_EV_IR_LEARNED: pub_json("ir/learned", ev->payload, 0, 0); break;
        case HUB_EV_IR_CAPTURE: publish_hub_object(); break;   /* the hub object carries ir_capture */
        case HUB_EV_UPDATE_STATE: publish_hub_object(); break; /* and the update state */
        case HUB_EV_BUTTON: {
            const cJSON *slot = cJSON_GetObjectItemCaseSensitive(ev->payload, "slot");
            char suffix[48];
            if (slot && cJSON_IsNumber(slot)) snprintf(suffix, sizeof(suffix), "remote/%d/button", slot->valueint);
            else snprintf(suffix, sizeof(suffix), "button");
            pub_json(suffix, ev->payload, 0, 1);
            break;
        }
        case HUB_EV_CONFIG_CHANGED:
            publish_inventory(0);
            publish_hub_object(); /* hub_name, device and command counts may have changed */
            publish_discovery();  /* activity names in the select, hub name on the device */
            break;
        default: break;
    }
}

/* mqtt_status on the bus (WebSocket clients, the snapshot): enabled, connected, broker, port,
 * base topic and discovery flag. Emitted at start, on connect, on loss and after a settings save. */
static void emit_mqtt_status(void) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return;
    cJSON_AddBoolToObject(o, "enabled", g_mqtt_enabled);
    cJSON_AddBoolToObject(o, "connected", g_mqtt_enabled && mqtt_is_connected());
    cJSON_AddStringToObject(o, "broker", g_mqtt_enabled ? g_mqtt_host : "");
    cJSON_AddNumberToObject(o, "port", g_mqtt_port);
    cJSON_AddStringToObject(o, "baseTopic", g_mqtt_base_topic);
    cJSON_AddBoolToObject(o, "haDiscovery", g_mqtt_ha_discovery);
    hub_events_emit(HUB_EV_MQTT_STATUS, o);
}

int hub_mqtt_init(void) {
    hub_events_subscribe(mqtt_event_sink, NULL);
    hw_set_mqtt_button_handler(daemon_mqtt_button_handler);
    g_mqtt_enabled = load_mqtt_config();
    emit_mqtt_status();
    if (!g_mqtt_enabled) {
        HUB_LOG_INFO("MQTT disabled or config missing");
        return 0;
    }
    HUB_LOG_NOTICE("MQTT config loaded: %s:%d (user=%s, client=%s, base=%s)",
           g_mqtt_host, g_mqtt_port, g_mqtt_user[0] ? g_mqtt_user : "none", g_mqtt_cid, g_mqtt_base_topic);
    mqtt_init(g_mqtt_host, g_mqtt_port, g_mqtt_cid, g_mqtt_user, g_mqtt_pass);
    mqtt_set_lwt(g_status_topic, "offline", 1);
    mqtt_set_birth(g_status_topic, "online", 1);
    subscribe_cmd_topics(); /* registered now, subscribed on connect before "online" */
    HUB_LOG_INFO("Connecting to MQTT broker %s:%d in background...", g_mqtt_host, g_mqtt_port);
    mqtt_connect_async();
    return 1;
}

/* Settings saved: applied by the main loop (hub_mqtt_tick), which owns the MQTT state. The HTTP
 * worker that saved them used to disconnect and set up the client itself while the main loop
 * was reading the same socket. */
static int g_sync_pending;

void daemon_sync_mqtt(void) {
    __atomic_store_n(&g_sync_pending, 1, __ATOMIC_SEQ_CST);
}

static void sync_mqtt_now(void) {
    int was_enabled = g_mqtt_enabled;
    g_mqtt_enabled = load_mqtt_config();
    if (mqtt_is_connected() || was_enabled) {
        mqtt_end_session(); /* "offline" on the old base topic: mqtt_init() comes after */
        g_last_mqtt_connected = 0;
    }
    g_inv_pub_count = 0;
    g_inventory_version[0] = '\0';
    g_last_config_payload[0] = '\0';
    emit_mqtt_status();
    if (!g_mqtt_enabled) return;
    mqtt_init(g_mqtt_host, g_mqtt_port, g_mqtt_cid, g_mqtt_user, g_mqtt_pass);
    mqtt_set_lwt(g_status_topic, "offline", 1);
    mqtt_set_birth(g_status_topic, "online", 1);
    subscribe_cmd_topics(); /* mqtt_init cleared them; the base topic may have changed */
    g_mqtt_retry_interval = 5;
    g_last_mqtt_retry = 0;
    g_mqtt_short_sessions = 0;
    mqtt_connect_async();
}

void hub_mqtt_tick(void) {
    seq_tick();
    if (__atomic_exchange_n(&g_sync_pending, 0, __ATOMIC_SEQ_CST)) sync_mqtt_now();
    if (!g_mqtt_enabled) return;
    if (mqtt_is_connected()) {
        if (!g_last_mqtt_connected) {
            g_last_mqtt_connected = 1;
            g_mqtt_connected_at_ms = mqtt_mono_ms();
            HUB_LOG_NOTICE("Connected to MQTT broker %s:%d", g_mqtt_host, g_mqtt_port);
            on_connected();
            emit_mqtt_status();
        }
        mqtt_tick();
        pulse_tick();
        republish_hub_on_clock_change();
        ds_republish_on_clock_change();
        if (g_ds_dirty && mqtt_mono_ms() - g_ds_last_pub_ms >= 1000) publish_device_state();
        if (__atomic_load_n(&g_led_dirty, __ATOMIC_SEQ_CST)) publish_led_state();
    } else {
        if (g_last_mqtt_connected) {
            g_last_mqtt_connected = 0;
            long long lasted_ms = mqtt_mono_ms() - g_mqtt_connected_at_ms;
            long long short_ms = short_session_ms();
            if (lasted_ms >= short_ms) {
                g_mqtt_short_sessions = 0;
                g_mqtt_retry_interval = 5;
            } else {
                g_mqtt_short_sessions++;
            }
            HUB_LOG_ERROR("MQTT connection lost after %llds (%d short in a row), reconnecting in up to %ds",
                          lasted_ms / 1000, g_mqtt_short_sessions, g_mqtt_retry_interval);
            if (mqtt_short_session_warn(g_mqtt_short_sessions))
                HUB_LOG_WARN("MQTT: the broker closed the connection %d times in a row within %llds of connecting. "
                             "Is another client (another Hub?) using client id \"%s\"? Give every Hub its own "
                             "client id in the MQTT settings.",
                             g_mqtt_short_sessions, short_ms / 1000, g_mqtt_cid);
            emit_mqtt_status();
        }
        time_t now = time(NULL);
        if (now - g_last_mqtt_retry >= g_mqtt_retry_interval) {
            g_last_mqtt_retry = now;
            if (!mqtt_is_connecting()) {
                mqtt_connect_async();
                g_mqtt_retry_interval = (g_mqtt_retry_interval * 2 > 60) ? 60 : (g_mqtt_retry_interval * 2);
            }
        }
    }
}

void hub_mqtt_shutdown(void) {
    if (g_mqtt_enabled) mqtt_end_session();
}
