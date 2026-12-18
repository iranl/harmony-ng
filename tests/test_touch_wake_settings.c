#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_config.h"
#include "remote/remote_ui.h"
int main(void) {
    assert(!g_touch_wake_only);
    FILE *f = fopen(SETTINGS_CONFIG_FILE, "w"); assert(f);
    fputs("touch=1\n", f); fclose(f);
    load_settings_conf(); assert(!g_touch_wake_only);
    g_settings_subview = SETTINGS_VIEW_TOUCH;
    assert(get_settings_sub_count() == 7);
    execute_settings_action(6); assert(g_touch_wake_only);
    g_touch_wake_only = false;
    load_settings_conf(); assert(g_touch_wake_only);
    execute_settings_action(6); assert(!g_touch_wake_only);
    g_touch_wake_only = true;
    load_settings_conf(); assert(!g_touch_wake_only);
    for (int lang = 0; lang < REMOTE_LANG_COUNT; lang++) {
        assert(strlen(tr_lang(STR_TOUCH_WAKE_ONLY, lang)) > 0);
        assert(strcmp(tr_lang(STR_TOUCH_WAKE_ONLY, lang), tr_lang(STR_HOME_KEY, lang)));
    }
    puts("PASS: opt-in default, Touch menu, persistence, seven translations");
}
