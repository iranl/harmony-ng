/* The LCD gets one frame per call. The two snapshots are reused even if a
 * navigation key interrupts a slide. No animation work runs on an idle UI. */
#include "remote_transition.h"
#include "remote_fb.h"
#include "remote_present.h"
#include "remote_ui.h"
#include "remote_ui_scroll.h"
#include <pthread.h>

#include <string.h>
#include <stdlib.h>

#define TRANSITION_TOP   35  /* preserve the status strip and its hairline */
#define SLIDE_MS         192
#define FADE_MS          136
#define RELEASE_MS        92
#define PAD_MS           208
#define SHADOW           10

enum { SECTION_HOME = 0, SECTION_DEVICES, SECTION_SETTINGS, SECTION_OTHER, SECTION_MENU };

static uint16_t s_from[FB_WIDTH * FB_HEIGHT];
static uint16_t s_to[FB_WIDTH * FB_HEIGHT];
static screen_place_t s_last;
static bool s_have_last = false;
/* On failure the Hub reports the previous activity and replaces the target
 * ID. Only carry a mark if that was the one actually shown. */
static char s_shown_target[sizeof(g_switching_target_id)];
static transition_t s_hint, s_motion;
static uint64_t s_start;
static uint32_t s_elapsed;
static ui_heading_t s_from_heading, s_to_heading;
static int s_anchor;
static struct {
    int delta, amount;
    bool vertical;
    ui_view_t target, drawn;
    transition_t direction;
} s_drag;

/* A single 70 px icon while launching a visible activity. The two
 * framebuffer snapshots remain the only full-size animation buffers. */
typedef struct { int x, y, size; } mark_t;
static struct {
    mark_t start, end;
    uint8_t *pixels;
    bool landing;
    int name_x, name_top, name_h;
    char name[sizeof(g_switching_target_name)];
    char id[sizeof(g_switching_target_id)];
} s_mark;

static void clear_mark(void) {
    free(s_mark.pixels);
    memset(&s_mark, 0, sizeof(s_mark));
}

bool transition_stage_icon(const char *path, int cx, int cy, int size) {
    if (!s_mark.start.size) return false;
    int width = s_mark.start.size, x = s_mark.start.x - width/2;
    int top = s_mark.start.y - width/2;
    const char *id = s_mark.landing ? g_active_activity_id : g_switching_target_id;
    if ((s_mark.landing && cx != FB_WIDTH/2) || strcmp(id, s_mark.id) || size < 1 || size > SWITCH_ICON_SIZE || width > SWITCH_ICON_SIZE ||
        x < 1 || x + width >= FB_WIDTH || top < TRANSITION_TOP || top + width > FB_HEIGHT) {
        clear_mark();
        return false;
    }
    if (s_mark.pixels) {
        if (s_mark.landing) {
            s_mark.end = (mark_t){ cx, cy, size };
            s_mark.name_h = 0;
        }
        return !s_mark.landing;
    }
    s_mark.pixels = fb_copy_icon(SWITCH_ICON_SIZE, path);
    if (!s_mark.pixels) {
        clear_mark();
        return false;
    }
    s_mark.end = (mark_t){ cx, cy, size };
    /* On arrival the live destination owns the exact final pixels, even
     * for a custom icon that uses a different filter at its smaller size. */
    if (s_mark.landing) return false;
    /* Replace the old mark with the underlying row surface. Sample both
     * sides so this also works with a pressed or highlighted row. */
    for (int y = top; y < top + width; y++) {
        uint16_t *row = s_from + y * FB_WIDTH + x;
        for (int i = 0; i < width; i++) row[i] = fb_mix(row[-1], row[width], i*32/width);
    }
    return true;
}

/* A matching single line travels with the mark. Measure it only once and
 * retain no pointer to font storage (a scheduled theme change can free it). */
void transition_stage_name(const char *name, int top) {
    if (!s_mark.landing || !s_mark.pixels || strcmp(name, g_switching_target_name)) return;
    const font_aa_t *font = ui_display_font();
    int width = fb_text_width_aa(name, font);
    if (width > FB_WIDTH - 24 || width == 0) return;
    s_mark.name_x = (FB_WIDTH - width) / 2;
    s_mark.name_top = top;
    s_mark.name_h = font->height;
    memcpy(s_mark.name, g_switching_target_name, sizeof(s_mark.name));
}

