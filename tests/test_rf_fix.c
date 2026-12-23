/*
 * hub_rf's side of the single fixes on a remote's Help screen (payload/source/rf_fix.c): the list
 * of GET /api/activity/help as RF_MSG_FIX_STATUS entries, and a fix through POST
 * /api/activity/help/fix. Checked: every request is heard at once, without an ACK; the entries and
 * their flags; an answer larger than one read buffer; nothing for another activity than the one
 * that runs; busy and refused fixes, and a daemon that does not answer; the result of a power fix
 * after its commands have gone out; a request of each remote waits while another one is served; no
 * fix for an id the request cannot carry; and that a fix asked for again is never sent twice.
 * The daemon and the radio are stubs.
 */
#include "http_api_activities.h"
#include "rf_fix.h"
#include "rf_spi.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

uint8_t g_tx_seq;

static int failures;
#define CHECK(cond, ...) do { if (cond) printf("  [PASS] "); else { printf("  [FAIL] "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t s_now_ms = 100000;
uint64_t get_monotonic_ms(void) { return s_now_ms; }

/* ── The daemon ── */
static const char *s_list = "{}";
static int s_list_status = 200, s_fix_status = 200;
static const char *s_fix_state = "sent", *s_fix_error = "";
static int s_sending;      /* so many more answers of /api/activity say "sending" */
static int s_posts, s_lists, s_slow_ms;
static char s_body[128];

int http_request_local(int port, const char *method, const char *endpoint, const char *json_body,
                       char *resp, size_t resp_len, int timeout_ms) {
    (void)port; (void)timeout_ms;
    pthread_mutex_lock(&s_lock);
    int st = 200, slow = 0;
    if (strcmp(endpoint, "/api/activity") == 0) {
        snprintf(resp, resp_len, "{\"activity\":\"51\",\"busy\":false,\"sending\":%s}", s_sending > 0 ? "true" : "false");
        if (s_sending > 0) s_sending--;
    } else if (strcmp(method, "GET") == 0) {
        s_lists++;
        st = s_list_status;
        snprintf(resp, resp_len, "%s", s_list);
    } else {
        s_posts++;
        slow = s_slow_ms;
        snprintf(s_body, sizeof(s_body), "%s %s", endpoint, json_body);
        st = s_fix_status;
        snprintf(resp, resp_len, "{\"state\":\"%s\",\"error\":\"%s\"}", s_fix_state, s_fix_error);
    }
    pthread_mutex_unlock(&s_lock);
    if (slow) usleep((useconds_t)slow * 1000);
    return st;
}

/* ── The radio ── */
static rf_frame_t s_sent[128];
static int s_n;
static int s_ack_ms; /* an acknowledged frame takes so long */
static int keep(rf_frame_t *f) {
    pthread_mutex_lock(&s_lock);
    if (s_n < 128) s_sent[s_n++] = *f;
    pthread_mutex_unlock(&s_lock);
    return 0;
}
int rf_send_frame(rf_frame_t *f) { return keep(f); }
int rf_send_frame_acked(rf_frame_t *f, int timeout_ms) {
    (void)timeout_ms;
    if (s_ack_ms) usleep((useconds_t)s_ack_ms * 1000);
    return keep(f);
}

static int sent(void) {
    pthread_mutex_lock(&s_lock);
    int n = s_n;
    pthread_mutex_unlock(&s_lock);
    return n;
}

static void request(uint8_t slot, uint8_t op, const char *act, const char *dev, uint8_t nr) {
    rf_frame_t f;
    uint8_t p[25] = { op };
    memcpy(&p[1], act, strlen(act));
    memcpy(&p[13], dev, strlen(dev));
    p[21] = nr;
    rf_build_frame(&f, slot, RF_MSG_FIX_REQUEST, 1, 0, p, 25);
    rf_fix_request(&f);
}

/* Waits until n frames are out, then a moment for one too many */
static int frames(int n) {
    for (int i = 0; i < 3000 && sent() < n; i++) usleep(1000);
    usleep(30000);
    return sent();
}

static void again(void) { frames(0); pthread_mutex_lock(&s_lock); s_n = s_posts = s_lists = 0; pthread_mutex_unlock(&s_lock); }

/* The frames of a slot with this code */
static int got(uint8_t slot, uint8_t code) {
    int n = 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < s_n; i++) n += s_sent[i].dev_slot == slot && s_sent[i].payload[0] == code;
    pthread_mutex_unlock(&s_lock);
    return n;
}
/* Waits (up to 5 s) for the first one; the milliseconds that took */
static int wait_for(uint8_t slot, uint8_t code) {
    int ms = 0;
    for (; ms < 5000 && !got(slot, code); ms++) usleep(1000);
    return ms;
}

