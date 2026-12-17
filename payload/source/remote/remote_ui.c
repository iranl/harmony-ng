#include "remote_ui.h"
#include "remote_config.h"
#include "remote_fb.h"
#include "remote_power.h"
#include "remote_rf.h"
#include "remote_rf_ota.h"
#include "remote_present.h"
#include "remote_ui_scroll.h"
#include "remote_transition.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>

/* A positional highlight, not a second input path. It never sends a command.
 * The input loop arms it on SYN, after both coordinates and wake suppression. */
static bool s_press;
static bool s_press_drawn;
static ui_view_t s_press_view;
static bool s_local_keys;

bool ui_key_focus(void) {
    return g_physical_nav_enabled || !g_touch_enabled;
}

/* Settings and the menu also accept the rocker with physical nav off.
 * A focus indicator belongs there as soon as the user presses a key. */
void ui_local_key_used(void) { s_local_keys = true; }
bool ui_local_focus(void) { return s_local_keys || ui_key_focus(); }

void ui_press_begin(void) {
    s_local_keys = false;
    s_press = true;
    s_press_view = g_current_view;
    g_screen_dirty = true;
}

void ui_press_cancel(void) {
    if (s_press) g_screen_dirty = true;
    s_press = false;
}

bool ui_press_was_drawn(void) { return s_press_drawn; }

bool ui_panel_pressed(int x, int y, int w, int h) {
    bool hit = s_press && g_touch_is_down && g_screen_on && s_press_view == g_current_view &&
           g_touch_down_x >= x && g_touch_down_x < x + w && g_touch_down_y >= y && g_touch_down_y < y + h;
    if (hit) s_press_drawn = true;
    return hit;
}

bool ui_pressed(int x, int y, int w, int h) {
    return s_press && !ui_scroll_active() &&
           !g_menu_open && !g_link_panel_open && !g_key_hint_pending &&
           !ui_help_active() && !ui_sleep_active() &&
           ui_panel_pressed(x, y, w, h);
}

void ui_clear_panel(void) {
    if (g_has_wallpaper) fb_fill_rect(0, 35, FB_WIDTH, FB_HEIGHT - 35, RGB_BG);
    else memcpy(g_backbuffer + 35 * FB_WIDTH, g_bg_wallpaper + 35 * FB_WIDTH,
                (FB_HEIGHT - 35) * FB_WIDTH * sizeof(uint16_t));
}

/* An empty list keeps its own page heading and status indicators. */
void ui_empty(const char *title, const char *hint, const char *detail) {
    int cx = FB_WIDTH / 2, y = UI_CONTENT_Y + 70;
    if (!g_has_wallpaper) fb_light(cx, y, 106, 62, RGB_TEAL, 4);
    for (int i = -1; i <= 1; i++) {
        uint16_t ink = i ? RGB_TEXT_MUTED : RGB_TEAL;
        fb_fill_rect(cx - 18, y + i*10 - 2, 4, 4, ink);
        fb_fill_rect(cx - 9, y + i*10 - 1, i == 1 ? 18 : 27, 2, ink);
    }
    ui_label(12, y + 20, 216, 50, title, ui_display_font(), RGB_WHITE, true);
    ui_label(12, y + 74, 216, 42, hint, &g_font_main, RGB_TEXT_MUTED, true);
    if (detail) ui_label(12, y + 116, 216, 44, detail, &g_font_main, RGB_TEXT_MUTED, true);
}

void ui_panel_heading(const char *title) {
    ui_clear_panel();
    fb_chevron(21, UI_CONTENT_Y + 17, true, RGB_TEAL);
    ui_label(40, UI_CONTENT_Y + 1, FB_WIDTH - 52, 32, title, &g_font_title, RGB_WHITE, false);
}

void ui_back_heading(const char *title, int width) {
    int h = SETTINGS_LIST_Y - UI_CONTENT_Y;
    bool rtl = remote_lang_is_rtl();
    bool down = ui_pressed(0, UI_CONTENT_Y, width, h);
    if (down) fb_light(rtl ? width : 0, UI_CONTENT_Y + h/2, width, h/2, RGB_TEAL, 10);
    fb_chevron(rtl ? width - 18 : 18, UI_CONTENT_Y + h/2, !rtl, down ? RGB_WHITE : RGB_TEAL);
    ui_label(rtl ? 12 : 34, UI_CONTENT_Y, width - 46, h, title,
             &g_font_title, down ? RGB_WHITE : RGB_TEAL, false);
}

/* Keep the page visible behind a transient menu without competing text. */
void ui_scrim(void) {
    for (int i = 35 * FB_WIDTH; i < FB_WIDTH * FB_HEIGHT; i++)
        g_backbuffer[i] = fb_mix(g_backbuffer[i], RGB_BG, 23);
}

/* Colour and a single leading edge distinguish focus from a press.
 * No nested outlines or bevels on the 240 px wide display. */
void ui_confirm_key(int x, int y, int w, int h) {
    fb_fill_rect(x, y, w, h, g_theme.pal.warning_bg);
    fb_fill_rect(x, y, 3, h, RGB_YELLOW);
}

void ui_key(int x, int y, int w, int h, bool focused, bool pressed) {
    uint16_t surface = pressed ? fb_mix(RGB_CARD_SEL, RGB_TEAL, 13)
                     : focused ? fb_mix(RGB_CARD_SEL, RGB_TEAL, 4)
                     : fb_mix(RGB_CARD, RGB_WHITE, 2);
    fb_round(x, y, w, h, 3, surface, surface);
    if (focused) fb_fill_rect(x, y + 2, 2, h - 4, RGB_TEAL);
}

