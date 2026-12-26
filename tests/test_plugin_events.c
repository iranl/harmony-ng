/*
 * The sender of payload/source/plugin_events.c on real sockets, with a stand-in for the event bus, the
 * plugin manager and the device list (the rules of who gets what: test_plugin_events.py, on hub_daemon):
 *  - an event of 4095 bytes goes out, one of 4096 does not
 *  - a report about 40 devices reaches a plugin that reads, though only about 25 events can wait
 *  - a plugin that reads nothing holds up neither the others nor the events after it, and gets events
 *    again once it reads
 *  - one that reads slowly is waited for 500 ms per event of the bus, not for each of its 200 devices
 *  - without memory for the data no event goes out
 *
 * Build: see tests/suite.d/27-plugins.sh
 */
#include "cJSON.h"
#include "device_command.h"
#include "hub_events.h"
#include "net_device.h"
#include "plugin_events.h"
#include "plugin_mgr.h"
#include "resource_cache.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define DEVICES 40

static int s_failures;
#define CHECK(cond, ...) do { \
    printf(cond ? "  ok   " : "  FAIL "); \
    printf(__VA_ARGS__); \
    printf("\n"); \
    if (!(cond)) s_failures++; \
} while (0)

/* ---- the daemon around it ---- */

static hub_event_sink_fn s_sink;
static const char *s_takers[2]; /* both take everything; read on the sender's thread */
static int s_no_memory;         /* the sender's next allocation after the takers fails */
static __thread int s_fail_next;

static void *test_malloc(size_t n) {
    if (!s_fail_next) return malloc(n);
    s_fail_next = 0;
    return NULL;
}

int hub_events_subscribe(hub_event_sink_fn fn, void *user) {
    (void)user;
    s_sink = fn;
    return 0;
}

void dcmd_set_sent_listener(dcmd_sent_fn fn, int (*wanted)(void)) {
    (void)fn;
    (void)wanted;
}

static void takers(const char *a, const char *b) {
    __atomic_store_n(&s_takers[0], a, __ATOMIC_RELEASE);
    __atomic_store_n(&s_takers[1], b, __ATOMIC_RELEASE);
}

const char *plugin_mgr_event_name(plugin_event_t ev) {
    return ev == PLUGIN_EV_DEVICE_STATE ? "device_state" : "config_changed";
}

int plugin_mgr_event_wanted(plugin_event_t ev) {
    (void)ev;
    return 1;
}

int plugin_mgr_event_takers(plugin_event_t ev, plugin_taker_t *out) {
    int n = 0;
    (void)ev;
    for (int i = 0; i < 2; i++) {
        const char *id = __atomic_load_n(&s_takers[i], __ATOMIC_ACQUIRE);
        if (!id) continue;
        memset(&out[n], 0, sizeof(out[n]));
        snprintf(out[n].id, sizeof(out[n].id), "%s", id);
        out[n++].all = 1;
    }
    s_fail_next = __atomic_exchange_n(&s_no_memory, 0, __ATOMIC_ACQ_REL);
    return n;
}

int plugin_mgr_is_running(const char *plugin_id) {
    (void)plugin_id;
    return 1;
}

const cJSON *get_device_list_acquire(struct cfg_snap **snap) {
    *snap = NULL;
    return NULL;
}

void release_device_list(struct cfg_snap **snap) { (void)snap; }

/* ---- plugins ---- */

