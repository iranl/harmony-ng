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

void fb_glass_card(int x, int y, int w, int h, uint16_t tint) {
    static const int inset[] = {7, 5, 3, 2, 2, 1, 1};
    if (w < 1 || h < 1 || w > FB_WIDTH || h > FB_HEIGHT ||
        x <= -w || x >= FB_WIDTH || y >= g_clip_y1 || y <= g_clip_y0 - h) return;
    for (int r = 0; r < h; ++r) {
        int py = y + r;
        if (py < g_clip_y0 || py >= g_clip_y1) continue;
        int edge = r < h - r - 1 ? r : h - r - 1;
        int pad = edge < 7 ? inset[edge] : 0;
        int start = x + pad, end = x + w - pad;
        if (start < 0) start = 0;
        if (end > FB_WIDTH) end = FB_WIDTH;
        uint16_t *line = g_backbuffer + py * FB_WIDTH;
        for (int col = start; col < end; ++col) {
            uint16_t pixel = fb_mix(line[col], tint, 19);
            line[col] = r == 0 ? fb_mix(pixel, 0xffff, 4) : pixel;
        }
    }
}

void fb_draw_rect(int x, int y, int w, int h, uint16_t color) {
    fb_fill_rect(x, y, w, 1, color);
    fb_fill_rect(x, y + h - 1, w, 1, color);
    fb_fill_rect(x, y, 1, h, color);
    fb_fill_rect(x + w - 1, y, 1, h, color);
}

/* Two colour lanes in a 32-bit word. Five spare bits per channel leave room
 * for the weighted sum, including the all-white endpoint. */
/* Only the corners need coverage. The interior stays a run of one colour,
 * even on a shaded key. No full-screen mask, floating point or allocation. */
void fb_round(int x, int y, int w, int h, int radius, uint16_t top, uint16_t bottom) {
    if (w < 1 || h < 1 || w > FB_WIDTH || h > FB_HEIGHT ||
        x <= -w || x >= FB_WIDTH || y >= g_clip_y1 || y <= g_clip_y0 - h) return;
    int r = radius > 12 ? 12 : radius < 0 ? 0 : radius;
    if (2 * r > w) r = w / 2;
    if (2 * r > h) r = h / 2;
    int start = y < g_clip_y0 ? g_clip_y0 - y : 0;
    for (int j = start; j < h && y + j < g_clip_y1; j++) {
        uint16_t color = top == bottom || h == 1 ? top : fb_mix(top, bottom, 32 * j / (h - 1));
        int edge = j < h - 1 - j ? j : h - 1 - j;
        int i = 0;
        if (edge < r) {
            int dy = 2 * (r - edge) - 1;
            for (; i < r; i++) {
                int dx = 2 * (r - i) - 1;
                /* Distance squared in half pixels, linearised at the edge. */
                int delta = 4 * r * r - dx * dx - dy * dy;
                if (delta >= 4 * r) break;
                if (delta <= -4 * r) continue;
                unsigned coverage = (unsigned)(16 + 4 * delta / r);
                uint16_t *row = g_backbuffer + (y + j) * FB_WIDTH;
                int left = x + i, right = x + w - 1 - i;
                if ((unsigned)left < FB_WIDTH) row[left] = fb_mix(row[left], color, coverage);
                if ((unsigned)right < FB_WIDTH) row[right] = fb_mix(row[right], color, coverage);
            }
        }
        fb_fill_rect(x + i, y + j, w - 2 * i, 1, color);
    }
}

/* Ordered dither at the actual colour depth. Compute four pixels per row
 * and repeat them, so even a long subtle gradient is cheap on ARMv5. */
