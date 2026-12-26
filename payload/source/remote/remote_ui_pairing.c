#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_rf.h"

#include <stdio.h>
#include <string.h>

/* Unpairing asks to confirm or cancel; otherwise the one option starts, stops or unpairs.
   Back (the key or a swipe) returns to Settings. */
int pair_opt_count(void) {
    return g_unpair_confirm_active ? 2 : 1;
}

void execute_pairing_menu_opt(int idx) {
    /* is_remote_paired() also counts the saved pairing: out of range after a boot the Hub's
     * address is not known yet */
    bool is_paired = is_remote_paired();

    if (g_unpair_confirm_active) {
        if (idx == 0) {
            rf_unpair();
        } else {
            g_unpair_confirm_active = false;
        }
        g_selected_pair_opt = 0;
    } else if (idx == 0 && g_pairing_state == 1) {
        rf_stop_pairing();
        g_selected_pair_opt = 0;
    } else if (idx == 0 && is_paired) {
        g_unpair_confirm_active = true;
        g_selected_pair_opt = 1; /* Double OK, like a double tap, must land on Cancel. */
    } else if (idx == 0) {
        rf_start_pairing();
        g_selected_pair_opt = 0;
    }
    render_screen();
}

void ui_open_pairing_screen(void) {
    g_current_view = VIEW_PAIRING;
    g_selected_pair_opt = 0;
    g_unpair_confirm_active = false;
    rf_query_device_info();
}

/* The second tap of a double tap must never confirm a wipe. Keep the
 * original action at the bottom, then put Cancel in that same place. */
int pair_opt_y(int idx) {
    return SETTINGS_BOTTOM_Y - (pair_opt_count() - 1 - idx) * (PAIR_ACTION_H + SETTINGS_ACTION_GAP);
}

static bool known_address(const uint8_t *a) {
    return a[0] || a[1] || a[2] || a[3];
}

static void radio_address(int y, const char *label, const uint8_t *addr, const char *fallback) {
    char id[32];
    if (known_address(addr))
        snprintf(id, sizeof(id), "%02X%02X%02X%02X", addr[0], addr[1], addr[2], addr[3]);
    else
        snprintf(id, sizeof(id), "%s", fallback);
    ui_label(14, y, 88, 30, label, g_theme.font_main_base, RGB_TEXT_MUTED, false);
    ui_label(108, y, 118, 30, id, &g_font_main, RGB_WHITE, true);
    fb_fill_rect(14, y + 31, FB_WIDTH - 28, 1, RGB_DIVIDER);
}

void render_pairing_screen(void) {
    /* A saved pairing counts even before the Hub replies with its address. */
    bool paired = is_remote_paired();
    bool searching = g_pairing_state == 1;
    if (g_unpair_confirm_active) {
        ui_label(12, 49, FB_WIDTH - 24, 46, tr(STR_UNPAIR_CONFIRM), &g_font_title, RGB_WHITE, true);
        ui_label(12, 108, FB_WIDTH - 24, 64, tr(STR_WIPE_BONDING_CONF), &g_font_main, RGB_YELLOW, true);
    } else {
        remote_str_id_t status = searching ? STR_STATUS_PAIRING : paired ? STR_STATUS_PAIRED :
                                 g_pairing_state == 3 ? STR_STATUS_FAILED : STR_STATUS_NOT_PAIRED;
        uint16_t color = searching ? RGB_YELLOW : paired ? RGB_TEAL :
                         g_pairing_state == 3 ? RGB_RED : RGB_WHITE;
        ui_label(12, 43, FB_WIDTH - 24, 54, tr(status), &g_font_title, color, true);
        char fallback[32], protocol[48];
        if (g_rf_open_errno) snprintf(fallback, sizeof(fallback), tr(STR_PAIR_RF_ERROR_FMT), g_rf_open_errno);
        else snprintf(fallback, sizeof(fallback), "...");
        radio_address(106, "Remote RF", g_remote_own_addr, fallback);
        radio_address(151, "Hub", g_paired_hub_addr, searching || paired ? "..." : "-");
        snprintf(protocol, sizeof(protocol), "eQuad / CC2544    Slot %u", g_remote_slot);
        ui_label(12, 198, FB_WIDTH - 24, 28, protocol, g_theme.font_main_base, RGB_TEXT_MUTED, true);
    }

    for (int i = 0; i < pair_opt_count(); i++) {
        int y = pair_opt_y(i);
        bool wipe = g_unpair_confirm_active && !i;
        remote_str_id_t action = wipe ? STR_CONFIRM_UNPAIR : i ? STR_CANCEL :
                                 searching ? STR_STOP_PAIRING : paired ? STR_UNPAIR_FROM_HUB : STR_START_PAIRING;
        bool down = ui_pressed(0, y, FB_WIDTH, PAIR_ACTION_H);
        bool selected = i == g_selected_pair_opt;
        if (g_theme.glass_controls) {
            ui_key(10, y, FB_WIDTH - 20, PAIR_ACTION_H, selected, down);
        } else if (wipe) {
            if (g_has_wallpaper) fb_fill_rect(10, y, FB_WIDTH - 20, PAIR_ACTION_H, RGB_BG);
            if (selected || down) {
                fb_light(10, y + PAIR_ACTION_H/2, 236, PAIR_ACTION_H/2, RGB_RED, down ? 10 : 5);
                fb_fill_rect(10, y + 4, 2, PAIR_ACTION_H - 8, RGB_RED);
            }
            fb_fill_rect(14, y + PAIR_ACTION_H + 2, FB_WIDTH - 28, 1, RGB_DIVIDER);
        } else {
            ui_row(10, y, FB_WIDTH - 20, PAIR_ACTION_H, selected, down, false);
        }
        ui_label(14, y, FB_WIDTH - 28, PAIR_ACTION_H, tr(action), &g_font_title, wipe ? RGB_RED : RGB_WHITE, true);
    }
}

void render_not_paired_screen(void) {
    if (!g_theme.glass_controls) fb_light(120, 72, 107, 42, RGB_TEAL, 5);
    if (!blit_png_file(99, 51, 42, 42, "/opt/luadraws/appscommon/asset/pairing/connectHub.png"))
        fb_draw_cog(120, 72, RGB_TEAL);
    ui_label(10, 94, 220, 42, tr(STR_REMOTE_NOT_PAIRED), ui_display_font(), RGB_WHITE, true);
    ui_label(10, 136, 220, 25, tr(STR_CONNECT_WITH_HUB), &g_font_main, RGB_TEXT_MUTED, true);
    ui_label(10, 161, 220, 25, tr(STR_CONTROL_ACTS_DEVS), &g_font_main, RGB_TEXT_MUTED, true);
    bool pressed = ui_pressed(16, 190, FB_WIDTH - 32, 76);
    if (g_theme.glass_controls) ui_key(10, 201, FB_WIDTH - 20, 52, true, pressed);
    else ui_row(10, 201, FB_WIDTH - 20, 52, true, pressed, false);
    ui_label(22, 201, FB_WIDTH - 44, 52, tr(STR_PAIR_TO_HUB), &g_font_title, RGB_WHITE, true);
    /* The physical shortcut still works when the touch sensor does not. */
    ui_label(10, 264, 220, 50, tr(STR_HOLD_KEYS_TO_PAIR), &g_font_main, RGB_TEXT_MUTED, true);
}
