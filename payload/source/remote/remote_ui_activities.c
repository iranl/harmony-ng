#include "remote_ui.h"
#include "remote_ui_scroll.h"
#include "remote_fb.h"
#include "remote_config.h"
#include "remote_rf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* true while the progress bar shows a switch the Hub started, not this remote */
static volatile bool s_switch_from_hub = false;

bool remote_view_follows_hub(void) {
    /* "Not paired" is left too, as before: an activity from the Hub means the remote is paired
       and that page is out of date (shown when the chip's pairing reply was missed at start) */
    return g_current_view == VIEW_ACTIVITIES || g_current_view == VIEW_DEVICES ||
           g_current_view == VIEW_NUMPAD || g_current_view == VIEW_FAVORITES ||
           g_current_view == VIEW_GESTURES || g_current_view == VIEW_NOT_PAIRED;
}

/* The number pad, favorites grid and gesture screen stay up while their activity runs: a wake or
 * a query reply that reports the same activity must not close them. A switch to another activity
 * ends on that activity's screen, as a switch from any other view does. */
static void show_activity_screen(const char *act_id) {
    bool running = act_id && act_id[0] && strcmp(act_id, "-1") != 0;
    if (running && g_current_view == VIEW_NUMPAD && numpad_is_for(act_id) && activity_numpad_enabled()) return;
    if (running && g_current_view == VIEW_FAVORITES && favorites_is_for(act_id) && activity_favorites_enabled()) return;
    if (running && g_current_view == VIEW_GESTURES && gestures_is_for(act_id)) return;
    g_current_view = running ? VIEW_DEVICES : VIEW_ACTIVITIES;
}

void remote_show_switch_target(void) {
    if (s_switch_from_hub && !remote_view_follows_hub()) return;
    show_activity_screen(g_switching_target_id);
}

void remote_follow_hub_activity(const char *act_id) {
    if (remote_view_follows_hub()) show_activity_screen(act_id);
}

void trigger_activity_switch(const char *id, const char *name) {
    if (!g_rf_link_connected) {
        printf("[!] Cannot switch activity '%s': Hub RF connection lost\n", name ? name : "");
        rf_send_sync_query();
        g_screen_dirty = true;
        render_screen();
        return;
    }
    s_switch_from_hub = false;
    g_switch_hub_started = false;
    g_is_switching_activity = true;
    strncpy(g_switching_target_id, id ? id : "-1", sizeof(g_switching_target_id) - 1);
    strncpy(g_switching_target_name, name ? name : "Activity", sizeof(g_switching_target_name) - 1);
    g_switching_start_ms = get_monotonic_ms();

    rf_act_step_t combined_steps[32];
    uint32_t total_delay = 0;
    int step_cnt = build_combined_activity_sequence(g_active_activity_id, g_switching_target_id,
                                                   combined_steps, 32, &total_delay);
    g_switching_total_ms = total_delay;
    printf("[*] Starting activity switch to '%s' (%s): %d combined steps (stop+start), %ums total delay\n",
           g_switching_target_name, g_switching_target_id, step_cnt, g_switching_total_ms);

    rf_send_activity_start(id ? id : "-1");
    record_activity_start(id);
    render_screen();
}

void trigger_activity_switch_external(const char *id, const char *name) {
    s_switch_from_hub = true;
    g_switch_hub_started = false;
    g_is_switching_activity = true;
    strncpy(g_switching_target_id, id ? id : "-1", sizeof(g_switching_target_id) - 1);
    strncpy(g_switching_target_name, name ? name : "Activity", sizeof(g_switching_target_name) - 1);
    g_switching_start_ms = get_monotonic_ms();

    rf_act_step_t combined_steps[32];
    uint32_t total_delay = 0;
    int step_cnt = build_combined_activity_sequence(g_active_activity_id, g_switching_target_id,
                                                   combined_steps, 32, &total_delay);
    g_switching_total_ms = total_delay;
    printf("[*] External activity switch started for '%s' (%s): %d combined steps (stop+start), %ums total delay\n",
           g_switching_target_name, g_switching_target_id, step_cnt, g_switching_total_ms);

    g_screen_dirty = true;
}

void ui_clear_activity_confirm(void) {
    if (g_confirm_pending_idx < 0) return;
    g_confirm_pending_idx = -1;
    g_confirm_pending_deadline_ms = 0;
    /* Confirm owns the notice line while active, so clear it here */
    show_notice(NULL, 0);
}

