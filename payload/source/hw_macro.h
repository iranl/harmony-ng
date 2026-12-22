#ifndef HW_MACRO_H
#define HW_MACRO_H

#include "cJSON.h"

#include <stdint.h>

#define HW_MACRO_MAX_ACTIVE 8
#define HW_MACRO_MAX_STEPS  32

/* One step of a device macro (its "macroSteps", docs/API.md 3.2): a wait, or a command of the
 * macro's device */
typedef struct {
    int is_delay;
    int stop_on_error;
    uint32_t delay_ms;
    uint32_t hold_ms;
    char command_id[32];
    char command[128];
    char transport[16];
    char plugin[64];
} hw_macro_step_t;

/* The steps of a macro command as the runner sends them, into out (at most max): a delay of
 * 0 or less is 500 ms, holds are clamped, a step that names a macro is left out (never
 * recursive), as is a step without a command. Returns the count, 0 when macro_cmd is no macro
 * or has no step to send. hw_macro_start() and an activity's steps (orchestrator_queue.c, which
 * sends a macro's steps in place of the macro) read a macro with it. */
int hw_macro_parse_steps(const cJSON *macro_cmd, hw_macro_step_t *out, int max);

/* Enqueue a device macro command (non-blocking, executed step-by-step by hw_macro_tick()).
 * The calling thread's Home Assistant context (g_ha_ctx: route, broker login, origin, slot) is
 * kept with the macro, and its steps are sent with it: a Home Assistant step gets the refusals
 * of docs/API.md 12.1 the command itself would get (port 8088, MQTT without a broker login).
 * Returns 0 on success, -1 on invalid arguments or full queue. */
int hw_macro_start(const char *device_id, const cJSON *macro_cmd);

/* Whether the Hub logs in to the broker now (hub_mqtt_broker_has_login): read at each step of a
 * macro started over MQTT. NULL (the unit tests): the login of the context that started it. */
void hw_macro_set_mqtt_login(int (*fn)(void));

/* Advance all active device macros (called from hub_daemon main loop). */
void hw_macro_tick(void);

/* Cancel all running device macros and release any active step hold. */
void hw_macro_cancel_all(void);

/* Cancel running device macros for a specific device_id and release any active step hold. */
void hw_macro_cancel_device(const char *device_id);

/* Number of currently active device macros (for tests/diagnostics). */
int hw_macro_active_count(void);

#endif /* HW_MACRO_H */
