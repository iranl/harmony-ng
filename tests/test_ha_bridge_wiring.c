/*
 * The write gate (config_store.c, docs/API.md 12.1) and the daemon's hooks for the Home Assistant
 * bridge (ha_bridge_daemon.c), with the real files and stubs for the rest of the daemon (second
 * review of #423: two rules no other test held):
 *  - config_store_lock_for_write() looks at the gate again once it has the lock: a gate that goes
 *    up between the first look and the lock makes it answer -1 with the lock free again;
 *  - the daemon hands the bridge the gated lock (config_store_lock_for_write), which the forget
 *    takes: a forget while a catalog is applied is refused (409), not run on a stale copy.
 *  - hub_rf gets each change of "connected" and of a Home Assistant device's state, and all of
 *    them at start and after a post that failed (docs/HARMONY_RF_PROTOCOL.md 5.3), from a thread of
 *    its own: a hub_rf that answers slowly holds up nobody else.
 * Built by tests/suite.d/17-ha-bridge.sh.
 */
#include <stdio.h>
#include <string.h>
#include "config_store.h"
#include "ha_bridge.h"
#include "bt_migrate.h"
#include "config_sanitize.h"
#include "http_util.h"
#include "http_api_devices.h"
#include "hub_events.h"
#include "state_watch.h"
#include "ws_server.h"
#include "cJSON.h"

#include <pthread.h>
#include <time.h>
#include <unistd.h>

static int g_failures;
#define CHECK(cond, msg) do { if (!(cond)) { g_failures++; printf("  FAIL %s (line %d)\n", msg, __LINE__); } \
                              else printf("  PASS %s\n", msg); } while (0)

/* ---- stubs for what the two files call outside themselves ---- */
int g_dry_run;
int g_log_level;
void bt_migrate_legacy_state(const char *harmony_dir, bt_migrate_log_fn log_fn) { (void)harmony_dir; (void)log_fn; }
void sanitize_devices_json(cJSON *root) { (void)root; }
int input_targets_valid(const cJSON *targets) { (void)targets; return 0; }
int input_index(const cJSON *profile, const char *name) { (void)profile; (void)name; return -1; }
int device_state_source(const cJSON *dev, state_probe_t *target, char *why, size_t why_sz) {
    (void)dev; (void)target; (void)why; (void)why_sz;
    return 0;
}
const char *device_inputs_find(const cJSON *dev, const char *name) { (void)dev; (void)name; return NULL; }
int sanitize_devices_json_changed(cJSON *root) { (void)root; return 0; }
void sanitize_activities_json(cJSON *root) { (void)root; }
int sanitize_activities_json_changed(cJSON *root) { (void)root; return 0; }
int config_sequence_problem(const cJSON *s, const char *q, char *why, size_t n) { (void)s; (void)q; (void)why; (void)n; return 0; }
void state_watch_notify_config_changed(const char *name) { (void)name; }
char *read_file_text_alloc(const char *path, size_t max_sz, size_t *out_len) {
    (void)path; (void)max_sz;
    if (out_len) *out_len = 0;
    return NULL;
}
int remote_maps_drop_section(const char *section, const char *id) { (void)section; (void)id; return 0; }
int http_auth_is_enabled(void) { return 1; }
static int g_events;
void hub_events_emit(hub_event_type_t type, cJSON *payload) { (void)type; g_events++; cJSON_Delete(payload); }
/* hub_rf's loopback route of the bridge's state (docs/HARMONY_RF_PROTOCOL.md 5.3) */
static pthread_mutex_t g_rf_mu = PTHREAD_MUTEX_INITIALIZER; /* the posts come from the bridge's thread */
static volatile int g_rf_posts, g_rf_answer = 200, g_rf_delay_ms;
static char g_rf_path[64], g_rf_body[8192];
static volatile int g_rf_state_posts;
static size_t g_rf_longest;
static char g_rf_states[32768]; /* the bodies of POST /api/rf/ha-state, one after another */
int hub_rf_request(const char *method, const char *path, const char *body) {
    (void)method;
    if (g_rf_delay_ms) usleep((useconds_t)g_rf_delay_ms * 1000);
    pthread_mutex_lock(&g_rf_mu);
    snprintf(g_rf_path, sizeof(g_rf_path), "%s", path ? path : "");
    snprintf(g_rf_body, sizeof(g_rf_body), "%s", body ? body : "");
    if (path && strcmp(path, "/api/rf/ha-state") == 0) {
        g_rf_state_posts++;
        if (strlen(g_rf_body) > g_rf_longest) g_rf_longest = strlen(g_rf_body);
        cJSON *j = cJSON_Parse(g_rf_body); /* every post is whole JSON on its own */
        if (!cJSON_IsArray(cJSON_GetObjectItem(j, "devices"))) g_failures++;
        cJSON_Delete(j);
        strncat(g_rf_states, g_rf_body, sizeof(g_rf_states) - strlen(g_rf_states) - 1);
    }
    g_rf_posts++;
    int answer = g_rf_answer;
    pthread_mutex_unlock(&g_rf_mu);
    return answer;
}
/* device_state.c: the states of the devices, which the bridge passes on to hub_rf */
static void (*g_state_listener)(const cJSON *payload);
void device_state_set_listener(void (*fn)(const cJSON *payload)) { g_state_listener = fn; }
static int g_entries; /* Home Assistant devices in the table */
cJSON *device_state_entries(const char *device_id) {
    (void)device_id;
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < g_entries; i++) {
        char t[320];
        snprintf(t, sizeof(t), "{\"device\":\"%d\",\"source\":\"ha\",\"available\":true,\"power\":\"on\",\"level\":null,"
                 "\"volume\":0.25,\"muted\":false,\"input\":\"HDMI 1\",\"lastChanged\":\"x\"}", 10 + i);
        cJSON_AddItemToArray(a, cJSON_Parse(t));
    }
    cJSON_AddItemToArray(a, cJSON_Parse("{\"device\":\"1\",\"source\":\"bt_link\",\"available\":true,\"power\":\"on\"}"));
    return a;
}
unsigned int ws_client_gen(int client_fd) { (void)client_fd; return 0; }
void ws_close_client(int client_fd, unsigned int gen, int code) { (void)client_fd; (void)gen; (void)code; }
int ws_get_client_role(int client_fd) { (void)client_fd; return 0; }
int ws_send_text(int client_fd, const char *text) { (void)client_fd; (void)text; return 0; }
void ws_set_client_ping_interval(int client_fd, unsigned int gen, int secs) { (void)client_fd; (void)gen; (void)secs; }

