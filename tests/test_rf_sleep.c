/*
 * hub_rf's side of the remote's Sleep Timer screen (payload/source/rf_sleep.c, issue #338):
 * an RF_MSG_SLEEP_REQUEST becomes GET or POST /api/sleep-timer on the daemon, and the answer an
 * RF_MSG_SLEEP_STATUS frame to the remote's slot: the state, the minutes left rounded up, no
 * activity (409), a failure, and minutes out of range refused without asking the daemon.
 * The daemon and the radio are stubs.
 *
 * Build: gcc -Wall -O2 -Ipayload/source tests/test_rf_sleep.c payload/source/rf_sleep.c \
 *            payload/source/cJSON.c -lpthread -lm
 */
#include "rf_sleep.h"
#include "rf_spi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

uint8_t g_tx_seq;

static int failures;
#define CHECK(cond, ...) do { if (cond) { printf("  [PASS] "); } else { printf("  [FAIL] "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

/* ── Daemon stub: the request it got, the answer it gives ── */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_method[8], s_endpoint[64], s_body[64];
static int s_status = 200;
static const char *s_resp = "{}";

int http_request_local(int port, const char *method, const char *endpoint, const char *json_body,
                       char *resp, size_t resp_len, int timeout_ms) {
    (void)port; (void)timeout_ms;
    pthread_mutex_lock(&s_lock);
    snprintf(s_method, sizeof(s_method), "%s", method);
    snprintf(s_endpoint, sizeof(s_endpoint), "%s", endpoint);
    snprintf(s_body, sizeof(s_body), "%s", json_body ? json_body : "");
    if (resp && resp_len) snprintf(resp, resp_len, "%s", s_resp);
    int st = s_status;
    pthread_mutex_unlock(&s_lock);
    return st;
}

/* ── Radio stub: the frames sent ── */
static rf_frame_t s_sent;
static int s_nsent;

int rf_send_frame(rf_frame_t *frame) { (void)frame; return 0; }
int rf_send_frame_acked(rf_frame_t *frame, int timeout_ms) {
    (void)timeout_ms;
    pthread_mutex_lock(&s_lock);
    s_sent = *frame;
    s_nsent++;
    pthread_mutex_unlock(&s_lock);
    return 0;
}

static void reset(int status, const char *resp) {
    pthread_mutex_lock(&s_lock);
    s_status = status;
    s_resp = resp;
    s_method[0] = s_endpoint[0] = s_body[0] = '\0';
    s_nsent = 0;
    memset(&s_sent, 0, sizeof(s_sent));
    pthread_mutex_unlock(&s_lock);
}

/* The request a remote in slot 2 sends; waits for the status the worker thread sends back */
static int request(uint16_t minutes) {
    rf_frame_t f;
    memset(&f, 0, sizeof(f));
    f.dev_slot = 2;
    f.msg_type = RF_MSG_SLEEP_REQUEST;
    f.payload[0] = (uint8_t)(minutes & 0xFF);
    f.payload[1] = (uint8_t)(minutes >> 8);
    memcpy(&f.payload[2], "1", 1);
    rf_sleep_request(&f);
    for (int i = 0; i < 200; i++) {
        pthread_mutex_lock(&s_lock);
        int n = s_nsent;
        pthread_mutex_unlock(&s_lock);
        if (n) return n;
        usleep(5000);
    }
    return 0;
}

static int left(void) { return s_sent.payload[1] | (s_sent.payload[2] << 8); }

int main(void) {
    printf("hub_rf Sleep Timer requests\n");
    uint16_t m;

    CHECK(rf_sleep_status_from_http(200, "{\"active\":false}", &m) == RF_SLEEP_OFF && m == 0, "no timer: OFF, 0 min");
    CHECK(rf_sleep_status_from_http(200, "{\"active\":true,\"remainingS\":1680}", &m) == RF_SLEEP_ON && m == 28, "1680 s left: 28 min");
    CHECK(rf_sleep_status_from_http(200, "{\"active\":true,\"remainingS\":61}", &m) == RF_SLEEP_ON && m == 2, "61 s left: rounded up to 2 min");
    CHECK(rf_sleep_status_from_http(200, "{\"active\":true,\"remainingS\":0}", &m) == RF_SLEEP_ON && m == 1, "the last instant still shows 1 min");
    CHECK(rf_sleep_status_from_http(409, "{\"error\":\"no activity running\"}", &m) == RF_SLEEP_NO_ACTIVITY, "409: no activity");
    CHECK(rf_sleep_status_from_http(-1, NULL, &m) == RF_SLEEP_FAILED, "no answer: failed");
    CHECK(rf_sleep_status_from_http(200, "not json", &m) == RF_SLEEP_FAILED, "a broken answer: failed");

    /* Both messages pass the frame check, or the radio drops them before any handler sees them */
    uint8_t raw[32] = {0};
    raw[0] = 0x12; raw[2] = 0x40;
    raw[3] = RF_MSG_SLEEP_REQUEST;
    CHECK(rf_is_valid_frame(raw, 30), "RF_MSG_SLEEP_REQUEST passes the frame check");
    raw[3] = RF_MSG_SLEEP_STATUS;
    CHECK(rf_is_valid_frame(raw, 30), "RF_MSG_SLEEP_STATUS passes the frame check");
    raw[3] = RF_MSG_SLEEP_STATUS + 1;
    CHECK(!rf_is_valid_frame(raw, 30), "the next message type does not");

    reset(200, "{\"active\":false,\"activity\":null}");
    CHECK(request(RF_SLEEP_QUERY) == 1, "a state request is answered once");
    CHECK(strcmp(s_method, "GET") == 0 && strcmp(s_endpoint, "/api/sleep-timer") == 0, "it is GET /api/sleep-timer (%s %s)", s_method, s_endpoint);
    CHECK(s_sent.msg_type == RF_MSG_SLEEP_STATUS && s_sent.payload[0] == RF_SLEEP_OFF, "the status says no timer");
    CHECK((s_sent.dev_slot & 0x0F) == 2 && (s_sent.flags & RF_FLAG_ACK_REQ), "to the remote's slot, ACK requested");

    reset(200, "{\"active\":true,\"activity\":\"1\",\"minutes\":60,\"remainingS\":3600}");
    CHECK(request(60) == 1, "60 minutes are answered once");
    CHECK(strcmp(s_method, "POST") == 0 && strcmp(s_body, "{\"minutes\":60}") == 0, "it is POST {\"minutes\":60} (%s)", s_body);
    CHECK(s_sent.payload[0] == RF_SLEEP_ON && left() == 60, "the status says 60 min left (%d)", left());

    reset(200, "{\"active\":false}");
    CHECK(request(0) == 1 && strcmp(s_body, "{\"minutes\":0}") == 0 && s_sent.payload[0] == RF_SLEEP_OFF, "Cancel posts 0 and gets OFF");

    reset(409, "{\"ok\":false,\"error\":\"no activity running\"}");
    CHECK(request(30) == 1 && s_sent.payload[0] == RF_SLEEP_NO_ACTIVITY, "no activity running: the status says so");

    reset(200, "{}");
    CHECK(request(500) == 1 && s_endpoint[0] == '\0' && s_sent.payload[0] == RF_SLEEP_FAILED, "500 minutes: refused without asking the daemon");

    if (failures) {
        printf("test_rf_sleep: %d FAILED\n", failures);
        return 1;
    }
    printf("test_rf_sleep: all passed\n");
    return 0;
}
