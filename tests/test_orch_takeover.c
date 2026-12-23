/*
 * A transition that takes over from another one (docs/ACTIVITY_FSM_DESIGN.md 3, roadmap 3.2): what
 * the new plan sends. The real builder (orchestrator_queue.c) and the real machine, on a simulated
 * clock, with a configuration written here:
 *
 *  1. a stop during a start powers off what the start had powered on, and nothing else; a power
 *     command that could not be sent does not count
 *  2. a switch during a start: a device that is on and that the new activity uses is left alone (a
 *     toggle is never sent twice), with the rest of its warm-up; one that is on and not used is
 *     powered off, one still off is powered on
 *  3. the stop sequence of the activity being left goes on where it was, and back to that activity
 *     it does not run at all; the devices powered off meanwhile are powered on again
 *  4. several takeovers in a row
 *  5. the waiting tail of the last switch is dropped, its power steps come from the new plan; the
 *     same activity again keeps the tail; Help sends it first
 *  6. a Bluetooth link still to be closed is closed by the next plan
 *  7. an input menu walk is never cut: the request takes over right after its last command
 *  8. a device state newer than the Hub's last power command decides; an older one does not, with
 *     the exception of a Bluetooth link (5.3)
 *  9. a device-power job sends all its commands, only its wait ends
 * 10. a plan that cannot be built changes nothing; a dry run while a tail waits lists what the switch
 *     would send
 * 11. a request during a power off: a start, a start of the activity being left, another power off
 * 12. the order of the files and events other daemons read: /tmp/activity_target before
 *     /tmp/activity_switches, the files of the Switched step before its activity_state event
 * 13. the activity and the step number every command carries (docs/API.md 14.2), a held key's
 *     release included, when another transition has taken over meanwhile
 * 14. a cancel keeps what the interrupted transition had switched: the next start sends no toggle
 *     twice, a power off reaches what is on; so does one of a device-power job
 * 15. a power command whose refusal comes later: the device is as it was before it, whatever was
 *     sent since
 * 16. abort on a tail step: the power steps behind it still go out
 * 17. what the Hub finds out after it has built a plan: a toggle of it that is one too many is left
 *     out, on both tracks, and the steps behind it keep their times
 * 18. the answer to a Help question: the device is on from then on, unless its toggle is refused
 * 19. a power off during a device's warm-up, over infrared (nothing confirms it): a discrete one at
 *     once and again at the end of the warm-up, any other one only then; a next request plans both anew
 */
#include <time.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

/* the simulated clock moves only in run_*() below */
#include "orch_sandbox.h"
/* every state file as it is written, in the record with the sends and the events */
#undef atomic_file_write_str
static int rec_file(const char *path, const char *text);
#define atomic_file_write_str rec_file
#include "../payload/source/orchestrator.c"
#include "../payload/source/orchestrator_queue.c"
#define ORCH_STUBS_BUILDER 0
#include "orch_stubs.h"
#undef atomic_file_write_str
static int rec_file(const char *path, const char *text) {
    char line[80];
    snprintf(line, sizeof(line), "%.*s", (int)strcspn(text, "\n"), text);
    rec("file %s %s", path, line);
    return atomic_file_write_str(sandbox_path(path), text);
}

static char s_ctx[1024]; /* "tv/PowerOn=A#1 ": each command with its activity and step number */
static const char *s_fail_cmd = ""; /* "device/command" that cannot be sent */
static int s_late;                  /* the result of a command comes later: late() */
static unsigned s_late_token;       /* of the last one */
static const char *s_during;        /* the result of the next command comes while it is sent */
static const char *s_cancel_in = ""; /* "device/command": a cancel comes while it goes out */
static void late(unsigned token, const char *result) {
    orch_step_result(token, result, "timed out");
    orch_tick();
}
int stub_send(const char *device, const char *command, int action) {
    if (s_late && g_ha_ctx->step_token) {
        s_late_token = g_ha_ctx->step_token;
        g_ha_ctx->step_begun = 1;
    }
    if (s_during) {
        g_ha_ctx->step_begun = 1;
        orch_step_result(g_ha_ctx->step_token, s_during, "refused");
        s_during = NULL;
    }
    char what[128];
    snprintf(what, sizeof(what), "%s/%s", device, command);
    if (strcmp(what, s_cancel_in) == 0) {
        s_cancel_in = "";
        orch_cancel();
    }
    size_t l = strlen(s_ctx);
    if (action != HW_BTN_ACTION_REPEAT)
        snprintf(s_ctx + l, sizeof(s_ctx) - l, "%s%s%s=%s#%d", l ? " " : "",
             action == HW_BTN_ACTION_PRESS ? "press " : action == HW_BTN_ACTION_RELEASE ? "release " : "", what,
                 g_ha_ctx && g_ha_ctx->activity ? g_ha_ctx->activity : "?", g_ha_ctx ? g_ha_ctx->step : -1);
    return strcmp(what, s_fail_cmd) == 0 ? -1 : 0;
}

/* ---- the configuration -------------------------------------------------------------------------- */
/* tv: discrete power, warm-up 3 s. amp: a toggle, warm-up 1.5 s. box: Bluetooth, its power by its own
 * sequences. spk: Bluetooth, always on. lamp: a toggle, no warm-up. menu: always on, its input is
 * reached through its menu. proj, old, cast: warm-up 2 s; proj's power-off sequence has a discrete
 * power off, old's only keys of its menu; cast (discrete) and dong (a toggle) are Bluetooth hosts. */
static struct ir_command c_tv[] = {{.name = "PowerOn"}, {.name = "PowerOff"}, {.name = "Hdmi1"}, {.name = "Hdmi2"}};
static struct ir_command c_amp[] = {{.name = "PowerToggle"}, {.name = "Tuner"}, {.name = "Mute"}};
static struct ir_command c_box[] = {{.name = "Home"}, {.name = "Sleep"}, {.name = "Select"}};
static struct ir_command c_lamp[] = {{.name = "PowerToggle"}};
static struct ir_command c_menu[] = {{.name = "Source"}, {.name = "Down"}, {.name = "Ok"}};
static struct ir_command c_proj[] = {{.name = "PowerOn"}, {.name = "PowerOff"}, {.name = "Lid"}};
static struct ir_command c_old[] = {{.name = "Wake"}, {.name = "Menu"}, {.name = "Ok"}};
static struct activity_step s_proj_off[] = {{.type = "Command", .device_id = "proj", .command = "PowerOff", .delay_ms = 200},
                                            {.type = "Command", .device_id = "proj", .command = "Lid", .delay_ms = 100}};
static struct activity_step s_old_on[] = {{.type = "Command", .device_id = "old", .command = "Wake", .delay_ms = 100}};
static struct activity_step s_old_off[] = {{.type = "Command", .device_id = "old", .command = "Menu", .delay_ms = 200},
                                           {.type = "Delay", .delay_ms = 700},
                                           {.type = "Command", .device_id = "old", .command = "Ok", .delay_ms = 100}};
static struct activity_step s_box_on[] = {{.type = "Command", .device_id = "box", .command = "Home", .delay_ms = 400}};
static struct activity_step s_box_off[] = {{.type = "Command", .device_id = "box", .command = "Sleep", .delay_ms = 600}};
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))
int load_ir_inventory(struct ir_inventory *inv) {
    struct ir_device d[] = {
        {.id = "tv", .name = "tv", .command_count = N(c_tv), .commands = c_tv, .power_on_delay = 3000, .inter_device_delay = 100},
        {.id = "amp", .name = "amp", .command_count = N(c_amp), .commands = c_amp, .power_on_delay = 1500, .inter_device_delay = 100},
        {.id = "box", .name = "box", .command_count = N(c_box), .commands = c_box, .power_on_count = 1, .power_on_steps = s_box_on,
         .power_off_count = 1, .power_off_steps = s_box_off},
        {.id = "spk", .name = "spk", .is_power_always_on = 1},
        {.id = "lamp", .name = "lamp", .command_count = N(c_lamp), .commands = c_lamp, .inter_device_delay = 100},
        {.id = "menu", .name = "menu", .command_count = N(c_menu), .commands = c_menu, .is_power_always_on = 1},
        {.id = "proj", .name = "proj", .command_count = N(c_proj), .commands = c_proj, .power_on_delay = 2000,
         .inter_device_delay = 100, .power_off_count = 2, .power_off_steps = s_proj_off},
        {.id = "old", .name = "old", .command_count = N(c_old), .commands = c_old, .power_on_delay = 2000,
         .power_on_count = 1, .power_on_steps = s_old_on, .power_off_count = 3, .power_off_steps = s_old_off},
        {.id = "cast", .name = "cast", .command_count = N(c_proj), .commands = c_proj, .power_on_delay = 2000, .inter_device_delay = 100},
        {.id = "dong", .name = "dong", .command_count = N(c_lamp), .commands = c_lamp, .power_on_delay = 2000, .inter_device_delay = 100},
    };
    inv->device_count = N(d);
    memcpy(inv->devices, d, sizeof(d));
    return 0;
}
void free_ir_inventory(struct ir_inventory *inv) { (void)inv; }

