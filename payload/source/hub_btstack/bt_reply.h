#ifndef HARMONY_BT_REPLY_H
#define HARMONY_BT_REPLY_H

/*
 * hub_btstack's answers to hub_daemon (roadmap 3.3, docs/API.md 6.9): request replies and link
 * events, as one-line datagrams on hub_daemon's socket BT_REPLY_SOCK. hub_btstack never waits for
 * the socket: a datagram it cannot hand over at once is lost, and hub_daemon notices a lost link
 * event by the sequence number (and asks for the whole state again with "link_sync").
 *
 *   ACK <id> <addr>                  the command's reports went to the controller on that host's
 *                                    open HID channel (<addr> "-" for a command that sends none)
 *   NACK <id> <reason>               it did not: no_host, no_link, link_closed, queue_full,
 *                                    refused, not_sent, timeout, too_many
 *   KEY <id> <action>\t<device>\t<commandId>\t<command>\t<button>
 *                                    a key the Bluetooth remote sends to a host from here, action
 *                                    press, release or tap: its ACK or NACK follows, for the
 *                                    device_command event (docs/API.md 14.2). These ids have
 *                                    BT_REQ_OWN_ID set, hub_daemon's never.
 *   KEY <id> none                    nothing was sent for it: the key goes over POST /api/ir-send
 *   HELLO <pid> <proto> <seq> <n> [<addr> <up|down> <end> <ms>]...
 *                                    hub_btstack started, or answers link_sync: every host's link
 *   LINK_UP <addr> <ms> <seq>        a host's HID link opened
 *   LINK_DOWN <addr> <end> <ms> <seq>  it is down: end host, hub, timeout, failed or none
 *   LINK_GONE <addr> <seq>           the host left the host table (forgotten)
 *
 * The request id comes on the key pipe, after the address of the TARGET line in front of the
 * command: "TARGET <addr> req=<id>". hub_daemon adds it only after a HELLO: an older hub_btstack
 * never sends one, and it ignores text after the address anyway (parse_bd_addr()).
 *
 * The link events carry what the status file carries (connected, link_end, link_ms), at the same
 * moments: they are sent from update_status(), so hub_daemon's device state (bt_link, API.md 13.2)
 * sees the same thing from either.
 *
 * No BTstack dependency: the host tests build it with the other hub_btstack sources.
 */

#include <stdbool.h>
#include <stdint.h>

#include "../bt_sockets.h"
#ifndef BT_REPLY_SOCK
#define BT_REPLY_SOCK HUB_BT_REPLY_SOCK /* a test build sets its own */
#endif
#define BT_REPLY_PROTO 1

/* The kept (wake) key, bt_wake_key.h: never sent once it is WAKE_KEY_MAX_AGE_S old, and it goes
 * out WAKE_KEY_SETTLE_MS after its host's HID channel opened. Here so that the request limit below
 * follows them. */
#define WAKE_KEY_MAX_AGE_S 10
#define WAKE_KEY_SETTLE_MS 1500

/* A request still waiting for its reports after this long is answered NACK timeout (its reports
 * may still go out later). A request whose key is kept for a host whose link is down is answered
 * NACK no_link once that key can no longer go out: its age limit, its settle time, 1 s of margin
 * (the age is counted in whole seconds). */
#define BT_REQ_MAX_MS 5000
#define BT_REQ_WAKE_MAX_MS (WAKE_KEY_MAX_AGE_S * 1000 + WAKE_KEY_SETTLE_MS + 1000)
#define BT_REQ_MAX 32

/* The request of the command being handled (0: none): bt_hid.c tags its reports with it */
extern uint32_t g_bt_req_cur;
/* The request of the key kept for a host whose link is down (bt_wake_key.h; 0: none) */
extern uint32_t g_pending_wake_req;
/* The request of the kept key that wake_key_take() just handed out */
extern uint32_t g_wake_key_taken_req;

/* Where a full hub_daemon socket is logged (bt_main.c sets log_msg; NULL: not logged) */
extern void (*bt_reply_log)(const char *msg);
/* With more than one adapter (../bt_adapters.h): this instance's id, sent as " inst=<id>" at the
 * end of HELLO and the link events so hub_daemon knows whose links they are; NULL with one
 * adapter (the lines are then as before). Older hub_daemons ignore the extra word. */
extern const char *bt_reply_instance;
/* Startup: HELLO with no hosts (hub_daemon forgets the links of the hub_btstack before) */
void bt_reply_init(void);
/* link_sync from hub_daemon: HELLO with every host's link as last sent */
void bt_reply_hello(void);

/* The limits of BT_REQ_MAX_MS and BT_REQ_WAKE_MAX_MS: run from the 100 ms command poll timer */
void bt_req_tick(void);
/* "req=<id>" on a TARGET line: the id of the next command line */
void bt_req_take(uint32_t id);
/* A command line starts: the id taken (if any) becomes the current request */
void bt_req_begin(void);
/* A key of the Bluetooth remote sent from here: tells hub_daemon and starts its request, ended as
 * a command line's */
#define BT_REQ_OWN_ID 0x80000000u
void bt_req_begin_own(const char *action, const char *device, const char *command_id, const char *command,
                      const char *button);
/* It sent nothing and goes to hub_daemon instead */
void bt_req_drop_own(void);
/* The command line was handled. known: the target host could be used (not BT_HOST_IDX_NONE);
 * link_up: the target host has an open HID channel. Sends the answer when everything is known. */
void bt_req_end(bool known, bool link_up);
/* The line was a command that sends no report (connect_host, ...): ACK <id> - */
void bt_req_end_command(void);
/* A report of the current command, about to be queued. on_target: it goes to the command's host
 * (a release of an earlier key on another host does not count). Returns its tag (0: untracked). */
uint32_t bt_req_note_report(bool on_target, const char *addr);
/* hidq's verdict on a tagged report (bt_hid_queue.h hidq_done_fn) */
void bt_req_report_done(uint32_t tag, int ok, const char *why);
/* The current command was taken without a report now (text typed from a timer) */
void bt_req_note_taken(void);
/* NACK <id> <why> for a waiting request (the kept key's link closed, ...) */
void bt_req_nack(uint32_t id, const char *why);
/* The kept key of a request goes out now: its reports count for it until bt_req_end() */
void bt_req_resume(uint32_t id);
/* Requests answered, sent, and replies the socket did not take, since start (tests, logs) */
unsigned bt_reply_sent_count(void);
unsigned bt_reply_lost_count(void);

/* One host's link as the status file shows it */
typedef struct {
    char addr[18];
    bool connected;
    uint8_t end;               /* BT_LINK_END_* (bt_status_json.h) */
    unsigned long long ms;     /* CLOCK_MONOTONIC ms of the last link event, 0 none */
} bt_reply_link_t;
/* The hosts of a new status: one event per host whose link changed since the last call */
void bt_reply_links(const bt_reply_link_t *links, int n);

/* Tests: the clock of the request limits (default CLOCK_MONOTONIC ms) */
extern uint32_t (*bt_reply_clock)(void);

#endif
