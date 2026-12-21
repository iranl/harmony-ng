#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_config.h"
#include "remote_rf.h"
#include "remote_input.h"
#include "remote_ui_scroll.h"
#include "remote_command_text.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static bool label_is_rtl(const char *text) {
    const unsigned char *p = (const unsigned char *)text;
    for (; *p; ++p) {
        if ((*p == 0xd7 && p[1] >= 0x90 && p[1] <= 0xbf) ||
            (*p == 0xd6 && p[1] >= 0x90 && p[1] <= 0xbf)) return true;
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) return false;
    }
    return false;
}

typedef struct {
    int x, y, w, h;
    uint8_t width_enum;
} screen_btn_rect_t;

static int compute_screen_btn_rects(screen_btn_rect_t *rects, int max, int *out_total_h) {
    int total = get_active_btn_count(RF_CTYPE_SCREEN_BTN);
    int row_h = ui_screen_btn_row_h();
    const int gap = 6;
    const int avail_w = FB_WIDTH - 20; /* 8 px left, 12 px right (clears scrollbar) */
    int cur_x = 8, cur_y = UI_CONTENT_Y;
    bool row_has = false;
    int written = 0;

    for (int i = 0; i < total; i++) {
        uint8_t w_enum = RF_BTN_WIDTH_FULL;
        get_active_btn_item(RF_CTYPE_SCREEN_BTN, i, NULL, 0, NULL, NULL, NULL, 0, NULL, &w_enum, NULL, NULL);
        int bw = avail_w;
        if (w_enum == RF_BTN_WIDTH_HALF) bw = (avail_w - gap) / 2;
        else if (w_enum == RF_BTN_WIDTH_THIRD) bw = (avail_w - 2 * gap) / 3;

        if (row_has && (w_enum == RF_BTN_WIDTH_FULL || cur_x + bw > 8 + avail_w + 1)) {
            cur_x = 8;
            cur_y += row_h + gap;
            row_has = false;
        }
        if (rects && written < max) {
            rects[written] = (screen_btn_rect_t){ cur_x, cur_y, bw, row_h, w_enum };
        }
        written++;
        cur_x += bw + gap;
        row_has = true;
        if (w_enum == RF_BTN_WIDTH_FULL) {
            cur_x = 8;
            cur_y += row_h + gap;
            row_has = false;
        }
    }
    if (row_has) cur_y += row_h + gap;
    if (out_total_h) *out_total_h = cur_y > UI_CONTENT_Y ? (cur_y - UI_CONTENT_Y - gap) : 0;
    return total;
}

void screen_btns_item_y(int idx, int *top_rel, int *bot_rel, int *total_h) {
    screen_btn_rect_t rects[MAX_RF_BUTTONS];
    int n = compute_screen_btn_rects(rects, MAX_RF_BUTTONS, total_h);
    if (n > MAX_RF_BUTTONS) n = MAX_RF_BUTTONS;
    if (idx >= 0 && idx < n) {
        if (top_rel) *top_rel = rects[idx].y - UI_CONTENT_Y;
        if (bot_rel) *bot_rel = rects[idx].y - UI_CONTENT_Y + rects[idx].h;
    } else {
        if (top_rel) *top_rel = 0;
        if (bot_rel) *bot_rel = 0;
    }
}

int screen_btns_hit(int x, int y, int scroll) {
    int bottom = activity_screen_bottom();
    if (y < UI_CONTENT_Y || y >= bottom) return -1;
    screen_btn_rect_t rects[MAX_RF_BUTTONS];
    int n = compute_screen_btn_rects(rects, MAX_RF_BUTTONS, NULL);
    if (n > MAX_RF_BUTTONS) n = MAX_RF_BUTTONS;
    for (int i = 0; i < n; i++) {
        int sy = rects[i].y - scroll;
        if (x >= rects[i].x && x < rects[i].x + rects[i].w &&
            y >= sy && y < sy + rects[i].h) return i;
    }
    return -1;
}