bool ui_open_running_activity(void) {
    if (!remote_activity_running()) return false;
    ui_clear_activity_confirm();
    g_current_view = VIEW_DEVICES;
    g_selected_device_cmd = 0;
    if (g_theme.footer_navigation) list_scroll_to(0);
    return true;
}

void request_activity_switch_with_confirm(int act_idx) {
    if (act_idx < 0 || act_idx >= g_activity_count) return;
    activity_item_t *sel = &g_activities[act_idx];

    if (strcmp(g_active_activity_id, sel->id) == 0 && ui_open_running_activity()) {
        /* Already running: open its screen, as after a switch */
        render_screen();
        return;
    }

    if (!g_confirm_activity) {
        trigger_activity_switch(sel->id, sel->name);
        return;
    }

    uint64_t now = get_monotonic_ms();
    if (g_confirm_pending_idx == act_idx && now < g_confirm_pending_deadline_ms) {
        g_confirm_pending_idx = -1;
        g_confirm_pending_deadline_ms = 0;
        trigger_activity_switch(sel->id, sel->name);
    } else {
        g_confirm_pending_idx = act_idx;
        g_confirm_pending_deadline_ms = now + 4000;
        show_notice(tr(STR_PRESS_OK_TO_CONFIRM), 3000);
        render_screen();
    }
}

int activity_list_count(void) {
    return g_activity_count;
}

int home_layout(void) {
    if (g_physical_nav_enabled) return HOME_LAYOUT_LIST;
    if (g_home_layout != HOME_LAYOUT_THEME) return g_home_layout;
    return g_theme.layout == THEME_LAYOUT_GRID ? HOME_LAYOUT_GRID
         : g_theme.layout == THEME_LAYOUT_CAROUSEL ? HOME_LAYOUT_CAROUSEL : HOME_LAYOUT_LIST;
}

const char *home_layout_name(void) {
    int l = home_layout();
    return l == HOME_LAYOUT_GRID ? "grid" : l == HOME_LAYOUT_CAROUSEL ? "carousel" : "list";
}

bool home_layout_is_grid(void) {
    return home_layout() == HOME_LAYOUT_GRID;
}

bool home_layout_is_carousel(void) {
    return home_layout() == HOME_LAYOUT_CAROUSEL;
}

bool home_scrolls_continuously(void) {
    return g_theme.footer_navigation && !home_layout_is_carousel();
}

int home_row_items(void) {
    return home_layout_is_grid() ? ACT_GRID_COLS : 1;
}

int home_page_bottom(void) {
    return g_theme.footer_navigation ? STOCK_FOOTER_Y - HOME_FOOTER_DOTS_H : UI_CONTENT_Y + HOME_PAGE_PITCH;
}

int activity_page_size(void) {
    return home_layout_is_carousel() ? 1 : home_layout_is_grid() ? ACT_GRID_COLS * ACT_GRID_ROWS : ACT_PAGE_SIZE;
}

/* The carousel starts on the running activity */
void home_select_running(void) {
    if (!home_layout_is_carousel()) return;
    for (int i = 0; i < g_activity_count; i++) {
        if (strcmp(g_activities[i].id, g_active_activity_id) == 0) g_selected_activity = i;
    }
}

/* Where the activity at position slot of the current page goes */
void activity_slot_rect(int slot, int *x, int *y, int *w, int *h) {
    if (home_layout_is_carousel()) {
        *x = 0;
        *y = UI_CONTENT_Y;
        *w = FB_WIDTH;
        *h = HOME_PAGE_PITCH - ACT_CARD_GAP;
    } else if (home_layout_is_grid()) {
        *w = (FB_WIDTH - 12 - ACT_CARD_GAP) / ACT_GRID_COLS;
        *h = ACT_TILE_H;
        *x = 6 + (slot % ACT_GRID_COLS) * (*w + ACT_CARD_GAP);
        *y = UI_CONTENT_Y + (slot / ACT_GRID_COLS) * (ACT_TILE_H + ACT_CARD_GAP);
    } else {
        *x = 6;
        *w = FB_WIDTH - 12;
        *h = ACT_CARD_H;
        *y = UI_CONTENT_Y + slot * (ACT_CARD_H + ACT_CARD_GAP);
    }
}

