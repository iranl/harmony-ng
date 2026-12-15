#ifndef HW_MACRO_H
#define HW_MACRO_H

#include "cJSON.h"

#define HW_MACRO_MAX_ACTIVE 8
#define HW_MACRO_MAX_STEPS  32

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
