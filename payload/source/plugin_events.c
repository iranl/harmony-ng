/* Events from the Hub to its plugins, see plugin_events.h */
#include "plugin_events.h"

#include "cJSON.h"
#include "config_sanitize.h"
#include "device_command.h"
#include "hub_events.h"
#include "net_device.h"
#include "plugin_mgr.h"
#include "resource_cache.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

/* A plugin reads into a buffer of 4 KB with a zero at its end */
#define EVENT_MAX_BYTES 4095
/* What may wait at one plugin: SO_SNDBUF counts a datagram with the kernel's own overhead and doubles
 * the number, so this is about 25 short events, or 13 device_state. init.sh lets 64 datagrams wait at
 * a socket: the rest is for commands. Where the system allows fewer than ROOMY_QLEN (another box than
 * the Hub), the smallest buffer that still takes one event of full length. */
#define SEND_BUFFER 8192
#define SEND_BUFFER_SMALL 2304
#define ROOMY_QLEN 48
/* A burst (one report about 30 devices) is longer than that, and a plugin that reads needs a moment on
 * the Hub's one CPU: the thread waits this long for room, once per plugin that does not read at all,
 * and for all plugins together at most WAIT_TOTAL_MS per event of the bus. */
#define WAIT_MS 50
#define WAIT_TOTAL_MS 500
#define LOG_GAP_S 10 /* one line about dropped events in this time, per plugin */
#define RING 64

typedef struct {
    plugin_event_t ev;
    cJSON *data; /* the event's "data", as every plugin gets it */
    cJSON *note; /* HUB_EVENT_NOTE of the bus event, or NULL */
} item_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER; /* everything here; nothing else is locked under it */
static pthread_cond_t s_more = PTHREAD_COND_INITIALIZER;
static item_t s_ring[RING];
static unsigned s_head, s_count, s_lost;
static pthread_t s_thread;
static int s_running, s_stop;

/* The thread's own from here on: one socket per plugin */
static struct {
    char id[64];
    int fd;
    int stuck;        /* it did not read within WAIT_MS: no more waiting until it does */
    unsigned dropped; /* since the last line */
    time_t logged;    /* monotonic seconds; 0: never */
} s_out[PLUGIN_TAKERS_MAX];
static int s_wait_left_ms; /* of WAIT_TOTAL_MS, for the event being delivered */

static time_t mono_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + 1; /* never 0 */
}

static int send_buffer(void) {
    int qlen = 0;
    FILE *f = fopen("/proc/sys/net/unix/max_dgram_qlen", "r");
    if (f) {
        if (fscanf(f, "%d", &qlen) != 1) qlen = 0;
        fclose(f);
    }
    return qlen >= ROOMY_QLEN ? SEND_BUFFER : SEND_BUFFER_SMALL;
}

/* The plugin's entry of s_out: its own, a free one, or that of a plugin that takes no events now */
static int out_slot(const char *id) {
    int at = -1;
    for (int i = 0; i < PLUGIN_TAKERS_MAX; i++) {
        if (strcmp(s_out[i].id, id) == 0) return i;
        if (at < 0 && !s_out[i].id[0]) at = i;
    }
    for (int i = 0; at < 0 && i < PLUGIN_TAKERS_MAX; i++)
        if (!plugin_mgr_is_running(s_out[i].id)) at = i;
    if (at < 0) return -1;
    if (s_out[at].id[0]) close(s_out[at].fd);
    memset(&s_out[at], 0, sizeof(s_out[at]));
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    int size = send_buffer();
    if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)) != 0) {
        close(fd); /* without the limit events could take the commands' room */
        return -1;
    }
    s_out[at].fd = fd;
    snprintf(s_out[at].id, sizeof(s_out[at].id), "%s", id);
    return at;
}

