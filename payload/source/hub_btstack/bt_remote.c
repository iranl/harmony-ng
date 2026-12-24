#include "bt_remote.h"
#include "bt_pairing.h"
#include "bt_hid.h"
#include "bt_classic_input.h"
#include "bt_listen.h"
#include "bt_listen_report.h"
#include "bt_ps3.h"
#include "../net_device.h"
#include "../cmd_class.h"
#include "../key_disambig.h"
#include "../remote_slots.h"
#include "bt_paths.h"
#include <sys/stat.h>
#include <errno.h>

#ifndef DEVICES_FILE
#define DEVICES_FILE "/data/harmony/config/devices.json"
#endif
#ifndef ACTIVITIES_FILE
#define ACTIVITIES_FILE "/data/harmony/config/activities.json"
#endif
#ifndef ACTIVITY_TARGET_FILE
#define ACTIVITY_TARGET_FILE "/tmp/activity_target"
#endif
#ifndef ACTIVITY_NOW_FILE
#define ACTIVITY_NOW_FILE "/tmp/current_activity"
#endif
#ifndef ACTIVITY_STATE_FILE
#define ACTIVITY_STATE_FILE "/tmp/activity_state"
#endif
#ifndef ACTIVITY_SWITCHES_FILE
#define ACTIVITY_SWITCHES_FILE "/tmp/activity_switches" /* orchestrator.c: one more at every switch */
#endif
#ifndef RF_API_PORT
#define RF_API_PORT 8092 /* hub_rf's API, on the loopback only (rf_api.c) */
#endif
#define RF_LAYER_NAME_MAX 24 /* with its NUL, as hub_rf's (rf_keymap.c) */

static cJSON *g_cached_map_json = NULL;
static kd_table_t s_bt_kd_table;
static btstack_timer_source_t s_bt_kd_timer;
static bool s_bt_kd_timer_active = false;

static uint64_t get_time_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (ts.tv_nsec / 1000000ULL);
}

/* Holds while a key is down. hub_daemon's IR player takes a hold as the heartbeat of a held key
 * and ends the key when none comes for HW_IR_HOLD_DEADLINE_MS, as it does for an RF remote. A
 * remote that sends its report again while the key is down gives the holds by its repeats. One
 * that sends only the press and the release (the Homatics BIG does) gets them from this timer:
 * REMOTE_HOLD_FIRST_MS after the press, then every REMOTE_HOLD_EVERY_MS, until the release or
 * the remote's own first repeat. */
#define REMOTE_HOLD_FIRST_MS 350
#define REMOTE_HOLD_EVERY_MS 140

/* What one Bluetooth input's keys need between two of its reports. Each input has its own, so a
 * key of one does not end, repeat or double the key held on another. A Bluetooth host is not kept
 * apart yet: it has one pressed key (bt_hid.c), and the next press or release for it, from any
 * input, lifts that one. */
typedef struct {
    char active_btn[64]; /* the key that is down, "" for none */
    uint64_t btn_down_ms;
    uint64_t btn_last_repeat_ms;
    bool btn_repeats; /* the remote repeats the key down: its repeats give the holds */
    btstack_timer_source_t hold_timer;
    bool hold_timer_active;
    btstack_timer_source_t watchdog_timer;
    bool watchdog_active;
    btstack_timer_source_t wake_grace_timer;
    bool wake_grace_active;
    /* The HIDS client (handle_gatt_client_event) reports every key while it is connected. The
     * plain notification listener hears the same notifications then, and BTstack builds both
     * events in the same buffer: the listener comes second and reads a length the HIDS client's
     * event overwrote (the report ID times 256). The HIDS client is connected after a new pairing
     * only; after a reconnection with the stored bond the listener is the only one. */
    bool hids_connected;
    /* What the press of the key that is down sent (NULL: nothing). Its holds and its release send
     * the same, whatever the key layer, the activity or the map is by then, as hub_rf does for an
     * RF remote: a release to another device would leave the first one's key held. One key at a
     * time: remote_report() releases the key that is down before the next one's press. */
    char held_btn[64];
    cJSON *held_binding;
} bt_input_t;

/* The Classic HID remote (bt_classic_input.c), after the BLE links. It has no wake to wait out. */
#define BT_INPUT_CLASSIC BT_INPUT_MAX
static bt_input_t s_inputs[BT_INPUT_MAX + 1] = {[0 ... BT_INPUT_MAX - 1] = {.wake_grace_active = true}};

static void dispatch_button_event(bt_input_t *in, const char *btn, int is_press);
static void release_hosts_unless_held(const bt_input_t *in);

static uint8_t input_slot(const bt_input_t *in) { return (uint8_t)(in - s_inputs); }

/* An input's own timer: its handler gets the input back from the timer */
static void input_timer_start(bt_input_t *in, btstack_timer_source_t *ts, void (*handler)(btstack_timer_source_t *),
                              uint32_t ms) {
    btstack_run_loop_set_timer_handler(ts, handler);
    btstack_run_loop_set_timer_context(ts, in);
    btstack_run_loop_set_timer(ts, ms);
    btstack_run_loop_add_timer(ts);
}

/* A keyboard report's key (HID Keyboard/Keypad page) by the hub's button name */
static const char *keyboard_key_name(uint8_t k) {
    switch (k) {
        case 0x52: return "up";
        case 0x51: return "down";
        case 0x50: return "left";
        case 0x4F: return "right";
        case 0x28: return "select";
        case 0x29: return "back";
        case 0x4A: return "home";
        case 0x80: return "vol_up";
        case 0x81: return "vol_down";
        case 0x1E: return "1"; case 0x1F: return "2"; case 0x20: return "3";
        case 0x21: return "4"; case 0x22: return "5"; case 0x23: return "6";
        case 0x24: return "7"; case 0x25: return "8"; case 0x26: return "9";
        case 0x27: return "0";
        /* F1 to F14 and the PG keys, named by the BuzzTV BT-350's labels. Other keyboard remotes
         * share these names: another remote's F7 is "info", its F11 "red". */
        case 0x3A: return "faves";    /* F1 */
        case 0x3B: return "category"; /* F2 */
        case 0x3C: return "server";   /* F3 */
        case 0x3D: return "vod";      /* F4 */
        case 0x3E: return "series";   /* F5, TV SERIES */
        case 0x3F: return "pvr";      /* F6 */
        case 0x40: return "info";     /* F7 */
        case 0x41: return "recall";   /* F8, the circled arrow between VOL and CH */
        case 0x42: return "tv";       /* F9, LIVE TV: the Homatics BIG's LIVE TV key is "tv" too */
        case 0x43: return "guide";    /* F10 */
        case 0x44: return "red";      /* F11 */
        case 0x45: return "green";    /* F12 */
        case 0x68: return "yellow";   /* F13 */
        case 0x69: return "blue";     /* F14 */
        case 0x4B: return "page_up";
        case 0x4E: return "page_down";
        default: return NULL;
    }
}

/* The Consumer usages parse_button() names. The names stay as they are; any other usage is
 * forwarded as consumer_<four lowercase hex digits> (bt_remote_generic_name) so a mapping or Home
 * Assistant can bind it instead of the report being dropped. A usage later given a name here keeps
 * the maps saved with its generic name working: bt_resolve_btn_obj() tries the other name too. */
static const struct { uint16_t usage; const char *name; } k_consumer_btns[] = {
    {0x0042, "up"},
    {0x0043, "down"},
    {0x0044, "left"},
    {0x0045, "right"},
    {0x0041, "select"},
    {0x0223, "home"},
    {0x0224, "back"},
    {0x0030, "power"},
    {0x01BB, "input"},
    {0x00E2, "mute"},
    {0x00E9, "vol_up"},
    {0x00EA, "vol_down"},
    {0x0069, "red"},
    {0x006A, "green"},
    {0x006C, "yellow"},
    {0x006B, "blue"},
    {0x006D, "blue"},
    {0x0061, "guide"},
    {0x008D, "live_tv"},
    {0x01BD, "info"},
    {0x009C, "ch_up"},
    {0x009D, "ch_down"},
    {0x0077, "youtube"},
    {0x0078, "netflix"},
    {0x0079, "prime_video"},
    {0x007A, "google_play"},
    {0x0096, "settings"},
    {0x0221, "assistant"},
    {0x022A, "watchlist"},
    {0x009F, "settings"}, /* the Homatics BIG's gear key */
    {0x0187, "tv"},       /* the Homatics BIG's TV key */
    {0x019C, "profile"},  /* the Homatics BIG's profile key */
    /* the BuzzTV BT-350's: the Consumer Menu is the House menu key, as the BIG's gear; the
     * magnifier, and its media keys */
    {0x0040, "settings"},
    {0x021F, "search"},   /* AC Find (the mic is AC Search, "assistant") */
    {0x00B4, "rewind"},
    {0x00CD, "play_pause"},
    {0x00B3, "fast_forward"},
    {0x00B2, "record"},
    {0x00B7, "stop"},
};

static const char *consumer_btn_name(uint16_t cc) {
    for (size_t i = 0; i < sizeof(k_consumer_btns) / sizeof(k_consumer_btns[0]); i++) {
        if (k_consumer_btns[i].usage == cc) return k_consumer_btns[i].name;
    }
    return NULL;
}

/* "consumer_0x00ab" of a Consumer usage: four lowercase hex digits, as API.md 6.6 documents */
static const char *bt_remote_generic_name(uint16_t cc) {
    static char buf[16];
    snprintf(buf, sizeof(buf), "consumer_0x%04x", (unsigned)cc);
    return buf;
}

/* The other name a button may be saved under: a Consumer usage with a proper name also answers
 * to consumer_0xXXXX, and a generic name to its proper name once one is given. out holds up to
 * max names, returns how many were written. The names live in static buffers and are only valid
 * until the next call: copy them before keeping them. */
static int bt_btn_alt_names(const char *btn, const char **out, int max) {
    int n = 0;
    if (!btn || !btn[0] || max <= 0) return 0;
    if (strncmp(btn, "consumer_0x", 11) == 0) {
        char *end = NULL;
        unsigned long v = strtoul(btn + 11, &end, 16);
        if (end && *end == 0 && v <= 0xffff) {
            const char *proper = consumer_btn_name((uint16_t)v);
            if (proper) out[n++] = proper;
        }
        return n;
    }
    /* a named key: every usage of that name as its generic name (blue and settings send more
     * than one) */
    for (size_t i = 0; i < sizeof(k_consumer_btns) / sizeof(k_consumer_btns[0]) && n < max; i++) {
        if (strcmp(k_consumer_btns[i].name, btn) != 0) continue;
        const char *g = bt_remote_generic_name(k_consumer_btns[i].usage);
        bool seen = false;
        for (int k = 0; k < n; k++) if (strcmp(out[k], g) == 0) seen = true;
        if (!seen) {
            /* the buffer is static: keep a copy for each name */
            static char generic_buf[8][16];
            static int generic_next;
            char *slot = generic_buf[generic_next++ % 8];
            snprintf(slot, sizeof(generic_buf[0]), "%s", g);
            out[n++] = slot;
        }
    }
    return n;
}

