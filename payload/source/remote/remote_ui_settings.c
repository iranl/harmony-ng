#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_power.h"
#include "remote_config.h"
#include "remote_rf.h"
#include "harmony_version.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/reboot.h>

int get_settings_sub_count(void) {
    switch (g_settings_subview) {
        case SETTINGS_VIEW_CATEGORIES: return 6;
        case SETTINGS_VIEW_ACTIVITIES: return 5;
        case SETTINGS_VIEW_DISPLAY:    return 9;
        case SETTINGS_VIEW_THEME_SCHEDULE: return 6;
        case SETTINGS_VIEW_TOUCH:      return 6;
        case SETTINGS_VIEW_POWER:      return 6;
        case SETTINGS_VIEW_SYSTEM:     return 3;
        case SETTINGS_VIEW_UPDATE:     return 2;
        case SETTINGS_VIEW_FACTORY_RESET: return 2;
        case SETTINGS_VIEW_REBOOT:        return 2;
        case SETTINGS_VIEW_SUSPEND:       return 2;
        default: return 0;
    }
}

/* Row geometry of the Settings pages, used by the drawing and by settings_item_at() */
#define SETTINGS_CAT_Y        UI_CONTENT_Y
#define SETTINGS_CONFIRM_Y     207
#define SETTINGS_CONFIRM_GAP   6
#define SETTINGS_CONFIRM_H     49
#define SETTINGS_UPDATE_INFO_Y (SETTINGS_LIST_Y + 4)
#define SETTINGS_UPDATE_INFO_H 92
#define SETTINGS_UPDATE_Y     (SETTINGS_UPDATE_INFO_Y + SETTINGS_UPDATE_INFO_H + 6)
#define SETTINGS_UPDATE_GAP   5
#define SETTINGS_UPDATE_H     50
#define SETTINGS_CAT_H        43
#define SETTINGS_CAT_GAP      3

static void settings_list_rows(int count, int *card_h, int *spacing) {
    int gap = (count >= 6) ? ((count >= 7) ? (count >= 9 ? 2 : 3) : 4) : 5;
    int max_h = (count > 0) ? ((318 - SETTINGS_LIST_Y - (count - 1) * gap) / count) : 36;
    int target_h = g_font_main.height + 14;
    int base_h = (count >= 9) ? 25 : ((count >= 8) ? 28 : ((count >= 7) ? 30 : ((count >= 6) ? 34 : 36)));
    if (g_theme.glass_controls && count <= 5) base_h = 44;
    if (target_h < base_h) target_h = base_h;
    if (target_h > max_h) target_h = max_h;
    *card_h = target_h;
    *spacing = gap;
}

int settings_item_at(int y) {
    int y0, h, gap, n = get_settings_sub_count();
    switch (g_settings_subview) {
        case SETTINGS_VIEW_CATEGORIES:
            y0 = SETTINGS_CAT_Y; h = SETTINGS_CAT_H; gap = SETTINGS_CAT_GAP;
            break;
        case SETTINGS_VIEW_FACTORY_RESET:
        case SETTINGS_VIEW_REBOOT:
        case SETTINGS_VIEW_SUSPEND:
            y0 = SETTINGS_CONFIRM_Y; h = SETTINGS_CONFIRM_H; gap = SETTINGS_CONFIRM_GAP;
            break;
        case SETTINGS_VIEW_UPDATE:
            y0 = SETTINGS_UPDATE_Y; h = SETTINGS_UPDATE_H; gap = SETTINGS_UPDATE_GAP;
            break;
        default:
            y0 = SETTINGS_LIST_Y;
            settings_list_rows(n, &h, &gap);
            break;
    }
    for (int i = 0; i < n; i++) {
        int cy = y0 + i * (h + gap);
        if (y >= cy && y < cy + h) return i;
    }
    return -1;
}

/* A thin selection edge leaves the full width for names and values.
 * The row rectangle is also the tap target, including for physical navigation. */
static void setting_row(int y, int h, bool selected, bool last) {
    bool down = ui_pressed(0, y, FB_WIDTH, h);
    ui_row(8, y, FB_WIDTH - 16, h, selected && ui_local_focus(), down, !last);
}

/* Theme symbols describe the setting (language, order, haptics, etc.).
 * Older themes retain the corresponding stock glyph. */
typedef struct { const char *symbol, *stock; } setting_icon_t;

