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
/* The Hub's own check (ota_autocheck_daemon.c): the check of POST /api/update-check with no
 * parameters, which never installs anything. 1 when the source answered (or there is nothing to
 * check: a development channel while authentication is off), 0 when it did not (no network),
 * -1 at once when another check of the source runs. Blocks while it checks. */
int ota_update_check_auto(void);
/* The uptime (s) of the last check of the source, of any kind, since the Hub started; -1 none */
long ota_last_check_try_up(void);
/* NULL when an update may start now; else the 409 reply: an update ends with a services restart,
 * which must not cut an activity switch in the middle (callers check it before ota_update_apply) */
cJSON *ota_update_apply_blocked(void);
/* POST /api/update-channel and the update_channel action: sets the update channel from params
 * ("channel": stable, beta, nightly, pr with "pr", branch with "branch", or a value such as
 * "pr:317"). *code: 200, 400 (not a channel, or a development channel without a development
 * key), 403 (a development channel while authentication is off), 409 (an update runs), 500.
 * A change writes the one-shot marker of a development channel and drops the last check. */
cJSON *ota_update_channel_set(const cJSON *params, int *code);
/* The same, with one more reason to refuse a development channel (403, with this error; NULL for
 * none): the command channel over a broker without accounts (hub_cmd.c) */
cJSON *ota_update_channel_set_unless(const cJSON *params, int *code, const char *dev_refusal);
/* A development channel set while authentication is off goes back to stable (returns 1 when it
 * did). Called at daemon start and after every change of the user accounts. */
int ota_channel_drop_dev_if_auth_off(void);
/* GET /api/update-dev-builds: the published development builds (update.sh dev-list), every field
 * checked (index.json is not signed). *code: 200, 400/403 as above, 502 (no list). */
cJSON *ota_dev_builds(int *code);
/* The HTTP code of a check or apply reply: 403 for a development channel while authentication is
 * off (status "auth_required"), else ok_code when "ok" is true or absent, err_code otherwise */
int ota_reply_code(const cJSON *reply, int ok_code, int err_code);
/* 1 while an update runs or the services restart after it (update_state running or restarting) */
int ota_update_busy(void);
/* Adds the update state of GET /api/update-status to obj: updating, update_state (idle, running,
 * restarting, failed), update_run (the id of the last apply, while its record is there),
 * update_target (only when restarting) and update_error (only when failed), and what the last
 * check found: update_available, remote_version and last_check; not update_step, which changes
 * with every line of the apply log. Reads the state files only; any thread. Used by the hub
 * object (hub_info_add_status_fields) and its update_state event. */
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