enum { LAND_START = 52, LAND_END = 146 };

static void draw_mark(int progress) {
    if (!s_mark.pixels) return;
    mark_t a = s_mark.start, b = s_mark.end;
    /* Keep the old caption clear when a sparse hero moves downwards. */
    int u;
    if (s_mark.landing) {
        if (progress >= LAND_END) return;
        u = progress <= LAND_START ? 0 : (progress - LAND_START) * 256 / (LAND_END - LAND_START);
    } else {
        /* Leave after the lettering starts fading, land before the new caption. */
        u = progress <= 22 ? 0 : progress < 192 ? (progress - 22) * 256 / 170 : 256;
    }
    int t = (u * u * (768 - 2 * u) + 32768) >> 16;
    int x = (a.x * (256-t) + b.x * t + 128) >> 8;
    int y = (a.y * (256-t) + b.y * t + 128) >> 8;
    int size = (a.size * (256-t) + b.size * t + 128) >> 8;
    fb_draw_icon_copy(x, y, size, s_mark.pixels, SWITCH_ICON_SIZE);
    if (s_mark.name_h) {
        int top = SWITCH_LABEL_Y + (SWITCH_LABEL_H - s_mark.name_h) / 2;
        int ty = (top * (256-t) + s_mark.name_top * t + 128) >> 8;
        fb_draw_text_aa(s_mark.name_x, ty, s_mark.name, RGB_WHITE, ui_display_font());
    }
}

screen_place_t screen_place(void) {
    screen_place_t p = { .section = SECTION_OTHER, .id = (int)g_current_view, .menu = g_menu_open };
    p.switching = g_is_switching_activity;
    p.overlay = g_is_syncing_config || g_is_ota_updating || ui_help_active() || ui_sleep_active() ||
                g_key_hint_pending || g_link_panel_open || ui_charging_page_active();
    switch (g_current_view) {
        case VIEW_ACTIVITIES: p.section = SECTION_HOME; p.depth = 0; break;
        case VIEW_DEVICES:    p.section = SECTION_HOME; p.depth = 1; break;
        case VIEW_NUMPAD:     p.section = SECTION_HOME; p.depth = 2; break;
        case VIEW_GESTURES:   p.section = SECTION_HOME; p.depth = 2; break;
        case VIEW_FAVORITES:  p.section = SECTION_HOME; p.depth = 3; break; /* after the number pad */
        case VIEW_DEVICE_BROWSER:
            p.section = SECTION_DEVICES;
            /* the device list 0, the Home Assistant groups 1, a group 2; a device one deeper, the
               options of its select one more */
            p.depth = g_browse_ha + (g_browse_dev >= 0 ? 1 : 0) + (browser_options_cmd() >= 0 ? 1 : 0);
            p.id = browser_options_cmd() >= 0 ? 1000 + browser_options_cmd()
                 : g_browse_dev >= 0 ? g_browse_dev : -2 - g_browse_ha * 64 - g_browse_ha_group;
            break;
        case VIEW_SETTINGS:
            p.section = SECTION_SETTINGS;
            p.id = (int)g_settings_subview;
            p.depth = g_settings_subview == SETTINGS_VIEW_THEME_PICKER ? 3 :
                      g_settings_subview == SETTINGS_VIEW_CATEGORIES ? 0
                    : (g_settings_subview == SETTINGS_VIEW_THEME_SCHEDULE || g_settings_subview == SETTINGS_VIEW_REBOOT || g_settings_subview == SETTINGS_VIEW_FACTORY_RESET ||
                       g_settings_subview == SETTINGS_VIEW_SUSPEND || g_settings_subview == SETTINGS_VIEW_IR_LEARN) ? 2 : 1;
            break;
        case VIEW_PAIRING:    p.section = SECTION_SETTINGS; p.depth = 2; p.id = 100; break;
        default: break;
    }
    if (g_theme.footer_navigation && g_menu_open) {
        p.section = SECTION_MENU;
        p.depth = 0;
        p.id = 0;
    }
    return p;
}

