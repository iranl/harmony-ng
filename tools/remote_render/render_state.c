/* Sets up the firmware's state for a render and draws tool-only screens. */
#include "render_state.h"
#include "remote_fb.h"
#include "remote_config.h"
#include "remote_link.h"
#include "remote_ui.h"
#include "remote_rf.h"
#include "remote_rf_ota.h"
#include "remote_ui_scroll.h"
#include "remote_ha.h"

#define KEYWORD_COUNT 17

extern time_t g_host_wall_time;
extern uint8_t g_host_fix_nr; /* host_platform.c */

static const char *activity_keyword(int i) {
    if (strcmp(g_activities[i].id, "-1") == 0) return "power";
    for (int r = 0; r < g_rf_activity_count; r++) {
        if (strcmp(g_rf_activities[r].id, g_activities[i].id) == 0) {
            return rf_activity_icon_keyword(rf_activity_icon_type(g_rf_activities[r].icon, g_rf_activities[r].name, NULL));
        }
    }
    return rf_activity_icon_keyword(rf_activity_icon_type(NULL, g_activities[i].name, NULL));
}

/* Icon file for a keyword: <dir>/<keyword>.png, or the stock asset the firmware picks today */
static void keyword_icon_path(const char *icons, const char *keyword, char *out, size_t len) {
    if (icons && icons[0] && strcmp(icons, "classic") != 0) {
        snprintf(out, len, "%s/%s.png", icons, keyword);
    } else if (strcmp(keyword, "power") == 0) {
        snprintf(out, len, "/opt/luadraws/appscommon/asset/commands/116.png");
    } else {
        resolve_activity_icon(0, keyword, keyword, out, len);
    }
}

/* The requested selection as an index into g_activities: the firmware never stores one outside
   0..g_activity_count-1, so the shared drawing code does not check it (--select 40 read past
   the end of the array) */
static int clamp_activity(int sel) {
    if (g_activity_count <= 0 || sel < 0) return 0;
    return sel >= g_activity_count ? g_activity_count - 1 : sel;
}

/* The list of single fixes, as the Hub sends it for the first devices: --select picks the row (0 is
 * "Everything"); help-list-sent: that fix has just been sent, help-list-silent: the Hub does not say */
static void render_help_list(const render_options_t *o) {
    static const struct { uint8_t flags; const char *text, *on_input; } k[] = {
        { RF_FIXF_NEEDED, "", "" },
        { RF_FIXF_INPUT | RF_FIXF_NEEDED, "HDMI 2", "HDMI 1" },
        { RF_FIXF_NOT_NEEDED, "", "" },
        { RF_FIXF_INPUT | RF_FIXF_NOT_NEEDED, "Game", "" },
        { 0, "", "" },
        { RF_FIXF_INPUT, "TV", "" },
    };
    const int n = sizeof(k) / sizeof(k[0]);
    for (int i = 0; i < n; i++) {
        rf_frame_t f = {0};
        f.payload[1] = g_host_fix_nr;
        f.payload[2] = (uint8_t)i;
        if (k[i].on_input[0]) {
            f.payload[0] = RF_FIXST_INPUT;
            memcpy(&f.payload[3], k[i].on_input, strlen(k[i].on_input));
            ui_help_on_fix_status(&f);
            memset(&f.payload[3], 0, 22);
        }
        f.payload[0] = RF_FIXST_ENTRY;
        f.payload[3] = (uint8_t)n;
        f.payload[4] = k[i].flags;
        if (i / 2 < g_rf_device_count) memcpy(&f.payload[5], g_rf_devices[i / 2].id, strnlen(g_rf_devices[i / 2].id, 8));
        memcpy(&f.payload[13], k[i].text, strlen(k[i].text));
        ui_help_on_fix_status(&f);
    }
    for (int i = 0; i < o->select; i++) ui_help_handle_key(108);
    if (strcmp(o->view, "help-list") != 0) {
        ui_help_handle_key(28);
        rf_frame_t f = {0};
        f.payload[0] = strcmp(o->view, "help-list-silent") == 0 ? RF_FIXST_NO_ANSWER : RF_FIXST_SENT;
        f.payload[1] = g_host_fix_nr;
        ui_help_on_fix_status(&f);
    }
}