/* Flush keys share one surface. Mark the gutters in the existing tap grid
 * with inset rules, reserving a brighter fill for a real press or focus. */
void ui_cell(int x, int y, int w, int h, bool focused, bool pressed) {
    if (pressed || focused) ui_key(x, y, w, h, focused, pressed);
    else if (g_has_wallpaper) fb_fill_rect(x, y, w, h, RGB_CARD);
    fb_fill_rect(x + 4, y + h + 1, w - 8, 1, RGB_DIVIDER);
    if (x + w < FB_WIDTH - 16)
        fb_fill_rect(x + w + 2, y + 6, 1, h - 12, RGB_DIVIDER);
}

void ui_row(int x, int y, int w, int h, bool focused, bool pressed, bool divider) {
    if (g_has_wallpaper) fb_fill_rect(x, y, w, h, RGB_CARD);
    if (pressed || focused) {
        int edge = remote_lang_is_rtl() ? x + w - 2 : x;
        if (w >= FB_WIDTH - 20) {
            fb_light(edge, y + h/2, w + 60, h/2 + 1, RGB_TEAL, pressed ? 14 : 8);
        } else {
            fb_fill_rect(x, y, w, h, pressed ? fb_mix(RGB_CARD_SEL, RGB_TEAL, 10) : RGB_CARD_SEL);
        }
        fb_fill_rect(edge, y + 3, 2, h - 6, RGB_TEAL);
    }
    if (divider) fb_fill_rect(x + 6, y + h + 1, w - 12, 1, RGB_DIVIDER);
}

/* A step up from a page heading. Classic and older theme packs stay
 * readable with their own selected title face. */
const font_aa_t *ui_display_font(void) {
    const font_aa_t *face = g_font_size == RF_FONT_XLARGE ? g_theme.font_display :
                            g_font_size == RF_FONT_LARGE ? g_theme.font_title_xlarge : g_theme.font_title_large;
    return face && face->height >= g_font_title.height ? face : &g_font_title;
}

/* Equipment names need enough weight at a glance, even in the denser
 * seven-row layout. The label fitter still steps down for long models. */
const font_aa_t *ui_device_font(void) {
    const font_aa_t *medium = g_theme.font_title_large;
    return medium && medium->height > g_font_title.height ? medium : &g_font_title;
}

/* Preserve words and the chosen size whenever both lines fit. The
 * intermediate face prevents an XL label losing half its height for the
 * sake of a few pixels. Never scale a bitmap glyph during a frame. */
void ui_label(int x, int y, int w, int h, const char *text, const font_aa_t *font,
              uint16_t color, bool center) {
    if (!font || !text || !text[0] || w <= 0 || h <= 0) return;
    const font_aa_t *faces[] = { font, &g_font_title, g_theme.font_title_large, &g_font_main,
                                 g_theme.font_main_large, g_theme.font_main_base };
    char a[128], b[128];
    int lines = 0;
    const font_aa_t *small = font;
    for (size_t i = 0; i < sizeof(faces)/sizeof(faces[0]); i++) {
        const font_aa_t *f = faces[i];
        if (!f || (i && f->height >= small->height)) continue;
        small = f;
        if (f->height > h) continue;
        if (fb_text_width_aa(text, f) <= w) {
            fb_fit_text_aa(a, sizeof(a), text, f, w);
            lines = 1;
        } else if (2 * f->height <= h && strpbrk(text, " /-")) {
            lines = fb_split_text(a, b, sizeof(a), text, f, w, false);
        }
        if (lines) { font = f; break; }
    }
    if (!lines) {
        font = small;
        if (2 * font->height <= h) lines = fb_split_text(a, b, sizeof(a), text, font, w, true);
        else {
            fb_fit_text_aa(a, sizeof(a), text, font, w);
            lines = 1;
        }
    }
    int ty = y + (h - lines * font->height) / 2;
    for (int i = 0; i < lines; i++) {
        const char *line = i ? b : a;
        int space = w - fb_text_width_aa(line, font);
        int tx = center ? x + space / 2 : remote_lang_is_rtl() ? x + space : x;
        fb_draw_text_aa(tx, ty + i * font->height, line, color, font);
    }
}

void show_notice(const char *msg, int duration_ms) {
    if (!msg) {
        g_notice_msg[0] = '\0';
        g_notice_until_ms = 0;
        g_screen_dirty = true;
        return;
    }
    strncpy(g_notice_msg, msg, sizeof(g_notice_msg) - 1);
    g_notice_until_ms = get_monotonic_ms() + duration_ms;
    g_screen_dirty = true;
}

/* Right side of the status bar, laid out from the right edge: time, battery (icon or percentage), USB, RF link,
   sleep timer, NAV indicator, update badge. The gear sits alone at the left. */
#define HDR_Y 9

#define LINK_BARS_W 15  /* four 3 px bars, 1 px apart */
#define BATT_W      21  /* 19 px body and a 2 px terminal */
#define SLEEP_ICON_W 13 /* a stopwatch: an 11 px dial, its button above */

/* Bars, USB and battery stand on the clock's baseline and are no taller than its digits */
#define HDR_GLYPH_H 9
#define HDR_BASE    (HDR_Y + 11)  /* last row of the digits */

static const char *link_badge(const link_quality_t *q) {
    return q->state == LINK_NO_HUB ? tr(STR_NO_HUB) : q->state == LINK_HUB_SILENT ? tr(STR_HUB_SILENT) : NULL;
}

