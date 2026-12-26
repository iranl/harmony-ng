/*
 * Device state: the table, the bt_link and probe sources, the reports of the ha source, the
 * readers (device_state.h, docs/API.md section 13).
 *
 * One mutex guards the table. It is held for memory work only: never across a connection, a
 * name lookup, a config store call or hub_events_emit (the main loop runs the orchestrator).
 * Every timer runs on CLOCK_MONOTONIC (SNTP steps the wall clock); "since" is kept as the
 * monotonic time of the change and turned into Hub clock seconds when it is read.
 *
 * The functions named ds_*_locked take the time as an argument and are the rules themselves
 * (tests/test_device_state.c runs them on a fake clock); the rest is the wiring.
 */
#define _GNU_SOURCE
#include "device_state.h"
#include "config_sanitize.h"
#include "config_store.h"
#include "ha_catalog.h"
#include "ha_bridge.h"
#include "net_device.h"
#include "hub_events.h"
#include "net_action.h"
#include "hub_log.h"
#include "bt_ack.h"
#include "ws_server.h"
#include "cJSON.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#define DS_MAX MAX_IR_DEVICES                  /* entries: 32 plain + 64 Home Assistant (12.2, 13.1) */
#define DS_PLAIN_MAX (DS_MAX - HA_MAX_DEVICES) /* non-HA devices; 64 places reserved for HA catalog */
#define DS_ID_LEN 64                           /* a device id: up to 63 bytes, as the sanitizer keeps it */
#define DS_PROBE_INTERVAL_MS 10000     /* a probe round every 10 s (13.3) */
#define DS_PROBE_TIMEOUT_MS 2000       /* connection, request and status line together */
#define DS_RESOLVE_MS 300000           /* a probe host name is looked up at most every 5 min */
#define DS_RESOLVE_RETRY_MS 30000      /* a name that never resolved is tried again sooner */
#define DS_LOOKUP_BUDGET_MS 1000       /* no new lookup starts in a round once they took this long */
#define DS_BT_HOLD_MS 10000            /* a host that closed its link is off after 10 s down (13.2) */
#define DS_EVENT_GAP_MS 1000           /* at most one device_state event per device per second */
#define DS_CLOCK_VALID 1704067200L     /* before 2024-01-01 the Hub clock is not set: since null */

enum { DS_P_UNKNOWN = 0, DS_P_ON, DS_P_OFF };

/* Reports (13.4) */
#define DS_REPORT_GAP_MS 1000          /* at most one accepted report a second per reporter (429) */
#define DS_REPORT_STALE_MS 90000       /* nothing accepted for 90 s: its devices go unknown (rule 3) */
#define DS_INPUT_MAX 63                /* bytes of input */
#define DS_APP_MAX 32                  /* bytes of app */
#define DS_MODE_MAX 31                 /* bytes of mode and fan_mode: an option of a select (12.2) */
#define DS_TEMP_MIN (-999.0)
#define DS_TEMP_MAX 9999.0
#define DS_MEDIA_TEXT_MAX 127          /* bytes of title, artist, album */
#define DS_MEDIA_TIME_MAX 2147483647.0 /* INT32_MAX: printed as plain digits by cJSON */
#define DS_U53_MAX 9007199254740991.0  /* 2^53 - 1: the highest session and seq */
#define DS_CMD_PER_DEV 24              /* command states of one device (13.4 "commands") */
#define DS_CMD_NAME 64                 /* a command name: 1 to 63 bytes */

/* The fields a report sets besides available and power: each bit says the field is not null */
enum {
    DS_F_INPUT = 1, DS_F_VOLUME = 2, DS_F_MUTED = 4, DS_F_PLAYING = 8, DS_F_APP = 16, DS_F_LEVEL = 32,
    DS_F_TITLE = 64, DS_F_ARTIST = 128, DS_F_ALBUM = 256, DS_F_ELAPSED = 512, DS_F_DURATION = 1024,
    DS_F_COLOR_TEMP = 2048, DS_F_HUE = 4096, DS_F_MODE = 8192, DS_F_FAN_MODE = 16384, DS_F_TEMPERATURE = 32768
};
/* What changed an entry since its last event: the Hub or another source, or only its plugin's own report */
enum { DS_DIRTY = 1, DS_DIRTY_OWN = 2 };
enum { DS_PLAY_PLAYING = 1, DS_PLAY_PAUSED, DS_PLAY_IDLE };

typedef struct {
    char title[DS_MEDIA_TEXT_MAX + 1];
    char artist[DS_MEDIA_TEXT_MAX + 1];
    char album[DS_MEDIA_TEXT_MAX + 1];
} ds_media_t;

/* The state of one command of a device (13.4 "commands"): a device that is a group of things
 * switched one command each, such as the lights of a room behind one Home Assistant device. The
 * remotes show it on the buttons that send that command (rf_cmdstate.h). */
typedef struct {
    char name[DS_CMD_NAME];      /* zero-filled past the name: the states compare with memcmp */
    signed char power;           /* DS_P_* */
    signed char level;           /* 0..100 percent, -1: none */
} ds_cmd_t;

typedef struct {
    int n;                       /* 1 to DS_CMD_PER_DEV */
    ds_cmd_t c[DS_CMD_PER_DEV];
} ds_cmds_t;

typedef struct {
    unsigned set;                /* DS_F_*; a field whose bit is clear is null and its value zero */
    char input[DS_INPUT_MAX + 1];
    char app[DS_APP_MAX + 1];
    double volume, level;
    double color_temp, hue;      /* a light's white (0 warmest, 1 coldest) and colour (0 to 1 for 0 to 360 degrees) */
    char mode[DS_MODE_MAX + 1], fan_mode[DS_MODE_MAX + 1]; /* a thermostat's, as options of its selects */
    double temperature;          /* and its room's, in the unit of its level's range */
    int muted;
    int playing;                 /* DS_PLAY_* */
    int elapsed, duration;
} ds_fields_t;

typedef struct {
    char id[DS_ID_LEN];
    int source;               /* STATE_SRC_* (never assumed in the table) */
    unsigned gen;             /* new for each setup of this entry: stale probe results are dropped */
    int available;
    int power;                /* DS_P_* */
    long long since_ms;       /* monotonic time of the last change of available, power or input */
    long long since_wall;     /* since in Hub clock seconds as last given; 0: not yet (13.5) */
    long long value_ms;       /* monotonic time the source last gave a value; 0: never (age null) */
    long long last_emit_ms;   /* last device_state event with this entry; 0: never */
    int dirty;                /* changed since that event: DS_DIRTY, DS_DIRTY_OWN, or both */
    /* bt_link */
    char bdaddr[18];
    int bt_hold;              /* the host closed its link: off at bt_end_ms + hold if still down */
    long long bt_end_ms;
    /* probe */
    state_probe_t probe;
    uint32_t addr;            /* network order, the last address the target resolved to */
    int addr_ok;
    long long resolve_due_ms; /* next lookup; 0: at the next round */
    int fails;                /* probes failed in a row */
    long long round_ms;       /* monotonic start of the last round that gave a result */
    long long read_ms;        /* start of the first round power was read from: the last one for on, the
                               * one before it for off (two failures) */
    int no_start;             /* rounds in a row whose probe could not be started on the Hub */
    int resolve_logged;       /* a failed lookup was logged for this gen */
    /* ha and plugin: input and the display fields of the last accepted report (13.4) */
    char plugin[64];          /* plugin id when source == STATE_SRC_PLUGIN */
    ds_fields_t rep;
    ds_media_t *media;        /* allocated only when title, artist or album is non-null */
    ds_cmds_t *cmds;          /* allocated only when the last report gave command states */
    long long elapsed_ms;     /* monotonic time rep.elapsed was reported; 0: unset */
    long long elapsed_wall_ms;/* elapsed_ms in Hub wall clock ms as last given; 0: unset */
    state_rule_t rule;        /* the Hub's last commands to the device: which state the machine may use */
} ds_entry_t;

/* What the Hub keeps of a reporter (13.4): "ha" plus one record per reporting plugin (roadmap 1.5).
 * RAM only. */
#define DS_MAX_PLUGIN_REPORTERS 32
typedef struct {
    int known;                /* a session is stored (forgotten after 90 s without a report) */
    long long session, seq;   /* of the last accepted report: 64-bit, never a 32-bit long */
    int accepted;             /* a report was accepted since the Hub started */
    long long last_ms;        /* monotonic time of that report: the 429 gap and the 90 s */
} ds_reporter_t;

typedef struct {
    char id[64];
    ds_reporter_t rep;
} ds_plugin_rep_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static ds_entry_t g_ent[DS_MAX];
static int g_n;
static unsigned g_gen;
#define DS_REMOVED_MAX (2 * DS_MAX)
static char g_removed[DS_REMOVED_MAX][DS_ID_LEN]; /* left the list since the last event */
static int g_n_removed;
/* Changes of devices.json counted, and the count the table was last built from (the count starts
 * one ahead: the table is not built yet). The table is behind while the two differ: the tick, a
 * report and every reader rebuild it first (follow_config()). Several threads may rebuild at once
 * (the tick, a report or a read on an HTTP worker): one that took its snapshot before a later
 * change must not overwrite a table built from that change, or the table stays one save behind
 * until the next save. */
static unsigned g_config_count = 1;        /* __atomic */
static unsigned g_built_count;             /* under g_lock */
static long long g_bt_hold_ms = DS_BT_HOLD_MS;
/* The links last fed by hub_btstack's link events (bt_ack.c), while they drive bt_link: a rebuild
 * of the table applies them again to new or changed entries (the status file was read again every
 * pass; the events come only on a change), and the status file is not fed meanwhile. */
static bt_ack_link_t g_ev_links[BT_ACK_LINKS_MAX];
static int g_ev_n;
static int g_ev_on;
static void ds_bt_links_locked(const bt_ack_link_t *links, int n, int alive, long long now);
/* The hosts that were up when hub_btstack last said (device_state_link()); -1 it is not running */
static char g_up_links[BT_ACK_LINKS_MAX][18];
static int g_up_n = -1;
static ds_reporter_t g_rep_ha;
static ds_plugin_rep_t g_rep_plugins[DS_MAX_PLUGIN_REPORTERS];
static long long g_report_gap_ms = DS_REPORT_GAP_MS;
static long long g_report_stale_ms = DS_REPORT_STALE_MS;

/* Devices whose source runs as assumed, with the reason last logged: a rebuild logs only what
 * is new, not the same line at every save. Grows with the device list: a fixed size would forget
 * the devices past it and log them again at every rebuild. */
typedef struct {
    char id[DS_ID_LEN];
    char why[160];
} ds_fallback_t;
static ds_fallback_t *g_fallback;
static int g_n_fallback, g_cap_fallback;
/* The command state file for hub_rf (DEVICE_STATE_CMD_FILE): due after a change of any entry's
 * command states, a rebuild of the table, and once at start */
static int g_cmd_dirty = 1;
static const char *g_cmd_file = DEVICE_STATE_CMD_FILE;
/* Log lines made under the lock, printed after it */
static char g_logbuf[2048];
static size_t g_loglen;

