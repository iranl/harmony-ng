#ifndef HARMONY_RF_STATE_H
#define HARMONY_RF_STATE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <pthread.h>
#include "cJSON.h"
#include "rf_proto.h"


static inline int rf_create_thread(pthread_t *th, size_t stack_size, void *(*start_routine)(void *), void *arg) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, stack_size > 0 ? stack_size : (64 * 1024));
    int rc = pthread_create(th, &attr, start_routine, arg);
    pthread_attr_destroy(&attr);
    return rc;
}

#define RFSPI_DEV          "/dev/rfspi"
#define DAEMON_PORT        8089
#define WEBUI_PORT         8089
#ifndef RF_API_PORT
#define RF_API_PORT        8092 /* tests build with another port */
#endif
#define CURRENT_ACT_FILE       "/data/harmony/current_activity"

#include "remote_slots.h"
#define MAX_PAIRED_REMOTES REMOTE_SLOT_MAX

/* The scale of hub_log.h: 0 errors and warnings, 1 default, 2 developer (a line per key), 3 debug */
#define LOG_LEVEL_ERR   0
#define LOG_LEVEL_WARN  0
#define LOG_LEVEL_INFO  1
#define LOG_LEVEL_DEV   2
#define LOG_LEVEL_DEBUG 3

extern int g_log_level;
#define RF_LOG(level, fmt, ...) do { if (g_log_level >= (level)) { printf(fmt, ##__VA_ARGS__); fflush(stdout); } } while (0)

int is_activity_transitioning(void);

/* Hardware family of a paired remote. The EquadID the Hub's CC2544 reports per slot names the
 * family, not the product: every touchscreen remote (Ultimate, Ultimate One, Ultimate Home,
 * Elite, 950) is "Juniper" 0x4021, and its product comes from the skin id it reports
 * (RF_MSG_UNIT_ID). Smart Control and Companion ("Sprite") run the stock firmware and are told
 * apart by the EquadID alone. */
typedef enum {
    REMOTE_MODEL_UNKNOWN = 0,
    REMOTE_MODEL_JUNIPER,          /* touchscreen remote: product from the skin id */
    REMOTE_MODEL_COMPANION,
    REMOTE_MODEL_SMART_CONTROL,
    REMOTE_MODEL_SMART_KEYBOARD,   /* Harmony Smart Keyboard (K400, 0x4024) */
    REMOTE_MODEL_USB_DONGLE        /* Logitech / Harmony USB dongle (0x880E) */
} remote_model_t;

/* EquadIDs seen in the stock Hub firmware (pimento_rfthread) */
#define RF_EQUAD_SMART_CONTROL  0x401E  /* Sprite */
#define RF_EQUAD_JUNIPER        0x4021  /* all touchscreen remotes */
#define RF_EQUAD_SMART_KEYBOARD 0x4024  /* Harmony Smart Keyboard (K400) */
#define RF_EQUAD_4024           RF_EQUAD_SMART_KEYBOARD
#define RF_EQUAD_SPRITE_A       0x4026  /* Sprite (Companion) */
#define RF_EQUAD_SPRITE_B       0x4027  /* Sprite (Companion) */
#define RF_EQUAD_USB_DONGLE     0x880E

typedef struct {
    uint8_t slot;
    uint8_t rf_addr[4];
    char name[16];
    bool active;
    bool link_lost;
    /* a harmony-ng frame came from the slot since hub_rf started: a pipe table entry alone can be
     * an old pairing (a used Hub, a replaced Companion) that no remote answers on */
    bool heard;
    /* CLOCK_MONOTONIC seconds of the last frame, 0 = none. Written by the receive thread and read
     * by others without a lock: 32 bits, so the Hub's CPU never reads it half written */
    uint32_t last_seen_mono_s;
    remote_model_t model;
    uint16_t equad_id;
} paired_remote_t;

typedef struct {
    uint8_t percent;
    uint8_t charging;
    uint16_t voltage_mv;
    uint64_t last_update_ms;   /* CLOCK_MONOTONIC ms of the report (system wide, so it survives a
                                * hub_rf restart within a boot), 0 = no report */
    int64_t reported_at;       /* Unix time of the report, 0 = not known yet (clock not set) */
    uint8_t restored;          /* read back from the RAM cache, no report since this start */
} remote_battery_t;

