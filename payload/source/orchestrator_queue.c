#define _GNU_SOURCE
#include "orchestrator_queue.h"
#include "config_store.h"
#include "config_sanitize.h"
#include "device_state.h"
#include "step_value.h"
#include "step_contract.h"
/* a step's fixed value is copied whole from the stored step (12.4) */
_Static_assert(sizeof(((struct activity_step *)0)->value) == STEP_VALUE_MAX, "activity_step value size");
_Static_assert(sizeof(((orch_step_t *)0)->value) == STEP_VALUE_MAX, "orch_step_t value size");
#include "cJSON.h"
#include "hw_action.h"
#include "hw_macro.h"
#include "device_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "utf8_cut.h"

/* A step's hold, at most HW_HOLD_MAX_MS */
static uint32_t step_hold_ms(const struct activity_step *st) {
    if (st->hold_ms <= 0) return 0;
    return st->hold_ms > HW_HOLD_MAX_MS ? HW_HOLD_MAX_MS : (uint32_t)st->hold_ms;
}

/* A step's texts reach clients (activity progress, the plan, a button event, an MQTT topic).
 * The steps are built with byte cuts (a description of 127 bytes, a command name of 63):
 * orch_build_steps() and orch_build_device_power() end both on a whole UTF-8 character with this,
 * never on a split one */
static void step_texts_whole(orch_step_t *s) {
    s->description[utf8_cut_len(s->description, strlen(s->description))] = '\0';
    s->command_name[utf8_cut_len(s->command_name, strlen(s->command_name))] = '\0';
}

static void step_contract_take(orch_step_t *s, const struct activity_step *st) {
    s->complete = st->complete;
    s->on_fail = st->on_fail;
    s->verify = st->verify;
    s->verify_input = st->verify_input;
    s->verify_ms = st->verify_ms;
}

void append_orch_step(orch_step_t *steps, size_t *count, const struct activity_step *st, const char *prefix) {
    if (!steps || !count || !st || *count >= ORCH_MAX_STEPS) return;
    memset(&steps[*count], 0, sizeof(orch_step_t));
    steps[*count].level = st->level;
    steps[*count].branch = st->branch;
    if (st->cond) {
        steps[*count].type = STEP_ACT_IF;
        snprintf(steps[*count].description, sizeof(steps[*count].description), "%s: If", prefix);
    } else if (strcasecmp(st->type, "Switched") == 0 ||
        strcasecmp(st->type, "ActivitySwitched") == 0 ||
        strcasecmp(st->command, "Switched") == 0) {
        steps[*count].type = STEP_ACT_SWITCHED;
        steps[*count].delay_ms = 0;
        snprintf(steps[*count].description, sizeof(steps[*count].description), "Activity switch completed (tail commands continue)");
    } else if (strcasecmp(st->type, "Delay") == 0) {
        steps[*count].type = STEP_ACT_DELAY;
        steps[*count].delay_ms = st->delay_ms ? (uint32_t)st->delay_ms : 50;
        snprintf(steps[*count].description, sizeof(steps[*count].description), "%s: Delay %dms", prefix, st->delay_ms);
    } else if (strcasecmp(st->type, "BTCommand") == 0) {
        steps[*count].type = STEP_ACT_BTHID;
        /* the device picks the Bluetooth host the key goes to (orchestrator.c) */
        strncpy(steps[*count].device_id, st->device_id, sizeof(steps[*count].device_id) - 1);
        strncpy(steps[*count].command_name, st->command, sizeof(steps[*count].command_name) - 1);
        steps[*count].delay_ms = st->delay_ms > 0 ? (uint32_t)st->delay_ms : 250;
        snprintf(steps[*count].description, sizeof(steps[*count].description), "%s: %s", prefix, st->command);
        step_contract_take(&steps[*count], st);
    } else {
        steps[*count].type = STEP_ACT_DEVICE_CMD;
        step_contract_take(&steps[*count], st);
        strncpy(steps[*count].device_id, st->device_id, sizeof(steps[*count].device_id) - 1);
        strncpy(steps[*count].command_name, st->command, sizeof(steps[*count].command_name) - 1);
        strncpy(steps[*count].command_id, st->command_id, sizeof(steps[*count].command_id) - 1);
        strncpy(steps[*count].transport, st->transport, sizeof(steps[*count].transport) - 1);
        strncpy(steps[*count].plugin, st->plugin, sizeof(steps[*count].plugin) - 1);
        memcpy(steps[*count].value, st->value, sizeof(steps[*count].value));
        steps[*count].delay_ms = st->delay_ms > 0 ? (uint32_t)st->delay_ms : 250;
        steps[*count].hold_ms = step_hold_ms(st);
        snprintf(steps[*count].description, sizeof(steps[*count].description), "%s: %s", prefix,
                 st->command[0] ? st->command : st->type);
    }
    (*count)++;
}

/* True when the entering activity's main start sequence has a step targeting dev_id. */
static int entering_targets_device(const struct activity_item *entering_act, const char *dev_id) {
    if (!entering_act || !dev_id || !dev_id[0]) return 0;
    for (int k = 0; k < entering_act->start_count; k++) {
        const struct activity_step *st = &entering_act->start_steps[k];
        if (strcasecmp(st->type, "Switched") == 0 ||
            strcasecmp(st->type, "ActivitySwitched") == 0 ||
            strcasecmp(st->command, "Switched") == 0) {
            break;
        }
        if (strcmp(st->device_id, dev_id) == 0) return 1;
    }
    return 0;
}

/* The plan that is built has lost a step (orch_build_cut()) */
static int s_cut;
static int has_room(size_t count, size_t max) {
    if (count < max) return 1;
    s_cut = 1;
    return 0;
}
int orch_build_cut(void) { return s_cut; }

/* The step that closes a departing device's Bluetooth link (see section 2 below) */
static void append_bt_disconnect(orch_step_t *steps, size_t *count, size_t max, const struct ir_device *dev,
                                 uint32_t *t_sim) {
    if (!has_room(*count, max)) return;
    orch_step_t *s = &steps[*count];
    memset(s, 0, sizeof(*s));
    s->type = STEP_ACT_BTHID;
    snprintf(s->device_id, sizeof(s->device_id), "%s", dev->id);
    snprintf(s->command_name, sizeof(s->command_name), "DISCONNECT");
    s->delay_ms = 100;
    snprintf(s->description, sizeof(s->description), "Power off %s: close the Bluetooth link", dev->name);
    snprintf(s->power_dev, sizeof(s->power_dev), "%s", dev->id);
    s->power_dir = ORCH_DIR_LINK;
    *t_sim += s->delay_ms;
    (*count)++;
}

static const struct ir_device *inv_device(const struct ir_inventory *inv, const char *id) {
    for (int j = 0; inv && j < inv->device_count; j++)
        if (strcmp(inv->devices[j].id, id) == 0) return &inv->devices[j];
    return NULL;
}

/* 1 when a command step of the device's power-on (on = 1) or power-off sequence names command */
static int in_power_seq(const struct ir_device *dev, const char *command, int on) {
    int n = on ? dev->power_on_count : dev->power_off_count;
    const struct activity_step *seq = on ? dev->power_on_steps : dev->power_off_steps;
    for (int k = 0; seq && k < n; k++) {
        if (strcasecmp(seq[k].type, "Delay") == 0 || strcasecmp(seq[k].type, "BTCommand") == 0) continue;
        if ((!seq[k].device_id[0] || strcmp(seq[k].device_id, dev->id) == 0) &&
            strcasecmp(seq[k].command, command) == 0)
            return 1;
    }
    return 0;
}

/* The command's class decides what it is, not its name: a HomeAssistant device's, or one given in the
 * configuration */
static int by_class(const struct ir_device *dev, const struct ir_command *c) {
    return dev->is_ha || c->cls_set;
}

static const struct ir_command *dev_command(const struct ir_device *dev, const char *command) {
    for (int k = 0; dev && k < dev->command_count; k++)
        if (strcasecmp(dev->commands[k].name, command) == 0) return &dev->commands[k];
    return NULL;
}

/* 1 when the device's power-on (on = 1) or power-off sequence has a command of the device that does only
 * that: PowerOn or PowerOff, by class or name. One the device does not have (a receiver's) does not count. */
static int seq_is_discrete(const struct ir_device *dev, int on) {
    int n = on ? dev->power_on_count : dev->power_off_count;
    const struct activity_step *seq = on ? dev->power_on_steps : dev->power_off_steps;
    for (int k = 0; seq && k < n; k++) {
        const struct ir_command *c = dev_command(dev, seq[k].command);
        if (c && strcmp(c->cls, on ? "power_on" : "power_off") == 0) return 1;
    }
    return 0;
}

/* 1 when command is a power command of the device, on (1) or off (0), the toggle counting for
 * both: by its class, the explicit one ("class", docs/API.md 3.5) or the one of its name; for a
 * HomeAssistant device never by name alone (12.2: a scene named "Power" is not a power command). A command that both power sequences of the device name is
 * its toggle, whatever its name: the stock migration keeps a toggle's own name (a toggle-only
 * device gets it as its power-on and power-off sequence), and sending it as a plain command
 * switched an "on" device off. Not when both sequences are discrete: a command beside PowerOn and
 * PowerOff is one like any other (a plugin's CheckPower, which only asks for the state). */
static int cmd_is_power(const struct ir_inventory *inv, const char *dev_id, const char *command, int on) {
    const struct ir_device *dev = inv_device(inv, dev_id);
    const struct ir_command *c = dev_command(dev, command);
    if (dev && dev->is_ha && !c) return 0;
    if (c && by_class(dev, c))
        return strcmp(c->cls, on ? "power_on" : "power_off") == 0 || strcmp(c->cls, "power_toggle") == 0;
    if (dev && in_power_seq(dev, command, 1) && in_power_seq(dev, command, 0) &&
        !(seq_is_discrete(dev, 1) && seq_is_discrete(dev, 0))) return 1;
    return strcasecmp(command, on ? "PowerOn" : "PowerOff") == 0 || strcasecmp(command, "PowerToggle") == 0 ||
           strcasecmp(command, "Power") == 0;
}

/* The command the engine sends to power the device on (1) or off (0) without a power sequence:
 * the discrete command, else the toggle, by class (cmd_is_power()); for a HomeAssistant device
 * never one Home Assistant no longer exports (it would only answer 409) while another one is */
static const struct ir_command *power_cmd(const struct ir_device *dev, int on) {
    for (int pass = 0; pass < (dev->is_ha ? 2 : 1); pass++) {
        int skip_unexported = dev->is_ha && pass == 0;
        for (int k = 0; k < dev->command_count; k++) {
            const struct ir_command *c = &dev->commands[k];
            if (skip_unexported && c->unexported) continue;
            if (by_class(dev, c) ? strcmp(c->cls, on ? "power_on" : "power_off") == 0
                                 : strcasecmp(c->name, on ? "PowerOn" : "PowerOff") == 0)
                return c;
        }
        for (int k = 0; k < dev->command_count; k++) {
            const struct ir_command *c = &dev->commands[k];
            if (skip_unexported && c->unexported) continue;
            if (by_class(dev, c) ? strcmp(c->cls, "power_toggle") == 0
                                 : (strcasecmp(c->name, "PowerToggle") == 0 || strcasecmp(c->name, "Power") == 0))
                return c;
        }
    }
    return NULL;
}

/* The commands that switch one device on (on = 1) or off: its power-on or power-off sequence,
 * else its PowerOn or PowerOff command, else its PowerToggle or Power command (power_cmd(): for
 * a HomeAssistant device by class). An activity
 * switch (sections 2 and 3 of orch_build_steps) and a single device (orch_build_device_power,
 * POST /api/device-power) build them here, so both send the same steps. */