static bool same_page(screen_place_t a, screen_place_t b) {
    if (a.switching || b.switching) return a.switching == b.switching && a.overlay == b.overlay;
    return a.section == b.section && a.depth == b.depth && a.id == b.id &&
           a.menu == b.menu && a.overlay == b.overlay;
}

bool screen_place_same(screen_place_t a, screen_place_t b) { return same_page(a, b); }

transition_t transition_between(screen_place_t from, screen_place_t to) {
    if (from.overlay || to.overlay || same_page(from, to)) return TRANSITION_NONE;
    if (from.switching != to.switching) return to.switching ? TRANSITION_REVEAL : TRANSITION_ARRIVE;
    if (g_theme.footer_navigation && from.section != to.section) {
        if (to.section == SECTION_MENU) return TRANSITION_MENU_UP;
        if (from.section == SECTION_MENU) return TRANSITION_MENU_DOWN;
    }
    if (from.menu != to.menu) return TRANSITION_FADE;
    if (from.section == SECTION_HOME && to.section == SECTION_DEVICES && to.depth > 0)
        return TRANSITION_PUSH; /* commands opened from the activity */
    if (from.section == SECTION_HOME && to.section == SECTION_HOME) {
        if (to.id == VIEW_GESTURES) return TRANSITION_RISE;
        if (from.id == VIEW_GESTURES) return TRANSITION_LOWER;
    }
    if (from.section != to.section || from.depth == to.depth) return TRANSITION_FADE;
    return to.depth > from.depth ? TRANSITION_PUSH : TRANSITION_POP;
}

static void set_hint(transition_t hint) {
    pthread_mutex_lock(&g_render_mutex);
    s_hint = hint;
    pthread_mutex_unlock(&g_render_mutex);
}

void transition_hint_back(void) { set_hint(TRANSITION_POP); }
void transition_hint_forward(void) { set_hint(TRANSITION_PUSH); }

void transition_reset(void) {
    clear_mark();
    s_have_last = false;
    s_shown_target[0] = 0;
    s_hint = s_motion = TRANSITION_NONE;
    s_anchor = 0;
    memset(&s_drag, 0, sizeof(s_drag));
}

static bool neighbour(int delta, bool vertical, ui_view_t *target) {
    if (vertical) {
        if (!gestures_available()) return false;
        *target = delta < 0 ? VIEW_GESTURES : VIEW_DEVICES;
        return g_current_view == (delta < 0 ? VIEW_DEVICES : VIEW_GESTURES);
    }
    if (g_current_view == VIEW_DEVICE_BROWSER && device_browser_in_sub()) {
        *target = g_browse_dev >= 0 ? device_browser_parent() : VIEW_DEVICE_BROWSER;
        return delta > 0;
    }
    if (g_current_view == VIEW_SETTINGS && g_settings_subview != SETTINGS_VIEW_CATEGORIES) {
        *target = VIEW_SETTINGS;
        return delta > 0;
    }
    if (g_current_view == VIEW_GESTURES || g_current_view == VIEW_PAIRING ||
        (g_current_view == VIEW_ACTIVITIES && home_layout_is_carousel()) ||
        g_current_view == VIEW_NOT_PAIRED) return false;
    ui_view_t pages[8];
    int cur = 0, n = ui_top_nav_pages(pages, 8, &cur);
    int next = cur + (delta < 0 ? 1 : -1);
    if (next < 0 || next >= n || pages[cur] != g_current_view || pages[next] == VIEW_NOT_PAIRED)
        return false;
    *target = pages[next];
    return true;
}

static bool request_drag(int delta, bool vertical) {
    pthread_mutex_lock(&g_render_mutex);
    if (delta) {
        screen_place_t p = screen_place();
        if (!g_screen_on || !g_touch_is_down || !s_have_last || !same_page(p, s_last) ||
            p.menu || p.overlay || p.switching || ui_scroll_active() || !fb_can_animate() ||
            !neighbour(delta, vertical, &s_drag.target)) delta = 0;
    }
    if (s_drag.delta != delta) g_screen_dirty = true;
    s_drag.delta = delta;
    s_drag.vertical = vertical;
    pthread_mutex_unlock(&g_render_mutex);
    return delta != 0;
}

