#define _GNU_SOURCE
#include "bt_script.h"
#include "bt_common.h"
#include "hw_action.h"
#include "bt_ack.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#ifndef BT_SCRIPT_SEND /* the unit test takes the lines instead of the pipe */
/* to the key pipe of the run's hub_btstack instance (r->inst, bt_route.h) */
#define BT_SCRIPT_SEND(target, line) hub_bt_pipe_send_to(r->inst, target, line)
#endif

#define GAP_MS       35 /* between two steps, as the web UIs' default */
#define TEXT_CHAR_MS 30 /* hub_btstack types a character every 25 ms, its work on top */
/* The longest a step waits for its answer: hub_btstack gives up a key kept for a disconnected host
 * after 12.5 s (BT_REQ_WAKE_MAX_MS, hub_btstack/bt_reply.h) */
#ifndef STEP_ACK_MS /* the unit test sets a shorter one */
#define STEP_ACK_MS  13500
#endif
/* A key refused because hub_btstack keeps another one for the same disconnected host goes out again
 * this long after the host connected: behind the kept key (WAKE_KEY_SETTLE_MS, 1500), and an
 * Android TV box drops a key sent at once (hub_btstack/bt_wake_key.h) */
#define LINK_SETTLE_MS 1750
#define KEY_NAME_MAX 64 /* as the bt_key action (docs/API.md 10.7) */

typedef struct {
    int used;
    int cancel;
    char device_id[64];
    char bdaddr[32];
    char inst[BT_ADAPTER_ID_MAX + 1]; /* the hub_btstack of the host's adapter ("" default) */
    char *script;
} run_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static run_t s_runs[BT_SCRIPT_MAX_ACTIVE];

typedef enum { STEP_END, STEP_BAD, STEP_TEXT, STEP_KEY, STEP_WAIT } step_op_t;
typedef struct {
    step_op_t op;
    int ms;
    const char *at; /* its line in the script */
    char arg[HUB_BT_TEXT_MAX + 1];
} step_t;

/* Reads the next step and moves *pos behind it */
static step_op_t next_step(const char **pos, step_t *st) {
    while (**pos) {
        const char *b = *pos;
        size_t len = strcspn(b, "\r\n");
        *pos = b + len + strspn(b + len, "\r\n");
        while (len && (*b == ' ' || *b == '\t')) { b++; len--; }
        while (len && (b[len - 1] == ' ' || b[len - 1] == '\t')) len--;
        if (!len || *b == '#') continue;

        st->at = b;
        size_t word = 0;
        while (word < len && b[word] != ' ' && b[word] != '\t') word++;
        size_t at = word;
        while (at < len && (b[at] == ' ' || b[at] == '\t')) at++;
        size_t alen = len - at;
        if (!alen || alen > HUB_BT_TEXT_MAX) return st->op = STEP_BAD;
        memcpy(st->arg, b + at, alen);
        st->arg[alen] = '\0';

        if (word == 3 && strncasecmp(b, "KEY", 3) == 0)
            return st->op = alen <= KEY_NAME_MAX && hub_bt_pipe_value_ok(st->arg) ? STEP_KEY : STEP_BAD;
        if (word == 4 && strncasecmp(b, "TEXT", 4) == 0) return st->op = STEP_TEXT;
        if (word != 4 || strncasecmp(b, "WAIT", 4) != 0 || strspn(st->arg, "0123456789") != alen) return st->op = STEP_BAD;
        const char *digits = st->arg + strspn(st->arg, "0"); /* the web UIs take leading zeros too */
        if (strlen(digits) > 5) return st->op = STEP_BAD;
        st->ms = atoi(digits);
        return st->op = st->ms <= BT_SCRIPT_WAIT_MAX_MS ? STEP_WAIT : STEP_BAD;
    }
    return st->op = STEP_END;
}

