#define _GNU_SOURCE
#include "http_api_activities.h"
#include "http_util.h"
#include "ha_bridge.h"
#include "config_store.h"
#include "config_sanitize.h"
#include "orchestrator.h"
#include "hw_action.h"
#include "ha_command.h"
#include "ws_server.h"
#include "hub_ws.h"
#include "sleep_timer.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <strings.h>
#include <pthread.h>
#include <time.h>
#include "http_api_devices.h"

/* The longest a Test Live request runs (POST /api/activity-test-sequence) */
#define TEST_LIVE_MAX_MS 300000

static cJSON *build_activity_steps_cjson(const char *seq_text) {
    cJSON *arr = cJSON_CreateArray();
    if (!arr) return NULL;
    if (!seq_text || !seq_text[0]) return arr;

    const char *p = seq_text;
    char line[512];

    while (*p) {
        size_t l = 0;
        while (*p && *p != '\n' && *p != '\r' && l < sizeof(line) - 1) {
            line[l++] = *p++;
        }
        line[l] = '\0';
        while (*p == '\n' || *p == '\r') p++;
        if (!line[0]) continue;

        char type[32] = {0}, dev_id[32] = {0}, cmd[80] = {0}, del_str[32] = {0}, hold_str[32] = {0};
        char *f[5] = { type, dev_id, cmd, del_str, hold_str };
        int fi = 0;
        char *lp = line;
        while (fi < 5 && *lp) {
            char *sep = strchr(lp, '|');
            if (sep) {
                *sep = '\0';
                strncpy(f[fi], lp, (fi == 2) ? 79 : 31);
                lp = sep + 1;
            } else {
                strncpy(f[fi], lp, (fi == 2) ? 79 : 31);
                break;
            }
            fi++;
        }

        if (strcasecmp(type, "Delay") == 0) {
            if (!del_str[0] && dev_id[0] && atoi(dev_id) > 0) {
                strncpy(del_str, dev_id, sizeof(del_str) - 1);
            } else if (!del_str[0] && cmd[0] && atoi(cmd) > 0) {
                strncpy(del_str, cmd, sizeof(del_str) - 1);
            }
        }
        int delay_ms = atoi(del_str);

        cJSON *step = cJSON_CreateObject();
        if (strcasecmp(type, "Delay") == 0) {
            int dms = delay_ms > 0 ? delay_ms : 1000;
            cJSON_AddStringToObject(step, "type", "Delay");
            cJSON_AddStringToObject(step, "deviceId", "0");
            cJSON_AddStringToObject(step, "command", "");
            cJSON_AddNumberToObject(step, "delay", dms);
        } else if (strcasecmp(type, "Switched") == 0 || strcasecmp(type, "ActivitySwitched") == 0 || strcasecmp(cmd, "Switched") == 0) {
            cJSON_AddStringToObject(step, "type", "Switched");
            cJSON_AddStringToObject(step, "deviceId", "0");
            cJSON_AddStringToObject(step, "command", "Switched");
            cJSON_AddNumberToObject(step, "delay", 0);
        } else if (strcasecmp(type, "BTCommand") == 0) {
            cJSON_AddStringToObject(step, "type", "BTCommand");
            cJSON_AddStringToObject(step, "deviceId", dev_id[0] ? dev_id : "0");
            cJSON_AddStringToObject(step, "command", cmd);
            cJSON_AddNumberToObject(step, "delay", delay_ms >= 0 ? delay_ms : 0);
        } else {
            cJSON_AddStringToObject(step, "type", "Command");
            cJSON_AddStringToObject(step, "deviceId", dev_id);
            cJSON_AddStringToObject(step, "command", cmd);
            cJSON_AddNumberToObject(step, "delay", delay_ms >= 0 ? delay_ms : 0);
            int hold_ms = atoi(hold_str);
            if (hold_ms > 0) cJSON_AddNumberToObject(step, "hold", hold_ms); /* config_sanitize.c caps it */
        }
        cJSON_AddItemToArray(arr, step);
    }
    return arr;
}

/* Help: the devices the last Help asked about, so answers toggle only those; the activity it
 * ran in and when, so a late answer cannot toggle a device after the Hub moved on */
static orch_toggle_t s_help_toggles[16];
static size_t s_help_toggle_count;
static char s_help_activity[32];
static time_t s_help_started;
static pthread_mutex_t s_help_lock = PTHREAD_MUTEX_INITIALIZER;

/* hub_rf waits up to 120 s for the re-send, then asks one question per device: an answer
 * later than this does not belong to that Help */
#define HELP_ANSWER_MAX_AGE_SEC 300

static time_t help_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

static void device_name(const char *id, char *out, size_t cap);

static cJSON *help_error(const char *msg) {
    cJSON *e = cJSON_CreateObject();
    cJSON_AddBoolToObject(e, "success", 0);
    cJSON_AddStringToObject(e, "error", msg);
    return e;
}

/* Room for a dry run's plan: ORCH_MAX_STEPS main and as many background steps, every text field
 * escaped (up to 6 bytes a character) plus the keys. The plan went into 4096 bytes (8192 for
 * Help): a longer one (about 40 steps) was cut and answered as no step at all. Large enough for
 * any plan; malloc'd per dry run, and only the bytes written are touched. */
#define PLAN_STEP_TEXT (sizeof(((orch_step_t *)0)->description) + sizeof(((orch_step_t *)0)->command_name) + \
                        sizeof(((orch_step_t *)0)->device_id))
#ifndef PLAN_JSON_MAX /* a test build sets a small one (tests/test_activity_dry_run_size.py) */
#define PLAN_JSON_MAX (2 * ORCH_MAX_STEPS * (6 * PLAN_STEP_TEXT + 256) + 256)
#endif

/* The plan a dry run printed into buf (PLAN_JSON_MAX bytes); NULL with *err when it is missing,
 * was cut or does not parse: never an empty plan in its place */
static cJSON *plan_parse(const char *buf, const char **err) {
    cJSON *pj = buf[0] ? cJSON_Parse(buf) : NULL;
    if (!pj) *err = strlen(buf) + 1 >= PLAN_JSON_MAX ? "The plan is too large to list" : "Could not build the plan";
    return pj;
}

/* Answers a dry run of the switch to act_id (ORCH_POWEROFF_ID: a power off) with its plan */
static void send_switch_plan(int client_fd, const char *act_id, const char *busy_msg) {
    char *preview = (char *)malloc(PLAN_JSON_MAX);
    if (!preview) {
        send_json_error(client_fd, 500, "Could not build the plan");
        return;
    }
    preview[0] = '\0';
    int rc = orch_switch_activity(act_id, 1, preview, PLAN_JSON_MAX);
    const char *err = NULL;
    cJSON *pj = rc == 0 ? plan_parse(preview, &err) : NULL;
    free(preview);
    if (pj) send_cjson_resp(client_fd, 200, pj);
    else if (rc == 0) send_json_error(client_fd, 500, err);
    else send_json_error(client_fd, 409, busy_msg);
    cJSON_Delete(pj);
}

