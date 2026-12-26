/*
 * The If step of an activity's sequence (docs/API.md 4.6c, docs/ACTIVITY_FSM_DESIGN.md 4.1) in the machine:
 * the real orchestrator.c, orchestrator_queue.c, config_store.c and config_sanitize.c on a simulated clock.
 * Each case has its own activities, runs in a process of its own, and compares what was sent, and the frames
 * of its If steps, with their times.
 *
 *   "0 tv PowerOn"                   a command, ms since the case began
 *   "70 #3/6 true then"              the frame of a decided If step: its number, the total, the result, the
 *                                    branch that runs
 *   "70 #5-6 else left out"          the frame of the other branch
 *   "70 #3/6 waits"                  the machine waits at it
 */
#define _GNU_SOURCE
#include "config_store.h"
#include "ha_command.h"
#include "hub_events.h"
#include "hw_action.h"
#include "orchestrator.h"
#include "orchestrator_queue.h"
#include "plugin_ipc.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- the clock ---- */

#define T0_MS 1000000ULL
static uint64_t s_now_ms = T0_MS;

int __real_clock_gettime(clockid_t clk, struct timespec *ts);
int __wrap_clock_gettime(clockid_t clk, struct timespec *ts) {
    if (clk != CLOCK_MONOTONIC) return __real_clock_gettime(clk, ts);
    ts->tv_sec = (time_t)(s_now_ms / 1000);
    ts->tv_nsec = (long)(s_now_ms % 1000) * 1000000L;
    return 0;
}

/* ---- the state of the devices ---- */

#define ORCH_STATE_STUB_QUIET
#define ORCH_STUB_IFS 0
#include "orch_state_stub.h"
cJSON *device_state_entries(const char *device_id) { (void)device_id; return cJSON_CreateArray(); }

/* ---- the log ---- */

static char s_log[16384];
static size_t s_log_len;
static const char *s_case;

static void note(const char *fmt, ...) {
    va_list ap;
    int n = snprintf(s_log + s_log_len, sizeof(s_log) - s_log_len, "%llu ", (unsigned long long)(s_now_ms - T0_MS));
    s_log_len += (size_t)n;
    va_start(ap, fmt);
    n = vsnprintf(s_log + s_log_len, sizeof(s_log) - s_log_len, fmt, ap);
    va_end(ap);
    s_log_len += (size_t)n;
    s_log[s_log_len++] = '\n';
    s_log[s_log_len] = '\0';
}

static void fail(const char *fmt, ...) {
    va_list ap;
    printf("  FAIL %s: ", s_case);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
    _exit(1);
}
#define CHECK(c) do { if (!(c)) fail("line %d: %s\nlog:\n%s", __LINE__, #c, s_log); } while (0)

/* The log since the last look is want */
static void expect_at(int line, const char *want) {
    if (strcmp(s_log, want) != 0) fail("line %d\nwants:\n%sgot:\n%s", line, want, s_log);
    s_log_len = 0;
    s_log[0] = '\0';
}
#define EXPECT(want) expect_at(__LINE__, want)

static char s_read[512]; /* the "read" of the last decided If step */
static char s_waits[32]; /* the device that the last waiting one names, for the remotes */
static void on_progress(const char *activity, orch_state_t state, int step, int total, const char *desc, int step_error,
                        int failed, void *user) {
    const orch_frame_t *f = orch_progress_frame();
    (void)activity; (void)state; (void)step_error; (void)failed; (void)user;
    if (!f || !f->result) return;
    if (strcmp(f->result, "decided") == 0) {
        char *read = cJSON_PrintUnformatted(f->read);
        snprintf(s_read, sizeof(s_read), "%s", read);
        free(read);
        note("#%d/%d %s %s", step, total, f->condition, f->branch);
    } else if (strcmp(f->result, "not_taken") == 0) note("#%d-%d %s left out", step, f->last_step, f->branch);
    else if (strcmp(f->result, "waiting") == 0 && strstr(desc, ": If")) {
        snprintf(s_waits, sizeof(s_waits), "%s", f->device);
        note("#%d/%d waits", step, total);
    }
}

/* ---- the senders: no time passes ---- */

int g_dry_run = 0;
int g_log_level = 0;
__thread ha_send_ctx_t *g_ha_ctx;
__thread int g_macro_step;
__thread int g_timed_hold;

static cJSON *device_copy(const char *id) {
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap), *d = NULL;
    cJSON *found = NULL;
    cJSON_ArrayForEach(d, cJSON_GetObjectItemCaseSensitive(root, "devices")) {
        const char *did = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(d, "id"));
        if (did && strcmp(did, id) == 0) { found = cJSON_Duplicate(d, 1); break; }
    }
    config_store_release(&snap);
    return found;
}

int hw_device_bt_host(const char *device_id, char *out, size_t outlen) {
    cJSON *d = device_copy(device_id);
    const char *addr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(d, "bdaddr"));
    if (addr) snprintf(out, outlen, "%s", addr);
    cJSON_Delete(d);
    return addr != NULL;
}
int hw_device_bt_host_inst(const char *device_id, char *out, size_t outlen, char *inst) {
    if (inst) strcpy(inst, "default"); /* one adapter (bt_route.h) */
    return hw_device_bt_host(device_id, out, outlen);
}

/* a command named Acked... is confirmed (s_acks: by the test), the others confirm nothing */
int hw_device_command_unconfirmed_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                      const char *transport, const char *plugin_id) {
    (void)target; (void)match_mode; (void)command_id; (void)transport; (void)plugin_id;
    return !command || strncmp(command, "Acked", 5) != 0;
}
int hw_device_command_is_bt(const char *target, int match_mode, const char *command) {
    (void)target; (void)match_mode; (void)command; return 0;
}

cJSON *hw_device_command_copy_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                  const char *transport, const char *plugin_id) {
    (void)match_mode; (void)transport; (void)plugin_id;
    cJSON *d = device_copy(target), *found = NULL;
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(d, "commands")) {
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "id"));
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name"));
        if ((command_id && id && strcmp(id, command_id) == 0) || (command && name && strcasecmp(name, command) == 0)) {
            found = cJSON_Duplicate(c, 1);
            break;
        }
    }
    cJSON_Delete(d);
    return found;
}

static unsigned s_acks; /* the token of the last Acked... command */
static void (*s_in_send)(void); /* while the next command goes out */
int hw_device_command_send_ref(const char *target, int match_mode, const char *command_id, const char *command,
                               const char *transport, const char *plugin_id, int action, int value) {
    (void)match_mode; (void)command_id; (void)transport; (void)plugin_id; (void)value;
    if (action == HW_BTN_ACTION_RELEASE || action == HW_BTN_ACTION_REPEAT) return 0;
    int refused = strncmp(command, "Refused", 7) == 0;
    note("%s %s%s", target, command, refused ? " refused" : "");
    if (refused) return HW_ERR_QUEUE_FULL;
    stub_command(target, command);
    void (*hook)(void) = s_in_send;
    s_in_send = NULL;
    if (hook) hook();
    if (g_ha_ctx && strncmp(command, "Acked", 5) == 0) {
        s_acks = g_ha_ctx->step_token;
        g_ha_ctx->step_begun = 1;
    }
    return 0;
}

int hw_device_bt_disconnect(const char *device_id) { (void)device_id; return 0; }
int hw_ir_cancel(uint8_t ports) { (void)ports; return 0; }
void hw_ir_hold_next_press_for(uint32_t hold_ms) { (void)hold_ms; }
uint32_t hw_last_send_wait_ms(void) { return 0; }
int hw_ir_send_harmony_keycode(const char *k, uint8_t ports, int repeats) { (void)k; (void)ports; (void)repeats; return 0; }
int hw_ir_send_pronto(const char *p, uint8_t ports, int repeats) { (void)p; (void)ports; (void)repeats; return 0; }
int hw_send_result_http(int rc, const char **text) { if (text) *text = NULL; return rc == 0 ? 200 : 0; }
int hw_device_command_transport_off_ref(const char *t, int m, const char *i, const char *c, const char *tr, const char *p) {
    (void)t; (void)m; (void)i; (void)c; (void)tr; (void)p; return 0;
}
int hw_device_command_never_ir(const char *t, int m, const char *i, const char *c, const char *tr, const char *p) {
    (void)t; (void)m; (void)i; (void)c; (void)tr; (void)p; return 0;
}
int hw_device_command_ha_check_ref(const char *t, int m, const char *i, const char *c, const char *tr, const char *p) {
    (void)t; (void)m; (void)i; (void)c; (void)tr; (void)p; return 0;
}
int hw_device_command_ha_class_ref(const char *t, int m, const char *i, const char *c, const char *tr, const char *p,
                                   char *cls, size_t len) {
    (void)t; (void)m; (void)i; (void)c; (void)tr; (void)p;
    if (cls && len) cls[0] = '\0';
    return 0;
}
int ha_command_bridge_connected(void) { return 0; }
void hw_plugin_last_req_id(char *out, size_t len) { if (len) out[0] = '\0'; }
void plugin_ipc_forget(const char *id) { (void)id; }
void plugin_ipc_track_begin(void) {}
void plugin_ipc_track_end(void) {}
int plugin_ipc_check_reply(const char *id, int *ok, char *reason, size_t len) {
    (void)id; (void)ok; (void)reason; (void)len; return 0;
}
int bt_migrate_legacy_state(const char *dir, void (*log)(const char *)) { (void)dir; (void)log; return 0; }
void state_watch_notify_config_changed(const char *file) { (void)file; }
int hub_events_subscribe(hub_event_sink_fn fn, void *user) { (void)fn; (void)user; return 0; }
void hub_events_emit(hub_event_type_t type, cJSON *payload) { (void)type; cJSON_Delete(payload); }

/* ---- the configuration ---- */

/* tv, amp, late, slow, flip, flop and flap have a power (a power step takes 250 ms; the last five warm up; the power off
 * of slow is verified; flip, flop and flap have only a toggle, and a lamp that goes off after it, flop and flap also a fan
 * and a lift with a gap of 1 s between them; flap's lamp aborts; solo has a toggle only), key has none: its commands are what most branches do. menu has an input
 * menu and one input with a command, menu2 the same with a command that is refused, menu3 with one that is confirmed. box wakes by its key Up. */
#define CMD(name) "{\"name\":\"" name "\",\"raw\":\"F9470P0230S0230P0230S9999\",\"port\":7}"
#define MENU(id, cmd) DEV(id, "\"isPowerAlwaysOn\":true,\"commands\":[" CMD("Source") "," CMD("Down") "," CMD("Up") "," CMD("Select") "," CMD(cmd) "]," \
        "\"inputs\":[{\"name\":\"TV\"},{\"name\":\"Hdmi1\"},{\"name\":\"Hdmi2\"},{\"name\":\"Hdmi3\",\"command\":\"" cmd "\"}]," \
        "\"inputSwitching\":{\"mode\":\"current\",\"open\":\"Source\",\"next\":\"Down\",\"previous\":\"Up\",\"confirm\":\"Select\"," \
        "\"menuDelayMs\":100,\"stepDelayMs\":100}")
