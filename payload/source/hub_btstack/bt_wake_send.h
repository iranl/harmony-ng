#ifndef HARMONY_BT_WAKE_SEND_H
#define HARMONY_BT_WAKE_SEND_H

/* Sending the kept key (bt_wake_key.h) once its host's HID channel has opened and settled, and
 * the request reply that goes with it (bt_reply.h). Out of bt_main.c so that the host tests build
 * it with the fake BTstack; bt_main.c's packet handler only calls these two. */

#include <stdint.h>
#include "bt_state.h"

/* The HID channel cid of host addr opened: the key kept for that host (if fresh) goes out
 * WAKE_KEY_SETTLE_MS later, on that channel. A key kept for another host stays for its own open. */
void wake_key_schedule(uint16_t cid, const bd_addr_t addr);
/* The HID channel cid closed: a key waiting to go out on it is dropped (NACK link_closed) */
void wake_key_link_closed(uint16_t cid);

#endif