const char *parse_button(const uint8_t *data, uint16_t len) {
    if (len < 1) return NULL;

    /* Report ID 0x01: Keyboard report [0x01, mod, res, k1, ...] */
    if (data[0] == 0x01 && len >= 3) {
        uint8_t k = (len >= 4 && data[1] == 0) ? data[3] : data[2];
        if (k == 0x00) return NULL; // Release
        return keyboard_key_name(k);
    }

    /* Raw keyboard report without Report ID [mod, res, k1, ...] (len == 8): a keyboard report,
     * never a Consumer one. An unnamed key is left to the keyboard forwarding (and is no button
     * when typing is off), not read as a Consumer usage from its first bytes. */
    if (len == 8) {
        uint8_t k = (data[1] == 0 && data[3] != 0) ? data[3] : data[2];
        return k != 0x00 ? keyboard_key_name(k) : NULL;
    }

    /* Report ID 0x03 is the composite descriptor's air mouse (buttons, dx, dy, wheel), not a
     * Consumer report: its first two bytes read as usage 0x0003, which is no Consumer key */
    if (data[0] == 0x03 && len == 5) return NULL;

    /* Report ID 0x02 or direct 16-bit Consumer Control */
    uint16_t cc = 0;
    if (data[0] == 0x02 && len >= 3) {
        cc = data[1] | (data[2] << 8);
    } else if (len >= 2) {
        cc = data[0] | (data[1] << 8);
    }
    if (cc == 0x0000) return NULL; // Release

    const char *named = consumer_btn_name(cc);
    return named ? named : bt_remote_generic_name(cc);
}

void trigger_http_post(const char *endpoint, const char *json_body) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return;
    struct sockaddr_in addr;
    struct timeval tv = { .tv_sec = 1, .tv_usec = 500000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(DAEMON_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return;
    }
    static const char fmt[] = "POST %s HTTP/1.1\r\n"
                              "Host: 127.0.0.1:%d\r\n"
                              "Content-Type: application/json\r\n"
                              "Content-Length: %zu\r\n"
                              "Connection: close\r\n\r\n%s";
    if (!json_body) json_body = "";
    /* made to the size of the body: one cut short is broken JSON for hub_daemon */
    int len = snprintf(NULL, 0, fmt, endpoint, DAEMON_PORT, strlen(json_body), json_body);
    char *req = len > 0 ? (char *)malloc((size_t)len + 1) : NULL;
    if (!req) {
        close(fd);
        return;
    }
    snprintf(req, (size_t)len + 1, fmt, endpoint, DAEMON_PORT, strlen(json_body), json_body);
    ssize_t w = write(fd, req, (size_t)len);
    (void)w;
    free(req);
    close(fd);
}

char *read_entire_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    /* below the size the map's save and GET /api/remote-mapping take (remote_slots.h): a map the
     * editor cannot load is not used here either */
    if (sz <= 0 || sz >= REMOTE_MAP_FILE_MAX) { fclose(f); return NULL; }
    char *buf = (char *)malloc(sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, sz, f);
    buf[rd] = 0;
    fclose(f);
    return buf;
}

static void keyboard_end(void);
static struct stat map_identity;

static bool keyboard_file_current(const char *path, const struct stat *saved) {
    struct stat current;
    return !stat(path, &current) && current.st_ino == saved->st_ino &&
           current.st_mtime == saved->st_mtime && current.st_size == saved->st_size;
}

void bt_remote_invalidate_map(void) {
    keyboard_end();
    memset(&map_identity, 0, sizeof(map_identity));
    if (g_cached_map_json) {
        cJSON_Delete(g_cached_map_json);
        g_cached_map_json = NULL;
    }
}

cJSON *get_cached_map(void) {
    if (g_cached_map_json) return g_cached_map_json;
    struct stat identity;
    if (stat(MAP_FILE, &identity)) return NULL;
    char *buf = read_entire_file(MAP_FILE);
    if (buf) {
        if (keyboard_file_current(MAP_FILE, &identity)) {
            g_cached_map_json = cJSON_ParseWithOpts(buf, NULL, 1);
            if (g_cached_map_json) map_identity = identity;
        }
        free(buf);
    }
    return g_cached_map_json;
}

void read_current_activity(char *out, size_t outlen) {
    FILE *f = fopen(ACTIVITY_TARGET_FILE, "r");
    if (!f) f = fopen(ACTIVITY_NOW_FILE, "r");
    if (!f) f = fopen(CURRENT_ACT_FILE, "r");
    if (f) {
        if (fgets(out, outlen, f)) {
            fclose(f);
            char *p = out + strlen(out) - 1;
            while (p >= out && (*p == '\r' || *p == '\n' || *p == ' ')) *p-- = 0;
            if (out[0]) return;
        } else {
            fclose(f);
        }
    }
    snprintf(out, outlen, "-1");
}

int is_bt_device_id(const char *target) {
    if (!target || !target[0]) return 0;
    if (strncmp(target, "bt", 2) == 0 || strcasecmp(target, "bluetooth") == 0 || strcasecmp(target, "bthid") == 0) return 1;

    #define BT_DEV_CACHE_SZ 32
    static struct {
        char id[64];
        int is_bt;
    } s_dev_cache[BT_DEV_CACHE_SZ];
    static int s_cache_head = 0;

    /* The answers hold until devices.json changes (a save writes a new file: another inode, size or
     * time): a device converted to combined, or turned into a Bluetooth one, is seen at once */
    static time_t s_cache_mtime;
    static off_t s_cache_size;
    static ino_t s_cache_ino;
    struct stat dst;
    if (stat(DEVICES_FILE, &dst) != 0) memset(&dst, 0, sizeof(dst));
    if (dst.st_mtime != s_cache_mtime || dst.st_size != s_cache_size || dst.st_ino != s_cache_ino) {
        memset(s_dev_cache, 0, sizeof(s_dev_cache));
        s_cache_head = 0;
        s_cache_mtime = dst.st_mtime;
        s_cache_size = dst.st_size;
        s_cache_ino = dst.st_ino;
    }

    for (int i = 0; i < BT_DEV_CACHE_SZ; i++) {
        if (s_dev_cache[i].id[0] && strcmp(s_dev_cache[i].id, target) == 0) {
            return s_dev_cache[i].is_bt;
        }
    }

    int is_bt = 0;
    const char *dpath = DEVICES_FILE;
    FILE *f = fopen(dpath, "r");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0 && sz <= 1000000) {
            char *buf = (char *)malloc(sz + 1);
            if (buf) {
                size_t n = fread(buf, 1, sz, f);
                buf[n] = 0;
                cJSON *root = cJSON_Parse(buf);
                free(buf);
                if (root) {
                    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
                    if (devs && cJSON_IsArray(devs)) {
                        cJSON *item = NULL;
                        cJSON_ArrayForEach(item, devs) {
                            cJSON *j_id = cJSON_GetObjectItemCaseSensitive(item, "id");
                            char id_str[64] = {0};
                            if (j_id) {
                                if (cJSON_IsNumber(j_id)) snprintf(id_str, sizeof(id_str), "%ld", (long)j_id->valuedouble);
                                else if (cJSON_IsString(j_id) && j_id->valuestring) strncpy(id_str, j_id->valuestring, sizeof(id_str) - 1);
                            }
                            cJSON *j_name = cJSON_GetObjectItemCaseSensitive(item, "name");
                            const char *name_str = (j_name && cJSON_IsString(j_name)) ? j_name->valuestring : "";
                            if ((id_str[0] && strcmp(id_str, target) == 0) ||
                                (name_str && name_str[0] && strcasecmp(name_str, target) == 0)) {
                                cJSON *j_type = cJSON_GetObjectItemCaseSensitive(item, "type");
                                cJSON *j_tr = cJSON_GetObjectItemCaseSensitive(item, "transport");
                                if (j_type && cJSON_IsString(j_type) && strcasecmp(j_type->valuestring, "BT") == 0) {
                                    is_bt = 1;
                                } else if (device_is_combined(item)) {
                                    /* not a Bluetooth device as a whole: hub_daemon sends each key
                                     * over its command's own transport (Bluetooth keys through the
                                     * key pipe), as for any device that is not BT */
                                    is_bt = 0;
                                } else if (j_tr && cJSON_IsNumber(j_tr) && (int)j_tr->valuedouble == 32) {
                                    is_bt = 1;
                                }
                                break;
                            }
                        }
                    }
                    cJSON_Delete(root);
                }
            }
        }
        fclose(f);
    }

    strncpy(s_dev_cache[s_cache_head].id, target, sizeof(s_dev_cache[s_cache_head].id) - 1);
    s_dev_cache[s_cache_head].id[sizeof(s_dev_cache[s_cache_head].id) - 1] = '\0';
    s_dev_cache[s_cache_head].is_bt = is_bt;
    s_cache_head = (s_cache_head + 1) % BT_DEV_CACHE_SZ;
    return is_bt;
}

bool is_remote_release_packet(const uint8_t *data, uint16_t len) {
    if (!data || len < 1) return false;
    if (data[0] == 0x01 && len >= 3) {
        uint8_t k = (len >= 4 && data[1] == 0) ? data[3] : data[2];
        return (k == 0x00 && data[1] == 0);
    }
    if (len == 8) {
        uint8_t k = (data[1] == 0 && data[3] != 0) ? data[3] : data[2];
        return (k == 0x00 && data[0] == 0);
    }
    if (data[0] == 0x02 && len >= 3) {
        uint16_t cc = (uint16_t)data[1] | ((uint16_t)data[2] << 8);
        return (cc == 0x0000);
    }
    if (len >= 2 && len < 8 && data[0] != 0x01) {
        uint16_t cc = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
        return (cc == 0x0000);
    }
    return false;
}

static void remote_wake_grace_timeout_handler(btstack_timer_source_t *ts) {
    bt_input_t *in = btstack_run_loop_get_timer_context(ts);
    in->wake_grace_active = false;
    hub_bt_log_debug("Remote wake grace window closed; full hold-mode active");
}

static void remote_hold_timer_stop(bt_input_t *in) {
    if (in->hold_timer_active) {
        btstack_run_loop_remove_timer(&in->hold_timer);
        in->hold_timer_active = false;
    }
}

static void remote_hold_timeout_handler(btstack_timer_source_t *ts);

static void remote_hold_timer_start(bt_input_t *in, uint32_t ms) {
    remote_hold_timer_stop(in);
    input_timer_start(in, &in->hold_timer, remote_hold_timeout_handler, ms);
    in->hold_timer_active = true;
}

static void remote_hold_timeout_handler(btstack_timer_source_t *ts) {
    bt_input_t *in = btstack_run_loop_get_timer_context(ts);
    in->hold_timer_active = false;
    if (!in->active_btn[0] || in->btn_repeats) return;
    in->btn_last_repeat_ms = get_time_monotonic_ms();
    dispatch_button_event(in, in->active_btn, 2 /* hold */);
    remote_hold_timer_start(in, REMOTE_HOLD_EVERY_MS);
}

static void remote_watchdog_timeout_handler(btstack_timer_source_t *ts);