static struct activity_item *act(struct activity_inventory *inv, const char *id, const char *d1, const char *d2, const char *d3) {
    struct activity_item *a = &inv->items[inv->count++];
    memset(a, 0, sizeof(*a));
    snprintf(a->id, sizeof(a->id), "%s", id);
    const char *d[] = {d1, d2, d3};
    for (int i = 0; i < 3 && d[i]; i++) snprintf(a->device_ids[a->device_count++], 32, "%s", d[i]);
    return a;
}
static void step(struct activity_step *steps, int *n, const char *type, const char *dev, const char *cmd, int delay) {
    struct activity_step *s = &steps[(*n)++];
    memset(s, 0, sizeof(*s));
    snprintf(s->type, sizeof(s->type), "%s", type);
    snprintf(s->device_id, sizeof(s->device_id), "%s", dev);
    snprintf(s->command, sizeof(s->command), "%s", cmd);
    s->delay_ms = delay;
}
#define START(...) step(a->start_steps, &a->start_count, __VA_ARGS__)
#define STOP(...) step(a->stop_steps, &a->stop_count, __VA_ARGS__)

static int s_no_inventory;
static const char *s_deleted; /* an activity that is gone from the configuration */
int load_activity_inventory(struct activity_inventory *inv) {
    if (s_no_inventory) return -1;
    memset(inv, 0, sizeof(*inv));
    struct activity_item *a = act(inv, "A", "tv", "amp", NULL);
    START("Command", "tv", "Hdmi1", 200);
    STOP("Command", "amp", "Mute", 200);
    STOP("Command", "tv", "Hdmi2", 200);
    STOP("Switched", "", "", 0);
    STOP("Delay", "", "", 5000);
    STOP("Command", "tv", "PowerOff", 100);
    STOP("Command", "amp", "PowerToggle", 100);
    a = act(inv, "B", "tv", "box", NULL);
    START("Command", "box", "Select", 200);
    START("Switched", "", "", 0);
    START("Delay", "", "", 4000);
    START("Command", "tv", "Hdmi2", 100);
    a = act(inv, "C", "amp", "lamp", NULL);
    START("Command", "amp", "Tuner", 200);
    a = act(inv, "S", "spk", "amp", NULL); /* its start sequence powers the amp itself */
    START("Command", "amp", "PowerToggle", 300);
    START("Command", "amp", "Tuner", 200);
    a = act(inv, "M", "menu", NULL, NULL);
    snprintf(a->input_targets[0].id, sizeof(a->input_targets[0].id), "menu");
    snprintf(a->input_targets[0].name, sizeof(a->input_targets[0].name), "Three");
    a->input_count = 1;
    a = act(inv, "H", "spk", NULL, NULL); /* a held key */
    START("Command", "tv", "Hdmi1", 100);
    START("Command", "tv", "Hdmi2", 100);
    a->start_steps[a->start_count - 1].hold_ms = 2000;
    START("Command", "spk", "Volume", 100);
    a = act(inv, "T", "tv", NULL, NULL); /* switches a device it does not list */
    START("Command", "amp", "PowerToggle", 300);
    a = act(inv, "D", "spk", NULL, NULL); /* a device that needs its toggle twice */
    START("Command", "lamp", "PowerToggle", 300);
    START("Command", "lamp", "PowerToggle", 300);
    act(inv, "P", "proj", "old", NULL);
    act(inv, "K", "cast", "dong", NULL);
    a = act(inv, "Q", "tv", NULL, NULL); /* its stop tail powers the TV off */
    STOP("Switched", "", "", 0);
    STOP("Command", "tv", "PowerOff", 100);
    for (int i = 0; s_deleted && i < inv->count; i++)
        if (strcmp(inv->items[i].id, s_deleted) == 0) inv->items[i] = inv->items[--inv->count];
    return 0;
}

static cJSON *s_inputs, *s_profile;
const cJSON *config_input_profile(const char *id, unsigned *revision, int *position, const cJSON **inputs_out) {
    if (strcmp(id, "menu") != 0) return NULL;
    *revision = 7;
    *position = 0;
    *inputs_out = s_inputs;
    return s_profile;
}
int input_index(const cJSON *inputs, const char *name) {
    for (int i = 0; i < cJSON_GetArraySize(inputs); i++) {
        const char *n = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(inputs, i), "name"));
        if (n && strcasecmp(n, name) == 0) return i;
    }
    return -1;
}
void config_store_lock(void) {}
void config_store_unlock(void) {}
cJSON *hw_device_command_copy_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                  const char *transport, const char *plugin_id) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    return NULL;
}
int hw_macro_parse_steps(const cJSON *cmd, hw_macro_step_t *steps, int max) { (void)cmd; (void)steps; (void)max; return 0; }
int hw_device_bt_host(const char *id, char *out, size_t len) {
    if (strcmp(id, "box") != 0 && strcmp(id, "spk") != 0 && strcmp(id, "cast") != 0 && strcmp(id, "dong") != 0) return 0;
    snprintf(out, len, "00:11:22:33:44:55");
    return 1;
}
int hw_device_bt_host_inst(const char *id, char *out, size_t len, char *inst) {
    if (inst) strcpy(inst, "default"); /* one adapter (bt_route.h) */
    return hw_device_bt_host(id, out, len);
}
int hw_device_bt_disconnect(const char *id) { rec("send %s/close", id); return 0; }

/* what the state source of one device says */
static struct { const char *id; int on; uint64_t read_ms; int link; } s_state;
int device_state_power(const char *device, long long *read_ms, int *link) {
    *read_ms = (long long)s_state.read_ms;
    *link = s_state.link;
    return s_state.id && strcmp(s_state.id, device) == 0 ? s_state.on : -1;
}
cJSON *device_state_entries(const char *device) {
    cJSON *arr = cJSON_CreateArray();
    if (!s_state.id || strcmp(s_state.id, device) != 0) return arr;
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "power", s_state.on ? "on" : "off");
    cJSON_AddBoolToObject(e, "available", 1);
    cJSON_AddItemToArray(arr, e);
    return arr;
}

/* ---- driving ------------------------------------------------------------------------------------- */
static int busy_or_sending(void) { return orch_is_busy() || orch_is_sending(); }

/* passes until text was recorded (its command is out), or for ms */
static void run_to(const char *text) {
    int had = count(text);
    for (int i = 0; i < 60000 && count(text) == had; i++) {
        orch_tick();
        if (count(text) == had) s_now_ms++;
    }
}
static void run_ms(int ms) {
    while (ms-- > 0) {
        orch_tick();
        s_now_ms++;
    }
}
static void run_out(void) {
    for (int i = 0; i < 60000 && busy_or_sending(); i++) run_ms(1);
}

static void state(const char *id, int on) {
    s_state.id = id;
    s_state.on = on;
    s_state.read_ms = s_now_ms + 1; /* newer than what the Hub has sent */
    run_ms(5);
}

static void from(const char *act_id) {
    orch_cancel();
    orch_tick();
    forget();
    s_late = 0;
    s_now_ms += 100000;
    memset(&s_state, 0, sizeof(s_state));
    s_fail_cmd = "";
    s_ctx[0] = '\0';
    snprintf(g_current_act, sizeof(g_current_act), "%s", act_id);
    set_state(strcmp(act_id, ORCH_POWEROFF_ID) == 0 ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
    rec_clear();
}
static int go(const char *act_id) { return orch_switch_activity(act_id, 0, NULL, 0); }
static int in(const char *act_id) { return strcmp(orch_get_current_activity(), act_id) == 0; }

/* ---- the scenarios -------------------------------------------------------------------------------- */
static void t_stop_during_start(void) {
    printf("[-] 1. a stop during a start\n");
    from("-1");
    go("A");
    run_to("send tv/PowerOn");
    check(go("-1") == 0, "a power off after the TV's power on: started");
    run_out();
    check_sends("send tv/PowerOn | send tv/PowerOff", "the TV goes off, the amp was never on: no toggle");
    check(in("-1") && orch_get_state() == ORCH_STATE_IDLE, "PowerOff");
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    run_ms(1000); /* in the warm-up */
    go("-1");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/PowerOff | send amp/PowerToggle",
                "both were on: both go off, without the rest of the warm-up");
    check(at("send tv/PowerOff") == at("send amp/PowerToggle") + 1000, "at once");
    from("-1");
    s_fail_cmd = "amp/PowerToggle";
    go("A");
    run_to("send amp/PowerToggle");
    s_fail_cmd = "";
    go("-1");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/PowerOff",
                "a toggle that could not be sent does not count: no second one");
    from("-1");
    go("S");
    run_to("send amp/PowerToggle");
    go("-1");
    run_out();
    check_sends("send amp/PowerToggle | send spk/close | send amp/PowerToggle",
                "a power command of the start sequence counts too; the always-on device's link is closed");
}