/* A tap on the continuous home: the row from the scroll position, then the tile in it */
static int continuous_activity_at(int x, int y) {
    int row = list_item_at(x, y);
    if (row < 0) return -1;
    for (int c = 0; c < home_row_items(); c++) {
        int idx = row * home_row_items() + c, cx, cy, cw, ch;
        activity_slot_rect(c, &cx, &cy, &cw, &ch);
        if (idx < activity_list_count() && (!home_layout_is_grid() || (x >= cx && x < cx + cw + ACT_CARD_GAP)))
            return idx;
    }
    return -1;
}

int home_activity_at(int x, int y) {
    if (home_scrolls_continuously()) return continuous_activity_at(x, y);
    int page_size = activity_page_size();
    int page_start = (g_selected_activity / page_size) * page_size;
    for (int i = 0; i < page_size && (page_start + i) < activity_list_count(); i++) {
        int cx, cy, cw, ch;
        activity_slot_rect(i, &cx, &cy, &cw, &ch);
        if (y >= cy && y < cy + ch + ACT_CARD_GAP && (!home_layout_is_grid() || (x >= cx && x < cx + cw + ACT_CARD_GAP))) {
            return page_start + i;
        }
    }
    return -1;
}

int home_card_device_at(int y) {
    if (!home_layout_is_carousel() || g_selected_activity >= activity_list_count() ||
        strcmp(g_activities[g_selected_activity].id, g_active_activity_id) != 0) return -1;
    const rf_activity_t *act = rf_activity_by_id(g_active_activity_id);
    return act ? activity_card_device_at(act, home_page_bottom(), y) : -1;
}

/* The icon in its well; a placeholder when the image is missing. In the grid the tile's own
   border shows the selection, so the well keeps its idle border. */
static void draw_activity_icon(int idx, int icon_x, int icon_y, bool is_sel, bool grid) {
    fb_fill_rect(icon_x - 2, icon_y - 2, 44, 44, is_sel ? g_theme.pal.icon_well_sel : g_theme.pal.icon_well);
    fb_draw_rect(icon_x - 2, icon_y - 2, 44, 44, is_sel && !grid ? RGB_TEAL : g_theme.pal.icon_well_border);

    bool has_icon = false;
    if (g_activities[idx].icon_path[0]) {
        has_icon = blit_png_file(icon_x, icon_y, 40, 40, g_activities[idx].icon_path);
    }

    if (!has_icon) {
        fb_draw_rect(icon_x, icon_y, 40, 40, is_sel ? RGB_TEAL : g_theme.pal.icon_outline);
        fb_draw_rect(icon_x + 10, icon_y + 12, 20, 14, is_sel ? RGB_WHITE : RGB_TEXT_MUTED);
        fb_fill_rect(icon_x + 18, icon_y + 26, 4, 3, is_sel ? RGB_WHITE : RGB_TEXT_MUTED);
    }
}

static void draw_centered_text(int x, int w, int y, const char *text, uint16_t color) {
    char fit[sizeof(g_activities[0].name)];
    fb_fit_text_aa(fit, sizeof(fit), text, &g_font_main, w - 8);
    fb_draw_text_aa(x + (w - fb_text_width_aa(fit, &g_font_main)) / 2, y, fit, color, &g_font_main);
}

static void draw_textured_tile_label(int x, int w, int y, const char *text, uint16_t color, bool outline) {
    char fit[sizeof(g_activities[0].name)];
    fb_fit_text_aa(fit, sizeof(fit), text, &g_font_main, w - 8);
    int tx = x + (w - fb_text_width_aa(fit, &g_font_main)) / 2;
    /* Keep the label legible over the tile artwork. */
    if (outline) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx || dy) fb_draw_text_aa(tx + dx, y + dy, fit, 0x18c3, &g_font_main);
            }
        }
    } else fb_draw_text_aa(tx + 1, y + 1, fit, 0x0000, &g_font_main);
    fb_draw_text_aa(tx, y, fit, color, &g_font_main);
}

/* Align icons and wrapped labels across each row. Textured tiles use a tighter icon inset and
   a text shadow for contrast over the artwork. */
