/* The device_command event (docs/API.md section 14), see device_command.h */
#include "device_command.h"
#include "ha_command.h"
#include "hub_events.h"
#include "hw_action.h"
#include "utf8_cut.h"

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct dcmd {
    char device[64];
    char device_name[64];
    char command[64];
    char command_id[64];
    char transport[8];
    char plugin[64];
    int action;
    cJSON *value;
    double by; /* 0: none */
    int origin;
    int slot;
    int step;
    unsigned step_token;
    unsigned held; /* the token of a verified step whose verdict it waits for (s_held), 0 none */
    unsigned seq;  /* dcmd_set_seq() */
    int never_sent; /* dcmd_never_sent(), if it fails */
    char power[8];  /* dcmd_set_does() */
    char input[64];
    int told;       /* command_sent is out, or its transport sees to it */
    char button[64];
    char activity[64];
    char request_id[65];
    long long held_ms; /* -1: no press known */
    const char *result; /* noted, NULL */
    char reason[128];
};

static __thread dcmd_t *t_event;

/* When the last presses came in, for heldMs. A press whose release was lost stays until the entry
 * is the oldest: a press of the same command starts it again. */
#define PRESS_MAX 16
/* a second press this soon is the first one seen twice (the duplicate filter of hw_action.c) */
#define PRESS_TWICE_MS 90
typedef struct {
    char device[64];
    char command[64];
    uint64_t ms; /* 0: free */
} press_t;
static press_t s_press[PRESS_MAX];
static pthread_mutex_t s_press_lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

/* A press is noted; a release returns the time since its press, -1 when there was none */
static long long press_time(const dcmd_t *ev) {
    uint64_t now = mono_ms();
    long long held = -1;
    pthread_mutex_lock(&s_press_lock);
    press_t *found = NULL, *oldest = &s_press[0];
    for (int i = 0; i < PRESS_MAX && !found; i++) {
        press_t *p = &s_press[i];
        if (p->ms && strcmp(p->device, ev->device) == 0 && strcmp(p->command, ev->command) == 0) found = p;
        else if (p->ms < oldest->ms) oldest = p;
    }
    if (ev->action == HW_BTN_ACTION_RELEASE) {
        if (found) {
            held = (long long)(now - found->ms);
            found->ms = 0;
        }
    } else if (!found || now - found->ms >= PRESS_TWICE_MS) {
        press_t *p = found ? found : oldest;
        memcpy(p->device, ev->device, sizeof(p->device));
        memcpy(p->command, ev->command, sizeof(p->command));
        p->ms = now;
    }
    pthread_mutex_unlock(&s_press_lock);
    return held;
}

static dcmd_step_fn s_step_fn;

void dcmd_set_step_listener(dcmd_step_fn fn) {
    __atomic_store_n(&s_step_fn, fn, __ATOMIC_RELEASE);
}

void dcmd_step_done(unsigned token, const char *result, const char *reason) {
    dcmd_step_fn fn = token ? __atomic_load_n(&s_step_fn, __ATOMIC_ACQUIRE) : NULL;
    if (fn) fn(token, result, reason);
}

/* The machine is told once: with the result, or when the event is freed without one */
static void step_result(dcmd_t *ev, const char *result, const char *reason) {
    unsigned token = ev->step_token;
    ev->step_token = 0;
    dcmd_step_done(token, result, reason);
}

unsigned dcmd_take_step(void) {
    unsigned token = t_event ? t_event->step_token : 0;
    if (token) t_event->step_token = 0;
    return token;
}

void dcmd_give_step(unsigned token) {
    if (t_event) t_event->step_token = token;
}

/* The events of verified steps between their command and dcmd_step_verdict(). The machine waits for
 * three steps at most (one per track and tail); the rest of the room is for steps it no longer waits
 * for, whose transport has not answered yet. */
#define HELD_MAX 16
static struct {
    unsigned token;     /* 0: free */
    dcmd_t *ev;         /* the transport is done, the verdict is awaited; NULL: the other way round, or neither */
    const char *result; /* ev: the transport's; else the verdict's, NULL: the transport's result counts */
    int judged;         /* the verdict is known, the transport is not done */
    char reason[128];
} s_held[HELD_MAX];
static pthread_mutex_t s_held_lock = PTHREAD_MUTEX_INITIALIZER;

