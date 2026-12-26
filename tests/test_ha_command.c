/* Home Assistant commands (payload/source/ha_command.c, docs/API.md 12.4) through their hooks:
 * the ha_command frame (requestId, value, origin, slot), the results (ok, error, unknown, from
 * another connection, a second answer, after the 2 s limit), the table of 32 (the oldest answered
 * 504), a bridge that left (503 at once), the REST waiters (4, a fifth refused), held step keys
 * (one in flight, at most every 300 ms, a release sends nothing), a frame the connection does not
 * take, the dry run, when the plugins' command_sent goes out, and the command classes of design
 * section 6. The clock is a fake. Links with cJSON and device_command only. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cJSON.h"
#include "device_command.h"
#include "ha_command.h"
#include "hub_events.h"
#include "hw_action.h"

__thread ha_send_ctx_t *g_ha_ctx;
void hub_events_emit(hub_event_type_t type, cJSON *payload) { (void)type; cJSON_Delete(payload); }

static int g_fail;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); g_fail = 1; } } while (0)

/* ---- fakes ------------------------------------------------------------------------------- */

static int g_bridge_fd = 5;
static unsigned int g_bridge_gen = 7;
static int g_connected = 1;
static int g_send_fails;
static int g_simulate;
static int g_closed;
static int g_frames;
static char g_last[2048];
static volatile uint64_t g_now = 100000;
static pthread_mutex_t g_clock_lock = PTHREAD_MUTEX_INITIALIZER;

static int f_bridge(int *fd, unsigned int *gen) {
    if (!g_connected) return 0;
    *fd = g_bridge_fd;
    *gen = g_bridge_gen;
    return 1;
}
static int g_leave_in_send; /* the bridge leaves on another thread between the table and the send */
static int f_send(int fd, unsigned int gen, const char *text) {
    if (g_leave_in_send) {
        g_connected = 0;
        ha_command_bridge_changed();
        return -1;
    }
    if (g_send_fails || fd != g_bridge_fd || gen != g_bridge_gen) return -1;
    g_frames++;
    snprintf(g_last, sizeof(g_last), "%s", text);
    return 0;
}
static void f_close(int fd, unsigned int gen) {
    (void)fd;
    (void)gen;
    g_closed++;
}
static uint64_t f_now(void) {
    pthread_mutex_lock(&g_clock_lock);
    uint64_t n = g_now;
    pthread_mutex_unlock(&g_clock_lock);
    return n;
}
static void advance(uint64_t ms) {
    pthread_mutex_lock(&g_clock_lock);
    g_now += ms;
    pthread_mutex_unlock(&g_clock_lock);
}
static long f_wall(void) { return 1764770000; }
static void f_random(uint8_t *b, size_t n) { memset(b, 0x5a, n); }
static int f_simulate(void) { return g_simulate; }


/* the reply of a WebSocket or MQTT sender */
typedef struct { int calls; int code; char err[160]; } reply_t;
static void f_done(void *arg, int code, const char *error) {
    reply_t *r = (reply_t *)arg;
    r->calls++;
    r->code = code;
    snprintf(r->err, sizeof(r->err), "%s", error ? error : "");
}

static void setup(void) {
    ha_command_reset();
    ha_command_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.bridge = f_bridge;
    h.send = f_send;
    h.close = f_close;
    h.now_ms = f_now;
    h.wall = f_wall;
    h.random = f_random;
    h.simulate = f_simulate;
    ha_command_set_hooks(&h);
    g_connected = 1;
    g_send_fails = 0;
    g_leave_in_send = 0;
    g_simulate = 0;
    g_closed = 0;
    g_frames = 0;
    g_last[0] = '\0';
    g_bridge_gen = 7;
}

static ha_cmd_t mk(const char *kind, const char *cls) {
    ha_cmd_t c;
    memset(&c, 0, sizeof(c));
    snprintf(c.device, sizeof(c.device), "21");
    snprintf(c.device_key, sizeof(c.device_key), "3f2a9c41d0b84e6f8a1b2c3d4e5f6071");
    snprintf(c.device_name, sizeof(c.device_name), "Living lights");
    snprintf(c.command, sizeof(c.command), "Brightness");
    snprintf(c.command_key, sizeof(c.command_key), "brightness");
    snprintf(c.kind, sizeof(c.kind), "%s", kind);
    snprintf(c.cls, sizeof(c.cls), "%s", cls);
    return c;
}

static cJSON *last_frame(void) {
    return cJSON_Parse(g_last);
}

/* the result the integration sends for the last frame */
static void answer_last(int ok, const char *error, int fd, unsigned int gen) {
    cJSON *f = last_frame();
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "requestId"));
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "action", "ha_command_result");
    cJSON_AddStringToObject(r, "requestId", id ? id : "");
    cJSON_AddBoolToObject(r, "ok", ok);
    if (error) cJSON_AddStringToObject(r, "error", error);
    ha_command_result(r, fd, gen);
    cJSON_Delete(r);
    cJSON_Delete(f);
}

