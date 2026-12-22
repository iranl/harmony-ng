#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
static int seen_he,seen_en,seen_arrow,seen_long,with_icon,icon_seen;
void __wrap_fb_draw_text_aa(int x,int y,const char *text,uint16_t color,const font_aa_t *font) {
    (void)y;(void)color;
    int w=fb_text_width_aa(text,font);
    if(!strcmp(text,"מצב סרט סאונד")){ assert(x+w==(with_icon?FB_WIDTH-48:FB_WIDTH-22));seen_he++; }
    if(!strcmp(text,"Toggle Leds")){ assert(x==18);seen_en++; }
    if(!strcmp(text,"<")){ assert(x==16);seen_arrow++; }
    if(strstr(text,"...")){assert(x>=18 && x+w<=FB_WIDTH-22);seen_long++;}
}
bool __wrap_resolve_button_icon(const char *key,const char *label,char *path,size_t size) {
    (void)key;
    if(with_icon && !strcmp(label,"מצב סרט סאונד")){snprintf(path,size,"/fake.png");return true;}
    return false;
}
int __wrap_blit_png_file(int x,int y,int w,int h,const char *path){
    (void)y;(void)w;(void)h;(void)path;assert(x==FB_WIDTH-42);icon_seen++;return 1;
}
int main(void){
    g_fb_size=FB_SIZE;g_fb_mem=calloc(1,FB_SIZE);assert(g_fb_mem);
    g_physical_nav_enabled=true; /* directional marker only during key navigation */
    g_has_hub_config=true;g_rf_button_count=3;g_current_view=VIEW_DEVICES;g_selected_device_cmd=1;
    strcpy(g_active_activity_id,"1");
    const char *names[]={"Toggle Leds","מצב סרט סאונד","כפתור עם כיתוב ארוך מאוד לבדיקת תצוגה"};
    for(int i=0;i<3;i++){
        strcpy(g_rf_buttons[i].context_id,"1");g_rf_buttons[i].context_type=1;
        rf_label_copy(g_rf_buttons[i].label,sizeof(g_rf_buttons[i].label),names[i]);
    }
    render_devices_screen();
    assert(seen_he==1 && seen_en==1 && seen_arrow==1 && seen_long==1);
    with_icon=1; render_devices_screen(); assert(icon_seen==1);
    free(g_fb_mem);puts("PASS: Hebrew right aligned, English left aligned, arrow mirrored, long label fits");
}
