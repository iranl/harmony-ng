#ifndef HARMONY_HA_BRIDGE_H
#define HARMONY_HA_BRIDGE_H

/*
 * Home Assistant bridge (docs/API.md section 12): the bridge connection, the catalog applied on a
 * thread of its own, the stored instance, the bridge status and the forget.
 *
 * The ha-harmony-ng integration sends its catalog (action ha_catalog) on a WebSocket of port
 * 8089 that upgraded with an admin token while authentication is on; the first catalog accepted
 * from such a connection makes it the bridge (12.1). The Hub stores the instance and its name,
 * haNextId and haRetiredIds in HA_BRIDGE_STATE_FILE, next to the exported devices of devices.json
 * (12.2, 12.6). The catalog rules and the merge are in ha_catalog.c.
 *
 * Everything outside (WebSocket clients, the config store, the event bus, the account files) is
 * reached through hooks, so the unit tests run this file without the daemon
 * (tests/test_ha_bridge.c); hub_daemon installs the real ones (ha_bridge_daemon_init in
 * ha_bridge_daemon.c).
 *
 * Commands (ha_command, ha_command_result, 12.4) are in ha_command.c; it learns about a change of
 * the bridge's connection from the listener below. State is section 13.
 */

#include "cJSON.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef HA_BRIDGE_STATE_FILE
#define HA_BRIDGE_STATE_FILE "/data/harmony/config/ha_bridge.json"
#endif
/* At most one catalog that changes something every HA_CATALOG_INTERVAL_S seconds (12.1) */
#define HA_CATALOG_INTERVAL_S 5
/* The bridge is pinged every 10 s instead of 30 s (12.1, 10.15) */
#define HA_BRIDGE_PING_S 10
/* Frames of up to 65535 bytes from a connection that upgraded with an admin token while
 * authentication is on (12.1); 4095 for every other client (section 10) */
#define HA_BRIDGE_FRAME_MAX 65535
/* The 409 of every writer of devices.json while a catalog is being applied (config_store.h
 * CATALOG_APPLYING_MSG says the same) */
#define CATALOG_APPLYING_TEXT "catalog being applied"

typedef struct {
    /* WebSocket client fd of generation gen: a text frame (0 when taken), alive (1 while it is
     * the same connected client), close it, its role now (enum http_role) */
    int (*send)(int fd, unsigned int gen, const char *text);
    int (*alive)(int fd, unsigned int gen);
    void (*close)(int fd, unsigned int gen);
    int (*role)(int fd, unsigned int gen);
    /* make the client's keepalive ping come every secs seconds */
    void (*ping_every)(int fd, unsigned int gen, int secs);
    /* 1 while authentication is on */
    int (*auth_enabled)(void);
    /* the config store (config_store.h): lock and unlock, the lock for a writer (-1: refused),
     * a copy of devices.json's tree, its save with the lock held (0: taken, -2: would be too
     * large, else failed; a change of Home Assistant devices only: no remote sync) */
    void (*lock)(void);
    int (*lock_for_write)(void);
    void (*unlock)(void);
    cJSON *(*devices_copy)(void);
    int (*save_devices)(cJSON *root);
    /* The catalog thread's save, called without the lock while the write gate is up: takes the
     * lock only to publish (config_store_save_devices_ha_gated). NULL: save_devices under lock. */
    int (*save_devices_gated)(cJSON *root);
    /* 1 when the stored devices have a HomeAssistant device or command with exported false,
     * read on the shared tree without a copy (NULL: checked on devices_copy()) */
    int (*any_unexported)(void);
    /* drops a removed device's own page from the remote maps (remote_maps_drop_section);
     * called without the config store's lock */
    void (*drop_page)(const char *device_id);
    /* The references of 12.3 for devices_root: its own (ha_refs_add_devices), the activities and
     * the remote maps as 3.3 counts them (ha_refs_add_map). A new object, or NULL when they cannot
     * be read (then nothing is removed). */
    cJSON *(*refs)(const cJSON *devices_root);
    /* HomeAssistant devices kept, and those with exported false, as stored now (cheaper than a
     * copy; NULL: counted on devices_copy()) */
    void (*counts)(int *devices, int *not_exported);
    /* emit an ha_bridge event on the bus (takes the object) */
    void (*emit)(cJSON *status);
} ha_bridge_hooks_t;

