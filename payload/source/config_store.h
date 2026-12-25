#ifndef CONFIG_STORE_H
#define CONFIG_STORE_H

#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"
#include "step_condition.h"

/* The activity engine's device table (struct ir_inventory). 96 since the Home Assistant bridge
 * (docs/API.md 12.3: up to 64 HomeAssistant devices after the real ones). A host build may raise
 * these with -D in its EXTRA_CFLAGS (harmony-ng-linux's build.sh does); a config with more, restored
 * onto a Hub, keeps only the first ones. */
#ifndef MAX_IR_DEVICES
#define MAX_IR_DEVICES 96
#endif
#ifndef MAX_IR_COMMANDS
#define MAX_IR_COMMANDS 512
#endif
#ifndef MAX_ACTIVITIES
#define MAX_ACTIVITIES 24
#endif
#ifndef MAX_ACTIVITY_STEPS
#define MAX_ACTIVITY_STEPS 64
#endif
#ifndef MAX_INPUT_TARGETS
#define MAX_INPUT_TARGETS 8
#endif

#define BT_TEXT_FIFO "/tmp/bthid_input"

#define HARMONY_DIR "/data/harmony"
#define HARMONY_CONFIG_DIR "/data/harmony/config"
#define HARMONY_DEVICES_FILE "/data/harmony/config/devices.json"
#define HARMONY_ACTIVITIES_FILE "/data/harmony/config/activities.json"
#define HARMONY_REMOTES_FILE "/data/harmony/config/remotes.json"
#define HARMONY_SETTINGS_FILE "/data/harmony/config/settings.json"
#define HARMONY_MQTT_FILE "/data/harmony/mqtt.json"

struct activity_step {
    char type[32];
    char device_id[32];
    char command[80];
    char command_id[32];
    char transport[16];
    char plugin[64];
    char value[33]; /* STEP_VALUE_MAX (step_value.h): a Home Assistant slider's or select's fixed value, "" none */
    int delay_ms;
    int hold_ms; /* a Command step: how long the key is held (0 = a tap), at most HW_HOLD_MAX_MS */
    int order;
    unsigned char complete; /* STEP_COMPLETE_* (step_contract.h) */
    unsigned char on_fail;  /* STEP_ON_FAIL_* */
    unsigned char verify;   /* STEP_VERIFY_*, of a verified step */
    unsigned verify_input;  /* sr_input_key() of the input it asks for */
    unsigned verify_ms;     /* its time limit */
    /* An If step and those in its branches are in one list, depth first: the If, its then steps, its else
     * steps (docs/API.md 4.6c) */
    unsigned char level;    /* in how many If steps it is */
    unsigned char branch;   /* STEP_BRANCH_* (step_condition.h): in which branch of the innermost one */
    unsigned char parent;   /* and the place of that one in the list, from 1 */
    unsigned short cond;    /* an If step: its condition in activity_inventory.conds, from 1 */
};

struct ir_command {
    char id[32];
    char name[128];
    char keycode[256];
    char raw[2048];
    int protocol_id;
    int learned;
    int has_raw;
    char cls[16];   /* its class (ha_command_class): the explicit one, else the one of its name */
    int cls_set;    /* the class is explicit ("class" in the file) */
    int unexported; /* a Home Assistant command with ha.exported false: never the one to power by */
};

struct ir_device {
    char id[32];
    char name[128];
    char manufacturer[128];
    char model[128];
    char type[80];
    int control_port;
    int transport;
    int is_ha;      /* a HomeAssistant device (12.3): power and input by class, never by name alone */
    int command_count;
    int command_cap;
    struct ir_command *commands;
    int power_on_delay;
    int is_power_always_on;
    int power_on_count;
    struct activity_step *power_on_steps;
    int power_off_count;
    struct activity_step *power_off_steps;
    int mqtt_enabled;
    char mqtt_topic[256];
    int mqtt_pulse_ms;
    int inter_device_delay;
    int inter_key_delay;
    int hold_inter_key_delay;
    int default_inter_device_delay;
    int bt_auto_reconnect;          /* 0 = disabled, 1 = enabled (default: 1) */
    int bt_reconnect_duration_sec;  /* duration of reconnect in seconds (default: 30) */
    int bt_reconnect_delay_sec;     /* delay before reconnect in seconds (default: 2 for trigger, 0 for button) */
    char bt_trigger_device_id[32];      /* device_id whose command triggers bt reconnect */
    char bt_trigger_command_name[64];   /* command name that triggers bt reconnect */
};

struct ir_inventory {
    int device_count;
    long max_device_id;
    long max_command_id;
    struct ir_device devices[MAX_IR_DEVICES];
};

struct activity_item {
    char id[32];
    char name[128];
    char type[64];
    int order;
    char device_ids[MAX_IR_DEVICES][32];
    int device_count;
    struct { char id[32], name[64]; } input_targets[MAX_INPUT_TARGETS];
    int input_count;
    struct activity_step start_steps[MAX_ACTIVITY_STEPS];
    int start_count;
    struct activity_step stop_steps[MAX_ACTIVITY_STEPS];
    int stop_count;
};

