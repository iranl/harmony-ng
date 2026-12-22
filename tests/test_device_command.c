/* The device_command event (payload/source/device_command.c, docs/API.md 14.1) without a daemon:
 * the cuts on a character, the size, heldMs with many keys down, a press seen twice, the noted
 * result, an event a transport keeps, the calls without an event, and what the activity machine
 * hears of its steps. */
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

static int g_fail;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); g_fail = 1; } } while (0)

static cJSON *g_ev;
static int g_count;
void hub_events_emit(hub_event_type_t type, cJSON *payload) {
    CHECK(type == HUB_EV_DEVICE_COMMAND);
    cJSON_Delete(g_ev);
    g_ev = payload;
    g_count++;
}

static const char *text(const char *key) {
    const char *t = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(g_ev, key));
    return t ? t : "";
}
static int held(void) {
    const cJSON *h = cJSON_GetObjectItemCaseSensitive(g_ev, "heldMs");
    return h ? h->valueint : -1;
}

static void send_one(const char *command, int action) {
    dcmd_begin("3", "TV", command, "c_1", action);
    dcmd_set_transport("ir", NULL);
    dcmd_end(DCMD_SENT, NULL);
}

static void test_cuts(void) {
    char longest[400] = "";
    for (int i = 0; i < 130; i++) strcat(longest, "\xe2\x82\xac"); /* 3 bytes each */
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_ACTIVITY);
    ctx.slot = 6;
    ctx.step = 128;
    ctx.button = ctx.activity = ctx.request_id = longest;
    ha_send_ctx_t *prev = ha_ctx_push(&ctx);
    dcmd_begin("3", longest, longest, longest, HW_BTN_ACTION_TAP);
    ha_ctx_pop(prev);
    dcmd_set_transport("plugin", longest);
    dcmd_set_text("HDMI 1");
    dcmd_end(DCMD_FAILED, longest);
    CHECK(strlen(text("deviceName")) == 63 && strlen(text("command")) == 63);
    CHECK(strlen(text("requestId")) == 63); /* 64 bytes at most, 21 whole characters */
    CHECK(strlen(text("reason")) == 126);   /* 127 at most */
    CHECK(strcmp(text("value"), "HDMI 1") == 0);
    char *s = cJSON_PrintUnformatted(g_ev);
    CHECK(s && strlen(s) < 1024);
    free(s);
}

static void test_held(void) {
    char name[16];
    for (int i = 0; i < 16; i++) {
        snprintf(name, sizeof(name), "Key%d", i);
        send_one(name, HW_BTN_ACTION_PRESS);
        CHECK(held() == -1);
    }
    usleep(120000);
    for (int i = 0; i < 16; i++) {
        snprintf(name, sizeof(name), "Key%d", i);
        send_one(name, HW_BTN_ACTION_RELEASE);
        CHECK(held() >= 120 && held() < 5000);
    }
    send_one("Key0", HW_BTN_ACTION_RELEASE);
    CHECK(held() == -1); /* its press is used up */

    /* a second press within 90 ms is the first one seen twice */
    send_one("Ok", HW_BTN_ACTION_PRESS);
    usleep(60000);
    dcmd_begin("3", "TV", "Ok", "c_1", HW_BTN_ACTION_PRESS);
    dcmd_drop();
    usleep(60000);
    send_one("Ok", HW_BTN_ACTION_RELEASE);
    CHECK(held() >= 120);
    /* a tap leaves nothing to release */
    send_one("Ok", HW_BTN_ACTION_TAP);
    send_one("Ok", HW_BTN_ACTION_RELEASE);
    CHECK(held() == -1);
}

