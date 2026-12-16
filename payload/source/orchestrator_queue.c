#define _GNU_SOURCE
#include "orchestrator_queue.h"
#include "config_store.h"
#include "step_value.h"
/* a step's fixed value is copied whole from the stored step (12.4) */
_Static_assert(sizeof(((struct activity_step *)0)->value) == STEP_VALUE_MAX, "activity_step value size");
_Static_assert(sizeof(((orch_step_t *)0)->value) == STEP_VALUE_MAX, "orch_step_t value size");
#include "cJSON.h"
#include "hw_action.h"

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
 * orch_build_steps() ends both on a whole UTF-8 character with this, never on a split one */
static void step_texts_whole(orch_step_t *s) {
    s->description[utf8_cut_len(s->description, strlen(s->description))] = '\0';
    s->command_name[utf8_cut_len(s->command_name, strlen(s->command_name))] = '\0';
}

void append_orch_step(orch_step_t *steps, size_t *count, const struct activity_step *st, const char *prefix) {
    if (!steps || !count || !st || *count >= ORCH_MAX_STEPS) return;
    memset(&steps[*count], 0, sizeof(orch_step_t));
    if (strcasecmp(st->type, "Switched") == 0 ||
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
    } else {
        steps[*count].type = STEP_ACT_DEVICE_CMD;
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

/* The step that closes a departing device's Bluetooth link (see section 2 below) */
static void append_bt_disconnect(orch_step_t *steps, size_t *count, size_t max, const struct ir_device *dev,
                                 uint32_t *t_sim) {
    if (*count >= max) return;
    orch_step_t *s = &steps[*count];
    memset(s, 0, sizeof(*s));
    s->type = STEP_ACT_BTHID;
    snprintf(s->device_id, sizeof(s->device_id), "%s", dev->id);
    snprintf(s->command_name, sizeof(s->command_name), "DISCONNECT");
    s->delay_ms = 100;
    snprintf(s->description, sizeof(s->description), "Power off %s: close the Bluetooth link", dev->name);
    *t_sim += s->delay_ms;
    (*count)++;
}

static const struct ir_device *inv_device(const struct ir_inventory *inv, const char *id) {
    for (int j = 0; inv && j < inv->device_count; j++)
        if (strcmp(inv->devices[j].id, id) == 0) return &inv->devices[j];
    return NULL;
}

/* 1 when command is a power command of the device, on (1) or off (0), the toggle counting for
 * both: by name, and for a HomeAssistant device by its class only (docs/API.md 12.2: a scene named
 * "Power" is never a power command) */
static int cmd_is_power(const struct ir_inventory *inv, const char *dev_id, const char *command, int on) {
    const struct ir_device *dev = inv_device(inv, dev_id);
    if (dev && dev->is_ha) {
        for (int k = 0; k < dev->command_count; k++) {
            if (strcasecmp(dev->commands[k].name, command) != 0) continue;
            const char *cls = dev->commands[k].cls;
            return strcmp(cls, on ? "power_on" : "power_off") == 0 || strcmp(cls, "power_toggle") == 0;
        }
        return 0;
    }
    return strcasecmp(command, on ? "PowerOn" : "PowerOff") == 0 || strcasecmp(command, "PowerToggle") == 0 ||
           strcasecmp(command, "Power") == 0;
}

/* The command the engine sends to power the device on (1) or off (0) without a power sequence:
 * the discrete command, else the toggle; for a HomeAssistant device chosen by class (12.2), and
 * never one Home Assistant no longer exports (it would only answer 409) while another one is */
static const struct ir_command *power_cmd(const struct ir_device *dev, int on) {
    for (int pass = 0; pass < (dev->is_ha ? 2 : 1); pass++) {
        int skip_unexported = dev->is_ha && pass == 0;
        for (int k = 0; k < dev->command_count; k++) {
            const struct ir_command *c = &dev->commands[k];
            if (skip_unexported && c->unexported) continue;
            if (dev->is_ha ? strcmp(c->cls, on ? "power_on" : "power_off") == 0
                           : strcasecmp(c->name, on ? "PowerOn" : "PowerOff") == 0)
                return c;
        }
        for (int k = 0; k < dev->command_count; k++) {
            const struct ir_command *c = &dev->commands[k];
            if (skip_unexported && c->unexported) continue;
            if (dev->is_ha ? strcmp(c->cls, "power_toggle") == 0
                           : (strcasecmp(c->name, "PowerToggle") == 0 || strcasecmp(c->name, "Power") == 0))
                return c;
        }
    }
    return NULL;
}

/* A power command in a copied stop (on = 0) or start (on = 1) sequence for a device that both
 * activities use. Sections 2 and 3 below leave such a device alone, but the copied sequences
 * still switched it off and on again on every switch between the two (or toggled it off). */
static int shared_device_power_step(const struct ir_inventory *inv, const struct activity_step *st,
                                    const struct activity_item *a, const struct activity_item *b, int on) {
    if (!a || !b || !st->device_id[0]) return 0;
    if (!cmd_is_power(inv, st->device_id, st->command, on)) return 0;
    int in_a = 0, in_b = 0;
    for (int i = 0; i < a->device_count && !in_a; i++) in_a = (strcmp(a->device_ids[i], st->device_id) == 0);
    for (int i = 0; i < b->device_count && !in_b; i++) in_b = (strcmp(b->device_ids[i], st->device_id) == 0);
    if (in_a && in_b) {
        printf("[*] Orch: %s of device %s left out: both activities use it\n", st->command, st->device_id);
        return 1;
    }
    return 0;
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
    /* The last main slot is kept for the "Activity switched" marker: when the stop and start
     * sequences filled the queue, the marker was left out, the start tail (anchored to it) never
     * ran and the Hub kept reporting that commands were still being sent. */
    const size_t max_with_marker = max_main;
    max_main = max_with_marker - 1;
    if (!target_id || !target_id[0]) target_id = ORCH_POWEROFF_ID;

    const char *leaving_id = (current_id && current_id[0]) ? current_id : ORCH_POWEROFF_ID;
    const char *entering_id = target_id;

    if (strcmp(leaving_id, entering_id) == 0) {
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
    for (int i = 0; i < act_inv->count; i++) {
        if (strcmp(act_inv->items[i].id, leaving_id) == 0) leaving_act = &act_inv->items[i];
        if (strcmp(act_inv->items[i].id, entering_id) == 0) entering_act = &act_inv->items[i];
    }

    /* For the power steps (sections 2 and 3) PowerOff means "no device is on". A configured
     * PowerOff activity ("-1", e.g. a migrated stock config) has devices and steps of its own:
     * counting them as on made a start skip their power on, and a power off switch on the
     * devices it lists and leave the running activity's shared devices on. */
    struct activity_item *leaving_devs = strcmp(leaving_id, ORCH_POWEROFF_ID) == 0 ? NULL : leaving_act;
    struct activity_item *entering_devs = strcmp(entering_id, ORCH_POWEROFF_ID) == 0 ? NULL : entering_act;

    size_t main_count = 0;
    size_t bg_count = 0;
    uint32_t t_sim = 0;
    uint32_t t_sw1 = 0;
    uint32_t t_sw4 = 0;

    /* 1. Stop sequence of leaving activity */
    if (leaving_act && leaving_act->stop_count > 0) {
        int sw1_idx = -1;
        for (int k = 0; k < leaving_act->stop_count; k++) {
            if (strcasecmp(leaving_act->stop_steps[k].type, "Switched") == 0 ||
                strcasecmp(leaving_act->stop_steps[k].type, "ActivitySwitched") == 0 ||
                strcasecmp(leaving_act->stop_steps[k].command, "Switched") == 0) {
                sw1_idx = k;
                break;
            }
        }

        int stop_limit = (sw1_idx >= 0) ? sw1_idx : leaving_act->stop_count;
        for (int k = 0; k < stop_limit && main_count < max_main; k++) {
            if (shared_device_power_step(has_ir ? ir_inv : NULL, &leaving_act->stop_steps[k], leaving_devs, entering_devs, 0)) continue;
            append_orch_step(main_steps, &main_count, &leaving_act->stop_steps[k], "Stop");
            t_sim += main_steps[main_count - 1].delay_ms + main_steps[main_count - 1].hold_ms;
        }

        if (sw1_idx >= 0) {
            t_sw1 = t_sim;
            if (main_count < max_main) {
                memset(&main_steps[main_count], 0, sizeof(orch_step_t));
                main_steps[main_count].type = STEP_ACT_STOP_SWITCHED;
                main_steps[main_count].delay_ms = 0;
                snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description), "Stop activity switched");
                main_count++;
            }
            uint32_t cur_offset = 0;
            for (int k = sw1_idx + 1; k < leaving_act->stop_count; k++) {
                const struct activity_step *st = &leaving_act->stop_steps[k];
                int is_dl = (strcasecmp(st->type, "Delay") == 0);
                uint32_t dl = st->delay_ms ? (uint32_t)st->delay_ms : (is_dl ? 50 : 250);
                if (is_dl) {
                    cur_offset += dl;
                } else if (shared_device_power_step(has_ir ? ir_inv : NULL, st, leaving_devs, entering_devs, 0)) {
                    continue;
                } else if (bg_steps && bg_count < max_bg) {
                    orch_bg_step_t *b = &bg_steps[bg_count++];
                    memset(b, 0, sizeof(*b));
                    size_t dummy = 0;
                    append_orch_step(&b->step, &dummy, st, "Stop tail");
                    b->relative_offset_ms = cur_offset;
                    b->anchor_step = 1;
                    cur_offset += b->step.delay_ms + b->step.hold_ms;
                }
            }
        }
    }

    /* 2. Power OFF departing devices (in leaving_act, but not in entering_act) */
    if (has_ir && leaving_devs) {
        for (int i = 0; i < leaving_act->device_count && main_count < max_main; i++) {
            const char *dev_id = leaving_act->device_ids[i];
            int in_new = 0;
            if (entering_devs) {
                for (int j = 0; j < entering_act->device_count; j++) {
                    if (strcmp(entering_act->device_ids[j], dev_id) == 0) { in_new = 1; break; }
                }
            }
            if (!in_new) {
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
                if (dev->is_power_always_on) {
                    if (bt_disconnect) append_bt_disconnect(main_steps, &main_count, max_main, dev, &t_sim);
                    continue;
                }

                int in_stop_seq = 0;
                for (int s = 0; s < leaving_act->stop_count; s++) {
                    if (strcmp(leaving_act->stop_steps[s].device_id, dev_id) == 0 &&
                        cmd_is_power(ir_inv, dev_id, leaving_act->stop_steps[s].command, 0)) {
                        in_stop_seq = 1;
                        break;
                    }
                }
                if (in_stop_seq) {
                    if (bt_disconnect) append_bt_disconnect(main_steps, &main_count, max_main, dev, &t_sim);
                    continue;
                }

                if (dev->power_off_count > 0 && dev->power_off_steps) {
                    for (int k = 0; k < dev->power_off_count && main_count < max_main; k++) {
                        const struct activity_step *st = &dev->power_off_steps[k];
                        memset(&main_steps[main_count], 0, sizeof(orch_step_t));
                        if (strcasecmp(st->type, "Delay") == 0) {
                            main_steps[main_count].type = STEP_ACT_DELAY;
                            main_steps[main_count].delay_ms = st->delay_ms ? (uint32_t)st->delay_ms : 50;
                            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                                     "Power off %s: Delay %dms", dev->name, st->delay_ms);
                        } else if (strcasecmp(st->type, "BTCommand") == 0) {
                            main_steps[main_count].type = STEP_ACT_BTHID;
                            strncpy(main_steps[main_count].command_name, st->command, sizeof(main_steps[main_count].command_name) - 1);
                            main_steps[main_count].delay_ms = st->delay_ms > 0 ? (uint32_t)st->delay_ms : 250;
                            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                                     "Power off %s: %s", dev->name, st->command);
                        } else {
                            main_steps[main_count].type = STEP_ACT_DEVICE_CMD;
                            strncpy(main_steps[main_count].device_id, st->device_id, sizeof(main_steps[main_count].device_id) - 1);
                            strncpy(main_steps[main_count].command_name, st->command, sizeof(main_steps[main_count].command_name) - 1);
                            strncpy(main_steps[main_count].command_id, st->command_id, sizeof(main_steps[main_count].command_id) - 1);
                            strncpy(main_steps[main_count].transport, st->transport, sizeof(main_steps[main_count].transport) - 1);
                            strncpy(main_steps[main_count].plugin, st->plugin, sizeof(main_steps[main_count].plugin) - 1);
                            memcpy(main_steps[main_count].value, st->value, sizeof(main_steps[main_count].value));
                            main_steps[main_count].delay_ms = st->delay_ms > 0 ? (uint32_t)st->delay_ms : 250;
                            main_steps[main_count].hold_ms = step_hold_ms(st);
                            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                                     "Power off %s: %s", dev->name, st->command);
                        }
                        t_sim += main_steps[main_count].delay_ms + main_steps[main_count].hold_ms;
                        main_count++;
                    }
                } else {
                    const struct ir_command *pc = power_cmd(dev, 0);
                    const char *cmd_name = pc ? pc->name : NULL;
                    const char *cmd_id = pc ? pc->id : NULL;
                    if (cmd_name && main_count < max_main) {
                        memset(&main_steps[main_count], 0, sizeof(orch_step_t));
                        main_steps[main_count].type = STEP_ACT_DEVICE_CMD;
                        strncpy(main_steps[main_count].device_id, dev->id, sizeof(main_steps[main_count].device_id) - 1);
                        strncpy(main_steps[main_count].command_name, cmd_name, sizeof(main_steps[main_count].command_name) - 1);
                        if (cmd_id && cmd_id[0]) strncpy(main_steps[main_count].command_id, cmd_id, sizeof(main_steps[main_count].command_id) - 1);
                        main_steps[main_count].delay_ms = dev->inter_device_delay > 0 ? (uint32_t)dev->inter_device_delay : 250;
                        snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description), "Power off %s", dev->name);
                        t_sim += main_steps[main_count].delay_ms + main_steps[main_count].hold_ms;
                        main_count++;
                    }
                }
                if (bt_disconnect) append_bt_disconnect(main_steps, &main_count, max_main, dev, &t_sim);
            }
        }
    }

    /* 3. Power ON arriving devices (in entering_act, but not in leaving_act) */
    if (has_ir && entering_devs) {
        int max_warmup = 0;
        for (int i = 0; i < entering_act->device_count && main_count < max_main; i++) {
            const char *dev_id = entering_act->device_ids[i];
            int in_old = 0;
            if (leaving_devs) {
                for (int j = 0; j < leaving_act->device_count; j++) {
                    if (strcmp(leaving_act->device_ids[j], dev_id) == 0) { in_old = 1; break; }
                }
            }
            if (!in_old) {
                struct ir_device *dev = NULL;
                for (int j = 0; j < ir_inv->device_count; j++) {
                    if (strcmp(ir_inv->devices[j].id, dev_id) == 0) {
                        dev = &ir_inv->devices[j];
                        break;
                    }
                }
                if (!dev || dev->is_power_always_on) continue;

                int in_start_seq = 0;
                for (int s = 0; s < entering_act->start_count; s++) {
                    if (strcmp(entering_act->start_steps[s].device_id, dev_id) == 0 &&
                        cmd_is_power(ir_inv, dev_id, entering_act->start_steps[s].command, 1)) {
                        in_start_seq = 1;
                        break;
                    }
                }
                if (in_start_seq) continue;

                if (dev->power_on_count > 0 && dev->power_on_steps) {
                    for (int k = 0; k < dev->power_on_count && main_count < max_main; k++) {
                        const struct activity_step *st = &dev->power_on_steps[k];
                        memset(&main_steps[main_count], 0, sizeof(orch_step_t));
                        if (strcasecmp(st->type, "Delay") == 0) {
                            main_steps[main_count].type = STEP_ACT_DELAY;
                            main_steps[main_count].delay_ms = st->delay_ms ? (uint32_t)st->delay_ms : 50;
                            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                                     "Power on %s: Delay %dms", dev->name, st->delay_ms);
                        } else if (strcasecmp(st->type, "BTCommand") == 0) {
                            main_steps[main_count].type = STEP_ACT_BTHID;
                            strncpy(main_steps[main_count].command_name, st->command, sizeof(main_steps[main_count].command_name) - 1);
                            main_steps[main_count].delay_ms = st->delay_ms > 0 ? (uint32_t)st->delay_ms : 250;
                            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                                     "Power on %s: %s", dev->name, st->command);
                        } else {
                            main_steps[main_count].type = STEP_ACT_DEVICE_CMD;
                            strncpy(main_steps[main_count].device_id, st->device_id, sizeof(main_steps[main_count].device_id) - 1);
                            strncpy(main_steps[main_count].command_name, st->command, sizeof(main_steps[main_count].command_name) - 1);
                            strncpy(main_steps[main_count].command_id, st->command_id, sizeof(main_steps[main_count].command_id) - 1);
                            strncpy(main_steps[main_count].transport, st->transport, sizeof(main_steps[main_count].transport) - 1);
                            strncpy(main_steps[main_count].plugin, st->plugin, sizeof(main_steps[main_count].plugin) - 1);
                            memcpy(main_steps[main_count].value, st->value, sizeof(main_steps[main_count].value));
                            main_steps[main_count].delay_ms = st->delay_ms > 0 ? (uint32_t)st->delay_ms : 250;
                            main_steps[main_count].hold_ms = step_hold_ms(st);
                            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                                     "Power on %s: %s", dev->name, st->command);
                        }
                        t_sim += main_steps[main_count].delay_ms + main_steps[main_count].hold_ms;
                        main_count++;
                    }
                } else {
                    const struct ir_command *pc = power_cmd(dev, 1);
                    const char *cmd_name = pc ? pc->name : NULL;
                    const char *cmd_id = pc ? pc->id : NULL;
                    if (cmd_name && main_count < max_main) {
                        memset(&main_steps[main_count], 0, sizeof(orch_step_t));
                        main_steps[main_count].type = STEP_ACT_DEVICE_CMD;
                        strncpy(main_steps[main_count].device_id, dev->id, sizeof(main_steps[main_count].device_id) - 1);
                        strncpy(main_steps[main_count].command_name, cmd_name, sizeof(main_steps[main_count].command_name) - 1);
                        if (cmd_id && cmd_id[0]) strncpy(main_steps[main_count].command_id, cmd_id, sizeof(main_steps[main_count].command_id) - 1);
                        main_steps[main_count].delay_ms = dev->inter_device_delay > 0 ? (uint32_t)dev->inter_device_delay : 250;
                        snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description), "Power on %s", dev->name);
                        t_sim += main_steps[main_count].delay_ms + main_steps[main_count].hold_ms;
                        main_count++;
                    }
                }
                if (dev->power_on_delay > max_warmup) {
                    max_warmup = dev->power_on_delay;
                }
            }
        }
        if (max_warmup > 0 && main_count < max_main) {
            memset(&main_steps[main_count], 0, sizeof(orch_step_t));
            main_steps[main_count].type = STEP_ACT_DELAY;
            main_steps[main_count].delay_ms = (uint32_t)max_warmup;
            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description), "Warmup delay %dms", max_warmup);
            t_sim += max_warmup;
            main_count++;
        }
    }

    /* 4. Start sequence of entering activity */
    if (entering_act && entering_act->start_count > 0) {
        int sw4_idx = -1;
        for (int k = 0; k < entering_act->start_count; k++) {
            if (strcasecmp(entering_act->start_steps[k].type, "Switched") == 0 ||
                strcasecmp(entering_act->start_steps[k].type, "ActivitySwitched") == 0 ||
                strcasecmp(entering_act->start_steps[k].command, "Switched") == 0) {
                sw4_idx = k;
                break;
            }
        }

        int start_limit = (sw4_idx >= 0) ? sw4_idx : entering_act->start_count;
        const char *pfx = (strcmp(entering_id, ORCH_POWEROFF_ID) == 0) ? "PowerOff" : "Starting";
        for (int k = 0; k < start_limit && main_count < max_main; k++) {
            if (shared_device_power_step(has_ir ? ir_inv : NULL, &entering_act->start_steps[k], leaving_devs, entering_devs, 1)) continue;
            append_orch_step(main_steps, &main_count, &entering_act->start_steps[k], pfx);
            t_sim += main_steps[main_count - 1].delay_ms + main_steps[main_count - 1].hold_ms;
        }

        t_sw4 = t_sim;
        if (main_count < max_with_marker) {
            memset(&main_steps[main_count], 0, sizeof(orch_step_t));
            main_steps[main_count].type = STEP_ACT_SWITCHED;
            main_steps[main_count].delay_ms = 0;
            snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description), "Activity switched");
            main_count++;
        }

        if (sw4_idx >= 0) {
            uint32_t cur_offset = 0;
            for (int k = sw4_idx + 1; k < entering_act->start_count; k++) {
                const struct activity_step *st = &entering_act->start_steps[k];
                int is_dl = (strcasecmp(st->type, "Delay") == 0);
                uint32_t dl = st->delay_ms ? (uint32_t)st->delay_ms : (is_dl ? 50 : 250);
                if (is_dl) {
                    cur_offset += dl;
                } else if (shared_device_power_step(has_ir ? ir_inv : NULL, st, leaving_devs, entering_devs, 1)) {
                    continue;
                } else if (bg_steps && bg_count < max_bg) {
                    orch_bg_step_t *b = &bg_steps[bg_count++];
                    memset(b, 0, sizeof(*b));
                    size_t dummy = 0;
                    append_orch_step(&b->step, &dummy, st, "Start tail");
                    b->relative_offset_ms = cur_offset;
                    b->anchor_step = 4;
                    cur_offset += b->step.delay_ms + b->step.hold_ms;
                }
            }
        }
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

    if (has_ir) free_ir_inventory(ir_inv);
    free(act_inv);
    free(ir_inv);

    if (switched_at_ms) *switched_at_ms = t_sw4;
    uint32_t calculated_end = t_sw4;
    if (bg_steps) {
        for (size_t b = 0; b < bg_count; b++) {
            uint32_t base = (bg_steps[b].anchor_step == 1) ? t_sw1 : t_sw4;
            uint32_t finish = base + bg_steps[b].relative_offset_ms + bg_steps[b].step.delay_ms;
            if (finish > calculated_end) calculated_end = finish;
        }
    }
    if (true_end_ms) *true_end_ms = calculated_end;
    for (size_t i = 0; i < main_count; i++) step_texts_whole(&main_steps[i]);
    for (size_t b = 0; bg_steps && b < bg_count; b++) step_texts_whole(&bg_steps[b].step);

    if (main_count_out) *main_count_out = main_count;
    if (bg_count_out) *bg_count_out = bg_count;
    return 0;
}