static void render_grid_tile_content(int idx, int x, int y, int w, int h, bool confirm) {
    const activity_item_t *act = &g_activities[idx];
    bool outline = g_theme.grid_art_outline;
    int down = outline ? 3 : 0;
    int text_top = y + h - 2 * g_font_main.height - 7;
    int icon_room = text_top - y - 7;

    char label[sizeof(g_activities[0].name)];
    char full_label[sizeof(label)];
    const char *name = theme_grid_label(act->id, act->name);
    snprintf(full_label, sizeof(full_label), "%s", name);
    if (g_theme.grid_uppercase) {
        for (char *p = full_label; *p; ++p) {
            if (*p >= 'a' && *p <= 'z') *p -= 'a' - 'A';
        }
    }
    snprintf(label, sizeof(label), "%s", full_label);
    const char *second_line = confirm ? tr(STR_CONFIRM_PRESS_OK) : NULL;
    if (!confirm && fb_text_width_aa(label, &g_font_main) > w - 8) {
        for (char *space = strrchr(label, ' '); space && space != label; space = strrchr(label, ' ')) {
            *space = '\0';
            if (fb_text_width_aa(label, &g_font_main) <= w - 8) {
                const char *tail = full_label + (space - label) + 1;
                if (*tail) second_line = tail;
                break;
            }
        }
        if (!second_line) snprintf(label, sizeof(label), "%s", full_label);
    }
    text_top += down;
    if (!second_line) text_top += g_font_main.height / 2;

    int icon_top = y + down + 4;
    if (g_theme.grid_icon_offset_y) {
        icon_top += g_theme.grid_icon_offset_y;
        int available = text_top - icon_top - 2;
        if (available < icon_room) icon_room = available;
    }
    int icon_size = icon_room > 44 ? 44 : icon_room;
    if (icon_size >= 16) {
        int ix = x + (w - icon_size) / 2;
        int iy = icon_top + (icon_room - icon_size) / 2;
        bool drawn = false;
        for (size_t i = 0; i < sizeof(g_theme.grid_wide_icons) / sizeof(g_theme.grid_wide_icons[0]); ++i) {
            if (!g_theme.grid_wide_icons[i][0]) break;
            if (strcmp(act->id, g_theme.grid_wide_icons[i]) != 0) continue;
            int logo_width = 58;
            drawn = blit_png_logo(x + (w - logo_width) / 2, icon_top,
                                  logo_width, icon_room, act->icon_path, true, outline);
            break;
        }
        if (!drawn && outline) drawn = blit_png_logo(ix, iy, icon_size, icon_size, act->icon_path, false, true);
        if (!drawn && !blit_png_file(ix, iy, icon_size, icon_size, act->icon_path)) {
            fb_draw_rect(ix + 4, iy + 4, icon_size - 8, icon_size - 8, g_theme.pal.icon_outline);
        }
    }

    draw_textured_tile_label(x, w, text_top, label, RGB_WHITE, outline);
    if (second_line) {
        draw_textured_tile_label(x, w, text_top + g_font_main.height, second_line, confirm ? RGB_YELLOW : RGB_WHITE, outline);
    }
}

static void draw_tile_outline(int x, int y, int w, int h, uint16_t colour) {
    fb_draw_rect(x, y, w, h, colour);
    fb_draw_rect(x + 1, y + 1, w - 2, h - 2, colour);
}

/* Compose directly over the current background so transparent corners work while scrolling. */
static bool render_textured_grid_activity(int idx, int x, int y, int w, int h,
                                          bool active, bool selected, bool confirm) {
    char tile_path[96];
    snprintf(tile_path, sizeof(tile_path), "%s/grid/tile.png", g_theme.dir);
    if (!blit_png_file(x, y, w, h, tile_path)) return false;

    bool drew_overlay = false;
    if (g_theme.grid_active_overlay && active && !confirm) {
        snprintf(tile_path, sizeof(tile_path), "%s/grid/tile_active_overlay.png", g_theme.dir);
        drew_overlay = blit_png_file(x, y, w, h, tile_path);
    }
    if (confirm || (active && !drew_overlay)) {
        draw_tile_outline(x, y, w, h, confirm ? RGB_YELLOW : RGB_GREEN);
    } else if (selected && !active) {
        draw_tile_outline(x - 2, y - 2, w + 4, h + 4, RGB_TEAL);
    }
    render_grid_tile_content(idx, x, y, w, h, confirm);
    return true;
}