typedef struct {
    char sw_version[32];
    uint8_t config_version;
    uint32_t caps;            /* RF_CAP_* from the remote's VERSION_REPORT: payload[4], payload[5] bits 8-15, payload[7] bits 16-23 */
    uint8_t caps9;            /* RF_CAP9_* from VERSION_REPORT payload[9] */
    uint8_t libc;             /* RF_LIBC_ID of the remote's root file system (VERSION_REPORT payload[6]); not
                               * saved: until the first report after a hub_rf start, the static image */
    uint8_t plugin_api;       /* VERSION_REPORT payload[10]: the remote plugin (app) API, 0 = none (not saved) */
    uint8_t theme_api;        /* VERSION_REPORT payload[11]: the theme package API, 0 = none (not saved) */
    uint8_t shared_refused;   /* it answered "install failed" to the shared-library image: the next
                               * update sends the static one (not saved) */
    uint64_t last_report_ms;
    char remote_id[32];       /* factory unit id from RF_MSG_UNIT_ID; empty until reported */
    uint8_t skin;             /* skin id from RF_MSG_UNIT_ID; 0 until reported */
    char ota_sent[32];        /* the full version of the last image the RF update sent and the
                               * remote installed ("" = none). The remote reports three fields
                               * only: while its report equals this version's first three, this
                               * is the version it runs (a development build has a fourth field);
                               * another report drops it (the remote was changed over USB). */
} remote_version_t;

/* The pages of the HomeAssistant devices the slot's last completed push sent, each as a checksum
 * (docs/HARMONY_RF_PROTOCOL.md 5.3, "The page a remote holds"); kept as "ha_pages" in
 * remote_slot<N>_version.json */
typedef struct {
    bool valid;
    uint8_t config_version;   /* of that push */
    int n;
    struct {
        char id[8];
        uint32_t sum;
    } page[RF_MAX_DEVICES];
} rf_ha_pages_t;

/* RF traffic with one remote since hub_rf started, for diagnosing the link */
typedef struct {
    uint32_t frames_rx;   /* protocol frames received from the remote */
    uint32_t acked_sent;  /* frames sent that wait for the remote's ACK, resends included */
    uint32_t acked_ok;    /* of those, the ones the remote ACKed */
    uint32_t retries;     /* resends of a frame the remote didn't ACK */
    uint32_t naks;        /* sends the Hub's CC2544 refused */
    /* Key frames (RF_MSG_BUTTON_PRESS) of a remote that numbers them, see rf_key_note_event() */
    uint32_t key_events;        /* key frames received that carry a counter */
    uint32_t key_events_lost;   /* key frames missing between them: the sum of the three below */
    uint32_t key_lost_press;    /* a hold or release came for a key whose press was not seen */
    uint32_t key_lost_release;  /* a key frame came while the key before it was still down */
    uint32_t key_lost_other;    /* the rest: holds, or nothing to tell them by */
} remote_link_stats_t;

typedef struct {
    volatile bool in_progress;
    int target_slot;
    uint32_t total_bytes;
    uint32_t sent_bytes;
    uint16_t total_chunks;
    uint16_t sent_chunks;
    int status_code; /* 0=idle, 1=running, 2=complete, -1=error */
    char error_msg[192];   /* the whole needs_kernel6 text fits */
    char image[8];         /* the image being sent: "static", "shared" (library), "" before one is chosen */
} rf_ota_state_t;

/* Globals */
extern volatile bool g_running;
extern int g_slot_key_ack[MAX_PAIRED_REMOTES];
/* Set by POST /api/rf/restart (hub_daemon, after a backup import that restored the slot table):
 * the main loop exits once no config push, update or pairing runs, and init.sh starts hub_rf
 * again, which reads the slot table, the slot state and the pipe table afresh */