static void dropped(int slot, plugin_event_t ev, const char *why) {
    time_t now = mono_s();
    s_out[slot].dropped++;
    if (s_out[slot].logged && now - s_out[slot].logged < LOG_GAP_S) return;
    printf("[!] Plugin '%s': %u event(s) not sent (%s: %s)\n", s_out[slot].id, s_out[slot].dropped,
           plugin_mgr_event_name(ev), why);
    fflush(stdout);
    s_out[slot].dropped = 0;
    s_out[slot].logged = now;
}

/* 1 when the plugin read some of what waits for it */
static int wait_for_room(int slot) {
    struct timespec a, b;
    struct pollfd p = {.fd = s_out[slot].fd, .events = POLLOUT};
    int ms = s_wait_left_ms < WAIT_MS ? s_wait_left_ms : WAIT_MS;
    if (s_out[slot].stuck || ms <= 0) return 0;
    clock_gettime(CLOCK_MONOTONIC, &a);
    int r = poll(&p, 1, ms);
    clock_gettime(CLOCK_MONOTONIC, &b);
    s_wait_left_ms -= (int)((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000) + 1;
    s_out[slot].stuck = r <= 0 && ms == WAIT_MS;
    return r > 0;
}

/* 0: sent, or the plugin has no socket yet or no more (it reads the state when it starts); -1: no room */
static int send_text(int slot, const char *text, size_t len) {
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s/%s.sock", HARMONY_PLUGINS_RUN_DIR, s_out[slot].id);
    if (sendto(s_out[slot].fd, text, len, MSG_DONTWAIT | MSG_NOSIGNAL, (struct sockaddr *)&sun, sizeof(sun)) >= 0) {
        s_out[slot].stuck = 0;
        return 0;
    }
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS ? -1 : 0;
}

/* Sends {"event", "data"} to the plugin and deletes data */
static void send_event(const char *plugin_id, plugin_event_t ev, cJSON *data) {
    if (!data) return; /* no memory: no event rather than one that says nothing */
    cJSON *msg = cJSON_CreateObject();
    cJSON_AddStringToObject(msg, "event", plugin_mgr_event_name(ev));
    if (!cJSON_AddItemToObject(msg, "data", data)) cJSON_Delete(data);
    char *text = msg ? cJSON_PrintUnformatted(msg) : NULL;
    cJSON_Delete(msg);
    int slot = text ? out_slot(plugin_id) : -1;
    if (slot >= 0) {
        size_t len = strlen(text);
        if (len > EVENT_MAX_BYTES) dropped(slot, ev, "longer than 4095 bytes");
        else if (send_text(slot, text, len) != 0 && (!wait_for_room(slot) || send_text(slot, text, len) != 0))
            dropped(slot, ev, "too many wait at the plugin");
    }
    free(text);
}

static const cJSON *device_by_id(const cJSON *devices, const char *id) {
    const cJSON *d;
    cJSON_ArrayForEach(d, devices) {
        const char *did = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(d, "id"));
        if (did && strcmp(did, id) == 0) return d;
    }
    return NULL;
}

/* 1 when the device belongs to the plugin: it names it, or one of its commands goes to it */
static int is_own_device(const cJSON *dev, const char *plugin_id) {
    char pid[64];
    if (!dev) return 0;
    if (device_has_plugin_id(dev, plugin_id)) return 1;
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *tr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "transport"));
        if (tr && tr[0] && strcasecmp(tr, "plugin") != 0) continue; /* goes elsewhere */
        if (device_command_plugin_id(NULL, c, pid, sizeof(pid)) && strcmp(pid, plugin_id) == 0) return 1;
    }
    return 0;
}

/* The devices of the plugin that dev is linked to, NULL when there are none */
static cJSON *linked_to(const cJSON *devices, const cJSON *dev, const char *plugin_id) {
    cJSON *own = NULL;
    const cJSON *l;
    cJSON_ArrayForEach(l, cJSON_GetObjectItemCaseSensitive(dev, "linkedDevices")) {
        const char *id = cJSON_GetStringValue(l);
        if (!id || !is_own_device(device_by_id(devices, id), plugin_id)) continue;
        if (!own) own = cJSON_CreateArray();
        cJSON_AddItemToArray(own, cJSON_CreateString(id));
    }
    return own;
}