static bool setting_icon(int x, int y, int size, setting_icon_t icon) {
    char path[128];
    if (icon.symbol && g_theme.dir[0]) {
        snprintf(path, sizeof(path), "%s/%s.png", g_theme.dir, icon.symbol);
        if (blit_png_file(x, y, size, size, path)) return true;
    }
    if (!icon.stock) return false;
    snprintf(path, sizeof(path), "/opt/luadraws/appscommon/asset/%s.png", icon.stock);
    return blit_png_file(x, y, size, size, path);
}

void render_settings_categories(void) {
    int card_h = SETTINGS_CAT_H;

    const char *cat_names[6] = {
        tr(STR_CAT_CONFIG),
        tr(STR_CAT_DISPLAY),
        tr(STR_CAT_TOUCH),
        tr(STR_CAT_POWER),
        tr(STR_CAT_SYSTEM),
        tr(STR_CAT_UPDATE)
    };
    const char *cat_descs[6] = {
        tr(STR_CAT_CONFIG_DESC),
        tr(STR_CAT_DISPLAY_DESC),
        tr(STR_CAT_TOUCH_DESC),
        tr(STR_CAT_POWER_DESC),
        tr(STR_CAT_SYSTEM_DESC),
        tr(STR_CAT_UPDATE_DESC)
    };
    static const setting_icon_t cat_icons[6] = {
        { "settings/preferences", "footer/devices" },
        { NULL, "hue/brightness" },
        { NULL, "gesture/gesturehand" },
        { NULL, "footer/flip" },
        { NULL, "pairing/connectHub" },
        { "settings/download", "footer/footermenu_sleeptimer" },
    };

    static const char *const art[] = {
        "categories/preferences", "categories/display", "categories/controls",
        "categories/power", "categories/system", "categories/updates"
    };
    bool rtl = remote_lang_is_rtl();
    bool ota = g_update_ota_available && harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0;
    for (int i = 0; i < 6; i++) {
        int y = SETTINGS_CAT_Y + i * (card_h + SETTINGS_CAT_GAP);
        setting_row(y, card_h, i == g_selected_category, i == 5 || g_theme.glass_controls);
        bool large = g_theme.glass_controls &&
                     setting_icon(rtl ? FB_WIDTH - 40 : 12, y + (card_h - 28)/2, 28,
                                  (setting_icon_t){art[i], NULL});
        bool has_icon = large || setting_icon(rtl ? FB_WIDTH - 36 : 16, y + (card_h - 20)/2, 20, cat_icons[i]);
        int inset = large ? 51 : has_icon ? 47 : 16;
        if (g_theme.glass_controls && i < 5)
            fb_fill_rect(rtl ? 12 : inset, y + card_h + 1, FB_WIDTH - inset - 12, 1, RGB_DIVIDER);
        const char *badge = i == 5 && ota ? tr(STR_DETAIL_FORMAT_UPDATE) :
                            i == 0 && g_update_config_available ? tr(STR_DETAIL_FORMAT_SYNC) : NULL;
        const font_aa_t *small = g_theme.font_main_base;
        int end = 29;
        if (badge) {
            int bw = fb_text_width_aa(badge, small);
            fb_draw_text_aa(rtl ? 14 : FB_WIDTH - 14 - bw, y + (card_h - small->height)/2,
                            badge, i == 5 ? RGB_YELLOW : RGB_TEAL, small);
            end = 19 + bw;
        } else fb_chevron(rtl ? 18 : FB_WIDTH - 19, y + card_h/2, rtl, RGB_TEXT_MUTED);
        int width = FB_WIDTH - end - inset;
        const font_aa_t *title = &g_font_title;
        if (fb_text_width_aa(cat_names[i], title) > width) title = &g_font_main;
        bool describe = title->height + small->height <= card_h - 2 &&
                        fb_text_width_aa(cat_descs[i], small) <= width;
        int top = y + (card_h - title->height - (describe ? small->height : 0)) / 2;
        char fit[96];
        fb_fit_text_aa(fit, sizeof(fit), cat_names[i], title, width);
        fb_draw_text_aa(rtl ? FB_WIDTH - inset - fb_text_width_aa(fit, title) : inset, top,
                        fit, RGB_WHITE, title);
        if (describe)
            fb_draw_text_aa(rtl ? FB_WIDTH - inset - fb_text_width_aa(cat_descs[i], small) : inset,
                            top + title->height, cat_descs[i], RGB_TEXT_MUTED, small);
    }
}