#define DEV(id, name, kind, needed, input) \
    "{\"id\":\"" id "\",\"name\":\"" name "\",\"power\":{\"kind\":\"" kind "\",\"needed\":" needed "},\"input\":" input "}"

int main(void) {
    printf("the list\n");
    s_list = "{\"ok\":true,\"devices\":["
             DEV("1", "Samsung TV Living", "discrete", "true", "{\"expected\":\"HDMI 2\",\"observed\":\"HDMI 1\",\"needed\":true}") ","
             DEV("2", "Amp", "toggle", "null", "{\"expected\":\"Game\",\"observed\":\"Game\",\"needed\":false}") ","
             DEV("3", "Player", "none", "false", "null") ","
             DEV("4", "Lamp", "always_on", "false", "null") ","
             DEV("123456789", "Long id", "discrete", "true", "null") ","
             DEV("tv.1", "Odd id", "discrete", "true", "null") ","
             DEV("5", "Box", "discrete", "false", "{\"expected\":\"TV\",\"observed\":null,\"needed\":null}") "]}";
    request(2, RF_FIX_LIST, "51", "", 7);
    int n = frames(8);
    CHECK(n == 8, "heard, 6 entries and an observed input (%d frames)", n);
    CHECK(s_sent[0].payload[0] == RF_FIXST_HEARD && s_sent[0].flags == 0, "heard at once, without an ACK");
    int right = 1;
    for (int i = 0; i < n; i++) right &= s_sent[i].dev_slot == 2 && s_sent[i].msg_type == RF_MSG_FIX_STATUS && s_sent[i].payload[1] == 7;
    for (int i = 1; i < n; i++) right &= s_sent[i].flags == RF_FLAG_ACK_REQ;
    CHECK(right, "to the slot that asked, with its number; the entries with an ACK");
    const uint8_t *e = s_sent[1].payload;
    CHECK(e[0] == RF_FIXST_ENTRY && e[2] == 0 && e[3] == 6 && e[4] == RF_FIXF_NEEDED && !strcmp((char *)&e[5], "1") &&
          !memcmp(&e[13], "Samsung TV L", 12), "the TV's power: needed");
    e = s_sent[3].payload;
    CHECK(e[2] == 1 && e[4] == (RF_FIXF_INPUT | RF_FIXF_NEEDED) && !strcmp((char *)&e[13], "HDMI 2"), "its input: HDMI 2 wanted");
    e = s_sent[2].payload;
    CHECK(e[0] == RF_FIXST_INPUT && e[2] == 1 && !strcmp((char *)&e[3], "HDMI 1"), "and before it: it is on HDMI 1");
    CHECK(s_sent[4].payload[4] == 0, "the amplifier's power: not known");
    CHECK(s_sent[5].payload[4] == (RF_FIXF_INPUT | RF_FIXF_NOT_NEEDED), "its input: not needed, and not named again");
    CHECK(s_sent[6].payload[5] == '5' && s_sent[6].payload[4] == RF_FIXF_NOT_NEEDED && s_sent[7].payload[4] == RF_FIXF_INPUT,
          "no fix for a device without a power command, one that is always on, or an id the request cannot carry");

    again();
    s_list = "{\"ok\":true,\"devices\":[]}";
    request(1, RF_FIX_LIST, "51", "", 8);
    n = frames(2);
    CHECK(n == 2 && s_sent[1].payload[0] == RF_FIXST_ENTRY && s_sent[1].payload[3] == 0, "no fixes: count 0");
    again();
    request(1, RF_FIX_LIST, "52", "", 9);
    n = frames(2);
    CHECK(n == 2 && s_sent[1].payload[0] == RF_FIXST_FAILED, "a list of an activity that does not run: failed");
    again();
    s_list_status = 500;
    request(1, RF_FIX_LIST, "51", "", 10);
    n = frames(2);
    CHECK(n == 2 && s_sent[1].payload[0] == RF_FIXST_FAILED, "the daemon has no list: failed");
    s_list_status = 200;
    static char big[12000];
    int len = snprintf(big, sizeof(big), "{\"devices\":[");
    for (int i = 0; i < 40; i++) {
        len += snprintf(big + len, sizeof(big) - (size_t)len, "%s{\"id\":\"%d\",\"name\":\"Device\",\"power\":{\"kind\":\"discrete\",\"needed\":null},"
                        "\"input\":null,\"more\":\"%0150d\"}", i ? "," : "", i, 0);
    }
    snprintf(big + len, sizeof(big) - (size_t)len, "]}");
    s_list = big;
    again();
    request(1, RF_FIX_LIST, "51", "", 11);
    n = frames(1 + RF_FIX_MAX);
    CHECK(n == 1 + RF_FIX_MAX && s_sent[1].payload[3] == RF_FIX_MAX, "a long list (%zu bytes): the first %d", strlen(big), RF_FIX_MAX);

    printf("a fix\n");
    again();
    request(1, RF_FIX_INPUT, "51", "1", 20);
    n = frames(2);
    CHECK(n == 2 && s_sent[1].payload[0] == RF_FIXST_SENT && s_sent[1].payload[1] == 20, "input: sent");
    CHECK(s_posts == 1 && !strcmp(s_body, "/api/activity/help/fix {\"device\":\"1\",\"fix\":\"input\",\"activity\":\"51\"}"), "%s", s_body);
    request(1, RF_FIX_INPUT, "51", "1", 20);
    n = frames(4);
    CHECK(n == 4 && s_posts == 1 && s_sent[3].payload[0] == RF_FIXST_SENT, "asked again with its number: the result again, no second command");
    request(1, RF_FIX_INPUT, "51", "1", 21);
    frames(6);
    CHECK(s_posts == 2, "a new number is a new fix");

    again();
    s_fix_state = "started";
    s_sending = 3; /* the first is the question which activity runs */
    s_slow_ms = 60;
    request(1, RF_FIX_POWER, "51", "2", 30);
    request(1, RF_FIX_POWER, "51", "2", 30); /* the remote did not hear that it was heard */
    usleep(20000);
    request(2, RF_FIX_POWER, "51", "3", 1); /* another remote meanwhile */
    request(1, RF_FIX_POWER, "51", "2", 30);
    n = frames(6);
    CHECK(s_posts == 2, "a power fix asked for three times and another remote's: %d commands", s_posts);
    CHECK(n == 6 && s_sent[4].dev_slot == 1 && s_sent[4].payload[0] == RF_FIXST_SENT && s_sent[5].dev_slot == 2 &&
          s_sent[5].payload[0] == RF_FIXST_SENT, "each gets its result");
    s_slow_ms = 0;

    again();
    s_sending = 4;
    request(1, RF_FIX_POWER, "51", "2", 31);
    usleep(400000);
    CHECK(sent() == 1, "no result while the power commands go out");
    n = frames(2);
    CHECK(n == 2 && s_sent[1].payload[0] == RF_FIXST_SENT, "then sent");

    again();
    s_fix_status = 409;
    request(1, RF_FIX_POWER, "51", "2", 32);
    n = frames(2);
    CHECK(n == 2 && s_sent[1].payload[0] == RF_FIXST_BUSY, "the Hub is busy");
    again();
    s_fix_error = HELP_FIX_ERR_OTHER_ACTIVITY;
    request(1, RF_FIX_POWER, "51", "2", 37);
    n = frames(2);
    CHECK(n == 2 && s_sent[1].payload[0] == RF_FIXST_FAILED, "the activity changed just before the fix: failed, not busy");
    s_fix_error = "";
    again();
    s_fix_status = -1;
    request(1, RF_FIX_POWER, "51", "2", 38);
    n = frames(2);
    CHECK(n == 2 && s_posts == 1 && s_sent[1].payload[0] == RF_FIXST_NO_ANSWER, "the daemon does not answer in time: not \"failed\", it may have sent the fix");
    again();
    s_fix_status = 404;
    request(1, RF_FIX_POWER, "51", "2", 33);
    n = frames(2);
    CHECK(n == 2 && s_sent[1].payload[0] == RF_FIXST_FAILED, "refused: failed");
    again();
    s_fix_status = 200;
    s_fix_state = "nothing_to_send";
    request(1, RF_FIX_POWER, "51", "2", 36);
    n = frames(2);
    CHECK(n == 2 && s_sent[1].payload[0] == RF_FIXST_FAILED, "the Hub had nothing to send: not \"sent\"");
    s_fix_state = "started";
    again();
    request(1, RF_FIX_POWER, "52", "2", 34);
    n = frames(2);
    CHECK(n == 2 && s_posts == 0 && s_sent[1].payload[0] == RF_FIXST_FAILED, "the activity the remote showed has ended: nothing sent");
    again();
    request(1, 9, "51", "2", 35);
    CHECK(frames(0) == 0 && s_posts == 0, "a request of a newer remote: no answer");
    again();
    request(1, RF_FIX_POWER, "51", "tv.1", 39);
    n = frames(2);
    CHECK(n == 2 && s_posts == 0 && s_sent[1].payload[0] == RF_FIXST_FAILED, "an id with another character: refused, not sent to device tv1");
    again();
    request(1, RF_FIX_POWER, "5\"1", "2", 40);
    n = frames(2);
    CHECK(n == 2 && s_posts == 0 && s_sent[1].payload[0] == RF_FIXST_FAILED, "nor an activity with one");

    printf("requests that wait\n");
    again();
    s_fix_state = "sent";
    s_slow_ms = 200;
    request(2, RF_FIX_INPUT, "51", "1", 60);
    usleep(30000);
    request(1, RF_FIX_INPUT, "51", "2", 61);
    request(3, RF_FIX_LIST, "51", "", 62);
    request(2, RF_FIX_LIST, "51", "", 63); /* Back, and Help again */
    wait_for(2, RF_FIXST_ENTRY);
    frames(0);
    CHECK(got(1, RF_FIXST_SENT) == 1 && s_posts == 2, "a fix that waits is sent, whatever the other remotes ask for meanwhile");
    CHECK(got(3, RF_FIXST_ENTRY) == RF_FIX_MAX && got(2, RF_FIXST_ENTRY) == RF_FIX_MAX, "and each list comes whole");
    int first[4] = {0};
    for (int i = s_n - 1; i >= 0; i--) if (s_sent[i].payload[0] != RF_FIXST_HEARD) first[s_sent[i].dev_slot] = i;
    CHECK(first[2] < first[3] && first[3] < first[1], "in turn: after slot 2, slot 3, then slot 1");

    again();
    request(2, RF_FIX_INPUT, "51", "1", 64);
    usleep(30000);
    request(1, RF_FIX_INPUT, "51", "2", 65); /* waits; then its result, and the remote asks again */
    wait_for(1, RF_FIXST_SENT);
    frames(0);
    request(1, RF_FIX_INPUT, "51", "2", 65);
    frames(sent() + 1);
    CHECK(s_posts == 2 && got(1, RF_FIXST_SENT) == 2, "a fix that waited and is asked for again: the result again, never a second command");
    again();
    request(2, RF_FIX_INPUT, "51", "1", 66);
    usleep(30000);
    request(1, RF_FIX_INPUT, "51", "2", 67);
    usleep(250000); /* it runs now */
    request(1, RF_FIX_INPUT, "51", "2", 67);
    wait_for(1, RF_FIXST_SENT);
    frames(0);
    CHECK(s_posts == 2, "nor while it is sent");
    s_slow_ms = 0;

    again();
    request(0, RF_FIX_INPUT, "51", "1", 70);
    request(MAX_PAIRED_REMOTES + 1, RF_FIX_INPUT, "51", "1", 70);
    CHECK(frames(0) == 0 && s_posts == 0, "a slot that no remote has: nothing is sent, and no other remote gets the answer");

    again();
    s_fix_state = "started";
    s_sending = 1000;
    request(1, RF_FIX_POWER, "51", "2", 68);
    usleep(100000);
    request(2, RF_FIX_LIST, "51", "", 69);
    int ms = wait_for(2, RF_FIXST_ENTRY);
    CHECK(ms < 2000 && got(1, RF_FIXST_SENT) == 1, "a list does not wait for the end of another remote's power commands (%d ms)", ms);
    s_sending = 0;

    again();
    s_ack_ms = 5;
    request(1, RF_FIX_LIST, "51", "", 70);
    usleep(40000);
    request(1, RF_FIX_LIST, "51", "", 70); /* the remote did not hear that it was heard */
    frames(RF_FIX_MAX + 2);
    usleep(50000);
    CHECK(s_lists == 1 && got(1, RF_FIXST_ENTRY) == RF_FIX_MAX, "a list asked for again while it is sent: sent once");
    again();
    s_fix_state = "sent";
    request(1, RF_FIX_LIST, "51", "", 71);
    usleep(40000);
    request(1, RF_FIX_INPUT, "51", "1", 72);
    wait_for(1, RF_FIXST_SENT);
    frames(0);
    CHECK(got(1, RF_FIXST_ENTRY) < RF_FIX_MAX && got(1, RF_FIXST_SENT) == 1, "the remote picks a fix meanwhile: the rest of its list is not sent");
    s_ack_ms = 0;

    printf(failures ? "[-] test_rf_fix: %d check(s) failed\n" : "[+] test_rf_fix: all checks passed\n", failures);
    return failures != 0;
}
