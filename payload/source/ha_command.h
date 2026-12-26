#ifndef HARMONY_HA_COMMAND_H
#define HARMONY_HA_COMMAND_H

/*
 * Commands of Home Assistant devices (docs/API.md 12.4): the ha_command message to the bridge,
 * the table of requestIds waiting for their ha_command_result, the held keys, and what each
 * sender gets.
 *
 * hw_action.c decides that a command goes to Home Assistant (a HomeAssistant device, or an "ha"
 * command of a Combined device), checks the gates of 12.1 and the value, and hands the command
 * here with ha_command_send(). Nothing here blocks: the frame is queued on the bridge's
 * WebSocket (ws_server.c never waits on a socket), and the result is waited for by the caller
 * only where 12.4 says so: a REST worker in ha_command_wait() (outside every lock), a WebSocket
 * or MQTT command by a callback the main loop runs. Results, the 2 s limit and a bridge that left
 * are handled on the main loop (ha_command_result, ha_command_tick).
 *
 * Everything outside (the bridge's connection, the clock, random bytes) is reached through hooks,
 * so tests/test_ha_command.c runs this file alone; ha_command_daemon.c installs the real ones.
 */

#include "cJSON.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 12.4: each requestId waits 2 s for its result, in a table of 32 entries */
#define HA_CMD_TABLE_MAX 32
#define HA_CMD_TIMEOUT_MS 2000
/* Results are read by the main loop only, which can be busy for seconds (an activity step's
 * device gap, a test sequence, an MQTT job). An answer that waits unread in the bridge's socket
 * still counts as in time: the 2 s end only once the main loop saw the socket empty after them,
 * and at the latest this much later (12.4: the 2 s can stretch by the time the main loop was
 * busy) */
#define HA_CMD_LATE_CAP_MS 2000
/* at most 4 REST requests wait for a result at once; a fifth is answered 503 at once */
#define HA_CMD_REST_WAITERS 4
/* a held step command is sent again at most every 300 ms */
/* a held step key's ticks: the senders beat every 300 ms, so a beat that comes a little early
 * (radio, key channel, main loop) must still send; 250 ms keeps the "at most every 300 ms" of
 * 12.4 within the jitter of the beat */
#define HA_CMD_STEP_MS 250
/* held keys tracked at once (two remotes, a timed hold, a web remote): the oldest is dropped */
#define HA_CMD_HELD_MAX 8
/* requestId: 16 hex characters (12.4: 8 to 16, unique on the connection) */
#define HA_CMD_ID_LEN 16

/* Where a command came from (12.4 "origin"); follows the sender, not the route */
enum {
    HA_ORIGIN_API = 0,      /* REST and WebSocket: the web UIs, test sequences, other clients */
    HA_ORIGIN_REMOTE,       /* an RF remote's key or screen button (with its slot) */
    HA_ORIGIN_BT_REMOTE,    /* the Bluetooth remote */
    HA_ORIGIN_ACTIVITY,     /* an activity step */
    HA_ORIGIN_REPAIR,       /* Help (4.11) */
    HA_ORIGIN_MQTT,         /* the MQTT command channel and topics */
    HA_ORIGIN_LEGACY        /* port 8088 (never sent: 403, 12.1) */
};
/* Inline: the device_command event names it without ha_command.c */
static inline const char *ha_origin_name(int origin) {
    switch (origin) {
    case HA_ORIGIN_REMOTE: return "remote";
    case HA_ORIGIN_BT_REMOTE: return "bt_remote";
    case HA_ORIGIN_ACTIVITY: return "activity";
    case HA_ORIGIN_REPAIR: return "repair";
    case HA_ORIGIN_MQTT: return "mqtt";
    case HA_ORIGIN_LEGACY: return "legacy";
    default: return "api";
    }
}
/* "remote", "bt_remote" from a Hub process on loopback (hub_rf's and hub_btstack's POST
 * /api/ir-send); anything else is HA_ORIGIN_API */