/* The step a switch is at, as the Hub sends it */
static void render_step(uint8_t state, uint8_t why, uint8_t step, const char *command) {
    rf_frame_t f = {0};
    f.payload[0] = state;
    f.payload[1] = rf_step_tag(g_switching_target_id);
    f.payload[2] = step;
    f.payload[3] = 6;
    f.payload[4] = why;
    if (g_rf_device_count) memcpy(&f.payload[5], g_rf_devices[0].id, strnlen(g_rf_devices[0].id, 8));
    memcpy(&f.payload[13], command, strlen(command));
    ui_steps_on_frame(&f);
}

static void set_view(const render_options_t *o) {
    const char *v = o->view ? o->view : "activities";
    g_is_syncing_config = false;
    g_is_switching_activity = false;
    g_is_ota_updating = false;
    g_unpair_confirm_active = false;
    g_menu_open = false;
    g_key_hint_pending = false;
    g_link_panel_open = false;
    g_charging_page_until_ms = 0;
    ui_help_close();
    ui_sleep_close();
    if (strcmp(v, "charging") == 0) {
        g_current_view = VIEW_ACTIVITIES;
        g_charging_page_until_ms = (uint32_t)(get_monotonic_ms() + 60000) | 1;
    } else if (strcmp(v, "menu") == 0 || strcmp(v, "hint") == 0 || strcmp(v, "link") == 0) {
        g_current_view = VIEW_ACTIVITIES;
        g_selected_activity = clamp_activity(o->select);
        g_menu_open = (strcmp(v, "menu") == 0);
        g_key_hint_pending = (strcmp(v, "hint") == 0);
        g_link_panel_open = (strcmp(v, "link") == 0);
    } else if (strcmp(v, "commands") == 0) {
        g_current_view = VIEW_DEVICES;
        g_selected_device_cmd = o->select;
    } else if (strcmp(v, "numpad") == 0) {
        g_current_view = VIEW_NUMPAD;
        g_numpad_sel = o->select;
    } else if (strcmp(v, "favorites") == 0) {
        g_current_view = VIEW_FAVORITES;
        g_fav_sel = o->select;
    } else if (strcmp(v, "gestures") == 0) {
        g_current_view = VIEW_GESTURES;
    } else if (strcmp(v, "devices") == 0) {
        g_current_view = VIEW_DEVICE_BROWSER;
        g_browse_dev = -1;
        g_browse_sel = o->select;
    } else if (strcmp(v, "ha-groups") == 0 || strcmp(v, "ha-areas") == 0 || strcmp(v, "ha-group") == 0) {
        /* the Home Assistant row's groups, by domain or (ha-areas) by area; --select picks the
           group of ha-group */
        g_current_view = VIEW_DEVICE_BROWSER;
        g_ha_group_by_area = strcmp(v, "ha-areas") == 0;
        g_browse_dev = -1;
        g_browse_ha = strcmp(v, "ha-group") == 0 ? 2 : 1;
        g_browse_ha_group = g_browse_ha == 2 ? o->select : 0;
        g_browse_sel = g_browse_ha == 2 ? 0 : o->select;
    } else if (strcmp(v, "device") == 0 || strcmp(v, "ha-slider") == 0 || strcmp(v, "ha-options") == 0 ||
               strcmp(v, "ha-device") == 0) {
        open_device_browser(); /* no options left open by the last render */
        g_browse_dev = o->select;
        g_browse_sel = 0;
    } else if (strcmp(v, "settings") == 0) {
        g_current_view = VIEW_SETTINGS;
    } else if (strcmp(v, "pairing") == 0 || strcmp(v, "unpair") == 0) {
        g_current_view = VIEW_PAIRING;
        g_unpair_confirm_active = strcmp(v, "unpair") == 0;
        g_selected_pair_opt = g_unpair_confirm_active ? 1 : 0;
    } else if (strcmp(v, "not-paired") == 0) {
        g_current_view = VIEW_NOT_PAIRED;
    } else if (strncmp(v, "help-", 5) == 0) {
        /* Help over the activity screen, driven by the frames the Hub sends: the list of single
         * fixes, help-no-list: it did not load; else the whole Help, picked there */
        g_current_view = VIEW_DEVICES;
        ui_help_close();
        ui_help_start();
        rf_frame_t f = {0};
        if (strncmp(v, "help-list", 9) == 0) {
            render_help_list(o);
            return;
        }
        if (strcmp(v, "help-loading") == 0) return;
        f.payload[0] = RF_FIXST_FAILED;
        f.payload[1] = g_host_fix_nr;
        ui_help_on_fix_status(&f);
        if (strcmp(v, "help-no-list") == 0) return;
        ui_help_handle_key(28);
        memset(&f, 0, sizeof(f));
        f.payload[0] = RF_HELP_STARTED;
        ui_help_on_status(&f);
        if (strcmp(v, "help-wait") != 0) {
            f.payload[0] = RF_HELP_QUESTION;
            f.payload[2] = strcmp(v, "help-done") == 0 ? 1 : 2;
            int d = 0;
            for (int i = 0; i < g_rf_activity_count; i++) {
                if (strcmp(g_rf_activities[i].id, g_active_activity_id) == 0 && g_rf_activities[i].dev_count) d = g_rf_activities[i].devs[0];
            }
            if (d < g_rf_device_count) snprintf((char *)&f.payload[3], 9, "%s", g_rf_devices[d].id);
            ui_help_on_status(&f);
        }
        if (strcmp(v, "help-done") == 0) {
            ui_help_handle_key(106); /* No */
            ui_help_handle_key(28);
        }
    } else if (strcmp(v, "sleep") == 0 || strcmp(v, "sleep-on") == 0) {
        /* The Sleep Timer screen over the activity screen, as the Hub's answer leaves it: no timer,
         * or one with 28 minutes left; --select picks the button (0..7 durations, 8 Cancel) */
        g_current_view = VIEW_DEVICES;
        ui_sleep_open();
        rf_frame_t f = {0};
        f.payload[0] = strcmp(v, "sleep-on") == 0 ? RF_SLEEP_ON : RF_SLEEP_OFF;
        f.payload[1] = strcmp(v, "sleep-on") == 0 ? 28 : 0;
        ui_sleep_on_status(&f);
        if (o->select >= 0 && o->select <= 8) ui_sleep_preview(strcmp(v, "sleep-on") == 0, f.payload[1], o->select);
    } else if (strncmp(v, "switching", 9) == 0 || strcmp(v, "power-off") == 0) {
        bool off = !strcmp(v, "power-off") || !g_activity_count;
        int i = clamp_activity(o->select);
        g_is_switching_activity = true;
        snprintf(g_switching_target_id, sizeof(g_switching_target_id), "%s", off ? "-1" : g_activities[i].id);
        snprintf(g_switching_target_name, sizeof(g_switching_target_name), "%s", off ? "PowerOff" : g_activities[i].name);
        g_switching_start_ms = get_monotonic_ms() - 1300;
        g_switching_total_ms = 3500;
        ui_steps_reset();
        if (strcmp(v, "switching-failed") == 0) render_step(RF_STEP_FAILED, RF_STEP_WHY_NO_ANSWER, 2, "PowerToggle");
        if (strcmp(v, "switching-step") == 0 || strcmp(v, "switching-failed") == 0) {
            render_step(RF_STEP_SKIPPED, RF_STEP_WHY_ALREADY_ON, 3, "InputHdmi1");
        } else if (strcmp(v, "switching-ask") == 0) {
            render_step(RF_STEP_ASK, RF_STEP_WHY_NO_ANSWER, 3, "InputHdmi1");
        }
    } else if (strcmp(v, "ota") == 0) {
        g_is_ota_updating = true;
        g_ota_total_bytes = 1024 * 1024;
        g_ota_received_bytes = 400 * 1024;
        g_ota_total_chunks = 8192;
        g_ota_received_chunks = 3200;
        ota_publish_progress(OTA_RECEIVING);
    } else if (strcmp(v, "sync") == 0) {
        g_is_syncing_config = true;
        g_sync_chunk_count = o->sync_done;
        g_sync_total = o->sync_total;
    } else {
        g_current_view = VIEW_ACTIVITIES;
        g_selected_activity = clamp_activity(o->select);
    }
}

