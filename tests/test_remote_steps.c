/*
 * test_remote_steps.c - The step of a running switch and the single fixes of Help, end to end:
 * hub_rf's senders (tests/rf_hub_side.c, from the daemon's step file and its JSON to the RF
 * frames) and the remote's screens, with the frames handed over as the radio carries them. The
 * texts and progress bars drawn, the frames the remote sends and its clock are taken at the link
 * (--wrap), so the waits take no time.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_power.h"
#include "remote/remote_rf.h"
#include "remote/remote_rf_sync.h"
#include "rf_hub_side.h"

static int failures;

#define CHECK(cond, ...) do { \
        bool ok_ = (cond); \
        printf("[%s] ", ok_ ? "+" : "-"); \
        printf(__VA_ARGS__); \
        printf("\n"); \
        if (!ok_) failures++; \
    } while (0)

/* ---- the remote's clock, screen and transmitter ---- */
static uint64_t s_now_ms = 1000000;
uint64_t __wrap_get_monotonic_ms(void) { return s_now_ms; }

static struct { char text[128]; uint16_t color; } s_drawn[64];
static int s_drawn_n;
void __real_ui_label(int x, int y, int w, int h, const char *text, const font_aa_t *font, uint16_t color, bool center);
void __wrap_ui_label(int x, int y, int w, int h, const char *text, const font_aa_t *font, uint16_t color, bool center) {
    if (s_drawn_n < 64) {
        snprintf(s_drawn[s_drawn_n].text, sizeof(s_drawn[0].text), "%s", text);
        s_drawn[s_drawn_n++].color = color;
    }
    __real_ui_label(x, y, w, h, text, font, color, center);
}
static int s_percent;
void __real_ui_progress(int y, int percent, uint16_t color);
void __wrap_ui_progress(int y, int percent, uint16_t color) {
    s_percent = percent;
    __real_ui_progress(y, percent, color);
}

static int s_radio = -1; /* the other end of the remote's radio */
static rf_frame_t s_sent[32];
static int s_sent_n;
/* The remote's reports since the last forget_sent(), as the frames hub_rf makes of them */
static void read_sent(void) {
    uint8_t r[64];
    while (recv(s_radio, r, sizeof(r), MSG_DONTWAIT) == 32) {
        if (s_sent_n < 32) rf_build_frame(&s_sent[s_sent_n++], r[1] & 0x0F, r[5], r[4] & 0x0F, r[6], &r[7], 25);
    }
}
static void forget_sent(void) {
    read_sent();
    s_sent_n = 0;
}
static int sent(uint8_t type) {
    int n = 0;
    read_sent();
    for (int i = 0; i < s_sent_n; i++) n += s_sent[i].msg_type == type;
    return n;
}

static void draw(void) {
    s_drawn_n = 0;
    s_percent = -2;
    if (g_is_switching_activity) render_switching_view();
    else render_help();
}
static int shown(const char *text) { /* index + 1 */
    for (int i = 0; i < s_drawn_n; i++) if (strcmp(s_drawn[i].text, text) == 0) return i + 1;
    return 0;
}
static bool shown_in(const char *text, uint16_t color) {
    int i = shown(text);
    return i && s_drawn[i - 1].color == color;
}

/* ---- the air ---- */
static bool s_frames_valid = true;
/* What the Hub sent, to the remote; from frame `skip`, `n` frames are lost. Returns the frames sent */
static int to_remote_losing(int skip, int n) {
    rf_frame_t f[128];
    int count = hubside_take(f, 128);
    for (int i = 0; i < count; i++) {
        if (!rf_is_valid_frame((const uint8_t *)&f[i], sizeof(f[i]))) s_frames_valid = false;
        if (i < skip || i >= skip + n) handle_hub_frame_remote(&f[i]);
    }
    return count;
}
static int to_remote(void) { return to_remote_losing(0, 0); }

static void notice(const char *id, const char *name, uint8_t state) {
    static uint8_t seq = 100;
    uint8_t p[25] = {0};
    memcpy(p, id, strlen(id) < 2 ? strlen(id) : 2);
    strncpy((char *)&p[3], name, 20);
    p[24] = state;
    rf_frame_t f;
    rf_build_frame(&f, 1, RF_MSG_ACTIVITY_SYNC, seq++, 0, p, 25);
    handle_hub_frame_remote(&f);
}

static void step(int nr, const char *result, const char *reason, const char *device, const char *command) {
    hubside_step("12", nr, result, reason, device, command, 0);
    to_remote();
    draw();
}

