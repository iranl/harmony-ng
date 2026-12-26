#ifndef CONFIG_SANITIZE_H
#define CONFIG_SANITIZE_H

#include <stddef.h>
#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The per-device send delays (interDeviceDelay, interKeyDelay, holdInterKeyDelay) are waited out
 * by the sender, which blocks the caller: a save outside 0..DEVICE_DELAY_MAX_MS is refused and a
 * loaded value above it is lowered to it. */
#define DEVICE_DELAY_MAX_MS 10000

/* Waits of an activity: a device's warm-up (powerOnDelay) and a Delay step of a sequence. A start
 * runs them in order and every request queues behind it, so a value with a few zeros too many
 * kept the Hub in "starting" for hours: a loaded or saved value above the limit is lowered. */
#define POWER_ON_DELAY_MAX_MS 120000
#define STEP_DELAY_MAX_MS 120000

/* Ordered source menu, or a list of discrete input command names. */
int input_profile_valid(const cJSON *profile);
int input_index(const cJSON *inputs, const char *name);
int input_targets_valid(const cJSON *targets);

/* A device's "pressMinRepeats" (the frames an infrared press sends after the first, as the
 * Logitech account's PressMinRepeats): 0..PRESS_MIN_REPEATS_MAX, a larger number is lowered.
 * Returns 1 with the value in *out for a number or a numeric text, 0 for "not set" (null, "",
 * a negative number: the Hub's default applies) and -1 for anything else. */
#define PRESS_MIN_REPEATS_MAX 20
int press_min_repeats_value(const cJSON *j, int *out);

#include "cmd_class.h"

/* Device command macros: max steps per macro command */
#define MACRO_STEPS_MAX 32
int sanitize_macro_steps(const cJSON *cmds, const cJSON *raw_steps, cJSON *out_steps,
                         const char *self_id, char *err, size_t err_sz);

void sanitize_devices_json(cJSON *root);
/* Like sanitize_devices_json(), but leaves a Home Assistant device's missing or non-string name
 * and its keyed commands' missing or non-string names intact so ha_import_merge() refuses them
 * with 400 (docs/API.md 12.3) instead of repairing or dropping them before the take. */
void sanitize_devices_json_for_import(cJSON *root);
int sanitize_devices_json_changed(cJSON *root);
int command_id_ok(const char *id);
void command_id_generate(const cJSON *cmds, char *out, size_t out_sz);
int command_same_slot(const cJSON *dev, const cJSON *a, const cJSON *b);
/* The steps of an activity's sequence, with those in the branches of its If steps; an If step the Hub cannot
 * run and a step of a type it does not know are kept (config_sequence_problem()) */
void sanitize_activity_steps(cJSON *steps);
/* The steps of a device's power sequence: no If steps there */
void sanitize_power_steps(cJSON *steps);
/* What the Hub cannot run in an activity's sequence: a step type it does not know, an If step that breaks the
 * rules of docs/API.md 4.6c. 0, or -1 with the step and the reason in why ("startSequence[3]: unknown step type
 * \"Loop\""). Nothing here depends on the devices. A save and an import refuse it, a load keeps the activity
 * and its start is refused. */
int config_sequence_problem(const cJSON *steps, const char *seq, char *why, size_t why_len);
/* The same for both sequences of an activity of activities.json */
int config_activity_problem(const cJSON *activity, char *why, size_t why_len);
/* A list that can hold no If step: a device's power sequence, POST /api/activity-test-sequence. As above. */
int no_if_steps(const cJSON *steps, const char *seq, char *why, size_t why_len);
void sanitize_activities_json(cJSON *root);
/* The same; returns 1 when the list was put in Display Order or an activity got an order */
int sanitize_activities_json_changed(cJSON *root);
/* HTTP/TCP devices (net_device.h): the stored httpPassword/httpToken as "" plus
 * hasHttpPassword/hasHttpToken; returns how many were masked */
int config_mask_device_secrets(cJSON *root);
int config_devices_have_secrets(const cJSON *root);
/* host name or IP address of an HTTP/TCP device */
int net_host_valid(const char *host);
/* an HTTP header name an HTTP device may set */
int net_header_name_ok(const char *name);
/* Command names as the sender matches them: the same once cleaned ('<', '>' and control
 * characters dropped, as stored), case ignored. A combined device (net_device.h) keeps each name
 * once: two commands of one name on two transports would leave the second unsendable. */
int command_names_same(const char *a, const char *b);

/* Device state (docs/API.md 13.1, 13.3): a device's "stateSource" and "stateProbe" */
enum { STATE_SRC_ASSUMED = 0, STATE_SRC_BT_LINK, STATE_SRC_PROBE, STATE_SRC_HA, STATE_SRC_PLUGIN };
#define STATE_PROBE_HOST_MAX 253
#define STATE_PROBE_PATH_MAX 255
#define STATE_PROBE_URL_MAX 255
typedef struct {
    int http;                            /* 1: one GET of path; 0: a TCP connection opened and closed */
    char host[STATE_PROBE_HOST_MAX + 1]; /* name or IPv4 address, as net_host_valid() takes it */
    int port;                            /* 1..65535 */
    char path[STATE_PROBE_PATH_MAX + 1]; /* HTTP only: "/..." with its query */
} state_probe_t;
/* STATE_SRC_* of a name ("bt_link", "probe", "ha", "plugin", "assumed"), -1 for anything else */
int state_source_from_name(const char *name);
const char *state_source_name(int src);
/* A "stateProbe" object: {"host", "port"} or {"url": "http://host[:port][/path]"}. 0 with the
 * target in out (may be NULL); -1 with the reason, which names the field, in err. */
