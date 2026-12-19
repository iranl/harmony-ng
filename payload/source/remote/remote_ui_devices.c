#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_config.h"
#include "remote_rf.h"
#include "remote_input.h"
#include "remote_ui_scroll.h"
#include "remote_command_text.h"
#include "remote_marquee.inc"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static struct {
    bool pending;
    bool hold_sent;
    uint8_t ctype;
    uint8_t btn_idx;
    char label[RF_BUTTON_LABEL_SIZE];
    int down_x;
    int down_y;
    uint64_t down_ms;
    uint64_t last_repeat_ms;
} s_touch_btn;

void screen_btn_touch_down(int x, int y, uint64_t now_ms) {
    s_touch_btn.pending = false;
    s_touch_btn.hold_sent = false;
    if (g_menu_open || ui_help_active() || ui_sleep_active() || g_link_panel_open ||
        g_key_hint_pending || g_charging_page_until_ms || y < UI_CONTENT_Y || y >= FB_HEIGHT) return;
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
    s_touch_btn.ctype = ctype;
    s_touch_btn.btn_idx = btn_idx;
    rf_label_copy(s_touch_btn.label, sizeof(s_touch_btn.label), label);
    s_touch_btn.down_x = x;
    s_touch_btn.down_y = y;
    s_touch_btn.down_ms = now_ms;
    s_touch_btn.last_repeat_ms = now_ms;
}

void screen_btn_touch_move(int x, int y) {
    if (!s_touch_btn.pending || s_touch_btn.hold_sent) return;
    int slop = (g_touch_sensitivity == 1) ? 16 : ((g_touch_sensitivity == 3) ? 25 : 20);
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
            remote_haptic_tap();
            rf_send_screen_button_action(g_active_activity_id, s_touch_btn.btn_idx, s_touch_btn.label,
                                         s_touch_btn.ctype == RF_CTYPE_FAVORITE, RF_CMD_FLAG_PRESS);
        }
    } else if (now_ms >= s_touch_btn.last_repeat_ms + KEY_HOLD_INTERVAL_MS) {
        s_touch_btn.last_repeat_ms = now_ms;
        rf_send_screen_button_action(g_active_activity_id, s_touch_btn.btn_idx, s_touch_btn.label,
                                     s_touch_btn.ctype == RF_CTYPE_FAVORITE, RF_CMD_FLAG_HOLD);
    }
}

bool screen_btn_touch_up(void) {
    if (!s_touch_btn.pending) return false;
    bool was_held = s_touch_btn.hold_sent;
    s_touch_btn.pending = false;
    s_touch_btn.hold_sent = false;
    if (was_held) {
        rf_send_screen_button_action(g_active_activity_id, s_touch_btn.btn_idx, s_touch_btn.label,
                                     s_touch_btn.ctype == RF_CTYPE_FAVORITE, RF_CMD_FLAG_RELEASE);
        return true;
    }
    return false;
}

void execute_active_dev_cmd(int filtered_idx) {
    execute_confirmable_btn(RF_CTYPE_SCREEN_BTN, filtered_idx);
}