/* ---- the switch screen ---- */
static void test_steps(void) {
    printf("[*] the step of a switch\n");
    g_current_view = VIEW_ACTIVITIES;
    hubside_begin("12");
    notice("12", "Watch TV", RF_ACT_SYNC_STARTING);
    CHECK(g_is_switching_activity, "the Hub's start notice opens the switch screen");
    draw();
    int plain = s_drawn_n;
    CHECK(shown(tr(STR_SCREEN_LOCKED_SWITCH)) && s_percent >= 0, "no step yet: today's estimate");

    step(1, "waiting", "", "tv", "PowerOn");
    CHECK(shown_in("Samsung TV: PowerOn", RGB_TEAL), "a step: the device's name from the pushed list and the command");
    CHECK(shown("1 / 6    Waiting for an answer"), "its number and that it waits");
    CHECK(s_percent == 0, "the bar counts the steps that are over (%d)", s_percent);
    step(1, "sent", "", "tv", "PowerOn");
    CHECK(shown("1 / 6    Sent") && s_percent == 16, "sent, the bar goes on (%d)", s_percent);
    step(2, "acked", "", "amp", "PowerOn");
    CHECK(shown_in("2 / 6    Received", RGB_GREEN), "acknowledged");
    step(3, "verified", "", "tv", "InputHdmi1");
    CHECK(shown_in("3 / 6    Confirmed", RGB_GREEN), "verified");
    step(4, "skipped", "already on", "amp", "PowerOn");
    CHECK(shown("4 / 6    Skipped, already on"), "skipped, with its reason in the remote's words");
    step(4, "something new", "", "amp", "PowerOn");
    CHECK(shown("4 / 6    Sent"), "a result this remote does not know: sent");

    rf_frame_t f;
    uint8_t p[25] = { 0x7E, rf_step_tag("12"), 5, 6, 0x7E };
    memcpy(&p[13], "Mute", 4);
    rf_build_frame(&f, 1, RF_MSG_STEP_STATE, 200, 0, p, 25);
    handle_hub_frame_remote(&f);
    draw();
    CHECK(shown("5 / 6    Sent") && shown("Mute"), "a state and a reason of a newer Hub: sent, no reason");
    p[1] ^= 0x55;
    p[2] = 1;
    rf_build_frame(&f, 1, RF_MSG_STEP_STATE, 201, 0, p, 25);
    handle_hub_frame_remote(&f);
    draw();
    CHECK(shown("5 / 6    Sent"), "a step of another activity's switch is left out");

    step(5, "failed", "no acknowledgement", "amp", "InputHdmi2");
    CHECK(shown_in("5 / 6    Failed, no answer", RGB_RED), "failed, with its reason");
    CHECK(shown(tr(STR_SCREEN_LOCKED_SWITCH)), "the failure is named once");
    step(6, "sent", "", "tv", "Mute");
    CHECK(shown_in("AV Receiver: InputHdmi2", RGB_RED) && shown_in("Failed, no answer", RGB_RED),
          "the failure stays in sight at the next step");
    CHECK(shown("6 / 6    Sent") && s_percent == -1, "the last step is over: the bar only moves, the Hub is not done");
    hubside_step("12", 6, "failed", "no acknowledgement", "tv", "Mute", 5000);
    to_remote();
    draw();
    char ask[96];
    snprintf(ask, sizeof(ask), "6 / 6    %s", tr(STR_STEP_ASK));
    CHECK(shown_in(ask, RGB_YELLOW), "a step the Hub asks about in an app");

    read_sent();
    CHECK(g_is_switching_activity && s_sent_n == 0, "step frames neither end the switch nor are answered");
    notice("12", "Watch TV", RF_ACT_SYNC_COMPLETE);
    CHECK(!g_is_switching_activity && g_current_view == VIEW_DEVICES, "the end notice ends the switch screen");
    CHECK(strcmp(g_notice_msg, "Failed: AV Receiver: InputHdmi2") == 0, "the failure is named after it (%s)", g_notice_msg);
    show_notice(NULL, 0);

    /* the next switch starts clean, with frames that come late or not at all */
    p[1] = rf_step_tag("12");
    rf_build_frame(&f, 1, RF_MSG_STEP_STATE, 202, 0, p, 25);
    handle_hub_frame_remote(&f);
    CHECK(!g_is_switching_activity, "a late step frame opens no switch screen");
    notice("12", "Watch TV", RF_ACT_SYNC_STARTING);
    draw();
    CHECK(s_drawn_n == plain && s_percent >= 0, "the next switch starts with the estimate again");
    s_now_ms += 60000;
    draw();
    CHECK(shown(tr(STR_SCREEN_LOCKED_SWITCH)) && s_percent == -1, "no step frame comes: the estimate to its end, as before");
    g_is_switching_activity = false;
    remote_show_switch_target(); /* the main loop's time limit */
    CHECK(g_current_view == VIEW_DEVICES && !g_notice_msg[0], "and the time limit ends it without a notice");

    trigger_activity_switch("12", "Watch TV");
    forget_sent();
    hubside_begin("12");
    step(2, "sent", "", "tv", "PowerOn");
    CHECK(shown("2 / 6    Sent"), "a switch started on the remote shows the steps too");
    notice("-1", "PowerOff", RF_ACT_SYNC_STARTING);
    draw();
    CHECK(!shown("2 / 6    Sent") && s_percent >= 0, "another switch takes over: the old one's step goes");
    hubside_begin("-1");
    hubside_step("-1", 3, "sent", "", "tv", "PowerOff", 0);
    to_remote();
    draw();
    CHECK(shown("3 / 6    Sent") && shown("Samsung TV: PowerOff"), "the steps of a power off");
    g_is_switching_activity = false;
    ui_steps_ended();
    CHECK(!g_notice_msg[0], "a switch without a failure ends without a notice");
}

