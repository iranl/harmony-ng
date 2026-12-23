/*
 * test_remote_gestures.c - The gesture screen of the touch remotes (roadmap 2.6). The handle at the
 * bottom of the running activity's commands pulls it up, the one at its top pulls it down. A swipe
 * up, down, left or right goes to the Hub as the key SwipeUp, SwipeDown, SwipeLeft or SwipeRight
 * (RF_KEY_SWIPE_*) once the finger went far enough, held until the finger lifts; a tap is a press
 * and a release of Tap. A key the Hub's button list binds to an activity or to Help acts as the
 * same hard key would. The screen follows the Hub as the number pad does. RF frames go to a pipe
 * and are decoded; touches are handed over as the main loop does (down, moves, up).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/utsname.h>

/* uname, wrapped (-Wl,--wrap=uname): the version report's RF_CAP_TIME64_KERNEL is checked against
 * a release the test sets, not the host's kernel. NULL: the real uname */
static const char *s_fake_release;
int __real_uname(struct utsname *u);
int __wrap_uname(struct utsname *u) {
    int rc = __real_uname(u);
    if (rc == 0 && s_fake_release) {
        strncpy(u->release, s_fake_release, sizeof(u->release) - 1);
        u->release[sizeof(u->release) - 1] = '\0';
    }
    return rc;
}

#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_input.h"
#include "remote/remote_rf.h"
#include "remote/remote_rf_sync.h"
#include "remote/remote_config.h"
#include "remote/remote_fb.h"
#include "rf_proto.h"

static int s_rx_fd = -1;
static int s_failures = 0;

#define CHECK(cond, msg) do { \
    if (cond) printf("  [ok] %s\n", msg); \
    else { printf("  [FAIL] %s\n", msg); s_failures++; } \
} while (0)

typedef struct { uint16_t key; uint8_t state; } key_frame_t;

/* The key frames written since the last call */
static int drain(key_frame_t *out, int max) {
    uint8_t f[32];
    int n = 0;
    while (read(s_rx_fd, f, sizeof(f)) == (ssize_t)sizeof(f)) {
        if (f[5] != RF_MSG_BUTTON_PRESS) continue;
        if (n < max) out[n++] = (key_frame_t){ (uint16_t)((f[7] << 8) | f[8]), f[9] };
    }
    return n;
}

/* A touch as the main loop hands it over: down, moves in steps of 10 px, then up. The gesture
 * code is asked first; a touch it does not take goes to the tap handler at its end. */
static void touch_path(int x0, int y0, int x1, int y1, bool lift) {
    g_touch_down_x = x0;
    g_touch_down_y = y0;
    bool taken = gestures_touch_down(x0, y0);
    int steps = (abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0)) / 10;
    for (int i = 1; i <= steps && taken; i++)
        gestures_touch_move(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps);
    if (!lift) return;
    if (!gestures_touch_up(x1, y1)) handle_screen_touch_tap(x1, y1);
}

static void touch(int x0, int y0, int x1, int y1) {
    touch_path(x0, y0, x1, y1, true);
}

/* ACTIVITY_SYNC from the Hub, short id format: id, NUL, name at payload[3], state at [24] */
static void hub_activity(const char *id, uint8_t state) {
    static uint8_t seq = 1;
    uint8_t p[25] = {0};
    memcpy(p, id, strlen(id) < 2 ? strlen(id) : 2);
    strncpy((char *)&p[3], "Act", 20);
    p[24] = state;
    rf_frame_t rf;
    rf_build_frame(&rf, 1, RF_MSG_ACTIVITY_SYNC, seq++, 0, p, 25);
    handle_hub_frame_remote(&rf);
}

static void running(const char *id) {
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", id);
}

#define HANDLE_X (FB_WIDTH / 2)
#define HANDLE_Y (FB_HEIGHT - GESTURE_PULL_H / 2)
#define PAD_X    (FB_WIDTH / 2)
#define PAD_Y    200

static int s_haptic_taps;
void __wrap_remote_haptic_tap(void) { s_haptic_taps++; }

