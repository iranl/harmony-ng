#include "remote_ir.h"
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
        if (!c || (c->flags & RF_BTN_FLAG_CONFIRM)) return;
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

/* ---- what plays, and the receiver on the volume keys ---- */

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
    ui_view_t view = ui_render_view();
    return (view == VIEW_DEVICES || view == VIEW_NUMPAD) &&
           g_now_playing.state != RF_NP_STOPPED &&
           g_now_playing.title[0] != '\0';
}

static const font_aa_t *rcv_small_font(void) {
    return g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
}

/* The dock below the keys, on the activity's buttons and on its number pad: what plays with the
 * receiver's level, or the receiver alone. Two lines are the same height for both, so no key moves
 * when the film starts. */
static int dock_h(void) {
    int h = 2 * rcv_small_font()->height + 10;
    return (h < 40 ? 40 : h) + 6;
}

static int dock_top(void) {
    return ui_render_view() == VIEW_NUMPAD ? ui_content_bottom() - dock_room() : activity_screen_bottom() + 4;
}

/* In Hero mode (no screen buttons) draw_activity_card() has the media card instead */
int now_playing_bar_h(void) {
    if (!np_active()) return 0;
    if (ui_render_view() == VIEW_DEVICES && get_active_btn_count(RF_CTYPE_SCREEN_BTN) <= 0) return 0;
    return dock_h();
}

int dock_room(void) {
    int h = now_playing_bar_h();
    return h ? h : receiver_strip_h();
}

void np_draw_glyph(int cx, int cy, int sz, uint8_t state, uint16_t glyph_col) {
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
    } else {
        fb_fill_rect(cx - 4, cy - 1, 2, 2, glyph_col);
        fb_fill_rect(cx - 1, cy - 1, 2, 2, glyph_col);
        fb_fill_rect(cx + 2, cy - 1, 2, 2, glyph_col);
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
        /* Leave the compact dock within its two-pixel track allowance. */
        int dot = h >= 4 ? 8 : h + 2;
        int px = x + fill - dot / 2;
        if (px < x) px = x;
        if (px > x + w - dot) px = x + w - dot;
        if (h >= 4) {
            int py = y + (h - dot) / 2;
            fb_round(px, py, dot, dot, dot / 2, accent, accent);
            fb_round(px + 1, py + 1, dot - 2, dot - 2, 3, 0xffff, 0xffff);
        } else fb_round(px, y - 1, dot, dot, dot / 2, accent, fb_mix(accent, RGB_WHITE, 10));
    }
}

/* ---- the receiver on the volume keys ---- */

#define RCV_ICON_W 17

void receiver_level_text(char *out, size_t sz) {
    if (g_receiver.muted) snprintf(out, sz, "%s", tr(STR_MUTED));
    else if (g_receiver.level[0]) snprintf(out, sz, "%s", g_receiver.level);
    else if (g_receiver.percent != RF_RCV_NO_VOLUME) snprintf(out, sz, "%u%%", g_receiver.percent);
    else out[0] = '\0';
}

/* A speaker with up to two waves, or a cross when muted. 15 px wide, centred on cy. */
static void draw_speaker(int x, int cy, uint16_t ink) {
    fb_fill_rect(x, cy - 2, 3, 5, ink);
    for (int i = 0; i < 5; i++) fb_fill_rect(x + 3 + i, cy - 2 - i, 1, 5 + 2 * i, ink);
    if (g_receiver.muted) {
        for (int i = 0; i < 5; i++) {
            fb_fill_rect(x + 10 + i, cy - 2 + i, 1, 2, ink);
            fb_fill_rect(x + 10 + i, cy + 2 - i, 1, 2, ink);
        }
        return;
    }
    fb_fill_rect(x + 10, cy - 2, 1, 5, ink);
    if (g_receiver.percent != RF_RCV_NO_VOLUME && g_receiver.percent < 34) return;
    fb_fill_rect(x + 12, cy - 5, 1, 2, ink);
    fb_fill_rect(x + 13, cy - 3, 1, 7, ink);
    fb_fill_rect(x + 12, cy + 4, 1, 2, ink);
}

