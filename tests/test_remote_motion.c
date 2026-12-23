/* The real compositor with a controlled clock and a fake page flip. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#include "remote_test_icon.h"

#include "remote/remote_fb.h"
#include "remote/remote_transition.h"
#include "remote/remote_ui.h"
#include "remote/remote_rf_ota.h"
#include "remote/remote_ui_scroll.h"

enum { PIXELS = FB_WIDTH * FB_HEIGHT, TOP = 35 * FB_WIDTH };
static uint16_t a[PIXELS], b[PIXELS], out[PIXELS], other[PIXELS], shown[PIXELS];
static uint64_t now = 1000;
static int presents;
static bool can_flip = true, fail_next, paced_copy, any_pace;
static int last_pace = -1;

uint64_t __wrap_get_monotonic_ms(void) { return now; }
bool __wrap_fb_can_animate(void) { return can_flip || paced_copy; }

bool __wrap_fb_present(const uint16_t *frame, bool pace) {
    assert(g_screen_on && g_fb_mem);
    if (!any_pace) assert(pace == (can_flip || paced_copy));
    last_pace = pace;
    memcpy(shown, frame, FB_SIZE);
    presents++;
    if (fail_next) {
        fail_next = false;
        can_flip = false;
    }
    return can_flip;
}

static void compositor(void) {
    for (int i = 0; i < PIXELS; i++) {
        a[i] = (uint16_t)(i * 7);
        b[i] = (uint16_t)(i * 19);
    }
    for (int t = TRANSITION_PUSH; t <= TRANSITION_ARRIVE; t++) {
        int previous = 0;
        for (int ms = 0; ms <= 240; ms++) {
            int p = transition_progress(t, ms);
            assert(p >= previous && p <= 256);
            previous = p;
        }
        assert(previous == 256 && transition_progress(t, 0) == 0);
        transition_compose(t, a, b, out, -1);
        if (t == TRANSITION_REVEAL || t == TRANSITION_ARRIVE) assert(!memcmp(out, a, FB_SIZE));
        else assert(!memcmp(out, b, 2 * TOP) && !memcmp(out + TOP, a + TOP, FB_SIZE - 2 * TOP));
        transition_compose(t, a, b, out, 257);
        assert(!memcmp(out, b, FB_SIZE));
    }
    for (int p = 0; p <= 256; p++) {
        transition_compose(TRANSITION_PUSH, a, b, out, p);
        transition_compose(TRANSITION_POP, b, a, other, 256 - p);
        assert(!memcmp(out + TOP, other + TOP, FB_SIZE - 2 * TOP));
        transition_compose(TRANSITION_RISE, a, b, out, p);
        transition_compose(TRANSITION_LOWER, b, a, other, 256 - p);
        assert(!memcmp(out + TOP, other + TOP, FB_SIZE - 2 * TOP));
        assert(!memcmp(out, b, 2 * TOP));
    }
    transition_compose(TRANSITION_REVEAL, a, b, out, 210);
    assert(!memcmp(out, b, 100 * FB_WIDTH * sizeof(*out)));
    assert(memcmp(out + 280 * FB_WIDTH, b + 280 * FB_WIDTH, 40 * FB_WIDTH * sizeof(*out)));
    transition_compose(TRANSITION_RISE, a, b, out, 128);
    assert(out[177 * FB_WIDTH + 3] == b[TOP + 3]);
    assert(out[TOP + 8] == a[TOP + 28 * FB_WIDTH + 8]);
}

static void paint(transition_t want, const uint16_t *target) {
    transition_t t = transition_prepare(screen_place());
    assert(t == want);
    memcpy(g_backbuffer, target, FB_SIZE);
    if (t != TRANSITION_NONE) transition_play(t);
}

static void playback(void) {
    g_key_hint_pending = false;
    g_screen_dirty = false;
    g_fb_mem = shown;
    g_fb_size = FB_SIZE;
    g_screen_on = true;
    g_current_view = VIEW_ACTIVITIES;
    transition_reset();
    paint(TRANSITION_NONE, a);
    g_current_view = VIEW_DEVICES;
    paint(TRANSITION_PUSH, b);
    assert(presents == 1 && transition_active() && memcmp(shown, b, FB_SIZE));
    now += 28;
    transition_tick();
    assert(presents == 2 && transition_active());

    /* Interrupt from the pixels on the LCD, without skipping ahead to b. */
    memcpy(other, shown, FB_SIZE);
    g_current_view = VIEW_ACTIVITIES;
    paint(TRANSITION_POP, a);
    transition_compose(TRANSITION_POP, other, a, out, transition_progress(TRANSITION_POP, 12));
    assert(!memcmp(out, shown, FB_SIZE));
    now += 110;
    paint(TRANSITION_POP, a); /* clock repaint does not restart the slide */
    now += 90;
    transition_tick();
    assert(!transition_active() && !memcmp(shown, a, FB_SIZE));
    int done = presents;
    transition_tick();
    assert(presents == done);

    g_current_view = VIEW_DEVICE_BROWSER;
    transition_hint_forward();
    paint(TRANSITION_PUSH, b);
    g_touch_is_down = true;
    paint(TRANSITION_NONE, b);
    assert(!transition_active());
    g_touch_is_down = false;
    g_current_view = VIEW_DEVICES;
    transition_hint_back();
    paint(TRANSITION_POP, a);
    g_is_syncing_config = true;
    paint(TRANSITION_NONE, b);
    assert(!transition_active());
    g_is_syncing_config = false;
    paint(TRANSITION_NONE, a);

    g_current_view = VIEW_GESTURES;
    paint(TRANSITION_RISE, b);
    g_current_view = VIEW_DEVICES;
    transition_hint_back();
    paint(TRANSITION_LOWER, a);
    g_menu_open = true;
    paint(TRANSITION_FADE, b);
    done = presents;
    transition_reset();
    g_screen_on = false;
    transition_tick();
    assert(!transition_active() && presents == done);
    g_menu_open = false;
    g_screen_on = true;
    paint(TRANSITION_NONE, a); /* wake with the complete destination */
    g_current_view = VIEW_SETTINGS;
    fail_next = true;
    paint(TRANSITION_FADE, b);
    assert(!transition_active() && !memcmp(shown, b, FB_SIZE));
    g_current_view = VIEW_ACTIVITIES;
    paint(TRANSITION_NONE, a); /* no usable presentation clock */
}