static void append_device_power(orch_step_t *main_steps, size_t *count, size_t max_main,
                                const struct ir_device *dev, int on, uint32_t *t_sim) {
    size_t main_count = *count;
    const char *pfx = on ? "Power on" : "Power off";
    int seq_count = on ? dev->power_on_count : dev->power_off_count;
    const struct activity_step *seq = on ? dev->power_on_steps : dev->power_off_steps;
    if (seq_count > 0 && seq) {
        for (int k = 0; k < seq_count && has_room(main_count, max_main); k++) {
            const struct activity_step *st = &seq[k];
            memset(&main_steps[main_count], 0, sizeof(orch_step_t));
            if (strcasecmp(st->type, "Delay") == 0) {
                main_steps[main_count].type = STEP_ACT_DELAY;
                main_steps[main_count].delay_ms = st->delay_ms ? (uint32_t)st->delay_ms : 50;
                snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                         "%s %s: Delay %dms", pfx, dev->name, st->delay_ms);
            } else if (strcasecmp(st->type, "BTCommand") == 0) {
                main_steps[main_count].type = STEP_ACT_BTHID;
                /* the device picks the Bluetooth host the key goes to, as in append_orch_step() */
                strncpy(main_steps[main_count].device_id, st->device_id, sizeof(main_steps[main_count].device_id) - 1);
                strncpy(main_steps[main_count].command_name, st->command, sizeof(main_steps[main_count].command_name) - 1);
                main_steps[main_count].delay_ms = st->delay_ms > 0 ? (uint32_t)st->delay_ms : 250;
                snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                         "%s %s: %s", pfx, dev->name, st->command);
                step_contract_take(&main_steps[main_count], st);
            } else {
                main_steps[main_count].type = STEP_ACT_DEVICE_CMD;
                step_contract_take(&main_steps[main_count], st);
                strncpy(main_steps[main_count].device_id, st->device_id, sizeof(main_steps[main_count].device_id) - 1);
                strncpy(main_steps[main_count].command_name, st->command, sizeof(main_steps[main_count].command_name) - 1);
                strncpy(main_steps[main_count].command_id, st->command_id, sizeof(main_steps[main_count].command_id) - 1);
                strncpy(main_steps[main_count].transport, st->transport, sizeof(main_steps[main_count].transport) - 1);
                strncpy(main_steps[main_count].plugin, st->plugin, sizeof(main_steps[main_count].plugin) - 1);
                memcpy(main_steps[main_count].value, st->value, sizeof(main_steps[main_count].value));
                main_steps[main_count].delay_ms = st->delay_ms > 0 ? (uint32_t)st->delay_ms : 250;
                main_steps[main_count].hold_ms = step_hold_ms(st);
                snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                         "%s %s: %s", pfx, dev->name, st->command);
            }
            *t_sim += main_steps[main_count].delay_ms + main_steps[main_count].hold_ms;
            main_count++;
        }
    } else {
        const struct ir_command *pc = power_cmd(dev, on);
        const char *cmd_name = pc ? pc->name : NULL;
        const char *cmd_id = pc ? pc->id : NULL;
        if (cmd_name && has_room(main_count, max_main)) {
            memset(&main_steps[main_count], 0, sizeof(orch_step_t));
            main_steps[main_count].type = STEP_ACT_DEVICE_CMD;
            strncpy(main_steps[main_count].device_id, dev->id, sizeof(main_steps[main_count].device_id) - 1);
            strncpy(main_steps[main_count].command_name, cmd_name, sizeof(main_steps[main_count].command_name) - 1);
            if (cmd_id && cmd_id[0]) strncpy(main_steps[main_count].command_id, cmd_id, sizeof(main_steps[main_count].command_id) - 1);
            main_steps[main_count].delay_ms = dev->inter_device_delay > 0 ? (uint32_t)dev->inter_device_delay : 250;
            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description), "%s %s", pfx, dev->name);
            *t_sim += main_steps[main_count].delay_ms + main_steps[main_count].hold_ms;
            main_count++;
        }
    }
    *count = main_count;
}

static int taken_off(const char *dev_id);

/* A power command in a copied stop (on = 0) or start (on = 1) sequence for a device that both
 * activities use. Sections 2 and 3 below leave such a device alone, but the copied sequences
 * still switched it off and on again on every switch between the two (or toggled it off). */
static int shared_device_power_step(const struct ir_inventory *inv, const struct activity_step *st,
                                    const struct activity_item *a, const struct activity_item *b, int on) {
    if (!a || !b || !st->device_id[0]) return 0;
    if (!cmd_is_power(inv, st->device_id, st->command, on)) return 0;
    if (on && taken_off(st->device_id)) return 0; /* a takeover: it is off, whoever uses it */
    int in_a = 0, in_b = 0;
    for (int i = 0; i < a->device_count && !in_a; i++) in_a = (strcmp(a->device_ids[i], st->device_id) == 0);
    for (int i = 0; i < b->device_count && !in_b; i++) in_b = (strcmp(b->device_ids[i], st->device_id) == 0);
    if (in_a && in_b) {
        printf("[*] Orch: %s of device %s left out: both activities use it\n", st->command, st->device_id);
        return 1;
    }
    return 0;
}

/* The one place that says whether the device state may leave out a command that does no harm when it is
 * sent again: a discrete power on, a wake key, an input that one command selects. 0: they are always sent,
 * since the state can be late, and a power on to a device that is on only saves its warm-up (design 5.3);
 * toggles and menu walks are left out. 1, for tests: these are left out as well. */
#ifndef ORCH_SKIP_DISCRETE
#define ORCH_SKIP_DISCRETE 0
#endif

static void skip_discrete(orch_step_t *s, int rule) {
    s->skip = (uint8_t)rule;
    s->always = !ORCH_SKIP_DISCRETE;
}

static const char *input_key(const cJSON *profile, const char *key) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(profile, key));
}

/* One contiguous group per device. Resolve every button before opening a menu.
 * Repeated Next presses must remain separated even when the device has no send delay.
 * at: the input the device is on; NULL: what its state shows, or the estimate. */
static int append_input(const struct ir_device *dev, const char *id, const char *name, const char *at,
                        orch_step_t *steps, size_t max, size_t *count, uint32_t *elapsed) {
    unsigned revision = 0;
    int from = -1;
    const cJSON *inputs = NULL;
    const cJSON *p = dev ? config_input_profile(id, &revision, &from, &inputs) : NULL;
    if (dev && !inputs) return 0; /* No inputs list on this device */
    int to = input_index(inputs, name);
    const char *reason = "check device input settings";
    /* open + at most DEVICE_INPUTS_MAX - 1 moves + confirm */
    const char *keys[DEVICE_INPUTS_MAX + 2];
    const int keys_max = (int)(sizeof(keys) / sizeof(keys[0]));
    int n = 0;
    if (to < 0) goto unavailable;
    const cJSON *entry = cJSON_GetArrayItem(inputs, to);
    const char *direct_cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "command"));
    const char *open = p ? input_key(p, "open") : NULL;
    if (direct_cmd && direct_cmd[0]) {
        keys[n++] = direct_cmd;
    } else {
        const char *mode = p ? input_key(p, "mode") : NULL;
        if (!mode) goto unavailable;
        /* A reported input from a state source (plugin, Home Assistant) comes before the estimate; one
         * from before the Hub's last command (state_rule.h) only when there is no estimate. */
        device_view_t v;
        device_state_view(id, &v);
        int seen = at ? input_index(inputs, at) : v.input[0] ? input_index(inputs, v.input) : -1;
        if (seen >= 0 || at) from = seen;
        else if (from < 0 && v.shown_input[0]) from = input_index(inputs, v.shown_input);
        int fixed = !strcmp(mode, "fixed");
        if (fixed) from = 0;
        if (from < 0) {
            reason = "sync the current input";
            goto unavailable;
        }
        if (!fixed && from == to) return 0;
        if (open) keys[n++] = open;
        int size = cJSON_GetArraySize(inputs);
        /* A hand-edited or restored ir_devices.json can skip the sanitizer's limit */
        if (size <= 0 || size > DEVICE_INPUTS_MAX || from >= size) goto unavailable;
        int moves = (to - from + size) % size;
        const char *direction = input_key(p, "next");
        const char *back = input_key(p, "previous");
        if (back && size - moves < moves) {
            direction = back;
            moves = size - moves;
        }
        const char *confirm = input_key(p, "confirm");
        if (n + moves + (confirm ? 1 : 0) > keys_max) goto unavailable;
        while (moves-- > 0) keys[n++] = direction;
        if (confirm) keys[n++] = confirm;
    }
    if (*count + n > max) return -1;
    const cJSON *menu = p ? cJSON_GetObjectItemCaseSensitive(p, "menuDelayMs") : NULL;
    const cJSON *step = p ? cJSON_GetObjectItemCaseSensitive(p, "stepDelayMs") : NULL;
    for (int i = 0; i < n; i++) {
        int matches = 0;
        for (int j = 0; j < dev->command_count; j++)
            if (!strcasecmp(dev->commands[j].name, keys[i])) matches++;
        if (matches != 1 || !strcasecmp(keys[i], "PowerToggle") || !strcasecmp(keys[i], "Power") ||
            !strcasecmp(keys[i], "PowerOn") || !strcasecmp(keys[i], "PowerOff")) {
            reason = "check the input command";
            goto unavailable;
        }
    }
    for (int i = 0; i < n; i++) {
        orch_step_t *s = &steps[(*count)++];
        memset(s, 0, sizeof(*s));
        s->type = STEP_ACT_DEVICE_CMD;
        snprintf(s->device_id, sizeof(s->device_id), "%s", id);
        snprintf(s->command_name, sizeof(s->command_name), "%s", keys[i]);
        snprintf(s->description, sizeof(s->description), "Input %.32s on %.32s: %.48s", name, dev->name, keys[i]);
        s->delay_ms = (!direct_cmd && !i && open) ? (menu ? menu->valueint : 600) : (step ? step->valueint : 250);
        s->input_revision = revision;
        s->input_key = sr_input_key(name);
        if (i == 0 && direct_cmd && direct_cmd[0]) skip_discrete(s, ORCH_SKIP_INPUT);
        else if (i == 0) s->skip = ORCH_SKIP_INPUT;
        if (i == n-1) s->input_end = to+1;
        *elapsed += s->delay_ms;
    }
    return 0;

unavailable:
    if (*count >= max) return -1;
    orch_step_t *s = &steps[(*count)++];
    memset(s, 0, sizeof(*s));
    s->type = STEP_ACT_INPUT_UNAVAILABLE;
    snprintf(s->device_id, sizeof(s->device_id), "%s", id);
    snprintf(s->description, sizeof(s->description), "Input %.32s on %.32s: %s", name, dev ? dev->name : id, reason);
    s->delay_ms = 50;
    *elapsed += s->delay_ms;
    return 0;
}

int orch_build_input(const char *device_id, uint32_t key, const char *from, orch_step_t *steps, size_t max, size_t *count) {
    *count = 0;
    struct ir_inventory *inv = (struct ir_inventory *)calloc(1, sizeof(*inv));
    if (!inv || load_ir_inventory(inv) != 0) {
        free(inv);
        return -1;
    }
    int rc = -1;
    config_store_lock();
    for (int i = 0; i < inv->device_count; i++) {
        if (strcmp(inv->devices[i].id, device_id) != 0) continue;
        unsigned revision = 0;
        int pos = 0;
        uint32_t elapsed = 0;
        const cJSON *inputs = NULL, *e = NULL;
        (void)config_input_profile(device_id, &revision, &pos, &inputs);
        cJSON_ArrayForEach(e, inputs) {
            const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "name"));
            if (rc != 0 && name && sr_input_key(name) == key)
                rc = append_input(&inv->devices[i], device_id, name, from, steps, max, count, &elapsed);
        }
    }
    config_store_unlock();
    free_ir_inventory(inv);
    free(inv);
    return rc;
}

/* The name of the device's input with this key, NULL: none. config_store_lock() held. */
static const char *input_of_key(const char *id, uint32_t key) {
    unsigned revision;
    int pos;
    const cJSON *inputs = NULL, *e;
    if (!key) return NULL;
    (void)config_input_profile(id, &revision, &pos, &inputs);
    cJSON_ArrayForEach(e, inputs) {
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "name"));
        if (name && sr_input_key(name) == key) return name;
    }
    return NULL;
}

/* A walk that does not fit is left out whole, and the ones after it */
static void append_inputs(const struct activity_item *act, const struct ir_inventory *ir,
                          orch_step_t *steps, size_t max, size_t *count, uint32_t *elapsed) {
    if (!act || !act->input_count) return;
    config_store_lock();
    for (int i = 0; i < act->input_count; i++) {
        const char *id = act->input_targets[i].id;
        int j = 0;
        while (j < act->device_count && strcmp(act->device_ids[j], id)) j++;
        if (j == act->device_count) continue;
        const struct ir_device *dev = NULL;
        for (j = 0; j < ir->device_count; j++)
            if (!strcmp(ir->devices[j].id, id)) { dev = &ir->devices[j]; break; }
        const size_t first = *count;
        /* a step before it selects an input of the device: the walk begins there, unless that step fails or its
         * branch does not run */
        int moved = 0;
        uint32_t from = 0;
        for (size_t k = 0; k < first; k++) {
            if (!steps[k].input_key || strcmp(steps[k].device_id, id) != 0) continue;
            moved = 1;
            if (!steps[k].level) from = steps[k].input_key;
        }
        if (append_input(dev, id, act->input_targets[i].name, input_of_key(id, from), steps, max, count, elapsed)) {
            s_cut = 1;
            break;
        }
        if (!dev || !moved || (*count > first && steps[first].always)) continue;
        if (*count == first) {
            if (!has_room(*count, max)) break;
            orch_step_t *s = &steps[(*count)++];
            memset(s, 0, sizeof(*s));
            s->type = STEP_ACT_INPUT_STAYS;
            snprintf(s->device_id, sizeof(s->device_id), "%s", id);
            snprintf(s->description, sizeof(s->description), "Input %.32s on %.32s", act->input_targets[i].name, dev->name);
        }
        steps[first].late_input = sr_input_key(act->input_targets[i].name);
        steps[first].late_from = from;
    }
    config_store_unlock();
}

