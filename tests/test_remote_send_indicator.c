/* The send light right of the signal bars: lit from a command frame until the Hub's ACK (at least
 * LINK_TX_MIN_MS), lit while a key is held, red for LINK_TX_FAILED_MS when no ACK comes. The UI
 * loop redraws only the dot's rectangle, never the bars, in every theme, and nothing with the
 * screen off; nothing else in the status bar reaches the dot in any theme, language or size,
 * with long titles too. */
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include "remote/remote_state.h"
#include "remote/remote_ui.h"
#include "remote/remote_fb.h"
#include "remote/remote_link.h"

static uint64_t now_ms = 100000;
static link_quality_t quality = { LINK_OK, 4, 100, 100 };
static int rects, rx, ry, rw, rh;

uint64_t __wrap_get_monotonic_ms(void) { return now_ms; }
void __wrap_link_quality(uint64_t now, link_quality_t *q) { (void)now; *q = quality; }
void __wrap_read_remote_battery(void) {}
time_t __wrap_ui_wall_time(void) { return 1700000000; }
bool __wrap_blit_png_file(int x, int y, int w, int h, const char *p) {
    (void)x; (void)y; (void)w; (void)h; (void)p;
    return false;
}
void __wrap_fb_present_rect(const uint16_t *frame, int x, int y, int w, int h) {
    assert(frame == g_backbuffer);
    rects++; rx = x; ry = y; rw = w; rh = h;
}

static void check_logic(void) {
    link_tx_reset();
    assert(link_tx_state(now_ms) == LINK_TX_IDLE && link_tx_next_ms(now_ms) == -1);

    /* No ACK asked: lit for the minimum, then out */
    link_tx_sent(-1, false, now_ms);
    assert(link_tx_state(now_ms) == LINK_TX_SENDING && link_tx_next_ms(now_ms) == LINK_TX_MIN_MS);
    now_ms += LINK_TX_MIN_MS - 1;
    assert(link_tx_state(now_ms) == LINK_TX_SENDING);
    now_ms += 1;
    assert(link_tx_state(now_ms) == LINK_TX_IDLE);

    /* A fast ACK still shows for the minimum; a slow one ends the light when it comes */
    link_tx_sent(1, true, now_ms);
    link_tx_acked(now_ms + 5);
    assert(link_tx_state(now_ms + 5) == LINK_TX_SENDING); /* the key is down */
    link_tx_sent(0, true, now_ms + 10);
    link_tx_acked(now_ms + 12);
    assert(link_tx_state(now_ms + 12) == LINK_TX_SENDING);
    assert(link_tx_state(now_ms + LINK_TX_MIN_MS) == LINK_TX_IDLE);
    now_ms += 1000;
    link_tx_sent(-1, true, now_ms);
    assert(link_tx_state(now_ms + 100) == LINK_TX_SENDING); /* the sender still waits */
    link_tx_acked(now_ms + 100);
    assert(link_tx_state(now_ms + 100) == LINK_TX_IDLE);

    /* A held key: lit through the hold frames until its release is acknowledged */
    now_ms += 1000;
    link_tx_sent(1, true, now_ms);
    link_tx_acked(now_ms + 3);
    for (int i = 1; i <= 5; i++) {
        link_tx_sent(2, false, now_ms + 300 * i);
        assert(link_tx_state(now_ms + 300 * i + 200) == LINK_TX_SENDING);
    }
    link_tx_sent(0, true, now_ms + 1700);
    assert(link_tx_state(now_ms + 1720) == LINK_TX_SENDING);
    link_tx_acked(now_ms + 1730);
    now_ms += 1730;
    assert(link_tx_state(now_ms) == LINK_TX_IDLE); /* out with the release's ACK */

    /* A key whose release never went out goes dark on its own */
    now_ms += 1000;
    link_tx_sent(1, false, now_ms);
    assert(link_tx_next_ms(now_ms) == LINK_TX_HELD_MS);
    assert(link_tx_state(now_ms + LINK_TX_HELD_MS - 1) == LINK_TX_SENDING);
    assert(link_tx_state(now_ms + LINK_TX_HELD_MS) == LINK_TX_IDLE);

    /* No ACK for the frame or its retry: red, then normal again */
    now_ms += 5000;
    link_tx_sent(1, true, now_ms);
    link_tx_ack_retry(now_ms + LINK_TX_ACK_MS);
    assert(link_tx_next_ms(now_ms + LINK_TX_ACK_MS) == LINK_TX_ACK_MS);
    now_ms += 2 * LINK_TX_ACK_MS;
    assert(link_tx_state(now_ms) == LINK_TX_FAILED);
    assert(link_tx_next_ms(now_ms) == LINK_TX_FAILED_MS);
    link_tx_sent(2, false, now_ms + 100); /* a hold leaves the red standing */
    assert(link_tx_state(now_ms + 100) == LINK_TX_FAILED);
    assert(link_tx_state(now_ms + LINK_TX_FAILED_MS) == LINK_TX_SENDING); /* still held */
    link_tx_sent(0, false, now_ms + LINK_TX_FAILED_MS);
    now_ms += LINK_TX_FAILED_MS + LINK_TX_MIN_MS;
    assert(link_tx_state(now_ms) == LINK_TX_IDLE);

    /* The retry's ACK, late but within its wait: no red */
    now_ms += 1000;
    link_tx_sent(-1, true, now_ms);
    link_tx_ack_retry(now_ms + LINK_TX_ACK_MS);
    link_tx_acked(now_ms + LINK_TX_ACK_MS + 30);
    assert(link_tx_state(now_ms + LINK_TX_ACK_MS + 30) == LINK_TX_IDLE);
    assert(link_tx_state(now_ms + 10 * LINK_TX_ACK_MS) == LINK_TX_IDLE);

    /* A new command ends the red at once */
    now_ms += 1000;
    link_tx_sent(-1, true, now_ms);
    now_ms += 3 * LINK_TX_ACK_MS; /* the sender's fallback deadline */
    assert(link_tx_state(now_ms) == LINK_TX_FAILED);
    link_tx_sent(-1, false, now_ms + 10);
    assert(link_tx_state(now_ms + 10) == LINK_TX_SENDING);
    now_ms += 1000;
    assert(link_tx_state(now_ms) == LINK_TX_IDLE);

    /* Other threads wake the UI loop through the pipe */
    int fd = link_tx_wake_fd();
    assert(fd >= 0 && link_tx_wake_fd() == fd);
    link_tx_sent(-1, false, now_ms);
    char c;
    assert(read(fd, &c, 1) == 1);
    link_tx_wake_drain();
    assert(read(fd, &c, 1) < 0);
    now_ms += 1000;
}