/* The activity at idx as a list card or grid tile at (x, y) */
static void render_activity_item(int idx, int x, int y, int w, int card_h, bool grid) {
    bool is_sel = (idx == g_selected_activity);
    bool is_active = (strcmp(g_activities[idx].id, g_active_activity_id) == 0);

    bool is_confirm_pending = (g_confirm_pending_idx == idx);
    if (grid && g_theme.textured_grid &&
        render_textured_grid_activity(idx, x, y, w, card_h, is_active,
                                      is_sel && (g_physical_nav_enabled || !g_touch_enabled),
                                      is_confirm_pending)) return;

    uint16_t bg = is_confirm_pending ? g_theme.pal.warning_bg : (is_sel ? RGB_CARD_SEL : RGB_CARD);
    uint16_t border = is_confirm_pending ? RGB_YELLOW : (is_sel ? RGB_TEAL : g_theme.pal.outline);
    uint16_t mark = is_confirm_pending ? RGB_YELLOW : (is_active ? RGB_GREEN : (is_sel ? RGB_TEAL : 0));
    uint16_t text_color = (is_sel || is_active || is_confirm_pending) ? RGB_WHITE : RGB_TEXT_MUTED;

    if (!grid && g_theme.flat_rows && !is_confirm_pending) {
        fb_fill_rect(x, y + card_h - 1, w, 1, RGB_DIVIDER);
    } else {
        fb_fill_rect(x, y, w, card_h, bg);
        fb_draw_rect(x, y, w, card_h, border);
    }

    if (grid) {
        /* Tile: the state as a bar along the top, the icon, the name, then the state */
        if (mark) fb_fill_rect(x, y, w, 4, mark);
        int two_line_h = g_font_main.height * 2 + 2;
        int text_top = y + card_h - two_line_h - 2;
        int icon_avail = text_top - (y + 6);
        int isz = icon_avail >= 40 ? 40 : (icon_avail >= 32 ? 32 : 28);
        int icon_y = y + 6 + (icon_avail - isz) / 2;
        if (isz == 40) {
            draw_activity_icon(idx, x + (w - 40) / 2, icon_y, is_sel, true);
        } else {
            fb_fill_rect(x + (w - isz) / 2 - 2, icon_y - 2, isz + 4, isz + 4, is_sel ? g_theme.pal.icon_well_sel : g_theme.pal.icon_well);
            fb_draw_rect(x + (w - isz) / 2 - 2, icon_y - 2, isz + 4, isz + 4, g_theme.pal.icon_well_border);
            if (!g_activities[idx].icon_path[0] || !blit_png_file(x + (w - isz) / 2, icon_y, isz, isz, g_activities[idx].icon_path)) {
                fb_draw_rect(x + (w - isz) / 2, icon_y, isz, isz, is_sel ? RGB_TEAL : g_theme.pal.icon_outline);
            }
        }
        int name_y = (is_confirm_pending || is_active) ? text_top : (text_top + g_font_main.height / 2);
        draw_centered_text(x, w, name_y, g_activities[idx].name, text_color);
        if (is_confirm_pending) draw_centered_text(x, w, text_top + g_font_main.height + 2, tr(STR_CONFIRM_PRESS_OK), RGB_YELLOW);
        else if (is_active) draw_centered_text(x, w, text_top + g_font_main.height + 2, tr(STR_ACTIVE), RGB_GREEN);
        return;
    }

    if (mark) fb_fill_rect(x, y, 4, card_h, mark);
    draw_activity_icon(idx, 14, y + (card_h - 40) / 2, is_sel, false);

    char name[sizeof(g_activities[0].name)];
    bool has_sub = is_confirm_pending || is_active;
    int name_y, sub_y;
    if (has_sub) {
        int pad = (card_h - 2 * g_font_main.height - 2) / 2;
        if (pad < 2) pad = 2;
        name_y = y + pad;
        sub_y = name_y + g_font_main.height + 2;
    } else {
        name_y = y + (card_h - g_font_main.height) / 2;
        sub_y = name_y;
    }
    fb_draw_text_aa(64, name_y, fb_fit_text_aa(name, sizeof(name), g_activities[idx].name, &g_font_main, FB_WIDTH - 30 - 64), text_color, &g_font_main);

    /* Fitted like the name: left of the selection chevron */
    if (is_confirm_pending) {
        fb_draw_text_aa(64, sub_y, fb_fit_text_aa(name, sizeof(name), tr(STR_CONFIRM_PRESS_OK), &g_font_main, FB_WIDTH - 30 - 64),
                        RGB_YELLOW, &g_font_main);
    } else if (is_active) {
        fb_draw_text_aa(64, sub_y, fb_fit_text_aa(name, sizeof(name), tr(STR_ACTIVE), &g_font_main, FB_WIDTH - 30 - 64),
                        RGB_GREEN, &g_font_main);
    }

    if (is_sel) {
        if (!blit_png_file(FB_WIDTH - 24, y + 18, 10, 15, "/opt/luadraws/appscommon/asset/home/chevron.png")) {
            fb_draw_text_aa(FB_WIDTH - 24, y + 17, ">", RGB_TEAL, &g_font_title);
        }
    }
}