int ha_origin_from_name(const char *name);

/* How the caller of a send learns its result */
enum {
    HA_WAIT_NONE = 0,       /* handed to the bridge and answered at once */
    HA_WAIT_REST,           /* a REST worker waits (ha_command_wait) */
    HA_WAIT_CALLBACK        /* a WebSocket or MQTT reply: done() on the main loop */
};

/* code: 200 (ok), 502 (the integration's error), 503 (the bridge left), 504 (no answer) */
typedef void (*ha_done_fn)(void *arg, int code, const char *error);

/*
 * The context of the thread that sends a device command, set around the call to the senders of
 * hw_action.c (as g_live_remote_key is). A thread without one sends as HA_ORIGIN_API and answers
 * at once. Home Assistant commands read it, and the device_command event (device_command.h) takes
 * origin, slot and the four fields after it.
 */
typedef struct ha_send_ctx {
    int origin;              /* shown to Home Assistant (12.4 "origin") */
    /* The way the request came in, for the refusals of 12.1: HA_ORIGIN_MQTT (the broker),
     * HA_ORIGIN_LEGACY (port 8088), else HA_ORIGIN_API. Kept apart from origin: Help's answer
     * goes out with origin repair but keeps the route (and mqtt_login) of whoever asked. */
    int route;
    int slot;                /* HA_ORIGIN_REMOTE: the remote's slot (1..), else 0 */
    const char *button;      /* HA_ORIGIN_REMOTE, _BT_REMOTE: the key's name */
    const char *activity;    /* HA_ORIGIN_ACTIVITY, _REPAIR: the activity's id */
    int step;                /* the same: the number of the step's activity_progress frame, 0 none */
    const char *request_id;  /* HA_ORIGIN_API, _MQTT: the request's text "id" */
    const cJSON *value;      /* the caller's "value" as it was given (a slider number, a select option) */
    const cJSON *by;         /* the caller's "by": a slider is changed by this much, instead of value */
    int value_not_int;       /* the caller's "value" is not an integer: only a Home Assistant command takes it */
    int mqtt_login;          /* route HA_ORIGIN_MQTT: the Hub logs in to the broker with a user name and a password */
    int seq_step;            /* a step of an activity's sequence or of a device-power job: no pulse of a
                              * remote, so the 90 ms duplicate filter leaves it alone (hw_action.c) */
    unsigned step_token;     /* not 0: a sequence step's command, whose result the activity machine is
                              * told when it is known (dcmd_set_step_listener(), device_command.h) */
    int want_reply;          /* the step waits for the acknowledgement: its event waits for a plugin's reply
                              * (without it the event does not, and only the machine is told of a refusal) */
    int hold_event;          /* a verified step: its event waits for dcmd_step_verdict() (device_command.h) */
    /* what a sequence step's command does to its device when its class does not say so (SR_CMD_*,
     * state_rule.h), 0: its class does. Which way a power toggle goes, and does_input, the input
     * SR_CMD_INPUT ends on (sr_input_key()), 0 on the way there, come before the class. macro_seq: the
     * cmd_seq of the first command of its macro that has one, 0 none */
    int does;
    unsigned does_input;
    unsigned macro_seq;
    unsigned cmd_seq;        /* out: the command's number for device_state_command_failed(), 0 none */
    int wait;                /* HA_WAIT_*: applies to a tap only (12.4) */
    ha_done_fn done;         /* HA_WAIT_CALLBACK */
    void *done_arg;
    int step_begun;          /* out: the step's command has an event, so the listener gets its result */
    /* out: an ha_command went out and its result is waited for (waiter for HA_WAIT_REST) */
    int waiting;
    int waiter;
} ha_send_ctx_t;

/* defined in hw_action.c, the senders' file (the unit tests that link it alone see it too) */
extern __thread ha_send_ctx_t *g_ha_ctx;