/* The frames of a switch with an If step, as the machine sends them (docs/API.md 10.9): the numbers go back
 * once, to the branch that runs, and jump over the other one */
static int if_step(int nr, const char *result, const char *device, const char *branch, int last) {
    hubside_if("12", nr, result, device, branch, last);
    int n = to_remote();
    draw();
    return n;
}
static void test_steps_if(void) {
    printf("[*] a switch with an If step\n");
    g_current_view = VIEW_ACTIVITIES;
    hubside_begin("12");
    notice("12", "Watch TV", RF_ACT_SYNC_STARTING);
    step(1, "sent", "", "tv", "PowerOn");
    if_step(2, "waiting", "amp", NULL, 0);
    CHECK(shown("AV Receiver") && shown("2 / 6    Waiting for an answer") && s_percent == 16, "it waits for a device (%d)", s_percent);
    if_step(2, "decided", "amp", "else", 0);
    CHECK(shown("2 / 6") && !shown("AV Receiver") && !shown("2 / 6    Sent") && s_percent == 33, "decided: nothing was sent (%d)", s_percent);
    CHECK(if_step(3, "not_taken", "amp", "then", 4) == 0 && shown("2 / 6"), "the branch that does not run: nothing changes");
    step(5, "sent", "", "tv", "InputHdmi1");
    CHECK(shown("5 / 6    Sent") && shown("Samsung TV: InputHdmi1") && s_percent == 83, "the first step of the other one (%d)", s_percent);
    CHECK(g_is_switching_activity, "none of them ends the switch");
    notice("12", "Watch TV", RF_ACT_SYNC_COMPLETE);
    CHECK(!g_is_switching_activity && !g_notice_msg[0], "it ends as any other, without a failure");

    hubside_begin("12");
    notice("12", "Watch TV", RF_ACT_SYNC_STARTING);
    if_step(1, "decided", "amp", "then", 0);
    CHECK(if_step(4, "not_taken", "amp", "else", 5) == 0, "the other branch after it");
    step(2, "failed", "no acknowledgement", "amp", "InputHdmi2");
    step(3, "sent", "", "tv", "InputHdmi1");
    step(6, "sent", "", "tv", "Mute");
    CHECK(shown("6 / 6    Sent") && shown_in("AV Receiver: InputHdmi2", RGB_RED), "a failure in the branch stays in sight");
    notice("12", "Watch TV", RF_ACT_SYNC_COMPLETE);
    CHECK(strcmp(g_notice_msg, "Failed: AV Receiver: InputHdmi2") == 0, "and is named at the end (%s)", g_notice_msg);
    show_notice(NULL, 0);
}

static void test_steps_wake(void) {
    printf("[*] a remote that wakes up during a long step\n");
    g_current_view = VIEW_ACTIVITIES;
    ui_steps_reset();
    hubside_begin("12");
    hubside_step("12", 3, "failed", "no acknowledgement", "tv", "PowerOn", 60000);
    to_remote(); /* no switch screen yet: left out */
    hubside_asked();
    to_remote(); /* it asks from its cradle, the screen off */
    notice("12", "Watch TV", RF_ACT_SYNC_QUERY_SWITCHING);
    hubside_asked();
    to_remote();
    draw();
    char ask[96];
    snprintf(ask, sizeof(ask), "3 / 6    %s", tr(STR_STEP_ASK));
    CHECK(shown_in(ask, RGB_YELLOW), "it shows the question of the step the switch waits at");
    g_is_switching_activity = false;
    ui_steps_reset();
}

