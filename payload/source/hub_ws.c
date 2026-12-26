#define _GNU_SOURCE
#include "hub_ws.h"
#include "device_state.h"
#include "ws_server.h"
#include "hub_events.h"
#include "sleep_timer.h"
#include "hub_info.h"
#include "http_auth.h"
#include "hub_cmd.h"
#include "state_watch.h"
#include "config_store.h"
#include "orchestrator.h"
#include "hw_action.h"
#include "cJSON.h"
#include "hub_log.h"
#include "ha_bridge.h"
#include "utf8_cut.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <strings.h>
#include <time.h>

/* Bus sink: every event goes to every WebSocket client as it is (type, seq, ts added by the bus) */
void hub_ws_event_sink(const hub_event_t *ev, void *user) {
    (void)user;
    if (!ev || !ev->payload) return;
    char *txt = cJSON_PrintUnformatted(ev->payload);
    if (!txt) return;
    ws_broadcast_text(txt);
    free(txt);
}

/* The activity_state object as the bus last emitted it, or built from the orchestrator */
static cJSON *snapshot_activity_state(void) {
    const cJSON *last = hub_events_last(HUB_EV_ACTIVITY_STATE);
    if (last) return cJSON_Duplicate(last, 1);
    cJSON *st = cJSON_CreateObject();
    if (!st) return NULL;
    orch_status_t os; /* one reading (orchestrator.h) */
    orch_get_status(&os);
    orch_state_t s = os.state;
    cJSON_AddStringToObject(st, "type", "activity_state");
    cJSON_AddStringToObject(st, "activity", os.activity);
    cJSON_AddNumberToObject(st, "state", (int)s);
    cJSON_AddStringToObject(st, "stateName", s == ORCH_STATE_STARTING ? "starting" :
                                             s == ORCH_STATE_RUNNING ? "running" :
                                             s == ORCH_STATE_STOPPING ? "stopping" : "idle");
    cJSON_AddBoolToObject(st, "busy", os.busy ? 1 : 0);
    cJSON_AddBoolToObject(st, "sending", os.sending ? 1 : 0);
    if (os.queued[0]) cJSON_AddStringToObject(st, "queued", os.queued);
    else cJSON_AddNullToObject(st, "queued");
    if (s == ORCH_STATE_STARTING || s == ORCH_STATE_STOPPING) cJSON_AddStringToObject(st, "target", os.target);
    return st;
}

/* Full state snapshot (spec 3.9): hub identity, the last activity_state / bt_status / rf_status
 * payloads seen on the bus (null before the first one), the config file mtimes and the bus seq.
 * Main loop only (hub_events_last). */
cJSON *hub_ws_snapshot_object(int msg_id) {
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;
    cJSON_AddStringToObject(root, "type", "snapshot");
    if (msg_id) cJSON_AddNumberToObject(root, "msgId", msg_id);

    cJSON *hub = cJSON_CreateObject();
    struct hub_settings cs;
    config_store_get_settings(&cs);
    cJSON_AddStringToObject(hub, "hub_name", cs.hub_name[0] ? cs.hub_name : "Harmony Hub");
    hub_info_add_status_fields(hub, &cs);
    cJSON_DeleteItemFromObjectCaseSensitive(hub, "commit");
    int auth_on = 0;
    load_user_accounts(NULL, 0, &auth_on);
    cJSON_AddBoolToObject(hub, "auth_enabled", auth_on);
    FILE *uf = fopen("/proc/uptime", "r");
    double up_sec = 0;
    if (uf) {
        if (fscanf(uf, "%lf", &up_sec) != 1) up_sec = 0;
        fclose(uf);
    }
    cJSON_AddNumberToObject(hub, "uptime_sec", (double)(long)up_sec);
    cJSON_AddItemToObject(root, "hub", hub);

    cJSON *act = snapshot_activity_state();
    if (act) cJSON_AddItemToObject(root, "activity_state", act);
    const cJSON *bt = hub_events_last(HUB_EV_BT_STATUS);
    if (bt) cJSON_AddItemToObject(root, "bt_status", cJSON_Duplicate(bt, 1));
    else cJSON_AddNullToObject(root, "bt_status");
    const cJSON *rf = hub_events_last(HUB_EV_RF_STATUS);
    if (rf) cJSON_AddItemToObject(root, "rf_status", cJSON_Duplicate(rf, 1));
    else cJSON_AddNullToObject(root, "rf_status");
    /* the activity sleep timer as it is now (active false when none runs) */
    cJSON *sleep = sleep_timer_status();
    if (sleep) cJSON_AddItemToObject(root, "sleep_timer", sleep);
    else cJSON_AddNullToObject(root, "sleep_timer");
    /* the Home Assistant bridge's status (API.md 12.6), as it is now */
    cJSON *hab = ha_bridge_status(NULL);
    if (hab) cJSON_AddItemToObject(root, "ha_bridge", hab);
    else cJSON_AddNullToObject(root, "ha_bridge");
    const cJSON *mq = hub_events_last(HUB_EV_MQTT_STATUS);
    if (mq) cJSON_AddItemToObject(root, "mqtt_status", cJSON_Duplicate(mq, 1));
    else cJSON_AddNullToObject(root, "mqtt_status");
    /* every device state entry, from the table (never the last partial event): 13.5 */
    cJSON *ds = device_state_entries(NULL);
    if (ds) cJSON_AddItemToObject(root, "device_state", ds);
    else cJSON_AddArrayToObject(root, "device_state");

    cJSON *cfg = cJSON_CreateObject();
    cJSON *files = state_watch_config_mtimes();
    if (files) cJSON_AddItemToObject(cfg, "files", files);
    cJSON_AddItemToObject(root, "config", cfg);

    cJSON_AddNumberToObject(root, "seq", (double)hub_events_last_seq());
    cJSON_AddNumberToObject(root, "ts", (double)time(NULL));
    return root;
}

