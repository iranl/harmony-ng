/* The status bar menu, the RF link panel and the one-time key hint.
 * The menu opens from the gear at the left of the status bar, or from a long press of the
 * Activities key, and holds actions that have no physical key. */
#include "remote_ui.h"
#include "remote_ui_scroll.h"
#include "remote_fb.h"
#include "remote_config.h"
#include "remote_plugin_app.h"

#include <stdio.h>
#include <string.h>

typedef enum { MENU_HELP, MENU_SETTINGS, MENU_DEVICES, MENU_EDIT, MENU_SLEEP, MENU_FAVORITES, MENU_APPS } menu_item_t;

#define MENU_X     4
#define MENU_Y     36
#define MENU_W     178
#define MENU_ROW_H 44
#define MENU_MAX   7

static int menu_items(menu_item_t *out) {
    int n = 0;
    if (remote_activity_running()) out[n++] = MENU_HELP;
    if (g_theme.footer_navigation) out[n++] = MENU_DEVICES;
    out[n++] = MENU_SETTINGS;
    if (remote_plugin_app_count() > 0) out[n++] = MENU_APPS; /* apps of remote plugins */
    if (g_theme.footer_navigation) {
        out[n++] = MENU_EDIT;
        out[n++] = MENU_SLEEP;
        if (activity_favorites_enabled()) out[n++] = MENU_FAVORITES;
    }
    return n;
}

int ui_menu_item_count(void) {
    menu_item_t items[MENU_MAX];
    return menu_items(items);
}

static int saved_list_offset;

void ui_menu_open(void) {
    if(g_theme.footer_navigation && !g_menu_open)saved_list_offset=list_scroll_offset();
    g_menu_open = true;
    g_menu_sel = 0;
    if(g_theme.footer_navigation)list_scroll_to(0);
    g_screen_dirty = true;
}

void ui_menu_close(void) {
    bool was_open=g_menu_open;
    g_menu_open = false;
    if(g_theme.footer_navigation && was_open)list_scroll_to(saved_list_offset);
    g_screen_dirty = true;
}

static void menu_activate(int idx) {
    menu_item_t items[MENU_MAX];
    int n = menu_items(items);
    ui_menu_close();
    if (idx < 0 || idx >= n) return;
    switch (items[idx]) {
        case MENU_DEVICES: open_device_browser(); break;
        case MENU_SLEEP: ui_sleep_open(); break;
        case MENU_APPS: ui_apps_open(); break;
        case MENU_FAVORITES: favorites_open(); break;
        case MENU_EDIT:
            show_notice(tr(STR_EDIT_WEBUI_NOTICE),3000);break;
        case MENU_HELP:
            ui_help_start();
            break;
        case MENU_SETTINGS:
            g_current_view = VIEW_SETTINGS;
            g_settings_subview = SETTINGS_VIEW_CATEGORIES;
            g_selected_sub_item = 0;
            g_factory_reset_stage = 0;
            break;
    }
}

