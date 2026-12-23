#ifndef RF_CMDSTATE_H
#define RF_CMDSTATE_H

#include "rf_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The reported state of commands on the remotes' screens (RF_MSG_UI_STATE, remotes that report
 * RF_CAP_UI_STATE). Home Assistant or a plugin reports the state of single commands of a device (docs/API.md
 * 13.4 "commands": the lights of a room behind one MQTT device, one command each); the daemon
 * writes them to DEVICE_STATE_CMD_FILE (device_state.h). Here they go to the buttons that send
 * those commands:
 *   - an on-screen or favourite button of an activity (its entry index in the button list),
 *   - a command row of the remote's device pages (device index, command index).
 * The config push records, for each slot, which button or row sends which device command (the
 * "targets", only those of devices with "stateSource": "ha" or "plugin"); rf_cmdstate_poll() sends each
 * change, acknowledged, four items to a frame. A remote that does not acknowledge (asleep) gets
 * what it missed the next time it is heard. While a config push, a plugin transfer or an OTA runs
 * nothing is sent. The targets of a slot are kept on flash with the
 * config version they belong to, so they still hold after a Hub restart while the remote keeps
 * that config.
 */

#define RF_CMDSTATE_MAX_TARGETS 256

typedef struct {
    uint8_t kind;   /* RF_UI_KIND_BUTTON or RF_UI_KIND_DEV_CMD */
    uint8_t a, b;   /* the entry index, or the device and command index */
    char dev[32];   /* the device id the button or row sends to */
    char cmd[64];   /* and the command name (up to 63 bytes, as a report's "commands" takes them) */
} rf_ui_target_t;

/* A target list under construction (the config push builds one per slot) */
typedef struct {
    rf_ui_target_t *t;
    int n;
    int full;       /* a target did not fit any more */
} rf_ui_targets_t;

/* Adds a target; ignored when the list is full (logged once per list) or dev or cmd do not fit. 0 or -1. */
int rf_ui_targets_add(rf_ui_targets_t *l, uint8_t kind, uint8_t a, uint8_t b, const char *dev, const char *cmd);
/* Adds all of from to l, as far as they fit */
void rf_ui_targets_append(rf_ui_targets_t *l, const rf_ui_targets_t *from);
void rf_ui_targets_free(rf_ui_targets_t *l);

/* The config push delivered config version ver to slot, with these targets: the remote starts
 * that config with nothing drawn, so every known state goes to it. Copies the list. */
void rf_cmdstate_set_targets(uint8_t slot, uint8_t ver, const rf_ui_targets_t *l);

/* The config push to slot failed part way: the remote may have dropped the marks it showed, so
 * all of its values go again once it holds a config whose targets are known */
void rf_cmdstate_push_failed(uint8_t slot);

/* The slot's remote is gone (unpaired, or moved to another slot): its targets are forgotten, in
 * memory and on flash. hub_rf sets it as g_rf_slot_forget_hook. */
void rf_cmdstate_forget(uint8_t slot);

/* The radio belongs to a transfer now (a config push, a plugin or an OTA): nothing is sent, the
 * changes wait. NULL (the default): never. Set once at start. */
void rf_cmdstate_set_hold(bool (*hold)(void));

/* From the activity sync loop: a change of the state file goes to every remote that shows it */
void rf_cmdstate_poll(void);

/* A frame came from the slot (the remote is awake): what it did not acknowledge goes again.
 * restarted: its VERSION_REPORT, a remote that (re)started and shows nothing. */
void rf_cmdstate_remote_heard(uint8_t slot, int restarted);

/* The state code and level of a device command in a state file text; the command name without case
 * for ASCII letters, as the sender finds commands. RF_UI_STATE_* and
 * 0..100 or RF_UI_LEVEL_NONE (separate for the tests) */
uint8_t rf_cmdstate_lookup(const char *text, const char *dev, const char *cmd, uint8_t *level);

/* Tests: other files (NULL: the defaults), and everything known forgotten */
void rf_cmdstate_set_files(const char *state_file, const char *targets_dir);

#ifdef __cplusplus
}
#endif

#endif /* RF_CMDSTATE_H */
