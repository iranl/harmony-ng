/*
 * The keys held by sequence steps (orchestrator.c, hold_press() / hold_service()): one per device.
 * A background step after Switched that holds a key of another device does not release the key
 * a main step holds; a new hold on the same device releases the one before; a cancel or a new
 * transition releases them all. The test includes orchestrator.c to reach its static functions;
 * the send is a stub that records each action, and the time is the test's.
 */
#include "../payload/source/orchestrator.c"

#include <stdio.h>
#include <string.h>

/* Stubs for what orchestrator.c calls */
int g_dry_run = 0;
int g_log_level = 1;
const cJSON *config_store_activities_acquire(cfg_snap_t **snap) { *snap = NULL; return NULL; }
void config_store_release(cfg_snap_t **snap) { *snap = NULL; }
int config_input_position(const char *id, unsigned rev, int pos) { (void)id; (void)rev; (void)pos; return 0; }
int config_sync_input(const char *id, const char *set, char current[64]) { (void)id; (void)set; (void)current; return 0; }
/* the sending flag of the last state event, -1 before one */
static int s_ev_sending = -1, s_ev_count = 0;
void hub_events_emit(hub_event_type_t type, cJSON *payload) {
    if (type == HUB_EV_ACTIVITY_STATE) {
        s_ev_count++;
        s_ev_sending = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(payload, "sending")) ? 1 : 0;
    }
    cJSON_Delete(payload);
}
int hub_events_subscribe(hub_event_sink_fn fn, void *user) { (void)fn; (void)user; return 0; }
int hw_device_bt_disconnect(const char *device_id) { (void)device_id; return 0; }
/* devices whose id starts with "bt" or "tvlinked" name a Bluetooth host (tvlinked: an infrared TV
 * that carries the bdaddr of a host) */
int hw_device_bt_host(const char *device_id, char *out, size_t outlen) {
    if (strncmp(device_id, "bt", 2) != 0 && strcmp(device_id, "tvlinked") != 0) return 0;
    snprintf(out, outlen, "AA:BB:CC:DD:EE:FF");
    return 1;
}
int hw_device_bt_host_inst(const char *device_id, char *out, size_t outlen, char *inst) {
    if (inst) strcpy(inst, "default"); /* one adapter (bt_route.h) */
    return hw_device_bt_host(device_id, out, outlen);
}
/* what goes to hub_btstack, per command: the commands of "bt" devices, but for "ir..." ones (a
 * combined device's infrared commands); tvlinked's commands are infrared */
int hw_device_command_is_bt(const char *target, int match_mode, const char *command) {
    (void)match_mode;
    return strncmp(target, "bt", 2) == 0 && strncmp(command, "ir", 2) != 0;
}
int hw_device_command_send(const char *device_id, const char *command) { (void)device_id; (void)command; return 0; }
int hw_device_command_transport_off(const char *target, int match_mode, const char *command) { (void)target; (void)match_mode; (void)command; return 0; }
int hw_device_command_transport_off_ref(const char *target, int match_mode, const char *command_id, const char *command, const char *transport, const char *plugin_id) { (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id; return 0; }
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
/* records what the holds send: "<device>/<command> <action>" */
static char s_sent[64][96];
static int s_count = 0;
int hw_device_command_send_action(const char *target, int match_mode, const char *command, int action) {
    (void)match_mode;
    if (strcmp(command, "Missing") == 0) return -6; /* a press the sender refuses */
    if (s_count < 64) snprintf(s_sent[s_count++], sizeof(s_sent[0]), "%s/%s %d", target, command, action);
    return 0;
}
int hw_device_command_send_ref(const char *target, int match_mode,
                               const char *command_id, const char *command,
                               const char *transport, const char *plugin_id,
                               int action, int value) {
    (void)command_id; (void)transport; (void)plugin_id; (void)value;
    return hw_device_command_send_action(target, match_mode, command, action);
}
int hw_ir_cancel(uint8_t ports) { (void)ports; return 0; }
void hw_ir_hold_next_press_for(uint32_t hold_ms) { (void)hold_ms; }
__thread int g_timed_hold;
/* the gap the last press "waited" (the device's interDeviceDelay), set by the test */
static uint32_t s_send_wait_ms = 0;
uint32_t hw_last_send_wait_ms(void) { return s_send_wait_ms; }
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

static int sent(const char *what) {
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_sent[i], what) == 0) return 1;
    }
    return 0;
}

