#ifndef HW_MACRO_H
#define HW_MACRO_H

#include "cJSON.h"

#define HW_MACRO_MAX_ACTIVE 8
#define HW_MACRO_MAX_STEPS  32

/* Enqueue a device macro command (non-blocking, executed step-by-step by hw_macro_tick()).
 * Returns 0 on success, -1 on invalid arguments or full queue. */
int hw_macro_start(const char *device_id, const cJSON *macro_cmd);

/* Advance all active device macros (called from hub_daemon main loop). */
void hw_macro_tick(void);

/* Cancel all running device macros and release any active step hold. */
void hw_macro_cancel_all(void);

/* Cancel running device macros for a specific device_id and release any active step hold. */
void hw_macro_cancel_device(const char *device_id);

/* Number of currently active device macros (for tests/diagnostics). */
int hw_macro_active_count(void);

#endif /* HW_MACRO_H */