static int send_with(const ha_cmd_t *c, int action, ha_send_ctx_t *ctx) {
    ha_send_ctx_t *prev = ha_ctx_push(ctx);
    int rc = ha_command_send(c, action);
    ha_ctx_pop(prev);
    return rc;
}

/* ---- tests ------------------------------------------------------------------------------- */

static void test_frame(void) {
    setup();
    ha_cmd_t c = mk("slider", "action");
    c.has_value = 1;
    c.num = 0.6;
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_REMOTE);
    ctx.slot = 1;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    cJSON *f = last_frame();
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "requestId"));
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "type")), "ha_command") == 0);
    CHECK(id && strlen(id) >= 8 && strlen(id) <= 16);
    CHECK(cJSON_GetObjectItemCaseSensitive(f, "seq") == NULL); /* not a bus event */
    CHECK(cJSON_GetObjectItemCaseSensitive(f, "ts")->valuedouble == 1764770000);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "device")), "21") == 0);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "deviceKey")), "3f2a9c41d0b84e6f8a1b2c3d4e5f6071") == 0);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "command")), "Brightness") == 0);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "commandKey")), "brightness") == 0);
    CHECK(cJSON_GetObjectItemCaseSensitive(f, "value")->valuedouble == 0.6);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "origin")), "remote") == 0);
    CHECK(cJSON_GetObjectItemCaseSensitive(f, "slot")->valueint == 1);
    cJSON_Delete(f);
    CHECK(ha_command_waiting() == 1); /* a remote key waits for nothing, the table still keeps its id */
    CHECK(ctx.waiting == 0);

    /* a select: the option as a string; an api send: no slot; a button: no value */
    ha_cmd_t s = mk("select", "input");
    s.has_value = 1;
    snprintf(s.str, sizeof(s.str), "HDMI 2");
    ha_ctx_init(&ctx, HA_ORIGIN_API);
    ctx.slot = 3;
    CHECK(send_with(&s, HW_BTN_ACTION_TAP, &ctx) == 0);
    f = last_frame();
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "value")), "HDMI 2") == 0);
    CHECK(cJSON_GetObjectItemCaseSensitive(f, "slot") == NULL);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "origin")), "api") == 0);
    cJSON_Delete(f);
    ha_cmd_t b = mk("button", "action");
    CHECK(ha_command_send(&b, HW_BTN_ACTION_TAP) == 0); /* no context: api */
    f = last_frame();
    CHECK(cJSON_GetObjectItemCaseSensitive(f, "value") == NULL);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "origin")), "api") == 0);
    cJSON_Delete(f);

    /* every origin by name */
    CHECK(strcmp(ha_origin_name(HA_ORIGIN_BT_REMOTE), "bt_remote") == 0);
    CHECK(strcmp(ha_origin_name(HA_ORIGIN_ACTIVITY), "activity") == 0);
    CHECK(strcmp(ha_origin_name(HA_ORIGIN_REPAIR), "repair") == 0);
    CHECK(strcmp(ha_origin_name(HA_ORIGIN_MQTT), "mqtt") == 0);
    CHECK(ha_origin_from_name("remote") == HA_ORIGIN_REMOTE);
    CHECK(ha_origin_from_name("bt_remote") == HA_ORIGIN_BT_REMOTE);
    CHECK(ha_origin_from_name("activity") == HA_ORIGIN_API); /* only the two Hub processes name one */
}

static double last_number(const char *key) {
    cJSON *f = last_frame();
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(f, key);
    double v = cJSON_IsNumber(j) ? j->valuedouble : 0;
    cJSON_Delete(f);
    return v;
}