bool transition_drag(int dx) { return request_drag(dx, false); }
bool transition_drag_pad(int dy) { return request_drag(dy, true); }

/* Use a small dead zone to decide intent, then move one pixel per pixel.
 * The larger tap/commit thresholds still apply when the finger lifts.
 * Once claimed, the swipe may reverse without a list stealing the touch. */
bool transition_track_swipe(bool claimed) {
    int dx = g_touch_cur_x - g_touch_down_x, dy = g_touch_cur_y - g_touch_down_y;
    if (!claimed && (g_touch_down_y < UI_CONTENT_Y || abs(dx) <= touch_tap_slop() / 2 ||
                     abs(dx) * 2 < abs(dy) * 3 || screen_btn_held() || ui_scroll_active()))
        return false;
    if (transition_drag(dx) && !claimed) {
        ui_press_cancel();
        screen_btn_touch_up(); /* discard a pending hold before it can fire */
        claimed = true;
    }
    return claimed;
}

static transition_t reversed(transition_t t) {
    switch (t) {
        case TRANSITION_RISE:  return TRANSITION_LOWER;
        case TRANSITION_LOWER: return TRANSITION_RISE;
        case TRANSITION_PUSH:  return TRANSITION_POP;
        case TRANSITION_POP:   return TRANSITION_PUSH;
        default:               return TRANSITION_NONE;
    }
}

/* A small penumbra on the exposed page gives depth without shading a
 * full frame. Push and pop are exact spatial reversals of each other. */
static void slide(const uint16_t *base, const uint16_t *page, uint16_t *out, int progress) {
    int travel = (FB_WIDTH * progress + 128) >> 8;
    int edge = FB_WIDTH - travel;
    for (int y = TRANSITION_TOP; y < FB_HEIGHT; y++) {
        int off = y * FB_WIDTH;
        uint16_t *row = out + off;
        memcpy(row, base + off + travel / 3, edge * sizeof(*row));
        memcpy(row + edge, page + off, travel * sizeof(*row));
        if (travel)
            for (int d = 1; d <= SHADOW && d <= edge; d++)
                row[edge-d] = fb_mix(row[edge-d], 0, SHADOW + 1 - d);
    }
}

static void lift(const uint16_t *base, const uint16_t *pad, uint16_t *out, int progress) {
    int height = FB_HEIGHT - TRANSITION_TOP;
    int travel = (height * progress + 128) >> 8;
    int edge = height - travel;
    size_t stride = FB_WIDTH * sizeof(*out);
    memcpy(out, base + (travel / 5) * FB_WIDTH, edge * stride);
    memcpy(out + edge * FB_WIDTH, pad, travel * stride);
    if (travel)
        for (int d = 1; d <= SHADOW && d <= edge; d++) {
            uint16_t *row = out + (edge-d) * FB_WIDTH;
            for (int x = 0; x < FB_WIDTH; x++) row[x] = fb_mix(row[x], 0, SHADOW + 1 - d);
        }
}

/* Each scanline has just one owner. Fading through the theme surface
 * keeps a progress label from ever showing through the incoming controls.
 * With a shared mark, let it settle before bringing in the next caption. */