static orch_warm_t *s_warm; /* the caller's, with room for ORCH_WARM_MAX */
static size_t s_warm_n;

void orch_build_set_warm(orch_warm_t *warm, size_t n) {
    s_warm = warm;
    s_warm_n = !warm ? 0 : n > ORCH_WARM_MAX ? ORCH_WARM_MAX : n;
}

size_t orch_build_warm_count(void) { return s_warm_n; }

static const orch_warm_t *s_early; /* the caller's */
static size_t s_early_n;

void orch_build_set_early(const orch_warm_t *early, size_t n) {
    s_early = early;
    s_early_n = early ? n : 0;
}

/* What is left of the warm-up of a device that is on, for its power off: also of one left out */
static uint32_t off_rest(const char *dev_id, const orch_warm_t *up) {
    uint32_t rest = up ? up->rest_ms : 0;
    for (size_t i = 0; i < s_early_n; i++)
        if (strcmp(s_early[i].device_id, dev_id) == 0 && s_early[i].rest_ms > rest) rest = s_early[i].rest_ms;
    return rest;
}

/* The entry of a device the takeover hint counts as on (off = 0) or off (off = 1), or NULL */
static const orch_warm_t *hint_entry(const char *dev_id, int off) {
    for (size_t i = 0; dev_id && i < s_warm_n; i++) {
        if (strcmp(s_warm[i].device_id, dev_id) == 0) return s_warm[i].off == off ? &s_warm[i] : NULL;
    }
    return NULL;
}

/* The Hub itself switched it on. One that only its state says is on keeps its power step in the plan. */
static const orch_warm_t *warm_entry(const char *dev_id) {
    const orch_warm_t *h = hint_entry(dev_id, 0);
    return h && !h->by_state ? h : NULL;
}

static orch_takeover_t s_take;
static int s_takeover;

void orch_build_set_takeover(const orch_takeover_t *t) {
    s_takeover = t != NULL;
    if (t) s_take = *t;
    else memset(&s_take, 0, sizeof(s_take));
}

static const char *s_ends; /* orch_build_set_beside() */
static int s_stays;

void orch_build_set_beside(const char *ends, int stays) {
    s_ends = ends;
    s_stays = stays;
}

static orch_warm_t *hint_any(const char *dev_id) {
    for (size_t i = 0; dev_id && i < s_warm_n; i++) {
        if (strcmp(s_warm[i].device_id, dev_id) == 0) return &s_warm[i];
    }
    return NULL;
}

static int act_has(const struct activity_item *a, const char *dev_id) {
    for (int i = 0; a && i < a->device_count; i++) {
        if (strcmp(a->device_ids[i], dev_id) == 0) return 1;
    }
    return 0;
}

/* The device is on when the plan starts: as the list says, else the activity the Hub is in uses it */
static int dev_on(const char *dev_id, const struct activity_item *current) {
    const orch_warm_t *h = hint_any(dev_id);
    return h ? !h->off : act_has(current, dev_id);
}

/* Off after a power off that a transition or a device-power job sent, or before the power on that a
 * transition did not send any more: a takeover that uses the device powers it on, also when both
 * activities use it */
static int taken_off(const char *dev_id) { return hint_entry(dev_id, 1) != NULL; }

/* A device state the machine may use (device_state_view(), 5.3) decides how the device is. One that was
 * known and whose source says nothing any more is as it was last seen, like one the Hub switched. After
 * a command from elsewhere (a key of a remote) the state is unknown, and the steps stay in the plan. */
static void state_to_hint(const char *dev_id) {
    orch_warm_t *h = hint_any(dev_id);
    if (!s_warm) return;
    device_view_t v;
    device_state_view(dev_id, &v);
    int on = v.power;
    if (on < 0 && h && h->by_state && v.shown_power < 0) h->by_state = 0;
    if (on < 0 || (h && h->off == !on)) return;
    if (!h) {
        if (s_warm_n >= ORCH_WARM_MAX) return;
        h = &s_warm[s_warm_n++];
        memset(h, 0, sizeof(*h));
        snprintf(h->device_id, sizeof(h->device_id), "%s", dev_id);
    }
    printf("[*] Orch: device %s is %s, its state says\n", dev_id, on ? "on" : "off");
    h->off = !on;
    /* rest_ms stays: a device that starts can show as off, or as on after a power off it ignored */
    h->seq = 1;
    h->by_state = 1;
}

/* A power-off step (PowerOff, PowerToggle, Power; for a HomeAssistant device by class:
 * cmd_is_power()) of a stop sequence, or of a configured PowerOff activity's start sequence, for a
 * device the Hub switched off: left out, it would send the power off again (a toggle would
 * switch it on). One that only its state says is off keeps the step (skip_rule()), and so does a discrete
 * one long after the Hub's own (again). */
static int is_power_off_of(const orch_step_t *s, const char *dev_id);
static int cold_power_off_step(const struct ir_inventory *inv, const struct activity_step *st) {
    const orch_warm_t *h = st->device_id[0] ? hint_entry(st->device_id, 1) : NULL;
    if (!h || h->by_state || !cmd_is_power(inv, st->device_id, st->command, 0)) return 0;
    if (h->again && !cmd_is_power(inv, st->device_id, st->command, 1)) return 0;
    printf("[*] Orch: %s of device %s left out: it is off already\n", st->command,
           st->device_id);
    return 1;
}

/* A start-sequence power-on step (PowerOn, PowerToggle, Power; for a HomeAssistant device by
 * class: cmd_is_power()) of a device the Hub switched on: left out, it would send the power on
 * again (a toggle would switch it off). Not left out when the plan powers the device off before (the
 * activity does not list it, only its start sequence switches it). Only for an activity: in a
 * configured PowerOff activity ("-1") such a step switches the device off. */
static int warm_power_on_step(const struct ir_inventory *inv, const struct activity_step *st, const orch_step_t *steps,
                              size_t count) {
    if (!st->device_id[0] || !warm_entry(st->device_id)) return 0;
    for (size_t i = 0; i < count; i++)
        if (is_power_off_of(&steps[i], st->device_id)) return 0;
    if (!cmd_is_power(inv, st->device_id, st->command, 1)) return 0;
    printf("[*] Orch: %s of device %s left out: it is on already\n", st->command,
           st->device_id);
    return 1;
}

/* ---- Device macros in a sequence (docs/API.md 3.2, 4.3) ----------------------------------
 * A step whose command is a device macro ("transport": "macro") is sent as the macro's own
 * steps, in its place: its commands as device commands, its waits as delays. The macro runner
 * (hw_macro.c) sent them on its own while the job went on, so with one infrared transmitter a
 * macro's commands went out between the next steps' (an Onkyo's InputTuner, a wait, InputFM
 * mixed with the TV's input), and a job ended before its macro. Inline, the next step waits for
 * the macro's last command, a dry run lists the commands that go out, and a cancel stops them.
 * Between two commands of the macro the gap is the device's interKeyDelay, as the runner's
 * sends wait it; after the last one, the gap of the step the macro replaces. The steps of one
 * macro share a group: they go out as the runner's (g_macro_step), and a stopOnError step that
 * cannot be sent ends its macro (orchestrator.c). Macros sent by a key, the API or a command
 * list still go to the runner. */

static uint16_t s_macro_group;

static uint16_t next_macro_group(void) {
    if (++s_macro_group == 0) s_macro_group = 1;
    return s_macro_group;
}

/* The device's interKeyDelay (100 ms without one) */
static uint32_t macro_key_gap(const struct ir_inventory *inv, const char *dev_id) {
    const struct ir_device *dev = inv_device(inv, dev_id);
    int ikd = dev ? dev->inter_key_delay : 100;
    return ikd > 0 ? (uint32_t)ikd : 1; /* 0 would be the default gap of 50 ms */
}

static int retry_rule(const struct ir_inventory *inv, const orch_step_t *s);

/* The steps that go out for in: the macro's steps when its command is a device macro (at most
 * room of them, a warning when they do not all fit), else in itself. Returns the count written. */
static size_t expand_step(const struct ir_inventory *inv, const orch_step_t *in, orch_step_t *out, size_t room) {
    if (!has_room(0, room)) return 0;
    hw_macro_step_t ms[HW_MACRO_MAX_STEPS];
    int n = 0;
    if (in->type == STEP_ACT_DEVICE_CMD && in->device_id[0] && (in->command_id[0] || in->command_name[0])) {
        cJSON *cmd = hw_device_command_copy_ref(in->device_id, 0, in->command_id[0] ? in->command_id : NULL,
                                                in->command_name[0] ? in->command_name : NULL,
                                                in->transport[0] ? in->transport : NULL,
                                                in->plugin[0] ? in->plugin : NULL);
        n = hw_macro_parse_steps(cmd, ms, HW_MACRO_MAX_STEPS);
        cJSON_Delete(cmd);
    }
    if (n <= 0) {
        out[0] = *in;
        return 1;
    }
    if ((size_t)n > room) {
        printf("[!] Orch: macro %s of device %s has %d steps, room for %zu: the rest are not sent\n",
               in->command_name, in->device_id, n, room);
        n = (int)room;
        s_cut = 1;
    }
    uint16_t group = next_macro_group();
    uint32_t gap = macro_key_gap(inv, in->device_id);
    for (int k = 0; k < n; k++) {
        orch_step_t *o = &out[k];
        memset(o, 0, sizeof(*o));
        o->repair = in->repair;
        o->power_cmd = in->power_cmd;
        o->caller = in->caller;
        o->macro_group = group;
        o->stop_idx = in->stop_idx;
        o->start_part = in->start_part;
        o->level = in->level;
        o->branch = in->branch;
        o->held = in->held;
        /* the state shows the result of the whole macro: after its last command */
        o->complete = in->complete == STEP_COMPLETE_VERIFIED ? STEP_COMPLETE_SENT : in->complete;
        o->on_fail = in->on_fail;
        if (ms[k].is_delay) {
            o->type = STEP_ACT_DELAY;
            o->delay_ms = ms[k].delay_ms;
            snprintf(o->description, sizeof(o->description), "%.80s: Delay %ums", in->description, ms[k].delay_ms);
            continue;
        }
        o->type = STEP_ACT_DEVICE_CMD;
        snprintf(o->device_id, sizeof(o->device_id), "%s", in->device_id);
        snprintf(o->command_id, sizeof(o->command_id), "%s", ms[k].command_id);
        utf8_copy(o->command_name, sizeof(o->command_name), ms[k].command[0] ? ms[k].command : ms[k].command_id);
        snprintf(o->transport, sizeof(o->transport), "%s", ms[k].transport);
        snprintf(o->plugin, sizeof(o->plugin), "%s", ms[k].plugin);
        o->hold_ms = ms[k].hold_ms;
        o->delay_ms = gap;
        o->macro_stop = (uint8_t)ms[k].stop_on_error;
        snprintf(o->description, sizeof(o->description), "%.80s: %s", in->description, o->command_name);
    }
    for (int k = n - 1; in->complete == STEP_COMPLETE_VERIFIED && k >= 0; k--) {
        if (ms[k].is_delay) continue;
        out[k].complete = in->complete;
        out[k].verify = in->verify;
        out[k].verify_input = in->verify_input;
        out[k].verify_ms = in->verify_ms;
        /* it stands for the macro: what fails, and is sent again, is all of it (macro_begin()) */
        if (in->on_fail == STEP_ON_FAIL_RETRY) out[k].retry = (uint8_t)retry_rule(inv, in);
        break;
    }
    for (int k = 0; k < n; k++) { /* left out as a whole, at its first command */
        if (ms[k].is_delay) continue;
        out[k].skip = in->skip;
        out[k].always = in->always;
        out[k].warm_ms = in->warm_ms;
        break;
    }
    for (int k = n - 1, last = 1; in->input_key && k >= 0; k--) {
        if (ms[k].is_delay) continue;
        out[k].input_key = in->input_key;
        out[k].input_part = last ? 2 : 1;
        last = 0;
    }
    /* a macro that powers a device: on from its first command, off after its last one */
    if (in->power_dev[0]) {
        uint32_t rest = in->ready_ms;
        for (int k = n - 1, last = 1; k >= 0; k--) {
            rest += out[k].delay_ms + out[k].hold_ms;
            if (ms[k].is_delay || (in->power_dir != ORCH_DIR_ON && !last)) continue;
            last = 0;
            snprintf(out[k].power_dev, sizeof(out[k].power_dev), "%s", in->power_dev);
            out[k].power_dir = in->power_dir;
            out[k].power_toggle = in->power_toggle;
            out[k].ready_ms = in->power_dir == ORCH_DIR_ON ? rest : 0;
        }
    }
    /* after the macro, the gap of the step it replaces */
    if (out[n - 1].type == STEP_ACT_DELAY) out[n - 1].delay_ms += in->delay_ms;
    else out[n - 1].delay_ms = in->delay_ms;
    return (size_t)n;
}

