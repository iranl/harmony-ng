/* Icon/percentage share the same slot; other pixels and warning labels must not change. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_config.h"
static link_quality_t quality;
static int reads, icons, numeric_pixels, bx, by;
static bool timer_running;
static bool checking_power;
static int badge_ascii, badge_rtl, power_icons, power_values;
static const char *expected_mode;
static void check_badge(const char *text, bool rtl) {
    assert(!strcmp(text, tr(quality.state == LINK_NO_HUB ? STR_NO_HUB : STR_HUB_SILENT)));
    assert(rtl == remote_lang_is_rtl());
    if (rtl) badge_rtl++; else badge_ascii++;
}
void __real_fb_draw_text_aa(int, int, const char *, uint16_t, const font_aa_t *);
void __wrap_fb_draw_text_aa(int x, int y, const char *text, uint16_t color, const font_aa_t *font) {
    if (!checking_power && y == 18 && quality.state != LINK_OK && (color == RGB_RED || color == RGB_YELLOW)) {
        check_badge(text, remote_lang_is_rtl());
        header_layout_t l;
        header_layout(&l);
        assert(x >= l.link_x && x + fb_text_width_aa(text, font) <= FB_WIDTH && y + font->height <= UI_CONTENT_Y);
        assert(color == (quality.state == LINK_NO_HUB ? RGB_RED : RGB_YELLOW));
    }
    if (checking_power && expected_mode && !strcmp(text, expected_mode)) power_values++;
    __real_fb_draw_text_aa(x, y, text, color, font);
}
void __wrap_read_remote_battery(void) { reads++; }
void __wrap_link_quality(uint64_t now, link_quality_t *q) { (void)now; *q = quality; }
bool __wrap_ui_sleep_timer_running(void) { return timer_running; }
time_t __wrap_ui_wall_time(void) { return 1700000000; }
bool __wrap_blit_png_file(int x,int y,int w,int h,const char *p) {
    (void)x; (void)w; (void)h;
    if (checking_power && y >= SETTINGS_LIST_Y) {
        int row = (y - SETTINGS_LIST_Y) / 38;
        if (row == 4) { assert(strstr(p, "footermenu_sleeptimer.png")); power_icons++; }
        if (row == 5) { assert(strstr(p, "battery/level100.png")); power_icons++; }
    }
    return false;
}
void __real_fb_draw_rect(int,int,int,int,uint16_t);
void __wrap_fb_draw_rect(int x,int y,int w,int h,uint16_t c) {
    if (w==19 && h==9) { icons++;bx=x;by=y; }
    __real_fb_draw_rect(x,y,w,h,c);
}
void __real_fb_fill_rect(int,int,int,int,uint16_t);
void __wrap_fb_fill_rect(int x,int y,int w,int h,uint16_t c) {
    if (w==1 && h==1 && x>=bx && x<bx+21 && y>=by && y<by+9) numeric_pixels++;
    __real_fb_fill_rect(x,y,w,h,c);
}
void __real_fb_draw_text(int,int,const char*,uint16_t,uint16_t,int);
void __wrap_fb_draw_text(int x,int y,const char*s,uint16_t fg,uint16_t bg,int scale) {
    if (!checking_power) check_badge(s, false);
    __real_fb_draw_text(x,y,s,fg,bg,scale);
}
int main(void) {
    g_fb_mem=calloc(1,FB_SIZE);assert(g_fb_mem);g_fb_size=FB_SIZE;g_screen_on=true;g_rf_fd=-1;
    uint16_t *before=malloc(FB_SIZE);assert(before);
    const char *themes[]={"classic","light","dark","colourful"};
    const int levels[]={0,1,9,10,20,87,99,100,255};
    int cases=0;
    for(int theme=0;theme<4;theme++) {
        theme_load(themes[theme]);
        for(int size=0;size<3;size++) {
            theme_apply_font_size(size);
            for(int lang=0;lang<REMOTE_LANG_COUNT;lang++)
            for(int state=0;state<3;state++)
            for(int usb=0;usb<2;usb++)
            for(int timer=0;timer<2;timer++)
            for(int update=0;update<3;update++)
            for(int charging=0;charging<2;charging++)
            for(unsigned level=0;level<sizeof(levels)/sizeof(levels[0]);level++) {
                g_language=lang;quality.state=state==0?LINK_OK:state==1?LINK_NO_HUB:LINK_HUB_SILENT;
                quality.bars=4;strcpy(g_battery_info.powersource,usb?"usb":"battery");
                g_battery_info.charging=charging;g_battery_info.percent=levels[level];
                timer_running=timer;g_update_config_available=update==1;g_update_ota_available=update==2;
                strcpy(g_hub_ota_version,"99.0.0");
                header_layout_t icon,percent;
                g_battery_display=BATTERY_DISPLAY_ICON;header_layout(&icon);
                badge_ascii=badge_rtl=0;reads=icons=0;memset(g_backbuffer,0,FB_SIZE);render_header();assert(reads==1 && icons==1);
                assert(badge_ascii == (quality.state != LINK_OK && !remote_lang_is_rtl()));
                assert(badge_rtl == (quality.state != LINK_OK && remote_lang_is_rtl()));
                memcpy(before,g_backbuffer,FB_SIZE);
                g_battery_display=BATTERY_DISPLAY_PERCENT;header_layout(&percent);
                assert(icon.link_x==percent.link_x && icon.link_w==percent.link_w);
                assert(icon.link_w == 15); /* even the longest localised warning leaves the page title intact */
                reads=icons=numeric_pixels=0;memset(g_backbuffer,0,FB_SIZE);render_header();
                assert(reads==1 && icons==0 && numeric_pixels>0);
                for(int y=0;y<34;y++) for(int x=0;x<FB_WIDTH;x++)
                    if(x<bx || x>=bx+21 || y<by || y>=by+9)
                        assert(before[y*FB_WIDTH+x]==g_backbuffer[y*FB_WIDTH+x]);
                cases++;
            }
        }
    }
    static const char *expected[7][4] = {
        { "Battery Level", "Battery display", "Icon", "Percent" },
        { "Akkustand", "Batterieanzeige", "Symbol", "Prozent" },
        { "Niveau batterie", "Affichage pile", "Icone", "Pourcent" },
        { "Batterijniveau", "Batterijweergave", "Icoon", "Procent" },
        { "Nivel de bateria", "Vista bateria", "Icono", "Porcentaje" },
        { "Livello batteria", "Vista batteria", "Icona", "Percentuale" },
        { "רמת סוללה", "תצוגת סוללה", "סמל", "אחוזים" }
    };
    const remote_str_id_t ids[] = { STR_BATTERY_LEVEL, STR_BATTERY_DISPLAY, STR_BATTERY_ICON, STR_BATTERY_PERCENT };
    g_current_view = VIEW_SETTINGS;
    g_settings_subview = SETTINGS_VIEW_POWER;
    checking_power = true;
    for (int lang = 0; lang < REMOTE_LANG_COUNT; lang++) {
        g_language = lang;
        for (int i = 0; i < 4; i++) assert(!strcmp(tr(ids[i]), expected[lang][i]));
        for (int mode = 0; mode < BATTERY_DISPLAY_COUNT; mode++) {
            expected_mode = expected[lang][mode + 2];
            g_battery_display = mode;
            power_icons = power_values = reads = 0;
            render_settings_screen();
            assert(power_icons == 2 && power_values == 1 && reads == 1);
        }
    }
    checking_power = false;
    g_settings_subview=SETTINGS_VIEW_POWER;g_battery_display=0;
    for(int mode=1;mode<=BATTERY_DISPLAY_COUNT;mode++) {
        execute_settings_action(5);int expected=mode%BATTERY_DISPLAY_COUNT;
        assert(g_battery_display==expected);g_battery_display=-1;load_settings_conf();assert(g_battery_display==expected);
    }
    FILE *f=fopen(SETTINGS_CONFIG_FILE,"w");assert(f);fputs("battery_display=99\n",f);fclose(f);
    g_battery_display=0;load_settings_conf();assert(g_battery_display==0);
    assert(get_settings_sub_count()==6);
    for(int row=0;row<6;row++)assert(settings_item_at(SETTINGS_LIST_Y+row*38+10)==row);
    printf("PASS: %d icon/percentage pairs, identical pixels outside original battery slot; full warning text; one read; no simultaneous icon; seven-language translations, Power screen values/icons; setting cycle/persistence/range/geometry\n",cases);
    free(before);free(g_fb_mem);
}
