#define STBI_ONLY_PNG
/* Refuse images wider or taller than this before decoding them. A custom icon is limited in
   bytes only (16 KB) and a flat PNG compresses about 700:1, so a small file could declare
   thousands of pixels per side and be decoded (and cached) at that size: 34 MB for 3000x3000.
   The largest image drawn is the 240x320 wallpaper; icons are drawn at 70 px at most. */
#define STBI_MAX_DIMENSIONS 512
#define STBI_NO_FAILURE_STRINGS
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "remote_fb.h"
#include "remote_text.inc"

uint16_t g_backbuffer[FB_WIDTH * FB_HEIGHT];
uint16_t g_bg_wallpaper[FB_WIDTH * FB_HEIGHT];
bool g_has_wallpaper = false;

/* Full 8x8 ASCII Font (Characters 32 to 126) */
static const uint8_t g_font_8x8[95][8] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* 32   */
    {0x18, 0x3C, 0x3C, 0x18, 0x18, 0x00, 0x18, 0x00}, /* 33 ! */
    {0x66, 0x66, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00}, /* 34 " */
    {0x6C, 0x6C, 0xFE, 0x6C, 0xFE, 0x6C, 0x6C, 0x00}, /* 35 # */
    {0x18, 0x3E, 0x60, 0x3C, 0x06, 0x7C, 0x18, 0x00}, /* 36 $ */
    {0x00, 0x63, 0x66, 0x0C, 0x18, 0x33, 0x63, 0x00}, /* 37 % */
    {0x30, 0x48, 0x30, 0x54, 0x66, 0x44, 0x3A, 0x00}, /* 38 & */
    {0x18, 0x18, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00}, /* 39 ' */
    {0x0C, 0x18, 0x30, 0x30, 0x30, 0x18, 0x0C, 0x00}, /* 40 ( */
    {0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x18, 0x30, 0x00}, /* 41 ) */
    {0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00}, /* 42 * */
    {0x00, 0x18, 0x18, 0x7E, 0x18, 0x18, 0x00, 0x00}, /* 43 + */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x30}, /* 44 , */
    {0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00}, /* 45 - */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00}, /* 46 . */
    {0x06, 0x0C, 0x18, 0x30, 0x60, 0xC0, 0x80, 0x00}, /* 47 / */
    {0x3C, 0x66, 0x6E, 0x7E, 0x76, 0x66, 0x3C, 0x00}, /* 48 0 */
    {0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x7E, 0x00}, /* 49 1 */
    {0x3C, 0x66, 0x06, 0x1C, 0x30, 0x66, 0x7E, 0x00}, /* 50 2 */
    {0x3C, 0x66, 0x06, 0x1C, 0x06, 0x66, 0x3C, 0x00}, /* 51 3 */
    {0x0E, 0x1E, 0x36, 0x66, 0x7F, 0x06, 0x0F, 0x00}, /* 52 4 */
    {0x7E, 0x60, 0x7C, 0x06, 0x06, 0x66, 0x3C, 0x00}, /* 53 5 */
    {0x1C, 0x30, 0x60, 0x7C, 0x66, 0x66, 0x3C, 0x00}, /* 54 6 */
    {0x7E, 0x66, 0x0C, 0x18, 0x18, 0x18, 0x18, 0x00}, /* 55 7 */
    {0x3C, 0x66, 0x66, 0x3C, 0x66, 0x66, 0x3C, 0x00}, /* 56 8 */
    {0x3C, 0x66, 0x66, 0x3E, 0x06, 0x0C, 0x38, 0x00}, /* 57 9 */
    {0x00, 0x18, 0x18, 0x00, 0x18, 0x18, 0x00, 0x00}, /* 58 : */
    {0x00, 0x18, 0x18, 0x00, 0x18, 0x18, 0x30, 0x00}, /* 59 ; */
    {0x06, 0x0C, 0x18, 0x30, 0x18, 0x0C, 0x06, 0x00}, /* 60 < */
    {0x00, 0x00, 0x7E, 0x00, 0x7E, 0x00, 0x00, 0x00}, /* 61 = */
    {0x60, 0x30, 0x18, 0x0C, 0x18, 0x30, 0x60, 0x00}, /* 62 > */
    {0x3C, 0x66, 0x0C, 0x18, 0x18, 0x00, 0x18, 0x00}, /* 63 ? */
    {0x3C, 0x66, 0x6E, 0x6E, 0x60, 0x62, 0x3C, 0x00}, /* 64 @ */
    {0x18, 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x00}, /* 65 A */
    {0x7C, 0x66, 0x66, 0x7C, 0x66, 0x66, 0x7C, 0x00}, /* 66 B */
    {0x3C, 0x66, 0x60, 0x60, 0x60, 0x66, 0x3C, 0x00}, /* 67 C */
    {0x78, 0x6C, 0x66, 0x66, 0x66, 0x6C, 0x78, 0x00}, /* 68 D */
    {0x7E, 0x60, 0x60, 0x7C, 0x60, 0x60, 0x7E, 0x00}, /* 69 E */
    {0x7E, 0x60, 0x60, 0x7C, 0x60, 0x60, 0x60, 0x00}, /* 70 F */
    {0x3C, 0x66, 0x60, 0x6E, 0x66, 0x66, 0x3C, 0x00}, /* 71 G */
    {0x66, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x00}, /* 72 H */
    {0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00}, /* 73 I */
    {0x0E, 0x06, 0x06, 0x06, 0x66, 0x66, 0x3C, 0x00}, /* 74 J */
    {0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0x00}, /* 75 K */
    {0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x7E, 0x00}, /* 76 L */
    {0x63, 0x77, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x00}, /* 77 M */
    {0x66, 0x76, 0x7E, 0x7E, 0x6E, 0x66, 0x66, 0x00}, /* 78 N */
    {0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00}, /* 79 O */
    {0x7C, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0x00}, /* 80 P */
    {0x3C, 0x66, 0x66, 0x66, 0x6E, 0x3C, 0x0E, 0x00}, /* 81 Q */
    {0x7C, 0x66, 0x66, 0x7C, 0x78, 0x6C, 0x66, 0x00}, /* 82 R */
    {0x3C, 0x66, 0x60, 0x3C, 0x06, 0x66, 0x3C, 0x00}, /* 83 S */
    {0x7E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00}, /* 84 T */
    {0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00}, /* 85 U */
    {0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x18, 0x00}, /* 86 V */
    {0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00}, /* 87 W */
    {0x66, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0x00}, /* 88 X */
    {0x66, 0x66, 0x66, 0x3C, 0x18, 0x18, 0x18, 0x00}, /* 89 Y */
    {0x7E, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x7E, 0x00}, /* 90 Z */
    {0x3C, 0x30, 0x30, 0x30, 0x30, 0x30, 0x3C, 0x00}, /* 91 [ */
    {0xC0, 0x60, 0x30, 0x18, 0x0C, 0x06, 0x02, 0x00}, /* 92 \ */
    {0x3C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3C, 0x00}, /* 93 ] */
    {0x10, 0x38, 0x6C, 0xC6, 0x00, 0x00, 0x00, 0x00}, /* 94 ^ */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF}, /* 95 _ */
    {0x18, 0x18, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00}, /* 96 ` */
    {0x00, 0x00, 0x3C, 0x06, 0x3E, 0x66, 0x3E, 0x00}, /* 97 a */
    {0x60, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x7C, 0x00}, /* 98 b */
    {0x00, 0x00, 0x3C, 0x66, 0x60, 0x66, 0x3C, 0x00}, /* 99 c */
    {0x06, 0x06, 0x3E, 0x66, 0x66, 0x66, 0x3E, 0x00}, /* 100 d */
    {0x00, 0x00, 0x3C, 0x66, 0x7E, 0x60, 0x3C, 0x00}, /* 101 e */
    {0x0C, 0x18, 0x3E, 0x18, 0x18, 0x18, 0x18, 0x00}, /* 102 f */
    {0x00, 0x00, 0x3E, 0x66, 0x66, 0x3E, 0x06, 0x3C}, /* 103 g */
    {0x60, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x66, 0x00}, /* 104 h */
    {0x18, 0x00, 0x38, 0x18, 0x18, 0x18, 0x3C, 0x00}, /* 105 i */
    {0x06, 0x00, 0x0E, 0x06, 0x06, 0x66, 0x3C, 0x00}, /* 106 j */
    {0x60, 0x60, 0x66, 0x6C, 0x78, 0x6C, 0x66, 0x00}, /* 107 k */
    {0x38, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00}, /* 108 l */
    {0x00, 0x00, 0x66, 0x7F, 0x7F, 0x6B, 0x63, 0x00}, /* 109 m */
    {0x00, 0x00, 0x7C, 0x66, 0x66, 0x66, 0x66, 0x00}, /* 110 n */
    {0x00, 0x00, 0x3C, 0x66, 0x66, 0x66, 0x3C, 0x00}, /* 111 o */
    {0x00, 0x00, 0x7C, 0x66, 0x66, 0x7C, 0x60, 0x60}, /* 112 p */
    {0x00, 0x00, 0x3E, 0x66, 0x66, 0x3E, 0x06, 0x06}, /* 113 q */
    {0x00, 0x00, 0x7C, 0x66, 0x60, 0x60, 0x60, 0x00}, /* 114 r */
    {0x00, 0x00, 0x3E, 0x60, 0x3C, 0x06, 0x7C, 0x00}, /* 115 s */
    {0x18, 0x18, 0x7E, 0x18, 0x18, 0x18, 0x0E, 0x00}, /* 116 t */
    {0x00, 0x00, 0x66, 0x66, 0x66, 0x66, 0x3E, 0x00}, /* 117 u */
    {0x00, 0x00, 0x66, 0x66, 0x66, 0x3C, 0x18, 0x00}, /* 118 v */
    {0x00, 0x00, 0x63, 0x6B, 0x7F, 0x3E, 0x36, 0x00}, /* 119 w */
    {0x00, 0x00, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x00}, /* 120 x */
    {0x00, 0x00, 0x66, 0x66, 0x66, 0x3E, 0x06, 0x3C}, /* 121 y */
    {0x00, 0x00, 0x7E, 0x0C, 0x18, 0x30, 0x7E, 0x00}, /* 122 z */
    {0x0E, 0x18, 0x18, 0x70, 0x18, 0x18, 0x0E, 0x00}, /* 123 { */
};

