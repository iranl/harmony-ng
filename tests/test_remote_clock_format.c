/* Settings > System > Clock: 24h (default) or 12h for the status bar clock and the night hours.
 * The 12-hour clock has no AM/PM in the status bar, so it stays inside the "00:00" slot. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_config.h"

static time_t s_now;
static char s_clock[16];
static int s_clock_x, s_clock_draws;
static const char *s_want;
static int s_found;

void __real_fb_draw_text_aa(int, int, const char *, uint16_t, const font_aa_t *);
void __wrap_fb_draw_text_aa(int x, int y, const char *text, uint16_t color, const font_aa_t *font) {
    /* the clock is the white text with a colon in the status bar */
    if (y < UI_CONTENT_Y && color == RGB_WHITE && strchr(text, ':')) {
        snprintf(s_clock, sizeof(s_clock), "%s", text);
        s_clock_x = x;
        s_clock_draws++;
    }
    if (s_want && !strcmp(text, s_want)) s_found++;
    __real_fb_draw_text_aa(x, y, text, color, font);
}
void __wrap_read_remote_battery(void) {}
void __wrap_link_quality(uint64_t now, link_quality_t *q) { (void)now; q->state = LINK_OK; q->bars = 4; }
time_t __wrap_ui_wall_time(void) { return s_now; }

static time_t at(int hour, int minute) { return (time_t)(hour * 3600 + minute * 60); }

static void check_format(int fmt, int hour, int minute, const char *want) {
    struct tm tm = { .tm_hour = hour, .tm_min = minute };
    char out[16];
    g_clock_format = fmt;
    format_clock(&tm, out, sizeof(out));
    if (strcmp(out, want)) { fprintf(stderr, "format_clock(%d, %02d:%02d) = %s, want %s\n", fmt, hour, minute, out, want); abort(); }
}

static void check_hour(int fmt, int hour, const char *want) {
    char out[16];
    g_clock_format = fmt;
    format_hour(hour, out, sizeof(out));
    if (strcmp(out, want)) { fprintf(stderr, "format_hour(%d, %d) = %s, want %s\n", fmt, hour, out, want); abort(); }
}

static void expect_drawn(const char *text) {
    s_want = text;
    s_found = 0;
    render_settings_screen();
    if (!s_found) { fprintf(stderr, "settings page did not draw %s\n", text); abort(); }
    s_want = NULL;
}