/* The main steps with their macros sent inline (expand_step), in place; at most max steps, the
 * Switched markers always kept. Returns the new count. */
static size_t expand_main_macros(const struct ir_inventory *inv, orch_step_t *steps, size_t count, size_t max) {
    orch_step_t *out = (orch_step_t *)calloc(max ? max : 1, sizeof(orch_step_t));
    if (!out) return count;
    size_t markers = 0;
    for (size_t i = 0; i < count; i++)
        if (steps[i].type == STEP_ACT_SWITCHED || steps[i].type == STEP_ACT_STOP_SWITCHED) markers++;
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        if (steps[i].type == STEP_ACT_SWITCHED || steps[i].type == STEP_ACT_STOP_SWITCHED) {
            if (n < max) out[n++] = steps[i];
            markers--;
            continue;
        }
        size_t room = max > n + markers ? max - n - markers : 0;
        n += expand_step(inv, &steps[i], out + n, room);
    }
    memcpy(steps, out, n * sizeof(orch_step_t));
    free(out);
    return n;
}

/* The background steps with their macros sent inline: each command of a macro gets its own
 * offset, and the later steps of the same anchor move by what the macro adds. Returns the new
 * count (at most max). */
static size_t expand_bg_macros(const struct ir_inventory *inv, orch_bg_step_t *bg, size_t count, size_t max) {
    orch_bg_step_t *out = (orch_bg_step_t *)calloc(max ? max : 1, sizeof(orch_bg_step_t));
    orch_step_t ex[HW_MACRO_MAX_STEPS];
    if (!out) return count;
    uint32_t shift[STEP_IF_LEVELS + 1][5] = {{0}}; /* of the steps of a level, from where it began */
    size_t open[STEP_IF_LEVELS + 1] = {0};         /* the If (in out) that the steps of the next level are in */
    int in_branch[STEP_IF_LEVELS + 1] = {0};       /* and the branch they are in */
    size_t n = 0;
    for (size_t i = 0; i < count && has_room(n, max); i++) {
        int a = bg[i].anchor_step == 1 ? 1 : 4, lv = bg[i].step.level, br = bg[i].step.branch;
        if (lv && in_branch[lv - 1] != br) { /* a branch begins where its If is */
            in_branch[lv - 1] = br;
            shift[lv][a] = shift[lv - 1][a];
        }
        if (bg[i].step.type == STEP_ACT_IF) {
            open[lv] = n;
            in_branch[lv] = STEP_BRANCH_NONE;
        }
        size_t k = expand_step(inv, &bg[i].step, ex, max - n < HW_MACRO_MAX_STEPS ? max - n : HW_MACRO_MAX_STEPS);
        uint32_t off = bg[i].relative_offset_ms + shift[lv][a];
        uint32_t was = bg[i].step.delay_ms + bg[i].step.hold_ms, now = 0;
        for (size_t j = 0; j < k; j++) {
            out[n] = bg[i];
            out[n].step = ex[j];
            out[n].relative_offset_ms = off + now;
            now += ex[j].delay_ms + ex[j].hold_ms;
            n++;
        }
        if (now <= was) continue;
        shift[lv][a] += now - was;
        if (lv) out[open[lv - 1]].step.branch_ms[br - 1] += now - was;
    }
    memcpy(bg, out, n * sizeof(orch_bg_step_t));
    free(out);
    return n;
}

/* A power off during a device's warm-up. A device can ignore every command while it starts (an Xbox
 * ignores an infrared power off 0.6 s after its power on), and only the end of its warm-up says when
 * it listens. So a discrete power off goes out at once and once more at the end of the warm-up
 * (off_again_steps()), and any other one (a toggle, a sequence of its own) only then: sent twice, or
 * ignored once, it would leave the device on. Both are tail steps: a new transition drops them and
 * plans them again from the devices that are on. Only for a command nothing confirms
 * (hw_device_command_unconfirmed_ref()): a plugin's power off can be a toggle that the plugin sends
 * by the state it sees, which is still "on" right after the first one. Not for a Bluetooth host: its
 * link is closed after the power off. */
static int unconfirmed(const orch_step_t *s) {
    return s->type == STEP_ACT_DEVICE_CMD &&
           hw_device_command_unconfirmed_ref(s->device_id, 0, s->command_id, s->command_name, s->transport, s->plugin);
}

/* The start sequence uses the device, for something else than to power it off */
static int start_uses(const struct ir_inventory *inv, const struct activity_item *act, const char *dev_id) {
    for (int s = 0; act && s < act->start_count; s++) {
        const struct activity_step *st = &act->start_steps[s];
        if (strcmp(st->device_id, dev_id) != 0) continue;
        if (!cmd_is_power(inv, dev_id, st->command, 0) || cmd_is_power(inv, dev_id, st->command, 1)) return 1;
    }
    return 0;
}

/* The device's discrete power off as a step: of its power-off sequence, else its command. 0: none */
static int discrete_off_step(const struct ir_inventory *inv, const struct ir_device *dev, orch_step_t *out) {
    memset(out, 0, sizeof(*out));
    const struct activity_step *st = NULL;
    for (int k = 0; dev->power_off_steps && k < dev->power_off_count && !st; k++) {
        const struct activity_step *p = &dev->power_off_steps[k];
        if (strcasecmp(p->type, "Delay") == 0 || strcasecmp(p->type, "BTCommand") == 0 ||
            (p->device_id[0] && strcmp(p->device_id, dev->id) != 0)) continue;
        if (cmd_is_power(inv, dev->id, p->command, 0) && !cmd_is_power(inv, dev->id, p->command, 1)) st = p;
    }
    if (st) {
        size_t n = 0;
        append_orch_step(out, &n, st, "Power off");
        snprintf(out->device_id, sizeof(out->device_id), "%s", dev->id);
    } else {
        const struct ir_command *c = dev->power_off_count > 0 ? NULL : power_cmd(dev, 0);
        if (!c || cmd_is_power(inv, dev->id, c->name, 1)) return 0;
        out->type = STEP_ACT_DEVICE_CMD;
        snprintf(out->device_id, sizeof(out->device_id), "%s", dev->id);
        snprintf(out->command_name, sizeof(out->command_name), "%s", c->name);
        snprintf(out->command_id, sizeof(out->command_id), "%s", c->id);
        out->delay_ms = dev->inter_device_delay > 0 ? (uint32_t)dev->inter_device_delay : 250;
    }
    snprintf(out->description, sizeof(out->description), "Power off %.100s again", dev->name);
    return 1;
}

static int step_is_power(const struct ir_inventory *inv, const orch_step_t *s, int on);
static int step_is_power_toggle(const struct ir_inventory *inv, const orch_step_t *s);

static void set_power(const struct ir_inventory *inv, orch_step_t *s, const char *dev_id, int dir, uint32_t ready_ms) {
    snprintf(s->power_dev, sizeof(s->power_dev), "%s", dev_id);
    s->power_dir = (uint8_t)dir;
    s->power_toggle = (uint8_t)step_is_power_toggle(inv, s);
    s->ready_ms = ready_ms;
}

/* The steps from..to of dev's own power sequence (append_device_power()): it is on from the first
 * power command on, and up after the rest of the sequence and its warm-up; it is off after the last
 * one. A sequence without a command known as one (a "Wake" of its own): its first, or last,
 * command. */
static void mark_device_power(const struct ir_inventory *inv, orch_step_t *steps, size_t from, size_t to,
                              const struct ir_device *dev, int on) {
    size_t hit = to;
    for (int known = 1; known >= 0 && hit == to; known--) {
        for (size_t i = from; i < to; i++) {
            if (steps[i].type == STEP_ACT_DELAY || (known && !step_is_power(inv, &steps[i], on))) continue;
            hit = i;
            if (on) break;
        }
    }
    if (hit == to) return;
    uint32_t ready = on && dev->power_on_delay > 0 ? (uint32_t)dev->power_on_delay : 0;
    for (size_t i = hit; on && i < to; i++) ready += steps[i].delay_ms + steps[i].hold_ms;
    set_power(inv, &steps[hit], dev->id, on ? ORCH_DIR_ON : ORCH_DIR_OFF, ready);
}

/* A power command in an activity's own sequence, a stop's (on = 0) or a start's (a toggle: that
 * way); a power off of a device that is not on changes nothing */
static void mark_sequence_step(const struct ir_inventory *inv, orch_step_t *s, int on,
                               const struct activity_item *current) {
    int dir = step_is_power(inv, s, on) ? on : step_is_power(inv, s, !on) ? !on : -1;
    const struct ir_device *dev = dir >= 0 ? inv_device(inv, s->device_id) : NULL;
    if (!dev || (!dir && !dev_on(dev->id, current))) return;
    set_power(inv, s, dev->id, dir ? ORCH_DIR_ON : ORCH_DIR_OFF,
              dir ? s->delay_ms + s->hold_ms + (dev->power_on_delay > 0 ? (uint32_t)dev->power_on_delay : 0) : 0);
}

/* The steps from..*count that power dev off wait for the end of its warm-up: they become steps of the
 * tail, with their gaps (target_time_ms: the warm-up's end, from the plan's begin, until
 * held_steps_place()). 0: they stay: no room, or their power command is confirmed. */
static int hold_power_off(orch_step_t *steps, size_t from, size_t *count, uint32_t rest, orch_bg_step_t *bg,
                          size_t *bg_count, size_t max_bg) {
    if (!bg || *bg_count + (*count - from) > max_bg) return 0;
    int hold = 0;
    for (size_t i = from; i < *count; i++) hold = hold || (steps[i].power_dir == ORCH_DIR_OFF && unconfirmed(&steps[i]));
    if (!hold) return 0;
    uint32_t offset = 0;
    for (size_t i = from; i < *count; i++) {
        if (steps[i].type != STEP_ACT_DELAY) {
            orch_bg_step_t *b = &bg[(*bg_count)++];
            memset(b, 0, sizeof(*b));
            b->step = steps[i];
            b->step.held = 1;
            b->relative_offset_ms = offset;
            b->target_time_ms = rest;
            b->anchor_step = 4;
        }
        offset += steps[i].delay_ms + steps[i].hold_ms;
    }
    *count = from;
    return 1;
}

/* The Switched marker is at switched_ms: the held steps get their time after it */
static void held_steps_place(orch_bg_step_t *bg, size_t count, uint32_t switched_ms) {
    for (size_t b = 0; bg && b < count; b++) {
        if (bg[b].target_time_ms > switched_ms) bg[b].relative_offset_ms += (uint32_t)bg[b].target_time_ms - switched_ms;
        bg[b].target_time_ms = 0;
    }
}

static int is_power_off_of(const orch_step_t *s, const char *dev_id) {
    return s->power_dir == ORCH_DIR_OFF && strcmp(s->power_dev, dev_id) == 0;
}

/* The plan sends the device a power off before its warm-up is over (rest). A stop tail's
 * steps begin at stop_ms, a start tail's at switched_ms. */
static int off_too_early(const orch_step_t *steps, size_t count, const orch_bg_step_t *bg, size_t bg_count,
                         uint32_t stop_ms, uint32_t switched_ms, const char *dev_id, uint32_t rest) {
    uint32_t t = 0;
    for (size_t i = 0; i < count && t < rest; i++) {
        if (is_power_off_of(&steps[i], dev_id)) return 1;
        if (steps[i].level) continue; /* the shortest way through the If steps */
        t += steps[i].delay_ms + steps[i].hold_ms;
    }
    for (size_t b = 0; b < bg_count; b++) {
        t = (bg[b].anchor_step == 1 ? stop_ms : switched_ms) + bg[b].relative_offset_ms;
        if (t < rest && is_power_off_of(&bg[b].step, dev_id)) return 1;
    }
    return 0;
}

/* The devices whose power off goes out, or went out, during their warm-up: once more when it is over */
static void off_again_steps(const struct ir_inventory *inv, const struct activity_item *entering_act,
                            const struct activity_item *entering_devs, const orch_step_t *steps, size_t count,
                            uint32_t stop_ms, uint32_t switched_ms, orch_bg_step_t *bg, size_t *bg_count,
                            size_t max_bg) {
    for (size_t i = 0; bg && i < s_warm_n + s_early_n; i++) {
        const orch_warm_t *h = i < s_warm_n ? &s_warm[i] : &s_early[i - s_warm_n];
        if (i >= s_warm_n && hint_any(h->device_id)) continue; /* it had its turn */
        const uint32_t rest = h->off ? h->rest_ms : off_rest(h->device_id, h);
        const struct ir_device *dev = rest ? inv_device(inv, h->device_id) : NULL;
        char bt_host[32];
        if (!dev || dev->is_power_always_on || dev->power_on_delay <= 0 || act_has(entering_devs, dev->id) || start_uses(inv, entering_act, dev->id) ||
            hw_device_bt_host(dev->id, bt_host, sizeof(bt_host))) continue;
        if (!h->off && !off_too_early(steps, count, bg, *bg_count, stop_ms, switched_ms, dev->id, rest)) continue;
        if (!has_room(*bg_count, max_bg)) return;
        orch_bg_step_t *b = &bg[*bg_count];
        memset(b, 0, sizeof(*b));
        if (!discrete_off_step(inv, dev, &b->step) || !unconfirmed(&b->step)) continue;
        set_power(inv, &b->step, dev->id, ORCH_DIR_OFF, 0);
        b->step.off_again = b->step.held = 1;
        b->relative_offset_ms = rest > switched_ms ? rest - switched_ms : 0;
        b->anchor_step = 4;
        (*bg_count)++;
    }
}