static inline void ha_ctx_init(ha_send_ctx_t *c, int origin) {
    c->origin = origin;
    c->route = (origin == HA_ORIGIN_MQTT || origin == HA_ORIGIN_LEGACY) ? origin : HA_ORIGIN_API;
    c->slot = 0;
    c->button = NULL;
    c->activity = NULL;
    c->step = 0;
    c->request_id = NULL;
    c->value = NULL;
    c->by = NULL;
    c->value_not_int = 0;
    c->mqtt_login = 0;
    c->seq_step = 0;
    c->step_token = 0;
    c->want_reply = 0;
    c->hold_event = 0;
    c->does = 0;
    c->does_input = 0;
    c->macro_seq = 0;
    c->cmd_seq = 0;
    c->step_begun = 0;
    c->wait = HA_WAIT_NONE;
    c->done = NULL;
    c->done_arg = NULL;
    c->waiting = 0;
    c->waiter = -1;
}

/* A context for a send the caller chose on another route (Help's answer): origin as given, the
 * route and the broker login of the thread's current context (none: the API) */
static inline void ha_ctx_init_inner(ha_send_ctx_t *c, int origin);

/* Sets the calling thread's context; returns the one it replaces (give it back afterwards) */
static inline ha_send_ctx_t *ha_ctx_push(ha_send_ctx_t *c) {
    ha_send_ctx_t *prev = g_ha_ctx;
    g_ha_ctx = c;
    return prev;
}
static inline void ha_ctx_pop(ha_send_ctx_t *prev) {
    g_ha_ctx = prev;
}

static inline void ha_ctx_init_inner(ha_send_ctx_t *c, int origin) {
    ha_ctx_init(c, origin);
    if (g_ha_ctx) {
        c->route = g_ha_ctx->route;
        c->mqtt_login = g_ha_ctx->mqtt_login;
    }
}

/* The class id c is (design section 6), NULL when it is none */
static inline const char *ha_command_class_id(const char *c) {
    static const char *const ids[] = {"power_on", "power_off", "power_toggle", "input", "wake",
                                      "toggle", "step", "action", NULL};
    for (int i = 0; c && ids[i]; i++)
        if (strcmp(c, ids[i]) == 0) return ids[i];
    return NULL;
}

/* A command class of design section 6 (3.5, 12.2 "class"): the explicit class when it is one of
 * the ids, else the class its name has (PowerOn power_on, PowerToggle and Power power_toggle,
 * Input<Name> input, Mute PlayPause Record toggle, the step names step, anything else action).
 * Writes the id into out. Inline: the senders and the inventory use it without this file. */
static inline void ha_command_class(const char *explicit_class, const char *name, char *out, size_t len) {
    static const char *const steps[] = {"VolumeUp", "VolumeDown", "ChannelUp", "ChannelDown",
                                        "DirectionUp", "DirectionDown", "DirectionLeft",
                                        "DirectionRight", "FastForward", "Rewind", NULL};
    static const char *const toggles[] = {"Mute", "PlayPause", "Record", NULL};
    if (!out || len == 0) return;
    const char *c = ha_command_class_id(explicit_class);
    if (!c && name) {
        if (strcasecmp(name, "PowerOn") == 0) c = "power_on";
        else if (strcasecmp(name, "PowerOff") == 0) c = "power_off";
        else if (strcasecmp(name, "PowerToggle") == 0 || strcasecmp(name, "Power") == 0) c = "power_toggle";
        else if (strncasecmp(name, "Input", 5) == 0 && name[5]) c = "input";
        for (int i = 0; toggles[i] && !c; i++)
            if (strcasecmp(name, toggles[i]) == 0) c = "toggle";
        for (int i = 0; steps[i] && !c; i++)
            if (strcasecmp(name, steps[i]) == 0) c = "step";
    }
    snprintf(out, len, "%s", c ? c : "action");
}

/* One Home Assistant command, resolved by hw_action.c (12.3: a Combined device's "ha" command is
 * sent as the HomeAssistant device's command it points at) */
