#ifndef HARMONY_HA_COMMAND_H
#define HARMONY_HA_COMMAND_H

/*
 * The command channel of the Home Assistant bridge (docs/API.md 12.4): ha_command to the bridge's
 * connection, ha_command_result back from it.
 *
 * - Every command gets a random requestId (HA_CMD_ID_LEN characters, unique among those waiting)
 *   and waits for its result in a table of HA_CMD_TABLE entries for HA_CMD_TIMEOUT_MS. When the
 *   table is full the oldest entry is dropped as if its time were over (its waiter gets 504).
 * - A result is taken only from the bridge's connection and only for a requestId still waiting;
 *   anything else is ignored, with one log line per connection.
 * - When the bridge's connection closes (or another connection takes its place), every entry is
 *   answered 503 at once.
 * - Held keys (12.4 "Held keys"): a press sends; a hold sends again only for a step command, at
 *   most every HA_HOLD_INTERVAL_MS and only once the previous command of that held key has its
 *   result or its time is over; a release sends nothing.
 *
 * A sender that waits passes a waiter: a REST worker blocks in ha_cmd_wait() (at most
 * HA_CMD_REST_WAITERS at once, ha_cmd_rest_take()), the main loop polls the waiters of WebSocket
 * and MQTT replies with ha_waiter_check() and never blocks. Every function is safe from any
 * thread. The clock, the random bytes and the send to the bridge are hooks, so the unit test
 * (tests/test_ha_command.c) runs this file with a fake clock and no daemon.
 */

#include "cJSON.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HA_CMD_TABLE 32
#define HA_CMD_TIMEOUT_MS 2000
#define HA_CMD_REST_WAITERS 4
#define HA_HOLD_INTERVAL_MS 300
#define HA_CMD_ID_LEN 12 /* 8 to 16 allowed (12.4) */
#define HA_HOLDS_MAX 16  /* held keys tracked at once; the oldest is forgotten past that */
#define HA_CMD_ERROR_MAX 160

/* who sent it (12.4 "origin"): follows the sender, not the route */
enum {
    HA_ORIGIN_API = 0,   /* REST and WebSocket: web UIs, test sequences, other clients */
    HA_ORIGIN_REMOTE,    /* an RF remote's key or screen button (with slot) */
    HA_ORIGIN_BT_REMOTE, /* the Bluetooth remote */
    HA_ORIGIN_ACTIVITY,  /* an activity or power sequence step */
    HA_ORIGIN_REPAIR,    /* Help (4.11) */
    HA_ORIGIN_MQTT,
    HA_ORIGIN_COUNT
};
const char *ha_origin_name(int origin);
/* the origin of a name ("remote", ...); -1 for an unknown one */
int ha_origin_from_name(const char *name);

/* button actions, as HW_BTN_ACTION_* of hw_action.h */
#define HA_ACT_TAP 0
#define HA_ACT_PRESS 1
#define HA_ACT_REPEAT 2
#define HA_ACT_RELEASE 3

typedef struct {
    const char *device;      /* Hub device id */
    const char *device_key;  /* its ha.key */
    const char *command;     /* the command's name */
    const char *command_key; /* its ha.key */
    const char *value;       /* JSON text of the value (a number or a string), NULL: none */
    int origin;              /* HA_ORIGIN_* */
    int slot;                /* the remote's slot, for HA_ORIGIN_REMOTE (0: none) */
    int step;                /* class step: a hold sends again */
    int action;              /* HA_ACT_* */
} ha_cmd_t;

/* A sender waiting for a result. Zero it before ha_cmd_send(); then poll it with
 * ha_waiter_check() or block in ha_cmd_wait(); a waiter given up before its result must be
 * passed to ha_waiter_drop() before its memory goes. */
typedef struct ha_waiter {
    int done;
    int code;                       /* 200, 502, 503, 504 */
    char error[HA_CMD_ERROR_MAX];   /* 502: the integration's error */
    uint64_t deadline_ms;
    char request_id[HA_CMD_ID_LEN + 1];
} ha_waiter_t;

typedef struct {
    /* a text frame to the bridge's connection fd/gen; 0 when taken */
    int (*send)(int fd, unsigned int gen, const char *text);
    /* CLOCK_MONOTONIC in ms (NULL: the real one) */
    uint64_t (*now_ms)(void);
    /* how ha_cmd_wait() sleeps between two looks (NULL: usleep) */
    void (*sleep_ms)(int ms);
    /* random bytes for the requestId (NULL: /dev/urandom, else rand()) */
    void (*random_bytes)(unsigned char *buf, size_t n);
    /* the wall clock for "ts" (NULL: time()) */
    long (*wall_s)(void);
} ha_cmd_hooks_t;

void ha_cmd_set_hooks(const ha_cmd_hooks_t *hooks);
/* tests: no bridge, an empty table, no held keys, no waiting REST requests */
void ha_cmd_reset(void);

/* The bridge's connection (fd < 0: none). A change answers every waiting command 503 and forgets
 * the held keys. Called by ha_bridge.c whenever the bridge's place changes hands. */
void ha_cmd_set_bridge(int fd, unsigned int gen);
int ha_cmd_connected(void);

#define HA_SENT 0        /* sent; a waiter given gets its result */
#define HA_SKIPPED 1     /* nothing to send: a release, a hold of a command that is not a step, a hold tick
                          * too soon or while the previous command waits */
#define HA_NO_BRIDGE (-503)
#define HA_SEND_FAILED (-500)

/* Sends c to the bridge. w (may be NULL: nobody waits) is linked to the entry when sent; it is
 * done at once (503) when the bridge is gone. */
int ha_cmd_send(const ha_cmd_t *c, ha_waiter_t *w);

/* An ha_command_result from WebSocket client fd/gen. 1 when it answered a waiting command, 0 when
 * it was ignored (another connection, an unknown requestId, after its time). */
int ha_cmd_result(const cJSON *msg, int fd, unsigned int gen);

/* 0 while w waits; its code once it has one (504 when its time is over: the entry goes too) */
int ha_waiter_check(ha_waiter_t *w);
/* unlinks w from its entry (the entry keeps waiting for its result, as a send nobody waits for) */
void ha_waiter_drop(ha_waiter_t *w);
/* blocks until w has its code (at most HA_CMD_TIMEOUT_MS after the send) and returns it */
int ha_cmd_wait(ha_waiter_t *w);

/* A REST request about to wait: 1 when it may (fewer than HA_CMD_REST_WAITERS wait), 0 when the
 * limit is reached (answer 503 at once, send nothing). Every 1 is given back with ha_cmd_rest_give. */
int ha_cmd_rest_take(void);
void ha_cmd_rest_give(void);

/* Drops the entries whose time is over (their waiters get 504). Main loop, every pass. */
void ha_cmd_expire(void);

/* ha_command_daemon.c: installs the daemon's hooks and hw_action.c's sender (hub_daemon, at start) */
void ha_command_daemon_init(void);

/* tests: entries waiting, held keys tracked */
int ha_cmd_pending(void);
int ha_cmd_holds(void);
/* log lines written for ignored ha_command_result frames: one per connection (for the tests) */
unsigned int ha_cmd_ignored_lines(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_HA_COMMAND_H */
