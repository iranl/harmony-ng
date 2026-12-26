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
 *     twice, a power off reaches what is on; so does one of a device-power job, and such a job that ends
 *     by itself: until the next switch its toggle is not sent again, a discrete command is; a second
 *     toggle for a device that is that way already turns it round, and so it counts
 * 15. a power command whose refusal comes later: the device is as it was before it, whatever was
 *     sent since
 * 16. abort on a tail step: the power steps behind it still go out
 * 17. what the Hub finds out after it has built a plan: a toggle of it that is one too many is left
 *     out, on both tracks, and the steps behind it keep their times
 * 18. the answer to a Help question: the device is on from then on, unless its toggle is refused
 * 19. the device state in every plan (5.3): what it leaves out, a device that is off though the
 *     activity uses it, an old value after a command, an input menu, the dry run, Help
 * 20. what goes with a step that the device state leaves out: the Delay steps, the warm-up, a macro, on
 *     both tracks; a device that was switched on just now; commands that fail; a macro sent again
 * 21. random sequences, states, keys and takeovers: no command reaches a device earlier after its last
 *     power on than the plan has it, and none later than without the device state
 * 22. a toggle device without a state source: what the Hub thinks a toggle did is not a state
 * 23. a power off during a device's warm-up, over infrared (nothing confirms it): a discrete one at
 *     once and again at the end of the warm-up, any other one only then; a next request plans both anew
 * 24. a discrete power on and an input command are sent whatever the state says, only the warm-up goes; a
 *     state that was late: the input command again. Built with ORCH_SKIP_DISCRETE=1 too, without this one
 */
#include <time.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

/* the simulated clock moves only in run_*() below */
#include "orch_sandbox.h"
/* every state file as it is written, in the record with the sends and the events */
#undef atomic_file_write_str
static int rec_file(const char *path, const char *text);
#define atomic_file_write_str rec_file
#include "../payload/source/orchestrator.c"
#include "../payload/source/orchestrator_queue.c"
#define ORCH_STUBS_BUILDER 0
#define ORCH_STUB_IFS 0 /* no activity here has an If step (test_orch_if.c) */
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
static void random_sent(const char *device, const char *command);
int stub_send(const char *device, const char *command, int action) {
    random_sent(device, command);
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
 * power off, old's only keys of its menu; cast (discrete) and dong (a toggle) are Bluetooth hosts.
 * scan: both sequences ask for its state first, then switch it with a discrete command. flip: a toggle
 * with a name of its own, and in its sequences the power of a device that is not here. */
static struct ir_command c_tv[] = {{.name = "PowerOn"}, {.name = "PowerOff"}, {.name = "Hdmi1"}, {.name = "Hdmi2"},
                                   {.name = "Source"}, {.name = "Down"}, {.name = "Ok"}};
static void tv_power_is(const char *name) { snprintf(c_tv[0].name, sizeof(c_tv[0].name), "%s", name); }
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
/* wake: a key wakes it, warm-up 2 s. dumb: only a warm-up, of 2 s */
static struct ir_command c_wake[] = {{.name = "Home"}, {.name = "PowerOff"}};
static struct activity_step s_wake_on[] = {{.type = "Command", .device_id = "wake", .command = "Home", .delay_ms = 400},
                                           {.type = "Command", .device_id = "wake", .command = "Home", .delay_ms = 400}};
static struct ir_command c_scan[] = {{.name = "CheckPower", .cls = "action"}, {.name = "PowerOn", .cls = "power_on"},
                                     {.name = "PowerOff", .cls = "power_off"}, {.name = "Hdmi1", .cls = "action"}};
static struct activity_step s_scan_on[] = {{.type = "Command", .device_id = "scan", .command = "CheckPower", .delay_ms = 100},
                                           {.type = "Command", .device_id = "scan", .command = "PowerOn", .delay_ms = 100}};
static struct activity_step s_scan_off[] = {{.type = "Command", .device_id = "scan", .command = "CheckPower", .delay_ms = 100},
                                            {.type = "Command", .device_id = "scan", .command = "PowerOff", .delay_ms = 100}};
static struct ir_command c_flip[] = {{.name = "PowerOnOff", .cls = "action"}};
static struct activity_step s_flip_on[] = {{.type = "Command", .device_id = "flip", .command = "PowerOnOff", .delay_ms = 100},
                                           {.type = "Delay", .delay_ms = 200},
                                           {.type = "Command", .device_id = "flip", .command = "PowerOn", .delay_ms = 100}};
static struct activity_step s_flip_off[] = {{.type = "Command", .device_id = "flip", .command = "PowerOnOff", .delay_ms = 100},
                                            {.type = "Command", .device_id = "flip", .command = "PowerOff", .delay_ms = 100}};
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))
/* sequences of two commands for the amp: a key before its toggle, or its input after it */
static struct activity_step s_mute_first[] = {{.type = "Command", .device_id = "amp", .command = "Mute", .delay_ms = 100},
                                              {.type = "Command", .device_id = "amp", .command = "PowerToggle", .delay_ms = 100}};
static struct activity_step s_input_last[] = {{.type = "Command", .device_id = "amp", .command = "PowerToggle", .delay_ms = 100},
                                              {.type = "Command", .device_id = "amp", .command = "Tuner", .delay_ms = 100}};
static struct activity_step *s_amp_on, *s_amp_off; /* its power sequences, NULL: none, its toggle alone */
int load_ir_inventory(struct ir_inventory *inv) {
    struct ir_device d[] = {
        {.id = "tv", .name = "tv", .command_count = N(c_tv), .commands = c_tv, .power_on_delay = 3000, .inter_device_delay = 100},
        {.id = "amp", .name = "amp", .command_count = N(c_amp), .commands = c_amp, .power_on_delay = 1500, .inter_device_delay = 100},
        {.id = "box", .name = "box", .command_count = N(c_box), .commands = c_box, .power_on_count = 1, .power_on_steps = s_box_on,
         .power_off_count = 1, .power_off_steps = s_box_off},
        {.id = "spk", .name = "spk", .is_power_always_on = 1},
        {.id = "lamp", .name = "lamp", .command_count = N(c_lamp), .commands = c_lamp, .inter_device_delay = 100},
        {.id = "menu", .name = "menu", .command_count = N(c_menu), .commands = c_menu, .is_power_always_on = 1},
        {.id = "wake", .name = "wake", .command_count = N(c_wake), .commands = c_wake, .power_on_count = 2,
         .power_on_steps = s_wake_on, .power_on_delay = 2000, .inter_device_delay = 100},
        {.id = "dumb", .name = "dumb", .power_on_delay = 2000},
        {.id = "proj", .name = "proj", .command_count = N(c_proj), .commands = c_proj, .power_on_delay = 2000,
         .inter_device_delay = 100, .power_off_count = 2, .power_off_steps = s_proj_off},
        {.id = "old", .name = "old", .command_count = N(c_old), .commands = c_old, .power_on_delay = 2000,
         .power_on_count = 1, .power_on_steps = s_old_on, .power_off_count = 3, .power_off_steps = s_old_off},
        {.id = "cast", .name = "cast", .command_count = N(c_proj), .commands = c_proj, .power_on_delay = 2000, .inter_device_delay = 100},
        {.id = "dong", .name = "dong", .command_count = N(c_lamp), .commands = c_lamp, .power_on_delay = 2000, .inter_device_delay = 100},
        {.id = "scan", .name = "scan", .command_count = N(c_scan), .commands = c_scan, .power_on_delay = 3000, .inter_device_delay = 100,
         .power_on_count = N(s_scan_on), .power_on_steps = s_scan_on, .power_off_count = N(s_scan_off), .power_off_steps = s_scan_off},
        {.id = "flip", .name = "flip", .command_count = N(c_flip), .commands = c_flip, .inter_device_delay = 100,
         .power_on_count = N(s_flip_on), .power_on_steps = s_flip_on, .power_off_count = N(s_flip_off), .power_off_steps = s_flip_off},
    };
    d[1].power_on_count = s_amp_on ? 2 : 0;
    d[1].power_on_steps = s_amp_on;
    d[1].power_off_count = s_amp_off ? 2 : 0;
    d[1].power_off_steps = s_amp_off;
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

/* The activities X and Y of section 20: their devices and sequences as the test writes them, "tv/PowerOn:100
 * -:3000 ! lamp/Next:100": a command and its delay, a Delay, the Switched marker. A command with "=5000r"
 * is verified (on, or of an input "Hdmi..." that one) within 5 s; r, q: on_fail retry, ask. */
static const char *s_x_input; /* the input X selects on the TV, through the menu (s_tv_menu) */
static struct { const char *id, *devs, *start, *stop; } s_xy[2] = {{"X", "", "", ""}, {"Y", "", "", ""}};
static void steps_of(struct activity_step *steps, int *n, const char *spec) {
    char buf[512], *save = NULL;
    snprintf(buf, sizeof(buf), "%s", spec);
    for (char *t = strtok_r(buf, " ", &save); t; t = strtok_r(NULL, " ", &save)) {
        char *slash = strchr(t, '/'), *colon = strchr(t, ':'), *eq = strchr(t, '=');
        int ms = colon ? atoi(colon + 1) : 0;
        if (colon) *colon = '\0';
        if (t[0] == '!') step(steps, n, "Switched", "", "", 0);
        else if (t[0] == '-') step(steps, n, "Delay", "", "", ms);
        else {
            *slash = '\0';
            step(steps, n, "Command", t, slash + 1, ms);
            struct activity_step *s = &steps[*n - 1];
            if (!eq) continue;
            s->complete = STEP_COMPLETE_VERIFIED;
            s->verify = strncmp(slash + 1, "To", 2) == 0 ? STEP_VERIFY_INPUT : STEP_VERIFY_ON;
            s->verify_input = sr_input_key("Game");
            s->verify_ms = (unsigned)atoi(eq + 1);
            s->on_fail = strchr(eq, 'r') ? STEP_ON_FAIL_RETRY : strchr(eq, 'q') ? STEP_ON_FAIL_ASK : 0;
        }
    }
}
/* the commands that are macros: "tv/PowerOn Code -1000 Ok" */
static const char *s_macros[4];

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
    a = act(inv, "R", "spk", NULL, NULL); /* one that is restarted */
    START("Command", "tv", "PowerOff", 300);
    START("Command", "tv", "PowerOn", 300);
    for (int i = 0; i < 2; i++) {
        a = act(inv, s_xy[i].id, NULL, NULL, NULL);
        char buf[96], *save = NULL;
        snprintf(buf, sizeof(buf), "%s", s_xy[i].devs);
        for (char *d = strtok_r(buf, " ", &save); d; d = strtok_r(NULL, " ", &save))
            snprintf(a->device_ids[a->device_count++], 32, "%s", d);
        steps_of(a->start_steps, &a->start_count, s_xy[i].start);
        steps_of(a->stop_steps, &a->stop_count, s_xy[i].stop);
        if (i || !s_x_input) continue;
        snprintf(a->input_targets[0].id, sizeof(a->input_targets[0].id), "tv");
        snprintf(a->input_targets[0].name, sizeof(a->input_targets[0].name), "%s", s_x_input);
        a->input_count = 1;
    }
    act(inv, "P", "proj", "old", NULL);
    act(inv, "K", "cast", "dong", NULL);
    a = act(inv, "Q", "tv", NULL, NULL); /* its stop tail powers the TV off */
    STOP("Switched", "", "", 0);
    STOP("Command", "tv", "PowerOff", 100);
    for (int i = 0; s_deleted && i < inv->count; i++)
        if (strcmp(inv->items[i].id, s_deleted) == 0) inv->items[i] = inv->items[--inv->count];
    return 0;
}

void free_activity_inventory(struct activity_inventory *inv) { (void)inv; }
int config_activity_problem(const cJSON *activity, char *why, size_t why_len) { (void)activity; (void)why; (void)why_len; return 0; }

static cJSON *s_inputs, *s_profile, *s_tv_inputs;
static int s_position; /* the Hub's estimate of the input */
const cJSON *config_input_profile(const char *id, unsigned *revision, int *position, const cJSON **inputs_out) {
    if (strcmp(id, "tv") == 0 || strcmp(id, "scan") == 0) *inputs_out = s_tv_inputs;
    if (strcmp(id, s_x_input ? "tv" : "menu") != 0) return NULL;
    *revision = 7;
    *position = s_position;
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
int config_input_exists(const char *id, const char *name) { (void)id; (void)name; return 1; }
void config_input_note(const char *id, uint32_t key) { (void)id; (void)key; }
int config_input_lost(const char *id, uint32_t key) { (void)id; (void)key; return 0; }
void config_input_estimate(const char *id, char name[64]) { (void)id; name[0] = '\0'; }
void config_store_lock(void) {}
void config_store_unlock(void) {}
cJSON *hw_device_command_copy_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                  const char *transport, const char *plugin_id) {
    (void)match_mode; (void)command_id; (void)transport; (void)plugin_id;
    char name[128];
    snprintf(name, sizeof(name), "%s/%s ", target, command ? command : "");
    for (int i = 0; i < N(s_macros); i++)
        if (s_macros[i] && strncmp(s_macros[i], name, strlen(name)) == 0) return cJSON_CreateString(s_macros[i] + strlen(name));
    return NULL;
}
int hw_macro_parse_steps(const cJSON *cmd, hw_macro_step_t *steps, int max) {
    char buf[128], *save = NULL;
    int n = 0;
    if (!cmd) return 0;
    snprintf(buf, sizeof(buf), "%s", cmd->valuestring);
    for (char *t = strtok_r(buf, " ", &save); t && n < max; t = strtok_r(NULL, " ", &save), n++) {
        memset(&steps[n], 0, sizeof(steps[n]));
        steps[n].is_delay = t[0] == '-';
        if (steps[n].is_delay) steps[n].delay_ms = (uint32_t)atoi(t + 1);
        else snprintf(steps[n].command, sizeof(steps[n].command), "%s", t);
    }
    return n;
}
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

