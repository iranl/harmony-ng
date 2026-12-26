/*
 * hub_rf's side of the remote's Sleep Timer screen (payload/source/rf_sleep.c, issue #338):
 * an RF_MSG_SLEEP_REQUEST becomes GET or POST /api/sleep-timer on the daemon, and the answer an
 * RF_MSG_SLEEP_STATUS frame to the remote's slot: the state, the minutes left rounded up, no
 * activity (409), another activity than the remote showed (409), a failure, and minutes out of
 * range refused without asking the daemon; each answer echoes the request it answers. Then
 * the state sent unasked for the remotes' status bar icon: a change of the daemon's state file
 * goes once to each remote that reports RF_CAP_SLEEP_TIMER, and what a remote did not
 * acknowledge goes again when it is heard.
 * The daemon and the radio are stubs.
 *
 * Build: gcc -Wall -O2 -Ipayload/source tests/test_rf_sleep.c payload/source/rf_sleep.c \
 *            payload/source/cJSON.c -lpthread -lm
 */
#include "rf_sleep.h"
#include "rf_spi.h"
#include "sleep_timer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint8_t g_tx_seq;
paired_remote_t g_paired_remotes[MAX_PAIRED_REMOTES];
remote_version_t g_remote_versions[MAX_PAIRED_REMOTES];

static int failures;
#define CHECK(cond, ...) do { if (cond) { printf("  [PASS] "); } else { printf("  [FAIL] "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

/* ── Daemon stub: the request it got, the answer it gives ── */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_method[8], s_endpoint[64], s_body[96];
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
static int s_no_ack;  /* the remote does not answer */

int rf_send_frame(rf_frame_t *frame) {
    pthread_mutex_lock(&s_lock);
    s_sent = *frame;
    s_nsent++;
    pthread_mutex_unlock(&s_lock);
    return 0;
}
int rf_send_frame_acked(rf_frame_t *frame, int timeout_ms) {
    (void)timeout_ms;
    pthread_mutex_lock(&s_lock);
    s_sent = *frame;
    s_nsent++;
    int rc = s_no_ack ? -1 : 0;
    pthread_mutex_unlock(&s_lock);
    return rc;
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
static int is_reply_to(int minutes) {
    return s_sent.payload[3] == RF_SLEEP_REPLY && (s_sent.payload[4] | (s_sent.payload[5] << 8)) == minutes;
}

static long long mono_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec;
}

static int nsent(void) {
    pthread_mutex_lock(&s_lock);
    int n = s_nsent;
    pthread_mutex_unlock(&s_lock);
    return n;
}

/* The frames the notifier sent: waits until their count stays the same for 100 ms */
static int settle(void) {
    int n = nsent();
    for (int i = 0; i < 40; i++) {
        usleep(25000);
        int m = nsent();
        if (m == n && i >= 3) break;
        n = m;
    }
    return n;
}

static void write_state(const char *path, long long ends, const char *act) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%lld %s\n", ends, act);
    fclose(f);
}

