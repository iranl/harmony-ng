/* Sleep Timer (issue #338): the screen a screen button or a key bound to {"action":
 * "sleep_timer"} opens, as the stock firmware's Sleep did. It asks the Hub for the timer's state,
 * shows the durations as a grid of buttons (all on one screen, no scrolling) and Cancel while a
 * timer runs; a pick goes to the Hub (RF_MSG_SLEEP_REQUEST), which powers off the activity when
 * the timer runs out. The screen covers the content area until it closes; the back button at the
 * left of its title, a swipe to the right, Back or Exit close it.
 * The Hub also sends the state unasked when the timer changes from anywhere (web UI, MQTT,
 * another remote, its end): while one runs, the status bar shows an icon. */
#include "remote_ui.h"
#include "remote_screensaver.h"
#include "remote_fb.h"
#include "remote_rf.h"
#include "remote_power.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define SLEEP_REQUEST_TRIES 3
#define SLEEP_RETRY_MS      2000  /* resend until the Hub answers */
#define SLEEP_DONE_MS       1500  /* the new state shown before returning to the activity screen */

#define SLEEP_N_DURATIONS 8
static const uint16_t k_durations[SLEEP_N_DURATIONS] = { 15, 30, 45, 60, 90, 120, 180, 240 };

/* The grid: two columns of duration buttons, then Cancel across the width */
#define SLEEP_GRID_Y   (UI_CONTENT_Y + 70)
#define SLEEP_CELL_H   36
#define SLEEP_CELL_GAP 6
#define SLEEP_CELL_W   ((FB_WIDTH - 24 - SLEEP_CELL_GAP) / 2)
#define SLEEP_CANCEL_Y (SLEEP_GRID_Y + 4 * (SLEEP_CELL_H + SLEEP_CELL_GAP))
#define SLEEP_CANCEL   SLEEP_N_DURATIONS  /* the index of Cancel */

typedef enum { SLEEP_CLOSED, SLEEP_ASKING, SLEEP_READY, SLEEP_SETTING, SLEEP_DONE, SLEEP_ERROR } sleep_state_t;

static struct {
    sleep_state_t state;
    char act_id[32];
    uint64_t since_ms;   /* entered the state, or sent the last request */
    int tries;
    uint16_t pending;    /* the minutes of the request in flight (RF_SLEEP_QUERY: the state) */
    bool active;         /* a timer runs */
    int minutes_left;
    int sel;             /* the selected button: 0..7 a duration, SLEEP_CANCEL */
    remote_str_id_t error;
    ui_view_t return_view; /* the view the screen opened over, shown again when it closes */
} s_sleep;

/* ui_sleep_on_status runs on the RF thread, everything else on the UI thread */
static pthread_mutex_t s_sleep_lock = PTHREAD_MUTEX_INITIALIZER;

/* The end of the timer on the Hub in wall-clock seconds, 0 when none runs: the status bar icon.
 * Wall time, as the remote's monotonic clock stops while it is suspended. */
static time_t s_timer_until;

/* The title row: the back button at its left */
#define SLEEP_BACK_X 8
#define SLEEP_BACK_W 30
#define SLEEP_TITLE_ROW_H 34

static void set_state(sleep_state_t st, uint64_t now) {
    s_sleep.state = st;
    s_sleep.since_ms = now;
    g_screen_dirty = true;
}

static void send_locked(uint16_t minutes, sleep_state_t st) {
    s_sleep.pending = minutes;
    s_sleep.tries = 1;
    set_state(st, get_monotonic_ms());
    rf_send_sleep_request(s_sleep.act_id, minutes);
}

bool ui_sleep_active(void) {
    pthread_mutex_lock(&s_sleep_lock);
    bool active = s_sleep.state != SLEEP_CLOSED;
    pthread_mutex_unlock(&s_sleep_lock);
    return active;
}

void ui_sleep_open(void) {
    if (!remote_activity_running()) return;
    remote_saver_dismiss();
    pthread_mutex_lock(&s_sleep_lock);
    memset(&s_sleep, 0, sizeof(s_sleep));
    snprintf(s_sleep.act_id, sizeof(s_sleep.act_id), "%s", g_active_activity_id);
    s_sleep.sel = 3; /* 1 h */
    s_sleep.return_view = g_current_view;
    send_locked(RF_SLEEP_QUERY, SLEEP_ASKING);
    pthread_mutex_unlock(&s_sleep_lock);
}

