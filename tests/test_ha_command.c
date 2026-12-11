/* The command channel of the Home Assistant bridge (ha_command.c, docs/API.md 12.4): the
 * requestId table, results, time limits, the bridge's connection, the REST waiters and the held
 * keys, with a fake clock and a fake bridge. Built plain, under ASan/UBSan and under TSan (the
 * last part has REST waiters on several threads and a responder on another). */
#include "ha_command.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(c)                                                                \
    do {                                                                        \
        if (!(c)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);       \
            exit(1);                                                            \
        }                                                                       \
    } while (0)

/* ---- the fake bridge: every frame sent, in order ---- */
#define SENT_MAX 256
static pthread_mutex_t s_sent_lock = PTHREAD_MUTEX_INITIALIZER;
static char *s_sent[SENT_MAX];
static int s_sent_n;
static int s_sent_fd, s_send_fail;
static unsigned int s_sent_gen;

static int fake_send(int fd, unsigned int gen, const char *text) {
    pthread_mutex_lock(&s_sent_lock);
    int fail = s_send_fail;
    if (!fail && s_sent_n < SENT_MAX) {
        s_sent[s_sent_n++] = strdup(text);
        s_sent_fd = fd;
        s_sent_gen = gen;
    }
    pthread_mutex_unlock(&s_sent_lock);
    return fail ? -1 : 0;
}

static void sent_clear(void) {
    pthread_mutex_lock(&s_sent_lock);
    for (int i = 0; i < s_sent_n; i++) free(s_sent[i]);
    s_sent_n = 0;
    pthread_mutex_unlock(&s_sent_lock);
}

static int sent_count(void) {
    pthread_mutex_lock(&s_sent_lock);
    int n = s_sent_n;
    pthread_mutex_unlock(&s_sent_lock);
    return n;
}

/* the i-th frame, parsed (the caller deletes it) */
static cJSON *sent_json(int i) {
    pthread_mutex_lock(&s_sent_lock);
    cJSON *j = (i >= 0 && i < s_sent_n) ? cJSON_Parse(s_sent[i]) : NULL;
    pthread_mutex_unlock(&s_sent_lock);
    return j;
}

static void sent_id(int i, char *out, size_t len) {
    cJSON *j = sent_json(i);
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "requestId"));
    snprintf(out, len, "%s", id ? id : "");
    cJSON_Delete(j);
}

/* ---- the fake clock ---- */
static uint64_t s_now = 1000000;
static uint64_t fake_now(void) { return s_now; }
static long fake_wall(void) { return 1700000000L; }
/* ha_cmd_wait() sleeps: the clock moves on, and at s_answer_at the bridge answers */
static uint64_t s_answer_at;
static int s_answer_ok;
static void fake_sleep(int ms) {
    s_now += (uint64_t)ms;
    if (s_answer_at && s_now >= s_answer_at) {
        s_answer_at = 0;
        char id[32];
        sent_id(sent_count() - 1, id, sizeof(id));
        cJSON *r = cJSON_CreateObject();
        cJSON_AddStringToObject(r, "action", "ha_command_result");
        cJSON_AddStringToObject(r, "requestId", id);
        cJSON_AddBoolToObject(r, "ok", s_answer_ok);
        if (!s_answer_ok) cJSON_AddStringToObject(r, "error", "Entity unavailable");
        CHECK(ha_cmd_result(r, 7, 3) == 1);
        cJSON_Delete(r);
    }
}

/* the random bytes: all zero for the first s_zero_calls calls (the same requestId), then real */
static int s_zero_calls;
static unsigned s_seed = 1;
static void fake_random(unsigned char *buf, size_t n) {
    if (s_zero_calls > 0) {
        s_zero_calls--;
        memset(buf, 0, n);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        s_seed = s_seed * 1103515245u + 12345u;
        buf[i] = (unsigned char)(s_seed >> 16);
    }
}

static void fake_hooks(void) {
    ha_cmd_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.send = fake_send;
    h.now_ms = fake_now;
    h.sleep_ms = fake_sleep;
    h.random_bytes = fake_random;
    h.wall_s = fake_wall;
    ha_cmd_set_hooks(&h);
}

static void fresh(void) {
    fake_hooks();
    ha_cmd_reset();
    sent_clear();
    s_send_fail = 0;
    s_zero_calls = 0;
    s_answer_at = 0;
}

