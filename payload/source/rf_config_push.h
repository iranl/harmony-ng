#ifndef RF_CONFIG_PUSH_H
#define RF_CONFIG_PUSH_H

#include "rf_state.h"
#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

void *config_push_worker(void *arg);
/* A push runs, or the one that ran is about to run again (POST /api/rf/restart waits) */
bool rf_config_push_active(void);
/* A push skipped while a remote update was prepared or sent is started once the update ended
 * without installing (an installed update makes the remote ask for a push itself). Called once a second
 * from the main loop; 1 when it started the push. */
int rf_config_push_retry_skipped(void);

/* The devices a push sends, from devices.json's list: the other devices first, then the exported
 * HomeAssistant ones, up to RF_MAX_DEVICES in all (docs/HARMONY_RF_PROTOCOL.md 5.3). *plain_count
 * is where the second kind starts; ha_left_out (may be NULL) counts those with no room. */
int rf_push_devices(const cJSON *devs_arr, const cJSON **out, char ids[][32], int *plain_count, int *ha_left_out);
/* The slot's order of them: order[p] is the index of the device at position p. Only the devices
 * the remote takes: the HomeAssistant ones with RF_CAP_HA_DEVICES, RF_LEGACY_MAX_DEVICES in all
 * without RF_CAP_ACT_UI_OPTS. Returns how many. Call with g_map_lock held. */
int rf_push_device_order(uint8_t slot, const cJSON *map, char ids[][32], int plain_count, int dev_count, uint8_t *order);

#ifdef __cplusplus
}
#endif

#endif /* RF_CONFIG_PUSH_H */
