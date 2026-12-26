#ifndef HARMONY_BT_INSTANCE_H
#define HARMONY_BT_INSTANCE_H

/*
 * Which adapter this hub_btstack runs (--instance <id>, ../bt_adapters.h) and what it owns.
 * With one adapter (no config/bt_adapters.json) everything belongs to the default instance and
 * every check below says yes without reading a file.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
#include <time.h>

#include "../bt_adapters.h"
#include "cJSON.h"

/* Reads the adapters and takes the paths of instance id (NULL: "default"). 0; -1 when the id is
 * not a configured adapter (err says why) */
int bt_instance_init(const char *id, char *err, size_t err_len);
/* "default" or the instance's id */
const char *bt_instance_id(void);
/* More than one adapter configured: per-instance routing and status fields */
bool bt_instance_multi(void);
const bt_adapters_t *bt_instance_config(void);
/* The hciN to open: BT_HCI_DEV when set, else the adapter with the configured address, else its
 * hci, else 0 for the default instance. -1 when the adapter is not there (a named adapter is
 * never opened on a guess: it could be another instance's). why gets a line for the log. */
int bt_instance_resolve_hci(char *why, size_t why_len);
/* The hciN bt_instance_resolve_hci found; -1 before */
int bt_instance_hci(void);
/* The job is this instance's (always with one adapter) */
bool bt_instance_has_role(bt_role_t role);
/* "ble_remote,adv": the roles of this instance ("" when none) */
void bt_instance_roles(char *out, size_t out_len);
/* A device of config/devices.json is this instance's host: its btAdapter, else role hid_host */
bool bt_instance_owns_device(const cJSON *dev);
/* A host address (BTstack order, as printed) is this instance's: the device with that bdaddr
 * decides, an address no device has goes with role hid_host. devices.json is read again when it
 * changed. */
bool bt_instance_owns_host_addr(const uint8_t addr[6]);
/* The BLE remote is this instance's: bt_remote_map.json's remote.btAdapter, else role ble_remote */
bool bt_instance_owns_ble_remote(void);
/* A file read again only when it changed: true when path differs from what sig says, which then
 * has the new state. One sig for each file and reader, zeroed at first. */
typedef struct {
    time_t mtime;
    long mtime_ns; /* JFFS2 keeps none: 0 there */
    off_t size;
    bool have;
} bti_file_sig_t;
bool bti_file_changed(const char *path, bti_file_sig_t *sig);
/* The JSON of a file below max bytes; NULL when there is none */
cJSON *bti_read_json(const char *path, long max);
/* --list-instances: the configured ids, one per line */
void bt_instance_list(FILE *out);
/* BD_ADDR of hciN as "AA:BB:CC:DD:EE:FF" and its bus (1 USB, 3 UART, ...): 0, or -1 when there
 * is no such adapter */
int bt_instance_hci_info(int dev, char addr[18], int *bus);

#endif /* HARMONY_BT_INSTANCE_H */
