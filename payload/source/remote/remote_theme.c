#include "remote_theme.h"
#include "remote_fb.h"
#include "remote_state.h"
#include <dirent.h>

#define CUSTOM_ASSET_PREFIX "/data/assets/custom/"
#define STOCK_ASSET_PREFIX "/opt/luadraws/appscommon/asset/"

/* A macro, so g_theme's static initializer can use it too */
#define CLASSIC_PALETTE_INIT { \
    .bg = 0x0000, .card = 0x10A2, .card_sel = 0x1945, .card_border = 0x2965, .divider = 0x2965, \
    .outline = 0x2945, .text = 0xFFFF, .text_muted = 0xD6DA, .on_accent = 0x0000, .accent = 0x067A, \
    .success = 0x27E8, .danger = 0xFA08, .danger_dim = 0x8000, .warning = 0xFFE0, .warning_bg = 0x2100, \
    .info = 0x2D7F, .header = 0x0861, .status_bg = 0x0841, .icon_well = 0x18C3, .icon_well_sel = 0x2125, \
    .icon_well_border = 0x31A6, .icon_outline = 0x32A9, \
}
static const theme_palette_t CLASSIC_PALETTE = CLASSIC_PALETTE_INIT;

theme_t g_theme = {
    .name = "classic", .label = "Classic", .pal = CLASSIC_PALETTE_INIT,
    .font_main = &g_font_main_classic, .font_title = &g_font_title_classic,
    .font_main_base = &g_font_main_classic, .font_title_base = &g_font_title_classic,
    .line_art = { 245, 245, 250 },
};

static font_aa_t *s_list_fonts[3];
enum { INSIDE_DEVICE = VIEW_COUNT, FONT_VIEW_COUNT };
static unsigned s_large_views;
static const font_aa_t *s_screen_main;
static const font_aa_t *s_screen_title;
/* The base fonts at the user's Font Size: what the views without large_text use */
static const font_aa_t *s_sized_main;
static const font_aa_t *s_sized_title;

static font_aa_t *s_scaled_main = NULL;
static font_aa_t *s_scaled_title = NULL;
static font_aa_t *s_family_fonts[6];
static int s_family_id = -1;
static void select_text_family(void);

const font_aa_t *theme_text_base(void) {
    if (s_family_id == TEXT_FONT_CLASSIC) return &g_font_main_classic;
    if (s_family_fonts[0]) return s_family_fonts[0];
    return g_theme.font_main_base ? g_theme.font_main_base : &g_font_main_classic;
}

/* Bilinear scaling supports both enlargement and shrinking. Small glyphs
 * should also be checked on the physical panel for stroke readability. */
static font_aa_t *scale_font_uncached(const font_aa_t *src, int num, int den) {
    if (!src || num <= 0 || den <= 0) return NULL;
    size_t total_px = 0;
    for (int i = 0; i < 95; i++) {
        const glyph_aa_t *sg = &src->glyphs[i];
        int dw = sg->w ? (sg->w * num + den - 1) / den : 0;
        int dh = sg->h ? (sg->h * num + den - 1) / den : 0;
        if (total_px + (size_t)dw * (size_t)dh > 65000u) continue;
        total_px += (size_t)dw * (size_t)dh;
    }
    font_aa_t *dst = malloc(sizeof(font_aa_t) + 95 * sizeof(glyph_aa_t) + (total_px ? total_px : 1));
    if (!dst) return NULL;
    glyph_aa_t *dg = (glyph_aa_t *)(dst + 1);
    uint8_t *alpha = (uint8_t *)(dg + 95);
    size_t off = 0;
    for (int i = 0; i < 95; i++) {
        const glyph_aa_t *sg = &src->glyphs[i];
        int dw = sg->w ? (sg->w * num + den - 1) / den : 0;
        int dh = sg->h ? (sg->h * num + den - 1) / den : 0;
        dg[i].ox = (int8_t)((sg->ox * num) / den);
        dg[i].oy = (int8_t)((sg->oy * num) / den);
        dg[i].adv = (uint8_t)((sg->adv * num + den / 2) / den);
        if (!dw || !dh || off + (size_t)dw * (size_t)dh > total_px) {
            dg[i].w = 0;
            dg[i].h = 0;
            dg[i].offset = (uint16_t)off;
            continue;
        }
        dg[i].w = (uint8_t)dw;
        dg[i].h = (uint8_t)dh;
        dg[i].offset = (uint16_t)off;
        const uint8_t *sa = src->alpha_data + sg->offset;
        uint8_t *da = alpha + off;
        for (int y = 0; y < dh; y++) {
            float fy = ((y + 0.5f) * sg->h) / (float)dh - 0.5f;
            int y0 = (int)fy;
            if (fy < 0) y0 = 0;
            int y1 = y0 + 1 < sg->h ? y0 + 1 : sg->h - 1;
            float wy = fy - y0;
            if (wy < 0) wy = 0;
            for (int x = 0; x < dw; x++) {
                float fx = ((x + 0.5f) * sg->w) / (float)dw - 0.5f;
                int x0 = (int)fx;
                if (fx < 0) x0 = 0;
                int x1 = x0 + 1 < sg->w ? x0 + 1 : sg->w - 1;
                float wx = fx - x0;
                if (wx < 0) wx = 0;
                float a00 = sa[y0 * sg->w + x0];
                float a10 = sa[y0 * sg->w + x1];
                float a01 = sa[y1 * sg->w + x0];
                float a11 = sa[y1 * sg->w + x1];
                float val = a00 * (1 - wx) * (1 - wy) + a10 * wx * (1 - wy) +
                            a01 * (1 - wx) * wy + a11 * wx * wy;
                int iv = (int)(val + 0.5f);
                da[y * dw + x] = (uint8_t)(iv < 0 ? 0 : (iv > 255 ? 255 : iv));
            }
        }
        off += (size_t)dw * (size_t)dh;
    }
    dst->height = (uint8_t)((src->height * num + den - 1) / den);
    dst->ascent = (uint8_t)((src->ascent * num + den - 1) / den);
    dst->glyphs = dg;
    dst->alpha_data = alpha;
    return dst;
}

