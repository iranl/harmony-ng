/* The Home Assistant bridge in the daemon (API.md 12): the hooks ha_bridge.c works through,
 * on the WebSocket server, the config store, the remote maps and the event bus. Kept apart from
 * ha_bridge.c so that one is tested with its own hooks (tests/test_ha_bridge.c). */
#include "ha_bridge.h"
#include "ha_catalog.h"
#include "ws_server.h"
#include "config_store.h"
#include "remote_slots.h"
#include "http_util.h"
#include "http_auth.h"
#include "hub_events.h"
#include "hub_log.h"
#include "http_api_devices.h" /* remote_maps_drop_section */
#include "hub_cmd.h"          /* hub_rf_request */
#include "device_state.h"
#include "cJSON.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int hab_send(int fd, unsigned int gen, const char *text) {
    if (ws_client_gen(fd) != gen) return -1;
    return ws_send_text(fd, text);
}

static int hab_alive(int fd, unsigned int gen) {
    return gen != 0 && ws_client_gen(fd) == gen;
}

static void hab_close(int fd, unsigned int gen) {
    ws_close_client(fd, gen, 1000);
}

static int hab_role(int fd, unsigned int gen) {
    if (ws_client_gen(fd) != gen) return 0;
    return ws_get_client_role(fd);
}

static void hab_ping_every(int fd, unsigned int gen, int secs) {
    ws_set_client_ping_interval(fd, gen, secs);
}

static int hab_save(cJSON *root) {
    return config_store_save_devices_ha(root);
}

static int hab_any_unexported(void) {
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    int r = ha_any_unexported(root);
    config_store_release(&snap);
    return r;
}

static void hab_drop_page(const char *device_id) {
    remote_maps_drop_section("devices", device_id);
}

static void hab_counts(int *devices, int *not_exported) {
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    ha_counts(root, devices, not_exported);
    config_store_release(&snap);
}

/* A remote map file into refs, as 3.3 counts it; 0 when it is missing or was added, -1 when it is
 * there but cannot be read (then nothing may be removed) */
static int refs_add_file(cJSON *refs, const char *name, const cJSON *devices_root, const cJSON *acts) {
    const char *path = config_store_path(name);
    if (access(path, F_OK) != 0) return 0;
    size_t len = 0;
    char *txt = read_file_text_alloc(path, 512 * 1024, &len);
    cJSON *j = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    if (!j) {
        HUB_LOG_ERROR("HA bridge: %s cannot be read: no Home Assistant device or command is removed", name);
        return -1;
    }
    ha_refs_add_map(refs, j, devices_root, acts);
    cJSON_Delete(j);
    return 0;
}

static cJSON *hab_refs(const cJSON *devices_root) {
    cJSON *refs = ha_refs_new();
    if (!refs) return NULL;
    ha_refs_add_devices(refs, devices_root);
    cJSON *acts = config_store_activities_copy();
    if (!acts) {
        cJSON_Delete(refs);
        return NULL;
    }
    ha_refs_add_tree(refs, acts);
    int bad = refs_add_file(refs, "bt_remote_map.json", devices_root, acts);
    for (int slot = 1; slot <= REMOTE_SLOT_MAX && !bad; slot++) {
        char name[40];
        snprintf(name, sizeof(name), "remote_slot%d_map.json", slot);
        bad = refs_add_file(refs, name, devices_root, acts);
    }
    cJSON_Delete(acts);
    if (bad) {
        cJSON_Delete(refs);
        return NULL;
    }
    return refs;
}

/* hub_rf tells the remotes with Home Assistant devices about the bridge and the devices' states
 * (docs/HARMONY_RF_PROTOCOL.md 5.3): it gets each change of "connected" and of a device's state,
 * and all of them once when hub_daemon starts or after a post that failed. A hub_rf that starts
 * reads them itself.
 * A post waits for hub_rf's answer (hub_rf_request(), up to 600 ms), so a thread of its own makes
 * them. Everyone else only notes under s_rf_lock what is due and wakes it. */
#define HAB_RF_RETRY_S 5
static pthread_mutex_t s_rf_lock = PTHREAD_MUTEX_INITIALIZER; /* taken last: nothing else is locked inside it */
static pthread_cond_t s_rf_cond = PTHREAD_COND_INITIALIZER;
static int s_rf_running;        /* the thread was started */
static int s_rf_all = 1;        /* "connected" and every state are due, from s_rf_next on */
static time_t s_rf_next;
static int s_rf_bridge_due;     /* "connected" may have changed */
static cJSON *s_rf_waiting;     /* the latest state of each device that changed since the last post */

static time_t hab_mono_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