#define DEV(id, rest) "{\"id\":\"" id "\",\"name\":\"" id "\",\"type\":\"Television\",\"powerOnDelay\":0,\"interDeviceDelay\":0," \
                      "\"interKeyDelay\":0," rest "}"
#define FLOP(id, rule) "{\"id\":\"" id "\",\"name\":\"" id "\",\"type\":\"Television\",\"powerOnDelay\":3000,\"commands\":[" CMD("PowerToggle") "," \
        CMD("AckedLamp") "," CMD("Fan") "," CMD("Lift") "],\"powerOffSequence\":[{\"type\":\"Command\",\"command\":\"PowerToggle\",\"delay\":100}," \
        "{\"type\":\"Command\",\"command\":\"AckedLamp\",\"delay\":100,\"complete\":\"acked\"" rule "}," \
        "{\"type\":\"Command\",\"command\":\"Fan\",\"delay\":1000},{\"type\":\"Command\",\"command\":\"Lift\",\"delay\":100}]}"
static const char k_devices[] = "{\"devices\":["
    DEV("tv", "\"commands\":[" CMD("PowerOn") "," CMD("PowerOff") "," CMD("Hdmi1") "," CMD("Hdmi2") "," CMD("Vol") "," CMD("AckedMute")
        "],\"inputs\":[{\"name\":\"Hdmi1\",\"command\":\"Hdmi1\"},{\"name\":\"Hdmi2\",\"command\":\"Hdmi2\"}]") ","
    DEV("amp", "\"commands\":[" CMD("PowerOn") "," CMD("PowerOff") "," CMD("Cd") "," CMD("Vol") "]") ","
    "{\"id\":\"late\",\"name\":\"late\",\"type\":\"Television\",\"powerOnDelay\":3000,\"commands\":[" CMD("PowerOn") "," CMD("PowerOff") "]},"
    DEV("box", "\"bdaddr\":\"box\",\"isPowerAlwaysOn\":true,\"powerOnSequence\":[{\"type\":\"Command\",\"command\":\"Up\"}],\"commands\":["
        CMD("Up") "," CMD("Down") ",{\"name\":\"Rise\",\"class\":\"wake\",\"raw\":\"F9470P0230S0230P0230S9999\",\"port\":7},"
        "{\"name\":\"UpMacro\",\"transport\":\"macro\",\"macroSteps\":[{\"command\":\"Down\"},{\"command\":\"Up\"}]},"
        "{\"name\":\"RiseMacro\",\"transport\":\"macro\",\"macroSteps\":[{\"command\":\"Rise\"}]}]") ","
    DEV("key", "\"isPowerAlwaysOn\":true,\"commands\":[" CMD("A") "," CMD("B") "," CMD("C") "," CMD("D") "," CMD("E") "," CMD("F") "," CMD("Refused") ","
        "{\"name\":\"Twice\",\"transport\":\"macro\",\"macroSteps\":[{\"command\":\"E\"},{\"delay\":100},{\"command\":\"F\"}]}]") ","
    MENU("menu", "Hdmi3") "," MENU("menu2", "RefusedHdmi3") "," MENU("menu3", "AckedHdmi3") ","
    "{\"id\":\"slow\",\"name\":\"slow\",\"type\":\"Television\",\"powerOnDelay\":3000,\"commands\":[" CMD("PowerOn") "," CMD("PowerOff") "],"
        "\"powerOffSequence\":[{\"type\":\"Command\",\"command\":\"PowerOff\",\"delay\":100,\"complete\":\"verified\","
        "\"verify\":{\"condition\":\"off\",\"timeout_ms\":5000}}]},"
    "{\"id\":\"flip\",\"name\":\"flip\",\"type\":\"Television\",\"powerOnDelay\":3000,\"commands\":[" CMD("PowerToggle") "," CMD("AckedLamp") "],"
        "\"powerOffSequence\":[{\"type\":\"Command\",\"command\":\"PowerToggle\",\"delay\":100},"
        "{\"type\":\"Command\",\"command\":\"AckedLamp\",\"delay\":100,\"complete\":\"acked\"}]},"
    "{\"id\":\"solo\",\"name\":\"solo\",\"type\":\"Television\",\"powerOnDelay\":3000,\"commands\":[" CMD("PowerToggle") "]},"
    FLOP("flop", "") "," FLOP("flap", ",\"on_fail\":\"abort\"")
    "]}";

#define S(dev, cmd) "{\"type\":\"Command\",\"deviceId\":\"" dev "\",\"command\":\"" cmd "\",\"delay\":100}"
#define WAIT(ms) "{\"type\":\"Delay\",\"delay\":" #ms "}"
#define SWITCHED "{\"type\":\"Switched\"}"
#define ON(dev, more) "{\"deviceId\":\"" dev "\",\"is\":\"on\"" more "}"
#define IS(dev, is, more) "{\"deviceId\":\"" dev "\",\"is\":\"" is "\"" more "}"
#define START ",\"at\":\"start\""
#define IF(when, unknown, then, other) "{\"type\":\"If\",\"when\":" when ",\"on_unknown\":\"" unknown "\",\"then\":[" then "],\"else\":[" other "]}"
#define ACT(id, devs, start, stop, more) "{\"id\":\"" id "\",\"name\":\"" id "\",\"type\":\"Custom\",\"deviceIds\":[" devs "],\"startSequence\":[" \
                                         start "],\"stopSequence\":[" stop "]" more "}"

static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0) fail("cannot write %s", path);
}

/* The daemon starts with these activities, in the activity from (NULL: the one it was in) */
static void begin(const char *activities, const char *from) {
    char *text = NULL;
    mkdir("/data/harmony", 0755);
    mkdir("/data/harmony/config", 0755);
    write_text(HARMONY_DEVICES_FILE, k_devices);
    if (asprintf(&text, "{\"activities\":[%s]}", activities) < 0) fail("no memory");
    cJSON *json = cJSON_Parse(text);
    if (!json) fail("activities: %s", text);
    cJSON_Delete(json);
    write_text(HARMONY_ACTIVITIES_FILE, text);
    free(text);
    if (from) write_text("/data/harmony/current_activity", from);
    config_store_init();
    orch_set_progress_callback(on_progress, NULL);
    orch_init();
}

/* every pass that has something to do now: the machine's thread does the next one at once */
static int passes(void) {
    int busy = 0;
    for (int i = 0; i < 6; i++) busy = orch_tick();
    return busy;
}
/* to ms after the begin of the case */
static void run_to(uint64_t ms) {
    for (; s_now_ms - T0_MS < ms; s_now_ms += 10) passes();
}
/* until nothing is left to send */
static void run_out(void) {
    for (int i = 0; passes() || orch_is_sending(); i++) {
        if (i > 6000) fail("never came to rest\n%s", s_log);
        s_now_ms += 10;
    }
}
static void go(const char *activity) {
    int rc = orch_switch_activity(activity, 0, NULL, 0);
    if (rc < 0) fail("switch to %s: %d", activity, rc);
}
static int help(const char *activity) {
    orch_toggle_t toggles[4];
    size_t nt = 0;
    return orch_repair_activity(activity, 0, toggles, 4, &nt, NULL, 0, NULL, NULL, 0);
}

static int restart(const char *activity) {
    return orch_restart_activity(activity, 0, NULL, 0);
}
/* both send the start sequence of the running activity again, with the branches it took */
static int (*const k_again[])(const char *) = {help, restart};

/* ---- the cases ---- */

/* the branch by the state now, the delays of the steps around it, the numbers: an activity without a Switched
 * marker gets one, number 7 */
static void c_now(void) {
    begin(ACT("a", "\"key\"", S("key", "A") "," IF(ON("tv", ""), "else", S("key", "B") "," S("key", "C"), S("key", "D")) "," S("key", "E"), "", ""), "-1");
    dev_says("tv", 1, "");
    go("a");
    run_out();
    EXPECT("0 key A\n100 #2/7 true then\n100 #5-5 else left out\n100 key B\n200 key C\n300 key E\n");
    CHECK(strcmp(s_read, "[{\"deviceId\":\"tv\",\"from\":\"state\",\"available\":true,\"power\":\"on\",\"input\":null}]") == 0);
}

static void c_else(void) {
    begin(ACT("a", "\"key\"", IF(ON("tv", ""), "then", S("key", "B") "," S("key", "C"), S("key", "D")) "," S("key", "E"), "", ""), "-1");
    dev_says("tv", 0, "");
    go("a");
    run_out();
    EXPECT("0 #1/6 false else\n0 #2-3 then left out\n0 key D\n100 key E\n");
}

/* nothing is known: the branch that on_unknown names, also an empty one */
static void c_unknown(void) {
    begin(ACT("a", "\"key\"", IF(ON("tv", ""), "then", S("key", "B"), S("key", "D")) "," IF(ON("tv", ""), "else", S("key", "B"), "") ","
              S("key", "E"), "", ""), "-1");
    go("a");
    run_out();
    EXPECT("0 #1/7 unknown then\n0 #3-3 else left out\n0 key B\n100 #4/7 unknown else\n100 #5-5 then left out\n100 key E\n");
    CHECK(strcmp(s_read, "[{\"deviceId\":\"tv\",\"from\":\"state\",\"power\":\"unknown\",\"input\":null}]") == 0);
}

/* link_up and available */
static void c_link(void) {
    begin(ACT("a", "\"key\"", IF(IS("box", "link_up", ""), "else", S("key", "A"), S("key", "B")) ","
              IF(IS("tv", "available", ""), "else", S("key", "C"), S("key", "D")), "", ""), "-1");
    dev_says_at("box", 1, "", stub_now_ms(), 1);
    dev_says("tv", -1, "");
    go("a");
    run_out();
    EXPECT("0 #1/7 true then\n0 #3-3 else left out\n0 key A\n100 #4/7 false else\n100 #5-5 then left out\n100 key D\n");
    go("-1");
    run_out();
    s_bt_down = 1; /* hub_btstack does not run: unknown */
    s_log_len = 0;
    s_now_ms = T0_MS;
    go("a");
    run_to(50);
    EXPECT("0 #1/7 unknown else\n0 #2-2 then left out\n0 key B\n");
}

/* The TV has just got a command: its old state says nothing, and a probe that lags may repeat it. With a wait
 * the If step takes the first state that counts. */
static const char k_lag[] = ACT("a", "\"tv\"", S("tv", "Hdmi2") "," IF(IS("tv", "input", ",\"value\":\"Hdmi2\",\"wait_ms\":3000"), "else",
                                S("key", "A"), S("key", "B")) "," S("key", "C"), "", "") ","
                            ACT("b", "\"tv\"", S("tv", "Hdmi2") "," IF(IS("tv", "input", ",\"value\":\"Hdmi2\""), "else",
                                S("key", "A"), S("key", "B")) "," S("key", "C"), "", "");
