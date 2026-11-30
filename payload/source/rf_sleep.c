/* The Sleep Timer screen of a remote over RF (issue #338). The remote asks for the timer's state
 * when it opens the screen, and sends the minutes the user picks (0 cancels); hub_rf passes each
 * request to the daemon (GET or POST /api/sleep-timer) on a short-lived thread, so the RF loop
 * never waits for HTTP, and answers with RF_MSG_SLEEP_STATUS. */
#define _GNU_SOURCE
#include "rf_sleep.h"
#include "rf_spi.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    uint8_t slot;
    uint16_t minutes;
} sleep_job_t;

static uint8_t frame_slot(const rf_frame_t *f) {
    uint8_t slot = f->dev_slot & 0x0F;
    return (slot < 1 || slot > MAX_PAIRED_REMOTES) ? 1 : slot;
}

uint8_t rf_sleep_status_from_http(int http_status, const char *body, uint16_t *minutes_left) {
    if (minutes_left) *minutes_left = 0;
    if (http_status == 409) return RF_SLEEP_NO_ACTIVITY;
    if (http_status != 200 || !body) return RF_SLEEP_FAILED;
    cJSON *j = cJSON_Parse(body);
    if (!j) return RF_SLEEP_FAILED;
    uint8_t code = RF_SLEEP_OFF;
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "active"))) {
        code = RF_SLEEP_ON;
        const cJSON *jr = cJSON_GetObjectItemCaseSensitive(j, "remainingS");
        double s = cJSON_IsNumber(jr) ? jr->valuedouble : 0;
        /* whole minutes, rounded up: the last seconds show as 1 min */
        long m = s > 0 ? (long)ceil(s / 60.0) : 1;
        if (m < 1) m = 1;
        if (m > 0xFFFE) m = 0xFFFE;
        if (minutes_left) *minutes_left = (uint16_t)m;
    }
    cJSON_Delete(j);
    return code;
}

static int send_status(uint8_t slot, uint8_t code, uint16_t minutes_left) {
    uint8_t p[25] = {0};
    p[0] = code;
    p[1] = (uint8_t)(minutes_left & 0xFF);
    p[2] = (uint8_t)(minutes_left >> 8);
    rf_frame_t f;
    rf_build_frame(&f, slot, RF_MSG_SLEEP_STATUS, ++g_tx_seq, RF_FLAG_ACK_REQ, p, 3);
    for (int attempt = 0; attempt < 3; attempt++) {
        if (rf_send_frame_acked(&f, 300) == 0) return 0;
    }
    printf("[-] Sleep timer: no ACK for status 0x%02X from slot %d\n", code, slot);
    return -1;
}

static void *sleep_worker(void *arg) {
    sleep_job_t job = *(sleep_job_t *)arg;
    free(arg);
    char resp[512] = {0};
    int st;
    if (job.minutes == RF_SLEEP_QUERY) {
        st = http_request_local(DAEMON_PORT, "GET", "/api/sleep-timer", NULL, resp, sizeof(resp), 2000);
    } else {
        char body[32];
        snprintf(body, sizeof(body), "{\"minutes\":%u}", (unsigned)job.minutes);
        st = http_request_local(DAEMON_PORT, "POST", "/api/sleep-timer", body, resp, sizeof(resp), 2000);
    }
    uint16_t left = 0;
    uint8_t code = rf_sleep_status_from_http(st, resp, &left);
    printf("[*] Sleep timer from slot %d: %s -> HTTP %d, status 0x%02X, %u min left\n", job.slot,
           job.minutes == RF_SLEEP_QUERY ? "state" : "set", st, code, (unsigned)left);
    send_status(job.slot, code, left);
    return NULL;
}

void rf_sleep_request(const rf_frame_t *f) {
    uint8_t slot = frame_slot(f);
    uint16_t minutes = (uint16_t)(f->payload[0] | (f->payload[1] << 8));
    if (minutes != RF_SLEEP_QUERY && minutes > 240) {
        printf("[-] Sleep timer from slot %d: %u minutes is out of range\n", slot, (unsigned)minutes);
        send_status(slot, RF_SLEEP_FAILED, 0);
        return;
    }
    sleep_job_t *job = malloc(sizeof(*job));
    if (!job) {
        send_status(slot, RF_SLEEP_FAILED, 0);
        return;
    }
    job->slot = slot;
    job->minutes = minutes;
    pthread_t th;
    if (rf_create_thread(&th, 64 * 1024, sleep_worker, job) == 0) {
        pthread_detach(th);
    } else {
        free(job);
        send_status(slot, RF_SLEEP_FAILED, 0);
    }
}

/* ── The remotes' status bar icon: the state sent to every remote that shows it ──
 * The daemon writes RF_SLEEP_STATE_FILE while a timer runs and removes it when none does.
 * rf_sleep_poll() reads it from the activity sync loop; a change goes to each slot whose remote
 * reports RF_CAP_SLEEP_TIMER, unasked. A remote that does not acknowledge (asleep) gets it again
 * the next time it is heard (rf_sleep_remote_heard). */

typedef struct {
    int active;
    long long ends;          /* Unix seconds */
    char act[32];
} sleep_file_state_t;