static int line_of(const char *script, const char *at) {
    int n = 1;
    for (const char *c = script; c < at; c++) n += *c == '\n';
    return n;
}

int bt_script_check(const char *script) {
    const char *pos = script;
    step_t st = { .at = script };
    int steps = 0;
    while (next_step(&pos, &st) > STEP_BAD) steps++;
    if (st.op == STEP_BAD) return line_of(script, st.at);
    return steps ? 0 : line_of(script, pos);
}

int bt_script_check_save(const char *script, char *err, size_t err_len) {
    if (strlen(script) > BT_SCRIPT_MAX_LEN) {
        snprintf(err, err_len, "the Bluetooth script is longer than %d bytes", BT_SCRIPT_MAX_LEN);
        return -1;
    }
    int bad = bt_script_check(script);
    if (!bad) return 0;
    snprintf(err, err_len, "Bluetooth script line %d is not TEXT words, KEY name or WAIT 0 to %d", bad, BT_SCRIPT_WAIT_MAX_MS);
    return -1;
}

static int cancelled(run_t *r) {
    pthread_mutex_lock(&s_lock);
    int c = r->cancel;
    pthread_mutex_unlock(&s_lock);
    return c;
}

static void pause_ms(run_t *r, int ms, int until_cancel) {
    while (ms > 0 && !(until_cancel && cancelled(r))) {
        int slice = ms < 50 ? ms : 50;
        usleep((useconds_t)slice * 1000);
        ms -= slice;
    }
}

/* Sends one step and waits until hub_btstack says it went out; NULL then, else why not (no_link: the
 * host is not connected). Without request ids (an older hub_btstack) a line the pipe took counts as
 * sent. until_cancel: a cancel ends the wait. waited_ms: the time it took. */
static const char *send_once(run_t *r, const char *line, int until_cancel, int *waited_ms, int *no_link) {
    *waited_ms = 0;
    *no_link = 0;
    if (g_dry_run) {
        printf("[DRY-RUN] BT script step simulated (%s): %s", r->bdaddr, line);
        return NULL;
    }
    bt_ack_track_begin();
    bt_ack_begin_to(r->inst, "script", 0); /* logged by run_thread */
    uint32_t id = bt_ack_track_end();
    char target[64];
    if (id) snprintf(target, sizeof(target), "%s req=%u", r->bdaddr, (unsigned)id);
    else snprintf(target, sizeof(target), "%s", r->bdaddr);
    if (!BT_SCRIPT_SEND(target, line)) {
        if (id) bt_ack_cancel(id);
        return "hub_btstack did not take the step";
    }
    if (!id) return NULL;
    bt_ack_result_t res;
    bt_ack_state_t st = BT_ACK_PENDING;
    for (; *waited_ms < STEP_ACK_MS && st == BT_ACK_PENDING && !(until_cancel && cancelled(r)); *waited_ms += 100)
        st = bt_ack_wait(id, 100, &res);
    bt_ack_release(id);
    if (st == BT_ACK_ACKED) return NULL;
    *no_link = st == BT_ACK_NACKED && strcmp(res.reason, "no_link") == 0;
    return st == BT_ACK_NACKED ? bt_ack_reason_text(res.reason) : "no answer from hub_btstack";
}

/* Sends one step. A key waits for a disconnected host: hub_btstack keeps it until the host connects,
 * but only one a host. With another key kept it refuses this one at once; it is then sent again, once,
 * when the host has connected. */
static const char *send_line(run_t *r, const char *line, int is_key) {
    int waited, no_link;
    const char *why = send_once(r, line, is_key, &waited, &no_link);
    if (!no_link || !is_key) return why;
    while (!bt_ack_host_linked(r->bdaddr)) {
        if (waited >= STEP_ACK_MS || cancelled(r)) return why;
        pause_ms(r, 100, 1);
        waited += 100;
    }
    pause_ms(r, LINK_SETTLE_MS, 1);
    return cancelled(r) ? why : send_once(r, line, 1, &waited, &no_link);
}