void header_layout(header_layout_t *l) {
    const font_aa_t *hdr_font = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
    int x = FB_WIDTH - 4 - fb_text_width_aa("00:00", hdr_font); /* time */
    x -= 4 + BATT_W + 4;                                          /* battery */
    if (strcmp(g_battery_info.powersource, "usb") == 0) x -= 2 + 18; /* USB */
    link_quality(get_monotonic_ms(), &l->link);
    /* Keep the space for the page name stable when the link drops. The
     * translated warning fits below the status icons, in the dots' row. */
    l->link_w = LINK_BARS_W;
    l->link_x = x - l->link_w;
    x -= 4 + l->link_w;
    l->sleep_x = -1;
    if (ui_sleep_timer_running()) {
        x -= 2 + SLEEP_ICON_W;
        l->sleep_x = x;
        x -= 4;
    }
    l->nav_x = -1;
    l->nav_w = 0;
    bool ota_avail = g_update_ota_available && harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0;
    l->update_x = -1;
    l->update_w = 18;
    if (g_update_config_available || ota_avail) {
        x -= 6 + l->update_w;
        l->update_x = x;
    }
}

/* The sleep timer icon: a stopwatch SLEEP_ICON_W wide standing on the baseline (bottom row) */
static void draw_stopwatch(int x, int base, uint16_t col) {
    /* an 11 px ring, row by row: the half widths of its outer and inner edge */
    static const int8_t outer[11] = { 2, 4, 5, 5, 5, 5, 5, 5, 5, 4, 2 };
    static const int8_t inner[11] = { -1, 2, 3, 4, 4, 4, 4, 4, 3, 2, -1 };
    int cx = x + SLEEP_ICON_W / 2, top = base - 10;
    for (int r = 0; r < 11; r++) {
        int o = outer[r], i = inner[r];
        if (i < 0) fb_fill_rect(cx - o, top + r, 2 * o + 1, 1, col);
        else {
            fb_fill_rect(cx - o, top + r, o - i, 1, col);
            fb_fill_rect(cx + i + 1, top + r, o - i, 1, col);
        }
    }
    fb_fill_rect(cx - 1, top - 3, 3, 2, col);   /* the button */
    fb_fill_rect(cx, top + 2, 1, 4, col);       /* the hand, from the centre up */
    fb_fill_rect(cx, top + 5, 3, 1, col);       /* and to the right */
}

/* Four-pixel digits plus a one-pixel gap: even 100% fits the 21px icon slot.
 * Keep this independent of theme/list font scaling so link warnings retain their width. */
static void draw_battery_percent(int x, int y, int percent, uint16_t color) {
    static const uint8_t glyphs[11][7] = {
        {6,9,9,9,9,9,6}, {2,6,2,2,2,2,7}, {6,9,1,2,4,8,15},
        {14,1,1,6,1,1,14}, {2,6,10,10,15,2,2}, {15,8,8,14,1,1,14},
        {6,8,8,14,9,9,6}, {15,1,2,2,4,4,4}, {6,9,9,6,9,9,6},
        {6,9,9,7,1,1,6}, {9,10,2,4,8,5,9}
    };
    char text[8];
    snprintf(text, sizeof(text), "%d%%", percent);
    int width = (int)strlen(text) * 5 - 1;
    x += (BATT_W - width) / 2;
    for (const char *c = text; *c; c++, x += 5) {
        int glyph = *c == '%' ? 10 : *c - '0';
        for (int row = 0; row < 7; row++)
            for (int col = 0; col < 4; col++)
                if (glyphs[glyph][row] & (1 << (3-col))) fb_fill_rect(x+col, y+row, 1, 1, color);
    }
}

static ui_heading_t s_heading;
static void draw_page_title(const header_layout_t *l, ui_view_t page);