static long long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The Hub clock in milliseconds (64-bit: no cut at 2038 with a 32-bit long) */
static long long wall_now_ms(void) {
#ifdef TEST_HARNESS
    /* the harness runs on a host whose clock is set; this file simulates a Hub before SNTP, as
     * hub_info_boot_time() takes it */
    const char *unset = getenv("HARMONY_TEST_CLOCK_UNSET_FILE");
    if (unset && unset[0] && access(unset, F_OK) == 0) return 0;
#endif
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void log_later(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void log_later(const char *fmt, ...) {
    if (g_loglen >= sizeof(g_logbuf) - 2) return;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(g_logbuf + g_loglen, sizeof(g_logbuf) - g_loglen - 1, fmt, ap);
    va_end(ap);
    if (w < 0) return;
    g_loglen += (size_t)w < sizeof(g_logbuf) - g_loglen - 1 ? (size_t)w : sizeof(g_logbuf) - g_loglen - 2;
    g_logbuf[g_loglen++] = '\n';
    g_logbuf[g_loglen] = '\0';
}

/* Prints and clears the lines made under the lock (call without it) */
static void flush_logs(void) {
    char out[sizeof(g_logbuf)];
    pthread_mutex_lock(&g_lock);
    memcpy(out, g_logbuf, g_loglen + 1);
    g_loglen = 0;
    g_logbuf[0] = '\0';
    pthread_mutex_unlock(&g_lock);
    for (char *line = out, *nl; *line; line = nl + 1) {
        nl = strchr(line, '\n');
        if (!nl) break;
        *nl = '\0';
        HUB_LOG_WARN("Device state: %s", line);
    }
}

static const char *power_name(int p) {
    return p == DS_P_ON ? "on" : p == DS_P_OFF ? "off" : "unknown";
}

/* What the source says now, for the rule on old states (state_rule.h). A link that is down is down,
 * also while the entry still says on (bt_hold) */
static sr_state_t ds_state_of(const ds_entry_t *e) {
    sr_state_t s = {.power = e->power == DS_P_ON && !e->bt_hold ? 1 : e->power == DS_P_OFF ? 0 : -1,
                    .input = e->available && (e->rep.set & DS_F_INPUT) ? sr_input_key(e->rep.input) : 0,
                    .read_ms = e->source == STATE_SRC_PROBE ? e->read_ms : e->value_ms,
                    .link = e->source == STATE_SRC_BT_LINK};
    return s;
}

/* The source gave the entry a value, the same one again counts too */
static void ds_seen(ds_entry_t *e) {
    sr_state_t s = ds_state_of(e);
    sr_seen(&e->rule, &s);
}

static void (*g_changed_fn)(void);

/* A round of new values is in the table (g_lock held) */
static void ds_changed(void) {
    void (*fn)(void) = __atomic_load_n(&g_changed_fn, __ATOMIC_ACQUIRE);
    if (fn) fn();
}

/* A new value from the source: marks the entry for the next event when it differs */
static void ds_set(ds_entry_t *e, int available, int power, long long now) {
    if (!available) power = DS_P_UNKNOWN; /* never invent state: not seen is unknown */
    if (e->available == available && e->power == power) return;
    e->available = available;
    e->power = power;
    e->since_ms = now;
    e->since_wall = 0;
    e->dirty = DS_DIRTY;
}

static ds_entry_t *find_entry(const char *id) {
    for (int i = 0; i < g_n; i++) {
        if (strcmp(g_ent[i].id, id) == 0) return &g_ent[i];
    }
    return NULL;
}

static ds_entry_t *find_gen(unsigned gen) {
    for (int i = 0; i < g_n; i++) {
        if (g_ent[i].gen == gen) return &g_ent[i];
    }
    return NULL;
}

static void device_id(const cJSON *dev, char *out, size_t cap) {
    const cJSON *jid = cJSON_GetObjectItemCaseSensitive(dev, "id");
    out[0] = '\0';
    if (cJSON_IsString(jid) && jid->valuestring) snprintf(out, cap, "%s", jid->valuestring);
    else if (cJSON_IsNumber(jid)) snprintf(out, cap, "%ld", (long)jid->valuedouble);
}

/* Logs a device that runs as assumed, once per reason; forget: the devices not in this rebuild */
static void note_fallback(const char *id, const char *why, char seen[][DS_ID_LEN], int *n_seen, int cap_seen) {
    if (*n_seen < cap_seen) snprintf(seen[(*n_seen)++], DS_ID_LEN, "%s", id);
    for (int i = 0; i < g_n_fallback; i++) {
        if (strcmp(g_fallback[i].id, id) == 0) {
            if (strncmp(g_fallback[i].why, why, sizeof(g_fallback[i].why) - 1) == 0) return;
            snprintf(g_fallback[i].why, sizeof(g_fallback[i].why), "%s", why);
            log_later("device %s runs as assumed: %s", id, why);
            return;
        }
    }
    if (g_n_fallback == g_cap_fallback) {
        int cap = g_cap_fallback ? 2 * g_cap_fallback : 16;
        ds_fallback_t *grown = (ds_fallback_t *)realloc(g_fallback, (size_t)cap * sizeof(*grown));
        if (grown) {
            g_fallback = grown;
            g_cap_fallback = cap;
        }
    }
    if (g_n_fallback < g_cap_fallback) { /* out of memory: logged again at the next rebuild */
        snprintf(g_fallback[g_n_fallback].id, sizeof(g_fallback[0].id), "%s", id);
        snprintf(g_fallback[g_n_fallback].why, sizeof(g_fallback[0].why), "%s", why);
        g_n_fallback++;
    }
    log_later("device %s runs as assumed: %s", id, why);
}

/* A reported input after the device's list changed (13.4): looked up again in a device that has a
 * list, given out as the list now spells it; a name the list no longer has becomes null. A device
 * without a list keeps what was reported. Marks the entry for the next event when it changes; only
 * a name gone is a change of value that moves since (a respelling, equal without case, is not). */
static void ds_input_follow_list(ds_entry_t *e, const cJSON *dev, long long now) {
    if (!(e->rep.set & DS_F_INPUT) || !device_inputs_present(dev)) return;
    const char *name = device_inputs_find(dev, e->rep.input);
    if (name && strcmp(name, e->rep.input) == 0) return;
    if (name) {
        snprintf(e->rep.input, sizeof(e->rep.input), "%s", name);
    } else {
        e->rep.set &= ~(unsigned)DS_F_INPUT;
        e->rep.input[0] = '\0';
        e->since_ms = now;
        e->since_wall = 0;
    }
    e->dirty = DS_DIRTY;
}

/* Rebuilds the table from the device list (13.1). An entry whose source, Bluetooth address or
 * probe target is the same keeps its state; any other change of them starts it again as
 * unknown; a device that left the list is queued for its removed form. */
static void ds_reload_locked(const cJSON *root, long long now) {
    ds_entry_t *next = (ds_entry_t *)calloc(DS_MAX, sizeof(ds_entry_t));
    if (!next) return; /* out of memory: keep the old table, the next change tries again */
    g_cmd_dirty = 1; /* a device that left the list, or changed its source, takes its commands along */
    int n = 0, probes = 0, plain_sources = 0;
    int n_seen = 0;
    const cJSON *dev = NULL;
    const cJSON *list = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    /* every id met in this pass, assumed devices included: the sender takes the first device of
     * an id, so a later device with the same id gets no entry even when the first one has none */
    int n_list = cJSON_IsArray(list) ? cJSON_GetArraySize(list) : 0;
    char (*ids)[DS_ID_LEN] = n_list > 0 ? calloc((size_t)n_list, sizeof(*ids)) : NULL;
    /* the devices that run as assumed in this pass, as many as the list can hold */
    char (*seen)[DS_ID_LEN] = n_list > 0 ? calloc((size_t)n_list, sizeof(*seen)) : NULL;
    if (n_list > 0 && (!ids || !seen)) {
        free(ids);
        free(seen);
        free(next);
        return; /* out of memory: keep the old table, the next change tries again */
    }
    int n_ids = 0;
    cJSON_ArrayForEach(dev, list) {
        char id[DS_ID_LEN];
        device_id(dev, id, sizeof(id));
        if (!id[0]) continue;
        int dup = 0;
        for (int i = 0; i < n_ids && !dup; i++) dup = strcmp(ids[i], id) == 0;
        if (dup) continue;
        if (n_ids < n_list) snprintf(ids[n_ids++], sizeof(ids[0]), "%s", id);
        state_probe_t target;
        char why[160];
        int src = device_state_source(dev, &target, why, sizeof(why));
        int is_ha = device_is_home_assistant(dev);
        if (src == STATE_SRC_PROBE && ++probes > DEVICE_STATE_MAX_PROBES) {
            src = STATE_SRC_ASSUMED;
            snprintf(why, sizeof(why), "at most %d devices can have a probe: this one is past the %dth",
                     DEVICE_STATE_MAX_PROBES, DEVICE_STATE_MAX_PROBES);
        }
        if (src != STATE_SRC_ASSUMED && !is_ha && ++plain_sources > DS_PLAIN_MAX) {
            src = STATE_SRC_ASSUMED;
            snprintf(why, sizeof(why), "at most %d non-Home Assistant devices can have a state source", DS_PLAIN_MAX);
        }
        if (src != STATE_SRC_ASSUMED && n >= DS_MAX) {
            src = STATE_SRC_ASSUMED;
            snprintf(why, sizeof(why), "more than %d devices have a state source", DS_MAX);
        }
        if (src == STATE_SRC_ASSUMED) {
            if (why[0]) note_fallback(id, why, seen, &n_seen, n_list);
            continue;
        }
        ds_entry_t *e = &next[n++];
        snprintf(e->id, sizeof(e->id), "%s", id);
        e->source = src;
        if (src == STATE_SRC_BT_LINK) {
            const cJSON *ja = cJSON_GetObjectItemCaseSensitive(dev, "bdaddr");
            if (!cJSON_IsString(ja) || !ja->valuestring || !ja->valuestring[0])
                ja = cJSON_GetObjectItemCaseSensitive(dev, "btHost");
            snprintf(e->bdaddr, sizeof(e->bdaddr), "%s", cJSON_GetStringValue(ja) ? cJSON_GetStringValue(ja) : "");
        } else if (src == STATE_SRC_PROBE) {
            e->probe = target;
        } else if (src == STATE_SRC_PLUGIN) {
            const char *pl = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(dev, "plugin"));
            snprintf(e->plugin, sizeof(e->plugin), "%s", pl ? pl : "");
        }
        ds_entry_t *old = find_entry(id);
        int same = old && old->source == src && strcasecmp(old->bdaddr, e->bdaddr) == 0 &&
                   (src != STATE_SRC_PLUGIN || strcmp(old->plugin, e->plugin) == 0) &&
                   (src != STATE_SRC_PROBE || (old->probe.http == target.http && old->probe.port == target.port &&
                    strcmp(old->probe.host, target.host) == 0 && strcmp(old->probe.path, target.path) == 0));
        if (same) {
            *e = *old;  /* its state, its probe address and counters, its event timing */
            old->media = NULL; /* ownership moved to next[] */
            old->cmds = NULL;
            e->probe = target;
            ds_input_follow_list(e, dev, now);
            continue;
        }
        /* new, or its source or target changed: its state is dropped (13.1) */
        e->gen = ++g_gen;
        e->available = 0;
        e->power = DS_P_UNKNOWN;
        e->since_ms = now;
        e->dirty = DS_DIRTY;
        if (old) {
            e->last_emit_ms = old->last_emit_ms; /* still at most one event a second */
            e->rule = old->rule;                 /* the commands went to the same device */
        }
    }
    /* a device that leaves the list is sent once in the removed form (13.5) */
    for (int i = 0; i < g_n; i++) {
        int kept = 0;
        for (int j = 0; j < n && !kept; j++) kept = strcmp(next[j].id, g_ent[i].id) == 0;
        if (!kept && g_n_removed < DS_REMOVED_MAX) snprintf(g_removed[g_n_removed++], DS_ID_LEN, "%.63s", g_ent[i].id);
        free(g_ent[i].media); /* non-NULL only for removed or reset entries */
        g_ent[i].media = NULL;
        free(g_ent[i].cmds);
        g_ent[i].cmds = NULL;
    }
    memcpy(g_ent, next, sizeof(ds_entry_t) * DS_MAX);
    g_n = n;
    free(next);
    free(ids);
    /* a device no longer falling back (fixed, deleted) is logged again if it falls back later */
    for (int i = 0; i < g_n_fallback; ) {
        int still = 0;
        for (int j = 0; j < n_seen && !still; j++) still = strcmp(seen[j], g_fallback[i].id) == 0;
        if (still) {
            i++;
        } else {
            g_fallback[i] = g_fallback[--g_n_fallback];
        }
    }
    free(seen);
    /* new entries, and entries whose address or source changed, start unknown: give them the
     * links hub_btstack last reported (a device saved for a host that is up is on at once) */
    if (g_ev_on) ds_bt_links_locked(g_ev_links, g_ev_n, 1, now);
    ds_changed();
}

/* One bt_link entry, from the links there are */
static void ds_bt_entry(ds_entry_t *e, const bt_ack_link_t *links, int n, long long now) {
    const bt_ack_link_t *host = NULL;
    for (int k = 0; k < n && !host; k++) {
        if (strcasecmp(links[k].addr, e->bdaddr) == 0) host = &links[k];
    }
    if (!host) {
        /* hub_btstack is not running, or does not know the host: no link, no attempt */
        e->bt_hold = 0;
        ds_set(e, 0, DS_P_UNKNOWN, now);
        return;
    }
    long long link_ms = host->ms > 0 ? host->ms : 0;
    if (link_ms > now) link_ms = now;
    if (host->connected) {
        e->bt_hold = 0;
        e->value_ms = link_ms ? link_ms : now;
        ds_set(e, 1, DS_P_ON, now);
    } else if (host->end == BT_ACK_END_HOST) {
        /* closed by the host: off once it stayed down 10 s (a quick drop and reopen stays on) */
        e->value_ms = link_ms ? link_ms : now;
        if (link_ms && link_ms + g_bt_hold_ms <= now) {
            e->bt_hold = 0;
            ds_set(e, 1, DS_P_OFF, now);
        } else if (link_ms) {
            if (!e->bt_hold || e->bt_end_ms != link_ms) {
                e->bt_hold = 1;
                e->bt_end_ms = link_ms;
            }
        } else if (!e->bt_hold) {
            /* no time of the close: the hold starts at the first feed that sees it, and a
             * later feed of the same close keeps it running (else it would never end) */
            e->bt_hold = 1;
            e->bt_end_ms = now;
        }
    } else if (host->end == BT_ACK_END_TIMEOUT) {
        /* the Hub tried and nobody answered */
        e->bt_hold = 0;
        e->value_ms = link_ms ? link_ms : now;
        ds_set(e, 1, DS_P_OFF, now);
    } else if (host->end == BT_ACK_END_FAILED) {
        /* refused or another failure: says nothing about power; a running hold goes on */
    } else {
        /* closed by the Hub itself (a power-off step), or nothing since hub_btstack started */
        e->bt_hold = 0;
        if (host->end != BT_ACK_END_NONE) e->value_ms = link_ms ? link_ms : now;
        ds_set(e, 0, DS_P_UNKNOWN, now);
    }
}

/* Every host's link (13.2), from hub_btstack's link events (bt_ack.c) or its status file.
 * alive: its process runs. Applied whole each time: a value that did not change marks nothing. */
static void ds_bt_links_locked(const bt_ack_link_t *links, int n, int alive, long long now) {
    g_up_n = alive ? 0 : -1;
    for (int k = 0; alive && k < n && k < BT_ACK_LINKS_MAX; k++)
        if (links[k].connected) snprintf(g_up_links[g_up_n++], sizeof(g_up_links[0]), "%.17s", links[k].addr);
    for (int i = 0; i < g_n; i++) {
        ds_entry_t *e = &g_ent[i];
        if (e->source != STATE_SRC_BT_LINK) continue;
        ds_bt_entry(e, links, alive ? n : 0, now);
        ds_seen(e);
    }
    ds_changed();
}

/* hub_btstack's status file (13.2): its hosts as links */
static void ds_bt_locked(const cJSON *bt, int alive, long long now) {
    bt_ack_link_t links[BT_ACK_LINKS_MAX];
    int n = 0;
    const cJSON *h = NULL;
    const cJSON *hosts = alive ? cJSON_GetObjectItemCaseSensitive(bt, "hosts") : NULL;
    cJSON_ArrayForEach(h, hosts) {
        if (n >= BT_ACK_LINKS_MAX) break;
        const char *a = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(h, "addr"));
        if (!a) continue;
        bt_ack_link_t *l = &links[n++];
        snprintf(l->addr, sizeof(l->addr), "%.17s", a);
        l->connected = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(h, "connected"));
        const cJSON *jms = cJSON_GetObjectItemCaseSensitive(h, "link_ms");
        l->ms = cJSON_IsNumber(jms) && jms->valuedouble > 0 ? (long long)jms->valuedouble : 0;
        const char *end = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(h, "link_end"));
        l->end = !end ? BT_ACK_END_NONE : strcmp(end, "host") == 0 ? BT_ACK_END_HOST :
                 strcmp(end, "hub") == 0 ? BT_ACK_END_HUB : strcmp(end, "timeout") == 0 ? BT_ACK_END_TIMEOUT :
                 strcmp(end, "failed") == 0 ? BT_ACK_END_FAILED : BT_ACK_END_NONE;
    }
    ds_bt_links_locked(links, n, alive, now);
}

