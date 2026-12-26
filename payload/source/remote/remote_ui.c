#include "remote_ui.h"
#include "remote_plugin_app.h"
#include "remote_config.h"
#include "remote_fb.h"
#include "remote_status_glyphs.h"
#include "remote_power.h"
#include "remote_rf.h"
#include "remote_input.h"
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
 * The input loop arms it on SYN, after both coordinates and wake suppression.
 * It shows only once the finger has stayed put for UI_PRESS_DELAY_MS, as phones do: a swipe
 * or a scroll moves on before that, so the row it starts on never looks pressed. A tap that
 * lifts sooner shows it at the lift (ui_press_show_for_tap), and the release ink fades it. */
static bool s_press;
static bool s_press_shown;
static uint64_t s_press_since_ms;
static bool s_press_drawn;
static ui_view_t s_press_view;
static bool s_local_keys;

bool ui_key_focus(void) {
    return nav_keys_active() || !g_touch_enabled;
}

/* Settings and the menu also accept the rocker with physical nav off.
 * A focus indicator belongs there as soon as the user presses a key. */
void ui_local_key_used(void) { s_local_keys = true; }
bool ui_local_focus(void) { return s_local_keys || ui_key_focus(); }

void ui_press_begin(void) {
    s_local_keys = false;
    s_press = true;
    s_press_shown = false;
    s_press_since_ms = get_monotonic_ms();
    s_press_view = g_current_view;
}

void ui_press_cancel(void) {
    if (s_press && s_press_shown) g_screen_dirty = true;
    s_press = false;
    s_press_shown = false;
}

int ui_press_wait_ms(uint64_t now_ms) {
    if (!s_press || s_press_shown) return -1;
    uint64_t due = s_press_since_ms + UI_PRESS_DELAY_MS;
    return now_ms >= due ? 0 : (int)(due - now_ms);
}

void ui_press_tick(uint64_t now_ms) {
    if (ui_press_wait_ms(now_ms) != 0) return;
    s_press_shown = true;
    g_screen_dirty = true;
}

bool ui_press_show_for_tap(void) {
    if (!s_press || s_press_shown) return false;
    s_press_shown = true;
    g_screen_dirty = true;
    return true;
}

bool ui_press_was_drawn(void) { return s_press_drawn; }

bool ui_panel_pressed(int x, int y, int w, int h) {
    bool hit = s_press && s_press_shown && g_touch_is_down && g_screen_on && s_press_view == g_current_view &&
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
    if (!g_has_wallpaper && !g_theme.glass_controls) fb_light(cx, y, 106, 62, RGB_TEAL, 4);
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
    if (down && g_theme.glass_controls) ui_highlight(0, UI_CONTENT_Y, width, h, RGB_TEAL, true);
    else if (down) fb_light(rtl ? width : 0, UI_CONTENT_Y + h/2, width, h/2, RGB_TEAL, 10);
    fb_chevron(rtl ? width - 18 : 18, UI_CONTENT_Y + h/2, !rtl, down ? RGB_WHITE : RGB_TEAL);
    ui_label(rtl ? 12 : 34, UI_CONTENT_Y, width - 46, h, title,
             &g_font_title, down ? RGB_WHITE : RGB_TEAL, false);
}

/* Keep the page visible behind a transient menu without competing text. */
void ui_scrim(void) {
    for (int i = 35 * FB_WIDTH; i < FB_WIDTH * FB_HEIGHT; i++)
        g_backbuffer[i] = fb_mix(g_backbuffer[i], RGB_BG, 23);
}

/* A fine reflection on the selected row. The colour belongs to the
 * control, so the field behind idle rows stays flat during a scroll. */
void ui_highlight(int x, int y, int w, int h, uint16_t tint, bool pressed) {
    uint16_t face = tint == RGB_YELLOW ? g_theme.pal.warning_bg :
                    tint == RGB_TEAL ? RGB_CARD_SEL : fb_mix(RGB_CARD, tint, 5);
    if (pressed) face = fb_mix(face, tint, 6);
    fb_fill_rect(x, y, w, h, face);
    fb_fill_rect(x, y + 1, w, h * 2/5, fb_mix(face, RGB_CARD, 10));
    fb_fill_rect(x, y, w, 1, pressed ? fb_mix(face, tint, 11) : RGB_CARD);
    fb_fill_rect(x, y + h - 1, w, 1, pressed ? RGB_CARD : fb_mix(face, tint, 8));
}

void ui_confirm_key(int x, int y, int w, int h) {
    if (g_theme.glass_controls) ui_highlight(x, y, w, h, RGB_YELLOW, false);
    else fb_fill_rect(x, y, w, h, g_theme.pal.warning_bg);
    fb_fill_rect(x, y, 3, h, RGB_YELLOW);
}

/* Straight reflections on the key surfaces. Two solid fills avoid colour
 * banding on RGB565. Reverse the highlight on contact. */
static void glass_key(int x, int y, int w, int h, bool focused, bool pressed) {
    uint16_t rim = pressed || focused ? RGB_TEAL : g_theme.pal.outline;
    uint16_t face = pressed ? fb_mix(RGB_CARD_SEL, RGB_BLUE, 8) :
                    focused ? RGB_CARD_SEL : RGB_CARD;
    uint16_t lower = pressed ? fb_mix(face, RGB_CARD, 7) :
                     focused ? fb_mix(face, RGB_BLUE, 2) : fb_mix(face, RGB_BG, 18);
    int split = h * 2/5;
    fb_round(x, y, w, h, 3, pressed || focused ? rim : RGB_CARD, rim);
    fb_round(x+1, y+1, w-2, h-2, 2, face, face);
    fb_fill_rect(x+1, y+split, w-2, h-split-2, lower);
    fb_fill_rect(x+3, y+h-2, w-6, 1, pressed ? RGB_CARD : lower);
    if (focused) fb_fill_rect(x+1, y+2, 2, h-4, RGB_TEAL);
}

void ui_key(int x, int y, int w, int h, bool focused, bool pressed) {
    if (g_theme.glass_controls) {
        glass_key(x, y, w, h, focused, pressed);
        return;
    }
    uint16_t surface = pressed ? fb_mix(RGB_CARD_SEL, RGB_TEAL, 13)
                     : focused ? fb_mix(RGB_CARD_SEL, RGB_TEAL, 4)
                     : fb_mix(RGB_CARD, RGB_WHITE, 2);
    fb_round(x, y, w, h, 3, surface, surface);
    if (focused) fb_fill_rect(x, y + 2, 2, h - 4, RGB_TEAL);
}

/* Themes with flush keys share one surface. Mark the gutters in the tap grid
 * with inset rules, reserving a brighter fill for a real press or focus. */