static void hab_emit(cJSON *status) {
    pthread_mutex_lock(&s_rf_lock);
    s_rf_bridge_due = 1;
    pthread_cond_signal(&s_rf_cond);
    pthread_mutex_unlock(&s_rf_lock);
    hub_events_emit(HUB_EV_HA_BRIDGE, status);
}

static int hab_auth_enabled(void) {
    return http_auth_is_enabled();
}

/* One post of POST /api/rf/ha-state: under hub_rf's 4 KB request buffer, with the headers */
#define HAB_RF_BODY_MAX 3600
#define HAB_RF_ID_MAX 7 /* hub_rf keeps no longer device id */
typedef struct {
    char body[HAB_RF_BODY_MAX];
    size_t len;
    int count;  /* devices in it */
    int named;  /* it carries "all": posted without a device too */
    int failed;
} hab_rf_post_t;

static void hab_rf_begin(hab_rf_post_t *p, const char *all) {
    p->count = 0;
    p->named = all != NULL;
    p->len = (size_t)snprintf(p->body, sizeof(p->body), "{%s%s%s\"devices\":[", all ? "\"all\":" : "", all ? all : "", all ? "," : "");
}

/* After a post that failed the rest is not tried: all of it is due again then */
static void hab_rf_flush(hab_rf_post_t *p) {
    if (!p->failed && (p->count || p->named)) {
        snprintf(p->body + p->len, sizeof(p->body) - p->len, "]}");
        if (hub_rf_request("POST", "/api/rf/ha-state", p->body) != 200) p->failed = 1;
    }
    hab_rf_begin(p, NULL);
}

/* A state of a Home Assistant device, or a device that left the list ("removed", 13.5) */
static int hab_rf_wants(const cJSON *it) {
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(it, "source");
    return cJSON_IsString(cJSON_GetObjectItemCaseSensitive(it, "device")) &&
           (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(it, "removed")) ||
            (cJSON_IsString(js) && strcmp(js->valuestring, "ha") == 0));
}

/* A device of GET /api/device-state's list, or of a device_state event, with the fields of
 * RF_MSG_HA_STATE. NULL for another device. */
static cJSON *hab_rf_entry(const cJSON *it) {
    static const char *const fields[] = { "device", "available", "power", "level", "volume", "muted", "input",
                                          "color_temp", "hue", "mode", "fan_mode", "temperature", "removed" };
    cJSON *o = hab_rf_wants(it) ? cJSON_CreateObject() : NULL;
    for (size_t i = 0; o && i < sizeof(fields) / sizeof(fields[0]); i++) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(it, fields[i]);
        if (v) cJSON_AddItemToObject(o, fields[i], cJSON_Duplicate(v, 1));
    }
    return o;
}

static void hab_rf_add(hab_rf_post_t *p, const cJSON *entry) {
    char *txt = cJSON_PrintUnformatted(entry);
    size_t n = txt ? strlen(txt) : 0;
    if (p->len + n + 4 > sizeof(p->body)) hab_rf_flush(p); /* "," before it, "]}" and NUL after */
    if (n && p->len + n + 4 <= sizeof(p->body)) {
        p->len += (size_t)snprintf(p->body + p->len, sizeof(p->body) - p->len, "%s%s", p->count ? "," : "", txt);
        p->count++;
    }
    cJSON_free(txt);
}

/* The changes (s_rf_waiting, entries of hab_rf_entry()), or every state there is as
 * device_state_entries() gives them. The first post of all of them names each device ("all"):
 * hub_rf drops the others, also one whose "removed" it never got. Returns 1 when hub_rf took them. */
static int hab_rf_post_devices(const cJSON *devices, int all) {
    static hab_rf_post_t p; /* the thread below only */
    memset(&p, 0, sizeof(p));
    const cJSON *it = NULL;
    char *names = NULL;
    if (all) {
        cJSON *ids = cJSON_CreateArray();
        cJSON_ArrayForEach(it, devices) {
            const cJSON *jd = cJSON_GetObjectItemCaseSensitive(it, "device");
            if (hab_rf_wants(it) && strlen(jd->valuestring) <= HAB_RF_ID_MAX)
                cJSON_AddItemToArray(ids, cJSON_CreateString(jd->valuestring));
        }
        names = cJSON_PrintUnformatted(ids);
        cJSON_Delete(ids);
        if (names && strlen(names) > HAB_RF_BODY_MAX / 2) { /* more than hub_rf keeps: none is dropped */
            cJSON_free(names);
            names = NULL;
        }
    }
    hab_rf_begin(&p, names);
    cJSON_free(names);
    cJSON_ArrayForEach(it, devices) {
        cJSON *o = all ? hab_rf_entry(it) : NULL;
        if (o || !all) hab_rf_add(&p, o ? o : it);
        cJSON_Delete(o);
    }
    hab_rf_flush(&p);
    return !p.failed;
}