static void c_lag(void) {
    begin(k_lag, "-1");
    dev_says("tv", 1, "Hdmi1");
    go("a");
    run_to(500);
    dev_says_at("tv", 1, "Hdmi1", stub_now_ms() - 600, 0); /* read before the command */
    run_to(1000);
    EXPECT("0 tv PowerOn\n250 tv Hdmi2\n350 #3/7 waits\n");
    dev_says("tv", 1, "Hdmi2");
    run_out();
    EXPECT("1000 #3/7 true then\n1000 #5-5 else left out\n1000 key A\n1100 key C\n");
}

/* the same without a wait: unknown at once */
static void c_lag_no_wait(void) {
    begin(k_lag, "-1");
    dev_says("tv", 1, "Hdmi1");
    go("b");
    run_out();
    EXPECT("0 tv PowerOn\n250 tv Hdmi2\n350 #3/7 unknown else\n350 #4-4 then left out\n350 key B\n450 key C\n");
}

/* the reporter goes silent during the wait: its end is no failure, the If decides with what it has */
static void c_silent(void) {
    begin(k_lag, "-1");
    dev_says("tv", 1, "Hdmi1");
    go("a");
    run_to(700);
    dev_silent();
    orch_state_changed();
    run_out();
    EXPECT("0 tv PowerOn\n250 tv Hdmi2\n350 #3/7 waits\n3350 #3/7 unknown else\n3350 #4-4 then left out\n3350 key B\n3450 key C\n");
}

/* one part that decides is enough; the wait is the longest of the parts that are unknown */
static void c_parts(void) {
    begin(ACT("a", "\"key\"", IF("{\"all\":[" ON("tv", ",\"wait_ms\":5000") "," ON("amp", "") "]}", "then", S("key", "A"), S("key", "B")), "", "") ","
          ACT("b", "\"key\"", IF("{\"any\":[" ON("tv", ",\"wait_ms\":1000") "," ON("amp", ",\"wait_ms\":2000") "]}", "then", S("key", "C"), S("key", "D")), "", ""), "-1");
    dev_says("amp", 0, "");
    go("a");
    run_out();
    EXPECT("0 #1/4 false else\n0 #2-2 then left out\n0 key B\n");
    dev_silent();
    s_now_ms = T0_MS + 1000;
    go("b");
    run_to(2500);
    dev_says("tv", 0, ""); /* its own wait is over, but the other part still waits: what is known counts */
    run_out();
    EXPECT("1000 #1/4 waits\n3000 #1/4 unknown then\n3000 #3-3 else left out\n3000 key C\n");
}

/* The start snapshot: "was it on before" is not what the power steps made of it. A switch that takes over keeps
 * it, the next one from rest takes a new one. */
static const char k_snap[] = ACT("a", "\"tv\"", IF(ON("tv", START), "else", S("key", "A"), S("key", "B")) "," WAIT(1000) "," S("key", "C"), "", "") ","
                             ACT("b", "\"tv\"", IF(ON("tv", START), "else", S("key", "D"), S("key", "E")) "," S("key", "F"), "", "");
static void c_start(void) {
    begin(k_snap, "-1");
    dev_says("tv", 0, "");
    go("a");
    run_to(100); /* the power step has gone out */
    EXPECT("0 tv PowerOn\n");
    dev_says("tv", 1, "");
    run_to(800);
    EXPECT("250 #2/7 false else\n250 #3-3 then left out\n250 key B\n");
    CHECK(strcmp(s_read, "[{\"deviceId\":\"tv\",\"from\":\"state\",\"at\":\"start\",\"available\":true,\"power\":\"off\",\"input\":null}]") == 0);
    go("b");
    run_out();
    EXPECT("800 #1/5 false else\n800 #2-2 then left out\n800 key E\n900 key F\n");
    s_now_ms = T0_MS + 5000;
    go("a");
    run_out();
    EXPECT("5000 #1/6 true then\n5000 #3-3 else left out\n5000 key A\n6100 key C\n");
}

/* A power off that takes over a switch keeps the switch's snapshot; one from rest has its own */
static void c_start_off(void) {
    begin(ACT("a", "\"tv\"", "", S("key", "A") "," WAIT(1000) "," IF(ON("tv", START), "else", S("key", "B"), S("key", "C")), "") ","
          ACT("b", "\"key\"", S("key", "D"), "", ""), "a");
    dev_says("tv", 0, "");
    go("b");
    run_to(500);
    dev_says("tv", 1, "");
    go("-1");
    run_out();
    EXPECT("0 key A\n500 #1/5 false else\n500 #2-2 then left out\n500 key C\n600 tv PowerOff\n");
    s_now_ms = T0_MS + 5000;
    go("a");
    run_out();
    dev_says("tv", 1, "");
    s_log_len = 0;
    s_now_ms = T0_MS + 10000;
    go("-1");
    run_out();
    EXPECT("10000 key A\n11100 #3/7 true then\n11100 #5-5 else left out\n11100 key B\n11200 tv PowerOff\n");
}

/* a failed transition that is asked again keeps the snapshot too, and so does one that was cancelled */
static void c_retry(void) {
    begin(ACT("a", "\"tv\"", "{\"type\":\"Command\",\"deviceId\":\"key\",\"command\":\"Refused\",\"delay\":100,\"on_fail\":\"abort\"},"
              IF(ON("tv", START), "else", S("key", "A"), S("key", "B")), "", "") "," ACT("b", "\"tv\"", WAIT(2000) ","
              IF(ON("tv", START), "else", S("key", "C"), S("key", "D")), "", ""), "-1");
    dev_says("tv", 0, "");
    go("a");
    run_to(1000);
    dev_says("tv", 1, "");
    go("b");
    run_to(1500);
    orch_cancel();
    run_to(1600);
    EXPECT("0 tv PowerOn\n250 key Refused refused\n");
    go("b");
    run_out();
    EXPECT("3600 #2/5 false else\n3600 #3-3 then left out\n3600 key D\n");
}

/* The snapshot that a cancelled or a failed transition left is used for 5 minutes after its end, then a new one is
 * taken. How long a transition that is taken over has run does not matter. */
static void c_retry_late(void) {
    static const char acts[] = ACT("a", "\"tv\"", WAIT(400000) "," S("key", "Refused") "," IF(ON("tv", START), "else", S("key", "A"), S("key", "B")), "", "") ","
        ACT("b", "\"tv\"", IF(ON("tv", START), "else", S("key", "C"), S("key", "D")), "", "") ","
        ACT("c", "\"tv\"", WAIT(1000) ",{\"type\":\"Command\",\"deviceId\":\"key\",\"command\":\"Refused\",\"on_fail\":\"abort\"}", "", "");
    for (int fails = 0; fails < 2; fails++) {
        for (int late = 0; late < 2; late++) {
            begin(acts, "-1");
            s_ndev = 0;
            s_now_ms = T0_MS;
            dev_says("tv", 0, "");
            go(fails ? "c" : "a");
            if (!fails) run_to(1250);
            else run_out();
            const uint64_t end = s_now_ms;
            if (!fails) orch_cancel();
            else CHECK(end - T0_MS >= 1250 && end - T0_MS <= 1270);
            dev_says("tv", 1, "");
            s_log_len = 0;
            /* a failed one ended in the pass at 1250 */
            s_now_ms = (fails ? T0_MS + 1250 : end) + 300000 + (uint64_t)late;
            go("b");
            run_out();
            CHECK(strstr(s_log, late ? "true then" : "false else"));
            CHECK(strstr(s_log, late ? "key C" : "key D"));
            s_log_len = 0;
        }
    }
    begin(acts, "-1");
    s_ndev = 0;
    s_now_ms = T0_MS;
    dev_says("tv", 0, "");
    go("a");
    run_to(1000);
    dev_says("tv", 1, "");
    run_to(399000);
    go("b");
    run_out();
    CHECK(strstr(s_log, "false else"));
}

/* a switch, a cancel and a power off while the machine waits at an If step: nothing of its sequence follows */
static const char k_wait[] = ACT("a", "\"tv\"", IF(ON("key", ",\"wait_ms\":20000"), "then", S("key", "A"), S("key", "B")) "," S("key", "C"), S("key", "D"), "") ","
                             ACT("b", "\"tv\"", S("key", "E"), "", "");
static void c_wait_switch(void) {
    begin(k_wait, "-1");
    go("a");
    run_to(1000);
    EXPECT("0 tv PowerOn\n250 #2/6 waits\n");
    go("b");
    run_out();
    EXPECT("1000 key E\n");
    CHECK(strcmp(orch_get_current_activity(), "b") == 0);
}
static void c_wait_cancel(void) {
    begin(k_wait, "-1");
    go("a");
    run_to(1000);
    orch_cancel();
    run_to(25000);
    EXPECT("0 tv PowerOn\n250 #2/6 waits\n");
    go("a"); /* the next transition decides anew */
    run_to(26000);
    dev_says("key", 1, "");
    run_out();
    EXPECT("25000 #1/5 waits\n26000 #1/5 true then\n26000 #3-3 else left out\n26000 key A\n26100 key C\n");
}
static void c_wait_off(void) {
    begin(k_wait, "-1");
    go("a");
    run_to(1000);
    go("-1");
    run_out();
    EXPECT("0 tv PowerOn\n250 #2/6 waits\n1000 tv PowerOff\n");
}

/* a switch in the middle of a branch: at the next step boundary, its other steps do not go out */
static void c_in_branch(void) {
    begin(ACT("a", "\"tv\"", IF(ON("tv", START), "else", "", S("key", "A") "," WAIT(1000) "," S("key", "B")) "," S("key", "C"), "", "") ","
          ACT("b", "\"tv\"", S("key", "D"), "", ""), "-1");
    dev_says("tv", 0, "");
    go("a");
    run_to(700);
    go("b");
    run_out();
    EXPECT("0 tv PowerOn\n250 #2/7 false else\n250 key A\n700 key D\n");
}

/* An If step after the Switched marker: the later steps of its tail move by its wait and by the branch that
 * runs (none of them had been counted) */
static void c_tail(void) {
    begin(ACT("a", "\"key\"", S("key", "A") "," SWITCHED "," S("key", "B") "," IF(ON("tv", ",\"wait_ms\":2000"), "else", S("key", "C") "," WAIT(300) ","
              S("key", "D"), S("key", "E")) "," S("key", "F") "," WAIT(200) "," S("key", "A"), "", ""), "-1");
    go("a");
    run_to(1000);
    CHECK(!orch_is_busy() && orch_is_sending());
    dev_says("tv", 1, "");
    run_out();
    EXPECT("0 key A\n100 key B\n200 #4/9 waits\n1000 #4/9 true then\n1000 #7-7 else left out\n1000 key C\n1400 key D\n1500 key F\n1800 key A\n");
}