/* 1 when the plugin gets events of this device; *linked: what goes into "linkedTo" (the caller's) */
static int device_concerns(const cJSON *devices, const char *device, const plugin_taker_t *to, cJSON **linked) {
    const cJSON *dev = device_by_id(devices, device);
    *linked = linked_to(devices, dev, to->id);
    return to->all || *linked || is_own_device(dev, to->id);
}

/* One datagram per device: a snapshot of many devices would not fit, and each has its own takers */
static void deliver_device_state(const item_t *it, const cJSON *devices, const plugin_taker_t *to, int n) {
    const cJSON *entry, *f;
    const cJSON *own = cJSON_GetObjectItemCaseSensitive(it->note, "own");
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(it->data, "devices")) {
        const char *device = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "device"));
        if (!device) continue;
        const char *reporter = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(own, device));
        for (int i = 0; i < n; i++) {
            cJSON *linked;
            if (reporter && strcmp(reporter, to[i].id) == 0) continue; /* no echo */
            if (!device_concerns(devices, device, &to[i], &linked)) continue;
            cJSON *data = cJSON_CreateObject(), *one = cJSON_Duplicate(entry, 1);
            if (linked && !cJSON_AddItemToObject(one, "linkedTo", linked)) cJSON_Delete(linked);
            cJSON_ArrayForEach(f, it->data) {
                if (strcmp(f->string, "devices") != 0) cJSON_AddItemToObject(data, f->string, cJSON_Duplicate(f, 1));
            }
            cJSON_AddItemToArray(cJSON_AddArrayToObject(data, "devices"), one);
            send_event(to[i].id, it->ev, data);
        }
    }
}

static void deliver_command_sent(const item_t *it, const cJSON *devices, const plugin_taker_t *to, int n) {
    const char *device = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it->data, "device"));
    const char *went_to = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it->data, "plugin"));
    for (int i = 0; device && i < n; i++) {
        cJSON *linked;
        if (went_to && strcmp(went_to, to[i].id) == 0) continue; /* no echo */
        if (!device_concerns(devices, device, &to[i], &linked)) continue;
        cJSON *data = cJSON_Duplicate(it->data, 1);
        if (linked && !cJSON_AddItemToObject(data, "linkedTo", linked)) cJSON_Delete(linked);
        send_event(to[i].id, it->ev, data);
    }
}

static void deliver(const item_t *it) {
    plugin_taker_t to[PLUGIN_TAKERS_MAX];
    int n = plugin_mgr_event_takers(it->ev, to);
    if (n == 0) return;
    s_wait_left_ms = WAIT_TOTAL_MS;
    if (it->ev != PLUGIN_EV_DEVICE_STATE && it->ev != PLUGIN_EV_COMMAND_SENT) {
        for (int i = 0; i < n; i++) send_event(to[i].id, it->ev, cJSON_Duplicate(it->data, 1));
        return;
    }
    struct cfg_snap *snap = NULL;
    const cJSON *devices = cJSON_GetObjectItemCaseSensitive(get_device_list_acquire(&snap), "devices");
    if (it->ev == PLUGIN_EV_DEVICE_STATE) deliver_device_state(it, devices, to, n);
    else deliver_command_sent(it, devices, to, n);
    release_device_list(&snap);
}

static void item_free(item_t *it) {
    cJSON_Delete(it->data);
    cJSON_Delete(it->note);
    memset(it, 0, sizeof(*it));
}

