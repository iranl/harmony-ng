#ifndef RF_BUTTON_LIST_H
#define RF_BUTTON_LIST_H

#include <stdint.h>
#include <stdlib.h>
#include "cJSON.h"
#include "rf_label.h"

#ifdef __cplusplus
extern "C" {
#endif

/* start/stop and Help keys a push carries; Sleep Timer keys come after them, at most
 * RF_SLEEP_TRIGGERS_MAX (rf_proto.h). The remote keeps MAX_ACT_TRIGGERS = 1 + 15 + 24 of them (its own
 * PwrOff first); one older than that keeps 16, so the Sleep Timer keys are the ones it drops. */
#define RF_BUTTON_TRIGGERS_MAX 15

/* One RF_MSG_BUTTON_LIST_CHUNK entry of the config push */
typedef struct {
    char ctx[12];        /* activity of an on-screen button ("-1" = idle), a trigger's target, or
                            the activity a Help key belongs to */
    char label[RF_BUTTON_LABEL_SIZE];
    uint8_t ctype;       /* 0x01 on-screen button, 0x00 hard key, 0x02 favorite grid button */
    uint8_t atype;       /* 0x01 device command, 0x02 activity start, 0x03 activity stop, 0x04 Help */
    uint8_t idx;         /* position in the activity's on-screen/favorite list or hard-key map */
    uint8_t width;       /* RF_BTN_WIDTH_FULL / _HALF / _THIRD (screen_buttons only) */
    uint8_t icon_only;   /* 1 = hide label when icon present */
    uint8_t confirm;     /* 1 = require second press within 4s */
    uint8_t has_long;    /* 1 = button has a longPress binding */
    uint8_t has_double;  /* 1 = button has a doublePress binding */
    char icon[64];       /* an on-screen / favorite button's icon name ("bulb.png"), "" for none */
    char dev[32];        /* an on-screen / favorite button's "deviceId", "" for none (UI state, rf_cmdstate.h) */
    char cmd[48];        /* and its "command", "" for none */
} rf_button_entry_t;

/*
 * The button list for a remote in activity mode, from a slot's key map: its "activities" object,
 * or the top-level entries of an older map ("devices" and "layers" are no activity, as in
 * rf_keymap.c).
 *
 * The remote uses two kinds of entries: on-screen buttons (its Devices view lists those of the
 * running activity, "-1" while idle) and the hard keys that start or stop an activity (it plays
 * the transition locally). On-screen buttons are only pushed from a map's "activities" object: the
 * Hub's screen-button lookups read only it, so a flat map's buttons would reach the remote and do
 * nothing. Every other hard-key mapping stays on the Hub, which maps the raw key,
 * so it is not sent. The remote matches a start or stop key by name in every activity, so a start
 * or stop key is sent only when the Hub would do the same in every activity: the entry it falls
 * back to for a key an activity does not bind ("-1", else "default", else the map's only activity:
 * rf_keymap.c) binds it that way, and no activity or layer binds the name to something else (a
 * command, another activity; a layer comes first in the Hub's lookup and may be on). Any other
 * such key stays on the Hub, which maps the raw key per activity (and starts the activity without
 * the remote's Confirm question). PwrOff and PowerOffActivity are pushed from any activity that
 * binds them to a start or a stop, not only the fallback entry: they only need no activity or layer
 * binding the name otherwise. On a touch remote this is moot for PwrOff, which it always plays as a
 * stop itself (remote_config.c init_act_triggers(), remote_input.c remote_key_down()), so a
 * layer's PwrOff binding is never reached from it. The list starts with these keys (at
 * most RF_BUTTON_TRIGGERS_MAX) and a PwrOff stop key when no activity maps
 * PwrOff, then the on-screen buttons of every activity; at most max entries. A limit therefore only
 * ever cuts on-screen buttons, also on a remote with an older firmware that keeps 48 entries.
 * help_keys (the remote reports RF_CAP_HELP_KEY) adds the hard keys mapped to Help, with the
 * activity they belong to; an older remote would take such a key for an activity start, and the
 * Hub then runs Help from the raw key. Returns the number of entries written.
 *
 * sleep_menu (the remote reports RF_CAP_SLEEP_TIMER) sends an entry bound to {"action":
 * "sleep_timer"} without minutes, a hard key or an on-screen button, with the action type
 * RF_ATYPE_SLEEP_MENU: the remote opens its Sleep Timer screen. Without it such a hard key stays
 * on the Hub and such an on-screen button is a plain one (the Hub does nothing for it). Such hard
 * keys come after the start/stop and Help keys, at most RF_SLEEP_TRIGGERS_MAX of them, so they can
 * never push one out.
 */
int rf_build_button_list(const cJSON *map, rf_button_entry_t *out, int max, int help_keys, int sleep_menu);

/* The minutes of a {"action": "sleep_timer"} binding, accepted as POST /api/sleep-timer accepts
 * them (http_api_activities.c): a whole number, or a string of decimal digits, 0..240 (0
 * cancels). -1 for anything the API answers 400 to (missing, null, 30.5, "30.0", "abc", 500):
 * the binding then opens the remote's Sleep Timer screen, so it never cancels the timer by
 * mistake. */
static inline int rf_sleep_binding_minutes(const cJSON *b) {
    const cJSON *jm = cJSON_GetObjectItemCaseSensitive(b, "minutes");
    long v = -1;
    if (cJSON_IsNumber(jm)) {
        double d = jm->valuedouble;
        if (d >= 0 && d <= 240 && d == (double)(int)d) v = (long)d;
    } else if (cJSON_IsString(jm) && jm->valuestring[0]) {
        char *end = NULL;
        long n = strtol(jm->valuestring, &end, 10);
        if (end && *end == '\0') v = n;
    }
    return (v >= 0 && v <= 240) ? (int)v : -1;
}

/* The same, from the same map, with the configured activities (act_ids, not "-1"): a Sleep Timer
 * key of the fallback layout ("-1", else "default") becomes one entry for each activity that does
 * not map that key itself, since the remote opens the screen only for a key of the running
 * activity. Without act_ids it keeps the layout's own context, as rf_build_button_list() does. */
int rf_build_button_list_ex(const cJSON *map, rf_button_entry_t *out, int max, int help_keys, int sleep_menu,
                            const char *const *act_ids, int n_act_ids);
int rf_build_button_list_opts(const cJSON *map, rf_button_entry_t *out, int max, int help_keys, int sleep_menu,
                              int favorites_cap, const char *const *act_ids, int n_act_ids);

/* The map entry the Hub's key lookup falls back to for a key the running activity does not bind,
 * and with no activity running (rf_keymap.c fallback_activity_obj()): "-1", else "default", else
 * the map's only activity that binds anything. NULL when there is none. */
const cJSON *rf_map_fallback_entry(const cJSON *map);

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
