#ifndef DEVICE_COMMAND_H
#define DEVICE_COMMAND_H

/*
 * The device_command event (docs/API.md section 14): one event on the bus for every command the
 * Hub sends to a device, with where it came from and what came of it.
 *
 * hw_action.c begins the event of a send, every sender goes through it, and ends it when the send
 * returns. The origin fields come from the sending thread's context (ha_send_ctx_t). A transport
 * that learns the result later (net_action.c, ha_command.c, a Bluetooth key's reply) takes the
 * event with it and ends it there. Nothing here waits: the event goes to the bus' ring.
 */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct dcmd dcmd_t;

/* 14.3 "result" */
#define DCMD_SENT "sent"
#define DCMD_ACKED "acked"
#define DCMD_VERIFIED "verified"
#define DCMD_SKIPPED "skipped"
#define DCMD_FAILED "failed"

#define DCMD_NOTHING_ON_RELEASE "nothing to send on release"

/* The event of the calling thread's send. The functions below do nothing while there is none: a
 * hold (14.4), a send that gives no event (14.5), an event taken by its transport. */
void dcmd_begin(const char *device, const char *device_name, const char *command, const char *command_id, int action);
void dcmd_set_transport(const char *transport, const char *plugin);
void dcmd_set_number(double value);
void dcmd_set_text(const char *value);
void dcmd_set_by(double by); /* a slider changed by this much (12.4), instead of a value */
/* The result when it says more than the return code of the send */
void dcmd_note(const char *result, const char *reason);
const char *dcmd_noted(void);     /* the noted result, NULL */
const char *dcmd_transport(void); /* "" while it is not known, NULL without an event */
/* Ends it: the noted result, else this one */
void dcmd_end(const char *result, const char *reason);
void dcmd_drop(void);

/* The transport keeps the event until it knows the result (NULL without one)... */
dcmd_t *dcmd_take(void);
/* ...or gives it back, for a send that failed after all */
void dcmd_give(dcmd_t *ev);
int dcmd_is_release(const dcmd_t *ev);
/* Emits and frees it, on any thread (NULL: nothing) */
void dcmd_done(dcmd_t *ev, const char *result, const char *reason);

/* The activity machine's: fn(token, result, reason) with the event's result when a command sent
 * with a step_token (ha_send_ctx_t) ends, result NULL when its event is dropped (no result will
 * come). Not for a release. fn runs on any thread, also with a transport's lock held: it must
 * neither wait nor call back here. */
typedef void (*dcmd_step_fn)(unsigned token, const char *result, const char *reason);
void dcmd_set_step_listener(dcmd_step_fn fn);

/* For a transport whose event does not wait for the result that comes later (a plugin's reply): the
 * event of the calling thread's send says nothing to the machine any more, dcmd_step_done() does,
 * once, on any thread. Returns the token, 0 without one; dcmd_give_step() puts it back. */
unsigned dcmd_take_step(void);
void dcmd_give_step(unsigned token);
void dcmd_step_done(unsigned token, const char *result, const char *reason);

/* A verified step's event (ha_send_ctx_t hold_event) goes out when both its transport and the machine
 * are done with it: the machine says here what came of the step (result NULL: what the transport
 * says). Once for each token whose event had begun; a command that failed or was skipped has given
 * its event already, then this does nothing. */
void dcmd_step_verdict(unsigned token, const char *result, const char *reason);

/* The device state rule (state_rule.h) counts the command of the calling thread's event as seq: fn(seq) runs
 * when the event ends and the command surely never left the Hub: skipped, refused by its send
 * (dcmd_end()), or its transport says so (dcmd_never_sent()). Any other failure can come after the device
 * has done it (one that switches off closes the connection without an answer). On any thread, also with
 * a transport's lock held. */
void dcmd_never_sent(dcmd_t *ev); /* before the dcmd_done() that says it failed; NULL: nothing */
void dcmd_set_seq(unsigned seq);
typedef void (*dcmd_undone_fn)(unsigned seq);
void dcmd_set_undone_listener(dcmd_undone_fn fn);

#ifdef __cplusplus
}
#endif

#endif /* DEVICE_COMMAND_H */
