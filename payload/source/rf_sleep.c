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

static void send_status(uint8_t slot, uint8_t code, uint16_t minutes_left) {
    uint8_t p[25] = {0};
    p[0] = code;
    p[1] = (uint8_t)(minutes_left & 0xFF);
    p[2] = (uint8_t)(minutes_left >> 8);
    rf_frame_t f;
    rf_build_frame(&f, slot, RF_MSG_SLEEP_STATUS, ++g_tx_seq, RF_FLAG_ACK_REQ, p, 3);
    for (int attempt = 0; attempt < 3; attempt++) {
        if (rf_send_frame_acked(&f, 300) == 0) return;
    }
    printf("[-] Sleep timer: no ACK for status 0x%02X from slot %d\n", code, slot);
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