static void drag_frame(int dx) {
    assert(transition_drag(dx));
    g_screen_dirty = false;
    assert(transition_prepare(screen_place()) == TRANSITION_FOLLOW);
    transition_play(TRANSITION_FOLLOW);
    assert(!transition_active()); /* no refresh while a finger is still */
}

/* The marker must match the finger in both directions. Only the title and
 * the four marker rows may change. Rendering a marker cannot present a frame. */
static void check_heading(ui_heading_t first, ui_heading_t next) {
    assert(first.pages == 3 && first.position == 0 && next.position == 256);
    int width = (first.pages - 1) * first.pitch + PAGE_MARK_W;
    assert(first.x == (FB_WIDTH - width) / 2 && next.x == first.x);
    int flips = presents, changes = 0;
    for (int p = 0; p <= 256; p++) {
        memcpy(g_backbuffer, b, TOP * sizeof(uint16_t));
        ui_blend_heading(a, b, first, next, p);
        assert(ui_heading().position == p);
        int row = (first.y + 1) * FB_WIDTH;
        if (p && memcmp(out + row, g_backbuffer + row, FB_WIDTH * sizeof(uint16_t))) changes++;
        memcpy(out, g_backbuffer, TOP * sizeof(uint16_t));
        memcpy(g_backbuffer, a, TOP * sizeof(uint16_t));
        ui_blend_heading(b, a, next, first, 256 - p);
        assert(ui_heading().position == p);
        for (int y = 0; y < 35; y++) for (int x = 0; x < FB_WIDTH; x++) {
            bool track = y >= first.y && y < first.y + PAGE_MARK_H && x >= first.x && x < first.x + width;
            bool title = y < first.bottom && x >= FB_WIDTH - first.right && x < first.right;
            int i = y * FB_WIDTH + x;
            if (track) assert(out[i] == g_backbuffer[i]);
            else if (!title) assert(out[i] == b[i] && g_backbuffer[i] == a[i]);
        }
    }
    assert(changes > 100 && presents == flips);
    /* A reversal before the first settle finishes starts at the displayed
     * position, not at the first or second stop. */
    memcpy(g_backbuffer, b, TOP * sizeof(uint16_t));
    ui_blend_heading(a, b, first, next, 96);
    ui_heading_t partial = ui_heading();
    memcpy(other, g_backbuffer, TOP * sizeof(uint16_t));
    memcpy(g_backbuffer, a, TOP * sizeof(uint16_t));
    ui_blend_heading(other, a, partial, first, 128);
    assert(ui_heading().position == 48 && presents == flips);
}

