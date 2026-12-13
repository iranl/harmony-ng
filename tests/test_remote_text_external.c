#include "remote/remote_fb.h"
#include "remote/remote_i18n.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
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
    if (!expected) {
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