typedef struct {
    char device[32];         /* the HomeAssistant device's id */
    char device_key[72];     /* its ha.key */
    char device_name[64];    /* for the log */
    char command[64];        /* the command's name */
    char command_key[72];    /* its ha.key */
    char kind[8];            /* button, switch, slider, select */
    char cls[16];            /* ha_command_class() */
    int has_value;           /* slider: num; select: str */
    double num;
    char str[32];
    int has_by;              /* a slider changed by "by", in its own unit, instead of set to num */
    double by;
    int by_repeats;          /* a held key goes on with it (not a slider with a unit: a thermostat's target) */
} ha_cmd_t;

typedef struct {
    /* the bridge's connection now: 1 and fd/gen while there is one */
    int (*bridge)(int *fd, unsigned int *gen);
    /* a text frame on fd of generation gen: 0 when it was queued */
    int (*send)(int fd, unsigned int gen, const char *text);
    /* closes a connection that cannot take a frame */
    void (*close)(int fd, unsigned int gen);
    /* CLOCK_MONOTONIC in ms, and the wall clock in seconds (the frame's ts) */
    uint64_t (*now_ms)(void);
    long (*wall)(void);
    /* random bytes for the requestId (NULL: a fallback mix of the clock) */
    void (*random)(uint8_t *buf, size_t n);
    /* bytes waiting unread on fd (the bridge's socket): > 0 while results may still be in it.
     * NULL (tests without a main loop): the 2 s end at the clock, as a REST waiter sees it */
    int (*pending)(int fd);
    /* 1: simulate (the Hub's dry run): log, send nothing, answer at once */
    int (*simulate)(void);
} ha_command_hooks_t;

void ha_command_set_hooks(const ha_command_hooks_t *hooks);
/* Tests: everything back to the start */
void ha_command_reset(void);
/* Tests (TEST_HARNESS): the 2 s limit in ms */
void ha_command_set_timeout_ms(uint32_t ms);

/* 1 while a bridge is connected (a send would go out) */
int ha_command_bridge_connected(void);

/*
 * Hands a command to the bridge for action (HW_BTN_ACTION_*), with the context of the calling
 * thread (origin, slot, wait). A tap and a press send one ha_command; a hold sends another only
 * for a "step" command or a press with by_repeats, at most every 300 ms and only once the previous
 * one of that held key has its result (or its 2 s are over); a release sends nothing. Returns 0
 * (handed over, or nothing to send), HA_CMD_NO_BRIDGE (no bridge: nothing sent),
 * HA_CMD_TOO_MANY_WAITING (a fifth REST waiter: nothing sent). Sets g_ha_ctx->waiting when the caller waits for the result.
 */
#define HA_CMD_NO_BRIDGE (-1)
#define HA_CMD_TOO_MANY_WAITING (-2)
int ha_command_send(const ha_cmd_t *cmd, int action);

/* A REST worker waits for the result of its send (ctx->waiter): 200, 502 (error in err), 503,
 * 504. At most the rest of the 2 s. Call without any lock held. */
int ha_command_wait(int waiter, char *err, size_t errlen);

/* The action ha_command_result from WebSocket client fd/gen (main loop). Never answered. */
void ha_command_result(const cJSON *req, int fd, unsigned int gen);
/* Main loop, every pass: the 2 s limit, the callbacks of finished commands, a bridge that left */
void ha_command_tick(void);
/* The bridge's connection changed (it left, another took the place, a forget): the commands
 * waiting for the old one are answered 503 at once. Any thread, no lock of ha_bridge.c held. */
void ha_command_bridge_changed(void);

/* Tests: entries waiting, REST waiters in use */
int ha_command_waiting(void);
int ha_command_rest_waiters(void);

/* ha_command_daemon.c: the daemon's hooks, and the listener on the bridge (hub_daemon) */
void ha_command_daemon_init(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_HA_COMMAND_H */