cJSON *device_state_entries(const char *device) {
    cJSON *arr = cJSON_CreateArray();
    device_view_t v;
    device_state_view(device, &v);
    if (!v.known_source) return arr;
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "power", v.shown_power > 0 ? "on" : v.shown_power == 0 ? "off" : "unknown");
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

/* the state source says it now, newer than what the Hub has sent */
static void state(const char *id, int on) {
    run_ms(1);
    dev_says(id, on, "");
    run_ms(4);
}

static void from(const char *act_id) {
    orch_cancel();
    orch_tick();
    forget();
    s_late = 0;
    s_now_ms += 100000;
    s_fail_cmd = "";
    s_ctx[0] = '\0';
    snprintf(g_current_act, sizeof(g_current_act), "%s", act_id);
    set_state(strcmp(act_id, ORCH_POWEROFF_ID) == 0 ? ORCH_STATE_IDLE : ORCH_STATE_RUNNING);
    rec_clear();
}
static int go(const char *act_id) { return orch_switch_activity(act_id, 0, NULL, 0); }
static int in(const char *act_id) { return strcmp(orch_get_current_activity(), act_id) == 0; }

static long nth(const char *text, int n) {
    for (int i = 0; i < s_nrec; i++)
        if (strcmp(s_rec[i].text, text) == 0 && n-- == 0) return (long)(s_rec[i].ms - s_t0);
    return -1;
}
static long gap(const char *a, const char *b) { return at(b) - at(a); }
static int near(long ms, long want) { return ms >= want - 2 && ms < want + 60; }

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
    dev_says_at("tv", 1, "", (long long)s_now_ms - 50000, 0);
    go("A");
    run_out();
    check_sends(ORCH_SKIP_DISCRETE ? "send amp/PowerToggle | send tv/Hdmi1" : "send amp/PowerToggle | send tv/PowerOn | send tv/Hdmi1",
                "a TV its source shows on (the Hub sent it nothing): only its discrete power on goes out");
    check(gap("send amp/PowerToggle", "send tv/Hdmi1") < 2000, "without its warm-up");
    from("-1");
    go("A");
    run_to("send tv/PowerOn");
    run_ms(10);
    go("-1");
    run_to("send tv/PowerOff");
    dev_says_at("tv", 1, "", (long long)s_now_ms - 5, 0); /* before the power off */
    go("A");
    run_out();
    check(count("send tv/PowerOn") == 2, "an on from before the Hub's power off does not count");
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    state("amp", 1);
    state("amp", 0);
    go("-1");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/PowerOff",
                "an amp its source shows on, then off: no toggle");
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    state("amp", 0);
    go("-1");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/PowerOff | send amp/PowerToggle",
                "an off right after the toggle can be the old value: the toggle goes out");
    from("-1");
    go("A");
    run_to("send tv/PowerOn");
    state("tv", 1);
    state("tv", 0);
    go("-1");
    run_out();
    check_sends("send tv/PowerOn | send tv/PowerOff", "a discrete power off is sent whatever the state says");
    from("-1");
    state("tv", 1);
    go("A");
    run_out();
    check(count("send tv/PowerOn") == !ORCH_SKIP_DISCRETE && count("skipped tv/PowerOn: already on") == ORCH_SKIP_DISCRETE &&
          gap("send amp/PowerToggle", "send tv/Hdmi1") < 2000, "a switch that takes nothing over: no warm-up for a TV that is on");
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
    state("box", 0);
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
    from("B");
    state("box", 1);
    orch_power_device("box", 0, 0, &info, NULL);
    queued("Sleep")->complete = STEP_COMPLETE_VERIFIED;
    queued("Sleep")->verify = STEP_VERIFY_OFF;
    queued("Sleep")->verify_ms = 20000;
    run_to("send box/Sleep");
    int sleep_at = at("send box/Sleep");
    run_ms(5);
    check(go("-1") == 1, "the same while it waits for the device state");
    run_to("send tv/PowerOff");
    check(at("send box/close") == sleep_at + 600 && at("send tv/PowerOff") <= sleep_at + 601 && count("verdict -") == 1,
          "the job's gaps are kept, the wait is not");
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
    late(s_late_token, "failed");
    go("A");
    run_out();
    check(count("send amp/PowerToggle") == 2, "a job's toggle refused after the job has ended: the amp is off, A powers it on");
    for (int k = 0; k < 4; k++) { /* A or C runs when the refusal comes: after the job has ended, or it took the job over */
        const char *dev = k == 1 ? "lamp" : "amp", *to = k == 0 || k == 3 ? "A" : "C";
        const char *toggle = k == 1 ? "send lamp/PowerToggle" : "send amp/PowerToggle";
        from("-1");
        orch_power_device(dev, 1, 0, &info, NULL);
        s_late = 1;
        run_to(toggle);
        s_late = 0;
        if (k < 2) run_out();
        else run_ms(300);
        go(to);
        run_ms(50);
        late(s_late_token, "failed");
        run_out();
        check(in(to) && count(toggle) == 1, "refused when the next activity runs already: that one was built without the toggle");
        check(go(to) == 0 && !orch_is_busy(), "it has ended there: asked for again, nothing to do");
        if (k == 3) {
            go("C");
            run_out();
            check(count(toggle) == 2, "the Hub knows that the device is off: the next activity that uses it powers it on");
            check(g_warm_n == 0 && !g_left_act[0], "and from there on the activity says what is on");
        }
        go("-1");
        run_out();
        check(count(toggle) == (k == 3 ? 3 : 1), k == 3 ? "the power off after it is a whole one" : "and a power off does not switch it on");
    }
    from("-1");
    orch_power_device("tv", 1, 0, &info, NULL);
    s_late = 1;
    run_to("send tv/PowerOn");
    s_late = 0;
    run_ms(300);
    go("A");
    run_ms(50);
    late(s_late_token, "failed");
    run_out();
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 1, "a discrete power on can have arrived all the same: the power off is sent");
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
    check(cur >= 0 && cur < first("file " PRIMARY_CURRENT_ACT_FILE " C", 0), "the activity is written whole (temporary file, rename), /tmp first");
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

    cancel_after("A", "C", "send lamp/PowerToggle");
    check(orch_restart_activity("A", 0, NULL, 0) == 0, "a restart of A after the cancelled switch");
    run_to("send tv/PowerOn");
    check(go("A") == 0, "A again while the restart runs in it");
    run_out();
    check(count("send lamp/PowerToggle") == 2 && in("A"), "C's lamp goes off here too");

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
    check(count("send lamp/PowerToggle") == 1, "a job that ended by itself: the lamp is on, C sends no second toggle");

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

/* A device-power job that ends by itself, and three hours */
static void job_ended(const char *in_act, const char *dev, int on) {
    orch_device_power_info_t info;
    from(in_act);
    check(orch_power_device(dev, on, 0, &info, NULL) == 0, "the job starts");
    run_out();
    check(!busy_or_sending() && in(in_act), "it has ended, the activity is the same");
    s_now_ms += 3 * 3600 * 1000;
    rec_clear();
}

static void t_ended_job(void) {
    printf("[-] 14c. a device-power job that ended by itself\n");
    orch_device_power_info_t info;
    char preview[8192];
    job_ended("-1", "amp", 1);
    check(orch_switch_activity("C", 1, preview, sizeof(preview)) == 0 && strstr(preview, "Tuner") &&
              !strstr(preview, "\"amp\",\"commandName\":\"PowerToggle"), "a dry run of C");
    go("C");
    run_out();
    check_sends("send lamp/PowerToggle | send amp/Tuner", "on, by its toggle: C does not send that again");
    check(at("send amp/Tuner") < 1000, "nor does it wait for a warm-up that is long over");
    check(in("C") && g_warm_n == 0 && !g_left_act[0], "in C, and from here on C says what is on");
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 1 && count("send lamp/PowerToggle") == 2, "the power off after it is a whole one");

    job_ended("-1", "amp", 1);
    go("S");
    run_out();
    check_sends("send amp/Tuner", "nor the toggle of a start sequence");
    job_ended("-1", "amp", 1);
    go("Q");
    run_out();
    check_sends("send tv/PowerOn", "an activity that does not use it leaves it as it is");
    job_ended("-1", "amp", 1);
    check(go("-1") == 0 && !orch_is_busy(), "a power off in PowerOff: nothing to do, as before");
    run_out();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 0, "and it is not a switch: C still knows");
    job_ended("-1", "amp", 1);
    orch_cancel();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 0, "nor does a cancel that finds nothing to cancel forget it");
    job_ended("A", "lamp", 1);
    check(go("A") == 0 && !orch_is_busy(), "the activity it ran in: nothing to do");

    job_ended("A", "amp", 0);
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1 && at("send amp/PowerToggle") < at("send amp/Tuner"),
          "off, by its toggle: C, which uses it as A did, powers it on");
    job_ended("A", "amp", 0);
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 0 && count("send tv/PowerOff") == 1, "off: a power off does not switch it on");

    /* someone can have switched it by hand since: a discrete command does no harm */
    job_ended("-1", "tv", 1);
    go("A");
    run_out();
    check_sends("send tv/PowerOn | send amp/PowerToggle | send tv/Hdmi1", "on, by a discrete command: A sends it again");
    check(gap("send tv/PowerOn", "send tv/Hdmi1") >= 3000, "with its warm-up");
    job_ended("A", "tv", 0);
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 1, "off, by a discrete command: the stop sequence sends it again");
    job_ended("B", "tv", 0);
    go("-1");
    run_out();
    check(count("send tv/PowerOff") == 1, "and so does a stop without one");
    s_xy[0].devs = "tv";
    s_xy[0].start = "";
    s_xy[0].stop = "tv/PowerToggle:100";
    job_ended("X", "tv", 0);
    go("-1");
    run_out();
    check(count("send tv/PowerToggle") == 0, "not a toggle in the stop sequence, that would switch it on");
    s_xy[0].stop = "";
    job_ended("A", "tv", 0);
    go("B");
    run_out();
    check(count("send tv/PowerOn") == 1, "off: B, which uses it as A did, powers it on");
    job_ended("-1", "box", 1);
    go("B");
    run_out();
    check(count("send box/Home") == 1, "a key that wakes it is sent again too");
    s_macros[0] = "tv/PowerOn PowerToggle -500 Ok";
    job_ended("-1", "tv", 1);
    go("Q");
    run_out();
    check(count("send tv/PowerToggle") == 0 && count("send tv/PowerOn") == 0, "a macro with a toggle in it is not a discrete command");
    s_macros[0] = NULL;

    job_ended("-1", "amp", 1);
    state("amp", 0);
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1, "a device state decides: it says off, C sends the toggle");

    /* more jobs */
    from("-1");
    orch_power_device("tv", 1, 0, &info, NULL);
    run_to("send tv/PowerOn");
    run_ms(500);
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0 && !info.running, "the amp's job takes over the TV's warm-up");
    run_out();
    rec_clear();
    go("A");
    run_out();
    check_sends("send tv/PowerOn | send tv/Hdmi1", "both count, each by its own command");
    job_ended("-1", "amp", 1);
    orch_power_device("tv", 1, 0, &info, NULL);
    run_to("send tv/PowerOn");
    run_ms(500);
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0 && !info.running, "asked again during another job: not that job's doing");
    run_out();
    check(count("send amp/PowerToggle") == 1, "so its toggle goes out: who asks for one device means it");
    cancel_after("-1", "A", "send amp/PowerToggle");
    orch_power_device("tv", 1, 0, &info, NULL);
    run_to("send tv/PowerOn");
    run_ms(500);
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0 && !info.running, "nor what a cancelled start did");
    job_ended("-1", "amp", 1);
    state("amp", 1);
    orch_power_device("tv", 1, 0, &info, NULL);
    run_to("send tv/PowerOn");
    run_ms(500);
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0 && !info.step_count && strcmp(info.reason, "already_on") == 0,
          "and its state counts: nothing to send");
    job_ended("-1", "amp", 1);
    for (int i = 0; g_warm_n < ORCH_WARM_MAX - 1; i++) {
        char id[16];
        snprintf(id, sizeof(id), "x%d", i);
        warm_set(id, 1, 0);
    }
    orch_power_device("tv", 1, 0, &info, NULL);
    run_to("send tv/PowerOn");
    run_ms(500);
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0, "also when the list has no room for one more");
    job_ended("-1", "tv", 1);
    s_fail_cmd = "tv/PowerOff";
    orch_power_device("tv", 0, 0, &info, NULL);
    run_out();
    s_fail_cmd = "";
    rec_clear();
    go("Q");
    run_out();
    check(count("send tv/PowerOn") == 1, "a power off that failed: on by the discrete command before it, which is sent again");
    from("-1");
    s_fail_cmd = "amp/PowerToggle";
    orch_power_device("amp", 1, 0, &info, NULL);
    run_out();
    s_fail_cmd = "";
    check(g_warm_n == 0 && !g_left_act[0], "a job that sent nothing: nothing to remember");

    /* a job that did not send its command: what the job before it did stays as old as it is */
    job_ended("-1", "tv", 1);
    orch_power_device("tv", 0, 0, &info, NULL);
    orch_cancel();
    orch_tick();
    s_now_ms += 3 * 3600 * 1000;
    go("A");
    run_out();
    check(count("send tv/PowerOff") == 0 && count("send tv/PowerOn") == 1, "cancelled before its power off: the discrete power on is sent again");
    job_ended("-1", "tv", 1);
    s_fail_cmd = "tv/PowerOff";
    orch_power_device("tv", 0, 0, &info, NULL);
    run_to("send tv/PowerOff");
    s_fail_cmd = "";
    check(g_device_job[0], "a power off that could not be sent, its job still runs");
    go("Q");
    run_out();
    check(count("send tv/PowerOn") == 1, "Q takes it over: the same");
    job_ended("-1", "tv", 1);
    orch_power_device("tv", 0, 0, &info, NULL);
    check(count("send tv/PowerOff") == 0 && orch_switch_activity("A", 1, preview, sizeof(preview)) == 0 &&
              strstr(preview, "\"command\":\"PowerOn\""), "a dry run before the power off is sent: the same");
    orch_cancel();
    orch_tick();

    tv_power_is("PowerToggle"); /* on by a toggle, off by PowerOff */
    job_ended("-1", "tv", 1);
    s_fail_cmd = "tv/PowerOff";
    orch_power_device("tv", 0, 0, &info, NULL);
    run_out();
    s_fail_cmd = "";
    s_now_ms += 3 * 3600 * 1000;
    go("Q");
    run_out();
    check(count("send tv/PowerToggle") == 0, "a power off that failed does not make the toggle before it a discrete command");
    tv_power_is("PowerOn");

    job_ended("-1", "amp", 0);
    orch_power_device("amp", 1, 0, &info, NULL);
    run_to("send amp/PowerToggle");
    run_ms(300);
    check(orch_power_device("tv", 1, 0, &info, NULL) == 0, "the amp, switched before, is asked on; the TV's job takes that over");
    run_to("send tv/PowerOn");
    run_ms(200);
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0 && info.running, "the amp again: it is on by these jobs, not by the old one");
    run_out();
    check(count("send amp/PowerToggle") == 1, "one toggle");

    from("-1");
    orch_power_device("tv", 1, 0, &info, NULL);
    run_to("send tv/PowerOn");
    run_ms(500);
    orch_power_device("amp", 1, 0, &info, NULL);
    run_to("send amp/PowerToggle");
    run_ms(200);
    rec_clear();
    go("A");
    run_out();
    check_sends("send tv/Hdmi1", "A takes both over in the warm-up: the discrete power on was just now, not sent again");
    forget();
}

