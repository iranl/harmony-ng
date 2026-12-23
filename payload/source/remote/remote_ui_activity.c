/* The activity screen's hero card: shown when the running activity has no screen
 * buttons, it confirms what is running and which devices it uses. The carousel home layout
 * draws the same card for each activity. */
#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_transition.h"
#include "remote_config.h"
#include "remote_ha.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define HERO_ICON 70  /* the largest stock activity image */
#define HERO_DEVICE_ICON 28  /* the stock device images are 45 px */
static bool card_shows_now_playing(const rf_activity_t *act) {
    return act &&
           strcmp(act->id, g_active_activity_id) == 0 &&
           ((ui_render_view() == VIEW_DEVICES && get_active_btn_count(RF_CTYPE_SCREEN_BTN) <= 0) ||
            (ui_render_view() == VIEW_ACTIVITIES && home_layout_is_carousel() &&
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

int np_matching_dev_idx(const rf_activity_t *act) {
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
    } else {
        fb_fill_rect(x, cy - 1, 2, 2, col);
        fb_fill_rect(x + 3, cy - 1, 2, 2, col);
        fb_fill_rect(x + 6, cy - 1, 2, 2, col);
    }
}

/* The receiver's values close the media card while something plays; its row is then a row like the
 * others. The carousel's card has no page of its own, and keeps to what plays. */
static bool card_has_sound(void) {
    return g_receiver.shown && ui_render_view() == VIEW_DEVICES;
}

/* What plays, and how it sounds: the source, the title and the programme, the time, and on a
 * darker foot the receiver's level, sound mode and signal. */
static void draw_now_playing_card(const rf_activity_t *act, int x, int card_y, int card_bot, int np_dev_idx) {
    bool is_light = (g_theme.pal.bg > 0x7FFF);
    uint16_t accent = (g_now_playing.state == RF_NP_PLAYING) ? RGB_TEAL :
                      (g_now_playing.state == RF_NP_PAUSED)  ? RGB_YELLOW : RGB_TEXT_MUTED;
    uint16_t track_col = is_light ? fb_mix(RGB_BG, RGB_TEXT_MUTED, 8) : fb_mix(RGB_BG, RGB_WHITE, 6);
    const font_aa_t *f = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;

    int cx = x + 6, cw = FB_WIDTH - 12;
    card_y += 4;
    int ch = card_bot - card_y - 2;
    ui_panel(cx, card_y, cw, ch, false);
    int ix = cx + 12, iw = cw - 24;
    int bottom = card_y + ch - 2;

    if (card_has_sound()) {
        /* Two lines when the card has the height, else one */
        int fh = 2 * f->height + 9;
        if (ch - fh < 86) fh = f->height + 8;
        int fy = bottom - fh;
        uint16_t foot = is_light ? fb_mix(RGB_CARD, RGB_BG, 26) : fb_mix(RGB_CARD, RGB_BLACK, 13);
        fb_round(cx + 1, bottom - 22, cw - 2, 22, 11, foot, foot);
        fb_fill_rect(cx + 1, fy, cw - 2, fh - 11, foot);
        fb_fill_rect(cx + 1, fy, cw - 2, 1, fb_mix(RGB_CARD_BORDER, accent, 6));
        draw_receiver_sound(ix, fy + 1, iw, fh - 2);
        bottom = fy;
    }
    int room = bottom - card_y;
    bool compact = room < 100;
    int pad = compact ? 6 : 9;

    /* The source, and at the right whether it plays: three bars, or the word when it doesn't */
    int row_y = card_y + pad, row_h = f->height > 16 ? f->height : 16;
    const char *word = g_now_playing.state == RF_NP_PAUSED ? "Paused" : "";
    int word_w = word[0] ? fb_text_width_aa(word, f) + 5 : 0;
    int mark_x = ix + iw - 8 - word_w;
    np_draw_mini_status(mark_x, row_y + row_h / 2, accent, g_now_playing.state);
    if (word[0]) fb_draw_text_aa(mark_x + 13, row_y + (row_h - f->height) / 2, word, accent, f);

    char icon[128] = {0};
    bool has_icon = false;
    if (np_dev_idx >= 0 && np_dev_idx < g_rf_device_count) {
        const rf_device_t *nd = &g_rf_devices[np_dev_idx];
        has_icon = resolve_device_icon(nd->icon_id, nd->icon, nd->name, nd->id, icon, sizeof(icon)) &&
                   blit_png_file(ix, row_y, row_h, row_h, icon);
    }
    if (!has_icon && act) {
        resolve_activity_icon_for_id(act->id, act->icon_id, act->icon, act->name, icon, sizeof(icon));
        if (icon[0]) has_icon = fb_activity_icon(ix, row_y, row_h, icon, true);
    }
    const char *app = g_now_playing.app;
    bool app_only = app[0] && strcasecmp(g_now_playing.title, app) == 0;
    const char *src = !app_only && app[0] ? app : np_dev_idx >= 0 ? g_rf_devices[np_dev_idx].name :
                      app[0] ? app : act ? act->name : "";
    int sx = ix + (has_icon ? row_h + 6 : 0);
    char fit[96];
    if (mark_x - 8 - sx > 12 && src[0]) {
        fb_fit_text_aa(fit, sizeof(fit), src, f, mark_x - 8 - sx);
        fb_draw_text_aa(sx, row_y + (row_h - f->height) / 2, fit, RGB_TEXT_MUTED, f);
    }

    /* The time in one line: where it is, the track, how long it is */
    uint32_t el = np_live_elapsed(), dur = g_now_playing.duration_s;
    bool has_time = dur > 0 || el > 0 || !app_only;
    int time_y = bottom - pad + (compact ? 2 : 1) - f->height;
    if (dur > 0) {
        char te[16], td[16];
        np_format_time(te, sizeof(te), el);
        np_format_time(td, sizeof(td), dur);
        int ew = fb_text_width_aa(te, f), dw = fb_text_width_aa(td, f);
        fb_draw_text_aa(ix, time_y, te, RGB_WHITE, f);
        fb_draw_text_aa(ix + iw - dw, time_y, td, RGB_TEXT_MUTED, f);
        np_draw_progress(ix + ew + 8, time_y + f->height / 2 - 1, iw - ew - dw - 16, 4, el, dur, accent, track_col);
    } else if (has_time) {
        char te[16] = "";
        if (el > 0) np_format_time(te, sizeof(te), el);
        const char *t = te[0] ? te : "Live";
        fb_round(ix, time_y + (f->height - 5) / 2, 5, 5, 2, accent, accent);
        fb_draw_text_aa(ix + 11, time_y, t, RGB_TEXT_MUTED, f);
    }

    /* The title in the largest face that fits, up to two lines, over the programme */
    int mid_y = row_y + row_h + (compact ? 1 : 3);
    int mid_h = (has_time ? time_y : bottom - pad) - (compact ? 1 : 4) - mid_y;
    char sub[96] = {0};
    np_build_subtitle(sub, sizeof(sub), !app[0]);
    if (sub[0] && strcasecmp(sub, src) == 0) sub[0] = '\0';
    if (mid_h < 2 * f->height + 1) sub[0] = '\0';
    int sub_h = sub[0] ? f->height + 1 : 0;
    const font_aa_t *faces[] = { ui_display_font(), &g_font_title,
                                 g_theme.font_title_base ? g_theme.font_title_base : &g_font_title, &g_font_main, f };
    const font_aa_t *face = f;
    char line[2][96] = { "", "" };
    int lines = 0;
    for (size_t i = 0; i < sizeof(faces) / sizeof(faces[0]) && !lines; i++) {
        int n = fb_split_text(line[0], line[1], sizeof(line[0]), g_now_playing.title, faces[i], iw, false);
        if (n > 0 && n * (faces[i]->height + 1) + sub_h <= mid_h) {
            face = faces[i];
            lines = n;
        }
    }
    if (!lines) { /* one line, cut */
        if (g_theme.font_title_base && g_theme.font_title_base->height + sub_h <= mid_h) face = g_theme.font_title_base;
        snprintf(line[0], sizeof(line[0]), "%s", g_now_playing.title);
        lines = 1;
    }
    int ty = mid_y + (mid_h - lines * (face->height + 1) - sub_h) / 2;
    for (int i = 0; i < lines; i++, ty += face->height + 1) {
        fb_fit_text_aa(fit, sizeof(fit), line[i], face, iw);
        fb_draw_text_aa(ix, ty, fit, RGB_WHITE, face);
    }
    if (sub[0]) {
        fb_fit_text_aa(fit, sizeof(fit), sub, f, iw);
        fb_draw_text_aa(ix, ty, fit, RGB_TEXT_MUTED, f);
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
        draw_now_playing_card(act, x, UI_CONTENT_Y, rows ? ry - 2 : bottom - 8, np_dev_idx);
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
        /* Keep the equipment rows at a common size whenever one step
         * down accommodates all of them. */
        const font_aa_t *device = ui_device_font();
        const font_aa_t *medium = g_theme.font_title_large;
        if (medium && medium->height < device->height) {
            for (int i = 0; i < act->dev_count && i < HERO_DEVICE_ROWS; i++) {
                if (act->devs[i] >= g_rf_device_count) continue;
                const char *label = g_rf_devices[act->devs[i]].name;
                int extra = (np_mode && (int)act->devs[i] == np_dev_idx) ? 16 : 0;
                if (fb_text_width_aa(label, device) > FB_WIDTH - (running ? 71 + extra : 65)) device = medium;
            }
        }
        if (!np_mode) fb_fill_rect(x + 14, ry - 2, FB_WIDTH - 28, 1, RGB_DIVIDER);
        for (int i = 0; i < act->dev_count && i < HERO_DEVICE_ROWS; i++, ry += row_h) {
            if (act->devs[i] >= g_rf_device_count) continue;
            const rf_device_t *d = &g_rf_devices[act->devs[i]];
            if (running && ui_pressed(x, ry, FB_WIDTH, row_h))
                ui_row(x + 8, ry, FB_WIDTH - 16, row_h, false, true, false);
            char dpath[128] = {0};
            bool has_icon = resolve_device_icon_ha(d->icon_id, d->icon, d->name, d->id, remote_ha_group(act->devs[i]), dpath, sizeof(dpath)) &&
                            blit_png_file(x + 12, ry + (row_h - HERO_DEVICE_ICON)/2, HERO_DEVICE_ICON, HERO_DEVICE_ICON, dpath);
            int tx = x + (has_icon ? 49 : 16);
            bool is_np_row = np_mode && (int)act->devs[i] == np_dev_idx;
            int right_pad = running ? (is_np_row ? 38 : 22) : 16;
            if (running && !(np_mode && card_has_sound()) && receiver_row_is(d->id)) {
                /* The receiver's row says what the receiver does: level at the right, mode and signal below */
                const font_aa_t *sf = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
                const font_aa_t *nf = device;
                char detail[96];
                int right = x + FB_WIDTH - right_pad;
                receiver_detail_text(detail, sizeof(detail), sf, right - tx);
                if (detail[0] && nf->height + sf->height > row_h && g_theme.font_title_base) nf = g_theme.font_title_base;
                bool below = detail[0] && nf->height + sf->height <= row_h + 2;
                if (!below) nf = device;
                int top = below ? ry + (row_h - nf->height - sf->height) / 2 : ry;
                int name_h = below ? nf->height : row_h;
                int lw = draw_receiver_level(right, top + name_h / 2, nf);
                ui_label(tx, top, right - tx - (lw ? lw + 8 : 0), name_h, d->name, nf, RGB_WHITE, false);
                if (below) fb_draw_text_aa(tx, top + nf->height, detail, RGB_TEXT_MUTED, sf);
            } else ui_label(tx, ry, x + FB_WIDTH - right_pad - tx, row_h, d->name,
                            device, running ? RGB_WHITE : RGB_TEXT_MUTED, false);
            if (is_np_row) np_draw_mini_status(x + FB_WIDTH - 32, ry + row_h / 2,
                                               g_now_playing.state == RF_NP_PLAYING ? RGB_TEAL : RGB_YELLOW, g_now_playing.state);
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