static uint16_t before[FB_WIDTH * FB_HEIGHT];
static double worst_green = 99;
static int dot_x, link_x;
static bool checking_text;
static int texts;

/* Nothing else in the status bar may reach the dot's rectangle or the bars (rows 10-21) */
static bool hits_dot(int x, int y, int w, int h) {
    return x < dot_x + SEND_DOT_SIZE && x + w > dot_x && y < SEND_DOT_Y + SEND_DOT_SIZE && y + h > SEND_DOT_Y;
}
static bool hits_bars(int x, int y, int w, int h) {
    return x < link_x + 15 && x + w > link_x && y < 22 && y + h > 10;
}
void __real_fb_draw_text_aa(int, int, const char *, uint16_t, const font_aa_t *);
void __wrap_fb_draw_text_aa(int x, int y, const char *text, uint16_t color, const font_aa_t *font) {
    if (checking_text && y < UI_CONTENT_Y) {
        texts++;
        int w = fb_text_width_aa(text, font);
        if (hits_dot(x, y, w, font->height) || hits_bars(x, y, w, font->height)) {
            fprintf(stderr, "[-] theme %s language %d: \"%s\" at %d,%d over the send dot at %d,%d or the bars at %d\n",
                    g_theme.name, g_language, text, x, y, dot_x, SEND_DOT_Y, link_x);
            assert(0);
        }
    }
    __real_fb_draw_text_aa(x, y, text, color, font);
}

/* Only the dot's rectangle differs from the frame before */
static void check_rect_only(void) {
    assert(rx == dot_x && ry == SEND_DOT_Y && rw == SEND_DOT_SIZE && rh == SEND_DOT_SIZE);
    for (int y = 0; y < FB_HEIGHT; y++)
        for (int x = 0; x < FB_WIDTH; x++)
            if (x < rx || x >= rx + rw || y < ry || y >= ry + rh)
                assert(g_backbuffer[y * FB_WIDTH + x] == before[y * FB_WIDTH + x]);
}

static int count_ink(uint16_t ink) {
    int n = 0;
    for (int y = ry; y < ry + rh; y++)
        for (int x = rx; x < rx + rw; x++)
            if (g_backbuffer[y * FB_WIDTH + x] == ink) n++;
    return n;
}

/* The bars as they always were: bar i is 3 px wide at link_x + 4i, 3 + 3i rows tall, ending on
 * row 21, in the signal colour or the idle one */
