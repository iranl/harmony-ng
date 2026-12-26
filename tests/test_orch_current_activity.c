/*
 * orch_get_current_activity() hands out a copy, not the orchestrator's own buffer.
 *
 * HTTP workers, the WebSocket and the MQTT command channel read the current activity while the
 * main loop switches it. The getter used to return the orchestrator's buffer after unlocking it,
 * so a switch could rewrite the string while a caller was still copying it (a GET during a switch
 * from "-1" to "12" could read "11"). The test includes orchestrator.c to reach that buffer and
 * switches the activity the way the orchestrator does (under g_act_lock).
 */
#include "../payload/source/orchestrator.c"

#include <assert.h>

/* Stubs for what orchestrator.c calls; none of them runs in this test */
int g_dry_run = 0;
int g_log_level = 1;
int hw_device_command_transport_off(const char *target, int match_mode, const char *command) { (void)target; (void)match_mode; (void)command; return 0; }
int hw_device_command_transport_off_ref(const char *target, int match_mode, const char *command_id, const char *command, const char *transport, const char *plugin_id) { (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id; return 0; }
int hw_device_command_is_bt(const char *target, int match_mode, const char *command) { (void)target; (void)match_mode; (void)command; return 0; }
/* Home Assistant commands (12.4): none in these tests */
__thread ha_send_ctx_t *g_ha_ctx;
__thread int g_macro_step;
int hw_device_command_ha_class_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id, char *cls, size_t cls_len) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    if (cls && cls_len) cls[0] = '\0';
    return 0;
}
int ha_command_bridge_connected(void) { return 0; }
#define ORCH_STATE_STUB_QUIET
#include "orch_state_stub.h"
int hw_device_command_never_ir(const char *target, int match_mode, const char *command_id, const char *command,
                               const char *transport, const char *plugin_id) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    return 0;
}
int hw_send_result_http(int rc, const char **text) { if (text) *text = NULL; return rc == 0 ? 200 : 0; }
const cJSON *config_store_activities_acquire(cfg_snap_t **snap) { *snap = NULL; return NULL; }
void config_store_release(cfg_snap_t **snap) { *snap = NULL; }
int config_input_position(const char *id, unsigned rev, int pos) { (void)id; (void)rev; (void)pos; return 0; }
int config_sync_input(const char *id, const char *set, char current[64]) { (void)id; (void)set; (void)current; return 0; }
void hub_events_emit(hub_event_type_t type, cJSON *payload) { (void)type; cJSON_Delete(payload); }
int hub_events_subscribe(hub_event_sink_fn fn, void *user) { (void)fn; (void)user; return 0; }
int hw_device_bt_disconnect(const char *device_id) { (void)device_id; return 0; }
int hw_device_bt_host(const char *device_id, char *out, size_t outlen) { (void)device_id; (void)out; (void)outlen; return -1; }
int hw_device_bt_host_inst(const char *device_id, char *out, size_t outlen, char *inst) {
    if (inst) strcpy(inst, "default"); /* one adapter (bt_route.h) */
    return hw_device_bt_host(device_id, out, outlen);
}
int hw_device_command_send(const char *device_id, const char *command) { (void)device_id; (void)command; return 0; }
int hw_device_command_send_action(const char *target, int match_mode, const char *command, int action) {
    (void)target; (void)match_mode; (void)command; (void)action; return 0;
}
int hw_device_command_send_ref(const char *target, int match_mode,
                               const char *command_id, const char *command,
                               const char *transport, const char *plugin_id,
                               int action, int value) {
    (void)target; (void)match_mode; (void)command_id; (void)command;
    (void)transport; (void)plugin_id; (void)action; (void)value;
    return 0;
}
int hw_ir_cancel(uint8_t ports) { (void)ports; return 0; }
void hw_ir_hold_next_press_for(uint32_t hold_ms) { (void)hold_ms; }
__thread int g_timed_hold;
uint32_t hw_last_send_wait_ms(void) { return 0; }
int hw_ir_send_harmony_keycode(const char *keycode, uint8_t ports, int repeats) { (void)keycode; (void)ports; (void)repeats; return 0; }
int hw_ir_send_pronto(const char *pronto_hex, uint8_t ports, int repeats) { (void)pronto_hex; (void)ports; (void)repeats; return 0; }
int orch_build_steps(const char *current_id, const char *target_id,
                     orch_step_t *main_steps, size_t max_main, size_t *main_count_out,
                     orch_bg_step_t *bg_steps, size_t max_bg, size_t *bg_count_out,
                     uint32_t *switched_at_ms, uint32_t *true_end_ms) {
    (void)current_id; (void)target_id; (void)main_steps; (void)max_main; (void)main_count_out;
    (void)bg_steps; (void)max_bg; (void)bg_count_out; (void)switched_at_ms; (void)true_end_ms;
    return -1;
}
void orch_build_set_early(const orch_warm_t *early, size_t n) { (void)early; (void)n; }
void orch_build_set_warm(orch_warm_t *warm, size_t n) { (void)warm; (void)n; }
size_t orch_build_warm_count(void) { return 0; }
int orch_build_cut(void) { return 0; }
int orch_build_input(const char *device_id, uint32_t key, const char *from, orch_step_t *steps, size_t max, size_t *count) {
    (void)device_id; (void)key; (void)from; (void)steps; (void)max;
    *count = 0;
    return -1;
}
void orch_build_set_takeover(const orch_takeover_t *t) { (void)t; }
int orch_build_device_power(const char *device_id, int on, orch_step_t *steps, size_t max,
                            size_t *count_out, orch_device_power_info_t *info, int use_state) {
    (void)device_id; (void)on; (void)steps; (void)max; (void)count_out; (void)info; (void)use_state;
    return -1;
}
/* a stop while off (#534): nothing to send again here */
int orch_build_off_resend(orch_step_t *steps, size_t max, size_t *count_out) {
    (void)steps; (void)max;
    *count_out = 0;
    return 0;
}
int run_bt_saved_script(const char *type, const char *bdaddr, const char *script,
                        int gap_ms, char *out, size_t outlen) {
    (void)type; (void)bdaddr; (void)script; (void)gap_ms; (void)out; (void)outlen;
    return -1;
}