static void drag(void) {
    can_flip = true;
    transition_reset();
    g_touch_enabled = g_rf_link_connected = true;
    g_touch_is_down = g_physical_nav_enabled = false;
    g_key_hint_pending = false;
    g_home_layout = HOME_LAYOUT_LIST;
    g_activity_count = 1;
    strcpy(g_activities[0].id, "42");
    strcpy(g_activities[0].name, "Listen to music");
    g_rf_device_count = 12;
    for (int i = 0; i < g_rf_device_count; i++)
        snprintf(g_rf_devices[i].name, sizeof(g_rf_devices[i].name), "Receiver %d", i);
    g_current_view = VIEW_ACTIVITIES;
    g_browse_dev = 3;
    g_browse_sel = 5;
    g_selected_activity = 0;
    g_active_activity_id[0] = 0;
    assert(transition_prepare(screen_place()) == TRANSITION_NONE);
    render_frame();
    memcpy(a, g_backbuffer, FB_SIZE);
    ui_heading_t first = ui_heading();
    render_adjacent_page(VIEW_DEVICE_BROWSER);
    memcpy(b, g_backbuffer, FB_SIZE);
    check_heading(first, ui_heading());
    assert(g_current_view == VIEW_ACTIVITIES && g_browse_dev == 3 && g_browse_sel == 5);
    g_touch_is_down = true;
    assert(!transition_drag(32)); /* first page */
    /* Repeat a real horizontal trace on a copy-only panel, without a
     * page flip. Check the actual LCD at each move and on reversal. */
    paced_copy = true;
    can_flip = false;
    g_touch_down_x = g_touch_cur_x = 210;
    g_touch_down_y = g_touch_cur_y = 132;
    assert(!transition_track_swipe(false));
    g_touch_cur_x -= 3;
    assert(!transition_track_swipe(false));
    int path[] = {16, 37, 68, 109, 163, 132, 77, 21};
    for (size_t i = 0; i < sizeof(path)/sizeof(path[0]); i++) {
        g_touch_cur_x = g_touch_down_x - path[i];
        assert(transition_track_swipe(i > 0));
        assert(transition_prepare(screen_place()) == TRANSITION_FOLLOW);
        int count = presents;
        transition_play(TRANSITION_FOLLOW);
        assert(presents == count + 1 && g_current_view == VIEW_ACTIVITIES);
        transition_compose(TRANSITION_PUSH, a, b, out, (path[i]*256 + FB_WIDTH/2)/FB_WIDTH);
        assert(!memcmp(shown + TOP, out + TOP, FB_SIZE - 2 * TOP));
    }
    g_touch_is_down = false;
    transition_drag(0);
    render_screen();
    assert(transition_active());
    now += 300;
    transition_tick();
    assert(!transition_active() && !memcmp(shown + TOP, a + TOP, FB_SIZE - 2 * TOP));
    paced_copy = false;
    can_flip = g_touch_is_down = true;
    drag_frame(-120);
    transition_compose(TRANSITION_PUSH, a, b, out, 128);
    assert(!memcmp(shown + TOP, out + TOP, FB_SIZE - 2 * TOP));
    assert(ui_heading().position == 128);
    assert(shown[(first.y + 1) * FB_WIDTH + first.x + first.pitch/2 + 3] == RGB_TEAL);
    assert(g_current_view == VIEW_ACTIVITIES && !g_is_switching_activity);
    drag_frame(-34);
    assert(ui_heading().position == 36);
    transition_compose(TRANSITION_PUSH, a, b, out, 36);
    assert(!memcmp(shown + TOP, out + TOP, FB_SIZE - 2 * TOP));

    g_touch_is_down = false;
    transition_drag(0);
    g_screen_dirty = false;
    assert(transition_prepare(screen_place()) == TRANSITION_POP);
    render_frame();
    transition_play(TRANSITION_POP);
    now += 240;
    transition_tick();
    assert(!transition_active() && !memcmp(shown + TOP, a + TOP, FB_SIZE - 2 * TOP));
    assert(ui_heading().position == 0);
    assert(g_browse_dev == 3 && g_browse_sel == 5);

    g_touch_is_down = true;
    drag_frame(-120);
    g_touch_is_down = false;
    transition_drag(0);
    open_device_browser();
    transition_hint_forward();
    g_screen_dirty = false;
    assert(transition_prepare(screen_place()) == TRANSITION_PUSH);
    render_frame();
    transition_play(TRANSITION_PUSH);
    /* A committed swipe continues past half way, never starts over. */
    assert(ui_heading().position > 128 && ui_heading().position <= 256);
    transition_compose(TRANSITION_PUSH, a, b, out,
                       128 + (transition_progress(TRANSITION_PUSH, 24) + 1) / 2);
    assert(!memcmp(shown + TOP, out + TOP, FB_SIZE - 2 * TOP));
    now += 240;
    transition_tick();
    assert(!transition_active() && !memcmp(shown + TOP, b + TOP, FB_SIZE - 2 * TOP));

    assert(ui_heading().position == 256);
    list_scroll_to(81);
    assert(list_scroll_offset() == 81);
    render_frame();
    memcpy(b, g_backbuffer, FB_SIZE);
    g_current_view = VIEW_SETTINGS;
    render_adjacent_page(VIEW_DEVICE_BROWSER);
    assert(!memcmp(g_backbuffer + TOP, b + TOP, FB_SIZE - 2 * TOP));
    g_current_view = VIEW_DEVICE_BROWSER;
    device_browser_activate(5);
    assert(g_browse_dev == 5);
    transition_reset();
    assert(transition_prepare(screen_place()) == TRANSITION_NONE);
    render_frame();
    g_touch_is_down = true;
    assert(!transition_drag(-110));
    drag_frame(240);
    assert(g_browse_dev == 5 && !memcmp(shown + TOP, b + TOP, FB_SIZE - 2 * TOP));
    g_touch_is_down = false;
    transition_drag(0);
    assert(ui_go_back() && g_browse_dev == -1 && g_browse_sel == 5);
    assert(transition_prepare(screen_place()) == TRANSITION_POP);
    render_frame();
    transition_play(TRANSITION_POP);
    assert(list_scroll_offset() == 81 && !memcmp(shown + TOP, b + TOP, FB_SIZE - 2 * TOP));
    g_touch_is_down = true;
    drag_frame(87);
    drag_frame(-62); /* crossing the starting point swaps neighbours */
    assert(g_current_view == VIEW_DEVICE_BROWSER && list_scroll_offset() == 81);
    g_is_ota_updating = true;
    assert(!transition_drag(57) && transition_prepare(screen_place()) == TRANSITION_NONE);
    g_is_ota_updating = false;
    transition_reset();
    g_touch_is_down = false;
    g_current_view = VIEW_ACTIVITIES;
    assert(transition_prepare(screen_place()) == TRANSITION_NONE);
    g_touch_is_down = true;
    g_home_layout = HOME_LAYOUT_CAROUSEL;
    assert(!transition_drag(-42));
    g_home_layout = HOME_LAYOUT_LIST;
    fail_next = true;
    drag_frame(-57);
    assert(!can_flip && !memcmp(shown + TOP, a + TOP, FB_SIZE - 2 * TOP));
    assert(!transition_drag(-52));
    g_touch_is_down = false;
}