/* ---- reports (13.4) ---- */

#define DS_F_MEDIA_TEXT (DS_F_TITLE | DS_F_ARTIST | DS_F_ALBUM)

static ds_media_t *ds_media_alloc(void) {
    return (ds_media_t *)calloc(1, sizeof(ds_media_t));
}

static void ds_entry_set_media(ds_entry_t *e, const ds_media_t *m, unsigned mask) {
    if (!(mask & DS_F_MEDIA_TEXT) || !m) {
        free(e->media);
        e->media = NULL;
        e->rep.set &= ~DS_F_MEDIA_TEXT;
        return;
    }
    if (!e->media) {
        e->media = ds_media_alloc();
        if (!e->media) {
            e->rep.set &= ~DS_F_MEDIA_TEXT;
            return;
        }
    }
    if (mask & DS_F_TITLE) memcpy(e->media->title, m->title, sizeof(e->media->title));
    else e->media->title[0] = '\0';
    if (mask & DS_F_ARTIST) memcpy(e->media->artist, m->artist, sizeof(e->media->artist));
    else e->media->artist[0] = '\0';
    if (mask & DS_F_ALBUM) memcpy(e->media->album, m->album, sizeof(e->media->album));
    else e->media->album[0] = '\0';
}

static int media_str_equal(unsigned aset, const char *a, unsigned bset, const char *b, unsigned bit) {
    if ((aset & bit) != (bset & bit)) return 0;
    if (!(aset & bit)) return 1;
    return strcmp(a ? a : "", b ? b : "") == 0;
}

static int fields_equal_no_elapsed(const ds_entry_t *e, const ds_fields_t *b, const ds_media_t *bm) {
    const ds_fields_t *a = &e->rep;
    if ((a->set & ~DS_F_ELAPSED) != (b->set & ~DS_F_ELAPSED)) return 0;
    if ((a->set & DS_F_INPUT) && strcmp(a->input, b->input) != 0) return 0;
    if ((a->set & DS_F_APP) && strcmp(a->app, b->app) != 0) return 0;
    if ((a->set & DS_F_VOLUME) && a->volume != b->volume) return 0;
    if ((a->set & DS_F_LEVEL) && a->level != b->level) return 0;
    if ((a->set & DS_F_COLOR_TEMP) && a->color_temp != b->color_temp) return 0;
    if ((a->set & DS_F_HUE) && a->hue != b->hue) return 0;
    if ((a->set & DS_F_MODE) && strcmp(a->mode, b->mode) != 0) return 0;
    if ((a->set & DS_F_FAN_MODE) && strcmp(a->fan_mode, b->fan_mode) != 0) return 0;
    if ((a->set & DS_F_TEMPERATURE) && a->temperature != b->temperature) return 0;
    if ((a->set & DS_F_MUTED) && a->muted != b->muted) return 0;
    if ((a->set & DS_F_PLAYING) && a->playing != b->playing) return 0;
    if ((a->set & DS_F_DURATION) && a->duration != b->duration) return 0;
    const ds_media_t *am = e->media;
    if (!media_str_equal(a->set, am ? am->title : NULL, b->set, bm ? bm->title : NULL, DS_F_TITLE)) return 0;
    if (!media_str_equal(a->set, am ? am->artist : NULL, b->set, bm ? bm->artist : NULL, DS_F_ARTIST)) return 0;
    if (!media_str_equal(a->set, am ? am->album : NULL, b->set, bm ? bm->album : NULL, DS_F_ALBUM)) return 0;
    return 1;
}

static int cmds_equal(const ds_cmds_t *a, const ds_cmds_t *b) {
    if (!a || !b) return a == b;
    return a->n == b->n && memcmp(a->c, b->c, (size_t)a->n * sizeof(ds_cmd_t)) == 0;
}

/* The command states of the last report (NULL: none), taken over by the entry. Like a display
 * field, a change marks the entry for the next event; it also makes hub_rf's file due. */
static void ds_set_commands(ds_entry_t *e, ds_cmds_t *cmds) {
    if (!cmds_equal(e->cmds, cmds)) {
        e->dirty = DS_DIRTY;
        g_cmd_dirty = 1;
    }
    free(e->cmds);
    e->cmds = cmds;
}

/* A reported value (NULL fields: all null). available false stores power unknown (rule 2, in
 * ds_set). A change of input moves since like available and power; a display field only marks
 * the entry for the next event (13.5). Smooth elapsed progression updates elapsed and elapsedAt
 * without emitting an event; jumps > 2 s from the extrapolated position emit one. */
static void ds_set_reported(ds_entry_t *e, int available, int power, const ds_fields_t *f,
                            const ds_media_t *m, long long now) {
    static const ds_fields_t none;
    if (!f) { f = &none; m = NULL; }
    int in_old = (e->rep.set & DS_F_INPUT) != 0, in_new = (f->set & DS_F_INPUT) != 0;
    int input_changed = in_old != in_new || (in_new && strcmp(e->rep.input, f->input) != 0);
    int other_changed = !fields_equal_no_elapsed(e, f, m);
    int had_el = (e->rep.set & DS_F_ELAPSED) != 0;
    int has_el = (f->set & DS_F_ELAPSED) != 0;
    ds_set(e, available, power, now);
    if (input_changed) {
        e->since_ms = now;
        e->since_wall = 0;
        e->dirty = DS_DIRTY;
    }
    if (other_changed) e->dirty = DS_DIRTY;
    if (!has_el) {
        e->elapsed_ms = 0;
        e->elapsed_wall_ms = 0;
        if (had_el) e->dirty = DS_DIRTY;
    } else if (!had_el) {
        e->elapsed_ms = now;
        e->elapsed_wall_ms = 0;
        e->dirty = DS_DIRTY;
    } else if (other_changed) {
        e->elapsed_ms = now;
        e->elapsed_wall_ms = 0;
    } else {
        double expected = ((f->set & DS_F_PLAYING) && f->playing == DS_PLAY_PLAYING)
            ? ((double)e->rep.elapsed + (double)(now > e->elapsed_ms ? now - e->elapsed_ms : 0) / 1000.0)
            : (double)e->rep.elapsed;
        double diff = (double)f->elapsed - expected;
        if (diff < 0) diff = -diff;
        if (diff > 2.0) e->dirty = DS_DIRTY;
        e->elapsed_ms = now;
        e->elapsed_wall_ms = 0;
    }
    e->rep = *f;
    ds_entry_set_media(e, m, f->set);
}

/* A device its reporter left out, or whose reporter went silent: unknown, every field null and no
 * command states */
static void ds_set_unknown(ds_entry_t *e, long long now) {
    ds_set_reported(e, 0, DS_P_UNKNOWN, NULL, NULL, now);
    ds_set_commands(e, NULL);
}

static ds_reporter_t *find_or_alloc_plugin_rep_locked(const char *id, int alloc) {
    if (!id || !id[0]) return NULL;
    int free_idx = -1;
    for (int i = 0; i < DS_MAX_PLUGIN_REPORTERS; i++) {
        if (strcmp(g_rep_plugins[i].id, id) == 0) return &g_rep_plugins[i].rep;
        if (free_idx < 0 && (!g_rep_plugins[i].id[0] || (!g_rep_plugins[i].rep.known && !g_rep_plugins[i].rep.accepted))) {
            free_idx = i;
        }
    }
    if (!alloc || free_idx < 0) return NULL;
    memset(&g_rep_plugins[free_idx], 0, sizeof(g_rep_plugins[free_idx]));
    snprintf(g_rep_plugins[free_idx].id, sizeof(g_rep_plugins[free_idx].id), "%s", id);
    return &g_rep_plugins[free_idx].rep;
}

/* Rule 3: nothing accepted from the reporter for 90 s on the Hub's monotonic clock: every device
 * of it goes to unknown and its session is forgotten (a lower session is taken again) */
static void ds_report_expire_locked(long long now) {
    if (g_rep_ha.known && now - g_rep_ha.last_ms >= g_report_stale_ms) {
        g_rep_ha.known = 0;
        for (int i = 0; i < g_n; i++) {
            if (g_ent[i].source == STATE_SRC_HA) ds_set_unknown(&g_ent[i], now);
        }
        log_later("reporter ha sent nothing for %lld s: its devices are unknown, its session is forgotten",
                  g_report_stale_ms / 1000);
    }
    for (int p = 0; p < DS_MAX_PLUGIN_REPORTERS; p++) {
        ds_reporter_t *pr = &g_rep_plugins[p].rep;
        if (!g_rep_plugins[p].id[0] || !pr->known || now - pr->last_ms < g_report_stale_ms) continue;
        pr->known = 0;
        for (int i = 0; i < g_n; i++) {
            if (g_ent[i].source == STATE_SRC_PLUGIN && strcmp(g_ent[i].plugin, g_rep_plugins[p].id) == 0) {
                ds_set_unknown(&g_ent[i], now);
            }
        }
        log_later("reporter %s sent nothing for %lld s: its devices are unknown, its session is forgotten",
                  g_rep_plugins[p].id, g_report_stale_ms / 1000);
    }
}

/* One entry of a report as read: the device and its values, or the reason it is rejected */
typedef struct {
    char device[DS_ID_LEN];
    const char *error;        /* a value out of range or a device that does not exist; NULL: none */
    const char *input_dropped; /* input not one of the device's names (13.4): the entry is applied
                                * with input null and named in inputs_dropped; only when the state
                                * source takes the entry, so a rejection says the more basic reason */
    int available, power;
    ds_fields_t f;
    ds_media_t *media;
    ds_cmds_t *cmds;
    const char *cmd_dropped;  /* a name of "commands" was left out: the first reason; NULL: none */
    cJSON *cmd_dropped_names; /* the names, those that are text; NULL: none */
} ds_rep_entry_t;

typedef struct {
    char reporter[64];
    long long session, seq;
    int n;
    ds_rep_entry_t ent[DS_MAX];
} ds_report_t;

static void ds_report_free(ds_report_t *r) {
    if (!r) return;
    for (int i = 0; i < r->n; i++) {
        free(r->ent[i].media);
        free(r->ent[i].cmds);
        cJSON_Delete(r->ent[i].cmd_dropped_names);
    }
    free(r);
}