static int held_find(unsigned token) {
    for (int i = 0; i < HELD_MAX; i++)
        if (s_held[i].token == token) return i;
    return -1;
}

static void held_begin(dcmd_t *ev, unsigned token) {
    pthread_mutex_lock(&s_held_lock);
    int i = held_find(0);
    if (i >= 0) { /* else no room: the event says what the transport says */
        memset(&s_held[i], 0, sizeof(s_held[i]));
        s_held[i].token = token;
        ev->held = token;
    }
    pthread_mutex_unlock(&s_held_lock);
}

static void held_end(dcmd_t *ev) {
    if (!ev->held) return;
    pthread_mutex_lock(&s_held_lock);
    int i = held_find(ev->held);
    if (i >= 0) s_held[i].token = 0;
    pthread_mutex_unlock(&s_held_lock);
    ev->held = 0;
}

/* The transport is done with ev: 1 when it is kept until the verdict. A verdict that is known already
 * takes the place of *result. */
static int held_keep(dcmd_t *ev, const char **result, char *reason, size_t len) {
    if (!ev->held) return 0;
    int keep = 0;
    pthread_mutex_lock(&s_held_lock);
    int i = held_find(ev->held);
    if (i >= 0 && !s_held[i].judged && strcmp(*result, DCMD_FAILED) != 0 && strcmp(*result, DCMD_SKIPPED) != 0) {
        s_held[i].ev = ev;
        s_held[i].result = *result;
        utf8_copy(s_held[i].reason, sizeof(s_held[i].reason), reason);
        keep = 1;
    } else if (i >= 0) {
        if (s_held[i].judged && s_held[i].result) {
            *result = s_held[i].result;
            utf8_copy(reason, len, s_held[i].reason);
        }
        s_held[i].token = 0;
        ev->held = 0;
    }
    pthread_mutex_unlock(&s_held_lock);
    return keep;
}

static dcmd_undone_fn s_undone_fn;

void dcmd_set_undone_listener(dcmd_undone_fn fn) {
    __atomic_store_n(&s_undone_fn, fn, __ATOMIC_RELEASE);
}

void dcmd_set_seq(unsigned seq) {
    if (t_event) t_event->seq = seq;
}

void dcmd_never_sent(dcmd_t *ev) {
    if (ev) ev->never_sent = 1;
}

static void event_free(dcmd_t *ev) {
    if (!ev) return;
    held_end(ev);
    step_result(ev, NULL, NULL);
    cJSON_Delete(ev->value);
    free(ev);
}

void dcmd_begin(const char *device, const char *device_name, const char *command, const char *command_id, int action) {
    dcmd_drop();
    if (action == HW_BTN_ACTION_REPEAT) return;
    dcmd_t *ev = (dcmd_t *)calloc(1, sizeof(*ev));
    if (!ev) return;
    utf8_copy(ev->device, sizeof(ev->device), device);
    utf8_copy(ev->device_name, sizeof(ev->device_name), device_name);
    utf8_copy(ev->command, sizeof(ev->command), command);
    utf8_copy(ev->command_id, sizeof(ev->command_id), command_id);
    ev->action = action;
    ev->held_ms = action == HW_BTN_ACTION_TAP ? -1 : press_time(ev);
    ev->origin = HA_ORIGIN_API;
    ha_send_ctx_t *ctx = g_ha_ctx;
    if (ctx) {
        if (ctx->step_token && action != HW_BTN_ACTION_RELEASE) {
            ev->step_token = ctx->step_token;
            ctx->step_begun = 1;
            if (ctx->hold_event) held_begin(ev, ctx->step_token);
        }
        ev->origin = ctx->origin;
        ev->slot = ctx->slot;
        ev->step = ctx->step;
        utf8_copy(ev->button, sizeof(ev->button), ctx->button);
        utf8_copy(ev->activity, sizeof(ev->activity), ctx->activity);
        utf8_copy(ev->request_id, sizeof(ev->request_id), ctx->request_id);
    }
    t_event = ev;
}