static ha_bridge_hooks_t g_hooks;
static int g_hooks_set;
void ha_bridge_set_hooks(const ha_bridge_hooks_t *h) { g_hooks = *h; g_hooks_set = 1; }
void ha_bridge_set_state_path(const char *path) { (void)path; }
int ha_bridge_init(void) { return 0; }
static volatile int g_connected;
int ha_bridge_current(int *fd, unsigned int *gen) {
    (void)fd; (void)gen;
    return g_connected;
}
int ha_bridge_applying(void) { return 0; }

/* ---- the gate ---- */
static int g_gate_calls;
static int gate_no_then_yes(void) { return g_gate_calls++ >= 1; } /* not busy, then busy */
static int gate_never(void) { return 0; }
static int gate_always(void) { return 1; }

/* gives up after about a second (500 looks of 2 ms) instead of waiting for ever */
static int g_looks;
static int gate_after_a_while(void) { return ++g_looks > 500; }

static void *try_from_other_thread(void *arg) {
    int *got = arg;
    *got = config_store_lock_for_write() == 0;
    if (*got) config_store_unlock();
    return NULL;
}

static int free_for_another_thread(void) {
    int got = 0;
    pthread_t t;
    pthread_create(&t, NULL, try_from_other_thread, &got);
    pthread_join(t, NULL);
    return got;
}

static void test_gate(void) {
    config_store_set_write_gate(gate_never);
    CHECK(config_store_lock_for_write() == 0, "no catalog: the writer gets the lock");
    config_store_unlock();

    config_store_set_write_gate(gate_always);
    CHECK(config_store_lock_for_write() == -1, "a catalog applied: refused at once");

    /* the gate goes up between the first look and the lock: the second look refuses */
    g_gate_calls = 0;
    config_store_set_write_gate(gate_no_then_yes);
    int rc = config_store_lock_for_write();
    CHECK(rc == -1 && g_gate_calls == 2, "the gate went up after the first look: refused after the lock");
    if (rc == 0) config_store_unlock();
    g_looks = 0;
    config_store_set_write_gate(gate_after_a_while);
    CHECK(free_for_another_thread(), "... and the lock is free again");
    config_store_set_write_gate(NULL);
}