/* The device powers on with a command its power-on sequence knows no class for: a key that wakes it
 * ("Home", "Wake"), the only kind of command that sequence has for the power */
static int is_wake_key(const struct ir_inventory *inv, const struct ir_device *dev, const char *command) {
    if (!in_power_seq(dev, command, 1)) return 0;
    for (int k = 0; k < dev->power_on_count; k++) {
        if (dev->power_on_steps[k].command[0] && cmd_is_power(inv, dev->id, dev->power_on_steps[k].command, 1)) return 0;
    }
    return 1;
}

/* The input the device's inputs list (docs/API.md 3.2) names the command for (sr_input_key()), 0 when
 * it names none */
static uint32_t input_of_command(const char *dev_id, const char *command) {
    config_store_lock();
    unsigned revision = 0;
    int pos = 0;
    uint32_t hit = 0;
    const cJSON *inputs = NULL, *e = NULL;
    (void)config_input_profile(dev_id, &revision, &pos, &inputs);
    cJSON_ArrayForEach(e, inputs) {
        const char *c = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "command"));
        if (!hit && c && strcasecmp(c, command) == 0)
            hit = sr_input_key(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "name")));
    }
    config_store_unlock();
    return hit;
}

/* When the device state leaves the step out (the skip table, design 5.3): a power on whose device is
 * on, a toggle whose device is as the sequence wants it (on: 1 a start's, 0 a stop's), an input that is
 * selected. */
static void skip_rule(const struct ir_inventory *inv, orch_step_t *s, int on) {
    if (s->type != STEP_ACT_DEVICE_CMD || !s->device_id[0]) return;
    int is_on = step_is_power(inv, s, 1), is_off = step_is_power(inv, s, 0);
    if (is_on || is_off) {
        if (is_on && is_off) s->skip = on ? ORCH_SKIP_ON : ORCH_SKIP_TOGGLE_OFF;
        else if (is_on) skip_discrete(s, ORCH_SKIP_ON);
        else s->skip = ORCH_SKIP_NEVER;
        return;
    }
    s->input_key = input_of_command(s->device_id, s->command_name);
    char cls[16] = "";
    if (!s->input_key && s->value[0] == 's' && /* a Home Assistant select's option (step_value.h) */
        hw_device_command_ha_class_ref(s->device_id, 0, s->command_id[0] ? s->command_id : NULL,
                                       s->command_name[0] ? s->command_name : NULL,
                                       s->transport[0] ? s->transport : NULL, s->plugin[0] ? s->plugin : NULL,
                                       cls, sizeof(cls)) && strcmp(cls, "input") == 0)
        s->input_key = sr_input_key(s->value + 1);
    if (s->input_key) skip_discrete(s, ORCH_SKIP_INPUT);
}

/* Whether the step's command may be sent again after it failed, by its class (design section 6) */
static int retry_rule(const struct ir_inventory *inv, const orch_step_t *s) {
    if (s->type != STEP_ACT_DEVICE_CMD || !s->device_id[0]) return ORCH_RETRY_NO;
    int kind_on = step_is_power(inv, s, 1), kind_off = step_is_power(inv, s, 0);
    if (kind_on || kind_off) return kind_on && kind_off ? ORCH_RETRY_STATE : ORCH_RETRY_YES;
    const struct ir_device *dev = inv_device(inv, s->device_id);
    const struct ir_command *c = dev_command(dev, s->command_name);
    char cls[16];
    if (c) snprintf(cls, sizeof(cls), "%s", c->cls);
    else ha_command_class(NULL, s->command_name, cls, sizeof(cls));
    if (strcmp(cls, "input") == 0 || strcmp(cls, "wake") == 0) return ORCH_RETRY_YES;
    if (strcmp(cls, "action") != 0 || (c && c->cls_set)) return ORCH_RETRY_NO;
    return input_of_command(s->device_id, s->command_name) || (dev && is_wake_key(inv, dev, s->command_name))
               ? ORCH_RETRY_YES : ORCH_RETRY_NO;
}

static void set_retry_rule(const struct ir_inventory *inv, orch_step_t *s) {
    if (s->macro_group && s->complete == STEP_COMPLETE_VERIFIED) return; /* the macro's (expand_step()) */
    if (s->on_fail == STEP_ON_FAIL_RETRY) s->retry = (uint8_t)retry_rule(inv, s);
}

/* The device's command switches its power, or wakes it: by its class, or as a key of its power-on sequence */
static int powers(const struct ir_inventory *inv, const char *dev_id, const char *name) {
    const struct ir_device *dev = inv_device(inv, dev_id);
    const struct ir_command *c = dev_command(dev, name);
    return name[0] && (cmd_is_power(inv, dev_id, name, 1) || cmd_is_power(inv, dev_id, name, 0) ||
                       (c && strcmp(c->cls, "wake") == 0) || (dev && is_wake_key(inv, dev, name)));
}

/* A command of a branch that switches the device's power or wakes it. A save refuses it (orch_sequence_check());
 * one whose class or macro changed after that is left out: whether it goes out would depend on the condition, and
 * the list of the devices that are on does not (design 4.1). */
static int branch_power(const struct ir_inventory *inv, const char *dev_id, const char *command_id, const char *command,
                        const char *transport, const char *plugin, int *macro_steps) {
    if (macro_steps) *macro_steps = 0;
    if (!dev_id[0] || (!command[0] && !command_id[0])) return 0;
    int power = powers(inv, dev_id, command);
    hw_macro_step_t ms[HW_MACRO_MAX_STEPS];
    cJSON *cmd = hw_device_command_copy_ref(dev_id, 0, command_id[0] ? command_id : NULL, command[0] ? command : NULL,
                                            transport[0] ? transport : NULL, plugin[0] ? plugin : NULL);
    /* by its id it can have another name by now */
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd, "name"));
    if (name && !power) power = powers(inv, dev_id, name);
    int n = hw_macro_parse_steps(cmd, ms, HW_MACRO_MAX_STEPS);
    cJSON_Delete(cmd);
    const struct ir_device *dev = inv_device(inv, dev_id);
    for (int k = 0; k < n && !power; k++) {
        const char *c = ms[k].command;
        for (int j = 0; dev && !ms[k].is_delay && ms[k].command_id[0] && j < dev->command_count; j++)
            if (strcmp(dev->commands[j].id, ms[k].command_id) == 0) c = dev->commands[j].name;
        power = !ms[k].is_delay && powers(inv, dev_id, c);
    }
    if (macro_steps && n > 0) *macro_steps = n;
    return power;
}

/* One sequence of an activity as the builder reads it */
typedef struct {
    const struct activity_inventory *acts;
    const struct ir_inventory *ir;              /* NULL: none */
    const struct activity_item *leaving, *entering; /* whose devices are on before and after, NULL PowerOff */
    const struct activity_step *steps;
    int count, on;                              /* on: a start sequence, 0: a stop sequence */
    int from;                                   /* the first step that is not done yet */
    const uint8_t *branch;                      /* the branches the If steps before it took */
} seq_build_t;

/* The level of step k among the If steps that are still to be decided; -1: a branch that was not taken */
static int seq_level(const seq_build_t *q, int k) {
    int level = q->steps[k].level;
    for (int p = q->steps[k].parent - 1, b = q->steps[k].branch; p >= 0; b = q->steps[p].branch, p = q->steps[p].parent - 1) {
        if (p >= q->from) continue;
        if (!q->branch || q->branch[p] != b) return -1;
        level--;
    }
    return level;
}

/* Step k of the sequence as the step out of the plan, with prefix before its description. 0: it is left out.
 * main: the plan so far. */
static int seq_step(const seq_build_t *q, int k, const char *prefix, const orch_step_t *main, size_t main_count,
                    orch_step_t *out) {
    const struct activity_step *st = &q->steps[k];
    const int level = seq_level(q, k), power_on = q->on && q->entering;
    if (level < 0 || shared_device_power_step(q->ir, st, q->leaving, q->entering, q->on)) return 0;
    if (power_on ? warm_power_on_step(q->ir, st, main, main_count) : cold_power_off_step(q->ir, st)) return 0;
    if (st->level && branch_power(q->ir, st->device_id, st->command_id, st->command, st->transport, st->plugin, NULL)) {
        printf("[!] Orch: %s of device %s left out: a power command cannot be in a branch\n", st->command, st->device_id);
        return 0;
    }
    size_t n = 0;
    append_orch_step(out, &n, st, prefix);
    out->level = (uint8_t)level;
    if (st->cond) {
        out->cond = q->acts->conds[st->cond - 1];
        out->if_nr = (uint8_t)(k + 1);
        return 1;
    }
    mark_sequence_step(q->ir, out, power_on, q->leaving);
    skip_rule(q->ir, out, power_on);
    return 1;
}

/* The steps after a Switched marker (the first of them is first), at their times from it. A branch begins at
 * its If step, and so do the steps after that one: how long the branch that runs takes (branch_ms) comes
 * on top when it is known. */
static void append_tail(const seq_build_t *q, int first, const char *prefix, int anchor, const orch_step_t *main,
                        size_t main_count, orch_bg_step_t *bg, size_t *bg_count, size_t max_bg) {
    uint32_t end = 0, branch_end[MAX_ACTIVITY_STEPS][2] = {{0}};
    int place[MAX_ACTIVITY_STEPS]; /* of each step in bg, -1 none */
    for (int k = first; k < q->count; k++) {
        const struct activity_step *st = &q->steps[k];
        const int parent = st->parent - 1;
        uint32_t *at = parent >= first ? &branch_end[parent][st->branch - 1] : &end;
        place[k] = -1;
        if (strcasecmp(st->type, "Delay") == 0) {
            *at += st->delay_ms ? (uint32_t)st->delay_ms : 50;
        } else if (bg && has_room(*bg_count, max_bg)) {
            orch_bg_step_t *b = &bg[*bg_count];
            memset(b, 0, sizeof(*b));
            if (!seq_step(q, k, prefix, main, main_count, &b->step)) continue;
            place[k] = (int)(*bg_count)++;
            b->relative_offset_ms = *at;
            b->anchor_step = anchor;
            if (st->cond) branch_end[k][0] = branch_end[k][1] = *at;
            *at += b->step.delay_ms + b->step.hold_ms;
        }
        if (parent >= first && place[parent] >= 0)
            bg[place[parent]].step.branch_ms[st->branch - 1] = *at - bg[place[parent]].relative_offset_ms;
    }
}

void orch_plan_times(const orch_step_t *steps, size_t count, const orch_bg_step_t *bg, size_t bg_count,
                     uint32_t *switched_at_ms, uint32_t *true_end_ms) {
    uint32_t t = 0, stop_ms = 0, switched_ms = 0;
    for (size_t i = 0; i < count; i++) {
        if (steps[i].type == STEP_ACT_STOP_SWITCHED) stop_ms = t;
        if (steps[i].type == STEP_ACT_SWITCHED) switched_ms = t;
        if (!steps[i].level && !steps[i].not_taken) t += steps[i].delay_ms + steps[i].hold_ms;
    }
    *switched_at_ms = *true_end_ms = switched_ms;
    for (size_t b = 0; b < bg_count; b++) {
        if (bg[b].step.level || bg[b].step.not_taken) continue;
        uint32_t end = (bg[b].anchor_step == 1 ? stop_ms : switched_ms) + bg[b].relative_offset_ms +
                       bg[b].step.delay_ms + bg[b].step.hold_ms;
        if (end > *true_end_ms) *true_end_ms = end;
    }
}

