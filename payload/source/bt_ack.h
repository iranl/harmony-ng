#ifndef HARMONY_BT_ACK_H
#define HARMONY_BT_ACK_H

/*
 * Bluetooth acknowledgements, hub_daemon's side (roadmap 3.3, docs/API.md 6.9).
 *
 * hub_daemon owns a datagram socket (HUB_BT_REPLY_SOCK) on which hub_btstack answers the Bluetooth
 * commands that carry a request id and pushes its link events (hub_btstack/bt_reply.h has the
 * lines). A thread reads it; nothing here runs on the main loop or the key path.
 *
 * Request ids are used only while the running hub_btstack has said HELLO: an older hub_btstack
 * sends no replies, and then every command goes out as before, untracked.
 *
 * Waiting for a reply (bt_ack_wait) blocks the calling thread: never call it on the main loop
 * (WebSocket, MQTT, activity steps run there) and never for a key from a remote, which is sent
 * and never waits (ACTIVITY_FSM_DESIGN.md section 4). The REST worker of POST /api/ir-send with
 * "wait": true and the activity state machine (roadmap 3.2) are the callers.
 *
 * Use, on a thread that may block:
 *     bt_ack_track_begin();                  the next Bluetooth command of this thread is kept
 *     hw_device_command_send_ref(...);       sends it (hw_action.c starts the request)
 *     uint32_t id = bt_ack_track_end();      its request id, 0 when untracked
 *     bt_ack_result_t res;
 *     if (id) bt_ack_wait(id, 2000, &res);   BT_ACK_ACKED, BT_ACK_NACKED, or BT_ACK_PENDING
 *     bt_ack_release(id);                    the slot is free again
 * One line per tracked call: the request returned is the one of the first Bluetooth line the call
 * wrote (the one kept); a later line of the same call is not tracked. hw_action.c's senders write
 * one line per call.
 * A request nobody keeps is answered in the log only (NACK of a key, with its reason).
 */

#include <stdint.h>

#include "bt_sockets.h" /* HUB_BT_REPLY_SOCK, HUB_BTSTACK_SOCK */
/* Longest wait of POST /api/ir-send with "wait": true */
#define BT_ACK_REST_WAIT_MS 2000

typedef enum {
    BT_ACK_PENDING = 0, /* no reply yet (a key kept until its host's link opens waits for it) */
    BT_ACK_ACKED,       /* the reports went to the controller on the host's open channel */
    BT_ACK_NACKED,      /* they did not: reason */
    BT_ACK_GONE         /* hub_btstack stopped or restarted before it answered */
} bt_ack_state_t;

typedef struct {
    bt_ack_state_t state;
    char reason[16]; /* NACK: no_host, no_link, link_closed, queue_full, refused, not_sent, timeout,
                      * too_many (docs/API.md 6.9) */
    char addr[18];   /* ACK: the host, "-" for a command that sends no report */
} bt_ack_result_t;

/* One host's link as hub_btstack last reported it (its status file has the same) */
enum { BT_ACK_END_NONE = 0, BT_ACK_END_HOST, BT_ACK_END_HUB, BT_ACK_END_TIMEOUT, BT_ACK_END_FAILED };
typedef struct bt_ack_link {
    char addr[18];
    int connected;
    int end;                 /* BT_ACK_END_* */
    long long ms;            /* CLOCK_MONOTONIC ms of the last link event, 0 none */
} bt_ack_link_t;
/* Every instance's hosts together (one hub_btstack per Bluetooth adapter, bt_adapters.h; each
 * has up to 4 hosts) */
#define BT_ACK_LINKS_MAX 16

/* Binds the socket at path, starts the reader thread and asks a running hub_btstack for its
 * links (link_sync). 0, or -1 when it could not (then everything stays as without it). */
int bt_ack_start(const char *path);
/* 1 while a running hub_btstack answers requests (it said HELLO and its process is alive) */
int bt_ack_active(void);
/* The same for one instance (bt_adapters.h; NULL or "": "default") */
int bt_ack_active_inst(const char *inst);
/* The configured instances (bt_route.c, at the start and on every change of bt_adapters.json):
 * link_sync goes to each of them. "default" is always one. An instance that said HELLO stays
 * known until its process is gone. */
void bt_ack_set_instances(const char *const *ids, int n);
/* 1 while the host addr has an open HID link, as a hub_btstack last reported it */
int bt_ack_host_linked(const char *addr);
/* Called with every host's link on each change, from the reader thread: the hosts of every
 * running instance; alive 0: no hub_btstack runs (every bt_link device is unknown, API.md 13.2).
 * A host of an instance that is gone is left out: its device is unknown. */
typedef void (*bt_ack_links_fn)(const bt_ack_link_t *links, int n, int alive);
void bt_ack_set_links_listener(bt_ack_links_fn fn);

/* hw_action.c, for each Bluetooth line it writes to the key pipe: a request id for it (0: none,
 * the line goes without). label names the command in the log; log_nack: a NACK is logged. */
uint32_t bt_ack_begin(const char *label, int log_nack);
/* The same for a line written to instance inst's key pipe (NULL or "": "default"): 0 while that
 * instance does not answer, and its requests end (BT_ACK_GONE) when it stops */
uint32_t bt_ack_begin_to(const char *inst, const char *label, int log_nack);
/* fn(arg, res) once when the request is over: its reply came, hub_btstack is gone (BT_ACK_GONE),
 * or no reply came within BT_ACK_REPLY_MAX_MS or before its slot was needed (BT_ACK_PENDING). Set
 * it before the line is written. res NULL (a key of hub_btstack's own only): it sent nothing, the
 * key goes another way. fn runs with the lock of this file held, on any thread: it must
 * not call back here nor wait. */
typedef void (*bt_ack_done_fn)(void *arg, const bt_ack_result_t *res);
void bt_ack_on_done(uint32_t id, bt_ack_done_fn fn, void *arg);
/* hub_btstack answers a kept key 12.5 s after it at the latest (docs/API.md 6.9), and a margin */
#define BT_ACK_REPLY_MAX_MS 13000
/* The pipe did not take the line: the request is dropped. 1 when its fn was still to be called
 * (it is not: arg is the caller's again). */
int bt_ack_cancel(uint32_t id);
/* A key hub_btstack sends to a host itself, for the Bluetooth remote ("KEY", bt_reply.h). The
 * listener (reader thread) returns the arg fn gets with the key's result; NULL: no fn. */
typedef void *(*bt_ack_key_fn)(const char *device, const char *command_id, const char *command,
                               const char *button, int action);
void bt_ack_set_key_listener(bt_ack_key_fn listener, bt_ack_done_fn fn);
/* hub_btstack's own request ids have this bit, hub_daemon's never (hub_btstack/bt_reply.h) */
#define BT_ACK_OWN_ID 0x80000000u

/* See the top of this file */
void bt_ack_track_begin(void);
uint32_t bt_ack_track_end(void);
/* Waits up to timeout_ms for the reply (a thread that may block: never the main loop or a key path) */
bt_ack_state_t bt_ack_wait(uint32_t id, int timeout_ms, bt_ack_result_t *out);
/* The state now, without waiting (BT_ACK_PENDING while no reply came): for a caller that looks
 * again later, from any thread */
bt_ack_state_t bt_ack_peek(uint32_t id, bt_ack_result_t *out);
void bt_ack_release(uint32_t id);
/* A NACK reason in words, for logs and answers */
const char *bt_ack_reason_text(const char *reason);

#endif