static void draw_header(ui_view_t page, bool sample) {
    /* A single illuminated strip, with a stable baseline for all indicators. */
    if (g_has_wallpaper) {
        fb_wash(0, 36, g_theme.pal.status_bg, RGB_HEADER);
        fb_light(25, -19, 185, 57, RGB_TEAL, 10);
    }
    uint16_t gear_col = g_menu_open ? RGB_TEAL : RGB_WHITE;
    if (g_menu_open) fb_round(3, 3, HDR_GEAR_W - 6, 28, 3, RGB_CARD_SEL, RGB_CARD_SEL);
    if (!blit_png_file(6, 6, 22, 22, "/opt/luadraws/appscommon/asset/footer/settings.png"))
        fb_draw_cog(17, 17, gear_col);

    if (sample) read_remote_battery();
    header_layout_t l;
    header_layout(&l);

    if (l.update_x >= 0) {
        bool ota_avail = g_update_ota_available && harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0;
        int nx = l.update_x, ny = HDR_Y;
        uint16_t n_fg = RGB_BLACK;
        fb_fill_rect(nx, ny, l.update_w, 16, ota_avail ? RGB_YELLOW : RGB_TEAL);
        fb_draw_rect(nx, ny, l.update_w, 16, RGB_WHITE);
        fb_fill_rect(nx + 8, ny + 3, 2, 5, n_fg);
        fb_fill_rect(nx + 5, ny + 8, 8, 1, n_fg);
        fb_fill_rect(nx + 6, ny + 9, 6, 1, n_fg);
        fb_fill_rect(nx + 7, ny + 10, 4, 1, n_fg);
        fb_fill_rect(nx + 8, ny + 11, 2, 1, n_fg);
        fb_fill_rect(nx + 4, ny + 13, 10, 1, n_fg);
    }

    if (l.nav_x >= 0) {
        int cx = l.nav_x + l.nav_w / 2;
        int cy = HDR_Y + 8;
        fb_fill_rect(l.nav_x, HDR_Y, l.nav_w, 16, RGB_TEAL);
        fb_draw_rect(l.nav_x, HDR_Y, l.nav_w, 16, RGB_WHITE);
        fb_fill_rect(cx - 1, cy - 5, 3, 11, RGB_BLACK);
        fb_fill_rect(cx - 5, cy - 1, 11, 3, RGB_BLACK);
        fb_fill_rect(cx, cy, 1, 1, RGB_TEAL);
    }

    if (l.sleep_x >= 0) draw_stopwatch(l.sleep_x, HDR_BASE, RGB_CYAN);

    int x = l.link_x;
    const char *badge = link_badge(&l.link);
    int offset = badge ? -6 : 0;
    const font_aa_t *hdr_font = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
    if (badge) {
        uint16_t alert = l.link.state == LINK_NO_HUB ? RGB_RED : RGB_YELLOW;
        for (int i = 0; i < 9; i++) {
            fb_fill_rect(x + 2 + i, HDR_BASE + offset - 8 + i, 2, 1, alert);
            fb_fill_rect(x + 10 - i, HDR_BASE + offset - 8 + i, 2, 1, alert);
        }
        int tx = FB_WIDTH - 4 - fb_text_width_aa(badge, hdr_font);
        fb_draw_text_aa(tx, 18, badge, alert, hdr_font);
    } else {
        /* Signal bars, like Wi-Fi: one bar is amber */
        uint16_t on = l.link.bars == 1 ? RGB_YELLOW : RGB_TEAL;
        for (int b = 0; b < 4; b++) {
            int h = 3 + 2 * b;
            fb_fill_rect(x + 4 * b, HDR_BASE + 1 - h, 3, h, b < l.link.bars ? on : RGB_CARD_BORDER);
        }
    }
    x += l.link_w;

    if (strcmp(g_battery_info.powersource, "usb") == 0) {
        blit_png_file(x + 2, HDR_Y + offset, 18, 14, "/opt/luadraws/appscommon/asset/header/usb.png");
        x += 2 + 18;
    }

    /* Battery outline with a fill for the level: teal while charging, red at 20 % or less */
    int bx = x + 4, by = HDR_BASE + offset + 1 - HDR_GLYPH_H, bw = BATT_W - 2;
    int pct = g_battery_info.percent > 100 ? 100 : g_battery_info.percent;
    uint16_t fill = g_battery_info.charging ? RGB_TEAL : pct <= 20 ? RGB_RED : RGB_WHITE;
    if (g_battery_display == BATTERY_DISPLAY_PERCENT) {
        draw_battery_percent(bx, HDR_BASE + offset - 6, pct, fill);
    } else {
        fb_draw_rect(bx, by, bw, HDR_GLYPH_H, RGB_WHITE);
        fb_fill_rect(bx + bw, by + 3, 2, HDR_GLYPH_H - 6, RGB_WHITE);
        int fw = (bw - 4) * pct / 100;
        if (fw < 1) fw = 1;
        fb_fill_rect(bx + 2, by + 2, fw, HDR_GLYPH_H - 4, fill);
    }

    time_t now = ui_wall_time();
    struct tm *tm_info = localtime(&now);
    char time_str[16] = "12:00";
    if (tm_info) strftime(time_str, sizeof(time_str), "%H:%M", tm_info);
    fb_draw_text_aa(FB_WIDTH - 4 - fb_text_width_aa(time_str, hdr_font), HDR_Y + offset, time_str, RGB_WHITE, hdr_font);

    draw_page_title(&l, page);
}

void render_header(void) {
    draw_header(g_current_view, true);
}

int ui_screen_btn_row_h(void) {
    int h = g_font_main.height + 25;
    return h < 40 ? 40 : h;
}

int ui_list_row_h(void) {
    /* At Large and XL leave room for a second line and keep a whole
     * number of device rows on screen. Normal retains seven rows. */
    int h = g_font_main.height * 2 + 3;
    if (h <= LIST_ROW_H) return LIST_ROW_H;
    if (h <= 41) return 41;
    return h < 49 ? 49 : h;
}

int ui_list_row_pitch(void) {
    return ui_list_row_h() + LIST_ROW_GAP;
}

int ui_list_page_size(void) {
    int p = ui_list_row_pitch();
    int r = (FB_HEIGHT - UI_CONTENT_Y - 6) / p;
    return r < 3 ? 3 : r;
}

int ui_top_nav_pages(ui_view_t *out, int max, int *cur_idx) {
    ui_view_t list[8];
    int n = 0;
    if (!is_remote_paired()) {
        list[n++] = VIEW_NOT_PAIRED;
        list[n++] = VIEW_SETTINGS;
    } else {
        bool has_acts = has_configured_activities();
        bool running = remote_activity_running();
        if (has_acts) list[n++] = VIEW_ACTIVITIES;
        if (running) {
            list[n++] = VIEW_DEVICES;
            if (activity_numpad_enabled()) list[n++] = VIEW_NUMPAD;
            if (activity_favorites_enabled()) list[n++] = VIEW_FAVORITES;
        }
        list[n++] = VIEW_DEVICE_BROWSER;
        list[n++] = VIEW_SETTINGS;
    }
    if (out) {
        for (int i = 0; i < n && i < max; i++) out[i] = list[i];
    }
    if (cur_idx) {
        ui_view_t target = g_current_view;
        if (target == VIEW_PAIRING) target = VIEW_SETTINGS;
        else if (target == VIEW_GESTURES) target = VIEW_DEVICES;
        *cur_idx = 0;
        for (int i = 0; i < n; i++) {
            if (list[i] == target) { *cur_idx = i; break; }
        }
    }
    return n;
}

