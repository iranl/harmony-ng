#include "remote_ir.h"
#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_config.h"
#include "remote_rf.h"
#include "remote_input.h"
#include "remote_ui_scroll.h"
#include "remote_command_text.h"
#include "remote_ha.h"
#include "remote_plugin_app.h"
#include "remote_theme.h"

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

/* Height of a third-width button (screen button or favorite) that is h px tall with Row Height
 * Normal: above Normal it is a tile at least as tall as it is wide */
int ui_tile_h(int w, int h) {
    if (g_row_size == ROW_SIZE_NORMAL || g_theme.footer_navigation) return h;
    int tall = w + ui_row_size_extra();
    return tall > h ? tall : h;
}

/* A tile's icon with the caption below it; false when the icon cannot be drawn */
bool ui_draw_tile(int x, int y, int w, int h, const char *icon, const char *caption, uint16_t colour) {
    int size = h / 2 > 40 ? 40 : h / 2;
    if (!blit_png_file(x + (w - size) / 2, y + 4, size, size, icon)) return false;
    ui_label(x + 2, y + size + 4, w - 4, h - size - 5, caption, &g_font_main, colour, true);
    return true;
}

static int compute_screen_btn_rects(screen_btn_rect_t *rects, int max, int *out_total_h) {
    int total = get_active_btn_count(RF_CTYPE_SCREEN_BTN);
    int row_h = ui_screen_btn_row_h();
    const int gap = 6;
    const int avail_w = FB_WIDTH - 20; /* 8 px left, 12 px right (clears scrollbar) */
    int cur_x = 8, cur_y = UI_CONTENT_Y, line_h = 0;
    bool row_has = false;
    int written = 0;

    for (int i = 0; i < total; i++) {
        uint8_t w_enum = RF_BTN_WIDTH_FULL;
        get_active_btn_item(RF_CTYPE_SCREEN_BTN, i, NULL, 0, NULL, NULL, NULL, 0, NULL, &w_enum, NULL, NULL);
        int bw = avail_w;
        if (w_enum == RF_BTN_WIDTH_HALF) bw = (avail_w - gap) / 2;
        else if (w_enum == RF_BTN_WIDTH_THIRD) bw = (avail_w - 2 * gap) / 3;
        int bh = w_enum == RF_BTN_WIDTH_THIRD ? ui_tile_h(bw, row_h) : row_h;

        if (row_has && (w_enum == RF_BTN_WIDTH_FULL || cur_x + bw > 8 + avail_w + 1)) {
            cur_x = 8;
            cur_y += line_h + gap;
            line_h = 0;
            row_has = false;
        }
        if (bh > line_h) line_h = bh;
        if (rects && written < max) {
            rects[written] = (screen_btn_rect_t){ cur_x, cur_y, bw, bh, w_enum };
        }
        written++;
        cur_x += bw + gap;
        row_has = true;
        if (w_enum == RF_BTN_WIDTH_FULL) {
            cur_x = 8;
            cur_y += line_h + gap;
            line_h = 0;
            row_has = false;
        }
    }
    if (row_has) cur_y += line_h + gap;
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

/* The top of the row of screen buttons nearest to px, both from the top of the first row */
int screen_btns_nearest_row(int px) {
    screen_btn_rect_t rects[MAX_RF_BUTTONS];
    int n = compute_screen_btn_rects(rects, MAX_RF_BUTTONS, NULL), best = 0;
    for (int i = 0; i < n && i < MAX_RF_BUTTONS; i++) {
        int top = rects[i].y - UI_CONTENT_Y;
        if (abs(top - px) <= abs(best - px)) best = top;
    }
    return best;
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
static void ha_group_opened(void);

static struct {
    bool pending;
    bool hold_sent;
    bool dead; /* another screen came up under the finger: the rest of the touch does nothing */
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

/* Another screen lies over the page with the buttons, or its tables are being replaced */
static bool page_covered(void) {
    return g_menu_open || ui_help_active() || ui_sleep_active() || g_link_panel_open || g_key_hint_pending ||
           g_charging_page_until_ms || g_is_syncing_config || g_is_switching_activity || g_is_ota_updating ||
           ui_apps_active() || remote_plugin_app_foreground();
}

void screen_btn_touch_down(int x, int y, uint64_t now_ms) {
    s_touch_btn.pending = false;
    s_touch_btn.hold_sent = false;
    s_touch_btn.dead = false;
    s_touch_btn.is_browser = false;
    s_touch_btn.ui_idx = -1;
    s_touch_btn.pulse = 0;
    if (page_covered() || y < UI_CONTENT_Y || y >= FB_HEIGHT) return;
    if (g_current_view == VIEW_DEVICE_BROWSER) {
        if (g_browse_dev < 0) return;
        int idx = list_item_at(x, y);
        if (idx < 0) return;
        const rf_dev_cmd_t *c = browser_cmd(idx);
        if (!c || (c->flags & RF_BTN_FLAG_CONFIRM)) return;
        /* A Home Assistant slider or select takes a tap (device_browser_activate_at), not a
         * hold; nothing of a Home Assistant device while its bridge is away (5.3) */
        if (remote_ha_is_device(g_browse_dev)) {
            uint8_t kind = remote_ha_kind(g_browse_dev, c->cmd_idx);
            if (remote_ha_away() || (kind != RF_HA_KIND_BUTTON && kind != RF_HA_KIND_SWITCH)) return;
        }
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

/* A button held longer than this no longer keeps the screen on, as a swipe (remote_ui_gestures.c):
 * something lying on the glass does not empty the battery */
#define SCREEN_BTN_AWAKE_MAX_MS (60 * 1000)

bool screen_btn_keeps_awake(void) {
    return screen_btn_held() && ms_since(get_monotonic_ms(), s_touch_btn.down_ms) <= SCREEN_BTN_AWAKE_MAX_MS;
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
    if (page_covered()) {
        /* A press not sent yet stays unsent, a held button is released now. The lift is no tap,
         * neither on that screen nor, when it has gone by then, on the button. */
        screen_btn_touch_up();
        s_touch_btn.dead = true;
        return;
    }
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
    if (s_touch_btn.dead) {
        s_touch_btn.dead = false;
        return true;
    }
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
        /* The level goes where a full-width row has nothing else at its right edge: no icon (flat
         * and glass rows) and no chevron (the selected row) */
        bool icon_right = (g_theme.flat_rows || g_theme.glass_rows) && has_btn_icon;
        uint8_t ui_level = RF_UI_LEVEL_NONE;
        uint8_t ui_state = get_active_btn_ui_state(RF_CTYPE_SCREEN_BTN, idx, &ui_level);
        int mark_w = confirming ? 0 : ui_draw_state_mark(x, y, w, h, ui_state, ui_level,
                         w_enum == RF_BTN_WIDTH_FULL && !icon_only && !is_sel && !icon_right && !rtl);
        const font_aa_t *f = &g_font_main;
        uint16_t text_col = confirming ? RGB_YELLOW : RGB_WHITE;

        if((g_theme.flat_rows || g_theme.glass_rows) && w_enum==RF_BTN_WIDTH_FULL && !icon_only) {
            char fit[64];
            int pad = g_theme.glass_rows ? 10 : 0;
            if (!confirming && has_btn_icon)
                blit_png_file(x + w - 28 - pad, y + (h - 22) / 2, 22, 22, btn_icon_path);
            fb_draw_text_aa(x+5+pad,y+(h-g_font_title.height)/2,
                fb_fit_text_aa(fit,sizeof(fit),disp,&g_font_title,w-40-2*pad-(icon_right ? 0 : mark_w)),confirming?RGB_YELLOW:RGB_WHITE,&g_font_title);
            continue;
        }
        if (!confirming && icon_only && has_btn_icon) {
            int isz = h - 12;
            int max_isz = h >= w ? 48 : 28;
            if (isz > max_isz) isz = max_isz;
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
            if (h >= w && !confirming && has_btn_icon && ui_draw_tile(x, y, w, h, btn_icon_path, caption, text_col)) continue;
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
            int max_tw = (x + w - 8) - tx - mark_w;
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
    render_gestures_pull_handle(); /* below the last row: the list ends GESTURE_PULL_H above the edge */
}

/* Home Assistant devices (docs/HARMONY_RF_PROTOCOL.md 5.3, discussion #351): the device list has
 * one "Home Assistant" row after the other devices; in it the groups, by the device's group (its
 * domain) or, as an option, by its area, then a row that switches between the two; in a group its
 * devices. A push without Home Assistant devices leaves the list as it was. */
static const char *ha_key(int dev) {
    const char *k = g_ha_group_by_area ? remote_ha_area(dev) : remote_ha_group(dev);
    return k ? k : "";
}

/* The first device of each group, in the order the Hub sent the devices */
static int ha_groups(int *first, int max) {
    int n = 0;
    for (int d = 0; d < g_rf_device_count; d++) {
        if (!remote_ha_is_device(d)) continue;
        int g = 0;
        while (g < n && strcmp(ha_key(first[g]), ha_key(d)) != 0) g++;
        if (g == n && n < max) first[n++] = d;
    }
    return n;
}

static int ha_group_first(int group) {
    int first[MAX_RF_DEVICES];
    int n = ha_groups(first, MAX_RF_DEVICES);
    return group >= 0 && group < n ? first[group] : -1;
}

/* Rows of the device list at a level (as g_browse_ha; at 2 the devices of group); a row's device,
 * or -1 for the Home Assistant row, a group or the switch. The level is an argument: a swipe
 * preview draws another one than the page shown, whose g_browse_* other threads read. */
static int devlist_rows(int level, int group, int *devs, int max) {
    int n = 0;
    if (level == 1) {
        int first[MAX_RF_DEVICES];
        int groups = ha_groups(first, MAX_RF_DEVICES);
        for (int g = 0; g < groups + 1 && n < max; g++) devs[n++] = -1;
        return n;
    }
    if (level == 2) {
        int f = ha_group_first(group);
        for (int d = 0; f >= 0 && d < g_rf_device_count && n < max; d++)
            if (remote_ha_is_device(d) && strcmp(ha_key(d), ha_key(f)) == 0) devs[n++] = d;
        return n;
    }
    bool any_ha = false;
    for (int d = 0; d < g_rf_device_count; d++) {
        if (remote_ha_is_device(d)) any_ha = true;
        else if (n < max) devs[n++] = d;
    }
    if (any_ha && n < max) devs[n++] = -1;
    return n;
}

static int devlist_dev(int row) {
    int devs[MAX_RF_DEVICES + 1];
    int n = devlist_rows(g_browse_ha, g_browse_ha_group, devs, MAX_RF_DEVICES + 1);
    return row >= 0 && row < n ? devs[row] : -1;
}

static int devlist_row_of(int level, int dev) {
    int devs[MAX_RF_DEVICES + 1];
    int n = devlist_rows(level, g_browse_ha_group, devs, MAX_RF_DEVICES + 1);
    for (int i = 0; i < n; i++) if (devs[i] == dev) return i;
    return 0;
}

/* The device list's rows (the first level, as a swipe preview draws it) */
int device_list_count(void) {
    int devs[MAX_RF_DEVICES + 1];
    return devlist_rows(0, 0, devs, MAX_RF_DEVICES + 1);
}

/* The options of a Home Assistant select, one level below its device's page: the select's command
 * index, or -1. Its device and name are kept too: a push may move the indexes. */
static int s_opt_cmd = -1;
static char s_opt_dev[sizeof(((rf_device_t *)0)->id)];
static char s_opt_name[sizeof(((rf_dev_cmd_t *)0)->name)];
static int s_page_scroll; /* the device page's scroll under the options */

int browser_options_cmd(void) {
    return g_browse_dev >= 0 ? s_opt_cmd : -1;
}

/* The select whose options are shown; NULL when the page no longer has it */
static const rf_dev_cmd_t *options_select(void) {
    int cmd = browser_options_cmd();
    if (cmd < 0 || g_browse_dev >= g_rf_device_count || strcmp(g_rf_devices[g_browse_dev].id, s_opt_dev) != 0) return NULL;
    for (int i = 0; i < g_rf_dev_cmd_count; i++) {
        const rf_dev_cmd_t *c = &g_rf_dev_cmds[i];
        if (c->dev_idx == g_browse_dev && c->cmd_idx == cmd)
            return strcmp(c->name, s_opt_name) == 0 && remote_ha_kind(g_browse_dev, cmd) == RF_HA_KIND_SELECT ? c : NULL;
    }
    return NULL;
}

/* A list below a heading: a device's commands, the options of one of its selects, or a level of
 * the Home Assistant devices */
bool device_browser_in_sub(void) {
    return g_browse_dev >= 0 || g_browse_ha > 0;
}

/* The scroll key of the list shown (remote_ui_scroll.c): one per device and per level */
int browser_geom_key(void) {
    if (browser_options_cmd() >= 0) return 700 + browser_options_cmd();
    if (g_browse_dev >= 0) return 10 + g_browse_dev;
    return 400 + g_browse_ha * 64 + (g_browse_ha == 2 ? g_browse_ha_group : 0);
}

static bool ha_is_slider(const rf_dev_cmd_t *c) {
    return remote_ha_is_device(g_browse_dev) && remote_ha_kind(g_browse_dev, c->cmd_idx) == RF_HA_KIND_SLIDER;
}

/* The command at row n of the browsed device's page. A Home Assistant slider takes two rows, one
 * tall card: room for its label over the track, and a drag that ends low does not land on the next
 * command; *lower is set on its second row. A Home Assistant page with an order chosen on the Hub
 * keeps it; any other shows its sliders first, so the one control that needs room is never the row
 * cut off at the bottom. The order is this remote's only, the Hub's command indexes stay as they are. */
static const rf_dev_cmd_t *page_row(int n, bool *lower) {
    bool sliders_first = remote_ha_is_device(g_browse_dev) && !remote_ha_own_order(g_browse_dev);
    *lower = false;
    if (n < 0) return NULL;
    for (int pass = sliders_first ? 0 : 1; pass < 2; pass++) {
        for (int i = 0; i < g_rf_dev_cmd_count; i++) {
            const rf_dev_cmd_t *c = &g_rf_dev_cmds[i];
            if (c->dev_idx != g_browse_dev) continue;
            bool slider = ha_is_slider(c);
            if (sliders_first && slider != (pass == 0)) continue;
            *lower = slider && n == 1;
            if (n == 0 || *lower) return c;
            n -= slider ? 2 : 1;
        }
    }
    return NULL;
}

/* Row n is the second one of a slider */
static bool ha_gap_row(int n) {
    bool lower;
    page_row(n, &lower);
    return lower;
}

/* The browsed device's n-th command row; NULL for the lower half of a slider's card */
static const rf_dev_cmd_t *page_cmd(int n) {
    bool lower;
    const rf_dev_cmd_t *c = page_row(n, &lower);
    return lower ? NULL : c;
}

static int page_row_span(int n) {
    const rf_dev_cmd_t *c = page_cmd(n);
    return c && ha_is_slider(c) ? 2 : 1;
}

int browser_row_span(int n) {
    return browser_options_cmd() >= 0 ? 1 : page_row_span(n);
}

/* The browsed device's own rows, also while the options of one of its selects are shown */
static int page_item_count(void) {
    int n = 0;
    for (int i = 0; i < g_rf_dev_cmd_count; i++) {
        if (g_rf_dev_cmds[i].dev_idx == g_browse_dev) n += ha_is_slider(&g_rf_dev_cmds[i]) ? 2 : 1;
    }
    return n;
}

int browser_item_count(void) {
    if (g_browse_dev < 0) {
        int devs[MAX_RF_DEVICES + 1];
        return devlist_rows(g_browse_ha, g_browse_ha_group, devs, MAX_RF_DEVICES + 1);
    }
    if (browser_options_cmd() < 0) return page_item_count();
    return options_select() ? remote_ha_option_count(g_browse_dev, browser_options_cmd()) : 0;
}

const rf_dev_cmd_t *browser_cmd(int n) {
    return browser_options_cmd() >= 0 ? NULL : page_cmd(n);
}

/* Fit whole command rows between the back heading and the bottom edge. */
int browser_row_height(void) {
    int h = ui_list_row_h();
    if (!device_browser_in_sub()) return h;
    int available = FB_HEIGHT - SETTINGS_LIST_Y - 6 + LIST_ROW_GAP;
    int rows = available / (h + LIST_ROW_GAP);
    return rows > 0 ? available / rows - LIST_ROW_GAP : h;
}

int browser_page_size(void) {
    int p = ui_list_page_size();
    return device_browser_in_sub() ? (p > 1 ? p - 1 : 1) : p;
}

/* Room between the back heading and a slider in the page's first row: a touch meant for Back that
 * lands low falls on no row */
#define HA_SLIDER_TOP_GAP 16

static int page_list_y(void) {
    return SETTINGS_LIST_Y + (page_row_span(0) > 1 ? HA_SLIDER_TOP_GAP : 0);
}

int browser_list_y(void) {
    if (!device_browser_in_sub()) return UI_CONTENT_Y;
    return browser_options_cmd() >= 0 ? SETTINGS_LIST_Y : page_list_y();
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
static int s_top_scroll; /* the device list's scroll under the Home Assistant levels */

ui_view_t device_browser_parent(void) {
    return s_card_view >= 0 && browser_options_cmd() < 0 ? (ui_view_t)s_card_view : VIEW_DEVICE_BROWSER;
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

/* The value of a Home Assistant slider or select that waits for its second press, -1: none */
static long s_confirm_value = -1;
static uint32_t s_confirm_sync; /* the push the question was asked after: another may change what the value means */

/* Row n of the device page, or of the options of one of its selects, asks "Confirm?" now */
static bool device_confirm_pending(int n) {
    return g_confirm_pending_btn_ctype == 0xFE && g_confirm_pending_btn_idx == ((g_browse_dev << 8) | n) &&
           s_confirm_sync == (uint32_t)g_sync_start_ms && get_monotonic_ms() < g_confirm_pending_btn_deadline_ms;
}

/* Row n asks "Confirm?" for 4 s, with the value it waits to send */
static void device_confirm_ask(int n, long value) {
    s_confirm_value = value;
    s_confirm_sync = (uint32_t)g_sync_start_ms;
    g_confirm_pending_btn_ctype = 0xFE;
    g_confirm_pending_btn_idx = (g_browse_dev << 8) | n;
    g_confirm_pending_btn_deadline_ms = get_monotonic_ms() + 4000;
    g_screen_dirty = true;
}

/* A press of a Confirm entry: true when it is the second one, else the row asks */
static bool device_confirm_pass(int n, long value) {
    if (device_confirm_pending(n)) {
        device_confirm_drop();
        return true;
    }
    device_confirm_ask(n, value);
    show_notice(tr(STR_PRESS_AGAIN_TO_CONFIRM), 3000);
    return false;
}

void open_device_browser(void) {
    ui_clear_activity_confirm();
    device_confirm_drop(); /* every way back to a device page comes through here or below */
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = -1;
    g_browse_sel = 0;
    g_browse_ha = 0;
    s_opt_cmd = -1;
    s_card_view = -1;
    s_parent_scroll = 0;
}

/* The options of a select of the device page, the one it shows selected for the keys */
static void options_open(const rf_dev_cmd_t *c) {
    device_confirm_drop(); /* OK confirms a row of the device page, not of this list */
    int shown = remote_ha_key_base(g_browse_dev, c->cmd_idx);
    s_page_scroll = list_scroll_offset();
    g_browse_sel = shown >= 0 && shown < remote_ha_option_count(g_browse_dev, c->cmd_idx) ? shown : 0;
    snprintf(s_opt_dev, sizeof(s_opt_dev), "%s", g_rf_devices[g_browse_dev].id);
    snprintf(s_opt_name, sizeof(s_opt_name), "%s", c->name);
    s_opt_cmd = c->cmd_idx;
    /* the option shown is a whole row, also where a screen is not a number of whole rows */
    list_geom_t g;
    if (!list_geometry(&g)) return;
    int top = g.sel * g.row_pitch, scroll = list_scroll_offset();
    if (top < scroll || top + g.row_pitch - LIST_ROW_GAP > scroll + g.view_h) list_scroll_to(top - g.row_pitch);
}

/* The row of the device page the options were opened from */
static int options_page_row(void) {
    int n = page_item_count();
    for (int i = 0; i < n; i++) {
        const rf_dev_cmd_t *c = page_cmd(i);
        if (c && c->cmd_idx == s_opt_cmd) return i;
    }
    return 0;
}

static void options_close(void) {
    g_browse_sel = options_page_row();
    s_opt_cmd = -1;
    list_scroll_to(s_page_scroll);
}

void open_device_from_card(int dev) {
    if (dev < 0 || dev >= g_rf_device_count) return;
    device_confirm_drop();
    s_card_view = (int)g_current_view;
    s_opt_cmd = -1;
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = dev;
    g_browse_sel = 0;
    g_browse_ha = 0;
}

/* From a select's options back to its device; from a device to the card it was opened from, or to
 * the list it was opened from; from a Home Assistant group to the groups, from those to the device
 * list */
void device_browser_back(void) {
    device_confirm_drop();
    if (browser_options_cmd() >= 0) {
        options_close();
    } else if (g_browse_dev >= 0 && s_card_view >= 0) {
        g_current_view = (ui_view_t)s_card_view;
        g_browse_dev = -1;
        s_card_view = -1;
    } else if (g_browse_dev >= 0) {
        int dev = g_browse_dev;
        g_browse_dev = -1;
        g_browse_sel = devlist_row_of(g_browse_ha, dev);
        list_scroll_to(s_parent_scroll);
    } else if (g_browse_ha == 2) {
        g_browse_ha = 1;
        g_browse_sel = g_browse_ha_group;
    } else if (g_browse_ha == 1) {
        g_browse_ha = 0;
        g_browse_sel = devlist_row_of(0, -1);
        list_scroll_to(s_top_scroll);
    }
}

/* The device list's row under the page shown: the device's, or the Home Assistant row */
int device_list_parent_row(void) {
    return devlist_row_of(0, g_browse_ha > 0 ? -1 : g_browse_dev);
}

int device_list_parent_scroll(void) {
    return g_browse_ha > 0 ? s_top_scroll : s_parent_scroll;
}

void device_browser_move(int delta) {
    int n = browser_item_count();
    device_confirm_drop();
    if (n <= 0) return;
    g_browse_sel = ((g_browse_sel + delta) % n + n) % n;
    /* the keys step over the lower half of a Home Assistant slider's card */
    if (g_browse_dev >= 0 && browser_options_cmd() < 0 && ha_gap_row(g_browse_sel))
        g_browse_sel = ((g_browse_sel + (delta < 0 ? -1 : 1)) % n + n) % n;
}

static void device_browser_send_cmd(int n, uint8_t dev_flags) {
    if (g_browse_dev < 0 || g_browse_dev >= g_rf_device_count) return;
    const rf_dev_cmd_t *c = browser_cmd(n);
    if (!c || g_rf_fd < 0) return;
    device_confirm_drop(); /* a tap, hold or OK that sends: no earlier question stays open */
    remote_ha_command_follows(g_browse_dev);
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


/* A key's step on a slider, in thousandths (docs/HARMONY_RF_PROTOCOL.md 5.3) */
#define HA_SLIDER_STEP 250
#define HA_VOLUME_STEP 50

#define HA_HUE_STEPS 12 /* a key goes round the colours in as many steps */
#define HA_VOLUME_DRAG_MAX 300 /* thousandths one drag may add to a volume */
#define HA_OPTION_MARK 18 /* the round mark before a select's option */

/* The colour of a light's white (warm to cold) or colour (once round the circle) at v, 0..1000 */
static uint16_t ha_band_color(uint8_t field, int v) {
    static const uint16_t white[] = { 0xFCA7, 0xFF7A, 0x963F };
    static const uint16_t hue[] = { 0xF800, 0xFFE0, 0x07E0, 0x07FF, 0x001F, 0xF81F, 0xF800 };
    const uint16_t *stops = field == RF_HA_FIELD_HUE ? hue : white;
    int spans = field == RF_HA_FIELD_HUE ? 6 : 2;
    int at = v * spans, i = at / RF_HA_SLIDER_SCALE;
    if (i >= spans) return stops[spans];
    return fb_mix(stops[i], stops[i + 1], (unsigned)((at - i * RF_HA_SLIDER_SCALE) * 32 / RF_HA_SLIDER_SCALE));
}

/* The track of a light's white or colour: the colours it can take. fb_round() draws the smooth edge
 * of its round ends, the columns go over what lies inside. */
static void ha_draw_band(uint8_t field, int x, int y, int w, int h) {
    int r = h / 2;
    uint16_t first = ha_band_color(field, 0), last = ha_band_color(field, RF_HA_SLIDER_SCALE);
    fb_round(x, y, h, h, r, first, first);
    fb_round(x + w - h, y, h, h, r, last, last);
    for (int i = 0; i < w; i++) {
        int in = i < w - 1 - i ? i : w - 1 - i, cut = 0;
        int dx = in < r ? 2 * (r - in) - 1 : 0;
        while (in < r && cut < r && 4 * r * r - dx * dx - (2 * (r - cut) - 1) * (2 * (r - cut) - 1) < 4 * r) cut++;
        fb_fill_rect(x + i, y + cut, 1, h - 2 * cut, ha_band_color(field, i * RF_HA_SLIDER_SCALE / (w - 1)));
    }
}

/* The slider's value (0..RF_HA_SLIDER_SCALE) at a point x of a command row */
static long ha_slider_value_at(int x) {
    long v = (long)(x - HA_TRACK_X) * RF_HA_SLIDER_SCALE / HA_TRACK_W;
    return v < 0 ? 0 : (v > RF_HA_SLIDER_SCALE ? RF_HA_SLIDER_SCALE : v);
}

/* A touch that starts anywhere on a Home Assistant slider and moves sideways drags the slider, not
 * the page: a small screen leaves no room to aim at the knob, and a miss would leave the page. Only
 * the left edge is left to the swipe that goes Back; the track starts after it, so the knob is never there.
 * The value moves by the distance dragged from the one shown, so it never jumps to the finger, and
 * goes out once, on the lift; one drag adds at most HA_VOLUME_DRAG_MAX to a volume, so a swipe
 * taken for one is never full volume. A touch that moves up or down first is left to the list. */
static struct {
    bool armed, active;
    bool dead;       /* something came over the page: the touch goes on, no value goes out */
    bool volume;     /* its state field is the volume */
    int idx, down_x, down_y, x;
    int base;        /* the value shown when the drag began, -1: not known */
    char dev_id[sizeof(((rf_device_t *)0)->id)]; /* what the finger took: a push may move the indexes */
    rf_dev_cmd_t cmd;
} s_ha_drag;
static long s_ha_dragged = -1; /* the value a drag ended at: a plain tap on a slider sends none */

/* The value with the finger at x. While none is known: the point of the track itself, for a volume
 * -1, nothing to send (as from a key) */
static long ha_drag_value(int x) {
    if (s_ha_drag.base < 0) return s_ha_drag.volume ? -1 : ha_slider_value_at(x);
    long v = s_ha_drag.base + (long)(x - s_ha_drag.down_x) * RF_HA_SLIDER_SCALE / HA_TRACK_W;
    if (s_ha_drag.volume && v > s_ha_drag.base + HA_VOLUME_DRAG_MAX) v = s_ha_drag.base + HA_VOLUME_DRAG_MAX;
    return v < 0 ? 0 : (v > RF_HA_SLIDER_SCALE ? RF_HA_SLIDER_SCALE : v);
}

/* Row idx still is the slider the finger took */
static bool ha_drag_same(void) {
    if (g_current_view != VIEW_DEVICE_BROWSER || g_browse_dev < 0 || g_browse_dev >= g_rf_device_count) return false;
    const rf_dev_cmd_t *c = browser_cmd(s_ha_drag.idx);
    return c && c->cmd_idx == s_ha_drag.cmd.cmd_idx && strcmp(c->name, s_ha_drag.cmd.name) == 0 &&
           strcmp(g_rf_devices[g_browse_dev].id, s_ha_drag.dev_id) == 0 &&
           remote_ha_kind(g_browse_dev, c->cmd_idx) == RF_HA_KIND_SLIDER;
}

/* The value row idx's slider shows: one that waits for its second press, else the state's */
static int ha_slider_shown(int idx, const rf_dev_cmd_t *c) {
    if (device_confirm_pending(idx) && s_confirm_value >= 0) return (int)s_confirm_value;
    return remote_ha_value(g_browse_dev, c->cmd_idx);
}

void ha_slider_touch_down(int x, int y) {
    memset(&s_ha_drag, 0, sizeof(s_ha_drag));
    if (page_covered() || g_browse_dev >= g_rf_device_count) return;
    if (g_current_view != VIEW_DEVICE_BROWSER || g_browse_dev < 0 || !remote_ha_is_device(g_browse_dev) ||
        browser_options_cmd() >= 0 || remote_ha_away() || x < HA_BACK_EDGE) return;
    int idx = list_item_at(x, y);
    if (ha_gap_row(idx)) idx--; /* the lower half of the slider's card */
    const rf_dev_cmd_t *c = idx >= 0 ? browser_cmd(idx) : NULL;
    remote_ha_range_t range;
    if (!c || remote_ha_kind(g_browse_dev, c->cmd_idx) != RF_HA_KIND_SLIDER ||
        remote_ha_range(g_browse_dev, c->cmd_idx, &range)) return; /* a thermostat's target has buttons */
    s_ha_drag.armed = true;
    s_ha_drag.volume = remote_ha_field(g_browse_dev, c->cmd_idx) == RF_HA_FIELD_VOLUME;
    s_ha_drag.idx = idx;
    s_ha_drag.down_x = s_ha_drag.x = x;
    s_ha_drag.down_y = y;
    s_ha_drag.cmd = *c;
    snprintf(s_ha_drag.dev_id, sizeof(s_ha_drag.dev_id), "%s", g_rf_devices[g_browse_dev].id);
}

bool ha_slider_touch_move(int x, int y) {
    if (!s_ha_drag.armed) return false;
    if (page_covered()) {
        if (!s_ha_drag.active) s_ha_drag.armed = false;
        s_ha_drag.dead = true;
    }
    if (!s_ha_drag.armed || s_ha_drag.dead) return s_ha_drag.active;
    int dx = x - s_ha_drag.down_x, dy = y - s_ha_drag.down_y;
    if (!s_ha_drag.active) {
        if (abs(dy) > touch_tap_slop() && abs(dy) >= abs(dx)) { /* the list's */
            s_ha_drag.armed = false;
            return false;
        }
        if (abs(dx) <= touch_tap_slop() / 2 || abs(dx) * 2 < abs(dy) * 3) return false;
        s_ha_drag.active = true;
        s_ha_drag.base = ha_slider_shown(s_ha_drag.idx, &s_ha_drag.cmd);
        ui_press_cancel();
        list_scroll_cancel();
    }
    if (s_ha_drag.x != x) g_screen_dirty = true;
    s_ha_drag.x = x;
    return true;
}

bool ha_slider_touch_up(int x) {
    bool active = s_ha_drag.active;
    bool send = active && !s_ha_drag.dead && !page_covered() && ha_drag_same();
    int idx = s_ha_drag.idx;
    long value = active ? ha_drag_value(x) : -1;
    memset(&s_ha_drag, 0, sizeof(s_ha_drag));
    if (!active) return false;
    g_screen_dirty = true;
    if (send) {
        s_ha_dragged = value;
        device_browser_activate_at(idx, x);
        s_ha_dragged = -1;
    }
    return true;
}

void ha_slider_touch_cancel(void) {
    memset(&s_ha_drag, 0, sizeof(s_ha_drag));
}

/* Which button of a thermostat's target is at x: -1 the "-", 1 the "+", 0 none */
static int ha_temp_button(int x) {
    return x < HA_TEMP_SIDE ? -1 : x >= FB_WIDTH - HA_TEMP_SIDE ? 1 : 0;
}

/* A press on a thermostat's target: its buttons, or a key as its "+", go a step on from the value
 * shown, which goes out once no press followed for a second; nothing while it is not known. With
 * Confirm the value waits, shown, for a press between the buttons or of OK. */
static void ha_temp_press(const rf_dev_cmd_t *c, int n, int x, const remote_ha_range_t *range) {
    int dev = g_browse_dev, way = x < 0 ? 1 : ha_temp_button(x);
    bool asking = device_confirm_pending(n);
    if (asking && (x < 0 || !way)) {
        long v = s_confirm_value;
        device_confirm_drop();
        if (v >= 0 && !remote_ha_send_value(dev, c->cmd_idx, c->name, RF_HA_KIND_SLIDER, (unsigned)v))
            show_notice(tr(STR_HA_NOT_SENT), 3000);
        return;
    }
    int shown = ha_slider_shown(n, c);
    if (!way || shown < 0) return;
    int v = remote_ha_range_step(range, shown, way);
    if (v == shown && !asking) return;
    if (!asking) device_confirm_drop(); /* another entry's question */
    if (c->flags & RF_BTN_FLAG_CONFIRM) device_confirm_ask(n, v);
    else remote_ha_send_later(dev, c->cmd_idx, c->name, (unsigned)v);
}

/* A Home Assistant command of the browsed device (docs/HARMONY_RF_PROTOCOL.md 5.3): a slider takes
 * the value a drag ended at (a tap, x >= 0, sends nothing), or from a key (x < 0) a step more, a
 * volume a small one that ends at full, and nothing while its value is not known (a light's white or
 * colour then starts at 0); a select opens the list of its options, or from a key takes the next
 * one; a thermostat's target has its own (ha_temp_press). With Confirm the value waits, shown, for a
 * second press of row n. Returns true when handled here; buttons and switches go on as any command. */
static bool ha_activate(const rf_dev_cmd_t *c, int n, int x) {
    int dev = g_browse_dev;
    if (!remote_ha_is_device(dev)) return false;
    if (remote_ha_away()) {
        show_notice(tr(STR_HA_AWAY), 3000);
        return true;
    }
    uint8_t kind = remote_ha_kind(dev, c->cmd_idx);
    if (kind == RF_HA_KIND_BUTTON || kind == RF_HA_KIND_SWITCH) return false;
    remote_ha_range_t range;
    if (remote_ha_range(dev, c->cmd_idx, &range)) {
        ha_temp_press(c, n, x, &range);
        g_screen_dirty = true;
        return true;
    }
    int base = remote_ha_key_base(dev, c->cmd_idx);
    long v = -1; /* nothing to send */
    if ((kind == RF_HA_KIND_SLIDER || x < 0) && s_ha_dragged < 0 && device_confirm_pending(n)) {
        v = s_confirm_value; /* the second press: the value asked for */
    } else if (kind == RF_HA_KIND_SLIDER) {
        if (x >= 0) {
            /* a tap sends nothing: the slider moves only when dragged (a missed Back) */
            v = s_ha_dragged;
        } else if (remote_ha_field(dev, c->cmd_idx) == RF_HA_FIELD_VOLUME) {
            /* a key never jumps to full volume or to silence: nothing when the volume is not known */
            int shown = remote_ha_value(dev, c->cmd_idx);
            if (shown >= 0 && shown < RF_HA_SLIDER_SCALE) v = shown + HA_VOLUME_STEP;
            if (v > RF_HA_SLIDER_SCALE) v = RF_HA_SLIDER_SCALE;
        } else if (remote_ha_field(dev, c->cmd_idx) == RF_HA_FIELD_HUE) {
            /* the next of the steps round the circle, from the first when no colour is known; the one
             * sent comes back a little off */
            int step = base < 0 ? 0 : ((base + HA_COLOR_ROUNDING) * HA_HUE_STEPS / RF_HA_SLIDER_SCALE + 1) % HA_HUE_STEPS;
            v = (step * RF_HA_SLIDER_SCALE + HA_HUE_STEPS / 2) / HA_HUE_STEPS;
        } else if (remote_ha_field(dev, c->cmd_idx) == RF_HA_FIELD_COLOR_TEMP) {
            /* from the warmest when no white is known, and again after the coldest, which comes back a
             * little off too */
            v = base < 0 || base >= RF_HA_SLIDER_SCALE - HA_COLOR_ROUNDING ? 0 : base + HA_SLIDER_STEP;
            if (v > RF_HA_SLIDER_SCALE) v = RF_HA_SLIDER_SCALE;
        } else if (base >= 0) { /* not known: 0 could switch off a light that is on */
            v = base >= RF_HA_SLIDER_SCALE ? 0 : base + HA_SLIDER_STEP;
            if (v > RF_HA_SLIDER_SCALE) v = RF_HA_SLIDER_SCALE;
        }
    } else if (kind == RF_HA_KIND_SELECT) {
        int count = remote_ha_option_count(dev, c->cmd_idx);
        if (count > 0 && x >= 0) options_open(c);
        else if (count > 0) v = (base + 1) % count;
    }
    if (v >= 0 && (c->flags & RF_BTN_FLAG_CONFIRM) && !device_confirm_pass(n, v)) return true;
    if (v >= 0) device_confirm_drop(); /* as any entry that sends: no earlier question stays open */
    if (v >= 0 && !remote_ha_send_value(dev, c->cmd_idx, c->name, kind, (unsigned)v))
        show_notice(tr(STR_HA_NOT_SENT), 3000);
    /* another kind: shown, not sent (5.3) */
    g_screen_dirty = true;
    return true;
}

/* An option of the select shown was chosen: it is sent, and its row on the device page shows it */
static void options_choose(int opt) {
    const rf_dev_cmd_t *c = options_select();
    if (!c) return;
    if (remote_ha_away()) {
        show_notice(tr(STR_HA_AWAY), 3000);
        return;
    }
    if ((c->flags & RF_BTN_FLAG_CONFIRM) && !device_confirm_pass(opt, -1)) return;
    if (!remote_ha_send_value(g_browse_dev, c->cmd_idx, c->name, RF_HA_KIND_SELECT, (unsigned)opt))
        show_notice(tr(STR_HA_NOT_SENT), 3000);
    options_close();
    g_screen_dirty = true;
}

void device_browser_activate(int n) {
    device_browser_activate_at(n, -1);
}

/* Open a device from the list, or send the chosen command to the Hub; x: the touched point, -1
 * from a key */
void device_browser_activate_at(int n, int x) {
    if (n < 0 || n >= browser_item_count()) return;
    if (browser_options_cmd() >= 0) {
        options_choose(n);
        return;
    }
    if (g_browse_dev >= 0 && ha_gap_row(n)) n--; /* the lower half of a slider's card */
    g_browse_sel = n;
    if (g_browse_dev < 0) {
        int dev = devlist_dev(n);
        if (dev >= 0) {
            s_parent_scroll = list_scroll_offset();
            s_opt_cmd = -1;
            g_browse_dev = dev;
            g_browse_sel = 0;
        } else if (g_browse_ha == 0) {
            s_top_scroll = list_scroll_offset();
            g_browse_ha = 1;
            g_browse_sel = 0;
        } else if (g_browse_ha == 1 && n == browser_item_count() - 1) {
            g_ha_group_by_area = !g_ha_group_by_area;
            g_browse_sel = browser_item_count() - 1; /* the groups change, the switch stays selected */
            save_settings_conf();
        } else if (g_browse_ha == 1) {
            g_browse_ha_group = n;
            ha_group_opened();
            g_browse_ha = 2;
            g_browse_sel = 0;
        }
        return;
    }
    const rf_dev_cmd_t *c = browser_cmd(n);
    if (c && ha_activate(c, n, x)) return;
    if (c && (c->flags & RF_BTN_FLAG_CONFIRM) && !device_confirm_pass(n, -1)) return;
    device_browser_send_cmd(n, 0);
}

/* OK confirms a device-page entry that asks "Press again to confirm": true when one was pending
 * (and is now sent), whatever the Physical Nav and touch settings (docs/REMOTE.md, Confirm) */
bool device_browser_ok_confirm(void) {
    if (g_current_view != VIEW_DEVICE_BROWSER || g_browse_dev < 0) return false;
    if (g_confirm_pending_btn_idx < 0 || !device_confirm_pending(g_confirm_pending_btn_idx & 0xFF)) return false;
    device_browser_activate(g_confirm_pending_btn_idx & 0xFF);
    return true;
}

/* The "Home Assistant" row's icon: Logitech's home control image of the remote's own assets */
static const char *ha_home_icon(void) {
    /* the icon chosen on the Hub for the row wins (RF_MSG_HA_BRIDGE) */
    static char chosen[128];
    if (resolve_button_icon_id(remote_ha_icon(0), chosen, sizeof(chosen))) return chosen;
    return "/opt/luadraws/appscommon/asset/notification/home.png";
}

/* A Home Assistant group's name: the area, or the domain with a capital ("light" "Light") */
static void ha_group_label(int first_dev, char *out, size_t size) {
    const char *k = first_dev >= 0 ? ha_key(first_dev) : "";
    if (!k[0]) {
        snprintf(out, size, "%s", g_ha_group_by_area ? tr(STR_HA_NO_AREA) : tr(STR_HOME_ASSISTANT));
        return;
    }
    snprintf(out, size, "%s", k);
    if (!g_ha_group_by_area && out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 'a' + 'A');
    for (char *c = out; !g_ha_group_by_area && *c; c++) if (*c == '_') *c = ' ';
}

/* One row of a device list: a device (its icon and name), or a row of the Home Assistant levels
 * (dev -1: label), with the chevron of a row that opens a list */
static void device_list_row(int dev, const char *label, const char *row_icon, int y, int card_h, bool is_sel,
                            bool pressed, bool divider, bool chevron) {
    if (g_theme.glass_rows) fb_glass_card(6, y + 1, FB_WIDTH - 12, card_h - 2, (is_sel || pressed) ? RGB_CARD_SEL : RGB_CARD);
    else ui_row(BROWSER_X, y, FB_WIDTH - 2 * BROWSER_X, card_h, is_sel, pressed, divider);
    bool has_icon = false;
    if (dev >= 0) label = g_rf_devices[dev].name;
    int icon_size = ui_row_icon_size_beside(32, card_h, label, ui_device_font(), FB_WIDTH - 22 - 49);
    int icon_y = y + (card_h - icon_size) / 2;
    if (dev >= 0) {
        char dev_icon_path[128] = {0};
        /* a Home Assistant device the Hub says is off: its icon greyed and faded (5.3) */
        bool off = remote_ha_power(dev) == 0;
        has_icon = resolve_device_icon_ha(g_rf_devices[dev].icon_id, g_rf_devices[dev].icon,
                   label, g_rf_devices[dev].id, remote_ha_group(dev), dev_icon_path, sizeof(dev_icon_path)) &&
                   (off ? blit_png_file_faded(10, icon_y, icon_size, icon_size, dev_icon_path)
                        : blit_png_file(10, icon_y, icon_size, icon_size, dev_icon_path));
    } else if (row_icon && row_icon[0]) {
        /* a Home Assistant level: a group's square icon as a device's; the stock home image
           (108x88) kept in proportion */
        if (strstr(row_icon, "/notification/home.png"))
            has_icon = blit_png_logo(10, icon_y, icon_size, icon_size, row_icon, true, false);
        else
            has_icon = blit_png_file(10, icon_y, icon_size, icon_size, row_icon);
    }
    int text_x = has_icon ? 17 + icon_size : 16;
    /* the bridge is away (5.3): its devices and their rows greyed */
    bool greyed = remote_ha_away() && (dev < 0 || remote_ha_is_device(dev));
    ui_label(text_x, y, FB_WIDTH - 22 - text_x, card_h, label, ui_device_font(),
             greyed ? RGB_TEXT_MUTED : RGB_WHITE, false);
    if (chevron) fb_chevron(FB_WIDTH - 14, y + card_h / 2, false, is_sel ? RGB_TEAL : RGB_TEXT_MUTED);
}

/* Both opening the browser and swiping towards it use this geometry.
 * Drawing the first page doesn't select a device or change browser history. */
void render_device_list(bool preview) {
    int devs[MAX_RF_DEVICES + 1]; /* the first level: also under its Home Assistant row, as a swipe shows it */
    int total = devlist_rows(0, 0, devs, MAX_RF_DEVICES + 1);
    if (total <= 0) {
        ui_empty(tr(STR_NO_DEVICES), tr(STR_CONFIGURE_IN_WEBUI), NULL);
        return;
    }
    list_geom_t g;
    int scroll = list_device_offset(&g, device_list_parent_scroll());
    int pitch = g.row_pitch, card_h = pitch - LIST_ROW_GAP;
    fb_clip_rows(g.y, g.y + g.view_h);
    for (int idx = 0; idx < total; idx++) {
        int y = g.y + idx * pitch - scroll;
        if (y + card_h <= g.y) continue;
        if (y >= g.y + g.view_h) break;
        bool is_sel = ui_key_focus() && idx == g.sel;
        bool pressed = !preview && ui_pressed(BROWSER_X, y, FB_WIDTH - 2 * BROWSER_X, card_h);
        device_list_row(devs[idx], tr(STR_HOME_ASSISTANT), devs[idx] < 0 ? ha_home_icon() : NULL, y, card_h,
                        is_sel, pressed, idx + 1 < total, true);
    }
    fb_clip_reset();
    render_scroll_thumb(&g, scroll);
}

/* The Home Assistant groups (level 1), and the devices of the group last opened (2), below a
 * heading, row sel selected. preview: drawn behind the page shown (render_device_parent()) at
 * parent_scroll, the page's own scroll left alone. */
static void render_ha_level(int level, int sel, bool preview, int parent_scroll) {
    char title[REMOTE_HA_GROUP_SIZE + 64];
    if (level == 2) ha_group_label(ha_group_first(g_browse_ha_group), title, sizeof(title));
    else snprintf(title, sizeof(title), "%s", tr(STR_HOME_ASSISTANT));
    ui_back_heading(title, FB_WIDTH);
    int devs[MAX_RF_DEVICES + 1];
    int total = devlist_rows(level, g_browse_ha_group, devs, MAX_RF_DEVICES + 1);
    int first[MAX_RF_DEVICES];
    int groups = level == 1 ? ha_groups(first, MAX_RF_DEVICES) : 0;
    list_geom_t g;
    int scroll;
    if (preview) {
        scroll = list_level_offset(&g, SETTINGS_LIST_Y, total, sel, parent_scroll);
    } else {
        list_geometry(&g);
        scroll = list_scroll_offset();
    }
    int pitch = g.row_pitch, card_h = pitch - LIST_ROW_GAP;
    fb_clip_rows(g.y, g.y + g.view_h);
    for (int idx = scroll > 0 ? scroll / pitch : 0; idx < total; idx++) { /* < 0: pulled past the top */
        int y = g.y + idx * pitch - scroll;
        if (y >= g.y + g.view_h) break;
        bool is_sel = ui_key_focus() && idx == sel;
        bool pressed = !preview && ui_pressed(BROWSER_X, y, FB_WIDTH - 2 * BROWSER_X, card_h);
        char label[REMOTE_HA_GROUP_SIZE + 64] = {0};
        char icon[128] = {0};
        if (level == 1 && idx < groups) {
            ha_group_label(first[idx], label, sizeof(label));
            /* by domain: the group's kind icon, as its devices without one of their own */
            if (!g_ha_group_by_area && !resolve_ha_type_icon(ha_key(first[idx]), icon, sizeof(icon))) icon[0] = '\0';
        } else if (level == 1) {
            /* the switch: what a tap shows next */
            int width = FB_WIDTH - 2 * BROWSER_X;
            ui_cell(BROWSER_X, y, width, card_h, is_sel, pressed);
            ui_label(BROWSER_X + 6, y, width - 12, card_h,
                     tr(g_ha_group_by_area ? STR_HA_BY_DOMAIN : STR_HA_BY_AREA), &g_font_main, RGB_CYAN, true);
            continue;
        }
        device_list_row(devs[idx], label, icon, y, card_h, is_sel, pressed, idx + 1 < total, true);
    }
    fb_clip_reset();
    render_scroll_thumb(&g, scroll);
}

/* A push may take away the group shown, or every Home Assistant device: back to the level that is
 * left. Not during a push, whose tables are empty for a while. */
static int ha_level_left(int level) {
    if (level == 0 || g_is_syncing_config) return level;
    if (ha_group_first(0) < 0) return 0;
    return level == 2 && ha_group_first(g_browse_ha_group) < 0 ? 1 : level;
}

/* The group open, by its name: a push may move its place in the list. s_group_at: the place the
 * name was read at, -1: none. */
static char s_group_name[REMOTE_HA_GROUP_SIZE + 64];
static int s_group_at = -1;

static void ha_group_opened(void) {
    int first = ha_group_first(g_browse_ha_group);
    s_group_at = first >= 0 ? g_browse_ha_group : -1;
    snprintf(s_group_name, sizeof(s_group_name), "%s", first >= 0 ? ha_key(first) : "");
}

/* After a push: the place the open group has now, or none (ha_level_left() goes back then) */
static void ha_group_follow(void) {
    if (g_browse_ha != 2) {
        s_group_at = -1;
        return;
    }
    if (s_group_at < 0 || s_group_at != g_browse_ha_group) {
        ha_group_opened();
        return;
    }
    int first[MAX_RF_DEVICES], n = ha_groups(first, MAX_RF_DEVICES), g = 0;
    while (g < n && strcmp(ha_key(first[g]), s_group_name) != 0) g++;
    g_browse_ha_group = s_group_at = g < n ? g : -1;
}

static void leave_empty_ha_level(void) {
    int left = g_browse_dev < 0 ? ha_level_left(g_browse_ha) : g_browse_ha;
    if (left == g_browse_ha) return;
    g_browse_ha = left;
    g_browse_sel = 0;
}

/* A Home Assistant command's name as it is drawn */
static const char *ha_command_label(int dev, const rf_dev_cmd_t *c, char *buf, size_t size) {
    const char *whole = remote_ha_label(dev, c->cmd_idx);
    if (whole) return whole;
    remote_command_display_copy(buf, size, c->name);
    return buf;
}

/* A select's options, one a row, the one it shows marked; greyed while the bridge is away */
static void render_ha_options(const rf_dev_cmd_t *c) {
    int dev = g_browse_dev;
    char name[23] = {0};
    ui_back_heading(ha_command_label(dev, c, name, sizeof(name)), FB_WIDTH);
    list_geom_t g;
    list_geometry(&g);
    int scroll = list_scroll_offset(), shown = remote_ha_value(dev, c->cmd_idx);
    int pitch = g.row_pitch, card_h = pitch - LIST_ROW_GAP, width = FB_WIDTH - 2 * BROWSER_X;
    fb_clip_rows(g.y, g.y + g.view_h);
    for (int idx = scroll > 0 ? scroll / pitch : 0; idx < g.count; idx++) {
        int y = g.y + idx * pitch - scroll;
        if (y >= g.y + g.view_h) break;
        bool on = idx == shown;
        ui_row(BROWSER_X, y, width, card_h, ui_key_focus() && idx == g_browse_sel,
               ui_pressed(BROWSER_X, y, width, card_h), idx + 1 < g.count);
        uint16_t mark = remote_ha_away() || !on ? RGB_TEXT_MUTED : RGB_TEAL;
        int d = HA_OPTION_MARK, mx = BROWSER_X + 10, my = y + (card_h - d) / 2;
        fb_round(mx, my, d, d, d / 2, mark, mark); /* a ring, filled for the option shown */
        fb_round(mx + 2, my + 2, d - 4, d - 4, (d - 4) / 2, RGB_CARD, RGB_CARD);
        if (on) fb_round(mx + 5, my + 5, d - 10, d - 10, (d - 10) / 2, mark, mark);
        bool confirming = device_confirm_pending(idx);
        const char *text = confirming ? tr(STR_CONFIRM_QUESTION) : remote_ha_option(dev, c->cmd_idx, idx);
        int tx = mx + d + 10;
        ui_label(tx, y, BROWSER_X + width - 6 - tx, card_h, text ? text : "", &g_font_main,
                 confirming ? RGB_YELLOW : remote_ha_away() ? RGB_TEXT_MUTED : RGB_WHITE, false);
    }
    fb_clip_reset();
    render_scroll_thumb(&g, scroll);
}

static void render_device_page(bool preview);

/* The command the selection was on in the last frame of a device page; row -1 none */
static struct {
    int row;
    char dev_id[sizeof(((rf_device_t *)0)->id)];
    char cmd[sizeof(((rf_dev_cmd_t *)0)->name)];
} s_sel_cmd = { .row = -1 };

/* A push may put a page's commands in another order: the selection stays on its command, or goes
 * to the first row when that is gone. A question asked for the row ends. */
static void page_selection_follow(void) {
    if (g_browse_dev < 0 || browser_options_cmd() >= 0) {
        s_sel_cmd.row = -1;
        return;
    }
    const char *id = g_rf_devices[g_browse_dev].id;
    const rf_dev_cmd_t *c = page_cmd(g_browse_sel);
    if (s_sel_cmd.row == g_browse_sel && strcmp(s_sel_cmd.dev_id, id) == 0 &&
        (!c || strcmp(c->name, s_sel_cmd.cmd) != 0)) {
        int n = page_item_count(), row = 0;
        device_confirm_drop();
        while (row < n && (!(c = page_cmd(row)) || strcmp(c->name, s_sel_cmd.cmd) != 0)) row++;
        g_browse_sel = row < n ? row : 0;
        c = page_cmd(g_browse_sel);
    }
    s_sel_cmd.row = c ? g_browse_sel : -1;
    snprintf(s_sel_cmd.dev_id, sizeof(s_sel_cmd.dev_id), "%s", id);
    snprintf(s_sel_cmd.cmd, sizeof(s_sel_cmd.cmd), "%s", c ? c->name : "");
}

/* A push may take away what is shown: back to what is left of it. From render_screen(), before it
 * compares the page with the last one, so that no page slides over itself. Not during a push. */
void device_browser_settle(void) {
    if (g_current_view != VIEW_DEVICE_BROWSER) {
        s_sel_cmd.row = -1; /* a page opened later starts on its first row */
        return;
    }
    if (g_is_syncing_config) return;
    if (g_browse_dev >= g_rf_device_count) g_browse_dev = -1;
    ha_group_follow();
    leave_empty_ha_level();
    if (browser_options_cmd() >= 0 && !options_select()) {
        s_opt_cmd = -1;
        g_browse_sel = 0;
    }
    page_selection_follow();
}

/* The page device_browser_back() goes to, as a swipe shows it: the device page a select's options
 * were opened from, the Home Assistant level a device or a group was opened from, else the device
 * list. The page shown keeps its place. */
void render_device_parent(void) {
    if (g_current_view == VIEW_DEVICE_BROWSER && browser_options_cmd() >= 0 && g_browse_dev < g_rf_device_count) {
        render_device_page(true);
        return;
    }
    int dev = g_browse_dev;
    int level = g_current_view != VIEW_DEVICE_BROWSER ? 0 : dev >= 0 ? g_browse_ha : g_browse_ha - 1;
    int left = level > 0 ? ha_level_left(level) : 0;
    if (left <= 0) {
        render_device_list(true);
        return;
    }
    int sel = left != level ? 0 : dev >= 0 ? devlist_row_of(level, dev) : g_browse_ha_group;
    render_ha_level(left, sel, true, dev >= 0 ? s_parent_scroll : -1);
}

void render_device_browser_view(void) {
    device_browser_settle();
    if (g_browse_dev >= g_rf_device_count) g_browse_dev = -1;
    if (g_browse_dev < 0 && g_browse_ha > 0) {
        render_ha_level(g_browse_ha, g_browse_sel, false, 0);
        return;
    }
    if (g_browse_dev < 0) {
        render_device_list(false);
        return;
    }
    if (browser_options_cmd() >= 0) {
        const rf_dev_cmd_t *c = options_select();
        if (c) {
            render_ha_options(c);
            return;
        }
    }
    render_device_page(false);
}

/* A command's name in the middle of its row, after its icon (a path, or NULL), or the icon alone */
static void command_row(int y, int width, int card_h, const char *label, uint16_t col, const char *icon, bool icon_only) {
    int icon_size = ui_row_icon_size(20, card_h, width), iy = y + (card_h - icon_size) / 2;
    if (icon && icon_only && blit_png_file(BROWSER_X + (width - icon_size) / 2, iy, icon_size, icon_size, icon)) return;
    /* An icon must never displace a command name. */
    int tw = fb_text_width_aa(label, &g_font_main);
    icon_size = ui_row_icon_size(20, card_h, width - 12 - 6 - tw);
    iy = y + (card_h - icon_size) / 2;
    int block = tw + icon_size + 6;
    int bx = BROWSER_X + (width - block) / 2;
    bool rtl = label_is_rtl(label);
    if (icon && block <= width - 12 && blit_png_file(rtl ? bx + tw + 6 : bx, iy, icon_size, icon_size, icon)) {
        fb_draw_text_aa(rtl ? bx : bx + icon_size + 6, y + (card_h - g_font_main.height) / 2, label, col, &g_font_main);
    } else {
        ui_label(BROWSER_X + 6, y, width - 12, card_h, label, &g_font_main, col, true);
    }
}

/* A round-cornered button of a thermostat's target with a "-" or a "+"; way: -1 or 1 */
static void ha_temp_draw_button(int x, int y, int way, bool on, bool pressed) {
    int w = HA_TEMP_BTN_W, h = HA_TEMP_BTN_H, arm = 18, bar = 3;
    uint16_t edge = pressed ? RGB_TEAL : fb_mix(RGB_BG, RGB_TEXT_MUTED, on ? 14 : 8);
    uint16_t col = on ? RGB_WHITE : RGB_TEXT_MUTED;
    fb_round(x, y, w, h, 12, edge, edge);
    if (!pressed) fb_round(x + 2, y + 2, w - 4, h - 4, 10, RGB_CARD, RGB_CARD);
    fb_fill_rect(x + (w - arm) / 2, y + (h - bar) / 2, arm, bar, col);
    if (way > 0) fb_fill_rect(x + (w - bar) / 2, y + (h - arm) / 2, bar, arm, col);
}

/* A thermostat's target in a card row_h high: its name (or "Confirm?") over the "-" button, the
 * target with the room's temperature under it, and the "+" button */
static void ha_temp_card(int y, int row_h, const char *title, uint16_t col, const rf_dev_cmd_t *c, int value,
                         const remote_ha_range_t *range, bool asking, bool preview) {
    int dev = g_browse_dev, by = y + row_h - HA_TEMP_BTN_H - 8;
    int mx = HA_TEMP_SIDE, mw = FB_WIDTH - 2 * HA_TEMP_SIDE;
    ui_label(BROWSER_X + 6, y + 2, FB_WIDTH - 2 * BROWSER_X - 12, by - y - 4, title, &g_font_main, col, true);
    bool live = !remote_ha_away() && remote_ha_sendable(dev, c->cmd_idx) && value >= 0;
    for (int way = -1; way <= 1; way += 2) {
        int x = way < 0 ? HA_TEMP_SIDE - 4 - HA_TEMP_BTN_W : FB_WIDTH - HA_TEMP_SIDE + 4;
        bool on = live && remote_ha_range_step(range, value, way) != value;
        ha_temp_draw_button(x, by, way, on,
                            on && !preview && ui_pressed(way < 0 ? BROWSER_X : FB_WIDTH - HA_TEMP_SIDE, y,
                                                         HA_TEMP_SIDE - BROWSER_X, row_h));
    }
    char text[REMOTE_HA_UNIT_SIZE + 16] = "--", now[16];
    if (value >= 0) remote_ha_range_text(range, value, text, sizeof(text));
    bool has_room = remote_ha_room_text(dev, now, sizeof(now));
    int th = has_room ? HA_TEMP_BTN_H * 3 / 5 : HA_TEMP_BTN_H;
    ui_label(mx, by, mw, th, text, ui_device_font(), asking ? RGB_YELLOW : live ? RGB_WHITE : RGB_TEXT_MUTED, true);
    if (!has_room) return;
    /* two texts, not one: a right-to-left name would turn the unit round. No name where both do not fit. */
    const font_aa_t *small = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
    const char *name = tr(STR_HA_ROOM);
    int nw = fb_text_width_aa(name, small) + 4, tw = fb_text_width_aa(now, small);
    if (nw + tw > mw + 6) nw = 0;
    int x = mx + (mw - nw - tw) / 2, ry = by + th + (HA_TEMP_BTN_H - th - small->height) / 2;
    bool rtl = remote_lang_is_rtl();
    if (nw) fb_draw_text_aa(rtl ? x + tw + 4 : x, ry, name, RGB_TEXT_MUTED, small);
    if (tw <= mw) fb_draw_text_aa(rtl ? x : x + nw, ry, now, RGB_TEXT_MUTED, small);
}

/* The browsed device's commands. preview: drawn behind the options of one of its selects, which
 * are the page shown and keep their own scroll. */
static void render_device_page(bool preview) {
    ui_back_heading(g_rf_devices[g_browse_dev].name, FB_WIDTH);
    int total = page_item_count();
    if (!total) {
        ui_label(14, SETTINGS_LIST_Y + 10, FB_WIDTH - 28, 46, tr(STR_CONFIGURE_IN_WEBUI),
                 &g_font_main, RGB_TEXT_MUTED, false);
        return;
    }
    list_geom_t g;
    int scroll, sel = preview ? options_page_row() : g_browse_sel;
    if (preview) {
        scroll = list_level_offset(&g, page_list_y(), total, sel, s_page_scroll);
    } else {
        list_geometry(&g);
        scroll = list_scroll_offset();
    }
    int pitch = g.row_pitch, card_h = pitch - LIST_ROW_GAP;
    int width = FB_WIDTH - 2 * BROWSER_X;
    fb_clip_rows(g.y, g.y + g.view_h);
    /* one row earlier: a tall slider card above the first visible row still shows its lower half */
    for (int idx = scroll / pitch > 0 ? scroll / pitch - 1 : 0; idx < total; idx++) {
        int y = g.y + idx * pitch - scroll;
        if (y >= g.y + g.view_h) break;
        bool is_sel = ui_key_focus() && idx == sel;
        unsigned hold_pulse = 0;
        bool is_held = !preview && screen_btn_is_held(0, idx, true, &hold_pulse);
        bool pressed = is_held || (!preview && ui_pressed(BROWSER_X, y, width, card_h));
        const rf_dev_cmd_t *c = page_cmd(idx);
        bool confirming = !preview && c && (c->flags & RF_BTN_FLAG_CONFIRM) && device_confirm_pending(idx);
        if (!c && remote_ha_is_device(g_browse_dev)) continue; /* the slider above covers it */
        /* a slider takes the row after it too: one tall card, the label over the track, which is far
         * from the heading above and the command below */
        int row_h = card_h + (page_row_span(idx) - 1) * pitch;
        if (row_h != card_h) pressed = is_held || (!preview && ui_pressed(BROWSER_X, y, width, row_h));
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
        remote_ha_range_t range;
        bool temp = c && remote_ha_range(g_browse_dev, c->cmd_idx, &range);
        if (temp) pressed = false; /* its buttons show it */
        ui_cell(BROWSER_X, y, width, row_h, is_sel || is_held || confirming, pressed);
        if (is_held) ui_draw_hold_feedback(BROWSER_X, y, width, row_h, hold_pulse);
        if (c && remote_ha_is_device(g_browse_dev)) {
            /* A Home Assistant command: its label as Home Assistant gives it, with the state its
             * field has: a select its option, a button or a switch on or off, a slider its track;
             * greyed while the bridge is away or when a press sends nothing; a button or a switch
             * with an icon chosen for it shows that too (docs/HARMONY_RF_PROTOCOL.md 5.3) */
            int dev = g_browse_dev;
            char text[REMOTE_HA_LABEL_SIZE + REMOTE_HA_OPTION_SIZE + 4];
            snprintf(text, sizeof(text), "%s", ha_command_label(dev, c, command_label, sizeof(command_label)));
            uint8_t kind = remote_ha_kind(dev, c->cmd_idx);
            int value = kind == RF_HA_KIND_SLIDER && !preview ? ha_slider_shown(idx, c) : remote_ha_value(dev, c->cmd_idx);
            if (kind == RF_HA_KIND_SLIDER && s_ha_drag.active && !s_ha_drag.dead && s_ha_drag.idx == idx && ha_drag_same())
                value = (int)ha_drag_value(s_ha_drag.x); /* follows the finger */
            const char *opt = kind == RF_HA_KIND_SELECT && value >= 0 ? remote_ha_option(dev, c->cmd_idx, value) : NULL;
            int flag = remote_ha_flag(dev, c->cmd_idx);
            if (flag >= 0) opt = tr(flag ? STR_THEME_ON : STR_THEME_OFF);
            if (opt && opt[0]) {
                size_t l = strlen(text);
                snprintf(text + l, sizeof(text) - l, ": %s", opt);
            }
            if (confirming) snprintf(text, sizeof(text), "%s", tr(STR_CONFIRM_QUESTION));
            uint16_t col = confirming ? RGB_YELLOW
                         : remote_ha_away() || !remote_ha_sendable(dev, c->cmd_idx) ? RGB_TEXT_MUTED : RGB_WHITE;
            if (temp) {
                ha_temp_card(y, row_h, text, col, c, value, &range, confirming, preview);
            } else if (kind == RF_HA_KIND_SLIDER) {
                /* A track as thick as a finger's aim allows, a knob where the value is and the
                 * value in percent left of the track, over the edge that is the page's; the whole
                 * row takes the touch. A light's white has its kelvin there, or its name while the
                 * light shows a colour, and its colour "RGB" */
                uint8_t field = remote_ha_field(dev, c->cmd_idx);
                bool band = field == RF_HA_FIELD_COLOR_TEMP || field == RF_HA_FIELD_HUE;
                bool titled = confirming || !band; /* a light's white and colour: named beside the track */
                int th = HA_TRACK_H, ty = y + (titled ? row_h * 3 / 5 : row_h / 2) - th / 2;
                int kelvin = field == RF_HA_FIELD_COLOR_TEMP ? remote_ha_kelvin(dev, value) : -1;
                char side[REMOTE_HA_LABEL_SIZE] = {0};
                if (field == RF_HA_FIELD_HUE) snprintf(side, sizeof(side), "RGB");
                else if (kelvin > 0) snprintf(side, sizeof(side), "%d K", kelvin);
                else if (band && !confirming)
                    snprintf(side, sizeof(side), "%s", ha_command_label(dev, c, command_label, sizeof(command_label)));
                else if (value >= 0 && !band)
                    snprintf(side, sizeof(side), "%d%%", (value * 100 + RF_HA_SLIDER_SCALE / 2) / RF_HA_SLIDER_SCALE);
                ui_label(2, ty - 6, HA_TRACK_X - HA_KNOB / 2 - 2, th + 12, side, &g_font_main, col, true);
                if (titled) ui_label(BROWSER_X + 6, y + 1, width - 12, ty - y - 6, text, &g_font_main, col, true);
                int tx = HA_TRACK_X, tw = HA_TRACK_W;
                uint16_t on = remote_ha_away() ? RGB_TEXT_MUTED : RGB_TEAL;
                band = band && !remote_ha_away();
                if (band) ha_draw_band(field, tx, ty, tw, th);
                else fb_round(tx, ty, tw, th, th / 2, fb_mix(RGB_BG, RGB_TEXT_MUTED, 14), fb_mix(RGB_BG, RGB_TEXT_MUTED, 10));
                if (value >= 0) {
                    int fill = tw * value / RF_HA_SLIDER_SCALE;
                    if (fill >= th && !band) fb_round(tx, ty, fill, th, th / 2, on, on);
                    int k = HA_KNOB, kx = tx + fill - k / 2, ky = ty + th / 2 - k / 2;
                    fb_round(kx, ky, k, k, k / 2, remote_ha_away() ? RGB_TEXT_MUTED : RGB_WHITE,
                             remote_ha_away() ? RGB_TEXT_MUTED : fb_mix(RGB_WHITE, RGB_TEAL, 6));
                    if (band) { /* the colour chosen, inside the knob */
                        uint16_t chosen = ha_band_color(field, value);
                        fb_round(kx + 5, ky + 5, k - 10, k - 10, k / 2 - 5, chosen, chosen);
                    }
                }
            } else if (kind == RF_HA_KIND_SELECT) {
                /* it opens the list of its options */
                ui_label(BROWSER_X + 20, y, width - 40, card_h, text, &g_font_main, col, true);
                fb_chevron(BROWSER_X + width - 12, y + card_h / 2, false, is_sel ? RGB_TEAL : RGB_TEXT_MUTED);
            } else {
                bool icon = !confirming && !remote_ha_away() &&
                            resolve_button_icon_id(c->icon_id, dev_icon_path, sizeof(dev_icon_path));
                command_row(y, width, card_h, text, col, icon ? dev_icon_path : NULL,
                            (c->flags & RF_BTN_FLAG_ICON_ONLY) != 0);
            }
            continue;
        }
        bool has_icon = !confirming && c && (resolve_button_icon_id(c->icon_id, dev_icon_path, sizeof(dev_icon_path)) ||
                              resolve_button_icon(NULL, c->name, dev_icon_path, sizeof(dev_icon_path)));
        bool icon_only = has_icon && (c->flags & RF_BTN_FLAG_ICON_ONLY) != 0;
        /* the label is centred in what the state mark leaves of the row; none while it asks to confirm */
        int mark_w = c && !confirming ? ui_draw_state_mark(BROWSER_X, y, width, card_h, c->ui_state, c->ui_level, !icon_only) : 0;
        command_row(y, icon_only ? width : width - mark_w, card_h, label, text_col, has_icon ? dev_icon_path : NULL, icon_only);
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