static void close_locked(void) {
    if (s_sleep.state == SLEEP_CLOSED) return;
    s_sleep.state = SLEEP_CLOSED;
    g_current_view = s_sleep.return_view;
    g_screen_dirty = true;
}

void ui_sleep_close(void) {
    pthread_mutex_lock(&s_sleep_lock);
    close_locked();
    pthread_mutex_unlock(&s_sleep_lock);
}

bool ui_sleep_timer_running(void) {
    pthread_mutex_lock(&s_sleep_lock);
    bool on = s_timer_until && s_timer_until > ui_wall_time();
    pthread_mutex_unlock(&s_sleep_lock);
    return on;
}

/* RF_MSG_SLEEP_STATUS from the Hub, on the RF thread: the answer to the screen's request (it
 * echoes the request's minutes), or the state sent unasked when the timer changed */
void ui_sleep_on_status(const rf_frame_t *f) {
    const uint8_t *p = f->payload;
    uint64_t now = get_monotonic_ms();
    bool reply = p[3] == RF_SLEEP_REPLY;
    uint16_t echoed = (uint16_t)(p[4] | (p[5] << 8));
    pthread_mutex_lock(&s_sleep_lock);
    if (p[0] == RF_SLEEP_ON || p[0] == RF_SLEEP_OFF || p[0] == RF_SLEEP_NO_ACTIVITY) {
        int left = p[1] | (p[2] << 8);
        time_t until = p[0] == RF_SLEEP_ON ? ui_wall_time() + (time_t)left * 60 : 0;
        if ((until != 0) != (s_timer_until != 0)) g_screen_dirty = true;
        s_timer_until = until;
    }
    bool waiting = s_sleep.state == SLEEP_ASKING || s_sleep.state == SLEEP_SETTING;
    if (!waiting || !reply || echoed != s_sleep.pending) {
        /* unasked (or the answer to an earlier request): the open screen shows the new state */
        if (s_sleep.state == SLEEP_READY && (p[0] == RF_SLEEP_ON || p[0] == RF_SLEEP_OFF)) {
            s_sleep.active = p[0] == RF_SLEEP_ON;
            s_sleep.minutes_left = p[1] | (p[2] << 8);
            if (!s_sleep.active && s_sleep.sel == SLEEP_CANCEL) s_sleep.sel = 3;
            g_screen_dirty = true;
        }
        pthread_mutex_unlock(&s_sleep_lock);
        return;
    }
    bool setting = s_sleep.state == SLEEP_SETTING;
    switch (p[0]) {
        case RF_SLEEP_ON:
        case RF_SLEEP_OFF:
            s_sleep.active = p[0] == RF_SLEEP_ON;
            s_sleep.minutes_left = p[1] | (p[2] << 8);
            if (!s_sleep.active && s_sleep.sel == SLEEP_CANCEL) s_sleep.sel = 3;
            set_state(setting ? SLEEP_DONE : SLEEP_READY, now);
            break;
        case RF_SLEEP_NO_ACTIVITY:
            s_sleep.error = STR_SLEEP_NO_ACTIVITY;
            set_state(SLEEP_ERROR, now);
            break;
        case RF_SLEEP_OTHER_ACTIVITY:
            s_sleep.error = STR_SLEEP_OTHER_ACTIVITY;
            set_state(SLEEP_ERROR, now);
            break;
        default:
            s_sleep.error = STR_SLEEP_FAILED;
            set_state(SLEEP_ERROR, now);
            break;
    }
    pthread_mutex_unlock(&s_sleep_lock);
}

/* Main loop: request retries, the Hub not answering, and the close after a pick */
void ui_sleep_tick(uint64_t now) {
    pthread_mutex_lock(&s_sleep_lock);
    if (s_timer_until && s_timer_until <= ui_wall_time()) {
        s_timer_until = 0; /* ran out; the Hub says so too when it is heard next */
        g_screen_dirty = true;
    }
    uint64_t age = ms_since(now, s_sleep.since_ms);
    switch (s_sleep.state) {
        case SLEEP_ASKING:
        case SLEEP_SETTING:
            if (age < SLEEP_RETRY_MS) break;
            if (s_sleep.tries >= SLEEP_REQUEST_TRIES) {
                s_sleep.error = STR_LINK_HUB_SILENT;
                set_state(SLEEP_ERROR, now);
            } else {
                s_sleep.tries++;
                s_sleep.since_ms = now;
                rf_send_sleep_request(s_sleep.act_id, s_sleep.pending);
            }
            break;
        case SLEEP_DONE:
            if (age >= SLEEP_DONE_MS) close_locked();
            break;
        default:
            break;
    }
    pthread_mutex_unlock(&s_sleep_lock);
}

