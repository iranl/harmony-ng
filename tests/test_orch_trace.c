/*
 * What the orchestrator sends, and when, recorded on a simulated clock (roadmap 3.2).
 *
 * The real orchestrator.c, orchestrator_queue.c and config_store.c run a set of scenarios
 * (switches, tails, macros, holds, a queued switch, device-power jobs, Help, cancels, failures) on
 * the configuration of tests/fixtures/orch_trace. Every command, state event, progress frame and
 * state file change is written with its time in ms and compared with the scenario's recorded trace,
 * <scenario>.txt. A change of the engine that is meant to change nothing keeps the traces as they
 * are: a step moved by 1 ms fails.
 *
 * Only the public functions of orchestrator.h are used, so the engine can be reorganised under the
 * test. Each scenario runs in a process of its own, twice: the main loop comes by every 40 ms
 * (hub_daemon's select() timeout) and every 1 ms (the timing of the engine itself).
 *
 * test_orch_trace <fixtures>            compares
 * test_orch_trace <fixtures> --record   writes the traces (only for a change meant to change them)
 *
 * tests/suite.d/26-unit-tests-b.sh has the build and run lines. To record: the same run line with
 * --record, then read the diff of the traces and commit it with the change that explains it. Not
 * while the suite or another test runs on the same machine: they write the same files in /tmp (two
 * runs of this test wait for each other).
 *
 * Not covered: Home Assistant and combined devices, a step's commandId, transport and plugin, a
 * command name that is itself an infrared code, a second Bluetooth host, sequences of more than 128
 * steps, the dry runs, and the senders themselves (each is a stub with a fixed duration).
 */
#define _GNU_SOURCE
#include "config_store.h"
#include "ha_command.h"
#include "hub_events.h"
#include "hw_action.h"
#include "orchestrator.h"
#include "plugin_ipc.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- the clock ---- */

#define T0_MS 1000000ULL
static uint64_t s_now_ms = T0_MS;
static FILE *s_trace;

#define TRACE(...) do { \
    fprintf(s_trace, "%7llu ", (unsigned long long)(s_now_ms - T0_MS)); \
    fprintf(s_trace, __VA_ARGS__); \
    fputc('\n', s_trace); \
} while (0)

int __real_clock_gettime(clockid_t clk, struct timespec *ts);
int __wrap_clock_gettime(clockid_t clk, struct timespec *ts) {
    if (clk != CLOCK_MONOTONIC) return __real_clock_gettime(clk, ts);
    ts->tv_sec = (time_t)(s_now_ms / 1000);
    ts->tv_nsec = (long)(s_now_ms % 1000) * 1000000L;
    return 0;
}

/* ---- the senders: each send is recorded and takes its time ---- */

#define IR_SEND_MS 60
#define LONG_SEND_MS 700
#define BT_SEND_MS 2
/* a press of the amplifier waits this gap first (its interDeviceDelay) */
#define AMP_GAP_MS 25
static uint32_t s_send_wait_ms;

int g_dry_run = 0;
int g_log_level = 0;
__thread ha_send_ctx_t *g_ha_ctx;
__thread int g_macro_step;
__thread int g_timed_hold;

/* What the device_command event of a send names (docs/API.md 14.2): the origin, with the activity
 * and the step of a step, or the id of a device-power request */
static const char *source(void) {
    static char text[128];
    const ha_send_ctx_t *c = g_ha_ctx;
    int o = c ? c->origin : HA_ORIGIN_API;
    int n = snprintf(text, sizeof(text), "origin=%s", o == HA_ORIGIN_ACTIVITY ? "activity" : o == HA_ORIGIN_REPAIR ? "repair"
                     : o == HA_ORIGIN_MQTT ? "mqtt" : "api");
    if (c && c->activity) snprintf(text + n, sizeof(text) - (size_t)n, " activity=%s step=%d", c->activity, c->step);
    else if (c && c->request_id && c->request_id[0]) snprintf(text + n, sizeof(text) - (size_t)n, " id=%s", c->request_id);
    return text;
}

