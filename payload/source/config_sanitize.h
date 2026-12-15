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
void sanitize_activity_steps(cJSON *steps);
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
int device_command_name_count(const cJSON *dev, const char *name);
int device_commands_duplicate(const cJSON *dev, char *dup, size_t dup_sz);
int device_command_slot_shared(const cJSON *dev, const cJSON *cmd, char *dup, size_t dup_sz);

#ifdef __cplusplus
}
#endif

#endif /* CONFIG_SANITIZE_H */
