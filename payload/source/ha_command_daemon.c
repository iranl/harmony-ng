/* The command channel of the Home Assistant bridge in the daemon (docs/API.md 12.1 "Who may send"
 * and 12.4): the sender hw_action.c calls for a Home Assistant command, on the WebSocket server,
 * the accounts and the MQTT settings. Kept apart from ha_command.c, which is tested with its own
 * hooks (tests/test_ha_command.c). */
#include "ha_command.h"
#include "hw_action.h"
#include "ws_server.h"
#include "http_auth.h"
#include "hub_mqtt.h"

#include <stdio.h>
#include <string.h>

static int hcd_send_text(int fd, unsigned int gen, const char *text) {
    if (ws_client_gen(fd) != gen) return -1;
    return ws_send_text(fd, text);
}

/* 12.1: authentication off refuses every source; MQTT runs as admin, so it needs the Hub to log
 * in to the broker with a user name and a password (as the development update channels, 10.6a) */
static int hcd_allowed(int origin) {
    if (!http_auth_is_enabled()) return HW_ERR_HA_AUTH;
    if (origin == HA_ORIGIN_MQTT && !hub_mqtt_broker_has_login()) return HW_ERR_HA_MQTT;
    return 0;
}

static int code_of(int http) {
    switch (http) {
    case 200: return 0;
    case 502: return HW_ERR_HA_FAILED;
    case 504: return HW_ERR_HA_TIMEOUT;
    default: return HW_ERR_HA_NO_BRIDGE;
    }
}

static int hcd_send(const hw_ha_send_t *r) {
    hw_send_ctx_t *ctx = r->ctx;
    ha_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.device = r->device;
    c.device_key = r->device_key;
    c.command = r->command;
    c.command_key = r->command_key;
    c.value = r->value;
    c.origin = ctx->origin;
    c.slot = ctx->slot;
    c.step = r->step;
    c.action = r->action;

    if (ctx->wait == HW_HA_WAIT_SYNC && r->action == HW_BTN_ACTION_TAP) {
        /* a REST tap waits on its worker for the result, at most HA_CMD_REST_WAITERS at once */
        if (!ha_cmd_connected()) return HW_ERR_HA_NO_BRIDGE;
        if (!ha_cmd_rest_take()) return HW_ERR_HA_WAITERS;
        ha_waiter_t w;
        memset(&w, 0, sizeof(w));
        int rc = ha_cmd_send(&c, &w);
        int code = rc == HA_SENT ? ha_cmd_wait(&w) : rc == HA_SKIPPED ? 200 : 503;
        ha_waiter_drop(&w);
        ha_cmd_rest_give();
        if (code == 502) snprintf(ctx->error, sizeof(ctx->error), "%s", w.error);
        return code_of(code);
    }
    if (ctx->wait == HW_HA_WAIT_ASYNC && ctx->waiter && r->action == HW_BTN_ACTION_TAP) {
        /* WebSocket and MQTT: the main loop answers when the waiter has its result */
        int rc = ha_cmd_send(&c, (ha_waiter_t *)ctx->waiter);
        if (rc == HA_SENT) return HW_ERR_HA_PENDING;
        return rc == HA_SKIPPED ? 0 : HW_ERR_HA_NO_BRIDGE;
    }
    int rc = ha_cmd_send(&c, NULL);
    return (rc == HA_SENT || rc == HA_SKIPPED) ? 0 : HW_ERR_HA_NO_BRIDGE;
}

void ha_command_daemon_init(void) {
    ha_cmd_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.send = hcd_send_text;
    ha_cmd_set_hooks(&h);
    hw_ha_sender_t s;
    memset(&s, 0, sizeof(s));
    s.allowed = hcd_allowed;
    s.send = hcd_send;
    s.connected = ha_cmd_connected;
    hw_set_ha_sender(&s);
}