/* Font pointers escape into input geometry. Keep published fonts for the
 * process lifetime, including theme and scaled fonts, so an RF language/theme
 * swap cannot free a reader's font. Bounded caches fall back when full. Files
 * changed by USB deployment are picked up on runtime restart. Writers run at
 * startup or under g_render_mutex; lookup never loads or allocates. */
static font_aa_t *scale_font_aa(const font_aa_t *base, int num, int den) {
    static struct { const font_aa_t *base; int num, den; font_aa_t *font; } cache[96];
    static size_t count;
    for (size_t i = 0; i < count; i++)
        if (cache[i].base == base && cache[i].num == num && cache[i].den == den)
            return cache[i].font;
    if (count == sizeof(cache) / sizeof(cache[0])) return NULL;
    font_aa_t *font = scale_font_uncached(base, num, den);
    if (font) {
        cache[count].base = base;
        cache[count].num = num;
        cache[count].den = den;
        cache[count++].font = font;
    }
    return font;
}

/* The original keypad uses large digits, independent of list font preferences.
   Cached once; it owns its storage and never borrows a replaceable theme font. */
const font_aa_t *theme_keypad_font(void) {
    static font_aa_t *digits;
    if(!digits)digits=scale_font_aa(&g_font_main_classic,2,1);
    return digits ? digits : &g_font_title_classic;
}

void theme_apply_font_size(int font_size) {
    fb_prepare_text_weight();
    select_text_family();
    if (!g_theme.font_main_base) g_theme.font_main_base = &g_font_main_classic;
    if (!g_theme.font_title_base) g_theme.font_title_base = &g_font_title_classic;
    s_scaled_main = NULL;
    s_scaled_title = NULL;

    const font_aa_t *main_base = theme_text_base();
    const font_aa_t *title_base = s_family_id == TEXT_FONT_CLASSIC ? &g_font_title_classic
        : s_family_fonts[3] ? s_family_fonts[3] : g_theme.font_title_base;
    bool custom = s_family_id == TEXT_FONT_CLASSIC || s_family_fonts[0];
    const font_aa_t *main_large = custom ? s_family_fonts[1] : g_theme.font_main_large;
    const font_aa_t *main_xlarge = custom ? s_family_fonts[2] : g_theme.font_main_xlarge;
    const font_aa_t *title_large = custom ? s_family_fonts[4] : g_theme.font_title_large;
    const font_aa_t *title_xlarge = custom ? s_family_fonts[5] : g_theme.font_title_xlarge;
    const font_aa_t *main_f = main_base;
    const font_aa_t *title_f = title_base;

    /* A theme's large_text views keep its own fonts (theme_select_fonts); every other view
       follows the user's Font Size */
    if (font_size == RF_FONT_LARGE) {
        if (main_large) main_f = main_large;
        else { s_scaled_main = scale_font_aa(main_base, 5, 4); if (s_scaled_main) main_f = s_scaled_main; }
        if (title_large) title_f = title_large;
        else { s_scaled_title = scale_font_aa(title_base, 5, 4); if (s_scaled_title) title_f = s_scaled_title; }
    } else if (font_size == RF_FONT_XLARGE) {
        if (main_xlarge) main_f = main_xlarge;
        else { s_scaled_main = scale_font_aa(main_base, 7, 5); if (s_scaled_main) main_f = s_scaled_main; }
        if (title_xlarge) title_f = title_xlarge;
        else { s_scaled_title = scale_font_aa(title_base, 7, 5); if (s_scaled_title) title_f = s_scaled_title; }
    }
    g_theme.font_main = s_sized_main = main_f;
    g_theme.font_title = s_sized_title = title_f;
    theme_apply_list_text_size();
}

