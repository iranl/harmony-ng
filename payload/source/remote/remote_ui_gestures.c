/* Gesture screen of the touch remotes (roadmap 2.6), as the stock Elite has it: the handle at the
 * bottom of the running activity's screen pulls it up (a tap, or a swipe up from the handle), the
 * handle at its top pulls it down again (a tap, or a swipe down from there). Anywhere below that
 * handle a swipe up, down, left or right, or a tap, is a key of the activity's key map:
 * RF_KEY_SWIPE_UP .. RF_KEY_TAP, which the Hub names SwipeUp, SwipeDown, SwipeLeft, SwipeRight and Tap.
 *
 * A swipe is recognised while the finger moves, once it went GESTURE_THRESHOLD pixels, as the stock
 * remote does: its key goes down then, and up when the finger lifts. A finger kept on the screen
 * after a swipe holds the key, so the Hub repeats the command (volume) until the finger lifts. A tap
 * is a press and a release at once. A key bound to an activity or to Help acts as the same hard
 * key would (remote_input.c remote_key_down()).
 *
 * The screen is there while an activity runs and touch is on; with the bottom keys driving the
 * screen it is left with Prev Tab, as the number pad. Its touches never reach the tap handler of
 * the other screens (remote_input.c): the main loop gives them to gestures_touch_down(), _move()
 * and _up() first. */
#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_input.h"
#include "rf_proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The top handle, below the status bar: a tap there, or a swipe down from it, closes the screen */
#define GESTURE_TOP_H     34
#define GESTURE_PAD_Y     (UI_CONTENT_Y + GESTURE_TOP_H)
/* The handle on the activity screen: a tap on it, or a swipe up from it, opens the screen */
#define GESTURE_PULL_W    100

static const uint16_t k_codes[GESTURE_COUNT] = {
    RF_KEY_SWIPE_UP, RF_KEY_SWIPE_DOWN, RF_KEY_SWIPE_LEFT, RF_KEY_SWIPE_RIGHT, RF_KEY_TAP,
};

uint16_t gesture_key_code(int g) {
    return (g >= 0 && g < GESTURE_COUNT) ? k_codes[g] : 0;
}

/* The activity the screen was opened for: its keys are that activity's */
static char s_activity[sizeof(g_active_activity_id)];

/* The touch the gesture code took (gestures_touch_down() returned true) */
static struct {
    bool tracking;   /* a touch is down and belongs here */
    bool pull;       /* it began on the activity screen's handle */
    bool top;        /* it began on the gesture screen's top handle */
    int x0, y0;      /* where it began */
    int held;        /* the swipe whose key is down at the Hub (GESTURE_UP..), -1 none */
    int shown;       /* the swipe drawn as recognised, -1 none */
} s_touch = { .held = -1, .shown = -1 };

static bool activity_running(void) {
    return g_active_activity_id[0] && strcmp(g_active_activity_id, "-1") != 0;
}

bool gestures_available(void) {
    return g_touch_enabled && activity_running();
}

bool gestures_open(void) {
    if (!gestures_available()) return false;
    snprintf(s_activity, sizeof(s_activity), "%s", g_active_activity_id);
    g_current_view = VIEW_GESTURES;
    s_touch.shown = -1;
    return true;
}

bool gestures_is_for(const char *act_id) {
    return act_id && act_id[0] && strcmp(act_id, s_activity) == 0;
}

int gestures_threshold(void) {
    /* the stock remote takes 60 px at its one sensitivity: Normal here */
    return g_touch_sensitivity == 1 ? 72 : (g_touch_sensitivity == 3 ? 44 : 60);
}

static int tap_slop(void) {
    /* as the tap handler of the other screens (remote_input.c) */
    return g_touch_sensitivity == 1 ? 16 : (g_touch_sensitivity == 3 ? 25 : 20);
}