static ha_cmd_t cmd_of(const char *command_key, int action, int step) {
    ha_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.device = "ha_tv";
    c.device_key = "media_player.tv";
    c.command = "Volume Up";
    c.command_key = command_key;
    c.origin = HA_ORIGIN_API;
    c.action = action;
    c.step = step;
    return c;
}

static int result(const char *id, int ok, const char *error, int fd, unsigned gen) {
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "action", "ha_command_result");
    if (id) cJSON_AddStringToObject(r, "requestId", id);
    cJSON_AddBoolToObject(r, "ok", ok);
    if (error) cJSON_AddStringToObject(r, "error", error);
    int rc = ha_cmd_result(r, fd, gen);
    cJSON_Delete(r);
    return rc;
}

static int id_ok(const char *id) {
    size_t n = strlen(id);
    if (n < 8 || n > 16) return 0;
    for (size_t i = 0; i < n; i++) {
        if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'z'))) return 0;
    }
    return 1;
}

static void test_origin_names(void) {
    const char *names[] = {"api", "remote", "bt_remote", "activity", "repair", "mqtt"};
    for (int i = 0; i < HA_ORIGIN_COUNT; i++) {
        CHECK(strcmp(ha_origin_name(i), names[i]) == 0);
        CHECK(ha_origin_from_name(names[i]) == i);
    }
    CHECK(ha_origin_from_name("hbus") == -1);
    CHECK(ha_origin_from_name(NULL) == -1);
    printf("  PASS origin names\n");
}

static void test_no_bridge(void) {
    fresh();
    CHECK(!ha_cmd_connected());
    ha_waiter_t w;
    memset(&w, 0, sizeof(w));
    ha_cmd_t c = cmd_of("volume_up", HA_ACT_TAP, 0);
    CHECK(ha_cmd_send(&c, &w) == HA_NO_BRIDGE);
    CHECK(w.done && w.code == 503);
    CHECK(strcmp(w.error, "Home Assistant not connected") == 0);
    CHECK(sent_count() == 0 && ha_cmd_pending() == 0);
    /* a release sends nothing, bridge or not */
    c.action = HA_ACT_RELEASE;
    CHECK(ha_cmd_send(&c, NULL) == HA_SKIPPED);
    printf("  PASS no bridge: 503 at once, nothing sent\n");
}

static void test_message(void) {
    fresh();
    ha_cmd_set_bridge(7, 3);
    CHECK(ha_cmd_connected());
    ha_cmd_t c = cmd_of("volume_set", HA_ACT_TAP, 0);
    c.value = "0.5";
    c.origin = HA_ORIGIN_REMOTE;
    c.slot = 3;
    CHECK(ha_cmd_send(&c, NULL) == HA_SENT);
    CHECK(s_sent_fd == 7 && s_sent_gen == 3);
    cJSON *j = sent_json(0);
    CHECK(j);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "type")), "ha_command") == 0);
    CHECK(id_ok(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "requestId"))));
    CHECK(strlen(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "requestId"))) == HA_CMD_ID_LEN);
    CHECK(cJSON_GetObjectItemCaseSensitive(j, "ts")->valuedouble == 1700000000.0);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "device")), "ha_tv") == 0);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "deviceKey")), "media_player.tv") == 0);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "command")), "Volume Up") == 0);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "commandKey")), "volume_set") == 0);
    CHECK(cJSON_GetObjectItemCaseSensitive(j, "value")->valuedouble == 0.5);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "origin")), "remote") == 0);
    CHECK(cJSON_GetObjectItemCaseSensitive(j, "slot")->valueint == 3);
    cJSON_Delete(j);

    /* a select's value is a string; slot only with origin remote */
    c.value = "\"HDMI 1\"";
    c.origin = HA_ORIGIN_ACTIVITY;
    CHECK(ha_cmd_send(&c, NULL) == HA_SENT);
    j = sent_json(1);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "value")), "HDMI 1") == 0);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "origin")), "activity") == 0);
    CHECK(!cJSON_GetObjectItemCaseSensitive(j, "slot"));
    cJSON_Delete(j);

    /* no value: no "value"; a remote without a slot: no "slot" */
    c.value = NULL;
    c.origin = HA_ORIGIN_REMOTE;
    c.slot = 0;
    CHECK(ha_cmd_send(&c, NULL) == HA_SENT);
    j = sent_json(2);
    CHECK(!cJSON_GetObjectItemCaseSensitive(j, "value"));
    CHECK(!cJSON_GetObjectItemCaseSensitive(j, "slot"));
    cJSON_Delete(j);
    printf("  PASS ha_command message (requestId, ts, keys, value, origin, slot)\n");
}