int main(void) {
    setenv("TZ", "UTC0", 1);
    tzset();
    g_fb_mem = calloc(1, FB_SIZE); assert(g_fb_mem); g_fb_size = FB_SIZE;
    g_screen_on = true; g_rf_fd = -1;

    /* The default is the 24-hour clock, as before this setting */
    assert(g_clock_format == CLOCK_FORMAT_24H);

    check_format(CLOCK_FORMAT_24H, 0, 5, "00:05");
    check_format(CLOCK_FORMAT_24H, 9, 30, "09:30");
    check_format(CLOCK_FORMAT_24H, 12, 0, "12:00");
    check_format(CLOCK_FORMAT_24H, 23, 59, "23:59");
    check_format(CLOCK_FORMAT_12H, 0, 5, "12:05");    /* midnight is 12, not 0 */
    check_format(CLOCK_FORMAT_12H, 9, 30, "9:30");    /* no leading zero */
    check_format(CLOCK_FORMAT_12H, 12, 0, "12:00");   /* noon */
    check_format(CLOCK_FORMAT_12H, 13, 45, "1:45");
    check_format(CLOCK_FORMAT_12H, 23, 59, "11:59");

    check_hour(CLOCK_FORMAT_24H, 0, "00:00");
    check_hour(CLOCK_FORMAT_24H, 7, "07:00");
    check_hour(CLOCK_FORMAT_24H, 22, "22:00");
    check_hour(CLOCK_FORMAT_12H, 0, "12 AM");
    check_hour(CLOCK_FORMAT_12H, 7, "7 AM");
    check_hour(CLOCK_FORMAT_12H, 12, "12 PM");
    check_hour(CLOCK_FORMAT_12H, 22, "10 PM");

    /* The status bar: every minute of the day, in each theme and font size, right-aligned inside
     * the slot header_layout keeps for "00:00" */
    const char *themes[] = { "classic", "light", "dark", "colourful" };
    int cases = 0;
    for (int theme = 0; theme < 4; theme++) {
        theme_load(themes[theme]);
        for (int size = 0; size < 3; size++) {
            theme_apply_font_size(size);
            const font_aa_t *f = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main;
            int slot_x = FB_WIDTH - 5 - fb_text_width_aa("00:00", f);
            for (int fmt = 0; fmt < CLOCK_FORMAT_COUNT; fmt++) {
                g_clock_format = fmt;
                for (int m = 0; m < 1440; m++) {
                    s_now = at(m / 60, m % 60);
                    struct tm tm = { .tm_hour = m / 60, .tm_min = m % 60 };
                    char want[16];
                    format_clock(&tm, want, sizeof(want));
                    s_clock_draws = 0;
                    render_header();
                    assert(s_clock_draws == 1);
                    assert(!strcmp(s_clock, want));
                    assert(s_clock_x >= slot_x);
                    assert(s_clock_x + fb_text_width_aa(s_clock, f) == FB_WIDTH - 5);
                    cases++;
                }
            }
        }
    }
    theme_load("classic");
    theme_apply_font_size(0);

    static const char *expected[REMOTE_LANG_COUNT] = { "Clock", "Uhrzeit", "Horloge", "Klok", "Reloj", "Orologio", "שעון" };
    for (int lang = 0; lang < REMOTE_LANG_COUNT; lang++) {
        g_language = lang;
        assert(!strcmp(tr(STR_CLOCK_FORMAT), expected[lang]));
    }
    g_language = REMOTE_LANG_EN;

    /* System page: Clock is the third row, above Learn IR and the Restart and Reset group */
    g_current_view = VIEW_SETTINGS;
    g_settings_subview = SETTINGS_VIEW_SYSTEM;
    assert(get_settings_sub_count() == SETTINGS_SYSTEM_COUNT && SETTINGS_SYSTEM_COUNT == 6);
    g_clock_format = CLOCK_FORMAT_24H;
    expect_drawn("Clock");
    expect_drawn("24h");
    g_clock_format = CLOCK_FORMAT_12H;
    expect_drawn("12h");

    /* The night hours on the Theme page follow it */
    g_night_start_hour = 22;
    g_night_end_hour = 7;
    g_settings_subview = SETTINGS_VIEW_THEME_SCHEDULE;
    expect_drawn("10 PM");
    expect_drawn("7 AM");
    g_clock_format = CLOCK_FORMAT_24H;
    expect_drawn("22:00");
    expect_drawn("07:00");

    /* A tap cycles it, saves it and asks for a redraw */
    g_settings_subview = SETTINGS_VIEW_SYSTEM;
    g_clock_format = CLOCK_FORMAT_24H;
    for (int n = 1; n <= 2 * CLOCK_FORMAT_COUNT; n++) {
        g_screen_dirty = false;
        execute_settings_action(SETTINGS_SYSTEM_CLOCK);
        int want = n % CLOCK_FORMAT_COUNT;
        assert(g_clock_format == want && g_screen_dirty);
        assert(g_settings_subview == SETTINGS_VIEW_SYSTEM);
        g_clock_format = -1;
        load_settings_conf();
        assert(g_clock_format == want);
    }

    /* An out-of-range value is ignored; a settings file from before this setting keeps 24h */
    FILE *f = fopen(SETTINGS_CONFIG_FILE, "w"); assert(f);
    fputs("clock_format=7\n", f); fclose(f);
    g_clock_format = CLOCK_FORMAT_24H; load_settings_conf();
    assert(g_clock_format == CLOCK_FORMAT_24H);
    f = fopen(SETTINGS_CONFIG_FILE, "w"); assert(f);
    fputs("clock_format=-1\n", f); fclose(f);
    load_settings_conf();
    assert(g_clock_format == CLOCK_FORMAT_24H);
    f = fopen(SETTINGS_CONFIG_FILE, "w"); assert(f);
    fputs("battery_display=1\n", f); fclose(f);
    load_settings_conf();
    assert(g_clock_format == CLOCK_FORMAT_24H);

    printf("PASS: clock formats (midnight, noon, no leading zero), %d status bar clocks inside the 00:00 slot "
           "across themes and font sizes, seven-language label, System row, night hours on the Theme page, tap "
           "cycle/persistence, range and old settings files\n", cases);
    free(g_fb_mem);
    return 0;
}