int activity_pages(int *current) {
    /* Help and the Sleep Timer cover the page under them, where top-bar switching does not run */
    if (ui_help_active() || ui_sleep_active()) return 0;
    return ui_top_nav_pages(NULL, 0, current);
}

/* Left edge of the leftmost element at the right of the status bar */
static int header_right_edge(const header_layout_t *l) {
    int right = l->link_x;
    if (l->sleep_x >= 0 && l->sleep_x < right) right = l->sleep_x;
    if (l->nav_x >= 0 && l->nav_x < right) right = l->nav_x;
    if (l->update_x >= 0 && l->update_x < right) right = l->update_x;
    return right;
}

/* The middle of the room between the gear and the elements at the right, where the page title
   and the dots under it are centred */
static int header_centre_x(const header_layout_t *l) {
    return (HDR_GEAR_W + header_right_edge(l)) / 2;
}

int page_dots_x(const header_layout_t *l, int pages) {
    /* centred in the room between the gear and the leftmost element at the right */
    int right = header_right_edge(l);
    int pitch = (pages > 4) ? 9 : PAGE_DOT_PITCH;
    int w = (pages - 1) * pitch + PAGE_DOT_SIZE;
    if (right - HDR_GEAR_W < w + 8) return -1;
    return header_centre_x(l) - w / 2;
}

int page_dots_y(bool titled) {
    return titled ? PAGE_TITLE_Y + 24 : HDR_Y + 8 - PAGE_DOT_SIZE / 2;
}

static const char *page_title(ui_view_t page) {
    if (page == VIEW_PAIRING || page == VIEW_NOT_PAIRED) return tr(STR_RF_PAIRING_LINK);
    if (ui_help_active() || ui_sleep_active()) return NULL;
    switch (page) {
        case VIEW_ACTIVITIES:     return tr(STR_ACTIVITIES);
        case VIEW_DEVICE_BROWSER: return tr(STR_DEVICES);
        case VIEW_SETTINGS:       return tr(STR_SETTINGS);
        case VIEW_DEVICES:
        case VIEW_GESTURES:
        case VIEW_NUMPAD:
        case VIEW_FAVORITES: {
            /* the running activity's own pages: its name, as the stock remote showed it (the number
               pad and favorites have their own heading under the status bar) */
            if (page == VIEW_DEVICES && remote_activity_running() && !get_active_dev_cmd_count())
                return tr(STR_ACTIVITY_OVERVIEW);
            const rf_activity_t *act = remote_activity_running() ? rf_activity_by_id(g_active_activity_id) : NULL;
            return act && act->name[0] ? act->name : tr(STR_COMMANDS);
        }
        default: return NULL;
    }
}

const char *ui_page_title(void) {
    return page_title(g_current_view);
}

ui_heading_t ui_heading(void) { return s_heading; }

static void draw_marker(ui_heading_t bar) {
    uint16_t tint = fb_mix(RGB_HEADER, RGB_WHITE, 14);
    for (int i = 0; i < bar.pages; i++)
        fb_fill_rect(bar.x + i * bar.pitch + 1, bar.y, 4, 3, tint);
    fb_fill_rect(bar.marker - 1, bar.y, 8, 3, RGB_TEAL);
}

/* The clock, alerts and battery always show the newest values. Only the title
 * changes opacity. Move one marker instead of flashing two selected pages. */
void ui_blend_heading(const uint16_t *from, const uint16_t *to, ui_heading_t a, ui_heading_t b, int progress) {
    if (!a.pages || a.pages != b.pages || a.x != b.x || a.y != b.y || b.right <= HDR_GEAR_W + 3 ||
        a.right != b.right || progress >= 256) return;
    /* Two overlapping words are hard to read if a finger stops halfway.
     * Move the outgoing title a few pixels and fade through the clear
     * background. Identical titles (e.g. Number pad to Favorites) stay put. */
    int left = HDR_GEAR_W + 3;
    bool changed = false;
    for (int y = 0; y < b.y && !changed; y++) {
        int off = y * FB_WIDTH + left;
        changed = memcmp(from + off, to + off, (b.right - left) * sizeof(uint16_t)) != 0;
    }
    if (changed) {
        bool leaving = progress < 128;
        int strength = abs(progress - 128);
        if (strength > 64 || g_has_wallpaper) strength = 64;
        int shift = (64 - strength) * 7 / 64;
        if (leaving == (b.marker > a.marker)) shift = -shift;
        const uint16_t *title = leaving ? from : to;
        for (int y = 0; y < b.y; y++) {
            int off = y * FB_WIDTH;
            for (int x = left; x < b.right; x++) {
                int src = x - shift;
                uint16_t bg = g_bg_wallpaper[off + x];
                uint16_t c = src >= left && src < b.right ? title[off + src] : bg;
                g_backbuffer[off + x] = fb_mix(bg, c, 8 + strength * 24 / 64);
            }
        }
    }
    if (!g_has_wallpaper && a.marker != b.marker) {
        int width = (b.pages - 1) * b.pitch + 8;
        for (int y = b.y; y < b.y + 3; y++) {
            int off = y * FB_WIDTH + b.x - 1;
            memcpy(g_backbuffer + off, g_bg_wallpaper + off, width * sizeof(uint16_t));
        }
        b.marker = (a.marker * (256 - progress) + b.marker * progress + 128) >> 8;
        draw_marker(b);
    }
}