/* a switch, or a cancel, while the tail waits at its If step drops the rest of it */
static void c_tail_switch(void) {
    for (int cancel = 0; cancel < 2; cancel++) {
        begin(ACT("a", "\"key\"", SWITCHED "," IF(ON("tv", ",\"wait_ms\":3000"), "then", S("key", "A"), S("key", "B")) "," S("key", "C"), "", "") ","
              ACT("b", "\"key\"", S("key", "D"), "", ""), "-1");
        s_now_ms = T0_MS;
        go("a");
        run_to(1000);
        if (cancel) orch_cancel();
        else go("b");
        CHECK(orch_is_sending() == !cancel);
        run_to(5000);
        if (cancel) EXPECT("0 #2/5 waits\n");
        else EXPECT("0 #2/5 waits\n1000 key D\n");
    }
}

/* A power off that waits on the start's tail for the end of its device's power-on is neither held up nor moved
 * by an If step there */
static void c_tail_off(void) {
    for (int known = 0; known < 2; known++) {
        begin(ACT("a", "\"late\"", S("key", "A"), "", "") "," ACT("b", "\"key\"", SWITCHED "," IF(ON("tv", ",\"wait_ms\":20000"), "else",
              S("key", "B") "," WAIT(4000), S("key", "C")) "," S("key", "D"), "", ""), "-1");
        s_now_ms = T0_MS;
        go("a");
        run_to(200);
        go("b");
        run_to(1000);
        if (known) dev_says("tv", 1, "");
        run_out();
        if (known) EXPECT("0 late PowerOn\n200 late PowerOff\n700 #3/7 waits\n1000 #3/7 true then\n1000 #5-5 else left out\n1000 key B\n"
                          "3500 late PowerOff\n5100 key D\n");
        else EXPECT("0 late PowerOn\n200 late PowerOff\n700 #3/7 waits\n3500 late PowerOff\n20700 #3/7 unknown else\n20700 #4-4 then left out\n"
                    "20700 key C\n20800 key D\n");
    }
}

/* So is one whose steps wait for their acknowledgement, on a track of its own; a step of the start's own tail
 * goes behind the If step, not behind that wait */
static void c_tail_off_acked(void) {
    begin(ACT("a", "\"flip\"", S("key", "A"), "", "") "," ACT("b", "\"key\"", SWITCHED "," IF(ON("tv", ",\"wait_ms\":20000"), "else",
          S("key", "B"), S("key", "C")) ",{\"type\":\"Command\",\"deviceId\":\"tv\",\"command\":\"AckedMute\",\"delay\":100,\"complete\":\"acked\"},"
          S("key", "D"), "", ""), "-1");
    go("a");
    run_to(200);
    go("b");
    run_to(4000);
    EXPECT("0 flip PowerToggle\n200 tv PowerOn\n450 #5/9 waits\n3500 flip PowerToggle\n3600 flip AckedLamp\n");
    dev_says("tv", 1, "");
    run_to(4200);
    EXPECT("4000 #5/9 true then\n4000 #7-7 else left out\n4000 key B\n4100 tv AckedMute\n");
    orch_step_result(s_acks - 1, "acked", ""); /* the lamp: D waits for the mute */
    run_to(4500);
    EXPECT("");
    orch_step_result(s_acks, "acked", "");
    run_out();
    EXPECT("4500 key D\n");
    /* acknowledged while the If step still waits: the steps behind that one do not move */
    dev_says("tv", -1, "");
    go("-1");
    run_out();
    s_now_ms = T0_MS;
    s_log_len = 0;
    go("a");
    run_to(200);
    go("b");
    run_to(3700);
    s_log_len = 0;
    orch_step_result(s_acks, "acked", "");
    run_to(4000);
    dev_says("tv", 1, "");
    run_to(4500);
    EXPECT("4000 #5/9 true then\n4000 #7-7 else left out\n4000 key B\n4100 tv AckedMute\n");
}

/* The steps of such a power off keep their gaps when one of them ends late, whether an If step waits or not; what is
 * behind a waiting If step moves only with that one */
static void c_tail_off_gaps(void) {
    for (int known = 0; known < 2; known++) {
        begin(ACT("a", "\"flop\"", S("key", "A"), "", "") "," ACT("b", "\"key\"", SWITCHED "," IF(ON("tv", ",\"wait_ms\":20000"), "else",
              S("key", "B"), S("key", "C")) "," S("key", "D"), "", ""), "-1");
        s_now_ms = T0_MS;
        if (known) dev_says("tv", 1, "");
        go("a");
        run_to(200);
        go("b");
        run_to(5600);
        s_log_len = 0;
        orch_step_result(s_acks, "acked", "");
        run_to(7000);
        EXPECT("5600 flop Fan\n6600 flop Lift\n");
        if (known) continue;
        dev_says("tv", 1, "");
        run_out();
        EXPECT("7000 #6/9 true then\n7000 #8-8 else left out\n7000 key B\n7100 key D\n");
    }
}

/* A step of such a power off that ends late, never or with an abort does nothing to the steps behind the If step,
 * also when that one is decided meanwhile */
static void c_tail_off_apart(void) {
    enum { ACKED, NEVER, ABORT };
    for (int how = ACKED; how <= ABORT; how++) {
        begin(ACT("a", "\"flop\"", S("key", "A"), "", "") "," ACT("x", "\"flap\"", S("key", "A"), "", "") "," ACT("b", "\"key\"", SWITCHED ","
              IF(ON("tv", ",\"wait_ms\":20000"), "else", S("key", "B"), S("key", "C")) "," S("key", "D"), "", ""), "-1");
        s_now_ms = T0_MS;
        dev_says("tv", -1, "");
        go(how == ABORT ? "x" : "a");
        run_to(200);
        go("b");
        run_to(4000);
        s_log_len = 0;
        if (how == ABORT) orch_step_result(s_acks, "failed", "no answer");
        if (how != NEVER) run_to(4600);
        if (how != NEVER) dev_says("tv", 1, "");
        if (how == ACKED) {
            run_to(5600);
            orch_step_result(s_acks, "acked", "");
        }
        run_out();
        if (how == ACKED) EXPECT("4600 #6/9 true then\n4600 #8-8 else left out\n4600 key B\n4700 key D\n5600 flop Fan\n6600 flop Lift\n");
        if (how == NEVER) EXPECT("20200 #6/9 unknown else\n20200 #7-7 then left out\n20200 key C\n20300 key D\n23600 flop Fan\n24600 flop Lift\n");
        if (how == ABORT) EXPECT("4600 #6/9 true then\n4600 #8-8 else left out\n4600 key B\n4700 key D\n");
    }
}

/* Without an If step on that tail it is one queue, as ever: a step planned after the one that waits goes out after it,
 * and moves with it. An If step on the stop sequence's tail makes no difference. */
static void c_tail_off_plain(void) {
    begin(ACT("a", "\"flop\"", S("key", "A"), "", "") "," ACT("b", "\"key\"", SWITCHED "," WAIT(3800) "," S("key", "D"), "", ""), "-1");
    go("a");
    run_to(200);
    go("b");
    run_to(5600);
    orch_step_result(s_acks, "acked", "");
    run_out();
    EXPECT("0 flop PowerToggle\n3500 flop PowerToggle\n3600 flop AckedLamp\n5600 flop Fan\n5900 key D\n6600 flop Lift\n");

    orch_device_power_info_t info;
    begin(ACT("a", "\"slow\"", "", S("key", "A") "," SWITCHED "," IF(ON("tv", ""), "else", S("key", "B"), S("key", "C")), "") ","
          ACT("b", "\"key\"", SWITCHED "," WAIT(3800) "," S("key", "D"), "", ""), "a");
    s_now_ms = T0_MS;
    dev_says("slow", 0, "");
    CHECK(orch_power_device("slow", 1, 0, &info, NULL) == 0);
    run_to(200);
    go("b");
    run_to(500);
    dev_says("slow", 0, "");
    run_to(1000);
    dev_says("slow", -1, "");
    run_to(5600);
    dev_says("slow", 0, "");
    run_out();
    EXPECT("0 slow PowerOn\n200 key A\n300 #5/9 unknown else\n300 #6-6 then left out\n300 key C\n300 slow PowerOff\n3600 slow PowerOff\n"
           "5600 key D\n");
}

/* Two of them on one tail are one part: the second goes behind the wait of the first, the If step does not */
static void c_tail_off_two(void) {
    begin(ACT("a", "\"flop\",\"flip\"", S("key", "A"), "", "") "," ACT("b", "\"key\"", SWITCHED "," IF(ON("tv", ",\"wait_ms\":20000"), "else",
          S("key", "B"), S("key", "C")), "", ""), "-1");
    go("a");
    run_to(1300);
    go("b");
    run_to(5000);
    dev_says("tv", 1, "");
    run_to(5300);
    orch_step_result(s_acks, "acked", "");
    run_to(7000);
    orch_step_result(s_acks, "acked", "");
    run_out();
    EXPECT("0 flop PowerToggle\n500 flip PowerToggle\n1300 #8/10 waits\n3500 flop PowerToggle\n3600 flop AckedLamp\n"
           "5000 #8/10 true then\n5000 #10-10 else left out\n5000 key B\n5300 flop Fan\n5600 flip PowerToggle\n5700 flip AckedLamp\n"
           "7000 flop Lift\n");
}

/* and one that is verified: the state shows it off while the If step waits */
static void c_tail_off_verified(void) {
    begin(ACT("a", "\"slow\"", S("key", "A"), "", "") "," ACT("b", "\"key\"", SWITCHED "," IF(ON("amp", ",\"wait_ms\":20000"), "else",
          S("key", "B"), S("key", "C")), "", ""), "-1");
    dev_says("slow", 0, "");
    go("a");
    run_to(200);
    go("b");
    run_to(500);
    dev_says("slow", 0, "");
    run_to(1000);
    dev_says("slow", -1, "");
    run_to(4000);
    dev_says("amp", 0, "");
    run_to(4500);
    dev_says("slow", 0, "");
    run_out();
    EXPECT("0 slow PowerOn\n200 slow PowerOff\n500 #3/6 waits\n3700 slow PowerOff\n4000 #3/6 false else\n4000 #4-4 then left out\n4000 key C\n");
}

/* A step of the held power off that the device state leaves out saves the steps behind it a wait, not the ones behind
 * the waiting If step: their Delay stays whole */