struct activity_inventory {
    struct activity_item items[MAX_ACTIVITIES];
    int count;
    long max_id;
    char current_id[32];
    char current_name[128];
    step_cond_t *conds; /* the conditions of all If steps */
    int cond_count;
};

struct hub_settings {
    int dry_run;                    /* 1 = simulate IR/BT/MQTT without sending (default: 0) */
    char hub_name[64];              /* Custom hub name (default: "Harmony Hub") */
    char ntp_server[128];           /* Custom NTP server hostname/IP (default: empty = use pools) */
    char timezone[64];              /* Timezone string e.g. "CET-1CEST,M3.5.0,M10.5.0/3" (default: empty) */
    char led_mode[32];              /* "green", "amber", "red", "off" (default: "green"); see hub_led.h */
    int led_ack;                    /* Brief dark LED blink on accepted commands (default: 0) */
    int led_night_enabled;          /* The light is off from led_night_start to led_night_end (default: 0) */
    char led_night_start[6];        /* "HH:MM", local time (default: "22:00") */
    char led_night_end[6];          /* "HH:MM" (default: "07:00") */
    int mdns_enabled;               /* mDNS responder for _harmony-ng._tcp (default: 1) */
    int legacy_enabled;             /* Logitech protocol shim on port 8088 + SSDP (default: 0) */
    char update_repo[256];          /* Update source URL (default: empty = HARMONY_OTA_DEFAULT_URL) */
    int parallel_activities;        /* two activities that share no device may run side by side (default: 0) */
    int auto_update_check;          /* the Hub checks for a new release once a day (default: 1) */
    int custom_icon_max_bytes;      /* 0 = flash default (16 KB); USB-mode override (4 KB..256 KB) */
    int custom_icon_max_count;      /* 0 = flash default (128); USB-mode override (16..2048) */
    int custom_icon_max_total_bytes;/* 0 = flash default (512 KB); USB-mode override (128 KB..64 MB) */
};