static void remote_watchdog_arm(bt_input_t *in) {
    if (in->watchdog_active) {
        btstack_run_loop_remove_timer(&in->watchdog_timer);
    }
    input_timer_start(in, &in->watchdog_timer, remote_watchdog_timeout_handler, 10000);
    in->watchdog_active = true;
}

/* The key is up (a release report), or the link that would bring its release is gone */
static void remote_key_up(bt_input_t *in) {
    if (in->watchdog_active) {
        btstack_run_loop_remove_timer(&in->watchdog_timer);
        in->watchdog_active = false;
    }
    remote_hold_timer_stop(in);
    in->btn_down_ms = 0;
    in->btn_last_repeat_ms = 0;
    in->btn_repeats = false;
    if (in->active_btn[0]) {
        dispatch_button_event(in, in->active_btn, 0 /* release */);
        in->active_btn[0] = 0;
    } else {
        release_hosts_unless_held(in);
    }
}

static void remote_watchdog_timeout_handler(btstack_timer_source_t *ts) {
    bt_input_t *in = btstack_run_loop_get_timer_context(ts);
    in->watchdog_active = false;
    remote_hold_timer_stop(in);
    in->wake_grace_active = false;
    in->btn_down_ms = 0;
    in->btn_last_repeat_ms = 0;
    in->btn_repeats = false;
    if (in->active_btn[0]) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Remote hold watchdog expired (auto-release): %s", in->active_btn);
        hub_bt_log_debug(msg);
        dispatch_button_event(in, in->active_btn, 0 /* release */);
        in->active_btn[0] = 0;
    }
}

/* Whether addr, the host of a device, is the one the next key goes to. A device without a usable
 * address has no host of its own: its keys go to the current one. */
static int bt_host_is_target(const char *addr) {
    bd_addr_t a;
    if (!addr[0] || !parse_bd_addr(addr, a)) return 1;
    uint16_t cid = g_active_host_idx == -1 ? get_target_host_hid_cid() : 0;
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (memcmp(g_hosts[i].addr, a, sizeof(bd_addr_t)) != 0) continue;
        return i == g_active_host_idx || (cid && g_hosts[i].connected && g_hosts[i].hid_cid == cid);
    }
    return 0;
}

/* Whether the command repeats while held; its saved code goes into code ("" when it has none), the
 * address of its device's host into host ("" when it names none) */
static int bt_cmd_is_repeatable(const char *target, const char *command_id, const char *command,
                                char *code, size_t code_len, char host[32]) {
    code[0] = '\0';
    host[0] = '\0';
    if (!command_id) command_id = "";
    if (!command) command = "";
    if (!target || !target[0] || (!command_id[0] && !command[0])) return 1;
    FILE *f = fopen(DEVICES_FILE, "r");
    if (!f) return !cmd_class_name_is_fire_once_default(command);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    int repeatable = 1;
    if (sz > 0 && sz <= 1000000) {
        char *buf = (char *)malloc((size_t)sz + 1);
        if (buf) {
            size_t n = fread(buf, 1, (size_t)sz, f);
            buf[n] = '\0';
            cJSON *root = cJSON_Parse(buf);
            free(buf);
            if (root) {
                cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
                cJSON *d = NULL;
                cJSON_ArrayForEach(d, (cJSON_IsArray(devs) ? devs : NULL)) {
                    cJSON *jid = cJSON_GetObjectItemCaseSensitive(d, "id");
                    char id_str[64] = {0};
                    if (cJSON_IsNumber(jid)) snprintf(id_str, sizeof(id_str), "%ld", (long)jid->valuedouble);
                    else if (cJSON_IsString(jid)) snprintf(id_str, sizeof(id_str), "%s", jid->valuestring);
                    cJSON *jn = cJSON_GetObjectItemCaseSensitive(d, "name");
                    const char *nstr = cJSON_IsString(jn) ? jn->valuestring : "";
                    if (strcmp(id_str, target) == 0 || (nstr[0] && strcasecmp(nstr, target) == 0)) {
                        const char *ha = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(d, "bdaddr"));
                        if (ha) snprintf(host, 32, "%s", ha);
                        cJSON *cmds = cJSON_GetObjectItemCaseSensitive(d, "commands");
                        cJSON *c = NULL, *matched = NULL;
                        cJSON_ArrayForEach(c, (cJSON_IsArray(cmds) ? cmds : NULL)) {
                            const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "id"));
                            const char *cn = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name"));
                            if (command_id[0] && cid && strcmp(cid, command_id) == 0) { matched = c; break; }
                            if (command[0] && cn && strcasecmp(cn, command) == 0) { matched = c; break; }
                        }
                        if (matched) {
                            repeatable = hw_command_is_repeatable(d, matched);
                            const char *kc = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(matched, "keyCode"));
                            if (!kc || !kc[0]) kc = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(matched, "raw"));
                            if (kc) snprintf(code, code_len, "%s", kc);
                        } else repeatable = !cmd_class_name_is_fire_once_default(command);
                        break;
                    }
                }
                cJSON_Delete(root);
            }
        }
    }
    fclose(f);
    return repeatable;
}

/* Key layers (docs/API.md 6.7), as an RF remote's (7.6): while one is on, the keys of the map's
 * "layers" -> <the layer's name, or its activity's id for the activity's own> come before the
 * activity's, and a key bound as layer_toggle turns it over. The remote has a layer of its own,
 * kept here, so it needs no RF remote and no hub_rf. With "layerSlot" (1 to REMOTE_SLOT_MAX) in
 * the map it shares that RF slot's instead, which hub_rf keeps (rf_keymap.h): both remotes turn
 * the same one over, and an app turns it on through POST /api/rf/layer while its menu is up.
 * hub_rf writes its layers to RF_LAYER_FILE at every change (remote_slots.h), and a key reads
 * them there: only a layer_toggle asks hub_rf, to turn the layer over. */
static int remote_layer_slot(const cJSON *map) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(map, "layerSlot");
    return (cJSON_IsNumber(j) && j->valueint >= 1 && j->valueint <= REMOTE_SLOT_MAX) ? j->valueint : 0;
}

static bool remote_layers_bind(const cJSON *map, const char *btn) {
    const cJSON *layers = cJSON_GetObjectItemCaseSensitive(map, "layers");
    const cJSON *layer;
    if (!cJSON_IsObject(layers)) return false;
    cJSON_ArrayForEach(layer, layers) {
        if (cJSON_IsObject(layer) && cJSON_GetObjectItemCaseSensitive(layer, btn)) return true;
    }
    return false;
}

/* The remote's own layer: on while s_own_layer_act is set, with its name, "" for the activity's
 * own. In memory only, and for the run of the activity it was turned on in: every switch counts
 * one more in ACTIVITY_SWITCHES_FILE, so one that ends in the same activity turns it off too. */
static char s_own_layer_act[32] = "";
static char s_own_layer_name[RF_LAYER_NAME_MAX] = "";
static unsigned long s_own_layer_switches = 0;

static unsigned long read_activity_switches(void) {
    unsigned long n = 0;
    FILE *f = fopen(ACTIVITY_SWITCHES_FILE, "r");
    if (!f) return 0;
    if (fscanf(f, "%lu", &n) != 1) n = 0;
    fclose(f);
    return n;
}

/* An activity is being started or stopped: the state says so and hub_daemon has written the
 * activity it goes to. A Help re-send of the running activity says "starting" without one. */
static bool activity_switch_under_way(void) {
    char st[32] = "", target[32] = "";
    FILE *f = fopen(ACTIVITY_STATE_FILE, "r");
    if (!f) return false;
    if (fscanf(f, "%31s", st) != 1) st[0] = '\0';
    fclose(f);
    if (strcmp(st, "starting") != 0 && strcmp(st, "stopping") != 0) return false;
    f = fopen(ACTIVITY_TARGET_FILE, "r");
    if (!f) return false;
    if (fscanf(f, "%31s", target) != 1) target[0] = '\0';
    fclose(f);
    return target[0] != '\0';
}

static bool own_layer_on(const char *act_id, unsigned long switches) {
    if (!s_own_layer_act[0]) return false;
    if (strcmp(act_id, "-1") != 0 && strcmp(s_own_layer_act, act_id) == 0 && s_own_layer_switches == switches) return true;
    s_own_layer_act[0] = s_own_layer_name[0] = '\0';
    log_msg("Key layer of the remote off: the activity was switched");
    return false;
}

/* Turns the remote's own layer over for a key that went down in act_id: "on" or "off" as it
 * turned, NULL when it did not. name: the named layer the key asks for, "" for whichever is on,
 * or the activity's own. */
static const char *own_layer_toggle(const cJSON *map, const char *name, const char *act_id) {
    /* the count before the rest, as hub_rf reads them: a switch that begins in between is seen as
     * one below, or leaves this layer with the count from before it, which is off */
    unsigned long switches = read_activity_switches();
    char now[32] = "-1";
    read_current_activity(now, sizeof(now));
    if (strcmp(now, act_id) != 0) return NULL; /* switched while the key was down */
    if (own_layer_on(act_id, switches) && (!name[0] || strcmp(s_own_layer_name, name) == 0)) {
        s_own_layer_act[0] = s_own_layer_name[0] = '\0';
        return "off";
    }
    if (activity_switch_under_way()) return NULL;
    if (name[0] && !cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(map, "layers"), name)))
        return NULL;
    snprintf(s_own_layer_act, sizeof(s_own_layer_act), "%s", act_id);
    snprintf(s_own_layer_name, sizeof(s_own_layer_name), "%s", name);
    s_own_layer_switches = switches;
    return "on";
}

/* hub_rf's file as it was when a toggle found no hub_rf to ask (its port refused the connection:
 * hub_rf died without removing the file) while the file had the layer on. Nothing can turn that
 * layer off, so that very file is no state: the keys are the activity's until hub_rf writes
 * again, which it does when it starts. */
static struct {
    bool set;
    ino_t ino;
    time_t mtime;
    off_t size;
} s_layer_file_dead;

static void shared_layer_file_dead(void) {
    struct stat st;
    if (stat(RF_LAYER_FILE, &st) != 0) return;
    s_layer_file_dead.set = true;
    s_layer_file_dead.ino = st.st_ino;
    s_layer_file_dead.mtime = st.st_mtime;
    s_layer_file_dead.size = st.st_size;
    log_msg("Key layers of hub_rf: it is not running, its last state is dropped");
}

/* The slot's shared layer, as hub_rf wrote it last (remote_slots.h), for a key that went down in
 * act_id at that count of activity switches: 1 on (key_out: its name, or act_id for the
 * activity's own), 0 off, -1 when there is no file (hub_rf has not run, or has stopped) or the
 * file is one a dead hub_rf left. hub_rf's rule for "on" is checked here, so a layer is off from
 * the moment a switch begins, before hub_rf has seen it. */