bool execute_confirmable_btn(uint8_t ctype, int filtered_idx) {
    char label[RF_BUTTON_LABEL_SIZE] = {0};
    uint8_t btn_idx = 0, atype = 1, confirm = 0;
    if (get_active_btn_item(ctype, filtered_idx, label, sizeof(label), &btn_idx, &atype,
                            NULL, 0, NULL, NULL, NULL, &confirm) != 0) {
        return false;
    }
    if (confirm) {
        uint64_t now = get_monotonic_ms();
        if (g_confirm_pending_btn_ctype == ctype &&
            g_confirm_pending_btn_idx == filtered_idx &&
            now < g_confirm_pending_btn_deadline_ms) {
            g_confirm_pending_btn_ctype = 0;
            g_confirm_pending_btn_idx = -1;
            g_confirm_pending_btn_deadline_ms = 0;
            show_notice(NULL, 0);
        } else {
            g_confirm_pending_btn_ctype = ctype;
            g_confirm_pending_btn_idx = filtered_idx;
            g_confirm_pending_btn_deadline_ms = now + 4000;
            show_notice(tr(STR_PRESS_AGAIN_TO_CONFIRM), 3000);
            g_screen_dirty = true;
            return false;
        }
    }
    if (atype == 2) {
        trigger_activity_switch(g_switching_target_id, label);
    } else if (atype == 3) {
        trigger_activity_switch("-1", "PowerOff");
    } else if (atype == RF_ATYPE_SLEEP_MENU) {
        ui_sleep_open();
    } else {
        uint8_t has_ld = 0;
        for (int i = 0; i < g_rf_button_count; i++) {
            if (g_rf_buttons[i].context_type == ctype &&
                g_rf_buttons[i].btn_index == btn_idx &&
                strcmp(g_rf_buttons[i].context_id, g_active_activity_id) == 0) {
                has_ld = (g_rf_buttons[i].has_long || g_rf_buttons[i].has_double) ? 1 : 0;
                break;
            }
        }
        if (has_ld) {
            rf_send_screen_button_action(g_active_activity_id, btn_idx, label, ctype == RF_CTYPE_FAVORITE, RF_CMD_FLAG_PRESS);
            rf_send_screen_button_action(g_active_activity_id, btn_idx, label, ctype == RF_CTYPE_FAVORITE, RF_CMD_FLAG_RELEASE);
        } else if (ctype == RF_CTYPE_FAVORITE) {
            rf_send_favorite_button_press(g_active_activity_id, btn_idx, label);
        } else {
            rf_send_screen_button_press(g_active_activity_id, btn_idx, label);
        }
    }
    return true;
}

const rf_dev_cmd_t *browser_cmd(int n);
static void device_browser_send_cmd(int n, uint8_t dev_flags);

static struct {
    bool pending;
    bool hold_sent;
    bool is_browser;
    uint8_t ctype;
    uint8_t btn_idx;
    int ui_idx;
    unsigned pulse;
    char label[RF_BUTTON_LABEL_SIZE];
    int down_x;
    int down_y;
    uint64_t down_ms;
    uint64_t last_repeat_ms;
} s_touch_btn;

void ui_draw_hold_dots(int right_x, int cy, unsigned pulse) {
    int active = (int)(pulse % 3);
    for (int i = 0; i < 3; i++) {
        int dx = right_x - (2 - i) * 8;
        if (i == active) {
            fb_fill_rect(dx - 2, cy - 2, 4, 4, RGB_TEAL);
        } else {
            fb_fill_rect(dx - 1, cy - 1, 3, 3, fb_mix(RGB_BG, RGB_TEAL, 45));
        }
    }
}

void ui_draw_hold_feedback(int x, int y, int w, int h, unsigned pulse) {
    fb_draw_rect(x, y, w, h, RGB_TEAL);
    if (w > 4 && h > 4) fb_draw_rect(x + 1, y + 1, w - 2, h - 2, RGB_TEAL);
    fb_fill_rect(x, y, 3, h, RGB_TEAL);
    if (w >= 48) {
        int dy = (w >= 120) ? (y + h / 2) : (y + 8);
        ui_draw_hold_dots(x + w - 8, dy, pulse);
    }
}

void screen_btn_touch_down(int x, int y, uint64_t now_ms) {
    s_touch_btn.pending = false;
    s_touch_btn.hold_sent = false;
    s_touch_btn.is_browser = false;
    s_touch_btn.ui_idx = -1;
    s_touch_btn.pulse = 0;
    if (g_menu_open || ui_help_active() || ui_sleep_active() || g_link_panel_open ||
        g_key_hint_pending || g_charging_page_until_ms || y < UI_CONTENT_Y || y >= FB_HEIGHT) return;
    if (g_current_view == VIEW_DEVICE_BROWSER) {
        if (g_browse_dev < 0) return;
        int idx = list_item_at(x, y);
        if (idx < 0) return;
        const rf_dev_cmd_t *c = browser_cmd(idx);
        if (!c) return;
        s_touch_btn.pending = true;
        s_touch_btn.hold_sent = false;
        s_touch_btn.is_browser = true;
        s_touch_btn.ui_idx = idx;
        s_touch_btn.btn_idx = (uint8_t)idx;
        s_touch_btn.pulse = 0;
        rf_label_copy(s_touch_btn.label, sizeof(s_touch_btn.label), c->name);
        s_touch_btn.down_x = x;
        s_touch_btn.down_y = y;
        s_touch_btn.down_ms = now_ms;
        s_touch_btn.last_repeat_ms = now_ms;
        return;
    }
    if (g_current_view != VIEW_DEVICES && g_current_view != VIEW_FAVORITES) return;
    int idx = list_item_at(x, y);
    if (idx < 0) return;
    uint8_t ctype = (g_current_view == VIEW_FAVORITES) ? RF_CTYPE_FAVORITE : RF_CTYPE_SCREEN_BTN;
    char label[RF_BUTTON_LABEL_SIZE] = {0};
    uint8_t btn_idx = 0, atype = 1, confirm = 0;
    if (get_active_btn_item(ctype, idx, label, sizeof(label), &btn_idx, &atype,
                            NULL, 0, NULL, NULL, NULL, &confirm) != 0) return;
    if (atype != 1 || confirm) return;
    s_touch_btn.pending = true;
    s_touch_btn.hold_sent = false;
    s_touch_btn.is_browser = false;
    s_touch_btn.ctype = ctype;
    s_touch_btn.ui_idx = idx;
    s_touch_btn.btn_idx = btn_idx;
    s_touch_btn.pulse = 0;
    rf_label_copy(s_touch_btn.label, sizeof(s_touch_btn.label), label);
    s_touch_btn.down_x = x;
    s_touch_btn.down_y = y;
    s_touch_btn.down_ms = now_ms;
    s_touch_btn.last_repeat_ms = now_ms;
}

