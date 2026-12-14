/* The kept key goes out once its host has settled (bt_wake_send.h). Moved from bt_main.c as it
 * was, so that the tests can run it. */
#include <stdio.h>
#include <string.h>

#include "bt_hid.h"
#include "bt_reply.h"
#include "bt_wake_key.h"
#include "bt_wake_send.h"

static btstack_timer_source_t s_wake_key_timer;
static char s_wake_key_btn[64];
static uint16_t s_wake_key_cid;
/* the request of the key's command (bt_reply.h): answered when the key goes out or is dropped */
static uint32_t s_wake_key_req;

static bool host_cid_connected(uint16_t cid) {
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (g_hosts[i].connected && g_hosts[i].hid_cid == cid) return true;
    }
    return false;
}

static void wake_key_timer_handler(btstack_timer_source_t *ts) {
    UNUSED(ts);
    char pbtn[64];
    strncpy(pbtn, s_wake_key_btn, sizeof(pbtn) - 1);
    pbtn[sizeof(pbtn) - 1] = 0;
    s_wake_key_btn[0] = 0;
    uint32_t req = s_wake_key_req;
    s_wake_key_req = 0;
    if (!pbtn[0]) return;
    if (!host_cid_connected(s_wake_key_cid)) {
        log_msg("Buffered wake report dropped: the host disconnected before it settled");
        bt_req_nack(req, "link_closed");
        return;
    }
    /* its reports count for the request of the command that kept it */
    bt_req_resume(req);
    /* Sent to the host that opened (the one it was kept for), not to whatever host is the
     * target by now: a key for another host may have come in the meantime */
    int saved_idx = g_active_host_idx;
    for (int i = 0; i < MAX_HOST_CONNS; i++) {
        if (g_hosts[i].connected && g_hosts[i].hid_cid == s_wake_key_cid) g_active_host_idx = i;
    }
    uint8_t mod = 0, kc = 0;
    unsigned int ps3 = 0;
    if (sscanf(pbtn, "KEY %hhx %hhx", &mod, &kc) == 2) {
        send_host_keyboard_report(mod, kc);
        log_msg("Dispatched buffered wake keyboard report to host");
    } else if (sscanf(pbtn, "PS3 %x", &ps3) == 1) {
        if (send_host_ps3_code(ps3)) log_msg("Dispatched buffered wake BD Remote key to host");
    } else if (strncmp(pbtn, "CONSUMER ", 9) == 0) {
        unsigned int usage = 0;
        if (sscanf(pbtn + 9, "%x", &usage) == 1) {
            send_host_consumer_report((uint16_t)usage);
            log_msg("Dispatched buffered wake consumer report to host");
        }
    }
    bt_req_end(true, true);
    g_active_host_idx = saved_idx;
}

/* Called when the HID channel of host addr opened: the key kept for that host (if fresh) goes out
 * after WAKE_KEY_SETTLE_MS; a key kept for another host stays for that host's own open */
void wake_key_schedule(uint16_t cid, const bd_addr_t addr) {
    if (wake_key_take(addr, s_wake_key_btn, sizeof(s_wake_key_btn))) {
        /* a key still waiting for an earlier channel is replaced: never sent */
        if (s_wake_key_req && s_wake_key_req != g_wake_key_taken_req) bt_req_nack(s_wake_key_req, "link_closed");
        s_wake_key_req = g_wake_key_taken_req;
        g_wake_key_taken_req = 0;
        s_wake_key_cid = cid;
        btstack_run_loop_remove_timer(&s_wake_key_timer);
        btstack_run_loop_set_timer_handler(&s_wake_key_timer, wake_key_timer_handler);
        btstack_run_loop_set_timer(&s_wake_key_timer, WAKE_KEY_SETTLE_MS);
        btstack_run_loop_add_timer(&s_wake_key_timer);
        char msg[96];
        snprintf(msg, sizeof(msg), "Buffered wake report queued, sent in %d ms once the host has settled", WAKE_KEY_SETTLE_MS);
        log_msg(msg);
    }
}

void wake_key_link_closed(uint16_t cid) {
    if (cid != 0 && cid == s_wake_key_cid) {
        /* the buffered wake key was meant for this channel: never send it on a later one */
        btstack_run_loop_remove_timer(&s_wake_key_timer);
        s_wake_key_btn[0] = '\0';
        bt_req_nack(s_wake_key_req, "link_closed");
        s_wake_key_req = 0;
    }
}
