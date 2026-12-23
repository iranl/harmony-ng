/* Number pad: the page right of the running activity's commands (a right-to-left swipe opens it,
 * a left-to-right swipe returns, as the stock remote's activity pages do; Back returns only with
 * touch off, with touch on it goes to the Hub, Physical Nav included). Its keys are
 * the hard keys of the remotes with a number pad: the Hub maps them with the activity's key map,
 * so a number key needs no on-screen button and the web UI edits them as keys. */
#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_input.h"

#include <stdio.h>
#include <string.h>

#define NUMPAD_COLS  3
#define NUMPAD_ROWS  4
#define NUMPAD_X     8
#define NUMPAD_Y     70  /* below the heading */
#define NUMPAD_GAP   6
#define NUMPAD_CELL_W ((FB_WIDTH - 2 * NUMPAD_X - (NUMPAD_COLS - 1) * NUMPAD_GAP) / NUMPAD_COLS)
#define NUMPAD_CELL_H ((ui_content_bottom() - dock_room() - NUMPAD_Y - 6 - (NUMPAD_ROWS - 1) * NUMPAD_GAP) / NUMPAD_ROWS)

/* In the stock layout: 1 to 9, then "-", 0 and Enter. The codes are those of the Companion's
 * number keys (rf_keymap.c map_button_code(): Number1..Number9, NumberPlus, Number0,
 * NumberEnter). */
static const uint16_t k_codes[NUMPAD_KEYS] = {
    0x001E, 0x001F, 0x0020,
    0x0021, 0x0022, 0x0023,
    0x0024, 0x0025, 0x0026,
    0x0056, 0x0027, 0x0028,
};
static const char *const k_labels[NUMPAD_KEYS] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "-", "0", NULL, /* NULL: STR_NUMPAD_ENTER */
};

/* The telephone keypad's rows: lower above the receiver's strip */
static int phone_row_h(void) {
    int h = (ui_content_bottom() - dock_room() - UI_CONTENT_Y) / NUMPAD_ROWS;
    return h < 63 ? h : 63;
}

uint16_t numpad_key_code(int n) {
    return (n >= 0 && n < NUMPAD_KEYS) ? k_codes[n] : 0;
}

static void cell_rect(int n, int *x, int *y) {
    if(g_theme.telephone_keypad) {
        *x=(n%3)*80;*y=UI_CONTENT_Y+(n/3)*phone_row_h();return;
    }
    *x = NUMPAD_X + (n % NUMPAD_COLS) * (NUMPAD_CELL_W + NUMPAD_GAP);
    *y = NUMPAD_Y + (n / NUMPAD_COLS) * (NUMPAD_CELL_H + NUMPAD_GAP);
}

/* The activity the pad was opened for: its keys are that activity's */
static char s_numpad_activity[sizeof(g_active_activity_id)];

bool numpad_open(void) {
    if (!remote_activity_running() || !activity_numpad_enabled()) return false;
    snprintf(s_numpad_activity, sizeof(s_numpad_activity), "%s", g_active_activity_id);
    g_current_view = VIEW_NUMPAD;
    if (g_numpad_sel < 0 || g_numpad_sel >= NUMPAD_KEYS) g_numpad_sel = 0;
    return true;
}

bool numpad_is_for(const char *act_id) {
    return act_id && act_id[0] && strcmp(act_id, s_numpad_activity) == 0;
}

int numpad_key_at(int x, int y) {
    for (int n = 0; n < NUMPAD_KEYS; n++) {
        int cx, cy;
        cell_rect(n, &cx, &cy);
        if(g_theme.telephone_keypad && (n==9 || n==11))continue;
        if (x >= cx && x < cx + (g_theme.telephone_keypad?80:NUMPAD_CELL_W) && y >= cy && y < cy + (g_theme.telephone_keypad?phone_row_h():NUMPAD_CELL_H)) return n;
    }
    return -1;
}