static void test_daemon_hooks(void) {
    ha_bridge_daemon_init();
    CHECK(g_hooks_set, "the daemon sets the bridge's hooks");
    CHECK(g_hooks.lock_for_write == config_store_lock_for_write,
          "the forget gets the gated lock (config_store_lock_for_write)");
    CHECK(g_hooks.lock == config_store_lock && g_hooks.unlock == config_store_unlock, "the plain lock and the unlock");
    CHECK(g_hooks.save_devices_gated == config_store_save_devices_ha_gated, "the catalog's gated save");
    config_store_set_write_gate(NULL);
}

static void emit_connected(int connected) {
    g_connected = connected;
    cJSON *st = cJSON_CreateObject();
    cJSON_AddBoolToObject(st, "connected", connected);
    cJSON_AddNumberToObject(st, "devices", 3);
    g_hooks.emit(st);
}

static void rf_forget(void) {
    pthread_mutex_lock(&g_rf_mu);
    g_rf_posts = g_rf_state_posts = 0;
    g_rf_longest = 0;
    g_rf_states[0] = '\0';
    pthread_mutex_unlock(&g_rf_mu);
}

/* The main loop's passes until n posts came, for up to 7 s (a failed post is tried again after
 * 5 s), then a little longer for one too many. Returns whether there are n. */
static int posts_are(int n) {
    for (int i = 0; i < 700 && g_rf_posts < n; i++) {
        ha_bridge_daemon_tick();
        usleep(10000);
    }
    for (int i = 0; i < 10; i++) {
        ha_bridge_daemon_tick();
        usleep(10000);
    }
    return g_rf_posts == n;
}

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* a hub_daemon that starts posts "connected" and every state once */
static void test_rf_start(void) {
    rf_forget();
    g_entries = 2;
    g_connected = 0;
    CHECK(posts_are(2) && g_rf_state_posts == 1, "start: hub_rf gets the bridge and the states, once");
    CHECK(strcmp(g_rf_states, "{\"all\":[\"10\",\"11\"],\"devices\":["
                 "{\"device\":\"10\",\"available\":true,\"power\":\"on\",\"level\":null,\"volume\":0.25,\"muted\":false,\"input\":\"HDMI 1\"},"
                 "{\"device\":\"11\",\"available\":true,\"power\":\"on\",\"level\":null,\"volume\":0.25,\"muted\":false,\"input\":\"HDMI 1\"}]}") == 0,
          "start: the Home Assistant devices, named as all there are, with the fields of RF_MSG_HA_STATE, no other device");
}

/* hub_rf is told the bridge's state only when "connected" changes, and again after a failed post */
static void test_tell_rf(void) {
    CHECK(g_hooks.emit != NULL, "the daemon sets the emit hook");
    if (!g_hooks.emit) return;
    rf_forget();
    g_events = 0;
    emit_connected(1);
    CHECK(posts_are(1) && strcmp(g_rf_path, "/api/rf/ha-bridge") == 0 && strcmp(g_rf_body, "{\"connected\":true}") == 0,
          "connected: hub_rf is told");
    emit_connected(1);
    CHECK(posts_are(1) && g_events == 2, "the same state again: the event goes, hub_rf is not told twice");
    /* a thread emits the status it built before the bridge left, after the one that says so */
    emit_connected(0);
    CHECK(posts_are(2) && strcmp(g_rf_body, "{\"connected\":false}") == 0, "away: hub_rf is told");
    cJSON *old = cJSON_CreateObject();
    cJSON_AddBoolToObject(old, "connected", 1);
    g_hooks.emit(old);
    CHECK(posts_are(2), "a late event of the state before: hub_rf keeps the state now");
    g_rf_answer = -1;
    emit_connected(1);
    CHECK(posts_are(3), "connected: hub_rf is told (not running)");
    g_rf_answer = 200;
    rf_forget();
    CHECK(posts_are(2) && g_rf_state_posts == 1, "after a failed post: the bridge and the states again, once");
}

