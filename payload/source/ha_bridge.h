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
 * (tests/test_ha_bridge.c); hub_daemon installs the real ones (ha_bridge_install_daemon_hooks in
 * hub_ws.c).
 *
 * Not here yet: commands (ha_command, ha_command_result, 12.4) and state (12.5).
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
     * a copy of devices.json's tree, its save (0: taken, -2: would be too large, else failed) */
    void (*lock)(void);
    int (*lock_for_write)(void);
    void (*unlock)(void);
    cJSON *(*devices_copy)(void);
    int (*save_devices)(cJSON *root);
    /* The references of 12.3 for devices_root: its own (ha_refs_add_devices), the activities and
     * every remote map (ha_refs_add_tree). A new object, or NULL when they cannot be read (then
     * nothing is removed). */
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
/* Tests: wait (up to ms) until no catalog is being applied; 0 when none is */
int ha_bridge_wait_idle(int ms);

/* 1 while a catalog is being applied (the config store's write gate) */
int ha_bridge_applying(void);
/* 1 when fd/gen is the bridge's connection */
int ha_bridge_is_bridge(int fd, unsigned int gen);

/* The status object of 12.6 (without type, seq, ts): connected, instance, name, since, devices,
 * notExported. devices_root: the tree to count in (NULL: a copy through the hooks). */
cJSON *ha_bridge_status(const cJSON *devices_root);
/* POST /api/ha-bridge/forget (12.6). Returns the HTTP code and the reply in *reply. */
int ha_bridge_forget(cJSON **reply);

/* After a save that may have dropped the last reference to a device or command that left the
 * export (12.3): removes them, in one more write of devices.json. Call with the config store's
 * lock held, after the save. Returns the number removed (-1: the write failed). */
int ha_bridge_prune_after_save(void);
/* 1 when id is one of haRetiredIds (device-save does not give it to a new device) */
int ha_bridge_id_retired(const char *id);
/* device-delete removed a HomeAssistant device (exported false): its id joins haRetiredIds */
void ha_bridge_retire_id(const char *id);

/* ha_bridge_daemon.c: installs the daemon's hooks, reads the stored instance and makes the
 * catalog the config store's write gate (hub_daemon, after config_store_init) */
void ha_bridge_daemon_init(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_HA_BRIDGE_H */
