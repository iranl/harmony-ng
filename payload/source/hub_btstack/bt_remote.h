#ifndef HARMONY_BT_REMOTE_H
#define HARMONY_BT_REMOTE_H

#include "bt_state.h"

/* Bluetooth inputs (remotes, keyboards) with a slot of their own. One for now: pairing, the link and
 * the button map know a single input. bt_remote.c keeps each input's keys apart already. */
#ifndef BT_INPUT_MAX
#define BT_INPUT_MAX 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

const char *parse_button(const uint8_t *data, uint16_t len);
void trigger_http_post(const char *endpoint, const char *json_body);
char *read_entire_file(const char *path);
cJSON *get_cached_map(void);
void read_current_activity(char *out, size_t outlen);
int is_bt_device_id(const char *target);
bool is_remote_release_packet(const uint8_t *data, uint16_t len);
void dispatch_bd_button_event(const char *btn, int is_press);
void handle_gatt_notification_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size);
void handle_gatt_client_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size);
void bt_remote_on_disconnect(void);
void bt_remote_invalidate_map(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_BT_REMOTE_H */