static void check_bars(const header_layout_t *l) {
    uint16_t on = l->link.bars == 1 ? RGB_YELLOW : RGB_TEAL;
    for (int i = 0; i < 4; i++) {
        uint16_t ink = i < l->link.bars ? on : RGB_CARD_BORDER;
        int x = l->link_x + 4 * i + 1, h = 3 + 3 * i;
        for (int y = 22 - h + 1; y < 21; y++) assert(g_backbuffer[y * FB_WIDTH + x] == ink);
    }
}

static double lum(uint16_t c) {
    double v[3] = { (c >> 11) / 31.0, ((c >> 5) & 63) / 63.0, (c & 31) / 31.0 };
    for (int i = 0; i < 3; i++) v[i] = v[i] <= 0.03928 ? v[i] / 12.92 : pow((v[i] + 0.055) / 1.055, 2.4);
    return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2];
}

/* WCAG contrast of the lit dot against every pixel of the status bar behind it */
static double worst_contrast(uint16_t ink) {
    double worst = 99;
    for (int y = SEND_DOT_Y; y < SEND_DOT_Y + SEND_DOT_SIZE; y++)
        for (int x = dot_x; x < dot_x + SEND_DOT_SIZE; x++) {
            double a = lum(ink), b = lum(before[y * FB_WIDTH + x]);
            double c = (a > b ? a + 0.05 : b + 0.05) / (a > b ? b + 0.05 : a + 0.05);
            if (c < worst) worst = c;
        }
    return worst;
}

/* The dot right of the bars, and nothing else in the status bar on it or on the bars: titles
 * (long ones too), page marks, the icons on the right */
static const char *const names[] = { "Guarda TV", "Fernsehen mit Heimkino und Receiver",
                                     "Home theatre with the projector and the Blu-ray player",
                                     "Ascoltaremusicadalgiradischiinsalotto" };
static int check_place(void) {
    static const ui_view_t views[] = { VIEW_SETTINGS, VIEW_ACTIVITIES, VIEW_DEVICE_BROWSER, VIEW_GESTURES };
    int cases = 0;
    g_rf_activity_count = 1;
    strcpy(g_rf_activities[0].id, "100");
    strcpy(g_active_activity_id, "100");
    for (int size = 0; size < 3; size++) {
        theme_apply_font_size(size);
        for (int lang = 0; lang < REMOTE_LANG_COUNT; lang++)
        for (int icons = 0; icons < 4; icons++)
        for (size_t n = 0; n < sizeof(names) / sizeof(names[0]); n++)
        for (size_t v = 0; v < sizeof(views) / sizeof(views[0]); v++) {
            if (n && views[v] != VIEW_GESTURES) continue; /* the other titles are translations */
            g_language = lang;
            snprintf(g_rf_activities[0].name, sizeof(g_rf_activities[0].name), "%s", names[n]);
            strcpy(g_battery_info.powersource, icons & 1 ? "usb" : "battery");
            g_update_config_available = icons & 2;
            g_current_view = views[v];
            header_layout_t l;
            header_layout(&l);
            dot_x = ui_send_dot_x(&l);
            link_x = l.link_x;
            /* the bars where they always were, the dot SEND_DOT_GAP right of the tallest one,
               centred on the bars' rows 10-21 */
            assert(l.link_x == HDR_GEAR_W + 4 && l.link_w == 15);
            assert(dot_x == l.link_x + l.link_w + SEND_DOT_GAP);
            assert(SEND_DOT_Y >= 10 && SEND_DOT_Y + SEND_DOT_SIZE <= 22 && abs(2 * SEND_DOT_Y + SEND_DOT_SIZE - 32) <= 1);
            const int right[] = { l.usb_x, l.sleep_x, l.update_x, l.battery_x };
            for (int i = 0; i < 4; i++) assert(right[i] < 0 || right[i] > dot_x + SEND_DOT_SIZE);
            for (int pages = 2; pages <= 8; pages++) {
                int px = page_dots_x(&l, pages);
                assert(px < 0 || px >= dot_x + SEND_DOT_SIZE);
            }
            checking_text = true;
            texts = 0;
            render_frame();
            checking_text = false;
            assert(texts > 0);
            /* the drawn title and its page marks */
            ui_heading_t h = ui_heading();
            if (h.pages >= 2) assert(h.x >= l.link_x + l.link_w);
            check_bars(&l);
            cases++;
        }
    }
    theme_apply_font_size(0);
    g_language = 0;
    g_active_activity_id[0] = '\0';
    g_rf_activity_count = 0;
    strcpy(g_battery_info.powersource, "battery");
    g_update_config_available = false;
    g_current_view = VIEW_SETTINGS;
    return cases;
}