bool screen_btn_held(void) {
    return s_touch_btn.pending && s_touch_btn.hold_sent;
}

bool screen_btn_is_held(uint8_t ctype, int idx, bool is_browser, unsigned *pulse_out) {
    if (!s_touch_btn.pending || !s_touch_btn.hold_sent) return false;
    if (s_touch_btn.is_browser != is_browser) return false;
    if (!is_browser && s_touch_btn.ctype != ctype) return false;
    if (s_touch_btn.ui_idx != idx) return false;
    if (pulse_out) *pulse_out = s_touch_btn.pulse;
    return true;
}

void screen_btn_touch_move(int x, int y) {
    if (!s_touch_btn.pending || s_touch_btn.hold_sent) return;
    int slop = touch_tap_slop();
    if (abs(x - s_touch_btn.down_x) > slop || abs(y - s_touch_btn.down_y) > slop) {
        s_touch_btn.pending = false;
    }
}

void screen_btn_touch_tick(uint64_t now_ms) {
    if (!s_touch_btn.pending) return;
    if (!s_touch_btn.hold_sent) {
        if (now_ms >= s_touch_btn.down_ms + 150) {
            s_touch_btn.hold_sent = true;
            s_touch_btn.last_repeat_ms = now_ms;
            s_touch_btn.pulse = 0;
            remote_haptic_tap();
            if (s_touch_btn.is_browser) {
                device_browser_send_cmd(s_touch_btn.ui_idx, RF_DEV_CMD_FLAG_PRESS);
            } else {
                rf_send_screen_button_action(g_active_activity_id, s_touch_btn.btn_idx, s_touch_btn.label,
                                             s_touch_btn.ctype == RF_CTYPE_FAVORITE, RF_CMD_FLAG_PRESS);
            }
            g_screen_dirty = true;
        }
    } else if (now_ms >= s_touch_btn.last_repeat_ms + KEY_HOLD_INTERVAL_MS) {
        s_touch_btn.last_repeat_ms = now_ms;
        s_touch_btn.pulse++;
        if (s_touch_btn.is_browser) {
            device_browser_send_cmd(s_touch_btn.ui_idx, RF_DEV_CMD_FLAG_HOLD);
        } else {
            rf_send_screen_button_action(g_active_activity_id, s_touch_btn.btn_idx, s_touch_btn.label,
                                         s_touch_btn.ctype == RF_CTYPE_FAVORITE, RF_CMD_FLAG_HOLD);
        }
        g_screen_dirty = true;
    }
}

bool screen_btn_touch_up(void) {
    if (!s_touch_btn.pending) return false;
    bool was_held = s_touch_btn.hold_sent;
    bool was_browser = s_touch_btn.is_browser;
    int ui_idx = s_touch_btn.ui_idx;
    s_touch_btn.pending = false;
    s_touch_btn.hold_sent = false;
    s_touch_btn.is_browser = false;
    s_touch_btn.ui_idx = -1;
    if (was_held) {
        if (was_browser) {
            device_browser_send_cmd(ui_idx, RF_DEV_CMD_FLAG_RELEASE);
        } else {
            rf_send_screen_button_action(g_active_activity_id, s_touch_btn.btn_idx, s_touch_btn.label,
                                         s_touch_btn.ctype == RF_CTYPE_FAVORITE, RF_CMD_FLAG_RELEASE);
        }
        g_screen_dirty = true;
        return true;
    }
    return false;
}

void execute_active_dev_cmd(int filtered_idx) {
    execute_confirmable_btn(RF_CTYPE_SCREEN_BTN, filtered_idx);
}

#define NP_COMPACT_H 46

void np_format_time(char *out, size_t sz, uint32_t s) {
    if (s >= 3600) snprintf(out, sz, "%u:%02u:%02u", s / 3600, (s % 3600) / 60, s % 60);
    else snprintf(out, sz, "%u:%02u", s / 60, s % 60);
}

uint32_t np_live_elapsed(void) {
    uint32_t el = g_now_playing.elapsed_s;
    if (g_now_playing.state == RF_NP_PLAYING && g_now_playing.updated_ms > 0) {
        uint64_t now = get_monotonic_ms();
        if (now > g_now_playing.updated_ms) el += (uint32_t)((now - g_now_playing.updated_ms) / 1000);
    }
    if (g_now_playing.duration_s > 0 && el > g_now_playing.duration_s) el = g_now_playing.duration_s;
    return el;
}