/* Rows drawing may write: [g_clip_y0, g_clip_y1) */
static int g_clip_y0 = 0, g_clip_y1 = FB_HEIGHT;
static int s_text_x0 = 0, s_text_x1 = FB_WIDTH;

void fb_clip_rows(int y0, int y1) {
    g_clip_y0 = y0 < 0 ? 0 : y0;
    g_clip_y1 = y1 > FB_HEIGHT ? FB_HEIGHT : y1;
}

void fb_clip_reset(void) {
    g_clip_y0 = 0;
    g_clip_y1 = FB_HEIGHT;
}

void fb_fill_rect(int x, int y, int w, int h, uint16_t color) {
    if (w <= 0 || h <= 0) return;
    /* Widen before addition so even extreme off-screen rectangles are safe. */
    int64_t right = (int64_t)x + w, bottom = (int64_t)y + h;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < g_clip_y0 ? g_clip_y0 : y;
    int x1 = right < FB_WIDTH ? (int)right : FB_WIDTH;
    int y1 = bottom < g_clip_y1 ? (int)bottom : g_clip_y1;
    if (x0 >= x1 || y0 >= y1) return;
    for (int row = y0; row < y1; row++) {
        uint16_t *p = &g_backbuffer[row * FB_WIDTH + x0];
        for (int col = x0; col < x1; col++) *p++ = color;
    }
}

