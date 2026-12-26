#ifndef HARMONY_RF_KEYMAP_H
#define HARMONY_RF_KEYMAP_H

#include "rf_state.h"
#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

extern pthread_mutex_t g_map_lock;
/* hub_daemon's key channel socket (hub_key_channel.h); tests point it elsewhere */
extern const char *g_rf_key_sock_path;

const char *map_button_code(uint8_t k0, uint8_t k1);
void dispatch_remote_button(uint8_t slot, const char *button_name, const char *action_state, const char *dev_id);
void enqueue_remote_button(uint8_t slot, const char *name, const char *action, const char *dev_id);
void enqueue_remote_screen_button(uint8_t slot, const char *act_or_dev, int btn_idx, int is_fav, const char *action);
void rf_keymap_tick_disambig(void);
void enqueue_remote_device_cmd(const char *dev_id, const char *cmd);
void enqueue_remote_device_cmd_id(const char *dev_id, const char *cmd, const char *cmd_id);
/* RF_VALUE_MAX: the JSON text of a binding's fixed value (docs/API.md 12.4): a number, or a
 * select option of at most HA_OPTION_MAX (31) bytes, quoted, each byte escaped at worst to 2
 * ("\\" or "\""), plus the end: 2 * 31 + 2 + 1 = 65 bytes. A larger option limit needs more. */
#define RF_VALUE_MAX 72
#include "ha_catalog.h"
_Static_assert(RF_VALUE_MAX >= 2 * HA_OPTION_MAX + 3, "RF_VALUE_MAX must hold an escaped select option");
/* A binding's fixed value as that JSON text, or its "by" (12.4) as the object {"by": -1}; "" when it
 * has neither */
void rf_binding_value(const cJSON *b, char *out, size_t len);
/* Adds that text to a message as its "value" or "by"; nothing for NULL or "" */
static inline void rf_value_to_json(cJSON *o, const char *value) {
    cJSON *v = value && value[0] ? cJSON_Parse(value) : NULL;
    if (!v) return;
    if (cJSON_IsObject(v)) {
        const cJSON *by = cJSON_GetObjectItemCaseSensitive(v, "by");
        if (cJSON_IsNumber(by)) cJSON_AddNumberToObject(o, "by", by->valuedouble);
        cJSON_Delete(v);
    } else {
        cJSON_AddItemToObject(o, "value", v);
    }
}
/* A screen button, favorite or device page command of slot, with its binding's fixed value (JSON
 * text, NULL: none) */
void enqueue_remote_device_cmd_slot(uint8_t slot, const char *dev_id, const char *cmd, const char *cmd_id,
                                    const char *tr, const char *plug, const char *value);
/* Same as enqueue_remote_device_cmd_slot() with an explicit action ("tap", "press", "hold", "release") and
 * the command's position on the remote's device page (the button event's screenButton), -1: not known */
void enqueue_remote_device_cmd_action(uint8_t slot, const char *dev_id, const char *cmd, const char *cmd_id,
                                      const char *tr, const char *plug, const char *value, const char *action, int screen_btn);
void enqueue_remote_device_cmd_ref(const char *dev_id, const char *cmd, const char *cmd_id,
                                   const char *tr, const char *plug);
void enqueue_remote_activity(const char *act_id);
/* A remote asked to restart the running activity act_id (RF_ACT_REQ_RESTART, #534) */
void enqueue_remote_activity_restart(const char *act_id);
/* A remote asked, after its confirm, to send the power offs again while off (RF_ACT_REQ_RESEND_OFF) */
void enqueue_remote_power_off_resend(void);
void *dispatch_worker(void *arg);
/* Set by rx_worker() (rf_spi.c) while it handles a packet: CLOCK_MONOTONIC ms right after the
 * read from /dev/rfspi, the time a key queued from that packet came in ("ts" on the key channel,
 * GET /api/latency); 0 on other threads, which take the time of the enqueue */