void ha_bridge_set_hooks(const ha_bridge_hooks_t *hooks);
void ha_bridge_set_state_path(const char *path);
/* Reads the stored instance and ids (a missing or bad file: none stored). Main loop, at start. */
int ha_bridge_init(void);
/* Tests: back to the start (no bridge, nothing applying, the 5 s rule cleared) */
void ha_bridge_reset(void);
/* Tests: the 5 s rule reads this clock (monotonic seconds) */
void ha_bridge_set_clock(double (*now)(void));

/* The action ha_catalog from WebSocket client fd (generation gen). may_bridge: the connection
 * upgraded with an admin token while authentication is on (ws_client_admin_token). Returns the
 * refusal to send now, or NULL: the catalog is applied on a thread and its ack sent by
 * ha_bridge_tick() once applied. */
cJSON *ha_bridge_catalog(const cJSON *req, int fd, unsigned int gen, int may_bridge);
/* Main loop, every pass: sends the acks of applied catalogs, closes the connections that lost
 * their place, notices that the bridge left (its connection closed, authentication turned off,
 * its account demoted) */
void ha_bridge_tick(void);
/* Tests: wait (up to ms) until no catalog is being applied and the state written when the bridge
 * left (off the main loop) is on the flash; 0 when nothing is pending */
int ha_bridge_wait_idle(int ms);

/* 1 while a catalog is being applied (the config store's write gate) */
int ha_bridge_applying(void);
/* 1 when fd/gen is the bridge's connection */
int ha_bridge_is_bridge(int fd, unsigned int gen);
/* 1 and the bridge's connection in fd/gen while there is one (any thread) */
int ha_bridge_current(int *fd, unsigned int *gen);
/* fn is called (without this file's lock) whenever the bridge's connection changes: it left,
 * another connection of the same instance took the place, or a forget closed it */
void ha_bridge_set_change_listener(void (*fn)(void));

/* The status object of 12.6 (without type, seq, ts): connected, instance, name, since, devices,
 * notExported. devices_root: the tree to count in (NULL: a copy through the hooks). */
cJSON *ha_bridge_status(const cJSON *devices_root);
/* POST /api/ha-bridge/forget (12.6). Returns the HTTP code and the reply in *reply. */
int ha_bridge_forget(cJSON **reply);

/* After a save that may have dropped the last reference to a device or command that left the
 * export (12.3): removes them, in one more write of devices.json. Call with the config store's
 * lock held, after the save. Returns the number removed (-1: the write failed). */
int ha_bridge_prune_after_save(void);
/* The remote-map pages of the devices the last removals took: call after the config store's
 * lock is released (every caller of ha_bridge_prune_after_save) */
void ha_bridge_drop_pages(void);
/* 1 when id is one of haRetiredIds (device-save does not give it to a new device) */
int ha_bridge_id_retired(const char *id);
/* A copy of haRetiredIds (an import refuses them, 12.2); the caller frees it */
cJSON *ha_bridge_retired_copy(void);
/* device-delete is about to remove a device of type HomeAssistant (exported false, or a plain
 * one a downgrade left, 12.3): its id joins haRetiredIds. Called before devices.json is
 * written; -1 when ha_bridge.json could not be written (nothing changed then). */
int ha_bridge_retire_id(const char *id);
/* An import took Home Assistant devices with ids up to above (12.3 "Import on a Hub without
 * them"): haNextId becomes above + 1 when lower, and until the first catalog (or a forget) no
 * save removes them (ha_bridge_prune_after_save does nothing; stored as haImportPending). Before
 * devices.json is written; -1 when ha_bridge.json could not be written (nothing changed then). */
int ha_bridge_import_took(long above);
/* 1 while an instance is stored */
int ha_bridge_have_instance(void);
/* Home Assistant devices were removed or added outside a catalog (device-delete, an import):
 * emits the ha_bridge event (12.6) */
void ha_bridge_changed(void);

/* ha_bridge_daemon.c: installs the daemon's hooks, reads the stored instance and makes the
 * catalog the config store's write gate (hub_daemon, after config_store_init) */
void ha_bridge_daemon_init(void);
/* Each pass of hub_daemon's main loop, after device_state_tick(): starts the thread that gives
 * hub_rf "connected" and the Home Assistant devices' states, all of them once after the start and
 * again some seconds after a failed post. It never waits for hub_rf. */
void ha_bridge_daemon_tick(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_HA_BRIDGE_H */