int gestures_direction(int dx, int dy) {
    int t = gestures_threshold();
    if (dx * dx + dy * dy < t * t) return -1;
    /* the four quarters around the diagonals, as the stock remote's angles */
    if (abs(dx) > abs(dy)) return dx > 0 ? GESTURE_RIGHT : GESTURE_LEFT;
    return dy < 0 ? GESTURE_UP : GESTURE_DOWN;
}

bool gestures_pull_handle_at(int x, int y) {
    return g_current_view == VIEW_DEVICES && gestures_available() &&
           y >= FB_HEIGHT - GESTURE_PULL_H && y < FB_HEIGHT && abs(x - FB_WIDTH / 2) <= GESTURE_PULL_W / 2;
}

int activity_screen_bottom(void) {
    return gestures_available() ? FB_HEIGHT - GESTURE_PULL_H : FB_HEIGHT;
}

/* Overlays and states in which the screen takes no touch: the other handlers deal with them */
static bool touch_blocked(void) {
    return !g_screen_on || g_is_switching_activity || g_is_syncing_config || g_is_ota_updating ||
           g_menu_open || ui_help_active() || g_link_panel_open || g_key_hint_pending ||
           ui_charging_page_active();
}

static void release_held(void) {
    if (s_touch.held < 0) return;
    remote_key_up(k_codes[s_touch.held]);
    s_touch.held = -1;
}

bool gestures_touch_down(int x, int y) {
    s_touch.tracking = s_touch.pull = s_touch.top = false;
    if (touch_blocked()) return false;
    if (g_current_view == VIEW_GESTURES) {
        if (y < UI_CONTENT_Y) return false; /* the status bar: gear, link panel, update badge */
        s_touch.top = y < GESTURE_PAD_Y;
    } else if (gestures_pull_handle_at(x, y)) {
        s_touch.pull = true;
    } else {
        return false;
    }
    s_touch.tracking = true;
    s_touch.x0 = x;
    s_touch.y0 = y;
    s_touch.shown = -1;
    return true;
}

bool gestures_touch_move(int x, int y) {
    if (!s_touch.tracking) return false;
    if (s_touch.pull || s_touch.top || s_touch.held >= 0 || s_touch.shown >= 0) return true;
    if (g_current_view != VIEW_GESTURES || !activity_running()) return true;
    int g = gestures_direction(x - s_touch.x0, y - s_touch.y0);
    if (g < 0) return true;
    /* one key per touch: the first direction recognised, kept until the finger lifts */
    s_touch.shown = g;
    remote_haptic_tap();
    if (remote_key_down(k_codes[g])) s_touch.held = g;
    g_screen_dirty = true;
    return true;
}

bool gestures_touch_up(int x, int y) {
    if (!s_touch.tracking) {
        /* a key held by a touch the screen no longer tracks: never leave it down */
        release_held();
        return false;
    }
    s_touch.tracking = false;
    int dx = x - s_touch.x0, dy = y - s_touch.y0;
    bool tap = abs(dx) <= tap_slop() && abs(dy) <= tap_slop();
    int t = gestures_threshold();

    if (s_touch.held >= 0 || s_touch.shown >= 0) {
        release_held();
        s_touch.shown = -1;
        g_screen_dirty = true;
        return true;
    }
    if (s_touch.pull) {
        /* the view may have changed under the finger (the Hub switched the activity) */
        if ((tap || (dy <= -t / 2 && abs(dy) >= abs(dx))) && g_current_view == VIEW_DEVICES && gestures_open())
            g_screen_dirty = true;
        return true;
    }
    if (g_current_view != VIEW_GESTURES) return true;
    if (s_touch.top) {
        if (tap || (dy >= t / 2 && abs(dy) >= abs(dx))) {
            g_current_view = VIEW_DEVICES;
            g_screen_dirty = true;
        }
        return true;
    }
    if (tap && activity_running()) {
        remote_haptic_tap();
        remote_key_tap(k_codes[GESTURE_TAP]);
        g_screen_dirty = true;
    }
    return true;
}

bool gestures_touch_active(void) {
    return s_touch.tracking;
}

/* ---- drawing ---- */