#ifdef __cplusplus
extern "C" {
#endif

char *read_file_text(const char *path, size_t max_bytes);
int write_file_atomic(const char *path, const char *content);
const char *config_store_path(const char *rel_path);

int load_ir_inventory(struct ir_inventory *inv);
void free_ir_inventory(struct ir_inventory *inv);

int load_activity_inventory(struct activity_inventory *inv);
/* Frees what load_activity_inventory() allocated, not inv itself */
void free_activity_inventory(struct activity_inventory *inv);

/* The verified steps ("verify", step_contract.h) of a sequence about to be saved: 0, or -1 with why
 * ("seq[2]: ...") for one whose device's state source cannot show the condition: no source, link_up
 * without a Bluetooth link, an input that the source does not report, the device does not have or the
 * step does not select. A device that is not found is accepted. own_device: a power sequence, whose
 * steps are all that device's, with own the fields the same save changes; NULL for an activity's. */
int config_steps_verify_check(const cJSON *steps, const char *own_device, const cJSON *own, const char *seq, char *why,
                              size_t why_len);

/* Volatile source positions, zero-based. Caller holds the config lock for a plan
 * or correction. A changed profile invalidates even a previously queued plan. */
const cJSON *config_input_profile(const char *id, unsigned *revision, int *position, const cJSON **inputs_out);
int config_input_position(const char *id, unsigned revision, int position);
int config_sync_input(const char *id, const char *set, char current[64]);
int config_input_exists(const char *id, const char *name);
/* A command step of a sequence selected the input with that key (sr_input_key()), 0: nobody knows which */
void config_input_note(const char *id, uint32_t key);
/* That command failed after it went out: the input is unknown, unless another one was selected since. 1: it is now */
int config_input_lost(const char *id, uint32_t key);
/* The input the device is on by the Hub's own commands, "" unknown: also of a device without inputSwitching */
void config_input_estimate(const char *id, char name[64]);

int run_bt_saved_script(const char *type, const char *bdaddr, const char *script,
                        int gap_ms, char *out, size_t outlen);

int config_store_init(void);
/*
 * devices.json and activities.json are kept in memory as cJSON trees owned by the config store.
 * Up to 8 HTTP workers and the main loop use them at the same time. A published tree is never
 * changed: a save publishes a new one (config_snap.h).
 *  - a reader shares the current tree, read only, without holding the lock while it reads:
 *        cfg_snap_t *snap = NULL;
 *        const cJSON *root = config_store_devices_acquire(&snap);  (NULL when out of memory)
 *        ... read root ...
 *        config_store_release(&snap);  (on every path; clears snap, NULL is ignored)
 *    A save meanwhile does not touch it; the old tree is freed at its last release. The acquire
 *    waits for a change that is being made, a write to flash included, so what it gets is never
 *    older than the files. A key press does not wait: config_store_devices_acquire_now().
 *  - a writer holds the lock for the whole change, so no other save can slip in between, and
 *    changes its own deep copy:
 *        config_store_lock();
 *        cJSON *root = config_store_devices_copy();
 *        ... change root ...
 *        if (config_store_save_devices(root) == 0) root = NULL;  (the store now owns it)
 *        cJSON_Delete(root);
 *        config_store_unlock();
 * The lock is recursive. Change notices (remote sync flag, config_changed event) go out at the
 * outermost unlock, with the lock released.
 */
void config_store_lock(void);
void config_store_unlock(void);
/* For a route that writes devices.json (or a save that may remove a Home Assistant device or
 * command): takes the lock like config_store_lock() and returns 0, or returns -1 at once, without
 * the lock, while a Home Assistant catalog is being applied (the route then answers 409 "catalog
 * being applied" and changes nothing; docs/API.md 12.1). Never waits for the catalog. */
int config_store_lock_for_write(void);
/* 1 while such a writer would be refused (a catalog is being applied) */
int config_store_write_refused(void);
/* ha_bridge.c: busy() is 1 while a catalog is being applied */
void config_store_set_write_gate(int (*busy)(void));
#define CATALOG_APPLYING_MSG "catalog being applied"
typedef struct cfg_snap cfg_snap_t;
const cJSON *config_store_devices_acquire(cfg_snap_t **snap);
/* The same without the wait: during a save, the list as it was before it. For what is sent to a
 * device (hw_action.c, through resource_cache.h): the flash can take seconds, and a remote's key
 * older than HUB_KEY_STALE_MS is dropped. */
const cJSON *config_store_devices_acquire_now(cfg_snap_t **snap);
const cJSON *config_store_activities_acquire(cfg_snap_t **snap);
void config_store_release(cfg_snap_t **snap);
/* References not given back yet (tests check that every acquire was released) */
int config_store_snapshots_held(void);
/* A deep copy the caller owns and frees: for a writer, or a reader that changes what it got */
cJSON *config_store_devices_copy(void);
cJSON *config_store_activities_copy(void);
/* The largest devices.json / activities.json every reader takes (hub_rf's config push and device
 * cache, hub_btstack, the MQTT inventory and the Logitech shim read less than 1,000,000 bytes) */
#define CONFIG_FILE_MAX_BYTES 1000000
/* Sanitizes and writes the tree and makes it the cached one. Returns 0 when the store took the
 * tree (the caller must not use or free it any more), -1 when the caller still owns it, -2 (the
 * caller still owns it) when the file would grow to CONFIG_FILE_MAX_BYTES or more: nothing is
 * written. A file already that large may still shrink. */
int config_store_save_devices(cJSON *devices_json);
/* A save that changed only Home Assistant devices (a catalog, a removal, a forget): the same as
 * config_store_save_devices(), with the config_changed event, but no remote sync is started
 * (docs/API.md 12.3 "Remotes") */
int config_store_save_devices_ha(cJSON *devices_json);
/* The same, for the Home Assistant catalog thread, which holds the write gate instead of the
 * lock (every writer is refused while it applies): sanitizes, prints and writes the file without
 * the lock, and takes the lock only to compare the size and publish the tree, so readers on the
 * main loop never wait for the flash (docs/API.md 12.1). Do not call with the lock held. */
int config_store_save_devices_ha_gated(cJSON *devices_json);
int config_store_save_activities(cJSON *activities_json);
/* Hub Pro 2400 only, once (issue #827): before the Pro's jacks 3 to 6 had bits, 7 was "every
 * output", the default of a device and a command's "All". A controlPort or command port of 7 is
 * made 0x7f and devices.json gets "proPorts": 1, so a 7 picked after that keeps its three
 * outputs. Returns 1 when devices.json was changed, 0 when nothing was to do, -1 on an error. */
int config_store_widen_pro_ports(void);
/* The HTTP answer to a failed save (rc from config_store_save_devices/_activities, not 0):
 * 413 when the file would be too large, else 500. what: "devices" or "activities". */
int config_store_save_http_code(int rc);
/* The size of devices.json as last read or written: what is left under CONFIG_FILE_MAX_BYTES */
size_t config_store_devices_bytes(void);
const char *config_store_save_error(int rc, const char *what);
int config_store_get_settings(struct hub_settings *settings);
int config_store_save_settings(const struct hub_settings *settings);
/* Around reading, changing, saving and applying the settings (POST /api/settings, MQTT led/set):
 * two changes at once cannot lose one. Not recursive. */
void config_store_settings_lock(void);
void config_store_settings_unlock(void);
cJSON *config_store_get_mqtt_json(void);
int config_store_save_mqtt_json(cJSON *mqtt_json);
void config_store_invalidate_cache(void);
/* Called (any thread, without the lock) whenever the devices list changed: a save, or the cache
 * dropped after an import (the device state rebuilds its table, device_state.c). One listener. */
void config_store_set_devices_listener(void (*fn)(void));
void notify_rf_push_config(void);
/* Only HomeAssistant devices changed (docs/HARMONY_RF_PROTOCOL.md 5.3) */
void notify_rf_push_config_ha(void);

#ifdef __cplusplus
}
#endif

#endif /* CONFIG_STORE_H */
