/* Export the checked-in glyph tables as the USB asset without a build-time Pillow dependency.
 * generate_font.py --binary writes the same format when regenerating from DejaVu. */
#include "font_aa.h"
#include "remote/remote_font_he.h"
#include <stdint.h>
#include <stdio.h>
static void byte(FILE *f, unsigned v) {
    fputc(v & 255, f);
}
static void u16(FILE *f, unsigned v) {
    byte(f, v);
    byte(f, v >> 8);
}
static void u32(FILE *f, uint32_t v) {
    u16(f, v);
    u16(f, v >> 16);
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    FILE *f = fopen(argv[1], "wb");
    if (!f) return 1;
    const font_aa_t *fonts[] = {&he_font_10, &he_font_15, &he_font_19, &he_font_22, &he_font_25, &he_font_29};
    const size_t lengths[] = {sizeof(he_data_10), sizeof(he_data_15), sizeof(he_data_19),
                              sizeof(he_data_22), sizeof(he_data_25), sizeof(he_data_29)};
    size_t count = sizeof(he_codepoints) / sizeof(he_codepoints[0]);
    fwrite("HNGFNT1\0", 1, 8, f);
    u32(f, 6);
    u32(f, count);
    for (size_t i = 0; i < count; i++)
        u32(f, he_codepoints[i]);
    for (size_t i = 0; i < 6; i++) {
        byte(f, fonts[i]->height);
        byte(f, fonts[i]->ascent);
        u16(f, count);
        u32(f, lengths[i]);
        for (size_t j = 0; j < count; j++) {
            const glyph_aa_t *g = &fonts[i]->glyphs[j];
            byte(f, g->w);
            byte(f, g->h);
            byte(f, (uint8_t)g->ox);
            byte(f, (uint8_t)g->oy);
            byte(f, g->adv);
            u16(f, g->offset);
        }
        fwrite(fonts[i]->alpha_data, 1, lengths[i], f);
    }
    int failed = ferror(f);
    return fclose(f) || failed;
}
