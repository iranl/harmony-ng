#include "remote_ui.h"
#include "remote_config.h"
#include "remote_fb.h"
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
    const char *badge = link_badge(&l->link);
    l->link_w = badge ? 6 + (remote_lang_is_rtl() ? fb_text_width_aa(badge, &g_font_main) : 8 * (int)strlen(badge)) : LINK_BARS_W;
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
    int right = l->update_x >= 0 ? l->update_x : l->sleep_x >= 0 ? l->sleep_x : l->link_x;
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
}

bool ui_footer_visible(void) {
    return g_theme.footer_navigation &&
        (g_current_view == VIEW_ACTIVITIES || g_current_view == VIEW_DEVICES ||
         g_current_view == VIEW_NUMPAD || g_current_view == VIEW_DEVICE_BROWSER);
}

void render_stock_footer(void) {
    if (!ui_footer_visible()) return;
    fb_fill_rect(0,STOCK_FOOTER_Y,240,28,g_theme.pal.header);
    if(!blit_png_file(14,294,24,24,"/opt/luadraws/appscommon/asset/footer/flip_device.png"))
        fb_draw_rect(19,297,12,18,RGB_WHITE);
    if (!blit_png_file(110,300,20,12,"/opt/luadraws/appscommon/asset/footer/pullup_arrow.png"))
        fb_draw_text_aa(113,296,"^",RGB_WHITE,&g_font_title);
    if (!blit_png_file(204,294,24,24,"/opt/luadraws/appscommon/asset/footer/menu.png"))
        for(int i=0;i<3;i++)fb_fill_rect(207,298+i*6,20,2,RGB_WHITE);
}