static void c_tail_off_left(void) {
    begin(ACT("a", "\"solo\"", S("key", "A"), "", "") "," ACT("b", "\"key\"", SWITCHED "," IF(ON("tv", ",\"wait_ms\":20000"), "else",
          WAIT(5000) "," S("key", "B"), WAIT(5000) "," S("key", "C")), "", ""), "-1");
    go("a");
    run_to(500);
    dev_says("solo", 1, "");
    run_to(2500);
    go("b");
    run_to(2700);
    dev_says("solo", 0, "");
    run_to(4000);
    dev_says("tv", 1, "");
    run_out();
    EXPECT("0 solo PowerToggle\n2500 #3/5 waits\n4000 #3/5 true then\n4000 #5-5 else left out\n9000 key B\n");
}

/* Power Off runs the stop sequence with its If step; what it decides changes nothing of "everything off" */
static void c_stop(void) {
    begin(ACT("a", "\"tv\",\"amp\"", S("key", "A"), IF(IS("tv", "input", ",\"value\":\"Hdmi1\",\"wait_ms\":2000"), "then", S("key", "B"), S("key", "C")) ","
              IF(ON("amp", START), "else", S("key", "D"), ""), ""), "a");
    dev_says("amp", 1, "");
    go("-1");
    run_to(1000);
    EXPECT("0 #1/8 waits\n");
    go("-1"); /* a second press changes nothing */
    run_out();
    EXPECT("2000 #1/8 unknown then\n2000 #3-3 else left out\n2000 key B\n2100 #4/8 true then\n2100 key D\n2200 tv PowerOff\n2450 amp PowerOff\n");
    CHECK(strcmp(orch_get_current_activity(), "-1") == 0);
}

/* A power off soon after the device was switched on is repeated when its warm-up is over, however short the
 * branch is that runs before it: the plan does not count on the long one */
static void c_stop_early(void) {
    orch_device_power_info_t info;
    begin(ACT("a", "\"key\",\"late\"", "", IF(ON("amp", ""), "else", S("key", "A") "," WAIT(4000), S("key", "B")), ""), "a");
    CHECK(orch_power_device("late", 1, 0, &info, NULL) == 0);
    run_to(200);
    go("-1");
    run_out();
    EXPECT("0 late PowerOn\n200 #1/6 unknown else\n200 #2-3 then left out\n200 key B\n300 late PowerOff\n3600 late PowerOff\n");
}

/* A switch takes over from a power off inside the stop sequence's branch and back: the rest of that branch
 * goes on, the If step is not decided again */
static void c_stop_takeover(void) {
    begin(ACT("a", "\"tv\"", "", S("key", "A") "," IF(ON("tv", START), "else", S("key", "B") "," WAIT(1000) "," S("key", "C"), S("key", "D")) "," S("key", "E"), "") ","
          ACT("b", "\"amp\"", S("key", "F"), "", ""), "a");
    dev_says("tv", 1, "");
    go("-1");
    run_to(400);
    EXPECT("0 key A\n100 #2/9 true then\n100 #6-6 else left out\n100 key B\n");
    dev_says("tv", 0, "");
    go("b");
    run_out();
    EXPECT("400 key C\n500 key E\n600 tv PowerOff\n850 amp PowerOn\n1100 key F\n");
}

static void c_nested(void) {
    begin(ACT("a", "\"key\"", IF(ON("tv", ""), "else", S("key", "A") "," IF("{\"not\":" ON("amp", "") "}", "else", S("key", "B"),
              IF(IS("tv", "input", ",\"value\":\"Hdmi1\""), "else", S("key", "C"), S("key", "D")) "," S("key", "E")) "," S("key", "F"), S("key", "A")), "", ""), "-1");
    dev_says("tv", 1, "Hdmi1");
    dev_says("amp", 1, "");
    go("a");
    run_out();
    EXPECT("0 #1/11 true then\n0 #10-10 else left out\n0 key A\n100 #3/11 false else\n100 #4-4 then left out\n"
           "100 #5/11 true then\n100 #7-7 else left out\n100 key C\n200 key E\n300 key F\n");
    /* the first says no: everything under it is left out at once */
    dev_says("tv", 0, "");
    go("-1");
    run_out();
    s_now_ms = T0_MS + 5000;
    go("a");
    run_out();
    EXPECT("5000 #1/11 false else\n5000 #2-9 then left out\n5000 key A\n");
}

/* a macro in a branch goes with it, its commands (and its pause) are numbered like other steps */
static void c_macro(void) {
    begin(ACT("a", "\"key\"", IF(ON("tv", ""), "else", S("key", "Twice") "," S("key", "A"), S("key", "Twice")) "," S("key", "B") "," SWITCHED ","
              IF(ON("tv", ""), "else", S("key", "C"), S("key", "Twice")) "," S("key", "D"), "", ""), "-1");
    dev_says("tv", 1, "");
    go("a");
    run_to(300);
    dev_says("tv", 0, "");
    run_out();
    EXPECT("0 #1/10 true then\n0 #6-8 else left out\n0 key E\n110 key F\n210 key A\n310 key B\n"
           "410 #11/16 false else\n410 #12-12 then left out\n410 key E\n520 key F\n620 key D\n");
}

/* The Hub's estimate follows the input commands that went out: that of the branch taken, not of the other one */
static void c_estimate(void) {
    begin(ACT("a", "\"tv\"", IF(ON("amp", ",\"assumed\":true"), "else", S("tv", "Hdmi1"), S("tv", "Hdmi2")), "", "") ","
          ACT("b", "\"tv\"", IF(IS("tv", "input", ",\"value\":\"Hdmi2\",\"assumed\":true"), "else", S("key", "A"), S("key", "B")) ","
              IF(IS("tv", "input", ",\"value\":\"Hdmi2\""), "else", S("key", "C"), S("key", "D")), "", ""), "-1");
    go("a");
    run_out();
    s_now_ms = T0_MS + 5000;
    EXPECT("0 tv PowerOn\n250 #2/5 false else\n250 #3-3 then left out\n250 tv Hdmi2\n");
    go("b");
    run_out();
    EXPECT("5000 #1/7 true then\n5000 #3-3 else left out\n5000 key A\n5100 #4/7 unknown else\n5100 #5-5 then left out\n5100 key D\n");
}

/* A part that may take the estimate waits first: a state that comes in time counts, not the estimate */
static void c_estimate_wait(void) {
    begin(ACT("a", "\"key\"", IF(ON("tv", ",\"assumed\":true,\"wait_ms\":1000"), "else", S("key", "A"), S("key", "B")), "", ""), "-1");
    go("a");
    run_to(500);
    dev_says("tv", 1, ""); /* the estimate says off */
    run_out();
    EXPECT("0 #1/4 waits\n500 #1/4 true then\n500 #3-3 else left out\n500 key A\n");
    dev_silent();
    go("-1");
    run_out();
    s_now_ms = T0_MS + 5000;
    go("a");
    run_out();
    EXPECT("5000 #1/4 waits\n6000 #1/4 false else\n6000 #2-2 then left out\n6000 key B\n");
    CHECK(strcmp(s_read, "[{\"deviceId\":\"tv\",\"from\":\"estimate\",\"power\":\"off\",\"input\":null}]") == 0);
}

/* An input walk after a branch that selects an input of the same device: worked out when it is reached */
#define WALK(id, to) ACT(id, "\"menu\"", IF(ON("tv", ""), "else", S("menu", "Hdmi3"), "") "," S("key", "A"), "", ",\"inputTargets\":{\"menu\":\"" to "\"}")
static void walk_from(const char *activity, const char *input, int tv) {
    go("-1");
    run_out();
    s_now_ms = T0_MS;
    config_input_note("menu", sr_input_key(input));
    dev_says("tv", tv, "");
    go(activity);
    run_out();
}
static void c_walk(void) {
    char now[64];
    begin(WALK("a", "Hdmi1") "," WALK("b", "Hdmi2") "," WALK("c", "TV"), "-1");
    walk_from("a", "TV", 1); /* longer than planned: one step down became two */
    EXPECT("0 #1/7 true then\n0 menu Hdmi3\n100 key A\n200 menu Source\n300 menu Down\n400 menu Down\n500 menu Select\n");
    walk_from("a", "TV", 0); /* the branch is not taken: as planned */
    EXPECT("0 #1/7 false else\n0 #2-2 then left out\n0 key A\n100 menu Source\n200 menu Down\n300 menu Select\n");
    walk_from("b", "TV", 1); /* shorter: the numbers of the steps after it stay */
    EXPECT("0 #1/8 true then\n0 menu Hdmi3\n100 key A\n200 menu Source\n300 menu Up\n400 menu Select\n");
    walk_from("c", "TV", 1); /* no walk was planned, and now there is one */
    EXPECT("0 #1/5 true then\n0 menu Hdmi3\n100 key A\n200 menu Source\n300 menu Down\n400 menu Select\n");
    walk_from("c", "TV", 0);
    EXPECT("0 #1/5 false else\n0 #2-2 then left out\n0 key A\n");
    config_input_estimate("menu", now);
    CHECK(strcmp(now, "TV") == 0);
}

/* An activity without an If step: the walk begins at the input that a step before it selects, in the dry run too,
 * and its numbers do not change on the way. When that step fails, it is worked out again. */
static void dry_times(const char *activity, char *cmds, size_t len, int *steps, int *ms) {
    static char text[16384];
    CHECK(orch_switch_activity(activity, 1, text, sizeof(text)) == 0);
    cJSON *j = cJSON_Parse(text);
    const cJSON *st, *arr = cJSON_GetObjectItemCaseSensitive(j, "steps");
    cmds[0] = '\0';
    cJSON_ArrayForEach(st, arr) {
        const char *c = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "command"));
        CHECK(!cJSON_GetObjectItemCaseSensitive(st, "notSent"));
        snprintf(cmds + strlen(cmds), len - strlen(cmds), "%s ", c ? c : "-");
    }
    *steps = cJSON_GetArraySize(arr);
    *ms = cJSON_GetObjectItemCaseSensitive(j, "switchedDurationMs")->valueint;
    cJSON_Delete(j);
}
static int s_total; /* of the first frame of a transition; another one later on fails */
static void on_total(const char *activity, orch_state_t state, int step, int total, const char *desc, int step_error, int failed,
                     void *user) {
    on_progress(activity, state, step, total, desc, step_error, failed, user);
    if (total && !s_total) s_total = total;
    if (total && total != s_total) note("total %d", total);
}
static void c_walk_planned(void) {
    char cmds[128];
    int steps, ms;
    begin(ACT("a", "\"menu\",\"key\"", S("menu", "Hdmi3") "," S("key", "A"), "", ",\"inputTargets\":{\"menu\":\"Hdmi1\"}") ","
          ACT("b", "\"menu2\",\"key\"", S("menu2", "RefusedHdmi3") "," S("key", "A"), "", ",\"inputTargets\":{\"menu2\":\"Hdmi1\"}"), "-1");
    static const char *const from[] = {"TV", "Hdmi1", "Hdmi3", ""}; /* the last: not known */
    for (int i = 0; i < 4; i++) {
        s_now_ms = T0_MS;
        config_input_note("menu", from[i][0] ? sr_input_key(from[i]) : 0);
        orch_set_progress_callback(on_total, NULL);
        s_total = 0;
        dry_times("a", cmds, sizeof(cmds), &steps, &ms);
        if (strcmp(cmds, "Hdmi3 A Source Down Down Select - ") != 0 || steps != 7 || ms != 600) fail("dry run: %s%d %d", cmds, steps, ms);
        go("a");
        run_out();
        CHECK(s_total == steps);
        CHECK(!strstr(s_log, "total") && strstr(s_log, "100 key A\n200 menu Source\n300 menu Down\n400 menu Down\n500 menu Select\n"));
        go("-1");
        run_out();
        s_log_len = 0;
    }
    s_now_ms = T0_MS;
    dev_says("menu2", -1, "Hdmi2"); /* it stays there */
    orch_set_progress_callback(on_progress, NULL);
    go("b");
    run_out();
    EXPECT("0 menu2 RefusedHdmi3 refused\n100 key A\n200 menu2 Source\n300 menu2 Up\n400 menu2 Select\n");
}