void ui_cell(int x, int y, int w, int h, bool focused, bool pressed) {
    if (g_theme.glass_controls) {
        glass_key(x, y, w, h, focused, pressed);
        return;
    }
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
        if (g_theme.glass_controls) {
            ui_highlight(x, y, w, h, RGB_TEAL, pressed);
        } else if (w >= FB_WIDTH - 20) {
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

/* The largest type the whole text fits a label w x h px in, on one line (a) or two (a and b);
 * lines 0: it fits in none, and the smallest type.
 * Preserve words and the chosen size whenever both lines fit. The
 * intermediate face prevents an XL label losing half its height for the
 * sake of a few pixels. Never scale a bitmap glyph during a frame. */
static const font_aa_t *label_fit(const char *text, const font_aa_t *font, int w, int h, char *a, char *b,
                                  size_t size, int *lines) {
    const font_aa_t *faces[] = { font, &g_font_title, g_theme.font_title_large, &g_font_main,
                                 g_theme.font_main_large, g_theme.font_main_base };
    const font_aa_t *small = font;
    *lines = 0;
    a[0] = 0;
    for (size_t i = 0; i < sizeof(faces)/sizeof(faces[0]); i++) {
        const font_aa_t *f = faces[i];
        if (!f || (i && f->height >= small->height)) continue;
        small = f;
        if (f->height > h) continue;
        if (fb_text_width_aa(text, f) <= w) {
            fb_fit_text_aa(a, size, text, f, w);
            *lines = 1;
        } else if (2 * f->height <= h && strpbrk(text, " /-")) {
            *lines = fb_split_text(a, b, size, text, f, w, false);
        }
        if (*lines) return f;
    }
    return small;
}

void ui_label(int x, int y, int w, int h, const char *text, const font_aa_t *font,
              uint16_t color, bool center) {
    if (!font || !text || !text[0] || w <= 0 || h <= 0) return;
    char a[128], b[128];
    int lines;
    font = label_fit(text, font, w, h, a, b, sizeof(a), &lines);
    if (!lines) {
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

/* Three independent groups. The gear and RF link stay on the left.
 * The right group has an optional second line for USB, timer and updates.
 * The title and its page track always share the physical centreline. */
enum { HDR_Y = 9, STATUS_W = 15, STATUS_H = 13,
       BATT_W = 21, BATT_H = 11 };
_Static_assert(sizeof(status_battery) == BATT_W * BATT_H + 1, "battery mask has the wrong size");
_Static_assert(sizeof(status_lost) == STATUS_W * STATUS_H + 1 &&
               sizeof(status_silent) == sizeof(status_lost) && sizeof(status_timer) == sizeof(status_lost) &&
               sizeof(status_usb) == sizeof(status_lost) && sizeof(status_update) == sizeof(status_lost),
               "status masks must match the native icon slot");

void format_clock(const struct tm *tm, char *out, size_t out_sz) {
    if (g_clock_format == CLOCK_FORMAT_12H) {
        int h = tm->tm_hour % 12;
        snprintf(out, out_sz, "%d:%02d", h ? h : 12, tm->tm_min);
    } else {
        snprintf(out, out_sz, "%02d:%02d", tm->tm_hour, tm->tm_min);
    }
}

void format_hour(int hour, char *out, size_t out_sz) {
    if (g_clock_format == CLOCK_FORMAT_12H)
        snprintf(out, out_sz, "%d %s", hour % 12 ? hour % 12 : 12, hour < 12 ? "AM" : "PM");
    else
        snprintf(out, out_sz, "%02d:00", hour);
}

static const char *link_badge(const link_quality_t *q) {
    return q->state == LINK_NO_HUB ? tr(STR_NO_HUB) : q->state == LINK_HUB_SILENT ? tr(STR_HUB_SILENT) : NULL;
}

void header_layout(header_layout_t *l) {
    const font_aa_t *hdr_font = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
    link_quality(get_monotonic_ms(), &l->link);
    const char *badge = link_badge(&l->link);
    l->badge_w = badge ? fb_text_width_aa(badge, hdr_font) : 0;
    l->badge_x = badge ? HDR_GEAR_W : -1;
    /* A long translation can use the gap after the 22px gear. */
    if (l->badge_w > 56) l->badge_x -= 4;
    l->link_w = STATUS_W;
    l->link_x = badge ? l->badge_x + (l->badge_w - STATUS_W)/2 : HDR_GEAR_W + 4;
    l->nav_x = -1;
    l->nav_w = 0;

    int right = FB_WIDTH - 5;
    l->battery_x = right - fb_text_width_aa("00:00", hdr_font) - 5 - BATT_W;
    bool usb = !strcmp(g_battery_info.powersource, "usb");
    bool sleep = ui_sleep_timer_running();
    bool update = g_update_config_available ||
                  (g_update_ota_available && harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0);
    int n = usb + sleep + update;
    int pitch = STATUS_W + 7;
    int x = (l->battery_x + right - (n * pitch - 7)) / 2;
    l->clock_y = n ? 2 : HDR_Y;
    l->usb_x = usb ? x : -1;
    if (usb) x += pitch;
    l->sleep_x = sleep ? x : -1;
    if (sleep) x += pitch;
    l->update_x = update ? x : -1;
    l->update_w = STATUS_W;
}

/* Small, palette-tinted coverage masks. Only called on the unclipped
 * header. The normal connected state draws just the battery outline. */
static void status_mask(int x, int y, int w, int h, const char *mask, uint16_t ink) {
    if (x < 0 || x > FB_WIDTH - w || y < 0 || y > FB_HEIGHT - h) return;
    for (int j = 0; j < h; j++) {
        uint16_t *row = g_backbuffer + (y + j) * FB_WIDTH + x;
        for (int i = 0; i < w; i++) {
            char c = *mask++;
            if (c == ' ') continue;
            row[i] = c == '#' ? ink : fb_mix(row[i], ink, c == '*' ? 24 : c == '+' ? 16 : 8);
        }
    }
}

static void status_symbol(int x, int y, const char *mask, uint16_t ink) {
    status_mask(x, y, STATUS_W, STATUS_H, mask, ink);
}

/* A 5x9 typeface drawn on the pixel grid. Only the leading 1 of 100%
 * needs a two-column form to fit the same slot as the battery icon. */
void stock_label(int x,int y,int w,int h,const char *label,uint16_t color) {
    const font_aa_t *f=&g_font_title;
    char first[128],second[128];
    if(fb_text_width_aa(label,f)<=w) {
        fb_draw_text_aa(x,y+(h-f->height)/2,label,color,f);return;
    }
    snprintf(first,sizeof(first),"%s",label);
    char *split=NULL;
    for(char *p=first;*p;p++)if(*p==' ') {
        *p=0;bool fits=fb_text_width_aa(first,f)<=w;*p=' ';
        if(fits)split=p;else break;
    }
    if (!split || 2 * f->height + 2 >= h) {
        fb_draw_text_aa(x,y+(h-f->height)/2,fb_fit_text_aa(first,sizeof(first),label,f,w),color,f);return;
    }
    *split=0;
    fb_fit_text_aa(second,sizeof(second),label+(split-first)+1,f,w);
    int top=y+(h-2*f->height-2)/2;
    fb_draw_text_aa(x,top,first,color,f);fb_draw_text_aa(x,top+f->height+2,second,color,f);
}

static void render_footer_title(const header_layout_t *l) {
    const font_aa_t *font = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
    char title[64], fit[64];
    snprintf(title,sizeof(title),"%s",tr(STR_ACTIVITIES));
    if (g_current_view == VIEW_DEVICES) {
        for (int i=0; i<g_activity_count; i++)
            if (!strcmp(g_activities[i].id, g_active_activity_id)) snprintf(title,sizeof(title),"%s",g_activities[i].name);
    } else if (g_current_view == VIEW_NUMPAD) snprintf(title,sizeof(title),"123");
    else if (g_current_view == VIEW_DEVICE_BROWSER) snprintf(title,sizeof(title),"%s",tr(STR_DEVICES));
    else if (g_current_view == VIEW_GESTURES) snprintf(title,sizeof(title),"%s",tr(STR_ORIGINAL_GESTURE_PAGE));
    else if (g_current_view == VIEW_FAVORITES) snprintf(title,sizeof(title),"%s",tr(STR_FAVORITES));
    else if (g_current_view == VIEW_SETTINGS) snprintf(title,sizeof(title),"%s",tr(STR_SETTINGS));
    /* up to the signal bars, which come before the send light and the icons on the right: a
       title that ran on to the update or timer icon was drawn over the bars */
    int right = l->link_x;
    if (right > 10 + fb_text_width_aa("...", font))
        fb_draw_text_aa(5, HDR_Y, fb_fit_text_aa(fit, sizeof(fit), title, font, right - 10), RGB_WHITE, font);
    int current = -1;
    int count = ui_top_nav_pages(NULL, 0, &current);
    if (count > 1 && current >= 0)
        for (int i = 0; i < count; ++i)
            fb_fill_rect((FB_WIDTH - 4) / 2 + (2*i - count + 1)*6, 29, 4, 4,
                         i == current ? RGB_WHITE : RGB_DIVIDER);
}

void stock_go_home(void) {
    ui_menu_close();
    g_current_view=VIEW_ACTIVITIES;
    home_scroll_cancel(); list_scroll_cancel(); list_scroll_to(0);
    home_select_running();
}

bool ui_footer_visible(void) {
    return g_theme.footer_navigation &&
        (g_current_view == VIEW_ACTIVITIES || g_current_view == VIEW_DEVICES ||
         g_current_view == VIEW_NUMPAD || g_current_view == VIEW_DEVICE_BROWSER);
}

void render_stock_footer(void) {
    if (!ui_footer_visible()) return;
    if (g_theme.footer_opacity >= 100) {
        fb_fill_rect(0, STOCK_FOOTER_Y, FB_WIDTH, FB_HEIGHT - STOCK_FOOTER_Y, g_theme.pal.header);
    } else {
        /* The header colour over the wallpaper alone, never over content scrolled beneath */
        const uint16_t c = g_theme.pal.header;
        const int a = g_theme.footer_opacity * 256 / 100;
        for (int i = STOCK_FOOTER_Y * FB_WIDTH; i < FB_WIDTH * FB_HEIGHT; i++) {
            const uint16_t b = g_has_wallpaper ? g_bg_wallpaper[i] : g_theme.pal.bg;
            const int r = (((c >> 11) & 31) * a + ((b >> 11) & 31) * (256 - a)) >> 8;
            const int g = (((c >> 5) & 63) * a + ((b >> 5) & 63) * (256 - a)) >> 8;
            const int bl = ((c & 31) * a + (b & 31) * (256 - a)) >> 8;
            g_backbuffer[i] = (uint16_t)((r << 11) | (g << 5) | bl);
        }
    }
    if(!blit_png_file(14,294,24,24,"/opt/luadraws/appscommon/asset/footer/flip_device.png"))
        fb_draw_rect(19,297,12,18,RGB_WHITE);
    if (g_theme.footer_help) {
        if (remote_activity_running() && !blit_png_file(108,294,24,24,"/opt/luadraws/appscommon/asset/footer/help.png"))
            fb_draw_text_aa(114,294,"?",RGB_WHITE,&g_font_title);
    } else if (!blit_png_file(110,300,20,12,"/opt/luadraws/appscommon/asset/footer/pullup_arrow.png"))
        fb_draw_text_aa(113,296,"^",RGB_WHITE,&g_font_title);
    if (!blit_png_file(204,294,24,24,"/opt/luadraws/appscommon/asset/footer/menu.png"))
        for(int i=0;i<3;i++)fb_fill_rect(207,298+i*6,20,2,RGB_WHITE);
}

bool stock_footer_tap(int x,int y) {
    if (!ui_footer_visible() || y < ui_content_bottom() || y >= FB_HEIGHT ||
        x < 0 || x >= FB_WIDTH) return false;
    if (footer_gesture_area(x, y)) {
        /* Help sends commands. Only a captured down and release may start it. */
        if (g_theme.footer_help) return true;
        if (!gestures_open()) show_notice(tr(STR_NO_GESTURES), 1500);
    } else if (x < FB_WIDTH / 3) {
        if (g_current_view == VIEW_DEVICE_BROWSER) stock_go_home();
        else open_device_browser();
    } else {
        ui_menu_open();
    }
    return true;
}

/* Four-pixel digits plus a one-pixel gap: even 100% fits the 21px icon slot.
 * Keep this independent of theme/list font scaling so link warnings retain their width. */
static void draw_battery_percent(int x, int y, int percent, uint16_t color) {
    static const uint8_t glyphs[][9] = {
        {14,17,17,17,17,17,17,17,14}, {4,12,4,4,4,4,4,4,14},
        {14,17,1,1,2,4,8,16,31},      {30,1,1,1,14,1,1,1,30},
        {2,6,10,10,18,31,2,2,2},      {31,16,16,30,1,1,1,17,14},
        {6,8,16,30,17,17,17,17,14},   {31,1,1,2,2,4,4,8,8},
        {14,17,17,17,14,17,17,17,14}, {14,17,17,17,15,1,1,2,12},
        {24,25,1,2,4,8,16,19,3},      {1,3,1,1,1,1,1,1,1}
    };
    int digits[] = {11, percent / 10 % 10, percent % 10, 10};
    int first = percent == 100 ? 0 : percent < 10 ? 2 : 1;
    int width = first == 0 ? 20 : (4 - first) * 6 - 1;
    x += (BATT_W - width) / 2;
    for (int i = first; i < 4; i++) {
        int w = i == 0 ? 2 : 5;
        const uint8_t *bits = glyphs[digits[i]];
        for (int row = 0; row < 9; row++)
            for (int col = 0; col < w; col++)
                if (bits[row] & (1 << (w-1-col))) fb_fill_rect(x+col, y+row, 1, 1, color);
        x += w + 1;
    }
}

static ui_heading_t s_heading;
static void draw_page_title(const header_layout_t *l, ui_view_t page);

/* The send light, like the LED of Logitech's remotes: a dot right of the signal bars that
 * lights while a command goes to the Hub (remote_link.h). Where a warning replaces the bars
 * there is no dot. */
static struct {
    bool valid;      /* the presented frame has the dot's place, nothing drawn over it */
    bool absent;     /* the frame has no dot: a warning in place of the bars, a full-screen page */
    int x;
    link_tx_t tx;    /* the send state it shows */
    uint16_t green;  /* SEND_GREEN_LIGHT or SEND_GREEN_DARK, for the status bar behind it */
    uint16_t under[SEND_DOT_SIZE * SEND_DOT_SIZE]; /* the status bar behind it */
} s_dot;

int ui_send_dot_x(const header_layout_t *l) {
    return l->link_x + l->link_w + SEND_DOT_GAP;
}

uint16_t ui_send_green(const uint16_t *under, int n) {
    /* Luma of the pixels behind the dot, 0-255 */
    unsigned luma = 0;
    for (int i = 0; i < n; i++) {
        unsigned r = (under[i] >> 11) * 255 / 31, g = ((under[i] >> 5) & 63) * 255 / 63, b = (under[i] & 31) * 255 / 31;
        luma += (299 * r + 587 * g + 114 * b) / 1000;
    }
    return n > 0 && luma / (unsigned)n > 160 ? SEND_GREEN_DARK : SEND_GREEN_LIGHT;
}

static void draw_send_dot(int x, link_tx_t tx) {
    if (tx == LINK_TX_IDLE) return;
    uint16_t ink = tx == LINK_TX_FAILED ? RGB_RED : s_dot.green;
    fb_round(x, SEND_DOT_Y, SEND_DOT_SIZE, SEND_DOT_SIZE, SEND_DOT_SIZE / 2, ink, ink);
}

static void draw_signal_bars(const header_layout_t *l, bool live) {
    uint16_t on = l->link.bars == 1 ? RGB_YELLOW : RGB_TEAL;
    for (int i = 0; i < 4; i++) {
        int h = 3 + 3*i;
        uint16_t ink = i < l->link.bars ? on : RGB_CARD_BORDER;
        fb_round(l->link_x + 4*i, 22 - h, 3, h, 1, ink, ink);
    }
    /* live: the frame about to be presented, not an adjacent page sliding in */
    int x = ui_send_dot_x(l);
    if (!live || x < 0 || x + SEND_DOT_SIZE > FB_WIDTH) return;
    link_tx_t tx = link_tx_state(get_monotonic_ms());
    for (int r = 0; r < SEND_DOT_SIZE; r++)
        memcpy(&s_dot.under[r * SEND_DOT_SIZE], &g_backbuffer[(SEND_DOT_Y + r) * FB_WIDTH + x],
               SEND_DOT_SIZE * sizeof(uint16_t));
    s_dot.valid = true;
    s_dot.absent = false;
    s_dot.x = x;
    s_dot.tx = tx;
    s_dot.green = ui_send_green(s_dot.under, SEND_DOT_SIZE * SEND_DOT_SIZE);
    draw_send_dot(x, tx);
}

void ui_send_indicator_tick(uint64_t now_ms) {
    if (!g_fb_mem || !g_screen_on) return;
    link_tx_t tx = link_tx_state(now_ms);
    if (tx == s_dot.tx) return;
    /* A page sliding in: its frames, then a whole frame, draw the dot as it is then.
       transition_active() takes g_render_mutex itself, and only the UI loop starts a slide. */
    if (transition_active()) return;
    pthread_mutex_lock(&g_render_mutex);
    if (!g_screen_on || tx == s_dot.tx || g_screen_dirty) {
        /* nothing to do, or the next whole frame draws the dot as it is then */
    } else if (s_dot.absent) {
        s_dot.tx = tx;
    } else if (s_dot.valid) {
        for (int r = 0; r < SEND_DOT_SIZE; r++)
            memcpy(&g_backbuffer[(SEND_DOT_Y + r) * FB_WIDTH + s_dot.x], &s_dot.under[r * SEND_DOT_SIZE],
                   SEND_DOT_SIZE * sizeof(uint16_t));
        fb_clip_reset();
        draw_send_dot(s_dot.x, tx);
        fb_present_rect(g_backbuffer, s_dot.x, SEND_DOT_Y, SEND_DOT_SIZE, SEND_DOT_SIZE);
        s_dot.tx = tx;
    } else {
        /* An overlay covers the status bar, or a page slid in: a whole frame */
        s_dot.tx = tx;
        g_screen_dirty = true;
    }
    pthread_mutex_unlock(&g_render_mutex);
}

/* live: the header of the frame about to be presented (reads the battery, draws the send light);
 * false for an adjacent page drawn for a slide */
static void draw_header(ui_view_t page, bool live) {
    bool footer = ui_footer_visible();
    if (footer) {
        fb_fill_rect(0, 0, FB_WIDTH, 34, g_theme.pal.status_bg);
    } else {
        /* A single illuminated strip, with a stable baseline for all indicators. */
        if (g_has_wallpaper) {
            fb_wash(0, 36, g_theme.pal.status_bg, RGB_HEADER);
            fb_light(25, -19, 185, 57, RGB_TEAL, 10);
        }
        uint16_t gear_col = g_menu_open ? RGB_TEAL : RGB_WHITE;
        if (g_menu_open) fb_round(3, 3, HDR_GEAR_W - 6, 28, 3, RGB_CARD_SEL, RGB_CARD_SEL);
        if (!blit_png_file(6, 6, 22, 22, "/opt/luadraws/appscommon/asset/footer/settings.png"))
            fb_draw_cog(17, 17, gear_col);
    }

    if (live) read_remote_battery();
    header_layout_t l;
    header_layout(&l);

    if (l.update_x >= 0) {
        bool ota = g_update_ota_available && harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0;
        status_symbol(l.update_x, HDR_STATUS_Y, status_update, ota ? RGB_YELLOW : RGB_TEAL);
    }
    if (l.sleep_x >= 0) status_symbol(l.sleep_x, HDR_STATUS_Y, status_timer, RGB_TEAL);
    if (l.usb_x >= 0) status_symbol(l.usb_x, HDR_STATUS_Y, status_usb, RGB_TEXT_MUTED);

    const font_aa_t *hdr_font = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
    const char *badge = link_badge(&l.link);
    if (badge) {
        bool lost = l.link.state == LINK_NO_HUB;
        uint16_t ink = lost ? RGB_RED : RGB_YELLOW;
        /* On a dark bar pure red loses contrast at this size. */
        if (lost && (RGB_HEADER & 0x07e0) < 0x0400) ink = fb_mix(ink, RGB_WHITE, 9);
        status_symbol(l.link_x, 3, lost ? status_lost : status_silent, ink);
        fb_draw_text_aa(l.badge_x, HDR_BADGE_Y, badge, ink, hdr_font);
    } else {
        draw_signal_bars(&l, live);
    }

    int bx = l.battery_x, by = l.clock_y + 2;
    int pct = g_battery_info.percent > 100 ? 100 : g_battery_info.percent;
    uint16_t fill = g_battery_info.charging ? RGB_TEAL : pct <= 20 ? RGB_RED : RGB_WHITE;
    if (g_battery_display == BATTERY_DISPLAY_PERCENT) {
        draw_battery_percent(bx, by + 1, pct, fill);
    } else {
        status_mask(bx, by, BATT_W, BATT_H, status_battery, RGB_WHITE);
        int fw = (BATT_W - 6) * pct / 100;
        if (fw < 1) fw = 1;
        fb_round(bx + 2, by + 2, fw, BATT_H - 4, 1, fill, fill);
    }

    time_t now = ui_wall_time();
    struct tm *tm_info = localtime(&now);
    char time_str[16] = "12:00";
    if (tm_info) format_clock(tm_info, time_str, sizeof(time_str));
    fb_draw_text_aa(FB_WIDTH - 5 - fb_text_width_aa(time_str, hdr_font), l.clock_y, time_str, RGB_WHITE, hdr_font);

    if (ui_footer_visible() && !g_theme.glass_rows) render_footer_title(&l);
    else draw_page_title(&l, page);
}

void render_header(void) {
    draw_header(g_current_view, true);
}

/* Pixels the Row Height setting adds to every list row and screen button */
int ui_row_size_extra(void) {
    return g_row_size == ROW_SIZE_XLARGE ? 16 : (g_row_size == ROW_SIZE_LARGE ? 8 : 0);
}

/* Side of a list row's icon that is size px with Row Height Normal: it grows with the row, but not
 * past the room px the name beside it leaves */
int ui_row_icon_size(int size, int row_h, int room) {
    int big = size + ui_row_size_extra();
    if (g_theme.footer_navigation) return size;
    if (big > row_h - 6) big = row_h - 6;
    if (big > room) big = room;
    return big > size ? big : size;
}

/* The same for an icon before a ui_label() that is w px wide beside a size px icon: the larger icon
 * leaves the text its type and its lines, each with the words it has beside the size px icon */
int ui_row_icon_size_beside(int size, int row_h, const char *text, const font_aa_t *font, int w) {
    char first[128], a[128], b[128];
    int big = ui_row_icon_size(size, row_h, FB_WIDTH), lines;
    if (big == size) return size;
    const font_aa_t *type = label_fit(text, font, w, row_h, first, b, sizeof(first), &lines);
    if (!lines) return size;
    while (big > size && (label_fit(text, font, w - (big - size), row_h, a, b, sizeof(a), &lines) != type ||
                          strcmp(a, first))) big--;
    return big;
}

int ui_screen_btn_row_h(void) {
    if(g_theme.footer_navigation) return STOCK_ROW_PITCH - 6;
    int h = g_font_main.height + 25;
    return (h < 40 ? 40 : h) + ui_row_size_extra();
}

int ui_list_row_h(void) {
    if (g_theme.footer_navigation) return STOCK_ROW_PITCH - LIST_ROW_GAP;
    /* At Large and XL leave room for a second line and keep a whole
     * number of device rows on screen. Normal retains seven rows. */
    int h = g_font_main.height * 2 + 3;
    int base = h <= LIST_ROW_H ? LIST_ROW_H : (h <= 41 ? 41 : (h < 49 ? 49 : h));
    return base + ui_row_size_extra();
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
            if (!g_theme.footer_navigation && activity_favorites_enabled()) list[n++] = VIEW_FAVORITES;
        }
        if(!g_theme.footer_navigation) { list[n++] = VIEW_DEVICE_BROWSER; list[n++] = VIEW_SETTINGS; }
    }
    if (out) {
        for (int i = 0; i < n && i < max; i++) out[i] = list[i];
    }
    if (cur_idx) {
        ui_view_t target = g_current_view;
        if (target == VIEW_PAIRING) target = VIEW_SETTINGS;
        else if (target == VIEW_GESTURES) target = VIEW_DEVICES;
        *cur_idx = -1;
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

/* Keep the title and the entire marker track on the centreline of the
 * LCD. A wider group on either side reduces the space by the same amount
 * on both sides. Changing a status icon must never slide a title sideways. */
static int header_margin(const header_layout_t *l, bool lower) {
    /* the send light's place right of the bars; a warning in place of the bars has none */
    int left = l->link_x + l->link_w + (l->badge_x < 0 ? SEND_DOT_RESERVE : 0), right = l->battery_x;
    if (lower && l->badge_x >= 0) left = l->badge_x + l->badge_w;
    if (l->usb_x >= 0 && l->usb_x < right) right = l->usb_x;
    if (l->sleep_x >= 0 && l->sleep_x < right) right = l->sleep_x;
    if (l->update_x >= 0 && l->update_x < right) right = l->update_x;
    if (l->nav_x >= 0 && l->nav_x < right) right = l->nav_x;
    return left > FB_WIDTH - right ? left : FB_WIDTH - right;
}

/* Preserve the 18px stroke even alongside the longest translated warning.
 * Only the space between dots tightens. */
enum { MAX_BAR_PAGES = 8, MAX_TRACK_W = PAGE_MARK_W + (MAX_BAR_PAGES - 1) * 8 };
static int track_pitch(const header_layout_t *l, int pages) {
    if (pages < 2 || pages > MAX_BAR_PAGES) return 0;
    int space = FB_WIDTH - 2 * (header_margin(l, true) + 3) - PAGE_MARK_W;
    int pitch = pages > 4 ? 8 : PAGE_DOT_PITCH;
    if (space < pitch * (pages - 1)) pitch = space / (pages - 1);
    return pitch >= PAGE_DOT_SIZE + 1 ? pitch : 0;
}

static int track_width(int pages, int pitch) { return PAGE_MARK_W + (pages - 1) * pitch; }

int page_dots_x(const header_layout_t *l, int pages) {
    int pitch = track_pitch(l, pages);
    return pitch ? (FB_WIDTH - track_width(pages, pitch)) / 2 : -1;
}

int page_dots_y(bool titled) {
    return titled ? 27 : (34 - PAGE_MARK_H) / 2;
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

/* The ends of the stroke move in opposite easing curves. At a half
 * swipe it spans both stops. Reversing a drag retraces the same pixels.
 * Distances are in 1/32 px for antialiasing on a very short (8-10 px)
 * journey. A gap between stops never needs a second animation clock. */
static void mark_line(int x, int y, int start, int end, uint16_t ink) {
    if ((unsigned)y >= FB_HEIGHT) return;
    int left = x + (start >> 5), right = x + (end >> 5);
    uint16_t *row = g_backbuffer + y * FB_WIDTH;
    if ((unsigned)left < FB_WIDTH) row[left] = fb_mix(row[left], ink, 32 - (start & 31));
    fb_fill_rect(left + 1, y, right - left - 1, 1, ink);
    if ((end & 31) && (unsigned)right < FB_WIDTH) row[right] = fb_mix(row[right], ink, end & 31);
}

void ui_page_marks(int x, int y, int pages, int pitch, int position, bool more_left, bool more_right) {
    int at = position >> 8, u = position & 255;
    int start = at * pitch * 32 + ((pitch * u * u + 1024) >> 11);
    int end = (at * pitch + PAGE_MARK_W) * 32 + ((pitch * u * (512 - u) + 1024) >> 11);
    uint16_t quiet = fb_mix(RGB_TEXT_MUTED, RGB_HEADER, 9);
    for (int i = 0; i < pages; i++) {
        int dx = i * pitch;
        if (i > at) dx += PAGE_MARK_W - PAGE_DOT_SIZE;
        int gap = i <= at ? start - dx * 32 : (dx + PAGE_DOT_SIZE) * 32 - end;
        /* Each stop dissolves into the travelling edge. The dimmed rim
         * clears first, then the 2px core. Stationary stops take one draw. */
        if (gap <= 2 * 32) continue;
        bool small = (i == 0 && more_left) || (i == pages - 1 && more_right);
        if (gap >= 6 * 32 && !small) {
            fb_round(x + dx, y, PAGE_DOT_SIZE, PAGE_DOT_SIZE, 2, quiet, quiet);
            continue;
        }
        if ((unsigned)(x+dx+1) >= FB_WIDTH || (unsigned)(y+1) >= FB_HEIGHT) continue;
        uint16_t bg = g_backbuffer[(y+1)*FB_WIDTH + x+dx+1];
        if (!small && gap > 4 * 32) {
            uint16_t rim = fb_mix(bg, quiet, (gap - 4 * 32) / 2);
            fb_round(x + dx, y, PAGE_DOT_SIZE, PAGE_DOT_SIZE, 2, rim, rim);
        }
        fb_fill_rect(x + dx + 1, y + 1, 2, 2, fb_mix(bg, quiet, (gap - 2 * 32) / 2));
    }
    for (int j = 0; j < PAGE_MARK_H; j++) {
        int inset = j == 0 || j == PAGE_MARK_H - 1 ? 22 : 0;
        mark_line(x, y + j, start + inset, end - inset, RGB_TEAL);
    }
}

/* The current destination supplies the clean strip underneath the marks.
 * Flat themes already cache it. On Classic the header covers a wallpaper,
 * so save just the four rows underneath its marker, never another frame. */
static uint16_t s_track_bg[PAGE_MARK_H][MAX_TRACK_W];

static void track_background(ui_heading_t bar, bool save) {
    if (save && !g_has_wallpaper) return;
    int width = track_width(bar.pages, bar.pitch);
    for (int row = 0; row < PAGE_MARK_H; row++) {
        int off = (bar.y + row) * FB_WIDTH + bar.x;
        uint16_t *pixels = g_backbuffer + off;
        if (save) memcpy(s_track_bg[row], pixels, width * sizeof(*pixels));
        else memcpy(pixels, g_has_wallpaper ? s_track_bg[row] : g_bg_wallpaper + off, width * sizeof(*pixels));
    }
}

/* The clock, battery and link always show their newest values. Only the
 * centred label fades. At mid-drag keep one legible word in view. */
void ui_blend_heading(const uint16_t *from, const uint16_t *to, ui_heading_t a, ui_heading_t b, int progress) {
    s_heading = b;
    if (!a.pages || a.pages != b.pages || a.x != b.x || a.y != b.y || a.pitch != b.pitch || progress >= 256) return;
    int left = FB_WIDTH - b.right;
    if (a.right == b.right && a.bottom == b.bottom && left < b.right) {
        int strength = abs(progress - 128);
        if (strength > 64 || g_has_wallpaper) strength = 64;
        const uint16_t *title = progress < 128 ? from : to;
        for (int y = 0; y < b.bottom; y++) {
            int off = y * FB_WIDTH + left;
            int bytes = (b.right - left) * sizeof(uint16_t);
            if (!memcmp(from + off, to + off, bytes)) continue;
            if (strength == 64) {
                if (title == from) memcpy(g_backbuffer + off, title + off, bytes);
            } else {
                for (int i = off; i < off + b.right - left; i++)
                    g_backbuffer[i] = fb_mix(g_bg_wallpaper[i], title[i], 16 + strength/4);
            }
        }
    }
    if (a.position != b.position) {
        track_background(b, false);
        s_heading.position = (a.position * (256 - progress) + b.position * progress + 128) >> 8;
        ui_page_marks(b.x, b.y, b.pages, b.pitch, s_heading.position, false, false);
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
    int left = header_margin(l, false) + 5, right = FB_WIDTH - left;
    int lower_left = header_margin(l, true) + 3;
    bool titled = false;
    if (title && title[0] && right - left > 24) {
        /* The status bar's font, which does not grow with the list font size, like the clock */
        const font_aa_t *font = g_theme.font_title_base ? g_theme.font_title_base : &g_font_title;
        if (g_theme.font_title_large && g_theme.font_title_large->height <= 23 &&
            fb_text_width_aa(title, g_theme.font_title_large) <= right - left) font = g_theme.font_title_large;
        if (fb_text_width_aa(title, font) > right - left && g_theme.font_main_base)
            font = g_theme.font_main_base;
        /* The warning is wider than the RF icon above it. Long titles can
         * use the upper row at clock size instead of losing their ending. */
        bool raised = (FB_WIDTH - fb_text_width_aa(title, font)) / 2 < lower_left;
        if (raised && g_theme.font_main_base) font = g_theme.font_main_base;
        if (raised && font->height > HDR_BADGE_Y) {
            left = lower_left;
            right = FB_WIDTH - left;
            raised = false;
        }
        char fitted[96];
        const char *text = fb_fit_text_aa(fitted, sizeof(fitted), title, font, right - left);
        int w = fb_text_width_aa(text, font);
        int x = (FB_WIDTH - w) / 2;
        int y = raised ? (HDR_BADGE_Y - font->height) / 2 :
                pages >= 2 ? PAGE_TITLE_Y + (23 - font->height) / 2 : (34 - font->height) / 2;
        fb_draw_text_aa(x, y, text, RGB_WHITE, font);
        s_heading.bottom = raised ? HDR_BADGE_Y : page_dots_y(true);
        s_heading.right = raised || left >= lower_left ? right : FB_WIDTH - lower_left;
        titled = pages >= 2;
    }
    if (pages < 2) return;
    int pitch = track_pitch(l, pages);
    if (!pitch) return;
    int x = (FB_WIDTH - track_width(pages, pitch)) / 2;
    s_heading.x = x;
    s_heading.y = page_dots_y(titled);
    s_heading.pitch = pitch;
    s_heading.pages = pages;
    s_heading.position = cur * 256;
    track_background(s_heading, true);
    ui_page_marks(x, s_heading.y, pages, s_heading.pitch, s_heading.position, false, false);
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
    const bool printed = remote_keys_activities_devices(); /* else a star and a house */
    const remote_str_id_t right = home_opens_activities()
        ? (printed ? STR_KEY_HINT_DEVICES_ACTIVITIES : STR_KEY_HINT_HOME_ACTIVITIES)
        : (printed ? STR_KEY_HINT_DEVICES : STR_KEY_HINT_HOME_DEVICES);
    const remote_str_id_t menu = g_theme.footer_navigation
        ? (printed ? STR_ORIGINAL_MENU_HINT : STR_ORIGINAL_MENU_HINT_STAR)
        : (printed ? STR_KEY_HINT_MENU : STR_KEY_HINT_MENU_STAR);
    const remote_str_id_t hints[] = {printed ? STR_KEY_HINT_ACTIVITIES : STR_KEY_HINT_STAR,
        right, STR_KEY_HINT_OFF, menu};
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
    if (g_theme.glass_controls) fb_fill_rect(0, 0, FB_WIDTH, 35, RGB_BG);
    else fb_light(FB_WIDTH/2, y + h/2, 152, 113, accent, 6);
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

/* Clockwise from noon in 4096 units. Fold the annulus into one octant
 * and approximate atan(t) with t*pi/4 + 0.273*t*(1-t). The error is under
 * half a pixel at this radius, without floating point on the ARM926. */
static int dial_angle(int x, int y) {
    int ax = abs(x), ay = abs(y);
    int t = ax < ay ? (ax << 8) / ay : (ay << 8) / ax;
    int a = 2*t + ((178 * t * (256 - t)) >> 16);
    if (ax > ay) a = 1024 - a;
    if (y > 0) a = 2048 - a;
    return x < 0 ? 4096 - a : a;
}

/* A fine annulus with a passing highlight confined to the received arc.
 * Unknown length and local processing use a moving segment. A quiet link
 * holds the exact received angle. No bitmap, heap allocation or file I/O. */
static void update_dial(int fill, bool waiting, bool done, uint64_t now) {
    const int cx = FB_WIDTH / 2, cy = 118;
    uint16_t ink = done ? RGB_GREEN : waiting ? RGB_YELLOW : RGB_TEAL;
    uint16_t track = fb_mix(RGB_BG, RGB_TEXT_MUTED, 7);
    int sweep = (int)((now % 2200) * 4096 / 2200);
    int head = fill > 0 ? (int)((now % 2400) * (fill + 600) / 2400) : 0;
    for (int y = -63; y <= 63; y++) {
        int yy = y * y;
        for (int x = -63; x <= 63; x++) {
            int d = x*x + yy;
            if (d <= 59*59 || d >= 64*64) continue;
            int a = dial_angle(x, y);
            int trail = (sweep - a) & 4095;
            uint16_t color = track;
            if (fill < 0 && !waiting) {
                if (trail < 1280) color = fb_mix(track, ink, 32 - trail/40);
            } else if (a < fill) {
                int distance = abs(head - a - 300);
                int light = !waiting && !done && distance < 300 ? (300 - distance) / 19 : 0;
                color = fb_mix(ink, RGB_BLUE, light);
                if (fill < 4096 && fill - a < 10)
                    color = fb_mix(track, color, (fill - a)*3);
            }
            int edge = d - 59*59;
            if (64*64 - d < edge) edge = 64*64 - d;
            g_backbuffer[(cy + y)*FB_WIDTH + cx + x] = fb_mix(RGB_BG, color, edge / 4);
        }
    }
    if (done) {
        for (int i = 0; i <= 32; ++i) {
            if (i <= 15) fb_round(cx - 25 + i, cy - 1 + i, 5, 5, 2, ink, ink);
            fb_round(cx - 10 + i, cy + 14 - i, 5, 5, 2, ink, ink);
        }
    }
}

/* Eased motion within the dial. The bar scans a file while it is
 * checked, then a downward stroke settles into the installation tray. */
static void update_symbol(bool checking, uint64_t now) {
    int t = abs((int)(now % 2000) - 1000);
    int ease = t*t/1000 * (3000 - 2*t) / 1000;
    int cx = FB_WIDTH / 2;
    if (checking) {
        fb_round(cx - 18, 95, 36, 46, 4, RGB_TEAL, RGB_TEAL);
        fb_round(cx - 15, 98, 30, 40, 2, RGB_BG, RGB_BG);
        int scan = 101 + ease * 33 / 1000;
        for (int i = 0; i < 4; i++) {
            int row = 105 + 8*i;
            fb_fill_rect(cx - 10, row, i == 3 ? 12 : 20, 2, row < scan ? RGB_TEAL : RGB_DIVIDER);
        }
        fb_round(cx - 25, scan, 50, 3, 1, RGB_BLUE, RGB_BLUE);
    } else {
        int tip = 118 + ease * 9 / 1000;
        fb_round(cx - 2, tip - 30, 4, 31, 2, RGB_TEAL, RGB_TEAL);
        for (int i = 0; i <= 12; i++) {
            fb_round(cx - i - 2, tip - i - 2, 4, 4, 2, RGB_TEAL, RGB_TEAL);
            fb_round(cx + i - 2, tip - i - 2, 4, 4, 2, RGB_TEAL, RGB_TEAL);
        }
        fb_round(cx - 21, 126, 42, 14, 4, RGB_TEAL, RGB_TEAL);
        fb_fill_rect(cx - 17, 126, 34, 10, RGB_BG);
    }
}

static void render_ota_overlay(void) {
    ota_progress_t p = ota_progress();
    uint64_t now = get_monotonic_ms();
    bool transfer = p.stage == OTA_RECEIVING;
    bool waiting = transfer && p.last_packet_ms && ms_since(now, p.last_packet_ms) > 4000;
    bool done = p.stage == OTA_RESTARTING;
    int fill = transfer && p.total ? (int)((uint64_t)p.received * 4096 / p.total) : -1;
    if (done) fill = 4096;
    fb_fill_rect(0, 0, FB_WIDTH, FB_HEIGHT, RGB_BG);
    ui_status_title(tr(STR_OTA_TITLE));
    update_dial(fill, waiting, done, now);
    if (!transfer && !done) {
        update_symbol(p.stage == OTA_CHECKING, now);
    } else if (transfer && p.total) {
        char value[48];
        snprintf(value, sizeof(value), "%u%%", (unsigned)((uint64_t)p.received * 100 / p.total));
        const font_aa_t *digits = g_theme.font_progress ? g_theme.font_progress :
                                  g_theme.font_display ? g_theme.font_display : &g_font_title;
        ui_label(68, 84, 104, 46, value, digits, RGB_WHITE, true);
        snprintf(value, sizeof(value), "%u / %u KB", p.received / 1024, p.total / 1024);
        ui_label(70, 129, 100, 20, value, g_theme.font_main_base, RGB_TEXT_MUTED, true);
    }
    remote_str_id_t caption = done ? STR_OTA_INSTALLED : p.stage == OTA_CHECKING ? STR_OTA_CHECKING :
                              p.stage == OTA_INSTALLING ? STR_OTA_INSTALLING :
                              waiting ? STR_WAIT_FOR_HUB : STR_RECEIVING_OVER_RF;
    ui_label(10, 187, 220, 44, tr(caption), &g_font_title,
             done ? RGB_GREEN : waiting ? RGB_YELLOW : RGB_WHITE, true);
    fb_fill_rect(28, 237, FB_WIDTH - 56, 1, RGB_DIVIDER);
    ui_label(10, 243, 220, 36, tr(STR_DO_NOT_POWER_OFF), &g_font_main, RGB_WHITE, true);
    ui_label(10, 279, 220, 32, tr(done ? STR_NOTICE_RESTARTING : STR_KEEP_CLOSE_TO_HUB),
             g_theme.font_main_base, RGB_TEXT_MUTED, true);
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
    /* Draw the page in the fonts it has when it lands (theme_select_fonts), so its labels do not
       move at the end of a slide. VIEW_DEVICE_BROWSER is a list here, but behind a select's
       options it is their device. */
    theme_select_fonts(page, g_current_view == VIEW_DEVICE_BROWSER && browser_options_cmd() >= 0);
    fb_clip_reset();
    fb_background();
    draw_header(page, false);
    switch (page) {
        case VIEW_ACTIVITIES:     render_activities_screen(); break;
        case VIEW_DEVICES:        render_devices_screen(); break;
        case VIEW_GESTURES:       render_gestures_screen(); break;
        case VIEW_NUMPAD:         render_numpad_screen(); break;
        case VIEW_FAVORITES:      render_favorites_screen(); break;
        case VIEW_DEVICE_BROWSER: render_device_parent(); break;
        case VIEW_SETTINGS:
            if (g_current_view == VIEW_SETTINGS) render_settings_parent();
            else render_settings_categories();
            break;
        default: break;
    }
    theme_select_fonts(g_current_view, g_browse_dev >= 0); /* back to the shown page's fonts */
}

/* The app runtime (remote_plugin_app.c); the host renderer (tools/remote_render) has none and
 * takes these */
__attribute__((weak)) bool remote_plugin_app_foreground(void) { return false; }
__attribute__((weak)) void remote_plugin_app_draw(void) {}
__attribute__((weak)) bool ui_apps_active(void) { return false; }
__attribute__((weak)) void render_apps(void) {}
__attribute__((weak)) int remote_plugin_app_count(void) { return 0; }
__attribute__((weak)) void ui_apps_open(void) {}

/* Draws the current state into g_backbuffer. Shared by the remote and the host renderer. */
void render_frame(void) {
    theme_select_fonts(g_current_view, g_browse_dev >= 0);
    s_press_drawn = false;
    s_heading = (ui_heading_t){0};
    s_dot.valid = false;
    s_dot.absent = true;
    s_dot.tx = link_tx_state(get_monotonic_ms());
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
    } else if (remote_plugin_app_foreground()) {
        remote_plugin_app_draw(); /* an app of a remote plugin owns the whole screen */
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

        render_stock_footer();
        /* Overlays may cover the status bar: the send light then waits for whole frames */
        if (ui_help_active() || ui_sleep_active() || ui_apps_active() || g_menu_open || g_link_panel_open ||
            (g_key_hint_pending && is_remote_paired()))
            s_dot.valid = false;
        if (ui_help_active()) render_help();
        if (ui_sleep_active()) render_sleep();
        if (ui_apps_active()) render_apps();
        if (g_menu_open) render_menu();
        else if (g_key_hint_pending && is_remote_paired()) render_key_hint();
        else if (g_link_panel_open) render_link_panel();
    }

    if (!g_is_ota_updating && g_notice_until_ms > get_monotonic_ms() && g_notice_msg[0]) {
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

    uint16_t held_code = 0;
    uint64_t held_ms = 0;
    unsigned held_ticks = 0;
    if (remote_held_key_info(&held_code, &held_ms, &held_ticks) && held_ms >= 200) {
        const char *raw = rf_short_button_name(held_code);
        char label[32] = {0};
        size_t o = 0;
        for (size_t i = 0; raw && raw[i] && o + 2 < sizeof(label); i++) {
            if (i > 0 && raw[i] >= 'A' && raw[i] <= 'Z' && raw[i - 1] >= 'a' && raw[i - 1] <= 'z')
                label[o++] = ' ';
            label[o++] = raw[i];
        }
        label[o] = '\0';
        if (label[0]) {
            int lw = fb_text_width_aa(label, &g_font_main);
            int dots_w = 28;
            int box_w = lw + dots_w + 20;
            if (box_w > FB_WIDTH - 16) box_w = FB_WIDTH - 16;
            int fh = g_font_main.height > 0 ? g_font_main.height : 14;
            int box_h = fh + 12;
            if (box_h < 26) box_h = 26;
            int box_x = (FB_WIDTH - box_w) / 2;
            int box_y = FB_HEIGHT - box_h - (g_theme.footer_navigation ? 40 : 12);
            fb_fill_rect(box_x, box_y, box_w, box_h, RGB_CARD);
            fb_draw_rect(box_x, box_y, box_w, box_h, RGB_TEAL);
            fb_fill_rect(box_x, box_y, 3, box_h, RGB_TEAL);
            fb_draw_text_aa(box_x + 10, box_y + (box_h - fh) / 2, label, RGB_WHITE, &g_font_main);
            ui_draw_hold_dots(box_x + box_w - 10, box_y + box_h / 2, held_ticks);
        }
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
    if (remote_plugin_app_foreground()) return "app";
    if (ui_apps_active()) return "apps";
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
    device_browser_settle();
    transition_t transition = transition_prepare(screen_place());
    uint64_t t0 = get_monotonic_us();
    if (transition != TRANSITION_FOLLOW) render_frame();
    uint64_t t1 = get_monotonic_us();
    bool flipped = false;
    if (transition != TRANSITION_NONE) s_dot.valid = false; /* the shown frame may be another */
    if (transition != TRANSITION_NONE) flipped = transition_play(transition);
    /* Scroll frames (drags, flings) are paced like slides. A frame that took longer than the pace
       to draw is shown at once (wait_for_paced_refresh() in remote_present.c). */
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

int ui_draw_state_mark(int x, int y, int w, int h, uint8_t state, uint8_t level, bool show_level) {
    if (state != RF_UI_STATE_ON && state != RF_UI_STATE_OFF) return 0;
    const int dot = 7;
    int dx = x + w - dot - 4, dy = y + 4;
    if (state == RF_UI_STATE_OFF) {
        fb_draw_rect(dx, dy, dot, dot, RGB_TEXT_MUTED);
        return dot + 6;
    }
    fb_fill_rect(x + 1, y + 1, 3, h - 2, RGB_YELLOW);
    fb_fill_rect(dx, dy, dot, dot, RGB_YELLOW);
    int used = dot + 6;
    if (show_level && level <= 100) {
        char t[8];
        snprintf(t, sizeof(t), "%u%%", (unsigned)level);
        int tw = fb_text_width_aa(t, &g_font_main);
        if (tw + used + 8 < w / 2) {
            fb_draw_text_aa(dx - 4 - tw, y + (h - g_font_main.height) / 2, t, RGB_YELLOW, &g_font_main);
            used += tw + 4;
        }
    }
    return used;
}
