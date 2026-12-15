#ifndef ORCHESTRATOR_QUEUE_H
#define ORCHESTRATOR_QUEUE_H

#include "orchestrator.h"
#include "config_store.h"
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A power toggle (PowerToggle or Power, any case): Help asks about it, and a device-power job
 * leaves it out when the device state shows its result */
static inline int orch_step_is_power_toggle(const orch_step_t *s) {
    return s->type == STEP_ACT_DEVICE_CMD &&
           (strcasecmp(s->command_name, "PowerToggle") == 0 || strcasecmp(s->command_name, "Power") == 0);
}

/* A power command for that direction: PowerToggle or Power, or PowerOn (on) or PowerOff (off).
 * A device-power job counts its device as not powered only when such a step could not be sent
 * (a failed input after the toggle does not count: the toggle went out). The steps are the
 * device's own (a power sequence's steps always address their device, parse_steps() in
 * config_store.c). */
static inline int orch_step_is_power_cmd(const orch_step_t *s, int on) {
    return orch_step_is_power_toggle(s) ||
           (s->type == STEP_ACT_DEVICE_CMD && strcasecmp(s->command_name, on ? "PowerOn" : "PowerOff") == 0);
}

void append_orch_step(orch_step_t *steps, size_t *count, const struct activity_step *st, const char *prefix);

/* Devices a device-power job (and the jobs it took over) has just powered (roadmap 3.13): an
 * activity switch that takes over such a job, in its warm-up or queued behind it, counts them as
 * on or off. For a device counted as on the builder leaves out its power-on steps (section 3 and
 * the start sequence's power steps) and, when the target activity uses it, waits the rest of its
 * warm-up (rest_ms) before the start sequence. For a device counted as off (off = 1) it leaves
 * out its power-off steps (section 2 and the stop sequence's power steps, and those of a
 * configured PowerOff activity's start sequence). Set and cleared by the orchestrator under its
 * queue lock, around orch_build_steps(); n = 0 clears it. A device is listed once, so the list
 * has room for every device: none is ever dropped. */
#define ORCH_WARM_MAX MAX_IR_DEVICES
typedef struct {
    char device_id[32];
    uint32_t rest_ms;
    int off;
} orch_warm_t;
void orch_build_set_warm(const orch_warm_t *warm, size_t n);

int orch_build_steps(const char *current_id, const char *target_id,
                     orch_step_t *main_steps, size_t max_main, size_t *main_count_out,
                     orch_bg_step_t *bg_steps, size_t max_bg, size_t *bg_count_out,
                     uint32_t *switched_at_ms, uint32_t *true_end_ms);

/* The steps that power one device on (on = 1) or off, as an activity switch builds them for it
 * (fills info's name, reason, power_state and duration_ms)
 * (append_device_power): its power sequence, else PowerOn or PowerOff, else PowerToggle or Power;
 * on: the device's warm-up (powerOnDelay) after them, unless the device state shows it on
 * already; off: the close of its Bluetooth host's link. When the measured device state already
 * shows the result, a toggle (and on a power on a PowerOn) is left out, with the delays right
 * after it; a PowerOff is always sent. use_state 0: the state leaves nothing out (it is still
 * reported in info). Returns 0 (count_out
 * may be 0: nothing to send, info->reason says why), -5 for an unknown device id, -1 on error. */
int orch_build_device_power(const char *device_id, int on, orch_step_t *steps, size_t max,
                            size_t *count_out, orch_device_power_info_t *info, int use_state);

#ifdef __cplusplus
}
#endif

#endif /* ORCHESTRATOR_QUEUE_H */