/* ---- Help ---- */
#define DEV(id, name, power, input) "{\"id\":\"" id "\",\"name\":\"" name "\",\"power\":" power ",\"input\":" input "}"
static const char *LIST =
    "{\"devices\":["
    DEV("tv", "Samsung TV", "{\"kind\":\"discrete\",\"needed\":false}", "{\"expected\":\"HDMI 2\",\"observed\":\"HDMI 1\",\"needed\":true}") ","
    DEV("amp", "AV Receiver", "{\"kind\":\"toggle\",\"needed\":null}", "{\"expected\":\"TV\",\"needed\":null}") ","
    DEV("box", "Living Box", "{\"kind\":\"discrete\",\"needed\":true}", "{\"expected\":\"Tuner\",\"observed\":\"Tuner\",\"needed\":false}")
    "]}";

/* The remote's newest request to the Hub, and its answer once `frames` have come */
static void to_hub(int frames) {
    read_sent();
    for (int i = s_sent_n - 1; i >= 0; i--) {
        if (s_sent[i].msg_type != RF_MSG_FIX_REQUEST) continue;
        if (!rf_is_valid_frame((const uint8_t *)&s_sent[i], sizeof(s_sent[i]))) s_frames_valid = false;
        hubside_request(&s_sent[i]);
        break;
    }
    forget_sent();
    for (int ms = 0; ms < 5000 && hubside_frames() < frames; ms += 5) usleep(5000);
    usleep(30000); /* the Hub's worker ends */
}
static void tick(int ms) {
    s_now_ms += (uint64_t)ms;
    ui_help_tick(s_now_ms);
}
static void open_help(void) {
    ui_help_close();
    forget_sent();
    g_current_view = VIEW_DEVICES;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "12");
    ui_help_start();
}
static void open_list(void) {
    open_help();
    to_hub(8); /* heard, six entries, one observed input */
    to_remote();
    draw();
}

static void test_list(void) {
    printf("[*] the list of fixes\n");
    hubside_help(LIST);
    open_help();
    draw();
    CHECK(sent(RF_MSG_FIX_REQUEST) == 1 && sent(RF_MSG_HELP_REQUEST) == 0 && shown(tr(STR_FIX_LOADING)),
          "Help asks for the list and sends nothing else");
    to_hub(8);
    CHECK(hubside_frames() == 8, "the Hub answers with %d frames", hubside_frames());
    to_remote();
    draw();
    CHECK(sent(RF_MSG_ACK) == 7, "each entry is acknowledged (%d)", sent(RF_MSG_ACK));
    CHECK(shown("Everything") && shown("Samsung TV") && shown("AV Receiver") && !shown("Living Box"), "page 1, \"Everything\" first");
    int tv = shown("Samsung TV");
    CHECK(tv && s_drawn[tv - 1].color == RGB_TEXT_MUTED && shown("Switch on: already on"), "a fix that is not needed is dimmed and says why");
    CHECK(shown_in("HDMI 2: on HDMI 1", RGB_YELLOW), "a wrong input names the one the device is on");
    CHECK(shown("Switch on: state unknown") && shown("TV: state unknown"), "a state that is not known");
    ui_help_handle_key(106);
    draw();
    CHECK(shown("Living Box") && shown_in("Switch on: it is off", RGB_YELLOW) && shown("Tuner: already set"), "page 2 (right key)");
    ui_help_handle_key(105);
    draw();
    CHECK(shown("Everything"), "back to page 1 (left key)");

    /* a lost entry */
    open_help();
    to_hub(8);
    to_remote_losing(3, 2); /* heard, power tv, observed input, then: input tv and power amp are lost */
    draw();
    CHECK(!shown("Everything"), "an entry is missing: the list waits for it");
    tick(1600);
    draw();
    CHECK(shown("Everything") && shown("TV: state unknown") && !shown("HDMI 2: on HDMI 1"), "then it shows what came");
}