void render_menu(void) {
    menu_item_t items[MENU_MAX];
    int n = menu_items(items);
    if (g_theme.footer_navigation) {
        static const remote_str_id_t labels[] = {
            [MENU_HELP] = STR_HELP, [MENU_DEVICES] = STR_DEVICES, [MENU_SETTINGS] = STR_SETTINGS,
            [MENU_EDIT] = STR_EDIT_WEBUI, [MENU_SLEEP] = STR_SLEEP_TIMER, [MENU_FAVORITES] = STR_FAVORITES,
            [MENU_APPS] = STR_APPS
        };
        if (g_theme.glass_rows && g_has_wallpaper)
            memcpy(g_backbuffer, g_bg_wallpaper, sizeof(g_backbuffer));
        else fb_fill_rect(0, 0, FB_WIDTH, FB_HEIGHT, g_theme.glass_rows ? RGB_BG : 0x1b53);
        fb_fill_rect(0, 0, FB_WIDTH, 36, g_theme.glass_rows ? g_theme.pal.header : 0x120c);
        fb_draw_text_aa(8,8,tr(STR_ORIGINAL_MENU),RGB_WHITE,&g_font_title);
        fb_draw_text_aa(213,8,"X",RGB_WHITE,&g_font_title);
        int off=list_scroll_offset(); fb_clip_rows(38,320);
        for(int i=0;i<n;i++) {
            int y=38+i*54-off;
            if(y+54<=38 || y>=320)continue;
            if (g_theme.glass_rows)
                fb_glass_card(6, y + 3, FB_WIDTH - 12, 48, i == g_menu_sel ? RGB_CARD_SEL : RGB_CARD);
            if (i == g_menu_sel)
                fb_fill_rect(0, y, 4, 53, RGB_WHITE);
            char fit[128];
            fb_draw_text_aa(14, y + (54 - g_font_title.height) / 2,
                            fb_fit_text_aa(fit, sizeof(fit), tr(labels[items[i]]), &g_font_title, FB_WIDTH - 28),
                            RGB_WHITE, &g_font_title);
            if (!g_theme.glass_rows) fb_fill_rect(8,y+53,224,1,0x5497);
        }
        fb_clip_reset();return;
    }
    int h = n * MENU_ROW_H + 4;
    ui_scrim();
    ui_key(MENU_X, MENU_Y, MENU_W, h, false, false);
    for (int i = 0; i < n; i++) {
        int y = MENU_Y + 2 + i * MENU_ROW_H;
        bool sel = i == g_menu_sel && ui_local_focus();
        bool down = ui_panel_pressed(MENU_X, y, MENU_W, MENU_ROW_H);
        ui_row(MENU_X + 2, y, MENU_W - 4, MENU_ROW_H, sel, down, i + 1 < n);
        const char *icon = NULL, *label = "";
        switch (items[i]) {
            case MENU_HELP:
                icon = "/opt/luadraws/appscommon/asset/footer/help.png";
                label = tr(STR_HELP);
                break;
            case MENU_SETTINGS:
                icon = "/opt/luadraws/appscommon/asset/footer/settings.png";
                label = tr(STR_SETTINGS);
                break;
            case MENU_APPS:
                label = tr(STR_APPS);
                break;
            default: break;
        }
        if (!blit_png_file(MENU_X + 10, y + 11, 22, 22, icon)) {
            if (items[i] == MENU_SETTINGS) fb_draw_cog(MENU_X + 21, y + 22, RGB_WHITE);
            else if (items[i] == MENU_APPS) { /* four tiles */
                for (int t = 0; t < 4; t++) fb_fill_rect(MENU_X + 12 + (t % 2) * 10, y + 13 + (t / 2) * 10, 8, 8, RGB_WHITE);
            } else fb_draw_text_aa(MENU_X + 15, y + 8, "?", RGB_WHITE, &g_font_title);
        }
        ui_label(MENU_X + 42, y, MENU_W - 51, MENU_ROW_H, label, &g_font_title, RGB_WHITE, false);
    }
}

/* Keys that drive the open menu; returns false for keys the menu leaves alone */
bool ui_menu_handle_key(int code) {
    menu_item_t items[MENU_MAX];
    int n = menu_items(items);
    ui_local_key_used();
    switch (code) {
        case 103: case 78:  /* KEY_UP, rocker up */
            g_menu_sel = (g_menu_sel + n - 1) % n;
            break;
        case 108: case 74:  /* KEY_DOWN, rocker down */
            g_menu_sel = (g_menu_sel + 1) % n;
            break;
        case 28: case 352: case 148:  /* OK (KEY_ENTER, KEY_OK), KEY_PROG1 */
            menu_activate(g_menu_sel);
            break;
        case 158: case 202: case 174:  /* Back, KEY_PROG3, Exit */
            ui_menu_close();
            break;
        default:
            return false;
    }
    if(g_theme.footer_navigation && g_menu_open)list_scroll_reveal(get_monotonic_ms());
    render_screen();
    return true;
}

