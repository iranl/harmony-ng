#ifndef HARMONY_BT_BDR_H
#define HARMONY_BT_BDR_H

/* A Sony BD Remote Control as a Hub input, like the BLE remote (bt_remote.c): each key becomes a
 * button name that goes through the remote map (bt_remote_map.json) for the current activity, so
 * a key does whatever the map says, for any device. The remote registers to the Hub as it would
 * to a PlayStation 3 and keeps no link key: it opens the Hub's HID channels when a key is
 * pressed and drops them when it sleeps. */

#include "bt_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BDR_FILE
#define BDR_FILE "/data/harmony/bt_bd_remote"
#endif

/* on_button: where the keys go, dispatch_button_event's signature (1 press, 2 hold, 0 release) */
void bt_bdr_init(void (*on_button)(const char *btn, int is_press));

/* "bdr_pair": find a BD Remote in pairing mode (START + ENTER held) with a limited inquiry and
 * register it; "bdr_forget": drop it */
void bt_bdr_pair_start(void);
void bt_bdr_forget(void);
/* Existing command timer, for a plugin stopped during pairing or a key hold. */
void bt_bdr_poll(void);

/* From bt_main.c's packet handler */
void bt_bdr_inquiry_result(const bd_addr_t addr, uint32_t cod);
void bt_bdr_inquiry_complete(void);
/* HID_SUBEVENT_CONNECTION_OPENED / _CLOSED: true when the link is the remote's (the caller then
 * leaves it alone: it is not a host) */
bool bt_bdr_on_opened(uint8_t status, uint16_t cid, const bd_addr_t addr);
bool bt_bdr_on_closed(uint16_t cid);
/* HCI_EVENT_PIN_CODE_REQUEST: true when it was the remote being registered (answered "0000", the
 * BD Remote's legacy PIN) */
bool bt_bdr_pin_request(const bd_addr_t addr);
/* The registered remote, or the one being registered: its HID channels need no authentication */
bool bt_bdr_is_ours(const bd_addr_t addr);

/* A DATA packet on a HID link (bt_main.c registers it as the raw data hook of
 * build/patches/btstack.patch): true when it was the remote's, then turned into a button press or
 * release */
bool bt_bdr_report(uint16_t hid_cid, const uint8_t *packet, uint16_t size);
/* The button name of a BD Remote key code: the BLE remote's names for the keys both have (up,
 * select, back, home, 0-9...; back is BACK, the Circle key), the key's own name in lower case for
 * the others (return, play, triangle, topmenu...); NULL for none */
const char *bt_bdr_button_name(uint8_t code);
/* The other way: the key code of a button name of the input plugin, -1 for none. All
 * bluetooth-bd-v1 plugins share one code space, so a PS3 output device takes it as it is. */
int bt_bdr_button_code(const char *name);

/* Status (bt_status_json): the remote's address ("" none), its link, a registration running */
const char *bt_bdr_addr_str(void);
bool bt_bdr_connected(void);
bool bt_bdr_pairing(void);

/* A BD Remote's class of device (peripheral, remote control), any service bits */
static inline bool bt_bdr_is_remote_cod(uint32_t cod) {
    return (cod & 0x1FFF) == 0x050C;
}

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_BT_BDR_H */