static void test_results(void) {
    fresh();
    ha_cmd_set_bridge(7, 3);
    ha_waiter_t w;
    ha_cmd_t c = cmd_of("volume_up", HA_ACT_TAP, 0);
    char id[32];

    /* ok true: 200 */
    CHECK(ha_cmd_send(&c, &w) == HA_SENT);
    CHECK(ha_waiter_check(&w) == 0);
    sent_id(0, id, sizeof(id));
    CHECK(strcmp(w.request_id, id) == 0);
    CHECK(result(id, 1, NULL, 7, 3) == 1);
    CHECK(ha_waiter_check(&w) == 200);
    CHECK(ha_cmd_pending() == 0);
    /* a second result for it: ignored */
    CHECK(result(id, 1, NULL, 7, 3) == 0);

    /* ok false: 502 with the integration's error */
    CHECK(ha_cmd_send(&c, &w) == HA_SENT);
    sent_id(1, id, sizeof(id));
    CHECK(result(id, 0, "Entity unavailable", 7, 3) == 1);
    CHECK(ha_waiter_check(&w) == 502);
    CHECK(strcmp(w.error, "Entity unavailable") == 0);

    /* ok false without an error: a default text */
    CHECK(ha_cmd_send(&c, &w) == HA_SENT);
    sent_id(2, id, sizeof(id));
    CHECK(result(id, 0, NULL, 7, 3) == 1);
    CHECK(ha_waiter_check(&w) == 502);
    CHECK(strcmp(w.error, "Home Assistant refused the command") == 0);

    /* from another connection, another generation of the same fd, an unknown or missing id:
     * ignored, the command still waits */
    CHECK(ha_cmd_send(&c, &w) == HA_SENT);
    sent_id(3, id, sizeof(id));
    CHECK(result(id, 1, NULL, 8, 3) == 0);
    CHECK(result(id, 1, NULL, 7, 4) == 0);
    CHECK(result(id, 1, NULL, -1, 0) == 0);
    CHECK(result("zzzzzzzzzzzz", 1, NULL, 7, 3) == 0);
    CHECK(result(NULL, 1, NULL, 7, 3) == 0);
    CHECK(ha_waiter_check(&w) == 0 && ha_cmd_pending() == 1);
    CHECK(result(id, 1, NULL, 7, 3) == 1);
    CHECK(ha_waiter_check(&w) == 200);

    /* one log line per connection, also when two connections send in turn: (7,3) logged its
     * ignored second result above, then (8,3), (7,4), (-1,0) once each */
    unsigned int lines = ha_cmd_ignored_lines();
    CHECK(lines == 4);
    for (int i = 0; i < 3; i++) {
        CHECK(result("zzzzzzzzzzzz", 1, NULL, 8, 3) == 0);
        CHECK(result("zzzzzzzzzzzz", 1, NULL, 7, 3) == 0);
    }
    CHECK(ha_cmd_ignored_lines() == lines);
    CHECK(result("zzzzzzzzzzzz", 1, NULL, 9, 1) == 0);
    CHECK(ha_cmd_ignored_lines() == lines + 1);
    printf("  PASS results: 200, 502 with error, ignored when not from the bridge or unknown, logged once per connection\n");
}