/* An integer from 0 to 2^53 - 1 (13.4). cJSON keeps numbers as doubles, which hold every integer
 * of that range exactly; it is turned into 64 bits only once known to be in range (valueint
 * and a 32-bit long would cut it on the Hub). */
static int json_u53(const cJSON *j, long long *out) {
    if (!cJSON_IsNumber(j)) return 0;
    double v = j->valuedouble;
    if (!(v >= 0.0 && v <= DS_U53_MAX)) return 0; /* also NaN */
    long long n = (long long)v;
    if ((double)n != v) return 0;                 /* not a whole number */
    *out = n;
    return 1;
}

/* A display number: null or left out (0), from 0 to 1 (1), anything else (-1) */
static int json_unit(const cJSON *j, double *out) {
    if (!j || cJSON_IsNull(j)) return 0;
    if (!cJSON_IsNumber(j) || !(j->valuedouble >= 0.0 && j->valuedouble <= 1.0)) return -1;
    *out = j->valuedouble + 0.0; /* -0 is stored as 0 */
    return 1;
}

/* A non-negative integer in seconds (0 to INT32_MAX, printed as plain digits by cJSON):
 * null or left out (0), valid (1), anything else (-1). */
static int json_seconds(const cJSON *j, int *out) {
    if (!j || cJSON_IsNull(j)) return 0;
    if (!cJSON_IsNumber(j)) return -1;
    double v = j->valuedouble;
    if (!(v >= 0.0 && v <= DS_MEDIA_TIME_MAX)) return -1; /* also NaN */
    int n = (int)v;
    if ((double)n != v) return -1;
    *out = n; /* -0.0 becomes 0 */
    return 1;
}

/* A bounded UTF-8 text display field: null or left out (0), stored (1), invalid (-1, *err set). */
static int parse_text_field(const cJSON *j, char *out, size_t max,
                            const char *err_len, const char *err_utf8, const char **err) {
    if (!j || cJSON_IsNull(j)) return 0;
    size_t l = cJSON_IsString(j) && j->valuestring ? strlen(j->valuestring) : max + 1;
    if (l > max) {
        *err = err_len;
        return -1;
    }
    if (!utf8_text_ok(j->valuestring)) {
        *err = err_utf8;
        return -1;
    }
    memcpy(out, j->valuestring, l + 1);
    return 1;
}

/* The "commands" of a report entry (13.4): an object of command names, each "on", "off" or
 * "unknown", or {"power": ..., "level": 0..1 or null}. Optional, at most DS_CMD_PER_DEV. They never
 * reject the entry: a name that cannot be kept is left out and re->cmd_dropped says why (the
 * first reason; the names go to the answer's commands_dropped). The names are checked as text
 * only, not against the device's commands: a name nothing sends shows nowhere. */
static void drop_command(ds_rep_entry_t *re, const char *name, const char *why) {
    if (!re->cmd_dropped) re->cmd_dropped = why;
    if (!name || !utf8_text_ok(name)) return; /* counted by the reason alone */
    if (!re->cmd_dropped_names) re->cmd_dropped_names = cJSON_CreateArray();
    if (cJSON_GetArraySize(re->cmd_dropped_names) >= DS_CMD_PER_DEV) return;
    char cut[DS_CMD_NAME];
    size_t len = strlen(name);
    if (len >= sizeof(cut)) {
        len = sizeof(cut) - 1;
        while (len > 0 && ((unsigned char)name[len] & 0xC0) == 0x80) len--; /* whole characters */
    }
    memcpy(cut, name, len);
    cut[len] = '\0';
    cJSON *s = cJSON_CreateString(cut);
    if (s) cJSON_AddItemToArray(re->cmd_dropped_names, s);
}

/* One value of "commands"; NULL, or why it cannot be kept */
static const char *parse_command_state(const cJSON *c, int *power, int *level) {
    const cJSON *jp = c;
    *level = -1;
    if (cJSON_IsObject(c)) {
        jp = cJSON_GetObjectItemCaseSensitive(c, "power");
        double lv = 0;
        int lr = json_unit(cJSON_GetObjectItemCaseSensitive(c, "level"), &lv);
        if (lr < 0) return "a command's level must be from 0 to 1, or null";
        if (lr > 0) *level = (int)(lv * 100.0 + 0.5);
    }
    const char *p = cJSON_GetStringValue(jp);
    if (p && strcmp(p, "on") == 0) *power = DS_P_ON;
    else if (p && strcmp(p, "off") == 0) *power = DS_P_OFF;
    else if (p && strcmp(p, "unknown") == 0) *power = DS_P_UNKNOWN;
    else return "a command's power must be on, off or unknown";
    if (*power == DS_P_UNKNOWN) *level = -1;
    return NULL;
}

static void parse_entry_commands(const cJSON *it, ds_rep_entry_t *re) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(it, "commands");
    if (!j || cJSON_IsNull(j)) return;
    if (!cJSON_IsObject(j)) {
        drop_command(re, NULL, "commands must be an object of command names, or null");
        return;
    }
    if (!j->child) return;
    ds_cmds_t *l = (ds_cmds_t *)calloc(1, sizeof(ds_cmds_t)); /* freed with the report */
    if (!l) {
        drop_command(re, NULL, "out of memory");
        return;
    }
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, j) {
        const char *name = c->string;
        size_t len = name ? strlen(name) : 0;
        int power = DS_P_UNKNOWN, level = -1, twice = 0;
        for (int k = 0; k < l->n; k++) twice |= strcasecmp(l->c[k].name, name ? name : "") == 0;
        const char *why = NULL;
        if (len == 0 || len >= DS_CMD_NAME) why = "a command name must be 1 to 63 bytes";
        else if (!utf8_text_ok(name)) why = "a command name must be UTF-8 text without control characters";
        else if (twice) why = "a command is named twice";
        else if (l->n >= DS_CMD_PER_DEV) why = "commands: more than 24 for one device";
        else why = parse_command_state(c, &power, &level);
        if (why) {
            drop_command(re, name, why);
            continue;
        }
        ds_cmd_t *dc = &l->c[l->n++];
        memcpy(dc->name, name, len); /* zero-filled */
        dc->power = (signed char)power;
        dc->level = (signed char)level;
    }
    if (l->n > 0) re->cmds = l;
    else free(l);
}

/* The values of one entry (13.4 table); the first one out of range rejects the entry. Reported text
 * (input, app, mode, fan_mode, title, artist, album) goes out unchanged in the JSON of every reader (GET, the event,
 * the snapshot of each new WebSocket client, the retained MQTT list): utf8_text_ok(), the rule of
 * an input name too (config_sanitize.h), keeps it valid UTF-8 (a browser closes a WebSocket on a
 * text frame that is not) without control characters (13.4) */
static const char *parse_entry_values(const cJSON *it, ds_rep_entry_t *re) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(it, "available");
    if (!cJSON_IsBool(j)) return "available must be true or false";
    re->available = cJSON_IsTrue(j);
    const char *p = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it, "power"));
    if (!p) return "power must be on, off or unknown";
    if (strcmp(p, "on") == 0) re->power = DS_P_ON;
    else if (strcmp(p, "off") == 0) re->power = DS_P_OFF;
    else if (strcmp(p, "unknown") == 0) re->power = DS_P_UNKNOWN;
    else return "power must be on, off or unknown";
    ds_fields_t *f = &re->f;
    j = cJSON_GetObjectItemCaseSensitive(it, "input");
    if (j && !cJSON_IsNull(j)) {
        size_t l = cJSON_IsString(j) && j->valuestring ? strlen(j->valuestring) : 0;
        if (l == 0 || l > DS_INPUT_MAX) return "input must be a name of 1 to 63 bytes, or null";
        if (!utf8_text_ok(j->valuestring)) return "input must be UTF-8 text without control characters";
        memcpy(f->input, j->valuestring, l + 1);
        f->set |= DS_F_INPUT;
    }
    int r = json_unit(cJSON_GetObjectItemCaseSensitive(it, "volume"), &f->volume);
    if (r < 0) return "volume must be from 0 to 1, or null";
    if (r > 0) f->set |= DS_F_VOLUME;
    r = json_unit(cJSON_GetObjectItemCaseSensitive(it, "level"), &f->level);
    if (r < 0) return "level must be from 0 to 1, or null";
    if (r > 0) f->set |= DS_F_LEVEL;
    r = json_unit(cJSON_GetObjectItemCaseSensitive(it, "color_temp"), &f->color_temp);
    if (r < 0) return "color_temp must be from 0 to 1, or null";
    if (r > 0) f->set |= DS_F_COLOR_TEMP;
    r = json_unit(cJSON_GetObjectItemCaseSensitive(it, "hue"), &f->hue);
    if (r < 0) return "hue must be from 0 to 1, or null";
    if (r > 0) f->set |= DS_F_HUE;
    j = cJSON_GetObjectItemCaseSensitive(it, "muted");
    if (j && !cJSON_IsNull(j)) {
        if (!cJSON_IsBool(j)) return "muted must be true, false or null";
        f->muted = cJSON_IsTrue(j);
        f->set |= DS_F_MUTED;
    }
    j = cJSON_GetObjectItemCaseSensitive(it, "playing");
    if (j && !cJSON_IsNull(j)) {
        const char *s = cJSON_GetStringValue(j);
        if (s && strcmp(s, "playing") == 0) f->playing = DS_PLAY_PLAYING;
        else if (s && strcmp(s, "paused") == 0) f->playing = DS_PLAY_PAUSED;
        else if (s && strcmp(s, "idle") == 0) f->playing = DS_PLAY_IDLE;
        else return "playing must be playing, paused, idle or null";
        f->set |= DS_F_PLAYING;
    }
    const char *err = NULL;
    r = parse_text_field(cJSON_GetObjectItemCaseSensitive(it, "app"), f->app, DS_APP_MAX,
                         "app must be a string of at most 32 bytes, or null",
                         "app must be UTF-8 text without control characters", &err);
    if (r < 0) return err;
    if (r > 0) f->set |= DS_F_APP;
    static const struct { const char *key, *err_len, *err_utf8; unsigned bit; } modes[] = {
        { "mode", "mode must be a string of 1 to 31 bytes, or null",
          "mode must be UTF-8 text without control characters", DS_F_MODE },
        { "fan_mode", "fan_mode must be a string of 1 to 31 bytes, or null",
          "fan_mode must be UTF-8 text without control characters", DS_F_FAN_MODE }
    };
    for (int i = 0; i < 2; i++) {
        char *out = i ? f->fan_mode : f->mode;
        r = parse_text_field(cJSON_GetObjectItemCaseSensitive(it, modes[i].key), out, DS_MODE_MAX,
                             modes[i].err_len, modes[i].err_utf8, &err);
        if (r < 0) return err;
        if (r > 0 && !out[0]) return modes[i].err_len;
        if (r > 0) f->set |= modes[i].bit;
    }
    j = cJSON_GetObjectItemCaseSensitive(it, "temperature");
    if (j && !cJSON_IsNull(j)) {
        if (!cJSON_IsNumber(j) || !(j->valuedouble >= DS_TEMP_MIN && j->valuedouble <= DS_TEMP_MAX))
            return "temperature must be from -999 to 9999, or null";
        f->temperature = j->valuedouble + 0.0; /* -0 is stored as 0 */
        f->set |= DS_F_TEMPERATURE;
    }
    char tmp[DS_MEDIA_TEXT_MAX + 1];
    r = parse_text_field(cJSON_GetObjectItemCaseSensitive(it, "title"), tmp, DS_MEDIA_TEXT_MAX,
                         "title must be a string of at most 127 bytes, or null",
                         "title must be UTF-8 text without control characters", &err);
    if (r < 0) return err;
    if (r > 0) {
        if (!re->media && !(re->media = ds_media_alloc())) return "out of memory";
        memcpy(re->media->title, tmp, sizeof(re->media->title));
        f->set |= DS_F_TITLE;
    }
    r = parse_text_field(cJSON_GetObjectItemCaseSensitive(it, "artist"), tmp, DS_MEDIA_TEXT_MAX,
                         "artist must be a string of at most 127 bytes, or null",
                         "artist must be UTF-8 text without control characters", &err);
    if (r < 0) return err;
    if (r > 0) {
        if (!re->media && !(re->media = ds_media_alloc())) return "out of memory";
        memcpy(re->media->artist, tmp, sizeof(re->media->artist));
        f->set |= DS_F_ARTIST;
    }
    r = parse_text_field(cJSON_GetObjectItemCaseSensitive(it, "album"), tmp, DS_MEDIA_TEXT_MAX,
                         "album must be a string of at most 127 bytes, or null",
                         "album must be UTF-8 text without control characters", &err);
    if (r < 0) return err;
    if (r > 0) {
        if (!re->media && !(re->media = ds_media_alloc())) return "out of memory";
        memcpy(re->media->album, tmp, sizeof(re->media->album));
        f->set |= DS_F_ALBUM;
    }
    r = json_seconds(cJSON_GetObjectItemCaseSensitive(it, "elapsed"), &f->elapsed);
    if (r < 0) return "elapsed must be an integer from 0 to 2147483647, or null";
    if (r > 0) f->set |= DS_F_ELAPSED;
    r = json_seconds(cJSON_GetObjectItemCaseSensitive(it, "duration"), &f->duration);
    if (r < 0) return "duration must be an integer from 0 to 2147483647, or null";
    if (r > 0) f->set |= DS_F_DURATION;
    parse_entry_commands(it, re);
    return NULL;
}