int main(void) {
    printf("hub_rf Sleep Timer requests\n");
    uint16_t m;

    CHECK(rf_sleep_status_from_http(200, "{\"active\":false}", &m) == RF_SLEEP_OFF && m == 0, "no timer: OFF, 0 min");
    CHECK(rf_sleep_status_from_http(200, "{\"active\":true,\"remainingS\":1680}", &m) == RF_SLEEP_ON && m == 28, "1680 s left: 28 min");
    CHECK(rf_sleep_status_from_http(200, "{\"active\":true,\"remainingS\":61}", &m) == RF_SLEEP_ON && m == 2, "61 s left: rounded up to 2 min");
    CHECK(rf_sleep_status_from_http(200, "{\"active\":true,\"remainingS\":0}", &m) == RF_SLEEP_ON && m == 1, "the last instant still shows 1 min");
    CHECK(rf_sleep_status_from_http(409, "{\"error\":\"no activity running\"}", &m) == RF_SLEEP_NO_ACTIVITY, "409: no activity");
    CHECK(rf_sleep_status_from_http(409, "{\"ok\":false,\"error\":\"" SLEEP_TIMER_ERR_OTHER_ACTIVITY "\"}", &m) == RF_SLEEP_OTHER_ACTIVITY,
          "409 for another activity: the activity changed");

    char body[96];
    rf_sleep_request_body(30, "1", body, sizeof(body));
    CHECK(strcmp(body, "{\"minutes\":30,\"activity\":\"1\"}") == 0, "the POST names the activity the remote showed (%s)", body);
    rf_sleep_request_body(30, "a\"b", body, sizeof(body));
    CHECK(strcmp(body, "{\"minutes\":30}") == 0, "an id that is not plain is left out (%s)", body);
    rf_sleep_request_body(30, "", body, sizeof(body));
    CHECK(strcmp(body, "{\"minutes\":30}") == 0, "no id: only the minutes");
    CHECK(rf_sleep_status_from_http(-1, NULL, &m) == RF_SLEEP_FAILED, "no answer: failed");
    CHECK(rf_sleep_status_from_http(200, "not json", &m) == RF_SLEEP_FAILED, "a broken answer: failed");

    /* Both messages pass the frame check, or the radio drops them before any handler sees them */
    uint8_t raw[32] = {0};
    raw[0] = 0x12; raw[2] = 0x40;
    raw[3] = RF_MSG_SLEEP_REQUEST;
    CHECK(rf_is_valid_frame(raw, 30), "RF_MSG_SLEEP_REQUEST passes the frame check");
    raw[3] = RF_MSG_SLEEP_STATUS;
    CHECK(rf_is_valid_frame(raw, 30), "RF_MSG_SLEEP_STATUS passes the frame check");
    raw[3] = RF_MSG_ACT_FLAGS;
    CHECK(rf_is_valid_frame(raw, 30), "RF_MSG_ACT_FLAGS passes the frame check");
    raw[3] = RF_MSG_CONFIRM_KEY;
    CHECK(rf_is_valid_frame(raw, 30), "RF_MSG_CONFIRM_KEY passes the frame check");
    raw[3] = RF_MSG_UI_STATE;
    CHECK(rf_is_valid_frame(raw, 30), "RF_MSG_UI_STATE passes the frame check");
    raw[3] = RF_MSG_UI_STATE + 1;
    CHECK(!rf_is_valid_frame(raw, 30), "the next message type does not");

    reset(200, "{\"active\":false,\"activity\":null}");
    CHECK(request(RF_SLEEP_QUERY) == 1, "a state request is answered once");
    CHECK(strcmp(s_method, "GET") == 0 && strcmp(s_endpoint, "/api/sleep-timer") == 0, "it is GET /api/sleep-timer (%s %s)", s_method, s_endpoint);
    CHECK(s_sent.msg_type == RF_MSG_SLEEP_STATUS && s_sent.payload[0] == RF_SLEEP_OFF, "the status says no timer");
    CHECK((s_sent.dev_slot & 0x0F) == 2 && (s_sent.flags & RF_FLAG_ACK_REQ), "to the remote's slot, ACK requested");
    CHECK(is_reply_to(RF_SLEEP_QUERY), "it is marked as the answer to the state request");

    reset(200, "{\"active\":true,\"activity\":\"1\",\"minutes\":60,\"remainingS\":3600}");
    CHECK(request(60) == 1, "60 minutes are answered once");
    CHECK(strcmp(s_method, "POST") == 0 && strcmp(s_body, "{\"minutes\":60,\"activity\":\"1\"}") == 0,
          "it is POST {\"minutes\":60,\"activity\":\"1\"} (%s)", s_body);
    CHECK(s_sent.payload[0] == RF_SLEEP_ON && left() == 60, "the status says 60 min left (%d)", left());
    CHECK(is_reply_to(60), "it echoes the 60 minutes it answers");

    reset(200, "{\"active\":false}");
    CHECK(request(0) == 1 && strncmp(s_body, "{\"minutes\":0", 12) == 0 && s_sent.payload[0] == RF_SLEEP_OFF && is_reply_to(0),
          "Cancel posts 0 and gets OFF, as the answer to 0");

    reset(409, "{\"ok\":false,\"error\":\"no activity running\"}");
    CHECK(request(30) == 1 && s_sent.payload[0] == RF_SLEEP_NO_ACTIVITY, "no activity running: the status says so");

    reset(409, "{\"ok\":false,\"error\":\"" SLEEP_TIMER_ERR_OTHER_ACTIVITY "\"}");
    CHECK(request(30) == 1 && s_sent.payload[0] == RF_SLEEP_OTHER_ACTIVITY && is_reply_to(30),
          "the Hub left the activity the screen showed: the status says the activity changed");

    reset(200, "{}");
    CHECK(request(500) == 1 && s_endpoint[0] == '\0' && s_sent.payload[0] == RF_SLEEP_FAILED, "500 minutes: refused without asking the daemon");
    CHECK(!(s_sent.flags & RF_FLAG_ACK_REQ), "that refusal, sent from the RF receive thread, asks for no ACK (it could not receive it)");

    printf("Unasked state for the status bar icon\n");
    long long now = mono_now();
    CHECK(rf_sleep_status_from_state(NULL, now, &m) == RF_SLEEP_OFF && m == 0, "no file: OFF");
    CHECK(rf_sleep_status_from_state("garbage", now, &m) == RF_SLEEP_OFF, "a broken line: OFF");
    char line[64];
    snprintf(line, sizeof(line), "%lld 1\n", now + 1790);
    CHECK(rf_sleep_status_from_state(line, now, &m) == RF_SLEEP_ON && m == 30, "1790 s left: 30 min (%u)", m);
    snprintf(line, sizeof(line), "%lld 1\n", now - 3);
    CHECK(rf_sleep_status_from_state(line, now, &m) == RF_SLEEP_ON && m == 1, "past the end: still 1 min");

    char path[64];
    snprintf(path, sizeof(path), "/tmp/test_rf_sleep_state.%d", (int)getpid());
    unlink(path);
    rf_sleep_set_state_file(path);
    g_paired_remotes[1].active = true;   /* slot 2 shows the icon */
    g_remote_versions[1].caps = RF_CAP_SLEEP_TIMER;
    g_paired_remotes[2].active = true;   /* slot 3: older remote firmware */
    g_remote_versions[2].caps = 0xFF;
    reset(200, "{}");

    rf_sleep_poll();
    CHECK(settle() == 1 && (s_sent.dev_slot & 0x0F) == 2 && s_sent.payload[0] == RF_SLEEP_OFF,
          "at the start each remote gets the state once, OFF too (a timer lost in a restart)");
    rf_sleep_poll();
    CHECK(settle() == 1, "and only once");
    reset(200, "{}");

    write_state(path, now + 1800, "1");
    rf_sleep_poll();
    CHECK(settle() == 1, "a started timer goes to one remote (%d frames)", nsent());
    CHECK((s_sent.dev_slot & 0x0F) == 2 && s_sent.msg_type == RF_MSG_SLEEP_STATUS && s_sent.payload[0] == RF_SLEEP_ON &&
          left() == 30, "slot 2 gets ON, 30 min (slot %d, %d min)", s_sent.dev_slot & 0x0F, left());
    CHECK(s_sent.payload[3] == 0, "marked as unasked, so a remote waiting for an answer does not take it as one");
    rf_sleep_poll();
    rf_sleep_remote_heard(2, 0);
    CHECK(settle() == 1, "the same state is not sent again");

    write_state(path, now + 1801, "1");
    rf_sleep_poll();
    CHECK(settle() == 1, "a rewrite that moves the end by a second is the same timer");

    s_no_ack = 1;
    unlink(path);
    rf_sleep_poll();
    int tries = settle();
    CHECK(tries == 4, "the cancel is tried 3 times on a remote that does not answer (%d)", tries - 1);
    CHECK(s_sent.payload[0] == RF_SLEEP_OFF, "it is OFF");
    rf_sleep_poll();
    CHECK(settle() == tries, "not again until the remote is heard");
    s_no_ack = 0;
    rf_sleep_remote_heard(2, 0);
    CHECK(settle() == tries + 1 && s_sent.payload[0] == RF_SLEEP_OFF, "heard again: OFF goes");
    rf_sleep_remote_heard(2, 0);
    CHECK(settle() == tries + 1, "and only once");

    write_state(path, now + 600, "1");
    rf_sleep_poll();
    int n = settle();
    rf_sleep_remote_heard(2, 1);
    CHECK(settle() == n + 1 && s_sent.payload[0] == RF_SLEEP_ON && left() == 10,
          "a remote that restarted gets the running timer again (%d min)", left());
    unlink(path);

    if (failures) {
        printf("test_rf_sleep: %d FAILED\n", failures);
        return 1;
    }
    printf("test_rf_sleep: all passed\n");
    return 0;
}