static void change_activity(transition_t t, const uint16_t *from, const uint16_t *to,
                            uint16_t *out, int progress) {
    for (int y = 0; y < FB_HEIGHT; y++) {
        int split = 54 + y/6;
        int enter = split, duration = 124;
        bool carried = s_mark.pixels && y >= TRANSITION_TOP;
        if (!carried && t == TRANSITION_ARRIVE) {
            /* Wipe down onto a full keypad or the home page. */
            split = enter = 36 + 3*y/8;
            duration = 82;
        } else if (carried) {
            if (t == TRANSITION_ARRIVE) {
                int before = s_mark.name_h ? SWITCH_LABEL_Y + SWITCH_LABEL_H : SWITCH_ICON_Y + SWITCH_ICON_SIZE;
                int after = s_mark.name_h ? s_mark.name_top + s_mark.name_h : s_mark.end.y + (s_mark.end.size+1)/2;
                split = y < before ? 0 : LAND_START;
                enter = LAND_END + y / 12;
                duration = 76;
                if (progress >= LAND_END && y < after + 2) {
                    /* Hand the mark back to the already rendered overview. */
                    memcpy(out + y*FB_WIDTH, to + y*FB_WIDTH, FB_WIDTH * sizeof(*out));
                    continue;
                }
            } else {
                enter = 151 + y / 12;
                duration = 76;
            }
        }
        bool leaving = progress < split;
        const uint16_t *src = leaving ? from : to;
        unsigned a = leaving ? (split - progress) * 32 / split :
                     progress <= enter ? 0 : (progress - enter) * 32 / duration;
        int i = y * FB_WIDTH;
        if (a >= 32) memcpy(out + i, src + i, FB_WIDTH * sizeof(*out));
        else if (!a && !g_has_wallpaper)
            memcpy(out + i, g_bg_wallpaper + i, FB_WIDTH * sizeof(*out));
        else for (int x = 0; x < FB_WIDTH; x++, i++)
            out[i] = fb_mix(g_has_wallpaper ? RGB_BG : g_bg_wallpaper[i], src[i], a);
    }
}

void transition_compose(transition_t t, const uint16_t *from, const uint16_t *to, uint16_t *out, int progress) {
    const int top = FB_WIDTH * TRANSITION_TOP;
    if (progress >= 256 || t == TRANSITION_NONE) {
        memcpy(out, to, FB_SIZE);
        return;
    }
    if (t == TRANSITION_MENU_UP || t == TRANSITION_MENU_DOWN) {
        if (progress < 0) progress = 0;
        int shift = FB_HEIGHT * progress / 256;
        for (int y = 0; y < FB_HEIGHT; y++) {
            const uint16_t *src = t == TRANSITION_MENU_UP
                ? (y < FB_HEIGHT - shift ? from + y * FB_WIDTH : to + (y - (FB_HEIGHT - shift)) * FB_WIDTH)
                : (y < shift ? to + y * FB_WIDTH : from + (y - shift) * FB_WIDTH);
            memcpy(out + y * FB_WIDTH, src, FB_WIDTH * sizeof(uint16_t));
        }
        return;
    }
    if (t == TRANSITION_REVEAL || t == TRANSITION_ARRIVE) {
        if (progress <= 0) { memcpy(out, from, FB_SIZE); return; }
        change_activity(t, from, to, out, progress);
        return;
    }
    memcpy(out, to, top * sizeof(*out));
    if (progress <= 0) {
        memcpy(out + top, from + top, FB_SIZE - top * sizeof(*out));
    } else if (t == TRANSITION_PUSH) {
        slide(from, to, out, progress);
    } else if (t == TRANSITION_POP) {
        slide(to, from, out, 256 - progress);
    } else if (t == TRANSITION_RISE) {
        lift(from + top, to + top, out + top, progress);
    } else if (t == TRANSITION_LOWER) {
        lift(to + top, from + top, out + top, 256 - progress);
    } else {
        unsigned a = (progress + 4) >> 3;
        for (int i = top; i < FB_WIDTH * FB_HEIGHT; i++)
            out[i] = from[i] == to[i] ? to[i] : fb_mix(from[i], to[i], a);
    }
}

/* Smoothstep for opacity. Translation starts with the swipe's momentum
 * and comes to rest with zero velocity. The ARMv5 has no hardware FPU. */
int transition_progress(transition_t t, uint32_t elapsed_ms) {
    unsigned duration = t == TRANSITION_RELEASE ? RELEASE_MS : t == TRANSITION_FADE ? FADE_MS :
                         t == TRANSITION_RISE || t == TRANSITION_LOWER ? PAD_MS : SLIDE_MS;
    if (elapsed_ms >= duration || t == TRANSITION_NONE) return 256;
    int u = (int)(elapsed_ms * 256 / duration);
    if (t == TRANSITION_RELEASE) return 256 - (((256-u)*(256-u) + 128) >> 8);
    if (t == TRANSITION_FADE) return (u * u * (768 - 2 * u) + 32768) >> 16;
    return u + ((u * u * (256 - u) + 32768) >> 16);
}