extern __thread uint64_t g_rf_key_rx_ms;
void handle_companion_packet(const uint8_t *pkt, size_t len);
const char *map_button_code(uint8_t k0, uint8_t k1);
const char *map_smart_keyboard_code(uint8_t sub_id, uint8_t mod, uint16_t key_code);
void check_companion_timeouts(void);

cJSON *get_remote_map_unlocked(uint8_t slot);
bool get_remote_screen_button(uint8_t slot, const char *act_or_dev, int btn_idx, char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz);
bool get_remote_screen_button_ref(uint8_t slot, const char *act_or_dev, int btn_idx, char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz, char *out_cmd_id, size_t cmd_id_sz, char *out_tr, size_t tr_sz, char *out_plug, size_t plug_sz, char *out_value, size_t value_sz);
bool get_remote_favorite_button_ref(uint8_t slot, const char *act_or_dev, int btn_idx, char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz, char *out_cmd_id, size_t cmd_id_sz, char *out_tr, size_t tr_sz, char *out_plug, size_t plug_sz, char *out_value, size_t value_sz);
bool get_remote_favorite_button(uint8_t slot, const char *act_or_dev, int btn_idx, char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz);
int get_remote_device_screen_button(uint8_t slot, const char *dev_id, int btn_idx, const char *prefix,
                                    char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz);
int get_remote_device_screen_button_ref(uint8_t slot, const char *dev_id, int btn_idx, const char *prefix,
                                        char *out_dev, size_t dev_sz, char *out_cmd, size_t cmd_sz,
                                        char *out_cmd_id, size_t cmd_id_sz,
                                        char *out_tr, size_t tr_sz, char *out_plug, size_t plug_sz,
                                        char *out_value, size_t value_sz);
bool rf_label_matches_prefix(const char *label, const char *prefix);
/* A HomeAssistant device of the bridge (docs/API.md 12.3): type HomeAssistant with ha.key. One
 * without ha.key is a plain device and is sent as any other. */
bool rf_is_ha_device(const cJSON *dev);
/* Whether an entry of dev's "commands" is the one a remote named: by what the push sent for it,
 * the label of a HomeAssistant device's command (12.2; its name when it has none), else the name */
bool rf_device_cmd_matches_prefix(const cJSON *dev, const cJSON *cmd, const char *prefix);
/* A screen button with an action the Hub runs itself ("sleep_timer" with "minutes"); true when it
 * had an action (one without minutes opens the remote's Sleep Timer screen: nothing to send) */
bool rf_keymap_screen_button_action(uint8_t slot, const char *act_or_dev, int btn_idx);
bool rf_keymap_favorite_button_action(uint8_t slot, const char *act_or_dev, int btn_idx);
int is_slot_direct_mode(uint8_t slot);
cJSON *get_remote_direct_map(int slot);

void dispatch_activity_to_daemon(const char *act_id);
/* POST /api/activity-restart for act_id (docs/API.md 4.3b) */
void dispatch_activity_restart_to_daemon(const char *act_id);
/* POST /api/poweroff {"resendOff": true} (docs/API.md 4.4) */
void dispatch_power_off_resend_to_daemon(void);
void dispatch_device_command_to_webui(const char *payload);
void get_current_activity(char *out, size_t outlen);
/* The target of the running switch (/tmp/activity_target); 0 when none is written */
int get_activity_target(char *out, size_t outlen);
void get_activity_name_by_id(const char *act_id, char *out_name, size_t out_len);

cJSON *rf_get_devices_cache(void);
void rf_devices_cache_lock(void);
void rf_devices_cache_unlock(void);
cJSON *rf_get_activities_cache(void);
void rf_activities_cache_lock(void);
void rf_activities_cache_unlock(void);
void rf_keymap_invalidate_devices_cache(void);
void rf_keymap_invalidate_activities_cache(void);
void rf_keymap_invalidate_map(uint8_t slot);