void np_build_subtitle(char *out, size_t sz, bool include_app) {
    out[0] = '\0';
    bool has_artist = g_now_playing.artist[0] != '\0';
    bool has_app = include_app && g_now_playing.app[0] != '\0' &&
                   (!has_artist || strcasecmp(g_now_playing.artist, g_now_playing.app) != 0);
    if (has_artist && has_app)
        snprintf(out, sz, "%s \xC2\xB7 %s", g_now_playing.artist, g_now_playing.app);
    else if (has_artist)
        snprintf(out, sz, "%s", g_now_playing.artist);
    else if (has_app)
        snprintf(out, sz, "%s", g_now_playing.app);
}

bool np_active(void) {
    return g_current_view == VIEW_DEVICES &&
           g_now_playing.state != RF_NP_STOPPED &&
           g_now_playing.title[0] != '\0';
}

/* Reserve height below the button grid ONLY when explicit screen buttons exist.
 * In Hero mode (no screen buttons), draw_activity_card() renders the Media Card
 * above the device rows. */
int now_playing_bar_h(void) {
    if (!np_active()) return 0;
    if (get_active_btn_count(RF_CTYPE_SCREEN_BTN) <= 0) return 0;
    return NP_COMPACT_H;
}

static void np_draw_glyph(int cx, int cy, int sz, uint8_t state, uint16_t glyph_col) {
    if (state == RF_NP_PLAYING) {
        int h = (sz >= 12) ? 9 : 7;
        int w = (sz >= 12) ? 7 : 6;
        int gx = cx - w / 2 + 1;
        int gy = cy - h / 2;
        for (int i = 0; i < w; i++) {
            int hh = h - (i * h) / w;
            if (hh < 1) hh = 1;
            fb_fill_rect(gx + i, gy + (h - hh) / 2, 1, hh, glyph_col);
        }
    } else if (state == RF_NP_PAUSED) {
        int bh = (sz >= 12) ? 9 : 7;
        fb_fill_rect(cx - 3, cy - bh / 2, 2, bh, glyph_col);
        fb_fill_rect(cx + 1, cy - bh / 2, 2, bh, glyph_col);
    }
}

void np_draw_progress(int x, int y, int w, int h, uint32_t el, uint32_t dur,
                      uint16_t accent, uint16_t track) {
    if (dur == 0 || w <= 6) return;
    int r = h / 2 > 0 ? h / 2 : 1;
    fb_round(x, y, w, h, r, track, track);
    int fill = (int)((uint64_t)el * (uint64_t)w / (uint64_t)dur);
    if (fill > 0) {
        if (fill < h) fill = h;
        if (fill > w) fill = w;
        fb_round(x, y, fill, h, r, fb_mix(accent, RGB_WHITE, 6), accent);
        int dot = h + 2;
        int px = x + fill - dot / 2;
        if (px < x) px = x;
        if (px > x + w - dot) px = x + w - dot;
        fb_round(px, y - 1, dot, dot, dot / 2, accent, fb_mix(accent, RGB_WHITE, 10));
    }
}

/* Compact docked Now Playing strip below the button grid (when screen buttons exist). */
void render_now_playing_bar(void) {
    int bh = now_playing_bar_h();
    if (bh <= 0) return;

    bool is_light = (g_theme.pal.bg > 0x7FFF);
    uint16_t accent = (g_now_playing.state == RF_NP_PLAYING) ? RGB_TEAL :
                      (g_now_playing.state == RF_NP_PAUSED)  ? RGB_YELLOW : RGB_TEXT_MUTED;
    uint16_t card_fill = is_light ? RGB_CARD : fb_mix(RGB_CARD, accent, 2);
    uint16_t border_col = is_light ? fb_mix(RGB_CARD_BORDER, accent, 6) : fb_mix(RGB_CARD_BORDER, accent, 7);
    uint16_t track_col = is_light ? fb_mix(RGB_BG, RGB_TEXT_MUTED, 8) : fb_mix(RGB_BG, RGB_WHITE, 5);
    uint16_t glyph_col = is_light ? RGB_CARD : RGB_BLACK;

    int x = 8;
    int w = FB_WIDTH - 16;
    int h = bh - 6;
    int y = activity_screen_bottom() + 4;

    fb_clip_reset();
    fb_round(x, y, w, h, 8, border_col, border_col);
    fb_round(x + 1, y + 1, w - 2, h - 2, 7, card_fill, card_fill);

    const font_aa_t *f_small = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
    uint32_t el = np_live_elapsed();
    uint32_t dur = g_now_playing.duration_s;

    int bsz = 20;
    int bx = x + 8;
    int by = y + (h - (dur > 0 ? 5 : 0) - bsz) / 2;
    if (by < y + 4) by = y + 4;
    fb_round(bx, by, bsz, bsz, 10, fb_mix(accent, RGB_WHITE, 5), accent);
    np_draw_glyph(bx + bsz / 2, by + bsz / 2, 12, g_now_playing.state, glyph_col);

    int tx = bx + bsz + 8;
    int right_edge = x + w - 8;
    int time_w = 0;
    char te[16] = "";
    if (dur > 0) {
        np_format_time(te, sizeof(te), el);
        time_w = fb_text_width_aa(te, f_small) + 6;
    }

    int line_h = f_small->height > 0 ? f_small->height : 12;
    int usable_h = h - (dur > 0 ? 6 : 3);
    int gap_y = (usable_h > 2 * line_h + 4) ? 2 : 0;
    int t_y = y + (usable_h - (2 * line_h + gap_y)) / 2;
    if (t_y < y + 2) t_y = y + 2;

    char fit_t[64];
    fb_fit_text_aa(fit_t, sizeof(fit_t), g_now_playing.title, f_small, right_edge - tx - time_w);
    fb_draw_text_aa(tx, t_y, fit_t, RGB_WHITE, f_small);
    if (time_w > 0) {
        int tw_actual = fb_text_width_aa(te, f_small);
        fb_draw_text_aa(right_edge - tw_actual, t_y, te, RGB_TEXT_MUTED, f_small);
    }

    char sub[96];
    np_build_subtitle(sub, sizeof(sub), true);
    if (sub[0]) {
        char fit_s[64];
        fb_fit_text_aa(fit_s, sizeof(fit_s), sub, f_small, right_edge - tx);
        fb_draw_text_aa(tx, t_y + line_h + gap_y, fit_s, RGB_TEXT_MUTED, f_small);
    }

    if (dur > 0) {
        np_draw_progress(x + 9, y + h - 5, w - 18, 2, el, dur, accent, track_col);
    }
}