static void setting_heading(const char *text) {
    ui_back_heading(text, FB_WIDTH);
}

/* These are readouts of the same full-width tap targets. Only a genuine
 * two-state preference gets a switch. Timeouts, Night mode, haptic length
 * and other cycling values keep their labels. */
typedef enum { VALUE, SWITCH_OFF, SWITCH_ON, BRIGHTNESS, SUBPAGE } setting_control_t;
static setting_control_t toggle(bool on) { return on ? SWITCH_ON : SWITCH_OFF; }

static void draw_switch(int x, int cy, bool on, bool rtl) {
    /* The I/O marks keep the state readable on a dim LCD and mirror with
     * the thumb. The whole row remains the touch target. */
    uint16_t track = on ? RGB_TEAL : fb_mix(RGB_TEXT_MUTED, RGB_CARD, 7);
    int thumb = x + (on != rtl ? 17 : 2);
    int mark = x + (on != rtl ? 8 : 23);
    fb_round(x, cy - 8, 32, 16, 3, track, track);
    fb_round(thumb, cy - 6, 13, 12, 2, RGB_CARD, RGB_HEADER);
    if (on) fb_fill_rect(mark, cy - 3, 1, 6, RGB_CARD);
    else {
        fb_round(mark - 3, cy - 3, 6, 6, 3, RGB_CARD, RGB_CARD);
        fb_round(mark - 2, cy - 2, 4, 4, 2, track, track);
    }
}

static void draw_brightness(int x, int cy, bool rtl) {
    for (int i = 0; i < 5; i++) {
        int dx = x + (rtl ? 4 - i : i) * 9;
        uint16_t ink = i < g_brightness_val ? RGB_TEAL : RGB_CARD_BORDER;
        fb_round(dx, cy - 4, 7, 8, 1, fb_mix(ink, RGB_CARD, 6), ink);
    }
}

/* Keep custom theme IDs verbatim. The built-in labels fit at the base
 * size even when the selected list size is XL. */
static void schedule_label(char out[32], const char *name) {
    if (!g_theme.glass_controls) {
        fb_fit_text_aa(out, 32, name, &g_font_main, 85);
        return;
    }
    if (!strcmp(name, "classic")) name = "Classic";
    else if (!strcmp(name, "colourful")) name = "Colourful";
    else if (!strcmp(name, "light")) name = "Light";
    else if (!strcmp(name, "dark")) name = "Dark";
    fb_fit_text_aa(out, 32, name, g_theme.font_main_base, 85);
}

static void render_settings_items(const char *title, int count, const char **labels,
                                  const char values[][32], const uint16_t *val_colors,
                                  const setting_icon_t *icons, const setting_control_t *controls) {
    setting_heading(title);
    int card_h, spacing;
    settings_list_rows(count, &card_h, &spacing);
    bool rtl = remote_lang_is_rtl();
    bool glass = g_theme.glass_controls;

    for (int i = 0; i < count; i++) {
        int y = SETTINGS_LIST_Y + i * (card_h + spacing);
        int cy = y + card_h / 2;
        setting_row(y, card_h, i == g_selected_sub_item, i + 1 == count);
        bool icon = icons && setting_icon(rtl ? FB_WIDTH - 34 : 14, y + (card_h - 20)/2, 20, icons[i]);
        int inset = icon ? (glass ? 42 : 38) : 14;
        int end = 14;
        setting_control_t control = glass && controls ? controls[i] : VALUE;
        if (control == SUBPAGE) {
            fb_chevron(rtl ? 15 : FB_WIDTH - 16, cy, rtl, RGB_TEXT_MUTED);
            end += 14;
        }
        int room = FB_WIDTH - inset - end;
        const char *value = values[i];
        const font_aa_t *vf = &g_font_main;
        const font_aa_t *lf = &g_font_main;
        int vw;
        char fit[96];
        if (control == SWITCH_ON || control == SWITCH_OFF) {
            vw = 32;
            draw_switch(rtl ? end : FB_WIDTH - end - vw, cy, control == SWITCH_ON, rtl);
        } else if (control == BRIGHTNESS) {
            vw = 43;
            draw_brightness(rtl ? end : FB_WIDTH - end - vw, cy, rtl);
        } else {
            if (fb_text_width_aa(labels[i], lf) + 7 + fb_text_width_aa(value, vf) > room)
                vf = g_theme.font_main_base;
            fb_fit_text_aa(fit, sizeof(fit), value, vf, room - 44);
            vw = fb_text_width_aa(fit, vf);
            uint16_t tone = val_colors ? val_colors[i] : RGB_TEAL;
            if (tone == RGB_GREEN) tone = RGB_TEAL;
            if (tone == RGB_RED && !strcmp(value, tr(STR_DETAIL_OFF))) tone = RGB_TEXT_MUTED;
            fb_draw_text_aa(rtl ? end : FB_WIDTH - end - vw, y + (card_h - vf->height)/2, fit, tone, vf);
        }
        int width = room - vw - 7;
        if (fb_text_width_aa(labels[i], lf) > width) lf = g_theme.font_main_base;
        fb_fit_text_aa(fit, sizeof(fit), labels[i], lf, width);
        fb_draw_text_aa(rtl ? FB_WIDTH - inset - fb_text_width_aa(fit, lf) : inset,
                        y + (card_h - lf->height)/2, fit, RGB_WHITE, lf);
    }
}