/* The page title in the middle of the status bar, with the primary page dots under it */
static void draw_page_title(const header_layout_t *l, ui_view_t page) {
    int cur = 0;
    int pages = activity_pages(&cur);
    if (page != g_current_view && page != VIEW_GESTURES) {
        ui_view_t views[8];
        pages = ui_top_nav_pages(views, 8, NULL);
        for (int i = 0; i < pages; i++) if (views[i] == page) cur = i;
    }
    s_heading = (ui_heading_t){0};
    const char *title = page_title(page);
    int left = HDR_GEAR_W + 4, right = header_right_edge(l) - 6;
    bool titled = false;
    if (title && title[0] && right - left > 24) {
        /* The status bar's font, which does not grow with the list font size, like the clock */
        const font_aa_t *font = g_theme.font_title_base ? g_theme.font_title_base : &g_font_title;
        if (g_theme.font_title_large && g_theme.font_title_large->height <= 23 &&
            fb_text_width_aa(title, g_theme.font_title_large) <= right - left) font = g_theme.font_title_large;
        if (fb_text_width_aa(title, font) > right - left && g_theme.font_main_base)
            font = g_theme.font_main_base;
        char fitted[96];
        const char *text = fb_fit_text_aa(fitted, sizeof(fitted), title, font, right - left);
        int w = fb_text_width_aa(text, font);
        int x = header_centre_x(l) - w / 2;
        if (x + w > right) x = right - w;
        if (x < left) x = left;
        fb_draw_text_aa(x, pages >= 2 ? PAGE_TITLE_Y + (23 - font->height) / 2 : (34 - font->height) / 2, text, RGB_WHITE, font);
        titled = pages >= 2;
    }
    if (pages < 2) return;
    int x = page_dots_x(l, pages);
    if (x < 0) return;
    int pitch = (pages > 4) ? 9 : PAGE_DOT_PITCH;
    s_heading = (ui_heading_t){right, x, page_dots_y(titled) + 2, pitch, pages, x + cur * pitch};
    draw_marker(s_heading);
}

/* Vertical position at the edge, distinct from the horizontal navigation dots. */
void render_page_indicator(int page, int pages) {
    if (pages <= 1) return;
    int h = FB_HEIGHT - UI_CONTENT_Y - 12;
    int mark = h / pages;
    if (mark > 42) mark = 42;
    if (mark < 12) mark = 12;
    int offset = (page - 1) * HOME_PAGE_PITCH - home_scroll_offset();
    int max = HOME_PAGE_PITCH * (pages - 1);
    if (offset < 0) offset = 0;
    if (offset > max) offset = max;
    int top = UI_CONTENT_Y + 3 + offset * (h - mark) / max;
    fb_fill_rect(FB_WIDTH - 3, top, 2, mark, home_scroll_active() ? RGB_TEAL : fb_mix(RGB_BG, RGB_TEXT_MUTED, 23));
}

/* One-time page over the content after the dock was removed: navigation moved to the physical keys */
void render_key_hint(void) {
    ui_clear_panel();
    ui_label(12, 42, 216, 40, tr(STR_KEY_HINT_TITLE), &g_font_title, RGB_TEAL, false);
    const remote_str_id_t hints[] = {STR_KEY_HINT_ACTIVITIES,
        g_home_key_activities ? STR_KEY_HINT_HOME_ACTIVITIES : STR_KEY_HINT_DEVICES,
        STR_KEY_HINT_OFF, STR_KEY_HINT_MENU};
    for (int i = 0; i < 4; i++) {
        int y = 82 + i * 45;
        const char *msg = tr(hints[i]);
        const font_aa_t *font = fb_text_width_aa(msg, &g_font_main) > 216 ? g_theme.font_main_base : &g_font_main;
        ui_label(12, y, 216, 44, msg, font, RGB_WHITE, false);
        fb_fill_rect(12, y + 44, 216, 1, RGB_DIVIDER);
    }
    ui_label(12, 265, 216, 48, tr(STR_KEY_HINT_DISMISS), &g_font_main, RGB_TEAL, true);
}

/* Most edges one row of a polygon passed to fill_polygon() may cross; further crossings are dropped */
#define POLY_MAX_INTERSECTIONS 8

/* Fills the polygon pts (x, y pairs, n points) with the even-odd rule, sampling each row at its centre */
static void fill_polygon(int ox, int oy, const int *pts, int n, uint16_t color) {
    int y0 = pts[1], y1 = pts[1];
    for (int i = 1; i < n; i++) {
        if (pts[2 * i + 1] < y0) y0 = pts[2 * i + 1];
        if (pts[2 * i + 1] > y1) y1 = pts[2 * i + 1];
    }
    for (int y = y0; y < y1; y++) {
        int xs[POLY_MAX_INTERSECTIONS], nx = 0;
        for (int i = 0, j = n - 1; i < n && nx < POLY_MAX_INTERSECTIONS; j = i++) {
            int xa = pts[2 * j], ya = pts[2 * j + 1], xb = pts[2 * i], yb = pts[2 * i + 1];
            if ((ya <= y) == (yb <= y)) continue;
            xs[nx++] = xa + (2 * (y - ya) + 1) * (xb - xa) / (2 * (yb - ya));
        }
        for (int a = 1; a < nx; a++)
            for (int b = a; b > 0 && xs[b - 1] > xs[b]; b--) { int t = xs[b]; xs[b] = xs[b - 1]; xs[b - 1] = t; }
        for (int k = 0; k + 1 < nx; k += 2) fb_fill_rect(ox + xs[k], oy + y, xs[k + 1] - xs[k], 1, color);
    }
}

