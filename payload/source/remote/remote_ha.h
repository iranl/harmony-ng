/* Home Assistant devices from the Hub (docs/HARMONY_RF_PROTOCOL.md 5.3): their command kinds,
 * state fields, group, area, long labels and select options (RF_MSG_HA_DEVICE, RF_MSG_HA_TEXT),
 * the bridge's state (RF_MSG_HA_BRIDGE), the devices' states (RF_MSG_HA_STATE) and the values a
 * device page sends (RF_MSG_HA_VALUE). */
#ifndef REMOTE_HA_H
#define REMOTE_HA_H

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

#define REMOTE_HA_GROUP_SIZE  33  /* 1 to 32 characters (docs/API.md 12.3) */
#define REMOTE_HA_AREA_SIZE   64  /* 1 to 63 bytes */
#define REMOTE_HA_LABEL_SIZE  64  /* 1 to 63 bytes */
#define REMOTE_HA_OPTION_SIZE 32  /* 1 to 31 bytes */
#define REMOTE_HA_OPTIONS_MAX 16
#define REMOTE_HA_RANGE_SIZE  64  /* RF_HA_TEXT_RANGE: three numbers and a unit */
#define REMOTE_HA_UNIT_SIZE   16  /* 1 to 15 bytes */

/* The bridge as the Hub last told it: 1 connected, 0 away, -1 not told yet (drawn as available) */
extern volatile int g_ha_bridge;

/* CONFIG_END clear: a push starts, every Home Assistant table is emptied */
void remote_ha_clear(void);
/* The frames of the push and the bridge's state, on the RF thread (the caller ACKs) */
void remote_ha_device_frame(const uint8_t *payload);
void remote_ha_text_frame(const uint8_t *payload);
void remote_ha_bridge_frame(const uint8_t *payload);
void remote_ha_state_frame(const uint8_t *payload);

bool remote_ha_is_device(int dev);
/* The device's page has an order chosen on the Hub (RF_HA_DEV_OWN_ORDER) */
bool remote_ha_own_order(int dev);
/* RF_HA_KIND_* of the device's command at the Hub's command index; a button on another device */
uint8_t remote_ha_kind(int dev, int cmd_idx);
/* The command's whole label when RF_MSG_DEVICE_CMD_CHUNK could not carry it, else NULL */
const char *remote_ha_label(int dev, int cmd_idx);
int remote_ha_option_count(int dev, int cmd_idx);
const char *remote_ha_option(int dev, int cmd_idx, int opt);
const char *remote_ha_group(int dev);
const char *remote_ha_area(int dev);
/* The Home Assistant devices are greyed: the Hub said the bridge is away */
bool remote_ha_away(void);
/* The icon chosen on the Hub for a Home Assistant level (rf_ha_icon_index; 0 the "Home
 * Assistant" row): a stock icon id, a custom one (0x8000 set), 0 none (RF_MSG_HA_BRIDGE) */
uint16_t remote_ha_icon(int idx);

/* Whether a press of the command sends anything: not for RF_HA_KIND_NOT_SENDABLE or a kind this
 * remote does not know, which are shown greyed */
bool remote_ha_sendable(int dev, int cmd_idx);
/* The RF_MSG_HA_STATE field the command shows (RF_HA_FIELD_*) */
uint8_t remote_ha_field(int dev, int cmd_idx);

/* The device's power as the Hub last told it (RF_MSG_HA_STATE): 1 on, 0 off, -1 not known */
int remote_ha_power(int dev);
/* What a button or a switch shows: its field (power, muted) 1 or 0, -1 none or not known */
int remote_ha_flag(int dev, int cmd_idx);
/* What a slider (0..1000) or a select (option index) shows: the value this remote sent, for up to 6 s,
 * then its field as the Hub last told it; -1 none */
int remote_ha_value(int dev, int cmd_idx);
/* Thousandths a light's white (whole mireds) or colour (its own colour space) may be off when it comes back */
#define HA_COLOR_ROUNDING 20
/* The kelvin of a light's white at a value (0..1000), to the next 10 within its range; -1 without its range */
int remote_ha_kelvin(int dev, int value);
/* The range of a slider that stands for degrees (RF_HA_TEXT_RANGE): a thermostat's target */
typedef struct {
    double low, high, step;
    char unit[REMOTE_HA_UNIT_SIZE];
} remote_ha_range_t;
/* False for any other command */
bool remote_ha_range(int dev, int cmd_idx, remote_ha_range_t *r);
/* The value (0..1000) one step up (way 1) or down (-1) from one: the next multiple of the step from
 * the range's start, at most its ends */
int remote_ha_range_step(const remote_ha_range_t *r, int value, int way);
/* A value as text, "21.5 °C"; with as many decimals as the range and its step have */
void remote_ha_range_text(const remote_ha_range_t *r, int value, char *buf, size_t size);
/* The temperature of the device's room, short: "22.4°"; false when it is not known */
bool remote_ha_room_text(int dev, char *buf, size_t size);
/* The value a key goes on from: the one shown, else the last one this remote sent; -1 none */
int remote_ha_key_base(int dev, int cmd_idx);
/* Send RF_MSG_HA_VALUE for the device's command (label: as in RF_MSG_DEVICE_CMD_CHUNK), in place
 * of one still waiting for its ACK. Main thread, as remote_ha_tick(). Returns false when nothing
 * was sent. */
bool remote_ha_send_value(int dev, int cmd_idx, const char *label, uint8_t kind, unsigned value);
/* The same for a slider, REMOTE_HA_LATER_MS after the last call: presses that follow each other
 * send one value, shown at once. A push that starts meanwhile drops it. Main thread. */
#define REMOTE_HA_LATER_MS 1000
void remote_ha_send_later(int dev, int cmd_idx, const char *label, unsigned value);
/* Before a command that may switch the device off (dev -1: any thermostat, for a key, an activity or
 * one of its buttons): a value that waits goes now, and one of the device with no ACK yet is not sent
 * again. A target that came after the Off would switch the heating on again. Main thread. */
void remote_ha_command_follows(int dev);
/* RF_MSG_ACK from the Hub, on the RF thread: a value it refused is shown as not sent */
void remote_ha_note_ack(uint8_t seq, uint8_t status);
/* From the main loop: sends the value of remote_ha_send_later(), sends a value again that got no ACK,
 * gives up after the last try (a notice, and the last value the Hub told), and ends the 6 s a sent
 * value is kept */
void remote_ha_tick(uint64_t now_ms);

/* save_rf_config() / load_rf_config(): the device's Home Assistant fields as "ha" */
void remote_ha_save(cJSON *dev_obj, int dev);
void remote_ha_load(const cJSON *dev_obj, int dev);

#endif
