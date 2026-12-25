/* The list of single fixes on a remote's Help screen, and the fix the user picks (rf_fix.h).
 *
 * The daemon is asked on a short-lived thread, one request at a time, so the RF loop never waits
 * for HTTP. A request that comes meanwhile waits, one of each remote, and they are served in turn; a
 * later one of the same remote takes the waiting one's place (the user went on). */
#define _GNU_SOURCE
#include "rf_fix.h"
#include "http_api_activities.h" /* HELP_FIX_ERR_OTHER_ACTIVITY */
#include "rf_spi.h"
#include "utf8_cut.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FIX_RESP_MAX   (48 * 1024)  /* the list of 96 devices (MAX_IR_DEVICES) and 48 If steps, with the longest names: 35 KB */
#define FIX_POWER_MS   20000        /* longest wait for a power fix's commands and warm-up */
#define FIX_REPEAT_MS  30000        /* a fix asked for again with its number is not sent again */

typedef struct {
    uint8_t slot, op, nr;
    char activity[13];
    char device[9];
} fix_job_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static bool s_running;
static fix_job_t s_job;
/* the request each remote's slot waits with; index 0 is not used */
static struct { bool waits; fix_job_t job; } s_next[MAX_PAIRED_REMOTES + 1];
/* each remote's last fix (slot 0: none), and its result (0: still at work) */
static struct {
    fix_job_t job;
    uint8_t result;
    uint64_t ms;
} s_last[MAX_PAIRED_REMOTES + 1];

/* The characters an id in a request may have (the Hub's own ids are numbers) */
static bool id_ok(const char *id) {
    for (; *id; id++) {
        if (!isalnum((unsigned char)*id) && *id != '-' && *id != '_') return false;
    }
    return true;
}

/* An id of a frame, n bytes there; out has room for them and the end */
static void copy_id(char *out, const uint8_t *src, size_t n) {
    memcpy(out, src, n);
    out[n] = '\0';
}

static bool same_request(const fix_job_t *a, const fix_job_t *b) {
    return a->slot == b->slot && a->op == b->op && a->nr == b->nr && strcmp(a->activity, b->activity) == 0 &&
           strcmp(a->device, b->device) == 0;
}

/* A fix begins: a repeat of its request must not send it again. s_lock held. */
static void note_fix(const fix_job_t *job) {
    if (job->op == RF_FIX_LIST) return;
    s_last[job->slot].job = *job;
    s_last[job->slot].result = 0;
}

/* acked: from the worker. The RF receive thread cannot wait for an ACK that only it receives. */
static int send_status(uint8_t slot, const uint8_t p[25], bool acked) {
    rf_frame_t f;
    rf_build_frame(&f, slot, RF_MSG_FIX_STATUS, ++g_tx_seq, acked ? RF_FLAG_ACK_REQ : 0, p, 25);
    if (!acked) return rf_send_frame(&f) < 0 ? -1 : 0;
    for (int attempt = 0; attempt < 3; attempt++) {
        if (rf_send_frame_acked(&f, 300) == 0) return 0;
    }
    printf("[-] Fixes: no ACK for status 0x%02X from slot %d\n", p[0], slot);
    return -1;
}

static int send_code(const fix_job_t *job, uint8_t code, bool acked) {
    uint8_t p[25] = { code, job->nr };
    return send_status(job->slot, p, acked);
}

/* The slot whose waiting request is next, after the slot served last; 0: none. s_lock held. */
static int next_slot(void) {
    for (int i = 0; i < MAX_PAIRED_REMOTES; i++) {
        int slot = (s_job.slot + i) % MAX_PAIRED_REMOTES + 1;
        if (s_next[slot].waits) return slot;
    }
    return 0;
}

static bool another_waits(void) {
    pthread_mutex_lock(&s_lock);
    bool waits = next_slot() != 0;
    pthread_mutex_unlock(&s_lock);
    return waits;
}

static bool newer_waits(uint8_t slot) {
    pthread_mutex_lock(&s_lock);
    bool waits = s_next[slot].waits;
    pthread_mutex_unlock(&s_lock);
    return waits;
}

static const char *json_text(const cJSON *o, const char *key) {
    const char *t = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, key));
    return t ? t : "";
}

static uint8_t needed_flag(const cJSON *fix) {
    const cJSON *n = cJSON_GetObjectItemCaseSensitive(fix, "needed");
    return cJSON_IsTrue(n) ? RF_FIXF_NEEDED : cJSON_IsFalse(n) ? RF_FIXF_NOT_NEEDED : 0;
}