static void setting_action(int y, int h, int i) {
    if (g_theme.glass_controls) {
        ui_key(8, y, FB_WIDTH - 16, h, i == g_selected_sub_item && ui_local_focus(),
               ui_pressed(0, y, FB_WIDTH, h));
    } else setting_row(y, h, i == g_selected_sub_item, i == 1);
}

/* Keep a warning to four short lines. Use the largest face that fits the
 * entire message, so changing the text size cannot hide a consequence. */
static void settings_message(const char *title, const char *a, const char *b,
                             const char *c, const char *d, uint16_t tone) {
    setting_heading(title);
    const char *lines[] = {a, b, c, d};
    const font_aa_t *font = &g_font_main;
    for (int i = 0; i < 4; i++)
        if (fb_text_width_aa(lines[i], font) > FB_WIDTH - 28 || font->height > 23)
            font = g_theme.font_main_base;
    for (int i = 0; i < 4; i++) {
        int y = SETTINGS_LIST_Y + 11 + i * (font->height + 3) + (i >= 2 ? 9 : 0);
        ui_label(14, y, FB_WIDTH - 28, font->height, lines[i], font, i < 2 ? RGB_WHITE : tone, false);
    }
}

static void settings_decision(const char *accept, uint16_t color) {
    for (int i = 0; i < 2; i++) {
        int y = SETTINGS_CONFIRM_Y + i * (SETTINGS_CONFIRM_H + SETTINGS_CONFIRM_GAP);
        setting_action(y, SETTINGS_CONFIRM_H, i);
        ui_label(14, y, FB_WIDTH - 28, SETTINGS_CONFIRM_H, i ? accept : tr(STR_CANCEL),
                 &g_font_title, i ? color : RGB_WHITE, true);
    }
}

static void render_settings_factory_reset(void) {
    if (g_factory_reset_stage == 0) {
        settings_message(tr(STR_DETAIL_REVERT_TO_STOCK_FIRMWARE),
                         tr(STR_DETAIL_REMOVES_CUSTOM_SOFTWARE), tr(STR_DETAIL_AND_RESTORES_OFFICIAL_LOGITECH_UI),
                         tr(STR_DETAIL_DELETES_SETTINGS_HUB_NAMES), tr(STR_DETAIL_LOGS_AND_SSH_KEYS), RGB_YELLOW);
        settings_decision(tr(STR_PROCEED_TO_RESET), RGB_YELLOW);
    } else {
        settings_message(tr(STR_DETAIL_ARE_YOU_ABSOLUTELY_SURE),
                         tr(STR_DETAIL_REMOTE_WILL_RESTORE_STOCK_STARTUP), tr(STR_DETAIL_SYNC_FLASH_AND_REBOOT_TO_LOGITECH),
                         tr(STR_DETAIL_THE_RF_PAIRING_IS_KEPT), tr(STR_DETAIL_DEVICE_REBOOTS_IMMEDIATELY), RGB_YELLOW);
        settings_decision(tr(STR_YES_RESET_REMOTE), RGB_RED);
    }
}

