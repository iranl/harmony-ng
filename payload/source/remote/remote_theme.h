/* Themes: the palette, fonts, icons, wallpaper and home layout the screens draw with.
   A theme is a directory /data/themes/<name>/; Classic is built in
   and supplies everything a theme leaves out. */
#ifndef HARMONY_REMOTE_THEME_H
#define HARMONY_REMOTE_THEME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "font_aa.h"

#ifdef __cplusplus
extern "C" {
#endif

#define THEME_DIR "/data/themes"

/* Colour roles, RGB565 */
typedef struct {
    uint16_t bg;               /* screen background when there is no wallpaper */
    uint16_t card;             /* list card */
    uint16_t card_sel;         /* selected card */
    uint16_t card_border;      /* card border, panel border */
    uint16_t divider;
    uint16_t outline;          /* idle card outline, progress bar frame */
    uint16_t text;
    uint16_t text_muted;
    uint16_t on_accent;        /* glyphs on an accent badge */
    uint16_t accent;           /* selection, highlights */
    uint16_t success;
    uint16_t danger;
    uint16_t danger_dim;       /* idle outline of a destructive item */
    uint16_t warning;
    uint16_t warning_bg;       /* card waiting for a confirmation */
    uint16_t info;
    uint16_t header;           /* overlay header and footer bars */
    uint16_t status_bg;        /* status bar, when the stock toolbar image is missing */
    uint16_t icon_well;        /* square behind a list icon */
    uint16_t icon_well_sel;
    uint16_t icon_well_border;
    uint16_t icon_outline;     /* placeholder drawn when an icon is missing */
} theme_palette_t;

typedef enum { THEME_LAYOUT_LIST = 0, THEME_LAYOUT_GRID, THEME_LAYOUT_CAROUSEL } theme_layout_t;

typedef struct {
    char name[32];             /* "classic", or the directory name under THEME_DIR */
    char label[24];            /* theme.json "name", shown in Settings */
    char dir[64];              /* asset directory, shared by palettes, empty for Classic */
    theme_palette_t pal;
    const font_aa_t *font_main;
    const font_aa_t *font_title;
    const font_aa_t *font_main_base;
    const font_aa_t *font_title_base;
    const font_aa_t *font_main_large;
    const font_aa_t *font_main_xlarge;
    const font_aa_t *font_title_large;
    const font_aa_t *font_title_xlarge;
    const font_aa_t *font_display;
    const font_aa_t *font_progress; /* Only 0-9 and %, optional on older packages. */
    bool icon_light;          /* subtle light sampled from the activity icon */
    bool glass_controls;      /* flat field, polished keys and status strip */
    theme_layout_t layout;
    bool textured_grid;
    bool grid_active_overlay;
    bool grid_art_outline;
    bool grid_uppercase;
    int grid_icon_offset_y;
    char grid_wide_icons[16][32];
    struct { char id[32], label[48]; } grid_labels[16];
    /* Navigation geometry stays stable across automatic colour changes. */
    bool footer_navigation;
    bool footer_help;
    bool telephone_keypad;
    bool flat_rows;
    bool glass_rows;
    /* Percent of the header colour Original's footer is drawn with over the wallpaper
       (theme.json "footer_opacity", 0-100): 100 is solid; below it the wallpaper shows through */
    uint8_t footer_opacity;
    char wallpaper[96];        /* remote path of the wallpaper; empty: Classic's; "none": pal.bg */
    uint8_t line_art[3];       /* RGB the dark pixels of stock line art are drawn in: near-white on
                                  dark themes, dark on light ones (theme.json "line_art") */
} theme_t;

extern theme_t g_theme;
const char *theme_grid_label(const char *activity_id, const char *fallback);

/* Loads THEME_DIR/<name>/theme.json over Classic; Classic for "classic", an empty name, or a
   theme that can't be read. Reload the config and wallpaper afterwards, since icon paths and
   the wallpaper depend on the theme. */
void theme_load(const char *name);

/* Scales the loaded theme fonts for Normal (0), Large (1), Extra-Large (2) display. */
const font_aa_t *theme_keypad_font(void);
void theme_apply_font_size(int font_size);

/* Auto follows the original theme, with the existing Hebrew face in Hebrew.
 * Explicit choices affect fonts only, not the theme's palette/navigation. */
enum { TEXT_FONT_AUTO, TEXT_FONT_CLASSIC, TEXT_FONT_INTER, TEXT_FONT_HEBREW, TEXT_FONT_COUNT };
const font_aa_t *theme_text_base(void);
const char *theme_font_family_label(void);
bool theme_font_family_loaded(void);
/* Selects theme-supplied scoped fonts before drawing the current view. */
void theme_select_fonts(unsigned view, bool inside_device);

/* The name of the theme after the current one: Classic, then the themes in THEME_DIR in
   name order */
void theme_next_name(char *out, size_t len);
void theme_next_after(const char *current, char *out, size_t len);
bool theme_available(const char *name);

/* Read palette metadata on entry to the picker. No fonts or images are
 * loaded, and no change is made to the active theme. Caller frees *out. */
typedef struct {
    char name[32], label[24];
    theme_palette_t pal;
} theme_preview_t;
int theme_list_previews(theme_preview_t **out);

/* The theme's icon for an activity keyword: <dir>/icons/<keyword>_small.png, with a large
   version beside it as <keyword>.png. False when the theme has none (Classic draws it). */
bool theme_keyword_icon(const char *keyword, char *out, size_t len);

/* Optional theme artwork keyed by the Hub's activity or device ID. */
bool theme_item_icon(const char *directory, const char *id, char *out, size_t len);

/* The theme replacement under stock/ or custom/, or the original path when absent. */
const char *theme_stock_path(const char *path, char *buf, size_t len);

/* List overrides reuse the selected theme's fonts; zero keeps its normal look. */
void theme_apply_list_text_size(void);
const font_aa_t *fb_list_font(const font_aa_t *fallback);
uint16_t fb_list_color(uint16_t fallback);
const char *fb_list_size_label(void);
const char *fb_list_color_label(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_REMOTE_THEME_H */