void render_devices_screen(void) {
    int start_y = UI_CONTENT_Y;
    int total = get_active_btn_count(RF_CTYPE_SCREEN_BTN);

    if (total <= 0) {
        if (render_activity_hero()) {
            render_gestures_pull_handle();
            return;
        }
        fb_draw_text_aa(8, start_y + 20, tr(STR_NO_COMMANDS), RGB_WHITE, &g_font_title);
        fb_draw_text_aa(8, start_y + 45, tr(STR_CONFIGURE_IN_WEBUI), RGB_CYAN, &g_font_main);
        fb_draw_text_aa(8, start_y + 65, tr(STR_FOR_THIS_ACTIVITY), RGB_TEXT_MUTED, &g_font_main);
        return;
    }

    screen_btn_rect_t rects[MAX_RF_BUTTONS];
    int n = compute_screen_btn_rects(rects, MAX_RF_BUTTONS, NULL);
    if (n > MAX_RF_BUTTONS) n = MAX_RF_BUTTONS;

    list_geom_t g;
    list_geometry(&g);
    int scroll = list_scroll_offset();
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
        bool is_sel = (idx == g_selected_device_cmd);
        uint16_t bg = confirming ? g_theme.pal.warning_bg : (is_sel ? RGB_CARD_SEL : RGB_CARD);
        uint16_t border = confirming ? RGB_YELLOW : (is_sel ? RGB_TEAL : g_theme.pal.outline);

        char label[RF_BUTTON_LABEL_SIZE] = {0};
        char icon_key[24] = {0};
        uint8_t bidx = 0, atype = 1, w_enum = 0, icon_only = 0, confirm = 0;
        uint16_t icon_id = 0;
        get_active_btn_item(RF_CTYPE_SCREEN_BTN, idx, label, sizeof(label), &bidx, &atype,
                            icon_key, sizeof(icon_key), &icon_id, &w_enum, &icon_only, &confirm);
        (void)bidx; (void)atype; (void)confirm;

        if (g_theme.flat_rows && !confirming) fb_fill_rect(x, y + h - 1, w, 1, RGB_DIVIDER);
        else fb_fill_rect(x, y, w, h, bg);
        if (!g_theme.flat_rows || confirming) fb_draw_rect(x, y, w, h, border);

        if (g_theme.flat_rows && is_sel && (g_physical_nav_enabled || !g_touch_enabled))
            fb_draw_rect(x, y, w, h, border);

        char btn_icon_path[128] = {0};
        bool has_btn_icon = resolve_button_icon_id(icon_id, btn_icon_path, sizeof(btn_icon_path)) ||
                            resolve_button_icon(icon_key, label, btn_icon_path, sizeof(btn_icon_path));

        const char *disp = confirming ? tr(STR_CONFIRM_QUESTION) : label;
        bool rtl = label_is_rtl(disp);
        const font_aa_t *f = fb_list_font(&g_font_main);
        uint16_t text_col = confirming ? RGB_YELLOW : fb_list_color(is_sel ? RGB_WHITE : RGB_CYAN);

        if(g_theme.flat_rows && w_enum==RF_BTN_WIDTH_FULL && !icon_only) {
            char fit[64];
            if(!confirming && has_btn_icon)blit_png_file(x+w-28,y+(h-22)/2,22,22,btn_icon_path);
            const font_aa_t *flat_font = fb_list_font(&g_font_title);
            uint16_t col = confirming ? RGB_YELLOW : fb_list_color(RGB_WHITE);
            int ty = y + (h - flat_font->height) / 2;
            if (confirming || !remote_marquee_draw(x + 5, ty, w - 40, disp, col, flat_font, rtl)) {
                fb_fit_text_aa(fit, sizeof(fit), disp, flat_font, w - 40);
                fb_draw_text_aa(rtl ? x + w - 35 - fb_text_width_aa(fit, flat_font) : x + 5,
                                ty, fit, col, flat_font);
            }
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
            char fit[RF_BUTTON_LABEL_SIZE];
            fb_fit_text_aa(fit, sizeof(fit), disp, f, w - 6);
            int tw = fb_text_width_aa(fit, f);
            if (!confirming && has_btn_icon) {
                int max_isz = h - 6 - f->height;
                int isz = max_isz > 20 ? 20 : (max_isz < 14 ? 14 : max_isz);
                if (blit_png_file(x + (w - isz) / 2, y + 3, isz, isz, btn_icon_path)) {
                    int ty = y + h - f->height - 3;
                    if (!remote_marquee_draw(x + 3, ty, w - 6, disp, text_col, f, rtl))
                        fb_draw_text_aa(x + (w - tw) / 2, ty, fit, text_col, f);
                    continue;
                }
            }
            int ty = y + (h - f->height) / 2;
            if (confirming || !remote_marquee_draw(x + 3, ty, w - 6, disp, text_col, f, rtl))
                fb_draw_text_aa(x + (w - tw) / 2, ty, fit, text_col, f);
        } else {
            bool icon_drawn = false;
            if (!confirming && has_btn_icon) {
                icon_drawn = blit_png_file(rtl ? x+w-30 : x+8, y + (h - 22) / 2, 22, 22, btn_icon_path);
            }
            int tx = icon_drawn ? (x + 36) : (x + 10);
            int max_tw = (x + w - 8) - tx;
            if (rtl) max_tw -= 2; /* match the mirrored 10px text inset */
            if (w_enum == RF_BTN_WIDTH_FULL && is_sel) max_tw -= 14;
            char fit[RF_BUTTON_LABEL_SIZE];
            fb_fit_text_aa(fit, sizeof(fit), disp, f, max_tw > 12 ? max_tw : 12);
            int ty = y + (h - f->height) / 2;
            int right = icon_drawn ? x + w - 36 : x + w - 10;
            int left = rtl ? right - max_tw : tx;
            bool moving = !confirming && remote_marquee_draw(left, ty, max_tw, disp, text_col, f, rtl);
            if (moving) {
                /* The complete label was drawn inside its own text viewport. */
            } else if (rtl) {
                int right = icon_drawn ? x+w-36 : x+w-10;
                fb_draw_text_aa(right-fb_text_width_aa(fit,f),ty,fit,text_col,f);
            } else if (w_enum == RF_BTN_WIDTH_HALF && !icon_drawn) {
                int tw = fb_text_width_aa(fit, f);
                fb_draw_text_aa(x + (w - tw) / 2, ty, fit, text_col, f);
            } else {
                fb_draw_text_aa(tx, ty, fit, text_col, f);
            }
            if (w_enum == RF_BTN_WIDTH_FULL && is_sel && !confirming) {
                fb_draw_text_aa(rtl ? x+8 : x+w-16, y + (h - g_font_title.height) / 2, rtl ? "<" : ">", RGB_CYAN, &g_font_title);
            }
        }
    }
    fb_clip_reset();
    render_list_scrollbar();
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