static void *run_thread(void *arg) {
    run_t *r = (run_t *)arg;
    const char *pos = r->script;
    step_t st;
    while (!cancelled(r) && next_step(&pos, &st) > STEP_BAD) {
        if (st.op == STEP_WAIT) {
            pause_ms(r, st.ms, 1);
        } else {
            char line[HUB_BT_TEXT_MAX + 8];
            snprintf(line, sizeof(line), "%s %s\n", st.op == STEP_TEXT ? "TEXT" : "KEY", st.arg);
            const char *why = send_line(r, line, st.op == STEP_KEY);
            if (why) {
                if (!cancelled(r))
                    printf("[!] Bluetooth script of device %s stopped at line %d: %s\n", r->device_id, line_of(r->script, st.at), why);
                break;
            }
            /* to the last character, also when cancelled: the host stays taken until then, so the
             * keys of a next script do not land in the middle of this text */
            if (st.op == STEP_TEXT) pause_ms(r, (int)strlen(st.arg) * TEXT_CHAR_MS, 0);
        }
        pause_ms(r, GAP_MS, 1);
    }
    pthread_mutex_lock(&s_lock);
    free(r->script);
    memset(r, 0, sizeof(*r));
    pthread_mutex_unlock(&s_lock);
    return NULL;
}

int bt_script_start(const char *device_id, const char *bdaddr, const char *script) {
    return bt_script_start_to(device_id, NULL, bdaddr, script);
}

int bt_script_start_to(const char *device_id, const char *inst, const char *bdaddr, const char *script) {
    if (!device_id || !bdaddr || !bdaddr[0] || !script) return -1;
    /* the whole script is checked before its first step goes out */
    int bad = bt_script_check(script);
    if (bad) {
        printf("[!] Bluetooth script of device %s not run: line %d is not TEXT words, KEY name or WAIT 0 to %d\n",
               device_id, bad, BT_SCRIPT_WAIT_MAX_MS);
        return HW_ERR_BT_SCRIPT_BAD;
    }

    char *copy = strdup(script);
    if (!copy) return -1;
    run_t *r = NULL;
    int busy = 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < BT_SCRIPT_MAX_ACTIVE; i++) {
        if (!s_runs[i].used) { if (!r) r = &s_runs[i]; }
        else if (strcasecmp(s_runs[i].bdaddr, bdaddr) == 0) busy = 1;
    }
    if (busy || !r) {
        pthread_mutex_unlock(&s_lock);
        free(copy);
        printf("[!] Bluetooth script of device %s not run: %s\n", device_id,
               busy ? "another script still runs on its host" : "too many scripts run");
        return HW_ERR_BT_SCRIPT_BUSY;
    }
    r->used = 1;
    r->cancel = 0;
    r->script = copy;
    snprintf(r->device_id, sizeof(r->device_id), "%s", device_id);
    snprintf(r->bdaddr, sizeof(r->bdaddr), "%s", bdaddr);
    snprintf(r->inst, sizeof(r->inst), "%s", inst && bt_adapter_id_valid(inst) ? inst : "");

    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    int rc = pthread_create(&t, &attr, run_thread, r);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(r->script);
        memset(r, 0, sizeof(*r));
    }
    pthread_mutex_unlock(&s_lock);
    return rc == 0 ? 0 : -1;
}

void bt_script_cancel(const char *device_id) {
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < BT_SCRIPT_MAX_ACTIVE; i++) {
        if (s_runs[i].used && (!device_id || strcmp(s_runs[i].device_id, device_id) == 0)) s_runs[i].cancel = 1;
    }
    pthread_mutex_unlock(&s_lock);
}

int bt_script_active_count(void) {
    int n = 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < BT_SCRIPT_MAX_ACTIVE; i++) n += s_runs[i].used;
    pthread_mutex_unlock(&s_lock);
    return n;
}
