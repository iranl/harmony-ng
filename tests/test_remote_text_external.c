#include "remote/remote_fb.h"
#include "remote/remote_i18n.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "remote/remote_ui.h"
#include "remote/remote_state.h"
time_t __wrap_ui_wall_time(void) { return 1700000000; }

static void check_english_layout(void) {
    g_fb_mem = calloc(1, FB_SIZE);
    unsigned char *english = malloc(FB_SIZE);
    assert(g_fb_mem && english);
    g_fb_size = FB_SIZE;
    g_rf_fd = -1;
    g_screen_on = true;
    const settings_subview_t pages[] = {
        SETTINGS_VIEW_CATEGORIES, SETTINGS_VIEW_DISPLAY, SETTINGS_VIEW_TOUCH
    };
    for (int size = 0; size < 3; size++) {
        theme_apply_font_size(size);
        for (unsigned i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
            g_settings_subview = pages[i];
            g_language = REMOTE_LANG_EN;
            memset(g_fb_mem, 0, FB_SIZE);
            render_settings_screen();
            memcpy(english, g_fb_mem, FB_SIZE);
            g_language = REMOTE_LANG_HE;
            memset(g_fb_mem, 0, FB_SIZE);
            render_settings_screen();
            assert(memcmp(english, g_fb_mem, FB_SIZE) == 0);
        }
        header_layout_t en, he;
        g_language = REMOTE_LANG_EN;
        header_layout(&en);
        memset(g_fb_mem, 0, FB_SIZE);
        render_header();
        memcpy(english, g_fb_mem, FB_SIZE);
        g_language = REMOTE_LANG_HE;
        header_layout(&he);
        memset(g_fb_mem, 0, FB_SIZE);
        render_header();
        assert(en.link_x == he.link_x && en.link_w == he.link_w);
        assert(memcmp(english, g_fb_mem, FB_SIZE) == 0);
    }
    free(english);
    free(g_fb_mem);
    g_fb_mem = NULL;
}

int main(int argc, char **argv) {
    int fails_after_start = argc > 1 && !strcmp(argv[1], "fails-after-start");
    int expected = argc > 1 && (!strcmp(argv[1], "ready") || fails_after_start);
    assert(fb_text_support_available() == expected);
    g_language = REMOTE_LANG_HE;
    if (fails_after_start) {
        uint32_t out[512];
        fb_text_visual("שלום", out, 512);
        assert(!fb_text_support_available());
        expected = 0;
    }
    assert(remote_lang_is_rtl() == (bool)expected);
    g_language = REMOTE_LANG_EN;
    assert(!remote_lang_is_rtl());
    g_language = REMOTE_LANG_HE;
    if (!expected) {
        check_english_layout();
        assert(!strcmp(tr(STR_LANGUAGE), "Language"));
        assert(g_language == REMOTE_LANG_HE); /* no settings loss on fallback */
        for (int i = 0; i < 1000; i++) {
            uint32_t out[512];
            fb_text_visual("שלום 123", out, 512);
            fb_draw_text_aa(0, 0, "שלום", 0xffff, &g_font_main);
        }
    } else {
        assert(strcmp(tr(STR_LANGUAGE), "Language"));
        for (int i = 0; i < 1000; i++) {
            uint32_t out[512];
            assert(fb_text_visual("שלום", out, 512) == 4);
            assert(out[0] == 0x5dd && out[3] == 0x5e9);
        }
    }
    puts("PASS: external text support and bounded fallback");
    return 0;
}