int browser_page_size(void) {
    int rows = (ui_content_bottom() - browser_list_y() + LIST_ROW_GAP) /
               ui_list_row_pitch();
    return rows > 0 ? rows : 1;
}

int browser_list_y(void) {
    if (g_browse_dev < 0) return UI_CONTENT_Y;
    int below_heading = SETTINGS_HEADING_Y + g_font_title.height + 4;
    return below_heading > SETTINGS_LIST_Y ? below_heading : SETTINGS_LIST_Y;
}

/* The screen showing the activity card a device was opened from, or -1 */
static int s_card_view = -1;

void open_device_browser(void) {
    ui_clear_activity_confirm();
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = -1;
    g_browse_sel = 0;
    s_card_view = -1;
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
    }
}

void device_browser_move(int delta) {
    int n = browser_item_count();
    if (n > 0) g_browse_sel = ((g_browse_sel + delta) % n + n) % n;
}

/* Open a device from the list, or send the chosen command to the Hub */
void device_browser_activate(int n) {
    if (n < 0 || n >= browser_item_count()) return;
    g_browse_sel = n;
    if (g_browse_dev < 0) {
        g_browse_dev = n;
        g_browse_sel = 0;
        return;
    }
    const rf_dev_cmd_t *c = browser_cmd(n);
    if (!c || g_rf_fd < 0) return;
    uint8_t payload[25] = {0};
    memcpy(payload, g_rf_devices[g_browse_dev].id, strnlen(g_rf_devices[g_browse_dev].id, 4));
    payload[4] = c->cmd_idx;
    memcpy(&payload[5], c->name, strnlen(c->name, 20));
    rf_frame_t f;
    rf_build_frame(&f, g_remote_slot, RF_MSG_DEVICE_CMD_INDEX, ++g_tx_seq, 0, payload, sizeof(payload));
    rf_send_frame(&f);
    printf("[*] RF TX DEVICE_CMD_INDEX: dev=%s idx=%d cmd=%s\n", g_rf_devices[g_browse_dev].id, c->cmd_idx, c->name);
}

/* Device-category line art must contrast with the light device page. */
static bool browser_icon(int x, int y, int size, const char *path) {
    /* Uploaded artwork may be a photograph; retain it exactly as selected. */
    if (g_theme.flat_rows && !strstr(path, "/assets/custom/"))
        return blit_png_file_tinted(x, y, size, size, path, 0x18e3);
    return blit_png_file(x, y, size, size, path);
}