static void test_timeout(void) {
    fresh();
    ha_cmd_set_bridge(7, 3);
    ha_waiter_t w;
    ha_cmd_t c = cmd_of("volume_up", HA_ACT_TAP, 0);
    CHECK(ha_cmd_send(&c, &w) == HA_SENT);
    char id[32];
    sent_id(0, id, sizeof(id));
    s_now += HA_CMD_TIMEOUT_MS - 1;
    CHECK(ha_waiter_check(&w) == 0);
    s_now += 1;
    CHECK(ha_waiter_check(&w) == 504);
    CHECK(strcmp(w.error, "Home Assistant did not answer") == 0);
    CHECK(ha_cmd_pending() == 0);
    /* its result after the 2 s: ignored */
    CHECK(result(id, 1, NULL, 7, 3) == 0);

    /* nobody waits: the main loop's expire drops it */
    CHECK(ha_cmd_send(&c, NULL) == HA_SENT);
    CHECK(ha_cmd_pending() == 1);
    s_now += HA_CMD_TIMEOUT_MS - 1;
    ha_cmd_expire();
    CHECK(ha_cmd_pending() == 1);
    s_now += 1;
    ha_cmd_expire();
    CHECK(ha_cmd_pending() == 0);

    /* ha_cmd_wait: no result, 504 after 2 s on the fake clock */
    CHECK(ha_cmd_send(&c, &w) == HA_SENT);
    uint64_t t0 = s_now;
    CHECK(ha_cmd_wait(&w) == 504);
    CHECK(s_now - t0 == HA_CMD_TIMEOUT_MS);
    /* a result 300 ms in: 200; an error: 502 */
    CHECK(ha_cmd_send(&c, &w) == HA_SENT);
    s_answer_at = s_now + 300;
    s_answer_ok = 1;
    CHECK(ha_cmd_wait(&w) == 200);
    CHECK(ha_cmd_send(&c, &w) == HA_SENT);
    s_answer_at = s_now + 300;
    s_answer_ok = 0;
    CHECK(ha_cmd_wait(&w) == 502);
    CHECK(strcmp(w.error, "Entity unavailable") == 0);
    printf("  PASS time limit: 504 at 2 s, a late result ignored, ha_cmd_wait\n");
}

static void test_table_full(void) {
    fresh();
    ha_cmd_set_bridge(7, 3);
    static ha_waiter_t w[HA_CMD_TABLE + 1];
    ha_cmd_t c = cmd_of("volume_up", HA_ACT_TAP, 0);
    for (int i = 0; i < HA_CMD_TABLE; i++) {
        CHECK(ha_cmd_send(&c, &w[i]) == HA_SENT);
        s_now += 1;
    }
    CHECK(ha_cmd_pending() == HA_CMD_TABLE);
    for (int i = 0; i < HA_CMD_TABLE; i++) CHECK(ha_waiter_check(&w[i]) == 0);
    /* the 33rd: the oldest is answered 504 and its place taken */
    CHECK(ha_cmd_send(&c, &w[HA_CMD_TABLE]) == HA_SENT);
    CHECK(ha_waiter_check(&w[0]) == 504);
    for (int i = 1; i <= HA_CMD_TABLE; i++) CHECK(ha_waiter_check(&w[i]) == 0);
    CHECK(ha_cmd_pending() == HA_CMD_TABLE);
    /* the dropped one's result is ignored; the others still get theirs */
    char id[32];
    sent_id(0, id, sizeof(id));
    CHECK(result(id, 1, NULL, 7, 3) == 0);
    sent_id(1, id, sizeof(id));
    CHECK(result(id, 1, NULL, 7, 3) == 1);
    CHECK(ha_waiter_check(&w[1]) == 200);
    /* all ids unique among those sent */
    for (int i = 0; i <= HA_CMD_TABLE; i++) {
        char a[32];
        sent_id(i, a, sizeof(a));
        CHECK(id_ok(a));
        for (int k = i + 1; k <= HA_CMD_TABLE; k++) {
            char b[32];
            sent_id(k, b, sizeof(b));
            CHECK(strcmp(a, b) != 0);
        }
    }
    printf("  PASS table of %d: the oldest answered 504 when full\n", HA_CMD_TABLE);
}

static void test_unique_id(void) {
    fresh();
    ha_cmd_set_bridge(7, 3);
    ha_cmd_t c = cmd_of("volume_up", HA_ACT_TAP, 0);
    /* the random bytes give the same id twice: the second send draws again */
    s_zero_calls = 2;
    CHECK(ha_cmd_send(&c, NULL) == HA_SENT);
    CHECK(ha_cmd_send(&c, NULL) == HA_SENT);
    char a[32], b[32];
    sent_id(0, a, sizeof(a));
    sent_id(1, b, sizeof(b));
    CHECK(strcmp(a, "000000000000") == 0);
    CHECK(strcmp(a, b) != 0);
    /* once the first has its result its id may come again */
    CHECK(result(a, 1, NULL, 7, 3) == 1);
    s_zero_calls = 1;
    CHECK(ha_cmd_send(&c, NULL) == HA_SENT);
    sent_id(2, b, sizeof(b));
    CHECK(strcmp(b, "000000000000") == 0);
    printf("  PASS requestId unique among the waiting commands\n");
}

