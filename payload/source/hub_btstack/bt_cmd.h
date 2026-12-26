#ifndef HARMONY_BT_CMD_H
#define HARMONY_BT_CMD_H

#include "bt_state.h"
#include "bt_pin.h"

#ifdef __cplusplus
extern "C" {
#endif

extern btstack_timer_source_t cmd_poll_timer;

void execute_btstack_cmd(const char *cmd_in);
/* Set by bt_main.c with more than one adapter (docs/API.md 6.10): plugins send bt_page, adv and
 * adv_listen to the default socket, and the default instance hands each one it has not the role
 * for to the instance that has it. Answers 1 when the command went there (not run here). NULL in
 * the unit tests. */
extern int (*bt_cmd_forward)(const char *cmd, const char *verb);
void poll_bthid_fifo(void);
void init_cmd_socket(void);
void cleanup_cmd_socket(void);
void check_command_file(void);
void cmd_poll_timeout(btstack_timer_source_t *ts);
/* Pairing mode: on for at most PAIRING_TIMEOUT_MS, then off as with pair_host_off */
#define PAIRING_TIMEOUT_MS (180 * 1000)
void pairing_mode_off(const char *reason);
void pairing_timeout_cancel(void);
/* Pairing mode gets PAIRING_TIMEOUT_MS again when a host refuses 0000 (the user pairs it again),
 * but runs no longer than PAIRING_MAX_MS after pair_host_on: a host that keeps retrying cannot
 * keep it on. Near the limit it gets what is left. */
#define PAIRING_MAX_MS (2 * PAIRING_TIMEOUT_MS)
void pairing_timeout_restart(void);
/* A PIN request is held (bt_pin.h): pairing mode stays on until the wait for the code is over,
 * PIN_WAIT_MS plus a margin, even past PAIRING_MAX_MS, but never past PAIRING_MAX_MS plus that */
#define PAIRING_PIN_HOLD_MS (PIN_WAIT_MS + 5000)
void pairing_timeout_hold_pin(void);

/* In bt_main.c (it touches the SDP records):
 * what the Hub offers itself as while pairing: name, class of device and SDP records of the
 * keyboard or of the BD Remote (BT_PROFILE_*); back to the keyboard when pairing ends */
void bt_set_pairing_profile(uint8_t profile);
/* name, class of device and SDP records of a profile with these pages (BT_PAGE_*): served
 * before the Hub connects to a host, so a host that reads them again sees its own */
void bt_serve_sdp(uint8_t profile, uint8_t pages);
/* the same for host addr, with the btVendorId, btProductId and btName its device stores in
 * devices.json (the defaults when it stores none) */
void bt_serve_sdp_for_host(const bd_addr_t addr, uint8_t profile, uint8_t pages);
/* bt_hid.c: a raw report (a1 <id> ...) of a page the target host gets; logs a drop */
bool bt_pages_report_ok(const uint8_t *r, int len);
void bt_pages_note_drop(const char *msg);
/* In bt_pin_hci.c (the HCI PIN replies; bt_pin.c keeps the state):
 * a PIN code request from addr while pairing mode is on: 0000 at once, or held for the code */
void bt_pin_request(bd_addr_t addr);
/* a host's link dropped (reason: the HCI reason code); while pairing, a host that got a PIN and
 * no link key wants its own code: say so and give the user time to pair it again */
void bt_pin_link_dropped(const uint8_t addr[6], uint8_t reason);
/* "pin_reply <digits>" / "pin_cancel": the answer to a held PIN request (bt_pin.h) */
void bt_pin_command(const char *cmd);
/* Pairing mode ended: a held PIN request gets a negative reply, the session is forgotten */
void bt_pin_pairing_end(void);
/* Generic Classic BT page: called from HCI_EVENT_CONNECTION_COMPLETE */
void bt_page_on_complete(const bd_addr_t addr, uint8_t status, hci_con_handle_t handle);

/* The controller's own BD_ADDR from BT_BD_ADDR_FILE (one address, aa:bb:cc:dd:ee:ff): 1 and the
 * address in out, or 0 when the file is missing, empty or not an address. A board whose controller
 * has no address of its own (a Raspberry Pi's Broadcom chip starts with a placeholder that every
 * such Pi shares) writes it there; the Hub has none. */
int bt_bd_addr_conf_read(bd_addr_t out);
/* BTstack's chipset set_bd_addr_command (sent at power on, after the local version is read, when
 * hci_set_bd_addr was called): the controller's command that sets addr, built into cmd (the HCI
 * packet buffer). A controller with no such command known here gets Read_BD_ADDR instead, so the
 * init goes on with its own address, and the log says so. */
void bt_bd_addr_set_command(bd_addr_t addr, uint8_t *cmd);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_BT_CMD_H */