void render_devices_screen(void) {
    int total = get_active_btn_count(RF_CTYPE_SCREEN_BTN);

    if (total <= 0) {
        if (render_activity_hero()) {
            render_gestures_pull_handle();
            return;
        }
        ui_empty(tr(STR_NO_COMMANDS), tr(STR_CONFIGURE_IN_WEBUI), tr(STR_FOR_THIS_ACTIVITY));
        return;
    }

    screen_btn_rect_t rects[MAX_RF_BUTTONS];
    int n = compute_screen_btn_rects(rects, MAX_RF_BUTTONS, NULL);
    if (n > MAX_RF_BUTTONS) n = MAX_RF_BUTTONS;

    list_geom_t g;
    int scroll = list_render_offset(VIEW_DEVICES, &g);
    int clip_bot = g.y + g.view_h;
    uint64_t now = get_monotonic_ms();

    fb_clip_rows(g.y, clip_bot);
    for (int idx = 0; idx < n; idx++) {
        int x = rects[idx].x;
        int y = rects[idx].y - scroll;
        int w = rects[idx].w;
        int h = rects[idx].h;
        if (y + h <= g.y || y >= clip_bot) continue;

        bool confirming = (g_confirm_pending_btn_ctype == RF_CTYPE_SCREEN_BTN &&
                           g_confirm_pending_btn_idx == idx &&
                           now < g_confirm_pending_btn_deadline_ms);
        bool is_sel = ui_key_focus() && idx == g.sel;

        char label[RF_BUTTON_LABEL_SIZE] = {0};
        char icon_key[24] = {0};
        uint8_t bidx = 0, atype = 1, w_enum = 0, icon_only = 0, confirm = 0;
        uint16_t icon_id = 0;
        get_active_btn_item(RF_CTYPE_SCREEN_BTN, idx, label, sizeof(label), &bidx, &atype,
                            icon_key, sizeof(icon_key), &icon_id, &w_enum, &icon_only, &confirm);
        (void)bidx; (void)atype; (void)confirm;

        unsigned hold_pulse = 0;
        bool is_held = !confirming && screen_btn_is_held(RF_CTYPE_SCREEN_BTN, idx, false, &hold_pulse);
        if (confirming) {
            ui_confirm_key(x, y, w, h);
        } else {
            if (g_theme.glass_rows) {
                bool active = is_sel || is_held || ui_pressed(x, y, w, h);
                fb_glass_card(x, y + 1, w, h - 2, active ? RGB_CARD_SEL : RGB_CARD);
            } else {
                ui_cell(x, y, w, h, is_sel || is_held, is_held || ui_pressed(x, y, w, h));
            }
            if (is_held) ui_draw_hold_feedback(x, y, w, h, hold_pulse);
        }

        char btn_icon_path[128] = {0};
        bool has_btn_icon = resolve_button_icon_id(icon_id, btn_icon_path, sizeof(btn_icon_path)) ||
                            resolve_button_icon(icon_key, label, btn_icon_path, sizeof(btn_icon_path));

        const char *disp = confirming ? tr(STR_CONFIRM_QUESTION) : label;
        bool rtl = label_is_rtl(disp);
        const font_aa_t *f = &g_font_main;
        uint16_t text_col = confirming ? RGB_YELLOW : RGB_WHITE;

        if((g_theme.flat_rows || g_theme.glass_rows) && w_enum==RF_BTN_WIDTH_FULL && !icon_only) {
            char fit[64];
            int pad = g_theme.glass_rows ? 10 : 0;
            if (!confirming && has_btn_icon)
                blit_png_file(x + w - 28 - pad, y + (h - 22) / 2, 22, 22, btn_icon_path);
            fb_draw_text_aa(x+5+pad,y+(h-g_font_title.height)/2,
                fb_fit_text_aa(fit,sizeof(fit),disp,&g_font_title,w-40-2*pad),confirming?RGB_YELLOW:RGB_WHITE,&g_font_title);
            continue;
        }
        if (!confirming && icon_only && has_btn_icon) {
            int isz = h - 12;
            if (isz > 28) isz = 28;
            if (blit_png_file(x + (w - isz) / 2, y + (h - isz) / 2, isz, isz, btn_icon_path)) {
                continue;
            }
        }

        if (w_enum == RF_BTN_WIDTH_THIRD) {
            /* Keep the control's direction visible in a narrow key. Use
             * the compact spelling only for an exact built-in volume label. */
            const char *caption = disp;
            if (fb_text_width_aa(caption, f) > w - 6) {
                if (!strcasecmp(disp, "Volume Up") || !strcasecmp(disp, "VolumeUp")) caption = "Vol +";
                if (!strcasecmp(disp, "Volume Down") || !strcasecmp(disp, "VolumeDown")) caption = "Vol -";
            }
            if (fb_text_width_aa(caption, f) > w - 6) f = g_theme.font_main_base;
            int tw = fb_text_width_aa(caption, f);
            int isz = 20;
            int top = y + (h - isz - f->height) / 2;
            if (!confirming && has_btn_icon && tw <= w - 2 && top >= y &&
                blit_png_file(x + (w - isz) / 2, top, isz, isz, btn_icon_path)) {
                fb_draw_text_aa(x + (w - tw) / 2, top + isz, caption, RGB_WHITE, f);
                continue;
            }
            ui_label(x + 3, y + 1, w - 6, h - 2, caption, f, text_col, true);
        } else {
            bool icon_drawn = false;
            if (!confirming && has_btn_icon) {
                int tw = fb_text_width_aa(disp, f);
                if (w_enum == RF_BTN_WIDTH_HALF && tw + 26 <= w - 8) {
                    int left = x + (w - 26 - tw)/2;
                    if (blit_png_file(rtl ? left + tw + 6 : left, y + (h - 20)/2, 20, 20, btn_icon_path)) {
                        fb_draw_text_aa(rtl ? left : left + 26, y + (h - f->height)/2, disp, text_col, f);
                        continue;
                    }
                }
                icon_drawn = blit_png_file(rtl ? x+w-30 : x+8, y + (h - 22) / 2, 22, 22, btn_icon_path);
            }
            int tx = icon_drawn ? (x + 36) : (x + 10);
            int max_tw = (x + w - 8) - tx;
            if (rtl) max_tw -= 2; /* match the mirrored 10px text inset */
            if (w_enum == RF_BTN_WIDTH_FULL && is_sel) max_tw -= 14;
            char fit[RF_BUTTON_LABEL_SIZE];
            fb_fit_text_aa(fit, sizeof(fit), disp, f, max_tw > 12 ? max_tw : 12);
            int ty = y + (h - f->height) / 2;
            if (rtl) {
                int right = icon_drawn ? x+w-36 : x+w-10;
                fb_draw_text_aa(right-fb_text_width_aa(fit,f),ty,fit,text_col,f);
            } else {
                ui_label(tx, y + 1, max_tw, h - 2, disp, f, text_col,
                         w_enum == RF_BTN_WIDTH_HALF && !icon_drawn);
            }
            if (w_enum == RF_BTN_WIDTH_FULL && is_sel && !confirming) {
                fb_draw_text_aa(rtl ? x+8 : x+w-16, y + (h - g_font_title.height) / 2, rtl ? "<" : ">", RGB_CYAN, &g_font_title);
            }
        }
    }
    fb_clip_reset();
    render_scroll_thumb(&g, scroll);
    render_now_playing_bar();
    render_gestures_pull_handle(); /* below the last row: the list ends GESTURE_PULL_H above the edge */
}