/* Two device-power jobs one after the other, both the same way; the record holds what comes after them */
static void job_twice(const char *in_act, const char *dev, int on) {
    orch_device_power_info_t info;
    job_ended(in_act, dev, on);
    check(orch_power_device(dev, on, 0, &info, NULL) == 0 && !info.running && info.step_count > 0, "asked again: its command goes out");
    run_out();
    rec_clear();
}

static void t_job_twice(void) {
    printf("[-] 14d. a second device-power job the same way\n");
    orch_device_power_info_t info;
    job_twice("-1", "amp", 1);
    s_now_ms += 60000;
    go("C");
    run_out();
    check_sends("send amp/PowerToggle | send lamp/PowerToggle | send amp/Tuner", "on, on: the second toggle switched it off, C switches it on");
    check(gap("send amp/PowerToggle", "send amp/Tuner") >= 1500, "with its warm-up");
    job_twice("-1", "amp", 1);
    orch_power_device("amp", 1, 0, &info, NULL);
    run_out();
    rec_clear();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 0, "a third one: on again");
    job_twice("-1", "amp", 1);
    orch_power_device("amp", 0, 0, &info, NULL);
    run_out();
    rec_clear();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 0, "on, on, off: three toggles, it is on");
    job_twice("A", "amp", 0);
    go("C"); /* at once */
    run_out();
    check(count("send amp/PowerToggle") == 0, "off, off: it is on, C does not send the toggle");
    check(at("send amp/Tuner") >= 1300, "and waits for the warm-up that the second toggle began");
    job_twice("A", "amp", 0);
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 1, "off, off: a power off switches it off");
    job_twice("A", "amp", 1);
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 0, "on, on in an activity: it is off, a power off leaves it");
    job_ended("A", "amp", 1);
    go("-1");
    run_out();
    check(count("send amp/PowerToggle") == 1, "the first one in an activity that uses it: who asks for it means it");
    job_twice("-1", "tv", 1);
    go("Q");
    run_out();
    check(count("send tv/PowerOn") == 1, "a discrete command, twice: as after one");

    job_ended("-1", "box", 1);
    orch_power_device("box", 1, 0, &info, NULL);
    run_to("send box/Home");
    go("B");
    run_out();
    check(count("send box/Home") == 1, "nor does a key that wakes it turn it round: B, which takes the second job over, does not send it again");

    /* what says how the device is counts before what the Hub sent */
    for (int k = 0; k < 2; k++) { /* 0 its state, 1 the user (Help) */
        job_ended("-1", "amp", 1);
        if (!k) state("amp", 0);
        orch_power_device_ex("amp", 1, 0, &info, NULL, !k);
        dev_silent();
        run_out();
        rec_clear();
        go("C");
        run_out();
        check(count("send amp/PowerToggle") == 0, k ? "the user says it is off: the toggle switches it on" : "its state says off: the toggle switches it on");
    }
    from("-1");
    state("amp", 0);
    orch_power_device("amp", 1, 0, &info, NULL);
    run_out();
    orch_power_device("amp", 1, 0, &info, NULL); /* its state is still the one from before the first toggle */
    run_out();
    dev_silent();
    rec_clear();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1, "an old state says nothing: on, on is off");
    s_macros[0] = "tv/PowerOn PowerToggle -500 Ok";
    job_twice("-1", "tv", 1);
    go("Q");
    run_out();
    check(count("send tv/PowerToggle") == 1, "a macro with a toggle in it, twice: off");
    s_macros[0] = NULL;
    s_xy[0].devs = "flip";
    s_xy[0].start = s_xy[0].stop = "";
    job_twice("-1", "flip", 1);
    go("X");
    run_out();
    check(count("send flip/PowerOnOff") == 0, "a sequence with a discrete power on beside the toggle: on");
    s_xy[0].devs = "";

    /* while the second job runs */
    job_ended("-1", "amp", 1);
    orch_power_device("amp", 1, 0, &info, NULL);
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0 && info.running, "a third request before its toggle is out: running");
    run_to("send amp/PowerToggle");
    run_ms(300);
    uint32_t id = info.job_id;
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0 && info.running && info.job_id == id, "and in its warm-up");
    check(orch_power_device("lamp", 1, 0, &info, NULL) == 0 && !info.running && info.duration_ms < 500,
          "another device takes it over there, and does not wait for a device that is off");
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0 && info.running, "the amp again, during the lamp's job: running");
    run_out();
    go("C");
    run_out();
    check_sends("send amp/PowerToggle | send lamp/PowerToggle | send amp/PowerToggle | send amp/Tuner", "one toggle for them all; it is off, C switches it on");
    job_ended("-1", "amp", 1);
    orch_power_device("amp", 1, 0, &info, NULL);
    run_to("send amp/PowerToggle");
    run_ms(300);
    check(orch_power_device("amp", 0, 0, &info, NULL) == 0 && !info.running && info.step_count > 0, "asked off in its warm-up: sent");
    run_out();
    rec_clear();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 0, "and it is on, the third toggle");
    for (int k = 0; k < 2; k++) { /* 0 right after its toggle, 1 in its warm-up */
        job_ended("-1", "amp", 1);
        orch_power_device("amp", 1, 0, &info, NULL);
        run_to("send amp/PowerToggle");
        if (k) run_ms(300);
        go("C");
        run_out();
        check(count("send amp/PowerToggle") == 2 && at("send amp/Tuner") - nth("send amp/PowerToggle", 1) >= 1500, "C takes it over: it switches the amp on");
        job_ended("A", "amp", 1);
        orch_power_device("amp", 1, 0, &info, NULL);
        run_to("send amp/PowerToggle");
        if (k) run_ms(300);
        go("-1");
        run_out();
        check(count("send amp/PowerToggle") == 1, "a power off does: the amp is off, its toggle is not sent");
        tv_power_is("PowerToggle"); /* on by a toggle, off by PowerOff, over infrared */
        s_unconfirmed = 1;
        job_ended("-1", "tv", 1);
        orch_power_device("tv", 1, 0, &info, NULL);
        run_to("send tv/PowerToggle");
        if (k) run_ms(300);
        go("C");
        run_out();
        check(count("send tv/PowerToggle") == 1 && count("send tv/PowerOff") == 0, "the TV is off: no power off at the end of a warm-up it does not have");
        s_unconfirmed = 0;
        tv_power_is("PowerOn");
    }

    /* its toggle does not go out, or not after all */
    for (int k = 0; k < 5; k++) {
        static const char *const what[] = {"its toggle fails", "cancelled before its toggle", "cancelled while its toggle goes out",
                                           "cancelled after its toggle", "its toggle is refused once it has ended"};
        job_ended("-1", "amp", 1);
        orch_power_device("amp", 1, 0, &info, NULL);
        if (k == 0) s_fail_cmd = "amp/PowerToggle";
        if (k == 1) orch_cancel();
        if (k == 2) s_cancel_in = "amp/PowerToggle";
        s_late = k == 4;
        if (k != 1) run_to("send amp/PowerToggle");
        if (k == 3) orch_cancel();
        run_out();
        orch_tick();
        s_fail_cmd = "";
        s_late = 0;
        if (k == 4) late(s_late_token, "failed");
        rec_clear();
        go("C");
        run_out();
        check(count("send amp/PowerToggle") == (k == 2 || k == 3), what[k]);
    }
    for (int k = 0; k < 2; k++) { /* 0 the second one fails, 1 it is refused once it has ended */
        job_ended("-1", "amp", 1);
        s_late = k;
        if (!k) s_fail_cmd = "amp/PowerToggle";
        orch_power_device("amp", 1, 0, &info, NULL);
        run_to("send amp/PowerToggle");
        s_fail_cmd = "";
        run_ms(300);
        if (!k) check(orch_power_device("lamp", 1, 0, &info, NULL) == -2, "a job whose toggle failed has no warm-up to take over");
        run_out();
        s_late = 0;
        if (k) late(s_late_token, "failed");
        orch_power_device("amp", 1, 0, &info, NULL);
        run_out();
        rec_clear();
        go("C");
        run_out();
        check(count("send amp/PowerToggle") == 1, "a third request then: the amp was on by the first one, now it is off");
    }
    job_cancelled("-1", "amp", 1, "amp/PowerToggle", 1);
    orch_power_device("amp", 1, 0, &info, NULL);
    run_out();
    rec_clear();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1, "a first one cancelled while its toggle went out counts too");
    for (int k = 0; k < 4; k++) { /* 0 the second toggle goes out, 1 C comes at once, 2 it fails too, 3 and then off */
        from("-1");
        s_late = 1;
        orch_power_device("amp", 1, 0, &info, NULL);
        run_out();
        s_late = 0;
        unsigned token = s_late_token;
        orch_power_device("amp", 1, 0, &info, NULL);
        if (k > 1) s_fail_cmd = "amp/PowerToggle"; /* it goes out in late() */
        rec_clear();
        late(token, "failed");
        if (k != 1) run_out();
        s_fail_cmd = "";
        if (k == 3) orch_power_device("amp", 0, 0, &info, NULL);
        if (k == 3) run_out();
        go("C");
        run_out();
        static const char *const what[] = {"the first toggle is refused while the second job runs: the second one switched it on",
                                           "C at once: the same", "the first toggle is refused and the second one fails: off",
                                           "asked off then: off, as after a first request"};
        check(count("send amp/PowerToggle") == (k == 3 ? 3 : k == 2 ? 2 : 1), what[k]);
        if (k == 1) check(gap("send amp/PowerToggle", "send amp/Tuner") >= 1500, "and it waits for the warm-up of the second one");
    }
    for (int k = 0; k < 3; k++) { /* the first toggle is refused in the warm-up of the second job: 0 C, 1 the lamp, 2 the lamp before it */
        from("-1");
        s_late = 1;
        orch_power_device("amp", 1, 0, &info, NULL);
        run_out();
        s_late = 0;
        unsigned token = s_late_token;
        orch_power_device("amp", 1, 0, &info, NULL);
        rec_clear();
        run_to("send amp/PowerToggle");
        run_ms(300);
        if (k == 2) check(orch_power_device("lamp", 1, 0, &info, NULL) == 0, "the lamp's job takes over");
        late(token, "failed");
        if (k == 1) check(orch_power_device("lamp", 1, 0, &info, NULL) == 0 && info.duration_ms > 1000, "the lamp's job waits for the amp, which is on");
        go("C");
        run_out();
        check(count("send amp/PowerToggle") == 1 && gap("send amp/PowerToggle", "send amp/Tuner") >= 1500,
              "refused in the warm-up of the second one: the amp is on and still starts");
    }
    job_ended("-1", "lamp", 1); /* the refusal of another device's toggle has nothing to do with it */
    s_late = 1;
    orch_power_device("lamp", 1, 0, &info, NULL);
    run_out();
    s_late = 0;
    unsigned lamp = s_late_token;
    orch_power_device("amp", 1, 0, &info, NULL);
    run_out();
    orch_power_device("amp", 1, 0, &info, NULL);
    late(lamp, "failed");
    run_out();
    rec_clear();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1 && count("send lamp/PowerToggle") == 0, "the lamp's second toggle is refused meanwhile: the lamp is on, the amp off");
    job_ended("-1", "amp", 1);
    s_late = 1;
    orch_power_device("amp", 1, 0, &info, NULL);
    run_to("send amp/PowerToggle");
    s_late = 0;
    orch_cancel();
    late(s_late_token, "failed");
    rec_clear();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 0 && at("send amp/Tuner") < 1000, "the second one refused at once: the amp has been on for long, C does not wait");
    s_amp_on = s_mute_first; /* the second toggle goes out later than planned */
    s_mute_first[0].complete = STEP_COMPLETE_ACKED;
    from("-1");
    s_late = 1;
    orch_power_device("amp", 1, 0, &info, NULL);
    run_to("send amp/Mute");
    late(s_late_token, "sent");
    run_out();
    unsigned one = s_late_token;
    orch_power_device("amp", 1, 0, &info, NULL);
    rec_clear();
    run_to("send amp/Mute");
    unsigned mute = s_late_token;
    s_late = 0;
    run_ms(4000);
    late(mute, "sent");
    run_ms(300);
    late(one, "failed");
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1 && gap("send amp/PowerToggle", "send amp/Tuner") >= 1500, "the second one late, then the first one refused: C waits for the whole warm-up");
    s_mute_first[0].complete = 0;
    s_amp_on = NULL;

    /* off, off: it starts when the second toggle goes out */
    job_ended("A", "amp", 0);
    orch_power_device("amp", 0, 0, &info, NULL);
    s_cancel_in = "amp/PowerToggle";
    run_to("send amp/PowerToggle");
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1 && gap("send amp/PowerToggle", "send amp/Tuner") >= 1500, "off, off, cancelled while its toggle goes out: C waits");
    s_amp_off = s_mute_first;
    s_mute_first[0].complete = STEP_COMPLETE_ACKED;
    job_ended("A", "amp", 0);
    s_late = 1;
    orch_power_device("amp", 0, 0, &info, NULL);
    run_to("send amp/Mute");
    s_late = 0;
    run_ms(4000);
    late(s_late_token, "sent");
    if (!count("send amp/PowerToggle")) run_to("send amp/PowerToggle");
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1 && gap("send amp/PowerToggle", "send amp/Tuner") >= 1500, "off, off, the toggle later than planned: C waits");
    s_mute_first[0].complete = 0;
    s_amp_off = NULL;

    /* a job that ends before its toggle */
    s_mute_first[0].on_fail = STEP_ON_FAIL_ABORT;
    for (int k = 0; k < 2; k++) {
        if (k) job_ended("-1", "amp", 1);
        else from("-1");
        s_amp_on = s_mute_first;
        s_fail_cmd = "amp/Mute";
        orch_power_device("amp", 1, 0, &info, NULL);
        run_out();
        s_fail_cmd = "";
        check(count("send amp/PowerToggle") == 0, "a key before the toggle fails: the job ends there");
        s_amp_on = NULL;
        go("C");
        run_out();
        check(count("send amp/PowerToggle") == !k, k ? "the second job: the amp is on, as the first one left it" : "the first one: the amp is off");
    }
    s_mute_first[0].on_fail = 0;
    s_amp_on = s_input_last;
    job_twice("-1", "amp", 1);
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1, "a toggle and an input, twice: off");
    s_amp_on = NULL;
    forget();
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
    state("tv", 0);
    go("C"); /* the state says that the TV is off */
    dev_silent();
    late(s_late_token, "failed");
    go("A");
    run_out();
    check(count("send tv/PowerOn") == 2 && in("A"), "a state newer than the command: its failure changes nothing more");
    from("-1");
    go("C");
    s_late = 1;
    run_to("send amp/PowerToggle");
    s_late = 0;
    state("amp", 0);
    go("A"); /* it will send the toggle again, after the TV's power on */
    dev_silent();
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
        dev_silent();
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
    for (int k = 0; k < 2; k++) { /* 0: on, 1: off, and the answer's toggle cannot be sent */
        job_cancelled("-1", "amp", 1, "amp/PowerToggle", 0);
        s_now_ms -= 19500; /* its warm-up still runs */
        s_fail_cmd = "amp/PowerToggle";
        orch_help_answer("amp", "PowerToggle", k == 0);
        s_fail_cmd = "";
        int w = warm_find("amp");
        check(w >= 0 && g_warm[w].on == !k && (g_warm[w].ready_ms > s_now_ms) == !k,
              k ? "an answer \"off\" ends the warm-up the Hub counted with" : "an answer \"on\" keeps it");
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

static void state_input(const char *id, int on, const char *input) {
    run_ms(1);
    dev_says(id, on, input);
    run_ms(4);
}

static void t_plan_state(void) {
    printf("[-] 19. the device state in every plan\n");
    static char js[16384];
    from("A");
    state("tv", 0);
    go("B");
    run_out();
    check(count("send tv/PowerOn") == 1 && at("send box/Select") - at("send tv/PowerOn") >= 3000,
          "A and B use the TV, somebody switched it off: it is powered on, with its warm-up");
    from("A");
    state("amp", 0);
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1, "the same for a toggle");
    from("A");
    state("tv", 1);
    state("amp", 1);
    go("B");
    run_out();
    check(count("send tv/PowerOn") == 0 && count("send amp/PowerToggle") == 1, "devices that are on, as the activity says: as without a state");
    from("-1");
    state("amp", 1);
    go("C");
    run_out();
    check_sends("send lamp/PowerToggle | send amp/Tuner", "a toggle whose device is on already");
    check(count("skipped amp/PowerToggle: already on") == 1, "its command's event says why");
    check(at("send amp/Tuner") < 1500, "no warm-up for it");
    from("-1");
    state("tv", 1);
    go("A");
    run_out();
    check(at("send tv/Hdmi1") - at("send amp/PowerToggle") >= 1500 && at("send tv/Hdmi1") - at("send amp/PowerToggle") < 2000,
          "the warm-up is that of the amp, which was off, not the TV's 3 s");
    from("-1");
    state("amp", 1);
    go("S");
    run_out();
    check_sends("send amp/Tuner", "a toggle of the start sequence itself");
    check(at("send amp/Tuner") < 200, "without the step's delay");
    from("A");
    state("tv", 0);
    state("amp", 0);
    go("-1");
    run_out();
    check_sends("send amp/Mute | send tv/Hdmi2 | send tv/PowerOff",
                "Power Off: a discrete one is always sent, a toggle of a device that is off never");
    check(count("skipped amp/PowerToggle: already off") == 1, "its event");
    from("A");
    state("tv", 0);
    go("C");
    run_out();
    check(count("send tv/PowerOff") == 1, "so in a stop sequence");

    /* an old value after a command */
    for (int k = 0; k < 3; k++) {
        from("A");
        state("tv", 1);
        go("-1");
        run_to("send tv/PowerOff");
        run_out();
        if (k == 1) state("tv", 0);
        if (k == 2) run_ms(STATE_RULE_ASIDE_MS);
        state("tv", 1);
        go("A");
        run_out();
        check(count("send tv/PowerOn") == (k == 0 || !ORCH_SKIP_DISCRETE) &&
              (at("send tv/Hdmi1") - nth("send amp/PowerToggle", 1) < 2000) == (k > 0),
              k == 0 ? "a Power Off, the old on once more, a start: the TV is powered on, and warms up"
              : k == 1 ? "off, then on by hand: no warm-up"
                       : "on again more than 45 s after the Power Off: it counts");
    }
    from("A");
    device_state_command("tv", NULL, SR_CMD_OFF, 0, 0); /* with a key of a remote */
    state("tv", 1);
    go("B");
    run_out();
    check(count("send tv/PowerOn") == 0, "a state set aside: the activity says what is on, as without a state");

    /* the input menu */
    from("-1");
    state_input("menu", 1, "Three");
    go("M");
    run_out();
    check_sends("", "an input menu whose input is selected: no key of it is sent");
    from("-1"); /* a menu that opens on its first entry is walked from there every time */
    cJSON_SetValuestring(cJSON_GetObjectItem(s_profile, "mode"), "fixed");
    state_input("menu", 1, "Three");
    g_dry_run = 0; /* a dry run keeps the estimate */
    go("M");
    run_out();
    g_dry_run = 1;
    check_sends("", "also one that opens on its first entry");
    check(count("skipped *") == 1 && count("skipped menu/Source: already on Three") == 1, "one event for the walk");
    check(count("input menu 2") == 1, "the estimate follows");
    cJSON_SetValuestring(cJSON_GetObjectItem(s_profile, "mode"), "current");
    from("-1");
    state_input("menu", 1, "Two");
    go("M");
    run_out();
    check_sends("send menu/Source | send menu/Down | send menu/Ok", "from the reported input");
    from("-1");
    state_input("menu", 1, "Two");
    device_state_command("menu", NULL, SR_CMD_INPUT, sr_input_key("One"), 0);
    run_ms(5);
    go("M");
    run_out();
    check_sends("send menu/Source | send menu/Down | send menu/Down | send menu/Ok",
                "one from before the last input command: from the estimate");
    device_view_t v;
    device_state_view("menu", &v);
    check(!v.input[0] && s_dev[dev_at("menu")].rule.input.want == sr_input_key("Three"),
          "the walk counts as an input command to its input");

    /* the dry runs */
    from("-1");
    state("amp", 1);
    check(orch_switch_activity("C", 1, js, sizeof(js)) == 0 && strstr(js, "\"notSent\":\"already on\"") &&
          strstr(js, "Power on amp") && strstr(js, "Power on lamp"), "a dry run says which step the state leaves out");
    check(count("skipped *") == 0, "and gives no event");
    from("-1");
    cJSON_SetValuestring(cJSON_GetObjectItem(s_profile, "mode"), "fixed");
    state_input("menu", 1, "Three");
    orch_switch_activity("M", 1, js, sizeof(js));
    int n = 0;
    for (const char *p = js; (p = strstr(p, "already on Three")); p++) n++;
    check(n == 4, "every key of an input menu walk");
    cJSON_SetValuestring(cJSON_GetObjectItem(s_profile, "mode"), "current");
    from("-1");
    state("lamp", 1);
    orch_switch_activity("D", 1, js, sizeof(js));
    n = 0;
    for (const char *p = js; (p = strstr(p, "already on")); p++) n++;
    check(n == 2, "a toggle that comes twice, its device is on");
    from("-1");
    state("lamp", 0);
    orch_switch_activity("D", 1, js, sizeof(js));
    check(!strstr(js, "already on"), "it is off: both go out");

    from("-1");
    state("tv", 1);
    orch_switch_activity("R", 1, js, sizeof(js));
    check(!strstr(js, "already on"), "nor a power on after a power off of the same plan");
    go("R");
    run_out();
    check_sends("send tv/PowerOff | send tv/PowerOn", "both are sent");

    /* a device-power job and Help follow the same rule */
    from("A");
    state("amp", 1);
    device_state_command("amp", NULL, SR_CMD_OFF, 0, 0);
    state("amp", 1);
    orch_device_power_info_t info;
    orch_power_device("amp", 1, 0, &info, NULL);
    run_out();
    check(count("send amp/PowerToggle") == 1, "a device-power job: an on that is set aside leaves nothing out");
    from("C");
    orch_toggle_t tg[4];
    size_t asks = 0;
    state("amp", 1);
    state("lamp", 1);
    device_state_command("amp", NULL, SR_CMD_TOGGLE, 0, 0);
    state("amp", 1);
    orch_repair_activity("C", 0, tg, 4, &asks, NULL, 0, NULL, NULL, 0);
    run_out();
    check(asks == 1, "Help asks about the amp, whose state is set aside, and not about the lamp");

    /* a device the state said was on, whose state then goes away */
    from("-1");
    state("amp", 1);
    go("C");
    run_to("send lamp/PowerToggle");
    dev_silent();
    go("-1");
    run_out();
    check_sends("send lamp/PowerToggle | send amp/PowerToggle | send lamp/PowerToggle",
                "a power off after the state went away: the amp was on, and goes off");
    for (int k = 0; k < 2; k++) {
        from("-1");
        state("amp", 1);
        go("C");
        run_to("send lamp/PowerToggle");
        if (k == 0) dev_silent();
        else device_state_command("amp", NULL, SR_CMD_OFF, 0, 0);
        run_ms(5);
        go("A");
        run_out();
        check(count("send amp/PowerToggle") == k, k == 0 ? "a switch then: the amp was on, no toggle"
                                                         : "a key of a remote switched the amp off: the switch powers it on");
    }
    from("A");
    state("amp", 0);
    go("-1");
    run_to("send amp/Mute");
    dev_silent();
    go("C");
    run_out();
    check(count("send amp/PowerToggle") == 1, "the amp was off when the state went away: C powers it on");
}