/* "by": a slider changed by a step. A held key goes on with it, a thermostat's target does not. */
static void test_by(void) {
    setup();
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_REMOTE);
    ctx.slot = 1;
    ha_cmd_t c = mk("slider", "action");
    c.has_by = c.by_repeats = 1;
    c.by = -2.5;
    CHECK(send_with(&c, HW_BTN_ACTION_PRESS, &ctx) == 0 && g_frames == 1);
    CHECK(last_number("by") == -2.5 && !strstr(g_last, "\"value\""));
    /* a hold beat comes without the number: the held key keeps the press's, one at a time */
    ha_cmd_t beat = mk("slider", "action");
    advance(300);
    CHECK(send_with(&beat, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == 1);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(send_with(&beat, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == 2 && last_number("by") == -2.5);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    advance(HA_CMD_STEP_MS - 1);
    CHECK(send_with(&beat, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == 2);
    advance(1);
    CHECK(send_with(&beat, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == 3);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(send_with(&beat, HW_BTN_ACTION_RELEASE, &ctx) == 0);
    advance(300);
    CHECK(send_with(&beat, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == 3);

    /* one that does not repeat, also after a press that did */
    c.by_repeats = 0;
    c.by = 1;
    CHECK(send_with(&c, HW_BTN_ACTION_PRESS, &ctx) == 0 && g_frames == 4 && last_number("by") == 1);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    advance(1000);
    CHECK(send_with(&beat, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == 4);
    /* a fixed value on the same key does not repeat either */
    c.has_by = 0;
    c.has_value = 1;
    c.num = 0.4;
    CHECK(send_with(&c, HW_BTN_ACTION_PRESS, &ctx) == 0 && g_frames == 5);
    CHECK(last_number("value") == 0.4 && !strstr(g_last, "\"by\""));
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    advance(1000);
    CHECK(send_with(&beat, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == 5);
    CHECK(send_with(&beat, HW_BTN_ACTION_RELEASE, &ctx) == 0);

    /* "+" and "-" of one slider held together are two keys: each beat and release is its own */
    ha_cmd_t up = mk("slider", "action"), down = mk("slider", "action");
    up.has_by = up.by_repeats = down.has_by = down.by_repeats = 1;
    up.by = 5;
    down.by = -5;
    CHECK(send_with(&up, HW_BTN_ACTION_PRESS, &ctx) == 0 && last_number("by") == 5);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(send_with(&down, HW_BTN_ACTION_PRESS, &ctx) == 0 && last_number("by") == -5);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    advance(300);
    CHECK(send_with(&up, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == 8 && last_number("by") == 5);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(send_with(&up, HW_BTN_ACTION_RELEASE, &ctx) == 0);
    advance(300);
    CHECK(send_with(&up, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == 8);
    CHECK(send_with(&down, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == 9 && last_number("by") == -5);
}

static uint64_t g_xs = 88172645463325252ULL;
static void f_random_xs(uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        g_xs ^= g_xs << 13;
        g_xs ^= g_xs >> 7;
        g_xs ^= g_xs << 17;
        b[i] = (uint8_t)g_xs;
    }
}

static void test_unique_ids(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    /* a source that always gives the same bytes: the waiting ids still all differ */
    char waiting[HA_CMD_TABLE_MAX][17];
    int wdup = 0;
    for (int i = 0; i < HA_CMD_TABLE_MAX; i++) {
        CHECK(ha_command_send(&c, HW_BTN_ACTION_TAP) == 0);
        cJSON *f = last_frame();
        snprintf(waiting[i], sizeof(waiting[i]), "%s", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "requestId")));
        cJSON_Delete(f);
        for (int j = 0; j < i; j++)
            if (strcmp(waiting[i], waiting[j]) == 0) wdup = 1;
    }
    CHECK(!wdup);
    setup();
    ha_command_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.bridge = f_bridge;
    h.send = f_send;
    h.now_ms = f_now;
    h.wall = f_wall;
    h.random = f_random_xs;
    ha_command_set_hooks(&h);
    char seen[200][17];
    int dup = 0;
    for (int i = 0; i < 200; i++) {
        CHECK(ha_command_send(&c, HW_BTN_ACTION_TAP) == 0);
        cJSON *f = last_frame();
        snprintf(seen[i], sizeof(seen[i]), "%s", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "requestId")));
        cJSON_Delete(f);
        for (int j = 0; j < i; j++)
            if (strcmp(seen[i], seen[j]) == 0) dup = 1;
        CHECK(strlen(seen[i]) == 16);
    }
    CHECK(!dup);
}

static void test_results(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    reply_t r = {0};
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_API);
    ctx.wait = HA_WAIT_CALLBACK;
    ctx.done = f_done;
    ctx.done_arg = &r;

    /* ok */
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0 && ctx.waiting == 1);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(r.calls == 1 && r.code == 200);
    CHECK(ha_command_waiting() == 0);
    /* a second answer for the same requestId is ignored */
    answer_last(0, "late", g_bridge_fd, g_bridge_gen);
    CHECK(r.calls == 1);

    /* the integration's error: 502 with its text */
    memset(&r, 0, sizeof(r));
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    answer_last(0, "Entity light.living is unavailable", g_bridge_fd, g_bridge_gen);
    CHECK(r.calls == 1 && r.code == 502 && strcmp(r.err, "Entity light.living is unavailable") == 0);

    /* a result from another connection, or for an unknown requestId: ignored, still waiting */
    memset(&r, 0, sizeof(r));
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    answer_last(1, NULL, 9, 1);
    CHECK(r.calls == 0 && ha_command_waiting() == 1);
    cJSON *u = cJSON_Parse("{\"action\":\"ha_command_result\",\"requestId\":\"00000000\",\"ok\":true}");
    ha_command_result(u, g_bridge_fd, g_bridge_gen);
    cJSON_Delete(u);
    CHECK(r.calls == 0 && ha_command_waiting() == 1);

    /* no answer in 2 s: 504 at the tick; an answer after that is ignored */
    advance(1999);
    ha_command_tick();
    CHECK(r.calls == 0);
    advance(1);
    ha_command_tick();
    CHECK(r.calls == 1 && r.code == 504 && strcmp(r.err, "Home Assistant did not answer") == 0);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(r.calls == 1);

    /* an answer that comes after the 2 s but before the tick saw them: 504, not ok */
    memset(&r, 0, sizeof(r));
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    advance(2000);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(r.calls == 1 && r.code == 504);

    /* a press is answered at once (it does not wait), a release sends nothing */
    memset(&r, 0, sizeof(r));
    int frames = g_frames;
    CHECK(send_with(&c, HW_BTN_ACTION_PRESS, &ctx) == 0 && ctx.waiting == 0 && g_frames == frames + 1);
    CHECK(send_with(&c, HW_BTN_ACTION_RELEASE, &ctx) == 0 && g_frames == frames + 1);
}

static void test_table_full(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    reply_t first = {0}, other = {0};
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_API);
    ctx.wait = HA_WAIT_CALLBACK;
    ctx.done = f_done;
    ctx.done_arg = &first;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    ctx.done_arg = &other;
    for (int i = 1; i < HA_CMD_TABLE_MAX; i++) {
        advance(10);
        CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    }
    CHECK(ha_command_waiting() == HA_CMD_TABLE_MAX && first.calls == 0);
    /* the 33rd: the oldest is dropped as if its 2 s were over */
    advance(10);
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    ha_command_tick();
    CHECK(first.calls == 1 && first.code == 504);
    CHECK(other.calls == 0 && ha_command_waiting() == HA_CMD_TABLE_MAX);
}

static void test_bridge_left(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    reply_t r = {0};
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_MQTT);
    ctx.wait = HA_WAIT_CALLBACK;
    ctx.done = f_done;
    ctx.done_arg = &r;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    /* the bridge's connection closes: the waiting commands are answered 503 at once */
    g_connected = 0;
    ha_command_bridge_changed();
    ha_command_tick();
    CHECK(r.calls == 2 && r.code == 503 && strcmp(r.err, "Home Assistant not connected") == 0);
    CHECK(ha_command_waiting() == 0);
    /* and every later send: nothing goes out */
    int frames = g_frames;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == HA_CMD_NO_BRIDGE && g_frames == frames);
    CHECK(!ha_command_bridge_connected());

    /* another connection of the same instance takes the place: the old one's commands go 503 */
    g_connected = 1;
    memset(&r, 0, sizeof(r));
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    g_bridge_gen = 8;
    ha_command_bridge_changed();
    ha_command_tick();
    CHECK(r.calls == 1 && r.code == 503);
    /* the tick alone notices it too (a change the listener did not report) */
    memset(&r, 0, sizeof(r));
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    g_bridge_gen = 9;
    ha_command_tick();
    CHECK(r.calls == 1 && r.code == 503);
}