/* A tap on a row chooses it; a tap anywhere else closes the menu */
void ui_menu_handle_tap(int x, int y) {
    menu_item_t items[MENU_MAX];
    int n = menu_items(items);
    if(g_theme.footer_navigation) {
        if(y<38){if(x>=195)ui_menu_close();}
        else {int idx=list_item_at(x,y);if(idx>=0)menu_activate(idx);}
        render_screen();return;
    }
    int row = (y - MENU_Y - 2) / MENU_ROW_H;
    if (x >= MENU_X && x < MENU_X + MENU_W && y >= MENU_Y + 2 && row < n) {
        menu_activate(row);
    } else {
        ui_menu_close();
    }
    render_screen();
}

/* Dismisses the key hint if it is showing; returns true when the input was used for that */
bool ui_key_hint_dismiss(void) {
    if (!g_key_hint_pending || !is_remote_paired() || g_menu_open) return false;
    g_key_hint_pending = false;
    save_settings_conf();
    render_screen();
    return true;
}

/* RF link details below the status bar, opened by tapping the link indicator */
void render_link_panel(void) {
    link_quality_t q;
    uint64_t now = get_monotonic_ms();
    link_quality(now, &q);

    const char *msg = q.state == LINK_NO_HUB ? tr(STR_LINK_LOST) : q.state == LINK_HUB_SILENT ? tr(STR_LINK_HUB_SILENT) : NULL;
    int y = UI_CONTENT_Y + 3, h = msg ? 173 : 136;
    ui_scrim();
    ui_key(6, y, FB_WIDTH - 12, h, false, false);
    ui_label(16, y+5, FB_WIDTH-32, 33, tr(STR_LINK_TITLE), &g_font_title, RGB_WHITE, false);
    int ry = y + 40;
    if (msg) {
        ui_label(16, ry, FB_WIDTH-32, 36, msg, &g_font_main, RGB_RED, false);
        ry += 37;
    }

    char pct_up[8], pct_rep[8], age[16];
    snprintf(pct_up, sizeof(pct_up), q.status_pct < 0 ? "-" : "%d%%", q.status_pct);
    snprintf(pct_rep, sizeof(pct_rep), q.reply_pct < 0 ? "-" : "%d%%", q.reply_pct);
    uint64_t frame_age = ms_since(now, g_last_hub_frame_ms);
    if (g_last_hub_frame_ms == 0) snprintf(age, sizeof(age), "-");
    else if (frame_age < 10000) snprintf(age, sizeof(age), "%.1f s", frame_age / 1000.0);
    else if (frame_age < 120000) snprintf(age, sizeof(age), "%d s", (int)(frame_age / 1000));
    else snprintf(age, sizeof(age), "%d min", (int)(frame_age / 60000));

    const char *labels[3] = { tr(STR_LINK_UP), tr(STR_LINK_REPLIES), tr(STR_LINK_LAST_FRAME) };
    const char *values[3] = { pct_up, pct_rep, age };
    for (int i = 0; i < 3; i++, ry += 29) {
        int vw = fb_text_width_aa(values[i], &g_font_main);
        ui_label(16, ry, FB_WIDTH - 40 - vw, 29, labels[i], &g_font_main, RGB_TEXT_MUTED, false);
        fb_draw_text_aa(FB_WIDTH - 16 - vw, ry + (29 - g_font_main.height) / 2, values[i], RGB_WHITE, &g_font_main);
    }
}

/* Closes the link panel if it is open; returns true when it was */
bool ui_link_panel_dismiss(void) {
    if (!g_link_panel_open) return false;
    g_link_panel_open = false;
    g_screen_dirty = true;
    return true;
}
