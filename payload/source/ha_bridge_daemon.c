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
 * and all of them once when hub_daemon starts or after a post that failed (ha_bridge_daemon_tick()).
 * A hub_rf that starts reads them itself. */
#define HAB_RF_RETRY_S 5
static int s_rf_connected = -1; /* the "connected" hub_rf was told last */
static int s_rf_resync = 1;     /* everything is due */
/* "connected" is read and posted under this lock, not taken from an event's status: two threads may
 * emit in another order than the changes came. ha_bridge.c's own lock is taken inside it, never
 * around it. */
static pthread_mutex_t s_rf_lock = PTHREAD_MUTEX_INITIALIZER;

static void hab_tell_rf_locked(void) {
    int connected = ha_bridge_current(NULL, NULL);
    if (connected == s_rf_connected) return;
    int st = hub_rf_request("POST", "/api/rf/ha-bridge", connected ? "{\"connected\":true}" : "{\"connected\":false}");
    s_rf_connected = st == 200 ? connected : -1;
    if (st != 200) s_rf_resync = 1;
}

static void hab_emit(cJSON *status) {
    pthread_mutex_lock(&s_rf_lock);
    hab_tell_rf_locked();
    pthread_mutex_unlock(&s_rf_lock);
    hub_events_emit(HUB_EV_HA_BRIDGE, status);
}

static int hab_auth_enabled(void) {
    return http_auth_is_enabled();
}

/* One post of POST /api/rf/ha-state: under hub_rf's 4 KB request buffer, with the headers */
#define HAB_RF_BODY_MAX 3600
typedef struct {
    char body[HAB_RF_BODY_MAX];
    size_t len;
    int failed;
} hab_rf_post_t;

static void hab_rf_flush(hab_rf_post_t *p) {
    if (!p->len) return;
    snprintf(p->body + p->len, sizeof(p->body) - p->len, "]}");
    if (hub_rf_request("POST", "/api/rf/ha-state", p->body) != 200) p->failed = 1;
    p->len = 0;
}

/* A device of GET /api/device-state's list, or of a device_state event, with the fields of
 * RF_MSG_HA_STATE. gone: a device that left the list, in the removed form (13.5). */
static void hab_rf_add(hab_rf_post_t *p, const cJSON *it) {
    static const char *const fields[] = { "device", "available", "power", "level", "volume", "muted", "input", "removed" };
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(it, "source");
    int gone = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(it, "removed"));
    if (!gone && (!cJSON_IsString(js) || strcmp(js->valuestring, "ha") != 0)) return;
    cJSON *o = cJSON_CreateObject();
    for (size_t i = 0; o && i < sizeof(fields) / sizeof(fields[0]); i++) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(it, fields[i]);
        if (v) cJSON_AddItemToObject(o, fields[i], cJSON_Duplicate(v, 1));
    }
    char *txt = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    size_t n = txt ? strlen(txt) : 0;
    if (p->len + n + 4 > sizeof(p->body)) hab_rf_flush(p); /* "," before it, "]}" and NUL after */
    if (n && n + sizeof("{\"devices\":[") + 3 <= sizeof(p->body)) {
        p->len += (size_t)snprintf(p->body + p->len, sizeof(p->body) - p->len, "%s%s",
                                   p->len ? "," : "{\"devices\":[", txt);
    }
    free(txt);
}

static int hab_rf_post_devices(const cJSON *devices) {
    static hab_rf_post_t p; /* the main loop only */
    memset(&p, 0, sizeof(p));
    const cJSON *it = NULL;
    cJSON_ArrayForEach(it, devices) hab_rf_add(&p, it);
    hab_rf_flush(&p);
    return !p.failed;
}

/* device_state.c: the payload of each device_state event */
static void hab_tell_rf_states(const cJSON *payload) {
    if (!hab_rf_post_devices(cJSON_GetObjectItemCaseSensitive(payload, "devices"))) s_rf_resync = 1;
}

void ha_bridge_daemon_tick(void) {
    static time_t s_next;
    if (!s_rf_resync) return;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (s_next && ts.tv_sec < s_next) return;
    s_next = ts.tv_sec + HAB_RF_RETRY_S;
    pthread_mutex_lock(&s_rf_lock);
    s_rf_resync = 0;
    s_rf_connected = -1;
    hab_tell_rf_locked();
    int failed = s_rf_resync;
    pthread_mutex_unlock(&s_rf_lock);
    if (failed) return; /* hub_rf is not up: the states would fail too */
    cJSON *devices = device_state_entries(NULL);
    if (!hab_rf_post_devices(devices)) s_rf_resync = 1;
    cJSON_Delete(devices);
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