static void t_switch_during_start(void) {
    printf("[-] 2. a switch during a start\n");
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    run_ms(500);
    check(go("C") == 0, "A to C in the warm-up: started");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/PowerOff | send lamp/PowerToggle | send amp/Tuner",
                "the amp stays on, the TV goes off, the lamp comes on");
    check(in("C"), "in C");
    check(at("send amp/Tuner") - at("send amp/PowerToggle") >= 1500, "the amp's own warm-up is waited for");
    from("-1");
    go("A");
    run_to("send tv/PowerOn");
    go("S");
    run_out();
    check_sends("send tv/PowerOn | send tv/PowerOff | send amp/PowerToggle | send amp/Tuner",
                "the amp was still off: S's own sequence powers it");
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    go("S");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/PowerOff | send amp/Tuner",
                "the amp is on: the toggle in S's own sequence is left out");
}

static orch_step_t *queued(const char *command) {
    for (size_t i = 0; i < g_queue_len; i++)
        if (strcmp(g_queue[i].command_name, command) == 0) return &g_queue[i];
    for (size_t i = 0; i < g_bg_len; i++)
        if (strcmp(g_bg_queue[i].step.command_name, command) == 0) return &g_bg_queue[i].step;
    printf("  no step %s\n", command);
    exit(1);
}

static void t_leaving(void) {
    printf("[-] 3. the stop sequence of the activity being left\n");
    from("A");
    go("B");
    run_to("send amp/Mute");
    go("C");
    run_out();
    check_sends("send amp/Mute | send tv/Hdmi2 | send box/close | send lamp/PowerToggle | send amp/Tuner | send tv/PowerOff",
                "A's stop sequence goes on (amp/Mute once), its tail for C: the TV off, the amp used by C; B's box, "
                "never powered, may have connected already: its link is closed");
    from("A");
    go("B");
    run_to("send box/Home");
    go("C");
    run_out();
    check_sends("send amp/Mute | send tv/Hdmi2 | send box/Home | send tv/PowerOff | send box/Sleep | send box/close | "
                "send lamp/PowerToggle | send amp/Tuner",
                "the stop sequence was done: not again; what is on and not in C goes off, B's box too");
    from("A");
    go("C");
    run_to("send lamp/PowerToggle");
    go("A");
    run_out();
    check_sends("send amp/Mute | send tv/Hdmi2 | send lamp/PowerToggle | send lamp/PowerToggle | send tv/Hdmi1",
                "back to A: no stop sequence, its devices are still on, C's lamp goes off");
    check(in("A"), "in A");
    rec_clear();
    go("C");
    run_to("send amp/Mute");
    check(count("send amp/Mute") == 1, "a later stop of A runs its stop sequence from the start");
    from("A");
    go("B");
    run_to("send box/Home");
    go("A");
    run_to("send box/Sleep");
    go("C");
    run_out();
    check(count("send amp/Mute") == 2 && count("send tv/Hdmi2") == 2, "also one that comes while the way back runs");
    from("A");
    go("B");
    run_to("send box/Home");
    s_deleted = "A"; /* a restored configuration */
    go("C");
    run_out();
    s_deleted = NULL;
    check(count("send tv/PowerOff") == 1, "A is gone meanwhile: the TV, on under A and B, goes off");
    from("A");
    go("-1");
    run_to("send tv/PowerOff"); /* the tail, after 5 s: the power off has ended */
    check(in("-1") && orch_is_sending(), "the stop tail still sends");
    go("A");
    run_out();
    check_sends("send amp/Mute | send tv/Hdmi2 | send tv/PowerOff | send tv/PowerOn | send tv/Hdmi1",
                "a start during the stop tail: the TV is off and comes on, the amp was still on");
}

static void t_chain(void) {
    printf("[-] 4. several takeovers in a row\n");
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    go("B");
    run_to("send amp/PowerToggle"); /* off again */
    go("C");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send amp/PowerToggle | send tv/PowerOff | "
                "send box/close | send amp/PowerToggle | send lamp/PowerToggle | send amp/Tuner",
                "A, B, C: every device ends as C wants it, no toggle too many");
    check(in("C"), "in C");
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    go("C");
    go("A");
    go("-1");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/PowerOff | send amp/PowerToggle",
                "requests one after the other with nothing sent between: the last one from what is on");
}

static void t_tail(void) {
    printf("[-] 5. the waiting tail\n");
    from("A");
    go("B");
    run_to("send box/Select");
    run_ms(500);
    check(in("B") && !orch_is_busy(), "B runs, the amp's toggle of A's stop tail waits");
    check(go("C") == 0, "B to C");
    run_out();
    check_sends("send amp/Mute | send tv/Hdmi2 | send box/Home | send box/Select | send tv/PowerOff | send box/Sleep | "
                "send box/close | send lamp/PowerToggle | send amp/Tuner",
                "the amp is still on and C uses it: neither the tail nor C toggles it");
    from("A");
    go("B");
    run_to("send box/Select");
    run_ms(500);
    go("-1");
    run_out();
    check_sends("send amp/Mute | send tv/Hdmi2 | send box/Home | send box/Select | send tv/PowerOff | send box/Sleep | "
                "send box/close | send amp/PowerToggle",
                "power off: A's amp, left on by the dropped tail, goes off too");
    from("A");
    go("B");
    run_to("send box/Select");
    run_ms(500);
    check(go("B") == 0 && orch_is_sending(), "B again: nothing to do, the tail stays");
    check(count("state starting B busy=1 sending=1 queued=null") == 1 && count("state running B*") >= 2,
          "the events of an empty transition go out");
    run_out();
    check(count("send amp/PowerToggle") == 1 && count("send tv/Hdmi2") == 2, "the whole tail went out");
    from("-1");
    go("B");
    run_to("send box/Select");
    run_ms(500);
    orch_toggle_t tg[4];
    size_t n = 0;
    rec_clear();
    check(orch_repair_activity("B", 0, tg, 4, &n, NULL, 0, NULL, NULL, 0) == 0, "Help while B's start tail waits");
    run_to("send box/Home");
    check_sends("send tv/Hdmi2 | send tv/PowerOn | send box/Home", "the tail goes out first");
    go("C");
    run_out();
    check(count("send tv/PowerOff") == 1 && count("send box/Sleep") == 1, "a switch during Help: B's devices are on, they go off");
}

static void t_link(void) {
    printf("[-] 6. a Bluetooth link still to be closed\n");
    from("B");
    go("C");
    run_to("send box/Sleep");
    go("A");
    run_out();
    check_sends("send tv/PowerOff | send box/Sleep | send box/close | send tv/PowerOn | send amp/PowerToggle | send tv/Hdmi1",
                "the box went to sleep under C, A closes its link");
    from("B");
    go("A");
    run_to("send box/Sleep");
    go("B");
    run_out();
    check(count("send box/close") == 1 && at("send box/close") < at("send box/Home"),
          "back to B: the link is closed before the key that wakes the box");
    from("A");
    go("B");
    run_to("send box/Home");
    go("C");
    run_to("send box/Sleep");
    go("-1");
    run_out();
    check(count("send box/close") == 1, "a box neither A nor C uses: the third request closes its link");
    from("S");
    go("C");
    run_to("send spk/close");
    go("-1");
    run_out();
    check(count("send spk/close") == 2, "a link of the activity being left is closed again at a power off (harmless)");
}

static void t_walk(void) {
    printf("[-] 7. an input menu walk is never cut\n");
    from("-1");
    go("M");
    run_to("send menu/Source");
    check(go("C") == 1, "a switch in the middle of the walk: queued (1)");
    char q[32];
    check(orch_get_queued_activity(q, sizeof(q)) && strcmp(q, "C") == 0, "C waits");
    check(go("A") == 1 && go("C") == 1, "the latest one counts");
    run_out();
    check_sends("send menu/Source | send menu/Down | send menu/Down | send menu/Ok | send amp/PowerToggle | "
                "send lamp/PowerToggle | send amp/Tuner",
                "the walk goes to its last command, then C");
    check(at("send amp/PowerToggle") - at("send menu/Ok") <= 1, "without the wait after the walk");
    from("-1");
    g_dry_run = 0; /* a dry run keeps the estimate */
    go("M");
    run_to("send menu/Down");
    orch_cancel();
    run_out();
    g_dry_run = 1;
    check_sends("send menu/Source | send menu/Down", "a cancel stops it there, as before");
    check(count("input menu -1") >= 1 && count("input menu 2") == 0, "the menu's input is then unknown");
}