void fb_draw_rect(int x, int y, int w, int h, uint16_t color) {
    fb_fill_rect(x, y, w, 1, color);
    fb_fill_rect(x, y + h - 1, w, 1, color);
    fb_fill_rect(x, y, 1, h, color);
    fb_fill_rect(x + w - 1, y, 1, h, color);
}

void fb_draw_cog(int cx, int cy, uint16_t color) {
    fb_fill_rect(cx - 4, cy - 4, 9, 9, color);
    fb_fill_rect(cx - 2, cy - 7, 5, 3, color);
    fb_fill_rect(cx - 2, cy + 5, 5, 3, color);
    fb_fill_rect(cx - 7, cy - 2, 3, 5, color);
    fb_fill_rect(cx + 5, cy - 2, 3, 5, color);
    fb_fill_rect(cx - 5, cy - 5, 3, 3, color);
    fb_fill_rect(cx + 3, cy - 5, 3, 3, color);
    fb_fill_rect(cx - 5, cy + 3, 3, 3, color);
    fb_fill_rect(cx + 3, cy + 3, 3, 3, color);
    fb_fill_rect(cx - 1, cy - 1, 3, 3, RGB_BG);
}

void fb_draw_char(int x, int y, char c, uint16_t fg, uint16_t bg, int scale) {
    if ((uint8_t)c < 32 || (uint8_t)c > 126) return;
    const uint8_t *glyph = g_font_8x8[(uint8_t)c - 32];
    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        /* Keep the fixed 8-pixel cell used by status badges. */
        if (g_list_text_bold) bits |= bits >> 1;
        for (int col = 0; col < 8; col++) {
            uint16_t color = (bits & (1 << (7 - col))) ? fg : bg;
            if (color != bg || bg != 0) {
                fb_fill_rect(x + col * scale, y + row * scale, scale, scale, color);
            }
        }
    }
}

