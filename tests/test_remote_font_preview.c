/* Font-family selection, original theme defaults, persistence, live preview and
 * the seven-language layout. Run with the packaged USB font assets installed
 * under the mocked /data directory; Hebrew rendering uses the real USB banks. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_config.h"
#include "remote/remote_theme.h"
#include "remote/remote_rf.h"
#include "remote/remote_rf_sync.h"

static uint16_t scratch[FB_WIDTH * FB_HEIGHT], previous[FB_WIDTH * FB_HEIGHT], hebrew[2][FB_WIDTH * FB_HEIGHT];
static int sample_calls, sample_height, sample_color;
static bool preview_drawing, in_window;
static void record(const char *s, int y, uint16_t color, const font_aa_t *font) {
    if (s && !strcmp(s, tr(STR_TEXT_SAMPLE))) {
        assert(y == 279 && y + font->height <= 316);
        sample_calls++; sample_height = font->height; sample_color = color;
    }
}
void __real_fb_draw_text_aa(int,int,const char *,uint16_t,const font_aa_t *);
void __wrap_fb_draw_text_aa(int x,int y,const char *s,uint16_t c,const font_aa_t *f) {
    if(preview_drawing && !in_window) {
        assert(x>=0 && x+fb_text_width_aa(s,f)<=FB_WIDTH);
        assert(y>=0 && y+f->height<=FB_HEIGHT);
    }
    record(s,y,c,f); __real_fb_draw_text_aa(x,y,s,c,f);
}
void __real_fb_draw_text_aa_window(int,int,const char *,uint16_t,const font_aa_t *,int,int);
void __wrap_fb_draw_text_aa_window(int x,int y,const char *s,uint16_t c,const font_aa_t *f,int l,int r) {
    assert(l >= 0 && r <= FB_WIDTH && l < r);
    record(s,y,c,f); in_window=true;__real_fb_draw_text_aa_window(x,y,s,c,f,l,r);in_window=false;
}
static void render_preview(int row) {
    g_selected_sub_item = row; sample_calls = 0;
    memset(g_backbuffer,0,FB_SIZE); fb_clip_reset(); remote_marquee_begin();preview_drawing=true;render_settings_screen();preview_drawing=false;
    assert(sample_calls > 0);
    assert(sample_height == (row == 0 ? g_font_main.height : fb_list_font(g_theme.flat_rows ? &g_font_title : &g_font_main)->height));
    assert(sample_color == (row == 0 ? RGB_WHITE : fb_list_color(g_theme.flat_rows ? 0x18e3 : RGB_WHITE)));
    assert(g_current_view == VIEW_SETTINGS && g_settings_subview == SETTINGS_VIEW_TEXT_APPEARANCE);
    for (int i=0;i<5;i++) assert(settings_item_at(66+i*36+16)==i);
    for (int y=252;y<320;y++) assert(settings_item_at(y)==-1);
    assert(g_backbuffer[310*FB_WIDTH+10] == (row != 0 && g_theme.flat_rows ? 0xef7d : RGB_CARD));
}
static void hebrew_frame(uint16_t *out) {
    memset(g_backbuffer,0,FB_SIZE); fb_clip_reset();
    fb_draw_text_aa(0,20,"אבגדהוזחטיכלמנסעפצקרשת",0xffff,&g_font_main);
    memcpy(out,g_backbuffer,FB_SIZE);
}
/* Simulate an RF writer after input has retained a font pointer. The input
 * reader may finish after a swap; the old allocation must remain valid. */
static void *swap_fonts(void *unused) {
    (void)unused;
    pthread_mutex_lock(&g_render_mutex);
    for (int i=0;i<20;i++) {
        g_language=i%2 ? REMOTE_LANG_HE : REMOTE_LANG_EN;
        g_font_family=TEXT_FONT_AUTO;
        theme_load(i%2 ? "classic" : "light");
        theme_apply_font_size(i%3);
    }
    pthread_mutex_unlock(&g_render_mutex);
    return NULL;
}