static void test_results(void) {
    int n = g_count;
    dcmd_begin("3", "TV", "Ok", NULL, HW_BTN_ACTION_REPEAT);
    CHECK(dcmd_transport() == NULL);
    dcmd_note(DCMD_FAILED, "x");
    dcmd_set_number(1);
    dcmd_end(DCMD_SENT, NULL);
    dcmd_done(NULL, DCMD_SENT, NULL);
    CHECK(g_count == n); /* a hold gives no event, and nothing crashes without one */

    dcmd_begin("3", "TV", "Ok", NULL, HW_BTN_ACTION_TAP);
    dcmd_note(DCMD_SKIPPED, "late");
    dcmd_end(DCMD_SENT, NULL);
    CHECK(g_count == n + 1 && strcmp(text("result"), "skipped") == 0 && strcmp(text("reason"), "late") == 0);
    CHECK(strcmp(text("origin"), "api") == 0);
    CHECK(!cJSON_HasObjectItem(g_ev, "commandId") && !cJSON_HasObjectItem(g_ev, "slot"));

    /* taken by its transport: the end of the send is not the command's */
    dcmd_begin("3", "TV", "Ok", NULL, HW_BTN_ACTION_TAP);
    dcmd_t *ev = dcmd_take();
    dcmd_end(DCMD_SENT, NULL);
    CHECK(g_count == n + 1);
    dcmd_done(ev, DCMD_ACKED, NULL);
    CHECK(g_count == n + 2 && strcmp(text("result"), "acked") == 0 && !cJSON_HasObjectItem(g_ev, "reason"));

    dcmd_begin("3", "TV", "Ok", NULL, HW_BTN_ACTION_TAP);
    dcmd_give(dcmd_take());
    dcmd_end(DCMD_FAILED, "send queue full");
    CHECK(g_count == n + 3 && strcmp(text("result"), "failed") == 0);
}

/* What the activity machine hears of a command it sent with a token */
static char g_heard[128];
static int g_nheard;
static void on_step(unsigned token, const char *result, const char *reason) {
    snprintf(g_heard, sizeof(g_heard), "%u %s%s%s", token, result ? result : "-", reason && reason[0] ? " " : "",
             reason ? reason : "");
    g_nheard++;
}

static void test_step_listener(void) {
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_ACTIVITY);
    ctx.step_token = 7;
    ha_send_ctx_t *prev = ha_ctx_push(&ctx);

    /* nobody listens yet */
    send_one("Ok", HW_BTN_ACTION_TAP);
    CHECK(ctx.step_begun == 1 && g_nheard == 0);

    dcmd_set_step_listener(on_step);
    ctx.step_begun = 0;
    send_one("Ok", HW_BTN_ACTION_PRESS);
    CHECK(ctx.step_begun == 1 && g_nheard == 1 && strcmp(g_heard, "7 sent") == 0);

    /* the release of its key is not the step's command */
    ctx.step_begun = 0;
    send_one("Ok", HW_BTN_ACTION_RELEASE);
    CHECK(ctx.step_begun == 0 && g_nheard == 1);

    /* kept by its transport: told with the transport's result, once */
    dcmd_begin("3", "TV", "Up", NULL, HW_BTN_ACTION_TAP);
    dcmd_t *ev = dcmd_take();
    dcmd_end(DCMD_SENT, NULL);
    CHECK(g_nheard == 1);
    dcmd_done(ev, DCMD_FAILED, "link closed");
    CHECK(g_nheard == 2 && strcmp(g_heard, "7 failed link closed") == 0);

    /* dropped: no result will come */
    dcmd_begin("3", "TV", "Down", NULL, HW_BTN_ACTION_TAP);
    dcmd_drop();
    CHECK(g_nheard == 3 && strcmp(g_heard, "7 -") == 0);

    /* the event says "sent" at once, the machine hears what came later (a plugin's reply) */
    int n = g_count;
    dcmd_begin("3", "TV", "Left", NULL, HW_BTN_ACTION_TAP);
    unsigned token = dcmd_take_step();
    CHECK(token == 7 && dcmd_take_step() == 0);
    dcmd_end(DCMD_SENT, NULL);
    CHECK(g_count == n + 1 && strcmp(text("result"), "sent") == 0 && g_nheard == 3);
    dcmd_step_done(token, DCMD_FAILED, "no");
    CHECK(g_nheard == 4 && strcmp(g_heard, "7 failed no") == 0 && g_count == n + 1);

    /* put back: the event tells it */
    dcmd_begin("3", "TV", "Left", NULL, HW_BTN_ACTION_TAP);
    dcmd_give_step(dcmd_take_step());
    dcmd_end(DCMD_FAILED, "plugin busy");
    CHECK(g_nheard == 5 && strcmp(g_heard, "7 failed plugin busy") == 0);
    ha_ctx_pop(prev);
    CHECK(dcmd_take_step() == 0);

    /* a key of a remote has no token */
    send_one("Left", HW_BTN_ACTION_TAP);
    CHECK(g_nheard == 5);
    dcmd_set_step_listener(NULL);
}

int main(void) {
    test_cuts();
    test_held();
    test_results();
    test_step_listener();
    cJSON_Delete(g_ev);
    printf("[%s] device_command event\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}
