#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_fb.h"
#include "remote/remote_ui.h"
#include "remote/remote_config.h"
static int observed;
void __wrap_fb_draw_text_aa(int x,int y,const char *s,uint16_t c,const font_aa_t *f) {
    assert(x>=0 && x+fb_text_width_aa(s,f)<=FB_WIDTH);
    assert(y>=0 && y+f->height<=FB_HEIGHT);
    if(y!=SETTINGS_HEADING_Y && (strstr(s,"Movie") || strstr(s,"מצב"))) { assert(c==fb_list_color(false) || c==fb_list_color(true)); observed++; }
}
int main(void) {
    g_fb_mem=calloc(1,FB_SIZE);g_fb_size=FB_SIZE;g_rf_fd=-1;
    g_settings_subview=SETTINGS_VIEW_TEXT;
    for(int global=0;global<3;global++) {
    g_font_size=global; theme_apply_font_size(global);
    for(int lang=0;lang<REMOTE_LANG_COUNT;lang++) {
        g_language=lang;
        for(int size=0;size<4;size++) for(int color=0;color<9;color++) {
            g_list_text_size=size;g_list_text_color=color;
            const font_aa_t *f=fb_list_font();assert(f->height<=LIST_ROW_H);
            render_settings_screen();
            save_settings_conf();g_list_text_size=-1;g_list_text_color=-1;
            load_settings_conf();assert(g_list_text_size==size && g_list_text_color==color);
        }
    }
    }
    assert(observed==3*7*4*9);
    g_font_size=0;theme_apply_font_size(0);
    g_has_hub_config=true;g_rf_button_count=2;strcpy(g_active_activity_id,"1");
    const char *names[]={"Movie Volume Volume Volume", "מצב סרט עם תווית ארוכה מאוד"};
    g_rf_device_count=2;g_rf_dev_cmd_count=2;
    for(int i=0;i<2;i++) {
        strcpy(g_rf_buttons[i].context_id,"1");g_rf_buttons[i].context_type=RF_CTYPE_SCREEN_BTN;
        rf_label_copy(g_rf_buttons[i].label,sizeof(g_rf_buttons[i].label),names[i]);
        snprintf(g_rf_devices[i].name,sizeof(g_rf_devices[i].name),"%s",names[i]);
        snprintf(g_rf_dev_cmds[i].name,sizeof(g_rf_dev_cmds[i].name),"%s",names[i]);
        g_rf_dev_cmds[i].dev_idx=0;
    }
    for(int size=0;size<4;size++) for(int color=0;color<9;color++) {
        g_list_text_size=size;g_list_text_color=color;
        g_current_view=VIEW_DEVICES;render_devices_screen();
        g_current_view=VIEW_DEVICE_BROWSER;g_browse_dev=-1;render_device_browser_view();
        g_browse_dev=0;render_device_browser_view();
    }
    g_current_view=VIEW_SETTINGS;
    g_settings_subview=SETTINGS_VIEW_TEXT;
    for(int row=0;row<5;row++) assert(settings_item_at(SETTINGS_LIST_Y+row*41+10)==row);
    assert(settings_item_at(SETTINGS_LIST_Y+5*41+15)==-1);
    g_settings_subview=SETTINGS_VIEW_TEXT;g_list_text_size=3;g_list_text_color=8;
    execute_settings_action(0);assert(g_list_text_size==0);
    execute_settings_action(1);assert(g_list_text_color==0);
    g_list_text_size=3;g_list_text_color=7;execute_settings_action(3);
    assert(g_list_text_size==0 && g_list_text_color==0);
    execute_settings_action(4);assert(g_settings_subview==SETTINGS_VIEW_DISPLAY && g_selected_sub_item==5);
    execute_settings_action(5);assert(g_settings_subview==SETTINGS_VIEW_TEXT);
    FILE *f=fopen(SETTINGS_CONFIG_FILE,"w");assert(f);fputs("list_text_size=99\nlist_text_color=-2\n",f);fclose(f);
    load_settings_conf();assert(g_list_text_size==0 && g_list_text_color==0);
    free(g_fb_mem);puts("PASS: appearance 756 combinations, persistence, range checks, tap geometry and reset");
}