/* The whole-report checks that need nothing but the object (13.4): 0, or 400 with the reason */
static int ds_parse_report(const cJSON *obj, int sender, ds_report_t *r, char *err, size_t err_sz) {
    if (!cJSON_IsObject(obj)) {
        snprintf(err, err_sz, "the report is not valid JSON (an object)");
        return 400;
    }
    const char *reporter = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, "reporter"));
    if (!reporter || !reporter[0] || strlen(reporter) >= sizeof(r->reporter)) {
        snprintf(err, err_sz, "reporter required");
        return 400;
    }
    if (sender == DEVICE_STATE_SENDER_PLUGIN) {
        if (strcmp(reporter, "ha") == 0) {
            snprintf(err, err_sz, "reporter cannot be ha on the plugin protocol");
            return 400;
        }
    } else if (strcmp(reporter, "ha") != 0) {
        snprintf(err, err_sz, "plugins report through the plugin protocol");
        return 400;
    }
    snprintf(r->reporter, sizeof(r->reporter), "%s", reporter);
    if (!json_u53(cJSON_GetObjectItemCaseSensitive(obj, "session"), &r->session)) {
        snprintf(err, err_sz, "session must be an integer from 0 to 2^53 - 1");
        return 400;
    }
    if (!json_u53(cJSON_GetObjectItemCaseSensitive(obj, "seq"), &r->seq)) {
        snprintf(err, err_sz, "seq must be an integer from 0 to 2^53 - 1");
        return 400;
    }
    const cJSON *states = cJSON_GetObjectItemCaseSensitive(obj, "states");
    if (!cJSON_IsArray(states)) {
        snprintf(err, err_sz, "states must be an array");
        return 400;
    }
    if (cJSON_GetArraySize(states) > DS_MAX) {
        snprintf(err, err_sz, "states has more entries than the Hub's device limit (%d)", DS_MAX);
        return 400;
    }
    const cJSON *it = NULL;
    r->n = 0;
    cJSON_ArrayForEach(it, states) {
        int i = r->n;
        const char *dev = cJSON_IsObject(it) ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it, "device")) : NULL;
        if (!dev || !dev[0] || strlen(dev) >= sizeof(r->ent[0].device)) {
            snprintf(err, err_sz, "states[%d] needs a device id (a string of 1 to 63 bytes)", i);
            return 400;
        }
        for (int k = 0; k < i; k++) {
            if (strcmp(r->ent[k].device, dev) == 0) {
                snprintf(err, err_sz, "device %s is named twice", dev);
                return 400;
            }
        }
        ds_rep_entry_t *re = &r->ent[r->n++];
        memset(re, 0, sizeof(*re));
        snprintf(re->device, sizeof(re->device), "%s", dev);
        re->error = parse_entry_values(it, re);
    }
    return 0;
}

static cJSON *answer_error(const char *msg) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddBoolToObject(o, "ok", 0);
    cJSON_AddStringToObject(o, "error", msg);
    return o;
}

/* A 64-bit count printed as it is: a double printed by cJSON could come out with an exponent */
static void add_u53(cJSON *o, const char *key, long long v) {
    char buf[24];
    snprintf(buf, sizeof(buf), "%lld", v);
    cJSON_AddRawToObject(o, key, buf);
}

/* ds_set_reported() and ds_set_commands() for a report: what a plugin says of its own device is
 * marked as its own change */
static void ds_set_from_report(ds_entry_t *e, int is_plugin, int available, int power, const ds_fields_t *f,
                               const ds_media_t *media, ds_cmds_t *cmds, long long now) {
    int was = e->dirty;
    e->dirty = 0;
    ds_set_reported(e, available, power, f, media, now);
    ds_set_commands(e, cmds);
    e->dirty = was | (e->dirty ? (is_plugin ? DS_DIRTY_OWN : DS_DIRTY) : 0);
}

/* The order, rate and apply rules of a report whose whole-report 400 and 403 checks passed and
 * whose devices were looked up (13.4). Returns the HTTP code; *out the answer. */
static int ds_report_locked(ds_report_t *r, int is_plugin, long long now, cJSON **out) {
    /* the 90 s rule first: a report after 90 s of silence finds the session forgotten even when
     * no tick ran since (a busy main loop), not a 409 for a session the Hub should not know */
    ds_report_expire_locked(now);
    ds_reporter_t *rep = is_plugin ? find_or_alloc_plugin_rep_locked(r->reporter, 1) : &g_rep_ha;
    if (!rep) {
        *out = answer_error("too many plugin reporters");
        return 429;
    }
    if (rep->accepted && now - rep->last_ms < g_report_gap_ms) {
        /* only accepted reports count: a reporter told 409 goes on at once (13.4) */
        *out = answer_error("too many reports");
        if (*out) cJSON_AddNumberToObject(*out, "retry_after", 1);
        return 429;
    }
    if (rep->known && r->session < rep->session) {
        *out = answer_error("session older");
        if (*out) add_u53(*out, "last_session", rep->session);
        return 409;
    }
    if (rep->known && r->session == rep->session && r->seq <= rep->seq) {
        *out = answer_error("seq not newer");
        if (*out) add_u53(*out, "last_seq", rep->seq);
        return 409;
    }
    cJSON *ans = cJSON_CreateObject();
    cJSON *rej = ans ? cJSON_CreateArray() : NULL;
    cJSON *dropped = rej ? cJSON_CreateArray() : NULL;
    cJSON *cdropped = dropped ? cJSON_CreateArray() : NULL;
    if (!cdropped) {
        cJSON_Delete(dropped);
        cJSON_Delete(rej);
        cJSON_Delete(ans);
        *out = NULL;
        return 500; /* nothing applied: the reporter sends it again */
    }
    char seen[DS_MAX];
    memset(seen, 0, sizeof(seen));
    int accepted = 0;
    for (int k = 0; k < r->n; k++) {
        ds_rep_entry_t *re = &r->ent[k];
        char why[48];
        const char *err = re->error;
        ds_entry_t *e = err ? NULL : find_entry(re->device);
        if (!err && !e) {
            err = "state source is assumed"; /* none set, or it runs as assumed (13.1) */
        } else if (!err && !is_plugin && e->source != STATE_SRC_HA) {
            snprintf(why, sizeof(why), "state source is %s", state_source_name(e->source));
            err = why;
        } else if (!err && is_plugin && e->source != STATE_SRC_PLUGIN) {
            snprintf(why, sizeof(why), "state source is %s", state_source_name(e->source));
            err = why;
        } else if (!err && is_plugin && strcmp(e->plugin, r->reporter) != 0) {
            err = "state source belongs to another plugin";
        }
        if (err) {
            cJSON *o = cJSON_CreateObject();
            if (o) {
                cJSON_AddStringToObject(o, "device", re->device);
                cJSON_AddStringToObject(o, "error", err);
                cJSON_AddItemToArray(rej, o);
            }
            continue;
        }
        if (re->input_dropped) {
            /* the entry is taken with input null (re->f has no input); the reporter is told which
             * device's input was dropped and why */
            cJSON *o = cJSON_CreateObject();
            if (o) {
                cJSON_AddStringToObject(o, "device", re->device);
                cJSON_AddStringToObject(o, "error", re->input_dropped);
                cJSON_AddItemToArray(dropped, o);
            }
        }
        if (re->cmd_dropped) { /* taken without those names, the others apply */
            cJSON *o = cJSON_CreateObject();
            if (o) {
                cJSON_AddStringToObject(o, "device", re->device);
                if (re->cmd_dropped_names) cJSON_AddItemToObject(o, "commands", re->cmd_dropped_names);
                else cJSON_AddItemToObject(o, "commands", cJSON_CreateArray());
                re->cmd_dropped_names = NULL; /* the answer's now */
                cJSON_AddStringToObject(o, "error", re->cmd_dropped);
                cJSON_AddItemToArray(cdropped, o);
            }
        }
        if (!re->available && re->cmds) { /* rule 2: not seen is unknown, its commands too */
            for (int c = 0; c < re->cmds->n; c++) {
                re->cmds->c[c].power = DS_P_UNKNOWN;
                re->cmds->c[c].level = -1;
            }
        }
        ds_set_from_report(e, is_plugin, re->available, re->power, &re->f, re->media, re->cmds, now);
        re->cmds = NULL; /* the entry's now */
        e->value_ms = now;
        ds_seen(e);
        seen[e - g_ent] = 1;
        accepted++;
    }
    /* rule 1: one report replaces everything the reporter said; a device it leaves out, or whose
     * entry was rejected, goes to unknown */
    for (int i = 0; i < g_n; i++) {
        if (!is_plugin && g_ent[i].source == STATE_SRC_HA && !seen[i]) {
            ds_set_from_report(&g_ent[i], 0, 0, DS_P_UNKNOWN, NULL, NULL, NULL, now);
        } else if (is_plugin && g_ent[i].source == STATE_SRC_PLUGIN &&
                   strcmp(g_ent[i].plugin, r->reporter) == 0 && !seen[i]) {
            ds_set_from_report(&g_ent[i], 1, 0, DS_P_UNKNOWN, NULL, NULL, NULL, now);
        }
    }
    rep->known = 1;
    rep->session = r->session;
    rep->seq = r->seq;
    rep->accepted = 1;
    rep->last_ms = now;
    ds_changed();
    cJSON_AddBoolToObject(ans, "ok", 1);
    cJSON_AddNumberToObject(ans, "accepted", accepted);
    cJSON_AddItemToObject(ans, "rejected", rej);
    if (cJSON_GetArraySize(dropped) > 0) cJSON_AddItemToObject(ans, "inputs_dropped", dropped);
    else cJSON_Delete(dropped); /* left out when no input was dropped */
    if (cJSON_GetArraySize(cdropped) > 0) cJSON_AddItemToObject(ans, "commands_dropped", cdropped);
    else cJSON_Delete(cdropped);
    *out = ans;
    return 200;
}

/* The 10 s hold of a host that closed its link; the 90 s of a silent reporter */
static void ds_tick_locked(long long now) {
    for (int i = 0; i < g_n; i++) {
        ds_entry_t *e = &g_ent[i];
        if (e->source == STATE_SRC_BT_LINK && e->bt_hold && e->bt_end_ms + g_bt_hold_ms <= now) {
            e->bt_hold = 0;
            ds_set(e, 1, DS_P_OFF, now);
            ds_seen(e);
            ds_changed();
        }
    }
    ds_report_expire_locked(now);
}

/* A probe ended (13.3): one success is on, two failures in a row are off; available once any
 * probe ended. res: DS_RES_OK, DS_RES_FAIL, or DS_RES_NONE when the Hub could not start it (no
 * route, no address, no socket): the device was not asked, so it is no failure; two such rounds
 * in a row make it unknown, not off. Dropped when the entry was set up again meanwhile. */
enum { DS_RES_NONE = -1, DS_RES_FAIL = 0, DS_RES_OK = 1 };
static long long g_round_ms; /* when the round whose results come in began; 0: when they came in */
static void ds_probe_result_locked(unsigned gen, int res, long long now) {
    ds_entry_t *e = find_gen(gen);
    if (!e || e->source != STATE_SRC_PROBE) return;
    if (res == DS_RES_NONE) {
        if (e->no_start < 1000) e->no_start++;
        if (e->no_start >= 2) {
            e->fails = 0;
            ds_set(e, 0, DS_P_UNKNOWN, now);
        }
        return;
    }
    e->no_start = 0;
    e->value_ms = now;
    long long began = g_round_ms ? g_round_ms : now;
    if (res == DS_RES_OK) {
        e->fails = 0;
        e->read_ms = began;
        ds_set(e, 1, DS_P_ON, now);
    } else {
        if (e->fails < 1000) e->fails++;
        if (e->fails >= 2) e->read_ms = e->round_ms;
        ds_set(e, 1, e->fails >= 2 ? DS_P_OFF : e->power, now);
    }
    e->round_ms = began;
    ds_seen(e);
    ds_changed();
}

/* A lookup of a probe host ended: rc 0 with addr (network order), -1 not resolved, -2 the Hub
 * itself. A failed lookup keeps the last address; one that points at the Hub drops it. */