static void test_bridge_change(void) {
    fresh();
    ha_cmd_set_bridge(7, 3);
    ha_waiter_t w1, w2;
    ha_cmd_t c = cmd_of("volume_up", HA_ACT_TAP, 0);
    CHECK(ha_cmd_send(&c, &w1) == HA_SENT);
    ha_cmd_t h = cmd_of("volume_up", HA_ACT_PRESS, 1);
    CHECK(ha_cmd_send(&h, &w2) == HA_SENT);
    CHECK(ha_cmd_holds() == 1);
    /* the same connection again: nothing changes */
    ha_cmd_set_bridge(7, 3);
    CHECK(ha_waiter_check(&w1) == 0 && ha_cmd_pending() == 2 && ha_cmd_holds() == 1);
    /* a new generation of the same fd (another connection): 503 for all, the holds forgotten */
    ha_cmd_set_bridge(7, 4);
    CHECK(ha_waiter_check(&w1) == 503 && ha_waiter_check(&w2) == 503);
    CHECK(strcmp(w1.error, "Home Assistant not connected") == 0);
    CHECK(ha_cmd_pending() == 0 && ha_cmd_holds() == 0);
    /* the bridge leaves: the same */
    CHECK(ha_cmd_send(&c, &w1) == HA_SENT);
    ha_cmd_set_bridge(-1, 9);
    CHECK(ha_waiter_check(&w1) == 503);
    CHECK(!ha_cmd_connected());
    CHECK(ha_cmd_send(&c, &w1) == HA_NO_BRIDGE);
    printf("  PASS bridge closed or replaced: every waiting command 503\n");
}

static void test_send_fails(void) {
    fresh();
    ha_cmd_set_bridge(7, 3);
    s_send_fail = 1;
    ha_waiter_t w;
    ha_cmd_t c = cmd_of("volume_up", HA_ACT_TAP, 0);
    CHECK(ha_cmd_send(&c, &w) == HA_NO_BRIDGE);
    CHECK(ha_waiter_check(&w) == 503);
    CHECK(ha_cmd_pending() == 0);
    printf("  PASS a frame that cannot be sent: 503\n");
}

static void test_rest_waiters(void) {
    fresh();
    for (int i = 0; i < HA_CMD_REST_WAITERS; i++) CHECK(ha_cmd_rest_take() == 1);
    CHECK(ha_cmd_rest_take() == 0);
    CHECK(ha_cmd_rest_take() == 0);
    ha_cmd_rest_give();
    CHECK(ha_cmd_rest_take() == 1);
    CHECK(ha_cmd_rest_take() == 0);
    for (int i = 0; i < HA_CMD_REST_WAITERS; i++) ha_cmd_rest_give();
    ha_cmd_rest_give(); /* one too many: no negative count */
    for (int i = 0; i < HA_CMD_REST_WAITERS; i++) CHECK(ha_cmd_rest_take() == 1);
    CHECK(ha_cmd_rest_take() == 0);
    printf("  PASS at most %d REST requests wait\n", HA_CMD_REST_WAITERS);
}

static void test_waiter_drop(void) {
    fresh();
    ha_cmd_set_bridge(7, 3);
    ha_waiter_t w;
    ha_cmd_t c = cmd_of("volume_up", HA_ACT_TAP, 0);
    CHECK(ha_cmd_send(&c, &w) == HA_SENT);
    ha_waiter_drop(&w);
    memset(&w, 0x5a, sizeof(w)); /* its memory reused */
    char id[32];
    sent_id(0, id, sizeof(id));
    CHECK(result(id, 1, NULL, 7, 3) == 1); /* the entry still took it */
    CHECK(w.done == 0x5a5a5a5a);           /* and did not write to the dropped waiter */
    printf("  PASS a dropped waiter is not written to\n");
}

