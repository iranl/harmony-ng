/*
 * The power offs a stop while the Hub is already off sends again (#534, orch_build_off_resend() in
 * orchestrator_queue.c): for each device an activity uses, once, in the order the activities list
 * them, the power-off steps an activity's stop builds for it, but only when they are made of
 * discrete power-off commands and waits.
 *
 *  1. a PowerOff command (no sequence): sent, with the device's gap after it
 *  2. a power-off sequence of PowerOff and waits (a projector's double press too): sent whole
 *  3. a device used by two activities: once
 *  4. left out: a toggle-only device, a sequence with another command, isPowerAlwaysOn, a
 *     Bluetooth device, a device no activity uses
 *  5. a HomeAssistant device: by its command's class (power_off sent, power_toggle left out)
 *  6. no device to send to: nothing, and no error
 *  7. the activities loaded for it are freed again, also when the devices cannot be read
 *
 * The test includes orchestrator_queue.c; the inventories are built here, the senders' lookups
 * are stand-ins.
 */
#include "../payload/source/orchestrator_queue.c"

#include <stdio.h>
#include <string.h>

/* ---- stand-ins for what orchestrator_queue.c calls --------------------------------------------- */
static struct activity_inventory s_acts;
static struct ir_device s_devs[16];
static int s_ndevs;

static int s_acts_held; /* loaded and not freed: the conditions of the If steps are on the heap */
static int s_no_devices;

int load_activity_inventory(struct activity_inventory *inv) {
    *inv = s_acts;
    s_acts_held++;
    return 0;
}
void free_activity_inventory(struct activity_inventory *inv) { (void)inv; s_acts_held--; }
int load_ir_inventory(struct ir_inventory *inv) {
    if (s_no_devices) return -1;
    inv->device_count = s_ndevs;
    for (int i = 0; i < s_ndevs; i++) inv->devices[i] = s_devs[i];
    return 0;
}
void free_ir_inventory(struct ir_inventory *inv) { (void)inv; }
const cJSON *config_input_profile(const char *id, unsigned *revision, int *position, const cJSON **inputs_out) {
    (void)id; (void)revision; (void)position;
    if (inputs_out) *inputs_out = NULL;
    return NULL;
}
int config_input_exists(const char *id, const char *name) { (void)id; (void)name; return 1; }
void config_store_lock(void) {}
void config_store_unlock(void) {}
int input_index(const cJSON *inputs, const char *name) { (void)inputs; (void)name; return -1; }
cJSON *device_state_entries(const char *device) { (void)device; return NULL; }
/* no device has a state source: power and input unknown */
void device_state_view(const char *device, device_view_t *v) {
    (void)device;
    memset(v, 0, sizeof(*v));
    v->power = v->shown_power = -1;
}
uint32_t hw_hold_clamp_ms(long ms) { return ms < 0 ? 0 : (uint32_t)ms; }
int hw_device_command_unconfirmed_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                      const char *transport, const char *plugin_id) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    return 0;
}
/* "shield" has a Bluetooth host */
int hw_device_bt_host(const char *device_id, char *out, size_t outlen) {
    if (strcmp(device_id, "shield") != 0) return 0;
    snprintf(out, outlen, "host");
    return 1;
}
cJSON *hw_device_command_copy_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                  const char *transport, const char *plugin_id) {
    (void)target; (void)match_mode; (void)command_id; (void)command; (void)transport; (void)plugin_id;
    return NULL;
}
int hw_macro_parse_steps(const cJSON *macro_cmd, hw_macro_step_t *out, int max) {
    (void)macro_cmd; (void)out; (void)max;
    return 0;
}
/* the HomeAssistant devices' commands go to Home Assistant, with their class */
int hw_device_command_ha_class_ref(const char *target, int match_mode, const char *command_id, const char *command,
                                   const char *transport, const char *plugin_id, char *cls, size_t cls_len) {
    (void)match_mode; (void)command_id; (void)transport; (void)plugin_id;
    for (int i = 0; i < s_ndevs; i++) {
        if (strcmp(s_devs[i].id, target) != 0 || !s_devs[i].is_ha) continue;
        for (int k = 0; k < s_devs[i].command_count; k++) {
            if (command && strcmp(s_devs[i].commands[k].name, command) == 0) {
                snprintf(cls, cls_len, "%s", s_devs[i].commands[k].cls);
                return 1;
            }
        }
    }
    return 0;
}

/* ---- the configuration ------------------------------------------------------------------------- */
static struct ir_command s_cmds[16][4];
static struct activity_step s_seqs[16][4];

static struct ir_device *device(const char *id) {
    struct ir_device *d = &s_devs[s_ndevs];
    memset(d, 0, sizeof(*d));
    snprintf(d->id, sizeof(d->id), "%s", id);
    snprintf(d->name, sizeof(d->name), "%s", id);
    d->commands = s_cmds[s_ndevs];
    d->inter_device_delay = 300;
    s_ndevs++;
    return d;
}

static void command(struct ir_device *d, const char *name, const char *cls) {
    struct ir_command *c = &d->commands[d->command_count++];
    memset(c, 0, sizeof(*c));
    snprintf(c->name, sizeof(c->name), "%s", name);
    snprintf(c->cls, sizeof(c->cls), "%s", cls ? cls : "");
}

static void off_step(struct ir_device *d, const char *type, const char *cmd, int delay) {
    if (!d->power_off_steps) d->power_off_steps = s_seqs[d - s_devs];
    struct activity_step *st = &d->power_off_steps[d->power_off_count++];
    memset(st, 0, sizeof(*st));
    snprintf(st->type, sizeof(st->type), "%s", type);
    if (cmd) {
        snprintf(st->device_id, sizeof(st->device_id), "%s", d->id);
        snprintf(st->command, sizeof(st->command), "%s", cmd);
    }
    st->delay_ms = delay;
}