int rf_fix_entries(const cJSON *help, rf_fix_entry_t *out, int max) {
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(help, "devices"), *d;
    if (!cJSON_IsArray(devs)) return -1;
    int n = 0;
    cJSON_ArrayForEach(d, devs) {
        const char *id = json_text(d, "id");
        const cJSON *power = cJSON_GetObjectItemCaseSensitive(d, "power");
        const cJSON *input = cJSON_GetObjectItemCaseSensitive(d, "input");
        const char *kind = json_text(power, "kind");
        /* a device whose id a request cannot carry, or would be refused with */
        if (!id[0] || strlen(id) >= sizeof(out->device) || !id_ok(id)) continue;
        if (n < max && (strcmp(kind, "discrete") == 0 || strcmp(kind, "toggle") == 0)) {
            rf_fix_entry_t *e = &out[n++];
            memset(e, 0, sizeof(*e));
            e->flags = needed_flag(power);
            snprintf(e->device, sizeof(e->device), "%s", id);
            utf8_copy(e->text, sizeof(e->text), json_text(d, "name"));
        }
        if (n < max && cJSON_IsObject(input)) {
            rf_fix_entry_t *e = &out[n++];
            memset(e, 0, sizeof(*e));
            e->flags = (uint8_t)(RF_FIXF_INPUT | needed_flag(input));
            snprintf(e->device, sizeof(e->device), "%s", id);
            utf8_copy(e->text, sizeof(e->text), json_text(input, "expected"));
            if (!(e->flags & RF_FIXF_NOT_NEEDED)) utf8_copy(e->on_input, sizeof(e->on_input), json_text(input, "observed"));
        }
    }
    return n;
}

/* A daemon request with a JSON answer; *status is the HTTP status. The caller deletes the answer. */
static cJSON *ask_daemon(const char *method, const char *path, const char *body, int timeout_ms, int *status) {
    char *resp = malloc(FIX_RESP_MAX);
    *status = -1;
    if (!resp) return NULL;
    *status = http_request_local(DAEMON_PORT, method, path, body, resp, FIX_RESP_MAX, timeout_ms);
    cJSON *j = cJSON_Parse(resp);
    free(resp);
    return j;
}

/* The remote's list or fix is about the activity it shows: not when the Hub has left that one.
 * sending (may be NULL): the Hub's commands still go out. */
static bool runs_activity(const char *activity, bool *sending) {
    int st;
    cJSON *j = ask_daemon("GET", "/api/activity", NULL, 1000, &st);
    bool runs = st == 200 && activity[0] && strcmp(json_text(j, "activity"), activity) == 0;
    if (sending) {
        *sending = st != 200 || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "busy")) ||
                   cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "sending"));
    }
    cJSON_Delete(j);
    return runs;
}

static void send_list(const fix_job_t *job) {
    int st = 0, n = -1;
    rf_fix_entry_t *e = calloc(RF_FIX_MAX, sizeof(*e));
    if (e && runs_activity(job->activity, NULL)) {
        cJSON *help = ask_daemon("GET", "/api/activity/help", NULL, 3000, &st);
        if (st == 200) n = rf_fix_entries(help, e, RF_FIX_MAX);
        cJSON_Delete(help);
    }
    printf("[*] Fixes of activity %s for slot %d: HTTP %d, %d\n", job->activity, job->slot, st, n);
    if (n < 0) send_code(job, RF_FIXST_FAILED, true);
    if (n == 0) send_code(job, RF_FIXST_ENTRY, true); /* count 0 */
    for (int i = 0; i < n && !newer_waits(job->slot); i++) { /* the remote asks for something else now */
        /* first, so an entry that is here is complete */
        uint8_t q[25] = { RF_FIXST_INPUT, job->nr, (uint8_t)i };
        memcpy(&q[3], e[i].on_input, strlen(e[i].on_input));
        if (e[i].on_input[0] && send_status(job->slot, q, true) != 0) break;
        uint8_t p[25] = { RF_FIXST_ENTRY, job->nr, (uint8_t)i, (uint8_t)n, e[i].flags };
        memcpy(&p[5], e[i].device, strlen(e[i].device));
        memcpy(&p[13], e[i].text, strlen(e[i].text));
        if (send_status(job->slot, p, true) != 0) break;
    }
    free(e);
}

