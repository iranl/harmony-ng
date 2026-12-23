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
static int reads, titles;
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
    if (!checking_power) {
        header_layout_t l;
        header_layout(&l);
        int w = fb_text_width_aa(text, font);
        if (quality.state != LINK_OK && y == 18) {
            check_badge(text, remote_lang_is_rtl());
            assert(x == l.badge_x && w == l.badge_w && x >= 30 && y + font->height <= UI_CONTENT_Y);
            assert(abs(2 * x + w - (2 * l.link_x + l.link_w)) <= 1);
            if (quality.state == LINK_NO_HUB)
                assert(color == RGB_RED || color == fb_mix(RGB_RED, RGB_WHITE, 9));
            else assert(color == RGB_YELLOW);
        } else if (x < FB_WIDTH / 2) {
            titles++;
            assert(w > 0 && abs(2 * x + w - FB_WIDTH) <= 1);
            assert(y >= 0 && y + font->height <= page_dots_y(true));
            assert(x >= l.link_x + l.link_w + 4 && x + w <= l.battery_x - 4);
            if (l.badge_x >= 0 && y + font->height > 18) assert(x >= l.badge_x + l.badge_w + 3);
        } else {
            assert(x >= l.battery_x + 21 && x + w <= FB_WIDTH && y == l.clock_y);
        }
    }
    if (checking_power && expected_mode && !strcmp(text, expected_mode)) power_values++;
    __real_fb_draw_text_aa(x, y, text, color, font);
}
void __wrap_read_remote_battery(void) { reads++; }
void __wrap_link_quality(uint64_t now, link_quality_t *q) { (void)now; *q = quality; }
bool __wrap_ui_sleep_timer_running(void) { return timer_running; }
time_t __wrap_ui_wall_time(void) { return 1700000000; }
bool __wrap_blit_png_file(int x,int y,int w,int h,const char *p) {
    (void)x; (void)w;
    if (checking_power && y >= SETTINGS_LIST_Y) {
        int row = settings_item_at(120, y + h / 2);
        if (row == SETTINGS_POWER_STANDBY) { assert(strstr(p, "footermenu_sleeptimer.png")); power_icons++; }
        if (row == SETTINGS_POWER_BATTERY_DISPLAY) { assert(strstr(p, "battery/level100.png")); power_icons++; }
    }
    return false;
}
static void check_layout(const header_layout_t *l, bool usb, bool timer, bool update) {
    assert(l->link_x >= HDR_GEAR_W && l->link_w == 15);
    assert(l->battery_x > FB_WIDTH / 2 && l->battery_x + 21 < FB_WIDTH);
    assert((l->usb_x >= 0) == usb && (l->sleep_x >= 0) == timer && (l->update_x >= 0) == update);
    assert(l->clock_y == (usb || timer || update ? 2 : 9));
    int end = l->battery_x - 4;
    const int extra[] = { l->usb_x, l->sleep_x, l->update_x };
    for (int i = 0; i < 3; i++) {
        if (extra[i] < 0) continue;
        assert(extra[i] >= end && extra[i] + 15 <= FB_WIDTH);
        end = extra[i] + 15 + 4;
    }
    for (int pages = 2; pages <= 6; pages++) {
        int x = page_dots_x(l, pages);
        assert(x > l->link_x + l->link_w && x >= l->badge_x + l->badge_w + 3);
        assert(FB_WIDTH - x <= l->battery_x - 3);
    }
}

int main(void) {
    g_fb_mem=calloc(1,FB_SIZE);assert(g_fb_mem);g_fb_size=FB_SIZE;g_screen_on=true;g_rf_fd=-1;
    uint16_t *before=malloc(FB_SIZE);assert(before);
    const char *themes[]={"classic","light","dark","colourful","aurora","dusk","tide"};
    const int levels[]={0,1,9,10,20,87,99,100,255};
    g_current_view = VIEW_SETTINGS;
    /* The footer puts the bars on the left. A glass title needs the space between
       the bars and battery, like the other centred titles checked by the wrapper. */
    theme_load("classic");
    g_theme.footer_navigation = true;
    g_theme.glass_rows = true;
    g_current_view = VIEW_ACTIVITIES;
    quality.state = LINK_OK;
    render_header();
    assert(titles == 1);
    g_current_view = VIEW_SETTINGS;
    int cases=0;
    for(size_t theme=0;theme<sizeof(themes)/sizeof(themes[0]);theme++) {
        theme_load(themes[theme]);
        assert(!strcmp(g_theme.name, themes[theme]));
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
                if (!level) check_layout(&icon, usb, timer, update != 0);
                int bx = icon.battery_x, by = icon.clock_y + 2;
                badge_ascii=badge_rtl=reads=titles=0;
                memset(g_backbuffer,0,FB_SIZE);render_header();
                assert(reads == 1 && titles == 1);
                /* Bright top edge, terminal and a coloured interior even at 0%. */
                assert(g_backbuffer[by*FB_WIDTH+bx+9] == RGB_WHITE);
                assert(g_backbuffer[(by+5)*FB_WIDTH+bx+20] == RGB_WHITE);
                uint16_t fill = charging ? RGB_TEAL : levels[level] <= 20 ? RGB_RED : RGB_WHITE;
                assert(g_backbuffer[(by+5)*FB_WIDTH+bx+2] == fill);
                assert(badge_ascii == (quality.state != LINK_OK && !remote_lang_is_rtl()));
                assert(badge_rtl == (quality.state != LINK_OK && remote_lang_is_rtl()));
                memcpy(before,g_backbuffer,FB_SIZE);
                g_battery_display=BATTERY_DISPLAY_PERCENT;header_layout(&percent);
                assert(icon.link_x==percent.link_x && icon.link_w==percent.link_w);
                assert(icon.battery_x == percent.battery_x && icon.clock_y == percent.clock_y);
                reads=titles=0;memset(g_backbuffer,0,FB_SIZE);render_header();
                assert(reads == 1 && titles == 1);
                /* A numeric readout has no shell. Check every pixel outside
                 * the 21 by 11 slot, including both rows of the header. */
                int pixels = 0;
                for (int y=0; y<UI_CONTENT_Y; y++) for (int x=0; x<FB_WIDTH; x++) {
                    int i = y * FB_WIDTH + x;
                    if (x<bx || x>=bx+21 || y<by || y>=by+11)
                        assert(before[i] == g_backbuffer[i]);
                    else if (g_backbuffer[i] == fill && y > by && y < by+10) pixels++;
                }
                assert(g_backbuffer[by*FB_WIDTH+bx+9] != RGB_WHITE && pixels >= 20);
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
        execute_settings_action(SETTINGS_POWER_BATTERY_DISPLAY);
        int expected=mode%BATTERY_DISPLAY_COUNT;
        assert(g_battery_display==expected);g_battery_display=-1;load_settings_conf();assert(g_battery_display==expected);
    }
    FILE *f=fopen(SETTINGS_CONFIG_FILE,"w");assert(f);fputs("battery_display=99\n",f);fclose(f);
    g_battery_display=0;load_settings_conf();assert(g_battery_display==0);
    assert(get_settings_sub_count()==6);
    for (int row = 0; row < 6; row++)
        assert(settings_item_at(120, SETTINGS_LIST_Y + 21 + row * 42) == row);
    printf("PASS: %d icon/percentage pairs, identical pixels outside 21x11 battery slot; centred titles, markers and full warning text; one read; no simultaneous icon; seven-language translations, Power screen values/icons; setting cycle/persistence/range/geometry\n",cases);
    free(before);free(g_fb_mem);
}
