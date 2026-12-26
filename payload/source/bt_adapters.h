#ifndef HARMONY_BT_ADAPTERS_H
#define HARMONY_BT_ADAPTERS_H

/*
 * Bluetooth adapters and what each one does, shared by hub_btstack and hub_daemon so both read
 * the configuration and build an instance's paths the same way.
 *
 * One hub_btstack runs per adapter ("instance"). config/bt_adapters.json lists them:
 *   { "adapters": [ { "id": "default", "addr": "AA:BB:CC:DD:EE:FF", "hci": "hci0", "label": "Internal" },
 *                   { "id": "usb1",    "addr": "...",               "hci": "hci1", "label": "CSR dongle" } ],
 *     "roles": { "ble_remote": "default", "hid_host": "usb1", "page": "usb1", "adv": "default" } }
 * - id: [a-z0-9], 1 to 8 characters, unique. One adapter must be "default": its instance keeps
 *   every path of the single-adapter Hub (link keys, default host, sockets), so pairings made
 *   before the file existed stay with it.
 * - addr: the adapter's BD_ADDR, how hub_btstack finds its hciN (USB adapters can come up in
 *   another order); hci ("hciN" or N): used when addr is missing or no adapter has it.
 * - roles: which adapter does each job; a role left out, or the whole object, means "default".
 *   A device can name its own adapter ("btAdapter" in config/devices.json): it wins over the role.
 * No file, a file that does not parse, or a file with one adapter: one instance, "default", on
 * hci0 (BT_HCI_DEV can still change that), exactly as before.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"

#ifndef BT_ADAPTERS_FILE
#define BT_ADAPTERS_FILE "/data/harmony/config/bt_adapters.json"
#endif
#define BT_INSTANCE_DEFAULT "default"
#define BT_ADAPTERS_MAX 4
#define BT_ADAPTER_ID_MAX 8
#define BT_ADAPTER_LABEL_MAX 32
/* Where a named instance keeps the files the default one keeps in BT_DATA_DIR itself */
#define BT_DATA_DIR "/data/harmony/"
#define BT_INSTANCE_DATA_DIR "/data/harmony/bt/"

typedef enum {
    BT_ROLE_BLE_REMOTE = 0, /* the Bluetooth LE remote: scan, pair, its keys (HOGP host) */
    BT_ROLE_HID_HOST,       /* the Hub as keyboard, mouse or PS3 remote of PCs, consoles, TVs */
    BT_ROLE_PAGE,           /* bt_page: waking a console by paging it with its controller's address */
    BT_ROLE_ADV,            /* adv and adv_listen: LE advertising and listening (plugins, wake) */
    BT_ROLE_COUNT
} bt_role_t;

typedef struct {
    char id[BT_ADAPTER_ID_MAX + 1];
    char addr[18];  /* "AA:BB:CC:DD:EE:FF" (upper case), "" when not given */
    int hci;        /* N of hciN, -1 when not given */
    char label[BT_ADAPTER_LABEL_MAX + 1];
    /* the default adapter named neither addr nor hci: hci is 0 then, but with other adapters its
     * instance takes the controller on the UART (a USB adapter that came first may be hci0) */
    bool hci_implicit;
} bt_adapter_t;

typedef struct {
    int n;
    bt_adapter_t a[BT_ADAPTERS_MAX];
    int role[BT_ROLE_COUNT]; /* index in a[] */
} bt_adapters_t;

/* [a-z0-9]{1,8} */
static inline int bt_adapter_id_valid(const char *id) {
    if (!id) return 0;
    size_t n = strlen(id);
    if (n < 1 || n > BT_ADAPTER_ID_MAX) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return 0;
    }
    return 1;
}

/* NULL, "" and "default" all name the default instance */
static inline int bt_instance_is_default(const char *id) {
    return !id || !id[0] || strcmp(id, BT_INSTANCE_DEFAULT) == 0;
}