/* One page of activities, page_start first, drawn y_off pixels below its place */
static void render_activity_page(int page_start, int y_off) {
    int page_size = activity_page_size();
    int total = activity_list_count();
    bool grid = home_layout_is_grid();

    for (int i = 0; i < page_size && (page_start + i) < total; i++) {
        int x, y, w, card_h;
        activity_slot_rect(i, &x, &y, &w, &card_h);
        y += y_off;
        if (y + card_h + 2 <= UI_CONTENT_Y || y - 2 >= UI_CONTENT_Y + HOME_PAGE_PITCH) continue;
        render_activity_item(page_start + i, x, y, w, card_h, grid);
    }
}

/* Grid tiles scrolled offset pixels, clipped above the footer. Tile artwork scales to the
   shorter tile, so themes need no separate images. */
static void render_continuous_grid(int offset) {
    for (int i = 0; i < activity_list_count(); i++) {
        int x, y, w, h;
        activity_slot_rect(i % ACT_GRID_COLS, &x, &y, &w, &h);
        h = ACT_FOOTER_TILE_H;
        y += (i / ACT_GRID_COLS) * ACT_FOOTER_GRID_PITCH - offset;
        if (y + h + 2 <= UI_CONTENT_Y || y - 2 >= STOCK_FOOTER_Y) continue;
        render_activity_item(i, x, y, w, h, true);
    }
}

/* The activity at idx as a card filling the content area, x_off pixels right of its place */
static void render_carousel_page(int idx, int x_off) {
    rf_activity_t fallback = {0};
    const rf_activity_t *act = rf_activity_by_id(g_activities[idx].id);
    if (!act) {
        /* Activities from a local file have no Hub record: the card shows the name and the
           icon the name matches */
        snprintf(fallback.id, sizeof(fallback.id), "%s", g_activities[idx].id);
        snprintf(fallback.name, sizeof(fallback.name), "%s", g_activities[idx].name);
        act = &fallback;
    }
    bool active = strcmp(g_activities[idx].id, g_active_activity_id) == 0;
    bool confirm = g_confirm_pending_idx == idx;
    draw_activity_card(act, x_off, home_page_bottom(),
                       confirm ? tr(STR_CONFIRM_PRESS_OK) : active ? tr(STR_ACTIVE) : NULL,
                       confirm ? RGB_YELLOW : RGB_GREEN);
}

/* A dot per activity below the content, the current one filled */
static void render_page_dots(int page, int pages) {
    if (pages <= 1) return;
    const int pitch = PAGE_DOT_PITCH, size = PAGE_DOT_SIZE;
    int x = (FB_WIDTH - (pages - 1) * pitch - size) / 2;
    int y = home_page_bottom() + 3;
    for (int i = 0; i < pages; i++, x += pitch) {
        if (i == page) fb_fill_rect(x, y, size, size, RGB_TEAL);
        else fb_draw_rect(x, y, size, size, RGB_TEXT_MUTED);
    }
}