static void t_state(void) {
    printf("[-] 8. the device state\n");
    from("-1");
    go("C");
    run_to("send amp/PowerToggle");
    s_state.id = "tv";
    s_state.on = 1;
    s_state.read_ms = s_now_ms - 50000;
    go("A");
    run_out();
    check_sends("send amp/PowerToggle | send tv/Hdmi1", "a TV its source shows on: no power on (the Hub sent it nothing)");
    from("-1");
    go("A");
    run_to("send tv/PowerOn");
    run_ms(10);
    go("-1");
    run_to("send tv/PowerOff");
    s_state.id = "tv";
    s_state.on = 1;
    s_state.read_ms = s_now_ms - 5; /* before the power off */
    go("A");
    run_out();
    check(count("send tv/PowerOn") == 2, "an on from before the Hub's power off does not count");
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    run_ms(10);
    s_state.id = "amp";
    s_state.on = 0;
    s_state.read_ms = s_now_ms;
    go("-1");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/PowerOff",
                "an amp its source shows off since: no toggle");
    from("-1");
    go("A");
    run_to("send tv/PowerOn");
    run_ms(10);
    s_state.id = "tv";
    s_state.on = 0;
    s_state.read_ms = s_now_ms;
    go("-1");
    run_out();
    check_sends("send tv/PowerOn | send tv/PowerOff", "a discrete power off is sent whatever the state says");
    from("-1");
    s_state.id = "tv";
    s_state.on = 1;
    s_state.read_ms = s_now_ms;
    go("A");
    run_out();
    check(count("send tv/PowerOn") == 1, "a switch that takes nothing over follows the activities, as before");
    /* devices a switch before the last one left on: the state decides for them too */
    for (int k = 0; k < 2; k++) {
        from("A");
        go("B");
        run_to("send box/Select");
        run_ms(500);
        state("amp", 0);
        go(k ? "H" : "-1");
        run_out();
        check(count("send amp/PowerToggle") == 0, k ? "nor does a switch to a third activity"
                                                    : "A's amp, left on by B and then off by hand: Power Off does not toggle it");
    }
    from("A");
    go("B");
    run_to("send box/Home");
    go("C");
    run_to("send box/close");
    state("box", 1);
    go("A");
    run_out();
    check(count("send box/Sleep") == 2, "B's box, on again after its power off: it goes off with the next switch");
    from("A");
    go("C");
    run_to("send amp/Tuner");
    run_ms(500); /* A's stop tail, with the TV's power off, waits */
    state("tv", 0);
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 1, "a discrete power off goes out all the same");
    /* the times themselves; the Hub's last command to tv was a power on, to amp a toggle to off */
    from("A");
    go("-1");
    run_out();
    long long cmd = (long long)s_t0 + at("send tv/PowerOff");
    check(state_fresh("tv", 1, cmd + 1, 0) && !state_fresh("tv", 1, cmd, 0) && !state_fresh("tv", 0, cmd - 1, 0),
          "a state read after the command counts, one read before it does not");
    check(state_fresh("nobody", 1, 1, 0), "a device the Hub never powered: any state counts");
    uint64_t keep = s_now_ms;
    s_now_ms = (uint64_t)cmd + 29999;
    check(!state_fresh("tv", 1, cmd - 5000, 1), "a link still up 30 s after a power off is not on yet");
    s_now_ms = (uint64_t)cmd + 30000;
    check(state_fresh("tv", 1, cmd - 5000, 1), "after 30 s it is");
    s_now_ms = keep;
    from("-1");
    go("A");
    run_to("send tv/PowerOn");
    cmd = (long long)s_now_ms;
    check(state_fresh("tv", 1, cmd - 5000, 1) && !state_fresh("tv", 0, cmd - 5000, 1),
          "after a power on: a link up is on, a link down since before is not off");
}

static void t_job(void) {
    printf("[-] 9. a device-power job\n");
    from("-1");
    orch_device_power_info_t info;
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0, "the amp on");
    check(go("C") == 1, "a switch before its command: queued");
    run_out();
    check_sends("send amp/PowerToggle | send lamp/PowerToggle | send amp/Tuner", "the command goes out, C does not send it again");
    check(at("send lamp/PowerToggle") - at("send amp/PowerToggle") <= 1, "C starts right after it");
    check(at("send amp/Tuner") - at("send amp/PowerToggle") >= 1600, "and waits for the amp's warm-up");
    from("-1");
    orch_power_device("amp", 1, 0, &info, NULL);
    go("C");
    s_fail_cmd = "amp/PowerToggle";
    run_to("send amp/PowerToggle");
    s_fail_cmd = "";
    run_out();
    check(count("send amp/PowerToggle") == 2, "a command that cannot be sent: the amp is off, C powers it on");
    from("-1");
    orch_power_device("amp", 1, 0, &info, NULL);
    run_to("send amp/PowerToggle");
    go("C");
    run_to("send lamp/PowerToggle");
    go("A");
    run_out();
    check(count("send amp/PowerToggle") == 1, "a takeover of that switch still knows the amp is on");
    from("B");
    orch_power_device("box", 0, 0, &info, NULL);
    check(go("-1") == 1, "a power off during a job of two commands: queued");
    run_out();
    check_sends("send box/Sleep | send box/close | send tv/PowerOff | send box/close",
                "both go out, then the power off, which does not send Sleep again");
    from("B");
    orch_power_device("box", 0, 0, &info, NULL);
    queued("Sleep")->complete = STEP_COMPLETE_ACKED;
    s_late = 1;
    run_to("send box/Sleep");
    s_late = 0;
    run_ms(5);
    check(go("-1") == 1, "a power off while the job's first command waits for its acknowledgement: queued");
    uint64_t next = next_move_ms(s_now_ms);
    check(next && next <= s_now_ms, "the machine moves at once");
    run_to("send tv/PowerOff");
    check(at("send box/close") == 600 && at("send tv/PowerOff") <= 601, "the job's gaps are kept, the wait is not");
    from("A");
    orch_power_device("tv", 0, 0, &info, NULL);
    queued("PowerOff")->complete = STEP_COMPLETE_ACKED;
    s_late = 1;
    run_to("send tv/PowerOff");
    s_late = 0;
    check(go("C") == 0, "a switch while its last command waits: at once");
    late(s_late_token, "failed");
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 2, "a refusal that comes then still counts: the TV is still on, the next plan powers it off");
    from("A");
    orch_power_device("tv", 0, 0, &info, NULL);
    check(go("B") == 1, "the TV off, then a switch to B, which uses it as A does");
    run_out();
    check_sends("send tv/PowerOff | send amp/Mute | send tv/Hdmi2 | send tv/PowerOn | send box/Home | send box/Select | "
                "send amp/PowerToggle | send tv/Hdmi2",
                "B powers it on");
    from("-1");
    orch_power_device("amp", 1, 0, &info, NULL);
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    go("C");
    run_to("send lamp/PowerToggle");
    late(s_late_token, "failed");
    go("A");
    run_out();
    check(count("send amp/PowerToggle") == 2, "a job's toggle refused after C took it over: the amp is off, A powers it on");
    from("A");
    orch_power_device("amp", 0, 0, &info, NULL);
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    go("C");
    run_to("send amp/PowerToggle"); /* C powers it on again */
    run_ms(5);
    late(s_late_token, "failed");
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 2, "a refused toggle of a device only A said was on, and one after it: the amp is off");
    from("-1");
    orch_power_device("amp", 1, 0, &info, NULL);
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    run_out();
    go("A");
    late(s_late_token, "failed");
    run_out();
    check(count("send amp/PowerToggle") == 2, "a job that has ended does not count, nor does its refusal: A powers the amp on");
    for (int k = 0; k < 2; k++) { /* the box has no power command: Home wakes it, Sleep ends its sequence */
        from("-1");
        orch_power_device("box", 1, 0, &info, NULL);
        if (!k) s_fail_cmd = "box/Home";
        s_late = k;
        run_to("send box/Home");
        s_late = 0;
        s_fail_cmd = "";
        if (k) late(s_late_token, "failed");
        go("B");
        run_out();
        check(count("send box/Home") == 2, k ? "also one refused later" : "the key that wakes the box is not sent: B sends it");
    }
}