/* An input command that fails after it went out may have arrived: the estimate is unknown then, for an If step and
 * for a menu walk that was planned from it, also when the walk is another activity's. Not when another input was
 * selected since. */
#define STEP(dev, cmd, more) "{\"type\":\"Command\",\"deviceId\":\"" dev "\",\"command\":\"" cmd "\",\"delay\":100" more "}"
#define ASSUMED(dev, input) IS(dev, "input", ",\"value\":\"" input "\",\"assumed\":true")
static const char *estimate(const char *id) {
    static char now[64];
    config_input_estimate(id, now);
    return now;
}
static void from_tv(const char *activity) {
    go("-1");
    run_out();
    s_now_ms = T0_MS;
    s_log_len = 0;
    config_input_note("menu3", sr_input_key("TV"));
    go(activity);
}
static void c_input_lost(void) {
    static const char *const results[] = {"acked", "failed", "skipped"};
    begin(ACT("a", "\"menu3\"", STEP("menu3", "AckedHdmi3", "") "," WAIT(1000), "", ",\"inputTargets\":{\"menu3\":\"Hdmi1\"}") ","
          ACT("b", "\"menu3\"", STEP("menu3", "AckedHdmi3", ",\"complete\":\"acked\"") ","
              IF(ASSUMED("menu3", "Hdmi3"), "else", S("key", "A"), S("key", "B")), "", "") ","
          ACT("c", "\"menu3\"", WAIT(1000), "", ",\"inputTargets\":{\"menu3\":\"Hdmi1\"}"), "-1");
    for (int i = 0; i < 3; i++) {
        from_tv("a"); /* the step is only sent: its failure comes late, before the walk */
        run_to(500);
        CHECK(strcmp(estimate("menu3"), "Hdmi3") == 0);
        orch_step_result(s_acks, results[i], "");
        run_out();
        if (i == 0) EXPECT("0 menu3 AckedHdmi3\n1100 menu3 Source\n1200 menu3 Down\n1300 menu3 Down\n1400 menu3 Select\n");
        else EXPECT("0 menu3 AckedHdmi3\n");
        CHECK(strcmp(estimate("menu3"), i == 0 ? "Hdmi1" : "") == 0);

        from_tv("b"); /* the step waits for its acknowledgement */
        run_to(500);
        orch_step_result(s_acks, results[i], "");
        run_out();
        if (i == 0) EXPECT("0 menu3 AckedHdmi3\n500 #2/5 true then\n500 #4-4 else left out\n500 key A\n");
        else EXPECT("0 menu3 AckedHdmi3\n500 #2/5 unknown else\n500 #3-3 then left out\n500 key B\n");

        from_tv("b"); /* c takes over, with a walk planned from that input */
        run_to(500);
        go("c");
        run_to(1000);
        orch_step_result(s_acks, results[i], "");
        run_out();
        if (i == 0) EXPECT("0 menu3 AckedHdmi3\n1500 menu3 Source\n1600 menu3 Down\n1700 menu3 Down\n1800 menu3 Select\n");
        else EXPECT("0 menu3 AckedHdmi3\n");

        from_tv("a"); /* the walk has gone out: the older command changes nothing any more */
        run_out();
        orch_step_result(s_acks, results[i], "");
        run_to(3000);
        CHECK(strcmp(estimate("menu3"), "Hdmi1") == 0);
        s_log_len = 0;
    }
}

/* A failure that is known at once, a verified step whose state shows another input, and a command that a cancel
 * came in the way of: that one went out all the same */
static void fail_now(void) { orch_step_result(g_ha_ctx->step_token, "failed", ""); }
static void c_input_lost_now(void) {
    begin(ACT("a", "\"menu3\"", STEP("menu3", "AckedHdmi3", ""), "", "") ","
          ACT("b", "\"tv\"", STEP("tv", "Hdmi1", "") "," STEP("tv", "Hdmi2", ",\"complete\":\"verified\",\"verify\":{\"condition\":\"input=Hdmi2\",\"timeout_ms\":2000}"), "", "") ","
          ACT("c", "\"menu2\"", STEP("menu2", "RefusedHdmi3", ""), "", ""), "-1");
    s_in_send = fail_now;
    from_tv("a");
    run_out();
    CHECK(strcmp(estimate("menu3"), "") == 0);

    s_in_send = orch_cancel;
    from_tv("a");
    run_out();
    CHECK(strcmp(estimate("menu3"), "Hdmi3") == 0);

    config_input_note("menu2", sr_input_key("TV")); /* refused: it never went out */
    go("c");
    run_out();
    CHECK(strcmp(estimate("menu2"), "TV") == 0);

    for (int other = 0; other < 2; other++) {
        go("-1");
        run_out();
        s_now_ms = T0_MS;
        go("b");
        run_to(1000);
        CHECK(strcmp(estimate("tv"), "Hdmi2") == 0);
        dev_says("tv", 1, other ? "Hdmi1" : "Hdmi2");
        run_out();
        CHECK(strcmp(estimate("tv"), other ? "" : "Hdmi2") == 0);
    }
}

/* Help sends the running activity's start again with the branches its start took, whatever the state says now,
 * without a wait */
static const char k_help[] = ACT("a", "\"key\"", IF(ON("tv", START), "else", S("key", "A"), S("key", "B")) ","
                                 IF(ON("tv", ",\"wait_ms\":5000"), "else", S("key", "C"), S("key", "D")), "", "");
static void c_help(void) {
    for (int i = 0; i < 2; i++) {
        begin(k_help, "-1");
        s_now_ms = T0_MS;
        dev_says("tv", 1, "");
        go("a");
        run_out();
        EXPECT("0 #1/7 true then\n0 #3-3 else left out\n0 key A\n100 #4/7 true then\n100 #6-6 else left out\n100 key C\n");
        dev_says("tv", 0, "");
        dev_silent();
        s_now_ms = T0_MS + 1000;
        CHECK(k_again[i]("a") == 0);
        run_out();
        EXPECT("1000 #1/7 true then\n1000 #3-3 else left out\n1000 key A\n1100 #4/7 true then\n1100 #6-6 else left out\n1100 key C\n");
        CHECK(strcmp(s_read, "[]") == 0); /* nothing was read */
    }
}

/* The Hub restarted between the start and Help: decided again, a state "at start" is unknown. Then kept. */
static void c_restart_before(void) {
    begin(k_help, "-1");
    dev_says("tv", 1, "");
    go("a");
    run_out();
}
static void c_restart_after(void) {
    begin(k_help, NULL);
    CHECK(strcmp(orch_get_current_activity(), "a") == 0);
    dev_says("tv", 1, "");
    CHECK(help("a") == 0);
    run_out();
    EXPECT("0 #1/7 unknown else\n0 #2-2 then left out\n0 key B\n100 #4/7 true then\n100 #6-6 else left out\n100 key C\n");
    dev_says("tv", 0, "");
    s_now_ms = T0_MS + 1000;
    CHECK(help("a") == 0);
    run_out();
    EXPECT("1000 #1/7 unknown else\n1000 #2-2 then left out\n1000 key B\n1100 #4/7 true then\n1100 #6-6 else left out\n1100 key C\n");
}

/* Nor is one that a transition left which was cancelled after the restart: Help, its dry run and its list agree */
static void c_help_left(void) {
    static char text[8192];
    orch_toggle_t toggles[4];
    size_t nt = 0;
    int kept = 1;
    begin(ACT("a", "\"key\"", IF("{\"any\":[" ON("tv", START) "," ON("amp", ",\"wait_ms\":500") "]}", "else", S("key", "A"), S("key", "B")), WAIT(1000), "") ","
          ACT("b", "\"key\"", S("key", "C"), "", ""), "a");
    dev_says("tv", 1, "");
    go("b");
    run_to(500);
    orch_cancel();
    s_now_ms = T0_MS + 1000;
    CHECK(strcmp(orch_get_current_activity(), "a") == 0);
    CHECK(orch_repair_activity("a", 1, toggles, 4, &nt, NULL, 0, NULL, text, sizeof(text)) == 0);
    CHECK(strstr(text, "\"takes\":\"else\""));
    static struct activity_inventory inv;
    CHECK(load_activity_inventory(&inv) == 0);
    CHECK(orch_branch_of(&inv, "a", 1, &inv.conds[0], &kept) == STEP_BRANCH_ELSE && !kept);
    free_activity_inventory(&inv);
    CHECK(orch_restart_activity("a", 1, text, sizeof(text)) == 0 && strstr(text, "\"takes\":\"else\"") && strstr(text, "\"decided\":false"));
    CHECK(help("a") == 0);
    run_out(); /* the other device may still become known */
    EXPECT("1000 #1/4 waits\n1500 #1/4 unknown else\n1500 #2-2 then left out\n1500 key B\n");
    CHECK(orch_restart_activity("a", 1, text, sizeof(text)) == 0 && strstr(text, "\"decided\":true"));
}

/* a condition that was edited since the start is decided again */
static void c_help_edited(void) {
    for (int i = 0; i < 2; i++) {
        begin(k_help, "-1");
        s_now_ms = T0_MS;
        dev_says("tv", 1, "");
        go("a");
        run_out();
        s_log_len = 0;
        cJSON *root = cJSON_Parse("{\"activities\":[" ACT("a", "\"key\"", IF(ON("tv", START), "else", S("key", "A"), S("key", "B")) ","
                                  IF(ON("amp", ""), "else", S("key", "C"), S("key", "D")), "", "") "]}");
        config_store_save_activities(root);
        dev_says("amp", 0, "");
        s_now_ms = T0_MS + 1000;
        CHECK(k_again[i]("a") == 0);
        run_out();
        EXPECT("1000 #1/7 true then\n1000 #3-3 else left out\n1000 key A\n1100 #4/7 false else\n1100 #5-5 then left out\n1100 key D\n");
    }
}