/* A copy of the device's node, NULL when there is none */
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

/* infrared confirms nothing */
int hw_device_command_unconfirmed_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                      const char *transport, const char *plugin_id) {
    char addr[32];
    (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    return !hw_device_bt_host(target, addr, sizeof(addr));
}

int hw_device_command_is_bt(const char *target, int match_mode, const char *command) {
    char addr[32];
    (void)match_mode; (void)command;
    return hw_device_bt_host(target, addr, sizeof(addr));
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

/* A command named Refused is not taken, nor the PowerOff of the device "stuck"; one named LongSend
 * takes long to send */
int hw_device_command_send_ref(const char *target, int match_mode, const char *command_id, const char *command,
                               const char *transport, const char *plugin_id, int action, int value) {
    (void)value;
    cJSON *d = device_copy(target);
    cJSON *c = hw_device_command_copy_ref(target, match_mode, command_id, command, transport, plugin_id);
    const char *name = c ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name")) : command;
    int rc = !d ? -5 : !c ? -6 : strcmp(name, "Refused") == 0 ||
             (strcmp(target, "stuck") == 0 && strcmp(name, "PowerOff") == 0) ? HW_ERR_QUEUE_FULL : 0;
    TRACE("send %s %s %s %s%s%s rc=%d", target, name ? name : "",
          action == HW_BTN_ACTION_TAP ? "tap" : action == HW_BTN_ACTION_PRESS ? "press"
          : action == HW_BTN_ACTION_RELEASE ? "release" : "repeat",
          source(), g_macro_step ? " macro" : "", g_timed_hold ? " hold" : "", rc);
    s_send_wait_ms = rc == 0 && action == HW_BTN_ACTION_PRESS && strcmp(target, "amp") == 0 ? AMP_GAP_MS : 0;
    s_now_ms += s_send_wait_ms;
    if (rc == 0 && (action == HW_BTN_ACTION_TAP || action == HW_BTN_ACTION_PRESS))
        s_now_ms += cJSON_GetObjectItemCaseSensitive(d, "bdaddr") ? BT_SEND_MS
                    : strcmp(name, "LongSend") == 0 ? LONG_SEND_MS : IR_SEND_MS;
    cJSON_Delete(c);
    cJSON_Delete(d);
    return rc;
}

int hw_device_bt_disconnect(const char *device_id) { TRACE("bt disconnect %s", device_id); return 0; }

int __wrap_run_bt_saved_script(const char *type, const char *bdaddr, const char *script, int gap_ms, char *out, size_t outlen) {
    TRACE("bt %s %s to %s %s", type, script, bdaddr, source());
    if (out && outlen) out[0] = '\0';
    s_now_ms += (uint64_t)gap_ms;
    return 0;
}

/* what the orchestrator writes to hub_btstack's command socket */
ssize_t __wrap_sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t tolen) {
    (void)fd; (void)flags; (void)to; (void)tolen;
    const char *text = buf, *end = memchr(text, '\n', len);
    TRACE("btstack %.*s", (int)(end ? (size_t)(end - text) : len), text);
    return (ssize_t)len;
}

int hw_ir_cancel(uint8_t ports) { TRACE("ir cancel ports=%u", ports); return 0; }
void hw_ir_hold_next_press_for(uint32_t hold_ms) { (void)hold_ms; }
uint32_t hw_last_send_wait_ms(void) { return s_send_wait_ms; }
int hw_ir_send_harmony_keycode(const char *k, uint8_t ports, int repeats) { TRACE("ir code %s %u %d", k, ports, repeats); return 0; }
int hw_ir_send_pronto(const char *p, uint8_t ports, int repeats) { TRACE("ir pronto %s %u %d", p, ports, repeats); return 0; }
int hw_send_result_http(int rc, const char **text) { if (text) *text = NULL; return rc == 0 ? 200 : 0; }

/* no Home Assistant or combined device in the configuration */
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

/* hw_macro.c (only its parser runs here), config_store.c */
void hw_plugin_last_req_id(char *out, size_t len) { if (len) out[0] = '\0'; }
void plugin_ipc_forget(const char *id) { (void)id; }
void plugin_ipc_track_begin(void) {}
void plugin_ipc_track_end(void) {}
int plugin_ipc_check_reply(const char *id, int *ok, char *reason, size_t len) {
    (void)id; (void)ok; (void)reason; (void)len; return 0;
}
int bt_migrate_legacy_state(const char *dir, void (*log)(const char *)) { (void)dir; (void)log; return 0; }
void state_watch_notify_config_changed(const char *file) { (void)file; }

/* the state source of one device, set by a scenario ("tv=on") */
static char s_state_dev[32], s_state_power[8];
static long long s_state_ms; /* when it said so */
cJSON *device_state_entries(const char *device_id) {
    cJSON *arr = cJSON_CreateArray();
    if (device_id && s_state_dev[0] && strcmp(device_id, s_state_dev) == 0) {
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "power", s_state_power);
        cJSON_AddBoolToObject(e, "available", 1);
        cJSON_AddItemToArray(arr, e);
    }
    return arr;
}
int device_state_power(const char *device_id, long long *read_ms, int *link) {
    *read_ms = s_state_ms;
    *link = 0;
    return !s_state_dev[0] || strcmp(device_id, s_state_dev) != 0 ? -1 : strcmp(s_state_power, "on") == 0;
}

