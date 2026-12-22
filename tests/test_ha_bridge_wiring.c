/*
 * The write gate (config_store.c, docs/API.md 12.1) and the daemon's hooks for the Home Assistant
 * bridge (ha_bridge_daemon.c), with the real files and stubs for the rest of the daemon (second
 * review of #423: two rules no other test held):
 *  - config_store_lock_for_write() looks at the gate again once it has the lock: a gate that goes
 *    up between the first look and the lock makes it answer -1 with the lock free again;
 *  - the daemon hands the bridge the gated lock (config_store_lock_for_write), which the forget
 *    takes: a forget while a catalog is applied is refused (409), not run on a stale copy.
 * Built by tests/suite.d/17-ha-bridge.sh.
 */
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
void hub_events_emit(hub_event_type_t type, cJSON *payload) { (void)type; (void)payload; }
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

int main(void) {
    printf("[-] write gate and daemon hooks of the Home Assistant bridge\n");
    test_gate();
    test_daemon_hooks();
    if (g_failures) {
        printf("test_ha_bridge_wiring: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_ha_bridge_wiring: all passed\n");
    return 0;
}