static void test_rf_states(void) {
    /* a device_state event: its devices, a removed one too */
    CHECK(g_state_listener != NULL, "the daemon listens to the device states");
    if (!g_state_listener) return;
    rf_forget();
    cJSON *ev = cJSON_Parse("{\"devices\":[{\"device\":\"10\",\"source\":\"ha\",\"available\":true,\"power\":\"off\",\"muted\":true},"
                            "{\"device\":\"11\",\"removed\":true},{\"device\":\"1\",\"source\":\"bt_link\",\"available\":false}]}");
    g_state_listener(ev);
    CHECK(posts_are(1) && strcmp(g_rf_states, "{\"devices\":[{\"device\":\"11\",\"removed\":true},"
                                              "{\"device\":\"10\",\"available\":true,\"power\":\"off\",\"muted\":true}]}") == 0,
          "an event: its Home Assistant devices, the removed one first");
    rf_forget();
    cJSON *light = cJSON_Parse("{\"devices\":[{\"device\":\"10\",\"source\":\"ha\",\"available\":true,\"power\":\"on\",\"level\":0.5,"
                               "\"color_temp\":null,\"hue\":0.25,\"mode\":\"Heat\",\"fan_mode\":null,\"temperature\":21.5,\"title\":null}]}");
    g_state_listener(light);
    CHECK(posts_are(1) && strcmp(g_rf_states, "{\"devices\":[{\"device\":\"10\",\"available\":true,\"power\":\"on\",\"level\":0.5,"
                                              "\"color_temp\":null,\"hue\":0.25,\"mode\":\"Heat\",\"fan_mode\":null,\"temperature\":21.5}]}") == 0,
          "an event: a light's white and colour go to hub_rf");
    cJSON_Delete(light);

    /* hub_rf answers slowly: the main loop goes on, and the latest state replaces the ones that wait */
    rf_forget();
    g_rf_delay_ms = 500;
    long t0 = now_ms();
    for (int i = 1; i <= 5; i++) {
        char t[160];
        snprintf(t, sizeof(t), "{\"devices\":[{\"device\":\"10\",\"source\":\"ha\",\"available\":true,\"power\":\"on\",\"level\":0.%d}]}", i);
        cJSON *e = cJSON_Parse(t);
        g_state_listener(e);
        cJSON_Delete(e);
        emit_connected(1);
        ha_bridge_daemon_tick();
        usleep(20000); /* the first one is on its way */
    }
    long took = now_ms() - t0;
    CHECK(took < 400, "a slow hub_rf: the main loop does not wait for it");
    CHECK(posts_are(2) && strstr(g_rf_states, "\"level\":0.1") && strstr(g_rf_states, "\"level\":0.5") &&
          !strstr(g_rf_states, "\"level\":0.3"), "... and gets the first state, then only the latest");
    g_rf_delay_ms = 0;

    /* the post fails: everything again a few seconds later, in posts hub_rf can take whole */
    g_rf_answer = -1;
    rf_forget();
    g_state_listener(ev);
    CHECK(posts_are(1), "a post that fails is not tried again at once");
    g_rf_answer = 200;
    cJSON_Delete(ev);
    rf_forget();
    g_entries = 64;
    for (int i = 0; i < 700 && !strstr(g_rf_states, "\"device\":\"73\""); i++) {
        ha_bridge_daemon_tick();
        usleep(10000);
    }
    usleep(100000);
    CHECK(g_rf_posts > 2 && strstr(g_rf_states, "\"device\":\"73\"") && strstr(g_rf_states, "\"device\":\"10\""),
          "after a failed post: the bridge and all 64 states again, over several posts");
    CHECK(g_rf_longest > 0 && g_rf_longest < 3600, "... each under hub_rf's request buffer");
    int n = 0, all = 0;
    for (const char *q = g_rf_states; (q = strstr(q, "\"device\":")); q++) n++;
    for (const char *q = g_rf_states; (q = strstr(q, "\"all\":")); q++) all++;
    CHECK(n == 64 && all == 1, "... every device once, the first post names them all");
}

int main(void) {
    printf("[-] write gate and daemon hooks of the Home Assistant bridge\n");
    test_gate();
    test_daemon_hooks();
    test_rf_start();
    test_tell_rf();
    test_rf_states();
    if (g_failures) {
        printf("test_ha_bridge_wiring: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_ha_bridge_wiring: all passed\n");
    return 0;
}