int orch_build_steps(const char *current_id, const char *target_id,
                     orch_step_t *main_steps, size_t max_main, size_t *main_count_out,
                     orch_bg_step_t *bg_steps, size_t max_bg, size_t *bg_count_out,
                     uint32_t *switched_at_ms, uint32_t *true_end_ms) {
    if (main_count_out) *main_count_out = 0;
    if (bg_count_out) *bg_count_out = 0;
    if (switched_at_ms) *switched_at_ms = 0;
    if (true_end_ms) *true_end_ms = 0;
    if (!main_steps || max_main == 0) return -1;
    s_cut = 0;
    /* The last main slot is kept for the "Activity switched" marker: when the stop and start
     * sequences filled the queue, the marker was left out, the start tail (anchored to it) never
     * ran and the Hub kept reporting that commands were still being sent. */
    const size_t max_with_marker = max_main;
    max_main = max_with_marker - 1;
    if (!target_id || !target_id[0]) target_id = ORCH_POWEROFF_ID;

    const char *leaving_id = (current_id && current_id[0]) ? current_id : ORCH_POWEROFF_ID;
    const char *entering_id = target_id;

    /* a takeover can go back to the activity the Hub is in (to PowerOff during a start from it) */
    const int back = strcmp(leaving_id, entering_id) == 0;
    if (back && !s_takeover) {
        return 0;
    }

    struct activity_inventory *act_inv = (struct activity_inventory *)calloc(1, sizeof(*act_inv));
    struct ir_inventory *ir_inv = (struct ir_inventory *)calloc(1, sizeof(*ir_inv));
    if (!act_inv || !ir_inv) {
        free(act_inv);
        free(ir_inv);
        return -1;
    }

    if (load_activity_inventory(act_inv) != 0) {
        free(act_inv);
        free(ir_inv);
        return -1;
    }

    int has_ir = (load_ir_inventory(ir_inv) == 0);

    struct activity_item *leaving_act = NULL;
    struct activity_item *entering_act = NULL;
    /* the target of the transition this one takes over, and an activity beside that ends with it */
    struct activity_item *cuts[2] = {NULL, NULL};
    for (int i = 0; i < act_inv->count; i++) {
        if (s_takeover && s_take.interrupted && strcmp(s_take.interrupted, ORCH_POWEROFF_ID) != 0 &&
            strcmp(act_inv->items[i].id, s_take.interrupted) == 0) cuts[0] = &act_inv->items[i];
        if (s_takeover && s_ends && strcmp(act_inv->items[i].id, s_ends) == 0) cuts[1] = &act_inv->items[i];
        if (strcmp(act_inv->items[i].id, leaving_id) == 0) leaving_act = &act_inv->items[i];
        if (strcmp(act_inv->items[i].id, entering_id) == 0) entering_act = &act_inv->items[i];
    }
    if (s_stays) { /* the PowerOff activity is for a Hub that is off */
        if (strcmp(leaving_id, ORCH_POWEROFF_ID) == 0) leaving_act = NULL;
        if (strcmp(entering_id, ORCH_POWEROFF_ID) == 0) entering_act = NULL;
    }

    /* For the power steps (sections 2 and 3) PowerOff means "no device is on". A configured
     * PowerOff activity ("-1", e.g. a migrated stock config) has devices and steps of its own:
     * counting them as on made a start skip their power on, and a power off switch on the
     * devices it lists and leave the running activity's shared devices on. */
    struct activity_item *leaving_devs = strcmp(leaving_id, ORCH_POWEROFF_ID) == 0 ? NULL : leaving_act;
    struct activity_item *entering_devs = strcmp(entering_id, ORCH_POWEROFF_ID) == 0 ? NULL : entering_act;
    for (size_t i = 0; i < s_warm_n; i++) s_warm[i].used = (uint8_t)act_has(leaving_devs, s_warm[i].device_id);

    /* The devices the plan can switch off. A takeover: the current activity's, the ones of the
     * activity that was being started, and those a transition before them left on, or with a
     * Bluetooth link still to be closed. */
    const char *from_devs[ORCH_WARM_MAX * 4];
    int from_n = 0;
    for (int i = 0; leaving_devs && i < leaving_devs->device_count; i++) from_devs[from_n++] = leaving_devs->device_ids[i];
    for (int c = 0; c < 2; c++) {
        for (int i = 0; cuts[c] && i < cuts[c]->device_count; i++) {
            const char *id = cuts[c]->device_ids[i];
            if (!act_has(leaving_devs, id) && !(c && act_has(cuts[0], id))) from_devs[from_n++] = id;
        }
    }
    if (s_takeover) {
        size_t listed = s_warm_n;
        /* what the interrupted switch did not list was on already: the activity being left uses it
         * too, or did when that switch began (the configuration can change meanwhile) */
        for (int c = 0; c < 2; c++) {
            for (int i = 0; s_warm && cuts[c] && i < cuts[c]->device_count && s_warm_n < ORCH_WARM_MAX; i++) {
                const char *id = cuts[c]->device_ids[i];
                if (act_has(leaving_devs, id) || hint_any(id)) continue;
                orch_warm_t *h = &s_warm[s_warm_n++];
                memset(h, 0, sizeof(*h));
                snprintf(h->device_id, sizeof(h->device_id), "%s", id);
                h->seq = 1;
            }
        }
        for (int i = 0; i < from_n; i++) state_to_hint(from_devs[i]);
        for (int i = 0; entering_devs && i < entering_devs->device_count; i++) state_to_hint(entering_devs->device_ids[i]);
        for (size_t i = 0; i < listed; i++) {
            const orch_warm_t *h = &s_warm[i];
            if (!h->seq || act_has(leaving_devs, h->device_id) || act_has(cuts[0], h->device_id) ||
                act_has(cuts[1], h->device_id)) continue;
            /* one that its state says off stays in the plan: a discrete power off is still sent */
            int was_on = !h->off;
            state_to_hint(h->device_id);
            if (was_on || !h->off || h->link) from_devs[from_n++] = h->device_id;
        }
    } else {
        for (int i = 0; i < from_n; i++) state_to_hint(from_devs[i]);
        for (int i = 0; entering_devs && i < entering_devs->device_count; i++) state_to_hint(entering_devs->device_ids[i]);
    }
    const int stop_done = s_takeover ? s_take.stop_done : 0;

    size_t main_count = 0;
    size_t bg_count = 0;
    uint32_t t_sim = 0;
    uint32_t t_sw1 = 0;
    uint32_t t_sw4 = 0;

    /* 1. Stop sequence of leaving activity (what a transition that is taken over sent of it is not
     * sent again) */
    if (leaving_act && leaving_act->stop_count > stop_done && !back) {
        int sw1_idx = -1;
        for (int k = 0; k < leaving_act->stop_count; k++) {
            if (strcasecmp(leaving_act->stop_steps[k].type, "Switched") == 0 ||
                strcasecmp(leaving_act->stop_steps[k].type, "ActivitySwitched") == 0 ||
                strcasecmp(leaving_act->stop_steps[k].command, "Switched") == 0) {
                sw1_idx = k;
                break;
            }
        }

        const seq_build_t q = {.acts = act_inv, .ir = has_ir ? ir_inv : NULL, .leaving = leaving_devs, .entering = entering_devs,
                               .steps = leaving_act->stop_steps, .count = leaving_act->stop_count, .on = 0,
                               .from = stop_done, .branch = s_takeover ? s_take.stop_branch : NULL};
        int stop_limit = (sw1_idx >= 0) ? sw1_idx : leaving_act->stop_count;
        for (int k = stop_done; k < stop_limit; k++) {
            orch_step_t *st = &main_steps[main_count]; /* at the limit: the marker's place */
            if (!seq_step(&q, k, "Stop", main_steps, main_count, st)) continue;
            if (!has_room(main_count, max_main)) break;
            main_count++;
            st->stop_idx = (uint16_t)(k + 1);
            if (!st->level) t_sim += st->delay_ms + st->hold_ms;
        }

        if (sw1_idx >= 0) {
            t_sw1 = t_sim;
            if (has_room(main_count, max_main)) {
                memset(&main_steps[main_count], 0, sizeof(orch_step_t));
                main_steps[main_count].type = STEP_ACT_STOP_SWITCHED;
                main_steps[main_count].delay_ms = 0;
                snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description), "Stop activity switched");
                main_count++;
            }
            append_tail(&q, sw1_idx + 1, "Stop tail", 1, main_steps, main_count, bg_steps, &bg_count, max_bg);
        }
    }

    /* Departing Bluetooth devices referenced by the entering activity's start sequence (e.g.
     * PowerOff's Stop/Sleep steps) must stay connected until those steps finish. */
    const struct ir_device *deferred_bt[32];
    size_t deferred_bt_n = 0;

    /* 2. Power OFF departing devices (in leaving_act, but not in entering_act; a takeover: that are
     * on, but not in entering_act) */
    if (has_ir) {
        for (int i = 0; i < from_n; i++) {
            const char *dev_id = from_devs[i];
            if (!act_has(entering_devs, dev_id)) {
                struct ir_device *dev = NULL;
                for (int j = 0; j < ir_inv->device_count; j++) {
                    if (strcmp(ir_inv->devices[j].id, dev_id) == 0) {
                        dev = &ir_inv->devices[j];
                        break;
                    }
                }
                if (!dev) continue;
                /* Stock firmware closes a Bluetooth device's link right after its power-off
                 * commands (also when the device stays powered or the stop sequence powered it
                 * off): the next start then has to connect again, and the new connection is what
                 * wakes a host such as an Android TV. A link left open while the host falls
                 * asleep swallows the next start's power-on key. */
                char bt_host[32];
                int bt_disconnect = hw_device_bt_host(dev->id, bt_host, sizeof(bt_host));
                int defer_bt = bt_disconnect && entering_targets_device(entering_act, dev->id) &&
                               deferred_bt_n < (sizeof(deferred_bt) / sizeof(deferred_bt[0]));
                if (dev->is_power_always_on) {
                    if (defer_bt) deferred_bt[deferred_bt_n++] = dev;
                    else if (bt_disconnect) append_bt_disconnect(main_steps, &main_count, max_main, dev, &t_sim);
                    continue;
                }

                int in_stop_seq = 0;
                for (int s = stop_done; !back && leaving_act && s < leaving_act->stop_count; s++) {
                    if (!leaving_act->stop_steps[s].level && strcmp(leaving_act->stop_steps[s].device_id, dev_id) == 0 &&
                        cmd_is_power(ir_inv, dev_id, leaving_act->stop_steps[s].command, 0)) {
                        in_stop_seq = 1;
                        break;
                    }
                }
                /* powered off by the device-power job or the transition this switch takes over, or
                 * never on: not sent (a toggle would switch it on); the link is still closed, as
                 * after a stop sequence's */
                const orch_warm_t *off = hint_entry(dev_id, 1);
                if (in_stop_seq || (!dev_on(dev_id, leaving_devs) && !(off && (off->by_state || off->again)))) {
                    if (defer_bt) deferred_bt[deferred_bt_n++] = dev;
                    else if (bt_disconnect) append_bt_disconnect(main_steps, &main_count, max_main, dev, &t_sim);
                    continue;
                }

                size_t first = main_count;
                const uint32_t t_first = t_sim;
                append_device_power(main_steps, &main_count, max_main, dev, 0, &t_sim);
                mark_device_power(ir_inv, main_steps, first, main_count, dev, 0);
                for (size_t k = first; k < main_count; k++) skip_rule(ir_inv, &main_steps[k], 0);
                const uint32_t rest = off_rest(dev_id, warm_entry(dev_id));
                if (rest > t_first && dev->power_on_delay > 0 && !bt_disconnect && !start_uses(ir_inv, entering_act, dev_id) &&
                    !discrete_off_step(ir_inv, dev, &main_steps[main_count]) && /* a free place: the marker's */
                    hold_power_off(main_steps, first, &main_count, rest, bg_steps, &bg_count, max_bg))
                    t_sim = t_first;
                if (defer_bt) deferred_bt[deferred_bt_n++] = dev;
                else if (bt_disconnect) append_bt_disconnect(main_steps, &main_count, max_main, dev, &t_sim);
            }
        }
    }

    /* 3. Power ON arriving devices (in entering_act, but not in leaving_act) */
    const size_t start_part = main_count;
    if (has_ir && entering_devs) {
        int max_warmup = 0;
        uint32_t kept_warmup = 0; /* the part that no step left out takes away */
        for (int i = 0; i < entering_act->device_count; i++) {
            const char *dev_id = entering_act->device_ids[i];
            int in_old = 0;
            if (leaving_devs) {
                for (int j = 0; j < leaving_act->device_count; j++) {
                    if (strcmp(leaving_act->device_ids[j], dev_id) == 0) { in_old = 1; break; }
                }
            }
            if (!in_old || taken_off(dev_id)) {
                struct ir_device *dev = NULL;
                for (int j = 0; j < ir_inv->device_count; j++) {
                    if (strcmp(ir_inv->devices[j].id, dev_id) == 0) {
                        dev = &ir_inv->devices[j];
                        break;
                    }
                }
                if (!dev || dev->is_power_always_on) continue;
                /* powered on by the device-power job this switch takes over: its warm-up is
                 * counted below, its power on is not sent again */
                if (warm_entry(dev_id)) continue;
                /* it went to sleep and its link is still open: closed first, as after every power
                 * off (section 2), or the key that wakes it is lost on the old link */
                const orch_warm_t *asleep = hint_entry(dev_id, 1);
                if (asleep && asleep->link) append_bt_disconnect(main_steps, &main_count, max_main, dev, &t_sim);

                int in_start_seq = 0;
                for (int s = 0; s < entering_act->start_count; s++) {
                    if (!entering_act->start_steps[s].level && strcmp(entering_act->start_steps[s].device_id, dev_id) == 0 &&
                        cmd_is_power(ir_inv, dev_id, entering_act->start_steps[s].command, 1)) {
                        in_start_seq = 1;
                        break;
                    }
                }
                if (in_start_seq) continue;

                size_t first = main_count;
                append_device_power(main_steps, &main_count, max_main, dev, 1, &t_sim);
                mark_device_power(ir_inv, main_steps, first, main_count, dev, 1);
                uint32_t warm = dev->power_on_delay > 0 ? (uint32_t)dev->power_on_delay : 0;
                if (dev->power_on_delay > max_warmup) {
                    max_warmup = dev->power_on_delay;
                }
                for (size_t k = first; k < main_count; k++) {
                    skip_rule(ir_inv, &main_steps[k], 1);
                    /* only here: in an activity's own sequence such a key does what it does ("Home") */
                    if (!main_steps[k].skip && is_wake_key(ir_inv, dev, main_steps[k].command_name))
                        skip_discrete(&main_steps[k], ORCH_SKIP_ON);
                    if (!main_steps[k].power_dev[0]) continue;
                    main_steps[k].warm_ms = warm;
                    warm = 0;
                }
                if (warm > kept_warmup) kept_warmup = warm;
            }
        }
        /* the rest of the warm-up of a device a taken-over job powered on, when this activity
         * uses it */
        for (int i = 0; i < entering_devs->device_count; i++) {
            const orch_warm_t *w = warm_entry(entering_devs->device_ids[i]);
            if (w && (int)w->rest_ms > max_warmup) max_warmup = (int)w->rest_ms;
            if (w && w->rest_ms > kept_warmup) kept_warmup = w->rest_ms;
        }
        if (max_warmup > 0 && has_room(main_count, max_main)) {
            memset(&main_steps[main_count], 0, sizeof(orch_step_t));
            main_steps[main_count].type = STEP_ACT_DELAY;
            main_steps[main_count].delay_ms = (uint32_t)max_warmup;
            main_steps[main_count].warmup = 1;
            main_steps[main_count].warm_ms = kept_warmup;
            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description), "Warmup delay %dms", max_warmup);
            t_sim += max_warmup;
            main_count++;
        }
    }

    /* 4. Start sequence of entering activity */
    if (entering_act && (entering_act->start_count > 0 || (entering_devs && entering_devs->input_count))) {
        int sw4_idx = -1;
        for (int k = 0; k < entering_act->start_count; k++) {
            if (strcasecmp(entering_act->start_steps[k].type, "Switched") == 0 ||
                strcasecmp(entering_act->start_steps[k].type, "ActivitySwitched") == 0 ||
                strcasecmp(entering_act->start_steps[k].command, "Switched") == 0) {
                sw4_idx = k;
                break;
            }
        }

        const seq_build_t q = {.acts = act_inv, .ir = has_ir ? ir_inv : NULL, .leaving = leaving_devs, .entering = entering_devs,
                               .steps = entering_act->start_steps, .count = entering_act->start_count, .on = 1};
        int start_limit = (sw4_idx >= 0) ? sw4_idx : entering_act->start_count;
        const char *pfx = (strcmp(entering_id, ORCH_POWEROFF_ID) == 0) ? "PowerOff" : "Starting";
        for (int k = 0; k < start_limit; k++) {
            orch_step_t *st = &main_steps[main_count];
            if (!seq_step(&q, k, pfx, main_steps, main_count, st)) continue;
            if (!has_room(main_count, max_main)) break;
            main_count++;
            if (!st->level) t_sim += st->delay_ms + st->hold_ms;
        }
        for (size_t d = 0; d < deferred_bt_n; d++) {
            append_bt_disconnect(main_steps, &main_count, max_main, deferred_bt[d], &t_sim);
        }

        /* Explicit power commands in a start sequence must run before its input selection. */
        append_inputs(entering_devs, ir_inv, main_steps, max_main, &main_count, &t_sim);
        t_sw4 = t_sim;
        if (main_count < max_with_marker) {
            memset(&main_steps[main_count], 0, sizeof(orch_step_t));
            main_steps[main_count].type = STEP_ACT_SWITCHED;
            main_steps[main_count].delay_ms = 0;
            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description), "Activity switched");
            main_count++;
        }

        if (sw4_idx >= 0)
            append_tail(&q, sw4_idx + 1, "Start tail", 4, main_steps, main_count, bg_steps, &bg_count, max_bg);
    } else {
        t_sw4 = t_sim;
        if (main_count < max_with_marker) {
            memset(&main_steps[main_count], 0, sizeof(orch_step_t));
            main_steps[main_count].type = STEP_ACT_SWITCHED;
            main_steps[main_count].delay_ms = 0;
            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description), "Activity switched");
            main_count++;
        }
    }

    for (size_t i = start_part; i < main_count; i++) main_steps[i].start_part = 1;
    held_steps_place(bg_steps, bg_count, t_sw4);
    if (has_ir)
        off_again_steps(ir_inv, entering_act, entering_devs, main_steps, main_count, t_sw1, t_sw4, bg_steps, &bg_count, max_bg);

    /* the macros of the sequences go out inline; the Switched points move by their steps */
    main_count = expand_main_macros(has_ir ? ir_inv : NULL, main_steps, main_count, max_with_marker);
    if (bg_steps) bg_count = expand_bg_macros(has_ir ? ir_inv : NULL, bg_steps, bg_count, max_bg);
    for (size_t i = 0; i < main_count; i++) set_retry_rule(has_ir ? ir_inv : NULL, &main_steps[i]);
    for (size_t b = 0; bg_steps && b < bg_count; b++) set_retry_rule(has_ir ? ir_inv : NULL, &bg_steps[b].step);
    for (size_t i = 0; i < main_count; i++) {
        if (main_steps[i].type != STEP_ACT_STOP_SWITCHED && main_steps[i].type != STEP_ACT_SWITCHED &&
            main_steps[i].type != STEP_ACT_IF && main_steps[i].type != STEP_ACT_INPUT_STAYS)
            main_steps[i].plan_ms = (main_steps[i].delay_ms ? main_steps[i].delay_ms : 50) +
                                    (main_steps[i].hold_ms ? hw_hold_clamp_ms((long)main_steps[i].hold_ms) : 0);
    }

    if (has_ir) free_ir_inventory(ir_inv);
    free_activity_inventory(act_inv);
    free(act_inv);
    free(ir_inv);

    uint32_t switched = 0, end = 0;
    orch_plan_times(main_steps, main_count, bg_steps, bg_steps ? bg_count : 0, &switched, &end);
    if (switched_at_ms) *switched_at_ms = switched;
    if (true_end_ms) *true_end_ms = end;
    for (size_t i = 0; i < main_count; i++) step_texts_whole(&main_steps[i]);
    for (size_t b = 0; bg_steps && b < bg_count; b++) step_texts_whole(&bg_steps[b].step);

    if (main_count_out) *main_count_out = main_count;
    if (bg_count_out) *bg_count_out = bg_count;
    return 0;
}