void dcmd_set_transport(const char *transport, const char *plugin) {
    if (!t_event) return;
    utf8_copy(t_event->transport, sizeof(t_event->transport), transport);
    utf8_copy(t_event->plugin, sizeof(t_event->plugin), plugin);
}

static void set_value(cJSON *value) {
    if (!t_event) {
        cJSON_Delete(value);
        return;
    }
    cJSON_Delete(t_event->value);
    t_event->value = value;
}

void dcmd_set_number(double value) {
    set_value(cJSON_CreateNumber(value));
}

void dcmd_set_text(const char *value) {
    set_value(cJSON_CreateString(value));
}

void dcmd_set_by(double by) {
    if (t_event) t_event->by = by;
}

void dcmd_set_does(const char *power, const char *input) {
    if (!t_event) return;
    utf8_copy(t_event->power, sizeof(t_event->power), power);
    utf8_copy(t_event->input, sizeof(t_event->input), input);
}

static void note(dcmd_t *ev, const char *result, const char *reason) {
    ev->result = result;
    utf8_copy(ev->reason, sizeof(ev->reason), reason);
}

void dcmd_note(const char *result, const char *reason) {
    if (t_event) note(t_event, result, reason);
}

const char *dcmd_noted(void) {
    return t_event ? t_event->result : NULL;
}

const char *dcmd_transport(void) {
    return t_event ? t_event->transport : NULL;
}

void dcmd_end(const char *result, const char *reason) {
    dcmd_t *ev = dcmd_take();
    dcmd_never_sent(ev); /* if it failed: its send refused it */
    if (ev && ev->result) dcmd_done(ev, ev->result, ev->reason);
    else dcmd_done(ev, result, reason);
}

void dcmd_drop(void) {
    event_free(dcmd_take());
}

dcmd_t *dcmd_take(void) {
    dcmd_t *ev = t_event;
    t_event = NULL;
    return ev;
}

void dcmd_give(dcmd_t *ev) {
    if (!ev) return;
    dcmd_drop();
    t_event = ev;
}

int dcmd_is_release(const dcmd_t *ev) {
    return ev && ev->action == HW_BTN_ACTION_RELEASE;
}

static void add_text(cJSON *o, const char *key, const char *text) {
    if (text && text[0]) cJSON_AddStringToObject(o, key, text);
}

static const char *action_name(const dcmd_t *ev) {
    return ev->action == HW_BTN_ACTION_RELEASE ? "release" : ev->action == HW_BTN_ACTION_PRESS ? "press" : "tap";
}

static dcmd_sent_fn s_sent_fn;
static int (*s_sent_wanted)(void);

void dcmd_set_sent_listener(dcmd_sent_fn fn, int (*wanted)(void)) {
    __atomic_store_n(&s_sent_wanted, wanted, __ATOMIC_RELEASE);
    __atomic_store_n(&s_sent_fn, fn, __ATOMIC_RELEASE);
}

cJSON *dcmd_sent_begin(dcmd_t *ev) {
    int (*wanted)(void) = __atomic_load_n(&s_sent_wanted, __ATOMIC_ACQUIRE);
    if (!ev || ev->told) return NULL;
    ev->told = 1;
    cJSON *o = wanted && wanted() ? cJSON_CreateObject() : NULL;
    if (!o) return NULL;
    cJSON_AddStringToObject(o, "device", ev->device);
    cJSON_AddStringToObject(o, "command", ev->command);
    add_text(o, "commandId", ev->command_id);
    add_text(o, "transport", ev->transport);
    add_text(o, "plugin", ev->plugin);
    cJSON_AddStringToObject(o, "action", action_name(ev));
    if (ev->value) cJSON_AddItemToObject(o, "value", cJSON_Duplicate(ev->value, 1));
    if (ev->by != 0) cJSON_AddNumberToObject(o, "by", ev->by);
    cJSON_AddStringToObject(o, "origin", ha_origin_name(ev->origin));
    if (ev->action != HW_BTN_ACTION_RELEASE) {
        add_text(o, "power", ev->power);
        add_text(o, "input", ev->input);
    }
    return o;
}