static void test_holds(void) {
    fresh();
    ha_cmd_set_bridge(7, 3);
    ha_cmd_t press = cmd_of("volume_up", HA_ACT_PRESS, 1);
    ha_cmd_t hold = cmd_of("volume_up", HA_ACT_REPEAT, 1);
    ha_cmd_t rel = cmd_of("volume_up", HA_ACT_RELEASE, 1);
    char id[32];

    CHECK(ha_cmd_send(&press, NULL) == HA_SENT);
    CHECK(ha_cmd_holds() == 1 && sent_count() == 1);
    /* the previous command has no result: no new one, even after 300 ms */
    s_now += 100;
    CHECK(ha_cmd_send(&hold, NULL) == HA_SKIPPED);
    s_now += 250;
    CHECK(ha_cmd_send(&hold, NULL) == HA_SKIPPED);
    sent_id(0, id, sizeof(id));
    CHECK(result(id, 1, NULL, 7, 3) == 1);
    CHECK(ha_cmd_send(&hold, NULL) == HA_SENT); /* 350 ms, result in */
    CHECK(sent_count() == 2);
    /* the result comes at once, but 300 ms have not passed */
    sent_id(1, id, sizeof(id));
    CHECK(result(id, 1, NULL, 7, 3) == 1);
    s_now += HA_HOLD_INTERVAL_MS - 1;
    CHECK(ha_cmd_send(&hold, NULL) == HA_SKIPPED);
    s_now += 1;
    CHECK(ha_cmd_send(&hold, NULL) == HA_SENT);
    CHECK(sent_count() == 3);
    /* no result, but its 2 s are over: the hold may send again */
    s_now += HA_CMD_TIMEOUT_MS;
    CHECK(ha_cmd_send(&hold, NULL) == HA_SENT);
    CHECK(sent_count() == 4);
    /* release: nothing sent, the held key is over */
    CHECK(ha_cmd_send(&rel, NULL) == HA_SKIPPED);
    CHECK(sent_count() == 4 && ha_cmd_holds() == 0);

    /* a hold of a command that is not a step: nothing; its press is a tap */
    ha_cmd_t press2 = cmd_of("power", HA_ACT_PRESS, 0);
    ha_cmd_t hold2 = cmd_of("power", HA_ACT_REPEAT, 0);
    CHECK(ha_cmd_send(&press2, NULL) == HA_SENT);
    CHECK(ha_cmd_holds() == 0);
    s_now += 1000;
    CHECK(ha_cmd_send(&hold2, NULL) == HA_SKIPPED);
    CHECK(sent_count() == 5);

    /* a hold whose press was lost counts as the press */
    s_now += 5000;
    ha_cmd_expire();
    CHECK(ha_cmd_send(&hold, NULL) == HA_SENT);
    CHECK(ha_cmd_holds() == 1);
    CHECK(ha_cmd_send(&hold, NULL) == HA_SKIPPED);
    CHECK(ha_cmd_send(&rel, NULL) == HA_SKIPPED);

    /* the same key held from two remotes (slots) or two origins: each on its own */
    ha_cmd_t a = cmd_of("volume_up", HA_ACT_PRESS, 1);
    a.origin = HA_ORIGIN_REMOTE;
    a.slot = 1;
    ha_cmd_t b = a;
    b.slot = 2;
    ha_cmd_t m = a;
    m.origin = HA_ORIGIN_MQTT;
    m.slot = 0;
    CHECK(ha_cmd_send(&a, NULL) == HA_SENT);
    CHECK(ha_cmd_send(&b, NULL) == HA_SENT);
    CHECK(ha_cmd_send(&m, NULL) == HA_SENT);
    CHECK(ha_cmd_holds() == 3);
    a.action = HA_ACT_RELEASE;
    CHECK(ha_cmd_send(&a, NULL) == HA_SKIPPED);
    CHECK(ha_cmd_holds() == 2);
    b.action = HA_ACT_REPEAT;
    CHECK(ha_cmd_send(&b, NULL) == HA_SKIPPED); /* slot 2's own press still waits */

    /* more held keys than HA_HOLDS_MAX: the oldest are forgotten */
    fresh();
    ha_cmd_set_bridge(7, 3);
    for (int i = 0; i < HA_HOLDS_MAX + 4; i++) {
        char key[16];
        snprintf(key, sizeof(key), "k%d", i);
        ha_cmd_t p = cmd_of(key, HA_ACT_PRESS, 1);
        CHECK(ha_cmd_send(&p, NULL) == HA_SENT);
        char rid[32];
        sent_id(i, rid, sizeof(rid));
        CHECK(result(rid, 1, NULL, 7, 3) == 1);
    }
    CHECK(ha_cmd_holds() == HA_HOLDS_MAX);
    printf("  PASS held keys: one in flight, at most every %d ms, nothing on release\n", HA_HOLD_INTERVAL_MS);
}

