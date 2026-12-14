/* HNGFNT1: little-endian USB font asset, independent of pointers and compiler packing.
 * Validate the entire file before publishing any font pointers. */
#ifndef REMOTE_FONT_PATH
#define REMOTE_FONT_PATH "/data/remote_fonts_v1.bin"
#endif
static pthread_once_t text_font_once = PTHREAD_ONCE_INIT;
static uint32_t text_font_cps[512];
static font_aa_t text_fonts[6];
static size_t text_font_count;
static int text_font_valid;
static unsigned text_u16(const unsigned char *p) {
    return p[0] | ((unsigned)p[1] << 8);
}
static uint32_t text_u32(const unsigned char *p) {
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int text_read(FILE *f, void *p, size_t n) {
    return fread(p, 1, n, f) == n;
}
static void text_fonts_load(void) {
    FILE *f = fopen(REMOTE_FONT_PATH, "rb");
    if (!f) return;
    unsigned char head[16];
    if (!text_read(f, head, 16) || memcmp(head, "HNGFNT1\0", 8) || text_u32(head + 8) != 6) goto fail;
    size_t count = text_u32(head + 12);
    if (!count || count > 512) goto fail;
    for (size_t i = 0; i < count; i++) {
        unsigned char cp[4];
        if (!text_read(f, cp, 4)) goto fail;
        text_font_cps[i] = text_u32(cp);
        if (text_font_cps[i] > 0x10ffff || (text_font_cps[i] >= 0xd800 && text_font_cps[i] <= 0xdfff))
            goto fail;
    }
    if (text_font_cps[count - 1] != 0xfffd) goto fail;
    const unsigned heights[] = {10, 15, 19, 22, 25, 29};
    for (size_t i = 0; i < 6; i++) {
        unsigned char fh[8];
        if (!text_read(f, fh, 8) || fh[0] != heights[i] || fh[1] > fh[0] || text_u16(fh + 2) != count)
            goto fail;
        size_t bytes = text_u32(fh + 4);
        if (!bytes || bytes > 65535) goto fail;
        glyph_aa_t *glyphs = calloc(count, sizeof(*glyphs));
        unsigned char *data = malloc(bytes);
        text_fonts[i] = (font_aa_t){fh[0], fh[1], glyphs, data};
        if (!glyphs || !data) goto fail;
        for (size_t j = 0; j < count; j++) {
            unsigned char g[7];
            if (!text_read(f, g, 7)) goto fail;
            glyphs[j] = (glyph_aa_t){g[0], g[1], (int8_t)g[2], (int8_t)g[3], g[4], text_u16(g + 5)};
            if ((size_t)glyphs[j].offset + (size_t)g[0] * g[1] > bytes) goto fail;
        }
        if (!text_read(f, data, bytes)) goto fail;
    }
    if (fgetc(f) != EOF || ferror(f)) goto fail;
    fclose(f);
    text_font_count = count;
    text_font_valid = 1;
    return;
fail:
    fclose(f);
    for (size_t i = 0; i < 6; i++) {
        free((void *)text_fonts[i].glyphs);
        free((void *)text_fonts[i].alpha_data);
        memset(&text_fonts[i], 0, sizeof(text_fonts[i]));
    }
}
static int text_fonts_ready(void) {
    pthread_once(&text_font_once, text_fonts_load);
    return text_font_valid;
}
static const glyph_aa_t *text_external_glyph(uint32_t cp, const font_aa_t **font) {
    if (!text_fonts_ready()) return &(*font)->glyphs['?' - 32];
    unsigned h = (*font)->height;
    size_t i = h <= 10 ? 0 : h <= 16 ? 1 : h <= 19 ? 2 : h <= 22 ? 3 : h <= 25 ? 4 : 5;
    *font = &text_fonts[i];
    for (size_t j = 0; j < text_font_count; j++)
        if (text_font_cps[j] == cp) return &text_fonts[i].glyphs[j];
    return &text_fonts[i].glyphs[text_font_count - 1];
}
