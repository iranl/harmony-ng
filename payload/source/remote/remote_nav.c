/* Going back one screen, by the Back key or a left-to-right swipe. Screens have no
 * Back rows: a confirmation goes back to its page, a Settings page to the categories, a device to
 * the device list (one opened from an activity's card: to that card) and the gesture screen to the
 * activity screen. The main pages go back one at a time, in the order of the status bar's dots. */
#include "remote_ui.h"
#include "remote_rf.h"
#include "remote_transition.h"

#include <string.h>

/* To the main page before the one shown (ui_top_nav_pages()); false on the first. A page that is
 * not in the list (index -1) goes to the first one, so it is never a dead end. */
static bool previous_page(void) {
    ui_view_t pages[8];
    int cur = 0;
    if (ui_top_nav_pages(pages, 8, &cur) == 0) return false;
    if (cur <= 0) {
        if (pages[0] == g_current_view) return false;
        cur = 1;
    }
    switch (pages[cur - 1]) {
        case VIEW_DEVICE_BROWSER: open_device_browser(); break;
        case VIEW_FAVORITES:      favorites_open(); break;
        case VIEW_NUMPAD:         numpad_open(); break;
        case VIEW_ACTIVITIES:
            g_current_view = VIEW_ACTIVITIES;
            home_select_running();
            break;
        default: g_current_view = pages[cur - 1]; break;
    }
    return true;
}

static bool go_back(void) {
    switch (g_current_view) {
        case VIEW_DEVICE_BROWSER:
            if (g_browse_dev < 0) return previous_page();
            device_browser_back();
            return true;
        case VIEW_DEVICES:
            g_current_view = VIEW_ACTIVITIES;
            home_select_running();
            return true;
        case VIEW_FAVORITES:
            if (!numpad_open()) g_current_view = VIEW_DEVICES;
            return true;
        case VIEW_NUMPAD:
        case VIEW_GESTURES:
            g_current_view = VIEW_DEVICES;
            return true;
        case VIEW_PAIRING:
            if (g_unpair_confirm_active) {
                g_unpair_confirm_active = false;
            } else if (!is_remote_paired()) {
                g_current_view = VIEW_NOT_PAIRED;
            } else {
                g_current_view = VIEW_SETTINGS;
                g_settings_subview = SETTINGS_VIEW_SYSTEM;
                g_selected_sub_item = 0;
            }
            g_selected_pair_opt = 0;
            return true;
        case VIEW_SETTINGS:
            if (g_settings_subview == SETTINGS_VIEW_REBOOT || g_settings_subview == SETTINGS_VIEW_FACTORY_RESET ||
                g_settings_subview == SETTINGS_VIEW_SUSPEND) {
                bool was_reboot = g_settings_subview == SETTINGS_VIEW_REBOOT;
                bool was_suspend = g_settings_subview == SETTINGS_VIEW_SUSPEND;
                g_settings_subview = was_suspend ? SETTINGS_VIEW_POWER : SETTINGS_VIEW_SYSTEM;
                g_selected_sub_item = was_suspend ? SETTINGS_POWER_SUSPEND_ITEM : (was_reboot ? 1 : 2);
            } else if (g_settings_subview == SETTINGS_VIEW_TEXT_APPEARANCE) {
                g_settings_subview = SETTINGS_VIEW_DISPLAY;
                g_selected_sub_item = 8;
            } else if (g_settings_subview == SETTINGS_VIEW_THEME_SCHEDULE) {
                g_settings_subview = SETTINGS_VIEW_DISPLAY;
                g_selected_sub_item = 5;
            } else if (g_settings_subview != SETTINGS_VIEW_CATEGORIES) {
                g_selected_category = (int)g_settings_subview - SETTINGS_VIEW_ACTIVITIES;
                g_settings_subview = SETTINGS_VIEW_CATEGORIES;
            } else {
                return previous_page();
            }
            g_factory_reset_stage = 0;
            g_suspend_countdown_start_ms = 0;
            return true;
        default:
            return false;
    }
}

bool ui_go_back(void) {
    if (!go_back()) return false;
    transition_hint_back();
    return true;
}
