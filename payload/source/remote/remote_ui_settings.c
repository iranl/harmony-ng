#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_power.h"
#include "remote_config.h"
#include "remote_rf.h"
#include "remote_ir.h"
#include "harmony_version.h"
#include "remote_plugin_app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/reboot.h>

/* Only the palette and labels are kept here. Moving focus never loads
 * theme assets, changes the schedule or writes a preference. */
static theme_preview_t *s_previews;
static int s_preview_count, s_picker_row;

static const char *picker_current(void) {
    return s_picker_row == SETTINGS_DAY ? g_theme_day :
           s_picker_row == SETTINGS_NIGHT ? g_theme_night : g_theme_manual;
}

void settings_open_theme_picker(int row) {
    theme_preview_t *previews;
    int count = theme_list_previews(&previews);
    if (!count) return;
    pthread_mutex_lock(&g_render_mutex);
    free(s_previews);
    s_previews = previews;
    s_preview_count = count;
    s_picker_row = row;
    g_selected_sub_item = 0;
    for (int i = 0; i < count; ++i)
        if (!strcmp(previews[i].name, picker_current())) g_selected_sub_item = i;
    g_settings_subview = SETTINGS_VIEW_THEME_PICKER;
    pthread_mutex_unlock(&g_render_mutex);
}

int settings_theme_picker_row(void) { return s_picker_row; }

const char *settings_theme_choice(int idx) {
    return idx >= 0 && idx < s_preview_count ? s_previews[idx].name : NULL;
}

int settings_category_count(void) {
    return remote_plugin_app_count() > 0 ? SETTINGS_CATEGORY_MAX : SETTINGS_CATEGORY_APPS;
}

int get_settings_sub_count(void) {
    switch (g_settings_subview) {
        case SETTINGS_VIEW_CATEGORIES: return settings_category_count();
        case SETTINGS_VIEW_ACTIVITIES: return 6;
        case SETTINGS_VIEW_DISPLAY:    return SETTINGS_DISPLAY_COUNT;
        case SETTINGS_VIEW_THEME_SCHEDULE: return SETTINGS_THEME_COUNT;
        case SETTINGS_VIEW_THEME_PICKER: return s_preview_count;
        case SETTINGS_VIEW_TOUCH:      return 5;
        case SETTINGS_VIEW_POWER:      return SETTINGS_POWER_COUNT;
        case SETTINGS_VIEW_SYSTEM:     return SETTINGS_SYSTEM_COUNT;
        case SETTINGS_VIEW_UPDATE:     return 2;
        case SETTINGS_VIEW_FACTORY_RESET: return 2;
        case SETTINGS_VIEW_REBOOT:        return 2;
        case SETTINGS_VIEW_SUSPEND:       return 2;
        case SETTINGS_VIEW_IR_LEARN:      return ui_ir_learn_button_count();
        default: return 0;
    }
}

/* Row geometry of the Settings pages, used by the drawing and by settings_item_at() */
#define SETTINGS_CAT_Y         UI_CONTENT_Y
#define SETTINGS_CAT_H         43
#define SETTINGS_CAT_GAP       3

/* Six rows fill the page; a seventh (Apps, while apps are installed) makes them shorter, so
 * every row stays on screen without scrolling (a row too short for its description drops it) */
static int settings_cat_h(int n) {
    int h = (FB_HEIGHT - SETTINGS_CAT_Y - (n - 1) * SETTINGS_CAT_GAP) / n;
    return h < SETTINGS_CAT_H ? h : SETTINGS_CAT_H;
}
#define SETTINGS_UPDATE_INFO_Y (SETTINGS_LIST_Y + 5)
#define SETTINGS_UPDATE_INFO_H 36

/* Five or six whole rows. Leave one pixel between neighbours and a little
 * more at the group boundaries. Theme has three pairs (choice, colours,
 * times). System groups pairing, logging and the clock above restart and reset. */
#define SETTINGS_GROUP_GAP 6

static int settings_group(settings_subview_t page, int i) {
    if (page == SETTINGS_VIEW_DISPLAY || page == SETTINGS_VIEW_THEME_SCHEDULE) return 0;
    if (page == SETTINGS_VIEW_SYSTEM) return i >= SETTINGS_SYSTEM_REBOOT;
    return i / 3;
}

static int settings_list_height(settings_subview_t page, int count) {
    int gaps = count - 1 + settings_group(page, count - 1) * SETTINGS_GROUP_GAP;
    return (FB_HEIGHT - 5 - (SETTINGS_LIST_Y + 4) - gaps) / count;
}

static int settings_list_y(settings_subview_t page, int i, int height) {
    return SETTINGS_LIST_Y + 4 + i * (height + 1) + settings_group(page, i) * SETTINGS_GROUP_GAP;
}

static int settings_action_y(int i) {
    return SETTINGS_BOTTOM_Y - (1 - i) * (SETTINGS_ACTION_H + SETTINGS_ACTION_GAP);
}

/* Learn infrared: one to three buttons, the last at the bottom */
static int ir_learn_button_y(int i, int n) {
    return settings_action_y(i + 2 - n);
}

/* Three pairs and a full-width Classic swatch with the bundled packages.
 * Additional installed themes paginate in the same two-column grid. */
typedef struct { int x, y, w, h; } picker_rect_t;

