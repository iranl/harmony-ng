/* Home Assistant devices on the remote (docs/HARMONY_RF_PROTOCOL.md 5.3): the bridge's state and
 * the chosen icons (RF_MSG_HA_BRIDGE), the devices' states (RF_MSG_HA_STATE) and the values a
 * remote sends from a device page (RF_MSG_HA_VALUE). The devices themselves go in the config push
 * (rf_config_push.c, rf_ha_page.c).
 *
 * No frame is queued: a slot keeps a pending flag per device and the last content it ACKed, and a
 * frame is built from the latest state when it is sent. They go from a thread of their own, never
 * while a push or a remote update runs. */
#ifndef RF_HA_H
#define RF_HA_H

#include <stdint.h>
#include "rf_proto.h"
#include "cJSON.h"

/* hub_rf started: reads the bridge's state, the devices' states and the icons from hub_daemon,
 * then tells the remotes. Until all three are read no frame goes. */
void rf_ha_start(void);
/* Once a second from the main loop: a read that failed again after 5 s, frames a push or an
 * update held back, and a device list that changed (a page a remote no longer holds) */
void rf_ha_tick(void);

/* The bridge as hub_daemon last gave it: 1 connected, 0 not, -1 not known yet */
int rf_ha_bridge_state(void);
/* POST /api/rf/ha-bridge. Returns 1 if it changed. */
int rf_ha_bridge_set(int connected);
/* POST /api/rf/ha-state: the devices as GET /api/device-state lists them. all: the ids of every
 * device there is, so one it does not name is gone; NULL when only changes are given. Returns how
 * many changed, -1 for a body without "devices". */
int rf_ha_states_set(const cJSON *devices, const cJSON *all);
/* POST /api/rf/ha-icons: the icons chosen for the Home Assistant levels changed */
void rf_ha_icons_changed(void);

/* Slot is awake (a key, a sync request): it gets what it missed */
void rf_ha_heard(uint8_t slot);
/* remote_ui started on slot (its version report): it has neither the bridge's state nor the
 * devices'. same_config: it holds the Hub's config version; else a push follows, and nothing
 * goes before its end. */
void rf_ha_slot_started(uint8_t slot, int same_config);
/* The remote may have lost the states without a version report heard: a push that failed emptied its
 * tables, or it started and the report was lost. Everything goes again when it is next heard. */
void rf_ha_states_lost(uint8_t slot);
/* A push to slot was delivered and its pages are in g_rf_ha_pages: the custom images of the
 * chosen icons (but the ids in synced[], which it has), RF_MSG_HA_BRIDGE and the states go to it
 * now. From the push's thread. */
void rf_ha_after_push(uint8_t slot, const uint16_t *synced, int synced_count);

/* RF_MSG_HA_VALUE from slot. Returns the ACK status (RF_HA_VALUE_*). From the RF receive thread:
 * never waits. */
uint8_t rf_ha_value(uint8_t slot, const uint8_t *payload);

/* Test hooks: forget everything; the wait before a failed read is tried again */
void rf_ha_reset(void);
void rf_ha_set_read_retry_ms(int ms);

#endif