typedef struct { int waiter; int code; char err[160]; } wait_arg_t;
static void *wait_thread(void *arg) {
    wait_arg_t *w = (wait_arg_t *)arg;
    w->code = ha_command_wait(w->waiter, w->err, sizeof(w->err));
    return NULL;
}

static void test_rest_waiters(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    ha_send_ctx_t ctx[HA_CMD_REST_WAITERS + 1];
    for (int i = 0; i <= HA_CMD_REST_WAITERS; i++) {
        ha_ctx_init(&ctx[i], HA_ORIGIN_API);
        ctx[i].wait = HA_WAIT_REST;
    }
    for (int i = 0; i < HA_CMD_REST_WAITERS; i++) {
        CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx[i]) == 0 && ctx[i].waiting == 1 && ctx[i].waiter >= 0);
    }
    CHECK(ha_command_rest_waiters() == HA_CMD_REST_WAITERS);
    /* the fifth: refused at once, nothing sent */
    int frames = g_frames;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx[HA_CMD_REST_WAITERS]) == HA_CMD_TOO_MANY_WAITING);
    CHECK(g_frames == frames && ctx[HA_CMD_REST_WAITERS].waiting == 0);
    /* a live press does not wait: it goes out */
    CHECK(send_with(&c, HW_BTN_ACTION_PRESS, &ctx[HA_CMD_REST_WAITERS]) == 0 && g_frames == frames + 1);

    /* the four waiters end when the bridge leaves (503), and the places are free again */
    wait_arg_t w[HA_CMD_REST_WAITERS];
    pthread_t th[HA_CMD_REST_WAITERS];
    for (int i = 0; i < HA_CMD_REST_WAITERS; i++) {
        w[i].waiter = ctx[i].waiter;
        w[i].code = 0;
        pthread_create(&th[i], NULL, wait_thread, &w[i]);
    }
    usleep(20000);
    g_connected = 0;
    ha_command_bridge_changed();
    for (int i = 0; i < HA_CMD_REST_WAITERS; i++) {
        pthread_join(th[i], NULL);
        CHECK(w[i].code == 503);
    }
    CHECK(ha_command_rest_waiters() == 0);
    g_connected = 1;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx[HA_CMD_REST_WAITERS]) == 0 && ctx[HA_CMD_REST_WAITERS].waiting == 1);
    wait_arg_t last = {ctx[HA_CMD_REST_WAITERS].waiter, 0, ""};
    pthread_t lt;
    pthread_create(&lt, NULL, wait_thread, &last);
    usleep(20000);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    pthread_join(lt, NULL);
    CHECK(last.code == 200);
}