static void send_snapshot(int cfd, int msg_id) {
    cJSON *root = hub_ws_snapshot_object(msg_id);
    if (!root) return;
    char *txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!txt) return;
    if (ws_send_text(cfd, txt) != 0) ws_remove_client(cfd);
    free(txt);
}

/* Every client is checked again at least this often (a session runs out after 24 h without any
 * change that moves the generation; the account files may be changed outside the daemon). The
 * test build takes another period from HARMONY_TEST_WS_RECHECK_S (test_ws_session_end.py). */
#define WS_AUTH_RECHECK_S 60

static int recheck_period(void) {
#ifdef TEST_HARNESS
    const char *e = getenv("HARMONY_TEST_WS_RECHECK_S");
    if (e && atoi(e) > 0) return atoi(e);
#endif
    return WS_AUTH_RECHECK_S;
}


/* A WebSocket is authenticated once, at the upgrade: close the ones whose credential ended
 * since (logout, token deleted, account deleted, demoted or given a new password, authentication
 * turned on). Cheap when nothing changed: one look at each client's generation. */
static void ws_auth_recheck(void) {
    static time_t next_full;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int force = ts.tv_sec >= next_full;
    if (force) next_full = ts.tv_sec + recheck_period();
    http_auth_watch_files(); /* account or token files changed outside the daemon */
    unsigned int gen = http_auth_generation();
    int closed = ws_recheck_clients(gen, force, http_auth_credential_roles);
    if (closed > 0) HUB_LOG_INFO("WS: closed %d client(s) whose credential ended", closed);
}

void hub_ws_auth_check(void) {
    ws_auth_recheck();
}

void hub_ws_tick(void) {
    /* before the snapshot: a client whose credential ended during its upgrade gets none. One that
     * upgrades after this check (its credential checked against an older generation) waits for
     * the next one. The generation is read again here, not taken from the check: a credential
     * that ends between the two (on another thread) leaves a client that upgraded with it
     * pending until the next check, instead of sending it the snapshot. */
    ws_auth_recheck();
    int fds[WS_MAX_CLIENTS];
    int n = ws_take_pending_clients(fds, WS_MAX_CLIENTS, http_auth_generation());
    for (int i = 0; i < n; i++) send_snapshot(fds[i], 0);
}

void on_orch_progress(const char *activity_id, orch_state_t state,
                      int current_step, int total_steps,
                      const char *step_desc, int step_error, int failed_steps, void *user_data) {
    (void)user_data;
    const char *act_id = (activity_id && activity_id[0]) ? activity_id : "-1";
    const char *st_str = (state == ORCH_STATE_STARTING) ? "starting" :
                         (state == ORCH_STATE_STOPPING) ? "stopping" :
                         (state == ORCH_STATE_RUNNING) ? "running" : "idle";
    /* every description is at most 127 bytes (orch_step_t, POST /api/activity-progress), cut
     * there on a byte: one that ends in a split character loses it (a browser closes a
     * WebSocket that gets a frame that is not valid UTF-8) */
    char desc[128];
    const char *sd = step_desc ? step_desc : "";
    size_t dl = utf8_cut_len(sd, strnlen(sd, sizeof(desc) - 1));
    memcpy(desc, sd, dl);
    desc[dl] = '\0';

    cJSON *root = cJSON_CreateObject();
    if (!root) return;
    cJSON_AddStringToObject(root, "type", "activity_progress");
    cJSON_AddStringToObject(root, "activity", act_id);
    cJSON_AddStringToObject(root, "activityId", act_id);
    cJSON_AddStringToObject(root, "state", st_str);
    cJSON_AddNumberToObject(root, "stateCode", (int)state);
    cJSON_AddNumberToObject(root, "step", current_step);
    cJSON_AddNumberToObject(root, "currentStep", current_step);
    cJSON_AddNumberToObject(root, "total", total_steps);
    cJSON_AddNumberToObject(root, "totalSteps", total_steps);
    cJSON_AddStringToObject(root, "desc", desc);
    cJSON_AddStringToObject(root, "stepDesc", desc);
    /* what came of the step (orchestrator.h; none for a frame about no step) */
    const orch_frame_t *f = orch_progress_frame();
    if (f) {
        if (f->result) cJSON_AddStringToObject(root, "result", f->result);
        if (f->complete[0]) cJSON_AddStringToObject(root, "complete", f->complete);
        if (f->reason[0]) cJSON_AddStringToObject(root, "reason", f->reason);
        cJSON_AddNumberToObject(root, "elapsedMs", f->elapsed_ms);
        if (f->ask_ms) cJSON_AddNumberToObject(root, "askMs", f->ask_ms);
        if (f->tail) cJSON_AddTrueToObject(root, "tail");
        /* an If step (4.6c) */
        if (f->condition) cJSON_AddStringToObject(root, "condition", f->condition);
        if (f->branch) cJSON_AddStringToObject(root, "branch", f->branch);
        if (f->read) cJSON_AddItemToObject(root, "read", cJSON_Duplicate(f->read, 1));
        if (f->last_step) cJSON_AddNumberToObject(root, "lastStep", f->last_step);
    }
    /* a step whose command could not be sent, and the count at the end of a transition */
    if (step_error != 0) cJSON_AddNumberToObject(root, "error", step_error);
    if (failed_steps >= 0) cJSON_AddNumberToObject(root, "failedSteps", failed_steps);

    /* WebSocket clients and MQTT get it from the bus (their sinks) */
    hub_events_emit(HUB_EV_ACTIVITY_PROGRESS, root);
}

