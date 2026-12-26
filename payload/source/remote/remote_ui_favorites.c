/* Customizable Favorites grid (3 horizontal x 4 vertical visible, scrollable when >12).
 * Mirrors Numpad grid proportions while showing larger icons with optional names (or icon-only),
 * supports physical rocker + Ha1 OK button navigation and per-button confirm. */
#include "remote_ui.h"
#include "remote_ui_scroll.h"
#include "remote_fb.h"
#include "remote_config.h"

#include <stdio.h>
#include <string.h>

#define FAV_COLS       3
#define FAV_VIS_ROWS   4
#define FAV_X          8
#define FAV_Y          66
#define FAV_GAP        6
#define FAV_CELL_H     57
#define FAV_ROW_PITCH  (FAV_CELL_H + FAV_GAP)
#define FAV_VIEW_H     (FAV_VIS_ROWS * FAV_ROW_PITCH - FAV_GAP)

static char s_fav_activity[sizeof(g_active_activity_id)];

bool favorites_open(void) {
    if (!remote_activity_running() || !activity_favorites_enabled()) return false;
    snprintf(s_fav_activity, sizeof(s_fav_activity), "%s", g_active_activity_id);
    g_current_view = VIEW_FAVORITES;
    int n = get_active_btn_count(RF_CTYPE_FAVORITE);
    if (g_fav_sel < 0 || g_fav_sel >= n) g_fav_sel = 0;
    return true;
}

bool favorites_is_for(const char *act_id) {
    return act_id && act_id[0] && strcmp(act_id, s_fav_activity) == 0;
}

#define FAV_NARROW_W   ((FB_WIDTH - 20 - (FAV_COLS - 1) * FAV_GAP) / FAV_COLS) /* clears the scrollbar */

static int fav_cell_h(void) {
    return ui_tile_h(FAV_NARROW_W, FAV_CELL_H);
}

int favorites_row_pitch(void) {
    return fav_cell_h() + FAV_GAP;
}

static int fav_cell_w(int count) {
    if (count > FAV_COLS * FAV_VIS_ROWS || fav_cell_h() > FAV_CELL_H) return FAV_NARROW_W;
    return (FB_WIDTH - 2 * FAV_X - (FAV_COLS - 1) * FAV_GAP) / FAV_COLS;
}

static void fav_cell_rect(int n, int count, int *x, int *y, int *w, int *h) {
    int cw = fav_cell_w(count);
    *x = FAV_X + (n % FAV_COLS) * (cw + FAV_GAP);
    *y = FAV_Y + (n / FAV_COLS) * favorites_row_pitch();
    *w = cw;
    *h = fav_cell_h();
}

void favorites_item_y(int idx, int *top_rel, int *bot_rel, int *total_h) {
    int n = get_active_btn_count(RF_CTYPE_FAVORITE);
    int rows = (n + FAV_COLS - 1) / FAV_COLS;
    if (total_h) *total_h = rows > 0 ? (rows * favorites_row_pitch() - FAV_GAP) : 0;
    int r = (idx >= 0 ? idx : 0) / FAV_COLS;
    if (top_rel) *top_rel = r * favorites_row_pitch();
    if (bot_rel) *bot_rel = r * favorites_row_pitch() + fav_cell_h();
}

int favorites_item_at(int x, int y, int scroll) {
    int n = get_active_btn_count(RF_CTYPE_FAVORITE);
    if (y < FAV_Y || y >= FAV_Y + FAV_VIEW_H + 6) return -1;
    for (int i = 0; i < n; i++) {
        int cx, cy, cw, ch;
        fav_cell_rect(i, n, &cx, &cy, &cw, &ch);
        int sy = cy - scroll;
        if (x >= cx && x < cx + cw && y >= sy && y < sy + ch) return i;
    }
    return -1;
}

void favorites_press(int n) {
    int count = get_active_btn_count(RF_CTYPE_FAVORITE);
    if (n < 0 || n >= count || !remote_activity_running()) return;
    g_fav_sel = n;
    execute_confirmable_btn(RF_CTYPE_FAVORITE, n);
}