static void feedback(void) {
    transition_reset();
    g_touch_enabled = g_screen_on = can_flip = true;
    g_current_view = VIEW_ACTIVITIES;
    g_is_switching_activity = g_touch_is_down = false;
    g_touch_down_x = 66;
    g_touch_down_y = UI_CONTENT_Y + 16;
    assert(transition_prepare(screen_place()) == TRANSITION_NONE);
    render_frame();
    memcpy(a, g_backbuffer, FB_SIZE);
    g_touch_is_down = true;
    ui_press_begin();
    assert(transition_prepare(screen_place()) == TRANSITION_NONE);
    render_frame();
    assert(!ui_press_was_drawn() && !memcmp(g_backbuffer, a, FB_SIZE)); /* not before the delay */
    ui_press_tick(now + UI_PRESS_DELAY_MS);
    render_frame();
    assert(ui_press_was_drawn() && memcmp(g_backbuffer, a, FB_SIZE));
    ui_press_cancel();
    g_touch_is_down = false;
    assert(transition_prepare(screen_place()) == TRANSITION_RELEASE);
    render_frame();
    transition_play(TRANSITION_RELEASE);
    assert(transition_active() && memcmp(shown, a, FB_SIZE));
    g_touch_is_down = true;
    assert(transition_prepare(screen_place()) == TRANSITION_NONE && !transition_active());
    render_frame();
    g_touch_is_down = false;
    g_is_switching_activity = true;
    paint(TRANSITION_REVEAL, b);
    assert(transition_active());
    now += 95;
    paint(TRANSITION_REVEAL, b);
    now += 110;
    g_screen_dirty = false;
    transition_tick();
    assert(!transition_active() && !memcmp(shown, b, FB_SIZE));
    g_is_switching_activity = false;
    g_current_view = VIEW_DEVICES;
    paint(TRANSITION_ARRIVE, a);
    transition_reset();
    g_current_view = VIEW_ACTIVITIES;
    paint(TRANSITION_NONE, b);
    assert(!transition_active());
}

