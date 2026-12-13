/* Battery percentage and the crowded status bar: theme/base fonts, bounded labels,
 * stable icon positions, and one existing battery read per rendered frame. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_config.h"

static link_quality_t quality;
static bool timer_running;
static int reads, percent_count, percent_left, percent_right, clock_left, battery_right;
static char expected[8];
static header_layout_t layout;

void __wrap_read_remote_battery(void) { reads++; }
void __wrap_link_quality(uint64_t now, link_quality_t *q) { (void)now; *q = quality; }
bool __wrap_ui_sleep_timer_running(void) { return timer_running; }
bool __wrap_blit_png_file(int x, int y, int w, int h, const char *path) {
    (void)x; (void)y; (void)w; (void)h; (void)path;
    return false;
}

void __real_fb_draw_text_aa(int, int, const char *, uint16_t, const font_aa_t *);
void __wrap_fb_draw_text_aa(int x, int y, const char *text, uint16_t color, const font_aa_t *font) {
    int width = fb_text_width_aa(text, font);
    assert(x >= 0 && x + width <= FB_WIDTH && y >= 0 && y + font->height <= 34);
    if (strchr(text, '%')) {
        assert(strcmp(text, expected) == 0);
        percent_count++;
        percent_left = x;
        percent_right = x + width;
    }
    if (strchr(text, ':')) clock_left = x;
    __real_fb_draw_text_aa(x, y, text, color, font);
}

void __real_fb_draw_text(int, int, const char *, uint16_t, uint16_t, int);
void __wrap_fb_draw_text(int x, int y, const char *text, uint16_t fg, uint16_t bg, int scale) {
    int right = x + 8 * (int)strlen(text) * scale;
    assert(x >= layout.link_x && right <= layout.link_x + layout.link_w);
    __real_fb_draw_text(x, y, text, fg, bg, scale);
}

void __real_fb_draw_rect(int, int, int, int, uint16_t);
void __wrap_fb_draw_rect(int x, int y, int w, int h, uint16_t color) {
    assert(x >= 0 && x + w <= FB_WIDTH && y >= 0 && y + h <= 34);
    if (w == 19 && h == 9) battery_right = x + 21;
    __real_fb_draw_rect(x, y, w, h, color);
}

int main(void) {
    const char *themes[] = {"classic", "light", "dark", "colourful"};
    const int levels[] = {0, 1, 9, 10, 20, 87, 99, 100, 255};
    g_fb_mem = calloc(1, FB_SIZE);
    assert(g_fb_mem);
    g_fb_size = FB_SIZE;
    g_screen_on = true;
    g_rf_fd = -1;
    int cases = 0;
    for (int theme = 0; theme < 4; theme++) {
        theme_load(themes[theme]);
        for (int size = 0; size < 3; size++) {
            theme_apply_font_size(size);
            for (int lang = 0; lang < REMOTE_LANG_COUNT; lang++)
            for (int state = 0; state < 3; state++)
            for (int usb = 0; usb < 2; usb++)
            for (int timer = 0; timer < 2; timer++)
            for (int update = 0; update < 3; update++)
            for (int charging = 0; charging < 2; charging++) {
                int previous_link_x = -1;
                int previous_percent_right = -1;
                for (unsigned i = 0; i < sizeof(levels) / sizeof(levels[0]); i++) {
                    g_language = lang;
                    quality.state = state == 0 ? LINK_OK : state == 1 ? LINK_NO_HUB : LINK_HUB_SILENT;
                    quality.bars = 4;
                    strcpy(g_battery_info.powersource, usb ? "usb" : "battery");
                    g_battery_info.charging = charging;
                    g_battery_info.percent = levels[i];
                    timer_running = timer;
                    g_update_config_available = update == 1;
                    g_update_ota_available = update == 2;
                    strcpy(g_hub_ota_version, "99.0.0");
                    header_layout(&layout);
                    assert(layout.link_x >= HDR_GEAR_W + 4);
                    int leftmost = layout.link_x;
                    if (timer) {
                        assert(layout.sleep_x >= HDR_GEAR_W + 4);
                        assert(layout.sleep_x + 13 < leftmost);
                        leftmost = layout.sleep_x;
                    }
                    if (update) {
                        assert(layout.update_x >= HDR_GEAR_W + 4);
                        assert(layout.update_x + layout.update_w < leftmost);
                    }
                    if (previous_link_x >= 0) assert(previous_link_x == layout.link_x);
                    previous_link_x = layout.link_x;
                    reads = percent_count = 0;
                    percent_left = percent_right = clock_left = battery_right = -1;
                    snprintf(expected, sizeof(expected), "%d%%", levels[i] > 100 ? 100 : levels[i]);
                    render_header();
                    assert(reads == 1 && percent_count == 1);
                    assert(battery_right + 4 <= percent_left && percent_right + 4 <= clock_left);
                    if (previous_percent_right >= 0) assert(previous_percent_right == percent_right);
                    previous_percent_right = percent_right;
                    cases++;
                }
            }
        }
    }
    printf("[+] battery header: %d combinations; percentage, bounds, spacing, stable positions, one read per frame\n", cases);
    free(g_fb_mem);
    return 0;
}
