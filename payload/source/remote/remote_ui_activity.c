/* The activity screen's hero card: shown when the running activity has no screen
 * buttons, it confirms what is running and which devices it uses. The carousel home layout
 * draws the same card for each activity. */
#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_transition.h"
#include "remote_config.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define HERO_ICON 70  /* the largest stock activity image */
#define HERO_DEVICE_ROWS 4
#define HERO_DEVICE_ICON 28  /* the stock device images are 45 px */

static bool card_shows_now_playing(const rf_activity_t *act) {
    return act &&
           strcmp(act->id, g_active_activity_id) == 0 &&
           ((g_current_view == VIEW_DEVICES && get_active_btn_count(RF_CTYPE_SCREEN_BTN) <= 0) ||
            (g_current_view == VIEW_ACTIVITIES && home_layout_is_carousel() &&
             g_confirm_pending_idx < 0)) &&
           g_now_playing.state != RF_NP_STOPPED &&
           g_now_playing.title[0] != '\0';
}

/* Leave room for the activity mark and its status even with an overflow
 * row. Use taller touch targets when the activity only has a few devices. */
static int device_row_height(const rf_activity_t *act) {
    if (card_shows_now_playing(act))
        return act->dev_count <= 2 ? 38 : act->dev_count == 3 ? 34 : 29;
    return act->dev_count <= 3 ? 40 : act->dev_count == 4 ? 34 : 30;
}

static int np_matching_dev_idx(const rf_activity_t *act) {
    if (!g_now_playing.device_id[0]) return -1;
    if (act) {
        for (int i = 0; i < act->dev_count && i < MAX_RF_DEVICES; i++) {
            uint8_t di = act->devs[i];
            if (di < g_rf_device_count && strcmp(g_rf_devices[di].id, g_now_playing.device_id) == 0)
                return (int)di;
        }
    }
    for (int i = 0; i < g_rf_device_count; i++) {
        if (strcmp(g_rf_devices[i].id, g_now_playing.device_id) == 0) return i;
    }
    return -1;
}

static void np_draw_mini_status(int x, int cy, uint16_t col, uint8_t state) {
    if (state == RF_NP_PLAYING) {
        static const int k_h[3] = { 4, 9, 6 };
        for (int i = 0; i < 3; i++)
            fb_fill_rect(x + i * 3, cy - k_h[i] / 2, 2, k_h[i], col);
    } else if (state == RF_NP_PAUSED) {
        fb_fill_rect(x + 1, cy - 4, 2, 8, col);
        fb_fill_rect(x + 5, cy - 4, 2, 8, col);
    }
}

