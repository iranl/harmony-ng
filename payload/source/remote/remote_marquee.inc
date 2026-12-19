/* Local list-label marquee. Called only under the render lock. No timers,
 * worker threads, allocations, idle resets or RF traffic are created here. */
#include <string.h>
#include <stdio.h>

#define MARQUEE_SLOTS 32
#define MARQUEE_SPEED_PX_S 24
#define MARQUEE_GAP_PX 32

typedef struct {
    char text[256];
    int x, y, width, height, text_width, offset;
    bool rtl;
    uint64_t started, seen;
} marquee_row_t;
static marquee_row_t s_marquee_rows[MARQUEE_SLOTS];
static int s_marquee_used;
static uint64_t s_marquee_frame, s_marquee_blank;
static int s_marquee_view = -1, s_marquee_device = -2, s_marquee_settings = -1;
static char s_marquee_activity[sizeof(g_active_activity_id)];

static bool marquee_allowed(void) {
    return g_screen_on &&
        (g_current_view == VIEW_DEVICES || g_current_view == VIEW_DEVICE_BROWSER ||
         g_current_view == VIEW_SETTINGS) &&
        !g_is_ota_updating && !g_is_syncing_config && !g_is_switching_activity &&
        !ui_charging_page_active() && !ui_help_active() && !ui_sleep_active() &&
        !g_menu_open && !g_key_hint_pending && !g_link_panel_open &&
        !(g_notice_until_ms > get_monotonic_ms()) && !g_touch_is_down && !ui_scroll_active();
}

static void marquee_clear(void) {
    memset(s_marquee_rows, 0, sizeof(s_marquee_rows));
    s_marquee_used = 0;
}

void remote_marquee_begin(void) {
    if (!marquee_allowed() || s_marquee_view != (int)g_current_view ||
        s_marquee_device != g_browse_dev ||
        (g_current_view == VIEW_SETTINGS && s_marquee_settings != (int)g_settings_subview) || s_marquee_blank != s_last_blank_time_ms ||
        strcmp(s_marquee_activity, g_active_activity_id)) {
        marquee_clear();
    }
    s_marquee_view = (int)g_current_view;
    s_marquee_device = g_browse_dev;
    s_marquee_settings = (int)g_settings_subview;
    s_marquee_blank = s_last_blank_time_ms;
    snprintf(s_marquee_activity, sizeof(s_marquee_activity), "%s", g_active_activity_id);
    s_marquee_used = 0;
    s_marquee_frame++;
}

static int marquee_offset(const marquee_row_t *row, uint64_t now) {
    if (row->text_width <= row->width || now < row->started) return 0;
    unsigned period = (unsigned)row->text_width + MARQUEE_GAP_PX;
    /* Reduce before multiplying; preserve fractional pixels across every lap. */
    uint64_t elapsed = (now - row->started) % ((uint64_t)period * 1000);
    return (int)(elapsed * MARQUEE_SPEED_PX_S / 1000 % period);
}

/* Called under the render lock. Only visible overflowing labels shorten the
 * normal UI wait. No extra wakeups while the display is off or covered. */
unsigned remote_marquee_wait_ms(uint64_t now, unsigned max_wait_ms) {
    if (!marquee_allowed() || s_marquee_blank != s_last_blank_time_ms)
        return max_wait_ms;
    for (int i = 0; i < s_marquee_used; i++) {
        const marquee_row_t *row = &s_marquee_rows[i];
        if (row->seen != s_marquee_frame || now < row->started) continue;
        if (marquee_offset(row, now) != row->offset) return 0;
        unsigned phase = (unsigned)((now - row->started) % 1000) * MARQUEE_SPEED_PX_S % 1000;
        unsigned wait = (1000 - phase + MARQUEE_SPEED_PX_S - 1) / MARQUEE_SPEED_PX_S;
        if (wait < max_wait_ms) max_wait_ms = wait;
    }
    return max_wait_ms;
}

bool remote_marquee_tick(uint64_t now) {
    if (!marquee_allowed() || s_marquee_blank != s_last_blank_time_ms) {
        marquee_clear();
        return false;
    }
    for (int i = 0; i < s_marquee_used; i++) {
        const marquee_row_t *row = &s_marquee_rows[i];
        if (row->seen == s_marquee_frame && marquee_offset(row, now) != row->offset)
            return true;
    }
    return false;
}

bool remote_marquee_draw(int x, int y, int width, const char *text,
                         uint16_t color, const font_aa_t *font, bool rtl) {
    if (!text || !font || width <= 0 || !marquee_allowed()) return false;
    size_t n = strlen(text);
    if (n >= sizeof(s_marquee_rows[0].text)) return false;
    int tw = fb_text_width_aa(text, font);
    if (tw <= width || s_marquee_used >= MARQUEE_SLOTS) return false;
    marquee_row_t *row = &s_marquee_rows[s_marquee_used++];
    uint64_t now = get_monotonic_ms();
    if (row->seen + 1 != s_marquee_frame || strcmp(row->text, text) ||
        row->x != x || row->y != y || row->width != width ||
        row->height != font->height || row->text_width != tw || row->rtl != rtl) {
        memcpy(row->text, text, n + 1);
        row->x = x; row->y = y; row->width = width;
        row->height = font->height; row->text_width = tw; row->rtl = rtl;
        row->started = now;
    }
    row->seen = s_marquee_frame;
    row->offset = marquee_offset(row, now);
    int pen = rtl ? x + width - tw + row->offset : x - row->offset;
    int next_pen = pen + (rtl ? -(tw + MARQUEE_GAP_PX) : tw + MARQUEE_GAP_PX);
    /* Two copies form a continuous strip. At the modulo boundary the incoming
     * copy occupies exactly the outgoing copy's next position: no jump/hold.
     * Skip fully clipped copies to avoid shaping and drawing invisible text. */
    if (pen < x + width && pen + tw > x)
        fb_draw_text_aa_window(pen, y, text, color, font, x, x + width);
    if (next_pen < x + width && next_pen + tw > x)
        fb_draw_text_aa_window(next_pen, y, text, color, font, x, x + width);
    return true;
}