/* Inside a device the rows are its commands, below a heading with the device's name */
int browser_item_count(void) {
    if (g_browse_dev < 0) return g_rf_device_count;
    int n = 0;
    for (int i = 0; i < g_rf_dev_cmd_count; i++) {
        if (g_rf_dev_cmds[i].dev_idx == g_browse_dev) n++;
    }
    return n;
}

/* The command on row n of the browsed device, in the order the Hub sent them */
const rf_dev_cmd_t *browser_cmd(int n) {
    for (int i = 0; i < g_rf_dev_cmd_count; i++) {
        if (g_rf_dev_cmds[i].dev_idx == g_browse_dev && n-- == 0) return &g_rf_dev_cmds[i];
    }
    return NULL;
}

/* Fit whole command rows between the back heading and the bottom edge. */
int browser_row_height(void) {
    int h = ui_list_row_h();
    if (g_browse_dev < 0) return h;
    int available = FB_HEIGHT - SETTINGS_LIST_Y - 6 + LIST_ROW_GAP;
    int rows = available / (h + LIST_ROW_GAP);
    return rows > 0 ? available / rows - LIST_ROW_GAP : h;
}

int browser_page_size(void) {
    int p = ui_list_page_size();
    return g_browse_dev >= 0 ? (p > 1 ? p - 1 : 1) : p;
}