/* Help while an If step waits on the start's tail: it takes what is left of the tail with it, then sends the
 * sequence again */
static void c_help_tail(void) {
    for (int i = 0; i < 2; i++) {
        begin(ACT("a", "\"key\"", S("key", "A") "," SWITCHED "," IF(ON("tv", ",\"wait_ms\":3000"), "else", S("key", "B") "," WAIT(500) "," S("key", "C"), S("key", "D")) ","
                  S("key", "E"), "", ""), "-1");
        s_now_ms = T0_MS;
        dev_says("tv", -1, "");
        go("a");
        run_to(1000);
        EXPECT("0 key A\n100 #3/7 waits\n");
        CHECK(k_again[i]("a") == 0);
        run_to(1500);
        dev_says("tv", 1, "");
        run_to(2000);
        dev_says("tv", 0, ""); /* the second time it takes the branch of the first */
        run_out();
        EXPECT("1000 #1/8 waits\n1500 #1/8 true then\n1500 #5-5 else left out\n1500 key B\n2100 key C\n2200 key E\n2300 key A\n"
               "2400 #9/13 true then\n2400 #12-12 else left out\n2400 key B\n3000 key C\n3100 key E\n");
    }
}

/* A step of the same device still waits on the other track: the If step's own wait begins when that has ended */
static void c_other_track(void) {
    begin(ACT("a", "\"key\"", "", S("key", "A") "," SWITCHED "," "{\"type\":\"Command\",\"deviceId\":\"tv\",\"command\":\"AckedMute\",\"complete\":\"acked\"}", "") ","
          ACT("b", "\"key\"", S("key", "C") "," IF(ON("tv", ",\"wait_ms\":1000"), "else", S("key", "A"), S("key", "B")), "", ""), "a");
    go("b");
    run_to(1700);
    EXPECT("0 key A\n100 tv AckedMute\n100 key C\n200 #4/7 waits\n");
    orch_step_result(s_acks, "acked", "");
    run_out();
    EXPECT("2700 #4/7 unknown else\n2700 #5-5 then left out\n2700 key B\n");
}

/* The device that a waiting step names is the one it waits for, not the first of its condition */
static void c_waits_for(void) {
    begin(ACT("a", "\"key\"", IF("{\"all\":[" ON("key", "") "," ON("amp", ",\"wait_ms\":1000") "," ON("tv", ",\"wait_ms\":3000") "]}", "then", S("key", "A"), ""), "", ""), "-1");
    dev_says("key", 1, "");
    go("a");
    run_to(500);
    CHECK(strcmp(s_waits, "amp") == 0);
    run_out();
    begin(ACT("a", "\"key\"", SWITCHED "," IF("{\"all\":[" ON("key", "") "," ON("tv", ",\"wait_ms\":3000") "]}", "then", S("key", "A"), ""), "", ""), "-1");
    go("a");
    run_to(s_now_ms - T0_MS + 500);
    CHECK(strcmp(s_waits, "tv") == 0);
}

/* The dry run: the steps flat, numbered over both lists, the branch it would take now, the times with that
 * branch */
static void dry_line(const cJSON *st, int nr) {
    static const char *const text[] = {"command", "branch", "takes", "condition", "notSent"};
    char line[256];
    int n = snprintf(line, sizeof(line), "%d", nr);
    const cJSON *parent = cJSON_GetObjectItemCaseSensitive(st, "parent"), *at = cJSON_GetObjectItemCaseSensitive(st, "relativeOffsetMs");
    if (parent) n += snprintf(line + n, sizeof(line) - (size_t)n, " in %d", parent->valueint);
    for (int i = 0; i < 5; i++) {
        const char *v = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, text[i]));
        if (v) n += snprintf(line + n, sizeof(line) - (size_t)n, " %s", v);
    }
    if (at) snprintf(line + n, sizeof(line) - (size_t)n, " +%d", at->valueint);
    note("%s", line);
}
static void c_dry_run(void) {
    static char text[32768];
    begin(ACT("a", "\"tv\"", IF(ON("amp", START), "else", S("key", "A") "," WAIT(1000), S("key", "B")) "," SWITCHED ","
              IF("{\"any\":[" IS("tv", "input", ",\"value\":\"Hdmi1\"") "," ON("amp", ",\"wait_ms\":5000") "]}", "else", S("key", "C"),
                 S("key", "D") "," IF(ON("tv", ""), "then", S("key", "A"), "")) "," S("key", "E"), "", ""), "-1");
    for (int on = 1; on >= 0; on--) {
        if (on) dev_says("amp", 1, "");
        else dev_silent();
        CHECK(orch_switch_activity("a", 1, text, sizeof(text)) == 0);
        cJSON *j = cJSON_Parse(text);
        const cJSON *st;
        int nr = 0;
        CHECK(j);
        cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(j, "steps")) dry_line(st, ++nr);
        cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(j, "backgroundSteps")) dry_line(st, ++nr);
        note("%d %d", cJSON_GetObjectItem(j, "switchedDurationMs")->valueint, cJSON_GetObjectItem(j, "trueEndMs")->valueint);
        char *read = cJSON_PrintUnformatted(cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(j, "steps"), 1), "read"));
        CHECK(read && strstr(read, on ? "\"at\":\"start\",\"available\":true,\"power\":\"on\"" : "\"at\":\"start\",\"power\":\"unknown\""));
        free(read);
        cJSON_Delete(j);
        CHECK(!orch_is_busy() && !orch_is_sending());
        if (on) EXPECT("0 1 PowerOn\n0 2 then true\n0 3 in 2 A then\n0 4 in 2 then\n0 5 in 2 B else branch not taken\n0 6\n"
                       "0 7 then true +0\n0 8 in 7 C then +0\n0 9 in 7 D else branch not taken +0\n0 10 in 7 else branch not taken +100\n"
                       "0 11 in 10 A then branch not taken +100\n0 12 E +100\n0 1350 1550\n");
        else EXPECT("0 1 PowerOn\n0 2 else unknown\n0 3 in 2 A then branch not taken\n0 4 in 2 then branch not taken\n0 5 in 2 B else\n0 6\n"
                    "0 7 else unknown +0\n0 8 in 7 C then branch not taken +0\n0 9 in 7 D else +0\n0 10 in 7 else then unknown +100\n"
                    "0 11 in 10 A then +100\n0 12 E +200\n0 350 650\n");
    }
}

/* A key held by the last step after the Switched one: trueEndMs counts the hold, as before the Switched step */
#define HELD "{\"type\":\"Command\",\"deviceId\":\"key\",\"command\":\"B\",\"delay\":100,\"hold\":3000}"
static void c_dry_hold(void) {
    static char text[32768];
    begin(ACT("a", "", S("key", "A") "," HELD "," SWITCHED, "", "") "," ACT("b", "", S("key", "A") "," SWITCHED "," HELD, "", ""), "-1");
    for (const char *id = "a"; *id; id = *id == 'a' ? "b" : "") {
        CHECK(orch_switch_activity(id, 1, text, sizeof(text)) == 0);
        cJSON *j = cJSON_Parse(text);
        CHECK(j);
        note("%s %d %d", id, cJSON_GetObjectItem(j, "switchedDurationMs")->valueint, cJSON_GetObjectItem(j, "trueEndMs")->valueint);
        cJSON_Delete(j);
    }
    EXPECT("0 a 3200 3200\n0 b 100 3200\n");
}

/* A step the Hub cannot run: that activity is not started and says why, the others work; leaving it and Power
 * Off send the steps they know */
static void c_unknown_step(void) {
    char why[ORCH_SEQUENCE_WHY];
    static char text[4096];
    begin(ACT("a", "\"tv\"", S("key", "A") ",{\"type\":\"Loop\",\"count\":2}", S("key", "B") "," IF(ON("tv", ""), "then", S("key", "C"), "") ",{\"type\":\"Loop\"}", "") ","
          ACT("b", "\"key\"", S("key", "D"), "", ""), "a");
    CHECK(orch_switch_activity("a", 1, text, sizeof(text)) == ORCH_ERR_SEQUENCE);
    go("-1");
    run_out();
    EXPECT("0 key B\n100 tv PowerOff\n");
    CHECK(orch_switch_activity("a", 0, NULL, 0) == ORCH_ERR_SEQUENCE);
    orch_sequence_problem("a", why, sizeof(why));
    CHECK(strcmp(why, "startSequence[1]: unknown step type \"Loop\"") == 0);
    CHECK(!orch_is_busy());
    s_now_ms = T0_MS + 5000;
    go("b");
    run_out();
    EXPECT("5000 key D\n");
    orch_sequence_problem("b", why, sizeof(why));
    CHECK(!why[0]);
}

/* Everything off works with a step in Power Off's own sequence that the Hub cannot run; and a command of a
 * branch that is a power command by now is left out */
static void c_off_anyway(void) {
    begin(ACT("-1", "", S("key", "C") ",{\"type\":\"Loop\"}", "", "") ","
          ACT("a", "\"tv\",\"amp\"", IF(ON("amp", START), "then", S("tv", "PowerOff") "," S("key", "A"), ""), "", ""), "-1");
    go("a");
    run_out();
    EXPECT("0 tv PowerOn\n250 amp PowerOn\n500 #3/5 unknown then\n500 key A\n");
    s_now_ms = T0_MS + 5000;
    go("-1");
    run_out();
    EXPECT("5000 tv PowerOff\n5250 amp PowerOff\n5500 key C\n");
    CHECK(strcmp(orch_get_current_activity(), "-1") == 0);
}

/* A plan holds 128 steps, of the sequence of the activity left, the powers and the start: what does not fit is not
 * sent, and then the transition ends with a failed step. Leaving an activity is never refused. */