/* ---- what clients and hub_rf see ---- */

static hub_event_sink_fn s_sink;
int hub_events_subscribe(hub_event_sink_fn fn, void *user) { (void)user; s_sink = fn; return 0; }
void hub_events_emit(hub_event_type_t type, cJSON *payload) {
    char *text = cJSON_PrintUnformatted(payload);
    TRACE("event %s %s", type == HUB_EV_ACTIVITY_STATE ? "activity_state" : "?", text);
    free(text);
    cJSON_Delete(payload);
}

static void on_progress(const char *activity, orch_state_t state, int step, int total, const char *desc, int step_error,
                        int failed, void *user) {
    (void)user;
    TRACE("progress %s state=%d %d/%d error=%d failed=%d \"%s\"", activity, (int)state, step, total, step_error, failed, desc);
}

/* The files hub_rf and hub_btstack read. A change is recorded as it is made, by the rename() that
 * puts a file in place and the unlink() that removes it: their order counts (hub_rf). */
static const char *const k_files[] = {"/tmp/current_activity", "/tmp/activity_target", "/tmp/activity_state",
                                      "/tmp/activity_switches", "/data/harmony/current_activity"};
#define FILE_COUNT (sizeof(k_files) / sizeof(k_files[0]))
static char s_files[FILE_COUNT][40];

static void trace_files(void) {
    for (size_t i = 0; i < FILE_COUNT; i++) {
        char now[40] = "";
        FILE *f = fopen(k_files[i], "r");
        if (f) {
            if (!fgets(now, sizeof(now), f)) now[0] = '\0';
            fclose(f);
        }
        now[strcspn(now, "\n")] = '\0';
        if (strcmp(now, s_files[i]) == 0) continue;
        TRACE("file %s: %s", k_files[i], now[0] ? now : "(none)");
        snprintf(s_files[i], sizeof(s_files[i]), "%s", now);
    }
}

int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to) {
    int rc = __real_rename(from, to);
    if (s_trace) trace_files();
    return rc;
}

int __real_unlink(const char *path);
int __wrap_unlink(const char *path) {
    int rc = __real_unlink(path);
    if (s_trace) trace_files();
    return rc;
}

static void remove_files(void) {
    for (size_t i = 0; i < FILE_COUNT; i++) unlink(k_files[i]);
}

/* ---- scenarios ---- */

typedef struct {
    unsigned at_ms;
    const char *op;
    const char *arg;
} action_t;

#define ACTIONS_MAX 12
typedef struct {
    const char *name;
    const char *from; /* the activity the Hub is in at the start */
    action_t actions[ACTIONS_MAX];
} scenario_t;