/* A power fix is a job of the daemon: its result is due when its commands have gone out, or when
 * another request waits (a remote gives up on its list after 6 s) */
static void wait_sent(const char *activity) {
    bool sending = true;
    for (int waited = 0; waited < FIX_POWER_MS && !another_waits(); waited += 250) {
        usleep(250000);
        runs_activity(activity, &sending);
        if (!sending) return;
    }
}

static uint8_t send_fix(const fix_job_t *job) {
    if (!job->device[0] || !runs_activity(job->activity, NULL)) return RF_FIXST_FAILED;
    char body[96];
    int st;
    /* the activity: the Hub may leave it between the question above and this */
    snprintf(body, sizeof(body), "{\"device\":\"%s\",\"fix\":\"%s\",\"activity\":\"%s\"}", job->device,
             job->op == RF_FIX_INPUT ? "input" : "power", job->activity);
    cJSON *j = ask_daemon("POST", "/api/activity/help/fix", body, 8000, &st);
    char state[24];
    snprintf(state, sizeof(state), "%s", json_text(j, "state"));
    bool left = strcmp(json_text(j, "error"), HELP_FIX_ERR_OTHER_ACTIVITY) == 0;
    cJSON_Delete(j);
    printf("[*] Fix %s from slot %d: HTTP %d %s\n", body, job->slot, st, state);
    if (st < 0) return RF_FIXST_NO_ANSWER;
    if (st == 409 && !left) return RF_FIXST_BUSY;
    if (st != 200 || strcmp(state, "nothing_to_send") == 0) return RF_FIXST_FAILED;
    if (job->op == RF_FIX_POWER) wait_sent(job->activity);
    return RF_FIXST_SENT;
}

static void *fix_worker(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&s_lock);
        fix_job_t job = s_job;
        pthread_mutex_unlock(&s_lock);
        if (job.op == RF_FIX_LIST) {
            send_list(&job);
        } else {
            uint8_t result = send_fix(&job);
            pthread_mutex_lock(&s_lock);
            s_last[job.slot].result = result;
            s_last[job.slot].ms = get_monotonic_ms();
            pthread_mutex_unlock(&s_lock);
            send_code(&job, result, true);
        }
        pthread_mutex_lock(&s_lock);
        int slot = next_slot();
        s_running = slot != 0;
        if (slot) {
            s_next[slot].waits = false;
            s_job = s_next[slot].job;
            note_fix(&s_job);
        }
        pthread_mutex_unlock(&s_lock);
        if (!slot) return NULL;
    }
}

void rf_fix_request(const rf_frame_t *f) {
    fix_job_t job = { .slot = f->dev_slot & 0x0F, .op = f->payload[0], .nr = f->payload[21] };
    if (job.slot < 1 || job.slot > MAX_PAIRED_REMOTES) return; /* of no remote of ours: no other one gets the answer */
    copy_id(job.activity, &f->payload[1], sizeof(job.activity) - 1);
    copy_id(job.device, &f->payload[13], sizeof(job.device) - 1);
    if (job.op > RF_FIX_INPUT) return; /* of a newer remote: as from a Hub that knows no fixes */
    send_code(&job, RF_FIXST_HEARD, false);
    if (!id_ok(job.activity) || !id_ok(job.device)) {
        send_code(&job, RF_FIXST_FAILED, false);
        return;
    }

    uint8_t again = 0;
    bool started = true;
    pthread_mutex_lock(&s_lock);
    if (job.op != RF_FIX_LIST && same_request(&job, &s_last[job.slot].job) &&
        (!s_last[job.slot].result || get_monotonic_ms() - s_last[job.slot].ms < FIX_REPEAT_MS)) {
        again = s_last[job.slot].result; /* its result was lost; none yet: it comes */
    } else if (s_running) {
        if (!same_request(&job, &s_job)) {
            s_next[job.slot].job = job;
            s_next[job.slot].waits = true;
        }
    } else {
        s_job = job;
        note_fix(&job);
        pthread_t th;
        started = s_running = rf_create_thread(&th, 64 * 1024, fix_worker, NULL) == 0;
        if (started) pthread_detach(th);
        else memset(&s_last[job.slot], 0, sizeof(s_last[job.slot]));
    }
    pthread_mutex_unlock(&s_lock);
    if (again) send_code(&job, again, false);
    if (!started) send_code(&job, RF_FIXST_FAILED, false);
}