static int shared_layer_read(int slot, const char *act_id, unsigned long switches, char *key_out, size_t key_len) {
    if (key_out && key_len) key_out[0] = '\0';
    FILE *f = fopen(RF_LAYER_FILE, "r");
    if (!f) return -1;
    if (s_layer_file_dead.set) {
        struct stat st;
        if (fstat(fileno(f), &st) == 0 && st.st_ino == s_layer_file_dead.ino &&
            st.st_mtime == s_layer_file_dead.mtime && st.st_size == s_layer_file_dead.size) {
            fclose(f);
            return -1;
        }
        s_layer_file_dead.set = false; /* hub_rf has written since */
    }
    char line[128];
    int on = 0;
    while (fgets(line, sizeof(line), f)) {
        int s = 0;
        unsigned long sw = 0;
        char act[32] = "", name[RF_LAYER_NAME_MAX] = "";
        if (sscanf(line, "%d %lu %31s %23s", &s, &sw, act, name) < 3 || s != slot) continue;
        if (strcmp(act_id, "-1") != 0 && strcmp(act, act_id) == 0 && sw == switches) {
            on = 1;
            if (key_out && key_len) snprintf(key_out, key_len, "%s", name[0] ? name : act);
        }
        break;
    }
    fclose(f);
    return on;
}

/* Sets the slot's layer through hub_rf (POST /api/rf/layer, with the name of a named layer or
 * ""), which answers with the state it left: 1 on (key_out: its name, or its activity's id for
 * the activity's own), 0 off. -1 when the request did not reach hub_rf or its answer is none,
 * RF_LAYER_LATE when hub_rf has the request and did not answer within 400 ms: it answers its API
 * one request at a time, and sets the layer when it comes to this one. RF_LAYER_GONE when nothing
 * listens on its port: hub_rf is not running. */
#define RF_LAYER_LATE (-2)
#define RF_LAYER_GONE (-3)
static int rf_layer_post(int slot, int set_on, const char *name, char *key_out, size_t key_len) {
    if (key_out && key_len) key_out[0] = '\0';
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = { .tv_sec = 0, .tv_usec = 400000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(RF_API_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        int gone = errno == ECONNREFUSED;
        close(fd);
        return gone ? RF_LAYER_GONE : -1;
    }
    char req[224];
    int rl = snprintf(req, sizeof(req), "POST /api/rf/layer?slot=%d&on=%d%s%s HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                      "Content-Length: 0\r\nConnection: close\r\n\r\n", slot, set_on ? 1 : 0,
                      (name && name[0]) ? "&name=" : "", name ? name : "");
    if (rl <= 0 || rl >= (int)sizeof(req) || write(fd, req, (size_t)rl) != rl) {
        close(fd);
        return -1;
    }
    char buf[4096];
    size_t got = 0;
    ssize_t n = 0;
    while (got < sizeof(buf) - 1 && (n = read(fd, buf + got, sizeof(buf) - 1 - got)) > 0) got += (size_t)n;
    bool timed_out = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    close(fd);
    buf[got] = '\0';
    const char *body = strstr(buf, "\r\n\r\n");
    cJSON *root = body ? cJSON_Parse(body + 4) : NULL;
    cJSON *slots = root ? cJSON_GetObjectItemCaseSensitive(root, "slots") : NULL;
    cJSON *entry;
    int on = timed_out ? RF_LAYER_LATE : -1;
    cJSON_ArrayForEach(entry, slots) {
        cJSON *js = cJSON_GetObjectItemCaseSensitive(entry, "slot");
        if (!cJSON_IsNumber(js) || js->valueint != slot) continue;
        cJSON *jact = cJSON_GetObjectItemCaseSensitive(entry, "activity");
        cJSON *jname = cJSON_GetObjectItemCaseSensitive(entry, "name");
        on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "on")) ? 1 : 0;
        const char *key = (cJSON_IsString(jname) && jname->valuestring[0]) ? jname->valuestring
                        : cJSON_IsString(jact) ? jact->valuestring : "";
        if (on && key_out && key_len) snprintf(key_out, key_len, "%s", key);
        break;
    }
    cJSON_Delete(root);
    return on;
}

/* What a press is looked up in: the running activity and, after a newline (an activity id read
 * from a file never has one), the key layer that is on. Taken once, when the key goes down, and
 * kept with it (key_disambig.h's ctx): its long press, or the short press told apart only after
 * the double press window, belongs to the layer the key was pressed in. A shared layer is read
 * from hub_rf's file, for a key some layer binds, and hub_rf is not asked: when it has written
 * none, or left one behind and is gone, the keys are the activity's. */
static void bt_press_ctx(const char *btn, char *out, size_t outlen) {
    char act_id[32] = "-1", lkey[40] = "";
    unsigned long switches = read_activity_switches();
    read_current_activity(act_id, sizeof(act_id));
    cJSON *map = get_cached_map();
    if (map && remote_layers_bind(map, btn)) {
        int lslot = remote_layer_slot(map);
        if (!lslot) {
            if (own_layer_on(act_id, switches))
                snprintf(lkey, sizeof(lkey), "%s", s_own_layer_name[0] ? s_own_layer_name : act_id);
        } else if (shared_layer_read(lslot, act_id, switches, lkey, sizeof(lkey)) < 0) {
            hub_bt_log_debug("No key layer state from hub_rf: the activity's keys");
        }
    }
    snprintf(out, outlen, "%s%s%s", act_id, lkey[0] ? "\n" : "", lkey);
}

/* ctx: an activity id, or bt_press_ctx()'s */
static void bt_ctx_activity(const char *ctx, char *out, size_t outlen) {
    snprintf(out, outlen, "%.*s", (int)strcspn(ctx ? ctx : "", "\n"), ctx ? ctx : "");
}

/* The binding of btn in obj (a layer, activity or default map), also under its other name: a map
 * saved as consumer_0x00ab still resolves once the usage has a proper name, and one saved with
 * the name resolves under its generic name. */
static cJSON *map_btn_item(cJSON *obj, const char *btn) {
    if (!obj || !cJSON_IsObject(obj)) return NULL;
    cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, btn);
    if (it) return it;
    const char *alts[8];
    int n = bt_btn_alt_names(btn, alts, 8);
    for (int i = 0; i < n; i++) {
        it = cJSON_GetObjectItemCaseSensitive(obj, alts[i]);
        if (it) return it;
    }
    return NULL;
}

static cJSON *bt_resolve_btn_obj(const char *btn, const char *ctx) {
    cJSON *map = get_cached_map();
    if (!map) return NULL;
    const char *lkey = ctx ? strchr(ctx, '\n') : NULL;
    if (lkey) {
        cJSON *layer = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(map, "layers"), lkey + 1);
        cJSON *lb = cJSON_IsObject(layer) ? map_btn_item(layer, btn) : NULL;
        if (lb) return cJSON_IsObject(lb) ? lb : NULL; /* {} or null there: the key does nothing in the layer */
    }
    char act_id[32];
    bt_ctx_activity(ctx, act_id, sizeof(act_id));
    cJSON *activities = cJSON_GetObjectItemCaseSensitive(map, "activities");
    if (!activities || !cJSON_IsObject(activities)) activities = map;
    cJSON *btn_obj = NULL;
    if (act_id[0] && strcmp(act_id, "-1") != 0) {
        cJSON *act_obj = cJSON_GetObjectItemCaseSensitive(activities, act_id);
        if (act_obj && cJSON_IsObject(act_obj)) btn_obj = map_btn_item(act_obj, btn);
    }
    if (!btn_obj) {
        cJSON *def_obj = cJSON_GetObjectItemCaseSensitive(activities, "-1");
        if (!def_obj) def_obj = cJSON_GetObjectItemCaseSensitive(activities, "default");
        if (def_obj && cJSON_IsObject(def_obj)) btn_obj = map_btn_item(def_obj, btn);
    }
    return (btn_obj && cJSON_IsObject(btn_obj)) ? btn_obj : NULL;
}

