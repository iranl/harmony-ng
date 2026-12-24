#define _GNU_SOURCE
#include "remote/remote_config.h"
#include "remote/remote_fb.h"
#include "remote/remote_input.h"
#include "remote/remote_rf.h"
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_theme.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
static time_t at(int hour, int minute) {
    struct tm t = {
        .tm_year = 126, .tm_mon = 11, .tm_mday = 13, .tm_hour = hour, .tm_min = minute, .tm_isdst = -1};
    return mktime(&t);
}
static char *settings(void) {
    static char s[4096];
    FILE *f = fopen(SETTINGS_CONFIG_FILE, "r");
    assert(f);
    size_t n = fread(s, 1, sizeof(s) - 1, f);
    s[n] = 0;
    fclose(f);
    return s;
}
static int boxes, empty_values;
void __real_fb_draw_text_aa(int, int, const char *, uint16_t, const font_aa_t *);
void __wrap_fb_draw_text_aa(int x, int y, const char *s, uint16_t c, const font_aa_t *f) {
    assert(x >= 0 && x + fb_text_width_aa(s, f) <= FB_WIDTH);
    assert(y >= 0 && y + f->height <= FB_HEIGHT);
    if (!strcmp(s, "[  ]")) empty_values++;
    boxes++;
    __real_fb_draw_text_aa(x, y, s, c, f);
}
int main(void) {
    setenv("TZ", "IST-2", 1);
    tzset();
    for (int start = 0; start < 24; start++)
        for (int end = 0; end < 24; end++)
            for (int minute = 0; minute < 1440; minute++) {
                int duration = (end - start + 24) % 24;
                int elapsed = (minute - start * 60 + 1440) % 1440;
                assert(theme_schedule_is_night(minute / 60, start, end) == (elapsed < duration * 60));
            }
    FILE *f = fopen(SETTINGS_CONFIG_FILE, "w");
    assert(f);
    fputs("theme=classic\nlanguage=de\nfont_size=2\n", f);
    fclose(f);
    load_settings_conf();
    assert(!g_theme_auto && !g_prefer_theme_icons);
    assert(!strcmp(g_theme_manual, "classic"));
    assert(theme_available("light") && theme_available("dark"));
    g_screen_on = true;
    g_theme_auto = true;
    g_night_start_hour = 22;
    g_night_end_hour = 7;
    save_settings_conf();
    char saved[4096];
    strcpy(saved, settings());
    theme_schedule_tick(at(21, 59));
    assert(!strcmp(g_theme.name, "light"));
    theme_schedule_tick(at(22, 0));
    assert(!strcmp(g_theme.name, "dark"));
    theme_schedule_tick(at(0, 0));
    assert(!strcmp(g_theme.name, "dark"));
    theme_schedule_tick(at(6, 59));
    assert(!strcmp(g_theme.name, "dark"));
    g_screen_on = false;
    g_screen_dirty = false;
    theme_schedule_tick(at(7, 0));
    assert(!strcmp(g_theme.name, "dark") && !g_screen_dirty && !g_screen_on);
    g_screen_on = true;
    theme_schedule_tick(at(7, 0));
    assert(!strcmp(g_theme.name, "light"));
    assert(!strcmp(saved, settings())); // Automatic switches never write settings.
    assert(!strcmp(g_theme_manual, "classic"));
    assert(g_font_size == 2 && g_language == REMOTE_LANG_DE);
    save_settings_conf();
    g_theme_auto = false;
    strcpy(g_theme_day, "classic");
    load_settings_conf();
    assert(g_theme_auto && !strcmp(g_theme_day, "light") && !strcmp(g_theme_night, "dark"));
    assert(strstr(settings(), "theme=classic\n"));
    theme_schedule_tick(at(12, 0));
    assert(!strcmp(g_theme.name, "light"));
    g_settings_subview = SETTINGS_VIEW_THEME_SCHEDULE;
    g_current_view = VIEW_SETTINGS;
    execute_settings_action(SETTINGS_AUTO);
    assert(!g_theme_auto && !strcmp(g_theme.name, "classic"));
    theme_schedule_tick(at(23, 0));
    assert(!strcmp(g_theme.name, "classic"));
    execute_settings_action(SETTINGS_AUTO);
    assert(g_theme_auto);
    g_home_layout = HOME_LAYOUT_GRID;
    execute_settings_action(SETTINGS_ICON_PRIORITY);
    assert(g_prefer_theme_icons && g_theme_auto && g_home_layout == HOME_LAYOUT_GRID);
    assert(strstr(settings(), "prefer_theme_icons=1\n"));
    g_prefer_theme_icons = false;
    load_settings_conf();
    assert(g_prefer_theme_icons && g_theme_auto && g_home_layout == HOME_LAYOUT_GRID);
    theme_schedule_tick(at(2, 0));
    assert(!strcmp(g_theme.name, "dark") && g_prefer_theme_icons && g_home_layout == HOME_LAYOUT_GRID);
    execute_settings_action(SETTINGS_ICON_PRIORITY);
    assert(!g_prefer_theme_icons && strstr(settings(), "prefer_theme_icons=0\n"));

    strcpy(saved, settings());
    execute_settings_action(SETTINGS_COLOUR);
    assert(g_settings_subview == SETTINGS_VIEW_THEME_PICKER && g_theme_auto);
    assert(get_settings_sub_count() == 3 && g_selected_sub_item == 2);
    assert(!strcmp(settings_theme_choice(0), "dark"));
    assert(!strcmp(settings_theme_choice(1), "light"));
    assert(!strcmp(settings_theme_choice(2), "classic"));
    assert(!settings_theme_choice(-1) && !settings_theme_choice(3));
    g_selected_sub_item = 0;
    assert(ui_go_back() && g_settings_subview == SETTINGS_VIEW_THEME_SCHEDULE);
    assert(g_selected_sub_item == SETTINGS_COLOUR && g_theme_auto);
    assert(!strcmp(saved, settings()) && !strcmp(g_theme_manual, "classic"));

    /* Scheduled choices only edit their own slot. Browsing never takes control. */
    execute_settings_action(SETTINGS_DAY);
    assert(g_selected_sub_item == 1);
    execute_settings_action(2);
    assert(g_theme_auto && !strcmp(g_theme_day, "classic") && !strcmp(g_theme_night, "dark"));
    execute_settings_action(SETTINGS_DAY);
    execute_settings_action(1);
    execute_settings_action(SETTINGS_NIGHT);
    assert(g_selected_sub_item == 0);
    execute_settings_action(1);
    assert(g_theme_auto && !strcmp(g_theme_day, "light") && !strcmp(g_theme_night, "light"));
    execute_settings_action(SETTINGS_NIGHT);
    execute_settings_action(0);
    execute_settings_action(SETTINGS_COLOUR);
    execute_settings_action(0);
    assert(!g_theme_auto && !strcmp(g_theme_manual, "dark"));
    assert(g_settings_subview == SETTINGS_VIEW_THEME_SCHEDULE && g_selected_sub_item == SETTINGS_COLOUR);
    assert(!strcmp(g_theme_day, "light") && !strcmp(g_theme_night, "dark"));
    char manual[32];
    strcpy(manual, g_theme_manual);
    g_theme_auto = true;
    strcpy(g_theme_night, "missing");
    theme_schedule_tick(at(23, 0));
    assert(!strcmp(g_theme.name, manual));
    g_night_start_hour = 8;
    g_night_end_hour = 18;
    strcpy(g_theme_night, "dark");
    theme_schedule_tick(at(8, 0));
    assert(!strcmp(g_theme.name, "dark"));
    theme_schedule_tick(at(18, 0));
    assert(!strcmp(g_theme.name, "light"));
    g_night_start_hour = g_night_end_hour = 8;
    theme_schedule_tick(at(8, 0));
    assert(!strcmp(g_theme.name, "light"));
    g_fb_mem = calloc(1, FB_SIZE);
    g_fb_size = FB_SIZE;
    g_rf_fd = -1;
    g_current_view = VIEW_SETTINGS;
    for (int lang = 0; lang < REMOTE_LANG_COUNT; lang++) {
        g_language = lang;
        g_settings_subview = SETTINGS_VIEW_THEME_SCHEDULE;
        render_settings_screen();
        assert(get_settings_sub_count() == SETTINGS_THEME_COUNT);
        execute_settings_action(SETTINGS_COLOUR);
        render_settings_screen();
        int left = remote_lang_is_rtl() ? 1 : 0;
        int top = SETTINGS_LIST_Y + 6;
        for (int y = 0; y < 54; y++) {
            assert(settings_item_at(62, top + y) == left);
            assert(settings_item_at(178, top + y) == 1 - left);
            assert(settings_item_at(120, top + y) == -1);
            assert(settings_item_at(8, top + 62 + y) == 2);
            assert(settings_item_at(231, top + 62 + y) == 2);
        }
        assert(settings_item_at(62, top + 54) == -1 && settings_item_at(62, top + 61) == -1);
        assert(ui_go_back() && g_selected_sub_item == SETTINGS_COLOUR);
    }
    assert(boxes > 60);
    ui_go_back();
    assert(g_settings_subview == SETTINGS_VIEW_DISPLAY && g_selected_sub_item == SETTINGS_DISPLAY_THEME);
    execute_settings_action(SETTINGS_DISPLAY_THEME);
    assert(g_settings_subview == SETTINGS_VIEW_THEME_SCHEDULE);
    ui_go_back();
    assert(g_settings_subview == SETTINGS_VIEW_DISPLAY && g_selected_sub_item == SETTINGS_DISPLAY_THEME);
    int pipefd[2];
    assert(pipe(pipefd) == 0);
    g_rf_fd = pipefd[1];
    g_theme_auto = true;
    strcpy(g_theme_manual, "classic");
    theme_load("dark");
    send_remote_config_backup_rf();
    unsigned char frame[32];
    assert(read(pipefd[0], frame, sizeof(frame)) == 32);
    assert(frame[5] == RF_MSG_REMOTE_CONFIG_BACKUP && frame[7 + 20] == rf_theme_id("classic"));
    /* Colour choices keep the same frame shape and the first four IDs.
       A scheduled visual switch still backs up the manual colour. */
    const char *names[] = { "classic", "dark", "light", "colourful", "aurora", "dusk", "tide" };
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        assert(rf_theme_id(names[i]) == i + 1);
        assert(!strcmp(rf_theme_name(i + 1), names[i]));
        strcpy(g_theme_manual, names[i]);
        send_remote_config_backup_rf();
        assert(read(pipefd[0], frame, sizeof(frame)) == 32);
        assert(frame[5] == RF_MSG_REMOTE_CONFIG_BACKUP && frame[7 + 20] == i + 1);
    }
    assert(!rf_theme_name(0) && !rf_theme_name(8) && !rf_theme_name(255) && !rf_theme_id("custom"));
    close(pipefd[0]);
    close(pipefd[1]);
    g_rf_fd = -1;
    f = fopen(SETTINGS_CONFIG_FILE, "w");
    assert(f);
    fputs("theme_auto=9\ntheme_day=../bad\nnight_start=99\nnight_end=-2\n", f);
    fclose(f);
    load_settings_conf();
    assert(!g_theme_auto && !strcmp(g_theme_day, "light") && g_night_start_hour == 22 &&
           g_night_end_hour == 7);

    /* The firmware no longer ships Light and Dark: without them the defaults are Colourful by
       day and Classic by night; a theme the settings name stays */
    assert(rename("/data/themes/light", "/data/themes/.light.off") == 0);
    assert(rename("/data/themes/dark", "/data/themes/.dark.off") == 0);
    f = fopen(SETTINGS_CONFIG_FILE, "w");
    assert(f);
    fputs("theme=classic\n", f);
    fclose(f);
    load_settings_conf();
    assert(!strcmp(g_theme_day, "colourful") && !strcmp(g_theme_night, "classic"));
    f = fopen(SETTINGS_CONFIG_FILE, "w");
    assert(f);
    fputs("theme=classic\ntheme_day=dark\ntheme_night=light\n", f);
    fclose(f);
    load_settings_conf();
    assert(!strcmp(g_theme_day, "dark") && !strcmp(g_theme_night, "light"));
    assert(rename("/data/themes/.light.off", "/data/themes/light") == 0);
    assert(rename("/data/themes/.dark.off", "/data/themes/dark") == 0);

    /* A theme's large_text views use its own fonts; the other views keep the user's Font Size
       (they used to fall back to the normal size whenever a theme set large_text) */
    assert(mkdir("/data/themes/bigtext", 0755) == 0 || errno == EEXIST);
    f = fopen("/data/themes/bigtext/theme.json", "w");
    assert(f);
    fputs("{\"name\":\"Big text\",\"large_text\":[\"activities\"]}", f);
    fclose(f);
    theme_load("bigtext");
    theme_apply_font_size(RF_FONT_LARGE);
    theme_select_fonts(VIEW_SETTINGS, false);
    assert(g_theme.font_main != g_theme.font_main_base && g_theme.font_main->height > g_theme.font_main_base->height);
    theme_select_fonts(VIEW_ACTIVITIES, false);
    assert(g_theme.font_main == g_theme.font_main_base);   /* no fonts_large: the theme's base font */
    {   /* A slide into Activities draws it in its own fonts, as the page is drawn when it lands:
           the labels must not change size or move at the end of the slide */
        static uint16_t landed[FB_WIDTH * FB_HEIGHT];
        ui_view_t saved_view = g_current_view;
        g_current_view = VIEW_ACTIVITIES;
        render_frame();
        memcpy(landed, g_backbuffer, sizeof(landed));
        g_current_view = VIEW_DEVICES;
        theme_select_fonts(VIEW_DEVICES, false);
        const font_aa_t *devices_font = g_theme.font_main, *devices_title = g_theme.font_title;
        render_adjacent_page(VIEW_ACTIVITIES);
        assert(!memcmp(landed + UI_CONTENT_Y * FB_WIDTH, g_backbuffer + UI_CONTENT_Y * FB_WIDTH,
                       sizeof(uint16_t) * FB_WIDTH * (FB_HEIGHT - UI_CONTENT_Y)));
        assert(g_theme.font_main == devices_font); /* the shown page's fonts again */
        assert(g_theme.font_title == devices_title);
        g_current_view = saved_view;
    }
    {   /* A swipe from a device opened from the list back to the list draws the list, never the
           device's page: in the list's fonts, so the rows do not move when the slide ends */
        f = fopen("/data/themes/bigtext/theme.json", "w");
        assert(f);
        fputs("{\"name\":\"Big text\",\"large_text\":[\"device\"]}", f);
        fclose(f);
        theme_load("bigtext");
        theme_apply_font_size(RF_FONT_LARGE);
        static uint16_t slid[FB_WIDTH * FB_HEIGHT];
        ui_view_t saved_view = g_current_view;
        int saved_count = g_rf_device_count;
        g_rf_device_count = 12;
        for (int i = 0; i < g_rf_device_count; i++)
            snprintf(g_rf_devices[i].name, sizeof(g_rf_devices[i].name), "Receiver %d", i);
        open_device_browser();
        device_browser_activate(3);
        assert(g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == 3);
        theme_select_fonts(VIEW_DEVICE_BROWSER, true);
        const font_aa_t *device_font = g_theme.font_main, *device_title = g_theme.font_title;
        render_adjacent_page(VIEW_DEVICE_BROWSER);
        memcpy(slid, g_backbuffer, sizeof(slid));
        assert(g_theme.font_main == device_font && g_theme.font_title == device_title);
        device_browser_back();
        assert(g_browse_dev == -1);
        render_frame();
        assert(!memcmp(slid + UI_CONTENT_Y * FB_WIDTH, g_backbuffer + UI_CONTENT_Y * FB_WIDTH,
                       sizeof(uint16_t) * FB_WIDTH * (FB_HEIGHT - UI_CONTENT_Y)));
        g_rf_device_count = saved_count;
        g_current_view = saved_view;
    }
    theme_apply_font_size(RF_FONT_NORMAL);
    theme_select_fonts(VIEW_SETTINGS, false);
    assert(g_theme.font_main == g_theme.font_main_base);
    theme_load("classic");

    /* Display in every language at every Font Size, the Themes row showing a long theme name:
       every text fits on the screen and the name is never shortened to nothing */
    snprintf(g_theme.label, sizeof(g_theme.label), "%s", "Colourful Sharp Contrast");
    g_current_view = VIEW_SETTINGS;
    g_settings_subview = SETTINGS_VIEW_DISPLAY;
    for (int size = RF_FONT_NORMAL; size <= RF_FONT_XLARGE; size++) {
        theme_apply_font_size(size);
        for (int lang = 0; lang < REMOTE_LANG_COUNT; lang++) {
            g_language = (remote_lang_t)lang;
            for (int sel = 0; sel < get_settings_sub_count(); sel++) {
                g_selected_sub_item = sel;
                render_settings_screen();
            }
        }
    }
    assert(empty_values == 0);
    g_language = (remote_lang_t)0;
    theme_apply_font_size(RF_FONT_NORMAL);
    theme_load("classic");

    /* Shared palette assets and per-variant wallpaper preservation. */
    assert(mkdir("/data/themes/orig", 0755) == 0);
    assert(mkdir("/data/themes/orig/icons", 0755) == 0);
    assert(mkdir("/data/themes/orig-own", 0755) == 0);
    assert(mkdir("/data/themes/orig-inherit", 0755) == 0);
    assert(mkdir("/data/themes/orig-bad", 0755) == 0);
    f = fopen("/data/themes/orig/wallpaper.png", "wb"); assert(f); fputs("orig", f); fclose(f);
    f = fopen("/data/themes/orig/icons/tv_small.png", "wb"); assert(f); fputs("tv", f); fclose(f);
    f = fopen("/data/themes/orig-own/wallpaper.png", "wb"); assert(f); fputs("own", f); fclose(f);
    f = fopen("/data/themes/orig-own/theme.json", "w"); assert(f);
    fputs("{\"name\":\"Own\",\"assets\":\"orig\",\"wallpaper\":\"wallpaper.png\"}", f); fclose(f);
    f = fopen("/data/themes/orig-inherit/theme.json", "w"); assert(f);
    fputs("{\"name\":\"Inherit\",\"assets\":\"orig\",\"wallpaper\":\"wallpaper.png\"}", f); fclose(f);
    f = fopen("/data/themes/orig-bad/theme.json", "w"); assert(f);
    fputs("{\"name\":\"Bad\",\"assets\":\"../orig\"}", f); fclose(f);
    char icon[160];
    theme_load("orig-own");
    assert(!strcmp(g_theme.dir, "/data/themes/orig"));
    assert(theme_keyword_icon("tv", icon, sizeof(icon)) &&
           !strcmp(icon, "/data/themes/orig/icons/tv_small.png"));
    assert(!strcmp(g_theme.wallpaper, "/data/themes/orig-own/wallpaper.png"));
    theme_load("orig-inherit");
    assert(!strcmp(g_theme.dir, "/data/themes/orig"));
    assert(!strcmp(g_theme.wallpaper, "/data/themes/orig/wallpaper.png"));
    theme_load("orig-bad");
    assert(!strcmp(g_theme.dir, "/data/themes/orig-bad"));
    free(g_fb_mem);
    puts("PASS: 829440 time-window cases, midnight/daytime/equal boundaries, sleep/wake, no automatic flash "
         "writes, persistence, fallback, manual override, geometry, Back navigation, palette assets/wallpaper");
}
