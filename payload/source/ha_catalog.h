#ifndef HARMONY_HA_CATALOG_H
#define HARMONY_HA_CATALOG_H

/*
 * Home Assistant bridge, the catalog side (docs/API.md 12.2 and 12.3): the rules a catalog must
 * meet, how it is merged into the devices.json tree, the references that keep a device or a
 * command that left the export, and their removal. Pure functions on cJSON trees: no file, no
 * lock, no thread, so the unit tests link this file with cJSON alone (tests/test_ha_catalog.c).
 * ha_bridge.c runs them under the config store's lock.
 *
 * A Home Assistant device in devices.json:
 *   {"id", "name", "type": "HomeAssistant", "source": "ha", "group", "area" (string or null),
 *    "stateSource": "ha" (only for an entry with "state": true), "powerOnDelay", ...,
 *    "ha": {"key", "exported"},
 *    "commands": [{"id", "name", "label", "transport": "ha", "kind", "options", "class",
 *                  "stateField", "range", "step", "unit", "by", "ha": {"key", "exported"}}]}
 * A Combined device's command on the "ha" transport: {"id", "name", "transport": "ha",
 *   "ha": {"device": "<id of a HomeAssistant device>", "key": "<command key>"}}.
 */

#include "cJSON.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HA_DEVICE_TYPE "HomeAssistant"
#define HA_MAX_DEVICES 64        /* HomeAssistant devices the Hub keeps, exported or not */
#define HA_MAX_COMMANDS 24       /* commands of one catalog entry */
#define HA_MAX_OPTIONS 16
#define HA_KEY_MAX 64            /* entry and command keys */
#define HA_GROUP_MAX 32
#define HA_TEXT_MAX 63           /* names, labels, area, the instance name (bytes) */
#define HA_OPTION_MAX 31
#define HA_UNIT_MAX 15           /* the unit of a level's range (bytes) */
#define HA_RANGE_MIN (-999)      /* and its ends */
#define HA_RANGE_MAX 9999
#define HA_RETIRED_MAX 256       /* haRetiredIds keeps the last 256 */
#define HA_ERR_MAX 256
#define HA_ID_MAX 2000000000L    /* higher device ids are not counted: max + 1 stays in a 32-bit long */

/* A Home Assistant device: type "HomeAssistant" (any case) with a string ha.key (12.3). A device
 * of that type without ha.key (left by a downgrade) is a plain device. */
int ha_is_device(const cJSON *dev);
/* type "HomeAssistant" (any case), with or without ha.key: what an import drops from its file */
int ha_is_typed(const cJSON *dev);
/* its ha.exported (a HomeAssistant device without the flag counts as exported) */
int ha_is_exported(const cJSON *item);
/* ha.key of a device or a command, NULL without one */
const char *ha_key_of(const cJSON *item);
/* The id of a device as text ("" without a usable one) */
void ha_id_text(const cJSON *dev, char *out, size_t out_sz);
/* The HomeAssistant device with that id, NULL when none */
cJSON *ha_find_device(cJSON *devices_root, const char *id);
/* Its command whose ha.key is key, NULL when none */
cJSON *ha_find_command(const cJSON *dev, const char *key);

/* ------------------------------------------------------------------------------------------ */
/* Ids: haNextId and haRetiredIds (12.2 "Ids are not reused"), owned by the caller */
typedef struct {
    long next_id;
    cJSON *retired; /* array of id strings, oldest first, at most HA_RETIRED_MAX */
    cJSON *removed; /* optional (NULL: not wanted): ha_prune appends the ids of devices it removed */
} ha_ids_t;

/* The highest numeric device id in the tree (0 when none) */
long ha_max_device_id(const cJSON *devices_root);
/* 1 when id is in retired */
int ha_id_retired(const cJSON *retired, const char *id);
/* Appends id (once), dropping the oldest past HA_RETIRED_MAX */
void ha_retire_id(cJSON *retired, const char *id);

/* ------------------------------------------------------------------------------------------ */
/* References (12.3 "Leaving the export"). refs is an object keyed by device id:
 *   {"<id>": {"d": true when something other than the device itself names it,
 *             "n": {"<command name, lower case>": true}, "k": {"<command key>": true}}}
 * Built with ha_refs_new and the ha_refs_add_* walkers; freed with cJSON_Delete. */
cJSON *ha_refs_new(void);
/* Any "deviceId" or "targetDevice" below tree names a device (with "command" next to it: that
 * command), and any "deviceIds" list names its devices: activities, remote maps (key bindings and
 * screen buttons), bt_remote_map.json */
void ha_refs_add_tree(cJSON *refs, const cJSON *tree);
/* A remote map (remote_slotN_map.json, bt_remote_map.json), counted as 3.3 counts it
 * (http_api_devices.c map_keys_using): a device's own page ("devices/<id>") does not keep that
 * device (its commands named there stay), and sections no editor shows do not count at all: the
 * key layers ("layers/<name>"), sections of activities that devices_root/activities_root no
 * longer have (except "-1" and "default") and pages of devices that no longer exist */