/* The selected icon must outlive the PNG cache, but not a transition.
 * Compare the last frame against a direct draw, including after a pan error. */
static void launch(void) {
    char path[] = "/tmp/hng_mark_XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && write(fd, k_png, sizeof(k_png)) == sizeof(k_png));
    assert(close(fd) == 0);
    g_current_view = VIEW_ACTIVITIES;
    g_touch_is_down = false;
    g_selected_activity = 0;
    g_activity_count = 1;
    strcpy(g_activities[0].id, "42");
    strcpy(g_activities[0].icon_path, path);
    memcpy(g_backbuffer, a, FB_SIZE);
    assert(fb_activity_icon(85, 46, 70, path, true));
    memcpy(b, g_backbuffer, FB_SIZE);
    assert(memcmp(a, b, FB_SIZE));
    for (int run = 0; run < 4; run++) {
        int decodes, scales;
        transition_reset();
        g_screen_dirty = g_is_switching_activity = false;
        can_flip = true;
        g_home_layout = run % 2 ? HOME_LAYOUT_GRID : HOME_LAYOUT_LIST;
        assert(transition_prepare(screen_place()) == TRANSITION_NONE);
        render_frame();
        strcpy(g_switching_target_id, "42");
        g_is_switching_activity = true;
        assert(transition_prepare(screen_place()) == TRANSITION_REVEAL);
        memcpy(g_backbuffer, a, FB_SIZE);
        assert(transition_stage_icon(path, 120, 81, 70));
        fb_invalidate_png_cache(path);
        fb_png_work_take(&decodes, &scales);
        transition_play(TRANSITION_REVEAL);
        assert(transition_active() && memcmp(shown, b, FB_SIZE));
        now += 55;
        if (run == 1) fail_next = true;
        transition_tick();
        if (run == 2) {
            transition_reset(); /* blank during the move */
            assert(!transition_active() && !transition_stage_icon(path, 120, 81, 70));
        } else if (run == 3) {
            strcpy(g_switching_target_id, "13"); /* Hub changed target */
            assert(transition_prepare(screen_place()) == TRANSITION_REVEAL);
            assert(!transition_stage_icon(path, 120, 81, 70));
            memcpy(g_backbuffer, a, FB_SIZE);
            transition_play(TRANSITION_REVEAL);
            now += 240;
            transition_tick();
            assert(!transition_active() && !memcmp(shown, a, FB_SIZE));
        } else {
            if (run == 0) {
                assert(transition_active() && memcmp(shown, b, FB_SIZE));
                now += 240;
                transition_tick();
            }
            assert(!transition_active() && !memcmp(shown, b, FB_SIZE));
        }
        fb_png_work_take(&decodes, &scales);
        assert(!decodes && !scales);
    }
    /* The Hub can complete the request, or return to the previous activity
     * and overwrite the target ID. Only the former can keep the mark. */
    for (int success = 0; success <= 1; success++) {
        transition_reset();
        can_flip = true;
        g_is_switching_activity = true;
        strcpy(g_switching_target_id, "42");
        strcpy(g_switching_target_name, "TV");
        assert(transition_prepare(screen_place()) == TRANSITION_NONE);
        memset(g_backbuffer, 0, FB_SIZE);
        assert(fb_activity_icon(85, 46, 70, path, true));
        uint16_t color = g_backbuffer[81 * FB_WIDTH + 120];
        assert(color != 0);
        g_is_switching_activity = false;
        g_current_view = VIEW_DEVICES;
        strcpy(g_active_activity_id, success ? "42" : "51");
        strcpy(g_switching_target_id, g_active_activity_id);
        assert(transition_prepare(screen_place()) == TRANSITION_ARRIVE);
        memset(g_backbuffer, 0, FB_SIZE);
        assert(!transition_stage_icon(path, 120, 130, 48));
        transition_stage_name("TV", 158);
        assert(fb_activity_icon(96, 106, 48, path, true));
        memcpy(a, g_backbuffer, FB_SIZE);
        fb_invalidate_png_cache(path);
        int decodes, scales;
        fb_png_work_take(&decodes, &scales);
        g_screen_dirty = false;
        transition_play(TRANSITION_ARRIVE);
        assert((shown[81 * FB_WIDTH + 120] == color) == success);
        now += 55;
        transition_tick();
        now += 160;
        transition_tick();
        assert(!transition_active() && !memcmp(shown, a, FB_SIZE));
        fb_png_work_take(&decodes, &scales);
        assert(!decodes && !scales);
    }
    transition_reset();
    g_activities[0].icon_path[0] = g_switching_target_id[0] = 0;
    g_is_switching_activity = false;
    g_home_layout = HOME_LAYOUT_LIST;
    assert(unlink(path) == 0);
}

