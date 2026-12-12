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

void append_orch_step(orch_step_t *steps, size_t *count, const struct activity_step *st, const char *prefix);

int orch_build_steps(const char *current_id, const char *target_id,
                     orch_step_t *main_steps, size_t max_main, size_t *main_count_out,
                     orch_bg_step_t *bg_steps, size_t max_bg, size_t *bg_count_out,
                     uint32_t *switched_at_ms, uint32_t *true_end_ms);

/* The steps that power one device on (on = 1) or off, as an activity switch builds them for it
 * (fills info's name, reason, power_state and duration_ms)
 * (append_device_power): its power sequence, else PowerOn or PowerOff, else PowerToggle or Power;
 * on: the device's warm-up (powerOnDelay) after them; off: the close of its Bluetooth host's link.
 * A power toggle whose result the device state already shows is left out. Returns 0 (count_out
 * may be 0: nothing to send, info->reason says why), -5 for an unknown device id, -1 on error. */
int orch_build_device_power(const char *device_id, int on, orch_step_t *steps, size_t max,
                            size_t *count_out, orch_device_power_info_t *info);

#ifdef __cplusplus
}
#endif

#endif /* ORCHESTRATOR_QUEUE_H */