bool stock_footer_tap(int x,int y) {
    if (!ui_footer_visible() || y < ui_content_bottom() || y >= FB_HEIGHT ||
        x < 0 || x >= FB_WIDTH) return false;
    if (footer_gesture_area(x, y)) {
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

void render_header(void) {
    bool footer = ui_footer_visible();
    if (footer) {
        fb_fill_rect(0, 0, FB_WIDTH, 34, g_theme.pal.status_bg);
    } else {
        if (!blit_png_file(0, 0, FB_WIDTH, 34, "/opt/luadraws/appscommon/asset/footer/toolbarBG.png")) {
            fb_fill_rect(0, 0, FB_WIDTH, 34, g_theme.pal.status_bg);
        }

        uint16_t gear_col = g_menu_open ? RGB_TEAL : RGB_WHITE;
        if (g_menu_open) fb_fill_rect(2, 3, HDR_GEAR_W - 4, 28, RGB_CARD_SEL);
        if (!blit_png_file(6, 6, 22, 22, "/opt/luadraws/appscommon/asset/footer/settings.png")) {
            fb_draw_cog(17, 17, gear_col);
        }

    }

    read_remote_battery();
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
    if (badge) {
        fb_fill_rect(x, HDR_Y, l.link_w, 16, RGB_RED);
        fb_draw_rect(x, HDR_Y, l.link_w, 16, RGB_WHITE);
        if (remote_lang_is_rtl()) fb_draw_text_aa(x + 3, HDR_Y, badge, RGB_WHITE, &g_font_main);
        else fb_draw_text(x + 3, HDR_Y + 4, badge, RGB_WHITE, RGB_RED, 1);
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
        blit_png_file(x + 2, HDR_Y, 18, 14, "/opt/luadraws/appscommon/asset/header/usb.png");
        x += 2 + 18;
    }

    /* Battery outline with a fill for the level: teal while charging, red at 20 % or less */
    int bx = x + 4, by = HDR_BASE + 1 - HDR_GLYPH_H, bw = BATT_W - 2;
    int pct = g_battery_info.percent > 100 ? 100 : g_battery_info.percent;
    uint16_t fill = g_battery_info.charging ? RGB_TEAL : pct <= 20 ? RGB_RED : RGB_WHITE;
    if (g_battery_display == BATTERY_DISPLAY_PERCENT) {
        draw_battery_percent(bx, HDR_BASE - 6, pct, fill);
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
    const font_aa_t *hdr_font = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
    fb_draw_text_aa(FB_WIDTH - 4 - fb_text_width_aa(time_str, hdr_font), HDR_Y, time_str, RGB_WHITE, hdr_font);

    if (footer) render_footer_title(&l);
    else render_activity_page_dots(&l);
    fb_fill_rect(0, 34, FB_WIDTH, 1, RGB_DIVIDER);
}

/* Pixels the Row Height setting adds to every list row and screen button */
static int ui_row_size_extra(void) {
    return g_row_size == ROW_SIZE_XLARGE ? 16 : (g_row_size == ROW_SIZE_LARGE ? 8 : 0);
}

int ui_screen_btn_row_h(void) {
    if(g_theme.footer_navigation) return STOCK_ROW_PITCH - 6;
    int h = g_font_main.height + 25;
    return (h < 40 ? 40 : h) + ui_row_size_extra();
}

int ui_list_row_h(void) {
    if (g_theme.footer_navigation) return STOCK_ROW_PITCH - LIST_ROW_GAP;
    int h = g_font_main.height + 19;
    return (h < LIST_ROW_H ? LIST_ROW_H : h) + ui_row_size_extra();
}

int ui_list_row_pitch(void) {
    return ui_list_row_h() + LIST_ROW_GAP;
}

int ui_list_page_size(void) {
    int p = ui_list_row_pitch();
    int r = (273 + LIST_ROW_GAP / 2) / p;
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

int page_dots_x(const header_layout_t *l, int pages) {
    /* centred in the room between the gear and the leftmost element at the right */
    int right = l->link_x;
    if (l->sleep_x >= 0 && l->sleep_x < right) right = l->sleep_x;
    if (l->nav_x >= 0 && l->nav_x < right) right = l->nav_x;
    if (l->update_x >= 0 && l->update_x < right) right = l->update_x;
    int pitch = (pages > 4) ? 9 : PAGE_DOT_PITCH;
    int w = (pages - 1) * pitch + PAGE_DOT_SIZE;
    if (right - HDR_GEAR_W < w + 8) return -1;
    int x = FB_WIDTH / 2 - w / 2;
    if (x < HDR_GEAR_W + 4) x = HDR_GEAR_W + 4;
    if (x + w > right - 4) x = right - 4 - w;
    return x;
}

/* Primary page dots in the middle of the status bar */
void render_activity_page_dots(const header_layout_t *l) {
    int cur = 0;
    int pages = activity_pages(&cur);
    if (pages < 2 || cur < 0) return;
    int x = page_dots_x(l, pages);
    if (x < 0) return;
    int pitch = (pages > 4) ? 9 : PAGE_DOT_PITCH;
    int y = HDR_Y + 8 - PAGE_DOT_SIZE / 2;
    for (int i = 0; i < pages; i++, x += pitch) {
        if (i == cur) fb_fill_rect(x, y, PAGE_DOT_SIZE, PAGE_DOT_SIZE, RGB_TEAL);
        else fb_draw_rect(x, y, PAGE_DOT_SIZE, PAGE_DOT_SIZE, RGB_TEXT_MUTED);
    }
}

/* "page/pages" in the 8 px font at the bottom right, below the last list row */
void render_page_indicator(int page, int pages) {
    if (pages <= 1) return;
    char pstr[16];
    snprintf(pstr, sizeof(pstr), "%d/%d", page, pages);
    fb_draw_text(FB_WIDTH - 6 - (int)strlen(pstr) * 8, FB_HEIGHT - 9, pstr, RGB_TEXT_MUTED, 0, 1);
}

/* One-time page over the content after the dock was removed: navigation moved to the physical keys */
void render_key_hint(void) {
    int x = 8, y = UI_CONTENT_Y + 12;
    fb_fill_rect(0, UI_CONTENT_Y - 4, FB_WIDTH, FB_HEIGHT - UI_CONTENT_Y + 4, RGB_CARD);
    fb_draw_text_aa(x, y + 12, tr(STR_KEY_HINT_TITLE), RGB_WHITE, &g_font_title);
    fb_draw_text_aa(x, y + 44, tr(STR_KEY_HINT_ACTIVITIES), RGB_TEXT_MUTED, &g_font_main);
    fb_draw_text_aa(x, y + 66, tr(home_opens_activities() ? STR_KEY_HINT_HOME_ACTIVITIES : STR_KEY_HINT_DEVICES), RGB_TEXT_MUTED, &g_font_main);
    fb_draw_text_aa(x, y + 88, tr(STR_KEY_HINT_OFF), RGB_TEXT_MUTED, &g_font_main);
    fb_draw_text_aa(x, y + 110, tr(g_theme.footer_navigation ? STR_ORIGINAL_MENU_HINT : STR_KEY_HINT_MENU), RGB_TEXT_MUTED, &g_font_main);
    fb_draw_text_aa(x, y + 138, tr(STR_KEY_HINT_DISMISS), RGB_CYAN, &g_font_main);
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
    fb_fill_rect(0, 0, FB_WIDTH, FB_HEIGHT, RGB_BG);

    const int bw = 120, bh = 60, tw = 8, th = 24;
    int bx = (FB_WIDTH - bw - tw) / 2, by = FB_HEIGHT / 2 - 70;
    for (int i = 0; i < 3; i++) fb_draw_rect(bx + i, by + i, bw - 2 * i, bh - 2 * i, RGB_WHITE);
    fb_fill_rect(bx + bw, by + (bh - th) / 2, tw, th, RGB_WHITE);
    int pct = g_battery_info.percent > 100 ? 100 : g_battery_info.percent;
    int fw = (bw - 12) * pct / 100;
    if (fw > 0) fb_fill_rect(bx + 6, by + 6, fw, bh - 12, RGB_TEAL);

    static const int bolt[] = { 14, 0, 30, 0, 22, 18, 32, 18, 10, 48, 16, 26, 6, 26 };
    fill_polygon(bx + bw / 2 - 19, by + (bh - 48) / 2, bolt, 7, RGB_WHITE);

    const char *title = tr(STR_CHARGING);
    fb_draw_text_aa((FB_WIDTH - fb_text_width_aa(title, &g_font_title)) / 2, by + bh + 28, title, RGB_WHITE, &g_font_title);
    char pstr[8];
    snprintf(pstr, sizeof(pstr), "%d%%", pct);
    fb_draw_text_aa((FB_WIDTH - fb_text_width_aa(pstr, &g_font_main)) / 2, by + bh + 58, pstr, RGB_TEXT_MUTED, &g_font_main);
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

void render_sync_overlay(void) {
    fb_fill_rect(0, 0, FB_WIDTH, 34, RGB_HEADER);
    fb_draw_text_aa(14, 9, tr(STR_SYNC_CONFIG_TITLE), RGB_CYAN, &g_font_title);
    fb_fill_rect(0, 34, FB_WIDTH, 1, RGB_DIVIDER);

    int card_y = 52;

    fb_draw_text_aa(8, card_y + 20, tr(STR_UPDATING_FROM_HUB), RGB_WHITE, &g_font_title);
    fb_draw_text_aa(8, card_y + 46, tr(STR_SYNCING_ACTS_MAPS), RGB_TEXT_MUTED, &g_font_main);

    char items_str[48];
    snprintf(items_str, sizeof(items_str), "Acts: %d | Devs: %d | Btns: %d",
             g_rf_activity_count, g_rf_device_count, g_rf_button_count);
    fb_draw_text_aa(8, card_y + 80, items_str, RGB_TEAL, &g_font_main);

    char chunks_str[40];
    if (g_sync_total > 0) {
        int done = g_sync_chunk_count < g_sync_total ? g_sync_chunk_count : g_sync_total;
        snprintf(chunks_str, sizeof(chunks_str), "Received %d of %d", done, g_sync_total);
    } else {
        snprintf(chunks_str, sizeof(chunks_str), "Chunks received: %d", g_sync_chunk_count);
    }
    fb_draw_text_aa(8, card_y + 106, chunks_str, RGB_TEXT_MUTED, &g_font_main);

    int bar_x = 8;
    int max_w = FB_WIDTH - 16;
    fb_fill_rect(bar_x, card_y + 140, max_w, 8, RGB_BG);
    fb_draw_rect(bar_x, card_y + 140, max_w, 8, g_theme.pal.outline);
    if (g_sync_total > 0) {
        int done = g_sync_chunk_count < g_sync_total ? g_sync_chunk_count : g_sync_total;
        fb_fill_rect(bar_x, card_y + 140, max_w * done / g_sync_total, 8, RGB_CYAN);
    } else {
        uint64_t elapsed = get_monotonic_ms() - g_sync_start_ms;
        int pulse_pos = (int)((elapsed / 15) % (max_w > 30 ? max_w - 30 : 1));
        fb_fill_rect(bar_x + pulse_pos, card_y + 140, 30, 8, RGB_CYAN);
    }

    fb_draw_text_aa(8, card_y + 168, tr(STR_PLEASE_WAIT), RGB_TEXT_MUTED, &g_font_main);

    fb_fill_rect(0, FB_HEIGHT - 30, FB_WIDTH, 30, RGB_HEADER);
    fb_draw_text_aa(18, FB_HEIGHT - 22, tr(STR_SCREEN_LOCKED_SYNC), RGB_TEXT_MUTED, &g_font_main);
}

/* Draws the current state into g_backbuffer. Shared by the remote and the host renderer. */
void render_frame(void) {
    fb_clip_reset();
    if (g_has_wallpaper) {
        memcpy(g_backbuffer, g_bg_wallpaper, sizeof(g_backbuffer));
    } else {
        fb_fill_rect(0, 0, FB_WIDTH, FB_HEIGHT, RGB_BG);
    }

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

        render_stock_footer();
        if (ui_help_active()) render_help();
        if (ui_sleep_active()) render_sleep();
        if (g_menu_open) render_menu();
        else if (g_key_hint_pending && is_remote_paired()) render_key_hint();
        else if (g_link_panel_open) render_link_panel();
    }

    if (g_notice_until_ms > get_monotonic_ms() && g_notice_msg[0]) {
        bool is_confirm = (g_confirm_pending_rf_code != 0 || g_confirm_pending_btn_idx >= 0 || g_confirm_pending_idx >= 0);
        char fitted_notice[256];
        const char *notice = fb_fit_text_aa(fitted_notice,sizeof(fitted_notice),g_notice_msg,&g_font_main,FB_WIDTH-8);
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
        fb_draw_rect(box_x, box_y, box_w, box_h, border);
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

    /* Cleared before drawing: the RF and power threads set the flag when they change what the
       screen shows, and a request made while this frame is drawn needs a frame of its own */
    g_screen_dirty = false;

    int decodes, scales;
    fb_png_work_take(&decodes, &scales);
    transition_t transition = transition_prepare(screen_place());
    uint64_t t0 = get_monotonic_us();
    render_frame();
    uint64_t t1 = get_monotonic_us();
    bool flipped = false;
    if (transition != TRANSITION_NONE) transition_play(transition);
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