/* the REST waiter for real: one send, a thread waits, the result or the 2 s end it */
static void test_rest_wait(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_API);
    ctx.wait = HA_WAIT_REST;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0 && ctx.waiting == 1);
    wait_arg_t w = {ctx.waiter, 0, ""};
    pthread_t th;
    pthread_create(&th, NULL, wait_thread, &w);
    usleep(20000);
    answer_last(0, "value out of range", g_bridge_fd, g_bridge_gen);
    pthread_join(th, NULL);
    CHECK(w.code == 502 && strcmp(w.err, "value out of range") == 0);
    CHECK(ha_command_rest_waiters() == 0);

    /* no answer: the waiter ends by itself at the 2 s */
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0 && ctx.waiting == 1);
    w.waiter = ctx.waiter;
    w.code = 0;
    pthread_create(&th, NULL, wait_thread, &w);
    usleep(20000);
    advance(2000);
    pthread_join(th, NULL);
    CHECK(w.code == 504);
    CHECK(ha_command_waiting() == 0 && ha_command_rest_waiters() == 0);

    /* the bridge leaves while it waits: 503 */
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0 && ctx.waiting == 1);
    w.waiter = ctx.waiter;
    w.code = 0;
    pthread_create(&th, NULL, wait_thread, &w);
    usleep(20000);
    g_connected = 0;
    ha_command_bridge_changed();
    pthread_join(th, NULL);
    CHECK(w.code == 503);
}

static void test_held_keys(void) {
    setup();
    ha_cmd_t up = mk("button", "step");
    snprintf(up.command, sizeof(up.command), "BrightnessUp");
    snprintf(up.command_key, sizeof(up.command_key), "bright_up");
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_REMOTE);
    ctx.slot = 1;
    int f0 = g_frames;
    CHECK(send_with(&up, HW_BTN_ACTION_PRESS, &ctx) == 0 && g_frames == f0 + 1);
    /* holds while the first is in flight: nothing (at most one in flight) */
    advance(300);
    CHECK(send_with(&up, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 1);
    /* its result comes: the next hold sends */
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(send_with(&up, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 2);
    /* answered at once, but 300 ms have not passed: nothing */
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    advance(100);
    CHECK(send_with(&up, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 2);
    advance(197); /* a beat 3 ms early (300 ms beats with jitter) still sends */
    CHECK(send_with(&up, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 3);
    advance(3);
    /* "device busy" is a result too: the next tick may go */
    answer_last(0, "device busy", g_bridge_fd, g_bridge_gen);
    advance(300);
    CHECK(send_with(&up, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 4);
    /* its 2 s are over without an answer: the next tick may go */
    advance(2000);
    ha_command_tick();
    CHECK(send_with(&up, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 5);
    /* the release sends nothing, and the key is over */
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(send_with(&up, HW_BTN_ACTION_RELEASE, &ctx) == 0 && g_frames == f0 + 5);
    /* a hold after the release, or with no press, has no held key: nothing */
    advance(600);
    CHECK(send_with(&up, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 5);
    ha_cmd_t other = up;
    snprintf(other.command_key, sizeof(other.command_key), "no_press");
    CHECK(send_with(&other, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 5);

    /* a hold of a command that is not a step sends nothing */
    ha_cmd_t sw = mk("switch", "power_toggle");
    CHECK(send_with(&sw, HW_BTN_ACTION_PRESS, &ctx) == 0 && g_frames == f0 + 6);
    advance(600);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(send_with(&sw, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 6);
    CHECK(send_with(&sw, HW_BTN_ACTION_RELEASE, &ctx) == 0 && g_frames == f0 + 6);

    /* two held keys are apart: one in flight does not stop the other */
    ha_cmd_t down = up;
    snprintf(down.command_key, sizeof(down.command_key), "bright_down");
    CHECK(send_with(&up, HW_BTN_ACTION_PRESS, &ctx) == 0);
    CHECK(send_with(&down, HW_BTN_ACTION_PRESS, &ctx) == 0 && g_frames == f0 + 8);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen); /* down's */
    advance(300);
    CHECK(send_with(&down, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 9);
    CHECK(send_with(&up, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 9); /* up's still waits */

    /* a slider with class step (the catalog takes it): every tick carries the press's value, as
     * a hold beat is not checked again and comes without one */
    ha_cmd_t dim = mk("slider", "step");
    snprintf(dim.command, sizeof(dim.command), "Dim");
    snprintf(dim.command_key, sizeof(dim.command_key), "dim");
    dim.has_value = 1;
    dim.num = 0.3;
    CHECK(send_with(&dim, HW_BTN_ACTION_PRESS, &ctx) == 0 && g_frames == f0 + 10);
    ha_cmd_t beat = dim;
    beat.has_value = 0;
    beat.num = 0;
    for (int k = 0; k < 2; k++) {
        answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
        advance(300);
        CHECK(send_with(&beat, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == f0 + 11 + k);
        cJSON *f = last_frame();
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(f, "value");
        CHECK(cJSON_IsNumber(v) && v->valuedouble == 0.3);
        cJSON_Delete(f);
    }
    /* a select too: the press's option */
    ha_cmd_t src = mk("select", "step");
    snprintf(src.command_key, sizeof(src.command_key), "src");
    src.has_value = 1;
    snprintf(src.str, sizeof(src.str), "HDMI 2");
    CHECK(send_with(&src, HW_BTN_ACTION_PRESS, &ctx) == 0);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    advance(300);
    ha_cmd_t sbeat = src;
    sbeat.has_value = 0;
    sbeat.str[0] = '\0';
    int fs = g_frames;
    CHECK(send_with(&sbeat, HW_BTN_ACTION_REPEAT, &ctx) == 0 && g_frames == fs + 1);
    cJSON *fsel = last_frame();
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(fsel, "value")) ?: "", "HDMI 2") == 0);
    cJSON_Delete(fsel);
}

static void test_send_fails_and_dry_run(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_API);
    ctx.wait = HA_WAIT_REST;
    g_send_fails = 1;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == HA_CMD_NO_BRIDGE);
    CHECK(ha_command_waiting() == 0 && ha_command_rest_waiters() == 0 && ctx.waiting == 0);
    /* the connection is closed by the main loop's tick, not by the sending thread */
    CHECK(g_closed == 0);
    ha_command_tick();
    CHECK(g_closed == 1);
    g_send_fails = 0;
    g_simulate = 1;
    int frames = g_frames;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0 && g_frames == frames && ctx.waiting == 0);
    /* simulated, still refused without a bridge */
    g_connected = 0;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == HA_CMD_NO_BRIDGE);
}

/* The plugins' command_sent (docs/PLUGINS.md): when the bridge has the command. A call that takes
 * longer than 1.5 s is answered "still running", a failure for device_command, and goes on (12.4). */
static int g_told;
static void f_told(cJSON *data) {
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "transport")), "ha") == 0);
    g_told++;
    cJSON_Delete(data);
}
static int f_wanted(void) { return 1; }

