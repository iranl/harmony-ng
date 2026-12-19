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

/* Only the label viewport moves. Values, badges and icons are drawn outside it. */
static void settings_label(int x, int y, int width, const char *text,
                           uint16_t color, const font_aa_t *font, bool rtl) {
    if (width <= 0) return;
    if (remote_marquee_draw(x, y, width, text, color, font, rtl)) return;
    char fit[256];
    fb_fit_text_aa(fit, sizeof(fit), text, font, width);
    fb_draw_text_aa(rtl ? x + width - fb_text_width_aa(fit, font) : x,
                    y, fit, color, font);
}

int get_settings_sub_count(void) {
    switch (g_settings_subview) {
        case SETTINGS_VIEW_CATEGORIES: return 6;
        case SETTINGS_VIEW_ACTIVITIES: return 5;
        case SETTINGS_VIEW_DISPLAY:    return 10;
        case SETTINGS_VIEW_TEXT_APPEARANCE: return 5;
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
#define SETTINGS_CONFIRM_Y    (38 + 130 + 10) /* below the 130 px text card at 38 */
#define SETTINGS_CONFIRM_GAP  8
#define SETTINGS_UPDATE_INFO_Y (SETTINGS_LIST_Y - 4)
#define SETTINGS_UPDATE_INFO_H 76
#define SETTINGS_UPDATE_Y     (SETTINGS_UPDATE_INFO_Y + SETTINGS_UPDATE_INFO_H + 6)
#define SETTINGS_UPDATE_GAP   5

static int settings_cat_h(void) {
    return g_font_main.height > 15 ? 38 : 35;
}

static int settings_cat_gap(void) {
    return g_font_main.height > 15 ? 3 : 4;
}

static int settings_confirm_h(void) {
    int h = g_font_main.height + 22;
    return h < 38 ? 38 : h;
}

static int settings_update_h(void) {
    int h = g_font_main.height + 18;
    return h < 34 ? 34 : h;
}

#define SETTINGS_CAT_H        settings_cat_h()
#define SETTINGS_CAT_GAP      settings_cat_gap()
#define SETTINGS_CONFIRM_H    settings_confirm_h()
#define SETTINGS_UPDATE_H     settings_update_h()

static void settings_list_rows(int count, int *card_h, int *spacing) {
    if (g_settings_subview == SETTINGS_VIEW_TEXT_APPEARANCE) {
        /* Leave a permanent preview below five reachable rows at every size. */
        *card_h = 33;
        *spacing = 3;
        return;
    }
    int gap = (count >= 6) ? ((count >= 7) ? (count >= 9 ? 2 : 3) : 4) : 5;
    int max_h = (count > 0) ? ((318 - SETTINGS_LIST_Y - (count - 1) * gap) / count) : 36;
    int target_h = g_font_main.height + 14;
    int base_h = (count >= 9) ? 25 : ((count >= 8) ? 28 : ((count >= 7) ? 30 : ((count >= 6) ? 34 : 36)));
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

static void render_settings_categories(void) {
    int start_y = SETTINGS_CAT_Y;
    int card_h = SETTINGS_CAT_H;
    int spacing = SETTINGS_CAT_GAP;
    int total = 6;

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
    const char *cat_icons[6] = {
        "/opt/luadraws/appscommon/asset/footer/devices.png",
        "/opt/luadraws/appscommon/asset/hue/brightness.png",
        "/opt/luadraws/appscommon/asset/gesture/gesturehand.png",
        "/opt/luadraws/appscommon/asset/footer/flip.png",
        "/opt/luadraws/appscommon/asset/pairing/connectHub.png",
        "/opt/luadraws/appscommon/asset/footer/footermenu_sleeptimer.png"
    };

    for (int i = 0; i < total; i++) {
        int y = start_y + i * (card_h + spacing);
        bool is_sel = (i == g_selected_category);
        uint16_t bg = is_sel ? RGB_CARD_SEL : RGB_CARD;
        uint16_t border = is_sel ? RGB_TEAL : g_theme.pal.outline;

        fb_fill_rect(8, y, FB_WIDTH - 16, card_h, bg);
        fb_draw_rect(8, y, FB_WIDTH - 16, card_h, border);

        bool rtl = remote_lang_is_rtl();
        bool has_icon = blit_png_file(rtl ? FB_WIDTH-34 : 14, y + 7, 20, 20, cat_icons[i]);
        int text_x = has_icon ? 40 : 14;

        /* The badge first: the title and the description are fitted to the space left of it */
        bool ota_avail = g_update_ota_available && harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0;
        int badge_x;
        if (i == 5 && ota_avail) {
            badge_x = rtl ? 14 : FB_WIDTH - 14 - fb_text_width_aa(tr(STR_DETAIL_FORMAT_UPDATE), &g_font_main);
            fb_draw_text_aa(badge_x, y + 10, tr(STR_DETAIL_FORMAT_UPDATE), RGB_YELLOW, &g_font_main);
        } else if (i == 0 && g_update_config_available) {
            badge_x = rtl ? 14 : FB_WIDTH - 14 - fb_text_width_aa(tr(STR_DETAIL_FORMAT_SYNC), &g_font_main);
            fb_draw_text_aa(badge_x, y + 10, tr(STR_DETAIL_FORMAT_SYNC), RGB_TEAL, &g_font_main);
        } else {
            badge_x = rtl ? 14 : FB_WIDTH - 20;
            fb_draw_text_aa(badge_x, y + 9, rtl ? "<" : ">", is_sel ? RGB_TEAL : RGB_TEXT_MUTED, &g_font_title);
        }
        const font_aa_t *cat_font = (g_font_title.height + theme_text_base()->height + 4 <= card_h) ? &g_font_title : &g_font_main;
        const font_aa_t *desc_font = (cat_font->height + g_font_main.height + 4 <= card_h) ? &g_font_main : theme_text_base();
        int desc_y = y + card_h - desc_font->height - 2;
        int title_y = y + 2;
        if (title_y + cat_font->height > desc_y) title_y = y + 1;
        int right = has_icon ? FB_WIDTH-40 : FB_WIDTH-14;
        const char *badge = i==5 && ota_avail ? tr(STR_DETAIL_FORMAT_UPDATE) : i==0 && g_update_config_available ? tr(STR_DETAIL_FORMAT_SYNC) : "<";
        int available = rtl ? right-(14+fb_text_width_aa(badge,&g_font_main)+6) : badge_x-4-text_x;
        int left = rtl ? right - available : text_x;
        settings_label(left, title_y, available, cat_names[i],
                       is_sel ? RGB_WHITE : RGB_CYAN, cat_font, rtl);
        settings_label(left, desc_y, available, cat_descs[i], RGB_TEXT_MUTED, desc_font, rtl);

    }
}

static void render_settings_items(const char *title, int count, const char **labels, const char values[][32], const uint16_t *val_colors, const char **icons, int sel_idx) {
    const font_aa_t *heading = g_settings_subview == SETTINGS_VIEW_TEXT_APPEARANCE && g_font_title.height > 22
        ? theme_text_base() : &g_font_title;
    settings_label(14, SETTINGS_HEADING_Y, FB_WIDTH - 28, title, RGB_CYAN, heading, remote_lang_is_rtl());

    int start_y = SETTINGS_LIST_Y;
    int card_h, spacing;
    settings_list_rows(count, &card_h, &spacing);

    for (int i = 0; i < count; i++) {
        int y = start_y + i * (card_h + spacing);
        bool is_sel = (i == sel_idx);
        uint16_t bg = is_sel ? RGB_CARD_SEL : RGB_CARD;
        uint16_t border = is_sel ? RGB_TEAL : g_theme.pal.outline;

        fb_fill_rect(8, y, FB_WIDTH - 16, card_h, bg);
        fb_draw_rect(8, y, FB_WIDTH - 16, card_h, border);

        bool has_icon = false;
        if (icons && icons[i]) {
            int isz = card_h <= 26 ? 18 : 20;
            has_icon = blit_png_file(remote_lang_is_rtl() ? FB_WIDTH-14-isz : 14, y + (card_h - isz) / 2, isz, isz, icons[i]);
        }
        int text_x = has_icon ? 38 : 14;
        int text_y = y + (card_h - g_font_main.height) / 2;
        uint16_t text_col = is_sel ? RGB_WHITE : RGB_TEXT_MUTED;

        if (remote_lang_is_rtl()) {
            int label_right = has_icon ? FB_WIDTH-38 : FB_WIDTH-14;
            int label_left = 14;
            if (values && values[i][0]) {
                int vw=fb_text_width_aa(values[i], &g_font_main);
                fb_draw_text_aa(14, text_y, values[i], val_colors ? val_colors[i] : RGB_TEAL, &g_font_main);
                label_left += vw + 6;
            }
            settings_label(label_left, text_y, label_right - label_left, labels[i],
                           text_col, &g_font_main, true);
        } else {
        /* The value first, right-aligned: the label is fitted to the space left of it */
        int label_end = FB_WIDTH - 18;
        if (values && values[i][0]) {
            int vw = fb_text_width_aa(values[i], &g_font_main);
            uint16_t col = val_colors ? val_colors[i] : RGB_TEAL;
            fb_draw_text_aa(FB_WIDTH - 18 - vw, text_y, values[i], col, &g_font_main);
            label_end = FB_WIDTH - 18 - vw - 6;
        }
        settings_label(text_x, text_y, label_end - text_x, labels[i],
                       text_col, &g_font_main, false);
        }
    }
}

static void render_settings_factory_reset(void) {
    int card_y = 38;
    int card_h = 130;

    if (g_factory_reset_stage == 0) {
        fb_draw_text_aa(8, card_y + 10, tr(STR_DETAIL_REVERT_TO_STOCK_FIRMWARE), RGB_YELLOW, &g_font_title);
        fb_draw_text_aa(8, card_y + 36, tr(STR_DETAIL_REMOVES_CUSTOM_SOFTWARE), RGB_WHITE, &g_font_main);
        fb_draw_text_aa(8, card_y + 56, tr(STR_DETAIL_AND_RESTORES_OFFICIAL_LOGITECH_UI), RGB_WHITE, &g_font_main);
        fb_draw_text_aa(8, card_y + 82, tr(STR_DETAIL_DELETES_SETTINGS_HUB_NAMES), RGB_TEAL, &g_font_main);
        fb_draw_text_aa(8, card_y + 100, tr(STR_DETAIL_LOGS_AND_SSH_KEYS), RGB_GREEN, &g_font_main);
    } else {
        fb_draw_text_aa(8, card_y + 10, tr(STR_DETAIL_ARE_YOU_ABSOLUTELY_SURE), RGB_RED, &g_font_title);
        fb_draw_text_aa(8, card_y + 36, tr(STR_DETAIL_REMOTE_WILL_RESTORE_STOCK_STARTUP), RGB_WHITE, &g_font_main);
        fb_draw_text_aa(8, card_y + 56, tr(STR_DETAIL_SYNC_FLASH_AND_REBOOT_TO_LOGITECH), RGB_WHITE, &g_font_main);
        fb_draw_text_aa(8, card_y + 82, tr(STR_DETAIL_THE_RF_PAIRING_IS_KEPT), RGB_TEAL, &g_font_main);
        fb_draw_text_aa(8, card_y + 100, tr(STR_DETAIL_DEVICE_REBOOTS_IMMEDIATELY), RGB_YELLOW, &g_font_main);
    }

    (void)card_h;
    int btn_y = SETTINGS_CONFIRM_Y;
    int btn_h = SETTINGS_CONFIRM_H;
    int spacing = SETTINGS_CONFIRM_GAP;

    const char *btn_labels[2][2] = {
        { tr(STR_CANCEL_KEEP_SYSTEM), tr(STR_PROCEED_TO_RESET) },
        { tr(STR_NO_GO_BACK), tr(STR_YES_RESET_REMOTE) }
    };

    for (int i = 0; i < 2; i++) {
        int y = btn_y + i * (btn_h + spacing);
        bool is_sel = (i == g_selected_sub_item);
        uint16_t bg = is_sel ? RGB_CARD_SEL : RGB_CARD;
        uint16_t border = is_sel ? RGB_TEAL : g_theme.pal.outline;
        uint16_t text_col = RGB_WHITE;

        if (i == 1) {
            border = is_sel ? RGB_RED : g_theme.pal.danger_dim;
            text_col = is_sel ? RGB_RED : RGB_YELLOW;
        }

        fb_fill_rect(8, y, FB_WIDTH - 16, btn_h, bg);
        fb_draw_rect(8, y, FB_WIDTH - 16, btn_h, border);
        int tw = fb_text_width_aa(btn_labels[g_factory_reset_stage][i], &g_font_title);
        fb_draw_text_aa((FB_WIDTH - tw) / 2, y + 10, btn_labels[g_factory_reset_stage][i], text_col, &g_font_title);
    }
}

static void render_settings_reboot(void) {
    int card_y = 38;
    int card_h = 130;

    fb_draw_text_aa(8, card_y + 10, tr(STR_REBOOT_REMOTE), RGB_YELLOW, &g_font_title);
    fb_draw_text_aa(8, card_y + 36, tr(STR_DETAIL_RESTART_REMOTE_CLEANLY), RGB_WHITE, &g_font_main);
    fb_draw_text_aa(8, card_y + 56, tr(STR_DETAIL_SAVED_CONFIGS_AND_PAIRED_HUB), RGB_WHITE, &g_font_main);
    fb_draw_text_aa(8, card_y + 76, tr(STR_DETAIL_CONNECTION_WILL_BE_RESTORED), RGB_WHITE, &g_font_main);
    fb_draw_text_aa(8, card_y + 100, tr(STR_DETAIL_DEVICE_REBOOTS_IN_A_FEW_SECONDS), RGB_TEAL, &g_font_main);

    (void)card_h;
    int btn_y = SETTINGS_CONFIRM_Y;
    int btn_h = SETTINGS_CONFIRM_H;
    int spacing = SETTINGS_CONFIRM_GAP;

    const char *btn_labels[2] = {
        tr(STR_CANCEL_DO_NOT_REBOOT),
        tr(STR_REBOOT_REMOTE_NOW)
    };

    for (int i = 0; i < 2; i++) {
        int y = btn_y + i * (btn_h + spacing);
        bool is_sel = (i == g_selected_sub_item);
        uint16_t bg = is_sel ? RGB_CARD_SEL : RGB_CARD;
        uint16_t border = is_sel ? (i == 1 ? RGB_RED : RGB_TEAL) : (i == 1 ? g_theme.pal.danger_dim : g_theme.pal.outline);
        uint16_t text_col = (i == 1) ? (is_sel ? RGB_RED : RGB_YELLOW) : RGB_WHITE;

        fb_fill_rect(8, y, FB_WIDTH - 16, btn_h, bg);
        fb_draw_rect(8, y, FB_WIDTH - 16, btn_h, border);
        int tw = fb_text_width_aa(btn_labels[i], &g_font_title);
        fb_draw_text_aa((FB_WIDTH - tw) / 2, y + 10, btn_labels[i], text_col, &g_font_title);
    }
}

static void render_settings_suspend(void) {
    int card_y = 38;
    int card_h = 130;

    fb_draw_text_aa(8, card_y + 10, tr(STR_DETAIL_SUSPEND_TO_RAM), RGB_TEAL, &g_font_title);
    fb_draw_text_aa(8, card_y + 34, tr(STR_DETAIL_SUSPENDS_LINUX_KERNEL_TO_RAM), RGB_WHITE, &g_font_main);
    fb_draw_text_aa(8, card_y + 54, tr(STR_DETAIL_WAKES_ON_MOTION_OR_BUTTON), RGB_WHITE, &g_font_main);

    uint64_t now_ms = get_monotonic_ms();
    uint64_t elapsed_s = (g_suspend_countdown_start_ms > 0 && now_ms >= g_suspend_countdown_start_ms) ?
                         (now_ms - g_suspend_countdown_start_ms) / 1000 : 0;
    int remain_s = (elapsed_s < 10) ? (int)(10 - elapsed_s) : 0;

    read_remote_battery();
    bool on_usb = (strcmp(g_battery_info.powersource, "usb") == 0);

    if (on_usb) {
        fb_draw_text_aa(8, card_y + 78, tr(STR_DETAIL_NOTICE_UNPLUG_USB_TO_SUSPEND), RGB_YELLOW, &g_font_main);
        fb_draw_text_aa(8, card_y + 100, tr(STR_DETAIL_USB_CHARGING_REJECTS_RAM_SLEEP), RGB_TEXT_MUTED, &g_font_main);
    } else {
        char cdown[96];
        snprintf(cdown, sizeof(cdown), tr(STR_DETAIL_SUSPENDING_IN_D_SECONDS), remain_s);
        fb_draw_text_aa(8, card_y + 78, cdown, RGB_GREEN, &g_font_title);
        fb_draw_text_aa(8, card_y + 104, tr(STR_DETAIL_PUT_REMOTE_DOWN_ON_TABLE), RGB_TEAL, &g_font_main);
    }

    (void)card_h;
    int btn_y = SETTINGS_CONFIRM_Y;
    int btn_h = SETTINGS_CONFIRM_H;
    int spacing = SETTINGS_CONFIRM_GAP;

    const char *btn_labels[2] = {
        tr(STR_CANCEL_STAY_AWAKE),
        tr(STR_SUSPEND_TO_RAM_NOW)
    };

    for (int i = 0; i < 2; i++) {
        int y = btn_y + i * (btn_h + spacing);
        bool is_sel = (i == g_selected_sub_item);
        uint16_t bg = is_sel ? RGB_CARD_SEL : RGB_CARD;
        uint16_t border = is_sel ? (i == 1 ? RGB_TEAL : RGB_RED) : (i == 1 ? RGB_CARD_BORDER : g_theme.pal.outline);
        uint16_t text_col = (i == 1) ? (is_sel ? RGB_TEAL : RGB_GREEN) : (is_sel ? RGB_WHITE : RGB_TEXT_MUTED);

        fb_fill_rect(8, y, FB_WIDTH - 16, btn_h, bg);
        fb_draw_rect(8, y, FB_WIDTH - 16, btn_h, border);
        int tw = fb_text_width_aa(btn_labels[i], &g_font_title);
        fb_draw_text_aa((FB_WIDTH - tw) / 2, y + 10, btn_labels[i], text_col, &g_font_title);
    }
}

static void render_settings_update(void) {
    fb_draw_text_aa(14, SETTINGS_HEADING_Y, tr(STR_CAT_UPDATE), RGB_CYAN, &g_font_title);

    int start_y = SETTINGS_UPDATE_INFO_Y;
    int card_h = SETTINGS_UPDATE_INFO_H;

    fb_fill_rect(8, start_y, FB_WIDTH - 16, card_h, RGB_CARD);
    fb_draw_rect(8, start_y, FB_WIDTH - 16, card_h, RGB_CARD_BORDER);

    char sw_str[96];
    snprintf(sw_str, sizeof(sw_str), tr(STR_DETAIL_REMOTE_SW_V_S), HARMONY_REMOTE_VERSION);
    fb_draw_text_aa(16, start_y + 10, sw_str, RGB_WHITE, &g_font_title);

    char hub_ota_str[96];
    bool ota_avail = g_update_ota_available && harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0;
    if (ota_avail) {
        snprintf(hub_ota_str, sizeof(hub_ota_str), tr(STR_DETAIL_HUB_IMAGE_S_READY),
                 g_hub_ota_version[0] ? g_hub_ota_version : "Update");
        fb_draw_text_aa(16, start_y + 34, hub_ota_str, RGB_YELLOW, &g_font_main);
    } else {
        snprintf(hub_ota_str, sizeof(hub_ota_str), tr(STR_DETAIL_HUB_IMAGE_UP_TO_DATE));
        fb_draw_text_aa(16, start_y + 34, hub_ota_str, RGB_GREEN, &g_font_main);
    }

    read_remote_battery();
    char batt_str[96];
    snprintf(batt_str, sizeof(batt_str), tr(STR_DETAIL_BATTERY_D_S),
             g_battery_info.percent,
             g_battery_info.charging ? tr(STR_DETAIL_CHARGING) : (g_battery_info.percent >= 40 ? tr(STR_DETAIL_READY) : tr(STR_DETAIL_REQ_40)));
    fb_draw_text_aa(16, start_y + 54, batt_str,
                    (g_battery_info.charging || g_battery_info.percent >= 40) ? RGB_TEXT_MUTED : RGB_RED,
                    &g_font_main);

    const char *labels[2] = {
        tr(STR_PULL_FIRMWARE_OTA),
        tr(STR_CHECK_UPDATES)
    };
    const char *icons[2] = {
        "/opt/luadraws/appscommon/asset/footer/footermenu_sleeptimer.png",
        "/opt/luadraws/appscommon/asset/footer/settings.png"
    };

    int item_y_start = SETTINGS_UPDATE_Y;
    int item_h = SETTINGS_UPDATE_H;
    int spacing = SETTINGS_UPDATE_GAP;

    for (int i = 0; i < 2; i++) {
        int y = item_y_start + i * (item_h + spacing);
        bool is_sel = (i == g_selected_sub_item);
        uint16_t bg = is_sel ? RGB_CARD_SEL : RGB_CARD;
        uint16_t border = is_sel ? RGB_TEAL : g_theme.pal.outline;

        fb_fill_rect(8, y, FB_WIDTH - 16, item_h, bg);
        fb_draw_rect(8, y, FB_WIDTH - 16, item_h, border);

        bool has_icon = blit_png_file(14, y + 7, 20, 20, icons[i]);
        int tx = has_icon ? 40 : 14;

        uint16_t fg = is_sel ? RGB_WHITE : RGB_CYAN;
        int badge_x = (i == 0 && ota_avail)
            ? FB_WIDTH - 14 - fb_text_width_aa("[READY]", &g_font_main) : FB_WIDTH - 20;
        if (i == 0 && ota_avail) {
            fb_draw_text_aa(badge_x, y + 9, "[READY]", RGB_YELLOW, &g_font_main);
        } else {
            fb_draw_text_aa(badge_x, y + 9, ">", is_sel ? RGB_TEAL : RGB_TEXT_MUTED, &g_font_main);
        }
        settings_label(tx, y + 9, badge_x - 4 - tx, labels[i], fg, &g_font_main, false);
    }
}

void render_settings_screen(void) {
    switch (g_settings_subview) {
        case SETTINGS_VIEW_CATEGORIES:
            render_settings_categories();
            break;
        case SETTINGS_VIEW_ACTIVITIES: {
            const char *labels[5] = { tr(STR_CONFIRM_SWITCH), tr(STR_LANGUAGE), tr(STR_SYNC_CONFIG_HUB), tr(STR_ACTIVITY_ORDER), tr(STR_NUMPAD_ENABLE) };
            char values[5][32];
            snprintf(values[0], sizeof(values[0]), "[ %s ]", g_confirm_activity ? tr(STR_CONFIRM_PROMPT) : tr(STR_CONFIRM_INSTANT));
            snprintf(values[1], sizeof(values[1]), "[ %s ]", remote_lang_name(g_language));
            snprintf(values[2], sizeof(values[2]), "v%d %s", g_config_version, g_update_config_available ? "[NEW]" : "[OK]");
            snprintf(values[3], sizeof(values[3]), "[ %s ]", g_activity_order == ACTIVITY_ORDER_MOST_USED ? tr(STR_DETAIL_MOST_USED) : tr(STR_DETAIL_YOURS));
            snprintf(values[4], sizeof(values[4]), "[ %s ]", g_numpad_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            uint16_t cols[5] = {
                g_confirm_activity ? RGB_GREEN : RGB_TEXT_MUTED,
                RGB_TEAL,
                g_update_config_available ? RGB_YELLOW : RGB_TEAL,
                RGB_TEAL,
                g_numpad_enabled ? RGB_GREEN : RGB_RED
            };
            const char *icons[5] = {
                "/opt/luadraws/appscommon/asset/settings/checkmark.png",
                "/opt/luadraws/appscommon/asset/footer/settings.png",
                "/opt/luadraws/appscommon/asset/footer/devices.png",
                "/opt/luadraws/appscommon/asset/footer/menu.png",
                "/opt/luadraws/appscommon/asset/footer/menu.png"
            };
            render_settings_items(tr(STR_CAT_CONFIG), 5, labels, values, cols, icons, g_selected_sub_item);
            break;
        }
        case SETTINGS_VIEW_THEME_SCHEDULE: {
            const char *labels[] = { tr(STR_THEME_MANUAL), tr(STR_THEME_AUTO),
                tr(STR_THEME_DAY), tr(STR_THEME_NIGHT), tr(STR_NIGHT_START), tr(STR_NIGHT_END) };
            char values[6][32] = {{0}};
            fb_fit_text_aa(values[0], sizeof(values[0]), g_theme_manual, &g_font_main, 85);
            snprintf(values[1], sizeof(values[1]), "%s", tr(g_theme_auto ? STR_THEME_ON : STR_THEME_OFF));
            fb_fit_text_aa(values[2], sizeof(values[2]), g_theme_day, &g_font_main, 85);
            fb_fit_text_aa(values[3], sizeof(values[3]), g_theme_night, &g_font_main, 85);
            snprintf(values[4], sizeof(values[4]), "%02d:00", g_night_start_hour);
            snprintf(values[5], sizeof(values[5]), "%02d:00", g_night_end_hour);
            render_settings_items(tr(STR_DISPLAY_THEME), 6, labels, values, NULL, NULL, g_selected_sub_item);
            break;
        }
        case SETTINGS_VIEW_DISPLAY: {
            const char *labels[10] = { tr(STR_DISPLAY_BRIGHTNESS), tr(STR_DISPLAY_TIMEOUT), tr(STR_BTN_BACKLIGHT), tr(STR_NIGHT_START), tr(STR_NIGHT_END), tr(STR_DISPLAY_THEME), tr(STR_HOME_LAYOUT), tr(STR_CLEAN_WAKE), tr(STR_TEXT_APPEARANCE), tr(STR_ROW_SIZE) };
            const char *const layouts[HOME_LAYOUT_COUNT] = { tr(STR_DETAIL_THEME), tr(STR_DETAIL_LIST), tr(STR_DETAIL_GRID), tr(STR_DETAIL_CAROUSEL) };
            const char *row_val = (g_row_size == ROW_SIZE_LARGE) ? tr(STR_FONT_LARGE)
                                : (g_row_size == ROW_SIZE_XLARGE ? tr(STR_FONT_XLARGE) : tr(STR_FONT_NORMAL));
            char values[10][32];
            snprintf(values[0], sizeof(values[0]), tr(STR_DETAIL_FORMAT_LVL_D), g_brightness_val);
            snprintf(values[1], sizeof(values[1]), tr(STR_DETAIL_FORMAT_DS), g_timeout_seconds);
            snprintf(values[2], sizeof(values[2]), "[ %s ]", g_btn_backlight_mode == 0 ? tr(STR_DETAIL_OFF) : (g_btn_backlight_mode == 1 ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_NIGHT)));
            snprintf(values[3], sizeof(values[3]), "[ %02d:00 ]", g_night_start_hour);
            snprintf(values[4], sizeof(values[4]), "[ %02d:00 ]", g_night_end_hour);
            snprintf(values[5], sizeof(values[5]), "[ %s ]", g_theme.label);
            snprintf(values[6], sizeof(values[6]), "[ %s ]", g_physical_nav_enabled ? tr(STR_DETAIL_LIST) : layouts[g_home_layout]);
            snprintf(values[7], sizeof(values[7]), "[ %s ]", g_clean_wake ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            values[8][0] = '\0';
            snprintf(values[9], sizeof(values[9]), "[ %s ]", row_val);
            uint16_t cols[10] = {
                RGB_TEAL,
                RGB_TEAL,
                g_btn_backlight_mode == 0 ? RGB_RED : (g_btn_backlight_mode == 1 ? RGB_GREEN : RGB_YELLOW),
                RGB_TEAL,
                RGB_TEAL,
                RGB_TEAL,
                RGB_TEAL,
                g_clean_wake ? RGB_GREEN : RGB_TEAL,
                RGB_TEAL,
                RGB_TEAL
            };
            const char *icons[10] = {
                "/opt/luadraws/appscommon/asset/hue/brightness.png",
                "/opt/luadraws/appscommon/asset/commands/145.png",
                "/opt/luadraws/appscommon/asset/juniperHomeAutomation/lamp_on.png",
                "/opt/luadraws/appscommon/asset/clock_small.png",
                "/opt/luadraws/appscommon/asset/clock_small.png",
                "/opt/luadraws/appscommon/asset/hue/color.png",
                "/opt/luadraws/appscommon/asset/footer/menu.png",
                "/opt/luadraws/appscommon/asset/battery/level100.png",
                "/opt/luadraws/appscommon/asset/footer/settings.png",
                "/opt/luadraws/appscommon/asset/footer/menu.png"
            };
            render_settings_items(tr(STR_CAT_DISPLAY), 10, labels, values, cols, icons, g_selected_sub_item);
            break;
        }
        case SETTINGS_VIEW_TEXT_APPEARANCE: {
            const char *labels[5] = { tr(STR_FONT_SIZE), tr(STR_LIST_TEXT_SIZE), tr(STR_LIST_TEXT_COLOR), tr(STR_FONT_FAMILY), tr(STR_TEXT_WEIGHT) };
            char values[5][32];
            const char *font_val = g_font_size == RF_FONT_LARGE ? tr(STR_FONT_LARGE)
                : (g_font_size == RF_FONT_XLARGE ? tr(STR_FONT_XLARGE) : tr(STR_FONT_NORMAL));
            snprintf(values[0], sizeof(values[0]), "[ %s ]", font_val);
            snprintf(values[1], sizeof(values[1]), "[ %s ]", fb_list_size_label());
            snprintf(values[2], sizeof(values[2]), "[ %s ]", fb_list_color_label());
            snprintf(values[3], sizeof(values[3]), "[ %s%s ]", theme_font_family_label(), theme_font_family_loaded() ? "" : " (USB)");
            snprintf(values[4], sizeof(values[4]), "[ %s ]", tr(g_list_text_bold ? STR_TEXT_BOLD : STR_TEXT_REGULAR));
            if (g_list_text_bold && !fb_text_bold_available())
                snprintf(values[4], sizeof(values[4]), "[ %s (USB) ]", tr(STR_TEXT_BOLD));
            render_settings_items(tr(STR_TEXT_APPEARANCE), 5, labels, values, NULL, NULL, g_selected_sub_item);

            /* A non-interactive live sample: each setting change redraws here.
             * Global size previews UI text; the other rows preview list text. */
            fb_fill_rect(8, 252, FB_WIDTH - 16, 64, RGB_CARD);
            fb_draw_rect(8, 252, FB_WIDTH - 16, 64, g_theme.pal.outline);
            settings_label(14, 255, FB_WIDTH - 28, tr(STR_TEXT_PREVIEW), RGB_TEXT_MUTED,
                           &g_font_main_classic, remote_lang_is_rtl());
            bool flat_sample = g_selected_sub_item != 0 && g_theme.flat_rows;
            const font_aa_t *sample_font = g_selected_sub_item == 0 ? &g_font_main
                : fb_list_font(flat_sample ? &g_font_title : &g_font_main);
            /* Match the command list's light flat-row background and default
             * ink as well as the themed cards, so colour choices are useful. */
            if (flat_sample) fb_fill_rect(9, 275, FB_WIDTH - 18, 40, 0xef7d);
            uint16_t sample_color = g_selected_sub_item == 0 ? RGB_WHITE
                : fb_list_color(flat_sample ? 0x18e3 : RGB_WHITE);
            settings_label(14, 279, FB_WIDTH - 28, tr(STR_TEXT_SAMPLE), sample_color,
                           sample_font, remote_lang_is_rtl());
            break;
        }
        case SETTINGS_VIEW_TOUCH: {
            const char *labels[6] = { tr(STR_TOUCHSCREEN), tr(STR_CAP_BUTTONS), tr(STR_TOUCH_SENSITIVITY), tr(STR_PHYSICAL_NAV),
                                      tr(STR_HAPTIC_FEEDBACK), tr(STR_HOME_KEY) };
            char values[6][32];
            snprintf(values[0], sizeof(values[0]), "[ %s ]", g_touch_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            snprintf(values[1], sizeof(values[1]), "[ %s ]", g_cap_buttons_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            const char *sens_names[] = { "", tr(STR_DETAIL_LOW), tr(STR_DETAIL_NORMAL), tr(STR_DETAIL_HIGH) };
            int s_idx = (g_touch_sensitivity >= 1 && g_touch_sensitivity <= 3) ? g_touch_sensitivity : 2;
            snprintf(values[2], sizeof(values[2]), "[ %s ]", sens_names[s_idx]);
            snprintf(values[3], sizeof(values[3]), "[ %s ]", g_physical_nav_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            if (g_haptic_ms > 0) snprintf(values[4], sizeof(values[4]), "[ %d ms ]", g_haptic_ms);
            else snprintf(values[4], sizeof(values[4]), tr(STR_DETAIL_FORMAT_OFF));
            snprintf(values[5], sizeof(values[5]), "[ %s ]", tr(home_opens_activities() ? STR_ACTIVITIES : STR_DEVICES));
            uint16_t cols[6] = {
                g_touch_enabled ? RGB_GREEN : RGB_RED,
                g_cap_buttons_enabled ? RGB_GREEN : RGB_RED,
                RGB_TEAL,
                g_physical_nav_enabled ? RGB_GREEN : RGB_RED,
                g_haptic_ms > 0 ? RGB_GREEN : RGB_RED, RGB_TEAL
            };
            const char *icons[6] = {
                "/opt/luadraws/appscommon/asset/gesture/hint.png",
                "/opt/luadraws/appscommon/asset/footer/devices.png",
                "/opt/luadraws/appscommon/asset/gesture/gesturehand.png",
                "/opt/luadraws/appscommon/asset/edit/arrow.png",
                "/opt/luadraws/appscommon/asset/footer/gesture_cue.png",
                "/opt/luadraws/appscommon/asset/footer/wiihome.png"
            };
            render_settings_items(tr(STR_CAT_TOUCH), 6, labels, values, cols, icons, g_selected_sub_item);
            break;
        }
        case SETTINGS_VIEW_POWER: {
            const char *labels[6] = { tr(STR_TILT_WAKE), tr(STR_DEEP_STANDBY), tr(STR_BATTERY_LEVEL), tr(STR_DEBUG_LOGGING), tr(STR_SUSPEND_RAM), tr(STR_BATTERY_DISPLAY) };
            char values[6][32];
            snprintf(values[0], sizeof(values[0]), "[ %s ]", g_gyro_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            if (g_deep_standby_min == 0) {
                snprintf(values[1], sizeof(values[1]), tr(STR_DETAIL_FORMAT_NEVER));
            } else if (g_deep_standby_min < 0) {
                snprintf(values[1], sizeof(values[1]), tr(STR_DETAIL_FORMAT_AT_ONCE));
            } else {
                snprintf(values[1], sizeof(values[1]), tr(STR_DETAIL_FORMAT_DM), g_deep_standby_min);
            }
            read_remote_battery();
            snprintf(values[2], sizeof(values[2]), "[ %d%% %dmV ]", g_battery_info.percent, g_battery_info.voltage_mv);
            snprintf(values[3], sizeof(values[3]), "[ %s ]", g_power_debug ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            snprintf(values[4], sizeof(values[4]), tr(STR_DETAIL_FORMAT_SLEEP));
            const remote_str_id_t modes[] = { STR_BATTERY_ICON, STR_BATTERY_PERCENT };
            snprintf(values[5], sizeof(values[5]), "[ %s ]", tr(modes[g_battery_display]));
            uint16_t cols[6] = {
                g_gyro_enabled ? RGB_GREEN : RGB_RED,
                (g_deep_standby_min == 0) ? RGB_YELLOW : RGB_TEAL,
                (g_battery_info.percent < 20) ? RGB_RED : RGB_GREEN,
                g_power_debug ? RGB_GREEN : RGB_TEXT_MUTED,
                RGB_TEAL,
                RGB_TEAL
            };
            const char *icons[6] = {
                "/opt/luadraws/appscommon/asset/footer/flip.png",
                "/opt/luadraws/appscommon/asset/footer/footermenu_sleeptimer.png",
                "/opt/luadraws/appscommon/asset/battery/level100.png",
                "/opt/luadraws/appscommon/asset/header/charging.png",
                "/opt/luadraws/appscommon/asset/footer/footermenu_sleeptimer.png",
                "/opt/luadraws/appscommon/asset/battery/level100.png"
            };
            render_settings_items(tr(STR_CAT_POWER), 6, labels, values, cols, icons, g_selected_sub_item);
            break;
        }
        case SETTINGS_VIEW_SYSTEM: {
            const char *labels[3] = { tr(STR_RF_PAIRING_LINK), tr(STR_REBOOT_REMOTE), tr(STR_FACTORY_RESET) };
            char values[3][32];
            uint16_t cols[3];

            snprintf(values[0], sizeof(values[0]), "[ %s ]", g_rf_link_connected ? tr(STR_DETAIL_LINKED) : tr(STR_DETAIL_OPEN));
            cols[0] = g_rf_link_connected ? RGB_GREEN : RGB_YELLOW;
            snprintf(values[1], sizeof(values[1]), tr(STR_DETAIL_FORMAT_REBOOT));
            cols[1] = RGB_YELLOW;
            snprintf(values[2], sizeof(values[2]), tr(STR_DETAIL_FORMAT_REVERT));
            cols[2] = RGB_RED;
            const char *icons[3] = {
                "/opt/luadraws/appscommon/asset/pairing/connectHub.png",
                "/opt/luadraws/appscommon/asset/home/power_icon.png",
                "/opt/luadraws/appscommon/asset/footer/close.png"
            };
            render_settings_items(tr(STR_CAT_SYSTEM), 3, labels, values, cols, icons, g_selected_sub_item);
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
