#define _GNU_SOURCE
#include "orchestrator_queue.h"
#include "config_store.h"
#include "cJSON.h"
#include "hw_action.h"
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

/* The commands that switch one device on (on = 1) or off: its power-on or power-off sequence,
 * else its PowerOn or PowerOff command, else its PowerToggle or Power command. An activity
 * switch (sections 2 and 3 of orch_build_steps) and a single device (orch_build_device_power,
 * POST /api/device-power) build them here, so both send the same steps. */
static void append_device_power(orch_step_t *main_steps, size_t *count, size_t max_main,
                                const struct ir_device *dev, int on, uint32_t *t_sim) {
    size_t main_count = *count;
    const char *pfx = on ? "Power on" : "Power off";
    int seq_count = on ? dev->power_on_count : dev->power_off_count;
    const struct activity_step *seq = on ? dev->power_on_steps : dev->power_off_steps;
    if (seq_count > 0 && seq) {
        for (int k = 0; k < seq_count && main_count < max_main; k++) {
            const struct activity_step *st = &seq[k];
            memset(&main_steps[main_count], 0, sizeof(orch_step_t));
            if (strcasecmp(st->type, "Delay") == 0) {
                main_steps[main_count].type = STEP_ACT_DELAY;
                main_steps[main_count].delay_ms = st->delay_ms ? (uint32_t)st->delay_ms : 50;
                snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                         "%s %s: Delay %dms", pfx, dev->name, st->delay_ms);
            } else if (strcasecmp(st->type, "BTCommand") == 0) {
                main_steps[main_count].type = STEP_ACT_BTHID;
                strncpy(main_steps[main_count].command_name, st->command, sizeof(main_steps[main_count].command_name) - 1);
                main_steps[main_count].delay_ms = st->delay_ms > 0 ? (uint32_t)st->delay_ms : 250;
                snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                         "%s %s: %s", pfx, dev->name, st->command);
            } else {
                main_steps[main_count].type = STEP_ACT_DEVICE_CMD;
                strncpy(main_steps[main_count].device_id, st->device_id, sizeof(main_steps[main_count].device_id) - 1);
                strncpy(main_steps[main_count].command_name, st->command, sizeof(main_steps[main_count].command_name) - 1);
                strncpy(main_steps[main_count].command_id, st->command_id, sizeof(main_steps[main_count].command_id) - 1);
                strncpy(main_steps[main_count].transport, st->transport, sizeof(main_steps[main_count].transport) - 1);
                strncpy(main_steps[main_count].plugin, st->plugin, sizeof(main_steps[main_count].plugin) - 1);
                main_steps[main_count].delay_ms = st->delay_ms > 0 ? (uint32_t)st->delay_ms : 250;
                main_steps[main_count].hold_ms = step_hold_ms(st);
                snprintf(main_steps[main_count].description, sizeof(main_steps[main_count].description),
                         "%s %s: %s", pfx, dev->name, st->command);
            }
            *t_sim += main_steps[main_count].delay_ms + main_steps[main_count].hold_ms;
            main_count++;
        }
    } else {
        const char *cmd_name = NULL;
        const char *cmd_id = NULL;
        for (int k = 0; k < dev->command_count; k++) {
            if (strcasecmp(dev->commands[k].name, on ? "PowerOn" : "PowerOff") == 0) {
                cmd_name = dev->commands[k].name;
                cmd_id = dev->commands[k].id;
                break;
            }
        }
        if (!cmd_name) {
            for (int k = 0; k < dev->command_count; k++) {
                if (strcasecmp(dev->commands[k].name, "PowerToggle") == 0 ||
                    strcasecmp(dev->commands[k].name, "Power") == 0) {
                    cmd_name = dev->commands[k].name;
                    cmd_id = dev->commands[k].id;
                    break;
                }
            }
        }
        if (cmd_name && main_count < max_main) {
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

/* A power command in a copied stop (on = 0) or start (on = 1) sequence for a device that both
 * activities use. Sections 2 and 3 below leave such a device alone, but the copied sequences
 * still switched it off and on again on every switch between the two (or toggled it off). */
static int shared_device_power_step(const struct activity_step *st, const struct activity_item *a,
                                    const struct activity_item *b, int on) {
    if (!a || !b || !st->device_id[0]) return 0;
    if (strcasecmp(st->command, on ? "PowerOn" : "PowerOff") != 0 &&
        strcasecmp(st->command, "PowerToggle") != 0 && strcasecmp(st->command, "Power") != 0) return 0;
    int in_a = 0, in_b = 0;
    for (int i = 0; i < a->device_count && !in_a; i++) in_a = (strcmp(a->device_ids[i], st->device_id) == 0);
    for (int i = 0; i < b->device_count && !in_b; i++) in_b = (strcmp(b->device_ids[i], st->device_id) == 0);
    if (in_a && in_b) {
        printf("[*] Orch: %s of device %s left out: both activities use it\n", st->command, st->device_id);
        return 1;
    }
    return 0;
}

static orch_warm_t s_warm[ORCH_WARM_MAX];
static size_t s_warm_n;

void orch_build_set_warm(const orch_warm_t *warm, size_t n) {
    if (n > ORCH_WARM_MAX) n = ORCH_WARM_MAX;
    if (warm && n) memcpy(s_warm, warm, n * sizeof(*warm));
    s_warm_n = warm ? n : 0;
}

/* The entry of a device the takeover hint counts as on (off = 0) or off (off = 1), or NULL */
static const orch_warm_t *hint_entry(const char *dev_id, int off) {
    for (size_t i = 0; dev_id && i < s_warm_n; i++) {
        if (strcmp(s_warm[i].device_id, dev_id) == 0) return s_warm[i].off == off ? &s_warm[i] : NULL;
    }
    return NULL;
}

static const orch_warm_t *warm_entry(const char *dev_id) { return hint_entry(dev_id, 0); }

/* A power step (PowerOff, PowerToggle, Power) of a stop sequence, or of a configured PowerOff
 * activity's start sequence, for a device the hint counts as off: left out, it would send the
 * power off again (a toggle would switch it on) */
static int cold_power_off_step(const struct activity_step *st) {
    if (!st->device_id[0] || !hint_entry(st->device_id, 1)) return 0;
    if (strcasecmp(st->command, "PowerOff") != 0 && strcasecmp(st->command, "PowerToggle") != 0 &&
        strcasecmp(st->command, "Power") != 0) return 0;
    printf("[*] Orch: %s of device %s left out: a device-power job has just powered it off\n", st->command,
           st->device_id);
    return 1;
}

/* A start-sequence power step (PowerOn, PowerToggle, Power) of a device the hint counts as on:
 * left out, it would send the power on again (a toggle would switch it off). Only for an
 * activity: in a configured PowerOff activity ("-1") such a step switches the device off. */
static int warm_power_on_step(const struct activity_step *st) {
    if (!st->device_id[0] || !warm_entry(st->device_id)) return 0;
    if (strcasecmp(st->command, "PowerOn") != 0 && strcasecmp(st->command, "PowerToggle") != 0 &&
        strcasecmp(st->command, "Power") != 0) return 0;
    printf("[*] Orch: %s of device %s left out: a device-power job has just powered it on\n", st->command,
           st->device_id);
    return 1;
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
            if (shared_device_power_step(&leaving_act->stop_steps[k], leaving_devs, entering_devs, 0) ||
                cold_power_off_step(&leaving_act->stop_steps[k])) continue;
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
                } else if (shared_device_power_step(st, leaving_devs, entering_devs, 0) || cold_power_off_step(st)) {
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
                        (strcasecmp(leaving_act->stop_steps[s].command, "PowerOff") == 0 ||
                         strcasecmp(leaving_act->stop_steps[s].command, "PowerToggle") == 0 ||
                         strcasecmp(leaving_act->stop_steps[s].command, "Power") == 0)) {
                        in_stop_seq = 1;
                        break;
                    }
                }
                /* powered off by the device-power job this switch takes over: not sent again (a
                 * toggle would switch it on); the link is still closed, as after a stop sequence's */
                if (in_stop_seq || hint_entry(dev_id, 1)) {
                    if (bt_disconnect) append_bt_disconnect(main_steps, &main_count, max_main, dev, &t_sim);
                    continue;
                }

                append_device_power(main_steps, &main_count, max_main, dev, 0, &t_sim);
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
                /* powered on by the device-power job this switch takes over: its warm-up is
                 * counted below, its power on is not sent again */
                if (warm_entry(dev_id)) continue;

                int in_start_seq = 0;
                for (int s = 0; s < entering_act->start_count; s++) {
                    if (strcmp(entering_act->start_steps[s].device_id, dev_id) == 0 &&
                        (strcasecmp(entering_act->start_steps[s].command, "PowerOn") == 0 ||
                         strcasecmp(entering_act->start_steps[s].command, "PowerToggle") == 0 ||
                         strcasecmp(entering_act->start_steps[s].command, "Power") == 0)) {
                        in_start_seq = 1;
                        break;
                    }
                }
                if (in_start_seq) continue;

                append_device_power(main_steps, &main_count, max_main, dev, 1, &t_sim);
                if (dev->power_on_delay > max_warmup) {
                    max_warmup = dev->power_on_delay;
                }
            }
        }
        /* the rest of the warm-up of a device a taken-over job powered on, when this activity
         * uses it */
        for (int i = 0; i < entering_devs->device_count; i++) {
            const orch_warm_t *w = warm_entry(entering_devs->device_ids[i]);
            if (w && (int)w->rest_ms > max_warmup) max_warmup = (int)w->rest_ms;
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
            if (shared_device_power_step(&entering_act->start_steps[k], leaving_devs, entering_devs, 1) ||
                (entering_devs ? warm_power_on_step(&entering_act->start_steps[k])
                               : cold_power_off_step(&entering_act->start_steps[k]))) continue;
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
                } else if (shared_device_power_step(st, leaving_devs, entering_devs, 1) ||
                           (entering_devs ? warm_power_on_step(st) : cold_power_off_step(st))) {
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

/* A power command for that direction: PowerToggle or Power, or PowerOn (on) or PowerOff (off).
 * The steps are the device's own (a power sequence's steps always address their device,
 * parse_steps() in config_store.c). */
static int own_power_step(const orch_step_t *s, int on) {
    if (s->type != STEP_ACT_DEVICE_CMD) return 0;
    return orch_step_is_power_toggle(s) || strcasecmp(s->command_name, on ? "PowerOn" : "PowerOff") == 0;
}

/* The device's power as its state source sees it (docs/API.md 13.5): "on" or "off" when the
 * source gives a value and can see the device, "unknown" otherwise, "" when the device has no
 * state source (stateSource assumed) */
static void device_power_state(const char *device_id, char *out, size_t len) {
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

int orch_build_device_power(const char *device_id, int on, orch_step_t *steps, size_t max,
                            size_t *count_out, orch_device_power_info_t *info, int use_state) {
    if (count_out) *count_out = 0;
    if (!device_id || !device_id[0] || !steps || max < 3 || !count_out || !info) return -1;
    memset(info, 0, sizeof(*info));
    struct ir_inventory *ir_inv = (struct ir_inventory *)calloc(1, sizeof(*ir_inv));
    if (!ir_inv) return -1;
    if (load_ir_inventory(ir_inv) != 0) {
        free(ir_inv);
        return -1;
    }
    const struct ir_device *dev = NULL;
    for (int j = 0; j < ir_inv->device_count && !dev; j++) {
        if (strcmp(ir_inv->devices[j].id, device_id) == 0) dev = &ir_inv->devices[j];
    }
    if (!dev) {
        free_ir_inventory(ir_inv);
        free(ir_inv);
        return -5;
    }
    snprintf(info->name, sizeof(info->name), "%s", dev->name);
    device_power_state(dev->id, info->power_state, sizeof(info->power_state));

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
         * the result, and that state is measured (only a measured source gives "on" or "off";
         * a device without a state source, or assumed, gives ""), a toggle is left out (it would
         * switch the device the wrong way), and on a power on a PowerOn too (not needed). A
         * PowerOff is always sent: "everything off" must work when the state lags the device.
         * "unknown", or no state source, sends them, as an activity does. */
        int known = use_state && (strcmp(info->power_state, "on") == 0 || strcmp(info->power_state, "off") == 0);
        int matches = known && (strcmp(info->power_state, on ? "on" : "off") == 0);
        size_t w = 0, cmds = 0;
        int after_skip = 0;
        for (size_t i = 0; i < count; i++) {
            if (matches && (on ? own_power_step(&steps[i], 1) : orch_step_is_power_toggle(&steps[i]))) {
                snprintf(info->reason, sizeof(info->reason), on ? "already_on" : "already_off");
                after_skip = 1;
                continue;
            }
            /* the wait a sequence has after the toggle (for the device to come up, or to go
             * down) goes with it (docs/ACTIVITY_FSM_DESIGN.md 5.3) */
            if (after_skip && steps[i].type == STEP_ACT_DELAY) continue;
            after_skip = 0;
            if (steps[i].type != STEP_ACT_DELAY) cmds++;
            if (w != i) steps[w] = steps[i];
            w++;
        }
        count = w;
        info->power_steps = count;
        /* a sequence left with delays only (or none at all) sends nothing */
        if (cmds == 0) {
            count = 0;
            info->power_steps = 0;
            if (!info->reason[0]) snprintf(info->reason, sizeof(info->reason), "no_power_commands");
        } else if (on && dev->power_on_delay > 0 && !matches) {
            /* the device's warm-up, as an activity waits for it before its own steps; not when
             * the state shows the device on already (its power commands are left out, and the
             * steps left, an input for example, do not wait for it to come up) */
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
    free_ir_inventory(ir_inv);
    free(ir_inv);
    *count_out = count;
    return 0;
}
