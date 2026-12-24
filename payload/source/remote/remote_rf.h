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
void remote_rf_note_key_ack(uint8_t seq);
bool rf_kernel_has_time64(const char *release);
extern const char *g_rf_libc_dir;
uint8_t rf_rootfs_libc_id(void);
void rf_send_sync_query(void);
void rf_send_full_sync_request(void);
/* Opens the radio, up to <tries> times 100 ms apart (its driver can be late at boot). -1 when it
 * does not open: g_rf_open_errno says why, the log and the pairing screen show it */
int rf_open_device(const char *path, int tries);
/* Asks the CC2544 for the remote's own RF address and the paired Hub's */
void rf_query_device_info(void);
/* The same again, every 2 s at most, while the own address is not known */
void rf_retry_device_info(uint64_t now_ms);
void rf_start_pairing(void);
void rf_stop_pairing(void);
/* Zeroes the radio's stored Hub pipes (0x20, 0x30) and asks for pipe 0x20 back; while the
 * answer still names a Hub, rf_note_pipe20_reply() clears again, twice at most */
void cc2544_clear_bonding(void);
/* RF receive thread: a pipe 0x20 reply (11 FF 83 B5 20 ...), Hub address at addr */
void rf_note_pipe20_reply(const uint8_t addr[4]);
/* The radio reports the Hub this remote was last unpaired from, and nothing paired it since */
bool rf_hub_addr_is_stale(const uint8_t addr[4]);
/* A pairing was accepted or a Hub frame came in: no address is stale any more. Not on a link
 * status alone, which a radio that kept the old pipes can still report. */
void rf_forget_unpaired_hub(void);
void rf_perform_unpair_cleanup(bool notify_hub);
void rf_unpair(void);
void send_battery_status_rf(void);
void send_version_report_rf(void);
/* The remote's factory unit id (mfg partition), read once at start; empty when unreadable */
extern char g_remote_unit_id[32];
extern uint8_t g_remote_skin_id;   /* "skin" record of the mfg partition, 0 when missing */
/* Settings and key hints name the two capacitive keys under the screen as printed: Activities and
 * Devices on the Elite family (the stock UI's "hops" layout, docs/HARMONY_RF_PROTOCOL.md), also
 * when the skin is unreadable; a star and a house on the others. The star and house are documented
 * for the Ultimate (2013, docs/FIRST_INSTALL_REMOTE.md) and a Touch owner calls it the home button
 * (#463); for the Ultimate One and Ultimate Home they follow the stock UI's "juniper" layout. The
 * Pro 2400 is counted with the Elite by its hardware family, not checked on one. */
static inline bool remote_keys_activities_devices(void) {
    return g_remote_skin_id == 0 || g_remote_skin_id == RF_SKIN_ELITE || g_remote_skin_id == RF_SKIN_950 ||
           g_remote_skin_id == RF_SKIN_PRO_2400;
}
/* RF_MSG_UNIT_ID with g_remote_unit_id; sent after every version report */
void send_unit_id_rf(void);
void send_remote_config_backup_rf(void);
void rf_send_activity_start(const char *act_id);
/* RF_MSG_ACTIVITY_REQUEST with its flags byte (RF_ACT_REQ_RESTART: restart the running activity, RF_ACT_REQ_RESEND_OFF: power offs again while off, #534) */
void rf_send_activity_request(const char *act_id, uint8_t flags);
void rf_send_help_request(const char *act_id);
void rf_send_help_answer(const char *dev_id, bool on);
/* RF_MSG_FIX_REQUEST: op RF_FIX_*, dev_id "" for the list; nr names the request */
void rf_send_fix_request(uint8_t op, const char *act_id, const char *dev_id, uint8_t nr);
/* Sleep Timer: minutes 1..240 start it, 0 cancels it, RF_SLEEP_QUERY asks for the state */
void rf_send_sleep_request(const char *act_id, uint16_t minutes);
void rf_send_screen_button_press(const char *act_id, uint8_t btn_idx, const char *label);
void rf_send_favorite_button_press(const char *act_id, uint8_t btn_idx, const char *label);
void rf_send_screen_button_action(const char *act_id, uint8_t btn_idx, const char *label, bool is_fav, uint8_t action_flag);
int build_combined_activity_sequence(const char *from_id, const char *to_id, rf_act_step_t *out_steps, int max_steps, uint32_t *out_total_ms);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_REMOTE_RF_H */