void dcmd_sent_tell(cJSON *data, int out) {
    dcmd_sent_fn fn = data && out ? __atomic_load_n(&s_sent_fn, __ATOMIC_ACQUIRE) : NULL;
    if (fn) fn(data);
    else cJSON_Delete(data);
}

/* 1 when an event that ends like this is a command that left the Hub */
static int went_out(const char *result, const char *reason) {
    return strcmp(result, DCMD_FAILED) != 0 && strcmp(result, DCMD_SKIPPED) != 0 &&
           strcmp(reason, DCMD_NOTHING_ON_RELEASE) != 0 && strcmp(reason, DCMD_DRY_RUN) != 0;
}

/* The event goes on the bus and is freed */
static void event_emit(dcmd_t *ev, const char *result, const char *why) {
    cJSON *o = cJSON_CreateObject();
    if (o) {
        cJSON_AddStringToObject(o, "device", ev->device);
        cJSON_AddStringToObject(o, "deviceName", ev->device_name);
        cJSON_AddStringToObject(o, "command", ev->command);
        add_text(o, "commandId", ev->command_id);
        add_text(o, "transport", ev->transport);
        add_text(o, "plugin", ev->plugin);
        cJSON_AddStringToObject(o, "action", action_name(ev));
        if (ev->value) {
            cJSON_AddItemToObject(o, "value", ev->value);
            ev->value = NULL;
        }
        if (ev->by != 0) cJSON_AddNumberToObject(o, "by", ev->by);
        cJSON_AddStringToObject(o, "origin", ha_origin_name(ev->origin));
        if (ev->slot > 0) cJSON_AddNumberToObject(o, "slot", ev->slot);
        add_text(o, "button", ev->button);
        add_text(o, "activity", ev->activity);
        if (ev->step > 0) cJSON_AddNumberToObject(o, "step", ev->step);
        add_text(o, "requestId", ev->request_id);
        cJSON_AddStringToObject(o, "result", result);
        add_text(o, "reason", why);
        if (ev->held_ms >= 0) cJSON_AddNumberToObject(o, "heldMs", (double)ev->held_ms);
        hub_events_emit(HUB_EV_DEVICE_COMMAND, o);
    }
    event_free(ev);
}

void dcmd_done(dcmd_t *ev, const char *result, const char *reason) {
    if (!ev) return;
    char why[sizeof(ev->reason)];
    utf8_copy(why, sizeof(why), reason);
    dcmd_undone_fn undone = __atomic_load_n(&s_undone_fn, __ATOMIC_ACQUIRE);
    if (undone && ev->seq &&
        (strcmp(result, DCMD_SKIPPED) == 0 || (ev->never_sent && strcmp(result, DCMD_FAILED) == 0)))
        undone(ev->seq);
    unsigned token = ev->step_token;
    ev->step_token = 0;
    char said[sizeof(why)]; /* the transport's word, for the machine */
    memcpy(said, why, sizeof(said));
    const char *word = result;
    /* before a verified step's event is kept for its verdict: this one says that the command is out */
    if (went_out(result, why)) dcmd_sent_tell(dcmd_sent_begin(ev), 1);
    if (!held_keep(ev, &result, why, sizeof(why))) event_emit(ev, result, why);
    dcmd_step_done(token, word, said);
}

void dcmd_step_verdict(unsigned token, const char *result, const char *reason) {
    dcmd_t *ev = NULL;
    char why[sizeof(s_held[0].reason)] = "";
    if (!token) return;
    pthread_mutex_lock(&s_held_lock);
    int i = held_find(token);
    if (i >= 0 && s_held[i].ev) {
        ev = s_held[i].ev;
        if (!result) {
            result = s_held[i].result;
            memcpy(why, s_held[i].reason, sizeof(why));
        } else {
            utf8_copy(why, sizeof(why), reason);
        }
        s_held[i].token = 0;
        s_held[i].ev = NULL;
        ev->held = 0;
    } else if (i >= 0) {
        s_held[i].judged = 1;
        s_held[i].result = result;
        utf8_copy(s_held[i].reason, sizeof(s_held[i].reason), reason);
    }
    pthread_mutex_unlock(&s_held_lock);
    if (ev) event_emit(ev, result, why);
}