static const scenario_t k_scenarios[] = {
    {"start", "-1", {{0, "switch", "movie"}}},
    {"start_no_marker", "-1", {{0, "switch", "game"}}},
    {"start_empty", "-1", {{0, "switch", "empty"}, {500, "switch", "-1"}}},
    {"power_off", "movie", {{0, "switch", "-1"}}},
    {"switch_shared_device", "movie", {{0, "switch", "game"}}},
    {"switch_back", "game", {{0, "switch", "movie"}}},
    /* the tail of the last transition still waits when the next one starts */
    {"tail_then_switch", "movie", {{0, "switch", "-1"}, {1500, "switch", "radio"}}},
    {"tail_then_power_off", "-1", {{0, "switch", "movie"}, {5800, "switch", "-1"}}},
    {"tail_then_help", "-1", {{0, "switch", "movie"}, {5800, "help", "movie"}}},
    {"tail_same_activity", "-1", {{0, "switch", "movie"}, {5800, "switch", "movie"}}},
    /* a request during a transition waits, the latest wins */
    {"queued_power_off", "-1", {{0, "switch", "movie"}, {1000, "switch", "-1"}}},
    {"queued_replaced", "-1", {{0, "switch", "movie"}, {1000, "switch", "-1"}, {1500, "switch", "game"}, {1600, "switch", "nowhere"}}},
    {"queued_dropped", "-1", {{0, "switch", "movie"}, {1000, "switch", "game"}, {1500, "switch", "movie"}}},
    {"queued_deleted", "-1", {{0, "switch", "movie"}, {1000, "switch", "game"}, {1500, "delete", "game"}}},
    {"stop_then_switch", "movie", {{0, "switch", "-1"}, {300, "switch", "radio"}}},
    {"current_deleted", "movie", {{0, "delete", "movie"}}},
    {"current_deleted_sending", "-1", {{0, "switch", "movie"}, {5800, "delete", "movie"}}},
    {"current_deleted_starting", "-1", {{0, "switch", "movie"}, {2000, "delete", "movie"}}},
    {"off_if_in", "-1", {{0, "switch", "movie"}, {500, "off_if_in", "game"}, {1000, "off_if_in", "movie"}}},
    {"off_if_in_queued", "-1", {{0, "switch", "movie"}, {500, "switch", "game"}, {1000, "off_if_in", "movie"}}},
    {"macros", "-1", {{0, "switch", "radio"}}},
    /* tail steps come due while a main step is still being sent */
    {"tail_late", "held", {{0, "switch", "slow"}}},
    {"bluetooth_keys", "-1", {{0, "switch", "keys"}, {6300, "switch", "-1"}}},
    {"menu_input", "-1", {{0, "position", "menu=TV"}, {0, "switch", "menu"}, {200, "position", "menu=TV"}, {4000, "position", "menu"}}},
    {"menu_input_unknown", "-1", {{0, "switch", "menu"}}},
    {"menu_input_cancelled", "-1", {{0, "position", "menu=TV"}, {0, "switch", "menu"}, {400, "cancel", ""}, {500, "position", "menu"}, {600, "switch", "menu"}}},
    {"menu_input_then_queued", "-1", {{0, "position", "menu=TV"}, {0, "switch", "menu"}, {400, "switch", "game"}}},
    {"menu_input_changed", "-1", {{0, "position", "menu=TV"}, {0, "switch", "menu"}, {400, "reload", ""}}},
    {"errors", "-1", {{0, "switch", "errors"}, {4000, "switch", "-1"}}},
    {"cancel_start", "-1", {{0, "switch", "movie"}, {1000, "switch", "game"}, {2000, "cancel", ""}, {3000, "switch", "game"}}},
    {"cancel_stop", "movie", {{0, "switch", "-1"}, {300, "cancel", ""}}},
    {"cancel_tail_hold", "-1", {{0, "switch", "movie"}, {6400, "cancel", ""}}},
    {"help", "movie", {{0, "help", "movie"}, {100, "help", "movie"}, {200, "switch", "-1"}}},
    {"help_state_on", "movie", {{0, "state", "tv=on"}, {0, "help", "movie"}}},
    {"help_toggle_off", "movie", {{0, "state", "amp=off"}, {0, "help", "movie"}}},
    {"help_not_running", "movie", {{0, "help", "game"}}},
    {"device_on", "movie", {{0, "on", "beam"}, {200, "on", "beam"}, {300, "on", "tv"}, {400, "help", "movie"}}},
    {"device_off", "movie", {{0, "off", "beam"}, {4000, "off", "box"}}},
    {"device_warmup_other", "-1", {{0, "on", "beam"}, {2500, "on", "amp"}, {3500, "off", "beam"}}},
    {"device_then_switch", "-1", {{0, "on", "beam"}, {200, "switch", "game"}}},
    {"device_warmup_switch", "-1", {{0, "on", "tv"}, {1000, "switch", "game"}}},
    {"device_off_then_switch", "game", {{0, "off", "beam"}, {200, "switch", "-1"}}},
    {"device_failed", "-1", {{0, "on", "dead"}, {1000, "on", "dead"}, {1500, "switch", "radio"}}},
    {"device_off_refused", "-1", {{0, "on", "stuck"}, {1000, "off", "stuck"}, {1100, "switch", "stuck"}}},
    {"device_mqtt", "-1", {{0, "on_mqtt", "beam"}}},
    {"device_cancel", "-1", {{0, "on", "beam"}, {500, "cancel", ""}}},
    {"device_during_switch", "-1", {{0, "switch", "movie"}, {500, "on", "beam"}, {6000, "on", "beam"}}},
    {"device_state_on", "-1", {{0, "state", "tv=on"}, {0, "on", "tv"}, {100, "off", "tv"}}},
};
#define SCENARIO_COUNT (sizeof(k_scenarios) / sizeof(k_scenarios[0]))