/* X as given, from Power Off: up to the end, or until a command went out */
static void x_is(const char *devs, const char *start) {
    from("-1");
    s_xy[0].devs = devs;
    s_xy[0].start = start;
    s_xy[0].stop = "";
}
static int json_count(const char *js, const char *text) {
    int n = 0;
    for (const char *p = js; (p = strstr(p, text)); p++) n++;
    return n;
}

static void t_goes_with(void) {
    printf("[-] 20. what goes with a step that the state leaves out\n");
    static char js[16384];
    tv_power_is("PowerToggle"); /* here the TV has a toggle: a discrete power on is always sent (24) */
    static const struct { const char *what, *start; int tv, lamp; long want; } delays[] = {
        /* lamp/Next after lamp/PowerToggle, or after the start when the state leaves that out too */
        {"a Delay for two devices, one of them was on: it stays", "lamp/PowerToggle:100 tv/PowerToggle:100 -:3000 lamp/Next:100", 1, 0, 3200},
        {"the other way round", "tv/PowerToggle:100 lamp/PowerToggle:100 -:3000 lamp/Next:100", 1, 0, 3100},
        {"both were on: it goes", "lamp/PowerToggle:100 tv/PowerToggle:100 -:3000 lamp/Next:100", 1, 1, 0},
        {"one behind another Delay: both stay", "lamp/PowerToggle:100 -:1000 tv/PowerToggle:100 -:3000 lamp/Next:100", 1, 0, 4200},
        {"two Delay steps: they stay", "lamp/PowerToggle:100 tv/PowerToggle:100 -:1000 -:2000 lamp/Next:100", 1, 0, 3200},
        {"any command counts", "lamp/PowerToggle:100 -:500 menu/Ok:100 tv/PowerToggle:100 -:2000 lamp/Next:100", 1, 0, 2800},
        {"also one to another device", "menu/Ok:100 tv/PowerToggle:100 -:2000 lamp/PowerToggle:100 lamp/Next:100", 1, 1, 2300},
    };
    for (int tail = 0; tail < 2; tail++) {
        for (int i = 0; i < N(delays); i++) {
            char spec[256];
            snprintf(spec, sizeof(spec), "%s%s", tail ? "! " : "", delays[i].start);
            x_is("spk", spec);
            state("tv", delays[i].tv);
            state("lamp", delays[i].lamp);
            long t0 = (long)(s_now_ms - s_t0);
            go("X");
            run_out();
            long ms = delays[i].lamp ? at("send lamp/Next") - t0 : gap("send lamp/PowerToggle", "send lamp/Next");
            char what[160];
            snprintf(what, sizeof(what), "%s%s", delays[i].what, tail ? " (tail)" : "");
            check(near(ms, delays[i].want) && count("send tv/PowerToggle") == 0, what);
            if (!near(ms, delays[i].want)) printf("      %ld ms, %ld expected\n", ms, delays[i].want);
        }
        s_macros[0] = "lamp/PowerToggle Code -500 Ok";
        x_is("spk", tail ? "! lamp/PowerToggle:100 tv/PowerToggle:100 -:3000 lamp/Next:100"
                         : "lamp/PowerToggle:100 tv/PowerToggle:100 -:3000 lamp/Next:100");
        state("tv", 1);
        state("lamp", 0);
        go("X");
        run_out();
        check(near(gap("send lamp/Ok", "send lamp/Next"), 3200), "after a macro that was sent they stay");
        x_is("spk", tail ? "! lamp/PowerToggle:100 -:3000 lamp/Next:100" : "lamp/PowerToggle:100 -:3000 lamp/Next:100");
        state("lamp", 1);
        go("X");
        run_out();
        check_sends("send lamp/Next", "a macro is left out as a whole");
        check(at("send lamp/Next") < 60, "with the Delay after it");
        s_macros[0] = NULL;
    }

    /* the user has just switched it on: a remote's key, REST, MQTT */
    for (int k = 0; k < 3; k++) {
        x_is("tv", "tv/Hdmi1:100");
        run_ms(1);
        device_state_command("tv", NULL, SR_CMD_ON, 0, 0);
        state("tv", 1);
        run_ms(k == 1 ? 5000 : 995);
        long t0 = (long)(s_now_ms - s_t0);
        if (k == 2) {
            check(orch_switch_activity("X", 1, js, sizeof(js)) == 0 && strstr(js, "\"Warmup delay 2100ms\""),
                  "the dry run says so");
            continue;
        }
        go("X");
        run_out();
        check(count("send tv/PowerToggle") == 0 && near(at("send tv/Hdmi1") - t0, k ? 0 : 2100),
              k ? "it is up when its warm-up is over" : "a device switched on 1 s ago: what is left of its delay and warm-up");
    }
    for (int tail = 0; tail < 2; tail++) {
        x_is("spk", tail ? "! tv/PowerToggle:100 -:1000 -:2000 tv/Hdmi1:100" : "tv/PowerToggle:100 -:1000 -:2000 tv/Hdmi1:100");
        run_ms(1);
        device_state_command("tv", NULL, SR_CMD_ON, 0, 0);
        state("tv", 1);
        run_ms(1495);
        long t0 = (long)(s_now_ms - s_t0);
        go("X");
        run_out();
        check(count("send tv/PowerToggle") == 0 && near(at("send tv/Hdmi1") - t0, 1600),
              tail ? "the rest of the Delay steps after the power on (tail)" : "the rest of the Delay steps after the power on");
    }
    /* what is left of all of them, for any device switched on just now, with a state source or without */
    static const char *const both = "lamp/PowerToggle:100 -:500 tv/PowerToggle:100 -:3000 lamp/Next:100";
    for (int tail = 0; tail < 2; tail++) {
        char spec[128];
        snprintf(spec, sizeof(spec), "%s%s", tail ? "! " : "", both);
        x_is("spk", spec);
        run_ms(1);
        device_state_command("lamp", NULL, SR_CMD_ON, 0, 0);
        state("lamp", 1);
        state("tv", 1);
        run_ms(990);
        long t0 = (long)(s_now_ms - s_t0);
        go("X");
        run_out();
        check_sends("send lamp/Next", "both are on");
        check(near(at("send lamp/Next") - t0, 2700), tail ? "a key 1 s before the start: the rest of both Delay steps (tail)"
                                                         : "a key 1 s before the start: the rest of both Delay steps");
        for (int known = 0; known < 2; known++) {
            x_is("lamp tv", tail ? "! lamp/PowerToggle:100 tv/PowerToggle:100 -:3000 lamp/Next:100"
                                 : "lamp/PowerToggle:100 tv/PowerToggle:100 -:3000 lamp/Next:100");
            s_xy[1] = s_xy[0];
            s_xy[1].id = "Y";
            state("tv", 1);
            if (known) state("lamp", 0);
            go("Y");
            run_to("send lamp/PowerToggle");
            if (known) state("lamp", 1);
            run_ms(600);
            go("X");
            run_out();
            check(count("send lamp/PowerToggle") == 1 && near(gap("send lamp/PowerToggle", "send lamp/Next"), tail ? 3600 : 3200),
                  known ? "a switch that takes over keeps the wait of what the first one switched on"
                        : "also of a device without a state source");
        }
    }
    x_is("spk", "! tv/PowerToggle:100 -:3000 lamp/PowerToggle:100 lamp/Next:100");
    state("lamp", 1);
    state("tv", 0);
    device_state_command("tv", NULL, SR_CMD_ON, 0, 0);
    state("tv", 1);
    run_ms(495);
    long t0 = (long)(s_now_ms - s_t0);
    go("X");
    run_ms(1000);
    device_state_command("amp", NULL, SR_CMD_ON, 0, 0);
    run_out();
    check(near(at("send lamp/Next") - t0, 3200), "a key while a tail waits: the waits after it too, not later than planned");
    x_is("spk", "-:2000 lamp/Next:100");
    s_xy[1].devs = "amp";
    from("Y");
    state("amp", 0);
    t0 = (long)(s_now_ms - s_t0);
    go("X");
    run_out();
    check(count("send amp/PowerToggle") == 0 && near(at("send lamp/Next") - t0, 2000),
          "the Delay a start sequence begins with does not go with a power off");
    x_is("spk tv amp", "! -:500 amp/PowerToggle:100 lamp/PowerToggle:100 lamp/Next:100");
    s_xy[1].devs = "spk";
    s_xy[1].stop = "menu/Up:300 -:3000";
    from("Y");
    state("tv", 0);
    state("amp", 1);
    state("lamp", 1);
    run_ms(1);
    device_state_command("tv", NULL, SR_CMD_ON, 0, 0);
    state("tv", 1);
    run_ms(99);
    t0 = (long)(s_now_ms - s_t0);
    go("X");
    run_out();
    check(near(at("send lamp/Next") - t0, 6995), "two steps of a tail left out one after the other: not later than planned");
    s_xy[1].stop = "";
    x_is("spk", "! tv/PowerToggle:100 -:3000 lamp/PowerToggle:100 -:500 amp/PowerToggle:100 -:500 lamp/Next:100");
    state("tv", 0);
    state("amp", 1);
    state("lamp", 1);
    device_state_command("tv", NULL, SR_CMD_ON, 0, 0);
    state("tv", 1);
    run_ms(1995);
    t0 = (long)(s_now_ms - s_t0);
    go("X");
    run_ms(500);
    device_state_command("spk", NULL, SR_CMD_ON, 0, 0);
    run_out();
    check(near(at("send lamp/Next") - t0, 4300), "nor when a key comes after the first of them has saved time");
    x_is("tv lamp", "tv/Hdmi1:100"); /* the lamp, which is on, has no warm-up of its own */
    s_xy[1].devs = "tv";
    s_xy[1].start = "";
    state("lamp", 1);
    go("Y");
    run_to("send tv/PowerToggle");
    go("X");
    run_out();
    check(near(gap("send tv/PowerToggle", "send tv/Hdmi1"), 3200), "a switch that takes over: the rest of the warm-up and the delay before it");
    x_is("tv amp lamp", "tv/Hdmi1:100");
    state("amp", 1);
    go("Y");
    run_to("send tv/PowerToggle");
    go("X");
    run_out();
    check(count("send lamp/PowerToggle") == 1 && near(gap("send tv/PowerToggle", "send tv/Hdmi1"), 3300), "also when another device is switched on");
    x_is("tv", "tv/Hdmi1:100");
    s_xy[1].devs = "tv amp";
    s_xy[1].start = "-:3000";
    state("amp", 0);
    go("Y");
    run_to("send tv/PowerToggle");
    go("X");
    run_out();
    check(count("send amp/PowerToggle") == 0 && near(gap("send tv/PowerToggle", "send tv/Hdmi1"), 3200), "and when a power off before it is left out");
    s_xy[1].start = "";
    x_is("spk", "tv/PowerToggle:100 -:3000 lamp/Next:100");
    s_xy[1].devs = "amp";
    s_xy[1].start = s_xy[1].stop = "";
    from("Y");
    state("tv", 1);
    go("X");
    run_out();
    check(near(gap("send amp/PowerToggle", "send lamp/Next"), 100), "a power off before the start sequence keeps none of its waits");
    s_macros[0] = "tv/PowerToggle Code -1500 Ok";
    x_is("tv", "tv/Hdmi1:100");
    s_xy[1].devs = "tv spk";
    s_xy[1].start = "tv/Hdmi2:100";
    state("tv", 0);
    go("X");
    run_to("send tv/Code");
    state("tv", 1);
    run_to("send tv/Ok");
    run_ms(200);
    dev_says("tv", 1, "");
    device_view_t seen;
    device_state_view("tv", &seen);
    check(seen.on_ms == (long long)(s_t0 + (uint64_t)at("send tv/Ok")), "a power on that is a macro: on from its last key");
    s_macros[0] = NULL;
    x_is("tv lamp", "lamp/Next:100");
    s_xy[1].devs = "tv";
    s_xy[1].start = "tv/Hdmi2:100";
    run_ms(1);
    device_state_command("tv", NULL, SR_CMD_ON, 0, 0);
    state("tv", 1);
    t0 = (long)(s_now_ms - s_t0);
    go("X");
    run_to("send lamp/PowerToggle");
    dev_silent();
    go("Y");
    run_out();
    check(count("send tv/PowerToggle") == 0 && near(at("send tv/Hdmi2") - t0, 3195), "a switch that takes over waits for it too");

    /* the warm-up of the others */
    x_is("tv dumb", "tv/Hdmi1:100");
    state("tv", 1);
    t0 = (long)(s_now_ms - s_t0);
    go("X");
    run_out();
    check(near(at("send tv/Hdmi1") - t0, 2000), "a device with a warm-up and no power command keeps its wait");
    x_is("tv amp", "amp/Tuner:100");
    state("tv", 1);
    orch_device_power_info_t info;
    orch_power_device("amp", 1, 0, &info, NULL);
    run_to("send amp/PowerToggle");
    go("X");
    run_out();
    check(near(gap("send amp/PowerToggle", "send amp/Tuner"), 1700) && count("send amp/PowerToggle") == 1,
          "the rest of the warm-up of a device that a device-power job switched on");
    /* a device-power job that a cancel cuts, the start 0.5 s after its command: as after a key, all
     * Delay steps count */
    static const struct { const char *dev, *cmd, *spec; long want; const char *what; } cut[] = {
        {"lamp", "send lamp/PowerToggle", "tv/PowerToggle:100 lamp/PowerToggle:100 -:3000 lamp/Next:100", 3100,
         "a job cancelled after its power command: the rest of the Delay steps"},
        {"lamp", "send lamp/PowerToggle", "! tv/PowerToggle:100 lamp/PowerToggle:100 -:3000 lamp/Next:100", 3100, "the same on a tail"},
        {"amp", "send amp/PowerToggle", "tv/PowerToggle:100 -:1000 amp/Tuner:100", 1600, "and of its warm-up, not later than planned"},
    };
    for (int i = 0; i < N(cut); i++) {
        for (int source = 0; source < 2; source++) {
            char next[40];
            snprintf(next, sizeof(next), "send %s", i == 2 ? "amp/Tuner" : "lamp/Next");
            x_is("spk", cut[i].spec);
            state("tv", 1);
            if (source) state(cut[i].dev, 0);
            orch_power_device(cut[i].dev, 1, 0, &info, NULL);
            run_to(cut[i].cmd);
            run_ms(50);
            orch_cancel();
            if (source) state(cut[i].dev, 1);
            run_ms(source ? 445 : 450);
            go("X");
            run_out();
            check(count(cut[i].cmd) == 1 && count("send tv/PowerToggle") == 0 && near(gap(cut[i].cmd, next), cut[i].want), cut[i].what);
        }
    }
    s_macros[0] = "tv/PowerToggle Code -500 Ok";
    x_is("tv amp", "tv/Hdmi1:100");
    state("amp", 1);
    go("X");
    run_out();
    check(near(gap("send tv/Ok", "send tv/Hdmi1"), 3200), "a power on that is a macro, the other device was on: its own warm-up");
    s_macros[0] = NULL;

    tv_power_is("PowerOn");
    printf("[-] 20. a wake key\n");
    x_is("wake", "wake/Next:100");
    state("wake", 1);
    t0 = (long)(s_now_ms - s_t0);
    go("X");
    run_out();
    if (ORCH_SKIP_DISCRETE) {
        check_sends("send wake/Next", "a key that is the device's power on: left out as a discrete one");
        check(at("send wake/Next") - t0 < 60 && count("skipped wake/Home: already on") == 2, "without its warm-up");
    } else {
        check_sends("send wake/Home | send wake/Home | send wake/Next", "a key that is the device's power on: always sent");
        check(near(at("send wake/Next") - t0, 800) && count("skipped *") == 0, "without its warm-up");
    }
    x_is("wake", "wake/Next:100");
    state("wake", 0);
    go("X");
    run_out();
    check_sends("send wake/Home | send wake/Home | send wake/Next", "a device that is off gets it");
    x_is("wake", "wake/Home:100");
    state("wake", 1);
    go("X");
    run_out();
    check_sends(ORCH_SKIP_DISCRETE ? "send wake/Home" : "send wake/Home | send wake/Home | send wake/Home",
                "the same key in the activity's own sequence is a key like any other");

    printf("[-] 20. a macro that selects an input, or powers a device\n");
    s_tv_inputs = cJSON_Parse("[{\"name\":\"Hdmi1\",\"command\":\"Hdmi1\"},{\"name\":\"Hdmi2\",\"command\":\"Hdmi2\"},"
                              "{\"name\":\"Game\",\"command\":\"ToGame\"}]");
    s_macros[0] = "tv/ToGame Source -100 Ok";
    x_is("spk", "tv/ToGame:100");
    s_xy[1].devs = "spk";
    s_xy[1].start = "tv/Hdmi1:100";
    state_input("tv", 1, "Hdmi1");
    go("X");
    run_out();
    check_sends("send tv/Source | send tv/Ok", "the macro goes out");
    check(s_dev[dev_at("tv")].rule.input.want == sr_input_key("Game"), "as a command that leads to the input Game");
    state_input("tv", 1, "Hdmi1"); /* not polled since: still the old one */
    go("Y");
    run_out();
    check(count("send tv/Hdmi1") == 1, "the old input from before it leaves nothing out");
    x_is("spk", "tv/ToGame:100=8000");
    state_input("tv", 1, "Hdmi1");
    go("X");
    run_to("send tv/Ok");
    state_input("tv", 1, "Game");
    run_out();
    check(count("verdict verified") == 1, "verified: the state shows the input after its last key");

    s_macros[1] = "tv/PowerOn Code -1000 Ok";
    x_is("spk", "tv/PowerOn:100=8000 lamp/Next:100");
    state("tv", 0);
    go("X");
    run_to("send tv/Code");
    state("tv", 1);
    run_out();
    check(near(gap("send tv/Ok", "send lamp/Next"), 100) && count("verdict verified") == 1,
          "a power on that is a macro: an on between its keys is no older than the macro");
    x_is("spk", "tv/PowerOn:100=8000 lamp/Next:100");
    state("tv", 0);
    go("X");
    run_to("send tv/Ok");
    check(near(gap("send tv/Code", "send tv/Ok"), 1000) && count("verdict *") == 0, "only its last key waits for the state");
    run_ms(500);
    state("tv", 1);
    run_out();
    check(gap("send tv/Ok", "send lamp/Next") >= 500 && count("verdict verified") == 1, "which comes after it");
    check(count("verdict *") == 1, "and only its event waits for the verdict");

    printf("[-] 20. a verified macro that failed is sent again as a whole\n");
    for (int tail = 0; tail < 2; tail++) {
        x_is("spk", tail ? "! tv/PowerOn:100=2000r lamp/Next:100" : "tv/PowerOn:100=2000r lamp/Next:100");
        state("tv", 0);
        go("X");
        run_to("send tv/Ok");
        state("tv", 0);
        run_to("send tv/Code");
        check(near((long)(s_now_ms - s_t0) - at("send tv/Ok"), 2000 + ORCH_RETRY_PAUSE_MS),
              "after its time and the pause");
        check(s_dev[dev_at("tv")].rule.power.ms == (long long)s_now_ms, "the device state counts from its first key of this time");
        run_ms(300);
        state("tv", 1);
        run_out();
        check_sends("send tv/Code | send tv/Ok | send tv/Code | send tv/Ok | send lamp/Next",
                    tail ? "all its keys (tail)" : "all its keys, once");
        check(count("verdict verified") == 1, "an on after the first key of the second time counts");
    }
    x_is("spk", "tv/PowerOn:100=2000q lamp/Next:100");
    state("tv", 0);
    go("X");
    run_to("send tv/Ok");
    state("tv", 0);
    run_ms(2500);
    check(orch_step_answer("X", (int)g_wait.i + 1, ORCH_ANSWER_RETRY) == 0, "the question is there");
    run_to("send tv/Code");
    check(s_dev[dev_at("tv")].rule.power.ms == (long long)s_now_ms, "asked for by the user: from its first key too");
    run_to("send tv/Ok");
    state("tv", 0);
    run_ms(2500);
    orch_step_answer("X", (int)g_wait.i + 1, ORCH_ANSWER_RETRY);
    run_to("send tv/Code");
    check(s_dev[dev_at("tv")].rule.power.ms == (long long)s_now_ms, "also the next time");
    run_to("send tv/Ok");
    state("tv", 1);
    run_out();
    check_sends("send tv/Code | send tv/Ok | send tv/Code | send tv/Ok | send tv/Code | send tv/Ok | send lamp/Next",
                "also when the user asks for it, twice");
    s_macros[0] = s_macros[1] = NULL;

    printf("[-] 20. a toggle is never sent again on a state that does not count\n");
    x_is("spk", "lamp/PowerToggle:100=5000r lamp/Next:100");
    state("lamp", 0);
    go("X");
    run_to("send lamp/PowerToggle");
    state("lamp", 0);
    run_out();
    check_sends("send lamp/PowerToggle | send lamp/Next", "an off that is set aside: once, although the step has failed");
    check(count("verdict failed (the device state says off)") == 1, "it has");
    x_is("spk", "lamp/PowerToggle:100=5000r lamp/Next:100");
    state("lamp", 0);
    go("X");
    run_out();
    check_sends("send lamp/PowerToggle | send lamp/Next", "nor on an off from before it");
    x_is("spk", "lamp/PowerToggle:100=50000r lamp/Next:100");
    state("lamp", 0);
    go("X");
    run_to("send lamp/PowerToggle");
    state("lamp", 0);
    run_out();
    check(count("send lamp/PowerToggle") == 2, "an off that has counted for a while: it did not switch, once more");
    x_is("lamp", "lamp/Next:100");
    state("lamp", 0);
    go("X");
    run_out();
    run_ms(1000);
    go("-1");
    run_out();
    state("lamp", 1); /* read between the two, comes now */
    run_ms(5000);
    go("X");
    run_out();
    check(count("send lamp/PowerToggle") == 3, "on, off, a late on from between them: the next start switches it on");

    printf("[-] 20. a command that failed\n");
    for (int k = 0; k < 2; k++) {
        from("A");
        state("tv", 1);
        s_late = 1;
        go("-1");
        run_to("send tv/PowerOff");
        s_late = 0;
        late(s_late_token, k ? "skipped" : "failed");
        run_out();
        check((s_dev[dev_at("tv")].rule.power.want == SR_OFF) == !k,
              k ? "one that was skipped never went out: it does not count"
                : "one that failed on the way may have arrived: it counts");
        if (k) continue;
        state("tv", 1);
        go("A");
        run_out();
        check(count("send tv/PowerOn") == 1, "a Power Off whose answer was lost, the old on, a start: the TV is powered on");
    }

    printf("[-] 20. rules of their own\n");
    ha_send_ctx_t ctx;
    cancel_after("C", "M", "send amp/PowerToggle");
    go("A");
    run_to("send tv/PowerOn");
    ha_ctx_init(&ctx, HA_ORIGIN_REPAIR);
    ha_send_ctx_t *prev = ha_ctx_push(&ctx);
    orch_help_answer("amp", "PowerToggle", 1);
    ha_ctx_pop(prev);
    s_now_ms += STATE_RULE_ASIDE_MS;
    dev_says("amp", 0, "");
    run_out();
    check(count("send amp/PowerToggle") == 2, "somebody said the amp is on, its state says off: the toggle goes out");

    tv_power_is("PowerToggle");
    from("X");
    s_xy[0].devs = "spk";
    s_xy[0].stop = "tv/PowerToggle:100";
    s_xy[1].devs = "amp lamp";
    s_xy[1].start = "";
    state("tv", 0);
    go("Y");
    run_to("send amp/PowerToggle");
    check(count("skipped tv/PowerToggle: already off") == 1, "a stop step that the state leaves out");
    state("tv", 1);
    go("M");
    run_out();
    check(count("send tv/PowerToggle") == 0, "is done for the switch that takes over");
    s_xy[0].stop = "";

    printf("[-] 20. the dry run\n");
    x_is("spk", "tv/PowerToggle:100 -:3000 lamp/PowerToggle:100 -:2000 lamp/Next:100");
    state("tv", 1);
    state("lamp", 0);
    orch_switch_activity("X", 1, js, sizeof(js));
    check(json_count(js, "\"notSent\":\"already on\"") == 2 && json_count(js, "\"delayMs\":2000") == 1,
          "the Delay steps that go with a step say so too, the others do not");
    x_is("spk", "lamp/PowerToggle:100 tv/PowerToggle:100 -:3000 lamp/Next:100");
    state("tv", 1);
    state("lamp", 0);
    orch_switch_activity("X", 1, js, sizeof(js));
    check(json_count(js, "notSent") == 1, "nor a Delay after a step that would be sent");
    for (int k = 0; k < 2; k++) {
        x_is("spk", "tv/PowerToggle:100 -:3000 tv/Hdmi1:100");
        s_xy[1].devs = "spk";
        s_xy[1].stop = "lamp/Next:2000";
        if (k) from("Y");
        run_ms(1);
        device_state_command("tv", NULL, SR_CMD_ON, 0, 0);
        state("tv", 1);
        run_ms(k ? 995 : 5);
        orch_switch_activity("X", 1, js, sizeof(js));
        check(strstr(js, k ? "Delay 2100ms\"" : "Delay 3000ms\"") != NULL,
              k ? "what is left of a Delay when it would be due" : "a Delay does not get longer");
    }
    s_xy[1].stop = "";
    x_is("tv amp", "");
    state("tv", 1);
    orch_switch_activity("X", 1, js, sizeof(js));
    check(json_count(js, "notSent") == 1 && strstr(js, "\"Warmup delay 1500ms\"") && strstr(js, "\"delayMs\":1500"),
          "the warm-up as long as it would be");
    state("amp", 1);
    orch_switch_activity("X", 1, js, sizeof(js));
    check(json_count(js, "notSent") == 3, "and none when every device is on");
    tv_power_is("PowerOn");
    cJSON_Delete(s_tv_inputs);
    s_tv_inputs = NULL;
}

