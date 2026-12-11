#ifndef HARMONY_BT_BDR_H
#define HARMONY_BT_BDR_H

/* BD Remote bridge: a real Sony BD Remote Control registered to the Hub (not to the PlayStation
 * 3, which keeps one BD Remote: the Hub). Its key reports go unchanged to the PS3 host over the
 * Hub's own BD Remote link, so both work at once. The remote never authenticates and keeps no
 * link key: it connects to the Hub's HID channels on a key press, as it would to a PS3. */

#include "bt_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BDR_FILE "/data/harmony/bt_bd_remote"

void bt_bdr_init(void);

/* "bdr_pair": find a BD Remote in pairing mode (START + ENTER held) with a limited inquiry and
 * register it; "bdr_forget": drop it */
void bt_bdr_pair_start(void);
void bt_bdr_forget(void);

/* From bt_main.c's packet handler */
void bt_bdr_inquiry_result(const bd_addr_t addr, uint32_t cod);
void bt_bdr_inquiry_complete(void);
/* HID_SUBEVENT_CONNECTION_OPENED / _CLOSED: true when the link is the bridged remote's (the
 * caller then leaves it alone: it is not a host) */
bool bt_bdr_on_opened(uint8_t status, uint16_t cid, const bd_addr_t addr);
bool bt_bdr_on_closed(uint16_t cid);
/* HCI_EVENT_PIN_CODE_REQUEST: true when it was the remote being registered (answered "0000", the
 * BD Remote's legacy PIN) */
bool bt_bdr_pin_request(const bd_addr_t addr);
/* The bridged remote, or the one being registered */
bool bt_bdr_is_ours(const bd_addr_t addr);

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