int main(void) {
    g_fb_mem=calloc(1,FB_SIZE);g_fb_size=FB_SIZE;g_rf_fd=-1;
    g_screen_on=true;g_key_hint_pending=false;g_current_view=VIEW_SETTINGS;
    g_settings_subview=SETTINGS_VIEW_TEXT_APPEARANCE;
    assert(g_font_family==TEXT_FONT_AUTO);
    /* First use without USB assets must report the fallback. Later removal
     * does not invalidate published fonts; files refresh at process restart. */
    assert(rename("/data/remote_font_inter_main.faa", "/data/remote_font_inter_main.hidden")==0);
    g_font_family=TEXT_FONT_INTER;theme_apply_font_size(0);
    assert(!theme_font_family_loaded());
    assert(rename("/data/remote_font_inter_main.hidden", "/data/remote_font_inter_main.faa")==0);
    g_font_family=TEXT_FONT_AUTO;theme_apply_font_size(0);
    g_language=REMOTE_LANG_EN;theme_load("light");
    assert(!strcmp(g_theme.name,"light"));
    assert(g_theme.font_main==g_theme.font_main_base);
    const font_aa_t *original=g_theme.font_main_base;
    theme_palette_t palette=g_theme.pal;
    for (int lang=0;lang<REMOTE_LANG_HE;lang++) {
        g_language=lang;theme_apply_font_size(0);assert(g_theme.font_main==original);
    }
    g_language=REMOTE_LANG_HE;theme_apply_font_size(0);
    assert(theme_font_family_loaded() && theme_text_base()!=original);
    /* Drawing a bold glyph must not load the optional bank. Applying the
     * setting explicitly prepares it before any draw/measure call. */
    assert(!fb_text_bold_available());
    g_list_text_bold=1;hebrew_frame(scratch);
    assert(!fb_text_bold_available());
    fb_prepare_text_weight();assert(fb_text_bold_available());
    for(int bold=0;bold<2;bold++){g_list_text_bold=bold;fb_prepare_text_weight();hebrew_frame(hebrew[bold]);}
    g_list_text_bold=0;
    g_language=REMOTE_LANG_EN;theme_apply_font_size(0);assert(g_theme.font_main==original);
    g_font_family=TEXT_FONT_CLASSIC;theme_apply_font_size(0);
    assert(g_theme.font_main!=original && g_theme.font_main->height==g_font_main_classic.height);
    assert(!memcmp(g_theme.font_main->alpha_data,g_font_main_classic.alpha_data,512));
    memset(g_backbuffer,0,FB_SIZE);fb_draw_text_aa(0,20,"Font 123",0xffff,&g_font_main);memcpy(previous,g_backbuffer,FB_SIZE);
    for (int family=TEXT_FONT_INTER;family<TEXT_FONT_COUNT;family++) {
        g_font_family=family;theme_apply_font_size(0);assert(theme_font_family_loaded());
        memset(g_backbuffer,0,FB_SIZE);fb_draw_text_aa(0,20,"Font 123",0xffff,&g_font_main);
        assert(memcmp(previous,g_backbuffer,FB_SIZE));
        memcpy(previous,g_backbuffer,FB_SIZE);
        for (int bold=0;bold<2;bold++) {g_list_text_bold=bold;fb_prepare_text_weight();hebrew_frame(scratch);assert(!memcmp(scratch,hebrew[bold],FB_SIZE));}
        g_list_text_bold=0;
        assert(!memcmp(&palette,&g_theme.pal,sizeof(palette)));
    }
    /* Real save order puts theme before family and list size. A cold reload must
     * select the requested family before building the 13-px list cache. */
    g_font_family=TEXT_FONT_INTER;g_list_text_size=1;g_list_text_color=4;g_list_text_bold=1;
    theme_apply_font_size(0);save_settings_conf();
    g_font_family=TEXT_FONT_CLASSIC;g_list_text_size=0;g_list_text_color=0;g_list_text_bold=0;theme_load("classic");
    load_settings_conf();
    assert(g_font_family==TEXT_FONT_INTER && g_list_text_bold==1 && g_list_text_color==4);
    assert(fb_list_font(&g_font_main)->height==13 && theme_font_family_loaded());
    /* Family and weight are independent controls; every action repaints here. */
    int family=g_font_family;g_screen_dirty=false;execute_settings_action(4);
    assert(g_font_family==family && !g_list_text_bold && g_screen_dirty);
    execute_settings_action(3);assert(g_font_family==TEXT_FONT_HEBREW && !g_list_text_bold);
    int renders=0;
    for(int lang=0;lang<REMOTE_LANG_COUNT;lang++) for(int family=0;family<TEXT_FONT_COUNT;family++) {
        g_language=lang;g_font_family=family;
        for(int size=0;size<3;size++) for(int bold=0;bold<2;bold++) {
            g_font_size=size;g_list_text_bold=bold;theme_apply_font_size(size);
            assert(theme_font_family_loaded());
            for(int ls=0;ls<4;ls++) {
                g_list_text_size=ls;theme_apply_list_text_size();
                for(int flat=0;flat<2;flat++) { g_theme.flat_rows=flat;
                    for(int row=0;row<5;row++) {render_preview(row);renders++;}
                }
            }
        }
    }
    /* Capture actual framebuffer previews for visual inspection. */
    const char *dir=getenv("PREVIEW_CAPTURE_DIR");
    if(dir) for(int he=0;he<2;he++) {
        g_language=he?REMOTE_LANG_HE:REMOTE_LANG_EN;g_font_family=he?TEXT_FONT_AUTO:TEXT_FONT_INTER;
        g_theme.flat_rows=he;g_font_size=2;g_list_text_bold=0;g_list_text_size=3;g_list_text_color=6;theme_apply_font_size(2);render_preview(2);
        char path[512];snprintf(path,sizeof(path),"%s/%s.rgb565",dir,he?"he":"en");
        FILE *image=fopen(path,"wb");assert(image);assert(fwrite(g_backbuffer,1,FB_SIZE,image)==FB_SIZE);fclose(image);
    }
    for(int color=0;color<9;color++) {
        g_list_text_color=color;render_preview(2);
        g_screen_dirty=false;execute_settings_action(2);
        assert(g_list_text_color==(color+1)%9 && g_screen_dirty);render_preview(2);
    }
    g_language=REMOTE_LANG_EN;g_font_family=TEXT_FONT_AUTO;theme_apply_font_size(0);
    /* Language changes through the normal local action select Hebrew then
     * restore the original theme without changing the stored Auto preference. */
    g_settings_subview=SETTINGS_VIEW_ACTIVITIES;g_language=REMOTE_LANG_IT;
    execute_settings_action(1);assert(g_language==REMOTE_LANG_HE && g_font_family==TEXT_FONT_AUTO);
    assert(theme_font_family_loaded() && theme_text_base()!=g_theme.font_main_base);
    execute_settings_action(1);assert(g_language==REMOTE_LANG_EN && theme_text_base()==g_theme.font_main_base);
    rf_frame_t frame={0};frame.msg_type=RF_MSG_SETTINGS_PUSH;
    frame.payload[0]=3;frame.payload[1]=1;frame.payload[4]=10;frame.payload[9]=2;
    frame.payload[20]=REMOTE_LANG_HE;handle_hub_frame_remote(&frame);
    assert(g_language==REMOTE_LANG_HE && theme_font_family_loaded() && theme_text_base()!=g_theme.font_main_base);
    frame.payload[20]=REMOTE_LANG_FR;handle_hub_frame_remote(&frame);
    assert(g_language==REMOTE_LANG_FR && theme_text_base()==g_theme.font_main_base);
    /* Keep both family and scaled pointers across worker swaps. */
    g_font_family=TEXT_FONT_INTER;g_list_text_size=1;theme_apply_font_size(2);
    const font_aa_t *held_base=theme_text_base(), *held_list=fb_list_font(&g_font_main);
    int held_width=fb_text_width_aa("Retained font",held_list);
    unsigned char held_pixel=held_base->alpha_data[0];
    pthread_t writer;assert(pthread_create(&writer,NULL,swap_fonts,NULL)==0);
    assert(pthread_join(writer,NULL)==0);
    assert(held_base->alpha_data[0]==held_pixel);
    assert(fb_text_width_aa("Retained font",held_list)==held_width);
    g_font_family=TEXT_FONT_INTER;theme_apply_font_size(2);
    assert(theme_text_base()==held_base && fb_list_font(&g_font_main)==held_list);
    /* A missing USB face must fall back to the theme instead of mixing roles. */
    g_font_family=TEXT_FONT_CLASSIC;theme_apply_font_size(0);
    assert(rename("/data/remote_font_inter_main.faa","/data/remote_font_inter_main.hidden")==0);
    g_font_family=TEXT_FONT_INTER;theme_apply_font_size(0);assert(theme_font_family_loaded());
    assert(g_theme.font_main!=g_theme.font_main_base);
    assert(rename("/data/remote_font_inter_main.hidden","/data/remote_font_inter_main.faa")==0);
    g_font_family=TEXT_FONT_CLASSIC;theme_apply_font_size(0);
    g_font_family=TEXT_FONT_INTER;theme_apply_font_size(0);assert(theme_font_family_loaded());
    FILE *f=fopen(SETTINGS_CONFIG_FILE,"w");assert(f);fputs("font_family=99\n",f);fclose(f);
    load_settings_conf();assert(g_font_family==TEXT_FONT_AUTO);
    free(g_fb_mem);
    printf("PASS: %d live preview renders, 7 languages/4 families/3 sizes/2 weights/2 row styles; Hebrew glyphs unchanged, original Auto, persistence, independent controls and touch geometry\n",renders);
}
