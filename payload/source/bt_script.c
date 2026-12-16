#define _GNU_SOURCE
#include "bt_script.h"
#include "bt_common.h"
#include "hw_action.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#ifndef BT_SCRIPT_SEND /* the unit test takes the lines instead of the pipe */
#define BT_SCRIPT_SEND(target, line) hub_bt_pipe_send(target, line)
#endif

#define GAP_MS       35 /* between two steps, as the web UIs' default */
#define TEXT_CHAR_MS 30 /* hub_btstack types a character every 25 ms, its work on top */
#define KEY_NAME_MAX 64 /* as the bt_key action (docs/API.md 10.7) */

typedef struct {
    int used;
    int cancel;
    char device_id[64];
    char bdaddr[32];
    char *script;
} run_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static run_t s_runs[BT_SCRIPT_MAX_ACTIVE];

typedef enum { STEP_END, STEP_BAD, STEP_TEXT, STEP_KEY, STEP_WAIT } step_op_t;
typedef struct {
    step_op_t op;
    int ms;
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
        if (word != 4 || strncasecmp(b, "WAIT", 4) != 0 || alen > 5 || strspn(st->arg, "0123456789") != alen) return st->op = STEP_BAD;
        st->ms = atoi(st->arg);
        return st->op = st->ms <= BT_SCRIPT_WAIT_MAX_MS ? STEP_WAIT : STEP_BAD;
    }
    return st->op = STEP_END;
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

static int send_line(const run_t *r, const char *line) {
    if (g_dry_run) {
        printf("[DRY-RUN] BT script step simulated (%s): %s", r->bdaddr, line);
        return 1;
    }
    return BT_SCRIPT_SEND(r->bdaddr, line);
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
            if (!send_line(r, line)) {
                printf("[!] Bluetooth script of device %s stopped: hub_btstack did not take a step\n", r->device_id);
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
    if (!device_id || !bdaddr || !bdaddr[0] || !script) return -1;
    /* the whole script is checked before its first step goes out */
    const char *pos = script;
    step_t st;
    int steps = 0;
    while (next_step(&pos, &st) > STEP_BAD) steps++;
    if (st.op == STEP_BAD || !steps) {
        printf("[!] Bluetooth script of device %s not run: step %d is not TEXT words, KEY name or WAIT 0 to %d\n",
               device_id, steps + 1, BT_SCRIPT_WAIT_MAX_MS);
        return -2;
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
        return HW_ERR_QUEUE_FULL;
    }
    r->used = 1;
    r->cancel = 0;
    r->script = copy;
    snprintf(r->device_id, sizeof(r->device_id), "%s", device_id);
    snprintf(r->bdaddr, sizeof(r->bdaddr), "%s", bdaddr);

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