/* ---- 21: against the plan with nothing left out --------------------------------------------------- */
/* Every round: devices that are on or off, some with a state source; a key that switches one on, or the
 * activity Y, running or on its way; then X. From there on two processes go on from the same moment: one as
 * it is, one whose plan leaves nothing out. */
#define RANDOM_ROUNDS 2500
#define SENT_MAX 48
typedef struct {
    char dev[8], cmd[12];
    long long ms;
    int power; /* a power on */
    int on;    /* and it was not on */
} sent_t;
typedef struct {
    sent_t s[SENT_MAX];
    int n;
} sent_list_t;
static int s_random;
static sent_list_t s_sent;
static struct { int source, on; long long says_ms; } s_real[3]; /* the devices, as they are */
static const char *const s_real_id[3] = {"tv", "amp", "lamp"};
static int s_lag; /* how long their sources take */

static void random_sent(const char *device, const char *command) {
    if (!s_random || s_sent.n == SENT_MAX) return;
    int does = g_ha_ctx ? g_ha_ctx->does : SR_CMD_NONE;
    int on = strcmp(command, "PowerOn") == 0 || does == SR_CMD_ON, off = strcmp(command, "PowerOff") == 0 || does == SR_CMD_OFF;
    sent_t *s = &s_sent.s[s_sent.n++];
    snprintf(s->dev, sizeof(s->dev), "%s", device);
    snprintf(s->cmd, sizeof(s->cmd), "%s", command);
    s->ms = (long long)s_now_ms;
    s->on = s->power = on;
    for (int i = 0; i < 3; i++) {
        if (strcmp(s_real_id[i], device) != 0 || !(on || off)) continue;
        if (on && s_real[i].source && s_real[i].on && !s_real[i].says_ms) { /* it was on, and its source says so */
            s->on = 0;
            continue;
        }
        s_real[i].on = on;
        s_real[i].says_ms = (long long)s_now_ms + s_lag;
    }
}
/* for ms, or to the end (ms 0), from one move to the next */
static void random_run(int ms) {
    uint64_t end = ms ? s_now_ms + (uint64_t)ms : UINT64_MAX;
    for (int i = 0; i < 20000 && s_now_ms < end && (ms || busy_or_sending()); i++) {
        for (int d = 0; d < 3; d++) {
            if (!s_real[d].source || !s_real[d].says_ms || s_real[d].says_ms > (long long)s_now_ms) continue;
            s_real[d].says_ms = 0;
            dev_says(s_real_id[d], s_real[d].on, "");
        }
        orch_tick();
        queue_lock();
        uint64_t next = next_move_ms(s_now_ms);
        queue_unlock();
        if (!next || next > end) next = end == UINT64_MAX ? s_now_ms + 1 : end;
        for (int d = 0; d < 3; d++)
            if (s_real[d].source && s_real[d].says_ms && (uint64_t)s_real[d].says_ms < next) next = (uint64_t)s_real[d].says_ms;
        if (next > s_now_ms) s_now_ms = next;
    }
}

