/*
 * State watcher: turns Hub state changes into events on the bus (hub_events), which the
 * WebSocket sink pushes to the web UIs and the integration.
 *
 * Whether or not a client is connected (MQTT and other sinks need the events too), it checks:
 *   - Bluetooth: hub_btstack's status file (same JSON as GET /api/bt-status), when inotify
 *     reports it written, and every 5 s (hub_btstack may die with the file unchanged)
 *       -> the device state's bt_link source (device_state_feed_bt_status; ignored while
 *          hub_btstack pushes link events, which bt_ack.c feeds instead), then
 *       -> HUB_EV_BT_STATUS, payload = the /api/bt-status object
 *   - RF remotes: pushed by hub_rf to POST /api/rf/status-changed (state_watch_offer_rf_status),
 *     fetched once from GET /api/rf/status on 127.0.0.1:8092 at start as the baseline
 *       -> HUB_EV_RF_STATUS, payload = the /api/rf/status object
 *   - Configuration files (devices, activities, settings, remote button maps, remote layouts),
 *     by inotify; the remote layouts only when their content differs
 *       -> HUB_EV_CONFIG_CHANGED, payload = {"files":["devices", ...]}
 *   - Firmware update state (the files update.sh writes in /tmp: inotify on a write, and once a
 *     second for the flag's removal and the time limits), baseline taken silently at start
 *       -> HUB_EV_UPDATE_STATE, payload = updating, update_state, update_run, update_target,
 *          update_error (the fields of the hub object; the MQTT sink republishes <base>/hub).
 *          update_run differs per apply, so two applies that fail the same way in a row are two
 *          changes even when this thread never saw the second one run.
 * Each event is emitted only when the content changed; fields that change on every report
 * (button counters, last-seen times, link counters, battery voltage) do not count as a change.
 * Baselines are taken once at start and never reset: a client that connects later gets the
 * current state from the snapshot, not from a replay.
 * Activity state and progress come from the orchestrator (activity_state, activity_progress).
 */
#include "state_watch.h"
#include "hub_events.h"
#include "config_store.h"
#include "http_api_ota.h"
#include "device_state.h"
#include "bt_route.h"
#include "http_util.h"
#include "remote_slots.h"
#include "cJSON.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/inotify.h>
#include <poll.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>
#include <sys/time.h>

#define LAYOUTS_NAME "web_remote_layouts.json"
#define BT_STATUS_DIR "/tmp"
#define BT_STATUS_NAME "hub_btstack_status.json"
#define RF_API_PORT 8092
#define WATCH_INTERVAL_US 1000000   /* without inotify: everything once a second */
#define BT_RECHECK_MS 5000          /* with inotify: the status file again at least this often */
#define UPDATE_RECHECK_MS 1000      /* the update state at least this often */

/* NULL when the file cannot be read; *missing then says whether it does not exist (ENOENT) */
static char *read_small_file(const char *path, size_t max_len, int *missing) {
    *missing = 0;
    FILE *f = fopen(path, "r");
    if (!f) {
        *missing = errno == ENOENT;
        return NULL;
    }
    char *buf = (char *)malloc(max_len + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, max_len, f);
    fclose(f);
    buf[n] = '\0';
    return buf;
}

static int rf_api_port(void) {
#ifdef TEST_HARNESS
    const char *p = getenv("HARMONY_TEST_RF_PORT"); /* a fake hub_rf in host tests */
    if (p && atoi(p) > 0) return atoi(p);
#endif
    return RF_API_PORT;
}

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* GET /api/rf/status from hub_rf; returns the parsed body or NULL. The whole request, connect to
 * last byte, takes at most 1.5 s (also for an answer that trickles in). */