/* The key layer of a remote slot (1 to MAX_PAIRED_REMOTES), RAM only: while it is on, the keys of the map's
 * "layers" -> <name> object come before the running activity's own, where the name is the
 * activity's id for its own layer, or one set through rf_keymap_layer_set() (a device's menus,
 * say). It belongs to the run of the activity it was turned on in, and is off once the Hub
 * begins a switch (to another activity, to none, or to the same one again): the daemon counts
 * its switches in /tmp/activity_switches (get_activity_switches()), and a layer is on only
 * while that count is the one it was turned on at. A key bound as {"action": "layer_toggle", "on": {"deviceId", "command"},
 * "off": {"deviceId", "command"}} turns any layer off and sends "off", or, with none on, the
 * activity's own on and sends "on". active: 1 on (act_out = its activity, name_out = its name,
 * "" for the activity's own). set: name NULL or "" for the activity's own, letters, digits,
 * '_' and '-' otherwise, not digits only, and a layer the slot's map has; on only while an
 * activity runs and none is being started or stopped (a layer_toggle key turns none on then
 * either; a Help re-send is no start); off with a name turns off that layer only, and nothing
 * when another is on; -1 for a bad slot or name. A key's holds and its release send the command
 * its press sent, whatever the layer is by then, and nothing when the press sent none; a hold or
 * a release that comes 2 s or more after the key's last frame is no longer that press's. Off
 * (PowerOffActivity) stops the activity, once for a press, unless the layer that is on binds
 * it; a touchscreen remote stops the activity itself and never sends Off as a key. */
int rf_keymap_layer_active(uint8_t slot, char *act_out, size_t act_len, char *name_out, size_t name_len);
int rf_keymap_layer_set(uint8_t slot, int on, const char *name);
/* The layers are also written to RF_LAYER_FILE (remote_slots.h) at every change, for hub_btstack's
 * Bluetooth remote that shares a slot's. rf_keymap_layer_file_init() writes it at hub_rf's start,
 * with every layer off: a file from before a restart would name layers that are gone.
 * rf_keymap_layer_file_remove() removes it when hub_rf stops, and no later change writes it again:
 * a layer left on in it could not be turned off, with no hub_rf to ask. */
extern const char *g_rf_layer_file;
void rf_keymap_layer_file_init(void);
void rf_keymap_layer_file_remove(void);
/* The activity switches the daemon has begun (orchestrator.c), 0 when it has written none */
unsigned long get_activity_switches(void);

/* A client acting as a remote slot in the running activity (docs/API.md 4.12, 4.13): the key or
 * favorite is looked up as the slot's remote's would be, by the same code, and runs its press
 * only (no longPress or doublePress). What it did: */
typedef enum {
    RF_KEY_NONE = 0,       /* nothing to run */
    RF_KEY_COMMAND,        /* a device command, in dev, cmd, cmd_id, tr, plug, value */
    RF_KEY_ACTIVITY_START, /* start the activity in activity */
    RF_KEY_ACTIVITY_STOP,  /* stop the running activity */
    RF_KEY_HELP,           /* Help for the running activity */
    RF_KEY_SLEEP_TIMER,    /* set the sleep timer to sleep_minutes, 0 cancels it */
    RF_KEY_LAYER           /* a layer_toggle turned the slot's layer over and had nothing to send */
} rf_key_kind_t;
/* hub_rf runs none of them but the layer: the caller (hub_daemon, which asked over its API port
 * and may be waiting on its main loop) runs what the binding asks for, so its answer is the
 * outcome, and hub_rf never calls back into it during the request */

typedef struct {
    rf_key_kind_t kind;
    char dev[64], cmd[64], cmd_id[32], tr[16], plug[64];
    char value[RF_VALUE_MAX]; /* the binding's fixed value (JSON text), "" for none */
    char activity[64];
    int sleep_minutes;
    int switching; /* RF_KEY_NONE from a bound layer key: an activity switch is under way, so
                      the layer did not turn (RF_API_OK, not RF_API_UNBOUND) */
} rf_key_result_t;