static orch_step_t held_step(const char *dev, const char *cmd, uint32_t hold_ms) {
    orch_step_t st;
    memset(&st, 0, sizeof(st));
    st.type = STEP_ACT_DEVICE_CMD;
    snprintf(st.device_id, sizeof(st.device_id), "%s", dev);
    snprintf(st.command_name, sizeof(st.command_name), "%s", cmd);
    st.hold_ms = hold_ms;
    return st;
}

/* the queue lock is held on entry of these, once, as in the machine's pass: a send releases it */
static int service(uint64_t now) {
    queue_lock();
    int r = hold_service(now);
    queue_unlock();
    return r;
}
static void pass(void) {
    queue_lock();
    orch_tick_locked();
    queue_unlock();
}

int main(void) {
    char press[32], release[32];
    printf("[-] Keys held by sequence steps, one per device\n");

    orch_step_t tv = held_step("7", "PowerToggle", 2000), atv = held_step("9", "Home", 1000);
    s_count = 0;
    check(hold_press(&tv) == 0 && hold_press(&atv) == 0, "two devices hold a key each");
    snprintf(release, sizeof(release), "7/PowerToggle %d", HW_BTN_ACTION_RELEASE);
    check(!sent(release), "the second hold does not release the first device's key");
    check(hold_active(), "a key is held");
    check(orch_is_sending(), "the orchestrator is sending while a key is held");

    /* the hold of device 9 ends first, device 7 still holds its key */
    uint64_t t0 = get_now_ms();
    int holding = service(t0 + 1500);
    snprintf(release, sizeof(release), "9/Home %d", HW_BTN_ACTION_RELEASE);
    check(sent(release), "the 1 s hold is released when its time is up");
    snprintf(release, sizeof(release), "7/PowerToggle %d", HW_BTN_ACTION_RELEASE);
    check(holding && !sent(release), "the 2 s hold goes on");

    /* a new hold on device 7 releases its key first */
    orch_step_t tv2 = held_step("7", "VolumeUp", 3000);
    s_count = 0;
    check(hold_press(&tv2) == 0, "a new hold on the same device");
    snprintf(press, sizeof(press), "7/VolumeUp %d", HW_BTN_ACTION_PRESS);
    check(s_count == 2 && strcmp(s_sent[0], release) == 0 && strcmp(s_sent[1], press) == 0,
          "it releases the device's held key, then presses");

    /* a cancel releases every held key */
    orch_step_t menu = held_step("11", "Menu", 3000);
    hold_press(&menu);
    s_count = 0;
    hold_release();
    snprintf(release, sizeof(release), "7/VolumeUp %d", HW_BTN_ACTION_RELEASE);
    char release2[32];
    snprintf(release2, sizeof(release2), "11/Menu %d", HW_BTN_ACTION_RELEASE);
    check(s_count == 2 && sent(release) && sent(release2), "a cancel releases every held key");
    check(!hold_active() && service(get_now_ms()) == 0, "nothing is held after the cancel");

    /* a hold is capped at HW_HOLD_MAX_MS */
    orch_step_t long_hold = held_step("11", "Menu", 60000);
    hold_press(&long_hold);
    uint64_t t1 = get_now_ms();
    check(service(t1 + HW_HOLD_MAX_MS - 100) == 1, "a long hold is still held just before 10 s");
    check(service(t1 + HW_HOLD_MAX_MS + 50) == 0, "and released at 10 s");

    /* Bluetooth: hub_btstack holds one key for all hosts. A Bluetooth hold releases the other
     * Bluetooth holds first, and keeps an infrared hold. */
    hold_release();
    orch_step_t ir = held_step("7", "VolumeUp", 3000), bt1 = held_step("bt1", "Select", 3000),
                bt2 = held_step("bt2", "Home", 3000);
    hold_press(&ir);
    hold_press(&bt1);
    s_count = 0;
    check(hold_press(&bt2) == 0, "a hold on a second Bluetooth device");
    snprintf(release, sizeof(release), "bt1/Select %d", HW_BTN_ACTION_RELEASE);
    snprintf(press, sizeof(press), "bt2/Home %d", HW_BTN_ACTION_PRESS);
    check(s_count == 2 && strcmp(s_sent[0], release) == 0 && strcmp(s_sent[1], press) == 0,
          "it releases the other Bluetooth device's key first, then presses");
    snprintf(release, sizeof(release), "7/VolumeUp %d", HW_BTN_ACTION_RELEASE);
    check(!sent(release), "the infrared hold goes on");
    uint64_t t2 = get_now_ms();
    s_count = 0;
    service(t2 + 3100);
    snprintf(release, sizeof(release), "bt1/Select %d", HW_BTN_ACTION_RELEASE);
    check(!sent(release), "the first Bluetooth key's time up later sends no second release");

    /* Asked per command: an infrared device that names a Bluetooth host, and a combined device's
     * infrared command, are not Bluetooth holds. Neither releases a Bluetooth hold, and a
     * Bluetooth hold releases neither. */
    hold_release();
    orch_step_t linked = held_step("tvlinked", "VolumeUp", 3000), combo_ir = held_step("btcombo", "irPower", 3000),
                bt3 = held_step("bt3", "Home", 3000);
    hold_press(&bt3);
    s_count = 0;
    hold_press(&linked);
    hold_press(&combo_ir);
    snprintf(release, sizeof(release), "bt3/Home %d", HW_BTN_ACTION_RELEASE);
    check(!sent(release), "an infrared hold (bdaddr on the device, or a combined device's ir command) keeps the Bluetooth hold");
    orch_step_t bt4 = held_step("bt4", "Select", 3000);
    s_count = 0;
    hold_press(&bt4);
    char release_linked[96], release_combo[96];
    snprintf(release_linked, sizeof(release_linked), "tvlinked/VolumeUp %d", HW_BTN_ACTION_RELEASE);
    snprintf(release_combo, sizeof(release_combo), "btcombo/irPower %d", HW_BTN_ACTION_RELEASE);
    check(sent(release) && !sent(release_linked) && !sent(release_combo),
          "a Bluetooth hold releases the other Bluetooth hold only, not the infrared ones");

    /* After Switched: the release of a held background step moves later by the gap its press
     * waited, and the steps planned after it move with it (else the next one ends the key). Planned
     * 100 ms in the past, so a lateness counted twice or not at all shows; a wait of 1500 ms, so a
     * shift capped at 1 s shows. */
    static const int press_waits[] = {500, 1500};
    for (int w = 0; w < 2; w++) {
        hold_release();
        uint64_t now = get_now_ms();
        int wait = press_waits[w];
        memset(g_bg_queue, 0, sizeof(g_bg_queue));
        g_bg_queue[0].step = held_step("bt1", "Select", 1000);
        g_bg_queue[1].step = held_step("bt1", "Home", 0);
        g_bg_queue[2].step = held_step("bt2", "Home", 0);
        g_bg_queue[3].step = held_step("bt3", "Home", 0);
        for (int i = 0; i < 4; i++) g_bg_queue[i].anchor_step = 4;
        g_bg_queue[3].anchor_step = 1; /* another anchor: not moved */
        g_bg_queue[0].target_time_ms = now - 100;
        g_bg_queue[1].target_time_ms = now + 1100;
        g_bg_queue[1].relative_offset_ms = 1100;
        g_bg_queue[2].target_time_ms = now + 1300;
        g_bg_queue[3].target_time_ms = now + 1300;
        g_bg_len = 4;
        s_send_wait_ms = wait;
        pass();
        s_send_wait_ms = 0;
        check(g_bg_queue[0].executed && !g_bg_queue[1].executed, "the held background step goes out, the next is not due");
        /* the wait its press took, plus how late the loop reached it (planned 100 ms in the past) */
        uint64_t moved = g_bg_queue[1].target_time_ms - (now + 1100), took = get_now_ms() - now;
        check(moved >= (uint64_t)wait + 100 && moved <= (uint64_t)wait + 100 + took &&
                  g_bg_queue[1].relative_offset_ms == 1100 + moved &&
                  g_bg_queue[2].target_time_ms == now + 1300 + moved,
              wait == 500 ? "the steps after it move by the 500 ms its press waited and by how late it went out"
                          : "a wait of 1500 ms moves the steps after it by all of it");
        check(g_bg_queue[3].target_time_ms == now + 1300, "a step of the other anchor stays");
        hold_release();
        memset(g_bg_queue, 0, sizeof(g_bg_queue));
        g_bg_len = 0;
    }

    /* A tap that waited its gap, and a held step whose press failed, hold no key: the steps
     * after them keep their times */
    for (int c = 0; c < 2; c++) {
        uint64_t now = get_now_ms();
        memset(g_bg_queue, 0, sizeof(g_bg_queue));
        g_bg_queue[0].step = c == 0 ? held_step("bt1", "Select", 0) : held_step("bt1", "Missing", 1000);
        g_bg_queue[1].step = held_step("bt1", "Home", 0);
        g_bg_queue[0].target_time_ms = now - 100;
        g_bg_queue[1].target_time_ms = now + 1100;
        g_bg_queue[1].relative_offset_ms = 1100;
        g_bg_len = 2;
        s_send_wait_ms = 500;
        pass();
        s_send_wait_ms = 0;
        check(g_bg_queue[0].executed && g_bg_queue[1].target_time_ms == now + 1100 &&
                  g_bg_queue[1].relative_offset_ms == 1100,
              c == 0 ? "a tap that waited does not move the steps after it"
                     : "a held step whose press failed does not move the steps after it");
        hold_release();
        memset(g_bg_queue, 0, sizeof(g_bg_queue));
        g_bg_len = 0;
    }

    /* background steps due together: 16 per pass, so their device_command events leave the bus'
     * ring before the next ones (docs/API.md 14.6) */
    memset(g_bg_queue, 0, sizeof(g_bg_queue));
    for (int i = 0; i < 40; i++) {
        g_bg_queue[i].step = held_step("7", "Ok", 0);
        g_bg_queue[i].target_time_ms = get_now_ms() - 1;
    }
    g_bg_len = 40;
    static const int per_pass[] = {16, 16, 8};
    for (int p = 0; p < 3; p++) {
        s_count = 0;
        pass();
        check(s_count == per_pass[p], "at most 16 background steps go out in one pass");
    }
    check(g_bg_len == 0, "and none is left behind");

    /* sending: the state event counts a held key like GET /api/activity, and the release of the
     * last key with nothing left to send publishes sending false */
    hold_release();
    g_queue_len = 0;
    g_bg_len = 0;
    orch_step_t ok = held_step("7", "Ok", 1000);
    hold_press(&ok);
    pthread_mutex_lock(&g_act_lock);
    set_state(ORCH_STATE_RUNNING);
    pthread_mutex_unlock(&g_act_lock);
    check(s_ev_sending == 1 && orch_is_sending(), "the state event says sending while a key is held");
    int before = s_ev_count;
    service(get_now_ms() + 1100);
    check(s_ev_count == before + 1 && s_ev_sending == 0 && !orch_is_sending(),
          "the release of the last held key publishes sending false");

    if (g_fails) {
        printf("[!] %d check(s) failed\n", g_fails);
        return 1;
    }
    printf("[+] Held step keys: all checks passed\n");
    return 0;
}