static bool bt_layer_name_ok(const char *name) {
    size_t n = strlen(name);
    return n > 0 && n < RF_LAYER_NAME_MAX && strspn(name, "0123456789") != n &&
           strspn(name, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") == n;
}

static void bt_send_binding(bt_input_t *in, const char *btn, const cJSON *btn_obj, int is_press);

/* The device command a layer_toggle sends: its "on" or "off", as a copy to free */
static cJSON *layer_toggle_cmd(const cJSON *send) {
    cJSON *cmd = cJSON_IsObject(send) ? cJSON_Duplicate(send, 1) : NULL;
    if (cmd) {
        cJSON_DeleteItemFromObjectCaseSensitive(cmd, "action");
        cJSON_AddStringToObject(cmd, "action", "device_cmd");
    }
    return cmd;
}

/* A toggle of a shared layer that hub_rf had not answered in time (RF_LAYER_LATE): hub_rf still
 * turns the layer when it comes to the request, and the toggle's "on" or "off" must go with it,
 * or the layer is on with the menu it belongs to closed. hub_rf's file is read every
 * LAYER_LATE_EVERY_MS until it shows the layer as the toggle left it; the command is sent then,
 * once (a tap: the key may be up by now). Given up after LAYER_LATE_MAX_MS, and when hub_rf
 * refused (a switch under way, no such layer): nothing is sent, as for a toggle that did not turn.
 * One at a time: the next toggle settles this one first. */
#define LAYER_LATE_EVERY_MS 50
#ifndef LAYER_LATE_MAX_MS /* a test's is shorter */
#define LAYER_LATE_MAX_MS 5000
#endif
static struct {
    int slot;        /* 0: none waits */
    char btn[64];    /* the toggle's key */
    bool want_on;
    char act[32];    /* the activity the key went down in */
    char key[40];    /* want_on: the layer it turns on, its name or act */
    uint64_t until;
    cJSON *cmd;      /* layer_toggle_cmd()'s, NULL when the toggle has none for this turn */
} s_layer_late;
static btstack_timer_source_t s_layer_late_timer;
static bool s_layer_late_timer_active = false;

/* Sends the waiting toggle's command when the layer has turned, or gives it up when its time is
 * over (always, with give_up). false: it still waits. */
static bool layer_late_settle(bool give_up) {
    if (!s_layer_late.slot) return true;
    char lkey[40], msg[160];
    int on = shared_layer_read(s_layer_late.slot, s_layer_late.act, read_activity_switches(), lkey, sizeof(lkey));
    bool turned = s_layer_late.want_on ? (on == 1 && strcmp(lkey, s_layer_late.key) == 0) : on == 0;
    if (!turned && !give_up && get_time_monotonic_ms() < s_layer_late.until) return false;
    snprintf(msg, sizeof(msg), "Key layer of RF slot %d %s in activity %s", s_layer_late.slot,
             !turned ? "not turned (hub_rf answered late and refused, or not at all)"
                     : s_layer_late.want_on ? "on (hub_rf answered late)" : "off (hub_rf answered late)",
             s_layer_late.act);
    log_msg(msg);
    cJSON *cmd = s_layer_late.cmd;
    s_layer_late.cmd = NULL;
    s_layer_late.slot = 0;
    if (s_layer_late_timer_active) {
        btstack_run_loop_remove_timer(&s_layer_late_timer);
        s_layer_late_timer_active = false;
    }
    if (turned && cmd) bt_send_binding(&s_inputs[0], s_layer_late.btn, cmd, 3 /* tap: no key of an input is behind it any more */);
    cJSON_Delete(cmd);
    return true;
}

static void layer_late_timer_handler(btstack_timer_source_t *ts) {
    UNUSED(ts);
    s_layer_late_timer_active = false;
    if (layer_late_settle(false)) return;
    btstack_run_loop_set_timer_handler(&s_layer_late_timer, layer_late_timer_handler);
    btstack_run_loop_set_timer(&s_layer_late_timer, LAYER_LATE_EVERY_MS);
    btstack_run_loop_add_timer(&s_layer_late_timer);
    s_layer_late_timer_active = true;
}

/* cmd: owned from here on */
static void layer_late_wait(const char *btn, int slot, bool want_on, const char *name, const char *act_id, cJSON *cmd) {
    s_layer_late.slot = slot;
    snprintf(s_layer_late.btn, sizeof(s_layer_late.btn), "%s", btn);
    s_layer_late.want_on = want_on;
    snprintf(s_layer_late.act, sizeof(s_layer_late.act), "%s", act_id);
    snprintf(s_layer_late.key, sizeof(s_layer_late.key), "%s", name[0] ? name : act_id);
    s_layer_late.until = get_time_monotonic_ms() + LAYER_LATE_MAX_MS;
    s_layer_late.cmd = cmd;
    s_layer_late_timer_active = false;
    layer_late_timer_handler(NULL);
}

/* Turns the shared layer of an RF slot over through hub_rf, as own_layer_toggle() does the
 * remote's own: "on" or "off" as it turned, NULL when it did not. Which way is decided from
 * hub_rf's file; hub_rf refuses a switch under way and a named layer the slot's map lacks.
 * *late: "on" or "off" when hub_rf has the request and has not answered yet. */
static const char *rf_layer_toggle(int lslot, const char *name, const char *act_id, const char **late) {
    char lkey[40], now[32] = "-1";
    unsigned long switches = read_activity_switches();
    read_current_activity(now, sizeof(now));
    if (strcmp(now, act_id) != 0) return NULL; /* switched while the key was down */
    int on = shared_layer_read(lslot, act_id, switches, lkey, sizeof(lkey));
    if (on < 0) return NULL;
    bool want_on = !(on && (!name[0] || strcmp(lkey, name) == 0));
    int r = rf_layer_post(lslot, want_on ? 1 : 0, name, lkey, sizeof(lkey));
    if (r == RF_LAYER_LATE) {
        *late = want_on ? "on" : "off";
        return NULL;
    }
    if (r == RF_LAYER_GONE) {
        /* a layer the file still has on would stay on for good: no hub_rf, no state */
        if (on == 1) shared_layer_file_dead();
        return NULL;
    }
    if (!want_on) return r == 0 ? "off" : NULL;
    return (r == 1 && strcmp(lkey, name[0] ? name : act_id) == 0) ? "on" : NULL;
}

/* A layer_toggle's press, as hub_rf's apply_layer_toggle_unlocked() for an RF remote. With a
 * "layer" it turns that named layer on or off; without one it turns off whichever is on, or the
 * activity's own on. Returns the binding's "on" or "off" to send, NULL when the layer did not
 * turn: no activity runs, one is being switched, there is no such named layer, or hub_rf did not
 * answer for a shared one (when it answers late, the command is sent then: layer_late_settle()). */
static const cJSON *bt_layer_toggle(const char *btn, const cJSON *b, const char *act_id) {
    const cJSON *map = get_cached_map();
    int lslot = map ? remote_layer_slot(map) : 0;
    const char *send = NULL, *late = NULL;
    layer_late_settle(true);
    if (map && act_id[0] && strcmp(act_id, "-1") != 0) {
        const cJSON *jl = cJSON_GetObjectItemCaseSensitive(b, "layer");
        const char *name = (cJSON_IsString(jl) && bt_layer_name_ok(jl->valuestring)) ? jl->valuestring : "";
        send = lslot ? rf_layer_toggle(lslot, name, act_id, &late) : own_layer_toggle(map, name, act_id);
        if (late) layer_late_wait(btn, lslot, strcmp(late, "on") == 0, name, act_id, layer_toggle_cmd(cJSON_GetObjectItemCaseSensitive(b, late)));
    }
    char whose[24] = "the remote", msg[176];
    if (lslot) snprintf(whose, sizeof(whose), "RF slot %d", lslot);
    snprintf(msg, sizeof(msg), "Key layer of %s %s in activity %s", whose,
             send ? send : late ? "not turned yet (hub_rf has not answered)"
                  : lslot ? "not turned (no activity, a switch under way, no such layer or no hub_rf)"
                          : "not turned (no activity, a switch under way or no such layer)", act_id);
    log_msg(msg);
    return send ? cJSON_GetObjectItemCaseSensitive(b, send) : NULL;
}

/* What the key's press (or its long or double press) runs, as a copy to free: NULL for nothing.
 * A layer_toggle is turned over here and becomes the device command it sends. */
static cJSON *bt_stage_binding(const char *btn, const char *ctx, kd_stage_t stage) {
    cJSON *b = bt_resolve_btn_obj(btn, ctx);
    if (b && stage == KD_STAGE_LONG) b = cJSON_GetObjectItemCaseSensitive(b, "longPress");
    else if (b && stage == KD_STAGE_DOUBLE) b = cJSON_GetObjectItemCaseSensitive(b, "doublePress");
    if (!cJSON_IsObject(b)) return NULL;
    const cJSON *j_act = cJSON_GetObjectItemCaseSensitive(b, "action");
    if (!j_act) j_act = cJSON_GetObjectItemCaseSensitive(b, "type");
    if (!cJSON_IsString(j_act) || strcmp(j_act->valuestring, "layer_toggle") != 0) return cJSON_Duplicate(b, 1);

    char act_id[32];
    bt_ctx_activity(ctx, act_id, sizeof(act_id));
    return layer_toggle_cmd(bt_layer_toggle(btn, b, act_id));
}

static void bt_held_set(bt_input_t *in, const char *btn, cJSON *binding) {
    cJSON_Delete(in->held_binding);
    in->held_binding = binding;
    snprintf(in->held_btn, sizeof(in->held_btn), "%s", btn);
}

/* For a release with nothing known to be held: it lifts every key of the Bluetooth host, so it is
 * left out while another input holds a key, which may be the host's. */
static void release_hosts_unless_held(const bt_input_t *in) {
    for (int i = 0; i <= BT_INPUT_MAX; i++) {
        if (&s_inputs[i] != in && s_inputs[i].active_btn[0]) return;
    }
    send_host_release_all();
}

/* btn: the remote's key; btn_obj: bt_stage_binding()'s; is_press: 1 press, 2 hold, 0 release, 3 tap */
static void bt_send_binding(bt_input_t *in, const char *btn, const cJSON *btn_obj, int is_press) {
    const char *act_name = (is_press == 2) ? "hold" : (is_press == 0 ? "release" : (is_press == 3 ? "tap" : "press"));
    cJSON *j_act = cJSON_GetObjectItemCaseSensitive(btn_obj, "action");
    if (!j_act) j_act = cJSON_GetObjectItemCaseSensitive(btn_obj, "type");
    const char *action = (j_act && cJSON_IsString(j_act)) ? j_act->valuestring : "";

    cJSON *j_tgt = cJSON_GetObjectItemCaseSensitive(btn_obj, "deviceId");
    if (!j_tgt) j_tgt = cJSON_GetObjectItemCaseSensitive(btn_obj, "targetDevice");
    if (!j_tgt) j_tgt = cJSON_GetObjectItemCaseSensitive(btn_obj, "activityId");
    if (!j_tgt) j_tgt = cJSON_GetObjectItemCaseSensitive(btn_obj, "targetActivity");
    const char *target = (j_tgt && cJSON_IsString(j_tgt)) ? j_tgt->valuestring : "";

    cJSON *j_cmd = cJSON_GetObjectItemCaseSensitive(btn_obj, "command");
    const char *cmd = (j_cmd && cJSON_IsString(j_cmd)) ? j_cmd->valuestring : "";
    cJSON *j_cid = cJSON_GetObjectItemCaseSensitive(btn_obj, "commandId");
    const char *cmd_id = (j_cid && cJSON_IsString(j_cid)) ? j_cid->valuestring : "";
    cJSON *j_tr = cJSON_GetObjectItemCaseSensitive(btn_obj, "transport");
    const char *tr = (j_tr && cJSON_IsString(j_tr)) ? j_tr->valuestring : "";
    cJSON *j_plug = cJSON_GetObjectItemCaseSensitive(btn_obj, "plugin");
    const char *plug = (j_plug && cJSON_IsString(j_plug)) ? j_plug->valuestring : "";

    char msg[160];
    if (strcmp(action, "passthrough_bt") == 0 && cmd[0]) {
        if (!g_host_connected || !g_host_hid_cid) {
            if (!g_host_reconnect_active) {
                bd_addr_t tgt;
                if (get_pinned_host_target(tgt)) start_host_reconnect(tgt, 20);
                else try_connect_host();
            }
        }
        if (g_host_connected && g_host_hid_cid) {
            if (is_press == 1 || is_press == 3) {
                int hold_mode = (is_press == 1 && !in->wake_grace_active && !cmd_class_name_is_fire_once_default(cmd)) ? 1 : 0;
                send_host_named_key_ex(cmd, hold_mode);
                snprintf(msg, sizeof(msg), "Dispatched passthrough_bt %s: %s", hold_mode ? "hold" : "tap", cmd);
            } else if (is_press == 0) {
                send_host_release_all();
                snprintf(msg, sizeof(msg), "Dispatched passthrough_bt release: %s", cmd);
            }
        } else {
            snprintf(msg, sizeof(msg), "passthrough_bt dropped (host connecting/offline): %s", cmd);
        }
        hub_bt_log_debug(msg);
    } else if (strcmp(action, "device_cmd") == 0 && target[0] && (cmd[0] || cmd_id[0])) {
        int to_bt = is_bt_device_id(target), rep = 1;
        char code[80] = "", host[32] = "";
        if (to_bt) rep = bt_cmd_is_repeatable(target, cmd_id, cmd, code, sizeof(code), host);
        /* By the request below, hub_daemon runs a saved script (bt_script.c) and sends the key of
         * a device whose host is not the current target, with its TARGET line. A key sent from
         * here goes to the current target: it went to the host used last. */
        if (to_bt && strncmp(code, "BT:SCRIPT:", 10) != 0 && bt_host_is_target(host)) {
            /* hub_daemon gives the command's event (docs/API.md 14.2); a hold gives none */
            if (is_press != 2) bt_req_begin_own(act_name, target, cmd_id, cmd, btn);
            if (!g_host_connected || !g_host_hid_cid) {
                if (!g_host_reconnect_active) {
                    bd_addr_t tgt;
                    if (get_pinned_host_target(tgt)) start_host_reconnect(tgt, 20);
                    else try_connect_host();
                }
            }
            if (g_host_connected && g_host_hid_cid) {
                if (is_press == 1 || is_press == 3) {
                    int hold_mode = (is_press == 1 && rep && !in->wake_grace_active) ? 1 : 0;
                    /* the saved code first, as hub_daemon sends it; the name when it is no key */
                    if (send_host_named_key_ex(code, hold_mode) || send_host_named_key_ex(cmd, hold_mode)) {
                        snprintf(msg, sizeof(msg), "Dispatched device_cmd %s to BT host: dev=%s cmd=%s", hold_mode ? "hold" : "tap", target, cmd);
                        hub_bt_log_debug(msg);
                        bt_req_end(true, true);
                        return;
                    }
                } else if (is_press == 0 && rep) {
                    send_host_release_all();
                    snprintf(msg, sizeof(msg), "Dispatched device_cmd release to BT host: dev=%s cmd=%s", target, cmd);
                    hub_bt_log_debug(msg);
                    bt_req_end(true, true);
                    return;
                } else if (!rep) {
                    bt_req_end_command(); /* a release that sends nothing */
                    return;
                }
                if (is_press != 2) bt_req_drop_own();
            } else {
                snprintf(msg, sizeof(msg), "device_cmd for BT host dev=%s cmd=%s dropped (host connecting/offline)", target, cmd);
                hub_bt_log_debug(msg);
                bt_req_end(true, false);
                return;
            }
        }
        /* live: a person's press, dropped by hub_daemon when it is late, as a key from the RF remote.
         * origin and button: the command came from this key of the Bluetooth remote (12.4, 14.2).
         * Built with cJSON: a command name may hold a quote or a backslash (12.2 refuses only <,
         * > and control characters, and Home Assistant names follow labels) */
        cJSON *jb = cJSON_CreateObject();
        char *body = NULL;
        if (jb) {
            cJSON_AddStringToObject(jb, "deviceId", target);
            cJSON_AddStringToObject(jb, "command", cmd);
            if (cmd_id[0]) cJSON_AddStringToObject(jb, "commandId", cmd_id);
            if (tr[0]) cJSON_AddStringToObject(jb, "transport", tr);
            if (plug[0]) cJSON_AddStringToObject(jb, "plugin", plug);
            cJSON_AddStringToObject(jb, "action", act_name);
            cJSON_AddBoolToObject(jb, "live", 1);
            cJSON_AddStringToObject(jb, "origin", "bt_remote");
            cJSON_AddStringToObject(jb, "button", btn);
            /* the binding's fixed value of a Home Assistant slider or select (12.4) */
            cJSON *jv = cJSON_GetObjectItemCaseSensitive(btn_obj, "value");
            if (jv && (cJSON_IsNumber(jv) || cJSON_IsString(jv))) cJSON_AddItemToObject(jb, "value", cJSON_Duplicate(jv, 1));
            body = cJSON_PrintUnformatted(jb);
            cJSON_Delete(jb);
        }
        if (body) {
            trigger_http_post("/api/ir-send", body);
            cJSON_free(body);
        }
        snprintf(msg, sizeof(msg), "Dispatched device_cmd %s: dev=%s cmd=%s", act_name, target, cmd);
        hub_bt_log_debug(msg);
    } else if (is_press == 1 || is_press == 3) {
        if (strcmp(action, "activity_start") == 0 && target[0]) {
            char body[64];
            snprintf(body, sizeof(body), "{\"id\":\"%s\"}", target);
            trigger_http_post("/api/activity-start", body);
            snprintf(msg, sizeof(msg), "Dispatched activity_start: %s", target);
            hub_bt_log_debug(msg);
        } else if (strcmp(action, "activity_stop") == 0) {
            trigger_http_post("/api/activity-stop", "{}");
            hub_bt_log_debug("Dispatched activity_stop");
        } else {
            snprintf(msg, sizeof(msg), "Unhandled mapping: act=%s tgt=%s cmd=%s", action, target, cmd);
            hub_bt_log_debug(msg);
        }
    }
}

/* The key's event for hub_daemon's bus (Home Assistant and MQTT see it): the key as "button" and,
 * when it sent a device command, that command as "deviceId" and "command", as hub_rf posts an RF
 * remote's: a listener can tell a layer_toggle that sent "off" from one that sent "on". A key
 * with a long or double press has not sent anything yet when it goes down. */
static void bt_button_event(const char *btn, int is_press, const cJSON *binding) {
    cJSON *ev = cJSON_CreateObject();
    if (!ev) return;
    cJSON_AddStringToObject(ev, "button", btn);
    cJSON_AddStringToObject(ev, "action", is_press == 1 ? "press" : (is_press == 2 ? "hold" : "release"));
    cJSON_AddStringToObject(ev, "source", "bt_remote");
    const cJSON *j_act = cJSON_GetObjectItemCaseSensitive(binding, "action");
    if (!j_act) j_act = cJSON_GetObjectItemCaseSensitive(binding, "type");
    const char *action = cJSON_IsString(j_act) ? j_act->valuestring : "";
    const cJSON *j_cmd = cJSON_GetObjectItemCaseSensitive(binding, "command");
    if ((strcmp(action, "device_cmd") == 0 || strcmp(action, "passthrough_bt") == 0) &&
        cJSON_IsString(j_cmd) && j_cmd->valuestring[0]) {
        const cJSON *j_dev = cJSON_GetObjectItemCaseSensitive(binding, "deviceId");
        if (!j_dev) j_dev = cJSON_GetObjectItemCaseSensitive(binding, "targetDevice");
        if (cJSON_IsString(j_dev) && j_dev->valuestring[0]) cJSON_AddStringToObject(ev, "deviceId", j_dev->valuestring);
        cJSON_AddStringToObject(ev, "command", j_cmd->valuestring);
    }
    char *body = cJSON_PrintUnformatted(ev);
    cJSON_Delete(ev);
    if (body) trigger_http_post("/api/button-press", body);
    cJSON_free(body);
}

/* One step of a key (key_disambig.h). down: the key whose press this call is, its bus event not
 * sent yet: it goes before the command, with it. */
static void bt_dispatch_stage(const kd_emit_t *em, const char **down) {
    bt_input_t *in = &s_inputs[em->slot];
    if (em->action == KD_OUT_PRESS || em->action == KD_OUT_TAP) {
        cJSON *b = bt_stage_binding(em->key, em->ctx, em->stage);
        if (em->action == KD_OUT_PRESS && down && *down && strcmp(*down, em->key) == 0) {
            bt_button_event(em->key, 1, b);
            *down = NULL;
        }
        if (b) bt_send_binding(in, em->key, b, em->action == KD_OUT_PRESS ? 1 : 3);
        if (em->action == KD_OUT_PRESS) bt_held_set(in, em->key, b);
        else cJSON_Delete(b);
        return;
    }
    bool held = in->held_btn[0] && strcmp(in->held_btn, em->key) == 0;
    if (em->action == KD_OUT_HOLD) {
        if (held && in->held_binding) bt_send_binding(in, em->key, in->held_binding, 2);
        return;
    }
    if (held && in->held_binding) bt_send_binding(in, em->key, in->held_binding, 0);
    else release_hosts_unless_held(in);
    if (held) bt_held_set(in, "", NULL);
}

static void bt_kd_arm_timer(void);

static void bt_kd_timer_handler(btstack_timer_source_t *ts) {
    UNUSED(ts);
    s_bt_kd_timer_active = false;
    kd_emit_t emits[8];
    int n = kd_tick(&s_bt_kd_table, get_time_monotonic_ms(), emits, 8);
    for (int i = 0; i < n; i++) {
        bt_dispatch_stage(&emits[i], NULL);
    }
    bt_kd_arm_timer();
}

static void bt_kd_arm_timer(void) {
    if (s_bt_kd_timer_active) {
        btstack_run_loop_remove_timer(&s_bt_kd_timer);
        s_bt_kd_timer_active = false;
    }
    if (kd_has_pending(&s_bt_kd_table)) {
        btstack_run_loop_set_timer_handler(&s_bt_kd_timer, bt_kd_timer_handler);
        btstack_run_loop_set_timer(&s_bt_kd_timer, 20);
        btstack_run_loop_add_timer(&s_bt_kd_timer);
        s_bt_kd_timer_active = true;
    }
}

static cJSON *binding_for(cJSON *activities, const char *act_id, const char *btn) {
    cJSON *binding = NULL;
    if (act_id[0] && strcmp(act_id, "-1") != 0) {
        cJSON *act_obj = cJSON_GetObjectItemCaseSensitive(activities, act_id);
        if (act_obj && cJSON_IsObject(act_obj)) {
            binding = cJSON_GetObjectItemCaseSensitive(act_obj, btn);
        }
    }
    if (!binding) {
        cJSON *def_obj = cJSON_GetObjectItemCaseSensitive(activities, "-1");
        if (!def_obj) def_obj = cJSON_GetObjectItemCaseSensitive(activities, "default");
        if (def_obj && cJSON_IsObject(def_obj)) {
            binding = cJSON_GetObjectItemCaseSensitive(def_obj, btn);
        }
    }
    return binding;
}

/* A BD remote has at most one key down. Retain only its small request,
 * never a pointer into the map: releasing after a reload or activity switch
 * must reach the device that received the press. */
static cJSON *bd_held;
static void bd_send_device(int press) {
    cJSON *action = cJSON_GetObjectItemCaseSensitive(bd_held, "action");
    if (action && cJSON_SetValuestring(action, press == 2 ? "hold" : press ? "press" : "release")) {
        char *body = cJSON_PrintUnformatted(bd_held);
        if (body) trigger_http_post("/api/ir-send", body);
        cJSON_free(body);
    }
    if (!press) {
        cJSON_Delete(bd_held);
        bd_held = NULL;
    }
}

/* What every request of a Classic HID key carries: live, and the key it came from (12.4, 14.2) */
static bool bd_add_origin(cJSON *req, const char *btn) {
    return cJSON_AddStringToObject(req, "action", "release") && cJSON_AddBoolToObject(req, "live", 1) &&
           cJSON_AddStringToObject(req, "origin", "bt_remote") && cJSON_AddStringToObject(req, "button", btn);
}

static void bd_press_device(cJSON *binding, const char *btn, const char *target, const char *cmd) {
    const char *fields[] = { "commandId", "transport", "plugin" };
    cJSON *req = cJSON_CreateObject();
    if (!req || !cJSON_AddStringToObject(req, "deviceId", target) ||
        !cJSON_AddStringToObject(req, "command", cmd) || !bd_add_origin(req, btn)) goto fail;
    for (size_t i = 0; i < sizeof(fields)/sizeof(fields[0]); i++) {
        cJSON *v = cJSON_GetObjectItemCaseSensitive(binding, fields[i]);
        if (v && (!cJSON_IsString(v) || !cJSON_AddStringToObject(req, fields[i], v->valuestring))) goto fail;
    }
    /* the binding's fixed value of a Home Assistant slider or select (12.4) */
    cJSON *value = cJSON_GetObjectItemCaseSensitive(binding, "value");
    if (value && (cJSON_IsNumber(value) || cJSON_IsString(value))) {
        cJSON *copy = cJSON_Duplicate(value, 1);
        if (!copy || !cJSON_AddItemToObject(req, "value", copy)) {
            cJSON_Delete(copy);
            goto fail;
        }
    }
    bd_held = req;
    bd_send_device(1);
    return;
fail:
    cJSON_Delete(req);
}

/* "classic:*": a Classic HID remote input passed straight through to a compatible output device.
 * The key's code goes out as it is, to the device's command with keyCode "PS3:<code>", holds
 * included. Only for an input whose plugin declares those codes (bt_classic_input_ps3_code). */
static void bd_press_code(const char *btn, const char *target, int code) {
    char keycode[8];
    snprintf(keycode, sizeof(keycode), "PS3:%02X", code & 0xFF);
    cJSON *req = cJSON_CreateObject();
    if (!req || !cJSON_AddStringToObject(req, "deviceId", target) ||
        !cJSON_AddStringToObject(req, "keyCode", keycode) || !bd_add_origin(req, btn)) {
        cJSON_Delete(req);
        return;
    }
    bd_held = req;
    bd_send_device(1);
}

static void dispatch_input(bt_input_t *in, const char *btn, int is_press, bool bd) {
    if (!btn || !btn[0]) return;
    if (is_press == 1) {
        strncpy(g_last_btn, btn, sizeof(g_last_btn) - 1);
        g_last_seen = time(NULL);
        update_status("ready");

        struct stat est;
        if (stat(BT_EVENT_FILE, &est) == 0 && est.st_size > LOG_MAX_BYTES) {
            char old[128];
            bt_path_ext(old, sizeof(old), BT_EVENT_FILE, ".1");
            unlink(old);
            rename(BT_EVENT_FILE, old);
        }
        FILE *ef = fopen(BT_EVENT_FILE, "a");
        if (ef) {
            fprintf(ef, "{\"timestamp\":%ld,\"button\":\"%s\",\"bdaddr\":\"%s\",\"event\":\"down\"}\n",
                    (long)g_last_seen, btn, bd ? bt_classic_input_addr_str() : bd_addr_to_str(remote_device.addr));
            fclose(ef);
        }

        char msg[160];
        snprintf(msg, sizeof(msg), "Button pressed: %s", btn);
        hub_bt_log_debug(msg);
    } else if (is_press == 2) {
        char msg[160];
        snprintf(msg, sizeof(msg), "Button repeat/hold: %s", btn);
        hub_bt_log_debug(msg);
    } else {
        FILE *ef = fopen(BT_EVENT_FILE, "a");
        if (ef) {
            fprintf(ef, "{\"timestamp\":%ld,\"button\":\"%s\",\"bdaddr\":\"%s\",\"event\":\"up\"}\n",
                    (long)time(NULL), btn, bd ? bt_classic_input_addr_str() : bd_addr_to_str(remote_device.addr));
            fclose(ef);
        }
        char msg[160];
        snprintf(msg, sizeof(msg), "Button released: %s", btn);
        hub_bt_log_debug(msg);
        if (in->wake_grace_active) {
            in->wake_grace_active = false;
            btstack_run_loop_remove_timer(&in->wake_grace_timer);
            hub_bt_log_debug("Remote first button released; wake grace window ended");
        }
    }

    if (bd && bd_held) {
        /* The hold and release of a classic: key, and the release a new press stands in for */
        int press = is_press == 2 ? 2 : 0;
        bt_button_event(in->held_btn, press, in->held_binding);
        bd_send_device(press);
        if (!press) bt_held_set(in, "", NULL);
        if (is_press != 1) return;
    }
    kd_emit_t emits[4];
    uint64_t now = get_time_monotonic_ms();
    if (is_press != 1) {
        /* A hold or the release goes with its press, not with the map or the activity of now. A
         * key whose press was not mapped sends nothing while it is held or when it comes up. */
        bt_button_event(btn, is_press, strcmp(in->held_btn, btn) == 0 ? in->held_binding : NULL);
        kd_entry_t *e = kd_find_entry(&s_bt_kd_table, input_slot(in), btn);
        if (!e) {
            if (is_press == 0) release_hosts_unless_held(in);
            return;
        }
        int n = kd_on_event(&s_bt_kd_table, input_slot(in), btn, is_press == 2 ? KD_EV_HOLD : KD_EV_RELEASE,
                            e->has_long, e->has_double, e->long_ms, e->double_ms, now, e->ctx, emits, 4);
        bt_kd_arm_timer();
        for (int i = 0; i < n; i++) bt_dispatch_stage(&emits[i], NULL);
        return;
    }

    bt_held_set(in, "", NULL);
    char ctx[sizeof(emits[0].ctx)];
    bt_press_ctx(btn, ctx, sizeof(ctx));
    cJSON *map = get_cached_map();
    if (bd && map) {
        char act_id[32];
        bt_ctx_activity(ctx, act_id, sizeof(act_id));
        cJSON *activities = cJSON_GetObjectItemCaseSensitive(map, "activities");
        if (!activities || !cJSON_IsObject(activities)) activities = map;
        cJSON *ps3_obj = NULL;
        char key[32];
        int len = snprintf(key, sizeof(key), "classic:%s", btn);
        if (len > 0 && (size_t)len < sizeof(key)) ps3_obj = binding_for(activities, act_id, key);
        cJSON *pass = ps3_obj ? NULL : binding_for(activities, act_id, "classic:*");
        const char *pass_act = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(pass, "action"));
        const char *pass_dev = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(pass, "deviceId"));
        int code = bt_classic_input_ps3_code(btn);
        if (pass_act && !strcmp(pass_act, "passthrough") && pass_dev && pass_dev[0] && code >= 0) {
            bt_held_set(in, btn, NULL);
            bt_button_event(btn, 1, NULL);
            bd_press_code(btn, pass_dev, code);
            return;
        }
        if (ps3_obj) {
            /* kept for the release: the map may be another one by then */
            bt_held_set(in, btn, cJSON_Duplicate(ps3_obj, 1));
            bt_button_event(btn, 1, ps3_obj);
            if (!cJSON_IsObject(ps3_obj)) return;
            cJSON *type = cJSON_GetObjectItemCaseSensitive(ps3_obj, "action");
            if (!type) type = cJSON_GetObjectItemCaseSensitive(ps3_obj, "type");
            const char *action = cJSON_GetStringValue(type);
            if (!action) return;
            if (!strcmp(action, "device_cmd")) {
                cJSON *target = cJSON_GetObjectItemCaseSensitive(ps3_obj, "deviceId");
                if (!target) target = cJSON_GetObjectItemCaseSensitive(ps3_obj, "targetDevice");
                const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ps3_obj, "command"));
                if (cJSON_IsString(target) && target->valuestring[0] && cmd && cmd[0])
                    bd_press_device(ps3_obj, btn, target->valuestring, cmd);
            } else if (!strcmp(action, "activity_start")) {
                cJSON *target = cJSON_GetObjectItemCaseSensitive(ps3_obj, "activityId");
                if (!target) target = cJSON_GetObjectItemCaseSensitive(ps3_obj, "targetActivity");
                if (cJSON_IsString(target) && target->valuestring[0]) {
                    char body[192];
                    cJSON *req = cJSON_CreateObject();
                    if (req && cJSON_AddStringToObject(req, "id", target->valuestring) &&
                        cJSON_PrintPreallocated(req, body, sizeof(body), 0))
                        trigger_http_post("/api/activity-start", body);
                    cJSON_Delete(req);
                }
            } else if (!strcmp(action, "activity_stop")) {
                trigger_http_post("/api/activity-stop", "{}");
            }
            return;
        }
    }
    cJSON *btn_obj = map ? bt_resolve_btn_obj(btn, ctx) : NULL;
    if (!btn_obj) {
        bt_button_event(btn, 1, NULL);
        if (!map) {
            log_msg("Mapping file not available or invalid JSON");
            return;
        }
        char act_id[32], msg[160];
        bt_ctx_activity(ctx, act_id, sizeof(act_id));
        snprintf(msg, sizeof(msg), "Button '%s' unmapped for activity %s", btn, act_id);
        hub_bt_log_debug(msg);
        return;
    }

    int has_long = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(btn_obj, "longPress")) ? 1 : 0;
    int has_double = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(btn_obj, "doublePress")) ? 1 : 0;
    cJSON *jlpm = cJSON_GetObjectItemCaseSensitive(btn_obj, "longPressMs");
    if (!jlpm) jlpm = cJSON_GetObjectItemCaseSensitive(map, "longPressMs");
    cJSON *jdpm = cJSON_GetObjectItemCaseSensitive(btn_obj, "doublePressMs");
    if (!jdpm) jdpm = cJSON_GetObjectItemCaseSensitive(map, "doublePressMs");
    uint32_t long_ms = (cJSON_IsNumber(jlpm) && jlpm->valueint > 0) ? kd_clamp_long_ms(jlpm->valueint) : KD_DEFAULT_LONG_MS;
    uint32_t double_ms = (cJSON_IsNumber(jdpm) && jdpm->valueint > 0) ? kd_clamp_double_ms(jdpm->valueint) : KD_DEFAULT_DOUBLE_MS;

    int n = kd_on_event(&s_bt_kd_table, input_slot(in), btn, KD_EV_PRESS, has_long, has_double, long_ms, double_ms,
                        now, ctx, emits, 4);
    bt_kd_arm_timer();
    const char *down = btn;
    for (int i = 0; i < n; i++) bt_dispatch_stage(&emits[i], &down);
    if (down) bt_button_event(btn, 1, NULL); /* a long or double press may follow: nothing sent yet */
}

