/*
 * Device state, part 1: the table, the bt_link and probe sources, the readers (device_state.h,
 * docs/API.md section 13).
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
#include "net_device.h"
#include "hub_events.h"
#include "net_action.h"
#include "hub_log.h"
#include "bt_ack.h"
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
#define DS_PROBE_INTERVAL_MS 10000     /* a probe round every 10 s (13.3) */
#define DS_PROBE_TIMEOUT_MS 2000       /* connection, request and status line together */
#define DS_RESOLVE_MS 300000           /* a probe host name is looked up at most every 5 min */
#define DS_RESOLVE_RETRY_MS 30000      /* a name that never resolved is tried again sooner */
#define DS_LOOKUP_BUDGET_MS 1000       /* no new lookup starts in a round once they took this long */
#define DS_BT_HOLD_MS 10000            /* a host that closed its link is off after 10 s down (13.2) */
#define DS_EVENT_GAP_MS 1000           /* at most one device_state event per device per second */
#define DS_CLOCK_VALID 1704067200L     /* before 2024-01-01 the Hub clock is not set: since null */

enum { DS_P_UNKNOWN = 0, DS_P_ON, DS_P_OFF };

typedef struct {
    char id[32];
    int source;               /* STATE_SRC_* (never assumed in the table) */
    unsigned gen;             /* new for each setup of this entry: stale probe results are dropped */
    int available;
    int power;                /* DS_P_* */
    long long since_ms;       /* monotonic time of the last change of available, power or input */
    long long since_wall;     /* since in Hub clock seconds as last given; 0: not yet (13.5) */
    long long value_ms;       /* monotonic time the source last gave a value; 0: never (age null) */
    long long last_emit_ms;   /* last device_state event with this entry; 0: never */
    int dirty;                /* changed since that event */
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
    int no_start;             /* rounds in a row whose probe could not be started on the Hub */
    int resolve_logged;       /* a failed lookup was logged for this gen */
} ds_entry_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static ds_entry_t g_ent[DS_MAX];
static int g_n;
static unsigned g_gen;
#define DS_REMOVED_MAX (2 * DS_MAX)
static char g_removed[DS_REMOVED_MAX][32]; /* left the list since the last event */
static int g_n_removed;
static int g_config_changed = 1;           /* __atomic: the next tick rebuilds the table */
static long long g_bt_hold_ms = DS_BT_HOLD_MS;
/* The links last fed by hub_btstack's link events (bt_ack.c), while they drive bt_link: a rebuild
 * of the table applies them again to new or changed entries (the status file was read again every
 * pass; the events come only on a change), and the status file is not fed meanwhile. */
static bt_ack_link_t g_ev_links[BT_ACK_LINKS_MAX];
static int g_ev_n;
static int g_ev_on;
static void ds_bt_links_locked(const bt_ack_link_t *links, int n, int alive, long long now);

/* Devices whose source runs as assumed, with the reason last logged: a rebuild logs only what
 * is new, not the same line at every save. Grows with the device list: a fixed size would forget
 * the devices past it and log them again at every rebuild. */
typedef struct {
    char id[32];
    char why[160];
} ds_fallback_t;
static ds_fallback_t *g_fallback;
static int g_n_fallback, g_cap_fallback;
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