static void render_settings_reboot(void) {
    settings_message(tr(STR_REBOOT_REMOTE), tr(STR_DETAIL_RESTART_REMOTE_CLEANLY),
                     tr(STR_DETAIL_SAVED_CONFIGS_AND_PAIRED_HUB), tr(STR_DETAIL_CONNECTION_WILL_BE_RESTORED),
                     tr(STR_DETAIL_DEVICE_REBOOTS_IN_A_FEW_SECONDS), RGB_TEXT_MUTED);
    settings_decision(tr(STR_REBOOT_REMOTE_NOW), RGB_TEAL);
}

static void render_settings_suspend(void) {
    uint64_t now = get_monotonic_ms();
    uint64_t elapsed = g_suspend_countdown_start_ms && now >= g_suspend_countdown_start_ms ?
                       (now - g_suspend_countdown_start_ms) / 1000 : 0;
    char countdown[96];
    snprintf(countdown, sizeof(countdown), tr(STR_DETAIL_SUSPENDING_IN_D_SECONDS),
             elapsed < 10 ? (int)(10 - elapsed) : 0);
    read_remote_battery();
    bool usb = !strcmp(g_battery_info.powersource, "usb");
    settings_message(tr(STR_DETAIL_SUSPEND_TO_RAM), tr(STR_DETAIL_SUSPENDS_LINUX_KERNEL_TO_RAM),
                     tr(STR_DETAIL_WAKES_ON_MOTION_OR_BUTTON),
                     usb ? tr(STR_DETAIL_NOTICE_UNPLUG_USB_TO_SUSPEND) : countdown,
                     usb ? tr(STR_DETAIL_USB_CHARGING_REJECTS_RAM_SLEEP) : tr(STR_DETAIL_PUT_REMOTE_DOWN_ON_TABLE),
                     usb ? RGB_YELLOW : RGB_TEAL);
    settings_decision(tr(STR_SUSPEND_TO_RAM_NOW), RGB_TEAL);
}

static void render_settings_update(void) {
    setting_heading(tr(STR_CAT_UPDATE));
    char sw[96], image[96], battery[96];
    bool ota = g_update_ota_available && harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0;
    snprintf(sw, sizeof(sw), tr(STR_DETAIL_REMOTE_SW_V_S), HARMONY_REMOTE_VERSION);
    if (ota) snprintf(image, sizeof(image), tr(STR_DETAIL_HUB_IMAGE_S_READY), g_hub_ota_version);
    else snprintf(image, sizeof(image), "%s", tr(STR_DETAIL_HUB_IMAGE_UP_TO_DATE));

    read_remote_battery();
    bool ready = g_battery_info.charging || g_battery_info.percent >= 40;
    snprintf(battery, sizeof(battery), tr(STR_DETAIL_BATTERY_D_S), g_battery_info.percent,
             g_battery_info.charging ? tr(STR_DETAIL_CHARGING) : tr(ready ? STR_DETAIL_READY : STR_DETAIL_REQ_40));
    const char *info[] = {sw, image, battery};
    uint16_t tones[] = {RGB_WHITE, ota ? RGB_YELLOW : RGB_TEAL, ready ? RGB_TEXT_MUTED : RGB_RED};
    for (int i = 0; i < 3; i++)
        ui_label(14, SETTINGS_UPDATE_INFO_Y + 28 * i, FB_WIDTH - 28, 28, info[i], &g_font_main, tones[i], false);
    for (int i = 0; i < 2; i++) {
        int y = SETTINGS_UPDATE_Y + i * (SETTINGS_UPDATE_H + SETTINGS_UPDATE_GAP);
        setting_action(y, SETTINGS_UPDATE_H, i);
        ui_label(14, y, FB_WIDTH - 28, SETTINGS_UPDATE_H, tr(i ? STR_CHECK_UPDATES : STR_PULL_FIRMWARE_OTA),
                 &g_font_title, !i && ota ? RGB_TEAL : RGB_WHITE, true);
    }
}