/* --ui-state: each item applied as the remote applies an RF_MSG_UI_STATE frame */
static void apply_ui_state_spec(const char *spec) {
    if (!spec) return;
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", spec);
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        unsigned a = 0, b = 0, lv = RF_UI_LEVEL_NONE;
        char val[16] = {0};
        uint8_t p[25] = {0};
        p[0] = g_config_version;
        p[1] = 1;
        if (sscanf(tok, "b%u=%15s", &a, val) == 2) p[2] = RF_UI_KIND_BUTTON;
        else if (sscanf(tok, "d%u.%u=%15s", &a, &b, val) == 3) p[2] = RF_UI_KIND_DEV_CMD;
        else continue;
        if (strncmp(val, "on", 2) == 0 && val[2]) lv = (unsigned)atoi(val + 2);
        p[3] = (uint8_t)a;
        p[4] = (uint8_t)b;
        p[5] = strncmp(val, "on", 2) == 0 ? RF_UI_STATE_ON : strcmp(val, "off") == 0 ? RF_UI_STATE_OFF : RF_UI_STATE_UNKNOWN;
        p[6] = (uint8_t)lv;
        apply_ui_state(p, sizeof(p));
    }
}

void render_load(const render_options_t *o) {
    g_language = remote_lang_from_code(o->language);
    g_remote_skin_id = (uint8_t)o->skin;
    g_settings_subview = o->settings_page;
    g_fs_root = o->root ? o->root : "";
    /* The status bar shows localtime(); mktime() makes it the requested time in any time zone
       (the browser build follows the browser's zone, whatever TZ says) */
    struct tm clock = { .tm_year = 126, .tm_mday = 1, .tm_hour = o->minutes / 60, .tm_min = o->minutes % 60, .tm_isdst = -1 };
    g_host_wall_time = mktime(&clock);
    g_font_size = (o->font_size && strcmp(o->font_size, "large") == 0) ? RF_FONT_LARGE
                : (o->font_size && strcmp(o->font_size, "xlarge") == 0) ? RF_FONT_XLARGE : RF_FONT_NORMAL;
    theme_load(o->theme);
    snprintf(g_theme_manual, sizeof(g_theme_manual), "%s", g_theme.name);
    g_home_layout = o->layout && strcmp(o->layout, "grid") == 0 ? HOME_LAYOUT_GRID
                  : o->layout && strcmp(o->layout, "list") == 0 ? HOME_LAYOUT_LIST
                  : o->layout && strcmp(o->layout, "carousel") == 0 ? HOME_LAYOUT_CAROUSEL : HOME_LAYOUT_THEME;
    load_rf_config();
    apply_ui_state_spec(o->ui_state);
    load_wallpaper_asset();
    g_rf_link_connected = !o->no_hub;
    /* Samples behind the link indicator, as the remote records them over the last 30 s */
    link_reset();
    uint64_t now = get_monotonic_ms();
    g_last_hub_frame_ms = o->hub_silent ? now - 14000 : now - 400;
    if ((o->link_loss > 0 || o->hub_silent) && now > 30000) {
        for (int i = 0; i < 30; i++) { /* a query every 800 ms, as the remote sends them */
            uint64_t t = now - 25000 + i * 800;
            bool lost = i % 10 < o->link_loss / 10;
            link_note_status(o->hub_silent || !lost, t);
            link_note_query((uint8_t)i, t);
            if (!o->hub_silent && !lost) link_note_reply((uint8_t)i, t + 100);
        }
    }
    g_pairing_state = 2;
    g_initial_sync_received = true;
    g_battery_info.percent = (uint8_t)o->battery;
    g_battery_info.charging = o->charging ? 1 : 0;
    snprintf(g_battery_info.powersource, sizeof(g_battery_info.powersource), "%s", o->usb ? "usb" : "battery");
    g_active_activity_id[0] = '\0';
    g_active_activity_name[0] = '\0';
    if (o->active) {
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", o->active);
        for (int i = 0; i < g_activity_count; i++) {
            if (strcmp(g_activities[i].id, o->active) == 0) {
                snprintf(g_active_activity_name, sizeof(g_active_activity_name), "%s", g_activities[i].name);
            }
        }
    }
    if (o->icons && o->icons[0] && strcmp(o->icons, "classic") != 0) {
        for (int i = 0; i < g_activity_count; i++) {
            keyword_icon_path(o->icons, activity_keyword(i), g_activities[i].icon_path, sizeof(g_activities[i].icon_path));
        }
    }
    set_view(o);
    if (g_current_view == VIEW_SETTINGS && g_settings_subview == SETTINGS_VIEW_THEME_PICKER)
        settings_open_theme_picker(SETTINGS_COLOUR);
    home_scroll_set_offset(o->scroll);
    if (o->has_list_top) list_scroll_to(o->list_top);
    else list_scroll_set_drag(o->scroll);
    if (o->view && (strcmp(o->view, "ha-group") == 0 || strcmp(o->view, "ha-slider") == 0 ||
                    strcmp(o->view, "ha-options") == 0 || strcmp(o->view, "ha-device") == 0)) {
        /* the Home Assistant devices' states as RF_MSG_HA_STATE gives them: every third one off,
           the others on at a level that grows with the index */
        int k = 0;
        for (int i = 0; i < g_rf_device_count; i++) {
            if (!remote_ha_is_device(i)) continue;
            uint8_t p[25] = {0};
            memcpy(p, g_rf_devices[i].id, strnlen(g_rf_devices[i].id, 4));
            p[4] = 1;
            p[5] = k % 3 == 1 ? 0 : 1;
            unsigned level = p[5] ? 70 + 310 * (unsigned)k : 0xFFFF;
            p[6] = (uint8_t)(level & 0xFF);
            p[7] = (uint8_t)(level >> 8);
            p[8] = 350 & 0xFF; /* volume */
            p[9] = 350 >> 8;
            p[11] = 1; /* the second option of the input select */
            /* a light at 2700 K of 2000 to 6535, every second one at a violet instead */
            p[12] = p[13] = p[14] = p[15] = 0xFF;
            if (p[5]) {
                unsigned at = k / 3 % 2 ? 760 : 155;
                p[at == 760 ? 14 : 12] = (uint8_t)(at & 0xFF);
                p[at == 760 ? 15 : 13] = (uint8_t)(at >> 8);
            }
            p[16] = 2000 & 0xFF; p[17] = 2000 >> 8;
            p[18] = 6535 & 0xFF; p[19] = 6535 >> 8;
            /* a thermostat on its second mode, or its first when it is off (list "Off" first in the
               config), and the first fan speed, near the middle of its range; its room at 22.4 */
            p[20] = p[5];
            p[22] = 224;
            for (int c = 0; c < 256; c++) {
                remote_ha_range_t r;
                if (!remote_ha_range(i, c, &r)) continue;
                int steps = (int)((r.high - r.low) / r.step + 1e-6);
                level = (unsigned)(steps * 2 / 5 * r.step / (r.high - r.low) * 1000 + 0.5);
                p[6] = (uint8_t)(level & 0xFF);
                p[7] = (uint8_t)(level >> 8);
            }
            remote_ha_state_frame(p);
            k++;
        }
    }
    if (o->view && strcmp(o->view, "ha-options") == 0) {
        /* the options of a Home Assistant device's first select */
        for (int i = 0; i < browser_item_count(); i++) {
            const rf_dev_cmd_t *c = browser_cmd(i);
            if (!c || remote_ha_kind(g_browse_dev, c->cmd_idx) != RF_HA_KIND_SELECT) continue;
            device_browser_activate_at(i, FB_WIDTH / 2);
            if (o->has_list_top) list_scroll_to(o->list_top);
            else list_scroll_set_drag(o->scroll);
            break;
        }
    }
    if (o->view && strcmp(o->view, "ha-slider") == 0) {
        /* a Home Assistant device's first row, its slider, held by a finger at 60 % of the track */
        int y = UI_CONTENT_Y;
        while (y < FB_HEIGHT && list_item_at(FB_WIDTH / 2, y) != 0) y++;
        int from = FB_WIDTH / 2, x = HA_TRACK_X + HA_TRACK_W * 6 / 10;
        /* a drag moves the value by its distance from the one shown */
        const rf_dev_cmd_t *c = browser_cmd(0);
        int shown = c ? remote_ha_value(g_browse_dev, c->cmd_idx) : -1;
        if (shown >= 0) x = from + HA_TRACK_W * (600 - shown) / RF_HA_SLIDER_SCALE;
        ha_slider_touch_down(from, y + 4);
        ha_slider_touch_move(x, y + 6);
    }
}