cJSON *state_watch_fetch_rf_status(void) {
    long long deadline = now_ms() + 1500;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return NULL;
    struct timeval tv = { .tv_sec = 0, .tv_usec = 500000 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons((uint16_t)rf_api_port());
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
        close(s);
        return NULL;
    }
    static const char req[] = "GET /api/rf/status HTTP/1.1\r\nHost: 127.0.0.1:8092\r\nConnection: close\r\n\r\n";
    if (send(s, req, sizeof(req) - 1, MSG_NOSIGNAL) <= 0) {
        close(s);
        return NULL;
    }
    size_t cap = 16384, len = 0; /* the status of 6 slots */
    char *buf = (char *)malloc(cap + 1);
    if (!buf) {
        close(s);
        return NULL;
    }
    ssize_t n = 1;
    while (len < cap && n > 0) {
        long long left = deadline - now_ms();
        if (left <= 0) break;
        if (left > 500) left = 500;
        tv.tv_sec = 0;
        tv.tv_usec = (suseconds_t)(left * 1000);
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        n = recv(s, buf + len, cap - len, 0);
        if (n > 0) len += (size_t)n;
    }
    close(s);
    buf[len] = '\0';
    /* Only a 200 carries the status object; an error reply (e.g. while hub_rf restarts) must not
     * be pushed to the web UIs as remote status */
    if (strncmp(buf, "HTTP/1.1 200", 12) != 0 && strncmp(buf, "HTTP/1.0 200", 12) != 0) {
        free(buf);
        return NULL;
    }
    char *body = strstr(buf, "\r\n\r\n");
    cJSON *root = body ? cJSON_Parse(body + 4) : NULL;
    free(buf);
    return root;
}

/* Fingerprint of a status object without the fields that change on every report */
static char *fingerprint(const cJSON *obj, const char *const *drop_top, const char *const *drop_slot) {
    cJSON *copy = cJSON_Duplicate(obj, 1);
    if (!copy) return NULL;
    for (int i = 0; drop_top && drop_top[i]; i++) cJSON_DeleteItemFromObjectCaseSensitive(copy, drop_top[i]);
    cJSON *slots = cJSON_GetObjectItemCaseSensitive(copy, "slots");
    if (drop_slot && cJSON_IsArray(slots)) {
        cJSON *slot = NULL;
        cJSON_ArrayForEach(slot, slots) {
            for (int i = 0; drop_slot[i]; i++) cJSON_DeleteItemFromObjectCaseSensitive(slot, drop_slot[i]);
            cJSON *bat = cJSON_GetObjectItemCaseSensitive(slot, "battery");
            if (bat) cJSON_DeleteItemFromObjectCaseSensitive(bat, "voltage_mv");
        }
    }
    char *out = cJSON_PrintUnformatted(copy);
    cJSON_Delete(copy);
    return out;
}

/* Emit obj (ownership passes to the bus) if its fingerprint differs from *last (updated);
 * otherwise obj is freed. Returns 1 when emitted. */
static int emit_if_changed(cJSON *obj, hub_event_type_t type, char **last,
                           const char *const *drop_top, const char *const *drop_slot) {
    char *fp = fingerprint(obj, drop_top, drop_slot);
    if (!fp) {
        cJSON_Delete(obj);
        return 0;
    }
    if (*last && strcmp(*last, fp) == 0) {
        free(fp);
        cJSON_Delete(obj);
        return 0;
    }
    free(*last);
    *last = fp;
    hub_events_emit(type, obj);
    return 1;
}

typedef struct {
    const char *name;
    const char *path;
    time_t mtime;
    off_t size;
    int seen;
} watched_file_t;