/* The minutes of button i, as the remote shows it: "15 min", "1 h", "1 h 30" */
static void duration_label(int i, char *out, size_t len) {
    int m = k_durations[i];
    if (m < 60) snprintf(out, len, tr(STR_SLEEP_MINUTES), m);
    else if (m % 60 == 0) snprintf(out, len, tr(STR_SLEEP_HOURS), m / 60);
    else snprintf(out, len, tr(STR_SLEEP_HOURS_MINUTES), m / 60, m % 60);
}

static int cell_x(int i) { return 12 + (i % 2) * (SLEEP_CELL_W + SLEEP_CELL_GAP); }
static int cell_y(int i) { return SLEEP_GRID_Y + (i / 2) * (SLEEP_CELL_H + SLEEP_CELL_GAP); }

static void draw_cell(int x, int y, int w, const char *label, bool sel, bool enabled, uint16_t text) {
    fb_fill_rect(x, y, w, SLEEP_CELL_H, sel ? RGB_CARD_SEL : RGB_CARD);
    fb_draw_rect(x, y, w, SLEEP_CELL_H, sel ? RGB_TEAL : RGB_CARD_BORDER);
    char fit[32];
    fb_fit_text_aa(fit, sizeof(fit), label, &g_font_title, w - 8);
    int tw = fb_text_width_aa(fit, &g_font_title);
    fb_draw_text_aa(x + (w - tw) / 2, y + 9, fit, enabled ? (sel ? RGB_WHITE : text) : RGB_TEXT_MUTED, &g_font_title);
}

void render_sleep(void) {
    pthread_mutex_lock(&s_sleep_lock);
    int y = UI_CONTENT_Y;
    fb_fill_rect(0, y - 3, FB_WIDTH, FB_HEIGHT - y + 3, RGB_BG);
    /* Back: a "<" in a box at the left of the title */
    int by = y + 2, bh = 30, cx = SLEEP_BACK_X + SLEEP_BACK_W / 2 - 3, cy = by + bh / 2;
    fb_fill_rect(SLEEP_BACK_X, by, SLEEP_BACK_W, bh, RGB_CARD);
    fb_draw_rect(SLEEP_BACK_X, by, SLEEP_BACK_W, bh, RGB_CARD_BORDER);
    for (int k = -7; k <= 7; k++) fb_fill_rect(cx - 3 + (k < 0 ? -k : k) * 6 / 7, cy + k, 3, 1, RGB_WHITE);
    fb_draw_text_aa(SLEEP_BACK_X + SLEEP_BACK_W + 10, y + 8, tr(STR_SLEEP_TIMER), RGB_WHITE, &g_font_title);

    char buf[64];
    uint16_t color = RGB_TEXT_MUTED;
    switch (s_sleep.state) {
        case SLEEP_ASKING:
        case SLEEP_SETTING:
            snprintf(buf, sizeof(buf), "%s", tr(STR_SLEEP_ASKING));
            break;
        case SLEEP_ERROR:
            snprintf(buf, sizeof(buf), "%s", tr(s_sleep.error));
            color = RGB_RED;
            break;
        default:
            if (s_sleep.active) {
                snprintf(buf, sizeof(buf), tr(STR_SLEEP_OFF_IN), s_sleep.minutes_left);
                color = s_sleep.state == SLEEP_DONE ? RGB_GREEN : RGB_CYAN;
            } else {
                snprintf(buf, sizeof(buf), "%s", tr(s_sleep.state == SLEEP_DONE ? STR_SLEEP_CANCELLED : STR_SLEEP_NOT_SET));
                if (s_sleep.state == SLEEP_DONE) color = RGB_GREEN;
            }
            break;
    }
    char fit[64];
    fb_draw_text_aa(12, y + 36, fb_fit_text_aa(fit, sizeof(fit), buf, &g_font_main, FB_WIDTH - 24), color, &g_font_main);
    fb_fill_rect(12, y + 60, FB_WIDTH - 24, 1, RGB_DIVIDER);

    bool enabled = s_sleep.state == SLEEP_READY || s_sleep.state == SLEEP_ERROR;
    for (int i = 0; i < SLEEP_N_DURATIONS; i++) {
        duration_label(i, buf, sizeof(buf));
        draw_cell(cell_x(i), cell_y(i), SLEEP_CELL_W, buf, enabled && s_sleep.sel == i, enabled, RGB_WHITE);
    }
    if (s_sleep.active) {
        draw_cell(12, SLEEP_CANCEL_Y, FB_WIDTH - 24, tr(STR_SLEEP_CANCEL), enabled && s_sleep.sel == SLEEP_CANCEL,
                  enabled, RGB_RED);
    }
    pthread_mutex_unlock(&s_sleep_lock);
}

