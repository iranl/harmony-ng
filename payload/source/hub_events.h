#ifndef HUB_EVENTS_H
#define HUB_EVENTS_H

/*
 * Event bus of hub_daemon.
 *
 * Any thread emits (the orchestrator on the main loop, HTTP workers, the state watcher thread);
 * the main loop dispatches once per iteration, so every sink runs single-threaded, which is what
 * ws_broadcast_text and the MQTT client expect. The bus adds "type", "seq" and "ts" to each
 * payload before the sinks see it and keeps the last payload per type for the snapshot.
 */

#include <stdint.h>
#include <time.h>
#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HUB_EV_ACTIVITY_STATE,
    HUB_EV_ACTIVITY_PROGRESS,
    HUB_EV_CONFIG_CHANGED,
    HUB_EV_BT_STATUS,
    HUB_EV_RF_STATUS,
    HUB_EV_BUTTON,
    HUB_EV_MQTT_STATUS,   /* broker connection state: on connect, on loss, on a settings change */
    HUB_EV_IR_RECEIVED,   /* one learned IR signal while the capture mode is on (spec 3.14) */
    HUB_EV_IR_CAPTURE,    /* the capture mode turned on or off, or its receiver problem changed */
    HUB_EV_UPDATE_STATE,  /* a firmware update started, failed, or the services restart after it */
    HUB_EV_SLEEP_TIMER,   /* the activity sleep timer started, was cancelled, warns or ran out */
    HUB_EV_HA_BRIDGE,     /* the Home Assistant bridge connected or left, a catalog changed something, a forget */
    HUB_EV_DEVICE_STATE,  /* device state entries changed or left the list (docs/API.md 13.5) */
    HUB_EV_DEVICE_COMMAND, /* a command sent to a device, with its origin and result (docs/API.md 14) */
    HUB_EV_IR_LEARNED,    /* a screen remote learned an IR code: it is in the inbox (GET /api/ir-learned) */
    HUB_EV_COUNT
} hub_event_type_t;

typedef struct {
    hub_event_type_t type;
    uint32_t seq;        /* monotonically increasing per daemon run, starts at 1 */
    time_t ts;
    cJSON *payload;      /* object; owned by the bus, valid during dispatch only */
    const cJSON *hub;    /* the emitter's note to the sinks (HUB_EVENT_NOTE), or NULL; same lifetime */
} hub_event_t;

typedef void (*hub_event_sink_fn)(const hub_event_t *ev, void *user);

/* A child of this name in an emitter's payload is for the sinks in this daemon only: it is taken out
 * before the payload becomes the message, so no client ever sees it. */
#define HUB_EVENT_NOTE "_hub"

#define HUB_EVENTS_MAX_SINKS 8
/* the main loop empties it between two steps of an activity, which can take a second */
#define HUB_EVENTS_RING 64

int  hub_events_init(void);
/* Up to HUB_EVENTS_MAX_SINKS sinks, called in subscription order. Returns 0 or -1 when full. */
int  hub_events_subscribe(hub_event_sink_fn fn, void *user);
/* Queues an event; takes ownership of payload (an object, or NULL for an empty object). Any thread.
 * On a full ring the oldest queued event is dropped and counted. */
void hub_events_emit(hub_event_type_t type, cJSON *payload);
/* Pops every queued event and calls the sinks. Main loop only. */
void hub_events_dispatch(void);
/* Events queued and not dispatched yet. Any thread. */
unsigned hub_events_waiting(void);
const char *hub_event_type_name(hub_event_type_t type);         /* "activity_state", ... */
uint32_t hub_events_last_seq(void);
/* Last dispatched payload of a type (with "type", "seq", "ts"), or NULL. Main loop only. */
const cJSON *hub_events_last(hub_event_type_t type);
/* Events dropped so far because the ring was full */
uint32_t hub_events_overflows(void);

#ifdef __cplusplus
}
#endif

#endif /* HUB_EVENTS_H */