int browser_list_y(void) {
    return g_browse_dev >= 0 ? SETTINGS_LIST_Y : UI_CONTENT_Y;
}

/* A command's name as the page shows it: words run together are spaced ("VolumeDown" "Volume Down",
 * "HDMIInput" "HDMI Input", "Input2" "Input 2"); a lone lower-case letter before capitals stays
 * ("eARC", "iPhone"), as do "3D" and "2Ch/Multi". The command sent is still the name. */
static void browser_label(const char *name, char *out, size_t size) {
    size_t o = 0;
    if (!out || size == 0) return;
    for (size_t i = 0; name && name[i] && o + 2 < size; i++) {
        char c = name[i], p = i > 0 ? name[i - 1] : 0, n = name[i + 1];
        bool lower_run = i >= 2 && islower((unsigned char)p) && islower((unsigned char)name[i - 2]);
        bool space = false;
        if (c == '_') { c = ' '; }
        else if (isupper((unsigned char)c) && lower_run) space = true;                 /* volumeDown */
        else if (isupper((unsigned char)c) && isupper((unsigned char)p) && islower((unsigned char)n) &&
                 i >= 2 && isupper((unsigned char)name[i - 2])) space = true;          /* HDMIInput */
        else if (isdigit((unsigned char)c) && lower_run) space = true;                 /* Input2 */
        if (space && o > 0 && out[o - 1] != ' ') out[o++] = ' ';
        out[o++] = c;
    }
    out[o] = '\0';
}

#define BROWSER_X 8

/* The screen showing the activity card a device was opened from, or -1 */
static int s_card_view = -1;
static int s_parent_scroll;

ui_view_t device_browser_parent(void) {
    return s_card_view >= 0 ? (ui_view_t)s_card_view : VIEW_DEVICE_BROWSER;
}

void open_device_browser(void) {
    ui_clear_activity_confirm();
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = -1;
    g_browse_sel = 0;
    s_card_view = -1;
    s_parent_scroll = 0;
}

void open_device_from_card(int dev) {
    if (dev < 0 || dev >= g_rf_device_count) return;
    s_card_view = (int)g_current_view;
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = dev;
    g_browse_sel = 0;
}

/* From a device back to the card it was opened from, or to the device list */
void device_browser_back(void) {
    if (g_browse_dev >= 0 && s_card_view >= 0) {
        g_current_view = (ui_view_t)s_card_view;
        g_browse_dev = -1;
        s_card_view = -1;
    } else if (g_browse_dev >= 0) {
        g_browse_sel = g_browse_dev;
        g_browse_dev = -1;
        list_scroll_to(s_parent_scroll);
    }
}

void device_browser_move(int delta) {
    int n = browser_item_count();
    if (n > 0) g_browse_sel = ((g_browse_sel + delta) % n + n) % n;
}

static void device_browser_send_cmd(int n, uint8_t dev_flags) {
    if (g_browse_dev < 0 || g_browse_dev >= g_rf_device_count) return;
    const rf_dev_cmd_t *c = browser_cmd(n);
    if (!c || g_rf_fd < 0) return;
    uint8_t payload[25] = {0};
    memcpy(payload, g_rf_devices[g_browse_dev].id, strnlen(g_rf_devices[g_browse_dev].id, 4));
    payload[4] = c->cmd_idx;
    memcpy(&payload[5], c->name, strnlen(c->name, 20));
    rf_frame_t f;
    rf_build_frame(&f, g_remote_slot, RF_MSG_DEVICE_CMD_INDEX, ++g_tx_seq, dev_flags, payload, sizeof(payload));
    rf_send_frame(&f);
    printf("[*] RF TX DEVICE_CMD_INDEX: dev=%s idx=%d flags=0x%02X cmd=%s\n",
           g_rf_devices[g_browse_dev].id, c->cmd_idx, dev_flags, c->name);
}

/* Open a device from the list, or send the chosen command to the Hub */
void device_browser_activate(int n) {
    if (n < 0 || n >= browser_item_count()) return;
    g_browse_sel = n;
    if (g_browse_dev < 0) {
        s_parent_scroll = list_scroll_offset();
        g_browse_dev = n;
        g_browse_sel = 0;
        return;
    }
    device_browser_send_cmd(n, 0);
}

/* Both opening the browser and swiping towards it use this geometry.
 * Drawing the first page doesn't select a device or change browser history. */