static void t_rest(void) {
    printf("[-] 10. a plan that cannot be built, a dry run\n");
    from("-1");
    go("A");
    run_to("send tv/PowerOn");
    s_no_inventory = 1;
    check(go("C") == -1, "a plan that cannot be built: an error");
    s_no_inventory = 0;
    check(orch_is_busy() && strcmp(g_target_act, "A") == 0 && !g_queued_act[0], "the start goes on");
    run_out();
    check(in("A") && count("send tv/Hdmi1") == 1, "and ends in A");
    check(g_warm_n == 0, "nothing left to send: the activity says what is on");
    from("A");
    go("B");
    run_to("send box/Select");
    run_ms(500);
    static char js[16384];
    check(orch_switch_activity("C", 1, js, sizeof(js)) == 0, "a dry run while the tail waits");
    check(strstr(js, "Power off tv") && !strstr(js, "Power on amp") && strstr(js, "Power on lamp"),
          "it lists what the switch would send: the amp is still on");
    check(orch_switch_activity("B", 1, js, sizeof(js)) == 0 && strstr(js, "\"steps\":[]"), "for the running activity: nothing");
    run_out();
    check(count("send amp/PowerToggle") == 1, "and touches nothing: the tail goes out");
    from("-1");
    go("A");
    run_to("send tv/PowerOn");
    orch_cancel();
    orch_tick();
    orch_device_power_info_t info;
    orch_power_device("amp", 1, 0, &info, NULL);
    check(orch_switch_activity("-1", 1, js, sizeof(js)) == 0 && strstr(js, "Power off tv") && !strstr(js, "Power off amp"),
          "while a job sends its commands: without the job, but with what a cancelled start left on");
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 2 && count("send tv/PowerOff") == 1, "the job itself still counts");
}

static void t_during_stop(void) {
    printf("[-] 11. a request during a power off\n");
    from("C");
    go("-1");
    run_to("send amp/PowerToggle");
    check(orch_get_state() == ORCH_STATE_STOPPING, "stopping");
    check(go("A") == 0 && orch_get_state() == ORCH_STATE_STARTING, "a start: takes over at once");
    run_out();
    check_sends("send amp/PowerToggle | send lamp/PowerToggle | send tv/PowerOn | send amp/PowerToggle | send tv/Hdmi1",
                "the amp, off already, comes on again; the lamp, still on and not in A, goes off");
    check(in("A") && count("state idle*") == 0, "in A, never idle in between");
    from("C");
    go("-1");
    run_to("send amp/PowerToggle");
    check(go("C") == 0, "a start of the activity being left");
    run_out();
    check_sends("send amp/PowerToggle | send amp/PowerToggle | send amp/Tuner", "the amp comes on again, the lamp was never off");
    check(in("C"), "in C");
    from("C");
    go("-1");
    run_to("send amp/PowerToggle");
    check(go("-1") == 0, "another power off: the one that runs goes on");
    run_out();
    check_sends("send amp/PowerToggle | send lamp/PowerToggle", "each device goes off once");
    check(in("-1") && count("state stopping*") == 1, "one power off");
}

/* the first record that starts with text, from record i on; -1 none */
static int first(const char *text, int i) {
    for (; i < s_nrec; i++)
        if (strncmp(s_rec[i].text, text, strlen(text)) == 0) return i;
    return -1;
}

static void t_files(void) {
    printf("[-] 12. the state files\n");
    from("-1");
    go("A");
    run_to("send tv/PowerOn");
    go("C");
    for (int i = 0, n = 0; n < 2; n++, i++) {
        int st = first("file /tmp/activity_state starting", i), to = first("file /tmp/activity_target ", i),
            cn = first("file /tmp/activity_switches ", i);
        check(st >= 0 && to > st && cn > to, n ? "the takeover: state, target, then the count" : "a start: state, target, then the count");
        check(first(n ? "file /tmp/activity_target C" : "file /tmp/activity_target A", i) == to, "the target is the new activity");
        i = cn;
    }
    run_to("state running C*");
    int ev = first("state running C", 0), cur = first("file /tmp/current_activity C", 0), run = first("file /tmp/activity_state running", 0);
    if (cur < 0) cur = first("file " PRIMARY_CURRENT_ACT_FILE " C", 0);
    check(ev > 0 && cur >= 0 && cur < ev && run >= 0 && run < ev, "the Switched step: its files before its activity_state event");
    check(access("/tmp/activity_target", F_OK) != 0, "and the target is gone");
}

static void t_context(void) {
    printf("[-] 13. the activity and the step number of each command\n");
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    go("C");
    run_out();
    check(strcmp(s_ctx, "tv/PowerOn=A#1 amp/PowerToggle=A#2 tv/PowerOff=C#1 lamp/PowerToggle=C#2 amp/Tuner=C#4") == 0,
          "each names the transition's target and its own frame");
    printf("      %s\n", s_ctx);
    from("-1");
    go("H");
    run_out();
    check(strcmp(s_ctx, "tv/Hdmi1=H#1 press tv/Hdmi2=H#2 release tv/Hdmi2=H#2 spk/Volume=H#3") == 0, "a held key's release: as its press");
    printf("      %s\n", s_ctx);
    from("-1");
    go("H");
    run_to("press tv/Hdmi2");
    check(go("C") == 0, "a switch while the key is held: at once");
    run_out();
    check(strncmp(s_ctx, "tv/Hdmi1=H#1 press tv/Hdmi2=H#2 release tv/Hdmi2=H#2 ", 53) == 0 && strstr(s_ctx, "=C#"),
          "the key is released first, still as H's step 2");
    printf("      %s\n", s_ctx);
}

static void cancel_after(const char *from_act, const char *to, const char *text) {
    from(from_act);
    go(to);
    run_to(text);
    run_ms(5);
    orch_cancel();
    orch_tick();
    check(!busy_or_sending() && next_move_ms(s_now_ms) == 0, "cancelled: nothing runs");
    s_now_ms += 20000;
}

static void t_cancel(void) {
    printf("[-] 14. a cancel\n");
    orch_device_power_info_t info;
    cancel_after("-1", "A", "send amp/PowerToggle");
    check(in("-1") && orch_get_state() == ORCH_STATE_IDLE, "in PowerOff");
    check(go("A") == 0, "the same start again");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/Hdmi1", "no power command twice");
    check(in("A") && g_warm_n == 0, "in A, and from here on A says what is on");
    cancel_after("-1", "A", "send amp/PowerToggle");
    check(go("-1") == 0 && orch_is_busy(), "a power off, although the Hub counts as off");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/PowerOff | send amp/PowerToggle", "what is on goes off");
    rec_clear();
    go("-1");
    run_out();
    check_sends("", "once");
    cancel_after("-1", "A", "send tv/PowerOn");
    go("C");
    run_out();
    check_sends("send tv/PowerOn | send tv/PowerOff | send amp/PowerToggle | send lamp/PowerToggle | send amp/Tuner",
                "another activity: the TV goes off, the amp was not on yet");
    cancel_after("A", "C", "send lamp/PowerToggle");
    check(in("A") && go("A") == 0, "a cancelled switch, then back to A");
    run_out();
    check_sends("send amp/Mute | send tv/Hdmi2 | send lamp/PowerToggle | send lamp/PowerToggle | send tv/Hdmi1",
                "the lamp goes off, A's devices were on all the time");
    cancel_after("C", "-1", "send amp/PowerToggle");
    check(in("-1"), "a cancelled power off ends in PowerOff");
    go("-1");
    run_out();
    check_sends("send amp/PowerToggle | send lamp/PowerToggle", "asked again: only the lamp is still on");
    cancel_after("A", "-1", "send tv/Hdmi2");
    check(g_stop_done == 0, "A's stop sequence is over: the Hub is in PowerOff");
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 1 && count("send amp/PowerToggle") == 1, "a power off cancelled before its power steps, again");
    cancel_after("A", "-1", "state idle -1 busy=0 sending=1 queued=null");
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 1 && count("send amp/PowerToggle") == 1, "and one whose tail was still to come");
    cancel_after("A", "B", "state running B busy=0 sending=1 queued=null");
    check(in("B") && go("B") == 0 && !orch_is_sending(), "the tail of a switch: B runs, asking for it does nothing");
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 1, "A's amp, which that tail left on, goes off with the next power off");
    cancel_after("B", "C", "send box/Sleep");
    go("A");
    run_out();
    check(count("send box/close") == 1, "a link still to be closed is closed by the next start");

    from("-1");
    go("A");
    s_late = 1;
    run_to("send tv/PowerOn");
    s_late = 0;
    orch_cancel();
    late(s_late_token, "failed");
    check(at_boundary() && !busy_or_sending(), "a refusal after the cancel");
    go("A");
    run_out();
    check(count("send tv/PowerOn") == 2, "it counts: the TV is not on");

    from("A");
    orch_toggle_t tg[4];
    size_t n = 0;
    orch_repair_activity("A", 0, tg, 4, &n, NULL, 0, NULL, NULL, 0);
    run_to("send tv/PowerOn");
    orch_cancel();
    check(in("A") && go("A") == 0 && !orch_is_busy(), "a cancelled Help: A runs, asking for it does nothing");
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 1 && count("send amp/PowerToggle") == 1, "a power off after it: both go off");

    cancel_after("A", "C", "send lamp/PowerToggle");
    orch_repair_activity("A", 0, tg, 4, &n, NULL, 0, NULL, NULL, 0);
    run_to("send tv/PowerOn");
    check(go("A") == 0, "A again while Help runs in it after a cancelled switch");
    run_out();
    check(count("send lamp/PowerToggle") == 2 && in("A"), "C's lamp goes off");

    from("-1");
    orch_power_device("amp", 1, 0, &info, NULL);
    orch_cancel();
    check(g_warm_n == 0 && !g_left_act[0], "a job cancelled before its command: nothing to remember");
    cancel_after("-1", "A", "send tv/PowerOn");
    orch_power_device("amp", 1, 0, &info, NULL);
    orch_cancel(); /* before its command */
    go("A");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/Hdmi1", "a job cancelled before its command changed nothing");
    cancel_after("-1", "A", "send tv/PowerOn");
    orch_power_device("amp", 1, 0, &info, NULL);
    run_out();
    go("A");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/Hdmi1", "a job after a cancelled start: both are known to be on");
}

