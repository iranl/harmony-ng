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
        /* Touch users confirm on the same row. A floating notice here used
         * to obscure the last two tap targets, including the selected one. */
        if (ui_key_focus()) show_notice(tr(STR_PRESS_OK_TO_CONFIRM), 3000);
        else show_notice(NULL, 0);
        render_screen();
    }
}

int activity_list_count(void) {
    return g_activity_count;
}

int home_layout(void) {
    if (g_theme.footer_navigation || g_physical_nav_enabled) return HOME_LAYOUT_LIST;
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

int activity_page_size(void) {
    return home_layout_is_carousel() ? 1 : home_layout_is_grid() ? ACT_GRID_COLS * ACT_GRID_ROWS : ACT_PAGE_SIZE;
}

/* The carousel starts on the running activity */
static int home_landing_selection(void) {
    if (home_layout_is_carousel()) {
        for (int i = 0; i < g_activity_count; i++)
            if (!strcmp(g_activities[i].id, g_active_activity_id)) return i;
    }
    return g_selected_activity;
}

void home_select_running(void) {
    g_selected_activity = home_landing_selection();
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

int home_activity_at(int x, int y) {
    if(g_theme.footer_navigation) return list_item_at(x,y);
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
    return act ? activity_card_device_at(act, UI_CONTENT_Y + HOME_PAGE_PITCH, y) : -1;
}

enum { LIST_MARK = 40, GRID_MARK = 32, LIST_MARK_X = 32, GRID_MARK_Y = 6 };

bool home_icon_origin(const char *id, int *cx, int *cy, int *size) {
    if (!id || !id[0] || !strcmp(id, "-1") || home_layout_is_carousel()) return false;
    int per = activity_page_size();
    int first = g_selected_activity / per * per;
    if (first < 0) return false;
    for (int i = first; i < first + per && i < activity_list_count(); i++) {
        if (strcmp(id, g_activities[i].id) || !g_activities[i].icon_path[0]) continue;
        int x, y, w, h;
        activity_slot_rect(i - first, &x, &y, &w, &h);
        bool grid = home_layout_is_grid();
        *size = grid ? GRID_MARK : LIST_MARK;
        *cx = grid ? x + w/2 : LIST_MARK_X;
        *cy = y + (grid ? GRID_MARK_Y + GRID_MARK/2 : h/2);
        return true;
    }
    return false;
}

static void draw_activity_icon(int idx, int x, int y, int size) {
    const char *path = g_activities[idx].icon_path;
    if (path[0] && (home_layout_is_grid() ? blit_png_file(x, y, size, size, path)
                                         : fb_activity_icon(x, y, size, path, false))) return;
    fb_draw_rect(x + 3, y + 5, size - 6, size - 13, RGB_TEXT_MUTED);
    fb_fill_rect(x + size/2 - 1, y + size - 8, 2, 4, RGB_TEXT_MUTED);
    fb_fill_rect(x + size/2 - 6, y + size - 4, 12, 1, RGB_TEXT_MUTED);
}

static void render_activity_page(int page_start, int y_off) {
    int page_size = activity_page_size();
    int total = activity_list_count();
    bool grid = home_layout_is_grid();
    const font_aa_t *detail = g_theme.font_main_base;
    for (int i = 0; i < page_size && page_start + i < total; i++) {
        int idx = page_start + i;
        int x, y, w, h;
        activity_slot_rect(i, &x, &y, &w, &h);
        y += y_off;
        if (y + h <= UI_CONTENT_Y || y >= UI_CONTENT_Y + HOME_PAGE_PITCH) continue;
        bool focused = ui_key_focus() && idx == g_selected_activity;
        bool pressed = ui_pressed(grid ? x : 0, y, grid ? w + ACT_CARD_GAP : FB_WIDTH, h + ACT_CARD_GAP);
        bool active = !strcmp(g_activities[idx].id, g_active_activity_id);
        bool confirm = g_confirm_pending_idx == idx;
        const char *name = g_activities[idx].name;
        const char *status = confirm ? tr(ui_key_focus() ? STR_CONFIRM_PRESS_OK : STR_PRESS_AGAIN_TO_CONFIRM)
                                    : active ? tr(STR_ACTIVE) : NULL;
        uint16_t tint = confirm ? RGB_YELLOW : RGB_GREEN;
        if (grid) {
            if (confirm) ui_confirm_key(x, y, w, h);
            else ui_cell(x, y, w, h, focused, pressed);
            int room = w - 10;
            int size = GRID_MARK;
            int iy = y + GRID_MARK_Y;
            draw_activity_icon(idx, x + (w - size) / 2, iy, size);
            int label_y = iy + size + 2;
            int label_h = y + h - 4 - label_y - (status ? detail->height : 0);
            ui_label(x + 5, label_y, room, label_h, name, &g_font_main, RGB_WHITE, true);
            if (status) ui_label(x + 4, label_y + label_h, w - 8, detail->height,
                                 confirm ? tr(STR_CONFIRM_QUESTION) : status, detail, tint, true);
        } else {
            bool more = i + 1 < page_size && idx + 1 < total;
            if (g_has_wallpaper) fb_fill_rect(0, y, FB_WIDTH, h, RGB_CARD);
            if (status || focused || pressed) {
                uint16_t ink = confirm ? RGB_YELLOW : pressed || focused ? RGB_TEAL : RGB_GREEN;
                if (g_theme.glass_controls) ui_highlight(0, y, FB_WIDTH, h, ink, pressed);
                else fb_light(20, y + h/2, 292, 43, ink, pressed ? 15 : 8);
                fb_fill_rect(1, y + 8, 3, h - 16, ink);
            }
            int tx = 58, room = FB_WIDTH - tx - (focused && !active ? 26 : 12);
            draw_activity_icon(idx, LIST_MARK_X - LIST_MARK/2, y + (h - LIST_MARK) / 2, LIST_MARK);
            if (more) fb_fill_rect(tx, y + h + 1, FB_WIDTH - 14 - tx, 1, RGB_DIVIDER);
            const font_aa_t *name_font = ui_display_font();
            bool playing = active && !confirm;
            bool wide = fb_text_width_aa(name, &g_font_title) > room;
            if (!status || (playing && wide)) {
                if (playing) {
                    room -= 17;
                    ui_playing_mark(FB_WIDTH - 26, y + h/2, tint);
                }
                ui_label(tx, y, room, h, name, name_font, RGB_WHITE, false);
            } else {
                int name_h = h - detail->height - 2;
                if (name_font->height > name_h || fb_text_width_aa(name, name_font) > room) name_font = &g_font_title;
                if (!wide && name_font->height < name_h) name_h = name_font->height;
                int ty = y + (h - name_h - detail->height - 2) / 2;
                ui_label(tx, ty, room, name_h, name, name_font, RGB_WHITE, false);
                int lead = playing ? 20 : 0;
                if (playing) ui_playing_mark(tx, ty + name_h + 2 + detail->height/2, tint);
                ui_label(tx + lead, ty + name_h + 2, room - lead, detail->height, status, detail, tint, false);
            }
            if (focused && !playing) fb_chevron(FB_WIDTH - 17, y + h / 2, false, status ? tint : RGB_TEAL);
        }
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
    draw_activity_card(act, x_off, UI_CONTENT_Y + HOME_PAGE_PITCH,
                       confirm ? tr(ui_key_focus() ? STR_CONFIRM_PRESS_OK : STR_PRESS_AGAIN_TO_CONFIRM) : active ? tr(STR_ACTIVE) : NULL,
                       confirm ? RGB_YELLOW : RGB_GREEN);
}

/* Use the same moving mark on the carousel. A smaller end dot
 * indicates more activities beyond this window. */
static void render_page_dots(int page, int pages) {
    if (pages <= 1) return;
    int shown = pages > 15 ? 15 : pages;
    int first = page - shown/2;
    if (first < 0) first = 0;
    if (first + shown > pages) first = pages - shown;
    int left = (FB_WIDTH - (shown - 1) * PAGE_DOT_PITCH - PAGE_MARK_W) / 2;
    int travel = (page - first) * FB_WIDTH - home_scroll_offset();
    if (travel < 0) travel = 0;
    if (travel > (shown - 1) * FB_WIDTH) travel = (shown - 1) * FB_WIDTH;
    int position = (travel * 256 + FB_WIDTH/2) / FB_WIDTH;
    ui_page_marks(left, UI_CONTENT_Y + HOME_PAGE_PITCH + 4, shown, PAGE_DOT_PITCH,
                  position, first != 0, first + shown < pages);
}

void render_activities_screen(void) {
    if(g_theme.footer_navigation && activity_list_count()>0) {
        int offset=list_scroll_offset();
        fb_clip_rows(UI_CONTENT_Y,STOCK_FOOTER_Y);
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
        ui_empty(tr(STR_NO_ACTIVITIES), tr(STR_SYNCING_WITH_HUB), NULL);
        return;
    }

    int page = (g_current_view == VIEW_ACTIVITIES ? g_selected_activity : home_landing_selection()) / page_size;
    int total_pages = (total + page_size - 1) / page_size;

    if (home_layout_is_carousel()) {
        /* One activity per page; a drag slides the page sideways and its neighbour in */
        int off = home_scroll_offset();
        fb_clip_rows(UI_CONTENT_Y, UI_CONTENT_Y + HOME_PAGE_PITCH);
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
    bool off = strcmp(g_switching_target_id, "-1") == 0;
    const rf_activity_t *act = rf_activity_by_id(g_switching_target_id);
    const char *name = off ? tr(STR_POWERING_OFF_ALL) : g_switching_target_name;
    ui_status_title(tr(STR_SWITCHING_ACTIVITY));
    char icon[192] = {0};
    if (off) {
        if (!theme_keyword_icon("power", icon, sizeof(icon)))
            snprintf(icon, sizeof(icon), "/opt/luadraws/appscommon/asset/home/power_icon.png");
    } else resolve_activity_icon_for_id(g_switching_target_id, act ? act->icon_id : 0, act ? act->icon : NULL,
                                      name, icon, sizeof(icon));
    bool drawn = icon[0] && ui_activity_mark(FB_WIDTH/2, SWITCH_ICON_Y, SWITCH_ICON_SIZE, icon);
    ui_label(12, drawn ? SWITCH_LABEL_Y : 78, 216, SWITCH_LABEL_H, name, ui_display_font(), RGB_WHITE, true);

    rf_act_step_t steps[32];
    uint32_t total = 0;
    int count = build_combined_activity_sequence(g_active_activity_id, g_switching_target_id, steps, 32, &total);
    if (!total) total = g_switching_total_ms ? g_switching_total_ms : 2000;
    uint64_t elapsed = ms_since(get_monotonic_ms(), g_switching_start_ms);
    int step = 0;
    uint64_t end = 0;
    while (step + 1 < count && elapsed >= (end += steps[step].delay_ms)) step++;

    /* Time is only an estimate. A full bar must not imply the Hub is done. */
    int progress = elapsed >= total ? 100 : (int)(elapsed * 100 / total);
    /* Keep moving while the Hub finishes, even after its time estimate. */
    ui_progress(180, elapsed >= total ? -1 : progress, RGB_TEAL);
    const char *detail = count && steps[step].name[0] ? steps[step].name :
                         tr(off ? STR_PLEASE_WAIT : STR_CONFIGURING_DEVICES);
    ui_label(12, 192, 216, 48, detail, &g_font_main, RGB_TEAL, true);
    char timing[64], part[24] = "";
    if (count > 0) snprintf(part, sizeof(part), "%d / %d    ", step + 1, count);
    if (elapsed >= total) snprintf(timing, sizeof(timing), "%s%s", part, tr(STR_WAIT_FOR_HUB));
    else {
        unsigned tenths = (unsigned)((total - elapsed + 99) / 100);
        snprintf(timing, sizeof(timing), "%s~%u.%u s", part, tenths / 10, tenths % 10);
    }
    ui_label(10, 242, 220, 30, timing, g_theme.font_main_base, RGB_TEXT_MUTED, true);
    ui_label(10, 275, 220, 42, tr(STR_SCREEN_LOCKED_SWITCH), g_theme.font_main_base, RGB_TEXT_MUTED, true);
}