transition_t transition_prepare(screen_place_t place) {
    transition_t t = TRANSITION_NONE;
    bool same = s_have_last && same_page(s_last, place);
    bool can_move = s_have_last && !place.overlay && !ui_scroll_active() && fb_can_animate();
    if (can_move && same && g_touch_is_down && s_drag.delta && !place.menu && !place.switching &&
        neighbour(s_drag.delta, s_drag.vertical, &s_drag.target)) {
        s_hint = s_motion = TRANSITION_NONE;
        clear_mark();
        return TRANSITION_FOLLOW;
    }
    if (can_move && !g_touch_is_down) {
        if (s_drag.direction && same) {
            /* Cancel: reverse the same two layers, starting at the exact seam
             * shown on the LCD. The live source page will be drawn again. */
            t = reversed(s_drag.direction);
            memcpy(s_from, s_to, sizeof(s_from));
            s_from_heading = s_to_heading;
            s_anchor = 256 - s_drag.amount;
        } else if (same && !s_motion && ui_press_was_drawn() && !place.switching) {
            /* Release the ink after the action has already been handled.
             * A new touch can interrupt it on the very next input event. */
            t = TRANSITION_RELEASE;
            s_anchor = 0;
            memcpy(s_from, g_backbuffer, sizeof(s_from));
            s_from_heading = ui_heading();
        } else if (same) {
            /* Battery, link, clock etc. can repaint the target during a slide. */
            t = s_motion;
        } else {
            t = transition_between(s_last, place);
            if (s_hint && (t == TRANSITION_FADE || t == TRANSITION_PUSH || t == TRANSITION_POP))
                t = s_hint;
            if (s_drag.direction && s_drag.direction == t && s_drag.drawn == g_current_view) {
                s_anchor = s_drag.amount;
            } else if (t != TRANSITION_NONE) {
                memcpy(s_from, g_backbuffer, sizeof(s_from));
                s_from_heading = ui_heading();
                s_anchor = 0;
            }
        }
    }
    if (!same || (t != TRANSITION_REVEAL && t != TRANSITION_ARRIVE)) clear_mark();
    if (!same && t == TRANSITION_ARRIVE && g_current_view == VIEW_DEVICES && !s_motion &&
        !g_has_wallpaper && remote_activity_running() && !strcmp(g_active_activity_id, s_shown_target)) {
        s_mark.landing = true;
        s_mark.start = (mark_t){FB_WIDTH/2, SWITCH_ICON_Y + SWITCH_ICON_SIZE/2, SWITCH_ICON_SIZE};
        memcpy(s_mark.id, s_shown_target, sizeof(s_mark.id));
    }
    if (!same && t == TRANSITION_REVEAL && s_last.section == SECTION_HOME &&
        s_last.id == VIEW_ACTIVITIES && !s_last.menu && !s_motion && !s_drag.direction && !g_has_wallpaper) {
        mark_t *m = &s_mark.start;
        if (home_icon_origin(g_switching_target_id, &m->x, &m->y, &m->size))
            memcpy(s_mark.id, g_switching_target_id, sizeof(s_mark.id));
    }
    memset(&s_drag, 0, sizeof(s_drag));
    if (!same || t == TRANSITION_NONE) s_motion = TRANSITION_NONE;
    if (t == TRANSITION_NONE) s_anchor = 0;
    s_hint = TRANSITION_NONE;
    if (place.switching) memcpy(s_shown_target, g_switching_target_id, sizeof(s_shown_target));
    s_last = place;
    s_have_last = true;
    return t;
}

/* Decode and lay out a neighbour once, on the first drag frame. Subsequent
 * SYNs move only pixels. Neither page owns the other's input or history. */