/* A device-power job whose power command goes out, then a cancel: cut 0: right after it, 1: while
 * it goes out, 2: during the warm-up */
static void job_cancelled(const char *in_act, const char *dev, int on, const char *cmd, int cut) {
    orch_device_power_info_t info;
    char text[80];
    snprintf(text, sizeof(text), "send %s", cmd);
    from(in_act);
    orch_power_device(dev, on, 0, &info, NULL);
    if (cut == 1) s_cancel_in = cmd;
    run_to(text);
    if (cut == 2) run_ms(500);
    if (cut != 1) orch_cancel();
    orch_tick();
    check(!busy_or_sending() && in(in_act), "cancelled: nothing runs, the activity is the same");
    s_now_ms += 20000;
}

static void t_cancel_job(void) {
    printf("[-] 14b. a cancelled device-power job\n");
    orch_device_power_info_t info;
    static const char *const when[] = {"right after its toggle", "while its toggle goes out", "during its warm-up"};
    for (int cut = 0; cut < 3; cut++) {
        printf("      %s\n", when[cut]);
        job_cancelled("-1", "amp", 1, "amp/PowerToggle", cut);
        go("C");
        run_out();
        check_sends("send amp/PowerToggle | send lamp/PowerToggle | send amp/Tuner", "on: C does not send the toggle again");
        check(in("C") && g_warm_n == 0, "in C, and from here on C says what is on");
        if (cut == 2) continue; /* a power off has no warm-up */
        job_cancelled("A", "amp", 0, "amp/PowerToggle", cut);
        go("C");
        run_out();
        check(count("send amp/PowerToggle") == 2, "off: C, which uses it as A did, powers it on");
        job_cancelled("A", "amp", 0, "amp/PowerToggle", cut);
        go("-1");
        run_out();
        check(count("send amp/PowerToggle") == 1 && count("send tv/PowerOff") == 1, "off: a power off does not switch it on");
    }
    job_cancelled("A", "amp", 0, "amp/PowerToggle", 0);
    check(go("A") == 0 && !orch_is_busy(), "the activity it was cancelled in, again: nothing to do");
    job_cancelled("-1", "amp", 1, "amp/PowerToggle", 0);
    rec_clear();
    go("-1");
    run_out();
    check_sends("", "a power off in PowerOff: nothing to do");

    from("-1");
    orch_power_device("amp", 1, 0, &info, NULL);
    s_cancel_in = "amp/PowerToggle";
    s_fail_cmd = "amp/PowerToggle";
    run_to("send amp/PowerToggle");
    s_fail_cmd = "";
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 2, "a toggle that fails while the cancel comes does not count");
    from("-1");
    orch_power_device("amp", 1, 0, &info, NULL);
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    orch_cancel();
    late(s_late_token, "failed");
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 2, "nor does one that is refused after the cancel");

    from("-1");
    orch_power_device("lamp", 1, 0, &info, NULL);
    run_out();
    go("C");
    run_out();
    check(count("send lamp/PowerToggle") == 2, "a job that ended by itself: the lists of the activity decide, as before");

    from("-1");
    orch_power_device("amp", 1, 0, &info, NULL);
    run_to("send amp/PowerToggle");
    run_ms(200);
    check(orch_power_device("lamp", 1, 0, &info, NULL) == 0, "a second job takes over the warm-up of the first");
    orch_cancel(); /* before the lamp's command */
    go("C");
    run_out();
    check_sends("send amp/PowerToggle | send lamp/PowerToggle | send amp/Tuner", "cancelled: the amp counts, the lamp does not");

    cancel_after("-1", "A", "send tv/PowerOn");
    orch_power_device("amp", 1, 0, &info, NULL);
    run_to("send amp/PowerToggle");
    orch_cancel();
    check(go("-1") == 0 && orch_is_busy(), "after a cancelled start: a power off still has something to do");
    run_out();
    check(count("send tv/PowerOff") == 1, "the TV that start switched on goes off");

    from("-1");
    orch_power_device("amp", 1, 0, &info, NULL);
    s_cancel_in = "amp/PowerToggle";
    run_to("send amp/PowerToggle");
    go("C");
    run_out();
    check(at("send amp/Tuner") - at("send amp/PowerToggle") >= 1500, "C at once: it waits for the rest of the amp's warm-up");

    from("-1"); /* an input before the toggle does not switch the device */
    orch_power_device("amp", 1, 0, &info, NULL);
    orch_step_t two[2] = {g_queue[0], g_queue[0]};
    snprintf(two[0].command_name, sizeof(two[0].command_name), "Mute");
    two[0].power_cmd = 0;
    two[0].power_dev[0] = '\0';
    memmove(&g_queue[2], &g_queue[1], (g_queue_len - 1) * sizeof(g_queue[0]));
    memcpy(g_queue, two, sizeof(two));
    AT_SET(g_queue_len, g_queue_len + 1);
    g_job_cmd_end++;
    run_to("send amp/Mute");
    orch_cancel();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1, "cut between another command and its toggle: the amp is still off");
}