static void ds_resolve_result_locked(unsigned gen, int rc, uint32_t addr, long long now, long long next_ms) {
    ds_entry_t *e = find_gen(gen);
    if (!e || e->source != STATE_SRC_PROBE) return;
    e->resolve_due_ms = next_ms;
    if (rc == 0) {
        e->addr = addr;
        e->addr_ok = 1;
        e->resolve_logged = 0;
        return;
    }
    if (rc == -2) {
        if (e->addr_ok || !e->resolve_logged) {
            log_later("device %s: probe host %s is the Hub itself: not probed", e->id, e->probe.host);
        }
        e->addr_ok = 0;
        e->addr = 0;
        e->fails = 0;
        e->resolve_logged = 1;
        ds_set(e, 0, DS_P_UNKNOWN, now);
        return;
    }
    /* no address yet: try again sooner (the first lookups run while the network may still be coming up) */
    if (!e->addr_ok && now + DS_RESOLVE_RETRY_MS < e->resolve_due_ms) e->resolve_due_ms = now + DS_RESOLVE_RETRY_MS;
    if (!e->resolve_logged) {
        log_later("device %s: probe host %s does not resolve%s", e->id, e->probe.host,
                  e->addr_ok ? " (the last address is kept)" : "");
        e->resolve_logged = 1;
    }
}

/* One entry as GET /api/device-state lists it */
static cJSON *entry_json(ds_entry_t *e, long long now, long long wall_ms) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddStringToObject(o, "device", e->id);
    cJSON_AddStringToObject(o, "source", state_source_name(e->source));
    cJSON_AddBoolToObject(o, "available", e->available);
    cJSON_AddStringToObject(o, "power", power_name(e->power));
    int reported = e->source == STATE_SRC_HA || e->source == STATE_SRC_PLUGIN;
    /* neither measured source knows the input; a reporter may (13.4) */
    if (reported && (e->rep.set & DS_F_INPUT)) cJSON_AddStringToObject(o, "input", e->rep.input);
    else cJSON_AddNullToObject(o, "input");
    if (reported) {
        /* the display fields: always all sixteen for a reported source, null when not reported */
        const ds_fields_t *f = &e->rep;
        const ds_media_t *m = e->media;
        if (f->set & DS_F_VOLUME) cJSON_AddNumberToObject(o, "volume", f->volume);
        else cJSON_AddNullToObject(o, "volume");
        if (f->set & DS_F_MUTED) cJSON_AddBoolToObject(o, "muted", f->muted);
        else cJSON_AddNullToObject(o, "muted");
        if (f->set & DS_F_PLAYING) {
            cJSON_AddStringToObject(o, "playing", f->playing == DS_PLAY_PLAYING ? "playing" :
                                                  f->playing == DS_PLAY_PAUSED ? "paused" : "idle");
        } else {
            cJSON_AddNullToObject(o, "playing");
        }
        if (f->set & DS_F_APP) cJSON_AddStringToObject(o, "app", f->app);
        else cJSON_AddNullToObject(o, "app");
        if (f->set & DS_F_LEVEL) cJSON_AddNumberToObject(o, "level", f->level);
        else cJSON_AddNullToObject(o, "level");
        if (f->set & DS_F_COLOR_TEMP) cJSON_AddNumberToObject(o, "color_temp", f->color_temp);
        else cJSON_AddNullToObject(o, "color_temp");
        if (f->set & DS_F_HUE) cJSON_AddNumberToObject(o, "hue", f->hue);
        else cJSON_AddNullToObject(o, "hue");
        if (f->set & DS_F_MODE) cJSON_AddStringToObject(o, "mode", f->mode);
        else cJSON_AddNullToObject(o, "mode");
        if (f->set & DS_F_FAN_MODE) cJSON_AddStringToObject(o, "fan_mode", f->fan_mode);
        else cJSON_AddNullToObject(o, "fan_mode");
        if (f->set & DS_F_TEMPERATURE) cJSON_AddNumberToObject(o, "temperature", f->temperature);
        else cJSON_AddNullToObject(o, "temperature");
        if ((f->set & DS_F_TITLE) && m) cJSON_AddStringToObject(o, "title", m->title);
        else cJSON_AddNullToObject(o, "title");
        if ((f->set & DS_F_ARTIST) && m) cJSON_AddStringToObject(o, "artist", m->artist);
        else cJSON_AddNullToObject(o, "artist");
        if ((f->set & DS_F_ALBUM) && m) cJSON_AddStringToObject(o, "album", m->album);
        else cJSON_AddNullToObject(o, "album");
        if (f->set & DS_F_ELAPSED) cJSON_AddNumberToObject(o, "elapsed", (double)f->elapsed);
        else cJSON_AddNullToObject(o, "elapsed");
        if ((f->set & DS_F_ELAPSED) && e->elapsed_ms > 0 && wall_ms / 1000 >= DS_CLOCK_VALID) {
            long long ago = now - e->elapsed_ms;
            long long calc = wall_ms - (ago > 0 ? ago : 0);
            if (!e->elapsed_wall_ms || calc - e->elapsed_wall_ms > 1000 || e->elapsed_wall_ms - calc > 1000)
                e->elapsed_wall_ms = calc;
            cJSON_AddNumberToObject(o, "elapsedAt", (double)e->elapsed_wall_ms);
        } else {
            e->elapsed_wall_ms = 0;
            cJSON_AddNullToObject(o, "elapsedAt");
        }
        if (f->set & DS_F_DURATION) cJSON_AddNumberToObject(o, "duration", (double)f->duration);
        else cJSON_AddNullToObject(o, "duration");
        /* the command states, only for a device that has some */
        cJSON *cmds = e->cmds ? cJSON_AddObjectToObject(o, "commands") : NULL;
        for (int i = 0; cmds && i < e->cmds->n; i++) {
            const ds_cmd_t *dc = &e->cmds->c[i];
            cJSON *c = cJSON_AddObjectToObject(cmds, dc->name);
            if (!c) break;
            cJSON_AddStringToObject(c, "power", power_name(dc->power));
            if (dc->level >= 0) cJSON_AddNumberToObject(c, "level", dc->level / 100.0);
            else cJSON_AddNullToObject(c, "level");
        }
    }
    if (wall_ms / 1000 >= DS_CLOCK_VALID) {
        /* worked out in milliseconds and rounded once, then kept: two reads of an unchanged entry
         * give the same since; a clock step of more than a second moves it */
        long long ago = now - e->since_ms;
        long long calc = (wall_ms - (ago > 0 ? ago : 0) + 500) / 1000;
        if (!e->since_wall || calc - e->since_wall > 1 || e->since_wall - calc > 1) e->since_wall = calc;
        cJSON_AddNumberToObject(o, "since", (double)e->since_wall);
    } else {
        e->since_wall = 0;
        cJSON_AddNullToObject(o, "since");
    }
    if (e->value_ms > 0) {
        long long age = (now - e->value_ms) / 1000;
        cJSON_AddNumberToObject(o, "age", (double)(age > 0 ? age : 0));
    } else {
        cJSON_AddNullToObject(o, "age");
    }
    return o;
}

static cJSON *ds_entries_locked(const char *device, long long now, long long wall_ms) {
    cJSON *arr = cJSON_CreateArray();
    if (!arr) return NULL;
    for (int i = 0; i < g_n; i++) {
        if (device && strcmp(device, g_ent[i].id) != 0) continue;
        cJSON *o = entry_json(&g_ent[i], now, wall_ms);
        if (o) cJSON_AddItemToArray(arr, o);
    }
    return arr;
}

/* The payload of the next device_state event ({"devices": [...]}), or NULL when nothing is due:
 * the removed forms, and each changed entry whose last event is at least a second old */
static int ds_entry_due(const ds_entry_t *e, long long now) {
    return e->dirty && (!e->last_emit_ms || now - e->last_emit_ms >= DS_EVENT_GAP_MS);
}

static cJSON *ds_take_event_locked(long long now, long long wall_ms) {
    int due = 0;
    for (int i = 0; i < g_n_removed && !due; i++) due = !find_entry(g_removed[i]);
    for (int i = 0; i < g_n && !due; i++) due = ds_entry_due(&g_ent[i], now);
    if (!due) {
        g_n_removed = 0; /* only devices back in the list: their entries say it all */
        return NULL;
    }
    /* the payload and its array first: once they exist, what an item could not be made for for
     * lack of memory stays due for the next event, nothing that was taken is lost */
    cJSON *payload = cJSON_CreateObject();
    cJSON *arr = payload ? cJSON_AddArrayToObject(payload, "devices") : NULL;
    if (!arr) {
        cJSON_Delete(payload);
        return NULL;
    }
    cJSON *own = NULL; /* device -> the plugin whose own report is all that changed */
    int done = 0;
    for (; done < g_n_removed; done++) {
        if (find_entry(g_removed[done])) continue; /* back in the list: its entry says it all */
        cJSON *o = cJSON_CreateObject();
        if (!o || !cJSON_AddStringToObject(o, "device", g_removed[done]) || !cJSON_AddTrueToObject(o, "removed")) {
            cJSON_Delete(o);
            break;
        }
        cJSON_AddItemToArray(arr, o);
    }
    memmove(g_removed, g_removed[done], (size_t)(g_n_removed - done) * sizeof(g_removed[0]));
    g_n_removed -= done;
    for (int i = 0; i < g_n; i++) {
        ds_entry_t *e = &g_ent[i];
        if (!ds_entry_due(e, now)) continue;
        cJSON *o = entry_json(e, now, wall_ms);
        if (!o) break;
        cJSON_AddItemToArray(arr, o);
        if (e->dirty == DS_DIRTY_OWN) { /* that plugin need not hear it back (plugin_events.c) */
            if (!own) own = cJSON_AddObjectToObject(cJSON_AddObjectToObject(payload, HUB_EVENT_NOTE), "own");
            cJSON_AddStringToObject(own, e->id, e->plugin);
        }
        e->dirty = 0;
        e->last_emit_ms = now;
    }
    if (cJSON_GetArraySize(arr) == 0) {
        cJSON_Delete(payload);
        return NULL;
    }
    return payload;
}

/* The command states as hub_rf reads them (DEVICE_STATE_CMD_FILE): one line a command,
 * "<device>\t<power>\t<level>\t<name>\n", power 0 unknown, 1 off, 2 on (the RF_UI_STATE_* codes),
 * level 0..100 or -1. Neither field holds a tab or a line end (device ids as the sanitizer keeps
 * them, names checked by utf8_text_ok). NULL: out of memory. g_lock held. */
static char *ds_cmd_file_text_locked(void) {
    size_t cap = 1;
    for (int i = 0; i < g_n; i++) cap += (size_t)(g_ent[i].cmds ? g_ent[i].cmds->n : 0) * (DS_ID_LEN + DS_CMD_NAME + 16);
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    size_t len = 0;
    buf[0] = '\0';
    for (int i = 0; i < g_n; i++) {
        const ds_entry_t *e = &g_ent[i];
        if (!e->cmds) continue;
        for (int k = 0; k < e->cmds->n; k++) {
            const ds_cmd_t *c = &e->cmds->c[k];
            int code = c->power == DS_P_ON ? 2 : c->power == DS_P_OFF ? 1 : 0;
            int w = snprintf(buf + len, cap - len, "%s\t%d\t%d\t%s\n", e->id, code, c->level, c->name);
            if (w < 0 || (size_t)w >= cap - len) break;
            len += (size_t)w;
        }
    }
    return buf;
}