int main(void) {
    printf("[*] test_remote_gestures\n");

    int p[2];
    if (pipe(p) != 0) { perror("pipe"); return 1; }
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    fcntl(p[1], F_SETFL, O_NONBLOCK);
    s_rx_fd = p[0];
    g_rf_fd = p[1];
    g_remote_slot = 1;
    g_screen_on = true;
    g_touch_enabled = true;
    g_physical_nav_enabled = false;
    g_key_hint_pending = false;
    g_rf_link_connected = true;
    g_touch_sensitivity = 2;
    key_frame_t kf[16];

    /* The keys and the names the Hub gives them (rf_keymap.c map_button_code, rf_proto.h) */
    static const uint16_t want[GESTURE_COUNT] = { 0x0FF6, 0x0FF7, 0x0FF8, 0x0FF9, 0x0FFA };
    static const char *const names[GESTURE_COUNT] = { "SwipeUp", "SwipeDown", "SwipeLeft", "SwipeRight", "Tap" };
    int codes_ok = 1;
    for (int g = 0; g < GESTURE_COUNT; g++)
        if (gesture_key_code(g) != want[g] || strcmp(rf_short_button_name(want[g]), names[g]) != 0) codes_ok = 0;
    CHECK(codes_ok && gesture_key_code(-1) == 0 && gesture_key_code(GESTURE_COUNT) == 0,
          "key codes 0x0FF6..0x0FFA, named SwipeUp, SwipeDown, SwipeLeft, SwipeRight, Tap");

    /* The direction: none below the threshold, else the axis the finger went furthest along */
    int t = gestures_threshold();
    CHECK(gestures_direction(0, -(t - 1)) == -1 && gestures_direction(t - 5, 0) == -1, "shorter than the threshold: no swipe");
    CHECK(gestures_direction(0, -t) == GESTURE_UP && gestures_direction(5, t + 10) == GESTURE_DOWN &&
          gestures_direction(-t - 10, 8) == GESTURE_LEFT && gestures_direction(t, -3) == GESTURE_RIGHT,
          "up, down, left and right");
    CHECK(gestures_direction(50, -60) == GESTURE_UP && gestures_direction(-60, 50) == GESTURE_LEFT,
          "a diagonal goes to the axis it went furthest along");
    g_touch_sensitivity = 1;
    int low = gestures_threshold();
    g_touch_sensitivity = 3;
    int high = gestures_threshold();
    g_touch_sensitivity = 2;
    CHECK(low > t && t > high, "Touch Sensitivity: Low needs a longer swipe, High a shorter one");

    /* No activity, or touch off: no handle, no screen */
    running("-1");
    g_current_view = VIEW_DEVICES;
    CHECK(!gestures_available() && !gestures_open() && activity_screen_bottom() == FB_HEIGHT,
          "no gesture screen without a running activity, the hero card goes to the bottom");
    touch(HANDLE_X, HANDLE_Y, HANDLE_X, HANDLE_Y);
    CHECK(g_current_view == VIEW_DEVICES, "the handle does nothing without an activity");
    running("40001");
    g_touch_enabled = false;
    CHECK(!gestures_available() && !gestures_pull_handle_at(HANDLE_X, HANDLE_Y), "no gesture screen with touch off");
    g_touch_enabled = true;
    CHECK(gestures_available() && activity_screen_bottom() == FB_HEIGHT - GESTURE_PULL_H,
          "with an activity the hero card ends above the handle");

    g_theme.footer_navigation = true;
    touch(75, 310, 75, 310);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER, "left footer takes precedence over the old handle");
    g_current_view = VIEW_DEVICES;
    touch(165, 310, 165, 310);
    CHECK(g_menu_open && g_current_view == VIEW_DEVICES, "right footer opens the menu");
    ui_menu_close();
    touch(120, 310, 120, 310);
    CHECK(g_current_view == VIEW_GESTURES && drain(kf, 16) == 0, "centre footer opens gestures");
    g_current_view = VIEW_DEVICES;
    g_theme.footer_navigation = false;

    /* The handle: below the last row of commands, in the middle */
    CHECK(gestures_pull_handle_at(HANDLE_X, HANDLE_Y) && !gestures_pull_handle_at(10, HANDLE_Y) &&
          !gestures_pull_handle_at(HANDLE_X, UI_CONTENT_Y + 7 * LIST_ROW_H), "the handle sits below the last row, in the middle");
    g_current_view = VIEW_ACTIVITIES;
    CHECK(!gestures_pull_handle_at(HANDLE_X, HANDLE_Y), "home has no handle");

    /* A tap on the handle pulls the screen up; a swipe up from it too; a sideways swipe does not */
    g_current_view = VIEW_DEVICES;
    touch(HANDLE_X, HANDLE_Y, HANDLE_X, HANDLE_Y);
    CHECK(g_current_view == VIEW_GESTURES && drain(kf, 16) == 0, "a tap on the handle opens the gesture screen");
    g_current_view = VIEW_DEVICES;
    touch(HANDLE_X, HANDLE_Y, HANDLE_X + 4, HANDLE_Y - 80);
    CHECK(g_current_view == VIEW_GESTURES && drain(kf, 16) == 0, "a swipe up from the handle opens it");
    g_current_view = VIEW_DEVICES;
    touch(HANDLE_X - 40, HANDLE_Y, HANDLE_X + 60, HANDLE_Y - 5);
    CHECK(g_current_view == VIEW_DEVICES, "a sideways swipe from the handle does not");

    /* A swipe goes down when the finger passed the threshold, before it lifts, and up when it
     * lifts; nothing more while it keeps moving */
    gestures_open();
    drain(kf, 16);
    touch_path(PAD_X, PAD_Y, PAD_X, PAD_Y - (t - 20), false);
    CHECK(drain(kf, 16) == 0, "nothing before the finger went far enough");
    gestures_touch_move(PAD_X, PAD_Y - t - 5);
    int n = drain(kf, 16);
    CHECK(n == 1 && kf[0].key == 0x0FF6 && kf[0].state == 0x01, "past the threshold SwipeUp goes down while the finger is still on");
    CHECK(g_held_rf_code == 0x0FF6, "and is held: the hold frames follow while the finger stays");
    gestures_touch_move(PAD_X + 100, PAD_Y - t - 5); /* on to the right: still the one swipe */
    gestures_touch_move(PAD_X, PAD_Y + 100);
    CHECK(drain(kf, 16) == 0, "a finger that goes on moving sends no other key");
    gestures_touch_up(PAD_X, PAD_Y + 100);
    n = drain(kf, 16);
    CHECK(n == 1 && kf[0].key == 0x0FF6 && kf[0].state == 0x00 && g_held_rf_code == 0, "the release goes out when the finger lifts");
    CHECK(g_current_view == VIEW_GESTURES, "the screen stays up after a swipe");

    touch(PAD_X, PAD_Y, PAD_X, PAD_Y + 90);
    n = drain(kf, 16);
    CHECK(n == 2 && kf[0].key == 0x0FF7 && kf[1].key == 0x0FF7 && kf[0].state == 1 && kf[1].state == 0, "a swipe down sends SwipeDown");
    touch(PAD_X, PAD_Y, PAD_X - 90, PAD_Y);
    n = drain(kf, 16);
    CHECK(n == 2 && kf[0].key == 0x0FF8 && kf[1].key == 0x0FF8, "a swipe left sends SwipeLeft (not Back)");
    CHECK(g_current_view == VIEW_GESTURES, "a left-to-right or right-to-left swipe does not leave the screen");
    touch(PAD_X - 90, PAD_Y, PAD_X + 30, PAD_Y);
    n = drain(kf, 16);
    CHECK(n == 2 && kf[0].key == 0x0FF9 && kf[1].key == 0x0FF9 && g_current_view == VIEW_GESTURES, "a swipe right sends SwipeRight");

    /* A tap: press and release at once; a short move is neither tap nor swipe */
    touch(PAD_X, PAD_Y, PAD_X + 3, PAD_Y - 2);
    n = drain(kf, 16);
    CHECK(n == 2 && kf[0].key == 0x0FFA && kf[0].state == 1 && kf[1].key == 0x0FFA && kf[1].state == 0, "a tap sends Tap press then release");
    touch(PAD_X, PAD_Y, PAD_X, PAD_Y - 35);
    CHECK(drain(kf, 16) == 0, "a short move sends nothing");

    /* The mark under the finger, as the stock pad's: drawn where the finger is, gone at the lift */
    {
        const int mx = 60, my = PAD_Y + 20;
        render_frame();
        uint16_t before = g_backbuffer[my * FB_WIDTH + mx];
        g_screen_dirty = false;
        touch_path(mx - 20, my, mx, my, false);
        CHECK(g_screen_dirty, "a finger on the pad asks for a redraw");
        render_frame();
        uint16_t under = g_backbuffer[my * FB_WIDTH + mx];
        CHECK(under != before, "the mark is drawn under the finger");
        gestures_touch_up(mx, my);
        drain(kf, 16);
        render_frame();
        CHECK(g_backbuffer[my * FB_WIDTH + mx] == before, "it goes when the finger lifts");
    }

    /* The status bar keeps its own taps (the gear opens the menu) */
    CHECK(!gestures_touch_down(10, 10), "a touch on the status bar is not a gesture");
    touch(10, 10, 10, 10);
    CHECK(g_menu_open && drain(kf, 16) == 0, "the gear still opens the menu on the gesture screen");
    CHECK(!gestures_touch_down(PAD_X, PAD_Y), "with the menu open the pad takes no touch");
    ui_menu_close();

    /* The top handle: a tap or a swipe down from it closes the screen, a swipe up from it does not */
    touch(PAD_X, UI_CONTENT_Y + 10, PAD_X, UI_CONTENT_Y + 12);
    CHECK(g_current_view == VIEW_DEVICES && drain(kf, 16) == 0, "a tap on the top handle goes back to the commands");
    gestures_open();
    touch(PAD_X, UI_CONTENT_Y + 10, PAD_X, UI_CONTENT_Y + 100);
    CHECK(g_current_view == VIEW_DEVICES && drain(kf, 16) == 0, "a swipe down from the top handle goes back, no key sent");
    gestures_open();
    touch(PAD_X, UI_CONTENT_Y + 20, PAD_X - 80, UI_CONTENT_Y + 22);
    CHECK(g_current_view == VIEW_GESTURES && drain(kf, 16) == 0, "a sideways swipe from the top handle stays and sends nothing");
    CHECK(ui_go_back() && g_current_view == VIEW_DEVICES, "Back (touch off) goes to the commands");

    /* A swipe held while the Hub switches the activity: the release still goes out */
    gestures_open();
    touch_path(PAD_X, PAD_Y, PAD_X, PAD_Y + 90, false);
    drain(kf, 16);
    remote_follow_hub_activity("40002");
    gestures_touch_up(PAD_X, PAD_Y + 90);
    n = drain(kf, 16);
    CHECK(g_current_view == VIEW_DEVICES && n == 1 && kf[0].key == 0x0FF7 && kf[0].state == 0,
          "a key held over a switch is released when the finger lifts");
    running("40001");

    /* The Hub reporting the activity again keeps the screen; another one or a stop leaves it */
    gestures_open();
    CHECK(remote_view_follows_hub(), "the gesture screen follows the Hub");
    remote_follow_hub_activity("40001");
    CHECK(g_current_view == VIEW_GESTURES, "the same activity keeps the gesture screen");
    remote_follow_hub_activity("40002");
    CHECK(g_current_view == VIEW_DEVICES, "another activity ends on its own screen");
    gestures_open();
    remote_follow_hub_activity("-1");
    CHECK(g_current_view == VIEW_ACTIVITIES, "a stopped activity goes home");

    /* During a config sync the report sets the activity under the sync screen: the screen of the
     * same activity stays, another activity or a stop does not leave it up */
    g_initial_sync_received = true;
    running("1");
    gestures_open();
    g_is_syncing_config = true;
    hub_activity("1", RF_ACT_SYNC_COMPLETE);
    CHECK(g_current_view == VIEW_GESTURES, "during a sync a report of the same activity keeps the screen");
    hub_activity("2", RF_ACT_SYNC_COMPLETE);
    CHECK(g_current_view == VIEW_DEVICES && strcmp(g_active_activity_id, "2") == 0,
          "during a sync a report of another activity leaves it for that activity's screen");
    gestures_open();
    hub_activity("-1", RF_ACT_SYNC_COMPLETE);
    CHECK(g_current_view == VIEW_ACTIVITIES, "during a sync a power off leaves it for home");
    g_is_syncing_config = false;
    g_current_view = VIEW_GESTURES; /* left up with no activity */
    drain(kf, 16);
    touch(PAD_X, PAD_Y, PAD_X, PAD_Y);
    touch(PAD_X, PAD_Y, PAD_X, PAD_Y - 90);
    CHECK(drain(kf, 16) == 0, "left up without an activity, the screen sends nothing");
    running("40001");

    /* With the bottom keys driving the screen: Prev Tab goes back down to the commands, Next Tab
     * on to the number pad, as from the commands */
    g_physical_nav_enabled = true;
    gestures_open();
    handle_navigation_key(149, 1); /* Prev tab */
    CHECK(g_current_view == VIEW_DEVICES, "Prev tab goes from the gesture screen to the commands");
    gestures_open();
    handle_navigation_key(203, 1); /* Next tab */
    CHECK(g_current_view == VIEW_NUMPAD, "Next tab goes from the gesture screen to the number pad");
    g_physical_nav_enabled = false;

    /* A gesture bound to an activity, or to Help, acts on the remote as a hard key would */
    init_act_triggers();
    rf_button_t trig = { .context_id = "40002", .label = "SwipeUp", .context_type = 0x00, .action_type = 0x02 };
    add_act_trigger(&trig);
    rf_button_t help = { .context_id = "40001", .label = "Tap", .context_type = 0x00, .action_type = 0x04 };
    add_act_trigger(&help);
    g_confirm_activity = true;
    g_confirm_pending_rf_code = 0;
    gestures_open();
    drain(kf, 16);
    touch(PAD_X, PAD_Y, PAD_X, PAD_Y - 90);
    CHECK(drain(kf, 16) == 0 && g_is_switching_activity && strcmp(g_switching_target_id, "40002") == 0,
          "touch-only confirm_activity does not block unflagged gesture trigger");
    g_is_switching_activity = false;
    g_confirm_key_count = 1;
    g_confirm_keys[0].code = 0x0FF6;
    snprintf(g_confirm_keys[0].ctx, sizeof(g_confirm_keys[0].ctx), "%s", "40001");
    gestures_open();
    touch(PAD_X, PAD_Y, PAD_X, PAD_Y - 90);
    CHECK(drain(kf, 16) == 0 && g_confirm_pending_rf_code == 0x0FF6 && !g_is_switching_activity && g_held_rf_code == 0,
          "a flagged swipe bound to an activity asks to confirm and sends no key");
    touch(PAD_X, PAD_Y, PAD_X, PAD_Y - 90);
    CHECK(drain(kf, 16) == 0 && g_is_switching_activity && strcmp(g_switching_target_id, "40002") == 0,
          "a second swipe starts the switch");
    g_confirm_key_count = 0;
    g_is_switching_activity = false;
    g_confirm_activity = false;
    gestures_open();
    touch(PAD_X, PAD_Y, PAD_X, PAD_Y);
    CHECK(drain(kf, 16) == 0 && ui_help_active(), "a tap bound to Help opens the Help screen");
    ui_help_close();
    init_act_triggers();

    /* The version report says the remote has the gesture screen (VERSION_REPORT payload[5]) */
    uint8_t f[32];
    while (read(s_rx_fd, f, sizeof(f)) == (ssize_t)sizeof(f)) {}
    send_version_report_rf();
    int caps_hi = -1;
    while (read(s_rx_fd, f, sizeof(f)) == (ssize_t)sizeof(f))
        if (f[5] == RF_MSG_VERSION_REPORT) caps_hi = f[7 + 5];
    CHECK(caps_hi >= 0 && ((caps_hi << 8) & RF_CAP_GESTURES), "the version report has RF_CAP_GESTURES in payload[5]");
    CHECK(caps_hi >= 0 && ((caps_hi << 8) & RF_CAP_SLEEP_TIMER), "beside RF_CAP_SLEEP_TIMER, the other bit of that byte (#346)");
    CHECK(caps_hi >= 0 && ((caps_hi << 8) & RF_CAP_BUTTON_LAYOUT) && ((caps_hi << 8) & RF_CAP_ACT_UI_OPTS),
          "and RF_CAP_BUTTON_LAYOUT and RF_CAP_ACT_UI_OPTS (layout byte, confirm keys, favourites, 32 devices)");
    /* RF_CAP_TIME64_KERNEL from the running kernel (release 5 or newer), not from the build: the
     * report sent on the stock 2.6.37 kernel, then on the Linux 6.18 system (uname wrapped) */
    static const char *const releases[] = {"2.6.37-ge384483", "6.18.65-harmony"};
    for (int k = 0; k < 2; k++) {
        s_fake_release = releases[k];
        while (read(s_rx_fd, f, sizeof(f)) == (ssize_t)sizeof(f)) {}
        send_version_report_rf();
        int hi = -1, app_api = -1, theme_api = -1;
        while (read(s_rx_fd, f, sizeof(f)) == (ssize_t)sizeof(f))
            if (f[5] == RF_MSG_VERSION_REPORT) { hi = f[7 + 5]; app_api = f[7 + 10]; theme_api = f[7 + 11]; }
        if (k == 1)
            CHECK(app_api == RF_REMOTE_PLUGIN_API && theme_api == RF_REMOTE_THEME_API,
                  "payload[10] and payload[11]: the app and theme API on the Linux 6.18 kernel");
        CHECK(hi >= 0 && (((hi << 8) & RF_CAP_TIME64_KERNEL) != 0) == (k == 1),
              k ? "RF_CAP_TIME64_KERNEL set on the Linux 6.18 kernel" : "RF_CAP_TIME64_KERNEL not set on the stock 2.6.37 kernel");
        CHECK(hi >= 0 && ((hi << 8) & RF_CAP_GESTURES), "the other bits stay");
    }
    s_fake_release = NULL;
    /* VERSION_REPORT payload[6]: the root file system's shared C library as RF_LIBC_ID (uClibc-ng
     * 1.0.N is N), from the link libc.so.0 -> libuClibc-<version>.so, with both loader names
     * present; only on the Linux 6.18 kernel (the stock system's /lib has another C library) */
    {
        char libdir[] = "/tmp/test_remote_libc_XXXXXX";
        CHECK(mkdtemp(libdir) != NULL, "a directory for the fake /lib");
        g_rf_libc_dir = libdir;
        char p0[300], p1[300], pc[300];
        snprintf(p0, sizeof(p0), "%s/ld-uClibc.so.0", libdir);
        snprintf(p1, sizeof(p1), "%s/ld-uClibc.so.1", libdir);
        snprintf(pc, sizeof(pc), "%s/libc.so.0", libdir);
        /* each case: which loaders exist, what libc.so.0 is (a link target, "" for a plain file,
         * NULL for none), the byte wanted on the 6.18 kernel */
        static const struct {
            bool ld0, ld1;
            const char *libc;
            int want;
            const char *what;
        } cases[] = {
            { true, true, "libuClibc-1.0.59.so", 59, "uClibc-ng 1.0.59" },
            { true, true, "libuClibc-1.0.60.so", 60, "another version: another byte" },
            { true, true, "/lib/libuClibc-1.0.59.so", 59, "an absolute link" },
            { false, true, "libuClibc-1.0.59.so", 0, "no ld-uClibc.so.0" },
            { true, false, "libuClibc-1.0.59.so", 0, "no ld-uClibc.so.1" },
            { true, true, NULL, 0, "no libc.so.0" },
            { true, true, "", 0, "libc.so.0 a plain file: version unknown" },
            { true, true, "libuClibc-0.9.30.1.so", 0, "the stock uClibc 0.9.30.1" },
            { true, true, "libuClibc-1.1.2.so", 0, "uClibc-ng 1.1: no RF_LIBC_ID" },
            { true, true, "libuClibc-1.0.59.so.bak", 0, "not a .so name" },
            { true, true, "!libuClibc-1.0.59.so", 0, "a link whose library is missing" },
        };
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            unlink(p0); unlink(p1); unlink(pc);
            if (cases[c].ld0) { FILE *lf = fopen(p0, "w"); if (lf) fclose(lf); }
            if (cases[c].ld1) { FILE *lf = fopen(p1, "w"); if (lf) fclose(lf); }
            if (cases[c].libc && cases[c].libc[0]) {
                char tgt[300];
                const char *t = cases[c].libc;
                bool dangling = t[0] == '!';
                if (dangling) t++;
                if (t[0] == '/') { snprintf(tgt, sizeof(tgt), "%s%s", libdir, t + 4); t = tgt; }
                /* the link's target exists, as on the remote */
                char real[400];
                snprintf(real, sizeof(real), "%s/%s", libdir, strrchr(t, '/') ? strrchr(t, '/') + 1 : t);
                if (dangling) unlink(real);
                else { FILE *lf = fopen(real, "w"); if (lf) fclose(lf); }
                CHECK(symlink(t, pc) == 0, "libc.so.0 link made");
            } else if (cases[c].libc) {
                FILE *lf = fopen(pc, "w"); if (lf) fclose(lf);
            }
            for (int k = 0; k < 2; k++) {
                s_fake_release = releases[k];
                while (read(s_rx_fd, f, sizeof(f)) == (ssize_t)sizeof(f)) {}
                send_version_report_rf();
                int lib = -1, hi = -1, third = -1;
                while (read(s_rx_fd, f, sizeof(f)) == (ssize_t)sizeof(f))
                    if (f[5] == RF_MSG_VERSION_REPORT) { lib = f[7 + 6]; hi = f[7 + 5]; third = f[7 + 7]; }
                int want = k == 1 ? cases[c].want : 0;
                char msg[200];
                snprintf(msg, sizeof(msg), "%s on the %s kernel: libc byte %d (got %d)", cases[c].what,
                         k ? "Linux 6.18" : "stock", want, lib);
                CHECK(lib == want, msg);
                int want_hi = (RF_CAP_SLEEP_TIMER | RF_CAP_GESTURES | RF_CAP_BUTTON_LAYOUT | RF_CAP_ACT_UI_OPTS |
                               RF_CAP_LONG_PRESS | RF_CAP_KEY_ACK | RF_CAP_BUTTON_LABELS |
                               (k == 1 ? RF_CAP_TIME64_KERNEL : 0)) >> 8;
                CHECK(hi == want_hi, "no capability bit in payload[5] for the library");
                CHECK(third == (RF_CAP_NAV_KEYS | RF_CAP_HA_DEVICES | RF_CAP_KEY_FEEDBACK | RF_CAP_NOW_PLAYING) >> 16,
                      "payload[7]: the third capability byte");
            }
        }
        char cmd[400];
        snprintf(cmd, sizeof(cmd), "rm -rf '%s'", libdir);
        CHECK(system(cmd) == 0, "fake /lib removed");
        g_rf_libc_dir = "/lib";
        s_fake_release = NULL;
    }
    /* RF_MSG_KEY_FEEDBACK (#748): one pulse when the Hub says a long press fired, and no ACK */
    {
        rf_frame_t kf;
        uint8_t f[64];
        memset(&kf, 0, sizeof(kf));
        kf.report_id = 0x20;
        kf.dev_slot = 1;
        kf.seq = 3;
        kf.msg_type = RF_MSG_KEY_FEEDBACK;
        kf.payload[0] = RF_KEY_FEEDBACK_LONG;
        while (read(s_rx_fd, f, sizeof(f)) == (ssize_t)sizeof(f)) {}
        s_haptic_taps = 0;
        handle_hub_frame_remote(&kf);
        CHECK(s_haptic_taps == 1, "a long press the Hub reports gives one pulse");
        kf.payload[0] = 0x7F;
        handle_hub_frame_remote(&kf);
        CHECK(s_haptic_taps == 1, "a kind of feedback this version does not know gives none");
        CHECK(read(s_rx_fd, f, sizeof(f)) <= 0, "the long press feedback is not ACKed");
    }
    /* the release rule itself, on both sides of it */
    CHECK(!rf_kernel_has_time64("2.6.37"), "stock 2.6.37: no 64-bit time calls");
    CHECK(!rf_kernel_has_time64("4.19.0"), "release 4: none");
    CHECK(rf_kernel_has_time64("5.1.0"), "release 5 has them");
    CHECK(rf_kernel_has_time64("6.18.65-harmony"), "the Linux 6.18 system has them");
    CHECK(!rf_kernel_has_time64("") && !rf_kernel_has_time64(NULL), "no release: not claimed");

    printf("%s: %d failure(s)\n", s_failures ? "FAIL" : "PASS", s_failures);
    return s_failures ? 1 : 0;
}