/*
 * The path an instance uses for one of the default instance's files (legacy):
 *   default:                  legacy itself
 *   /data/harmony/<name>:     /data/harmony/bt/<id>/<name>   (link keys, default host, ...)
 *   any other (/tmp/...):     "-<id>" before the first '.' of the file name, or at its end:
 *                             /tmp/hub_btstack.sock -> /tmp/hub_btstack-usb1.sock,
 *                             /tmp/bthid_input -> /tmp/bthid_input-usb1
 * 0, or -1 when the id is not valid or out is too small (out is then "").
 */
static inline int bt_instance_path(char *out, size_t n, const char *id, const char *legacy) {
    if (!out || n == 0) return -1;
    out[0] = 0;
    if (!legacy) return -1;
    int len;
    if (bt_instance_is_default(id)) {
        len = snprintf(out, n, "%s", legacy);
    } else if (!bt_adapter_id_valid(id)) {
        return -1;
    } else if (strncmp(legacy, BT_DATA_DIR, sizeof(BT_DATA_DIR) - 1) == 0 &&
               !strchr(legacy + sizeof(BT_DATA_DIR) - 1, '/')) {
        len = snprintf(out, n, "%s%s/%s", BT_INSTANCE_DATA_DIR, id, legacy + sizeof(BT_DATA_DIR) - 1);
    } else {
        const char *base = strrchr(legacy, '/');
        base = base ? base + 1 : legacy;
        const char *dot = strchr(base, '.');
        size_t head = dot ? (size_t)(dot - legacy) : strlen(legacy);
        len = snprintf(out, n, "%.*s-%s%s", (int)head, legacy, id, dot ? dot : "");
    }
    if (len < 0 || (size_t)len >= n) {
        out[0] = 0;
        return -1;
    }
    return 0;
}

/* "ble_remote", "hid_host", "page", "adv"; NULL for another value */
const char *bt_role_name(bt_role_t role);
/* The role of a name, or -1 */
int bt_role_parse(const char *name);

/* The configuration without a file: one adapter, "default", hci0 */
void bt_adapters_single(bt_adapters_t *c);
/* Reads the object of bt_adapters.json into out. 0 when it is valid; else -1 with the reason in
 * err (out is then the single-adapter configuration) */
int bt_adapters_parse(const cJSON *root, bt_adapters_t *out, char *err, size_t err_len);
/* c as the object of bt_adapters.json (every role named); NULL when out of memory */
cJSON *bt_adapters_to_json(const bt_adapters_t *c);
/* Reads the file: 0 when it was read and is valid, 1 when it is missing (single adapter), -1 when
 * it is not valid (single adapter, err says why; err may be NULL) */
int bt_adapters_load(const char *path, bt_adapters_t *out, char *err, size_t err_len);
/* Index of the adapter with this id ("" and NULL: "default"), or -1 */
int bt_adapters_find(const bt_adapters_t *c, const char *id);
/* More than one adapter: routing and per-instance paths matter */
static inline int bt_adapters_multi(const bt_adapters_t *c) { return c && c->n > 1; }
/* The id of the adapter that has the role */
const char *bt_adapters_role_id(const bt_adapters_t *c, bt_role_t role);
/* The adapter a job goes to: want when it names a configured adapter, else the role's */
const char *bt_adapters_route(const bt_adapters_t *c, const char *want, bt_role_t role);
/* The adapter of a device of config/devices.json: its "btAdapter", else the role's */
const char *bt_adapters_route_device(const bt_adapters_t *c, const cJSON *dev, bt_role_t role);
/* "AA:BB:CC:DD:EE:FF" (any case, ':' or '-') to upper case with ':'; 0 when not an address */
int bt_adapters_norm_addr(const char *in, char out[18]);

/* hciN is looked for up to this number */
#define BT_HCI_DEV_MAX 16
/* BD_ADDR of hciN as "AA:BB:CC:DD:EE:FF", its bus (1 USB, 3 UART, ...; bt_adapters_bus_name) and
 * whether it is up (HCIGETDEVINFO; works on a device a hub_btstack holds): 0, or -1 when there is
 * no hciN. Any pointer may be NULL. */
int bt_adapters_hci_info(int dev, char addr[18], int *bus, int *up);
const char *bt_adapters_bus_name(int bus);

#endif /* HARMONY_BT_ADAPTERS_H */