static void dispatch_button_event(bt_input_t *in, const char *btn, int is_press) {
    dispatch_input(in, btn, is_press, false);
}

/* The Classic HID remote is an input of its own, so its keys do not end or double a key held on
 * the BLE remote. bt_classic_input.c gives the holds and the release. */
void dispatch_bd_button_event(const char *btn, int is_press) {
    bt_input_t *in = &s_inputs[BT_INPUT_CLASSIC];
    if (is_press == 1) snprintf(in->active_btn, sizeof(in->active_btn), "%s", btn ? btn : "");
    dispatch_input(in, btn, is_press, true);
    if (is_press == 0) in->active_btn[0] = '\0';
}

/* The map opts a specific input into typing. Its keyboard reports never fall
 * through to button mappings, even while off or with an unavailable host. */
static btstack_timer_source_t keyboard_timer;
static bool keyboard_wait_up;
static uint16_t keyboard_cid;
static unsigned long keyboard_switch;
static char keyboard_activity[64];
static bd_addr_t keyboard_host;
static uint8_t keyboard_last[8];

/* The two configs can be large. Resolve once per selection and notice atomic
 * replacements even during a hold. Never cache a disconnected host channel. */
static struct stat keyboard_devices, keyboard_activities;
static char resolved_activity[64], resolved_device[64];