static void t_late(void) {
    printf("[-] 15. a refusal that comes later\n");
    orch_toggle_t tg[4];
    size_t n = 0;
    for (int abort = 0; abort < 2; abort++) {
        from("A");
        orch_repair_activity("A", 0, tg, 4, &n, NULL, 0, NULL, NULL, 0);
        if (abort) {
            queued("PowerOn")->complete = STEP_COMPLETE_ACKED;
            queued("PowerOn")->on_fail = STEP_ON_FAIL_ABORT;
        }
        s_late = 1;
        run_to("send tv/PowerOn");
        s_late = 0;
        run_ms(5);
        late(s_late_token, "failed");
        check(orch_is_busy() == !abort, abort ? "Help ends when its power on is refused" : "Help goes on after a refused power on");
        if (abort) s_now_ms += 3600000;
        go("-1");
        run_out();
        check(count("send tv/PowerOff") == 1, "a power off then: the TV, on under A, goes off");
    }
    for (int k = 0; k < 2; k++) { /* 0 the discrete power on of tv, 1 the toggle of amp */
        const char *to = k ? "C" : "A", *on = k ? "send amp/PowerToggle" : "send tv/PowerOn", *off = k ? on : "send tv/PowerOff";
        from("-1");
        go(to);
        s_late = 1;
        run_to(on);
        s_late = 0;
        unsigned first = s_late_token;
        run_ms(5);
        go("-1");
        run_to(off);
        run_ms(5);
        go(to);
        run_to(on);
        run_ms(5);
        late(first, "failed");
        rec_clear();
        go("-1");
        run_out();
        /* tv: off, off, on. amp: nothing, toggled on, toggled off */
        check(count(off) == !k, k ? "the first of three toggles did nothing: the amp is off, no fourth one"
                                  : "an old power on fails after a newer one: the TV is on, and goes off");
    }
    from("-1");
    go("C");
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    run_ms(5);
    go("-1");
    run_to("send amp/PowerToggle");
    run_ms(5);
    late(s_late_token, "failed");
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 2, "the first of two toggles did nothing: the amp is on, no third one");
    from("B");
    go("C");
    s_late = 1;
    run_to("send tv/PowerOff");
    s_late = 0;
    run_ms(5);
    late(s_late_token, "failed");
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 2, "a refused power off: the next plan sends it again");
    from("-1");
    go("A");
    s_late = 1;
    run_to("send tv/PowerOn");
    s_late = 0;
    s_state.id = "tv";
    s_state.on = 0;
    s_state.read_ms = s_now_ms + 1;
    run_ms(5);
    go("C"); /* the state says that the TV is off */
    s_state.id = NULL;
    late(s_late_token, "failed");
    go("A");
    run_out();
    check(count("send tv/PowerOn") == 2 && in("A"), "a state newer than the command: its failure changes nothing more");
    from("-1");
    go("C");
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    s_state.id = "amp";
    s_state.on = 0;
    s_state.read_ms = s_now_ms + 1;
    run_ms(5);
    go("A"); /* it will send the toggle again, after the TV's power on */
    s_state.id = NULL;
    run_to("send tv/PowerOn");
    late(s_late_token, "failed");
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 1, "nor for a toggle: the amp is off");
    from("-1");
    go("C");
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    run_ms(5);
    late(s_late_token, "skipped");
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 1, "a command left out for its host did not switch anything either");
    for (int cancel = 0; cancel < 2; cancel++) {
        from("A");
        state("amp", 0);
        orch_repair_activity("A", 0, tg, 4, &n, NULL, 0, NULL, NULL, 0);
        s_late = 1;
        run_to("send amp/PowerToggle"); /* the state asks for it */
        s_late = 0;
        run_ms(5);
        s_state.id = NULL;
        if (cancel) orch_cancel();
        late(s_late_token, "failed");
        go("-1");
        run_out();
        check(count("send amp/PowerToggle") == 1, cancel ? "also after Help was cancelled"
                                                         : "a toggle Help sent, because the state says off, is refused: the amp is off");
    }
    orch_device_power_info_t info;
    for (int k = 0; k < 2; k++) { /* the user powers the amp on after a cancelled start: it was off */
        from("-1");
        go("A");
        s_late = 1;
        run_to("send amp/PowerToggle");
        unsigned start = s_late_token;
        orch_cancel();
        orch_tick();
        orch_power_device("amp", 1, 0, &info, NULL);
        run_out();
        s_late = 0;
        late(k ? s_late_token : start, "failed");
        go("-1");
        run_out();
        check(count("send amp/PowerToggle") == 3 - k, k ? "a refusal of the job's own toggle once the job is over: the amp is off"
                                                         : "an old refusal after a newer device-power job: the job's word counts, the amp goes off");
    }
}

static void t_tail_abort(void) {
    printf("[-] 16. abort on a tail step\n");
    from("A");
    go("H");
    run_to("state running H*");
    queued("PowerOff")->on_fail = STEP_ON_FAIL_ABORT;
    s_fail_cmd = "tv/PowerOff";
    run_out();
    s_fail_cmd = "";
    check(count("send amp/PowerToggle") == 1, "the amp behind the refused power off of the TV still goes off");
    from("-1");
    go("B");
    run_to("state running B*");
    orch_bg_step_t extra[3];
    memset(extra, 0, sizeof(extra));
    for (int i = 0; i < 3; i++) {
        extra[i].step = *queued("Hdmi2");
        extra[i].anchor_step = 4;
        extra[i].target_time_ms = s_now_ms + 100 + (uint64_t)i * 100;
    }
    extra[0].step.on_fail = STEP_ON_FAIL_ABORT;
    snprintf(extra[1].step.command_name, sizeof(extra[1].step.command_name), "Menu");
    extra[1].step.macro_group = 9; /* a macro that powers the TV off: Menu, then Off */
    extra[2].step.macro_group = 9;
    snprintf(extra[2].step.command_name, sizeof(extra[2].step.command_name), "Off");
    snprintf(extra[2].step.power_dev, sizeof(extra[2].step.power_dev), "tv");
    extra[2].step.power_dir = ORCH_DIR_OFF;
    orch_enqueue_bg_steps(extra, 3, 1);
    s_fail_cmd = "tv/Hdmi2";
    rec_clear();
    run_out();
    s_fail_cmd = "";
    check_sends("send tv/Hdmi2 | send tv/Menu | send tv/Off", "a macro with a power step goes out whole");
}

static void t_left_out(void) {
    printf("[-] 17. a toggle that is one too many\n");
    from("-1");
    go("A");
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    run_out();
    go("B"); /* its stop tail toggles the amp after 5 s */
    run_to("send box/Home");
    late(s_late_token, "failed");
    run_out();
    check(count("send amp/PowerToggle") == 1, "the amp's power on is refused while its power off waits in the tail: left out");
    check(in("B") && g_failed_steps == 0, "that is no failure");
    from("-1");
    go("C");
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    unsigned first = s_late_token;
    run_to("send lamp/PowerToggle");
    run_ms(5);
    go("H");
    long t = (long)(s_now_ms - s_t0);
    orch_step_result(first, "failed", "timed out");
    run_out();
    check(count("send amp/PowerToggle") == 1 && count("send lamp/PowerToggle") == 2, "the same on the main track; the lamp goes off");
    long off = -1;
    for (int i = 0; i < s_nrec; i++)
        if (strcmp(s_rec[i].text, "send lamp/PowerToggle") == 0) off = (long)(s_rec[i].ms - s_t0);
    check(off - t == 100, "after the gap of the step that was left out");
    from("-1");
    go("C");
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    run_out();
    go("T"); /* the amp goes off, and T's own sequence toggles it again */
    late(s_late_token, "failed");
    run_out();
    check(count("send amp/PowerToggle") == 2, "a plan that switches a device off and on: only the first toggle is left out");
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    run_ms(5);
    go("C");
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 2, "without a refusal every toggle goes out");
    from("-1");
    go("D");
    run_out();
    check(count("send lamp/PowerToggle") == 2, "also two in a row to one device");
}

static void t_help_answer(void) {
    printf("[-] 18. the answer to a Help question\n");
    orch_toggle_t tg[4];
    size_t n = 0;
    ha_send_ctx_t ctx;
    /* C's amp went off for M, then a cancel; Help in C asks about it. The answer: 0 it is on (by hand),
     * 1 no, 2 no and the toggle cannot be sent, 3 no and it is refused at once, 4 later */
    static const char *const what[] = {"yes: it is on, Power Off switches it off", "no: the answer's toggle switched it on, Power Off off",
                                       "a toggle that cannot be sent: it stays off", "one refused while it is sent: too",
                                       "one refused later: too"};
    static const int toggles[] = {2, 3, 2, 2, 2};
    for (int k = 0; k < 5; k++) {
        cancel_after("C", "M", "send amp/PowerToggle");
        n = 0;
        orch_repair_activity("C", 0, tg, 4, &n, NULL, 0, NULL, NULL, 0);
        check(n == 2, "Help asks about the amp and the lamp");
        run_out();
        ha_ctx_init(&ctx, HA_ORIGIN_REPAIR);
        ha_send_ctx_t *prev = ha_ctx_push(&ctx);
        if (k == 2) s_fail_cmd = "amp/PowerToggle";
        if (k == 3) s_during = "failed";
        s_late = k == 4;
        int rc = orch_help_answer("amp", "PowerToggle", k == 0);
        s_late = 0;
        s_fail_cmd = "";
        ha_ctx_pop(prev);
        check((rc != 0) == (k == 2), "the result of the send");
        check(next_move_ms(s_now_ms) == 0, "the machine has nothing to do");
        if (k == 4) late(s_late_token, "failed");
        go("-1");
        run_out();
        check(count("send amp/PowerToggle") == toggles[k], what[k]);
    }
    for (int no = 0; no < 2; no++) {
        cancel_after("C", "M", "send amp/PowerToggle");
        go("A"); /* first the lamp off and the TV on, then the amp's toggle */
        run_to("send tv/PowerOn");
        ha_ctx_init(&ctx, HA_ORIGIN_REPAIR);
        ha_send_ctx_t *prev = ha_ctx_push(&ctx);
        orch_help_answer("amp", "PowerToggle", !no);
        ha_ctx_pop(prev);
        run_out();
        check(count("send amp/PowerToggle") == 1 + no && in("A"), no ? "nor after a no, whose own toggle went out"
                                                                      : "an answer while a switch runs: its toggle of the amp is left out");
    }
    from("C");
    go("M");
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    orch_cancel();
    orch_tick();
    orch_help_answer("amp", "PowerToggle", 1);
    late(s_late_token, "failed");
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 2, "a refusal of what was sent before the answer changes nothing");
    from("A");
    ha_ctx_init(&ctx, HA_ORIGIN_REPAIR);
    ha_send_ctx_t *prev = ha_ctx_push(&ctx);
    s_late = 1;
    orch_help_answer("amp", "PowerToggle", 0);
    s_late = 0;
    ha_ctx_pop(prev);
    check(g_warm_n == 0 && !busy_or_sending(), "an answer at rest: the activity still says what is on");
    go("C");
    late(s_late_token, "failed");
    check(!g_failed_steps, "its refusal is no failed step of the switch that runs");
}