static void draw_now_playing_card(const rf_activity_t *act, int x, int card_y, int card_bot, int np_dev_idx) {
    bool is_light = (g_theme.pal.bg > 0x7FFF);
    uint16_t accent = (g_now_playing.state == RF_NP_PLAYING) ? RGB_TEAL :
                      (g_now_playing.state == RF_NP_PAUSED)  ? RGB_YELLOW : RGB_TEXT_MUTED;
    uint16_t track_col = is_light ? fb_mix(RGB_BG, RGB_TEXT_MUTED, 8) : fb_mix(RGB_BG, RGB_WHITE, 6);
    uint16_t pill_bg = is_light ? fb_mix(RGB_CARD, accent, 5) : fb_mix(RGB_BG, accent, 7);
    uint16_t pill_fg = is_light ? fb_mix(accent, RGB_TEXT_MUTED, 8) : fb_mix(accent, RGB_WHITE, 12);

    int cx = x + 6;
    int cw = FB_WIDTH - 12;
    card_y += 4;
    int ch = card_bot - card_y - 2;
    bool compact = ch < 124;

    if (g_theme.glass_rows && g_has_wallpaper) {
        fb_glass_card(cx, card_y, cw, ch, RGB_CARD);
    } else {
        uint16_t edge = fb_mix(RGB_CARD_BORDER, accent, is_light ? 6 : 8);
        uint16_t top = is_light ? RGB_CARD : fb_mix(RGB_CARD, accent, 3);
        uint16_t bot = is_light ? fb_mix(RGB_CARD, RGB_BG, 2) : fb_mix(RGB_BG, RGB_CARD, 22);
        fb_round(cx, card_y, cw, ch, 10, edge, fb_mix(edge, RGB_CARD_BORDER, 16));
        fb_round(cx + 1, card_y + 1, cw - 2, ch - 2, 9, top, bot);
    }

    int pad_x = 10;
    int pad_y = compact ? 5 : 8;
    int ix = cx + pad_x;
    int iw = cw - 2 * pad_x;

    const font_aa_t *f_meta = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;

    /* Row 1: Right-aligned status pill */
    const char *st_lbl = (g_now_playing.state == RF_NP_PLAYING) ? "Playing" : "Paused";
    int st_tw = fb_text_width_aa(st_lbl, f_meta);
    int pill_h = compact ? 18 : 22;
    int pill_w = 20 + st_tw + 8;
    int pill_x = ix + iw - pill_w;
    int row1_y = card_y + pad_y;
    int row1_h = pill_h;

    uint16_t pill_edge = fb_mix(pill_bg, accent, is_light ? 9 : 12);
    fb_round(pill_x, row1_y, pill_w, pill_h, pill_h / 2, pill_edge, pill_edge);
    fb_round(pill_x + 1, row1_y + 1, pill_w - 2, pill_h - 2, pill_h / 2 - 1, pill_bg, pill_bg);
    np_draw_mini_status(pill_x + 8, row1_y + pill_h / 2, pill_fg, g_now_playing.state);
    fb_draw_text_aa(pill_x + 20, row1_y + (pill_h - f_meta->height) / 2, st_lbl, pill_fg, f_meta);

    /* Row 1: Left-aligned device/source icon + label */
    char src_icon[128] = {0};
    bool has_src_icon = false;
    if (np_dev_idx >= 0 && np_dev_idx < g_rf_device_count) {
        const rf_device_t *nd = &g_rf_devices[np_dev_idx];
        has_src_icon = resolve_device_icon(nd->icon_id, nd->icon, nd->name, nd->id, src_icon, sizeof(src_icon)) &&
                       blit_png_file(ix, row1_y, row1_h, row1_h, src_icon);
    }
    if (!has_src_icon && act) {
        resolve_activity_icon_for_id(act->id, act->icon_id, act->icon, act->name, src_icon, sizeof(src_icon));
        if (src_icon[0]) has_src_icon = fb_activity_icon(ix, row1_y, row1_h, src_icon, true);
    }
    const char *app_name = g_now_playing.app[0] ? g_now_playing.app : "";
    bool app_only = (app_name[0] && g_now_playing.title[0] && strcasecmp(g_now_playing.title, app_name) == 0);
    const char *src_name = (!app_only && app_name[0]) ? app_name :
                           (np_dev_idx >= 0 ? g_rf_devices[np_dev_idx].name :
                            (app_name[0] ? app_name : (act ? act->name : "")));
    int sx = ix + (has_src_icon ? row1_h + 5 : 0);
    int src_max_w = pill_x - 6 - sx;
    if (src_max_w > 12 && src_name[0]) {
        char fit_src[48];
        const font_aa_t *source = g_font_main.height <= row1_h &&
            fb_text_width_aa(src_name, &g_font_main) <= src_max_w ? &g_font_main : f_meta;
        fb_fit_text_aa(fit_src, sizeof(fit_src), src_name, source, src_max_w);
        fb_draw_text_aa(sx, row1_y + (row1_h - source->height) / 2, fit_src, RGB_WHITE, source);
    }

    /* Bottom scrubber / live row geometry */
    uint32_t el = np_live_elapsed();
    uint32_t dur = g_now_playing.duration_s;
    bool show_bot = (dur > 0) || (el > 0) || !app_only;
    int bot_block_h = (dur > 0) ? (4 + 5 + f_meta->height) : (show_bot ? f_meta->height : 0);
    int bot_y = card_y + ch - pad_y - bot_block_h;

    /* Middle: Title (1-2 wrapped lines) + deduplicated subtitle, vertically centered */
    int mid_y = row1_y + row1_h + (compact ? 4 : 6);
    int mid_h = bot_y - (compact ? 4 : 6) - mid_y;
    if (mid_h < f_meta->height) mid_h = f_meta->height;

    char sub[96] = {0};
    np_build_subtitle(sub, sizeof(sub), !g_now_playing.app[0]);
    if (src_name[0] && sub[0] && strcasecmp(sub, src_name) == 0) sub[0] = '\0';
    int sub_gap = compact ? 1 : 3;
    if (mid_h < 2 * f_meta->height + sub_gap + 1) sub[0] = 0;
    int sub_h = sub[0] ? (f_meta->height + sub_gap) : 0;

    const font_aa_t *cands[] = {
        ui_display_font(),
        &g_font_title,
        g_theme.font_title_base ? g_theme.font_title_base : &g_font_title,
        &g_font_main,
        f_meta
    };
    const font_aa_t *f_title = f_meta;
    char l1[96] = "", l2[96] = "";
    int lines = 0;
    for (int i = 0; i < (int)(sizeof(cands) / sizeof(cands[0])); i++) {
        int ln = fb_split_text(l1, l2, sizeof(l1), g_now_playing.title, cands[i], iw, false);
        int need_h = ln * (cands[i]->height + 1) + sub_h;
        if (ln > 0 && need_h <= mid_h) {
            f_title = cands[i];
            lines = ln;
            break;
        }
    }
    if (lines == 0) {
        f_title = (g_theme.font_title_base && g_theme.font_title_base->height + sub_h <= mid_h)
                  ? g_theme.font_title_base : f_meta;
        lines = fb_split_text(l1, l2, sizeof(l1), g_now_playing.title, f_title, iw, true);
        if (lines > 1 && lines * (f_title->height + 1) + sub_h > mid_h) {
            fb_fit_text_aa(l1, sizeof(l1), g_now_playing.title, f_title, iw);
            lines = 1;
        }
        if (lines < 1) lines = 1;
    }

    int title_h = lines * (f_title->height + 1);
    int content_h = title_h + sub_h;
    int ty = mid_y + (mid_h > content_h ? (mid_h - content_h) / 2 : 0);

    for (int i = 0; i < lines; i++) {
        const char *ln = i ? l2 : l1;
        char fit_ln[96];
        fb_fit_text_aa(fit_ln, sizeof(fit_ln), ln, f_title, iw);
        fb_draw_text_aa(ix, ty + i * (f_title->height + 1), fit_ln, RGB_WHITE, f_title);
    }
    if (sub[0]) {
        char fit_sub[96];
        fb_fit_text_aa(fit_sub, sizeof(fit_sub), sub, f_meta, iw);
        fb_draw_text_aa(ix, ty + title_h + sub_gap, fit_sub, RGB_TEXT_MUTED, f_meta);
    }

    /* Bottom scrubber + timestamps (or Live / elapsed) */
    if (dur > 0) {
        np_draw_progress(ix, bot_y, iw, 4, el, dur, accent, track_col);
        char te[16], td[16];
        np_format_time(te, sizeof(te), el);
        np_format_time(td, sizeof(td), dur);
        int ly = bot_y + 9;
        fb_draw_text_aa(ix, ly, te, RGB_TEXT_MUTED, f_meta);
        int dw = fb_text_width_aa(td, f_meta);
        fb_draw_text_aa(ix + iw - dw, ly, td, RGB_TEXT_MUTED, f_meta);
    } else if (show_bot) {
        if (el > 0) {
            char te[16];
            np_format_time(te, sizeof(te), el);
            fb_round(ix, bot_y + (f_meta->height - 5) / 2, 5, 5, 2, accent, accent);
            fb_draw_text_aa(ix + 10, bot_y, te, RGB_TEXT_MUTED, f_meta);
        } else {
            fb_round(ix, bot_y + (f_meta->height - 5) / 2, 5, 5, 2, accent, accent);
            fb_draw_text_aa(ix + 10, bot_y, "Live", RGB_TEXT_MUTED, f_meta);
        }
    }
}