void render_device_list(bool preview) {
    int total = g_rf_device_count;
    if (total <= 0) {
        ui_empty(tr(STR_NO_DEVICES), tr(STR_CONFIGURE_IN_WEBUI), NULL);
        return;
    }
    list_geom_t g;
    int scroll = list_device_offset(&g, s_parent_scroll);
    int pitch = g.row_pitch, card_h = pitch - LIST_ROW_GAP;
    fb_clip_rows(g.y, g.y + g.view_h);
    for (int idx = 0; idx < total; idx++) {
        int y = g.y + idx * pitch - scroll;
        if (y + card_h <= g.y) continue;
        if (y >= g.y + g.view_h) break;
        bool is_sel = ui_key_focus() && idx == g.sel;
        bool pressed = !preview && ui_pressed(BROWSER_X, y, FB_WIDTH - 2 * BROWSER_X, card_h);
        const char *label = g_rf_devices[idx].name;
        char dev_icon_path[128] = {0};
        if (g_theme.glass_rows) fb_glass_card(6, y + 1, FB_WIDTH - 12, card_h - 2, (is_sel || pressed) ? RGB_CARD_SEL : RGB_CARD);
        else ui_row(BROWSER_X, y, FB_WIDTH - 2 * BROWSER_X, card_h, is_sel, pressed, idx + 1 < total);
        int icon_size = 32;
        bool has_icon = resolve_device_icon(g_rf_devices[idx].icon_id, g_rf_devices[idx].icon,
                        label, g_rf_devices[idx].id, dev_icon_path, sizeof(dev_icon_path)) &&
                        blit_png_file(10, y + (card_h - icon_size) / 2, icon_size, icon_size, dev_icon_path);
        int text_x = has_icon ? 49 : 16;
        ui_label(text_x, y, FB_WIDTH - 22 - text_x, card_h, label, ui_device_font(), RGB_WHITE, false);
        fb_chevron(FB_WIDTH - 14, y + card_h / 2, false, is_sel ? RGB_TEAL : RGB_TEXT_MUTED);
    }
    fb_clip_reset();
    render_scroll_thumb(&g, scroll);
}

void render_device_browser_view(void) {
    if (g_browse_dev >= g_rf_device_count) g_browse_dev = -1;
    if (g_browse_dev < 0) {
        render_device_list(false);
        return;
    }
    ui_back_heading(g_rf_devices[g_browse_dev].name, FB_WIDTH);
    int total = browser_item_count();
    if (!total) {
        ui_label(14, SETTINGS_LIST_Y + 10, FB_WIDTH - 28, 46, tr(STR_CONFIGURE_IN_WEBUI),
                 &g_font_main, RGB_TEXT_MUTED, false);
        return;
    }
    list_geom_t g;
    list_geometry(&g);
    int scroll = list_scroll_offset();
    int pitch = g.row_pitch, card_h = pitch - LIST_ROW_GAP;
    int width = FB_WIDTH - 2 * BROWSER_X;
    fb_clip_rows(g.y, g.y + g.view_h);
    for (int idx = scroll / pitch; idx < total; idx++) {
        int y = g.y + idx * pitch - scroll;
        if (y >= g.y + g.view_h) break;
        bool is_sel = ui_key_focus() && idx == g_browse_sel;
        unsigned hold_pulse = 0;
        bool is_held = screen_btn_is_held(0, idx, true, &hold_pulse);
        bool pressed = is_held || ui_pressed(BROWSER_X, y, width, card_h);
        const rf_dev_cmd_t *c = browser_cmd(idx);
        char command_label[23] = {0};
        char label[RF_NAME_SIZE + 16] = {0};
        if (c) {
            remote_command_display_copy(command_label, sizeof(command_label), c->name);
            browser_label(command_label, label, sizeof(label));
        }
        char dev_icon_path[128] = {0};
        ui_cell(BROWSER_X, y, width, card_h, is_sel || is_held, pressed);
        if (is_held) ui_draw_hold_feedback(BROWSER_X, y, width, card_h, hold_pulse);
        /* An icon must never displace a command name. */
        int icon_size = 20;
        int tw = fb_text_width_aa(label, &g_font_main);
        int block = tw + icon_size + 6;
        int bx = BROWSER_X + (width - block) / 2;
        bool rtl = label_is_rtl(label);
        if (block <= width - 12 && c && resolve_button_icon(NULL, c->name, dev_icon_path, sizeof(dev_icon_path)) &&
            blit_png_file(rtl ? bx + tw + 6 : bx, y + (card_h - icon_size) / 2, icon_size, icon_size, dev_icon_path)) {
            fb_draw_text_aa(rtl ? bx : bx + icon_size + 6, y + (card_h - g_font_main.height) / 2, label, RGB_WHITE, &g_font_main);
        } else {
            ui_label(BROWSER_X + 6, y, width - 12, card_h, label, &g_font_main, RGB_WHITE, true);
        }
    }
    fb_clip_reset();
    render_scroll_thumb(&g, scroll);
}

/* The same small edge mark for live content and a neighbouring page. */
void render_scroll_thumb(const list_geom_t *g, int scroll) {
    if (g->total_h <= g->view_h || g->view_h <= 0) return;
    int track = g->view_h;
    int max = g->total_h - g->view_h;
    int thumb = track * g->view_h / g->total_h;
    if (thumb < 16) thumb = 16;
    if (thumb > 46) thumb = 46;
    if (thumb > track) thumb = track;
    if (scroll < 0) scroll = 0;
    if (scroll > max) scroll = max;
    fb_fill_rect(FB_WIDTH - 3, g->y + (track - thumb) * scroll / max, 2, thumb,
                 ui_scroll_active() ? RGB_TEAL : fb_mix(RGB_BG, RGB_TEXT_MUTED, 23));
}
