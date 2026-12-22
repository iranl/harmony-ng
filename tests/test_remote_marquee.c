#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_config.h"

static uint64_t clock_ms = 10000;
uint64_t __wrap_get_monotonic_ms(void) { return clock_ms; }
static uint16_t expected[FB_WIDTH * FB_HEIGHT];

static void check_frame(const char *text, bool rtl, int offset) {
    const int x = 50, y = 80, w = 65;
    int tw = fb_text_width_aa(text, &g_font_main);
    assert(tw > w);
    for (int i = 0; i < FB_WIDTH * FB_HEIGHT; i++) g_backbuffer[i] = 0x1234;
    fb_clip_reset();
    fb_clip_rows(84, 91); /* A partially visible row must not paint over the header. */
    /* Reference: an unbounded repeated strip, not a wrapped offset. */
    int pen = rtl ? x + w - tw + offset : x - offset;
    for (int copy = -4; copy <= 4; copy++)
        fb_draw_text_aa(pen + copy * (tw + 32), y, text, RGB_WHITE, &g_font_main);
    memcpy(expected, g_backbuffer, sizeof(expected));
    for (int i = 0; i < FB_WIDTH * FB_HEIGHT; i++) g_backbuffer[i] = 0x1234;
    remote_marquee_begin();
    assert(remote_marquee_draw(x, y, w, text, RGB_WHITE, &g_font_main, rtl));
    for (int py = 0; py < FB_HEIGHT; py++) for (int px = 0; px < FB_WIDTH; px++) {
        uint16_t want = (px >= x && px < x + w && py >= 84 && py < 91) ? expected[py * FB_WIDTH + px] : 0x1234;
        assert(g_backbuffer[py * FB_WIDTH + px] == want);
    }
    /* Horizontal clipping must be scoped, not leak into the next widget. */
    fb_clip_reset();
    fb_draw_text_aa(0, 0, "A", RGB_WHITE, &g_font_main);
    bool painted = false;
    for (int y0 = 0; y0 < g_font_main.height; y0++) for (int x0 = 0; x0 < 15; x0++)
        if (g_backbuffer[y0 * FB_WIDTH + x0] != 0x1234) painted = true;
    assert(painted);
}

