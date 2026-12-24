/* Gesture screen of the touch remotes (roadmap 2.6), as the stock Elite has it: the handle at the
 * bottom of the running activity's screen pulls it up (a tap, or a swipe up from the handle), the
 * handle at its top pulls it down again (a tap, or a swipe down from there). Anywhere below that
 * handle a swipe up, down, left or right, or a tap, is a key of the activity's key map:
 * RF_KEY_SWIPE_UP .. RF_KEY_TAP, which the Hub names SwipeUp, SwipeDown, SwipeLeft, SwipeRight and Tap.
 *
 * A swipe is recognised while the finger moves, once it went 60 pixels (gestures_threshold(), the
 * stock remote's distance), and its key goes down then, and up when the finger lifts. The stock
 * remote sends nothing at recognition: its press goes out at the lift, or after the finger stayed
 * 700 ms as the hold (the gesture's hold action when it has one). A finger kept on the screen after
 * a swipe holds the key, so the Hub repeats the command (volume) until the finger lifts; while it
 * does the screen stays on (gestures_key_held()), and a lift with the screen off still releases
 * it. The touch that wakes the screen sends nothing. A tap is a press and a release at once. A key bound to an activity or to Help acts as the same hard
 * key would (remote_input.c remote_key_down()).
 *
 * The screen is there while an activity runs and touch is on; with the bottom keys driving the
 * screen it is left with Prev Tab, as the number pad. Its touches never reach the tap handler of
 * the other screens (remote_input.c): the main loop gives them to gestures_touch_down(), _move()
 * and _up() first. */
#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_input.h"
#include "remote_theme.h"
#include "remote_transition.h"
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
    bool help;
    ui_view_t help_view;
    char help_activity[sizeof(g_active_activity_id)];
    bool tracking;   /* a touch is down and belongs here */
    bool pull;       /* it began on the activity screen's handle */
    bool moved;      /* moving a handle then pulling back cancels the drag */
    bool top;        /* it began on the gesture screen's top handle */
    int x0, y0;      /* where it began */
    int x, y;        /* where the finger is now: the touch mark is drawn there */
    int held;        /* the swipe whose key is down at the Hub (GESTURE_UP..), -1 none */
    uint64_t held_since_ms; /* when that key went down */
    int shown;       /* the swipe drawn as recognised, -1 none */
    bool ignore;     /* the touch that woke the screen: it sends nothing */
} s_touch = { .held = -1, .shown = -1 };

/* A touch woke the screen (gestures_touch_woke()) and has not been handed over yet */
static bool s_wake_touch;

/* A swipe held longer than this no longer keeps the screen on: the repeat thread stops its hold
 * frames after a minute too (remote_input.c KEY_REPEAT_MAX_MS) */
#define GESTURE_HELD_AWAKE_MAX_MS (60 * 1000)

bool gestures_available(void) {
    return !g_theme.footer_help && g_touch_enabled && remote_activity_running();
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
    if (g_theme.footer_navigation)
        return g_current_view == VIEW_DEVICES && gestures_available() && footer_gesture_area(x, y);
    return g_current_view == VIEW_DEVICES && gestures_available() &&
           y >= FB_HEIGHT - GESTURE_PULL_H && y < FB_HEIGHT && abs(x - FB_WIDTH / 2) <= GESTURE_PULL_W / 2;
}

int activity_screen_bottom(void) {
    int base = g_theme.footer_navigation ? STOCK_FOOTER_Y : (gestures_available() ? FB_HEIGHT - GESTURE_PULL_H : FB_HEIGHT);
    return base - receiver_strip_h();
}

/* Overlays and states in which the screen takes no touch: the other handlers deal with them */
static bool touch_blocked(void) {
    return !g_screen_on || g_is_switching_activity || g_is_syncing_config || g_is_ota_updating ||
           g_menu_open || ui_help_active() || ui_sleep_active() || g_link_panel_open || g_key_hint_pending ||
           ui_charging_page_active();
}