extern volatile bool g_restart_requested;
bool rf_restart_due(void); /* rf_main.c */
extern int g_rf_fd;
extern pthread_mutex_t g_rf_mutex;
extern uint8_t g_paired_addr[4];
extern uint8_t g_hub_rf_addr[4];
extern uint8_t g_remote_slot;
extern bool g_has_paired_device;
extern uint8_t g_fw_version;
extern volatile bool g_radio_heard; /* the CC2544 sent a frame since hub_rf started */
extern bool g_radio_silent;         /* it answered none of the start's queries, nor sent anything since */
extern volatile bool g_pairing_mode;
extern uint8_t g_config_version;
extern remote_battery_t g_remote_batteries[MAX_PAIRED_REMOTES];
extern remote_version_t g_remote_versions[MAX_PAIRED_REMOTES];
extern rf_ha_pages_t g_rf_ha_pages[MAX_PAIRED_REMOTES];
extern pthread_mutex_t g_rf_ha_pages_lock; /* around each use of it; taken last */
extern remote_link_stats_t g_remote_link[MAX_PAIRED_REMOTES];
extern paired_remote_t g_paired_remotes[MAX_PAIRED_REMOTES];
/* True while any slot holds a paired remote */
bool rf_any_slot_active(void);
/* The Hub's remote image (built for the Hub's own platform, ota_source.h) runs on the remote in
 * this slot: a "v4-time64" image only on a remote that reports RF_CAP_TIME64_KERNEL (a stock
 * 2.6.37 kernel has no 64-bit time system calls: the image would not start there) */
bool rf_image_runs_on(const char *platform, uint32_t caps);
bool rf_remote_can_run_image(uint8_t slot);
/* The platform of the Hub's remote images: HARMONY_OTA_PLATFORM (ota_source.h); tests set it */
extern const char *g_rf_image_platform;
/* The C library the Hub's shared-library remote image links: HARMONY_REMOTE_LIBC_ID; tests set it */
extern uint8_t g_rf_image_libc;
/* A remote with these caps and this reported C library (RF_LIBC_ID) runs the shared-library
 * remote image (RF_OTA_SHARED_IMAGE, rf_ota.h) of a Hub of this platform built for image_libc:
 * a v4-time64 Hub, a remote on the Linux 6.18 kernel (RF_CAP_TIME64_KERNEL) whose library is
 * exactly that one (another uClibc-ng version may lack a symbol the image needs) */
bool rf_shared_image_runs_on(const char *platform, uint8_t image_libc, uint32_t caps, uint8_t libc);
/* The remote in this slot takes the shared-library image, the smaller one to send */
bool rf_remote_takes_shared_image(uint8_t slot);
/* An update of the slot's remote ended: refused is true when it could not install the shared-library
 * image, so rf_remote_takes_shared_image says no until the next update has ended */
void rf_state_note_shared_refused(uint8_t slot, bool refused);
extern rf_ota_state_t g_rf_ota;
extern pthread_mutex_t g_ota_lock;
extern int g_debug_logging;
extern uint8_t g_tx_seq;
/* Per thread: the ACK of the last rf_send_frame_acked() of the calling thread */
extern __thread int g_ack_status;
extern __thread uint8_t g_ack_payload[25];

