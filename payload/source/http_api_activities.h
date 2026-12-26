#ifndef HTTP_API_ACTIVITIES_H
#define HTTP_API_ACTIVITIES_H

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The Help flow, shared by POST /api/activity/help[/answer] and the command channel. req is the
 * REST body (activity, dry_run / device, on) or NULL; *out is the reply object, or on failure
 * {"success":false,"error":...}; the return value is the HTTP code (200, 404, 409, 500). */
int activity_help_start(const cJSON *req, cJSON **out);
int activity_help_answer(const cJSON *req, cJSON **out);

/* Restart the running activity (#534, POST /api/activity-restart and the restart_activity action,
 * docs/API.md 4.3b): req is the body (activity, optional: the running one; dry_run) or NULL; *out
 * is the reply (the plan for a dry run), on failure {"success":false,"error":...}; returns the
 * HTTP code (200, 409, 500). */
int activity_restart_request(const cJSON *req, cJSON **out);

/* Power one device (POST /api/device-power and the device_power action, docs/API.md 4.4b): req is
 * the body (device, power "on" or "off", dry_run); *out is the reply, on failure
 * {"ok":false,"error":...} (409 adds busy and busyId); returns the HTTP code (200, 400, 404,
 * 409, 500). */
int device_power_request(const cJSON *req, cJSON **out);

/* Help's single fixes (roadmap 3.8, docs/API.md 4.11): GET /api/activity/help and the
 * activity_help_list action (req: activity, optional; NULL), POST /api/activity/help/fix and the
 * activity_help_fix action (device, fix "power" or "input", activity (optional: only while that
 * one runs), dry_run). *out is the reply, on failure {"ok":false,"error":...}; returns the HTTP
 * code. */
#define HELP_FIX_ERR_OTHER_ACTIVITY "That activity is no longer running"
int activity_help_list(const cJSON *req, cJSON **out);
int activity_help_fix(const cJSON *req, cJSON **out);

/* The answer to a step that asks ("on_fail": "ask", docs/API.md 4.3a): POST /api/activity/step-answer
 * and the activity_step_answer action. req: answer "retry", "skip" or "abort", step.
 * *out is the reply, on failure {"ok":false,"error":...}; returns 200, 400 or 409. */
int activity_step_answer(const cJSON *req, cJSON **out);

int http_api_activities_handle(int client_fd, const char *method, const char *clean_path,
                               const char *query, const char *body, const char *req);

#ifdef __cplusplus
}
#endif

#endif /* HTTP_API_ACTIVITIES_H */
