/*
 * hub_ws_tick() (PR 414): a client that upgraded with a credential checked against generation G
 * gets no snapshot when the generation moved to G+1 (its credential ended) after the main loop's
 * recheck pass and before it takes the pending clients. Single-threaded and deterministic:
 * ws_recheck_clients() is wrapped (-Wl,--wrap) so that, right after the real pass, the fake
 * generation moves and such a client registers, as an upgrade on an HTTP worker and the end of
 * its credential on another thread would in that window.
 *  - tick 1: the client gets nothing (no snapshot for an ended credential);
 *  - tick 2: the pass closes it with 1008 when its credential ended, and still no snapshot;
 *  - with a credential that is still valid, tick 2 sends the snapshot.
 * Everything hub_ws.c needs besides ws_server.c and cJSON is a stub here.
 */
#include "hub_ws.h"
#include "ws_server.h"
#include "http_auth.h"
#include "hub_cmd.h"
#include "hub_info.h"
#include "config_store.h"
#include "sleep_timer.h"
#include "state_watch.h"
#include "orchestrator.h"
#include "cJSON.h"

#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int g_log_level = 0;

static int g_fail = 0;
static void check(const char *name, int ok) {
    printf("  %s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) g_fail++;
}

/* ---- fake authentication state ---- */
static unsigned int g_gen = 1;
static int g_role = 2; /* role the fake gives every credential (0: ended) */
unsigned int http_auth_generation(void) { return g_gen; }
void http_auth_watch_files(void) {}
void http_auth_session_use(const char *cred) { (void)cred; }
void http_auth_credential_roles(const char *const *creds, int n, int *roles) {
    for (int k = 0; k < n; k++) roles[k] = creds[k] && creds[k][0] ? g_role : 0;
}
int load_user_accounts(struct user_account *users, int max_users, int *auth_enabled) {
    (void)users;
    (void)max_users;
    if (auth_enabled) *auth_enabled = 1;
    return 1;
}

/* ---- the rest of the Hub, as little as hub_ws.c needs ---- */
int config_store_get_settings(struct hub_settings *settings) {
    memset(settings, 0, sizeof(*settings));
    return 0;
}
void hub_info_add_status_fields(cJSON *obj, const struct hub_settings *settings) {
    (void)obj;
    (void)settings;
}
cJSON *hub_cmd_execute_from(const cJSON *req, int role, int origin) {
    (void)req;
    (void)role;
    (void)origin;
    return NULL;
}
void hub_events_emit(hub_event_type_t type, cJSON *payload) {
    (void)type;
    cJSON_Delete(payload);
}
const cJSON *hub_events_last(hub_event_type_t type) {
    (void)type;
    return NULL;
}
uint32_t hub_events_last_seq(void) { return 0; }
const char *orch_get_current_activity(void) { return "-1"; }
int orch_get_queued_activity(char *buf, size_t len) {
    (void)buf;
    (void)len;
    return 0;
}
orch_state_t orch_get_state(void) { return ORCH_STATE_IDLE; }
int orch_is_busy(void) { return 0; }
int orch_is_sending(void) { return 0; }
const orch_frame_t *orch_progress_frame(void) { return NULL; }
cJSON *sleep_timer_status(void) { return NULL; }
cJSON *state_watch_config_mtimes(void) { return NULL; }
cJSON *ha_bridge_status(const cJSON *devices_root) { (void)devices_root; return NULL; }
cJSON *device_state_entries(const char *device) {
    (void)device;
    return cJSON_CreateArray();
}

/* ---- the window: credential ends and a client registers right after the pass ---- */
static const char *UPG = "GET /ws HTTP/1.1\r\nUpgrade: websocket\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
static int g_arm;        /* the next pass opens the window */
static int g_sv[2] = {-1, -1};
static int g_late_role;  /* role the fake gives from the next pass on */

int __real_ws_recheck_clients(unsigned int auth_gen, int force,
                              void (*roles_of)(const char *const *creds, int n, int *roles));
int __wrap_ws_recheck_clients(unsigned int auth_gen, int force,
                              void (*roles_of)(const char *const *creds, int n, int *roles)) {
    int closed = __real_ws_recheck_clients(auth_gen, force, roles_of);
    if (g_arm) {
        g_arm = 0;
        unsigned int checked = g_gen; /* the upgrade read this before its check */
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, g_sv) == 0 &&
            ws_handle_upgrade_cred(g_sv[0], UPG, 2, "Stoken", checked) == 0) {
            char resp[256];
            ssize_t rn = read(g_sv[1], resp, sizeof(resp) - 1); /* the 101 */
            (void)rn;
        }
        g_gen++;              /* the credential ends (logout on another thread) */
        g_role = g_late_role; /* what the next pass finds */
    }
    return closed;
}

/* first byte of the next frame on the peer: 0x81 text (the snapshot), 0x88 close, -1 nothing,
 * 0 closed without a frame; *code gets the close code */
static int peer_frame(int peer, int *code) {
    struct pollfd p = {peer, POLLIN, 0};
    if (poll(&p, 1, 200) <= 0) return -1;
    unsigned char b[4096];
    ssize_t n = read(peer, b, sizeof(b));
    if (n <= 0) return 0;
    if (code) *code = (n >= 4 && b[0] == 0x88 && b[1] == 2) ? ((b[2] << 8) | b[3]) : -1;
    return b[0];
}

static void run(int still_valid) {
    printf("%s\n", still_valid ? "credential still valid:" : "credential ended in the window:");
    g_role = 2;
    g_late_role = still_valid ? 2 : 0;
    g_arm = 1;
    hub_ws_tick(); /* the pass, then the window, then the pending clients */
    int code = -1;
    check("tick 1: no snapshot for a client checked against the old generation",
          peer_frame(g_sv[1], &code) == -1);
    hub_ws_tick();
    int f = peer_frame(g_sv[1], &code);
    if (still_valid) {
        check("tick 2: the pass checked it again, the snapshot goes out", f == 0x81);
        ws_remove_client(g_sv[0]);
    } else {
        check("tick 2: closed with 1008, no snapshot", f == 0x88 && code == WS_CLOSE_POLICY);
    }
    close(g_sv[1]);
    g_sv[0] = g_sv[1] = -1;
}

int main(void) {
    printf("hub_ws_tick generation tests\n");
    ws_server_init();
    run(0);
    run(1);
    printf(g_fail ? "FAILED: %d\n" : "all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