/* Render the device list, or the browsed device's heading and commands */
void render_device_browser_view(void) {
    if (g_browse_dev >= g_rf_device_count) g_browse_dev = -1;
    int start_y = browser_list_y();
    int card_h = ui_list_row_h();
    int pitch = ui_list_row_pitch();
    int total = browser_item_count();
    if (g_theme.flat_rows && total > 0)
        fb_fill_rect(0, UI_CONTENT_Y, FB_WIDTH, ui_content_bottom() - UI_CONTENT_Y, 0xef7d);
    if (g_browse_sel >= total) g_browse_sel = 0;

    if (g_browse_dev >= 0) {
        char fit[RF_NAME_SIZE];
        fb_draw_text_aa(14, SETTINGS_HEADING_Y, fb_fit_text_aa(fit, sizeof(fit), g_rf_devices[g_browse_dev].name, &g_font_title, FB_WIDTH - 28), g_theme.flat_rows && total > 0 ? 0x18e3 : RGB_CYAN, &g_font_title);
        if (total <= 0) {
            fb_draw_text_aa(14, start_y + 10, tr(STR_CONFIGURE_IN_WEBUI), RGB_TEXT_MUTED, &g_font_main);
            return;
        }
    }

    if (total <= 0) {
        fb_draw_text_aa(8, start_y + 20, tr(STR_NO_DEVICES), RGB_WHITE, &g_font_title);
        fb_draw_text_aa(8, start_y + 45, tr(STR_CONFIGURE_IN_WEBUI), RGB_CYAN, &g_font_main);
        return;
    }

    list_geom_t g;
    list_geometry(&g);
    int scroll = list_scroll_offset();
    int first = scroll > 0 ? scroll / pitch : 0;
    fb_clip_rows(g.y, g.y + g.view_h);
    for (int idx = first; idx < total; idx++) {
        int y = start_y + idx * pitch - scroll;
        if (y >= g.y + g.view_h) break;
        bool is_sel = (idx == g_browse_sel);
        const rf_dev_cmd_t *c = (g_browse_dev >= 0) ? browser_cmd(idx) : NULL;
        char command_label[23];
        remote_command_display_copy(command_label, sizeof(command_label), c ? c->name : "");
        const char *label = (g_browse_dev < 0) ? g_rf_devices[idx].name : command_label;

        if(g_theme.flat_rows)fb_fill_rect(8,y+card_h-1,224,1,0xbdf7);
        else fb_fill_rect(8, y, FB_WIDTH - 16, card_h, is_sel ? RGB_CARD_SEL : RGB_CARD);
        if(!g_theme.flat_rows)fb_draw_rect(8, y, FB_WIDTH - 16, card_h, is_sel ? RGB_TEAL : g_theme.pal.outline);

        if (g_theme.flat_rows && is_sel && (g_physical_nav_enabled || !g_touch_enabled))
            fb_fill_rect(0, y, 4, card_h, 0x18e3);

        /* Device images are 45 px line art, drawn at 28 px; command glyphs stay at 22 px */
        int icon_size = g_browse_dev < 0 ? 28 : 22;
        char dev_icon_path[128] = {0};
        bool has_icon = false;
        if (g_browse_dev < 0) {
            if (resolve_device_icon(g_rf_devices[idx].icon_id, g_rf_devices[idx].icon, g_rf_devices[idx].name, g_rf_devices[idx].id, dev_icon_path, sizeof(dev_icon_path))) {
                has_icon = browser_icon(14, y + (card_h - icon_size) / 2, icon_size, dev_icon_path);
            }
        } else {
            if (resolve_button_icon(NULL, label, dev_icon_path, sizeof(dev_icon_path))) {
                has_icon = browser_icon(14, y + (card_h - icon_size) / 2, icon_size, dev_icon_path);
            }
        }

        int text_x = has_icon ? 14 + icon_size + 6 : 16;
        char fit[RF_NAME_SIZE];
        const font_aa_t *font = fb_list_font(g_theme.flat_rows ? &g_font_title : &g_font_main);
        fb_fit_text_aa(fit, sizeof(fit), label, font, FB_WIDTH - 30 - text_x);
        uint16_t col = fb_list_color(g_theme.flat_rows ? 0x18e3 : (is_sel ? RGB_WHITE : RGB_CYAN));
        bool moving = remote_marquee_draw(text_x, y + (card_h - font->height) / 2,
                                           FB_WIDTH - 30 - text_x, label, col, font, label_is_rtl(label));
        if (moving) {
            /* Text is clipped independently from the icon and navigation arrow. */
        } else if (label_is_rtl(label))
            fb_draw_text_aa(FB_WIDTH - 30 - fb_text_width_aa(fit, font),
                            y + (card_h - font->height) / 2, fit,
                            fb_list_color(g_theme.flat_rows ? 0x18e3 : (is_sel ? RGB_WHITE : RGB_CYAN)), font);
        else if (g_theme.flat_rows && g_list_text_size == 0)
            stock_label(text_x, y, FB_WIDTH - 30 - text_x, card_h, label, fb_list_color(0x18e3));
        else fb_draw_text_aa(text_x, y + (card_h - font->height) / 2, fit,
                            fb_list_color(g_theme.flat_rows ? 0x18e3 : (is_sel ? RGB_WHITE : RGB_CYAN)), font);
        if (g_browse_dev < 0) {
            fb_draw_text_aa(FB_WIDTH - 24, y + (card_h - g_font_title.height) / 2, ">", g_theme.flat_rows ? 0x18e3 : (is_sel ? RGB_CYAN : RGB_TEXT_MUTED), &g_font_title);
        }
    }
    fb_clip_reset();
    render_list_scrollbar();
}

/* A thumb at the right edge of the list, sized to the share of rows on screen */
void render_list_scrollbar(void) {
    list_geom_t g;
    if (!list_geometry(&g) || g.total_h <= g.view_h || g.total_h <= 0) return;
    int track = g.view_h;
    int max = g.total_h - g.view_h;
    int thumb = track * g.view_h / g.total_h;
    if (thumb < 16) thumb = 16;
    if (thumb > track) thumb = track;
    int scroll = list_scroll_offset();
    if (scroll < 0) scroll = 0;
    if (scroll > max) scroll = max;
    fb_fill_rect(FB_WIDTH - 5, g.y + (track - thumb) * scroll / max, 3, thumb, RGB_TEXT_MUTED);
}
