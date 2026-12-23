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
#include <unistd.h>

#define HERO_ICON 70  /* the largest stock activity image */
#define HERO_DEVICE_ICON 28  /* the stock device images are 45 px */
/* Leave room for the activity mark and its status even with an overflow
 * row. Use taller touch targets when the activity only has a few devices. */
static int device_row_height(const rf_activity_t *act) {
    return act->dev_count <= 3 ? 40 : act->dev_count == 4 ? 34 : 30;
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
                if (fb_text_width_aa(label, device) > FB_WIDTH - (running ? 71 : 65)) device = medium;
            }
        }
        fb_fill_rect(x + 14, ry - 2, FB_WIDTH - 28, 1, RGB_DIVIDER);
        for (int i = 0; i < act->dev_count && i < HERO_DEVICE_ROWS; i++, ry += row_h) {
            if (act->devs[i] >= g_rf_device_count) continue;
            const rf_device_t *d = &g_rf_devices[act->devs[i]];
            if (running && ui_pressed(x, ry, FB_WIDTH, row_h))
                ui_row(x + 8, ry, FB_WIDTH - 16, row_h, false, true, false);
            char dpath[128] = {0};
            bool has_icon = resolve_device_icon_ha(d->icon_id, d->icon, d->name, d->id, remote_ha_group(act->devs[i]), dpath, sizeof(dpath)) &&
                            blit_png_file(x + 12, ry + (row_h - HERO_DEVICE_ICON)/2, HERO_DEVICE_ICON, HERO_DEVICE_ICON, dpath);
            int tx = x + (has_icon ? 49 : 16);
            int right_pad = running ? 22 : 16;
            if (running && receiver_row_is(d->id)) {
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