static void release_held(void) {
    if (s_touch.held < 0) return;
    remote_key_up(k_codes[s_touch.held]);
    s_touch.held = -1;
}

bool gestures_key_held(void) {
    /* read by the power thread while the main loop writes: the stamp goes first, and an older
     * stamp than the clock read here cannot wrap the difference */
    return s_touch.held >= 0 && ms_since(get_monotonic_ms(), s_touch.held_since_ms) <= GESTURE_HELD_AWAKE_MAX_MS;
}

void gestures_touch_woke(void) {
    s_wake_touch = true;
}

void gestures_screen_off_lift(void) {
    /* the finger lifted while the screen was off: whatever it held goes up, and a touch that woke
     * the screen and ended before it lit is over */
    s_wake_touch = false;
    s_touch.tracking = false;
    s_touch.shown = -1;
    release_held();
}

/* The touch being tracked is on the pad of the gesture screen (not on a handle) */
static bool on_pad(void) {
    return s_touch.tracking && !s_touch.pull && !s_touch.top && g_current_view == VIEW_GESTURES;
}

bool gestures_touch_down(int x, int y) {
    bool woke = s_wake_touch;
    s_wake_touch = false;
    s_touch.help = s_touch.tracking = s_touch.pull = s_touch.top = s_touch.ignore = s_touch.moved = false;
    if (touch_blocked()) return false;
    if (g_current_view == VIEW_GESTURES) {
        if (y < UI_CONTENT_Y) return false; /* the status bar: gear, link panel, update badge */
        s_touch.top = y < GESTURE_PAD_Y;
        /* the touch that woke the screen only wakes it: on the pad it would be a key (Tap) */
        s_touch.ignore = woke && !s_touch.top;
    } else if (g_theme.footer_help && ui_footer_visible() && footer_gesture_area(x, y)) {
        s_touch.help = true;
        s_touch.ignore = woke || !g_touch_enabled || !remote_activity_running();
        s_touch.help_view = g_current_view;
        snprintf(s_touch.help_activity, sizeof(s_touch.help_activity), "%s", g_active_activity_id);
    } else if (gestures_pull_handle_at(x, y)) {
        s_touch.pull = true;
    } else {
        return false;
    }
    s_touch.tracking = true;
    s_touch.x0 = s_touch.x = x;
    s_touch.y0 = s_touch.y = y;
    s_touch.shown = -1;
    if (on_pad()) g_screen_dirty = true;
    return true;
}

bool gestures_touch_move(int x, int y) {
    if (!s_touch.tracking) return false;
    /* the touch mark follows the finger: redraw once it moved a few pixels */
    if (on_pad() && (abs(x - s_touch.x) >= 3 || abs(y - s_touch.y) >= 3)) {
        s_touch.x = x;
        s_touch.y = y;
        g_screen_dirty = true;
    }
    if (s_touch.help || s_touch.pull || s_touch.top) {
        int dx = x - s_touch.x0, dy = y - s_touch.y0;
        if (abs(dy) > tap_slop() || abs(dx) > tap_slop()) s_touch.moved = true;
        if (s_touch.help) return true;
        /* Neither handle is a key. The view changes only on release, even
         * when the complete pad has already been pulled into view. */
        bool toward = (s_touch.pull ? dy < 0 : dy > 0) && abs(dy) >= abs(dx);
        transition_drag_pad(toward && abs(dy) > 3 ? dy : 0);
        return true;
    }
    if (s_touch.ignore || s_touch.held >= 0 || s_touch.shown >= 0) return true;
    if (g_current_view != VIEW_GESTURES || !remote_activity_running()) return true;
    int g = gestures_direction(x - s_touch.x0, y - s_touch.y0);
    if (g < 0) return true;
    /* one key per touch: the first direction recognised, kept until the finger lifts */
    s_touch.shown = g;
    remote_haptic_tap();
    s_touch.held_since_ms = get_monotonic_ms();
    if (remote_key_down(k_codes[g])) s_touch.held = g;
    g_screen_dirty = true;
    return true;
}

