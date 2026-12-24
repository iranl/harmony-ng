#ifndef HARMONY_BT_IDENTITY_H
#define HARMONY_BT_IDENTITY_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BT_IDENTITY_DEVICES_FILE
#define BT_IDENTITY_DEVICES_FILE "/data/harmony/config/devices.json"
#endif

/* The identity the Hub advertises to a host: the Device ID SDP record (vendor and product, USB
 * source, version 0x0100) and the Bluetooth name (GAP / HID SDP). Defaults are the stock
 * Harmony keyboard's (Logitech 0x046D:0xC52B, "Harmony Keyboard"). */
typedef struct {
    uint16_t vendor_id;
    uint16_t product_id;
    char name[64];
} bt_identity_t;

void bt_identity_defaults(bt_identity_t *out);

/* Reads the devices.json whose Bluetooth devices (bdaddr, or older btHost) carry btVendorId,
 * btProductId and btName. A missing value leaves the caller's value; an invalid one is ignored
 * (the sanitizer drops it from devices.json anyway). The file is read again when it changes
 * (new inode, size or modification time), as config_store saves it. */
void bt_identity_load(const char *path);
void bt_identity_clear(void);

/* Fills *out from *in (the caller's defaults, e.g. the pairing name) with the values stored
 * for addr's device. Returns true when a device with that address is in devices.json. */
bool bt_identity_for(const char *addr, const bt_identity_t *in, bt_identity_t *out);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_BT_IDENTITY_H */