static void pull_pad(void) {
    transition_reset();
    can_flip = g_touch_enabled = true;
    g_current_view = VIEW_DEVICES;
    strcpy(g_active_activity_id, "42");
    g_rf_activity_count = 1;
    strcpy(g_rf_activities[0].id, "42");
    strcpy(g_rf_activities[0].name, "TV");
    assert(transition_prepare(screen_place()) == TRANSITION_NONE);
    render_frame();
    memcpy(a, g_backbuffer, FB_SIZE);
    render_adjacent_page(VIEW_GESTURES);
    memcpy(b, g_backbuffer, FB_SIZE);
    render_frame();

    for (int run = 0; run < 3; run++) {
        bool down = run == 2, cancel = !run;
        int y = down ? UI_CONTENT_Y + 9 : FB_HEIGHT - 6;
        int target = y + (down ? 105 : -105);
        g_touch_is_down = true;
        assert(gestures_touch_down(120, y));
        assert(gestures_touch_move(120, target));
        assert(transition_prepare(screen_place()) == TRANSITION_FOLLOW);
        transition_play(TRANSITION_FOLLOW);
        assert(g_current_view == (down ? VIEW_GESTURES : VIEW_DEVICES));
        assert(!gestures_key_held() && !transition_active());
        transition_compose(down ? TRANSITION_LOWER : TRANSITION_RISE, down ? b : a, down ? a : b,
                           other, (105 * 256 + 285/2) / 285);
        assert(!memcmp(shown + TOP, other + TOP, FB_SIZE - 2 * TOP));
        g_touch_is_down = false;
        transition_drag(0);
        assert(gestures_touch_up(120, cancel ? y : target));
        assert(!gestures_key_held());
        assert(g_current_view == (run == 1 ? VIEW_GESTURES : VIEW_DEVICES));
        transition_t t = transition_prepare(screen_place());
        assert(t == (run == 1 ? TRANSITION_RISE : TRANSITION_LOWER));
        render_frame();
        transition_play(t);
        g_screen_dirty = false;
        now += 230;
        transition_tick();
        assert(!transition_active());
        assert(!memcmp(shown + TOP, (run == 1 ? b : a) + TOP, FB_SIZE - 2 * TOP));
    }
    g_rf_activity_count = 0;
    g_active_activity_id[0] = 0;
    g_current_view = VIEW_ACTIVITIES;
    transition_reset();
}

/* A tap quicker than the press delay: its command goes out with no frame in front of it.
 * The frame after the action draws the press, and the next one fades it with the release ink. */