void fb_wash(int y, int h, uint16_t top, uint16_t bottom) {
    static const uint8_t dither[4][4] = {{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
    if (h < 1 || h > FB_HEIGHT || y < -h || y >= FB_HEIGHT) return;
    int n = h > 1 ? h - 1 : 1;
    int first = y < g_clip_y0 ? g_clip_y0 : y;
    for (int j = first; j < y + h && j < g_clip_y1; j++) {
        int t = j - y;
        int r = (((top >> 11) * (n - t) + (bottom >> 11) * t) << 4) / n;
        int g = ((((top >> 5) & 63) * (n - t) + ((bottom >> 5) & 63) * t) << 4) / n;
        int b = (((top & 31) * (n - t) + (bottom & 31) * t) << 4) / n;
        uint16_t pattern[4];
        for (int i = 0; i < 4; i++) {
            int d = dither[j & 3][i];
            pattern[i] = (uint16_t)((((r+d) >> 4) << 11) | (((g+d) >> 4) << 5) | ((b+d) >> 4));
        }
        uint16_t *row = g_backbuffer + j * FB_WIDTH;
        for (int x = 0; x < FB_WIDTH; x += 4) memcpy(row + x, pattern, sizeof(pattern));
    }
}

/* Preserve low gradients when quantising the final RGB565 channels. Anchor
 * the thresholds to the LCD grid, so moving the light doesn't move the grain. */
static const uint8_t bayer8[8][8] = {
    { 0,48,12,60, 3,51,15,63}, {32,16,44,28,35,19,47,31},
    { 8,56, 4,52,11,59, 7,55}, {40,24,36,20,43,27,39,23},
    { 2,50,14,62, 1,49,13,61}, {34,18,46,30,33,17,45,29},
    {10,58, 6,54, 9,57, 5,53}, {42,26,38,22,41,25,37,21}
};

/* A diffuse light on the glass, clipped to the same strip as a moving
 * list. A squared falloff keeps the edge soft. The entries are distances
 * in units of 1/256 radius squared, so there is no per-pixel division. */
void fb_light(int cx, int cy, int rx, int ry, uint16_t tint, unsigned strength) {
    if (rx < 1 || ry < 1 || rx > 640 || ry > 640 || !strength) return;
    if (cx <= -rx || cx >= FB_WIDTH + rx || cy <= -ry || cy >= FB_HEIGHT + ry) return;
    int x0 = cx > rx ? cx - rx : 0, x1 = cx + rx < FB_WIDTH ? cx + rx : FB_WIDTH;
    int y0 = cy - ry > g_clip_y0 ? cy - ry : g_clip_y0, y1 = cy + ry < g_clip_y1 ? cy + ry : g_clip_y1;
    if (strength > 32) strength = 32;
    int dx[FB_WIDTH];
    for (int x = x0; x < x1; x++) dx[x] = (x - cx) * (x - cx) * 256 / (rx * rx);
    for (int y = y0; y < y1; y++) {
        int rem = 256 - (y - cy) * (y - cy) * 256 / (ry * ry);
        uint16_t *row = g_backbuffer + y * FB_WIDTH;
        for (int x = x0; x < x1; x++) {
            int v = rem - dx[x];
            if (v <= 0) continue;
            unsigned a = (v * v * strength + 1024) >> 11;
            unsigned d = bayer8[y & 7][x & 7] * 16 + 8;
            unsigned f = row[x], b = 1024 - a;
            unsigned r = ((f >> 11) * b + (tint >> 11) * a + d) >> 10;
            unsigned g = (((f >> 5) & 63) * b + ((tint >> 5) & 63) * a + d) >> 10;
            unsigned blue = ((f & 31) * b + (tint & 31) * a + d) >> 10;
            row[x] = (uint16_t)((r << 11) | (g << 5) | blue);
        }
    }
}

static bool s_background_cached;
void fb_background(void) {
    /* The wallpaper buffer is already allocated. Reuse it for theme lighting
     * on themes without an image, never generate that during a drag. */
    if (!g_has_wallpaper && !s_background_cached) {
        fb_fill_rect(0, 0, FB_WIDTH, FB_HEIGHT, RGB_BG);
        if (g_theme.glass_controls) {
            /* Leave the page flat. Cache the strip with the field so a
             * title change can reveal the same surface between labels. */
            fb_fill_rect(0, 0, FB_WIDTH, 34, g_theme.pal.status_bg);
            fb_fill_rect(0, 34, FB_WIDTH, 1, RGB_DIVIDER);
        } else {
            fb_light(10, -20, 294, 162, g_theme.pal.status_bg, 31);
            fb_light(250, -48, 212, 167, g_theme.pal.info, g_theme.icon_light ? 9 : 2);
        }
        memcpy(g_bg_wallpaper, g_backbuffer, FB_SIZE);
        s_background_cached = true;
    } else memcpy(g_backbuffer, g_bg_wallpaper, FB_SIZE);
}

void fb_chevron(int cx, int cy, bool back, uint16_t color) {
    for (int i = -5; i <= 5; i++) {
        int offset = 2 - abs(i);
        fb_fill_rect(cx + (back ? -offset : offset), cy + i, 2, 1, color);
    }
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

static int advance(uint32_t cp, const font_aa_t *font) {
    if (cp == 0x85 || cp == 0x2028 || cp == 0x2029 || cp == '\n' || cp == '\r') cp = ' ';
    return text_control(cp) ? 0 : text_glyph(cp, &font)->adv;
}

int fb_text_width_aa(const char *text, const font_aa_t *font) {
    if (!text || !font) return 0;
    int w = 0;
    while (*text) w += advance(text_next(&text), font);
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

/* Prefer intact names and model numbers ("Denon" / "AVR-X1800H").
 * Only split on punctuation if no space fits, and balance equal choices.
 * Scan once per face instead of measuring ever-shorter prefixes on a drag. */
int fb_split_text(char *first, char *second, size_t size, const char *text,
                  const font_aa_t *font, int max_w, bool last_face) {
    if (!size) return 0;
    first[0] = second[0] = 0;
    if (!text || !font || max_w <= 0) return 0;
    size_t len = strlen(text);
    int total = fb_text_width_aa(text, font);
    if (len < size && total <= max_w) {
        fb_fit_text_aa(first, size, text, font, max_w);
        return 1;
    }
    int space = advance(' ', font), width = 0, best = -1;
    size_t cut = 0, fit = 0;
    const char *p = text;
    while (*p) {
        uint32_t cp = text_next(&p);
        size_t n = (size_t)(p - text);
        width += advance(cp, font);
        if (width > max_w || n >= size || cp == 0xfffd) break;
        fit = n;
        if (*p != ' ' && cp != '/' && cp != '-') continue;
        int rest = total - width - (*p == ' ' ? space : 0);
        if (rest <= 0 || rest > max_w || len - n - (*p == ' ') >= size) continue;
        int cost = abs(width - rest) + (*p == ' ' ? 0 : max_w);
        if (best < 0 || cost < best) { cut = n; best = cost; }
    }
    if (!cut && (!last_face || !fit)) return 0;

    /* The narrowest key may still need to break a single long word.
     * Hyphenate only simple alphabetic labels, never IDs or UTF-8 names. */
    bool hyphen = false;
    if (!cut) {
        cut = fit;
        if (strspn(text, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") == len) {
            size_t mid = (len + 1) / 2;
            if (mid > fit) mid = fit;
            if (mid + 1 >= size) mid--;
            memcpy(first, text, mid);
            while (mid > 1) {
                first[mid] = '-';
                first[mid+1] = 0;
                if (fb_text_width_aa(first, font) <= max_w) break;
                mid--;
            }
            if (mid > 1 && len - mid < size && fb_text_width_aa(text + mid, font) <= max_w) {
                hyphen = true;
                cut = mid;
            }
        }
    }
    if (!hyphen) {
        memcpy(first, text, cut);
        first[cut] = 0;
    }
    while (text[cut] == ' ') cut++;
    fb_fit_text_aa(second, size, text + cut, font, max_w);
    return 2;
}

void fb_draw_text_aa(int x, int y, const char *text, uint16_t fg_color, const font_aa_t *font) {
    if (!text || !font) return;
    int pen_x = x;
    int pen_y = y;
    uint32_t visual[FB_TEXT_MAX];
    size_t n=fb_text_visual(text,visual,FB_TEXT_MAX);
    for (size_t i=0;i<n;i++) {
        if (text_control(visual[i])) continue;
        const font_aa_t *selected_font=font;
        const glyph_aa_t *g=text_glyph(visual[i],&selected_font);
        if (g->w > 0 && g->h > 0) {
            const uint8_t *src = &selected_font->alpha_data[g->offset];
            int dst_x = pen_x + g->ox;
            int dst_y = pen_y + g->oy;
            for (int r = 0; r < g->h; r++) {
                int py = dst_y + r;
                if (py < g_clip_y0 || py >= g_clip_y1) continue;
                for (int col = 0; col < g->w; col++) {
                    int px = dst_x + col;
                    if (px < 0 || px >= FB_WIDTH) continue;
                    uint8_t alpha = src[r * g->w + col];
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
        pen_x += g->adv;
    }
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

/* Source pixel centres at 8 fractional bits. Interpolate premultiplied
 * colour so transparent edges stay clean even on the Light theme. */
static int sample_at(int i, int src, int dst) {
    int pos = ((2*i + 1) * src * 128) / dst - 128;
    int last = (src - 1) * 256;
    return pos < 0 ? 0 : pos > last ? last : pos;
}

/* src is w x h pixels inside rows of stride pixels: a cropped image keeps its source's stride */
static void resize_row(unsigned char *out, const unsigned char *src, int stride, int w, int h,
                       const int *xs, int width, int sy, bool recolor) {
    int y = sy >> 8, fy = sy & 255;
    int below = y + 1 < h ? y + 1 : y;
    for (int i = 0; i < width; i++, out += 4) {
        int x = xs[i] >> 8, fx = xs[i] & 255;
        int right = x + 1 < w ? x + 1 : x;
        uint32_t r = 0, g = 0, b = 0, a = 0;
        for (int j = 0; j < 4; j++) {
            int row = j & 2 ? below : y, col = j & 1 ? right : x;
            const unsigned char *p = src + (row * stride + col) * 4;
            if (!p[3]) continue;
            uint32_t weight = (j & 1 ? fx : 256-fx) * (j & 2 ? fy : 256-fy) * p[3];
            uint32_t pr = p[0], pg = p[1], pb = p[2];
            if (recolor) recolor_pixel(&pr, &pg, &pb, p[3]);
            /* Weights sum to at most 65536 * 255, even at full opacity. */
            r += weight * pr;
            g += weight * pg;
            b += weight * pb;
            a += weight;
        }
        out[3] = (a + 32768) >> 16;
        out[0] = a ? (r + a/2) / a : 0;
        out[1] = a ? (g + a/2) / a : 0;
        out[2] = a ? (b + a/2) / a : 0;
    }
}

/* Scales an RGBA image to tw x th, recoloured when recolor is set. Shrinking averages the
   source pixels under each target pixel, weighted by alpha: picking one of them drops whole
   lines of thin line art. */
static unsigned char *scale_rgba(const unsigned char *src, int stride, int w, int h, int tw, int th, bool recolor) {
    unsigned char *out = malloc((size_t)tw * th * 4);
    if (!out) return NULL;
    if (tw <= FB_WIDTH && th <= FB_HEIGHT && w <= 2*tw && h <= 2*th) {
        int xs[FB_WIDTH];
        for (int i = 0; i < tw; i++) xs[i] = sample_at(i, w, tw);
        for (int y = 0; y < th; y++)
            resize_row(out + y*tw*4, src, stride, w, h, xs, tw, sample_at(y, h, th), recolor);
        return out;
    }
    bool shrink = tw < w || th < h;
    for (int ty = 0; ty < th; ty++) {
        int sy = (ty * h) / th;
        int sy_end = shrink ? ((ty + 1) * h) / th : sy + 1;
        if (sy_end <= sy) sy_end = sy + 1;
        for (int tx = 0; tx < tw; tx++) {
            int sx = (tx * w) / tw;
            int sx_end = shrink ? ((tx + 1) * w) / tw : sx + 1;
            if (sx_end <= sx) sx_end = sx + 1;

            /* A whole high-resolution icon can land in one box. */
            uint64_t sum_r = 0, sum_g = 0, sum_b = 0, sum_a = 0;
            uint32_t n = 0;
            for (int yy = sy; yy < sy_end; yy++) {
                for (int xx = sx; xx < sx_end; xx++, n++) {
                    const unsigned char *pixel = &src[(yy * stride + xx) * 4];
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

/* Take at most 16 x 16 samples. Keep transparent pixels and grey outlines
 * out of the hue. Monochrome marks get the theme accent. */
static uint16_t icon_tint(const unsigned char *data, int w, int h) {
    uint32_t r = 0, g = 0, b = 0, weight = 0;
    int sx = (w + 15) / 16, sy = (h + 15) / 16;
    for (int y = sy/2; y < h; y += sy) {
        for (int x = sx/2; x < w; x += sx) {
            const unsigned char *p = data + (y * w + x) * 4;
            if (p[3] < 64) continue;
            int hi = p[0] > p[1] ? p[0] : p[1];
            int lo = p[0] < p[1] ? p[0] : p[1];
            if (p[2] > hi) hi = p[2];
            if (p[2] < lo) lo = p[2];
            if (hi < 95 || hi - lo < 40) continue;
            unsigned v = ((hi - lo) * p[3]) >> 8;
            r += p[0] * v;
            g += p[1] * v;
            b += p[2] * v;
            weight += v;
        }
    }
    if (!weight) return RGB_TEAL;
    return (uint16_t)(((r / weight >> 3) << 11) | ((g / weight >> 2) << 5) | (b / weight >> 3));
}

typedef enum { ICON_PLAIN, ICON_LIST, ICON_HERO } icon_style_t;

static void icon_light(int x, int y, int w, int h, uint16_t tint, icon_style_t style) {
    if (style == ICON_HERO) {
        int radius = y + h/2 - 35;
        if (radius > h) radius = h;
        fb_light(x + w/2, y + h/2, 50 + w, radius, tint, 4 + h/12);
    } else fb_light(x + w/2, y + h/2, 85, 33, tint, 4);
}

/* Composites an RGBA image at its own size */
static void blit_rgba(int dst_x, int dst_y, const unsigned char *data, int w, int h,
                      bool recolor, icon_style_t style, bool silhouette) {
    if (!silhouette && style != ICON_PLAIN && g_theme.icon_light && !g_has_wallpaper)
        icon_light(dst_x, dst_y, w, h, icon_tint(data, w, h), style);
    /* Clip once: the rows and columns on screen */
    int y0 = g_clip_y0 - dst_y > 0 ? g_clip_y0 - dst_y : 0;
    int y1 = g_clip_y1 - dst_y < h ? g_clip_y1 - dst_y : h;
    int x0 = -dst_x > 0 ? -dst_x : 0;
    int x1 = FB_WIDTH - dst_x < w ? FB_WIDTH - dst_x : w;
    if (x0 >= x1 || y0 >= y1) return;
    if (!recolor && !silhouette) {
        /* The common case (tile artwork, colour icons): the same blend as below, without the
           per-pixel checks */
        for (int y = y0; y < y1; y++) {
            const unsigned char *pixel = &data[(y * w + x0) * 4];
            uint16_t *dst = &g_backbuffer[(dst_y + y) * FB_WIDTH + dst_x + x0];
            for (int x = x0; x < x1; x++, pixel += 4, dst++) {
                uint32_t a = pixel[3];
                if (a == 0) continue;
                uint32_t r = pixel[0], g = pixel[1], b = pixel[2];
                if (a == 255) {
                    *dst = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                    continue;
                }
                uint16_t bg = *dst;
                uint32_t ia = 255 - a;
                uint32_t out_r = (uint8_t)((r * a + (((bg >> 11) & 0x1F) << 3) * ia) >> 8);
                uint32_t out_g = (uint8_t)((g * a + (((bg >> 5) & 0x3F) << 2) * ia) >> 8);
                uint32_t out_b = (uint8_t)((b * a + ((bg & 0x1F) << 3) * ia) >> 8);
                *dst = ((out_r >> 3) << 11) | ((out_g >> 2) << 5) | (out_b >> 3);
            }
        }
        return;
    }
    for (int y = y0; y < y1; y++) {
        int py = dst_y + y;
        for (int x = x0; x < x1; x++) {
            int px = dst_x + x;
            const unsigned char *pixel = &data[(y * w + x) * 4];
            uint32_t a = pixel[3];
            if (a == 0) continue;
            uint32_t r = pixel[0], g = pixel[1], b = pixel[2];
            if (silhouette) r = g = b = 24;
            else if (recolor) recolor_pixel(&r, &g, &b, a);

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

typedef struct {
    uint8_t *pixels;
    int w, h;
    bool recolor;
    bool owned;
} icon_image_t;

static void paint_png(int x, int y, const unsigned char *data, int w, int h,
                      bool recolor, icon_style_t style, bool outline) {
    if (outline) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx || dy) blit_rgba(x + dx, y + dy, data, w, h, false, ICON_PLAIN, true);
            }
        }
    }
    blit_rgba(x, y, data, w, h, recolor, style, false);
}

static bool fetch_icon_fit(icon_image_t *image, int target_w, int target_h, const char *filepath, bool fit_logo) {
    if (!filepath || !filepath[0] || target_w <= 0 || target_h <= 0 ||
        target_w > FB_WIDTH || target_h > FB_HEIGHT) return false;
    char themed[160];
    filepath = theme_stock_path(filepath, themed, sizeof(themed));
    /* Theme icons carry their own colours; only stock and custom line art is recoloured */
    bool recolor = strstr(filepath, "/themes/") == NULL;

    char scaled_key[160];
    /* A recoloured copy depends on the theme's line art colour */
    if (recolor) {
        snprintf(scaled_key, sizeof(scaled_key), "%s@%dx%d#%02x%02x%02x%s", filepath, target_w, target_h,
                 g_theme.line_art[0], g_theme.line_art[1], g_theme.line_art[2], fit_logo ? ":fit" : "");
    } else {
        snprintf(scaled_key, sizeof(scaled_key), "%s@%dx%d%s", filepath, target_w, target_h, fit_logo ? ":fit" : "");
    }
    cached_png_t *c = png_cache_find(scaled_key);
    if (c) {
        *image = (icon_image_t){ c->rgba, c->w, c->h, false, false };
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

    if (fit_logo) {
        int left = w, top = h, right = -1, bottom = -1;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (data[(y * w + x) * 4 + 3] <= 24) continue;
                if (x < left) left = x;
                if (x > right) right = x;
                if (y < top) top = y;
                if (y > bottom) bottom = y;
            }
        }
        if (right >= left && bottom >= top) {
            int ink_w = right - left + 1, ink_h = bottom - top + 1;
            int out_w = target_w, out_h = ink_h * out_w / ink_w;
            if (out_h > target_h) {
                out_h = target_h;
                out_w = ink_w * out_h / ink_h;
            }
            if (out_w < 1) out_w = 1;
            if (out_h < 1) out_h = 1;
            unsigned char *scaled = scale_rgba(data + (top * w + left) * 4, w, ink_w, ink_h, out_w, out_h, recolor);
            if (!data_cached) stbi_image_free(data);
            if (!scaled) return false;
            g_png_scales++;
            *image = (icon_image_t){ scaled, out_w, out_h, false, !png_cache_add(scaled_key, out_w, out_h, scaled) };
            return true;
        }
        if (!data_cached) stbi_image_free(data);
        return false;
    }
    if (w == target_w && h == target_h) {
        *image = (icon_image_t){ data, w, h, recolor, !data_cached };
        return true;
    }
    unsigned char *scaled = scale_rgba(data, w, w, h, target_w, target_h, recolor);
    if (!data_cached) stbi_image_free(data);
    if (!scaled) return false;
    g_png_scales++;
    *image = (icon_image_t){ scaled, target_w, target_h, false, !png_cache_add(scaled_key, target_w, target_h, scaled) };
    return true;
}

static bool fetch_icon(icon_image_t *image, int target_w, int target_h, const char *filepath) {
    return fetch_icon_fit(image, target_w, target_h, filepath, false);
}

static bool blit_icon(int x, int y, int w, int h, const char *path, icon_style_t style) {
    icon_image_t image;
    if (!fetch_icon(&image, w, h, path)) return false;
    blit_rgba(x, y, image.pixels, image.w, image.h, image.recolor, style, false);
    if (image.owned) free(image.pixels);
    return true;
}

/* Don't retain a cache pointer across frames. The Hub can replace an
 * upload while the mark is moving. Keep intermediate sizes out of the cache. */
uint8_t *fb_copy_icon(int size, const char *path) {
    icon_image_t image;
    if (size < 1 || size > 70 || !fetch_icon(&image, size, size, path)) return NULL;
    uint8_t *pixels = image.owned ? image.pixels : malloc(size * size * 4);
    if (!pixels) return NULL;
    if (!image.owned) memcpy(pixels, image.pixels, size * size * 4);
    if (image.recolor) {
        for (int i = 0; i < size * size * 4; i += 4) {
            uint32_t r = pixels[i], g = pixels[i+1], b = pixels[i+2];
            recolor_pixel(&r, &g, &b, pixels[i+3]);
            pixels[i] = r; pixels[i+1] = g; pixels[i+2] = b;
        }
    }
    return pixels;
}

void fb_draw_icon_copy(int cx, int cy, int size, const uint8_t *rgba, int source_size) {
    if (!rgba || size < 1 || size > source_size || source_size > 70) return;
    if (size == source_size) {
        blit_rgba(cx-size/2, cy-size/2, rgba, size, size, false, ICON_HERO, false);
        return;
    }
    /* One scanline of scratch. Never allocate or add cache entries on a tick. */
    int xs[70];
    unsigned char row[70 * 4];
    if (g_theme.icon_light && !g_has_wallpaper)
        icon_light(cx-size/2, cy-size/2, size, size, icon_tint(rgba, source_size, source_size), ICON_HERO);
    for (int x = 0; x < size; x++) xs[x] = sample_at(x, source_size, size);
    for (int y = 0; y < size; y++) {
        resize_row(row, rgba, source_size, source_size, source_size, xs, size, sample_at(y, source_size, size), false);
        blit_rgba(cx-size/2, cy-size/2+y, row, size, 1, false, ICON_PLAIN, false);
    }
}

bool blit_png_file(int x, int y, int w, int h, const char *path) {
    return blit_icon(x, y, w, h, path, ICON_PLAIN);
}

bool fb_activity_icon(int x, int y, int size, const char *path, bool hero) {
    return blit_icon(x, y, size, size, path, hero ? ICON_HERO : ICON_LIST);
}

bool blit_png_logo(int x, int y, int w, int h, const char *path, bool fit, bool outline) {
    icon_image_t image;
    if (!fetch_icon_fit(&image, w, h, path, fit)) return false;
    int dx = fit ? x + (w - image.w) / 2 : x;
    int dy = fit ? y + (h - image.h) / 2 : y;
    paint_png(dx, dy, image.pixels, image.w, image.h, image.recolor, ICON_PLAIN, outline);
    if (image.owned) free(image.pixels);
    return true;
}

/* A cached contrasting version of category line art for the light device page. */
bool blit_png_file_tinted(int x, int y, int tw, int th, const char *path, uint16_t colour) {
    if (!path || !path[0] || tw <= 0 || th <= 0) return false;
    char themed[160], key[192], fs_path[256];
    path = theme_stock_path(path, themed, sizeof(themed));
    snprintf(key, sizeof(key), "%s@%dx%d!%04x", path, tw, th, colour);
    cached_png_t *cached = png_cache_find(key);
    if (cached) { blit_rgba(x, y, cached->rgba, cached->w, cached->h, false, ICON_PLAIN, false); return true; }
    int w = 0, h = 0, comp = 0;
    cached_png_t *original = png_cache_find(path);
    unsigned char *raw = original ? original->rgba : stbi_load(remote_fs_path(path, fs_path, sizeof(fs_path)), &w, &h, &comp, 4);
    if (!raw) return false;
    if (original) { w = original->w; h = original->h; }
    else g_png_decodes++;
    unsigned char *scaled = scale_rgba(raw, w, w, h, tw, th, false);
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
    blit_rgba(x, y, scaled, tw, th, false, ICON_PLAIN, false);
    if (!png_cache_add(key, tw, th, scaled)) free(scaled);
    return true;
}

bool blit_png_file_faded(int x, int y, int tw, int th, const char *path) {
    if (!path || !path[0] || tw <= 0 || th <= 0) return false;
    char themed[160], key[192], fs_path[256];
    path = theme_stock_path(path, themed, sizeof(themed));
    snprintf(key, sizeof(key), "%s@%dx%d!faded", path, tw, th);
    cached_png_t *cached = png_cache_find(key);
    if (cached) { blit_rgba(x, y, cached->rgba, cached->w, cached->h, false, ICON_PLAIN, false); return true; }
    int w = 0, h = 0, comp = 0;
    cached_png_t *original = png_cache_find(path);
    unsigned char *raw = original ? original->rgba : stbi_load(remote_fs_path(path, fs_path, sizeof(fs_path)), &w, &h, &comp, 4);
    if (!raw) return false;
    if (original) { w = original->w; h = original->h; }
    else g_png_decodes++;
    unsigned char *scaled = scale_rgba(raw, w, w, h, tw, th, false);
    g_png_scales++;
    if (!original && !png_cache_add(path, w, h, raw)) stbi_image_free(raw);
    if (!scaled) return false;
    /* grey, and a little more than a third as opaque: the same art, switched off */
    for (int n = 0; n < tw * th; n++) {
        unsigned char *px = scaled + n * 4;
        unsigned grey = (px[0] * 77u + px[1] * 150u + px[2] * 29u) >> 8;
        px[0] = px[1] = px[2] = (unsigned char)grey;
        px[3] = (unsigned char)(px[3] * 2u / 5u);
    }
    blit_rgba(x, y, scaled, tw, th, false, ICON_PLAIN, false);
    if (!png_cache_add(key, tw, th, scaled)) free(scaled);
    return true;
}

void load_wallpaper_asset(void) {
    g_has_wallpaper = false;
    s_background_cached = false;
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