static bool follow_finger(void) {
    transition_t dir = s_drag.vertical ? TRANSITION_RISE : TRANSITION_PUSH;
    if (s_drag.delta > 0) dir = reversed(dir);
    if (dir != s_drag.direction || s_drag.target != s_drag.drawn) {
        render_frame();
        memcpy(s_from, g_backbuffer, sizeof(s_from));
        s_from_heading = ui_heading();
        render_adjacent_page(s_drag.target);
        memcpy(s_to, g_backbuffer, sizeof(s_to));
        s_to_heading = ui_heading();
        s_drag.direction = dir;
        s_drag.drawn = s_drag.target;
    }
    int length = s_drag.vertical ? FB_HEIGHT - TRANSITION_TOP : FB_WIDTH;
    int px = abs(s_drag.delta);
    if (px > length) px = length;
    s_drag.amount = (px * 256 + length/2) / length;
    transition_compose(dir, s_from, s_to, g_backbuffer, s_drag.amount);
    ui_blend_heading(s_from, s_to, s_from_heading, s_to_heading, s_drag.amount);
    bool flipped = fb_present(g_backbuffer, true);
    if (flipped || fb_can_animate()) return flipped;
    memset(&s_drag, 0, sizeof(s_drag));
    render_frame();
    fb_present(g_backbuffer, false);
    return false;
}

/* A half-frame lead shows motion immediately. On a fresh page flip the
 * first wait may be very short. Avoid showing the same frame twice. */
static bool step(void) {
    uint64_t elapsed = get_monotonic_ms() - s_start + 12;
    if (elapsed < s_elapsed + 12) elapsed = s_elapsed + 12;
    s_elapsed = elapsed > PAD_MS ? PAD_MS : (uint32_t)elapsed;
    /* Only the remaining distance needs to settle after a drag. */
    unsigned span = 256 - s_anchor;
    unsigned pace = span < 104 ? 104 : span;
    int progress = transition_progress(s_motion, s_elapsed * 256 / pace);
    progress = s_anchor + ((progress * span + 128) >> 8);
    uint64_t t0 = get_monotonic_us();
    transition_compose(s_motion, s_from, s_to, g_backbuffer, progress);
    if (s_motion == TRANSITION_REVEAL || s_motion == TRANSITION_ARRIVE) draw_mark(progress);
    else ui_blend_heading(s_from, s_to, s_from_heading, s_to_heading, progress);
    uint64_t t1 = get_monotonic_us();
    bool flipped = fb_present(g_backbuffer, true);
    /* fb_present reports the presentation method, not whether a copied
     * frame made it to the display. Only stop if we lost pacing entirely. */
    bool paced = flipped || fb_can_animate();
    if (!paced && progress < 256) {
        memcpy(g_backbuffer, s_to, sizeof(s_to));
        draw_mark(256);
        fb_present(g_backbuffer, false);
    }
    if (progress >= 256 || !paced) {
        s_motion = TRANSITION_NONE;
        clear_mark();
    }
    if (frame_timing_enabled()) {
        frame_timing_t ft = { "transition", g_theme.name, home_layout_name(),
                              (uint32_t)(t1 - t0), (uint32_t)(get_monotonic_us() - t1), flipped, 0, 0 };
        frame_timing_record(&ft);
    }
    return flipped;
}

bool transition_play(transition_t t) {
    if (t == TRANSITION_FOLLOW) return follow_finger();
    s_to_heading = ui_heading();
    memcpy(s_to, g_backbuffer, sizeof(s_to));
    if (s_motion == TRANSITION_NONE) {
        s_start = get_monotonic_ms();
        s_elapsed = 0;
    }
    s_motion = t;
    return step();
}

bool transition_active(void) {
    pthread_mutex_lock(&g_render_mutex);
    bool active = s_motion != TRANSITION_NONE;
    pthread_mutex_unlock(&g_render_mutex);
    return active;
}

void transition_tick(void) {
    pthread_mutex_lock(&g_render_mutex);
    if (s_motion != TRANSITION_NONE && g_screen_on && g_fb_mem && !g_screen_dirty)
        step();
    pthread_mutex_unlock(&g_render_mutex);
}