void render_favorites_screen(void) {
    ui_label(14, UI_CONTENT_Y, 212, 28, tr(STR_FAVORITES), &g_font_title, RGB_TEAL, false);
    int total = get_active_btn_count(RF_CTYPE_FAVORITE);
    if (total <= 0) {
        fb_draw_text_aa(14, FAV_Y + 20, tr(STR_NO_COMMANDS), RGB_WHITE, &g_font_title);
        return;
    }

    list_geom_t g;
    int scroll = list_render_offset(VIEW_FAVORITES, &g);
    bool show_sel = ui_key_focus();
    bool page_icon_only = activity_favorites_icon_only();
    uint64_t now = get_monotonic_ms();

    fb_clip_rows(FAV_Y, FAV_Y + FAV_VIEW_H + 6);
    for (int i = 0; i < total; i++) {
        int cx, cy, cw, ch;
        fav_cell_rect(i, total, &cx, &cy, &cw, &ch);
        int y = cy - scroll;
        if (y + ch <= FAV_Y || y >= FAV_Y + FAV_VIEW_H + 6) continue;

        char label[RF_BUTTON_LABEL_SIZE] = {0}, icon_key[24] = {0};
        uint8_t bidx = 0, atype = 1, icon_only = 0, confirm = 0;
        uint16_t icon_id = 0;
        get_active_btn_item(RF_CTYPE_FAVORITE, i, label, sizeof(label), &bidx, &atype,
                            icon_key, sizeof(icon_key), &icon_id, NULL, &icon_only, &confirm);
        (void)bidx; (void)atype; (void)confirm;

        bool confirming = (g_confirm_pending_btn_ctype == RF_CTYPE_FAVORITE &&
                           g_confirm_pending_btn_idx == i &&
                           now < g_confirm_pending_btn_deadline_ms);
        bool sel = (i == g_fav_sel && show_sel);
        unsigned hold_pulse = 0;
        bool is_held = !confirming && screen_btn_is_held(RF_CTYPE_FAVORITE, i, false, &hold_pulse);
        if (confirming) ui_confirm_key(cx, y, cw, ch);
        else {
            ui_cell(cx, y, cw, ch, sel || is_held, is_held || ui_pressed(cx, y, cw, ch));
            if (is_held) ui_draw_hold_feedback(cx, y, cw, ch, hold_pulse);
            uint8_t ui_level = RF_UI_LEVEL_NONE;
            uint8_t ui_state = get_active_btn_ui_state(RF_CTYPE_FAVORITE, i, &ui_level);
            ui_draw_state_mark(cx, y, cw, ch, ui_state, ui_level, false);
        }

        char icon_path[128] = {0};
        bool has_icon = resolve_button_icon_id(icon_id, icon_path, sizeof(icon_path)) ||
                        resolve_button_icon(icon_key, label, icon_path, sizeof(icon_path));

        const char *disp = confirming ? tr(STR_CONFIRM_QUESTION) : label;
        bool hide_text = !confirming && (page_icon_only || icon_only) && has_icon;

        if (hide_text) {
            int sz = (ch < cw ? ch : cw) - 6;
            if (sz < 36) sz = 36;
            if (blit_png_file(cx + (cw - sz) / 2, y + (ch - sz) / 2, sz, sz, icon_path)) {
                continue;
            }
        }

        if (ch >= cw && has_icon && !confirming && ui_draw_tile(cx, y, cw, ch, icon_path, disp, RGB_WHITE)) continue;

        const font_aa_t *f = &g_font_main;
        char fit[RF_BUTTON_LABEL_SIZE];
        fb_fit_text_aa(fit, sizeof(fit), disp, f, cw - 6);
        int tw = fb_text_width_aa(fit, f);

        if (has_icon && !confirming) {
            int max_isz = ch - 8 - f->height;
            int isz = max_isz > 28 ? 28 : (max_isz < 18 ? 18 : max_isz);
            if (blit_png_file(cx + (cw - isz) / 2, y + 4, isz, isz, icon_path)) {
                fb_draw_text_aa(cx + (cw - tw) / 2, y + ch - f->height - 4, fit,
                                sel ? RGB_WHITE : RGB_CYAN, f);
                continue;
            }
        }

        ui_label(cx + 4, y, cw - 8, ch, disp, f, confirming ? RGB_YELLOW : RGB_WHITE, true);
    }
    fb_clip_reset();
    render_scroll_thumb(&g, scroll);
}
