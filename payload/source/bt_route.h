#ifndef HARMONY_BT_ROUTE_H
#define HARMONY_BT_ROUTE_H

/*
 * hub_daemon's side of more than one Bluetooth adapter (bt_adapters.h, docs/API.md 6.10): which
 * hub_btstack instance a job goes to. The configuration is read at the start, again when
 * bt_adapters.json changes (looked at once a second at most) and at once after
 * POST /api/bt/adapters (bt_route_reload). With one adapter every answer is "default".
 * Thread safe: callers get copies.
 */

#include "bt_adapters.h"
#include "cJSON.h"

typedef char bt_inst_id_t[BT_ADAPTER_ID_MAX + 1];

/* Called with the configured instances other than "default" at every (re)load: hub_daemon gives
 * bt_ack_set_instances (link_sync to each) */
typedef void (*bt_route_instances_fn)(const char *const *ids, int n);
void bt_route_set_instances_listener(bt_route_instances_fn fn);
/* The configuration file in use (BT_ADAPTERS_FILE; a test file in the host tests) */
const char *bt_route_file(void);
/* Reads bt_adapters.json now and tells the listener */
void bt_route_reload(void);
/* A copy of the configuration in use */
void bt_route_get(bt_adapters_t *out);
/* More than one adapter configured */
int bt_route_multi(void);
/* The instance of a role */
void bt_route_role(bt_role_t role, bt_inst_id_t out);
/* The instance of a device of config/devices.json (its "btAdapter", else the role's); dev NULL:
 * the role's */
void bt_route_device(const cJSON *dev, bt_role_t role, bt_inst_id_t out);
/* The instance of a host address: the device with that "bdaddr" in devices_root ({"devices": []},
 * may be NULL) decides, else the role's. With two devices on one host naming two adapters, the
 * first one's. */
void bt_route_addr(const cJSON *devices_root, const char *bdaddr, bt_role_t role, bt_inst_id_t out);
/* The configured instance ids; n of them (at least 1: "default") */
int bt_route_instances(bt_inst_id_t ids[BT_ADAPTERS_MAX]);
/* cmd to every instance's command socket (reload_map, link_sync): how many took it */
int bt_route_send_all(const char *cmd);

/* hub_btstack's status file (/tmp/hub_btstack_status.json, bt_instance_path) */
#ifndef BT_ROUTE_STATUS_FILE /* a test directory in the unit test */
#define BT_ROUTE_STATUS_FILE "/tmp/hub_btstack_status.json"
#endif
#define BT_ROUTE_STATUS_MAX 32768 /* as GET /api/bt-status always read it */
/* The status file of instance inst parsed: NULL when it is missing (*missing 1, may be NULL), too
 * big, empty or not JSON */
cJSON *bt_route_status_of(const char *inst, int *missing);
/* hub_btstack's status as one object. One adapter: the default instance's file as it is. More: the
 * file of the hid_host instance (else the first one there) with the Bluetooth LE remote ("state",
 * "target", "last_button", "last_seen", "remote") of the ble_remote instance, the "classic_input"
 * of the instance that has one (a connected or pairing one first), the hosts[] of every instance,
 * each host with "adapter": its id; "pairing": true when any instance pairs; the "pin" of an
 * instance that waits for a PIN; and "adapters": [{id, label, addr, hci, running, state,
 * local_addr (the controller's "addr"), manufacturer, roles}] for every configured one. NULL when no file parses; *missing
 * (may be NULL) then 1 when there is no file at all. */
cJSON *bt_route_status_merged(int *missing);

#endif /* HARMONY_BT_ROUTE_H */