static bool keyboard_config_current(void) {
    return keyboard_file_current(MAP_FILE, &map_identity) &&
           keyboard_file_current(DEVICES_FILE, &keyboard_devices) &&
           keyboard_file_current(ACTIVITIES_FILE, &keyboard_activities);
}

static bool keyboard_resolve(const char *device) {
    if (!device[0] || strlen(device) >= sizeof(resolved_device)) return false;
    if (!strcmp(resolved_activity, keyboard_activity) && !strcmp(resolved_device, device) &&
        keyboard_config_current()) return true;
    resolved_activity[0] = 0;
    if (stat(DEVICES_FILE, &keyboard_devices) || stat(ACTIVITIES_FILE, &keyboard_activities) ||
        !activity_device_host(keyboard_activity, device, keyboard_host)) return false;
    strcpy(resolved_activity, keyboard_activity);
    strcpy(resolved_device, device);
    return keyboard_config_current();
}

static void keyboard_end(void) {
    if (!keyboard_cid) return;
    btstack_run_loop_remove_timer(&keyboard_timer);
    bt_hid_keyboard_end();
    keyboard_cid = 0;
    memset(keyboard_last, 0, sizeof(keyboard_last));
    keyboard_wait_up = true;
}

static bool keyboard_running(char activity[64]) {
    char state[16];
    FILE *f = fopen(ACTIVITY_STATE_FILE, "r");
    if (!f) return false;
    bool running = fscanf(f, "%15s", state) == 1 && !strcmp(state, "running");
    fclose(f);
    if (!running) return false;
    f = fopen(ACTIVITY_NOW_FILE, "r");
    if (!f) return false;
    running = fscanf(f, "%63s", activity) == 1 && strcmp(activity, "-1");
    fclose(f);
    return running;
}