int state_probe_parse(const cJSON *probe, state_probe_t *out, char *err, size_t err_sz);
/* The state source a device runs with (13.1): its stateSource when the device can have it, else
 * STATE_SRC_ASSUMED with the reason in why (naming the field; "" when the device has no source
 * or "assumed"). A probe device's target goes to target (may be NULL): its stateProbe, else
 * netHost:netPort of an HTTP or TCP device, or of a combined device's first http or tcp
 * transport (13.3). The 32-probe limit is the caller's. */
int device_state_source(const cJSON *dev, state_probe_t *target, char *why, size_t why_sz);

/* Linked devices (docs/API.md 3.12): "linkedDevices" holds the ids of the devices that work together
 * with this one, on both of them. They only decide whose events a plugin gets (plugin_events.h). */
#define DEVICE_LINKS_MAX 16
/* A device's list becomes this one (NULL, null or []: none), and the other devices of devs follow.
 * -1 with the reason in err and nothing changed: an id of its own, unknown, twice, one too many. */
int device_links_set(cJSON *devs, cJSON *dev, const cJSON *list, char *err, size_t err_sz);
/* No device of devs is linked to id any more (it is deleted, or combined into another). The save that
 * follows would leave the links out too, but as a mistake of the file, with a line in the log for each. */
void device_links_drop(cJSON *devs, const char *id);
/* Only links that can be kept, on both devices: what a load, a save and an import store */
void device_links_clean(cJSON *devs);
/* Drops the links of dev that only one of the two devices names: an import can put another device under
 * the id that a device the Hub keeps is linked to. */
void device_links_agreed(cJSON *devs, cJSON *dev);
/* 1 when dev names id in its links */
int device_links_has(const cJSON *dev, const char *id);
int device_command_name_count(const cJSON *dev, const char *name);
int device_commands_duplicate(const cJSON *dev, char *dup, size_t dup_sz);
int device_command_slot_shared(const cJSON *dev, const cJSON *cmd, char *dup, size_t dup_sz);

/* Text a client gets back unchanged in JSON: valid UTF-8 without control characters (U+0000 to
 * U+001F, U+007F to U+009F). The rule of a reported input (docs/API.md 13.4) and of an input name. */
int utf8_text_ok(const char *t);

/* Device inputs (docs/API.md 3.2, design section 5): "inputs" is a list of {"name", "command"},
 * a name and the device's command that selects it. Names are 1 to DEVICE_INPUT_NAME_MAX bytes of
 * utf8_text_ok() text, unique without case (ASCII letters, as command names); "command" names a
 * command of the device as the sender matches it (command_names_same) and is stored as that
 * command's name. At most DEVICE_INPUTS_MAX entries. The list lives only in the configuration
 * tree; a HomeAssistant device stores none: its list is the options of its input select (12.2). */
#define DEVICE_INPUTS_MAX 32
#define DEVICE_INPUT_NAME_MAX 63
/* A list as a save or an import sends it, checked against the device as it will be saved: 0 with
 * the list as it is stored in *canon (the caller owns it; an empty array for [], NULL for null),
 * or -1 with the reason, naming the entry ("inputs[2] \"HDMI 9\": ..."), in err. */
int device_inputs_check(const cJSON *inputs, const cJSON *dev, cJSON **canon, char *err, size_t err_sz);
/* Every plain device of a tree whose "inputs" is checked (an import): each list is replaced by its
 * stored form (removed when empty), or -1 with the reason, naming the device and the entry. */
int config_devices_check_inputs(cJSON *root, char *err, size_t err_sz);
/* The device's input list as clients see it (a new array the caller frees), NULL when it has none:
 * the stored list of a plain device; for a HomeAssistant device the string options of its first
 * exported select command of class "input" (or, without a class, with stateField "input"), each
 * as {"name": option, "command": that command's name}. */
cJSON *device_inputs_view(const cJSON *dev);
/* The input of the device called name, as the device stores it, or NULL: the exact name first,
 * then without case for ASCII letters. A HomeAssistant device's names are its input select's
 * options. The pointer lives in the device's tree (valid while the caller holds it). The check of
 * a reported "input" (13.4) uses it. */
const char *device_inputs_find(const cJSON *dev, const char *name);
/* A save of the device (was: as stored, now: as it will be) drops or renames an input that a condition of an
 * activity names (docs/API.md 4.6c): 1 with why, else 0. activities: activities.json. */
int config_input_dropped(const cJSON *activities, const char *dev_id, const cJSON *was, const cJSON *now, char *why, size_t why_len);
/* The device has an input list (its own, or a HomeAssistant device's view with at least one name):
 * a reported "input" must then be one of its names (13.4) */
int device_inputs_present(const cJSON *dev);
/* A command renamed by a save keeps its inputs: each entry follows the id its command had in
 * cmds_before (the commands before the save, only "id" and "name" are read) to the name the
 * command with that id has now, so a swap of two names keeps each entry on its command. An entry
 * whose command had no id, or whose id is gone, keeps its name. Returns how many entries changed. */
int device_inputs_follow_renames(cJSON *dev, const cJSON *cmds_before);
/* Read views (GET /api/inventory, GET /api/devices): 1 when a HomeAssistant device of the tree has
 * an input list, which config_devices_add_input_views() then adds to it (on the caller's copy). */
int config_devices_have_input_views(const cJSON *root);
int config_devices_add_input_views(cJSON *root);
/* The same answer without copying the tree (references to root's items, a new object only for a
 * HomeAssistant device with a view); free with cJSON_Delete() while root is still held. */
cJSON *config_devices_with_input_views(const cJSON *root);

#ifdef __cplusplus
}
#endif

#endif /* CONFIG_SANITIZE_H */