/* "connected" as it is now, not as an event said: two threads may emit in another order than the
 * changes came */
static int hab_rf_post_bridge(int all) {
    static int s_told = -1; /* what hub_rf was told last; the thread below only */
    int connected = ha_bridge_current(NULL, NULL);
    if (!all && connected == s_told) return 1;
    int ok = hub_rf_request("POST", "/api/rf/ha-bridge", connected ? "{\"connected\":true}" : "{\"connected\":false}") == 200;
    s_told = ok ? connected : -1;
    return ok;
}

static void *hab_rf_worker(void *arg) {
    (void)arg;
    pthread_mutex_lock(&s_rf_lock);
    for (;;) {
        if (s_rf_all ? hab_mono_s() < s_rf_next : !s_rf_bridge_due && !s_rf_waiting) {
            pthread_cond_wait(&s_rf_cond, &s_rf_lock); /* ha_bridge_daemon_tick() wakes it at s_rf_next */
            continue;
        }
        int all = s_rf_all;
        cJSON *devices = s_rf_waiting;
        s_rf_all = s_rf_bridge_due = 0;
        s_rf_waiting = NULL;
        pthread_mutex_unlock(&s_rf_lock);

        int ok = hab_rf_post_bridge(all); /* hub_rf is not up: the states would fail too */
        if (ok && all) {
            cJSON_Delete(devices);
            devices = device_state_entries(NULL);
            ok = devices != NULL;
        }
        if (ok && devices) ok = hab_rf_post_devices(devices, all);
        cJSON_Delete(devices);

        pthread_mutex_lock(&s_rf_lock);
        if (!ok) {
            s_rf_all = 1;
            s_rf_next = hab_mono_s() + HAB_RF_RETRY_S;
        }
    }
    return NULL;
}

/* device_state.c: the payload of each device_state event. A newer state of a device replaces the
 * one that still waits. */
static void hab_tell_rf_states(const cJSON *payload) {
    pthread_mutex_lock(&s_rf_lock);
    const cJSON *it = NULL;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(payload, "devices")) {
        cJSON *o = s_rf_all ? NULL : hab_rf_entry(it); /* all of them are due: read then */
        if (!o) continue;
        if (!s_rf_waiting) s_rf_waiting = cJSON_CreateArray();
        const char *id = cJSON_GetObjectItemCaseSensitive(o, "device")->valuestring;
        int at = 0;
        const cJSON *w = NULL;
        cJSON_ArrayForEach(w, s_rf_waiting) {
            if (strcmp(cJSON_GetObjectItemCaseSensitive(w, "device")->valuestring, id) == 0) break;
            at++;
        }
        if (w) cJSON_DeleteItemFromArray(s_rf_waiting, at);
        /* one that left goes first: hub_rf's table may need its place for a new one */
        int gone = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "removed"));
        if (!s_rf_waiting || !(gone ? cJSON_InsertItemInArray(s_rf_waiting, 0, o) : cJSON_AddItemToArray(s_rf_waiting, o))) {
            cJSON_Delete(o); /* out of memory */
            s_rf_all = 1;
        }
    }
    pthread_cond_signal(&s_rf_cond);
    pthread_mutex_unlock(&s_rf_lock);
}

void ha_bridge_daemon_tick(void) {
    pthread_mutex_lock(&s_rf_lock);
    if (!s_rf_running) {
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        s_rf_running = pthread_create(&th, &attr, hab_rf_worker, NULL) == 0; /* else the next pass tries again */
        pthread_attr_destroy(&attr);
    } else if (s_rf_all && hab_mono_s() >= s_rf_next) {
        pthread_cond_signal(&s_rf_cond);
    }
    pthread_mutex_unlock(&s_rf_lock);
}

void ha_bridge_daemon_init(void) {
    device_state_set_listener(hab_tell_rf_states);
    ha_bridge_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.send = hab_send;
    h.alive = hab_alive;
    h.close = hab_close;
    h.role = hab_role;
    h.ping_every = hab_ping_every;
    h.auth_enabled = hab_auth_enabled;
    h.lock = config_store_lock;
    h.lock_for_write = config_store_lock_for_write;
    h.unlock = config_store_unlock;
    h.devices_copy = config_store_devices_copy;
    h.save_devices = hab_save;
    h.save_devices_gated = config_store_save_devices_ha_gated;
    h.any_unexported = hab_any_unexported;
    h.drop_page = hab_drop_page;
    h.refs = hab_refs;
    h.counts = hab_counts;
    h.emit = hab_emit;
    ha_bridge_set_hooks(&h);
    ha_bridge_set_state_path(config_store_path("config/ha_bridge.json"));
    if (ha_bridge_init()) HUB_LOG_INFO("HA bridge: a Home Assistant instance is stored");
    config_store_set_write_gate(ha_bridge_applying);
}