static const struct { const char *name; size_t offset; } PALETTE_ROLES[] = {
#define ROLE(r) { #r, offsetof(theme_palette_t, r) }
    ROLE(bg), ROLE(card), ROLE(card_sel), ROLE(card_border), ROLE(divider), ROLE(outline), ROLE(text),
    ROLE(text_muted), ROLE(on_accent), ROLE(accent), ROLE(success), ROLE(danger), ROLE(danger_dim),
    ROLE(warning), ROLE(warning_bg), ROLE(info), ROLE(header), ROLE(status_bg), ROLE(icon_well),
    ROLE(icon_well_sel), ROLE(icon_well_border), ROLE(icon_outline),
#undef ROLE
};

static bool readable(const char *path) {
    char buf[256];
    return access(remote_fs_path(path, buf, sizeof(buf)), R_OK) == 0;
}

static char *read_file(const char *path, long *size_out) {
    char buf[256];
    FILE *f = fopen(remote_fs_path(path, buf, sizeof(buf)), "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *data = (size > 0 && size < 512 * 1024) ? malloc(size + 1) : NULL;
    if (data && fread(data, 1, size, f) != (size_t)size) {
        free(data);
        data = NULL;
    }
    fclose(f);
    if (data) data[size] = '\0';
    if (size_out) *size_out = size;
    return data;
}

/* A font in the .faa format the host renderer writes (tools/remote_render, "font"):
   "FAA1", height, ascent, data length (u32 LE), 95 glyphs of w, h, ox, oy, adv, offset (u16 LE)
   for ASCII 32..126, then the alpha data. One allocation, so free() releases it. */
static font_aa_t *load_font_uncached(const char *path) {
    long size = 0;
    uint8_t *file = (uint8_t *)read_file(path, &size);
    const long head = 4 + 2 + 4, glyphs = 95 * 7;
    if (!file || size < head + glyphs || memcmp(file, "FAA1", 4) != 0) {
        free(file);
        return NULL;
    }
    uint32_t data_len = file[6] | file[7] << 8 | (uint32_t)file[8] << 16 | (uint32_t)file[9] << 24;
    /* Unsigned and without a sum: on the remote long is 32 bits, so (long)data_len went negative
     * for a length of 2 GiB or more, the check passed, and the allocation below wrapped */
    if (data_len > (unsigned long)(size - head - glyphs)) {
        free(file);
        return NULL;
    }
    font_aa_t *font = malloc(sizeof(font_aa_t) + 95 * sizeof(glyph_aa_t) + data_len);
    if (!font) {
        free(file);
        return NULL;
    }
    glyph_aa_t *g = (glyph_aa_t *)(font + 1);
    uint8_t *alpha = (uint8_t *)(g + 95);
    for (int i = 0; i < 95; i++) {
        const uint8_t *r = file + head + i * 7;
        g[i] = (glyph_aa_t){ r[0], r[1], (int8_t)r[2], (int8_t)r[3], r[4], (uint16_t)(r[5] | r[6] << 8) };
        if (g[i].offset + g[i].w * g[i].h > data_len) g[i].w = g[i].h = 0;
    }
    memcpy(alpha, file + head + glyphs, data_len);
    font->height = file[4];
    font->ascent = file[5];
    font->glyphs = g;
    font->alpha_data = alpha;
    free(file);
    return font;
}

static font_aa_t *load_font(const char *path) {
    static struct { char path[160]; font_aa_t *font; } cache[48];
    static size_t count;
    for (size_t i = 0; i < count; i++)
        if (!strcmp(cache[i].path, path)) return cache[i].font;
    if (strlen(path) >= sizeof(cache[0].path) ||
        count == sizeof(cache) / sizeof(cache[0])) return NULL;
    font_aa_t *font = load_font_uncached(path);
    if (font) {
        snprintf(cache[count].path, sizeof(cache[count].path), "%s", path);
        cache[count++].font = font;
    }
    return font;
}

/* Only called at startup or under g_render_mutex. Input/layout getters never
 * open files or allocate. The six assets are installed over USB, not in OTA. */
static void select_text_family(void) {
    int id = g_font_family;
    if (id < 0 || id >= TEXT_FONT_COUNT) id = TEXT_FONT_AUTO;
    if (id == TEXT_FONT_AUTO && g_language == REMOTE_LANG_HE) id = TEXT_FONT_HEBREW;
    if (id == s_family_id) return;
    for (int i = 0; i < 3; i++) { s_list_fonts[i] = NULL; }
    for (int i = 0; i < 6; i++) { s_family_fonts[i] = NULL; }
    s_family_id = id;
    if (id != TEXT_FONT_INTER && id != TEXT_FONT_HEBREW) return;
    const char *roles[] = {"main", "main_large", "main_xlarge", "title", "title_large", "title_xlarge"};
    const int heights[] = {15, 19, 22, 19, 22, 26};
    bool valid = true;
    for (int i = 0; i < 6; i++) {
        char path[128];
        snprintf(path, sizeof(path), "/data/remote_font_%s_%s.faa", id == TEXT_FONT_INTER ? "inter" : "hebrew", roles[i]);
        s_family_fonts[i] = load_font(path);
        if (!s_family_fonts[i] || s_family_fonts[i]->height != heights[i] ||
            s_family_fonts[i]->ascent > s_family_fonts[i]->height) valid = false;
    }
    if (!valid) {
        for (int i = 0; i < 6; i++) { s_family_fonts[i] = NULL; }
        printf("[-] Font family %d unavailable; keeping the theme font\n", id);
    }
}

bool theme_font_family_loaded(void) {
    return (s_family_id != TEXT_FONT_INTER && s_family_id != TEXT_FONT_HEBREW) || s_family_fonts[0];
}

const char *theme_font_family_label(void) {
    switch (g_font_family) {
        case TEXT_FONT_CLASSIC: return "Classic";
        case TEXT_FONT_INTER: return "Inter";
        case TEXT_FONT_HEBREW: return tr(STR_FONT_HEBREW);
        default: return tr(STR_FONT_AUTO);
    }
}

static void set_font(const font_aa_t **slot, const font_aa_t *classic, const cJSON *fonts, const char *role) {
    *slot = classic;
    const cJSON *file = cJSON_GetObjectItem(fonts, role);
    if (!cJSON_IsString(file)) return;
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", g_theme.dir, file->valuestring);
    font_aa_t *font = load_font(path);
    if (font) *slot = font;
    else printf("[-] Theme %s: can't load font %s\n", g_theme.name, path);
}

static unsigned read_large_views(const cJSON *root) {
    static const char *const views[FONT_VIEW_COUNT] = {
        [VIEW_ACTIVITIES] = "activities", [VIEW_DEVICES] = "activity",
        [VIEW_DEVICE_BROWSER] = "devices", [VIEW_SETTINGS] = "settings",
        [INSIDE_DEVICE] = "device",
    };
    unsigned mask = 0;
    const cJSON *view;
    cJSON_ArrayForEach(view, cJSON_GetObjectItem(root, "large_text")) {
        if (!cJSON_IsString(view)) continue;
        for (unsigned i = 0; i < FONT_VIEW_COUNT; i++) {
            if (views[i] && strcmp(views[i], view->valuestring) == 0) mask |= 1u << i;
        }
    }
    return mask;
}

void theme_select_fonts(unsigned view, bool inside_device) {
    if (!s_large_views) return;
    if (view == VIEW_DEVICE_BROWSER && inside_device) view = INSIDE_DEVICE;
    bool large = view < FONT_VIEW_COUNT && (s_large_views & (1u << view));
    const font_aa_t *sized_main = s_sized_main ? s_sized_main : g_theme.font_main_base;
    const font_aa_t *sized_title = s_sized_title ? s_sized_title : g_theme.font_title_base;
    if (large) {   /* the theme's own large fonts, or its base fonts when it names none */
        g_theme.font_main = s_screen_main ? s_screen_main : g_theme.font_main_base;
        g_theme.font_title = s_screen_title ? s_screen_title : g_theme.font_title_base;
    } else {       /* the user's Font Size */
        g_theme.font_main = sized_main;
        g_theme.font_title = sized_title;
    }
}

/* "#RRGGBB" as RGB565 */
static bool parse_colour(const char *s, uint16_t *out) {
    unsigned int r, g, b;
    if (!s || strlen(s) != 7 || sscanf(s, "#%2x%2x%2x", &r, &g, &b) != 3) return false;
    *out = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    return true;
}

static void read_palette(const cJSON *root, theme_palette_t *pal) {
    const cJSON *palette = cJSON_GetObjectItem(root, "palette");
    for (size_t i = 0; i < sizeof(PALETTE_ROLES) / sizeof(PALETTE_ROLES[0]); i++) {
        const cJSON *c = cJSON_GetObjectItem(palette, PALETTE_ROLES[i].name);
        if (cJSON_IsString(c)) parse_colour(c->valuestring, (uint16_t *)((char *)pal + PALETTE_ROLES[i].offset));
    }
}

/* The active theme and the picker must use the same label. Leave complete
 * UTF-8 characters at the end of a long custom name. */
static void theme_label(const cJSON *root, const char *name, char *out, size_t size) {
    const cJSON *label = cJSON_GetObjectItem(root, "name");
    const char *text = cJSON_IsString(label) && label->valuestring[0] ? label->valuestring : name;
    size_t n = strlen(text);
    if (n >= size) {
        n = size - 1;
        while (n && (text[n] & 0xc0) == 0x80) n--;
    }
    memcpy(out, text, n);
    out[n] = 0;
}

static int preview_order(const void *a, const void *b) {
    const theme_preview_t *left = a, *right = b;
    /* Pair Dark with Light. Keep Classic after the six bundled themes,
     * followed by user-installed themes in name order. */
    int l = rf_theme_id(left->name), r = rf_theme_id(right->name);
    if (l <= 1) l = l ? 256 : 257;
    if (r <= 1) r = r ? 256 : 257;
    return l == r ? strcmp(left->name, right->name) : l - r;
}

int theme_list_previews(theme_preview_t **out) {
    char buf[256];
    int count = 1, capacity = 8;
    theme_preview_t *items = malloc(capacity * sizeof(*items));
    *out = NULL;
    if (!items) return 0;
    items[0] = (theme_preview_t){ "classic", "Classic", CLASSIC_PALETTE };
    DIR *dir = opendir(remote_fs_path(THEME_DIR, buf, sizeof(buf)));
    struct dirent *e;
    while (dir && (e = readdir(dir)) != NULL) {
        char name[sizeof(items->name)];
        size_t len = strlen(e->d_name);
        if (e->d_name[0] == '.' || len >= sizeof(name) || !strcmp(e->d_name, "classic")) continue;
        memcpy(name, e->d_name, len + 1);
        char path[160];
        snprintf(path, sizeof(path), THEME_DIR "/%s/theme.json", name);
        char *json = read_file(path, NULL);
        cJSON *root = json ? cJSON_Parse(json) : NULL;
        free(json);
        if (!cJSON_IsObject(root)) { cJSON_Delete(root); continue; }
        if (count == capacity) {
            theme_preview_t *more = realloc(items, 2 * capacity * sizeof(*items));
            if (!more) { cJSON_Delete(root); break; }
            items = more;
            capacity *= 2;
        }
        theme_preview_t *item = &items[count++];
        memcpy(item->name, name, len + 1);
        theme_label(root, name, item->label, sizeof(item->label));
        item->pal = CLASSIC_PALETTE;
        read_palette(root, &item->pal);
        cJSON_Delete(root);
    }
    if (dir) closedir(dir);
    qsort(items, count, sizeof(*items), preview_order);
    *out = items;
    return count;
}

void theme_load(const char *name) {
    for (int i = 0; i < 3; i++) {
        s_list_fonts[i] = NULL;
    }
    const font_aa_t *main_font = g_theme.font_main_base ? g_theme.font_main_base : &g_font_main_classic;
    const font_aa_t *title_font = g_theme.font_title_base ? g_theme.font_title_base : &g_font_title_classic;
    snprintf(g_theme.name, sizeof(g_theme.name), "classic");
    snprintf(g_theme.label, sizeof(g_theme.label), "Classic");
    g_theme.dir[0] = '\0';
    g_theme.pal = CLASSIC_PALETTE;
    g_theme.layout = THEME_LAYOUT_LIST;
    g_theme.wallpaper[0] = '\0';
    g_theme.line_art[0] = 245; g_theme.line_art[1] = 245; g_theme.line_art[2] = 250;
    g_theme.font_main_base = main_font;
    g_theme.font_title_base = title_font;
    g_theme.font_main = main_font;
    g_theme.font_title = title_font;

    cJSON *root = NULL;
    if (name && name[0] && strcmp(name, "classic") != 0 && !strchr(name, '/')) {
        char path[160];
        snprintf(path, sizeof(path), THEME_DIR "/%s/theme.json", name);
        char *json = read_file(path, NULL);
        root = json ? cJSON_Parse(json) : NULL;
        free(json);
        if (root) {
            snprintf(g_theme.name, sizeof(g_theme.name), "%s", name);
            /* A palette variant only overrides colour roles (and optionally its own
               wallpaper.png). Resolve shared fonts, icons and stock glyphs from its sibling. */
            const cJSON *assets = cJSON_GetObjectItem(root, "assets");
            const char *dir = cJSON_IsString(assets) ? assets->valuestring : "";
            if (!*dir || strlen(dir) >= sizeof(g_theme.name) ||
                dir[strspn(dir, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")])
                dir = name;
            snprintf(g_theme.dir, sizeof(g_theme.dir), THEME_DIR "/%s", dir);
            theme_label(root, name, g_theme.label, sizeof(g_theme.label));
        } else {
            printf("[-] Theme %s: can't read %s, using Classic\n", name, path);
        }
    }

    read_palette(root, &g_theme.pal);
    const cJSON *line_art = cJSON_GetObjectItem(root, "line_art");
    unsigned int lr, lg, lb;
    if (cJSON_IsString(line_art) && strlen(line_art->valuestring) == 7 &&
        sscanf(line_art->valuestring, "#%2x%2x%2x", &lr, &lg, &lb) == 3) {
        g_theme.line_art[0] = (uint8_t)lr; g_theme.line_art[1] = (uint8_t)lg; g_theme.line_art[2] = (uint8_t)lb;
    }
    const cJSON *fonts = cJSON_GetObjectItem(root, "fonts");
    set_font(&g_theme.font_main_base, &g_font_main_classic, fonts, "main");
    set_font(&g_theme.font_title_base, &g_font_title_classic, fonts, "title");
    set_font(&g_theme.font_main_large, NULL, fonts, "main_large");
    set_font(&g_theme.font_main_xlarge, NULL, fonts, "main_xlarge");
    set_font(&g_theme.font_title_large, NULL, fonts, "title_large");
    set_font(&g_theme.font_title_xlarge, NULL, fonts, "title_xlarge");
    set_font(&g_theme.font_display, NULL, fonts, "display");
    set_font(&g_theme.font_progress, NULL, fonts, "progress");
    g_theme.font_main = g_theme.font_main_base;
    g_theme.font_title = g_theme.font_title_base;
    g_theme.icon_light = cJSON_IsTrue(cJSON_GetObjectItem(root, "icon_light"));
    s_large_views = read_large_views(root);
    const cJSON *screen_fonts = s_large_views ? cJSON_GetObjectItem(root, "fonts_large") : NULL;
    set_font(&s_screen_main, NULL, screen_fonts, "main");
    set_font(&s_screen_title, NULL, screen_fonts, "title");
    const cJSON *rows = cJSON_GetObjectItemCaseSensitive(root, "rows");
    g_theme.glass_rows = cJSON_IsString(rows) && !strcmp(rows->valuestring, "glass");
    g_theme.flat_rows = cJSON_IsString(rows) && !strcmp(rows->valuestring, "flat");
    const cJSON *pad = cJSON_GetObjectItemCaseSensitive(root, "keypad");
    g_theme.telephone_keypad = cJSON_IsString(pad) && !strcmp(pad->valuestring, "telephone");
    const cJSON *nav = cJSON_GetObjectItemCaseSensitive(root, "navigation");
    g_theme.footer_navigation = cJSON_IsString(nav) && !strcmp(nav->valuestring, "footer");
    const cJSON *center = cJSON_GetObjectItemCaseSensitive(root, "footer_center");
    g_theme.footer_help = g_theme.footer_navigation && cJSON_IsString(center) &&
                          !strcmp(center->valuestring, "help");
    const cJSON *footer_opacity = cJSON_GetObjectItemCaseSensitive(root, "footer_opacity");
    g_theme.footer_opacity = 100;
    if (cJSON_IsNumber(footer_opacity) && footer_opacity->valuedouble >= 0 && footer_opacity->valuedouble <= 100)
        g_theme.footer_opacity = (uint8_t)footer_opacity->valuedouble;
    const cJSON *layout = cJSON_GetObjectItem(root, "layout");
    if (cJSON_IsString(layout) && strcmp(layout->valuestring, "grid") == 0) g_theme.layout = THEME_LAYOUT_GRID;
    if (cJSON_IsString(layout) && strcmp(layout->valuestring, "carousel") == 0) g_theme.layout = THEME_LAYOUT_CAROUSEL;
    const cJSON *grid_style = cJSON_GetObjectItem(root, "grid_style");
    g_theme.textured_grid = cJSON_IsString(grid_style) && strcmp(grid_style->valuestring, "textured") == 0;
    g_theme.grid_active_overlay = false;
    g_theme.grid_icon_offset_y = 0;
    if (g_theme.textured_grid) {
        char path[96];
        snprintf(path, sizeof(path), "%s/grid/tile_active_overlay.png", g_theme.dir);
        g_theme.grid_active_overlay = readable(path);
    }
    g_theme.grid_art_outline = g_theme.textured_grid && cJSON_IsTrue(cJSON_GetObjectItem(root, "grid_art_outline"));
    const cJSON *icon_offset = cJSON_GetObjectItem(root, "grid_icon_offset_y");
    if (g_theme.textured_grid && cJSON_IsNumber(icon_offset) &&
        icon_offset->valuedouble == icon_offset->valueint &&
        icon_offset->valueint >= 0 && icon_offset->valueint <= 12) {
        g_theme.grid_icon_offset_y = icon_offset->valueint;
    }
    g_theme.grid_uppercase = g_theme.textured_grid && cJSON_IsTrue(cJSON_GetObjectItem(root, "grid_uppercase"));
    memset(g_theme.grid_labels, 0, sizeof(g_theme.grid_labels));
    const cJSON *labels = cJSON_GetObjectItem(root, "grid_labels");
    if (g_theme.textured_grid && cJSON_IsObject(labels)) {
        size_t i = 0;
        const cJSON *label;
        cJSON_ArrayForEach(label, labels) {
            if (i == sizeof(g_theme.grid_labels) / sizeof(g_theme.grid_labels[0])) break;
            if (!cJSON_IsString(label) || !label->string || !label->string[0] || !label->valuestring[0] ||
                strlen(label->string) >= sizeof(g_theme.grid_labels[0].id) ||
                strlen(label->valuestring) >= sizeof(g_theme.grid_labels[0].label)) continue;
            strcpy(g_theme.grid_labels[i].id, label->string);
            strcpy(g_theme.grid_labels[i++].label, label->valuestring);
        }
    }
    memset(g_theme.grid_wide_icons, 0, sizeof(g_theme.grid_wide_icons));
    const cJSON *wide_icons = cJSON_GetObjectItem(root, "grid_wide_icons");
    if (g_theme.textured_grid && cJSON_IsArray(wide_icons)) {
        size_t i = 0;
        const cJSON *id;
        cJSON_ArrayForEach(id, wide_icons) {
            if (i == sizeof(g_theme.grid_wide_icons) / sizeof(g_theme.grid_wide_icons[0])) break;
            if (!cJSON_IsString(id) || !id->valuestring[0] ||
                strlen(id->valuestring) >= sizeof(g_theme.grid_wide_icons[0])) continue;
            snprintf(g_theme.grid_wide_icons[i++], sizeof(g_theme.grid_wide_icons[0]), "%s", id->valuestring);
        }
    }
    const cJSON *wallpaper = cJSON_GetObjectItem(root, "wallpaper");
    if (cJSON_IsString(wallpaper) && strcmp(wallpaper->valuestring, "none") == 0) {
        snprintf(g_theme.wallpaper, sizeof(g_theme.wallpaper), "none");
    } else if (cJSON_IsString(wallpaper) && wallpaper->valuestring[0]) {
        char own[sizeof(g_theme.wallpaper)];
        int n = snprintf(own, sizeof(own), THEME_DIR "/%s/%s", g_theme.name, wallpaper->valuestring);
        if (n > 0 && (size_t)n < sizeof(own) && readable(own))
            memcpy(g_theme.wallpaper, own, (size_t)n + 1);
        else
            snprintf(g_theme.wallpaper, sizeof(g_theme.wallpaper), "%s/%s", g_theme.dir, wallpaper->valuestring);
    }
    g_theme.glass_controls = !strcmp(g_theme.wallpaper, "none") &&
                             cJSON_IsTrue(cJSON_GetObjectItem(root, "glass_controls"));
    cJSON_Delete(root);
    theme_apply_font_size(g_font_size);
    theme_apply_list_text_size();
}

bool theme_available(const char *name) {
    if (!name || !name[0] || strchr(name, '/') || strlen(name) >= 32) return false;
    if (!strcmp(name, "classic")) return true;
    char path[160];
    snprintf(path, sizeof(path), THEME_DIR "/%s/theme.json", name);
    char *json = read_file(path, NULL);
    cJSON *root = json ? cJSON_Parse(json) : NULL;
    bool valid = cJSON_IsObject(root);
    cJSON_Delete(root);
    free(json);
    return valid;
}

void theme_next_name(char *out, size_t len) {
    theme_next_after(g_theme.name, out, len);
}

void theme_next_after(const char *current, char *out, size_t len) {
    /* The next name after the current one in sort order; Classic sorts before every theme */
    char next[32] = "", buf[256];
    bool is_classic = strcmp(current, "classic") == 0;
    DIR *d = opendir(remote_fs_path(THEME_DIR, buf, sizeof(buf)));
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof(next) || strcmp(e->d_name, "classic") == 0) continue;
        char json[160];
        snprintf(json, sizeof(json), THEME_DIR "/%s/theme.json", e->d_name);
        if (!readable(json)) continue;
        if ((is_classic || strcmp(e->d_name, current) > 0) && (!next[0] || strcmp(e->d_name, next) < 0)) {
            snprintf(next, sizeof(next), "%s", e->d_name);
        }
    }
    if (d) closedir(d);
    snprintf(out, len, "%s", next[0] ? next : "classic");
}

const char *theme_grid_label(const char *activity_id, const char *fallback) {
    for (size_t i = 0; i < sizeof(g_theme.grid_labels) / sizeof(g_theme.grid_labels[0]); ++i) {
        if (!g_theme.grid_labels[i].id[0]) break;
        if (strcmp(g_theme.grid_labels[i].id, activity_id) == 0) return g_theme.grid_labels[i].label;
    }
    return fallback;
}

bool theme_keyword_icon(const char *keyword, char *out, size_t len) {
    if (!g_theme.dir[0] || !keyword || !keyword[0]) return false;
    char path[160];
    snprintf(path, sizeof(path), "%s/icons/%s_small.png", g_theme.dir, keyword);
    if (!readable(path)) return false;
    snprintf(out, len, "%s", path);
    return true;
}

bool theme_item_icon(const char *directory, const char *id, char *out, size_t len) {
    if (!g_theme.dir[0] || !id || !id[0] ||
        id[strspn(id, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-")]) return false;
    char path[160];
    int n = snprintf(path, sizeof(path), "%s/%s/%s.png", g_theme.dir, directory, id);
    if (n < 0 || (size_t)n >= sizeof(path) || (size_t)n >= len || !readable(path)) return false;
    memcpy(out, path, (size_t)n + 1);
    return true;
}

const char *theme_stock_path(const char *path, char *buf, size_t len) {
    if (!g_theme.dir[0] || !path) return path;
    int n;
    if (strncmp(path, STOCK_ASSET_PREFIX, sizeof(STOCK_ASSET_PREFIX) - 1) == 0) {
        n = snprintf(buf, len, "%s/stock/%s", g_theme.dir, path + sizeof(STOCK_ASSET_PREFIX) - 1);
    } else if (strncmp(path, CUSTOM_ASSET_PREFIX, sizeof(CUSTOM_ASSET_PREFIX) - 1) == 0) {
        if (!g_prefer_theme_icons && readable(path)) return path;
        const char *name = path + sizeof(CUSTOM_ASSET_PREFIX) - 1;
        if (!name[0] || strchr(name, '/') || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return path;
        n = snprintf(buf, len, "%s/custom/%s", g_theme.dir, name);
    } else return path;
    return n >= 0 && (size_t)n < len && readable(buf) ? buf : path;
}

/* Called under the render mutex, after loading a theme or selecting a size.
 * Populate the cache here: layout/input queries must never allocate fonts. */
void theme_apply_list_text_size(void) {
    if (g_list_text_size < 1 || g_list_text_size > 3) return;
    int i = g_list_text_size - 1;
    static const int heights[] = {13, 19, 23};
    const font_aa_t *base = theme_text_base();
    if (base && base->height && !s_list_fonts[i])
        s_list_fonts[i] = scale_font_aa(base, heights[i], base->height);
}

const font_aa_t *fb_list_font(const font_aa_t *fallback) {
    if (g_list_text_size < 1 || g_list_text_size > 3) return fallback;
    int i = g_list_text_size - 1;
    const font_aa_t *base = theme_text_base();
    if (!base || !base->height) return fallback;
    return s_list_fonts[i] ? s_list_fonts[i] : base;
}
uint16_t fb_list_color(uint16_t fallback) {
    static const uint16_t colors[] = {0, 0xffff, 0x0000, 0x07ff, 0x07e0, 0xffe0, 0xfd20, 0xf81f, 0x5dff};
    if (g_list_text_color > 0 && g_list_text_color < 9) return colors[g_list_text_color];
    return fallback;
}
const char *fb_list_size_label(void) {
    const remote_str_id_t ids[] = {STR_DETAIL_THEME, STR_TEXT_SMALL, STR_FONT_LARGE, STR_FONT_XLARGE};
    return tr(ids[g_list_text_size >= 0 && g_list_text_size < 4 ? g_list_text_size : 0]);
}
const char *fb_list_color_label(void) {
    const remote_str_id_t ids[] = {STR_DETAIL_THEME, STR_COLOR_WHITE, STR_COLOR_BLACK, STR_COLOR_CYAN, STR_COLOR_GREEN, STR_COLOR_YELLOW, STR_COLOR_ORANGE, STR_COLOR_PINK, STR_COLOR_BLUE};
    return tr(ids[g_list_text_color >= 0 && g_list_text_color < 9 ? g_list_text_color : 0]);
}