static void quick_tap(void) {
    transition_reset();
    g_touch_enabled = g_screen_on = can_flip = true;
    g_current_view = VIEW_ACTIVITIES;
    g_is_switching_activity = g_touch_is_down = false;
    g_touch_down_x = 66;
    g_touch_down_y = UI_CONTENT_Y + 16;
    assert(transition_prepare(screen_place()) == TRANSITION_NONE);
    render_frame();
    memcpy(a, g_backbuffer, FB_SIZE);
    /* lift before the delay: nothing is drawn yet, so the action is not kept waiting */
    g_touch_is_down = true;
    ui_press_begin();
    g_screen_dirty = false;
    assert(ui_press_show_for_tap() && g_screen_dirty);
    ui_press_cancel();
    g_touch_is_down = false;
    /* the action has run; its frame shows the press */
    assert(transition_prepare(screen_place()) == TRANSITION_NONE);
    g_screen_dirty = false;
    render_frame();
    assert(ui_press_was_drawn() && memcmp(g_backbuffer, a, FB_SIZE) && g_screen_dirty);
    /* and the frame after fades it */
    assert(transition_prepare(screen_place()) == TRANSITION_RELEASE);
    g_screen_dirty = false;
    render_frame();
    assert(!ui_press_was_drawn() && !memcmp(g_backbuffer, a, FB_SIZE) && !g_screen_dirty);
    transition_reset();
    /* an action that opens another page: no press is drawn on the new page */
    g_touch_is_down = true;
    ui_press_begin();
    assert(ui_press_show_for_tap());
    ui_press_cancel();
    g_touch_is_down = false;
    g_current_view = VIEW_DEVICES;
    render_frame();
    assert(!ui_press_was_drawn());
    render_frame();
    memcpy(b, g_backbuffer, FB_SIZE);
    /* a screen that stayed off past the action shows no old press when it comes back */
    g_touch_is_down = true;
    ui_press_begin();
    assert(ui_press_show_for_tap());
    ui_press_cancel();
    g_touch_is_down = false;
    now += UI_TAP_PRESS_MS;
    render_frame();
    assert(!ui_press_was_drawn() && !memcmp(g_backbuffer, b, FB_SIZE));
    g_current_view = VIEW_ACTIVITIES;
    transition_reset();
}

static void presses(void) {
    g_touch_enabled = true;
    g_physical_nav_enabled = false;
    assert(!ui_key_focus());
    g_touch_is_down = true;
    g_touch_down_x = 12;
    g_touch_down_y = 38;
    assert(!ui_pressed(12, 38, 100, 48)); /* no SYN yet */
    /* A press shows only after the finger has stayed put for UI_PRESS_DELAY_MS: the row a
     * swipe or scroll starts on never lights */
    g_screen_dirty = false;
    ui_press_begin();
    assert(!ui_pressed(12, 38, 100, 48) && !g_screen_dirty);
    assert(ui_press_wait_ms(now) == UI_PRESS_DELAY_MS);
    ui_press_tick(now + UI_PRESS_DELAY_MS - 1);
    assert(!ui_pressed(12, 38, 100, 48) && !g_screen_dirty && ui_press_wait_ms(now + 60) == UI_PRESS_DELAY_MS - 60);
    ui_press_cancel(); /* the swipe moved on first: nothing was shown, so no frame is asked for */
    assert(!g_screen_dirty && ui_press_wait_ms(now) == -1 && !ui_press_show_for_tap());
    /* a quick tap lifting before the delay shows its press at once, for the release ink */
    ui_press_begin();
    assert(ui_press_show_for_tap() && g_screen_dirty && ui_pressed(12, 38, 100, 48));
    assert(!ui_press_show_for_tap() && ui_press_wait_ms(now) == -1);
    ui_press_cancel();
    g_screen_dirty = false;
    /* a still finger */
    ui_press_begin();
    ui_press_tick(now + UI_PRESS_DELAY_MS);
    assert(g_screen_dirty && ui_press_wait_ms(now + UI_PRESS_DELAY_MS) == -1);
    assert(ui_pressed(12, 38, 100, 48) && !ui_pressed(12, 86, 100, 48));
    g_current_view = VIEW_DEVICE_BROWSER;
    assert(!ui_pressed(12, 38, 100, 48));
    g_current_view = VIEW_ACTIVITIES;
    ui_press_cancel();
    assert(!ui_pressed(12, 38, 100, 48));
    g_touch_enabled = false;
    assert(ui_key_focus());
}