static int send_event(const ha_cmd_t *c) {
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_REMOTE);
    dcmd_begin(c->device, c->device_name, c->command, NULL, HW_BTN_ACTION_TAP);
    dcmd_set_transport("ha", NULL);
    int rc = send_with(c, HW_BTN_ACTION_TAP, &ctx);
    dcmd_end(rc == 0 ? DCMD_SENT : DCMD_FAILED, ""); /* as hw_action.c: nothing when the result comes later */
    return rc;
}

static void test_command_sent(void) {
    setup();
    dcmd_set_sent_listener(f_told, f_wanted);
    ha_cmd_t c = mk("button", "action");
    CHECK(send_event(&c) == 0 && g_told == 1); /* before the result */
    answer_last(0, "still running", 5, 7);
    CHECK(ha_command_waiting() == 0 && g_told == 1); /* and not again with it */
    CHECK(send_event(&c) == 0 && g_told == 2);
    answer_last(1, NULL, 5, 7);
    CHECK(g_told == 2);
    CHECK(send_event(&c) == 0 && g_told == 3);
    advance(2000);
    ha_command_tick(); /* no answer */
    CHECK(ha_command_waiting() == 0 && g_told == 3);
    g_send_fails = 1; /* the connection does not take it */
    CHECK(send_event(&c) == HA_CMD_NO_BRIDGE && g_told == 3);
    ha_command_tick();
    g_send_fails = 0;
    g_connected = 0;
    CHECK(send_event(&c) == HA_CMD_NO_BRIDGE && g_told == 3);
    g_connected = 1;
    g_leave_in_send = 1;
    send_event(&c);
    CHECK(g_told == 3);
    ha_command_tick();
    dcmd_set_sent_listener(NULL, NULL);
}

/* review of the branch, finding 1: the bridge leaves on another thread after the command is in
 * the table and before its frame is refused. The command is already answered (503): the caller
 * waits for that answer and does not answer (and free) itself. */
static void test_left_during_send(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    reply_t r = {0, 0, ""};
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_API);
    ctx.wait = HA_WAIT_CALLBACK;
    ctx.done = f_done;
    ctx.done_arg = &r;
    g_leave_in_send = 1;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0 && ctx.waiting == 1);
    g_leave_in_send = 0;
    ha_command_tick();
    CHECK(r.calls == 1 && r.code == 503);
    /* the same for a REST waiter: its answer is 503, the slot is freed by the wait */
    g_connected = 1;
    ha_send_ctx_t rc;
    ha_ctx_init(&rc, HA_ORIGIN_API);
    rc.wait = HA_WAIT_REST;
    g_leave_in_send = 1;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &rc) == 0 && rc.waiting == 1);
    g_leave_in_send = 0;
    char err[64];
    CHECK(ha_command_wait(rc.waiter, err, sizeof(err)) == 503 && ha_command_rest_waiters() == 0);
    /* nothing waits: refused as without a bridge */
    g_connected = 1;
    ha_send_ctx_t nc;
    ha_ctx_init(&nc, HA_ORIGIN_REMOTE);
    g_leave_in_send = 1;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &nc) == HA_CMD_NO_BRIDGE);
    g_leave_in_send = 0;
}