#ifdef __cplusplus
extern "C" {
#endif

uint64_t get_monotonic_ms(void);

/* Builds before the elite -> remote rename: <harmony_dir>/elite_slot<N>_{version,config}.json and
 * a staged elite_ui.ota.gz / elite_ui.version (and <cache_dir>/elite_ui.ota.gz) are renamed to the
 * remote_* names unless those exist. Returns the number of files moved. */
int rf_migrate_legacy_names_in(const char *harmony_dir, const char *cache_dir);
void rf_migrate_legacy_names(void); /* /data/harmony and /cache */

/* Physical navigation keys (navKeys of a context in the remote map, docs/API.md): the key code
 * of each RF_NAV_ROLE_* of the map entry aobj, 0 where none or the name is not a key. Returns
 * how many roles have a key. */
int rf_map_entry_nav_keys(const cJSON *aobj, uint16_t out[RF_NAV_ROLE_COUNT]);
/* whether the map entry aobj holds nothing but its navKeys and deviceOrder: it binds nothing of its
 * own, so the number pad still comes from the fallback entry (rf_keymap.c) */
static inline int rf_map_entry_nav_only(const cJSON *aobj) {
    /* inline: rf_keymap.c uses it, and several tests link rf_keymap.c without rf_state.c */
    const cJSON *c = NULL;
    int n = 0;
    if (!cJSON_IsObject(aobj)) return 0;
    cJSON_ArrayForEach(c, aobj) {
        if (!c->string || (strcmp(c->string, "navKeys") != 0 && strcmp(c->string, "deviceOrder") != 0)) return 0;
        n++;
    }
    return n > 0;
}
/* The old Physical Button Nav fields a slot's settings file still holds (the migration kept them:
 * the map could not be read or saved) copied into cfg, a new version of that file, so that its
 * writers (the settings route, the remote's backup) do not drop the switch before the next start
 * migrates it. Nothing is copied once the slot's map has navigation keys: the switch is done.
 * The settings route calls it only when the request names none of the switch's fields (one that
 * does turns it on or off itself). */
void rf_nav_keep_legacy_switch_in(const char *harmony_dir, int slot, cJSON *cfg);
void rf_nav_keep_legacy_switch(int slot, cJSON *cfg); /* /data/harmony */
/* whether a context of the map ("activities" -> id, "-1" included) has a navigation key */
int rf_map_has_nav_keys(const cJSON *map);
/* SETTINGS_PUSH payload[23] for a slot: RF_NAV_KEYS_PER_ACTIVITY when its map in harmony_dir has
 * navigation keys, else RF_NAV_KEYS_NONE */
int rf_slot_nav_mode_in(const char *harmony_dir, int slot);
int rf_slot_nav_mode(int slot); /* /data/harmony */
/* What SETTINGS_PUSH payload[23] tells this remote: the map's mode for a remote that reports
 * RF_CAP_NAV_KEYS, else RF_NAV_KEYS_NONE. An older remote takes any value but 0 for the old switch,
 * which would give the rocker and home keys to the screen in every activity. */
int rf_remote_nav_mode(int slot);
/* The old Physical Button Nav switch turned on (by an older client, or on an older remote): when
 * the slot's map has no navigation key yet, every context (no activity, and each activity of
 * config/activities.json) gets the switch's keys (rf_nav_legacy_key_name()). An older map with its
 * activities at the top level gets an "activities" object first. 1 when the map changed, 0 when it
 * has navigation keys already, -1 when it cannot be read (it is left as it is) or saved. */
int rf_nav_keys_apply_legacy_in(const char *harmony_dir, int slot);
int rf_nav_keys_apply_legacy(int slot); /* /data/harmony */
/* Once, at start: each slot whose settings have the switch on gets its keys in the map
 * (rf_nav_keys_apply_legacy_in()), and the switch leaves the settings; when the map cannot be read
 * or saved the switch stays, for the next start. Returns the slots changed. */
int rf_migrate_physical_nav_in(const char *harmony_dir);
int rf_migrate_physical_nav(void); /* /data/harmony */

/* The last battery report per slot, kept in RAM across hub_rf and hub_daemon restarts
 * (<dir>/hub_rf_battery_slot<N>.json, dir /tmp; never on flash): a restart shows the last value
 * with "restored": true until the remote reports again, instead of a 0 % placeholder. A reboot
 * empties /tmp: values are unknown until the remote's first report. */
extern const char *g_rf_battery_cache_dir;
extern const char *g_rf_version_dir;
/* Wall clock used for reported_at (time() in the firmware; the tests replace it) */
extern time_t (*g_rf_time_fn)(time_t *);
void rf_battery_note_report(uint8_t slot, uint8_t percent, uint8_t charging, uint16_t voltage_mv);
void rf_battery_restore(void);
/* A slot was unpaired: its pairing, identity, version, config version, capabilities and battery
 * are those of a remote that is gone. All of them are cleared (the version file too), so a remote
 * paired into the slot later starts from nothing. The slot's settings and key map stay. */
void rf_slot_forget(uint8_t slot);
/* Called at the end of rf_slot_forget(), for what other files keep per slot (hub_rf sets it: rf_cmdstate_forget()) */
extern void (*g_rf_slot_forget_hook)(uint8_t slot);
/* The remote of this slot is gone (unpaired here or there, moved to another slot, not in the
 * CC2544's table any more): rf_slot_forget(), and a push waiting for it and the paired state */
void rf_slot_release(uint8_t slot);
/* Gives a report made before the clock was set its reported_at; returns 1 when it changed one */
int rf_battery_fix_times(void);
/* Marks the slot's remote heard. A released slot (rf_slot_is_released) stays as it is. */
void mark_remote_slot_active(uint8_t slot);
/* The slot was released and no remote paired into it since: reports the CC2544 still sends for
 * its pipe are not a remote (#935) */
bool rf_slot_is_released(uint8_t slot);
/* A remote is on the slot again (its pipe holds one): the slot takes frames again */
void rf_slot_unrelease(uint8_t slot);
/* Whether a frame from the slot is a remote's: false for a released slot outside a pairing
 * window; inside one the frame is the new remote's and the slot takes frames again */
bool rf_slot_takes_frames(uint8_t slot);
/* The pipe table showed the slot's pipe empty (a reply or an unpair since the start) */
bool rf_slot_pipe_known_empty(uint8_t slot);

/* Slots and CC2544 pipes. The radio picks the pipe of a new remote by itself; the slot is the
 * number the user picked (POST /api/rf/pair?slot=N) and the one every map, setting, file, API
 * route and log of hub_rf uses. Only rf_spi.c (frames in and out, pipe-table replies) and the
 * unpair command translate. The table is a permutation of 1..MAX_PAIRED_REMOTES, the same
 * numbers until a pairing into a chosen slot changes it, kept in g_rf_slot_map_path as the pipe of
 * slots 1 to MAX_PAIRED_REMOTES ("1 2 3 4 5 6"). Numbers outside 1..MAX_PAIRED_REMOTES pass
 * unchanged. */
extern const char *g_rf_slot_map_path;
uint8_t rf_slot_to_pipe(uint8_t slot);
uint8_t rf_pipe_to_slot(uint8_t pipe);
void rf_slot_map_load(void);
/* The table file changed under a running hub_rf (a backup import): takes it over and gives each
 * slot the per-slot state of the remote whose pipe it now is (version file, battery cache,
 * settings file; a slot left without a remote loses them). For the restart that follows: the new hub_rf reads
 * those by slot number. Returns the number of slots that changed. */
int rf_slot_map_follow_file(void);
/* The next remote that pairs goes to this slot (0: the slot of the pipe the radio picks) */
/* The slot a pairing should land in (0: none). new_window: the pairing window opens now, so
 * the pipes that hold a remote are noted; a second request in the same window only changes
 * the slot. */
void rf_slot_map_set_pair_target(uint8_t slot, bool new_window);
/* A pipe-table reply: whether the pipe holds a remote (EquadID), or an unpair emptied it */
void rf_slot_map_note_table(uint8_t pipe, bool has_remote);
/* The pipe the last pairing since the start filled (it held no remote when the window opened).
 * Tells which of two pipes with the same remote is the old one. */
bool rf_slot_map_is_new_pipe(uint8_t pipe);
/* The CC2544 reported a completed pairing: the chosen slot is kept 15 s more for the pipe-table
 * reply that decides (a frame never moves a pipe) */
void rf_slot_map_note_pair_success(void);
/* True while a chosen slot is pending and the CC2544 has not reported its pairing yet: a later
 * 4A 00 00 (the close lock answer) is not a second pairing */
bool rf_slot_map_awaits_pair_success(void);
/* A pipe shows a remote (from_pipe_table: its EquadID reply; else a frame from it). While a
 * pairing into a chosen slot is pending, a pipe-table reply for a pipe that held no remote when
 * the window opened moves that pipe to the chosen slot; a frame only maps. Returns the slot. */
uint8_t rf_slot_map_claim_pipe(uint8_t pipe, bool from_pipe_table);
/* Moves what is known of the remote in slot from to slot to (a pipe moved to a chosen slot) */
void rf_slot_move_state(uint8_t from, uint8_t to);
/* Starts a config push in its own thread (a push already running ends this one at once) */
void rf_request_config_push(void);
/* What rf_slot_move_state() calls to start that push: set by main() (NULL: none, as in tests that
 * link the state code without the push code) */
extern void (*g_rf_push_starter)(void);
/* What rf_slot_release() calls for a notice that names the released slot: main() sets
 * rf_pending_settle(), which keeps it for the other changes; without it the notice goes */
extern void (*g_rf_pending_settle)(void);
/* A push left out a paired touchscreen slot not heard since the start: the first frame of such a
 * slot starts the push again (rf_slot_saw_protocol_frame) */
extern volatile bool g_rf_push_deferred;
bool is_ota_busy(void);
/* A config push is running (config_push_worker): an OTA start waits for it to end */
extern volatile bool g_config_push_running;
/* POST json_body to 127.0.0.1:port; returns the HTTP status, -1 when nothing came back */
int http_post_local(int port, const char *endpoint, const char *json_body);

/* /data/harmony/remote_slot<N>_version.json: the remote's software version, config version,
 * capabilities and unit id, read back at start. Written only when something changed. */
int rf_state_version_json(int slot, char *buf, size_t len);
void rf_state_save_version_file(int slot);
/* After a good RF update: the full version sent ("" when it was not verified against the Hub's
 * version, a staged image without a manifest), kept in remote_slot<N>_version.json */
void rf_state_note_ota_sent(int slot, const char *version);
/* The version the remote in slot (1..) runs: the version sent while the remote's three-field
 * report matches it, else the report */
const char *rf_state_remote_version_full(int slot);
/* Whether the Hub's remote image is offered to the remote in slot (1..): rf_sync.c (newer, or
 * different when either side is a development build); a weak default answers no */
bool rf_remote_ota_available(uint8_t slot);
/* The remote in slot runs a remote_ui older than 2.4.0 (RF_REMOTE_OTA_MIN_VERSION): its RF
 * installer looks only for "elite_ui" in the package, which no longer has it, so it is updated
 * once over USB (remote/deploy_remote.py). False while its version is unknown. */
#define RF_REMOTE_OTA_MIN_VERSION "2.4.0"
bool rf_remote_needs_usb_update(uint8_t slot);
void rf_state_load_version_file(int slot);
/* Records a delivered config push in the version file (keeps remote_id and skin) */
void rf_state_note_config_pushed(int slot, int config_ver);
/* One request to a local HTTP server; returns the status code and copies the body into resp,
   or returns -1 if there was no response */
int http_request_local(int port, const char *method, const char *endpoint, const char *json_body,
                       char *resp, size_t resp_len, int timeout_ms);
bool is_companion_slot(uint8_t slot);
bool rf_slot_keeps_pushed_map(uint8_t slot);
bool is_smart_keyboard_slot(uint8_t slot);
/* The slot named by rf_sync_pending_details.json (0: every remote, or no details); its "diff"
 * text goes to diff when one is given */
int rf_sync_pending_slot(char *diff, size_t diff_len);
/* The pending sync is for a change of HomeAssistant devices only ("ha_only"): only remotes that
 * report RF_CAP_HA_DEVICES need it */
bool rf_sync_pending_ha_only(void);
/* Family name for logs: "juniper", "companion", "smart_control", "unknown" */
const char *get_remote_model_name(remote_model_t model);

/* Product of a remote, from its family, EquadID (0 = not known) and skin id (0 = not reported).
 * model id: ultimate, ultimate_one, ultimate_home, elite, 950, touch (a Juniper skin the stock
 * table does not list), companion, smart_control or unknown; a Juniper remote without a skin id
 * is unknown. model name: the stock product name ("Harmony Ultimate", ...), NULL
 * when unknown (clients have their own fallback). */
const char *rf_model_id_for(remote_model_t family, uint16_t equad_id, uint8_t skin);
const char *rf_model_name_for(remote_model_t family, uint16_t equad_id, uint8_t skin);
/* The same for a slot (1-based) from g_paired_remotes and g_remote_versions */
const char *rf_slot_model_id(uint8_t slot);
const char *rf_slot_model_name(uint8_t slot);
/* Records a family identified from what a slot sends; never replaces an identified one */
void rf_note_slot_family(uint8_t slot, remote_model_t family);
/* A harmony-ng protocol frame from the slot (only touchscreen remotes speak it): names the
 * family Juniper while neither the EquadID nor earlier traffic named one */
void rf_slot_saw_protocol_frame(uint8_t slot);
/* A key frame from the slot with its key event counter (rf_proto.h RF_KEY_COUNTER_OFF), key code
 * and state (1 press, 2 hold, 0 release); name is for the log. Counts the frame and the numbers
 * missing before it in g_remote_link, and logs one line per gap. Counter 0 (a remote without the
 * counter) is not measured. It only measures: the caller dispatches the key as before. */
void rf_key_note_event(uint8_t slot, uint8_t counter, uint16_t key_code, uint8_t state, const char *name);
/* Same as rf_key_note_event(), returning 1 when the counter is a duplicate of the previous
 * un-restarted frame (used to suppress duplicate execution on ACK retry) and 0 otherwise. */
int rf_key_note_event_dedup(uint8_t slot, uint8_t counter, uint16_t key_code, uint8_t state, const char *name);
/* The remote in the slot may have restarted (version report, unit id, link up): if its next key
 * frame fits a counter that began at 1 again better than a gap, it is taken as that */
void rf_key_note_restart_hint(uint8_t slot);
/* RF_MSG_UNIT_ID payload (rf_proto.h): stores the unit id and the skin id when they changed.
 * Returns 1 when something changed (the caller saves the version file), else 0. */
int rf_slot_apply_unit_id(uint8_t slot, const uint8_t *payload);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_RF_STATE_H */