void fb_draw_text(int x, int y, const char *text, uint16_t fg, uint16_t bg, int scale) {
    uint32_t visual[FB_TEXT_MAX];
    size_t n = fb_text_visual(text, visual, FB_TEXT_MAX);
    for (size_t i = 0; i < n; i++) {
        uint32_t cp = visual[i];
        if (cp >= 32 && cp <= 126) {
            fb_draw_char(x, y, (char)cp, fg, bg, scale);
        } else {
            font_aa_t small = g_font_main;
            small.height = 10;
            const font_aa_t *font = &small;
            const glyph_aa_t *g = text_glyph(cp, &font);
            /* Existing bitmap-label positions use an 8px cell. Fit the Hebrew mask
             * in that cell; the main AA paths use its full proportional metrics. */
            for (int row=0; row<8; row++) for (int col=0; col<8; col++) {
                int sx=col*g->w/8, sy=row*g->h/8;
                if (g->w && g->h && font->alpha_data[g->offset+sy*g->w+sx]>=96)
                    fb_fill_rect(x+col*scale,y+row*scale,scale,scale,fg);
                else if (bg) fb_fill_rect(x+col*scale,y+row*scale,scale,scale,bg);
            }
        }
        x += 8 * scale;
    }
}

int fb_text_width_aa(const char *text, const font_aa_t *font) {
    if (!text || !font) return 0;
    int w=0;
    while (*text) {
        uint32_t cp=text_next(&text);
        if (cp == 0x85 || cp == 0x2028 || cp == 0x2029 || cp == '\n' || cp == '\r') cp = ' ';
        if (text_control(cp)) continue;
        const font_aa_t *f=font;
        const glyph_aa_t *glyph = text_glyph(cp, &f);
        w += glyph->adv + text_theme_bold(cp, glyph);
    }
    return w;
}

/* Fit in pixels, truncating only at UTF-8 scalar boundaries. In an RTL paragraph
 * the logical trailing ellipsis is correctly placed on the visual left by bidi. */
const char *fb_fit_text_aa(char *out, size_t size, const char *text, const font_aa_t *font, int max_w) {
    if (!size) return out;
    if (!text) text="";
    size_t n=text_prefix(text,size-1);
    bool complete=text[n]==0;
    memmove(out,text,n); out[n]=0;
    if (fb_text_width_aa(out,font)<=max_w && complete) return out;
    if (size<4) { out[0]=0; return out; }
    n=text_prefix(out,size-4);
    for (;;) {
        while (n>0 && out[n-1]==' ') n--;
        strcpy(out+n,"...");
        if (fb_text_width_aa(out,font)<=max_w) return out;
        if (!n) { out[0]=0; return out; }
        n=text_prev(out,n);
    }
}