/* ---- threads: REST waiters against a responder (TSan) ---- */
#define T_WORKERS 8
#define T_EACH 25
static int s_stop; /* __atomic: the responder reads it */

static void *responder(void *arg) {
    (void)arg;
    int next = 0;
    while (!__atomic_load_n(&s_stop, __ATOMIC_ACQUIRE)) {
        int n = sent_count();
        while (next < n) {
            char id[32];
            sent_id(next, id, sizeof(id));
            result(id, (next % 5) != 0, (next % 5) ? NULL : "nope", 7, 3);
            next++;
        }
        if (next >= SENT_MAX / 2) {
            /* keep the list short, once every frame in it is answered */
            pthread_mutex_lock(&s_sent_lock);
            if (next == s_sent_n) {
                for (int i = 0; i < s_sent_n; i++) free(s_sent[i]);
                s_sent_n = 0;
                next = 0;
            }
            pthread_mutex_unlock(&s_sent_lock);
        }
        usleep(200);
    }
    return NULL;
}

static int s_codes[T_WORKERS][4];

static void *worker(void *arg) {
    int me = (int)(long)arg;
    for (int i = 0; i < T_EACH; i++) {
        while (!ha_cmd_rest_take()) usleep(100);
        ha_waiter_t w;
        ha_cmd_t c = cmd_of("volume_up", HA_ACT_TAP, 0);
        int rc = ha_cmd_send(&c, &w);
        int code = rc == HA_SENT ? ha_cmd_wait(&w) : 503;
        ha_waiter_drop(&w);
        ha_cmd_rest_give();
        s_codes[me][code == 200 ? 0 : code == 502 ? 1 : code == 504 ? 2 : 3]++;
    }
    return NULL;
}

static void test_threads(void) {
    ha_cmd_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.send = fake_send; /* the real clock, sleep and random bytes */
    ha_cmd_set_hooks(&h);
    ha_cmd_reset();
    sent_clear();
    s_send_fail = 0;
    ha_cmd_set_bridge(7, 3);
    __atomic_store_n(&s_stop, 0, __ATOMIC_RELEASE);
    pthread_t r, t[T_WORKERS];
    pthread_create(&r, NULL, responder, NULL);
    for (long i = 0; i < T_WORKERS; i++) pthread_create(&t[i], NULL, worker, (void *)i);
    for (int i = 0; i < T_WORKERS; i++) pthread_join(t[i], NULL);
    __atomic_store_n(&s_stop, 1, __ATOMIC_RELEASE);
    pthread_join(r, NULL);
    int ok = 0, failed = 0, other = 0;
    for (int i = 0; i < T_WORKERS; i++) {
        ok += s_codes[i][0];
        failed += s_codes[i][1];
        other += s_codes[i][2] + s_codes[i][3];
    }
    CHECK(ok + failed == T_WORKERS * T_EACH);
    CHECK(other == 0);
    CHECK(failed > 0 && ok > 0);
    CHECK(ha_cmd_pending() == 0);
    /* every REST place given back */
    for (int i = 0; i < HA_CMD_REST_WAITERS; i++) CHECK(ha_cmd_rest_take() == 1);
    CHECK(ha_cmd_rest_take() == 0);
    sent_clear();
    printf("  PASS %d REST waiters on %d threads against a responder thread\n", T_WORKERS * T_EACH, T_WORKERS);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[*] HA command channel (ha_command.c)\n");
    test_origin_names();
    test_no_bridge();
    test_message();
    test_results();
    test_timeout();
    test_table_full();
    test_unique_id();
    test_bridge_change();
    test_send_fails();
    test_rest_waiters();
    test_waiter_drop();
    test_holds();
    test_threads();
    printf("[+] HA command channel: all checks passed\n");
    return 0;
}
