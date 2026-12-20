#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "remote/remote_state.h"
#include "remote/remote_power.h"
#include "remote/remote_input.h"
#include "remote/remote_config.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
int main(void) {
    g_rf_fd = -1;
    assert(g_key_screen_wake);
    g_key_screen_wake = false;
    g_current_view = VIEW_ACTIVITIES; g_touch_enabled = true; g_physical_nav_enabled = false;
    for (int code = 1; code < 768; code++) {
        bool cap = code == 102 || code == 364 || !linux_to_harmony_rf_key(code);
        g_screen_on = false;
        bool pending = remote_key_prepare_input(code, 1, false);
        assert(pending == cap && !g_screen_on);
        pending = remote_key_prepare_input(code, 2, pending);
        assert(pending == cap && !g_screen_on);
        pending = remote_key_prepare_input(code, 0, pending);
        assert(pending == cap && !g_screen_on);
        assert(g_suspend_hold_until_ms > 0);
    }
    g_current_view = VIEW_SETTINGS;
    assert(remote_key_prepare_input(78, 1, false));
    assert(remote_key_prepare_input(158, 1, false));
    assert(!remote_key_prepare_input(115, 1, false)); /* volume still goes to RF */
    g_current_view = VIEW_ACTIVITIES; g_physical_nav_enabled = true;
    assert(remote_key_lights_screen(78));
    g_physical_nav_enabled = false; g_menu_open = true;
    assert(remote_key_lights_screen(103)); g_menu_open = false;
    g_act_trigger_count = 1;
    g_act_triggers[0].rf_key_code = linux_to_harmony_rf_key(115);
    g_act_triggers[0].atype = 0x02;
    assert(remote_key_prepare_input(115, 1, false));
    g_act_trigger_count = 0;
    assert(!remote_key_prepare_input(115, 1, false));
    assert(!remote_resume_lights_screen("key"));
    assert(!remote_resume_lights_screen("alarm"));
    assert(remote_resume_lights_screen("touch"));
    assert(remote_resume_lights_screen("lowbatt"));
    assert(remote_resume_lights_screen("none"));
    g_key_screen_wake = true;
    assert(remote_resume_lights_screen("key"));
    assert(!remote_resume_lights_screen("alarm"));
    for (int code = 1; code < 768; code++) {
        g_screen_on = false;
        assert(remote_key_prepare_input(code, 1, false));
        assert(!g_screen_on); /* deferred until after key delivery */
    }
    g_screen_on = true;
    assert(!remote_key_prepare_input(115, 1, false));
    assert(g_screen_on);
    g_settings_subview = SETTINGS_VIEW_POWER;
    execute_settings_action(6); assert(!g_key_screen_wake);
    g_key_screen_wake = true; load_settings_conf(); assert(!g_key_screen_wake);
    execute_settings_action(6); assert(g_key_screen_wake);
    g_key_screen_wake = false; load_settings_conf(); assert(g_key_screen_wake);
    assert(get_settings_sub_count() == 7);
    for (int row = 0; row < 7; row++) assert(settings_item_at(SETTINGS_LIST_Y + row * 33 + 10) == row);
    FILE *f = fopen(SETTINGS_CONFIG_FILE, "w"); assert(f);
    fputs("key_screen_wake=9\n",f); fclose(f);
    load_settings_conf(); assert(g_key_screen_wake);
    puts("PASS: 767 physical key codes x press/repeat/release, Activities/Devices exceptions, screen already on, option on, deep-sleep wake reasons, menu/persistence/geometry");
}