/* when text was recorded for the nth time (from 0), -1: it was not */
static long nth(const char *text, int n) {
    for (int i = 0; i < s_nrec; i++)
        if (strcmp(s_rec[i].text, text) == 0 && n-- == 0) return (long)(s_rec[i].ms - s_t0);
    return -1;
}
/* A starts from PowerOff: the TV on at 0 (up at 3100), the amp at 100 (up at 1700); then to, ms later */
static void a_then(int ms, const char *to) {
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    run_ms(ms);
    go(to);
}
static int near(long t, long want) { return t >= want && t <= want + 5; }

static void t_warmup_off(void) {
    printf("[-] 19. a power off during a warm-up\n");
    const char *off = "send tv/PowerOff", *amp = "send amp/PowerToggle";
    s_unconfirmed = 1;
    a_then(500, "-1");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/PowerOff | send amp/PowerToggle | send tv/PowerOff",
                "the TV goes off at once and again, the amp's toggle goes out once");
    long on = at("send tv/PowerOn");
    check(near(nth(off, 0) - on, 600), "the first one without a wait");
    check(near(nth(off, 1) - on, 3100), "the second one when the TV is up");
    check(near(nth(amp, 1) - on, 1700), "the toggle when the amp is up");
    check(in("-1") && nth("state idle -1*", 0) <= nth(off, 0) + 200 && g_warm_n == 0, "the Hub is in PowerOff long before");
    a_then(3500, "-1");
    run_out();
    check(count(off) == 1 && count(amp) == 2, "after the warm-ups: one each");
    s_unconfirmed = 0;
    a_then(500, "-1");
    run_out();
    check(count(off) == 1 && near(nth(amp, 1) - nth(off, 0), 100), "confirmed commands: at once, and once");
    s_unconfirmed = 1;
    /* a next request before the second one */
    a_then(500, "-1");
    run_to(off);
    run_ms(200);
    go("A");
    run_out();
    check(count(off) == 1 && count("send tv/PowerOn") == 2 && count(amp) == 1 && in("A"),
          "back to A: the TV on again and no late power off, the amp was never off");
    a_then(500, "-1");
    run_to(off);
    on = at("send tv/PowerOn");
    run_ms(200);
    go("C");
    run_out();
    check(count(off) == 2 && nth(off, 1) - on >= 3100 && count(amp) == 1 && in("C"),
          "to C: the TV's second one still goes out, the amp stays on");
    a_then(500, "-1");
    run_to(off);
    run_ms(200);
    go("C");
    run_ms(50);
    go("A");
    run_out();
    check(count("send tv/PowerOn") == 2 && count(off) == 1 && in("A"), "to C and back to A: the TV counts as off and is powered on");
    a_then(500, "H");
    run_to(off);
    run_ms(200);
    go("-1");
    run_out();
    check(count(off) == 2 && near(nth(off, 1) - at("send tv/PowerOn"), 3100) && near(nth(amp, 1) - at("send tv/PowerOn"), 1700),
          "a second power off: both keep their times");
    a_then(500, "-1");
    run_to(off);
    run_ms(200);
    orch_cancel();
    orch_tick();
    run_ms(500);
    check(count(off) == 1 && !orch_is_sending(), "a cancel: nothing more goes out");
    go("-1");
    run_out();
    check(count(off) == 2 && near(nth(off, 1) - at("send tv/PowerOn"), 3100) && count(amp) == 2, "but the next power off sends it");
    a_then(500, "-1");
    run_to(off);
    run_ms(200);
    state("tv", 1);
    go("C");
    run_out();
    check(count(off) == 3 && near(nth(off, 2) - at("send tv/PowerOn"), 3100), "its state says still on: at once, and at the end");
    a_then(500, "-1");
    run_to(off);
    run_ms(200);
    orch_cancel();
    orch_tick();
    run_ms(4000);
    go("C");
    run_out();
    check(count(off) == 2 && in("C"), "a cancel, and a switch after the warm-up: it is still owed");
    go("-1");
    run_out();
    check(count(off) == 2, "and sent only once");
    /* the other devices */
    a_then(500, "T");
    run_out();
    check(near(nth(amp, 1) - at(amp), 500) && count(amp) == 3, "a device T's own sequence switches: off at once, then on by that sequence");
    from("-1");
    go("P");
    run_to("send old/Wake");
    run_ms(300);
    go("-1");
    run_out();
    check_sends("send proj/PowerOn | send old/Wake | send proj/PowerOff | send proj/Lid | send proj/PowerOff | send old/Menu | send old/Ok",
                "of a sequence, the discrete power off again; one without it waits as a whole");
    check(near(nth("send proj/PowerOff", 1) - at("send proj/PowerOn"), 2100) && near(at("send old/Menu") - at("send old/Wake"), 2100) &&
              near(at("send old/Ok") - at("send old/Menu"), 900), "with its gaps");
    from("-1");
    go("K");
    run_to("send dong/PowerToggle");
    run_ms(300);
    go("-1");
    run_out();
    check_sends("send cast/PowerOn | send dong/PowerToggle | send cast/PowerOff | send cast/close | send dong/PowerToggle | send dong/close",
                "Bluetooth hosts: at once and once, then the link is closed");
    from("-1");
    go("P");
    run_to("send old/Wake");
    run_ms(300);
    go("-1");
    run_to("send proj/Lid");
    go("P");
    run_out();
    check(count("send proj/PowerOff") == 1 && count("send proj/PowerOn") == 2 && count("send old/Menu") == 0, "back to P, which has no steps: no late power off");
    a_then(500, "H");
    run_out();
    check(count(off) == 1, "a device H's start sequence uses: once");
    a_then(500, "-1");
    run_to(off);
    run_ms(200);
    go("C");
    run_ms(50);
    state("tv", 0);
    go("-1");
    run_out();
    check(count(off) == 2 && near(nth(off, 1) - at("send tv/PowerOn"), 3100), "a state that says off while it starts: it still goes out at the end");
    orch_device_power_info_t info;
    from("Q");
    orch_power_device("tv", 0, 0, &info, NULL);
    run_out();
    orch_power_device("tv", 1, 0, &info, NULL);
    run_to("send tv/PowerOn");
    run_ms(300);
    rec_clear();
    go("-1");
    run_out();
    check(count(off) == 2 && nth(off, 1) - nth(off, 0) >= 2500, "a power off in the stop sequence's tail counts too");
    from("-1");
    orch_power_device("amp", 1, 0, &info, NULL);
    run_to(amp);
    run_ms(100);
    go("C");
    run_ms(200);
    go("-1");
    run_out();
    check(count(amp) == 2 && near(nth(amp, 1) - nth(amp, 0), 1600), "a device that a device-power job switched on");
    s_unconfirmed = 0;
}

int main(void) {
    sandbox_make();
    s_acts = cJSON_Parse("{\"activities\":[{\"id\":\"A\"},{\"id\":\"B\"},{\"id\":\"C\"},{\"id\":\"S\"},{\"id\":\"M\"},{\"id\":\"H\"},{\"id\":\"T\"},{\"id\":\"D\"},{\"id\":\"P\"},{\"id\":\"K\"},{\"id\":\"Q\"}]}");
    s_inputs = cJSON_Parse("[{\"name\":\"One\"},{\"name\":\"Two\"},{\"name\":\"Three\"}]");
    s_profile = cJSON_Parse("{\"mode\":\"current\",\"open\":\"Source\",\"next\":\"Down\",\"confirm\":\"Ok\"}");
    t_stop_during_start();
    t_switch_during_start();
    t_leaving();
    t_chain();
    t_tail();
    t_link();
    t_walk();
    t_state();
    t_job();
    t_rest();
    t_during_stop();
    t_files();
    t_context();
    t_cancel();
    t_cancel_job();
    t_late();
    t_tail_abort();
    t_left_out();
    t_help_answer();
    t_warmup_off();
    orch_cancel();
    check(sandbox_remove(), "every file the orchestrator wrote was in the test's own folder, under a known name");
    cJSON_Delete(s_acts);
    cJSON_Delete(s_inputs);
    cJSON_Delete(s_profile);
    if (g_fails) {
        printf("[!] %d check(s) failed\n", g_fails);
        return 1;
    }
    printf("[+] Transitions that take over: all checks passed\n");
    return 0;
}