void numpad_press(int n) {
    uint16_t code = numpad_key_code(n);
    /* no activity (the pad left up by an activity report during a sync): nothing to send */
    if ((g_theme.telephone_keypad && (n == 9 || n == 11)) || !code || !remote_activity_running()) return;
    g_numpad_sel = n;
    /* A tap: the key goes down and up at once, so the Hub sends the command once and repeats
     * nothing. A key bound to an activity or to Help acts as the same hard key would (the
     * Confirm activity question, the Help screen) */
    remote_key_tap(code);
}

void render_numpad_screen(void) {
    if (g_theme.telephone_keypad) {
        const char *letters[] = {"","ABC","DEF","GHI","JKL","MNO","PQRS","TUV","WXYZ","","",""};
        int h = phone_row_h();
        for (int n = 0; n < NUMPAD_KEYS; n++) {
            if (n == 9 || n == 11) continue;
            int x, y;
            cell_rect(n, &x, &y);
            if (n == g_numpad_sel && ui_key_focus())
                fb_draw_rect(x + 1, y + 1, 78, h - 2, RGB_WHITE);
            const font_aa_t *digits = theme_keypad_font();
            const char *text = k_labels[n];
            int w = fb_text_width_aa(text, digits);
            fb_draw_text_aa(x + (80 - w) / 2, y + 1, text, RGB_WHITE, digits);
            w = fb_text_width_aa(letters[n], &g_font_main);
            fb_draw_text_aa(x + (80 - w) / 2, y + h - 24, letters[n], RGB_WHITE, &g_font_main);
            fb_fill_rect(x, y + h - 1, 80, 1, RGB_DIVIDER);
            fb_fill_rect(x + 79, y, 1, h, RGB_DIVIDER);
        }
        render_now_playing_bar();
        render_receiver_strip();
        return;
    }
    ui_label(14, UI_CONTENT_Y, 212, 28, tr(STR_NUMPAD), &g_font_title, RGB_TEAL, false);
    uint64_t now = get_monotonic_ms();
    for (int n = 0; n < NUMPAD_KEYS; n++) {
        int x, y;
        cell_rect(n, &x, &y);
        uint16_t code = k_codes[n];
        bool confirming = (g_confirm_pending_rf_code == (int)code && now < g_confirm_pending_rf_deadline_ms);
        /* The selection shows only where the rocker drives the screen */
        bool sel = n == g_numpad_sel && ui_key_focus();
        bool pressed = ui_pressed(x, y, NUMPAD_CELL_W, NUMPAD_CELL_H);
        if (confirming) ui_confirm_key(x, y, NUMPAD_CELL_W, NUMPAD_CELL_H);
        else ui_cell(x, y, NUMPAD_CELL_W, NUMPAD_CELL_H, sel, pressed);
        const char *label = confirming ? tr(STR_CONFIRM_QUESTION) : (k_labels[n] ? k_labels[n] : tr(STR_NUMPAD_ENTER));
        const font_aa_t *font = confirming ? &g_font_main : (k_labels[n] ? &g_font_title : &g_font_main);
        /* Single digits have the whole key to themselves. */
        if (!confirming && k_labels[n]) {
            const font_aa_t *big = g_theme.font_display ? g_theme.font_display : g_theme.font_title_xlarge;
            if (big && big->height < NUMPAD_CELL_H - 4) font = big;
        }
        char fit[24];
        fb_fit_text_aa(fit, sizeof(fit), label, font, NUMPAD_CELL_W - 6);
        int w = fb_text_width_aa(fit, font);
        fb_draw_text_aa(x + (NUMPAD_CELL_W - w) / 2, y + (NUMPAD_CELL_H - font->height) / 2, fit, confirming ? RGB_YELLOW : n == 11 ? RGB_TEAL : RGB_WHITE, font);
    }
    render_now_playing_bar();
    render_receiver_strip();
}