void handle_ws_client_message(int cfd) {
    /* 4095 bytes for every client; 65535 for one that upgraded with an admin token while
     * authentication was on, as the Home Assistant bridge does (API.md 12.1), and then only for
     * an ha_catalog or a device_state report (below: the action is known once the frame is
     * read). Main loop only: the
     * large buffer is static, not on its stack. */
    static char big[HA_BRIDGE_FRAME_MAX + 1];
    char small[4096];
    int large = (ws_client_flags(cfd) & WS_FLAG_ADMIN_TOKEN) != 0;
    char *buf = large ? big : small;
    size_t cap = large ? sizeof(big) : sizeof(small);
    int opcode = 0;
    int len = ws_read_frame(cfd, buf, cap, &opcode);
    if (len == WS_READ_AGAIN) return; /* nothing to read after all: keep the client */
    if (len < 0 || opcode == WS_OP_CLOSE) {
        ws_remove_client(cfd);  /* closes the socket (it used to be closed twice here) */
        return;
    }
    /* past 4095 bytes only a text frame (an ha_catalog or a device_state, checked below): a binary frame, a ping
     * or any other frame that long closes the connection, as it does for every other client */
    if (len >= (int)sizeof(small) && opcode != WS_OP_TEXT) {
        ws_remove_client(cfd);
        return;
    }

    if (opcode == WS_OP_PING) {
        ws_send_pong(cfd, buf, (size_t)len);
        return;
    }

    if (opcode != WS_OP_TEXT || len == 0) return; /* pongs and other control frames: traffic only */

    /* A command sent right after the REST call that ended its credential: the main loop may read
     * it before its next tick, so check here first */
    unsigned int gen = ws_client_gen(cfd);
    /* a frame on a session's socket is a use of that session, as a REST request; a session that
     * ran out ends here (the check below then closes the socket) */
    ws_client_use_cred(cfd, http_auth_session_use);
    ws_auth_recheck();
    /* closed by the check (the fd number may already belong to a new client) */
    if (ws_client_gen(cfd) != gen) return;
    int role = ws_get_client_role(cfd);
    if (role <= 0) { /* a client without a role: nothing runs without one */
        ws_remove_client(cfd);
        return;
    }

    cJSON *root = cJSON_Parse(buf);
    /* past 4095 bytes only the bridge's two large messages: a catalog (ha_catalog, 12.2) and a
     * device state report (device_state, 13.4: while an instance is stored only the bridge's
     * connection reports as ha, and a report names all its devices); any other action that long,
     * and a frame that long that is not JSON, is treated as the too large frame it is for every
     * other client (the connection closes) */
    if (len >= (int)sizeof(small)) {
        const cJSON *act = root ? cJSON_GetObjectItemCaseSensitive(root, "action") : NULL;
        if (!root || !cJSON_IsString(act) ||
            (strcmp(act->valuestring, "ha_catalog") != 0 && strcmp(act->valuestring, "device_state") != 0)) {
            cJSON_Delete(root);
            ws_remove_client(cfd);
            return;
        }
    }
    if (!root) return;

    /* Every action runs through the shared executor (same actions and codes as the MQTT
     * command channel); get_snapshot is answered here so the frame goes to this client only */
    cJSON *resp = hub_cmd_execute_from(root, role, cfd); /* NULL: replied later */
    cJSON_Delete(root);
    if (!resp) return;
    char *str = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    if (str) {
        if (ws_send_text(cfd, str) != 0) ws_remove_client(cfd);
        free(str);
    }
}