int main(void) {
    g_list_text_bold = getenv("HARMONY_TEST_BOLD") != NULL;
    theme_load("classic");
    g_screen_on = true; g_current_view = VIEW_DEVICE_BROWSER; g_browse_dev = 0;
    g_key_hint_pending = false; g_notice_until_ms = 0;
    const char *texts[] = {"Long device command label", "בדיקת גלילה בעברית ארוכה"};
    for (int rtl = 0; rtl < 2; rtl++) {
        s_last_blank_time_ms++;
        clock_ms += 10000;
        uint64_t start = clock_ms;
        check_frame(texts[rtl], rtl, 0);
        assert(remote_marquee_wait_ms(start, 100) == 42);
        assert(!remote_marquee_tick(start + 41));
        assert(remote_marquee_wait_ms(start + 41, 100) == 1);
        assert(remote_marquee_tick(start + 42));
        assert(remote_marquee_wait_ms(start + 42, 100) == 0);
        /* 24 one-pixel updates in the first second, without endpoint holds. */
        for (int pixel = 1; pixel <= 24; pixel++) {
            uint64_t next = start + ((uint64_t)pixel * 1000 + 23) / 24;
            assert(!remote_marquee_tick(next - 1));
            assert(remote_marquee_wait_ms(next - 1, 100) == 1);
            clock_ms = next;
            assert(remote_marquee_tick(clock_ms));
            check_frame(texts[rtl], rtl, pixel);
            assert(!remote_marquee_tick(clock_ms));
            assert(remote_marquee_wait_ms(clock_ms, 100) >= 41);
            assert(remote_marquee_wait_ms(clock_ms, 100) <= 42);
        }
        int period = fb_text_width_aa(texts[rtl], &g_font_main) + 32;
        /* Both copies visible, exact wrap boundaries, and fractional lap time.
         * Compare every pixel against the repeated-strip reference. */
        int pixels[] = {period - 66, period - 33, period - 1, period,
                        period + 1, 2 * period - 1, 2 * period, 2 * period + 1};
        for (unsigned i = 0; i < sizeof(pixels) / sizeof(pixels[0]); i++) {
            clock_ms = start + ((uint64_t)pixels[i] * 1000 + 23) / 24;
            check_frame(texts[rtl], rtl, pixels[i]);
            assert(!remote_marquee_tick(clock_ms));
            assert(remote_marquee_wait_ms(clock_ms, 100) >= 41);
        }
        /* A slow frame catches up to real time rather than slowing the strip. */
        clock_ms = start + 3 * (uint64_t)period * 1000 / 24 + 250;
        check_frame(texts[rtl], rtl, (int)((clock_ms - start) * 24 / 1000));

    }
    /* Short labels do not schedule redraws. */
    remote_marquee_begin();
    assert(!remote_marquee_draw(10, 60, 200, "Short", RGB_WHITE, &g_font_main, false));
    assert(!remote_marquee_tick(clock_ms + 100000));
    assert(remote_marquee_wait_ms(clock_ms + 100000, 100) == 100);
    /* No idle extension, activity state change or animation while asleep. */
    check_frame(texts[0], false, 0);
    g_screen_on = false;
    assert(!remote_marquee_tick(clock_ms + 100000));
    assert(remote_marquee_wait_ms(clock_ms + 100000, 100) == 100);
    g_screen_on = true; s_last_blank_time_ms++;
    check_frame(texts[0], false, 0);
    g_menu_open = true;
    assert(!remote_marquee_tick(clock_ms + 100000));
    assert(remote_marquee_wait_ms(clock_ms + 100000, 100) == 100);
    g_menu_open = false;
    check_frame(texts[0], false, 0);
    g_is_syncing_config = true;
    assert(!remote_marquee_tick(clock_ms + 100000));
    assert(remote_marquee_wait_ms(clock_ms + 100000, 100) == 100);
    g_is_syncing_config = false;
    check_frame(texts[0], false, 0);
    g_touch_is_down = true;
    assert(!remote_marquee_tick(clock_ms + 100000));
    assert(remote_marquee_wait_ms(clock_ms + 100000, 100) == 100);
    g_touch_is_down = false;
    check_frame(texts[0], false, 0);
    g_current_view = VIEW_NUMPAD;
    assert(!remote_marquee_tick(clock_ms + 100000));
    assert(remote_marquee_wait_ms(clock_ms + 100000, 100) == 100);
    g_current_view = VIEW_DEVICE_BROWSER;
    check_frame(texts[0], false, 0);
    /* Exercise the actual command and activity renderers, not just the helper. */
    g_last_activity_time = 12345;
    g_has_hub_config = true;
    g_rf_device_count = 1;
    strcpy(g_rf_devices[0].id, "18");
    strcpy(g_rf_devices[0].name, "Receiver");
    store_rf_dev_cmd(0, 0, "LongCommandLabelName");
    g_list_text_size = 3; theme_apply_list_text_size();
    g_browse_dev = 0; g_browse_sel = 0;
    g_rf_button_count = 1;
    strcpy(g_rf_buttons[0].context_id, "1");
    strcpy(g_active_activity_id, "1");
    g_rf_buttons[0].context_type = RF_CTYPE_SCREEN_BTN;
    strcpy(g_rf_buttons[0].label, "A very long activity button label which cannot fit in the row");
    for (int flat = 0; flat < 2; flat++) {
        g_theme.flat_rows = flat;
        for (int which = 0; which < 4; which++) {
            g_current_view = which == 0 ? VIEW_DEVICE_BROWSER : VIEW_DEVICES;
            g_rf_buttons[0].width = which > 0 ? which - 1 : 0;
            s_last_blank_time_ms++;
            clock_ms += 10000;
            remote_marquee_begin();
            if (which == 0) render_device_browser_view(); else render_devices_screen();
            memcpy(expected, g_backbuffer, sizeof(expected));
            clock_ms += 1500;
            assert(remote_marquee_tick(clock_ms));
            remote_marquee_begin();
            if (which == 0) render_device_browser_view(); else render_devices_screen();
            assert(memcmp(expected, g_backbuffer, sizeof(expected)) != 0);
            assert(g_last_activity_time == 12345);
        }
    }
    puts("PASS: continuous 24 px/s LTR/RTL strip, seamless wrap pixels, 41/42 ms pacing, clipping, screen/overlay/touch gates, list/button renderers; idle unchanged");
}