/* the integration's error goes into replies cut to whole UTF-8 characters, without control
 * characters */
static void test_error_text(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    reply_t r = {0, 0, ""};
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_API);
    ctx.wait = HA_WAIT_CALLBACK;
    ctx.done = f_done;
    ctx.done_arg = &r;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    char long_err[400] = "";
    for (int i = 0; i < 120; i++) strcat(long_err, "\xc3\xa9"); /* e acute, 2 bytes each */
    answer_last(0, long_err, g_bridge_fd, g_bridge_gen);
    ha_command_tick();
    size_t n = strlen(r.err);
    CHECK(r.calls == 1 && r.code == 502 && n > 0 && n % 2 == 0 && (unsigned char)r.err[n - 2] == 0xc3);
    r.calls = 0;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    answer_last(0, "line one\nline two", g_bridge_fd, g_bridge_gen);
    ha_command_tick();
    CHECK(r.calls == 1 && strcmp(r.err, "line one line two") == 0);
}

/* ---- no memory for the frame: nothing sent, the bridge's connection stays (smaller point 8) */
static int g_fail_alloc;
static void *f_malloc(size_t n) { return g_fail_alloc ? NULL : malloc(n); }
static void test_frame_no_memory(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    cJSON_Hooks hooks = {f_malloc, free};
    cJSON_InitHooks(&hooks);
    g_fail_alloc = 1;
    int f0 = g_frames;
    int rc = ha_command_send(&c, HW_BTN_ACTION_TAP);
    g_fail_alloc = 0;
    cJSON_InitHooks(NULL);
    ha_command_tick();
    CHECK(rc == HA_CMD_NO_BRIDGE && g_frames == f0 && ha_command_waiting() == 0);
    CHECK(g_closed == 0);
}

/* ---- the main loop busy (1.2 of the independent review): results wait in the bridge's socket */
static int g_pending;
static int f_pending(int fd) {
    (void)fd;
    return g_pending;
}
static void setup_main_loop(void) {
    setup();
    ha_command_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.bridge = f_bridge;
    h.send = f_send;
    h.close = f_close;
    h.now_ms = f_now;
    h.wall = f_wall;
    h.random = f_random;
    h.simulate = f_simulate;
    h.pending = f_pending;
    ha_command_set_hooks(&h);
    g_pending = 0;
}

static void test_busy_main_loop(void) {
    setup_main_loop();
    ha_cmd_t c = mk("button", "action");
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_API);
    ctx.wait = HA_WAIT_REST;
    /* the answer came in time but the main loop was busy past the 2 s: still unread in the
     * socket, so neither the waiter nor the tick ends it; read, it counts (200) */
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0 && ctx.waiting == 1);
    wait_arg_t w = {ctx.waiter, 0, ""};
    pthread_t th;
    pthread_create(&th, NULL, wait_thread, &w);
    usleep(20000);
    g_pending = 1;
    advance(3000);
    usleep(30000);
    ha_command_tick();
    usleep(30000);
    CHECK(w.code == 0 && ha_command_waiting() == 1);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    g_pending = 0;
    pthread_join(th, NULL);
    CHECK(w.code == 200);

    /* nothing unread after the 2 s: the tick ends it (504) */
    reply_t r = {0};
    ha_send_ctx_t cb;
    ha_ctx_init(&cb, HA_ORIGIN_API);
    cb.wait = HA_WAIT_CALLBACK;
    cb.done = f_done;
    cb.done_arg = &r;
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &cb) == 0);
    advance(1999);
    ha_command_tick();
    CHECK(r.calls == 0);
    advance(1);
    ha_command_tick();
    CHECK(r.calls == 1 && r.code == 504);

    /* bytes unread for ever (a bridge that floods): at the latest the cap ends it */
    memset(&r, 0, sizeof(r));
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &cb) == 0);
    g_pending = 1;
    advance(HA_CMD_TIMEOUT_MS + HA_CMD_LATE_CAP_MS - 1);
    ha_command_tick();
    CHECK(r.calls == 0);
    advance(1);
    ha_command_tick();
    CHECK(r.calls == 1 && r.code == 504);

    /* a REST waiter whose main loop never comes back ends at the cap by itself */
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0 && ctx.waiting == 1);
    w.waiter = ctx.waiter;
    w.code = 0;
    pthread_create(&th, NULL, wait_thread, &w);
    usleep(20000);
    advance(HA_CMD_TIMEOUT_MS + 10);
    usleep(30000);
    CHECK(w.code == 0);
    advance(HA_CMD_LATE_CAP_MS);
    pthread_join(th, NULL);
    CHECK(w.code == 504);
    g_pending = 0;
}

