/*
 * test_remote_logo_crop.c - A wide logo with transparent margins, fitted to a grid tile
 * (blit_png_logo with fit), is cropped to its ink before scaling. The crop keeps the source's
 * row stride; the fast scaler indexed the cropped rows by the cropped width, so logos such as
 * SHIELD TV and Chromecast came out as sheared noise. A solid red bar must stay solid, both
 * when the ink shrinks by at most 2 (fast path) and by more (slow path).
 */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "remote/remote_fb.h"
#include "remote/remote_state.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../tools/remote_render/stb_image_write.h"

static char g_dir[256];

/* A w x h transparent image with a solid red bar at (bx, by), bw x bh, fitted to 58 x 40 */
static void check_bar(const char *name, int w, int h, int bx, int by, int bw, int bh) {
    char path[320];
    snprintf(path, sizeof(path), "%s/%s.png", g_dir, name);
    unsigned char *px = calloc((size_t)w * h, 4);
    assert(px);
    for (int y = by; y < by + bh; y++)
        for (int x = bx; x < bx + bw; x++) {
            unsigned char *p = px + (y * w + x) * 4;
            p[0] = 255; p[3] = 255;
        }
    assert(stbi_write_png(path, w, h, 4, px, w * 4));
    free(px);

    fb_clip_reset();
    memset(g_backbuffer, 0, sizeof(g_backbuffer));
    /* 58 x 40, as a theme's wide grid icon */
    assert(blit_png_logo(10, 10, 58, 40, path, true, false));
    int red = 0, other = 0;
    for (int y = 10; y < 50; y++)
        for (int x = 10; x < 68; x++) {
            uint16_t c = g_backbuffer[y * FB_WIDTH + x];
            if (c == 0) continue;
            if ((c >> 11) >= 28 && ((c >> 5) & 63) < 6 && (c & 31) < 4) red++;
            else other++;
        }
    unlink(path);
    /* The bar fills the width: 58 x about 17 rows, with only its anti-aliased edges in between */
    printf("[*] test_remote_logo_crop %s: %d red, %d other pixels\n", name, red, other);
    assert(red >= 58 * 14);
    assert(other <= 58 * 2 + 8);
}

int main(void) {
    const char *tmp = getenv("TMPDIR");
    snprintf(g_dir, sizeof(g_dir), "%s/remote_logo_crop_XXXXXX", (tmp && tmp[0]) ? tmp : "/tmp");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); return 1; }

    /* 70 x 20 ink in a 100 x 40 image, uneven margins: scales by less than 2 (fast path) */
    check_bar("fast", 100, 40, 18, 12, 70, 20);
    /* The same logo three times larger: 210 x 60 ink shrinks by more than 2 (slow path) */
    check_bar("slow", 300, 120, 54, 36, 210, 60);

    rmdir(g_dir);
    printf("[+] test_remote_logo_crop: a cropped wide logo scales from its own rows\n");
    return 0;
}