/* Written whole to a temporary file and renamed, so a reader never sees half of it; 0 or -1 */
static int ds_write_cmd_file(const char *path, const char *text) {
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    size_t n = strlen(text);
    int ok = fwrite(text, 1, n, f) == n;
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

void device_state_set_cmd_file(const char *path) {
    pthread_mutex_lock(&g_lock);
    g_cmd_file = path ? path : DEVICE_STATE_CMD_FILE;
    g_cmd_dirty = 1;
    pthread_mutex_unlock(&g_lock);
}

/* ---- wiring ---- */

static void reload_now(void) {
    /* read before the snapshot: the snapshot is at least as new as this count (the store calls
     * device_state_config_changed() after it published the new list) */
    unsigned count = __atomic_load_n(&g_config_count, __ATOMIC_SEQ_CST);
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    pthread_mutex_lock(&g_lock);
    if ((int)(count - g_built_count) >= 0) { /* else a newer list was built meanwhile: keep it */
        ds_reload_locked(root, mono_ms());
        g_built_count = count;
    }
    pthread_mutex_unlock(&g_lock);
    config_store_release(&snap);
}

void device_state_config_changed(void) {
    __atomic_add_fetch(&g_config_count, 1, __ATOMIC_SEQ_CST);
}

/* Rebuild the table when a change of the device list is not in it yet. Each caller checks the
 * table itself: with a flag that one thread took before rebuilding, a second thread went on with
 * the old table meanwhile (a report for a device just given the ha source was rejected, a read
 * gave the old input spelling). Two threads that both find it behind both rebuild; reload_now()
 * keeps the newer list. */
static void follow_config(void) {
    unsigned count = __atomic_load_n(&g_config_count, __ATOMIC_SEQ_CST);
    pthread_mutex_lock(&g_lock);
    int behind = (int)(count - g_built_count) > 0;
    pthread_mutex_unlock(&g_lock);
    if (behind) reload_now();
}

static void (*g_listener)(const cJSON *payload);

void device_state_set_listener(void (*fn)(const cJSON *payload)) {
    g_listener = fn;
}

void device_state_tick(void) {
    follow_config();
    long long now = mono_ms();
    long long wall_ms = wall_now_ms();
    pthread_mutex_lock(&g_lock);
    ds_tick_locked(now);
    cJSON *payload = ds_take_event_locked(now, wall_ms);
    char *cmd_text = g_cmd_dirty ? ds_cmd_file_text_locked() : NULL;
    const char *cmd_file = g_cmd_file;
    if (cmd_text) g_cmd_dirty = 0;
    int logs = g_loglen > 0;
    pthread_mutex_unlock(&g_lock);
    if (payload && g_listener) g_listener(payload);
    if (payload) hub_events_emit(HUB_EV_DEVICE_STATE, payload);
    if (cmd_text) {
        if (ds_write_cmd_file(cmd_file, cmd_text) != 0) {
            pthread_mutex_lock(&g_lock);
            g_cmd_dirty = 1; /* tried again at the next tick */
            pthread_mutex_unlock(&g_lock);
        }
        free(cmd_text);
    }
    if (logs) flush_logs();
}

/* The link events (alive) or the end of them (alive 0: hub_btstack is gone): kept for the rebuilds,
 * and applied */
static void ds_bt_events_locked(const bt_ack_link_t *links, int n, int alive, long long now) {
    if (n < 0) n = 0;
    if (n > BT_ACK_LINKS_MAX) n = BT_ACK_LINKS_MAX;
    g_ev_on = alive;
    g_ev_n = alive ? n : 0;
    if (g_ev_n) memcpy(g_ev_links, links, sizeof(bt_ack_link_t) * (size_t)g_ev_n);
    ds_bt_links_locked(links, n, alive, now);
}

void device_state_feed_bt_status(const cJSON *bt) {
    const cJSON *jpid = bt ? cJSON_GetObjectItemCaseSensitive(bt, "pid") : NULL;
    int alive = bt != NULL; /* NULL: no status file, hub_btstack is not seen running */
    if (cJSON_IsNumber(jpid) && jpid->valueint > 0) {
        alive = kill((pid_t)jpid->valueint, 0) == 0 || errno == EPERM;
    }
    pthread_mutex_lock(&g_lock);
    /* the events drive bt_link: a file read before they started must not overwrite them */
    if (!g_ev_on) ds_bt_locked(bt, alive, mono_ms());
    pthread_mutex_unlock(&g_lock);
}

void device_state_feed_bt_links(const bt_ack_link_t *links, int n, int alive) {
    pthread_mutex_lock(&g_lock);
    ds_bt_events_locked(links, n, alive, mono_ms());
    pthread_mutex_unlock(&g_lock);
}

/* Every reader (GET /api/device-state, the snapshot, the retained MQTT list) follows a save
 * already made: a pending change of the device list is applied first, as a report does, so a
 * read right after a save of a list sees its inputs as the list now spells them */
cJSON *device_state_entries(const char *device) {
    follow_config();
    long long now = mono_ms();
    long long wall_ms = wall_now_ms();
    pthread_mutex_lock(&g_lock);
    cJSON *arr = ds_entries_locked(device, now, wall_ms);
    pthread_mutex_unlock(&g_lock);
    return arr;
}

void device_state_view(const char *device, device_view_t *v) {
    follow_config();
    memset(v, 0, sizeof(*v));
    v->power = v->shown_power = -1;
    long long now = mono_ms();
    pthread_mutex_lock(&g_lock);
    const ds_entry_t *e = find_entry(device);
    if (e) {
        sr_state_t s = ds_state_of(e);
        uint32_t input = 0;
        v->known_source = 1;
        v->link = s.link;
        v->available = e->available;
        v->read_ms = s.read_ms;
        v->shown_power = s.power;
        if (s.input) snprintf(v->shown_input, sizeof(v->shown_input), "%s", e->rep.input);
        v->power = sr_usable(&e->rule, &s, now, &input, &v->until_ms);
        v->on_ms = sr_on_ms(&e->rule);
        v->power_ms = e->rule.power.ms;
        v->input_ms = e->rule.input.ms;
        v->power_late = e->rule.power.late;
        if (input) snprintf(v->input, sizeof(v->input), "%s", e->rep.input);
    }
    pthread_mutex_unlock(&g_lock);
}

int device_state_link(const char *bdaddr) {
    pthread_mutex_lock(&g_lock);
    int up = g_up_n < 0 ? -1 : 0;
    for (int k = 0; k < g_up_n; k++) up = up || strcasecmp(g_up_links[k], bdaddr) == 0;
    pthread_mutex_unlock(&g_lock);
    return up;
}

static sr_last_on_t g_last_on; /* g_lock */

unsigned device_state_command(const char *device, const char *ha_device, sr_kind_t kind, uint32_t input, unsigned macro) {
    static unsigned s_seq; /* g_lock */
    int counts = 0, known = 0, on = kind == SR_CMD_ON || kind == SR_CMD_TOGGLE;
    if (kind == SR_CMD_NONE) return 0;
    long long now = mono_ms();
    pthread_mutex_lock(&g_lock);
    unsigned seq = s_seq + 1 ? s_seq + 1 : 1;
    for (int i = 0; i < 2; i++) {
        const char *id = i ? ha_device : device;
        ds_entry_t *e = id && id[0] ? find_entry(id) : NULL;
        if (!e) continue;
        sr_state_t s = ds_state_of(e);
        known = 1;
        counts |= sr_command(&e->rule, kind, input, &s, now, seq, macro);
        if ((kind == SR_CMD_TOGGLE && e->rule.power.want == SR_OFF) || (kind == SR_CMD_ON && e->rule.power.kept)) on = 0;
    }
    if (!known) counts = on;
    if (on) sr_last_on(&g_last_on, now, counts ? seq : 0);
    if (counts) s_seq = seq;
    pthread_mutex_unlock(&g_lock);
    return counts ? seq : 0;
}

void device_state_command_failed(unsigned seq) {
    if (!seq) return;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_n; i++) {
        sr_state_t s = ds_state_of(&g_ent[i]);
        sr_undo(&g_ent[i].rule, seq, &s);
    }
    sr_last_on_undo(&g_last_on, seq);
    ds_changed();
    pthread_mutex_unlock(&g_lock);
}

long long device_state_last_on_ms(void) {
    pthread_mutex_lock(&g_lock);
    long long ms = g_last_on.ms;
    pthread_mutex_unlock(&g_lock);
    return ms;
}

void device_state_set_change_listener(void (*fn)(void)) {
    __atomic_store_n(&g_changed_fn, fn, __ATOMIC_RELEASE);
}

/* 13.4: while a Home Assistant instance is stored (12.1), reports as "ha" are taken from the
 * bridge's own WebSocket connection only (its socket and the generation it had when it became the
 * bridge, so a closed and reused socket is not the bridge); REST, MQTT and every other client get
 * 403. With no instance stored every admin sender may report as "ha". */
static int ha_bridge_report_sender_ok(int sender) {
    if (!ha_bridge_have_instance()) return 1;
    return sender >= 0 && ha_bridge_is_bridge(sender, ws_client_gen(sender));
}

/* The whole report path; now: the Hub's monotonic time, read under the lock when 0 (the unit tests
 * give a fake one) */
static int ds_report(const cJSON *obj, int sender, long long now, cJSON **answer) {
    *answer = NULL;
    ds_report_t *r = (ds_report_t *)calloc(1, sizeof(*r));
    if (!r) {
        *answer = answer_error("out of memory");
        return 500;
    }
    int is_plugin = (sender == DEVICE_STATE_SENDER_PLUGIN);
    char err[96];
    int code = ds_parse_report(obj, sender, r, err, sizeof(err));
    if (code) {
        *answer = answer_error(err);
        ds_report_free(r);
        return code;
    }
    if (!is_plugin && !ha_bridge_report_sender_ok(sender)) {
        *answer = answer_error("reporter ha is the Home Assistant bridge");
        ds_report_free(r);
        return 403;
    }
    /* the table follows the configuration first: a device just given the ha source takes its
     * report at once, not after the next tick */
    follow_config();
    /* "device does not exist" needs the configuration, which is never read under the lock */
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    const cJSON *list = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    for (int k = 0; k < r->n; k++) {
        if (r->ent[k].error) continue;
        int found = 0;
        const cJSON *dev = NULL;
        cJSON_ArrayForEach(dev, list) {
            char id[DS_ID_LEN];
            device_id(dev, id, sizeof(id));
            if (strcmp(id, r->ent[k].device) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) {
            r->ent[k].error = "device does not exist";
            continue;
        }
        /* a device with an input list takes only one of its names (13.4, design 5.1), stored as
         * the list spells it; another name is dropped (the entry is applied with input null, the
         * answer names it in inputs_dropped); a device without a list keeps the text rule alone */
        ds_fields_t *f = &r->ent[k].f;
        if ((f->set & DS_F_INPUT) && device_inputs_present(dev)) {
            const char *name = device_inputs_find(dev, f->input);
            if (name) {
                snprintf(f->input, sizeof(f->input), "%s", name);
            } else {
                f->set &= ~(unsigned)DS_F_INPUT;
                f->input[0] = '\0';
                r->ent[k].input_dropped = "input is not one of the device's inputs";
            }
        }
    }
    config_store_release(&snap);
    pthread_mutex_lock(&g_lock);
    code = ds_report_locked(r, is_plugin, now > 0 ? now : mono_ms(), answer);
    int logs = g_loglen > 0;
    pthread_mutex_unlock(&g_lock);
    ds_report_free(r);
    if (logs) flush_logs();
    if (!*answer) {
        *answer = answer_error("out of memory");
        code = 500;
    }
    return code;
}

int device_state_report(const cJSON *obj, int sender, cJSON **answer) {
    return ds_report(obj, sender, 0, answer);
}

int device_state_check_save(const cJSON *dev, const cJSON *devs, char *err, size_t err_sz) {
    /* a stateProbe is checked whatever the source: one that cannot be used is refused, not
     * dropped by the sanitizer without a word (13.3) */
    const cJSON *jp = cJSON_GetObjectItemCaseSensitive(dev, "stateProbe");
    if (jp && !cJSON_IsNull(jp) && state_probe_parse(jp, NULL, err, err_sz) != 0) return -1;
    char why[160];
    int src = device_state_source(dev, NULL, why, sizeof(why));
    if (why[0]) {
        snprintf(err, err_sz, "%s", why);
        return -1;
    }
    if (src == STATE_SRC_ASSUMED) return 0;
    /* counted as the loader counts (13.1): the first device of each id only, a probe past the
     * 32nd runs as assumed and takes no place in the table; this device is counted last */
    char id[DS_ID_LEN];
    device_id(dev, id, sizeof(id));
    int n_list = cJSON_IsArray(devs) ? cJSON_GetArraySize(devs) : 0;
    char (*ids)[DS_ID_LEN] = n_list > 0 ? calloc((size_t)n_list, sizeof(*ids)) : NULL;
    if (n_list > 0 && !ids) {
        snprintf(err, err_sz, "out of memory");
        return -1;
    }
    /* Defensive guard: current /api/device-save callers reject Home Assistant devices earlier
     * and DS_PLAIN_MAX + HA_MAX_DEVICES == DS_MAX, so is_ha and the DS_MAX check below are not
     * reachable through device-save today; kept in case a future caller checks an HA device. */
    int is_ha = device_is_home_assistant(dev);
    int n_ids = 0, probes = 0, plain_sources = 0, total_sources = 0;
    const cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) {
        char other[DS_ID_LEN];
        device_id(d, other, sizeof(other));
        if (!other[0]) continue;
        int dup = 0;
        for (int i = 0; i < n_ids && !dup; i++) dup = strcmp(ids[i], other) == 0;
        if (dup) continue; /* the loader skips a later device of an id it has seen */
        if (n_ids < n_list) snprintf(ids[n_ids++], sizeof(ids[0]), "%s", other);
        if (d == dev || strcmp(other, id) == 0) continue;
        int s = device_state_source(d, NULL, NULL, 0);
        int o_ha = device_is_home_assistant(d);
        if (s == STATE_SRC_PROBE && ++probes > DEVICE_STATE_MAX_PROBES) s = STATE_SRC_ASSUMED;
        if (s != STATE_SRC_ASSUMED && !o_ha && ++plain_sources > DS_PLAIN_MAX) s = STATE_SRC_ASSUMED;
        if (s != STATE_SRC_ASSUMED) total_sources++;
    }
    free(ids);
    if (src == STATE_SRC_PROBE && probes + 1 > DEVICE_STATE_MAX_PROBES) {
        snprintf(err, err_sz, "at most %d devices can have a probe", DEVICE_STATE_MAX_PROBES);
        return -1;
    }
    if (!is_ha && plain_sources + 1 > DS_PLAIN_MAX) {
        snprintf(err, err_sz, "at most %d devices other than Home Assistant devices can have a state source", DS_PLAIN_MAX);
        return -1;
    }
    if (total_sources + 1 > DS_MAX) {
        snprintf(err, err_sz, "at most %d devices can have a state source", DS_MAX);
        return -1;
    }
    return 0;
}