/* A new value from the source: marks the entry for the next event when it differs */
static void ds_set(ds_entry_t *e, int available, int power, long long now) {
    if (!available) power = DS_P_UNKNOWN; /* never invent state: not seen is unknown */
    if (e->available == available && e->power == power) return;
    e->available = available;
    e->power = power;
    e->since_ms = now;
    e->since_wall = 0;
    e->dirty = 1;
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
static void note_fallback(const char *id, const char *why, char seen[][32], int *n_seen, int cap_seen) {
    if (*n_seen < cap_seen) snprintf(seen[(*n_seen)++], 32, "%s", id);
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

/* Rebuilds the table from the device list (13.1). An entry whose source, Bluetooth address or
 * probe target is the same keeps its state; any other change of them starts it again as
 * unknown; a device that left the list is queued for its removed form. */
static void ds_reload_locked(const cJSON *root, long long now) {
    ds_entry_t *next = (ds_entry_t *)calloc(DS_MAX, sizeof(ds_entry_t));
    if (!next) return; /* out of memory: keep the old table, the next change tries again */
    int n = 0, probes = 0, plain_sources = 0;
    int n_seen = 0;
    const cJSON *dev = NULL;
    const cJSON *list = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    /* every id met in this pass, assumed devices included: the sender takes the first device of
     * an id, so a later device with the same id gets no entry even when the first one has none */
    int n_list = cJSON_IsArray(list) ? cJSON_GetArraySize(list) : 0;
    char (*ids)[32] = n_list > 0 ? calloc((size_t)n_list, sizeof(*ids)) : NULL;
    /* the devices that run as assumed in this pass, as many as the list can hold */
    char (*seen)[32] = n_list > 0 ? calloc((size_t)n_list, sizeof(*seen)) : NULL;
    if (n_list > 0 && (!ids || !seen)) {
        free(ids);
        free(seen);
        free(next);
        return; /* out of memory: keep the old table, the next change tries again */
    }
    int n_ids = 0;
    cJSON_ArrayForEach(dev, list) {
        char id[32];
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
        }
        const ds_entry_t *old = find_entry(id);
        int same = old && old->source == src && strcasecmp(old->bdaddr, e->bdaddr) == 0 &&
                   (src != STATE_SRC_PROBE || (old->probe.http == target.http && old->probe.port == target.port &&
                    strcmp(old->probe.host, target.host) == 0 && strcmp(old->probe.path, target.path) == 0));
        if (same) {
            *e = *old;  /* its state, its probe address and counters, its event timing */
            e->probe = target;
            continue;
        }
        /* new, or its source or target changed: its state is dropped (13.1) */
        e->gen = ++g_gen;
        e->available = 0;
        e->power = DS_P_UNKNOWN;
        e->since_ms = now;
        e->dirty = 1;
        if (old) e->last_emit_ms = old->last_emit_ms; /* still at most one event a second */
    }
    /* a device that leaves the list is sent once in the removed form (13.5) */
    for (int i = 0; i < g_n; i++) {
        int kept = 0;
        for (int j = 0; j < n && !kept; j++) kept = strcmp(next[j].id, g_ent[i].id) == 0;
        if (!kept && g_n_removed < DS_REMOVED_MAX) snprintf(g_removed[g_n_removed++], 32, "%.31s", g_ent[i].id);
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
}

/* Every host's link (13.2), from hub_btstack's link events (bt_ack.c) or its status file.
 * alive: its process runs. Applied whole each time: a value that did not change marks nothing. */
static void ds_bt_links_locked(const bt_ack_link_t *links, int n, int alive, long long now) {
    for (int i = 0; i < g_n; i++) {
        ds_entry_t *e = &g_ent[i];
        if (e->source != STATE_SRC_BT_LINK) continue;
        const bt_ack_link_t *host = NULL;
        for (int k = 0; alive && k < n && !host; k++) {
            if (strcasecmp(links[k].addr, e->bdaddr) == 0) host = &links[k];
        }
        if (!host) {
            /* hub_btstack is not running, or does not know the host: no link, no attempt */
            e->bt_hold = 0;
            ds_set(e, 0, DS_P_UNKNOWN, now);
            continue;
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

/* The 10 s hold of a host that closed its link */
static void ds_tick_locked(long long now) {
    for (int i = 0; i < g_n; i++) {
        ds_entry_t *e = &g_ent[i];
        if (e->source == STATE_SRC_BT_LINK && e->bt_hold && e->bt_end_ms + g_bt_hold_ms <= now) {
            e->bt_hold = 0;
            ds_set(e, 1, DS_P_OFF, now);
        }
    }
}

/* A probe ended (13.3): one success is on, two failures in a row are off; available once any
 * probe ended. res: DS_RES_OK, DS_RES_FAIL, or DS_RES_NONE when the Hub could not start it (no
 * route, no address, no socket): the device was not asked, so it is no failure; two such rounds
 * in a row make it unknown, not off. Dropped when the entry was set up again meanwhile. */
enum { DS_RES_NONE = -1, DS_RES_FAIL = 0, DS_RES_OK = 1 };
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
    if (res == DS_RES_OK) {
        e->fails = 0;
        ds_set(e, 1, DS_P_ON, now);
    } else {
        if (e->fails < 1000) e->fails++;
        ds_set(e, 1, e->fails >= 2 ? DS_P_OFF : e->power, now);
    }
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
    cJSON_AddNullToObject(o, "input"); /* neither measured source knows the input */
    if (e->source == STATE_SRC_HA || e->source == STATE_SRC_PLUGIN) {
        /* the display fields: always all five for a reported source, null until reports exist */
        static const char *const disp[] = { "volume", "muted", "playing", "app", "level" };
        for (size_t i = 0; i < sizeof(disp) / sizeof(disp[0]); i++) cJSON_AddNullToObject(o, disp[i]);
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
        e->dirty = 0;
        e->last_emit_ms = now;
    }
    if (cJSON_GetArraySize(arr) == 0) {
        cJSON_Delete(payload);
        return NULL;
    }
    return payload;
}

/* ---- wiring ---- */

static void reload_now(void) {
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    pthread_mutex_lock(&g_lock);
    ds_reload_locked(root, mono_ms());
    pthread_mutex_unlock(&g_lock);
    config_store_release(&snap);
}

void device_state_config_changed(void) {
    __atomic_store_n(&g_config_changed, 1, __ATOMIC_SEQ_CST);
}

void device_state_tick(void) {
    if (__atomic_exchange_n(&g_config_changed, 0, __ATOMIC_SEQ_CST)) reload_now();
    long long now = mono_ms();
    long long wall_ms = wall_now_ms();
    pthread_mutex_lock(&g_lock);
    ds_tick_locked(now);
    cJSON *payload = ds_take_event_locked(now, wall_ms);
    int logs = g_loglen > 0;
    pthread_mutex_unlock(&g_lock);
    if (payload) hub_events_emit(HUB_EV_DEVICE_STATE, payload);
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

cJSON *device_state_entries(const char *device) {
    long long now = mono_ms();
    long long wall_ms = wall_now_ms();
    pthread_mutex_lock(&g_lock);
    cJSON *arr = ds_entries_locked(device, now, wall_ms);
    pthread_mutex_unlock(&g_lock);
    return arr;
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
    char id[32];
    device_id(dev, id, sizeof(id));
    int n_list = cJSON_IsArray(devs) ? cJSON_GetArraySize(devs) : 0;
    char (*ids)[32] = n_list > 0 ? calloc((size_t)n_list, sizeof(*ids)) : NULL;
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
        char other[32];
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
    hints.ai_family = AF_INET; /* no IPv6 in the Hub kernel */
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
        ds_probe_result_locked(s_jobs[i].gen, res[i], end);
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
    config_store_set_devices_listener(device_state_config_changed);
    __atomic_store_n(&g_config_changed, 0, __ATOMIC_SEQ_CST);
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