/* The pushed device list has the first 4 bytes of an id, the frames of steps and fixes 8 */
static void test_long_ids(void) {
    printf("[*] ids of 5 to 8 characters\n");
    rf_device_t saved = g_rf_devices[0];
    snprintf(g_rf_devices[0].id, sizeof(g_rf_devices[0].id), "7032");
    hubside_begin("12");
    notice("12", "Watch TV", RF_ACT_SYNC_STARTING);
    step(2, "sent", "", "70321456", "PowerOn");
    CHECK(shown("Samsung TV: PowerOn"), "the switch screen names the device");
    step(3, "sent", "", "7033", "PowerOn");
    CHECK(shown("PowerOn"), "but not another one with an id of 4");
    snprintf(g_rf_devices[g_rf_device_count].id, sizeof(g_rf_devices[0].id), "7032");
    snprintf(g_rf_devices[g_rf_device_count++].name, sizeof(g_rf_devices[0].name), "Other");
    step(4, "sent", "", "70321456", "PowerOn");
    CHECK(shown("PowerOn"), "two devices that begin alike: no name, not a wrong one");
    g_is_switching_activity = false;
    ui_steps_reset();

    hubside_help("{\"devices\":[" DEV("70321456", "Television in the room", "{\"kind\":\"discrete\",\"needed\":null}",
                                       "{\"expected\":\"HDMI 2\",\"needed\":null}") "]}");
    open_help();
    to_hub(3);
    to_remote();
    draw();
    int first = shown("Television i"), n = 0;
    for (int i = 0; i < s_drawn_n; i++) n += strcmp(s_drawn[i].text, "Television i") == 0;
    CHECK(first && n == 2 && !shown("70321456"), "without it Help names the power and the input row alike (%d)", n);
    g_rf_device_count--;
    draw();
    n = 0;
    for (int i = 0; i < s_drawn_n; i++) n += strcmp(s_drawn[i].text, "Samsung TV") == 0;
    CHECK(n == 2, "with it both by the pushed name (%d)", n);
    ui_help_close();
    g_rf_devices[0] = saved;
}

/* An answer to the remote's newest request; what: up to 23 bytes after its number */
static void hub_says(uint8_t code, const void *what, size_t len) {
    static uint8_t seq = 150;
    uint8_t p[25] = { code };
    rf_frame_t f;
    read_sent();
    for (int i = 0; i < s_sent_n; i++) if (s_sent[i].msg_type == RF_MSG_FIX_REQUEST) p[1] = s_sent[i].payload[21];
    memcpy(&p[2], what, len);
    rf_build_frame(&f, 1, RF_MSG_FIX_STATUS, seq++, 0, p, 25);
    handle_hub_frame_remote(&f);
    draw();
}
static void help_status(uint8_t code) {
    static uint8_t seq = 190;
    uint8_t p[25] = { code };
    rf_frame_t f;
    rf_build_frame(&f, 1, RF_MSG_HELP_STATUS, seq++, 0, p, 25);
    handle_hub_frame_remote(&f);
    draw();
}

static void test_list_frames(void) {
    printf("[*] frames that do not fit the list\n");
    open_help();
    const uint8_t past[] = { 5, 2, 0, 'x' }, first[] = { 0, 2, 0, 't', 'v' }, second[] = { 1, 2, RF_FIXF_INPUT, 't', 'v' };
    hub_says(RF_FIXST_ENTRY, past, sizeof(past));
    hub_says(RF_FIXST_ENTRY, first, sizeof(first));
    CHECK(shown(tr(STR_FIX_LOADING)), "an entry past the end of the list does not count");
    hub_says(RF_FIXST_ENTRY, second, sizeof(second));
    CHECK(shown("Everything") && shown("Samsung TV"), "with its own entries it is complete");
    help_status(RF_HELP_FAILED);
    CHECK(shown("Everything") && shown("Samsung TV"), "a status of the whole Help changes nothing while the list shows");
}