/* Full-screen page for a few seconds after the remote is docked or plugged in: a large battery
   with a bolt, its level and "Charging" */
void render_charging_page(void) {
    if (g_has_wallpaper) fb_wash(0, FB_HEIGHT, RGB_CARD, RGB_BG);
    int pct = g_battery_info.percent > 100 ? 100 : g_battery_info.percent;
    const int x = 66, y = 93, w = 104, h = 52;
    uint16_t accent = pct < 15 ? RGB_YELLOW : RGB_TEAL;
    fb_light(FB_WIDTH/2, y + h/2, 152, 113, accent, 6);
    fb_round(x, y, w, h, 6, RGB_WHITE, RGB_WHITE);
    fb_round(x + 2, y + 2, w - 4, h - 4, 4, RGB_BG, RGB_BG);
    fb_round(x + w + 2, y + 17, 4, 18, 2, RGB_WHITE, RGB_WHITE);
    int level = (w - 12) * pct / 100;
    if (level > 0)
        fb_round(x + 6, y + 6, level, h - 12, 2, accent, fb_mix(accent, RGB_HEADER, 7));

    static const int bolt[] = { 13, 0, 24, 0, 17, 14, 25, 14, 8, 36, 13, 19, 5, 19 };
    fill_polygon(x + 37, y + 8, bolt, 7, pct >= 64 ? RGB_BG : RGB_WHITE);

    char value[8];
    snprintf(value, sizeof(value), "%d%%", pct);
    ui_label(12, 165, 216, 32, value, ui_display_font(), RGB_WHITE, true);
    ui_label(12, 198, 216, 32, tr(STR_CHARGING), &g_font_main, accent, true);
}

bool ui_charging_page_active(void) {
    uint32_t until = g_charging_page_until_ms;
    return until != 0 && (int32_t)(until - (uint32_t)get_monotonic_ms()) > 0;
}

/* Closes the charging page if it is showing; returns true when the input was used for that */
bool ui_charging_page_dismiss(void) {
    if (!ui_charging_page_active()) return false;
    g_charging_page_until_ms = 0;
    render_screen();
    return true;
}

/* Full-screen operations keep the same top edge as navigation. */
void ui_status_title(const char *title) {
    if (g_has_wallpaper) fb_wash(0, 34, g_theme.pal.status_bg, RGB_HEADER);
    const font_aa_t *face = g_theme.font_title_large ? g_theme.font_title_large : g_theme.font_title_base;
    ui_label(10, 0, 220, 34, title, face, RGB_WHITE, true);
    if (g_has_wallpaper) fb_fill_rect(0, 34, FB_WIDTH, 1, fb_mix(RGB_HEADER, RGB_TEAL, 13));
}

/* A negative percentage marks an unknown length. */
void ui_progress(int y, int percent, uint16_t color) {
    const int w = FB_WIDTH - 36;
    fb_fill_rect(18, y, w, 4, RGB_DIVIDER);
    if (percent < 0) {
        int phase = (get_monotonic_ms() / 8) % (2 * (w - 42));
        int pos = w - 42 - abs(phase - (w - 42));
        fb_fill_rect(18 + pos, y, 42, 4, color);
    } else {
        int done = (percent > 100 ? 100 : percent) * w / 100;
        fb_fill_rect(18, y, done, 4, color);
        if (done > 3 && done < w) fb_fill_rect(18 + done - 3, y, 3, 4, fb_mix(color, RGB_WHITE, 17));
    }
}

void render_sync_overlay(void) {
    ui_status_title(tr(STR_SYNC_CONFIG_TITLE));
    int total = g_sync_total;
    int done = total > 0 && g_sync_chunk_count > total ? total : g_sync_chunk_count;
    char value[48];
    ui_label(10, 57, 220, 52, tr(STR_UPDATING_FROM_HUB), &g_font_title, RGB_WHITE, true);
    ui_label(10, 109, 220, 48, tr(STR_SYNCING_ACTS_MAPS), &g_font_main, RGB_TEXT_MUTED, true);
    int pct = total > 0 ? (int)((int64_t)done * 100 / total) : -1;
    ui_progress(171, pct, RGB_TEAL);
    if (total > 0) snprintf(value, sizeof(value), "%d%%    %d / %d", pct, done, total);
    else snprintf(value, sizeof(value), "%d", done);
    ui_label(12, 186, 216, 28, value, &g_font_main, RGB_TEAL, true);
    snprintf(value, sizeof(value), tr(STR_SYNC_CONTENTS), g_rf_activity_count, g_rf_device_count, g_rf_button_count);
    ui_label(10, 220, 220, 46, value, g_theme.font_main_base, RGB_TEXT_MUTED, true);
    ui_label(10, 275, 220, 42, tr(STR_SCREEN_LOCKED_SYNC), g_theme.font_main_base, RGB_TEXT_MUTED, true);
}

/* Draw a primary page without activating it. No selection changes, RF
 * actions, history updates or battery reads are allowed on this path. */