static picker_rect_t picker_rect(int i) {
    int slot = i % SETTINGS_PICKER_PAGE;
    int pair = FB_WIDTH / 2;
    bool single = i == s_preview_count - 1 && !(slot & 1);
    bool right = ((slot & 1) != 0) != remote_lang_is_rtl();
    return (picker_rect_t){ right && !single ? pair + 4 : 8, SETTINGS_LIST_Y + 6 + (slot / 2) * 62,
                            single ? FB_WIDTH - 16 : pair - 12, 54 };
}

int settings_item_at(int x, int y) {
    int n = get_settings_sub_count();
    if (!n) return -1;
    if (g_settings_subview == SETTINGS_VIEW_THEME_PICKER) {
        int first = g_selected_sub_item / SETTINGS_PICKER_PAGE * SETTINGS_PICKER_PAGE;
        for (int i = first; i < n && i < first + SETTINGS_PICKER_PAGE; i++) {
            picker_rect_t r = picker_rect(i);
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return i;
        }
        return -1;
    }
    if (g_settings_subview == SETTINGS_VIEW_IR_LEARN) {
        for (int i = 0; i < n; i++) {
            int top = ir_learn_button_y(i, n);
            if (y >= top && y < top + SETTINGS_ACTION_H) return i;
        }
        return -1;
    }
    bool categories = g_settings_subview == SETTINGS_VIEW_CATEGORIES;
    bool actions = g_settings_subview == SETTINGS_VIEW_UPDATE || g_settings_subview == SETTINGS_VIEW_FACTORY_RESET ||
                   g_settings_subview == SETTINGS_VIEW_REBOOT || g_settings_subview == SETTINGS_VIEW_SUSPEND;
    int h = categories ? settings_cat_h(n) : actions ? SETTINGS_ACTION_H : settings_list_height(g_settings_subview, n);
    for (int i = 0; i < n; i++) {
        int top = categories ? SETTINGS_CAT_Y + i * (h + SETTINGS_CAT_GAP) :
                  actions ? settings_action_y(i) : settings_list_y(g_settings_subview, i, h);
        if (y >= top && y < top + h) return i;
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
    int n = settings_category_count();
    int card_h = settings_cat_h(n);
    if (g_selected_category >= n) g_selected_category = n - 1; /* the last app was removed */

    const char *cat_names[SETTINGS_CATEGORY_MAX] = {
        tr(STR_CAT_CONFIG),
        tr(STR_CAT_DISPLAY),
        tr(STR_CAT_TOUCH),
        tr(STR_CAT_POWER),
        tr(STR_CAT_SYSTEM),
        tr(STR_CAT_UPDATE),
        tr(STR_APPS)
    };
    const char *cat_descs[SETTINGS_CATEGORY_MAX] = {
        tr(STR_CAT_CONFIG_DESC),
        tr(STR_CAT_DISPLAY_DESC),
        tr(STR_CAT_TOUCH_DESC),
        tr(STR_CAT_POWER_DESC),
        tr(STR_CAT_SYSTEM_DESC),
        tr(STR_CAT_UPDATE_DESC),
        tr(STR_CAT_APPS_DESC)
    };
    static const setting_icon_t cat_icons[SETTINGS_CATEGORY_MAX] = {
        { "settings/preferences", "footer/devices" },
        { NULL, "hue/brightness" },
        { NULL, "gesture/gesturehand" },
        { NULL, "footer/flip" },
        { NULL, "pairing/connectHub" },
        { "settings/download", "footer/footermenu_sleeptimer" },
        { "settings/apps", NULL },
    };

    static const char *const art[SETTINGS_CATEGORY_MAX] = {
        "categories/preferences", "categories/display", "categories/controls",
        "categories/power", "categories/system", "categories/updates", "categories/apps"
    };
    bool rtl = remote_lang_is_rtl();
    bool ota = g_update_ota_available && harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0;
    for (int i = 0; i < n; i++) {
        int y = SETTINGS_CAT_Y + i * (card_h + SETTINGS_CAT_GAP);
        setting_row(y, card_h, i == g_selected_category, i == n - 1 || g_theme.glass_controls);
        bool large = g_theme.glass_controls &&
                     setting_icon(rtl ? FB_WIDTH - 40 : 12, y + (card_h - 28)/2, 28,
                                  (setting_icon_t){art[i], NULL});
        bool has_icon = large || setting_icon(rtl ? FB_WIDTH - 36 : 16, y + (card_h - 20)/2, 20, cat_icons[i]);
        if (!has_icon && i == SETTINGS_CATEGORY_APPS) { /* four tiles, as the menu's Apps row */
            int x0 = rtl ? FB_WIDTH - 36 : 16, y0 = y + (card_h - 18) / 2;
            for (int t = 0; t < 4; t++) fb_fill_rect(x0 + (t % 2) * 10, y0 + (t / 2) * 10, 8, 8, RGB_WHITE);
            has_icon = true;
        }
        int inset = large ? 51 : has_icon ? 47 : 16;
        if (g_theme.glass_controls && i < n - 1)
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

static void render_theme_picker(void) {
    remote_str_id_t heading = s_picker_row == SETTINGS_DAY ? STR_THEME_DAY :
                              s_picker_row == SETTINGS_NIGHT ? STR_THEME_NIGHT : STR_THEME_MANUAL;
    setting_heading(tr(heading));
    int first = g_selected_sub_item / SETTINGS_PICKER_PAGE * SETTINGS_PICKER_PAGE;
    for (int i = first; i < s_preview_count && i < first + SETTINGS_PICKER_PAGE; i++) {
        picker_rect_t r = picker_rect(i);
        const theme_preview_t *preview = &s_previews[i];
        const theme_palette_t *p = &preview->pal;
        bool current = !strcmp(preview->name, picker_current());
        bool down = ui_pressed(r.x, r.y, r.w, r.h);
        bool focused = ui_local_focus() && i == g_selected_sub_item;
        uint16_t bg = down ? p->card_sel : p->bg;
        fb_fill_rect(r.x, r.y, r.w, r.h, bg);
        fb_fill_rect(r.x, r.y, r.w, 17, p->status_bg);
        fb_fill_rect(r.x, r.y + 17, r.w, 1, p->divider);
        /* Sample the status bar, accent, focus and text on the real palette. */
        int x = remote_lang_is_rtl() ? r.x + r.w - 42 : r.x + 8;
        fb_round(x, r.y + 7, 17, 4, 1, p->accent, p->accent);
        fb_fill_rect(x + 21, r.y + 7, 4, 4, p->text);
        fb_fill_rect(x + 29, r.y + 7, 4, 4, p->text_muted);
        ui_label(r.x + 4, r.y + 18, r.w - 8, r.h - 18, preview->label, &g_font_title, p->text, true);
        if (current) {
            int cx = remote_lang_is_rtl() ? r.x + 13 : r.x + r.w - 14;
            for (int k = 0; k <= 8; k++) {
                if (k <= 4) fb_fill_rect(cx - 6 + k, r.y + 7 + k, 2, 2, p->accent);
                fb_fill_rect(cx - 2 + k, r.y + 11 - k, 2, 2, p->accent);
            }
        }
        fb_draw_rect(r.x, r.y, r.w, r.h, current ? p->accent : RGB_DIVIDER);
        if (down || focused) {
            fb_draw_rect(r.x - 2, r.y - 2, r.w + 4, r.h + 4, RGB_TEAL);
            fb_draw_rect(r.x - 3, r.y - 3, r.w + 6, r.h + 6, RGB_TEAL);
        }
    }
    if (s_preview_count > SETTINGS_PICKER_PAGE) {
        int pages = (s_preview_count + SETTINGS_PICKER_PAGE - 1) / SETTINGS_PICKER_PAGE;
        int page = first / SETTINGS_PICKER_PAGE;
        fb_fill_rect(FB_WIDTH - 4, SETTINGS_LIST_Y + 6 + 208 * page / (pages - 1), 2, 32, RGB_TEAL);
    }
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
    /* The schedule stores IDs, including when the other theme is active.
       Capitalise the built-ins without reading theme files during a draw. */
    char label[32];
    snprintf(label, sizeof(label), "%s", name);
    if (rf_theme_id(name)) label[0] = (char)(label[0] - 'a' + 'A');
    fb_fit_text_aa(out, 32, label, g_theme.glass_controls ? g_theme.font_main_base : &g_font_main, 85);
}

static void render_settings_items(settings_subview_t page, int selected, const char *title,
                                  int count, const char **labels,
                                  const char values[][32], const uint16_t *val_colors,
                                  const setting_icon_t *icons, const setting_control_t *controls) {
    setting_heading(title);
    int card_h = settings_list_height(page, count);
    bool rtl = remote_lang_is_rtl();
    bool glass = g_theme.glass_controls;

    for (int i = 0; i < count; i++) {
        int y = settings_list_y(page, i, card_h);
        int cy = y + card_h / 2;
        if (i && settings_group(page, i) != settings_group(page, i - 1))
            fb_fill_rect(14, y - SETTINGS_GROUP_GAP / 2 - 1, FB_WIDTH - 28, 1, RGB_DIVIDER);
        setting_row(y, card_h, i == selected, true);
        bool icon = icons && setting_icon(rtl ? FB_WIDTH - 34 : 14, y + (card_h - 20)/2, 20, icons[i]);
        int inset = icon ? (glass ? 42 : 38) : 14;
        int end = 14;
        setting_control_t control = controls ? controls[i] : VALUE;
        if (!glass && control != SUBPAGE) control = VALUE;
        if (control == SUBPAGE) {
            fb_chevron(rtl ? 15 : FB_WIDTH - 16, cy, rtl, RGB_TEXT_MUTED);
            end += 14;
        }
        int room = FB_WIDTH - inset - end;
        const char *value = values[i];
        const font_aa_t *vf = &g_font_main;
        const font_aa_t *lf = &g_font_main;
        int vw = 0;
        const int gutter = 9;
        if (control == SWITCH_ON || control == SWITCH_OFF) {
            vw = 32;
            draw_switch(rtl ? end : FB_WIDTH - end - vw, cy, control == SWITCH_ON, rtl);
        } else if (control == BRIGHTNESS) {
            vw = 43;
            draw_brightness(rtl ? end : FB_WIDTH - end - vw, cy, rtl);
        } else if (value[0]) {
            /* Step down together for a long translation before shrinking just
             * the value. Keep the label on one line whenever it fits. */
            const font_aa_t *medium = g_theme.font_main_large;
            if (medium && medium->height < lf->height &&
                fb_text_width_aa(labels[i], lf) + gutter + fb_text_width_aa(value, vf) > room)
                lf = vf = medium;
            if (fb_text_width_aa(labels[i], lf) + gutter + fb_text_width_aa(value, vf) > room)
                vf = g_theme.font_main_base;
            char fit[96];
            fb_fit_text_aa(fit, sizeof(fit), value, vf, room - 46);
            vw = fb_text_width_aa(fit, vf);
            uint16_t tone = val_colors ? val_colors[i] : RGB_TEAL;
            if (tone == RGB_GREEN) tone = RGB_TEAL;
            if (tone == RGB_RED && !strcmp(value, tr(STR_DETAIL_OFF))) tone = RGB_TEXT_MUTED;
            fb_draw_text_aa(rtl ? end : FB_WIDTH - end - vw, y + (card_h - vf->height)/2, fit, tone, vf);
        }
        int width = room - (vw ? vw + gutter : 0);
        if (fb_text_width_aa(labels[i], lf) > width) lf = g_theme.font_main_base;
        ui_label(rtl ? FB_WIDTH - inset - width : inset, y + 2, width, card_h - 4,
                 labels[i], lf, RGB_WHITE, false);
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
        int y = SETTINGS_LIST_Y + 7 + i * 26 + (26 - font->height) / 2 + (i >= 2 ? 12 : 0);
        ui_label(14, y, FB_WIDTH - 28, font->height, lines[i], font, i < 2 ? RGB_WHITE : tone, false);
    }
}

static void settings_decision(const char *accept, uint16_t color) {
    for (int i = 0; i < 2; i++) {
        int y = settings_action_y(i);
        setting_action(y, SETTINGS_ACTION_H, i);
        ui_label(14, y, FB_WIDTH - 28, SETTINGS_ACTION_H, i ? accept : tr(STR_CANCEL),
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
                     tr(remote_on_external_power() ? STR_DETAIL_DEVICE_REBOOTS_IN_A_FEW_SECONDS
                                                   : STR_DETAIL_BATTERY_NO_FULL_RESTART), RGB_TEXT_MUTED);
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

/* Learn infrared (remote_ui_ir_learn.c): what to do or what was learned, and its buttons */
static void render_settings_ir_learn(void) {
    ir_learn_info_t in;
    ui_ir_learn_info(&in);
    setting_heading(tr(STR_IR_LEARN));
    char a[96] = "", b[96] = "", c[96] = "";
    uint16_t tone = RGB_TEAL;
    switch (in.stage) {
        case IR_LEARN_RESULT:
        case IR_LEARN_SAVING:
        case IR_LEARN_SAVED:
        case IR_LEARN_SAVED_LATER:
            snprintf(a, sizeof(a), "%s", tr(STR_IR_LEARN_LEARNED));
            snprintf(b, sizeof(b), tr(STR_IR_LEARN_DETAILS), (in.carrier_hz + 500) / 1000, in.frames, in.length_ms);
            if (in.stage == IR_LEARN_SAVING) snprintf(c, sizeof(c), "%s", tr(STR_IR_LEARN_SAVING));
            else if (in.stage == IR_LEARN_SAVED) snprintf(c, sizeof(c), "%s", tr(STR_IR_LEARN_SAVED));
            else if (in.stage == IR_LEARN_SAVED_LATER) {
                snprintf(c, sizeof(c), "%s", tr(STR_IR_LEARN_SAVED_LATER));
                tone = RGB_YELLOW;
            }
            break;
        case IR_LEARN_TIMEOUT:
        case IR_LEARN_FAILED:
            snprintf(a, sizeof(a), "%s", tr(in.stage == IR_LEARN_TIMEOUT ? STR_IR_LEARN_TIMEOUT
                                             : in.no_receiver ? STR_IR_LEARN_NO_RECEIVER : STR_IR_LEARN_FAILED));
            tone = RGB_YELLOW;
            break;
        default:
            snprintf(a, sizeof(a), "%s", tr(in.stage == IR_LEARN_AGAIN ? STR_IR_LEARN_PRESS_AGAIN : STR_IR_LEARN_POINT));
            if (in.stage != IR_LEARN_AGAIN) snprintf(b, sizeof(b), "%s", tr(STR_IR_LEARN_PRESS_ONCE));
            if (in.weak) {
                snprintf(c, sizeof(c), "%s", tr(STR_IR_LEARN_WEAK));
                tone = RGB_YELLOW;
            } else {
                snprintf(c, sizeof(c), tr(STR_IR_LEARN_SECONDS), in.seconds_left);
            }
            break;
    }
    const char *lines[3] = { a, b, c };
    const font_aa_t *font = &g_font_main;
    for (int i = 0; i < 3; i++)
        if (fb_text_width_aa(lines[i], font) > FB_WIDTH - 28 || font->height > 23) font = g_theme.font_main_base;
    for (int i = 0; i < 3; i++) {
        int y = SETTINGS_LIST_Y + 7 + i * 26 + (26 - font->height) / 2 + (i == 2 ? 8 : 0);
        ui_label(14, y, FB_WIDTH - 28, font->height, lines[i], font, i < 2 ? RGB_WHITE : tone, false);
    }
    int n = ui_ir_learn_button_count();
    remote_str_id_t labels[3] = { STR_CANCEL, STR_CANCEL, STR_CANCEL };
    if (in.stage == IR_LEARN_RESULT) {
        labels[0] = STR_IR_LEARN_SEND;
        labels[1] = STR_IR_LEARN_AGAIN;
        labels[2] = STR_IR_LEARN_SAVE;
    } else if (n == 2) {
        labels[0] = STR_IR_LEARN_DONE;
        labels[1] = STR_IR_LEARN_AGAIN;
    }
    for (int i = 0; i < n; i++) {
        int y = ir_learn_button_y(i, n);
        setting_action(y, SETTINGS_ACTION_H, i);
        ui_label(14, y, FB_WIDTH - 28, SETTINGS_ACTION_H, tr(labels[i]), &g_font_title,
                 (in.stage == IR_LEARN_RESULT && i == 2) ? RGB_TEAL : RGB_WHITE, true);
    }
    /* the countdown moves while it listens */
    if (in.stage == IR_LEARN_LISTEN || in.stage == IR_LEARN_AGAIN || in.stage == IR_LEARN_SAVING) g_screen_dirty = true;
}

static void render_settings_update(void) {
    setting_heading(tr(STR_CAT_UPDATE));
    char sw[96], image[96], battery[96];
    bool ota = g_update_ota_available && harmony_version_compare(g_hub_ota_version, HARMONY_REMOTE_VERSION) > 0;
    snprintf(sw, sizeof(sw), tr(STR_DETAIL_REMOTE_SW_V_S), HARMONY_REMOTE_VERSION);
    if (!g_rf_link_connected) snprintf(image, sizeof(image), "%s", tr(STR_NOTICE_HUB_NOT_CONNECTED));
    else if (ota) snprintf(image, sizeof(image), tr(STR_DETAIL_HUB_IMAGE_S_READY), g_hub_ota_version);
    else snprintf(image, sizeof(image), "%s", tr(STR_DETAIL_HUB_IMAGE_UP_TO_DATE));

    read_remote_battery();
    bool ready = g_battery_info.charging || g_battery_info.percent >= 40;
    snprintf(battery, sizeof(battery), tr(STR_DETAIL_BATTERY_D_S), g_battery_info.percent,
             g_battery_info.charging ? tr(STR_DETAIL_CHARGING) : tr(ready ? STR_DETAIL_READY : STR_DETAIL_REQ_40));
    const char *info[] = {sw, image, battery};
    uint16_t tones[] = {RGB_WHITE, !g_rf_link_connected ? RGB_YELLOW : RGB_TEAL,
                        ready ? RGB_TEXT_MUTED : RGB_RED};
    uint16_t install = !ready || !g_rf_link_connected ? RGB_TEXT_MUTED : ota ? RGB_TEAL : RGB_WHITE;
    for (int i = 0; i < 3; i++)
        ui_label(14, SETTINGS_UPDATE_INFO_Y + SETTINGS_UPDATE_INFO_H * i, FB_WIDTH - 28,
                 SETTINGS_UPDATE_INFO_H, info[i], &g_font_main, tones[i], false);
    for (int i = 0; i < 2; i++) {
        int y = settings_action_y(i);
        setting_action(y, SETTINGS_ACTION_H, i);
        ui_label(14, y, FB_WIDTH - 28, SETTINGS_ACTION_H, tr(i ? STR_CHECK_UPDATES : STR_PULL_FIRMWARE_OTA),
                 &g_font_title, i ? RGB_WHITE : install, true);
    }
}

static void render_settings_view(settings_subview_t page, int selected) {
    if (g_has_wallpaper && page != SETTINGS_VIEW_CATEGORIES) ui_clear_panel();
    switch (page) {
        case SETTINGS_VIEW_CATEGORIES:
            render_settings_categories();
            break;
        case SETTINGS_VIEW_ACTIVITIES: {
            const char *labels[6] = { tr(STR_CONFIRM_SWITCH), tr(STR_LANGUAGE), tr(STR_SYNC_CONFIG_HUB), tr(STR_ACTIVITY_ORDER), tr(STR_NUMPAD_ENABLE), tr(STR_ROW_SIZE) };
            const char *row_val = (g_row_size == ROW_SIZE_LARGE) ? tr(STR_FONT_LARGE)
                                : (g_row_size == ROW_SIZE_XLARGE ? tr(STR_FONT_XLARGE) : tr(STR_FONT_NORMAL));
            char values[6][32];
            snprintf(values[0], sizeof(values[0]), "%s", g_confirm_activity ? tr(STR_CONFIRM_PROMPT) : tr(STR_CONFIRM_INSTANT));
            snprintf(values[1], sizeof(values[0]), "%s", remote_lang_name(g_language));
            snprintf(values[2], sizeof(values[0]), "v%d %s", g_config_version, g_update_config_available ? tr(STR_BADGE_NEW) : tr(STR_BADGE_OK));
            snprintf(values[3], sizeof(values[0]), "%s", g_activity_order == ACTIVITY_ORDER_MOST_USED ? tr(STR_DETAIL_MOST_USED) : tr(STR_DETAIL_YOURS));
            snprintf(values[4], sizeof(values[0]), "%s", g_numpad_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            snprintf(values[5], sizeof(values[0]), "%s", row_val);
            uint16_t cols[6] = {
                g_confirm_activity ? RGB_GREEN : RGB_TEXT_MUTED,
                RGB_TEAL,
                g_update_config_available ? RGB_YELLOW : RGB_TEAL,
                RGB_TEAL,
                g_numpad_enabled ? RGB_GREEN : RGB_RED,
                RGB_TEAL
            };
            static const setting_icon_t icons[6] = {
                { NULL, "settings/checkmark" },
                { "settings/language", "footer/settings" },
                { "settings/sync", "footer/devices" },
                { "settings/order", "footer/menu" },
                { "settings/keypad", "footer/menu" },
                { NULL, "footer/menu" },
            };
            const setting_control_t controls[6] = {
                [4] = toggle(g_numpad_enabled)
            };
            render_settings_items(page, selected, tr(STR_CAT_CONFIG), 6, labels, values, cols, icons, controls);
            break;
        }
        case SETTINGS_VIEW_THEME_PICKER:
            render_theme_picker();
            break;
        case SETTINGS_VIEW_THEME_SCHEDULE: {
            const char *labels[] = { tr(STR_THEME_MANUAL), tr(STR_THEME_AUTO),
                tr(STR_THEME_DAY), tr(STR_THEME_NIGHT), tr(STR_NIGHT_START), tr(STR_NIGHT_END),
                tr(STR_ICON_PRIORITY) };
            char values[SETTINGS_THEME_COUNT][32] = {{0}};
            schedule_label(values[SETTINGS_COLOUR], g_theme_manual);
            snprintf(values[1], sizeof(values[1]), "%s", tr(g_theme_auto ? STR_THEME_ON : STR_THEME_OFF));
            schedule_label(values[2], g_theme_day);
            schedule_label(values[3], g_theme_night);
            format_hour(g_night_start_hour, values[4], sizeof(values[4]));
            format_hour(g_night_end_hour, values[5], sizeof(values[5]));
            schedule_label(values[SETTINGS_ICON_PRIORITY],
                           tr(g_prefer_theme_icons ? STR_ICON_THEME : STR_ICON_SYNCED));
            static const setting_icon_t icons[SETTINGS_THEME_COUNT] = {
                { "settings/theme", "hue/color" }, { "settings/sync", "footer/settings" },
                { NULL, "hue/brightness" }, { NULL, "clock_small" },
                { "settings/lights", "juniperHomeAutomation/lamp_on" }, { "settings/sunrise", "clock_small" },
                { NULL, "footer/menu" }
            };
            const setting_control_t controls[SETTINGS_THEME_COUNT] = {
                [SETTINGS_COLOUR] = SUBPAGE, [SETTINGS_AUTO] = toggle(g_theme_auto),
                [SETTINGS_DAY] = SUBPAGE, [SETTINGS_NIGHT] = SUBPAGE
            };
            render_settings_items(page, selected, tr(STR_DISPLAY_THEME), SETTINGS_THEME_COUNT, labels, values, NULL,
                                  g_theme.glass_controls ? icons : NULL, controls);
            break;
        }
        case SETTINGS_VIEW_DISPLAY: {
            const char *labels[SETTINGS_DISPLAY_COUNT] = {
                tr(STR_DISPLAY_BRIGHTNESS), tr(STR_DISPLAY_TIMEOUT), tr(STR_BTN_BACKLIGHT),
                tr(STR_FONT_SIZE), tr(STR_HOME_LAYOUT), tr(STR_DISPLAY_THEME), tr(STR_SNAP_ROWS)
            };
            const char *const layouts[HOME_LAYOUT_COUNT] = {
                tr(STR_DETAIL_THEME), tr(STR_DETAIL_LIST), tr(STR_DETAIL_GRID), tr(STR_DETAIL_CAROUSEL)
            };
            const char *font_val = (g_font_size == RF_FONT_LARGE) ? tr(STR_FONT_LARGE)
                                 : (g_font_size == RF_FONT_XLARGE ? tr(STR_FONT_XLARGE) : tr(STR_FONT_NORMAL));
            char values[SETTINGS_DISPLAY_COUNT][32];
            snprintf(values[SETTINGS_DISPLAY_BRIGHTNESS], sizeof(values[0]), tr(STR_DETAIL_FORMAT_LVL_D), g_brightness_val);
            snprintf(values[SETTINGS_DISPLAY_TIMEOUT], sizeof(values[0]), tr(STR_DETAIL_FORMAT_DS), g_timeout_seconds);
            snprintf(values[SETTINGS_DISPLAY_KEYS], sizeof(values[0]), "%s", g_btn_backlight_mode == 0 ?
                     tr(STR_DETAIL_OFF) : (g_btn_backlight_mode == 1 ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_NIGHT)));
            snprintf(values[SETTINGS_DISPLAY_FONT], sizeof(values[0]), "%s", font_val);
            snprintf(values[SETTINGS_DISPLAY_LAYOUT], sizeof(values[0]), "%s",
                     nav_keys_lock_list() ? tr(STR_DETAIL_LIST) : layouts[g_home_layout]);
            snprintf(values[SETTINGS_DISPLAY_THEME], sizeof(values[0]), "%s", g_theme.label);
            snprintf(values[SETTINGS_DISPLAY_SNAP_ROWS], sizeof(values[0]), "%s",
                     g_snap_rows ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            uint16_t cols[SETTINGS_DISPLAY_COUNT] = {
                RGB_TEAL, RGB_TEAL, g_btn_backlight_mode == 0 ? RGB_TEXT_MUTED :
                    (g_btn_backlight_mode == 1 ? RGB_TEAL : RGB_YELLOW),
                RGB_TEAL, RGB_TEAL, RGB_TEAL,
                g_snap_rows ? RGB_GREEN : RGB_TEAL
            };
            static const setting_icon_t icons[SETTINGS_DISPLAY_COUNT] = {
                { NULL, "hue/brightness" },
                { NULL, "commands/145" },
                { "settings/lights", "juniperHomeAutomation/lamp_on" },
                { "settings/type", "footer/settings" },
                { NULL, "footer/menu" },
                { "settings/theme", "hue/color" },
                { NULL, "footer/menu" },
            };
            const setting_control_t controls[SETTINGS_DISPLAY_COUNT] = {
                [SETTINGS_DISPLAY_BRIGHTNESS] = BRIGHTNESS, [SETTINGS_DISPLAY_THEME] = SUBPAGE,
                [SETTINGS_DISPLAY_SNAP_ROWS] = toggle(g_snap_rows)
            };
            render_settings_items(page, selected, tr(STR_CAT_DISPLAY), SETTINGS_DISPLAY_COUNT, labels, values, cols, icons, controls);
            break;
        }
        case SETTINGS_VIEW_TOUCH: {
            /* The navigation keys are set per activity in the Hub's remote map, not here */
            const char *labels[5] = { tr(STR_TOUCHSCREEN), tr(STR_CAP_BUTTONS), tr(STR_TOUCH_SENSITIVITY),
                                      tr(STR_HAPTIC_FEEDBACK),
                                      tr(remote_keys_activities_devices() ? STR_DEVICES_KEY : STR_HOME_KEY) };
            char values[5][32];
            snprintf(values[0], sizeof(values[0]), "%s", g_touch_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            snprintf(values[1], sizeof(values[1]), "%s", g_cap_buttons_enabled ? tr(STR_DETAIL_ON) : tr(STR_DETAIL_OFF));
            const char *sens_names[] = { "", tr(STR_DETAIL_LOW), tr(STR_DETAIL_NORMAL), tr(STR_DETAIL_HIGH) };
            int s_idx = (g_touch_sensitivity >= 1 && g_touch_sensitivity <= 3) ? g_touch_sensitivity : 2;
            snprintf(values[2], sizeof(values[2]), "%s", sens_names[s_idx]);
            if (g_haptic_ms > 0) snprintf(values[3], sizeof(values[3]), "%d ms", g_haptic_ms);
            else snprintf(values[3], sizeof(values[3]), "%s", tr(STR_DETAIL_FORMAT_OFF));
            snprintf(values[4], sizeof(values[4]), "%s", tr(home_opens_activities() ? STR_ACTIVITIES : STR_DEVICES));
            uint16_t cols[5] = {
                g_touch_enabled ? RGB_GREEN : RGB_RED,
                g_cap_buttons_enabled ? RGB_GREEN : RGB_RED,
                RGB_TEAL,
                g_haptic_ms > 0 ? RGB_GREEN : RGB_RED, RGB_TEAL
            };
            /* The last row shows the key as printed: the Devices footer icon, or a house */
            const setting_icon_t icons[5] = {
                { NULL, "gesture/hint" },
                { "settings/softkeys", "footer/devices" },
                { NULL, "gesture/gesturehand" },
                { "settings/vibration", "footer/gesture_cue" },
                remote_keys_activities_devices() ? (setting_icon_t){ NULL, "footer/devices" }
                                                 : (setting_icon_t){ "controls/home", "footer/wiihome" },
            };
            const setting_control_t controls[5] = {
                [0] = toggle(g_touch_enabled), [1] = toggle(g_cap_buttons_enabled)
            };
            render_settings_items(page, selected, tr(STR_CAT_TOUCH), 5, labels, values, cols, icons, controls);
            break;
        }
        case SETTINGS_VIEW_POWER: {
            const char *labels[SETTINGS_POWER_COUNT] = {
                tr(STR_TILT_WAKE), tr(STR_CLEAN_WAKE), tr(STR_DEEP_STANDBY),
                tr(STR_BATTERY_LEVEL), tr(STR_BATTERY_DISPLAY), tr(STR_SUSPEND_RAM)
            };
            char values[SETTINGS_POWER_COUNT][32] = {{0}};
            snprintf(values[SETTINGS_POWER_TILT], sizeof(values[0]), "%s", tr(g_gyro_enabled ? STR_DETAIL_ON : STR_DETAIL_OFF));
            snprintf(values[SETTINGS_POWER_CLEAN_WAKE], sizeof(values[0]), "%s", tr(g_clean_wake ? STR_DETAIL_ON : STR_DETAIL_OFF));
            if (g_deep_standby_min > 0)
                snprintf(values[SETTINGS_POWER_STANDBY], sizeof(values[0]), tr(STR_DETAIL_FORMAT_DM), g_deep_standby_min);
            else
                snprintf(values[SETTINGS_POWER_STANDBY], sizeof(values[0]), "%s",
                         tr(g_deep_standby_min == 0 ? STR_DETAIL_FORMAT_NEVER : STR_DETAIL_FORMAT_AT_ONCE));
            /* Voltage and charging details remain available by tapping Battery level. */
            read_remote_battery();
            snprintf(values[SETTINGS_POWER_BATTERY], sizeof(values[0]), "%d%%", g_battery_info.percent);
            const remote_str_id_t modes[] = { STR_BATTERY_ICON, STR_BATTERY_PERCENT };
            snprintf(values[SETTINGS_POWER_BATTERY_DISPLAY], sizeof(values[0]), "%s", tr(modes[g_battery_display]));
            uint16_t cols[SETTINGS_POWER_COUNT] = {
                g_gyro_enabled ? RGB_TEAL : RGB_TEXT_MUTED,
                g_clean_wake ? RGB_TEAL : RGB_TEXT_MUTED,
                g_deep_standby_min == 0 ? RGB_YELLOW : RGB_TEAL,
                g_battery_info.percent < 20 ? RGB_RED : RGB_TEAL,
                RGB_TEAL, RGB_TEAL
            };
            static const setting_icon_t icons[SETTINGS_POWER_COUNT] = {
                { "settings/motion", "footer/flip" },
                { "settings/cleanwake", "battery/level100" },
                { NULL, "footer/footermenu_sleeptimer" },
                { NULL, "battery/level100" },
                { NULL, "battery/level100" },
                { NULL, "clock_small" },
            };
            const setting_control_t controls[SETTINGS_POWER_COUNT] = {
                [SETTINGS_POWER_TILT] = toggle(g_gyro_enabled),
                [SETTINGS_POWER_CLEAN_WAKE] = toggle(g_clean_wake),
                [SETTINGS_POWER_SUSPEND_ITEM] = SUBPAGE
            };
            render_settings_items(page, selected, tr(STR_CAT_POWER), SETTINGS_POWER_COUNT, labels, values, cols, icons, controls);
            break;
        }
        case SETTINGS_VIEW_SYSTEM: {
            const char *labels[SETTINGS_SYSTEM_COUNT] = {
                tr(STR_RF_PAIRING_LINK), tr(STR_DEBUG_LOGGING), tr(STR_CLOCK_FORMAT), tr(STR_IR_LEARN),
                tr(STR_REBOOT_REMOTE), tr(STR_FACTORY_RESET)
            };
            /* Learn infrared: muted on a remote without a receiver it can use (a notice says so) */
            bool ir_rx = (remote_ir_caps() & RF_CAP_IR_RX) != 0;
            char values[SETTINGS_SYSTEM_COUNT][32] = {{0}};
            snprintf(values[SETTINGS_SYSTEM_HUB], sizeof(values[0]), "%s", tr(g_rf_link_connected ? STR_DETAIL_LINKED : STR_DETAIL_OPEN));
            snprintf(values[SETTINGS_SYSTEM_DEBUG], sizeof(values[0]), "%s", tr(g_debug_logging ? STR_DETAIL_ON : STR_DETAIL_OFF));
            snprintf(values[SETTINGS_SYSTEM_CLOCK], sizeof(values[0]), "%s", g_clock_format == CLOCK_FORMAT_12H ? "12h" : "24h");
            uint16_t cols[SETTINGS_SYSTEM_COUNT] = {
                g_rf_link_connected ? RGB_TEAL : RGB_YELLOW,
                g_debug_logging ? RGB_TEAL : RGB_TEXT_MUTED, RGB_TEAL, ir_rx ? RGB_TEAL : RGB_TEXT_MUTED,
                RGB_TEAL, RGB_RED
            };
            static const setting_icon_t icons[SETTINGS_SYSTEM_COUNT] = {
                { NULL, "pairing/connectHub" },
                { "settings/log", "header/charging" },
                { NULL, "commands/145" },
                { "settings/infrared", "footer/devices" },
                { NULL, "home/power_icon" },
                { "settings/restore", "footer/close" },
            };
            const setting_control_t controls[SETTINGS_SYSTEM_COUNT] = {
                SUBPAGE, toggle(g_debug_logging), VALUE, SUBPAGE, SUBPAGE, SUBPAGE
            };
            render_settings_items(page, selected, tr(STR_CAT_SYSTEM), SETTINGS_SYSTEM_COUNT, labels, values, cols, icons, controls);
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
        case SETTINGS_VIEW_IR_LEARN:
            render_settings_ir_learn();
            break;
        default:
            render_settings_categories();
            break;
    }
}

void render_settings_screen(void) {
    render_settings_view(g_settings_subview, g_selected_sub_item);
}

/* A right swipe can stop or reverse at any point. Its preview must agree
 * with Back without committing a selection or cancelling a countdown. */
settings_subview_t settings_parent(int *row) {
    switch (g_settings_subview) {
        case SETTINGS_VIEW_REBOOT:
        case SETTINGS_VIEW_FACTORY_RESET:
            *row = g_settings_subview == SETTINGS_VIEW_REBOOT ? SETTINGS_SYSTEM_REBOOT : SETTINGS_SYSTEM_RESET;
            return SETTINGS_VIEW_SYSTEM;
        case SETTINGS_VIEW_SUSPEND:
            *row = SETTINGS_POWER_SUSPEND_ITEM;
            return SETTINGS_VIEW_POWER;
        case SETTINGS_VIEW_IR_LEARN:
            *row = SETTINGS_SYSTEM_IR_LEARN;
            return SETTINGS_VIEW_SYSTEM;
        case SETTINGS_VIEW_THEME_PICKER:
            *row = settings_theme_picker_row();
            return SETTINGS_VIEW_THEME_SCHEDULE;
        case SETTINGS_VIEW_THEME_SCHEDULE:
            *row = SETTINGS_DISPLAY_THEME;
            return SETTINGS_VIEW_DISPLAY;
        default:
            *row = (int)g_settings_subview - SETTINGS_VIEW_ACTIVITIES;
            return SETTINGS_VIEW_CATEGORIES;
    }
}

void render_settings_parent(void) {
    int row;
    settings_subview_t page = settings_parent(&row);
    render_settings_view(page, row);
}