static const watched_file_t k_watched_files[] = {
    { "devices", HARMONY_DEVICES_FILE, 0, 0, 0 },
    { "activities", HARMONY_ACTIVITIES_FILE, 0, 0, 0 },
    { "settings", HARMONY_SETTINGS_FILE, 0, 0, 0 },
    { "remote_map", HARMONY_DIR "/remote_slot1_map.json", 0, 0, 0 },
    { "remote_map", HARMONY_DIR "/remote_slot2_map.json", 0, 0, 0 },
    { "remote_map", HARMONY_DIR "/remote_slot3_map.json", 0, 0, 0 },
    { "remote_map", HARMONY_DIR "/remote_slot4_map.json", 0, 0, 0 },
    { "remote_map", HARMONY_DIR "/remote_slot5_map.json", 0, 0, 0 },
    { "remote_map", HARMONY_DIR "/remote_slot6_map.json", 0, 0, 0 },
    { "remote_layouts", HARMONY_DIR "/" LAYOUTS_NAME, 0, 0, 0 },
};
#define N_WATCHED_FILES (sizeof(k_watched_files) / sizeof(k_watched_files[0]))

cJSON *state_watch_config_mtimes(void) {
    cJSON *obj = cJSON_CreateObject();
    if (!obj) return NULL;
    for (size_t i = 0; i < N_WATCHED_FILES; i++) {
        struct stat st;
        double mt = (stat(k_watched_files[i].path, &st) == 0) ? (double)st.st_mtime : 0;
        cJSON *cur = cJSON_GetObjectItemCaseSensitive(obj, k_watched_files[i].name);
        if (cur) {
            if (mt > cur->valuedouble) cJSON_SetNumberValue(cur, mt);
        } else {
            cJSON_AddNumberToObject(obj, k_watched_files[i].name, mt);
        }
    }
    return obj;
}

static const char *const k_rf_drop_slot[] = { "link", NULL };
static char *g_last_rf = NULL;
static pthread_mutex_t g_rf_lock = PTHREAD_MUTEX_INITIALIZER;

int state_watch_offer_rf_status(cJSON *obj) {
    if (!obj) return 0;
    pthread_mutex_lock(&g_rf_lock);
    int emitted = emit_if_changed(obj, HUB_EV_RF_STATUS, &g_last_rf, NULL, k_rf_drop_slot);
    pthread_mutex_unlock(&g_rf_lock);
    return emitted;
}

void bt_status_strip_link(cJSON *bt) {
    /* each host's link_end and link_ms feed the device state (device_state_feed_bt_status), not
     * the API: a failed reconnect every few seconds would otherwise be a bt_status event each */
    cJSON *hh = NULL;
    cJSON_ArrayForEach(hh, cJSON_GetObjectItemCaseSensitive(bt, "hosts")) {
        cJSON_DeleteItemFromObjectCaseSensitive(hh, "link_end");
        cJSON_DeleteItemFromObjectCaseSensitive(hh, "link_ms");
    }
}

void bt_status_normalize(cJSON *bt) {
    if (!bt || !cJSON_IsObject(bt)) return;
    bt_status_strip_link(bt);
    if (!cJSON_GetObjectItem(bt, "ok")) cJSON_AddBoolToObject(bt, "ok", 1);
    if (!cJSON_GetObjectItem(bt, "running")) {
        int running = 1;
        const cJSON *pid = cJSON_GetObjectItem(bt, "pid");
        if (cJSON_IsNumber(pid) && pid->valueint > 0) {
            running = (kill((pid_t)pid->valueint, 0) == 0 || errno == EPERM);
        }
        cJSON_AddBoolToObject(bt, "running", running);
    }
    const cJSON *host = cJSON_GetObjectItem(bt, "host");
    if (!cJSON_GetObjectItem(bt, "connected")) {
        int connected = cJSON_IsTrue(cJSON_GetObjectItem(host, "connected"));
        const cJSON *h = NULL;
        cJSON_ArrayForEach(h, cJSON_GetObjectItem(bt, "hosts")) {
            if (cJSON_IsTrue(cJSON_GetObjectItem(h, "connected"))) connected = 1;
        }
        cJSON_AddBoolToObject(bt, "connected", connected);
    }
    if (!cJSON_GetObjectItem(bt, "pairing")) {
        cJSON_AddBoolToObject(bt, "pairing", cJSON_IsTrue(cJSON_GetObjectItem(host, "pairing")));
    }
}