int activity_help_start(const cJSON *req, cJSON **out) {
    char act_id[32] = {0};
    int dry_run = 0;
    const cJSON *ja = req ? cJSON_GetObjectItemCaseSensitive(req, "activity") : NULL;
    if (cJSON_IsString(ja)) snprintf(act_id, sizeof(act_id), "%s", ja->valuestring);
    else if (cJSON_IsNumber(ja)) snprintf(act_id, sizeof(act_id), "%ld", (long)ja->valuedouble);
    const cJSON *jd = req ? cJSON_GetObjectItemCaseSensitive(req, "dry_run") : NULL;
    if (cJSON_IsTrue(jd) || (cJSON_IsNumber(jd) && jd->valuedouble > 0)) dry_run = 1;
    if (!act_id[0]) snprintf(act_id, sizeof(act_id), "%s", orch_get_current_activity());

    orch_toggle_t toggles[16];
    size_t n = 0;
    char *preview = dry_run ? (char *)malloc(PLAN_JSON_MAX) : NULL;
    if (dry_run && !preview) {
        *out = help_error("out of memory");
        return 500;
    }
    if (preview) preview[0] = '\0';
    /* one entry per device of the activity at most */
    orch_help_device_t *devs = (orch_help_device_t *)calloc(MAX_IR_DEVICES, sizeof(*devs));
    size_t ndevs = 0;
    if (!devs) {
        free(preview);
        *out = help_error("out of memory");
        return 500;
    }
    int rc = orch_repair_activity(act_id, dry_run, toggles, 16, &n, devs, MAX_IR_DEVICES, &ndevs, preview,
                                  preview ? PLAN_JSON_MAX : 0);
    if (rc == -2 || rc == -3 || rc != 0) {
        free(devs);
        free(preview);
        *out = help_error(rc == -2 ? "Interlock busy" : rc == -3 ? "Activity is not running" : "Could not build the activity's commands");
        return rc == -2 || rc == -3 ? 409 : 500;
    }
    const char *plan_err = NULL;
    cJSON *steps = dry_run ? plan_parse(preview, &plan_err) : NULL;
    free(preview);
    if (dry_run && !steps) {
        free(devs);
        *out = help_error(plan_err);
        return 500;
    }
    if (!dry_run) {
        pthread_mutex_lock(&s_help_lock);
        memcpy(s_help_toggles, toggles, n * sizeof(toggles[0]));
        s_help_toggle_count = n;
        snprintf(s_help_activity, sizeof(s_help_activity), "%s", act_id);
        s_help_started = help_now();
        pthread_mutex_unlock(&s_help_lock);
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", 1);
    cJSON_AddBoolToObject(resp, "success", 1);
    cJSON_AddStringToObject(resp, "activity", act_id);
    cJSON *arr = cJSON_AddArrayToObject(resp, "toggleDevices");
    for (size_t i = 0; i < n; i++) {
        char name[256]; /* a device name whole: the sanitizer keeps up to 255 bytes */
        device_name(toggles[i].device_id, name, sizeof(name));
        cJSON *d = cJSON_CreateObject();
        cJSON_AddStringToObject(d, "id", toggles[i].device_id);
        cJSON_AddStringToObject(d, "name", name);
        cJSON_AddStringToObject(d, "command", toggles[i].command);
        cJSON_AddItemToArray(arr, d);
    }
    /* every device with a power-on step: its state and what Help did with it (3.8) */
    static const char *const actions[] = {"sent", "skipped", "ask"};
    cJSON *darr = cJSON_AddArrayToObject(resp, "devices");
    for (size_t i = 0; darr && i < ndevs; i++) {
        char name[256];
        device_name(devs[i].device_id, name, sizeof(name));
        cJSON *d = cJSON_CreateObject();
        cJSON_AddStringToObject(d, "id", devs[i].device_id);
        cJSON_AddStringToObject(d, "name", name);
        cJSON_AddStringToObject(d, "command", devs[i].command);
        if (devs[i].power[0]) cJSON_AddStringToObject(d, "power", devs[i].power);
        else cJSON_AddNullToObject(d, "power");
        cJSON_AddStringToObject(d, "action", actions[devs[i].action]);
        cJSON_AddItemToArray(darr, d);
    }
    free(devs);
    if (steps) cJSON_AddItemToObject(resp, "preview", steps);
    *out = resp;
    return 200;
}

int activity_help_answer(const cJSON *req, cJSON **out) {
    char dev_id[32] = {0};
    int on = 1;
    const cJSON *jdev = req ? cJSON_GetObjectItemCaseSensitive(req, "device") : NULL;
    if (cJSON_IsString(jdev)) snprintf(dev_id, sizeof(dev_id), "%s", jdev->valuestring);
    else if (cJSON_IsNumber(jdev)) snprintf(dev_id, sizeof(dev_id), "%ld", (long)jdev->valuedouble);
    const cJSON *jon = req ? cJSON_GetObjectItemCaseSensitive(req, "on") : NULL;
    if (cJSON_IsFalse(jon) || (cJSON_IsNumber(jon) && jon->valuedouble == 0)) on = 0;

    char cmd[64] = {0};
    orch_toggle_t taken;
    memset(&taken, 0, sizeof(taken));
    char current[32];
    snprintf(current, sizeof(current), "%s", orch_get_current_activity());
    pthread_mutex_lock(&s_help_lock);
    /* The questions are void once the Hub left the activity of that Help (a power off, another
     * activity) or when they are too old: the toggle would switch a device the user no longer
     * means */
    if (s_help_toggle_count > 0 &&
        (strcmp(current, s_help_activity) != 0 || help_now() - s_help_started > HELP_ANSWER_MAX_AGE_SEC)) {
        s_help_toggle_count = 0;
        pthread_mutex_unlock(&s_help_lock);
        *out = help_error("The Help question is no longer valid");
        return 409;
    }
    for (size_t i = 0; i < s_help_toggle_count; i++) {
        if (strcmp(s_help_toggles[i].device_id, dev_id) != 0) continue;
        /* One answer per device, so a repeated "No" cannot toggle it back off */
        snprintf(cmd, sizeof(cmd), "%s", s_help_toggles[i].command);
        taken = s_help_toggles[i];
        s_help_toggles[i] = s_help_toggles[--s_help_toggle_count];
        break;
    }
    pthread_mutex_unlock(&s_help_lock);
    if (!cmd[0]) {
        *out = help_error("Device is not waiting for a Help answer");
        return 404;
    }
    if (!on) {
        /* A Home Assistant power toggle goes out with origin repair (12.4), but on the route the
         * answer came in by: one device command the caller chose, so 12.1's refusals apply (over
         * MQTT without a broker login it is refused). A refused toggle stays waiting for an
         * answer by another way. */
        ha_send_ctx_t hctx;
        ha_ctx_init_inner(&hctx, HA_ORIGIN_REPAIR);
        ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
        int rc = hw_device_command_send(dev_id, cmd);
        ha_ctx_pop(hprev);
        const char *text = NULL;
        int code = hw_send_result_http(rc, &text);
        if (code != 0 && code != 200) {
            pthread_mutex_lock(&s_help_lock);
            if (strcmp(s_help_activity, current) == 0 &&
                s_help_toggle_count < sizeof(s_help_toggles) / sizeof(s_help_toggles[0]))
                s_help_toggles[s_help_toggle_count++] = taken;
            pthread_mutex_unlock(&s_help_lock);
            *out = help_error(text ? text : "not sent");
            return code;
        }
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", 1);
    cJSON_AddBoolToObject(resp, "success", 1);
    cJSON_AddBoolToObject(resp, "sent", !on);
    *out = resp;
    return 200;
}

/* An error reply of POST /api/device-power, in the ok / error form of the newer routes */
static cJSON *dp_error(const char *msg) {
    cJSON *e = cJSON_CreateObject();
    cJSON_AddBoolToObject(e, "ok", 0);
    cJSON_AddStringToObject(e, "error", msg);
    return e;
}

int device_power_request(const cJSON *req, cJSON **out) {
    *out = NULL;
    if (!req || !cJSON_IsObject(req)) {
        *out = dp_error("JSON object required");
        return 400;
    }
    char dev_id[32] = {0};
    const cJSON *jdev = cJSON_GetObjectItemCaseSensitive(req, "device");
    if (cJSON_IsString(jdev) && jdev->valuestring && strlen(jdev->valuestring) < sizeof(dev_id)) {
        snprintf(dev_id, sizeof(dev_id), "%s", jdev->valuestring);
    } else if (cJSON_IsNumber(jdev) && jdev->valuedouble >= 0 && jdev->valuedouble <= 2147483647.0 &&
               jdev->valuedouble == (double)(long)jdev->valuedouble) {
        snprintf(dev_id, sizeof(dev_id), "%ld", (long)jdev->valuedouble);
    }
    if (!dev_id[0]) {
        *out = dp_error(jdev ? "device is not a device id" : "device required (a device id)");
        return 400;
    }
    const cJSON *jp = cJSON_GetObjectItemCaseSensitive(req, "power");
    int on = -1;
    if (cJSON_IsString(jp) && strcmp(jp->valuestring, "on") == 0) on = 1;
    else if (cJSON_IsString(jp) && strcmp(jp->valuestring, "off") == 0) on = 0;
    if (on < 0) {
        *out = dp_error("power must be \"on\" or \"off\"");
        return 400;
    }
    const cJSON *jd = cJSON_GetObjectItemCaseSensitive(req, "dry_run");
    int dry_run = cJSON_IsTrue(jd) || (cJSON_IsNumber(jd) && jd->valuedouble > 0) ||
                  (cJSON_IsString(jd) && (strcmp(jd->valuestring, "true") == 0 || strcmp(jd->valuestring, "1") == 0));

    orch_device_power_info_t info;
    cJSON *steps = NULL;
    int rc = orch_power_device(dev_id, on, dry_run, &info, &steps);
    if (rc == -5) {
        *out = dp_error("Device not found");
        return 404;
    }
    if (rc == -6) {
        /* a Home Assistant step this route may not send: answered as a direct command (12.1) */
        const char *text = NULL;
        int code = hw_send_result_http(info.refused, &text);
        *out = dp_error(text ? text : "Forbidden");
        return code ? code : 403;
    }
    if (rc == -2) {
        char msg[128];
        if (strcmp(info.busy, "device_power") == 0)
            snprintf(msg, sizeof(msg), "Busy: device %s is being powered", info.busy_id);
        else
            snprintf(msg, sizeof(msg), "Busy: activity %s is being switched or its commands are being sent", info.busy_id);
        cJSON *e = dp_error(msg);
        cJSON_AddStringToObject(e, "busy", info.busy);
        cJSON_AddStringToObject(e, "busyId", info.busy_id);
        *out = e;
        return 409;
    }
    if (rc != 0) {
        cJSON_Delete(steps);
        *out = dp_error("Could not build the device's power steps");
        return 500;
    }
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        cJSON_Delete(steps);
        return 500; /* out of memory: the caller answers 500 when *out is NULL */
    }
    cJSON_AddBoolToObject(resp, "ok", 1);
    cJSON_AddStringToObject(resp, "device", dev_id);
    cJSON_AddStringToObject(resp, "name", info.name);
    cJSON_AddStringToObject(resp, "power", on ? "on" : "off");
    cJSON_AddStringToObject(resp, "state", dry_run           ? "dry_run"
                                           : info.running      ? "running"
                                           : info.step_count > 0 ? "started"
                                                                 : "nothing_to_send");
    /* the job that runs the request: the new one, or the running one that already powers the
     * device that way; null when nothing runs for it */
    if (info.job_id) cJSON_AddNumberToObject(resp, "jobId", info.job_id);
    else cJSON_AddNullToObject(resp, "jobId");
    if (info.reason[0]) cJSON_AddStringToObject(resp, "reason", info.reason);
    else cJSON_AddNullToObject(resp, "reason");
    if (info.power_state[0]) cJSON_AddStringToObject(resp, "powerState", info.power_state);
    else cJSON_AddNullToObject(resp, "powerState");
    cJSON_AddNumberToObject(resp, "durationMs", info.duration_ms);
    cJSON_AddItemToObject(resp, "steps", steps ? steps : cJSON_CreateArray());
    *out = resp;
    return 200;
}

static void device_name(const char *id, char *out, size_t len) {
    snprintf(out, len, "%s", id);
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) {
        cJSON *jid = cJSON_GetObjectItemCaseSensitive(d, "id");
        cJSON *jname = cJSON_GetObjectItemCaseSensitive(d, "name");
        char d_id[32] = {0};
        if (cJSON_IsNumber(jid)) snprintf(d_id, sizeof(d_id), "%ld", (long)jid->valuedouble);
        else if (cJSON_IsString(jid)) snprintf(d_id, sizeof(d_id), "%s", jid->valuestring);
        if (strcmp(d_id, id) == 0 && cJSON_IsString(jname)) {
            snprintf(out, len, "%s", jname->valuestring);
            break;
        }
    }
    config_store_release(&snap);
}