static int s_failed;
static void on_end(const char *activity, orch_state_t state, int step, int total, const char *desc, int step_error, int failed,
                   void *user) {
    (void)activity; (void)state; (void)step; (void)total; (void)step_error; (void)user;
    if (strcmp(desc, "Transition completed") == 0) s_failed = failed;
}
static void c_cut(void) {
    /* 42 macros of three steps in a's stop sequence, 126 steps, and the marker is the last; the tail of c holds 129.
     * f to e: 125 steps without macros, and an input walk that has more than the two keys left */
    static char stop[8192], tail[8192], one[2][8192], acts[49152];
    for (int i = 0; i < 42; i++) snprintf(stop + strlen(stop), sizeof(stop) - strlen(stop), "%s" S("key", "Twice"), i ? "," : "");
    for (int i = 0; i < 43; i++) snprintf(tail + strlen(tail), sizeof(tail) - strlen(tail), "," S("key", "Twice"));
    for (int i = 0; i < 125; i++) snprintf(one[i % 2] + strlen(one[i % 2]), sizeof(one[0]) - strlen(one[i % 2]), "%s" S("key", "A"), i > 1 ? "," : "");
    snprintf(acts, sizeof(acts), "{\"id\":\"a\",\"name\":\"a\",\"type\":\"Custom\",\"deviceIds\":[\"key\"],\"startSequence\":[],\"stopSequence\":[%s]},"
             ACT("b", "\"key\"", S("key", "A"), "", "") "," ACT("d", "\"key\"", S("key", "A") "," IF(ON("tv", ""), "else", S("key", "B"), S("key", "C")), "", "") ","
             ACT("e", "\"key\",\"menu\"", "%s", "", ",\"inputTargets\":{\"menu\":\"Hdmi1\"}") "," ACT("f", "\"key\"", "", "%s", "") ","
             "{\"id\":\"c\",\"name\":\"c\",\"type\":\"Custom\",\"deviceIds\":[\"key\"],\"startSequence\":[{\"type\":\"Switched\"}%s],\"stopSequence\":[]}", stop, one[0], one[1], tail);
    static const struct { const char *from, *to; int failed; } t[] = {{"a", "b", 0}, {"a", "d", 1}, {"f", "e", 1}, {"-1", "e", 0}, {"a", "-1", 0}, {"-1", "c", 1}, {"-1", "d", 0}};
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        begin(acts, t[i].from);
        config_input_note("menu", sr_input_key("TV"));
        orch_set_progress_callback(on_end, NULL);
        s_failed = -1;
        s_log_len = 0;
        go(t[i].to);
        run_out();
        if (s_failed != t[i].failed || strcmp(orch_get_current_activity(), t[i].to) != 0)
            fail("%s to %s: %d failed, in %s", t[i].from, t[i].to, s_failed, orch_get_current_activity());
        s_failed = -1;
        for (int k = 0; k < 2 && strcmp(t[i].to, "c") == 0; k++, s_failed = -1)
            if (k_again[k]("c") != 0 || (run_out(), s_failed != 1)) fail("again %d: %d failed", k, s_failed);
        s_log_len = 0;
    }
}

/* what a save refuses and only the builder knows */
static void check_seq(const char *steps, const char *want) {
    char why[256] = "";
    cJSON *j = cJSON_Parse(steps);
    if (!j) fail("not JSON: %s", steps);
    int rc = orch_sequence_check(j, "startSequence", why, sizeof(why));
    if (strcmp(why, want) != 0 || (rc != 0) != (want[0] != 0)) fail("%s\nsays \"%s\", wants \"%s\"", steps, why, want);
    cJSON_Delete(j);
}
static void c_save(void) {
    char many[8192] = "[" IF(ON("tv", ""), "else", S("key", "Twice"), "");
    begin("", "-1");
    check_seq("[" IF(ON("tv", ""), "else", S("tv", "Hdmi1"), S("key", "Twice")) "," S("tv", "PowerOn") "]", "");
    check_seq("[" IF(ON("tv", ""), "else", S("key", "A") "," S("tv", "PowerOn"), "") "]", "startSequence[0].then[1]: a power command cannot be in a branch");
    check_seq("[" IF(ON("tv", ""), "else", S("key", "A"), S("tv", "PowerOff")) "]", "startSequence[0].else[0]: a power command cannot be in a branch");
    check_seq("[" S("key", "A") "," IF(ON("nobody", ""), "else", S("key", "A"), "") "]", "startSequence[1]: a condition names a device that does not exist");
    check_seq("[" IF(IS("tv", "link_up", ""), "else", S("key", "A"), "") "]", "startSequence[0]: link_up needs a device with a Bluetooth host");
    check_seq("[" IF(IS("box", "link_up", ""), "else", S("key", "A"), "") "]", "");
    check_seq("[" IF(IS("tv", "input", ",\"value\":\"Hdmi9\""), "else", S("key", "A"), "") "]", "startSequence[0]: a condition names an input the device does not have");
    check_seq("[" IF("{\"not\":" IS("tv", "input", ",\"value\":\"Hdmi2\"") "}", "else", S("key", "A"), "") "]", "");
    /* a macro of a branch neither powers nor wakes its device: by the class, or as a key of its power-on sequence */
    check_seq("[" IF(ON("tv", ""), "else", S("box", "Up"), "") "]", "startSequence[0].then[0]: a power command cannot be in a branch");
    check_seq("[" IF(ON("tv", ""), "else", S("box", "Rise"), "") "]", "startSequence[0].then[0]: a power command cannot be in a branch");
    check_seq("[" IF(ON("tv", ""), "else", S("box", "UpMacro"), "") "]", "startSequence[0].then[0]: a power command cannot be in a branch");
    check_seq("[" IF(ON("tv", ""), "else", S("box", "RiseMacro"), "") "]", "startSequence[0].then[0]: a power command cannot be in a branch");
    check_seq("[" S("box", "UpMacro") "," IF(ON("tv", ""), "else", S("box", "Down"), "") "]", "");
    for (int i = 0; i < 43; i++) strcat(many, "," S("key", "Twice")); /* three steps each */
    strcat(many, "]");
    check_seq(many, "startSequence: more than 127 steps with those of every branch and macro");
}

/* the loaded sequence: one list, depth first */
static void c_load(void) {
    static struct activity_inventory inv;
    begin(ACT("a", "", S("key", "A") "," IF("{\"all\":[" ON("tv", "") "," IS("amp", "off", ",\"wait_ms\":70") "]}", "then", S("key", "B") ","
              IF(ON("amp", START), "else", "", S("key", "C")), S("key", "D")) "," S("key", "E"), IF(ON("box", ""), "else", S("key", "F"), ""), ""), "-1");
    CHECK(load_activity_inventory(&inv) == 0 && inv.count == 1);
    const struct activity_item *a = &inv.items[0];
    static const struct { const char *cmd; int level, branch, parent, cond; } want[] = {
        {"A", 0, 0, 0, 0}, {"", 0, 0, 0, 1}, {"B", 1, STEP_BRANCH_THEN, 2, 0}, {"", 1, STEP_BRANCH_THEN, 2, 2},
        {"C", 2, STEP_BRANCH_ELSE, 4, 0}, {"D", 1, STEP_BRANCH_ELSE, 2, 0}, {"E", 0, 0, 0, 0}};
    CHECK(a->start_count == 7 && a->stop_count == 2 && inv.cond_count == 3);
    for (int i = 0; i < 7; i++) {
        const struct activity_step *st = &a->start_steps[i];
        if (strcmp(st->command, want[i].cmd) != 0 || st->level != want[i].level || st->branch != want[i].branch ||
            st->parent != want[i].parent || st->cond != want[i].cond) fail("step %d: %s %d %d %d %d", i, st->command, st->level, st->branch, st->parent, st->cond);
    }
    CHECK(inv.conds[0].nleaves == 2 && inv.conds[0].on_unknown == STEP_BRANCH_THEN && inv.conds[0].leaf[1].wait_ms == 70);
    CHECK(inv.conds[1].leaf[0].at_start && strcmp(inv.conds[1].leaf[0].device_id, "amp") == 0 && a->stop_steps[0].cond == 3);
    /* the devices of its steps, not one that only a condition names */
    CHECK(a->device_count == 1 && strcmp(a->device_ids[0], "key") == 0);
    free_activity_inventory(&inv);
    CHECK(!inv.conds && !inv.cond_count);
}

int main(int argc, char **argv) {
    static const struct { const char *name; void (*run)(void); } cases[] = {
        {"the state now", c_now},
        {"else", c_else},
        {"unknown", c_unknown},
        {"link_up and available", c_link},
        {"a wait for a probe that lags", c_lag},
        {"no wait", c_lag_no_wait},
        {"a reporter that goes silent", c_silent},
        {"parts", c_parts},
        {"the start snapshot", c_start},
        {"the snapshot of a power off", c_start_off},
        {"retry", c_retry},
        {"a late retry", c_retry_late},
        {"a switch during a wait", c_wait_switch},
        {"a cancel during a wait", c_wait_cancel},
        {"a power off during a wait", c_wait_off},
        {"a switch in a branch", c_in_branch},
        {"on a tail", c_tail},
        {"a switch during a tail's wait", c_tail_switch},
        {"a power off on the tail", c_tail_off},
        {"an acked power off on the tail", c_tail_off_acked},
        {"the gaps of a power off on the tail", c_tail_off_gaps},
        {"a power off on the tail and what is behind the If", c_tail_off_apart},
        {"a power off on a tail without If", c_tail_off_plain},
        {"two power offs on the tail", c_tail_off_two},
        {"a verified power off on the tail", c_tail_off_verified},
        {"tail step left out", c_tail_off_left},
        {"in a stop sequence", c_stop},
        {"a power off after a short branch", c_stop_early},
        {"stop taken over", c_stop_takeover},
        {"nested", c_nested},
        {"macros", c_macro},
        {"estimate", c_estimate},
        {"the estimate after a wait", c_estimate_wait},
        {"input walk", c_walk},
        {"input walk without If", c_walk_planned},
        {"an input command that fails late", c_input_lost},
        {"an input command that fails", c_input_lost_now},
        {"Help", c_help},
        {"a start before a restart", c_restart_before},
        {"Help after the restart", c_restart_after},
        {"Help after a cancelled switch", c_help_left},
        {"Help after an edit", c_help_edited},
        {"Help with a tail", c_help_tail},
        {"the other track", c_other_track},
        {"the device waited for", c_waits_for},
        {"dry run", c_dry_run},
        {"dry run of a held key", c_dry_hold},
        {"unknown step", c_unknown_step},
        {"power off anyway", c_off_anyway},
        {"a plan that is cut", c_cut},
        {"save", c_save},
        {"load", c_load},
    };
    if (!getenv("HARMONY_MOCK_DIR")) {
        fprintf(stderr, "usage: HARMONY_MOCK_DIR=<dir> LD_PRELOAD=libmock_hardware.so %s [case]\n", argv[0]);
        return 2;
    }
    int lock = open("/tmp", O_RDONLY | O_DIRECTORY), fails = 0; /* the engine's files in /tmp have fixed names */
    if (lock < 0 || flock(lock, LOCK_EX) != 0) return 2;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int status = 0;
        if (argc > 1 && !strstr(cases[i].name, argv[1])) continue;
        s_case = cases[i].name;
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {
            if (argc < 2 && !freopen("/dev/null", "w", stderr)) _exit(2);
            cases[i].run();
            fflush(stdout);
            _exit(0);
        }
        if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            printf("  FAIL %s (status %d)\n", cases[i].name, status);
            fails++;
        } else printf("  PASS %s\n", cases[i].name);
    }
    unlink("/data/harmony/current_activity");
    printf(fails ? "If steps: %d FAILED\n" : "all If step cases passed\n", fails);
    return fails ? 1 : 0;
}