bool gestures_touch_up(int x, int y) {
    /* a lift ends any touch, also one that was down before the screen went off and so woke it
     * without a new down: the next touch is not the waking one */
    s_wake_touch = false;
    if (s_touch.tracking && on_pad()) g_screen_dirty = true; /* the touch mark goes */
    if (!s_touch.tracking) {
        /* a key held by a touch the screen no longer tracks: never leave it down */
        release_held();
        return false;
    }
    s_touch.tracking = false;
    if (s_touch.ignore) {
        s_touch.ignore = false;
        return true;
    }
    int dx = x - s_touch.x0, dy = y - s_touch.y0;
    bool tap = !s_touch.moved && abs(dx) <= tap_slop() && abs(dy) <= tap_slop();
    if (s_touch.help) {
        if (tap && !touch_blocked() && g_touch_enabled && g_theme.footer_help &&
            ui_footer_visible() && footer_gesture_area(x, y) && g_current_view == s_touch.help_view &&
            remote_activity_running() && !strcmp(s_touch.help_activity, g_active_activity_id)) {
            ui_help_start();
            g_screen_dirty = true;
        }
        return true;
    }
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
    if (tap && remote_activity_running()) {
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

/* A chevron pointing left (dir -1) or right (dir 1), centred on (cx, cy), h high */
static void draw_chevron_h(int cx, int cy, int h, int dir, uint16_t color) {
    int w = h / 2;
    for (int i = 0; i < w; i++) {
        int x = cx + dir * (i - w / 2);
        int half = h / 2 - i;
        fb_fill_rect(x, cy - half - 1, 2, 3, color);
        fb_fill_rect(x, cy + half - 1, 2, 3, color);
    }
}

/* A chevron pointing in direction g, centred on (cx, cy), s pixels across */
static void draw_gesture_chevron(int g, int cx, int cy, int s, uint16_t color) {
    switch (g) {
        case GESTURE_UP:    draw_chevron(cx, cy, s, -1, color); break;
        case GESTURE_DOWN:  draw_chevron(cx, cy, s, 1, color); break;
        case GESTURE_LEFT:  draw_chevron_h(cx, cy, s, -1, color); break;
        case GESTURE_RIGHT: draw_chevron_h(cx, cy, s, 1, color); break;
        default: break;
    }
}

/* A filled disc of radius r */
static void draw_disc(int cx, int cy, int r, uint16_t color) {
    for (int dy = -r; dy <= r; dy++) {
        int dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r) dx++;
        fb_fill_rect(cx - dx, cy + dy, 2 * dx + 1, 1, color);
    }
}

void render_gestures_pull_handle(void) {
    if (!gestures_available()) return;
    int cy = FB_HEIGHT - GESTURE_PULL_H / 2 - 1;
    fb_round(FB_WIDTH / 2 - 42, cy - 1, 26, 2, 1, RGB_DIVIDER, RGB_DIVIDER);
    fb_round(FB_WIDTH / 2 + 16, cy - 1, 26, 2, 1, RGB_DIVIDER, RGB_DIVIDER);
    draw_chevron(FB_WIDTH / 2, cy, 16, -1, RGB_TEAL);
}

/* The stock remote's drawing of a hand swiping, drawn where the stock gesture pad draws it (its
 * line art takes the theme's colour); a theme replaces it with a square icon of its own
 * (GESTURE_THEME_HAND px, remote/themes/<name>/sources.json), drawn at that size in the middle.
 * A remote without either gets a small drawing of the gestures. */
static const char k_hand_png[] = "/opt/luadraws/appscommon/asset/gesture/gesturehand.png";
#define GESTURE_HAND_X   67
#define GESTURE_HAND_Y   179
#define GESTURE_HAND_W   172
#define GESTURE_HAND_H   140
#define GESTURE_THEME_HAND 96
/* The mark under the finger on the pad, as the stock pad's: a disc of the accent colour at 35 % */
#define TOUCH_MARK_R     25
#define TOUCH_MARK_ALPHA 90 /* of 256 */

static void blend_disc(int cx, int cy, int r, uint16_t color, int alpha) {
    int cr = (color >> 11) & 0x1F, cg = (color >> 5) & 0x3F, cb = color & 0x1F;
    for (int dy = -r; dy <= r; dy++) {
        int y = cy + dy;
        if (y < GESTURE_PAD_Y || y >= FB_HEIGHT) continue;
        for (int dx = -r; dx <= r; dx++) {
            int x = cx + dx;
            if (x < 0 || x >= FB_WIDTH || dx * dx + dy * dy > r * r) continue;
            uint16_t p = g_backbuffer[y * FB_WIDTH + x];
            int pr = (p >> 11) & 0x1F, pg = (p >> 5) & 0x3F, pb = p & 0x1F;
            pr += (cr - pr) * alpha / 256;
            pg += (cg - pg) * alpha / 256;
            pb += (cb - pb) * alpha / 256;
            g_backbuffer[y * FB_WIDTH + x] = (uint16_t)((pr << 11) | (pg << 5) | pb);
        }
    }
}

void render_gestures_screen(void) {
    /* the top handle: as on the stock remote, only a chevron pointing down, back to the activity */
    draw_chevron(FB_WIDTH / 2, UI_CONTENT_Y + 12, 18, 1, RGB_TEAL);

    /* the pad is the whole area below: nothing in it looks like a key. A drawing of a hand
     * swiping, the hint above it, and the mark under the finger; the swipe recognised replaces
     * the hint with a large chevron in the accent colour */
    int cx = FB_WIDTH / 2;
    int shown = s_touch.shown;
    char themed[160];
    if (!g_has_wallpaper && !g_theme.glass_controls) {
        int mid = FB_HEIGHT - 40 - GESTURE_THEME_HAND / 2;
        fb_light(cx, mid, FB_WIDTH/2, 109, RGB_TEAL, 5);
    }
    bool hand = theme_stock_path(k_hand_png, themed, sizeof(themed)) != k_hand_png
                    ? blit_png_file((FB_WIDTH - GESTURE_THEME_HAND) / 2, FB_HEIGHT - GESTURE_THEME_HAND - 40,
                                    GESTURE_THEME_HAND, GESTURE_THEME_HAND, k_hand_png)
                    : blit_png_file(GESTURE_HAND_X, GESTURE_HAND_Y, GESTURE_HAND_W, GESTURE_HAND_H, k_hand_png);
    int cy = hand ? GESTURE_PAD_Y + 46 : (GESTURE_PAD_Y + FB_HEIGHT) / 2 - 14;
    if (shown >= 0 && shown < GESTURE_TAP) {
        draw_gesture_chevron(shown, cx, cy, 56, RGB_TEAL);
    } else {
        if (!hand) {
            uint16_t idle = RGB_TEXT_MUTED;
            draw_gesture_chevron(GESTURE_UP, cx, cy - 30, 18, idle);
            draw_gesture_chevron(GESTURE_DOWN, cx, cy + 30, 18, idle);
            draw_gesture_chevron(GESTURE_LEFT, cx - 30, cy, 18, idle);
            draw_gesture_chevron(GESTURE_RIGHT, cx + 30, cy, 18, idle);
            draw_disc(cx, cy, 4, idle);
        }
        if (hand) {
            int mid = FB_HEIGHT - 40 - GESTURE_THEME_HAND / 2;
            draw_gesture_chevron(GESTURE_LEFT, cx - 78, mid, 20, RGB_TEAL);
            draw_gesture_chevron(GESTURE_RIGHT, cx + 78, mid, 20, RGB_TEAL);
        }
        ui_label(12, hand ? cy - 24 : cy + 42, FB_WIDTH - 24, 48,
                 tr(STR_GESTURES_HINT), &g_font_title, RGB_WHITE, true);
    }
    if (on_pad()) blend_disc(s_touch.x, s_touch.y, TOUCH_MARK_R, RGB_TEAL, TOUCH_MARK_ALPHA);
}