static void test_fix(void) {
    printf("[*] a single fix\n");
    open_list();
    int before = hubside_fixes();
    forget_sent();
    ui_help_handle_key(108); /* down: the TV's power, dimmed */
    ui_help_handle_key(108); /* its input */
    ui_help_handle_key(28);
    draw();
    read_sent();
    rf_frame_t req = s_sent[0];
    CHECK(sent(RF_MSG_FIX_REQUEST) == 1 && req.payload[0] == RF_FIX_INPUT && strcmp((char *)&req.payload[13], "tv") == 0 &&
          strcmp((char *)&req.payload[1], "12") == 0, "OK asks for the TV's input fix");
    CHECK(shown(tr(STR_FIX_SENDING)), "the row says that it is sent");
    ui_help_handle_key(28);
    CHECK(sent(RF_MSG_FIX_REQUEST) == 1, "a second OK meanwhile sends nothing");
    ui_help_handle_key(103);
    ui_help_handle_key(103); /* up, to "Everything" */
    ui_help_handle_key(28);
    CHECK(sent(RF_MSG_HELP_REQUEST) == 0, "nor does \"Everything\"");
    ui_help_handle_key(108);
    ui_help_handle_key(108);
    tick(700);
    CHECK(sent(RF_MSG_FIX_REQUEST) == 2 && s_sent[1].payload[21] == req.payload[21], "no answer: asked again with the same number");
    to_hub(2);
    hubside_request(&req); /* both copies arrive */
    to_remote();
    draw();
    CHECK(hubside_fixes() == before + 1, "the Hub sends the fix once");
    CHECK(shown_in("Sent", RGB_GREEN), "the row shows the result");
    CHECK(sent(RF_MSG_HELP_REQUEST) == 0 && ui_help_active(), "Help stays on the list");
    tick(2100);
    CHECK(sent(RF_MSG_FIX_REQUEST) == 1 && s_sent[s_sent_n - 1].payload[0] == RF_FIX_LIST, "then the list is asked for again");
    forget_sent();
    tick(700); tick(700); tick(700); tick(700);
    draw();
    CHECK(shown("Everything") && sent(RF_MSG_HELP_REQUEST) == 0, "no answer to that: the old list stays, nothing is re-sent");

    /* the list that follows a fix may be another one: OK is for the fix that was selected */
    open_list();
    for (int i = 0; i < 4; i++) ui_help_handle_key(108); /* the amplifier's input */
    forget_sent();
    ui_help_handle_key(28);
    to_hub(2);
    to_remote();
    hubside_help("{\"devices\":[" DEV("amp", "AV Receiver", "{\"kind\":\"toggle\",\"needed\":null}", "{\"expected\":\"TV\",\"needed\":null}") ","
                 DEV("tv", "Samsung TV", "{\"kind\":\"discrete\",\"needed\":false}", "null") "]}");
    tick(2100);
    to_hub(4);
    to_remote();
    ui_help_handle_key(28);
    read_sent();
    CHECK(sent(RF_MSG_FIX_REQUEST) == 1 && s_sent[s_sent_n - 1].payload[0] == RF_FIX_INPUT &&
          strcmp((char *)&s_sent[s_sent_n - 1].payload[13], "amp") == 0, "a new list with other rows: the selection stays on its fix");
    hubside_help(LIST);

    /* a tap on a dimmed row, and the results */
    open_list();
    forget_sent();
    ui_help_handle_tap(120, UI_CONTENT_Y + 34 + 44 + 20);
    CHECK(sent(RF_MSG_FIX_REQUEST) == 1 && s_sent[0].payload[0] == RF_FIX_POWER && strcmp((char *)&s_sent[0].payload[13], "tv") == 0,
          "a fix that is not needed can be picked: a tap on the TV's power");
    read_sent();
    struct { uint8_t code; const char *text; } k[] = { { RF_FIXST_BUSY, tr(STR_HELP_BUSY) }, { RF_FIXST_FAILED, "Failed" } };
    for (int i = 0; i < 2; i++) {
        uint8_t p[25] = { k[i].code, (uint8_t)(s_sent[s_sent_n - 1].payload[21] - 1) };
        rf_frame_t f;
        rf_build_frame(&f, 1, RF_MSG_FIX_STATUS, (uint8_t)(210 + 2 * i), 0, p, 25);
        handle_hub_frame_remote(&f);
        draw();
        CHECK(!shown_in(k[i].text, RGB_RED), "the answer to an earlier request is left out");
        p[1]++;
        rf_build_frame(&f, 1, RF_MSG_FIX_STATUS, (uint8_t)(211 + 2 * i), 0, p, 25);
        handle_hub_frame_remote(&f);
        draw();
        CHECK(shown_in(k[i].text, RGB_RED), "result: %s", k[i].text);
        ui_help_handle_key(28);
        read_sent();
    }
    for (int i = 0; i < 4; i++) tick(700);
    draw();
    CHECK(shown_in(tr(STR_LINK_HUB_SILENT), RGB_RED), "no answer to a fix: the Hub is silent");
}

/* Nobody can say whether the fix went out: a power toggle must not be offered again before the
 * list, with the device's state, is there */