static void delete_activity(const char *id) {
    cJSON *root = config_store_activities_copy();
    cJSON *list = cJSON_GetObjectItemCaseSensitive(root, "activities");
    for (int i = cJSON_GetArraySize(list) - 1; i >= 0; i--) {
        const char *aid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(list, i), "id"));
        if (aid && strcmp(aid, id) == 0) cJSON_DeleteItemFromArray(list, i);
    }
    config_store_save_activities(root);
    cJSON *payload = cJSON_Parse("{\"files\":[\"activities\"]}");
    hub_event_t ev = {.type = HUB_EV_CONFIG_CHANGED, .payload = payload};
    if (s_sink) s_sink(&ev, NULL);
    cJSON_Delete(payload);
}

static void run_device_power(const char *dev, int on) {
    orch_device_power_info_t info;
    int rc = orch_power_device(dev, on, 0, &info, NULL);
    TRACE("  -> %d steps=%zu duration=%u warmup=%u reason=%s state=%s job=%u running=%d busy=%s:%s", rc, info.step_count,
          info.duration_ms, info.warmup_ms, info.reason, info.power_state, info.job_id, info.running, info.busy, info.busy_id);
}

static void run_help(const char *activity) {
    orch_toggle_t toggles[8];
    orch_help_device_t devs[8];
    size_t nt = 0, nd = 0;
    int rc = orch_repair_activity(activity, 0, toggles, 8, &nt, devs, 8, &nd, NULL, 0);
    TRACE("  -> %d", rc);
    for (size_t i = 0; i < nt; i++) TRACE("  ask %s %s", toggles[i].device_id, toggles[i].command);
    for (size_t i = 0; i < nd; i++) TRACE("  %s %s power=%s action=%d", devs[i].device_id, devs[i].command, devs[i].power, (int)devs[i].action);
}