static int s_inotify_fd = -1;

void state_watch_notify_config_changed(const char *name) {
    if (!name || s_inotify_fd >= 0) return;
    cJSON *changed = cJSON_CreateArray();
    if (!changed) return;
    cJSON_AddItemToArray(changed, cJSON_CreateString(name));
    cJSON *msg = cJSON_CreateObject();
    if (!msg) {
        cJSON_Delete(changed);
        return;
    }
    cJSON_AddItemToObject(msg, "files", changed);
    hub_events_emit(HUB_EV_CONFIG_CHANGED, msg);
}

/* The update state as in the hub object: emitted when it differs from the last one. The first
 * reading is the baseline (the snapshot and the first retained hub object carry it). Only this
 * thread calls it. */
static void check_update_state(void) {
    static char *last = NULL;
    cJSON *o = cJSON_CreateObject();
    if (!o) return;
    ota_update_state_fields(o);
    char *fp = cJSON_PrintUnformatted(o);
    if (!fp || (last && strcmp(last, fp) == 0)) {
        free(fp);
        cJSON_Delete(o);
        return;
    }
    int first = (last == NULL);
    free(last);
    last = fp;
    if (first) cJSON_Delete(o);
    else hub_events_emit(HUB_EV_UPDATE_STATE, o);
}

/* Whether the remote layouts differ from the last call (the first one takes the baseline): their
 * editors send the whole file back, often as it was. Only the watcher's thread calls it. */
static int remote_layouts_changed(void) {
    static uint32_t last_crc = 0;
    static size_t last_len = 0;
    int missing = 0;
    char *text = read_small_file(HARMONY_DIR "/" LAYOUTS_NAME, REMOTE_MAP_FILE_MAX, &missing);
    if (!text && !missing) return 1; /* unreadable for now: the clients read it themselves */
    size_t len = text ? strlen(text) : 0;
    uint32_t crc = crc32_simple((const unsigned char *)(text ? text : ""), len);
    free(text);
    int changed = len != last_len || crc != last_crc;
    last_len = len;
    last_crc = crc;
    return changed;
}

