#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"

static uint64_t clock_ms = 10000;
uint64_t __wrap_get_monotonic_ms(void) { return clock_ms; }
static unsigned char mask[FB_WIDTH * FB_HEIGHT];
static uint16_t before[FB_WIDTH * FB_HEIGHT];
static int windows, ordinary_count;
static bool inside_window;
static struct { int x, y, w, h; } boxes[128], moving[64];
void __real_fb_draw_text_aa(int, int, const char *, uint16_t, const font_aa_t *);
void __wrap_fb_draw_text_aa(int x, int y, const char *s, uint16_t c, const font_aa_t *f) {
    if (!inside_window && s && *s && ordinary_count < 128) {
        boxes[ordinary_count].x = x; boxes[ordinary_count].y = y;
        boxes[ordinary_count].w = fb_text_width_aa(s, f); boxes[ordinary_count].h = f->height;
        ordinary_count++;
    }
    __real_fb_draw_text_aa(x, y, s, c, f);
}
void __real_fb_draw_text_aa_window(int, int, const char *, uint16_t, const font_aa_t *, int, int);
void __wrap_fb_draw_text_aa_window(int x, int y, const char *s, uint16_t c, const font_aa_t *f, int l, int r) {
    assert(l >= 0 && r <= FB_WIDTH && l < r && windows < 64);
    moving[windows].x = l; moving[windows].y = y;
    moving[windows].w = r - l; moving[windows].h = f->height;
    windows++;
    for (int py = y; py < y + f->height && py < FB_HEIGHT; py++)
        for (int px = l; px < r; px++) if (py >= 0) mask[py * FB_WIDTH + px] = 1;
    inside_window = true;
    __real_fb_draw_text_aa_window(x, y, s, c, f, l, r);
    inside_window = false;
}
static void draw(void) {
    memset(g_backbuffer, 0, sizeof(before));
    memset(mask, 0, sizeof(mask));
    windows = ordinary_count = 0;
    fb_clip_reset(); remote_marquee_begin(); render_settings_screen();
    for (int a = 0; a < windows; a++) for (int b = 0; b < ordinary_count; b++) {
        bool rows = moving[a].y < boxes[b].y + boxes[b].h - 3 && boxes[b].y < moving[a].y + moving[a].h - 3;
        bool cols = moving[a].x < boxes[b].x + boxes[b].w && boxes[b].x < moving[a].x + moving[a].w;
        assert(!(rows && cols)); /* Values/icons must not share the scrolling viewport. */
    }
}
int main(void) {
    g_list_text_bold = getenv("HARMONY_TEST_BOLD") != NULL;
    theme_load("classic");
    g_key_hint_pending = false;
    g_screen_on = true; g_current_view = VIEW_SETTINGS;
    g_update_config_available = true; g_update_ota_available = true;
    strcpy(g_hub_ota_version, "99.0.0");
    int pages[] = {SETTINGS_VIEW_CATEGORIES, SETTINGS_VIEW_ACTIVITIES, SETTINGS_VIEW_DISPLAY,
        SETTINGS_VIEW_TOUCH, SETTINGS_VIEW_POWER, SETTINGS_VIEW_SYSTEM, SETTINGS_VIEW_UPDATE,
        SETTINGS_VIEW_THEME_SCHEDULE, SETTINGS_VIEW_TEXT_APPEARANCE};
    int animated = 0, renders = 0;
    for (int lang = 0; lang < REMOTE_LANG_COUNT; lang++) {
        g_language = lang;
        for (int size = 0; size <= 2; size++) {
            g_font_size = size; theme_apply_font_size(size);
            for (unsigned p = 0; p < sizeof(pages) / sizeof(pages[0]); p++) {
                g_settings_subview = pages[p];
                s_last_blank_time_ms++;
                clock_ms += 10000;
                draw();
                int first_windows = windows;
                memcpy(before, g_backbuffer, sizeof(before));
                uint64_t start = clock_ms;
                const unsigned samples[] = {1800, 10000, 21000};
                for (unsigned sample = 0; sample < sizeof(samples) / sizeof(samples[0]); sample++) {
                    clock_ms = start + samples[sample];
                    if (sample == 0) assert(remote_marquee_tick(clock_ms) == (first_windows > 0));
                    draw();
                    bool changed = false;
                    for (int i = 0; i < FB_WIDTH * FB_HEIGHT; i++) {
                        if (!mask[i]) assert(g_backbuffer[i] == before[i]);
                        else if (g_backbuffer[i] != before[i]) changed = true;
                    }
                    if (first_windows && sample == 0) { assert(changed); animated++; }
                    renders++;
                }
                renders++;

            }
        }
    }
    assert(animated > 30);
    g_screen_on = false;
    assert(!remote_marquee_tick(clock_ms + 100000));
    printf("PASS: %d settings renders, %d scrolling pages, 7 languages/3 sizes; value pixels fixed, no overlap, screen-off gate\n", renders, animated);
}