void render_activities_screen(void) {
    if (home_scrolls_continuously() && activity_list_count() > 0) {
        int offset=list_scroll_offset();
        fb_clip_rows(UI_CONTENT_Y,STOCK_FOOTER_Y);
        if (home_layout_is_grid()) {
            render_continuous_grid(offset);
            fb_clip_reset(); return;
        }
        for(int i=0;i<activity_list_count();i++) {
            int y=UI_CONTENT_Y+i*STOCK_ROW_PITCH-offset;
            if(y+STOCK_ROW_PITCH<=UI_CONTENT_Y || y>=STOCK_FOOTER_Y)continue;
            bool active=!strcmp(g_activities[i].id,g_active_activity_id);
            bool confirm = g_confirm_pending_idx == i || (active && power_tile_pending(get_monotonic_ms()));
            if(confirm)fb_fill_rect(0,y,240,STOCK_ROW_PITCH,g_theme.pal.warning_bg);
            else if (!g_theme.flat_rows)
                fb_fill_rect(4, y + 2, FB_WIDTH - 8, STOCK_ROW_PITCH - 4,
                             i == g_selected_activity ? RGB_CARD_SEL : RGB_CARD);
            if (i == g_selected_activity && (g_physical_nav_enabled || !g_touch_enabled))
                fb_fill_rect(0, y, 4, STOCK_ROW_PITCH - 1, RGB_WHITE);
            if(active)fb_fill_rect(9,y+12,48,48,g_theme.pal.icon_well_sel);
            if (active) {
                if (!blit_png_file_tinted(19, y + 20, 32, 32, "/opt/luadraws/appscommon/asset/home/power_icon.png", g_theme.pal.accent)) {
                    /* Keep the off target recognizable even without stock assets. */
                    for (int dy = -11; dy <= 11; dy++)
                        for (int dx = -11; dx <= 11; dx++) {
                            int r2 = dx * dx + dy * dy;
                            if (r2 >= 81 && r2 <= 121 && (dy >= 0 || abs(dx) >= 5))
                                fb_fill_rect(35 + dx, y + 37 + dy, 1, 1, g_theme.pal.accent);
                        }
                    fb_fill_rect(34, y + 23, 3, 13, g_theme.pal.accent);
                }
            } else
            if (!g_activities[i].icon_path[0] ||
                !blit_png_file(12, y + 15, 42, 42, g_activities[i].icon_path)) {
                fb_draw_rect(19, y + 25, 28, 18, RGB_WHITE);
                fb_fill_rect(28, y + 45, 10, 2, RGB_WHITE);
            }
            stock_label(65,y,166,STOCK_ROW_PITCH,confirm?tr(STR_CONFIRM_PRESS_OK):g_activities[i].name,RGB_WHITE);
            if (g_theme.flat_rows) fb_fill_rect(8,y+STOCK_ROW_PITCH-1,224,1,RGB_DIVIDER);
        }
        fb_clip_reset(); return;
    }
    int page_size = activity_page_size();
    int total = activity_list_count();

    if (total <= 0) {
        fb_draw_text_aa(8, UI_CONTENT_Y + 20, tr(STR_NO_ACTIVITIES), RGB_WHITE, &g_font_title);
        fb_draw_text_aa(8, UI_CONTENT_Y + 45, tr(STR_SYNCING_WITH_HUB), RGB_CYAN, &g_font_main);
        return;
    }

    int page = g_selected_activity / page_size;
    int total_pages = (total + page_size - 1) / page_size;

    if (home_layout_is_carousel()) {
        /* One activity per page; a drag slides the page sideways and its neighbour in */
        int off = home_scroll_offset();
        fb_clip_rows(UI_CONTENT_Y, home_page_bottom());
        render_carousel_page(page, off);
        if (off > 0 && page > 0) render_carousel_page(page - 1, off - FB_WIDTH);
        if (off < 0 && page + 1 < total) render_carousel_page(page + 1, off + FB_WIDTH);
        fb_clip_reset();
        render_page_dots(page, total);
        return;
    }

    /* While dragging, the page moves with the finger and its neighbour follows it in;
       both are clipped to the rows between the status bar and the page indicator */
    int off = home_scroll_offset();
    fb_clip_rows(UI_CONTENT_Y, UI_CONTENT_Y + HOME_PAGE_PITCH);
    render_activity_page(page * page_size, off);
    if (off > 0 && page > 0) render_activity_page((page - 1) * page_size, off - HOME_PAGE_PITCH);
    if (off < 0 && page + 1 < total_pages) render_activity_page((page + 1) * page_size, off + HOME_PAGE_PITCH);
    fb_clip_reset();

    render_page_indicator(page + 1, total_pages);
}