/* ---- the check of a save (orch_sequence_check()) ---------------------------------------------- */

typedef struct {
    const struct ir_inventory *inv;
    const char *problem;
    int steps; /* with the commands of every macro */
    char *why;
    size_t len;
} if_check_t;

static int check_leaf(const cJSON *leaf, void *user) {
    if_check_t *k = (if_check_t *)user;
    char id[32], host[32];
    const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(leaf, "value"));
    int is = cond_is_of(leaf);
    cond_device_id(cJSON_GetObjectItemCaseSensitive(leaf, "deviceId"), id, sizeof(id));
    if (!inv_device(k->inv, id)) k->problem = "a condition names a device that does not exist";
    else if (is == COND_IS_LINK && !hw_device_bt_host(id, host, sizeof(host)))
        k->problem = "link_up needs a device with a Bluetooth host";
    else if (is == COND_IS_INPUT && !config_input_exists(id, value))
        k->problem = "a condition names an input the device does not have";
    return k->problem != NULL;
}

/* step_list_fn */
static int check_list(cJSON *steps, const char *name, void *user) {
    if_check_t *k = (if_check_t *)user;
    const int in_branch = strchr(name, '[') != NULL;
    const cJSON *st;
    int i = -1;
    cJSON_ArrayForEach(st, steps) {
        char id[32], text[4][64];
        static const char *const fields[] = {"commandId", "command", "transport", "plugin"};
        int macro = 0;
        i++;
        if (step_is_if(st)) {
            k->steps++;
            cond_leaves_each(cJSON_GetObjectItemCaseSensitive(st, "when"), 1, check_leaf, k);
        } else {
            cond_device_id(cJSON_GetObjectItemCaseSensitive(st, "deviceId"), id, sizeof(id));
            for (int f = 0; f < 4; f++) {
                const char *v = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, fields[f]));
                snprintf(text[f], sizeof(text[f]), "%s", v ? v : "");
            }
            int power = branch_power(k->inv, id, text[0], text[1], text[2], text[3], &macro);
            if (in_branch && power) k->problem = "a power command cannot be in a branch";
            k->steps += macro ? macro : 1;
        }
        if (!k->problem) continue;
        snprintf(k->why, k->len, "%s[%d]: %s", name, i, k->problem);
        return -1;
    }
    return 0;
}

int orch_sequence_check(const cJSON *steps, const char *seq, char *why, size_t why_len) {
    const cJSON *st;
    int ifs = 0;
    cJSON_ArrayForEach(st, steps) ifs += step_is_if(st);
    if (!ifs) return 0;
    struct ir_inventory *inv = (struct ir_inventory *)calloc(1, sizeof(*inv));
    if (!inv || load_ir_inventory(inv) != 0) {
        free(inv);
        snprintf(why, why_len, "%s: not checked, out of memory", seq);
        return -1;
    }
    if_check_t k = {.inv = inv, .why = why, .len = why_len};
    int rc = step_lists_each((cJSON *)steps, seq, check_list, &k);
    free_ir_inventory(inv);
    free(inv);
    if (rc == 0 && k.steps >= ORCH_MAX_STEPS) {
        snprintf(why, why_len, "%s: more than %d steps with those of every branch and macro", seq, ORCH_MAX_STEPS - 1);
        rc = -1;
    }
    return rc;
}

/* The device's power as its state source sees it (docs/API.md 13.5): "on" or "off" when the
 * source gives a value and can see the device, "unknown" otherwise, "" when the device has no
 * state source (stateSource assumed) */
void orch_device_power_state(const char *device_id, char *out, size_t len) {
    out[0] = '\0';
    cJSON *arr = device_state_entries(device_id);
    const cJSON *e = cJSON_GetArrayItem(arr, 0);
    if (e) {
        const cJSON *p = cJSON_GetObjectItemCaseSensitive(e, "power");
        int avail = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(e, "available"));
        const char *v = cJSON_IsString(p) ? p->valuestring : NULL;
        snprintf(out, len, "%s", avail && v && (strcmp(v, "on") == 0 || strcmp(v, "off") == 0) ? v : "unknown");
    }
    cJSON_Delete(arr);
}

/* A step of a device's power sequence (or its power command) that is a power command of the
 * device, on (1) or off (0), the toggle counting for both: cmd_is_power(), so a HomeAssistant
 * device's by class (a scene named "Power" is not one, a toggle named "Flip" is) */
static int step_is_power(const struct ir_inventory *inv, const orch_step_t *s, int on) {
    return s->type == STEP_ACT_DEVICE_CMD && s->device_id[0] && cmd_is_power(inv, s->device_id, s->command_name, on);
}

/* A power toggle: a power command of both directions */
static int step_is_power_toggle(const struct ir_inventory *inv, const orch_step_t *s) {
    return step_is_power(inv, s, 1) && step_is_power(inv, s, 0);
}

int orch_step_power_on_kind(const struct ir_inventory *inv, const orch_step_t *s) {
    if (s->type != STEP_ACT_DEVICE_CMD || !s->device_id[0]) return ORCH_POWER_NONE;
    /* a Home Assistant command (also a Combined device's) by its class, never by its name (12.2) */
    char cls[16];
    if (hw_device_command_ha_class_ref(s->device_id, 0, s->command_id[0] ? s->command_id : NULL,
                                       s->command_name[0] ? s->command_name : NULL,
                                       s->transport[0] ? s->transport : NULL, s->plugin[0] ? s->plugin : NULL,
                                       cls, sizeof(cls)))
        return strcmp(cls, "power_toggle") == 0 ? ORCH_POWER_TOGGLE
               : strcmp(cls, "power_on") == 0   ? ORCH_POWER_ON
                                                : ORCH_POWER_NONE;
    if (step_is_power_toggle(inv, s)) return ORCH_POWER_TOGGLE;
    return step_is_power(inv, s, 1) ? ORCH_POWER_ON : ORCH_POWER_NONE;
}