static void test_unsure(void) {
    printf("[*] a fix without an answer\n");
    open_list();
    for (int i = 0; i < 3; i++) ui_help_handle_key(108); /* the amplifier's power toggle */
    forget_sent();
    hubside_no_answer(true);
    ui_help_handle_key(28);
    to_hub(2);
    to_remote();
    draw();
    int before = hubside_fixes();
    CHECK(shown_in(tr(STR_LINK_HUB_SILENT), RGB_RED) && !shown("Failed"), "the row says that the Hub does not answer, not that it failed");
    hubside_no_answer(false);
    ui_help_handle_key(28);
    CHECK(sent(RF_MSG_FIX_REQUEST) == 0, "OK again sends nothing yet");
    tick(2100);
    CHECK(sent(RF_MSG_FIX_REQUEST) == 1 && s_sent[s_sent_n - 1].payload[0] == RF_FIX_LIST, "the list is asked for");
    ui_help_handle_key(28);
    CHECK(sent(RF_MSG_FIX_REQUEST) == 1, "nor while it comes");
    to_hub(8);
    to_remote();
    draw();
    CHECK(!shown(tr(STR_LINK_HUB_SILENT)) && hubside_fixes() == before, "the new list speaks");
    ui_help_handle_key(28);
    CHECK(sent(RF_MSG_FIX_REQUEST) == 1 && s_sent[s_sent_n - 1].payload[0] == RF_FIX_POWER, "and the fix can be picked again");
    forget_sent();
    for (int i = 0; i < 3; i++) tick(700); /* nor did anybody hear that one */
    tick(2100);
    for (int i = 0; i < 3; i++) tick(700); /* and no new list */
    draw();
    CHECK(shown("Everything") && shown(tr(STR_FIX_NO_LIST)) && !shown("AV Receiver") && sent(RF_MSG_HELP_REQUEST) == 0,
          "no new list either: the old one is not offered, nothing starts by itself");
}

static void test_close(void) {
    printf("[*] the list does not stay for ever\n");
    open_list();
    for (int i = 0; i < 3; i++) ui_help_handle_key(108);
    fb_set_blank(true);
    CHECK(!ui_help_active(), "the screen goes off: the list closes, so OK is for the activity");
    fb_set_blank(false);
    open_help();
    fb_set_blank(true);
    CHECK(!ui_help_active(), "also while the list loads");
    fb_set_blank(false);
    g_screen_dirty = false;

    open_list();
    tick(29000);
    CHECK(ui_help_active(), "29 s without a key: still there");
    ui_help_handle_key(108);
    tick(29000);
    CHECK(ui_help_active(), "a key starts the time again");
    ui_help_handle_key(106);
    tick(29000);
    CHECK(ui_help_active(), "so does another page");
    tick(1100);
    CHECK(!ui_help_active() && g_current_view == VIEW_DEVICES, "30 s: the activity's screen");

    open_list();
    ui_help_handle_key(108);
    forget_sent();
    ui_help_handle_key(28);
    hub_says(RF_FIXST_HEARD, "", 0);
    tick(29900);
    CHECK(ui_help_active(), "a fix on its way keeps it open");
    hub_says(RF_FIXST_SENT, "", 0);
    tick(2100);
    to_hub(8);
    to_remote();
    tick(29000);
    CHECK(ui_help_active(), "and its result is there to read");
    tick(1100);
    CHECK(!ui_help_active(), "then it closes");

    open_help();
    to_hub(8);
    to_remote();
    ui_help_handle_key(28); /* "Everything" */
    help_status(RF_HELP_STARTED);
    fb_set_blank(true);
    tick(40000);
    CHECK(ui_help_active(), "the whole Help goes on with the screen off, as before");
    fb_set_blank(false);
    ui_help_close();
}