static void run_action(const action_t *a) {
    char left[32] = "", current[64];
    const char *eq = strchr(a->arg, '=');
    snprintf(left, sizeof(left), "%.*s", (int)(eq ? eq - a->arg : (long)strlen(a->arg)), a->arg);
    TRACE("> %s %s", a->op, a->arg);
    if (strcmp(a->op, "switch") == 0) {
        int rc = orch_switch_activity(a->arg, 0, NULL, 0);
        TRACE("  -> %d", rc);
    } else if (strcmp(a->op, "off_if_in") == 0) {
        int rc = orch_power_off_if_in(a->arg);
        TRACE("  -> %d", rc);
    } else if (strcmp(a->op, "cancel") == 0) orch_cancel();
    else if (strcmp(a->op, "help") == 0) run_help(a->arg);
    else if (strcmp(a->op, "on") == 0) run_device_power(a->arg, 1);
    else if (strcmp(a->op, "off") == 0) run_device_power(a->arg, 0);
    else if (strcmp(a->op, "on_mqtt") == 0) {
        ha_send_ctx_t ctx;
        ha_ctx_init(&ctx, HA_ORIGIN_MQTT);
        ctx.request_id = "job-1";
        ha_send_ctx_t *prev = ha_ctx_push(&ctx);
        run_device_power(a->arg, 1);
        ha_ctx_pop(prev);
    }
    else if (strcmp(a->op, "delete") == 0) delete_activity(a->arg);
    else if (strcmp(a->op, "reload") == 0) config_store_init();
    else if (strcmp(a->op, "state") == 0) {
        snprintf(s_state_dev, sizeof(s_state_dev), "%s", left);
        snprintf(s_state_power, sizeof(s_state_power), "%s", eq + 1);
        s_state_ms = (long long)s_now_ms;
    } else if (strcmp(a->op, "position") == 0) {
        int status = orch_input_position(left, eq ? eq + 1 : NULL, current);
        TRACE("  -> %d input=%s", status, status == 200 ? current : "");
    } else {
        fprintf(stderr, "unknown action %s\n", a->op);
        _exit(2);
    }
    orch_status_t st;
    orch_get_status(&st);
    TRACE("  status %s target=%s state=%d busy=%d sending=%d queued=%s", st.activity, st.target, (int)st.state, st.busy,
          st.sending, st.queued);
}

static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0) {
        perror(path);
        _exit(2);
    }
}

static char *read_text(const char *path) {
    FILE *f = fopen(path, "r");
    char *text = NULL;
    size_t cap = 0;
    if (!f) return NULL;
    if (getdelim(&text, &cap, '\0', f) < 0) { free(text); text = NULL; }
    fclose(f);
    return text;
}

static void copy_config(const char *fixtures, const char *name, const char *to) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", fixtures, name);
    char *text = read_text(path);
    if (!text) {
        perror(path);
        _exit(2);
    }
    write_text(to, text);
    free(text);
}

/* No scenario lasts longer: the engine that never comes to rest is a failure, not a hang */
#define SCENARIO_MAX_MS 120000

static void run_scenario(const scenario_t *sc, unsigned tick_ms, const char *fixtures, const char *out) {
    char line[40];
    remove_files();
    s_trace = fopen(out, "a");
    if (!s_trace || !freopen("/dev/null", "w", stdout)) _exit(2);
    mkdir("/data/harmony", 0755);
    mkdir("/data/harmony/config", 0755);
    copy_config(fixtures, "devices.json", HARMONY_DEVICES_FILE);
    copy_config(fixtures, "activities.json", HARMONY_ACTIVITIES_FILE);
    snprintf(line, sizeof(line), "%s\n", sc->from);
    write_text("/data/harmony/current_activity", line);

    fprintf(s_trace, "# main loop every %u ms\n", tick_ms);
    config_store_init();
    orch_set_progress_callback(on_progress, NULL);
    orch_init();
    trace_files();
    size_t next = 0;
    for (;;) {
        while (next < ACTIONS_MAX && sc->actions[next].op && s_now_ms - T0_MS >= sc->actions[next].at_ms) {
            run_action(&sc->actions[next++]);
            trace_files();
        }
        long before = ftell(s_trace);
        int busy = orch_tick();
        /* reading the files every 1 ms would take most of the test's time */
        if (tick_ms > 1 || ftell(s_trace) != before) trace_files();
        if (!busy && !orch_is_sending() && (next >= ACTIONS_MAX || !sc->actions[next].op)) break;
        if (s_now_ms - T0_MS > SCENARIO_MAX_MS) {
            TRACE("never came to rest");
            break;
        }
        s_now_ms += tick_ms;
    }
    TRACE("end in %s", orch_get_current_activity());
    fclose(s_trace);
    _exit(0);
}

