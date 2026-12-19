/* HNGFNT1: little-endian USB font asset, independent of pointers and compiler packing.
 * Validate the entire file before publishing any font pointers. */
#ifndef REMOTE_FONT_PATH
#define REMOTE_FONT_PATH "/data/remote_fonts_v1.bin"
#endif
typedef struct {
    uint32_t cps[512];
    font_aa_t fonts[6];
    size_t count;
    int valid;
} text_font_bank_t;
static text_font_bank_t text_regular_bank, text_bold_bank;
static pthread_once_t text_font_once = PTHREAD_ONCE_INIT;
static pthread_once_t text_bold_once = PTHREAD_ONCE_INIT;
#ifndef REMOTE_BOLD_FONT_PATH
#define REMOTE_BOLD_FONT_PATH "/data/remote_fonts_bold_v1.bin"
#endif
static unsigned text_u16(const unsigned char *p) {
    return p[0] | ((unsigned)p[1] << 8);
}
static uint32_t text_u32(const unsigned char *p) {
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int text_read(FILE *f, void *p, size_t n) {
    return fread(p, 1, n, f) == n;
}
static void text_fonts_load_bank(text_font_bank_t *bank, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return;
    unsigned char head[16];
    if (!text_read(f, head, 16) || memcmp(head, "HNGFNT1\0", 8) || text_u32(head + 8) != 6) goto fail;
    size_t count = text_u32(head + 12);
    if (!count || count > 512) goto fail;
    for (size_t i = 0; i < count; i++) {
        unsigned char cp[4];
        if (!text_read(f, cp, 4)) goto fail;
        bank->cps[i] = text_u32(cp);
        if (bank->cps[i] > 0x10ffff || (bank->cps[i] >= 0xd800 && bank->cps[i] <= 0xdfff))
            goto fail;
    }
    if (bank->cps[count - 1] != 0xfffd) goto fail;
    const unsigned heights[] = {10, 15, 19, 22, 25, 29};
    for (size_t i = 0; i < 6; i++) {
        unsigned char fh[8];
        if (!text_read(f, fh, 8) || fh[0] != heights[i] || fh[1] > fh[0] || text_u16(fh + 2) != count)
            goto fail;
        size_t bytes = text_u32(fh + 4);
        if (!bytes || bytes > 65535) goto fail;
        glyph_aa_t *glyphs = calloc(count, sizeof(*glyphs));
        unsigned char *data = malloc(bytes);
        bank->fonts[i] = (font_aa_t){fh[0], fh[1], glyphs, data};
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
    bank->count = count;
    bank->valid = 1;
    return;
fail:
    fclose(f);
    for (size_t i = 0; i < 6; i++) {
        free((void *)bank->fonts[i].glyphs);
        free((void *)bank->fonts[i].alpha_data);
        memset(&bank->fonts[i], 0, sizeof(bank->fonts[i]));
    }
}
static void text_fonts_load(void) { text_fonts_load_bank(&text_regular_bank, REMOTE_FONT_PATH); }
static void text_bold_load(void) { text_fonts_load_bank(&text_bold_bank, REMOTE_BOLD_FONT_PATH); }
static int text_fonts_ready(void) {
    pthread_once(&text_font_once, text_fonts_load);
    return text_regular_bank.valid;
}
static const glyph_aa_t *text_external_glyph(uint32_t cp, const font_aa_t **font) {
    if (!text_fonts_ready()) return &(*font)->glyphs['?' - 32];
    text_font_bank_t *bank = &text_regular_bank;
    if (g_list_text_bold) {
        pthread_once(&text_bold_once, text_bold_load);
        if (text_bold_bank.valid) bank = &text_bold_bank;
    }
    unsigned h = (*font)->height;
    size_t i = h <= 10 ? 0 : h <= 16 ? 1 : h <= 19 ? 2 : h <= 22 ? 3 : h <= 25 ? 4 : 5;
    *font = &bank->fonts[i];
    for (size_t j = 0; j < bank->count; j++)
        if (bank->cps[j] == cp) return &bank->fonts[i].glyphs[j];
    return &bank->fonts[i].glyphs[bank->count - 1];
}