typedef enum {
    RF_API_OK = 0,
    RF_API_INVALID_SLOT,     /* not 1 to MAX_PAIRED_REMOTES */
    RF_API_BAD_REQUEST,      /* no button or label, an action other than tap, press, hold, release */
    RF_API_NO_MAP,           /* the slot has no map file (or one that does not parse) */
    RF_API_NO_ACTIVITY,      /* nothing runs: no favorites, and a key the map binds nowhere */
    RF_API_UNBOUND,          /* the key or favorite ran nothing: nothing was sent */
    RF_API_UNKNOWN_FAVORITE  /* the running activity has no favorite with that label */
} rf_api_reason_t;

/* Called when the long press of a key or an on-screen button of slot fires while it is held,
 * once per long press and before its action runs (from the dispatch thread). button: the key's name,
 * NULL for an on-screen button. Set it before dispatch_worker starts; NULL (the default) for none. */
typedef void (*rf_long_press_cb_t)(uint8_t slot, const char *button);
void rf_keymap_on_long_press(rf_long_press_cb_t cb);

/* "ok", "invalid_slot", "bad_request", "no_map", "no_activity", "unbound", "unknown_favorite" */
const char *rf_api_reason_str(rf_api_reason_t r);
/* "command", "activity_start", "activity_stop", "help", "sleep_timer", "layer", "none" */
const char *rf_key_kind_str(rf_key_kind_t k);
/* A key of slot: button a key name (letters, digits, '_' and '-', under 64 bytes), action "tap",
 * "press", "hold" or "release". Shares the slot's held-key state with its remote: a hold or a
 * release acts only on a key a press left held, and is RF_API_OK with RF_KEY_NONE otherwise.
 * A hold more than 2 s after the key's last press or hold repeats nothing; a release up to 10 s
 * (HW_HOLD_MAX_MS) after it hands back the release of the command the press stored (not a new
 * lookup), an older one nothing. */
rf_api_reason_t rf_keymap_api_key(uint8_t slot, const char *button, const char *action, rf_key_result_t *out);
/* The running activity's favorite whose label matches (ASCII case ignored; the first in the
 * list when several do), tapped */
rf_api_reason_t rf_keymap_api_favorite(uint8_t slot, const char *label, rf_key_result_t *out);
/* {"activity", "enabled", "favorites": [{"label", "icon", "deviceId", "command", "action"}]} of
 * activity (NULL: the running one); NULL with *reason set when there is none */
cJSON *rf_keymap_api_favorites(uint8_t slot, const char *activity, rf_api_reason_t *reason);
/* {"activity", "layer", "keys": [names]}: the keys whose press does something now, after the
 * layer that is on and the fallback entries; NULL with *reason set */
cJSON *rf_keymap_api_keys(uint8_t slot, rf_api_reason_t *reason);
/* The same for activity (NULL or the running one: as rf_keymap_api_keys(); another one: its keys
 * as they would be once it runs, with no layer on, and the slot's layer left as it is). detail:
 * also "bindings": {name: what its press runs, in the fields of POST /api/activity-key's answer,
 * with "longPress" and "doublePress" when the binding has them} (docs/API.md 4.12) */
cJSON *rf_keymap_api_keys_ex(uint8_t slot, const char *activity, int detail, rf_api_reason_t *reason);
/* rf_keymap_api_keys_ex() with detail for activity as it is with no layer on, also when it runs
 * (the bindings a remote may send by itself, rf_ir_push.c); NULL when the slot has no map */
cJSON *rf_keymap_bindings_no_layer(uint8_t slot, const char *activity);
/* Set on the receive thread while it queues a key frame: its RF_FLAG_IR_SENT and
 * RF_FLAG_IR_TOGGLE bits, which the key channel then carries as "irSent" and "irToggle" */
extern __thread uint8_t g_rf_key_ir_flags;

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_RF_KEYMAP_H */