void ha_refs_add_map(cJSON *refs, const cJSON *map, const cJSON *devices_root, const cJSON *activities_root);
/* What devices name: power sequences (a device's own steps name only its commands, not the
 * device), btTriggerDeviceId and btTriggerCommandName, Combined devices' "ha" commands */
void ha_refs_add_devices(cJSON *refs, const cJSON *devices_root);
int ha_refs_device(const cJSON *refs, const char *id);
int ha_refs_command(const cJSON *refs, const char *id, const char *name, const char *key);

/* Removes every HomeAssistant device with exported false that nothing names, and every command
 * with exported false nothing names; the ids of removed devices go to ids->retired. Returns the
 * number of devices and commands removed. */
int ha_prune(cJSON *devices_root, const cJSON *refs, ha_ids_t *ids);
/* Forget (12.6): every HomeAssistant device and command leaves the export, then ha_prune.
 * *removed and *kept: devices removed and kept. Returns 1 when the tree changed. */
int ha_unexport_all(cJSON *devices_root, const cJSON *refs, ha_ids_t *ids, int *removed, int *kept);
/* HomeAssistant devices the tree keeps, and those of them with exported false */
void ha_counts(const cJSON *devices_root, int *devices, int *not_exported);
/* 1 when a HomeAssistant device or command of the tree has exported false (only then can a save
 * leave something to remove) */
int ha_any_unexported(const cJSON *devices_root);

/* ------------------------------------------------------------------------------------------ */
/* The catalog (12.2) */

/* The format rules that need no stored state: 0, or 400 with the reason in err (the entry, the
 * command and the field) */
int ha_catalog_check(const cJSON *catalog, char *err, size_t err_len);

typedef struct {
    int code;              /* 0 applied (or nothing to apply), else the refusal's code */
    char error[HA_ERR_MAX];
    int changed;           /* the devices tree changed (it must be written) */
    int removed;           /* devices and commands removed as unreferenced */
    cJSON *devices;        /* ack "devices": [{"key", "deviceId"}] */
    cJSON *kept_names;     /* ack "keptNames" */
    cJSON *clashes;        /* 400 "clashes", NULL when none */
    cJSON *over;           /* 400 "at most 64": the devices with exported false still kept */
} ha_merge_result_t;

void ha_merge_result_free(ha_merge_result_t *res);

/* Merges a checked catalog into devices_root (a copy the caller owns): updates the stored
 * entries by key, creates the new ones after every other device (ids from ids->next_id), marks
 * those it no longer lists exported false and removes what nothing names (refs, built from the
 * tree before the merge plus activities and maps). On a refusal (res->code 400) the tree may be
 * half changed: drop it. ids is changed only on success. */
int ha_catalog_merge(cJSON *devices_root, const cJSON *catalog, const cJSON *refs, ha_ids_t *ids,
                     ha_merge_result_t *res);

/* ------------------------------------------------------------------------------------------ */
/* Rules for the other writers */

/* The HomeAssistant device other than self_id whose name or id equals name (case ignored),
 * NULL when none: device-save and an import refuse such a name (12.2) */
const cJSON *ha_name_clash(const cJSON *devices_root, const char *name, const char *self_id);
/* device-save on a HomeAssistant device (12.3 "What may change them"): applies the fields it may
 * change from the save p to dev; 0, or 400 with the reason in err when a catalog field differs
 * from the stored value (or a power sequence names another device's command) */
int ha_device_save_apply(cJSON *dev, const cJSON *p, char *err, size_t err_len);
/* A Combined device's commands on the "ha" transport, against the tree: each must point at a
 * HomeAssistant device with that command, and a command that old_dev did not have yet at an
 * exported one. 0 or 400 with err. old_dev may be NULL (a new device). */
int ha_combined_check(const cJSON *devices_root, const cJSON *dev, const cJSON *old_dev,
                      char *err, size_t err_len);

/* A Combined device's command saved on the "ha" transport: keeps only id and name, sets
 * transport "ha" and ha {device, key} from req's "ha" (else the stored one) */
void ha_command_shape(cJSON *cmd, const cJSON *req);

/* An import of devices (9.2, 12.3 "Import").
 * - The Hub has a HomeAssistant device or a stored instance (have_instance): drops every device
 *   of type HomeAssistant from the file, refuses (400, err naming the ids) the file's devices
 *   whose name or id is the name or id of a stored one or whose id is in retired (haRetiredIds,
 *   may be NULL), and appends the stored ones.
 * - Otherwise ("Import on a Hub without them"): takes the file's devices of type HomeAssistant
 *   that have ha.key, with their ids, every device and command exported false (commands without
 *   ha.key dropped), after every other device; the rules of 12.2 apply (at most 64, names and ids
 *   distinct, keys once): 400 when one is broken. *taken_max (may be NULL): the highest numeric
 *   id taken, 0 when none (the caller raises haNextId above it; whether any was taken is not told
 *   by it: ids need not be numbers). The others of that type are dropped. */
int ha_import_merge(cJSON *imported_root, const cJSON *stored_root, const cJSON *retired, int have_instance,
                    long *taken_max, char *err, size_t err_len);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_HA_CATALOG_H */