void render_switching_view(void) {
    fb_fill_rect(0, 0, FB_WIDTH, 34, RGB_HEADER);
    fb_draw_text_aa(12, 9, tr(STR_SWITCHING_ACTIVITY), RGB_CYAN, &g_font_title);
    fb_fill_rect(0, 34, FB_WIDTH, 1, RGB_DIVIDER);

    int card_y = 48;

    fb_draw_text_aa(8, card_y + 14, tr(STR_SWITCHING_TO), RGB_TEXT_MUTED, &g_font_main);
    char name[sizeof(g_switching_target_name)];
    fb_draw_text_aa(8, card_y + 36, fb_fit_text_aa(name, sizeof(name), g_switching_target_name, &g_font_title, FB_WIDTH - 8 - 52), RGB_WHITE, &g_font_title);

    char switch_icon[128] = {0};
    uint16_t act_icon_id = 0;
    const char *act_icon_key = NULL;
    for (int i = 0; i < g_rf_activity_count; i++) {
        if (strcmp(g_rf_activities[i].id, g_switching_target_id) == 0) {
            act_icon_id = g_rf_activities[i].icon_id;
            act_icon_key = g_rf_activities[i].icon;
            break;
        }
    }
    resolve_activity_icon_for_id(g_switching_target_id, act_icon_id, act_icon_key, g_switching_target_name, switch_icon, sizeof(switch_icon));
    if (switch_icon[0]) {
        blit_png_file(FB_WIDTH - 8 - 44, card_y + 14, 44, 44, switch_icon);
    }

    rf_act_step_t target_steps[32];
    uint32_t calc_total_ms = 0;
    int count = build_combined_activity_sequence(g_active_activity_id, g_switching_target_id,
                                                target_steps, 32, &calc_total_ms);

    uint32_t total_ms = (calc_total_ms > 0) ? calc_total_ms : ((g_switching_total_ms > 0) ? g_switching_total_ms : 2000);
    if (total_ms == 0) total_ms = 2000;

    uint64_t now = get_monotonic_ms();
    uint64_t elapsed = (now > g_switching_start_ms) ? (now - g_switching_start_ms) : 0;

    int current_step_idx = 1;
    char current_step_name[32] = {0};
    strncpy(current_step_name, tr(STR_CONFIGURING_DEVICES), sizeof(current_step_name) - 1);
    if (strcmp(g_switching_target_id, "-1") == 0) {
        strncpy(current_step_name, tr(STR_POWERING_OFF_ALL), sizeof(current_step_name) - 1);
    }

    if (count > 0) {
        uint64_t accum = 0;
        for (int s = 0; s < count; s++) {
            accum += target_steps[s].delay_ms;
            if (elapsed < accum || s == count - 1) {
                current_step_idx = s + 1;
                strncpy(current_step_name, target_steps[s].name, sizeof(current_step_name) - 1);
                current_step_name[sizeof(current_step_name) - 1] = '\0';
                break;
            }
        }
    }

    char step_hdr[32];
    if (count > 0) {
        snprintf(step_hdr, sizeof(step_hdr), "Step %d of %d", current_step_idx, count);
    } else {
        snprintf(step_hdr, sizeof(step_hdr), "%s", tr(STR_EXECUTING_ACTIONS));
    }
    fb_draw_text_aa(8, card_y + 70, step_hdr, RGB_CYAN, &g_font_main);

    fb_draw_text_aa(8, card_y + 92, current_step_name, RGB_GREEN, &g_font_title);

    char time_str[32];
    double cur_sec = (double)elapsed / 1000.0;
    double tot_sec = (double)total_ms / 1000.0;
    /* The times are the remote's estimate; the Hub's end notice closes the screen */
    if (cur_sec >= tot_sec) {
        snprintf(time_str, sizeof(time_str), "Timing: ~%.1fs (completing...)", tot_sec);
        /* the line is 232 px: a long time drops the word */
        if (fb_text_width_aa(time_str, &g_font_main) > FB_WIDTH - 16)
            snprintf(time_str, sizeof(time_str), "Timing: ~%.1fs ...", tot_sec);
    } else {
        snprintf(time_str, sizeof(time_str), "Timing: ~%.1fs / ~%.1fs", cur_sec, tot_sec);
    }
    fb_draw_text_aa(8, card_y + 126, time_str, RGB_TEXT_MUTED, &g_font_main);

    int bar_x = 8;
    int max_w = FB_WIDTH - 16;
    int bar_w = (int)((elapsed * max_w) / total_ms);
    if (bar_w > max_w) bar_w = max_w;
    fb_fill_rect(bar_x, card_y + 152, max_w, 10, RGB_BG);
    fb_draw_rect(bar_x, card_y + 152, max_w, 10, g_theme.pal.outline);
    if (bar_w > 0) {
        fb_fill_rect(bar_x, card_y + 152, bar_w, 10, RGB_TEAL);
    }

    fb_draw_text_aa(8, card_y + 178, tr(STR_PLEASE_WAIT), RGB_TEXT_MUTED, &g_font_main);

    fb_fill_rect(0, FB_HEIGHT - 30, FB_WIDTH, 30, RGB_HEADER);
    fb_draw_text_aa(18, FB_HEIGHT - 22, tr(STR_SCREEN_LOCKED_SWITCH), RGB_TEXT_MUTED, &g_font_main);
}