int receiver_level_width(const font_aa_t *font) {
    char level[24];
    receiver_level_text(level, sizeof(level));
    return level[0] ? RCV_ICON_W + 2 + fb_text_width_aa(level, font) : 0;
}

/* The level with its speaker, ending at right. Returns the width it took. */
int draw_receiver_level(int right, int cy, const font_aa_t *font) {
    char level[24];
    receiver_level_text(level, sizeof(level));
    if (!level[0]) return 0;
    int w = receiver_level_width(font);
    draw_speaker(right - w, cy, g_receiver.muted ? RGB_RED : RGB_TEAL);
    fb_draw_text_aa(right - w + RCV_ICON_W + 2, cy - font->height / 2, level,
                    g_receiver.muted ? RGB_RED : RGB_WHITE, font);
    return w;
}

/* The parts that are there, with a dot between them */
static void join_parts(char *out, size_t sz, const char *a, const char *b, const char *c) {
    const char *part[3] = { a, b, c };
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; i < 3; i++) {
        if (!part[i][0] || n >= sz) continue;
        n += (size_t)snprintf(out + n, sz - n, "%s%s", n ? " \xC2\xB7 " : "", part[i]);
    }
}

/* Mode, input and signal in one line. What does not fit goes in this order: the input, then the
 * signal; the mode stays, it is what the user can change. */
void receiver_detail_text(char *out, size_t sz, const font_aa_t *font, int max_w) {
    char all[96];
    const remote_receiver_t *r = &g_receiver;
    join_parts(all, sizeof(all), r->mode, r->input, r->signal);
    if (r->input[0] && (r->mode[0] || r->signal[0]) && fb_text_width_aa(all, font) > max_w)
        join_parts(all, sizeof(all), r->mode, r->signal, "");
    if (r->mode[0] && fb_text_width_aa(all, font) > max_w) snprintf(all, sizeof(all), "%s", r->mode);
    fb_fit_text_aa(out, sz, all, font, max_w);
}

/* The second line of a panel: "TV - PCM 2.0", the signal alone when both do not fit */
static void receiver_source_text(char *out, size_t sz, const font_aa_t *font, int max_w) {
    char all[64];
    join_parts(all, sizeof(all), g_receiver.input, g_receiver.signal, "");
    if (g_receiver.signal[0] && fb_text_width_aa(all, font) > max_w) snprintf(all, sizeof(all), "%s", g_receiver.signal);
    fb_fit_text_aa(out, sz, all, font, max_w);
}

static bool receiver_two_lines(void) {
    return g_receiver.mode[0] && (g_receiver.signal[0] || g_receiver.input[0]);
}

bool receiver_row_is(const char *device_id) {
    return g_receiver.shown && !strcmp(device_id, g_receiver.device_id);
}

/* The activities whose device reported something. The state arrives a moment after the page of a
 * started activity is drawn: its strip has its room from the first frame, so no key moves under
 * the finger. Kept in RAM; the first run after a restart of the remote learns it again. */
#define RCV_ROOMS 8
#define RCV_SETTLE_MS 3000 /* right after a switch the last activity's state may still be here */
typedef struct {
    char act[sizeof(g_active_activity_id)];
    char device_id[sizeof(g_receiver.device_id)];
    bool two_lines; /* never back to one while the remote runs: the page would move again */
} receiver_room_t;
static receiver_room_t s_rooms[RCV_ROOMS];

static receiver_room_t *receiver_room(const char *act_id) {
    for (int i = 0; act_id[0] && i < RCV_ROOMS; i++)
        if (!strcmp(s_rooms[i].act, act_id)) return &s_rooms[i];
    return NULL;
}

/* Each frame: notes the running activity's receiver. An activity that ran without one (its device
 * was changed or stopped reporting) loses its room when the next one starts. */