static uint32_t s_seed;
static int rnd(int n) { /* 0 to n - 1 */
    s_seed ^= s_seed << 13;
    s_seed ^= s_seed >> 17;
    s_seed ^= s_seed << 5;
    return (int)(s_seed % (uint32_t)n);
}
/* a sequence: power commands (each device once), Delay steps, other commands, all with names of their own */
static void random_spec(char *out, size_t len, int power, int marker, int *name) {
    static const int delays[] = {100, 500, 1000, 2000, 3000};
    int done[3] = {0}, n = rnd(8), mark = marker && rnd(5) < 2 ? rnd(n + 1) : -1;
    size_t l = 0;
    out[0] = '\0';
    for (int i = 0; i <= n; i++) {
        int d = rnd(3), what = rnd(10);
        if (i == mark) l += (size_t)snprintf(out + l, len - l, "! ");
        if (i == n) break;
        if (what < 4 && power && !done[d]) {
            done[d] = 1;
            l += (size_t)snprintf(out + l, len - l, "%s/%s:%d ", s_real_id[d], d ? "PowerToggle" : "PowerOn", 100);
        } else if (what < 7) {
            l += (size_t)snprintf(out + l, len - l, "-:%d ", delays[rnd(N(delays))]);
        } else {
            l += (size_t)snprintf(out + l, len - l, "%s/N%d:%d ", s_real_id[d], ++*name, rnd(2) ? 100 : 300);
        }
    }
}
static void random_devs(char *out, size_t len) {
    size_t l = (size_t)snprintf(out, len, "spk");
    for (int d = 0; d < 3; d++)
        if (rnd(2)) l += (size_t)snprintf(out + l, len - l, " %s", s_real_id[d]);
}

