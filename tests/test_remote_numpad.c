/*
 * test_remote_numpad.c - The number pad of the touch remotes (roadmap 2.7): a right-to-left swipe
 * on the running activity's commands opens it, a left-to-right swipe, Back and Prev tab return. A
 * key goes to the Hub as the hard key of the remotes with a number pad (Number0..Number9,
 * NumberPlus, NumberEnter), one press and one release, which the activity's key map turns into a
 * command. RF frames go to a pipe and are decoded. A key the Hub's button list binds to an
 * activity or to Help acts as the same hard key would: the Confirm activity question, Help.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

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

/* A touch from (x0, y0) lifted at (x1, y1), as the main loop hands it over */
static void touch(int x0, int y0, int x1, int y1) {
    g_touch_down_x = x0;
    g_touch_down_y = y0;
    handle_screen_touch_tap(x1, y1);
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

/* The centre of key n, found through the hit test the tap handler uses */
static void key_centre(int n, int *x, int *y) {
    for (int yy = UI_CONTENT_Y; yy < FB_HEIGHT; yy += 2)
        for (int xx = 0; xx < FB_WIDTH; xx += 2)
            if (numpad_key_at(xx, yy) == n) {
                int x1 = xx, y1 = yy;
                while (numpad_key_at(x1 + 1, yy) == n) x1++;
                while (numpad_key_at(xx, y1 + 1) == n) y1++;
                *x = (xx + x1) / 2;
                *y = (yy + y1) / 2;
                return;
            }
    *x = *y = -1;
}

int main(void) {
    printf("[*] test_remote_numpad\n");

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

    /* The keys: 1..9, "-", 0, Enter with the codes the Hub names (rf_keymap.c map_button_code) */
    static const uint16_t want[NUMPAD_KEYS] = { 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x56, 0x27, 0x28 };
    int codes_ok = 1;
    for (int n = 0; n < NUMPAD_KEYS; n++) if (numpad_key_code(n) != want[n]) codes_ok = 0;
    CHECK(codes_ok && numpad_key_code(-1) == 0 && numpad_key_code(NUMPAD_KEYS) == 0, "key codes: 1-9, NumberPlus, 0, NumberEnter");

    /* Every key has its own place on the screen, below the status bar and above the bottom */
    int distinct = 1;
    for (int n = 0; n < NUMPAD_KEYS; n++) {
        int x, y;
        key_centre(n, &x, &y);
        if (x < 0 || y < UI_CONTENT_Y || y >= FB_HEIGHT) distinct = 0;
    }
    CHECK(distinct, "every key can be tapped");
    CHECK(numpad_key_at(2, 200) == -1 && numpad_key_at(120, 10) == -1, "the margins and the status bar are no key");

    /* No activity: no number pad, a right-to-left swipe skips to the device browser */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    g_current_view = VIEW_DEVICES;
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER, "no number pad without a running activity");

    /* A right-to-left swipe on the activity's commands opens the number pad */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "40001");
    g_current_view = VIEW_DEVICES;
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_NUMPAD, "a right-to-left swipe opens the number pad");

    /* A tap sends one press and one release of the key, nothing else */
    key_frame_t kf[16];
    drain(kf, 16);
    int x, y;
    key_centre(4, &x, &y); /* "5" */
    touch(x, y, x, y);
    int n = drain(kf, 16);
    CHECK(n == 2 && kf[0].key == 0x22 && kf[0].state == 0x01 && kf[1].key == 0x22 && kf[1].state == 0x00,
          "a tap on 5 sends Number5 press then release");
    key_centre(11, &x, &y); /* Enter */
    touch(x, y, x, y);
    n = drain(kf, 16);
    CHECK(n == 2 && kf[0].key == 0x28 && kf[1].key == 0x28, "a tap on Enter sends NumberEnter");
    touch(120, 10, 120, 10); /* the status bar: no key */
    CHECK(drain(kf, 16) == 0, "a tap outside the keys sends nothing");

    /* A swipe on the pad is no key either; right to left advances to devices, left to right returns to commands */
    touch(200, 150, 60, 150);
    CHECK(drain(kf, 16) == 0 && g_current_view == VIEW_DEVICE_BROWSER,
          "a right-to-left swipe on the pad advances to the device browser with no RF key sent");
    CHECK(numpad_open() && g_current_view == VIEW_NUMPAD, "numpad_open() re-opens the pad");
    touch(60, 150, 200, 150);
    CHECK(g_current_view == VIEW_DEVICES && drain(kf, 16) == 0, "a left-to-right swipe goes back to the commands");

    /* Back returns too */
    CHECK(numpad_open() && g_current_view == VIEW_NUMPAD, "numpad_open() opens it while an activity runs");
    CHECK(ui_go_back() && g_current_view == VIEW_DEVICES, "Back goes to the commands");

    /* The Hub reporting the activity again (a wake, a query reply) keeps the pad; an activity
     * stopped elsewhere closes it */
    numpad_open();
    CHECK(remote_view_follows_hub(), "the number pad follows the Hub");
    remote_follow_hub_activity("40001");
    CHECK(g_current_view == VIEW_NUMPAD, "the same activity keeps the number pad");
    remote_follow_hub_activity("40002");
    CHECK(g_current_view == VIEW_DEVICES, "another activity ends on its own screen, not on the pad");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    numpad_open();
    remote_follow_hub_activity("-1");
    CHECK(g_current_view == VIEW_ACTIVITIES, "a stopped activity goes home");

    /* A right-to-left swipe advances along the primary pages (home -> commands -> pad ->
     * device browser -> settings) while an activity runs, and skips commands when powered off */
    int saved_acts = g_activity_count;
    g_activity_count = 1;
    snprintf(g_activities[0].id, sizeof(g_activities[0].id), "%s", "40001");
    snprintf(g_activities[0].name, sizeof(g_activities[0].name), "Watch TV");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    g_current_view = VIEW_ACTIVITIES;
    g_selected_device_cmd = 3;
    g_confirm_pending_idx = 0;
    g_confirm_pending_deadline_ms = get_monotonic_ms() + 4000;
    show_notice("Press OK to confirm", 3000);
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_DEVICES && g_selected_device_cmd == 0 &&
          g_confirm_pending_idx == -1 && g_confirm_pending_deadline_ms == 0 &&
          g_notice_msg[0] == '\0' && g_notice_until_ms == 0,
          "a right-to-left swipe on home opens the running activity's commands and clears pending confirm");
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_NUMPAD, "a second right-to-left swipe advances to the pad");
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == -1,
          "a right-to-left swipe on the pad advances to the device browser");
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_SETTINGS && g_settings_subview == SETTINGS_VIEW_CATEGORIES,
          "a right-to-left swipe on the root device browser advances to settings");
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_SETTINGS, "a right-to-left swipe on settings stays at the end");
    touch(60, 150, 200, 150);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == -1,
          "left-to-right from settings categories returns to the device browser");
    touch(60, 150, 200, 150);
    CHECK(g_current_view == VIEW_NUMPAD, "left-to-right from the device browser returns to the pad");
    touch(60, 150, 200, 150);
    CHECK(g_current_view == VIEW_DEVICES, "left-to-right from pad returns to commands");
    touch(60, 150, 200, 150);
    CHECK(g_current_view == VIEW_ACTIVITIES, "left-to-right from commands returns to home");
    touch(60, 150, 200, 150);
    CHECK(g_current_view == VIEW_ACTIVITIES, "left-to-right on home stays on home");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    g_confirm_pending_idx = 0;
    g_confirm_pending_deadline_ms = get_monotonic_ms() + 4000;
    show_notice("Press OK to confirm", 3000);
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER && g_confirm_pending_idx == -1 &&
          g_confirm_pending_deadline_ms == 0 && g_notice_msg[0] == '\0' && g_notice_until_ms == 0,
          "a right-to-left swipe on home when powered off skips commands to device browser and clears confirm");
    g_active_activity_id[0] = '\0';
    g_current_view = VIEW_ACTIVITIES;
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER, "empty activity id also skips commands to device browser");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = 0;
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == 0,
          "a right-to-left swipe inside a device stays inside that device");
    g_browse_dev = -1;
    g_activity_count = saved_acts;

    /* The receiver's strip below the pad: a tap opens the receiver's page and Back returns. Its room
     * is there from the first frame of an activity that had one, before the state arrives */
    int saved_devs = g_rf_device_count, first_x, full_y, strip_y, wait_y;
    g_rf_device_count = 1;
    memset(&g_rf_devices[0], 0, sizeof(g_rf_devices[0]));
    snprintf(g_rf_devices[0].id, sizeof(g_rf_devices[0].id), "7");
    snprintf(g_rf_devices[0].name, sizeof(g_rf_devices[0].name), "Receiver");
    numpad_open();
    render_frame();
    key_centre(9, &first_x, &full_y);
    g_receiver = (remote_receiver_t){ .shown = true, .percent = 45, .device_id = "7", .mode = "Stereo", .signal = "PCM 2.0", .input = "TV" };
    render_frame();
    key_centre(9, &first_x, &strip_y);
    CHECK(strip_y < full_y && receiver_strip_hit(120, FB_HEIGHT - 20) && numpad_key_at(120, FB_HEIGHT - 20) == -1,
          "the receiver's strip is below the keys");
    drain(kf, 16);
    touch(120, FB_HEIGHT - 20, 120, FB_HEIGHT - 20);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == 0 && drain(kf, 16) == 0, "a tap on it opens the receiver's page");
    device_browser_back();
    CHECK(g_current_view == VIEW_NUMPAD, "and Back returns to the pad");
    usleep(3100 * 1000); /* the state counts for the activity a moment after it started */
    render_frame();
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    g_receiver.shown = false;
    render_frame();
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "40001");
    numpad_open();
    render_frame();
    key_centre(9, &first_x, &wait_y);
    CHECK(wait_y == strip_y && !receiver_strip_hit(120, FB_HEIGHT - 20), "started again: the room is kept before the state is there");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    render_frame();
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "40001");
    numpad_open();
    render_frame();
    key_centre(9, &first_x, &wait_y);
    CHECK(wait_y == full_y, "a run without a state gives the room back at the next one");

    /* Right after a switch the last activity's state may still be there: it makes no room */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "40002");
    g_receiver.shown = true;
    render_frame();
    g_receiver.shown = false;
    render_frame();
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    render_frame();
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "40002");
    numpad_open();
    render_frame();
    key_centre(9, &first_x, &wait_y);
    CHECK(wait_y == full_y, "a state of less than 3 s after a switch leaves no room behind");

    /* The activity page: the receiver's own row says it, so no strip; a page of buttons has one,
     * and whole rows of buttons above it */
    rf_activity_t saved_act = g_rf_activities[0];
    int saved_act_count = g_rf_activity_count, saved_screen_btns = g_rf_button_count;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "40001");
    g_rf_activity_count = 1;
    memset(&g_rf_activities[0], 0, sizeof(g_rf_activities[0]));
    snprintf(g_rf_activities[0].id, sizeof(g_rf_activities[0].id), "40001");
    g_rf_activities[0].dev_count = 1;
    g_receiver.shown = true;
    g_current_view = VIEW_DEVICES;
    render_frame();
    CHECK(receiver_strip_h() == 0, "a page with the receiver's row has no strip");
    g_rf_activities[0].dev_count = 0;
    CHECK(receiver_strip_h() > 0, "without that row it has one");
    g_rf_activities[0].dev_count = 1;
    bool saved_config = g_has_hub_config;
    g_has_hub_config = true;
    for (int i = 0; i < 9; i++) {
        rf_button_t *b = &g_rf_buttons[g_rf_button_count++];
        memset(b, 0, sizeof(*b));
        snprintf(b->context_id, sizeof(b->context_id), "40001");
        snprintf(b->label, sizeof(b->label), "Key %d", i);
        b->context_type = RF_CTYPE_SCREEN_BTN;
        b->action_type = 1;
        b->btn_index = (uint8_t)i;
        b->width = RF_BTN_WIDTH_FULL;
    }
    int whole = 1, saved_size = g_row_size;
    for (int size = ROW_SIZE_NORMAL; size <= ROW_SIZE_XLARGE; size++) {
        g_row_size = size;
        render_frame();
        int room = activity_screen_bottom() - UI_CONTENT_Y + 6, pitch = ui_screen_btn_row_h() + 6;
        if (!receiver_strip_h() || room % pitch >= room / pitch) whole = 0;
    }
    g_row_size = saved_size;
    CHECK(whole, "a page of buttons has one, below whole rows at every row size");
    g_rf_button_count = saved_screen_btns;
    g_has_hub_config = saved_config;
    g_rf_activities[0] = saved_act;
    g_rf_activity_count = saved_act_count;

    /* The receiver's own page: the commands are under the panel and do not move while it is open,
     * also when the receiver goes off and its state goes */
    int saved_cmds = g_rf_dev_cmd_count;
    for (int i = 0; i < 6; i++) store_rf_dev_cmd(0, (uint8_t)i, "Mode");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    g_receiver.shown = false;
    render_frame();
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = 0;
    render_frame();
    int plain_y = browser_list_y();
    g_receiver.shown = true;
    render_frame();
    int panel_y = browser_list_y();
    CHECK(panel_y >= plain_y + 36, "the page's commands start under the panel");
    g_receiver.shown = false;
    CHECK(browser_list_y() == panel_y, "the state goes: no command moves before the next frame");
    render_frame();
    CHECK(browser_list_y() == panel_y, "nor after it");
    g_browse_dev = -1;
    render_frame();
    g_browse_dev = 0;
    render_frame();
    CHECK(browser_list_y() == plain_y, "opened again without a state: no empty room");
    g_browse_dev = -1;
    g_rf_dev_cmd_count = saved_cmds;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "40001");
    g_current_view = VIEW_NUMPAD;
    memset(&g_receiver, 0, sizeof(g_receiver));
    g_rf_device_count = saved_devs;

    /* A report during a config sync: the activity is set under the sync screen. The pad of the
     * same activity stays, another activity or a stop does not leave the pad up */
    g_initial_sync_received = true;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "1");
    numpad_open();
    g_is_syncing_config = true;
    hub_activity("1", RF_ACT_SYNC_COMPLETE);
    CHECK(g_current_view == VIEW_NUMPAD, "during a sync a report of the same activity keeps the pad");
    hub_activity("2", RF_ACT_SYNC_COMPLETE);
    CHECK(g_current_view == VIEW_DEVICES && strcmp(g_active_activity_id, "2") == 0,
          "during a sync a report of another activity leaves the pad for its screen");
    numpad_open();
    hub_activity("-1", RF_ACT_SYNC_COMPLETE);
    CHECK(g_current_view == VIEW_ACTIVITIES, "during a sync a power off leaves the pad for home");
    g_is_syncing_config = false;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");

    /* With the bottom keys driving the screen: Next tab from the commands opens the pad, the
     * rocker moves the selection with wrap-around, OK sends the selected key, Prev tab returns */
    g_physical_nav_enabled = true;
    g_current_view = VIEW_DEVICES;
    handle_navigation_key(203, 1); /* Next tab */
    CHECK(g_current_view == VIEW_NUMPAD, "Next tab goes from the commands to the number pad");
    g_numpad_sel = 0;
    handle_navigation_key(78, 1); /* RockerUp from the first key */
    CHECK(g_numpad_sel == NUMPAD_KEYS - 1, "RockerUp wraps to the last key");
    handle_navigation_key(74, 1); /* RockerDown */
    handle_navigation_key(74, 1);
    CHECK(g_numpad_sel == 1, "RockerDown moves on, with wrap-around");
    drain(kf, 16);
    handle_navigation_key(148, 1); /* OK */
    n = drain(kf, 16);
    CHECK(n == 2 && kf[0].key == 0x1F && kf[1].key == 0x1F, "OK sends the selected key (2)");
    handle_navigation_key(203, 1); /* Next tab */
    CHECK(g_current_view == VIEW_DEVICE_BROWSER, "Next tab goes on to the devices");
    g_current_view = VIEW_NUMPAD;
    handle_navigation_key(149, 1); /* Prev tab */
    CHECK(g_current_view == VIEW_DEVICES, "Prev tab goes back to the commands");
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = -1;
    handle_navigation_key(149, 1); /* Prev tab from the devices */
    CHECK(g_current_view == VIEW_NUMPAD, "Prev tab goes from the devices to the number pad");
    g_numpad_enabled = false;
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = -1;
    handle_navigation_key(149, 1); /* Prev tab from devices with activity running and pad off */
    CHECK(g_current_view == VIEW_DEVICES, "Prev tab from the devices with pad off goes to commands");
    g_numpad_enabled = true;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    int saved_nav_acts = g_activity_count;
    g_activity_count = 1;
    snprintf(g_activities[0].id, sizeof(g_activities[0].id), "%s", "40001");
    snprintf(g_activities[0].name, sizeof(g_activities[0].name), "Watch TV");
    g_current_view = VIEW_SETTINGS;
    g_settings_subview = SETTINGS_VIEW_CATEGORIES;
    handle_navigation_key(203, 1);
    CHECK(g_current_view == VIEW_ACTIVITIES, "with configured activities Next tab from settings goes home");
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = -1;
    handle_navigation_key(149, 1);
    CHECK(g_current_view == VIEW_ACTIVITIES, "without an activity Prev tab from the devices goes home");
    handle_navigation_key(203, 1);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == -1,
          "without an activity Next tab from home opens the devices");
    g_activity_count = 0;
    g_settings_subview = SETTINGS_VIEW_DISPLAY;
    handle_navigation_key(149, 1);
    CHECK(g_current_view == VIEW_SETTINGS && g_settings_subview == SETTINGS_VIEW_CATEGORIES,
          "without an activity or configured activities Prev tab from the devices resets settings to categories");
    handle_navigation_key(203, 1);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == -1,
          "without configured activities Next tab from settings goes to devices");
    g_activity_count = saved_nav_acts;
    /* the pad left up with no activity (an activity report during a sync): its keys send nothing */
    g_current_view = VIEW_NUMPAD;
    numpad_press(1);
    CHECK(drain(kf, 16) == 0, "without an activity a key of the pad sends nothing");

    /* A key bound to an activity (button list atype 0x02): g_confirm_activity applies ONLY to
     * touchscreen activity switches, so an unflagged key starts the switch immediately while an
     * explicit per-key confirm entry (RF_MSG_CONFIRM_KEY) asks for a second tap within 4s */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    g_physical_nav_enabled = false;
    init_act_triggers();
    rf_button_t trig = { .context_id = "40002", .label = "Number5", .context_type = 0x00, .action_type = 0x02 };
    add_act_trigger(&trig);
    rf_button_t help = { .context_id = "40001", .label = "Number1", .context_type = 0x00, .action_type = 0x04 };
    add_act_trigger(&help);
    g_confirm_activity = true;
    g_confirm_pending_rf_code = 0;
    g_confirm_pending_btn_idx = -1;
    numpad_open();
    drain(kf, 16);
    key_centre(4, &x, &y); /* "5" */
    touch(x, y, x, y);
    CHECK(drain(kf, 16) == 0 && g_is_switching_activity && strcmp(g_switching_target_id, "40002") == 0,
          "touch-only confirm_activity does not block unflagged numpad/hard activity trigger");
    g_is_switching_activity = false;
    /* Now flag Number5 (0x22) for explicit per-key confirm on active context "40001" */
    g_confirm_key_count = 1;
    g_confirm_keys[0].code = 0x22;
    snprintf(g_confirm_keys[0].ctx, sizeof(g_confirm_keys[0].ctx), "%s", "40001");
    numpad_open();
    touch(x, y, x, y);
    CHECK(drain(kf, 16) == 0 && g_confirm_pending_rf_code == 0x22 && !g_is_switching_activity,
          "explicit per-key confirm asks on first press");
    touch(x, y, x, y);
    CHECK(drain(kf, 16) == 0 && g_is_switching_activity && strcmp(g_switching_target_id, "40002") == 0,
          "a second tap starts the switch to that activity");
    g_confirm_key_count = 0;
    g_is_switching_activity = false;
    g_confirm_activity = false;
    numpad_open();
    key_centre(0, &x, &y); /* "1": Help in this activity */
    touch(x, y, x, y);
    CHECK(drain(kf, 16) == 0 && ui_help_active(), "a key bound to Help opens the Help screen");
    ui_help_close(); /* back on the activity's commands */
    numpad_open();
    key_centre(1, &x, &y); /* "2": not in the list, the Hub maps it */
    touch(x, y, x, y);
    n = drain(kf, 16);
    CHECK(n == 2 && kf[0].key == 0x1F && kf[1].key == 0x1F, "a key the Hub maps still goes to the Hub");
    /* A flagged key the Hub maps: the first press sends nothing, not even its key-up (the Hub never
     * saw the key-down); the second sends down and up */
    g_confirm_key_count = 1;
    g_confirm_keys[0].code = 0x1F;
    snprintf(g_confirm_keys[0].ctx, sizeof(g_confirm_keys[0].ctx), "%s", "40001");
    g_confirm_pending_rf_code = 0;
    remote_key_down(0x1F);
    remote_key_up(0x1F);
    CHECK(drain(kf, 16) == 0 && g_confirm_pending_rf_code == 0x1F, "a flagged key's first press and its key-up send nothing");
    remote_key_down(0x1F);
    remote_key_up(0x1F);
    n = drain(kf, 16);
    CHECK(n == 2 && kf[0].key == 0x1F && kf[1].key == 0x1F, "the second press goes to the Hub, down and up");
    /* OK (KEY_PROG1) while that key's confirm is pending sends the key, not OK's own action */
    g_current_view = VIEW_DEVICES;
    remote_key_down(0x1F);
    remote_key_up(0x1F);
    CHECK(drain(kf, 16) == 0 && g_confirm_pending_rf_code == 0x1F, "a flagged hard key waits for its confirm");
    g_physical_nav_enabled = true; /* OK is a navigation key only with physical navigation on */
    handle_navigation_key(148, 1);
    g_physical_nav_enabled = false;
    n = drain(kf, 16);
    CHECK(n == 2 && kf[0].key == 0x1F && kf[1].key == 0x1F && g_confirm_pending_rf_code == 0,
          "OK confirms the pending key: it goes to the Hub, down and up");
    /* A start key while the remote browses a device keeps the activity's confirm (here the
     * fallback's), whatever the device page says: the page turns Number5 off, the switch still waits */
    g_confirm_key_count = 2;
    g_confirm_keys[0].code = 0x22;
    g_confirm_keys[0].off = false;
    snprintf(g_confirm_keys[0].ctx, sizeof(g_confirm_keys[0].ctx), "%s", "-1");
    g_confirm_keys[1].code = 0x22;
    g_confirm_keys[1].off = true;
    snprintf(g_confirm_keys[1].ctx, sizeof(g_confirm_keys[1].ctx), "%s", "d:7");
    int saved_dev_count = g_rf_device_count;
    char saved_dev_id[sizeof(g_rf_devices[0].id)];
    snprintf(saved_dev_id, sizeof(saved_dev_id), "%s", g_rf_devices[0].id);
    if (g_rf_device_count < 1) g_rf_device_count = 1;
    snprintf(g_rf_devices[0].id, sizeof(g_rf_devices[0].id), "%s", "7");
    g_browse_dev = 0;
    g_current_view = VIEW_DEVICE_BROWSER;
    g_confirm_pending_rf_code = 0;
    g_is_switching_activity = false;
    remote_key_down(0x22);
    remote_key_up(0x22);
    CHECK(drain(kf, 16) == 0 && !g_is_switching_activity && g_confirm_pending_rf_code == 0x22,
          "browsing a device: a start key the page turns off still waits for its confirm");
    g_current_view = VIEW_DEVICE_BROWSER; /* the notice may redraw, the view stays */
    remote_key_down(0x22);
    remote_key_up(0x22);
    CHECK(g_is_switching_activity && strcmp(g_switching_target_id, "40002") == 0,
          "browsing a device: the second press starts the switch");
    g_is_switching_activity = false;
    g_rf_device_count = saved_dev_count;
    snprintf(g_rf_devices[0].id, sizeof(g_rf_devices[0].id), "%s", saved_dev_id);
    g_browse_dev = -1;
    g_current_view = VIEW_DEVICES;
    g_confirm_pending_rf_code = 0;
    g_confirm_keys[1].off = false;
    g_confirm_key_count = 0;
    init_act_triggers();

    /* An activity that opens on its number pad (startPage "numpad" in the remote map, the Hub
     * sends RF_ACT_START_NUMPAD): a switch to it, the Hub reporting it, or a tap on it in the
     * activity list lands on the pad; a left-to-right swipe still reaches the commands, and a
     * later report of the same activity leaves them up. Without the bits nothing changes. */
    int saved_rf_acts = g_rf_activity_count;
    g_rf_activity_count = 2;
    snprintf(g_rf_activities[0].id, sizeof(g_rf_activities[0].id), "%s", "40001");
    g_rf_activities[0].ui_flags = 0;
    snprintf(g_rf_activities[1].id, sizeof(g_rf_activities[1].id), "%s", "40002");
    g_rf_activities[1].ui_flags = 0;
    {
        /* the flag as the Hub sends it in a config push */
        uint8_t ap[25] = {0};
        memcpy(ap, "40002", 5);
        ap[12] = RF_ACT_START_NUMPAD;
        rf_frame_t rf;
        rf_build_frame(&rf, 1, RF_MSG_ACT_FLAGS, 200, RF_FLAG_ACK_REQ, ap, 13);
        handle_hub_frame_remote(&rf);
        g_is_syncing_config = false; /* the frame opened the sync screen: the push is over */
    }
    CHECK(g_rf_activities[1].ui_flags == RF_ACT_START_NUMPAD && g_rf_activities[0].ui_flags == 0,
          "RF_MSG_ACT_FLAGS sets the start page of its activity");
    drain(kf, 16);
    g_physical_nav_enabled = false;
    g_is_switching_activity = false;

    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    snprintf(g_switching_target_id, sizeof(g_switching_target_id), "%s", "40001");
    g_current_view = VIEW_ACTIVITIES;
    CHECK(activity_start_page() == RF_ACT_START_COMMANDS, "an activity without the bits opens on its commands");
    remote_show_switch_target();
    CHECK(g_current_view == VIEW_DEVICES, "a switch to an activity without the flag ends on its commands");

    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40002");
    snprintf(g_switching_target_id, sizeof(g_switching_target_id), "%s", "40002");
    CHECK(activity_start_page() == RF_ACT_START_NUMPAD, "the start page of the running activity is read");
    remote_show_switch_target();
    CHECK(g_current_view == VIEW_NUMPAD && numpad_is_for("40002"), "a switch to a flagged activity ends on its pad");
    touch(60, 150, 200, 150);
    CHECK(g_current_view == VIEW_DEVICES, "a left-to-right swipe on that pad reaches the commands");
    remote_follow_hub_activity("40002");
    CHECK(g_current_view == VIEW_DEVICES, "a later report of the same activity keeps the commands");
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_NUMPAD, "a right-to-left swipe from the commands opens the pad again");

    /* The Hub switching from another activity's screen (a catch-up or a live report) */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    g_current_view = VIEW_DEVICES;
    remote_follow_hub_activity("40001");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40002");
    remote_follow_hub_activity("40002");
    CHECK(g_current_view == VIEW_NUMPAD && numpad_is_for("40002"), "the Hub reporting a flagged activity lands on its pad");
    remote_follow_hub_activity("-1");
    CHECK(g_current_view == VIEW_ACTIVITIES, "a stop still goes home");

    /* A switch the progress bar ended before the Hub reported it: the pad would act in the old
       activity, so the commands */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    snprintf(g_switching_target_id, sizeof(g_switching_target_id), "%s", "40002");
    remote_show_switch_target();
    CHECK(g_current_view == VIEW_DEVICES, "a switch not yet reported by the Hub ends on the commands");

    /* The pad turned off (the activity's numpadDisabled or the remote's Number Pad setting) */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40002");
    g_rf_activities[1].ui_flags = RF_ACT_START_NUMPAD | RF_ACT_FLAG_NUMPAD_DISABLED;
    remote_show_switch_target();
    CHECK(g_current_view == VIEW_DEVICES, "with the activity's pad off: its commands");
    g_rf_activities[1].ui_flags = RF_ACT_START_NUMPAD;
    g_numpad_enabled = false;
    remote_show_switch_target();
    CHECK(g_current_view == VIEW_DEVICES, "with Number Pad off on the remote: its commands");
    g_numpad_enabled = true;

    /* An activity that opens on its favourites (startPage "favorites", RF_ACT_START_FAVORITES):
     * the same, while the grid is on and has favourites; else its commands */
    g_rf_activities[1].ui_flags = RF_ACT_START_FAVORITES;
    remote_show_switch_target();
    CHECK(g_current_view == VIEW_DEVICES, "favourites first, the grid off: its commands");
    g_rf_activities[1].ui_flags = RF_ACT_START_FAVORITES | RF_ACT_FLAG_FAVORITES_ENABLED;
    remote_show_switch_target();
    CHECK(g_current_view == VIEW_DEVICES, "favourites first, the grid on but empty: its commands");
    int saved_btns = g_rf_button_count;
    bool saved_cfg = g_has_hub_config;
    g_has_hub_config = true;
    {
        rf_button_t *b = &g_rf_buttons[g_rf_button_count++];
        memset(b, 0, sizeof(*b));
        snprintf(b->context_id, sizeof(b->context_id), "%s", "40002");
        snprintf(b->label, sizeof(b->label), "%s", "News");
        b->context_type = RF_CTYPE_FAVORITE;
        b->action_type = 0x01;
    }
    CHECK(activity_start_page() == RF_ACT_START_FAVORITES, "the favourites start page is read");
    remote_show_switch_target();
    CHECK(g_current_view == VIEW_FAVORITES && favorites_is_for("40002"), "a switch to it ends on its favourites");
    touch(60, 150, 200, 150);
    CHECK(g_current_view == VIEW_NUMPAD, "a left-to-right swipe on them goes back to the pad, the order kept");
    touch(60, 150, 200, 150);
    CHECK(g_current_view == VIEW_DEVICES, "and on to the commands");
    remote_follow_hub_activity("40002");
    CHECK(g_current_view == VIEW_DEVICES, "a later report of the same activity keeps the commands");
    g_current_view = VIEW_ACTIVITIES;
    remote_follow_hub_activity("-1");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40002");
    remote_follow_hub_activity("40002");
    CHECK(g_current_view == VIEW_FAVORITES, "the Hub reporting it lands on its favourites");
    g_rf_activities[1].ui_flags = RF_ACT_START_PAGE_MASK | RF_ACT_FLAG_FAVORITES_ENABLED;
    g_current_view = VIEW_ACTIVITIES;
    remote_show_switch_target();
    CHECK(g_current_view == VIEW_DEVICES, "an unknown start page (both bits): its commands");
    g_rf_activities[1].ui_flags = RF_ACT_START_NUMPAD | RF_ACT_FLAG_FAVORITES_ENABLED;

    /* OK on the running activity in the activity list opens its first page too (a long press on
     * its tile, then a tap, restarts it, below) */
    int saved_list = g_activity_count;
    g_activity_count = 2;
    snprintf(g_activities[0].id, sizeof(g_activities[0].id), "%s", "40001");
    snprintf(g_activities[1].id, sizeof(g_activities[1].id), "%s", "40002");
    g_current_view = VIEW_ACTIVITIES;
    request_activity_switch_with_confirm(1);
    CHECK(g_current_view == VIEW_NUMPAD && !g_is_switching_activity, "a tap on the running flagged activity opens its pad");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    g_current_view = VIEW_ACTIVITIES;
    request_activity_switch_with_confirm(0);
    CHECK(g_current_view == VIEW_DEVICES, "a tap on a running activity without the flag opens its commands");
    /* A right-to-left swipe on home still goes to the commands, the next page */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40002");
    g_current_view = VIEW_ACTIVITIES;
    touch(200, 150, 60, 150);
    CHECK(g_current_view == VIEW_DEVICES, "a right-to-left swipe on home opens the commands, as before");
    g_rf_activities[1].ui_flags = RF_ACT_START_FAVORITES | RF_ACT_FLAG_FAVORITES_ENABLED;
    g_current_view = VIEW_ACTIVITIES;
    request_activity_switch_with_confirm(1);
    CHECK(g_current_view == VIEW_FAVORITES, "a tap on the running activity opens its favourites");

    /* A tap on the running activity's tile opens it, as before; a long press asks to restart it
     * (#534), confirmed by a tap on the same tile: no switch screen, its first page after it */
    g_current_view = VIEW_ACTIVITIES;
    ui_clear_activity_confirm();
    request_activity_tap(1, false);
    CHECK(g_confirm_pending_idx == -1 && !activity_confirm_is_restart() && g_current_view == VIEW_FAVORITES,
          "a tap on the running tile opens it, no restart asked");
    g_current_view = VIEW_ACTIVITIES;
    request_activity_tap(1, true);
    CHECK(g_confirm_pending_idx == 1 && activity_confirm_is_restart() &&
              strcmp(activity_confirm_prompt(), "Tap again to restart") == 0 && g_current_view == VIEW_ACTIVITIES,
          "a long press on the running tile arms its restart, the row asks for a tap");
    ui_clear_activity_confirm();
    CHECK(!activity_confirm_is_restart(), "cleared: no restart pending");
    request_activity_tap(1, true);
    request_activity_tap(1, false);
    CHECK(g_confirm_pending_idx == -1 && !g_is_switching_activity && g_current_view == VIEW_FAVORITES &&
              strcmp(g_notice_msg, "Restarting activity") == 0,
          "the tap after the long press restarts it: its first page, a notice, no switch screen");
    /* A switch confirm stays a switch when its activity starts from elsewhere meanwhile */
    {
        bool saved_confirm = g_confirm_activity;
        g_confirm_activity = true;
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
        g_current_view = VIEW_ACTIVITIES;
        ui_clear_activity_confirm();
        request_activity_tap(1, false);
        CHECK(g_confirm_pending_idx == 1 && !activity_confirm_is_restart(),
              "a tap on another activity asks to confirm the switch");
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40002"); /* started by the app */
        CHECK(!activity_confirm_is_restart() && strcmp(activity_confirm_prompt(), "Tap again to confirm") == 0,
              "it starts elsewhere: the row still asks to confirm, not to restart");
        g_notice_msg[0] = '\0';
        request_activity_tap(1, false);
        CHECK(g_confirm_pending_idx == -1 && strcmp(g_notice_msg, "Restarting activity") != 0,
              "the second tap opens it, no restart");
        ui_clear_activity_confirm();
        g_confirm_activity = saved_confirm;
    }

    /* Off while no activity runs (#534): a second press asks the Hub to send the power offs again */
    {
        activity_trigger_btn_t off;
        memset(&off, 0, sizeof(off));
        off.atype = 0x03;
        off.rf_key_code = 0x01EC;
        snprintf(off.button_name, sizeof(off.button_name), "%s", "PowerOff");
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "-1");
        g_current_view = VIEW_ACTIVITIES;
        g_confirm_pending_rf_code = 0;
        remote_key_trigger_press(&off, 0x01EC);
        CHECK(g_confirm_pending_rf_code == 0x01EC && strcmp(g_notice_msg, "Press again to resend Off") == 0 &&
                  !g_is_switching_activity,
              "Off while off: the first press asks for a second one");
        remote_key_trigger_press(&off, 0x01EC);
        CHECK(g_confirm_pending_rf_code == 0 && strcmp(g_notice_msg, "Sending power off again") == 0 &&
                  !g_is_switching_activity && strcmp(g_active_activity_id, "-1") == 0,
              "the second press sends the power off again: no switch screen, still off");
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40002");
    }
    g_rf_button_count = saved_btns;
    g_has_hub_config = saved_cfg;
    g_activity_count = saved_list;
    g_rf_activity_count = saved_rf_acts;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    g_current_view = VIEW_DEVICES;

    /* The page dots in the status bar: shown on all primary pages (commands, number pad,
     * optional favorites, devices, settings), hidden when Help or Sleep covers the page */
    int cur = -1;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");
    g_current_view = VIEW_DEVICES;
    int pages = activity_pages(&cur);
    CHECK(pages >= 4 && cur == 0, "the activity's commands: first page dot when no activities listed");
    numpad_open();
    CHECK(activity_pages(&cur) == pages && cur == 1, "the number pad: second page dot");
    g_current_view = VIEW_DEVICE_BROWSER;
    CHECK(activity_pages(&cur) == pages && cur == 2, "the device browser has its own page dot");
    g_current_view = VIEW_SETTINGS;
    CHECK(activity_pages(&cur) == pages && cur == 3, "the settings screen has its own page dot");
    g_current_view = VIEW_DEVICES;
    ui_help_start();
    CHECK(activity_pages(NULL) == 0, "Help over the activity's commands: no dots");
    ui_help_close();
    ui_sleep_open();
    CHECK(activity_pages(NULL) == 0, "the Sleep Timer over the activity's commands: no dots");
    ui_sleep_close();
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    g_current_view = VIEW_DEVICE_BROWSER;
    CHECK(activity_pages(&cur) == 2 && cur == 0, "with no activity running and no activities, devices and settings keep dots");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "40001");

    header_layout_t hl;
    header_layout(&hl);
    int dx = page_dots_x(&hl, pages);
    CHECK(hl.link_x >= HDR_GEAR_W && dx > hl.link_x + hl.link_w && FB_WIDTH - dx < hl.battery_x,
          "the track sits between the left RF group and the right battery");
    header_layout_t crowded = hl;
    crowded.update_x = HDR_GEAR_W + 10;
    CHECK(page_dots_x(&crowded, 2) == -1, "no marks when the status bar has no room for them");
    crowded.update_x = -1;
    crowded.nav_x = FB_WIDTH / 2;
    CHECK(page_dots_x(&crowded, 2) == -1, "never push the track off centre to avoid an obstruction");

    /* The active stroke occupies the second stop. */
    g_current_view = VIEW_NUMPAD;
    render_header();
    ui_heading_t heading = ui_heading();
    int width = (pages - 1) * heading.pitch + PAGE_MARK_W;
    CHECK(heading.x == dx && dx == (FB_WIDTH - width)/2 && heading.position == 256,
          "the whole track stays on the LCD centreline");
    int dot_y = page_dots_y(true) + PAGE_MARK_H / 2;
    int x2 = dx + heading.pitch + PAGE_MARK_W / 2, x1 = dx + PAGE_DOT_SIZE / 2;
    CHECK(g_backbuffer[dot_y * FB_WIDTH + x2] == RGB_TEAL && g_backbuffer[dot_y * FB_WIDTH + x1] != RGB_TEAL,
          "on the number pad the second stop is active and the first is quiet");

    /* The page title in the status bar: the activity's name on its pages, the page's name elsewhere */
    const rf_activity_t *running = rf_activity_by_id(g_active_activity_id);
    const char *title_want = running && running->name[0] ? running->name : tr(STR_COMMANDS);
    CHECK(ui_page_title() && strcmp(ui_page_title(), title_want) == 0,
          "on the number pad the status bar shows the running activity's name (COMMANDS when it is not listed)");
    g_current_view = VIEW_ACTIVITIES;
    CHECK(ui_page_title() && strcmp(ui_page_title(), tr(STR_ACTIVITIES)) == 0, "the activities page is titled ACTIVITIES");
    g_current_view = VIEW_DEVICE_BROWSER;
    CHECK(ui_page_title() && strcmp(ui_page_title(), tr(STR_DEVICES)) == 0, "the device list is titled DEVICES");
    ui_sleep_open();
    CHECK(ui_page_title() == NULL, "no page title over the Sleep Timer");
    ui_sleep_close();
    g_current_view = VIEW_DEVICE_BROWSER;
    memset(g_backbuffer, 0, FB_SIZE);
    render_header();
    int lit = 0;
    for (int y = PAGE_TITLE_Y; y < PAGE_TITLE_Y + 15; y++)
        for (int x = hl.link_x + hl.link_w + 4; x < hl.battery_x - 4; x++)
            if (g_backbuffer[y * FB_WIDTH + x] == RGB_WHITE) lit++;
    CHECK(lit > 20, "the title is drawn between the link bars and battery");

    printf("%s: %d failure(s)\n", s_failures ? "FAIL" : "PASS", s_failures);
    return s_failures ? 1 : 0;
}