static int plugin_socket(const char *id) {
    struct sockaddr_un sun = {.sun_family = AF_UNIX};
    struct timeval tv = {.tv_sec = 2};
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s/%s.sock", HARMONY_PLUGINS_RUN_DIR, id);
    unlink(sun.sun_path);
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0 || bind(fd, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
        perror("plugin socket");
        exit(2);
    }
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

/* Reads until a config_changed comes, or nothing for 2 s; returns the device_state events before it */
typedef struct {
    int fd, states, ended;
    int each_ms; /* what it does with an event takes this long, 0: 1 ms */
    size_t last_len;
} reader_t;

static void *reader(void *arg) {
    reader_t *r = arg;
    char buf[8192];
    ssize_t n;
    r->states = r->ended = 0;
    while (!r->ended && (n = recv(r->fd, buf, sizeof(buf) - 1, 0)) > 0) {
        buf[n] = '\0';
        r->last_len = (size_t)n;
        if (strstr(buf, "\"event\":\"config_changed\"")) r->ended = 1;
        else r->states++;
        usleep(r->each_ms ? r->each_ms * 1000 : 1000); /* it does something with it */
    }
    return NULL;
}

static void drain(int fd) {
    char buf[8192];
    while (recv(fd, buf, sizeof(buf), MSG_DONTWAIT) >= 0) {}
}

static void emit(hub_event_type_t type, cJSON *payload) {
    hub_event_t ev = {.type = type, .payload = payload};
    s_sink(&ev, NULL);
    cJSON_Delete(payload);
}

static void emit_config(size_t pad) {
    cJSON *p = cJSON_CreateObject();
    char *text = calloc(1, pad + 1);
    memset(text, 'x', pad);
    cJSON_AddStringToObject(p, "pad", text);
    free(text);
    emit(HUB_EV_CONFIG_CHANGED, p);
}

static void emit_states_of(int devices) {
    cJSON *p = cJSON_CreateObject(), *list = cJSON_AddArrayToObject(p, "devices");
    char id[16];
    for (int i = 0; i < devices; i++) {
        cJSON *d = cJSON_CreateObject();
        snprintf(id, sizeof(id), "%d", i);
        cJSON_AddStringToObject(d, "device", id);
        cJSON_AddStringToObject(d, "power", "on");
        cJSON_AddItemToArray(list, d);
    }
    emit(HUB_EV_DEVICE_STATE, p);
}

static void emit_states(void) { emit_states_of(DEVICES); }

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* n reports about all devices and the event that ends the reader's round; its states */
static int round_of(reader_t *r, int n) {
    pthread_t t;
    pthread_create(&t, NULL, reader, r);
    for (int i = 0; i < n; i++) emit_states();
    emit_config(1);
    pthread_join(t, NULL);
    return r->states;
}

int main(void) {
    printf("[-] The sender of the plugins' events\n");
    cJSON_InitHooks(&(cJSON_Hooks){.malloc_fn = test_malloc, .free_fn = free});
    mkdir(HARMONY_PLUGINS_RUN_DIR, 0700);
    reader_t reads = {.fd = plugin_socket("reads")};
    int deaf = plugin_socket("deaf");
    CHECK(plugin_events_init() == 0 && s_sink, "it listens to the bus");

    takers("reads", NULL);
    const size_t frame = strlen("{\"event\":\"config_changed\",\"data\":{\"pad\":\"\"}}");
    char buf[8192];
    emit_config(4096 - frame);
    emit_config(4095 - frame);
    ssize_t n = recv(reads.fd, buf, sizeof(buf), 0);
    CHECK(n == 4095, "4096 bytes are dropped, 4095 go out (%d)", (int)n);

    __atomic_store_n(&s_no_memory, 1, __ATOMIC_RELEASE);
    emit_config(1);
    emit_config(2);
    n = recv(reads.fd, buf, sizeof(buf), 0);
    CHECK(n == (int)frame + 2 && !__atomic_load_n(&s_no_memory, __ATOMIC_ACQUIRE),
          "no memory for the data: no event, and the next one goes out (%d)", (int)n);

    /* a busy machine can take the reader's CPU for longer than the sender waits: three tries */
    int got = 0;
    for (int i = 0; i < 3 && got != DEVICES; i++) got = round_of(&reads, 1);
    CHECK(got == DEVICES, "a report about %d devices reaches a plugin that reads (%d)", DEVICES, got);

    /* the deaf one first: when the reader has the last event, everything is done */
    takers("deaf", "reads");
    got = 0;
    for (int i = 0; i < 3 && got != DEVICES; i++) got = round_of(&reads, 1);
    CHECK(got == DEVICES, "also beside one that reads nothing (%d)", got);

    /* waited for each time it would hold them up for 10 s */
    double t0 = now_s();
    round_of(&reads, 20);
    CHECK(reads.ended && now_s() - t0 < 5, "one that reads nothing is waited for once (%.2f s)", now_s() - t0);

    takers("deaf", NULL);
    drain(deaf);
    reads.fd = deaf;
    got = 0;
    for (int i = 0; i < 3 && got != DEVICES; i++) got = round_of(&reads, 1);
    CHECK(got == DEVICES, "it gets everything again once it reads (%d)", got);

    /* it reads one in 20 ms, so it is never taken for one that does not read: 200 devices would take 3.5 s */
    pthread_t t;
    reader_t slow = {.fd = deaf, .each_ms = 20};
    reads.fd = plugin_socket("reads");
    takers("deaf", "reads");
    pthread_create(&t, NULL, reader, &slow);
    t0 = now_s();
    pthread_t t2;
    pthread_create(&t2, NULL, reader, &reads);
    emit_states_of(200);
    emit_config(1);
    pthread_join(t2, NULL);
    double took = now_s() - t0;
    pthread_join(t, NULL);
    CHECK(reads.ended && took < 2, "one that reads slowly holds up the others for 500 ms per event (%.2f s)", took);
    CHECK(slow.states > 25 && slow.states < 200, "it gets what it could read in that time (%d)", slow.states);

    /* the end does not wait for what is queued */
    takers("deaf", NULL);
    for (int i = 0; i < 20; i++) emit_states();
    t0 = now_s();
    plugin_events_shutdown();
    CHECK(now_s() - t0 < 3, "the end does not wait for what is queued (%.2f s)", now_s() - t0);

    unlink(HARMONY_PLUGINS_RUN_DIR "/reads.sock");
    unlink(HARMONY_PLUGINS_RUN_DIR "/deaf.sock");
    rmdir(HARMONY_PLUGINS_RUN_DIR);
    printf("%s test_plugin_events.c: %d failure(s)\n", s_failures ? "[-]" : "[+]", s_failures);
    return s_failures != 0;
}
