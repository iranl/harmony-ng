#ifndef RF_BTPAIR_H
#define RF_BTPAIR_H

#include "rf_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The remote's Bluetooth Pairing screen: an RF_MSG_BT_PAIR_REQUEST frame starts or stops pairing
 * (/api/bt-pairing), answers a host's PIN request (/api/bt-pairing-pin) or asks for the state;
 * the remote gets RF_MSG_BT_PAIR_STATUS back. */
void rf_btpair_request(const rf_frame_t *f);

/* RF_BTP_PROMPT to the remote in use (slot 0: the touchscreen remote with the Bluetooth Pairing
 * screen heard last), on its own thread. 0 sent off, -1 no such remote. */
int rf_btpair_prompt(int slot, const char *dev_id, const char *name, uint8_t profile);

/* The status of hub_btstack's status file (its JSON text, NULL when there is none) for the remote:
 * RF_BTP_* code, and the host's address and name for RF_BTP_PIN_WAIT and RF_BTP_PAIRED.
 * before/n_before: the hosts' addresses ("AA:BB:..") when pairing started (n_before < 0: no
 * pairing started from a remote); ended_early: pairing ended before its time ran out and no
 * remote stopped it. Separate for the tests. */
uint8_t rf_btpair_status_from_json(const char *json, const char before[][18], int n_before, int ended_early,
                                   char *addr_out, size_t addr_len, char *name_out, size_t name_len);

/* "AA:BB:CC:DD:EE:FF" as six bytes; 0 when it is not an address */
/* The BD Remote bridge's state for the remote (RF_BTP_PROFILE_BDR), from hub_btstack's status:
 * OPEN while a registration runs (or `starting`, right after the request), else PAIRED with the
 * registered remote's address when `searched` is 0 or the search registered one (a new address,
 * or the same remote connected again), else OFF. NO_BT without a status. */
uint8_t rf_btpair_bdr_status(const char *json, const char *before, int searched, int starting, char *addr_out,
                             size_t addr_len);
int rf_btpair_parse_addr(const char *s, uint8_t out[6]);

#ifdef __cplusplus
}
#endif

#endif /* RF_BTPAIR_H */