void receiver_track(void) {
    static char run[sizeof(g_active_activity_id)];
    static uint64_t since;
    static bool seen;
    static int next;
    uint64_t now = get_monotonic_ms();
    if (strcmp(run, g_active_activity_id) != 0) {
        receiver_room_t *old = receiver_room(run);
        if (old && !seen) old->act[0] = '\0';
        snprintf(run, sizeof(run), "%s", g_active_activity_id);
        since = now;
        seen = false;
    }
    if (!g_receiver.shown || !remote_activity_running() || now - since < RCV_SETTLE_MS) return;
    seen = true;
    receiver_room_t *r = receiver_room(run);
    if (!r) {
        r = &s_rooms[next];
        next = (next + 1) % RCV_ROOMS;
        memset(r, 0, sizeof(*r));
        snprintf(r->act, sizeof(r->act), "%s", run);
    }
    snprintf(r->device_id, sizeof(r->device_id), "%s", g_receiver.device_id);
    r->two_lines |= receiver_two_lines();
}

/* The room the strip takes, before its state is there too. The device's own row carries the state
 * on the activity card, so only a page without that row needs a strip; the docked media bar takes
 * the values in. */
int receiver_strip_h(void) {
    ui_view_t view = ui_render_view();
    if ((view != VIEW_DEVICES && view != VIEW_NUMPAD) || !remote_activity_running()) return 0;
    if (np_active()) return 0; /* the media card or the dock has the values */
    const receiver_room_t *room = receiver_room(g_active_activity_id);
    if (!g_receiver.shown && !room) return 0;
    if (view == VIEW_DEVICES && get_active_btn_count(RF_CTYPE_SCREEN_BTN) <= 0) {
        const char *dev = g_receiver.shown ? g_receiver.device_id : room->device_id;
        const rf_activity_t *act = rf_activity_by_id(g_active_activity_id);
        for (int i = 0; act && i < act->dev_count && i < HERO_DEVICE_ROWS; i++)
            if (act->devs[i] < g_rf_device_count && !strcmp(g_rf_devices[act->devs[i]].id, dev)) return 0;
    }
    bool two = (g_receiver.shown && receiver_two_lines()) || (room && room->two_lines);
    return two ? dock_h() : rcv_small_font()->height + 13 + 6;
}

/* The rounded panel of the media card, the dock and the receiver's page */
void ui_panel(int x, int y, int w, int h, bool pressed) {
    uint16_t fill = pressed ? RGB_CARD_SEL : RGB_CARD;
    fb_round(x, y, w, h, 10, RGB_CARD_BORDER, RGB_CARD_BORDER);
    fb_round(x + 1, y + 1, w - 2, h - 2, 9, fill, fill);
}

/* How loud, in the device's own words, over a thin meter; at the other end the sound mode over
 * the input and the signal. The same block closes the media card, docks below the keys and opens
 * the receiver's page, so the values always sit in the same corners. */
void draw_receiver_sound(int x, int y, int w, int h) {
    const font_aa_t *f = rcv_small_font();
    bool two = receiver_two_lines() && h >= 2 * f->height + 2;
    bool meter = g_receiver.percent != RF_RCV_NO_VOLUME && h >= f->height + 12;
    const font_aa_t *lf = f;
    if (two && g_font_title.height + (meter ? 5 : 0) <= h) lf = &g_font_title;
    else if (two && g_theme.font_title_base && g_theme.font_title_base->height + (meter ? 5 : 0) <= h) lf = g_theme.font_title_base;
    int lw = receiver_level_width(lf);
    int block = lf->height + (meter ? 5 : 0), top = y + (h - block) / 2;
    if (lw) draw_receiver_level(x + lw, top + lf->height / 2, lf);
    if (lw && meter) {
        uint16_t track = fb_mix(RGB_CARD, RGB_TEXT_MUTED, 9);
        int my = top + lf->height + 2, fill = g_receiver.muted ? 0 : lw * g_receiver.percent / 100;
        fb_round(x, my, lw, 3, 1, track, track);
        if (fill > 2) fb_round(x, my, fill, 3, 1, RGB_TEAL, RGB_TEAL);
    }
    int right = x + w, room = w - (lw ? lw + 10 : 0);
    char fit[96];
    if (two) {
        int ty = y + (h - 2 * f->height) / 2;
        fb_fit_text_aa(fit, sizeof(fit), g_receiver.mode, f, room);
        fb_draw_text_aa(right - fb_text_width_aa(fit, f), ty, fit, RGB_WHITE, f);
        receiver_source_text(fit, sizeof(fit), f, room);
        fb_draw_text_aa(right - fb_text_width_aa(fit, f), ty + f->height, fit, RGB_TEXT_MUTED, f);
    } else {
        receiver_detail_text(fit, sizeof(fit), f, room);
        fb_draw_text_aa(right - fb_text_width_aa(fit, f), y + (h - f->height) / 2, fit, RGB_TEXT_MUTED, f);
    }
}