/* The stock firmware keeps a 70 px image next to each *_small.png list icon */
static void large_icon_path(const char *small, char *out, size_t len) {
    snprintf(out, len, "%s", small);
    size_t n = strlen(out);
    const char *suffix = "_small.png";
    size_t sn = strlen(suffix);
    if (n <= sn || strcmp(out + n - sn, suffix) != 0) return;
    char large[160], fs[256];
    snprintf(large, sizeof(large), "%.*s.png", (int)(n - sn), out);
    if (access(remote_fs_path(large, fs, sizeof(fs)), R_OK) == 0) snprintf(out, len, "%s", large);
}

bool ui_activity_mark(int cx, int y, int size, const char *icon) {
    char large[160];
    large_icon_path(icon, large, sizeof(large));
    if (transition_stage_icon(large, cx, y + size/2, size)) return true;
    return fb_activity_icon(cx - size/2, y, size, large, true);
}

/* A playing indicator remains recognisable at low brightness and without
 * colour. It doesn't require a timer or a redraw on a resting remote. */
void ui_playing_mark(int x, int cy, uint16_t tint) {
    const int heights[] = {5, 10, 16, 8};
    for (int i = 0; i < 4; i++) fb_fill_rect(x + 4*i, cy - heights[i]/2, 2, heights[i], tint);
}

