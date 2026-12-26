/* The device_command event (payload/source/device_command.c, docs/API.md 14.1) without a daemon:
 * the cuts on a character, the size, heldMs with many keys down, a press seen twice, the noted
 * result, an event a transport keeps, the calls without an event, and what the activity machine
 * hears of its steps, and the event of a verified step, which waits for the machine's word. */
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
    CHECK(!cJSON_GetObjectItemCaseSensitive(g_ev, "by"));
    char *s = cJSON_PrintUnformatted(g_ev);
    CHECK(s && strlen(s) < 1024);
    free(s);
    /* a slider changed by a step (12.4) */
    dcmd_begin("3", "TV", "Brightness", "c_1", HW_BTN_ACTION_TAP);
    dcmd_set_by(-2.5);
    dcmd_end(DCMD_SENT, NULL);
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(g_ev, "by")) == -2.5 && !text("value")[0]);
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

static unsigned g_undone;
static void on_undone(unsigned seq) { g_undone = seq; }

/* A verified step's command until the machine says what came of it */
static dcmd_t *verified_step(unsigned token, const char *command) {
    ha_send_ctx_t ctx;
    ha_ctx_init(&ctx, HA_ORIGIN_ACTIVITY);
    ctx.step_token = token;
    ctx.hold_event = 1;
    ha_send_ctx_t *prev = ha_ctx_push(&ctx);
    dcmd_begin("3", "TV", command, NULL, HW_BTN_ACTION_TAP);
    ha_ctx_pop(prev);
    dcmd_set_seq(token + 100);
    return dcmd_take();
}

static void test_verdict(void) {
    g_nheard = 0;
    dcmd_set_step_listener(on_step);
    dcmd_set_undone_listener(on_undone);

    /* the transport first: the machine hears it, the event waits */
    int n = g_count;
    dcmd_done(verified_step(1, "PowerOn"), DCMD_ACKED, NULL);
    CHECK(g_count == n && g_nheard == 1 && strcmp(g_heard, "1 acked") == 0 && g_undone == 0);
    dcmd_step_verdict(2, DCMD_VERIFIED, NULL); /* another step's */
    CHECK(g_count == n);
    dcmd_step_verdict(1, DCMD_VERIFIED, NULL);
    CHECK(g_count == n + 1 && strcmp(text("result"), "verified") == 0 && strcmp(text("command"), "PowerOn") == 0 &&
          !cJSON_HasObjectItem(g_ev, "reason"));
    dcmd_step_verdict(1, DCMD_FAILED, "again");
    CHECK(g_count == n + 1);

    /* the machine first: a state that came before the acknowledgement */
    dcmd_t *ev = verified_step(3, "PowerOn");
    dcmd_step_verdict(3, DCMD_FAILED, "the device state says off");
    CHECK(g_count == n + 1);
    dcmd_done(ev, DCMD_SENT, NULL);
    CHECK(g_count == n + 2 && strcmp(text("result"), "failed") == 0 &&
          strcmp(text("reason"), "the device state says off") == 0);
    CHECK(strcmp(g_heard, "3 sent") == 0); /* the machine hears the transport's word */

    /* no verdict: what the transport says, whoever comes first */
    dcmd_done(verified_step(4, "PowerOn"), DCMD_ACKED, NULL);
    dcmd_step_verdict(4, NULL, NULL);
    CHECK(g_count == n + 3 && strcmp(text("result"), "acked") == 0);
    ev = verified_step(5, "PowerOn");
    dcmd_step_verdict(5, NULL, NULL);
    dcmd_done(ev, DCMD_SENT, NULL);
    CHECK(g_count == n + 4 && strcmp(text("result"), "sent") == 0);

    /* a command that never went out: its event says so at once, and its number is taken back */
    ev = verified_step(6, "PowerOn");
    dcmd_never_sent(ev);
    dcmd_done(ev, DCMD_FAILED, "no host");
    CHECK(g_count == n + 5 && strcmp(text("result"), "failed") == 0 && g_undone == 106);
    dcmd_step_verdict(6, DCMD_VERIFIED, NULL);
    CHECK(g_count == n + 5);
    dcmd_done(verified_step(7, "PowerOn"), DCMD_SKIPPED, "no link");
    CHECK(g_count == n + 6 && g_undone == 107);

    /* any other failure: the device may have done it before it broke off. Also "sent" is no failure. */
    dcmd_done(verified_step(8, "PowerOff"), DCMD_FAILED, "no HTTP response");
    CHECK(g_count == n + 7 && strcmp(text("result"), "failed") == 0 && g_undone == 107);
    ev = verified_step(9, "PowerOff");
    dcmd_never_sent(ev);
    dcmd_done(ev, DCMD_SENT, NULL);
    dcmd_step_verdict(9, NULL, NULL);
    CHECK(g_undone == 107);
    /* the send itself refuses it: nothing went out */
    dcmd_give(verified_step(10, "PowerOff"));
    dcmd_end(DCMD_FAILED, "not sent");
    CHECK(g_count == n + 9 && g_undone == 110);
    dcmd_give(verified_step(11, "PowerOff"));
    dcmd_end(DCMD_SENT, NULL);
    dcmd_step_verdict(11, NULL, NULL);
    CHECK(g_count == n + 10 && g_undone == 110);
    n += 4;

    /* room for 16: the next one does not wait; the room comes back */
    for (unsigned i = 0; i < 17; i++) dcmd_done(verified_step(20 + i, "PowerOn"), DCMD_SENT, NULL);
    CHECK(g_count == n + 7);
    for (unsigned i = 0; i < 17; i++) dcmd_step_verdict(20 + i, DCMD_VERIFIED, NULL);
    CHECK(g_count == n + 23);
    dcmd_done(verified_step(40, "PowerOn"), DCMD_SENT, NULL);
    CHECK(g_count == n + 23);
    dcmd_step_verdict(40, NULL, NULL);
    CHECK(g_count == n + 24);
    dcmd_set_undone_listener(NULL);
    dcmd_set_step_listener(NULL);
}