static int check_theme(const char *name) {
    theme_load(name);
    load_wallpaper_asset(); /* the theme's status bar behind the dot, as after a theme change */
    int cases = check_place();
    for (int bars = 1; bars <= 4; bars++) {
        quality.bars = bars;
        link_tx_reset();
        g_menu_open = false;
        render_frame();
        g_screen_dirty = false;
        memcpy(before, g_backbuffer, FB_SIZE);
        header_layout_t l;
        header_layout(&l);
        dot_x = ui_send_dot_x(&l);
        link_x = l.link_x;
        check_bars(&l);

        link_tx_sent(-1, true, now_ms);
        rects = 0;
        ui_send_indicator_tick(now_ms);
        assert(rects == 1);
        check_rect_only(); /* the bars untouched */
        uint16_t green = ui_send_green(&before[0], 0) == SEND_GREEN_LIGHT && count_ink(SEND_GREEN_LIGHT) >= 9 ?
                         SEND_GREEN_LIGHT : SEND_GREEN_DARK;
        assert(count_ink(green) >= 9);
        double c = worst_contrast(green);
        if (c < 3.0) {
            fprintf(stderr, "[-] theme %s: green %04X against its status bar %.2f:1\n", name, green, c);
            assert(0);
        }
        if (c < worst_green) worst_green = c;
        ui_send_indicator_tick(now_ms + 1); /* unchanged: no redraw */
        assert(rects == 1);

        /* the deadline passes with no ACK: red */
        now_ms += 3 * LINK_TX_ACK_MS;
        ui_send_indicator_tick(now_ms);
        assert(rects == 2 && !g_screen_dirty);
        check_rect_only();
        assert(count_ink(RGB_RED) >= 9);

        /* back to normal: the same pixels as before the send */
        now_ms += LINK_TX_FAILED_MS;
        ui_send_indicator_tick(now_ms);
        assert(rects == 3);
        assert(!memcmp(before, g_backbuffer, FB_SIZE));

        /* the screen off: nothing drawn */
        g_screen_on = false;
        link_tx_sent(-1, false, now_ms);
        ui_send_indicator_tick(now_ms);
        assert(rects == 3 && !memcmp(before, g_backbuffer, FB_SIZE));
        g_screen_on = true;
        now_ms += LINK_TX_MIN_MS;
        ui_send_indicator_tick(now_ms);
        assert(rects == 3);

        /* the menu covers the status bar: a whole frame instead */
        g_menu_open = true;
        render_frame();
        g_screen_dirty = false;
        link_tx_sent(-1, false, now_ms);
        ui_send_indicator_tick(now_ms);
        assert(rects == 3 && g_screen_dirty);
        g_menu_open = false;
        g_screen_dirty = false;
        now_ms += LINK_TX_MIN_MS;

        /* a pending whole frame draws the state itself, the bars as without it */
        render_frame();
        g_screen_dirty = true;
        link_tx_sent(-1, false, now_ms);
        ui_send_indicator_tick(now_ms);
        assert(rects == 3);
        render_frame();
        g_screen_dirty = false;
        rx = dot_x; ry = SEND_DOT_Y; rw = rh = SEND_DOT_SIZE;
        check_rect_only();
        assert(count_ink(green) >= 9);
        now_ms += LINK_TX_MIN_MS;
        cases++;
    }

    /* No Hub: a warning in place of the bars, no dot */
    quality.state = LINK_NO_HUB;
    render_frame();
    g_screen_dirty = false;
    memcpy(before, g_backbuffer, FB_SIZE);
    link_tx_sent(-1, false, now_ms);
    rects = 0;
    ui_send_indicator_tick(now_ms);
    assert(rects == 0 && !g_screen_dirty && !memcmp(before, g_backbuffer, FB_SIZE));
    quality.state = LINK_OK;
    now_ms += LINK_TX_MIN_MS;
    return cases;
}

int main(void) {
    check_logic();

    g_fb_mem = calloc(1, FB_SIZE);
    assert(g_fb_mem);
    g_fb_size = FB_SIZE;
    g_screen_on = true;
    g_rf_fd = -1;
    g_current_view = VIEW_SETTINGS;
    const char *dir = getenv("HARMONY_THEMES_SRC");
    assert(dir);
    DIR *d = opendir(dir);
    assert(d);
    int themes = 0, cases = 0;
    struct dirent *e;
    cases += check_theme("classic");
    themes++;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "icons")) continue;
        cases += check_theme(e->d_name);
        assert(!strcmp(g_theme.name, e->d_name));
        themes++;
    }
    closedir(d);
    assert(themes >= 8);
    printf("[+] Send light: ACK, minimum, hold, retry and red timings; %d themes, %d cases: the dot right of the bars, nothing on it or on the bars, redrawn in its rectangle only, bars untouched, green at least %.1f:1, none with the screen off\n",
           themes, cases, worst_green);
    free(g_fb_mem);
    return 0;
}
