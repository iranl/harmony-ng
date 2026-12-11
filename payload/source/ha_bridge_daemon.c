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
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

static void hab_emit(cJSON *status) {
    hub_events_emit(HUB_EV_HA_BRIDGE, status);
}

static int hab_auth_enabled(void) {
    return http_auth_is_enabled();
}

void ha_bridge_daemon_init(void) {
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