void render_adjacent_page(ui_view_t page) {
    fb_clip_reset();
    fb_background();
    draw_header(page, false);
    switch (page) {
        case VIEW_ACTIVITIES:     render_activities_screen(); break;
        case VIEW_DEVICES:        render_devices_screen(); break;
        case VIEW_GESTURES:       render_gestures_screen(); break;
        case VIEW_NUMPAD:         render_numpad_screen(); break;
        case VIEW_FAVORITES:      render_favorites_screen(); break;
        case VIEW_DEVICE_BROWSER: render_device_list(true); break;
        case VIEW_SETTINGS:       render_settings_categories(); break;
        default: break;
    }
}

/* Draws the current state into g_backbuffer. Shared by the remote and the host renderer. */
void render_frame(void) {
    s_press_drawn = false;
    s_heading = (ui_heading_t){0};
    fb_clip_reset();
    fb_background();

    if (g_is_ota_updating) {
        render_ota_overlay();
    } else if (g_is_syncing_config) {
        render_sync_overlay();
    } else if (g_is_switching_activity) {
        render_switching_view();
    } else if (ui_charging_page_active()) {
        render_charging_page(); /* full screen: nothing under it is drawn */
    } else {
        render_header();

        switch (g_current_view) {
            case VIEW_ACTIVITIES:
                render_activities_screen();
                break;
            case VIEW_DEVICES:    render_devices_screen();    break;
            case VIEW_SETTINGS:   render_settings_screen();   break;
            case VIEW_PAIRING:    render_pairing_screen();    break;
            case VIEW_NOT_PAIRED: render_not_paired_screen(); break;
            case VIEW_DEVICE_BROWSER: render_device_browser_view(); break;
            case VIEW_NUMPAD:     render_numpad_screen();     break;
            case VIEW_FAVORITES:  render_favorites_screen();  break;
            case VIEW_GESTURES:   render_gestures_screen();   break;
            default: break;
        }

        if (ui_help_active()) render_help();
        if (ui_sleep_active()) render_sleep();
        if (g_menu_open) render_menu();
        else if (g_key_hint_pending && is_remote_paired()) render_key_hint();
        else if (g_link_panel_open) render_link_panel();
    }

    if (g_notice_until_ms > get_monotonic_ms() && g_notice_msg[0]) {
        bool is_confirm = (g_confirm_pending_rf_code != 0 || g_confirm_pending_btn_idx >= 0 || g_confirm_pending_idx >= 0);
        char fitted_notice[256];
        const char *notice = fb_fit_text_aa(fitted_notice,sizeof(fitted_notice),g_notice_msg,&g_font_main,FB_WIDTH-26);
        int nw = fb_text_width_aa(notice, &g_font_main);
        int box_w = nw + 18;
        if (box_w > FB_WIDTH - 8) box_w = FB_WIDTH - 8;
        int fh = g_font_main.height > 0 ? g_font_main.height : 14;
        int box_h = fh + 14;
        if (box_h < 28) box_h = 28;
        int box_x = (FB_WIDTH - box_w) / 2;
        int box_y = FB_HEIGHT - box_h - 40;
        uint16_t bg = is_confirm ? g_theme.pal.warning_bg : RGB_CARD;
        uint16_t border = is_confirm ? RGB_YELLOW : RGB_TEAL;
        fb_fill_rect(box_x, box_y, box_w, box_h, bg);
        fb_fill_rect(box_x, box_y, 2, box_h, border);
        fb_draw_text_aa(box_x + (box_w - nw) / 2, box_y + (box_h - fh) / 2, notice, RGB_WHITE, &g_font_main);
    }
}

/* What the frame shows, for the frame timing log */
static const char *screen_name(void) {
    static const char *views[VIEW_COUNT] = { "activities", "activity", "settings", "pairing", "not-paired", "devices", "numpad", "favorites", "gestures" };
    static char name[32];
    if (g_is_ota_updating) return "ota";
    if (g_is_syncing_config) return "sync";
    if (g_is_switching_activity) return "switching";
    if (ui_charging_page_active()) return "charging";
    if (g_menu_open) return "menu";
    if (ui_help_active()) return "help";
    if (ui_sleep_active()) return "sleep";
    if (g_current_view == VIEW_SETTINGS) {
        snprintf(name, sizeof(name), "settings/%d", (int)g_settings_subview);
        return name;
    }
    return (g_current_view >= 0 && g_current_view < VIEW_COUNT) ? views[g_current_view] : "?";
}

void render_screen(void) {
    if (!g_fb_mem || !g_screen_on) return;
    theme_schedule_tick(time(NULL));
    pthread_mutex_lock(&g_render_mutex);

    if (!g_screen_on) {
        pthread_mutex_unlock(&g_render_mutex);
        return;
    }

    /* Cleared before drawing: the RF and power threads set the flag when they change what the
       screen shows, and a request made while this frame is drawn needs a frame of its own */
    g_screen_dirty = false;

    int decodes, scales;
    fb_png_work_take(&decodes, &scales);
    transition_t transition = transition_prepare(screen_place());
    uint64_t t0 = get_monotonic_us();
    if (transition != TRANSITION_FOLLOW) render_frame();
    uint64_t t1 = get_monotonic_us();
    bool flipped = false;
    if (transition != TRANSITION_NONE) flipped = transition_play(transition);
    else flipped = fb_present(g_backbuffer, ui_scroll_active());
    uint64_t t2 = get_monotonic_us();
    if (frame_timing_enabled()) {
        frame_timing_t t = { screen_name(), g_theme.name, home_layout_name(),
                             (uint32_t)(t1 - t0), (uint32_t)(t2 - t1), flipped, 0, 0 };
        fb_png_work_take(&t.decodes, &t.scales);
        frame_timing_record(&t);
    }

    pthread_mutex_unlock(&g_render_mutex);
}