/* How much of the warm-up between dev's power on (or the start) and the command cmd is for other devices only:
 * that of a device left out is not waited for */
static long long others_warm_up(const char *dev, const char *cmd) {
    long long all = 0, own = 0;
    int tail = -1;
    for (size_t b = 0; b < g_bg_len; b++)
        if (strcmp(g_bg_queue[b].step.command_name, cmd) == 0) tail = g_bg_queue[b].anchor_step == 1 ? 1 : 4;
    for (size_t i = 0; i < g_queue_len; i++) {
        const orch_step_t *q = &g_queue[i];
        if (strcmp(q->command_name, cmd) == 0 || (tail == 1 && q->type == STEP_ACT_STOP_SWITCHED)) break;
        int its = strcmp(q->power_dev, dev) == 0 && q->power_dir == ORCH_DIR_ON;
        if (its && q->warm_ms) own = q->warm_ms;
        if (its && !q->warm_ms && all) return 0; /* switched on after it, by the start sequence */
        if (!q->warmup) continue;
        all = q->plan_ms;
        if (q->warm_ms > own) own = q->warm_ms;
    }
    if (tail == 4)
        for (size_t b = 0; b < g_bg_len && strcmp(g_bg_queue[b].step.command_name, cmd) != 0; b++)
            if (g_bg_queue[b].step.power_dir == ORCH_DIR_ON && strcmp(g_bg_queue[b].step.power_dev, dev) == 0) return 0;
    return all > own ? all - own : 0;
}

/* When dev's last power on went out; any: also one to a device that was on. *n: how many went out. */
static long long last_on(const sent_list_t *l, int before, const char *dev, int any, int *n) {
    long long ms = 0;
    for (int i = *n = 0; i < before; i++) {
        if (!l->s[i].power || strcmp(l->s[i].dev, dev) != 0) continue;
        ++*n;
        if (any || l->s[i].on) ms = l->s[i].ms;
    }
    return ms;
}

static void t_random(void) {
    printf("[-] 21. %d random sequences against the plan with nothing left out\n", RANDOM_ROUNDS);
    fflush(stdout);
    int out_fd = dup(STDOUT_FILENO), null_fd = open("/dev/null", O_WRONLY);
    int early = 0, late_n = 0, more = 0, rested = 0, faster = 0, broken = 0;
    for (int r = 0; r < RANDOM_ROUNDS; r++) {
        s_seed = 2463534242u + (uint32_t)r * 7919u;
        for (int i = 0; i < 5; i++) rnd(2);
        char xs[256], ys[256], ye[256], xd[32], yd[32], note[64] = "";
        int name = 0, how = rnd(4), key = rnd(3) ? rnd(3) : -1, macro = rnd(4) == 0;
        fflush(stdout);
        dup2(null_fd, STDOUT_FILENO);
        s_random = 0;
        from("-1"); /* what the round before left */
        random_spec(xs, sizeof(xs), 1, 1, &name);
        random_spec(ys, sizeof(ys), 1, 1, &name);
        random_spec(ye, sizeof(ye), 0, 1, &name);
        random_devs(xd, sizeof(xd));
        random_devs(yd, sizeof(yd));
        s_xy[0].devs = xd;
        s_xy[0].start = xs;
        s_xy[0].stop = "";
        s_xy[1].devs = yd;
        s_xy[1].start = ys;
        s_xy[1].stop = ye;
        s_macros[0] = macro ? "tv/PowerOn Code -500 Ok" : NULL;
        from(how == 1 ? "Y" : "-1");
        s_lag = 100 + rnd(3000);
        s_sent.n = 0;
        s_random = 1;
        run_ms(1);
        for (int d = 0; d < 3; d++) {
            s_real[d].source = rnd(4) != 0;
            s_real[d].on = rnd(4) != 0;
            s_real[d].says_ms = 0;
            if (s_real[d].source) dev_says(s_real_id[d], s_real[d].on, "");
        }
        run_ms(5);
        if (key >= 0) { /* switched on up to 3 s before, with a key of a remote */
            int job = rnd(3) == 0; /* or a device-power job that is cancelled */
            if (job) {
                orch_device_power_info_t info;
                orch_power_device(s_real_id[key], 1, 0, &info, NULL);
            } else {
                device_state_command(s_real_id[key], NULL, SR_CMD_ON, 0, 0);
                random_sent(s_real_id[key], "PowerOn");
            }
            random_run(1 + rnd(3000));
            if (job) orch_cancel();
            snprintf(note, sizeof(note), "%s %s", job ? "job" : "key", s_real_id[key]);
        }
        if (how >= 2) {
            go("Y");
            random_run(1 + rnd(6000));
        }
        long long t_go = (long long)s_now_ms;
        go("X");

        int before = s_sent.n, fds[2], got = 0;
        static sent_list_t plan;
        plan.n = 0;
        fflush(stdout);
        pid_t pid = pipe(fds) == 0 ? fork() : -1;
        if (pid == 0) { /* nothing is left out */
            for (size_t i = 0; i < g_queue_len; i++) g_queue[i].skip = ORCH_SKIP_NO;
            for (size_t b = 0; b < g_bg_len; b++) g_bg_queue[b].step.skip = ORCH_SKIP_NO;
            random_run(0);
            _exit(write(fds[1], &s_sent, sizeof(s_sent)) == (ssize_t)sizeof(s_sent) ? 0 : 1);
        }
        if (pid > 0) {
            close(fds[1]);
            while (got < (int)sizeof(plan)) {
                ssize_t k = read(fds[0], (char *)&plan + got, sizeof(plan) - (size_t)got);
                if (k <= 0) break;
                got += (int)k;
            }
            close(fds[0]);
            waitpid(pid, NULL, 0);
        }
        static long long warm[SENT_MAX]; /* from the plan, before the run changes it */
        for (int i = before; i < plan.n; i++) warm[i] = others_warm_up(plan.s[i].dev, plan.s[i].cmd);
        random_run(0);
        fflush(stdout);
        dup2(out_fd, STDOUT_FILENO);
        if (got != (int)sizeof(plan) || plan.n == SENT_MAX || s_sent.n == SENT_MAX) broken++;
        int p = before;
        for (int i = before; i < s_sent.n; i++) {
            const sent_t *s = &s_sent.s[i];
            if (s->cmd[0] != 'N') continue;
            for (p = before; p < plan.n && strcmp(plan.s[p].cmd, s->cmd) != 0; p++) {}
            if (p >= plan.n) {
                more++;
                continue;
            }
            int on_n, plan_n;
            long long planned = plan.s[p].ms, on = last_on(&s_sent, i, s->dev, 0, &on_n), on_plan = last_on(&plan, p, s->dev, 1, &plan_n);
            long long waits = planned - (on_plan > t_go ? on_plan : t_go) - warm[p];
            int bad = s->ms > planned + 5;
            late_n += bad;
            faster += s->ms + 100 < planned;
            /* a tail of Y and the start of X: their order can change (more power ons before it, each key
             * of a macro is one), that is no wait */
            if (on >= t_go && on_n > plan_n) on = 0;
            if (on) {
                rested += s->ms + 100 < planned && s->ms > t_go + 100 && s->ms < on + waits + 100;
                if (s->ms < on + waits - 5) early++, bad = 1;
            }
            if (bad && early + late_n <= 5)
                printf("      round %d (%s%s%s): X [%s] %s; Y [%s] %s; stop %s: %s/%s at %lld, planned %lld, on at %lld, waits %lld\n",
                       r, note, how == 1 ? " in Y" : how > 1 ? " takes Y over" : "", macro ? " macro" : "", xd, xs, yd, ys, ye,
                       s->dev, s->cmd, s->ms - t_go, planned - t_go, on ? on - t_go : -999999, waits);
        }
        s_random = 0;
    }
    close(out_fd);
    close(null_fd);
    s_macros[0] = NULL;
    s_xy[1].devs = "spk";
    s_xy[1].start = s_xy[1].stop = "";
    check(broken == 0, "every round has both of its runs");
    check(early == 0, "no command goes out before its device had the waits of the plan since its last power on");
    check(late_n == 0 && more == 0, "none later than without the device state, and none that the plan does not have");
    check(faster > 200 && rested > 40, "many go out earlier, and many of those wait for a device switched on before");
    printf("      %d earlier, %d of them after a rest\n", faster, rested);
}

/* 5.3: only what a state source says agrees with a command. The lamp has a toggle and no source. */
static void t_no_source(void) {
    printf("[-] 22. a toggle device without a state source\n");
    static const struct { sr_kind_t key; int after_ms; const char *what; } keys[] = {
        {SR_CMD_TOGGLE, 1000, "a key toggled it just now: the start sends its toggle"},
        {SR_CMD_TOGGLE, STATE_RULE_ASIDE_MS + 1000, "also when an old state would count again"},
        {SR_CMD_ON, 1000, "a key switched it on just now: too"},
    };
    for (int i = 0; i < N(keys); i++) {
        x_is("spk", "lamp/PowerToggle:100 lamp/Next:100");
        device_state_command("lamp", NULL, keys[i].key, 0, 0);
        run_ms(keys[i].after_ms);
        device_view_t v;
        device_state_view("lamp", &v);
        go("X");
        run_out();
        check_sends("send lamp/PowerToggle | send lamp/Next", keys[i].what);
        check(v.power == -1 && !v.known_source && !v.until_ms && count("skipped lamp/PowerToggle: already on") == 0,
              "its state is unknown, nothing is set aside");
    }
}

/* when text was recorded for the nth time (from 0), -1: it was not */
/* A starts from PowerOff: the TV on at 0 (up at 3100), the amp at 100 (up at 1700); then to, ms later */
static void a_then(int ms, const char *to) {
    from("-1");
    go("A");
    run_to("send amp/PowerToggle");
    run_ms(ms);
    go(to);
}

