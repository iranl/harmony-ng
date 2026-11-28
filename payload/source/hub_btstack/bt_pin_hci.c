/* The HCI side of legacy PIN pairing (bt_pin.c keeps the state): the answers to the controller's
 * PIN code requests, the wait for the code the user types, and the end of a pairing session.
 * 0000 first, the host's own code when it refuses that. Its own file so the tests can drive it
 * on the fake BTstack (tests/test_bt_ps3_pin.c). */
#include "bt_cmd.h"
#include "bt_pairing.h"
#include "bt_pin.h"

static btstack_timer_source_t s_pin_timer;

static void pin_timer_handler(btstack_timer_source_t *ts) {
    UNUSED(ts);
    bd_addr_t addr;
    if (pin_take_timeout(btstack_run_loop_get_time_ms(), addr)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Classic BT: no PIN entered for %s in %d s -> rejecting", bd_addr_to_str(addr), PIN_WAIT_MS / 1000);
        log_msg(msg);
        gap_pin_code_negative(addr);
        update_status(app_state == APP_READY ? "ready" : "standby");
    }
}

void bt_pin_request(bd_addr_t addr) {
    char msg[160];
    bd_addr_t held;
    bool other_held = pin_state() == PIN_STATE_WAITING && memcmp(pin_state_addr(), addr, 6) != 0;
    if (other_held) memcpy(held, pin_state_addr(), 6);
    if (pin_on_request(addr, btstack_run_loop_get_time_ms()) == PIN_ACTION_DEFAULT) {
        snprintf(msg, sizeof(msg), "Classic BT: PIN code requested by %s -> sending default '" PIN_DEFAULT "'", bd_addr_to_str(addr));
        log_msg(msg);
        gap_pin_code_response(addr, PIN_DEFAULT);
        return;
    }
    snprintf(msg, sizeof(msg), "Classic BT: PIN code requested by %s, which refused '" PIN_DEFAULT "' -> waiting %d s for the code it shows",
             bd_addr_to_str(addr), PIN_WAIT_MS / 1000);
    log_msg(msg);
    if (other_held) {
        /* one code box: the host held before gets its answer now instead of none */
        snprintf(msg, sizeof(msg), "Classic BT: PIN request of %s replaced -> rejecting it", bd_addr_to_str(held));
        log_msg(msg);
        gap_pin_code_negative(held);
    }
    pairing_timeout_hold_pin();
    btstack_run_loop_remove_timer(&s_pin_timer);
    btstack_run_loop_set_timer_handler(&s_pin_timer, pin_timer_handler);
    btstack_run_loop_set_timer(&s_pin_timer, PIN_WAIT_MS);
    btstack_run_loop_add_timer(&s_pin_timer);
    update_status(app_state == APP_READY ? "ready" : "standby");
}

void bt_pin_link_dropped(const uint8_t addr[6], uint8_t reason) {
    if (!g_host_pairing) return;
    pin_refusal_t what = pin_on_disconnect(addr);
    /* the held host gave up (or none was held): its 25 s wait is over, take the timer out of the
     * run loop now instead of letting it fire for nothing. A held request of another host keeps it. */
    if (pin_state() != PIN_STATE_WAITING) btstack_run_loop_remove_timer(&s_pin_timer);
    if (what == PIN_REFUSED_NONE) return;
    /* got 0000 or the typed code and dropped the link without a key: it wants (another try at) its own code */
    char msg[192];
    if (what == PIN_REFUSED_CODE) {
        snprintf(msg, sizeof(msg), "Classic BT: %s did not accept the entered PIN (reason 0x%02x): pair it again from the host and enter the code it shows",
                 bd_addr_to_str(addr), reason);
    } else {
        snprintf(msg, sizeof(msg), "Classic BT: %s refused PIN '" PIN_DEFAULT "' (reason 0x%02x): pair it again from the host and enter the code it shows",
                 bd_addr_to_str(addr), reason);
    }
    log_msg(msg);
    pairing_timeout_restart();
}

void bt_pin_command(const char *cmd) {
    bd_addr_t addr;
    char msg[128];
    if (strncasecmp(cmd, "pin_cancel", 10) == 0) {
        if (pin_take_cancel(addr)) {
            btstack_run_loop_remove_timer(&s_pin_timer);
            snprintf(msg, sizeof(msg), "Classic BT: PIN entry for %s cancelled -> rejecting", bd_addr_to_str(addr));
            log_msg(msg);
            gap_pin_code_negative(addr);
        }
        update_status(app_state == APP_READY ? "ready" : "standby");
        return;
    }
    const char *pin = cmd + 9;
    while (*pin == ' ') pin++;
    if (!pin_take_reply(pin, addr)) {
        log_msg(pin_state() == PIN_STATE_WAITING ? "pin_reply: not 1 to 16 digits, ignored"
                                                 : "pin_reply: no PIN request is waiting, ignored");
        return;
    }
    btstack_run_loop_remove_timer(&s_pin_timer);
    /* BTstack keeps the pointer and copies the digits only when hci_run() sends the reply,
     * which can be later than this call: they must outlive the command buffer */
    static char s_pin_reply[PIN_MAX_LEN + 1];
    snprintf(s_pin_reply, sizeof(s_pin_reply), "%s", pin);
    snprintf(msg, sizeof(msg), "Classic BT: sending the entered PIN (%u digits) to %s", (unsigned)strlen(s_pin_reply), bd_addr_to_str(addr));
    log_msg(msg);
    int err = gap_pin_code_response(addr, s_pin_reply);
    if (err) {
        snprintf(msg, sizeof(msg), "Classic BT: PIN reply to %s not sent (BTstack error 0x%02x)", bd_addr_to_str(addr), err);
        log_msg(msg);
    }
    update_status(app_state == APP_READY ? "ready" : "standby");
}

void bt_pin_pairing_end(void) {
    bd_addr_t addr;
    btstack_run_loop_remove_timer(&s_pin_timer);
    /* the host keeps its mark: paired again, it is asked for its code at the first try */
    if (pin_take_end(addr)) gap_pin_code_negative(addr);
    pin_session_end();
}
