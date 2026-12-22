/*
 * The write gate (config_store.c, docs/API.md 12.1) and the daemon's hooks for the Home Assistant
 * bridge (ha_bridge_daemon.c), with the real files and stubs for the rest of the daemon (second
 * review of #423: two rules no other test held):
 *  - config_store_lock_for_write() looks at the gate again once it has the lock: a gate that goes
 *    up between the first look and the lock makes it answer -1 with the lock free again;
 *  - the daemon hands the bridge the gated lock (config_store_lock_for_write), which the forget
 *    takes: a forget while a catalog is applied is refused (409), not run on a stale copy.
 *  - hub_rf gets each change of "connected" and of a Home Assistant device's state, and all of
 *    them at start and after a post that failed (docs/HARMONY_RF_PROTOCOL.md 5.3).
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
#include <stdio.h>
#include <string.h>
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
int sanitize_devices_json_changed(cJSON *root) { (void)root; return 0; }
void sanitize_activities_json(cJSON *root) { (void)root; }
int sanitize_activities_json_changed(cJSON *root) { (void)root; return 0; }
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
static int g_rf_posts, g_rf_answer = 200;
static char g_rf_path[64], g_rf_body[8192];
static int g_rf_state_posts;
static size_t g_rf_longest;
static char g_rf_states[32768]; /* the bodies of POST /api/rf/ha-state, one after another */
int hub_rf_request(const char *method, const char *path, const char *body) {
    (void)method;
    g_rf_posts++;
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
    return g_rf_answer;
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
static int g_connected;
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

/* hub_rf is told the bridge's state only when "connected" changes, and again after a failed post */
static void test_tell_rf(void) {
    CHECK(g_hooks.emit != NULL, "the daemon sets the emit hook");
    if (!g_hooks.emit) return;
    g_rf_posts = 0;
    g_events = 0;
    emit_connected(1);
    CHECK(g_rf_posts == 1 && strcmp(g_rf_path, "/api/rf/ha-bridge") == 0 && strcmp(g_rf_body, "{\"connected\":true}") == 0,
          "connected: hub_rf is told");
    emit_connected(1);
    CHECK(g_rf_posts == 1 && g_events == 2, "the same state again: the event goes, hub_rf is not told twice");
    g_rf_answer = -1;
    emit_connected(0);
    CHECK(g_rf_posts == 2 && strcmp(g_rf_body, "{\"connected\":false}") == 0, "away: hub_rf is told (not running)");
    g_rf_answer = 200;
    emit_connected(0);
    CHECK(g_rf_posts == 3, "after a failed post the same state is told again");
    emit_connected(0);
    CHECK(g_rf_posts == 3, "... once");
    /* a thread emits the status it built before the bridge left, after the one that says so */
    cJSON *old = cJSON_CreateObject();
    cJSON_AddBoolToObject(old, "connected", 1);
    g_hooks.emit(old);
    CHECK(g_rf_posts == 3, "a late event of the state before: hub_rf keeps the state now");
}

static void rf_forget(void) {
    g_rf_posts = g_rf_state_posts = 0;
    g_rf_longest = 0;
    g_rf_states[0] = '\0';
}

/* The tick waits 5 s after a try: call it for up to 7 s, until it posts */
static void tick_until_post(void) {
    for (int i = 0; i < 70 && !g_rf_posts; i++) {
        ha_bridge_daemon_tick();
        if (!g_rf_posts) usleep(100000);
    }
}

static void test_rf_states(void) {
    /* a hub_daemon that starts posts "connected" and every state once */
    rf_forget();
    g_entries = 2;
    g_connected = 0;
    ha_bridge_daemon_tick();
    CHECK(g_rf_posts == 2 && g_rf_state_posts == 1, "start: hub_rf gets the bridge and the states");
    CHECK(strcmp(g_rf_states, "{\"devices\":["
                 "{\"device\":\"10\",\"available\":true,\"power\":\"on\",\"level\":null,\"volume\":0.25,\"muted\":false,\"input\":\"HDMI 1\"},"
                 "{\"device\":\"11\",\"available\":true,\"power\":\"on\",\"level\":null,\"volume\":0.25,\"muted\":false,\"input\":\"HDMI 1\"}]}") == 0,
          "start: the Home Assistant devices with the fields of RF_MSG_HA_STATE, no other device");
    ha_bridge_daemon_tick();
    CHECK(g_rf_posts == 2, "start: once");

    /* a device_state event: its devices, a removed one too */
    CHECK(g_state_listener != NULL, "the daemon listens to the device states");
    if (!g_state_listener) return;
    rf_forget();
    cJSON *ev = cJSON_Parse("{\"devices\":[{\"device\":\"10\",\"source\":\"ha\",\"available\":true,\"power\":\"off\",\"muted\":true},"
                            "{\"device\":\"11\",\"removed\":true},{\"device\":\"1\",\"source\":\"bt_link\",\"available\":false}]}");
    g_state_listener(ev);
    CHECK(g_rf_posts == 1 && strcmp(g_rf_states, "{\"devices\":[{\"device\":\"10\",\"available\":true,\"power\":\"off\",\"muted\":true},"
                                                "{\"device\":\"11\",\"removed\":true}]}") == 0,
          "an event: its Home Assistant devices, a removed one as removed");

    /* the post fails: everything again a few seconds later, in posts hub_rf can take whole */
    g_rf_answer = -1;
    g_state_listener(ev);
    g_rf_answer = 200;
    cJSON_Delete(ev);
    rf_forget();
    g_entries = 64;
    g_connected = 1;
    tick_until_post();
    CHECK(g_rf_posts > 2 && strstr(g_rf_states, "\"device\":\"73\"") && strstr(g_rf_states, "\"device\":\"10\""),
          "after a failed post: the bridge and all 64 states again, over several posts");
    CHECK(g_rf_longest > 0 && g_rf_longest < 3600, "... each under hub_rf's request buffer");
    int n = 0;
    for (const char *q = g_rf_states; (q = strstr(q, "\"device\":")); q++) n++;
    CHECK(n == 64, "... every device once");
}

int main(void) {
    printf("[-] write gate and daemon hooks of the Home Assistant bridge\n");
    test_gate();
    test_daemon_hooks();
    test_tell_rf();
    test_rf_states();
    if (g_failures) {
        printf("test_ha_bridge_wiring: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_ha_bridge_wiring: all passed\n");
    return 0;
}
