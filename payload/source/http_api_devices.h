#ifndef HTTP_API_DEVICES_H
#define HTTP_API_DEVICES_H

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

int http_api_devices_handle(int client_fd, const char *method, const char *clean_path,
                            const char *query, const char *body, const char *req);

/* Removes map[section][id] from remote_slot1_map.json, remote_slot2_map.json and
 * bt_remote_map.json ("activities" after an activity delete, "devices" after a device delete, which
 * also removes pages of devices deleted earlier): bindings no editor shows any more, which would
 * otherwise hold a device. Does nothing while the configuration in memory still has the id (its
 * save was refused), or when the configuration cannot be read.
 * Returns 1 when it looked at the maps. */
int remote_maps_drop_section(const char *section, const char *id);

/* 1 when a field of the connection p (netHost, netPort, netTls) differs from the stored one: a
 * stored password or token must not follow a device to another address */
int net_address_changes(const cJSON *p, const cJSON *dev);

/* The DEV_TR_* of a device that is not combined, as the sender picks it */
int device_single_transport(const cJSON *dev);

/* One rewrite of the remote maps at a time: 0 once held (waits up to 5 s), -1 when busy */
int remote_maps_lock(void);
void remote_maps_unlock(void);

#ifdef __cplusplus
}
#endif

#endif /* HTTP_API_DEVICES_H */