/* The "error" string of a Help reply, or a plain text when the reply has none (out of memory) */
static const char *help_error_text(const cJSON *resp) {
    const cJSON *e = resp ? cJSON_GetObjectItemCaseSensitive(resp, "error") : NULL;
    return (e && cJSON_IsString(e) && e->valuestring) ? e->valuestring : "Error";
}

int http_api_activities_handle(int client_fd, const char *method, const char *clean_path,
                               const char *query, const char *body, const char *req) {
    (void)query;
    (void)req;

    /* Route: GET /api/activities */
    if (strcmp(clean_path, "/api/activities") == 0 && strcmp(method, "GET") == 0) {
        cJSON *resp = config_store_activities_copy();
        if (resp) {
            cJSON_AddStringToObject(resp, "currentId", orch_get_current_activity());
            cJSON_AddNumberToObject(resp, "state", (int)orch_get_state());
            send_cjson_resp(client_fd, 200, resp);
            cJSON_Delete(resp);
            close(client_fd);
            return 1;
        }
        send_json_error(client_fd, 404, "Activities not found");
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/activity or GET /api/current_activity */
    if ((strcmp(clean_path, "/api/activity") == 0 || strcmp(clean_path, "/api/current_activity") == 0) &&
        strcmp(method, "GET") == 0) {
        cJSON *aj = cJSON_CreateObject();
        orch_status_t os; /* one reading: a field taken before a hand-off and one after it made an idle Hub */
        orch_get_status(&os);
        cJSON_AddStringToObject(aj, "activity", os.activity);
        cJSON_AddNumberToObject(aj, "state", (int)os.state);
        cJSON_AddBoolToObject(aj, "busy", os.busy ? 1 : 0);
        if (os.queued[0]) cJSON_AddStringToObject(aj, "queued", os.queued);
        else cJSON_AddNullToObject(aj, "queued");
        cJSON_AddBoolToObject(aj, "sending", os.sending ? 1 : 0);
        send_cjson_resp(client_fd, 200, aj);
        cJSON_Delete(aj);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/activity-progress */
    if (strcmp(clean_path, "/api/activity-progress") == 0 && strcmp(method, "POST") == 0) {
        /* An activity_progress frame built from the known fields and sent through the event bus
         * (WebSocket and MQTT, from the main loop). The body used to go to every WebSocket client
         * as it was, from this worker thread: any text, as any event type. */
        cJSON *req_j = (body && body[0]) ? cJSON_Parse(body) : NULL;
        if (!req_j || !cJSON_IsObject(req_j)) {
            cJSON_Delete(req_j);
            send_json_error(client_fd, 400, "JSON object required");
            close(client_fd);
            return 1;
        }
        char act[32] = "-1", desc[128] = "";
        const cJSON *ja = cJSON_GetObjectItemCaseSensitive(req_j, "activity");
        if (!ja) ja = cJSON_GetObjectItemCaseSensitive(req_j, "activityId");
        if (ja && cJSON_IsString(ja) && ja->valuestring && ja->valuestring[0]) snprintf(act, sizeof(act), "%s", ja->valuestring);
        else if (ja && cJSON_IsNumber(ja)) snprintf(act, sizeof(act), "%ld", (long)ja->valuedouble);
        const cJSON *jd = cJSON_GetObjectItemCaseSensitive(req_j, "desc");
        if (!jd) jd = cJSON_GetObjectItemCaseSensitive(req_j, "stepDesc");
        if (jd && cJSON_IsString(jd) && jd->valuestring) snprintf(desc, sizeof(desc), "%s", jd->valuestring);
        orch_state_t st = orch_get_state();
        const cJSON *js = cJSON_GetObjectItemCaseSensitive(req_j, "stateCode");
        if (!js || !cJSON_IsNumber(js)) js = cJSON_GetObjectItemCaseSensitive(req_j, "state");
        if (js && cJSON_IsNumber(js) && js->valueint >= ORCH_STATE_IDLE && js->valueint <= ORCH_STATE_STOPPING) {
            st = (orch_state_t)js->valueint;
        } else if (js && cJSON_IsString(js) && js->valuestring) {
            if (strcasecmp(js->valuestring, "starting") == 0) st = ORCH_STATE_STARTING;
            else if (strcasecmp(js->valuestring, "running") == 0) st = ORCH_STATE_RUNNING;
            else if (strcasecmp(js->valuestring, "stopping") == 0) st = ORCH_STATE_STOPPING;
            else if (strcasecmp(js->valuestring, "idle") == 0) st = ORCH_STATE_IDLE;
        }
        const cJSON *jstep = cJSON_GetObjectItemCaseSensitive(req_j, "step");
        if (!jstep) jstep = cJSON_GetObjectItemCaseSensitive(req_j, "currentStep");
        const cJSON *jtot = cJSON_GetObjectItemCaseSensitive(req_j, "total");
        if (!jtot) jtot = cJSON_GetObjectItemCaseSensitive(req_j, "totalSteps");
        int step = (jstep && cJSON_IsNumber(jstep)) ? jstep->valueint : 0;
        int total = (jtot && cJSON_IsNumber(jtot)) ? jtot->valueint : 0;
        cJSON_Delete(req_j);
        on_orch_progress(act, st, step, total, desc, 0, -1, NULL);
        cJSON *ok = cJSON_CreateObject();
        cJSON_AddBoolToObject(ok, "ok", 1);
        send_cjson_resp(client_fd, 200, ok);
        cJSON_Delete(ok);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/activity or POST /api/activity-start */
    if ((strcmp(clean_path, "/api/activity") == 0 || strcmp(clean_path, "/api/activity-start") == 0) && strcmp(method, "POST") == 0) {
        char act_id[32] = {0};
        int dry_run = 0;
        cJSON *req_j = body ? cJSON_Parse(body) : NULL;
        if (req_j) {
            cJSON *ja = cJSON_GetObjectItemCaseSensitive(req_j, "activity");
            if (!ja) ja = cJSON_GetObjectItemCaseSensitive(req_j, "id");
            if (ja && cJSON_IsString(ja) && ja->valuestring) strncpy(act_id, ja->valuestring, sizeof(act_id) - 1);
            else if (ja && cJSON_IsNumber(ja)) snprintf(act_id, sizeof(act_id), "%ld", (long)ja->valuedouble);

            cJSON *jd = cJSON_GetObjectItemCaseSensitive(req_j, "dry_run");
            if (jd) {
                if (cJSON_IsTrue(jd)) dry_run = 1;
                else if (cJSON_IsNumber(jd) && jd->valuedouble > 0) dry_run = 1;
                else if (cJSON_IsString(jd) && (strcmp(jd->valuestring, "true") == 0 || strcmp(jd->valuestring, "1") == 0)) dry_run = 1;
            }
            cJSON_Delete(req_j);
        }

        if (!act_id[0]) {
            send_json_error(client_fd, 400, "Missing activity parameter");
            close(client_fd);
            return 1;
        }

        if (dry_run) {
            send_switch_plan(client_fd, act_id, "Interlock busy");
        } else {
            int rc = orch_switch_activity(act_id, 0, NULL, 0);
            if (rc == 0 || rc == 1) {
                cJSON *suc = cJSON_CreateObject();
                cJSON_AddBoolToObject(suc, "ok", 1);
                cJSON_AddBoolToObject(suc, "success", 1);
                cJSON_AddStringToObject(suc, "state", rc == 1 ? "queued" : "starting");
                send_cjson_resp(client_fd, 200, suc);
                cJSON_Delete(suc);
            } else {
                send_json_error(client_fd, 500, "Could not build the transition");
            }
        }
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/activity/help: re-send the running activity's commands except power
       toggles, and list the devices with toggles to ask about */
    if (strcmp(clean_path, "/api/activity/help") == 0 && strcmp(method, "POST") == 0) {
        cJSON *req_j = body ? cJSON_Parse(body) : NULL;
        cJSON *resp = NULL;
        int code = activity_help_start(req_j, &resp);
        cJSON_Delete(req_j);
        if (code == 200) send_cjson_resp(client_fd, 200, resp);
        else send_json_error(client_fd, code, help_error_text(resp));
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/activity/help/answer: {"device": id, "on": false} sends the device's
       power toggle; only devices the last Help listed, once each */
    if (strcmp(clean_path, "/api/activity/help/answer") == 0 && strcmp(method, "POST") == 0) {
        cJSON *req_j = body ? cJSON_Parse(body) : NULL;
        cJSON *resp = NULL;
        int code = activity_help_answer(req_j, &resp);
        cJSON_Delete(req_j);
        if (code == 200) send_cjson_resp(client_fd, 200, resp);
        else send_json_error(client_fd, code, help_error_text(resp));
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/device-power: {"device": id, "power": "on"|"off", "dry_run"} runs the
       steps an activity switch would send to power that one device (docs/API.md 4.4b) */
    if (strcmp(clean_path, "/api/device-power") == 0 && strcmp(method, "POST") == 0) {
        cJSON *req_j = body ? cJSON_Parse(body) : NULL;
        cJSON *resp = NULL;
        /* the job's Home Assistant steps go out with origin api (12.4) */
        ha_send_ctx_t hctx;
        ha_ctx_init(&hctx, HA_ORIGIN_API);
        ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
        int code = device_power_request(req_j, &resp);
        ha_ctx_pop(hprev);
        cJSON_Delete(req_j);
        if (resp) send_cjson_resp(client_fd, code, resp);
        else send_json_error(client_fd, 500, "out of memory");
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: /api/sleep-timer (issue #338). GET: the timer's state. POST {"minutes": 1..240}:
       starts it for the running activity, or replaces its deadline; an optional "activity" makes
       it 409 unless the Hub is in (or going to) that activity; {"minutes": 0} cancels it.
       DELETE: cancels it. */
    if (strcmp(clean_path, "/api/sleep-timer") == 0 &&
        (strcmp(method, "GET") == 0 || strcmp(method, "POST") == 0 || strcmp(method, "DELETE") == 0)) {
        int code = 200;
        cJSON *resp = NULL;
        if (strcmp(method, "POST") == 0) {
            cJSON *req_j = body ? cJSON_Parse(body) : NULL;
            code = sleep_timer_request(req_j, &resp);
            cJSON_Delete(req_j);
        } else if (strcmp(method, "DELETE") == 0) {
            sleep_timer_cancel();
            resp = sleep_timer_status();
        } else {
            resp = sleep_timer_status();
        }
        if (code == 200 && resp) {
            send_cjson_resp(client_fd, 200, resp);
        } else {
            const cJSON *je = resp ? cJSON_GetObjectItemCaseSensitive(resp, "error") : NULL;
            send_json_error(client_fd, code == 200 ? 500 : code,
                            cJSON_IsString(je) ? je->valuestring : SLEEP_TIMER_ERR_MINUTES);
        }
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/poweroff or POST /api/activity-stop */
    if ((strcmp(clean_path, "/api/poweroff") == 0 || strcmp(clean_path, "/api/activity-stop") == 0) && strcmp(method, "POST") == 0) {
        int dry_run = 0;
        cJSON *req_j = body ? cJSON_Parse(body) : NULL;
        if (req_j) {
            cJSON *jd = cJSON_GetObjectItemCaseSensitive(req_j, "dry_run");
            if (jd) {
                if (cJSON_IsTrue(jd)) dry_run = 1;
                else if (cJSON_IsNumber(jd) && jd->valuedouble > 0) dry_run = 1;
                else if (cJSON_IsString(jd) && (strcmp(jd->valuestring, "true") == 0 || strcmp(jd->valuestring, "1") == 0)) dry_run = 1;
            }
            cJSON_Delete(req_j);
        }

        if (dry_run) {
            send_switch_plan(client_fd, ORCH_POWEROFF_ID, "busy");
        } else {
            int rc = orch_power_off(0, NULL, 0);
            if (rc == 0 || rc == 1) {
                cJSON *suc = cJSON_CreateObject();
                cJSON_AddBoolToObject(suc, "ok", 1);
                cJSON_AddBoolToObject(suc, "success", 1);
                cJSON_AddStringToObject(suc, "state", rc == 1 ? "queued" : "stopping");
                send_cjson_resp(client_fd, 200, suc);
                cJSON_Delete(suc);
            } else {
                send_json_error(client_fd, 500, "Could not build the transition");
            }
        }
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/activity-cancel or POST /api/activity-reset or POST /api/interlock-reset */
    if ((strcmp(clean_path, "/api/activity-cancel") == 0 ||
         strcmp(clean_path, "/api/activity-reset") == 0 ||
         strcmp(clean_path, "/api/interlock-reset") == 0) && strcmp(method, "POST") == 0) {
        orch_cancel();
        cJSON *suc = cJSON_CreateObject();
        cJSON_AddBoolToObject(suc, "ok", 1);
        cJSON_AddBoolToObject(suc, "success", 1);
        cJSON_AddStringToObject(suc, "message", "Activity cancelled / interlock reset");
        send_cjson_resp(client_fd, 200, suc);
        cJSON_Delete(suc);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/activity-save */
    if (strcmp(clean_path, "/api/activity-save") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        const cJSON *targets = cJSON_GetObjectItemCaseSensitive(params, "inputTargets");
        if (targets && !input_targets_valid(targets)) {
            cJSON_Delete(params);
            send_json_error(client_fd, 400, "inputTargets must map up to eight device IDs to input names");
            close(client_fd);
            return 1;
        }
        int success = 0;
        int save_failed = 0; /* valid request, activities.json could not be written: 500, not 400 */
        if (params) {
            cJSON *p_id = cJSON_GetObjectItemCaseSensitive(params, "id");
            if (!p_id) p_id = cJSON_GetObjectItemCaseSensitive(params, "activityId");
            const char *act_id_str = p_id ? (cJSON_IsString(p_id) ? p_id->valuestring : "") : "";
            char id_buf[32] = {0};
            if (!act_id_str[0] && p_id && cJSON_IsNumber(p_id)) {
                snprintf(id_buf, sizeof(id_buf), "%ld", (long)p_id->valuedouble);
                act_id_str = id_buf;
            }

            cJSON *p_name = cJSON_GetObjectItemCaseSensitive(params, "name");
            const char *name_str = (p_name && cJSON_IsString(p_name)) ? p_name->valuestring : "";
            /* a name the sanitizer cleans to nothing (only '<', '>' and control characters) was
             * stored as "Activity"; command_names_same() is 0 for such a name */
            if (name_str[0] && !command_names_same(name_str, name_str)) {
                cJSON_Delete(params);
                send_json_error(client_fd, 400, "name must have a character other than <, > and control characters");
                close(client_fd);
                return 1;
            }

            cJSON *p_type = cJSON_GetObjectItemCaseSensitive(params, "type");
            const char *type_str = (p_type && cJSON_IsString(p_type)) ? p_type->valuestring : "Custom";

            cJSON *p_icon = cJSON_GetObjectItemCaseSensitive(params, "icon");
            const char *icon_str = (p_icon && cJSON_IsString(p_icon)) ? p_icon->valuestring : "";

            cJSON *p_order = cJSON_GetObjectItemCaseSensitive(params, "order");
            /* absent (the new web UI, API clients): an activity keeps its order, a new one is
             * put last by the sanitizer */
            int has_order = cJSON_IsNumber(p_order) ||
                            (cJSON_IsString(p_order) && p_order->valuestring && p_order->valuestring[0]);
            int order_val = cJSON_IsNumber(p_order) ? p_order->valueint :
                            (has_order ? atoi(p_order->valuestring) : 0);

            cJSON *p_enter = cJSON_GetObjectItemCaseSensitive(params, "startSequence");
            cJSON *p_leave = cJSON_GetObjectItemCaseSensitive(params, "stopSequence");

            cJSON *enter_steps = NULL;
            if (p_enter && cJSON_IsArray(p_enter)) {
                enter_steps = cJSON_Duplicate(p_enter, 1);
                sanitize_activity_steps(enter_steps);
            } else if (p_enter && cJSON_IsString(p_enter)) {
                enter_steps = build_activity_steps_cjson(p_enter->valuestring);
            } else {
                enter_steps = cJSON_CreateArray();
            }

            cJSON *leave_steps = NULL;
            if (p_leave && cJSON_IsArray(p_leave)) {
                leave_steps = cJSON_Duplicate(p_leave, 1);
                sanitize_activity_steps(leave_steps);
            } else if (p_leave && cJSON_IsString(p_leave)) {
                leave_steps = build_activity_steps_cjson(p_leave->valuestring);
            } else {
                leave_steps = cJSON_CreateArray();
            }

            cJSON *dev_ids_arr = cJSON_CreateArray();
            cJSON *p_devs = cJSON_GetObjectItemCaseSensitive(params, "deviceIds");
            if (!p_devs) p_devs = cJSON_GetObjectItemCaseSensitive(params, "devices");
            int dev_ids_provided = (p_devs != NULL);
            if (p_devs && cJSON_IsArray(p_devs)) {
                const cJSON *ditem = NULL;
                cJSON_ArrayForEach(ditem, p_devs) {
                    char dstr[32] = {0};
                    if (cJSON_IsString(ditem) && ditem->valuestring) strncpy(dstr, ditem->valuestring, sizeof(dstr) - 1);
                    else if (cJSON_IsNumber(ditem)) snprintf(dstr, sizeof(dstr), "%ld", (long)ditem->valuedouble);
                    if (dstr[0] && strcmp(dstr, "0") != 0) {
                        cJSON_AddItemToArray(dev_ids_arr, cJSON_CreateString(dstr));
                    }
                }
            } else if (p_devs && cJSON_IsString(p_devs) && p_devs->valuestring[0]) {
                char dev_buf[512];
                strncpy(dev_buf, p_devs->valuestring, sizeof(dev_buf) - 1);
                dev_buf[sizeof(dev_buf) - 1] = '\0';
                /* strtok_r: strtok keeps its position in one static pointer, shared by every
                 * request thread */
                char *save = NULL;
                char *tok = strtok_r(dev_buf, ",; ", &save);
                while (tok) {
                    if (tok[0] && strcmp(tok, "0") != 0) {
                        cJSON_AddItemToArray(dev_ids_arr, cJSON_CreateString(tok));
                    }
                    tok = strtok_r(NULL, ",; ", &save);
                }
            }
            if (!dev_ids_provided && cJSON_GetArraySize(dev_ids_arr) == 0) {
                cJSON *arrs[2] = { enter_steps, leave_steps };
                for (int ai_idx = 0; ai_idx < 2; ai_idx++) {
                    const cJSON *st = NULL;
                    cJSON_ArrayForEach(st, arrs[ai_idx]) {
                        const cJSON *did = cJSON_GetObjectItemCaseSensitive(st, "deviceId");
                        if (did && cJSON_IsString(did) && did->valuestring[0] && strcmp(did->valuestring, "0") != 0) {
                            int exists = 0;
                            const cJSON *ex = NULL;
                            cJSON_ArrayForEach(ex, dev_ids_arr) {
                                if (ex->valuestring && strcmp(ex->valuestring, did->valuestring) == 0) { exists = 1; break; }
                            }
                            if (!exists) cJSON_AddItemToArray(dev_ids_arr, cJSON_CreateString(did->valuestring));
                        }
                    }
                }
            }

            /* a step on a Home Assistant slider or select that gives a fixed value must give one
             * the command takes (12.4 "Fixed values in bindings"); a step without one saves (the
             * editors write none, nor does the text form) and sends nothing at its turn */
            char vwhy[256];
            const char *vprob = NULL;
            if (hw_steps_value_check(enter_steps, NULL, "startSequence", 1, vwhy, sizeof(vwhy)) != 0 ||
                hw_steps_value_check(leave_steps, NULL, "stopSequence", 1, vwhy, sizeof(vwhy)) != 0)
                vprob = vwhy;
            /* a value is stored only where it is used (a step on a Home Assistant slider or select) */
            hw_steps_drop_unused_values(enter_steps, NULL);
            hw_steps_drop_unused_values(leave_steps, NULL);
            if (vprob) {
                cJSON_Delete(dev_ids_arr);
                cJSON_Delete(enter_steps);
                cJSON_Delete(leave_steps);
                cJSON_Delete(params);
                send_json_error(client_fd, 400, vprob);
                close(client_fd);
                return 1;
            }

            /* held until the new list is saved: another save cannot slip in between. Refused at
             * once while a Home Assistant catalog is applied: its removals go with this save
             * (API.md 12.1, 12.3) */
            if (config_store_lock_for_write() != 0) {
                cJSON_Delete(dev_ids_arr);
                cJSON_Delete(enter_steps);
                cJSON_Delete(leave_steps);
                cJSON_Delete(params);
                send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
                close(client_fd);
                return 1;
            }
            cJSON *root = config_store_activities_copy(); /* NULL only when out of memory */
            if (root) {
                cJSON *acts = cJSON_GetObjectItemCaseSensitive(root, "activities");
                if (!acts) acts = cJSON_AddArrayToObject(root, "activities");
                if (acts && cJSON_IsArray(acts)) {
                    cJSON *matched = NULL;
                    cJSON *ai = NULL;
                    cJSON_ArrayForEach(ai, acts) {
                        cJSON *jid = cJSON_GetObjectItemCaseSensitive(ai, "id");
                        char cur_id[32] = {0};
                        if (jid && cJSON_IsNumber(jid)) snprintf(cur_id, sizeof(cur_id), "%ld", (long)jid->valuedouble);
                        else if (jid && cJSON_IsString(jid)) strncpy(cur_id, jid->valuestring, sizeof(cur_id) - 1);
                        cJSON *jname = cJSON_GetObjectItemCaseSensitive(ai, "name");
                        const char *cur_name = (jname && cJSON_IsString(jname)) ? jname->valuestring : "";

                        /* The id is the key: a request with an id changes that activity only, a
                         * request without one creates a new activity. Matching the name as well
                         * overwrote another activity whose name was the same (a second "New
                         * Activity", or a rename to an existing name). */
                        if ((act_id_str[0] && strcmp(cur_id, act_id_str) == 0) ||
                            (strcmp(act_id_str, "-1") == 0 && strcasecmp(cur_name, "PowerOff") == 0)) {
                            matched = ai;
                            break;
                        }
                    }

                    if (matched) {
                        if (name_str[0]) {
                            cJSON_DeleteItemFromObject(matched, "name");
                            cJSON_AddStringToObject(matched, "name", name_str);
                        }
                        if (type_str[0]) {
                            cJSON_DeleteItemFromObject(matched, "type");
                            cJSON_AddStringToObject(matched, "type", type_str);
                        }
                        if (icon_str[0]) {
                            cJSON_DeleteItemFromObject(matched, "icon");
                            cJSON_AddStringToObject(matched, "icon", icon_str);
                        }
                        if (has_order) {
                            cJSON_DeleteItemFromObject(matched, "order");
                            cJSON_AddNumberToObject(matched, "order", order_val);
                        }

                        cJSON_DeleteItemFromObject(matched, "deviceIds");
                        cJSON_AddItemToObject(matched, "deviceIds", dev_ids_arr);

                        cJSON_DeleteItemFromObject(matched, "startSequence");
                        cJSON_AddItemToObject(matched, "startSequence", enter_steps);

                        cJSON_DeleteItemFromObject(matched, "stopSequence");
                        cJSON_AddItemToObject(matched, "stopSequence", leave_steps);
                    } else {
                        matched = cJSON_CreateObject();
                        char new_id_str[16];
                        if (act_id_str[0]) {
                            strncpy(new_id_str, act_id_str, sizeof(new_id_str) - 1);
                            new_id_str[sizeof(new_id_str) - 1] = '\0';
                        } else {
                            int cand = 1;
                            for (; cand <= 99; cand++) {
                                char cand_s[8];
                                snprintf(cand_s, sizeof(cand_s), "%d", cand);
                                int used = 0;
                                cJSON *chk = NULL;
                                cJSON_ArrayForEach(chk, acts) {
                                    cJSON *cid = cJSON_GetObjectItemCaseSensitive(chk, "id");
                                    if (cid && cJSON_IsString(cid) && cid->valuestring) {
                                        if (strcmp(cid->valuestring, cand_s) == 0) { used = 1; break; }
                                    }
                                }
                                if (!used) break;
                            }
                            snprintf(new_id_str, sizeof(new_id_str), "%d", cand);
                        }
                        cJSON_AddStringToObject(matched, "id", new_id_str);
                        cJSON_AddStringToObject(matched, "name", name_str[0] ? name_str : "Custom Activity");
                        cJSON_AddStringToObject(matched, "type", type_str);
                        cJSON_AddStringToObject(matched, "icon", icon_str);
                        if (has_order) cJSON_AddNumberToObject(matched, "order", order_val);
                        cJSON_AddItemToObject(matched, "deviceIds", dev_ids_arr);
                        cJSON_AddItemToObject(matched, "startSequence", enter_steps);
                        cJSON_AddItemToObject(matched, "stopSequence", leave_steps);
                        cJSON_AddItemToArray(acts, matched);
                    }

                    /* Partial edits from older clients keep targets for participating devices. */
                    if (targets) {
                        cJSON_DeleteItemFromObjectCaseSensitive(matched, "inputTargets");
                        if (targets->child) cJSON_AddItemToObject(matched, "inputTargets", cJSON_Duplicate(targets, 1));
                    }
                    cJSON *map = cJSON_GetObjectItemCaseSensitive(matched, "inputTargets");
                    for (cJSON *t = map ? map->child : NULL, *next; t; t = next) {
                        next = t->next;
                        const cJSON *id;
                        cJSON_ArrayForEach(id, dev_ids_arr)
                            if (cJSON_IsString(id) && t->string && !strcmp(id->valuestring, t->string)) break;
                        if (!id) cJSON_Delete(cJSON_DetachItemViaPointer(map, t));
                    }
                    if ((save_failed = config_store_save_activities(root)) == 0) {
                        success = 1;
                    } else {
                        cJSON_Delete(root);
                    }
                } else {
                    cJSON_Delete(dev_ids_arr);
                    cJSON_Delete(enter_steps);
                    cJSON_Delete(leave_steps);
                    cJSON_Delete(root);
                }
            } else {
                cJSON_Delete(dev_ids_arr);
                cJSON_Delete(enter_steps);
                cJSON_Delete(leave_steps);
            }
            /* a Home Assistant device or command only the old steps named goes with them (12.3) */
            if (success) ha_bridge_prune_after_save();
            config_store_unlock();
            ha_bridge_drop_pages();

            cJSON_Delete(params);
        }

        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        cJSON_AddStringToObject(resp, "message", success ? "Activity saved successfully" : "Failed to save activity");
        if (save_failed) cJSON_AddStringToObject(resp, "error", config_store_save_error(save_failed, "activities"));
        send_cjson_resp(client_fd, success ? 200 : (save_failed ? config_store_save_http_code(save_failed) : 400), resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/activity-test-sequence */
    if (strcmp(clean_path, "/api/activity-test-sequence") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        int executed = 0;
        if (params) {
            cJSON *p_steps = cJSON_GetObjectItemCaseSensitive(params, "steps");
            if (!p_steps) p_steps = cJSON_GetObjectItemCaseSensitive(params, "sequence");
            cJSON *step_arr = NULL;
            if (p_steps && cJSON_IsArray(p_steps)) step_arr = p_steps;
            else if (p_steps && cJSON_IsString(p_steps) && p_steps->valuestring) {
                /* The web UIs send the sequence as a JSON text (JSON.stringify of the steps), the
                 * older form is "type|device|command|delay|hold" lines */
                const char *sv = p_steps->valuestring;
                while (*sv == ' ' || *sv == '\t' || *sv == '\r' || *sv == '\n') sv++;
                if (*sv == '[') {
                    step_arr = cJSON_Parse(sv);
                    if (step_arr && !cJSON_IsArray(step_arr)) {
                        cJSON_Delete(step_arr);
                        step_arr = NULL;
                    }
                } else {
                    step_arr = build_activity_steps_cjson(sv);
                }
            }

            /* The steps run on this request's thread, up to 3 s each: without a limit one request
             * held an HTTP worker for steps x 3 s. A sequence can hold no more steps than the
             * configuration keeps (MAX_ACTIVITY_STEPS), so a longer one is refused. */
            if (step_arr && cJSON_IsArray(step_arr) && cJSON_GetArraySize(step_arr) > MAX_ACTIVITY_STEPS) {
                if (step_arr != p_steps) cJSON_Delete(step_arr);
                cJSON_Delete(params);
                char msg[64];
                snprintf(msg, sizeof(msg), "Too many steps (limit %d)", MAX_ACTIVITY_STEPS);
                send_json_error(client_fd, 400, msg);
                close(client_fd);
                return 1;
            }
            /* the values of Home Assistant steps, as a send checks them (a select option among the
             * current catalog's, not only one it could offer as a save takes it): nothing runs */
            char vwhy[256];
            const char *vprob = (step_arr && cJSON_IsArray(step_arr) &&
                                 hw_steps_value_check(step_arr, NULL, "steps", 0, vwhy, sizeof(vwhy)) != 0)
                                    ? vwhy : NULL;
            if (vprob) {
                if (step_arr != p_steps) cJSON_Delete(step_arr);
                cJSON_Delete(params);
                send_json_error(client_fd, 400, vprob);
                close(client_fd);
                return 1;
            }
            if (step_arr && cJSON_IsArray(step_arr)) {
                /* a whole request takes at most TEST_LIVE_MAX_MS (as the MQTT sequencer): with
                 * holds, 64 steps could keep a worker 64 x 13 s */
                uint64_t t_end = hw_hold_now_ms() + TEST_LIVE_MAX_MS;
                cJSON *st = NULL;
                cJSON_ArrayForEach(st, step_arr) {
                    uint64_t t_now = hw_hold_now_ms();
                    if (t_now >= t_end) {
                        printf("[!] Test Live: %d ms used up, the steps left are not sent\n", TEST_LIVE_MAX_MS);
                        fflush(stdout);
                        break;
                    }
                    cJSON *jtype = cJSON_GetObjectItemCaseSensitive(st, "type");
                    const char *type = (jtype && cJSON_IsString(jtype)) ? jtype->valuestring : "";

                    if (strcasecmp(type, "Switched") == 0 || strcasecmp(type, "ActivitySwitched") == 0) {
                        executed++;
                        continue;
                    }

                    cJSON *jdelay = cJSON_GetObjectItemCaseSensitive(st, "delay");
                    int dms = (jdelay && cJSON_IsNumber(jdelay)) ? (int)jdelay->valuedouble : 0;

                    if (strcasecmp(type, "Delay") == 0 || dms > 0) {
                        if (dms > 3000) dms = 3000;
                        if (dms > 0) usleep(dms * 1000);
                        executed++;
                        if (strcasecmp(type, "Delay") == 0) continue;
                    }

                    cJSON *jdev = cJSON_GetObjectItemCaseSensitive(st, "deviceId");
                    char dev_buf[64] = {0};
                    if (jdev && cJSON_IsNumber(jdev)) snprintf(dev_buf, sizeof(dev_buf), "%ld", (long)jdev->valuedouble);
                    else if (jdev && cJSON_IsString(jdev)) strncpy(dev_buf, jdev->valuestring, sizeof(dev_buf) - 1);

                    cJSON *jcmd = cJSON_GetObjectItemCaseSensitive(st, "command");
                    const char *cmd = (jcmd && cJSON_IsString(jcmd)) ? jcmd->valuestring : "";

                    /* A Command step with a hold keeps its key down that long, with the timing
                     * of the orchestrator (hw_hold.c) */
                    cJSON *jhold = cJSON_GetObjectItemCaseSensitive(st, "hold");
                    uint32_t hold_ms = 0; /* a number, or a string holding one, as config_sanitize.c takes it */
                    if (cJSON_IsNumber(jhold)) hold_ms = hw_hold_clamp_ms((long)jhold->valuedouble);
                    else if (cJSON_IsString(jhold) && jhold->valuestring) hold_ms = hw_hold_clamp_ms(atol(jhold->valuestring));

                    /* a Home Assistant command goes with origin api, the step's fixed value, and is
                     * not waited for (12.4) */
                    ha_send_ctx_t hctx;
                    ha_ctx_init(&hctx, HA_ORIGIN_API);
                    hctx.value = cJSON_GetObjectItemCaseSensitive(st, "value");
                    ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
                    t_now = hw_hold_now_ms();
                    if (hold_ms > 0 && t_now + hold_ms > t_end) hold_ms = t_now < t_end ? (uint32_t)(t_end - t_now) : 1;
                    if (dev_buf[0] && cmd[0] && hold_ms > 0 && strcasecmp(type, "BTCommand") != 0) {
                        hw_hold_run(dev_buf, 0, cmd, hold_ms); /* id or name, as the tap below */
                        executed++;
                    } else if (dev_buf[0] && cmd[0]) {
                        hw_device_command_send(dev_buf, cmd);
                        executed++;
                    }
                    ha_ctx_pop(hprev);
                }
            }
            if (step_arr && step_arr != p_steps) cJSON_Delete(step_arr);
            cJSON_Delete(params);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddNumberToObject(resp, "executed", executed);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/activity-delete */
    if (strcmp(clean_path, "/api/activity-delete") == 0 && strcmp(method, "POST") == 0) {
        cJSON *params = parse_request_params(body);
        int success = 0;
        int save_rc = 0; /* activities.json could not be written (config_store_save_activities) */
        if (params) {
            cJSON *p_id = cJSON_GetObjectItemCaseSensitive(params, "id");
            if (p_id) {
                const char *act_id_str = cJSON_IsString(p_id) ? p_id->valuestring : "";
                char id_buf[32] = {0};
                if (!act_id_str[0] && cJSON_IsNumber(p_id)) {
                    snprintf(id_buf, sizeof(id_buf), "%ld", (long)p_id->valuedouble);
                    act_id_str = id_buf;
                }
                /* The running activity's definition is what its power off is built from: deleted,
                 * the Hub stayed "running" in it and Off sent nothing */
                if (act_id_str[0] && strcmp(act_id_str, ORCH_POWEROFF_ID) != 0 &&
                    strcmp(act_id_str, orch_get_current_activity()) == 0) {
                    cJSON_Delete(params);
                    send_json_error(client_fd, 409, "Activity is running: power off or start another activity first");
                    close(client_fd);
                    return 1;
                }
                if (config_store_lock_for_write() != 0) {
                    /* a Home Assistant catalog is being applied (API.md 12.1) */
                    cJSON_Delete(params);
                    send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
                    close(client_fd);
                    return 1;
                }
                cJSON *root = config_store_activities_copy();
                if (root) {
                    cJSON *acts = cJSON_GetObjectItemCaseSensitive(root, "activities");
                    if (acts && cJSON_IsArray(acts)) {
                        int count = cJSON_GetArraySize(acts);
                        for (int i = 0; i < count; i++) {
                            cJSON *item = cJSON_GetArrayItem(acts, i);
                            cJSON *jid = cJSON_GetObjectItemCaseSensitive(item, "id");
                            char item_id[32] = {0};
                            if (jid && cJSON_IsNumber(jid)) snprintf(item_id, sizeof(item_id), "%ld", (long)jid->valuedouble);
                            else if (jid && cJSON_IsString(jid)) strncpy(item_id, jid->valuestring, sizeof(item_id) - 1);
                            if (strcmp(item_id, act_id_str) == 0) {
                                cJSON_DeleteItemFromArray(acts, i);
                                if ((save_rc = config_store_save_activities(root)) == 0) {
                                    root = NULL;
                                    success = 1;
                                }
                                break;
                            }
                        }
                    }
                    cJSON_Delete(root); /* NULL once the store took it */
                }
                config_store_unlock();
                /* its key bindings in the remote maps: no editor shows them any more */
                if (success) remote_maps_drop_section("activities", act_id_str);
                /* a Home Assistant device or command only this activity named goes with it (12.3);
                 * while a catalog is applied, that catalog removes it */
                if (success && config_store_lock_for_write() == 0) {
                    ha_bridge_prune_after_save();
                    config_store_unlock();
                    ha_bridge_drop_pages();
                }
            }
            cJSON_Delete(params);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        if (save_rc) cJSON_AddStringToObject(resp, "error", config_store_save_error(save_rc, "activities"));
        send_cjson_resp(client_fd, save_rc ? config_store_save_http_code(save_rc) : 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    return 0;
}
