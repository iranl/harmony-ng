#ifndef ORCHESTRATOR_QUEUE_H
#define ORCHESTRATOR_QUEUE_H

#include "orchestrator.h"
#include "config_store.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void append_orch_step(orch_step_t *steps, size_t *count, const struct activity_step *st, const char *prefix);

/* Devices known to be on or off whatever the activities say. A device-power job (and the jobs it
 * took over) has just powered them (roadmap 3.13): an activity switch that takes over such a job,
 * during its closing wait or queued behind it, counts them as on or off. For a device counted as on the builder leaves out its power-on steps (section 3 and
 * the start sequence's power steps) and, when the target activity uses it, waits the rest of its
 * warm-up (rest_ms) before the start sequence. For a device counted as off (off = 1) it leaves
 * out its power-off steps (section 2 and the stop sequence's power steps, and those of a
 * configured PowerOff activity's start sequence). Or a transition changed them, or was going to,
 * and another one takes over from it (seq, with orch_build_set_takeover()): then a device counted
 * as on that the new activity does not use is powered off, one counted as off that it uses is
 * powered on, and a Bluetooth link still to be closed is closed (link), whatever activity they
 * belong to. Set and cleared by the orchestrator under its
 * queue lock, around orch_build_steps(); NULL clears it. The array stays the caller's and has room
 * for ORCH_WARM_MAX entries: the builder writes used, and corrects and adds devices in a takeover. A
 * device is listed once, so none is ever dropped. */
#define ORCH_WARM_MAX MAX_IR_DEVICES
typedef struct {
    char device_id[32];
    uint32_t rest_ms; /* what is left of its warm-up; also of one powered off during it, which may not
                       * have heard that: the plan powers it off again then */
    int off;
    uint8_t seq;
    uint8_t link;
    uint8_t by_state; /* on or off because the device state says so (the builder sets it): its power
                       * steps stay in the plan and are looked at when their turn comes (the skip table,
                       * 5.3; a discrete power off is always sent, for a state that lags) */
    uint8_t again;    /* off by a device-power job that has ended, without a toggle: hours can have passed,
                       * so its discrete power off is sent again (does no harm) */
    uint8_t used;     /* set by the builder: the activity the Hub is in uses the device */
} orch_warm_t;
void orch_build_set_warm(orch_warm_t *warm, size_t n);
/* The devices whose warm-up a start left out because their state said on, with what would be left of it
 * (rest_ms). That state can be late, so a power off counts with it: it is sent again at its end, as for a
 * device of the list above. Nothing else looks at them. Set and cleared as the list above. */
void orch_build_set_early(const orch_warm_t *early, size_t n);
/* How many devices the array lists now, with those the builder added */
size_t orch_build_warm_count(void);
/* 1 when the last orch_build_steps() had steps that did not fit: they are not in the plan */
int orch_build_cut(void);

/* The next orch_build_steps() builds a plan that takes over (docs/ACTIVITY_FSM_DESIGN.md 3): from a
 * transition that runs, or from the tail of the last one, which is not sent. It goes from the
 * devices that are on (the list above, the device state, else the current
 * activity's devices) to the target, which can be the current activity. Set and cleared (NULL) as
 * the list above; a copy is kept, not the strings it points to. */
typedef struct {
    const char *interrupted; /* the target of the transition taken over, NULL: none, only a tail */
    int stop_done;           /* this many steps of the current activity's stop sequence are done: not
                              * sent again (ORCH_STOP_ALL: none of it is) */
    const uint8_t *stop_branch; /* the branches its If steps took, by their place in it from 0 (STEP_BRANCH_*):
                              * what is left of one goes on, and nothing of the other */
} orch_takeover_t;
#define ORCH_STOP_ALL 0x7fff
void orch_build_set_takeover(const orch_takeover_t *t);

/* Activities side by side (orch_set_parallel()). ends: another running activity that ends with this
 * plan (NULL: none); its devices count as on, and those the target does not use are switched off,
 * without that activity's own stop sequence. stays: an activity goes on running beside the plan, so a
 * configured PowerOff activity's sequences, which are for the whole Hub, stay out of it. Set and
 * cleared (NULL, 0) as the list above; ends only with orch_build_set_takeover(). */