static void *events_thread(void *arg) {
    time_t logged = 0;
    (void)arg;
    pthread_mutex_lock(&s_lock);
    while (!s_stop) {
        if (s_count == 0) {
            pthread_cond_wait(&s_more, &s_lock);
            continue;
        }
        item_t it = s_ring[s_head];
        memset(&s_ring[s_head], 0, sizeof(s_ring[s_head]));
        s_head = (s_head + 1) % RING;
        s_count--;
        unsigned lost = 0;
        if (s_lost && (!logged || mono_s() - logged >= LOG_GAP_S)) {
            lost = s_lost;
            s_lost = 0;
            logged = mono_s();
        }
        pthread_mutex_unlock(&s_lock);
        if (lost) {
            printf("[!] Plugin events: %u dropped, too many at once\n", lost);
            fflush(stdout);
        }
        deliver(&it);
        item_free(&it);
        pthread_mutex_lock(&s_lock);
    }
    pthread_mutex_unlock(&s_lock);
    return NULL;
}

static int thread_start_locked(void) {
    pthread_attr_t attr;
    if (s_running) return 1;
    if (s_stop) return 0;
    pthread_attr_init(&attr);
    /* get_device_list_acquire() can read devices.json here, as on the other threads of this size */
    pthread_attr_setstacksize(&attr, 256 * 1024);
    s_running = pthread_create(&s_thread, &attr, events_thread, NULL) == 0;
    pthread_attr_destroy(&attr);
    if (!s_running) fprintf(stderr, "[!] Plugin events: no thread, events are lost\n");
    return s_running;
}

/* Takes data and note. Never waits: the oldest event goes when there is no room. */
static void queue(plugin_event_t ev, cJSON *data, cJSON *note) {
    item_t it = {ev, data, note}, old = {0};
    pthread_mutex_lock(&s_lock);
    if (data && thread_start_locked()) {
        if (s_count == RING) {
            old = s_ring[s_head];
            s_head = (s_head + 1) % RING;
            s_count--;
            s_lost++;
        }
        s_ring[(s_head + s_count++) % RING] = it;
        memset(&it, 0, sizeof(it));
        pthread_cond_signal(&s_more);
    }
    pthread_mutex_unlock(&s_lock);
    item_free(&old);
    item_free(&it);
}

static void bus_sink(const hub_event_t *e, void *user) {
    plugin_event_t ev = e->type == HUB_EV_CONFIG_CHANGED ? PLUGIN_EV_CONFIG_CHANGED :
                        e->type == HUB_EV_ACTIVITY_STATE ? PLUGIN_EV_ACTIVITY_STATE :
                        e->type == HUB_EV_DEVICE_STATE ? PLUGIN_EV_DEVICE_STATE : PLUGIN_EV_COUNT;
    (void)user;
    if (ev == PLUGIN_EV_COUNT || !plugin_mgr_event_wanted(ev)) return;
    queue(ev, cJSON_Duplicate(e->payload, 1), e->hub ? cJSON_Duplicate(e->hub, 1) : NULL);
}

static int command_wanted(void) {
    return plugin_mgr_event_wanted(PLUGIN_EV_COMMAND_SENT);
}

static void command_sent(cJSON *data) {
    queue(PLUGIN_EV_COMMAND_SENT, data, NULL);
}

int plugin_events_init(void) {
    dcmd_set_sent_listener(command_sent, command_wanted);
    return hub_events_subscribe(bus_sink, NULL);
}

void plugin_events_shutdown(void) {
    pthread_mutex_lock(&s_lock);
    int running = s_running;
    s_stop = 1;
    pthread_cond_signal(&s_more);
    pthread_mutex_unlock(&s_lock);
    if (running) pthread_join(s_thread, NULL);
    pthread_mutex_lock(&s_lock);
    s_running = 0;
    while (s_count > 0) {
        item_free(&s_ring[s_head]);
        s_head = (s_head + 1) % RING;
        s_count--;
    }
    pthread_mutex_unlock(&s_lock);
    for (int i = 0; i < PLUGIN_TAKERS_MAX; i++) {
        if (s_out[i].id[0]) close(s_out[i].fd);
        memset(&s_out[i], 0, sizeof(s_out[i]));
    }
}