static void pick_locked(int i) {
    if (s_sleep.state != SLEEP_READY && s_sleep.state != SLEEP_ERROR) return;
    if (i == SLEEP_CANCEL) {
        if (!s_sleep.active) return;
        send_locked(0, SLEEP_SETTING);
    } else if (i >= 0 && i < SLEEP_N_DURATIONS) {
        send_locked(k_durations[i], SLEEP_SETTING);
    }
}

/* The selection moved by the D-pad: left/right within a row, up/down between rows and Cancel */
static void move_locked(int dx, int dy) {
    int last = s_sleep.active ? SLEEP_CANCEL : SLEEP_N_DURATIONS - 1;
    int sel = s_sleep.sel;
    if (sel == SLEEP_CANCEL) {
        if (dy < 0) sel = SLEEP_N_DURATIONS - 2;
    } else if (dx) {
        sel = (sel % 2 == 0 && dx > 0) ? sel + 1 : ((sel % 2 == 1 && dx < 0) ? sel - 1 : sel);
    } else if (dy) {
        sel += dy * 2;
        if (sel >= SLEEP_N_DURATIONS) sel = s_sleep.active ? SLEEP_CANCEL : s_sleep.sel;
        if (sel < 0) sel = s_sleep.sel;
    }
    if (sel > last) sel = last;
    s_sleep.sel = sel;
}

/* Keys while the screen shows; returns false for keys it leaves alone, such as volume */
bool ui_sleep_handle_key(int code) {
    bool handled = true;
    pthread_mutex_lock(&s_sleep_lock);
    switch (code) {
        case 105: move_locked(-1, 0); break;  /* left */
        case 106: move_locked(1, 0); break;   /* right */
        case 103: case 78: move_locked(0, -1); break;  /* up, rocker */
        case 108: case 74: move_locked(0, 1); break;   /* down, rocker */
        case 28: case 352: case 148:  /* OK (KEY_ENTER, KEY_OK), KEY_PROG1 */
            if (s_sleep.state == SLEEP_DONE) close_locked();
            else pick_locked(s_sleep.sel);
            break;
        case 158: case 202: case 174:  /* Back, KEY_PROG3, Exit */
            close_locked();
            break;
        default:
            handled = false;
    }
    pthread_mutex_unlock(&s_sleep_lock);
    if (!handled) return false;
    g_screen_dirty = true;
    render_screen();
    return true;
}

void ui_sleep_handle_tap(int x, int y) {
    pthread_mutex_lock(&s_sleep_lock);
    if (s_sleep.state == SLEEP_DONE ||
        (y >= UI_CONTENT_Y && y < UI_CONTENT_Y + SLEEP_TITLE_ROW_H && x < FB_WIDTH / 2)) {
        close_locked(); /* the back button (and the title next to it) */
    } else if (s_sleep.active && y >= SLEEP_CANCEL_Y && y < SLEEP_CANCEL_Y + SLEEP_CELL_H && x >= 12 && x < FB_WIDTH - 12) {
        s_sleep.sel = SLEEP_CANCEL;
        pick_locked(SLEEP_CANCEL);
    } else {
        for (int i = 0; i < SLEEP_N_DURATIONS; i++) {
            if (x >= cell_x(i) && x < cell_x(i) + SLEEP_CELL_W && y >= cell_y(i) && y < cell_y(i) + SLEEP_CELL_H) {
                s_sleep.sel = i;
                pick_locked(i);
                break;
            }
        }
    }
    pthread_mutex_unlock(&s_sleep_lock);
    render_screen();
}

/* The renderer (tools/remote_render): the screen in a given state, without the Hub */
void ui_sleep_preview(bool active, int minutes_left, int sel) {
    pthread_mutex_lock(&s_sleep_lock);
    memset(&s_sleep, 0, sizeof(s_sleep));
    snprintf(s_sleep.act_id, sizeof(s_sleep.act_id), "%s", g_active_activity_id);
    s_sleep.active = active;
    s_sleep.minutes_left = minutes_left;
    s_sleep.sel = sel;
    s_sleep.state = SLEEP_READY;
    s_timer_until = active ? ui_wall_time() + (time_t)minutes_left * 60 : 0;
    pthread_mutex_unlock(&s_sleep_lock);
}