void orch_build_set_beside(const char *ends, int stays);

/* What a save refuses in an activity's sequence with If steps because of the devices it names (docs/API.md
 * 4.6c): a power command in a branch, a condition no device can meet, more steps than a plan holds with every
 * macro's. The sequence has passed config_sequence_problem(). 0, or -1 with the step and the reason in why. */
int orch_sequence_check(const cJSON *steps, const char *seq, char *why, size_t why_len);

/* When a plan switches the activity and when its last step is over, both from its begin, without the steps
 * of branches that are not decided or not taken */
void orch_plan_times(const orch_step_t *steps, size_t count, const orch_bg_step_t *bg, size_t bg_count,
                     uint32_t *switched_at_ms, uint32_t *true_end_ms);

int orch_build_steps(const char *current_id, const char *target_id,
                     orch_step_t *main_steps, size_t max_main, size_t *main_count_out,
                     orch_bg_step_t *bg_steps, size_t max_bg, size_t *bg_count_out,
                     uint32_t *switched_at_ms, uint32_t *true_end_ms);

/* The steps that select the input with that key (sr_input_key()) on a device, as an activity's start has
 * them, but from the input from. 0; -1: the device has no such input, or no room. */
int orch_build_input(const char *device_id, uint32_t key, const char *from, orch_step_t *steps, size_t max, size_t *count);

/* The steps that power one device on (on = 1) or off, as an activity switch builds them for it
 * (fills info's name, reason, power_state and duration_ms)
 * (append_device_power): its power sequence, else PowerOn or PowerOff, else PowerToggle or Power
 * (for a HomeAssistant device chosen by class, as an activity chooses it);
 * on: the device's warm-up (powerOnDelay) after them, unless the device state shows it on
 * already; off: the close of its Bluetooth host's link. When the measured device state already
 * shows the result, a toggle (or a PowerOn that is a macro with a toggle in it) is left out, with the
 * delays right after it; any other PowerOn, and a PowerOff, is always sent. A power command is one by name, and for a HomeAssistant
 * device by class (a scene named "Power" is not one); each step that is one for that direction
 * has power_cmd set. use_state 0: the state leaves nothing out (it is still
 * reported in info). Returns 0 (count_out
 * may be 0: nothing to send, info->reason says why), -5 for an unknown device id, -1 on error. */
int orch_build_device_power(const char *device_id, int on, orch_step_t *steps, size_t max,
                            size_t *count_out, orch_device_power_info_t *info, int use_state);

/* A stop while the Hub is already off that asks for it (orch_power_off_ex, #534): the power-off steps sent again, as
 * orch_build_device_power builds them for each device an activity uses (each once, in the order
 * the activities list them), only for a device whose power off is made of discrete power-off
 * commands and waits: PowerOff by name, a Home Assistant power_off by class. Left out: a device
 * with isPowerAlwaysOn, a Bluetooth device (it has a Bluetooth host), and one whose power off
 * holds a toggle (it would switch an off device on) or any other command. The device state
 * leaves nothing out. Returns 0 (count_out may be 0: nothing to send), -1 on error. */
int orch_build_off_resend(orch_step_t *steps, size_t max, size_t *count_out);

/* How a step powers its device on (Help, docs/ACTIVITY_FSM_DESIGN.md 10): not at all, with a
 * discrete power on, or with a toggle (ORCH_POWER_*, orchestrator.h). A Home Assistant command by
 * its class; else PowerOn is discrete, PowerToggle, Power and a command that both power sequences
 * of the device name are toggles, unless both sequences are discrete (cmd_is_power()). */
int orch_step_power_on_kind(const struct ir_inventory *inv, const orch_step_t *s);

/* The device's power as its state source sees it (docs/API.md 13.5): "on" or "off" when the
 * source gives a value and can see the device, "unknown" otherwise, "" when the device has no
 * state source (stateSource assumed) */
void orch_device_power_state(const char *device_id, char *out, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* ORCHESTRATOR_QUEUE_H */