/* A power on that is a macro with a power toggle in it (PowerToggle, a wait, an input): not a discrete
 * one, to a device that is on it is the toggle */
static int macro_toggles(const struct ir_inventory *inv, const orch_step_t *s) {
    if (s->type != STEP_ACT_DEVICE_CMD || !s->device_id[0]) return 0;
    hw_macro_step_t ms[HW_MACRO_MAX_STEPS];
    cJSON *cmd = hw_device_command_copy_ref(s->device_id, 0, s->command_id[0] ? s->command_id : NULL,
                                            s->command_name[0] ? s->command_name : NULL,
                                            s->transport[0] ? s->transport : NULL, s->plugin[0] ? s->plugin : NULL);
    int n = hw_macro_parse_steps(cmd, ms, HW_MACRO_MAX_STEPS), found = 0;
    cJSON_Delete(cmd);
    for (int k = 0; k < n && !found; k++)
        found = !ms[k].is_delay && ms[k].command[0] && cmd_is_power(inv, s->device_id, ms[k].command, 1) &&
                cmd_is_power(inv, s->device_id, ms[k].command, 0);
    return found;
}

/* orch_build_device_power with the inventory already loaded (orch_device_power_on_kind_inv) */
static int build_device_power_inv(const struct ir_inventory *ir_inv, const char *device_id, int on,
                                  orch_step_t *steps, size_t max, size_t *count_out,
                                  orch_device_power_info_t *info, int use_state) {
    if (count_out) *count_out = 0;
    if (!device_id || !device_id[0] || !steps || max < 3 || !count_out || !info) return -1;
    memset(info, 0, sizeof(*info));
    const struct ir_device *dev = NULL;
    for (int j = 0; j < ir_inv->device_count && !dev; j++) {
        if (strcmp(ir_inv->devices[j].id, device_id) == 0) dev = &ir_inv->devices[j];
    }
    if (!dev) return -5;
    snprintf(info->name, sizeof(info->name), "%s", dev->name);
    orch_device_power_state(dev->id, info->power_state, sizeof(info->power_state));

    size_t count = 0;
    uint32_t t_sim = 0;
    /* the last two places are kept for the warm-up and the link close */
    size_t max_cmds = max - 2;
    char bt_host[32];
    int bt_disconnect = hw_device_bt_host(dev->id, bt_host, sizeof(bt_host));
    if (dev->is_power_always_on) {
        /* nothing to switch; a power off still closes its Bluetooth link, as an activity does */
        snprintf(info->reason, sizeof(info->reason), "power_always_on");
    } else {
        append_device_power(steps, &count, max_cmds, dev, on, &t_sim);
        /* The skip table of docs/ACTIVITY_FSM_DESIGN.md 5.3: when the device state already shows
         * the result (device_state_view(): measured, and not from before the Hub's last command),
         * a toggle is left out (it would switch the device the wrong way), and on a power on the
         * warm-up. A PowerOn and a PowerOff are always sent: they do no harm, and the state can lag
         * the device. "unknown", or no state source, leaves nothing out. */
        device_view_t v;
        device_state_view(dev->id, &v);
        int matches = use_state && v.power == (on ? 1 : 0);
        info->state_other = v.power == (on ? 0 : 1);
        info->power_on_delay = dev->power_on_delay > 0 ? (uint32_t)dev->power_on_delay : 0;
        size_t w = 0, cmds = 0;
        int after_skip = 0;
        for (size_t i = 0; i < count; i++) {
            if (matches && (step_is_power_toggle(ir_inv, &steps[i]) ||
                            (on && step_is_power(ir_inv, &steps[i], 1) && macro_toggles(ir_inv, &steps[i])))) {
                snprintf(info->reason, sizeof(info->reason), on ? "already_on" : "already_off");
                after_skip = 1;
                continue;
            }
            /* the wait a sequence has after the toggle (for the device to come up, or to go
             * down) goes with it (docs/ACTIVITY_FSM_DESIGN.md 5.3) */
            if (after_skip && steps[i].type == STEP_ACT_DELAY) continue;
            after_skip = 0;
            if (steps[i].type != STEP_ACT_DELAY) cmds++;
            int toggles = step_is_power_toggle(ir_inv, &steps[i]) || macro_toggles(ir_inv, &steps[i]);
            if (toggles) info->toggles = 1;
            /* which failed step uncounts the device (orch_tick): a power command of this direction */
            steps[i].power_cmd = (uint8_t)step_is_power(ir_inv, &steps[i], on);
            if (steps[i].power_cmd && !toggles) info->discrete = 1;
            if (steps[i].power_cmd) set_power(ir_inv, &steps[i], dev->id, on ? ORCH_DIR_ON : ORCH_DIR_OFF, 0);
            if (w != i) steps[w] = steps[i];
            w++;
        }
        count = w;
        /* a sequence without a command known as one (a "Home" key that wakes the device): its first, or
         * last, command switches the device, as in an activity; not when the state left the power
         * command out */
        size_t p = 0;
        while (p < count && !steps[p].power_cmd) p++;
        if (p == count && !info->reason[0]) {
            mark_device_power(ir_inv, steps, 0, count, dev, on);
            for (size_t i = 0; i < count; i++) steps[i].power_cmd = steps[i].power_dev[0] != 0;
        }
        /* a power command that is a macro: its steps go out inline, the warm-up after them */
        count = expand_main_macros(ir_inv, steps, count, max_cmds);
        for (size_t i = 0; i < count; i++) set_retry_rule(ir_inv, &steps[i]);
        info->power_steps = count;
        /* a sequence left with delays only (or none at all) sends nothing */
        if (cmds == 0) {
            count = 0;
            info->power_steps = 0;
            if (!info->reason[0]) snprintf(info->reason, sizeof(info->reason), "no_power_commands");
        } else if (on && dev->power_on_delay > 0 && matches) {
            /* the state shows the device on already: nothing waits for it to come up */
            snprintf(info->reason, sizeof(info->reason), "already_on");
        } else if (on && dev->power_on_delay > 0) {
            /* the device's warm-up, as an activity waits for it before its own steps */
            memset(&steps[count], 0, sizeof(orch_step_t));
            steps[count].type = STEP_ACT_DELAY;
            steps[count].delay_ms = (uint32_t)dev->power_on_delay;
            snprintf(steps[count].description, sizeof(steps[count].description), "Warmup delay %dms",
                     dev->power_on_delay);
            info->warmup_ms = (uint32_t)dev->power_on_delay;
            count++;
        }
    }
    /* the link close after the power off, as an activity closes it (orch_build_steps section 2) */
    if (!on && bt_disconnect) append_bt_disconnect(steps, &count, max, dev, &t_sim);
    uint32_t total = 0;
    for (size_t i = 0; i < count; i++) {
        /* built here, not by orch_build_steps(): their texts reach the plan and the button events too */
        step_texts_whole(&steps[i]);
        total += steps[i].delay_ms + steps[i].hold_ms;
    }
    info->duration_ms = total;
    *count_out = count;
    return 0;
}

int orch_build_device_power(const char *device_id, int on, orch_step_t *steps, size_t max,
                            size_t *count_out, orch_device_power_info_t *info, int use_state) {
    if (count_out) *count_out = 0;
    struct ir_inventory *ir_inv = (struct ir_inventory *)calloc(1, sizeof(*ir_inv));
    if (!ir_inv) return -1;
    if (load_ir_inventory(ir_inv) != 0) {
        free(ir_inv);
        return -1;
    }
    int rc = build_device_power_inv(ir_inv, device_id, on, steps, max, count_out, info, use_state);
    free_ir_inventory(ir_inv);
    free(ir_inv);
    return rc;
}

int orch_device_power_on_kind_inv(const struct ir_inventory *inv, const char *device_id) {
    if (!inv || !device_id || !inv_device(inv, device_id)) return -1;
    orch_step_t *steps = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
    orch_device_power_info_t info;
    size_t n = 0;
    int kind = -1;
    if (steps && build_device_power_inv(inv, device_id, 1, steps, ORCH_MAX_STEPS, &n, &info, 0) == 0) {
        kind = ORCH_POWER_NONE;
        for (size_t i = 0; i < n && kind != ORCH_POWER_TOGGLE; i++) {
            int k = orch_step_power_on_kind(inv, &steps[i]);
            if (k > kind) kind = k;
        }
    }
    free(steps);
    return kind;
}

/* How a step powers its device off: 0 not at all, 1 with a discrete power off, 2 with a toggle. A
 * Home Assistant command by its class (12.2); else PowerOff is discrete, and PowerToggle, Power and
 * a command that both power sequences of the device name are toggles, unless both are discrete
 * (cmd_is_power()). */
static int step_power_off_kind(const struct ir_inventory *inv, const orch_step_t *s) {
    if (s->type != STEP_ACT_DEVICE_CMD || !s->device_id[0]) return 0;
    char cls[16];
    if (hw_device_command_ha_class_ref(s->device_id, 0, s->command_id[0] ? s->command_id : NULL,
                                       s->command_name[0] ? s->command_name : NULL,
                                       s->transport[0] ? s->transport : NULL, s->plugin[0] ? s->plugin : NULL,
                                       cls, sizeof(cls)))
        return strcmp(cls, "power_toggle") == 0 ? 2 : strcmp(cls, "power_off") == 0 ? 1 : 0;
    if (step_is_power_toggle(inv, s)) return 2;
    return step_is_power(inv, s, 0) ? 1 : 0;
}

/* orch_build_off_resend with the inventories loaded */
static int build_off_resend_inv(const struct activity_inventory *acts, const struct ir_inventory *ir,
                                orch_step_t *steps, size_t max, size_t *count_out) {
    size_t count = 0;
    orch_step_t *dev_steps = (orch_step_t *)calloc(ORCH_MAX_STEPS, sizeof(orch_step_t));
    if (!dev_steps) return -1;
    /* every device once, in the order the activities list them */
    for (int a = 0; a < acts->count; a++) {
        const struct activity_item *act = &acts->items[a];
        for (int d = 0; d < act->device_count; d++) {
            const char *id = act->device_ids[d];
            int seen = 0;
            for (int pa = 0; pa <= a && !seen; pa++) {
                int lim = pa == a ? d : acts->items[pa].device_count;
                for (int pd = 0; pd < lim && !seen; pd++) seen = strcmp(acts->items[pa].device_ids[pd], id) == 0;
            }
            if (seen) continue;
            const struct ir_device *dev = inv_device(ir, id);
            if (!dev || dev->is_power_always_on) continue;
            char bt_host[32];
            if (hw_device_bt_host(dev->id, bt_host, sizeof(bt_host))) {
                printf("[*] Orch: power off again leaves out %s: a Bluetooth device\n", dev->name);
                continue;
            }
            orch_device_power_info_t info;
            size_t n = 0;
            if (build_device_power_inv(ir, id, 0, dev_steps, ORCH_MAX_STEPS, &n, &info, 0) != 0 || n == 0) continue;
            /* only a power off made of discrete power-off commands (and waits): a toggle would
             * switch a device that is off back on, and another command (a menu, a Bluetooth key)
             * may wake it */
            int ok = 1, cmds = 0;
            for (size_t i = 0; i < n && ok; i++) {
                if (dev_steps[i].type == STEP_ACT_DELAY) continue;
                ok = step_power_off_kind(ir, &dev_steps[i]) == 1;
                cmds++;
            }
            if (!ok || cmds == 0) {
                printf("[*] Orch: power off again leaves out %s: its power off is not a discrete PowerOff\n", dev->name);
                continue;
            }
            if (count + n > max) {
                printf("[*] Orch: power off again: no room for %s\n", dev->name);
                continue;
            }
            for (size_t i = 0; i < n; i++) {
                steps[count] = dev_steps[i];
                steps[count].power_cmd = 0;
                count++;
            }
        }
    }
    free(dev_steps);
    *count_out = count;
    return 0;
}

int orch_build_off_resend(orch_step_t *steps, size_t max, size_t *count_out) {
    if (count_out) *count_out = 0;
    if (!steps || !count_out) return -1;
    struct activity_inventory *acts = (struct activity_inventory *)calloc(1, sizeof(*acts));
    struct ir_inventory *ir = (struct ir_inventory *)calloc(1, sizeof(*ir));
    if (!acts || !ir || load_activity_inventory(acts) != 0) {
        free(acts);
        free(ir);
        return -1;
    }
    if (load_ir_inventory(ir) != 0) {
        free_activity_inventory(acts);
        free(acts);
        free(ir);
        return -1;
    }
    int rc = build_off_resend_inv(acts, ir, steps, max, count_out);
    free_ir_inventory(ir);
    free(ir);
    free_activity_inventory(acts);
    free(acts);
    return rc;
}