static uint16_t keyboard_channel(void) {
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        const host_conn_t *h = &g_hosts[i];
        if (h->connected && !memcmp(h->addr, keyboard_host, 6) &&
            h->profile == BT_PROFILE_KEYBOARD && (host_pages_effective(h) & BT_PAGE_KBD))
            return h->hid_cid;
    }
    return 0;
}

/* A held key may produce no further notifications. Watch the orchestrator,
 * including a stop and restart of the same activity between timer ticks. */
static bool keyboard_current(void) {
    char activity[64];
    return bt_hid_keyboard_active() && keyboard_config_current() && keyboard_channel() == keyboard_cid &&
           keyboard_running(activity) && !strcmp(activity, keyboard_activity) &&
           read_activity_switches() == keyboard_switch;
}

static void keyboard_watch(btstack_timer_source_t *ts) {
    if (!keyboard_file_current(MAP_FILE, &map_identity)) {
        bt_remote_invalidate_map();
        return;
    }
    if (!keyboard_current()) {
        keyboard_end();
        return;
    }
    btstack_run_loop_set_timer(ts, 50);
    btstack_run_loop_add_timer(ts);
}

static bool keyboard_input(const uint8_t *val, uint16_t len, bool hids) {
    /* A reload command can be lost. Check before dispatch so a stale map
     * cannot authorize a press or expose input to remote report logging. */
    bool changed = map_identity.st_ino && !keyboard_file_current(MAP_FILE, &map_identity);
    if (changed) bt_remote_invalidate_map();
    cJSON *map = get_cached_map();
    if (!map && (map_identity.st_ino || access(MAP_FILE, F_OK) == 0)) return true;
    cJSON *keyboard = cJSON_GetObjectItemCaseSensitive(map, "keyboard");
    cJSON *source = cJSON_GetObjectItemCaseSensitive(keyboard, "source");
    bd_addr_t addr;
    if (!cJSON_IsString(source) || !parse_bd_addr(source->valuestring, addr) ||
        is_null_bd_addr(addr) || memcmp(remote_device.addr, addr, 6)) {
        if (!keyboard_wait_up) return false;
        const uint8_t *held = ble_keyboard_report(val, len, hids);
        if (held && !memcmp(held, (uint8_t[8]){0}, 8)) keyboard_wait_up = false;
        return held != NULL;
    }

    if (changed) keyboard_wait_up = true;
    const uint8_t *keys = ble_keyboard_report(val, len, hids);
    if (!keys) {
        if (len == (hids ? 9 : 8) && (!hids || val[0] <= 1)) {
            keyboard_end();
            keyboard_wait_up = true;
        }
        return true;
    }
    static const uint8_t up[8] = {0};
    if (!memcmp(keys, up, 8)) {
        keyboard_end();
        keyboard_wait_up = false;
        return true;
    }
    if (keyboard_wait_up) return true;
    if (keyboard_cid) {
        if (!keyboard_current()) {
            keyboard_end();
            return true;
        }
        if (!memcmp(keys, keyboard_last, 8)) return true;
    } else {
        keyboard_switch = read_activity_switches();
        keyboard_wait_up = true;
        if (!keyboard_running(keyboard_activity)) return true;
        cJSON *targets = cJSON_GetObjectItemCaseSensitive(keyboard, "targets");
        cJSON *id = cJSON_GetObjectItemCaseSensitive(targets, keyboard_activity);
        if (!cJSON_IsString(id) || !keyboard_resolve(id->valuestring))
            return true;
        keyboard_cid = keyboard_channel();
        if (!keyboard_cid) return true;
        char check[64];
        if (!keyboard_running(check) || strcmp(check, keyboard_activity) ||
            read_activity_switches() != keyboard_switch) {
            keyboard_cid = 0;
            return true;
        }
        keyboard_wait_up = false;
        btstack_run_loop_set_timer_handler(&keyboard_timer, keyboard_watch);
        btstack_run_loop_set_timer(&keyboard_timer, 50);
        btstack_run_loop_add_timer(&keyboard_timer);
    }
    if (!keyboard_file_current(MAP_FILE, &map_identity) || !bt_hid_keyboard_live(keyboard_cid, keys)) keyboard_end();
    else memcpy(keyboard_last, keys, 8);
    return true;
}

/* Writes a report to the Bluetooth log while BT_DEBUG_FLAG exists */
static void remote_log_report(const char *what, const uint8_t *val, uint16_t len) {
    if (access(BT_DEBUG_FLAG, F_OK) != 0) return;
    char hex_buf[128];
    int hpos = snprintf(hex_buf, sizeof(hex_buf), "%s len=%u: ", what, len);
    for (uint16_t i = 0; i < len && i < 16; i++) {
        hpos += snprintf(hex_buf + hpos, sizeof(hex_buf) - hpos, "%02X ", val[i]);
    }
    log_msg(hex_buf);
}

/* One input report of the remote, from the HIDS client or the notification listener: a release,
 * a key down, or the key that is down already again (the remote's repeat) */
static void remote_report(bt_input_t *in, const uint8_t *val, uint16_t len) {
    if (is_remote_release_packet(val, len)) {
        remote_key_up(in);
        return;
    }

    const char *btn = parse_button(val, len);
    if (!btn) return;
    if (app_state != APP_READY) {
        app_state = APP_READY;
        bt_listen_remote_ready();
        update_status("ready");
    }
    if (in->active_btn[0] && strcmp(in->active_btn, btn) == 0) {
        /* the remote repeats: its repeats give the holds from now on */
        in->btn_repeats = true;
        remote_hold_timer_stop(in);
        remote_watchdog_arm(in);

        uint64_t now = get_time_monotonic_ms();
        if (now >= in->btn_down_ms + REMOTE_HOLD_FIRST_MS && now >= in->btn_last_repeat_ms + REMOTE_HOLD_EVERY_MS) {
            in->btn_last_repeat_ms = now;
            dispatch_button_event(in, btn, 2 /* hold/repeat */);
        }
        return;
    }
    if (in->active_btn[0]) {
        dispatch_button_event(in, in->active_btn, 0);
        in->active_btn[0] = 0;
    }
    remote_hold_timer_stop(in);
    strncpy(in->active_btn, btn, sizeof(in->active_btn) - 1);
    in->btn_down_ms = get_time_monotonic_ms();
    in->btn_last_repeat_ms = in->btn_down_ms;
    in->btn_repeats = false;
    dispatch_button_event(in, btn, 1 /* press */);
    remote_watchdog_arm(in);
    /* a woken remote's first press is a tap (as for a Bluetooth host): no holds of its own */
    if (!in->wake_grace_active) remote_hold_timer_start(in, REMOTE_HOLD_FIRST_MS);
}

void handle_gatt_notification_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    UNUSED(channel);
    UNUSED(size);
    if (packet_type != HCI_EVENT_PACKET) return;
    if (hci_event_packet_get_type(packet) != GATT_EVENT_NOTIFICATION) return;

    /* Buttons count only on an encrypted link: after re-encryption with the stored bond
     * (APP_READY) or after a pairing confirmed inside the pairing window (APP_W4_HIDS). BTstack
     * drops notifications of a bonded peer while the link is not encrypted, but not those of a
     * peer without a bond. */
    if (app_state != APP_READY && app_state != APP_W4_HIDS) return;

    /* the HIDS client has this report already, and the length read here is not the report's */
    bt_input_t *in = &s_inputs[0]; /* the one link there is */
    if (in->hids_connected) return;

    uint16_t val_len = gatt_event_notification_get_value_length(packet);
    const uint8_t *val = gatt_event_notification_get_value(packet);
    if (!val || val_len == 0) return;

    if (keyboard_input(val, val_len, false)) return;
    remote_log_report("GATT notify", val, val_len);
    remote_report(in, val, val_len);
}

void handle_gatt_client_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    UNUSED(packet_type);
    UNUSED(channel);
    UNUSED(size);

    if (hci_event_packet_get_type(packet) != HCI_EVENT_GATTSERVICE_META) return;
    bt_input_t *in = &s_inputs[0]; /* the one link there is */

    switch (hci_event_gattservice_meta_get_subevent_code(packet)) {
        case GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED: {
            uint8_t status = gattservice_subevent_hid_service_connected_get_status(packet);
            if (status == ERROR_CODE_SUCCESS) {
                log_msg("HIDS client connected successfully");
                in->hids_connected = true;
                in->wake_grace_active = true;
                btstack_run_loop_remove_timer(&in->wake_grace_timer);
                input_timer_start(in, &in->wake_grace_timer, remote_wake_grace_timeout_handler, 2500);
                app_state = APP_READY;
                bt_listen_remote_ready();
                update_status("ready");
                bt_tlv_store_if_changed(TLV_TAG_HOGD, (const uint8_t *)&remote_device, sizeof(remote_device));
            } else {
                char msg[64];
                snprintf(msg, sizeof(msg), "HIDS client connection failed (status=0x%02x)", status);
                log_msg(msg);
                gap_disconnect(connection_handle);
                schedule_reconnect(2000);
            }
            break;
        }
        case GATTSERVICE_SUBEVENT_HID_SERVICE_DISCONNECTED:
            keyboard_end();
            log_msg("HIDS client disconnected");
            in->hids_connected = false;
            in->wake_grace_active = true;
            btstack_run_loop_remove_timer(&in->wake_grace_timer);
            if (in->active_btn[0]) remote_key_up(in);
            app_state = APP_IDLE;
            update_status("disconnected");
            schedule_reconnect(1000);
            break;

        case GATTSERVICE_SUBEVENT_HID_REPORT: {
            const uint8_t *report = gattservice_subevent_hid_report_get_report(packet);
            uint16_t report_len = gattservice_subevent_hid_report_get_report_len(packet);
            if (keyboard_input(report, report_len, true)) break;
            remote_log_report("HID report", report, report_len);
            remote_report(in, report, report_len);
            break;
        }
        default:
            break;
    }
}

void bt_remote_on_disconnect(void) {
    bt_input_t *in = &s_inputs[0]; /* the one link there is */
    keyboard_end();
    in->hids_connected = false;
    in->wake_grace_active = true;
    btstack_run_loop_remove_timer(&in->wake_grace_timer);
    if (in->active_btn[0]) remote_key_up(in);
}
