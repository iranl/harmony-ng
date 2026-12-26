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
 *   outside it needs a new pairing; link_end: why the last link ended or the last attempt failed,
 *   "host", "hub", "timeout", "failed" or null; link_ms: CLOCK_MONOTONIC milliseconds of the last
 *   link event, up or end, 0 when none since hub_btstack started), pin {state, addr, name, reason} (legacy PIN pairing, bt_pin.h:
 *   state "none", "required" or "waiting"; reason "default_refused" or "wrong_pin" for required,
 *   else null).
 * With more than one adapter (../bt_adapters.h) also, after backend: instance (the adapter's
 * id), hci (N of hciN), addr (the controller's BD_ADDR), manufacturer (its company id, -1 before
 * the controller is up) and roles (["ble_remote", "hid_host", "page", "adv"], this instance's).
 * With one adapter they are left out and the file is as before.
 * hub_daemon adds ok, running, connected and pairing when it serves it (state_watch.c), and takes
 * link_end and link_ms out: they feed its device state (bt_link, docs/API.md 13.2), not the API.
 */

#define BT_STATUS_MAX_HOSTS 4

/* Why a host's link ended, or why the Hub's attempt to open it failed (link_end in the file) */
enum {
    BT_LINK_END_NONE = 0, /* no end since the last link up, or nothing since the start: null */
    BT_LINK_END_HOST,     /* the host closed it (or it went out of range) */
    BT_LINK_END_HUB,      /* the Hub closed it (disconnect_host, pairing mode) or cancelled the attempt */
    BT_LINK_END_TIMEOUT,  /* the Hub's attempt got no answer (page or connection timeout) */
    BT_LINK_END_FAILED    /* the Hub's attempt failed another way (refused, security) */
};
/* "host", "hub", "timeout", "failed"; NULL for BT_LINK_END_NONE */
const char *bt_link_end_name(uint8_t end);
/* A failed open (HID_SUBEVENT_CONNECTION_OPENED status): hub_close when the Hub asked for the
 * close; the HCI and L2CAP timeout codes give BT_LINK_END_TIMEOUT */
uint8_t bt_link_end_open_failed(uint8_t status, bool hub_close);
/* An ACL link dropped without its HID close first: reason 0x16 (terminated by the local host) or
 * hub_close give BT_LINK_END_HUB, any other reason BT_LINK_END_HOST */
uint8_t bt_link_end_acl(uint8_t reason, bool hub_close);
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
    uint8_t link_end;     /* BT_LINK_END_* */
    unsigned long long link_ms; /* CLOCK_MONOTONIC ms of the last link event; 0: none */
} bt_status_host_t;

typedef struct {
    int pid;
    /* NULL with one adapter: the five instance fields are left out */
    const char *instance;
    int hci;
    char local_addr[BT_STATUS_ADDR_LEN];
    int manufacturer;
    const char *roles; /* "page,hid_host": role names, comma separated */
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
    /* Classic HID input (bt_classic_input.c): written only when a remote is registered or being registered */
    char classic_input_addr[BT_STATUS_ADDR_LEN];
    bool classic_input_connected;
    bool classic_input_pairing;
    int nhosts;
    bt_status_host_t hosts[BT_STATUS_MAX_HOSTS];
} bt_status_view_t;

/* Writes the status object (strings JSON-escaped); same layout as before the split */
void bt_status_write(FILE *f, const bt_status_view_t *v);

#endif