void render_settings_screen(void) {
    if (g_has_wallpaper && g_settings_subview != SETTINGS_VIEW_CATEGORIES) ui_clear_panel();
    switch (g_settings_subview) {
        case SETTINGS_VIEW_CATEGORIES:
            render_settings_categories();
            break;
        case SETTINGS_VIEW_ACTIVITIES: {
            const char *labels[5] = { tr(STR_CONFIRM_SWITCH), tr(STR_LANGUAGE), tr(STR_SYNC_CONFIG_HUB), tr(STR_ACTIVITY_ORDER), tr(STR_NUMPAD_ENABLE) };
            char values[5][32];
            snprintf(values[0], sizeof(values[0]), "%s", g_confirm_activity ? tr(STR_CONFIRM_PROMPT) : tr(STR_CONFIRM_INSTANT));
            snprintf(values[1], sizeof(values[1]), "%s", remote_lang_name(g_language));
            snprintf(values[2], sizeof(values[2]), "v%d %s", g_config_version, g_update_config_available ? "NEW" : "OK");
            snprintf(values[3], sizeof(values[3]), "%s", g_activity_order == ACTIVITY_ORDER_MOST_USED ? tr(STR_DETAIL_MOST_USED) : tr(STR_DETAIL_YOURS));
            snprintf(values[4], sizeof(values[4]), "%s", g_numpad_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            uint16_t cols[5] = {
                g_confirm_activity ? RGB_GREEN : RGB_TEXT_MUTED,
                RGB_TEAL,
                g_update_config_available ? RGB_YELLOW : RGB_TEAL,
                RGB_TEAL,
                g_numpad_enabled ? RGB_GREEN : RGB_RED
            };
            static const setting_icon_t icons[5] = {
                { NULL, "settings/checkmark" },
                { "settings/language", "footer/settings" },
                { "settings/sync", "footer/devices" },
                { "settings/order", "footer/menu" },
                { "settings/keypad", "footer/menu" },
            };
            const setting_control_t controls[5] = {
                [4] = toggle(g_numpad_enabled)
            };
            render_settings_items(tr(STR_CAT_CONFIG), 5, labels, values, cols, icons, controls);
            break;
        }
        case SETTINGS_VIEW_THEME_SCHEDULE: {
            const char *labels[] = { tr(STR_THEME_MANUAL), tr(STR_THEME_AUTO),
                tr(STR_THEME_DAY), tr(STR_THEME_NIGHT), tr(STR_NIGHT_START), tr(STR_NIGHT_END) };
            char values[6][32] = {{0}};
            schedule_label(values[0], g_theme_manual);
            snprintf(values[1], sizeof(values[1]), "%s", tr(g_theme_auto ? STR_THEME_ON : STR_THEME_OFF));
            schedule_label(values[2], g_theme_day);
            schedule_label(values[3], g_theme_night);
            snprintf(values[4], sizeof(values[4]), "%02d:00", g_night_start_hour);
            snprintf(values[5], sizeof(values[5]), "%02d:00", g_night_end_hour);
            static const setting_icon_t icons[6] = {
                { "settings/theme", "hue/color" }, { "settings/sync", "footer/settings" },
                { NULL, "hue/brightness" }, { NULL, "clock_small" },
                { "settings/lights", "juniperHomeAutomation/lamp_on" }, { "settings/sunrise", "clock_small" }
            };
            const setting_control_t controls[6] = { [1] = toggle(g_theme_auto) };
            render_settings_items(tr(STR_DISPLAY_THEME), 6, labels, values, NULL,
                                  g_theme.glass_controls ? icons : NULL, controls);
            break;
        }
        case SETTINGS_VIEW_DISPLAY: {
            const char *labels[9] = { tr(STR_DISPLAY_BRIGHTNESS), tr(STR_DISPLAY_TIMEOUT), tr(STR_BTN_BACKLIGHT), tr(STR_NIGHT_START), tr(STR_NIGHT_END), tr(STR_DISPLAY_THEME), tr(STR_HOME_LAYOUT), tr(STR_CLEAN_WAKE), tr(STR_FONT_SIZE) };
            const char *const layouts[HOME_LAYOUT_COUNT] = { tr(STR_DETAIL_THEME), tr(STR_DETAIL_LIST), tr(STR_DETAIL_GRID), tr(STR_DETAIL_CAROUSEL) };
            const char *font_val = (g_font_size == RF_FONT_LARGE) ? tr(STR_FONT_LARGE)
                                 : (g_font_size == RF_FONT_XLARGE ? tr(STR_FONT_XLARGE) : tr(STR_FONT_NORMAL));
            char values[9][32];
            snprintf(values[0], sizeof(values[0]), tr(STR_DETAIL_FORMAT_LVL_D), g_brightness_val);
            snprintf(values[1], sizeof(values[1]), tr(STR_DETAIL_FORMAT_DS), g_timeout_seconds);
            snprintf(values[2], sizeof(values[2]), "%s", g_btn_backlight_mode == 0 ? tr(STR_DETAIL_OFF) : (g_btn_backlight_mode == 1 ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_NIGHT)));
            snprintf(values[3], sizeof(values[3]), "%02d:00", g_night_start_hour);
            snprintf(values[4], sizeof(values[4]), "%02d:00", g_night_end_hour);
            snprintf(values[5], sizeof(values[5]), "%s", g_theme.label);
            snprintf(values[6], sizeof(values[6]), "%s", g_physical_nav_enabled ? tr(STR_DETAIL_LIST) : layouts[g_home_layout]);
            snprintf(values[7], sizeof(values[7]), "%s", g_clean_wake ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            snprintf(values[8], sizeof(values[8]), "%s", font_val);
            uint16_t cols[9] = {
                RGB_TEAL,
                RGB_TEAL,
                g_btn_backlight_mode == 0 ? RGB_RED : (g_btn_backlight_mode == 1 ? RGB_GREEN : RGB_YELLOW),
                RGB_TEAL,
                RGB_TEAL,
                RGB_TEAL,
                RGB_TEAL,
                g_clean_wake ? RGB_GREEN : RGB_TEAL,
                RGB_TEAL
            };
            static const setting_icon_t icons[9] = {
                { NULL, "hue/brightness" },
                { NULL, "commands/145" },
                { "settings/lights", "juniperHomeAutomation/lamp_on" },
                { NULL, "clock_small" },
                { "settings/sunrise", "clock_small" },
                { "settings/theme", "hue/color" },
                { NULL, "footer/menu" },
                { "settings/cleanwake", "battery/level100" },
                { "settings/type", "footer/settings" },
            };
            const setting_control_t controls[9] = {
                [0] = BRIGHTNESS, [5] = SUBPAGE, [7] = toggle(g_clean_wake)
            };
            render_settings_items(tr(STR_CAT_DISPLAY), 9, labels, values, cols, icons, controls);
            break;
        }
        case SETTINGS_VIEW_TOUCH: {
            const char *labels[6] = { tr(STR_TOUCHSCREEN), tr(STR_CAP_BUTTONS), tr(STR_TOUCH_SENSITIVITY), tr(STR_PHYSICAL_NAV),
                                      tr(STR_HAPTIC_FEEDBACK), tr(STR_HOME_KEY) };
            char values[6][32];
            snprintf(values[0], sizeof(values[0]), "%s", g_touch_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            snprintf(values[1], sizeof(values[1]), "%s", g_cap_buttons_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            const char *sens_names[] = { "", tr(STR_DETAIL_LOW), tr(STR_DETAIL_NORMAL), tr(STR_DETAIL_HIGH) };
            int s_idx = (g_touch_sensitivity >= 1 && g_touch_sensitivity <= 3) ? g_touch_sensitivity : 2;
            snprintf(values[2], sizeof(values[2]), "%s", sens_names[s_idx]);
            snprintf(values[3], sizeof(values[3]), "%s", g_physical_nav_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            if (g_haptic_ms > 0) snprintf(values[4], sizeof(values[4]), "%d ms", g_haptic_ms);
            else snprintf(values[4], sizeof(values[4]), "%s", tr(STR_DETAIL_FORMAT_OFF));
            snprintf(values[5], sizeof(values[5]), "%s", tr(g_home_key_activities ? STR_ACTIVITIES : STR_DEVICES));
            uint16_t cols[6] = {
                g_touch_enabled ? RGB_GREEN : RGB_RED,
                g_cap_buttons_enabled ? RGB_GREEN : RGB_RED,
                RGB_TEAL,
                g_physical_nav_enabled ? RGB_GREEN : RGB_RED,
                g_haptic_ms > 0 ? RGB_GREEN : RGB_RED, RGB_TEAL
            };
            static const setting_icon_t icons[6] = {
                { NULL, "gesture/hint" },
                { "settings/softkeys", "footer/devices" },
                { NULL, "gesture/gesturehand" },
                { "settings/dpad", "edit/arrow" },
                { "settings/vibration", "footer/gesture_cue" },
                { "controls/home", "footer/wiihome" },
            };
            const setting_control_t controls[6] = {
                [0] = toggle(g_touch_enabled), [1] = toggle(g_cap_buttons_enabled), [3] = toggle(g_physical_nav_enabled)
            };
            render_settings_items(tr(STR_CAT_TOUCH), 6, labels, values, cols, icons, controls);
            break;
        }
        case SETTINGS_VIEW_POWER: {
            const char *labels[6] = { tr(STR_TILT_WAKE), tr(STR_DEEP_STANDBY), tr(STR_BATTERY_LEVEL), tr(STR_DEBUG_LOGGING), tr(STR_SUSPEND_RAM), tr(STR_BATTERY_DISPLAY) };
            char values[6][32];
            snprintf(values[0], sizeof(values[0]), "%s", g_gyro_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            if (g_deep_standby_min == 0) {
                snprintf(values[1], sizeof(values[1]), "%s", tr(STR_DETAIL_FORMAT_NEVER));
            } else if (g_deep_standby_min < 0) {
                snprintf(values[1], sizeof(values[1]), "%s", tr(STR_DETAIL_FORMAT_AT_ONCE));
            } else {
                snprintf(values[1], sizeof(values[1]), tr(STR_DETAIL_FORMAT_DM), g_deep_standby_min);
            }
            read_remote_battery();
            snprintf(values[2], sizeof(values[2]), "%d%%  %d mV", g_battery_info.percent, g_battery_info.voltage_mv);
            snprintf(values[3], sizeof(values[3]), "%s", g_power_debug ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            snprintf(values[4], sizeof(values[4]), "%s", tr(STR_DETAIL_FORMAT_SLEEP));
            const remote_str_id_t modes[] = { STR_BATTERY_ICON, STR_BATTERY_PERCENT };
            snprintf(values[5], sizeof(values[5]), "%s", tr(modes[g_battery_display]));
            uint16_t cols[6] = {
                g_gyro_enabled ? RGB_GREEN : RGB_RED,
                (g_deep_standby_min == 0) ? RGB_YELLOW : RGB_TEAL,
                (g_battery_info.percent < 20) ? RGB_RED : RGB_GREEN,
                g_power_debug ? RGB_GREEN : RGB_TEXT_MUTED,
                RGB_TEAL,
                RGB_TEAL
            };
            static const setting_icon_t icons[6] = {
                { "settings/motion", "footer/flip" },
                { NULL, "footer/footermenu_sleeptimer" },
                { NULL, "battery/level100" },
                { "settings/log", "header/charging" },
                { NULL, "footer/footermenu_sleeptimer" },
                { NULL, "battery/level100" },
            };
            const setting_control_t controls[6] = {
                [0] = toggle(g_gyro_enabled), [3] = toggle(g_power_debug), [SETTINGS_POWER_SUSPEND_ITEM] = SUBPAGE
            };
            render_settings_items(tr(STR_CAT_POWER), 6, labels, values, cols, icons, controls);
            break;
        }
        case SETTINGS_VIEW_SYSTEM: {
            const char *labels[3] = { tr(STR_RF_PAIRING_LINK), tr(STR_REBOOT_REMOTE), tr(STR_FACTORY_RESET) };
            char values[3][32];
            uint16_t cols[3];

            snprintf(values[0], sizeof(values[0]), "%s", g_rf_link_connected ? tr(STR_DETAIL_LINKED) : tr(STR_DETAIL_OPEN));
            cols[0] = g_rf_link_connected ? RGB_GREEN : RGB_YELLOW;
            snprintf(values[1], sizeof(values[1]), "%s", tr(STR_DETAIL_FORMAT_REBOOT));
            cols[1] = RGB_YELLOW;
            snprintf(values[2], sizeof(values[2]), "%s", tr(STR_DETAIL_FORMAT_REVERT));
            cols[2] = RGB_RED;
            static const setting_icon_t icons[3] = {
                { NULL, "pairing/connectHub" },
                { NULL, "home/power_icon" },
                { "settings/restore", "footer/close" },
            };
            const setting_control_t controls[3] = {
                SUBPAGE, SUBPAGE, SUBPAGE
            };
            render_settings_items(tr(STR_CAT_SYSTEM), 3, labels, values, cols, icons, controls);
            break;
        }
        case SETTINGS_VIEW_UPDATE:
            render_settings_update();
            break;
        case SETTINGS_VIEW_REBOOT:
            render_settings_reboot();
            break;
        case SETTINGS_VIEW_SUSPEND:
            render_settings_suspend();
            break;
        case SETTINGS_VIEW_FACTORY_RESET:
            render_settings_factory_reset();
            break;
        default:
            render_settings_categories();
            break;
    }
}