static void draw_visual_aa(int x, int y, const uint32_t *visual, size_t n,
                           uint16_t fg_color, const font_aa_t *font) {
    int pen_x = x, pen_y = y;
    for (size_t i=0;i<n;i++) {
        if (text_control(visual[i])) continue;
        const font_aa_t *selected_font=font;
        const glyph_aa_t *g=text_glyph(visual[i],&selected_font);
        int bold_extra = text_theme_bold(visual[i], g);
        if (g->w > 0 && g->h > 0) {
            const uint8_t *src = &selected_font->alpha_data[g->offset];
            int dst_x = pen_x + g->ox;
            int dst_y = pen_y + g->oy;
            int first_r = g_clip_y0 > dst_y ? g_clip_y0 - dst_y : 0;
            int last_r = g_clip_y1 - dst_y < g->h ? g_clip_y1 - dst_y : g->h;
            int first_c = s_text_x0 > dst_x ? s_text_x0 - dst_x : 0;
            int last_c = s_text_x1 - dst_x < g->w + bold_extra ? s_text_x1 - dst_x : g->w + bold_extra;
            for (int r = first_r; r < last_r; r++) {
                int py = dst_y + r;
                for (int col = first_c; col < last_c; col++) {
                    int px = dst_x + col;
                    uint8_t alpha = col < g->w ? src[r * g->w + col] : 0;
                    if (bold_extra && col > 0) {
                        uint8_t left = src[r * g->w + col - 1];
                        if (left > alpha) alpha = left;
                    }
                    if (alpha == 0) continue;
                    if (alpha == 255) {
                        g_backbuffer[py * FB_WIDTH + px] = fg_color;
                    } else {
                        uint16_t bg = g_backbuffer[py * FB_WIDTH + px];
                        uint8_t bg_r = ((bg >> 11) & 0x1F) << 3;
                        uint8_t bg_g = ((bg >> 5) & 0x3F) << 2;
                        uint8_t bg_b = (bg & 0x1F) << 3;

                        uint8_t fg_r = ((fg_color >> 11) & 0x1F) << 3;
                        uint8_t fg_g = ((fg_color >> 5) & 0x3F) << 2;
                        uint8_t fg_b = (fg_color & 0x1F) << 3;

                        uint8_t out_r = (fg_r * alpha + bg_r * (255 - alpha)) >> 8;
                        uint8_t out_g = (fg_g * alpha + bg_g * (255 - alpha)) >> 8;
                        uint8_t out_b = (fg_b * alpha + bg_b * (255 - alpha)) >> 8;

                        g_backbuffer[py * FB_WIDTH + px] = ((out_r >> 3) << 11) | ((out_g >> 2) << 5) | (out_b >> 3);
                    }
                }
            }
        }
        pen_x += g->adv + bold_extra;
    }
}

void fb_draw_text_aa(int x, int y, const char *text, uint16_t fg_color, const font_aa_t *font) {
    if (!text || !font) return;
    uint32_t visual[FB_TEXT_MAX];
    size_t n = fb_text_visual(text, visual, FB_TEXT_MAX);
    draw_visual_aa(x, y, visual, n, fg_color, font);
}

/* Prepared text uses exactly the normal AA compositor, without repeating bidi IPC. */
void fb_draw_visual_aa_window(int x, int y, const uint32_t *visual, size_t n,
                             uint16_t color, const font_aa_t *font, int left, int right) {
    int old_left = s_text_x0, old_right = s_text_x1;
    if (left > s_text_x0) s_text_x0 = left;
    if (right < s_text_x1) s_text_x1 = right;
    if (s_text_x0 < s_text_x1) draw_visual_aa(x, y, visual, n, color, font);
    s_text_x0 = old_left; s_text_x1 = old_right;
}

void fb_visual_ink_rows(int y, const uint32_t *visual, size_t n,
                        const font_aa_t *font, int *top, int *bottom) {
    int lo = FB_HEIGHT, hi = 0;
    for (size_t i = 0; i < n; i++) {
        if (text_control(visual[i])) continue;
        const font_aa_t *f = font;
        const glyph_aa_t *g = text_glyph(visual[i], &f);
        if (!g->w || !g->h) continue;
        if (y + g->oy < lo) lo = y + g->oy;
        if (y + g->oy + g->h > hi) hi = y + g->oy + g->h;
    }
    *top = lo > g_clip_y0 ? lo : g_clip_y0;
    *bottom = hi < g_clip_y1 ? hi : g_clip_y1;
}

void fb_draw_text_aa_window(int x, int y, const char *text, uint16_t color,
                            const font_aa_t *font, int left, int right) {
    int old_left = s_text_x0, old_right = s_text_x1;
    if (left > s_text_x0) s_text_x0 = left;
    if (right < s_text_x1) s_text_x1 = right;
    if (s_text_x0 < s_text_x1)
        fb_draw_text_aa(x, y, text, color, font);
    s_text_x0 = old_left;
    s_text_x1 = old_right;
}

/* Cached PNG asset loader and blitter. An image drawn at another size is scaled once and
   cached under "<path>@<w>x<h>" (and the line art colour, when recoloured), so a frame only
   composites it. */
typedef struct {
    char path[128];
    int w, h;
    unsigned char *rgba;
} cached_png_t;

/* Room for each image at its own size and at each size it is drawn */
#define MAX_CACHED_PNG 192
static cached_png_t g_png_cache[MAX_CACHED_PNG];
static int g_png_cache_count = 0;
static int g_png_decodes = 0, g_png_scales = 0;

