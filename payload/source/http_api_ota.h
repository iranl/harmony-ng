#ifndef HTTP_API_OTA_H
#define HTTP_API_OTA_H

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The update endpoints' logic, shared with the command channel (hub_cmd.c). Each returns a new
 * object (the REST reply). ota_update_check blocks while it checks (seconds). */
cJSON *ota_update_status(void);
cJSON *ota_update_check(const cJSON *params);
cJSON *ota_update_apply(const cJSON *params);
/* NULL when an update may start now; else the 409 reply: an update ends with a services restart,
 * which must not cut an activity switch in the middle (callers check it before ota_update_apply) */
cJSON *ota_update_apply_blocked(void);
/* 1 while an update runs or the services restart after it (update_state running or restarting) */
int ota_update_busy(void);
/* Adds the update state of GET /api/update-status to obj: updating, update_state (idle, running,
 * restarting, failed), update_run (the id of the last apply, while its record is there),
 * update_target (only when restarting) and update_error (only when failed);
 * not update_step, which changes with every line of the apply log. Reads the state files only;
 * any thread. Used by the hub object (hub_info_add_status_fields) and its update_state event. */
void ota_update_state_fields(cJSON *obj);

/* update.sh apply_kernel6: the last kernel write failed and left the kernel partition without a
 * bootable kernel (the header block is erased first). Until an apply succeeds: no reboot (the
 * system action reboot, factory reset, the Wi-Fi save with apply "reboot" and the USB storage
 * setup answer 409), and the update stays offered (the restarted daemon already reports the new
 * version). In /tmp: a restart, which this mark exists to prevent, would clear it. */
#define KERNEL_INCOMPLETE_FLAG "/tmp/harmony_kernel_incomplete"
int ota_kernel_incomplete(void);
/* update.sh apply_kernel6: the last update installed the package but did not write the kernel
 * (the old system stays whole, a reboot is safe). 1 with this mark or KERNEL_INCOMPLETE_FLAG:
 * the update stays offered, the same version may be applied again. On flash, so that the restart
 * the update allows keeps it; removed when an update records its version or writes the kernel.
 * It holds that version and counts only while that version runs. */
#define KERNEL_RETRY_FLAG "/data/harmony/kernel_retry"
int ota_kernel_retry(void);
/* At daemon start: a "restarting" state ends here (this start is the restart) */
void ota_update_state_init(void);

int http_api_ota_handle(int client_fd, const char *method, const char *clean_path,
                        const char *query, const char *body, const char *req);

#ifdef __cplusplus
}
#endif

#endif /* HTTP_API_OTA_H */