static void test_fallback(void) {
    printf("[*] the whole Help\n");
    open_help();
    for (int i = 0; i < 2; i++) tick(700);
    CHECK(sent(RF_MSG_FIX_REQUEST) == 3 && sent(RF_MSG_HELP_REQUEST) == 0, "a silent Hub is asked three times");
    tick(700);
    CHECK(sent(RF_MSG_HELP_REQUEST) == 1, "then Help is what it was: an older Hub knows no fixes");
    draw();
    CHECK(shown(tr(STR_FIX_LOADING)) == 0 && ui_help_active(), "with its own screen");

    g_no_screen_mode = true;
    open_help();
    CHECK(sent(RF_MSG_HELP_REQUEST) == 1 && sent(RF_MSG_FIX_REQUEST) == 0, "a remote without a screen: the whole Help at once, nobody sees a list");
    g_no_screen_mode = false;

    /* A Hub that answered: the user opened Help to choose, nothing starts by itself */
    hubside_help("{\"devices\":[]}");
    open_help();
    to_hub(2);
    to_remote();
    draw();
    CHECK(sent(RF_MSG_HELP_REQUEST) == 0 && shown("Everything") && !shown(tr(STR_FIX_NO_LIST)), "no fix to offer: \"Everything\" to choose");
    hubside_help("not JSON");
    open_help();
    to_hub(2);
    to_remote();
    draw();
    CHECK(sent(RF_MSG_HELP_REQUEST) == 0 && shown("Everything") && shown_in(tr(STR_FIX_NO_LIST), RGB_YELLOW),
          "no list from the Hub: \"Everything\" to choose, and that the list did not load");
    ui_help_handle_key(108);
    ui_help_handle_key(28);
    CHECK(sent(RF_MSG_HELP_REQUEST) == 1 && sent(RF_MSG_FIX_REQUEST) == 0, "OK is the whole Help");

    hubside_help(LIST);
    open_help();
    to_hub(8);
    to_remote_losing(1, 7); /* only "heard" */
    tick(3000);
    CHECK(sent(RF_MSG_HELP_REQUEST) == 0 && sent(RF_MSG_FIX_REQUEST) == 0, "a Hub that heard the request has time for the list");
    tick(3100);
    draw();
    CHECK(sent(RF_MSG_HELP_REQUEST) == 0 && shown("Everything") && shown(tr(STR_FIX_NO_LIST)), "but not for ever: \"Everything\" to choose");

    open_list();
    forget_sent();
    ui_help_handle_key(28);
    CHECK(sent(RF_MSG_HELP_REQUEST) == 1 && sent(RF_MSG_FIX_REQUEST) == 0, "\"Everything\" is the whole Help");
    rf_frame_t f;
    uint8_t p[25] = { RF_HELP_STARTED };
    rf_build_frame(&f, 1, RF_MSG_HELP_STATUS, 230, 0, p, 25);
    handle_hub_frame_remote(&f);
    uint8_t q[25] = { RF_HELP_QUESTION, 0, 1, 'a', 'm', 'p' };
    rf_build_frame(&f, 1, RF_MSG_HELP_STATUS, 231, 0, q, 25);
    handle_hub_frame_remote(&f);
    draw();
    CHECK(shown("AV Receiver") && shown(tr(STR_HELP_IS_IT_ON)), "with its questions about toggles");

    open_list();
    ui_help_handle_key(158);
    CHECK(!ui_help_active(), "Back closes the list");
    open_list();
    ui_help_handle_tap(20, UI_CONTENT_Y + 10);
    CHECK(!ui_help_active(), "and so does a tap on its heading");
    open_list();
    forget_sent();
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "3");
    tick(100);
    read_sent();
    CHECK(!ui_help_active() && s_sent_n == 0, "another activity runs: the list closes");
}

int main(void) {
    printf("[*] test_remote_steps\n");
    char path[] = "/tmp/hng_steps_XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return 1;
    close(fd);
    g_fb_size = FB_SIZE;
    g_fb_mem = calloc(1, FB_SIZE);
    if (!g_fb_mem) return 1;
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
    g_rf_fd = sv[0];
    s_radio = sv[1];
    g_rf_link_connected = true;
    g_remote_slot = 1;
    g_screen_on = true;
    g_initial_sync_received = true;
    g_rf_device_count = 3;
    const char *dev[3][2] = { { "tv", "Samsung TV" }, { "amp", "AV Receiver" }, { "box", "Living Box" } };
    for (int i = 0; i < 3; i++) {
        snprintf(g_rf_devices[i].id, sizeof(g_rf_devices[i].id), "%s", dev[i][0]);
        snprintf(g_rf_devices[i].name, sizeof(g_rf_devices[i].name), "%s", dev[i][1]);
    }
    hubside_start(path);

    test_steps();
    test_steps_if();
    test_steps_wake();
    test_list();
    test_list_frames();
    test_long_ids();
    hubside_help(LIST);
    test_fix();
    test_unsure();
    test_close();
    test_fallback();
    CHECK(s_frames_valid, "each frame has a type the other side lets through");

    unlink(path);
    if (failures) {
        printf("[-] test_remote_steps: %d failure(s)\n", failures);
        return 1;
    }
    printf("[+] test_remote_steps passed\n");
    return 0;
}