/* A chevron pointing up (dir -1) or down (dir 1), centred on (cx, cy), w wide */
static void draw_chevron(int cx, int cy, int w, int dir, uint16_t color) {
    int h = w / 2;
    for (int i = 0; i < h; i++) {
        int y = cy + dir * (i - h / 2);
        int half = w / 2 - i;
        /* two short strokes, 2 px thick: the arms of the chevron */
        fb_fill_rect(cx - half - 1, y, 3, 2, color);
        fb_fill_rect(cx + half - 1, y, 3, 2, color);
    }
}

/* A solid triangle pointing in direction g, its tip at (x, y), s pixels long */
static void draw_arrow(int g, int x, int y, int s, uint16_t color) {
    for (int i = 0; i < s; i++) {
        int half = i * 2 / 3;
        switch (g) {
            case GESTURE_UP:    fb_fill_rect(x - half, y + i, 2 * half + 1, 1, color); break;
            case GESTURE_DOWN:  fb_fill_rect(x - half, y - i, 2 * half + 1, 1, color); break;
            case GESTURE_LEFT:  fb_fill_rect(x + i, y - half, 1, 2 * half + 1, color); break;
            case GESTURE_RIGHT: fb_fill_rect(x - i, y - half, 1, 2 * half + 1, color); break;
            default: break;
        }
    }
}

/* A ring of radius r, 2 px thick, made of short spans */
static void draw_ring(int cx, int cy, int r, uint16_t color) {
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d = dx * dx + dy * dy;
            if (d <= r * r && d >= (r - 2) * (r - 2)) fb_fill_rect(cx + dx, cy + dy, 1, 1, color);
        }
    }
}

void render_gestures_pull_handle(void) {
    if (!gestures_available()) return;
    draw_chevron(FB_WIDTH / 2, FB_HEIGHT - GESTURE_PULL_H / 2, 18, -1, RGB_TEXT_MUTED);
}

void render_gestures_screen(void) {
    /* the top handle: the screen's name and a chevron pointing down, back to the activity */
    const char *title = tr(STR_GESTURES);
    fb_draw_text_aa((FB_WIDTH - fb_text_width_aa(title, &g_font_main)) / 2, UI_CONTENT_Y + 2, title,
                    RGB_CYAN, &g_font_main);
    draw_chevron(FB_WIDTH / 2, UI_CONTENT_Y + 24, 22, 1, RGB_TEXT_MUTED);
    fb_fill_rect(16, GESTURE_PAD_Y - 1, FB_WIDTH - 32, 1, RGB_DIVIDER);

    /* the pad: an arrow at each edge and a ring in the middle for the tap; the swipe recognised
     * under the finger is drawn in the accent colour */
    int cy = (GESTURE_PAD_Y + FB_HEIGHT) / 2;
    int cx = FB_WIDTH / 2;
    int shown = s_touch.shown;
    uint16_t idle = g_theme.pal.outline;
    draw_arrow(GESTURE_UP, cx, GESTURE_PAD_Y + 12, 18, shown == GESTURE_UP ? RGB_TEAL : idle);
    draw_arrow(GESTURE_DOWN, cx, FB_HEIGHT - 12, 18, shown == GESTURE_DOWN ? RGB_TEAL : idle);
    draw_arrow(GESTURE_LEFT, 12, cy, 18, shown == GESTURE_LEFT ? RGB_TEAL : idle);
    draw_arrow(GESTURE_RIGHT, FB_WIDTH - 12, cy, 18, shown == GESTURE_RIGHT ? RGB_TEAL : idle);
    draw_ring(cx, cy, 22, idle);

    const char *hint = tr(STR_GESTURES_HINT);
    char fit[64];
    fb_fit_text_aa(fit, sizeof(fit), hint, &g_font_main, FB_WIDTH - 40);
    fb_draw_text_aa((FB_WIDTH - fb_text_width_aa(fit, &g_font_main)) / 2, cy + 34, fit, RGB_TEXT_MUTED, &g_font_main);
}