static int g_fails = 0;

static void check(int cond, const char *what) {
    printf("  %s %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) g_fails++;
}

/* What the orchestrator does when a switch completes */
static void switch_to(const char *id) {
    pthread_mutex_lock(&g_act_lock);
    strncpy(g_current_act, id, sizeof(g_current_act) - 1);
    g_current_act[sizeof(g_current_act) - 1] = '\0';
    pthread_mutex_unlock(&g_act_lock);
}

static const char *g_other_copy = NULL;

/* Reader for the stress check: copies what the getter returns, the way the HTTP handlers do,
 * while main() switches between "-1" and "12". A copy made without the lock can catch the
 * buffer halfway through a switch: "11" ("1" of "12" over the "-" of "-1"). */
static int g_stress_stop = 0;
static long g_stress_reads = 0, g_stress_torn = 0;

static void *stress_reader(void *arg) {
    (void)arg;
    while (!__atomic_load_n(&g_stress_stop, __ATOMIC_ACQUIRE)) {
        char copy[32];
        snprintf(copy, sizeof(copy), "%s", orch_get_current_activity());
        if (strcmp(copy, "-1") != 0 && strcmp(copy, "12") != 0) g_stress_torn++;
        g_stress_reads++;
    }
    return NULL;
}

static void *other_thread(void *arg) {
    (void)arg;
    g_other_copy = orch_get_current_activity();
    return NULL;
}

int main(void) {
    printf("[-] orch_get_current_activity() returns a copy\n");
    switch_to("-1");
    const char *got = orch_get_current_activity();
    check(strcmp(got, "-1") == 0, "the copy holds the current activity");
    check(got != g_current_act, "the copy is not the orchestrator's own buffer");

    switch_to("12");
    check(strcmp(got, "-1") == 0, "a switch does not rewrite a copy already handed out");
    check(strcmp(orch_get_current_activity(), "12") == 0, "the next call returns the new activity");

    pthread_t t;
    assert(pthread_create(&t, NULL, other_thread, NULL) == 0);
    pthread_join(t, NULL);
    const char *mine = orch_get_current_activity();
    check(g_other_copy != NULL && g_other_copy != mine, "each thread gets its own copy");

    pthread_t r;
    assert(pthread_create(&r, NULL, stress_reader, NULL) == 0);
    for (int i = 0; i < 1000000; i++) switch_to((i & 1) ? "12" : "-1");
    __atomic_store_n(&g_stress_stop, 1, __ATOMIC_RELEASE);
    pthread_join(r, NULL);
    printf("    %ld reads during 1000000 switches, %ld not a whole id\n", g_stress_reads, g_stress_torn);
    check(g_stress_reads > 0 && g_stress_torn == 0, "a read during switches always gets a whole id");

    if (g_fails) {
        printf("[!] %d check(s) failed\n", g_fails);
        return 1;
    }
    printf("[+] Current activity copy: all checks passed\n");
    return 0;
}
