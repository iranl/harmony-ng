/* Renderer-private UTF-8 / Unicode bidi support. Firmware uses the USB-installed worker
 * and font asset; host/WASM previews embed the same vendor implementation and glyph tables.
 * SheenBidi is Apache-2.0 (see ../vendor/sheenbidi/LICENSE). */
#ifdef HARMONY_EXTERNAL_TEXT
#include "remote_text_client.inc"
#include "remote_font_loader.inc"
#else
#define SB_CONFIG_UNITY
#include "../vendor/sheenbidi/Source/SheenBidi.c"
#include "remote_font_he.h"
#endif

#define FB_TEXT_MAX 512

/* Decode one scalar, consuming one byte on malformed input. A truncated multibyte
 * suffix is replaced, never read beyond the NUL. Strings remain logical UTF-8 on disk/RF. */
static uint32_t text_next(const char **ptr) {
    const unsigned char *s = (const unsigned char *)*ptr;
    if (!*s) return 0;
    unsigned n;
    uint32_t cp, min;
    if (s[0] < 0x80) {
        *ptr += 1;
        return s[0];
    }
    if (s[0] >= 0xC2 && s[0] <= 0xDF) {
        n = 2;
        cp = s[0] & 31;
        min = 0x80;
    } else if (s[0] >= 0xE0 && s[0] <= 0xEF) {
        n = 3;
        cp = s[0] & 15;
        min = 0x800;
    } else if (s[0] >= 0xF0 && s[0] <= 0xF4) {
        n = 4;
        cp = s[0] & 7;
        min = 0x10000;
    } else {
        *ptr += 1;
        return 0xFFFD;
    }
    for (unsigned i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            *ptr += 1;
            return 0xFFFD;
        }
        cp = (cp << 6) | (s[i] & 63);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        *ptr += 1;
        return 0xFFFD;
    }
    *ptr += n;
    return cp;
}

static bool text_control(uint32_t cp) {
    return cp < 32 || cp == 0x7F || cp == 0x200E || cp == 0x200F || (cp >= 0x202A && cp <= 0x202E) ||
           (cp >= 0x2066 && cp <= 0x2069);
}

/* Output codepoints in screen order. The bounded arrays also cap allocations inside
 * SheenBidi. ASCII strings take the old fast path with no heap allocations. */
size_t fb_text_visual(const char *text, uint32_t *out, size_t cap) {
    if (!text || !out || !cap) return 0;
    uint32_t logical[FB_TEXT_MAX];
    size_t n = 0;
    bool bidi = false;
    while (*text && n < FB_TEXT_MAX && n < cap) {
        uint32_t cp = text_next(&text);
        if (cp == 0x85 || cp == 0x2028 || cp == 0x2029 || cp == '\n' || cp == '\r') cp = ' ';
        logical[n++] = cp;
        if (cp >= 0x590) bidi = true;
    }
    if (!n) return 0;
    if (!bidi) {
        memcpy(out, logical, n * sizeof(*out));
        return n;
    }
#ifdef HARMONY_EXTERNAL_TEXT
    size_t count = 0;
    if (text_reorder_external(logical, n, out, &count)) return count;
    /* Keep the remote usable without the USB package; never show reversed Hebrew. */
    for (size_t i = 0; i < n; i++) out[i] = logical[i] >= 0x590 ? '?' : logical[i];
    return n;
#else
    SBCodepointSequence seq = {SBStringEncodingUTF32, logical, n};
    SBAlgorithmRef alg = SBAlgorithmCreate(&seq);
    SBParagraphRef para = alg ? SBAlgorithmCreateParagraph(alg, 0, n, SBLevelDefaultLTR) : NULL;
    SBLineRef line = para ? SBParagraphCreateLine(para, 0, n) : NULL;
    size_t count = 0;
    if (line) {
        /* Mirroring belongs to the resolved level (parentheses in Hebrew, not numbers). */
        uint32_t mirrored[FB_TEXT_MAX];
        memcpy(mirrored, logical, n * sizeof(*out));
        SBMirrorLocatorRef ml = SBMirrorLocatorCreate();
        if (ml) {
            SBMirrorLocatorLoadLine(ml, line, logical);
            while (SBMirrorLocatorMoveNext(ml)) {
                const SBMirrorAgent *m = SBMirrorLocatorGetAgent(ml);
                if (m->index < n) mirrored[m->index] = m->mirror;
            }
            SBMirrorLocatorRelease(ml);
        }
        const SBRun *runs = SBLineGetRunsPtr(line);
        for (SBUInteger r = 0; r < SBLineGetRunCount(line); r++) {
            for (SBUInteger j = 0; j < runs[r].length && count < cap; j++) {
                size_t i = runs[r].offset + ((runs[r].level & 1) ? runs[r].length - 1 - j : j);
                if (i < n && !text_control(mirrored[i])) out[count++] = mirrored[i];
            }
        }
        SBLineRelease(line);
    } else {
        memcpy(out, logical, n * sizeof(*out));
        count = n;
    }
    if (para) SBParagraphRelease(para);
    if (alg) SBAlgorithmRelease(alg);
    return count;
#endif
}

static const glyph_aa_t *text_glyph(uint32_t cp, const font_aa_t **font) {
    if (cp >= 32 && cp <= 126) return &(*font)->glyphs[cp - 32];
#ifdef HARMONY_EXTERNAL_TEXT
    return text_external_glyph(cp, font);
#else
    const font_aa_t *he = (*font)->height <= 10   ? &he_font_10
                          : (*font)->height <= 16 ? &he_font_15
                          : (*font)->height <= 19 ? &he_font_19
                          : (*font)->height <= 22 ? &he_font_22
                          : (*font)->height <= 25 ? &he_font_25
                                                  : &he_font_29;
    *font = he;
    size_t count = sizeof(he_codepoints) / sizeof(he_codepoints[0]);
    for (size_t i = 0; i < count; i++)
        if (he_codepoints[i] == cp) return &he->glyphs[i];
    return &he->glyphs[count - 1]; /* visible replacement, not silent byte-wise gaps */
#endif
}

/* Latin theme glyphs use allocation-free mask dilation for the global bold
 * choice. Hebrew and accented fallback glyphs keep their existing font banks. */
static int text_theme_bold(uint32_t cp, const glyph_aa_t *glyph) {
    return g_list_text_bold && cp > 32 && cp <= 126 && glyph->w && glyph->h;
}

bool fb_text_support_available(void) {
#ifdef HARMONY_EXTERNAL_TEXT
    return text_fonts_ready() && text_worker_ready();
#else
    return true;
#endif
}

static size_t text_prefix(const char *text, size_t max_bytes) {
    const char *p = text;
    size_t valid = 0;
    while (*p) {
        const char *before = p;
        uint32_t cp = text_next(&p);
        if ((size_t)(p - text) > max_bytes || cp == 0xFFFD) break;
        valid = (size_t)(p - text);
        if (p == before) break;
    }
    return valid;
}

static size_t text_prev(const char *s, size_t n) {
    if (!n) return 0;
    n--;
    while (n && (((unsigned char)s[n] & 0xC0) == 0x80))
        n--;
    return n;
}

/* Called only during startup/settings application, never from glyph lookup. */
void fb_prepare_text_weight(void) {
#ifdef HARMONY_EXTERNAL_TEXT
    if (g_list_text_bold) pthread_once(&text_bold_once, text_bold_load);
#endif
}

bool fb_text_bold_available(void) {
#ifdef HARMONY_EXTERNAL_TEXT
    return text_bold_bank.valid != 0;
#else
    return false; /* Embedded previews have the regular fallback bank only. */
#endif
}