/* command_sent, for the plugins (docs/PLUGINS.md) */
static cJSON *g_sent;
static int g_nsent, g_wanted = 1;
static void on_sent(cJSON *data) {
    cJSON_Delete(g_sent);
    g_sent = data;
    g_nsent++;
}
static int sent_wanted(void) { return g_wanted; }
static const char *sent_text(const char *key) {
    const char *t = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(g_sent, key));
    return t ? t : "-";
}

static void test_sent(void) {
    dcmd_set_sent_listener(on_sent, sent_wanted);
    dcmd_begin("3", "TV", "PowerOn", "c_1", HW_BTN_ACTION_TAP);
    dcmd_set_transport("ir", NULL);
    dcmd_set_does("on", NULL);
    dcmd_set_number(5);
    dcmd_end(DCMD_SENT, NULL);
    CHECK(g_nsent == 1);
    char *s = cJSON_PrintUnformatted(g_sent);
    CHECK(s && strcmp(s, "{\"device\":\"3\",\"command\":\"PowerOn\",\"commandId\":\"c_1\",\"transport\":\"ir\","
                         "\"action\":\"tap\",\"value\":5,\"origin\":\"api\",\"power\":\"on\"}") == 0);
    free(s);
    /* the event of the bus does not say what the command does */
    CHECK(!cJSON_HasObjectItem(g_ev, "power") && !cJSON_HasObjectItem(g_ev, "input"));

    dcmd_begin("3", "TV", "Hdmi", NULL, HW_BTN_ACTION_PRESS);
    dcmd_set_transport("plugin", "samsung-tv");
    dcmd_set_does(NULL, "HDMI 2");
    dcmd_end(DCMD_ACKED, NULL);
    CHECK(g_nsent == 2 && strcmp(sent_text("input"), "HDMI 2") == 0 && strcmp(sent_text("power"), "-") == 0 &&
          strcmp(sent_text("plugin"), "samsung-tv") == 0 && strcmp(sent_text("commandId"), "-") == 0);
    dcmd_begin("3", "TV", "PowerOn", NULL, HW_BTN_ACTION_RELEASE);
    dcmd_set_does("on", NULL);
    dcmd_end(DCMD_SENT, NULL);
    CHECK(g_nsent == 3 && strcmp(sent_text("action"), "release") == 0 && strcmp(sent_text("power"), "-") == 0);

    /* nothing left the Hub */
    send_one("Mute", HW_BTN_ACTION_REPEAT);
    static const char *const none[][2] = {{DCMD_FAILED, "x"}, {DCMD_SKIPPED, "x"}, {DCMD_SENT, DCMD_NOTHING_ON_RELEASE},
                                          {DCMD_SENT, DCMD_DRY_RUN}};
    for (int i = 0; i < 4; i++) {
        dcmd_begin("3", "TV", "Mute", NULL, HW_BTN_ACTION_TAP);
        dcmd_end(none[i][0], none[i][1]);
    }
    dcmd_begin("3", "TV", "Mute", NULL, HW_BTN_ACTION_TAP);
    dcmd_drop();
    CHECK(g_nsent == 3);

    /* a verified step: told when the transport is done, the event of the bus waits */
    int n = g_count;
    dcmd_done(verified_step(50, "PowerOn"), DCMD_SENT, NULL);
    CHECK(g_nsent == 4 && g_count == n && strcmp(sent_text("command"), "PowerOn") == 0);
    dcmd_step_verdict(50, DCMD_FAILED, "still off");
    CHECK(g_nsent == 4 && g_count == n + 1);

    /* a transport whose result comes later tells it at once, and nobody tells it again */
    dcmd_begin("3", "TV", "Ok", NULL, HW_BTN_ACTION_TAP);
    dcmd_t *ev = dcmd_take();
    cJSON *said = dcmd_sent_begin(ev);
    CHECK(said && g_nsent == 4);
    dcmd_done(ev, DCMD_ACKED, NULL); /* the reply was faster */
    CHECK(g_nsent == 4);
    dcmd_sent_tell(said, 1);
    CHECK(g_nsent == 5 && strcmp(sent_text("command"), "Ok") == 0);
    dcmd_begin("3", "TV", "Ok", NULL, HW_BTN_ACTION_TAP);
    ev = dcmd_take();
    dcmd_sent_tell(dcmd_sent_begin(ev), 0); /* it did not go out */
    dcmd_done(ev, DCMD_FAILED, "plugin busy");
    CHECK(g_nsent == 5 && dcmd_sent_begin(NULL) == NULL);

    /* a slider changed by a step (docs/API.md 12.4): the plugin sees by how much */
    CHECK(!cJSON_HasObjectItem(g_sent, "by"));
    dcmd_begin("3", "Lamp", "Brightness", NULL, HW_BTN_ACTION_TAP);
    dcmd_set_by(-5);
    dcmd_end(DCMD_SENT, NULL);
    CHECK(g_nsent == 6 && cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(g_sent, "by")) == -5 &&
          !cJSON_HasObjectItem(g_sent, "value"));

    g_wanted = 0; /* no plugin asks for it */
    send_one("Mute", HW_BTN_ACTION_TAP);
    CHECK(g_nsent == 6);
    dcmd_set_sent_listener(NULL, NULL);
    send_one("Mute", HW_BTN_ACTION_TAP);
    cJSON_Delete(g_sent);
}

int main(void) {
    test_cuts();
    test_held();
    test_results();
    test_step_listener();
    test_verdict();
    test_sent();
    cJSON_Delete(g_ev);
    printf("[%s] device_command event\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}