void fb_png_work_take(int *decodes, int *scales) {
    *decodes = g_png_decodes;
    *scales = g_png_scales;
    g_png_decodes = g_png_scales = 0;
}

static cached_png_t *png_cache_find(const char *key) {
    for (int i = 0; i < g_png_cache_count; i++) {
        if (strcmp(g_png_cache[i].path, key) == 0) return &g_png_cache[i];
    }
    return NULL;
}

/* Takes ownership of rgba when it returns true */
static bool png_cache_add(const char *key, int w, int h, unsigned char *rgba) {
    if (g_png_cache_count >= MAX_CACHED_PNG || strlen(key) >= sizeof(g_png_cache[0].path)) return false;
    cached_png_t *c = &g_png_cache[g_png_cache_count++];
    snprintf(c->path, sizeof(c->path), "%s", key);
    c->w = w;
    c->h = h;
    c->rgba = rgba;
    return true;
}

/* Stock Logitech icons are black line art on a transparent canvas; on dark cards their dark
   pixels are drawn white */
static void recolor_pixel(uint32_t *r, uint32_t *g, uint32_t *b, uint32_t a) {
    if (*r + *g + *b < 100 && a > 30) {
        *r = g_theme.line_art[0];
        *g = g_theme.line_art[1];
        *b = g_theme.line_art[2];
    }
}

/* Scales an RGBA image to tw x th, recoloured when recolor is set. Shrinking averages the
   source pixels under each target pixel, weighted by alpha: picking one of them drops whole
   lines of thin line art. */
static unsigned char *scale_rgba(const unsigned char *src, int w, int h, int tw, int th, bool recolor) {
    unsigned char *out = malloc((size_t)tw * th * 4);
    if (!out) return NULL;
    bool shrink = tw < w || th < h;
    for (int ty = 0; ty < th; ty++) {
        int sy = (ty * h) / th;
        int sy_end = shrink ? ((ty + 1) * h) / th : sy + 1;
        if (sy_end <= sy) sy_end = sy + 1;
        for (int tx = 0; tx < tw; tx++) {
            int sx = (tx * w) / tw;
            int sx_end = shrink ? ((tx + 1) * w) / tw : sx + 1;
            if (sx_end <= sx) sx_end = sx + 1;

            uint32_t sum_r = 0, sum_g = 0, sum_b = 0, sum_a = 0, n = 0;
            for (int yy = sy; yy < sy_end; yy++) {
                for (int xx = sx; xx < sx_end; xx++, n++) {
                    const unsigned char *pixel = &src[(yy * w + xx) * 4];
                    uint32_t pa = pixel[3];
                    if (pa == 0) continue;
                    uint32_t pr = pixel[0], pg = pixel[1], pb = pixel[2];
                    if (recolor) recolor_pixel(&pr, &pg, &pb, pa);
                    sum_r += pr * pa;
                    sum_g += pg * pa;
                    sum_b += pb * pa;
                    sum_a += pa;
                }
            }
            unsigned char *o = &out[(ty * tw + tx) * 4];
            if (sum_a == 0) {
                o[0] = o[1] = o[2] = o[3] = 0;
                continue;
            }
            o[0] = (unsigned char)(sum_r / sum_a);
            o[1] = (unsigned char)(sum_g / sum_a);
            o[2] = (unsigned char)(sum_b / sum_a);
            o[3] = (unsigned char)(sum_a / n);
        }
    }
    return out;
}

/* Composites an RGBA image at its own size */
static void blit_rgba(int dst_x, int dst_y, const unsigned char *data, int w, int h, bool recolor) {
    for (int y = 0; y < h; y++) {
        int py = dst_y + y;
        if (py < g_clip_y0 || py >= g_clip_y1) continue;
        for (int x = 0; x < w; x++) {
            int px = dst_x + x;
            if (px < 0 || px >= FB_WIDTH) continue;
            const unsigned char *pixel = &data[(y * w + x) * 4];
            uint32_t a = pixel[3];
            if (a == 0) continue;
            uint32_t r = pixel[0], g = pixel[1], b = pixel[2];
            if (recolor) recolor_pixel(&r, &g, &b, a);

            if (a == 255) {
                g_backbuffer[py * FB_WIDTH + px] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
            } else {
                uint16_t bg = g_backbuffer[py * FB_WIDTH + px];
                uint8_t bg_r = ((bg >> 11) & 0x1F) << 3;
                uint8_t bg_g = ((bg >> 5) & 0x3F) << 2;
                uint8_t bg_b = (bg & 0x1F) << 3;

                uint8_t out_r = (r * a + bg_r * (255 - a)) >> 8;
                uint8_t out_g = (g * a + bg_g * (255 - a)) >> 8;
                uint8_t out_b = (b * a + bg_b * (255 - a)) >> 8;

                g_backbuffer[py * FB_WIDTH + px] = ((out_r >> 3) << 11) | ((out_g >> 2) << 5) | (out_b >> 3);
            }
        }
    }
}

