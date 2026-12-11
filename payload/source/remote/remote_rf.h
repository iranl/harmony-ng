#ifndef HARMONY_REMOTE_RF_H
#define HARMONY_REMOTE_RF_H

#include "remote_state.h"

#ifdef __cplusplus
extern "C" {
#endif

void rf_wake_and_reconnect(void);
/* The same re-sync for a hard key pressed while the screen is off: the caller sends the key frame
 * right after it, and for a moment every other rf_wake_and_reconnect() does nothing, so no second
 * re-sync is written behind that frame */
void rf_wake_for_key(void);
int rf_send_frame(rf_frame_t *frame);
extern bool g_rf_mute_acks;
void rf_send_button_event(uint16_t key_code, int value);
bool rf_kernel_has_time64(const char *release);
void rf_send_sync_query(void);
void rf_send_full_sync_request(void);
void rf_start_pairing(void);
void rf_stop_pairing(void);
void cc2544_clear_bonding(void);
void rf_perform_unpair_cleanup(bool notify_hub);
void rf_unpair(void);
void send_battery_status_rf(void);
void send_version_report_rf(void);
/* The remote's factory unit id (mfg partition), read once at start; empty when unreadable */
extern char g_remote_unit_id[32];
extern uint8_t g_remote_skin_id;   /* "skin" record of the mfg partition, 0 when missing */
/* RF_MSG_UNIT_ID with g_remote_unit_id; sent after every version report */
void send_unit_id_rf(void);
void send_remote_config_backup_rf(void);
void rf_send_activity_start(const char *act_id);
void rf_send_help_request(const char *act_id);
void rf_send_help_answer(const char *dev_id, bool on);
/* Sleep Timer: minutes 1..240 start it, 0 cancels it, RF_SLEEP_QUERY asks for the state */
void rf_send_sleep_request(const char *act_id, uint16_t minutes);
/* Bluetooth Pairing screen: RF_BTP_OP_* (rf_proto.h); dev_id for START, pin for PIN */
void rf_send_bt_pair_request(uint8_t op, uint8_t profile, const char *dev_id, const char *pin);
void rf_send_screen_button_press(const char *act_id, uint8_t btn_idx, const char *label);
void rf_send_favorite_button_press(const char *act_id, uint8_t btn_idx, const char *label);
int build_combined_activity_sequence(const char *from_id, const char *to_id, rf_act_step_t *out_steps, int max_steps, uint32_t *out_total_ms);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_REMOTE_RF_H */
