#ifndef HARMONY_BT_CLASSIC_INPUT_H
#define HARMONY_BT_CLASSIC_INPUT_H

/* A Classic Bluetooth HID remote control as a Hub input, like the BLE remote (bt_remote.c): each
 * key becomes a button name that goes through the remote map (bt_remote_map.json) for the current
 * activity, so a key does whatever the map says, for any device. Pairing parameters (CoD, inquiry
 * mode, optional legacy PIN) and the report layout/button map come from the active
 * classic-hid-input-v1 remote input plugin (plugin_defs.h). */

#include "bt_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CLASSIC_INPUT_FILE
#define CLASSIC_INPUT_FILE bt_path(BT_P_CLASSIC_INPUT) /* this instance's remote (bt_paths.h) */
#endif

/* on_button: where the keys go, dispatch_button_event's signature (1 press, 2 hold, 0 release) */
void bt_classic_input_init(void (*on_button)(const char *btn, int is_press));

/* "classic_input_pair": find a matching Classic HID remote in pairing mode and register it;
 * "classic_input_forget": drop it */
void bt_classic_input_pair_start(void);
void bt_classic_input_forget(void);
/* Existing command timer, for a plugin stopped during pairing or a key hold. */
void bt_classic_input_poll(void);

/* From bt_main.c's packet handler */
void bt_classic_input_inquiry_result(const bd_addr_t addr, uint32_t cod);
void bt_classic_input_inquiry_complete(void);
/* HID_SUBEVENT_CONNECTION_OPENED / _CLOSED: true when the link is the remote's (the caller then
 * leaves it alone: it is not a host) */
bool bt_classic_input_on_opened(uint8_t status, uint16_t cid, const bd_addr_t addr);
bool bt_classic_input_on_closed(uint16_t cid);
/* HCI_EVENT_PIN_CODE_REQUEST: true when it was the remote being registered and the active plugin
 * supplies a legacy PIN */
bool bt_classic_input_pin_request(const bd_addr_t addr);
/* The registered remote, or the one being registered: its HID channels need no authentication */
bool bt_classic_input_is_ours(const bd_addr_t addr);

/* A DATA packet on a HID link (bt_main.c registers it as the raw data hook of
 * build/patches/btstack.patch): true when it was the remote's, then turned into a button press or
 * release */
bool bt_classic_input_report(uint16_t hid_cid, const uint8_t *packet, uint16_t size);
/* The button name of a key code from the active input plugin; NULL for none */
const char *bt_classic_input_button_name(uint8_t code);
/* The other way: the key code of a button name of the input plugin, -1 for none. */
int bt_classic_input_button_code(const char *name);
/* The same for a passthrough to a "PS3:<code>" command: -1 too when the plugin does not declare
 * its codes as the BD Remote's (plugin_defs.h INPUT_CODE_SPACE_PS3). */
int bt_classic_input_ps3_code(const char *name);

/* Status (bt_status_json): the remote's address ("" none), its link, a registration running */
const char *bt_classic_input_addr_str(void);
bool bt_classic_input_connected(void);
bool bt_classic_input_pairing(void);

/* Does a device's Class of Device match the expected low 13 bits (any service bits)? */
static inline bool bt_classic_input_cod_matches(uint32_t cod, uint16_t want) {
    return (cod & 0x1FFF) == (want & 0x1FFF);
}

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_BT_CLASSIC_INPUT_H */