bool blit_png_file(int dst_x, int dst_y, int target_w, int target_h, const char *filepath) {
    if (!filepath || !filepath[0] || target_w <= 0 || target_h <= 0) return false;
    char themed[160];
    filepath = theme_stock_path(filepath, themed, sizeof(themed));
    /* Theme icons carry their own colours; only stock and custom line art is recoloured */
    bool recolor = strstr(filepath, "/themes/") == NULL;

    char scaled_key[160];
    /* A recoloured copy depends on the theme's line art colour */
    if (recolor) {
        snprintf(scaled_key, sizeof(scaled_key), "%s@%dx%d#%02x%02x%02x", filepath, target_w, target_h,
                 g_theme.line_art[0], g_theme.line_art[1], g_theme.line_art[2]);
    } else {
        snprintf(scaled_key, sizeof(scaled_key), "%s@%dx%d", filepath, target_w, target_h);
    }
    cached_png_t *c = png_cache_find(scaled_key);
    if (c) {
        blit_rgba(dst_x, dst_y, c->rgba, c->w, c->h, false);
        return true;
    }

    unsigned char *data = NULL;
    int w = 0, h = 0;
    bool data_cached = false;
    if ((c = png_cache_find(filepath))) {
        data = c->rgba;
        w = c->w;
        h = c->h;
        data_cached = true;
    } else {
        int comp = 0;
        char fs_path[256];
        data = stbi_load(remote_fs_path(filepath, fs_path, sizeof(fs_path)), &w, &h, &comp, 4);
        if (!data) return false;
        g_png_decodes++;
        data_cached = png_cache_add(filepath, w, h, data);
    }

    if (w == target_w && h == target_h) {
        blit_rgba(dst_x, dst_y, data, w, h, recolor);
    } else {
        unsigned char *scaled = scale_rgba(data, w, h, target_w, target_h, recolor);
        g_png_scales++;
        if (scaled) {
            blit_rgba(dst_x, dst_y, scaled, target_w, target_h, false);
            if (!png_cache_add(scaled_key, target_w, target_h, scaled)) free(scaled);
        }
    }
    if (!data_cached) {
        stbi_image_free(data);
    }
    return true;
}

/* A cached contrasting version of category line art for the light device page. */
bool blit_png_file_tinted(int x, int y, int tw, int th, const char *path, uint16_t colour) {
    if (!path || !path[0] || tw <= 0 || th <= 0) return false;
    char themed[160], key[192], fs_path[256];
    path = theme_stock_path(path, themed, sizeof(themed));
    snprintf(key, sizeof(key), "%s@%dx%d!%04x", path, tw, th, colour);
    cached_png_t *cached = png_cache_find(key);
    if (cached) { blit_rgba(x, y, cached->rgba, cached->w, cached->h, false); return true; }
    int w = 0, h = 0, comp = 0;
    cached_png_t *original = png_cache_find(path);
    unsigned char *raw = original ? original->rgba : stbi_load(remote_fs_path(path, fs_path, sizeof(fs_path)), &w, &h, &comp, 4);
    if (!raw) return false;
    if (original) { w = original->w; h = original->h; }
    else g_png_decodes++;
    unsigned char *scaled = scale_rgba(raw, w, h, tw, th, false);
    g_png_scales++;
    if (!original && !png_cache_add(path, w, h, raw)) stbi_image_free(raw);
    if (!scaled) return false;
    bool monochrome = true;
    for (int n = 0; n < tw * th && monochrome; n++) {
        unsigned char *pixel = scaled + n * 4;
        /* Very faint resampled edges can have small channel rounding differences. */
        if (pixel[3] > 32 && (abs((int)pixel[0] - pixel[1]) > 24 || abs((int)pixel[1] - pixel[2]) > 24)) monochrome = false;
    }
    if (monochrome) for (int n = 0; n < tw * th; n++) {
        scaled[n * 4] = ((colour >> 11) & 31) * 255 / 31;
        scaled[n * 4 + 1] = ((colour >> 5) & 63) * 255 / 63;
        scaled[n * 4 + 2] = (colour & 31) * 255 / 31;
    }
    blit_rgba(x, y, scaled, tw, th, false);
    if (!png_cache_add(key, tw, th, scaled)) free(scaled);
    return true;
}

