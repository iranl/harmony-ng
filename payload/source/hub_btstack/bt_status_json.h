#ifndef HARMONY_BT_STATUS_JSON_H
#define HARMONY_BT_STATUS_JSON_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/*
 * hub_btstack's status file (/tmp/hub_btstack_status.json), written by update_status() in
 * bt_pairing.c. The writer has no BTstack dependency so the tests can produce the exact file
 * from dummy values (tests/bt_status_sample.c). Shape:
 *   backend, pid, state (the LE remote link's state), target (the LE remote's address),
 *   last_button, last_seen, remote {connected, addr}, host {connected, addr, name, pairing}
 *   (the host keys go to), hosts [{addr, name, connected, paired, cid, profile, pages}] (every
 *   known host; profile "keyboard" or "ps3"; pages: what a keyboard host gets, of "keyboard",
 *   "media", "mouse", empty for ps3; paired_pages: the pages of the record it paired with, a page
 *   outside it needs a new pairing), pin {state, addr, name, reason} (legacy PIN pairing, bt_pin.h:
 *   state "none", "required" or "waiting"; reason "default_refused" or "wrong_pin" for required,
 *   else null).
 * hub_daemon adds ok, running, connected and pairing when it serves it (state_watch.c).
 */

#define BT_STATUS_MAX_HOSTS 4
#define BT_STATUS_ADDR_LEN 18 /* "AA:BB:CC:DD:EE:FF" + NUL */

typedef struct {
    char addr[BT_STATUS_ADDR_LEN];
    const char *name;
    bool connected;
    bool paired;
    uint16_t cid;
    const char *profile;
    uint8_t pages; /* BT_PAGE_* (bt_pages.h) sent; 0 = none (ps3) */
    uint8_t paired_pages; /* BT_PAGE_* of the record it paired with */
} bt_status_host_t;

typedef struct {
    int pid;
    const char *state;
    char target[BT_STATUS_ADDR_LEN];
    const char *last_button;
    long last_seen;
    bool remote_connected;
    char remote_addr[BT_STATUS_ADDR_LEN];
    bool host_connected;
    char host_addr[BT_STATUS_ADDR_LEN];
    const char *host_name;
    bool host_pairing;
    const char *pin_state;
    char pin_addr[BT_STATUS_ADDR_LEN];
    const char *pin_name;
    const char *pin_reason; /* NULL: null */
    int nhosts;
    bt_status_host_t hosts[BT_STATUS_MAX_HOSTS];
} bt_status_view_t;

/* Writes the status object (strings JSON-escaped); same layout as before the split */
void bt_status_write(FILE *f, const bt_status_view_t *v);

#endif