/* ---- requestIds: random bytes, never one that waits already (1.7) */
static uint8_t g_rand_next;
static void f_random_seq(uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)(g_rand_next + i);
    g_rand_next = (uint8_t)(g_rand_next + 0x10);
}
static void test_random_ids(void) {
    setup();
    ha_command_hooks_t h;
    memset(&h, 0, sizeof(h));
    h.bridge = f_bridge;
    h.send = f_send;
    h.now_ms = f_now;
    h.wall = f_wall;
    h.random = f_random_seq;
    ha_command_set_hooks(&h);
    g_rand_next = 0x20;
    ha_cmd_t c = mk("button", "action");
    CHECK(ha_command_send(&c, HW_BTN_ACTION_TAP) == 0);
    cJSON *f = last_frame();
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "requestId"));
    CHECK(id && strcmp(id, "2021222324252627") == 0);
    cJSON_Delete(f);
    /* the source gives the same bytes again (0x20 after 16 steps of 0x10): a new id, not the one
     * still waiting */
    char first[17];
    snprintf(first, sizeof(first), "%s", "2021222324252627");
    g_rand_next = 0x20;
    CHECK(ha_command_send(&c, HW_BTN_ACTION_TAP) == 0);
    f = last_frame();
    id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(f, "requestId"));
    CHECK(id && strlen(id) == 16 && strcmp(id, first) != 0);
    cJSON_Delete(f);
}

/* ---- a full table drops the oldest command, wherever it sits (1.8) */
static void test_table_full_oldest(void) {
    setup();
    ha_cmd_t c = mk("button", "action");
    static reply_t rep[HA_CMD_TABLE_MAX + 2];
    memset(rep, 0, sizeof(rep));
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_API);
    ctx.wait = HA_WAIT_CALLBACK;
    ctx.done = f_done;
    /* A takes the first place, B the second; A is answered after B went, and C takes A's place:
     * the first place now holds the newest command and B is the oldest */
    char frame_a[sizeof(g_last)];
    ctx.done_arg = &rep[0];
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    snprintf(frame_a, sizeof(frame_a), "%s", g_last);
    advance(10);
    ctx.done_arg = &rep[1];
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    snprintf(g_last, sizeof(g_last), "%s", frame_a);
    answer_last(1, NULL, g_bridge_fd, g_bridge_gen);
    CHECK(rep[0].calls == 1 && rep[0].code == 200);
    for (int i = 2; i <= HA_CMD_TABLE_MAX; i++) {
        advance(10);
        ctx.done_arg = &rep[i];
        CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    }
    CHECK(ha_command_waiting() == HA_CMD_TABLE_MAX);
    advance(10);
    ctx.done_arg = &rep[HA_CMD_TABLE_MAX + 1];
    CHECK(send_with(&c, HW_BTN_ACTION_TAP, &ctx) == 0);
    ha_command_tick();
    CHECK(rep[1].calls == 1 && rep[1].code == 504);
    int others = 0;
    for (int i = 2; i <= HA_CMD_TABLE_MAX + 1; i++) others += rep[i].calls;
    CHECK(others == 0);
}

static void test_classes(void) {
    char c[16];
    ha_command_class("step", "Movie", c, sizeof(c));
    CHECK(strcmp(c, "step") == 0);
    ha_command_class("action", "PowerOn", c, sizeof(c));
    CHECK(strcmp(c, "action") == 0); /* the explicit class wins: a scene named PowerOn */
    ha_command_class(NULL, "poweron", c, sizeof(c));
    CHECK(strcmp(c, "power_on") == 0);
    ha_command_class(NULL, "PowerOff", c, sizeof(c));
    CHECK(strcmp(c, "power_off") == 0);
    ha_command_class(NULL, "Power", c, sizeof(c));
    CHECK(strcmp(c, "power_toggle") == 0);
    ha_command_class(NULL, "InputHdmi2", c, sizeof(c));
    CHECK(strcmp(c, "input") == 0);
    ha_command_class(NULL, "Input", c, sizeof(c));
    CHECK(strcmp(c, "action") == 0);
    ha_command_class(NULL, "PlayPause", c, sizeof(c));
    CHECK(strcmp(c, "toggle") == 0);
    ha_command_class(NULL, "VolumeUp", c, sizeof(c));
    CHECK(strcmp(c, "step") == 0);
    ha_command_class("bogus", "Select", c, sizeof(c));
    CHECK(strcmp(c, "action") == 0);
}

int main(void) {
    test_frame();
    test_unique_ids();
    test_results();
    test_table_full();
    test_bridge_left();
    test_rest_waiters();
    test_rest_wait();
    test_held_keys();
    test_by();
    test_send_fails_and_dry_run();
    test_command_sent();
    test_left_during_send();
    test_error_text();
    test_classes();
    test_busy_main_loop();
    test_random_ids();
    test_table_full_oldest();
    test_frame_no_memory();
    printf(g_fail ? "test_ha_command: FAILED\n" : "test_ha_command: all checks passed\n");
    return g_fail;
}