static void t_warmup_off(void) {
    printf("[-] 23. a power off during a warm-up\n");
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
    check(count(off) == 2 && near(nth(off, 1) - at("send tv/PowerOn"), 3100), "its state still says on, which is set aside so soon after a command: once more, at the end");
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

/* ---- 24: a discrete command is always sent --------------------------------------------------------- */
#if !ORCH_SKIP_DISCRETE
/* X with the TV, which its state shows on, from Power Off; its power on has just gone out */
static void on_x(const char *devs, const char *start) {
    x_is(devs, start);
    state_input("tv", 1, "Hdmi1");
    go("X");
    run_to("send tv/PowerOn");
}
/* the source says off, then on, so many ms after the power on */
static void was_late(int off_ms, int on_ms) {
    run_ms(off_ms - 5);
    state("tv", 0);
    run_ms(on_ms - off_ms - 5);
    state("tv", 1);
}

static void t_discrete(void) {
    printf("[-] 24. a discrete command is always sent, only the warm-up goes\n");
    static char js[16384];
    s_tv_inputs = cJSON_Parse("[{\"name\":\"Hdmi1\",\"command\":\"Hdmi1\"},{\"name\":\"Hdmi2\",\"command\":\"Hdmi2\"}]");
    on_x("tv", "tv/Hdmi1:100");
    run_out();
    check_sends("send tv/PowerOn | send tv/Hdmi1", "a TV that is on, on its input: both go out");
    check(gap("send tv/PowerOn", "send tv/Hdmi1") <= 105 && count("skipped *") == 0, "without the warm-up");
    run_ms(500);
    snprintf(g_current_act, sizeof(g_current_act), "-1");
    set_state(ORCH_STATE_IDLE);
    rec_clear();
    go("X");
    run_out();
    check(count("send tv/PowerOn") == 1 && gap("send tv/PowerOn", "send tv/Hdmi1") <= 105,
          "a second start before the source has said anything new: the first power on has not made the state old");
    on_x("tv", "tv/Hdmi1:100");
    run_ms(20000);
    check(count("send *") == 2 && !g_early_n, "nothing more is sent");
    x_is("tv", "tv/PowerOn:100=8000 tv/Hdmi1:100");
    state("tv", 1);
    go("X");
    run_out();
    check(count("verdict verified") == 1 && gap("send tv/PowerOn", "send tv/Hdmi1") <= 105, "a verified power on of a TV that is on: no wait");
    x_is("tv amp", "");
    state("tv", 1);
    orch_switch_activity("X", 1, js, sizeof(js));
    check(json_count(js, "notSent") == 0 && strstr(js, "\"Warmup delay 1500ms\""), "the dry run: the warm-up of the other device");
    state("amp", 1);
    orch_switch_activity("X", 1, js, sizeof(js));
    check(json_count(js, "notSent") == 2 && !strstr(js, "\"delayMs\":3000"), "none when every device is on");
    x_is("tv", "tv/Hdmi1:100");
    run_ms(1);
    device_state_command("tv", NULL, SR_CMD_ON, 0, 0);
    state("tv", 1);
    run_ms(995);
    long t0 = (long)(s_now_ms - s_t0);
    go("X");
    run_out();
    check(count("send tv/PowerOn") == 1 && near(at("send tv/Hdmi1") - t0, 2100), "switched on 1 s ago by a key: the rest of its warm-up");

    x_is("tv", "tv/Hdmi1:100");
    s_xy[1].devs = "tv";
    s_xy[1].start = "tv/Hdmi2:100";
    s_xy[1].stop = "";
    state("tv", 0);
    device_state_command("tv", NULL, SR_CMD_ON, 0, 0);
    state("tv", 1);
    run_ms(995);
    t0 = (long)(s_now_ms - s_t0);
    go("X");
    run_to("send tv/PowerOn");
    go("Y");
    run_out();
    check(at("send tv/Hdmi2") - t0 >= 1990 && at("send tv/Hdmi2") - t0 < 2200, "also for a switch that takes over then");

    printf("[-] 24. a command that both power sequences name\n");
    x_is("scan", "scan/Hdmi1:100");
    state("scan", 1);
    go("X");
    run_out();
    check_sends("send scan/CheckPower | send scan/PowerOn | send scan/Hdmi1", "beside PowerOn and PowerOff it is no toggle: on, it goes out too");
    x_is("scan", "scan/Hdmi1:100");
    state("scan", 1);
    go("X");
    run_to("send scan/PowerOn");
    run_ms(495);
    state("scan", 0);
    run_ms(995);
    state("scan", 1);
    run_ms(10000);
    check(count("send scan/Hdmi1") == 2 && count("send scan/CheckPower") == 1, "a state that was late: the input goes out again, as for the TV");
    x_is("flip", "");
    state("flip", 1);
    go("X");
    run_out();
    check(count("send flip/PowerOnOff") == 0, "a toggle whose sequences have another device's PowerOn and PowerOff: on, it is left out");

    printf("[-] 24. a state that was late: off, then on within the warm-up\n");
    static const struct { int off, on, again; const char *what; } late_on[] = {
        {500, 1500, 1, "off, then on: the input goes out again"},
        {50, 200, 1, "before the first one went out, too"},
        {500, 2900, 1, "on just before the warm-up is over"},
        {500, 3200, 0, "on after it: not"},
        {3100, 3300, 0, "off and on after it: not"},
    };
    for (int i = 0; i < N(late_on); i++) {
        on_x("tv", "tv/Hdmi1:100");
        was_late(late_on[i].off, late_on[i].on);
        if (i == 0) {
            queue_lock();
            uint64_t next = next_move_ms(s_now_ms);
            queue_unlock();
            check(next && near((long)(next - s_t0) - at("send tv/PowerOn"), 3000), "the machine wakes up for it");
        }
        run_ms(10000);
        check(count("send tv/Hdmi1") == 1 + late_on[i].again && count("send tv/PowerOn") == 1, late_on[i].what);
        if (late_on[i].again) check(near(nth("send tv/Hdmi1", 1) - at("send tv/PowerOn"), 3000), "when the warm-up is over");
        check(!g_early_n && !busy_or_sending() && in("X"), "once, and the activity stays");
    }
    on_x("tv", "tv/Hdmi1:100");
    run_ms(500);
    state("tv", 0);
    run_ms(10000);
    check(count("send tv/Hdmi1") == 1, "off, and never on: not");
    on_x("tv", "tv/Hdmi1:100");
    run_ms(500);
    state("tv", 1);
    run_ms(10000);
    check(count("send tv/Hdmi1") == 1, "on once more: not");
    x_is("tv", "tv/Hdmi1:100");
    state("tv", 0);
    go("X");
    run_to("send tv/PowerOn");
    was_late(500, 1500);
    run_ms(10000);
    check(count("send tv/Hdmi1") == 1 && gap("send tv/PowerOn", "send tv/Hdmi1") >= 3000, "a TV that was off has its warm-up: not");

    printf("[-] 24. somebody else was faster\n");
    static const struct { sr_kind_t kind; const char *what; } theirs[] = {
        {SR_CMD_INPUT, "an input chosen meanwhile stays"},
        {SR_CMD_OFF, "switched off meanwhile: nothing"},
        {SR_CMD_ON, "a power on meanwhile, as somebody who looks after it: nothing"},
    };
    for (int i = 0; i < N(theirs); i++) {
        on_x("tv", "tv/Hdmi1:100");
        was_late(500, 1500);
        device_state_command("tv", NULL, theirs[i].kind, theirs[i].kind == SR_CMD_INPUT ? sr_input_key("Hdmi2") : 0, 0);
        run_ms(10000);
        check(count("send tv/Hdmi1") == 1 && !g_early_n, theirs[i].what);
    }
    on_x("tv", "tv/Hdmi1:100");
    run_ms(500);
    state("tv", 0);
    device_state_command("tv", NULL, SR_CMD_ON, 0, 0);
    run_ms(1000);
    state("tv", 1);
    run_ms(10000);
    check(count("send tv/Hdmi1") == 1 && !g_early_n, "a power on of a key while the source says off: nothing");
    for (int k = 0; k < 5; k++) {
        on_x("tv", "tv/Hdmi1:100");
        s_xy[1].devs = k == 1 ? "spk" : "tv";
        s_xy[1].start = k == 1 || k == 4 ? "" : "tv/Hdmi2:100";
        s_xy[1].stop = "";
        was_late(500, 1500);
        if (k == 2) orch_cancel();
        else go(k == 3 ? "-1" : "Y");
        run_ms(10000);
        if (k == 0) {
            check(count("send tv/Hdmi2") == 2 && count("send tv/Hdmi1") == 1 && in("Y"), "a switch to an activity with the TV: that one's input");
            check(near(nth("send tv/Hdmi2", 1) - at("send tv/PowerOn"), 3000), "when the TV is up");
        } else {
            check(count("send tv/Hdmi1") == 1 && !g_early_n, k == 1 ? "a switch to one without it: nothing" : k == 2 ? "a cancel: nothing"
                                                                          : k == 3 ? "a power off: nothing" : "to one that chooses no input: not the last one's");
        }
    }

    printf("[-] 24. while something else is sent, and other kinds of input commands\n");
    on_x("tv", "tv/Hdmi1:100 -:5000 lamp/Next:100");
    was_late(500, 1500);
    run_ms(10000);
    check(count("send tv/Hdmi1") == 2 && nth("send tv/Hdmi1", 1) >= at("send lamp/Next") + 100, "the start still runs: after its last step");
    on_x("tv", "tv/Hdmi1:100 ! -:5000 lamp/Next:100");
    was_late(500, 1500);
    run_ms(10000);
    check(count("send tv/Hdmi1") == 2 && nth("send tv/Hdmi1", 1) >= at("send lamp/Next"), "or its tail");
    on_x("tv", "tv/Hdmi1:100 -:5000 tv/Hdmi2:100");
    was_late(500, 1500);
    run_ms(10000);
    check(count("send tv/Hdmi1") == 1 && count("send tv/Hdmi2") == 1, "the start itself sends another input after the warm-up: nothing");
    on_x("tv", "! -:500 tv/Hdmi1:100");
    was_late(1000, 1500);
    run_ms(10000);
    check(count("send tv/Hdmi1") == 2, "an input of the tail");
    on_x("tv", "tv/Hdmi1:100");
    was_late(500, 1500);
    orch_device_power_info_t info;
    check(orch_power_device("amp", 1, 0, &info, NULL) == 0, "a device-power job of the amp");
    run_ms(10000);
    check(count("send tv/Hdmi1") == 2 && nth("send tv/Hdmi1", 1) >= at("send amp/PowerToggle") + 1500, "goes first");
    s_macros[0] = "tv/Hdmi1 Source -300 Ok";
    on_x("tv", "tv/Hdmi1:100");
    was_late(500, 1500);
    run_ms(10000);
    s_macros[0] = NULL;
    check_sends("send tv/PowerOn | send tv/Source | send tv/Ok | send tv/Source | send tv/Ok", "a macro that selects it: all its keys");
    check(nth("send tv/Ok", 1) - nth("send tv/Source", 1) >= 300, "with its own delay");
    s_macros[0] = "tv/PowerOn Code -500 Ok";
    x_is("tv", "tv/Hdmi1:100");
    state("tv", 1);
    go("X");
    run_to("send tv/Code");
    was_late(1000, 1500);
    run_ms(10000);
    s_macros[0] = NULL;
    check(count("send tv/Hdmi1") == 2 && count("send tv/Code") == 1, "a power on that is a macro");

    printf("[-] 24. an input that is reached through a menu\n");
    cJSON *direct = s_tv_inputs;
    s_tv_inputs = s_inputs;
    static const struct { const char *before, *after, *sends, *what; } walks[] = {
        {"", "", "send tv/PowerOn | send tv/Source | send tv/Down | send tv/Down | send tv/Ok | "
                 "send tv/Source | send tv/Down | send tv/Down | send tv/Ok", "no input known: the walk once more"},
        {"", "Three", "send tv/PowerOn | send tv/Source | send tv/Down | send tv/Down | send tv/Ok", "it is on that input: nothing"},
        {"One", "Two", "send tv/PowerOn | send tv/Source | send tv/Down | send tv/Down | send tv/Ok | "
                       "send tv/Source | send tv/Down | send tv/Ok", "it came up on another one: the walk from there"},
        {"One", "Four", "send tv/PowerOn | send tv/Source | send tv/Down | send tv/Down | send tv/Ok | "
                        "send tv/Source | send tv/Down | send tv/Down | send tv/Ok", "on one that the list does not have: the walk once more"},
    };
    for (int i = 0; i < N(walks); i++) {
        x_is("tv", "");
        s_x_input = "Three";
        state_input("tv", 1, walks[i].before);
        go("X");
        run_to("send tv/Ok");
        s_position = 2;
        run_ms(200);
        state("tv", 0);
        run_ms(200);
        state_input("tv", 1, walks[i].after);
        run_ms(10000);
        check_sends(walks[i].sends, walks[i].what);
        s_position = 0;
    }
    x_is("amp tv", "");
    s_x_input = "Three";
    state_input("tv", 1, "One");
    go("X");
    run_to("send amp/PowerToggle");
    state_input("tv", 1, "Three");
    run_to("send tv/PowerOn");
    run_ms(2000);
    check(count("send tv/Source") == 0, "somebody chose it just before: left out");
    state("tv", 0);
    run_ms(200);
    state_input("tv", 1, "Two");
    run_ms(10000);
    check_sends("send amp/PowerToggle | send tv/PowerOn | send tv/Source | send tv/Down | send tv/Ok", "that was late too: the walk from where it came up");
    s_x_input = NULL;

    s_tv_inputs = direct;
    x_is("tv", "tv/Hdmi1:100");
    job_ended("X", "box", 1);
    state_input("tv", 1, "Hdmi1");
    orch_restart_activity("X", 0, NULL, 0);
    run_to("send tv/PowerOn");
    was_late(500, 1500);
    run_ms(10000);
    check(count("send tv/Hdmi1") == 2, "after an ended job for the box, X again and the TV's state was late: its input goes out again");
    int tv = warm_find("tv");
    check(tv >= 0 && !g_warm[tv].old && !g_warm[tv].discrete, "that is no power job: it does not say how the TV was switched");
    forget();
    s_tv_inputs = NULL;
    cJSON_Delete(direct);
    s_xy[1].devs = "spk";
    s_xy[1].start = "";
}
#endif

int main(void) {
    sandbox_make();
    s_acts = cJSON_Parse("{\"activities\":[{\"id\":\"A\"},{\"id\":\"B\"},{\"id\":\"C\"},{\"id\":\"S\"},{\"id\":\"M\"},{\"id\":\"H\"},{\"id\":\"T\"},{\"id\":\"D\"},{\"id\":\"R\"},{\"id\":\"X\"},{\"id\":\"Y\"},{\"id\":\"P\"},{\"id\":\"K\"},{\"id\":\"Q\"}]}");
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
    t_ended_job();
    t_job_twice();
    t_late();
    t_tail_abort();
    t_left_out();
    t_help_answer();
    t_plan_state();
    t_goes_with();
    t_random();
    t_no_source();
    t_warmup_off();
#if !ORCH_SKIP_DISCRETE
    t_discrete();
#endif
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
