#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_config.h"
#include "remote/remote_theme.h"
#include "remote/remote_ui_scroll.h"
#include "remote/remote_rf_sync.h"
static uint64_t now = 10000;
uint64_t __wrap_get_monotonic_ms(void) { return now; }
static int visual_calls;
size_t __real_fb_text_visual(const char *,uint32_t *,size_t);
size_t __wrap_fb_text_visual(const char *t,uint32_t *v,size_t n) {
    visual_calls++; return __real_fb_text_visual(t,v,n);
}
static uint16_t background[FB_WIDTH*FB_HEIGHT], expected[FB_WIDTH*FB_HEIGHT], actual[FB_WIDTH*FB_HEIGHT];
static const char *texts[] = {"A long scrolling label with 0123456789", "בדיקת גלילה ארוכה בעברית 123 ABC"};
static void reference(const char *text, const font_aa_t *font, bool rtl, uint64_t start) {
    memcpy(g_backbuffer,background,sizeof(background));
    fb_clip_rows(8,112);
    int tw=fb_text_width_aa(text,font), off=(int)(((now-start)*24/1000)%(tw+32));
    for(int row=0;row<2;row++) {
        int x=row?95:12, y=row?92:-2, w=row?78:100;
        int pen=rtl?x+w-tw+off:x-off;
        for(int copy=0;copy<2;copy++) {
            int at=pen+(copy?(rtl?-(tw+32):tw+32):0);
            if(at<x+w && at+tw>x) fb_draw_text_aa_window(at,y,text,RGB_CYAN,font,x,x+w);
        }
    }
    fb_clip_reset();
}
static void initial(const char *text,const font_aa_t *font,bool rtl) {
    memcpy(g_backbuffer,background,sizeof(background));
    fb_clip_rows(8,112); remote_marquee_begin();
    assert(remote_marquee_draw(12,-2,100,text,RGB_CYAN,font,rtl));
    assert(remote_marquee_draw(95,92,78,text,RGB_CYAN,font,rtl));
    remote_marquee_finish();fb_clip_reset();
}
int main(void) {
    g_fb_mem=calloc(1,FB_SIZE);g_fb_size=FB_SIZE;g_rf_fd=-1;
    g_screen_on=true;g_current_view=VIEW_DEVICE_BROWSER;g_browse_dev=0;
    g_key_hint_pending=false;g_notice_until_ms=0;
    for(int i=0;i<FB_WIDTH*FB_HEIGHT;i++)background[i]=(uint16_t)(i*73+i/240);
    unsigned frames=0;
    for(int rtl=0;rtl<2;rtl++)for(int bold=0;bold<2;bold++)for(int size=0;size<3;size++) {
        g_list_text_bold=bold;theme_load("classic");theme_apply_font_size(size);
        const font_aa_t *font=&g_font_main;
        s_last_blank_time_ms++; now+=10000;uint64_t start=now;
        initial(texts[rtl],font,rtl);
        int tw=fb_text_width_aa(texts[rtl],font);
        for(int step=0;step<2*(tw+32);step+=3) {
            now=start+((uint64_t)step*1000+23)/24;
            int before=visual_calls;
            assert(remote_marquee_redraw(now));
            assert(visual_calls==before); /* cached visual order: no new bidi request */
            memcpy(actual,g_backbuffer,sizeof(actual));
            reference(texts[rtl],font,rtl,start);
            assert(!memcmp(actual,g_backbuffer,sizeof(actual)));
            memcpy(g_backbuffer,actual,sizeof(actual));frames++;
        }
        g_screen_dirty=true;assert(!render_marquee_screen(now));assert(g_screen_dirty);
        g_screen_dirty=false;assert(render_marquee_screen(now));
        g_touch_is_down=true;assert(!remote_marquee_redraw(now));g_touch_is_down=false;
        g_menu_open=true;assert(!remote_marquee_redraw(now));g_menu_open=false;
        g_notice_until_ms=now+100;assert(!remote_marquee_redraw(now));g_notice_until_ms=0;
        g_screen_on=false;assert(!remote_marquee_redraw(now));g_screen_on=true;
        g_list_text_bold=!bold;assert(!remote_marquee_redraw(now));g_list_text_bold=bold;
        s_last_blank_time_ms++;assert(!remote_marquee_redraw(now));
    }
    /* A later widget covering captured pixels prevents use of stale backgrounds. */
    g_list_text_bold=0;theme_load("classic");now+=10000;s_last_blank_time_ms++;
    memcpy(g_backbuffer,background,sizeof(background));remote_marquee_begin();
    assert(remote_marquee_draw(20,50,80,texts[0],RGB_CYAN,&g_font_main,false));
    g_backbuffer[55*FB_WIDTH+25]^=0xffff;remote_marquee_finish();
    assert(!remote_marquee_redraw(now+42));
    /* Overlapping labels also fall back to a complete frame. */
    remote_marquee_begin();
    assert(remote_marquee_draw(20,50,80,texts[0],RGB_CYAN,&g_font_main,false));
    assert(remote_marquee_draw(25,50,80,texts[0],RGB_CYAN,&g_font_main,false));
    remote_marquee_finish();assert(!remote_marquee_redraw(now+42));
    /* Real views: the cache must be usable, and the normal renderer is the oracle. */
    g_rf_device_count=1;strcpy(g_rf_devices[0].name,"Receiver");
    for(int i=0;i<6;i++)store_rf_dev_cmd(0,i,"WWWWWWWWWWWWWWWWWWWWW");
    unsigned real_frames=0;
    for(int flat=0;flat<2;flat++)for(int lang=0;lang<REMOTE_LANG_COUNT;lang++) {
        g_language=lang;g_font_size=2;g_list_text_size=3;theme_load("classic");theme_apply_font_size(2);
        g_theme.flat_rows=flat;g_has_hub_config=true;g_current_view=VIEW_DEVICE_BROWSER;
        g_browse_dev=0;g_browse_sel=0;list_scroll_to(0);s_last_blank_time_ms++;now+=10000;
        render_frame();
        for(int frame=0;frame<8;frame++) {
            now+=42;assert(remote_marquee_tick(now));assert(remote_marquee_redraw(now));
            memcpy(actual,g_backbuffer,sizeof(actual));render_frame();
            assert(!memcmp(actual,g_backbuffer,sizeof(actual)));real_frames++;
        }
        g_current_view=VIEW_SETTINGS;g_settings_subview=SETTINGS_VIEW_DISPLAY;g_selected_sub_item=0;
        s_last_blank_time_ms++;now+=10000;render_frame();
        for(int frame=0;frame<8;frame++) {
            now+=42;
            if(!remote_marquee_tick(now))break;
            assert(remote_marquee_redraw(now));memcpy(actual,g_backbuffer,sizeof(actual));
            render_frame();assert(!memcmp(actual,g_backbuffer,sizeof(actual)));real_frames++;
        }
    }
    /* Host CPU timing is diagnostic only, not a substitute for the 950 measurement. */
    g_current_view=VIEW_DEVICE_BROWSER;g_browse_dev=0;list_scroll_to(0);render_frame();
    clock_t begin=clock();
    for(int i=0;i<300;i++){now+=42;render_frame();}
    double full_ms=1000.0*(clock()-begin)/CLOCKS_PER_SEC;
    begin=clock();
    for(int i=0;i<300;i++){now+=42;assert(remote_marquee_redraw(now));}
    double fast_ms=1000.0*(clock()-begin)/CLOCKS_PER_SEC;
    printf("HOST_CPU_ONLY: 300 full frames %.2f ms; partial frames %.2f ms (%.2fx); real-frame comparisons %u\n",full_ms,fast_ms,full_ms/fast_ms,real_frames);
    printf("PASS: %u fast frames match reference pixel-for-pixel; LTR/RTL, bold, sizes, clipped patterned backgrounds, loops, dirty/input/overlay/wake guards, overlap rejection; no reshaping on fast steps\n",frames);
    free(g_fb_mem);return 0;
}