static void activity(const char *id, const char *const *devices) {
    struct activity_item *a = &s_acts.items[s_acts.count++];
    memset(a, 0, sizeof(*a));
    snprintf(a->id, sizeof(a->id), "%s", id);
    for (int i = 0; devices[i]; i++) snprintf(a->device_ids[a->device_count++], sizeof(a->device_ids[0]), "%s", devices[i]);
}

/* ---- checks ------------------------------------------------------------------------------------ */
static int g_fails;
static void check(int cond, const char *what) {
    printf("  %s %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) g_fails++;
}

/* the steps as "<device>/<command>@<delay>" or "wait@<delay>", joined with spaces */
static void plan_text(const orch_step_t *steps, size_t n, char *out, size_t len) {
    out[0] = '\0';
    for (size_t i = 0; i < n; i++) {
        size_t l = strlen(out);
        if (steps[i].type == STEP_ACT_DELAY)
            snprintf(out + l, len - l, "%swait@%u", l ? " " : "", steps[i].delay_ms);
        else
            snprintf(out + l, len - l, "%s%s/%s@%u", l ? " " : "", steps[i].device_id, steps[i].command_name,
                     steps[i].delay_ms);
    }
}

int main(void) {
    static orch_step_t steps[ORCH_MAX_STEPS];
    size_t n = 99;
    char got[1024];

    printf("[-] 6. no activity: nothing to send\n");
    check(orch_build_off_resend(steps, ORCH_MAX_STEPS, &n) == 0 && n == 0, "6. nothing, and no error");

    struct ir_device *d = device("tv"); /* 1. PowerOff, no sequence */
    command(d, "PowerOn", NULL);
    command(d, "PowerOff", NULL);
    d = device("av"); /* 4. a toggle only */
    command(d, "PowerToggle", NULL);
    d = device("box"); /* 2. a sequence of PowerOff and a wait */
    command(d, "PowerOff", NULL);
    off_step(d, "Command", "PowerOff", 200);
    off_step(d, "Delay", NULL, 500);
    d = device("proj"); /* 2. the double press */
    command(d, "PowerOff", NULL);
    off_step(d, "Command", "PowerOff", 100);
    off_step(d, "Delay", NULL, 1000);
    off_step(d, "Command", "PowerOff", 100);
    d = device("menu"); /* 4. another command in the sequence */
    command(d, "Menu", NULL);
    command(d, "PowerOff", NULL);
    off_step(d, "Command", "Menu", 100);
    off_step(d, "Command", "PowerOff", 100);
    d = device("amp"); /* 4. always on */
    command(d, "PowerOff", NULL);
    d->is_power_always_on = 1;
    d = device("shield"); /* 4. Bluetooth */
    command(d, "PowerOff", NULL);
    d = device("light"); /* 5. Home Assistant, a discrete off by class */
    d->is_ha = 1;
    command(d, "Off", "power_off");
    d = device("fan"); /* 5. Home Assistant, a toggle by class */
    d->is_ha = 1;
    command(d, "Flip", "power_toggle");
    d = device("lonely"); /* 4. in no activity */
    command(d, "PowerOff", NULL);

    static const char *const watch[] = {"tv", "av", "box", "amp", "shield", NULL};
    static const char *const music[] = {"proj", "tv", "menu", "light", "fan", NULL};
    activity("1", watch);
    activity("2", music);

    printf("[-] 1 to 5. the devices the activities use\n");
    n = 0;
    check(orch_build_off_resend(steps, ORCH_MAX_STEPS, &n) == 0, "built");
    plan_text(steps, n, got, sizeof(got));
    const char *want = "tv/PowerOff@300 box/PowerOff@200 wait@500 proj/PowerOff@100 wait@1000 proj/PowerOff@100 light/Off@300";
    check(strcmp(got, want) == 0, "1, 2, 3, 5: tv once, box and proj whole, the Home Assistant power_off");
    if (strcmp(got, want) != 0) printf("      want: %s\n      got:  %s\n", want, got);
    check(strstr(got, "av/") == NULL, "4. no toggle-only device");
    check(strstr(got, "menu/") == NULL, "4. no device whose power off has another command");
    check(strstr(got, "amp/") == NULL, "4. no isPowerAlwaysOn device");
    check(strstr(got, "shield/") == NULL, "4. no Bluetooth device");
    check(strstr(got, "lonely/") == NULL, "4. no device without an activity");
    check(strstr(got, "fan/") == NULL, "5. no Home Assistant toggle");

    printf("[-] room for the steps\n");
    n = 0;
    check(orch_build_off_resend(steps, 4, &n) == 0 && n <= 4, "a device that does not fit is left out, the rest go");
    plan_text(steps, n, got, sizeof(got));
    check(strcmp(got, "tv/PowerOff@300 box/PowerOff@200 wait@500 light/Off@300") == 0,
          "the ones that fit, in order: proj's three steps do not, light's one does");

    printf("[-] 7. what it loaded\n");
    check(s_acts_held == 0, "7. the activities are freed after each plan");
    s_no_devices = 1;
    check(orch_build_off_resend(steps, ORCH_MAX_STEPS, &n) == -1 && n == 0, "7. no device list: an error, no steps");
    check(s_acts_held == 0, "7. the activities are freed then too");

    if (g_fails) {
        printf("[!] %d check(s) failed\n", g_fails);
        return 1;
    }
    printf("[+] Power off while off: all checks passed\n");
    return 0;
}