const rf_activity_t *rf_activity_by_id(const char *id) {
    for (int i = 0; i < g_rf_activity_count; i++) {
        if (strcmp(g_rf_activities[i].id, id) == 0) return &g_rf_activities[i];
    }
    return NULL;
}

/* The device rows sit at the bottom, the last device nearest the edge */
static int device_rows_y(const rf_activity_t *act, int bottom) {
    int rows = act->dev_count > HERO_DEVICE_ROWS ? HERO_DEVICE_ROWS + 1 : act->dev_count;
    return bottom - 8 - rows * device_row_height(act);
}

int activity_card_device_at(const rf_activity_t *act, int bottom, int y) {
    int ry = device_rows_y(act, bottom);
    if (y < ry) return -1;
    int i = (y - ry) / device_row_height(act);
    if (i >= act->dev_count || i >= HERO_DEVICE_ROWS || act->devs[i] >= g_rf_device_count) return -1;
    return act->devs[i];
}

void draw_activity_card(const rf_activity_t *act, int x, int bottom, const char *state, uint16_t state_color) {
    int rows = act->dev_count > HERO_DEVICE_ROWS ? HERO_DEVICE_ROWS + 1 : act->dev_count;
    int ry = device_rows_y(act, bottom);

    bool running = !strcmp(act->id, g_active_activity_id);
    bool np_mode = card_shows_now_playing(act);
    int np_dev_idx = np_mode ? np_matching_dev_idx(act) : -1;

    if (np_mode) {
        int card_bot = rows ? (ry - 2) : (bottom - 8);
        draw_now_playing_card(act, x, UI_CONTENT_Y, card_bot, np_dev_idx);
    } else {
        const font_aa_t *detail = g_theme.font_main_base;
        const font_aa_t *name = ui_display_font();
        int space = (rows ? ry - 6 : bottom) - UI_CONTENT_Y;
        int name_h = name->height;
        if (fb_text_width_aa(act->name, name) > FB_WIDTH - 20) {
            name = &g_font_title;
            name_h = name->height;
            /* A full device list still needs two lines for long names. Reserve
             * the status and a minimum mark, then take the largest fitting face. */
            if (fb_text_width_aa(act->name, name) > FB_WIDTH - 20) {
                int limit = space - (state ? detail->height + 4 : 0) - 30;
                if (2 * name->height > limit && g_theme.font_title_large &&
                    g_theme.font_title_large->height < name->height) name = g_theme.font_title_large;
                if (2 * name->height > limit) name = g_theme.font_title_base;
                name_h = name->height * (2 * name->height <= limit ? 2 : 1);
            }
        }
        int labels = name_h + (state ? detail->height + 4 : 0);
        int size = space - labels - 14;
        if (size > HERO_ICON) size = HERO_ICON;
        if (size < 22) size = 22;
        int y = UI_CONTENT_Y + (space - size - 4 - labels) / 2;

        char icon[128] = {0};
        resolve_activity_icon_for_id(act->id, act->icon_id, act->icon, act->name, icon, sizeof(icon));
        if (!ui_activity_mark(x + FB_WIDTH/2, y, size, icon)) {
            fb_draw_rect(x + FB_WIDTH / 2 - 16, y + size / 2 - 11, 32, 21, RGB_TEXT_MUTED);
            fb_fill_rect(x + FB_WIDTH / 2 - 6, y + size / 2 + 12, 12, 2, RGB_TEXT_MUTED);
        }
        y += size + 4;
        if (name == ui_display_font() && name_h == name->height)
            transition_stage_name(act->name, y);
        ui_label(x + 10, y, FB_WIDTH - 20, name_h, act->name, name, RGB_WHITE, true);
        if (state) {
            y += name_h + 4;
            int lead = running && state_color == RGB_GREEN ? 21 : 0;
            int w = fb_text_width_aa(state, detail);
            if (w > FB_WIDTH - 20 - lead) w = FB_WIDTH - 20 - lead;
            int sx = x + (FB_WIDTH - w - lead) / 2;
            if (lead) ui_playing_mark(sx, y + detail->height/2, state_color);
            ui_label(sx + lead, y, w, detail->height, state, detail, state_color, true);
        }
    }

    if (act->dev_count > 0) {
        int row_h = device_row_height(act);
        bool is_light = (g_theme.pal.bg > 0x7FFF);
        uint16_t np_accent = (g_now_playing.state == RF_NP_PLAYING) ? RGB_TEAL :
                             (g_now_playing.state == RF_NP_PAUSED)  ? RGB_YELLOW : RGB_TEXT_MUTED;
        /* Keep the equipment rows at a common size whenever one step
         * down accommodates all of them. */
        const font_aa_t *device = ui_device_font();
        const font_aa_t *medium = g_theme.font_title_large;
        if (medium && medium->height < device->height) {
            for (int i = 0; i < act->dev_count && i < HERO_DEVICE_ROWS; i++) {
                if (act->devs[i] >= g_rf_device_count) continue;
                const char *label = g_rf_devices[act->devs[i]].name;
                int extra = (np_mode && (int)act->devs[i] == np_dev_idx) ? 18 : 0;
                if (fb_text_width_aa(label, device) > FB_WIDTH - (running ? 71 + extra : 65)) device = medium;
            }
        }
        if (!np_mode) fb_fill_rect(x + 14, ry - 2, FB_WIDTH - 28, 1, RGB_DIVIDER);
        for (int i = 0; i < act->dev_count && i < HERO_DEVICE_ROWS; i++, ry += row_h) {
            if (act->devs[i] >= g_rf_device_count) continue;
            const rf_device_t *d = &g_rf_devices[act->devs[i]];
            bool is_np_row = np_mode && ((int)act->devs[i] == np_dev_idx);
            if (running && ui_pressed(x, ry, FB_WIDTH, row_h)) {
                ui_row(x + 8, ry, FB_WIDTH - 16, row_h, false, true, false);
            } else if (is_np_row) {
                uint16_t row_bg = is_light ? fb_mix(RGB_CARD, np_accent, 5) : fb_mix(RGB_BG, np_accent, 6);
                fb_round(x + 5, ry + 1, FB_WIDTH - 10, row_h - 2, 8,
                         fb_mix(row_bg, np_accent, 5), row_bg);
                fb_round(x + 5, ry + 6, 3, row_h - 12, 1, np_accent, np_accent);
            }
            char dpath[128] = {0};
            bool has_icon = resolve_device_icon(d->icon_id, d->icon, d->name, d->id, dpath, sizeof(dpath)) &&
                            blit_png_file(x + 12, ry + (row_h - HERO_DEVICE_ICON)/2, HERO_DEVICE_ICON, HERO_DEVICE_ICON, dpath);
            int tx = x + (has_icon ? 49 : 16);
            int right_pad = running ? (is_np_row ? 38 : 22) : 16;
            ui_label(tx, ry, x + FB_WIDTH - right_pad - tx, row_h, d->name,
                     device, running ? RGB_WHITE : RGB_TEXT_MUTED, false);
            if (is_np_row) np_draw_mini_status(x + FB_WIDTH - 32, ry + row_h / 2, np_accent, g_now_playing.state);
            if (running) fb_chevron(x + FB_WIDTH - 14, ry + row_h / 2, false, RGB_TEXT_MUTED);
        }
        if (act->dev_count > HERO_DEVICE_ROWS) {
            char more[24];
            snprintf(more, sizeof(more), "+%d", act->dev_count - HERO_DEVICE_ROWS);
            fb_draw_text_aa(x + 16 + HERO_DEVICE_ICON + 10, ry + (row_h - g_font_main.height) / 2, more, RGB_TEXT_MUTED, &g_font_main);
        }
    }
}

/* Returns false when no activity is running, so the caller can show its empty state */
bool render_activity_hero(void) {
    const rf_activity_t *act = remote_activity_running() ? rf_activity_by_id(g_active_activity_id) : NULL;
    if (!act) return false;
    draw_activity_card(act, 0, activity_screen_bottom(), tr(STR_ACTIVE), RGB_GREEN);
    return true;
}
