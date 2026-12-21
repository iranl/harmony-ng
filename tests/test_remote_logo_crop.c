/*
 * test_remote_logo_crop.c - A wide logo with transparent margins, fitted to a grid tile
 * (blit_png_logo with fit), is cropped to its ink before scaling. The crop keeps the source's
 * row stride; the fast scaler indexed the cropped rows by the cropped width, so logos such as
 * SHIELD TV and Chromecast came out as sheared noise. A solid red bar must stay solid.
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

#define W 100
#define H 40

int main(void) {
    char path[64];
    snprintf(path, sizeof(path), "/tmp/remote_logo_crop_%d.png", (int)getpid());
    /* A red bar 70 x 20 in the middle of a transparent 100 x 40 image, with uneven margins */
    unsigned char *px = calloc((size_t)W * H, 4);
    assert(px);
    for (int y = 12; y < 32; y++)
        for (int x = 18; x < 88; x++) {
            unsigned char *p = px + (y * W + x) * 4;
            p[0] = 255; p[3] = 255;
        }
    assert(stbi_write_png(path, W, H, 4, px, W * 4));
    free(px);

    fb_clip_reset();
    memset(g_backbuffer, 0, sizeof(g_backbuffer));
    /* 58 x 40, as a theme's wide grid icon: the 70 x 20 ink scales by less than 2 (fast path) */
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
    printf("[*] test_remote_logo_crop: %d red, %d other pixels\n", red, other);
    assert(red >= 58 * 14);
    assert(other <= 58 * 2 + 8);
    printf("[+] test_remote_logo_crop: a cropped wide logo scales from its own rows\n");
    return 0;
}
