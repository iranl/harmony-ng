#ifndef HARMONY_REMOTE_FB_H
#define HARMONY_REMOTE_FB_H

#include "remote_state.h"

#ifdef __cplusplus
extern "C" {
#endif

extern uint16_t g_backbuffer[FB_WIDTH * FB_HEIGHT];
extern uint16_t g_bg_wallpaper[FB_WIDTH * FB_HEIGHT];
extern bool g_has_wallpaper;

/* Limits drawing to rows [y0, y1) until fb_clip_reset(); render_frame() starts unclipped */
void fb_clip_rows(int y0, int y1);
void fb_clip_reset(void);
void fb_fill_rect(int x, int y, int w, int h, uint16_t color);
void fb_glass_card(int x, int y, int w, int h, uint16_t tint);
void fb_draw_rect(int x, int y, int w, int h, uint16_t color);
/* Small RGB565 drawing primitives. All respect the same row clip as text and icons. */
/* amount in 32nds. The two packed fields can be mixed together on ARM. */
static inline uint16_t fb_mix(uint16_t from, uint16_t to, unsigned amount) {
    if (amount >= 32) return to;
    uint32_t a = (from | ((uint32_t)from << 16)) & 0x07e0f81f;
    uint32_t b = (to | ((uint32_t)to << 16)) & 0x07e0f81f;
    uint32_t c = ((a * (32 - amount) + b * amount) >> 5) & 0x07e0f81f;
    return (uint16_t)(c | (c >> 16));
}

void fb_round(int x, int y, int w, int h, int radius, uint16_t top, uint16_t bottom);
void fb_light(int cx, int cy, int rx, int ry, uint16_t tint, unsigned strength);
void fb_background(void);
void fb_wash(int y, int h, uint16_t top, uint16_t bottom);
void fb_chevron(int cx, int cy, bool back, uint16_t color);
void fb_draw_cog(int cx, int cy, uint16_t color);
void fb_draw_char(int x, int y, char c, uint16_t fg, uint16_t bg, int scale);
void fb_draw_text(int x, int y, const char *text, uint16_t fg, uint16_t bg, int scale);
bool fb_text_support_available(void);
void fb_prepare_text_weight(void);
bool fb_text_bold_available(void);
size_t fb_text_visual(const char *text, uint32_t *out, size_t cap);
int fb_text_width_aa(const char *text, const font_aa_t *font);
const char *fb_fit_text_aa(char *out, size_t size, const char *text, const font_aa_t *font, int max_w);
/* Return 0 to try a smaller face, 1 or 2 for the number of lines drawn.
 * Only last_face may truncate or break a word. Both buffers are size bytes. */
int fb_split_text(char *first, char *second, size_t size, const char *text,
                  const font_aa_t *font, int max_w, bool last_face);
void fb_draw_text_aa(int x, int y, const char *text, uint16_t fg_color, const font_aa_t *font);
/* Horizontal text viewport; preserves the current vertical list clip. */
void fb_draw_text_aa_window(int x, int y, const char *text, uint16_t color,
                            const font_aa_t *font, int left, int right);
void fb_draw_visual_aa_window(int x, int y, const uint32_t *visual, size_t n,
                             uint16_t color, const font_aa_t *font, int left, int right);
void fb_visual_ink_rows(int y, const uint32_t *visual, size_t n,
                        const font_aa_t *font, int *top, int *bottom);
/* The icon is sampled after a cache hit or decode. No extra file access. */
/* An independent copy for a moving mark. The caller frees it. */
uint8_t *fb_copy_icon(int size, const char *path);
void fb_draw_icon_copy(int cx, int cy, int size, const uint8_t *rgba, int source_size);
bool fb_activity_icon(int x, int y, int size, const char *path, bool hero);
bool blit_png_file(int dst_x, int dst_y, int target_w, int target_h, const char *filepath);
/* Optionally fits the visible content of a transparent image inside the requested box. */
bool blit_png_logo(int x, int y, int w, int h, const char *path, bool fit, bool outline);
/* Tint monochrome category art while preserving alpha; coloured artwork is unchanged. */
bool blit_png_file_tinted(int x, int y, int w, int h, const char *path, uint16_t colour);
void load_wallpaper_asset(void);
void fb_invalidate_png_cache(const char *substr);
/* PNG decodes and scalings since the last call, for the frame timing log */
void fb_png_work_take(int *decodes, int *scales);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_REMOTE_FB_H */