static void draw_receiver_panel(int y, int h) {
    ui_panel(8, y, FB_WIDTH - 16, h, false);
    draw_receiver_sound(19, y + 1, FB_WIDTH - 38, h - 3);
}

/* What plays and how it sounds, in one dock below the keys: the title and the programme, then the
 * level over the sound mode. The progress runs along the lower rim. */
void render_now_playing_bar(void) {
    int bh = now_playing_bar_h();
    if (bh <= 0) return;

    bool is_light = (g_theme.pal.bg > 0x7FFF);
    uint16_t accent = (g_now_playing.state == RF_NP_PLAYING) ? RGB_TEAL :
                      (g_now_playing.state == RF_NP_PAUSED)  ? RGB_YELLOW : RGB_TEXT_MUTED;
    uint16_t track_col = is_light ? fb_mix(RGB_BG, RGB_TEXT_MUTED, 8) : fb_mix(RGB_BG, RGB_WHITE, 5);
    uint16_t glyph_col = is_light ? RGB_CARD : RGB_BLACK;
    int x = 8, w = FB_WIDTH - 16, h = bh - 6, y = dock_top();

    fb_clip_reset();
    ui_panel(x, y, w, h, ui_pressed(x, y, w, h));

    const font_aa_t *f = rcv_small_font();
    uint32_t dur = g_now_playing.duration_s;
    int inner = h - (dur > 0 ? 6 : 2), ty = y + 1 + (inner - 2 * f->height) / 2;
    int left = x + 10, right = x + w - 11;

    /* The level over the sound mode, behind a hairline; either one alone sits in the middle */
    int lw = g_receiver.shown ? receiver_level_width(f) : 0;
    if (lw || (g_receiver.shown && g_receiver.mode[0])) {
        char mode[32] = "";
        int cell = lw, most = w * 2 / 5, mid = y + 1 + (inner - f->height) / 2;
        if (g_receiver.mode[0]) {
            fb_fit_text_aa(mode, sizeof(mode), g_receiver.mode, f, most);
            int mw = fb_text_width_aa(mode, f);
            if (mw > cell) cell = mw;
        }
        draw_receiver_level(right, (mode[0] ? ty : mid) + f->height / 2, f);
        if (mode[0]) fb_draw_text_aa(right - fb_text_width_aa(mode, f), lw ? ty + f->height : mid, mode, RGB_TEXT_MUTED, f);
        right -= cell + 8;
        fb_fill_rect(right, ty + 3, 1, 2 * f->height - 6, fb_mix(RGB_CARD_BORDER, RGB_TEXT_MUTED, 8));
        right -= 8;
    }

    int bsz = 18, cy = y + 1 + inner / 2;
    fb_round(left, cy - bsz / 2, bsz, bsz, bsz / 2, fb_mix(accent, RGB_WHITE, 5), accent);
    np_draw_glyph(left + bsz / 2, cy, 12, g_now_playing.state, glyph_col);
    left += bsz + 8;

    char sub[128], fit[64];
    np_build_subtitle(sub, sizeof(sub), true);
    /* The programme matters more than the app it plays in */
    if (g_now_playing.artist[0] && fb_text_width_aa(sub, f) > right - left) np_build_subtitle(sub, sizeof(sub), false);
    int title_y = sub[0] ? ty : y + 1 + (inner - f->height) / 2;
    fb_fit_text_aa(fit, sizeof(fit), g_now_playing.title, f, right - left);
    fb_draw_text_aa(left, title_y, fit, RGB_WHITE, f);
    if (sub[0]) {
        fb_fit_text_aa(fit, sizeof(fit), sub, f, right - left);
        fb_draw_text_aa(left, ty + f->height, fit, RGB_TEXT_MUTED, f);
    }
    if (dur > 0) np_draw_progress(x + 12, y + h - 5, w - 24, 2, np_live_elapsed(), dur, accent, track_col);
}