/* 1 when both are equal; else prints the first line that differs */
static int same_trace(const char *name, const char *want, const char *got) {
    for (int line = 1; ; line++) {
        size_t w = strcspn(want, "\n"), g = strcspn(got, "\n");
        if (w != g || strncmp(want, got, w) != 0 || want[w] != got[g]) {
            printf("  FAIL %s, line %d\n    recorded: %.*s\n    now:      %.*s\n", name, line, (int)w, want, (int)g, got);
            return 0;
        }
        if (!want[w]) return 1;
        want += w + 1;
        got += g + 1;
    }
}

/* The number of traces no scenario names: a renamed scenario leaves its old one behind */
static int stray_traces(const char *fixtures) {
    int strays = 0;
    DIR *dir = opendir(fixtures);
    for (struct dirent *e; dir && (e = readdir(dir));) {
        const char *ext = strrchr(e->d_name, '.');
        if (!ext || strcmp(ext, ".txt") != 0) continue;
        size_t len = (size_t)(ext - e->d_name), i = 0;
        while (i < SCENARIO_COUNT && (strlen(k_scenarios[i].name) != len || strncmp(k_scenarios[i].name, e->d_name, len) != 0)) i++;
        if (i < SCENARIO_COUNT) continue;
        printf("  FAIL %s has no scenario\n", e->d_name);
        strays++;
    }
    if (dir) closedir(dir);
    return strays;
}

int main(int argc, char **argv) {
    static const unsigned k_ticks[] = {40, 1};
    if (argc < 2 || !getenv("HARMONY_MOCK_DIR")) {
        fprintf(stderr, "usage: HARMONY_MOCK_DIR=<dir> LD_PRELOAD=libmock_hardware.so %s <fixtures> [--record]\n", argv[0]);
        return 2;
    }
    /* one run at a time: the engine's files in /tmp have fixed names */
    int lock = open("/tmp", O_RDONLY | O_DIRECTORY);
    if (lock < 0 || flock(lock, LOCK_EX) != 0) {
        perror("/tmp");
        return 2;
    }
    const char *fixtures = argv[1];
    int record = argc > 2 && strcmp(argv[2], "--record") == 0, fails = 0;
    char out[512], path[512];
    snprintf(out, sizeof(out), "%s/orch_trace.txt", getenv("HARMONY_MOCK_DIR"));
    for (size_t i = 0; i < SCENARIO_COUNT; i++) {
        const scenario_t *sc = &k_scenarios[i];
        snprintf(path, sizeof(path), "%s/%s.txt", fixtures, sc->name);
        unlink(out);
        int ran = 1;
        for (size_t t = 0; t < sizeof(k_ticks) / sizeof(k_ticks[0]); t++) {
            int status = 0;
            fflush(stdout);
            pid_t pid = fork();
            if (pid == 0) run_scenario(sc, k_ticks[t], fixtures, out);
            if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) ran = 0;
        }
        char *got = read_text(out), *want = record ? NULL : read_text(path);
        int ok = ran && got && !strstr(got, "never came to rest");
        if (!ok) printf("  FAIL %s did not run to its end\n", sc->name);
        else if (record) write_text(path, got);
        else if (!want) { ok = 0; printf("  FAIL %s has no recorded trace\n", sc->name); }
        else ok = same_trace(sc->name, want, got);
        if (ok) printf("  PASS %s%s\n", sc->name, record ? " recorded" : "");
        else fails++;
        free(got);
        free(want);
    }
    fails += stray_traces(fixtures);
    remove_files(); /* the next tests of the suite start without them */
    printf(fails ? "orchestrator traces: %d FAILED\n" : "all orchestrator traces are as recorded\n", fails);
    return fails ? 1 : 0;
}