void render_keyword_sheet(const char *title, const char *icons) {
    if (g_has_wallpaper) memcpy(g_backbuffer, g_bg_wallpaper, sizeof(g_backbuffer));
    else memset(g_backbuffer, 0x10, sizeof(g_backbuffer));
    fb_fill_rect(0, 0, FB_WIDTH, 26, RGB_HEADER);
    fb_draw_text_aa(8, 5, title, RGB_WHITE, &g_font_main);
    fb_fill_rect(0, 26, FB_WIDTH, 1, RGB_DIVIDER);

    for (int k = 0; k < KEYWORD_COUNT; k++) {
        const char *kw = rf_activity_icon_keyword((uint8_t)(k + 1));
        int x = (k % 4) * 60, y = 30 + (k / 4) * 58;
        fb_fill_rect(x + 8, y, 44, 44, 0x18C3);
        fb_draw_rect(x + 8, y, 44, 44, 0x31A6);
        char path[160];
        keyword_icon_path(icons, kw, path, sizeof(path));
        if (!blit_png_file(x + 10, y + 2, 40, 40, path)) {
            fb_draw_text(x + 26, y + 18, "?", RGB_RED, 0, 1);
        }
        int tw = fb_text_width_aa(kw, &g_font_main);
        fb_draw_text_aa(x + (60 - tw) / 2, y + 43, kw, RGB_TEXT_MUTED, &g_font_main);
    }
}

void render_copy_out(uint8_t *canvas, int cw, int ox, int oy, int channels) {
    for (int y = 0; y < FB_HEIGHT; y++) {
        for (int x = 0; x < FB_WIDTH; x++) {
            uint16_t p = g_backbuffer[y * FB_WIDTH + x];
            uint8_t r = (p >> 11) & 0x1F, g = (p >> 5) & 0x3F, b = p & 0x1F;
            uint8_t *d = &canvas[((size_t)(oy + y) * cw + ox + x) * channels];
            d[0] = (uint8_t)((r << 3) | (r >> 2));
            d[1] = (uint8_t)((g << 2) | (g >> 4));
            d[2] = (uint8_t)((b << 3) | (b >> 2));
            if (channels == 4) d[3] = 255;
        }
    }
}