void load_wallpaper_asset(void) {
    g_has_wallpaper = false;
    if (strcmp(g_theme.wallpaper, "none") == 0) return; /* render_frame fills the theme's background */
    const char *paths[] = {
        g_theme.wallpaper[0] ? g_theme.wallpaper : "/data/background.png",
        "/data/background.png",
        "/opt/luadraws/appscommon/asset/background/b8bb2074-131e-11e2-ae9f-b3f5f4c18767.png",
        "/opt/luadraws/appscommon/asset/background/8d8f352a-131e-11e2-8581-b78bf89f9455.png",
        "/opt/luadraws/appscommon/asset/background/9927055c-131e-11e2-b78a-63d07f7b7808.png",
        "/opt/luadraws/appscommon/asset/background/9f67b146-131e-11e2-9510-7f6da0f7f23b.png",
        "/opt/luadraws/appscommon/asset/background/ab969216-131e-11e2-abe8-9710f8cc7eb0.png",
        "/opt/luadraws/appscommon/asset/background/b2bda41c-131e-11e2-9a42-b76c2c03ce1b.png",
        "/opt/luadraws/appscommon/asset/background/c27fb7a6-131d-11e2-8085-bb50198c538b.png",
        "/opt/luadraws/appscommon/asset/background/c6848614-131e-11e2-8672-dbd27517bd91.png",
        "/opt/luadraws/appscommon/asset/background/cd4e7be4-131e-11e2-888a-df753ee9c6df.png"
    };
    for (size_t i = 0; i < sizeof(paths)/sizeof(paths[0]); i++) {
        int w = 0, h = 0, comp = 0;
        char fs_path[256];
        unsigned char *data = stbi_load(remote_fs_path(paths[i], fs_path, sizeof(fs_path)), &w, &h, &comp, 3);
        if (data && w == FB_WIDTH && h == FB_HEIGHT) {
            for (int j = 0; j < FB_WIDTH * FB_HEIGHT; j++) {
                uint8_t r = data[j * 3 + 0];
                uint8_t g = data[j * 3 + 1];
                uint8_t b = data[j * 3 + 2];
                g_bg_wallpaper[j] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
            }
            stbi_image_free(data);
            g_has_wallpaper = true;
            printf("[+] Loaded stock wallpaper from %s\n", paths[i]);
            return;
        }
        if (data) stbi_image_free(data);
    }

    /* Fallback: sleek dark carbon-mesh gradient matching stock Logitech look */
    for (int y = 0; y < FB_HEIGHT; y++) {
        for (int x = 0; x < FB_WIDTH; x++) {
            uint8_t grad = (uint8_t)(14 + (y * 14) / FB_HEIGHT);
            if (((x / 2 + y / 2) & 1) == 0) grad += 3;
            g_bg_wallpaper[y * FB_WIDTH + x] = ((grad >> 3) << 11) | (((grad + 2) >> 2) << 5) | ((grad + 5) >> 3);
        }
    }
    g_has_wallpaper = true;
    printf("[*] Initialized high-res carbon mesh wallpaper\n");
}

/* Drops the cached images whose key contains substr (an icon that was replaced). Their pixels
   are freed and their slots reused: png_cache_add() only appends, so slots that were just
   cleared stayed taken and the cache filled up after enough icon updates. Called from the RF
   thread, so it waits for a frame being drawn, which may be using these entries. */
void fb_invalidate_png_cache(const char *substr) {
    if (!substr) return;
    pthread_mutex_lock(&g_render_mutex);
    for (int i = 0; i < g_png_cache_count; ) {
        if (strstr(g_png_cache[i].path, substr)) {
            free(g_png_cache[i].rgba); /* stbi_load() and scale_rgba() memory, both malloc */
            g_png_cache[i] = g_png_cache[--g_png_cache_count];
            memset(&g_png_cache[g_png_cache_count], 0, sizeof(g_png_cache[0]));
        } else {
            i++;
        }
    }
    pthread_mutex_unlock(&g_render_mutex);
}
