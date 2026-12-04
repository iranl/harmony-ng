#ifndef RF_BUTTON_LIST_H
#define RF_BUTTON_LIST_H

#include <stdint.h>
#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/* start/stop keys a push carries (the remote keeps MAX_ACT_TRIGGERS = 16 of them) */
#define RF_BUTTON_TRIGGERS_MAX 15

/* One RF_MSG_BUTTON_LIST_CHUNK entry of the config push */
typedef struct {
    char ctx[12];        /* activity of an on-screen button ("-1" = idle), a trigger's target, or
                            the activity a Help key belongs to */
    char label[16];
    uint8_t ctype;       /* 0x01 on-screen button, 0x00 hard key */
    uint8_t atype;       /* 0x01 device command, 0x02 activity start, 0x03 activity stop, 0x04 Help */
    uint8_t idx;         /* position in the activity's on-screen list or hard-key map */
    char icon[64];       /* an on-screen button's icon name ("bulb.png"), "" for none */
} rf_button_entry_t;

/*
 * The button list for a remote in activity mode, from the map's "activities" object.
 *
 * The remote uses two kinds of entries: on-screen buttons (its Devices view lists those of the
 * running activity, "-1" while idle) and the hard keys that start or stop an activity (it plays
 * the transition locally). Every other hard-key mapping stays on the Hub, which maps the raw key,
 * so it is not sent. The list starts with the start/stop keys of every activity (at most
 * RF_BUTTON_TRIGGERS_MAX, the remote keeps 16) and a PwrOff stop key when no activity maps PwrOff,
 * then the on-screen buttons of every activity; at most max entries. A limit therefore only ever
 * cuts on-screen buttons, also on a remote with an older firmware that keeps 48 entries.
 * help_keys (the remote reports RF_CAP_HELP_KEY) adds the hard keys mapped to Help, with the
 * activity they belong to; an older remote would take such a key for an activity start, and the
 * Hub then runs Help from the raw key. Returns the number of entries written.
 */
int rf_build_button_list(const cJSON *acts_map, rf_button_entry_t *out, int max, int help_keys);

/*
 * Resolves the command list pushed as RF_MSG_DEVICE_CMD_CHUNK for dev_id: returns
 * map["devices"][dev_id]["screen_buttons"] when it is a JSON array (*from_screen_buttons = 1),
 * otherwise dev_cmds (*from_screen_buttons = 0).
 */
const cJSON *rf_resolve_device_cmd_list(const cJSON *map, const char *dev_id,
                                        const cJSON *dev_cmds, int *from_screen_buttons);

/* Display label for one item of the list returned by rf_resolve_device_cmd_list(). */
const char *rf_device_cmd_label(const cJSON *item, int from_screen_buttons);

#ifdef __cplusplus
}
#endif

#endif /* RF_BUTTON_LIST_H */