/* ---- the probe worker (13.3) ---- */

typedef struct {
    unsigned gen;
    char host[STATE_PROBE_HOST_MAX + 1];
    int port;
} ds_lookup_t;

typedef struct {
    unsigned gen;
    int http;
    uint32_t addr;
    int port;
    char host[STATE_PROBE_HOST_MAX + 1];
    char path[STATE_PROBE_PATH_MAX + 1];
} ds_job_t;

/* The worker's own copies (only that thread uses them; probes are capped at DEVICE_STATE_MAX_PROBES) */
static ds_lookup_t s_lookups[DEVICE_STATE_MAX_PROBES];
static ds_job_t s_jobs[DEVICE_STATE_MAX_PROBES];

static long long env_ms(const char *name, long long dflt) {
#ifdef TEST_HARNESS
    const char *v = getenv(name);
    if (v && atoll(v) > 0) return atoll(v);
#else
    (void)name;
#endif
    return dflt;
}

#ifdef TEST_HARNESS
static int (*s_lookup_hook)(const char *host, int port, uint32_t *addr); /* unit tests */
static int (*s_poll_hook)(struct pollfd *fds, nfds_t n, int timeout);   /* unit tests */
#endif

/* 0 with the address, -1 not resolved, -2 the Hub itself (13.3: checked at each lookup) */
static int lookup(const char *host, int port, uint32_t *addr) {
#ifdef TEST_HARNESS
    if (s_lookup_hook) return s_lookup_hook(host, port, addr);
#endif
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET; /* IPv4 only: IPv6 is off unless a plugin needs it */
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return -1;
    int rc = -1;
    for (const struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        if (ai->ai_family != AF_INET) continue;
        uint32_t a = ((const struct sockaddr_in *)ai->ai_addr)->sin_addr.s_addr;
        if (net_ipv4_on_hub(a, port)) {
            rc = -2; /* any address on the Hub: the whole name counts as not resolved */
            break;
        }
        if (rc == -1) {
            *addr = a;
            rc = 0;
        }
    }
    freeaddrinfo(res);
    return rc;
}

/* The lookups that are due, outside the lock: a name that does not answer delays this round by
 * the resolver's timeout, not every round (the next lookup is 5 minutes later) */
static void resolve_due(long long resolve_ms) {
    int n = 0;
    long long now = mono_ms();
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_n && n < DEVICE_STATE_MAX_PROBES; i++) {
        ds_entry_t *e = &g_ent[i];
        if (e->source != STATE_SRC_PROBE || e->resolve_due_ms > now) continue;
        s_lookups[n].gen = e->gen;
        snprintf(s_lookups[n].host, sizeof(s_lookups[n].host), "%s", e->probe.host);
        s_lookups[n].port = e->probe.port;
        n++;
    }
    pthread_mutex_unlock(&g_lock);
    long long started = mono_ms();
    for (int i = 0; i < n; i++) {
        /* names set up together are due together: once the lookups of this round took a second,
         * the rest wait for the next round, so a resolver that does not answer delays one round
         * by about its timeout, not by one timeout per name (13.3) */
        if (i > 0 && mono_ms() - started >= DS_LOOKUP_BUDGET_MS) break;
        uint32_t a = 0;
        int rc = lookup(s_lookups[i].host, s_lookups[i].port, &a);
        long long t = mono_ms();
        pthread_mutex_lock(&g_lock);
        ds_resolve_result_locked(s_lookups[i].gen, rc, a, t, t + resolve_ms);
        pthread_mutex_unlock(&g_lock);
    }
}

enum { PH_CONNECT = 0, PH_SEND, PH_READ, PH_DONE };

/* connect() failed at once for a reason on the Hub's side (no route, network down, no local
 * address or buffers): the device was not asked, so the round gives it no result. A refusal
 * (ECONNREFUSED) is the device's answer: a failure. */
static int probe_start_failed_here(int e) {
    return e == ENETUNREACH || e == ENETDOWN || e == EHOSTUNREACH || e == EADDRNOTAVAIL ||
           e == ENOBUFS || e == ENOMEM || e == EMFILE || e == ENFILE || e == EACCES || e == EPERM ||
           e == EAGAIN;
}

/* A finished probe's socket is closed at once: it stays ready (connected, refused, answered),
 * and left in the poll set it would wake poll() at once on every pass while others wait */
static void probe_done(struct pollfd *pfd, int *phase) {
    if (pfd->fd >= 0) close(pfd->fd);
    pfd->fd = -1;
    pfd->events = 0;
    *phase = PH_DONE;
}

/* One round: every probe at once, non-blocking, one poll() for all, DS_PROBE_TIMEOUT_MS for the
 * connection, the request and the status line together */
static void probe_round(void) {
    int n = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_n && n < DEVICE_STATE_MAX_PROBES; i++) {
        const ds_entry_t *e = &g_ent[i];
        if (e->source != STATE_SRC_PROBE || !e->addr_ok) continue;
        ds_job_t *j = &s_jobs[n++];
        j->gen = e->gen;
        j->http = e->probe.http;
        j->addr = e->addr;
        j->port = e->probe.port;
        snprintf(j->host, sizeof(j->host), "%s", e->probe.host);
        snprintf(j->path, sizeof(j->path), "%s", e->probe.path[0] ? e->probe.path : "/");
    }
    pthread_mutex_unlock(&g_lock);
    if (n == 0) return;

    struct pollfd pfd[DEVICE_STATE_MAX_PROBES];
    int phase[DEVICE_STATE_MAX_PROBES], res[DEVICE_STATE_MAX_PROBES];
    size_t sent[DEVICE_STATE_MAX_PROBES], rlen[DEVICE_STATE_MAX_PROBES];
    char rbuf[DEVICE_STATE_MAX_PROBES][16];
    static char req[DEVICE_STATE_MAX_PROBES][STATE_PROBE_HOST_MAX + STATE_PROBE_PATH_MAX + 96];
    long long start = mono_ms();
    for (int i = 0; i < n; i++) {
        res[i] = DS_RES_FAIL;
        sent[i] = rlen[i] = 0;
        phase[i] = PH_DONE;
        pfd[i].fd = -1;
        pfd[i].events = 0;
        pfd[i].revents = 0;
        /* close-on-exec from the start: a plugin forked by another thread must not keep it */
        int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (s < 0) {
            res[i] = DS_RES_NONE; /* no socket on the Hub: the device was not asked */
            continue;
        }
        struct sockaddr_in sin;
        memset(&sin, 0, sizeof(sin));
        sin.sin_family = AF_INET;
        sin.sin_port = htons((uint16_t)s_jobs[i].port);
        sin.sin_addr.s_addr = s_jobs[i].addr;
        int rc = connect(s, (struct sockaddr *)&sin, sizeof(sin));
        if (rc != 0 && errno != EINPROGRESS) {
            res[i] = probe_start_failed_here(errno) ? DS_RES_NONE : DS_RES_FAIL;
            close(s);
            continue;
        }
        pfd[i].fd = s;
        pfd[i].events = POLLOUT;
        phase[i] = PH_CONNECT;
        if (s_jobs[i].http) {
            if (s_jobs[i].port == 80) {
                snprintf(req[i], sizeof(req[i]), "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n"
                         "User-Agent: Harmony-NG\r\n\r\n", s_jobs[i].path, s_jobs[i].host);
            } else {
                snprintf(req[i], sizeof(req[i]), "GET %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n"
                         "User-Agent: Harmony-NG\r\n\r\n", s_jobs[i].path, s_jobs[i].host, s_jobs[i].port);
            }
        }
    }
    for (;;) {
        int pending = 0;
        for (int i = 0; i < n; i++) pending += phase[i] != PH_DONE;
        long long left = start + DS_PROBE_TIMEOUT_MS - mono_ms();
        if (!pending || left <= 0) break;
#ifdef TEST_HARNESS
        int pr = s_poll_hook ? s_poll_hook(pfd, (nfds_t)n, (int)left) : poll(pfd, (nfds_t)n, (int)left);
#else
        int pr = poll(pfd, (nfds_t)n, (int)left);
#endif
        if (pr < 0 && errno != EINTR) {
            /* poll() itself failed: the probes still open never got an answer, so they are no
             * failure of the device (13.3: unknown after two such rounds, never off) */
            for (int i = 0; i < n; i++)
                if (phase[i] != PH_DONE) res[i] = DS_RES_NONE;
            break;
        }
        if (pr <= 0) continue;
        for (int i = 0; i < n; i++) {
            if (phase[i] == PH_DONE || !pfd[i].revents) continue;
            int s = pfd[i].fd;
            if (phase[i] == PH_CONNECT) {
                int soerr = 0;
                socklen_t sl = sizeof(soerr);
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &sl) != 0 || soerr != 0) {
                    probe_done(&pfd[i], &phase[i]);
                    continue;
                }
                if (!s_jobs[i].http) {
                    res[i] = DS_RES_OK; /* TCP: the connection opened; nothing is sent */
                    probe_done(&pfd[i], &phase[i]);
                    continue;
                }
                phase[i] = PH_SEND;
            }
            if (phase[i] == PH_SEND) {
                size_t len = strlen(req[i]);
                ssize_t w = send(s, req[i] + sent[i], len - sent[i], MSG_NOSIGNAL | MSG_DONTWAIT);
                if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                    probe_done(&pfd[i], &phase[i]);
                    continue;
                }
                if (w > 0) sent[i] += (size_t)w;
                if (sent[i] >= len) {
                    phase[i] = PH_READ;
                    pfd[i].events = POLLIN;
                }
                continue;
            }
            if (phase[i] == PH_READ) {
                ssize_t r = recv(s, rbuf[i] + rlen[i], sizeof(rbuf[i]) - 1 - rlen[i], MSG_DONTWAIT);
                if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
                if (r > 0) rlen[i] += (size_t)r;
                rbuf[i][rlen[i]] = '\0';
                /* "HTTP/1.x NNN": any 2xx counts (13.3) */
                if (rlen[i] >= 12 || r <= 0) {
                    int ok = rlen[i] >= 12 && strncmp(rbuf[i], "HTTP/1.", 7) == 0 && rbuf[i][8] == ' ' &&
                             rbuf[i][9] == '2' && rbuf[i][10] >= '0' && rbuf[i][10] <= '9' &&
                             rbuf[i][11] >= '0' && rbuf[i][11] <= '9';
                    res[i] = ok ? DS_RES_OK : DS_RES_FAIL;
                    probe_done(&pfd[i], &phase[i]);
                }
            }
        }
    }
    long long end = mono_ms();
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < n; i++) {
        if (pfd[i].fd >= 0) close(pfd[i].fd);
        g_round_ms = start;
        ds_probe_result_locked(s_jobs[i].gen, res[i], end);
        g_round_ms = 0;
    }
    pthread_mutex_unlock(&g_lock);
}

static void *probe_thread(void *arg) {
    (void)arg;
    long long interval = env_ms("HARMONY_TEST_PROBE_INTERVAL_MS", DS_PROBE_INTERVAL_MS);
    long long resolve_ms = env_ms("HARMONY_TEST_PROBE_RESOLVE_MS", DS_RESOLVE_MS);
    long long next = mono_ms();
    for (;;) {
        long long wait = next - mono_ms();
        if (wait > 0) poll(NULL, 0, (int)(wait > 60000 ? 60000 : wait));
        if (mono_ms() < next) continue;
        resolve_due(resolve_ms);
        /* the next round 10 s after this one starts, however long the lookups took: a late round
         * is never followed by a second one at once, so two failures are two rounds apart */
        next = mono_ms() + interval;
        probe_round();
        int logs;
        pthread_mutex_lock(&g_lock);
        logs = g_loglen > 0;
        pthread_mutex_unlock(&g_lock);
        if (logs) flush_logs();
    }
    return NULL;
}

int device_state_init(void) {
    g_bt_hold_ms = env_ms("HARMONY_TEST_BT_HOLD_MS", DS_BT_HOLD_MS);
    g_report_gap_ms = env_ms("HARMONY_TEST_REPORT_GAP_MS", DS_REPORT_GAP_MS);
    g_report_stale_ms = env_ms("HARMONY_TEST_REPORT_STALE_MS", DS_REPORT_STALE_MS);
    config_store_set_devices_listener(device_state_config_changed);
    reload_now();
    flush_logs();
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    /* poll and getaddrinfo, as the net_action worker; the round's buffers are static */
    pthread_attr_setstacksize(&attr, 128 * 1024);
    int rc = pthread_create(&th, &attr, probe_thread, NULL);
    pthread_attr_destroy(&attr);
    return rc == 0 ? 0 : -1;
}