bool now_playing_bar_hit(int x, int y) {
    int h = now_playing_bar_h(), top = dock_top();
    return h > 0 && x >= 8 && x < FB_WIDTH - 8 && y >= top && y < top + h - 6;
}

void render_receiver_strip(void) {
    int h = receiver_strip_h();
    if (!h || !g_receiver.shown) return;
    fb_clip_reset();
    draw_receiver_panel(dock_top(), h - 6);
}

bool receiver_strip_hit(int x, int y) {
    int h = receiver_strip_h(), top = dock_top();
    return h > 0 && g_receiver.shown && x >= 8 && x < FB_WIDTH - 8 && y >= top && y < top + h - 6;
}

/* The receiver's own page opens with its state, above the commands that change it */
static int receiver_page_h(void) {
    if (g_browse_dev < 0 || g_browse_dev >= g_rf_device_count || !receiver_row_is(g_rf_devices[g_browse_dev].id)) return 0;
    return dock_h();
}

void render_devices_screen(void) {
    int total = get_active_btn_count(RF_CTYPE_SCREEN_BTN);

    if (total <= 0) {
        if (render_activity_hero()) {
            render_receiver_strip();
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
    render_receiver_strip();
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
    return g_browse_dev >= 0 ? SETTINGS_LIST_Y + receiver_page_h() : UI_CONTENT_Y;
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

/* A pending "Press again to confirm" belongs to the entry that asked: once the selection moves,
 * another entry is sent, or the page is left, OK no longer sends it */
static void device_confirm_drop(void) {
    if (g_confirm_pending_btn_ctype != 0xFE) return;
    g_confirm_pending_btn_ctype = 0;
    g_confirm_pending_btn_idx = -1;
    g_confirm_pending_btn_deadline_ms = 0;
    show_notice(NULL, 0);
}

void open_device_browser(void) {
    ui_clear_activity_confirm();
    device_confirm_drop(); /* every way back to a device page comes through here or below */
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = -1;
    g_browse_sel = 0;
    s_card_view = -1;
    s_parent_scroll = 0;
}

void open_device_from_card(int dev) {
    if (dev < 0 || dev >= g_rf_device_count) return;
    device_confirm_drop();
    s_card_view = (int)g_current_view;
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = dev;
    g_browse_sel = 0;
}

/* From a device back to the card it was opened from, or to the device list */
void device_browser_back(void) {
    device_confirm_drop();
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
    device_confirm_drop();
}

static void device_browser_send_cmd(int n, uint8_t dev_flags) {
    if (g_browse_dev < 0 || g_browse_dev >= g_rf_device_count) return;
    const rf_dev_cmd_t *c = browser_cmd(n);
    if (!c || g_rf_fd < 0) return;
    device_confirm_drop(); /* a tap, hold or OK that sends: no earlier question stays open */
    uint8_t payload[25] = {0};
    memcpy(payload, g_rf_devices[g_browse_dev].id, strnlen(g_rf_devices[g_browse_dev].id, 4));
    payload[4] = c->cmd_idx;
    memcpy(&payload[5], c->name, strnlen(c->name, 20));
    int ir_value = (dev_flags & RF_DEV_CMD_FLAG_PRESS) ? 1 : (dev_flags & RF_DEV_CMD_FLAG_HOLD) ? 2 :
                   (dev_flags & RF_DEV_CMD_FLAG_RELEASE) ? 0 : -1;
    dev_flags |= remote_ir_device_cmd(g_rf_devices[g_browse_dev].id, c->cmd_idx, ir_value);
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
    const rf_dev_cmd_t *c = browser_cmd(n);
    if (c && (c->flags & RF_BTN_FLAG_CONFIRM)) {
        uint64_t now = get_monotonic_ms();
        int key = (g_browse_dev << 8) | n;
        if (g_confirm_pending_btn_ctype == 0xFE &&
            g_confirm_pending_btn_idx == key &&
            now < g_confirm_pending_btn_deadline_ms) {
            g_confirm_pending_btn_ctype = 0;
            g_confirm_pending_btn_idx = -1;
            g_confirm_pending_btn_deadline_ms = 0;
            show_notice(NULL, 0);
        } else {
            g_confirm_pending_btn_ctype = 0xFE;
            g_confirm_pending_btn_idx = key;
            g_confirm_pending_btn_deadline_ms = now + 4000;
            show_notice(tr(STR_PRESS_AGAIN_TO_CONFIRM), 3000);
            g_screen_dirty = true;
            return;
        }
    }
    device_browser_send_cmd(n, 0);
}

/* OK confirms a device-page entry that asks "Press again to confirm": true when one was pending
 * (and is now sent), whatever the Physical Nav and touch settings (docs/REMOTE.md, Confirm) */
bool device_browser_ok_confirm(void) {
    if (g_current_view != VIEW_DEVICE_BROWSER || g_browse_dev < 0) return false;
    if (g_confirm_pending_btn_ctype != 0xFE || g_confirm_pending_btn_idx < 0) return false;
    if (get_monotonic_ms() >= g_confirm_pending_btn_deadline_ms) return false;
    if ((g_confirm_pending_btn_idx >> 8) != g_browse_dev) return false;
    device_browser_activate(g_confirm_pending_btn_idx & 0xFF);
    return true;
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
    if (receiver_page_h()) draw_receiver_panel(SETTINGS_LIST_Y, receiver_page_h() - 6);
    int total = browser_item_count();
    if (!total) {
        ui_label(14, browser_list_y() + 10, FB_WIDTH - 28, 46, tr(STR_CONFIGURE_IN_WEBUI),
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
        uint64_t now = get_monotonic_ms();
        bool confirming = c && (c->flags & RF_BTN_FLAG_CONFIRM) &&
                          g_confirm_pending_btn_ctype == 0xFE &&
                          g_confirm_pending_btn_idx == ((g_browse_dev << 8) | idx) &&
                          now < g_confirm_pending_btn_deadline_ms;
        char command_label[23] = {0};
        char label[RF_NAME_SIZE + 16] = {0};
        if (confirming) {
            snprintf(label, sizeof(label), "%s", tr(STR_CONFIRM_QUESTION));
        } else if (c) {
            remote_command_display_copy(command_label, sizeof(command_label), c->name);
            browser_label(command_label, label, sizeof(label));
        }
        uint16_t text_col = confirming ? RGB_YELLOW : RGB_WHITE;
        char dev_icon_path[128] = {0};
        ui_cell(BROWSER_X, y, width, card_h, is_sel || is_held || confirming, pressed);
        if (is_held) ui_draw_hold_feedback(BROWSER_X, y, width, card_h, hold_pulse);
        bool has_icon = c && (resolve_button_icon_id(c->icon_id, dev_icon_path, sizeof(dev_icon_path)) ||
                              resolve_button_icon(NULL, c->name, dev_icon_path, sizeof(dev_icon_path)));
        bool icon_only = !confirming && has_icon && (c->flags & RF_BTN_FLAG_ICON_ONLY) != 0;
        int icon_size = 20;
        if (icon_only && blit_png_file(BROWSER_X + (width - icon_size) / 2, y + (card_h - icon_size) / 2, icon_size, icon_size, dev_icon_path)) {
            continue;
        }
        /* An icon must never displace a command name. */
        int tw = fb_text_width_aa(label, &g_font_main);
        int block = tw + icon_size + 6;
        int bx = BROWSER_X + (width - block) / 2;
        bool rtl = label_is_rtl(label);
        if (!confirming && block <= width - 12 && has_icon &&
            blit_png_file(rtl ? bx + tw + 6 : bx, y + (card_h - icon_size) / 2, icon_size, icon_size, dev_icon_path)) {
            fb_draw_text_aa(rtl ? bx : bx + icon_size + 6, y + (card_h - g_font_main.height) / 2, label, text_col, &g_font_main);
        } else {
            ui_label(BROWSER_X + 6, y, width - 12, card_h, label, &g_font_main, text_col, true);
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