static void firmware_update(void) {
    g_is_ota_updating = true;
    now = 6600;
    g_ota_total_bytes = g_ota_received_bytes = 0;
    g_ota_last_packet_ms = now;
    ota_publish_progress(OTA_RECEIVING);
    render_frame();
    memcpy(a, g_backbuffer, FB_SIZE);
    now += OTA_FRAME_MS;
    render_frame();
    assert(memcmp(a, g_backbuffer, FB_SIZE)); /* indeterminate */
    g_ota_total_bytes = 4096;
    g_ota_received_bytes = 1024;
    ota_publish_progress(OTA_RECEIVING);
    now = 7800;
    render_frame();
    memcpy(a, g_backbuffer, FB_SIZE);
    now += OTA_FRAME_MS;
    render_frame();
    int changed = 0;
    for (int i = 0; i < PIXELS; ++i) {
        if (a[i] == g_backbuffer[i]) continue;
        int x = i % FB_WIDTH - FB_WIDTH/2, y = i / FB_WIDTH - 118;
        /* At 25% only the upper-right arc can move. */
        assert(x >= 0 && y <= 0 && x*x+y*y > 59*59 && x*x+y*y < 64*64);
        changed++;
    }
    assert(changed);
    now = g_ota_last_packet_ms + 4001;
    render_frame();
    memcpy(b, g_backbuffer, FB_SIZE);
    assert(memcmp(a, b, FB_SIZE));
    now += 4 * OTA_FRAME_MS;
    render_frame();
    assert(!memcmp(b, g_backbuffer, FB_SIZE)); /* frozen while the Hub is quiet */
    g_ota_last_packet_ms = now;
    ota_publish_progress(OTA_RECEIVING);
    render_frame();
    assert(memcmp(b, g_backbuffer, FB_SIZE)); /* same percentage, reception resumed */
    for (int i = OTA_CHECKING; i <= OTA_RESTARTING; ++i) {
        ota_publish_progress((ota_stage_t)i);
        render_frame();
        memcpy(a, g_backbuffer, FB_SIZE);
        now += 2 * OTA_FRAME_MS;
        render_frame();
        assert((memcmp(a, g_backbuffer, FB_SIZE) == 0) == (i == OTA_RESTARTING));
    }
    g_is_ota_updating = false;
    puts("[+] Firmware update: arrival, measured arc, stall, resume, verification, install and restart");
}

/* Scroll frames are paced like slides while a drag or a fling runs, and frames after it are not
   (fb_present() then shows a frame that took longer than the pace to draw at once) */
static void scroll_pacing(void) {
    any_pace = true;
    bool touch = g_touch_enabled;
    g_touch_enabled = true;
    transition_reset();
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = -1;
    list_scroll_to(0);
    render_screen();
    assert(!ui_scroll_active() && last_pace == 0);
    g_touch_is_down = true;
    list_scroll_touch_down(120, 200, now);
    now += 16;
    assert(list_scroll_touch_move(120, 160, now));
    render_screen();
    assert(ui_scroll_active() && last_pace == 1); /* drag */
    now += 16;
    list_scroll_touch_move(120, 110, now);
    g_touch_is_down = false;
    list_scroll_touch_up(120, 110, now);
    assert(list_scroll_settling());
    now += 16;
    list_scroll_tick(now);
    render_screen();
    assert(ui_scroll_active() && last_pace == 1); /* fling */
    for (int i = 0; i < 200 && list_scroll_settling(); i++) {
        now += 16;
        list_scroll_tick(now);
    }
    assert(!list_scroll_settling());
    render_screen();
    assert(!ui_scroll_active() && last_pace == 0);
    g_current_view = VIEW_ACTIVITIES;
    g_touch_enabled = touch;
    any_pace = false;
    puts("[+] Scroll frames: paced while a list is dragged or flung, not after");
}

int main(void) {
    compositor();
    playback();
    drag();
    feedback();
    quick_tap();
    launch();
    pull_pad();
    presses();
    firmware_update();
    scroll_pacing();
    puts("[+] Remote motion: drag, reverse, commit, cancel, scroll preservation, pad drag, interrupt, repaint, wake, pan failure, switch, Hub result, icon lifetime, key release, presses, quick tap");
    return 0;
}