static void *state_watch_thread(void *arg) {
    (void)arg;
    static const char *const bt_drop[] = { "last_button", "last_seen", "updated", NULL };
    char *last_bt = NULL;
    int rf_baseline = 0;

    s_inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (s_inotify_fd >= 0) {
        inotify_add_watch(s_inotify_fd, HARMONY_CONFIG_DIR, IN_CLOSE_WRITE | IN_MOVED_TO | IN_ATTRIB);
        inotify_add_watch(s_inotify_fd, HARMONY_DIR, IN_CLOSE_WRITE | IN_MOVED_TO | IN_ATTRIB);
        inotify_add_watch(s_inotify_fd, BT_STATUS_DIR, IN_CLOSE_WRITE | IN_MOVED_TO);
    }

    check_update_state(); /* the baseline, before the first wait */
    remote_layouts_changed();
    int bt_due = 1;
    long long bt_last = 0;
    for (;;) {
        if (s_inotify_fd >= 0) {
            /* a write wakes it at once (update.sh's state file too); the timeout is the update
             * state recheck (and the RF baseline retry) */
            struct pollfd pfd = { s_inotify_fd, POLLIN, 0 };
            poll(&pfd, 1, UPDATE_RECHECK_MS);
            /* on the clock, not on a quiet poll: /tmp is written every few seconds
             * (network_monitor.sh), which would restart the wait forever */
            if (now_ms() - bt_last >= BT_RECHECK_MS) bt_due = 1;
        } else {
            // cppcheck-suppress invalidFunctionArg ; the C library takes a second and more
            usleep(WATCH_INTERVAL_US);
            bt_due = 1;
        }

        cJSON *changed = NULL;
        if (s_inotify_fd >= 0) {
            char ibuf[2048] __attribute__((aligned(__alignof__(struct inotify_event))));
            ssize_t len;
            while ((len = read(s_inotify_fd, ibuf, sizeof(ibuf))) > 0) {
                for (char *ptr = ibuf; ptr < ibuf + len; ) {
                    const struct inotify_event *ev = (const struct inotify_event *)ptr;
                    if (ev->len > 0) {
                        const char *name = NULL;
                        /* hub_btstack_status.json, or hub_btstack_status-<id>.json of another
                         * adapter's instance (bt_route.h) */
                        if (strcmp(ev->name, BT_STATUS_NAME) == 0 ||
                            (strncmp(ev->name, "hub_btstack_status-", 19) == 0 && strstr(ev->name, ".json"))) bt_due = 1;
                        else if (strcmp(ev->name, "devices.json") == 0) name = "devices";
                        else if (strcmp(ev->name, "activities.json") == 0) name = "activities";
                        else if (strcmp(ev->name, "settings.json") == 0) name = "settings";
                        else if (strncmp(ev->name, "remote_slot", 11) == 0 && ev->name[11] >= '1' &&
                                 ev->name[11] <= '6' && strcmp(ev->name + 12, "_map.json") == 0) name = "remote_map";
                        else if (strcmp(ev->name, LAYOUTS_NAME) == 0 && remote_layouts_changed()) name = "remote_layouts";
                        if (name) {
                            if (!changed) changed = cJSON_CreateArray();
                            int dup = 0;
                            cJSON *it = NULL;
                            cJSON_ArrayForEach(it, changed) {
                                if (cJSON_IsString(it) && strcmp(it->valuestring, name) == 0) dup = 1;
                            }
                            if (!dup) cJSON_AddItemToArray(changed, cJSON_CreateString(name));
                        }
                    }
                    ptr += sizeof(struct inotify_event) + ev->len;
                }
            }
        }

        if (bt_due) {
            bt_due = 0;
            bt_last = now_ms();
            int missing = 0;
            /* every adapter's hub_btstack in one object (bt_route_status_merged) */
            cJSON *bt = bt_route_status_merged(&missing);
            /* no file at all: hub_btstack has not written one, or it is gone; the bt_link
             * devices are then not seen (13.2). A file that is there but could not be read
             * (open error, no memory) feeds nothing, as a file that does not parse */
            /* while hub_btstack pushes its link events (bt_ack.c) they drive the bt_link
             * state and device_state ignores this feed; it counts for a hub_btstack that
             * sends none (an older one) */
            if (!bt && missing) device_state_feed_bt_status(NULL);
            if (bt) {
                /* the bt_link device state, also without a WebSocket or MQTT client (13.2) */
                device_state_feed_bt_status(bt);
                bt_status_normalize(bt); /* also catches hub_btstack dying with the file unchanged */
                emit_if_changed(bt, HUB_EV_BT_STATUS, &last_bt, bt_drop, NULL);
            }
        }

        /* RF status: one fetch at start so the snapshot is complete before hub_rf's first push
         * (hub_rf also pushes right after it starts); then pushes only */
        if (!rf_baseline) {
            pthread_mutex_lock(&g_rf_lock);
            int have = (g_last_rf != NULL);
            pthread_mutex_unlock(&g_rf_lock);
            if (have) {
                rf_baseline = 1;
            } else {
                cJSON *rf = state_watch_fetch_rf_status();
                if (rf) {
                    state_watch_offer_rf_status(rf);
                    rf_baseline = 1;
                }
            }
        }

        if (changed) {
            cJSON *msg = cJSON_CreateObject();
            cJSON_AddItemToObject(msg, "files", changed);
            hub_events_emit(HUB_EV_CONFIG_CHANGED, msg);
        }

        check_update_state();
    }
    return NULL;
}

int state_watch_start(void) {
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 128 * 1024);
    int rc = pthread_create(&th, &attr, state_watch_thread, NULL);
    pthread_attr_destroy(&attr);
    return rc == 0 ? 0 : -1;
}