static pthread_mutex_t s_notify_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *s_state_path = RF_SLEEP_STATE_FILE;
static sleep_file_state_t s_cur;                             /* the file as last read */
static sleep_file_state_t s_sent[MAX_PAIRED_REMOTES + 1];    /* what each slot acknowledged */
static int s_kick[MAX_PAIRED_REMOTES + 1];                   /* send when it differs */
static int s_inflight[MAX_PAIRED_REMOTES + 1];
static int s_polled;

void rf_sleep_set_state_file(const char *path) {
    pthread_mutex_lock(&s_notify_lock);
    s_state_path = path ? path : RF_SLEEP_STATE_FILE;
    memset(&s_cur, 0, sizeof(s_cur));
    memset(s_sent, 0, sizeof(s_sent));
    memset(s_kick, 0, sizeof(s_kick));
    s_polled = 0;
    pthread_mutex_unlock(&s_notify_lock);
}

uint8_t rf_sleep_status_from_state(const char *line, long long now, uint16_t *minutes_left) {
    if (minutes_left) *minutes_left = 0;
    long long ends = 0;
    char act[32];
    if (!line || sscanf(line, "%lld %31s", &ends, act) != 2) return RF_SLEEP_OFF;
    long long left = ends - now;
    long long m = left > 0 ? (left + 59) / 60 : 1;  /* the last seconds show as 1 min */
    if (m < 1) m = 1;
    if (m > 0xFFFE) m = 0xFFFE;
    if (minutes_left) *minutes_left = (uint16_t)m;
    return RF_SLEEP_ON;
}

static void read_state(sleep_file_state_t *st, char *line, size_t len) {
    memset(st, 0, sizeof(*st));
    line[0] = '\0';
    FILE *f = fopen(s_state_path, "r");
    if (!f) return;
    if (!fgets(line, (int)len, f)) line[0] = '\0';
    fclose(f);
    if (sscanf(line, "%lld %31s", &st->ends, st->act) == 2) st->active = 1;
    else line[0] = '\0';
}

/* The same timer: a rewrite of the file may move the end by a second */
static int same_state(const sleep_file_state_t *a, const sleep_file_state_t *b) {
    if (a->active != b->active) return 0;
    if (!a->active) return 1;
    long long d = a->ends - b->ends;
    return strcmp(a->act, b->act) == 0 && d >= -5 && d <= 5;
}

static int slot_shows_icon(int slot) {
    return g_paired_remotes[slot - 1].active && (g_remote_versions[slot - 1].caps & RF_CAP_SLEEP_TIMER);
}

typedef struct {
    uint8_t slot;
    sleep_file_state_t st;
} notify_job_t;

static void *notify_worker(void *arg) {
    notify_job_t job = *(notify_job_t *)arg;
    free(arg);
    char line[64];
    snprintf(line, sizeof(line), "%lld %s", job.st.ends, job.st.act);
    uint16_t left = 0;
    uint8_t code = job.st.active ? rf_sleep_status_from_state(line, (long long)time(NULL), &left) : RF_SLEEP_OFF;
    int rc = send_status(job.slot, code, left);
    printf("[*] Sleep timer state to slot %d: %s, %u min left%s\n", job.slot, code == RF_SLEEP_ON ? "on" : "off",
           (unsigned)left, rc == 0 ? "" : " (not acknowledged, again when the remote is heard)");
    pthread_mutex_lock(&s_notify_lock);
    if (rc == 0) s_sent[job.slot] = job.st;
    s_inflight[job.slot] = 0;
    pthread_mutex_unlock(&s_notify_lock);
    return NULL;
}

/* Starts the sends the kicked slots need; s_notify_lock held */
static void dispatch_locked(void) {
    for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
        if (!s_kick[slot] || s_inflight[slot]) continue;
        s_kick[slot] = 0;
        if (!slot_shows_icon(slot) || same_state(&s_sent[slot], &s_cur)) continue;
        notify_job_t *job = malloc(sizeof(*job));
        if (!job) continue;
        job->slot = (uint8_t)slot;
        job->st = s_cur;
        pthread_t th;
        if (rf_create_thread(&th, 64 * 1024, notify_worker, job) == 0) {
            s_inflight[slot] = 1;
            pthread_detach(th);
        } else {
            free(job);
        }
    }
}

void rf_sleep_poll(void) {
    sleep_file_state_t st;
    char line[64];
    pthread_mutex_lock(&s_notify_lock);
    read_state(&st, line, sizeof(line));
    if (!s_polled || !same_state(&st, &s_cur)) {
        /* at the start the remotes are taken to show no timer: only a running one is sent */
        s_polled = 1;
        s_cur = st;
        for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) s_kick[slot] = 1;
    }
    dispatch_locked();
    pthread_mutex_unlock(&s_notify_lock);
}

void rf_sleep_remote_heard(uint8_t slot, int restarted) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_notify_lock);
    if (restarted) memset(&s_sent[slot], 0, sizeof(s_sent[slot])); /* a remote that started shows none */
    s_kick[slot] = 1;
    dispatch_locked();
    pthread_mutex_unlock(&s_notify_lock);
}
