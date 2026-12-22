/* Real browser layout: title clearance, full viewport, selected font and touch
 * mapping at both ends of a long list, across font families and row styles. */
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_ui_scroll.h"
#include "remote/remote_fb.h"
#include "remote/remote_rf_sync.h"
static int commands_drawn;
static list_geom_t geometry;
void __real_fb_draw_text_aa(int,int,const char*,uint16_t,const font_aa_t*);
void __wrap_fb_draw_text_aa(int x,int y,const char *s,uint16_t c,const font_aa_t *f) {
    if (!strcmp(s,"Input")) {
        assert(f->height == fb_list_font(g_theme.flat_rows ? &g_font_title : &g_font_main)->height);
        assert(y >= geometry.y - geometry.row_pitch);
        commands_drawn++;
    }
    __real_fb_draw_text_aa(x,y,s,c,f);
}
bool __wrap_resolve_button_icon(const char *key,const char *label,char *p,size_t n) {
    (void)key;(void)label;(void)p;(void)n;return false;
}
int main(void) {
    g_fb_mem=calloc(1,FB_SIZE);g_fb_size=FB_SIZE;g_rf_fd=-1;
    g_key_hint_pending=false;
    g_rf_device_count=1;strcpy(g_rf_devices[0].name,"Hisense TV");
    for(int i=0;i<20;i++)store_rf_dev_cmd(0,i,"Input");
    assert(g_rf_dev_cmd_count==20);
    int cases=0;
    for(int family=0;family<TEXT_FONT_COUNT;family++)
    for(int language=0;language<REMOTE_LANG_COUNT;language++)
    for(int size=0;size<3;size++)
    for(int list=0;list<4;list++)
    for(int style=0;style<3;style++) {
        theme_load("classic");g_font_family=family;g_language=language;
        g_list_text_size=list;theme_apply_font_size(size);
        g_theme.flat_rows=style!=0;g_theme.footer_navigation=style==2;
        int bottom = g_theme.footer_navigation ? ui_content_bottom() : FB_HEIGHT - 6;
        g_current_view=VIEW_DEVICE_BROWSER;g_browse_dev=0;g_browse_sel=0;
        list_scroll_to(0);assert(list_geometry(&geometry));
        assert(geometry.y>=SETTINGS_HEADING_Y+g_font_title.height+4);
        assert(geometry.y+geometry.view_h==bottom);
        assert(ui_list_row_h()>=fb_list_font(g_theme.flat_rows?&g_font_title:&g_font_main)->height+4);
        assert(list_item_at(120,geometry.y-1)==-1);
        assert(list_item_at(120,geometry.y)==0);
        assert(list_item_at(120,bottom-1)==(geometry.view_h-1)/geometry.row_pitch);
        assert(list_item_at(120,bottom)==-1);
        memset(g_backbuffer,0,FB_SIZE);commands_drawn=0;remote_marquee_begin();
        render_device_browser_view();
        assert(commands_drawn==(geometry.view_h+geometry.row_pitch-1)/geometry.row_pitch);
        /* Touch dragging uses this same full viewport. */
        g_touch_enabled = 1;
        list_scroll_touch_down(120,geometry.y+150,100);
        assert(list_scroll_touch_move(120,geometry.y+90,200));
        assert(list_scroll_offset()==60);
        assert(list_scroll_touch_up(120,geometry.y+90,300));
        list_scroll_tick(10000);
        assert(list_scroll_offset()>=0 && list_scroll_offset()<=geometry.total_h-geometry.view_h);
        list_scroll_to(0);
        /* The bottom command can be revealed in full and tapped there. */
        g_browse_sel=19;list_scroll_reveal(1000);list_scroll_tick(10000);
        int offset=list_scroll_offset();
        assert(offset==geometry.total_h-geometry.view_h);
        int last_y=geometry.y+19*geometry.row_pitch-offset;
        assert(last_y>=geometry.y && last_y+ui_list_row_h()<=bottom);
        assert(list_item_at(120,last_y+ui_list_row_h()/2)==19);
        assert(list_item_at(120,bottom-1)==19);
        /* The device overview has no artificial heading reservation. */
        g_browse_dev=-1;list_scroll_to(0);assert(list_geometry(&geometry));
        assert(geometry.y == UI_CONTENT_Y);
        assert(geometry.view_h == geometry.rows * geometry.row_pitch - LIST_ROW_GAP);
        assert(geometry.y + geometry.view_h <= ui_content_bottom());
        cases++;
    }
    free(g_fb_mem);printf("PASS: %d browser layouts: title clearance, full viewport, font sizes, last-row reveal and touch boundaries\n",cases);
}
